/**
 * @file glowF.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

out vec4 frag_color;

uniform sampler2D diffuseMap;
uniform float glowStrength;

in vec4 vary_texcoord0;
in vec4 vary_texcoord1;
in vec4 vary_texcoord2;
in vec4 vary_texcoord3;

// <FS:Trish> NaN and Inf tests that AMD keeps (it may compile isnan and isinf out)
bool fsIsNaN(float v); bvec2 fsIsNaN(vec2 v); bvec3 fsIsNaN(vec3 v); bvec4 fsIsNaN(vec4 v); // globalF.glsl: isnan that AMD keeps
bool fsIsInf(float v); bvec2 fsIsInf(vec2 v); bvec3 fsIsInf(vec3 v); bvec4 fsIsInf(vec4 v); // globalF.glsl: isinf that AMD keeps
// </FS:Trish>

void main()
{

    vec4 col = vec4(0.0, 0.0, 0.0, 0.0);

    // ATI compiler falls down on array initialization.
    float kern[8];
        kern[0] = 0.25; kern[1] = 0.5; kern[2] = 0.8; kern[3] = 1.0;
        kern[4] = 1.0;  kern[5] = 0.8; kern[6] = 0.5; kern[7] = 0.25;

    col += kern[0] * texture(diffuseMap, vary_texcoord0.xy);
    col += kern[1] * texture(diffuseMap, vary_texcoord1.xy);
    col += kern[2] * texture(diffuseMap, vary_texcoord2.xy);
    col += kern[3] * texture(diffuseMap, vary_texcoord3.xy);
    col += kern[4] * texture(diffuseMap, vary_texcoord0.zw);
    col += kern[5] * texture(diffuseMap, vary_texcoord1.zw);
    col += kern[6] * texture(diffuseMap, vary_texcoord2.zw);
    col += kern[7] * texture(diffuseMap, vary_texcoord3.zw);

    // <FS:Trish> Each pass gains up to 1.8x (eight taps of 5.1 total at the default strength 0.35), so a bright
    // glowing area overflowed the half float glow targets after a few passes and a square of infinity reached the
    // tone mapper. Keep it finite, and a NaN (max() leaves it to the driver) at 0.
    //frag_color = max(vec4(col.rgb * glowStrength, col.a), vec4(0));
    vec4 fs_glow = vec4(col.rgb * glowStrength, col.a);
    fs_glow = mix(fs_glow, vec4(0.0), fsIsNaN(fs_glow));
    frag_color = clamp(fs_glow, vec4(0.0), vec4(65000.0));
    // </FS:Trish>
}
