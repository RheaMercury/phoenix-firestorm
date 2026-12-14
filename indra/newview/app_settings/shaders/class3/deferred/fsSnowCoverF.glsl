// Weather: lying snow, the cover itself (fs_snow_layer) and the surface it lies on (fs_snow_surface). The snow pass
// (fsSnowPassF.glsl, fssnowpass.cpp) works the cover out once per pixel before the lighting: the snow's own material
// for the sun light pass (softenLightF.glsl fs_snow_mix, over its wet material) and the covered G-buffer the local
// light passes (point, multi point, spot, batched spot, clustered) read, so a light shining on snow lights the same
// covered material the sun does: no step where the cover meets the deep layer, no bare floor pattern under a lamp.
// pipeline_bindshaders.cpp fs_bind_rain_ground binds the maps for the pass; soften still takes fs_snow_surface for the rain.

/*[EXTRA_CODE_HERE]*/

uniform mat4 fs_rain_inv_view;  // eye space to agent space
uniform vec2 fs_rain_offset;    // the agent region's global origin modulo FS_RAIN_PERIOD (768 m)
vec4 getPositionWithDepth(vec2 pos_screen, float depth); // deferredUtil.glsl
vec3 srgb_to_linear(vec3 cs);
vec3 linear_to_srgb(vec3 cl);

float fs_rain_noise(vec2 p, float period); // fsRainNoiseF.glsl, shared with the rain's puddles

// <FS:Trish> Weather: lying snow. The same runtime branch as the rain: with fs_snow_on at 0 nothing is
// read (pipeline_bindshaders.cpp fs_bind_rain_ground binds these, the snow memory (FSSnowMemory) and the roof map).
uniform float fs_snow_on;         // 1 while snow lies and its maps are bound, 0: skip
uniform float fs_snow_cheap;      // 1 in reflection probe captures: the cover's mean, no detail, trails or deep taps
uniform sampler2D fs_snow_mem;    // r: depth 0..1 (filtered); g, the surface height, is not read here
uniform vec4 fs_snow_mem_xform;   // xy: the memory's corner (agent space), z: its side (m), w: 1 when valid
uniform float fs_snow_general;    // the general level, beyond the memory
// The water height of the region holding agent space xy, from the regions around the camera, nearest first, each
// with its own water height (pipeline_bindshaders.cpp fs_bind_region_waters, the list the caustics take); a point in none of
// them uses the agent region's (fsDeepSnowUtilF.glsl)
float fs_deep_water(vec2 xy, out bool in_region);
// Weather: deep snow (FSDeepSnow::bindUniforms, fsDeepSnowUtilF.glsl). The layer's pixels carry the deep snow mark;
// fs_deep_rect.w is 0 unless the layer was drawn into this G-buffer (never in probe captures).
uniform vec4 fs_deep_rect;        // xy: the grid's centre (agent space), z: its reach (m), w: 1 when drawn
uniform vec4 fs_deep_maps;        // the square inside the roof map and the snow memory: xy min, xy max (agent space)
vec2 fs_deep_rim_uv(vec2 centre, vec2 xy);
float fs_deep_fade(vec2 uv, float dist_to_map_edge);
bool fs_deep_snow_mark(float gbuffer_flag);
uniform sampler2D fs_snow_color;  // rgb: colour (sRGB), a: perceptual roughness (fs_snow_color_rough.png)
uniform sampler2D fs_snow_normal; // rgb: tangent space normal (OpenGL, +y up), a: height (fs_snow_normal_height.png)
// The footprints (FSSnowTrails::bindUniforms): r how pressed 0..1, bilinear, clamped; rect xy the corner
// (agent space), z the side (m), w the radius around the camera holding prints, 0 without a map (probe captures,
// trails off, no unit left)
uniform sampler2D fs_trail_map;
uniform vec4 fs_trail_rect;
uniform float fs_trail_debug; // FSWeatherTrailDebug: above 0, the map's value tints the snow red
// fsShelterF.glsl, read by fs_snow_on_top
uniform sampler2D fs_shelter_map;
uniform mat4 fs_shelter_mat;
uniform vec2 fs_shelter_range;
vec2 fs_shelter_uv(vec2 xy);
float fs_rain_beyond(vec3 pos_agent);
vec2 fs_shelter_texel_heights(ivec2 t);
float fs_foliage_through(vec2 xy);
float fs_surface_height(vec2 xy); // fsShelterF.glsl: -1e9 for no surface (or no map)
#ifdef FS_AVATAR_OCCLUSION
float fsAvatarCapsuleInside(vec3 pos); // fsAvatarOcclusionF.glsl, eye space
#endif

