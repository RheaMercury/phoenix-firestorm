/**
 * @file fsproberelight.h
 * @brief Reflection probe faces relit from a stored G-buffer instead of rendered again (FSPerfProbeRelight)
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

#ifndef FS_PROBERELIGHT_H
#define FS_PROBERELIGHT_H

#include "stdtypes.h"

class LLReflectionMap;
class LLRenderTarget;

// Probe relighting from stored G-buffers, after McAuley, "Rendering the World of Far Cry 4" (GDC 2015).
//
// Every reflection probe face capture (display_cube_face) culls the scene, renders the probe's sun shadow,
// draws all opaque geometry into the G-buffer, then lights it (sun with shadow, sky and probe ambient, local
// lights) and draws the forward passes (alpha, water, fullbright, glow) on top. A probe is captured twice per
// refresh (six irradiance faces, then six radiance faces), and every probe is captured again whenever the sky
// changes or the sun moves on. In a static scene the opaque G-buffer of a face is the same every time: only
// the lighting differs.
//
// With FSPerfProbeRelight, the G-buffer of a fully rendered face (every colour attachment softenLight reads:
// albedo, material/ORM, normal, emissive when present, plus depth) is copied into per-probe storage at the
// capture resolution. The next capture of that face, if the scene the face sees has not changed, copies the
// stored G-buffer back instead of drawing the opaque pools, and puts every pixel that isn't opaque geometry
// (sky, sun, moon, clouds, nothing) back to the G-buffer clear (fsProbeRelightF.glsl), so that the sky pool then
// draws exactly as it does into a fresh G-buffer. Everything else runs as before: cull and state sort
// (the forward passes need them), the probe sun shadow for the current sun, the sky drawn over the restored
// G-buffer (it is part of the G-buffer and changes with the time of day), the whole lighting pass and the
// forward passes, then the existing mip, radiance and SH steps. The result matches a full render of the face
// except for G-buffer content that changed without any detectable change to the scene (see below).
//
// A stored face is used only when all of these still hold:
//  - the same probe, the same camera (origin, direction, near and far plane, field of view) and render types,
//    and the same G-buffer size and formats;
//  - the scene near the probe is unchanged. "Near" is a sphere of FSPerfProbeRelightReach metres (at least twice
//    the probe's radius, at most its far plane); within it: the same objects (trees, grass and prims, each by
//    identity, transform and the simulator's update CRC, which changes with any edit of shape, texture,
//    colour or material), the same moving linksets (spatial bridges other than avatars, attachments and
//    animesh) with the same transforms and members, no terrain patch rebuilt, nothing waiting for a rebuild,
//    and the same regions. Objects smaller than about one probe texel as seen from the probe are left out.
//    Rebuilds that only follow the main camera (LOD switches, texture animation size thresholds, batching)
//    don't count as changes; changes further out than the reach, or that leave the CRC alone (textures
//    streaming in, media, animated textures, material overrides, flexi and tree sway), are caught by age:
//  - it is younger than FSPerfProbeMaxStaleSeconds (at most 30 s while textures are still downloading).
// Never used for the default (sky) probe, dynamic and realtime probes, mirrors, wireframe, or while probe
// captures include avatars (FSRenderProbeAvatars), which move without rebuilding anything.
//
// The radiance pass of a refresh takes the G-buffer of its own irradiance pass a few frames earlier without the
// scene check (up to 5 s old), so a refresh draws the opaque scene for six faces instead of twelve even where
// something always moves; a refresh after a sky or sun change, of a
// probe still in storage, draws it for none.
//
// Storage: one 2D array texture of six layers per G-buffer attachment per probe, allocated when first used,
// for as many probes as FSPerfProbeRelightBudgetMB holds (128 px probes capture at 512 x 512, so each probe
// takes about 32 MB, about 44 MB with the emissive buffer; the log states the figure in use). A probe being
// refreshed always gets a slot for the length of its refresh (so its radiance half reuses its irradiance half),
// taken from the probes that aren't kept, longest unused first. At the end of a refresh the probe is kept, at
// most all slots but one, if it was refreshed twice within FSPerfProbeMaxStaleSeconds or has been relit from
// storage recently, replacing the least valuable kept probe (value: recent relit faces and refreshes, weighted
// by nearness to the camera) only when clearly worth more. A probe is never evicted during its own refresh.
// When fewer than FSPerfProbeRelightMinHitRate of the faces of kept probes were relit in the last 30 s (up to 120 s
// when there were few), all but one probe's storage is freed (for 60 s, doubling to 10 min while it stays useless):
// the one left serves the radiance half of every refresh, and no scene check is made. Needs glCopyImageSubData
// (OpenGL 4.3); without it, or if a copy fails, every face is rendered as before. Counts are logged every 10 s
// under FSProbes.
class FSProbeRelight
{
public:
    // LLReflectionMapManager::updateProbeFace, around the probe's capture of one face. eligible: a regular
    // (non-realtime) update of a probe other than the default probe.
    static void beginFace(LLReflectionMap* probe, U32 face, bool eligible);
    static void endFace();

    // display_cube_face, with the G-buffer bound and cleared, before renderGeomDeferred. True if the stored
    // G-buffer of this face was copied in: the caller then draws only the sky into it.
    static bool restoreGBuffer(LLRenderTarget& gbuffer);

    // display_cube_face, after a full renderGeomDeferred: keeps this face's G-buffer for later
    static void storeGBuffer(LLRenderTarget& gbuffer);

    // LLReflectionMapManager::update, once a frame: frees the storage when the setting is off, trims it to
    // the budget, logs every 10 s
    static void frameUpdate();

    // the probe is being deleted
    static void forget(const LLReflectionMap* probe);

    // frees all storage
    static void release();

    // shader reload: the sky reset program is built again on first use
    static void loadShaders();
};

#endif // FS_PROBERELIGHT_H
