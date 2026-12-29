// Weather: open sea front (fsopenseafront.cpp). A bank of fog over open sea where a sim has no neighbour, drawn over
// the opaque scene right after the sky haze. The fog lies on the water 200 m and more from every sim (fs_sea_map),
// thickening to 1000 m, and is marched along each ray in 14 steps. Seen from a beach all that is a few pixels high,
// so a light mist on the water, from 30 m on, softens the line where the sea meets the bank. Where the draw distance ends
// nearer, a closing part around the camera hides the line where the water stops. Its colour is the sky's at the horizon,
// greyer, so it goes with noon, sunset and night; a storm darkens it.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D depthMap;
uniform sampler2D fs_sea_map;  // metres to the nearest sim, at most 1000; 4096 m a side
uniform sampler2D fs_front_noise_map; // fsweather::seaFrontNoise, repeats every NOISE_M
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
const float DENSITY = 0.0075;  // per metre
const float NOISE_M = 6144.0;  // fsweather::SEA_NOISE_M
const int STEPS = 14;

float sea(vec2 p)
{
    return textureLod(fs_sea_map, p / MAP_M, 0.0).r;
}

// The pattern at p, metres from the map's corner
vec3 pattern(vec2 p)
{
    return textureLod(fs_front_noise_map, (fs_front_noise + (p - fs_front_cam.xy)) / NOISE_M, 0.0).rgb;
}

// How far the bank's top is up or down, a factor
float ragged(vec3 noise)
{
    return mix(0.4, 1.3, smoothstep(0.1, 0.9, noise.r));
}

// The fog at z metres above the water under a top at top_m: whole at the water, none above the top
float under(float z, float top_m)
{
    return 1.0 - smoothstep(0.3, 1.0, z / top_m);
}

// The bank's fine shapes this way, 0..1, as if painted on a wall WALL_M out: the march's steps are far too long for them.
// They do not come from jittering the steps, which would need temporal anti-aliasing to hide the grain.
const float WALL_M = 1200.0;

// Where that wall is this way, in the pattern. Going toward it or away must not change the pattern, or its fine shapes churn
// while the camera moves: only the way sideways counts, and how far out is taken from the middle of the sim the camera
// is in. Near a sim's border that middle slides over to the next one's.
vec2 wall_at(vec2 out_dir)
{
    vec2 sim = fs_front_cam.xy / 256.0; // the map's corner is a sim's corner
    vec2 f = fract(sim);
    vec2 middle = (floor(sim) + 0.5 + 0.5 * (smoothstep(0.85, 1.0, f) + smoothstep(0.0, 0.15, f) - 1.0)) * 256.0;
    return fs_front_cam.xy + out_dir * (WALL_M - dot(fs_front_cam.xy - middle, out_dir));
}

// The pattern turned and made finer by turn, as complex numbers multiply. Whole numbers, so that it still repeats with
// NOISE_M, and each layer on a lattice turned another way, or their squares line up and show.
float layer(vec2 p, vec2 turn)
{
    vec2 q = (fs_front_noise + p - fs_front_cam.xy) / NOISE_M;
    return textureLod(fs_front_noise_map, vec2(turn.x * q.x - turn.y * q.y, turn.y * q.x + turn.x * q.y), 0.0).g;
}

// at: where the wall is this way, higher up farther out in the pattern. fine: 0 where the finest layer is under a pixel
float billows(vec2 at, float fine)
{
    float broad = layer(at, vec2(2.0, 1.0));
    at += (broad - 0.5) * vec2(90.0, -70.0); // drawn out into wisps
    return 0.4 * broad + 0.3 * layer(at, vec2(5.0, -2.0)) + 0.18 * layer(at, vec2(10.0, 7.0)) +
           0.12 * mix(0.5, layer(at, vec2(23.0, -14.0)), fine);
}

// Billows at p, 0..1: broad masses whose pattern slides as it rises, so it varies with height too, and upright shafts
float billow(vec3 p, float top_m, vec3 noise)
{
    float masses = pattern(p.xy + vec2(1.7, 1.1) * p.z * (240.0 / top_m)).g;
    return smoothstep(0.25, 0.75, 0.75 * masses + 0.25 * noise.b);
}