// The eye space position's screen derivatives and the detail textures' coordinate gradients, taken in uniform
// control flow by fs_snow_derivs: fs_snow_surface and fs_snow_layer run in per-pixel branches, where implicit
// derivatives are undefined
vec3 fs_snow_dpdx = vec3(0.0);
vec3 fs_snow_dpdy = vec3(0.0);
vec2 fs_snow_dx = vec2(0.0);
vec2 fs_snow_dy = vec2(0.0);
// The colour map scaled so its brightest (p99) is 0.83 linear, like real snow: at full value a quarter of the
// close ground clipped to white and its detail flattened (fs_snow_textures.txt)
const float FS_SNOW_ALBEDO = 0.972;
// The cheap cover's (fs_snow_cheap) material: the mean linear colour of fs_snow_color_rough.png x FS_SNOW_ALBEDO and
// the mean of its alpha (perceptual roughness), over all 512 x 512 texels
const vec3 FS_SNOW_CHEAP_COLOR = vec3(0.7844, 0.7944, 0.8044);
const float FS_SNOW_CHEAP_ROUGH = 0.7146;
const float FS_SNOW_TILE = 1.5; // metres per detail tile: 512 tiles in FS_RAIN_PERIOD (768 m)
// The detail is hex tiled (fsHexTileF.glsl) so the 1.5 m tile never reads as a grid: cells turned and shifted at
// random, three blended per pixel, steered by the detail's height; cell centres about 0.87 m apart. It must repeat
// every FS_RAIN_PERIOD like everything fs_rain_offset places, or it would pop where the offset wraps (a region
// crossing in three). The lattice coordinate st per tile: x 1.75 (896 per 768 m), y sqrt 3 (887 per 768 m). A
// 768 m step moves the skewed cell ids by (896, 0) along x (x stretched about 1% from the regular sqrt 3 so this
// is whole) and by (-512, 1024) along y; the ids are wrapped by those before hashing, and both steps move the
// cell centres by 512 whole tiles, so cells and texels repeat exactly (twin: fsweather::snowHexId).
const float FS_SNOW_HEX_STRENGTH = 1.0;
const vec2 FS_SNOW_HEX_SCALE = vec2(1.75, 1.7320508);
const vec2 FS_SNOW_HEX_PERIOD = vec2(896.0, 1024.0);
void fsHexFetch(sampler2D tex, vec2 uv, vec2 ddx, vec2 ddy, float strength, float rotate, vec2 st_scale, vec2 period,
                out vec4 c0, out vec4 c1, out vec4 c2, out mat2 rot0, out mat2 rot1, out mat2 rot2, out vec3 bary);
vec3 fsHexWeights(vec3 bary, vec3 steer);
const float FS_SNOW_BAND_BELOW = 0.3;  // FS_RAIN_BAND_BELOW (fsShelterF.glsl)
const float FS_SNOW_BAND_ABOVE = 0.05; // narrower than the rain's 0.15 m: a seated avatar's lap stays above it
const float FS_SNOW_BAND_FOLIAGE = 0.4; // alpha masked: the roof map holds one sample per 15.6 cm texel of a ragged canopy

// Print relief strengths (tune in-world)
const float FS_TRAIL_RIM_TILT = 0.35;   // the rim's outward lean, at its peak
const float FS_TRAIL_RIM_BRIGHT = 0.06; // the rim's brightening, at its peak
const vec3 FS_TRAIL_PACKED = vec3(0.8, 0.86, 0.96); // compacted snow's tint, fully pressed: darker and bluer
const float FS_TRAIL_CAVITY = 0.35;    // a print's floor shaded by its walls (less sky reaches it), at 0.15 m deep
const float FS_TRAIL_SMOOTH = 0.25;     // compacted snow: roughness lowered by this, the detail's slope by twice it

// Twins of fsweather::snowThickness and fsweather::printDepth (fsweathermath.cpp); keep both in step
float fs_snow_thickness(float level)
{
    return level * 0.25; // metres: full cover about 0.15 m, the cap 0.25 m
}
float fs_print_depth(float pressed, float thickness)
{
    return pressed * min(thickness, 0.15);
}

