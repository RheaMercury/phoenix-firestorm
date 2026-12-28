// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
uniform sampler2D diffuseMap;
uniform vec4 material;
uniform float cutoff;
uniform int style_id;
in vec2 walk_uv;
in vec3 view_pos;
out vec4 frag_color;

void main()
{
    vec4 albedo = texture(diffuseMap,walk_uv)*material;
    vec3 face = cross(dFdx(view_pos),dFdy(view_pos));
    vec3 n = face*inversesqrt(max(dot(face,face),1.e-24));
    if (cutoff>=0. && albedo.a<max(cutoff,.01)) discard;
    vec3 sun = normalize(vec3(-.44,.73,.62));
    vec3 view = normalize(-view_pos);
    float diffuse = max(0.,dot(n,sun));
    float rim = 1.-clamp(abs(dot(n,view)),0.,1.);
    vec3 tint = vec3(.15,1.,.55);
    if (style_id==1) tint = vec3(.76,.49,1.);
    if (style_id==2) tint = vec3(.45,.85,1.);
    if (style_id==3) tint = vec3(1.,.75,.32);
    if (style_id==4) tint = vec3(1.,.21,.045);
    if (style_id==5) tint = vec3(.14,.92,1.);
    if (style_id==6) tint = vec3(1.,.12,.64);
    // Diffuse textures decode to linear in the viewer. Keep costume colours
    // readable under every theme, with the portal acting as a back light.
    vec3 lit = albedo.rgb*(.52+.58*diffuse+.10*n.y);
    lit += tint*(.032*max(0.,n.y)+.32*rim*rim);
    frag_color = vec4(pow(max(lit,vec3(0.)),vec3(1./2.2)),1.);
}
