/**
 * @file fschainmath.h
 * @brief Particle chains: the curve, the spacing and the shapes (no viewer dependencies)
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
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

#ifndef FS_CHAINMATH_H
#define FS_CHAINMATH_H

#include "stdtypes.h"
#include "llquaternion.h"
#include "v3color.h"
#include "v3math.h"

#include <vector>

namespace fschain
{
    // What a particle stream with a target flies by; positions and speeds in agent space.
    struct Stream
    {
        LLVector3 from;
        LLVector3 to;
        LLVector3 accel;
        LLVector3 velocity;     // at birth
        F32 life = 0.f;         // seconds
        bool linear = false;    // target linear: a straight line
        bool bounce = false;

        bool operator==(const Stream&) const = default;
    };

    struct Point
    {
        LLVector3 pos;
        LLVector3 tangent;
        F32 s = 0.f;            // metres from the source
    };

    struct Mesh
    {
        std::vector<LLVector3> pos;
        std::vector<LLVector3> normal;
        std::vector<U16> index;
    };

    // Times the width of the link or rope. Neighbouring links touch inside each other: pitch = length - 2 * wire.
    constexpr F32 LINK_LENGTH = 1.4f;
    constexpr F32 LINK_WIRE = 0.2f;
    constexpr F32 LINK_PITCH = 1.f;
    constexpr F32 ROPE_SEGMENT = 1.f;
    constexpr F32 ROPE_LAY = 3.5f;          // length of one full twist

    constexpr U32 MAX_PER_CHAIN = 1200;     // links or rope segments
    constexpr U32 MAX_TOTAL = 10000;
    constexpr F32 MAX_LENGTH_M = 100.f;

    // Average velocity at birth of a source's pattern (LLPartSysData::LL_PART_SRC_PATTERN_*).
    LLVector3 meanVelocity(U8 pattern, F32 inner, F32 outer, F32 speed_min, F32 speed_max, bool new_angle,
                           const LLQuaternion& rot);

    // The way of one particle from birth to death, at even times, by the rule of LLViewerPartGroup::updateParticles.
    // Ends exactly on the target. False: nothing sensible to hang a chain on (not finite, no length, too long).
    bool tracePath(const Stream& stream, std::vector<LLVector3>& path);

    // Points every `step` metres from the source. Links (exact_end false): the last may lie past the end, along the last
    // tangent. Ropes (true): the last is exactly at the end.
    void resample(const std::vector<LLVector3>& path, F32 step, bool exact_end, std::vector<Point>& points);

    // Local X along the tangent, carried from point to point without added twist. reference: the first point's local Z,
    // kept by the caller from frame to frame (zero the first time). quarter: every odd point is turned 90 degrees about X.
    void carryFrames(const std::vector<Point>& points, bool quarter, LLVector3& reference, std::vector<LLQuaternion>& rot);

    // Whether the line comes within `radius` metres of the path, or within `slack` metres for each metre from `from`.
    // distance: metres from `from` to the nearest such place.
    bool rayMeets(const LLVector3& from, const LLVector3& to, const std::vector<LLVector3>& path, F32 radius, F32 slack,
                  F32& distance);

    // Thickness on screen; the gap keeps a chain near the limit from switching back and forth.
    bool bigEnough(F32 pixels, bool was_shown);
    U32 detailFor(F32 pixels);

    // counts: links per chain, nearest chain first. True where the whole chain fits. was_shown: a chain that was not shown
    // needs some room to spare, so that a link more or less does not switch one on and off.
    std::vector<bool> allot(const std::vector<U32>& counts, const std::vector<bool>& was_shown);

    // An oval ring of round wire: width 1, centred, length along X, flat in XY. detail 0 (finest) to 2.
    Mesh linkMesh(U32 detail);
    // The same size, a hexagon of flat bar with bevelled edges: widest in the middle, a straight bar at each end.
    Mesh hexMesh(U32 detail);
    // A unit tube: x 0..1 along it, y and z on the unit circle. The shader shapes the strands.
    Mesh ropeMesh(U32 detail);

    // What the chain in a picture (sRGB, 3 or 4 bytes a pixel) is made of, linear: the middle of its tones by brightness,
    // so that painted glints and shadows do not count, nor what is transparent. False: no picture in colour, or empty.
    bool midColor(const U8* data, U32 components, U32 pixels, LLColor3& color);
}

#endif // FS_CHAINMATH_H