// The lying snow's fs_rain_on_top: the four nearest roof map texels' band tests blended bilinearly, but on a mapped top
// (one of them in band) a texel whose surface lies below the band counts as in it: it is the ground beyond the top's
// edge, which cannot shelter the top. Without that a top's last texel (15.6 cm) thinned and wood showed: a 1 px line
// along a block's edge that came and went as the map snapped, a staircase of triangles along a rotated one. A texel
// above (a branch, an eave) still thins it smoothly; a pixel on no mapped top (an avatar's lap) stays bare.
// thin: a leaf pixel, thinned by the foliage over it as fs_rain_on_top thins; the flat cover is not: snow lies whole
// under a tree (only the deep layer thins and ends under a crown, fsDeepSnowNodeF.glsl)
float fs_snow_on_top(vec3 pos_agent, vec3 geo_normal, float band_above, bool thin)
{
    if (fs_shelter_range.y <= 0.0)
    {
        return 0.0;
    }
    float beyond = fs_rain_beyond(pos_agent);
    if (beyond >= 1.0)
    {
        return 1.0;
    }
    vec2 size = vec2(textureSize(fs_shelter_map, 0));
    vec2 st = fs_shelter_uv(pos_agent.xy) * size - 0.5;
    vec2 base = floor(st);
    vec2 f = st - base;
    ivec2 b = ivec2(base);
    float texel = 2.0 / (abs(fs_shelter_mat[0][0]) * size.x);
    float slope = sqrt(max(1.0 - geo_normal.z * geo_normal.z, 0.0)) / geo_normal.z;
    float above = band_above + min(slope * texel * 1.5, 0.15); // as fs_rain_on_top
    float z = pos_agent.z;
    // each texel's surface and foliage heights in one fetch: four reads, not eight
    vec2 hh[4] = vec2[4](fs_shelter_texel_heights(b), fs_shelter_texel_heights(b + ivec2(1, 0)),
                         fs_shelter_texel_heights(b + ivec2(0, 1)), fs_shelter_texel_heights(b + ivec2(1, 1)));
    float h[4];
    float e[4];
    float l[4];
    bool mapped = false;
    for (int i = 0; i < 4; ++i)
    {
        h[i] = hh[i].x;
        float d = z - h[i];
        e[i] = (d >= -FS_SNOW_BAND_BELOW && d <= above) ? 1.0 : 0.0; // fs_rain_in_band on the height already read
        mapped = mapped || e[i] > 0.0;
        float dl = z - hh[i].y;
        l[i] = (dl >= -FS_SNOW_BAND_BELOW && dl <= above) ? 1.0 : 0.0; // fs_rain_in_foliage_band (FS_RAIN_BAND_BELOW)
    }
    for (int i = 0; i < 4; ++i)
    {
        e[i] = mapped && z - h[i] > above ? 1.0 : e[i]; // FS_SHELTER_NONE too: nothing there to shelter it
    }
    float on_top = mix(mix(e[0], e[1], f.x), mix(e[2], e[3], f.x), f.y);
    // the foliage term as fs_rain_on_top's
    float leaves = mix(mix(l[0], l[1], f.x), mix(l[2], l[3], f.x), f.y);
    on_top = max(thin ? on_top * fs_foliage_through(pos_agent.xy) : on_top, leaves);
    return mix(on_top, 1.0, beyond);
}

// Weather: deep snow. The share of a print the layer's geometry carries at agent space xy, as its vertices faded
// it (fsDeepSnowNodeF.glsl): the offset from the grid centre (fs_deep_rim_uv) and the distance into the maps
float fs_deep_carried(vec2 xy)
{
    vec2 uv = fs_deep_rim_uv(fs_deep_rect.xy, xy);
    vec2 edge_d = min(xy - fs_deep_maps.xy, fs_deep_maps.zw - xy);
    return fs_deep_fade(uv, min(edge_d.x, edge_d.y));
}

// Weather: deep snow. Beside the layer, the derivatives of a 2x2 pixel quad that holds layer pixels too span the
// layer's 8 mm step, where the ground under the layer's edge shows: they turn the ground's normal sideways and the
// flat cover off, a dashed bare line along the edge. Near the layer the ground's tangents are taken from the depth
// instead, each axis from a side whose neighbour is not the layer. The derivatives may be coarse (#version 420 has no
// dFdxFine), one row or column of the quad standing for both, so every other pixel of the quad counts as near too.
uniform sampler2D depthMap;   // deferredUtil.glsl
uniform sampler2D normalMap;
bool fs_deep_layer_at(ivec2 q, ivec2 size)
{
    return fs_deep_snow_mark(texelFetch(normalMap, clamp(q, ivec2(0), size - 1), 0).a);
}
vec3 fs_deep_pos_at(ivec2 q, ivec2 size)
{
    q = clamp(q, ivec2(0), size - 1);
    return getPositionWithDepth((vec2(q) + 0.5) / vec2(size), texelFetch(depthMap, q, 0).r).xyz;
}
// Whether pixel p is near the layer: a neighbour along x or y, or its quad's diagonal pixel, is a layer pixel
bool fs_deep_near(ivec2 p, ivec2 size)
{
    return fs_deep_layer_at(p + ivec2(1, 0), size) || fs_deep_layer_at(p - ivec2(1, 0), size)
        || fs_deep_layer_at(p + ivec2(0, 1), size) || fs_deep_layer_at(p - ivec2(0, 1), size)
        || fs_deep_layer_at(p ^ ivec2(1, 1), size);
}
// One axis of the ground's tangent at pixel p (eye space position pos): toward the neighbour that is not the layer,
// the nearer in depth of two that are not. none: set when both are the layer (no side to take).
vec3 fs_deep_side(ivec2 p, ivec2 step, vec3 pos, ivec2 size, inout bool none)
{
    bool lp = fs_deep_layer_at(p + step, size);
    bool lm = fs_deep_layer_at(p - step, size);
    if (lp && lm)
    {
        none = true;
        return vec3(0.0);
    }
    vec3 dp = fs_deep_pos_at(p + step, size) - pos;
    vec3 dm = pos - fs_deep_pos_at(p - step, size);
    if (lp || lm)
    {
        return lp ? dm : dp;
    }
    return abs(dp.z) < abs(dm.z) ? dp : dm;
}

