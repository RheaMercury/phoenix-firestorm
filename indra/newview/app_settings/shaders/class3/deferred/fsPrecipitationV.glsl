// Weather: rain and snow, one quad per drop, drawn instanced by fsprecipitation.cpp with no per
// drop data. Each instance hashes to a fixed spot in a box of fs_box metres tiled over the world;
// the copy of the tile around the camera is drawn, so drops stay put in the world (parallax) as
// the camera moves. A drop falls at its own speed and is carried by the wind's drift.
//
// The cheap culls (box faces, lens, frustum, too faint) come first; the shelter walk
// (fs_sheltered_slanted, fsShelterF.glsl, 50 to 80 texel reads) runs only for drops that pass
// them, here rather than per pixel. A culled or sheltered drop collapses outside the clip volume.

/*[EXTRA_CODE_HERE]*/

in vec3 position;   // quad corner: x across, y along the streak, each -1 or 1

out vec2 vary_quad;     // the corner, interpolated
out vec3 vary_pos;      // view space
out float vary_alpha;   // opacity at the drop's core
out float vary_pixels;  // snow: the flake's width on screen, pixels (0 for rain and splashes)
out float vary_hash;    // snow: the flake's own random number in [0, 1), its crystal's turn

uniform mat4 fs_view_rot;       // world axes -> view space, rotation only
uniform mat4 fs_proj;           // view space -> clip space, as rasterised
uniform vec3 fs_cam_agent;      // the camera, agent space (the shelter map's space)
uniform vec3 fs_box;            // the tile, metres (44 x 44 x 30)
uniform vec3 fs_origin;         // (drift - camera + box / 2) modulo the box, world fixed (fsprecipitation.cpp)
uniform float fs_time_frac;     // wind clock in [0, 1) of CYCLE
uniform vec2 fs_wind_vel;       // m/s, region axes
uniform vec2 fs_wind_dir;       // unit, where the wind blows to; zero when calm
uniform float fs_slope;         // fsweather::windSlope
uniform int fs_snow;            // 0 rain, 1 snow
uniform float fs_pixel;         // a pixel's size in metres at 1 m depth
uniform int fs_splash;          // 1: draw splash droplets instead of drops
uniform vec2 fs_splash_origin;  // (-camera + square / 2) modulo the square, world fixed (fsprecipitation.cpp)
uniform float fs_amount;        // 0..1
uniform float fs_flake_size;    // snow only: flake size times the default, 0.5..3 (FSWeatherFlakeSize)

float fs_sheltered_slanted(vec3 pos, vec2 wind_dir, float slope, bool snow);
float fs_foliage_through(vec2 xy);
float fs_shelter_texel_foliage_height(ivec2 t);
vec2 fs_shelter_uv(vec2 xy);
uniform sampler2D fs_shelter_map;
float fs_surface_height(vec2 xy);

const float SPLASH_BOX = 36.0;      // metres, SPLASH_BOX in fsprecipitation.cpp
const float SPLASH_REACH = 20.0;    // metres from the camera, horizontally
const float SPLASH_LIFE = 0.28;     // seconds a droplet flies
const float SPLASH_G = 9.8;

const float CYCLE = 600.0;          // seconds, FS_PRECIP_CYCLE in fsprecipitation.cpp
const float TWO_PI = 6.2831853;
const float STREAK_TIME = 0.05;     // a streak is as long as the drop moves in this time
const float LENS_FADE = 0.35;       // metres from the lens
const float MIN_PIXELS = 1.3;       // never thinner; fainter instead
const float FACE_FADE_XY = 4.0;     // metres in from the box's sides
const float FACE_FADE_Z = 3.0;      // metres in from its top and bottom

// Integer hash (pcg3d, Jarzynski and Olano 2020), as fsDustMotesV.glsl
uvec3 pcg3d(uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

vec3 unorm3(uvec3 h)
{
    return vec3(h >> 8u) * (1.0 / 16777216.0);
}

void cull()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // every corner here: zero area, outside the clip volume
    vary_quad = vec2(0.0);
    vary_pos = vec3(0.0);
    vary_alpha = 0.0;
    vary_pixels = 0.0;
    vary_hash = 0.0;
}

