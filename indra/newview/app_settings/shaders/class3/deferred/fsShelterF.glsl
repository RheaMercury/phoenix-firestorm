// Weather: sampling helpers for the overhead shelter map (FSShelterMap, fsshelter.h, which binds
// the three uniforms below). Plain functions of agent space positions, so the file links into
// either stage: the precipitation program takes it as a vertex object, so the shelter walk runs
// once per drop instead of per pixel (fsPrecipitationV.glsl), and the sun light program as a
// fragment object for the wet ground (softenLightF.glsl). Nothing here is stage specific (no
// derivatives, no implicit lod), so keep it that way.

/*[EXTRA_CODE_HERE]*/

uniform sampler2D fs_shelter_map;   // r: the solid surfaces' depth, 0 at the map's top, 1 for nothing; g: the foliage's top
                                    // over them (1: none); b: the foliage over a place, 0..1, blurred (fsShelterCombineF.glsl)
uniform mat4 fs_shelter_mat;        // agent space -> map clip space (orthographic, looking down)
uniform vec2 fs_shelter_range;      // x: z of the map's top (agent space), y: its depth in metres; (0, 0): no map

// Shared with fsweather::shelteredSlanted (indra/newview/fsweathermath.cpp), which is the CPU twin
// of fs_sheltered_slanted and is unit tested. Keep both in step:
//   no surface        -1e9
//   bias              0.05 m (a surface counts when higher than the point or path + bias)
//   slope cap         rain 2.75, snow 5.5 (horizontal metres per metre of fall)
//   covered           a surface above the point (bias included): sheltered, whatever the wind (the map
//                     holds only the topmost surface: a doorway and a wall under the eave look the same)
//   calm              slope < 1e-4: only the column above the point counts
//   reach upwind      rain 8 m, snow 12 m, the last sample clamped to the reach
//   step              max(texel, 0.05 m), one map texel (80 m / 512 = 0.156 m)
//   first sample      one step upwind
//   path height       z + min(d / slope, 12 m)
//   heights           nearest texel, floor((xy - map origin) / texel), nothing outside the map
const float FS_SHELTER_NONE = -1.0e9;
const float FS_SHELTER_BIAS = 0.05;

// Height of the topmost surface in a map texel, or FS_SHELTER_NONE
float fs_shelter_texel_height(ivec2 t)
{
    ivec2 size = textureSize(fs_shelter_map, 0);
    if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, size)))
    {
        return FS_SHELTER_NONE;
    }
    float d = texelFetch(fs_shelter_map, t, 0).r;
    if (d >= 1.0)
    {
        return FS_SHELTER_NONE;
    }
    return fs_shelter_range.x - d * fs_shelter_range.y;
}

// <FS:Trish> Weather: lying snow. Both heights of a map texel in one fetch, x the topmost surface's
// (fs_shelter_texel_height), y the foliage's top (fs_shelter_texel_foliage_height), each FS_SHELTER_NONE as those
vec2 fs_shelter_texel_heights(ivec2 t)
{
    ivec2 size = textureSize(fs_shelter_map, 0);
    if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, size)))
    {
        return vec2(FS_SHELTER_NONE);
    }
    vec2 d = texelFetch(fs_shelter_map, t, 0).rg;
    return vec2(d.x >= 1.0 ? FS_SHELTER_NONE : fs_shelter_range.x - d.x * fs_shelter_range.y,
                d.y >= 1.0 ? FS_SHELTER_NONE : fs_shelter_range.x - d.y * fs_shelter_range.y);
}
// </FS:Trish>

// Map texture coordinates of an agent space xy (the projection is orthographic, z plays no part)
vec2 fs_shelter_uv(vec2 xy)
{
    vec4 c = fs_shelter_mat * vec4(xy, 0.0, 1.0);
    return c.xy * 0.5 + 0.5;
}

// Height of the foliage's top over a map texel's solid surface, or FS_SHELTER_NONE (fsShelterCombineF.glsl)
float fs_shelter_texel_foliage_height(ivec2 t)
{
    ivec2 size = textureSize(fs_shelter_map, 0);
    if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, size)))
    {
        return FS_SHELTER_NONE;
    }
    float d = texelFetch(fs_shelter_map, t, 0).g;
    if (d >= 1.0)
    {
        return FS_SHELTER_NONE;
    }
    return fs_shelter_range.x - d * fs_shelter_range.y;
}

