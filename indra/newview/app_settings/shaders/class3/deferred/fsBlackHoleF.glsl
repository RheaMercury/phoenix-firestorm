// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// Weather: the region restart black hole (FSWeatherBlackHole, fsrender/environment/fsblackhole.cpp). One pass over
// the HDR scene before bloom, exposure and the reflections' copy of the scene, so its disk blooms and water reflects
// it. Drawn into the scene inside a scissor box around the hole, from a copy of that box (fs_bh_scene).
//
// Everything is in view space; lengths around the hole are in Schwarzschild radii (fs_bh_center.w metres).
//  - Rays that pass the hole within MARCH_R are traced as light bends in a Schwarzschild field: the photon's path
//    obeys x'' = -1.5 h^2 x / r^5 (h = |x cross x'|, constant), which gives the true shadow (2.6 radii across), the
//    photon ring and the lensed image of the disk's far side above and below the shadow.
//  - The accretion disk: thin, from DISK_IN to DISK_OUT, turning as a Kepler disk (inner rings faster, so streaks
//    shear into spirals). Each crossing adds its light: temperature falling outward, shifted and brightened by the
//    Doppler effect (the side coming toward the camera brighter and bluer) and dimmed by the gravitational redshift.
//  - What the escaping ray sees: the scene at the bent direction, read back from the screen, where that pixel is
//    behind the hole; else deep space (dark, with stars), which also darkens the sky around the hole (fs_bh_params.z).
//  - What is in front of the hole is drawn as it is, pulled toward the hole and turned with it as the end nears
//    (fs_bh_pull), with a hot rim where the horizon reaches it, and swallowed inside the horizon.
//  - Gravitational waves: thin rings running out from the hole that bend the image they cross (fs_bh_wave).
//  - Spaghettification: the world near the hole is stretched toward it and squeezed sideways, a little a few radii
//    out and strongly by the shadow's edge (fs_bh_stretch, fs_bh_src).
//  - fs_bh_params.w fades everything to black: the world gone at 0.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseRect;  // the copy of the HDR scene inside the box
uniform sampler2D depthMap;
uniform vec2 screen_res;
uniform mat4 fs_inv_proj;       // inverse of the projection the depth was written with
uniform mat4 fs_proj;           // the same projection, for directions back to the screen

uniform vec4 fs_bh_center;      // view space centre (m), w: Schwarzschild radius (m)
uniform vec3 fs_bh_normal;      // view space disk axis
uniform vec3 fs_bh_e1;          // view space, in the disk plane
uniform vec4 fs_bh_params;      // x: time (s, wraps), y: disk brightness, z: deep space around the hole 0..1, w: black 0..1
uniform vec4 fs_bh_pull;        // x: tidal pull, y: swirl (rad), z: birth flash 0..1, w: disk shown 0..1
uniform vec4 fs_bh_wave[3];     // x: radius (rad from the hole), y: width (rad), z: strength, w: unused
uniform vec4 fs_bh_rect;        // the copied box, uv: min xy, max zw
uniform float fs_bh_far;        // metres the sky counts as
uniform float fs_bh_box_fade;   // 1: the box is not the whole screen, and everything fades to the scene at its edge
uniform float fs_bh_stretch;    // spaghettification: 0 none, under 1; the radial stretch at the shadow's edge is 1 / (1 - it)

const float MARCH_R = 20.0;
const float DISK_IN = 2.3;
const float DISK_OUT = 11.0;
const int MAX_STEPS = 110;
const float PI = 3.14159265;
// The disk's pattern fades to its mean between these footprints (how far the noise moves from one pixel to the next)
const float FS_BH_FADE_LO = 0.45;
const float FS_BH_FADE_HI = 0.9;
const float FS_BH_LANE_K = 1.0 / 24.0;  // a sine's mean over a pixel its phase crosses by w: exp(-w^2 / 24) of its swing
const float FS_BH_WALK_MAX = 0.5;       // the occluder walk (fs_bh_background) only for lookups moved less than this share of the way to the hole

// ---- noise ----
float fs_bh_hash13(vec3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float fs_bh_noise3(vec3 p)
{
    vec3 i = floor(p);
    vec3 f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    float n000 = fs_bh_hash13(i);
    float n100 = fs_bh_hash13(i + vec3(1, 0, 0));
    float n010 = fs_bh_hash13(i + vec3(0, 1, 0));
    float n110 = fs_bh_hash13(i + vec3(1, 1, 0));
    float n001 = fs_bh_hash13(i + vec3(0, 0, 1));
    float n101 = fs_bh_hash13(i + vec3(1, 0, 1));
    float n011 = fs_bh_hash13(i + vec3(0, 1, 1));
    float n111 = fs_bh_hash13(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y),
               mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z);
}

float fs_bh_fbm(vec3 p)
{
    float a = 0.5;
    float s = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        s += a * fs_bh_noise3(p);
        p = p * 2.03 + vec3(1.7, 9.2, 3.1);
        a *= 0.5;
    }
    return s;
}

