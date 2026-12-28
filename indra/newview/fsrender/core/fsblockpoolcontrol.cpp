/**
 * @file fsblockpoolcontrol.cpp
 * @brief FSPerfPooledAllocator: the block pool's settings, trimming and log line, once a frame.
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

#include "fsblockpool.h"
#include "fsstatslog.h"

#include "fsrender/core/fsframehooks.h"

#include "llviewercontrol.h"

// FSBlockPool (llcommon/fsblockpool.h) serves the vertex buffers' CPU copies. Each frame, at AfterPresent: the
// setting and the cache limit; once a second the caches of classes unused for a while go back to the C runtime;
// every 30 s with FSLogStats a log line (FSBlockPool) says how many allocations the caches served.
namespace
{
    void update(FSFrameHookContext&)
    {
        static LLCachedControl<bool> enabled(gSavedSettings, "FSPerfPooledAllocator", true);
        static LLCachedControl<U32> limit_mb(gSavedSettings, "FSPerfPooledAllocatorMB", 256);
        FSBlockPool::setEnabled(enabled);
        FSBlockPool::setLimitMB(llclamp((U32)limit_mb, 16u, 4096u));

        static F64 last_trim = 0.0;
        static F64 last_log = 0.0;
        const F64 now = LLTimer::getTotalSeconds();
        if (now - last_trim >= 1.0)
        {
            last_trim = now;
            FSBlockPool::trim();
        }
        if (now - last_log >= 30.0)
        {
            last_log = now;
            const FSBlockPool::Stats st = FSBlockPool::takeStats();
            FS_STATS("FSBlockPool") << "Block pool " << (FSBlockPool::enabled() ? "on" : "off") << ", last 30 s: "
                                    << st.mAllocations << " pooled allocations ("
                                    << (st.mAllocations ? st.mFromCache * 100 / st.mAllocations : 0)
                                    << "% from the caches, off the heap's lock), " << st.mDirect
                                    << " straight from the C runtime (4 KB or less, or pooling off); "
                                    << (st.mCachedBytes >> 20) << " MB cached now" << LL_ENDL;
        }
    }

    LLTrace::BlockTimerStatHandle FTM_FS_BLOCK_POOL("FS Block Pool");
    FSFrameHooks::Registration sUpdate(FSFramePoint::AfterPresent, 900, "FS Block Pool", FTM_FS_BLOCK_POOL, &update);
}
