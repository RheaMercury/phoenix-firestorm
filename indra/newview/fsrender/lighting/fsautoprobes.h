/**
 * @file fsautoprobes.h
 * @brief Automatic reflection probes that keep their light on their own side of a wall: placement in open
 * space (FSRenderProbeAutoPlacement), indoor and outdoor tags (FSRenderProbeAutoInterior) and visibility
 * cubes (FSRenderProbeVisibility, FSRenderProbeAutoParallax).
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

#ifndef FS_AUTOPROBES_H
#define FS_AUTOPROBES_H

#include "stdtypes.h"

class LLGLSLShader;
class LLReflectionMap;

// Second Life's automatic reflection probes are one per 16 m octree node with objects in it: a sphere about
// 14 m across, centred on the node's contents, lifted half its radius above the ground, and capturing with a
// near clip of half its radius (about 7 m). Its light reaches every pixel in the sphere, walls or not, and a
// probe in a small room captures the world outside it through the walls its near clip cuts away. Three parts,
// each with its own setting, all off by default (off: as in stock Firestorm):
//
//  - Placement (FSRenderProbeAutoPlacement): a probe's position is chosen among 27 points in its node by short
//    rays against the node's objects, the one with the most open space around it that is not in a wall. Where a
//    third or more of the node's open points are indoors (the roof map of FSRenderProbeInteriorMask), the probe
//    goes indoors, where outdoor light from the sky probe and the next nodes would be wrong; otherwise it
//    stays outdoors. Its near clip is half the distance to the nearest surface, so it captures the room it is in.
//  - Indoor and outdoor tags (FSRenderProbeAutoInterior): each automatic probe is tagged 0 (outdoors) to 1
//    (indoors) from the roof map at its position, with the test reflectionProbeF.glsl runs per pixel; a probe
//    whose tag disagrees with the pixel's gives it little weight. An outdoor probe then stops lighting rooms.
//  - Visibility cubes (FSRenderProbeVisibility): as each face of a local probe is captured, its depth is
//    reduced to a 16 x 16 face of distances (mean and mean square, in units of the probe's radius) in a cube
//    map array beside the probes' own. A pixel the probe cannot see, past a wall from it, gets little of its
//    weight (Chebyshev's inequality on the two moments, as in DDGI). FSRenderProbeAutoParallax also uses the
//    distances to find where a reflected ray meets the room the probe saw, instead of the infinitely distant
//    sky stock automatic probes assume, so reflections indoors stop swimming as the camera moves.
//
// The probe's tag and whether its visibility cube is complete ride in its refParams.w (uboParam).
class FSAutoProbes
{
public:
    // LLReflectionMap::autoAdjustOrigin, after the stock placement of an automatic probe: chooses the position,
    // radius and near clip (once per probe until a hard reset; FSRenderProbeAutoPlacement off: nothing)
    static void refine(LLReflectionMap& probe);

    // The near clip a placed probe captures with, 0 for the stock one (LLReflectionMap::getNearClip)
    static F32 nearClip(const LLReflectionMap& probe);

    // LLReflectionMapManager::updateUniforms: refParams.w. -1 for nothing to do (the default probe, manual
    // probes, the features off); else the indoor tag (0 to 1, 2 unknown) plus 8 once its visibility cube is whole
    static F32 uboParam(const LLReflectionMap* probe, bool is_default);

    // LLReflectionMapManager::updateProbeFace, after a local probe's face was rendered (gPipeline.mRT is the
    // auxiliary targets): its depth into the probe's visibility cube
    static void captureFace(LLReflectionMap* probe, U32 face);

    // With the probe uniforms of every program that samples the probes: the visibility cubes on their unit and
    // fs_probe_auto. Also notices the settings changing (a hard reset of the probes places and captures them anew).
    static void bindForSampling(LLGLSLShader& shader);

    // LLReflectionMapManager::fsOnHardReset: every probe is placed and captured anew
    static void onHardReset(LLReflectionMap* probe);

    // FSFogInterior: the roof map is wanted for these too
    static bool wantsRoofMap();
};

#endif // FS_AUTOPROBES_H
