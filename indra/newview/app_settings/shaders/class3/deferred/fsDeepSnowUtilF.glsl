// Weather: deep snow (fsdeepsnow.h). The rules the node pass, the grid draw and soften share, with no stage specific
// parts (no derivatives, no implicit lod), so the file links into either stage. It also declares the region water
// uniforms fs_deep_water reads (set by fs_bind_region_waters for the node pass and soften; inactive in the grid
// program, which never calls it). Each rule is the twin of a function in indra/newview/fsweathermath.cpp, which is
// unit tested: keep both in step.

/*[EXTRA_CODE_HERE]*/

// The grid's nodes on world-fixed lattices (FSDeepSnow::bindLattice), so walking does not resample the ground under them
uniform vec4 fs_deep_lattice;     // x: N/2, y, z: the centre's phase (its global fine cell index mod 16, per axis), w: fine cell (m)

const float FS_DEEP_RING_32NDS[4] = float[4](8.0, 6.0, 4.0, 3.0); // rings 1..4, in 32nds of N/2 (ring 0: 11)

// Twin of fsweather's dsAxisPos: node m >= 0's offset in fine cells along an axis, phase ph
float fs_deep_axis_pos(float m, float ph, float half_n)
{
    float m0 = floor(half_n * 11.0 / 32.0); // whole nodes, as the C++ integer division
    if (m <= m0) return m;
    float e = m0;
    float idx = m0;
    for (int k = 1; k <= 4; ++k)
    {
        float step = float(1 << k);
        float mk = floor(half_n * FS_DEEP_RING_32NDS[k - 1] / 32.0);
        float start = e + step - mod(ph + e, step);
        if (m <= idx + mk || k == 4) return start + (m - idx - 1.0) * step;
        e = start + (mk - 1.0) * step;
        idx += mk;
    }
    return m;
}

// Twin of fsweather::deepSnowAxis: node m's offset (fine cells) from the centre along an axis of phase ph
float fs_deep_axis(float m, float ph)
{
    return m >= 0.0 ? fs_deep_axis_pos(m, ph, fs_deep_lattice.x) : -fs_deep_axis_pos(-m, mod(16.0 - ph, 16.0), fs_deep_lattice.x);
}

// A node's agent xy (node: 0..N, on past the ends), the grid centred at centre
vec2 fs_deep_node_xy(vec2 centre, vec2 node)
{
    vec2 m = node - fs_deep_lattice.x;
    return centre + vec2(fs_deep_axis(m.x, fs_deep_lattice.y), fs_deep_axis(m.y, fs_deep_lattice.z)) * fs_deep_lattice.w;
}

// Twin of fsweather::deepSnowSpacing: the size of the grid's cells about an offset from its centre (fine cells, per
// axis), smooth and world-fixed in that it depends on where the point is, not on which ring its node falls in: from
// each ring's spacing (1, 2, 4, 8, 16 fine cells) at its start, rising linearly to twice that at the next ring's
// start, so continuous and never under the spacing the node has (the phase only moves a ring's start outwards). The
// probes, the trail box and the lee's width take it, so a node does not change them where a ring boundary passes it.
float fs_deep_spacing(float p_cells, float half_n)
{
    float b = floor(half_n * 11.0 / 32.0); // ring 0 ends
    if (p_cells <= b) return 1.0 + p_cells / b;
    for (int k = 1; k <= 4; ++k)
    {
        float step = float(1 << k);
        float nb = b + step * floor(half_n * FS_DEEP_RING_32NDS[k - 1] / 32.0); // ring k ends
        if (p_cells <= nb || k == 4) return step * min(1.0 + (p_cells - b) / (nb - b), 2.0);
        b = nb;
    }
    return 32.0;
}

vec2 fs_deep_metric_cell(vec2 offset_m)
{
    vec2 p = abs(offset_m) / fs_deep_lattice.w;
    return vec2(fs_deep_spacing(p.x, fs_deep_lattice.x), fs_deep_spacing(p.y, fs_deep_lattice.x)) * fs_deep_lattice.w;
}

// The rim fade's coordinate of agent xy: its offset from the grid centre in reaches (the reach: 2N fine cells), metric so
// the fade stays put on the ground while the rings' spacing changes under it
vec2 fs_deep_rim_uv(vec2 centre, vec2 xy)
{
    return (xy - centre) / (4.0 * fs_deep_lattice.x * fs_deep_lattice.w);
}

