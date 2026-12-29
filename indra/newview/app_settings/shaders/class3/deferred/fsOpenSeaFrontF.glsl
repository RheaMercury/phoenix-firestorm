// Weather: open sea front (fsopenseafront.cpp). A bank of fog over open sea where a sim has no neighbour, drawn over
// the opaque scene right after the sky haze. The fog lies on the water 200 m and more from every sim (fs_sea_map),
// thickening to 1000 m, and is marched along each ray through a volume of cloud shapes that stays put in the world, with
// the light's way through it worked out at each step. Seen from a beach all that is a few pixels high, so a light mist on
// the water, from 30 m on, softens the line where the sea meets the bank. Where the draw distance ends nearer, a closing
// part around the camera hides the line where the water stops. Its colour is the sky's at the horizon, greyer, so it goes
// with noon, sunset and night; a storm darkens it and makes it taller and fuller.
// The march is done at half resolution, by this shader with FS_FRONT_MARCH defined; the rest at full resolution.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D depthMap;
uniform sampler2D fs_sea_map;  // metres to the nearest sim, at most 1000; 4096 m a side
uniform sampler2D fs_front_noise_map; // fsweather::seaFrontNoise, repeats every NOISE_M
uniform sampler3D fs_front_volume;    // fsweather::seaFrontVolume, repeats
#ifndef FS_FRONT_MARCH
uniform sampler2D fs_front_half;       // what this shader's other half marched, at half resolution
#endif
uniform mat4 fs_inv_proj;      // inverse of the projection the depth was written with
uniform mat4 fs_view_to_agent; // view space directions to agent space (a rotation)
uniform vec2 screen_res;
uniform vec3 fs_front_cam;     // the camera: xy metres from the map's south-west corner, z metres above the water
uniform vec4 fs_front;         // x: the bank's top (metres above the water), y: storm 0..1, z: fade 0..1, w: draw distance
uniform float fs_front_mist;   // the mist's strength from this height, 0..1
uniform vec2 fs_front_noise;   // the camera's place in the pattern, metres
uniform vec4 fs_flash;         // lightning: xyz toward it (view space), w its brightness
uniform vec3 fs_flash_color;

uniform vec3 sun_dir;          // view space
uniform vec3 moon_dir;
uniform int sun_up_factor;
uniform float sky_hdr_scale;

void calcAtmosphericVars(vec3 inPositionEye, vec3 light_dir, float ambFactor, out vec3 sunlit, out vec3 amblit,
                         out vec3 additive, out vec3 atten);
vec3 srgb_to_linear(vec3 c);

const float MAP_M = 4096.0;
const float SKY_M = 3000.0;    // where the sky counts as
const float CLEAR_M = 200.0;   // fsweather::SEA_BANK_M
const float FULL_M = 1000.0;   // fsweather::SEA_CAP_M
const float DENSITY = 0.011;   // per metre
const float NOISE_M = 6144.0;  // fsweather::SEA_NOISE_M
const int STEPS = 64;
const float START_M = -180.0;  // the steps' first, from the middle of the camera's sim, no farther than its corner is
const float NEAR_M = 1500.0;   // STEPS of the first step's length

float sea(vec2 p)
{
    return textureLod(fs_sea_map, p / MAP_M, 0.0).r;
}

// The pattern at p, metres from the map's corner
vec3 pattern(vec2 p)
{
    return textureLod(fs_front_noise_map, (fs_front_noise + (p - fs_front_cam.xy)) / NOISE_M, 0.0).rgb;
}

// The volume at p, repeating every NOISE_M / times.x metres along the water and every times.y metres up. turn is as complex
// numbers multiply, in whole numbers, so that it still repeats with NOISE_M: each layer lies turned another way.
vec2 cloud(vec3 p, vec2 turn, float up_m, float lod)
{
    vec2 q = (fs_front_noise + p.xy - fs_front_cam.xy) / NOISE_M;
    return textureLod(fs_front_volume, vec3(turn.x * q.x - turn.y * q.y, turn.y * q.x + turn.x * q.y, p.z / up_m), lod).rg;
}

