/**
 * @file fsLightCausticsSplatF.glsl
 * @brief FSRenderLightCaustics: sunlight reflected by smooth surfaces, splatted where it lands.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

/*[EXTRA_CODE_HERE]*/

// Drawn over the caustics target (half size) with colour writes off: each pixel is a caster. Where it is smooth
// (PBR roughness or legacy glossiness), sunlit (the light map's sun shadow) and faces the sun, the sun's ray is
// reflected and marched through the depth buffer; where it lands, the irradiance it carries is added (fixed point,
// imageAtomicAdd) to the receiver's texel, one image per colour channel. Many rays landing on few texels (a curved
// mirror focusing) add up: that is the caustic.
// The irradiance a caster pixel sends, in units of the sun's on a surface facing it: its reflectance times its own
// cosine to the sun times its surface area over the receiver texel's surface area. Both areas are a pixel's solid
// angle times distance squared over the cosine to the eye, so the solid angle cancels.

out vec4 frag_color;

in vec2 vary_fragcoord;

uniform sampler2D lightMap;
uniform vec3 fs_lc_sun_dir;             // eye space, toward the sun
uniform mat4 fs_lc_proj;                // the G-buffer's projection
uniform vec4 fs_lc_params;              // max roughness, max distance (m), steps, fixed point scale
uniform vec2 fs_lc_size;                // the target's size (texels)

layout(r32ui) uniform uimage2D fs_lc_r;
layout(r32ui) uniform uimage2D fs_lc_g;
layout(r32ui) uniform uimage2D fs_lc_b;

GBufferInfo getGBuffer(vec2 screenpos);
float getDepth(vec2 pos_screen);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);
float unpackRoughness(vec2 p);
vec3 srgb_to_linear(vec3 cs);

// eye space -> texture coordinates and NDC depth
vec3 to_screen(vec3 p)
{
    vec4 c = fs_lc_proj * vec4(p, 1.0);
    return vec3(c.xy / c.w * 0.5 + 0.5, c.w);
}

void main()
{
    frag_color = vec4(0.0);
    vec2 tc = vary_fragcoord.xy;
    float depth = getDepth(tc);
    GBufferInfo gb = getGBuffer(tc);
    bool is_pbr = GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_PBR);
    if (!is_pbr && (GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_HDRI) || GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_SKIP_ATMOS)))
    {
        return;     // sky and fullbright
    }

    // the caster's reflectance and roughness
    vec3 refl;
    float rough;
    if (is_pbr)
    {
        rough = unpackRoughness(gb.specular.ga);
        float metallic = gb.specular.b;
        refl = mix(vec3(0.04), gb.albedo.rgb, metallic);
    }
    else
    {
        rough = 1.0 - gb.specular.a;
        refl = max(srgb_to_linear(gb.specular.rgb) * gb.specular.a, vec3(gb.envIntensity));
    }
    float max_rough = fs_lc_params.x;
    if (rough >= max_rough)
    {
        return;
    }
    vec3 n = normalize(gb.normal);
    vec3 l = normalize(fs_lc_sun_dir);
    float nl = dot(n, l);
    float shadow = texture(lightMap, tc).r;
    if (nl <= 0.0 || shadow <= 0.01)
    {
        return;
    }
    float smooth_w = 1.0 - rough / max_rough;
    // Schlick at the sun's angle: grazing sun off any smooth surface is a mirror
    float f = pow(max(1.0 - nl, 0.0), 5.0); // nl can round a hair over 1: pow() of a negative base is undefined
    vec3 energy = (refl + (1.0 - refl) * f) * nl * shadow * smooth_w * smooth_w;
    if (max(energy.r, max(energy.g, energy.b)) < 0.01)
    {
        return;
    }

    vec3 pos = getPositionWithDepth(tc, depth).xyz;
    vec3 v = normalize(-pos);
    float cast_area = dot(pos, pos) / max(dot(n, v), 0.1);
    vec3 r = reflect(-l, n);

    // march: steps growing toward the end, each pixel's set offset by its own fraction of a step (interleaved
    // gradient noise; fixed steps landed every ray of a surface on the same few distances: bands), a hit where the
    // ray goes behind the depth buffer by less than its thickness, then refined between the last two steps so it
    // lands where the ray meets the surface, not at a step
    float max_dist = fs_lc_params.y;
    int steps = int(fs_lc_params.z);
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float t_prev = 0.0;
    vec3 start = pos + n * 0.02;
    for (int i = 1; i <= steps; ++i)
    {
        float s = (float(i) - 1.0 + noise) / float(steps);
        float t = max_dist * s * s;
        vec3 p = start + r * t;
        if (p.z > -0.05)
        {
            return;     // behind the camera
        }
        vec3 sp = to_screen(p);
        if (any(lessThan(sp.xy, vec2(0.0))) || any(greaterThan(sp.xy, vec2(1.0))))
        {
            return;     // off screen
        }
        float scene_z = getPositionWithDepth(sp.xy, getDepth(sp.xy)).z;
        float behind = scene_z - p.z;   // > 0: the ray is behind the surface seen there
        float thickness = 0.1 + (t - t_prev) + 0.02 * -scene_z;
        if (behind > 0.0 && behind < thickness)
        {
            // refine: the ray was in front at t_prev and behind at t
            float a0 = t_prev;
            float a1 = t;
            for (int k = 0; k < 6; ++k)
            {
                float m = 0.5 * (a0 + a1);
                vec3 pm = start + r * m;
                vec3 spm = to_screen(pm);
                float zm = getPositionWithDepth(spm.xy, getDepth(spm.xy)).z;
                if (zm - pm.z > 0.0)
                {
                    a1 = m;
                }
                else
                {
                    a0 = m;
                }
            }
            p = start + r * a1;
            sp = to_screen(p);
            scene_z = getPositionWithDepth(sp.xy, getDepth(sp.xy)).z;

            GBufferInfo hit = getGBuffer(sp.xy);
            vec3 hn = normalize(hit.normal);
            vec3 hp = vec3(p.xy, scene_z);
            float facing = dot(hn, -r);
            if (facing <= 0.0)
            {
                return;
            }
            float recv_area = dot(hp, hp) / max(dot(hn, normalize(-hp)), 0.1);
            vec3 e = energy * (cast_area / max(recv_area, 1e-4));
            e = min(e, vec3(8.0));  // 8192 a hit at most: a counter fills only after half a million hits on one texel
            // shared by the four texels around where it landed (bilinear), not snapped to one: snapping drew the
            // texel grid as a staircase along the patch's edges
            vec2 tp = sp.xy * fs_lc_size - 0.5;
            ivec2 t0 = ivec2(floor(tp));
            vec2 f = tp - vec2(t0);
            float scale = fs_lc_params.w;
            ivec2 last = ivec2(fs_lc_size) - 1;
            for (int k = 0; k < 4; ++k)
            {
                ivec2 o = ivec2(k & 1, k >> 1);
                float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
                ivec2 texel = clamp(t0 + o, ivec2(0), last);
                uvec3 q = uvec3(e * (w * scale));
                if (q.r + q.g + q.b > 0u)
                {
                    imageAtomicAdd(fs_lc_r, texel, q.r);
                    imageAtomicAdd(fs_lc_g, texel, q.g);
                    imageAtomicAdd(fs_lc_b, texel, q.b);
                }
            }
            return;
        }
        t_prev = t;
    }
}
