// Weather: deep snow, the grid (fsdeepsnow.cpp). No vertex buffer: N x N cells of two triangles, six vertices each,
// from gl_VertexID. Each vertex reads the three nodes of its triangle (fsDeepSnowNodeF.glsl) in a fixed order, so
// all three vertices of a triangle reach the same verdict. A triangle with a hard invalid corner, or with no valid one,
// collapses to one point outside the clip volume, so it never rasterises. A triangle with a low corner (the level too
// low there) is drawn; its fragments cut the layer's end on the level's own isoline. A triangle across a jump (a kerb,
// a chair's seat) is drawn too, its corners above the jump lowered to its lowest corner's surface at the lift
// (fs_deep_lowered); its fragments end it per pixel where something stands above it, as the flat cover ends.
// The position is the node's surface plus its height, down to the 8 mm lift where any of its eight neighbours lifts it
// (fs_deep_lifts_neighbour: hard invalid or rough; it is then a corner of a dropped triangle or a hole's open edge,
// which end at the flat cover, not in a cliff; every other end is the edge field's bank, fsDeepSnowNodeF.glsl); the normal
// comes from central differences of surface + height one node away, those heights taken the same way, a neighbour that
// is off the grid, hard invalid, rough or across a jump taking the node's own height instead.

/*[EXTRA_CODE_HERE]*/

uniform sampler2D fs_deep_nodes;  // r: height above the surface (-1 hard, -2 low, -3 rough), g: surface (agent z), ba: slope
uniform vec4 fs_deep_grid;        // xy: the centre (agent space), z: the reach (m), w: N, the cells per side
uniform vec3 fs_deep_cam;         // the camera (agent space)
uniform mat4 fs_deep_view_rot;    // agent axes to eye space, rotation only
uniform mat4 fs_deep_proj;        // eye space to clip space, as rasterised

out vec3 vary_normal;             // eye space
out vec4 vary_below;              // the clip position of the surface under the vertex, where the layer's type is read
out vec2 vary_xy;                 // agent xy, where the fragments read the level to cut the layer's end
out float vary_top;               // the layer's top (agent z), where the fragments test what stands above it
out float vary_slope;             // the node's slope (dz per m), widening that test's band as the flat cover's
out float vary_surface;           // the surface under the layer (agent z): carving (FS_DEEP_CARVE) takes the thickness from it

// fsDeepSnowUtilF.glsl
vec2 fs_deep_node_xy(vec2 centre, vec2 node);
bool fs_deep_jump(float dz, float slope_dz);
bool fs_deep_triangle(float r0, float r1, float r2);
float fs_deep_slope_allow(vec3 r, vec2 b0, vec2 b1, vec2 b2, vec2 extent);
bool fs_deep_lowered(float s, float s_min, float slope_allow);
float fs_deep_grid_height(float r, bool lifted);
bool fs_deep_hard_invalid(float r);
bool fs_deep_lifts_neighbour(float r);
bool fs_deep_rough_node(float r);
bool fs_deep_rough_drops(float r, bool lowered);

// fsDeepSnowUtilF.glsl: the lattice (x N/2, yz the phases) and the extension nodes (x), declared there too
uniform vec4 fs_deep_lattice;
uniform vec2 fs_deep_extent;
float fs_deep_ring_nodes(int k, float half_n);

// Geomorphing at the rings' outer ends. The rings slide with the grid's centre one fine cell at a time, so the last
// nodes of a ring come and go as the camera moves; a node that is not on the next ring's lattice (odd at twice its
// ring's step, in global cells) then vanished and its height snapped to the line between its neighbours, which showed
// as the piles swimming. Over the last FS_DEEP_MORPH_NODES of each ring such a node eases toward that line, reaching it
// at the ring's last node, so it is already where the coarser ring would put it when it goes. Along one axis, for node
// offset m >= 0 from the centre at phase ph: 0 for no morph, 1 for all the way to the line.
const float FS_DEEP_MORPH_NODES = 4.0;
float fs_deep_axis_morph_pos(float m, float ph, float half_n)
{
    float m0 = floor(half_n * 11.0 / 32.0);
    float stride = 1.0; // the ring's spacing in fine cells (not "step", which would hide the built-in)
    float pos = m;
    float left = m0 - m; // nodes after this one in its ring
    float count = m0;
    if (m > m0)
    {
        float e = m0;
        float idx = m0;
        for (int k = 1; k <= 8; ++k)
        {
            stride = float(1 << k);
            float mk = fs_deep_ring_nodes(k, half_n);
            float start = e + stride - mod(ph + e, stride);
            if (k == 8)
            {
                return 0.0; // the outermost ring has no coarser one to morph to
            }
            if (m <= idx + mk)
            {
                pos = start + (m - idx - 1.0) * stride;
                left = idx + mk - m;
                count = mk;
                break;
            }
            e = start + (mk - 1.0) * stride;
            idx += mk;
        }
    }
    float on_coarse = mod(ph + pos, 2.0 * stride);
    if (on_coarse < 0.5 || on_coarse > 2.0 * stride - 0.5)
    {
        return 0.0; // on the coarser lattice: it stays when the ring moves past it
    }
    float span = clamp(floor(0.5 * count), 1.0, FS_DEEP_MORPH_NODES);
    return clamp(1.0 - left / span, 0.0, 1.0);
}

