/**
 * @file fsdrawutil.h
 * @brief Draw helpers the render passes share.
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

#ifndef FS_DRAWUTIL_H
#define FS_DRAWUTIL_H

#include "llrender.h"
#include "llvertexbuffer.h"

// One triangle covering the viewport: the screen triangle vertex buffer of the pipeline
// (gPipeline.mScreenTriangleVB) or a pass's own with the same three vertices.
inline void fsDrawScreenTriangle(LLVertexBuffer* vb)
{
    vb->setBuffer();
    vb->drawArrays(LLRender::TRIANGLES, 0, 3);
}

#endif // FS_DRAWUTIL_H
