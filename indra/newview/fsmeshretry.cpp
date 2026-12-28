/**
 * @file fsmeshretry.cpp
 * @brief Mesh requests that failed for a passing reason, or can't be sent yet, set aside and asked again.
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

#include "fsmeshretry.h"

#include "llmeshrepository.h"
#include "lltimer.h"

#include <atomic>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>

// A request is not retried in place: its handler is finishing, or the loop that called us is part way through its
// queue, and the queues belong to the repo thread under LLMeshRepoThread::mMutex. So the request is noted here with
// the time it may go again, and requeueDue moves it back once that time has come.
//
// Failures are counted per request (kind, mesh, LOD) across failures in a row. Nothing tells this file that a request
// then succeeded, so a count with no failure for FORGET_SECONDS starts over: a mesh that fails again much later gets
// its full tries again. Waits (for a capability, for a header) are not counted as failures, but each is limited in
// time, and a wait not renewed for WAIT_GAP_SECONDS starts over the same way.

namespace
{
    using Ask = FSMeshRetry::Ask;
    using Kind = FSMeshRetry::Ask::Kind;

    struct Key
    {
        Kind kind;
        LLUUID mesh_id;
        S32 lod;

        explicit Key(const Ask& ask) : kind(ask.kind), mesh_id(ask.mesh_id), lod(ask.lod) {}

        bool operator<(const Key& other) const
        {
            return std::tie(kind, mesh_id, lod) < std::tie(other.kind, other.mesh_id, other.lod);
        }
    };

    struct Count
    {
        U32 failures = 0;
        F64 last_failure = 0.0;
    };

    struct Wait
    {
        F64 since = 0.0;
        F64 last = 0.0;     // last step, or when it gave up
        bool gave_up = false;
    };

    struct SetAside
    {
        F64 due;
        Ask ask;
    };

    constexpr F64 FORGET_SECONDS = 120.0;
    constexpr F64 PRUNE_SECONDS = 60.0;

    constexpr F64 CAPABILITY_STEP_SECONDS = 1.0;
    constexpr F64 CAPABILITY_WAIT_SECONDS = 120.0;
    constexpr F64 HEADER_STEP_SECONDS = 0.25;
    constexpr F64 HEADER_WAIT_SECONDS = 120.0;
    constexpr F64 WAIT_GAP_SECONDS = 10.0;

    std::mutex sLock;
    std::map<Key, Count> sCounts;
    std::map<Key, Wait> sCapabilityWaits;
    std::map<Key, Wait> sHeaderWaits;
    std::map<LLUUID, F64> sHeaderGaveUp;
    std::vector<SetAside> sSetAside;
    std::vector<LLUUID> sGivenUpDecompositions;
    std::vector<LLUUID> sGivenUpPhysicsShapes;
    std::atomic<bool> sAnyGivenUp{ false };
    F64 sNextPrune = 0.0;

    // Caller holds sLock. True when the request was set aside for step seconds; false when it has waited limit
    // seconds already. A wait that gave up stays given up for FORGET_SECONDS, so the caller's own retries don't
    // start a new one straight away.
    bool waitStep(std::map<Key, Wait>& waits, const Ask& ask, F64 step, F64 limit, F64 now)
    {
        Wait& wait = waits[Key(ask)];
        if (wait.gave_up)
        {
            if (now - wait.last <= FORGET_SECONDS)
            {
                return false;
            }
            wait = Wait();
        }
        if (now - wait.last > WAIT_GAP_SECONDS)
        {
            wait.since = now;
        }
        wait.last = now;
        if (now - wait.since > limit)
        {
            wait.gave_up = true;
            return false;
        }
        sSetAside.push_back({ now + step, ask });
        return true;
    }

    bool waitIsStale(const Wait& wait, F64 now)
    {
        return now - wait.last > (wait.gave_up ? FORGET_SECONDS : WAIT_GAP_SECONDS);
    }

    // Caller holds sLock.
    void noteGivenUpLocked(const Ask& ask)
    {
        if (ask.kind == Kind::Decomposition)
        {
            sGivenUpDecompositions.push_back(ask.mesh_id);
        }
        else if (ask.kind == Kind::PhysicsShape)
        {
            sGivenUpPhysicsShapes.push_back(ask.mesh_id);
        }
        else
        {
            return;
        }
        sAnyGivenUp.store(true, std::memory_order_release);
    }

    template <typename Map, typename IsStale>
    void prune(Map& entries, IsStale is_stale)
    {
        for (auto it = entries.begin(); it != entries.end();)
        {
            it = is_stale(it->second) ? entries.erase(it) : std::next(it);
        }
    }
}

bool FSMeshRetry::park(const Ask& ask, const LLCore::HttpStatus& status)
{
    if (!isTransient(status))
    {
        return false;
    }
    const F64 now = LLTimer::getTotalSeconds();
    std::lock_guard<std::mutex> lock(sLock);
    Count& count = sCounts[Key(ask)];
    if (now - count.last_failure > FORGET_SECONDS)
    {
        count.failures = 0;
    }
    count.last_failure = now;
    ++count.failures;
    if (!mayAskAgain(count.failures))
    {
        sCounts.erase(Key(ask));
        return false;
    }
    const F64 due = now + askAgainDelay();
    LL_DEBUGS("MeshStreaming") << "Mesh " << ask.mesh_id << " request (kind " << (S32)ask.kind << ", lod " << ask.lod
                               << ") failed with " << status.toTerseString() << ", asking again in " << (due - now)
                               << " s, try " << count.failures << LL_ENDL;
    sSetAside.push_back({ due, ask });
    return true;
}

bool FSMeshRetry::waitForCapability(const Ask& ask)
{
    const F64 now = LLTimer::getTotalSeconds();
    std::lock_guard<std::mutex> lock(sLock);
    if (waitStep(sCapabilityWaits, ask, CAPABILITY_STEP_SECONDS, CAPABILITY_WAIT_SECONDS, now))
    {
        return true;
    }
    LL_WARNS_ONCE("MeshStreaming") << "No mesh capability arrived in " << CAPABILITY_WAIT_SECONDS
                                   << " s, giving mesh requests up" << LL_ENDL;
    noteGivenUpLocked(ask);
    return false;
}

bool FSMeshRetry::holdForHeader(LLMeshRepoThread& thread, const Ask& ask)
{
    if (thread.hasHeader(ask.mesh_id))
    {
        return false;
    }

    // The header is on its way while a LOD of the mesh still waits for it (lockAndLoadMeshLOD put it there). Checked
    // before a header that gave up, as the mesh may have been asked for again since.
    bool header_pending = false;
    {
        LLMutexLock lock(thread.mPendingMutex);
        header_pending = thread.mPendingLOD.count(ask.mesh_id) != 0;
    }
    const F64 now = LLTimer::getTotalSeconds();
    if (header_pending)
    {
        std::lock_guard<std::mutex> lock(sLock);
        return waitStep(sHeaderWaits, ask, HEADER_STEP_SECONDS, HEADER_WAIT_SECONDS, now);
    }

    bool header_gave_up = false;
    {
        std::lock_guard<std::mutex> lock(sLock);
        header_gave_up = sHeaderGaveUp.count(ask.mesh_id) != 0;
    }
    if (!header_gave_up)
    {
        return false;
    }
    if (ask.kind == Kind::Skin)
    {
        LLMutexLock lock(thread.mLoadedMutex);
        thread.mSkinUnavailableQ.emplace_back(ask.mesh_id);
    }
    else
    {
        noteGivenUp(ask);
    }
    return true;
}

void FSMeshRetry::noteHeaderGaveUp(const LLUUID& mesh_id)
{
    const F64 now = LLTimer::getTotalSeconds();
    std::lock_guard<std::mutex> lock(sLock);
    sHeaderGaveUp[mesh_id] = now;
}

void FSMeshRetry::noteGivenUp(const Ask& ask)
{
    std::lock_guard<std::mutex> lock(sLock);
    noteGivenUpLocked(ask);
}

void FSMeshRetry::forgetGivenUp(std::unordered_set<LLUUID>& loading_decompositions,
                                std::unordered_set<LLUUID>& loading_physics_shapes)
{
    if (!sAnyGivenUp.load(std::memory_order_acquire))
    {
        return;
    }
    std::vector<LLUUID> decompositions;
    std::vector<LLUUID> physics_shapes;
    {
        std::lock_guard<std::mutex> lock(sLock);
        decompositions.swap(sGivenUpDecompositions);
        physics_shapes.swap(sGivenUpPhysicsShapes);
        sAnyGivenUp.store(false, std::memory_order_relaxed);
    }
    for (const LLUUID& id : decompositions)
    {
        loading_decompositions.erase(id);
    }
    for (const LLUUID& id : physics_shapes)
    {
        loading_physics_shapes.erase(id);
    }
}

void FSMeshRetry::requeueDue(LLMeshRepoThread& thread)
{
    std::vector<SetAside> due;
    {
        std::lock_guard<std::mutex> lock(sLock);
        if (sSetAside.empty() && sCounts.empty() && sCapabilityWaits.empty() && sHeaderWaits.empty() && sHeaderGaveUp.empty())
        {
            return;
        }
        const F64 now = LLTimer::getTotalSeconds();
        for (size_t n = 0; n < sSetAside.size();)
        {
            if (sSetAside[n].due <= now)
            {
                due.push_back(std::move(sSetAside[n]));
                sSetAside[n] = std::move(sSetAside.back());
                sSetAside.pop_back();
            }
            else
            {
                ++n;
            }
        }
        if (now >= sNextPrune)
        {
            sNextPrune = now + PRUNE_SECONDS;
            prune(sCounts, [now](const Count& count) { return now - count.last_failure > FORGET_SECONDS; });
            prune(sCapabilityWaits, [now](const Wait& wait) { return waitIsStale(wait, now); });
            prune(sHeaderWaits, [now](const Wait& wait) { return waitIsStale(wait, now); });
            prune(sHeaderGaveUp, [now](F64 when) { return now - when > FORGET_SECONDS; });
        }
    }
    if (due.empty())
    {
        return;
    }

    LLMutexLock lock(thread.mMutex);
    for (const SetAside& entry : due)
    {
        const Ask& ask = entry.ask;
        switch (ask.kind)
        {
        case Kind::Header:
            thread.mHeaderReqQ.push(LLMeshRepoThread::HeaderRequest(ask.params));
            break;
        case Kind::LOD:
            thread.mLODReqQ.push(LLMeshRepoThread::LODRequest(ask.params, ask.lod));
            ++LLMeshRepository::sLODProcessing; // the loop counted it out when it took it off the queue
            break;
        case Kind::Skin:
            thread.mSkinRequests.push_back(LLMeshRepoThread::UUIDBasedRequest(ask.mesh_id));
            break;
        case Kind::Decomposition:
            thread.mDecompositionRequests.insert(LLMeshRepoThread::UUIDBasedRequest(ask.mesh_id));
            break;
        case Kind::PhysicsShape:
            thread.mPhysicsShapeRequests.insert(LLMeshRepoThread::UUIDBasedRequest(ask.mesh_id));
            break;
        }
    }
}
