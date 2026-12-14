// Weather: snow trails. One print's oval in the trail map (fssnowtrails.cpp, fsSnowTrailV.glsl),
// blended with max: strength times the oval's falloff, 1 inside, down to 0 at its outline over a
// soft 0.025 m edge. The print presses only where it reaches the topmost surface the roof map sees
// here: its underside no higher than the surface plus its allowance (a body floating higher leaves
// nothing) and no lower than 0.3 m under it (a roof above someone walking under it stays clean), at
// any of the four texels a bilinear read takes, so the edge of a floor or kerb keeps the prints
// beside it (twin: fsweather::printReaches). Where the roof map sees no surface, nothing is written.

out vec4 frag_color;

in vec2 vary_local;
in vec2 vary_xy;
flat in vec4 vary_print;
flat in float vary_strength;

// fsShelterF.glsl
uniform sampler2D fs_shelter_map;
float fs_shelter_texel_height(ivec2 t);
vec2 fs_shelter_uv(vec2 xy);

uniform float fs_trail_debug; // FSWeatherTrailDebug: 2 skips the surface test

const float FS_TRAIL_EDGE = 0.025;
const float FS_TRAIL_BELOW = 0.3;

// Twin of fsweather::printReaches (FS_SHELTER_NONE, -1e9: never)
bool fs_trail_reaches(float underside, float allowance, float top)
{
    return underside <= top + allowance && underside >= top - FS_TRAIL_BELOW;
}

void main()
{
    // distance to the oval's outline, negative inside (a close approximation for an ellipse)
    vec2 r = vary_print.xy;
    float k0 = length(vary_local / r);
    float k1 = length(vary_local / (r * r));
    float d = k1 > 1.0e-6 ? k0 * (k0 - 1.0) / k1 : -1.0;
    float v = vary_strength * (1.0 - smoothstep(-FS_TRAIL_EDGE, 0.0, d));
    if (!(v > 0.0))
    {
        discard;
    }

    if (fs_trail_debug < 1.5)
    {
        ivec2 b = ivec2(floor(fs_shelter_uv(vary_xy) * vec2(textureSize(fs_shelter_map, 0)) - 0.5));
        float u = vary_print.z;
        float a = vary_print.w;
        if (!(fs_trail_reaches(u, a, fs_shelter_texel_height(b)) || fs_trail_reaches(u, a, fs_shelter_texel_height(b + ivec2(1, 0)))
              || fs_trail_reaches(u, a, fs_shelter_texel_height(b + ivec2(0, 1))) || fs_trail_reaches(u, a, fs_shelter_texel_height(b + ivec2(1, 1)))))
        {
            discard;
        }
    }
    frag_color = vec4(v, 0.0, 0.0, 0.0);
}
