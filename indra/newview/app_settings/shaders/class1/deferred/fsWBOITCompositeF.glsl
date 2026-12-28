/**
 * @file fsWBOITCompositeF.glsl
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

// Weighted blended order-independent transparency: composite the accumulated alpha over the scene

/*[EXTRA_CODE_HERE]*/

// McGuire and Bavoil 2013. The alpha shaders built with FS_WBOIT added, per pixel,
//   diffuseRect.rgb  = sum(colour * alpha * weight)
//   diffuseRect.a    = product(1 - alpha), the revealage
//   specularRect.r   = sum(alpha * weight)
// Drawn over the HDR scene with (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) on colour and
// (ZERO, ONE_MINUS_SRC_ALPHA) on alpha, so the scene shows through by the revealage and the
// glow in the screen's alpha is dimmed by it, as the sorted blend does.
//
// FS_GLASS (FSRenderAlphaGlassScattering, McGuire and Mara 2016): the glass-like layers also added
//   specularRect.gb  = sum(screen offset), their refraction
//   emissiveRect.rgb = sum(-log(transmission over plain coverage)), their coloured transmission
//   emissiveRect.a   = product(1 - blur), their diffusion
// and their alpha in the sums above is only the share of their coverage that shows their own colour.
// Drawn without blending: the scene behind is read from sceneMap, the opaque screen copied with mips
// before the accumulation (LLPipeline::fsCopyGlassScene), offset, blurred and tinted, and the whole
// result written. Pixels nothing transparent covers are discarded, as without it.

out vec4 frag_color;

uniform sampler2D diffuseRect;
uniform sampler2D specularRect;

#ifdef FS_GLASS
uniform sampler2D emissiveRect;
uniform sampler2D sceneMap;     // the scene behind, colour with mips, glow in alpha
uniform sampler2D sceneDepth;   // and its depth
uniform vec2 fs_glass_zproj;    // projection [2][2] and [3][2]: window depth to distance

float fsGlassDistance(float window_depth)
{
#ifdef REVERSE_Z
    return fs_glass_zproj.y / (window_depth + fs_glass_zproj.x);
#else
    return fs_glass_zproj.y / (window_depth * 2.0 - 1.0 + fs_glass_zproj.x);
#endif
}

// The scene behind at uv, blurred over radius_px pixels: nine taps of the mip whose texels are about a
// quarter of the radius, the centre and eight on a ring, so the mip's blocks don't show. Five taps of the
// mip twice as coarse gave the same width but left steps along sharp edges seen through the glass.
vec4 fsGlassBackground(vec2 uv, float radius_px, vec2 size)
{
    if (radius_px < 1.0)
    {
        return textureLod(sceneMap, uv, 0.0);
    }
    float lod = max(log2(radius_px) - 2.0, 0.0); // amd-ok radius_px is at least 1 here (returned above)
    vec2 r = vec2(radius_px * 0.5) / size;
    vec4 sum = textureLod(sceneMap, uv, lod) * 2.0;
    sum += textureLod(sceneMap, uv + vec2( r.x,  r.y), lod);
    sum += textureLod(sceneMap, uv + vec2(-r.x,  r.y), lod);
    sum += textureLod(sceneMap, uv + vec2( r.x, -r.y), lod);
    sum += textureLod(sceneMap, uv + vec2(-r.x, -r.y), lod);
    sum += textureLod(sceneMap, uv + vec2( r.x * 1.414, 0.0), lod);
    sum += textureLod(sceneMap, uv + vec2(-r.x * 1.414, 0.0), lod);
    sum += textureLod(sceneMap, uv + vec2(0.0,  r.y * 1.414), lod);
    sum += textureLod(sceneMap, uv + vec2(0.0, -r.y * 1.414), lod);
    return sum / 10.0;
}
#endif

