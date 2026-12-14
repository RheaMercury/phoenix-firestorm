// Weather: the whiteout. One full screen pass under the rain or snow (fsprecipitation.cpp): the scene
// fades with distance toward snow white. Lit as the flakes (fsPrecipitationF.glsl): its brightness follows the
// light (so a night blizzard is dark, not glowing), and it keeps only a fifth of the sky's and sun's colour.
// f = 1 - exp(-dist / fs_visibility). Sky pixels count as fs_sky_dist away (the
// far clip), so the sky and the edge of the draw distance fade alike; in a blizzard both are hidden.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D depthMap;
uniform mat4 fs_inv_proj;     // inverse of the projection the depth was written with
uniform vec2 screen_res;
uniform vec3 sun_dir;         // view space, toward the light
uniform vec3 moon_dir;
uniform int sun_up_factor;
uniform int classic_mode;
uniform float fs_visibility;  // metres
uniform float fs_sky_dist;    // metres, where the sky counts as
uniform vec3 fs_cam_agent;    // <FS:Trish/> Weather: the camera, agent space (the roof map's space)

void calcAtmosphericVarsLinear(vec3 inPositionEye, vec3 norm, vec3 light_dir, out vec3 sunlit, out vec3 amblit,
                               out vec3 additive, out vec3 atten);
vec3 srgb_to_linear(vec3 col);
vec3 fsSampleProbeAmbientCheap(vec3 pos, vec3 norm, vec3 amblit); // reflectionProbeF.glsl
float fs_sheltered(vec3 pos_agent); // <FS:Trish/> Weather: fsShelterF.glsl, 0 in the open or with no roof map

void main()
{
    vec2 uv = gl_FragCoord.xy / screen_res;
    float d = textureLod(depthMap, uv, 0.0).r;
#ifdef REVERSE_Z
    bool sky = d <= 0.0;
    float ndc_z = d;
    const float NEAR_Z = 1.0;
#else
    bool sky = d >= 1.0;
    float ndc_z = 2.0 * d - 1.0;
    const float NEAR_Z = -1.0;
#endif
    vec4 near_p = fs_inv_proj * vec4(uv * 2.0 - 1.0, NEAR_Z, 1.0); // finite on every pixel
    vec3 ray = normalize(near_p.xyz / near_p.w);
    float dist = fs_sky_dist;
    if (!sky)
    {
        vec4 p = fs_inv_proj * vec4(uv * 2.0 - 1.0, ndc_z, 1.0);
        dist = length(p.xyz / p.w);
    }
    float f = 1.0 - exp(-dist / fs_visibility);
    // <FS:Trish> Weather: none from under a roof, the edge as soft as the map's texel
    f *= 1.0 - fs_sheltered(fs_cam_agent);
    // </FS:Trish>

    vec3 light_dir = normalize(sun_up_factor == 1 ? sun_dir : moon_dir);
    vec3 sunlit;
    vec3 amblit;
    vec3 additive;
    vec3 atten;
    calcAtmosphericVarsLinear(ray * 20.0, -ray, light_dir, sunlit, amblit, additive, atten);
    amblit = fsSampleProbeAmbientCheap(ray * 20.0, -ray, amblit); // the sky probe's, as the flakes
    if (classic_mode > 0)
    {
        // as fsPrecipitationF.glsl: sRGB values, scaled, then linear
        sunlit = srgb_to_linear(sunlit * 0.945);
        amblit = srgb_to_linear(amblit * 0.9);
    }
    vec3 lit = amblit * 0.9 + sunlit * 0.45; // the flakes' light without their forward scatter
    float brightness = dot(lit, vec3(0.2126, 0.7152, 0.0722));
    frag_color = vec4(vec3(0.94, 0.96, 1.0) * mix(vec3(brightness), lit, 0.2), f); // snow white, a fifth tinted as the flakes
}
