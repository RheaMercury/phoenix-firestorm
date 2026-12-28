/**
 * @file fstargetutil.h
 * @brief Render targets a feature owns: made or remade when the size they are needed at changes.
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

#ifndef FS_TARGETUTIL_H
#define FS_TARGETUTIL_H

#include "stdtypes.h"

class LLRenderTarget;

enum class FSTargetResult
{
    Reused,     // complete at that size already: its contents are as left
    Allocated,  // (re)made: its contents are undefined unless cleared
    Failed      // could not be made; released
};

// A colour target of the size asked for. Only the size is compared: the format is the one it was made
// with (no caller changes the format of a target it keeps). clear: a target made now is cleared to 0
// (a new target's contents are undefined; on AMD they can hold NaN, which anything reading it back as
// history would then carry on forever).
FSTargetResult fsEnsureTarget(LLRenderTarget& target, U32 width, U32 height, U32 format, bool clear = false);

// The same for a target kept on the heap (a static LLRenderTarget would release its GL objects after the
// context is gone): made with new when null.
FSTargetResult fsEnsureTarget(LLRenderTarget*& target, U32 width, U32 height, U32 format, bool clear = false);

// Released and deleted; null after.
void fsDeleteTarget(LLRenderTarget*& target);

#endif // FS_TARGETUTIL_H
