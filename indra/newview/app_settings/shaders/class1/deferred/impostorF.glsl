/**
 * @file impostorF.glsl
 *
 * $LicenseInfo:firstyear=2011&license=viewerlgpl$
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

out vec4 frag_data[4];

uniform float minimum_alpha;


uniform sampler2D diffuseMap;
uniform sampler2D normalMap;
uniform sampler2D specularMap;

in vec2 vary_texcoord0;

// <FS:Trish> Impostor depth: the impostor's own depth buffer puts each pixel back where the avatar's surface
// was, in front of or behind the card (which stands at the avatar's centre), so impostors cut through railings,
// furniture and each other where the avatars would, and SSAO, shadows and motion follow the body, not a flat card
uniform sampler2D fs_impostor_depth;
uniform vec4 fs_imp_depth;              // A and B of the capture's depth row (z = -B / (ndc + A)), its centre's distance, on
                                        // (w above 1: how far, in metres, a pixel may sit from the card; 4 for avatars)
uniform mat4 projection_matrix;
in float vary_fs_eye_z;
// </FS:Trish>
// <FS:Trish> FSRenderSceneImpostors (fssceneimpostors.cpp): the card of a far part of the scene keeps its capture's
// G-buffer as it was, material flags and all (PBR, legacy, fullbright masks), and takes its coverage from its depth,
// as the albedo's alpha in the G-buffer is not coverage. 0 for avatars.
uniform float fs_imp_keep_gbuffer;
// Its normals are in the eye space of the camera that captured it, which looked straight at the group: this turns them
// into the current view's (the camera turns freely while a card stays in use, and the light found them facing away)
uniform mat3 fs_imp_normal_rot;
#if defined(HAS_EMISSIVE)
uniform sampler2D fs_impostor_emissive; // its PBR emissive
#endif
vec2 octEncode(vec3 n);
vec3 octDecode(vec2 f);
float packGeoNormal(vec3 g);
vec3 unpackGeoNormal(float v);
// </FS:Trish>

vec3 linear_to_srgb(vec3 c);

vec4 encodeNormal(vec3 n, float env, float gbuffer_flag);

void main()
{
    vec4 col = texture(diffuseMap, vary_texcoord0.xy);

    // <FS:Trish> FSRenderSceneImpostors: covered where the capture wrote depth
    //if (col.a < minimum_alpha)
    bool fs_uncovered = col.a < minimum_alpha;
    if (fs_imp_keep_gbuffer > 0.0)
    {
        float cover_d = texture(fs_impostor_depth, vary_texcoord0.xy).r;
#ifdef REVERSE_Z
        fs_uncovered = cover_d <= 0.0;
#else
        fs_uncovered = cover_d >= 1.0;
#endif
    }
    if (fs_uncovered)
    // </FS:Trish>
    {
        discard;
    }

    // <FS:Trish> Impostor depth
    if (fs_imp_depth.w > 0.0)
    {
        float d = texture(fs_impostor_depth, vary_texcoord0.xy).r;
#ifdef REVERSE_Z
        float ndc = d;
#else
        float ndc = 2.0 * d - 1.0;
#endif
        float z_capture = -fs_imp_depth.y / (ndc + fs_imp_depth.x);    // eye z at the capture (negative ahead)
        float range = fs_imp_depth.w > 1.0 ? fs_imp_depth.w : 4.0;   // FSRenderSceneImpostors: the group's radius
        float offset = clamp(-z_capture - fs_imp_depth.z, -range, range); // metres behind the centre
        float z = vary_fs_eye_z - offset;
        float cz = projection_matrix[2][2] * z + projection_matrix[3][2];
        float cw = projection_matrix[2][3] * z + projection_matrix[3][3];
        float ndc_z = cz / cw;
#ifdef REVERSE_Z
        gl_FragDepth = clamp(ndc_z, 0.0, 1.0);
#else
        gl_FragDepth = clamp(ndc_z * 0.5 + 0.5, 0.0, 1.0);
#endif
    }
    else
    {
        gl_FragDepth = gl_FragCoord.z;
    }
    // </FS:Trish>

    vec4 norm = texture(normalMap,   vary_texcoord0.xy);
    vec4 spec = texture(specularMap, vary_texcoord0.xy);

    // <FS:Trish> FSRenderSceneImpostors: the captured G-buffer as it was: the albedo's alpha (legacy materials' emissive
    // mask), the material flags, and the normals turned into this view. Avatars: PBR pixels stay PBR (below)
    //frag_data[0] = vec4(col.rgb, 0.0);
    //frag_data[1] = spec;
    //frag_data[2] = vec4(norm.xyz, GBUFFER_FLAG_HAS_ATMOS);
    frag_data[1] = spec;
    if (fs_imp_keep_gbuffer > 0.0)
    {
        frag_data[0] = col;
        norm.xy = octEncode(fs_imp_normal_rot * octDecode(norm.xy));
        if (GET_GBUFFER_FLAG(norm.w, GBUFFER_FLAG_HAS_PBR))
        {
            norm.z = packGeoNormal(fs_imp_normal_rot * unpackGeoNormal(norm.z));   // PBR: the geometric normal
        }
        frag_data[2] = norm;
    }
    else
    {
        frag_data[0] = vec4(col.rgb, 0.0);
        // An avatar's PBR pixels keep the PBR flag: their albedo is linear and their specular texel holds occlusion,
        // roughness (green and alpha) and metal. Read as legacy they were lit darker (the albedo taken as sRGB), with
        // noise for glossiness and environment intensity and no metal. The avatar's card samples its capture
        // bilinearly, so the flag comes from the nearest texel (a blend of two flags means neither), and a PBR pixel's
        // geometric normal is its shading normal: the packed one in blue does not survive blending, and the shading
        // normal is what a legacy pixel reports there too, which leaves the horizon tests that read it a no-op.
        ivec2 fs_size = textureSize(normalMap, 0);
        float fs_flag = texelFetch(normalMap, clamp(ivec2(vary_texcoord0.xy * vec2(fs_size)), ivec2(0), fs_size - 1), 0).w;
        if (GET_GBUFFER_FLAG(fs_flag, GBUFFER_FLAG_HAS_PBR))
        {
            frag_data[2] = vec4(norm.xy, packGeoNormal(octDecode(norm.xy)), GBUFFER_FLAG_HAS_PBR);
        }
        else
        {
            frag_data[2] = vec4(norm.xyz, GBUFFER_FLAG_HAS_ATMOS);
        }
    }
    // </FS:Trish>

#if defined(HAS_EMISSIVE)
    // <FS:Trish> FSRenderSceneImpostors: a far lit sign keeps its light
    //frag_data[3] = vec4(0);
    frag_data[3] = fs_imp_keep_gbuffer > 0.0 ? texture(fs_impostor_emissive, vary_texcoord0.xy) : vec4(0);
    // </FS:Trish>
#endif
}