bool fsIsNaN(float v); bvec2 fsIsNaN(vec2 v); bvec3 fsIsNaN(vec3 v); bvec4 fsIsNaN(vec4 v); // globalF.glsl: isnan that AMD keeps
bool fsIsInf(float v); bvec2 fsIsInf(vec2 v); bvec3 fsIsInf(vec3 v); bvec4 fsIsInf(vec4 v); // globalF.glsl: isinf that AMD keeps

void main()
{
    ivec2 tc = ivec2(gl_FragCoord.xy);
    vec4 accum = texelFetch(diffuseRect, tc, 0);
    float revealage = accum.a;
    // A NaN alpha from any layer would make the composite's alpha NaN: nothing reliable covers it
    if (fsIsNaN(revealage))
    {
        revealage = 1.0;
    }

#ifdef FS_GLASS
    vec4 weights = texelFetch(specularRect, tc, 0);
    vec4 glass = texelFetch(emissiveRect, tc, 0);
    // NaNs count as nothing, as below
    vec3 log_t = max(mix(glass.rgb, vec3(0.0), fsIsNaN(glass.rgb)), vec3(0.0));
    float keep = fsIsNaN(glass.a) ? 1.0 : clamp(glass.a, 0.0, 1.0);
    vec2 glass_offset = mix(weights.gb, vec2(0.0), fsIsNaN(weights.gb));
    bool has_glass = any(greaterThan(log_t, vec3(1e-5))) || keep < 0.9999 || any(greaterThan(abs(glass_offset), vec2(1e-6)));
    if (revealage >= 0.9999 && !has_glass)
    { // nothing transparent covers this pixel
        discard;
    }
    float weight = weights.r;
#else
    if (revealage >= 0.9999)
    { // nothing transparent covers this pixel
        discard;
    }

    float weight = texelFetch(specularRect, tc, 0).r;
#endif
    // A half float sum can overflow to infinity with many bright layers close to the camera. A
    // NaN (min() of one is undefined) counts as nothing; an infinite weight is held at the half
    // float maximum, so the pixel stays lit instead of dividing to black.
    vec3 sum = mix(accum.rgb, vec3(0.0), fsIsNaN(accum.rgb));
    weight = fsIsNaN(weight) ? 0.0 : min(weight, 65504.0);
    vec3 color = min(sum, vec3(65000.0)) / max(weight, 1e-8);

#ifdef FS_GLASS
    revealage = clamp(revealage, 0.0, 1.0);
    vec2 size = vec2(textureSize(sceneMap, 0));
    vec2 uv = gl_FragCoord.xy / size;

    // refraction, at most a tenth of the screen; a sample landing on something nearer the camera than the
    // scene straight behind (likely in front of the glass) is not taken, so foreground objects don't leak in
    float len = length(glass_offset);
    glass_offset *= len > 0.1 ? 0.1 / len : 1.0;
    vec2 uv_back = clamp(uv + glass_offset, vec2(0.5) / size, vec2(1.0) - vec2(0.5) / size);
    if (len > 1e-6)
    {
        float d_here = fsGlassDistance(texelFetch(sceneDepth, tc, 0).r);
        float d_there = fsGlassDistance(texelFetch(sceneDepth, ivec2(uv_back * size), 0).r);
        if (d_there < d_here - max(0.25, 0.1 * d_here))
        {
            uv_back = uv;
        }
    }

    // diffusion: up to an eighth of the screen height
    float radius_px = (1.0 - keep) * 0.125 * size.y;
    vec4 back = fsGlassBackground(uv_back, radius_px, size);

    // coloured transmission over the revealage; the glow behind dims by the revealage alone, as without it
    vec3 transmit = exp(-log_t);
    vec3 result = clamp(color, vec3(0.0), vec3(65000.0)) * (1.0 - revealage) + back.rgb * transmit * revealage;
    frag_color = vec4(result, back.a * revealage);
#else
    frag_color = vec4(clamp(color, vec3(0.0), vec3(65000.0)), clamp(1.0 - revealage, 0.0, 1.0));
#endif
}
