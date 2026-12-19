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

#define FS_SLOPE_CURVE_RANGE 50.0   // metres from the camera: past this the depth buffer is too coarse to tell

// view space position of the pixel at tc, and whether it is sky
vec3 fsSlopeNeighbour(vec2 tc, out bool sky)
{
    float d = getDepth(tc);
    sky = isFarDepth(d);
    return getPositionWithDepth(tc, d).xyz;
}

// Radius of curvature of the surface along one screen axis, from the pixel (pos, normal n facing the
// camera) and its neighbours pa at ta and pb at tb on either side. Convex surfaces only: a concave one
// rises toward the light faster than its plane, and keeps the plane bias (a huge radius back). Two
// readings, the depth's bulge over the chord and the turn of the geometric normal, and the larger
// radius is kept: the depth's rounding reads a flat surface as gently curved, and a normal map turns
// the normal of a flat one, but neither makes the other curve too.
float fsSlopeRadius(vec3 pos, vec3 n, vec3 pa, vec3 pb, vec2 ta, vec2 tb)
{
    vec3 dp = pb - pa;
    float h = dot(pos - 0.5 * (pa + pb), n);
    float k = dot(getGeoNorm(tb) - getGeoNorm(ta), dp);
    if (!(h > 0.0) || !(k > 0.0))
    {
        return 1.0e20;
    }
    float dp2 = dot(dp, dp);
    return max(0.125 * dp2 / h, dp2 / k);
}

// Geometric normal (view space, facing the camera) of the surface at tc, view space position pos.
// Of the two neighbours along each screen axis, the one whose depth continues this pixel's better
// is used, so a pixel at an object's edge takes the slope of its own surface. A pixel with no
// such neighbour on an axis (a sliver one pixel wide, sky around) keeps fallback.
// radius: the surface's radius of curvature in metres for the sun shadow's bias
// (fsSampleDirectionalShadowCurved), the tighter of the two axes that have both neighbours on the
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
    if (len < 1.0e-12)
    {
        return fallback;
    }
    n /= len;
    n = dot(n, pos) > 0.0 ? -n : n;

    if (-pos.z < FS_SLOPE_CURVE_RANGE)
    {
        float r = 1.0e20;
        if (max(el, er) <= limit)
        {
            r = min(r, fsSlopeRadius(pos, n, pl, pr, tc - vec2(px.x, 0.0), tc + vec2(px.x, 0.0)));
        }
        if (max(ed, eu) <= limit)
        {
            r = min(r, fsSlopeRadius(pos, n, pd, pu, tc - vec2(0.0, px.y), tc + vec2(0.0, px.y)));
        }
        radius = r < 1.0e19 ? max(r, 0.01) : 0.0;
    }
    return n;
}
