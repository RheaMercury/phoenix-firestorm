/**
 * @file fsgpudrivenalpha.h
 * @brief GPU-driven draws for the forward alpha pass (the GPU-driven alpha pass)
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

#ifndef FS_GPUDRIVENALPHA_H
#define FS_GPUDRIVENALPHA_H

#include "stdtypes.h"
#include "llpointer.h"
#include "llrender.h"

#include <functional>
#include <vector>

class LLDrawInfo;
class LLGLSLShader;

// gDeferredAlphaProgram and gDeferredFullbrightAlphaMaskAlphaProgram built with FS_GDD_LEGACY, the blended
// gDeferredMaterialProgram permutations built with FS_GDD_MATERIAL, and (for the rigged draws) their skinned
// variants. Built only while fsGDDBindlessEnabled holds, the driver has gGLManager.mFSHasGPUDrivenDraws and
// bindless textures work (NVIDIA, fsGDDBindlessSetup); the skinned ones only when fsGDDRiggedLoadable
// (fsgpudrivenmaterials.h) holds as well. After the stock programs are set up (via fsGDDLoadShaders).
void fsGDDAlphaLoadShaders();
void fsGDDAlphaPrepareInputs();   // after a shader load, outside the compile batch (fsGDDPrepareInputs)
void fsGDDAlphaUnloadShaders();
// Frees the arenas and the per draw buffers.
void fsGDDAlphaReleaseGL();

// The programs built, for LLDrawPoolAlpha::renderPostDeferred to prepare as it prepares the stock ones
// (prepare_alpha_shader).
void fsGDDAlphaPrograms(std::vector<LLGLSLShader*>& programs);
// FSRenderAlphaVBOIT: the copies of the splat programs (FSVBOIT::splatProgram) built, drawn only in its splat
// pass; prepared as the others, set up by LLDrawPoolAlpha::setWBOITOutput for the splat. Both lists hold the
// rigged copies too (LLDrawPoolAlpha::setHairUniforms and, in the hybrid OIT, setWBOITOutput set them up).
void fsGDDAlphaSplatPrograms(std::vector<LLGLSLShader*>& programs);
// Marks their environment uniforms dirty, with the stock programs' (LLEnvironment::update).
void fsGDDAlphaMarkUniformsDirty();

// The bind of a program, as LLDrawPoolAlpha::renderAlpha binds its stock programs (fs_bind_program there:
// bindDeferredShaderFast, the pass's uniforms once)
typedef std::function<void(LLGLSLShader&)> fs_gdd_alpha_bind_t;

// The passes of LLDrawPoolAlpha::renderAlpha the multi-draws may take (it decides which one a pass is); the
// statistics are kept per kind
enum EFSGDDAlphaPass
{
    FS_GDD_ALPHA_PASS_NONE = -1,    // stays stock: HUDs, impostors, probes, depth of field, the WBOIT residual,
                                    // FSRenderAlphaPlainCorePrepass's depth pass
    FS_GDD_ALPHA_PASS_FORWARD = 0,  // the plain sorted pass, rigged or not
    FS_GDD_ALPHA_PASS_PREPASS,      // hybrid OIT, FSRenderAlphaCorePrepass: depth only (fs_hair_pass 4)
    FS_GDD_ALPHA_PASS_CORE,         // hybrid OIT: the solid cores (fs_hair_pass 1)
    FS_GDD_ALPHA_PASS_FRINGE,       // hybrid OIT: the fringe drawn sorted, when the WBOIT targets can't be had (2)
    FS_GDD_ALPHA_PASS_SPLAT,        // FSRenderAlphaVBOIT splat, of the WBOIT pass or the hybrid's fringe (2)
    FS_GDD_ALPHA_PASS_ACCUMULATE,   // the VBOIT accumulation, of the WBOIT pass or the hybrid's fringe (2)
    FS_GDD_ALPHA_PASS_DEPTH,        // depth only: the hybrid's depth pass (fs_hair_pass 3) and its WBOIT depth phase
    FS_GDD_ALPHA_PASS_COUNT
};

// renderAlpha's rule for the draws the WBOIT accumulation, its depth phase and the hybrid OIT's core and prepass
// take: plain source-over blending, and a legacy material only in blend mode. The residual phase draws the rest.
bool fsGDDAlphaAccumulated(const LLDrawInfo& params);

// LLDrawPoolAlpha::renderAlpha, before its group loop. False when the pass stays stock: the feature off, or
// a pass it doesn't take (the caller passes FS_GDD_ALPHA_PASS_NONE for those, and doesn't call this);
// simple and fullbright are the pass's stock programs, which must be gDeferredAlphaProgram and
// gDeferredFullbrightAlphaMaskAlphaProgram. alpha_s/alpha_d: the pass's alpha blend factors, minimum_alpha
// what the pass sets on its programs.
// no_discard: FSRenderAlphaRiggedNoDiscard, the rigged pass may draw the draws that could never fail the alpha test
// with the program built without it (FSAvatarAlpha::noDiscardDraw), as the stock loop does.
// color_s/color_d: the colour blend factors of every draw it takes (the WBOIT accumulation's ONE, ONE in the
// accumulation and splat), plain source-over otherwise.
// The splat (FS_GDD_ALPHA_PASS_SPLAT) is drawn with the copies of the stock programs' splat copies
// (fsGDDAlphaSplatPrograms); a draw whose slot has none is left to the stock loop. The splat and the accumulation
// are taken only while FSVBOIT::gpuDriven (GPU-driven drawing).
// hair: a pass of the hybrid OIT with a hair pass (LLDrawPoolAlpha::mHairPass not HAIR_OFF): only draws the stock
// loop splits (their program has fs_hair_pass) go into multi-draws, and every run's program gets the pass's
// fs_hair_pass at its bind (the caller's bind does it).
// accumulated_only: the loop draws only fsGDDAlphaAccumulated draws in this pass (the caller passes it for the hybrid
// OIT's passes); the others don't end a run.
bool fsGDDAlphaBeginPass(EFSGDDAlphaPass kind, bool rigged, LLGLSLShader* simple, LLGLSLShader* fullbright,
                         LLRender::eBlendFactor alpha_s, LLRender::eBlendFactor alpha_d, F32 minimum_alpha, bool no_discard,
                         LLRender::eBlendFactor color_s, LLRender::eBlendFactor color_d, bool hair, bool accumulated_only);
// Statistics: a group of particles in a pass taken, its draws drawn the stock way.
void fsGDDAlphaNoteParticles(size_t draws);
// A pass that isn't rigged, before its group loop: the draw lists of the groups the loop will come to, in its order
// (particle groups left out). Works out which of their draws go into multi-draws and uploads them all at once, so that
// groups drawn one after the other can share a multi-draw: the loop leaves the last run of a group pending
// (fsGDDAlphaFlush) unless something else is to be drawn before the next group's. The lists must stay as they are until
// the pass ends, and none may be empty.
// builds: what it got ready, one for each list, to give back when a later pass of the same view has the same lists (else
// empty): it then needn't look them up again.
void fsGDDAlphaPrepare(const std::vector<const std::vector<LLPointer<LLDrawInfo>>*>& groups, std::vector<void*>& builds);
// After fsGDDAlphaPrepare: queues the draws of the list at index, in place of the group loop, if all it has for this
// pass are commands (or nothing). False when the loop has to go through the group. glow_free: the pass queues glow, so
// only a list whose draws have none.
bool fsGDDAlphaQueueWhole(size_t index, bool glow_free, const fs_gdd_alpha_bind_t& bind);
// Before a group's draw loop: works out which of its draws go into multi-draws, and uploads them (fsGDDAlphaPrepare did, unless the pass is rigged). True if
// any does. palettes_moved: the palette buffer got new storage meanwhile, so a palette range the stock loop
// remembers as bound (its last avatar and mesh) is gone.
bool fsGDDAlphaBeginGroup(const std::vector<LLPointer<LLDrawInfo>>& draws, bool& palettes_moved);
// The command of the group's draw at index, or -1 when the stock loop draws it.
S32 fsGDDAlphaCommand(size_t index);
// In the group's draw loop, in place of the stock draw: adds the command to the pending run, drawing that
// first if this one can't extend it.
void fsGDDAlphaQueue(S32 command, const fs_gdd_alpha_bind_t& bind);
// Draws the pending run (before a stock draw or the glow of a group, at the end of a rigged group's loop and at the end
// of the pass). Leaves its program bound.
void fsGDDAlphaFlush(const fs_gdd_alpha_bind_t& bind);
// After a true fsGDDAlphaBeginGroup: when every draw the pass doesn't skip is a command, and all belong to one wearer
// (or none), the last of those draws, and how many there are; else nullptr. The caller may then queue them all with
// fsGDDAlphaQueueGroup instead of walking the draws.
LLDrawInfo* fsGDDAlphaWholeGroup(U32& commands);
void fsGDDAlphaQueueGroup(const fs_gdd_alpha_bind_t& bind);
void fsGDDAlphaEndPass();

#endif // FS_GPUDRIVENALPHA_H
