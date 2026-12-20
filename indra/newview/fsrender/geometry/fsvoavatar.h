/**
 * @file fsvoavatar.h
 * @brief LLVOAvatar's Firestorm code (fsvoavatar.cpp), called from llvoavatar.cpp. The member declarations
 * are in fsvoavatarmembers.h, inside class LLVOAvatar.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 *
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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

#ifndef FS_VOAVATAR_H
#define FS_VOAVATAR_H

#include "stdtypes.h"

// The fork headers llvoavatar.cpp uses
#include "fsblocktimer.h" // FSPerfProfileLogInterval: FS_RECORD_BLOCK_TIME
#include "fsrender/avatars/fsparallelavatar.h" // FSPerfParallelAvatarUpdate
#include "fsrender/avatars/fsanimationlod.h" // FSPerfAnimationLOD

class LLDrawable;
class LLSpatialBridge;
class LLVector4a;
class LLVOAvatar;

// FSPerfProfileLogInterval: the idleUpdate() timers llvoavatar.cpp records under (defined in fsvoavatar.cpp)
extern LLTrace::BlockTimerStatHandle FTM_FS_AV_OBJECT_IDLE;
extern LLTrace::BlockTimerStatHandle FTM_FS_AV_CHARACTER;
extern LLTrace::BlockTimerStatHandle FTM_FS_AV_COMPLEXITY;
extern LLTrace::BlockTimerStatHandle FTM_FS_AV_PREAMBLE;

// FSPerfAttachmentExtentsCache: true if override_bbox() (llvoavatar.cpp) would leave the drawable exactly as it is
bool override_bbox_unchanged(LLDrawable* drawable, const LLVector4a* extents);

// A hidden avatar's small attachments (bridge radius under 2 m) are not moved (LLVOAvatar::idleUpdateMisc), so an
// avatar that rezzed out of view kept their boxes where it first appeared. calculateSpatialExtents stretches the
// avatar's box over them: an avatar that arrived a kilometre away had a box reaching back there, its centre hundreds
// of metres off, so its group's distance stayed past the avatar render distance and it never drew again until it
// relogged. True when the bridge's box centre is over FS_ATTACHMENT_STALE_DISTANCE from the avatar: it is moved then.
bool fs_attachment_box_stale(const LLVOAvatar* avatar, LLSpatialBridge* bridge);

// FSPerfParallelSkinPalettes: the next matrix palette build serial, shared with the pose workers
U32 fs_next_palette_build_serial();

#endif // FS_VOAVATAR_H
