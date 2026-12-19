/**
 * @file reflectionmipF.glsl
 *
 * $LicenseInfo:firstyear=2022&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2022, Linden Research, Inc.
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

uniform sampler2D diffuseRect;

in vec2 vary_texcoord0;

// <FS:Trish> Each mip texel is the mean of the texels below it weighted by the solid angle they cover,
// not the plain mean the bilinear tap gave. A cube face texel near the face's edges and corners covers
// less of the sphere than one at its centre (a fifth as much at the corners), and the plain mean counted
// it as much: a small bright source near a face edge (the sun) came out up to 14 % too bright in the
// smallest mips, which the rough reflection mips are filtered from, so rough reflections of it brightened
// and dimmed as it moved across the probe's faces. The four taps keep their bilinear weights, times the
// solid angle, so a 1 : 1 copy (the hero probe's mirror target) still copies its texel exactly.
float fsTexelSolidAngle(vec2 texel, vec2 size)
{
    // the texel's centre in face coordinates, -1 to 1; a small patch there covers (1 + u^2 + v^2)^(-3/2)
    vec2 uv = (texel + 0.5) / size * 2.0 - 1.0;
    float r2 = 1.0 + dot(uv, uv);
    return inversesqrt(r2 * r2 * r2); // amd-ok r2 is at least 1
}
// </FS:Trish>

void main()
{
    // <FS:Trish> Solid angle weighted (see fsTexelSolidAngle)
    //vec3 col = texture(diffuseRect, vary_texcoord0.xy).rgb;
    ivec2 size = textureSize(diffuseRect, 0);
    vec2 fsize = vec2(size);
    vec2 p = vary_texcoord0.xy * fsize - 0.5;
    vec2 base = floor(p);
    vec2 f = p - base;
    vec3 col = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < 2; ++j)
    {
        for (int i = 0; i < 2; ++i)
        {
            ivec2 t = clamp(ivec2(base) + ivec2(i, j), ivec2(0), size - 1);
            float bw = (i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y);
            float w = bw * fsTexelSolidAngle(vec2(t), fsize);
            col += texelFetch(diffuseRect, t, 0).rgb * w;
            wsum += w;
        }
    }
    col /= max(wsum, 1e-20);
    // </FS:Trish>
    frag_color = vec4(col, 0.0);
}
