// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// High quality lens flare (FSRenderLensFlareHQ): find the brightest small light in each of 8 x 4
// tiles of the screen, from the bloom chain's bright pass, so the lens effects pass can give each
// a small flare of its own. Club lights, lamps, projector bulbs and bright glints all qualify;
// lit walls do not, because only a peak brighter than its surroundings counts.
//
// Drawn into a 32 x 2 target, one column per tile:
//   row 0  xy where the light is (uv), z its strength (scene brightness times its area in full
//          resolution pixels), w how much it stands out from its surroundings
//   row 1  rgb its colour, largest channel 1
// The select pass then keeps the strongest few.

// Modified 2026-12-20: stabilize peak placement, contrast and energy at frame edges.
/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseRect;  // the coarse bloom level the tiles are scanned in
uniform sampler2D specularRect; // a finer level, to place the light more exactly
uniform sampler2D emissiveRect; // the first level, half resolution
uniform sampler2D depthMap;     // scene depth: the sky (and the sun in it) is never a light here

uniform vec4 fs_flare_sun;      // xy sun in uv, z disc radius in screen heights, w on screen (0 none)
uniform vec2 screen_res;
uniform float fs_pick_area;     // full resolution pixels in one texel of the coarse level

bool fsIsNaN(float v); bvec2 fsIsNaN(vec2 v); bvec3 fsIsNaN(vec3 v); bvec4 fsIsNaN(vec4 v); // globalF.glsl: isnan that AMD keeps

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
const int TILES_X = 8;
const int TILES_Y = 4;

float isSky(float d)
{
#ifdef REVERSE_Z
    return d <= 0.0 ? 1.0 : 0.0;
#else
    return d >= 1.0 ? 1.0 : 0.0;
#endif
}

float lumAt(sampler2D tex, ivec2 p, ivec2 size)
{
    vec3 c = texelFetch(tex, clamp(p, ivec2(0), size - 1), 0).rgb;
    float l = dot(c, LUMA);
    // fsIsNaN tests the bits: AMD may compile l == l to true, and a NaN then reached clamp()
    return fsIsNaN(l) ? 0.0 : clamp(l, 0.0, 65000.0);
}

// The luminance at p, below zero off the level: the loops below skip those texels without a branch
float lumInside(sampler2D tex, ivec2 p, ivec2 size)
{
    bool inside = all(greaterThanEqual(p, ivec2(0))) && all(lessThan(p, size));
    float l = lumAt(tex, p, size);
    return inside ? l : -1.0;
}

// The brightest texel within r of the given uv, then the brightness weighted centre of its 3 x 3
// neighbourhood, in uv: places the light to a fraction of this level's texel.
// Without continue or break the compiler unrolls the loops and asks for all the texels at once. This pass has
// few pixels, so its time is the waits for the texture reads, one after another.
vec2 refine(sampler2D tex, vec2 uv, const int r)
{
    ivec2 size = textureSize(tex, 0);
    ivec2 c = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    ivec2 best = c;
    float best_l = lumAt(tex, c, size);
    for (int y = -r; y <= r; ++y)
    {
        for (int x = -r; x <= r; ++x)
        {
            ivec2 p = c + ivec2(x, y);
            float l = lumInside(tex, p, size);
            bool better = l > best_l;
            best_l = better ? l : best_l;
            best = better ? p : best;
        }
    }
    // An empty level supplies no position. For equal peaks keep the
    // centre candidate instead of drifting toward the first scan row.
    if (best_l <= 0.0)
    {
        return uv;
    }
    vec2 sum = vec2(0.0);
    float w_sum = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            ivec2 p = best + ivec2(x, y);
            float l = max(lumInside(tex, p, size), 0.0);
            float w = l * l;
            sum += (vec2(p) + 0.5) * w;
            w_sum += w;
        }
    }
    return w_sum > 0.0 ? sum / w_sum / vec2(size) : (vec2(best) + 0.5) / vec2(size);
}

