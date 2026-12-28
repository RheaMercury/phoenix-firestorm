// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
uniform mat4 modelview_projection_matrix;
uniform vec4 shell_center;
uniform vec4 shell_axis;
uniform vec4 stage;
in vec3 position;
out vec2 stage_uv;
out vec3 shell_pos;
out float ember;

void main()
{
    vec3 p = position;
    ember = fract(sin(dot(p,vec3(7.9,39.2,71.3)))*4321.16);
    if (stage.y > 2.5)
    {
        float a = smoothstep(.2,1.,stage.z);
        vec2 flow = vec2(cos(ember*63.),sin(ember*63.));
        p.xy += flow*a*(.16+ember*.62);
        p.z += a*(ember*1.4-.28);
    }
    stage_uv = vec2(dot(position,shell_axis.xyz),p.z);
    gl_Position = modelview_projection_matrix * vec4(shell_center.xyz+p,1.);
    gl_PointSize = 1.5+ember*1.8;
    shell_pos = p;
}
