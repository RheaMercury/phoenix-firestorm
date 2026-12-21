// SPDX-License-Identifier: LGPL-2.1-only
// Avatar-space X is forward, Y left and Z up. No world camera or UI matrices.
in vec3 position;
in vec2 texcoord0;
in vec4 weight4;
uniform vec4 walk_joints[51];
uniform vec4 framing; // aspect, horizontal tracking, ankle height, ankle-to-head distance
uniform vec4 walk;    // time, walking amplitude, depth direction, turn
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
    p.z -= framing.z;
    p /= max(.1,framing.w);
    float approach = smoothstep(0.,.95,walk.x);
    float distanceToPelvis = mix(2.88,2.45,approach);
    // Keep the floor fixed as the camera follows the strafe. An oblique
    // view gives the leading foot and trailing arm different perspective.
    float angle = .14*sin(.72*walk.x) - .26*framing.y;
    float c = cos(angle), s = sin(angle);
    float depth = distanceToPelvis + c*p.x+s*p.y;
    view_pos = vec3(s*p.x-c*p.y,p.z-.90,-depth);
    vec2 clip = view_pos.xy*vec2(2.35/framing.x,2.35) + vec2(framing.y/framing.x,.125)*depth;
    float z = 1.010101*depth-.121212;
    // The viewer uses zero-to-one clip depth for reverse Z.
    gl_Position = vec4(clip,walk.z<0. ? depth-z : 2.*z-depth,depth);
}
