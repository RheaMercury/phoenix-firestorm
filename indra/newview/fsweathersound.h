/**
 * @file fsweathersound.h
 * @brief Weather: the rain heard and thunder after the lightning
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


#ifndef FS_WEATHERSOUND_H
#define FS_WEATHERSOUND_H

#include "llsingleton.h"
#include "lluuid.h"
#include "v3math.h"
#include "fsthunder.h"

#include <map>
#include <utility>
#include <vector>

class LLVOAvatar;

// Weather: the rain heard and thunder after the lightning, through the viewer's audio engine on the
// Ambient volume. Shipped recordings (app_settings/weather_sounds) are decoded on a worker into the sound cache under
// fixed ids, the first time they are needed with sound on and again whenever the rain starts or a clip's file has
// gone. Three rain loops (light, heavy, roof; stereo, not placed) play while it rains with FSWeatherSound on, gained
// by fsweather::rainMix from the listener's sky (a few rays every 0.25 s); each FSThunder clap plays as a 3D sound
// 1 m (the engine's reference distance) from the listener toward its strike. Updated once a frame in display(), after
// FSThunder. Footsteps: a foot landing in lying snow, a puddle or on wet ground outdoors plays a take of its own
// instead of the normal step (step(), from LLVOAvatar::updateFootstepSounds). While snow falls a soft stereo hush loop
// plays instead of the rain loops (fsweather::hushGain, faded over 2 s; crossfaded with them when it switches).
class FSWeatherSound : public LLSingleton<FSWeatherSound>
{
    LLSINGLETON_EMPTY_CTOR(FSWeatherSound);

public:
    void update(F32 dt);
    // Stops the rain loops and drops held claps; update() no longer runs once disconnected
    void silence();
    // A foot of `avatar` landed at foot_agent (agent space): plays a snow, puddle or wet step there and returns true,
    // or returns false when the weather has none for it, so the caller plays the normal step. Within 30 m of the
    // camera only. log_always: say the surface (and why not) even when it's the normal step.
    bool step(LLVOAvatar* avatar, const LLVector3& foot_agent, bool log_always = false);

private:
    enum EFiles { FILES_UNCHECKED, FILES_PREPARING, FILES_READY };
    struct Prepared;

    void prepare();
    void onPrepared(const Prepared& result);
    void startLoops(const F32 gains[3]);
    void stopLoops(const char* why);
    void startHush();
    void stopHush(const char* why);
    void sampleSky(const LLVector3& ear);
    void playClap(const FSThunder::Clap& clap, const LLVector3d& ear_global);
    bool clipReady(const LLUUID& id) const;

    EFiles mFiles = FILES_UNCHECKED;
    LLUUID mLoops[3];                       // the loops' audio source ids, null while stopped
    bool mPlaying = false;
    F32 mLoopLevel = 1.f;                   // the rain loops' fade across a switch to or from snow
    F32 mLastGains[3] = {};                 // their gains before the rain stopped, faded out from there
    LLUUID mHush;                           // the snowfall hush's source id, null while stopped
    F32 mHushLevel = 0.f;                   // its fade, 0 to 1 over 2 s
    F32 mNextHushLog = 0.f;
    bool mHushWanted = true;
    F32 mHushSnow = 0.f;                    // the snow scale it last played at
    struct Waiting { FSThunder::Clap clap; F32 due; };
    std::vector<Waiting> mWaiting;          // claps held while the files are prepared, and when they came due
    std::vector<std::pair<LLUUID, F32>> mClapsLoading; // claps' sources waiting for their buffer, and since when
    F32 mTime = 0.f;
    F32 mRetryAt = 0.f;                     // after a loop was lost, not restarted before this
    F32 mNextSky = 0.f;
    F32 mNextLog = 0.f;
    bool mSkyKnown = false;
    F32 mOpen = 1.f, mOpenTarget = 1.f;     // share of the slanted rays reaching the sky, glided
    F32 mCover = 0.f, mCoverTarget = 0.f;   // straight up hits a roof, glided
    F32 mRoofDist = 60.f;
    F32 mHeight = 0.f;                      // above what lies below
    F32 mDepth = 0.f;                       // under the water
    std::map<LLUUID, fsweather::TakePicker> mStepTakes; // per avatar, so no avatar plays the same take twice running
    F32 mNextStepLog = 0.f;
    F32 mNextStepPrune = 0.f;
};

#endif // FS_WEATHERSOUND_H
