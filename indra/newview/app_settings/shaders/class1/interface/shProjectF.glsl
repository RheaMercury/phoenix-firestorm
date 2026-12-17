/**
 * @file class1/interface/shProjectF.glsl
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2026, Rye <rye@alchemyviewer.org>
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

// Project a probe's radiance cubemap onto second-order spherical harmonics.
//
// This replaces a Monte Carlo cosine convolution that rendered a 16x16x6 irradiance cubemap by
// re-integrating the whole environment separately for every one of its texels. The two scale on
// different quantities: that cost (output texels x samples), this costs (source texels), once.
//
// It is not an approximation of the cubemap it replaces. Ramamoorthi and Hanrahan showed that
// irradiance from ANY environment is band-limited -- convolving with a clamped cosine annihilates
// everything above the second band, so nine coefficients capture essentially all of it. The
// cubemap was an expensive encoding of a function with nine degrees of freedom.
//
// One fragment per coefficient: gl_FragCoord.x selects which, and the whole set for one probe is
// a 9x1 strip written into that probe's row. Nine fragments each walk the source, so the source
// is read nine times over; that redundancy is still far cheaper than what it replaces, and it
// keeps this to a single pass with no MRT juggling and no compute shader, which the GL floor here
// cannot assume.

out vec4 frag_color;

uniform samplerCubeArray reflectionProbes;
uniform int sourceIdx;
// Reuses the radiance pass's reserved uniform names rather than minting new slots.
uniform float mipLevel;  // source mip to integrate
uniform int   u_width;   // face edge length at that mip

// Unused, but the shared vertex stage emits it.
in vec3 vary_dir;

// Solid angle of one cubemap texel, via the exact spherical excess of its footprint on the
// sphere. A naive 1/r^3 weighting is noticeably wrong toward the face corners, where a texel
// projects to a much smaller patch than one at the centre -- and the corners are where six faces
// have to agree, so an inconsistent weight there shows up as seams in the reconstructed ambient.
float areaElement(float x, float y)
{
    return atan(x * y, sqrt(x * x + y * y + 1.0));
}

float texelSolidAngle(float u, float v, float inv_res)
{
    float x0 = u - inv_res;
    float y0 = v - inv_res;
    float x1 = u + inv_res;
    float y1 = v + inv_res;
    return areaElement(x1, y1) - areaElement(x0, y1) - areaElement(x1, y0) + areaElement(x0, y0);
}

// GL cubemap face conventions. uv spans [-1,1] across the face.
vec3 cubeDirection(int face, float u, float v)
{
    if (face == 0) return vec3( 1.0,   -v,   -u);
    if (face == 1) return vec3(-1.0,   -v,    u);
    if (face == 2) return vec3(   u,  1.0,    v);
    if (face == 3) return vec3(   u, -1.0,   -v);
    if (face == 4) return vec3(   u,   -v,  1.0);
                   return vec3(  -u,   -v, -1.0);
}

// <FS:Trish> The whole set at once: every fragment now projects all nine coefficients (the same texel
// reads, nine multiply-adds instead of one), so it can refine the set before writing its own.
//// Real second-order SH basis, evaluated for one index. Kept as a switch on a value that is
//// uniform across the whole draw (it comes from the fragment's x position, and each fragment
//// owns exactly one coefficient), so no lane in a quad disagrees about which branch it is in.
//float shBasis(int i, vec3 d)
//{
//    if (i == 0) return 0.282095;
//    if (i == 1) return 0.488603 * d.y;
//    if (i == 2) return 0.488603 * d.z;
//    if (i == 3) return 0.488603 * d.x;
//    if (i == 4) return 1.092548 * d.x * d.y;
//    if (i == 5) return 1.092548 * d.y * d.z;
//    if (i == 6) return 0.315392 * (3.0 * d.z * d.z - 1.0);
//    if (i == 7) return 1.092548 * d.x * d.z;
//                return 0.546274 * (d.x * d.x - d.y * d.y);
//}
void shBasis9(vec3 d, out float y[9])
{
    y[0] = 0.282095;
    y[1] = 0.488603 * d.y;
    y[2] = 0.488603 * d.z;
    y[3] = 0.488603 * d.x;
    y[4] = 1.092548 * d.x * d.y;
    y[5] = 1.092548 * d.y * d.z;
    y[6] = 0.315392 * (3.0 * d.z * d.z - 1.0);
    y[7] = 1.092548 * d.x * d.z;
    y[8] = 0.546274 * (d.x * d.x - d.y * d.y);
}

// FSRenderProbeSHBoost (x, its strength; 0 off) and FSRenderProbeSHAdaptiveDering (y, 1 on), after Patry,
// "Real-Time Samurai Cinema" (SIGGRAPH 2021 Advances, Ghost of Tsushima) and Sloan, "Deringing Spherical
// Harmonics" (SIGGRAPH Asia 2017). Both off: the coefficients exactly as projected.
uniform vec2 fs_sh_refine;

const vec3 FS_SH_LUMA = vec3(0.2126, 0.7152, 0.0722);
const float FS_SH_A1 = 0.6666667;  // the clamped cosine's bands over pi, as evalSHIrradiance applies them
const float FS_SH_A2 = 0.25;

// Directionality boost: nine coefficients hold the light's average and its broad gradient, so a probe lit
// from one side shades normal maps flatly. Move the set part of the way toward a single delta in the
// direction of its linear maximum (the luminance gradient of band 1), with the probe's own average: the
// average is kept and the light gains a direction.
void fsSHBoost(inout vec3 c[9], float k)
{
    vec3 dir = vec3(dot(c[3], FS_SH_LUMA), dot(c[1], FS_SH_LUMA), dot(c[2], FS_SH_LUMA));
    float len2 = dot(dir, dir);
    if (k <= 0.0 || len2 < 1e-12)
    {
        return;
    }
    float y[9];
    shBasis9(dir * inversesqrt(len2), y);
    vec3 intensity = c[0] / 0.282095;   // the delta whose average is the probe's
    for (int i = 1; i < 9; ++i)
    {
        c[i] = mix(c[i], intensity * y[i], k);
    }
}

// The lowest irradiance over the sphere, in the darkest channel, with bands 1 and 2 scaled by w1 and w2. The
// irradiance is a quadratic polynomial on the sphere, smooth enough for a fixed spread of directions to find
// its minimum closely; the caller keeps a margin, and evalSHIrradiance still clamps at zero.
// The directions are a Fibonacci spiral, tabulated rather than built with a sqrt, a sin and a cos each time:
//   z = 1 - (2 i + 1) / 128, r = sqrt(1 - z^2), phi = 2.39996323 i, d = (r cos(phi), r sin(phi), z)
const int FS_SH_DIRS = 128;
const vec3 FS_SH_DIR[128] = vec3[128](
    vec3(0.1247556, 0.0000000, 0.9921875), vec3(-0.1587069, 0.1453885, 0.9765625), vec3(0.0241964, -0.2757057, 0.9609375),
    vec3(0.1984521, 0.2588456, 0.9453125), vec3(-0.3627185, -0.0641598, 0.9296875), vec3(0.3422047, -0.2176826, 0.9140625),
    vec3(-0.1139926, 0.4240469, 0.8984375), vec3(-0.2164998, -0.4168572, 0.8828125), vec3(0.4677649, 0.1708270, 0.8671875),
    vec3(-0.4845910, 0.2000321, 0.8515625), vec3(0.2326171, -0.4970893, 0.8359375), vec3(0.1711651, 0.5457013, 0.8203125),
    vec3(-0.5136747, -0.2976850, 0.8046875), vec3(0.5999846, -0.1319049, 0.7890625), vec3(-0.3645588, 0.5185473, 0.7734375),
    vec3(-0.0838497, -0.6470622, 0.7578125), vec3(0.5124619, 0.4319034, 0.7421875), vec3(-0.6865136, 0.0283895, 0.7265625),
    vec3(0.4984880, -0.4960621, 0.7109375), vec3(-0.0331981, 0.7179404, 0.6953125), vec3(-0.4699613, -0.5631707, 0.6796875),
    vec3(0.7409999, 0.0997005, 0.6640625), vec3(-0.6248931, 0.4347843, 0.6484375), vec3(0.1699455, -0.7554249, 0.6328125),
    vec3(0.3911899, 0.6826786, 0.6171875), vec3(-0.7610355, -0.2427911, 0.6015625), vec3(0.7356342, -0.3398817, 0.5859375),
    vec3(-0.3171213, 0.7577452, 0.5703125), vec3(-0.2816122, -0.7829536, 0.5546875), vec3(0.7455648, 0.3918479, 0.5390625),
    vec3(-0.8239204, 0.2171828, 0.5234375), vec3(0.4659142, -0.7246036, 0.5078125), vec3(0.1474401, 0.8579119, 0.4921875),
    vec3(-0.6950689, -0.5383005, 0.4765625), vec3(0.8844026, -0.0732709, 0.4609375), vec3(-0.6080308, 0.6572635, 0.4453125),
    vec3(0.0044050, -0.9029669, 0.4296875), vec3(0.6115824, 0.6741804, 0.4140625), vec3(-0.9132815, -0.0846427, 0.3984375),
    vec3(0.7358824, -0.5585085, 0.3828125), vec3(-0.1664810, 0.9151270, 0.3671875), vec3(-0.4986064, -0.7923355, 0.3515625),
    vec3(0.9083882, 0.2489516, 0.3359375), vec3(-0.8428105, 0.4325164, 0.3203125), vec3(0.3310885, -0.8930543, 0.3046875),
    vec3(0.3609468, 0.8866568, 0.2890625), vec3(-0.8692173, -0.4119383, 0.2734375), vec3(0.9233082, -0.2846658, 0.2578125),
    vec3(-0.4905697, 0.8370702, 0.2421875), vec3(-0.2044929, -0.9522878, 0.2265625), vec3(0.7969036, 0.5660830, 0.2109375),
    vec3(-0.9732121, 0.1212895, 0.1953125), vec3(0.6376197, -0.7491018, 0.1796875), vec3(0.0359494, 0.9857947, 0.1640625),
    vec3(-0.6941377, -0.7043714, 0.1484375), vec3(0.9898481, 0.0506116, 0.1328125), vec3(-0.7655885, 0.6325673, 0.1171875),
    vec3(0.1374656, -0.9852859, 0.1015625), vec3(0.5650226, 0.8205877, 0.0859375), vec3(-0.9721224, -0.2236831, 0.0703125),
    vec3(0.8687600, -0.4922046, 0.0546875), vec3(-0.3083434, 0.9504728, 0.0390625), vec3(-0.4148751, -0.9095765, 0.0234375),
    vec3(0.9205508, 0.3905447, 0.0078125), vec3(-0.9425947, 0.3338477, -0.0078125), vec3(0.4694145, -0.8826668, -0.0234375),
    vec3(0.2499791, 0.9674630, -0.0390625), vec3(-0.8372238, -0.5441191, -0.0546875), vec3(0.9839248, -0.1641590, -0.0703125),
    vec3(-0.6138732, 0.7847130, -0.0859375), vec3(-0.0773007, -0.9918214, -0.1015625), vec3(0.7257084, 0.6779486, -0.1171875),
    vec3(-0.9910940, -0.0096700, -0.1328125), vec3(0.7356828, -0.6608609, -0.1484375), vec3(-0.0958244, 0.9817847, -0.1640625),
    vec3(-0.5908906, -0.7864863, -0.1796875), vec3(0.9640363, 0.1802415, -0.1953125), vec3(-0.8298499, 0.5165796, -0.2109375),
    vec3(0.2620186, -0.9380915, -0.2265625), vec3(0.4387637, 0.8653506, -0.2421875), vec3(-0.9042906, -0.3402811, -0.2578125),
    vec3(0.8926570, -0.3583231, -0.2734375), vec3(-0.4141923, 0.8630687, -0.2890625), vec3(-0.2761734, -0.9115337, -0.3046875),
    vec3(0.8149517, 0.4829634, -0.3203125), vec3(-0.9218449, 0.1932561, -0.3359375), vec3(0.5458620, -0.7605515, -0.3515625),
    vec3(0.1105284, 0.9235566, -0.3671875), vec3(-0.7005605, -0.6022206, -0.3828125), vec3(0.9167384, -0.0289538, -0.3984375),
    vec3(-0.6514445, 0.6357455, -0.4140625), vec3(0.0505083, -0.9015640, -0.4296875), vec3(0.5669407, 0.6930188, -0.4453125),
    vec3(-0.8783109, -0.1269117, -0.4609375), vec3(0.7265143, -0.4950405, -0.4765625), vec3(-0.1993329, 0.8473593, -0.4921875),
    vec3(-0.4209924, -0.7515929, -0.5078125), vec3(0.8091900, 0.2668796, -0.5234375), vec3(-0.7680116, 0.3457886, -0.5390625),
    vec3(0.3286988, -0.7643814, -0.5546875), vec3(0.2704596, 0.7756257, -0.5703125), vec3(-0.7136064, -0.3839832, -0.5859375),
    vec3(0.7743903, -0.1960669, -0.6015625), vec3(-0.4319765, 0.6576290, -0.6171875), vec3(-0.1236973, -0.7643607, -0.6328125),
    vec3(0.5972996, 0.4719766, -0.6484375), vec3(-0.7456911, 0.0544593, -0.6640625), vec3(0.5033355, -0.5335525, -0.6796875),
    vec3(-0.0105179, 0.7186306, -0.6953125), vec3(-0.4674024, -0.5254549, -0.7109375), vec3(0.6835171, 0.0700806, -0.7265625),
    vec3(-0.5377756, 0.3999438, -0.7421875), vec3(0.1230393, -0.6407664, -0.7578125), vec3(0.3323538, 0.5397549, -0.7734375),
    vec3(-0.5908539, -0.1681431, -0.7890625), vec3(0.5308250, -0.2659000, -0.8046875), vec3(-0.2040299, 0.5342838, -0.8203125),
    vec3(-0.2019611, -0.5103139, -0.8359375), vec3(0.4715313, 0.2291277, -0.8515625), vec3(-0.4772865, 0.1420683, -0.8671875),
    vec3(0.2414463, -0.4029215, -0.8828125), vec3(0.0879974, 0.4301936, -0.8984375), vec3(-0.3283352, -0.2380877, -0.9140625),
    vec3(0.3659485, -0.0419859, -0.9296875), vec3(-0.2138241, 0.2462997, -0.9453125), vec3(-0.0073873, -0.2766669, -0.9609375),
    vec3(0.1495728, 0.1547697, -0.9765625), vec3(-0.1245248, -0.0075858, -0.9921875)
);
float fsSHMinIrradiance(vec3 c[9], float w1, float w2)
{
    float lowest = 1e30;
    for (int i = 0; i < FS_SH_DIRS; ++i)
    {
        vec3 d = FS_SH_DIR[i];
        float y[9];
        shBasis9(d, y);
        vec3 b1 = c[1] * y[1] + c[2] * y[2] + c[3] * y[3];
        vec3 b2 = c[4] * y[4] + c[5] * y[5] + c[6] * y[6] + c[7] * y[7] + c[8] * y[8];
        vec3 e = c[0] * y[0] + (FS_SH_A1 * w1) * b1 + (FS_SH_A2 * w2) * b2;
        lowest = min(lowest, min(e.r, min(e.g, e.b)));
    }
    return lowest;
}

// Adaptive deringing (Sloan 2017): the least windowing that keeps this probe's irradiance non-negative, from
// his table of sinc^4 windows (the last one makes even a single delta non-negative after the cosine), found
// by a binary search of the table (entries 1 to 6; the minimum rises as the window tightens, which the
// bisection below assumes too), then bisecting between its two entries around the answer. One window for all
// three channels, so the colour does not shift. A probe that does not ring keeps its full detail; the fixed
// window of FSRenderProbeSHDering windowed every probe as hard as the worst case.
const float FS_SH_W1[7] = float[7](1.0, 0.9941, 0.9872, 0.9634, 0.9602, 0.9184, 0.8915);
const float FS_SH_W2[7] = float[7](1.0, 0.9766, 0.9493, 0.9355, 0.9207, 0.8710, 0.8030);
void fsSHDering(inout vec3 c[9])
{
    vec3 avg = c[0] * 0.282095;
    float margin = 0.002 * max(avg.r, max(avg.g, avg.b));
    if (fsSHMinIrradiance(c, 1.0, 1.0) >= margin)
    {
        return;
    }
    // the first entry that does not ring, or the last one: at most three tests where stepping took five
    int k = 1;
    int k_hi = 6;
    while (k < k_hi)
    {
        int mid = (k + k_hi) / 2;
        if (fsSHMinIrradiance(c, FS_SH_W1[mid], FS_SH_W2[mid]) < margin)
        {
            k = mid + 1;
        }
        else
        {
            k_hi = mid;
        }
    }
    float lo = 0.0;     // at entry k - 1: rings
    float hi = 1.0;     // at entry k: does not (or the last entry, the most there is)
    for (int step = 0; step < 4; ++step)
    {
        float t = 0.5 * (lo + hi);
        float w1 = mix(FS_SH_W1[k - 1], FS_SH_W1[k], t);
        float w2 = mix(FS_SH_W2[k - 1], FS_SH_W2[k], t);
        if (fsSHMinIrradiance(c, w1, w2) >= margin)
        {
            hi = t;
        }
        else
        {
            lo = t;
        }
    }
    float w1 = mix(FS_SH_W1[k - 1], FS_SH_W1[k], hi);
    float w2 = mix(FS_SH_W2[k - 1], FS_SH_W2[k], hi);
    for (int i = 1; i < 4; ++i)
    {
        c[i] *= w1;
    }
    for (int i = 4; i < 9; ++i)
    {
        c[i] *= w2;
    }
}
// </FS:Trish>

void main()
{
    int coef = int(gl_FragCoord.x);

    float res     = float(u_width);
    float inv_res = 1.0 / res;

    // <FS:Trish> all nine sums (see shBasis9)
    //vec3 sum = vec3(0.0);
    vec3 sum[9];
    for (int i = 0; i < 9; ++i)
    {
        sum[i] = vec3(0.0);
    }
    // </FS:Trish>

    // <FS:Trish> Faces innermost: a texel's solid angle and its direction's length depend only on (u, v), the
    // same on all six faces, so they are taken once per (u, v) rather than once per face (four atan and four
    // sqrt each). The same sum, in another order.
    //for (int face = 0; face < 6; ++face)
    //{
    //    for (int y = 0; y < u_width; ++y)
    //    {
    //        // Texel centre in [-1,1].
    //        float v = (2.0 * (float(y) + 0.5) * inv_res) - 1.0;
    //
    //        for (int x = 0; x < u_width; ++x)
    //        {
    //            float u = (2.0 * (float(x) + 0.5) * inv_res) - 1.0;
    //
    //            vec3 dir = cubeDirection(face, u, v);
    //            float sa = texelSolidAngle(u, v, inv_res);
    //
    //            vec3 radiance = textureLod(reflectionProbes, vec4(dir, float(sourceIdx)), mipLevel).rgb;
    //
    //            sum += radiance * shBasis(coef, normalize(dir)) * sa;
    //        }
    //    }
    //}
    for (int y = 0; y < u_width; ++y)
    {
        // Texel centre in [-1,1].
        float v = (2.0 * (float(y) + 0.5) * inv_res) - 1.0;

        for (int x = 0; x < u_width; ++x)
        {
            float u = (2.0 * (float(x) + 0.5) * inv_res) - 1.0;

            float sa = texelSolidAngle(u, v, inv_res);
            // every face's direction is (+-1, +-u, +-v) in some order, of length sqrt(u^2 + v^2 + 1)
            float inv_len = inversesqrt(u * u + v * v + 1.0);

            for (int face = 0; face < 6; ++face)
            {
                vec3 dir = cubeDirection(face, u, v);

                vec3 radiance = textureLod(reflectionProbes, vec4(dir, float(sourceIdx)), mipLevel).rgb;

                float basis[9];
                shBasis9(dir * inv_len, basis);
                vec3 weighted = radiance * sa;
                for (int i = 0; i < 9; ++i)
                {
                    sum[i] += weighted * basis[i];
                }
            }
        }
    }
    // </FS:Trish>

    // <FS:Trish> FSRenderProbeSHBoost, then FSRenderProbeSHAdaptiveDering (the boost sharpens, so it rings more)
    fsSHBoost(sum, clamp(fs_sh_refine.x, 0.0, 1.0));
    if (fs_sh_refine.y > 0.5)
    {
        fsSHDering(sum);
    }
    // </FS:Trish>

    // Signed: bands 1 and 2 are negative over half the sphere by construction, which is why this
    // target cannot be one of the unsigned float formats the radiance chain uses.
    //frag_color = vec4(sum, 1.0);
    frag_color = vec4(sum[coef], 1.0); // <FS:Trish/> this fragment's coefficient
}
