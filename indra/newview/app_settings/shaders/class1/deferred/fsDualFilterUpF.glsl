// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// FSRenderDualFilterBlur: the upsample of the dual filter (Marius Bjorge, "Bandwidth-Efficient
// Rendering", SIGGRAPH 2015). Spreads a smaller source onto a target of twice (or the same) size
// with 8 bilinear taps: four on the axes at twice the offset, weight 1, and four diagonal ones at
// the offset, weight 2, over 12. The paper's offset is half a source texel (the axis taps one texel
// out); the bloom and the SSR mip chain scale it to match the blur of the kernels they replace.
// Colour and alpha both, so the SSR buffer's blend weight is filtered with it.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec2 vary_fragcoord;

uniform sampler2D diffuseRect;  // the smaller (or same size) source
uniform vec2 src_texel;         // one texel of diffuseRect
uniform float dual_offset;      // reach of the diagonal taps in source texels, 0.5 in the paper

void main()
{
    vec2 tc = vary_fragcoord.xy;
    vec2 o = src_texel * dual_offset;

    vec4 c = texture(diffuseRect, tc + vec2(-2.0 * o.x, 0.0));
    c += texture(diffuseRect, tc + vec2( 2.0 * o.x, 0.0));
    c += texture(diffuseRect, tc + vec2(0.0, -2.0 * o.y));
    c += texture(diffuseRect, tc + vec2(0.0,  2.0 * o.y));
    c += texture(diffuseRect, tc + vec2(-o.x, -o.y)) * 2.0;
    c += texture(diffuseRect, tc + vec2( o.x, -o.y)) * 2.0;
    c += texture(diffuseRect, tc + vec2(-o.x,  o.y)) * 2.0;
    c += texture(diffuseRect, tc + vec2( o.x,  o.y)) * 2.0;

    frag_color = max(c / 12.0, vec4(0.0));
}
