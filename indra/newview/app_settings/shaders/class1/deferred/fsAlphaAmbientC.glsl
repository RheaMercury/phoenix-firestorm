/**
 * @file class1/deferred/fsAlphaAmbientC.glsl
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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
 * $/LicenseInfo$
 */


// FSPerfAlphaAmbientGrid: the reflection probes' ambient light around the camera, once per frame, for the matte
// blended surfaces (hair, leaves, cloth: fsAlphaAmbientF.glsl), which each walked the probes on every pixel of every
// layer for a light that hardly changes over a few pixels. A grid over the view, exponential in depth; at each point
// this walks the probes once, as sampleProbeAmbient (class3/deferred/reflectionProbeF.glsl) does, and stores the
// blend as nine coefficients of the direction, so a surface still gets the light of its own normal.
//
// The coefficients are those of nx^2, ny^2, nz^2, nx ny, ny nz, nx nz, nx, ny, nz in the probes' (world) axes: the
// same functions the probes' SH spans, so automatic probes, which all take the normal itself, add up exactly. A manual
// probe bends the normal by its parallax: its light is worked out in 26 directions and the closest coefficients are
// taken. The share of the sky's own ambient (probes of an ambiance below 1) is kept apart, as that ambient is
// each surface's own.
//
// Seven RGBA16F blocks of grid slices one behind the other in one 3D texture. The last block's alpha is the sky ambient's
// share, or FS_AA_EXACT where a box probe's wall or the edge of an interior (fsProbeInteriorMask) crosses the cells around
// the point: the light changes fast there, and a surface that touches such a point walks the probes itself.
//
// Compiled by fsalphaambient.cpp with its own #version. scripts/testing/render_alpha_ambient_gl.py compares it with
// the walk itself.

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#define FS_AA_EXACT -1000.0
#define MAX_REFMAP_COUNT 256

// as class3/deferred/reflectionProbeF.glsl
layout (std140, binding = 1) uniform ReflectionProbes
{
    mat4 refBox[MAX_REFMAP_COUNT];
    mat4 heroBox;
    vec4 refSphere[MAX_REFMAP_COUNT];
    vec4 refParams[MAX_REFMAP_COUNT];
    vec4 heroSphere;
    ivec4 refIndex[MAX_REFMAP_COUNT];
    ivec4 refNeighbor[1024];
    ivec4 refBucket[256];
    int refmapCount;
    int heroShape;
    int heroMipCount;
    int heroProbeCount;
};

layout(binding = 47) uniform sampler2D fs_aa_sh;            // the probes' SH, nine to a row
layout(binding = 48) uniform sampler2D fs_probe_interior_map;
layout(binding = 0, rgba16f) writeonly uniform image3D fs_aa_out;

uniform ivec4 fs_aa_size;           // columns, rows, slices
uniform vec4 fs_aa_proj;            // the camera's P[0][0], P[1][1], P[2][0], P[2][1]
uniform vec4 fs_aa_depth;           // the view depth of the first slice's front, of the last one's back, log(back / front)
uniform mat3 env_mat;               // view space to the probes' axes
uniform vec2 fs_aa_probe;           // probe_blend_smooth, fs_probe_sh_dering
uniform vec4 fs_probe_interior;     // the sky probe's interior mask, as in reflectionProbeF.glsl
uniform mat4 fs_probe_interior_mat;
uniform vec4 fs_probe_interior_win;

const vec3 LUM = vec3(0.2126, 0.7152, 0.0722);

float blend_curve(float x)
{
    float c = clamp(x, 0.0, 1.0);
    return mix(x, c * c * (3.0 - 2.0 * c), fs_aa_probe.x);
}

// A probe's light by direction, from its SH (evalSHIrradiance)
void load_probe(int layer, out vec3 q[9])
{
    vec3 L[9];
    for (int i = 0; i < 9; ++i)
    {
        L[i] = texelFetch(fs_aa_sh, ivec2(i, layer), 0).rgb;
    }
    float window = layer == 0 ? 0.0 : clamp(fs_aa_probe.y, 0.0, 1.0);
    float a1 = 0.488603 * 0.6666667 * mix(1.0, 0.85, window);
    float a2 = 0.25 * mix(1.0, 0.7, window);
    vec3 c = 0.282095 * L[0] - (a2 * 0.315392) * L[6];
    vec3 d = (a2 * 0.546274) * L[8];
    q[0] = c + d;
    q[1] = c - d;
    q[2] = c + (a2 * 0.946176) * L[6];
    q[3] = (a2 * 1.092548) * L[4];
    q[4] = (a2 * 1.092548) * L[5];
    q[5] = (a2 * 1.092548) * L[7];
    q[6] = a1 * L[3];
    q[7] = a1 * L[1];
    q[8] = a1 * L[2];
}