// A storm's clouds this way, as if painted on a wall WALL_M out: x how much of the bank stands at this height, y how light
// the cloud is. The march's own steps even out to a smooth grey, so the storm's shape and detail come from here.
vec3 storm_pattern(vec2 p, float times) // whole numbers of times finer, so that it still repeats with NOISE_M
{
    return textureLod(fs_front_noise_map, (fs_front_noise + p - fs_front_cam.xy) * (times / NOISE_M), 0.0).rgb;
}
vec2 storm_cloud(vec3 dir, float top, float finest, out float up)
{
    float level = max(length(dir.xy), 0.05);
    vec2 out_dir = dir.xy / level;
    vec2 at = wall_at(out_dir);
    float z = fs_front_cam.z + dir.z / level * WALL_M;
    up = clamp(z / top, 0.0, 1.0);
    // Higher up is farther out in the pattern: any other way the clouds came out as slanted streaks
    float broad = storm_pattern(at + out_dir * (0.6 * z), 1.0).g;
    float lumps = storm_pattern(at + out_dir * (1.1 * z), 3.0).g;
    float fine = storm_pattern(at + out_dir * (1.3 * z), 7.0).g;
    fine = mix(fine, smoothstep(0.22, 0.78, billows(at + out_dir * (1.2 * z), finest)), 0.65);
    float cloud = 0.42 * broad + 0.36 * lumps + 0.22 * fine;
    // The clouds' edge. Its height goes by the direction alone, so there are no holes in them, but for the finer lumps
    vec3 skyline = storm_pattern(at, 1.0);
    float edge = top * (0.5 + 0.35 * smoothstep(0.2, 0.8, skyline.g) + 0.45 * smoothstep(0.2, 0.8, storm_pattern(at, 2.0).r));
    float stands = 1.0 - smoothstep(0.78, 1.0, z / edge + 0.45 * (0.5 - (0.6 * lumps + 0.4 * fine)));
    // rain under them, in shafts
    float shafts = storm_pattern(at + out_dir * (0.12 * z), 2.0).b;
    float dark = mix(0.03, 0.22, smoothstep(0.26, 0.8, cloud)) + 0.12 * (fine - 0.5) * lumps + 0.1 * smoothstep(0.7, 1.0, z / edge) * lumps; // lit edges
    float veil = 0.34 * mix(1.0, mix(0.6, 1.1, shafts), smoothstep(0.0, 0.2, up));
    return vec2(stands, mix(veil, dark, smoothstep(0.03, 0.42, up + 0.35 * (broad - 0.5) * smoothstep(0.0, 0.15, up))));
}

