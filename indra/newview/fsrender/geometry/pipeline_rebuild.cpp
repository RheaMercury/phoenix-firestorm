/**
 * @file pipeline_rebuild.cpp
 * @brief Rendering pipeline: geometry rebuild queues and dirty marking. Split from pipeline.cpp.
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */


#include "llviewerprecompiledheaders.h"

#include "fsrender/core/pipeline_internal.h"
#include "fsstatslog.h" // <FS:Trish/> FSLogStats
#include "fsrender/geometry/fsvovolume.h" // FSRenderEffectiveDrawDistance
#include <algorithm> // <FS:Trish/> FSPerfInViewRebuildBudgetMs
#include <sstream> // <FS:Trish/> the rebuild spike log

bool LLPipeline::updateDrawableGeom(LLDrawable* drawablep)
{
    bool update_complete = drawablep->updateGeometry();
    if (update_complete && assertInitialized())
    {
        drawablep->setState(LLDrawable::BUILT);
    }
    return update_complete;
}

void LLPipeline::updateGL()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    {
        while (!LLGLUpdate::sGLQ.empty())
        {
            LLGLUpdate* glu = LLGLUpdate::sGLQ.front();
            glu->updateGL();
            glu->mInQ = false;
            LLGLUpdate::sGLQ.pop_front();
        }
    }
}

// <FS:Trish> FSPerfRebuildTimeBudget: rebuildPriorityGroups keeps the groups it held back at the front of the queue
// and scans them once a frame; clearing the queue ends that
static U32 sFSRebuildQueueClears = 0;
// The groups held back (out of view) the main camera cull found visible since the last scan (markNotCulled): between
// the full scans only these are taken out of the held ones and looked at again. Raw pointers, only compared.
static std::vector<LLSpatialGroup*> sFSRebuildSeen;
static bool sFSRebuildSeenOverflow = false;
// </FS:Trish>

// <FS:Trish>
void fsNoteRebuildGroupSeen(LLSpatialGroup* group)
{
    if (sFSRebuildSeen.size() < 65536)
    {
        sFSRebuildSeen.push_back(group);
    }
    else
    {
        sFSRebuildSeenOverflow = true;  // the next frame scans them all
    }
}
// </FS:Trish>

void LLPipeline::clearRebuildGroups()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    ++sFSRebuildQueueClears; // <FS:Trish/>
    LLSpatialGroup::sg_vector_t hudGroups;

    mGroupQ1Locked = true;
    // Iterate through all drawables on the priority build queue,
    for (LLSpatialGroup::sg_vector_t::iterator iter = mGroupQ1.begin();
         iter != mGroupQ1.end(); ++iter)
    {
        LLSpatialGroup* group = *iter;

        if (!group || group->isDead())
        {
            continue;
        }
        // If the group contains HUD objects, save the group
        if (group->isHUDGroup())
        {
            hudGroups.push_back(group);
        }
        // Else, no HUD objects so clear the build state
        else
        {
            group->clearState(LLSpatialGroup::IN_BUILD_Q1);
        }
    }

    // Clear the group
    mGroupQ1.clear();

    // Copy the saved HUD groups back in
    mGroupQ1.assign(hudGroups.begin(), hudGroups.end());
    mGroupQ1Locked = false;
}

void LLPipeline::clearRebuildDrawables()
{
    // Clear all drawables on the priority build queue,
    //for (LLDrawable::drawable_list_t::iterator iter = mBuildQ1.begin();
    for (LLDrawable::drawable_vector_t::iterator iter = mBuildQ1.begin(); // <FS:Trish/>
         iter != mBuildQ1.end(); ++iter)
    {
        LLDrawable* drawablep = *iter;
        if (drawablep && !drawablep->isDead())
        {
            drawablep->clearState(LLDrawable::IN_REBUILD_Q);
        }
    }
    mBuildQ1.clear();

    //clear all moving bridges
    for (LLDrawable::drawable_vector_t::iterator iter = mMovedBridge.begin();
         iter != mMovedBridge.end(); ++iter)
    {
        LLDrawable *drawablep = *iter;
        drawablep->clearState(LLDrawable::EARLY_MOVE | LLDrawable::MOVE_UNDAMPED | LLDrawable::ON_MOVE_LIST | LLDrawable::ANIMATED_CHILD);
    }
    mMovedBridge.clear();

    //clear all moving drawables
    for (LLDrawable::drawable_vector_t::iterator iter = mMovedList.begin();
         iter != mMovedList.end(); ++iter)
    {
        LLDrawable *drawablep = *iter;
        drawablep->clearState(LLDrawable::EARLY_MOVE | LLDrawable::MOVE_UNDAMPED | LLDrawable::ON_MOVE_LIST | LLDrawable::ANIMATED_CHILD);
    }
    mMovedList.clear();

    for (LLDrawable::drawable_vector_t::iterator iter = mShiftList.begin();
        iter != mShiftList.end(); ++iter)
    {
        LLDrawable *drawablep = *iter;
        drawablep->clearState(LLDrawable::EARLY_MOVE | LLDrawable::MOVE_UNDAMPED | LLDrawable::ON_MOVE_LIST | LLDrawable::ANIMATED_CHILD | LLDrawable::ON_SHIFT_LIST);
    }
    mShiftList.clear();
}

// <FS:Trish> Rebuild budget helpers (FSPerfRebuildTimeBudget)
// A group whose rebuild can wait until it comes into view: not a HUD group, not in a spatial bridge
// (avatars, attachments, selected or moving linksets, and every group whose draw infos point at a
// drawable's own matrix) and not seen by any camera, shadow cameras included, this frame or the last.
// postSort runs after this frame's world and shadow culls, so a group coming into view is rebuilt
// before the world camera draws it.
static bool fs_can_defer_group_rebuild(LLSpatialGroup* group)
{
    if (!group || group->isDead() || group->isHUDGroup())
    {
        return false;
    }
    LLSpatialPartition* part = group->getSpatialPartition();
    if (!part || part->isBridge())
    {
        return false;
    }
    return !group->isAnyRecentlyVisible();
}

// FSPerfGroupRebuildBudgetMs: time this frame spent rebuilding groups in view (their geometry, and the
// vertex fills after it). A detail change of one object rebuilds its whole group, so while the camera
// moves and many objects change detail, these rebuilds cost several milliseconds a frame. updateGeom
// reads it and, when it ran over the budget, applies fewer drawable updates (detail changes) the next
// frame, so they spread over more frames. A group in view is never drawn from stale geometry: only the
// change that would dirty it waits.
F32 sFSGroupRebuildMs = 0.f;
// FSRenderMovingRebuildBudget: time the last updateGeom spent applying drawable updates, which cause those rebuilds
static F32 sFSDrawableUpdateMs = 0.f;

// Drawables that must be updated this frame even when the rebuild queue is over its time budget.
static bool fs_is_priority_drawable_rebuild(LLDrawable* drawablep)
{
    // A snapshot's passes must all see the same geometry: an avatars only snapshot compares its
    // black and white passes, and a selected static linkset made active for it gets the bridge it
    // is drawn from in the first pass's rebuild (LLPipeline::beginAvatarOnlySnapshot), its root and
    // unselected parts too. Nothing waits during a snapshot.
    if (gSnapshot)
    {
        return true;
    }
    LLViewerObject* vobj = drawablep->getVObj();
    if (!vobj || vobj->isAvatar() || vobj->isSelected() || vobj->isHUDAttachment())
    {
        return true;
    }
    LLVOAvatar* avatar = vobj->getAvatar();
    return avatar && avatar->isSelf();
}
// </FS:Trish>

