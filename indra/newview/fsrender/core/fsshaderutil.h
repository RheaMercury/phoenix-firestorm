/**
 * @file fsshaderutil.h
 * @brief Raw GL compute programs: reading their source and building them. Shared by the features that
 * build their own compute programs outside LLShaderMgr (SPD, screen-space shadows, VBOIT, water PPR...).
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

#ifndef FS_SHADERUTIL_H
#define FS_SHADERUTIL_H

#include "llgl.h"
#include <string>

namespace FSShaderUtil
{
    // The text of app_settings/shaders/class1/<dir>/<file>. Empty, with a warning naming the feature
    // ("<feature>: can't open <path>"), when it can't be read.
    std::string readShaderFile(const std::string& dir, const std::string& file, const char* feature);

    // A compute program built from its whole source (the #version line and defines included). 0 when it
    // fails, with the compile or link log as a warning: "<feature>: <what> failed to compile: <log>"
    // (", <fallback>" after "compile"/"link" when given, to say what is used instead). The shader object is
    // deleted once linked. Needs synchronous GL: callers recording to FSRenderThread hold a
    // FSGLStream::DirectScope, as they did before.
    GLuint buildComputeProgram(const std::string& source, const char* feature, const std::string& what,
                               const char* fallback = nullptr);

    // From a module's shadersLoaded (FSRenderLifecycle), for a program it will surely use: hands the compile to the
    // driver's compiler threads with the rest of the shader load, and buildComputeProgram with the same source then
    // finds it done instead of compiling in a world frame. Does nothing without parallel compile.
    void submitComputeProgram(const std::string& source, const char* feature, const std::string& what);
}

#endif // FS_SHADERUTIL_H
