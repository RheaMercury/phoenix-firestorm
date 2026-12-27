// Weather: deep snow, the grid's per-node work (fsdeepsnow.cpp FSDeepSnow::update, right after the node pass, so
// once per bake: at most FSPerfDeepSnowNodeRate times a second while nothing moves). One pixel per grid node of an
// (N+1)^2 target with two RGBA32F attachments. Every node is a corner of up to six triangles, and the grid's vertex
// shader (fsDeepSnowV.glsl) would otherwise work all of this out for each of them, every frame: the 5 x 5 block of nodes
// around it, the open edge test, the smoothed heights and the normal. Here it is worked out once per
// node, two ways, and the vertex shader reads the one its triangle needs:
//   frag_data[0]: x the top as a corner of its own triangles, yz the slope its normal comes from, w the top as the low
//     corner a lowered corner goes down to (always a foot: the lift, sunk into the support)
//   frag_data[1]: xy the slope as that low corner (a foot's: mostly the support's own), zw the node's agent xy

/*[EXTRA_CODE_HERE]*/

out vec4 frag_data[2];

uniform sampler2D fs_deep_nodes;  // r: height above the surface (-1 hard, -2 low, -3 rough), g: surface (agent z), ba: slope
uniform vec4 fs_deep_grid;        // xy: the centre (agent space), z: the reach (m), w: N, the cells per side

// fsDeepSnowUtilF.glsl
vec2 fs_deep_node_xy(vec2 centre, vec2 node);
bool fs_deep_jump(float dz, float slope_dz);
bool fs_deep_triangle(float r0, float r1, float r2);
float fs_deep_slope_allow(vec3 r, vec2 b0, vec2 b1, vec2 b2, vec2 extent);
bool fs_deep_lowered(float s, float s_min, float slope_allow);
bool fs_deep_step_buried(float step_m, float below_thickness);
float fs_deep_grid_height(float r, bool lifted);
bool fs_deep_hard_invalid(float r);
bool fs_deep_lifts_neighbour(float r);
bool fs_deep_rough_node(float r);
bool fs_deep_rough_drops(float r, bool lowered);

uniform vec4 fs_deep_lattice;     // w: the cell (m), fsDeepSnowUtilF.glsl

// A node's agent xy
vec2 fs_deep_xy(ivec2 node)
{
    return fs_deep_node_xy(fs_deep_grid.xy, vec2(node));
}

// Whether the nodes of the 5 x 5 block around the vertex's node lift their neighbours (fs_deep_lifts_neighbour: hard
// invalid or rough; row major, the node at 12): its own eight neighbours and those of the four the normal
// reads. Off the grid counts as valid (the rim has faded to the lift there).
bool fs_deep_invalid[25];

// Whether the node at block offset o (each axis -1..1 around a block position -1..1) has a neighbour that lifts it
bool fs_deep_touches_invalid(ivec2 o)
{
    for (int j = -1; j <= 1; ++j)
    {
        for (int i = -1; i <= 1; ++i)
        {
            if ((i != 0 || j != 0) && fs_deep_invalid[(o.y + j + 2) * 5 + o.x + i + 2])
            {
                return true;
            }
        }
    }
    return false;
}

// The 5 x 5 block's nodes (row major, the node at 12), and whether each is on the grid
vec4 fs_deep_block[25];
bool fs_deep_on_grid[25];

// The offset (m) of a node o nodes away
vec2 fs_deep_offset(ivec2 o)
{
    return vec2(o) * fs_deep_lattice.w;
}

// At a drop the triangles on the low side move their high corner down. The last triangle on
// the upper surface then has an exposed edge. Bring that edge into its own support, even
// when the fragment shader has no triangle in front of the bank on which to draw a side.
// Decide per node from the same neighbourhood for every triangle sharing it.
bool fs_deep_open_edge(vec4 d)
{
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            int k = 12 + y * 5 + x;
            if (k == 12 || !fs_deep_on_grid[k])
            {
                continue;
            }
            if (fs_deep_invalid[k])
            {
                return true;
            }
            vec4 other = fs_deep_block[k];
            float drop = d.g - other.g;
            if (drop > 0.10 && !fs_deep_step_buried(drop, max(other.r, 0.0)))
            {
                vec2 extent = abs(fs_deep_offset(ivec2(x, y)));
                float allow = fs_deep_slope_allow(vec3(d.r, other.r, other.r), d.ba, other.ba, other.ba, extent);
                if (fs_deep_lowered(d.g, other.g, allow))
                {
                    return true;
                }
            }
        }
    }
    return false;
}

// How much a node's height is rounded off by its neighbours', as snow rounds off what it lies on
const float FS_DEEP_SMOOTH = 0.5;

