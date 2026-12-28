// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// Glow: added onto the tone mapped image where it is, in place of glowcombineF.glsl's copy of the whole image

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec2 vary_fragcoord;

uniform sampler2D emissiveRect; // the blurred glow

void main()
{
    // Drawn with additive blending. Most of the screen has no glow: nothing is written there.
    vec4 glow = texture(emissiveRect, vary_fragcoord.xy);
    if (glow == vec4(0.0))
    {
        discard;
    }
    frag_color = glow;
}
