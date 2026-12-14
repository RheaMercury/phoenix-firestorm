// Weather: the lying snow's cover, once per pixel before the lighting (fssnowpass.cpp). Reads the G-buffer, writes
// targets of its own:
//   0-2: the covered G-buffer the local light passes read in place of the G-buffer (fs_snow_gbuffer)
//   3:   rgb the snow's own colour (linear), a its roughness
//   4:   xyz the snow's own normal (eye space), w the cover as the sun pass shows it
// The sun pass (softenLightF.glsl fs_snow_mix) mixes 3 and 4 over its wet material. The local light passes never
// had the avatars' capsules (FS_AVATAR_OCCLUSION, the sun pass only): their cover is the one without them.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_data[5];

in vec2 vary_fragcoord;

GBufferInfo getGBuffer(vec2 screenpos);
vec4 getNormRaw(vec2 screenpos);
float getDepth(vec2 pos_screen);
vec4 getPositionWithDepth(vec2 pos_screen, float depth);
// fsSnowCoverF.glsl
void fs_snow_derivs(vec3 pos);
void fs_snow_surface(vec3 pos, GBufferInfo gb, out vec3 pos_agent, out vec3 rain_geo_n, out vec3 snow_geo_n, out bool foliage, out bool deep);
void fs_snow_layer(vec3 pos, vec3 geo_n, bool foliage, bool deep, out vec3 snow_base, out float snow_rough, out vec3 snow_n,
                   out float cover, out float cover_bare);
void fs_snow_gbuffer(inout GBufferInfo gb, vec3 snow_base, float snow_rough, vec3 snow_n, float cover);
// globalF.glsl
vec4 encodeNormal(vec3 n, float env, float gbuffer_flag);
vec4 encodeNormalGeo(vec3 n, vec3 geometric_normal, float gbuffer_flag);

void main()
{
    vec2 tc = vary_fragcoord.xy;
    vec3 pos = getPositionWithDepth(tc, getDepth(tc)).xyz;
    fs_snow_derivs(pos); // uniform control flow: nothing above branches

    GBufferInfo gb = getGBuffer(tc);
    vec4 raw_normal = getNormRaw(tc);
    vec3 pos_agent;
    vec3 rain_geo_n;
    vec3 geo_n;
    bool foliage;
    bool deep;
    fs_snow_surface(pos, gb, pos_agent, rain_geo_n, geo_n, foliage, deep);
    vec3 snow_base;
    float snow_rough;
    vec3 snow_n;
    float cover;
    float cover_bare;
    fs_snow_layer(pos_agent, geo_n, foliage, deep, snow_base, snow_rough, snow_n, cover, cover_bare);
    frag_data[3] = vec4(snow_base, snow_rough);
    frag_data[4] = vec4(snow_n, cover);

    // the bare pixel as stored, unless covered
    frag_data[0] = gb.albedo;
    frag_data[1] = gb.specular;
    frag_data[2] = raw_normal;
    if (cover_bare > 0.0)
    {
        bool was_pbr = GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_PBR);
        vec3 bare_normal = gb.normal;
        fs_snow_gbuffer(gb, snow_base, snow_rough, snow_n, cover_bare);
        frag_data[0] = gb.albedo;
        frag_data[1] = gb.specular; // half floats: a PBR pixel's roughness whole in green, as fs_snow_gbuffer left it
        if (GET_GBUFFER_FLAG(gb.gbufferFlag, GBUFFER_FLAG_HAS_PBR))
        {
            // the flag plain PBR, as fs_snow_gbuffer set it. A PBR pixel keeps its geometric normal; a legacy one
            // turned PBR gets its bare shading normal, which getGBuffer gave it as its geometric normal while legacy
            frag_data[2] = was_pbr ? encodeNormal(gb.normal, raw_normal.b, GBUFFER_FLAG_HAS_PBR)
                                   : encodeNormalGeo(gb.normal, bare_normal, GBUFFER_FLAG_HAS_PBR);
        }
        else
        {
            frag_data[2] = encodeNormal(gb.normal, gb.envIntensity, raw_normal.a);
        }
    }
}
