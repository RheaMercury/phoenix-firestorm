/**
 * @file fsviewershaders.cpp
 * @brief The fork's shader programs, permutations and load steps, called from LLViewerShaderMgr
 * (llviewershadermgr.cpp), which keeps one call per step. Moved out of that file so a rewrite of
 * Linden's shader loading leaves a short list of hook points to find again.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "fsrender/core/fsviewershaders.h"

#include "llviewershadermgr.h"
#include "llappviewer.h"
#include "llviewercontrol.h"
#include "llenvironment.h"
#include "llviewercamera.h"
#include "pipeline.h"
#include "llvertexbuffer.h"
#include "llfile.h"
#include "lldiriterator.h"
#include "hbxxh.h"

#include "fsreversez.h"
#include "fstaajitter.h"
#include "fsrender/post/fsjitter.h"
#include "fsrender/post/fsfsr.h"
#include "fsrender/core/fsrenderlifecycle.h"
#include "fsrender/core/fsframehooks.h"
#include "fsrender/core/fsviewerwindow.h" // pixelScale
#include "llviewerwindow.h"
#include "fsrender/lighting/fslightcaustics.h"
#include "fsrender/environment/fsvolumetricfog.h"
#include "fsrender/environment/fsaerialperspective.h"
#include "fsrender/shadows/fsphotoshadows.h"
#include "fsrender/post/fslensflare.h"
#include "fsrender/lighting/fspointlightbatch.h"
#include "fsrender/lighting/fsclusteredlights.h"
#include "fsrender/shadows/fspointlightshadows.h"
#include "fsrender/environment/fswindfield.h"
#include "fsrender/lighting/fsspotlightbatch.h"
#include "fsrender/gpudriven/fsgpudrivenmaterials.h"
#include "fsrender/gpudriven/fsgpudrivendraws.h"
#include "fsrender/shadows/fsshadowdepthfit.h"
#include "fsrender/shadows/fsscreenspaceshadows.h"
#include "fsrender/lighting/fstiledsoften.h"
#include "fsrender/lighting/fsprobeblend.h"
#include "fsrender/lighting/fsproberelight.h"
#include "fsrender/shadows/fsshadowsinglepass.h"
#include "fsrender/transparency/fsalphaambient.h"
#include "fsrender/transparency/fssoftparticles.h"
#include "fsrender/transparency/fslowresparticles.h"
#include "fsrender/avatars/fsavatarocclusion.h"
#include "fssnowmemory.h" // Weather: lying snow
#include "fsshelter.h" // Weather: the roof map
#include "fsweather.h" // Weather: FS_AVATAR_WEATHER while loaded
#include "fsprecipitation.h" // Weather: the forward alpha's haze

using std::make_pair;

extern bool gCubeSnapshot;
extern U32 gFrameCount; // FSRenderCreaseAO: the noise offset while FSR's jitter runs

bool LLViewerShaderMgr::sRiggedLocalOrigin = false;

// The fork's programs and flags from loadShadersDeferred (extern in fsshaderprograms.h)
LLGLSLShader            gFSBatchedPointLightProgram; // instanced point lights
LLGLSLShader            gFSBatchedSpotLightProgram; // instanced unshadowed spotlights
LLGLSLShader            gFSBatchedSpotShinyProgram; // what they give shiny legacy pixels outside their cones
LLGLSLShader            gFSPBRAlphaImpostorProgram; // blended PBR surfaces in an avatar impostor's bake
static LLGLSLShader     sFSSkinnedPBRAlphaImpostorProgram;
LLGLSLShader            gFSDeferredSkinnedAlphaNoDiscardProgram; // FSRenderAlphaRiggedNoDiscard

// Sun rays, bloom and lens effects
LLGLSLShader            gFSSunRaysProgram;
LLGLSLShader            gFSSunRaysCompositeProgram;
LLGLSLShader            gFSUnderwaterRaysProgram; // Underwater light rays
LLGLSLShader            gFSSpotVolumetricProgram;
LLGLSLShader            gFSSpotVolumetricCompositeProgram;
LLGLSLShader            gFSVolumetricCompositeProgram; // FSRenderMergePostPasses
LLGLSLShader            gFSSpotVolumetricTemporalProgram; // FSRenderSpotVolumetricTemporal
LLGLSLShader            gFSDustMotesProgram; // Dust motes
LLGLSLShader            gFSPrecipitationProgram; // Weather
LLGLSLShader            gFSPrecipitationDisplayProgram; // Weather under FSR
LLGLSLShader            gFSLightningProgram; // Weather: lightning bolts
LLGLSLShader            gFSWhiteoutProgram; // Weather: the haze (rain's and snow's whiteout, fog and dust)
LLGLSLShader            gFSOpenSeaFrontProgram; // Weather: the fog bank over open sea
LLGLSLShader            gFSOpenSeaFrontMarchProgram; // Weather: its march, at half resolution
LLGLSLShader            gFSLensDropsProgram; // Weather: drops on the camera lens
LLGLSLShader            gFSPuddleMaskProgram; // Weather under FSR: the moving puddles, for its media mask
LLGLSLShader            gFSSnowMemoryProgram; // Weather: lying snow
LLGLSLShader            gFSShelterCombineProgram; // Weather: the roof map's combine pass
LLGLSLShader            gFSShelterLeeProgram; // Weather: the roof map's lee pass
LLGLSLShader            gFSSnowTrailProgram; // Weather: snow trails
LLGLSLShader            gFSDeepSnowNodeProgram; // Weather: deep snow
LLGLSLShader            gFSDeepSnowVertProgram; // Weather: deep snow, the grid's per-node work
LLGLSLShader            gFSDeepSnowProgram; // Weather: deep snow
LLGLSLShader            gFSDeepSnowCarveProgram; // Weather: deep snow, carving the prints per pixel
LLGLSLShader            gFSSnowPassProgram; // Weather: lying snow, the cover before the lighting
LLGLSLShader            gFSSnowPassRainProgram;
LLGLSLShader            gFSSnowPassSnowProgram;
LLGLSLShader            gFSBloomPrefilterProgram;
LLGLSLShader            gFSBloomDownProgram;
LLGLSLShader            gFSBloomUpProgram;
LLGLSLShader            gFSGlowAddProgram;
LLGLSLShader            gFSBloomStreakProgram; // Anamorphic streaks
LLGLSLShader            gFSDualFilterDownProgram; // FSRenderDualFilterBlur
LLGLSLShader            gFSDualFilterUpProgram; // FSRenderDualFilterBlur
LLGLSLShader            gFSLensDirtProgram;
LLGLSLShader            gFSLensEffectsProgram;
LLGLSLShader            gFSAvatarMatteProgram;
LLGLSLShader            gFSPointShadowAtlasProgram; // FSRenderLocalLightShadowDebug
LLGLSLShader            gFSDynResUpscaleProgram; // Dynamic resolution
LLGLSLShader            gFSNISUpscaleProgram; // NVIDIA Image Scaling
LLGLSLShader            gFSSkinSSSProgram;
LLGLSLShader            gFSGTAOHalfProgram; // Half-resolution GTAO
// GCP: screen-space reflections
LLGLSLShader            gScreenSpaceReflTraceProgram;
LLGLSLShader            gSSRWaterProgram;
LLGLSLShader            gHiZReduceProgram;
LLGLSLShader            gFSIndirectHalfProgram; // FSRenderBentNormals, FSRenderSSGI
LLGLSLShader            gFSIndirectTemporalProgram;

// Weighted blended order-independent transparency
LLGLSLShader            gFSWBOITCompositeProgram;
bool                    gFSAlphaWBOITShaders = false;  // the alpha shaders were built with FS_WBOIT
bool                    gFSAlphaHybridOITShaders = false; // and with FS_HAIR, rigged and not (FSRenderAlphaHybridOIT)
bool                    gFSAlphaVBOITShaders = false;  // and with FS_VBOIT and fsVBOITF.glsl (FSRenderAlphaVBOIT)
LLGLSLShader            gFSWBOITGlassCompositeProgram; // FSRenderAlphaGlassScattering: the composite with FS_GLASS

// Coloured shadows: translucent casters into the sun cascades' colour maps
LLGLSLShader            gFSColoredShadowProgram;
LLGLSLShader            gFSSkinnedColoredShadowProgram;
LLGLSLShader            gFSColoredShadowPBRProgram;
LLGLSLShader            gFSSkinnedColoredShadowPBRProgram;
bool                    gFSColoredShadowShaders = false;    // the caster programs are built and the soften program samples the maps

// llviewershadermgr.cpp's own helpers, under the names the moved code uses
static bool make_rigged_variant(LLGLSLShader& shader, LLGLSLShader& riggedShader)
{
    return fs_make_rigged_variant(shader, riggedShader);
}

static void add_common_permutations(LLGLSLShader* shader)
{
    fs_add_common_permutations(shader);
}

// FSRenderColoredShadows with sun shadows, as fsBeginDeferredShaders found it
static bool sFSUseColoredShadow = false;

// Coloured shadows (FSRenderColoredShadows): the programs that draw alpha-blended
// casters into the sun cascades' colour maps. Legacy prims reuse the alpha mask shadow vertex
// shader, glTF materials the glTF one; both share one fragment shader.
static void unload_fs_colored_shadow_casters()
{
    gFSColoredShadowProgram.unload();
    gFSSkinnedColoredShadowProgram.unload();
    gFSColoredShadowPBRProgram.unload();
    gFSSkinnedColoredShadowPBRProgram.unload();
    gFSColoredShadowShaders = false;
}

static bool load_fs_colored_shadow_casters(S32 shader_level)
{
    gFSColoredShadowProgram.mName = "FS Coloured Shadow Caster Shader";
    gFSColoredShadowProgram.mFeatures.mIndexedTextureChannels = LLGLSLShader::sIndexedTextureChannels;
    gFSColoredShadowProgram.mShaderFiles.clear();
    gFSColoredShadowProgram.clearPermutations();
    gFSColoredShadowProgram.mShaderFiles.push_back(make_pair("deferred/shadowAlphaMaskV.glsl", GL_VERTEX_SHADER));
    gFSColoredShadowProgram.mShaderFiles.push_back(make_pair("deferred/fsColoredShadowCasterF.glsl", GL_FRAGMENT_SHADER));
    gFSColoredShadowProgram.mShaderLevel = shader_level;
    bool success = make_rigged_variant(gFSColoredShadowProgram, gFSSkinnedColoredShadowProgram);
    success = success && gFSColoredShadowProgram.createShader();

    if (success)
    {
        gFSColoredShadowPBRProgram.mName = "FS Coloured Shadow glTF Caster Shader";
        gFSColoredShadowPBRProgram.mShaderFiles.clear();
        gFSColoredShadowPBRProgram.clearPermutations();
        gFSColoredShadowPBRProgram.mShaderFiles.push_back(make_pair("deferred/pbrShadowAlphaMaskV.glsl", GL_VERTEX_SHADER));
        gFSColoredShadowPBRProgram.mShaderFiles.push_back(make_pair("deferred/fsColoredShadowCasterF.glsl", GL_FRAGMENT_SHADER));
        gFSColoredShadowPBRProgram.mShaderLevel = shader_level;
        gFSColoredShadowPBRProgram.addPermutation("FS_PBR_CASTER", "1");
        success = make_rigged_variant(gFSColoredShadowPBRProgram, gFSSkinnedColoredShadowPBRProgram);
        success = success && gFSColoredShadowPBRProgram.createShader();
    }

    if (!success)
    {
        LL_WARNS("ShaderLoading") << "FS coloured shadow casters failed to build, coloured shadows stay off" << LL_ENDL;
        unload_fs_colored_shadow_casters();
    }
    return success;
}

// FSRenderShadowSlopeBias: the deferred sun programs give the sun shadow lookup the
// surface's normal from the depth buffer (fsShadowSlopeF.glsl)
void fs_add_shadow_slope_bias(LLGLSLShader& shader)
{
    if (gSavedSettings.getBOOL("FSRenderShadowSlopeBias") && gSavedSettings.getS32("RenderShadowDetail") > 0)
    {
        shader.mShaderFiles.push_back(make_pair("deferred/fsShadowSlopeF.glsl", GL_FRAGMENT_SHADER));
        shader.addPermutation("FS_SHADOW_DEPTH_SLOPE", "1");
    }
}

// Cloud shadows: an extra term of the deferred sun shadow, in
// fsShadowExtrasF.glsl, which joins the sun programs only while cloud shadows are on
void add_sun_shadow_extras(LLGLSLShader& shader)
{
    static LLCachedControl<bool> cloud_shadows(gSavedSettings, "FSRenderCloudShadows", false);
    if (gSavedSettings.getS32("RenderShadowDetail") <= 0 || !cloud_shadows)
    {
        return; // the light map's sun channel is only read with sun shadows on
    }
    shader.mShaderFiles.push_back(make_pair("deferred/fsShadowExtrasF.glsl", GL_FRAGMENT_SHADER));
    if (cloud_shadows)
    {
        shader.addPermutation("FS_CLOUD_SHADOWS", "1");
    }
}

// Half-resolution GTAO (FSRenderGTAOHalfRes): builds the pass that evaluates GTAO
// once per 2x2 pixels (fsGTAOHalfF.glsl with the unchanged fsGTAOF.glsl) and returns the file
// the sun program links for its FS_GTAO term: the joint bilateral upsample of that pass, or the
// full-resolution GTAO when the setting is off or the pass did not build.
static std::string fs_load_gtao_half(S32 shader_level, S32 slices)
{
    static LLCachedControl<bool> half_res(gSavedSettings, "FSRenderGTAOHalfRes", false);

    gFSGTAOHalfProgram.unload();
    if (!half_res)
    {
        return "deferred/fsGTAOF.glsl";
    }

    gFSGTAOHalfProgram.mName = "FS GTAO Half Resolution";
    gFSGTAOHalfProgram.mFeatures.isDeferred = true;
    gFSGTAOHalfProgram.mShaderFiles.clear();
    gFSGTAOHalfProgram.clearPermutations();
    gFSGTAOHalfProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
    gFSGTAOHalfProgram.mShaderFiles.push_back(make_pair("deferred/fsGTAOHalfF.glsl", GL_FRAGMENT_SHADER));
    gFSGTAOHalfProgram.mShaderFiles.push_back(make_pair("deferred/fsGTAOF.glsl", GL_FRAGMENT_SHADER));
    gFSGTAOHalfProgram.addPermutation("FS_GTAO_SLICES", llformat("%d", slices));
    gFSGTAOHalfProgram.mShaderLevel = shader_level;
    if (!gFSGTAOHalfProgram.createShader())
    {
        LL_WARNS("ShaderLoading") << "FS GTAO half resolution failed to build, GTAO stays full resolution" << LL_ENDL;
        gFSGTAOHalfProgram.unload();
        return "deferred/fsGTAOF.glsl";
    }
    return "deferred/fsGTAOUpsampleF.glsl";
}

// Specular AA: the tunable roughness filter (fsSpecularAAF.glsl) for the G-buffer
// writers. Strength and threshold are uniforms, uploaded in updateShaderUniforms. Call before
// make_rigged_variant so the skinned copy gets the define and the file too.
void add_specular_aa(LLGLSLShader* shader)
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSRenderSpecularAA", false);

    if (enabled)
    {
        shader->addPermutation("FS_SPECULAR_AA", "1");
        shader->mShaderFiles.push_back(make_pair("deferred/fsSpecularAAF.glsl", GL_FRAGMENT_SHADER));
    }
}

// Terrain anti-tiling (FSRenderTerrainAntiTiling): 0 off, 1 macro variation, 2 hex tiling
static S32 fs_terrain_anti_tiling_mode()
{
    static LLCachedControl<S32> mode(gSavedSettings, "FSRenderTerrainAntiTiling", 0);
    return llclamp((S32)mode, 0, 2);
}

// Every program that links a terrain fragment shader (legacy, PBR, and the paint map bake, which links
// pbrterrainUtilF.glsl) gets the functions it calls while the global define is set
void add_terrain_anti_tiling(LLGLSLShader* shader)
{
    if (LLGLSLShader::sGlobalDefines.count("FS_TERRAIN_ANTI_TILING"))
    {
        // The program's own shader files only see its mDefines, not the global ones (those reach the basic objects)
        shader->addPermutation("FS_TERRAIN_ANTI_TILING", LLGLSLShader::sGlobalDefines["FS_TERRAIN_ANTI_TILING"]);
        shader->mShaderFiles.push_back(make_pair("deferred/fsTerrainAntiTilingF.glsl", GL_FRAGMENT_SHADER));
        shader->mShaderFiles.push_back(make_pair("deferred/fsHexTileF.glsl", GL_FRAGMENT_SHADER)); // Weather: the hex cells and hashes, shared with the lying snow
    }
}

// Weather: the lying snow's cover (fsSnowCoverF.glsl and the files it calls); a runtime branch, as in the sun pass,
// so the weather never rebuilds the program
void fs_add_snow_cover(LLGLSLShader& shader)
{
    shader.mShaderFiles.push_back(make_pair("deferred/fsSnowCoverF.glsl", GL_FRAGMENT_SHADER));
    shader.mShaderFiles.push_back(make_pair("environment/fsRainNoiseF.glsl", GL_FRAGMENT_SHADER)); // the puddle noise it shares
    shader.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
    shader.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_FRAGMENT_SHADER));
    shader.mShaderFiles.push_back(make_pair("deferred/fsHexTileF.glsl", GL_FRAGMENT_SHADER));
    shader.mShaderFiles.push_back(make_pair("deferred/fsWeatherLayerF.glsl", GL_FRAGMENT_SHADER)); // the layer's packing
}

// Weather: snow and wetness on avatars (fsAvatarWeatherF.glsl), in the programs that draw avatars' opaque
// surfaces, while weather is on (FS_AVATAR_WEATHER, which the global defines don't carry into a program's own
// files: it is the program's permutation too); otherwise the program is built as before. Call it after
// clearPermutations and before make_rigged_variant, which copies the files and defines (so do the GPU-driven builds).
void fs_attach_avatar_weather(LLGLSLShader& shader)
{
    if (LLGLSLShader::sGlobalDefines.count("FS_AVATAR_WEATHER"))
    {
        shader.addPermutation("FS_AVATAR_WEATHER", "1");
        shader.mShaderFiles.push_back(make_pair("deferred/fsAvatarWeatherF.glsl", GL_FRAGMENT_SHADER));
    }
}

// FSRenderAlphaClusteredLights: the clustered point light loop (fsClusteredLightUtilF.glsl) in the programs that
// light blended surfaces in place, so that they can take the main view's point lights from the lists the opaque
// surfaces take them from (FSClusteredLights::uploadForward). Built in whatever the settings, as whether it is used
// is a uniform; its two samplers sit on fixed units, which the driver must have. Call it where
// fs_attach_avatar_weather goes: before make_rigged_variant, so the rigged, GPU-driven and splat copies get it too.
void fs_attach_alpha_clustered_lights(LLGLSLShader& shader)
{
    if (FSClusteredLights::forwardUnitsAvailable())
    {
        shader.addPermutation("FS_ALPHA_CLUSTERED", "1");
        shader.mShaderFiles.push_back(make_pair("deferred/fsClusteredLightUtilF.glsl", GL_FRAGMENT_SHADER));
    }
}

void fs_attach_alpha_ambient_grid(LLGLSLShader& shader)
{
    // only the class 3 lighting walks the probes; below it there is nothing to replace
    if (FSAlphaAmbient::supported() && LLViewerShaderMgr::instance()->mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED] >= 3)
    {
        shader.addPermutation("FS_ALPHA_AMBIENT_GRID", "1");
        shader.mShaderFiles.push_back(make_pair("deferred/fsAlphaAmbientF.glsl", GL_FRAGMENT_SHADER));
    }
}

// Bicubic upsampling (FSRenderBicubicUpsample): the cubic filters of fsBicubicF.glsl for
// the programs that filter a reduced resolution buffer up (sun ray and projector light composites,
// the bloom fetch of the tone mapper) or fetch a history between texels (the projector light and sun shadow
// temporal passes; the indirect light's reads its history texel by texel now, depth-aware)
void add_bicubic(LLGLSLShader* shader)
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSRenderBicubicUpsample", false);
    if (enabled)
    {
        shader->addPermutation("FS_BICUBIC", "1");
        shader->mShaderFiles.push_back(make_pair("deferred/fsBicubicF.glsl", GL_FRAGMENT_SHADER));
    }
}

// Soft particles (FSRenderSoftParticles): the depth fade (fsSoftParticlesF.glsl) for the
// programs particles are drawn with: world alpha, fullbright alpha and glow, never the rigged or HUD
// ones. Call after make_rigged_variant, so the skinned copy stays as it was.
void add_soft_particles(LLGLSLShader* shader)
{
    if (FSSoftParticles::enabled())
    {
        shader->addPermutation("FS_SOFT_PARTICLES", "1");
        shader->mShaderFiles.push_back(make_pair("deferred/fsSoftParticlesF.glsl", GL_FRAGMENT_SHADER));
    }
}

// FSRenderAlphaVBOIT (fsvboit.cpp): every program that gets FS_WBOIT gets FS_VBOIT and the transmittance
// lookup (fsVBOITF.glsl) too, while loadShadersDeferred finds the setting on and the driver able. The file goes on
// once: a static program can pass its files to its rigged variant and take FS_WBOIT again after. The splat itself
// is only in the splat copies of these programs (FSVBOIT::noteSplatSource before each createShader).
static bool sFSUseVBOIT = false;
// The splat copies of those programs (FSVBOIT::splatProgram) were built: only they hold the splat's image atomics
static bool sFSVBOITSplatReady = false;

// Programs the deferred load can do without in some way, submitted to its parallel compile batch with the others:
// what to do with each once it is known whether it built (fsFinishOptionalPrograms), false when the load failed for
// it. One at a time outside the batch, as they were built, each held up the submission of the rest for its compile.
typedef std::function<bool(bool)> fs_optional_done_t;
static std::vector<std::pair<LLGLSLShader*, fs_optional_done_t>> sFSOptionalPrograms;

static bool fs_create_optional(LLShaderMgr& mgr, LLGLSLShader& shader, const fs_optional_done_t& done)
{
    const bool built = mgr.fsCreateOptional(&shader);
    if (built && shader.fsIsPending())
    {
        sFSOptionalPrograms.emplace_back(&shader, done);
        return true;
    }
    return done(built);
}

bool fsFinishOptionalPrograms(LLShaderMgr& mgr, bool success)
{
    std::vector<std::pair<LLGLSLShader*, fs_optional_done_t>> optional;
    optional.swap(sFSOptionalPrograms);
    FSAlphaCopies::finish();
    for (const auto& entry : optional)
    {
        success = entry.second(mgr.fsFinishOptional(entry.first)) && success;
    }
    if (sFSVBOITSplatReady && !FSVBOIT::finishSplatPrograms())
    {
        sFSVBOITSplatReady = false;
        gFSAlphaVBOITShaders = false;
    }
    return success;
}
void add_fs_vboit(LLGLSLShader& shader)
{
    if (!sFSUseVBOIT)
    {
        return;
    }
    shader.addPermutation("FS_VBOIT", "1");
    for (const auto& file : shader.mShaderFiles)
    {
        if (file.first == "deferred/fsVBOITF.glsl")
        {
            return;
        }
    }
    shader.mShaderFiles.push_back(make_pair("deferred/fsVBOITF.glsl", GL_FRAGMENT_SHADER));
}

// FS_HAIR goes on the rigged world alpha shaders, and the static shader keeps it too (make_rigged_variant copies
// the defines): every user of the split needs it on both.
// Hybrid order-independent transparency (FSRenderAlphaHybridOIT, see LLDrawPoolAlpha::renderHybridOIT)
// needs both on every world alpha shader, rigged and not: FS_HAIR for the core and fringe split,
// FS_WBOIT for the fringe accumulation.
// FSRenderAlphaPlainCorePrepass (LLDrawPoolAlpha::renderPlainCorePrepass) needs FS_HAIR on every world alpha shader
// too, rigged and not, for its depth only pass (fs_hair_pass 4).
bool fs_plain_core_prepass_shaders()
{
    static LLCachedControl<bool> plain(gSavedSettings, "FSRenderAlphaPlainCorePrepass", false);
    return plain;
}

// gFSAlphaHybridOITShaders is set by fsBeginDeferredShaders, before any program that asks is built
bool fs_use_fs_hair()
{
    return gFSAlphaHybridOITShaders || fs_plain_core_prepass_shaders(); // FSRenderAlphaVBOIT on its own: the hybrid's shaders
}

bool make_rigged_variant_fs_hair(LLGLSLShader& shader, LLGLSLShader& riggedShader)
{
    const bool hair = fs_use_fs_hair();
    const bool hybrid = gFSAlphaHybridOITShaders;
    if (hair)
    {
        shader.addPermutation("FS_HAIR", "1");
    }
    if (hybrid)
    {   // the caller adds it back for the static shader, as without the hybrid
        shader.addPermutation("FS_WBOIT", "1");
        add_fs_vboit(shader); // FSRenderAlphaVBOIT
    }
    bool success = make_rigged_variant(shader, riggedShader);
    FSVBOIT::noteSplatSource(riggedShader); // FSRenderAlphaVBOIT: its splat copy, with the hybrid OIT
    if (hybrid)
    {
        shader.removePermutation("FS_WBOIT");
        shader.removePermutation("FS_VBOIT"); // FSRenderAlphaVBOIT
    }
    return success;
}

// Avatar skin lighting in the deferred light passes (fsSkinUtil.glsl), on the avatar
// marking of FSRenderSkinSSS. sun: the sun light program (softenLightF.glsl); otherwise a local
// light program. Each takes the options it implements; with none of them on, the program is
// built exactly as before. Tunables are uniforms (fs_bind_skin_lighting in pipeline.cpp).
void fs_add_skin_lighting(LLGLSLShader& shader, bool sun)
{
    // Weather: the local lights read the weather layer the snow pass wrote (fsWeatherLayerF.glsl), so they light
    // the wet, puddled or covered ground. Only while weather is loaded (FS_WEATHER); the sun program adds it itself.
    if (!sun && LLGLSLShader::sGlobalDefines.count("FS_WEATHER"))
    {
        shader.mShaderFiles.push_back(make_pair("deferred/fsWeatherLayerF.glsl", GL_FRAGMENT_SHADER));
    }
    static LLCachedControl<bool> dual_spec(gSavedSettings, "FSRenderSkinDualSpecular", false);
    static LLCachedControl<bool> warm_shadows(gSavedSettings, "FSRenderSkinWarmShadows", false);
    static LLCachedControl<bool> trans_local(gSavedSettings, "FSRenderSkinTranslucencyLocal", false);
    static LLCachedControl<bool> sheen(gSavedSettings, "FSRenderSkinSheen", false);
    static LLCachedControl<bool> detect_material(gSavedSettings, "FSRenderSkinDetectMaterial", false);
    if (!LLGLSLShader::sGlobalDefines.count("FS_SKIN_SSS"))
    {
        return;
    }

    bool any = false;
    if (dual_spec)
    {
        shader.addPermutation("FS_SKIN_DUAL_SPEC", "1"); // sun and local lights
        any = true;
    }
    if (warm_shadows && sun)
    {
        shader.addPermutation("FS_SKIN_WARM_SHADOWS", "1"); // ambient occlusion and the sun's shadow
        any = true;
    }
    if (trans_local && !sun)
    {
        shader.addPermutation("FS_SKIN_TRANS_LOCAL", "1"); // light through thin skin from behind
        any = true;
    }
    if (sheen && sun)
    {
        shader.addPermutation("FS_SKIN_SHEEN", "1"); // rim sheen from the sun and the ambient light
        any = true;
    }
    if (!any)
    {
        return;
    }
    shader.addPermutation("FS_SKIN_LIGHTING", "1");
    if (detect_material)
    {
        shader.addPermutation("FS_SKIN_DETECT_MATERIAL", "1");
    }
    shader.mShaderFiles.push_back(make_pair("deferred/fsSkinUtil.glsl", GL_FRAGMENT_SHADER));
}

// Projector shadow slots past the first two (FSRenderSpotShadowCount above 2) are
// sampled by the projector programs themselves, see fsSpotShadowExtraF.glsl. At the stock two the
// programs are built exactly as before.
// Coloured projector shadows (FSRenderColoredShadows and FSRenderColoredShadowsProjectors) link
// fsSpotColoredShadowF.glsl (FS_SPOT_COLORED_SHADOW). With all of them off, nothing is added.
void fs_add_spot_shadow_extra(LLGLSLShader& shader)
{
    static LLCachedControl<S32> spot_shadow_count(gSavedSettings, "FSRenderSpotShadowCount", 2);
    static LLCachedControl<bool> colored_shadows(gSavedSettings, "FSRenderColoredShadows", false);
    static LLCachedControl<bool> colored_projectors(gSavedSettings, "FSRenderColoredShadowsProjectors", false);
    const bool spot_shadows = gSavedSettings.getS32("RenderShadowDetail") > 1;
    if (spot_shadows && spot_shadow_count > 2)
    {
        shader.addPermutation("FS_SPOT_SHADOW_EXTRA", "1");
        shader.mShaderFiles.push_back(make_pair("deferred/fsSpotShadowExtraF.glsl", GL_FRAGMENT_SHADER));
    }
    if (spot_shadows && colored_shadows && colored_projectors)
    {
        shader.addPermutation("FS_SPOT_COLORED_SHADOW", "1");
        shader.mShaderFiles.push_back(make_pair("deferred/fsSpotColoredShadowF.glsl", GL_FRAGMENT_SHADER));
    }
}


// Shadow maps of the local point lights (FSRenderLocalLightShadows): the local light
// programs look up the light's map (fsPointShadowMapF.glsl). Not the batched point lights: a light
// with a map is drawn by the stock light volume instead.
void fs_add_local_light_shadows(LLGLSLShader& shader)
{
    if (FSPointLightShadows::wantedByShaders())
    {
        shader.addPermutation("FS_POINT_SHADOW_MAP", "1");
        shader.addPermutation("FS_LLS_MAX", llformat("%d", (S32)FSPointLightShadows::MAX_LIGHTS));
        shader.mShaderFiles.push_back(make_pair("deferred/fsPointShadowMapF.glsl", GL_FRAGMENT_SHADER));
    }
}

// Takes out what fs_add_local_light_shadows put in, to build the program again without it
static void fs_remove_local_light_shadows(LLGLSLShader& shader)
{
    shader.removePermutation("FS_POINT_SHADOW_MAP");
    shader.removePermutation("FS_LLS_MAX");
    auto& files = shader.mShaderFiles;
    files.erase(std::remove_if(files.begin(), files.end(),
                               [](const std::pair<std::string, GLenum>& file) { return file.first == "deferred/fsPointShadowMapF.glsl"; }),
                files.end());
}

// setShaders: see fsviewershaders.h. AMD's Windows driver loads each cached program binary one after another and
// slowly (about 85 ms each on an RX 7900 XTX), while the parallel batch compiles the whole set on all the driver's
// compiler threads in less than half the time. Other drivers keep the cache.
bool fsCompileBeatsShaderCache()
{
    static LLCachedControl<bool> amd_compile(gSavedSettings, "FSPerfAMDCompileOverShaderCache", true);
    static LLCachedControl<bool> parallel(gSavedSettings, "FSPerfParallelShaderCompile", true);
    return amd_compile && parallel && gGLManager.mIsAMD && gGLManager.mHasParallelShaderCompile;
}

// setShaders: see fsviewershaders.h
void fsRetireShadersForReuse(LLViewerShaderMgr& mgr, const LLUUID& source_version)
{
    static LLCachedControl<bool> reuse(gSavedSettings, "FSPerfShaderReuse", true);
    mgr.fsRetireProgramsForReuse(reuse, source_version);
}

// Hash sorted relative names and contents, including shared GLSL helpers. Run once
// per reload so same-version developer edits cannot reuse stale program binaries.
bool hashShaderSources(HBXXH128& hash, const std::string& root, const std::string& relative)
{
    const std::string directory = root + relative;
    if (!LLFile::isdir(directory))
    {
        return false;
    }
    LLDirIterator iterator(directory, "*");
    std::vector<std::string> names;
    std::string name;
    while (iterator.next(name))
    {
        if (name != "." && name != "..")
        {
            names.push_back(name);
        }
    }
    std::sort(names.begin(), names.end());
    for (const auto& entry : names)
    {
        const std::string path = directory + entry;
        if (LLFile::isdir(path))
        {
            if (!hashShaderSources(hash, root, relative + entry + "/"))
            {
                return false;
            }
        }
        else if (entry.size() >= 5 && entry.compare(entry.size() - 5, 5, ".glsl") == 0)
        {
            LLFILE* file = LLFile::fopen(path, LLFILE_MODE("rb"));
            if (!file)
            {
                return false;
            }
            hash.update(relative + entry);
            char buffer[8192];
            size_t count;
            while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
            {
                hash.update(buffer, count);
            }
            const bool failed = ferror(file) != 0;
            fclose(file);
            if (failed)
            {
                return false;
            }
        }
    }
    return true;
}

// A required shader phase failed: when a shader option changed since the last good load
// (or, at startup, an FS shader option is on), some drivers (e.g. AMD) may reject its code. Put
// those options back and let the caller load everything again, instead of exiting. Returns true
// when the caller should retry; each retry reverts more, so this ends.
bool fsRecoverFromShaderFailure(const char* phase)
{
    return fs_revert_shader_settings_after_failure(phase);
}

// ---- loadBasicShaders ----

void fsAddSkinningDefines(std::map<std::string, std::string>& attribs)
{
    // With GPU-driven drawing on, rigged programs read their joint palette from the
    // FSSkinPalette uniform block (the palette buffer, fsskinpalettebuffer.cpp)
    {
        const bool palette_buffer = FSSkinPaletteBuffer::wanted();
        if (palette_buffer)
        {
            attribs["FS_SKIN_PALETTE_BUFFER"] = "1";
        }
        FSSkinPaletteBuffer::setShadersBuilt(palette_buffer);
    }
    // the programs are built again: the next setBuffer() sets every attribute up again
    LLVertexBuffer::invalidateAttributeSetup();

    // Keep this choice in the global defines so shader binaries and all
    // separately compiled skinning dependencies use the same permutation.
    // Rigged meshes are always skinned relative to the avatar's root, with normals transformed directly.
    const bool precise_skinning = gSavedSettings.getBOOL("RenderRiggedPreciseMath") &&
        gGLManager.mGLSLVersionMajor >= 4;
    attribs["SKIN_PRECISE"] = precise_skinning ? "precise" : "";
    if (precise_skinning)
    {
        attribs["RIGGED_PRECISE_MATH"] = "1";
    }
}

void fsAddGlobalDefines(std::map<std::string, std::string>& attribs)
{
    // The sun shadow ones apply with sun shadows (RenderShadowDetail 1 and up), as SUN_SHADOW does
    if (gSavedSettings.getS32("RenderShadowDetail") >= 1)
    {
        // Fewer shadow lookups away from shadow edges
        if (gSavedSettings.getBOOL("FSRenderShadowFastFilter"))
        {
            attribs["FS_SHADOW_FAST_PCF"] = "1";
        }
        // Smoother sun shadow edges: a 4x4 tent of hardware comparisons
        if (gSavedSettings.getBOOL("FSRenderShadowSmoothPCF"))
        {
            attribs["FS_SHADOW_SMOOTH_PCF"] = "1";
        }

        // Smooth sun shadow fade at the far end of the range and dithered cascade
        // transitions (fsShadowFadeF.glsl). The fade's share of the range (FSRenderShadowFadeLength)
        // is the uniform fs_shadow_fade_length, so changing it does not rebuild the shaders.
        static LLCachedControl<bool> smooth_fade(gSavedSettings, "FSRenderShadowSmoothFade", false);
        if (smooth_fade)
        {
            attribs["FS_SHADOW_EDGE_FADE"] = "1";
        }
    }

    // With mirrors (RenderMirrors), as HERO_PROBES
    if (gSavedSettings.getBOOL("RenderMirrors"))
    {
        // Flat mirrors read a planar view (fsmirrorplanar.cpp)
        attribs["FS_HERO_PLANAR"] = "1";
    }

    // Terrain anti-tiling (fsTerrainAntiTilingF.glsl): a global define because the shared
    // pbrterrainUtilF.glsl reads it. 1 macro variation, 2 hex tiling; strength, hex distance and
    // rotation are the uniform fs_terrain_anti_tiling (uploadValueUniforms).
    const S32 fs_anti_tiling = fs_terrain_anti_tiling_mode();
    if (fs_anti_tiling > 0)
    {
        attribs["FS_TERRAIN_ANTI_TILING"] = llformat("%d", fs_anti_tiling);
    }

    // Skin SSS: avatar g-buffer writers mark their pixels, see LLShaderMgr::loadShaderFile
    static LLCachedControl<bool> fs_skin_sss(gSavedSettings, "FSRenderSkinSSS", false);
    if (fs_skin_sss)
    {
        attribs["FS_SKIN_SSS"] = "1";
    }
    // Weather: avatars gather snow and get wet, the avatar programs read it
    if (FSWeather::instance().loaded())
    {
        attribs["FS_AVATAR_WEATHER"] = "1";
        attribs["FS_WEATHER"] = "1"; // the soften, sky and cloud programs' rain, snow and flash; without it they compile away
    }
    FSPrecipitation::setHazeCompiled(attribs.count("FS_WEATHER") != 0); // the forward alpha's haze (fsWeatherHazeF.glsl)
    // Backlit foliage: the sun light pass lights alpha masked pixels from behind. Every alpha masked
    // g-buffer writer marks its pixels (FS_MASK_FLAG, LLShaderMgr::loadShaderFile) whatever this
    // setting, the lying snow finds foliage by the mark too
    static LLCachedControl<bool> fs_foliage(gSavedSettings, "FSRenderFoliage", false);
    if (fs_foliage)
    {
        attribs["FS_FOLIAGE"] = "1";
    }
    // Alpha test that holds up at a distance: alpha masked G-buffer and shadow shaders scale the
    // alpha they test by the mip level (FS_ALPHA_SCALE, see LLShaderMgr::loadShaderFile). The
    // strength is the uniform fs_alpha_coverage (uploadValueUniforms).
    static LLCachedControl<bool> fs_alpha_coverage(gSavedSettings, "FSRenderAlphaCoverage", false);
    if (fs_alpha_coverage)
    {
        attribs["FS_ALPHA_COVERAGE"] = "1";
    }

    // Exponential height fog (fsHeightFogF.glsl), attached next to waterFogF.glsl
    // (LLShaderMgr::attachShaderFeatures) so the haze pass and forward alpha share it. Its values
    // are uniforms (fs_upload_height_fog_uniforms).
    static LLCachedControl<bool> fs_height_fog(gSavedSettings, "FSRenderHeightFog", false);
    if (fs_height_fog)
    {
        attribs["FS_HEIGHT_FOG"] = "1";
    }

    // FSRenderVolumetricFog: near the main camera the height fog takes its colour from a froxel grid
    // (fsHeightFogF.glsl, fsvolumetricfog.cpp). Needs OpenGL 4.3, from which the programs get GLSL 4.20 and with
    // it the layout binding of the grid's sampler. Its values are uniforms.
    if (fs_height_fog && FSVolumetricFog::wanted())
    {
        attribs["FS_VOLUMETRIC_FOG"] = "1";
    }

    // FSRenderAerialPerspectiveLUT: the haze pass and the forward alpha read the sky's haze from a table
    // baked once per frame (fsAerialPerspectiveF.glsl, fsaerialperspective.cpp). Needs OpenGL 4.3, from which the
    // programs get GLSL 4.20 and with it the layout binding of the table's sampler.
    if (FSAerialPerspective::wanted())
    {
        attribs["FS_AERIAL_LUT"] = "1";
    }

    // Multiple-scattering energy compensation (deferredUtil.glsl pbrIbl and pbrPunctual): a
    // global define because the shared deferredUtil.glsl reads it
    static LLCachedControl<bool> fs_multiscatter(gSavedSettings, "FSRenderMultiscatter", false);
    if (fs_multiscatter)
    {
        attribs["FS_MULTISCATTER"] = "1";
    }

    // FSRenderPhysicalLights: inverse-square local light falloff and sphere light highlights
    // (deferredUtil.glsl calcLegacyDistanceAttenuation, fsSphereLight); a global define because every light
    // shader, the forward alpha and the volumetric fog share the falloff
    static LLCachedControl<bool> fs_physical_lights(gSavedSettings, "FSRenderPhysicalLights", false);
    if (fs_physical_lights)
    {
        attribs["FS_PHYSICAL_LIGHTS"] = "1";
    }

    // Reverse-Z depth (FSRenderReverseZ, fsreversez.h): every shader object gets REVERSE_Z
    // (LLShaderMgr::loadShaderFile). Decided here, while the shaders and the render targets are unloaded,
    // so both are made again for it; without glClipControl it stays off.
    static LLCachedControl<bool> fs_reverse_z(gSavedSettings, "FSRenderReverseZ", false);
    FSReverseZ::setEnabled(fs_reverse_z && FSReverseZ::supported());
    if (FSReverseZ::enabled())
    {
        attribs["REVERSE_Z"] = "1";
    }

    // FSRenderFSR: while its jitter is on, the material shaders sample with a texture LOD bias
    // (FSFSR::lodBias, LLShaderMgr::loadShaderFile, fstaajitter.h). A uniform, 0 outside the jittered passes.
    const bool fs_jitter_lod = FSFSR::configured();
    if (fs_jitter_lod)
    {
        attribs["FS_JITTER_LOD_BIAS"] = "1";
    }
    FSTAAJitter::setLodBiasCompiled(fs_jitter_lod);

    LLViewerShaderMgr::sRiggedLocalOrigin = true; // the skinning shaders always use the avatar's root as origin
    LLGLSLShader::sFSHeightFog = attribs.count("FS_HEIGHT_FOG") != 0;
}

void fsLoadSkinObjectVariants(LLViewerShaderMgr& mgr, std::map<std::string, std::string>& attribs)
{
    // The GPU-driven rigged draws: objectSkinV.glsl once more with FS_GDD_RIGGED, for the multi-draw rigged
    // programs (LLShaderFeatures::mFSGDDSkinning). loadShaderFile files every object under its file name, so the
    // stock object is put back and this one filed under its own key. Optional: without it those programs fail to
    // build and their passes stay stock.
    if (fsGDDRiggedWanted())
    {
        std::map<std::string, std::string> gdd_attribs = attribs;
        gdd_attribs["FS_GDD_RIGGED"] = "1";
        S32 level = 1;
        const GLuint stock_skin = mgr.mVertexShaderObjects["avatar/objectSkinV.glsl"];
        const GLuint gdd_skin = mgr.loadShaderFile("avatar/objectSkinV.glsl", level, GL_VERTEX_SHADER, &gdd_attribs);
        mgr.mVertexShaderObjects["avatar/objectSkinV.glsl"] = stock_skin;
        if (gdd_skin)
        {
            mgr.mVertexShaderObjects[LLShaderMgr::FS_GDD_SKIN_OBJECT] = gdd_skin;
        }
        else
        {
            LL_WARNS("Shader") << "GPU-driven rigged: objectSkinV.glsl failed to build with FS_GDD_RIGGED; rigged "
                               << "meshes are drawn as before" << LL_ENDL;
        }
    }
}

// ---- loadShadersWater ----

// Shoreline foam, interactive ripples, shore swells and sun glints on the water programs. Under water: the
// foam and the ripples only.
void fs_add_water_features(LLGLSLShader& shader, bool underwater)
{
    // Shoreline foam needs the scene depth behind the water, so transparent water
    static LLCachedControl<bool> water_foam_setting(gSavedSettings, "FSRenderWaterFoam", false);
    const bool water_foam = water_foam_setting && LLPipeline::sRenderTransparentWater;
    static LLCachedControl<bool> water_glints(gSavedSettings, "FSRenderSunGlints", false); // Sun glints
    // Interactive ripples
    // Weather: or the weather's rain rings
    const bool water_ripples = FSWaterRipples::wanted();
    static LLCachedControl<bool> shore_swells(gSavedSettings, "FSRenderShoreSwells", false); // Shore swells

    // Shoreline foam
    if (water_foam)
    {
        shader.mShaderFiles.push_back(make_pair("environment/fsWaterFoamF.glsl", GL_FRAGMENT_SHADER));
        shader.addPermutation("FS_WATER_FOAM", "1");
    }

    // Interactive ripples
    if (water_ripples)
    {
        shader.mShaderFiles.push_back(make_pair("environment/fsWaterRipplesF.glsl", GL_FRAGMENT_SHADER));
        shader.addPermutation("FS_WATER_RIPPLES", "1");
    }

    if (underwater)
    {
        return; // no swells or glints under the surface
    }

    // Shore swells, whose breaking foam takes the shoreline foam's look
    if (shore_swells)
    {
        shader.mShaderFiles.push_back(make_pair("environment/fsShoreSwellsF.glsl", GL_FRAGMENT_SHADER));
        shader.addPermutation("FS_SHORE_SWELLS", "1");
        if (!water_foam)
        {
            shader.mShaderFiles.push_back(make_pair("environment/fsWaterFoamF.glsl", GL_FRAGMENT_SHADER));
        }
    }

    // Sun glints
    if (water_glints)
    {
        shader.mShaderFiles.push_back(make_pair("environment/fsWaterGlintF.glsl", GL_FRAGMENT_SHADER));
        shader.addPermutation("FS_WATER_GLINTS", "1");
    }
}

// ---- loadShadersDeferred, in the order it calls them ----

bool fsBeginDeferredShaders(bool use_sun_shadow)
{
    // WBOIT accumulation, for the hybrid OIT's fringe: the non-rigged world alpha shaders get a second,
    // explicitly located output. Explicit fragment output locations need GLSL 3.30.
    // FSRenderAlphaVBOIT on its own (FSVBOIT::standalone) takes the hybrid's shaders too: its passes without the cores
    const bool fs_vboit_standalone = FSVBOIT::standalone();
    const bool use_wboit = (gSavedSettings.getBOOL("FSRenderAlphaHybridOIT") || fs_vboit_standalone) &&
        (gGLManager.mGLSLVersionMajor > 3 || (gGLManager.mGLSLVersionMajor == 3 && gGLManager.mGLSLVersionMinor >= 30));
    gFSAlphaWBOITShaders = false;
    gFSAlphaHybridOITShaders = use_wboit;
    // FSRenderAlphaVBOIT on top: the setting, OpenGL 4.3 (the image atomics need GLSL 4.20, which the loader asks
    // for from OpenGL 4.2)
    sFSUseVBOIT = use_wboit && FSVBOIT::wanted();
    gFSAlphaVBOITShaders = false;
    // its splat programs, noted below as their programs are built (FSVBOIT::noteSplatSource)
    sFSVBOITSplatReady = false;
    FSVBOIT::clearSplatPrograms();
    FSAlphaCopies::clear();
    sFSOptionalPrograms.clear();
    // Coloured shadows, sun shadows only
    const bool use_colored_shadow = use_sun_shadow && gSavedSettings.getBOOL("FSRenderColoredShadows");
    gFSColoredShadowShaders = false;
    sFSUseColoredShadow = use_colored_shadow;
    return use_wboit;
}

void fsUnloadDeferredPrograms()
{
    gFSBatchedPointLightProgram.unload();
    gFSClusteredLightProgram.unload();
    gFSVolumetricFogInjectProgram.unload(); // FSRenderVolumetricFog
    gFSAerialPerspectiveBakeProgram.unload(); // FSRenderAerialPerspectiveLUT
    gFSBatchedSpotLightProgram.unload();
    gFSBatchedSpotShinyProgram.unload();
    gFSPBRAlphaImpostorProgram.unload();
    sFSSkinnedPBRAlphaImpostorProgram.unload();
    gFSGTAOHalfProgram.unload(); // Half-resolution GTAO
    // GCP: screen-space reflections
    gScreenSpaceReflTraceProgram.unload();
    gSSRWaterProgram.unload();
    gHiZReduceProgram.unload();
    gFSIndirectHalfProgram.unload();
    gFSIndirectTemporalProgram.unload();
    gFSDeferredSkinnedAlphaNoDiscardProgram.unload();
    // Sun rays, bloom and lens effects
    gFSSunRaysProgram.unload();
    gFSSunRaysCompositeProgram.unload();
    gFSUnderwaterRaysProgram.unload(); // Underwater light rays
    gFSSpotVolumetricProgram.unload();
    gFSSpotVolumetricCompositeProgram.unload();
    gFSVolumetricCompositeProgram.unload(); // FSRenderMergePostPasses
    gFSSpotVolumetricTemporalProgram.unload();
    gFSPointLightScatterProgram.unload(); // point lights glowing in fog
    gFSDustMotesProgram.unload(); // Dust motes
    gFSPrecipitationProgram.unload(); // Weather
    gFSPrecipitationDisplayProgram.unload();
    gFSLightningProgram.unload(); // Weather: lightning bolts
    gFSWhiteoutProgram.unload(); // Weather
    gFSOpenSeaFrontProgram.unload(); // Weather: open sea front
    gFSOpenSeaFrontMarchProgram.unload();
    gFSLensDropsProgram.unload(); // Weather: lens drops
    gFSPuddleMaskProgram.unload(); // Weather under FSR
    gFSSnowMemoryProgram.unload(); // Weather: lying snow
    gFSShelterCombineProgram.unload(); // Weather
    gFSShelterLeeProgram.unload(); // Weather
    gFSSnowTrailProgram.unload(); // Weather: snow trails
    gFSDeepSnowNodeProgram.unload(); // Weather: deep snow
    gFSDeepSnowVertProgram.unload(); // Weather: deep snow
    gFSDeepSnowProgram.unload(); // Weather: deep snow
    gFSDeepSnowCarveProgram.unload(); // Weather: deep snow carving
    gFSSnowPassProgram.unload(); // Weather: lying snow
    gFSSnowPassRainProgram.unload();
    gFSSnowPassSnowProgram.unload();
    gFSBloomPrefilterProgram.unload();
    gFSBloomDownProgram.unload();
    gFSBloomUpProgram.unload();
    gFSGlowAddProgram.unload();
    gFSBloomStreakProgram.unload(); // Anamorphic streaks
    gFSDualFilterDownProgram.unload(); // FSRenderDualFilterBlur
    gFSDualFilterUpProgram.unload(); // FSRenderDualFilterBlur
    gFSLensDirtProgram.unload();
    gFSLensEffectsProgram.unload();
    // FSRenderLensFlareHQ
    gFSLensFlareStateProgram.unload();
    gFSLensFlarePickProgram.unload();
    gFSLensFlareSelectProgram.unload();
    gFSLensFlarePrepareProgram.unload();
    gFSAvatarMatteProgram.unload();
    gFSPointShadowAtlasProgram.unload(); // FSRenderLocalLightShadowDebug
    gFSDynResUpscaleProgram.unload(); // Dynamic resolution
    gFSNISUpscaleProgram.unload(); // NVIDIA Image Scaling
    // FSRenderPhotoShadows
    gFSPhotoShadowAccumProgram.unload();
    gFSPhotoShadowApplyProgram.unload();
    gFSJitterOverlayDepthProgram.unload(); // FSRenderFSR's jitter
    gFSJitterDepthCopyProgram.unload(); // FSRenderFSR's jitter
    gFSSkinSSSProgram.unload();
    gFSGTAOHalfProgram.unload(); // Half-resolution GTAO
    // GCP: screen-space reflections
    gScreenSpaceReflTraceProgram.unload();
    gSSRWaterProgram.unload();
    gHiZReduceProgram.unload();
    gFSIndirectHalfProgram.unload();
    gFSIndirectTemporalProgram.unload();
    // WBOIT
    gFSWBOITCompositeProgram.unload();
    gFSWBOITGlassCompositeProgram.unload(); // FSRenderAlphaGlassScattering
    gFSAlphaWBOITShaders = false;
    gFSAlphaHybridOITShaders = false;
    gFSAlphaVBOITShaders = false;
    FSVBOIT::clearSplatPrograms();
    FSAlphaCopies::clear();
    FSLowResParticles::unloadShaders(); // FSRenderLowResParticles
    unload_fs_colored_shadow_casters();
    fsUnloadShadowSinglePassShaders();
    fsGDDUnloadShaders(); // the GPU-driven passes
}

// FSRenderLocalLightShadows: when a local light program fails with the shadow map lookup, it is built again without
// it, and its lights stay unshadowed instead of the deferred shaders failing.
bool fs_create_light_program(LLShaderMgr& mgr, LLGLSLShader& shader)
{
    if (!shader.mDefines.count("FS_POINT_SHADOW_MAP"))
    {
        return shader.createShader();
    }
    return fs_create_optional(mgr, shader, [&shader](bool built)
    {
        if (!built)
        {
            LL_WARNS("Shader") << shader.mName << " failed with the local light shadow maps, built without them" << LL_ENDL;
            fs_remove_local_light_shadows(shader);
            return shader.createShader(); // not optional this time
        }
        return true;
    });
}

void fsLoadBatchedPointLights(LLViewerShaderMgr& mgr, bool success)
{
    // Instanced point lights, built only while FSPerfBatchedLocalLights is on.
    // A failed build is not fatal: the pipeline keeps the stock per-light path.
    static LLCachedControl<bool> fs_batched_lights(gSavedSettings, "FSPerfBatchedLocalLights", false);
    if (success && fs_batched_lights)
    {
        gFSBatchedPointLightProgram.mName = "FS Batched Point Light Shader";
        gFSBatchedPointLightProgram.mFeatures.isDeferred = true;
        gFSBatchedPointLightProgram.mFeatures.hasFullGBuffer = true;
        gFSBatchedPointLightProgram.mFeatures.hasShadows = true;
        gFSBatchedPointLightProgram.mFeatures.hasSrgb = true;

        gFSBatchedPointLightProgram.mShaderFiles.clear();
        gFSBatchedPointLightProgram.mShaderFiles.push_back(make_pair("deferred/fsBatchedPointLightV.glsl", GL_VERTEX_SHADER));
        gFSBatchedPointLightProgram.mShaderFiles.push_back(make_pair("deferred/pointLightF.glsl", GL_FRAGMENT_SHADER));
        gFSBatchedPointLightProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        gFSBatchedPointLightProgram.clearPermutations();
        gFSBatchedPointLightProgram.addPermutation("FS_BATCHED_LIGHTS", "1");

        add_common_permutations(&gFSBatchedPointLightProgram);
        fs_add_skin_lighting(gFSBatchedPointLightProgram, false);

        fs_create_optional(mgr, gFSBatchedPointLightProgram, [](bool built)
        {
            if (built)
            {
                FSPointLightBatch::setupProgram(gFSBatchedPointLightProgram); // needs the linked program
            }
            else
            {
                LL_WARNS("Shader") << "Batched point light shader failed, using per-light drawing" << LL_ENDL;
                gFSBatchedPointLightProgram.unload();
            }
            return true;
        });
    }
}

void fsLoadClusteredLights(LLViewerShaderMgr& mgr, bool success)
{
    // Clustered point lights (FSRenderClusteredLights): the multi light program's maths
    // over each pixel's cluster of lights. Optional: if it fails to build, the stock passes stay.
    if (success)
    {
        gFSClusteredLightProgram.mName = "FS Clustered Light Shader";
        gFSClusteredLightProgram.mFeatures.isDeferred = true;
        gFSClusteredLightProgram.mFeatures.hasFullGBuffer = true;
        gFSClusteredLightProgram.mFeatures.hasShadows = true;
        gFSClusteredLightProgram.mFeatures.hasSrgb = true;

        gFSClusteredLightProgram.clearPermutations();
        gFSClusteredLightProgram.mShaderFiles.clear();
        gFSClusteredLightProgram.mShaderFiles.push_back(make_pair("deferred/multiPointLightV.glsl", GL_VERTEX_SHADER));
        gFSClusteredLightProgram.mShaderFiles.push_back(make_pair("deferred/fsClusteredLightF.glsl", GL_FRAGMENT_SHADER));
        // the light loop, shared with the tiled sun light pass (FSPerfTiledClusteredLights)
        gFSClusteredLightProgram.mShaderFiles.push_back(make_pair("deferred/fsClusteredLightUtilF.glsl", GL_FRAGMENT_SHADER));
        gFSClusteredLightProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        add_common_permutations(&gFSClusteredLightProgram);
        fs_add_skin_lighting(gFSClusteredLightProgram, false);
        fs_add_local_light_shadows(gFSClusteredLightProgram); // the local light shadow maps

        fs_create_optional(mgr, gFSClusteredLightProgram, [&mgr](bool built)
        {
            if (!built && gFSClusteredLightProgram.mDefines.count("FS_POINT_SHADOW_MAP"))
            {
                // as fs_create_light_program, but still optional
                LL_WARNS("Shader") << "Clustered light shader failed with the local light shadow maps, built without them" << LL_ENDL;
                fs_remove_local_light_shadows(gFSClusteredLightProgram);
                mgr.fsCreateOptional(&gFSClusteredLightProgram);
                built = mgr.fsFinishOptional(&gFSClusteredLightProgram);
            }
            if (!built)
            {
                LL_WARNS("Shader") << "Clustered light shader failed, using the stock point light passes" << LL_ENDL;
                gFSClusteredLightProgram.unload();
            }
            return true;
        });
    }
}

// The PBR alpha program as the legacy one has it for avatar impostors (gDeferredAlphaImpostorProgram): the unlit colour,
// which the card's light pass lights. With the lit program the bake was lit twice, and every texel of a blended face,
// clear ones too, went into the card's mask. A failed build keeps the lit program.
void fsLoadPBRAlphaImpostor(LLViewerShaderMgr& mgr, bool success)
{
    if (!success)
    {
        return;
    }
    for (LLGLSLShader* shader : { &gFSPBRAlphaImpostorProgram, &sFSSkinnedPBRAlphaImpostorProgram })
    {
        const bool rigged = shader == &sFSSkinnedPBRAlphaImpostorProgram;
        shader->mName = rigged ? "Skinned FS PBR Alpha Impostor Shader" : "FS PBR Alpha Impostor Shader";
        // the files the lit program links with, which hold what this one's file declares
        shader->mFeatures = gDeferredPBRAlphaProgram.mFeatures;
        shader->mFeatures.calculatesLighting = false;
        shader->mFeatures.hasLighting = false;
        shader->mFeatures.hasObjectSkinning = rigged;
        shader->mShaderFiles.clear();
        shader->mShaderFiles.push_back(make_pair("deferred/pbralphaV.glsl", GL_VERTEX_SHADER));
        shader->mShaderFiles.push_back(make_pair("deferred/pbralphaF.glsl", GL_FRAGMENT_SHADER));
        shader->clearPermutations();
        shader->addPermutation("DIFFUSE_ALPHA_MODE", llformat("%d", (S32)LLMaterial::DIFFUSE_ALPHA_MODE_BLEND));
        shader->addPermutation("USE_VERTEX_COLOR", "1");
        shader->addPermutation("FOR_IMPOSTOR", "1");
        if (rigged)
        {
            shader->addPermutation("HAS_SKIN", "1");
        }
        add_common_permutations(shader);
        shader->mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        shader->mRiggedVariant = &sFSSkinnedPBRAlphaImpostorProgram;
        fs_create_optional(mgr, *shader, [shader](bool built)
        {
            if (!built)
            {
                LL_WARNS("Shader") << shader->mName << " failed, blended PBR in avatar impostors stays lit" << LL_ENDL;
                shader->unload();
            }
            return true;
        });
    }
}

bool fsPBRAlphaImpostorReady()
{
    return gFSPBRAlphaImpostorProgram.isComplete() && sFSSkinnedPBRAlphaImpostorProgram.isComplete();
}

void fsLoadBatchedSpotLights(LLViewerShaderMgr& mgr, bool success)
{
    // Instanced unshadowed spotlights, built only while FSPerfBatchedSpotLights is on.
    // Shadowed projectors stay with the two programs above, so this one takes none of their
    // shadow permutations. A failed build is not fatal: the pipeline keeps the stock path.
    static LLCachedControl<bool> fs_batched_spots(gSavedSettings, "FSPerfBatchedSpotLights", false);
    if (success && fs_batched_spots)
    {
        gFSBatchedSpotLightProgram.mName = "FS Batched SpotLight Shader";
        gFSBatchedSpotLightProgram.mFeatures.hasSrgb = true;
        gFSBatchedSpotLightProgram.mFeatures.isDeferred = true;
        gFSBatchedSpotLightProgram.mFeatures.hasFullGBuffer = true;
        gFSBatchedSpotLightProgram.mFeatures.hasShadows = true;

        gFSBatchedSpotLightProgram.clearPermutations();
        gFSBatchedSpotLightProgram.mShaderFiles.clear();
        gFSBatchedSpotLightProgram.mShaderFiles.push_back(make_pair("deferred/fsBatchedSpotLightV.glsl", GL_VERTEX_SHADER));
        gFSBatchedSpotLightProgram.mShaderFiles.push_back(make_pair("deferred/fsBatchedSpotLightF.glsl", GL_FRAGMENT_SHADER));
        gFSBatchedSpotLightProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        add_common_permutations(&gFSBatchedSpotLightProgram);
        fs_add_skin_lighting(gFSBatchedSpotLightProgram, false);

        fs_create_optional(mgr, gFSBatchedSpotLightProgram, [](bool built)
        {
            if (built)
            {
                FSSpotLightBatch::setupProgram(gFSBatchedSpotLightProgram); // needs the linked program
            }
            else
            {
                LL_WARNS("Shader") << "Batched spotlight shader failed, using per-light drawing" << LL_ENDL;
                gFSBatchedSpotLightProgram.unload();
            }
            return true;
        });

        // The same file over the tiles FSPerfTiledSoftenLight finds shiny legacy pixels in. Without it the lights are
        // drawn as whole boxes.
        static LLCachedControl<bool> fs_tiled(gSavedSettings, "FSPerfTiledSoftenLight", false);
        if (fs_tiled && gGLManager.mGLVersion >= 4.3f)
        {
            LLGLSLShader& shiny = gFSBatchedSpotShinyProgram;
            shiny.mName = "FS Batched SpotLight Shader (shiny tiles)";
            shiny.mFeatures = gFSBatchedSpotLightProgram.mFeatures;
            shiny.mShaderFiles.clear();
            shiny.mShaderFiles.push_back(make_pair("deferred/fsTiledSoftenV.glsl", GL_VERTEX_SHADER));
            shiny.mShaderFiles.push_back(make_pair("deferred/fsBatchedSpotLightF.glsl", GL_FRAGMENT_SHADER));
            shiny.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
            shiny.clearPermutations();
            add_common_permutations(&shiny);
            shiny.addPermutation("FS_TILE_NO_ATMOS", "1");
            shiny.addPermutation("FS_SPOT_SHINY", "1");
            if (LLGLSLShader::sGlobalDefines.count("FS_WEATHER"))
            {   // fs_weather_gbuffer, which the lights' own program gets from fs_add_skin_lighting
                shiny.mShaderFiles.push_back(make_pair("deferred/fsWeatherLayerF.glsl", GL_FRAGMENT_SHADER));
            }
            fs_create_optional(mgr, shiny, [](bool built)
            {
                if (built)
                {
                    FSSpotLightBatch::setupProgram(gFSBatchedSpotShinyProgram);
                }
                else
                {
                    LL_WARNS("Shader") << gFSBatchedSpotShinyProgram.mName << " failed, the lights are drawn as whole boxes" << LL_ENDL;
                    gFSBatchedSpotShinyProgram.unload();
                }
                return true;
            });
        }
    }
}

void fs_add_sun_program_extras(LLViewerShaderMgr& mgr, bool use_ao)
{
    // GTAO in place of the SSAO estimator, slice count compiled in
    static LLCachedControl<bool> fs_gtao(gSavedSettings, "FSRenderGTAO", false);
    static LLCachedControl<S32> fs_gtao_slices(gSavedSettings, "FSRenderGTAOSlices", 2);
    if (use_ao && fs_gtao)
    {
        gDeferredSunProgram.addPermutation("FS_GTAO", "1");
        gDeferredSunProgram.addPermutation("FS_GTAO_SLICES", llformat("%d", llclamp((S32)fs_gtao_slices, 1, 4)));
        // the full-resolution GTAO, or the upsample of the half-resolution pass
        gDeferredSunProgram.mShaderFiles.push_back(make_pair(fs_load_gtao_half(mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED], llclamp((S32)fs_gtao_slices, 1, 4)), GL_FRAGMENT_SHADER));
    }
    else
    {
        gFSGTAOHalfProgram.unload();
    }
    // FSRenderCreaseAO: short range occlusion of corners and creases, on top of GTAO or SSAO
    static LLCachedControl<bool> fs_crease_ao(gSavedSettings, "FSRenderCreaseAO", false);
    if (use_ao && fs_crease_ao)
    {
        gDeferredSunProgram.mShaderFiles.push_back(make_pair("deferred/fsCreaseAOF.glsl", GL_FRAGMENT_SHADER));
        gDeferredSunProgram.addPermutation("FS_CREASE_AO", "1");
    }
}

void fsLoadColoredShadowCasters(LLViewerShaderMgr& mgr, bool success)
{
    // Coloured shadows: the caster programs first, the soften program samples their maps
    unload_fs_colored_shadow_casters();
    if (success && sFSUseColoredShadow)
    {
        gFSColoredShadowShaders = load_fs_colored_shadow_casters(mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED]);
    }
}

bool fsCreateSoftenProgram(LLViewerShaderMgr& mgr)
{
    // FSDebugSoftenSkip: a timing tool. Each bit compiles one part of the sun lighting out of the soften program and
    // its tiled copies, so the GPU timings show what that part costs. The picture is wrong while it is on.
    static LLCachedControl<U32> soften_skip(gSavedSettings, "FSDebugSoftenSkip", 0);
    const U32 skip = soften_skip;
    if (skip)
    {
        static const char* const skip_defines[] = { "FS_SKIP_PROBES", "FS_SKIP_ATMOS", "FS_SKIP_GI", "FS_SKIP_WEATHER", "FS_SKIP_CLUSTERED" };
        std::string names;
        for (U32 i = 0; i < LL_ARRAY_SIZE(skip_defines); ++i)
        {
            if (skip & (1u << i))
            {
                gDeferredSoftenProgram.addPermutation(skip_defines[i], "1");
                names += std::string(names.empty() ? "" : ", ") + skip_defines[i];
            }
        }
        LL_INFOS("FSSoftenSkip") << "Sun lighting built without: " << names << " (FSDebugSoftenSkip " << skip << ")" << LL_ENDL;
    }

    // Water caustics, linked in only when enabled
    static LLCachedControl<bool> water_caustics(gSavedSettings, "FSRenderWaterCaustics", false);
    if (water_caustics)
    {
        gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsCausticsF.glsl", GL_FRAGMENT_SHADER));
        gDeferredSoftenProgram.addPermutation("FS_WATER_CAUSTICS", "1");
    }
    // FSRenderLightCaustics: sunlight reflected by smooth surfaces (fslightcaustics.cpp)
    if (FSLightCaustics::enabled())
    {
        gDeferredSoftenProgram.addPermutation("FS_LIGHT_CAUSTICS", "1");
    }
    // Wet shoreline band, likewise
    static LLCachedControl<bool> wet_shore(gSavedSettings, "FSRenderWetShore", false);
    if (wet_shore)
    {
        gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsWetShoreF.glsl", GL_FRAGMENT_SHADER));
        gDeferredSoftenProgram.addPermutation("FS_WET_SHORE", "1");
    }
    // Weather: rain on the ground, the roof map's helpers (fsShelterF.glsl); a runtime
    // branch, not a permutation, so the weather never rebuilds the program. Before the coloured
    // shadow file, which the fallback below pops.
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
    // Weather: deep snow's rules and the region water lookup the lying snow shares with it, likewise
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_FRAGMENT_SHADER));
    // Weather: the lying snow's detail without a visible repeat, hex tiled (shared with the terrain anti-tiling)
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsHexTileF.glsl", GL_FRAGMENT_SHADER));
    // Weather: the lying snow's surface (fs_snow_surface, for the lightning's wet look)
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsSnowCoverF.glsl", GL_FRAGMENT_SHADER));
    // Weather: the layer the snow pass wrote (fs_wx_fetch and the material change it carries)
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsWeatherLayerF.glsl", GL_FRAGMENT_SHADER));
    // Weather: the puddle noise, shared with the lying snow and the puddle ripples
    gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("environment/fsRainNoiseF.glsl", GL_FRAGMENT_SHADER));

    // Bent normals and screen-space indirect light: found at half resolution
    // beforehand (fsIndirectHalfF.glsl), blended with the last frames (fsIndirectTemporalF.glsl),
    // and upsampled by the soften pass (FS_INDIRECT)
    gFSIndirectHalfProgram.unload();
    gFSIndirectTemporalProgram.unload();
    static LLCachedControl<bool> bent_normals(gSavedSettings, "FSRenderBentNormals", false);
    static LLCachedControl<bool> ssgi_setting(gSavedSettings, "FSRenderSSGI", false);
    // The bounced light is read from the last frame's image (mSceneMap), which is only kept
    // with screen-space reflections on; without it the pass would read an empty texture
    const bool ssgi = ssgi_setting && gSavedSettings.getBOOL("RenderScreenSpaceReflections");
    // The soften pass then calls sampleReflectionProbesFS, which only the class 3 reflectionProbeF.glsl has: it is
    // attached with reflections on (loadBasicShaders), whatever hasReflectionProbes says
    if ((bent_normals || ssgi) && gDeferredSoftenProgram.mFeatures.hasReflectionProbes &&
        gSavedSettings.getBOOL("RenderReflectionsEnabled") && gGLManager.mGLVersion > 3.99f)
    {
        gFSIndirectHalfProgram.mName = "FS Indirect Half Resolution";
        gFSIndirectHalfProgram.mFeatures = gDeferredSoftenProgram.mFeatures;
        gFSIndirectHalfProgram.mShaderFiles.clear();
        gFSIndirectHalfProgram.clearPermutations();
        add_common_permutations(&gFSIndirectHalfProgram);
        gFSIndirectHalfProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSIndirectHalfProgram.mShaderFiles.push_back(make_pair("deferred/fsIndirectHalfF.glsl", GL_FRAGMENT_SHADER));
        if (ssgi)
        {
            gFSIndirectHalfProgram.addPermutation("FS_SSGI", "1");
        }
        // FSRenderVisibilityBitmask: occlusion by sectors filled between each sample's front and back face
        static LLCachedControl<bool> vis_bitmask(gSavedSettings, "FSRenderVisibilityBitmask", false);
        if (vis_bitmask)
        {
            gFSIndirectHalfProgram.addPermutation("FS_IND_VISBITS", "1");
        }
        // FSRenderGTAOFromSSGI: the walk also writes the half-resolution GTAO the sun program's upsample reads, in
        // place of the separate pass (fs_render_gtao_from_indirect). Only when the sun program was built with that
        // upsample (FSRenderGTAO, FSRenderGTAOHalfRes), whose pass then stays built as the fallback. The walk takes
        // at least GTAO's slice count.
        static LLCachedControl<bool> gtao_from_ssgi(gSavedSettings, "FSRenderGTAOFromSSGI", true);
        static LLCachedControl<S32> gtao_slices(gSavedSettings, "FSRenderGTAOSlices", 2);
        const bool gtao_fold = gtao_from_ssgi && gDeferredSunProgram.isComplete() && gDeferredSunProgram.mDefines.count("FS_GTAO") &&
                               gFSGTAOHalfProgram.isComplete();
        if (gtao_fold)
        {
            gFSIndirectHalfProgram.addPermutation("FS_IND_AO", "1");
            gFSIndirectHalfProgram.addPermutation("FS_IND_SLICES", llformat("%d", llclamp((S32)gtao_slices, 2, 4)));
        }
        gFSIndirectHalfProgram.mShaderLevel = gDeferredSoftenProgram.mShaderLevel;

        gFSIndirectTemporalProgram.mName = "FS Indirect Temporal";
        gFSIndirectTemporalProgram.mFeatures.isDeferred = false;
        gFSIndirectTemporalProgram.mShaderFiles.clear();
        gFSIndirectTemporalProgram.clearPermutations();
        gFSIndirectTemporalProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSIndirectTemporalProgram.mShaderFiles.push_back(make_pair("deferred/fsIndirectTemporalF.glsl", GL_FRAGMENT_SHADER));
        gFSIndirectTemporalProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        add_bicubic(&gFSIndirectTemporalProgram);
        // unload() clears the files, defines and features, so the retry below puts them back
        const auto indirect_files = gFSIndirectHalfProgram.mShaderFiles;
        const auto indirect_defines = gFSIndirectHalfProgram.mDefines;
        const LLShaderFeatures indirect_features = gFSIndirectHalfProgram.mFeatures;
        bool indirect_built = gFSIndirectHalfProgram.createShader();
        if (!indirect_built && gtao_fold)
        {
            // without the GTAO output, which the separate GTAO pass then makes
            LL_WARNS("ShaderLoading") << "FS indirect half resolution failed to build with GTAO, retrying without it" << LL_ENDL;
            gFSIndirectHalfProgram.unload();
            gFSIndirectHalfProgram.mShaderFiles = indirect_files;
            gFSIndirectHalfProgram.mDefines = indirect_defines;
            gFSIndirectHalfProgram.mFeatures = indirect_features;
            gFSIndirectHalfProgram.removePermutation("FS_IND_AO");
            gFSIndirectHalfProgram.removePermutation("FS_IND_SLICES");
            indirect_built = gFSIndirectHalfProgram.createShader();
        }
        if (indirect_built && gFSIndirectTemporalProgram.createShader())
        {
            gDeferredSoftenProgram.addPermutation("FS_INDIRECT", "1");
        }
        else
        {
            LL_WARNS("ShaderLoading") << "FS bent normals and indirect light failed to build, turned off" << LL_ENDL;
            gFSIndirectHalfProgram.unload();
            gFSIndirectTemporalProgram.unload();
        }
    }

    // Avatar skin lighting, before the coloured shadow file, which the fallback below pops
    fs_add_skin_lighting(gDeferredSoftenProgram, true);

    // Coloured shadows: sunlight through translucent casters
    if (gFSColoredShadowShaders)
    {
        gDeferredSoftenProgram.addPermutation("FS_COLORED_SHADOW", "1");
        gDeferredSoftenProgram.mShaderFiles.push_back(make_pair("deferred/fsColoredShadowF.glsl", GL_FRAGMENT_SHADER));
    }
    // unload() below clears the files, permutations and features: keep them to rebuild from
    const auto soften_files = gDeferredSoftenProgram.mShaderFiles;
    const auto soften_defines = gDeferredSoftenProgram.mDefines;
    const LLShaderFeatures soften_features = gDeferredSoftenProgram.mFeatures;
    const S32 soften_level = gDeferredSoftenProgram.mShaderLevel;
    bool success = gDeferredSoftenProgram.createShader();
    if (!success && gFSColoredShadowShaders)
    {   // e.g. out of texture units: build it as before and leave coloured shadows off
        LL_WARNS("ShaderLoading") << "Deferred Soften Shader failed to build with coloured shadows, building it without" << LL_ENDL;
        unload_fs_colored_shadow_casters();
        gDeferredSoftenProgram.unload();
        // unload() empties the files, defines and features, so put them back before removing the
        // coloured shadow permutation.
        gDeferredSoftenProgram.mShaderFiles = soften_files;
        gDeferredSoftenProgram.mDefines = soften_defines;
        gDeferredSoftenProgram.mFeatures = soften_features;
        gDeferredSoftenProgram.mShaderLevel = soften_level;
        gDeferredSoftenProgram.removePermutation("FS_COLORED_SHADOW");
        gDeferredSoftenProgram.mShaderFiles.pop_back(); // fsColoredShadowF.glsl, pushed last above
        success = gDeferredSoftenProgram.createShader();
    }
    return success;
}

void fs_add_haze_extras()
{
    // Height fog over opaque pixels and the sky (fsHeightFogF.glsl, linked by the global define)
    if (LLGLSLShader::sGlobalDefines.count("FS_HEIGHT_FOG"))
    {
        gHazeProgram.addPermutation("FS_HEIGHT_FOG", "1");
    }
    // FSRenderAerialPerspectiveLUT: the haze from the main view's table (fsAerialPerspectiveF.glsl)
    if (LLGLSLShader::sGlobalDefines.count("FS_AERIAL_LUT"))
    {
        gHazeProgram.addPermutation("FS_AERIAL_LUT", "1");
    }
}

void fsLoadFogPrograms(LLViewerShaderMgr& mgr, bool success)
{
    // FSRenderVolumetricFog: the froxel grid's inject pass (fsVolumetricFogInjectF.glsl), with the
    // haze's atmospherics and height fog so the grid is lit by the same code. Optional: one that fails to build
    // leaves the plain height fog.
    gFSVolumetricFogInjectProgram.unload();
    if (success && LLGLSLShader::sGlobalDefines.count("FS_VOLUMETRIC_FOG"))
    {
        gFSVolumetricFogInjectProgram.mName = "FS Volumetric Fog Inject";
        gFSVolumetricFogInjectProgram.mShaderFiles.clear();
        gFSVolumetricFogInjectProgram.mFeatures.hasSrgb                = true;
        gFSVolumetricFogInjectProgram.mFeatures.calculatesAtmospherics = true;
        gFSVolumetricFogInjectProgram.mFeatures.hasAtmospherics        = true;
        gFSVolumetricFogInjectProgram.mFeatures.hasGamma               = true;
        gFSVolumetricFogInjectProgram.mFeatures.isDeferred             = true;
        gFSVolumetricFogInjectProgram.clearPermutations();
        gFSVolumetricFogInjectProgram.mShaderFiles.push_back(make_pair("deferred/softenLightV.glsl", GL_VERTEX_SHADER));
        gFSVolumetricFogInjectProgram.mShaderFiles.push_back(make_pair("deferred/fsVolumetricFogInjectF.glsl", GL_FRAGMENT_SHADER));
        add_common_permutations(&gFSVolumetricFogInjectProgram);
        gFSVolumetricFogInjectProgram.addPermutation("FS_HEIGHT_FOG", "1");
        gFSVolumetricFogInjectProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSVolumetricFogInjectProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Volumetric Fog Inject failed to build, the height fog stays plain" << LL_ENDL;
            gFSVolumetricFogInjectProgram.unload();
        }
    }

    // FSRenderAerialPerspectiveLUT: the bake pass of the haze's table (fsAerialPerspectiveBakeF.glsl),
    // with the haze's atmospherics so the table holds exactly what the haze pass computes. Optional: one that fails
    // to build leaves the haze per pixel.
    gFSAerialPerspectiveBakeProgram.unload();
    if (success && LLGLSLShader::sGlobalDefines.count("FS_AERIAL_LUT"))
    {
        gFSAerialPerspectiveBakeProgram.mName = "FS Aerial Perspective Bake";
        gFSAerialPerspectiveBakeProgram.mShaderFiles.clear();
        gFSAerialPerspectiveBakeProgram.mFeatures.hasSrgb                = true;
        gFSAerialPerspectiveBakeProgram.mFeatures.calculatesAtmospherics = true;
        gFSAerialPerspectiveBakeProgram.mFeatures.hasAtmospherics        = true;
        gFSAerialPerspectiveBakeProgram.mFeatures.hasGamma               = true;
        gFSAerialPerspectiveBakeProgram.mFeatures.isDeferred             = true;
        gFSAerialPerspectiveBakeProgram.clearPermutations();
        gFSAerialPerspectiveBakeProgram.mShaderFiles.push_back(make_pair("deferred/softenLightV.glsl", GL_VERTEX_SHADER));
        gFSAerialPerspectiveBakeProgram.mShaderFiles.push_back(make_pair("deferred/fsAerialPerspectiveBakeF.glsl", GL_FRAGMENT_SHADER));
        add_common_permutations(&gFSAerialPerspectiveBakeProgram);
        gFSAerialPerspectiveBakeProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSAerialPerspectiveBakeProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Aerial Perspective Bake failed to build, the haze stays per pixel" << LL_ENDL;
            gFSAerialPerspectiveBakeProgram.unload();
        }
    }
}

void fsLoadShadowCasterExtras(LLViewerShaderMgr& mgr, bool success, bool use_sun_shadow)
{
    // FSPerfShadowSinglePass: single pass copies of the sun shadow caster programs. Optional,
    // a failure leaves the cascades on their own passes.
    fsUnloadShadowSinglePassShaders();
    if (success)
    {
        fsLoadShadowSinglePassShaders(mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED], use_sun_shadow);
    }
    // The GPU-driven shadow pass: multi-draw opaque shadow casters, after the single pass programs it pairs with.
    // Optional, a failure leaves the casters on the stock path.
    // fsGDDLoadShaders unloads first, so unload here only when it won't run
    // FSRenderAlphaVBOIT: the splat programs first, as the GPU-driven alpha pass makes copies of them too. Optional: a
    // failure leaves the accumulation plain WBOIT (gFSAlphaVBOITShaders, set with the composite below).
    sFSVBOITSplatReady = success && sFSUseVBOIT && FSVBOIT::buildSplatPrograms();
    if (!sFSVBOITSplatReady)
    {
        FSVBOIT::clearSplatPrograms();
    }
    if (success)
    {
        FSAlphaCopies::build(); // the rigged alpha programs' depth only and clear weather copies
    }
    if (success)
    {
        fsGDDLoadShaders(mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED], use_sun_shadow);
    }
    else
    {
        fsGDDUnloadShaders();
    }
}

void fsLoadPostPrograms(LLViewerShaderMgr& mgr, bool success, bool use_wboit)
{
    // Sun rays, bloom and lens effects. Each is optional: one that fails to build
    // leaves its effect off (the pipeline checks isComplete()) instead of failing the deferred
    // renderer.
    if (success)
    {
        struct FSPostShader
        {
            LLGLSLShader* mShader;
            const char* mName;
            const char* mFile;
            bool mDeferred;
        };
        const FSPostShader fs_post_shaders[] = {
            { &gFSSunRaysProgram,          "FS Sun Rays",           "deferred/fsSunRaysF.glsl",          true },
            { &gFSSunRaysCompositeProgram, "FS Sun Rays Composite", "deferred/fsSunRaysCompositeF.glsl", true },
            { &gFSUnderwaterRaysProgram,   "FS Underwater Rays",    "deferred/fsUnderwaterRaysF.glsl",   true }, // Underwater light rays
            { &gFSSpotVolumetricProgram,   "FS Spot Volumetric",    "deferred/fsSpotVolumetricF.glsl",   true },
            { &gFSSpotVolumetricCompositeProgram, "FS Spot Volumetric Composite", "deferred/fsSpotVolumetricCompositeF.glsl", true },
            { &gFSVolumetricCompositeProgram, "FS Volumetric Composite", "deferred/fsVolumetricCompositeF.glsl", true }, // FSRenderMergePostPasses
            { &gFSSpotVolumetricTemporalProgram, "FS Spot Volumetric Temporal", "deferred/fsSpotVolumetricTemporalF.glsl", false },
            { &gFSPointLightScatterProgram, "FS Point Light Scatter", "deferred/fsPointLightScatterF.glsl", true }, // point lights glowing in fog
            { &gFSDustMotesProgram,        "FS Dust Motes",         "deferred/fsDustMotesF.glsl",        true }, // Dust motes
            { &gFSBloomPrefilterProgram,   "FS Bloom Prefilter",    "deferred/fsBloomPrefilterF.glsl",   false },
            { &gFSBloomDownProgram,        "FS Bloom Downsample",   "deferred/fsBloomDownF.glsl",        false },
            { &gFSBloomUpProgram,          "FS Bloom Upsample",     "deferred/fsBloomUpF.glsl",          false },
            { &gFSGlowAddProgram,          "FS Glow Add",           "deferred/fsGlowAddF.glsl",          false },
            { &gFSBloomStreakProgram,      "FS Bloom Streak",       "deferred/fsBloomStreakF.glsl",      false }, // Anamorphic streaks
            // FSRenderDualFilterBlur: the bloom chain and the SSR mip chain
            { &gFSDualFilterDownProgram,   "FS Dual Filter Downsample", "deferred/fsDualFilterDownF.glsl", false },
            { &gFSDualFilterUpProgram,     "FS Dual Filter Upsample",   "deferred/fsDualFilterUpF.glsl",   false },
            { &gFSLensDirtProgram,         "FS Lens Dirt",          "deferred/fsLensDirtF.glsl",         false },
            { &gFSLensEffectsProgram,      "FS Lens Effects",       "deferred/fsLensEffectsF.glsl",      false },
            // FSRenderLensFlareHQ
            { &gFSLensFlareStateProgram,   "FS Lens Flare State",   "deferred/fsLensFlareStateF.glsl",   false },
            { &gFSLensFlarePickProgram,    "FS Lens Flare Pick",    "deferred/fsLensFlarePickF.glsl",    false },
            { &gFSLensFlareSelectProgram,  "FS Lens Flare Select",  "deferred/fsLensFlareSelectF.glsl",  false },
            { &gFSLensFlarePrepareProgram, "FS Lens Flare Prepare", "deferred/fsLensFlarePrepareF.glsl", false },
            { &gFSAvatarMatteProgram,      "FS Avatar Matte",       "deferred/fsAvatarMatteF.glsl",      false },
            { &gFSPointShadowAtlasProgram, "FS Point Shadow Atlas", "deferred/fsPointShadowAtlasF.glsl", false }, // FSRenderLocalLightShadowDebug
            { &gFSDynResUpscaleProgram,    "FS Dynamic Resolution Upscale", "deferred/fsDynResUpscaleF.glsl", false },
            // FSRenderPhotoShadows: the blend of the sun shadow over frames, and its write back
            { &gFSPhotoShadowAccumProgram, "FS Photo Shadow Blend", "deferred/fsPhotoShadowAccumF.glsl", true },
            { &gFSPhotoShadowApplyProgram, "FS Photo Shadow Apply", "deferred/fsPhotoShadowApplyF.glsl", false },
            // FSRenderFSR's jitter: the steadied depth for the draws after the present, and its write into the framebuffer
            { &gFSJitterOverlayDepthProgram, "FS Jitter Overlay Depth", "deferred/fsJitterOverlayDepthF.glsl", false },
            { &gFSJitterDepthCopyProgram,  "FS Jitter Depth Copy",  "deferred/fsJitterDepthCopyF.glsl",  false },
        };
        for (const FSPostShader& post : fs_post_shaders)
        {
            post.mShader->mName = post.mName;
            post.mShader->mFeatures.isDeferred = post.mDeferred;
            post.mShader->mShaderFiles.clear();
            post.mShader->clearPermutations();
            // Dust motes are points, one per grid cell, with their own vertex shader. The lens effects'
            // vertex shader takes the lens flare's sun visibility once instead of per pixel.
            const char* vertex_file = "deferred/postDeferredNoTCV.glsl";
            if (post.mShader == &gFSDustMotesProgram)
            {
                vertex_file = "deferred/fsDustMotesV.glsl";
            }
            else if (post.mShader == &gFSLensEffectsProgram)
            {
                vertex_file = "deferred/fsLensEffectsV.glsl";
            }
            post.mShader->mShaderFiles.push_back(make_pair(vertex_file, GL_VERTEX_SHADER));
            post.mShader->mShaderFiles.push_back(make_pair(post.mFile, GL_FRAGMENT_SHADER));
            // The lens effects dither the light they add to an 8 bit image
            if (post.mShader == &gFSDynResUpscaleProgram || post.mShader == &gFSLensEffectsProgram)
            {
                post.mShader->mShaderFiles.push_back(make_pair("deferred/fsDebandF.glsl", GL_FRAGMENT_SHADER)); // Debanding dither
            }
            if (post.mShader == &gFSUnderwaterRaysProgram)
            {
                post.mShader->mShaderFiles.push_back(make_pair("deferred/fsCausticsF.glsl", GL_FRAGMENT_SHADER)); // the caustic pattern
            }
            if (post.mShader == &gFSSunRaysCompositeProgram || post.mShader == &gFSSpotVolumetricCompositeProgram ||
                post.mShader == &gFSVolumetricCompositeProgram || post.mShader == &gFSSpotVolumetricTemporalProgram)
            {
                add_bicubic(post.mShader); // reduced resolution upsample, history fetch
            }
            post.mShader->mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
            if (!post.mShader->createShader())
            {
                LL_WARNS("ShaderLoading") << post.mName << " failed to build, that effect stays off" << LL_ENDL;
                post.mShader->unload();
            }
        }
    }

    // NVIDIA Image Scaling upscaler, built only while FSRenderUpscaler selects it.
    // Optional: without it the present falls back to the stock upscale.
    gFSNISUpscaleProgram.unload();
    static LLCachedControl<S32> fs_upscaler(gSavedSettings, "FSRenderUpscaler", 0);
    if (success && fs_upscaler == 1)
    {
        gFSNISUpscaleProgram.mName = "FS NIS Upscale";
        gFSNISUpscaleProgram.mFeatures.isDeferred = false;
        gFSNISUpscaleProgram.mShaderFiles.clear();
        gFSNISUpscaleProgram.clearPermutations();
        gFSNISUpscaleProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSNISUpscaleProgram.mShaderFiles.push_back(make_pair("deferred/fsNISUpscaleF.glsl", GL_FRAGMENT_SHADER));
        gFSNISUpscaleProgram.mShaderFiles.push_back(make_pair("deferred/fsDebandF.glsl", GL_FRAGMENT_SHADER)); // Debanding dither
        gFSNISUpscaleProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSNISUpscaleProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS NIS Upscale failed to build, the stock upscale is used" << LL_ENDL;
            gFSNISUpscaleProgram.unload();
        }
    }

    // Skin SSS blur, built only with the avatar g-buffer marking (FS_SKIN_SSS) on.
    // Optional: without it the effect stays off.
    gFSSkinSSSProgram.unload();
    if (success && LLGLSLShader::sGlobalDefines.count("FS_SKIN_SSS"))
    {
        gFSSkinSSSProgram.mName = "FS Skin SSS";
        gFSSkinSSSProgram.mFeatures.isDeferred = true;
        gFSSkinSSSProgram.mShaderFiles.clear();
        gFSSkinSSSProgram.clearPermutations();
        gFSSkinSSSProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSSkinSSSProgram.mShaderFiles.push_back(make_pair("deferred/fsSkinSSSF.glsl", GL_FRAGMENT_SHADER));
        gFSSkinSSSProgram.mShaderFiles.push_back(make_pair("deferred/fsSkinUtil.glsl", GL_FRAGMENT_SHADER)); // which pixels are skin
        gFSSkinSSSProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        static LLCachedControl<bool> detect_material(gSavedSettings, "FSRenderSkinDetectMaterial", false);
        if (detect_material)
        {
            gFSSkinSSSProgram.addPermutation("FS_SKIN_DETECT_MATERIAL", "1"); // material score, fsSkinUtil.glsl
        }
        // Skin polish (GPU Gems 3 ch. 14), see fsSkinSSSF.glsl. The colour bleed amount is the
        // uniform fs_skin_albedo_split (fs_render_skin_sss).
        static LLCachedControl<bool> albedo_split(gSavedSettings, "FSRenderSkinAlbedoSplit", false);
        static LLCachedControl<bool> energy(gSavedSettings, "FSRenderSkinEnergy", false);
        static LLCachedControl<bool> tap_lod(gSavedSettings, "FSRenderSkinTapLOD", false);
        if (albedo_split)
        {
            gFSSkinSSSProgram.addPermutation("FS_SKIN_ALBEDO_SPLIT", "1");
        }
        if (energy)
        {
            gFSSkinSSSProgram.addPermutation("FS_SKIN_ENERGY", "1");
        }
        if (tap_lod)
        {
            gFSSkinSSSProgram.addPermutation("FS_SKIN_TAP_LOD", "1");
        }
        if (!gFSSkinSSSProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Skin SSS failed to build, that effect stays off" << LL_ENDL;
            gFSSkinSSSProgram.unload();
        }
    }

    // The weather's own programs build only while the weather shaders are loaded (FSWeather::loaded(): the weather
    // on, kept ready, or held by a script). With the weather off and not kept ready, no compile time is spent on them
    // at login or on a shader reload; turning it on reloads the shaders.
    const bool weather = success && FSWeather::instance().loaded();

    // Weather: rain and snow (fsprecipitation.cpp). The shelter helpers are linked into the
    // vertex stage, where the drops are tested. Optional: without it there is no rain or snow.
    gFSPrecipitationProgram.unload();
    if (weather)
    {
        gFSPrecipitationProgram.mName = "FS Precipitation";
        gFSPrecipitationProgram.mFeatures.isDeferred = true; // sky lighting (atmosphericsFuncs), srgb
        gFSPrecipitationProgram.mFeatures.hasReflectionProbes = true; // the sky probe's ambient, as the ground's
        gFSPrecipitationProgram.mShaderFiles.clear();
        gFSPrecipitationProgram.clearPermutations();
        gFSPrecipitationProgram.mShaderFiles.push_back(make_pair("deferred/fsPrecipitationV.glsl", GL_VERTEX_SHADER));
        gFSPrecipitationProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_VERTEX_SHADER));
        gFSPrecipitationProgram.mShaderFiles.push_back(make_pair("deferred/fsPrecipitationF.glsl", GL_FRAGMENT_SHADER));
        gFSPrecipitationProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSPrecipitationProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Precipitation failed to build, no rain or snow" << LL_ENDL;
            gFSPrecipitationProgram.unload();
        }
    }

    // Weather under FSR: the same drops drawn after it into the tone mapped, window sized image, tone mapping
    // themselves. Optional: without it FSR gets them in the scene, as without FSR.
    gFSPrecipitationDisplayProgram.unload();
    if (weather && gFSPrecipitationProgram.isComplete())
    {
        gFSPrecipitationDisplayProgram.mName = "FS Precipitation Display";
        gFSPrecipitationDisplayProgram.mFeatures = gFSPrecipitationProgram.mFeatures;
        gFSPrecipitationDisplayProgram.mFeatures.hasTonemap = true;
        gFSPrecipitationDisplayProgram.mShaderFiles = gFSPrecipitationProgram.mShaderFiles;
        gFSPrecipitationDisplayProgram.clearPermutations();
        gFSPrecipitationDisplayProgram.addPermutation("FS_PRECIP_DISPLAY", "1");
        gFSPrecipitationDisplayProgram.mShaderLevel = gFSPrecipitationProgram.mShaderLevel;
        if (!gFSPrecipitationDisplayProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Precipitation Display failed to build, FSR takes the rain and snow in the scene" << LL_ENDL;
            gFSPrecipitationDisplayProgram.unload();
        }
    }

    // Weather: lightning bolts, drawn in the rain pass (fsprecipitation.cpp). Optional: without it
    // there are no bolts (the flash still lights the world).
    gFSLightningProgram.unload();
    if (weather)
    {
        gFSLightningProgram.mName = "FS Lightning";
        gFSLightningProgram.mShaderFiles.clear();
        gFSLightningProgram.clearPermutations();
        gFSLightningProgram.mShaderFiles.push_back(make_pair("deferred/fsLightningV.glsl", GL_VERTEX_SHADER));
        gFSLightningProgram.mShaderFiles.push_back(make_pair("deferred/fsLightningF.glsl", GL_FRAGMENT_SHADER));
        gFSLightningProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSLightningProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Lightning failed to build, no lightning bolts" << LL_ENDL;
            gFSLightningProgram.unload();
        }
    }

    // Weather: the whiteout under the rain or snow (fsprecipitation.cpp). Optional: without it
    // the weather draws no haze.
    gFSWhiteoutProgram.unload();
    if (weather)
    {
        gFSWhiteoutProgram.mName = "FS Whiteout";
        gFSWhiteoutProgram.mFeatures.isDeferred = true; // sky lighting (atmosphericsFuncs), srgb
        gFSWhiteoutProgram.mFeatures.hasReflectionProbes = true; // the sky probe's ambient, as the flakes'
        gFSWhiteoutProgram.mShaderFiles.clear();
        gFSWhiteoutProgram.clearPermutations();
        gFSWhiteoutProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSWhiteoutProgram.mShaderFiles.push_back(make_pair("deferred/fsWhiteoutF.glsl", GL_FRAGMENT_SHADER));
        gFSWhiteoutProgram.mShaderFiles.push_back(make_pair("deferred/fsWeatherHazeF.glsl", GL_FRAGMENT_SHADER)); // Weather: the hazes, shared with the forward alpha
        gFSWhiteoutProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSWhiteoutProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Whiteout failed to build, no weather haze" << LL_ENDL;
            gFSWhiteoutProgram.unload();
        }
    }

    // Weather: the fog bank over open sea (fsopenseafront.cpp, FSWeatherOpenSeaFront), with the weather off too.
    // Optional: without it there is no bank.
    gFSOpenSeaFrontProgram.unload();
    gFSOpenSeaFrontMarchProgram.unload();
    if (success)
    {
        const auto create = [&](LLGLSLShader& shader, const char* name, bool march)
        {
            shader.mName = name;
            shader.mFeatures.isDeferred = true; // sky lighting (atmosphericsFuncs), srgb
            shader.mShaderFiles.clear();
            shader.clearPermutations();
            if (march)
            {
                shader.addPermutation("FS_FRONT_MARCH", "1"); // the half-resolution pass
            }
            shader.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
            shader.mShaderFiles.push_back(make_pair("deferred/fsOpenSeaFrontF.glsl", GL_FRAGMENT_SHADER));
            shader.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
            return shader.createShader();
        };
        if (!create(gFSOpenSeaFrontProgram, "FS Open Sea Front", false) ||
            !create(gFSOpenSeaFrontMarchProgram, "FS Open Sea Front March", true))
        {
            LL_WARNS("ShaderLoading") << "FS Open Sea Front failed to build, no fog bank over open sea" << LL_ENDL;
            gFSOpenSeaFrontProgram.unload();
            gFSOpenSeaFrontMarchProgram.unload();
        }
    }

    // Weather: drops on the camera lens (fsprecipitation.cpp, FSWeatherLensDrops). Optional: without it no lens drops.
    gFSLensDropsProgram.unload();
    if (weather)
    {
        gFSLensDropsProgram.mName = "FS Lens Drops";
        gFSLensDropsProgram.mShaderFiles.clear();
        gFSLensDropsProgram.clearPermutations();
        gFSLensDropsProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSLensDropsProgram.mShaderFiles.push_back(make_pair("deferred/fsLensDropsF.glsl", GL_FRAGMENT_SHADER));
        gFSLensDropsProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSLensDropsProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Lens Drops failed to build, no drops on the lens" << LL_ENDL;
            gFSLensDropsProgram.unload();
        }
    }

    // Weather under FSR: where the puddles' rings and trails move, for its media mask (fsfsr.cpp). Without it FSR
    // blends them into its history as before.
    gFSPuddleMaskProgram.unload();
    if (weather)
    {
        gFSPuddleMaskProgram.mName = "FS Puddle Mask";
        gFSPuddleMaskProgram.mFeatures.isDeferred = true; // getPosition (deferredUtil)
        gFSPuddleMaskProgram.mShaderFiles.clear();
        gFSPuddleMaskProgram.clearPermutations();
        gFSPuddleMaskProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSPuddleMaskProgram.mShaderFiles.push_back(make_pair("deferred/fsPuddleMaskF.glsl", GL_FRAGMENT_SHADER));
        gFSPuddleMaskProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
        gFSPuddleMaskProgram.mShaderFiles.push_back(make_pair("environment/fsRainNoiseF.glsl", GL_FRAGMENT_SHADER));
        gFSPuddleMaskProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSPuddleMaskProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Puddle Mask failed to build, FSR blends the puddles' rings as before" << LL_ENDL;
            gFSPuddleMaskProgram.unload();
        }
    }

    // Weather: the roof map's combine pass (fsshelter.cpp): solid depth, foliage top, foliage cover. Without
    // it there is no roof map, so no rain or snow is kept off anything.
    if (FSShelterMap::instanceExists())
    {
        FSShelterMap::instance().release();
    }
    gFSShelterCombineProgram.unload();
    if (weather)
    {
        gFSShelterCombineProgram.mName = "FS Shelter Combine";
        gFSShelterCombineProgram.mShaderFiles.clear();
        gFSShelterCombineProgram.clearPermutations();
        gFSShelterCombineProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSShelterCombineProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterCombineF.glsl", GL_FRAGMENT_SHADER));
        gFSShelterCombineProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSShelterCombineProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Shelter Combine failed to build, no roof map" << LL_ENDL;
            gFSShelterCombineProgram.unload();
        }
    }

    // Weather: the roof map's lee pass (fsshelter.cpp FSShelterMap::updateLee), the slanted shelter baked per texel.
    // Optional: without it the drops and the snow memory march the roof map themselves, as before.
    gFSShelterLeeProgram.unload();
    if (weather)
    {
        gFSShelterLeeProgram.mName = "FS Shelter Lee";
        gFSShelterLeeProgram.mShaderFiles.clear();
        gFSShelterLeeProgram.clearPermutations();
        gFSShelterLeeProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSShelterLeeProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterLeeF.glsl", GL_FRAGMENT_SHADER));
        gFSShelterLeeProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
        gFSShelterLeeProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSShelterLeeProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Shelter Lee failed to build, the drops march the roof map" << LL_ENDL;
            gFSShelterLeeProgram.unload();
        }
    }

    // Weather: lying snow, the snow memory's update pass (fssnowmemory.cpp). The memory
    // starts over after a reload. Optional: without it no snow lies in the memory.
    if (FSSnowMemory::instanceExists())
    {
        FSSnowMemory::instance().release();
    }
    gFSSnowMemoryProgram.unload();
    if (weather)
    {
        gFSSnowMemoryProgram.mName = "FS Snow Memory";
        gFSSnowMemoryProgram.mShaderFiles.clear();
        gFSSnowMemoryProgram.clearPermutations();
        gFSSnowMemoryProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSSnowMemoryProgram.mShaderFiles.push_back(make_pair("deferred/fsSnowMemoryF.glsl", GL_FRAGMENT_SHADER));
        gFSSnowMemoryProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
        gFSSnowMemoryProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSSnowMemoryProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Snow Memory failed to build, no lying snow" << LL_ENDL;
            gFSSnowMemoryProgram.unload();
        }
    }

    // Weather: snow trails, the trail map's draw (fssnowtrails.cpp). Its GL buffers went with
    // the snow memory's above. Optional: without it no prints are drawn.
    gFSSnowTrailProgram.unload();
    if (weather)
    {
        gFSSnowTrailProgram.mName = "FS Snow Trail";
        gFSSnowTrailProgram.mShaderFiles.clear();
        gFSSnowTrailProgram.clearPermutations();
        gFSSnowTrailProgram.mShaderFiles.push_back(make_pair("deferred/fsSnowTrailV.glsl", GL_VERTEX_SHADER));
        gFSSnowTrailProgram.mShaderFiles.push_back(make_pair("deferred/fsSnowTrailF.glsl", GL_FRAGMENT_SHADER));
        gFSSnowTrailProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
        gFSSnowTrailProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (!gFSSnowTrailProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Snow Trail failed to build, no snow trails" << LL_ENDL;
            gFSSnowTrailProgram.unload();
        }
    }

    // Weather: lying snow, the cover worked out once before the lighting (fssnowpass.cpp, fsSnowPassF.glsl), with the
    // capsules the sun pass keeps it off when the sun pass has them. Optional: without it no snow lies.
    // The pass is built with both the rain's and the snow's code, and with each alone (FSSnowPass::render picks): the
    // code of the other costs a third of the pass even when its branch is never taken. Without one of the last two
    // the first is drawn, which gives the same picture.
    const auto build_ground_pass = [&](LLGLSLShader& shader, const char* name, const char* without, const char* missing)
    {
        shader.unload();
        if (!weather)
        {
            return;
        }
        shader.mName = name;
        shader.mFeatures.isDeferred = true;
        shader.mFeatures.hasFullGBuffer = true;
        shader.mFeatures.hasSrgb = true;
        shader.mShaderFiles.clear();
        shader.clearPermutations();
        shader.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        shader.mShaderFiles.push_back(make_pair("deferred/fsSnowPassF.glsl", GL_FRAGMENT_SHADER));
        fs_add_snow_cover(shader);
        if (FSAvatarOcclusion::linked())
        {
            shader.mShaderFiles.push_back(make_pair("deferred/fsAvatarOcclusionF.glsl", GL_FRAGMENT_SHADER));
            shader.addPermutation("FS_AVATAR_OCCLUSION", "1");
        }
        if (without)
        {
            shader.addPermutation(without, "1");
        }
        shader.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        add_common_permutations(&shader); // HAS_EMISSIVE: the G-buffer's emissive attachment
        fs_create_optional(mgr, shader, [&shader, name, missing](bool built)
        {
            if (!built)
            {
                LL_WARNS("ShaderLoading") << name << " failed to build, " << missing << LL_ENDL;
                shader.unload();
            }
            return true;
        });
    };
    build_ground_pass(gFSSnowPassProgram, "FS Snow Pass", nullptr, "no lying snow");
    build_ground_pass(gFSSnowPassRainProgram, "FS Snow Pass (rain)", "FS_GROUND_NO_SNOW", "the full one is drawn");
    build_ground_pass(gFSSnowPassSnowProgram, "FS Snow Pass (snow)", "FS_GROUND_NO_RAIN", "the full one is drawn");

    // Weather: deep snow, the node pass and the grid (fsdeepsnow.cpp). Optional: without either the layer
    // is not drawn and the flat cover shows.
    gFSDeepSnowNodeProgram.unload();
    gFSDeepSnowVertProgram.unload();
    gFSDeepSnowProgram.unload();
    if (weather)
    {
        gFSDeepSnowNodeProgram.mName = "FS Deep Snow Nodes";
        gFSDeepSnowNodeProgram.mShaderFiles.clear();
        gFSDeepSnowNodeProgram.clearPermutations();
        gFSDeepSnowNodeProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSDeepSnowNodeProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowNodeF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowNodeProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowNodeProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowNodeProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        // the grid's per-node work (the normal, the smoothed heights, the morph), once per node at each bake, so the
        // grid's vertex shader only reads it
        gFSDeepSnowVertProgram.mName = "FS Deep Snow Vertices";
        gFSDeepSnowVertProgram.mShaderFiles.clear();
        gFSDeepSnowVertProgram.clearPermutations();
        gFSDeepSnowVertProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSDeepSnowVertProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowVertF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowVertProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowVertProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];

        gFSDeepSnowProgram.mName = "FS Deep Snow";
        gFSDeepSnowProgram.mShaderFiles.clear();
        gFSDeepSnowProgram.clearPermutations();
        gFSDeepSnowProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowV.glsl", GL_VERTEX_SHADER));
        gFSDeepSnowProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_VERTEX_SHADER));
        gFSDeepSnowProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowProgram.mShaderFiles.push_back(make_pair("deferred/fsDeepSnowUtilF.glsl", GL_FRAGMENT_SHADER));
        gFSDeepSnowProgram.mShaderFiles.push_back(make_pair("deferred/fsShelterF.glsl", GL_FRAGMENT_SHADER)); // what stands above the layer
        gFSDeepSnowProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        add_common_permutations(&gFSDeepSnowProgram); // HAS_EMISSIVE: the G-buffer's emissive attachment
        // The conservative gl_FragDepth layout, which keeps early depth rejection. Not on AMD: its linker wants the
        // layout in every fragment file of the program, the shared G-buffer files too, and refuses it otherwise
        // ("Contradictory depth layouts"). There the depth is written the plain way.
        if (!gGLManager.mIsAMD)
        {
            gFSDeepSnowProgram.addPermutation("FS_DEEP_DEPTH_OUT", "1");
        }

        if (!gFSDeepSnowNodeProgram.createShader() || !gFSDeepSnowVertProgram.createShader()
            || !gFSDeepSnowProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Deep Snow failed to build, no deep snow" << LL_ENDL;
            gFSDeepSnowNodeProgram.unload();
            gFSDeepSnowVertProgram.unload();
            gFSDeepSnowProgram.unload();
        }
    }

    // Weather: deep snow carving (high weather quality), the grid again with the prints carved per pixel
    // (FS_DEEP_CARVE: it writes its depth). Built with the grid whatever the weather quality;
    // optional: without it the nodes press the prints as before. Ideas from i-doll's weather work
    // (https://github.com/i-doll/phoenix-firestorm, feat/weather), done our own way.
    gFSDeepSnowCarveProgram.unload();
    if (success && gFSDeepSnowProgram.isComplete())
    {
        gFSDeepSnowCarveProgram.mName = "FS Deep Snow Carve";
        gFSDeepSnowCarveProgram.mShaderFiles = gFSDeepSnowProgram.mShaderFiles;
        gFSDeepSnowCarveProgram.clearPermutations();
        gFSDeepSnowCarveProgram.addPermutation("FS_DEEP_CARVE", "1");
        gFSDeepSnowCarveProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        add_common_permutations(&gFSDeepSnowCarveProgram); // HAS_EMISSIVE: the G-buffer's emissive attachment
        if (!gFSDeepSnowCarveProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS Deep Snow Carve failed to build, deep snow prints stay on the grid" << LL_ENDL;
            gFSDeepSnowCarveProgram.unload();
        }
    }

    // WBOIT composite. Optional like the post effects: without it, alpha stays sorted.
    gFSWBOITCompositeProgram.unload();
    if (success && use_wboit)
    {
        gFSWBOITCompositeProgram.mName = "FS WBOIT Composite";
        gFSWBOITCompositeProgram.mShaderFiles.clear();
        gFSWBOITCompositeProgram.clearPermutations();
        gFSWBOITCompositeProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSWBOITCompositeProgram.mShaderFiles.push_back(make_pair("deferred/fsWBOITCompositeF.glsl", GL_FRAGMENT_SHADER));
        gFSWBOITCompositeProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        if (gFSWBOITCompositeProgram.createShader())
        {
            gFSAlphaWBOITShaders = true;
            gFSAlphaVBOITShaders = sFSUseVBOIT && sFSVBOITSplatReady; // FSRenderAlphaVBOIT, with its splat programs
        }
        else
        {
            LL_WARNS("ShaderLoading") << "FS WBOIT Composite failed to build, transparency stays sorted" << LL_ENDL;
            gFSWBOITCompositeProgram.unload();
        }
    }

    // FSRenderLowResParticles: its depth, mask and composite programs. Optional: without them
    // particles stay at full resolution.
    FSLowResParticles::loadShaders(success, mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED]);

    // FSRenderAlphaGlassScattering: the composite that also tints, refracts and blurs the scene behind
    // glass. Built with the plain one whatever the setting, so toggling it needs no rebuild; without it, the
    // glass is accumulated as plain WBOIT.
    gFSWBOITGlassCompositeProgram.unload();
    if (success && gFSAlphaWBOITShaders)
    {
        gFSWBOITGlassCompositeProgram.mName = "FS WBOIT Glass Composite";
        gFSWBOITGlassCompositeProgram.mShaderFiles.clear();
        gFSWBOITGlassCompositeProgram.clearPermutations();
        gFSWBOITGlassCompositeProgram.mShaderFiles.push_back(make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        gFSWBOITGlassCompositeProgram.mShaderFiles.push_back(make_pair("deferred/fsWBOITCompositeF.glsl", GL_FRAGMENT_SHADER));
        gFSWBOITGlassCompositeProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_DEFERRED];
        gFSWBOITGlassCompositeProgram.addPermutation("FS_GLASS", "1");
        if (!gFSWBOITGlassCompositeProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FS WBOIT Glass Composite failed to build, glass stays plain WBOIT" << LL_ENDL;
            gFSWBOITGlassCompositeProgram.unload();
        }
    }
}

void fsLoadSSRAndOnDemandPrograms(LLViewerShaderMgr& mgr, bool success)
{
    // GCP: the screen-space reflection programs. Built only with screen-space reflections
    // on, which rebuilds the shaders when it changes. Not fatal: if one fails, the pipeline skips
    // the passes that need it and the reflection probes show alone.
    gScreenSpaceReflTraceProgram.unload();
    gSSRWaterProgram.unload();
    gHiZReduceProgram.unload();
    if (success && gSavedSettings.getBOOL("RenderScreenSpaceReflections"))
    {
        bool ssr_ok = true;
        {
            gScreenSpaceReflTraceProgram.mName = "Screen Space Reflection Trace";
            gScreenSpaceReflTraceProgram.mShaderFiles.clear();
            gScreenSpaceReflTraceProgram.mShaderFiles.push_back(make_pair("deferred/screenSpaceReflPostV.glsl", GL_VERTEX_SHADER));
            gScreenSpaceReflTraceProgram.mShaderFiles.push_back(make_pair("deferred/screenSpaceReflTraceF.glsl", GL_FRAGMENT_SHADER));
            // Weather: puddles and wet ground trace along the normal and roughness the weather pass's layer gives them
            // (FS_WEATHER only, as the local lights take it)
            if (LLGLSLShader::sGlobalDefines.count("FS_WEATHER"))
            {
                gScreenSpaceReflTraceProgram.mShaderFiles.push_back(make_pair("deferred/fsWeatherLayerF.glsl", GL_FRAGMENT_SHADER));
            }
            gScreenSpaceReflTraceProgram.mFeatures.hasScreenSpaceReflections = true;
            gScreenSpaceReflTraceProgram.mFeatures.isDeferred                = true;
            gScreenSpaceReflTraceProgram.mFeatures.hasFullGBuffer            = true;
            gScreenSpaceReflTraceProgram.mShaderLevel = 3;
            ssr_ok = gScreenSpaceReflTraceProgram.createShader();
        }

        if (ssr_ok)
        {
            gSSRWaterProgram.mName = "SSR Water";
            gSSRWaterProgram.mShaderFiles.clear();
            gSSRWaterProgram.mShaderFiles.push_back(make_pair("environment/waterV.glsl", GL_VERTEX_SHADER));
            gSSRWaterProgram.mShaderFiles.push_back(make_pair("deferred/screenSpaceReflWaterF.glsl", GL_FRAGMENT_SHADER));
            gSSRWaterProgram.mFeatures.calculatesAtmospherics  = true;
            gSSRWaterProgram.mFeatures.hasAtmospherics         = true;
            gSSRWaterProgram.mFeatures.hasScreenSpaceReflections = true;
            gSSRWaterProgram.mFeatures.isDeferred              = true;
            gSSRWaterProgram.mShaderLevel = 3;
            gSSRWaterProgram.mShaderGroup = LLGLSLShader::SG_WATER;
            ssr_ok = gSSRWaterProgram.createShader();
        }

        if (ssr_ok)
        {
            gHiZReduceProgram.mName = "Hi-Z Reduce Shader";
            gHiZReduceProgram.mShaderFiles.clear();
            gHiZReduceProgram.mShaderFiles.push_back(make_pair("interface/copyV.glsl", GL_VERTEX_SHADER));
            gHiZReduceProgram.mShaderFiles.push_back(make_pair("deferred/hiZReduceF.glsl", GL_FRAGMENT_SHADER));
            gHiZReduceProgram.mShaderLevel = mgr.mShaderLevel[LLViewerShaderMgr::SHADER_INTERFACE];
            ssr_ok = gHiZReduceProgram.createShader();
        }

        if (!ssr_ok)
        {
            LL_WARNS("ShaderLoading") << "Screen-space reflection programs failed to build; screen-space reflections are off" << LL_ENDL;
            gScreenSpaceReflTraceProgram.unload();
            gSSRWaterProgram.unload();
            gHiZReduceProgram.unload();
        }
    }

    // Optional programs, built on first use
    if (success)
    {
        FSShadowDepthFit::loadShaders(); // built on first use
        FSScreenSpaceShadows::loadShaders(); // built on first use (FSRenderScreenSpaceShadows)
        FSTiledSoften::loadShaders(); // built from the soften program (FSPerfTiledSoftenLight)
        FSTiledSoften::submitPrograms(); // with this load's programs, or else on first use
        FSProbeBlend::loadShaders(); // built on first use (FSRenderProbeRefreshBlend)
        FSProbeRelight::loadShaders(); // built on first use (FSPerfProbeRelight)
        FSRenderLifecycle::shadersLoaded(); // registered modules: built on first use
    }
}

// ---- updateShaderUniforms ----

void fsUpdateShaderUniforms(LLGLSLShader* shader)
{
    // Specular AA strength and threshold. LLEnvironment marks every listed program and
    // its rigged variant dirty each frame, so a slider change reaches the next bind without a
    // shader rebuild.
    if (shader->mFSSpecularAA) // set from mDefines by createShader
    {
        static LLCachedControl<F32> strength(gSavedSettings, "FSRenderSpecularAAStrength", 0.25f);
        static LLCachedControl<F32> threshold(gSavedSettings, "FSRenderSpecularAAThreshold", 0.18f);
        static LLCachedControl<F32> normal_strength(gSavedSettings, "FSRenderSpecularAANormalStrength", 1.f);
        static LLStaticHashedString sVariance("fs_specular_aa_variance");
        static LLStaticHashedString sNormal("fs_specular_aa_normal");
        static LLStaticHashedString sThreshold("fs_specular_aa_threshold");
        shader->uniform1f(sVariance, llclamp((F32)strength, 0.f, 1.f));
        shader->uniform1f(sThreshold, llclamp((F32)threshold, 0.f, 1.f));
        shader->uniform1f(sNormal, llclamp((F32)normal_strength, 0.f, 1.f));
    }

    LLViewerShaderMgr::uploadValueUniforms(*shader);
}

// Specular occlusion and normal-map micro-shadow strengths for deferredUtil.glsl
// (fsSpecularOcclusion, fsMicroShadow). 0 is off, and at 0 both helpers return their inputs
// unchanged, so the image is exactly as before. Uniforms, so the strength spinners never
// rebuild shaders.
static void fs_upload_shading_occlusion(LLGLSLShader& shader)
{
    static LLCachedControl<bool> spec_occ(gSavedSettings, "FSRenderSpecularOcclusion", false);
    static LLCachedControl<F32> spec_occ_strength(gSavedSettings, "FSRenderSpecularOcclusionStrength", 1.f);
    static LLCachedControl<bool> micro(gSavedSettings, "FSRenderMicroShadows", false);
    static LLCachedControl<F32> micro_strength(gSavedSettings, "FSRenderMicroShadowsStrength", 0.1f);
    static LLStaticHashedString sSpecularOcclusion("fs_specular_occlusion");
    static LLStaticHashedString sMicroShadow("fs_micro_shadow");

    shader.uniform1f(sSpecularOcclusion, spec_occ ? llclamp((F32)spec_occ_strength, 0.f, 1.f) : 0.f);
    shader.uniform1f(sMicroShadow, micro ? llclamp((F32)micro_strength, 0.f, 1.f) : 0.f);

    // Chan 2018 material models (deferredUtil.glsl, pbropaqueF.glsl): the multiple-scattering diffuse
    // BRDF, cone-based specular occlusion and occlusion from the normal map. 0 is off, and each is then exactly
    // the stock path.
    static LLCachedControl<bool> ms_diffuse(gSavedSettings, "FSRenderMultiscatterDiffuse", false);
    static LLCachedControl<F32> ms_diffuse_strength(gSavedSettings, "FSRenderMultiscatterDiffuseStrength", 1.f);
    static LLCachedControl<bool> cone_so(gSavedSettings, "FSRenderConeSpecularOcclusion", false);
    static LLCachedControl<F32> cone_so_strength(gSavedSettings, "FSRenderConeSpecularOcclusionStrength", 1.f);
    static LLCachedControl<bool> nm_ao(gSavedSettings, "FSRenderNormalMapAO", false);
    static LLCachedControl<F32> nm_ao_strength(gSavedSettings, "FSRenderNormalMapAOStrength", 1.f);
    static LLStaticHashedString sMsDiffuse("fs_ms_diffuse");
    static LLStaticHashedString sConeSO("fs_cone_spec_occ");
    static LLStaticHashedString sNormalMapAO("fs_normal_map_ao");
    shader.uniform1f(sMsDiffuse, ms_diffuse ? llclamp((F32)ms_diffuse_strength, 0.f, 1.f) : 0.f);
    shader.uniform1f(sConeSO, cone_so ? llclamp((F32)cone_so_strength, 0.f, 1.f) : 0.f);
    shader.uniform1f(sNormalMapAO, nm_ao ? llclamp((F32)nm_ao_strength, 0.f, 1.f) : 0.f);

    // Jimenez and Petersen 2023 (deferredUtil.glsl): the smooth terminator (strength, length) and the
    // Proxima diffuse. Strength 0 is off, and each is then exactly the stock path.
    static LLCachedControl<bool> smooth_terminator(gSavedSettings, "FSRenderSmoothTerminator", false);
    static LLCachedControl<F32> smooth_terminator_strength(gSavedSettings, "FSRenderSmoothTerminatorStrength", 0.5f);
    static LLCachedControl<F32> smooth_terminator_length(gSavedSettings, "FSRenderSmoothTerminatorLength", 0.5f);
    static LLCachedControl<bool> diffuse_aa(gSavedSettings, "FSRenderDiffuseAA", false);
    static LLCachedControl<F32> diffuse_aa_strength(gSavedSettings, "FSRenderDiffuseAAStrength", 1.f);
    static LLStaticHashedString sSmoothTerminator("fs_smooth_terminator");
    static LLStaticHashedString sDiffuseAA("fs_diffuse_aa");
    shader.uniform2f(sSmoothTerminator, smooth_terminator ? llclamp((F32)smooth_terminator_strength, -1.f, 1.f) : 0.f,
                     llclamp((F32)smooth_terminator_length, 0.01f, 1.f));
    shader.uniform1f(sDiffuseAA, diffuse_aa ? llclamp((F32)diffuse_aa_strength, 0.f, 1.f) : 0.f);

    // FSRenderEONDiffuse (deferredUtil.glsl fsDiffuseBase, fsEONAmbientScale): the energy-preserving
    // Oren-Nayar diffuse of Portsmouth, Kutz and Hill 2025. 0 is off, and the diffuse is then exactly as before.
    static LLCachedControl<bool> eon_diffuse(gSavedSettings, "FSRenderEONDiffuse", false);
    static LLCachedControl<F32> eon_diffuse_strength(gSavedSettings, "FSRenderEONDiffuseStrength", 1.f);
    static LLStaticHashedString sEONDiffuse("fs_eon_diffuse");
    shader.uniform1f(sEONDiffuse, eon_diffuse ? llclamp((F32)eon_diffuse_strength, 0.f, 1.f) : 0.f);

    // FSRenderAOFullRange (softenLightF.glsl): how far the ambient occlusion may darken, 0 as standard
    static LLCachedControl<F32> ao_full_range(gSavedSettings, "FSRenderAOFullRange", 0.f);
    static LLStaticHashedString sAOFullRange("fs_ao_full_range");
    shader.uniform1f(sAOFullRange, llclamp((F32)ao_full_range, 0.f, 1.f));

    // FSRenderCreaseAO (fsCreaseAOF.glsl, only in the sun program built with it): radius (m), strength,
    // largest radius in pixels, and a noise offset that moves on every frame only while FSR's jitter runs (FSR blends them)
    if (shader.mDefines.count("FS_CREASE_AO"))
    {
        static LLCachedControl<F32> crease_radius(gSavedSettings, "FSRenderCreaseAORadius", 0.2f);
        static LLCachedControl<F32> crease_strength(gSavedSettings, "FSRenderCreaseAOStrength", 1.f);
        static LLStaticHashedString sCreaseAO("fs_crease_ao");
        const F32 noise_offset = FSJitter::frameActive() ? (F32)fmod((F64)gFrameCount * 0.6180339887, 1.0) : 0.f;
        // 24 screen pixels: as wide in a snapshot larger than the window, whose creases came out thinner than on screen
        const F32 largest = 24.f * (gCubeSnapshot ? 1.f : llclamp(FSViewerWindow::pixelScale(gPipeline.mMainRT.screen.getHeight()), 1.f, 8.f));
        shader.uniform4f(sCreaseAO, llclamp((F32)crease_radius, 0.02f, 1.f), llclamp((F32)crease_strength, 0.f, 1.f), largest, noise_offset);
    }
}

// Exponential height fog (FSRenderHeightFog, fsHeightFogF.glsl). Every value is a
// uniform, so dragging a spinner does not rebuild the shaders; only the switch itself does. Reaches
// the haze program through LLPipeline::bindDeferredShader and the forward alpha programs through
// updateShaderUniforms. Conventions follow the sun rays: density per meter (optionally following
// the sky's haze, sqrt, half to twice), anisotropy 0-0.95, falloff per meter of height.
static void fs_upload_height_fog_uniforms(LLGLSLShader& shader)
{
    if (!LLGLSLShader::sGlobalDefines.count("FS_HEIGHT_FOG"))
    {
        return;
    }

    static LLCachedControl<F32> density(gSavedSettings, "FSRenderHeightFogDensity", 0.0005f);
    static LLCachedControl<F32> falloff(gSavedSettings, "FSRenderHeightFogFalloff", 0.02f);
    static LLCachedControl<F32> base_height(gSavedSettings, "FSRenderHeightFogBaseHeight", 0.f);
    static LLCachedControl<bool> base_absolute(gSavedSettings, "FSRenderHeightFogBaseAbsolute", false);
    static LLCachedControl<F32> max_opacity(gSavedSettings, "FSRenderHeightFogMaxOpacity", 0.85f);
    static LLCachedControl<F32> anisotropy(gSavedSettings, "FSRenderHeightFogAnisotropy", 0.6f);
    static LLCachedControl<bool> sky_color(gSavedSettings, "FSRenderHeightFogSkyColor", true);
    static LLCachedControl<LLColor3> tint(gSavedSettings, "FSRenderHeightFogTint", LLColor3::white);
    static LLCachedControl<bool> sky_haze(gSavedSettings, "FSRenderHeightFogSkyHaze", true);
    static LLStaticHashedString sHeightFog("fs_height_fog");
    static LLStaticHashedString sHeightFogColor("fs_height_fog_color");
    static LLStaticHashedString sHeightFogScatter("fs_height_fog_scatter");

    LLEnvironment& environment = LLEnvironment::instance();
    // Before login there is no environment yet (getCurrentSky and getWaterHeight would dereference
    // null): programs bound at the login screen, such as the UI, can come through here when every
    // program is marked to take the value uniforms. The fog programs get them again once in world.
    if (!environment.getCurrentEnvironmentInstance())
    {
        return;
    }

    F32 fog_density = llclamp((F32)density, 0.f, 0.1f);
    LLSettingsSky::ptr_t psky = environment.getCurrentSky();
    if (sky_haze && psky)
    {
        fog_density *= llclamp(sqrtf(llmax(psky->getHazeDensity(), 0.f) / 0.7f), 0.5f, 2.f);
    }
    fog_density *= FSWindField::fogDensityScale(); // the wind's gusts (FSRenderWindEffects), 1 without

    // The shader measures heights from the water (waterPlane)
    F32 base = llclamp((F32)base_height, -4096.f, 8192.f);
    if (base_absolute)
    {
        base -= environment.getWaterHeight();
    }

    const LLColor3 tint_color = tint;
    const LLColor3 tint_linear = linearColor3(tint_color);
    const F32 sky_dist = llmax(LLViewerCamera::getInstance()->getFar(), 64.f);

    shader.uniform4f(sHeightFog, fog_density, llclamp((F32)falloff, 0.f, 1.f), base, llclamp((F32)max_opacity, 0.f, 1.f));
    shader.uniform4f(sHeightFogColor, tint_linear.mV[VRED], tint_linear.mV[VGREEN], tint_linear.mV[VBLUE], sky_color ? 1.f : 0.f);
    shader.uniform2f(sHeightFogScatter, llclamp((F32)anisotropy, 0.f, 0.95f), sky_dist);
}

// Setting values the shared shader objects read as uniforms rather than global
// defines, so that changing one does not change every program's binary cache key. Called from
// updateShaderUniforms, which reaches the listed programs and their rigged variants (materials,
// PBR terrain) on the first bind of each frame, and from LLPipeline::bindDeferredShader for the
// deferred light and soften programs, which are not listed. Programs without a uniform have no
// location for it, which makes its upload a no-op; uniform1f skips unchanged values.
// The values are rounded as the defines' text was (%.1f and %.2f), so rendering is unchanged.
// static
void LLViewerShaderMgr::uploadValueUniforms(LLGLSLShader& shader)
{
    static LLCachedControl<F32> specular_exponent(gSavedSettings, "RenderSpecularExponent", 368.f);
    static LLCachedControl<F32> triplanar_factor(gSavedSettings, "RenderTerrainPBRTriplanarBlendFactor", 8.f);
    static LLStaticHashedString sSpecularExponent("specular_exponent");
    static LLStaticHashedString sTriplanarFactor("terrain_triplanar_blend_factor");

    shader.uniform1f(sSpecularExponent, (F32)ll_round((F32)specular_exponent * 10.f) / 10.f);
    shader.uniform1f(sTriplanarFactor, (F32)ll_round((F32)triplanar_factor * 100.f) / 100.f);
    fs_upload_shading_occlusion(shader);

    // FSRenderSunDiscSpecular: the sun's specular lobe from its disc (fsSunDiscPunctual in deferredUtil.glsl)
    static LLCachedControl<bool> sun_disc_spec(gSavedSettings, "FSRenderSunDiscSpecular", false);
    static LLStaticHashedString sSunDiscSpec("fs_sun_disc_spec");
    shader.uniform1f(sSunDiscSpec, sun_disc_spec ? 1.f : 0.f);

    // FSRenderAlphaCoverage: alpha gained per mip level in the alpha masked shaders
    if (LLGLSLShader::sGlobalDefines.count("FS_ALPHA_COVERAGE"))
    {
        static LLCachedControl<F32> coverage(gSavedSettings, "FSRenderAlphaCoverageStrength", 0.25f);
        static LLStaticHashedString sAlphaCoverage("fs_alpha_coverage");
        shader.uniform1f(sAlphaCoverage, llclamp((F32)coverage, 0.f, 1.f));
    }

    fs_upload_height_fog_uniforms(shader);

    // FSRenderTerrainAntiTiling: strength, hex tiling distance, cell rotation
    if (LLGLSLShader::sGlobalDefines.count("FS_TERRAIN_ANTI_TILING"))
    {
        static LLCachedControl<F32> strength(gSavedSettings, "FSRenderTerrainAntiTilingStrength", 0.75f);
        static LLCachedControl<F32> distance(gSavedSettings, "FSRenderTerrainAntiTilingHexDistance", 48.f);
        static LLCachedControl<bool> no_rotation(gSavedSettings, "FSRenderTerrainAntiTilingNoRotation", false);
        static LLStaticHashedString sAntiTiling("fs_terrain_anti_tiling");
        shader.uniform4f(sAntiTiling, llclamp((F32)strength, 0.f, 1.f), llclamp((F32)distance, 4.f, 512.f), no_rotation ? 0.f : 1.f, 0.f);
    }
}

// The shadow, GPU-driven and other programs outside mShaderList only take the value
// uniforms when something marks them dirty. Marks every program, so each one runs
// updateShaderUniforms (and with it uploadValueUniforms) once at its next bind: after a shader load
// that needs them, and when such a value changes.
// static
void LLViewerShaderMgr::fsMarkAllUniformsDirty()
{
    for (LLGLSLShader* shader : LLGLSLShader::sInstances)
    {
        shader->mUniformsDirty = true;
    }
}

// setShaders, where a load phase failed: true when the new shader settings were reverted and the shaders loaded again
bool fs_retry_after_failed_load(LLViewerShaderMgr& mgr, const char* phase, bool& reentrance)
{
    // Shader settings revert on a failed load: retry without the new options rather than exit
    if (fsRecoverFromShaderFailure(phase))
    {
        reentrance = false;
        mgr.setShaders();
        return true;
    }
    return false;
}

// loadShadersDeferred, the rigged material programs
void fs_add_rigged_material_permutations(LLGLSLShader& shader, U32 alpha_mode)
{
                // The hair split, blended alpha mode only
                if (alpha_mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND && fs_use_fs_hair())
                {
                    shader.addPermutation("FS_HAIR", "1");
                }
                // Hybrid OIT: the rigged fringe accumulates too
                if (alpha_mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND && gFSAlphaHybridOITShaders)
                {
                    shader.addPermutation("FS_WBOIT", "1");
                    add_fs_vboit(shader); // FSRenderAlphaVBOIT
                }
}

// loadShadersDeferred, the material programs that aren't rigged
void fs_add_material_permutations(LLGLSLShader& shader, U32 alpha_mode, bool use_wboit)
{
                // WBOIT, blended alpha mode only
                if (use_wboit && alpha_mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND)
                {
                    shader.addPermutation("FS_WBOIT", "1");
                    add_fs_vboit(shader); // FSRenderAlphaVBOIT
                }
                // Hybrid OIT: in-world alpha gets the core and fringe split too (and FSRenderAlphaPlainCorePrepass)
                if ((gFSAlphaHybridOITShaders || fs_plain_core_prepass_shaders()) && alpha_mode == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND)
                {
                    shader.addPermutation("FS_HAIR", "1");
                }
}

// loadShadersDeferred, the alpha programs, after HAS_SKIN
void fs_add_alpha_split_permutations(LLGLSLShader* shader, bool rigged, bool hud, bool no_discard)
{
            if (rigged)
            {
                // The hair split. The no discard program is never bound in the hair passes (nor the
                // hybrid OIT or WBOIT ones): it has no FS_HAIR or FS_WBOIT, and no discards at all
                if (no_discard)
                {
                    shader->addPermutation("FS_NO_DISCARD", "1");
                }
                else if (fs_use_fs_hair())
                {
                    shader->addPermutation("FS_HAIR", "1");
                }
            }
            // Hybrid OIT: in-world alpha gets the core and fringe split too (and FSRenderAlphaPlainCorePrepass)
            else if ((gFSAlphaHybridOITShaders || fs_plain_core_prepass_shaders()) && !hud)
            {
                shader->addPermutation("FS_HAIR", "1");
            }
}

// loadShadersDeferred, the alpha programs, after IS_HUD
void fs_add_alpha_pass_permutations(LLGLSLShader* shader, bool rigged, bool hud, bool no_discard, bool use_wboit)
{
            // WBOIT
            if (use_wboit && !hud && !no_discard && (!rigged || gFSAlphaHybridOITShaders)) // rigged too for the hybrid OIT
            {
                shader->addPermutation("FS_WBOIT", "1");
                add_fs_vboit(*shader); // FSRenderAlphaVBOIT
            }
            // Soft particles
            if (!hud && !rigged)
            {
                add_soft_particles(shader);
            }
}

// loadShadersDeferred, the alpha programs: builds the optional no discard program. True when it failed to build
// (unloaded, its draws take the stock rigged program)
bool fs_no_discard_program_failed(LLGLSLShader* shader, bool no_discard)
{
            // The no discard program is optional: without it its draws take the stock rigged program
            if (no_discard)
            {
                if (!shader->createShader())
                {
                    LL_WARNS("Shader") << "FSRenderAlphaRiggedNoDiscard: the no discard rigged alpha program failed to build; "
                                       << "its draws take the stock rigged alpha program" << LL_ENDL;
                    shader->unload();
                    return true;
                }
            }
            return false;
}

namespace
{
    // A load ran before LLEnvironment existed and left the GPU-driven inputs unprepared
    bool sGDDInputsPending = false;

    bool gdd_inputs_pending()
    {
        return sGDDInputsPending && LLEnvironment::instanceExists();
    }

    // Before the first world frame's draws: the inputs initWindow's load skipped, all in one go. Left to each
    // program's first draw, every lookup waited for the render thread's backlog separately (a 900 ms frame
    // after login, 32 waits). Here the first wait empties the queue and the rest are short round trips.
    void gdd_prepare_pending(FSFrameHookContext&)
    {
        sGDDInputsPending = false;
        fsGDDPrepareInputs();
    }

    LLTrace::BlockTimerStatHandle FTM_FS_GDD_PREPARE_INPUTS("FS GPU-Driven Prepare Inputs");
    FSFrameHooks::Registration sGDDPrepareHook(FSFramePoint::BeforeShadows, -1000, "FS GPU-Driven Prepare Inputs",
                                               FTM_FS_GDD_PREPARE_INPUTS, &gdd_prepare_pending, &gdd_inputs_pending);

    // Programs built after a load (the tiled sun light's, at their first use) into the binary cache's index, so the
    // next launch loads them instead of compiling them (LLShaderMgr::fsPersistCacheIndexIfDirty). A second viewer
    // leaves the index alone, as setShaders does.
    bool cache_index_dirty()
    {
        return LLViewerShaderMgr::instance()->mFSCacheIndexDirtySince != 0.0 && !LLAppViewer::instance()->isSecondInstance();
    }

    void persist_cache_index(FSFrameHookContext&)
    {
        LLViewerShaderMgr::instance()->fsPersistCacheIndexIfDirty();
    }

    LLTrace::BlockTimerStatHandle FTM_FS_SHADER_CACHE_INDEX("FS Shader Cache Index");
    FSFrameHooks::Registration sCacheIndexHook(FSFramePoint::AfterPresent, 1000, "FS Shader Cache Index",
                                               FTM_FS_SHADER_CACHE_INDEX, &persist_cache_index, &cache_index_dirty);
}

void fsAfterShaderLoad(bool loaded)
{
    // Binding applies LLEnvironment's uniforms, and initWindow's load runs before LLEnvironment exists:
    // that load leaves the inputs to the first world frame (gdd_prepare_pending)
    if (!loaded)
    {
        return;
    }
    if (LLEnvironment::instanceExists())
    {
        sGDDInputsPending = false;
        fsGDDPrepareInputs();
    }
    else
    {
        sGDDInputsPending = true;
    }
}