// The same, with each octave faded to its mean (0.5) as it gets finer than the pixel: fw is how far p moves from one
// pixel to the next. An octave finer than about two pixels only sparkles, and crawls as the disk turns.
float fs_bh_fbm_bl(vec3 p, float fw)
{
    float a = 0.5;
    float s = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        float keep = 1.0 - smoothstep(FS_BH_FADE_LO, FS_BH_FADE_HI, fw);
        s += a * (keep > 0.0 ? mix(0.5, fs_bh_noise3(p), keep) : 0.5);
        p = p * 2.03 + vec3(1.7, 9.2, 3.1);
        fw *= 2.03;
        a *= 0.5;
    }
    return s;
}

// ---- colour ----
// A black body's colour at temperature t (kelvin), linear, peak 1 (fit to the CIE curve, 1000 to 40000 K)
vec3 fs_bh_blackbody(float t)
{
    t = clamp(t, 1000.0, 40000.0) / 100.0;
    vec3 c;
    c.r = t <= 66.0 ? 1.0 : clamp(1.29293618 * pow(t - 60.0, -0.1332047592), 0.0, 1.0);
    c.g = t <= 66.0 ? clamp(0.39008157 * log(t) - 0.63184144, 0.0, 1.0) : clamp(1.12989086 * pow(t - 60.0, -0.0755148492), 0.0, 1.0);
    c.b = t >= 66.0 ? 1.0 : (t <= 19.0 ? 0.0 : clamp(0.54320678 * log(t - 10.0) - 1.19625408, 0.0, 1.0));
    return pow(c, vec3(2.2)); // the fit is of display values
}

