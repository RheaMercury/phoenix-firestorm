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

bool fsIsNaN(float v); // <FS:Trish/> globalF.glsl: isnan that AMD keeps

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
uniform vec2 fs_spot_shadow_fade; // <FS:Trish/> metres from the camera: projector shadows fade out from x to y (FSShadowBias::bindSpotFade)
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

// <FS:Trish> Receiver plane bias of the sun and projector PCF taps. Each tap reads the map a texel or more away from
// the pixel, where a receiver slanted to the light is itself nearer the light; one depth bias big enough for that
// lifted every shadow off its caster. So each tap compares against its own reference: the receiver's depth carried
// along the receiver's plane to the tap.
// A projective map takes planes to planes, so in a map's texture space the receiver's depth is linear in uv. The
// receiver's plane (norm, -norm . pos) taken through pm = transpose(inverse(m)) (fs_shadow_plane_matrix, inverted on
// the CPU) is pl there, and the depth changes by -pl.x / pl.z per u and -pl.y / pl.z per v. That holds for the
// orthographic and the warped cascades alike, and the normal's length cancels.
// A plane edge on to the light (pl.z 0) has no finite slope, and a steep one would push the taps' references far
// behind the receiver, so the slope is capped at FS_RPDB_SLOPE_MAX metres along the light per metre across it, the
// same in every map. The caller gives the map's depth units per uv for a slope of 1 at the receiver: for a sun cascade
// (fsSunDepthPerUV) its width over its depth range, for a projector (pcfSpotShadow) its metres across per uv times its
// depth per metre there, as both change with the distance from the lamp.
// A plane is the wrong model where the receiver curves away within the taps' reach. At the edge of a head turned
// side on to the sun the plane is nearly parallel to the light, and the slope cap alone still lowered the reference
// by up to 30 times the reach: shadows that close above the receiver were ignored, and the rim came out sunlit
// inside a shadow. Where the deferred sun pass measured the receiver's curvature (fsSampleDirectionalShadowCurved,
// fsShadowSlopeF.glsl), the rise is bounded by a circular arc toward the light; flat and unknown receivers keep the
// plane.
#define FS_RPDB_SLOPE_MAX 30.0  // metres along the light per metre across it: lit ground down to a 2 degree sun
float fs_rpdb_radius = 0.0;     // metres: the receiver's radius of curvature, 0 for flat or unknown

// A sun cascade's depth units per uv for a slope of 1, from its plane matrix: row 0 of m is the light's right axis over
// the width, row 2 the light's axis over the depth range, and pm's rows are their inverses' columns. Orthographic maps
// only: in a projector's pm those rows hold where the lamp is from the camera, so the cap shrank as the camera left it.
float fsSunDepthPerUV(mat4 pm)
{
    return length(vec3(pm[0][0], pm[1][0], pm[2][0])) / max(length(vec3(pm[0][2], pm[1][2], pm[2][2])), 1.0e-12);
}

// The receiver's signed depth change per uv in the map that pm belongs to; pos and norm in view space.
// depth_per_uv: the map's depth units per uv for a slope of 1 at the receiver
vec2 fsReceiverDepthSlope(mat4 pm, vec3 pos, vec3 norm, float depth_per_uv)
{
    vec4 pl = pm * vec4(norm, -dot(norm, pos));
    float pz = abs(pl.z);
    // the steepest slope kept, in this map's units (see FS_RPDB_SLOPE_MAX)
    float g_max = FS_RPDB_SLOPE_MAX * depth_per_uv;
    if (!(pz >= 1.0e-12)) // also not a number
    {
        // edge on to the light, or no normal at all (water passes zero): that one gets no slope
        return norm == vec3(0.0) ? vec2(0.0) : vec2(g_max);
    }
    return clamp(pl.xy / pl.z, vec2(-g_max), vec2(g_max));
}
// </FS:Trish>

