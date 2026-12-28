/**
 * @file fstargetutil.cpp
 * @brief Render targets a feature owns (see fstargetutil.h).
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

#include "fsrender/core/fstargetutil.h"

#include "llrendertarget.h"

FSTargetResult fsEnsureTarget(LLRenderTarget& target, U32 width, U32 height, U32 format, bool clear)
{
    // The format too: one target asked for in another format (an HDR toggle) is allocated again
    if (target.isComplete() && target.getWidth() == width && target.getHeight() == height &&
        target.getFSInternalFormat(0) == format)
    {
        return FSTargetResult::Reused;
    }
    target.release();
    if (!target.allocate(width, height, format))
    {
        target.release();   // whatever allocate made before it failed
        return FSTargetResult::Failed;
    }
    if (clear)
    {
        target.bindTarget();
        glClearColor(0.f, 0.f, 0.f, 0.f);
        target.clear(GL_COLOR_BUFFER_BIT);
        target.flush();
    }
    return FSTargetResult::Allocated;
}

FSTargetResult fsEnsureTarget(LLRenderTarget*& target, U32 width, U32 height, U32 format, bool clear)
{
    if (!target)
    {
        target = new LLRenderTarget();
    }
    return fsEnsureTarget(*target, width, height, format, clear);
}

void fsDeleteTarget(LLRenderTarget*& target)
{
    if (target)
    {
        target->release();
        delete target;
        target = nullptr;
    }
}