// Splashes (fs_splash 1): instance = spot * 6 + droplet. A spot is a world fixed point in a 36 m
// square around the camera that re-lands every 0.6 to 1.2 s (a whole number of times per CYCLE, so
// the wrap is seamless). At landing it throws 6 droplets on ballistic arcs, up to 0.15 m high, that
// live 0.28 s. Spots land on the map's topmost surface (fs_surface_height), so on roofs, never
// under them; none where the map has no surface or beyond 20 m from the camera.
void splash()
{
    uint id = uint(gl_InstanceID);
    uint spot = id / 6u;
    uint k = id - spot * 6u;
    vec3 rs = unorm3(pcg3d(uvec3(spot, 0x5bu, 0x77a1u)));   // xy in the square, z period
    float phase = unorm3(pcg3d(uvec3(spot, 0x6cu, 0x91d3u))).x;
    float n = max(1.0, floor(CYCLE / mix(0.6, 1.2, rs.z) + 0.5));
    float age = fract(n * fs_time_frac + phase) * (CYCLE / n); // since this spot's last landing
    vec2 rel_xy = mod(rs.xy * SPLASH_BOX + fs_splash_origin, SPLASH_BOX) - 0.5 * SPLASH_BOX;
    if (age >= SPLASH_LIFE || dot(rel_xy, rel_xy) > SPLASH_REACH * SPLASH_REACH)
    {
        cull();
        return;
    }
    float ground = fs_surface_height(fs_cam_agent.xy + rel_xy);
    if (ground < -1.0e8)
    {
        cull();
        return;
    }

    vec3 rk = unorm3(pcg3d(uvec3(spot, k, 0x3d5u)));
    float a = TWO_PI * rk.x;
    float vy = sqrt(2.0 * SPLASH_G * 0.15 * mix(0.25, 1.0, rk.z)); // peak 0.04 to 0.15 m
    float up = max(vy * age - 0.5 * SPLASH_G * age * age, 0.0);
    vec3 rel = vec3(rel_xy + mix(0.3, 0.8, rk.y) * age * vec2(cos(a), sin(a)), ground + 0.01 + up - fs_cam_agent.z);

    vec3 c = mat3(fs_view_rot) * rel;
    float depth = -c.z;
    float dist = length(c);
    float size = 0.003;
    float width = max(size, MIN_PIXELS * fs_pixel * max(depth, 0.05));
    float alpha = (1.0 - age / SPLASH_LIFE) * smoothstep(0.05, LENS_FADE, dist) * (size / width) * 0.6;

    float tx = 1.0 / fs_proj[0][0];
    float ty = 1.0 / fs_proj[1][1];
    if (alpha < 1.0e-3 || depth < -width ||
        abs(c.x) - depth * tx > width * sqrt(1.0 + tx * tx) ||
        abs(c.y) - depth * ty > width * sqrt(1.0 + ty * ty))
    {
        cull();
        return;
    }

    vec3 corner = c + vec3(position.xy * (0.75 * width), 0.0); // camera facing, soft edged
    vary_quad = position.xy;
    vary_pos = corner;
    vary_alpha = alpha;
    vary_pixels = 0.0;
    vary_hash = 0.0;
    gl_Position = fs_proj * vec4(corner, 1.0);
}

