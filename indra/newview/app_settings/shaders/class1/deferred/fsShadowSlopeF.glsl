/**
 * @file class1/deferred/fsShadowSlopeF.glsl
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

// Sun shadow bias from the depth buffer's slope (FSRenderShadowSlopeBias), for the deferred sun
// programs (sunLightF / sunLightSSAOF, permutation FS_SHADOW_DEPTH_SLOPE). The sun shadow lookup
// (shadowUtil.glsl) lowers each tap's reference depth by the receiver's depth slope in the shadow
// map, which it measures along the normal it is given, and offsets the lookup toward the light
// by the angle between that normal and the light. With the g-buffer's shading normal, normal maps
// tilt that plane per pixel: the slope comes out wrong (acne on bumpy walls, or too much bias and
// light leaking under contact points) and the offset follows the bumps. Here the normal is that
// of the surface as drawn, from the positions of the neighbouring pixels, so the per-tap bias
// matches the real receiver plane and the constant bias can be smaller (the C++ side scales it by
// FSRenderShadowSlopeBiasConstant), so shadows sit closer to their casters.

uniform vec2 screen_res;
uniform int cube_snapshot;

float getDepth(vec2 pos_screen);
bool isFarDepth(float d);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);
vec3 getGeoNorm(vec2 pos_screen);
vec3 fsShadowLightDir(); // shadowUtil.glsl

#define FS_SLOPE_CURVE_RANGE 50.0   // metres from the camera: past this the depth buffer is too coarse to tell

// view space position of the pixel at tc, and whether it is sky
vec3 fsSlopeNeighbour(vec2 tc, out bool sky)
{
    float d = getDepth(tc);
    sky = isFarDepth(d);
    return getPositionWithDepth(tc, d).xyz;
}

// 2026-12-19: a cylinder curves across its axis but not along it. Measure the
// normal turn along the light tangent, requiring convex depth as well. Limit
// the normal turn to the bend supported by the depth chord (legacy shading
// normals may contain a normal map). Planar chords need no normal reads.
float fsSlopeTurn(vec3 pos, vec3 n, vec3 tangent, vec3 pa, vec3 pb, vec2 ta, vec2 tb)
{
    float h = dot(pos - 0.5 * (pa + pb), n);
    if (!(h > 0.0))
    {
        return 0.0;
    }
    vec3 dp = pb - pa;
    vec3 dn = getGeoNorm(tb) - getGeoNorm(ta);
    float turn = dot(dn, dp);
    if (!(turn > 0.0))
    {
        return 0.0;
    }
    return dot(dn, tangent) * min(1.0, 8.0 * h / turn);
}

// At a silhouette one neighbour is sky or another surface. Use the next
// point inward so the last pixel measures curvature along the same axis.
float fsSlopeAxis(vec2 tc, vec2 step_uv, vec3 pos, vec3 n, vec3 tangent,
                  vec3 a, vec3 b, float ea, float eb, float limit, out vec3 chord)
{
    if (max(ea, eb) <= limit)
    {
        chord = b - a;
        return fsSlopeTurn(pos, n, tangent, a, b, tc - step_uv, tc + step_uv);
    }
    bool forward = eb < ea;
    vec3 mid = forward ? b : a;
    chord = forward ? 2.0 * (b - pos) : 2.0 * (pos - a);
    vec2 far_uv = tc + (forward ? 2.0 : -2.0) * step_uv;
    bool sky;
    vec3 other = fsSlopeNeighbour(far_uv, sky);
    if (sky || abs(other.z - mid.z) > limit || any(lessThan(far_uv, vec2(0.0))) ||
        any(greaterThanEqual(far_uv, vec2(1.0))))
    {
        return 0.0;
    }
    chord = forward ? other - pos : pos - other;
    float turn = fsSlopeTurn(mid, n, tangent, pos, other, tc, far_uv);
    return forward ? turn : -turn;
}

// Geometric normal (view space, facing the camera) of the surface at tc, view space position pos.
// Of the two neighbours along each screen axis, the one whose depth continues this pixel's better
// is used, so a pixel at an object's edge takes the slope of its own surface. A pixel with no
// such neighbour on an axis (a sliver one pixel wide, sky around) keeps fallback.
// radius: the surface's radius of curvature in metres for the sun shadow's bias
// (fsSampleDirectionalShadowCurved), along the light tangent on the
// surface; 0 where flat, concave or unknown.
vec3 fsDepthSlopeNormal(vec2 tc, vec3 pos, vec3 fallback, out float radius)
{
    radius = 0.0;
    if (cube_snapshot != 0)
    {
        return fallback;
    }
    vec2 px = 1.0 / screen_res;
    bool sl, sr, sd, su;
    vec3 pl = fsSlopeNeighbour(tc - vec2(px.x, 0.0), sl);
    vec3 pr = fsSlopeNeighbour(tc + vec2(px.x, 0.0), sr);
    vec3 pd = fsSlopeNeighbour(tc - vec2(0.0, px.y), sd);
    vec3 pu = fsSlopeNeighbour(tc + vec2(0.0, px.y), su);

    float el = sl ? 1.0e20 : abs(pos.z - pl.z);
    float er = sr ? 1.0e20 : abs(pr.z - pos.z);
    float ed = sd ? 1.0e20 : abs(pos.z - pd.z);
    float eu = su ? 1.0e20 : abs(pu.z - pos.z);

    // a step bigger than this along both neighbours of an axis is an edge on both sides; a
    // surface seen at a grazing angle steps by up to about this much per pixel at its distance
    float limit = 0.1 * abs(pos.z) + 0.1;
    if (min(el, er) > limit || min(ed, eu) > limit)
    {
        return fallback;
    }

    vec3 dx = er < el ? pr - pos : pos - pl;
    vec3 dy = eu < ed ? pu - pos : pos - pd;
    vec3 n = cross(dx, dy);
    float len = length(n);
    if (!(len >= 1.0e-12 && len < 1.0e30)) // also NaN and Inf, without isinf (AMD may compile it out)
    {
        return fallback;
    }
    n /= len;
    n = dot(n, pos) > 0.0 ? -n : n;

#ifndef PCSS_SHADOW
    if (-pos.z < FS_SLOPE_CURVE_RANGE)
    {
        vec3 light = fsShadowLightDir();
        float nl = dot(n, light);
        vec3 tangent = light - nl * n;
        // Express the unit tangent in the two screen chords. Their lengths
        // and skew change with perspective. Never span a silhouette or use
        // a missing chord to extrapolate the perpendicular curvature.
        float t2 = dot(tangent, tangent);
        if (t2 > 1.0e-4)
        {
            tangent *= inversesqrt(t2);
            vec3 side = cross(n, tangent);
            vec3 u, v;
            float ku = fsSlopeAxis(tc, vec2(px.x, 0.0), pos, n, tangent, pl, pr, el, er, limit, u);
            float kv = fsSlopeAxis(tc, vec2(0.0, px.y), pos, n, tangent, pd, pu, ed, eu, limit, v);
            float det = dot(cross(u, v), n);
            float bend = dot(v, side) * ku - dot(u, side) * kv;
            // Extremely large radii are indistinguishable from a plane here.
            if (det > 1.0e-12 && bend > det / FS_SLOPE_CURVE_RANGE)
            {
                radius = max(det / bend, 0.01);
            }

            // 2026-12-19: a brow or nose can be planar for several pixels
            // while its extrapolated slope rises through a nearby blocker.
            // Test a longer chord towards the light. A point below the
            // tangent plane bounds the radius even on a flat-shaded facet.
            // 2026-12-19: the point towards the light is often hidden from the camera (behind the curve,
            // or behind the hat brim casting the shadow), so whether the curvature was found, and the
            // shadow held, changed with the camera angle. When that probe cannot be used, the same chord
            // away from the light measures it instead: a convex surface drops below its tangent plane on
            // both sides. A usable probe towards the light that finds the surface planar is kept as is.
            for (int fs_side = 0; fs_side < 2 && t2 > 0.25 && -pos.z < 8.0 && -pos.z > 0.05; ++fs_side)
            {
                const float span = 0.030; // metres along the tangent
                float dir = fs_side == 0 ? 1.0 : -1.0;
                // Invert the local screen basis and account for perspective.
                vec2 steps = dir * vec2(dot(dy, side), -dot(dx, side)) *
                             (span * pos.z / ((pos.z + dir * span * tangent.z) * dot(cross(dx, dy), n)));
                vec2 probe = tc + round(steps) * px;
                if (dot(steps, steps) > 4.0 && all(greaterThan(probe, vec2(0.0))) &&
                    all(lessThan(probe, vec2(1.0))))
                {
                    bool sky;
                    vec3 delta = fsSlopeNeighbour(probe, sky) - pos;
                    float drop = -dot(delta, n);
                    float chord2 = dot(delta, delta);
                    // The same surface, planar or gently concave on that side: nothing to bound. A point
                    // well past the chord's length or far above the plane is something else in front (a brim).
                    // The smallest drop told apart from depth noise: a millimetre at 2 m and beyond, less nearer
                    // (a fixed millimetre cut a head's curvature to a third when seen from 1 m, varying with
                    // the angle, and the shadow of a hat brim came and went as the camera moved)
                    float min_drop = 0.001 * clamp(-pos.z * 0.5, 0.25, 1.0);
                    if (!sky && chord2 < 4.0 * span * span && drop <= min_drop && drop > -0.5 * span)
                    {
                        break;
                    }
                    if (!sky && drop > min_drop && chord2 < 0.01)
                    {
                        // Fade the extra curvature out as the probe loses
                        // support. Switching the cap abruptly causes pops.
                        float support = smoothstep(0.25, 0.36, t2) *
                                        (1.0 - smoothstep(6.0, 8.0, -pos.z)) *
                                        smoothstep(4.0, 16.0, dot(steps, steps)) *
                                        smoothstep(min_drop, 2.0 * min_drop, drop) *
                                        (1.0 - smoothstep(0.0036, 0.01, chord2));
                        float bend_probe = (2.0 * drop / chord2) * support;
                        if (bend_probe > 1.0 / FS_SLOPE_CURVE_RANGE)
                        {
                            float r = max(0.01, 1.0 / bend_probe);
                            radius = radius > 0.0 ? min(radius, r) : r;
                        }
                        break; // measured: the side away from the light is only for when this one is hidden
                    }
                }
            }
        }
    }
#endif
    return n;
}