// <FS:Trish> FSRenderShadowBiasMetric: bias_m, the cascade's fs_shadow_bias_metres; pm: the cascade's
// fs_shadow_plane_matrix (fsReceiverDepthSlope)
//float pcfShadow(sampler2DShadow shadowMap, vec3 norm, vec4 stc, float bias_mul, vec2 pos_screen, vec3 light_dir)
float pcfShadow(sampler2DShadow shadowMap, vec3 norm, vec4 stc, float bias_mul, vec2 pos_screen, vec3 light_dir, mat4 m, vec3 pos, float bias_m, mat4 pm)
// </FS:Trish>
{
#if defined(SUN_SHADOW)
    float offset = shadow_bias * bias_mul;
    float fs_z_offset = fsShadowBiasDepth(bias_m, offset * 2.0, m, stc, light_dir); // <FS:Trish/> FSRenderShadowBiasMetric
    // <FS:Trish> Each tap's receiver plane bias is capped at a whole depth range (only a guard), or for a curved
    // receiver at how far the surface can rise toward the light within the taps' reach (see fs_rpdb_radius)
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
        float rise = rise2 / max(sqrt(height * height + rise2) + height, 1.0e-8); // amd-ok: rise2 >= 0 as d <= across
        fs_rpdb_max = min(rise * fs_zm, 1.0);
    }
    // </FS:Trish>
    stc.xyz /= stc.w;
    // <FS:Trish> FSRenderShadowBiasMetric: the cascade's bias in metres, or the offset as before (always in a probe capture)
    //stc.z += offset * 2.0;
    stc.z += fs_z_offset;
    // </FS:Trish>
    if (cube_snapshot != 0)
    {
        return texture(shadowMap, stc.xyz);
    }
    vec2 grad = fsReceiverDepthSlope(pm, pos, norm, fsSunDepthPerUV(pm)); // <FS:Trish/> receiver plane bias of the taps
    // Each map's own size: the far cascades can be smaller than the near ones
    vec2 res = vec2(textureSize(shadowMap, 0));
    vec2 texel = 1.0 / res;
    // <FS:Trish> No snap: x was floored onto the texel grid, so the taps filtered nothing across x and
    // the edge came in whole texel steps, which a per screen row jitter then dithered. Only a blur
    // of the light map (with SSAO) turned that back into a gradient; without it
    // shadow edges and soft shadows were hatched and speckled. Unsnapped, each tap's hardware 2x2
    // comparison interpolates across x as it does across y, and the kernel's result is smooth.
    //float x0 = stc.x;
    //stc.x = floor(stc.x*res.x + fract(pos_screen.y*res.y))/res.x; // add some chaotic jitter to X sample pos according to Y to disguise the snapping going on here
    // </FS:Trish>
    // <FS:Trish> 2026-12-19: the signed plane slope tells us which
    // corner of each bilinear footprint is nearest the light. Taking
    // absolute offsets biased both sides as if they ran uphill.
    vec2 f = fract(stc.xy * res - 0.5);
    // <FS:Trish> 2026-12-21: Water passes zero for the receiver normal. It has no
    // deferred shadow blur, and bright glints expose gaps in the rotated kernel.
    // Filter with [1 4 6 4 1] on each axis. Pair the six interpolated weights
    // into three bilinear coordinates per axis, all at the same receiver depth.
    if (all(equal(norm, vec3(0.0))))
    {
        vec2 lo = 5.0 - 4.0 * f;
        vec2 hi = 1.0 + 4.0 * f;
        vec2 base = stc.xy - f * texel;
        vec2 a = base - (1.0 + (1.0 - f) / lo) * texel;
        vec2 b = base + (0.4 + 0.2 * f) * texel;
        vec2 c = base + (2.0 + f / hi) * texel;
#define FS_WATER_ROW(ycoord) (lo.x * texture(shadowMap, vec3(a.x, ycoord, stc.z)) + 10.0 * texture(shadowMap, vec3(b.x, ycoord, stc.z)) + hi.x * texture(shadowMap, vec3(c.x, ycoord, stc.z)))
        return (lo.y * FS_WATER_ROW(a.y) + 10.0 * FS_WATER_ROW(b.y) + hi.y * FS_WATER_ROW(c.y)) / 256.0;
#undef FS_WATER_ROW
    }
    // </FS:Trish>
    vec2 slope = grad * texel;
    vec2 corner = step(vec2(0.0), slope);
    float centre = dot(slope, corner - f);
    // Never push a tap behind the receiver on an uncertain normal.
#define FS_PCF_REF(b) (stc.z - clamp((b), 0.0, fs_rpdb_max))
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

// pos moved by that offset, for the lookup. Not where it would leave the map: a point just inside the cone's edge counted
// as outside then, and stayed lit as a thin bright line along the edge, whatever blocked the light.
vec3 fsSpotReceiver(mat4 m, vec3 pos, vec3 norm)
{
    vec3 moved = pos + norm * fsSpotNormalOffset(m, pos);
    return fsOutsideSpotMap(m * vec4(moved, 1.0)) && !fsOutsideSpotMap(m * vec4(pos, 1.0)) ? pos : moved;
}