// The morph along one axis for a node index (0..N + 2 x the extension); the negative side as fs_deep_axis mirrors it
float fs_deep_axis_morph(float node, float ph)
{
    float m = node - (fs_deep_lattice.x + fs_deep_extent.x);
    return m >= 0.0 ? fs_deep_axis_morph_pos(m, ph, fs_deep_lattice.x)
                    : fs_deep_axis_morph_pos(-m, mod(256.0 - ph, 256.0), fs_deep_lattice.x);
}

// The six corners of a cell, two triangles turning the same way seen from above
const ivec2 FS_DEEP_CORNER[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1),
                                         ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));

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

// The height of the layer's top at a neighbour (block offset o) of the node at (xy, top, surface, slope) for the
// normal: the node's own where the neighbour is off the grid, hard invalid, rough or across a jump
float fs_deep_neighbour_top(ivec2 at, ivec2 o, int n, vec2 xy, float top, float surface, vec2 slope)
{
    if (any(lessThan(at, ivec2(0))) || any(greaterThan(at, ivec2(n))))
    {
        return top;
    }
    vec4 d = texelFetch(fs_deep_nodes, at, 0);
    if (fs_deep_hard_invalid(d.r) || fs_deep_rough_node(d.r) || fs_deep_jump(d.g - surface, dot(slope, fs_deep_xy(at) - xy)))
    {
        return top;
    }
    return d.g + fs_deep_grid_height(d.r, fs_deep_touches_invalid(o));
}

