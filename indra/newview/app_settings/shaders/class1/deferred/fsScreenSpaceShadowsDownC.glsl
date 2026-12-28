/**
 * @file fsScreenSpaceShadowsDownC.glsl
 * @brief FSRenderScreenSpaceShadowsHalfRes: the depth buffer brought down to half size as view distances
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

// fsscreenspaceshadows.cpp puts "#version 430 core", REVERSE_Z (as the global defines have it) and
// fsScreenSpaceShadowsUtil.glsl (without FS_SSS_LINEAR: depthMap is the full-size depth buffer, fs_sss_size its
// size) in front of this.
//
// One texel per 2x2 block of pixels (the last row or column of an odd size repeats its edge): the nearest of the
// four depths, as a view distance in metres (FS_SSS_NONE for a block of only sky). The nearest, not an average,
// so a thin thing in front (a foot's edge, a fence wire) stays in the half-size depth and keeps casting and
// receiving contact shadows; the upsample in fsScreenSpaceShadowsF.glsl matches pixels to texels by distance.

layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, r32f) uniform writeonly image2D fs_sss_dist_out;

uniform ivec2 fs_sss_half_size;     // the image's size: half the depth buffer's, rounded up

float fsSSSDistance(float depth);   // fsScreenSpaceShadowsUtil.glsl

void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, fs_sss_half_size)))
    {
        return;
    }
    ivec2 full_max = fs_sss_size - 1;
    ivec2 b = p * 2;
    float d0 = texelFetch(depthMap, min(b, full_max), 0).r;
    float d1 = texelFetch(depthMap, min(b + ivec2(1, 0), full_max), 0).r;
    float d2 = texelFetch(depthMap, min(b + ivec2(0, 1), full_max), 0).r;
    float d3 = texelFetch(depthMap, min(b + ivec2(1, 1), full_max), 0).r;
#ifdef REVERSE_Z
    float nearest = max(max(d0, d1), max(d2, d3));  // reversed: larger is nearer, the sky 0
#else
    float nearest = min(min(d0, d1), min(d2, d3));  // the sky 1
#endif
    imageStore(fs_sss_dist_out, p, vec4(fsSSSDistance(nearest)));
}
