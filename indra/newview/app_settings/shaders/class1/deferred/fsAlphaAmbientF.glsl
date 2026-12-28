/**
 * @file class1/deferred/fsAlphaAmbientF.glsl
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


// FSPerfAlphaAmbientGrid: the probes' ambient light for a matte blended surface from the grid of fsAlphaAmbientC.glsl,
// in place of a walk over the probes. Linked into the forward alpha programs that light legacy surfaces, which walk
// the probes as before wherever this says no.

#if __VERSION__ >= 420
layout(binding = 57) uniform sampler3D fs_aa_volume;    // raw unit, bound by fsalphaambient.cpp
#else
uniform sampler3D fs_aa_volume;
#endif
uniform vec4 fs_aa_grid;    // 1 while the grid holds this view's light (0 in any other pass), the view depths of its front
                            // and back, 1 / log(back / front)
uniform vec4 fs_aa_view;    // the camera's P[0][0], P[1][1], P[2][0], P[2][1]
uniform mat3 env_mat;

// The ambient light at pos (view space) toward norm into amb; amblit is the sky's own ambient there. False where the
// grid has none: outside its range, by the wall of a box probe or at the edge of an interior.
bool fsAlphaAmbient(vec3 pos, vec3 norm, vec3 amblit, out vec3 amb)
{
    amb = amblit;
    float depth = -pos.z;
    if (fs_aa_grid.x < 0.5 || depth < fs_aa_grid.y || depth > fs_aa_grid.z)
    {
        return false;
    }
    const float BLOCKS = 7.0;
    float slices = float(textureSize(fs_aa_volume, 0).z) / BLOCKS;
    vec2 uv = (fs_aa_view.xy * pos.xy / depth - fs_aa_view.zw) * 0.5 + 0.5;
    // kept half a slice inside its block, so the filter never reaches into the next
    float z = clamp(log(depth / fs_aa_grid.y) * fs_aa_grid.w * slices, 0.5, slices - 0.5) / (slices * BLOCKS); // amd-ok depth is at least the grid's front, 0.5 m, here
    vec4 g = textureLod(fs_aa_volume, vec3(uv, z + 6.0 / BLOCKS), 0.0);
    if (g.a < 0.0)
    {
        return false;
    }
    vec4 a = textureLod(fs_aa_volume, vec3(uv, z), 0.0);
    vec4 b = textureLod(fs_aa_volume, vec3(uv, z + 1.0 / BLOCKS), 0.0);
    vec4 c = textureLod(fs_aa_volume, vec3(uv, z + 2.0 / BLOCKS), 0.0);
    vec4 d = textureLod(fs_aa_volume, vec3(uv, z + 3.0 / BLOCKS), 0.0);
    vec4 e = textureLod(fs_aa_volume, vec3(uv, z + 4.0 / BLOCKS), 0.0);
    vec4 f = textureLod(fs_aa_volume, vec3(uv, z + 5.0 / BLOCKS), 0.0);
    vec3 n = env_mat * norm;
    vec3 n2 = n * n;
    amb = max(a.rgb * n2.x + vec3(a.a, b.rg) * n2.y + vec3(b.ba, c.r) * n2.z
              + c.gba * (n.x * n.y) + d.rgb * (n.y * n.z) + vec3(d.a, e.rg) * (n.x * n.z)
              + vec3(e.ba, f.r) * n.x + f.gba * n.y + g.rgb * n.z, vec3(0.0)) + amblit * g.a;
    return true;
}
