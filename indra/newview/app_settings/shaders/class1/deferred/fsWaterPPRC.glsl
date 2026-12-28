/**
 * @file fsWaterPPRC.glsl
 * @brief Water PPR: pixel-projected reflections of the scene in the water plane (fswaterppr.cpp)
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

// The C++ side puts "#version 430 core" and REVERSE_Z (as the global defines have it) in front of this.
//
// After Cichocki, "Optimized pixel-projected reflections for planar reflectors" (SIGGRAPH 2017 Advances).
// Instead of marching a ray from every water pixel, every pixel of the staged scene (the colour and depth the
// screen-space reflections read, from the previous frame, in its view space) is mirrored across the water plane
// and projected back onto the screen: the pixel it lands on sees it reflected. Of all the pixels landing on one,
// the reflection shows the nearest to the camera in the mirrored scene, so it is chosen in two passes:
//   phase 1: the nearest mirrored view depth per target pixel, with an atomic min on its float bits (positive
//            floats order as their bits do);
//   phase 2: the pixel whose mirrored depth is that minimum stores its own coordinates there (16 | 16 bits).
// Phase 0 clears both images. One invocation per pixel of the staged scene in every phase.
//
// Skipped as sources: the sky (no depth), pixels on the far side of the plane from the camera, and pixels on
// the plane itself, the water surface the staged scene holds too, which would claim its own pixel ahead of
// every true reflection (a few centimetres, growing with the distance for depth precision).

layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, r32ui) uniform uimage2D fs_ppr_key;      // nearest mirrored depth, as float bits
layout(binding = 1, r32ui) uniform uimage2D fs_ppr_source;   // the reflected pixel, x | y << 16; all ones: none

uniform sampler2D fs_ppr_depth;     // the staged scene's depth
uniform ivec2 fs_ppr_size;
uniform vec4 fs_ppr_plane;          // the water plane in the staged view's space: n . x + d = 0, n unit
uniform mat4 fs_ppr_proj;
uniform mat4 fs_ppr_inv_proj;
uniform int fs_ppr_phase;

const uint FS_PPR_NONE = 0xFFFFFFFFu;

// The staged pixel's mirrored image: its target pixel and view depth. False when it reflects nowhere.
bool fsPPRMirror(ivec2 px, out ivec2 target, out float mirrored_depth)
{
    float depth = texelFetch(fs_ppr_depth, px, 0).r;
#ifdef REVERSE_Z
    if (depth <= 0.0)
    {
        return false;   // sky
    }
    float ndc_z = depth;
#else
    if (depth >= 1.0)
    {
        return false;
    }
    float ndc_z = depth * 2.0 - 1.0;
#endif
    vec2 uv = (vec2(px) + 0.5) / vec2(fs_ppr_size);
    vec4 view = fs_ppr_inv_proj * vec4(uv * 2.0 - 1.0, ndc_z, 1.0);
    vec3 pos = view.xyz / view.w;

    float dist = dot(fs_ppr_plane.xyz, pos) + fs_ppr_plane.w;
    float camera_side = fs_ppr_plane.w;     // the camera, at the origin
    if (dist * camera_side <= 0.0)
    {
        return false;   // on the far side of the plane
    }
    if (abs(dist) < 0.03 + 0.002 * (-pos.z))
    {
        return false;   // the water surface itself, and what touches it
    }

    vec3 mirrored = pos - 2.0 * dist * fs_ppr_plane.xyz;
    vec4 clip = fs_ppr_proj * vec4(mirrored, 1.0);
    if (clip.w <= 1e-4)
    {
        return false;
    }
    vec2 tuv = clip.xy / clip.w * 0.5 + 0.5;
    if (any(lessThan(tuv, vec2(0.0))) || any(greaterThanEqual(tuv, vec2(1.0))))
    {
        return false;
    }
    target = ivec2(tuv * vec2(fs_ppr_size));
    mirrored_depth = -mirrored.z;
    return mirrored_depth > 0.0;
}

void main()
{
    ivec2 px = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(px, fs_ppr_size)))
    {
        return;
    }

    if (fs_ppr_phase == 0)
    {
        imageStore(fs_ppr_key, px, uvec4(FS_PPR_NONE));
        imageStore(fs_ppr_source, px, uvec4(FS_PPR_NONE));
        return;
    }

    ivec2 target;
    float mirrored_depth;
    if (!fsPPRMirror(px, target, mirrored_depth))
    {
        return;
    }
    uint key = floatBitsToUint(mirrored_depth);
    if (fs_ppr_phase == 1)
    {
        // a plain read first: only a pixel nearer than what is there takes the atomic. With the camera close to the
        // water's height the mirrored scene squeezes toward the horizon and most of the screen lands on a few rows;
        // atomics on the same few addresses run one at a time, and one frame took seconds of GPU time.
        if (imageLoad(fs_ppr_key, target).r > key)
        {
            imageAtomicMin(fs_ppr_key, target, key);
        }
    }
    else if (imageLoad(fs_ppr_key, target).r == key)
    {   // 2026-12-19: tied depths can have different colours. Make their winner stable.
        imageAtomicMin(fs_ppr_source, target, uint(px.x) | (uint(px.y) << 16));
    }
}
