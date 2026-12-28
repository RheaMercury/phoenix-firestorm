/**
 * @file fsrenderlifecycle.h
 * @brief Shader reload and GL release callbacks for render modules, so a new module needs no edit in the
 * shader manager or the pipeline's cleanup.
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

#ifndef FS_RENDERLIFECYCLE_H
#define FS_RENDERLIFECYCLE_H

#include <functional>

// A render module with its own GL objects (compute programs, textures, targets) registers here once, from a
// file-scope static, instead of being added by hand to LLViewerShaderMgr and LLPipeline::releaseGLBuffers:
//   static FSRenderLifecycle::Registration sLife("FSMotionVectors", &unload_programs, &release_gl);
// shadersLoaded runs after every (re)load of the viewer's shaders: forget built programs (the global defines,
// reverse-Z among them, may have changed) and build them again on first use. releaseGL runs when the pipeline
// releases its GL objects (context loss, settings that reallocate, shutdown): free everything. Either may be
// null.
namespace FSRenderLifecycle
{
    typedef std::function<void()> callback_t;

    struct Registration
    {
        Registration(const char* name, callback_t shaders_loaded, callback_t release_gl);
    };

    // LLViewerShaderMgr, after the deferred shaders loaded
    void shadersLoaded();
    // LLPipeline::releaseGLBuffers
    void releaseGL();
}

#endif // FS_RENDERLIFECYCLE_H
