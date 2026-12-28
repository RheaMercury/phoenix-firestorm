/**
 * @file class1/deferred/fsAerialPerspectiveBakeF.glsl
 * @brief FSRenderAerialPerspectiveLUT: bakes the sky's haze into the main view's table (fsaerialperspective.cpp)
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

// Drawn over a grid of fs_ap_grid.x by fs_ap_grid.y pixels, one fragment per column of the table (see
// fsAerialPerspectiveF.glsl for its layout). Each fragment walks its column's slices and stores Second Life's own
// haze there, calcAtmosphericVars with the sun or moon direction the haze pass gives it, converted as
// atmosFragLighting converts it, into the RGBA16F 3D image fs_ap_out. Nothing is integrated: every texel stands on
// its own, so this is the per pixel model evaluated at the texel's position.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

layout(binding = 3, rgba16f) uniform writeonly image3D fs_ap_out;

uniform vec4 fs_ap_grid;    // columns, rows, slices, unused here
uniform vec4 fs_ap_proj;    // the main camera's projection: P[0][0], P[1][1], P[2][0], P[2][1]
uniform vec3 sun_dir;       // view space, toward the light
uniform vec3 moon_dir;
uniform int  sun_up_factor;

void calcAtmosphericVars(vec3 inPositionEye, vec3 light_dir, float ambFactor, out vec3 sunlit, out vec3 amblit, out vec3 additive, out vec3 atten);
vec3 srgb_to_linear(vec3 col);
float fsAerialDistanceOf(float w); // fsAerialPerspectiveF.glsl

void main()
{
    frag_color = vec4(0.0);
    ivec2 cell = ivec2(gl_FragCoord.xy);
    ivec3 cells = ivec3(fs_ap_grid.xyz);
    if (any(greaterThanEqual(cell, cells.xy)))
    {
        return;
    }

    // The column's ray: uv 0 and 1 on the first and last texels' centres, as the lookup reads them
    vec2 uv = vec2(cell) / vec2(max(cells.xy - 1, ivec2(1)));
    vec2 ndc = uv * 2.0 - 1.0;
    vec3 ray = normalize(vec3((ndc + fs_ap_proj.zw) / fs_ap_proj.xy, -1.0));

    vec3 light_dir = (sun_up_factor == 1) ? sun_dir : moon_dir;
    float last = float(max(cells.z - 1, 1));

    // At the camera: no haze, nothing dimmed (the model itself divides by the distance)
    imageStore(fs_ap_out, ivec3(cell, 0), vec4(0.0, 0.0, 0.0, 1.0));
    for (int s = 1; s < cells.z; ++s)
    {
        float t = fsAerialDistanceOf(float(s) / last);
        vec3 sunlit;
        vec3 amblit;
        vec3 additive;
        vec3 atten;
        calcAtmosphericVars(ray * max(t, 1e-3), light_dir, 1.0, sunlit, amblit, additive, atten);
        imageStore(fs_ap_out, ivec3(cell, s), vec4(srgb_to_linear(additive * 2.0), atten.r));
    }
}