void main()
{
    if (fs_splash != 0)
    {
        splash();
        return;
    }
    bool snow = fs_snow != 0;
    uvec3 h1 = pcg3d(uvec3(uint(gl_InstanceID), snow ? 0x51u : 0xa3u, 0x2c1bu));
    uvec3 h2 = pcg3d(h1);
    uvec3 h3 = pcg3d(h2);
    vec3 r1 = unorm3(h1);
    vec3 r2 = unorm3(h2);
    vec3 r3 = unorm3(h3);

    float size;     // metres
    float speed;    // fall, m/s
    vec2 flutter = vec2(0.0);
    // Heavy snow: flakes grow from amount 0.3 to 2.2 times their size at 1, a blizzard's large flakes
    float heavy = snow ? clamp((fs_amount - 0.3) / 0.7, 0.0, 1.0) : 0.0;
    if (snow)
    {
        size = mix(0.004, 0.015, r2.x) * (1.0 + 1.2 * heavy) * fs_flake_size;
        speed = mix(0.5, 1.5, r2.y);
        // a small circle, a whole number of turns per cycle
        float radius = mix(0.04, 0.3, r2.z);
        float turns = max(1.0, floor(CYCLE / mix(1.0, 3.0, r3.x) + 0.5));
        float a = TWO_PI * fract(turns * fs_time_frac + r3.y);
        flutter = radius * vec2(cos(a), sin(a));
    }
    else
    {
        float d_mm = 1.0 + 5.0 * r2.x * r2.x * r2.x;          // 1 to 6 mm, small ones far more common
        speed = max(0.0, 9.65 - 10.3 * exp(-0.6 * d_mm));   // fsweather::rainFallSpeed
        size = d_mm * 0.001;
    }

    // Falls a whole number of box heights per cycle (speed rounded to 0.05 m/s), so the cycle's
    // wrap is seamless and the fall is a small number at any time
    float h = fs_box.z;
    float falls = max(1.0, floor(speed * CYCLE / h + 0.5));
    speed = falls * h / CYCLE;
    float fallen = fract(falls * fs_time_frac) * h;

    // From the camera, world axes, inside the tile around it
    vec3 rel = mod(r1 * fs_box + fs_origin + vec3(flutter, -fallen), fs_box) - 0.5 * fs_box;
    vec3 edge = 0.5 * fs_box - abs(rel);
    float fade = smoothstep(0.0, FACE_FADE_XY, min(edge.x, edge.y)) * smoothstep(0.0, FACE_FADE_Z, edge.z);

    vec3 vel = vec3(fs_wind_vel, -speed);
    float half_len = snow ? 0.0 : 0.5 * length(vel) * STREAK_TIME;

    vec3 c = mat3(fs_view_rot) * rel;
    float depth = -c.z;
    float dist = length(c);
    // Heavy snow's flakes within a few metres of the lens are out of focus: up to twice as large and
    // as much fainter, so they read as soft blobs (before the pixel floor, which still applies)
    float blur = 1.0 + heavy * (1.0 - smoothstep(0.5, 4.0, dist));
    size *= blur;
    float width = max(size, MIN_PIXELS * fs_pixel * max(depth, 0.05));
    float extent = half_len + width;

    // Flakes larger than the default fade out further from the lens, so near ones never fill the screen
    float lens = snow ? max(1.0, fs_flake_size) : 1.0;
    float alpha = fade * smoothstep(0.05 * lens, LENS_FADE * lens, dist) * (size / width) / blur;

    float tx = 1.0 / fs_proj[0][0];
    float ty = 1.0 / fs_proj[1][1];
    if (alpha < 1.0e-3 || depth < -extent ||
        abs(c.x) - depth * tx > extent * sqrt(1.0 + tx * tx) ||
        abs(c.y) - depth * ty > extent * sqrt(1.0 + ty * ty))
    {
        cull();
        return;
    }

    if (fs_sheltered_slanted(fs_cam_agent + rel, fs_wind_dir, fs_slope, snow) > 0.5)
    {
        cull();
        return;
    }
    // under foliage, which is porous (fsShelterCombineF.glsl), only the share it lets through falls: each drop keeps
    // or loses its place by its own hash, so the thinning holds still from frame to frame
    vec3 drop = fs_cam_agent + rel;
    vec2 fs_tex = fs_shelter_uv(drop.xy) * vec2(textureSize(fs_shelter_map, 0));
    if (fs_shelter_texel_foliage_height(ivec2(floor(fs_tex))) > drop.z)
    {
        uvec3 hk = pcg3d(uvec3(uint(gl_InstanceID), 0x7f4au, snow ? 0x13u : 0x29u));
        if (float(hk.x >> 8u) * (1.0 / 16777216.0) >= fs_foliage_through(drop.xy))
        {
            cull();
            return;
        }
    }

    vec3 corner;
    if (snow)
    {
        // a camera facing square 1.5 times the flake, for the soft edge
        corner = c + vec3(position.xy * (0.75 * width), 0.0);
        alpha *= 0.9;
    }
    else
    {
        // along the velocity, turned about it to face the camera
        vec3 axis = mat3(fs_view_rot) * normalize(vel);
        vec3 side = cross(axis, c);
        float side_len = length(side);
        side = side_len > 1.0e-5 * dist ? side / side_len : normalize(cross(axis, vec3(1.0, 0.0, 0.0)));
        corner = c + axis * (half_len * position.y) + side * (0.5 * width * position.x);
        alpha *= 0.35;
    }

    vary_quad = position.xy;
    vary_pos = corner;
    vary_alpha = alpha;
    vary_pixels = snow ? width / (fs_pixel * max(depth, 0.05) * blur) : 0.0; // out-of-focus flakes stay soft
    vary_hash = r3.z;
    gl_Position = fs_proj * vec4(corner, 1.0);
}