// Deep space in direction d (view space). It is only seen around the hole, so its stars are placed in a frame fixed
// to the hole's direction: they stay with the hole as the camera turns.
// dx, dy: how d moves from one pixel to the next across and up the screen, after the lensing (small where the lens
// magnifies, large where it squeezes the sky toward the shadow's edge); px: radians per pixel without the lens.
vec3 fs_bh_space(vec3 d, vec3 dx, vec3 dy, vec3 axis, float px)
{
    // a frame fixed to the hole's direction, so the stars stay with the hole as the camera turns
    vec3 up = abs(axis.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t1 = normalize(cross(up, axis));
    vec3 t2 = cross(axis, t1);
    vec3 q = vec3(dot(d, t1), dot(d, t2), dot(d, axis));
    vec3 qx = vec3(dot(dx, t1), dot(dx, t2), dot(dx, axis));
    vec3 qy = vec3(dot(dy, t1), dot(dy, t2), dot(dy, axis));
    // the screen's pixel grid seen on the sky: a star's offset from d, in pixels, solves offset = u qx + v qy
    float gxx = dot(qx, qx);
    float gxy = dot(qx, qy);
    float gyy = dot(qy, qy);
    float det = gxx * gyy - gxy * gxy;
    float foot_max = max(sqrt(max(gxx, gyy)), 0.05 * px);
    bool flat_grid = det <= 1.0e-6 * gxx * gyy || det <= 0.0; // the two steps nearly parallel: no grid to solve
    // the lens's brightening of a point star: the pixel's sky area without the lens over its area with it
    float mag = clamp(px * px / sqrt(max(det, 1.0e-30)), 1.0, 4.0);
    vec3 col = vec3(0.0);
    // Four layers of stars, at most one in a cell, each a round point about a pixel and a half across on the screen
    // wherever the lens puts it: measured in screen pixels through the lens's pixel grid, so a star the lens stretches
    // stays a sharp round point (brighter, not a streak or a blob). Each pixel looks at the eight cells around it, so a
    // star's glow runs on past its own cell's edge; read from its own cell only, it was cut off square there, and the
    // lens magnified those squares. A layer whose stars would come out wider than its cells allow fades out (the sky
    // squeezed by the shadow's edge), rather than breaking up into sparkle; the fourth layer's cells are coarse, a few
    // bright stars that last far into that squeeze, so the sky by the shadow is not left empty.
    const float STAR_PX = 0.8; // the glow's 1/e radius, pixels
    for (int layer = 0; layer < 4; ++layer)
    {
        float scale = layer < 3 ? 90.0 + 110.0 * float(layer) : 40.0;
        float lod = 1.0 - smoothstep(0.2, 0.3, STAR_PX * foot_max * scale); // in cells; the nearest cell edge is 0.65 away
        if (lod <= 0.0)
        {
            continue;
        }
        vec3 p = q * scale;
        vec3 base = floor(p - 0.5);
        for (int c = 0; c < 8; ++c)
        {
            vec3 cell = base + vec3(float(c & 1), float((c >> 1) & 1), float(c >> 2));
            float h = fs_bh_hash13(cell + float(layer) * 17.0);
            if (h > 0.82)
            {
                vec3 at = cell + 0.5 + 0.35 * (vec3(fs_bh_hash13(cell + 1.3), fs_bh_hash13(cell + 2.7), fs_bh_hash13(cell + 4.1)) - 0.5);
                vec3 o = normalize(at) - q; // to the star's direction, on the sky (q is a unit vector)
                float px2;
                if (flat_grid)
                {
                    px2 = dot(o, o) / (foot_max * foot_max);
                }
                else
                {
                    float ox = dot(o, qx);
                    float oy = dot(o, qy);
                    float u = (gyy * ox - gxy * oy) / det;
                    float v = (gxx * oy - gxy * ox) / det;
                    vec3 rest = o - u * qx - v * qy; // off the grid's plane: counted at the coarser step
                    px2 = u * u + v * v + dot(rest, rest) / (foot_max * foot_max);
                }
                if (px2 > 7.0)
                {
                    continue; // over 2.6 pixels away: its glow is under a 10000th here
                }
                float k = exp(-px2 / (STAR_PX * STAR_PX)) * mag;
                float temp = mix(3500.0, 12000.0, fs_bh_hash13(cell + 7.7));
                col += fs_bh_blackbody(temp) * (k * lod * (0.8 + 3.2 * pow((h - 0.82) / 0.18, 3.0)));
            }
        }
    }
    // a faint nebula
    float n = fs_bh_fbm(q * 3.0 + 4.0);
    col += vec3(0.05, 0.025, 0.08) * smoothstep(0.45, 0.85, n);
    return col * 0.6;
}

// ---- spaghettification ----
// Every read of the scene, colour and depth, goes through fs_bh_src, so the world the rest of the pass sees (and bends)
// is already stretched. The pixel r screen pixels from the hole shows the scene from r + A rh^3 / r^2, farther out: rh
// is the shadow's radius on the screen, A half of fs_bh_stretch. Seen from the hole that is a radial stretch of
// 1 / (1 - 2 A (rh / r)^3) and a sideways squeeze of r over the source's radius: falling off as a tide does (1 / r^3),
// a few percent two shadow radii out, 1 / (1 - fs_bh_stretch) at the shadow's edge. Inside the shadow (x = r / rh under
// 1) the push is A r x (5 - 4 x): none at the centre, and it meets the tide at the edge with the same slope, so what
// is in front of the hole bends smoothly across the edge, with no crease. The stretch is at most 1 / (1 - 2 A)
// anywhere and fs_bh_stretch stays under 1, so the map never folds over. A smooth map with no noise: steady from
// frame to frame without any temporal filter. Set once in main.
// Everything is stretched, near things as well as the sky: the shadow covers whatever is in front of it (main), so
// nothing stretched shows over it. Toward the screen's edge (or the copied box's) the push eases off, so no read goes
// past it: clamped there, the last row was smeared inward and cut straight into the shadow. The extra distance e is
// eased to room (1 - exp(-e / room)), room being what is left to the edge along the same line; none at the edge
// itself. Its slope along the line stays positive wherever the unbounded map's does, so this never folds over either.
vec2 g_bh_hole_px = vec2(0.0);  // the hole's centre, screen pixels
float g_bh_rh = 0.0;            // the shadow's radius, screen pixels
float g_bh_a = 0.0;             // A; 0: no stretch, the scene read where asked

// The distance to the scene at uv as it is on the screen, unstretched; the sky reads as fs_bh_far
float fs_bh_raw_dist(vec2 uv)
{
    float d = textureLod(depthMap, uv, 0.0).r;
#ifdef REVERSE_Z
    if (d <= 0.0) return fs_bh_far;
    float ndc_z = d;
#else
    if (d >= 1.0) return fs_bh_far;
    float ndc_z = 2.0 * d - 1.0;
#endif
    vec4 p = fs_inv_proj * vec4(uv * 2.0 - 1.0, ndc_z, 1.0);
    return length(p.xyz / p.w);
}

vec2 fs_bh_src(vec2 uv)
{
    if (g_bh_a <= 0.0)
    {
        return uv;
    }
    vec2 rel = uv * screen_res - g_bh_hole_px;
    float r = length(rel);
    if (r < 1.0e-3)
    {
        return uv;
    }
    vec2 dir = rel / r;
    float x = r / max(g_bh_rh, 1.0e-3);
    float f = x < 1.0 ? x * (5.0 - 4.0 * x) : 1.0 / (x * x * x);
    float extra = r * g_bh_a * f;
    // where the line from the hole through this pixel leaves the box (the hole itself may be off the screen)
    vec2 lo = fs_bh_rect.xy * screen_res - g_bh_hole_px;
    vec2 hi = fs_bh_rect.zw * screen_res - g_bh_hole_px;
    vec2 inv = vec2(abs(dir.x) > 1.0e-6 ? 1.0 / dir.x : 1.0e6, abs(dir.y) > 1.0e-6 ? 1.0 / dir.y : 1.0e6);
    vec2 t0 = lo * inv;
    vec2 t1 = hi * inv;
    float exit_r = min(max(t0.x, t1.x), max(t0.y, t1.y)) - 1.0;
    float room = exit_r - r;
    if (room <= 0.0)
    {
        return uv;
    }
    extra = room * (1.0 - exp(-extra / room));
    return clamp((g_bh_hole_px + dir * (r + extra)) / screen_res, fs_bh_rect.xy, fs_bh_rect.zw);
}

vec3 fs_bh_scene(vec2 uv)
{
    return textureLod(diffuseRect, fs_bh_src(uv), 0.0).rgb;
}

// ---- the screen ----
float fs_bh_scene_dist(vec2 uv, vec3 ray)
{
    return fs_bh_raw_dist(fs_bh_src(uv));
}

vec3 fs_bh_ray(vec2 uv)
{
#ifdef REVERSE_Z
    const float NEAR_Z = 1.0;
#else
    const float NEAR_Z = -1.0;
#endif
    vec4 p = fs_inv_proj * vec4(uv * 2.0 - 1.0, NEAR_Z, 1.0);
    return normalize(p.xyz / p.w);
}

bool fs_bh_to_uv(vec3 dir, out vec2 uv)
{
    if (dir.z > -1.0e-4)
    {
        uv = vec2(-1.0);
        return false;
    }
    vec4 c = fs_proj * vec4(dir, 1.0); // a point 1 m away along it
    uv = c.xy / c.w * 0.5 + 0.5;
    return all(greaterThanEqual(uv, fs_bh_rect.xy)) && all(lessThanEqual(uv, fs_bh_rect.zw));
}

// How deep space shows in direction d: around the hole, and everywhere as the end nears
float fs_bh_space_share(vec3 d, vec3 axis, float shadow_ang)
{
    float ang = acos(clamp(dot(d, axis), -1.0, 1.0));
    float reach = shadow_ang * mix(5.0, 40.0, fs_bh_params.z * fs_bh_params.z);
    return fs_bh_params.z * exp(-pow(ang / max(reach, 1.0e-4), 2.0));
}

// How much the scene at uv counts as behind the hole. Sky counts as behind: it reads as the far clip, nearer than the
// hole (1800 m) at most draw distances, and the sky around the hole was never bent.
float fs_bh_behind(vec2 uv, vec3 d, float hole_dist)
{
    float t = fs_bh_scene_dist(uv, d);
    return t >= fs_bh_far * 0.999 ? 1.0 : smoothstep(0.55, 0.75, t / max(hole_dist, 1.0));
}

// The background in bent direction d: the scene at that direction where that pixel is behind the hole, else (off the
// screen or the copied box) the pixel's own scene, own; turned to deep space by its share, at least ray_share, the share
// where the pixel itself looks: the strongly bent rays by the shadow's edge come out far from the hole, and by their own
// share alone they would show the scene again in a bright ring around it. Never plain black, so a bent direction past
// the box's edge shows no dark frame.
// Where the bent direction lands on something in front of the hole (a post, a tree, an avatar near the camera), the
// sky it should show is hidden there. Taking the pixel's own, unbent scene left a strip beside the object the width of
// the bend, where the sky showed unbent between bent sky: a ghost of the object's outline. Instead the lookup is walked
// back toward the pixel's own place (own_uv) to the object's edge, so the sky stretches up to it as it is bent.
// Returns the scene's part only, times 1 - share; main adds the space part once the lens's footprint is known.
vec3 fs_bh_background(vec3 d, vec3 axis, float hole_dist, float shadow_ang, vec3 own, vec2 own_uv, vec2 hole_uv, float ray_share, out float share)
{
    share = max(fs_bh_space_share(d, axis, shadow_ang), ray_share);
    vec3 scene = own;
    vec2 uv;
    if (fs_bh_to_uv(d, uv))
    {
        float behind = fs_bh_behind(uv, d, hole_dist);
        // only where the lens moved the lookup a short way, less than halfway toward the hole: the rays bent hard by
        // the shadow's edge come out anywhere, and a walk back across the screen means nothing for them
        float moved = length((uv - own_uv) * screen_res);
        float to_hole = length((own_uv - hole_uv) * screen_res);
        if (behind < 1.0 && moved < FS_BH_WALK_MAX * to_hole && fs_bh_behind(own_uv, d, hole_dist) >= 1.0)
        {
            // the object's near edge: halve the span between the pixel's own place (behind) and the bent one (not)
            // five times, keeping the last place found behind
            float lo = 0.0;
            float hi = 1.0;
            for (int i = 0; i < 5; ++i)
            {
                float mid = 0.5 * (lo + hi);
                if (fs_bh_behind(mix(own_uv, uv, mid), d, hole_dist) >= 1.0)
                {
                    lo = mid;
                }
                else
                {
                    hi = mid;
                }
            }
            // its far edge: on along the same line, up to two more spans, then halved four times
            float far_lo = 1.0;
            float far_hi = -1.0;
            for (int i = 1; i <= 8; ++i)
            {
                float s2 = 1.0 + 0.25 * float(i);
                if (fs_bh_behind(mix(own_uv, uv, s2), d, hole_dist) >= 1.0)
                {
                    far_hi = s2;
                    break;
                }
                far_lo = s2;
            }
            // a pixel and a half clear of the object's edges, so the bilinear reads take none of its colour
            vec2 step_uv = uv - own_uv;
            float span_px = max(length(step_uv * screen_res), 1.0e-3);
            float inset = 1.5 / span_px;
            vec3 near_col = fs_bh_scene(mix(own_uv, uv, max(lo - inset, 0.0)));
            vec3 hidden = near_col;
            if (far_hi > 0.0)
            {
                for (int i = 0; i < 4; ++i)
                {
                    float mid = 0.5 * (far_lo + far_hi);
                    if (fs_bh_behind(mix(own_uv, uv, mid), d, hole_dist) >= 1.0)
                    {
                        far_hi = mid;
                    }
                    else
                    {
                        far_lo = mid;
                    }
                }
                // the sky hidden behind the object, filled in across it from its two edges
                vec2 far_uv = mix(own_uv, uv, far_hi + inset);
                if (all(greaterThanEqual(far_uv, fs_bh_rect.xy)) && all(lessThanEqual(far_uv, fs_bh_rect.zw)))
                {
                    float f = clamp((1.0 - lo) / max(far_hi - lo, 1.0e-3), 0.0, 1.0);
                    hidden = mix(near_col, fs_bh_scene(far_uv), f);
                }
            }
            vec2 edge = min(uv - fs_bh_rect.xy, fs_bh_rect.zw - uv) / max(fs_bh_rect.zw - fs_bh_rect.xy, vec2(1.0e-4));
            float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
            scene = mix(own, hidden, inside);
            if (share <= 1.0e-3)
            {
                share = 0.0;
            }
            return scene * (1.0 - share);
        }
        vec2 edge = min(uv - fs_bh_rect.xy, fs_bh_rect.zw - uv) / max(fs_bh_rect.zw - fs_bh_rect.xy, vec2(1.0e-4));
        float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
        scene = mix(own, fs_bh_scene(uv), behind * inside);
    }
    if (share <= 1.0e-3)
    {
        share = 0.0;
    }
    return scene * (1.0 - share);
}

// ---- the disk ----
// Where the ray crossed the plane at p (radii), the photon coming from the disk along -v: x log radius, y the turned
// angle (the pattern's, Kepler sheared), z the cosine between the orbit's motion and the photon's way to the camera.
// Three numbers, so the crossings can be kept through the march at little cost in registers.
vec3 fs_bh_disk_at(vec3 p, vec3 v)
{
    float r = length(p);
    vec3 n = fs_bh_normal;
    vec3 e1 = fs_bh_e1;
    float phi = atan(dot(p, cross(n, e1)), dot(p, e1));
    // Kepler: inner rings turn faster (omega ~ r^-1.5), so features shear into trailing spirals
    float a = phi + 0.9 * pow(r, -1.5) * fs_bh_params.x * 6.0;
    float cos_t = dot(normalize(cross(n, p)), -normalize(v));
    return vec3(log(max(r, 1.0e-3)), a, cos_t);
}

// Its light from a crossing (fs_bh_disk_at). dlr, da: how far the crossing's log radius and angle move from this pixel
// to the next across and up the screen, the lens's squeeze and the shear included. The disk's pattern is faded to its
// mean where it is finer than that, so it does not sparkle and crawl as the disk turns (the lanes alone were 38 rings
// per e-fold of radius, several to a pixel on the far side's lensed image).
vec4 fs_bh_disk(vec3 at, vec2 dlr, vec2 da)
{
    float lr = at.x;
    float r = exp(lr);
    if (r < DISK_IN * 0.85 || r > DISK_OUT * 1.15)
    {
        return vec4(0.0);
    }
    vec2 q = vec2(cos(at.y), sin(at.y));
    float fw_fine = sqrt(dot(1.6 * da, 1.6 * da) + dot(7.0 * dlr, 7.0 * dlr));
    float fw_coarse = sqrt(dot(0.7 * da, 0.7 * da) + dot(2.5 * dlr, 2.5 * dlr));
    float fine = fs_bh_fbm_bl(vec3(q * 1.6, lr * 7.0), fw_fine);
    float coarse = fs_bh_fbm_bl(vec3(q * 0.7 + 3.0, lr * 2.5 + 1.0), fw_coarse);
    float streaks = 0.55 + 0.9 * fine * coarse;
    // a sine's mean over a pixel that its phase crosses by w: about exp(-w^2 / 24) of its swing
    float lane_w = 38.0 * length(dlr);
    float lanes = 0.75 + 0.25 * sin(lr * 38.0 + 6.0 * coarse) * exp(-lane_w * lane_w * FS_BH_LANE_K);
    float edge = smoothstep(DISK_IN * 0.85, DISK_IN * 1.25, r) * (1.0 - smoothstep(DISK_OUT * 0.55, DISK_OUT * 1.15, r));
    float density = clamp(streaks * lanes * edge, 0.0, 1.0);

    // Shakura-Sunyaev: hottest just outside the inner edge
    float x = DISK_IN / r;
    float temp = 14000.0 * pow(x, 0.75) * pow(max(1.0 - sqrt(x * 0.92), 0.02), 0.25) * 2.2;
    // orbital speed (Paczynski-Wiita)
    float beta = clamp(sqrt(0.5 / max(r - 1.0, 0.2)), 0.0, 0.7);
    float doppler = sqrt(1.0 - beta * beta) / max(1.0 - beta * at.z, 0.05); // observed over emitted frequency
    float g = clamp(doppler, 0.25, 3.0) * sqrt(max(1.0 - 1.0 / r, 0.0));
    vec3 col = fs_bh_blackbody(temp * g) * pow(g, 3.0);
    float glow = pow(x, 2.2) * 1.6;
    col *= fs_bh_params.y * (0.35 + glow) * (0.4 + 0.9 * streaks);
    float alpha = density * 0.85;
    return vec4(col * alpha, alpha);
}

void main()
{
    vec2 uv = gl_FragCoord.xy / screen_res;
    vec3 ray = fs_bh_ray(uv);
    vec3 hc = fs_bh_center.xyz;
    float rs = fs_bh_center.w;
    float hole_dist = length(hc);
    vec3 axis = hc / max(hole_dist, 1.0e-3);
    float px = 2.0 / (screen_res.y * fs_proj[1][1]);          // radians per pixel, about
    float shadow_ang = asin(clamp(2.6 * rs / max(hole_dist, 1.0e-3), 0.0, 1.0));

    // Gravitational waves: a thin ring stretches the image across it
    vec2 hole_uv;
    fs_bh_to_uv(axis, hole_uv); // (-1, -1) with the hole behind the camera
    vec2 wave_uv = uv;
    float ang = acos(clamp(dot(ray, axis), -1.0, 1.0));
    for (int i = 0; i < 3; ++i)
    {
        vec4 w = fs_bh_wave[i];
        if (w.z > 0.0 && hole_uv.x > -0.5) // with the hole behind the camera there is no centre on the screen to ring
        {
            float x = (ang - w.x) / max(w.y, 1.0e-4);
            float bump = x * exp(-x * x);             // a push out then in: a refracting ring
            vec2 dir_uv = normalize((uv - hole_uv) * screen_res + 1.0e-4) / screen_res;
            wave_uv += dir_uv * bump * w.z * screen_res.y * 0.02;
        }
    }
    if (wave_uv != uv)
    {
        wave_uv = clamp(wave_uv, fs_bh_rect.xy, fs_bh_rect.zw);
        ray = fs_bh_ray(wave_uv);
    }

    // spaghettification, for every scene read from here on (fs_bh_src); none with the hole behind the camera
    if (fs_bh_stretch > 0.0 && hole_uv.x > -0.5)
    {
        g_bh_hole_px = hole_uv * screen_res;
        g_bh_rh = tan(min(shadow_ang, 1.4)) * 0.5 * screen_res.y * fs_proj[1][1];
        g_bh_a = 0.5 * min(fs_bh_stretch, 0.95);
    }

    float t_scene = fs_bh_scene_dist(wave_uv, ray);
    vec3 own = fs_bh_scene(wave_uv);
    float t_ca = dot(ray, hc);                                // along the ray, the closest point to the hole
    vec3 col;
    // deep space's part, added after the branches (fs_bh_background returns the scene's part only): the direction it
    // is seen in and its weight in the colour
    vec3 sp_dir = ray;
    float sp_w = 0.0;
    float ray_share = fs_bh_space_share(ray, axis, shadow_ang);
    // where the traced ray crossed the disk's plane, front to back (at most three: the near side, the far side's image
    // over the shadow, the one under it); shaded after the branches
    int n_cross = 0;
    vec3 cross0 = vec3(0.0);
    vec3 cross1 = vec3(0.0);
    vec3 cross2 = vec3(0.0);

    if ((t_scene >= fs_bh_far * 0.999 || t_scene > t_ca) && t_ca > 0.0)
    {
        // ---- traced: the ray passes the hole before it reaches anything ----
        vec3 x = -hc / rs;                                    // the camera, relative to the hole, in radii
        vec3 v = ray;
        float b = length(cross(x, v));                        // impact parameter
        if (b > MARCH_R)
        {
            // weak field: bent toward the hole by 2/b radians (the lens equation's source direction)
            float bend = 2.0 / b;
            vec3 toward = normalize(axis - ray * dot(axis, ray));
            vec3 d = normalize(ray + toward * bend);
            col = fs_bh_background(d, axis, hole_dist, shadow_ang, own, wave_uv, hole_uv, ray_share, sp_w);
            sp_dir = d;
        }
        else
        {
            // start where the ray enters the sphere MARCH_R across (or at the camera, inside it)
            float r0 = length(x);
            if (r0 > MARCH_R)
            {
                float tca = -dot(x, v);
                float half_chord = sqrt(max(MARCH_R * MARCH_R - b * b, 0.0));
                x += v * (tca - half_chord);
            }
            // the bending outside the sphere, both ways, added after: 2/b times the share of the path outside it
            float outside = r0 > MARCH_R ? (2.0 / max(b, 1.0e-3)) * (1.0 - sqrt(max(1.0 - b * b / (MARCH_R * MARCH_R), 0.0))) : 0.0;
            vec3 h3 = cross(x, v);
            float h2 = dot(h3, h3);
            bool captured = false;
            float side = dot(x, fs_bh_normal);
            for (int i = 0; i < MAX_STEPS; ++i)
            {
                float r = length(x);
                if (r < 1.0)
                {
                    captured = true;
                    break;
                }
                if (r > MARCH_R + 0.5 && dot(x, v) > 0.0)
                {
                    break;
                }
                float dt = clamp(0.09 * r * min(1.0, (r - 0.9) * 0.9), 0.012, 1.6);
                // velocity Verlet
                vec3 a0 = -1.5 * h2 * x / pow(r, 5.0);
                vec3 xn = x + v * dt + 0.5 * a0 * dt * dt;
                float rn = length(xn);
                vec3 a1 = -1.5 * h2 * xn / pow(max(rn, 0.5), 5.0);
                vec3 vn = v + 0.5 * (a0 + a1) * dt;
                float side_n = dot(xn, fs_bh_normal);
                if (side * side_n < 0.0 && fs_bh_pull.w > 0.0 && n_cross < 3)
                {
                    // kept, shaded after the branches (fs_bh_disk wants the neighbours' crossings for its footprint)
                    float f = side / (side - side_n);
                    vec3 at = fs_bh_disk_at(mix(x, xn, f), mix(v, vn, f));
                    if (n_cross == 0)
                    {
                        cross0 = at;
                    }
                    else if (n_cross == 1)
                    {
                        cross1 = at;
                    }
                    else
                    {
                        cross2 = at;
                    }
                    ++n_cross;
                }
                side = side_n;
                x = xn;
                v = normalize(vn);
            }
            vec3 behind = vec3(0.0);
            if (!captured)
            {
                vec3 d = v;
                if (outside > 0.0)
                {
                    vec3 toward = normalize(-x - d * dot(-x, d) + 1.0e-5);
                    d = normalize(d + toward * outside);
                }
                float share;
                behind = fs_bh_background(d, axis, hole_dist, shadow_ang, own, wave_uv, hole_uv, ray_share, share);
                sp_w = share; // times what the disk leaves, below
            }
            sp_dir = captured ? -normalize(x) : v; // a weight of 0 when captured; kept near its neighbours' for the footprint
            col = behind; // the disk goes over it below
        }
    }
    else
    {
        // ---- in front of the hole: drawn as it is, pulled in, swallowed inside the horizon ----
        vec3 p = ray * t_scene;
        float q = length(p - hc) / rs;                        // its distance from the centre, in radii
        float pull = clamp(fs_bh_pull.x / max(q * q, 1.0e-3), 0.0, 0.85);
        vec2 src_uv = wave_uv;
        if (pull > 1.0e-4 && hole_uv.x > -0.5)
        {
            // drawn from farther out, turned with the hole: the world streams in and around
            vec2 rel = (wave_uv - hole_uv) * screen_res;
            float turn = fs_bh_pull.y * pull;
            float cs = cos(turn);
            float sn = sin(turn);
            rel = vec2(cs * rel.x - sn * rel.y, sn * rel.x + cs * rel.y) * (1.0 + pull * 1.5);
            src_uv = clamp(hole_uv + rel / screen_res, fs_bh_rect.xy, fs_bh_rect.zw);
        }
        // the stretch smears it along the pull, a little apart in colour
        vec3 c = vec3(0.0);
        const int TAPS = 5;
        for (int i = 0; i < TAPS; ++i)
        {
            float k = float(i) / float(TAPS - 1);
            vec2 at = mix(src_uv, mix(src_uv, hole_uv, 0.25), k * pull);
            vec2 sep = (at - hole_uv) * pull * 0.03;
            c.r += fs_bh_scene(clamp(at + sep, fs_bh_rect.xy, fs_bh_rect.zw)).r;
            c.g += fs_bh_scene(clamp(at, fs_bh_rect.xy, fs_bh_rect.zw)).g;
            c.b += fs_bh_scene(clamp(at - sep, fs_bh_rect.xy, fs_bh_rect.zw)).b;
        }
        col = c / float(TAPS);
        // light falling in: darker the deeper the pull, a hot rim just outside the horizon
        col *= 1.0 - 0.8 * pull;
        float rim_z = (q - 1.15) / 0.22; // squared by hand: pow() of a negative base is undefined (NaN on some drivers)
        float rim = exp(-rim_z * rim_z) * step(1.0, q);
        col += fs_bh_blackbody(mix(2500.0, 9000.0, rim)) * rim * fs_bh_params.y * 0.6 * smoothstep(0.0, 0.2, fs_bh_pull.x);
        col = q < 1.0 ? vec3(0.0) : col;
        // The shadow covers what is in front of it too. Drawn over it, a near object kept its sharp outline in the
        // black while the world around it was swallowed, and the stretch (fs_bh_src) pulled near things in over it.
        // Soft over the last few percent of the shadow's radius, where the photon ring starts.
        col *= smoothstep(0.94, 1.0, ang / max(shadow_ang, 1.0e-5));
        // the sky around the hole turns to space here too, where the scene shows sky
        if (t_ca <= 0.0 && t_scene >= fs_bh_far * 0.999)
        {
            sp_w = fs_bh_space_share(ray, axis, shadow_ang);
            col *= 1.0 - sp_w;
        }
    }

    // The disk over what the traced ray saw behind it, front to back. Here, outside the branches, every pixel of the
    // quad takes the derivatives, so each crossing's footprint is how far it moves to the neighbouring pixel (the
    // lens's squeeze included). Where the neighbour crossed elsewhere (another image, the shadow's edge, no crossing)
    // the step is no footprint: it is clamped, and the disk's pattern is only smoothed a little more there.
    // the steps in log radius and angle (xy) to the neighbours; an angle's step is taken the short way round
    vec2 d0x = dFdx(cross0.xy);
    vec2 d0y = dFdy(cross0.xy);
    vec2 d1x = dFdx(cross1.xy);
    vec2 d1y = dFdy(cross1.xy);
    vec2 d2x = dFdx(cross2.xy);
    vec2 d2y = dFdy(cross2.xy);
    if (n_cross > 0)
    {
        vec3 acc_col = vec3(0.0);
        float acc_a = 0.0;
        for (int k = 0; k < 3; ++k)
        {
            if (k >= n_cross || acc_a > 0.995)
            {
                break;
            }
            vec3 at = k == 0 ? cross0 : (k == 1 ? cross1 : cross2);
            vec2 dx = k == 0 ? d0x : (k == 1 ? d1x : d2x);
            vec2 dy = k == 0 ? d0y : (k == 1 ? d1y : d2y);
            vec2 dlr = min(abs(vec2(dx.x, dy.x)), vec2(0.7));
            vec2 da = vec2(dx.y, dy.y);
            da = min(abs(da - 6.2831853 * round(da / 6.2831853)), vec2(3.0));
            vec4 disk = fs_bh_disk(at, dlr, da) * fs_bh_pull.w;
            acc_col += (1.0 - acc_a) * disk.rgb;
            acc_a += (1.0 - acc_a) * disk.a;
        }
        col = acc_col + (1.0 - acc_a) * col;
        sp_w *= 1.0 - acc_a;
    }

    // The birth: a white point flares and is gone as the hole opens
    if (fs_bh_pull.z > 0.0)
    {
        float k = ang / max(px * 6.0, 1.0e-5);
        float core = exp(-k * k * 0.05) * 30.0;
        float halo = exp(-ang / max(px * 60.0, 1.0e-5)) * 2.0;
        // four soft spikes
        vec2 rel = (uv - hole_uv) * screen_res;
        float spikes = exp(-abs(rel.x) * 0.5) * exp(-abs(rel.y) * 0.004) + exp(-abs(rel.y) * 0.5) * exp(-abs(rel.x) * 0.004);
        col += vec3(0.9, 0.95, 1.0) * fs_bh_pull.z * (core + halo + spikes * 3.0);
    }

    // Deep space, outside the branches so the derivatives are taken with every pixel of the quad here: the footprint is
    // how far the seen direction moves between neighbouring pixels, the lens's magnification included. Across a branch
    // boundary (the shadow's edge, the scene's silhouette) the step is not a footprint: it is clamped to the range a
    // lens can give, and where it is that large the stars fade out anyway.
    vec3 sp_dx = dFdx(sp_dir);
    vec3 sp_dy = dFdy(sp_dir);
    sp_dx *= clamp(length(sp_dx), 0.05 * px, 50.0 * px) / max(length(sp_dx), 1.0e-12);
    sp_dy *= clamp(length(sp_dy), 0.05 * px, 50.0 * px) / max(length(sp_dy), 1.0e-12);
    if (sp_w > 1.0e-3)
    {
        col += sp_w * fs_bh_space(sp_dir, sp_dx, sp_dy, axis, px);
    }

    col = max(col, vec3(0.0));
    // Inside a box smaller than the screen: back to the untouched scene toward its edge, so it never shows
    if (fs_bh_box_fade > 0.0)
    {
        vec2 edge = min(uv - fs_bh_rect.xy, fs_bh_rect.zw - uv) / max(fs_bh_rect.zw - fs_bh_rect.xy, vec2(1.0e-4));
        float f = smoothstep(0.0, 0.18, min(edge.x, edge.y));
        col = mix(textureLod(diffuseRect, uv, 0.0).rgb, col, f);
    }
    col *= 1.0 - fs_bh_params.w;
    frag_color = vec4(col, 1.0);
}
