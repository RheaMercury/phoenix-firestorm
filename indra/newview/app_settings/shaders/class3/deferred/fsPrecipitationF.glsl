// Weather: shades one rain streak or snowflake placed by fsPrecipitationV.glsl. Lit by the sky's
// ambient (the sky probe's, as the ground and the alpha shaders get it) and the sun (or moon)
// colour, with a forward glint on rain and forward scatter on snow. Snow keeps only a fifth of the
// light's colour, so it stays white under any sky. Near flakes show a six-armed crystal, far ones
// a soft dot. Soft against the scene's depth. Alpha blended into the HDR scene (fsprecipitation.cpp).

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

in vec2 vary_quad;
in vec3 vary_pos;
in float vary_alpha;
in float vary_pixels;   // snow: the flake's width on screen, pixels
in float vary_hash;     // snow: the flake's own random number in [0, 1)

uniform sampler2D depthMap;
uniform mat4 fs_inv_proj;   // inverse of the projection the depth was written with
uniform vec2 screen_res;
uniform vec3 sun_dir;       // view space, toward the light
uniform vec3 moon_dir;
uniform int sun_up_factor;
uniform int classic_mode;
uniform int fs_snow;
uniform int fs_splash;      // 1: a splash droplet, a soft disc lit as rain

void calcAtmosphericVarsLinear(vec3 inPositionEye, vec3 norm, vec3 light_dir, out vec3 sunlit, out vec3 amblit,
                               out vec3 additive, out vec3 atten);
vec3 srgb_to_linear(vec3 col);
#ifdef FS_PRECIP_DISPLAY
vec3 linear_to_srgb(vec3 cl);
vec3 toneMap(vec3 color); // tonemapUtilF.glsl
#endif
vec3 fsSampleProbeAmbientCheap(vec3 pos, vec3 norm, vec3 amblit); // reflectionProbeF.glsl

const float SOFT_DEPTH = 0.25; // metres: fades out over this much in front of a surface
const float SPLASH_SOFT_DEPTH = 0.02; // splash droplets live within 0.15 m of the ground
const float SIXTH = 1.0471976;        // 60 degrees, between a crystal's arms
const float FLAKE_TINT = 0.2;         // the share of the light's colour (hue) snow keeps; the rest is grey of its brightness

// View space depth (negative) of the scene at uv, as fsDustMotesV.glsl
float sceneViewZ(vec2 uv)
{
    float d = textureLod(depthMap, uv, 0.0).r;
#ifdef REVERSE_Z
    if (d <= 0.0)
    {
        return -1.0e9; // sky
    }
    float ndc_z = d;
#else
    if (d >= 1.0)
    {
        return -1.0e9; // sky
    }
    float ndc_z = 2.0 * d - 1.0;
#endif
    vec4 p = fs_inv_proj * vec4(uv * 2.0 - 1.0, ndc_z, 1.0);
    return p.z / p.w;
}

// Henyey-Greenstein, even scattering 1, capped so the peak doesn't blow out bloom
float phaseHG(float cos_theta, float g)
{
    float g2 = g * g;
    float denom = 1.0 + g2 - 2.0 * g * cos_theta;
    return min((1.0 - g2) / (denom * sqrt(denom)), 16.0);
}

// A six-armed crystal in the flake's quad (q in -1..1, the flake's edge at 0.67): tapered arms with a
// pair of side branches each and a small hexagonal plate at the centre. Turned by h, arms a little
// longer or shorter by h too. aa is a pixel in the quad's units. Gives the coverage; core is the bright centre.
float crystal(vec2 q, float h, float aa, out float core)
{
    float r = length(q);
    float a = mod(atan(q.y, q.x + 1.0e-6) + h * SIXTH + 0.5 * SIXTH, SIXTH) - 0.5 * SIXTH; // from the nearest arm, -30..30 degrees
    float along = r * cos(a);
    float across = r * abs(sin(a));
    float len = mix(0.52, 0.64, fract(h * 7.31));
    float w = mix(0.06, 0.012, clamp(along / len, 0.0, 1.0));
    float arm = (1.0 - smoothstep(w - aa, w + aa, across)) * (1.0 - smoothstep(len - 0.1, len, along));
    // side branches, 60 degrees off the arm toward its tip, from a little past its middle
    vec2 d = vec2(along, across) - vec2(0.55 * len, 0.0);
    float t = dot(d, vec2(0.5, 0.8660254));
    float off = abs(dot(d, vec2(-0.8660254, 0.5)));
    float branch = (1.0 - smoothstep(0.018 - aa, 0.018 + aa, off)) * smoothstep(-aa, aa, t) * (1.0 - smoothstep(0.08, 0.16, t));
    float plate = 1.0 - smoothstep(0.12 - aa, 0.12 + aa, r * cos(0.5 * SIXTH - abs(a))); // flats between the arms
    core = exp(-80.0 * r * r);
    return max(max(arm, branch), 0.85 * plate);
}

