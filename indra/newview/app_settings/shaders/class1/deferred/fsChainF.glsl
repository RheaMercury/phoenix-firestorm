/**
 * @file fsChainF.glsl
 * @brief Particle chains: steel links and twisted rope.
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

// Particle chains (fsparticlechains.cpp): steel links, or with FS_CHAIN_ROPE a three-strand rope, as PBR opaque
// (pbropaqueF.glsl). The surfaces are worked out here, without textures.

out vec4 frag_data[4];

in vec3 vary_position;
flat in vec4 vary_color;
flat in float vary_width;
#ifdef FS_CHAIN_ROPE
in vec3 vary_across;
in vec3 vary_along;
in vec3 vary_side;
in vec3 vary_up;
#else
in vec3 vary_normal;
in vec3 vary_local;
uniform float fs_polished;   // 1: as if new, a mirror
#endif

void mirrorClip(vec3 pos);
vec4 encodeNormalGeo(vec3 n, vec3 geometric_normal, float gbuffer_flag);
vec4 packORM(vec3 orm);
float filterSpecularRoughness(float perceptualRoughness, vec3 n);

float hash(vec3 p)
{
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

float noise(vec3 p)
{
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), f.x), mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), f.x), mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), f.x), f.y),
               f.z);
}

// How much of a pattern with this many waves per width is left at this pixel's size (in widths)
float left(float waves, float pixel)
{
    return 1.0 - smoothstep(0.2, 0.5, waves * pixel);
}

#ifdef FS_CHAIN_ROPE
// As in fsChainV.glsl
uniform float fs_rope_far;
const float STRAND_AT = 0.27;
const float STRAND_R = 0.23;
const float LAY = 3.5;
const float TWO_PI = 6.28318531;

vec2 spin(vec2 p, float angle)
{
    float c = cos(angle);
    float s = sin(angle);
    return vec2(p.x * c - p.y * s, p.x * s + p.y * c);
}
#endif

void main()
{
    mirrorClip(vary_position);

    float pixel = max(length(dFdx(vary_position)), length(dFdy(vary_position))) / vary_width;

#ifdef FS_CHAIN_ROPE
    float twist = TWO_PI * vary_across.z / LAY;
    // The place on the true surface, not on the flat triangles, which would bend the fibres. The near tube turns with the
    // strands, the far one does not
    float round_rope = atan(vary_across.y, vary_across.x + 1e-6) - (fs_rope_far > 0.5 ? twist : 0.0); // amd-ok not 0 on both sides, even at the tip
    float strand = round(round_rope / (TWO_PI / 3.0));
    float strand_at = strand * TWO_PI / 3.0;
    strand = mod(strand, 3.0);
    round_rope -= strand_at;                                                // 0 on this strand's middle
    float h = STRAND_AT * sin(round_rope);
    vec2 q = vec2(cos(round_rope), sin(round_rope)) * (STRAND_AT * cos(round_rope) + sqrt(max(STRAND_R * STRAND_R - h * h, 0.0)));
    vec2 p = spin(q, twist + strand_at);                                    // the same across the rope
    vec2 v = normalize(q - vec2(STRAND_AT, 0.0) + vec2(1e-5, 0.0));
    float round_strand = atan(v.y, v.x); // amd-ok v has length 1

    // Fibres: laid against the strands, so on the outside they run along the rope. Yarns, then hairs, each fading out
    // before it is finer than the pixels
    float fibre = 16.0 * (round_strand + 2.17 * twist);
    float yarns = left(11.0, pixel);
    float hairs = left(35.0, pixel);
    float yarn = noise(vec3(fibre * 0.32, vary_across.z * 0.8, strand * 7.0)) - 0.5;
    float hair = noise(vec3(fibre, vary_across.z * 1.5, strand * 13.0 + 50.0)) - 0.5;
    float fine = noise(vec3(fibre * 2.5, vary_across.z * 3.0, strand * 29.0 + 90.0)) - 0.5;
    v = normalize(v + vec2(-v.y, v.x) * (0.14 * sin(fibre) * yarns + 0.3 * hair * hairs + 0.3 * fine * left(87.0, pixel)));

    // From the strand to the rope, leaning along the lay
    vec2 n2 = spin(v, twist + strand_at);
    vec3 n = vec3(0.0, n2);
    vec3 lay = vec3(1.0, TWO_PI / LAY * vec2(-p.y, p.x));
    n = normalize(n - lay * (dot(n, lay) / dot(lay, lay)));
    vec3 tube = vec3(0.0, normalize(p + vec2(1e-5, 0.0)));
    float strands_left = left(1.2, pixel);
    n = normalize(mix(tube, n, strands_left));
    mat3 axes = mat3(normalize(vary_along), normalize(vary_side), normalize(vary_up));
    vec3 geometric = normalize(axes * tube);
    n = normalize(axes * n);

    float groove = smoothstep(0.5, 1.0, abs(round_rope) / (TWO_PI / 6.0));
    vec3 col = vary_color.rgb * (1.0 + 0.13 * yarn * yarns + 0.4 * hair * hairs);
    col *= 1.0 - 0.35 * groove * strands_left;                              // dirt and shade between the strands
    float occlusion = mix(0.85, mix(1.0, 0.45, groove), strands_left);
    vec3 orm = vec3(occlusion, 0.85, 0.0);
#else
    vec3 n = normalize(vary_normal);
    vec3 geometric = n;
    // Worn steel: smudges, and fine scratches where the pixels can show them
    vec3 at = vary_local + vary_color.w * 37.0;
    float worn = 1.0 - 0.85 * fs_polished;
    float smudge = (noise(at * vec3(5.0, 6.0, 6.0)) - 0.5) * worn;
    float scratch = noise(at * vec3(9.0, 70.0, 60.0)) + noise(at * vec3(60.0, 12.0, 80.0)) - 1.0;
    vec3 col = vary_color.rgb * (1.0 + 0.12 * smudge);
    // Shaded where the next link's wire lies in the bend: its middle is 0.4 widths along
    float contact = smoothstep(0.1, 0.32, distance(vec3(abs(vary_local.x), vary_local.yz), vec3(0.4, 0.0, 0.0)));
    float rough = mix(0.37, 0.13, fs_polished) + 0.08 * clamp(smudge + scratch * worn * left(35.0, pixel), -1.0, 1.0);
    // Half metal: pure metal shows only what it reflects, and gold under a blue sky would be grey
    vec3 orm = vec3(mix(0.47, 1.0, contact), rough, 0.5);
#endif

    orm.g = filterSpecularRoughness(orm.g, n);

    frag_data[0] = vec4(max(col, vec3(0.0)), 0.0);
    frag_data[1] = packORM(orm);
    frag_data[2] = encodeNormalGeo(n, geometric, GBUFFER_FLAG_HAS_PBR);
#if defined(HAS_EMISSIVE)
    frag_data[3] = vec4(0.0);
#endif
}
