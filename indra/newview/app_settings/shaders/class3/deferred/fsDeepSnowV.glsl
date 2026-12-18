// Weather: deep snow, the grid (fsdeepsnow.cpp). No vertex buffer: N x N cells of two triangles, six vertices each,
// from gl_VertexID. Each vertex reads the three nodes of its triangle (fsDeepSnowNodeF.glsl) in a fixed order, so
// all three vertices of a triangle reach the same verdict. A triangle with a hard invalid corner, or with no valid one,
// collapses to one point outside the clip volume, so it never rasterises. A triangle with a low corner (the level too
// low there) is drawn; its fragments cut the layer's end on the level's own isoline. A triangle across a jump (a kerb,
// a chair's seat) is drawn too, its corners above the jump lowered to its lowest corner's surface at the lift
// (fs_deep_lowered); its fragments end it per pixel where something stands above it, as the flat cover ends.
// The position is the node's surface plus its height (a low node's a little under the surface past the layer's end, so
// the line to a raised neighbour meets the lift where the fragments end it), down to the 8 mm lift where any of its eight neighbours lifts it
// (fs_deep_lifts_neighbour: hard invalid or rough; it is then a corner of a dropped triangle or a hole's open edge,
// which end at the flat cover, not in a cliff; every other end is the edge field's bank, fsDeepSnowNodeF.glsl); the normal
// comes from central differences of surface + height one node away, those heights taken the same way, a neighbour that
// is off the grid, hard invalid, rough or across a jump taking the node's own height instead.

// The per-node work (the 5 x 5 block, the open edge test, the smoothed heights, the normal, the ring morph) is done once
// per node in the node bake (fsDeepSnowVertF.glsl, fs_deep_verts0 and 1); each vertex works out only its triangle's
// verdict and reads its node's results.

/*[EXTRA_CODE_HERE]*/

uniform sampler2D fs_deep_nodes;  // r: height above the surface (-1 hard, -2 low, -3 rough), g: surface (agent z), ba: slope
uniform sampler2D fs_deep_verts0; // fsDeepSnowVertF.glsl: x the top as its own corner, yz its slope, w the top as a low corner
uniform sampler2D fs_deep_verts1; // fsDeepSnowVertF.glsl: xy the slope as a low corner, zw the node's agent xy
uniform vec4 fs_deep_grid;        // xy: the centre (agent space), z: the reach (m), w: N, the cells per side
uniform vec3 fs_deep_cam;         // the camera (agent space)
uniform mat4 fs_deep_view_rot;    // agent axes to eye space, rotation only
uniform mat4 fs_deep_proj;        // eye space to clip space, as rasterised
// The carving split (FSDeepSnow::render): xy the carving's centre (the camera, agent xy), z the radius where its weight
// reaches 0 (fs_deep_carve.w), w 0 every cell, 1 only the cells reaching inside it (the carving program), 2 only the
// others (the plain program, which keeps its conservative depth and so early depth rejection)
uniform vec4 fs_deep_split;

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
bool fs_deep_step_buried(float step_m, float below_thickness);
float fs_deep_grid_height(float r, bool lifted);
bool fs_deep_hard_invalid(float r);
bool fs_deep_lifts_neighbour(float r);
bool fs_deep_rough_node(float r);
bool fs_deep_rough_drops(float r, bool lowered);

// fsDeepSnowUtilF.glsl: the lattice (x N/2, yz the phases) and the extension nodes (x), declared there too
uniform vec4 fs_deep_lattice;
uniform vec2 fs_deep_extent;
float fs_deep_ring_nodes(int k, float half_n);
float fs_deep_axis(float m, float ph); // a node offset's position in fine cells from the centre

// The six corners of a cell, two triangles turning the same way seen from above, split along one diagonal or the
// other (fs_deep_cell_flipped)
const ivec2 FS_DEEP_CORNER[12] = ivec2[12](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1),
                                           ivec2(0, 0), ivec2(1, 1), ivec2(0, 1),
                                           ivec2(0, 0), ivec2(1, 0), ivec2(0, 1),
                                           ivec2(1, 0), ivec2(1, 1), ivec2(0, 1));

// A cell's place along one axis on the ground: its index in cells of its own size, from its first node's global fine
// cell index (the centre's phase plus the node's offset, mod 256 as the phase is)
int fs_deep_cell_index(int node, float ph)
{
    float m = float(node) - (fs_deep_lattice.x + fs_deep_extent.x);
    float a0 = fs_deep_axis(m, ph);
    float size = max(fs_deep_axis(m + 1.0, ph) - a0, 1.0);
    return int(floor((mod(ph + a0, 256.0) + 0.5 * size) / size));
}

// Whether a cell is split along its other diagonal: every other cell, a checkerboard fixed on the ground. All split one
// way, the coarse cells far out showed the creases between their triangles as long parallel streaks in the light.
bool fs_deep_cell_flipped(ivec2 c)
{
    return ((fs_deep_cell_index(c.x, fs_deep_lattice.y) + fs_deep_cell_index(c.y, fs_deep_lattice.z)) & 1) != 0;
}

