/**
 * @file fsspd.h
 * @brief FSPerfSinglePassDownsample: mip chains built in one compute dispatch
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

#ifndef FS_SPD_H
#define FS_SPD_H

#include "stdtypes.h"

class LLGLSLShader;
class LLRenderTarget;

// After AMD's FidelityFX Single Pass Downsampler (SPD, https://gpuopen.com/fidelityfx-spd/): a chain of reduced
// levels, each half the one before, built by one compute dispatch (fsSinglePassDownsampleC.glsl) instead of a
// draw or dispatch per level with a full pipeline drain between each. Every group reduces a 64x64 tile through six
// levels in shared memory; the last group to finish does the rest. With fewer than 12 image units (8 on many
// drivers) a long chain takes a second, tiny dispatch for the last levels.
//
// Used for (FSPerfSinglePassDownsample, OpenGL 4.3):
//  - the screen-space reflections' Hi-Z pyramid (LLPipeline::buildHiZBuffer): the nearest depth of the staged
//    scene, same values as hiZReduceF.glsl makes. A depth texture can't be written by a compute shader, so the
//    levels after the first go into an R32F texture of their own, which the trace reads (screenSpaceReflUtil.glsl);
//  - the luminance map's mips for the auto exposure (LLPipeline::generateLuminance), the mean, in place of
//    glGenerateMipmap.
// Every caller keeps its own chain for when this is off or can't run.
namespace FSSPD
{
    enum EOp
    {
        OP_MIN = 0,
        OP_MAX = 1,
        OP_MEAN = 2,    // power of two sizes only
    };

    // What a level whose source has an odd width or height takes in besides each texel's 2x2 (fsSinglePassDownsampleC.glsl)
    enum ERule
    {
        RULE_PLAIN = 0,         // nothing (power of two sizes)
        RULE_ODD_OVERLAP = 1,   // every texel the next column or row as well (hiZReduceF.glsl)
    };

    // The setting is on and the driver can (OpenGL 4.3 compute)
    bool enabled();

    // Reduces level src_lod of texture src (width x height there; a depth texture when src_is_depth) into levels
    // successive levels of the R32F (or with half_float R16F) texture dst, the first of them at dst_level. dst may
    // be src, at levels after src_lod. False when off or the driver can't, leaving dst as it was.
    bool reduce(U32 src, bool src_is_depth, S32 src_lod, U32 width, U32 height, U32 dst, S32 dst_level, U32 levels,
                EOp op, ERule rule, bool half_float);

    // The SSR Hi-Z pyramid of the scene map's depth (levels 1 to mip_levels - 1). False leaves it to the stock level-by-level chain.
    bool buildSSRHiZ(U32 depth_tex, U32 width, U32 height, U32 mip_levels);
    // The stock chain built the depth's own levels: the trace reads those
    void invalidateSSRHiZ();
    // While an SSR trace program is bound: whether it reads its Hi-Z levels after the first from here (fs_hiz_spd)
    // and those levels on their texture unit, for a scene map of width x height
    void bindSSRHiZ(LLGLSLShader& shader, U32 width, U32 height);

    // The mips of a power of two R16F render target's colour (the luminance map), as glGenerateMipmap would make
    // them. False when off or the driver can't: the caller generates them.
    bool generateMeanMips(LLRenderTarget& rt);

    void releaseGL();
}

#endif // FS_SPD_H
