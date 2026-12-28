/**
 * @file fslightcaustics.h
 * @brief FSRenderLightCaustics: sunlight reflected by smooth surfaces onto what is near them.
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

#ifndef FS_LIGHTCAUSTICS_H
#define FS_LIGHTCAUSTICS_H

class LLGLSLShader;
class LLPipeline;
class LLRenderTarget;

// Screen space, half size, the main view only. After the sun light map (sun shadow) and before the sun light pass:
// every smooth, sunlit pixel reflects the sun's ray and marches it through the depth buffer; where it lands it adds
// the irradiance it carries (fsLightCausticsSplatF.glsl), and a depth-aware filter turns the splats into an
// irradiance texture (fsLightCausticsResolveF.glsl) that the sun light pass multiplies by the diffuse albedo and
// the sun's colour (softenLightF.glsl, FS_LIGHT_CAUSTICS). Only what is on screen reflects or receives; refraction
// through glass (blended, not in the G-buffer) is left out.
namespace FSLightCaustics
{
    // Whether the soften programs are built with it (FSRenderLightCaustics; changing it rebuilds them)
    bool enabled();
    // renderDeferredLighting, after the light map: the caustics of this frame (nothing for probe faces, at night,
    // or when off)
    // light_map: as bindDeferredShader takes it (null: the one the sun light pass reads)
    void render(LLPipeline& pipe, LLRenderTarget* light_map);
    // The sun light pass: the texture on a unit past the program's own (and the clustered lights' two), and its
    // strength (0 when nothing was rendered this frame)
    void bindSoften(LLGLSLShader& shader);
    void unbindSoften();
}

#endif // FS_LIGHTCAUSTICS_H
