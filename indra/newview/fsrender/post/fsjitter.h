/**
 * @file fsjitter.h
 * @brief The main camera's sub-pixel jitter for FSR (FSRenderFSR), and what a jittered frame needs around it.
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

#ifndef FS_JITTER_H
#define FS_JITTER_H

#include "stdtypes.h"

class LLGLSLShader;
class LLRenderTarget;
class LLVertexBuffer;

extern LLGLSLShader gFSJitterOverlayDepthProgram; // fsJitterOverlayDepthF.glsl
extern LLGLSLShader gFSJitterDepthCopyProgram;    // fsJitterDepthCopyF.glsl

// While FSR upscales (FSRenderFSR), the main camera's projection is moved by a different sub-pixel offset each frame
// (fsr3gl's Halton sequence and phase count for the render to display ratio, FSFSR::nextJitter), so FSR can
// accumulate detail finer than one sample per render pixel. The offset lives only in what reaches the GPU
// (FSTAAJitter, fstaajitter.h); culling, picking and the rest of the CPU maths see the plain projection.
//  - Textures: the material shaders sample with a negative LOD bias while the jitter is on (FSFSR::lodBias).
//  - The scene right before the blended alpha is copied for FSR's reactive mask (FSRenderFSRReactive).
//  - Selection highlights, "Highlight Transparent" and the debug displays are held back from the main view's alpha
//    pass and drawn after FSR's reactive mask, with the jitter, so FSR accumulates them like the scene.
//  - What is drawn after the present unjittered (selection and hover outlines, parcel lines, beacons, name tags,
//    physics shapes) tests against a steadied depth built from the jittered one (PresentedDepthScope): against the
//    jittered depth, their edges flickered with the jitter.
//
// Snapshots, avatars only snapshots, reflection probes, mirrors, impostors, HUDs and the UI are never jittered.
// Main thread only. Without FSR nothing is allocated and nothing is jittered: every entry point returns after a
// cached bool read.
namespace FSJitter
{
    // display(), once a frame once the screen targets are sized: whether the jitter runs this frame (FSR wants it,
    // HDR, not a snapshot) and this frame's offset.
    void beginFrame(const LLRenderTarget& screen);
    bool frameActive();

    // The jitter on for its lifetime, when main_view (the pipeline's test for the main camera's own passes) and the
    // jitter runs this frame. The first one of a frame also takes the camera's matrices (FSFrameData).
    class JitterScope
    {
    public:
        explicit JitterScope(bool main_view);
        ~JitterScope();
        JitterScope(const JitterScope&) = delete;
        JitterScope& operator=(const JitterScope&) = delete;
    private:
        bool mOn;
    };

    // renderGeomPostDeferred, main view, right before the blended alpha (screen bound as target): the scene as it is
    // now, for FSR's reactive mask. Only while that mask is on.
    void capturePreAlpha(LLRenderTarget& screen, bool main_view);
    // The scene before blended alpha, copied this frame (capturePreAlpha), or null
    LLRenderTarget* preAlphaThisFrame();

    // Selection highlights, "Highlight Transparent" and the debug displays: in a jittered frame the main view holds
    // them back from its alpha pass, and renderFinalize draws them into the HDR scene after FSR's reactive mask
    // (fs_render_held_overlays).
    //
    // renderGeomPostDeferred, main view: start holding them back (true when it does; also returns true in
    // dropped_stale when the last frame's were never drawn), and stop at its end.
    bool beginDeferOverlays(bool main_view, bool& dropped_stale);
    void endDeferOverlays();
    // While the main view's alpha pass holds them back: LLDrawPoolAlpha notes "Highlight Transparent" instead of
    // drawing it
    bool deferringOverlays();
    void noteDebugAlphaDeferred();
    // renderFinalize: whether this frame's were held back, taking them (and whether "Highlight Transparent" was among
    // them)
    bool takeDeferredOverlays(bool& debug_alpha);

    // renderFinalize: the depth the present will write (the depth before alpha when name tags ignore alpha), its size
    // and the screen triangle. The first PresentedDepthScope that is on builds the steadied depth from it; a frame
    // with nothing drawn against it builds nothing.
    void setPresentedDepthSource(LLRenderTarget& present_depth, U32 width, U32 height, LLVertexBuffer* screen_triangle);

    // Selection and hover outlines, beacons, parcel lines, name tags and physics shapes are drawn after the present,
    // never jittered, but tested against the depth the present wrote: the jittered scene depth, so an outline
    // flickered along its own object's edge. For their duration this puts this frame's steadied depth into the bound
    // framebuffer's depth and puts the framebuffer's own depth back after, exactly (a GPU copy of it is kept). Does
    // nothing unless the jitter ran this frame and the steadied depth could be built.
    class PresentedDepthScope
    {
    public:
        // replace: the steadied depth in place of the framebuffer's everywhere (render_hud_elements: nothing has
        // written a depth of its own since the present). Otherwise only where it is nearer, so what was drawn over
        // the world since (HUDs, the physics shapes) keeps its depth.
        // wanted: false when the caller draws nothing that tests against it this frame (nothing is built or written)
        explicit PresentedDepthScope(bool replace = false, bool wanted = true);
        ~PresentedDepthScope();
        PresentedDepthScope(const PresentedDepthScope&) = delete;
        PresentedDepthScope& operator=(const PresentedDepthScope&) = delete;
    private:
        bool mOn;
    };
    // Debug beacons were added (LLViewerObjectList::addDebugBeacon), until render_ui_3d drew them
    void noteBeacon();
    bool beaconsPending();
    void beaconsDrawn();

    // The render targets go (resize, shader reload, shutdown).
    void release();
}

#endif // FS_JITTER_H