// Foliage is porous, not a roof: of the rain and snow that fall on a place, the share its foliage lets through, 1 in
// the open, 1 - FS_FOLIAGE_HOLD under a whole canopy; smooth (the map's blurred cover, bilinear), so a tree thins what
// lies under it, most under its middle, without a stencil of its leaves. 1 outside the map or with none.
const float FS_FOLIAGE_HOLD = 0.8;
float fs_foliage_through(vec2 xy)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 1.0;
    }
    vec2 size = vec2(textureSize(fs_shelter_map, 0));
    vec2 st = fs_shelter_uv(xy) * size - 0.5;
    if (any(lessThan(st, vec2(-0.5))) || any(greaterThan(st, size - 0.5)))
    {
        return 1.0;
    }
    vec2 base = floor(st);
    vec2 f = st - base;
    ivec2 b0 = clamp(ivec2(base), ivec2(0), ivec2(size) - 1);
    ivec2 b1 = clamp(ivec2(base) + 1, ivec2(0), ivec2(size) - 1);
    float c = mix(mix(texelFetch(fs_shelter_map, b0, 0).b, texelFetch(fs_shelter_map, ivec2(b1.x, b0.y), 0).b, f.x),
                  mix(texelFetch(fs_shelter_map, ivec2(b0.x, b1.y), 0).b, texelFetch(fs_shelter_map, b1, 0).b, f.x), f.y);
    return 1.0 - FS_FOLIAGE_HOLD * clamp(c, 0.0, 1.0);
}

// Height of the topmost surface over xy, or -1e9 for none (or no map)
float fs_surface_height(vec2 xy)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return FS_SHELTER_NONE;
    }
    vec2 size = vec2(textureSize(fs_shelter_map, 0));
    return fs_shelter_texel_height(ivec2(floor(fs_shelter_uv(xy) * size)));
}

// 0 in the open, 1 under cover: the four nearest texels, weighted bilinearly. 0 outside the map.
float fs_sheltered(vec3 pos_agent)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 0.0;
    }
    vec2 uv = fs_shelter_uv(pos_agent.xy);
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
    {
        return 0.0;
    }
    vec2 st = uv * vec2(textureSize(fs_shelter_map, 0)) - 0.5;
    vec2 base = floor(st);
    vec2 f = st - base;
    ivec2 b = ivec2(base);
    float z = pos_agent.z + FS_SHELTER_BIAS;
    float c00 = fs_shelter_texel_height(b) > z ? 1.0 : 0.0;
    float c10 = fs_shelter_texel_height(b + ivec2(1, 0)) > z ? 1.0 : 0.0;
    float c01 = fs_shelter_texel_height(b + ivec2(0, 1)) > z ? 1.0 : 0.0;
    float c11 = fs_shelter_texel_height(b + ivec2(1, 1)) > z ? 1.0 : 0.0;
    return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
}

// 1 where something upwind blocks a drop falling at a slant to pos, else 0. wind_dir is where the
// wind blows to (unit, or zero when calm), slope the horizontal travel per metre of fall
// (fsweather::windSlope). Mirrors fsweather::shelteredSlanted line for line (constants above).
float fs_sheltered_slanted(vec3 pos, vec2 wind_dir, float slope, bool snow)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 0.0; // no map: open
    }
    float reach = snow ? 12.0 : 8.0;
    float z0 = pos.z;
    vec2 xy = pos.xy;
    slope = min(max(slope, 0.0), snow ? 5.5 : 2.75);

    if (fs_surface_height(xy) > z0 + FS_SHELTER_BIAS)
    {
        return 1.0; // covered: a wall under the eave looks like a doorway in the map
    }
    if (slope < 1.0e-4)
    {
        return 0.0; // calm and open
    }

    // The walk is dense, so a thin wall between two samples still blocks.
    float texel = 2.0 / (abs(fs_shelter_mat[0][0]) * float(textureSize(fs_shelter_map, 0).x));
    float stride = max(texel, 0.05);
    for (float d = stride; d < reach + stride * 0.5; d += stride)
    {
        float dd = min(d, reach);
        float path_z = z0 + min(dd / slope, 12.0);
        if (fs_surface_height(xy - wind_dir * dd) > path_z + FS_SHELTER_BIAS)
        {
            return 1.0;
        }
    }
    return 0.0;
}

// <FS:Trish> Weather: lying snow
// How high the slanted snow passes over xy: along the same upwind march as fs_sheltered_slanted,
// the highest of (surface at the sample - its distance / slope), never below xy's own surface, so
// the result minus the surface is how deep xy sits in a lee. FS_SHELTER_NONE when xy has no
// surface (or there is no map). reach is 12 m for snow, 8 m for rain, and picks the slope cap.
// GLSL twin of fsweather::reachedHeight (indra/newview/fsweathermath.cpp), which is unit tested;
// keep both in step (constants above).
float fs_reached_height(vec2 xy, vec2 wind_dir, float slope, float reach)
{
    float own = fs_surface_height(xy);
    if (own < FS_SHELTER_NONE * 0.5)
    {
        return own; // no surface here: nothing lies on it
    }
    slope = min(max(slope, 0.0), reach > 8.0 ? 5.5 : 2.75);
    if (slope < 1.0e-4)
    {
        return own; // calm: the snow falls straight, no lee
    }
    float texel = 2.0 / (abs(fs_shelter_mat[0][0]) * float(textureSize(fs_shelter_map, 0).x));
    float stride = max(texel, 0.05);
    float best = own;
    for (float d = stride; d < reach + stride * 0.5; d += stride)
    {
        float dd = min(d, reach);
        float h = fs_surface_height(xy - wind_dir * dd);
        if (h > FS_SHELTER_NONE * 0.5)
        {
            best = max(best, h - min(dd / slope, 12.0));
        }
    }
    return best;
}
// </FS:Trish>