void main()
{
    bool snow = fs_snow != 0;
    float cover;
    float shape = 0.0; // snow: 0 a soft dot, 1 the crystal, by size on screen so nothing pops
    float core = 0.0;
    float arms = 0.0;
    if (snow)
    {
        float disc = exp(-4.5 * dot(vary_quad, vary_quad));
        float aa = fwidth(length(vary_quad)) + 1.0e-4; // outside the branch below, where derivatives hold
        shape = smoothstep(5.0, 14.0, vary_pixels);
        if (shape > 0.0)
        {
            arms = crystal(vary_quad, vary_hash, aa, core);
        }
        cover = mix(disc, max(arms, 0.25 * disc), shape); // a faint soft halo stays around the crystal
    }
    else if (fs_splash != 0)
    {
        cover = exp(-4.5 * dot(vary_quad, vary_quad)); // soft disc
    }
    else
    {
        // thin across, tapered at the ends
        cover = (1.0 - vary_quad.x * vary_quad.x) * (1.0 - smoothstep(0.5, 1.0, abs(vary_quad.y)));
    }
    float a = vary_alpha * cover;
    a *= clamp((vary_pos.z - sceneViewZ(gl_FragCoord.xy / screen_res)) / (fs_splash != 0 ? SPLASH_SOFT_DEPTH : SOFT_DEPTH), 0.0, 1.0);
    if (a < 0.002)
    {
        discard;
    }

    vec3 view_dir = normalize(vary_pos);
    vec3 light_dir = normalize(sun_up_factor == 1 ? sun_dir : moon_dir);
    vec3 sunlit;
    vec3 amblit;
    vec3 additive;
    vec3 atten;
    calcAtmosphericVarsLinear(vary_pos, -view_dir, light_dir, sunlit, amblit, additive, atten);
    // the sky probe's ambient, which lights the lying snow and every alpha surface; the sky settings'
    // ambient alone is far dimmer under a sky with probe ambiance, so the sun's colour took the flakes
    amblit = fsSampleProbeAmbientCheap(vary_pos, -view_dir, amblit); // amblit as it is in classic mode
    if (classic_mode > 0)
    {
        // as the alpha shader's classic branch: sRGB values, scaled, then linear
        sunlit = srgb_to_linear(sunlit * 0.945);
        amblit = srgb_to_linear(amblit * 0.9);
    }

    float cos_theta = dot(view_dir, light_dir); // 1 looking straight toward the light
    vec3 color;
    if (snow)
    {
        color = amblit * 0.9 + sunlit * (0.45 + 0.35 * phaseHG(cos_theta, 0.5));
        float lum = dot(color, vec3(0.2126, 0.7152, 0.0722));
        color = mix(vec3(lum), color, FLAKE_TINT); // white, dim at night, a little warm at sunset
        // the crystal's brighter core, and a faint glint on its arms with the light behind it, more on some flakes
        float glint = pow(max(cos_theta, 0.0), 6.0) * arms * mix(0.3, 1.0, fract(vary_hash * 13.7));
        color *= 1.0 + shape * (0.6 * core + 0.8 * glint);
    }
    else
    {
        color = amblit * 0.6 + sunlit * (0.08 + 0.5 * phaseHG(cos_theta, 0.85));
    }
#ifdef FS_PRECIP_DISPLAY
    // under FSR, after it: into the tone mapped image, so tone mapped here as the scene was (no bloom or grading)
    color = linear_to_srgb(toneMap(color));
#endif
    frag_color = vec4(color, a);
}
