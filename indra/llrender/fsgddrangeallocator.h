/**
 * @file fsgddrangeallocator.h
 * @brief Best fit range allocator shared by the GPU-driven arenas and the geometry store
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

#ifndef FS_GDDRANGEALLOCATOR_H
#define FS_GDDRANGEALLOCATOR_H

#include "stdtypes.h"

#include <map>
#include <set>
#include <utility>

// Best fit over [0, capacity) with neighbouring free ranges joined. Used by the GPU-driven arenas
// (newview/fsgddarena.cpp) and the geometry store's chunks (fsgeometrystore.cpp), which is why it lives here.
class FSGDDRangeAllocator
{
public:
    void reset();
    void grow(U32 capacity);
    bool allocate(U32 size, U32& offset);
    void release(U32 offset, U32 size);
    U32 capacity() const    { return mCapacity; }
    U32 used() const        { return mUsed; }
    U32 largestFree() const { return mFreeBySize.empty() ? 0 : mFreeBySize.rbegin()->first; }
    U32 freeRanges() const  { return (U32)mFree.size(); }

private:
    void insertFree(U32 offset, U32 size);
    void addFree(U32 offset, U32 size);
    void removeFree(std::map<U32, U32>::iterator it);

    std::map<U32, U32> mFree;                   // offset, size: for merging neighbours
    std::set<std::pair<U32, U32>> mFreeBySize;  // size, offset: best fit without scanning
    U32 mCapacity = 0;
    U32 mUsed = 0;
};

#endif // FS_GDDRANGEALLOCATOR_H
