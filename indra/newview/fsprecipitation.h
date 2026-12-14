/**
 * @file fsprecipitation.h
 * @brief Weather: the rain and snow draw pass
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#ifndef FS_PRECIPITATION_H
#define FS_PRECIPITATION_H

// Draws the rain or snow FSWeather asks for: one instanced draw of procedural streaks or flakes
// in a world fixed 44 x 44 x 30 m box around the camera, hidden where FSShelterMap says they are
// covered (fsPrecipitationV.glsl, fsPrecipitationF.glsl, fsShelterF.glsl), over one full screen
// whiteout pass that fades the scene with distance, down to about 45 m in the heaviest snow
// (fsWhiteoutF.glsl).
class FSPrecipitation
{
public:
    // Into the HDR scene (gPipeline.mRT->screen) after the alpha objects and the TAA resolve, before
    // bloom, exposure and tone mapping. Returns at once unless FSWeather::active(), the camera is
    // above water, and this is the main view (not a cube snapshot, reflection or shadow pass).
    static void render();

    // Under FSR the drops are drawn after it, at window size, so it neither blends them into its history nor
    // softens them: render_scene() puts the whiteout and the bolts into the HDR scene (where render() puts all
    // of it), and render_display() the drops and splashes into the upscaled, tone mapped image, tone mapping them
    // itself (fsPrecipitationF.glsl's FS_PRECIP_DISPLAY).
    static void render_scene();
    static void render_display(LLRenderTarget& target);

    // The quad's and the lightning bolts' vertex buffers (context loss, LLPipeline::releaseGLBuffers); made again when next drawn.
    static void release();
};

#endif // FS_PRECIPITATION_H
