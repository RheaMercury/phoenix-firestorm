/**
 * @file pipeline_postsort.h
 * @brief The post sort's per-group draw info lists, shared by state sort (pipeline_statesort.cpp)
 * and the shadow cascades' shared sort (pipeline_sharedshadowsort.cpp).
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

#ifndef FS_PIPELINE_POSTSORT_H
#define FS_PIPELINE_POSTSORT_H

#include <utility>
#include <vector>

class LLDrawInfo;
class LLSpatialGroup;

typedef std::vector<std::pair<U32, LLDrawInfo*> > fs_postsort_infos_t;

struct alignas(64) FSPostSortChunk // own cache line: workers push into neighbouring chunks
{
    fs_postsort_infos_t mInfos;
    U32                 mIndices = 0;
};

extern std::vector<LLSpatialGroup*> sFSPostSortGroups;
extern std::vector<FSPostSortChunk> sFSPostSortChunks;

#endif // FS_PIPELINE_POSTSORT_H
