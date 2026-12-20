// Bloom: pick out the bright parts of the HDR scene at half resolution

// Modified 2026-12-20: keep bloom nonnegative and match box coverage on odd edges.
/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseRect;  // full resolution HDR scene, linear
uniform sampler2D exposureMap;
uniform vec2 src_texel;         // one texel of diffuseRect

uniform float exposure;
uniform float bloom_threshold;  // in exposed (on screen) brightness
uniform float bloom_knee;       // width of the soft transition below the threshold
uniform int fs_bloom_hq;        // FSRenderBloomHQFilter: the firefly weights only push down taps that stand out
uniform float fs_bloom_cap;     // the most a texel may hold, scene units: what the summed bloom has room for

bool fsIsNaN(float v); bvec2 fsIsNaN(vec2 v); bvec3 fsIsNaN(vec3 v); bvec4 fsIsNaN(vec4 v); // globalF.glsl: isnan that AMD keeps
bool fsIsInf(float v); bvec2 fsIsInf(vec2 v); bvec3 fsIsInf(vec3 v); bvec4 fsIsInf(vec4 v); // globalF.glsl: isinf that AMD keeps

// Fraction of the input colour above the soft threshold.
float bloomFraction(float brightness)
{
    float soft = clamp(brightness - bloom_threshold + bloom_knee, 0.0, 2.0 * bloom_knee);
    soft = soft * soft / (4.0 * bloom_knee + 1e-4);
    return max(soft, brightness - bloom_threshold) / max(brightness, 1e-4);
}

// The largest channel: a saturated red or blue firefly counts in full, as luminance would not
float peakOf(vec3 c)
{
    return max(c.r, max(c.g, c.b));
}

// Apply the same fraction to colour and peak. A peak of -1 excludes an off-screen tap.
void fsBloomTexel(vec3 t, float scale, bool on_screen, out vec3 col, out float pk)
{
    t *= scale;
    t = mix(t, vec3(0.0), fsIsNaN(t));
    t = clamp(t, vec3(0.0), vec3(65000.0));
    float peak = peakOf(t);
    float fraction = bloomFraction(peak);
    col = t * fraction;
    pk = on_screen ? peak * fraction : -1.0;
}

// 2026-12-19: threshold each source texel before averaging. Only the brightest
// of the four can be a firefly. Check its five neighbours outside this block
// only if its peak exceeds the runner-up. This keeps a lamp crossing a block
// boundary as bright as one wholly inside it.
vec3 fsBloomBox(ivec2 base, ivec2 size, float scale)
{
    vec3 sum = vec3(0.0);
    vec3 brightest = vec3(0.0);
    float peak = 0.0;
    float second = 0.0;
    ivec2 winner = ivec2(0);
    for (int i = 0; i < 4; ++i)
    {
        ivec2 offset = ivec2(i & 1, i >> 1);
        vec3 col;
        float l;
        fsBloomTexel(texelFetch(diffuseRect, base + offset, 0).rgb, scale, true, col, l);
        if (l > peak)
        {
            second = peak;
            peak = l;
            sum += brightest;
            brightest = col;
            winner = offset;
        }
        else
        {
            second = max(second, l);
            sum += col;
        }
    }
    if (peak > second)
    {
        // The threshold curve is monotone and scales all channels
        // equally. Only the strongest neighbour needs the curve.
        float neighbour = 0.0;
        ivec2 sign_out = 2 * winner - 1;
        for (int i = 0; i < 5; ++i)
        {
            ivec2 edge = i < 3 ? ivec2(1, i - 1) : ivec2(i - 4, 1);
            ivec2 p = base + winner + edge * sign_out;
            if (all(greaterThanEqual(p, ivec2(0))) && all(lessThan(p, size)))
            {
                vec3 rgb = texelFetch(diffuseRect, p, 0).rgb * scale;
                rgb = mix(rgb, vec3(0.0), fsIsNaN(rgb));
                neighbour = max(neighbour, peakOf(rgb));
            }
        }
        neighbour = min(neighbour, 65000.0);
        second = max(second, neighbour * bloomFraction(neighbour));
        float over = max(peak - second, 0.0);
        brightest *= (peak - over + over / (1.0 + over)) / peak;
    }
    return 0.25 * (sum + brightest);
}

