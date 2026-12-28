/**
 * @file fsLowResParticlesF.glsl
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

// Modified 2026-12-20: isolate colour and glow and reject overflowing layers.
/*[EXTRA_CODE_HERE]*/

// Off-screen low resolution particles (FSRenderLowResParticles, fslowresparticles.h), at full
// resolution. Each pixel looks at the four layer texels bilinear filtering would take. A texel
// matches when its block's furthest depth is close to the pixel's own depth in distance; the
// matching texels are blended with their bilinear weights (nearest-depth upsampling, no temporal
// history). A pixel no texel matches is an edge pixel: its particles are drawn again at full
// resolution there.
//  FS_LRP_MASK: writes the pixel's scene depth into the edge mask on edge pixels with particles near,
//               and discards every other pixel (the mask keeps its near plane clear there).
//  otherwise:   the composite on the other pixels. fs_lrp_glow 0: (colour, transmittance), blended
//               (ONE, SRC_ALPHA) on colour and (ZERO, SRC_ALPHA) on alpha, so
//               scene = scene * transmittance + colour and the glow in alpha is dimmed by it;
//               1: (0, 0, 0, glow), added to alpha.

out vec4 frag_color;

uniform sampler2D depthMap;     // full resolution scene depth
uniform sampler2D diffuseRect;  // layer: rgb premultiplied colour, a transmittance
uniform sampler2D emissiveRect; // layer: a glow
uniform sampler2D specularRect; // layer: r the block's furthest depth
uniform int fs_lrp_divisor;
uniform vec4 fs_lrp_params;     // x, y: projection [2][2], [3][2]; z: relative and w: absolute depth tolerance (m)
uniform int fs_lrp_glow;

// Distance from window depth, as fsSoftParticlesF.glsl
bool fsIsNaN(float v); bvec2 fsIsNaN(vec2 v); bvec3 fsIsNaN(vec3 v); bvec4 fsIsNaN(vec4 v); // globalF.glsl: isnan that AMD keeps
bool fsIsInf(float v); bvec2 fsIsInf(vec2 v); bvec3 fsIsInf(vec3 v); bvec4 fsIsInf(vec4 v); // globalF.glsl: isinf that AMD keeps

float lrpDistance(float window_depth)
{
#ifdef REVERSE_Z
    return fs_lrp_params.y / (window_depth + fs_lrp_params.x);
#else
    return fs_lrp_params.y / (window_depth * 2.0 - 1.0 + fs_lrp_params.x);
#endif
}

bool lrpMatch(float pixel_depth, float pixel_distance, float block_depth)
{
    if (block_depth == pixel_depth)
    {
        return true; // the far plane too, where the distance may not be finite
    }
    float gap = abs(lrpDistance(block_depth) - pixel_distance);
    return gap <= pixel_distance * fs_lrp_params.z + fs_lrp_params.w;
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(depthMap, pixel, 0).r;
    float dist = lrpDistance(depth);

    ivec2 low_size = textureSize(diffuseRect, 0);
    float divisor = float(fs_lrp_divisor);
    vec2 pos = (vec2(pixel) + 0.5) / divisor - 0.5;
    ivec2 base = ivec2(floor(pos));
    vec2 f = pos - vec2(base); // never 0 or 1 for a divisor of 2 or 4: every weight is positive

    // Gather at the shared corner. The wzxy swizzle puts the taps
    // in row order, matching the four colour fetches below.
    vec2 corner = vec2(base + 1) / vec2(low_size);
    vec4 glows = textureGather(emissiveRect, corner, 3).wzxy;
#ifndef FS_LRP_MASK
    // A glow-only draw cannot add anything outside the glowing layer.
    if (fs_lrp_glow != 0 && all(equal(glows, vec4(0.0))))
    {
        discard;
    }
#endif
    vec4 depths = textureGather(specularRect, corner, 0).wzxy;
    // Both passes use the same four depth tests. A mask pixel only
    // survives if none match. Avoid reading any colour for the usual case.
    vec4 weights;
    for (int i = 0; i < 4; ++i)
    {
        bool matches = lrpMatch(depth, dist, depths[i]);
#ifdef FS_LRP_MASK
        if (matches)
        {
            discard;
        }
#else
        float w = ((i & 1) == 1 ? f.x : 1.0 - f.x) * (i >= 2 ? f.y : 1.0 - f.y);
        weights[i] = matches ? w : 0.0;
#endif
    }

    bool any_particle = any(greaterThan(glows, vec4(1e-5)));
    vec4 colour = vec4(0.0);
    float glow = 0.0;
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        ivec2 offset = ivec2(i & 1, i >> 1);
        ivec2 texel = clamp(base + offset, ivec2(0), low_size - 1);
        vec4 c = texelFetch(diffuseRect, texel, 0);
        any_particle = any_particle || c.a < 0.9999 || max(max(c.r, c.g), c.b) > 1e-5;
#ifndef FS_LRP_MASK
        if (weights[i] > 0.0)
        {
            colour += c * weights[i];
            glow += glows[i] * weights[i];
            total += weights[i];
        }
#endif
    }
    if (!any_particle)
    {
        discard;
    }
#ifdef FS_LRP_MASK
    gl_FragDepth = depth;
    frag_color = vec4(0.0); // colour writes are masked off
#else
    if (total <= 0.0)
    {
        discard;
    }
    colour /= total;
    glow /= total;
    // Colour and glow are independent draws. A bad value in the
    // unused attachment must not discard the other draw.
    if (fs_lrp_glow != 0)
    {
        if (glow <= 0.0 || fsIsNaN(glow) || fsIsInf(glow))
        {
            discard;
        }
        frag_color = vec4(0.0, 0.0, 0.0, glow);
    }
    else
    {
        if (any(fsIsNaN(colour)) || any(fsIsInf(colour)))
        {
            discard;
        }
        frag_color = vec4(max(colour.rgb, vec3(0.0)), clamp(colour.a, 0.0, 1.0));
    }
#endif
}