// <FS:Trish> FSPerfInViewRebuildBudgetMs, the mesh refills batched across groups (FSPerfParallelGeometryAcrossGroups),
// and the rebuild spike log (FSRebuildSpike)
// Changed groups the camera sees were all rebuilt in the frame they changed, however many and however big: selecting a
// big build in edit, or many objects updating at once, gave single frames of 150 to 300 ms. Past the budget, the rest
// of the priority groups and of the delayed mesh refills wait for a later frame, the most important first, and keep
// drawing their previous geometry meanwhile, as a group in the normal rebuild queue does. A group that has waited
// FS_REBUILD_MAX_WAIT_SECONDS goes ahead past the budget, oldest first, up to FS_REBUILD_FORCED_BUDGETS budgets in
// all; one that has waited FS_REBUILD_HARD_WAIT_SECONDS up to FS_REBUILD_HARD_BUDGETS, and past that one such group a
// frame, so none waits for good. (Every group that had waited two frames used to go ahead whatever the frame had
// spent: under a steady load the budget only delayed the work and released it in lumps of 40 to 80 ms, and two frames
// were 14 ms at 144 fps but 100 ms at 20. Then every group past the hard wait did: moving the camera through a busy
// place at a low frame rate, that was one lump of 280 ms.) Groups that never wait:
// HUDs, snapshots, avatars, and selected or the agent's own linksets (their bridges), so what you edit follows at once.
namespace
{
    constexpr F32 FS_REBUILD_SPIKE_MS = 30.f;       // a pass over this is logged, with its three slowest groups
    constexpr F32 FS_REBUILD_LOG_INTERVAL = 10.f;   // seconds between two spike lines, and between two stats lines
    constexpr F32 FS_REBUILD_MAX_WAIT_SECONDS = 0.1f;
    constexpr F32 FS_REBUILD_HARD_WAIT_SECONDS = 0.5f;
    constexpr F32 FS_REBUILD_FORCED_BUDGETS = 2.f;
    constexpr F32 FS_REBUILD_HARD_BUDGETS = 3.f;
    constexpr U32 FS_REBUILD_BATCH_BYTES = 2u * 1024u * 1024u; // geometry queued before a batch's fills run

    U32 sFSBudgetFrame = U32_MAX;
    F32 sFSBudgetSpentMs = 0.f;     // this frame's rebuilds in the budget, priority groups and mesh refills together
    F32 sFSBudgetWorstMs = 0.f;     // the most a frame spent, since the last stats line
    U32 sFSBudgetWaited = 0;        // frames a group waited (once a frame each), since the last stats line
    U32 sFSBudgetForced = 0;        // rebuilds over the budget because the group had waited its limit
    U32 sFSBudgetHeld = 0;          // groups past their wait held back again by the forced ceiling
    bool sFSBudgetHardPassed = false; // a group past the hard wait went ahead over every ceiling this frame
    F32 sFSBudgetLastLog = -1.f;
    F32 sFSSpikeLastLog = -100.f;
    U32 sFSSpikesUnlogged = 0;

    // The FSRebuildBudget line: what changed the objects whose groups were rebuilt, by where they are, and how much
    // the rebuilt priority groups held
    enum { FS_CAUSE_ATTACHMENT, FS_CAUSE_LINKSET, FS_CAUSE_STATIC, FS_CAUSE_PLACES };
    enum { FS_CAUSE_DETAIL, FS_CAUSE_SHAPE, FS_CAUSE_ALL, FS_CAUSE_POSITION, FS_CAUSE_MATERIAL, FS_CAUSE_COLOR,
           FS_CAUSE_TCOORD, FS_CAUSE_OTHER, FS_CAUSES };
    U32 sFSRebuildCauses[FS_CAUSE_PLACES][FS_CAUSES] = {};
    U32 sFSRebuiltGroups = 0;
    U64 sFSRebuiltBytes = 0;

    // the counts as text, and starts them again
    std::string fs_rebuild_causes()
    {
        static const char* const places[FS_CAUSE_PLACES] = { "attachments", "moving linksets", "still objects" };
        static const char* const causes[FS_CAUSES] = { "detail or a texture with alpha loaded", "shape", "everything",
                                                       "moved, resized or mesh loaded", "material", "colour",
                                                       "texture offset or animation", "other" };
        std::string out;
        for (U32 p = 0; p < FS_CAUSE_PLACES; ++p)
        {
            std::string part;
            for (U32 c = 0; c < FS_CAUSES; ++c)
            {
                if (sFSRebuildCauses[p][c])
                {
                    part += llformat("%s%s %u", part.empty() ? "" : ", ", causes[c], sFSRebuildCauses[p][c]);
                    sFSRebuildCauses[p][c] = 0;
                }
            }
            if (!part.empty())
            {
                out += llformat("; %s: %s", places[p], part.c_str());
            }
        }
        return out;
    }

    void fs_budget_frame()
    {
        const U32 frame = LLFrameTimer::getFrameCount();
        if (frame == sFSBudgetFrame)
        {
            return;
        }
        sFSBudgetFrame = frame;
        sFSBudgetWorstMs = llmax(sFSBudgetWorstMs, sFSBudgetSpentMs);
        sFSBudgetSpentMs = 0.f;
        sFSBudgetHardPassed = false;
        const F32 now = (F32)gFrameTimeSeconds;
        if (sFSBudgetLastLog < 0.f)
        {
            sFSBudgetLastLog = now;
        }
        else if (now - sFSBudgetLastLog >= FS_REBUILD_LOG_INTERVAL)
        {
            const std::string causes = fs_rebuild_causes();
            if (sFSBudgetWaited || sFSBudgetForced)
            {
                FS_STATS("FSRebuildBudget") << "Rebuilds of changed objects in view, last " << (S32)(now - sFSBudgetLastLog)
                                            << " s: groups waited " << sFSBudgetWaited << " frames in all, "
                                            << sFSBudgetForced << " rebuilt over the budget after waiting "
                                            << (S32)(FS_REBUILD_MAX_WAIT_SECONDS * 1000.f) << " ms, " << sFSBudgetHeld
                                            << " times one that had waited was held by the ceiling; the most a frame spent "
                                            << sFSBudgetWorstMs << " ms; " << sFSRebuiltGroups << " priority groups rebuilt, "
                                            << (sFSRebuiltBytes >> 20) << " MB of geometry; object updates" << causes << LL_ENDL;
            }
            sFSRebuiltGroups = 0;
            sFSRebuiltBytes = 0;
            sFSBudgetLastLog = now;
            sFSBudgetWaited = sFSBudgetForced = sFSBudgetHeld = 0;
            sFSBudgetWorstMs = 0.f;
        }
    }

    LLSpatialBridge* fs_group_bridge(LLSpatialGroup* group)
    {
        // a dead group's partition may already be deleted (a removed linkset's bridge, a removed region)
        if (group->isDead())
        {
            return nullptr;
        }
        LLSpatialPartition* part = group->getSpatialPartition();
        return part ? part->asBridge() : nullptr;
    }

    F32 fs_group_waited_seconds(const LLSpatialGroup* group, F32 now)
    {
        return group->mFSRebuildWaitSince > 0.f ? now - group->mFSRebuildWaitSince : 0.f;
    }

    bool fs_group_waited_enough(const LLSpatialGroup* group, F32 now)
    {
        return group->mFSRebuildWaitSince > 0.f && fs_group_waited_seconds(group, now) >= FS_REBUILD_MAX_WAIT_SECONDS;
    }

    // a group that is rebuilt whatever the frame has spent
    bool fs_group_rebuilds_now(LLSpatialGroup* group)
    {
        if (gSnapshot || group->isHUDGroup())
        {
            return true;
        }
        LLSpatialBridge* bridge = fs_group_bridge(group);
        return bridge && bridge->mDrawable && fs_is_priority_drawable_rebuild(bridge->mDrawable);
    }

