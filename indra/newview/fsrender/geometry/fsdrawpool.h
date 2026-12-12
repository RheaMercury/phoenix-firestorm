/**
 * @file fsdrawpool.h
 * @brief What lldrawpool.cpp and fsdrawpool.cpp share: the fork's matrix palette upload; the avatar shadow
 * pass helpers lldrawpoolavatar.cpp calls.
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

#ifndef FS_DRAWPOOL_H
#define FS_DRAWPOOL_H

#include "stdtypes.h"
#include "llvoavatar.h" // LLVOAvatar::MatrixPaletteCache

class LLMeshSkinInfo;

// Uploads a palette to the bound program unless it has this build already, or with
// FSPerfRiggedPaletteBuffer writes it into this frame's palette buffer (once) and binds its range
void fs_upload_palette(const LLVOAvatar::MatrixPaletteCache& mpc, U32 count, const LLVOAvatar* avatar,
                       const LLMeshSkinInfo* skin);

// RenderAvatarShadowDetail (lldrawpoolavatar.cpp): the avatar shadow passes set up, and the pass a shadow pass
// number stands for
S32 fsAvatarShadowDetail();
S32 fsAvatarShadowPass(S32 pass);

#endif // FS_DRAWPOOL_H
