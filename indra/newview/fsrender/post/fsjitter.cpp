/**
 * @file fsjitter.cpp
 * @brief The main camera's sub-pixel jitter for FSR, see fsjitter.h.
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"
#include "fsrender/core/pipeline_internal.h"

#include "fsrender/post/fsjitter.h"
#include "fsrender/core/fsdrawutil.h" // render-architecture: fsDrawScreenTriangle
#include "fsrender/core/fsframedata.h"
#include "fsrender/core/fstargetutil.h" // render-architecture: shared target (re)allocation
#include "fsrender/gbuffer/fsmotionvectors.h"
#include "fsrender/post/fsfsr.h"

#include "fsreversez.h"
#include "fstaajitter.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llimagegl.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llvertexbuffer.h"
#include "llviewercontrol.h"
#include "llviewerdisplay.h"
#include "pipeline.h"

LLGLSLShader gFSJitterOverlayDepthProgram;
LLGLSLShader gFSJitterDepthCopyProgram;

extern bool gSnapshot;

namespace
{
    bool sFrameActive = false;      // the jitter runs this frame
    F32 sJitterX = 0.f;             // this frame's jitter, NDC
    F32 sJitterY = 0.f;

    // Heap allocated: a static LLRenderTarget would release GL objects after the context is gone
    LLRenderTarget* sPreAlpha = nullptr;
    U32 sPreAlphaFrame = 0;         // frame whose scene sPreAlpha holds

    // The steadied depth and the history that steadies it (build_overlay_depth): two targets, each its depth and
    // RG32F, built into in turn, the other read as last frame's
    struct OverlayHistory
    {
        LLRenderTarget* mTargets[2] = { nullptr, nullptr };
        U32 mFrames[2] = { 0, 0 };  // FSFrameData frame each was built in
        U32 mIndex = 0;             // the one built last
        U32 mPhase = 0;             // frames into the two running windows (see fsJitterOverlayDepthF.glsl)
    };

    // Overlays held back from the alpha pass (beginDeferOverlays)
    bool sDeferring = false;        // inside the main view's alpha pass, holding them back
    U32 sOverlayFrame = 0;          // frame whose overlays wait for renderFinalize, 0 none
    U32 sDebugAlphaFrame = 0;       // frame whose "Highlight Transparent" waits with them

    // setPresentedDepthSource: the presented depth's source this frame, built by the first scope that wants it
    LLRenderTarget* sPresentSource = nullptr;
    U32 sPresentWidth = 0;
    U32 sPresentHeight = 0;
    LLVertexBuffer* sPresentTriangle = nullptr;
    U32 sPresentSourceFrame = 0;
    // The steadied depth of the depth the present writes (PresentedDepthScope)
    LLRenderTarget* sPresentedDepthOwn = nullptr;  // one of sPresentedHistory's targets
    OverlayHistory sPresentedHistory;
    LLRenderTarget* sPresentedDepth = nullptr;
    U32 sPresentedDepthFrame = 0;
    bool sBeaconsPending = false;   // debug beacons were added since render_ui_3d last drew them

    // Draws after the present (PresentedDepthScope): the framebuffer's depth, kept while the
    // steadied depth stands in for it
    U32 sSavedDepth = 0;            // GL texture
    U32 sSavedDepthFormat = 0;
    S32 sSavedDepthWidth = 0;
    S32 sSavedDepthHeight = 0;

    LLStaticHashedString sJitterNDC("fs_jitter_ndc");
    LLStaticHashedString sViewport("fs_depth_viewport");

    // Allocated at size and cleared (a new target's contents are undefined, on AMD they can hold NaN)
    bool ensure_target(LLRenderTarget*& target, U32 width, U32 height)
    {
        return fsEnsureTarget(target, width, height, GL_RGBA16F, true) != FSTargetResult::Reused;
    }

    void delete_target(LLRenderTarget*& target)
    {
        fsDeleteTarget(target);
    }

    void release_overlay_history(OverlayHistory& hist, LLRenderTarget*& target)
    {
        delete_target(hist.mTargets[0]);
        delete_target(hist.mTargets[1]);
        hist = OverlayHistory();
        target = nullptr;
    }

    // The steadied depth for the draws after the present, at width x height, from the jittered scene depth: see
    // fsJitterOverlayDepthF.glsl. False when it can't be built (they then test against the depth the present wrote).
    // target: set to the one of hist's two built into.
    bool build_overlay_depth(LLRenderTarget*& target, OverlayHistory& hist, LLRenderTarget& depth_source, U32 width, U32 height,
                             LLVertexBuffer* screen_triangle)
    {
        if (!gFSJitterOverlayDepthProgram.isComplete() || !screen_triangle || !depth_source.getDepth() || !width || !height)
        {
            return false;
        }
        // Built again in the same frame: into the same one, last frame's is still the other
        const FSFrameData& fd = FSFrameData::get();
        const U32 out_index = (hist.mTargets[hist.mIndex] && hist.mFrames[hist.mIndex] == fd.mFrame) ? hist.mIndex : 1 - hist.mIndex;
        LLRenderTarget*& out = hist.mTargets[out_index];
        if (!out)
        {
            out = new LLRenderTarget();
        }
        target = out;
        // allocate() keeps the target when its size and depth format (reverse-Z) still match
        const U32 old_depth = target->getDepth();
        if (!target->allocate(width, height, GL_RG32F, true) || !target->getDepth() || !target->getNumTextures())
        {
            target->release();
            target = nullptr;
            return false;
        }
        hist.mIndex = out_index;
        hist.mFrames[out_index] = fd.mFrame;

        LL_PROFILE_GPU_ZONE("jitter overlay depth");
        LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_ALWAYS);
        LLGLDisable blend(GL_BLEND);
        LLGLDisable cull(GL_CULL_FACE);
        target->bindTarget();
        if (target->getDepth() != old_depth)
        {
            // a new target's contents are undefined until written (every pixel is, below)
            target->clear(GL_DEPTH_BUFFER_BIT);
        }
        LLGLSLShader& shader = gFSJitterOverlayDepthProgram;
        shader.bind();
        shader.bindTexture(LLShaderMgr::DEFERRED_DEPTH, &depth_source, true);
        shader.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (F32)width, (F32)height);
        shader.uniform2f(sJitterNDC, sJitterX, sJitterY);

        // The history: last frame's, while the camera holds still (an edge's depth then flips only with the jitter).
        // The two windows run over twice the jitter's period, each restarting a period after the other.
        static LLStaticHashedString sOverlayHist("fs_overlay_hist");
        static LLStaticHashedString sOverlayUseHist("fs_overlay_use_hist");
        static LLStaticHashedString sOverlayPhase("fs_overlay_phase");
        static LLStaticHashedString sOverlayPeriod("fs_overlay_period");
        static LLStaticHashedString sOverlayMotion("fs_overlay_motion");
        static LLStaticHashedString sOverlayUseMotion("fs_overlay_use_motion");
        const U32 period = llclamp(FSFSR::jitterPhases(), 4U, 64U);
        const S32 max_units = llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS);
        const S32 hist_unit = shader.mActiveTextureChannels;
        const S32 motion_unit = hist_unit + 1;
        LLRenderTarget* prev = hist.mTargets[1 - out_index];
        const bool still = fd.mHistoryValid && fd.mHasPrevCamera && fd.mCamera.mView == fd.mPrevCamera.mView &&
                           fd.mCamera.mProj == fd.mPrevCamera.mProj;
        const bool use_hist = still && hist_unit >= 0 && motion_unit < max_units && prev && prev->isComplete() &&
                              prev->getNumTextures() && hist.mFrames[1 - out_index] + 1 == fd.mFrame &&
                              prev->getWidth() == width && prev->getHeight() == height;
        hist.mPhase = use_hist ? (hist.mPhase + 1) % (2 * period) : 0;
        LLRenderTarget* motion = FSMotionVectors::current();
        const bool use_motion = use_hist && motion && FSMotionVectors::matrices().mValid;
        if (use_hist)
        {
            LLTexUnit* tex_unit = gGL.getTexUnit(hist_unit);
            tex_unit->bind(prev);
            tex_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT);
            tex_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
            shader.uniform1i(sOverlayHist, hist_unit);
            shader.uniform1i(sOverlayMotion, hist_unit);    // a 2D texture all the same; unread without motion
            if (use_motion)
            {
                LLTexUnit* motion_tex = gGL.getTexUnit(motion_unit);
                motion_tex->bind(motion);
                motion_tex->setTextureFilteringOption(LLTexUnit::TFO_POINT);
                motion_tex->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
                shader.uniform1i(sOverlayMotion, motion_unit);
            }
        }
        shader.uniform1i(sOverlayUseHist, use_hist ? 1 : 0);
        shader.uniform1i(sOverlayUseMotion, use_motion ? 1 : 0);
        shader.uniform1i(sOverlayPhase, (S32)hist.mPhase);
        shader.uniform1i(sOverlayPeriod, (S32)period);
        fsDrawScreenTriangle(screen_triangle);
        if (use_motion)
        {
            gGL.getTexUnit(motion_unit)->unbind(LLTexUnit::TT_TEXTURE);
        }
        if (use_hist)
        {
            gGL.getTexUnit(hist_unit)->unbind(LLTexUnit::TT_TEXTURE);
        }
        gGL.getTexUnit(0)->activate();
        shader.unbind();
        target->flush();
        return true;
    }

    // This frame's steadied depth of the depth the present writes, built once
    bool prepare_presented_depth(LLRenderTarget& present_depth, U32 width, U32 height, LLVertexBuffer* screen_triangle)
    {
        if (!sFrameActive || !build_overlay_depth(sPresentedDepthOwn, sPresentedHistory, present_depth, width, height, screen_triangle))
        {
            return false;
        }
        sPresentedDepth = sPresentedDepthOwn;
        sPresentedDepthFrame = LLFrameTimer::getFrameCount();
        return true;
    }

    // The bound framebuffer's colour writes off (the depth passes below write depth only) or back on.
    // Draw buffers rather than the colour mask: LLRender's cached mask can't be read back.
    void set_color_writes(bool on)
    {
        LLRenderTarget* target = LLRenderTarget::getCurrentBoundTarget();
        if (!on)
        {
            glDrawBuffer(GL_NONE);
        }
        else if (!target)
        {
            glDrawBuffer(GL_BACK);  // as LLRenderTarget::flush leaves the default framebuffer
        }
        else
        {
            const GLenum buffers[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
            const U32 count = target->getNumTextures();
            if (count)
            {
                glDrawBuffers((GLsizei)llmin(count, (U32)4), buffers);
            }
            else
            {
                glDrawBuffer(GL_NONE);
            }
        }
    }

    // Writes depth_tex (stretched over gGLViewport, nearest texel) into the bound framebuffer's
    // depth with depth_func. Colour is left alone; the texture unit, shader and states are restored.
    void write_depth(U32 depth_tex, GLenum depth_func)
    {
        LLVertexBuffer* triangle = gPipeline.mScreenTriangleVB;
        LLGLSLShader& shader = gFSJitterDepthCopyProgram;
        LLGLSLShader* prev_shader = LLGLSLShader::sCurBoundShaderPtr;

        gGL.flush();
        LLGLDepthTest depth(GL_TRUE, GL_TRUE, depth_func);
        LLGLDisable cull(GL_CULL_FACE);
        LLGLDisable blend(GL_BLEND);
        glViewport(gGLViewport[0], gGLViewport[1], gGLViewport[2], gGLViewport[3]);
        set_color_writes(false);

        shader.bind();
        const S32 channel = shader.getTextureChannel(LLShaderMgr::DEFERRED_DEPTH);
        LLTexUnit* unit = channel >= 0 ? gGL.getTexUnit(channel) : nullptr;
        const U32 prev_tex = unit ? unit->getCurrTexture() : 0;
        const LLTexUnit::eTextureType prev_type = unit ? unit->getCurrType() : LLTexUnit::TT_NONE;
        if (unit)
        {
            unit->bindManual(LLTexUnit::TT_TEXTURE, depth_tex);
        }
        shader.uniform4f(sViewport, (F32)gGLViewport[0], (F32)gGLViewport[1], (F32)gGLViewport[2], (F32)gGLViewport[3]);
        fsDrawScreenTriangle(triangle);
        if (unit)
        {
            if (prev_tex && prev_type != LLTexUnit::TT_NONE)
            {
                unit->bindManual(prev_type, prev_tex);
            }
            else
            {
                unit->unbind(LLTexUnit::TT_TEXTURE);
            }
        }
        shader.unbind();
        if (prev_shader)
        {
            prev_shader->bind();
        }
        set_color_writes(true);
        LLVertexBuffer::unbind();
    }

}

namespace FSJitter
{
    void beginFrame(const LLRenderTarget& screen)
    {
        if (!FSFSR::jitterWanted())
        {
            // released by the settings, not this frame's state: a snapshot or suspended frame under FSR has no jitter
            // either, and the next frame would only make the pre-alpha copy again for FSR's reactive mask
            if ((sFrameActive || sPreAlpha) && !FSFSR::wanted())
            {
                release();
            }
            sFrameActive = false;
            return;
        }
        // the pre-alpha copy only while FSR's reactive mask reads it
        if (!FSFSR::reactiveWanted())
        {
            delete_target(sPreAlpha);
        }

        static LLCachedControl<bool> has_hdr(gSavedSettings, "RenderHDREnabled", true);
        const bool hdr = gGLManager.mGLVersion > 4.05f && has_hdr();    // as renderFinalize decides
        sFrameActive = hdr && LLPipeline::sRenderDeferred && !gSnapshot && !LLPipeline::isAvatarOnlyRender() &&
                       screen.getWidth() > 0 && screen.getHeight() > 0;
        if (!sFrameActive)
        {
            return;
        }

        // FSR's own sequence and phase count, in render pixels, then in NDC (2 / width per pixel: NDC spans 2 over
        // the width of the target the scene is drawn into)
        const F32 w = (F32)screen.getWidth();
        const F32 h = (F32)screen.getHeight();
        F32 px_x = 0.f;
        F32 px_y = 0.f;
        FSFSR::nextJitter(screen.getWidth(), px_x, px_y);
        sJitterX = px_x * 2.f / w;
        sJitterY = px_y * 2.f / h;
        // FSRenderJitterDebug: no jitter at all, to tell what the jitter causes from what it doesn't
        static LLCachedControl<bool> no_jitter(gSavedSettings, "FSRenderJitterDebug", false);
        if (no_jitter)
        {
            sJitterX = sJitterY = 0.f;
        }
        FSFrameData::setJitter(sJitterX, sJitterY);
        // the material shaders' texture LOD bias while the jitter is on
        FSTAAJitter::setLodBias(FSFSR::lodBias());
    }

    bool frameActive()
    {
        return sFrameActive;
    }

    JitterScope::JitterScope(bool main_view)
    : mOn(main_view && sFrameActive)
    {
        if (!mOn)
        {
            return;
        }
        FSFrameData::captureCamera(); // the camera as culling saw it, if the G-buffer didn't take it yet
        FSTAAJitter::set(sJitterX, sJitterY);
    }

    JitterScope::~JitterScope()
    {
        if (mOn)
        {
            FSTAAJitter::clear();
        }
    }

    void capturePreAlpha(LLRenderTarget& screen, bool main_view)
    {
        if (!main_view || !sFrameActive || !FSFSR::reactiveWanted())
        {
            return;
        }
        const U32 width = screen.getWidth();
        const U32 height = screen.getHeight();
        LL_PROFILE_GPU_ZONE("fsr pre alpha copy");
        screen.flush();
        ensure_target(sPreAlpha, width, height);
        if (sPreAlpha && sPreAlpha->isComplete())
        {
            sPreAlpha->copyContents(screen, 0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            sPreAlphaFrame = LLFrameTimer::getFrameCount();
        }
        screen.bindTarget();
    }

    LLRenderTarget* preAlphaThisFrame()
    {
        return (sPreAlpha && sPreAlpha->isComplete() && sPreAlphaFrame == LLFrameTimer::getFrameCount()) ? sPreAlpha : nullptr;
    }

    bool beginDeferOverlays(bool main_view, bool& dropped_stale)
    {
        dropped_stale = false;
        if (!main_view || !sFrameActive)
        {
            return false;
        }
        const U32 frame = LLFrameTimer::getFrameCount();
        // Held back in an earlier frame that never reached renderFinalize: what that frame
        // collected may refer to faces gone since
        dropped_stale = sOverlayFrame != 0 && sOverlayFrame != frame;
        sOverlayFrame = frame;
        sDebugAlphaFrame = 0;
        sDeferring = true;
        return true;
    }

    void endDeferOverlays()
    {
        sDeferring = false;
    }

    bool deferringOverlays()
    {
        return sDeferring;
    }

    void noteDebugAlphaDeferred()
    {
        if (sDeferring)
        {
            sDebugAlphaFrame = sOverlayFrame;
        }
    }

    bool takeDeferredOverlays(bool& debug_alpha)
    {
        const U32 frame = LLFrameTimer::getFrameCount();
        const bool pending = sOverlayFrame != 0 && sOverlayFrame == frame;
        debug_alpha = pending && sDebugAlphaFrame == frame;
        sOverlayFrame = 0;
        sDebugAlphaFrame = 0;
        return pending;
    }

    void setPresentedDepthSource(LLRenderTarget& present_depth, U32 width, U32 height, LLVertexBuffer* screen_triangle)
    {
        sPresentSource = &present_depth;
        sPresentWidth = width;
        sPresentHeight = height;
        sPresentTriangle = screen_triangle;
        sPresentSourceFrame = LLFrameTimer::getFrameCount();
    }

    void noteBeacon()
    {
        sBeaconsPending = true;
    }

    bool beaconsPending()
    {
        return sBeaconsPending;
    }

    void beaconsDrawn()
    {
        sBeaconsPending = false;
    }

    PresentedDepthScope::PresentedDepthScope(bool replace, bool wanted)
    : mOn(false)
    {
        if (!wanted)
        {
            return;
        }
        // built on first use this frame, from what renderFinalize recorded
        const U32 frame_now = LLFrameTimer::getFrameCount();
        if (sFrameActive && sPresentedDepthFrame != frame_now && sPresentSourceFrame == frame_now && sPresentSource)
        {
            // the caller's program (render_hud_elements binds the UI one first) back afterwards: the build binds its own
            // and leaves none bound, and the caller's next immediate mode draw flushed with no program (an assert)
            LLGLSLShader* prev_shader = LLGLSLShader::sCurBoundShaderPtr;
            gGL.flush();
            prepare_presented_depth(*sPresentSource, sPresentWidth, sPresentHeight, sPresentTriangle);
            glViewport(gGLViewport[0], gGLViewport[1], gGLViewport[2], gGLViewport[3]);
            gGL.getTexUnit(0)->activate();
            if (prev_shader)
            {
                prev_shader->bind();
            }
        }
        if (!sFrameActive || gSnapshot || LLPipeline::sRenderingHUDs || LLPipeline::sReflectionRender ||
            !sPresentedDepth || !sPresentedDepth->getDepth() || sPresentedDepthFrame != LLFrameTimer::getFrameCount() ||
            !gFSJitterDepthCopyProgram.isComplete() || !gPipeline.mScreenTriangleVB)
        {
            return;
        }
        const S32 width = gGLViewport[2];
        const S32 height = gGLViewport[3];
        if (width <= 0 || height <= 0)
        {
            return;
        }
        LL_PROFILE_GPU_ZONE("jitter presented overlay depth");

        // Keep the framebuffer's depth (the present's, and whatever was drawn into it since) in a
        // texture of its format: the default framebuffer's is 24 bit, a render target's the
        // pipeline's. A copy on the GPU, nothing is read back.
        const U32 format = LLRenderTarget::getCurrentBoundTarget() ? (U32)FSReverseZ::depthFormat() : (U32)GL_DEPTH_COMPONENT24;
        LLTexUnit* unit0 = gGL.getTexUnit(0);
        const U32 prev_tex = unit0->getCurrTexture();
        const LLTexUnit::eTextureType prev_type = unit0->getCurrType();
        if (!sSavedDepth)
        {
            LLImageGL::generateTextures(1, &sSavedDepth, GL_TEXTURE_2D);
        }
        unit0->bindManual(LLTexUnit::TT_TEXTURE, sSavedDepth);
        if (sSavedDepthFormat != format || sSavedDepthWidth != width || sSavedDepthHeight != height)
        {
            glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_DEPTH_COMPONENT,
                         format == GL_DEPTH_COMPONENT32F ? GL_FLOAT : GL_UNSIGNED_INT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
            sSavedDepthFormat = format;
            sSavedDepthWidth = width;
            sSavedDepthHeight = height;
        }
        gGL.flush();
        // every texel is written here before it is read
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, gGLViewport[0], gGLViewport[1], width, height);
        if (prev_tex && prev_type != LLTexUnit::TT_NONE)
        {
            unit0->bindManual(prev_type, prev_tex);
        }
        else
        {
            unit0->unbind(LLTexUnit::TT_TEXTURE);
        }

        // With replace, the steadied depth in place of the present's, which is the jittered scene's: written only
        // where nearer, the jittered depth stayed wherever it was nearer than the steadied one, so the parcel lines
        // and outlines still tested against it and flickered with the jitter.
        write_depth(sPresentedDepth->getDepth(), replace ? GL_ALWAYS : GL_LEQUAL);
        mOn = true;
    }

    PresentedDepthScope::~PresentedDepthScope()
    {
        if (mOn)
        {
            // the framebuffer's own depth back, exactly
            write_depth(sSavedDepth, GL_ALWAYS);
        }
    }

    void release()
    {
        if (sSavedDepth)
        {
            LLImageGL::deleteTextures(1, &sSavedDepth);
            sSavedDepth = 0;
            sSavedDepthFormat = 0;
            sSavedDepthWidth = 0;
            sSavedDepthHeight = 0;
        }
        delete_target(sPreAlpha);
        release_overlay_history(sPresentedHistory, sPresentedDepthOwn);
        sPresentedDepth = nullptr;
        sPreAlphaFrame = 0;
    }
}
