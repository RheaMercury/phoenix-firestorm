/**
 * @file fspostchain.h
 * @brief The post processing chain of the main view, stage by stage (LLPipeline::renderFinalize).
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

#ifndef FS_POSTCHAIN_H
#define FS_POSTCHAIN_H

#include "stdtypes.h"

class LLPipeline;
class LLRenderTarget;

// What LLPipeline::renderFinalize did in one 400 line function, as the stages it runs in order:
//
//   prepareHDRScene     the HDR scene made ready for tone mapping: TAA resolve and the overlays held back
//                       for it, the scene and Hi-Z for next frame's SSR, light rays, volumetrics, dust,
//                       bloom, luminance, exposure, the lens flare's sun measure (or, for an avatars only
//                       snapshot, its black or matte pass)
//   toneMap             CAS before or after anti-aliasing, the vignette in the tone mapper, tone mapping
//                       (gamma correction only without HDR)
//   glowAndDepthOfField
//   antiAlias           FXAA or SMAA (TAA did it already), sharpening after anti-aliasing
//   finishingEffects    lens effects, RLVa's sphere, vignette, the snapshot frame
//   visualize           RenderBufferVisualization and the point light shadow atlas debug
//   present             to the window: dynamic resolution's upscale, debanding, the depth the UI tests against
//   overlays            snapshot guides, focus point, physics shapes
//
// The chain object lives for one frame and carries what the stages decide for the ones after them (the
// ping-pong source and target, whether TAA anti-aliased, where CAS runs...). The planned upscaler (FSR) goes
// between antiAlias and finishingEffects; frame generation after present.
class FSPostChain
{
public:
    // LLPipeline::renderFinalize
    static void render(LLPipeline& pipe);

private:
    explicit FSPostChain(LLPipeline& pipe) : mPipe(pipe) {}

    void run();
    void prepareHDRScene();
    void toneMap();
    void glowAndDepthOfField();
    void antiAlias();
    void finishingEffects();
    void visualize();
    void present();
    void overlays();

    LLPipeline& mPipe;

    bool mHDR = false;
    S32 mAvatarPass = 0;            // LLPipeline::AVATAR_ONLY_*
    bool mAvatarsOnly = false;      // an avatars only snapshot pass: glow, bloom, rays, DoF, AA, lens effects, vignette skipped
    LLRenderTarget* mToneMapSource = nullptr;
    bool mTAADone = false;          // FSRenderTAA resolved: it replaces FXAA and SMAA
    bool mCASLate = false;          // FSRenderCASAfterAA: sharpen after anti-aliasing

    // the ping-pong pair through glow, DoF and anti-aliasing
    LLRenderTarget* mSource = nullptr;
    LLRenderTarget* mTarget = nullptr;
};

#endif // FS_POSTCHAIN_H
