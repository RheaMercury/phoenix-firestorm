/**
 * @file fsgpudrivenpbr.h
 * @brief GPU-driven draws for the deferred GLTF PBR opaque pass (the GPU-driven PBR pass)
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

#ifndef FS_GPUDRIVENPBR_H
#define FS_GPUDRIVENPBR_H

#include "stdtypes.h"

class LLFetchedGLTFMaterial;
class LLGLSLShader;

// gDeferredPBROpaqueProgram built with FS_GDD (matrices and material from storage buffers, textures bound
// per material), and with FS_GDD + FS_GDD_BINDLESS (textures as bindless handles too). Built only while
// GPU-driven drawing is on and the driver has gGLManager.mFSHasGPUDrivenDraws; the bindless one only while
// fsGDDBindlessEnabled holds and bindless textures work (NVIDIA) as well. Their skinned counterparts (from the stock
// skinned program, for the GPU-driven rigged draws) are private to fsgpudrivenpbr.cpp and built only when
// fsGDDRiggedLoadable (fsgpudrivenmaterials.h) holds as well.
extern LLGLSLShader gFSGDDPBRProgram;
extern LLGLSLShader gFSGDDPBRBindlessProgram;

// After gDeferredPBROpaqueProgram is set up (LLViewerShaderMgr::loadShadersDeferred, via fsGDDLoadShaders).
void fsGDDPBRLoadShaders();
void fsGDDPBRPrepareInputs();     // after a shader load, outside the compile batch (fsGDDPrepareInputs)
void fsGDDPBRUnloadShaders();
// Frees the arena, the per draw buffers and every bindless handle and sampler.
void fsGDDPBRReleaseGL();
// A material's values changed in place (fs_change_gltf_in_place): its record is made again for the next pass.
void fsGDDPBRMaterialChanged(const LLFetchedGLTFMaterial* mat);

// LLDrawPoolGLTFPBR::renderDeferred, in place of pushGLTFBatches(type) with gDeferredPBROpaqueProgram bound.
// Draws the pass's batches grouped (fsgpudrivenpbr.cpp): runs that can come from the arena as multi-draws, the
// rest after them the stock way (LLRenderPass::pushGLTFBatch). False, with nothing drawn, when the feature is off or can't run
// here; the caller then draws the pass the stock way. gDeferredPBROpaqueProgram is bound again on return.
bool fsGDDDrawPBR(U32 type);
// The GPU-driven rigged draws: the same for the rigged pass, in place of pushRiggedGLTFBatches(type) with the skinned
// variant of gDeferredPBROpaqueProgram bound (bind(true)), which is bound again on return. The stock fallback
// is pushRiggedGLTFBatch's: the batch's palette, then pushGLTFBatch.
bool fsGDDDrawRiggedPBR(U32 type);

// The bindless texture handles (one sampler per texture state, dropped when LLImageGL changes the texture),
// shared with the GPU-driven legacy passes (fsgpudrivenlegacy.cpp).
class LLViewerTexture;
// At shader load: NVIDIA only; tests once per GL context that handles can be dropped again, installs the
// LLImageGL hook. True when handles can be used.
bool fsGDDBindlessSetup();
bool fsGDDBindlessReady();
// The resident handle of tex as LLTexUnit would sample it, or 0 if it can't have one (not fetched, not
// loaded, one or two channels, options pending, media). Main thread.
U64 fsGDDTextureHandle(LLViewerTexture* tex, U32 frame);
// Changes whenever a handle is dropped or made non resident (or all are released): a handle looked up before is
// still the one a lookup would give while it is unchanged, within a frame
U32 fsGDDHandleEpoch();
// Frames between two looks at what a kept pass names while nothing says it changed (the handle epoch, the arena's
// epoch, the geometry store's releases): up to 8, at most about a quarter second, so its textures still count as
// bound (LLImageGL::isJustBound, setActive) and their handles' last use stays recent
U32 fsGDDKeptCheckFrames();
// Idle handles go non resident, later away; does something every 120 frames.
void fsGDDSweepHandles(U32 frame);

#endif // FS_GPUDRIVENPBR_H
