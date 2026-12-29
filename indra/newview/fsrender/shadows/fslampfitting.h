/**
 * @file fslampfitting.h
 * @brief How far a lamp's own fitting reaches around its light (FSRenderLightFittingDistance)
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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

#ifndef FS_LAMPFITTING_H
#define FS_LAMPFITTING_H

#include "stdtypes.h"
#include "v3math.h"

class LLDrawable;

// A light is a point, a lamp is not. The base plate and posts of a lantern a hand's breadth from its light
// blocked it like a wall: one hard black shape many times their size on the ground, where the glow of a real
// flame and its glass reaches round them. FSRenderLocalLightShadowNearClip can only skip what is nearer than one
// fixed distance from every light, and set high enough for a lantern it lets a wall light shine through its wall.
//
// So each light gets a distance of its own: how far around it the shadow map may leave casters out. Lamp parts
// don't limit it: the light's own prim, small pieces of its linkset, and an object a lamp's size with the
// light inside. Everything else does, by its triangles: walls, ceilings, table tops, the ground. A light with no
// fitting near it, or something else closer than its fitting, is left as it was.
namespace FSLampFitting
{
    // Metres around origin, along the agent axes (half the side of a cube), in which only the light's fitting
    // casts; 0: leave the map as it is. Looked at again about once a second.
    F32 clearCube(const LLDrawable* light, const LLVector3& origin);

    // The same for a projector: metres past the emitting face (its centre, the way it looks and its size)
    // that its map can start later. fovy in radians.
    F32 clearDepth(const LLDrawable* light, const LLVector3& face, const LLVector3& axis, F32 width, F32 height, F32 fovy);
}

#endif // FS_LAMPFITTING_H