// How much fog stands at p, about 0..1. ground: pattern(p.xy). fine: whether to work out the small shapes too
float fog(vec3 p, vec3 ground, float lod, bool fine)
{
    float storm = fs_front.y;
    float top = fs_front.x * mix(0.45, 1.3, smoothstep(0.15, 0.85, ground.r)); // fsopenseafront.cpp's RAGGED
    float h = p.z / top;
    if (h >= 1.0)
    {
        return 0.0;
    }
    p.xy += 0.6 * p.z; // leaning
    // calm: thinner and more torn the higher up. storm: full almost to its top
    float h2 = h * h;
    float calm_from = mix(-0.15, 0.34, sqrt(max(h, 0.0)));
    float storm_from = mix(-0.2, 0.25, h2);
    float shape = cloud(p, vec2(6.0, 2.0), 420.0, lod).r;
    if (fine)
    {
        shape = 0.6 * shape + 0.4;
        if (shape <= min(calm_from, storm_from))
        {
            return 0.0; // nothing here however the small shapes turn out
        }
        shape += 0.4 * cloud(p, vec2(11.0, -7.0), 260.0, lod + 0.7).r - 0.4;
        shape -= 0.6 * (1.0 - shape) * cloud(p, vec2(23.0, 14.0), 130.0, lod + 1.2).g;
    }
    float calm_fog = smoothstep(calm_from, mix(0.6, 0.8, h), shape) * exp(-1.1 * h) * (1.0 - h2);
    float storm_fog = smoothstep(storm_from, mix(0.85, 0.75, h2), shape) * (1.0 - h2 * h2);
    return mix(calm_fog, 2.6 * storm_fog, storm);
}

// Where the steps are measured from: the middle of the sim the camera is in, so that going toward the bank or away steps
// through the same places and its shapes do not churn. Near a sim's border that middle slides over to the next one's.
vec2 anchor()
{
    vec2 sim = fs_front_cam.xy / 256.0; // the map's corner is a sim's corner
    vec2 f = fract(sim);
    return (floor(sim) + 0.5 + 0.5 * (smoothstep(0.85, 1.0, f) + smoothstep(0.0, 0.15, f) - 1.0)) * 256.0;
}

// The bank along dir (agent space) as far as dist: x what still shows through, y how light the fog seen is, z how high up
// it is, in bank tops; y and z times how much there is of it
vec3 march(vec3 dir, float dist, float pixel)
{
    float flat_len = max(length(dir.xy), 0.05);
    vec2 out_dir = dir.xy / flat_len;
    float back = dot(fs_front_cam.xy - anchor(), out_dir);
    vec3 to_light = mat3(fs_view_to_agent) * (sun_up_factor == 1 ? sun_dir : moon_dir);
    vec3 up_light = normalize(vec3(to_light.xy, max(to_light.z, 0.12))); // a sun on the horizon still lights the tops

    float highest = 1.3 * fs_front.x;
    float clear = 1.0; // what still shows through
    float shade = 0.0; // how light the fog seen is, 0..1
    float seen_z = 0.0;
    float lit = 0.5;
    float begin = 0.0;
    for (int i = 0; i < STEPS && begin < dist; ++i)
    {
        // longer the farther off, each as strong as the part of it before dist
        float s = float(i + 1) / float(STEPS);
        float end = (START_M + s * (NEAR_M + s * (SKY_M - START_M - NEAR_M)) - back) / flat_len;
        if (end <= 0.0)
        {
            continue;
        }
        float step_m = end - begin;
        vec3 p = fs_front_cam + dir * min(0.5 * (begin + end), dist);
        float part = min(end, dist) - begin;
        begin = end;
        if (p.z > highest)
        {
            if (dir.z >= 0.0)
            {
                break;
            }
            continue;
        }
        float sea_p = sea(p.xy);
        if (sea_p > CLEAR_M)
        {
            vec3 ground = pattern(p.xy);
            // some places up to 300 m farther out than others, or the edge is a neat ring
            float open_sea = smoothstep(CLEAR_M, FULL_M, sea_p - 300.0 * (1.0 - smoothstep(0.2, 0.8, ground.r)));
            // a texel is 15 m in the broadest layer
            float lod = max(log2(max(0.22 * step_m, pixel * begin) / 15.0), 0.0);
            float f = fog(p, ground, lod, true) * open_sea;
            if (f > 0.002)
            {
                float a = 1.0 - exp(-DENSITY * part * f);
                if (clear * a > 0.004) // or the last step's light does
                {
                    // the fog between here and the light
                    float over = fog(p + up_light * 30.0, ground, lod + 0.5, false) + 1.6 * fog(p + up_light * 80.0, ground, lod + 1.0, false);
                    lit = exp(-mix(1.4, 0.38, fs_front.y) * over);
                }
                shade += clear * a * lit;
                seen_z += clear * a * p.z;
                clear *= 1.0 - a;
                if (clear < 0.03)
                {
                    break;
                }
            }
        }
    }
    return vec3(max((clear - 0.03) / 0.97, 0.0), shade, seen_z / fs_front.x);
}

