/**
 * @file fsprocessend.h
 * @brief Ends the process once the viewer has shut down
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#ifndef FS_PROCESSEND_H
#define FS_PROCESSEND_H

// Ends the process at once: closes the log and flushes open files, then skips the destructors of global
// objects. Those run in an order nobody controls, while background threads may still be running, and one that
// used something already destroyed crashed the viewer after everything was saved. The system takes back the
// memory, files and threads. Only call it when LLAppViewer::cleanup() is done, or was never needed.
[[noreturn]] void fs_end_process(int exit_code);

#endif // FS_PROCESSEND_H
