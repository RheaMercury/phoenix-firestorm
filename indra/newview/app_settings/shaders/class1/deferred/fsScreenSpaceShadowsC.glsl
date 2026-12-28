/**
 * @file fsScreenSpaceShadowsC.glsl
 * @brief FSRenderScreenSpaceShadows: the sun's screen-space shadow, marched along the light's screen-space lines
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

// fsscreenspaceshadows.cpp puts "#version 430 core", REVERSE_Z (as the global defines have it) and
// fsScreenSpaceShadowsUtil.glsl in front of this.
//
// The technique is Graham Aldridge's screen-space shadows for Days Gone (Bend Studio, "Inside Bend: Screen Space
// Shadows", https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/). This is an implementation written
// from that description; no code is taken from Bend's sample.
//
// Every ray toward a directional light, projected onto the screen, runs through one point: the light's own
// projection (or, for a light behind the camera, away from the projection of the opposite direction). So pixels
// lying on one of those screen lines share their shadow rays' samples: a pixel's ray continues through the pixels
// beyond it on the same line. One work group takes 64 consecutive pixels of one line, reads the depth along the
// line once into shared memory (the 64 pixels plus the 64 the furthest of them reaches), and every pixel then
// tests its 64 samples from there: 128 depth reads per 64 pixels instead of 4096.
//
// The screen is cut into four sectors around the light's point, one per direction of the major axis (+x, -x,
// +y, -y), each a dispatch. In a sector, a pixel's major offset m from the light's point is a whole number plus
// the sector's fraction (pixel centres), and a line is a slope q: minor offset = q m, |q| <= 1. Lines step one
// pixel along the major axis. The sector is cut into bands of 64 along m; in a band, the lines' (one per group)
// slopes are 1 / m_far apart, m_far being the band's far end from the light's point: there they
// are a pixel apart, nearer the light closer together, so every pixel of the band lies on one (some on several,
// of which the line nearest the pixel centre owns the write).
//
// No temporal filtering: every frame stands alone, and the light map blur that follows softens its edges.
//
// The groups are numbered in one run across the bands: a band's line count grows with its distance from the
// light's point, so a (lines, bands) grid sized for the widest band would leave many groups of the nearer bands
// with nothing to do. fs_sss_band_start holds each band's first group (a running total of the line counts), and
// a group finds its band by a binary search over it.
//
// With FS_SSS_LINEAR (FSRenderScreenSpaceShadowsHalfRes) the pass runs on a grid of half the screen's width and
// height: depthMap is then the half-size image of view distances fsScreenSpaceShadowsDownC.glsl made (the
// nearest of each 2x2 block), fs_sss_size that grid, and a "pixel" below one of its texels.

layout(local_size_x = 64) in;

#define FS_SSS_WAVE 64
#define FS_SSS_SAMPLES 64
#define FS_SSS_LINE 128     // FS_SSS_WAVE + FS_SSS_SAMPLES
#define FS_SSS_BAND_VEC4 65 // as fsscreenspaceshadows.cpp: room for 259 bands and the total

layout(binding = 0, r8) uniform writeonly image2D fs_sss_out;

uniform vec3 fs_sss_light;      // xy: the light's point on the screen (pixels); z: +1 rays run toward it, -1 away
uniform ivec2 fs_sss_axis;      // the sector's major axis (0 x, 1 y) and its direction (+1, -1)
uniform vec2 fs_sss_band0;      // the major offset of the sector's first pixel on screen, and the sector's pixel count along m
uniform int fs_sss_bands;       // the sector's band count
uniform ivec4 fs_sss_band_start[FS_SSS_BAND_VEC4];  // band b's first group at [b / 4][b % 4]; [fs_sss_bands] is the total

float fsSSSDistanceAt(ivec2 p);                                          // fsScreenSpaceShadowsUtil.glsl
vec3 fsSSSDistancesOnLine(vec2 p, int major);
bool fsSSSRayFrom(ivec2 px, float px_dist, vec2 frag, float dist, out vec4 clip_start, out vec4 clip_end);

shared vec3 fs_sss_line[FS_SSS_LINE];     // the two distances beside the line, and how much the second counts

int fsSSSBandStart(int b)
{
    return fs_sss_band_start[b >> 2][b & 3];
}

// The screen position (pixels) at major offset m on the line of slope q
vec2 fsSSSPoint(float m, float q)
{
    return fs_sss_axis.x == 0 ? vec2(fs_sss_light.x + float(fs_sss_axis.y) * m, fs_sss_light.y + q * m)
                              : vec2(fs_sss_light.x + q * m, fs_sss_light.y + float(fs_sss_axis.y) * m);
}

// The pixel at major offset m on the line of slope q
ivec2 fsSSSPixel(float m, float q)
{
    return ivec2(floor(fsSSSPoint(m, q)));
}

// The major offset of a screen position (pixels)
float fsSSSMajor(vec2 s)
{
    return fs_sss_axis.x == 0 ? float(fs_sss_axis.y) * (s.x - fs_sss_light.x) : float(fs_sss_axis.y) * (s.y - fs_sss_light.y);
}

void main()
{
    int t = int(gl_LocalInvocationID.x);
    bool toward = fs_sss_light.z > 0.0;

    // This band: the last whose first group is at or before this one (a band without lines has the same first
    // group as the next, and is passed over). The same for the whole group.
    // A large dispatch comes as rows (at most 65535 groups wide), the last row's tail past the total with
    // nothing to do.
    int group_i = int(gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x);
    bool group_in = group_i < fsSSSBandStart(fs_sss_bands);
    int band_lo = 0;
    int band_hi = fs_sss_bands;
    while (band_hi - band_lo > 1)
    {
        int mid = (band_lo + band_hi) >> 1;
        if (fsSSSBandStart(mid) <= group_i)
        {
            band_lo = mid;
        }
        else
        {
            band_hi = mid;
        }
    }
    int line_in_band = group_i - fsSSSBandStart(band_lo);

    // This band, and this group's line in it
    int band_u = band_lo * FS_SSS_WAVE;
    float lead_m = fs_sss_band0.x + float(band_u);
    float tail_m = lead_m + float(FS_SSS_WAVE - 1);
    float l_minor = fs_sss_axis.x == 0 ? fs_sss_light.y : fs_sss_light.x;
    float size_minor = float(fs_sss_axis.x == 0 ? fs_sss_size.y : fs_sss_size.x);
    float n_lo = -l_minor;                  // the screen's minor edges, as offsets from the light's point
    float n_hi = size_minor - l_minor;
    float m_near = max(lead_m, 0.5);
    float q_lo = max(n_lo < 0.0 ? n_lo / m_near : n_lo / tail_m, -1.0);
    float q_hi = min(n_hi > 0.0 ? n_hi / m_near : n_hi / tail_m, 1.0);
    // Lines a whole pixel apart at the band's far end left a texel there unwritten now and then (the float rounding of
    // floor(light + q m) put two neighbouring lines on one pixel), and the image is not cleared each frame, so it kept an
    // old frame's shadow. Allow at least 1% extra lines. Near the horizon, q and q*m
    // can each lose about one float epsilon times the distance in pixels.
    // Keep this in sync with make_sector in fsscreenspaceshadows.cpp.
    float ray_scale = max(tail_m * max(1.01, 1.0 + tail_m * 2.4e-7) + 1.0, 1.0);
    float j = floor(q_lo * ray_scale) + float(line_in_band);
    bool group_live = group_in && q_lo <= q_hi && j <= ceil(q_hi * ray_scale);   // the same for the whole group
    float q = j / ray_scale;

    // The depth along the line, read on the line itself (fsSSSDistancesOnLine): toward the light, the 64 samples
    // before the band's first pixel come first; away from it, they follow its last
    float base_m = toward ? lead_m - float(FS_SSS_SAMPLES) : lead_m;
    if (group_live)
    {
        for (int i = t; i < FS_SSS_LINE; i += FS_SSS_WAVE)
        {
            float m = base_m + float(i);
            // past the light's point the line has left the light (toward it only)
            fs_sss_line[i] = m >= 0.0 ? fsSSSDistancesOnLine(fsSSSPoint(m, q), fs_sss_axis.x) : vec3(FS_SSS_NONE, FS_SSS_NONE, 0.0);
        }
    }
    memoryBarrierShared();
    barrier();
    if (!group_live)
    {
        return;
    }

    // This invocation's pixel
    if (float(band_u + t) >= fs_sss_band0.y)
    {
        return;
    }
    int pix_i = toward ? FS_SSS_SAMPLES + t : t;
    float m_px = base_m + float(pix_i);
    ivec2 px = fsSSSPixel(m_px, q);
    if (any(lessThan(px, ivec2(0))) || any(greaterThanEqual(px, fs_sss_size)))
    {
        return;     // a line runs past the screen's minor edge
    }

    // 2026-12-19: several lines can land on this pixel yet see different blockers farther
    // along the ray. Give it one sector (X wins diagonals) and one line in that sector.
    vec2 delta_px = vec2(px) + 0.5 - fs_sss_light.xy;
    int major = abs(delta_px.x) >= abs(delta_px.y) ? 0 : 1;
    if (major != fs_sss_axis.x || (delta_px[major] < 0.0 ? -1 : 1) != fs_sss_axis.y)
    {
        return;
    }
    // Choose the closest line among those that really hit, including at a rounded
    // band boundary. Projection along the minor axis is monotonic in j.
    float minor = delta_px[1 - major];
    float nearest = m_px > 0.0 ? floor(minor * ray_scale / m_px + 0.5) : 0.0;
    if ((j > nearest && line_in_band > 0 && all(equal(fsSSSPixel(m_px, (j - 1.0) / ray_scale), px))) ||
        (j < nearest && j < ceil(q_hi * ray_scale) && all(equal(fsSSSPixel(m_px, (j + 1.0) / ray_scale), px))))
    {
        return;
    }

    // The ray starts where the line crosses this pixel, at the line's distance there, so it runs along the line
    // and meets the samples on it: from the pixel's centre, up to half a pixel beside the line, it missed them by
    // that much and a surface seen at an angle shadowed itself
    float visibility = 1.0;
    vec4 c0;
    vec4 c1;
    vec3 own = fs_sss_line[pix_i];
    if (fsSSSRayFrom(px, fsSSSDistanceAt(px), fsSSSPoint(m_px, q), own.z < 0.5 ? own.x : own.y, c0, c1))
    {
        float inv_w0 = 1.0 / c0.w;
        float inv_w1 = 1.0 / c1.w;
        vec2 s0 = (c0.xy * inv_w0 * 0.5 + 0.5) * fs_sss_screen;
        vec2 s1 = (c1.xy * inv_w1 * 0.5 + 0.5) * fs_sss_screen;
        float m0 = fsSSSMajor(s0);
        float dm = fsSSSMajor(s1) - m0;
        int step_i = toward ? -1 : 1;
        float span = dm * float(step_i);    // the ray's length along the line, in pixels, in the march's direction
        // A ray shorter than a pixel on screen (the light nearly straight ahead or behind) has nothing to test
        if (span >= 1.0)
        {
            // Sample k is at f = f0 + k df along the ray: the samples with 0 < f <= 1, at most FS_SSS_SAMPLES
            float df = 1.0 / span;
            float f0 = (m_px - m0) * float(step_i) * df;
            int k_lo = int(clamp(floor(-f0 * span) + 1.0, 1.0, float(FS_SSS_SAMPLES + 1)));
            int k_hi = int(clamp(floor((1.0 - f0) * span), 0.0, float(FS_SSS_SAMPLES)));

            // fsSSSOcclusion (fsScreenSpaceShadowsUtil.glsl) with what doesn't change along the ray taken out:
            // the bias is ray * pixel_angle * bias_px, so delta / bias is delta * (1 / ray) * inv_bias, and
            // 1 / ray is the interpolated 1 / w itself
            float inv_bias = 1.0 / (fs_sss_pixel_angle * max(fs_sss_params.w, 0.05));
            float thick_base = fs_sss_params.y;
            float thick_foot = 2.0 * fs_sss_pixel_angle;
            float shadow = 0.0;
            for (int k = k_lo; k <= k_hi; ++k)
            {
                float f = f0 + float(k) * df;   // how far along the ray this sample is
                float inv_ray = mix(inv_w0, inv_w1, f);
                float ray = 1.0 / inv_ray;
                vec3 scene = fs_sss_line[pix_i + step_i * k];
                vec2 delta = ray - scene.xy;    // positive: the scene is in front of the ray
                vec2 front = clamp((delta * inv_ray * inv_bias - 0.5) * (1.0 / 3.0), 0.0, 1.0);
                if (max(front.x, front.y) > 0.0)
                {
                    float thickness = thick_base + thick_foot * ray;
                    vec2 back = clamp(2.0 - 2.0 * delta / thickness, 0.0, 1.0);
                    float along = max(f, float(k) * (1.0 / float(FS_SSS_SAMPLES)));
                    float fade = 1.0 - smoothstep(0.6, 1.0, along);
                    vec2 hidden = front * back;
                    shadow = max(shadow, mix(hidden.x, hidden.y, scene.z) * fade);
                    if (shadow >= 0.999)
                    {
                        break;
                    }
                }
            }
            visibility = 1.0 - shadow * clamp(fs_sss_params.z, 0.0, 1.0);
        }
    }
    imageStore(fs_sss_out, px, vec4(visibility));
}
