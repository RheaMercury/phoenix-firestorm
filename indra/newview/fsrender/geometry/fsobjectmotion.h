/**
 * @file fsobjectmotion.h
 * @brief FSRenderObjectCorrectionBlend: moving objects glide over small server corrections instead of jumping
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

#ifndef FS_OBJECTMOTION_H
#define FS_OBJECTMOTION_H

#include "v3math.h"
#include "llquaternion.h"

class LLViewerObject;

// Between updates the viewer predicts where a moving object goes. When the next update disagrees, stock code moves
// the object to the new place in one frame, which reads as a jump or rubber banding. With
// FSRenderObjectCorrectionBlend on, the object's real position and rotation still take the update at once (so
// physics, picking, sitting, scripts and the next prediction are unchanged), but what is drawn keeps the gap and
// closes it over FS_CORRECTION_BLEND_SECONDS. Only moving, unselected root objects (not avatars or attachments) get
// it; corrections over 2 m still jump. Off means stock.

// What the object looked like before an update; taken by fsCorrectionBefore in processUpdateMessage.
struct FSCorrectionBefore
{
    LLVector3       mPos;       // drawn position, agent frame
    LLQuaternion    mRot;       // drawn rotation
    bool            mValid = false;
};

// processUpdateMessage, before the update moves the object.
FSCorrectionBefore fsCorrectionBefore(LLViewerObject* obj, bool first_update);

// processUpdateMessage, after the update has moved and turned the object: starts the blend.
void fsCorrectionAfter(LLViewerObject* obj, const FSCorrectionBefore& before);

// LLDrawable::updateXform: adds what is left of the gap to the drawn position and rotation of a root drawable.
void fsCorrectionApply(LLViewerObject* obj, bool undamped, bool root, LLVector3& pos, LLQuaternion& rot);

#endif // FS_OBJECTMOTION_H