    // Whether the group is rebuilt now: inside the budget anything is; past it, those that never wait, and those that
    // have waited their time while the frame is under the ceiling for it. forced: when it is let through over the
    // budget for having waited.
    bool fs_group_may_rebuild(LLSpatialGroup* group, F32 now, F32 budget_ms, bool& forced)
    {
        forced = false;
        if (sFSBudgetSpentMs < budget_ms || fs_group_rebuilds_now(group))
        {
            return true;
        }
        if (fs_group_waited_enough(group, now))
        {
            const bool hard = fs_group_waited_seconds(group, now) >= FS_REBUILD_HARD_WAIT_SECONDS;
            if (sFSBudgetSpentMs < budget_ms * (hard ? FS_REBUILD_HARD_BUDGETS : FS_REBUILD_FORCED_BUDGETS))
            {
                forced = true;
                return true;
            }
            if (hard && !sFSBudgetHardPassed)
            {
                sFSBudgetHardPassed = true;
                forced = true;
                return true;
            }
            ++sFSBudgetHeld;
        }
        return false;
    }

    // a group left for a later frame: when it started waiting, and its wait counted once a frame
    void fs_group_wait(LLSpatialGroup* group, F32 now, U32 frame)
    {
        if (group->mFSRebuildWaitSince <= 0.f)
        {
            group->mFSRebuildWaitSince = llmax(now, 1e-3f);
        }
        if (group->mFSRebuildWaitFrame != frame)
        {
            group->mFSRebuildWaitFrame = frame;
            ++sFSBudgetWaited;
        }
    }

    // the group's size as seen from the camera: its radius over its distance
    F32 fs_group_rebuild_score(LLSpatialGroup* group, const LLVector3& eye)
    {
        LLVector3 centre;
        F32 radius = 0.f;
        LLSpatialBridge* bridge = fs_group_bridge(group);
        if (bridge && bridge->mDrawable)
        {   // a bridge's bounds are in its own space
            centre = bridge->mDrawable->getPositionAgent();
            radius = bridge->mDrawable->getRadius();
        }
        else
        {
            const LLVector4a* bounds = group->getObjectBounds();
            centre.set(bounds[0].getF32ptr());
            radius = bounds[1].getLength3().getF32();
        }
        return radius / llmax((centre - eye).length() - radius, 1.f);
    }

    // those rebuilt whatever the budget first, then those that waited their time (oldest first), then the biggest on
    // screen. The lists are ordered several times a frame (the shared shadow sort, then postSort): one already ordered
    // this frame and not changed since is left as it is.
    void fs_order_for_rebuild(LLSpatialGroup::sg_vector_t& groups, F32 now)
    {
        if (groups.size() < 2)
        {
            return;
        }
        struct Ordered
        {
            const void* mList = nullptr;
            U32 mFrame = U32_MAX;
            size_t mSize = 0;
            const LLSpatialGroup* mFront = nullptr;
            const LLSpatialGroup* mBack = nullptr;
        };
        static Ordered sOrdered[2];
        const U32 frame = LLFrameTimer::getFrameCount();
        for (const Ordered& o : sOrdered)
        {
            if (o.mList == &groups && o.mFrame == frame && o.mSize == groups.size() && o.mFront == groups.front().get() &&
                o.mBack == groups.back().get())
            {
                return;
            }
        }
        const LLVector3 eye = LLViewerCamera::getInstance()->getOrigin();
        struct Key
        {
            S32 mTier;  // 2 rebuilt whatever, 1 waited its time, 0 the rest, -1 dead
            F32 mValue; // waited seconds, or the on-screen size
            U32 mIndex;
        };
        static std::vector<Key> keys;
        keys.clear();
        keys.reserve(groups.size());
        for (U32 i = 0; i < (U32)groups.size(); ++i)
        {
            LLSpatialGroup* group = groups[i].get();
            Key key{ -1, 0.f, i };
            if (group && !group->isDead())
            {
                if (fs_group_rebuilds_now(group))
                {
                    key.mTier = 2;
                }
                else if (fs_group_waited_enough(group, now))
                {
                    key.mTier = 1;
                    key.mValue = fs_group_waited_seconds(group, now);
                }
                else
                {
                    key.mTier = 0;
                    key.mValue = fs_group_rebuild_score(group, eye);
                }
            }
            keys.push_back(key);
        }
        std::stable_sort(keys.begin(), keys.end(), [](const Key& a, const Key& b)
                         { return a.mTier != b.mTier ? a.mTier > b.mTier : a.mValue > b.mValue; });
        LLSpatialGroup::sg_vector_t ordered;
        ordered.reserve(groups.size());
        for (const Key& key : keys)
        {
            ordered.push_back(groups[key.mIndex]);
        }
        groups.swap(ordered);
        Ordered& slot = sOrdered[sOrdered[0].mList == &groups ? 0 : 1];
        slot = Ordered{ &groups, frame, groups.size(), groups.front().get(), groups.back().get() };
    }

    // One pass over a rebuild list: its total, and its three slowest groups for the spike log
    struct FSRebuildPass
    {
        struct Note
        {
            F32 mMs = 0.f;
            U32 mObjects = 0;
            U32 mKB = 0;
            bool mBridge = false;
            bool mSelected = false;
            bool mWaited = false;
            LLUUID mId; // the linkset's root
        };
        const char* mWhat;
        F32 mTotalMs = 0.f;
        U32 mGroups = 0;
        Note mTop[3];
        // FSPerfParallelGeometryAcrossGroups: the main thread's part, the batched fills, the upload
        F32 mQueueMs = 0.f;
        F32 mFillMs = 0.f;
        F32 mUploadMs = 0.f;
        U32 mBatches = 0;
        // buffers other code had left mapped, uploaded before the pass so no group of it is charged for them
        F32 mPendingMs = 0.f;
        // faces filled on the main thread, which the workers can't take
        U32 mSerialFaces = 0;
        U32 mSerialVerts = 0;

        explicit FSRebuildPass(const char* what) : mWhat(what) {}

        // Uploads what is still mapped (rebuildGeom leaves its buffers mapped for the next flush), timed apart
        void flushPending()
        {
            LLTimer timer;
            LLVertexBuffer::flushBuffers();
            const F32 ms = timer.getElapsedTimeF32().value() * 1000.f;
            mPendingMs += ms;
            mTotalMs += ms;
        }

        void note(LLSpatialGroup* group, F32 ms, bool waited)
        {
            mTotalMs += ms;
            ++mGroups;
            if (ms <= mTop[2].mMs)
            {
                return;
            }
            Note n;
            n.mMs = ms;
            n.mObjects = group->isDead() ? 0 : group->getElementCount();
            n.mKB = group->mGeometryBytes / 1024;
            LLSpatialBridge* bridge = group->isDead() ? nullptr : fs_group_bridge(group);
            n.mBridge = bridge != nullptr;
            n.mSelected = bridge && bridge->mDrawable && bridge->mDrawable->getVObj() &&
                          bridge->mDrawable->getVObj()->isSelected();
            if (n.mBridge && bridge->mDrawable && bridge->mDrawable->getVObj())
            {
                n.mId = bridge->mDrawable->getVObj()->getID();
            }
            n.mWaited = waited;
            U32 at = 2;
            while (at > 0 && mTop[at - 1].mMs < ms)
            {
                mTop[at] = mTop[at - 1];
                --at;
            }
            mTop[at] = n;
        }

