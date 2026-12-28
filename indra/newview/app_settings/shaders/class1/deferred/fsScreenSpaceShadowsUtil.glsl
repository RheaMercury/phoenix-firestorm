/**
 * @file fsScreenSpaceShadowsUtil.glsl
 * @brief FSRenderScreenSpaceShadows: the ray and occlusion test shared by the compute pass and the fragment march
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

// Linked into the fragment march (fsScreenSpaceShadowsF.glsl with FS_SSS_MARCH) by the shader loader, and put in
// front of the compute pass (fsScreenSpaceShadowsC.glsl) by fsscreenspaceshadows.cpp. See there for the method.
//
// Distances are view distances in metres (positive, in front of the camera). The ray runs from the pixel's
// surface, lifted off it along its normal, toward the sun for fs_sss_params.x metres. Its depth is interpolated
// as 1 / w, which is linear in screen space along the ray's projection, so any screen position along it gives the
// ray's exact distance there.
//
// With FS_SSS_LINEAR (the half-resolution compute pass, FSRenderScreenSpaceShadowsHalfRes) depthMap holds view
// distances already (fsScreenSpaceShadowsDownC.glsl), on a grid of half the screen's width and height, and
// fs_sss_screen is the screen's size in that grid's texels (half the full size, not rounded up).

uniform sampler2D depthMap;
uniform ivec2 fs_sss_size;          // the size of the grid depthMap is read on (the depth buffer's, or half of it)
uniform vec2 fs_sss_screen;         // the screen's size in texels of that grid, for screen to clip space
uniform mat4 fs_sss_proj;           // the projection the depth was written with (reversed under REVERSE_Z)
uniform mat4 fs_sss_inv_proj;
uniform vec3 fs_sss_light_dir;      // toward the sun (or the moon), view space, unit length
uniform vec4 fs_sss_params;         // ray length (m), thickness (m), strength (0-1), bias (pixel sizes)
uniform float fs_sss_pixel_angle;   // a pixel's size, in metres, one metre from the camera

#define FS_SSS_NONE 1.0e30          // the sky, off screen, or past the light's point: occludes nothing

// The view distance of a raw depth sample. The inverse projection's z and w rows don't depend on x and y.
float fsSSSDistance(float depth)
{
#ifdef REVERSE_Z
    if (depth <= 0.0)
    {
        return FS_SSS_NONE;
    }
    float ndc_z = depth;
#else
    if (depth >= 1.0)
    {
        return FS_SSS_NONE;
    }
    float ndc_z = depth * 2.0 - 1.0;
#endif
    float z = fs_sss_inv_proj[2].z * ndc_z + fs_sss_inv_proj[3].z;
    float w = fs_sss_inv_proj[2].w * ndc_z + fs_sss_inv_proj[3].w;
    return -z / w;
}

float fsSSSDistanceAt(ivec2 p)
{
    if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, fs_sss_size)))
    {
        return FS_SSS_NONE;
    }
#ifdef FS_SSS_LINEAR
    return texelFetch(depthMap, p, 0).r;
#else
    return fsSSSDistance(texelFetch(depthMap, p, 0).r);
#endif
}

// The view position at a screen position (pixels) and view distance
vec3 fsSSSViewPos(vec2 frag, float dist)
{
    vec2 ndc_xy = frag / fs_sss_screen * 2.0 - 1.0;
    vec4 p = fs_sss_inv_proj * vec4(ndc_xy, 0.5, 1.0);  // any point on the pixel's line of sight
    vec3 v = p.xyz / p.w;
    return v * (dist / max(-v.z, 1e-6));
}

// The surface's geometric normal from the depth around the pixel, each axis taken from the side whose depth
// continues the surface (not across an edge). Facing the camera.
vec3 fsSSSNormal(ivec2 px, vec3 pos, float dist)
{
    float dr = fsSSSDistanceAt(px + ivec2(1, 0));
    float dl = fsSSSDistanceAt(px - ivec2(1, 0));
    float du = fsSSSDistanceAt(px + ivec2(0, 1));
    float dd = fsSSSDistanceAt(px - ivec2(0, 1));
    float er = abs(dr - dist);
    float el = abs(dl - dist);
    float eu = abs(du - dist);
    float ed = abs(dd - dist);
    if (min(er, el) > 1.0e20 || min(eu, ed) > 1.0e20)
    {
        return -normalize(pos);     // a lone pixel against the sky
    }
    vec2 c = vec2(px) + 0.5;
    vec3 ddx = er < el ? fsSSSViewPos(c + vec2(1.0, 0.0), dr) - pos : pos - fsSSSViewPos(c - vec2(1.0, 0.0), dl);
    vec3 ddy = eu < ed ? fsSSSViewPos(c + vec2(0.0, 1.0), du) - pos : pos - fsSSSViewPos(c - vec2(0.0, 1.0), dd);
    vec3 n = cross(ddx, ddy);
    float len2 = dot(n, n);
    if (!(len2 > 1.0e-20))
    {
        return -normalize(pos);
    }
    n *= inversesqrt(len2);
    return dot(n, pos) > 0.0 ? -n : n;
}

// A shadow ray in clip space: from a point of pixel px's surface (lifted off it by the bias along the normal, so
// the steps of a surface's own depth seen at a glancing angle don't shadow it) toward the light. False when there
// is no ray: the sky, or a ray that would pass the camera's near plane at once. The point is at screen position
// frag (pixels) and view distance dist: the compute pass starts the ray on its screen line, which passes through
// the pixel but rarely through its centre. The normal is pixel px's, from px_dist, its distance at the centre.
bool fsSSSRayFrom(ivec2 px, float px_dist, vec2 frag, float dist, out vec4 clip_start, out vec4 clip_end)
{
    clip_start = vec4(0.0);
    clip_end = vec4(0.0);
    if (dist >= FS_SSS_NONE * 0.5 || px_dist >= FS_SSS_NONE * 0.5)
    {
        return false;
    }
    vec3 pos = fsSSSViewPos(frag, dist);
    float foot = dist * fs_sss_pixel_angle;     // the pixel's size there
    vec3 start = pos + fsSSSNormal(px, fsSSSViewPos(vec2(px) + 0.5, px_dist), px_dist) * (foot * fs_sss_params.w);
    float len = fs_sss_params.x;
    if (fs_sss_light_dir.z > 0.0)
    {
        // the light is behind the camera: the ray comes toward it, stop it short of the near plane
        len = min(len, (-start.z - 0.05) / fs_sss_light_dir.z);
    }
    if (!(len > 0.0) || -start.z <= 0.05)
    {
        return false;
    }
    clip_start = fs_sss_proj * vec4(start, 1.0);
    clip_end = fs_sss_proj * vec4(start + fs_sss_light_dir * len, 1.0);
    return clip_start.w > 0.0 && clip_end.w > 0.0;
}

// The ray from pixel px's centre, at its view distance dist (the fragment march)
bool fsSSSRay(ivec2 px, float dist, out vec4 clip_start, out vec4 clip_end)
{
    return fsSSSRayFrom(px, dist, vec2(px) + 0.5, dist, clip_start, clip_end);
}

// Two neighbouring distances count as one surface (and so are interpolated between) within this share of the
// nearer: a ground seen down to about 3 degrees above its horizon at 1080p, while a step to a separate surface
// (an arm a few centimetres before the body two metres away) still mostly falls outside
#define FS_SSS_SAME_SURFACE 0.05

// The view distances at screen position p (pixels) on a line whose major axis is major (0 x, 1 y), p's major
// coordinate on a pixel centre, and in z how much the second counts. The line passes between two pixel centres
// along the minor axis. When they are one surface the distance is interpolated between them at p (as 1 / distance,
// which a plane has linear on screen), the same in x and y. Else x and y are the two pixels' own distances: the
// caller tests both and blends the results. Taking the nearer pixel's alone turned a whole ray's shadow on or off
// when the camera moved by a fraction of a pixel, and contact shadows flickered along every edge. Reading that pixel alone put the sample up to a pixel beside
// the line, and on a surface seen at an angle the pixel beside it is nearer by more than the bias: the ground
// shadowed itself in thin arcs, a pattern from where the line's rounding changes row.
vec3 fsSSSDistancesOnLine(vec2 p, int major)
{
    int minor = 1 - major;
    float m = p[minor] - 0.5;
    float lo = floor(m);
    float t = m - lo;
    ivec2 a = ivec2(floor(p));
    a[minor] = int(lo);
    ivec2 b = a;
    b[minor] += 1;
    float da = fsSSSDistanceAt(a);
    float db = fsSSSDistanceAt(b);
    if (max(da, db) >= FS_SSS_NONE * 0.5 || abs(da - db) > FS_SSS_SAME_SURFACE * min(da, db))
    {
        return vec3(da, db, t);
    }
    return vec3(vec2(1.0 / mix(1.0 / da, 1.0 / db, t)), t);
}

// How much a scene sample hides the ray at one of its points, 0 to 1. ray and scene are view distances there;
// along is how far along the ray (0 to 1, the larger of the length and sample count shares), for a soft end.
// The scene must be in front of the ray by more than the bias (a pixel's size or so, scaled with the distance,
// against depth steps and the pixel's own surface), and by less than the thickness assumed for what is in front:
// further than that and the ray passes behind it. Both ends ramp, over three times the bias and over half the
// thickness, so shadow edges don't flicker as the camera moves: with shorter ramps a depth step of a pixel's size
// was enough to turn a shadow on or off.
float fsSSSOcclusion(float ray, float scene, float along)
{
    float foot = ray * fs_sss_pixel_angle;
    float bias = foot * max(fs_sss_params.w, 0.05);
    float thickness = fs_sss_params.y + 2.0 * foot;
    float delta = ray - scene;      // positive: the scene is in front of the ray
    float front = clamp((delta / bias - 0.5) * (1.0 / 3.0), 0.0, 1.0);
    float back = clamp((thickness - delta) / (0.5 * thickness), 0.0, 1.0);
    float fade = 1.0 - smoothstep(0.6, 1.0, along);
    return front * back * fade;
}
