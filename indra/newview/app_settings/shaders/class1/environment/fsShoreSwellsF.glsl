// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// Automatic shore swells (FSRenderShoreSwells): bands of swell that roll in toward the coast,
// parallel to it, steepen as the water shallows and settle once they break, with gaps along each band so
// no two waves break alike. Linked into the water shader (waterF.glsl) when built with
// FS_SHORE_SWELLS.
//
// After Hugh Malan, "Rendering Water in Horizon Forbidden West", SIGGRAPH 2022 Advances in
// Real-Time Rendering: wavefronts follow the distance to the shore, and a per-wave variation
// breaks them up along their length. That game's artists author wave curves; here everything
// comes from a distance field built from the terrain (fsshoreswells.cpp).
//
// No vertex displacement: the water is a flat plane. The bands tilt the normal, like the ripples,
// so they move the reflection, refraction, specular and glints. They add no foam.
// Everything is prefiltered by the pixel's footprint, so it holds still without any blending over frames.
//
// They also give a soft mask of where the water is thin: the upper front face and the crest.
// waterF.glsl lets light through there (FSRenderShoreSwellsTranslucency), after Rare, "The
// Technical Art of Sea of Thieves", SIGGRAPH 2018 Talks: a sub-surface colour shows on the wave
// peaks, strongest when looking toward the sun through them.

uniform sampler2D fs_swell_map; // r signed distance to the waterline (m, + over water), g water depth (m), ba gradient of r (seaward, under 1 long where shores compete)
uniform vec4 fs_swell_grid;     // xy agent space corner of the field, z 1 / its size (m), w 1 / texels across
uniform vec4 fs_swell_params;   // x strength (0 = off), y 1 / wavelength (m), z wavelengths travelled, w reach from the shore (m)
uniform vec3 eyeVec;            // camera position, agent space
// The world position of the agent space origin in cells of the two noises, wrapped where they repeat
// (FS_SWELL_NOISE_PERIOD cells; fsshoreswells.cpp NOISE_PERIOD): xy for the wavefronts' wander (0.021 cells per
// metre), zw for the gaps along each wave (1/28). Keeps the noise on the world, not on the agent's region.
uniform vec4 fs_swell_noise;
uniform float fs_swell_translucency; // FSRenderShoreSwellsTranslucency, 0 to 1

#define FS_SWELL_NOISE_PERIOD 256.0

