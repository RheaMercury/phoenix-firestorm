/**
 * @file fsscreenspaceshadows.h
 * @brief FSRenderScreenSpaceShadows: screen-space contact shadows for the sun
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

#ifndef FS_SCREENSPACESHADOWS_H
#define FS_SCREENSPACESHADOWS_H

#include "llmath.h"

class LLRenderTarget;
class LLVector3;
class LLVertexBuffer;

// After Graham Aldridge's screen-space shadows (Bend Studio, "Inside Bend: Screen Space Shadows",
// https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/), written from the description of the method.
//
// The cascades can't resolve the small shadows where things meet: a foot on the floor, a cup on a table, the
// gaps in a fence up close. Each pixel's ray toward the sun is marched a short way (FSRenderScreenSpaceShadowsLength
// metres, at most 64 pixels) through the depth buffer; a surface in front of the ray, by less than
// FSRenderScreenSpaceShadowsThickness, shadows it. The result is multiplied into the sun channel of the light map
// before its blur, so it darkens only the sun (or moon) light, and the blur softens it with the rest.
//
// With OpenGL 4.3 it is a compute pass (fsScreenSpaceShadowsC.glsl) that walks the screen along the light's
// screen-space lines and shares each line's depth reads between 64 pixels in shared memory, writing an R8 image
// the size of the screen, which a fragment pass multiplies into the light map (fsScreenSpaceShadowsF.glsl).
// With FSRenderScreenSpaceShadowsHalfRes (the default) it runs on a half-size grid from a half-size depth (the
// nearest of each 2x2 block, fsScreenSpaceShadowsDownC.glsl), and the fragment pass brings the result up to full
// size matching each pixel's distance against the texels around it.
// Without it, that fragment pass marches each pixel's ray itself (FS_SSS_MARCH, 32 steps, always full size).
// No temporal filtering: each frame stands alone.
namespace FSScreenSpaceShadows
{
    // Right after the sun program wrote the light map, with it still bound: when the setting is on, multiplies the
    // screen-space shadow into its red channel. gbuffer holds the depth of the same size. light_dir is the
    // direction toward the shadowing light (the sun, or the moon at night) in view space. Main view only.
    void render(LLRenderTarget& light_map, LLRenderTarget& gbuffer, LLVertexBuffer* screen_triangle,
                const LLVector3& light_dir);

    // Shaders reloaded: the programs are built again on first use
    void loadShaders();
    void release();
}

#endif // FS_SCREENSPACESHADOWS_H