// Snow lying on exposed up-facing surfaces, over the finished (wet) material: base colour, roughness
// and metalness go to the snow's and the normal leans to its detail, by cover, so wetness and puddles
// hide under it. Where: the depth the memory holds (the general level beyond it, blended over its
// last 8 m) times the rain's band test, narrowed (never under cover, 0 with no roof map) times
// facing up; never below the water line of the region it is in, nor on the nearby avatars' capsules
// (built while snow lies, whatever FSRenderAvatarOcclusion). Thin snow gathers in patches first. pos and
// geo_n in agent space, n in eye space. foliage: an alpha masked pixel, geo_n its vertex normal
// turned to the camera; leaves are crossed vertical cards as often as not, so even a sideways one
// takes some snow and only those facing down none, on top of the canopy in a wider band, the snow
// lying level on them.
// deep: a pixel of the deep snow layer (FSDeepSnow), geo_n its mesh normal. It is snow throughout: the full cover
// (no facing, band or capsule test, no patches), the detail on top of the mesh normal; its prints' tilts only where
// the layer fades, the geometry carrying the dent elsewhere.
// Out: the snow's own colour (linear), roughness and normal (eye space, unit), which the cover mixes over the
// material (fs_snow_mix, fs_snow_gbuffer): base, rough and metal (to 0) by it, the normal normalize(mix(n, snow_n,
// cover)). cover as the sun pass shows it; cover_bare the same without the avatars' capsules, as the local light
// passes always had it (they were never built with FS_AVATAR_OCCLUSION). cover <= cover_bare.
void fs_snow_layer(vec3 pos, vec3 geo_n, bool foliage, bool deep, out vec3 snow_base, out float snow_rough, out vec3 snow_n,
                   out float cover, out float cover_bare)
{
    cover = 0.0;
    cover_bare = 0.0;
    snow_base = vec3(0.0);
    snow_rough = 1.0;
    snow_n = vec3(0.0, 0.0, 1.0);
    if (fs_snow_mem_xform.w <= 0.0)
    {
        return;
    }
    float facing = 1.0;
    float on_top = 1.0;
    vec3 lie_n = geo_n;
    if (!deep)
    {
        facing = foliage ? smoothstep(-0.3, 0.4, geo_n.z)
                         : smoothstep(0.55, 0.85, geo_n.z); // steeper than for wetness: walls stay bare
        bool in_region;
        if (facing <= 0.0 || pos.z < fs_deep_water(pos.xy, in_region) + 0.05)
        {
            return;
        }
        // foliage: level for the band's slope term, which needs geo_n.z > 0
        lie_n = foliage ? vec3(0.0, 0.0, 1.0) : geo_n;
        on_top = fs_snow_on_top(pos, lie_n, foliage ? FS_SNOW_BAND_FOLIAGE : FS_SNOW_BAND_ABOVE, foliage);
        if (on_top <= 0.0)
        {
            return;
        }
    }
    vec2 uv = (pos.xy - fs_snow_mem_xform.xy) / fs_snow_mem_xform.z;
    vec2 edge = min(uv, 1.0 - uv) * fs_snow_mem_xform.z; // metres to the nearer edge per axis, negative outside
    float beyond = 1.0 - smoothstep(0.0, 8.0, min(edge.x, edge.y));
    float level = beyond < 1.0 ? textureLod(fs_snow_mem, uv, 0.0).r : 0.0;
    level = mix(level, fs_snow_general, beyond); // the memory's level inside it, the general level beyond
    float depth = deep ? 1.0 : level * on_top * facing;
    float depth_bare = depth;
#ifdef FS_AVATAR_OCCLUSION
    // Only on the avatars themselves. The roof map leaves avatars out, so its surface is the
    // ground under them, which keeps its snow; without a map the surface is -1e9 and every pixel is tested.
    if (!deep && depth > 0.0 && pos.z > fs_surface_height(pos.xy) + 0.03)
    {
        vec3 pos_eye = (pos - fs_rain_inv_view[3].xyz) * mat3(fs_rain_inv_view); // the inverse of an affine rotation
        depth *= 1.0 - fsAvatarCapsuleInside(pos_eye);
    }
#endif
    if (depth_bare <= 0.0)
    {
        return;
    }
    // Reflection probe captures: the same places covered, with the field's coverage fraction and the detail's mean
    // material, no detail taps; the cube faces are small and blurred, the detail would not show
    float t = 1.0 - 1.12 * clamp(depth / 0.6, 0.0, 1.0); // the patches' threshold (below)
    float t_bare = 1.0 - 1.12 * clamp(depth_bare / 0.6, 0.0, 1.0);
    if (fs_snow_cheap > 0.0)
    {
        // the field's coverage fraction: the mean of smoothstep(t, t + 0.12, field) over field uniform in 0..1
        cover = deep ? 1.0 : clamp(0.94 - t, 0.0, 1.0);
        cover_bare = deep ? 1.0 : clamp(0.94 - t_bare, 0.0, 1.0);
        snow_base = FS_SNOW_CHEAP_COLOR;
        snow_rough = FS_SNOW_CHEAP_ROUGH;
        snow_n = lie_n * mat3(fs_rain_inv_view);
        return;
    }

    vec2 w = pos.xy + fs_rain_offset;
    // Thin snow gathers in patches first, like the puddles: the puddles' world-fixed noise (6 m and 2 m
    // cells) carries most of the field, the detail's dips (low height) only roughen the patch edges.
    // As the depth rises the threshold falls, so the patches grow and merge. field stays in 0..1, so at
    // depth 0 (t = 1) nothing is covered and from 0.6 on (t + 0.12 <= 0) every pixel is.
    float patches = fs_rain_noise(w / 6.0, 128.0) * 0.65  // FS_RAIN_PERIOD / 6 m
                  + fs_rain_noise(w / 2.0, 384.0) * 0.35; // FS_RAIN_PERIOD / 2 m
    // The height adds at most 0.3 below: a field that cannot reach the bare threshold leaves both covers 0
    // (t >= t_bare), so the detail's fetches are skipped there
    if (!deep && 0.7 * patches + 0.3 <= t_bare)
    {
        return;
    }
    vec2 g = w / FS_SNOW_TILE;
    vec4 nh0, nh1, nh2;
    mat2 hr0, hr1, hr2;
    vec3 bary;
    fsHexFetch(fs_snow_normal, g, fs_snow_dx, fs_snow_dy, FS_SNOW_HEX_STRENGTH, 1.0, FS_SNOW_HEX_SCALE, FS_SNOW_HEX_PERIOD,
               nh0, nh1, nh2, hr0, hr1, hr2, bary);
    vec3 hw = fsHexWeights(bary, vec3(nh0.a, nh1.a, nh2.a));
    float field = 0.7 * patches + 0.3 * (1.0 - dot(vec3(nh0.a, nh1.a, nh2.a), hw));
    cover = deep ? 1.0 : smoothstep(t, t + 0.12, field);
    cover_bare = deep ? 1.0 : smoothstep(t_bare, t_bare + 0.12, field);
    if (cover_bare <= 0.0)
    {
        return;
    }
    // Footprints (FSSnowTrails), shading only: the print's depth dp = p x min(thickness, 0.15 m) tilts the normal
    // (inner walls face inward), a rim just outside (blurred p - p > 0) leans outward and is a little brighter, the
    // pressed snow is compacted; where the cover is under 3 cm thick the print shows the ground. Only inside the
    // map's square and its radius: the clamped sampler smears the edge texels beyond. Explicit LOD, no derivatives.
    float pressed = 0.0;
    float rim = 0.0;
    vec2 relief = vec2(0.0); // the slope the print adds, agent x, y
    vec2 tuv = (pos.xy - fs_trail_rect.xy) / fs_trail_rect.z;
    vec2 from_cam = pos.xy - fs_rain_inv_view[3].xy; // horizontally, as the prints are chosen
    if (fs_trail_rect.w > 0.0 && all(greaterThanEqual(tuv, vec2(0.0))) && all(lessThanEqual(tuv, vec2(1.0)))
        && dot(from_cam, from_cam) <= fs_trail_rect.w * fs_trail_rect.w)
    {
        vec2 ts = vec2(textureSize(fs_trail_map, 0));
        vec2 tx = vec2(1.0 / ts.x, 0.0);
        vec2 ty = vec2(0.0, 1.0 / ts.y);
        pressed = textureLod(fs_trail_map, tuv, 0.0).r;
        float px0 = textureLod(fs_trail_map, tuv - tx, 0.0).r;
        float px1 = textureLod(fs_trail_map, tuv + tx, 0.0).r;
        float py0 = textureLod(fs_trail_map, tuv - ty, 0.0).r;
        float py1 = textureLod(fs_trail_map, tuv + ty, 0.0).r;
        vec2 grad_p = vec2(px1 - px0, py1 - py0) * ts / (2.0 * fs_trail_rect.z); // per metre
        float thickness = fs_snow_thickness(level);
        // The rim from a second ring at 2 texels, so the lip lies just outside the wall, where the one texel
        // taps see no slope; its lean points away from the print (that ring's gradient, reversed)
        float qx0 = textureLod(fs_trail_map, tuv - 2.0 * tx, 0.0).r;
        float qx1 = textureLod(fs_trail_map, tuv + 2.0 * tx, 0.0).r;
        float qy0 = textureLod(fs_trail_map, tuv - 2.0 * ty, 0.0).r;
        float qy1 = textureLod(fs_trail_map, tuv + 2.0 * ty, 0.0).r;
        rim = clamp(((qx0 + qx1 + qy0 + qy1) * 0.25 - pressed) * 4.0, 0.0, 1.0);
        // the surface is pressed down by dp: its normal leans along grad dp, toward the print's middle; faded on
        // the rim, so the wall's foot never cancels the lip's lean
        relief = grad_p * (fs_print_depth(1.0, thickness) * (1.0 - rim));
        vec2 grad_q = vec2(qx1 - qx0, qy1 - qy0);
        float grad_len = length(grad_q);
        if (grad_len > 1e-4)
        {
            relief -= grad_q / grad_len * (rim * FS_TRAIL_RIM_TILT);
        }
        if (deep)
        {
            relief *= 1.0 - fs_deep_carried(pos.xy); // the layer's dent is real where it is not faded
        }
        float shows = 1.0 - pressed * (1.0 - smoothstep(0.02, 0.03, thickness)); // thin cover: the ground shows
        cover *= shows;
        cover_bare *= shows;
    }
    // the same cells for the colour (the same coordinate and hashes), with the normal's weights
    vec4 cr0, cr1, cr2;
    fsHexFetch(fs_snow_color, g, fs_snow_dx, fs_snow_dy, FS_SNOW_HEX_STRENGTH, 1.0, FS_SNOW_HEX_SCALE, FS_SNOW_HEX_PERIOD,
               cr0, cr1, cr2, hr0, hr1, hr2, bary);
    vec4 cr = cr0 * hw.x + cr1 * hw.y + cr2 * hw.z;
    // each cell's slope back into agent x, y: the transpose of its rotation
    vec3 d0 = nh0.rgb * 2.0 - 1.0;
    vec3 d1 = nh1.rgb * 2.0 - 1.0;
    vec3 d2 = nh2.rgb * 2.0 - 1.0;
    d0.xy = d0.xy * hr0;
    d1.xy = d1.xy * hr1;
    d2.xy = d2.xy * hr2;
    vec3 d = normalize(d0 * hw.x + d1 * hw.y + d2 * hw.z);
    d.xy = d.xy * (1.0 - 2.0 * FS_TRAIL_SMOOTH * pressed) + relief; // compacted: smoother
    // the planar map's tangent frame is agent x, y; on a slope it tilts with the surface
    snow_n = normalize(lie_n * max(d.z, 0.0) + vec3(d.xy, 0.0));
    snow_n = snow_n * mat3(fs_rain_inv_view); // the transpose: agent space to eye space (a rotation)
    float cavity = 1.0 - FS_TRAIL_CAVITY * pressed * smoothstep(0.0, 0.15, fs_print_depth(1.0, fs_snow_thickness(level)));
    snow_base = srgb_to_linear(cr.rgb) * FS_SNOW_ALBEDO * mix(vec3(1.0), FS_TRAIL_PACKED, pressed) * cavity
        * (1.0 + FS_TRAIL_RIM_BRIGHT * rim);
    snow_base = min(snow_base, vec3(1.0)); // the rim's brightening never past white
    if (fs_trail_debug > 0.0 && fs_trail_rect.w > 0.0 && all(greaterThanEqual(tuv, vec2(0.0))) && all(lessThanEqual(tuv, vec2(1.0))))
    {
        snow_base = mix(snow_base, vec3(1.0, 0.0, 0.0), textureLod(fs_trail_map, tuv, 0.0).r); // the raw map, no radius
    }
    snow_rough = cr.a * (1.0 - FS_TRAIL_SMOOTH * pressed);
}
// </FS:Trish>

