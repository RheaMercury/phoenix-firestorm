/**
 * @file fsviewerobjectmembers.h
 * @brief The fork's LLViewerObject members, included inside the class body in llviewerobject.h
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

// No include guard: this is included inside the class body of LLViewerObject.

public:
    // FSRenderObjectCorrectionBlend (fsrender/geometry/fsobjectmotion.cpp): when a server update moves a moving
    // object away from where the viewer was drawing it, the drawn position and rotation keep that gap and close it
    // over a short time instead of jumping. The object's own position and rotation still take the update at once.
    LLVector3       mFSCorrPos;                     // drawn minus real position when the blend started (agent frame)
    LLQuaternion    mFSCorrRot;                     // drawn rotation = mFSCorrRot * real rotation when it started
    F64             mFSCorrStart = 0.0;             // when the blend started; 0 when there is none