void main()
{
    int n = int(fs_deep_grid.w + 0.5);
    int cell = gl_VertexID / 6;
    int corner = gl_VertexID - cell * 6;
    ivec2 c = ivec2(cell - (cell / n) * n, cell / n);
    int first = corner < 3 ? 0 : 3; // the triangle's first corner

    // The triangle's three nodes, always in this order
    ivec2 a0 = c + FS_DEEP_CORNER[first];
    ivec2 a1 = c + FS_DEEP_CORNER[first + 1];
    ivec2 a2 = c + FS_DEEP_CORNER[first + 2];
    vec4 n0 = texelFetch(fs_deep_nodes, a0, 0);
    vec4 n1 = texelFetch(fs_deep_nodes, a1, 0);
    vec4 n2 = texelFetch(fs_deep_nodes, a2, 0);
    // across a jump: a corner standing above it goes down to the lowest corner that is not rough (its surface, height,
    // normal); a rough corner that does not drops the triangle
    vec2 extent = fs_deep_xy(c + ivec2(1, 1)) - fs_deep_xy(c);
    float allow = fs_deep_slope_allow(vec3(n0.r, n1.r, n2.r), n0.ba, n1.ba, n2.ba, extent);
    float g0 = fs_deep_rough_node(n0.r) ? 1.0e9 : n0.g;
    float g1 = fs_deep_rough_node(n1.r) ? 1.0e9 : n1.g;
    float g2 = fs_deep_rough_node(n2.r) ? 1.0e9 : n2.g;
    int low_k = g0 <= min(g1, g2) ? 0 : (g1 <= g2 ? 1 : 2);
    float s_min = min(min(g0, g1), g2);
    bool l0 = fs_deep_lowered(n0.g, s_min, allow);
    bool l1 = fs_deep_lowered(n1.g, s_min, allow);
    bool l2 = fs_deep_lowered(n2.g, s_min, allow);
    if (!fs_deep_triangle(n0.r, n1.r, n2.r) || fs_deep_rough_drops(n0.r, l0) || fs_deep_rough_drops(n1.r, l1)
        || fs_deep_rough_drops(n2.r, l2))
    {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // every corner here: zero area, outside the clip volume
        vary_normal = vec3(0.0, 0.0, 1.0);
        vary_below = vec4(0.0, 0.0, 0.0, 1.0);
        vary_xy = vec2(0.0);
        vary_top = 0.0;
        vary_slope = 0.0;
        vary_surface = 0.0;
        return;
    }

    int k_own = corner - first;
    ivec2 at = c + FS_DEEP_CORNER[corner];
    vec4 d = k_own == 0 ? n0 : (k_own == 1 ? n1 : n2);
    vec2 xy = fs_deep_xy(at);
    bool lowered = k_own == 0 ? l0 : (k_own == 1 ? l1 : l2);
    if (lowered)
    {
        at = low_k == 0 ? a0 : (low_k == 1 ? a1 : a2);
        d = low_k == 0 ? n0 : (low_k == 1 ? n1 : n2);
    }
    vec2 node_xy = fs_deep_xy(at);
    for (int k = 0; k < 25; ++k)
    {
        ivec2 b = at + ivec2(k % 5 - 2, k / 5 - 2);
        vec4 e = texelFetch(fs_deep_nodes, clamp(b, ivec2(0), ivec2(n)), 0);
        fs_deep_invalid[k] = all(greaterThanEqual(b, ivec2(0))) && all(lessThanEqual(b, ivec2(n)))
                          && fs_deep_lifts_neighbour(e.r);
    }
    float top = d.g + fs_deep_grid_height(d.r, fs_deep_touches_invalid(ivec2(0)));
    // a lowered corner stands under what it was lowered from (a block, a kerb's top, a seat): the lift, not the low
    // node's height, so the layer meets the jump's face at its bank's foot (the edge field's 0) wherever the nodes fall. With the low
    // node's height the face's snow line followed whichever node was nearest, up to a cell out on the ramp: it jumped
    // and showed teeth as the grid slid with the avatar.
    float own_top = lowered ? d.g + 0.008 : top;

    // the normal from the tops one node away either side, over the distances between them
    float xp = fs_deep_neighbour_top(at + ivec2(1, 0), ivec2(1, 0), n, node_xy, top, d.g, d.ba);
    float xm = fs_deep_neighbour_top(at - ivec2(1, 0), ivec2(-1, 0), n, node_xy, top, d.g, d.ba);
    float yp = fs_deep_neighbour_top(at + ivec2(0, 1), ivec2(0, 1), n, node_xy, top, d.g, d.ba);
    float ym = fs_deep_neighbour_top(at - ivec2(0, 1), ivec2(0, -1), n, node_xy, top, d.g, d.ba);
    vec2 span = fs_deep_xy(at + ivec2(1, 1)) - fs_deep_xy(at - ivec2(1, 1)); // the rings continue past the grid's edge
    vec3 normal = normalize(vec3(-(xp - xm) / span.x, -(yp - ym) / span.y, 1.0));

    // Geomorphing (fs_deep_axis_morph): toward the coarser ring's surface, the line between the neighbours along each
    // axis it is odd on, by distance, bilinear where it is odd on both. Not a lowered corner, which sits at the lift.
    if (!lowered)
    {
        float tx = fs_deep_axis_morph(float(at.x), fs_deep_lattice.y);
        float ty = fs_deep_axis_morph(float(at.y), fs_deep_lattice.z);
        if (tx > 0.0 || ty > 0.0)
        {
            float fx = clamp((xy.x - fs_deep_xy(at - ivec2(1, 0)).x) / max(fs_deep_xy(at + ivec2(1, 0)).x - fs_deep_xy(at - ivec2(1, 0)).x, 1.0e-4), 0.0, 1.0);
            float fy = clamp((xy.y - fs_deep_xy(at - ivec2(0, 1)).y) / max(fs_deep_xy(at + ivec2(0, 1)).y - fs_deep_xy(at - ivec2(0, 1)).y, 1.0e-4), 0.0, 1.0);
            vec3 wx = vec3(tx * (1.0 - fx), 1.0 - tx, tx * fx); // the weights of x - 1, x, x + 1
            vec3 wy = vec3(ty * (1.0 - fy), 1.0 - ty, ty * fy);
            float morphed = wy.y * (wx.x * xm + wx.y * top + wx.z * xp) + wx.y * (wy.x * ym + wy.z * yp);
            if (tx > 0.0 && ty > 0.0)
            {
                morphed += wy.x * (wx.x * fs_deep_neighbour_top(at + ivec2(-1, -1), ivec2(-1, -1), n, node_xy, top, d.g, d.ba)
                                 + wx.z * fs_deep_neighbour_top(at + ivec2(1, -1), ivec2(1, -1), n, node_xy, top, d.g, d.ba))
                         + wy.z * (wx.x * fs_deep_neighbour_top(at + ivec2(-1, 1), ivec2(-1, 1), n, node_xy, top, d.g, d.ba)
                                 + wx.z * fs_deep_neighbour_top(at + ivec2(1, 1), ivec2(1, 1), n, node_xy, top, d.g, d.ba));
            }
            own_top = max(morphed, d.g + 0.008); // never under the lift
        }
    }

    gl_Position = fs_deep_proj * (fs_deep_view_rot * vec4(vec3(xy, own_top) - fs_deep_cam, 1.0));
    vary_normal = mat3(fs_deep_view_rot) * normal;
    vary_below = fs_deep_proj * (fs_deep_view_rot * vec4(vec3(xy, d.g) - fs_deep_cam, 1.0));
    vary_xy = xy;
    vary_top = own_top;
    vary_slope = length(d.ba);
    vary_surface = d.g;
}
