// Weather: snow trails. The trail map's draw (fssnowtrails.cpp): one instance per print, a quad
// over its oval, drawn into a square of fs_trail_draw.z metres around the camera. The prints come
// from a buffer, two texels each, the strength already worked out on the CPU (refill and the fade
// with distance), so nothing here depends on the snowfall:
//   texel 2i     xy: centre, metres from the map's corner; z: heading (radians from +x); w: half length
//   texel 2i+1   x: width ratio (half width / half length); y: underside (agent z); z: allowance; w: strength

/*[EXTRA_CODE_HERE]*/

in vec3 position; // quad corner, each of x and y -1 or 1

out vec2 vary_local;           // metres from the print's centre: x along its heading, y across
out vec2 vary_xy;              // agent space
flat out vec4 vary_print;      // xy: the oval's half axes (m), z: underside, w: allowance
flat out float vary_strength;

uniform samplerBuffer fs_trail_prints;
uniform vec4 fs_trail_draw;    // xy: the map's corner (agent space), z: its side (m)

const float FS_TRAIL_MARGIN = 0.03; // a texel past the oval, so its soft edge is rasterised whole
const float FS_TRAIL_MIN_AXIS = 0.005;

void main()
{
    vec4 a = texelFetch(fs_trail_prints, gl_InstanceID * 2);
    vec4 b = texelFetch(fs_trail_prints, gl_InstanceID * 2 + 1);
    vec2 radii = max(vec2(a.w, a.w * b.x), vec2(FS_TRAIL_MIN_AXIS));
    vec2 local = position.xy * (radii + FS_TRAIL_MARGIN);
    vec2 along = vec2(cos(a.z), sin(a.z));
    vec2 across = vec2(-along.y, along.x);
    vec2 rel = a.xy + along * local.x + across * local.y;

    gl_Position = vec4(rel / fs_trail_draw.z * 2.0 - 1.0, 0.0, 1.0);
    vary_local = local;
    vary_xy = fs_trail_draw.xy + rel;
    vary_print = vec4(radii, b.y, b.z);
    vary_strength = b.w;
}
