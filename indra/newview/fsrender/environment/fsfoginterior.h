/**
 * @file fsfoginterior.h
 * @brief Keeps the height fog out of rooms around the camera (FSRenderHeightFogInteriors)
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

#ifndef FS_FOGINTERIOR_H
#define FS_FOGINTERIOR_H

#include "glm/mat4x4.hpp"

class LLGLSLShader;

// The height fog (fsHeightFogF.glsl) knows nothing about walls and roofs, so it fills rooms and
// glows with sky and sun light there. With FSRenderHeightFogInteriors on, a few times per second a
// handful of short rays are cast from the render camera against nearby static, opaque prim and
// mesh geometry (up, around and toward the sun or moon). From them come, smoothed over time:
//  - an indoor factor and a room radius: the fog only starts that far along each ray;
//  - the stretch of air around the camera that is sheltered, and how much of the sky and the sun
//    it sees: the fog in that stretch is lit with that much ambient and sun light.
// The shader reads them from fs_height_fog_interior. They apply to the main view only: reflection
// probes, mirrors, shadow and impostor passes get zeros, the plain fog.
namespace FSFogInterior
{
    // Uploads fs_height_fog_interior to a program that has the height fog. While rendering the
    // main view this also runs the (rate limited) ray casts and the smoothing, once per frame.
    // No-op unless FSRenderHeightFog is on (the uniform does not exist otherwise).
    // Also uploads the volumetric fog's per pass uniforms (FSVolumetricFog::uploadUniforms).
    void uploadUniforms(LLGLSLShader& shader);

    // FSRenderProbeInteriorMask: keeps the sky probe's light (reflection probe 0) out of interiors.
    // Second Life has no authored interior volumes, so they are guessed from a roof map: a 128 x 128 m
    // grid of 1 m cells around the camera holding the height of the topmost opaque static prim or
    // mesh surface (or the land, if higher) in each cell, found with the same ray casts as the
    // rooms above. Tiles of it are cast within a small time budget per frame, nearest the camera
    // first, and recast every few seconds. reflectionProbeF.glsl marches a few rays up and around
    // through it per pixel: a point under a roof with roofs around it is an interior, and there
    // the sky probe gives way to the local probes or a dim fallback.
    // Uploads the mask's uniforms and binds the map to the program bound now (every program that
    // samples the reflection probes, from LLReflectionMapManager::applyProbeShaderUniforms). While
    // rendering the main view this also updates the map, once per frame. Zero strength when off.
    void uploadProbeInteriorMask(LLGLSLShader& shader);

    // The same values for a program that is not an LLGLSLShader (fsalphaambient.cpp): updates the map as above, but
    // binds and uploads nothing. False, and all zero, when the mask is off or has no map yet.
    struct ProbeInteriorMask
    {
        F32 mParams[4] = { 0.f, 0.f, 0.f, 0.f };    // fs_probe_interior
        F32 mWindow[4] = { 0.f, 0.f, 0.f, 0.f };    // fs_probe_interior_win
        glm::mat4 mViewToMap = glm::mat4(1.f);      // fs_probe_interior_mat
        U32 mMap = 0;                               // the roof map's texture
    };
    bool probeInteriorMask(ProbeInteriorMask& mask);

    // Frees the roof map's texture (LLPipeline::releaseGL)
    void releaseGL();
}

#endif // FS_FOGINTERIOR_H
