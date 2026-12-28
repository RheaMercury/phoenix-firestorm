/**
 * @file fsshoreswells.h
 * @brief Automatic shore swells: wave bands that roll in to the coast and break (FSRenderShoreSwells)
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

#ifndef FS_SHORESWELLS_H
#define FS_SHORESWELLS_H

#include "stdtypes.h"

class LLGLSLShader;

// A shore field over a world aligned square around the camera (512 m, 2 m texels, spanning region
// borders): the signed distance to the terrain's waterline, the water depth and the direction away
// from the shore. Built on a worker thread from the regions' heightmaps and water heights whenever
// the window moves or any of them change, then uploaded as a small RGBA16F texture. The water
// shader (fsShoreSwellsF.glsl) runs swell bands along the distance's contours.
//
// Nothing is allocated or computed unless FSRenderShoreSwells is on.
namespace FSShoreSwells
{
    // FSRenderShoreSwells
    bool enabled();

    // Keeps the field current: takes a finished build, starts a new one when the window or the
    // terrain changed. Main view only, at most once a frame; call before the water shader is bound.
    void update();

    // Binds the field and the swell uniforms to a water shader built with FS_SHORE_SWELLS, on
    // texture unit 'unit'. Returns the unit used, or -1 (nothing bound: the shader is told the
    // swells are off, as it is in reflection probe captures).
    S32 bind(LLGLSLShader& shader, S32 unit);

    // Frees the texture and forgets the field (GL buffers released, feature switched off)
    void release();
}

#endif // FS_SHORESWELLS_H
