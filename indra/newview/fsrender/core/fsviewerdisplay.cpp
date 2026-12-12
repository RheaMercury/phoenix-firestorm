/**
 * @file fsviewerdisplay.cpp
 * @brief Firestorm's steps in llviewerdisplay.cpp's frame, and its render phase block timers. Moved from llviewerdisplay.cpp (2026-12-11), code unchanged.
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

#include "llviewerprecompiledheaders.h"

#include "fsrender/core/fsviewerdisplay.h"

#include "fsglstream.h"
#include "fsrender/lighting/fsproberelight.h"
#include "fsrender/post/fsfsr.h"
#include "llagent.h"
#include "llapp.h"
#include "llstartup.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerdisplay.h"
#include "llviewertexturelist.h"
#include "pipeline.h"

// FSPerfProfileLogInterval: the main thread's render phases as block timers, so the
// profile log's "Render breakdown" line shows where display() spends the frame. Per phase only:
// each costs two clock reads a frame.
LLTrace::BlockTimerStatHandle FTM_FS_RENDER("FS Render");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_PICK("FS Render Pick");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_DYNAMIC_TEXTURES("FS Render Dynamic Textures");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_HERO_PROBES("FS Render Mirrors");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SCENE_UPDATE("FS Render Camera Env HUD Update");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UPDATE_GEOM("FS Render Update Geom");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_CULL("FS Render Cull");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SUN_SHADOW("FS Render Shadows");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_IMPOSTORS("FS Render Impostors");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UPDATE_IMAGES("FS Render Update Images");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_STATESORT("FS Render StateSort");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SKY("FS Render Sky");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_GBUFFER("FS Render GBuffer");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_LIGHTING("FS Render Lighting");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_ALL("FS Render UI and Post");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_FINALIZE("FS Render Finalize");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_HUD("FS Render HUD");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_3D("FS Render UI 3D");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_2D("FS Render UI 2D");
LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SWAP("FS Render Swap");

void FSViewerDisplay::beginDisplay()
{
    // FSRenderFSRFrameGen: a frame that draws into the back buffer without the frame points (teleport and
    // login screens) presents a real frame still held on the render thread first, before anything of it replays;
    // held on, it could fire between this frame's drawing and its swap. (No-op with nothing held.)
    if (gTeleportDisplay || LLStartUp::getStartupState() < STATE_STARTED || gDisconnected)
    {
        FSGLStream::flushScheduledOnRender();
    }
    // FSRenderFSR: its context (every FSR program, the frame generation ones too: about a second of shader builds)
    // made behind the loading screen, not in the first frames in world
    if (LLStartUp::getStartupState() >= STATE_WORLD_INIT && LLStartUp::getStartupState() < STATE_STARTED)
    {
        FSFSR::prewarm();
    }
}

void FSViewerDisplay::adjustImageDecodeTime(F32& max_image_decode_time)
{
    static constexpr size_t TEXTURE_BACKLOG_THRESHOLD = 64;
    if (gTextureList.getMainThreadBacklog() > TEXTURE_BACKLOG_THRESHOLD)
    {
        max_image_decode_time = llmax(max_image_decode_time, 0.005f);
    }
    if (gTeleportDisplay && gAgent.getTeleportState() == LLAgent::TELEPORT_ARRIVING)
    {
        // Only the arrival screen is drawn while ARRIVING, which exists to let the
        // destination's textures fetch, decode and upload. Frame time is not what
        // anyone is looking at, so spend it there.
        max_image_decode_time = 0.015f;
    }
}

void FSViewerDisplay::renderSSR()
{
    // GCP: the screen-space reflections, traced into the SSR buffer before the
    // lighting pass reads them; the scene they trace is copied at the end of the frame
    // (LLPipeline::renderFinalize)
    gPipeline.renderSSRTrace();
    // Not the care package's alpha pass: it wrote each transparent surface's reflection over
    // the SSR buffer, which only the opaque lighting reads, so the wall behind a glass pane
    // showed the glass's reflection (blurred to the wall's roughness, in the pane's dither
    // pattern) under the glass's own, a dark doubled copy that moved with the camera.
    // Transparent surfaces trace their own reflection in the forward alpha pass.
    //gPipeline.renderSSRAlpha();
    gPipeline.renderSSRWater();
    gPipeline.filterSSRBuffer();
}

// FSPerfProbeRelight: a reflection probe face whose scene hasn't changed takes its stored
// G-buffer and draws only the sky into it; a fully rendered one keeps its G-buffer for next time
void FSViewerDisplay::renderCubeFaceGeom()
{
    if (FSProbeRelight::restoreGBuffer(gPipeline.mRT->deferredScreen))
    {
        gPipeline.pushRenderTypeMask();
        gPipeline.andRenderTypeMask(LLPipeline::RENDER_TYPE_SKY, LLPipeline::RENDER_TYPE_WL_SKY, LLPipeline::RENDER_TYPE_CLOUDS,
                                    LLPipeline::END_RENDER_TYPES);
        gPipeline.renderGeomDeferred(*LLViewerCamera::getInstance());
        gPipeline.popRenderTypeMask();
    }
    else
    {
        gPipeline.renderGeomDeferred(*LLViewerCamera::getInstance());
        FSProbeRelight::storeGBuffer(gPipeline.mRT->deferredScreen);
    }
}

void FSViewerDisplay::afterSwap()
{
    // FSRenderMaxFramesQueued: without the render thread the swap just before this (swap()) ran here, on this thread
    // (with it, the render thread applies the limit after its own swap: fsrenderthread.cpp)
    if (!FSGLStream::isRecording())
    {
        static LLCachedControl<U32> max_queued(gSavedSettings, "FSRenderMaxFramesQueued", 2);
        FSGLStream::limitQueuedFrames(max_queued);
    }
}