// <FS:Trish> Weather: lying snow. In uniform control flow, before any discard or early return: the derivatives
// fs_snow_surface and fs_snow_layer use. pos: eye space.
void fs_snow_derivs(vec3 pos)
{
    // The position of the one pixel the depth is read at: under coarse shading (FSRenderVRSLighting) an invocation's
    // screen position sits between the pixels of its block while its depth is one pixel's, and their derivatives
    // tilt or lose the surface on some rows (stripes of dry ground in a puddle)
    ivec2 fs_size = textureSize(depthMap, 0);
    ivec2 fs_px = min(ivec2(gl_FragCoord.xy), fs_size - 1); // a coarse block past an odd edge
    vec3 fs_pos_px = getPositionWithDepth((vec2(fs_px) + 0.5) / vec2(fs_size), texelFetch(depthMap, fs_px, 0).r).xyz;
    fs_snow_dpdx = dFdx(fs_pos_px);
    fs_snow_dpdy = dFdy(fs_pos_px);
    fs_snow_dx = (mat3(fs_rain_inv_view) * fs_snow_dpdx).xy / FS_SNOW_TILE; // agent xy per pixel, in tiles
    fs_snow_dy = (mat3(fs_rain_inv_view) * fs_snow_dpdy).xy / FS_SNOW_TILE;
}

