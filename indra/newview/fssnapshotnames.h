/**
 * @file fssnapshotnames.h
 * @brief The next free file name for a snapshot saved to disk, called from LLViewerWindow::saveImageLocal
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#include <string>

// <dir><delimiter><base><stamp>_NNN<extension>, NNN the lowest number from 1 with no file of that name, as before.
// Before, every number was checked on disk one at a time from 1 until a free one: with 290 snapshots in a folder on
// a hard disk, the first save of a session froze the viewer for 20 seconds. Now the number after the last one saved
// is checked first (one check); only if that name is taken is the folder listed once to find the lowest free number.
// stamp is the timestamp part (FSSnapshotLocalNamesWithTimestamps), or empty.
std::string fs_next_snapshot_path(const std::string& dir, const std::string& base, const std::string& stamp,
                                  const std::string& extension);

#endif // FS_SNAPSHOTNAMES_H
