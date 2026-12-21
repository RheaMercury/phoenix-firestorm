/**
 * @file fsshaderutil.cpp
 * @brief Raw GL compute programs: reading their source and building them (see fsshaderutil.h).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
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

    void shaders_loaded()
    {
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

    FSRenderLifecycle::Registration sLife("FSShaderUtil", &shaders_loaded, nullptr);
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
        // Compute shaders need OpenGL 4.3. A context that reports less (the Vulkan compatibility shell reports 4.1)
        // may still compile one, but has no way to run it.
        if (gGLManager.mGLVersion < 4.3f || !glDispatchCompute)
        {
            LL_WARNS("ShaderLoading") << feature << ": no compute shaders before OpenGL 4.3, " << fallback << LL_ENDL;
            return 0;
        }
        // The viewer's shader binary cache, as its own programs use it: found by a hash of the whole source (the
        // cache itself is dropped when the driver or the shader files change). A cached program loads in a
        // fraction of a compile, which matters most to the programs built on first use in a world frame.
        LLGLSLShader cached;
        cached.mName = std::string(feature) + " " + what;
        {
            HBXXH128 hash_obj;
            hash_obj.update(std::string("FSShaderUtil compute"));
            hash_obj.update(source);
            cached.mShaderHash = hash_obj.digest();
        }
        LLViewerShaderMgr* mgr = LLViewerShaderMgr::instance();
        GLuint program = glCreateProgram();
        if (!program)
        {
            return 0;
        }
        cached.mProgramObject = program;
        if (mgr && mgr->loadCachedProgramBinary(&cached)) // sets the binary retrievable hint before the link too
        {
            cached.mProgramObject = 0; // the caller owns it
            return program;
        }

        const GLchar* text = source.c_str();
        GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
        if (!shader)
        {
            cached.mProgramObject = 0;
            glDeleteProgram(program);
            return 0;
        }
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE)
        {
            GLchar log[2048] = {};
            glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            LL_WARNS("ShaderLoading") << feature << ": " << what << " failed to compile"
                                      << (fallback ? std::string(", ") + fallback : std::string()) << ": " << log << LL_ENDL;
            glDeleteShader(shader);
            cached.mProgramObject = 0;
            glDeleteProgram(program);
            return 0;
        }
        glAttachShader(program, shader);
        glLinkProgram(program);
        glDeleteShader(shader);     // goes with the program
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE)
        {
            GLchar log[2048] = {};
            glGetProgramInfoLog(program, sizeof(log) - 1, nullptr, log);
            LL_WARNS("ShaderLoading") << feature << ": " << what << " failed to link"
                                      << (fallback ? std::string(", ") + fallback : std::string()) << ": " << log << LL_ENDL;
            cached.mProgramObject = 0;
            glDeleteProgram(program);
            return 0;
        }
        if (mgr)
        {
            mgr->saveCachedProgramBinary(&cached);
        }
        cached.mProgramObject = 0;
        return program;
    }
}