void main()
{
    float scale = max(exposure * texture(exposureMap, vec2(0.5)).r, 1e-4);

    vec3 c;
    ivec2 size = textureSize(diffuseRect, 0);
    // The target is floor(source / 2). Anchor each block on the output
    // pixel to avoid rounding a texel boundary down at non-power-of-two sizes.
    ivec2 block = ivec2(gl_FragCoord.xy) * 2;
    // Use the clipped kernel for the last block on an odd-sized axis.
    if (fs_bloom_hq != 0 || any(equal(block + 3, size)))
    {
        // Averaging with a firefly weight pushes down every tap of an evenly bright area against
        // the darker taps at its edge, so a small bright window or the sun's disc loses up to half
        // its light at every edge and blooms as a shrunken, rounded blob. Here each full resolution
        // texel of the 4x4 this texel covers is compared with its own 8 neighbours, and only what
        // it has above the brightest of them is squashed (to at most 1 more): a lone bright pixel
        // is crushed wherever it lands, while a lamp two pixels wide or an even area keeps all
        // its light. Comparing texels rather than the four bilinear taps keeps a small lamp's
        // bloom the same at every position (taps split it differently as it moves, so it pulsed
        // during a pan), and a brighter texel never gives less bloom. The outlier idea follows
        // Alchemy Viewer's bloomDownsampleF.glsl (Copyright (C) 2026, Alchemy Viewer Project,
        // LGPL 2.1). Texels off the screen are left out, of the average and as neighbours (a
        // clamped edge texel was its own bright neighbour, so a lone spark on the edge escaped).
        ivec2 base = block - 2; // the 4x4 starts at base + 1
        vec3 col[36];
        float pk[36];
        // Read as nine 2x2 quads, three gathers each (red, green, blue) instead of 36 single reads; the reads
        // were what this pass waited on. Texels off the screen (a clamped gather repeats the edge) are marked.
        vec2 inv_size = src_texel;
        for (int q = 0; q < 9; ++q)
        {
            ivec2 o = base + ivec2(q % 3, q / 3) * 2;
            // the corner the quad's four texels share: gather returns them as (0,1) (1,1) (1,0) (0,0)
            vec2 uv = vec2(o + 1) * inv_size;
            vec4 r = textureGather(diffuseRect, uv, 0);
            vec4 g = textureGather(diffuseRect, uv, 1);
            vec4 b = textureGather(diffuseRect, uv, 2);
            bvec2 lo = greaterThanEqual(o, ivec2(0));
            bvec2 hi = lessThan(o + 1, size);
            bvec2 lo1 = greaterThanEqual(o + 1, ivec2(0));
            bvec2 hi0 = lessThan(o, size);
            bool x0 = lo.x && hi0.x, x1 = lo1.x && hi.x, y0 = lo.y && hi0.y, y1 = lo1.y && hi.y;
            int j = (q / 3) * 12 + (q % 3) * 2;
            fsBloomTexel(vec3(r.w, g.w, b.w), scale, x0 && y0, col[j], pk[j]);
            fsBloomTexel(vec3(r.z, g.z, b.z), scale, x1 && y0, col[j + 1], pk[j + 1]);
            fsBloomTexel(vec3(r.x, g.x, b.x), scale, x0 && y1, col[j + 6], pk[j + 6]);
            fsBloomTexel(vec3(r.y, g.y, b.y), scale, x1 && y1, col[j + 7], pk[j + 7]);
        }
        c = vec3(0.0);
        float n = 0.0;
        for (int y = 1; y < 5; ++y)
        {
            for (int x = 1; x < 5; ++x)
            {
                // In box mode only the final block on an odd axis owns
                // a third texel. Keep the other taps as neighbours only.
                int j = y * 6 + x;
                float l = pk[j];
                bool in_box = x >= 2 && y >= 2 &&
                              (x < 4 || block.x + 3 == size.x) &&
                              (y < 4 || block.y + 3 == size.y);
                bool include_tap = l >= 0.0 && (fs_bloom_hq != 0 || in_box);
                float m = max(max(max(pk[j - 7], pk[j - 6]), max(pk[j - 5], pk[j - 1])),
                              max(max(pk[j + 1], pk[j + 5]), max(pk[j + 6], pk[j + 7])));
                float over = max(l - max(m, 0.0), 0.0);
                float kept = l - over + over / (1.0 + over);
                c += include_tap && l > 0.0 ? col[j] * (kept / l) : vec3(0.0);
                n += include_tap ? 1.0 : 0.0;
            }
        }
        c /= max(n, 1.0);
    }
    else
    {
        c = fsBloomBox(block, size, scale);
    }

    // Back to scene units, it is added before exposure is applied. Kept under fs_bloom_cap (8,000
    // at most, far past white at any exposure), so the summed levels, the streaks and the lens dirt
    // stay inside half float range instead of overflowing to infinity on a very bright area; the
    // hue is kept
    c /= scale;
    float top = max(c.r, max(c.g, c.b));
    c *= top > fs_bloom_cap ? fs_bloom_cap / top : 1.0;
    frag_color = vec4(c, 1.0);
}
