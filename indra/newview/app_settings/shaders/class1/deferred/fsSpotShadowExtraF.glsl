/**
 * @file fsSpotShadowExtraF.glsl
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

// Projector shadows past the first two (FSRenderSpotShadowCount above 2). The first two are
// sampled once per pixel in the sun light pass and stored in lightMap.b and .a. The others are
// sampled here, by the projector's own draw: the pipeline binds that light's shadow map to
// fs_spot_shadow_map and its matrix to fs_spot_shadow_matrix before each draw, so one texture
// unit serves any number of them. Linked into the projector programs only with the
// FS_SPOT_SHADOW_EXTRA permutation.

/*[EXTRA_CODE_HERE]*/

uniform sampler2DShadow fs_spot_shadow_map;
uniform mat4 fs_spot_shadow_matrix;     // view space to this light's shadow map, [0, 1]
float fsSpotShadowFade(vec3 pos);         // shadowUtil.glsl: the camera distance fade of projector shadows

// shadowUtil.glsl: the projector PCF with its bias in metres along the receiver's plane, and the normal offset
// sized to the map's texels at the receiver
float pcfSpotShadow(sampler2DShadow shadowMap, mat4 m, mat4 pm, vec4 stc, vec3 pos, vec3 norm);
vec3 fsSpotReceiver(mat4 m, vec3 pos, vec3 norm);
// transpose(inverse(fs_spot_shadow_matrix)), for the receiver plane depth gradient in closed form
// (shadowUtil.glsl fsReceiverDepthSlope), set with the matrix
uniform mat4 fs_spot_shadow_plane_matrix;

// The same as sampleSpotShadow (shadowUtil.glsl) does for the first two: normal offset (sized to
// the map's texels), the camera distance fade (fsSpotShadowFade), then the spot PCF.
float fsSampleSpotShadowExtra(vec3 pos, vec3 norm)
{
    pos = fsSpotReceiver(fs_spot_shadow_matrix, pos, norm);

    float fade = fsSpotShadowFade(pos);
    if (fade <= 0.0)
    {
        return 1.0;
    }

    vec4 lpos = fs_spot_shadow_matrix * vec4(pos, 1.0);
    // The contact and ordinary PCF filters check the map bounds themselves. Only the plain
    // Poisson PCF path needs this test here; otherwise every inside pixel checked it twice.
    float shadow = pcfSpotShadow(fs_spot_shadow_map, fs_spot_shadow_matrix, fs_spot_shadow_plane_matrix, lpos, pos, norm);
    return mix(1.0, shadow, fade);
}
