/**
 * @file class3/deferred/screenSpaceReflWaterF.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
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

out vec4 frag_color;

uniform sampler2D bumpMap;
uniform sampler2D bumpMap2;
uniform float     blend_factor;
uniform vec3      normScale;
uniform float     blurMultiplier;
uniform mat4      projection_matrix;

in vec4 refCoord;
in vec4 littleWave;
in vec4 view;
in vec3 vary_position;
in vec3 vary_normal;
in vec3 vary_tangent;

float tapScreenSpaceReflection(int totalSamples, vec2 tc, vec3 viewPos, vec3 n, inout vec4 collectedColor, sampler2D source, float glossiness);

uniform sampler2D sceneMap;

// <FS:Trish> Water PPR (fswaterppr.cpp, fsWaterPPRC.glsl): pixel-projected reflections, after Cichocki,
// "Optimized pixel-projected reflections for planar reflectors" (SIGGRAPH 2017 Advances). A table built this
// frame names, for every pixel of the staged scene, the staged pixel it sees mirrored in the water plane, so the
// reflection is one lookup instead of a march. Everything here is in the staged scene's space (last frame's view,
// colour and depth), as the march's is.
uniform float fs_water_ppr;         // 1 when this frame's table is bound
uniform vec4 fs_ppr_plane;          // the water plane in the staged view's space, n . x + d = 0
uniform vec2 fs_ppr_size;           // the table's (and the staged scene's) size in pixels
uniform sampler2D sceneDepth;
uniform mat4 inv_modelview_delta;
uniform float maxZDepth;
float calculateEdgeFade(vec2 screenPos);
void fsSSRWaterEdges(); // screenSpaceReflUtil.glsl: a short fade at the screen's sides
// screenSpaceReflUtil.glsl: last frame's projection, which the staged scene and the table were made with
vec4 fsSSRProject(vec3 pos);
vec4 fsSSRScenePosition(vec2 tc, float depth);
uniform vec2 ssrJitterOffset;       // screenSpaceReflUtil.glsl's: to where the staged scene's jitter put the point
#if __VERSION__ >= 420
layout(binding = 46) uniform usampler2D fs_ppr_source;     // the unit fswaterppr.cpp binds it on

const uint FS_PPR_NONE = 0xFFFFFFFFu;

// The offset from pixel p to the staged pixel it sees reflected, false for none
bool fsPPRFetch(ivec2 p, ivec2 size, out ivec2 offset)
{
    if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, size)))
    {
        return false;
    }
    uint v = texelFetch(fs_ppr_source, p, 0).r;
    if (v == FS_PPR_NONE)
    {
        return false;
    }
    offset = ivec2(int(v & 0xFFFFu), int(v >> 16)) - p;
    return true;
}

// pos in the staged view's space; false behind or at the staged camera, where the division turns the point around
bool fsPPRProject(vec3 pos, out vec2 uv)
{
    vec4 clip = fsSSRProject(pos);
    uv = vec2(-1.0);
    if (clip.w <= 1e-4)
    {
        return false;
    }
    uv = clip.xy / clip.w * 0.5 + 0.5 + ssrJitterOffset;
    return true;
}

// The water's reflection from the table, as tapScreenSpaceReflection writes it (colour compressed and weighted by
// its fade, the fade in alpha). False sends the pixel to the march: no table, another region's water at another
// height, or nothing reflected here or next to it.
// 2026-12-21: Hole filling and wave displacement can leave the original
// caster. Apply the same water exclusion as fsWaterPPRC to the new hit.
bool fsPPRSky(float depth)
{
#ifdef REVERSE_Z
    return depth <= 0.0;
#else
    return depth >= 1.0;
#endif
}

bool fsPPRAboveWater(vec3 hit)
{
    float height = dot(fs_ppr_plane.xyz, hit) + fs_ppr_plane.w;
    return height * sign(fs_ppr_plane.w) >= 0.03 + 0.002 * (-hit.z);
}

// The table's offset for pixel p, false where nothing is reflected there or next to it
bool fsPPRLookup(ivec2 p, ivec2 size, out ivec2 best)
{
    // Holes (Cichocki's hole patching): where no pixel landed, or where a neighbour sees something much nearer
    // the plane (a smaller offset; the far object that landed here shows through a gap of the near one), use
    // the neighbour's offset from this pixel.
    // Lengths compared squared: 0.5625 is 0.75 squared
    best = ivec2(0);
    float best_len2 = 1e18;
    bool have = fsPPRFetch(p, size, best);
    if (have)
    {
        vec2 b = vec2(best);
        best_len2 = dot(b, b);
    }
    // 2026-12-19: compare every candidate with the original centre. Applying the
    // 0.75 threshold again after a replacement made holes depend on scan direction.
    float limit2 = have ? 0.5625 * best_len2 : best_len2;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            ivec2 off;
            if ((x != 0 || y != 0) && fsPPRFetch(p + ivec2(x, y), size, off))
            {
                vec2 o = vec2(off);
                float len2 = dot(o, o);
                if (len2 < min(limit2, best_len2))
                {
                    best = off;
                    best_len2 = len2;
                    have = true;
                }
            }
        }
    }
    return have;
}

// What the table has at uv: the reflected pixel, its position and its distance from the water point pos, and where in the
// table the ray along incident is at that distance. False where nothing is reflected there.
bool fsPPRSource(vec2 uv, vec3 pos, vec3 incident, ivec2 size, out vec2 src_uv, out vec3 src_pos, out float dist, out vec2 ray_uv)
{
    src_uv = vec2(0.0);
    src_pos = vec3(0.0);
    dist = 0.0;
    ray_uv = uv;
    ivec2 p = ivec2(floor(uv * fs_ppr_size));
    ivec2 best;
    if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, size)) || !fsPPRLookup(p, size, best))
    {
        return false;
    }
    src_uv = (vec2(clamp(p + best, ivec2(0), size - 1)) + 0.5) / fs_ppr_size;
    float src_depth = textureLod(sceneDepth, src_uv, 0.0).r;
    if (fsPPRSky(src_depth))
    {
        return false;
    }
    src_pos = fsSSRScenePosition(src_uv, src_depth).xyz;
    if (!fsPPRAboveWater(src_pos))
    {
        return false;
    }
    dist = length(src_pos - pos);
    return fsPPRProject(pos + incident * dist, ray_uv);
}

bool fsPPRReflection(vec3 viewPos, vec3 waveNormal, out vec4 result)
{
    result = vec4(0.0);
    if (fs_water_ppr <= 0.0)
    {
        return false;
    }
    vec3 pos = (inv_modelview_delta * vec4(viewPos, 1.0)).xyz;
    if (abs(dot(fs_ppr_plane.xyz, pos) + fs_ppr_plane.w) > 0.25)
    {
        return false;
    }
    if (-pos.z > maxZDepth)
    {
        return false;
    }
    ivec2 size = ivec2(fs_ppr_size);
    // off the staged view (behind its camera, or past its edge as the camera turned): the march decides, the hole
    // filling below would otherwise take a neighbour's offset from outside the table
    vec2 uv;
    if (!fsPPRProject(pos, uv) || any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
    {
        return false;
    }
    // The table answers for last frame's eye, and what a point of the water reflects depends on where the eye is: read
    // at this water point it gave what the old eye saw there, and a moving camera dragged the reflections along (ten
    // pixels at the foot of a near pole). The mirrored scene itself stands still, as if it lay below the water, so
    // the table is read where last frame's eye saw the mirrored point this frame's ray reaches: that ray, straight on
    // through the water, as far as the reflected thing is away. In last frame's picture the ray is a short line,
    // from this water point to where it ends far off: walked from near to far, the first thing found as far away
    // as the ray is there is the one reflected. With a still camera the line is one point, and one read is enough.
    // A direction only rotates between the frames, the origin moves with the camera
    vec3 incident = normalize(mat3(inv_modelview_delta) * viewPos);
    vec2 far_uv;
    if (!fsPPRProject(pos + incident * 1e4, far_uv))
    {
        far_uv = uv;
    }
    vec2 line = (far_uv - uv) * fs_ppr_size;
    float line_len = length(line);
    int steps = clamp(int(ceil(line_len / 3.0)), 1, 6); // a read looks one pixel to each side
    float reach = 0.5 * line_len / float(steps) + 1.0;  // half a step, and the pixel the table rounds to
    vec2 src_uv = vec2(0.0);
    vec3 src_pos = vec3(0.0);
    float flat_dist = 0.0;
    vec2 found_uv;
    if (line_len < 1.0)
    {
        if (!fsPPRSource(uv, pos, incident, size, src_uv, src_pos, flat_dist, found_uv))
        {
            return false;
        }
    }
    else
    {
        bool have = false;
        for (int i = 0; i <= steps && !have; ++i)
        {
            vec2 at = mix(uv, far_uv, float(i) / float(steps));
            if (fsPPRSource(at, pos, incident, size, src_uv, src_pos, flat_dist, found_uv))
            {
                vec2 off = (found_uv - at) * fs_ppr_size;
                have = dot(off, off) <= reach * reach;
            }
        }
        if (!have)
        {
            return false;
        }
        // once more at the place itself, not up to half a step beside it
        vec2 uv2, end2;
        vec3 pos2;
        float dist2;
        if (fsPPRSource(found_uv, pos, incident, size, uv2, pos2, dist2, end2))
        {
            vec2 off = (end2 - found_uv) * fs_ppr_size;
            if (dot(off, off) <= 1.0)
            {
                src_uv = uv2;
                src_pos = pos2;
                flat_dist = dist2;
            }
        }
    }

    // The waves (the deck's normal map approximation): the reflection bent by the wave normal, as far again as
    // the flat one reached. Kept where the scene there lies about that far, or farther: a bent ray that misses a
    // thin object (a trunk, a pole) sees what is behind it, as the waves break up a real reflection. Where it
    // finds the sky, the march and the probes decide, as for any ray that leaves the scene. The flat reflection
    // only where something nearer stands in front of the bent point.
    // (The flat reflection was taken for the gaps too: on anything thin most bent rays miss, so its reflection came
    // out straight and unbroken by the waves, in blocks with hard vertical edges.)
    vec2 out_uv = src_uv;
    vec3 n = normalize(mat3(inv_modelview_delta) * waveNormal);
    vec3 bent_dir = reflect(incident, n);
    // A steep wave sends the bent ray down into the water: its point lies under the surface, the water in front
    // of it hid it, and the flat reflection showed through unbroken. Such a ray meets the next wave and goes up
    // again: reflect it off the mean plane instead.
    float down = dot(bent_dir, fs_ppr_plane.xyz) * sign(fs_ppr_plane.w);
    if (down < 0.0)
    {
        bent_dir -= 2.0 * down * sign(fs_ppr_plane.w) * fs_ppr_plane.xyz;
    }
    vec3 bent = pos + bent_dir * flat_dist;
    if (bent.z < -1e-3)
    {
        vec2 bent_uv;
        if (fsPPRProject(bent, bent_uv) && all(greaterThan(bent_uv, vec2(0.0))) && all(lessThan(bent_uv, vec2(1.0))))
        {
            float bent_depth = textureLod(sceneDepth, bent_uv, 0.0).r;
            if (fsPPRSky(bent_depth))
            {
                return false;
            }
            vec3 found = fsSSRScenePosition(bent_uv, bent_depth).xyz;
            float tolerance = 0.1 * max(flat_dist, 1.0);
            if (found.z < bent.z + tolerance)
            {
                // A wave can miss the caster and see the staged water itself.
                // Let the march or probes fill the gap instead of feeding it back.
                if (!fsPPRAboveWater(found))
                {
                    return false;
                }
                out_uv = bent_uv;
            }
        }
    }

    float fade = calculateEdgeFade(out_uv);
    fade *= 1.0 - smoothstep(maxZDepth * 0.8, maxZDepth, -src_pos.z);
    if (fade <= 0.001)
    {
        return false;
    }
    vec3 c = textureLod(sceneMap, out_uv, 0.0).rgb;
    c /= 1.0 + dot(c, vec3(0.2126, 0.7152, 0.0722));   // as the march compresses its hits for the mips
    result = vec4(c * fade, fade);
    return true;
}
#else
bool fsPPRReflection(vec3 viewPos, vec3 waveNormal, out vec4 result)
{
    result = vec4(0.0);
    return false;
}
#endif
// </FS:Trish>

vec3 BlendNormal(vec3 bump1, vec3 bump2)
{
    return mix(bump1, bump2, blend_factor);
}

void main()
{
    vec3 vN = vary_normal;
    vec3 vT = vary_tangent;
    vec3 vB = cross(vN, vT);

    // Generate wave normals (same as waterF.glsl)
    vec2 bigwave = vec2(refCoord.w, view.w);

    vec3 wave1_a = texture(bumpMap, bigwave).xyz * 2.0 - 1.0;
    vec3 wave2_a = texture(bumpMap, littleWave.xy).xyz * 2.0 - 1.0;
    vec3 wave3_a = texture(bumpMap, littleWave.zw).xyz * 2.0 - 1.0;

    vec3 wave1_b = texture(bumpMap2, bigwave).xyz * 2.0 - 1.0;
    vec3 wave2_b = texture(bumpMap2, littleWave.xy).xyz * 2.0 - 1.0;
    vec3 wave3_b = texture(bumpMap2, littleWave.zw).xyz * 2.0 - 1.0;

    vec3 wave1 = BlendNormal(wave1_a, wave1_b);
    vec3 wave2 = BlendNormal(wave2_a, wave2_b);
    vec3 wave3 = BlendNormal(wave3_a, wave3_b);

    vec3 wavef = (wave1 + wave2 * 0.4 + wave3 * 0.6) * 0.5;

    // Same IBL normal computation as waterF.glsl
    vec3 wave_ibl = wavef * normScale;
    wave_ibl.z *= 2.0;
    wave_ibl = normalize(wave_ibl.x * vT + wave_ibl.y * vB + wave_ibl.z * vN);

    // Water glossiness (same as waterF.glsl)
    float perceptualRoughness = blurMultiplier * blurMultiplier;
    float glossiness = 1.0 - perceptualRoughness;

    // Derive tc from view-space position via projection rather than
    // gl_FragCoord / screen_res.  screen_res is the deferred buffer size,
    // but this shader may render into a reduced-resolution SSR buffer whose
    // viewport (and thus gl_FragCoord) is smaller, causing an off-centre
    // vignette and incorrect screen-edge fade.
    vec4 projPos = projection_matrix * vec4(vary_position, 1.0);
    vec2 tc = (projPos.xy / projPos.w) * 0.5 + 0.5;

    fsSSRWaterEdges(); // <FS:Trish/>
    vec4 ssrColor = vec4(0.0);
    // <FS:Trish> Water PPR: the projected reflection, the march where it has none
    //tapScreenSpaceReflection(1, tc, vary_position, wave_ibl, ssrColor, sceneMap, glossiness);
    if (!fsPPRReflection(vary_position, wave_ibl, ssrColor))
    {
        tapScreenSpaceReflection(1, tc, vary_position, wave_ibl, ssrColor, sceneMap, glossiness);
    }
    // </FS:Trish>
    frag_color = ssrColor;
}