        ~FSRebuildPass()
        {
            if (mTotalMs < FS_REBUILD_SPIKE_MS)
            {
                return;
            }
            const F32 now = (F32)gFrameTimeSeconds;
            if (now - sFSSpikeLastLog < FS_REBUILD_LOG_INTERVAL)
            {
                ++sFSSpikesUnlogged;
                return;
            }
            sFSSpikeLastLog = now;
            std::ostringstream out;
            out << "Rebuild of " << mWhat << " took " << mTotalMs << " ms for " << mGroups << " groups; slowest:";
            for (const Note& n : mTop)
            {
                if (n.mMs <= 0.f)
                {
                    break;
                }
                out << " " << n.mMs << " ms (" << n.mObjects << " objects, " << n.mKB << " KB of geometry"
                    << (n.mBridge ? ", a linkset of its own " + n.mId.asString().substr(0, 8) : std::string(", static")) << (n.mSelected ? ", selected" : "")
                    << (n.mWaited ? ", had waited" : "") << ");";
            }
            if (mPendingMs >= 0.1f)
            {
                out << " uploads left mapped by earlier work " << mPendingMs << " ms;";
            }
            if (mBatches)
            {
                out << " main thread " << mQueueMs << " ms, " << mBatches << " batched fills " << mFillMs
                    << " ms, upload " << mUploadMs << " ms;";
            }
            if (mSerialFaces)
            {
                out << " " << mSerialFaces << " faces (" << mSerialVerts << " vertices) filled on the main thread;";
            }
            if (sFSSpikesUnlogged)
            {
                out << " " << sFSSpikesUnlogged << " more spikes since the last line";
                sFSSpikesUnlogged = 0;
            }
            LL_WARNS("FSRebuildSpike") << out.str() << LL_ENDL;
        }
    };
}

// postSort and the shared shadow sort: the delayed mesh refills (LLSpatialGroup::rebuildMesh), within the budget.
// Rebuilds done outside the budgeted loops still use the frame: the in-view groups after them get what is left.
void fs_note_rebuild_cause(const LLDrawable* drawable, bool lod_only)
{
    const LLViewerObject* object = drawable ? drawable->getVObj() : nullptr;
    if (!object)
    {
        return;
    }
    const U32 place = object->isAttachment() ? FS_CAUSE_ATTACHMENT
                      : drawable->isState(LLDrawable::ACTIVE) ? FS_CAUSE_LINKSET : FS_CAUSE_STATIC;
    const LLVOVolume* volume = drawable->getVOVolume();
    // isState is true for any of the bits, these need all of them
    auto has = [drawable](U32 states) { return (drawable->getState() & states) == states; };
    const U32 cause = lod_only ? FS_CAUSE_DETAIL
                      : volume && volume->getVolumeChanged() ? FS_CAUSE_SHAPE
                      : has(LLDrawable::REBUILD_ALL) ? FS_CAUSE_ALL
                      : has(LLDrawable::REBUILD_POSITION) ? FS_CAUSE_POSITION
                      : has(LLDrawable::REBUILD_MATERIAL) ? FS_CAUSE_MATERIAL
                      : has(LLDrawable::REBUILD_COLOR) ? FS_CAUSE_COLOR
                      : has(LLDrawable::REBUILD_TCOORD) ? FS_CAUSE_TCOORD : FS_CAUSE_OTHER;
    ++sFSRebuildCauses[place][cause];
}

namespace
{
    // FSPerfParallelGeometryAcrossGroups: the groups' fills are queued, and run together on the workers once about
    // FS_REBUILD_BATCH_BYTES of geometry is queued and at the end, followed by one buffer flush. A group's time is its
    // own queueing plus its share (by geometry size) of its batch's fills and upload. The caller holds the groups.
    class FSRebuildBatch
    {
    public:
        explicit FSRebuildBatch(FSRebuildPass& pass) : mPass(pass) {}

        // before a group is rebuilt; false when nothing is batched (the setting is off)
        bool open()
        {
            if (!mOpen)
            {
                mOpen = FSParallelGeometry::beginBatch();
            }
            return mOpen;
        }

        bool full() const { return mBytes >= FS_REBUILD_BATCH_BYTES; }

        void add(LLSpatialGroup* group, F32 queue_ms, bool waited)
        {
            mPass.mQueueMs += queue_ms;
            mGroups.push_back({ group, queue_ms, waited, group->mGeometryBytes });
            mBytes += group->mGeometryBytes;
        }

        // runs the fills and uploads them; the milliseconds they took, charged to the budget
        F32 run()
        {
            if (!mOpen)
            {
                return 0.f;
            }
            mOpen = false;
            LLTimer timer;
            FSParallelGeometry::endBatch();
            const F32 fill_ms = timer.getElapsedTimeF32().value() * 1000.f;
            timer.reset();
            LLVertexBuffer::flushBuffers();
            const F32 upload_ms = timer.getElapsedTimeF32().value() * 1000.f;
            const F32 shared_ms = fill_ms + upload_ms;
            sFSBudgetSpentMs += shared_ms;
            mPass.mFillMs += fill_ms;
            mPass.mUploadMs += upload_ms;
            ++mPass.mBatches;
            for (const Batched& b : mGroups)
            {
                const F32 share = mBytes ? shared_ms * (F32)b.mBytes / (F32)mBytes : shared_ms / (F32)mGroups.size();
                mPass.note(b.mGroup, b.mQueueMs + share, b.mWaited);
            }
            mGroups.clear();
            mBytes = 0;
            return shared_ms;
        }

    private:
        struct Batched
        {
            LLSpatialGroup* mGroup;
            F32 mQueueMs;
            bool mWaited;
            U32 mBytes;
        };
        FSRebuildPass& mPass;
        std::vector<Batched> mGroups;
        U32 mBytes = 0;
        bool mOpen = false;
    };
}

void fs_rebuild_budget_charge(F32 ms)
{
    fs_budget_frame();
    sFSBudgetSpentMs += ms;
}

// Groups that wait stay in groups for the next call.
void fs_rebuild_mesh_groups(LLSpatialGroup::sg_vector_t& groups)
{
    if (groups.empty())
    {
        return;
    }
    static LLCachedControl<F32> budget_ms(gSavedSettings, "FSPerfInViewRebuildBudgetMs", 8.f);
    fs_budget_frame();
    const U32 frame = LLFrameTimer::getFrameCount();
    const F32 now = (F32)gFrameTimeSeconds;
    const bool budgeted = budget_ms > 0.f && !gSnapshot;
    if (budgeted)
    {
        fs_order_for_rebuild(groups, now);
    }
    LLSpatialGroup::sg_vector_t waiting;
    FSRebuildPass pass("delayed mesh refills");
    LLTimer timer;
    U32 serial_faces = 0;
    U32 serial_verts = 0;
    FSParallelGeometry::takeSerialCounts(serial_faces, serial_verts); // count from here on
    if (budgeted)
    {
        pass.flushPending(); // what earlier rebuilds left mapped, not charged to these groups
    }

    FSRebuildBatch batch(pass);

    for (LLPointer<LLSpatialGroup>& group : groups)
    {
        if (group.isNull() || group->isDead())
        {
            continue;
        }
        if (batch.full())
        {
            sFSGroupRebuildMs += batch.run(); // its time counts against the budget before the next group is let through
        }
        bool forced = false;
        if (budgeted && !fs_group_may_rebuild(group, now, budget_ms, forced))
        {
            fs_group_wait(group, now, frame);
            waiting.push_back(group);
            continue;
        }
        const bool waited = group->mFSRebuildWaitSince > 0.f;
        if (forced)
        {
            ++sFSBudgetForced;
        }
        const bool in_batch = batch.open();
        timer.reset();
        group->rebuildMesh();
        const F32 ms = timer.getElapsedTimeF32().value() * 1000.f;
        group->mFSRebuildWaitSince = 0.f;
        sFSBudgetSpentMs += ms;
        sFSGroupRebuildMs += ms;
        if (in_batch)
        {   // groups holds a reference to it until the batch has run
            batch.add(group, ms, waited);
        }
        else
        {
            pass.note(group, ms, waited);
        }
    }
    sFSGroupRebuildMs += batch.run();
    FSParallelGeometry::takeSerialCounts(pass.mSerialFaces, pass.mSerialVerts);
    groups.swap(waiting);
}
// </FS:Trish>

