/**
 * @file sunLightF.glsl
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

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

//class 2, shadows, no SSAO

// Inputs
in vec2 vary_fragcoord;

uniform vec3 sun_dir;
uniform float shadow_bias;

// Non-zero for a projector slot with no shadow-casting spot light this frame. Nothing reads that
// slot's channel then (spotLightF only reads the slot its own light owns), so its five PCF taps
// would be thrown away. Zero by default, so a binding that never sets it keeps sampling both.
uniform ivec2 spot_shadow_inactive;

vec4 getNorm(vec2 pos_screen);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);
float getDepth(vec2 pos_screen);
bool isFarDepth(float d);

float sampleDirectionalShadow(vec3 pos, vec3 norm, vec2 pos_screen);
// <FS:Trish> FSRenderShadowSlopeBias: the surface's normal from the depth buffer (fsShadowSlopeF.glsl)
#if defined(FS_SHADOW_DEPTH_SLOPE)
vec3 fsDepthSlopeNormal(vec2 tc, vec3 pos, vec3 fallback, out float radius);
float fsSampleDirectionalShadowCurved(vec3 pos, vec3 norm, vec2 pos_screen, float radius); // shadowUtil.glsl
#endif
// </FS:Trish>
// <FS:Trish> Shared receiver offset and distance fade for the two projector slots.
uniform float spot_shadow_offset;
float fsSpotShadowFade(vec3 pos);
float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 pos_screen, float fade);
// </FS:Trish>
#if defined(FS_CLOUD_SHADOWS)
float fsSunShadowExtras(float shadow, vec3 pos, vec3 norm); // fsShadowExtrasF.glsl
#endif

void main()
{
    vec2 pos_screen = vary_fragcoord.xy;
    float depth     = getDepth(pos_screen);

    // Sky: every term below already resolves to fully lit out here (beyond the last shadow
    // split), so skip the normal fetch and the reconstruction.
    if (isFarDepth(depth))
    {
        frag_color = vec4(1.0);
        return;
    }

    vec4 pos        = getPositionWithDepth(pos_screen, depth);
    vec4 norm       = getNorm(pos_screen);

    vec4 col;
    // <FS:Trish> FSRenderShadowSlopeBias: the sun shadow's bias and offset follow the surface as
    // drawn, not its normal map
    //col.r = sampleDirectionalShadow(pos.xyz, norm.xyz, pos_screen);
#if defined(FS_SHADOW_DEPTH_SLOPE)
    // and its curvature, so a curved receiver's bias stays within how far it can rise toward the sun
    float fs_radius;
    vec3 fs_slope_norm = fsDepthSlopeNormal(pos_screen, pos.xyz, norm.xyz, fs_radius);
    col.r = fsSampleDirectionalShadowCurved(pos.xyz, fs_slope_norm, pos_screen, fs_radius);
#else
    col.r = sampleDirectionalShadow(pos.xyz, norm.xyz, pos_screen);
#endif
    // </FS:Trish>
#if defined(FS_CLOUD_SHADOWS)
    col.r = fsSunShadowExtras(col.r, pos.xyz, norm.xyz);
#endif
    col.g = 1.0f;
    // <FS:Trish> Both slots use the same receiver and distance fade.
    //col.b = spot_shadow_inactive.x != 0 ? 1.0 : sampleSpotShadow(pos.xyz, norm.xyz, 0, pos_screen);
    //col.a = spot_shadow_inactive.y != 0 ? 1.0 : sampleSpotShadow(pos.xyz, norm.xyz, 1, pos_screen);
    col.ba = vec2(1.0);
    if (spot_shadow_inactive.x == 0 || spot_shadow_inactive.y == 0)
    {
        //vec3 spot_pos = pos.xyz + norm.xyz * spot_shadow_offset;
        vec3 spot_pos = pos.xyz; // sampleSpotShadow adds each projector's normal offset, sized to its texels
        float spot_fade = fsSpotShadowFade(spot_pos);
        if (spot_fade > 0.0)
        {
            col.b = spot_shadow_inactive.x != 0 ? 1.0 : sampleSpotShadow(spot_pos, norm.xyz, 0, pos_screen, spot_fade);
            col.a = spot_shadow_inactive.y != 0 ? 1.0 : sampleSpotShadow(spot_pos, norm.xyz, 1, pos_screen, spot_fade);
        }
    }
    // </FS:Trish>

    frag_color = clamp(col, vec4(0), vec4(1));
}
