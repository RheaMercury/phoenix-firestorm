/**
 * @file fsChainV.glsl
 * @brief Particle chains: links and rope, drawn once per instance.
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

// Particle chains (fsparticlechains.cpp): one link, or one piece of rope (FS_CHAIN_ROPE), per instance.
// FS_CHAIN_SHADOW: the position only. FS_CHAIN_MOTION: this frame's and last frame's place, for fsMotionObjectsF.glsl.

in vec3 position;   // a link of width 1 along x; or a tube: x 0..1 along it, y and z on the unit circle
in vec3 normal;

layout(location = 2) in vec4 fs_pos;            // xyz, w: the width (m). A link's centre, a piece of rope's start
layout(location = 3) in vec4 fs_rot;            // quaternion: x along the chain
layout(location = 4) in vec4 fs_next_pos;       // rope: where the piece ends; w: metres from the source at its start
layout(location = 5) in vec4 fs_next_rot;
layout(location = 6) in vec4 fs_prev_pos;       // the same four last frame
layout(location = 7) in vec4 fs_prev_rot;
layout(location = 8) in vec4 fs_prev_next_pos;
layout(location = 9) in vec4 fs_prev_next_rot;
layout(location = 10) in vec4 fs_color;         // linear; w: a link's random number; rope: metres from the source at its
                                                // end, negative for the last piece

vec3 turn(vec4 q, vec3 v)
{
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

#ifdef FS_CHAIN_ROPE
uniform float fs_rope_far;  // 1: a plain tube, the strands are in the shading only

// As in fsChainF.glsl. Times the width: the three strands' centres and radius, and the length of a full twist
const float STRAND_AT = 0.27;
const float STRAND_R = 0.23;
const float LAY = 3.5;
const float TWO_PI = 6.28318531;

// The rope's outline: how far its surface is from the middle, `angle` round from a strand's centre
float outline(float angle)
{
    float a = angle - round(angle / (TWO_PI / 3.0)) * (TWO_PI / 3.0);
    float h = STRAND_AT * sin(a);
    return STRAND_AT * cos(a) + sqrt(max(STRAND_R * STRAND_R - h * h, 0.0));
}

// The vertex across the rope, in widths, and its distance from the source, in widths
vec3 across()
{
    float s = mix(fs_next_pos.w, abs(fs_color.w), position.x) / fs_pos.w;
    bool end = (position.x == 0.0 && fs_next_pos.w == 0.0) || (position.x == 1.0 && fs_color.w < 0.0);
    if (fs_rope_far > 0.5)
    {
        return vec3(position.yz * (end ? 0.0 : 0.46), s);
    }
    // The tube turns with the strands, so its edges stay in the grooves between them
    float twist = TWO_PI * s / LAY;
    float r = end ? 0.0 : outline(atan(position.z, position.y)); // amd-ok position.yz has length 1
    return vec3(r * (position.y * cos(twist) - position.z * sin(twist)), r * (position.y * sin(twist) + position.z * cos(twist)), s);
}

vec4 between(vec4 a, vec4 b, float t)
{
    return normalize(mix(a, dot(a, b) < 0.0 ? -b : b, t));
}
#endif

vec3 place(vec4 pos, vec4 rot, vec4 next_pos, vec4 next_rot)
{
#ifdef FS_CHAIN_ROPE
    return mix(pos.xyz, next_pos.xyz, position.x) + turn(between(rot, next_rot, position.x), vec3(0.0, across().xy)) * fs_pos.w;
#else
    return pos.xyz + turn(rot, position) * fs_pos.w;
#endif
}

#if defined(FS_CHAIN_MOTION)

uniform mat4 fs_mvo_modelview;          // as in fsMotionObjectsV.glsl
uniform mat4 fs_mvo_prev_modelview;
uniform mat4 fs_mvo_depth_proj;
uniform mat4 fs_mvo_proj;
uniform mat4 fs_mvo_eye_to_prev_clip;

out vec4 v_cur;
out vec4 v_prev;
out float v_eye_depth;

void main()
{
    vec4 cur_eye = fs_mvo_modelview * vec4(place(fs_pos, fs_rot, fs_next_pos, fs_next_rot), 1.0);
    vec4 prev_eye = fs_mvo_prev_modelview * vec4(place(fs_prev_pos, fs_prev_rot, fs_prev_next_pos, fs_prev_next_rot), 1.0);
    gl_Position = fs_mvo_depth_proj * cur_eye;
    v_cur = fs_mvo_proj * cur_eye;
    v_prev = fs_mvo_eye_to_prev_clip * prev_eye;
    v_eye_depth = -cur_eye.z;
}

#elif defined(FS_CHAIN_SHADOW)

uniform mat4 modelview_projection_matrix;

void main()
{
    gl_Position = modelview_projection_matrix * vec4(place(fs_pos, fs_rot, fs_next_pos, fs_next_rot), 1.0);
}

#else

uniform mat4 modelview_matrix;
uniform mat4 modelview_projection_matrix;
uniform mat3 normal_matrix;

out vec3 vary_position;
flat out vec4 vary_color;
flat out float vary_width;
#ifdef FS_CHAIN_ROPE
out vec3 vary_across;       // the place on the tube's unit circle, and widths from the source
out vec3 vary_along;        // the rope's own axes in eye space
out vec3 vary_side;
out vec3 vary_up;
#else
out vec3 vary_normal;
out vec3 vary_local;        // on the link, in widths
#endif

void main()
{
    vec4 pos = vec4(place(fs_pos, fs_rot, fs_next_pos, fs_next_rot), 1.0);
    gl_Position = modelview_projection_matrix * pos;
    vary_position = (modelview_matrix * pos).xyz;
    vary_color = fs_color;
    vary_width = fs_pos.w;
#ifdef FS_CHAIN_ROPE
    vary_across = vec3(position.yz, across().z);
    vec4 rot = between(fs_rot, fs_next_rot, position.x);
    vary_along = normal_matrix * turn(rot, vec3(1.0, 0.0, 0.0));
    vary_side = normal_matrix * turn(rot, vec3(0.0, 1.0, 0.0));
    vary_up = normal_matrix * turn(rot, vec3(0.0, 0.0, 1.0));
#else
    vary_normal = normal_matrix * turn(fs_rot, normal);
    vary_local = position;
#endif
}

#endif
