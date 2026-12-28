/**
 * @file fslowresparticles.h
 * @brief Off-screen low resolution particles (FSRenderLowResParticles)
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

#ifndef FS_LOWRESPARTICLES_H
#define FS_LOWRESPARTICLES_H

#include "stdtypes.h"

class LLGLSLShader;

// Off-screen particles after Cantlay, "High-Speed, Off-Screen Particles" (GPU Gems 3 ch. 23).
// In-world particles are fill bound: thick smoke stacks dozens of large quads on a pixel, each
// paying for the lit alpha shader and, as every particle buffer has glow data, the glow pass.
// With FSRenderLowResParticles on, the post-water alpha pool of the main view draws them like this:
//
//  1. The pool's usual passes (sorted, WBOIT, VBOIT or hybrid OIT) skip the colour draws of
//     particle groups whose blend function doesn't read the destination (nearly all; the rest stay
//     in place at full resolution). Depth only passes keep them.
//  2. Low resolution layer (1/FSRenderLowResParticlesDivisor of the screen on each axis): its depth
//     is the furthest of each block of the current depth buffer (opaque scene, plus whatever alpha
//     wrote depth: rigged alpha, the hybrid OIT's cores). Furthest, not nearest as Cantlay: a texel
//     covering a silhouette keeps the particles in front of the far side, so its colour is right for
//     the far pixels; the near pixels disagree with it and are fixed in step 4. Nearest would lose
//     the particles behind a thin near object for the whole block instead. The particles draw into
//     it with their own blend function on colour and the same destination factor on alpha, which
//     starts at 1: rgb ends up the particles' premultiplied colour, a the transmittance of the
//     background. Their glow goes into a second attachment, added.
//  3. Composite at full resolution: each pixel takes the bilinear neighbours whose block depth is
//     close to its own depth (nearest-depth upsampling), and the scene becomes
//     scene * transmittance + colour, the glow in the screen's alpha dimmed and added to likewise.
//  4. Edge pixels (no neighbour close in depth, with particles near) get the particles drawn again at
//     full resolution, as the stock pass would, only there: a depth buffer cleared to the near plane
//     holds the scene depth on those pixels alone, so the depth test rejects every other one early.
//
// Ordering: the layer is composited at the end of the pool's colour passes, so particles are drawn
// over the pool's other non-depth-writing alpha in every mode. A particle behind a window shows in
// front of the glass instead of tinted by it; alpha that writes depth (rigged alpha, the hybrid OIT's
// solid cores) still hides the particles behind it. With WBOIT and VBOIT the particles were blended
// with the other layers as a weighted average anyway, not in order. Folding the layer into the WBOIT
// accumulation would need a depth for its weight per pixel, which a premultiplied layer doesn't have.
//
// Differences from the stock picture besides the order: the glow behind additive particles is not
// dimmed by them (the layer has one transmittance, the colour's); glow of earlier particles is not
// dimmed by later ones; particles thinner than a low resolution texel can flicker or vanish; soft
// particles fade against the block's furthest depth (step 2's buffer, which includes depth writing
// alpha) instead of the pre-alpha copy, except on edge pixels. No temporal accumulation.
//
// Always on while the setting is: the particle coverage estimate (fsparticlerender.cpp) is gathered
// while drawing and only with the GPU timings on, too late and too rare to gate the frame it
// measures. The fixed cost is three full screen passes (two at full resolution, cheap) plus one
// at low resolution, and only on frames with a particle group in view; the pool gets the stock path
// when there is none. Main view only (not probes, mirrors, impostors, HUDs, avatar only snapshots,
// wireframe). Any failure (shaders, targets) leaves the stock path.
// Main thread only, like the rest of the render pipeline.
namespace FSLowResParticles
{
    // LLDrawPoolAlpha's mode for a renderAlpha pass
    enum EMode : S32
    {
        OFF = 0,    // stock
        SKIP,       // the pool's own passes: layer draws of particle groups are left to the layer
        LAYER,      // only the layer draws of particle groups, into the low resolution target
        EDGE,       // only the layer draws of particle groups, full resolution, edge pixels only
    };

    // Shaders, from LLViewerShaderMgr::loadShadersDeferred (unloaded first); optional
    void loadShaders(bool success, S32 shader_level);
    void unloadShaders();

    // Targets, with the screen buffers (LLPipeline::releaseScreenBuffers) and when the setting is off
    void releaseTargets();

    // Whether a particle draw with this blend function (LLRender::eBlendFactor values) can go into the
    // layer: the source factor and the destination factor don't read the destination, and the
    // destination factor is one number for every channel
    bool layerDraw(U32 src, U32 dst);

    // Start of the post-water alpha pool: whether its particles take the low resolution path this
    // frame. above_water as renderAlpha decides it. Allocates the targets. False: the stock path.
    bool beginPool(bool above_water);

    // The low resolution layer: bound, its depth and clears in; the soft particle fade reads its depth.
    // False (nothing bound) if it can't be drawn now.
    bool beginLayer();
    // A program bound in the layer pass: screen_res for the layer, back at endLayer
    void noteProgram(LLGLSLShader& shader);
    // Around the glow draws of the layer pass: true writes the glow attachment, false the colour one
    void glowTarget(bool glow);
    // The layer pass is over: back to the screen
    void endLayer();

    // Full resolution: the edge mask's depth, the composite of the layer over the screen, then the
    // edge target stays bound (screen colour, the mask's depth) for the edge pass. False: nothing
    // was composited and nothing is bound; the caller then draws the particles at full resolution
    // on the screen instead (the EDGE pass without the mask is the stock draw).
    bool beginEdge();
    // The edge pass is over: back to the screen
    void endEdge();
}

#endif // FS_LOWRESPARTICLES_H
