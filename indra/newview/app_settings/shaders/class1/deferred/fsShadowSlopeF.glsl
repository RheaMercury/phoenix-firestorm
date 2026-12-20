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
vec4 getNormRaw(vec2 pos_screen); // deferredUtil.glsl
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

    // 2026-12-19: measured for the PCSS build too (it was compiled out under PCSS_SHADOW). Its sun filter bounds
    // the receiver plane bias by this radius (fsSunPcssLimit, shadowUtil.glsl); without it the bias went
    // unbounded on every curved receiver, and a head under a hat brim came out lit in patches inside the
    // brim's shadow, which also changed as the camera moved round.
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
            // 2026-12-19: the curvature found still changed with the camera, by up to three times on a
            // head, and a hat brim's shadow on it still came and went as the camera moved round:
            // - The drop was measured from the plane of the facet under the pixel (n, from the depth
            //   buffer). That plane tilts against the curved surface by up to half a facet's angle, and
            //   over a 3 cm chord the tilt moves the drop as much as the curvature does. Which facet and
            //   which side was probed changed with the camera. Where the g-buffer holds the mesh's own
            //   smooth normal (PBR), the drop is measured from that plane instead. A legacy normal may
            //   hold a normal map, which would bend flat walls, so legacy surfaces keep the facet's.
            // - At a silhouette the 3 cm probe can fall past the edge into the sky on both sides. Probes
            //   half as long are tried before giving up, and only then: over a coarse mesh's facets a
            //   short chord's drop is mostly the facets'.
            // - Past 8 m the probe was off, but a zoomed in camera sees a head 8 m away as sharply as one
            //   at 1 m. The probe already fades out as it gets short on screen, so the distance limit,
            //   for the depth buffer's precision, is now 16 m.
            // 2026-12-19: on legacy surfaces (most avatar skin) the facet plane's tilt still moved the drop with
            // the camera, and a few texels of a face in its own sun shadow lit up and danced as the camera
            // turned. Both sides of each chord are now probed: averaging the two drops cancels the tilt (it
            // adds to one side and takes the same from the other), so the mean is the curvature alone,
            // whichever facet the camera sees. A probe that lands short of its span along the tangent is the
            // near side of the curve hiding the point aimed at, and fades out.
            // The smallest drop told apart from depth noise: a millimetre at 2 m and beyond, less nearer
            // (a fixed millimetre cut a head's curvature to a third when seen from 1 m, varying with the
            // angle, and the shadow of a hat brim came and went as the camera moved)
            float min_drop = 0.001 * clamp(-pos.z * 0.5, 0.25, 1.0);
            if (t2 > 0.25 && -pos.z < 16.0 && -pos.z > 0.05)
            {
                // 2026-12-20: Only fetch the material flag and geometric normal for active probes.
                vec3 plane_n = n;
                if (GET_GBUFFER_FLAG(getNormRaw(tc).w, GBUFFER_FLAG_HAS_PBR))
                {
                    vec3 g = getGeoNorm(tc);
                    float g2 = dot(g, g);
                    g = g2 > 1.0e-8 ? g * inversesqrt(g2) : n;
                    plane_n = dot(g, n) > 0.95 ? g : n;
                }
                // probes 0 and 1: 3 cm towards and away from the light; 2 and 3: the same at 1.5 cm
                float pdrop[4];
                float pchord[4];
                float psteps[4];
                float palong[4]; // how fully the probe reached its span along the tangent, 0 to 1
                bool pok[4];
                for (int i = 0; i < 4; ++i)
                {
                    float span = i < 2 ? 0.030 : 0.015; // metres along the tangent
                    float dir = (i & 1) == 0 ? 1.0 : -1.0;
                    // Invert the local screen basis and account for perspective.
                    vec2 steps = dir * vec2(dot(dy, side), -dot(dx, side)) *
                                 (span * pos.z / ((pos.z + dir * span * tangent.z) * dot(cross(dx, dy), n)));
                    vec2 probe = tc + round(steps) * px;
                    pdrop[i] = 0.0;
                    pchord[i] = 0.0;
                    psteps[i] = dot(steps, steps);
                    palong[i] = 0.0;
                    pok[i] = false;
                    if (psteps[i] > 4.0 && all(greaterThan(probe, vec2(0.0))) && all(lessThan(probe, vec2(1.0))))
                    {
                        bool sky;
                        vec3 delta = fsSlopeNeighbour(probe, sky) - pos;
                        pdrop[i] = -dot(delta, plane_n);
                        pchord[i] = dot(delta, delta);
                        // A point far past the chord's length or far above the plane is something else in
                        // front (a brim), not this surface. One that falls well short of the span along the
                        // tangent is the near side of the curve hiding the point aimed at, whose drop is too
                        // small (it made a head's curvature vanish from some cameras). It fades out rather
                        // than switching off, so neighbouring pixels along a shadow edge don't step.
                        // 2026-12-20: Across a tight convex ridge the chord turns
                        // away from the tangent. Its drop still measures curvature
                        // even when its tangent projection is short. Only credit
                        // that drop within the intended reach, fading through 1.2
                        // spans so a distant surface cannot supply the extra support.
                        float local = 1.0 - smoothstep(1.0, 1.44, pchord[i] / (span * span));
                        float reach = max(dir * dot(delta, tangent), pdrop[i] * local);
                        palong[i] = smoothstep(0.35, 0.6, reach / span);
                        pok[i] = !sky && pchord[i] < 0.01 && pdrop[i] > -0.5 * span && palong[i] > 0.0;
                    }
                }
                // The most curved of: the first usable single chord (towards the light first, long first, as
                // before), both sides of the long chord, and both sides of the short chord. Taking the most
                // curved keeps the shadow about where it was; the two sided means add it where a tilted
                // facet hid the curvature from a single chord.
                float bend_probe = 0.0;
                bool both_long = pok[0] && pok[1];
                for (int c = 0; c < 3; ++c)
                {
                    bool have = false;
                    float drop = 0.0;
                    float chord2 = 0.0;
                    float steps2 = 0.0;
                    float along = 0.0;
                    if (c == 1 && both_long)
                    {
                        have = true;
                        drop = 0.5 * (pdrop[0] + pdrop[1]);
                        chord2 = 0.5 * (pchord[0] + pchord[1]);
                        steps2 = min(psteps[0], psteps[1]);
                        along = min(palong[0], palong[1]);
                    }
                    else if (c == 0)
                    {
                        for (int i = 0; i < 4 && !have; ++i)
                        {
                            if (pok[i])
                            {
                                have = true;
                                drop = pdrop[i];
                                chord2 = pchord[i];
                                steps2 = psteps[i];
                                along = palong[i];
                                // 2026-12-20: If the opposite side is occluded, the
                                // long and short samples on this side still measure
                                // a bend. Cancel the facet's linear tilt using
                                // drop(l) = tilt*l + curvature*l*l/2. Require a
                                // resolved long drop and well separated samples.
                                if (!both_long && i < 2 && pok[i+2] && drop > min_drop)
                                {
                                    float ratio = sqrt(pchord[i+2] / max(chord2, 1e-10));
                                    float paired = (ratio * drop - pdrop[i+2]) / max(ratio * (1.0 - ratio), 0.01);
                                    float trust = smoothstep(0.25, 0.4, ratio) * (1.0 - smoothstep(0.6, 0.75, ratio))
                                                * palong[i+2] * smoothstep(4.0, 16.0, psteps[i+2]);
                                    drop = mix(drop, clamp(paired, drop, 2.0 * drop), trust);
                                }
                            }
                        }
                    }
                    else if (c == 2 && pok[2] && pok[3])
                    {
                        have = true;
                        drop = 0.5 * (pdrop[2] + pdrop[3]);
                        chord2 = 0.5 * (pchord[2] + pchord[3]);
                        steps2 = min(psteps[2], psteps[3]);
                        along = min(palong[2], palong[3]);
                    }
                    // Planar or gently concave: nothing to bound.
                    if (have && drop > min_drop)
                    {
                        // Fade the extra curvature out as the probe loses
                        // support. Switching the cap abruptly causes pops.
                        float support = along * smoothstep(0.25, 0.36, t2) *
                                        (1.0 - smoothstep(12.0, 16.0, -pos.z)) *
                                        smoothstep(4.0, 16.0, steps2) *
                                        smoothstep(min_drop, 2.0 * min_drop, drop) *
                                        (1.0 - smoothstep(0.0036, 0.01, chord2));
                        bend_probe = max(bend_probe, (2.0 * drop / chord2) * support);
                    }
                }
                if (bend_probe > 1.0 / FS_SLOPE_CURVE_RANGE)
                {
                    float r = max(0.01, 1.0 / bend_probe);
                    radius = radius > 0.0 ? min(radius, r) : r;
                }
            }
        }
    }
    return n;
}
