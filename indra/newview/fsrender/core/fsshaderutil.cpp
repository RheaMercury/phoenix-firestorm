/**
 * @file fsshaderutil.cpp
 * @brief Raw GL compute programs: reading their source and building them (see fsshaderutil.h).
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

#include "fsrender/core/fsshaderutil.h"

#include "fsrender/core/fsrenderlifecycle.h"
#include "fsdiskthread.h"
#include "hbxxh.h"
#include "lldir.h"
#include "llfile.h"
#include "llviewershadermgr.h"

#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace
{
    // The text of every file read, by path. The features build their programs on first use, which after a shader
    // reload is in a world frame: reading the files then held that frame for the disk. A reload empties this (the
    // files may have been edited) and reads every file read before again on the disk thread, so the first use after
    // it finds them here.
    std::mutex sTextMutex;
    std::map<std::string, std::string> sTexts;
    std::set<std::string> sPaths;   // every path read, main thread only

    bool read_file(const std::string& path, std::string& out)
    {
        llifstream in(path.c_str());
        if (!in.is_open())
        {
            return false;
        }
        std::stringstream text;
        text << in.rdbuf();
        out = text.str();
        return true;
    }

    // A compute program handed to the driver, its compile and link not checked yet; mShader 0: from the binary
    // cache, linked already
    struct Submitted
    {
        GLuint mProgram = 0;
        GLuint mShader = 0;
        bool mAged = false;     // a shader load went by since: the next one drops it
    };
    std::map<LLUUID, Submitted> sSubmitted;     // by the hash of the source, from submitComputeProgram, main thread

    void delete_submitted(const Submitted& submitted)
    {
        if (submitted.mShader)
        {
            glDeleteShader(submitted.mShader);
        }
        glDeleteProgram(submitted.mProgram);
    }

    void release_gl()
    {
        for (const auto& entry : sSubmitted)
        {
            delete_submitted(entry.second);
        }
        sSubmitted.clear();
    }

    void shaders_loaded()
    {
        // those no one came for since the last load. This load's own may be here already, the modules' order isn't
        // fixed.
        for (auto it = sSubmitted.begin(); it != sSubmitted.end();)
        {
            if (it->second.mAged)
            {
                delete_submitted(it->second);
                it = sSubmitted.erase(it);
            }
            else
            {
                it->second.mAged = true;
                ++it;
            }
        }
        {
            std::lock_guard<std::mutex> lock(sTextMutex);
            sTexts.clear();
        }
        if (sPaths.empty() || !FSDiskThread::isEnabled())
        {
            return;
        }
        std::vector<std::string> paths(sPaths.begin(), sPaths.end());
        FSDiskThread::post([paths]()
        {
            for (const std::string& path : paths)
            {
                std::string text;
                if (read_file(path, text))
                {
                    std::lock_guard<std::mutex> lock(sTextMutex);
                    sTexts.emplace(path, std::move(text)); // a read on the main thread meanwhile is kept
                }
            }
        });
    }

    FSRenderLifecycle::Registration sLife("FSShaderUtil", &shaders_loaded, &release_gl);

    // Compute shaders need OpenGL 4.3. A context that reports less (the Vulkan compatibility shell reports 4.1)
    // may still compile one, but has no way to run it.
    bool compute_supported()
    {
        return gGLManager.mGLVersion >= 4.3f && glDispatchCompute;
    }

    // Names cached for the viewer's shader binary cache, as its own programs use it: found by a hash of the whole
    // source (the cache itself is dropped when the driver or the shader files change). A cached program loads in a
    // fraction of a compile.
    void name_program(LLGLSLShader& cached, const std::string& source, const char* feature, const std::string& what)
    {
        cached.mName = std::string(feature) + " " + what;
        HBXXH128 hash_obj;
        hash_obj.update(std::string("FSShaderUtil compute"));
        hash_obj.update(source);
        cached.mShaderHash = hash_obj.digest();
    }

    // Loads the program from the binary cache or hands its compile and link to the driver, without waiting for
    // either. mProgram 0: no program or shader object to be had.
    Submitted submit(LLGLSLShader& cached, const std::string& source)
    {
        Submitted result;
        result.mProgram = glCreateProgram();
        if (!result.mProgram)
        {
            return result;
        }
        cached.mProgramObject = result.mProgram;
        LLViewerShaderMgr* mgr = LLViewerShaderMgr::instance();
        const bool loaded = mgr && mgr->loadCachedProgramBinary(&cached); // sets the binary retrievable hint before the link too
        cached.mProgramObject = 0; // the caller owns it
        if (loaded)
        {
            return result;
        }
        result.mShader = glCreateShader(GL_COMPUTE_SHADER);
        if (!result.mShader)
        {
            glDeleteProgram(result.mProgram);
            result.mProgram = 0;
            return result;
        }
        const GLchar* text = source.c_str();
        glShaderSource(result.mShader, 1, &text, nullptr);
        glCompileShader(result.mShader);
        glAttachShader(result.mProgram, result.mShader);
        glLinkProgram(result.mProgram);
        return result;
    }
}

namespace FSShaderUtil
{
    std::string readShaderFile(const std::string& dir, const std::string& file, const char* feature)
    {
        const std::string& delim = gDirUtilp->getDirDelimiter();
        const std::string path = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "shaders",
                                                                "class1" + delim + dir + delim + file);
        {
            std::lock_guard<std::mutex> lock(sTextMutex);
            auto found = sTexts.find(path);
            if (found != sTexts.end())
            {
                return found->second;
            }
        }
        std::string text;
        if (!read_file(path, text))
        {
            LL_WARNS("ShaderLoading") << feature << ": can't open " << path << LL_ENDL;
            return std::string();
        }
        sPaths.insert(path);
        std::lock_guard<std::mutex> lock(sTextMutex);
        sTexts[path] = text;
        return text;
    }

    GLuint buildComputeProgram(const std::string& source, const char* feature, const std::string& what,
                               const char* fallback)
    {
        if (!compute_supported())
        {
            LL_WARNS("ShaderLoading") << feature << ": no compute shaders before OpenGL 4.3, " << fallback << LL_ENDL;
            return 0;
        }
        LLGLSLShader cached;
        name_program(cached, source, feature, what);
        Submitted submitted;
        auto found = sSubmitted.find(cached.mShaderHash);
        if (found != sSubmitted.end())
        {
            submitted = found->second;
            sSubmitted.erase(found);
        }
        else
        {
            submitted = submit(cached, source);
        }
        const GLuint program = submitted.mProgram;
        const GLuint shader = submitted.mShader;
        if (!program || !shader)
        {
            return program; // no object, or linked already
        }
        GLint ok = GL_FALSE; // the status queries wait for the driver
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE)
        {
            GLchar log[2048] = {};
            glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            LL_WARNS("ShaderLoading") << feature << ": " << what << " failed to compile"
                                      << (fallback ? std::string(", ") + fallback : std::string()) << ": " << log << LL_ENDL;
            glDeleteShader(shader);
            glDeleteProgram(program);
            return 0;
        }
        glDeleteShader(shader);     // goes with the program
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE)
        {
            GLchar log[2048] = {};
            glGetProgramInfoLog(program, sizeof(log) - 1, nullptr, log);
            LL_WARNS("ShaderLoading") << feature << ": " << what << " failed to link"
                                      << (fallback ? std::string(", ") + fallback : std::string()) << ": " << log << LL_ENDL;
            glDeleteProgram(program);
            return 0;
        }
        if (LLViewerShaderMgr* mgr = LLViewerShaderMgr::instance())
        {
            cached.mProgramObject = program;
            mgr->saveCachedProgramBinary(&cached);
            cached.mProgramObject = 0; // the caller owns it
        }
        return program;
    }

    void submitComputeProgram(const std::string& source, const char* feature, const std::string& what)
    {
        LLViewerShaderMgr* mgr = LLViewerShaderMgr::instance();
        if (!mgr || !mgr->fsIsBatching() || !compute_supported())
        {
            return;
        }
        LLGLSLShader cached;
        name_program(cached, source, feature, what);
        auto found = sSubmitted.find(cached.mShaderHash);
        if (found != sSubmitted.end())
        {
            found->second.mAged = false; // from the load before, not used yet: keep it for this one
            return;
        }
        const Submitted submitted = submit(cached, source);
        if (submitted.mProgram)
        {
            sSubmitted[cached.mShaderHash] = submitted;
        }
    }
}