void main()
{
    int n = int(fs_deep_grid.w + 0.5);
    int cell = gl_VertexID / 6;
    int corner = gl_VertexID - cell * 6;
    ivec2 c = ivec2(cell - (cell / n) * n, cell / n);
    if (fs_deep_split.w > 0.5)
    {
        // the cell's square on the ground and its nearest point to the carving's centre: every vertex of the cell
        // reads the same two nodes, so the whole cell goes one way
        vec2 lo = texelFetch(fs_deep_verts1, c, 0).zw;
        vec2 hi = texelFetch(fs_deep_verts1, c + ivec2(1, 1), 0).zw;
        vec2 nearest = clamp(fs_deep_split.xy, min(lo, hi), max(lo, hi));
        bool carved = length(nearest - fs_deep_split.xy) < fs_deep_split.z + 0.01;
        if (carved != (fs_deep_split.w < 1.5))
        {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // zero area, outside the clip volume: drawn by the other program
            vary_normal = vec3(0.0, 0.0, 1.0);
            vary_below = vec4(0.0, 0.0, 0.0, 1.0);
            vary_xy = vec2(0.0);
            vary_top = 0.0;
            vary_slope = 0.0;
            vary_surface = 0.0;
            return;
        }
    }
    corner += fs_deep_cell_flipped(c) ? 6 : 0; // the other diagonal's corners
    int first = corner - (corner % 3); // the triangle's first corner

    // The triangle's three nodes, always in this order
    ivec2 a0 = c + FS_DEEP_CORNER[first];
    ivec2 a1 = c + FS_DEEP_CORNER[first + 1];
    ivec2 a2 = c + FS_DEEP_CORNER[first + 2];
    vec4 n0 = texelFetch(fs_deep_nodes, a0, 0);
    vec4 n1 = texelFetch(fs_deep_nodes, a1, 0);
    vec4 n2 = texelFetch(fs_deep_nodes, a2, 0);
    // across a jump: a corner standing above it goes down to the lowest corner that is not rough (its surface, height,
    // normal); a rough corner that does not drops the triangle
    vec2 extent = texelFetch(fs_deep_verts1, c + ivec2(1, 1), 0).zw - texelFetch(fs_deep_verts1, c, 0).zw;
    float allow = fs_deep_slope_allow(vec3(n0.r, n1.r, n2.r), n0.ba, n1.ba, n2.ba, extent);
    float g0 = fs_deep_rough_node(n0.r) ? 1.0e9 : n0.g;
    float g1 = fs_deep_rough_node(n1.r) ? 1.0e9 : n1.g;
    float g2 = fs_deep_rough_node(n2.r) ? 1.0e9 : n2.g;
    int low_k = g0 <= min(g1, g2) ? 0 : (g1 <= g2 ? 1 : 2);
    float s_min = min(min(g0, g1), g2);
    // a corner over a step lower than the snow on the low corner stays up (fs_deep_step_buried): the snow runs on over
    // the kerb or the low cap instead of dropping to its foot (a rough corner, a canopy or a seat, still goes down)
    float h_low = max(low_k == 0 ? n0.r : (low_k == 1 ? n1.r : n2.r), 0.0);
    bool l0 = fs_deep_lowered(n0.g, s_min, allow) && (fs_deep_rough_node(n0.r) || !fs_deep_step_buried(n0.g - s_min, h_low));
    bool l1 = fs_deep_lowered(n1.g, s_min, allow) && (fs_deep_rough_node(n1.r) || !fs_deep_step_buried(n1.g - s_min, h_low));
    bool l2 = fs_deep_lowered(n2.g, s_min, allow) && (fs_deep_rough_node(n2.r) || !fs_deep_step_buried(n2.g - s_min, h_low));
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
    vec2 xy = texelFetch(fs_deep_verts1, at, 0).zw;
    bool lowered = k_own == 0 ? l0 : (k_own == 1 ? l1 : l2);
    float own_top;
    vec2 slope;
    if (lowered)
    {
        // down to the low corner: its surface, its foot's top and slope (fsDeepSnowVertF.glsl)
        ivec2 low = low_k == 0 ? a0 : (low_k == 1 ? a1 : a2);
        d = low_k == 0 ? n0 : (low_k == 1 ? n1 : n2);
        own_top = texelFetch(fs_deep_verts0, low, 0).w;
        slope = texelFetch(fs_deep_verts1, low, 0).xy;
    }
    else
    {
        vec4 v = texelFetch(fs_deep_verts0, at, 0);
        own_top = v.x;
        slope = v.yz;
    }
    vec3 normal = normalize(vec3(-slope, 1.0));

    gl_Position = fs_deep_proj * (fs_deep_view_rot * vec4(vec3(xy, own_top) - fs_deep_cam, 1.0));
    vary_normal = mat3(fs_deep_view_rot) * normal;
    vary_below = fs_deep_proj * (fs_deep_view_rot * vec4(vec3(xy, d.g) - fs_deep_cam, 1.0));
    vary_xy = xy;
    vary_top = own_top;
    vary_slope = length(d.ba);
    vary_surface = d.g;
}
