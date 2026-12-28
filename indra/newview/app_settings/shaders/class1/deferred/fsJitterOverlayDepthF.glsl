/**
 * @file fsJitterOverlayDepthF.glsl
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
 * $/LicenseInfo$
 */

/*[EXTRA_CODE_HERE]*/

// FSR's camera jitter (fsjitter.h, PresentedDepthScope): the depth the outlines, parcel lines, beacons and name tags
// drawn after the present are tested against. The scene's depth was rasterised with this frame's jitter, so each
// texel shows the scene up to half a pixel away from where the plain projection puts that pixel, and those draws are
// unjittered over a picture that no longer moves: any choice of depth that follows the jitter shows.

out vec4 frag_color;

uniform sampler2D depthMap;         // the scene's depth, rasterised with the jitter
uniform vec2 screen_res;            // the size of the target written
uniform vec2 fs_jitter_ndc;         // this frame's jitter, NDC
// The history that steadies it while the camera holds still (fsjitter.cpp build_overlay_depth)
uniform sampler2D fs_overlay_hist;  // last frame's two windows (RG), at this target's size
uniform int fs_overlay_use_hist;    // 1: the camera didn't move and fs_overlay_hist is last frame's
uniform int fs_overlay_phase;       // frames into the windows, 0 to 2 * fs_overlay_period - 1
uniform int fs_overlay_period;      // the jitter's sequence length
uniform sampler2D fs_overlay_motion;    // the motion vectors (RG16F, UV) at the depth's size, when fs_overlay_use_motion
uniform int fs_overlay_use_motion;

float farther(float a, float b)
{
#ifdef REVERSE_Z
    return min(a, b);
#else
    return max(a, b);
#endif
}

void main()
{
    ivec2 size = textureSize(depthMap, 0);
    ivec2 last = max(size - 1, ivec2(0));
    // Each of the 3x3 render texels around the pixel's own centre is first put back where the plain projection
    // has it: the bilinear blend of the four jittered texels around that point, which on a surface is its depth
    // there exactly, whatever the jitter. The farthest of them, a hair further still, is what the overlays test:
    // what lies on a surface passes every frame, what stands in front still hides them but for a pixel's fringe.
    vec2 centre = gl_FragCoord.xy * (vec2(size) / max(screen_res, vec2(1.0)));
    vec2 shift = fs_jitter_ndc * 0.5 * vec2(size);
    vec2 base = floor(centre - 0.5) - 1.0;
    float f = -1.0;
    for (int y = 0; y < 3; ++y)
    {
        for (int x = 0; x < 3; ++x)
        {
            vec2 q = base + vec2(x, y) + 0.5 + shift - 0.5;   // the point's position in the jittered texels
            ivec2 t = ivec2(floor(q));
            vec2 w = q - floor(q);
            float a00 = texelFetch(depthMap, clamp(t, ivec2(0), last), 0).r;
            float a10 = texelFetch(depthMap, clamp(t + ivec2(1, 0), ivec2(0), last), 0).r;
            float a01 = texelFetch(depthMap, clamp(t + ivec2(0, 1), ivec2(0), last), 0).r;
            float a11 = texelFetch(depthMap, clamp(t + ivec2(1, 1), ivec2(0), last), 0).r;
            float d = mix(mix(a00, a10, w.x), mix(a01, a11, w.x), w.y);
#ifdef REVERSE_Z
            f = (f < 0.0) ? d : min(f, d);
#else
            f = (f < 0.0) ? d : max(f, d);
#endif
        }
    }
    // Next to an edge the window still sees a background texel in some jitter positions and not in
    // others, so what stands in front hid the overlays one frame and not the next (parcel lines, outlines and name
    // tags shook along silhouettes under FSR). While the camera holds still, the farthest over a whole jitter
    // cycle: two windows of twice its length, each restarting a cycle after the other, the older one used, so
    // every pixel always has at least a full cycle in it. Where something moves (a pixel or its neighbours) it
    // starts over, so a passing avatar doesn't leave the overlays showing through where it was.
    vec2 windows = vec2(f);
    if (fs_overlay_use_hist != 0)
    {
        bool moving = false;
        if (fs_overlay_use_motion != 0)
        {
            ivec2 msize = textureSize(fs_overlay_motion, 0);
            ivec2 mc = ivec2(centre);
            for (int i = 0; i < 9; ++i)
            {
                ivec2 m = clamp(mc + ivec2(i % 3, i / 3) - 1, ivec2(0), msize - 1);
                moving = moving || length(texelFetch(fs_overlay_motion, m, 0).rg * vec2(msize)) > 0.05;
            }
        }
        if (!moving)
        {
            vec2 h = texelFetch(fs_overlay_hist, ivec2(gl_FragCoord.xy), 0).rg;
            windows.x = (fs_overlay_phase == 0) ? f : farther(h.x, f);
            windows.y = (fs_overlay_phase == fs_overlay_period) ? f : farther(h.y, f);
            bool first_older = fs_overlay_phase >= fs_overlay_period - 1 && fs_overlay_phase <= 2 * fs_overlay_period - 2;
            f = first_older ? windows.x : windows.y;
        }
    }
    frag_color = vec4(windows, 0.0, 0.0);
#ifdef REVERSE_Z
    gl_FragDepth = f * 0.999;
#else
    gl_FragDepth = min(f + (1.0 - f) * 0.002, 1.0);
#endif
}
