// Weather: deep snow, the grid's G-buffer write (fsdeepsnow.cpp, fsDeepSnowV.glsl): an opaque surface of plain snow,
// its mesh normal as the normal, flagged with the deep snow mark. Each pixel is written as the surface it covers writes
// itself, PBR or legacy: that surface's G-buffer flag, from a copy taken before the draw, read where the surface point
// under the pixel shows on screen (not at the pixel itself, which shows whatever lies behind the layer: an avatar's
// legs, a wall). Avatar skin, foliage and anything that is no plain surface count as neither; then the pixel's own
// flag, then the region's terrain decides.
// The layer ends per pixel where the edge field (fsDeepSnowNodeF.glsl) falls below 0, a smooth world-fixed curve; where
// the snow memory's level x the foliage falls to 0.65 (the facing's end is in the field); where something stands above it on
// the roof map (an overhang over a lowered triangle, as the flat cover ends under it) and where the rim and map fade
// reach 0.
// The snow pass gives it the snow's detail (fsSnowCoverF.glsl fs_snow_layer).

/*[EXTRA_CODE_HERE]*/

out vec4 frag_data[4];

in vec3 vary_normal;
in vec4 vary_below;               // the clip position of the surface under this pixel
in vec2 vary_xy;                  // agent xy
in float vary_top;                // the layer's top (agent z)
in float vary_slope;              // the nodes' slope (dz per m)

uniform vec3 fs_deep_cam;         // the camera (agent space), fsDeepSnowV.glsl
uniform vec4 fs_deep_grid;        // xy: the centre (agent space), z: the reach (m), w: N, the cells per side
uniform vec4 fs_deep_maps;        // the square inside the roof map and the snow memory: xy min, xy max (agent space)
// fsShelterF.glsl (FSShelterMap::bindUniforms)
uniform sampler2D fs_shelter_map;
uniform mat4 fs_shelter_mat;
uniform vec2 fs_shelter_range;
float fs_shelter_texel_height(ivec2 t);
vec2 fs_shelter_uv(vec2 xy);

uniform float fs_deep_pbr;        // 1: the region's terrain is PBR (pbrterrainF.glsl), 0: legacy (terrainF.glsl)
uniform sampler2D fs_deep_below;  // the G-buffer's normal target as it was before the draw: a, the flag below
uniform float fs_deep_below_on;   // 1 when fs_deep_below holds this frame's copy
uniform sampler2D fs_deep_edge;   // the edge field (fsDeepSnowNodeF.glsl pass 1): r the distance (m) to the layer's end

// globalF.glsl
vec4 encodeNormal(vec3 n, float env, float gbuffer_flag);
vec4 encodeNormalGeo(vec3 n, vec3 geometric_normal, float gbuffer_flag);
vec4 packORM(vec3 orm);
// fsDeepSnowUtilF.glsl
float fs_deep_snow_flag(bool pbr);
float fs_deep_level(vec2 xy);
float fs_foliage_through(vec2 xy);
bool fs_deep_covers(float eff_level);
bool fs_deep_stands(float h, float top, float slope, float texel);
vec2 fs_deep_rim_uv(vec2 centre, vec2 xy);
float fs_deep_fade(vec2 uv, float dist_to_map_edge);

// The mean of fs_snow_color_rough.png: its colour times FS_SNOW_ALBEDO (0.972, softenLightF.glsl), linear and sRGB, as
// soften's cover scales it, and its perceptual roughness
const vec3 FS_DEEP_SNOW_BASE = vec3(0.784, 0.794, 0.804);
const vec3 FS_DEEP_SNOW_BASE_SRGB = vec3(0.898, 0.903, 0.908);
const float FS_DEEP_SNOW_ROUGH = 0.715;

// 1: a plain PBR surface's flag, 0: a plain legacy one, -1: neither (avatar skin, foliage, sky, no copy)
int fs_deep_below_type(vec2 pixel)
{
    ivec2 size = textureSize(fs_deep_below, 0);
    if (any(lessThan(pixel, vec2(0.0))) || any(greaterThanEqual(pixel, vec2(size))))
    {
        return -1;
    }
    float f = texelFetch(fs_deep_below, ivec2(pixel), 0).a;
    return abs(f - GBUFFER_FLAG_HAS_PBR) < 0.02 ? 1 : (abs(f - GBUFFER_FLAG_HAS_ATMOS) < 0.02 ? 0 : -1);
}