#ifndef FS_FRONT_MARCH
// The march at half resolution, from its pixels round this one that see as far; where none does, along the edges of
// things, it is marched again here. Of every 2 x 2 pixels the lower left one is marched, so those come out exact.
vec3 from_half(vec3 dir, float dist, bool sky, float pixel)
{
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec2 odd = 0.5 * vec2(px & 1);
    ivec2 last = textureSize(fs_front_half, 0) - 1;
    float near = 1.0 / max(dist, 0.1);
    // 1 / distance goes evenly over the pixels of a flat surface, such as the water: what two pixels of that come to
    float same = max(4.0 * pixel / max(fs_front_cam.z, 1.0), 0.1 * near);
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 4; ++i)
    {
        ivec2 to = ivec2(i & 1, i >> 1);
        vec2 w = mix(1.0 - odd, odd, vec2(to));
        if (w.x * w.y > 0.0)
        {
            vec4 there = texelFetch(fs_front_half, min(px / 2 + to, last), 0);
            if ((there.a < 0.0) == sky && abs(1.0 / max(abs(there.a), 0.1) - near) < same)
            {
                sum += vec4(there.rgb, 1.0) * (w.x * w.y);
            }
        }
    }
    return sum.a > 0.2 ? sum.rgb / sum.a : march(dir, dist, pixel);
}
#endif

