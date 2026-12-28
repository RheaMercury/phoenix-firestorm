// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// FSRenderDualFilterBlur: the downsample of the dual filter (Marius Bjorge, "Bandwidth-Efficient
// Rendering", SIGGRAPH 2015). Halves the resolution of the source: the centre at four times the
// weight plus four diagonal bilinear taps, 5 reads in all. At an offset of one source texel (half a
// texel of the target, the paper's half pixel) the diagonal taps land on source texel corners, so
// the kernel covers the 4x4 source texels under the target texel without gaps. Colour and alpha
// both, so the SSR buffer's blend weight is filtered with it.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec2 vary_fragcoord;

uniform sampler2D diffuseRect;  // the larger source
uniform vec2 src_texel;         // one texel of diffuseRect
uniform float dual_offset;      // reach of the diagonal taps in source texels, 1 in the paper

void main()
{
    vec2 tc = vary_fragcoord.xy;
    vec2 o = src_texel * dual_offset;

    vec4 c = texture(diffuseRect, tc) * 4.0;
    c += texture(diffuseRect, tc + vec2(-o.x, -o.y));
    c += texture(diffuseRect, tc + vec2( o.x, -o.y));
    c += texture(diffuseRect, tc + vec2(-o.x,  o.y));
    c += texture(diffuseRect, tc + vec2( o.x,  o.y));

    frag_color = max(c * 0.125, vec4(0.0));
}