vec3 light_toward(vec3 q[9], vec3 n)
{
    vec3 n2 = n * n;
    return max(q[0] * n2.x + q[1] * n2.y + q[2] * n2.z + q[3] * (n.x * n.y) + q[4] * (n.y * n.z) + q[5] * (n.x * n.z)
               + q[6] * n.x + q[7] * n.y + q[8] * n.z, vec3(0.0));
}

// sphereWeight
float sphere_weight(vec3 pos, int i, out float dw)
{
    float r = refSphere[i].w;
    float r1 = r * 0.5;
    float d = max(length(pos - refSphere[i].xyz), 0.001);
    float atten = blend_curve(1.0 - max(d - r1, 0.0) / max(r - r1, 0.001));
    float w = refParams[i].z / d * atten;
    dw = w * max(r, 1.0) * 4.0;
    return w;
}

// boxIntersect with tapIrradianceMap's padding, for a point inside the box
vec3 box_exit(vec3 pos, vec3 local, vec3 dir, int i)
{
    vec3 ray = mat3(refBox[i]) * dir;
    vec3 sgn = vec3(ray.x < 0.0 ? -1.0 : 1.0, ray.y < 0.0 ? -1.0 : 1.0, ray.z < 0.0 ? -1.0 : 1.0);
    vec3 t = (3.0 * sgn - local) / (sgn * max(abs(ray), vec3(1e-6)));
    return pos + dir * min(t.x, min(t.y, t.z));
}

vec3 sphere_exit(vec3 pos, vec3 dir, int i)
{
    vec3 to_c = refSphere[i].xyz - pos;
    float r = refSphere[i].w;
    float tca = dot(to_c, dir);
    return pos + dir * (tca + sqrt(max(r * r - dot(to_c, to_c) + tca * tca, 0.0)));
}

float roof_blocked(vec2 uv, float z)
{
    return smoothstep(0.0, 0.5, textureLod(fs_probe_interior_map, uv, 0.0).r - z);
}

// fsProbeInteriorMask, at the point itself: a point of the grid has no surface to step off
float interior_mask(vec3 pos)
{
    if (fs_probe_interior.x <= 0.0)
    {
        return 0.0;
    }
    vec3 q = (fs_probe_interior_mat * vec4(pos, 1.0)).xyz;
    vec2 dc = abs(q.xy - fs_probe_interior_win.xy);
    float fade = 1.0 - smoothstep(fs_probe_interior_win.z, fs_probe_interior_win.w, max(dc.x, dc.y));
    if (fade <= 0.0)
    {
        return 0.0;
    }
    float up = roof_blocked(q.xy, q.z);
    if (up <= 0.0)
    {
        return 0.0;
    }
    const vec2 dirs[8] = vec2[8](vec2(1.0, 0.0), vec2(0.7071068, 0.7071068), vec2(0.0, 1.0), vec2(-0.7071068, 0.7071068),
                                 vec2(-1.0, 0.0), vec2(-0.7071068, -0.7071068), vec2(0.0, -1.0), vec2(0.7071068, -0.7071068));
    float step_scale = 1.0 / fs_probe_interior.z;
    float open_dirs = 0.0;
    for (int k = 0; k < 8; ++k)
    {
        vec2 d = dirs[k] * step_scale;
        open_dirs += 1.0 - max(roof_blocked(q.xy + d * 1.5, q.z + 0.9), roof_blocked(q.xy + d * 4.0, q.z + 2.4));
    }
    return clamp(fade * up * (1.0 - open_dirs * 0.125) * fs_probe_interior.x, 0.0, 1.0);
}

