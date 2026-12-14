/**
 * @file fssnowtrails.h
 * @brief Weather: snow trails, the footprints and tracks pressed into the lying snow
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

#ifndef FS_SNOWTRAILS_H
#define FS_SNOWTRAILS_H

#include "fsweathermath.h"
#include "llrendertarget.h"
#include "llsingleton.h"
#include "lluuid.h"
#include "llvertexbuffer.h"

#include <map>
#include <vector>

class LLGLSLShader;
class LLVOAvatar;
class LLVector3;

// Weather: the height (agent z) of the ground an avatar stands on at an agent space point near it: the plane the
// server reports it standing on (LLVOAvatar::mFootPlane) while it is on it (not sitting, not in the air), else its
// position less its pelvis height. Prints, strides and wading ripples take it.
F32 fs_avatar_ground(LLVOAvatar* avatar, const LLVector3& at_agent);

// Collects the prints that avatars and moving objects press into the lying snow, per region, in
// region-local metres (fsweather::PrintStore). Updated once a frame right after FSSnowMemory::update,
// in display(): the avatars' poses are final there (the idle update, the parallel pose workers
// included, has finished). Runs while weather, lying snow and FSWeatherSnowTrails are on and snow
// lies or falls; prints are recorded only while it lies. A teleport clears them.
//
// The trail map (render): an R16F square of 1024 x 1024 texels, 0.03 m each (30.72 m), centred on the
// camera with its corner on whole texels in global coordinates, so it doesn't swim. Cleared and
// redrawn once a frame right after update, from the prints within 15 m of the camera (fading out
// from 13 m), each print's strength times its oval, blended with max (fsSnowTrailF.glsl). Allocated
// while the trails run and the snow memory holds a state; released with the snow memory. Without a
// roof map or snow memory it is not drawn and there is no map (target() null, fs_trail_rect.w 0).
//
// In a shader (after bindUniforms):
//   uniform sampler2D fs_trail_map;  // r: how pressed (0..1); bilinear, clamped
//   uniform vec4 fs_trail_rect;      // xy: the corner (agent space), z: the side (m),
//                                    // w: the radius around the camera holding prints (15 m), 0 without a map
//   vec2 uv = (pos_agent.xy - fs_trail_rect.xy) / fs_trail_rect.z;
class FSSnowTrails : public LLSingleton<FSSnowTrails>
{
    LLSINGLETON_EMPTY_CTOR(FSSnowTrails);

public:
    void update(F32 dt);
    void clear();
    const fsweather::PrintStore& store() const { return mStore; }
    // The region's snowfall counter (amount x seconds while snowing): a print's strength is
    // fsweather::printStrength(fallen(region), print.fallen_at).
    F32 fallen(U64 region) const;

    // The trail map, once a frame right after update, for the main view (not in cube snapshots)
    void render();
    // The latest trail map, nullptr until drawn
    LLRenderTarget* target();
    // fs_trail_map on unit (its own), fs_trail_rect. Without a map, or with no unit left (logged once), w is 0.
    void bindUniforms(LLGLSLShader& shader, S32 unit);
    // The GL buffers (trails off, context loss, shader reload: FSSnowMemory::release); allocated when next drawn.
    void release();

private:
    struct Foot
    {
        fsweather::FootTracker mTracker;
        LLVector3 mLastPrint;
        U32 mLastPrintFrame = 0; // LLFrameTimer frame of the last print, 0 for none
    };
    struct AvatarTrack
    {
        Foot mFeet[2]; // left, right
        fsweather::StrideTracker mStride;
        std::map<S32, LLVector3> mBodyLast; // collision volume index -> where it last pressed
        F32 mLastPosed = -1e9f;   // time of the last fully posed frame
        U32 mLastPosedFrame = 0;  // and its LLFrameTimer frame
        U32 mSeen = 0;
    };
    struct ObjectTrack
    {
        LLVector3 mLast; // agent space, where the prim last pressed
        U32 mSeen = 0;
    };

    void resetTrackers();

    fsweather::PrintStore mStore;
    std::map<U64, F32> mFallen;
    std::map<LLUUID, AvatarTrack> mAvatars;
    std::map<LLUUID, ObjectTrack> mObjects;
    F32 mLastNow = -1.f;
    U32 mLastFrame = 0;
    F32 mUpkeepTimer = 0.f;

    // The trail map
    LLRenderTarget mTarget;
    LLPointer<LLVertexBuffer> mQuad;
    U32 mPrintBuffer = 0;  // GL buffer of the prints drawn, two RGBA32F texels each (fsSnowTrailV.glsl)
    U32 mPrintTexture = 0; // its buffer texture
    std::vector<LLVector4> mInstances;
    bool mValid = false;   // mTarget holds the prints for the corner below
    bool mFailed = false;  // allocation failed: not tried again until released
    S64 mCornerX = 0;      // corner, in whole texels of global coordinates
    S64 mCornerY = 0;
};

#endif // FS_SNOWTRAILS_H
