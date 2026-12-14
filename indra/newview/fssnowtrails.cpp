/**
 * @file fssnowtrails.cpp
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

#include "llviewerprecompiledheaders.h"

#include "fssnowtrails.h"

#include "fsshelter.h"
#include "fssnowmemory.h"
#include "fsweather.h"
#include "llagent.h"
#include "llavatarjoint.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llvoavatar.h"
#include "llworld.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

extern bool gCubeSnapshot;

namespace
{
    constexpr F32 AVATAR_RANGE_M = 30.f;
    constexpr size_t MAX_AVATARS = 32;
    constexpr F32 BODY_STEP_M = 0.08f;
    constexpr F32 OBJECT_STEP_M = 0.15f;
    constexpr F32 DRAG_STEP_M = 0.04f;
    constexpr int MAX_DRAG_PRINTS = 10; // per foot and frame
    constexpr F32 STRIDE_SIDE_M = 0.1f;
    constexpr F32 POSE_GAP_S = 0.5f;      // longer without a pose: the feet start over, root strides take over
    constexpr int MAX_OBJECT_PRINTS = 64; // per frame, all objects together
    constexpr F32 RIDDEN_MOVING = 0.05f;  // m/s: a sat-on linkset at rest presses nothing
    constexpr F32 UPKEEP_S = 1.f;

    // The trail map
    constexpr S32 TRAIL_RES = 1024;     // texels across
    constexpr F64 TRAIL_TEXEL = 0.03;   // metres
    constexpr F32 TRAIL_FADE_START = 13.f; // metres from the camera, horizontally
    constexpr F32 TRAIL_FADE_END = 15.f;   // inside the square's half side (15.36 m)
    // 65536 texels, the least GL_MAX_TEXTURE_BUFFER_SIZE allowed
    // shortcut: past it the rest are dropped in region order, not by distance; sort by distance if crowds fill it
    constexpr size_t MAX_TRAIL_PRINTS = 32768;

    const char* const BODY_VOLUMES[] = { "PELVIS", "BELLY", "CHEST", "L_UPPER_LEG", "R_UPPER_LEG", "L_LOWER_LEG", "R_LOWER_LEG",
                                         "L_UPPER_ARM", "R_UPPER_ARM", "L_LOWER_ARM", "R_LOWER_ARM", "L_HAND", "R_HAND", "HEAD",
                                         "UPPER_BACK", "LOWER_BACK" };

    // An ellipsoid's (or a box's) shadow seen from above: centre, the oval along its longest level
    // axis, and its lowest point. axes are the half axes in agent space.
    struct Shape
    {
        LLVector3 mCentre;
        F32 mHeading = 0.f;
        F32 mHalfLen = 0.f;
        F32 mWidthRatio = 1.f;
        F32 mUnderside = 0.f;
    };

    Shape shape_from_axes(const LLVector3& centre, const LLVector3 axes[3], bool box)
    {
        // The shadow of {A u : |u| <= 1} is the ellipse with matrix A A^T (its level part)
        F32 sxx = 0.f, syy = 0.f, sxy = 0.f, zz = 0.f, zabs = 0.f;
        for (int i = 0; i < 3; ++i)
        {
            const LLVector3& a = axes[i];
            sxx += a.mV[VX] * a.mV[VX];
            syy += a.mV[VY] * a.mV[VY];
            sxy += a.mV[VX] * a.mV[VY];
            zz += a.mV[VZ] * a.mV[VZ];
            zabs += fabsf(a.mV[VZ]);
        }
        const F32 mean = 0.5f * (sxx + syy);
        const F32 half_diff = 0.5f * (sxx - syy);
        const F32 r = sqrtf(half_diff * half_diff + sxy * sxy);
        Shape s;
        s.mCentre = centre;
        s.mHeading = 0.5f * atan2f(2.f * sxy, sxx - syy);
        s.mHalfLen = sqrtf(mean + r);
        s.mWidthRatio = s.mHalfLen > 1e-4f ? sqrtf(llmax(mean - r, 0.f)) / s.mHalfLen : 1.f;
        s.mUnderside = centre.mV[VZ] - (box ? zabs : sqrtf(zz));
        return s;
    }

    // A collision volume is the unit sphere under its joint's world matrix (inherited scale included)
    void volume_axes(LLAvatarJointCollisionVolume& volume, LLVector3& centre, LLVector3 axes[3])
    {
        const LLMatrix4& m = volume.getWorldMatrix();
        for (int i = 0; i < 3; ++i)
        {
            axes[i] = LLVector3(m.mMatrix[i]);
        }
        centre = LLVector3(m.mMatrix[3]);
    }

    F32 heading_of(const LLQuaternion& rot)
    {
        const LLVector3 fwd = LLVector3::x_axis * rot;
        return atan2f(fwd.mV[VY], fwd.mV[VX]);
    }

    // Sole size from the foot volume (local x along the foot, y across it)
    void sole_size(LLAvatarJointCollisionVolume* foot, F32& half_len, F32& width_ratio)
    {
        half_len = 0.13f;
        width_ratio = 0.05f / 0.13f;
        if (foot)
        {
            LLVector3 centre, axes[3];
            volume_axes(*foot, centre, axes);
            const F32 len = axes[0].length();
            const F32 width = axes[1].length();
            if (len > 0.01f && len < 2.f && width > 0.f)
            {
                half_len = len;
                width_ratio = llmin(width / len, 1.f);
            }
        }
    }
}

namespace
{
    // the server's foot plane at an agent space point, while the avatar stands on it
    bool foot_plane_at(LLVOAvatar* avatar, const LLVector3& at_agent, F32& z)
    {
        LLViewerRegion* region = avatar->getRegion();
        if (!region || avatar->isSitting() || avatar->mInAir)
        {
            return false;
        }
        const LLVector3 r = region->getPosRegionFromAgent(at_agent);
        F32 rz = 0.f;
        if (!fsweather::footPlaneHeight(avatar->mFootPlane.mV, r.mV[VX], r.mV[VY], rz))
        {
            return false;
        }
        z = at_agent.mV[VZ] + (rz - r.mV[VZ]); // the same offset in agent z as in region z
        return true;
    }
}

F32 fs_avatar_ground(LLVOAvatar* avatar, const LLVector3& at_agent)
{
    F32 z = 0.f;
    return foot_plane_at(avatar, at_agent, z) ? z : avatar->getPositionAgent().mV[VZ] - avatar->getPelvisToFoot();
}

F32 FSSnowTrails::fallen(U64 region) const
{
    const auto it = mFallen.find(region);
    return it != mFallen.end() ? it->second : 0.f;
}

void FSSnowTrails::resetTrackers()
{
    mAvatars.clear();
    mObjects.clear();
}

void FSSnowTrails::clear()
{
    mStore.clear();
    resetTrackers();
}

void FSSnowTrails::update(F32 dt)
{
    if (gCubeSnapshot)
    {
        return;
    }
    // once a frame (tiled snapshots draw several)
    const U32 frame = LLFrameTimer::getFrameCount();
    if (frame == mLastFrame)
    {
        return;
    }
    mLastFrame = frame;

    const FSWeather& weather = FSWeather::instance();
    const bool snowing = weather.active() && weather.snow() && weather.amount() > 0.f; // as FSWeather::update steps the level
    if (!weather.active() || !weather.lyingSnow() || !weather.snowTrails() || !(weather.snowLying() || snowing))
    {
        clear();
        mFallen.clear();
        return;
    }

    // Region upkeep: the connected regions keep their prints, each its own snowfall counter
    std::set<U64> regions;
    for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
    {
        regions.insert(region->getHandle());
    }
    for (auto it = mFallen.begin(); it != mFallen.end();)
    {
        it = regions.count(it->first) ? std::next(it) : mFallen.erase(it);
    }
    if (snowing && dt > 0.f)
    {
        for (U64 handle : regions)
        {
            mFallen[handle] += weather.amount() * dt;
        }
    }
    mStore.keepRegions(regions);
    mUpkeepTimer += dt > 0.f ? dt : 0.f;
    if (mUpkeepTimer >= UPKEEP_S)
    {
        mUpkeepTimer = 0.f;
        for (U64 handle : regions)
        {
            mStore.dropBuried(handle, fallen(handle));
        }
    }

    // Snow falling on bare ground keeps no prints
    if (!weather.snowLying())
    {
        resetTrackers();
        return;
    }
    const F32 now = (F32)LLFrameTimer::getElapsedSeconds();
    if (!(now >= mLastNow))
    {
        resetTrackers(); // NaN or the clock went back: the trackers start over
        if (std::isfinite(now))
        {
            mLastNow = now;
        }
        return;
    }
    mLastNow = now;

    auto add_print = [this](const LLVector3& pos_agent, F32 heading, F32 half_len, F32 width_ratio, F32 underside, F32 allowance)
    {
        LLViewerRegion* region = LLWorld::getInstance()->getRegionFromPosAgent(pos_agent);
        if (!region || !(half_len > 0.01f))
        {
            return;
        }
        const LLVector3 local = region->getPosRegionFromAgent(pos_agent);
        const U64 handle = region->getHandle();
        mStore.add(handle, { local.mV[VX], local.mV[VY], heading, half_len, width_ratio, underside, allowance, fallen(handle) });
    };

    const LLVector3 camera = LLViewerCamera::getInstance()->getOrigin();

    // Avatars: the nearest MAX_AVATARS within AVATAR_RANGE_M of the camera
    std::vector<std::pair<F32, LLVOAvatar*>> nearby;
    for (LLCharacter* character : LLCharacter::sInstances)
    {
        LLVOAvatar* avatar = static_cast<LLVOAvatar*>(character);
        if (!avatar || avatar->isDead() || avatar->isControlAvatar() || avatar->isUIAvatar() || avatar->mDrawable.isNull() ||
            !avatar->getRegion() || !avatar->mCollisionVolumes)
        {
            continue;
        }
        const F32 d2 = dist_vec_squared(avatar->getPositionAgent(), camera);
        if (d2 <= AVATAR_RANGE_M * AVATAR_RANGE_M)
        {
            nearby.emplace_back(d2, avatar);
        }
    }
    if (nearby.size() > MAX_AVATARS)
    {
        std::nth_element(nearby.begin(), nearby.begin() + MAX_AVATARS, nearby.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        nearby.resize(MAX_AVATARS);
    }

    for (const auto& entry : nearby)
    {
        LLVOAvatar* avatar = entry.second;
        AvatarTrack& track = mAvatars[avatar->getID()];
        track.mSeen = frame;

        LLAvatarJointCollisionVolume* feet[2] = { nullptr, nullptr };
        std::vector<std::pair<S32, bool>> body; // volume index, a lower leg
        for (S32 i = 0; i < avatar->mNumCollisionVolumes; ++i)
        {
            const std::string& name = avatar->mCollisionVolumes[i].getName();
            if (name == "L_FOOT")
            {
                feet[0] = &avatar->mCollisionVolumes[i];
            }
            else if (name == "R_FOOT")
            {
                feet[1] = &avatar->mCollisionVolumes[i];
            }
            else if (std::find_if(std::begin(BODY_VOLUMES), std::end(BODY_VOLUMES), [&](const char* n) { return name == n; }) !=
                     std::end(BODY_VOLUMES))
            {
                body.emplace_back(i, name == "L_LOWER_LEG" || name == "R_LOWER_LEG");
            }
        }

        const LLQuaternion rot = avatar->getRenderRotation();
        const F32 heading = heading_of(rot);
        F32 sole_half_len, sole_ratio;
        sole_size(feet[0], sole_half_len, sole_ratio);
        const bool sitting = avatar->isSitting();
        // A flying avatar's steady-height feet count as down: the trackers keep advancing, nothing prints
        const bool flying = avatar->mInAir && !sitting;
        // The pose evaluated this frame (not hidden, not skipped by animation detail), drawn as itself
        const bool posed = avatar->mFSPosedFrame == frame && !avatar->isImpostor();

        // Animation detail skips a pose now and then: the feet keep their trackers over short gaps
        const bool recently_posed = now - track.mLastPosed <= POSE_GAP_S;
        if (sitting || (posed && !recently_posed))
        {
            for (Foot& foot : track.mFeet)
            {
                foot.mTracker.reset();
                foot.mLastPrintFrame = 0;
            }
        }
        if (posed || sitting || recently_posed)
        {
            track.mStride = fsweather::StrideTracker();
        }

        if (!posed)
        {
            // Root motion after a longer gap: alternating soles every stride at the feet's height, +1 the left foot
            if (!sitting && !recently_posed)
            {
                const LLVector3 root = avatar->getPositionAgent();
                const int side = track.mStride.advance(root, now);
                if (side != 0 && !flying)
                {
                    LLVector3 left = LLVector3::y_axis * rot;
                    left.mV[VZ] = 0.f;
                    left.normalize();
                    LLVector3 pos = root + left * (STRIDE_SIDE_M * (F32)side);
                    pos.mV[VZ] = fs_avatar_ground(avatar, pos);
                    add_print(pos, heading, sole_half_len, sole_ratio, pos.mV[VZ], fsweather::PRINT_ALLOW_FOOT);
                }
            }
            continue; // body prints wait for a pose
        }
        const U32 prev_posed_frame = track.mLastPosedFrame;
        track.mLastPosed = now;
        track.mLastPosedFrame = frame;

        // Feet: a press when a foot sets down, and along a foot dragged while down
        if (!sitting)
        {
            for (int f = 0; f < 2; ++f)
            {
                if (!feet[f])
                {
                    continue;
                }
                LLVector3 centre, axes[3];
                volume_axes(*feet[f], centre, axes);
                const Shape s = shape_from_axes(centre, axes, false);
                const LLVector3 point(centre.mV[VX], centre.mV[VY], s.mUnderside);
                Foot& foot = track.mFeet[f];
                if (foot.mTracker.advance(point, now) != fsweather::PRESS)
                {
                    continue;
                }
                // A press on the posed frame after the last one is a drag: fill the gap a slow frame left
                const F32 dist = sqrtf(dist_vec_squared2D(point, foot.mLastPrint));
                const int steps = foot.mLastPrintFrame != 0 && foot.mLastPrintFrame == prev_posed_frame && dist > DRAG_STEP_M
                                      ? llmin((int)ceilf(dist / DRAG_STEP_M), MAX_DRAG_PRINTS)
                                      : 1;
                // where the avatar stands, not where its skeleton's foot floats: the server's foot plane under the foot
                // (fs_avatar_ground); without one the estimate, which the foot itself must reach (fsweather::footPrintUnderside)
                F32 underside = 0.f;
                if (!foot_plane_at(avatar, point, underside))
                {
                    underside = fsweather::footPrintUnderside(point.mV[VZ], avatar->getPositionAgent().mV[VZ] - avatar->getPelvisToFoot());
                }
                for (int k = 1; k <= steps && !flying; ++k)
                {
                    const LLVector3 p = steps == 1 ? point : lerp(foot.mLastPrint, point, (F32)k / (F32)steps);
                    add_print(p, heading, sole_half_len, sole_ratio, underside, fsweather::PRINT_ALLOW_FOOT);
                }
                foot.mLastPrint = point;
                foot.mLastPrintFrame = frame;
            }
        }

        // Body: volumes near the avatar's lowest one press every BODY_STEP_M of their movement
        F32 lowest = F32_MAX;
        for (S32 i = 0; i < avatar->mNumCollisionVolumes; ++i)
        {
            LLVector3 centre, axes[3];
            volume_axes(avatar->mCollisionVolumes[i], centre, axes);
            lowest = llmin(lowest, shape_from_axes(centre, axes, false).mUnderside);
        }
        for (const auto& [i, lower_leg] : body)
        {
            LLVector3 centre, axes[3];
            volume_axes(avatar->mCollisionVolumes[i], centre, axes);
            const Shape s = shape_from_axes(centre, axes, false);
            if (lower_leg ? !fsweather::lowerLegPresses(s.mUnderside, lowest) : !fsweather::bodyPartPresses(s.mUnderside, lowest))
            {
                continue;
            }
            const auto last = track.mBodyLast.find(i);
            if (last != track.mBodyLast.end() && dist_vec_squared(last->second, centre) < BODY_STEP_M * BODY_STEP_M)
            {
                continue;
            }
            track.mBodyLast[i] = centre;
            if (!flying)
            {
                add_print(centre, s.mHeading, s.mHalfLen, s.mWidthRatio, s.mUnderside, fsweather::PRINT_ALLOW_BODY);
            }
        }
    }
    for (auto it = mAvatars.begin(); it != mAvatars.end();)
    {
        it = it->second.mSeen == frame ? std::next(it) : mAvatars.erase(it);
    }

    // Moving objects (the active list, as the water ripples read it): the small prims at the bottom of a
    // physical, fast or moving ridden linkset, every OBJECT_STEP_M of their movement, MAX_OBJECT_PRINTS a frame
    int object_budget = MAX_OBJECT_PRINTS;
    for (const LLPointer<LLViewerObject>& ptr : gObjectList.getActiveObjects())
    {
        LLViewerObject* root = ptr.get();
        if (!root || root->isDead() || root->isAvatar() || root->getParent() || root->isAttachment() || root->isAnimatedObject() ||
            root->mDrawable.isNull() || !root->getRegion())
        {
            continue;
        }
        if (dist_vec_squared(root->getPositionAgent(), camera) > AVATAR_RANGE_M * AVATAR_RANGE_M)
        {
            continue;
        }
        const bool physical = root->flagUsePhysics();
        const F32 speed = root->getVelocity().length();
        const LLViewerObject::const_child_list_t& children = root->getChildren();
        const bool ridden = speed > RIDDEN_MOVING &&
                            std::any_of(children.begin(), children.end(), [](const LLPointer<LLViewerObject>& c) { return c.notNull() && c->isAvatar(); });
        if (!fsweather::objectPresses(speed, physical, ridden, 0.f))
        {
            continue;
        }
        struct Candidate
        {
            LLViewerObject* mPrim;
            Shape mShape;
        };
        std::vector<Candidate> candidates;
        F32 lowest = F32_MAX;
        auto consider = [&](LLViewerObject* prim)
        {
            const LLVector3& scale = prim->getScale();
            if (!fsweather::objectPresses(speed, physical, ridden, 0.5f * llmax(scale.mV[VX], scale.mV[VY], scale.mV[VZ])))
            {
                return;
            }
            const LLQuaternion rot = prim->getRenderRotation();
            const LLVector3 axes[3] = { LLVector3::x_axis * rot * (0.5f * scale.mV[VX]), LLVector3::y_axis * rot * (0.5f * scale.mV[VY]),
                                        LLVector3::z_axis * rot * (0.5f * scale.mV[VZ]) };
            candidates.push_back({ prim, shape_from_axes(prim->getRenderPosition(), axes, true) });
            lowest = llmin(lowest, candidates.back().mShape.mUnderside);
        };
        consider(root);
        for (const LLPointer<LLViewerObject>& child : children)
        {
            if (child.notNull() && !child->isAvatar() && !child->isDead())
            {
                consider(child.get());
            }
        }
        for (const Candidate& c : candidates)
        {
            const Shape& s = c.mShape;
            if (s.mUnderside - lowest > fsweather::PRINT_ALLOW_OBJECT)
            {
                continue; // above the runners, it never reaches the snow
            }
            ObjectTrack& track = mObjects[c.mPrim->getID()];
            const bool fresh = track.mSeen == 0;
            track.mSeen = frame;
            if (object_budget <= 0 || (!fresh && dist_vec_squared(track.mLast, s.mCentre) < OBJECT_STEP_M * OBJECT_STEP_M))
            {
                continue; // over the budget it presses on a later frame, from where it last did
            }
            --object_budget;
            track.mLast = s.mCentre;
            add_print(s.mCentre, s.mHeading, s.mHalfLen, s.mWidthRatio, s.mUnderside, fsweather::PRINT_ALLOW_OBJECT);
        }
    }
    for (auto it = mObjects.begin(); it != mObjects.end();)
    {
        it = it->second.mSeen == frame ? std::next(it) : mObjects.erase(it);
    }
}

LLRenderTarget* FSSnowTrails::target()
{
    return mValid && mTarget.isComplete() ? &mTarget : nullptr;
}

void FSSnowTrails::release()
{
    mTarget.release();
    mQuad = nullptr;
    if (mPrintTexture)
    {
        glDeleteTextures(1, &mPrintTexture);
        mPrintTexture = 0;
    }
    if (mPrintBuffer)
    {
        glDeleteBuffers(1, &mPrintBuffer);
        mPrintBuffer = 0;
    }
    mInstances.clear();
    mInstances.shrink_to_fit();
    mValid = false;
    mFailed = false;
}

void FSSnowTrails::render()
{
    if (gCubeSnapshot)
    {
        return;
    }
    const FSWeather& weather = FSWeather::instance();
    // Drawn only while snow lies: snow falling on bare ground keeps the prints in the store, not a map
    if (!weather.active() || !weather.lyingSnow() || !weather.snowTrails() || !weather.snowLying())
    {
        if (mTarget.isComplete() || mFailed)
        {
            release();
        }
        return;
    }

    // No roof map or no snow memory (first frames, context loss, shader reload): not drawn, and no map
    // (target() null, fs_trail_rect.w 0) until drawn again
    FSShelterMap& shelter = FSShelterMap::instance();
    LLGLSLShader& program = gFSSnowTrailProgram;
    if (!shelter.target() || !FSSnowMemory::instance().current() || !program.isComplete() || mFailed)
    {
        mValid = false;
        return;
    }

    if (!mTarget.isComplete())
    {
        release();
        LLPointer<LLVertexBuffer> quad = new LLVertexBuffer(LLVertexBuffer::MAP_VERTEX);
        if (quad->allocateBuffer(4, 0))
        {
            LLStrider<LLVector3> vert;
            quad->getVertexStrider(vert);
            (vert++)->set(-1.f, -1.f, 0.f);
            (vert++)->set(1.f, -1.f, 0.f);
            (vert++)->set(-1.f, 1.f, 0.f);
            (vert++)->set(1.f, 1.f, 0.f);
            quad->unmapBuffer();
            mQuad = quad;
        }
        glGenBuffers(1, &mPrintBuffer);
        glGenTextures(1, &mPrintTexture);
        if (mQuad.isNull() || !mPrintBuffer || !mPrintTexture || !mTarget.allocate(TRAIL_RES, TRAIL_RES, GL_R16F))
        {
            LL_WARNS("FSWeather") << "Could not allocate the " << TRAIL_RES << "x" << TRAIL_RES << " trail map" << LL_ENDL;
            release();
            mFailed = true;
            return;
        }
    }

    // The square, centred on the camera, its corner on whole texels in global coordinates
    const LLVector3 camera = LLViewerCamera::getInstance()->getOrigin();
    const LLVector3d camera_global = gAgent.getPosGlobalFromAgent(camera);
    mCornerX = (S64)floor(camera_global.mdV[VX] / TRAIL_TEXEL) - TRAIL_RES / 2;
    mCornerY = (S64)floor(camera_global.mdV[VY] / TRAIL_TEXEL) - TRAIL_RES / 2;
    const LLVector3 corner = gAgent.getPosAgentFromGlobal(LLVector3d((F64)mCornerX * TRAIL_TEXEL, (F64)mCornerY * TRAIL_TEXEL, 0.0));
    const F32 side = (F32)(TRAIL_RES * TRAIL_TEXEL);

    // The prints within TRAIL_FADE_END of the camera, all in the square (its half side is larger), one pass over each
    // region near enough. Strength and the fade with distance are worked out here (fsSnowTrailV.glsl).
    mInstances.clear();
    for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
    {
        const U64 handle = region->getHandle();
        const std::deque<fsweather::SnowPrint>* prints = mStore.region(handle);
        if (!prints || prints->empty())
        {
            continue;
        }
        const LLVector3 origin = region->getOriginAgent();
        const F32 width = region->getWidth();
        const F32 near_x = llclamp(camera.mV[VX], origin.mV[VX], origin.mV[VX] + width) - camera.mV[VX];
        const F32 near_y = llclamp(camera.mV[VY], origin.mV[VY], origin.mV[VY] + width) - camera.mV[VY];
        if (near_x * near_x + near_y * near_y >= TRAIL_FADE_END * TRAIL_FADE_END)
        {
            continue;
        }
        const F32 fallen_now = fallen(handle);
        for (const fsweather::SnowPrint& p : *prints)
        {
            const F32 x = origin.mV[VX] + p.x;
            const F32 y = origin.mV[VY] + p.y;
            const F32 dx = x - camera.mV[VX];
            const F32 dy = y - camera.mV[VY];
            const F32 fade = llclamp((TRAIL_FADE_END - sqrtf(dx * dx + dy * dy)) / (TRAIL_FADE_END - TRAIL_FADE_START), 0.f, 1.f);
            if (!(fade > 0.f))
            {
                continue;
            }
            const F32 strength = fsweather::printStrength(fallen_now, p.fallen_at);
            if (fsweather::printGone(strength))
            {
                continue;
            }
            mInstances.emplace_back(x - corner.mV[VX], y - corner.mV[VY], p.heading, p.half_len);
            mInstances.emplace_back(p.width_ratio, p.underside, p.allowance, strength * fade);
            if (mInstances.size() >= MAX_TRAIL_PRINTS * 2)
            {
                break;
            }
        }
        if (mInstances.size() >= MAX_TRAIL_PRINTS * 2)
        {
            break;
        }
    }
    const GLsizei count = (GLsizei)(mInstances.size() / 2);

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("snow trails");

    static LLStaticHashedString s_prints("fs_trail_prints");
    static LLStaticHashedString s_draw("fs_trail_draw");
    static LLStaticHashedString s_debug("fs_trail_debug");
    static LLCachedControl<U32> trail_debug(gSavedSettings, "FSWeatherTrailDebug", 0);

    gGL.flush();
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable cull(GL_CULL_FACE);
    LLGLDisable scissor(GL_SCISSOR_TEST);
    LLGLEnable blend(GL_BLEND);
    gGL.setColorMask(true, true);

    mTarget.bindTarget();
    const GLfloat zero[4] = { 0.f, 0.f, 0.f, 0.f };
    glClearBufferfv(GL_COLOR, 0, zero);
    if (count > 0)
    {
        glBindBuffer(GL_TEXTURE_BUFFER, mPrintBuffer);
        glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)(mInstances.size() * sizeof(LLVector4)), mInstances.data(), GL_STREAM_DRAW);
        glBindBuffer(GL_TEXTURE_BUFFER, 0);

        program.bind();
        // a buffer texture has a target of its own: unit 0's 2D binding, which LLTexUnit tracks, is left alone
        gGL.getTexUnit(0)->activate();
        glBindTexture(GL_TEXTURE_BUFFER, mPrintTexture);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, mPrintBuffer); // attached after every upload: the store was replaced
        program.uniform1i(s_prints, 0);
        shelter.bindUniforms(program, 1);
        program.uniform4f(s_draw, corner.mV[VX], corner.mV[VY], side, 0.f);
        program.uniform1f(s_debug, (F32)trail_debug); // 2: the surface test skipped

        glBlendEquationSeparate(GL_MAX, GL_MAX);
        mQuad->setBuffer();
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD); // what the rest of the viewer expects

        gGL.getTexUnit(1)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(0)->activate();
        glBindTexture(GL_TEXTURE_BUFFER, 0);
        program.unbind();
    }
    mTarget.flush();
    mValid = true;
}

void FSSnowTrails::bindUniforms(LLGLSLShader& shader, S32 unit)
{
    static LLStaticHashedString s_map("fs_trail_map");
    static LLStaticHashedString s_rect("fs_trail_rect");
    static LLStaticHashedString s_debug("fs_trail_debug");
    static LLCachedControl<U32> trail_debug(gSavedSettings, "FSWeatherTrailDebug", 0);
    shader.uniform1f(s_debug, (F32)trail_debug); // 1 and 2: the map's value tints the snow red

    LLRenderTarget* map = target();
    if (unit < 0 || unit >= llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
    {
        LL_WARNS_ONCE("FSWeather") << "No texture unit left in " << shader.mName << " for the trail map" << LL_ENDL;
        map = nullptr;
    }
    else
    {
        shader.uniform1i(s_map, unit); // always its own unit, so the sampler never shares one with another sampler
    }
    if (!map)
    {
        shader.uniform4f(s_rect, 0.f, 0.f, 1.f, 0.f);
        return;
    }

    LLTexUnit* tex_unit = gGL.getTexUnit(unit);
    tex_unit->bind(map);
    tex_unit->setTextureFilteringOption(LLTexUnit::TFO_BILINEAR);
    tex_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
    gGL.getTexUnit(0)->activate();

    // agent space now: the corner is global, so a region crossing since the draw moves it with the frame
    const LLVector3 corner = gAgent.getPosAgentFromGlobal(LLVector3d((F64)mCornerX * TRAIL_TEXEL, (F64)mCornerY * TRAIL_TEXEL, 0.0));
    shader.uniform4f(s_rect, corner.mV[VX], corner.mV[VY], (F32)(TRAIL_RES * TRAIL_TEXEL), TRAIL_FADE_END);
}