void main()
{
#ifdef FS_FRONT_MARCH
    vec2 uv = (floor(gl_FragCoord.xy) * 2.0 + 0.5) / screen_res; // the lower left one of its 2 x 2 pixels
#else
    vec2 uv = gl_FragCoord.xy / screen_res;
#endif
    float d = textureLod(depthMap, uv, 0.0).r;
#ifdef REVERSE_Z
    bool sky = d <= 0.0;
    float ndc_z = d;
    const float NEAR_Z = 1.0;
#else
    bool sky = d >= 1.0;
    float ndc_z = 2.0 * d - 1.0;
    const float NEAR_Z = -1.0;
#endif
    vec4 near_p = fs_inv_proj * vec4(uv * 2.0 - 1.0, NEAR_Z, 1.0); // finite on every pixel
    vec3 ray = normalize(near_p.xyz / near_p.w);
    vec3 dir = mat3(fs_view_to_agent) * ray;
    float top = fs_front.x;
    float dd = fs_front.w;

    float dist;
    float past = 0.0; // 1 for a ray that ends in the sky
    if (sky)
    {
        float to_water = dir.z < -1.0e-5 ? fs_front_cam.z / -dir.z : 1.0e6;
        dist = min(SKY_M, to_water);
        past = smoothstep(0.5 * SKY_M, SKY_M, to_water);
    }
    else
    {
        vec4 p = fs_inv_proj * vec4(uv * 2.0 - 1.0, ndc_z, 1.0);
        dist = length(p.xyz / p.w);
    }
    float sea_end = sea(fs_front_cam.xy + dir.xy * dist);
    float open_end = smoothstep(0.0, 600.0, mix(sea_end, FULL_M, past)); // 0 in front of a sim, however far off

    float pixel = 2.0 * abs(fs_inv_proj[1][1]) / screen_res.y;
#ifdef FS_FRONT_MARCH
    frag_color = vec4(march(dir, dist, pixel), sky ? -dist : dist);
}
#else
    vec3 marched = from_half(dir, dist, sky, pixel);
    float clear = marched.x;
    float shade = marched.y;
    float a_march = 1.0 - clear;

    // the closing at the draw distance, as tall to the eye as the bank's foot is from 1 km
    float a_close;
    if (sky)
    {
        vec3 p = fs_front_cam + dir * dd;
        if (dir.z < 0.0)
        {
            p.z = fs_front_cam.z + dir.z * dd / -ray.z; // the water stops at a plane: at its height there, so the halves meet
        }
        float h = max(p.z, 0.0) / (0.2 * top * min(dd / 1000.0, 1.0) * mix(0.6, 1.3, pattern(p.xy).r));
        a_close = smoothstep(16.0, 128.0, sea(p.xy)) * exp(-h * h);
    }
    else
    {
        a_close = smoothstep(0.6, 0.95, dist / dd) * smoothstep(16.0, 128.0, sea_end);
    }

    float a_bank = (1.0 - (1.0 - a_march) * (1.0 - a_close)) * open_end;
    // the mist: where the view skims the water, away from the camera and every sim (30: fsweather::SEA_CLEAR_M), and
    // out within a few pixels over the horizon, which would show as a line otherwise. By 1 / distance: even over the
    // rows of pixels.
    float t = max(1.0 - 30.0 / max(min(sea_end, dist), 1.0), 0.0);
    // Not in a gap one sim wide, where it lay as a pale patch between the shores: at most 128 m from a sim there, and
    // sims a sim's width on, both ahead and to the sides. The sides keep it when looking along an open shore.
    vec2 at = fs_front_cam.xy + dir.xy * dist;
    vec2 on = normalize(dir.xy + vec2(1.0e-5, 0.0)) * 256.0;
    vec2 aside = vec2(-on.y, on.x);
    float widest = max(max(sea_end, sea(at + on)), max(sea(at + aside), sea(at - aside)));
    t *= smoothstep(130.0, 260.0, widest);
    // In drifts, reaching nearer here and less near there, or it ends in a ruled line.
    float drift = smoothstep(0.25, 0.75, pattern(fs_front_cam.xy + dir.xy * min(dist, 700.0)).g);
    float slant = dir.z / (dir.z < 0.0 ? mix(0.05, 0.13, drift) : -0.006);
    if (!sky)
    {
        // What stands in the sea, a sim surround's mountains or a ship, wears the mist at its foot only. Going out over
        // the horizon, which is right for the sky, drew a line across it at the camera's height.
        float above_water = fs_front_cam.z + dir.z * dist;
        t *= 1.0 - smoothstep(1.0, mix(8.0, 20.0, drift), above_water);
        slant = min(dir.z, 0.0) / mix(0.05, 0.13, drift);
    }
    float mist = fs_front_mist * t * 0.97 * exp(slant);
    if (a_bank + mist <= 0.002)
    {
        discard; // the sky over the bank
    }

    // what the sky's haze comes to at the horizon this way: so far off that it is whole, as the sky dome's is
    // In the sky's space (LLEnvironment::toLightNorm: y up), so it stays put whichever way the camera tilts.
    vec3 level = vec3(normalize(dir.xy + vec2(1.0e-5, 0.0)), 0.0).yzx;
    vec3 light = (mat3(fs_view_to_agent) * (sun_up_factor == 1 ? sun_dir : moon_dir)).yzx;
    vec3 sunlit;
    vec3 amblit;
    vec3 horizon;
    vec3 atten;
    calcAtmosphericVars(level * 100000.0, light, 1.0, sunlit, amblit, horizon, atten);
    horizon = srgb_to_linear(horizon * 2.0) * sky_hdr_scale;
    float grey = dot(horizon, vec3(0.2126, 0.7152, 0.0722));

    // thinner on a stormy night, where the rain's own haze is brighter than the horizon, but lit a little by lightning
    mist *= mix(1.0, max(0.95 * smoothstep(0.0, 0.2, grey), 0.3 * min(fs_flash.w, 1.0)), fs_front.y);

    float a = 1.0 - (1.0 - a_bank) * (1.0 - mist);
    if (a * fs_front.z <= 0.002)
    {
        discard;
    }
    float bank = max(a_march + clear * a_close, 1.0e-4);
    shade = (shade + 0.35 * clear * a_close) / bank;
    float up = marched.z / bank;

    vec3 ambient = srgb_to_linear(amblit) * 0.25; // so a night's bank is not blacker than its sky
    vec3 pale = mix(horizon, vec3(grey), 0.35);
    // the clouds, the rain under them and the mist share one grey, or a band shows along the horizon
    vec3 storm_grey = mix(horizon, vec3(grey), 0.8) * vec3(0.95, 0.98, 1.05);
    vec3 storm = storm_grey * mix(0.34, mix(0.01, 0.42, shade), smoothstep(0.03, 0.35, up)); // rain under the clouds
    // At the horizon the calm bank has the mist's colour, or a line shows between them; not from above, where no mist is.
    vec3 calm = mix(pale * 0.95, pale * mix(0.62, 1.4, shade), mix(1.0, smoothstep(0.0, 0.05, abs(dir.z)), fs_front_mist));
    vec3 color = mix(calm, storm, fs_front.y) + ambient;
    vec3 mist_color = mix(pale * 0.95 + ambient, storm_grey * 0.34, fs_front.y);
    if (fs_flash.w > 0.0)
    {
        float toward = max(dot(ray, normalize(fs_flash.xyz)), 0.0);
        vec3 lit = fs_flash_color * (fs_flash.w * (0.8 * toward * toward * toward + 0.08));
        color += lit;
        mist_color += 0.5 * lit;
    }
    mist_color = mix(mist_color, color, smoothstep(0.0, 0.5, a_bank)); // no line where the bank begins
    frag_color = vec4(mix(color, mist_color, mist * (1.0 - a_bank) / a), a * fs_front.z);
}
#endif
