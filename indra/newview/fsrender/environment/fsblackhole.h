/**
 * @file fsblackhole.h
 * @brief Weather event: a black hole that grows over a region restart countdown and swallows the world at 0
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

#ifndef FS_BLACKHOLE_H
#define FS_BLACKHOLE_H

#include "stdtypes.h"

// FSWeatherBlackHole. When the region announces a restart, a black hole opens in the sky: a white flash, then a
// shadow ringed by a lensed, Doppler-lit accretion disk that bends the sky and the world around it. It grows over
// the countdown, darkening the sky around it into deep space; in the last 10 seconds it swells, pulls the world in
// and swallows it, and at 0 everything is gone. A cancelled restart, leaving the region or a restart that never
// came (25 s after 0) closes it again in a few seconds.
// Drawn in one pass over the HDR scene (fsblackhole.cpp, fsBlackHoleF.glsl). Off, or with no countdown: no work.
namespace FSBlackHole
{
    // llviewermessage.cpp: the region restarts in seconds; -1 when the restart was cancelled. Every new notice
    // moves the deadline (and sends a ripple across the sky).
    void restartCountdown(S32 seconds);

    // A hole is open and drawn this frame. The post chain draws the light it adds over the scene (sun rays, light
    // shafts, dust, rain and snow) before the hole then, so the hole covers them too.
    bool isShown();
}

#endif // FS_BLACKHOLE_H
