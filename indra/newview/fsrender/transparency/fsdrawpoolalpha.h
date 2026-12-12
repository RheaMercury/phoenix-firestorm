/**
 * @file fsdrawpoolalpha.h
 * @brief What lldrawpoolalpha.cpp and fsdrawpoolalpha.cpp share: the lazy preparation of the alpha programs
 * and the pre-water pool's early out.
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

#ifndef FS_DRAWPOOLALPHA_H
#define FS_DRAWPOOLALPHA_H

#include "stdtypes.h"

#include <optional>

class LLDrawInfo;
class LLGLDisable;
class LLGLSLShader;

// Defined in lldrawpoolalpha.cpp: the stock preparation of an alpha program for a pass. rigged_too false: without
// its rigged variant (fs_prepare_on_bind)
void prepare_alpha_shader(LLGLSLShader* shader, bool deferredEnvironment, F32 water_sign, bool rigged_too = true);

// Lazy preparation (fsdrawpoolalpha.cpp)
extern U32 sFSPrepPass;         // the pass in progress, 0 outside one
extern U32 sFSPrepPassCounter;
extern F32 sFSPrepWaterSign;
void fs_mark_for_prepare(LLGLSLShader* shader);
// deferredEnvironment as the stock preparation of this program had it: false for the glow programs only
void fs_prepare_on_bind(LLGLSLShader& shader, bool deferredEnvironment);
// FSPerfGPUDrivenAlpha: its copies of the stock alpha programs, marked as renderPostDeferred marks those
void fs_mark_gdd_alpha_programs_for_prepare();

// Lazy preparation: marked in renderPostDeferred, prepared at their first bind in the pass (fs_prepare_on_bind)
struct FSPrepPassScope
{
    U32 mOuterPass = sFSPrepPass;
    F32 mOuterSign = sFSPrepWaterSign;
    FSPrepPassScope(F32 water_sign)
    {
        sFSPrepPass = ++sFSPrepPassCounter;
        if (sFSPrepPass == 0)
        {
            sFSPrepPass = ++sFSPrepPassCounter;
        }
        sFSPrepWaterSign = water_sign;
    }
    ~FSPrepPassScope()
    {
        sFSPrepPass = mOuterPass;
        sFSPrepWaterSign = mOuterSign;
    }
};

// Whether renderAlpha would draw any group of this pass: the same rejection test it applies
// (outside HUDs) to the alpha and rigged alpha groups, before anything else about the group
bool fs_alpha_groups_on_side(bool above_water);

// Soft particles (FSRenderSoftParticles): set by renderAlpha for the group being drawn, read by renderEmissives
extern bool sFSSoftOn;      // the setting, for this renderAlpha call
extern bool sFSSoftGroup;   // the group is in-world particles and the pass can fade them

// renderPbrEmissives and renderRiggedPbrEmissives: face culling stays off across consecutive double sided draws
void fs_double_sided_cull(LLDrawInfo* draw, std::optional<LLGLDisable>& double_sided_cull);

// The end of renderAlpha's loop over the groups (FSPerfGPUDrivenAlpha, FSRenderCheapAvatarAlpha)
void fs_end_alpha_pass(bool fs_gdd);

// FSRenderVRSRiggedAlpha (fsvrs.cpp): a rigged colour pass of the main view shaded at 2x2, full
// rate again when this scope ends
struct FSVRSRiggedScope
{
    bool mOn;
    ~FSVRSRiggedScope();
};

#endif // FS_DRAWPOOLALPHA_H