// The projector PCF with the bias above. m: the map's matrix, pm: its plane matrix
// (fs_shadow_plane_matrix), pos and norm: the receiver, view space.
float pcfSpotShadow(sampler2DShadow shadowMap, mat4 m, mat4 pm, vec4 stc, vec3 pos, vec3 norm)
{
#if defined(SPOT_SHADOW)
    if (fsOutsideSpotMap(stc))
    {
        return 1.0;
    }
    float depth_per_metre = fsSpotDepthPerMetre(m, stc);
    float z_bias = FS_SPOT_BIAS_TEXELS * fsSpotTexelMetres(m, stc, proj_shadow_res) * depth_per_metre;
    float depth_per_uv = fsSpotTexelMetres(m, stc, vec2(1.0)) * depth_per_metre; // metres across per uv
    stc.xyz /= stc.w;
    stc.z -= z_bias;
    if (cube_snapshot != 0)
    {
        return texture(shadowMap, stc.xyz);
    }
    vec2 texel = 1.0 / proj_shadow_res;
    // each tap's reference lowered by how far the receiver's plane can rise toward the light across the
    // tap's offset and its 2x2 footprint, either way: a normal map tilts the plane, and no side is trusted
    vec2 slope = abs(fsReceiverDepthSlope(pm, pos, norm, depth_per_uv)) * texel;
#define FS_SPOT_TAP(o) texture(shadowMap, vec3(stc.xy + (o) * texel, stc.z - min(dot(slope, abs(o) + 1.0), 1.0)))
    // The 3x3 tent of the sun's smooth filter in four bilinear taps: its weights (1-f, 2-f, 1+f, f) on each axis in
    // pairs. The five equal taps before it, up to two texels apart, drew the edge as steps.
    vec2 f = fract(stc.xy * proj_shadow_res - 0.5);
    vec2 lo = 3.0 - 2.0 * f;
    vec2 hi = 1.0 + 2.0 * f;
    vec2 a = -f - (1.0 - f) / lo;
    vec2 b = 1.0 - f + f / hi;
    float shadow = lo.x * lo.y * FS_SPOT_TAP(a) + hi.x * lo.y * FS_SPOT_TAP(vec2(b.x, a.y))
                 + lo.x * hi.y * FS_SPOT_TAP(vec2(a.x, b.y)) + hi.x * hi.y * FS_SPOT_TAP(b);
#undef FS_SPOT_TAP
    return shadow * 0.0625;
#else
    return 1.0;
#endif
}
// </FS:Trish>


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
                //float contrib = pcfShadow(shadowMap3, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap3, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[3], spos.xyz, fs_shadow_bias_metres[3], fs_shadow_plane_matrix[3])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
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
                //float contrib = pcfShadow(shadowMap2, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap2, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[2], spos.xyz, fs_shadow_bias_metres[2], fs_shadow_plane_matrix[2])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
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
                //float contrib = pcfShadow(shadowMap1, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap1, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[1], spos.xyz, fs_shadow_bias_metres[1], fs_shadow_plane_matrix[1])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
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
                //float contrib = pcfShadow(shadowMap0, norm, lpos, 1.0, pos_screen, light_dir)*w;
                float contrib = pcfShadow(shadowMap0, norm, lpos, 1.0, pos_screen, light_dir, shadow_matrix[0], spos.xyz, fs_shadow_bias_metres[0], fs_shadow_plane_matrix[0])*w; // <FS:Trish/> FSRenderShadowBiasMetric, the plane matrix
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
        // <FS:Trish> Lit when a cascade's matrix is unusable: the water's filter weights turn into NaN with it,
        // which its final clamp made the brightest value there is
        if (fsIsNaN(shadow))
        {
            shadow = 1.0;
        }
        // </FS:Trish>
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
// unknown (fsDepthSlopeNormal measures it). The PCF filter limits the bias on curved sun receivers.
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
    // By the distance from the camera, which doesn't change as the camera turns (FSShadowBias::bindSpotFade).
    // A program that doesn't set the range gets the default one.
    vec2 range = fs_spot_shadow_fade.y > fs_spot_shadow_fade.x && fs_spot_shadow_fade.x >= 0.0 ? fs_spot_shadow_fade : vec2(96.0, 128.0);
    return 1.0 - smoothstep(range.x, range.y, length(pos));
}

float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 pos_screen, float fade)
{
#if defined(SPOT_SHADOW)
    //vec4 spos = vec4(pos,1.0);
    float lit = 1.0;
    if (fade > 0.0) // past the fade the projector lights everything, no lookup needed
    {
        // the normal offset of this projector, which the callers no longer add (see fsSpotNormalOffset)
        vec4 spos = vec4(fsSpotReceiver(shadow_matrix[index == 0 ? 4 : 5], pos, norm), 1.0);
        // The bias in metres and along the receiver's plane (pcfSpotShadow), which needs the matrices
        //shadow = pcfSpotShadow(shadowMap4, lpos, 0.8, spos.xy);
        //shadow = pcfSpotShadow(shadowMap5, lpos, 0.8, spos.xy);
        lit = index == 0
            ? pcfSpotShadow(shadowMap4, shadow_matrix[4], fs_shadow_plane_matrix[4], shadow_matrix[4] * spos, spos.xyz, norm)
            : pcfSpotShadow(shadowMap5, shadow_matrix[5], fs_shadow_plane_matrix[5], shadow_matrix[5] * spos, spos.xyz, norm);
    }
    return 1.0 - fade * (1.0 - lit);
// </FS:Trish>
#else
    return 1.0;
#endif
}
