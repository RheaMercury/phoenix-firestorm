/**
 * @file fstiledsoften.h
 * @brief FSPerfTiledSoftenLight: the sun light pass drawn per class of screen tile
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

#ifndef FS_TILEDSOFTEN_H
#define FS_TILEDSOFTEN_H

#include "stdtypes.h"

class LLGLSLShader;
class LLRenderTarget;

// After Ramy El Garawany, "Deferred Lighting in Uncharted 4" (SIGGRAPH 2016, Advances in Real-Time Rendering): the
// screen is cut into 16x16 pixel tiles, a compute pass (fsTiledSoftenClassifyC.glsl, OpenGL 4.3) sorts each tile by
// what its pixels need from the full-screen sun light pass (softenLightF.glsl, GPU zone "atmospherics"), and each
// class of tile is drawn as instanced quads (fsTiledSoftenV.glsl, one indirect draw per class) with a build of that
// program that leaves out what none of its pixels takes:
//  - sky: every pixel is sky (HDRI or WindLight, the g-buffer flag says so) and only copies its stored colour;
//  - PBR: PBR and sky pixels only, no avatar skin: the legacy material branch and the skin terms are left out;
//  - legacy: legacy and sky pixels only, no avatar skin: the PBR branch and the skin terms are left out;
//  - full: everything else (PBR next to legacy, or avatar skin), the program as it is.
// The classes are decided from the same g-buffer flag the program branches on, so every pixel takes the same branch
// with the same code as in the full-screen pass; only the code no pixel of the tile reaches is gone, which lets the
// smaller builds run with fewer registers and more pixels in flight. The skin test is a little wider than the
// program's own (a superset), so a skin pixel is never in a class without the skin terms.
// Main view only; probe captures, other views, a failed build, no OpenGL 4.3 or the setting off draw the
// full-screen pass as before.
namespace FSTiledSoften
{
    enum EClass
    {
        CLASS_SKY = 0,
        CLASS_PBR,
        CLASS_LEGACY,
        CLASS_FULL,
        CLASS_COUNT
    };

    // Before the sun light pass of the main view, with the g-buffer (gbuffer) written and screen the target it draws
    // into: when the setting is on and everything it needs is built, classifies the tiles (GPU zone "tile classify")
    // and returns true; the pass is then drawn once per class, with program(c) and draw(c). False: draw the
    // full-screen pass.
    bool classify(LLRenderTarget& gbuffer, LLRenderTarget& screen);

    // The build of the sun light program for a class of tile, valid after classify returned true. clustered: the
    // build that also lights the clustered point lights (FS_TILED_CLUSTERED), valid after clusteredReady() returned
    // true as well.
    LLGLSLShader* program(U32 tile_class, bool clustered = false);

    // FSPerfTiledClusteredLights: after classify returned true, builds (on first use) the class builds that also
    // light the clustered point lights (fsClusteredLightUtilF.glsl, bound by FSClusteredLights::bindMerged) and
    // returns true when all of them are ready, with room for the light buffers' texture units. The sky class takes
    // them too: a pixel with a sky flag short of the far plane is lit by the separate pass, and the far plane test
    // skips the rest.
    bool clusteredReady();

    // With program(tile_class) bound and set up as the full-screen pass would be: draws that class's tiles
    void draw(U32 tile_class);

    // The skin scattering (FSRenderSkinSSS, fs_render_skin_sss in pipeline.cpp) over the tiles with an avatar
    // surface only. Its passes write nothing that is read elsewhere (fsSkinSSSF.glsl leaves every pixel that is not
    // avatar skin alone, and reads the scratch only at skin pixels, which its first pass wrote), so drawn over the
    // tiles that hold any avatar pixel (the classify pass lists them, with a wider test than fsSkinSurface's) the
    // image is the full-screen one. After classify returned true in the same light pass, for the screen it
    // classified: the build of the skin scattering program over those tiles (built on first use), or null to draw
    // it full screen.
    LLGLSLShader* skinProgram(const LLRenderTarget& screen);
    // With skinProgram() bound and set up as the full-screen pass would be: draws the avatar tiles (none when the
    // list is empty: the indirect draw then has no instances)
    void drawSkin();

    // After classify returned true in the same light pass, with shader bound (fsTiledSoftenV.glsl its vertex shader): the
    // tiles with a shiny legacy pixel, for what the batched spotlights light outside their cones (FSSpotLightBatch).
    void drawShiny(LLGLSLShader& shader);

    // The environment's uniforms changed (LLEnvironment::updateShaders). These copies of the sun light program (and
    // of the skin scattering program) are not in the shader manager's list, so they are marked here and take them
    // on their next bind as it does.
    void markUniformsDirty();

    // Shaders reloaded: the programs are built again from the sun light program on first use
    void loadShaders();
    // The shader loader, in the deferred load's parallel compile batch, after loadShaders and with the sun light and
    // clustered light programs submitted: submits the class programs too while the setting is on. Compiling them on
    // first use froze the first frame in the world for seconds when the shader cache was empty.
    void submitPrograms();
    void releaseGL();
}

#endif // FS_TILEDSOFTEN_H