void LLPipeline::rebuildPriorityGroups()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("rebuildPriorityGroups");

    LLTimer update_timer;
    assertInitialized();

    // <FS:Trish> its own time in the long frame log, apart from the caller's
    //gMeshRepo.notifyLoadedMeshes();
    {
        FS_RECORD_BLOCK_TIME(FTM_FS_MESH_REPO_NOTIFY);
        gMeshRepo.notifyLoadedMeshes();
    }
    // </FS:Trish>

    // <FS:Trish> Keep groups that are out of view queued until they come into view
    static LLCachedControl<bool> rebuild_budget(gSavedSettings, "FSPerfRebuildTimeBudget", false);
    // postSort runs this for the camera and again for every shadow pass. Once a frame's scan left only
    // deferred groups, the next passes would scan the same list again: skip that until something new is
    // queued. A group comes into view in the camera cull, which runs before the shadow passes and so
    // before the frame's first scan, and the groups a shadow pass sees are rebuilt by its own postSort loop.
    static U32 s_fs_scan_frame = U32_MAX;
    static size_t s_fs_left_queued = 0;
    static size_t s_fs_held = 0;    // of those, the first ones: held back out of view (the rest wait for the budget)
    static U32 s_fs_clears = 0;
    const U32 fs_frame = LLFrameTimer::getFrameCount();
    // the queue still starts with what the last call left (markRebuild only appends, clearRebuildGroups counts)
    const bool fs_intact = rebuild_budget && s_fs_scan_frame != U32_MAX && s_fs_clears == sFSRebuildQueueClears &&
                           mGroupQ1.size() >= s_fs_left_queued;
    const bool fs_scanned = fs_intact && fs_frame == s_fs_scan_frame;
    if (fs_scanned && mGroupQ1.size() == s_fs_left_queued)
    {
        return;
    }
    // Something was queued since: the groups held back earlier this frame are still at the front, and would be held
    // back again, as nothing that decides it changes within a frame (visibility from the camera cull,
    // gFrameTimeSeconds, the frame's budget spent). Set them aside unscanned and scan the new ones; with particles
    // queued in every pass, thousands of waiting groups were scanned again for each shadow pass.
    // The first call of a frame: a held back group is let go when it comes into view, which the camera cull notes
    // (fsNoteRebuildGroupSeen), so only those are taken out of the held ones and scanned, without reading the
    // thousands of others; every 8th frame, and after the notes overflowed, all of them are scanned again, which also
    // catches a group seen only by another camera.
    LLSpatialGroup::sg_vector_t fs_held;
    LLSpatialGroup::sg_vector_t deferred_groups;
    if (fs_scanned && s_fs_left_queued)
    {
        fs_held.assign(std::make_move_iterator(mGroupQ1.begin()),
                       std::make_move_iterator(mGroupQ1.begin() + s_fs_held));
        deferred_groups.assign(std::make_move_iterator(mGroupQ1.begin() + s_fs_held),
                               std::make_move_iterator(mGroupQ1.begin() + s_fs_left_queued));
        mGroupQ1.erase(mGroupQ1.begin(), mGroupQ1.begin() + s_fs_left_queued);
    }
    else if (fs_intact && s_fs_held && (fs_frame & 7) != 0 && !sFSRebuildSeenOverflow)
    {
        std::sort(sFSRebuildSeen.begin(), sFSRebuildSeen.end());
        size_t kept = 0;
        fs_held.reserve(s_fs_held);
        for (size_t i = 0; i < s_fs_held; ++i)
        {
            if (std::binary_search(sFSRebuildSeen.begin(), sFSRebuildSeen.end(), mGroupQ1[i].get()))
            {
                mGroupQ1[kept++] = std::move(mGroupQ1[i]);
            }
            else
            {
                fs_held.push_back(std::move(mGroupQ1[i]));
            }
        }
        mGroupQ1.erase(mGroupQ1.begin() + kept, mGroupQ1.begin() + s_fs_held);
    }
    if (!fs_scanned)
    {
        sFSRebuildSeen.clear();
        sFSRebuildSeenOverflow = false;
    }
    // </FS:Trish>

    mGroupQ1Locked = true;
    LLTimer fs_rebuild_timer; // <FS:Trish/> FSPerfGroupRebuildBudgetMs
    // <FS:Trish> FSPerfInViewRebuildBudgetMs: the most important first; past the budget the rest wait for a later frame
    static LLCachedControl<F32> fs_inview_budget(gSavedSettings, "FSPerfInViewRebuildBudgetMs", 8.f);
    fs_budget_frame();
    const bool fs_budgeted = fs_inview_budget > 0.f && !gSnapshot;
    const F32 fs_now = (F32)gFrameTimeSeconds;
    if (fs_budgeted)
    {
        // FSPerfRebuildTimeBudget: the groups out of view wait whatever their order (the loop below), and there are
        // thousands of them: set aside first, so only the rest are ordered. Ordering them all cost about 1 ms a frame.
        if (rebuild_budget)
        {
            size_t kept = 0;
            for (size_t i = 0; i < mGroupQ1.size(); ++i)
            {
                if (fs_can_defer_group_rebuild(mGroupQ1[i]))
                {
                    fs_held.push_back(std::move(mGroupQ1[i]));
                }
                else
                {
                    if (kept != i)
                    {
                        mGroupQ1[kept] = std::move(mGroupQ1[i]);
                    }
                    ++kept;
                }
            }
            mGroupQ1.resize(kept);
        }
        fs_order_for_rebuild(mGroupQ1, fs_now);
    }
    FSRebuildPass fs_pass("priority groups");
    FSRebuildBatch fs_batch(fs_pass);   // most groups are too small to wake the workers for: filled together
    U32 fs_serial_faces = 0;
    U32 fs_serial_verts = 0;
    FSParallelGeometry::takeSerialCounts(fs_serial_faces, fs_serial_verts); // count from here on
    LLTimer fs_group_timer;
    if (fs_budgeted)
    {
        fs_pass.flushPending();
    }
    // </FS:Trish>
    // Iterate through all drawables on the priority build queue,
    for (LLSpatialGroup::sg_vector_t::iterator iter = mGroupQ1.begin();
         iter != mGroupQ1.end(); ++iter)
    {
        LLSpatialGroup* group = *iter;
        // <FS:Trish> A group that waited from an earlier frame can have died since (its linkset or region removed),
        // and its partition may be deleted: drop it, as stock does (rebuildGeom does nothing for a dead group)
        if (group->isDead())
        {
            group->clearState(LLSpatialGroup::IN_BUILD_Q1);
            continue;
        }
        // still IN_BUILD_Q1, so markRebuild won't queue it twice
        if (rebuild_budget && fs_can_defer_group_rebuild(group))
        {
            fs_held.push_back(group);
            continue;
        }
        if (fs_batch.full())
        {
            fs_batch.run(); // its time counts against the budget before the next group is let through
        }
        // FSPerfInViewRebuildBudgetMs: one that waits is still IN_BUILD_Q1 too, and keeps its old draw infos
        bool fs_forced = false;
        if (fs_budgeted && !fs_group_may_rebuild(group, fs_now, fs_inview_budget, fs_forced))
        {
            fs_group_wait(group, fs_now, fs_frame);
            deferred_groups.push_back(group);
            continue;
        }
        if (fs_forced)
        {
            ++sFSBudgetForced;
        }
        const bool fs_waited = group->mFSRebuildWaitSince > 0.f;
        const bool fs_in_batch = fs_budgeted && fs_batch.open();
        fs_group_timer.reset();
        // </FS:Trish>
        group->rebuildGeom();
        group->clearState(LLSpatialGroup::IN_BUILD_Q1);
        // <FS:Trish> FSPerfInViewRebuildBudgetMs and the spike log. With the budget on, the group's upload is counted
        // with it: rebuildGeom leaves its buffers mapped, and the next flush (the first mesh refill in postSort) took
        // every group's upload, 30 to 40 ms after a big build changed, outside any budget. In a batch the upload
        // comes with the fills, and is shared out then.
        if (fs_budgeted && !fs_in_batch)
        {
            LLVertexBuffer::flushBuffers();
        }
        const F32 fs_ms = fs_group_timer.getElapsedTimeF32().value() * 1000.f;
        group->mFSRebuildWaitSince = 0.f;
        sFSBudgetSpentMs += fs_ms;
        if (fs_in_batch)
        {   // mGroupQ1 holds a reference to it until the batch has run
            fs_batch.add(group, fs_ms, fs_waited);
        }
        else
        {
            fs_pass.note(group, fs_ms, fs_waited);
        }
        ++sFSRebuiltGroups;
        sFSRebuiltBytes += group->mGeometryBytes;
        // </FS:Trish>
    }
    // <FS:Trish>
    fs_batch.run();
    FSParallelGeometry::takeSerialCounts(fs_pass.mSerialFaces, fs_pass.mSerialVerts);
    sFSGroupRebuildMs += fs_rebuild_timer.getElapsedTimeF32().value() * 1000.f;
    // </FS:Trish>

    // <FS:Trish> Swap instead of copying the pointers, the old saved groups are released by the clear just the same
    //mGroupSaveQ1 = mGroupQ1;
    mGroupSaveQ1.swap(mGroupQ1);
    // </FS:Trish>
    mGroupQ1.clear();
    // <FS:Trish> what is left queued now is all deferred: the held back first, then the ones waiting for the budget
    s_fs_held = fs_held.size();
    fs_held.insert(fs_held.end(), std::make_move_iterator(deferred_groups.begin()),
                   std::make_move_iterator(deferred_groups.end()));
    mGroupQ1.swap(fs_held);
    // </FS:Trish>
    mGroupQ1Locked = false;
    // <FS:Trish>
    s_fs_scan_frame = fs_frame;
    s_fs_left_queued = mGroupQ1.size();
    s_fs_clears = sFSRebuildQueueClears;
    // </FS:Trish>

}

