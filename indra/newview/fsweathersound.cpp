/**
 * @file fsweathersound.cpp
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


#include "llviewerprecompiledheaders.h"

#include "fsweathersound.h"

#include "fsavatarweather.h"
#include "fsweather.h"
#include "fssnowmemory.h"
#include "llagent.h"
#include "llappviewer.h"
#include "llaudioengine.h"
#include "lldir.h"
#include "llfile.h"
#include "llrand.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvoavatarself.h"
#include "llworld.h"
#include "workqueue.h"

#include "vorbis/vorbisfile.h"

#include <algorithm>
#include <cstdio>
#include <memory>

extern void fs_note_decoded_sound(const LLUUID& id); // llaudioengine.cpp, FSPerfDiskThread

// Weather: the rain heard and thunder after the lightning
namespace
{
    constexpr S32 CLIP_COUNT = 22;
    constexpr S32 HUSH_CLIP = 21;
    constexpr S32 FIRST_THUNDER = 3; // + fsweather::ThunderClip
    struct Clip { const char* name; LLUUID id; };
    // Fixed ids: the decoded files keep them in the sound cache, so they're only written when missing
    const Clip CLIPS[CLIP_COUNT] = {
        { "rain-light",      LLUUID("cded4f3a-83ce-4ee7-91bd-8c2b0a604cff") },
        { "rain-heavy",      LLUUID("b95f1203-4157-4c02-973e-f0f84b9e384a") },
        { "rain-roof",       LLUUID("de93e0e0-19b3-4506-980c-0ebd51ee0a78") },
        { "thunder-crack-1", LLUUID("225a9b2b-a259-4544-be36-6345bc7e1990") },
        { "thunder-crack-2", LLUUID("7cdcafd8-28f8-48e3-9ca4-4fee817dc7f4") },
        { "thunder-double",  LLUUID("63312451-3006-4b0b-bc9d-f6c6fdb69e8e") },
        { "thunder-roll",    LLUUID("30d5f1e3-fec1-4737-9217-a1fd6637c54a") },
        { "thunder-far",     LLUUID("237633df-fb68-42c0-a5f3-baf3b6cc2903") },
        { "snow-step-1",     LLUUID("5b11c554-86f1-4c5d-b8a4-fb5730b07428") },
        { "snow-step-2",     LLUUID("7cd61a80-2620-43e9-8dfc-5ce67a78385e") },
        { "snow-step-3",     LLUUID("3e5ce935-8fdb-42c7-9bdf-4710ae1ea7e0") },
        { "snow-step-4",     LLUUID("f51e784d-014f-4e6b-810d-7bf0004a1d75") },
        { "snow-step-5",     LLUUID("b72d43c2-e608-48c2-874d-2d8c636e3de1") },
        { "snow-step-6",     LLUUID("28d60ccf-4e36-4d0b-ad52-c7cd6bb7b05e") },
        { "puddle-step-1",   LLUUID("c00c0236-31ab-459c-aea1-b15a5dfef7e1") },
        { "puddle-step-2",   LLUUID("02808b62-1501-4731-bc13-beb5c07483de") },
        { "puddle-step-3",   LLUUID("3bc415b7-290a-49a1-bf98-a21664d1d8a7") },
        { "puddle-step-4",   LLUUID("b7b99a38-86c6-47b5-9854-69afcf415480") },
        { "wet-step-1",      LLUUID("59f3a27b-eb7a-442a-a0c1-3639d4f32624") },
        { "wet-step-2",      LLUUID("462c2132-94f2-4e28-b2d8-a56fca0f55dd") },
        { "wet-step-3",      LLUUID("cd2b7867-08a3-454f-a2af-239a2a955711") },
        { "snow-hush",       LLUUID("8c219fd2-6c36-409d-9335-882a61d47922") },
    };
    // The takes of each fsweather::StepSurface (none for the normal step): first clip, count, gain (x 0.85-1.15)
    struct StepKind { const char* name; S32 first; U32 count; F32 gain; };
    const StepKind STEP_KINDS[] = {
        { "normal", 0, 0, 0.f },
        { "snow", 8, 6, 0.5f },
        { "puddle", 14, 4, 0.6f },
        { "wet", 18, 3, 0.4f },
    };
    constexpr F32 STEP_RANGE_M = 30.f;  // from the camera; farther avatars keep the normal step
    constexpr F32 STEP_PRUNE_S = 10.f;  // gone avatars' take pickers dropped this often

    constexpr F32 SKY_EVERY_S = 0.25f;
    constexpr F32 GLIDE_S = 0.5f;
    constexpr F32 FADE_S = 2.f;         // the hush in and out, and the rain loops across a switch to or from snow
    constexpr F32 UP_M = 60.f;
    constexpr F32 SLANT_M = 60.f;
    constexpr F32 DOWN_M = 40.f;
    // From the listener: OpenAL's default inverse-distance-clamped model, reference distance 1 m (nothing sets either),
    // leaves a source at 1 m at its own gain whatever the roll-off; the direction still pans it
    constexpr F32 CLAP_AT_M = 1.f;
    constexpr F32 LOG_EVERY_S = 5.f;
    constexpr F32 RETRY_S = 5.f;       // after a lost loop
    constexpr F32 FAILED_RETRY_S = 60.f; // after a file couldn't be written
    constexpr F32 CLAP_LATE_S = 1.f;     // a held clap later than this after it came due is dropped
    constexpr size_t CLAPS_PER_FRAME = 3; // no burst after a hold

    void put16(std::vector<U8>& out, U32 v)
    {
        out.push_back(U8(v & 0xff));
        out.push_back(U8((v >> 8) & 0xff));
    }

    void put32(std::vector<U8>& out, U32 v)
    {
        put16(out, v & 0xffff);
        put16(out, v >> 16);
    }

    // Any thread. The Ogg Vorbis file as a 16-bit PCM WAV, its own channels and rate (the engine's loadWAV reads the
    // header), without the engine's decoder's fades at both ends, which would dip at every wrap of a loop. Not through
    // LLAudioDecodeMgr: it rejects clips over its length limit (the light loop is 60 s). Written beside and renamed,
    // so a half-written file never counts as decoded.
    bool write_wav(const std::string& ogg, const std::string& wav, U32& bytes, std::string& error)
    {
        LLFILE* in = LLFile::fopen(ogg, LLFILE_MODE("rb"));
        if (!in)
        {
            error = "can't open " + ogg;
            return false;
        }
        static const ov_callbacks callbacks = {
            [](void* ptr, size_t size, size_t count, void* f) { return fread(ptr, size, count, (FILE*)f); },
            [](void* f, ogg_int64_t offset, int whence) { return fseek((FILE*)f, (long)offset, whence); },
            [](void* f) { return fclose((FILE*)f); },
            [](void* f) { return ftell((FILE*)f); },
        };
        OggVorbis_File vf;
        if (ov_open_callbacks(in, &vf, nullptr, 0, callbacks) < 0)
        {
            fclose(in);
            error = "not Ogg Vorbis: " + ogg;
            return false;
        }
        const vorbis_info* vi = ov_info(&vf, -1);
        if (!vi || vi->channels < 1 || vi->channels > 2)
        {
            ov_clear(&vf);
            error = "not mono or stereo: " + ogg;
            return false;
        }
        const U32 channels = (U32)vi->channels;
        const U32 rate = (U32)vi->rate;
        std::vector<U8> out;
        const ogg_int64_t frames = ov_pcm_total(&vf, -1);
        out.reserve(44 + (frames > 0 ? (size_t)frames * channels * 2 : 0));
        out.resize(44);
        char buf[4096];
        int section = 0;
        for (;;)
        {
            const long n = ov_read(&vf, buf, sizeof(buf), 0, 2, 1, &section); // little-endian, 16-bit, signed
            if (n == 0)
            {
                break;
            }
            if (n == OV_HOLE)
            {
                continue;
            }
            if (n < 0)
            {
                ov_clear(&vf);
                error = "bad Vorbis data in " + ogg;
                return false;
            }
            out.insert(out.end(), buf, buf + n);
        }
        ov_clear(&vf); // closes the file
        const U32 data = (U32)(out.size() - 44);
        if (data == 0)
        {
            error = "no samples in " + ogg;
            return false;
        }
        std::vector<U8> header;
        header.insert(header.end(), { 'R', 'I', 'F', 'F' });
        put32(header, 36 + data);
        header.insert(header.end(), { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' });
        put32(header, 16);
        put16(header, 1); // PCM
        put16(header, channels);
        put32(header, rate);
        put32(header, rate * channels * 2);
        put16(header, channels * 2);
        put16(header, 16);
        header.insert(header.end(), { 'd', 'a', 't', 'a' });
        put32(header, data);
        std::copy(header.begin(), header.end(), out.begin());

        const std::string tmp = wav + ".tmp";
        LLFILE* f = LLFile::fopen(tmp, LLFILE_MODE("wb"));
        if (!f)
        {
            error = "can't write " + tmp;
            return false;
        }
        const bool wrote = fwrite(out.data(), 1, out.size(), f) == out.size();
        const bool closed = fclose(f) == 0;
        if (!wrote || !closed || LLFile::rename(tmp, wav) != 0)
        {
            LLFile::remove(tmp);
            error = "can't write " + wav;
            return false;
        }
        bytes = (U32)out.size();
        return true;
    }
}

struct FSWeatherSound::Prepared
{
    std::string ogg[CLIP_COUNT];
    std::string dsf[CLIP_COUNT];
    U32 written[CLIP_COUNT] = {}; // bytes, 0 when the file was there or failed
    std::string error[CLIP_COUNT];
};

void FSWeatherSound::prepare()
{
    mFiles = FILES_PREPARING;
    auto job = std::make_shared<Prepared>();
    for (S32 i = 0; i < CLIP_COUNT; ++i)
    {
        job->ogg[i] = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "weather_sounds", std::string(CLIPS[i].name) + ".ogg");
        job->dsf[i] = gDirUtilp->getExpandedFilename(LL_PATH_FS_SOUND_CACHE, CLIPS[i].id.asString()) + ".dsf";
    }
    // On a worker: only the missing files are decoded, so a check of eight files when nothing is missing
    auto work = [job]()
    {
        for (S32 i = 0; i < CLIP_COUNT; ++i)
        {
            if (!LLFile::isfile(job->dsf[i]))
            {
                write_wav(job->ogg[i], job->dsf[i], job->written[i], job->error[i]);
            }
        }
    };
    LL::WorkQueue::ptr_t main_queue = LL::WorkQueue::getInstance("mainloop");
    LL::WorkQueue::ptr_t general_queue = LL::WorkQueue::getInstance("General");
    if (main_queue && general_queue && main_queue->postTo(general_queue, work,
            [job]() // back on the main thread
            {
                if (FSWeatherSound::instanceExists())
                {
                    FSWeatherSound::instance().onPrepared(*job);
                }
            }))
    {
        return;
    }
    LL_INFOS("FSWeatherSound") << "No worker: checking the sound files here" << LL_ENDL;
    work();
    onPrepared(*job);
}

void FSWeatherSound::onPrepared(const Prepared& result)
{
    bool ok = true;
    S32 written = 0;
    for (S32 i = 0; i < CLIP_COUNT; ++i)
    {
        if (!result.error[i].empty())
        {
            LL_WARNS("FSWeatherSound") << "Couldn't decode " << CLIPS[i].name << ": " << result.error[i] << LL_ENDL;
            ok = false;
        }
        else if (result.written[i])
        {
            ++written;
            LL_INFOS("FSWeatherSound") << "dsf written: " << CLIPS[i].name << " " << result.dsf[i] << " ("
                                       << result.written[i] << " bytes)" << LL_ENDL;
            // The engine's list of decoded sounds would otherwise say it isn't there
            fs_note_decoded_sound(CLIPS[i].id);
            // A sound the engine knew while its file was gone keeps its failed state: forget it
            if (gAudiop)
            {
                gAudiop->removeAudioData(CLIPS[i].id);
            }
        }
    }
    LL_INFOS("FSWeatherSound") << "sound files " << (ok ? "ready" : "not ready") << ", " << written << " written" << LL_ENDL;
    mFiles = ok ? FILES_READY : FILES_UNCHECKED;
    if (!ok)
    {
        mRetryAt = mTime + FAILED_RETRY_S;
    }
}

bool FSWeatherSound::clipReady(const LLUUID& id) const
{
    // A sound whose file went missing while the engine loaded it ends up neither decoded nor being checked
    const LLAudioData* adp = gAudiop->getAudioData(id);
    return !adp || adp->isFSCheckingLocal() || adp->hasDecodedData();
}

void FSWeatherSound::sampleSky(const LLVector3& ear)
{
    F32 dist = 0.f;
    const bool roof = fs_weather_ray_hit(ear, ear + LLVector3(0.f, 0.f, UP_M), &dist, true);
    mCoverTarget = roof ? 1.f : 0.f;
    if (roof)
    {
        mRoofDist = dist;
    }

    // four compass points, 30 and 60 degrees up
    static const F32 elev[2][2] = { { 0.8660254f, 0.5f }, { 0.5f, 0.8660254f } }; // cos, sin
    static const F32 compass[4][2] = { { 1.f, 0.f }, { 0.f, 1.f }, { -1.f, 0.f }, { 0.f, -1.f } };
    S32 open = 0;
    for (const auto& c : compass)
    {
        for (const auto& e : elev)
        {
            const LLVector3 dir(c[0] * e[0], c[1] * e[0], e[1]);
            open += fs_weather_ray_hit(ear, ear + dir * SLANT_M, nullptr, true) ? 0 : 1;
        }
    }
    mOpenTarget = open / 8.f;

    LLWorld* world = LLWorld::getInstance();
    F32 below = llmax(ear.mV[VZ] - world->resolveLandHeightAgent(ear), 0.f);
    if (fs_weather_ray_hit(ear, ear - LLVector3(0.f, 0.f, DOWN_M), &dist, true))
    {
        below = llmin(below, dist);
    }
    const LLViewerRegion* region = world->getRegionFromPosAgent(ear);
    if (region && ear.mV[VZ] >= region->getWaterHeight())
    {
        below = llmin(below, ear.mV[VZ] - region->getWaterHeight()); // over deep water the surface is what lies below
    }
    mHeight = below;
    mDepth = region ? llmax(region->getWaterHeight() - ear.mV[VZ], 0.f) : 0.f;
}

void FSWeatherSound::startLoops(const F32 gains[3])
{
    for (S32 i = 0; i < 3; ++i)
    {
        LLUUID source_id;
        source_id.generate();
        // The engine owns the source (it may delete it); looked up by its id each frame
        LLAudioSource* source = new LLAudioSource(source_id, LLUUID::null, gains[i], LLAudioEngine::AUDIO_TYPE_AMBIENT,
                                                  LLUUID::null, false);
        source->setLoop(true);
        // Priority 1, above every world sound, so never stolen by them; the channel plays it at the listener
        // (relative, not placed), which is how stereo plays anyway
        source->setForcedPriority(true);
        gAudiop->addAudioSource(source);
        source->play(CLIPS[i].id);
        mLoops[i] = source_id;
    }
    mPlaying = true;
    mNextLog = mTime + LOG_EVERY_S;
    LL_INFOS("FSWeatherSound") << "loops started, gains light " << gains[0] << " heavy " << gains[1] << " roof "
                               << gains[2] << LL_ENDL;
}

void FSWeatherSound::stopLoops(const char* why)
{
    for (LLUUID& id : mLoops)
    {
        if (LLAudioSource* source = gAudiop ? gAudiop->findAudioSource(id) : nullptr)
        {
            gAudiop->cleanupAudioSource(source); // stops its channel
        }
        id.setNull();
    }
    mPlaying = false;
    // checked again when they start next, in case the cache was cleared meanwhile
    if (mFiles == FILES_READY && mHush.isNull())
    {
        mFiles = FILES_UNCHECKED;
    }
    LL_INFOS("FSWeatherSound") << "loops stopped: " << why << LL_ENDL;
}

void FSWeatherSound::startHush()
{
    LLUUID source_id;
    source_id.generate();
    LLAudioSource* source = new LLAudioSource(source_id, LLUUID::null, 0.f, LLAudioEngine::AUDIO_TYPE_AMBIENT,
                                              LLUUID::null, false);
    source->setLoop(true);
    source->setForcedPriority(true); // as the rain loops: stereo at the listener, never stolen by world sounds
    gAudiop->addAudioSource(source);
    source->play(CLIPS[HUSH_CLIP].id);
    mHush = source_id;
    mHushLevel = 0.f;
    mNextHushLog = mTime;
    LL_INFOS("FSWeatherSound") << "hush started" << LL_ENDL;
}

void FSWeatherSound::stopHush(const char* why)
{
    if (LLAudioSource* source = gAudiop ? gAudiop->findAudioSource(mHush) : nullptr)
    {
        gAudiop->cleanupAudioSource(source);
    }
    mHush.setNull();
    mHushLevel = 0.f;
    if (mFiles == FILES_READY && !mPlaying)
    {
        mFiles = FILES_UNCHECKED;
    }
    LL_INFOS("FSWeatherSound") << "hush stopped: " << why << LL_ENDL;
}

void FSWeatherSound::playClap(const FSThunder::Clap& clap, const LLVector3d& ear_global)
{
    const Clip& c = CLIPS[FIRST_THUNDER + clap.clip];
    F32 gain = clap.gain * 0.9f * (0.45f + 0.55f * mOpen);
    if (mDepth > 0.f)
    {
        gain *= 0.5f;
    }
    if (gAudiop->getMuted())
    {
        LL_INFOS("FSWeatherSound") << "clap " << c.name << " dropped: audio muted" << LL_ENDL;
        return;
    }
    LLUUID source_id;
    source_id.generate();
    // as LLAudioEngine::triggerSound, to know whether it started
    LLAudioSource* source = new LLAudioSource(source_id, LLUUID::null, gain, LLAudioEngine::AUDIO_TYPE_AMBIENT,
                                              LLUUID::null, true);
    gAudiop->addAudioSource(source);
    source->setPositionGlobal(ear_global + LLVector3d(clap.dir * CLAP_AT_M));
    source->updatePriority();
    const bool started = source->play(c.id);
    if (!started)
    {
        mClapsLoading.push_back({ source_id, mTime });
    }
    LL_INFOS("FSWeatherSound") << "clap " << c.name << " gain " << gain << " at " << CLAP_AT_M << " m dir " << clap.dir
                               << (started ? " played"
                                           : " waiting for its buffer or a free channel (the engine drops it after 15 s)")
                               << LL_ENDL;
}

bool FSWeatherSound::step(LLVOAvatar* avatar, const LLVector3& foot_agent, bool log_always)
{
    static LLCachedControl<bool> sound_on(gSavedSettings, "FSWeatherSound", true);
    const FSWeather& weather = FSWeather::instance();
    const F32 dist = dist_vec(LLViewerCamera::getInstance()->getOrigin(), foot_agent);
    const char* off = !avatar ? "no avatar" : !gAudiop ? "no audio engine" : !sound_on ? "sound off"
                    : !weather.active() ? "weather off" : mFiles != FILES_READY ? "files not ready"
                    : dist > STEP_RANGE_M ? "beyond 30 m" : nullptr;
    if (off)
    {
        if (log_always)
        {
            LL_INFOS("FSWeatherSound") << "step normal: " << off << LL_ENDL;
        }
        return false;
    }

    // The ground under this foot, found as the step code does (resolveHeightGlobal) but straight from the world, so the
    // avatar's own step state (mStepOnLand, mStepMaterial, mStepObjectVelocity) is left alone
    const LLVector3d foot_global = gAgent.getPosGlobalFromAgent(foot_agent);
    const LLVector3d half_m(0.0, 0.0, 0.5);
    LLVector3d ground_global = foot_global;
    LLVector3 normal(0.f, 0.f, 1.f);
    LLViewerObject* ground_object = nullptr;
    LLWorld::getInstance()->resolveStepHeightGlobal(avatar, foot_global + half_m, foot_global - half_m, ground_global,
                                                    normal, &ground_object);
    const LLVector3 ground = gAgent.getPosAgentFromGlobal(ground_global);
    LLViewerRegion* region = LLWorld::getInstance()->getRegionFromPosAgent(ground);
    const LLVector2 offset = weather.rainOffset();
    const bool ground_on = weather.groundActive() && weather.wetGround();
    fsweather::StepInputs in;
    in.weather_on = true;
    // as the snow is drawn (LLPipeline): not before the snow memory has this region, after login or a teleport
    in.lying_snow = weather.snowLying() && weather.lyingSnow() && FSSnowMemory::instance().current() && region;
    in.snow_level = weather.snowLevel();
    in.puddles_on = ground_on && weather.puddles();
    in.wet_level = ground_on ? weather.wetLevel() : 0.f;
    in.puddle_level = weather.puddleLevel();
    in.pattern = fsweather::groundPattern(ground.mV[VX] + offset.mV[VX], ground.mV[VY] + offset.mV[VY]);
    in.normal_z = normal.mV[VZ];
    in.outdoors = true;
    // the shaders draw nothing of the weather under the water line (fsSnowCoverF.glsl, softenLightF.glsl)
    in.below_water = region && ground.mV[VZ] < region->getWaterHeight() + 0.05f;
    fsweather::StepSurface surface = fsweather::chooseStep(in);
    const char* sky = "not tested";
    if (surface != fsweather::STEP_NORMAL) // the ray only when a weather step could play
    {
        // Past this avatar's own attachments, not the agent's: someone else's hat is not their roof
        const LLVector3 from = ground + LLVector3(0.f, 0.f, 0.1f);
        in.outdoors = !fs_weather_ray_hit(from, from + LLVector3(0.f, 0.f, FS_WEATHER_RAY_LENGTH_M), nullptr, avatar);
        sky = in.outdoors ? "outdoors" : "indoors";
        surface = fsweather::chooseStep(in);
    }

    const StepKind& kind = STEP_KINDS[surface];
    F32 gain = 0.f;
    const LLVector3d ear(gAudiop->getListenerPos());
    F32 heard_m = (F32)dist_vec(foot_global, ear); // how far from the ear the step plays
    const Clip* clip = nullptr;
    if (surface != fsweather::STEP_NORMAL)
    {
        clip = &CLIPS[kind.first + mStepTakes[avatar->getID()].pick(kind.count, ll_frand())];
        if (!clipReady(clip->id))
        {
            LL_INFOS("FSWeatherSound") << clip->name << " has lost its file: checking the files, normal step" << LL_ENDL;
            mFiles = FILES_UNCHECKED;
            return false;
        }
        gain = kind.gain * (0.85f + 0.3f * ll_frand());
        // Own steps at the ear: at the foot the camera's 3-30 m and the 1 m reference distance left 1-8% of the gain
        const LLVector3d at = avatar->isSelf() ? ear : foot_global;
        heard_m = (F32)dist_vec(at, ear);
        gAudiop->triggerSound(clip->id, avatar->getID(), gain, LLAudioEngine::AUDIO_TYPE_AMBIENT, at);
    }
    if (log_always || mTime >= mNextStepLog)
    {
        mNextStepLog = mTime + 1.f;
        LL_INFOS("FSWeatherSound") << "step " << kind.name << (clip ? std::string(" ") + clip->name : std::string())
                                   << " gain " << gain << " (" << (avatar->isSelf() ? "self" : "other") << " at "
                                   << dist << " m, heard at " << heard_m << " m, " << sky << ", normal z "
                                   << in.normal_z << ", pattern "
                                   << in.pattern << ", snow " << (in.lying_snow ? in.snow_level : 0.f) << ", wet "
                                   << in.wet_level << ", puddle " << (in.puddles_on ? in.puddle_level : 0.f)
                                   << (in.below_water ? ", below water" : "") << ")"
                                   << LL_ENDL;
    }
    return clip != nullptr;
}

void FSWeatherSound::silence()
{
    if (mPlaying)
    {
        stopLoops("disconnected");
    }
    if (!mHush.isNull())
    {
        stopHush("disconnected");
    }
    mWaiting.clear();
}

void FSWeatherSound::update(F32 dt)
{
    LL_PROFILE_ZONE_SCOPED;
    mTime += dt;
    // Drained every frame, sound on or not, so stale claps never play when it comes on
    std::vector<FSThunder::Clap> claps = FSThunder::instance().takeClaps();
    if (!gAudiop)
    {
        // no engine, or it shut down and took the sources with it
        for (LLUUID& id : mLoops)
        {
            id.setNull();
        }
        mPlaying = false;
        mHush.setNull();
        mWaiting.clear();
        return;
    }
    // Logging out or quitting: silent from here on, not only when the engine shuts down
    if (LLAppViewer::instance()->logoutRequestSent() || LLApp::isExiting())
    {
        if (mPlaying)
        {
            stopLoops("logging out");
        }
        if (!mHush.isNull())
        {
            stopHush("logging out");
        }
        mWaiting.clear();
        return;
    }

    static LLCachedControl<bool> step_now(gSavedSettings, "FSWeatherStepNow", false);
    if (step_now)
    {
        gSavedSettings.setBOOL("FSWeatherStepNow", false);
        LLJoint* foot = isAgentAvatarValid() ? gAgentAvatarp->getJoint("mFootLeft") : nullptr;
        if (foot)
        {
            step(gAgentAvatarp, foot->getWorldPosition(), true);
        }
    }
    if (mTime >= mNextStepPrune)
    {
        mNextStepPrune = mTime + STEP_PRUNE_S;
        for (auto it = mStepTakes.begin(); it != mStepTakes.end();)
        {
            it = gObjectList.findObject(it->first) ? std::next(it) : mStepTakes.erase(it);
        }
    }

    static LLCachedControl<bool> sound_on(gSavedSettings, "FSWeatherSound", true);
    const FSWeather& weather = FSWeather::instance();
    const F32 rain = weather.active() ? fsweather::stormRain(weather.amount(), weather.snow()) : 0.f;
    const bool want_loops = sound_on && rain > 0.f;
    // The files are also needed while a footstep could be a weather one, rain or not (dry lying snow), and in snowfall
    const bool want_steps = sound_on && weather.active()
                            && ((weather.snowLying() && weather.lyingSnow()) || (weather.groundActive() && weather.wetGround())
                                || (weather.snow() && weather.amount() > 0.f));
    if (!sound_on)
    {
        mWaiting.clear();
    }
    else
    {
        // claps on their way still play after the rain or weather stopped
        for (const FSThunder::Clap& clap : claps)
        {
            mWaiting.push_back({ clap, mTime });
        }
        // held (files being prepared, or more than a frame's share): too late after their flash, dropped
        for (auto it = mWaiting.begin(); it != mWaiting.end();)
        {
            if (mTime - it->due > CLAP_LATE_S)
            {
                LL_INFOS("FSWeatherSound") << "clap " << CLIPS[FIRST_THUNDER + it->clap.clip].name << " dropped: "
                                           << mTime - it->due << " s late" << LL_ENDL;
                it = mWaiting.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    // Snowfall: the hush plays, the rain loops fade out with it fading in (the only time they overlap)
    const bool want_hush = sound_on && weather.active() && weather.snow() && weather.amount() > 0.f;
    const bool fade_loops = mPlaying && !want_loops && want_hush;
    if (mPlaying && !want_loops && !fade_loops)
    {
        stopLoops(!sound_on ? "sound off" : !weather.active() ? "weather off" : weather.snow() ? "snow" : "no rain");
    }
    // as the loops: sound or weather off stops the hush at once (it glides only when snow starts or stops)
    if (!mHush.isNull() && (!sound_on || !weather.active()))
    {
        stopHush(!sound_on ? "sound off" : "weather off");
    }
    const bool want_sky = want_loops || want_hush || mPlaying || !mHush.isNull() || !mWaiting.empty();
    if (!want_sky)
    {
        mSkyKnown = false;
        if (!want_steps)
        {
            return;
        }
    }

    // The listener's sky; the listener is where the engine hears from (MediaSoundsEarLocation: camera or avatar)
    const LLVector3d ear_global(gAudiop->getListenerPos());
    if (want_sky && (!mSkyKnown || mTime >= mNextSky))
    {
        sampleSky(gAgent.getPosAgentFromGlobal(ear_global));
        mNextSky = mTime + SKY_EVERY_S;
        if (!mSkyKnown)
        {
            mOpen = mOpenTarget;
            mCover = mCoverTarget;
            mSkyKnown = true;
        }
    }
    const F32 glide = dt / GLIDE_S;
    mOpen += llclamp(mOpenTarget - mOpen, -glide, glide);
    mCover += llclamp(mCoverTarget - mCover, -glide, glide);

    // The decoded files: before the first sound, again each time the loops start, and when a clip's file has gone
    if (mFiles == FILES_READY)
    {
        for (const Waiting& w : mWaiting)
        {
            if (!clipReady(CLIPS[FIRST_THUNDER + w.clap.clip].id))
            {
                LL_INFOS("FSWeatherSound") << CLIPS[FIRST_THUNDER + w.clap.clip].name << " has lost its file: checking the files"
                                           << LL_ENDL;
                mFiles = FILES_UNCHECKED;
                break;
            }
        }
    }
    if (mFiles == FILES_UNCHECKED && mTime >= mRetryAt)
    {
        prepare();
    }
    if (mFiles != FILES_READY)
    {
        return;
    }

    const size_t play = std::min(mWaiting.size(), CLAPS_PER_FRAME);
    for (size_t i = 0; i < play; ++i)
    {
        playClap(mWaiting[i].clap, ear_global);
    }
    mWaiting.erase(mWaiting.begin(), mWaiting.begin() + play);
    // The engine starts a clap when its buffer has loaded (LLAudioSource::update): say when, or that it never did
    for (auto it = mClapsLoading.begin(); it != mClapsLoading.end();)
    {
        LLAudioSource* source = gAudiop->findAudioSource(it->first);
        if (source && source->getCurrentBuffer())
        {
            LL_INFOS("FSWeatherSound") << "clap buffer loaded after " << mTime - it->second << " s, started" << LL_ENDL;
        }
        else if (source && mTime - it->second < 3.f)
        {
            ++it;
            continue;
        }
        else
        {
            LL_INFOS("FSWeatherSound") << "clap dropped: no buffer after " << mTime - it->second << " s" << LL_ENDL;
        }
        it = mClapsLoading.erase(it);
    }

    // The hush: starts when snow falls with sound on, glides out when it stops, then its source is stopped (sound or
    // weather off stop it at once, above)
    if (want_hush && mHush.isNull() && mTime >= mRetryAt)
    {
        startHush();
    }
    if (!mHush.isNull())
    {
        LLAudioSource* source = gAudiop->findAudioSource(mHush);
        if (!source)
        {
            mHush.setNull(); // the engine dropped it (its file failed): again in a while
            mHushLevel = 0.f;
            mRetryAt = mTime + RETRY_S;
            if (mFiles == FILES_READY)
            {
                mFiles = FILES_UNCHECKED; // checked again before it starts next
            }
            LL_INFOS("FSWeatherSound") << "hush stopped: lost" << LL_ENDL;
        }
        else
        {
            if (want_hush)
            {
                mHushSnow = llclamp(3.f * weather.amount(), 0.f, 1.f); // kept for the fade out
            }
            const F32 snow = mHushSnow;
            if (want_hush != mHushWanted)
            {
                mHushWanted = want_hush;
                mNextHushLog = mTime; // say it when it turns
            }
            const F32 step = dt / FADE_S;
            mHushLevel += llclamp((want_hush ? 1.f : 0.f) - mHushLevel, -step, step);
            const F32 gain = fsweather::hushGain(snow, mOpen) * mHushLevel * (mDepth > 0.f ? 0.5f : 1.f); // as the claps
            if (!want_hush && mHushLevel <= 0.f)
            {
                stopHush("snow stopped");
            }
            else
            {
                source->setGain(gain);
                if (mTime >= mNextHushLog)
                {
                    const bool moving = mHushLevel > 0.f && mHushLevel < 1.f;
                    mNextHushLog = mTime + (moving ? 0.5f : LOG_EVERY_S);
                    LL_INFOS("FSWeatherSound") << "hush gain " << gain << " (level " << mHushLevel << ", snow " << snow
                                               << ", open " << mOpen << (want_hush ? "" : ", fading out")
                                               << "), buffer " << (source->getCurrentBuffer() ? 1 : 0) << LL_ENDL;
                }
            }
        }
    }

    if (!mPlaying && !want_loops)
    {
        return;
    }
    if (want_loops)
    {
        const fsweather::RainMix mix = fsweather::rainMix(rain, mOpen, mCover, mRoofDist, mHeight, mDepth);
        mLastGains[0] = mix.light;
        mLastGains[1] = mix.heavy;
        mLastGains[2] = mix.roof;
    }
    if (!mPlaying)
    {
        mLoopLevel = mHush.isNull() ? 1.f : 0.f; // across a switch from snow they fade in while the hush fades out
    }
    else
    {
        const F32 step = dt / FADE_S;
        mLoopLevel += llclamp((want_loops ? 1.f : 0.f) - mLoopLevel, -step, step);
        if (!want_loops && mLoopLevel <= 0.f)
        {
            stopLoops("snow");
            return;
        }
    }
    const F32 gains[3] = { mLastGains[0] * mLoopLevel, mLastGains[1] * mLoopLevel, mLastGains[2] * mLoopLevel };
    if (!mPlaying)
    {
        if (mTime >= mRetryAt)
        {
            startLoops(gains);
        }
        return;
    }
    for (S32 i = 0; i < 3; ++i)
    {
        LLAudioSource* source = gAudiop->findAudioSource(mLoops[i]);
        if (!source)
        {
            // the engine dropped it (its file failed): start again in a while, files checked first
            stopLoops("a loop was lost");
            mRetryAt = mTime + RETRY_S;
            return;
        }
        source->setGain(gains[i]);
    }
    if (mTime >= mNextLog)
    {
        mNextLog = mTime + LOG_EVERY_S;
        LL_INFOS("FSWeatherSound") << "loops light " << gains[0] << " heavy " << gains[1] << " roof " << gains[2]
                                   << " (rain " << rain << " open " << mOpen << " cover " << mCover << " roof at "
                                   << mRoofDist << " m, height " << mHeight << " m, depth " << mDepth << " m), buffers "
                                   << (gAudiop->findAudioSource(mLoops[0])->getCurrentBuffer() ? 1 : 0)
                                   << (gAudiop->findAudioSource(mLoops[1])->getCurrentBuffer() ? 1 : 0)
                                   << (gAudiop->findAudioSource(mLoops[2])->getCurrentBuffer() ? 1 : 0) << LL_ENDL;
    }
}
