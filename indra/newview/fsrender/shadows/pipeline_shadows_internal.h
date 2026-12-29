/**
 * @file pipeline_shadows_internal.h
 * @brief What the shadow files split from pipeline.cpp share: the cascades' shared sort lists
 * (pipeline_sharedshadowsort.cpp) and the projector shadow slot keys and stats (pipeline_spotshadows.cpp),
 * both read by the sun shadow pass (pipeline_sunshadow.cpp).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#ifndef FS_PIPELINE_SHADOWS_INTERNAL_H
#define FS_PIPELINE_SHADOWS_INTERNAL_H

#include "fsrender/geometry/pipeline_postsort.h"
#include "fsrender/shadows/fslampfitting.h"
#include "pipeline.h"

// ---- FSPerfShadowSharedStateSort (pipeline_sharedshadowsort.cpp) ----
struct FSSharedShadowGroup
{
    LLSpatialGroup* mGroup;
    U32             mBegin;     // range of its draw infos in sFSSharedShadowInfos
    U32             mEnd;
};
extern std::vector<FSSharedShadowGroup> sFSSharedShadowGroups;    // the union's live visible groups, in cull order
extern fs_postsort_infos_t              sFSSharedShadowInfos;     // (pass, draw info) of each, group after group
// FSPerfShadowBatchStats
extern U64 sFSSharedShadowStatCascades;
extern U64 sFSSharedShadowStatCascadeInfos;

// ---- projector shadow slots (pipeline_spotshadows.cpp) ----
// What a projector shadow slot's last render was made from: unchanged, the map may be kept
// (FSRenderSpotShadowUpdateInterval, FSPerfSpotShadowCache, FSPerfSpotShadowSplit).
struct FSSpotShadowKey
{
    const LLDrawable* mLight;
    U32 mTex;
    LLVector3 mCenter;
    LLQuaternion mRotation;
    LLVector3 mScale;
    LLVector3 mParams;
    F32 mRadius;
    F32 mFitting;   // FSLampFitting::clearDepth: how much later its map starts
};

inline bool fs_spot_unchanged(const LLPipeline::SpotShadowState& state, const FSSpotShadowKey& key)
{
    return state.mValid &&
           state.mLight == key.mLight &&
           state.mTex == key.mTex &&
           state.mCenter == key.mCenter &&
           state.mRotation == key.mRotation &&
           state.mScale == key.mScale &&
           state.mParams == key.mParams &&
           state.mRadius == key.mRadius &&
           state.mFitting == key.mFitting;
}

inline void fs_spot_record(LLPipeline::SpotShadowState& state, const FSSpotShadowKey& key, U32 frame)
{
    state.mValid = true;
    state.mLight = key.mLight;
    state.mTex = key.mTex;
    state.mCenter = key.mCenter;
    state.mRotation = key.mRotation;
    state.mScale = key.mScale;
    state.mParams = key.mParams;
    state.mRadius = key.mRadius;
    state.mFitting = key.mFitting;
    state.mFrame = frame;
}

// What the projector shadow slots did, logged every 10 s with FSPerfProfileLogInterval's lines
struct FSSpotShadowStats
{
    U32 mFrames = 0;
    U32 mSkipped = 0;       // FSRenderSpotShadowUpdateInterval
    U32 mStill = 0;         // FSPerfSpotShadowCache: kept whole
    U32 mKept = 0;          // FSPerfSpotShadowSplit: static part copied back
    U32 mStaticDrawn = 0;   // FSPerfSpotShadowSplit: static part drawn
    U32 mWhole = 0;         // drawn whole
    U32 mColored = 0;       // of the drawn ones, with a coloured map
    U32 mDynamic = 0;       // FSPerfSpotShadowSplit dynamic passes that drew something
    U32 mLightMoved = 0;    // FSPerfSpotShadowSplit: drawn whole because the light itself moved
    F64 mDynamicMs = 0.0;   // all dynamic passes
    F64 mStaticMs = 0.0;    // static parts and whole renders
    // FSRenderProjectorShadowAvatarInterval and FSPerfProjectorShadowAvatarCull
    U32 mHeld = 0;          // dynamic passes held, the last one's casters kept
    U32 mNearForced = 0;    // dynamic passes due to be held, drawn for an avatar near the camera
    U32 mAvatarsTested = 0; // avatars decided in projector passes
    U32 mAvatarsSmall = 0;  // ...left out as too small in the map
    U32 mAvatarsUnseen = 0; // ...left out as their shadow can't reach the view
    LLTimer mLogTimer;
};
extern FSSpotShadowStats sFSSpotStats;

// helper class for disabling occlusion culling for the current stack frame (moved from pipeline.cpp)
class LLDisableOcclusionCulling
{
public:
    S32 mUseOcclusion;

    LLDisableOcclusionCulling()
    {
        mUseOcclusion = LLPipeline::sUseOcclusion;
        LLPipeline::sUseOcclusion = 0;
    }

    ~LLDisableOcclusionCulling()
    {
        LLPipeline::sUseOcclusion = mUseOcclusion;
    }
};

#endif // FS_PIPELINE_SHADOWS_INTERNAL_H
