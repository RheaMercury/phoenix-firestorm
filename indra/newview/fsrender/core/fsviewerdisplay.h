/**
 * @file fsviewerdisplay.h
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

#ifndef FS_VIEWERDISPLAY_H
#define FS_VIEWERDISPLAY_H

#include "llfasttimer.h"

// FSPerfProfileLogInterval: the main thread's render phases as block timers, so the
// profile log's "Render breakdown" line shows where display() spends the frame. Per phase only:
// each costs two clock reads a frame.
// Defined in fsviewerdisplay.cpp, used in llviewerdisplay.cpp.
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_PICK;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_DYNAMIC_TEXTURES;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_HERO_PROBES;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SCENE_UPDATE;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UPDATE_GEOM;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_CULL;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SUN_SHADOW;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_IMPOSTORS;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UPDATE_IMAGES;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_STATESORT;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SKY;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_GBUFFER;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_LIGHTING;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_ALL;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_FINALIZE;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_HUD;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_3D;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_UI_2D;
extern LLTrace::BlockTimerStatHandle FTM_FS_RENDER_SWAP;

namespace FSViewerDisplay
{
    // display(), first thing: FSRenderFSRFrameGen's held frame on the loading screens, FSRenderFSR's prewarm
    void beginDisplay();
    // display(), "Update Images": the texture decode time this frame, raised with a backlog or on teleport arrival
    void adjustImageDecodeTime(F32& max_image_decode_time);
    // display(), before the deferred lighting: the screen-space reflections
    void renderSSR();
    // display_cube_face(): the probe face's G-buffer, restored or rendered (FSPerfProbeRelight)
    void renderCubeFaceGeom();
    // swap(), after the buffers swapped: FSRenderMaxFramesQueued
    void afterSwap();
}

#endif // FS_VIEWERDISPLAY_H
