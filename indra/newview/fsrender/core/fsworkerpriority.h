/**
 * @file fsworkerpriority.h
 * @brief Thread priority of the render worker pools (cull, geometry, avatar, texture priority)
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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

#ifndef FS_FSWORKERPRIORITY_H
#define FS_FSWORKERPRIORITY_H

#include <atomic>

#if LL_WINDOWS
#include "llwin32headers.h"
#endif

// The main thread (HIGHEST) waits on every task the worker pools take, so a worker preempted by
// the decode or other threads holds it up for a scheduler quantum. The pools therefore run above
// normal priority; they only run while the main thread waits.
//
// FSPerfWorkersNormalPriority (A/B test): the pools run at normal priority instead and the texture
// decode and cache threads below normal, which keeps the same order inside the viewer without
// putting any viewer thread above other applications.
namespace FSWorkerPriority
{
    // Set from the main thread when FSPerfWorkersNormalPriority changes
    inline std::atomic<bool> sNormalPriority{ false };

    // Called by a pool worker each time it wakes, before it works: applies the wanted priority
    // when it differs from the one this thread last applied (-1: none yet).
    inline void apply(int& applied)
    {
#if LL_WINDOWS
        const int wanted = sNormalPriority.load(std::memory_order_relaxed) ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_ABOVE_NORMAL;
        if (wanted != applied)
        {
            SetThreadPriority(GetCurrentThread(), wanted);
            applied = wanted;
        }
#endif
    }
}

#endif // FS_FSWORKERPRIORITY_H
