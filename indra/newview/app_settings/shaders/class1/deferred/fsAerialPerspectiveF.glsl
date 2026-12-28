/**
 * @file class1/deferred/fsAerialPerspectiveF.glsl
 * @brief FSRenderAerialPerspectiveLUT: the sky's haze toward a point from a table baked once per frame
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

// Aerial perspective table after Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique" (EGSR 2020, https://diglib7.eg.org/bitstream/handle/10.1111/cgf14050/v39i4pp013-022.pdf), section 5.3:
// the haze toward a point depends on the point alone for a given sky and sun, so it is baked once per frame into a
// small volume aligned to the camera's frustum and read with one trilinear lookup. The sky model stays Second
// Life's own: each texel is calcAtmosphericVars (atmosphericsFuncs.glsl) at the texel's position, converted as
// atmosFragLighting converts it (fsAerialPerspectiveBakeF.glsl, fsaerialperspective.cpp).
//
// Attached next to waterFogF.glsl while the global define FS_AERIAL_LUT is set (LLShaderMgr::attachShaderFeatures).
// Used by the haze pass (hazeF.glsl) and, through fsApplySkyAndWaterFog (waterFogF.glsl), by the forward alpha
// programs that pass the real sun or moon direction to calcAtmosphericVars (alphaF.glsl, pbralphaF.glsl,
// materialF.glsl). Fullbright programs pass no light direction and so have no sun glow in their haze: they keep
// applySkyAndWaterFog and their own.
//
// The table:
//  - columns and rows: the main camera's screen, uv 0 and 1 on the first and last texels' centres;
//  - slices: distance from the camera along the column's ray, spread evenly in the haze's opacity
//    (1 - exp(-k t), k the mean extinction of the three channels): the attenuation is then linear from slice to
//    slice for that extinction and smooth for the other two, whatever the haze's density. Thin haze spreads them
//    evenly in distance. The last slice's centre is the distance of the frustum's far corners; past it, the last
//    slice (Hillaire);
//  - rgb: srgb_to_linear(additive * 2), before sky_hdr_scale; a: atten.r (all atmosFragLighting reads of it).
//
// The haze's sun glow is a pow of the angle to the light (glow.z, about 1 / angle for the default sky) and too
// sharp for the table near the light: where it changes by more than a fifth over one texel (fs_ap_grid.w times
// |glow.z| against the glow's own base, see fsaerialperspective.cpp) the caller evaluates the model per pixel.
// Everything else in it is smooth in the position, so with nothing else per pixel the table matches the per pixel
// model to well under a percent, and no dither is needed.
//
// Main view only: fs_ap.x is 0 in every other pass (reflection probes, water reflection, HUDs, impostors) and in
// programs that never get the uniforms, which then evaluate the model per pixel as before.

#ifdef FS_AERIAL_LUT

#if __VERSION__ >= 420
layout(binding = 45) uniform sampler3D fs_ap_volume;
#endif

uniform vec4 fs_ap;         // x: 1 while the table applies, y: distance of the last slice (m),
                            // z: extinction k the slices are spread by (per m, 0 for even spacing),
                            // w: 1 / (1 - exp(-k y)), or 1 / y for even spacing
uniform vec4 fs_ap_grid;    // columns, rows, slices, the glow's per pixel threshold per unit of |glow.z|
uniform vec4 fs_ap_proj;    // the main camera's projection: P[0][0], P[1][1], P[2][0], P[2][1]

// The sky's settings (atmosphericsFuncs.glsl, atmosphericsF.glsl)
uniform vec3  lightnorm;
uniform vec3  glow;
uniform float max_y;
uniform float sky_hdr_scale;
uniform int   sun_up_factor;
uniform vec3  sun_dir;      // view space, toward the light
uniform vec3  moon_dir;

// 1 - exp(-x), exact to float precision for small x as well
float fsAerialOneMinusExp(float x)
{
    return (x < 1e-3) ? x * (1.0 - 0.5 * x) : 1.0 - exp(-x);
}

// Where distance t (m) lies along the slices, 0 at the camera and 1 at the last slice
float fsAerialSliceOf(float t)
{
    return ((fs_ap.z > 0.0) ? fsAerialOneMinusExp(fs_ap.z * t) : t) * fs_ap.w;
}

// The inverse: the distance (m) at w along the slices
float fsAerialDistanceOf(float w)
{
    if (fs_ap.z <= 0.0)
    {
        return w / fs_ap.w;
    }
    float y = w / fs_ap.w;      // 1 - exp(-k t)
    float log_term = (y < 1e-3) ? y * (1.0 + 0.5 * y) : -log(max(1.0 - y, 1e-30));
    return log_term / fs_ap.z;
}

// Whether the table gives the haze toward view space position pos; if so, haze is the light it adds (linear, as
// atmosFragLighting adds it, sky_hdr_scale included) and atten what it leaves of the light behind it (atten.r)
bool fsAerialPerspective(vec3 pos, out vec3 haze, out float atten)
{
    haze = vec3(0.0);
    atten = 1.0;
#if __VERSION__ >= 420
    if (fs_ap.x < 0.5)
    {
        return false;
    }
    float vz = -pos.z;
    if (vz <= 1e-4)
    {
        return false;   // not in front of the camera, so not on the table
    }

    float d2 = dot(pos, pos);
    float inv_len = inversesqrt(d2);
    vec3 dir = pos * inv_len;

    // The glow's base as calcAtmosphericVars has it; near the light it is evaluated per pixel
    vec3 light_dir = (sun_up_factor == 1) ? sun_dir : moon_dir;
    float glow_base = 1.0 - dot(dir, lightnorm) * max(0.0, dot(light_dir, dir));
    if (glow_base < fs_ap_grid.w * abs(glow.z))
    {
        return false;
    }

    // calcAtmosphericVars holds the position to max_y above or below the camera: the same direction, closer
    float t = d2 * inv_len;
    float ay = abs(pos.y);
    if (ay > max_y)
    {
        t *= max_y / ay;
    }

    vec2 uv = (fs_ap_proj.xy * pos.xy / vz - fs_ap_proj.zw) * 0.5 + 0.5;
    vec3 cells = fs_ap_grid.xyz;
    vec3 tc = (clamp(vec3(uv, fsAerialSliceOf(t)), vec3(0.0), vec3(1.0)) * (cells - 1.0) + 0.5) / cells;
    vec4 v = textureLod(fs_ap_volume, tc, 0.0);
    haze = v.rgb * sky_hdr_scale;
    atten = v.a;
    return true;
#else
    return false;
#endif
}

#endif // FS_AERIAL_LUT
