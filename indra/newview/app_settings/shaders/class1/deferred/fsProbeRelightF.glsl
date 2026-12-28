/**
 * @file class1/deferred/fsProbeRelightF.glsl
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

/*[EXTRA_CODE_HERE]*/

// Reflection probe relighting (FSPerfProbeRelight, fsproberelight.cpp). A probe face's stored G-buffer has
// just been copied into the G-buffer whole, sky included. The sky is part of the G-buffer and changes with the
// time of day, so it is drawn again; for it to draw exactly as in a full render, every pixel that is not opaque
// geometry is put back the way the G-buffer clear left it (colour and depth). Opaque geometry writes the
// atmospherics or PBR flag into the normal target's alpha (alpha masked surfaces 0.05 less); the sky, sun,
// moon and clouds write the skip-atmospherics flag, and the clear leaves 1.

out vec4 frag_data[4];

uniform sampler2DArray fs_relight_norm;    // the stored normal target
uniform int fs_relight_layer;              // the face
uniform vec4 fs_relight_clear_color;
uniform float fs_relight_clear_depth;

void main()
{
    float flag = texelFetch(fs_relight_norm, ivec3(ivec2(gl_FragCoord.xy), fs_relight_layer), 0).a;
    if (abs(flag - GBUFFER_FLAG_HAS_ATMOS) < 0.1 || abs(flag - GBUFFER_FLAG_HAS_PBR) < 0.1)
    {
        discard; // opaque geometry: keep the restored texel
    }
    frag_data[0] = fs_relight_clear_color;
    frag_data[1] = fs_relight_clear_color;
    frag_data[2] = fs_relight_clear_color;
    frag_data[3] = fs_relight_clear_color;
    gl_FragDepth = fs_relight_clear_depth;
}
