/**
 * @file fsobjectmotion.cpp
 * @brief FSRenderObjectCorrectionBlend: moving objects glide over small server corrections instead of jumping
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

#include "llviewerprecompiledheaders.h"
#include "fsrender/core/pipeline_internal.h"
#include "fsstatslog.h"

#include "fsrender/geometry/fsobjectmotion.h"

#include "lldrawable.h"
#include "llframetimer.h"
#include "llviewercontrol.h"
#include "llviewerobject.h"
#include "llvoavatarself.h"

namespace
{
// How long the drawn object takes to close the gap. Long enough to hide a jump, short enough that the drawn
// object never trails the real one by a noticeable amount.
constexpr F64 FS_CORRECTION_BLEND_SECONDS = 0.15;
// Bigger position corrections are real jumps (teleporting objects, region problems): drawn as before.
constexpr F32 FS_CORRECTION_MAX_POS = 2.f;
// Below this, a correction is not visible: nothing to blend.
constexpr F32 FS_CORRECTION_MIN_POS = 0.001f;
// Rotation corrections over this angle (radians, 60 degrees) are drawn as before.
constexpr F32 FS_CORRECTION_MAX_ANGLE = 1.0472f;
constexpr F32 FS_CORRECTION_MIN_ANGLE = 0.001f;

// FSObjectMotion stats, logged every 10 s at most when there were corrections. Main thread only.
struct FSCorrectionStats
{
    U32 mBlended = 0;
    U32 mSnapped = 0;           // over FS_CORRECTION_MAX_POS
    U32 mBuckets[4] = {};       // position error: under 5 cm, 5 to 25 cm, 25 cm to 1 m, 1 to 2 m
    F32 mMaxPos = 0.f;          // largest blended position error, m
    F32 mMaxAngle = 0.f;        // largest blended rotation error, degrees
    U32 mSeated = 0;            // blends on the object you sit on
    F32 mSeatedMax = 0.f;
    F64 mLastLog = 0.0;
};
FSCorrectionStats sStats;

void fs_correction_log(F64 now)
{
    if (now - sStats.mLastLog < 10.0)
    {
        return;
    }
    if (sStats.mBlended || sStats.mSnapped)
    {
        FS_STATS("FSObjectMotion") << "Moving object corrections, last 10 s (FSRenderObjectCorrectionBlend): "
                                   << sStats.mBlended << " blended (position error under 5 cm " << sStats.mBuckets[0]
                                   << ", 5-25 cm " << sStats.mBuckets[1] << ", 25 cm-1 m " << sStats.mBuckets[2]
                                   << ", 1-2 m " << sStats.mBuckets[3] << ", largest "
                                   << llformat("%.2f", sStats.mMaxPos) << " m and "
                                   << llformat("%.1f", sStats.mMaxAngle) << " deg), " << sStats.mSnapped
                                   << " over 2 m drawn as a jump; on the object you sit on " << sStats.mSeated
                                   << " blended, largest " << llformat("%.2f", sStats.mSeatedMax) << " m"
                                   << LL_ENDL;
    }
    const F64 last = now;
    sStats = FSCorrectionStats();
    sStats.mLastLog = last;
}

// How much of the gap is still drawn, 1 at the start and 0 at the end. Smoothstep, so the drawn object neither
// lurches when the blend starts nor when it ends.
F32 fs_correction_weight(F64 age)
{
    const F32 s = 1.f - (F32)llclamp(age / FS_CORRECTION_BLEND_SECONDS, 0.0, 1.0);
    return s * s * (3.f - 2.f * s);
}

bool fs_correction_eligible(LLViewerObject* obj)
{
    return obj->getPCode() == LL_PCODE_VOLUME && !obj->getParent() && !obj->isAvatar() && !obj->isSelected() &&
           !obj->isDead() && obj->mDrawable.notNull();
}

F32 fs_quat_angle(const LLQuaternion& q)
{
    return 2.f * acosf(llclamp(fabsf(q.mQ[VW]), 0.f, 1.f));
}

// The share w of rotation q. Not llmath's one-argument nlerp/lerp: lerp(t, q) builds w from q's z instead of its w
// (llquaternion.cpp), which turned a small correction into a near half turn at the start of every glide.
LLQuaternion fs_partial_rot(F32 w, const LLQuaternion& q)
{
    return nlerp(w, LLQuaternion::DEFAULT, q);
}
} // namespace

FSCorrectionBefore fsCorrectionBefore(LLViewerObject* obj, bool first_update)
{
    FSCorrectionBefore before;
    static LLCachedControl<bool> enabled(gSavedSettings, "FSRenderObjectCorrectionBlend", false);
    if (!enabled || first_update || !fs_correction_eligible(obj))
    {
        return before;
    }
    // What is on screen now: the real position plus what is left of a blend still running.
    before.mPos = obj->getPositionAgent();
    before.mRot = obj->getRotation();
    if (obj->mFSCorrStart > 0.0)
    {
        const F32 w = fs_correction_weight(LLFrameTimer::getElapsedSeconds() - obj->mFSCorrStart);
        before.mPos += obj->mFSCorrPos * w;
        before.mRot = fs_partial_rot(w, obj->mFSCorrRot) * before.mRot;
    }
    before.mValid = true;
    return before;
}

void fsCorrectionAfter(LLViewerObject* obj, const FSCorrectionBefore& before)
{
    if (!before.mValid)
    {
        return;
    }
    const F64 now = LLFrameTimer::getElapsedSeconds();
    fs_correction_log(now);

    // A stopped object is drawn by LLDrawable's own damping (stock), so it needs nothing from us.
    if (obj->isDead() || obj->getVelocity().isExactlyZero())
    {
        obj->mFSCorrStart = 0.0;
        return;
    }

    const LLVector3 pos_err = before.mPos - obj->getPositionAgent();
    const F32 pos_len = pos_err.length();
    if (!llfinite(pos_len) || pos_len > FS_CORRECTION_MAX_POS)
    {
        obj->mFSCorrStart = 0.0;
        ++sStats.mSnapped;
        return;
    }

    // drawn = err * real, so err = drawn * inverse(real)
    LLQuaternion rot_err = before.mRot * ~obj->getRotation();
    rot_err.normalize();
    if (rot_err.mQ[VW] < 0.f)
    {   // the same rotation the short way round, so the glide never turns the long way
        rot_err.mQ[VX] = -rot_err.mQ[VX];
        rot_err.mQ[VY] = -rot_err.mQ[VY];
        rot_err.mQ[VZ] = -rot_err.mQ[VZ];
        rot_err.mQ[VW] = -rot_err.mQ[VW];
    }
    F32 angle = fs_quat_angle(rot_err);
    if (!llfinite(angle) || angle > FS_CORRECTION_MAX_ANGLE)
    {
        rot_err = LLQuaternion::DEFAULT;
        angle = 0.f;
    }

    if (pos_len < FS_CORRECTION_MIN_POS && angle < FS_CORRECTION_MIN_ANGLE)
    {
        obj->mFSCorrStart = 0.0;
        return;
    }

    obj->mFSCorrPos = pos_err;
    obj->mFSCorrRot = rot_err;
    obj->mFSCorrStart = now;

    ++sStats.mBlended;
    sStats.mBuckets[pos_len < 0.05f ? 0 : pos_len < 0.25f ? 1 : pos_len < 1.f ? 2 : 3]++;
    sStats.mMaxPos = llmax(sStats.mMaxPos, pos_len);
    sStats.mMaxAngle = llmax(sStats.mMaxAngle, angle * RAD_TO_DEG);
    if (isAgentAvatarValid() && gAgentAvatarp->isSitting() && gAgentAvatarp->getRootEdit() == obj)
    {
        ++sStats.mSeated;
        sStats.mSeatedMax = llmax(sStats.mSeatedMax, pos_len);
    }
}

void fsCorrectionApply(LLViewerObject* obj, bool undamped, bool root, LLVector3& pos, LLQuaternion& rot)
{
    if (obj->mFSCorrStart <= 0.0)
    {
        return;
    }
    // Damped drawables (stopped or selected objects) and children are left to stock code; the blend ends.
    const F64 age = LLFrameTimer::getElapsedSeconds() - obj->mFSCorrStart;
    if (!undamped || !root || obj->isSelected() || age >= FS_CORRECTION_BLEND_SECONDS)
    {
        obj->mFSCorrStart = 0.0;
        return;
    }
    const F32 w = fs_correction_weight(age);
    pos += obj->mFSCorrPos * w;
    rot = fs_partial_rot(w, obj->mFSCorrRot) * rot;
}