// The light at coarse texel best: placed, its colour and energy; false where it is sky or the sun's own glow
bool pickAt(ivec2 best, float peak, ivec2 size, out vec4 pick, out vec3 color)
{
    vec2 uv = (vec2(best) + 0.5) / vec2(size);
    uv = refine(diffuseRect, uv, 1);
    uv = refine(specularRect, uv, 2);
    uv = refine(emissiveRect, uv, 3);

    vec3 c = texelFetch(diffuseRect, best, 0).rgb;
    color = c / max(max(c.r, max(c.g, c.b)), 1e-4);
    // The light's energy from the 3x3 coarse texels around the peak: the blur spreads a small lamp over
    // two or three of them, by where it sits, so the peak texel alone rose and fell as it moved
    float energy = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            // Count each on-screen texel once, including at corners.
            energy += max(lumInside(diffuseRect, best + ivec2(x, y), size), 0.0);
        }
    }
    energy *= fs_pick_area;
    pick = vec4(uv, energy, peak);

    // Not the sky (the sun has its own flare), and not the glow the sun spreads onto whatever
    // stands in front of it
    float aspect = screen_res.x / max(screen_res.y, 1.0);
    float sun_dist = length((uv - fs_flare_sun.xy) * vec2(aspect, 1.0));
    bool near_sun = fs_flare_sun.w > 0.0 && sun_dist < fs_flare_sun.z * 3.0 + 0.05;
    return !(isSky(textureLod(depthMap, uv, 0.0).r) > 0.0 || near_sun);
}

// The best scoring texel of the tile [lo, hi), skipping those within 2 texels of skip; its score,
// 0 when there is none. Of equal scores the first by row, then by column.
// Four by four texels at a time, each block's reads shared and asked for together (see refine).
float scanTile(ivec2 lo, ivec2 hi, ivec2 size, ivec2 skip, out ivec2 best, out float best_peak)
{
    best = lo;
    best_peak = 0.0;
    float best_score = 0.0;
    for (int by = lo.y; by < hi.y; by += 4)
    {
        for (int bx = lo.x; bx < hi.x; bx += 4)
        {
            // The block and the two texels around it, without the corners
            float lum[64];
            for (int i = 0; i < 64; ++i)
            {
                ivec2 o = ivec2(i & 7, i >> 3) - 2;
                bool corner = (o.x < 0 || o.x > 3) && (o.y < 0 || o.y > 3);
                lum[i] = corner ? -1.0 : lumInside(diffuseRect, ivec2(bx, by) + o, size);
            }
            for (int i = 0; i < 16; ++i)
            {
                ivec2 o = ivec2(i & 3, i >> 2);
                ivec2 p = ivec2(bx, by) + o;
                ivec2 d = abs(p - skip);
                int at = (o.y + 2) * 8 + o.x + 2;
                float l = lum[at];
                // Compare with the ring actually visible. Clamping an
                // off-screen tap back to the peak made edge lamps fade.
                vec4 around = vec4(lum[at - 2], lum[at + 2], lum[at - 16], lum[at + 16]);
                vec4 seen = step(vec4(0.0), around);
                float count = dot(seen, vec4(1.0));
                float ring = count > 0.0 ? dot(seen, max(around, vec4(0.0))) / count : l;
                float peak = l > 0.0 ? clamp(1.0 - ring / max(l, 1e-30), 0.0, 1.0) : 0.0;
                float score = l * peak * peak;
                bool first = p.y < best.y || (p.y == best.y && p.x < best.x);
                bool better = all(lessThan(p, hi)) && max(d.x, d.y) > 2 && score > 0.0 &&
                              (score > best_score || (score == best_score && first));
                best_score = better ? score : best_score;
                best = better ? p : best;
                best_peak = better ? peak : best_peak;
            }
        }
    }
    return best_score;
}

void main()
{
    int col = int(gl_FragCoord.x);
    int row = int(gl_FragCoord.y);
    ivec2 tile = ivec2(col % TILES_X, col / TILES_X);

    ivec2 size = textureSize(diffuseRect, 0);
    ivec2 lo = tile * size / ivec2(TILES_X, TILES_Y);
    ivec2 hi = (tile + 1) * size / ivec2(TILES_X, TILES_Y);

    // The texel that is brightest and stands out most from the texels two out on each side:
    // a lamp is a peak, a lit wall a plateau. When it turns out to be sky (a bright cloud or the
    // sun's glow), the tile is scanned again for the best one at least 3 texels from it, so a
    // lamp in the same tile still gives a flare. Rescanning around the final winner, rather than
    // keeping a runner-up during the scan, can't lose the lamp to a later winner that lands next
    // to the runner-up.
    vec4 pick = vec4(0.0);
    vec3 color = vec3(1.0);
    ivec2 best;
    float best_peak;
    if (scanTile(lo, hi, size, ivec2(-100), best, best_peak) > 0.0 && !pickAt(best, best_peak, size, pick, color))
    {
        pick = vec4(0.0);
        color = vec3(1.0);
        ivec2 second;
        float second_peak;
        if (scanTile(lo, hi, size, best, second, second_peak) > 0.0 && !pickAt(second, second_peak, size, pick, color))
        {
            pick = vec4(0.0);
            color = vec3(1.0);
        }
    }

    frag_color = row == 0 ? pick : vec4(color, 1.0);
}