float fsSwellHash(vec2 p)
{
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// Value noise that repeats every FS_SWELL_NOISE_PERIOD cells each way
float fsSwellNoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = p - i;
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 i0 = mod(i, FS_SWELL_NOISE_PERIOD);
    vec2 i1 = mod(i + 1.0, FS_SWELL_NOISE_PERIOD);
    float a = fsSwellHash(i0);
    float b = fsSwellHash(vec2(i1.x, i0.y));
    float c = fsSwellHash(vec2(i0.x, i1.y));
    float d = fsSwellHash(i1);
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Slope of the swells (dh/dx, dh/dy, agent space) at a water fragment.
// view_offset agent space offset of the fragment from the camera (waterV.glsl's view.xy)
// footprint   size of the pixel on the water in metres (fwidth of view_offset), taken by the
//             caller before any branch
// crest       how thin and lit through the water is here, 0 to 1, soft and prefiltered like the
//             slope: high on the upper front face and the crest of a tall, shoaling wave, 0 out of
//             the swells, on settled (broken) water and when the translucency is off
vec2 fsShoreSwells(vec2 view_offset, float footprint, out float crest)
{
    crest = 0.0;
    float strength = fs_swell_params.x;
    if (strength <= 0.0)
    {
        return vec2(0.0); // off, or a reflection probe capture
    }
    vec2 w = view_offset + eyeVec.xy;
    vec2 uv = (w - fs_swell_grid.xy) * fs_swell_grid.z;
    vec2 edges = min(uv, 1.0 - uv);
    float edge = min(edges.x, edges.y);
    if (edge <= 0.0)
    {
        return vec2(0.0);
    }

    float inv_len = fs_swell_params.y;
    float wavelength = 1.0 / inv_len;
    float reach = fs_swell_params.w;
    // Bands thinner than a few pixels would only shimmer: they fade out with distance instead
    float fp = footprint >= 0.0 ? footprint : 1e6; // NaN at the horizon
    float aa = 1.0 - smoothstep(0.08, 0.25, fp * inv_len);
    if (aa <= 0.0)
    {
        return vec2(0.0);
    }

    vec4 field = textureLod(fs_swell_map, uv, 0.0);
    float dist = field.r;
    float depth = field.g;
    if (!(dist > 0.0) || dist >= reach || depth <= 0.0)
    {
        return vec2(0.0); // on land, beyond the reach, or no shore in the field
    }
    float glen = length(field.ba);
    vec2 seaward = field.ba / max(glen, 1e-4);

    // Fades: the field's edges (its distances are only guesses there), the reach, the last
    // half metre before the waterline, and where contours from two shores meet and muddle
    float fade = smoothstep(0.0, 0.08, edge) * (1.0 - smoothstep(0.55 * reach, reach, dist))
               * smoothstep(0.0, 0.5, dist) * smoothstep(0.55, 0.9, glen) * aa;
    if (fade <= 0.0)
    {
        return vec2(0.0);
    }

    // Height the swells break at, by strength. Waves break where the water is about 1.3 times
    // as deep as they are high; on steep shores that is too close in, so near the waterline they
    // break regardless.
    float breaker = 0.4 + 1.2 * strength;
    float shoal = 1.0 - smoothstep(0.0, 1.0, depth / (3.0 * breaker)); // 0 out deep, 1 in the shallows
    float breaking = max(1.0 - smoothstep(0.9 * breaker, 1.6 * breaker, depth),
                         1.0 - smoothstep(0.15 * wavelength, 0.6 * wavelength, dist));

    // Phase along the bands, rising seaward; the travel brings them in. The wavefronts wander a
    // little off the contours, so they are never quite parallel to the shore.
    float phase = dist * inv_len + fs_swell_params.z + (fsSwellNoise(w * 0.021 + fs_swell_noise.xy) - 0.5) * 0.8;

    // Each wave: a crest with a short front (shoreward) and a long back. The front shortens as
    // the water shallows, but never below a few pixels.
    float front = clamp(max(mix(0.45, 0.18, shoal), 2.5 * fp * inv_len), 0.0, 0.5);
    // Waves start at their front foot, where the height and slope are both 0, so the per-wave
    // values below change where nothing shows it
    float idx = floor(phase + front);
    float t = phase - idx; // -front at the front foot, 0 at the crest, 1 - front at the back foot
    float h_slope;         // dh/dt, profile height 0 to 1
    float face = 0.0;      // up the front face, 0 to 1
    float behind = 1.0;    // along the back, 0 at the crest
    // The thin water: rising over the upper front face to the crest, falling off a short way
    // down the back. Both ramps are at least two pixels wide (pw, the pixel in wavelengths), and
    // the mask is 0 at both feet, where one wave hands over to the next.
    float pw = fp * inv_len;
    float thin;
    if (t < 0.0)
    {
        float x = (t + front) / front;
        h_slope = 6.0 * x * (1.0 - x) / front;
        face = x;
        float ramp = min(max(0.7 * front, 2.0 * pw), front);
        thin = smoothstep(-ramp, 0.0, t);
    }
    else
    {
        float y = t / (1.0 - front);
        h_slope = -6.0 * y * (1.0 - y) / (1.0 - front);
        behind = y;
        thin = 1.0 - smoothstep(0.0, max(0.15, 2.0 * pw), t);
    }

    // The variation (the talk's variation texture): sets of bigger and smaller waves, and gaps
    // along each wave in places of its own, so different waves break in different places.
    // The wave's identity wraps with the travel (fsshoreswells.cpp wraps it every 256 wavelengths, which takes
    // 256 from idx), so it is taken modulo 256: a wave keeps its look across the wrap. mod keeps the waves
    // just behind the shore's first (idx -1) consistent too.
    float wave = mod(idx, 256.0);
    float set = 0.6 + 0.4 * fsSwellHash(vec2(wave, 17.0));
    vec2 gap_offset = vec2(fsSwellHash(vec2(wave, 3.0)), fsSwellHash(vec2(wave, 9.0))) * 97.0;
    float gap = smoothstep(0.3, 0.6, fsSwellNoise(w * (1.0 / 28.0) + fs_swell_noise.zw + gap_offset));

    // Height in metres: rising as it shoals, losing most of it once broken
    float height = strength * 0.35 * set * mix(1.0, 1.8, shoal) * mix(1.0, 0.4, breaking) * mix(0.35, 1.0, gap);
    vec2 slope = seaward * (h_slope * inv_len * height * fade);

    // The thin water, as the pixels grow toward the distance fade, eases to its mean across the
    // wave (half of each ramp), so the crests don't flicker before they fade. Tall, shoaling
    // waves are thinnest at the top; settled water after the break is not.
    if (fs_swell_translucency > 0.0)
    {
        float thin_mean = 0.5 * (min(max(0.7 * front, 2.0 * pw), front) + max(0.15, 2.0 * pw));
        thin = mix(thin, thin_mean, smoothstep(0.04, 0.12, pw));
        crest = thin * smoothstep(0.0, 0.45, height) * mix(0.5, 1.0, shoal) * (1.0 - 0.7 * breaking)
              * fade * fs_swell_translucency;
    }

    // No whitewater: the swells only raise the surface
    return slope;
}