void main()
{
    vec2 uv = gl_FragCoord.xy / screen_res;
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

    // The fine shapes. They tear at the bank's top and give it relief: lighter where it thins toward the light.
    float pixel_m = 2.0 * abs(fs_inv_proj[1][1]) / screen_res.y * WALL_M;
    float finest = 1.0 - smoothstep(1.5, 4.0, pixel_m);
    float flat_len = max(length(dir.xy), 0.05);
    vec2 out_dir = dir.xy / flat_len;
    vec2 wall = wall_at(out_dir) + out_dir * (1.8 * (fs_front_cam.z + dir.z / flat_len * WALL_M)); // flattened
    float detail = 0.5;
    float relief = 0.0;
    if (fs_front.y < 1.0) // a full storm paints its own clouds below
    {
        detail = smoothstep(0.22, 0.78, billows(wall, finest));
        vec3 to_light = mat3(fs_view_to_agent) * (sun_up_factor == 1 ? sun_dir : moon_dir);
        vec2 side = vec2(-out_dir.y, out_dir.x);
        vec2 lit = side * dot(to_light.xy, side) + out_dir * (0.4 + max(to_light.z, 0.0)); // along the wall and up it
        relief = detail - smoothstep(0.22, 0.78, billows(wall + 28.0 * normalize(lit), finest));
    }
    float tear = mix(0.6 + 0.72 * detail, 1.0, fs_front.y); // of the top's height; a storm's clouds have edges of their own

    // In steps at set distances from the camera, longer the farther off, each as strong as the part of it before dist:
    // steps shared out along each ray showed as stripes across the water
    float highest = 1.3 * top;
    float clear = 1.0; // what still shows through
    float shade = 0.0; // of the fog seen: darker at its foot and between the billows
    float begin = 0.0;
    for (int i = 0; i < STEPS && begin < dist; ++i)
    {
        float s = float(i + 1) / float(STEPS);
        float end = SKY_M * s * sqrt(s); // amd-ok s is over 0
        vec3 p = fs_front_cam + dir * min(0.5 * (begin + end), dist);
        float step_m = min(end, dist) - begin;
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
            vec3 noise = pattern(p.xy);
            // some places up to 300 m farther out than others, or the edge is a neat ring
            float open_sea = smoothstep(CLEAR_M, FULL_M, sea_p - 300.0 * (1.0 - smoothstep(0.2, 0.8, noise.r)));
            float top_p = top * min(ragged(noise) * tear, 1.3); // fsopenseafront.cpp's RAGGED: rows above it are not drawn
            float b = mix(billow(p, top, noise), detail, 0.55);
            float a = 1.0 - exp(-DENSITY * step_m * open_sea * under(p.z, top_p) * mix(0.4, 1.6, b));
            shade += clear * a * (0.35 * clamp(p.z / top_p, 0.0, 1.0) + 0.65 * b);
            clear *= 1.0 - a;
            if (clear < 0.01)
            {
                break;
            }
        }
    }
    float a_march = 1.0 - clear;

    // the closing at the draw distance, as tall to the eye as the bank is from 1 km
    float a_close;
    float close_shade = 0.325;
    if (sky)
    {
        vec3 p = fs_front_cam + dir * dd;
        if (dir.z < 0.0)
        {
            p.z = fs_front_cam.z + dir.z * dd / -ray.z; // the water stops at a plane: at its height there, so the halves meet
        }
        float top_p = top * min(dd / 1000.0, 1.0) * min(ragged(pattern(p.xy)) * tear, 1.3);
        a_close = smoothstep(16.0, 128.0, sea(p.xy)) * under(p.z, top_p);
        close_shade += 0.35 * clamp(p.z / top_p, 0.0, 1.0);
    }
    else
    {
        a_close = smoothstep(0.6, 0.95, dist / dd) * smoothstep(16.0, 128.0, sea_end);
    }

    float a_bank = (1.0 - (1.0 - a_march) * (1.0 - a_close)) * open_end;
    float up = 0.0;
    vec2 cloud = vec2(1.0, 0.0);
    if (fs_front.y > 0.0)
    {
        cloud = storm_cloud(dir, top, finest, up);
        // fuller than the calm bank up to the clouds' edge, and nothing over it
        float body = 1.0 - (1.0 - a_bank) * (1.0 - a_bank) * (1.0 - a_bank);
        a_bank = mix(a_bank, body * cloud.x, fs_front.y);
    }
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
    shade = (shade + close_shade * clear * a_close) / max(a_march + clear * a_close, 1.0e-4);

    shade += 1.1 * relief;

    vec3 ambient = srgb_to_linear(amblit) * 0.25; // so a night's bank is not blacker than its sky
    vec3 pale = mix(horizon, vec3(grey), 0.35);
    // the clouds, the rain under them and the mist share one grey, or a band shows along the horizon
    vec3 storm_grey = mix(horizon, vec3(grey), 0.8) * vec3(0.95, 0.98, 1.05);
    vec3 storm = storm_grey * max(cloud.y, 0.02);
    // At the horizon the calm bank has the mist's colour, or a line shows between them; not from above, where no mist is.
    vec3 calm = mix(pale * 0.95, pale * mix(0.66, 1.04, shade), mix(1.0, smoothstep(0.0, 0.08, abs(dir.z)), fs_front_mist));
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
