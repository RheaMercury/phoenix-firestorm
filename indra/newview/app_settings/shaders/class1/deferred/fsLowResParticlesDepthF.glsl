/**
 * @file fsLowResParticlesDepthF.glsl
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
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
 * $/LicenseInfo$
 */

/*[EXTRA_CODE_HERE]*/

// Off-screen low resolution particles (FSRenderLowResParticles, fslowresparticles.h): one texel of
// the layer per fs_lrp_divisor x fs_lrp_divisor block of the screen. Its depth is the furthest of the
// block (the most permissive test: particles in front of any of its pixels are kept), written to the
// depth attachment and, for sampling, to attachment 2. Attachments 0 and 1 are cleared on the way:
// no colour, the background fully seen (transmittance 1), no glow.

out vec4 frag_data[3];

uniform sampler2D depthMap;     // the full resolution depth, as the alpha pass left it
uniform int fs_lrp_divisor;

void main()
{
    ivec2 size = textureSize(depthMap, 0);
    ivec2 base = ivec2(gl_FragCoord.xy) * fs_lrp_divisor;
#ifdef REVERSE_Z
    float furthest = 1.0;   // the near plane; the far plane is 0
#else
    float furthest = 0.0;
#endif
    for (int y = 0; y < fs_lrp_divisor; ++y)
    {
        for (int x = 0; x < fs_lrp_divisor; ++x)
        {
            ivec2 texel = min(base + ivec2(x, y), size - 1);
            float depth = texelFetch(depthMap, texel, 0).r;
#ifdef REVERSE_Z
            furthest = min(furthest, depth);
#else
            furthest = max(furthest, depth);
#endif
        }
    }

    gl_FragDepth = furthest;
    frag_data[0] = vec4(0.0, 0.0, 0.0, 1.0);
    frag_data[1] = vec4(0.0);
    frag_data[2] = vec4(furthest, 0.0, 0.0, 1.0);
}