// Rain on the ground. A surface is exposed when it is the topmost one the map sees at its xy: within
// 0.3 m below to 0.15 m above the map's surface height, so roofs keep what is under them dry and
// avatars and moving objects, which the map leaves out, stand above the band. The four nearest
// texels weighted bilinearly give a soft edge one texel wide. The top of the band widens by the
// height a slope climbs over a texel and a half, the farthest a tap's centre is from the point,
// so steep exposed ground doesn't break up into dry texels; by at most 0.15 m.
const float FS_RAIN_BAND_BELOW = 0.3;
const float FS_RAIN_BAND_ABOVE = 0.15;
const float FS_RAIN_EDGE_BLEND = 8.0; // metres at the map's edge over which beyond-the-map takes over

// 1 where the point lies beyond the map (or there is no map), 0 inside it, blending over its last 8 m
float fs_rain_beyond(vec3 pos_agent)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 1.0;
    }
    vec2 uv = fs_shelter_uv(pos_agent.xy);
    float side = 2.0 / abs(fs_shelter_mat[0][0]); // the map's side in metres (orthographic, axis aligned)
    vec2 edge = min(uv, 1.0 - uv) * side;          // metres to the nearer edge per axis, negative outside
    return 1.0 - smoothstep(0.0, FS_RAIN_EDGE_BLEND, min(edge.x, edge.y));
}

float fs_rain_in_band(ivec2 t, float z, float above)
{
    float d = z - fs_shelter_texel_height(t); // FS_SHELTER_NONE: far above the band
    return (d >= -FS_RAIN_BAND_BELOW && d <= above) ? 1.0 : 0.0;
}

// the same band about the foliage's top: the leaves on top of a canopy take the rain and snow as a roof would
float fs_rain_in_foliage_band(ivec2 t, float z, float above)
{
    float d = z - fs_shelter_texel_foliage_height(t);
    return (d >= -FS_RAIN_BAND_BELOW && d <= above) ? 1.0 : 0.0;
}

// How much of a surface is the topmost one the map sees (the band above), 0..1: 1 beyond the map,
// 0 with no map. geo_normal: the geometric normal in agent space, unit length, facing up (z > 0).
// band_above: the top of the band on flat ground, FS_RAIN_BAND_ABOVE for the rain; the lying snow
// takes a narrower one, so a seated avatar's lap stays above it (fsSnowCoverF.glsl fs_snow_layer).
float fs_rain_on_top(vec3 pos_agent, vec3 geo_normal, float band_above)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 0.0; // no map: dry (backstop to the C++ gate)
    }
    float beyond = fs_rain_beyond(pos_agent);
    if (beyond >= 1.0)
    {
        return 1.0; // up-facing surfaces count as exposed, no texel to read
    }

    vec2 size = vec2(textureSize(fs_shelter_map, 0));
    vec2 st = fs_shelter_uv(pos_agent.xy) * size - 0.5;
    vec2 base = floor(st);
    vec2 f = st - base;
    ivec2 b = ivec2(base);
    float texel = 2.0 / (abs(fs_shelter_mat[0][0]) * size.x);
    float slope = sqrt(max(1.0 - geo_normal.z * geo_normal.z, 0.0)) / geo_normal.z; // > 0.3 past facing
    float above = band_above + min(slope * texel * 1.5, 0.15); // capped: tilted avatar and vehicle surfaces stay above it
    float z = pos_agent.z;
    float e00 = fs_rain_in_band(b, z, above);
    float e10 = fs_rain_in_band(b + ivec2(1, 0), z, above);
    float e01 = fs_rain_in_band(b + ivec2(0, 1), z, above);
    float e11 = fs_rain_in_band(b + ivec2(1, 1), z, above);
    float on_top = mix(mix(e00, e10, f.x), mix(e01, e11, f.x), f.y);
    // under foliage the solid surface is on top, thinned by what the foliage holds; the foliage's own top in full
    float l00 = fs_rain_in_foliage_band(b, z, above);
    float l10 = fs_rain_in_foliage_band(b + ivec2(1, 0), z, above);
    float l01 = fs_rain_in_foliage_band(b + ivec2(0, 1), z, above);
    float l11 = fs_rain_in_foliage_band(b + ivec2(1, 1), z, above);
    float leaves = mix(mix(l00, l10, f.x), mix(l01, l11, f.x), f.y);
    on_top = max(on_top * fs_foliage_through(pos_agent.xy), leaves);
    return mix(on_top, 1.0, beyond);
}

// How much rain reaches a surface, 0..1: exposed on the map (or beyond it) times facing up.
// geo_normal: the geometric normal in agent space, unit length.
float fs_rain_exposed(vec3 pos_agent, vec3 geo_normal)
{
    float facing = smoothstep(0.3, 0.6, geo_normal.z); // the top of a wall stays dry
    if (facing <= 0.0)
    {
        return 0.0;
    }
    return facing * fs_rain_on_top(pos_agent, geo_normal, FS_RAIN_BAND_ABOVE);
}
