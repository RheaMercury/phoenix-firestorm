/**
 * @file fsmeshlodrebuild.h
 * @brief Rebuilds broken low levels of detail of static meshes locally from a better one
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

#ifndef FS_MESHLODREBUILD_H
#define FS_MESHLODREBUILD_H

#include "stdtypes.h"

class LLVolumeParams;

// FSMeshLODRebuild
//
// Many mesh creators ship near empty or collapsed low levels of detail to cut land impact, so their
// meshes turn into spikes or vanish at a distance. With the setting on, a static (unrigged) mesh LOD that
// looks broken is replaced, for display only, by one simplified from the best LOD of the same mesh the
// viewer already has: in memory, or in the local mesh cache. Nothing is fetched for it. Land impact,
// physics and the asset are untouched.
//
// LLMeshRepository::notifyMeshLoaded reports each LOD that arrives (main thread). It and the lower LODs
// already loaded become candidates; once a frame the biggest on screen are judged against the best
// source and the broken ones go to a worker thread, which loads the result from the disk cache or
// simplifies the source's faces (a copy, never the live volume) with meshoptimizer. The finished faces
// are swapped into the LOD's shared volume on the main thread and the objects showing it rebuild.
// Turning the setting off puts the original faces back into the volumes still in use.
class FSMeshLODRebuild
{
public:
    // The setting. Main thread.
    static bool isEnabled();

    // LLMeshRepository::notifyMeshLoaded, main thread, after the LOD's faces went into its volume.
    // pixel_area: the largest screen area among the objects that waited for it, to do those first.
    static void onLODLoaded(const LLVolumeParams& mesh_params, S32 lod, F32 pixel_area);

    // Once a frame on the main thread: applies finished jobs, starts new ones, logs stats.
    static void onFrame();

    // Before the volume manager is cleaned up.
    static void cleanup();
};

#endif // FS_MESHLODREBUILD_H
