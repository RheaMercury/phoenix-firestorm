/**
 * @file fsSinglePassDownsampleC.glsl
 * @brief FSPerfSinglePassDownsample: a whole chain of reduced levels in one compute dispatch (fsspd.cpp)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

// The technique is AMD's FidelityFX Single Pass Downsampler (SPD, https://gpuopen.com/fidelityfx-spd/, whose
// reference ffx_spd.h is MIT licensed, Copyright (c) Advanced Micro Devices, Inc.). This is an implementation of
// the idea written for this viewer, not a port of that code:
//  - every group of 256 threads takes a 64x64 tile of the source and reduces it through up to six levels in shared
//    memory, writing its part of each level;
//  - every group then counts itself done on a global atomic counter, and the last one to finish, which then sees
//    the sixth level complete, reduces the levels after it from there (and puts the counter back to 0).
//
// Unlike the reference, the levels here keep the edge rules of the chains they replace exactly, for any size:
// a level's size is its source's halved and rounded down (at least 1), a texel reduces the 2x2 below it (indices
// clamped to the source), and where the source has an odd width (or height) one more column (row) is taken in:
//  rule 1 (the screen-space reflections' Hi-Z, hiZReduceF.glsl): by every texel, the column after its 2x2;
//  rule 2 (the occlusion culling pyramid, fsOcclusionHiZC.glsl): by the last texel only, the source's last column.
// Those columns belong to the next tile at the tile edges, so each group also works out the texels just past its
// tile that its own texels need, level by level from the top down (at most 63 per axis at the first level, none
// when no level in the chain is odd). Rule 0 is the plain 2x2 (power of two sizes, for the mean).
//
// Compiled by fsspd.cpp with "#version 430 core", FS_SPD_FORMAT (r32f or r16f) and FS_SPD_IMAGES (6 to 12, the
// image units a dispatch may use) in front.

layout(local_size_x = 256) in;

uniform sampler2D fs_spd_src;       // the source (a depth buffer or a level of a texture), texelFetch only
uniform int fs_spd_src_lod;         // its level
uniform ivec2 fs_spd_src_size;      // its size there
uniform int fs_spd_levels;          // levels made by this dispatch, 1 to FS_SPD_IMAGES (more than 6: the last group)
uniform int fs_spd_op;              // 0 the smallest, 1 the largest, 2 the mean
uniform int fs_spd_rule;            // 0, 1 or 2 (above)
uniform uint fs_spd_groups;         // groups in the dispatch

// Level k of the chain (1 to fs_spd_levels) on image unit k - 1. The sixth is read back by the last group.
layout(FS_SPD_FORMAT, binding = 0) writeonly uniform image2D fs_spd_dst0;
layout(FS_SPD_FORMAT, binding = 1) writeonly uniform image2D fs_spd_dst1;
layout(FS_SPD_FORMAT, binding = 2) writeonly uniform image2D fs_spd_dst2;
layout(FS_SPD_FORMAT, binding = 3) writeonly uniform image2D fs_spd_dst3;
layout(FS_SPD_FORMAT, binding = 4) writeonly uniform image2D fs_spd_dst4;
layout(FS_SPD_FORMAT, binding = 5) coherent uniform image2D fs_spd_dst5;
#if FS_SPD_IMAGES > 6
layout(FS_SPD_FORMAT, binding = 6) writeonly uniform image2D fs_spd_dst6;
#endif
#if FS_SPD_IMAGES > 7
layout(FS_SPD_FORMAT, binding = 7) writeonly uniform image2D fs_spd_dst7;
#endif
#if FS_SPD_IMAGES > 8
layout(FS_SPD_FORMAT, binding = 8) writeonly uniform image2D fs_spd_dst8;
#endif
#if FS_SPD_IMAGES > 9
layout(FS_SPD_FORMAT, binding = 9) writeonly uniform image2D fs_spd_dst9;
#endif
#if FS_SPD_IMAGES > 10
layout(FS_SPD_FORMAT, binding = 10) writeonly uniform image2D fs_spd_dst10;
#endif
#if FS_SPD_IMAGES > 11
layout(FS_SPD_FORMAT, binding = 11) writeonly uniform image2D fs_spd_dst11;
#endif

// How many groups are done; the last one puts it back to 0 for the next dispatch
layout(std430, binding = 7) coherent buffer FSSPDCounter
{
    uint fs_spd_counter;
};

// A phase's levels alternate between these: the first, third and fifth after its base in sA, the others in sB.
// A level holds the group's texels and those past its tile it needs (fewer than twice the tile, per axis).
shared float sA[64 * 64];
shared float sB[32 * 32];
shared uint sIsLast;

// The size of level i of the chain (the source's at 0): halved and rounded down i times, never below 1, which is the
// source's size shifted right by i. Worked out where it is needed: as a per-thread array indexed by the level it sat
// in local memory.
ivec2 fsLevelSize(int i)
{
    return max(fs_spd_src_size >> i, ivec2(1));
}

void fsStore(int level, ivec2 p, float v)
{
    vec4 c = vec4(v, 0.0, 0.0, 0.0);
    switch (level)
    {
    case 1: imageStore(fs_spd_dst0, p, c); break;
    case 2: imageStore(fs_spd_dst1, p, c); break;
    case 3: imageStore(fs_spd_dst2, p, c); break;
    case 4: imageStore(fs_spd_dst3, p, c); break;
    case 5: imageStore(fs_spd_dst4, p, c); break;
    case 6: imageStore(fs_spd_dst5, p, c); break;
#if FS_SPD_IMAGES > 6
    case 7: imageStore(fs_spd_dst6, p, c); break;
#endif
#if FS_SPD_IMAGES > 7
    case 8: imageStore(fs_spd_dst7, p, c); break;
#endif
#if FS_SPD_IMAGES > 8
    case 9: imageStore(fs_spd_dst8, p, c); break;
#endif
#if FS_SPD_IMAGES > 9
    case 10: imageStore(fs_spd_dst9, p, c); break;
#endif
#if FS_SPD_IMAGES > 10
    case 11: imageStore(fs_spd_dst10, p, c); break;
#endif
#if FS_SPD_IMAGES > 11
    case 12: imageStore(fs_spd_dst11, p, c); break;
#endif
    default: break;
    }
}

float fsCombine(float a, float b)
{
    if (fs_spd_op == 0)
    {
        return min(a, b);
    }
    if (fs_spd_op == 1)
    {
        return max(a, b);
    }
    return a + b;
}

// Texel p (in the level's own coordinates) of a level of the phase that starts at base: the base level is read
// from the source (base 0) or from the sixth level's image (base 6), the others from shared memory, where the
// group's part of the level starts at origin
float fsFetch(int level, int base, ivec2 p, ivec2 origin)
{
    if (level == base)
    {
        if (base == 0)
        {
            return texelFetch(fs_spd_src, p, fs_spd_src_lod).r;
        }
        return imageLoad(fs_spd_dst5, p).r;
    }
    ivec2 l = p - origin;
    if (((level - base) & 1) == 1)
    {
        return sA[l.y * 64 + l.x];
    }
    return sB[l.y * 32 + l.x];
}

// Texel g of a level from the one below it (the group's part of which starts at src_origin)
float fsReduce(int level, int base, ivec2 g, ivec2 src_origin)
{
    ivec2 src_size = fsLevelSize(level - 1);
    ivec2 src_last = src_size - ivec2(1);
    ivec2 b = g * 2;    // always inside the source
    bool extra_x = false;
    bool extra_y = false;
    if (fs_spd_rule != 0)
    {
        extra_x = (src_size.x & 1) == 1;
        extra_y = (src_size.y & 1) == 1;
        if (fs_spd_rule == 2)
        {
            extra_x = extra_x && g.x == fsLevelSize(level).x - 1;
            extra_y = extra_y && g.y == fsLevelSize(level).y - 1;
        }
    }
    int nx = extra_x ? 3 : 2;
    int ny = extra_y ? 3 : 2;
    float v = fsFetch(level - 1, base, b, src_origin);
    for (int y = 0; y < ny; ++y)
    {
        for (int x = 0; x < nx; ++x)
        {
            if (x != 0 || y != 0)
            {
                v = fsCombine(v, fsFetch(level - 1, base, min(b + ivec2(x, y), src_last), src_origin));
            }
        }
    }
    if (fs_spd_op == 2)
    {
        v *= 0.25;
    }
    return v;
}

// Levels base + 1 to top for the 64x64 tile of level base at tile. Called in uniform flow by the whole group.
void fsPhase(int base, int top, ivec2 tile)
{
    int steps = top - base;
    // Per axis, how many texels of each level from the tile's first the group works out: its own at the top level,
    // and below that all the texels the level above reads (one more than twice where its source is odd)
    ivec2 cnt[7];
    cnt[steps] = ivec2(64 >> steps);
    for (int k = steps; k > 1; --k)
    {
        ivec2 below = fsLevelSize(base + k - 1);
        ivec2 extra = (fs_spd_rule != 0) ? (below & ivec2(1)) : ivec2(0);
        cnt[k - 1] = cnt[k] * 2 + extra;
    }

    int lid = int(gl_LocalInvocationIndex);
    for (int k = 1; k <= steps; ++k)
    {
        int level = base + k;
        ivec2 origin = tile * (64 >> k);
        ivec2 src_origin = tile * (64 >> (k - 1));
        ivec2 size = fsLevelSize(level);
        int own = 64 >> k;
        int count = cnt[k].x * cnt[k].y;
        for (int i = lid; i < count; i += 256)
        {
            ivec2 l = ivec2(i % cnt[k].x, i / cnt[k].x);
            ivec2 g = origin + l;
            if (g.x >= size.x || g.y >= size.y)
            {
                continue;   // past the level's edge: nothing reads it (reads are clamped to the edge)
            }
            float v = fsReduce(level, base, g, src_origin);
            if ((k & 1) == 1)
            {
                sA[l.y * 64 + l.x] = v;
            }
            else
            {
                sB[l.y * 32 + l.x] = v;
            }
            if (l.x < own && l.y < own)
            {
                fsStore(level, g, v);
            }
        }
        memoryBarrierShared();
        barrier();
    }
}

void main()
{
    int levels = fs_spd_levels;
    fsPhase(0, min(levels, 6), ivec2(gl_WorkGroupID.xy));
    if (levels <= 6)
    {
        return;
    }

    // This group's part of the sixth level is written; the last group to get here reduces it further
    memoryBarrierImage();
    barrier();
    if (gl_LocalInvocationIndex == 0u)
    {
        sIsLast = (atomicAdd(fs_spd_counter, 1u) == fs_spd_groups - 1u) ? 1u : 0u;
    }
    memoryBarrierShared();
    barrier();
    if (sIsLast == 0u)
    {
        return;
    }
    memoryBarrier();

    // The sixth level fits one tile (fsspd.cpp makes sure): one more phase from it
    fsPhase(6, levels, ivec2(0));

    if (gl_LocalInvocationIndex == 0u)
    {
        atomicExchange(fs_spd_counter, 0u);
    }
}
