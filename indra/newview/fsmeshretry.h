/**
 * @file fsmeshretry.h
 * @brief Which failed mesh requests are asked again, how often and how far apart.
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

#ifndef FS_MESHRETRY_H
#define FS_MESHRETRY_H

#include "httpcommon.h"
#include "lluuid.h"
#include "llvolume.h"

#include <random>
#include <unordered_set>

class LLMeshRepoThread;

// Used by LLMeshRepoThread (any of its threads) for header, LOD, skin, physics shape and
// decomposition requests that fail over HTTP, or can't be sent yet.
namespace FSMeshRetry
{
    // Asked again this many times after the first failure, then given up.
    constexpr unsigned int ASK_AGAIN_COUNT = 3;
    constexpr double ASK_AGAIN_SECONDS = 5.0;
    constexpr double ASK_AGAIN_JITTER = 0.2; // +-20 %, so meshes that failed together don't come back together

    // Worth another try: anything llcorehttp calls retryable (5xx, 499, transport errors), and the
    // HTTP answers that say "not now" rather than "no": 403 (an old region's capability after a
    // crossing), 408, 425 and 429.
    inline bool isTransient(const LLCore::HttpStatus& status)
    {
        if (status.isRetryable())
        {
            return true;
        }
        if (!status.isHttpStatus())
        {
            return false;
        }
        switch (status.getType())
        {
        case 403:
        case 408:
        case 425:
        case 429:
            return true;
        default:
            return false;
        }
    }

    // The simulator says the data does not exist and will not: 404, 410 and every 4xx not listed above.
    inline bool isFinal(const LLCore::HttpStatus& status)
    {
        if (!status.isHttpStatus() || isTransient(status))
        {
            return false;
        }
        const int code = status.getType();
        return code >= 400 && code < 500;
    }

    // failures: how many times in a row the request has failed, this one included.
    inline bool mayAskAgain(unsigned int failures)
    {
        return failures <= ASK_AGAIN_COUNT;
    }

    // Seconds until the next try, from any thread.
    inline double askAgainDelay()
    {
        thread_local std::minstd_rand rng{ std::random_device{}() };
        std::uniform_real_distribution<double> spread(1.0 - ASK_AGAIN_JITTER, 1.0 + ASK_AGAIN_JITTER);
        return ASK_AGAIN_SECONDS * spread(rng);
    }

    // One request to the repo thread, as it goes back on the thread's queues.
    struct Ask
    {
        enum class Kind : U8
        {
            Header,
            LOD,
            Skin,
            Decomposition,
            PhysicsShape,
        };

        Kind kind;
        LLUUID mesh_id;
        S32 lod = -1;          // LOD only
        LLVolumeParams params; // header and LOD only

        static Ask header(const LLVolumeParams& mesh_params) { return { Kind::Header, mesh_params.getSculptID(), -1, mesh_params }; }
        static Ask meshLOD(const LLVolumeParams& mesh_params, S32 lod) { return { Kind::LOD, mesh_params.getSculptID(), lod, mesh_params }; }
        static Ask skin(const LLUUID& id) { return { Kind::Skin, id }; }
        static Ask decomposition(const LLUUID& id) { return { Kind::Decomposition, id }; }
        static Ask physicsShape(const LLUUID& id) { return { Kind::PhysicsShape, id }; }
    };

    // All of these run on the repo thread unless they say otherwise. A request that one of them sets aside goes back
    // on its queue from requeueDue once its pause is over.

    // Stock gives a mesh request up for the session at its first HTTP failure: the mesh then stays unloaded, draws
    // unrigged, or (physics shape and decomposition) is never asked for again. A failure for a passing reason is set
    // aside instead and asked again, ASK_AGAIN_COUNT times. True when set aside; false when the failure is final or
    // the tries are used up, and the caller gives up as before.
    bool park(const Ask& ask, const LLCore::HttpStatus& status);

    // The region's mesh capability hasn't arrived yet (a login or a crossing still under way). Stock marks LODs and
    // skins unavailable at once and spends a header's tries. Asked again each second, for up to 2 minutes, without
    // spending a try. True when set aside; false once the wait is over, and the caller gives up as before.
    bool waitForCapability(const Ask& ask);

    // Skin, physics shape and decomposition requests need the mesh's header. While the header is still on its way,
    // the request is held back in short steps without spending its tries (stock spends them, and gives a slow
    // header's skin up). If the header was given up, the request is given up at once. True when the request was set
    // aside or given up here; false when the caller should go on as before.
    bool holdForHeader(LLMeshRepoThread& thread, const Ask& ask);

    // headerUnavailable: the header has no data, so what waits on it is given up.
    void noteHeaderGaveUp(const LLUUID& mesh_id);

    // A physics shape or decomposition request is given up for now. The main thread takes it out of its "loading" set
    // (forgetGivenUp), so the mesh can be asked for again later instead of waiting for the rest of the session.
    void noteGivenUp(const Ask& ask);

    // Main thread, holding LLMeshRepository::mMeshMutex: what was given up leaves these sets.
    void forgetGivenUp(std::unordered_set<LLUUID>& loading_decompositions, std::unordered_set<LLUUID>& loading_physics_shapes);

    // Once a pass of the repo thread's loop with no lock held: what is due goes back on the thread's queues.
    void requeueDue(LLMeshRepoThread& thread);
}

#endif // FS_MESHRETRY_H
