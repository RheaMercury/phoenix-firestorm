/**
 * @file fsalphaambient.cpp
 * @brief FSPerfAlphaAmbientGrid: the probes' ambient light for matte blended surfaces, from a grid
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

// See fsalphaambient.h for the idea and fsAlphaAmbientC.glsl for the grid's layout.
//
// GPU data: one RGBA16F 3D texture of columns x rows x (7 blocks of slices), 8.3 MB, linear, written as image unit 0
// during the dispatch and read on texture unit 57, one of the raw units listed in fsaerialperspective.cpp.
//
// The size: from 0.5 to 128 m in 64 slices each is 9% deeper than the one before; in made-up scenes the light is then
// within 0.2% of the walk's on half the pixels where no hand placed probe reaches, and within 1 to 8% on 99% of them
// all. More columns gained nothing. The far end matters: trees and glass past FSRenderAlphaHybridOITDistance (32 m)
// cost more in a busy place than what is near.

#include "llviewerprecompiledheaders.h"

#include "fsrender/core/pipeline_internal.h"

#include "fsrender/transparency/fsalphaambient.h"

#include "fsrender/core/fsframedata.h"
#include "fsrender/core/fsgpu.h"
#include "fsrender/core/fsrenderlifecycle.h"
#include "fsrender/core/fsshaderutil.h"
#include "fsrender/environment/fsfoginterior.h"
#include "fsrender/lighting/fsprobeblend.h"

#include "fsglstream.h"

#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llviewercontrol.h"
#include "pipeline.h"

#include "glm/gtc/type_ptr.hpp"

#include <cmath>

namespace
{
    constexpr GLuint UNIT_VOLUME = 57;      // fsAlphaAmbientF.glsl layout binding
    constexpr GLuint UNIT_SH = 47;          // fsAlphaAmbientC.glsl layout binding, during the dispatch only
    constexpr GLuint UNIT_ROOFS = 48;       // the interior mask's map, where fsfoginterior.cpp binds it
    constexpr U32 COLUMNS = 64;
    constexpr U32 ROWS = 36;
    constexpr U32 SLICES = 64;
    constexpr U32 BLOCKS = 7;
    constexpr F32 NEAR_DEPTH = 0.5f;
    constexpr F32 FAR_DEPTH = 128.f;

    struct Program
    {
        GLuint mProgram = 0;
        GLint mSize = -1;
        GLint mProj = -1;
        GLint mDepth = -1;
        GLint mEnvMat = -1;
        GLint mProbe = -1;
        GLint mInterior = -1;
        GLint mInteriorMat = -1;
        GLint mInteriorWin = -1;
    };
    Program sProgram;
    bool sTried = false;            // built, or failed, since the last shader load
    bool sAllocFailed = false;
    FSGPUTexture sVolume;
    U32 sBuiltFrame = U32_MAX;
    const void* sBuiltFor = nullptr;    // the render target pack of its view: a preview in the same frame has its own
    F32 sProj[4] = { 1.f, 1.f, 0.f, 0.f };

    // Binds name on a unit LLRender doesn't track, leaving its own active unit as it was
    void bind_untracked(GLuint unit, GLenum target, GLuint name)
    {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(target, name);
        glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
    }

    void release_volume()
    {
        if (sVolume.isAllocated())
        {
            bind_untracked(UNIT_VOLUME, GL_TEXTURE_3D, 0);
            sVolume.release();
        }
        sBuiltFrame = U32_MAX;
    }

    void delete_program()
    {
        if (sProgram.mProgram)
        {
            glDeleteProgram(sProgram.mProgram);
        }
        sProgram = Program();
        sTried = false;
        sBuiltFrame = U32_MAX;
    }

    // The whole source, empty when the file can't be read
    std::string program_source()
    {
        const std::string body = FSShaderUtil::readShaderFile("deferred", "fsAlphaAmbientC.glsl", "FSPerfAlphaAmbientGrid");
        if (body.empty())
        {
            return body;
        }
        // the probe detail that takes the sky probe alone (REFMAP_LEVEL 0 in reflectionProbeF.glsl)
        const auto level = LLGLSLShader::sGlobalDefines.find("REFMAP_LEVEL");
        const bool sky_only = level != LLGLSLShader::sGlobalDefines.end() && level->second == "0";
        return std::string("#version 430 core\n") + (sky_only ? "#define FS_AA_SKY_ONLY 1\n" : "") + body;
    }

    bool wanted()
    {
        static LLCachedControl<bool> enabled(gSavedSettings, "FSPerfAlphaAmbientGrid", true);
        return enabled && FSAlphaAmbient::supported();
    }

    void forget_program()
    {
        delete_program();
        // compiled with this shader load's programs rather than in the first world frame
        if (LLShaderMgr::instance()->fsIsBatching() && wanted())
        {
            const std::string source = program_source();
            if (!source.empty())
            {
                FSShaderUtil::submitComputeProgram(source, "FSPerfAlphaAmbientGrid", "the grid");
            }
        }
    }

    void release_gl()
    {
        release_volume();
        delete_program();
        sAllocFailed = false;
    }

    FSRenderLifecycle::Registration sLifecycle("FSPerfAlphaAmbientGrid", &forget_program, &release_gl);

    bool ensure_program()
    {
        if (sTried)
        {
            return sProgram.mProgram != 0;
        }
        sTried = true;
        const std::string source = program_source();
        if (source.empty())
        {
            return false;
        }
        // one burst of synchronous calls (compile status, uniform locations) instead of a wait each
        FSGLStream::DirectScope direct;
        const GLuint id = FSShaderUtil::buildComputeProgram(source, "FSPerfAlphaAmbientGrid", "the grid",
                                                            "blended surfaces walk the probes");
        if (!id)
        {
            return false;
        }
        const GLuint block = glGetUniformBlockIndex(id, "ReflectionProbes");
        if (block != GL_INVALID_INDEX)
        {
            glUniformBlockBinding(id, block, LLGLSLShader::UB_REFLECTION_PROBES);
        }
        sProgram.mProgram = id;
        sProgram.mSize = glGetUniformLocation(id, "fs_aa_size");
        sProgram.mProj = glGetUniformLocation(id, "fs_aa_proj");
        sProgram.mDepth = glGetUniformLocation(id, "fs_aa_depth");
        sProgram.mEnvMat = glGetUniformLocation(id, "env_mat");
        sProgram.mProbe = glGetUniformLocation(id, "fs_aa_probe");
        sProgram.mInterior = glGetUniformLocation(id, "fs_probe_interior");
        sProgram.mInteriorMat = glGetUniformLocation(id, "fs_probe_interior_mat");
        sProgram.mInteriorWin = glGetUniformLocation(id, "fs_probe_interior_win");
        return true;
    }

    bool ensure_volume()
    {
        if (sVolume.isAllocated())
        {
            return true;
        }
        if (sAllocFailed)
        {
            return false;
        }
        FSGPUTextureDesc desc;
        desc.mTarget = GL_TEXTURE_3D;
        desc.mWidth = COLUMNS;
        desc.mHeight = ROWS;
        desc.mDepth = SLICES * BLOCKS;
        desc.mFormat = GL_RGBA16F;
        desc.mUsage = FSGPU::TEXTURE_STORAGE | FSGPU::TEXTURE_SAMPLED;
        if (!sVolume.allocate(desc))
        {
            sAllocFailed = true;
            LL_WARNS("Rendering") << "FSPerfAlphaAmbientGrid: could not allocate its grid, blended surfaces walk the probes"
                                  << LL_ENDL;
            return false;
        }
        return true;
    }
}

namespace FSAlphaAmbient
{
    bool supported()
    {
        static const bool available = []
        {
            GLint units = 0;
            glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units);
            return units > (GLint)UNIT_VOLUME && gGLManager.mGLVersion >= 4.3f && glDispatchCompute &&
                   glBindImageTexture && glMemoryBarrier && glTexStorage3D;
        }();
        return available;
    }

    void render()
    {
        if (!FSFrameData::isScenePass())
        {
            return;     // this frame's grid, if any, stays for the main view's passes
        }
        sBuiltFrame = U32_MAX;

        // a classic sky (pre 7.0 shading) lights with its own ambient, not the probes'
        if (!LLPipeline::sReflectionProbesEnabled || LLRender::sClassicMode || !wanted())
        {
            release_volume();
            return;
        }
        LLRenderTarget& sh = FSProbeBlend::shCoeffs(gPipeline.mReflectionMapManager);
        const glm::mat4 proj = get_current_projection();
        if (!sh.isComplete() || fabsf(proj[0][0]) < 1e-4f || fabsf(proj[1][1]) < 1e-4f || !ensure_program() || !ensure_volume())
        {
            return;
        }

        LL_PROFILE_GPU_ZONE("alpha ambient grid");
        gGL.flush();

        sProj[0] = proj[0][0];
        sProj[1] = proj[1][1];
        sProj[2] = proj[2][0];
        sProj[3] = proj[2][1];

        FSFogInterior::ProbeInteriorMask mask;
        const bool masked = FSFogInterior::probeInteriorMask(mask);

        // as LLReflectionMapManager::applyProbeShaderUniforms gives them to the walk
        static LLCachedControl<F32> blend_smooth(gSavedSettings, "FSRenderProbeBlendSmooth", 0.f);
        static LLCachedControl<F32> sh_dering(gSavedSettings, "FSRenderProbeSHDering", 1.f);
        static LLCachedControl<bool> sh_adaptive(gSavedSettings, "FSRenderProbeSHAdaptiveDering", false);

        // not on a sampler unit while it is written
        bind_untracked(UNIT_VOLUME, GL_TEXTURE_3D, 0);
        gPipeline.mReflectionMapManager.fsBindProbeBlock();
        {
            FSComputePass pass(sProgram.mProgram);
            pass.texture(UNIT_SH, sh.getTexture());
            if (masked)
            {
                bind_untracked(UNIT_ROOFS, GL_TEXTURE_2D, mask.mMap);   // left bound, as the probe programs leave it
            }
            pass.image(0, sVolume.name(), GL_WRITE_ONLY, GL_RGBA16F, 0, true);
            glUniform4i(sProgram.mSize, (GLint)COLUMNS, (GLint)ROWS, (GLint)SLICES, 0);
            glUniform4fv(sProgram.mProj, 1, sProj);
            glUniform4f(sProgram.mDepth, NEAR_DEPTH, FAR_DEPTH, logf(FAR_DEPTH / NEAR_DEPTH), 0.f);
            const F32* m = gGLModelView;    // as LLPipeline::setEnvMat
            const F32 env_mat[] = { m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10] };
            glUniformMatrix3fv(sProgram.mEnvMat, 1, GL_TRUE, env_mat);
            glUniform2f(sProgram.mProbe, llclamp((F32)blend_smooth, 0.f, 1.f),
                        sh_adaptive ? 0.f : llclamp((F32)sh_dering, 0.f, 1.f));
            glUniform4fv(sProgram.mInterior, 1, mask.mParams);
            glUniform4fv(sProgram.mInteriorWin, 1, mask.mWindow);
            glUniformMatrix4fv(sProgram.mInteriorMat, 1, GL_FALSE, glm::value_ptr(mask.mViewToMap));
            pass.dispatch((COLUMNS + 3) / 4, (ROWS + 3) / 4, (SLICES + 3) / 4);
            pass.end(FSGPU::IMAGE_WRITE, FSGPU::SAMPLED_READ);
        }
        bind_untracked(UNIT_VOLUME, GL_TEXTURE_3D, sVolume.name());
        sBuiltFrame = LLFrameTimer::getFrameCount();
        sBuiltFor = gPipeline.mRT;
    }

    void uploadUniforms(LLGLSLShader& shader)
    {
        static LLStaticHashedString s_grid("fs_aa_grid");
        if (shader.getUniformLocation(s_grid) < 0)
        {
            return;     // not a blended program that reads it
        }
        const bool use = sVolume.isAllocated() && sBuiltFrame == LLFrameTimer::getFrameCount() && sBuiltFor == gPipeline.mRT &&
                         FSFrameData::isScenePass();
        if (!use)
        {
            shader.uniform4f(s_grid, 0.f, 0.f, 0.f, 0.f);
            return;
        }
        static LLStaticHashedString s_view("fs_aa_view");
        shader.uniform4f(s_grid, 1.f, NEAR_DEPTH, FAR_DEPTH, 1.f / logf(FAR_DEPTH / NEAR_DEPTH));
        shader.uniform4fv(s_view, 1, sProj);
    }
}
