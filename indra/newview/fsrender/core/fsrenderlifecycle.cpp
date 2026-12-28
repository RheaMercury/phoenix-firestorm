/**
 * @file fsrenderlifecycle.cpp
 * @brief Shader reload and GL release callbacks for render modules (see fsrenderlifecycle.h).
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

#include "fsrender/core/fsrenderlifecycle.h"

#include <vector>

namespace
{
    struct Module
    {
        const char* mName;
        FSRenderLifecycle::callback_t mShadersLoaded;
        FSRenderLifecycle::callback_t mReleaseGL;
    };

    // Function-local: registrations are file-scope statics of other files, constructed in any order
    std::vector<Module>& modules()
    {
        static std::vector<Module> list;
        return list;
    }
}

namespace FSRenderLifecycle
{
    Registration::Registration(const char* name, callback_t shaders_loaded, callback_t release_gl)
    {
        modules().push_back({ name, std::move(shaders_loaded), std::move(release_gl) });
    }

    void shadersLoaded()
    {
        for (Module& m : modules())
        {
            if (m.mShadersLoaded)
            {
                m.mShadersLoaded();
            }
        }
    }

    void releaseGL()
    {
        for (Module& m : modules())
        {
            if (m.mReleaseGL)
            {
                m.mReleaseGL();
            }
        }
    }
}