// The water height of the region holding agent space xy (pipeline.cpp fs_bind_region_waters); in_region false
// outside every listed region, which takes the agent region's. Shared by the node pass and soften's lying snow.
const int FS_SNOW_MAX_REGIONS = 16;
uniform int fs_snow_region_count;
uniform vec4 fs_snow_region_rect[FS_SNOW_MAX_REGIONS];   // agent space x, y min and x, y max
uniform float fs_snow_region_water[FS_SNOW_MAX_REGIONS]; // water height, agent space z
uniform float fs_snow_water_z;    // the agent region's water height (agent z)
float fs_deep_water(vec2 xy, out bool in_region)
{
    for (int i = 0; i < fs_snow_region_count && i < FS_SNOW_MAX_REGIONS; ++i)
    {
        vec4 r = fs_snow_region_rect[i];
        if (xy.x >= r.x && xy.y >= r.y && xy.x < r.z && xy.y < r.w)
        {
            in_region = true;
            return fs_snow_region_water[i];
        }
    }
    in_region = false;
    return fs_snow_water_z;
}

// Twin of fsweather::deepSnowThickness: metres under a cover of level 0..1, 0 until the cover is whole
float fs_deep_thickness(float level)
{
    return level * 0.25 * smoothstep(0.65, 0.9, level);
}

// Twin of fsweather::deepSnowHeight: metres above the surface, the 8 mm lift included
float fs_deep_height(float level, float pressed, float edge, float rim, float facing)
{
    return fs_deep_thickness(level) * (1.0 - 0.9 * pressed) * edge * rim * facing + 0.008;
}

// Twin of fsweather::deepSnowRim: 1 inside, 0 before the grid's edge (uv: fs_deep_rim_uv, in reaches)
float fs_deep_rim(vec2 uv)
{
    return 1.0 - smoothstep(0.67, 0.95, max(abs(uv.x), abs(uv.y)));
}

// Twin of fsweather::deepSnowMapFade: 0 at the edge of the roof map or snow memory, 1 from 3 m inside
float fs_deep_map_fade(float dist_to_map_edge)
{
    return smoothstep(0.0, 3.0, dist_to_map_edge);
}

// Twin of fsweather::deepSnowFade: the share of a print the geometry carries (soften shades 1 - this)
float fs_deep_fade(vec2 uv, float dist_to_map_edge)
{
    return fs_deep_rim(uv) * fs_deep_map_fade(dist_to_map_edge);
}

// Twin of fsweather::deepSnowJump: a change in the surface that is no slope (slope_dz: what the local slope predicts)
bool fs_deep_jump(float dz, float slope_dz)
{
    return abs(dz - slope_dz) > 0.10;
}

// Twin of fsweather::deepSnowRoughProbe: the rough rule's probe 0..2, 0.06, 0.15, 0.30 m whatever the cell, so a roof or
// block top of a metre or two keeps a layer far from the avatar, where the cells are coarse
float fs_deep_rough_probe(int probe)
{
    return probe == 0 ? 0.06 : (probe == 1 ? 0.15 : 0.30);
}

// Twin of fsweather::DEEP_SNOW_BANK: the width (m) of the bank where the layer ends, over the edge field's distance.
// Within the field's exact reach (about 3.3 roof map texels, 0.52 m), at least three cells out to the ring at 6 m at
// range 15, and the bank's steepest at about 40 degrees for the full 0.25 m.
const float FS_DEEP_BANK = 0.45;

// Twin of fsweather::deepSnowBank: the height's scale at an edge field distance, the same at a world point whatever
// the grid's lattice there
float fs_deep_bank(float dist)
{
    return smoothstep(0.0, FS_DEEP_BANK, dist);
}

// Twin of fsweather::deepSnowLeeWidth: the width (m) of the bank before a lee, at least the edge field's bank and two
// snow memory cells (so the bank does not show them); not the grid's cells, so it stays put as the rings move
float fs_deep_lee_width(float mem_cell)
{
    return max(FS_DEEP_BANK, 2.0 * mem_cell);
}

// A node's r (fsweather::DEEP_SNOW_HARD, DEEP_SNOW_LOW, DEEP_SNOW_ROUGH): its height (>= 0) where the cover is whole,
// -2 (low) where only the level is too low (drawn at the lift; the layer's end is cut per pixel, fs_deep_covers), -1
// (hard) where nothing may lie: no surface, water, outside the maps; -3 (rough) on a ragged surface, a canopy or a
// chair's seat (FS_DEEP_LOW, FS_DEEP_HARD, FS_DEEP_ROUGH in the node pass)

// Twin of fsweather::deepSnowHardInvalid
bool fs_deep_hard_invalid(float r)
{
    return r < 0.0 && r > -1.5;
}

