/**
 * @file fsalphaambient.h
 * @brief FSPerfAlphaAmbientGrid: the probes' ambient light for matte blended surfaces, from a grid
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

#ifndef FS_ALPHAAMBIENT_H
#define FS_ALPHAAMBIENT_H

class LLGLSLShader;

// A matte blended surface (hair, leaves, cloth) walked the reflection probes on every pixel of every layer for its
// ambient light, about three quarters of what such a pixel cost. That light changes slowly: once a frame a compute pass
// walks the probes at the points of a grid over the view instead (fsAlphaAmbientC.glsl), storing the light by
// direction, and the surfaces read it there with their own normals (fsAlphaAmbientF.glsl). Past the grid's end, by the
// wall of a box probe and at the edges of interiors they walk the probes as before.
//
// Main view only, no history: each frame's grid stands on its own. Needs OpenGL 4.3 and the reflection probes;
// otherwise, or if it fails to build or allocate, the walk is used everywhere.
namespace FSAlphaAmbient
{
    // For the shader loader: whether this driver can run it, so the blended programs get the lookup. Whether it is
    // used is a uniform, so the setting needs no shader reload.
    bool supported();

    // Fills this frame's grid. Call in the main view after the reflection probes are up to date, before anything
    // blended.
    void render();

    // The lookup's uniforms, on a program bound with the probes (LLReflectionMapManager::applyProbeShaderUniforms).
    // Off outside the main view and when the grid was not filled this frame.
    void uploadUniforms(LLGLSLShader& shader);
}

#endif // FS_ALPHAAMBIENT_H
