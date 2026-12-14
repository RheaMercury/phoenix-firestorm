/**
 * @file fssnowpass.cpp
 * @brief Weather: the lying snow's cover, worked out once per pixel before the lighting
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#include "fsrender/lighting/fssnowpass.h"

#include "fsrender/avatars/fsavatarocclusion.h"
#include "fsrender/core/fsshaderprograms.h"
#include "fsrender/core/pipeline_internal.h"
#include "fsweather.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llshadermgr.h"
#include "llvertexbuffer.h"
#include "pipeline.h"

FSSnowPass::Slot* FSSnowPass::slotFor(const LLRenderTarget& gbuffer)
{
    const U32 w = gbuffer.getWidth();
    const U32 h = gbuffer.getHeight();
    const U32 norm_format = gbuffer.getFSInternalFormat(2);
    Slot* slot = nullptr;
    for (Slot& s : mSlots)
    {
        if (s.mKey == &gbuffer)
        {
            slot = &s;
            break;
        }
    }
    if (!slot)
    {
        for (Slot& s : mSlots)
        {
            if (!s.mKey)
            {
                slot = &s;
                break;
            }
        }
    }
    if (!slot)
    {
        return nullptr; // a fourth G-buffer: none is drawn into in one frame today
    }
    if (slot->mKey == &gbuffer && slot->mCovered.isComplete() && slot->mCovered.getWidth() == w
        && slot->mCovered.getHeight() == h && slot->mCovered.getFSInternalFormat(2) == norm_format)
    {
        return slot;
    }

    slot->mCovered.release();
    slot->mLayerN.release();
    slot->mKey = &gbuffer;
    mAllocated = true;
    // Albedo and specular in half floats: the covered values land between the G-buffer's 8 bit steps (and a legacy
    // pixel's sRGB), where the light passes used to have them unrounded
    bool ok = slot->mCovered.allocate(w, h, GL_RGBA16F) && slot->mCovered.addColorAttachment(GL_RGBA16F)
              && slot->mCovered.addColorAttachment(norm_format) && slot->mCovered.addColorAttachment(GL_RGBA16F)
              && slot->mLayerN.allocate(w, h, GL_RGBA16F);
    if (ok)
    {
        // LLRenderTarget holds four colour attachments: the fifth is put on its framebuffer by hand
        slot->mCovered.bindTarget();
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT4, GL_TEXTURE_2D, slot->mLayerN.getTexture(0), 0);
        const GLenum buffers[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                   GL_COLOR_ATTACHMENT3, GL_COLOR_ATTACHMENT4 };
        glDrawBuffers(5, buffers);
        ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        slot->mCovered.flush();
    }
    if (!ok)
    {
        LL_WARNS("FSWeather") << "Could not allocate the lying snow's " << w << "x" << h
                              << " cover targets: no lying snow until the view's size changes" << LL_ENDL;
        release();
        mFailed = true;
        mFailedWidth = w;
        mFailedHeight = h;
        return nullptr;
    }
    return slot;
}

void FSSnowPass::render(LLVertexBuffer* screen_tri)
{
    mActive = nullptr;
    const FSWeather& weather = FSWeather::instance();
    if (!weather.snowLying() || !weather.lyingSnow())
    {
        if (mAllocated || mFailed)
        {
            release();
        }
        return;
    }
    LLGLSLShader& program = gFSSnowPassProgram;
    if (!program.isComplete() || !screen_tri || !gPipeline.mRT)
    {
        return;
    }
    const LLRenderTarget& gbuffer = gPipeline.mRT->deferredScreen;
    if (mFailed && gbuffer.getWidth() == mFailedWidth && gbuffer.getHeight() == mFailedHeight)
    {
        return; // failed at this size: tried again when it changes
    }
    mFailed = false;
    Slot* slot = slotFor(gbuffer);
    if (!slot)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("snow cover");

    gGL.flush();
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable scissor(GL_SCISSOR_TEST);
    gGL.setColorMask(true, true);

    gPipeline.bindDeferredShader(program);
    // the maps, the inverse view, deep snow and the cheap cover in probe faces, as the sun and light passes took them
    const bool snow = fs_bind_rain_ground(program, -1, fs_snow_has_units(program, -1, 3), fs_snow_has_units(program, -1, 4));
    FSAvatarOcclusion::bind(program); // the capsules the sun pass keeps the snow off
    if (snow)
    {
        slot->mCovered.bindTarget();
        static const GLenum buffers[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                          GL_COLOR_ATTACHMENT3, GL_COLOR_ATTACHMENT4 };
        glDrawBuffers(5, buffers);
        screen_tri->setBuffer();
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        slot->mCovered.flush();
        mActive = slot;
    }
    gPipeline.unbindDeferredShader(program);
}

namespace
{
// the sun pass's layer samplers (fsSnowCoverF.glsl fs_snow_mix), built on first use
const LLStaticHashedString& layer_name()
{
    static LLStaticHashedString s("fs_snow_pass_c");
    return s;
}
const LLStaticHashedString& layer_n_name()
{
    static LLStaticHashedString s("fs_snow_pass_n");
    return s;
}
}

bool FSSnowPass::bindLayer(LLGLSLShader& shader, S32 unit)
{
    if (!mActive)
    {
        return false;
    }
    mActive->mCovered.bindTexture(3, unit, LLTexUnit::TFO_POINT);
    mActive->mLayerN.bindTexture(0, unit + 1, LLTexUnit::TFO_POINT);
    shader.uniform1i(layer_name(), unit);
    shader.uniform1i(layer_n_name(), unit + 1);
    gGL.getTexUnit(0)->activate();
    return true;
}

void FSSnowPass::unbindLayer(LLGLSLShader& shader, S32 unit)
{
    shader.uniform1i(layer_name(), unit);
    shader.uniform1i(layer_n_name(), unit);
}

void FSSnowPass::bindLight(LLGLSLShader& shader)
{
    if (!mActive)
    {
        return;
    }
    static const S32 samplers[3] = { LLShaderMgr::DEFERRED_DIFFUSE, LLShaderMgr::DEFERRED_SPECULAR, LLShaderMgr::NORMAL_MAP };
    for (S32 i = 0; i < 3; ++i)
    {
        const S32 channel = shader.getTextureChannel(samplers[i]);
        if (channel < 0)
        {
            continue;
        }
        mActive->mCovered.bindTexture(i, channel, LLTexUnit::TFO_POINT);
        gGL.getTexUnit(channel)->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        bool known = false;
        for (size_t u = 0; u + 1 < mLightUnits.size(); u += 2)
        {
            known = known || mLightUnits[u] == channel;
        }
        if (!known)
        {
            mLightUnits.push_back(channel);
            mLightUnits.push_back(i);
        }
    }
    gGL.getTexUnit(0)->activate();
}

void FSSnowPass::endLighting()
{
    if (!mLightUnits.empty() && gPipeline.mRT)
    {
        LLRenderTarget& gbuffer = gPipeline.mRT->deferredScreen;
        for (size_t i = 0; i + 1 < mLightUnits.size(); i += 2)
        {
            gbuffer.bindTexture(mLightUnits[i + 1], mLightUnits[i], LLTexUnit::TFO_POINT);
            gGL.getTexUnit(mLightUnits[i])->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        }
        gGL.getTexUnit(0)->activate();
    }
    mLightUnits.clear();
    mActive = nullptr;
}

void FSSnowPass::release()
{
    for (Slot& s : mSlots)
    {
        s.mCovered.release();
        s.mLayerN.release();
        s.mKey = nullptr;
    }
    mActive = nullptr;
    mLightUnits.clear();
    mAllocated = false;
    mFailed = false;
    mFailedWidth = 0;
    mFailedHeight = 0;
}
