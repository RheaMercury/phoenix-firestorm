/**
 * @file fsaerialperspective.h
 * @brief FSRenderAerialPerspectiveLUT: the sky's haze baked into a froxel table once per frame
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

#ifndef FS_AERIALPERSPECTIVE_H
#define FS_AERIALPERSPECTIVE_H

class LLGLSLShader;

// After Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" (EGSR 2020,
// https://diglib7.eg.org/bitstream/handle/10.1111/cgf14050/v39i4pp013-022.pdf), section 5.3, the aerial perspective
// volume, with Second Life's own sky model in it.
//
// The haze calcAtmosphericVars (atmosphericsFuncs.glsl) puts between the camera and a point, its additive light and
// its attenuation, depends on the point's view space position alone for the frame's sky and sun. Once per frame,
// before the haze pass (LLPipeline::renderGeomPostDeferred), one pass bakes it, converted as atmosFragLighting
// converts it, into a small RGBA16F volume aligned to the main camera's frustum (fsAerialPerspectiveBakeF.glsl). The
// haze pass (hazeF.glsl) and the forward alpha (fsApplySkyAndWaterFog) then read it with one trilinear lookup
// instead of the model's exponentials and powers and the sRGB conversion per pixel (fsAerialPerspectiveF.glsl).
// Near the sun, where the haze's glow is too sharp for the table, they keep evaluating the model per pixel.
//
// No temporal accumulation: the table is rebuilt every frame from the frame's own values.
// Main camera only. Needs OpenGL 4.3; otherwise, or if anything fails to build or allocate, the haze is evaluated
// per pixel as before.
namespace FSAerialPerspective
{
    // For the shader loader: the setting is on and the driver can run it, so the programs get FS_AERIAL_LUT and the
    // bake program is built (LLViewerShaderMgr)
    bool wanted();

    // Bakes this frame's table. Call while rendering the main view, before the haze pass and the alpha passes,
    // with the screen target bound; it is left bound. Does nothing outside the main view.
    void render();

    // The lookup uniforms, on a program that may read the table (it is bound). Active only in the main view and
    // when the table was baked this frame; else the program evaluates the haze per pixel.
    void uploadUniforms(LLGLSLShader& shader);

    void releaseGL();           // the table (the GL context goes)
}

extern LLGLSLShader gFSAerialPerspectiveBakeProgram; // fsAerialPerspectiveBakeF.glsl, built in loadShadersDeferred

#endif // FS_AERIALPERSPECTIVE_H
