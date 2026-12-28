// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// Sun rays (or underwater rays) and volumetric projector light, both filtered up to full size in one pass
// (FSRenderMergePostPasses)

// Modified 2026-12-20: continuous default volumetric upsampling.
/*[EXTRA_CODE_HERE]*/

// Drawn with additive blending over the HDR scene, in place of fsSunRaysCompositeF followed by
// fsSpotVolumetricCompositeF: the same joint bilateral upsample of each map, with the same math, and
// their sum added once. The rays have their own depth: from before the see-through hair wrote its own (fs_ray_depth).

out vec4 frag_color;

in vec2 vary_fragcoord;

uniform sampler2D diffuseRect;  // the rays, reduced resolution: r scattering, g distance marched to
uniform sampler2D specularRect; // the projectors, reduced resolution: rgb scattered light, a distance marched to
uniform vec3 ray_color;         // linear light colour times strength
uniform sampler2D emissiveRect; // the see-through layers' revealage, as in fsSunRaysCompositeF
uniform float fs_ray_reveal;    // 1: emissiveRect holds this frame's revealage
uniform float fs_ray_reach;     // meters the rays were marched at most, 0: leave the taps as they are
uniform float vol_strength;
uniform sampler2D sceneDepth;   // the depth the rays were marched to

// Distance stored for the sky, as in fsSunRaysF and fsSpotVolumetricF
const float SKY_DIST = 65000.0;

float getDepth(vec2 pos_screen);
bool isFarDepth(float d);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);

#ifdef FS_BICUBIC
// FSRenderBicubicUpsample: the 4x4 texels around the point, weighted by fsUpsampleWeight (zero two texels out)
// The default 3x3 path uses a Gaussian whose outer taps fade out. Both filters reach zero with zero
// slope at the support boundary, so changing the tap window during a pan is continuous.
float fsUpsampleWeight(float x); // fsBicubicF.glsl
#define FS_UP_LAST 2
#else
#define FS_UP_LAST 1
#endif

// As in fsSunRaysCompositeF
float fsRayShare(float dist, float tap_dist)
{
    return fs_ray_reach > 0.0 ? min(min(dist, fs_ray_reach) / max(min(tap_dist, fs_ray_reach), 0.01), 1.25) : 1.0;
}

