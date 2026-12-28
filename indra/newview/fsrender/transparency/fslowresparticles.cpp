/**
 * @file fslowresparticles.cpp
 * @brief Off-screen low resolution particles (FSRenderLowResParticles)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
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

#include "fsrender/transparency/fslowresparticles.h"
#include "fsrender/core/fsdrawutil.h" // render-architecture: fsDrawScreenTriangle

#include "fsreversez.h"
#include "fsrender/transparency/fssoftparticles.h"

#include "lldrawable.h"
#include "llenvironment.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llspatialpartition.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "pipeline.h"

#include <algorithm>
#include <vector>

extern bool gCubeSnapshot;
extern bool gUseWireframe;

namespace
{
    LLGLSLShader sDepthProgram;     // the layer's furthest depth per block, and its clears
    LLGLSLShader sMaskProgram;      // the edge pixels' scene depth into the mask
    LLGLSLShader sCompositeProgram; // the layer upsampled over the screen

    // Low resolution: 0 RGBA16F rgb colour, a transmittance; 1 RGBA16F a glow; 2 R32F the block's
    // furthest depth (what the depth attachment holds, for sampling); depth attachment for the test
    LLRenderTarget sLayer;
    // Full resolution depth only; the screen's colour texture is attached to it for the edge pass
    LLRenderTarget sEdge;

    bool sActive = false;           // beginPool accepted this pool pass
    bool sGlowDrawn = false;        // the layer pass drew into the glow attachment
    S32 sDivisor = 2;
    std::vector<LLGLSLShader*> sLayerPrograms; // their screen_res is the layer's until endLayer

    const LLStaticHashedString& divisor_name()
    {
        static LLStaticHashedString name("fs_lrp_divisor");
        return name;
    }

    // A particle group of the main view's alpha on this side of the water, as renderAlpha selects them
    bool any_particles(bool above_water)
    {
        const F32 water_height = LLEnvironment::instance().getWaterHeight();
        for (LLCullResult::sg_iterator i = gPipeline.beginAlphaGroups(); i != gPipeline.endAlphaGroups(); ++i)
        {
            LLSpatialGroup* group = *i;
            if (!group || group->isDead() || !group->getSpatialPartition()->mRenderByGroup ||
                group->getSpatialPartition()->mPartitionType != LLViewerRegion::PARTITION_PARTICLE)
            {
                continue;
            }
            LLSpatialBridge* bridge = group->getSpatialPartition()->asBridge();
            const LLVector4a* ext = bridge ? bridge->getSpatialExtents() : group->getExtents();
            if (above_water ? !(ext[1].getF32ptr()[2] < water_height) : !(ext[0].getF32ptr()[2] > water_height))
            {
                return true;
            }
        }
        return false;
    }

    // The textures and uniforms of the mask and composite programs (bound)
    void bind_upsample_inputs(LLGLSLShader& shader)
    {
        static LLStaticHashedString s_params("fs_lrp_params");
        shader.bindTexture(LLShaderMgr::DEFERRED_DEPTH, &gPipeline.mRT->deferredScreen, true, LLTexUnit::TFO_POINT);
        shader.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, &sLayer, false, LLTexUnit::TFO_POINT, 0);
        shader.bindTexture(LLShaderMgr::DEFERRED_EMISSIVE, &sLayer, false, LLTexUnit::TFO_POINT, 1);
        shader.bindTexture(LLShaderMgr::DEFERRED_SPECULAR, &sLayer, false, LLTexUnit::TFO_POINT, 2);
        shader.uniform1i(divisor_name(), sDivisor);
        // [2][2] and [3][2] of the projection the depth was drawn with turn window depth into distance
        // (as fssoftparticles.cpp). A block's furthest depth matches a pixel when within 2 % of its
        // distance per step of the divisor, plus 5 cm: a slope across a block stays matched.
        const glm::mat4 proj = FSReverseZ::depthProjection(get_current_projection());
        shader.uniform4f(s_params, proj[2][2], proj[3][2], 0.02f * (F32)sDivisor, 0.05f);
    }

    void draw_screen_triangle()
    {
        fsDrawScreenTriangle(gPipeline.mScreenTriangleVB);
    }
}

void FSLowResParticles::loadShaders(bool success, S32 shader_level)
{
    unloadShaders();
    if (!success || shader_level <= 0)
    {
        return;
    }

    struct Entry
    {
        LLGLSLShader* mShader;
        const char* mName;
        const char* mFile;
        bool mMask;
    };
    const Entry entries[] =
    {
        { &sDepthProgram,     "FS Low Res Particles Depth",     "deferred/fsLowResParticlesDepthF.glsl", false },
        { &sMaskProgram,      "FS Low Res Particles Mask",      "deferred/fsLowResParticlesF.glsl",      true },
        { &sCompositeProgram, "FS Low Res Particles Composite", "deferred/fsLowResParticlesF.glsl",      false },
    };
    for (const Entry& entry : entries)
    {
        LLGLSLShader& shader = *entry.mShader;
        shader.mName = entry.mName;
        shader.mShaderFiles.clear();
        shader.clearPermutations();
        shader.mShaderFiles.push_back(std::make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        shader.mShaderFiles.push_back(std::make_pair(entry.mFile, GL_FRAGMENT_SHADER));
        if (entry.mMask)
        {
            shader.addPermutation("FS_LRP_MASK", "1");
        }
        shader.mShaderLevel = shader_level;
        if (!shader.createShader())
        {
            LL_WARNS("ShaderLoading") << entry.mName << " failed to build, particles stay at full resolution" << LL_ENDL;
            unloadShaders();
            return;
        }
    }
}

void FSLowResParticles::unloadShaders()
{
    sDepthProgram.unload();
    sMaskProgram.unload();
    sCompositeProgram.unload();
}

void FSLowResParticles::releaseTargets()
{
    if (!sLayer.isBoundInStack())
    {
        sLayer.release();
    }
    if (!sEdge.isBoundInStack())
    {
        sEdge.release();
    }
}

bool FSLowResParticles::layerDraw(U32 src, U32 dst)
{
    switch (src)
    {
        case LLRender::BF_ONE:
        case LLRender::BF_ZERO:
        case LLRender::BF_SOURCE_COLOR:
        case LLRender::BF_ONE_MINUS_SOURCE_COLOR:
        case LLRender::BF_SOURCE_ALPHA:
        case LLRender::BF_ONE_MINUS_SOURCE_ALPHA:
            break;
        default:
            return false; // reads the destination (or undefined)
    }
    // the destination factor is applied to the layer's transmittance too, so one number for all channels
    return dst == LLRender::BF_ONE || dst == LLRender::BF_ZERO || dst == LLRender::BF_SOURCE_ALPHA ||
           dst == LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
}

bool FSLowResParticles::beginPool(bool above_water)
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSRenderLowResParticles", false);
    static LLCachedControl<U32> divisor(gSavedSettings, "FSRenderLowResParticlesDivisor", 2);

    sActive = false;
    if (!enabled)
    {
        if (sLayer.isComplete() || sEdge.isComplete())
        {
            releaseTargets();
        }
        return false;
    }

    LLPipeline& pipe = gPipeline;
    if (!sDepthProgram.isComplete() || !sMaskProgram.isComplete() || !sCompositeProgram.isComplete() ||
        pipe.mRT != &pipe.mMainRT || gCubeSnapshot || gUseWireframe || LLPipeline::sRenderingHUDs ||
        LLPipeline::sImpostorRender || LLPipeline::sImpostorRenderAlphaDepthPass || LLPipeline::sReflectionRender ||
        LLPipeline::sShadowRender || LLPipeline::isAvatarOnlyRender() || !LLPipeline::sRenderParticles ||
        LLRenderTarget::getCurrentBoundTarget() != &pipe.mRT->screen || !pipe.mRT->deferredScreen.getDepth() ||
        pipe.mScreenTriangleVB.isNull())
    {
        return false;
    }

    if (!any_particles(above_water))
    {
        return false;
    }

    sDivisor = (U32)divisor >= 4U ? 4 : 2;
    const U32 div = (U32)sDivisor;
    const U32 width = pipe.mRT->screen.getWidth();
    const U32 height = pipe.mRT->screen.getHeight();
    const U32 low_width = llmax((width + div - 1U) / div, 1U);
    const U32 low_height = llmax((height + div - 1U) / div, 1U);

    if (!sLayer.isComplete() || sLayer.getWidth() != low_width || sLayer.getHeight() != low_height)
    {
        sLayer.release();
        if (!sLayer.allocate(low_width, low_height, GL_RGBA16F, true) || !sLayer.addColorAttachment(GL_RGBA16F) ||
            !sLayer.addColorAttachment(GL_R32F))
        {
            LL_WARNS_ONCE("Rendering") << "FSRenderLowResParticles: could not allocate the low resolution target, particles stay at full resolution" << LL_ENDL;
            sLayer.release();
            return false;
        }
    }
    if (!sEdge.isComplete() || sEdge.getWidth() != width || sEdge.getHeight() != height)
    {
        sEdge.release();
        if (!sEdge.allocate(width, height, 0, true))
        {
            LL_WARNS_ONCE("Rendering") << "FSRenderLowResParticles: could not allocate the edge mask, particles stay at full resolution" << LL_ENDL;
            sEdge.release();
            return false;
        }
    }

    sActive = true;
    return true;
}

bool FSLowResParticles::beginLayer()
{
    if (!sActive || !sLayer.isComplete() || !sDepthProgram.isComplete())
    {
        return false;
    }

    sLayer.bindTarget(); // every attachment: the program below writes the clears and the depth
    {
        LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_ALWAYS);
        LLGLDisable blend(GL_BLEND);
        LLGLDisable cull(GL_CULL_FACE);
        gGL.setColorMask(true, true);
        sDepthProgram.bind();
        sDepthProgram.bindTexture(LLShaderMgr::DEFERRED_DEPTH, &gPipeline.mRT->deferredScreen, true, LLTexUnit::TFO_POINT);
        sDepthProgram.uniform1i(divisor_name(), sDivisor);
        draw_screen_triangle();
        sDepthProgram.unbind();
    }

    // the particles' colour into attachment 0 only, until glowTarget switches
    static const GLenum colour_only[] = { GL_COLOR_ATTACHMENT0 };
    glDrawBuffers(1, colour_only);

    // the soft particle fade reads the block's depth, in the layer's pixels
    FSSoftParticles::setDepthOverride(sLayer.getTexture(2));
    sGlowDrawn = false;
    sLayerPrograms.clear();
    return true;
}

void FSLowResParticles::noteProgram(LLGLSLShader& shader)
{
    if (std::find(sLayerPrograms.begin(), sLayerPrograms.end(), &shader) == sLayerPrograms.end())
    {
        sLayerPrograms.push_back(&shader);
    }
    // the alpha programs turn gl_FragCoord into a screen position with it (shadow jitter, SSR)
    shader.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (F32)sLayer.getWidth(), (F32)sLayer.getHeight());
}

void FSLowResParticles::glowTarget(bool glow)
{
    gGL.flush();
    const GLenum buffer = glow ? GL_COLOR_ATTACHMENT1 : GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &buffer);
    sGlowDrawn = sGlowDrawn || glow;
}

void FSLowResParticles::endLayer()
{
    FSSoftParticles::setDepthOverride(0);
    sLayer.flush(); // back to the screen

    // screen_res back to what bindDeferredShader gives them
    const F32 width = (F32)gPipeline.mRT->deferredScreen.getWidth();
    const F32 height = (F32)gPipeline.mRT->deferredScreen.getHeight();
    for (LLGLSLShader* shader : sLayerPrograms)
    {
        if (shader && shader->isComplete())
        {
            shader->bind();
            shader->uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, width, height);
        }
    }
    sLayerPrograms.clear();
    LLGLSLShader::unbind();
}

bool FSLowResParticles::beginEdge()
{
    LLRenderTarget& screen = gPipeline.mRT->screen;
    if (!sActive || !sLayer.isComplete() || !sEdge.isComplete() || !sMaskProgram.isComplete() || !sCompositeProgram.isComplete() ||
        sEdge.getWidth() != screen.getWidth() || sEdge.getHeight() != screen.getHeight() || screen.getNumTextures() == 0 ||
        LLRenderTarget::getCurrentBoundTarget() != &screen)
    {
        return false;
    }

    // The screen's colour with the mask's depth. The scene depth is not attached here, so the passes
    // below sample it freely.
    sEdge.bindTarget();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, screen.getTexture(0), 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    // Checked once per set of attachments, not every frame: with the render thread on, the check waited for it
    // to replay everything queued so far, mid-frame. The attachments are the screen's colour and the edge
    // target's depth at this size; a reallocation of either gives new texture names.
    static U32 s_checked_colour = 0;
    static U32 s_checked_depth = 0;
    static U32 s_checked_width = 0;
    static U32 s_checked_height = 0;
    const bool checked = s_checked_colour == screen.getTexture(0) && s_checked_depth == sEdge.getDepth() &&
                         s_checked_width == sEdge.getWidth() && s_checked_height == sEdge.getHeight();
    if (!checked && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
    {
        s_checked_colour = screen.getTexture(0);
        s_checked_depth = sEdge.getDepth();
        s_checked_width = sEdge.getWidth();
        s_checked_height = sEdge.getHeight();
    }
    else if (!checked)
    {
        LL_WARNS_ONCE("Rendering") << "FSRenderLowResParticles: the edge target is incomplete, particles stay at full resolution" << LL_ENDL;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glDrawBuffer(GL_NONE);
        sEdge.flush();
        return false;
    }

    LLGLDisable cull(GL_CULL_FACE);

    // The mask: the near plane everywhere (every particle fragment fails the depth test there), the
    // scene depth on the edge pixels that have particles near
    {
        LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_ALWAYS);
        LLGLDisable blend(GL_BLEND);
        const GLfloat near_depth = FSReverseZ::active() ? 1.f : 0.f;
        glClearBufferfv(GL_DEPTH, 0, &near_depth);
        gGL.setColorMask(false, false);
        sMaskProgram.bind();
        bind_upsample_inputs(sMaskProgram);
        draw_screen_triangle();
        sMaskProgram.unbind();
        gGL.setColorMask(true, true);
    }

    // The composite everywhere else: scene * transmittance + colour, the glow in alpha dimmed by the
    // same transmittance, then the layer's glow added
    {
        static LLStaticHashedString s_glow("fs_lrp_glow");
        LLGLDepthTest depth(GL_FALSE, GL_FALSE);
        LLGLEnable blend(GL_BLEND);
        gGL.setColorMask(true, true);
        sCompositeProgram.bind();
        bind_upsample_inputs(sCompositeProgram);
        gGL.blendFunc(LLRender::BF_ONE, LLRender::BF_SOURCE_ALPHA, LLRender::BF_ZERO, LLRender::BF_SOURCE_ALPHA);
        sCompositeProgram.uniform1i(s_glow, 0);
        draw_screen_triangle();
        if (sGlowDrawn)
        {
            gGL.blendFunc(LLRender::BF_ZERO, LLRender::BF_ONE, LLRender::BF_ONE, LLRender::BF_ONE);
            sCompositeProgram.uniform1i(s_glow, 1);
            draw_screen_triangle();
        }
        sCompositeProgram.unbind();
        gGL.setSceneBlendType(LLRender::BT_ALPHA);
    }
    return true;
}

void FSLowResParticles::endEdge()
{
    gGL.flush();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glDrawBuffer(GL_NONE);
    sEdge.flush(); // back to the screen
}