// Twin of fsweather::deepSnowRoughNode
bool fs_deep_rough_node(float r)
{
    return r < -2.5;
}

// Twin of fsweather::deepSnowRoughDrops: a rough corner drops its triangle unless it stands across a jump above the
// triangle's lowest corner (lowered: fs_deep_lowered), where the grid brings it down to that corner: under a chair's seat
// or a canopy's edge the layer then goes on at the floor and its fragments end it where the seat stands above it
bool fs_deep_rough_drops(float r, bool lowered)
{
    return fs_deep_rough_node(r) && !lowered;
}

// Twin of fsweather::deepSnowLiftsNeighbour: whether a node (r) brings its eight neighbours down to the lift: hard
// invalid (a hole) or rough, ends the edge field does not see (outside the maps, a canopy). A slope's or a lee's end is
// the edge field's: its bank is already about 0 at the nodes beside it.
bool fs_deep_lifts_neighbour(float r)
{
    return fs_deep_hard_invalid(r) || fs_deep_rough_node(r);
}

// Twin of fsweather::deepSnowGridHeight: the height the grid draws a node at (r: its value). A low node lies at the
// 8 mm lift; so does a node with a neighbour that lifts it (fs_deep_lifts_neighbour) among its eight: a corner of a
// dropped triangle, the open edge of a hole, or the foot of a slope's end: every hole ends at the flat cover instead of
// a cliff
float fs_deep_grid_height(float r, bool lifted)
{
    return lifted || r < 0.0 ? 0.008 : r;
}

// Twin of fsweather::deepSnowCovers: per pixel, whether the layer covers a point of effective level (level x facing),
// so it ends on the level field's own 0.65 isoline, the one the flat cover's level comes from, not on the grid
bool fs_deep_covers(float eff_level)
{
    return eff_level > 0.65;
}

// Twin of fsweather::deepSnowEdgeEnd: the edge field's mask, whether a roof map texel ends the layer: no surface (-1e9),
// under water + 0.05, cover not whole (eff_level, as fs_deep_covers), or the upper side of a jump to a neighbour (a
// block's top edge; the ground at a wall's foot keeps its snow up to the wall)
bool fs_deep_edge_end(float surface, float water_z, float eff_level, bool upper_of_jump)
{
    return !(surface > -1.0e9) || surface < water_z + 0.05 || !fs_deep_covers(eff_level) || upper_of_jump;
}

// FSSnowMemory::bindUniforms (the node pass and the grid's fragments)
uniform sampler2D fs_snow_mem;    // r: level 0..1 (filtered)
uniform vec4 fs_snow_mem_xform;   // xy: corner (agent space), z: side (m), w: 1 when valid
uniform float fs_snow_general;    // the general level, beyond the memory

// The level the memory holds at xy, the general level beyond it, blended over its last 8 m (as fs_snow_layer)
float fs_deep_level(vec2 xy)
{
    vec2 muv = (xy - fs_snow_mem_xform.xy) / fs_snow_mem_xform.z;
    vec2 medge = min(muv, 1.0 - muv) * fs_snow_mem_xform.z;
    float beyond = 1.0 - smoothstep(0.0, 8.0, min(medge.x, medge.y));
    float level = beyond < 1.0 ? textureLod(fs_snow_mem, muv, 0.0).r : 0.0;
    return mix(level, fs_snow_general, beyond);
}

// Twin of fsweather::deepSnowValid (-1e9 is FS_SHELTER_NONE, no surface)
bool fs_deep_valid(float surface, float water_z, float level, bool in_maps)
{
    return surface > -1.0e9 && surface >= water_z + 0.05 && level > 0.65 && in_maps;
}

// Twin of fsweather::deepSnowTriangle: drawn when no corner is hard invalid and at least one is valid (r >= 0)
bool fs_deep_triangle(float r0, float r1, float r2)
{
    return !(fs_deep_hard_invalid(r0) || fs_deep_hard_invalid(r1) || fs_deep_hard_invalid(r2)) && max(max(r0, r1), r2) >= 0.0;
}

// Twin of fsweather::deepSnowSlopeAllow: what the slope may change the surface across a cell of extent (m): the steepest
// of the corners' slopes (b0..b2, dz/dx and dz/dy), valid corners only. A low node may be low for its steepness (a
// canopy's side, a wall's foot): its slope would let a triangle hang from a canopy to the ground as a curtain.
float fs_deep_slope_allow(vec3 r, vec2 b0, vec2 b1, vec2 b2, vec2 extent)
{
    return max(max(r.x >= 0.0 ? dot(abs(b0), extent) : 0.0, r.y >= 0.0 ? dot(abs(b1), extent) : 0.0),
               r.z >= 0.0 ? dot(abs(b2), extent) : 0.0);
}

