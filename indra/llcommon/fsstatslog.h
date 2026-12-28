/**
 * @file fsstatslog.h
 * @brief FS_STATS: log lines written only while FSLogStats is on.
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

#ifndef FS_STATSLOG_H
#define FS_STATSLOG_H

#include "llerror.h"

#include <atomic>

// FSLogStats, kept up to date from LLAppViewer::initThreads on. Read from any thread.
inline std::atomic<bool> gFSLogStats{ false };

// Used like LL_INFOS, for regular statistics and other lines only needed while looking into something. While the
// setting is off nothing after it is evaluated, so counts that start again after each line are reset outside it.
#define FS_STATS(...) if (!gFSLogStats.load(std::memory_order_relaxed)) {} else LL_INFOS(__VA_ARGS__)

#endif // FS_STATSLOG_H