void LLPipeline::updateGeom(F32 max_dtime)
{
    LLTimer update_timer;
    LLPointer<LLDrawable> drawablep;

    LL_RECORD_BLOCK_TIME(FTM_GEO_UPDATE);
    if (gCubeSnapshot)
    {
        return;
    }

    assertInitialized();

    fs_flush_distance_cull(); // <FS:Trish/> FSRenderEffectiveDrawDistance: groups of objects that went past their distance or came back

    // <FS:Trish> Avatars only snapshot: the preview session's selected linksets go back to static
    // once it is over, before this frame's rebuilds
    if (!gSnapshot && !mAvatarOnlyActivated.empty())
    {
        fs_check_avatar_only_session();
    }
    // </FS:Trish>

    // notify various object types to reset internal cost metrics, etc.
    // for now, only LLVOVolume does this to throttle LOD changes
    LLVOVolume::preUpdateGeom();

    // <FS:Trish> Respect max_dtime: once over budget, leave the remaining non-priority drawables queued for the next frame
    static LLCachedControl<bool> rebuild_budget(gSavedSettings, "FSPerfRebuildTimeBudget", false);
    U32 num_updated = 0;
    bool over_budget = false;
    fs_update_camera_motion();
    bool fs_throttling = false;
    F32 fs_loop_cap_s = 0.f; // FSRenderMovingRebuildBudget: the drawable loop's own time cap, 0 for none
    // FSPerfGroupRebuildBudgetMs: fewer drawable updates while the group rebuilds they cause run over
    // budget, only while the camera moves fast: once it settles, detail catches up at full speed.
    // Smoothed over a few frames, so one heavy frame doesn't stall detail changes. Independent of
    // FSPerfRebuildTimeBudget, whose time limit it uses while it throttles.
    {
        static LLCachedControl<F32> group_budget_ms(gSavedSettings, "FSPerfGroupRebuildBudgetMs", 4.f);
        static F32 s_group_ms_avg = 0.f;
        const F32 last_group_ms = sFSGroupRebuildMs; // FSRenderMovingRebuildBudget
        s_group_ms_avg = s_group_ms_avg * 0.6f + sFSGroupRebuildMs * 0.4f;
        sFSGroupRebuildMs = 0.f;
        // FSRenderMovingRebuildBudget: also while walking (FSRenderLighterWhileMoving), with a budget of what the
        // last frame left of the target frame time, between 1 ms and FSPerfGroupRebuildBudgetMs
        // and for a moment after the camera settles, so the backlog of the walk spreads over a few frames
        // instead of landing in the first still one
        FSMoving::noteGroupRebuildMs(last_group_ms);
        const bool walk_budget = (FSMoving::rebuildBudget() || FSMoving::rebuildSettling()) && group_budget_ms > 0.f;
        F32 budget_ms = group_budget_ms;
        if (walk_budget)
        {
            budget_ms = FSMoving::frameRebuildBudgetMs(group_budget_ms, (F32)gFrameIntervalSeconds.value() * 1000.f, last_group_ms);
        }
        static U32 s_frames = 0;
        static U32 s_throttled = 0;
        static F32 s_peak_ms = 0.f;
        static LLFrameTimer s_log_timer;
        ++s_frames;
        s_peak_ms = llmax(s_peak_ms, s_group_ms_avg);
        if ((sFSCameraMovingFast || walk_budget) && group_budget_ms > 0.f && s_group_ms_avg > budget_ms)
        {
            max_dtime *= llclamp(budget_ms / s_group_ms_avg, 0.1f, 1.f);
            fs_throttling = true;
            ++s_throttled;
        }
        // FSRenderMovingRebuildBudget: the throttle above reacts a frame late, after a burst of detail changes
        // already cost a 20-30 ms frame. While moving, the drawable updates are also capped up front to what
        // should cause about the budget's worth of group rebuilds, from how many ms of rebuilds a ms of updates
        // has been causing lately. At least one drawable is always updated.
        // The cap is timed from the start of the drawable loop (fs_loop_cap_s), not from the start of updateGeom:
        // the queue's sort alone could use it up, and then one drawable a frame was all that went. The frame's
        // group rebuilds are not all caused by the drawable updates (shadow passes, groups coming into view, new
        // objects), so the ratio is held to at most 4, and the cap never drops below 1 ms.
        static F32 s_rebuild_ratio = 0.f; // group rebuild ms per ms of drawable updates
        if (sFSDrawableUpdateMs > 0.05f)
        {
            const F32 ratio = llmin(last_group_ms / sFSDrawableUpdateMs, 4.f);
            s_rebuild_ratio = s_rebuild_ratio > 0.f ? s_rebuild_ratio * 0.8f + ratio * 0.2f : ratio;
        }
        if (walk_budget && s_rebuild_ratio > 0.f)
        {
            const F32 cap = llmax(budget_ms / s_rebuild_ratio, 1.f) * 0.001f;
            if (cap < max_dtime)
            {
                fs_loop_cap_s = cap;
                fs_throttling = true;
            }
        }
        if (walk_budget)
        {
            FSMoving::Stats& motion_stats = FSMoving::stats();
            ++motion_stats.mBudgetFrames;
            motion_stats.mBudgetThrottled += fs_throttling ? 1 : 0;
            motion_stats.mBudgetMsSum += budget_ms;
            motion_stats.mGroupMsSum += last_group_ms;
            motion_stats.mGroupMsPeak = llmax(motion_stats.mGroupMsPeak, last_group_ms);
        }
        if (s_log_timer.getElapsedTimeF32() > 10.f)
        {
            if (s_throttled > 0)
            {
                FS_STATS("FSRebuild") << "Group rebuilds over " << (F32)group_budget_ms << " ms while the camera moved fast in "
                                      << s_throttled << " of " << s_frames << " frames (peak " << llformat("%.1f", s_peak_ms)
                                      << " ms): detail changes spread over more frames" << LL_ENDL;
            }
            s_frames = 0;
            s_throttled = 0;
            s_peak_ms = 0.f;
            s_log_timer.reset();
        }
    }
    const bool fs_budget_active = rebuild_budget || fs_throttling;
    // When the queue may be cut short, what is in view and nearest goes first: coming back to where you
    // were, the objects around you sharpen before the distant ones (as the viewer used to sort it)
    static LLCachedControl<bool> nearest_first(gSavedSettings, "FSPerfRebuildNearestFirst", false);
    if (fs_budget_active && nearest_first && mBuildQ1.size() > 1)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("fs sort build queue");
        // The keys are taken once, before sorting: isVisible() needs the drawable to be in the octree
        // (a queued drawable may not be yet, or any more) and marks it visible as it goes, which a
        // comparison must not do. Null and dead entries go last.
        struct FSQueuedDrawable
        {
            LLPointer<LLDrawable> mDrawable;
            bool mVisible;
            F32 mDistance;
        };
        static std::vector<FSQueuedDrawable> s_keyed;
        s_keyed.clear();
        s_keyed.reserve(mBuildQ1.size());
        for (LLPointer<LLDrawable>& drawable : mBuildQ1)
        {
            const bool alive = drawable.notNull() && !drawable->isDead();
            const bool visible = alive && drawable->getEntry() && drawable->isVisible();
            const F32 distance = alive ? drawable->mDistanceWRTCamera : F32_MAX;
            s_keyed.push_back({ std::move(drawable), visible, distance });
        }
        std::stable_sort(s_keyed.begin(), s_keyed.end(),
            [](const FSQueuedDrawable& lhs, const FSQueuedDrawable& rhs)
            {
                if (lhs.mVisible != rhs.mVisible)
                {
                    return lhs.mVisible;
                }
                return lhs.mDistance < rhs.mDistance;
            });
        for (size_t i = 0; i < s_keyed.size(); ++i)
        {
            mBuildQ1[i] = std::move(s_keyed[i].mDrawable);
        }
        s_keyed.clear();
    }
    // </FS:Trish>

    // Iterate through all drawables on the priority build queue,
    // <FS:Trish> Compacted in place, indexed because updateDrawableGeom() can append to the queue
    //for (LLDrawable::drawable_list_t::iterator iter = mBuildQ1.begin();
    //     iter != mBuildQ1.end();)
    //{
    //    LLDrawable::drawable_list_t::iterator curiter = iter++;
    //    LLDrawable* drawablep = *curiter;
    size_t write_idx = 0;
    LLTimer fs_loop_timer; // FSRenderMovingRebuildBudget: the drawable updates alone
    for (size_t read_idx = 0; read_idx < mBuildQ1.size(); ++read_idx)
    {
        LLPointer<LLDrawable> drawablep = mBuildQ1[read_idx];
        bool keep = false;
    // </FS:Trish>
        // <FS:Trish> Always update at least one drawable, then stop once the time budget is used up
        if (fs_budget_active && drawablep && !drawablep->isDead() && num_updated > 0 && !over_budget)
        {
            // only the drawable updates count against the budget, not the queue preparation
            over_budget = fs_loop_timer.getElapsedTimeF32() > max_dtime ||
                          (fs_loop_cap_s > 0.f && fs_loop_timer.getElapsedTimeF32() > fs_loop_cap_s);
        }
        // What only moves (child prims moving against their root, scale changes, snaps) never waits: it is
        // cheap, and a group rebuilt before it would take the object's old transform. Animated children
        // don't wait for the FSRenderMovingRebuildBudget cap: they would lag or jump until the camera stops
        // Only a drawable built before waits (a detail change of something already drawn): one never built yet, new
        // from the object cache or a region just entered, has nothing to draw until it is. With thousands queued after
        // a few mainland crossings and the cut at 5 % of a frame (a tenth of it while moving), new objects and
        // neighbours' ground appeared minutes late; a right click (priority) or turning the budget off showed them.
        if (over_budget && drawablep && !drawablep->isDead() && drawablep->isState(LLDrawable::BUILT) &&
            !fs_is_priority_drawable_rebuild(drawablep) &&
            !(drawablep->isState(LLDrawable::REBUILD_POSITION) && !drawablep->isState(LLDrawable::REBUILD_VOLUME)) &&
            !(fs_loop_cap_s > 0.f && drawablep->isState(LLDrawable::ANIMATED_CHILD)))
        {
            keep = true;
        }
        else
        // </FS:Trish>
        if (drawablep && !drawablep->isDead())
        {
            ++num_updated; // <FS:Trish/>
            if (drawablep->isUnload())
            {
                drawablep->unload();
                drawablep->clearState(LLDrawable::FOR_UNLOAD);
            }

            if (updateDrawableGeom(drawablep))
            {
                drawablep->clearState(LLDrawable::IN_REBUILD_Q);
                //mBuildQ1.erase(curiter); // <FS:Trish/>
            }
            // <FS:Trish>
            else
            {
                keep = true;
            }
            // </FS:Trish>
        }
        // <FS:Trish>
        //else
        //{
        //    mBuildQ1.erase(curiter);
        //}
        if (keep)
        {
            if (write_idx != read_idx)
            {
                mBuildQ1[write_idx] = drawablep;
            }
            ++write_idx;
        }
        // </FS:Trish>
    }
    mBuildQ1.resize(write_idx); // <FS:Trish/>
    sFSDrawableUpdateMs = fs_loop_timer.getElapsedTimeF32().value() * 1000.f; // <FS:Trish/> FSRenderMovingRebuildBudget

    updateMovedList(mMovedBridge);
}