// Twin of fsweather::deepSnowLowered: whether a triangle's corner of surface s stands across a jump above its lowest
// corner's surface s_min. Such a triangle is not dropped: those corners go down to the lowest corner, so the layer goes
// on under an overhang or up to a kerb's foot, and its fragments end it per pixel where something stands above it
// (fs_deep_stands)
bool fs_deep_lowered(float s, float s_min, float slope_allow)
{
    return s - s_min > 0.10 + slope_allow;
}

// Twin of fsweather::deepSnowStands: a roof map texel's top h stands above the layer's top: higher by more than the
// flat cover's band above a surface (FS_SNOW_BAND_ABOVE 0.05, widened on a slope as fs_rain_on_top widens it). Where it
// does the flat cover counts the surface as sheltered, so the layer ends there too.
bool fs_deep_stands(float h, float top, float slope, float texel)
{
    return h - top > 0.05 + min(slope * texel * 1.5, 0.15);
}

// Twin of fsweather::deepSnowEffectiveLevel: the flat cover's own depth, level x facing
float fs_deep_effective_level(float level, float facing)
{
    return level * facing;
}

// Twin of fsweather::deepSnowRough: the directions whose 0.06 to 0.30 m probes see a jump, a bit each (1 +x, 2 -x,
// 4 +y, 8 -y). Rough (a tree canopy) from 3 directions or 2 opposite ones; a roof or step corner jumps in 2 neighbours
bool fs_deep_rough(int jumping_mask)
{
    int m = jumping_mask & 15;
    int count = (m & 1) + ((m >> 1) & 1) + ((m >> 2) & 1) + ((m >> 3) & 1);
    return count >= 3 || m == 3 || m == 12;
}

// Twin of fsweather::deepSnowLeeEdge: the height's scale before a lee, from the distance (m) to where the effective
// level falls to 0.65 (the cover no longer whole), level over its gradient: 0 there, 1 from width m (the edge field's
// bank, FS_DEEP_BANK 0.45, or two memory cells where they are wider, so the bank does not show the memory's cells). Continuous, so the
// bank follows the level field, not the grid's rows or the probes' axes. lee_level: the blurred effective level;
// eff_level: the node's own. Capped by the blur's extra lowering of the thickness's band (the thickness applies the band
// to eff_level itself, so only the ratio, at most 1): on a crest of the field, a narrow tongue of whole cover between
// two lees, the gradient is about 0 and the distance says nothing, but the blurred level there is low
float fs_deep_lee_edge(float lee_level, float grad_len, float width, float eff_level)
{
    float cap = min(smoothstep(0.65, 0.9, lee_level) / max(smoothstep(0.65, 0.9, eff_level), 1.0e-4), 1.0);
    return min(smoothstep(0.0, width, (lee_level - 0.65) / max(grad_len, 1.0e-4)), cap);
}

// The deep snow marks, the G-buffer flag of the layer's pixels, one per terrain type the layer is written as
// (fsDeepSnowF.glsl). Each stays inside its own GET_GBUFFER_FLAG window (within 0.1 of 0.34 legacy, of 0.67 PBR) and
// clear of every other mark there: the foliage marks (0.29, 0.62, read within 0.02) and the avatar skin marks (0.39,
// 0.72: fsSkinUtil.glsl reads them within 0.02, the tile classifier fsTiledSoftenClassifyC.glsl within 0.03).
// Legacy 0.425: 0.085 from 0.34, 0.035 from 0.39. PBR 0.585: 0.085 from 0.67, 0.035 from 0.62. Needs the HDR G-buffer's
// 16 bit normal alpha (FSDeepSnow is off without it).
const float FS_DEEP_SNOW_FLAG_LEGACY = 0.425;
const float FS_DEEP_SNOW_FLAG_PBR = 0.585;
float fs_deep_snow_flag(bool pbr)
{
    return pbr ? FS_DEEP_SNOW_FLAG_PBR : FS_DEEP_SNOW_FLAG_LEGACY;
}
bool fs_deep_snow_mark(float gbuffer_flag)
{
    return abs(gbuffer_flag - FS_DEEP_SNOW_FLAG_LEGACY) < 0.01 || abs(gbuffer_flag - FS_DEEP_SNOW_FLAG_PBR) < 0.01;
}
