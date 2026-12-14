/**
 * @file fsdeepsnow.h
 * @brief Weather: deep snow, a raised layer of lying snow around the user's avatar
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#ifndef FS_DEEPSNOW_H
#define FS_DEEPSNOW_H

#include "fsweathermath.h"
#include "llrendertarget.h"
#include "llsingleton.h"
#include "v3math.h"
#include "v4math.h"

class LLCamera;
class LLGLSLShader;

// Deep snow: real geometry, a square grid of N x N cells around the user's avatar (fsweather::deepSnowGrid: N by
// FSWeatherQuality, the reach by FSWeatherDeepSnowRange), raised above the roof map's top surface by the lying snow and
// pressed down by the trail map, drawn into the G-buffer opaque, PBR or legacy as the surface under each pixel is
// written (a copy of the G-buffer's normal target, taken just before the draw, holds that surface's flag). Two passes a
// frame:
//   update(): the edge field (two full-screen draws at the roof map's size into R16F targets, fsDeepSnowNodeF.glsl passes
//     0 and 1: where the layer must end per roof map texel, then the smoothed signed distance to it, world-fixed as the
//     map's texels are), then the node pass, once a frame right after FSSnowTrails::render in display() (its inputs, the roof map,
//     snow memory and trail map, are drawn there; and it runs outside the G-buffer pass, whose shading rate image
//     would coarsen a full-screen pass into a small target). One full-screen draw into an (N+1)^2 RGBA32F target,
//     one texel per grid node (fsDeepSnowNodeF.glsl): r the height above the surface (-1: invalid), g the surface
//     (agent z), b, a the surface's slope dz/dx, dz/dy.
//   render(): the grid, at the end of LLPipeline::renderGeomDeferred, one glDrawArrays of N x N x 6 vertices with
//     no vertex buffer (fsDeepSnowV.glsl, fsDeepSnowF.glsl). Main view only: never in shadows, the roof map, cube
//     snapshots, reflections or impostors.
// Runs while weather, lying snow and FSWeatherDeepSnow are on, snow lies, the roof map and snow memory are valid,
// the avatar is in the world and the G-buffer's normals are HDR (the deep snow mark needs their precision).
// Otherwise nothing is drawn, and with a setting off nothing is allocated.
//
// In a shader (after bindUniforms):
//   uniform vec4 fs_deep_rect;  // xy: the grid's centre (agent space), z: its reach (half side, m), w: 1 when drawn
//                               // this frame, 0 otherwise
//   uniform vec4 fs_deep_maps;  // the square inside both the roof map and the snow memory: xy min, xy max (agent space)
//   uniform vec4 fs_deep_lattice; // where the nodes lie: N/2, the centre's phase per axis, the fine cell (m)
//   The pixels it drew carry the deep snow mark in the G-buffer flag (fs_deep_snow_mark, fsDeepSnowUtilF.glsl).
class FSDeepSnow : public LLSingleton<FSDeepSnow>
{
    LLSINGLETON_EMPTY_CTOR(FSDeepSnow);

public:
    // The node pass, once a frame from display() for the main view
    void update();
    // The grid into the bound G-buffer, from renderGeomDeferred; a no-op unless update() drew the nodes this frame
    void render(LLCamera& camera);
    // The grid was drawn into this frame's G-buffer
    bool active() const;
    // fs_deep_rect, fs_deep_maps, fs_deep_lattice
    void bindUniforms(LLGLSLShader& shader);
    // fs_deep_lattice (fsDeepSnowUtilF.glsl): where the nodes lie (fs_deep_node_xy, fs_deep_metric_cell)
    void bindLattice(LLGLSLShader& shader) const;
    // The GL objects (a setting off, context loss); allocated when next drawn
    void release();

private:
    // Copies the bound G-buffer's normal target (attachment 2) to mBelow; false without a copy this frame
    bool copyBelow();

    LLRenderTarget mNodes;
    LLRenderTarget mEnd;       // the edge field's mask, one texel per roof map texel (R16F, 1 where the layer ends)
    LLRenderTarget mEdge;      // the edge field, the signed distance (m) to the layer's end (R16F, read bilinearly)
    LLRenderTarget mBelow;     // the G-buffer's normal target before the grid draw: each pixel's flag below the layer
    U32 mVAO = 0;              // empty: the grid's vertices come from gl_VertexID
    bool mFailed = false;      // allocation failed: not tried again until released
    fsweather::DeepSnowGrid mGrid { 0, 0.f };
    LLVector3 mCentre;         // agent space as of the node pass, snapped to whole fine cells in global coordinates
    S32 mPhase[2] { 0, 0 };    // the centre's global fine cell index mod 16, per axis (fsweather::deepSnowPhase)
    LLVector4 mMaps;           // agent space, as of the node pass
    U32 mNodesFrame = 0;       // gFrameCount of the last node pass, 0 for none
    U32 mDrawnFrame = 0;       // gFrameCount of the last grid draw, 0 for none
};

#endif // FS_DEEPSNOW_H
