// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
uniform mat4 modelview_projection_matrix;
uniform vec4 stage;
in vec3 position;
in vec2 texcoord0;
out vec2 stage_uv;

void main()
{
    stage_uv = texcoord0;
    gl_Position = stage.y < .5 ? vec4(texcoord0,0.,1.) : modelview_projection_matrix * vec4(position,1.);
}
