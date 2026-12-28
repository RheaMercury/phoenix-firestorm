/**
 * @file fsScreenSpaceShadowsF.glsl
 * @brief FSRenderScreenSpaceShadows: the screen-space sun shadow multiplied into the light map's sun channel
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
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

// Modified 2026-12-20: fade unsupported contact shadows at silhouettes.
/*[EXTRA_CODE_HERE]*/

// Drawn over the light map with a multiplying blend (destination times source): the output is (visibility, 1, 1, 1),
// so only the red channel, the sun (or moon) shadow, changes; the ambient occlusion and the two projector shadows
// keep their values.
//
// Without FS_SSS_MARCH it reads the visibility the compute pass wrote (fsScreenSpaceShadowsC.glsl, OpenGL 4.3);
// with FS_SSS_UPSAMPLE too, that visibility is half the size and is brought up to full size here.
// With it, for drivers without compute shaders, each pixel marches its own ray here, at one pixel per step for up
// to FS_SSS_MARCH_STEPS steps, reading the depth directly (the same test, without the shared reads).

out vec4 frag_color;

#ifdef FS_SSS_MARCH

#define FS_SSS_MARCH_STEPS 32

uniform vec2 fs_sss_screen;
uniform vec4 fs_sss_params;
float fsSSSDistanceAt(ivec2 p);                                          // fsScreenSpaceShadowsUtil.glsl
bool fsSSSRay(ivec2 px, float dist, out vec4 clip_start, out vec4 clip_end);
float fsSSSOcclusion(float ray, float scene, float along);

float fsSSSMarch(ivec2 px)
{
    vec4 c0;
    vec4 c1;
    if (!fsSSSRay(px, fsSSSDistanceAt(px), c0, c1))
    {
        return 1.0;
    }
    vec2 s0 = (c0.xy / c0.w * 0.5 + 0.5) * fs_sss_screen;
    vec2 s1 = (c1.xy / c1.w * 0.5 + 0.5) * fs_sss_screen;
    vec2 d = s1 - s0;
    float span = max(abs(d.x), abs(d.y));   // the ray's length on screen, in steps of one pixel along its major axis
    if (span < 1.0)
    {
        return 1.0;
    }
    vec2 step_px = d / span;
    float inv0 = 1.0 / c0.w;
    float inv1 = 1.0 / c1.w;
    int steps = int(min(span, float(FS_SSS_MARCH_STEPS)));
    float shadow = 0.0;
    for (int k = 1; k <= FS_SSS_MARCH_STEPS; ++k)
    {
        if (k > steps)
        {
            break;
        }
        float f = float(k) / span;
        float ray = 1.0 / mix(inv0, inv1, f);
        float scene = fsSSSDistanceAt(ivec2(floor(s0 + step_px * float(k))));
        float along = max(f, float(k) / float(FS_SSS_MARCH_STEPS));
        shadow = max(shadow, fsSSSOcclusion(ray, scene, along));
        if (shadow >= 0.999)
        {
            break;
        }
    }
    return 1.0 - shadow * clamp(fs_sss_params.z, 0.0, 1.0);
}

#else

uniform sampler2D diffuseRect;      // the compute pass's visibility (R8)

#ifdef FS_SSS_UPSAMPLE

// The compute pass ran at half resolution (FSRenderScreenSpaceShadowsHalfRes): diffuseRect is half the size,
// and specularRect holds the view distance each of its texels was traced from (the nearest of its 2x2 block,
// fsScreenSpaceShadowsDownC.glsl). A pixel blends the 6x6 half-size texels around it, the near ones most, but only
// those at its own distance (with the four around it, single texels switching on and off showed as the camera moved): across a silhouette the other side's texels drop out, so neither side's shadow
// bleeds onto the other. With no support the existing sun shadow is left alone.

uniform sampler2D specularRect;     // the half-size view distances (R32F)
float fsSSSDistanceAt(ivec2 p);     // fsScreenSpaceShadowsUtil.glsl: the full-size depth here

#define FS_SSS_NONE 1.0e30              // as fsScreenSpaceShadowsUtil.glsl: the sky
#define FS_SSS_UPSAMPLE_TOLERANCE 0.05  // a texel further than this share of the pixel's distance doesn't count

float fsSSSUpsample(ivec2 px)
{
    float dist = fsSSSDistanceAt(px);
    if (dist >= FS_SSS_NONE * 0.5)
    {
        return 1.0;     // the sky
    }
    vec2 texel = 1.0 / vec2(textureSize(diffuseRect, 0));
    // the pixel's centre on the half-size grid: texel p covers pixels 2p and 2p + 1, its centre at 2p + 1
    vec2 h = (vec2(px) + 0.5) * 0.5 - 0.5;
    vec2 base = floor(h);
    vec2 fr = h - base;
    float inv_tol = 1.0 / (FS_SSS_UPSAMPLE_TOLERANCE * dist);

    float sum = 0.0;
    float acc = 0.0;
    for (int i = 0; i < 9; ++i)
    {
        // one gather reads 2x2 texels, o the first: in the order (0, 1), (1, 1), (1, 0), (0, 0)
        vec2 o = vec2(float(i % 3), float(i / 3)) * 2.0 - 2.0;
        vec2 tc = (base + o + 1.0) * texel;
        vec4 vis = textureGather(diffuseRect, tc);
        vec4 err = abs(textureGather(specularRect, tc) - dist);
        vec2 d0 = (o - fr) * (1.0 / 3.0);
        vec2 d1 = d0 + 1.0 / 3.0;
        vec2 w0 = max(1.0 - d0 * d0, 0.0) * 0.5;
        vec2 w1 = max(1.0 - d1 * d1, 0.0) * 0.5;
        vec4 w = vec4(w0.x, w1.x, w1.x, w0.x) * vec4(w1.y, w1.y, w0.y, w0.y) * max(1.0 - err * inv_tol, 0.0);
        acc += dot(w, vis);
        sum += dot(w, vec4(1.0));
    }
    // Renormalizing a vanishing tap made it cast a full shadow until
    // the depth cutoff. The full kernel adds up to about 4, a row of
    // texels along a thin wire to about 1, one texel to about 0.25.
    return mix(1.0, acc / max(sum, 1e-6), smoothstep(0.0, 0.15, sum));
}

#endif

#endif

void main()
{
    ivec2 px = ivec2(gl_FragCoord.xy);
#if defined(FS_SSS_MARCH)
    float visibility = fsSSSMarch(px);
#elif defined(FS_SSS_UPSAMPLE)
    float visibility = fsSSSUpsample(px);
#else
    float visibility = texelFetch(diffuseRect, px, 0).r;
#endif
    frag_color = vec4(visibility, 1.0, 1.0, 1.0);
}