void LLPipeline::markVisible(LLDrawable *drawablep, LLCamera& camera)
{
    if(drawablep && !drawablep->isDead())
    {
        if (drawablep->isSpatialBridge())
        {
            const LLDrawable* root = ((LLSpatialBridge*) drawablep)->mDrawable;
            llassert(root); // trying to catch a bad assumption

            if (root && //  // this test may not be needed, see above
                    root->getVObj()->isAttachment())
            {
                LLDrawable* rootparent = root->getParent();
                if (rootparent) // this IS sometimes NULL
                {
                    LLViewerObject *vobj = rootparent->getVObj();
                    llassert(vobj); // trying to catch a bad assumption
                    if (vobj) // this test may not be needed, see above
                    {
                        LLVOAvatar* av = vobj->asAvatar();
                        // <FS:Trish> Avatar-wide checks cached once per avatar per frame instead of per attachment and pass
                        //if (av &&
                        //    ((!sImpostorRender && av->isImpostor()) //ignore impostor flag during impostor pass
                        //     //|| av->isInMuteList() // <FS:Ansariel> Partially undo MAINT-5700: Draw imposter for muted avatars
                        //     || (LLVOAvatar::AOA_JELLYDOLL == av->getOverallAppearance() && !av->needsImpostorUpdate()) ))
                        if (av &&
                            ((!sImpostorRender && av->isImpostorThisFrame()) //ignore impostor flag during impostor pass
                             || (LLVOAvatar::AOA_JELLYDOLL == av->getOverallAppearanceThisFrame() && !av->needsImpostorUpdate()) ))
                        // </FS:Trish>
                        {
                            return;
                        }
                    }
                }
            }
            sCull->pushBridge((LLSpatialBridge*) drawablep);
        }
        else
        {

            sCull->pushDrawable(drawablep);
        }

        drawablep->setVisible(camera);
    }
}

