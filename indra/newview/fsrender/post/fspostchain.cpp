/**
 * @file fspostchain.cpp
 * @brief The post processing chain of the main view, stage by stage (see fspostchain.h).
 * The code is LLPipeline::renderFinalize's (Linden Lab, with Firestorm's and Trishstorm's changes), split into stages.
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "fsrender/core/pipeline_internal.h"
#include "fsrender/gbuffer/fstagdepth.h"
#include "fsrender/post/fspostchain.h"
#include "fsrender/post/fsfsr.h" // FSRenderFSR
#include "fsrender/core/fsdrawutil.h" // fsDrawScreenTriangle
#include "fsrender/core/fsframehooks.h"
#include "fsrender/core/fsviewerwindow.h" // tileToFrame
#include "fsrender/environment/fsblackhole.h" // FSBlackHole::isShown

// static
void FSPostChain::render(LLPipeline& pipe)
{
    llassert(!gCubeSnapshot);
    LLVertexBuffer::unbind();
    LLGLState::checkStates();

    pipe.assertInitialized();

    LL_RECORD_BLOCK_TIME(FTM_RENDER_BLOOM);
    LL_PROFILE_GPU_ZONE("renderFinalize");

    gGL.color4f(1, 1, 1, 1);
    LLGLDepthTest depth(GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable cull(GL_CULL_FACE);

    pipe.enableLightsFullbright();

    gGL.setColorMask(true, true);
    glClearColor(0, 0, 0, 0);

    FSPostChain chain(pipe);
    chain.run();
}

void FSPostChain::run()
{
    static LLCachedControl<bool> has_hdr(gSavedSettings, "RenderHDREnabled", true);
    mHDR = gGLManager.mGLVersion > 4.05f && has_hdr();

    mPipe.mLensDoF.mActive = false; // renderDoF sets it again when depth of field runs
    mPipe.mFSNoPost = fs_tonemap_no_post(); // bloom is skipped when tonemap won't read it

    // Avatars only snapshot. These passes reuse the exposure and the SSR history of the
    // full scene render taken just before them, so the avatars are exposed and reflect as they do
    // in the world. Effects that spread light across the frame (glow, bloom, sun rays, depth of
    // field, anti-aliasing, lens effects, vignette) are skipped: they would smear the avatars into
    // a background that is about to be removed.
    mAvatarPass = (mHDR && LLPipeline::isAvatarOnlyRender()) ? LLPipeline::sAvatarOnlyPass : (S32)LLPipeline::AVATAR_ONLY_OFF;
    mAvatarsOnly = mAvatarPass != LLPipeline::AVATAR_ONLY_OFF;
    if (mAvatarPass == LLPipeline::AVATAR_ONLY_ALPHA)
    {
        mPipe.presentAvatarOnlyAlpha();
        return;
    }

    mCASLate = false; // FSRenderCASAfterAA, decided with the tone mapping below
    sFSTonemapVignette = false; // FSRenderVignetteInTonemap, the same
    if (mHDR)
    {
        prepareHDRScene();
        toneMap();
    }
    else
    {
        // Weather: without HDR, before the gamma correction; never in an avatars only render
        // (mAvatarsOnly needs HDR, so it is asked of the pipeline here)
        if (!LLPipeline::isAvatarOnlyRender())
        {
            // Screen-space reflections trace the last frame's scene without HDR too (prepareHDRScene does this with it)
            mPipe.copyScreenSpaceReflections(&mPipe.mRT->screen, &mPipe.mSceneMap);
            mPipe.buildHiZBuffer();
            FSPrecipitation::render();
        }
        mPipe.gammaCorrect(&mPipe.mRT->screen, &mPipe.mPostPingMap);
    }

    LLVertexBuffer::unbind();

    glowAndDepthOfField();
    antiAlias();
    FSFrameHooks::run(FSFramePoint::PostAfterAntiAlias, mPipe, FSFrameData::get().mActive && !mAvatarsOnly, &mSource, &mTarget);
    // Weather under FSR: the drops, sharp at window size and outside its history (prepareHDRScene drew the rest)
    if (mHDR && !mAvatarsOnly && mSource && FSFSR::frameActive() && gFSPrecipitationDisplayProgram.isComplete())
    {
        FSPrecipitation::render_display(*mSource);
    }
    finishingEffects();
    FSFrameHooks::run(FSFramePoint::PostAfterFinishing, mPipe, FSFrameData::get().mActive && !mAvatarsOnly, &mSource, &mTarget);
    visualize();
    present();
    FSFrameHooks::run(FSFramePoint::AfterPresent, mPipe, FSFrameData::get().mActive && !mAvatarsOnly);
    overlays();

    LLVertexBuffer::unbind();

    LLGLState::checkStates();

    // flush calls made to "addTrianglesDrawn" so far to stats machinery
    mPipe.recordTrianglesDrawn();
}

void FSPostChain::prepareHDRScene()
{
    LLPipeline& pipe = mPipe;
    // Avatars only snapshot
    //copyScreenSpaceReflections(&mRT->screen, &mSceneMap);
    mToneMapSource = &pipe.mRT->screen;
    if (mAvatarsOnly)
    {
        pipe.mBloomLevelCount = 0;
        if (mAvatarPass == LLPipeline::AVATAR_ONLY_BLACK)
        {
            const U32 width = pipe.mRT->screen.getWidth();
            const U32 height = pipe.mRT->screen.getHeight();
            if (!pipe.mAvatarOnlyBlack.isComplete() || pipe.mAvatarOnlyBlack.getWidth() != width || pipe.mAvatarOnlyBlack.getHeight() != height)
            {
                pipe.mAvatarOnlyBlack.release();
                pipe.mAvatarOnlyBlack.allocate(width, height, GL_RGBA16F);
            }
            if (pipe.mAvatarOnlyBlack.isComplete())
            {
                pipe.mAvatarOnlyBlack.copyContents(pipe.mRT->screen, 0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
        }
        else if (pipe.renderAvatarOnlyMatte())
        {
            mToneMapSource = &pipe.mAvatarOnlyColor;
        }
        return;
    }

    // Weather under FSR: the bolts before the reactive mask, so FSR takes them from this frame instead of blending
    // them into its history, and with the jitter FSR takes back out of every pixel. The drops follow after FSR
    // (run(), below the upscale): thin streaks still faded in its history. Without FSR both stay after the SSR copy,
    // below. The haze is in the scene already, drawn before the alpha (FSPrecipitation::renderHaze).
    const bool fs_weather_before_fsr = FSFSR::frameActive();
    if (fs_weather_before_fsr)
    {
        FSJitter::JitterScope fs_weather_jitter(true);
        if (gFSPrecipitationDisplayProgram.isComplete())
        {
            FSPrecipitation::render_scene();
        }
        else
        {
            FSPrecipitation::render();
        }
    }
    // The light added over the HDR scene: sun rays, light shafts, dust motes, rain and snow. Normally after the
    // reflections' copy below, so reflections don't pick it up a second time. With a black hole showing, before the
    // hooks instead, so the hole draws over it: added after, it lit the hole's black again and showed the outline of
    // what was swallowed.
    auto fs_add_light = [&pipe, fs_weather_before_fsr]()
    {
        // Added into the HDR scene before exposure is measured, so the exposure accounts for them
        pipe.renderSunRays();
        pipe.renderUnderwaterRays(); // Underwater light rays, instead of the sun rays under water
        pipe.renderSpotVolumetrics();
        // FSRenderMergePostPasses: the rays the projector light did not take into its composite
        if (sFSPendingRayMap)
        {
            fs_composite_rays(pipe.mRT->screen, pipe.mScreenTriangleVB, sFSPendingRayMap, sFSPendingRayColor);
            sFSPendingRayMap = nullptr;
        }
        pipe.renderDustMotes(); // Dust motes, lit by the two passes above
        // Weather: rain and snow, after the SSR copy, before bloom, exposure and tone mapping
        if (!fs_weather_before_fsr)
        {
            FSPrecipitation::render();
        }
    };
    const bool fs_light_first = FSBlackHole::isShown();
    if (fs_light_first)
    {
        fs_add_light();
    }
    {
        // The HDR scene with its alpha (FSR's reactive mask); the screen target stays the source
        LLRenderTarget* hdr_source = &pipe.mRT->screen;
        LLRenderTarget* hdr_target = nullptr;
        FSFrameHooks::run(FSFramePoint::PostHDRScene, mPipe, FSFrameData::get().mActive, &hdr_source, &hdr_target);
    }
    // The highlights and debug displays the alpha pass held back (FSJitter::beginDeferOverlays): into the HDR scene
    // after the reactive mask, so they aren't counted as reactive, and go through bloom and tone mapping as before
    bool fs_held_debug_alpha = false;
    const bool fs_held_overlays = FSJitter::takeDeferredOverlays(fs_held_debug_alpha);
    // every jittered frame, recorded: the steadied depth for the draws after the present (FSJitter::PresentedDepthScope),
    // built by the first of them that draws against it
    if (FSJitter::frameActive())
    {
        // from the depth the present will write (the same test as there): the depth before alpha
        // when name tags ignore alpha, what the outlines were tested against before
        // (with the opaque cores of alpha drawn in: fstagdepth.h)
        LLRenderTarget* fs_present_tag_depth = FSTagDepth::forUI(pipe);
        FSJitter::setPresentedDepthSource(fs_present_tag_depth ? *fs_present_tag_depth : pipe.mRT->deferredScreen,
                                          pipe.mRT->screen.getWidth(), pipe.mRT->screen.getHeight(), pipe.mScreenTriangleVB);
    }
    if (fs_held_overlays)
    {
        pipe.pushRenderTypeMask();
        memcpy(pipe.mRenderTypeEnabled, sFSHeldOverlayRenderTypes, sizeof(pipe.mRenderTypeEnabled));
        // FSR takes its input as jittered and moves every pixel back by the jitter: drawn unjittered, the overlays
        // danced. With the jitter, after the reactive mask (so FSR accumulates them like the scene).
        FSJitter::JitterScope fs_fsr_overlay_jitter(FSFSR::frameActive());
        fs_render_held_overlays(pipe, fs_held_debug_alpha);
        pipe.popRenderTypeMask();
    }
    // GCP: the scene the next frame's screen-space reflections trace, and its Hi-Z
    // pyramid. The scene staged before the post-water alpha, not mRT->screen (see there).
    pipe.copyScreenSpaceReflections(&pipe.mRT->screen, &pipe.mSceneMap);
    pipe.buildHiZBuffer();

    if (!fs_light_first)
    {
        fs_add_light();
    }
    pipe.renderBloom();

    // With a fixed exposure range the exposure shader's target doesn't depend on luminance
    //generateLuminance(&mRT->screen, &mLuminanceMap);
    // A snapshot in tiles keeps the exposure the screen had: measured per tile, it moved toward each tile's own
    // brightness in turn, and the tiles showed in the picture as steps in brightness
    if (FSViewerWindow::tileToFrame().isExactlyZero())
    {
        F32 exp_min, exp_max;
        pipe.getExposureRange(exp_min, exp_max);
        if (exp_min != exp_max)
        {
            pipe.generateLuminance(&pipe.mRT->screen, &pipe.mLuminanceMap);
        }

        pipe.generateExposure(&pipe.mLuminanceMap, &pipe.mExposureMap);
    }
    // FSRenderLensFlareHQ: how much of the sun is uncovered and how bright, on the resolved
    // HDR scene with this frame's exposure, for the lens effects pass to draw the flare from. See-through hair over
    // the sun has dimmed the scene already, so its depth mustn't hide the sun as well (fs_ray_depth).
    FSLensFlare::measureSun(pipe.mRT->screen, fs_ray_depth(), pipe.mExposureMap, pipe.mScreenTriangleVB);
}

void FSPostChain::toneMap()
{
    LLPipeline& pipe = mPipe;
    static LLCachedControl<F32> cas_sharpness(gSavedSettings, "RenderCASSharpness", 0.4f);
    // Avatars only snapshot: sharpening would ring against the black background
    //bool apply_cas = cas_sharpness != 0.0f && gCASProgram.isComplete() && gCASLegacyGammaProgram.isComplete();
    //tonemap(&mRT->screen, apply_cas ? &mRT->deferredLight : &mPostPingMap, !apply_cas);
    bool apply_cas = !mAvatarsOnly && cas_sharpness != 0.0f && gCASProgram.isComplete() && gCASLegacyGammaProgram.isComplete();
    apply_cas = apply_cas && !FSDynamicResolution::upscalerReplacesCAS(&pipe.mRT->screen); // NIS present sharpens instead
    // FSRenderCASAfterAA: sharpen after anti-aliasing (below), so CAS doesn't harden the
    // stair steps the anti-aliasing then has to fight; the tone mapper writes the post buffer itself
    static LLCachedControl<bool> cas_after_aa(gSavedSettings, "FSRenderCASAfterAA", false);
    // FSRenderVignetteInTonemap: only where the tone mapper writes the display encoded image and
    // nothing that should come before the vignette runs between (RLVa's sphere runs after lens effects).
    // CAS sharpening before anti-aliasing would take the tone mapper's output: with the vignette there, it
    // sharpens after anti-aliasing instead (the vignette did nothing with CAS on, its default).
    static LLCachedControl<bool> vignette_in_tonemap(gSavedSettings, "FSRenderVignetteInTonemap", false);
    const bool fs_vignette_wanted = vignette_in_tonemap && !mAvatarsOnly && LLPipeline::RenderVignette.mV[0] > 0.f &&
                                    !RlvActions::hasBehaviour(RLV_BHVR_SETSPHERE);
    mCASLate = apply_cas && (cas_after_aa || fs_vignette_wanted);
    apply_cas = apply_cas && !mCASLate;
    sFSTonemapVignette = fs_vignette_wanted && !apply_cas;
    pipe.tonemap(mToneMapSource, apply_cas ? &pipe.fsLightScratch() : &pipe.mPostPingMap, !apply_cas);

    if (apply_cas)
    {
        // Gamma Corrects
        pipe.applyCAS(&pipe.fsLightScratch(), &pipe.mPostPingMap);
    }
}

void FSPostChain::glowAndDepthOfField()
{
    LLPipeline& pipe = mPipe;
    // Avatars only snapshot: no glow
    //generateGlow(&mPostPingMap);
    if (!mAvatarsOnly)
    {
        pipe.generateGlow(&pipe.mPostPingMap);
    }

    mSource = &pipe.mPostPingMap;
    mTarget = &pipe.mPostPongMap;

    // Skipped with glow off: it would only add a cleared buffer
    //combineGlow(sourceBuffer, targetBuffer);
    //std::swap(sourceBuffer, targetBuffer);
    if (LLPipeline::sRenderGlow && !mAvatarsOnly) // Avatars only snapshot: no glow
    {
        // Added to the image where it is, only where there is any glow: the combine copied the whole image into the
        // other buffer for a glow map that is black nearly everywhere
        if (gFSGlowAddProgram.isComplete())
        {
            LL_PROFILE_GPU_ZONE("glow combine");
            LLGLEnable blend(GL_BLEND);
            LLGLDepthTest depth(GL_FALSE, GL_FALSE);
            gGL.setSceneBlendType(LLRender::BT_ADD);
            mSource->bindTarget();
            gFSGlowAddProgram.bind();
            gFSGlowAddProgram.bindTexture(LLShaderMgr::DEFERRED_EMISSIVE, &pipe.mGlow[1]);
            fsDrawScreenTriangle(pipe.mScreenTriangleVB);
            gFSGlowAddProgram.unbind();
            mSource->flush();
            gGL.setSceneBlendType(LLRender::BT_ALPHA);
        }
        else
        {
            pipe.combineGlow(mSource, mTarget);
            std::swap(mSource, mTarget);
        }
    }

    gGLViewport[0] = gViewerWindow->getWorldViewRectRaw().mLeft;
    gGLViewport[1] = gViewerWindow->getWorldViewRectRaw().mBottom;
    gGLViewport[2] = gViewerWindow->getWorldViewRectRaw().getWidth();
    gGLViewport[3] = gViewerWindow->getWorldViewRectRaw().getHeight();
    glViewport(gGLViewport[0], gGLViewport[1], gGLViewport[2], gGLViewport[3]);

    if((LLPipeline::RenderDepthOfFieldInEditMode || !LLToolMgr::getInstance()->inBuildMode()) &&
        LLPipeline::RenderDepthOfField &&
        !gCubeSnapshot &&
        !mAvatarsOnly) // Avatars only snapshot
    {
        pipe.renderDoF(mSource, mTarget);
        std::swap(mSource, mTarget);
    }
}

void FSPostChain::antiAlias()
{
    LLPipeline& pipe = mPipe;
    // Avatars only snapshot: anti-aliasing would blend the edges with the black background
    // if (RenderFSAAType == 1)
    if (mAvatarsOnly || FSFSR::frameActive()) // FSRenderFSR: anti-aliases itself
    {
    }
    else if (LLPipeline::RenderFSAAType == 1)
    {
        pipe.applyFXAA(mSource, mTarget);
        std::swap(mSource, mTarget);
    }
    else if (LLPipeline::RenderFSAAType == 2)
    {
        pipe.generateSMAABuffers(mSource);
        pipe.applySMAA(mSource, mTarget);
        std::swap(mSource, mTarget);
    }

    // FSRenderCASAfterAA: sharpen the anti-aliased image
    if (mCASLate)
    {
        sFSCASLate = true;
        pipe.applyCAS(mSource, mTarget);
        sFSCASLate = false;
        std::swap(mSource, mTarget);
    }
}

void FSPostChain::finishingEffects()
{
    LLPipeline& pipe = mPipe;
    // <FS:Beq> Restore shader post proc for Vignette
    LLRenderTarget* auxActiveBuffer = mSource;
    // Use whichever ping/pong buffer isn't the source, it depends on glow and DoF
    //LLRenderTarget* auxTargetBuffer = RenderFSAAType ? &mRT->screen : &mPostPingMap;
    LLRenderTarget* auxTargetBuffer = LLPipeline::RenderFSAAType ? &pipe.mRT->screen : (mSource == &pipe.mPostPingMap ? &pipe.mPostPongMap : &pipe.mPostPingMap);
    // A frame point replaced the chain's image with one of its own (FSR's window sized upscale):
    // the finishing effects go on in the pair it gave, at its size
    if (mTarget && mSource != &pipe.mRT->screen && mSource != &pipe.mPostPingMap && mSource != &pipe.mPostPongMap)
    {
        auxTargetBuffer = mTarget;
    }
    // FSRenderMergePostPasses: the vignette in the lens effects pass, when nothing runs between them
    sFSFoldVignette = !mAvatarsOnly && fs_merge_post_passes() && LLPipeline::RenderVignette.mV[0] > 0.f &&
                      !RlvActions::hasBehaviour(RLV_BHVR_SETSPHERE) &&
                      !sFSTonemapVignette; // FSRenderVignetteInTonemap: done already
    if (sFSFoldVignette)
    {
        // The lens effects pass stores its image in its target, the vignette pass reads it back and stores its own
        // in the lens effects' source: the merged pass rounds as those 8 bit targets would. A 16 bit float one in
        // between rounds less than the 8 bit output does.
        auto levels = [&pipe](LLRenderTarget* target)
        {
            return ((target == &pipe.mPostPingMap || target == &pipe.mPostPongMap) && fs_post_chain_8bit()) ? 255.f : 0.f;
        };
        sFSVignetteQuantize[0] = levels(auxTargetBuffer);
        sFSVignetteQuantize[1] = sFSVignetteQuantize[0] > 0.f ? 0.f : levels(auxActiveBuffer); // it writes to the target itself
    }
    bool fs_vignette_done = sFSTonemapVignette; // FSRenderVignetteInTonemap
    // Lens effects, on the anti-aliased image so the aberration and grain stay crisp
    if (!mAvatarsOnly && pipe.renderLensEffects(auxActiveBuffer, auxTargetBuffer))
    {
        std::swap(auxActiveBuffer, auxTargetBuffer);
        fs_vignette_done = fs_vignette_done || sFSFoldVignette; // FSRenderMergePostPasses (or FSRenderVignetteInTonemap)
    }
    sFSFoldVignette = false; // FSRenderMergePostPasses
// [RLVa:KB] - @setsphere
    if (RlvActions::hasBehaviour(RLV_BHVR_SETSPHERE))
    {
        LLShaderEffectParams params(auxActiveBuffer, auxTargetBuffer, false);
        LLVfxManager::instance().runEffect(EVisualEffect::RlvSphere, &params);
        // flip the buffers round
        auxActiveBuffer = params.m_pDstBuffer;
        auxTargetBuffer = params.m_pSrcBuffer;
    }
// [/RLVa:KB]

    // Avatars only snapshot: a vignette would darken the avatars toward the corners
    //if (renderVignette(auxActiveBuffer, auxTargetBuffer))
    if (!mAvatarsOnly && !fs_vignette_done && pipe.renderVignette(auxActiveBuffer, auxTargetBuffer)) // FSRenderMergePostPasses: unless the lens effects did it
    {
        std::swap(auxActiveBuffer, auxTargetBuffer);
    };
    // </FS:Beq>
    // <FS:Beq> new shader for snapshot frame helper
    // Avatars only snapshot
    //if (renderSnapshotFrame(auxActiveBuffer, auxTargetBuffer))
    if (!mAvatarsOnly && pipe.renderSnapshotFrame(auxActiveBuffer, auxTargetBuffer))
    {
        std::swap(auxActiveBuffer, auxTargetBuffer);
    };

    mSource = auxActiveBuffer;
    mTarget = auxTargetBuffer; // the free one, for the passes at PostAfterFinishing
    // </FS:Beq>
}

void FSPostChain::visualize()
{
    LLPipeline& pipe = mPipe;
    if (LLPipeline::RenderBufferVisualization > -1)
    {
        switch (LLPipeline::RenderBufferVisualization)
        {
        case 0:
        case 1:
        case 2:
        case 3:
            pipe.visualizeBuffers(&pipe.mRT->deferredScreen, mSource, LLPipeline::RenderBufferVisualization);
            break;
        case 4:
            pipe.visualizeBuffers(&pipe.mLuminanceMap, mSource, 0);
            break;
        case 5:
        {
            if (LLPipeline::RenderFSAAType > 0)
            {
                pipe.visualizeBuffers(&pipe.mFXAAMap, mSource, 0);
            }
            break;
        }
        case 6:
        {
            if (LLPipeline::RenderFSAAType == 2)
            {
                pipe.visualizeBuffers(&pipe.mSMAABlendBuffer, mSource, 0);
            }
            break;
        }
        default:
            break;
        }
    }

    gFSPointLightShadows.drawDebugAtlas(mSource, pipe.mScreenTriangleVB); // FSRenderLocalLightShadowDebug 2 and up
    FSShelterMap::instance().drawDebug(mSource, pipe.mScreenTriangleVB); // Weather: FSWeatherShelterDebug
}

void FSPostChain::present()
{
    LLPipeline& pipe = mPipe;
    // Present the screen target.
    LL_PROFILE_GPU_ZONE("present"); // FSRenderGPUTimings: the last full screen pass, timed on its own

    // Avatars only snapshot: no dither noise, the colour has to line up with the matte
    //gDeferredPostNoDoFNoiseProgram.bind(); // Add noise as part of final render to screen pass to avoid damaging other post effects
    // Debanding dither: an 8 bit post chain was dithered when it was written, so the present
    // copies it unchanged; a 16 bit float one is dithered here, in place of the stock noise.
    // The dynamic resolution upscale resamples, so it always dithers.
    // FSR upscales after the tone mapper, which then leaves the dither out (a screen-locked pattern at the
    // render resolution fed FSR's history): the present dithers the upscaled frame instead.
    LLGLSLShader& present_noise = (fs_deband_enabled() && fs_post_chain_8bit() && !FSFSR::frameActive()) ? gDeferredPostNoDoFProgram : gDeferredPostNoDoFNoiseProgram;
    LLGLSLShader& present_shader = mAvatarsOnly ? gDeferredPostNoDoFProgram : FSDynamicResolution::presentShader(present_noise, mSource);
    present_shader.bind(); // Add noise as part of final render to screen pass to avoid damaging other post effects
    FSDynamicResolution::setupPresent(present_shader); // Dynamic resolution
    fs_set_deband(present_shader, true);

    // Whatever is last in the above post processing chain should _always_ be rendered directly here.  If not, expect problems.
    present_shader.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, mSource);
    // Name tags through alpha: the depth before alpha, taken this frame, for the UI over the world
    // (with the opaque cores of alpha drawn in: fstagdepth.h)
    LLRenderTarget* fs_tag_depth = mAvatarsOnly ? nullptr : FSTagDepth::forUI(pipe);
    present_shader.bindTexture(LLShaderMgr::DEFERRED_DEPTH, fs_tag_depth ? fs_tag_depth : &pipe.mRT->deferredScreen, true);

    present_shader.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (GLfloat)mSource->getWidth(), (GLfloat)mSource->getHeight());

    {
        LLGLDepthTest depth_test(GL_TRUE, GL_TRUE, GL_ALWAYS);
        pipe.mScreenTriangleVB->setBuffer();
        pipe.mScreenTriangleVB->drawArrays(LLRender::TRIANGLES, 0, 3);
    }

    present_shader.unbind();
}

void FSPostChain::overlays()
{
    LLPipeline& pipe = mPipe;
    gGL.setSceneBlendType(LLRender::BT_ALPHA);

    pipe.renderSnapshotGuidesOverlay(); // <FS:Beq/> Render snapshot guides as part of UI
    pipe.renderFocusPoint(); // <FS:Beq/> FIRE-32023 render focus point

    if (pipe.hasRenderDebugMask(LLPipeline::RENDER_DEBUG_PHYSICS_SHAPES))
    {
        FSJitter::PresentedDepthScope fs_jitter_depth; // FSRenderFSR: tested against the steadied depth, not the jittered one
        pipe.renderPhysicsDisplay();
    }

    /*if (LLRenderTarget::sUseFBO && !gCubeSnapshot)
    { // copy depth buffer from mRT->screen to framebuffer
        LLRenderTarget::copyContentsToFramebuffer(mRT->screen, 0, 0, mRT->screen.getWidth(), mRT->screen.getHeight(), 0, 0,
                                                  mRT->screen.getWidth(), mRT->screen.getHeight(),
                                                  GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    }*/
}
