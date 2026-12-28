/**
 * @file fsLightCausticsSplatF.glsl
 * @brief FSRenderLightCaustics: sunlight reflected by smooth surfaces, splatted where it lands.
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

// The splat images hold FS_LC_LEVELS coarser levels beside the target's own (level 0), left to right, each half the size
// of the one before (rounded up), all from the top left corner: a ray whose neighbours land far apart (a curved mirror
// spreading the light) adds its light to the level whose texels are as far apart, so the spread light covers the
// surface instead of landing as a lattice of dots. Twin of fslightcaustics.cpp's layout.
const int FS_LC_LEVELS = 5;

ivec2 fs_lc_level_size(int level)
{
    ivec2 size = ivec2(fs_lc_size);
    return (size + (1 << level) - 1) >> level;
}

int fs_lc_level_x(int level)
{
    int x = 0;
    for (int k = 0; k < level; ++k)
    {
        x += fs_lc_level_size(k).x;
    }
    return x;
}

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

// How far apart (target texels) this caster's ray and its neighbours' land: each neighbour caster on the same surface
// (one target texel left, right, down and up) reflects the sun by its own normal, and its ray is met with the receiver's
// plane (hp, hn); per axis the nearer neighbour counts. 1 where no neighbour tells (an edge, or rays parallel to the
// receiver), as the splat did before.
float fs_lc_footprint(vec2 tc, vec3 pos, vec3 n, vec3 l, vec3 hp, vec3 hn, vec2 hit_tc)
{
    vec2 texel = 1.0 / fs_lc_size;
    float tol = 0.05 + 0.02 * -pos.z;
    vec2 best = vec2(1.0e9);
    for (int k = 0; k < 4; ++k)
    {
        int axis = k >> 1;
        vec2 o = vec2(0.0);
        o[axis] = (k & 1) == 0 ? -texel[axis] : texel[axis];
        vec2 ntc = tc + o;
        vec3 np = getPositionWithDepth(ntc, getDepth(ntc)).xyz;
        if (abs(np.z - pos.z) > tol)
        {
            continue;   // another surface
        }
        vec3 nn = normalize(getGBuffer(ntc).normal);
        vec3 nr = reflect(-l, nn);
        float dn = dot(nr, hn);
        if (dot(nn, n) <= 0.0 || dn > -1.0e-3)
        {
            continue;   // facing away, or its ray runs along the receiver
        }
        vec3 ns = np + nn * 0.02;
        float s = dot(hp - ns, hn) / dn;
        vec3 q = ns + nr * s;
        if (s <= 0.0 || q.z > -0.05)
        {
            continue;
        }
        best[axis] = min(best[axis], length((to_screen(q).xy - hit_tc) * fs_lc_size));
    }
    float spread = 1.0;
    for (int a = 0; a < 2; ++a)
    {
        if (best[a] < 1.0e8)
        {
            spread = max(spread, best[a]);
        }
    }
    return spread;
}

// Adds e (irradiance x a level 0 texel's area) at hit_tc into a level, shared by the four texels around (bilinear):
// snapped to one texel, the texel grid showed as a staircase along a patch's edges
void fs_lc_add(int level, vec2 hit_tc, vec3 e)
{
    ivec2 size = fs_lc_level_size(level);
    int x0 = fs_lc_level_x(level);
    vec2 tp = hit_tc * fs_lc_size / float(1 << level) - 0.5;   // as the resolve reads it, also for odd sizes
    ivec2 t0 = ivec2(floor(tp));
    vec2 f = tp - vec2(t0);
    float scale = fs_lc_params.w;
    for (int k = 0; k < 4; ++k)
    {
        ivec2 o = ivec2(k & 1, k >> 1);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        ivec2 texel = clamp(t0 + o, ivec2(0), size - 1) + ivec2(x0, 0);
        uvec3 q = uvec3(e * (w * scale));
        if (q.r + q.g + q.b > 0u)
        {
            imageAtomicAdd(fs_lc_r, texel, q.r);
            imageAtomicAdd(fs_lc_g, texel, q.g);
            imageAtomicAdd(fs_lc_b, texel, q.b);
        }
    }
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
            // into the level whose texels are as far apart as this ray and its neighbours land (log2 of that, split
            // between the two levels around it so the spread changes smoothly), where focused light stays on level 0.
            // Spread light goes up to one level more (by the time the rays land over two texels apart), because
            // neighbouring casters' footprints overlap only when each ray covers about twice its spacing.
            float spread = fs_lc_footprint(tc, pos, n, l, hp, hn, sp.xy);
            float level = clamp(log2(spread) + clamp(spread - 1.0, 0.0, 1.0), 0.0, float(FS_LC_LEVELS));
            int l0 = int(floor(level));
            float a = level - float(l0);
            fs_lc_add(l0, sp.xy, e * (1.0 - a));
            if (a > 0.0)
            {
                fs_lc_add(l0 + 1, sp.xy, e * a);
            }
            return;
        }
        t_prev = t;
    }
}