// The surface under a pixel (pos: eye space), for the rain and the snow: its agent space position and its geometric
// normal from the depth's derivatives (fs_snow_derivs), facing the camera; none (0) leaves it dry. snow_geo_n is the
// snow's: an alpha masked pixel's vertex normal, the deep layer's mesh normal, or the ground's beside the layer.
void fs_snow_surface(vec3 pos, GBufferInfo gb, out vec3 pos_agent, out vec3 rain_geo_n, out vec3 snow_geo_n, out bool foliage, out bool deep)
{
    vec3 fs_gn = cross(fs_snow_dpdx, fs_snow_dpdy);
    fs_gn = dot(fs_gn, pos) > 0.0 ? -fs_gn : fs_gn; // the eye is at the origin
    fs_gn = mat3(fs_rain_inv_view) * fs_gn;
    float fs_gn_len2 = dot(fs_gn, fs_gn);
    rain_geo_n = fs_gn_len2 > 0.0 ? fs_gn * inversesqrt(fs_gn_len2) : vec3(0.0); // none: stays dry
    pos_agent = (fs_rain_inv_view * vec4(pos, 1.0)).xyz;
    // Lying snow on foliage. Alpha masked pixels (FS_MASK_FLAG: leaves, grass) are thin
    // cards: the depth derivatives give the card's plane, vertical for most leaves, and nothing
    // usable at the cut-out edges. Their vertex normal (gb.geoNormal: the PBR geometric channel,
    // the shading normal for legacy) is the canopy's shape, turned to the camera as above.
    // Snow only: the rain's puddles keep the geometric one.
    snow_geo_n = rain_geo_n;
    foliage = abs(gb.gbufferFlag - (GBUFFER_FLAG_HAS_ATMOS - 0.05)) < 0.02 ||
              abs(gb.gbufferFlag - (GBUFFER_FLAG_HAS_PBR - 0.05)) < 0.02;
    if (foliage)
    {
        vec3 fs_fn = dot(gb.geoNormal, pos) > 0.0 ? -gb.geoNormal : gb.geoNormal;
        // a zero normal (none written) keeps the derivative one, as the rain's does
        fs_fn = mat3(fs_rain_inv_view) * fs_fn;
        float fs_fn_len2 = dot(fs_fn, fs_fn);
        snow_geo_n = fs_fn_len2 > 0.0 ? fs_fn * inversesqrt(fs_fn_len2) : rain_geo_n;
    }
    // Deep snow, the layer's pixels: its mesh normal, smooth where the depth's derivatives are faceted,
    // as it was written (facing down when seen from below)
    deep = fs_deep_rect.w > 0.0 && fs_deep_snow_mark(gb.gbufferFlag);
    if (deep)
    {
        snow_geo_n = normalize(mat3(fs_rain_inv_view) * gb.geoNormal);
    }
    // beside the layer, inside its square: the ground's normal from the sides away from it (fs_deep_side)
    else if (fs_deep_rect.w > 0.0 && fs_snow_cheap <= 0.0 && !foliage
             && all(lessThanEqual(abs(pos_agent.xy - fs_deep_rect.xy), vec2(fs_deep_rect.z + 1.0))))
    {
        ivec2 fs_p = ivec2(gl_FragCoord.xy);
        ivec2 fs_size = textureSize(depthMap, 0);
        if (fs_deep_near(fs_p, fs_size))
        {
            bool fs_none = false;
            vec3 fs_dx = fs_deep_side(fs_p, ivec2(1, 0), pos, fs_size, fs_none);
            vec3 fs_dy = fs_deep_side(fs_p, ivec2(0, 1), pos, fs_size, fs_none);
            vec3 fs_bn = fs_none ? gb.geoNormal : cross(fs_dx, fs_dy);
            fs_bn = dot(fs_bn, pos) > 0.0 ? -fs_bn : fs_bn;
            fs_bn = mat3(fs_rain_inv_view) * fs_bn;
            float fs_bn_len2 = dot(fs_bn, fs_bn);
            rain_geo_n = fs_bn_len2 > 0.0 ? fs_bn * inversesqrt(fs_bn_len2) : vec3(0.0);
            snow_geo_n = rain_geo_n;
        }
    }
}