void main()
{
    ivec3 cell = ivec3(gl_GlobalInvocationID);
    if (any(greaterThanEqual(cell, fs_aa_size.xyz)))
    {
        return;
    }
    float depth = fs_aa_depth.x * exp((float(cell.z) + 0.5) / float(fs_aa_size.z) * fs_aa_depth.z);
    vec2 ndc = (vec2(cell.xy) + 0.5) / vec2(fs_aa_size.xy) * 2.0 - 1.0;
    vec3 ray = vec3((ndc + fs_aa_proj.zw) / fs_aa_proj.xy, -1.0);
    vec3 pos = ray * depth;
    // to the next point across, up and in
    vec3 step_x = vec3(2.0 * depth / (float(fs_aa_size.x) * fs_aa_proj.x), 0.0, 0.0);
    vec3 step_y = vec3(0.0, 2.0 * depth / (float(fs_aa_size.y) * fs_aa_proj.y), 0.0);
    vec3 step_z = pos * (exp(fs_aa_depth.z / float(fs_aa_size.z)) - 1.0);

    vec3 sum[9];        // automatic probes
    vec3 msum[9];       // manual ones
    vec3 q[9];
    for (int k = 0; k < 9; ++k)
    {
        sum[k] = vec3(0.0);
        msum[k] = vec3(0.0);
    }
    float share = 0.0, mshare = 0.0;    // of the sky's own ambient
    float wsum = 0.0, mwsum = 0.0, mdw = 0.0;
    bool in_box = false;
    bool exact = false;

    if (refmapCount > 0)
    {
        // the depth's bucket, and the next one's when the cells around the point reach into it
        int bucket = clamp(int(floor(depth)), 0, 255);
        int start = clamp(refBucket[bucket].x, 1, refmapCount + 1);
        int end = min(refBucket[bucket].y, refmapCount);
        int first = start, last = end;
        int bucket_a = clamp(int(floor(depth + step_z.z)), 0, 255);     // step_z.z is negative: nearer
        int bucket_b = clamp(int(floor(depth - step_z.z)), 0, 255);
        for (int b = bucket_a; b <= bucket_b; b += max(bucket_b - bucket_a, 1))
        {
            first = min(first, clamp(refBucket[b].x, 1, refmapCount + 1));
            last = max(last, min(refBucket[b].y, refmapCount));
        }

#ifdef FS_AA_SKY_ONLY    // as reflectionProbeF.glsl with REFMAP_LEVEL 0
        last = first;
#endif
        for (int i = first; i < last; ++i)
        {
            int kind = refIndex[i].w;
            vec3 local = vec3(0.0);
            if (kind < 0)
            {
                local = (refBox[i] * vec4(pos, 1.0)).xyz;
                mat3 m = mat3(refBox[i]);
                vec3 reach = abs(m * step_x) + abs(m * step_y) + abs(m * step_z);
                if (any(greaterThan(abs(local), vec3(1.0) + reach)))
                {
                    continue;
                }
                if (any(greaterThan(abs(local), vec3(1.0) - reach)))
                {
                    exact = true;   // its wall is among the cells around the point
                    break;
                }
                in_box = true;
            }
            else
            {
                vec3 delta = pos - refSphere[i].xyz;
                if (dot(delta, delta) > refSphere[i].w * refSphere[i].w || (kind == 0 && in_box))
                {
                    continue;
                }
            }

            float ambiance = refParams[i].x;
            float m = min(ambiance, 1.0);
            load_probe(refIndex[i].x, q);
            float dw;
            if (kind == 0)
            {
                float w = sphere_weight(pos, i, dw);
                for (int k = 0; k < 9; ++k)
                {
                    sum[k] += q[k] * (w * m * ambiance);
                }
                share += w * (1.0 - m);
                wsum += w;
                continue;
            }

            float w;
            if (kind < 0)
            {
                float d = 1.0 - max(max(abs(local.x), abs(local.y)), abs(local.z));
                w = max(blend_curve(d), 0.001);
                dw = clamp(blend_curve(d), 0.0, 1.0) * refParams[i].z;
            }
            else
            {
                w = sphere_weight(pos, i, dw);
            }
            // its light in 26 directions (the axes, edges and corners of a cube), projected onto the nine functions with
            // Lebedev's weights for them: the closest fit
            vec3 fit[9];
            for (int k = 0; k < 9; ++k)
            {
                fit[k] = vec3(0.0);
            }
            for (int k = 0; k < 27; ++k)
            {
                vec3 axis = vec3(k % 3, (k / 3) % 3, k / 9) - 1.0;
                float n2 = dot(axis, axis);
                if (n2 < 0.5)
                {
                    continue;
                }
                vec3 d = axis * inversesqrt(n2);
                vec3 dir = d * env_mat;     // back to view space
                vec3 v = env_mat * ((kind < 0 ? box_exit(pos, local, dir, i) : sphere_exit(pos, dir, i)) - refSphere[i].xyz);
                float len2 = dot(v, v);
                vec3 s = light_toward(q, len2 > 1e-12 ? v * inversesqrt(len2) : d);
                s *= n2 < 1.5 ? 1.0 / 21.0 : n2 < 2.5 ? 4.0 / 105.0 : 9.0 / 280.0;
                vec3 dd = d * d;
                vec3 even = s * (1.25 * (3.0 * dd.z - 1.0));
                vec3 side = s * (3.75 * (dd.x - dd.y));
                fit[0] += s - even + side;
                fit[1] += s - even - side;
                fit[2] += s + 2.0 * even;
                fit[3] += s * (15.0 * d.x * d.y);
                fit[4] += s * (15.0 * d.y * d.z);
                fit[5] += s * (15.0 * d.x * d.z);
                fit[6] += s * (3.0 * d.x);
                fit[7] += s * (3.0 * d.y);
                fit[8] += s * (3.0 * d.z);
            }
            float g = w * m * ambiance;
            for (int k = 0; k < 9; ++k)
            {
                msum[k] += fit[k] * g;
            }
            mshare += w * (1.0 - m);
            mwsum += w;
            mdw += dw;
        }

        // The sky probe, for smoothing out the automatic ones, with its interior mask
        if (!exact && !in_box)
        {
            float dw;
            float ambiance = refParams[0].x;
            float m = min(ambiance, 1.0);
            float w = sphere_weight(pos, 0, dw);
            float k_in = interior_mask(pos);
            if (fs_probe_interior.x > 0.0)
            {   // the mask around the point, a cell each way and no less than a surface steps off itself (its w)
                float s = fs_probe_interior.w;
                vec3 sx = step_x * max(s / length(step_x), 1.0);
                vec3 sy = step_y * max(s / length(step_y), 1.0);
                vec3 sz = step_z * max(s / length(step_z), 1.0);
                vec3 a = vec3(interior_mask(pos + sx), interior_mask(pos + sy), interior_mask(pos + sz));
                vec3 b = vec3(interior_mask(pos - sx), interior_mask(pos - sy), interior_mask(pos - sz));
                a = max(abs(a - k_in), abs(b - k_in));
                exact = max(a.x, max(a.y, a.z)) > 0.05;
                if (!exact && dot(step_z, step_z) > 2.0)
                {   // far off the points are too far apart to follow a building's edge between them: only a point with
                    // no interior around it, at the corners too, is left to the grid
                    float near_in = max(k_in, max(a.x, max(a.y, a.z)));
                    for (int k = 0; k < 8 && near_in <= 0.02; ++k)
                    {
                        vec3 side = vec3(k & 1, (k >> 1) & 1, k >> 2) * 2.0 - 1.0;
                        near_in = max(near_in, max(interior_mask(pos + sx * side.x + sy * side.y + sz * side.z),
                                                   interior_mask(pos + 0.5 * (sx * side.x + sy * side.y + sz * side.z))));
                    }
                    exact = near_in > 0.02;
                }
            }
            load_probe(refIndex[0].x, q);
            // toward a dim fallback (fsInteriorSkyColor), tinted by the local probes (one tint for every direction here) or,
            // without any, by its own hue: half its colour and half its brightness
            vec3 tint = vec3(0.5);
            float own = 0.5;
            if (k_in > 0.0)
            {
                vec3 local = sum[0] + sum[1] + sum[2];
                float l = dot(local, LUM);
                if (wsum > 0.0 && l > 1e-5)
                {
                    tint = mix(vec3(1.0), max(local, vec3(0.0)) / l, 0.5);
                    own = 0.0;
                }
                w *= mix(1.0, 0.1, k_in);
            }
            for (int k = 0; k < 9; ++k)
            {
                sum[k] += mix(q[k], (tint * dot(q[k], LUM) + own * q[k]) * fs_probe_interior.y, k_in) * (w * m * ambiance);
            }
            share += w * (1.0 - m) * mix(1.0, fs_probe_interior.y, k_in);
            wsum += w;
        }
    }

    // Automatic and manual probes mixed, as sampleProbeAmbient mixes them
    float to_manual = 1.0;
    if (!in_box && wsum > 0.0)
    {
        to_manual = mwsum > 0.0 ? min(mdw, 1.0) : 0.0;
    }
    float ka = to_manual < 1.0 ? (1.0 - to_manual) / wsum : 0.0;
    float km = mwsum > 0.0 ? to_manual / mwsum : 0.0;
    float sky = share * ka + mshare * km;
    if (ka <= 0.0 && km <= 0.0)
    {
        sky = 1.0;      // no probe reaches the point: the sky's ambient
    }
    for (int k = 0; k < 9; ++k)
    {
        q[k] = clamp(sum[k] * ka + msum[k] * km, vec3(-60000.0), vec3(60000.0));
    }
    int n = fs_aa_size.z;
    imageStore(fs_aa_out, cell, vec4(q[0], q[1].r));
    imageStore(fs_aa_out, cell + ivec3(0, 0, n), vec4(q[1].gb, q[2].rg));
    imageStore(fs_aa_out, cell + ivec3(0, 0, 2 * n), vec4(q[2].b, q[3]));
    imageStore(fs_aa_out, cell + ivec3(0, 0, 3 * n), vec4(q[4], q[5].r));
    imageStore(fs_aa_out, cell + ivec3(0, 0, 4 * n), vec4(q[5].gb, q[6].rg));
    imageStore(fs_aa_out, cell + ivec3(0, 0, 5 * n), vec4(q[6].b, q[7]));
    imageStore(fs_aa_out, cell + ivec3(0, 0, 6 * n), vec4(q[8], exact ? FS_AA_EXACT : sky));
}
