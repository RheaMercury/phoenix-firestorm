/**
 * @file fsvolumetricfog.h
 * @brief FSRenderVolumetricFog: froxel lighting for the height fog near the camera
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

#ifndef FS_VOLUMETRICFOG_H
#define FS_VOLUMETRICFOG_H

class LLGLSLShader;

// After Wronski, "Volumetric Fog: Unified compute shader based solution to atmospheric scattering" (SIGGRAPH 2014
// Advances in Real-Time Rendering, https://advances.realtimerendering.com/s2014/wronski/bwronski_volumetric_fog_siggraph2014.pdf),
// with the density antialiasing of Patry, "Real-Time Samurai Cinema" (Ghost of Tsushima, SIGGRAPH 2021 Advances,
// slide 105, https://advances.realtimerendering.com/s2021/jpatry_advances2021.pdf) and the slice integration of
// Hillaire, "Physically Based and Unified Volumetric Rendering in Frostbite" (SIGGRAPH 2015 Advances).
//
// It does not replace the height fog (FSRenderHeightFog, fsHeightFogF.glsl); it changes how that fog is lit near
// the main camera. Once per frame, before the haze pass (LLPipeline::renderGeomPostDeferred), one pass over a
// froxel grid aligned to the camera's frustum (screen / FSRenderVolumetricFogResolution columns, by
// FSRenderVolumetricFogSlices exponential depth slices out to FSRenderVolumetricFogRange meters) lights the
// fog's density in every froxel with the sun or moon through the sun shadow cascades, the sky's ambient shaped
// by the sky probe, the air sheltered by roofs (FSRenderHeightFogInteriors) and the local lights
// (FSRenderVolumetricFogLocalLights), one froxel at a time (fsVolumetricFogInjectF.glsl), and a compute pass
// integrates each column front to back (fsVolumetricFogC.glsl). Froxels behind the scene's opaque depth, which
// nothing reads, are skipped. Without compute, the older single pass walks each column in one fragment.
// The haze pass (opaque pixels and the sky) and the forward alpha (applySkyAndWaterFog) then take the fog's
// colour from that grid within its range and keep the analytic opacity per pixel.
//
// No temporal accumulation: each frame's grid stands on its own.
// Main camera only. Needs OpenGL 4.3 and the height fog; otherwise, or if anything fails to build or allocate,
// the plain height fog is drawn.
namespace FSVolumetricFog
{
    // For the shader loader: the setting and the height fog are on and the driver can run it, so the programs
    // with the height fog get FS_VOLUMETRIC_FOG and the inject program is built (LLViewerShaderMgr)
    bool wanted();

    // Builds this frame's grid. Call while rendering the main view, before the haze pass and the alpha passes,
    // with the screen target bound; it is left bound. Does nothing outside the main view.
    void render();

    // The apply uniforms, on a program with the height fog (it is bound). The grid only in the main view and
    // when it was built this frame; else the plain fog. Called with the fog's other per pass uniforms
    // (FSFogInterior::uploadUniforms).
    void uploadUniforms(LLGLSLShader& shader);

    // FSRenderAlphaFroxelLighting: a draw this frame may read the surface light (the cheap alpha tier: a cheap flag
    // set, FSParticleRender::apply, or VBOIT's cheap threshold on). The grid builds it only for a few frames after.
    void noteSurfaceWanted();

    void releaseTargets();      // the grid (sized from the logical view, so kept when the screen is reallocated)
    void releaseGL();           // the same (the GL context goes)
}

extern LLGLSLShader gFSVolumetricFogInjectProgram; // fsVolumetricFogInjectF.glsl, built in loadShadersDeferred

#endif // FS_VOLUMETRICFOG_H
