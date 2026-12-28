/**
 * @file fssnapshotnames.h
 * @brief Saving a snapshot to disk without holding up the viewer, called from LLViewerWindow::saveImageLocal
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

#ifndef FS_SNAPSHOTNAMES_H
#define FS_SNAPSHOTNAMES_H

#include "llviewerwindow.h"

#include <string>

// <dir><delimiter><base><stamp>_NNN<extension>, NNN the lowest number from 1 with no file of that name, as before.
// Before, every number was checked on disk one at a time from 1 until a free one: with 290 snapshots in a folder on
// a hard disk, the first save of a session froze the viewer for 20 seconds. Now the number after the last one saved
// is checked first (one check); only if that name is taken is the folder listed once to find the lowest free number.
// stamp is the timestamp part (FSSnapshotLocalNamesWithTimestamps), or empty.
std::string fs_next_snapshot_path(const std::string& dir, const std::string& base, const std::string& stamp,
                                  const std::string& extension);

// The whole save on a thread of its own: the folder and free space checks, the name, the write and the close. On a hard
// disk the close alone held the viewer for up to 20 seconds while Windows wrote out what was waiting for that disk.
// The sound, the chat line, the messages and the callbacks follow on the main thread once the file is there. Saves run
// one after another, in order, and leaving the viewer waits for them, up to 10 s.
// False, with nothing done, when the thread can't take it (no folder chosen yet, or the viewer is closing): the caller
// saves as before.
bool fs_save_snapshot(LLImageFormatted* image, const LLViewerWindow::snapshot_saved_signal_t::slot_type& success_cb,
                      const LLViewerWindow::snapshot_saved_signal_t::slot_type& failure_cb);

#endif // FS_SNAPSHOTNAMES_H
