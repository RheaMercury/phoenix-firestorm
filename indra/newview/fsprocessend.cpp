/**
 * @file fsprocessend.cpp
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

#include "llviewerprecompiledheaders.h"

#include "fsprocessend.h"

#include "llerrorcontrol.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>

#if LL_WINDOWS
#include "llwin32headers.h"
#else
#include <unistd.h>
#endif

void fs_end_process(int exit_code)
{
    LLError::logToFile(""); // writes what is still queued and closes the file
    std::cout.flush();
    std::cerr.flush();
    fflush(nullptr);

#if LL_WINDOWS
    // Not _exit(): that still runs the exit code of every loaded DLL, the graphics driver's included
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exit_code));
#endif
    _exit(exit_code);
}