// Whether something stands above the layer's top at xy: the share of the four nearest roof map texels that do
// (fs_deep_stands), weighted bilinearly as fs_rain_on_top weighs them for the rain, past one half
bool fs_deep_under(vec2 xy, float top, float slope)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return false;
    }
    vec2 size = vec2(textureSize(fs_shelter_map, 0));
    vec2 st = fs_shelter_uv(xy) * size - 0.5;
    vec2 base = floor(st);
    vec2 f = st - base;
    ivec2 b = ivec2(base);
    float texel = 2.0 / (abs(fs_shelter_mat[0][0]) * size.x);
    float e00 = fs_deep_stands(fs_shelter_texel_height(b), top, slope, texel) ? 1.0 : 0.0;
    float e10 = fs_deep_stands(fs_shelter_texel_height(b + ivec2(1, 0)), top, slope, texel) ? 1.0 : 0.0;
    float e01 = fs_deep_stands(fs_shelter_texel_height(b + ivec2(0, 1)), top, slope, texel) ? 1.0 : 0.0;
    float e11 = fs_deep_stands(fs_shelter_texel_height(b + ivec2(1, 1)), top, slope, texel) ? 1.0 : 0.0;
    return mix(mix(e00, e10, f.x), mix(e01, e11, f.x), f.y) > 0.5;
}

void main()
{
    // the layer ends on the edge field's 0 contour, read bilinearly as the node pass reads it: a smooth curve, not the
    // roof map's texels or the grid's triangles
    if (textureLod(fs_deep_edge, fs_shelter_uv(vary_xy), 0.0).r < 0.0)
    {
        discard;
    }
    // and where the flat cover's own level (the same memory, the same filtering) falls to 0.65, per pixel,
    // not on the grid's triangles. Not times the facing: interpolated across a crease, its 0.65 crossing sat mid
    // triangle wherever the lattice fell and the lip moved with the avatar; the facing's end is in the edge field.
    if (!fs_deep_covers(fs_deep_level(vary_xy) * fs_foliage_through(vary_xy)))
    {
        discard;
    }
    // where the rim or the maps' fade has brought it to the lift, it ends (the straight edge of its square)
    vec2 edge_d = min(vary_xy - fs_deep_maps.xy, fs_deep_maps.zw - vary_xy);
    if (fs_deep_fade(fs_deep_rim_uv(fs_deep_grid.xy, vary_xy), min(edge_d.x, edge_d.y)) <= 0.0)
    {
        discard;
    }
    // under an overhang (a chair's seat, a table) or beside a kerb's top: where the flat cover counts the floor as
    // sheltered, the layer ends too
    if (fs_deep_under(vary_xy, vary_top, vary_slope))
    {
        discard;
    }
    // a camera down in the snow (a low shot at the boots) sees the layer's top from below, a grey slab across the
    // picture: the snow it stands in is not drawn. From further below (a glass floor) the underside stays.
    if (!gl_FrontFacing && vary_top - fs_deep_cam.z < 0.35)
    {
        discard;
    }
    // seen from below (a glass floor), it faces down; a back face seen from above is a steep wall turned away, which
    // keeps its normal: flipped it points down and goes black
    vec3 n = normalize(vary_normal) * (gl_FrontFacing || fs_deep_cam.z > vary_top ? 1.0 : -1.0);
    bool pbr = fs_deep_pbr > 0.5;
    if (fs_deep_below_on > 0.5)
    {
        // the copy has the G-buffer's size, so its pixels are gl_FragCoord's
        int type = vary_below.w > 0.0 ? fs_deep_below_type((vary_below.xy / vary_below.w * 0.5 + 0.5) * vec2(textureSize(fs_deep_below, 0)))
                                      : -1;
        type = type < 0 ? fs_deep_below_type(gl_FragCoord.xy) : type;
        pbr = type < 0 ? pbr : type == 1;
    }
    if (pbr) // as pbrterrainF.glsl: linear colour, ORM, the mesh normal as the geometric one
    {
        frag_data[0] = vec4(FS_DEEP_SNOW_BASE, 0.0);
        frag_data[1] = packORM(vec3(1.0, FS_DEEP_SNOW_ROUGH, 0.0)); // occlusion, roughness, metal
        frag_data[2] = encodeNormalGeo(n, n, fs_deep_snow_flag(true));
    }
    else // as terrainF.glsl: sRGB colour (alpha 0: lit, not fullbright), no specular, no environment reflection
    {
        frag_data[0] = vec4(FS_DEEP_SNOW_BASE_SRGB, 0.0);
        frag_data[1] = vec4(0.0, 0.0, 0.0, -1.0);
        frag_data[2] = encodeNormal(n, 0.0, fs_deep_snow_flag(false));
    }
#if defined(HAS_EMISSIVE)
    frag_data[3] = vec4(0.0);
#endif
}
