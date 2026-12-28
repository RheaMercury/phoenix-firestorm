/**
 * @file fsalphacopies.h
 * @brief Depth only and clear weather copies of the rigged alpha programs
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

#ifndef FS_ALPHACOPIES_H
#define FS_ALPHACOPIES_H

#include <vector>

class LLGLSLShader;

// A branch on a uniform that is never taken still costs: the vertices make what it would read and every pixel holds its
// registers. So the rigged alpha programs (hair, lashes, layered clothes) have copies without what a pass has no use for:
//
// - Depth only. The core prepass, the name tag depth and the last depth (LLDrawPoolAlpha's HAIR_OPAQUE and HAIR_DEPTH)
//   draw for the depth alone. Compiled with FS_ALPHA_DEPTH_ONLY, only the position, the texture and the alpha tests are
//   left: the same depth for a quarter to half less time.
// - Clear weather. The weather's shader code stays loaded while there is no weather (FSWeatherKeepReady). Compiled
//   without FS_AVATAR_WEATHER, for the colour passes while no avatar is wet or has snow on it
//   (FSAvatarWeather::anyWeather): the same picture for about a fifth less time.
//
// (scripts/testing/render_alpha_depth_only_gl.py measures both.) Rigged programs only. A program without a copy, or
// whose copy failed to build, is drawn with as before. The GPU-driven alpha pass, which draws most rigged alpha in the
// hybrid OIT, has the same copies of its own programs (fsgpudrivenalpha.cpp).
namespace FSAlphaCopies
{
    // The shader loader: clear first, note with each alpha program before it is built (those without FS_HAIR or
    // skinning are ignored), then build, which submits the copies with the load's other programs
    void clear();
    void note(const LLGLSLShader& shader);
    void build();
    // Waits for the copies; one that failed is dropped
    void finish();

    // Whether a program takes copies: rigged, with the hair split
    bool wanted(const LLGLSLShader& shader);
    // Makes copy, set up as its program is and not built yet, the depth only or the clear weather one. False: the
    // program has no weather to leave out.
    bool strip(LLGLSLShader& copy, bool depth_only);

    // The copy of a program for a depth only or a colour pass, or the program itself when it has none
    LLGLSLShader* program(LLGLSLShader* shader, bool depth_only);
    // Every copy built
    void programs(std::vector<LLGLSLShader*>& programs);
}

#endif // FS_ALPHACOPIES_H