// The snow pass: the covered G-buffer pixel a local light pass lights, the snow (fs_snow_layer) mixed over it by cover. A
// PBR pixel's albedo, normal and ORM (the occlusion under the snow goes to 1); a legacy pixel's albedo, normal,
// specular colour and gloss as the sun pass's legacy branch mixes them, and under whole cover a PBR pixel of the snow,
// as the sun pass lights it there (fs_snow_lit). Partly covered legacy pixels keep the legacy model: the light passes
// take one branch per pixel. cover > 0.
void fs_snow_gbuffer(inout GBufferInfo gb, vec3 snow_base, float snow_rough, vec3 snow_n, float cover)
{
    bool pbr = GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_PBR);
    // the cover mixes in linear; the legacy G-buffer is sRGB (its passes linearise after this)
    vec3 base = pbr ? gb.albedo.rgb : srgb_to_linear(gb.albedo.rgb);
    float rough = pbr ? gb.specular.g + gb.specular.a / 255.0 // unpackRoughness (globalF.glsl)
                      : 1.0 - clamp(gb.specular.a, 0.0, 1.0);
    float metal = pbr ? gb.specular.b : 0.0;
    base = mix(base, snow_base, cover);
    rough = mix(rough, snow_rough, cover);
    metal = mix(metal, 0.0, cover);
    gb.normal = normalize(mix(gb.normal, snow_n, cover));
    gb.albedo.rgb = (pbr || cover >= 1.0) ? base : linear_to_srgb(base);
    if (pbr || cover >= 1.0)
    {
        // ORM with the roughness whole in green (its fine half, alpha, 0)
        float ao = pbr ? gb.specular.r : 1.0;
        gb.specular = vec4(mix(ao, 1.0, cover), rough, metal, 0.0);
        gb.gbufferFlag = GBUFFER_FLAG_HAS_PBR;
    }
    else
    {
        if (gb.specular.a >= 0.0) gb.specular.a = 1.0 - rough; // terrain's negative sentinel left alone
        gb.specular.rgb = linear_to_srgb(mix(srgb_to_linear(gb.specular.rgb), vec3(0.04), cover));
        gb.albedo.a = mix(gb.albedo.a, 0.0, cover);
        gb.envIntensity = mix(gb.envIntensity, 0.0, cover);
    }
}

// The sun pass: the snow pass's layer (fs_snow_layer's snow and cover) mixed over the pixel's material, as fs_snow_layer
// describes; the pixel the sun pass shades, as the derivatives' (fs_snow_derivs). fs_snow_on must be 1.
uniform sampler2D fs_snow_pass_c;   // rgb the snow's colour (linear), a its roughness
uniform sampler2D fs_snow_pass_n; // xyz the snow's normal (eye space), w the cover
void fs_snow_mix(inout vec3 base, inout float rough, inout float metal, inout vec3 n, out float cover)
{
    ivec2 p = min(ivec2(gl_FragCoord.xy), textureSize(fs_snow_pass_n, 0) - 1);
    vec4 sn = texelFetch(fs_snow_pass_n, p, 0);
    cover = sn.w;
    if (cover <= 0.0)
    {
        return;
    }
    vec4 sc = texelFetch(fs_snow_pass_c, p, 0);
    base = mix(base, sc.rgb, cover);
    rough = mix(rough, sc.a, cover);
    metal = mix(metal, 0.0, cover);
    n = normalize(mix(n, sn.xyz, cover));
}
// </FS:Trish>