void LLPipeline::markMoved(LLDrawable *drawablep, bool damped_motion)
{
    if (!drawablep)
    {
        //LL_ERRS() << "Sending null drawable to moved list!" << LL_ENDL;
        return;
    }

    if (drawablep->isDead())
    {
        LL_WARNS() << "Marking NULL or dead drawable moved!" << LL_ENDL;
        return;
    }

    if (drawablep->getParent())
    {
        //ensure that parent drawables are moved first
        markMoved(drawablep->getParent(), damped_motion);
    }

    assertInitialized();

    if (!drawablep->isState(LLDrawable::ON_MOVE_LIST))
    {
        if (drawablep->isSpatialBridge())
        {
            mMovedBridge.push_back(drawablep);
        }
        else
        {
            mMovedList.push_back(drawablep);
        }
        drawablep->setState(LLDrawable::ON_MOVE_LIST);
    }
    if (! damped_motion)
    {
        drawablep->setState(LLDrawable::MOVE_UNDAMPED); // UNDAMPED trumps DAMPED
    }
    else if (drawablep->isState(LLDrawable::MOVE_UNDAMPED))
    {
        drawablep->clearState(LLDrawable::MOVE_UNDAMPED);
    }
}

void LLPipeline::markShift(LLDrawable *drawablep)
{
    if (!drawablep || drawablep->isDead() || !drawablep->getVObj())
    {
        return;
    }

    assertInitialized();

    if (!drawablep->isState(LLDrawable::ON_SHIFT_LIST))
    {
        drawablep->getVObj()->setChanged(LLXform::SHIFTED | LLXform::SILHOUETTE);
        if (drawablep->getParent())
        {
            markShift(drawablep->getParent());
        }
        mShiftList.push_back(drawablep);
        drawablep->setState(LLDrawable::ON_SHIFT_LIST);
    }
}

void LLPipeline::shiftObjects(const LLVector3 &offset)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    assertInitialized();

    glClear(GL_DEPTH_BUFFER_BIT);
    gDepthDirty = true;

    LLVector4a offseta;
    offseta.load3(offset.mV);

    for (LLDrawable::drawable_vector_t::iterator iter = mShiftList.begin();
            iter != mShiftList.end(); iter++)
    {
        LLDrawable *drawablep = *iter;
        if (drawablep->isDead() || !drawablep->getVObj())
        {
            continue;
        }
        drawablep->shiftPos(offseta);
        drawablep->clearState(LLDrawable::ON_SHIFT_LIST);
    }
    mShiftList.resize(0);

    for (LLWorld::region_list_t::const_iterator iter = LLWorld::getInstance()->getRegionList().begin();
            iter != LLWorld::getInstance()->getRegionList().end(); ++iter)
    {
        LLViewerRegion* region = *iter;
        for (U32 i = 0; i < LLViewerRegion::NUM_PARTITIONS; i++)
        {
            LLSpatialPartition* part = region->getSpatialPartition(i);
            if (part)
            {
                part->shift(offseta);
            }
        }
    }

    mReflectionMapManager.shift(offseta);

    LLHUDText::shiftAll(offset);
    LLHUDNameTag::shiftAll(offset);

    display_update_camera();
}

void LLPipeline::markTextured(LLDrawable *drawablep)
{
    if (drawablep && !drawablep->isDead() && assertInitialized())
    {
        mRetexturedList.insert(drawablep);
    }
}

void LLPipeline::markGLRebuild(LLGLUpdate* glu)
{
    if (glu && !glu->mInQ)
    {
        LLGLUpdate::sGLQ.push_back(glu);
        glu->mInQ = true;
    }
}

void LLPipeline::markPartitionMove(LLDrawable* drawable)
{
    if (!drawable->isState(LLDrawable::PARTITION_MOVE) &&
        !drawable->getPositionGroup().equals3(LLVector4a::getZero()))
    {
        drawable->setState(LLDrawable::PARTITION_MOVE);
        mPartitionQ.push_back(drawable);
    }
}

void LLPipeline::processPartitionQ()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    FSLODMoveScope fs_size_moves(true); // <FS:Trish/> only size changes come here (after a detail switch, a shrink wrap): they keep their group when it still roughly fits

    // <FS:ND> A vector is much better suited for the use case of mPartitionQ
    // for (LLDrawable::drawable_list_t::iterator iter = mPartitionQ.begin(); iter != mPartitionQ.end(); ++iter)
    for (LLDrawable::drawable_vector_t::iterator iter = mPartitionQ.begin(); iter != mPartitionQ.end(); ++iter)
    // </FS:ND>
    {
        LLDrawable* drawable = *iter;
        if (!drawable->isDead())
        {
            drawable->updateBinRadius();
            drawable->movePartition();
        }
        drawable->clearState(LLDrawable::PARTITION_MOVE);
    }

    mPartitionQ.clear();
}

void LLPipeline::markMeshDirty(LLSpatialGroup* group)
{
    mMeshDirtyGroup.push_back(group);
}

void LLPipeline::markRebuild(LLSpatialGroup* group)
{
    if (group && !group->isDead() && group->getSpatialPartition())
    {
        // <FS:Trish> FSPerfRegionTeardownBudgetMs: a dying region's groups lose their objects over several
        // frames (LLWorld::fsUpdateDyingRegions), each loss marking the group for a rebuild nothing would draw.
        // Only a region's own partitions: a spatial bridge (an avatar, its attachments, a moving object) keeps the
        // region it was made in, never updated as it crosses, so that region may be dying or already deleted
        // while the bridge is drawn elsewhere (it left the agent's attachments unbuilt).
        LLSpatialPartition* fs_part = group->getSpatialPartition();
        if (!fs_part->isBridge() && fs_part->mRegionp && fs_part->mRegionp->fsIsDead())
        {
            return;
        }
        // </FS:Trish>
        if (!group->hasState(LLSpatialGroup::IN_BUILD_Q1))
        {
            llassert_always(!mGroupQ1Locked);

            mGroupQ1.push_back(group);
            group->setState(LLSpatialGroup::IN_BUILD_Q1);
        }
    }
}

void LLPipeline::markRebuild(LLDrawable *drawablep, LLDrawable::EDrawableFlags flag)
{
    if (drawablep && !drawablep->isDead() && assertInitialized())
    {
        if (!drawablep->isState(LLDrawable::IN_REBUILD_Q))
        {
            mBuildQ1.push_back(drawablep);
            drawablep->setState(LLDrawable::IN_REBUILD_Q); // mark drawable as being in priority queue
        }

        // <FS:Ansariel> FIRE-16485: Crash when calling texture refresh on an object that has a blacklisted copy
        //if (flag & (LLDrawable::REBUILD_VOLUME | LLDrawable::REBUILD_POSITION))
        if ((flag & (LLDrawable::REBUILD_VOLUME | LLDrawable::REBUILD_POSITION)) && drawablep->getVObj().notNull())
        // </FS:Ansariel>
        {
            drawablep->getVObj()->setChanged(LLXform::SILHOUETTE);
        }
        drawablep->setState(flag);
    }
}
