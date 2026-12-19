/**
 * @file dofCombineF.glsl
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

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseRect;
uniform sampler2D lightMap;

uniform mat4 inv_proj;
uniform vec2 screen_res;

uniform float max_cof;
uniform float res_scale;
uniform float dof_width;
uniform float dof_height;

in vec2 vary_fragcoord;

vec4 dofSample(sampler2D tex, vec2 tc)
{
    // <FS> 2026-12-19: map into the actual integer viewport and keep bilinear taps inside it.
    // tc.x = min(tc.x, dof_width);
    // tc.y = min(tc.y, dof_height);
    vec2 pixel = 1.0 / vec2(textureSize(tex, 0));
    vec2 last = vec2(dof_width, dof_height);
    tc = clamp(tc * (last + pixel), 0.5 * pixel, last + 0.5 * pixel);
    // </FS>

    return texture(tex, tc);
}

void main()
{
    vec2 tc = vary_fragcoord.xy;

    // <FS> 2026-12-19: dofSample accounts for the reduced viewport.
    // vec4 dof = dofSample(diffuseRect, vary_fragcoord.xy*res_scale);
    vec4 dof = dofSample(diffuseRect, tc);
    // </FS>

    vec4 diff = texture(lightMap, vary_fragcoord.xy);

    float a = min(abs(diff.a*2.0-1.0) * max_cof*res_scale*res_scale, 1.0);

    // <FS> 2026-12-19: ease the diagonal filter in and out as focus moves.
    // if (a > 0.25 && a < 0.75)
    if (a > 0.0 && a < 1.0)
    // </FS>
    { //help out the transition a bit
        float sc = a/res_scale;

        vec4 col;
        col = texture(lightMap, vary_fragcoord.xy+vec2(sc,sc)/screen_res);
        col += texture(lightMap, vary_fragcoord.xy+vec2(-sc,sc)/screen_res);
        col += texture(lightMap, vary_fragcoord.xy+vec2(sc,-sc)/screen_res);
        col += texture(lightMap, vary_fragcoord.xy+vec2(-sc,-sc)/screen_res);

        // <FS> 2026-12-19: avoid a brightness step at either end of the transition.
        // diff = mix(diff, col*0.25, a);
        float weight = smoothstep(0.0, 0.5, a) * (1.0 - smoothstep(0.5, 1.0, a));
        diff = mix(diff, col * 0.25, a * weight);
        // </FS>
    }

    frag_color = mix(diff, dof, a);
}
