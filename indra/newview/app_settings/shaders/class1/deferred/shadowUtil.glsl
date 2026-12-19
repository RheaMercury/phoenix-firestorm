/**
 * @file class1/deferred/shadowUtil.glsl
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

uniform sampler2D   normalMap;

#if defined(SUN_SHADOW)
uniform sampler2DShadow shadowMap0;
uniform sampler2DShadow shadowMap1;
uniform sampler2DShadow shadowMap2;
uniform sampler2DShadow shadowMap3;
#endif

#if defined(SPOT_SHADOW)
uniform sampler2DShadow shadowMap4;
uniform sampler2DShadow shadowMap5;
#endif

uniform int cube_snapshot;

uniform vec3 sun_dir;
uniform vec3 moon_dir;
uniform vec2 shadow_res;
uniform vec2 proj_shadow_res;
uniform mat4 shadow_matrix[6];
// <FS:Trish> transpose(inverse(shadow_matrix[i])) (LLPipeline::bindDeferredShader): takes a plane's
// coefficients from view space into the map's texture space, for the receiver plane depth gradient
uniform mat4 fs_shadow_plane_matrix[6];
// </FS:Trish>
uniform vec4 shadow_clip;
uniform float shadow_bias;
uniform float shadow_offset;
uniform float spot_shadow_bias;
uniform float spot_shadow_offset;
uniform float spot_shadow_reach; // metres: projector shadows fade out towards this camera distance
uniform mat4 inv_proj;
uniform vec2 screen_res;
uniform int sun_up_factor;
// <FS:Trish> FSRenderShadowFitDepth: non-zero while the sun shadow range was cut short to the
// farthest thing in view, so no shadow in view lies in the fade at its end; 0 otherwise
uniform int fs_shadow_no_fade;
// </FS:Trish>

// <FS:Trish> FSRenderShadowBiasMetric: the constant sun shadow bias of each cascade in metres along the
// light (LLPipeline::bindDeferredShader, FSShadowBias::bind), already the larger of the bias set and the
// texel term, and scaled down with FSRenderShadowSlopeBias as shadow_bias is. 0: the bias in shadow
// depth units (shadow_bias) as before, which is a few centimetres in cascade 0 but metres in the far
// cascades, whose depth range is hundreds of metres: shadows came off distant posts and trunks.
uniform vec4 fs_shadow_bias_metres;

// The constant bias of a sun cascade lookup in shadow depth units, added to the reference depth.
// metres: the cascade's fs_shadow_bias_metres; old_offset: the bias as before (shadow_bias * 2), used
// while metres is 0; m: the cascade's matrix; stc: the receiver projected by it, not yet divided;
// light_dir: towards the light, view space. Depth units per metre along the light come from the
// derivative of z / w (exact for the orthographic cascades and for warped ones alike). The shadow
// maps use standard depth with reverse-Z on or off, so a step toward the light lowers the depth.
float fsShadowBiasDepth(float metres, float old_offset, mat4 m, vec4 stc, vec3 light_dir)
{
    if (metres <= 0.0)
    {
        return old_offset;
    }
    vec4 d = m * vec4(light_dir, 0.0);
    float w = abs(stc.w) > 1.0e-6 ? stc.w : 1.0e-6;
    float s_z = abs(d.z * w - stc.z * d.w) / (w * w);
    return -metres * s_z;
}

// the direction toward the light that sampleDirectionalShadow uses
vec3 fsShadowLightDir()
{
    return normalize((sun_up_factor == 1) ? sun_dir : moon_dir);
}

// FSRenderShadowCascadeBand: half the width of the blend between two sun cascades, as a fraction of
// the split's distance (0.25 stock). 0 (a program the pipeline doesn't set it for) means 0.25.
uniform float fs_shadow_cascade_band;

float fsShadowCascadeBand()
{
    return fs_shadow_cascade_band > 0.0 ? clamp(fs_shadow_cascade_band, 0.02, 0.25) : 0.25;
}
// </FS:Trish>

// Receiver-plane depth bias of the sun PCF: the depth slope of the receiver in shadow texture space
// (d depth / d uv), from two 5 cm tangent steps of the view space position pos (normal norm) through
// the cascade's matrix m; c is pos projected and divided. Each tap's reference depth is lowered by
// the slope times the tap's distance from the receiver point, so a slanted lit surface doesn't shadow
// itself between the taps (acne on walls under a low sun). Replaces the altitude term of the bias
// (RenderShadowBiasError), which only widened a constant bias with height and detached shadows from
// their casters in skyboxes. From Vulkanstorm, by Anne Skydancer.
// <FS:Trish> In closed form. A projective map takes a plane to a plane, so in the map's texture
// space the receiver's depth is linear in uv and its gradient is that plane's: with
// pl = transpose(inverse(m)) * (norm, -norm . pos) the plane's coefficients there
// (fs_shadow_plane_matrix, pm, inverted on the CPU), dz/du = -pl.x / pl.z and dz/dv = -pl.y / pl.z.
// The two tangent steps found three points of the same plane, for two matrix products, two
// divides, two normalizes and a 2 x 2 solve more; the projected point c isn't needed. The same
// for the orthographic and the warped cascades. The normal's length cancels in the ratio. Edge on
// to the light (pl.z 0, the old determinant 0) is capped like any steep plane, below; an unused
// slot's matrix (no finite plane) is read the same way.
// The cap was PCF_RPDB_MAX, one figure in shadow depth units for every cascade: a few centimetres
// along the light in cascade 0 but metres in cascade 3, whose depth range is hundreds of metres,
// and in each cascade less than a lit slope under a low sun needs across a tap's footprint (a
// texel along the ground is cot(elevation) texels along the light). The far cascades and the
// blends into them kept striped acne below about a 15 degree sun, the near ones below about 5.
// The gradient is now capped as a slope, FS_RPDB_SLOPE_MAX metres along the light per metre across
// it, the same in every cascade: the map's depth units per uv for a slope of 1 are its width over
// its depth range, read off the plane matrix (row 0 of the map's matrix is the light's right axis
// over the width, row 2 the light's axis over the depth range; the plane matrix's rows are their
// inverses' columns).
// A plane is the wrong model where the receiver curves away within the taps' reach. At the edge of a
// head turned side on to the sun the plane is nearly parallel to the light, so the slope cap lowered
// the reference depth by up to 30 times the reach (over a metre in cascade 0): shadows of anything
// that close above the receiver were ignored, and the head's rim came out sunlit inside a shadow.
// 2026-12-19: bound the rise by a circular arc in the direction of the light
// where the deferred sun pass measured the receiver's curvature (fsSampleDirectionalShadowCurved, fsShadowSlopeF.glsl). Flat and unknown
// receivers keep the plane bias as before.
//#define PCF_RPDB_STEP 0.05      // metres
//#define PCF_RPDB_MAX  0.004     // cap per tap, shadow depth units
//#define PCF_RPDB_MAX  1.0       // a whole depth range: only a guard, the slope cap below does the work
#define PCF_RPDB_MAX  fs_rpdb_max // pcfShadow's cap: a whole depth range (only a guard), or the curved receiver's
#define FS_RPDB_SLOPE_MAX 30.0  // metres along the light per metre across it: lit ground down to a 2 degree sun
float fs_rpdb_radius = 0.0;     // metres: the receiver's radius of curvature, 0 for flat or unknown
//vec2 pcfDepthGradient(mat4 m, vec3 pos, vec3 norm, vec3 c)
//{
//    if (dot(norm, norm) < 1.0e-8)
//    {
//        return vec2(0.0);
//    }
//    vec3 n = normalize(norm);
//    vec3 t1 = normalize(cross(n, abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
//    vec3 t2 = cross(n, t1);
//    vec4 a = m * vec4(pos + t1 * PCF_RPDB_STEP, 1.0);
//    vec4 b = m * vec4(pos + t2 * PCF_RPDB_STEP, 1.0);
//    vec3 d1 = a.xyz / a.w - c;
//    vec3 d2 = b.xyz / b.w - c;
//    float det = d1.x * d2.y - d1.y * d2.x;
//    if (abs(det) < 1.0e-14)
//    {
//        return vec2(1.0e4);
//    }
//    return abs(vec2(d1.z * d2.y - d1.y * d2.z, d1.x * d2.z - d1.z * d2.x) / det);
//}
vec2 pcfDepthGradient(mat4 pm, vec3 pos, vec3 norm)
{
    if (dot(norm, norm) < 1.0e-8)
    {
        return vec2(0.0);
    }
    vec4 pl = pm * vec4(norm, -dot(norm, pos));
    float pz = abs(pl.z);
    // the steepest gradient kept, in this map's units (see FS_RPDB_SLOPE_MAX)
    float g_max = FS_RPDB_SLOPE_MAX * length(vec3(pm[0][0], pm[1][0], pm[2][0])) / max(length(vec3(pm[0][2], pm[1][2], pm[2][2])), 1.0e-12);
    if (!(pz >= 1.0e-12)) // also not a number
    {
        //return vec2(1.0e4);
        return vec2(g_max);
    }
    //return abs(pl.xy / pl.z);
    // Negative depth gradient. PCSS takes the magnitude at its own call site.
    return clamp(pl.xy / pl.z, vec2(-g_max), vec2(g_max));
}
// </FS:Trish>

// <FS:Trish> FSRenderShadowBiasMetric: bias_m, the cascade's fs_shadow_bias_metres; pm: the cascade's
// fs_shadow_plane_matrix (pcfDepthGradient)
//float pcfShadow(sampler2DShadow shadowMap, vec3 norm, vec4 stc, float bias_mul, vec2 pos_screen, vec3 light_dir)
float pcfShadow(sampler2DShadow shadowMap, vec3 norm, vec4 stc, float bias_mul, vec2 pos_screen, vec3 light_dir, mat4 m, vec3 pos, float bias_m, mat4 pm)
// </FS:Trish>
{
#if defined(SUN_SHADOW)
    float offset = shadow_bias * bias_mul;
    float fs_z_offset = fsShadowBiasDepth(bias_m, offset * 2.0, m, stc, light_dir); // <FS:Trish/> FSRenderShadowBiasMetric
    // <FS:Trish> The receiver plane bias of a curved receiver is held to how far the surface can rise toward the
    // light within the taps' reach (see fs_rpdb_radius)
    float fs_rpdb_max = 1.0;
    if (fs_rpdb_radius > 0.0)
    {
        float fs_w = abs(stc.w) > 1.0e-6 ? stc.w : 1.0e-6;
        vec4 fs_dl = m * vec4(light_dir, 0.0);
        float fs_zm = abs(fs_dl.z * fs_w - stc.z * fs_dl.w) / (fs_w * fs_w);                // depth units per metre along the light
        float fs_mu = abs(fs_w) / max(length(vec3(m[0][0], m[1][0], m[2][0])), 1.0e-12); // metres across per uv
        // A grazing tangent starts at the rim. Elsewhere the surface has
        // already risen r*cos(theta) toward the light. Measure only the
        // remaining rise, stopping at the top of the arc. A three-texel
        // reach includes the outer bilinear footprint in either PCF kernel.
        float reach = 3.0 * fs_mu / float(textureSize(shadowMap, 0).x);
        float cosine = min(abs(dot(norm, light_dir)), 1.0);
        float height = fs_rpdb_radius * cosine;
        float across = fs_rpdb_radius * sqrt(max(1.0 - cosine * cosine, 0.0));
        float d = min(across, reach);
        float rise2 = d * (2.0 * across - d);
        float rise = rise2 / max(sqrt(height * height + rise2) + height, 1.0e-8);
        fs_rpdb_max = min(rise * fs_zm, 1.0);
    }
    // </FS:Trish>
    stc.xyz /= stc.w;
    if (cube_snapshot != 0)
    {
        return texture(shadowMap, stc.xyz + vec3(0.0, 0.0, offset * 2.0));
    }
    //vec2 grad = pcfDepthGradient(m, pos, norm, stc.xyz);
    vec2 grad = pcfDepthGradient(pm, pos, norm); // <FS:Trish/> in closed form, from the plane matrix
    // <FS:Trish> FSRenderShadowBiasMetric
    //stc.z += offset * 2.0;
    stc.z += fs_z_offset;
    // </FS:Trish>
    // Each map's own size: the far cascades can be smaller than the near ones
    vec2 res = vec2(textureSize(shadowMap, 0));
    vec2 texel = 1.0 / res;
    // <FS:Trish> No snap: x was floored onto the texel grid, so the taps filtered nothing across x and
    // the edge came in whole texel steps, which a per screen row jitter then dithered. Only a blur
    // of the light map (with SSAO or PCSS) turned that back into a gradient; without it
    // shadow edges and soft shadows were hatched and speckled. Unsnapped, each tap's hardware 2x2
    // comparison interpolates across x as it does across y, and the kernel's result is smooth.
    //float x0 = stc.x;
    //stc.x = floor(stc.x*res.x + fract(pos_screen.y*res.y))/res.x; // add some chaotic jitter to X sample pos according to Y to disguise the snapping going on here
    // </FS:Trish>
    // <FS:Trish> 2026-12-19: the signed plane slope tells us which
    // corner of each bilinear footprint is nearest the light. Taking
    // absolute offsets biased both sides as if they ran uphill.
    vec2 f = fract(stc.xy * res - 0.5);
    vec2 slope = grad * texel;
    vec2 corner = step(vec2(0.0), slope);
    float centre = dot(slope, corner - f);
    // Never push a tap behind the receiver on an uncertain normal.
#define FS_PCF_REF(b) (stc.z - clamp((b), 0.0, PCF_RPDB_MAX))
    // 2026-12-19: At texel centres the diagonal probes have zero weight
    // on the axes. Even off-centre, sloped taps use different references.
    // Only combine taps with a common reference. Group the separable tent
    // weights (1-f, 2-f, 1+f, f) in pairs for four bilinear comparisons.
#if defined(FS_SHADOW_SMOOTH_PCF) && defined(FS_SHADOW_FAST_PCF)
    if (all(equal(slope, vec2(0.0))))
    {
        vec2 lo = 3.0 - 2.0 * f;
        vec2 hi = 1.0 + 2.0 * f;
        vec2 a = stc.xy - (f + (1.0 - f) / lo) * texel;
        vec2 b = stc.xy + (1.0 - f + f / hi) * texel;
        return (lo.x * lo.y * texture(shadowMap, vec3(a, stc.z))
              + hi.x * lo.y * texture(shadowMap, vec3(b.x, a.y, stc.z))
              + lo.x * hi.y * texture(shadowMap, vec3(a.x, b.y, stc.z))
              + hi.x * hi.y * texture(shadowMap, vec3(b, stc.z))) * 0.0625;
    }
#endif
    float cs = texture(shadowMap, vec3(stc.xy, FS_PCF_REF(centre)));
#ifdef FS_SHADOW_SMOOTH_PCF
#define FS_PCF_TAP(o) texture(shadowMap, vec3(stc.xy + (o) * texel, FS_PCF_REF(centre + dot(slope, o))))
    float corners = FS_PCF_TAP(vec2(1.0, 1.0)) + FS_PCF_TAP(vec2(-1.0, -1.0))
                  + FS_PCF_TAP(vec2(1.0, -1.0)) + FS_PCF_TAP(vec2(-1.0, 1.0));
    float tent = cs * 4.0 + corners
               + 2.0 * (FS_PCF_TAP(vec2(1.0, 0.0)) + FS_PCF_TAP(vec2(-1.0, 0.0)) +
                        FS_PCF_TAP(vec2(0.0, 1.0)) + FS_PCF_TAP(vec2(0.0, -1.0)));
#undef FS_PCF_TAP
    return tent * 0.0625;
#else
    float outer = dot(slope, corner - fract(f + 0.5));
#define FS_ROTATED_TAP(o) texture(shadowMap, vec3(stc.xy + (o) * texel, FS_PCF_REF(outer + dot(slope, o))))
    float shadow = 2.0 * cs + FS_ROTATED_TAP(vec2(1.5, 0.5)) + FS_ROTATED_TAP(vec2(-1.5, -0.5))
                 + FS_ROTATED_TAP(vec2(0.5, -1.5)) + FS_ROTATED_TAP(vec2(-0.5, 1.5));
#undef FS_ROTATED_TAP
    return shadow / 6.0;
#endif
#undef FS_PCF_REF
    // </FS:Trish>
#else
    return 1.0;
#endif
}

// <FS:Trish> A projector lights nothing outside its frustum, and its map holds nothing there: the
// clamped edge texels the taps read were meaningless. Both projector slots are looked up for
// every pixel in the shadow range, so most pixels leave here before any tap.
bool fsOutsideSpotMap(vec4 stc)
{
    if (stc.w <= 0.0)
    {
        return true; // behind the projector
    }
    vec2 uv = stc.xy / stc.w;
    return any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)));
}
// </FS:Trish>

// pos_screen: window position in pixels (gl_FragCoord.xy), unused since the snap's jitter went // <FS:Trish/>
float pcfSpotShadow(sampler2DShadow shadowMap, vec4 stc, float bias_scale, vec2 pos_screen)
{
#if defined(SPOT_SHADOW)
    // <FS:Trish> Outside the projector's map, see fsOutsideSpotMap
    //if (stc.w <= 0.0)
    //{
    //    return 1.0; // behind the projector: the divide would mirror the map
    //}
    if (fsOutsideSpotMap(stc))
    {
        return 1.0;
    }
    // </FS:Trish>
    stc.xyz /= stc.w;
    stc.z += spot_shadow_bias * bias_scale;
    if (cube_snapshot != 0)
    {
        return texture(shadowMap, stc.xyz);
    }
    // <FS:Trish> No snap, as in pcfShadow: the dithered texel steps stayed on screen as a stipple
    // whenever nothing blurred the light map
    //stc.x = floor(proj_shadow_res.x * stc.x + fract(pos_screen.y*0.666666666)) / proj_shadow_res.x; // snap
    // </FS:Trish>

    float cs = texture(shadowMap, stc.xyz);
    float shadow = cs;

    vec2 off = 1.0/proj_shadow_res;
    off.y *= 1.5;

    shadow += texture(shadowMap, stc.xyz+vec3(off.x*2.0, off.y, 0.0));
    shadow += texture(shadowMap, stc.xyz+vec3(off.x, -off.y, 0.0));
    shadow += texture(shadowMap, stc.xyz+vec3(-off.x, off.y, 0.0));
    shadow += texture(shadowMap, stc.xyz+vec3(-off.x*2.0, -off.y, 0.0));
    return shadow*0.2;
#else
    return 1.0;
#endif
}

// <FS:Trish> Projector shadows in metres, not depth units. spot_shadow_bias was added to the depth
// after the divide, where a perspective map's depth per metre falls with the square of the distance
// over the near plane (set by the prim's size): a fraction of a millimetre at 1 m, several centimetres
// at 10 m, and 25 cm at 10 m behind a 10 cm prim. Shadows of anything a few centimetres above a
// surface vanished at a distance. Here the constant bias is FS_SPOT_BIAS_TEXELS of the map's texels
// at the receiver, and each tap's reference follows the receiver's plane (as pcfShadow does), so the
// normal offset only has to cover what the plane cannot: FS_SPOT_OFFSET_TEXELS texels, at most
// spot_shadow_offset.
#define FS_SPOT_BIAS_TEXELS   1.0
#define FS_SPOT_OFFSET_TEXELS 1.5

// metres across one texel of the projector's map at the receiver; stc: the receiver projected, not divided
float fsSpotTexelMetres(mat4 m, vec4 stc, vec2 res)
{
    vec3 r0 = vec3(m[0][0], m[1][0], m[2][0]);
    vec3 r1 = vec3(m[0][1], m[1][1], m[2][1]);
    vec3 r3 = vec3(m[0][3], m[1][3], m[2][3]);
    float w = max(stc.w, 1.0e-6);
    vec2 uv = stc.xy / w;
    // d(uv)/d(position) is (row - uv * row3) / w, across the ray
    float g = min(length(r0 - uv.x * r3) * res.x, length(r1 - uv.y * r3) * res.y);
    return w / max(g, 1.0e-12);
}

// depth (after the divide) per metre along the projector's axis at the receiver. The depth row of a
// perspective map is a multiple a of its w row plus a constant, so z / w = a - b / w with b = a w - z.
float fsSpotDepthPerMetre(mat4 m, vec4 stc)
{
    vec3 r2 = vec3(m[0][2], m[1][2], m[2][2]);
    vec3 r3 = vec3(m[0][3], m[1][3], m[2][3]);
    float a = dot(r2, r3) / max(dot(r3, r3), 1.0e-12);
    float w = max(stc.w, 1.0e-6);
    return abs(a * w - stc.z) / (w * w);
}

// the projector's normal offset in metres at view space position pos: FS_SPOT_OFFSET_TEXELS texels, at
// most spot_shadow_offset
float fsSpotNormalOffset(mat4 m, vec3 pos)
{
    vec4 stc = m * vec4(pos, 1.0);
    if (stc.w <= 0.0)
    {
        return spot_shadow_offset;
    }
    return min(spot_shadow_offset, FS_SPOT_OFFSET_TEXELS * fsSpotTexelMetres(m, stc, proj_shadow_res));
}

// The five tap projector PCF with the bias above. m: the map's matrix, pm: its plane matrix
// (fs_shadow_plane_matrix), pos and norm: the receiver, view space.
float pcfSpotShadow(sampler2DShadow shadowMap, mat4 m, mat4 pm, vec4 stc, vec3 pos, vec3 norm)
{
#if defined(SPOT_SHADOW)
    if (fsOutsideSpotMap(stc))
    {
        return 1.0;
    }
    float z_bias = FS_SPOT_BIAS_TEXELS * fsSpotTexelMetres(m, stc, proj_shadow_res) * fsSpotDepthPerMetre(m, stc);
    stc.xyz /= stc.w;
    stc.z -= z_bias;
    if (cube_snapshot != 0)
    {
        return texture(shadowMap, stc.xyz);
    }
    vec2 texel = 1.0 / proj_shadow_res;
    // each tap's reference lowered by how far the receiver's plane can rise toward the light across the
    // tap's offset and its 2x2 footprint, either way: a normal map tilts the plane, and no side is trusted
    vec2 slope = abs(pcfDepthGradient(pm, pos, norm)) * texel;
#define FS_SPOT_TAP(o) texture(shadowMap, vec3(stc.xy + (o) * texel, stc.z - min(dot(slope, abs(o) + 1.0), 1.0)))
    float shadow = FS_SPOT_TAP(vec2(0.0));
    shadow += FS_SPOT_TAP(vec2(2.0, 1.5)) + FS_SPOT_TAP(vec2(1.0, -1.5)) + FS_SPOT_TAP(vec2(-1.0, 1.5)) + FS_SPOT_TAP(vec2(-2.0, -1.5));
#undef FS_SPOT_TAP
    return shadow * 0.2;
#else
    return 1.0;
#endif
}
// </FS:Trish>

#if defined(PCSS_SHADOW)
// <Vulkanstorm> PCSS stage 1: rotated Poisson PCF with a receiver-plane depth bias.
// Compiled only into the deferred sun program (gDeferredSunProgram) when RenderShadowPCSS is on;
// every other consumer of this file gets the PCF above, unchanged. Licensed LGPL-2.1 or GPL-3.

// angular size of the shadowing light, L = 2 tan(half angle) (physical sun times the sky's
// sun_scale times RenderShadowPCSSLightSize); the penumbra width uses it from stage 2 on
uniform float shadow_light_size;

#define PCSS_PCF_TAPS   12
#define PCSS_PCF_RADIUS 1.5     // kernel radius in shadow map texels
// <FS:Trish> the tangent step is PCF_RPDB_STEP, see pcssDepthGradient
//#define PCSS_PLANE_STEP 0.05    // metres: tangent step that measures the receiver plane
// </FS:Trish>
//#define PCSS_RPDB_MAX   0.004   // cap of the receiver-plane bias, shadow depth units
#define PCSS_RPDB_MAX   1.0     // <FS:Trish/> only a guard: pcfDepthGradient caps the slope, the same in every cascade
#define PCSS_GRAD_MAX   1.0e4   // depth gradient used where the plane is edge-on to the light

// Best-candidate Poisson disk, mean at the centre, farthest point on the unit circle:
// gen_poisson_disk.py 12 (a Vulkanstorm tool, not part of this tree)
const vec2 pcss_poisson12[12] = vec2[12](
    vec2(-0.789262,  0.127632),
    vec2( 0.406628, -0.132460),
    vec2(-0.032561,  0.702528),
    vec2(-0.350013, -0.648809),
    vec2( 0.580484,  0.508811),
    vec2(-0.653347,  0.747330),
    vec2( 0.265165, -0.741572),
    vec2(-0.182968,  0.036783),
    vec2(-0.897737, -0.440532),
    vec2( 0.819877,  0.077022),
    vec2( 0.186699,  0.290105),
    vec2( 0.647037, -0.526838));

// interleaved gradient noise (Jimenez 2014) of the pixel: the kernel's rotation
float pcssNoise(vec2 frag)
{
    return fract(52.9829189 * fract(0.06711056 * frag.x + 0.00583715 * frag.y));
}

// Receiver plane in shadow texture space: d(depth)/d(uv) of the surface (view space position
// pos, normal norm) under the projective shadow matrix m, from two tangent steps. c is the
// pixel's own projected and divided position.
// <FS:Trish> The same plane as the PCF's (pcfDepthGradient, the same 5 cm step), capped; every
// caller takes its absolute value, which the PCF's already is.
//vec2 pcssDepthGradient(mat4 m, vec3 pos, vec3 norm, vec3 c)
//{
//    if (dot(norm, norm) < 1.0e-8)
//    {
//        return vec2(0.0); // no normal (sky): constant bias only
//    }
//    vec3 n = normalize(norm);
//    vec3 t1 = normalize(cross(n, abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
//    vec3 t2 = cross(n, t1);
//    vec4 a = m * vec4(pos + t1 * PCSS_PLANE_STEP, 1.0);
//    vec4 b = m * vec4(pos + t2 * PCSS_PLANE_STEP, 1.0);
//    vec3 d1 = a.xyz / a.w - c;
//    vec3 d2 = b.xyz / b.w - c;
//    float det = d1.x * d2.y - d1.y * d2.x;
//    if (abs(det) < 1.0e-14)
//    {
//        return vec2(PCSS_GRAD_MAX);
//    }
//    vec2 g = vec2(d1.z * d2.y - d1.y * d2.z, d1.x * d2.z - d1.z * d2.x) / det;
//    return clamp(g, vec2(-PCSS_GRAD_MAX), vec2(PCSS_GRAD_MAX));
//}
// pm: the map's fs_shadow_plane_matrix (pcfDepthGradient, in closed form now)
//vec2 pcssDepthGradient(mat4 m, vec3 pos, vec3 norm, vec3 c)
//{
//    return min(pcfDepthGradient(m, pos, norm, c), vec2(PCSS_GRAD_MAX));
//}
vec2 pcssDepthGradient(mat4 pm, vec3 pos, vec3 norm)
{
    return min(abs(pcfDepthGradient(pm, pos, norm)), vec2(PCSS_GRAD_MAX));
}
// </FS:Trish>

// Fraction (0..1) of the kernel radius that keeps every tap, with its bilinear footprint,
// inside the map: the kernel shrinks towards the map's edges (the cascade blend hides it).
float pcssEdgeScale(vec2 uv, vec2 extent, vec2 texel)
{
    vec2 room = min(uv, vec2(1.0) - uv) - 0.5 * texel;
    return clamp(min(room.x / extent.x, room.y / extent.y), 0.0, 1.0);
}

// the kernel's per pixel rotation (cos, sin)
vec2 pcssRotation()
{
    float angle = 6.28318531 * pcssNoise(gl_FragCoord.xy);
    return vec2(cos(angle), sin(angle));
}

// 12 rotated Poisson taps through the compare sampler (each tap a hardware 2x2 PCF) over an
// ellipse of half axes extent (uv). c: divided position with the constant bias already added
// to its depth; grad: |receiver plane gradient|.
float pcssPCF(sampler2DShadow shadowMap, vec3 c, vec2 grad, vec2 extent, vec2 rot, float bias_limit)
{
    float shadow = 0.0;
    // <FS:Trish> Each tap is a hardware 2x2 comparison, whose farthest texel centre is up to a texel away on each axis:
    // the receiver plane is lowered for that too, as pcfShadow does, or a slanted lit surface failed it in stripes
    vec2 fs_fp = 1.0 / vec2(textureSize(shadowMap, 0));
    // </FS:Trish>
    for (int i = 0; i < PCSS_PCF_TAPS; ++i)
    {
        vec2 p = pcss_poisson12[i];
        vec2 off = vec2(rot.x * p.x - rot.y * p.y, rot.y * p.x + rot.x * p.y) * extent;
        //float rpdb = min(dot(grad, abs(off)), PCSS_RPDB_MAX);
        float rpdb = min(dot(grad, abs(off) + fs_fp), bias_limit); // <FS:Trish/> the 2x2 footprint
        shadow += texture(shadowMap, vec3(c.xy + off, c.z - rpdb));
    }
    return shadow * (1.0 / float(PCSS_PCF_TAPS));
}

// Fixed radius rotated PCF (stage 1): cascades 2-3, and everything without PCSS_SHADOW_FETCH.
// stc: projected, not yet divided; z_bias: the constant bias added to the reference depth.
// <FS:Trish> pm: the map's fs_shadow_plane_matrix, all the gradient needs of the matrix now
//float pcssPoissonPCF(sampler2DShadow shadowMap, mat4 m, vec4 stc, vec3 pos, vec3 norm, float z_bias, vec2 res)
float pcssPoissonPCF(sampler2DShadow shadowMap, mat4 pm, vec4 stc, vec3 pos, vec3 norm, float z_bias, vec2 res, float bias_limit)
// </FS:Trish>
{
    if (stc.w <= 0.0)
    {
        return 1.0; // behind the projector: the divide would mirror the map
    }
    stc.xyz /= stc.w;
    //vec2 grad = abs(pcssDepthGradient(m, pos, norm, stc.xyz));
    vec2 grad = abs(pcssDepthGradient(pm, pos, norm)); // <FS:Trish/>
    stc.z += z_bias;

    vec2 texel = 1.0 / res;
    vec2 extent = PCSS_PCF_RADIUS * texel;
    extent *= pcssEdgeScale(stc.xy, extent, texel);

    return pcssPCF(shadowMap, stc.xyz, grad, extent, pcssRotation(), bias_limit);
}

// <FS> 2026-12-19: Keep the projector entry point and its plane bias.
float pcssPoissonPCF(sampler2DShadow shadowMap, mat4 pm, vec4 stc, vec3 pos, vec3 norm, float z_bias, vec2 res)
{
    return pcssPoissonPCF(shadowMap, pm, stc, pos, norm, z_bias, res, PCSS_RPDB_MAX);
}

// A variable search disk can extend past the top of the receiver's arc.
// Even there the surface can only rise by the remaining height of the cap.
// Use the same bound for blocker classification and final comparison.
// 2026-12-19: the bound is the rise within the taps' reach (reach_uv, in the map's uv, footprint
// included), as pcfShadow measures it, not the whole cap. With the whole cap a head under a hat brim
// let a few centimetre wide kernel look up to a head's radius toward the light, past the brim, and
// its taps came out lit: bright patches inside the brim's shadow.
float fsSunPcssLimit(mat4 m, vec4 stc, vec3 norm, vec3 light_dir, float reach_uv)
{
    if (fs_rpdb_radius <= 0.0)
    {
        return PCSS_RPDB_MAX;
    }
    //float rise = fs_rpdb_radius * (1.0 - min(abs(dot(norm, light_dir)), 1.0));
    float w = abs(stc.w) > 1.0e-6 ? stc.w : 1.0e-6;
    float reach = reach_uv * abs(w) / max(length(vec3(m[0][0], m[1][0], m[2][0])), 1.0e-12); // metres across
    float cosine = min(abs(dot(norm, light_dir)), 1.0);
    float height = fs_rpdb_radius * cosine;
    float across = fs_rpdb_radius * sqrt(max(1.0 - cosine * cosine, 0.0));
    float d = min(across, reach);
    float rise2 = d * (2.0 * across - d);
    float rise = rise2 / max(sqrt(height * height + rise2) + height, 1.0e-8); // amd-ok: rise2 >= 0 as d <= across. r (1 - cos) once the reach passes the top
    return min(-fsShadowBiasDepth(rise, 0.0, m, stc, light_dir), PCSS_RPDB_MAX);
}
// </FS>

#if defined(PCSS_SHADOW_FETCH)
// Stage 2, contact hardening (sun cascades 0-1 and the spot shadows): a blocker search through a
// plain depth read of the same map (shadowDepthN, bound with a GL 3.3 sampler object that has
// compare mode off), then a penumbra from the blockers' distance and the light's size, then the
// rotated PCF above with that radius.
#if defined(SUN_SHADOW)
uniform sampler2D shadowDepth0;
uniform sampler2D shadowDepth1;
#endif
#if defined(SPOT_SHADOW)
uniform sampler2D shadowDepth4;
uniform sampler2D shadowDepth5;
uniform vec3 fs_spot_shadow_eye[2]; // <FS:Trish/> the two projectors' positions, view space (LLPipeline::bindDeferredShader)
#endif

#define PCSS_BLOCKER_DIST0     4.0   // metres: farthest blocker that softens cascade 0
#define PCSS_BLOCKER_DIST1     8.0   // metres: the same for cascade 1
#define PCSS_BLOCKER_DIST_SPOT 4.0   // metres: the same for the spot shadows
#define PCSS_SPOT_LIGHT_SIZE   0.15  // metres: width of a projector's emitter
#define PCSS_PCF_RADIUS_MIN    1.0   // texels: narrowest PCF (contact)
#define PCSS_PCF_RADIUS_MAX    12.0  // texels at shadow resolution scale 1: widest PCF and search
#define PCSS_SEARCH_RADIUS_MIN 2.0   // texels: narrowest blocker search
#define PCSS_SCALE_STEP        0.25  // metres: step that measures the map's scale at the pixel

// texture space position (uv, depth) of a view space point
vec3 pcssProject(mat4 m, vec3 p)
{
    vec4 s = m * vec4(p, 1.0);
    return s.xyz / s.w;
}

// uv per metre, per map axis, across the light ray dir at pos (c: pos projected): the bounding
// box of the image of a unit disc perpendicular to the ray, so right for warped and perspective maps
vec2 pcssUVScale(mat4 m, vec3 pos, vec3 c, vec3 dir)
{
    vec3 t1 = normalize(cross(dir, abs(dir.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 t2 = cross(dir, t1);
    vec2 a = (pcssProject(m, pos + t1 * PCSS_SCALE_STEP).xy - c.xy) / PCSS_SCALE_STEP;
    vec2 b = (pcssProject(m, pos + t2 * PCSS_SCALE_STEP).xy - c.xy) / PCSS_SCALE_STEP;
    return vec2(length(vec2(a.x, b.x)), length(vec2(a.y, b.y)));
}

// the map's resolution scale (RenderShadowResolutionScale): its width over the screen's
float pcssResScale(vec2 res)
{
    return max(res.x / screen_res.x, 1.0);
}

vec2 pcssClampExtent(vec2 extent, vec2 texel, float lo, float hi)
{
    return clamp(extent, texel * lo, texel * hi);
}

// mean raw depth of the blockers within the search ellipse (half axes extent, uv), -1 if none:
// texels nearer the light than the receiver plane at the tap, less the bias
float pcssBlockerDepth(sampler2D depthMap, vec3 c, float z_bias, vec2 grad, vec2 extent, vec2 rot, float bias_limit)
{
    // the centre first: the disk has no tap there, and a thin caster right under the
    // receiver would otherwise slip between the taps of a wide search and read as lit
    float sum = 0.0;
    float count = 0.0;
    vec2 fs_fp = 0.5 / vec2(textureSize(depthMap, 0)); // <FS:Trish/> the nearest texel centre, up to half a texel away
    float centre = texture(depthMap, c.xy).r;
    //if (centre < c.z + z_bias)
    if (centre < c.z + z_bias - min(dot(grad, fs_fp), bias_limit)) // <FS:Trish/>
    {
        sum += centre;
        count += 1.0;
    }
    for (int i = 0; i < PCSS_PCF_TAPS; ++i)
    {
        vec2 p = pcss_poisson12[i];
        vec2 off = vec2(rot.x * p.x - rot.y * p.y, rot.y * p.x + rot.x * p.y) * extent;
        float d = texture(depthMap, c.xy + off).r;
        //if (d < c.z + z_bias - min(dot(grad, abs(off)), PCSS_RPDB_MAX))
        if (d < c.z + z_bias - min(dot(grad, abs(off) + fs_fp), bias_limit)) // <FS:Trish/>
        {
            sum += d;
            count += 1.0;
        }
    }
    return count > 0.0 ? sum / count : -1.0;
}

// Sun cascade with contact hardening. light_dir: towards the light; d_max: farthest blocker.
// Penumbra (full width, metres on the receiver) = blocker distance * light size; the PCF disc
// takes that width as its diameter, which gives a disc light's edge profile.
// <FS:Trish> FSRenderShadowBiasMetric: bias_m, the cascade's fs_shadow_bias_metres
//float pcssSunContactShadow(sampler2DShadow shadowMap, sampler2D depthMap, mat4 m, vec4 stc, vec3 pos, vec3 norm, vec3 light_dir, float d_max)
// pm: the cascade's fs_shadow_plane_matrix (pcssDepthGradient)
float pcssSunContactShadow(sampler2DShadow shadowMap, sampler2D depthMap, mat4 m, vec4 stc, vec3 pos, vec3 norm, vec3 light_dir, float d_max, float bias_m, mat4 pm)
// </FS:Trish>
{
    //float bias_limit = fsSunPcssLimit(m, stc, norm, light_dir); // <FS/>
    vec3 c = stc.xyz / stc.w;
    //vec2 grad = abs(pcssDepthGradient(m, pos, norm, c));
    vec2 grad = abs(pcssDepthGradient(pm, pos, norm)); // <FS:Trish/>
    // <FS:Trish> FSRenderShadowBiasMetric
    //float z_bias = shadow_bias * 2.0;
    float z_bias = fsShadowBiasDepth(bias_m, shadow_bias * 2.0, m, stc, light_dir);
    // </FS:Trish>
    vec2 texel = 1.0 / shadow_res;
    float r_max = PCSS_PCF_RADIUS_MAX * pcssResScale(shadow_res);
    vec2 rot = pcssRotation();

    vec2 s_uv = pcssUVScale(m, pos, c, light_dir);
    float s_z = abs(pcssProject(m, pos + light_dir * PCSS_SCALE_STEP).z - c.z) / PCSS_SCALE_STEP;

    vec2 search = pcssClampExtent(s_uv * shadow_light_size * d_max, texel, PCSS_SEARCH_RADIUS_MIN, r_max);
    search *= pcssEdgeScale(c.xy, search, texel);
    float bias_limit = fsSunPcssLimit(m, stc, norm, light_dir, max(search.x, search.y) + 0.5 * texel.x); // <FS:Trish/> the search's reach
    float z_blocker = pcssBlockerDepth(depthMap, c, z_bias, grad, search, rot, bias_limit);
    if (z_blocker < 0.0)
    {
        // no blocker in the search: one comparison tap at the centre still catches a caster
        // thinner than the search taps' spacing inside the bilinear footprint
        //return texture(shadowMap, vec3(c.xy, c.z + z_bias));
        //return texture(shadowMap, vec3(c.xy, c.z + z_bias - min(dot(grad, texel), bias_limit))); // <FS:Trish/> its 2x2 footprint
        return texture(shadowMap, vec3(c.xy, c.z + z_bias - min(dot(grad, texel), fsSunPcssLimit(m, stc, norm, light_dir, texel.x)))); // <FS:Trish/> its 2x2 footprint, and the rise within it
    }

    float w_world = max(c.z - z_blocker, 0.0) / max(s_z, 1.0e-8) * shadow_light_size;
    vec2 extent = pcssClampExtent(0.5 * w_world * s_uv, texel, PCSS_PCF_RADIUS_MIN, r_max);
    extent *= pcssEdgeScale(c.xy, extent, texel);
    //return pcssPCF(shadowMap, vec3(c.xy, c.z + z_bias), grad, extent, rot, bias_limit);
    return pcssPCF(shadowMap, vec3(c.xy, c.z + z_bias), grad, extent, rot, fsSunPcssLimit(m, stc, norm, light_dir, max(extent.x, extent.y) + texel.x)); // <FS:Trish/> the filter's reach
}

// a projector's position in view space: the point its matrix maps to x = y = w = 0
vec3 pcssProjectorEye(mat4 m)
{
    vec4 r0 = vec4(m[0][0], m[1][0], m[2][0], m[3][0]);
    vec4 r1 = vec4(m[0][1], m[1][1], m[2][1], m[3][1]);
    vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
    mat3 rows_t = mat3(r0.xyz, r1.xyz, r3.xyz); // its columns are the rows
    return -vec3(r0.w, r1.w, r3.w) * inverse(rows_t);
}

// Spot shadow with contact hardening, the textbook perspective form: an emitter of width
// PCSS_SPOT_LIGHT_SIZE at the projector, blockers at linear distance d_b, receiver at d_r:
// penumbra (full width, metres on the receiver) = PCSS_SPOT_LIGHT_SIZE * (d_r - d_b) / d_b.
// <FS:Trish> eye: the projector's position in view space (pcssProjectorEye of m), from the CPU,
// which knows it: a 3 x 3 inverse per pixel per projector before
//float pcssSpotContactShadow(sampler2DShadow shadowMap, sampler2D depthMap, mat4 m, vec4 stc, vec3 pos, vec3 norm, float bias_scale)
// pm: the map's fs_shadow_plane_matrix (pcssDepthGradient)
float pcssSpotContactShadow(sampler2DShadow shadowMap, sampler2D depthMap, mat4 m, vec4 stc, vec3 pos, vec3 norm, float bias_scale, vec3 eye, mat4 pm)
// </FS:Trish>
{
    // <FS:Trish> Outside the projector's map, see fsOutsideSpotMap
    //if (stc.w <= 0.0)
    //{
    //    return 1.0; // behind the projector: the divide would mirror the map, clamp(d_b) inverts
    //}
    if (fsOutsideSpotMap(stc))
    {
        return 1.0;
    }
    // </FS:Trish>
    vec3 c = stc.xyz / stc.w;
    float d_r = stc.w;                       // linear distance along the projector's axis
    //vec2 grad = abs(pcssDepthGradient(m, pos, norm, c));
    vec2 grad = abs(pcssDepthGradient(pm, pos, norm)); // <FS:Trish/>
    //float z_bias = spot_shadow_bias * bias_scale;
    float z_bias = -FS_SPOT_BIAS_TEXELS * fsSpotTexelMetres(m, stc, proj_shadow_res) * fsSpotDepthPerMetre(m, stc); // <FS:Trish/> in metres, see pcfSpotShadow
    vec2 texel = 1.0 / proj_shadow_res;
    float r_max = PCSS_PCF_RADIUS_MAX * pcssResScale(proj_shadow_res);
    vec2 rot = pcssRotation();

    //vec3 eye = pcssProjectorEye(m); // <FS:Trish/> a parameter now
    vec2 s_uv = pcssUVScale(m, pos, c, normalize(eye - pos));
    // texture z (before the divide) at the projector itself: linearises a raw depth below
    float z_eye = m[0][2] * eye.x + m[1][2] * eye.y + m[2][2] * eye.z + m[3][2];

    float d_near = max(d_r - PCSS_BLOCKER_DIST_SPOT, 0.25 * d_r);
    vec2 search = pcssClampExtent(s_uv * PCSS_SPOT_LIGHT_SIZE * (d_r - d_near) / d_near, texel, PCSS_SEARCH_RADIUS_MIN, r_max);
    search *= pcssEdgeScale(c.xy, search, texel);
    float z_blocker = pcssBlockerDepth(depthMap, c, z_bias, grad, search, rot, PCSS_RPDB_MAX);
    if (z_blocker < 0.0)
    {
        // no blocker in the search: one comparison tap at the centre still catches a caster
        // thinner than the search taps' spacing inside the bilinear footprint
        return texture(shadowMap, vec3(c.xy, c.z + z_bias));
    }

    // along the ray eye + s (pos - eye): w = s d_r and z = z_eye + s (stc.z - z_eye); z / w = z_blocker
    // (z_eye and the denominator share their sign: negative for a GL style projection)
    float denom = z_blocker * d_r - stc.z + z_eye;
    float d_b = abs(denom) > 1.0e-7 ? z_eye * d_r / denom : d_r;
    d_b = clamp(d_b, 1.0e-3, d_r);
    float w_world = PCSS_SPOT_LIGHT_SIZE * (d_r - d_b) / d_b;
    vec2 extent = pcssClampExtent(0.5 * w_world * s_uv, texel, PCSS_PCF_RADIUS_MIN, r_max);
    extent *= pcssEdgeScale(c.xy, extent, texel);
    return pcssPCF(shadowMap, vec3(c.xy, c.z + z_bias), grad, extent, rot, PCSS_RPDB_MAX);
}
#endif // PCSS_SHADOW_FETCH

// sun cascade index (0-3): the constant bias as pcfShadow applies it, and the map's own size
// (the far cascades can be smaller than the near ones)
float pcssShadow(sampler2DShadow shadowMap, int index, vec4 stc, vec3 pos, vec3 norm)
{
    // <FS:Trish> FSRenderShadowBiasMetric
    //return pcssPoissonPCF(shadowMap, shadow_matrix[index], stc, pos, norm, shadow_bias * 2.0, vec2(textureSize(shadowMap, 0)));
    float z_bias = fsShadowBiasDepth(fs_shadow_bias_metres[index], shadow_bias * 2.0, shadow_matrix[index], stc, fsShadowLightDir());
    //return pcssPoissonPCF(shadowMap, shadow_matrix[index], stc, pos, norm, z_bias, vec2(textureSize(shadowMap, 0)));
    //float bias_limit = fsSunPcssLimit(shadow_matrix[index], stc, norm, fsShadowLightDir());
    float bias_limit = fsSunPcssLimit(shadow_matrix[index], stc, norm, fsShadowLightDir(), (PCSS_PCF_RADIUS + 1.0) / float(textureSize(shadowMap, 0).x)); // the filter's reach and its 2x2 footprint
    return pcssPoissonPCF(shadowMap, fs_shadow_plane_matrix[index], stc, pos, norm, z_bias, vec2(textureSize(shadowMap, 0)), bias_limit);
    // </FS:Trish>
}

// spot shadow index (4-5): the constant bias as pcfSpotShadow applies it
float pcssSpotShadow(sampler2DShadow shadowMap, int index, vec4 stc, vec3 pos, vec3 norm, float bias_scale)
{
    // <FS:Trish> Outside the projector's map, see fsOutsideSpotMap
    if (fsOutsideSpotMap(stc))
    {
        return 1.0;
    }
    // </FS:Trish>
    //return pcssPoissonPCF(shadowMap, shadow_matrix[index], stc, pos, norm, spot_shadow_bias * bias_scale, proj_shadow_res);
    // <FS:Trish> the constant bias in metres, see pcfSpotShadow
    //return pcssPoissonPCF(shadowMap, fs_shadow_plane_matrix[index], stc, pos, norm, spot_shadow_bias * bias_scale, proj_shadow_res);
    float fs_z_bias = -FS_SPOT_BIAS_TEXELS * fsSpotTexelMetres(shadow_matrix[index], stc, proj_shadow_res) * fsSpotDepthPerMetre(shadow_matrix[index], stc);
    return pcssPoissonPCF(shadowMap, fs_shadow_plane_matrix[index], stc, pos, norm, fs_z_bias, proj_shadow_res);
    // </FS:Trish>
}
// </Vulkanstorm>
#endif

// Smooth fade (fsShadowFadeF.glsl): a fade at the far end of the range and dithered cascade
// transitions. Without it the blend fractions pass through unchanged.
#if defined(FS_SHADOW_EDGE_FADE)
float fsCascadeFadeOut(float t);
float fsCascadeFadeIn(float f);
float fsShadowEdgeFade(float shadow, float z);
#define FS_CASCADE_FADE_OUT(t) fsCascadeFadeOut(t)
#define FS_CASCADE_FADE_IN(f) fsCascadeFadeIn(f)
#else
#define FS_CASCADE_FADE_OUT(t) (t)
#define FS_CASCADE_FADE_IN(f) (f)
#endif

// <FS> 2026-12-19: Fade normalized visibility toward full light only once.
// Adding the ramp before normalization could nearly double direct sunlight.
#if defined(SUN_SHADOW) && !defined(FS_SHADOW_EDGE_FADE)
float fsShadowLinearFade(float shadow, float z)
{
    //shadow += max((pos.z+shadow_clip.z)/(shadow_clip.z-shadow_clip.w)*2.0-1.0, 0.0);
    if (fs_shadow_no_fade != 0)
    {
        return shadow;
    }
    float span = max(shadow_clip.w - shadow_clip.z, 1.0e-6);
    float fade = clamp(1.0 - 2.0 * (z + shadow_clip.w) / span, 0.0, 1.0);
    return mix(shadow, 1.0, fade);
}
#endif
// </FS>

float sampleDirectionalShadow(vec3 pos, vec3 norm, vec2 pos_screen)
{
#if defined(SUN_SHADOW)
    float shadow = 0.0f;
    vec3 light_dir = normalize((sun_up_factor == 1) ? sun_dir : moon_dir);

    float dp_directional_light = max(0.0, dot(norm.xyz, light_dir));
          dp_directional_light = clamp(dp_directional_light, 0.0, 1.0);

    vec3 shadow_pos = pos.xyz;

    vec3 offset = light_dir.xyz * (1.0 - dp_directional_light);

    shadow_pos += offset * shadow_offset * 2.0;

    vec4 spos = vec4(shadow_pos.xyz, 1.0);

    if (spos.z > -shadow_clip.w)
    {
        vec4 lpos;
        // <FS:Trish> FSRenderShadowCascadeBand
        //vec4 near_split = shadow_clip*-0.75;
        //vec4 far_split = shadow_clip*-1.25;
        float fs_band = fsShadowCascadeBand();
        vec4 near_split = shadow_clip*-(1.0 - fs_band);
        vec4 far_split = shadow_clip*-(1.0 + fs_band);
        // </FS:Trish>
        vec4 transition_domain = near_split-far_split;
        float weight = 0.0;

        if (spos.z < near_split.z)
        {
            lpos = shadow_matrix[3]*spos;

            float w = 1.0;
            w -= FS_CASCADE_FADE_IN(max(spos.z-far_split.z, 0.0)/transition_domain.z);
            //w = clamp(w, 0.0, 1.0);
            w = clamp(w, 0.0, 1.0); // <FS:Trish/> closely spaced splits overlap their bands and pushed w below 0, so the weights could sum to 0
            // <FS:Trish> Under the cascade dither one of the two overlapping cascades weighs exactly 0:
            // skip its lookup (up to 25 taps) instead of multiplying it by 0. The same sum.
            if (w != 0.0)
            {
#if defined(PCSS_SHADOW)
                float contrib = pcssShadow(shadowMap3, 3, lpos, spos.xyz, norm)*w;
#else
                //float contrib = pcfShadow(shadowMap3, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap3, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[3], spos.xyz, fs_shadow_bias_metres[3], fs_shadow_plane_matrix[3])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#endif
                //if (contrib > 0)
                {
                    shadow += contrib;
                    weight += w;
                }
            }
            // </FS:Trish>
        }

        if (spos.z < near_split.y && spos.z > far_split.z)
        {
            lpos = shadow_matrix[2]*spos;

            float w = 1.0;
            w -= FS_CASCADE_FADE_IN(max(spos.z-far_split.y, 0.0)/transition_domain.y);
            w -= FS_CASCADE_FADE_OUT(max(near_split.z-spos.z, 0.0)/transition_domain.z);
            //w = clamp(w, 0.0, 1.0);
            w = clamp(w, 0.0, 1.0); // <FS:Trish/> closely spaced splits overlap their bands and pushed w below 0, so the weights could sum to 0
            // <FS:Trish> Under the cascade dither one of the two overlapping cascades weighs exactly 0:
            // skip its lookup (up to 25 taps) instead of multiplying it by 0. The same sum.
            if (w != 0.0)
            {
#if defined(PCSS_SHADOW)
                float contrib = pcssShadow(shadowMap2, 2, lpos, spos.xyz, norm)*w;
#else
                //float contrib = pcfShadow(shadowMap2, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap2, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[2], spos.xyz, fs_shadow_bias_metres[2], fs_shadow_plane_matrix[2])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#endif
                //if (contrib > 0)
                {
                    shadow += contrib;
                    weight += w;
                }
            }
            // </FS:Trish>
        }

        if (spos.z < near_split.x && spos.z > far_split.y)
        {
            lpos = shadow_matrix[1]*spos;

            float w = 1.0;
            w -= FS_CASCADE_FADE_IN(max(spos.z-far_split.x, 0.0)/transition_domain.x);
            w -= FS_CASCADE_FADE_OUT(max(near_split.y-spos.z, 0.0)/transition_domain.y);
            //w = clamp(w, 0.0, 1.0);
            w = clamp(w, 0.0, 1.0); // <FS:Trish/> closely spaced splits overlap their bands and pushed w below 0, so the weights could sum to 0
            // <FS:Trish> Under the cascade dither one of the two overlapping cascades weighs exactly 0:
            // skip its lookup (up to 25 taps) instead of multiplying it by 0. The same sum.
            if (w != 0.0)
            {
#if defined(PCSS_SHADOW) && defined(PCSS_SHADOW_FETCH)
                float contrib = pcssSunContactShadow(shadowMap1, shadowDepth1, shadow_matrix[1], lpos, spos.xyz, norm, light_dir, PCSS_BLOCKER_DIST1, fs_shadow_bias_metres[1], fs_shadow_plane_matrix[1])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#elif defined(PCSS_SHADOW)
                float contrib = pcssShadow(shadowMap1, 1, lpos, spos.xyz, norm)*w;
#else
                //float contrib = pcfShadow(shadowMap1, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap1, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[1], spos.xyz, fs_shadow_bias_metres[1], fs_shadow_plane_matrix[1])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#endif
                //if (contrib > 0)
                {
                    shadow += contrib;
                    weight += w;
                }
            }
            // </FS:Trish>
        }

        if (spos.z > far_split.x)
        {
            lpos = shadow_matrix[0]*spos;

            float w = 1.0;
            w -= FS_CASCADE_FADE_OUT(max(near_split.x-spos.z, 0.0)/transition_domain.x);
            //w = clamp(w, 0.0, 1.0);
            w = clamp(w, 0.0, 1.0); // <FS:Trish/> closely spaced splits overlap their bands and pushed w below 0, so the weights could sum to 0
            // <FS:Trish> Under the cascade dither one of the two overlapping cascades weighs exactly 0:
            // skip its lookup (up to 25 taps) instead of multiplying it by 0. The same sum.
            if (w != 0.0)
            {
#if defined(PCSS_SHADOW) && defined(PCSS_SHADOW_FETCH)
                float contrib = pcssSunContactShadow(shadowMap0, shadowDepth0, shadow_matrix[0], lpos, spos.xyz, norm, light_dir, PCSS_BLOCKER_DIST0, fs_shadow_bias_metres[0], fs_shadow_plane_matrix[0])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#elif defined(PCSS_SHADOW)
                float contrib = pcssShadow(shadowMap0, 0, lpos, spos.xyz, norm)*w;
#else
                //float contrib = pcfShadow(shadowMap0, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap0, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[0], spos.xyz, fs_shadow_bias_metres[0], fs_shadow_plane_matrix[0])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
#endif
                //if (contrib > 0)
                {
                    shadow += contrib;
                    weight += w;
                }
            }
            // </FS:Trish>
        }

        //shadow /= weight;
        shadow = weight > 0.0 ? shadow / weight : 1.0; // <FS:Trish/> no NaN when no cascade weighed in
#if defined(FS_SHADOW_EDGE_FADE)
        // <FS:Trish> FSRenderShadowFitDepth: the fade is kept while the fit cuts the range, shortened to start
        // past what is in view (fs_shadow_fade_length, FSShadowDepthFit::fadeLength). Skipped, a read back a
        // few frames old ended the shadows at a hard line across the ground.
        shadow = fsShadowEdgeFade(shadow, spos.z); // replaces the linear ramp over the far half of cascade 3
        // </FS:Trish>
#else
        shadow = fsShadowLinearFade(shadow, spos.z); // <FS/>
#endif
    }
    else
    {
        return 1.0f; // lit beyond the far split...
    }
    //shadow = min(dp_directional_light,shadow);
    return shadow;
#else
    return 1.0;
#endif
}

// <FS:Trish> sampleDirectionalShadow for a receiver of known curvature: radius in metres, 0 for flat or
// unknown (fsDepthSlopeNormal measures it). Both PCF and PCSS limit the bias on curved sun receivers.
float fsSampleDirectionalShadowCurved(vec3 pos, vec3 norm, vec2 pos_screen, float radius)
{
    fs_rpdb_radius = radius;
    float shadow = sampleDirectionalShadow(pos, norm, pos_screen);
    fs_rpdb_radius = 0.0;
    return shadow;
}
// </FS:Trish>

// <FS:Trish> Cheap particles (FSRenderCheapParticles, alphaF.glsl): the sun shadow of a particle from
// one hardware filtered tap (2x2 compare) of the cascade the point lies in, instead of the PCF taps
// over up to two cascades. Soft fog needs the shade, not its edge: an unshadowed fog bank would glow
// in the shadow of a building. The offset, bias and range end are those of sampleDirectionalShadow.
float fsSampleDirectionalShadowCheap(vec3 pos, vec3 norm)
{
#if defined(SUN_SHADOW)
    vec3 light_dir = normalize((sun_up_factor == 1) ? sun_dir : moon_dir);
    float dp_directional_light = clamp(dot(norm.xyz, light_dir), 0.0, 1.0);
    vec4 spos = vec4(pos.xyz + light_dir * (1.0 - dp_directional_light) * shadow_offset * 2.0, 1.0);

    if (spos.z <= -shadow_clip.w)
    {
        return 1.0; // lit beyond the far split, as there
    }

    // the cascade whose blend weight is largest at this depth: the transitions are centred on the splits
    vec4 lpos;
    float shadow;
    if (spos.z > -shadow_clip.x)
    {
        lpos = shadow_matrix[0] * spos;
        shadow = texture(shadowMap0, vec3(lpos.xy / lpos.w, lpos.z / lpos.w
                         + fsShadowBiasDepth(fs_shadow_bias_metres[0], shadow_bias * 2.0, shadow_matrix[0], lpos, light_dir)));
    }
    else if (spos.z > -shadow_clip.y)
    {
        lpos = shadow_matrix[1] * spos;
        shadow = texture(shadowMap1, vec3(lpos.xy / lpos.w, lpos.z / lpos.w
                         + fsShadowBiasDepth(fs_shadow_bias_metres[1], shadow_bias * 2.0, shadow_matrix[1], lpos, light_dir)));
    }
    else if (spos.z > -shadow_clip.z)
    {
        lpos = shadow_matrix[2] * spos;
        shadow = texture(shadowMap2, vec3(lpos.xy / lpos.w, lpos.z / lpos.w
                         + fsShadowBiasDepth(fs_shadow_bias_metres[2], shadow_bias * 2.0, shadow_matrix[2], lpos, light_dir)));
    }
    else
    {
        lpos = shadow_matrix[3] * spos;
        shadow = texture(shadowMap3, vec3(lpos.xy / lpos.w, lpos.z / lpos.w
                         + fsShadowBiasDepth(fs_shadow_bias_metres[3], shadow_bias * 2.0, shadow_matrix[3], lpos, light_dir)));
    }
#if defined(FS_SHADOW_EDGE_FADE)
    shadow = fsShadowEdgeFade(shadow, spos.z); // kept while the fit cuts the range, as there
#else
    shadow = fsShadowLinearFade(shadow, spos.z);
#endif
    return clamp(shadow, 0.0, 1.0);
#else
    return 1.0;
#endif
}
// </FS:Trish>

// <FS:Trish> The first two projectors use the same receiver offset and distance fade. Compute
// those once in the lighting pass, rather than once for each occupied shadow slot.
float fsSpotShadowFade(vec3 pos)
{
    // Euclidean distance gives a camera-direction-independent fade over the last 20% of reach.
    // This replaces the sun-cascade-based fade. (From Vulkanstorm, by Anne Skydancer.)
    float reach = spot_shadow_reach > 1.0 ? spot_shadow_reach : 128.0;
    return clamp((reach - length(pos)) / (0.2 * reach), 0.0, 1.0);
}

float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 pos_screen, float fade)
{
#if defined(SPOT_SHADOW)
    //vec4 spos = vec4(pos,1.0);
    if (fade <= 0.0)
    {
        return 1.0;
    }
    // the normal offset of this projector, which the callers no longer add (see fsSpotNormalOffset)
    vec4 spos = vec4(pos + norm * fsSpotNormalOffset(shadow_matrix[index == 0 ? 4 : 5], pos), 1.0);
// </FS:Trish>

    float shadow;
    vec4 lpos;
    if (index == 0)
    {
        lpos = shadow_matrix[4]*spos;
#if defined(PCSS_SHADOW) && defined(PCSS_SHADOW_FETCH)
        // <FS:Trish> The projector's position and plane matrix from uniforms
        //shadow = pcssSpotContactShadow(shadowMap4, shadowDepth4, shadow_matrix[4], lpos, spos.xyz, norm, 0.8);
        shadow = pcssSpotContactShadow(shadowMap4, shadowDepth4, shadow_matrix[4], lpos, spos.xyz, norm, 0.8, fs_spot_shadow_eye[0], fs_shadow_plane_matrix[4]);
        // </FS:Trish>
#elif defined(PCSS_SHADOW)
        shadow = pcssSpotShadow(shadowMap4, 4, lpos, spos.xyz, norm, 0.8);
#else
        // <FS:Trish> The bias in metres and along the receiver's plane (pcfSpotShadow), which needs the matrices
        //shadow = pcfSpotShadow(shadowMap4, lpos, 0.8, spos.xy);
        shadow = pcfSpotShadow(shadowMap4, shadow_matrix[4], fs_shadow_plane_matrix[4], lpos, spos.xyz, norm);
        // </FS:Trish>
#endif
    }
    else
    {
        lpos = shadow_matrix[5]*spos;
#if defined(PCSS_SHADOW) && defined(PCSS_SHADOW_FETCH)
        // <FS:Trish> The projector's position and plane matrix from uniforms
        //shadow = pcssSpotContactShadow(shadowMap5, shadowDepth5, shadow_matrix[5], lpos, spos.xyz, norm, 0.8);
        shadow = pcssSpotContactShadow(shadowMap5, shadowDepth5, shadow_matrix[5], lpos, spos.xyz, norm, 0.8, fs_spot_shadow_eye[1], fs_shadow_plane_matrix[5]);
        // </FS:Trish>
#elif defined(PCSS_SHADOW)
        shadow = pcssSpotShadow(shadowMap5, 5, lpos, spos.xyz, norm, 0.8);
#else
        // <FS:Trish> The bias in metres and along the receiver's plane (pcfSpotShadow), which needs the matrices
        //shadow = pcfSpotShadow(shadowMap5, lpos, 0.8, spos.xy);
        shadow = pcfSpotShadow(shadowMap5, shadow_matrix[5], fs_shadow_plane_matrix[5], lpos, spos.xyz, norm);
        // </FS:Trish>
#endif
    }
    return mix(1.0, shadow, fade);
#else
    return 1.0;
#endif
}
