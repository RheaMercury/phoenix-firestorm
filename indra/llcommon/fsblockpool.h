/**
 * @file fsblockpool.h
 * @brief FSPerfPooledAllocator: blocks kept for reuse by size class, off the process heap's lock.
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

#ifndef FS_BLOCKPOOL_H
#define FS_BLOCKPOOL_H

#include "stdtypes.h"
#include <cstddef>

// Large blocks allocated and freed by many threads at once (vertex buffers' CPU copies while an area loads) all
// waited on the process heap's one lock: a block over the low-fragmentation heap's sizes takes it, and the texture,
// mesh and HTTP threads were taking it too. Here a freed block goes back to a cache of its size class instead: first
// the freeing thread's own (no lock), then a shared one per class (a short lock of its own), and the next request of
// that class takes it from there. Only a cache miss, and a cache over its limit, reaches the C runtime.
//
// Every block carries a 64 byte header (64 byte aligned data, so at least as aligned as ll_aligned_malloc_16 and
// ll_aligned_malloc<64>) saying where it came from: release() takes only blocks from allocate(), whatever the
// enabled state was then. Thread safe.
namespace FSBlockPool
{
    void* allocate(size_t size);
    void release(void* block);

    // FSPerfPooledAllocator. Off: allocate() and release() go straight to the C runtime (headers still written, so
    // blocks from either state free correctly) and the caches are emptied by the next trim().
    void setEnabled(bool enabled);
    bool enabled();
    // The shared caches' limit, all classes together (each thread keeps up to 8 MB more of its own)
    void setLimitMB(U32 mb);

    // Main thread, now and then: empties the shared caches over their limit, and those of classes unused for a while
    void trim();

    struct Stats
    {
        U64 mAllocations = 0;   // since the last takeStats (pooled sizes only)
        U64 mDirect = 0;        // and those that went straight to the C runtime (small, too large, or pooling off)
        U64 mFromCache = 0;     // of them served from a cache
        U64 mCachedBytes = 0;   // in the shared caches now
    };
    Stats takeStats();
}

#endif // FS_BLOCKPOOL_H
