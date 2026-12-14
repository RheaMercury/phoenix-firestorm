// Weather: the value noise of the rain's puddles, shared by the sun light pass (softenLightF.glsl), the lying
// snow (fsSnowCoverF.glsl) and the puddle ripples' simulation (fsWaterRippleSimF.glsl, FS_WATER_RIPPLE_PUDDLE).
// fs_rain_hash and fs_rain_noise are mirrored on the CPU by fsweather::rainHash / rainNoise (fsweathermath.cpp)
// for the footstep surface; keep both in step.

/*[EXTRA_CODE_HERE]*/

// The puddle noise and ring lattices repeat every 768 m (FS_RAIN_PERIOD in pipeline.cpp), a whole
// number of cells for each (6 m, 2 m, 0.5 m), so the CPU wraps the region offset there without a seam.
// Value noise in [0, 1], arithmetic hash only so it is stable across GPUs.
float fs_rain_hash(vec2 p)
{
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// p in cells; period: cells after which the lattice repeats
float fs_rain_noise(vec2 p, float period)
{
    vec2 i = floor(p);
    vec2 f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    float a = fs_rain_hash(mod(i, period));
    float b = fs_rain_hash(mod(i + vec2(1.0, 0.0), period));
    float c = fs_rain_hash(mod(i + vec2(0.0, 1.0), period));
    float d = fs_rain_hash(mod(i + vec2(1.0, 1.0), period));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
