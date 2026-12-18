/**
 * @file fsframebudget.h
 * @brief FSRenderFrameBudget: holds the frame rate target by lowering the cost of render passes step by
 * step, before dynamic resolution lowers the resolution.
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

#ifndef FS_FRAMEBUDGET_H
#define FS_FRAMEBUDGET_H

#include "stdtypes.h"

#include <string>

// The quality knobs the budget may turn down, in the order they go down: least visible first. Each user
// setting is the ceiling: the budget only ever takes some of it away, and gives it back when there is room.
// Each knob has its own on/off setting (FSRenderFrameBudget<name>, all on by default).
enum class FSBudgetKnob : U8
{
    ProbeRefreshInterval,       // RenderReflectionProbeRefreshFrameInterval: complete probes refresh less often
    FarCascadeInterval,         // FSRenderShadowFarCascadeInterval: the far sun cascades re-render less often (still)
    ProjectorShadowInterval,    // FSRenderSpotShadowUpdateInterval: unchanged projector shadows re-render less often
    PointShadowFaces,           // FSRenderLocalLightShadowFacesPerFrame
    SpotVolumetricSteps,        // FSRenderSpotVolumetricSteps
    UnderwaterRaySteps,         // FSRenderUnderwaterRaysSteps
    SunRaySteps,                // FSRenderSunRaysSteps
    IndirectSteps,              // the half resolution GI and bent normal walk's steps per direction (8)
    GlowIterations,             // RenderGlowIterations
    MirrorUpdateRate,           // RenderHeroProbeUpdateRate: mirrors update less often
    SSRGlossySamples,           // RenderScreenSpaceReflectionGlossySamples
    SSRIterations,              // RenderScreenSpaceReflectionIterations
    COUNT
};

// How it decides. FSDynamicResolution's timer measures the scene's GPU time, the CPU time over the same
// span and the frame interval, and tells a GPU bound frame from a CPU bound one (see fsdynamicresolution.cpp);
// it calls update() with them once a frame, while either feature is on. The knobs that are on go down one
// level at a time, round robin in the order above (every knob to 75% of its setting, then 50%, then 35%; an
// interval to 1.33, 2 and 2.9 times), while the frame is over the target and the GPU is what holds it back,
// two steps at once when it is well over; they come back in reverse when the GPU has clear headroom, or
// after a long CPU bound stretch (where the GPU's real cost hides behind the CPU). A level only changes what
// a pass does this frame: no reallocation, no shader rebuild, no hitch. With dynamic resolution also on, the
// resolution only goes down once every knob is at its lowest, and the knobs only come back once the
// resolution is full again.
// Off (the default), every apply returns the user's value and nothing else runs.
namespace FSFrameBudget
{
    bool enabled();

    // A count a pass uses (steps, samples, iterations, faces): the user's, reduced by the knob's level,
    // never below minimum (nor above the user's)
    S32 apply(FSBudgetKnob knob, S32 user_value, S32 minimum);
    // An interval in frames: the user's, lengthened by the knob's level, never above maximum
    S32 applyInterval(FSBudgetKnob knob, S32 user_value, S32 maximum);

    // Every knob that is on is at its lowest: dynamic resolution may lower the resolution
    bool exhausted();

    // From FSDynamicResolution::beginScene, once a main view frame, with its smoothed timings (ms)
    void update(F32 gpu_ms, F32 cpu_ms, F32 frame_ms, U32 samples, F32 budget_ms, bool gpu_bound,
                bool resolution_reduced, F64 now);

    // Back to full quality (turned off, or the timings no longer mean anything)
    void reset();

    // The knobs' current levels, for the log
    std::string describe();
}

#endif // FS_FRAMEBUDGET_H