// Average the snow tops relative to the local support plane. This smooths
// small bumps in the support as well as the thickness without bending a
// straight slope where one side of the filter spans a longer distance.
float fs_deep_smooth_height(ivec2 o, float w)
{
    vec4 e = fs_deep_block[(o.y + 2) * 5 + o.x + 2];
    bool lifted = fs_deep_touches_invalid(o);
    float h = fs_deep_grid_height(e.r, lifted);
    if (w <= 0.0 || e.r < 0.0 || lifted)
    {
        return h;
    }
    float sum = 4.0 * e.r;
    float wsum = 4.0;
    vec2 centre = fs_deep_offset(o);
    for (int j = -1; j <= 1; ++j)
    {
        for (int i = -1; i <= 1; ++i)
        {
            int k = (o.y + j + 2) * 5 + o.x + i + 2;
            vec4 f = fs_deep_block[k];
            vec2 offset = fs_deep_offset(o + ivec2(i, j)) - centre;
            float rise = dot(e.ba, offset);
            if ((i == 0 && j == 0) || !fs_deep_on_grid[k] || f.r < 0.0 || fs_deep_jump(f.g - e.g, rise))
            {
                continue;
            }
            float wk = (i == 0 || j == 0) ? 2.0 : 1.0;
            sum += wk * (f.r + ((f.g - e.g) - rise));
            wsum += wk;
        }
    }
    return mix(h, max(sum / wsum, 0.008), w);
}

// The height of the layer's top at a neighbour (block offset o) of the node at (top, surface, slope) for the normal:
// the node's own where the neighbour is off the grid, hard invalid, rough or across a jump
float fs_deep_neighbour_top(ivec2 o, float top, float surface, vec2 slope, float w)
{
    int k = (o.y + 2) * 5 + o.x + 2;
    vec4 d = fs_deep_block[k];
    if (!fs_deep_on_grid[k] || fs_deep_hard_invalid(d.r) || fs_deep_rough_node(d.r)
        || fs_deep_jump(d.g - surface, dot(slope, fs_deep_offset(o))))
    {
        return top;
    }
    return d.g + fs_deep_smooth_height(o, w);
}

void main()
{
    int n = int(fs_deep_grid.w + 0.5);
    ivec2 at = ivec2(gl_FragCoord.xy);
    vec4 d = texelFetch(fs_deep_nodes, at, 0);
    vec2 xy = fs_deep_xy(at);
    for (int k = 0; k < 25; ++k)
    {
        ivec2 b = at + ivec2(k % 5 - 2, k / 5 - 2);
        vec4 e = texelFetch(fs_deep_nodes, clamp(b, ivec2(0), ivec2(n)), 0);
        fs_deep_block[k] = e;
        fs_deep_on_grid[k] = all(greaterThanEqual(b, ivec2(0))) && all(lessThanEqual(b, ivec2(n)));
        fs_deep_invalid[k] = fs_deep_on_grid[k] && fs_deep_lifts_neighbour(e.r);
    }
    float cell = fs_deep_lattice.w;
    float smooth_w = FS_DEEP_SMOOTH;
    bool foot = d.r < 0.0 || fs_deep_open_edge(d); // as a corner of its own triangles; a lowered corner is always one
    float top = d.g + fs_deep_smooth_height(ivec2(0), smooth_w);
    float own_top = top;

    // the normal from the tops one node away either side, over the distances between them
    float xp = fs_deep_neighbour_top(ivec2(1, 0), top, d.g, d.ba, smooth_w);
    float xm = fs_deep_neighbour_top(ivec2(-1, 0), top, d.g, d.ba, smooth_w);
    float yp = fs_deep_neighbour_top(ivec2(0, 1), top, d.g, d.ba, smooth_w);
    float ym = fs_deep_neighbour_top(ivec2(0, -1), top, d.g, d.ba, smooth_w);
    vec2 slope_raw = vec2(xp - xm, yp - ym) / (2.0 * cell);
    // a rim corner sunk into the ground: the drop to it tilted its normal steeply and the edge came out darker
    // than the snow beside it; mostly the slope of the surface under it, with a hint of the bank left
    vec2 slope_foot = mix(slope_raw, d.ba, 0.7);
    vec2 slope = foot ? slope_foot : slope_raw;

    // Sink from the support itself. Subtracting a fraction of a fine cell from the 8 mm
    // lift left the rim above ground. Cover the support error allowed by fs_deep_floats
    // plus a small overlap, retaining the coarse-cell limit and any deeper node cut.
    float sink = min(0.07 + 0.10 * cell, 0.15);
    if (foot)
    {
        own_top = min(own_top, d.g - sink);
    }
    else if (own_top <= d.g + 0.0085)
    {
        // Keep the existing fade at the grid and map limits.
        own_top = min(own_top, d.g + 0.008 - min(0.06 * cell, 0.15));
    }
    // as the low corner a lowered corner goes down to: a lowered corner stands under what it was lowered from (a block,
    // a kerb's top, a seat): the lift, not the low node's height, so the layer meets the jump's face at its bank's foot
    // (the edge field's 0) wherever the nodes fall. With the low node's height the face's snow line followed whichever
    // node was nearest, up to a cell out on the ramp: it jumped and showed teeth as the grid slid with the avatar.
    float low_top = min(d.g + 0.008, d.g - sink);

    frag_data[0] = vec4(own_top, slope, low_top);
    frag_data[1] = vec4(slope_foot, xy);
}
