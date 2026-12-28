/**
 * @file fsTiledSoftenClassifyC.glsl
 * @brief FSPerfTiledSoftenLight: sorts the screen's tiles by what the sun light pass needs for them (fstiledsoften.cpp)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

// After El Garawany, "Deferred Lighting in Uncharted 4" (SIGGRAPH 2016): one work group per 16x16 pixel tile reads
// every pixel's material flag (the g-buffer normal attachment's alpha, as softenLightF.glsl reads it through
// getGBuffer) and puts the tile into one class list, counting it into that class's indirect draw:
//  0 sky:    every pixel takes the HDRI or WindLight sky branch (not PBR, flag at HDRI or SKIP_ATMOS)
//  1 PBR:    no pixel takes the legacy branch, none is an avatar surface
//  2 legacy: no pixel takes the PBR branch, none is an avatar surface
//  3 full:   PBR and legacy pixels together, or an avatar surface
// and, apart from the classes, every tile with an avatar surface in a fifth list (4), whatever fs_tile_skin says,
// for the skin scattering (FSRenderSkinSSS, fs_render_skin_sss in pipeline.cpp), which writes nothing elsewhere.
// A sixth list (5) holds the tiles with a shiny legacy pixel (not PBR, environment intensity above 0), the only ones a
// spotlight reaches outside its cone (fsBatchedSpotLightF.glsl).
// The flag values and the test are the ones every shader gets (LLShaderMgr::loadShaderFile, GET_GBUFFER_FLAG), so
// each pixel is put where its branch in softenLightF.glsl is. The avatar test (fsSkinSurface in fsSkinUtil.glsl,
// 0.02 there) is taken wider, so a pixel the program could light as skin is never in a class without skin terms.

#ifndef FS_TILE_SIZE
#define FS_TILE_SIZE 16
#endif

layout(local_size_x = FS_TILE_SIZE, local_size_y = FS_TILE_SIZE, local_size_z = 1) in;

// LLShaderMgr::loadShaderFile: the flags of the g-buffer writers as the sun light program sees them
#define FS_FLAG_SKIP_ATMOS  0.0
#define FS_FLAG_HAS_ATMOS   0.34
#define FS_FLAG_HAS_PBR     0.67
#define FS_FLAG_HAS_HDRI    1.0
#define FS_GET_FLAG(data, flag) (abs(data - flag) < 0.1)
#define FS_SKIN_FLAG_BIAS   0.05    // fsSkinUtil.glsl
#define FS_SKIN_TOLERANCE   0.03    // fsSkinSurface tests 0.02

uniform sampler2D fs_tile_flags;    // the g-buffer's normal attachment, point sampled
uniform ivec2 fs_tile_screen;       // pixels
uniform int fs_tile_skin;           // 1: the sun light pass lights avatar skin (FS_SKIN_LIGHTING), in it or in the
                                    // clustered point lights it takes (fstiledsoften.cpp)
uniform uint fs_tile_stride;        // entries per class list

struct FSTileDrawCommand
{
    uint count;
    uint instance_count;
    uint first;
    uint base_instance;
};

layout(std430, binding = 0) buffer FSTileCommands
{
    FSTileDrawCommand fs_tile_command[6];   // the four classes, then the avatar and the shiny list
};

layout(std430, binding = 1) writeonly buffer FSTileLists
{
    uint fs_tile_list[];
};

#define FS_BIT_PBR      1u
#define FS_BIT_LEGACY   2u
#define FS_BIT_SKIN     4u
#define FS_BIT_AVATAR   8u      // any avatar surface, for the avatar list only
#define FS_BIT_SHINY    16u     // a legacy pixel with environment intensity
#define FS_LIST_AVATAR  4u
#define FS_LIST_SHINY   5u

shared uint s_bits;

void main()
{
    if (gl_LocalInvocationIndex == 0u)
    {
        s_bits = 0u;
    }
    memoryBarrierShared();
    barrier();

    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x < fs_tile_screen.x && p.y < fs_tile_screen.y)
    {
        vec4 norm = texelFetch(fs_tile_flags, p, 0);
        float flag = norm.a;
        // softenLightF.glsl: PBR first, then the HDRI and WindLight sky, and the legacy branch for the rest
        bool pbr = FS_GET_FLAG(flag, FS_FLAG_HAS_PBR);
        bool sky = !pbr && (FS_GET_FLAG(flag, FS_FLAG_HAS_HDRI) || FS_GET_FLAG(flag, FS_FLAG_SKIP_ATMOS));
        uint bits = pbr ? FS_BIT_PBR : (sky ? 0u : FS_BIT_LEGACY);
        if (abs(flag - (FS_FLAG_HAS_ATMOS + FS_SKIN_FLAG_BIAS)) < FS_SKIN_TOLERANCE ||
            abs(flag - (FS_FLAG_HAS_PBR + FS_SKIN_FLAG_BIAS)) < FS_SKIN_TOLERANCE)
        {
            bits |= fs_tile_skin != 0 ? (FS_BIT_SKIN | FS_BIT_AVATAR) : FS_BIT_AVATAR;
        }
        if (!pbr && norm.b > 0.0)
        {
            bits |= FS_BIT_SHINY;
        }
        if (bits != 0u)
        {
            atomicOr(s_bits, bits);
        }
    }
    memoryBarrierShared();
    barrier();

    if (gl_LocalInvocationIndex == 0u)
    {
        uint all_bits = s_bits;
        uint bits = all_bits & (FS_BIT_PBR | FS_BIT_LEGACY | FS_BIT_SKIN);
        uint tile_class;
        if (bits == 0u)
        {
            tile_class = 0u;    // sky
        }
        else if (bits == FS_BIT_PBR)
        {
            tile_class = 1u;
        }
        else if (bits == FS_BIT_LEGACY)
        {
            tile_class = 2u;
        }
        else
        {
            tile_class = 3u;    // full
        }
        uint slot = atomicAdd(fs_tile_command[tile_class].instance_count, 1u);
        fs_tile_list[tile_class * fs_tile_stride + slot] = gl_WorkGroupID.x | (gl_WorkGroupID.y << 16);
        if ((all_bits & FS_BIT_AVATAR) != 0u)
        {
            uint avatar_slot = atomicAdd(fs_tile_command[FS_LIST_AVATAR].instance_count, 1u);
            fs_tile_list[FS_LIST_AVATAR * fs_tile_stride + avatar_slot] = gl_WorkGroupID.x | (gl_WorkGroupID.y << 16);
        }
        if ((all_bits & FS_BIT_SHINY) != 0u)
        {
            uint shiny_slot = atomicAdd(fs_tile_command[FS_LIST_SHINY].instance_count, 1u);
            fs_tile_list[FS_LIST_SHINY * fs_tile_stride + shiny_slot] = gl_WorkGroupID.x | (gl_WorkGroupID.y << 16);
        }
    }
}
