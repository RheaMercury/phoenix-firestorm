// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
// Avatar-space X is forward, Y left and Z up. No world camera or UI matrices.
in vec3 position;
in vec2 texcoord0;
in vec4 weight4;
uniform vec4 walk_joints[270]; // three rows for each of the 90 bones, maxBones in fsmatrixworld.cpp
uniform vec4 walk_view[3];     // from the avatar to the camera, in ankle-to-head heights
uniform vec4 walk_lens;        // scale and shift of the picture
uniform vec4 walk;             // time, walking amplitude, depth direction, turn
out vec2 walk_uv;
out vec3 view_pos;

void main()
{
    ivec4 joint = ivec4(weight4)*3;
    vec4 amount = fract(weight4);
    amount /= max(dot(amount,vec4(1.)),.00001);
    vec4 v = vec4(position,1.);
    vec3 p = vec3(0.);
    for (int i=0;i<4;++i)
    {
        int j = joint[i];
        p += amount[i]*vec3(dot(walk_joints[j],v),dot(walk_joints[j+1],v),dot(walk_joints[j+2],v));
    }
    walk_uv = texcoord0;
    vec4 body = vec4(p,1.);
    view_pos = vec3(dot(walk_view[0],body),dot(walk_view[1],body),dot(walk_view[2],body));
    float depth = -view_pos.z;
    vec2 clip = view_pos.xy*walk_lens.xy + walk_lens.zw*depth;
    // From .05 to 200 heights away: the world camera can be far off at both ends of the teleport.
    float z = 1.00025006*depth-.0500125;
    // The viewer uses zero-to-one clip depth for reverse Z.
    gl_Position = vec4(clip,walk.z<0. ? depth-z : 2.*z-depth,depth);
}
