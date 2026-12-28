/**
 * @file fsMotionVectorsDebugC.glsl
 * @brief FSRenderMotionVectorsDebug: the motion vectors as colours.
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

// Built with "#version 430 core". Grey where nothing moves; red and green grow with the horizontal and
// vertical motion (right and up brighter, left and down darker), blue with its length.

layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, rgba8) uniform writeonly image2D fs_mvd_out;
uniform sampler2D fs_mvd_motion;
uniform ivec2 fs_mvd_size;
uniform float fs_mvd_scale;     // how many times the motion (in UV units) a full colour step is

void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= fs_mvd_size.x || p.y >= fs_mvd_size.y)
    {
        return;
    }
    vec2 motion = texelFetch(fs_mvd_motion, p, 0).rg;
    vec2 c = clamp(0.5 - motion * fs_mvd_scale, 0.0, 1.0);    // the way the surface moves: current - previous
    float len = clamp(length(motion) * fs_mvd_scale, 0.0, 1.0);
    imageStore(fs_mvd_out, p, vec4(c, 0.5 + 0.5 * len, 1.0));
}