void main()
{
    vec2 tc = vary_fragcoord.xy;
    float depth = getDepth(tc);
    float center_dist = isFarDepth(depth) ? SKY_DIST : min(length(getPositionWithDepth(tc, depth).xyz), SKY_DIST);

    // The rays, as fsSunRaysCompositeF
    vec3 rays;
    {
        float ray_depth = texture(sceneDepth, tc).r;
        float ray_dist = isFarDepth(ray_depth) ? SKY_DIST : min(length(getPositionWithDepth(tc, ray_depth).xyz), SKY_DIST);
        ivec2 size = textureSize(diffuseRect, 0);
        vec2 low_pos = tc * vec2(size) - 0.5;   // in reduced resolution texel centres
#ifdef FS_BICUBIC
        ivec2 base = ivec2(floor(low_pos));     // taps -1 to +2
#else
        ivec2 base = ivec2(floor(low_pos + 0.5));
        // Offsets from the nearest texel are in [-0.5, 0.5]. The Gaussian of the
        // 3x3 window (sigma one reduced texel) smooths the march's per pixel start
        // offsets; each outer tap fades to zero as it reaches 1.5 texels, where it
        // leaves the window, so the window moving during a pan is continuous.
        vec2 f = low_pos - vec2(base);
        vec2 dl = 1.0 + f;
        vec2 dr = 1.0 - f;
        vec2 left = exp(-0.5 * dl * dl) * (1.0 - smoothstep(1.0, 1.5, dl));
        vec2 right = exp(-0.5 * dr * dr) * (1.0 - smoothstep(1.0, 1.5, dr));
        vec2 middle = exp(-0.5 * f * f);
        vec3 wx = vec3(left.x, middle.x, right.x);
        vec3 wy = vec3(left.y, middle.y, right.y);
#endif

        float total = 0.0;
        float weight_sum = 0.0;
        float best_rel = 1.0e20;
#ifdef FS_BICUBIC
        float wx[4];
        float wy[4];
        for (int k = 0; k < 4; ++k)
        {
            wx[k] = fsUpsampleWeight(float(base.x + k - 1) - low_pos.x);
            wy[k] = fsUpsampleWeight(float(base.y + k - 1) - low_pos.y);
        }
#endif
        for (int y = -1; y <= FS_UP_LAST; ++y)
        {
            for (int x = -1; x <= FS_UP_LAST; ++x)
            {
                // A zero-weight tap must not reset the depth reference and
                // underflow every contributing tap on a thin silhouette.
                float spatial = wx[x + 1] * wy[y + 1];
                ivec2 p = clamp(base + ivec2(x, y), ivec2(0), size - ivec2(1));
                vec2 tap = texelFetch(diffuseRect, p, 0).rg;
                float rel = spatial > 0.0 ? abs(tap.g - ray_dist) / max(ray_dist, 0.1) : best_rel;
                // The weights are kept relative to the best distance match so far (the running form of a
                // softmax): the same filter, but where no tap matches the point they can't all underflow and
                // leave the first tap to win every tie; the filter then spreads over the best matches.
                // One ratio serves both cases. A new closest tap has unit
                // depth weight and rescales the accumulated taps instead.
                float ratio = exp(-10.0 * abs(rel - best_rel));
                bool closer = rel < best_rel;
                float rescale = closer ? ratio : 1.0;
                total *= rescale;
                weight_sum *= rescale;
                best_rel = min(rel, best_rel);
                float w = spatial * (closer ? 1.0 : ratio);
                total += (w > 0.0 ? tap.r * fsRayShare(ray_dist, tap.g) : 0.0) * w;
                weight_sum += w;
            }
        }
        float scattered = total / max(weight_sum, 1e-30);
        float reveal = fs_ray_reveal > 0.5 ? clamp(texelFetch(emissiveRect, ivec2(gl_FragCoord.xy), 0).a, 0.0, 1.0) : 1.0;
        rays = ray_color * (max(scattered, 0.0) * reveal);
    }

    // The projectors, as fsSpotVolumetricCompositeF
    vec3 spots;
    {
        ivec2 size = textureSize(specularRect, 0);
        vec2 low_pos = tc * vec2(size) - 0.5;
#ifdef FS_BICUBIC
        ivec2 base = ivec2(floor(low_pos));     // taps -1 to +2
#else
        ivec2 base = ivec2(floor(low_pos + 0.5));
        // Offsets from the nearest texel are in [-0.5, 0.5]. The Gaussian of the
        // 3x3 window (sigma one reduced texel) smooths the march's per pixel start
        // offsets; each outer tap fades to zero as it reaches 1.5 texels, where it
        // leaves the window, so the window moving during a pan is continuous.
        vec2 f = low_pos - vec2(base);
        vec2 dl = 1.0 + f;
        vec2 dr = 1.0 - f;
        vec2 left = exp(-0.5 * dl * dl) * (1.0 - smoothstep(1.0, 1.5, dl));
        vec2 right = exp(-0.5 * dr * dr) * (1.0 - smoothstep(1.0, 1.5, dr));
        vec2 middle = exp(-0.5 * f * f);
        vec3 wx = vec3(left.x, middle.x, right.x);
        vec3 wy = vec3(left.y, middle.y, right.y);
#endif

        vec3 total = vec3(0.0);
        float weight_sum = 0.0;
        float best_rel = 1.0e20;
#ifdef FS_BICUBIC
        float wx[4];
        float wy[4];
        for (int k = 0; k < 4; ++k)
        {
            wx[k] = fsUpsampleWeight(float(base.x + k - 1) - low_pos.x);
            wy[k] = fsUpsampleWeight(float(base.y + k - 1) - low_pos.y);
        }
#endif
        for (int y = -1; y <= FS_UP_LAST; ++y)
        {
            for (int x = -1; x <= FS_UP_LAST; ++x)
            {
                // A zero-weight tap must not reset the depth reference and
                // underflow every contributing tap on a thin silhouette.
                float spatial = wx[x + 1] * wy[y + 1];
                ivec2 p = clamp(base + ivec2(x, y), ivec2(0), size - ivec2(1));
                vec4 tap = texelFetch(specularRect, p, 0);
                float rel = spatial > 0.0 ? abs(tap.a - center_dist) / max(center_dist, 0.1) : best_rel;
                // The weights are kept relative to the best distance match so far (the running form of a
                // softmax): the same filter, but where no tap matches the point they can't all underflow and
                // leave the first tap to win every tie; the filter then spreads over the best matches.
                // One ratio serves both cases. A new closest tap has unit
                // depth weight and rescales the accumulated taps instead.
                float ratio = exp(-10.0 * abs(rel - best_rel));
                bool closer = rel < best_rel;
                float rescale = closer ? ratio : 1.0;
                total *= rescale;
                weight_sum *= rescale;
                best_rel = min(rel, best_rel);
                float w = spatial * (closer ? 1.0 : ratio);
                total += (w > 0.0 ? tap.rgb : vec3(0.0)) * w;
                weight_sum += w;
            }
        }
        vec3 scattered = total / max(weight_sum, 1e-30);
        spots = max(scattered, vec3(0.0)) * vol_strength;
    }

    frag_color = vec4(rays + spots, 0.0);
}
