/**
 * @file fsgl.h
 * @brief Firestorm's LLGLManager helpers, see fsgl.cpp.
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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

#ifndef FS_GL_H
#define FS_GL_H

#include "llglheaders.h"
#include "fsglstream.h" // FSRenderThread (clear_glerror, LLGLManager::fsSetMaxShaderCompilerThreads)
#include "fsreversez.h" // FSRenderReverseZ (LLGLDepthTest)

// Parallel shader compile entry point, loaded by LLGLManager::initExtensions()
#if LL_GL_FUNC_POINTER
extern PFNGLMAXSHADERCOMPILERTHREADSKHRPROC fs_glMaxShaderCompilerThreads;
#endif

// Sampler objects (GL 3.3 and later). A sampler object attached to a texture unit takes the place of the bound
// texture's own filtering, wrapping and comparison state on that unit only. Passes use it to read a depth texture
// as plain values on one unit while another unit keeps its hardware comparison.
// The shared "depth values" sampler: point filtering, clamped, comparison off. 0 without sampler objects.
U32 fsDepthValueSampler();
// Attach sampler (0 detaches) to texture unit unit. Remembered per unit, so LLTexUnit::refreshState puts it back;
// whoever attaches one detaches it when the pass is done.
void fsAttachSampler(S32 unit, U32 sampler);
// LLTexUnit::refreshState: attach again what fsAttachSampler left on unit
void fsRestoreSampler(S32 unit);
// LLRender::shutdown: delete the sampler objects
void fsDeleteSamplers();

#endif // FS_GL_H
