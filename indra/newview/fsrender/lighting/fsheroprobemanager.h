/**
 * @file fsheroprobemanager.h
 * @brief The fork's LLHeroProbeManager members (defined in fsheroprobemanager.cpp)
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

#ifndef FS_HEROPROBEMANAGER_H
#define FS_HEROPROBEMANAGER_H

#include "stdtypes.h"

// A face behind the mirror plane is refreshed at least this often (frames), so whatever off-mirror glossy fragment
// might sample it is never more than a few frames out of date
constexpr U32 FS_HERO_HIDDEN_FACE_REFRESH = 16;

// renderProbes: whether this frame renders the mirror's cube faces. All visible faces are rendered together, every
// `interval` frames (a new mirror at once), so the mirror never shows faces from different eyes or from the last
// mirror. Frame subtraction copes with the counter wrapping.
bool fsMirrorCaptureDue(U32 frame, U32 interval, U32 hidden_mask, const U32 (&rendered)[6], bool changed);

#endif // FS_HEROPROBEMANAGER_H
