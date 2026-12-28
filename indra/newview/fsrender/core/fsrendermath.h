/**
 * @file fsrendermath.h
 * @brief Small maths the render features share: sample sequences for jitter and stochastic sampling.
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

#ifndef FS_RENDERMATH_H
#define FS_RENDERMATH_H

#include "stdtypes.h"

// The radical inverse of index in base (the Halton sequence): 0 < value < 1 for index > 0. Index 0 is 0,
// the corner of the pixel, so sequences start from 1.
inline F32 fsHalton(U32 index, U32 base)
{
    F32 f = 1.f;
    F32 r = 0.f;
    while (index > 0)
    {
        f /= (F32)base;
        r += f * (F32)(index % base);
        index /= base;
    }
    return r;
}


#endif // FS_RENDERMATH_H
