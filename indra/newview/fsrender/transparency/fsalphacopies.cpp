/**
 * @file fsalphacopies.cpp
 * @brief Depth only and clear weather copies of the rigged alpha programs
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

#include "fsrender/core/pipeline_internal.h"

#include "fsrender/transparency/fsalphacopies.h"

#include "fsavatarweather.h"
#include "llglslshader.h"
#include "llviewershadermgr.h"

namespace
{
    // the legacy, fullbright and PBR alpha programs and the four blended material ones, with room to spare; fixed
    // arrays, as the draw pool holds pointers to them
    constexpr U32 FS_COPIES_MAX = 10;
    enum EKind : U32 { DEPTH_ONLY, CLEAR_WEATHER, KINDS };
    LLGLSLShader sCopies[KINDS][FS_COPIES_MAX]; // no files: nothing to build (a program without the weather)
    const LLGLSLShader* sSources[FS_COPIES_MAX] = {};
    U32 sCount = 0;

    LLGLSLShader& start_copy(EKind kind, U32 slot, const LLGLSLShader& shader, const char* suffix)
    {
        LLGLSLShader& copy = sCopies[kind][slot];
        copy.mName = shader.mName + suffix;
        copy.mFeatures = shader.mFeatures;
        copy.mShaderFiles = shader.mShaderFiles;
        copy.mShaderLevel = shader.mShaderLevel;
        copy.mShaderGroup = shader.mShaderGroup;
        copy.clearPermutations();
        copy.mDefines = shader.mDefines;
        return copy;
    }
}

namespace FSAlphaCopies
{
    void clear()
    {
        for (auto& kind : sCopies)
        {
            for (LLGLSLShader& copy : kind)
            {
                copy.unload();
                copy.mShaderFiles.clear();
            }
        }
        std::fill(std::begin(sSources), std::end(sSources), nullptr);
        sCount = 0;
    }

    bool wanted(const LLGLSLShader& shader)
    {
        return shader.mFeatures.hasObjectSkinning && shader.mDefines.count("FS_HAIR");
    }

    bool strip(LLGLSLShader& copy, bool depth_only)
    {
        if (depth_only)
        {
            copy.addPermutation("FS_ALPHA_DEPTH_ONLY", "1");
            return true;
        }
        if (!copy.mDefines.count("FS_AVATAR_WEATHER"))
        {
            return false;
        }
        // what fs_attach_avatar_weather (fsviewershaders.cpp) added, taken off again
        copy.removePermutation("FS_AVATAR_WEATHER");
        std::erase_if(copy.mShaderFiles, [](const auto& file) { return file.first == "deferred/fsAvatarWeatherF.glsl"; });
        return true;
    }

    void note(const LLGLSLShader& shader)
    {
        if (!wanted(shader))
        {
            return;
        }
        U32 slot = 0;
        while (slot < sCount && sSources[slot] != &shader)
        {
            ++slot;
        }
        if (slot == FS_COPIES_MAX)
        {
            return;
        }
        sCount = llmax(sCount, slot + 1);
        for (auto& kind : sCopies)
        {
            kind[slot].unload();
            kind[slot].mShaderFiles.clear();
        }
        sSources[slot] = &shader;
        strip(start_copy(DEPTH_ONLY, slot, shader, " (Depth Only)"), true);
        if (shader.mDefines.count("FS_AVATAR_WEATHER"))
        {
            strip(start_copy(CLEAR_WEATHER, slot, shader, " (Clear Weather)"), false);
        }
    }

    void build()
    {
        for (auto& kind : sCopies)
        {
            for (LLGLSLShader& copy : kind)
            {
                if (!copy.mShaderFiles.empty())
                {
                    LLShaderMgr::instance()->fsCreateOptional(&copy);
                }
            }
        }
    }

    void finish()
    {
        for (auto& kind : sCopies)
        {
            for (LLGLSLShader& copy : kind)
            {
                if (!copy.mShaderFiles.empty() && !LLShaderMgr::instance()->fsFinishOptional(&copy))
                {
                    LL_WARNS("ShaderLoading") << copy.mName << " failed to build, the whole program draws in its place" << LL_ENDL;
                    copy.unload();
                }
            }
        }
    }

    LLGLSLShader* program(LLGLSLShader* shader, bool depth_only)
    {
        if (!depth_only && FSAvatarWeather::fast().anyWeather())
        {
            return shader;
        }
        for (U32 i = 0; i < sCount; ++i)
        {
            if (sSources[i] == shader)
            {
                LLGLSLShader& copy = sCopies[depth_only ? DEPTH_ONLY : CLEAR_WEATHER][i];
                return copy.isComplete() ? &copy : shader;
            }
        }
        return shader;
    }

    void programs(std::vector<LLGLSLShader*>& programs)
    {
        for (auto& kind : sCopies)
        {
            for (LLGLSLShader& copy : kind)
            {
                if (copy.isComplete())
                {
                    programs.push_back(&copy);
                }
            }
        }
    }
}
