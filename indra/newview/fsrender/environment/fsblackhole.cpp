/**
 * @file fsblackhole.cpp
 * @brief Weather event: a black hole that grows over a region restart countdown and swallows the world at 0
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

#include "fsrender/core/pipeline_internal.h"

#include "fsrender/environment/fsblackhole.h"
#include "fsrender/core/fsdrawutil.h"
#include "fsrender/core/fsframedata.h"
#include "fsrender/core/fsframehooks.h"
#include "fsrender/core/fsgpu.h"
#include "fsrender/core/fsrenderlifecycle.h"
#include "fsrender/core/fstargetutil.h"

#include "fsblocktimer.h"
#include "fsreversez.h"
#include "llagent.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "pipeline.h"

#include "fsaudiowarp.h"
#include "fsprecipitation.h" // SceneCameraScope

#include "glm/gtc/type_ptr.hpp"

#include <cmath>

namespace
{
    // The hole's place: this far from the camera when it opens, this high above the horizon, a little to the side of
    // where the camera looks, so it is seen opening
    constexpr F32 DISTANCE_M = 1800.f;
    constexpr F32 ELEVATION_DEG = 16.f;
    constexpr F32 YAW_DEG = 18.f;
    // Its shadow's angular radius: at the start, and 10 s before the end, when it begins to swallow the world
    constexpr F32 START_DEG = 0.3f;
    constexpr F32 FINAL_DEG = 7.5f;
    constexpr F32 FINAL_S = 10.f;
    // The disk is seen this far above its plane, rolled this much: the classic nearly edge-on look
    constexpr F32 DISK_VIEW_DEG = 10.f;
    constexpr F32 DISK_ROLL_DEG = 8.f;
    // After 0: black this long while the region goes down, then the world comes back (it did not restart)
    constexpr F32 HOLD_S = 25.f;
    constexpr F32 TEST_HOLD_S = 8.f;
    constexpr F32 CLOSE_S = 5.f;      // closing: the hole shrinks away and the world comes back out of the black
    // The shader's: where its traced rays begin, and how far the sky around it turns to space
    constexpr F32 MARCH_R = 20.f;

    LLTrace::BlockTimerStatHandle FTM_FS_BLACK_HOLE("FS Weather Black Hole");

    struct Wave
    {
        F64 mStart = -1.0;
        F32 mStrength = 0.f;
    };

    struct State
    {
        bool mActive = false;
        bool mTest = false;
        F64 mSpawn = 0.0;
        F64 mDeadline = 0.0;
        F64 mClose = -1.0;      // closing since, or -1
        F32 mTotal = 0.f;       // seconds the countdown had when the hole opened
        U64 mRegion = 0;
        LLVector3d mCenter;     // global
        LLVector3 mNormal;      // the disk's axis, agent space
        LLVector3 mE1;          // in the disk's plane
        Wave mWaves[3];
        U32 mNextWave = 0;
        S32 mLastBeat = -1;     // the last whole second a heartbeat ripple ran for
    };
    State sState;
    S32 sLastTest = 0;

    LLGLSLShader sProgram;
    bool sProgramTried = false;
    LLRenderTarget* sCopy = nullptr;

    bool feature_on()
    {
        static LLCachedControl<bool> on(gSavedSettings, "FSWeatherBlackHole", false);
        return on;
    }

    F64 now_s()
    {
        return LLFrameTimer::getElapsedSeconds();
    }

    F32 smooth(F32 edge0, F32 edge1, F32 x)
    {
        const F32 t = llclamp((x - edge0) / (edge1 - edge0), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    void add_wave(F32 strength)
    {
        Wave& w = sState.mWaves[sState.mNextWave];
        sState.mNextWave = (sState.mNextWave + 1) % 3;
        w.mStart = now_s();
        w.mStrength = strength;
    }

    void close_hole()
    {
        if (sState.mActive && sState.mClose < 0.0)
        {
            sState.mClose = now_s();
        }
    }

    void open_hole(S32 seconds, bool test)
    {
        if (seconds <= 0)
        {
            return;
        }
        const F64 now = now_s();
        const U64 region = gAgent.getRegion() ? gAgent.getRegion()->getHandle() : 0;
        // with the feature off nothing steps the hole: one left from an earlier countdown, or another region's, is
        // forgotten here
        const bool stale = now > sState.mDeadline + (F64)HOLD_S || (!test && region != sState.mRegion);
        if (sState.mActive && sState.mClose < 0.0 && !stale)
        {
            // a new notice: the deadline moves, and a ripple runs across the sky
            sState.mDeadline = now + (F64)seconds;
            sState.mTotal = llmax(sState.mTotal, (F32)seconds);
            add_wave(0.5f);
            return;
        }
        LLViewerCamera* camera = LLViewerCamera::getInstance();
        LLVector3 at = camera->getAtAxis();
        at.mV[VZ] = 0.f;
        if (at.normVec() < 1e-3f)
        {
            at = LLVector3::x_axis;
        }
        at = at * LLQuaternion(YAW_DEG * DEG_TO_RAD, LLVector3::z_axis);
        const F32 elevation = ELEVATION_DEG * DEG_TO_RAD;
        LLVector3 dir = at * cosf(elevation) + LLVector3::z_axis * sinf(elevation);
        dir.normVec();

        State s;
        s.mActive = true;
        s.mTest = test;
        s.mSpawn = now;
        s.mDeadline = now + (F64)seconds;
        s.mTotal = (F32)seconds;
        s.mRegion = region;
        s.mCenter = gAgent.getPosGlobalFromAgent(camera->getOrigin() + dir * DISTANCE_M);
        // the disk: seen DISK_VIEW_DEG above its plane from where the camera is now, rolled a little
        const LLVector3 to_cam = -dir;
        LLVector3 perp = LLVector3::z_axis - to_cam * (LLVector3::z_axis * to_cam);
        perp.normVec();
        const F32 view = DISK_VIEW_DEG * DEG_TO_RAD;
        LLVector3 normal = to_cam * sinf(view) + perp * cosf(view);
        normal = normal * LLQuaternion(DISK_ROLL_DEG * DEG_TO_RAD, to_cam);
        normal.normVec();
        LLVector3 e1 = normal % to_cam;
        if (e1.normVec() < 1e-3f)
        {
            e1 = LLVector3::x_axis;
        }
        s.mNormal = normal;
        s.mE1 = e1;
        sState = s;
        add_wave(1.f);
        LL_INFOS("FSWeather") << "Black hole opened: region restart in " << seconds << " s" << (test ? " (test)" : "") << LL_ENDL;
    }

    // What the pass draws this frame, from the countdown
    struct Look
    {
        F32 rs = 0.f;           // Schwarzschild radius, metres
        F32 disk = 0.f;         // disk brightness
        F32 disk_shown = 0.f;
        F32 space = 0.f;        // deep space around the hole 0..1
        F32 pull = 0.f;
        F32 swirl = 0.f;
        F32 flash = 0.f;
        F32 black = 0.f;
        F32 end = 0.f;          // 0..1 over the last FINAL_S seconds
        F32 warp = 0.f;         // the sounds' warp 0..1 (FSWeatherBlackHoleSound)
        F32 beat = 0.f;         // the last heartbeat ripple, 1 as it starts, fading
        F32 stretch = 0.f;      // spaghettification 0..0.95: the shader's fs_bh_stretch
    };

    // false: nothing to draw (and the hole forgotten once closed)
    bool step(Look& look)
    {
        State& s = sState;
        const F64 now = now_s();
        if (!s.mTest)
        {
            const U64 region = gAgent.getRegion() ? gAgent.getRegion()->getHandle() : 0;
            if (region != s.mRegion)
            {
                close_hole(); // left the region: its restart is not ours
            }
        }
        const F32 remaining = (F32)(s.mDeadline - now);
        const F32 age = (F32)(now - s.mSpawn);
        if (s.mClose < 0.0 && remaining < -(s.mTest ? TEST_HOLD_S : HOLD_S))
        {
            close_hole(); // still here: the region did not restart
        }
        F32 open = 1.f;
        if (s.mClose >= 0.0)
        {
            open = 1.f - (F32)(now - s.mClose) / CLOSE_S;
            if (open <= 0.f)
            {
                s = State();
                LL_INFOS("FSWeather") << "Black hole closed" << LL_ENDL;
                return false;
            }
            open = open * open * (3.f - 2.f * open);
        }

        // the shadow grows evenly in log size until 10 s before the end; then it swells until the camera is inside
        const F32 before = s.mTotal > FINAL_S ? llclamp(1.f - (remaining - FINAL_S) / (s.mTotal - FINAL_S), 0.f, 1.f) : 1.f;
        const F32 deg = START_DEG * powf(FINAL_DEG / START_DEG, powf(before, 1.6f));
        F32 radius = DISTANCE_M * tanf(deg * DEG_TO_RAD);
        const F32 birth = smooth(0.f, 3.5f, age);
        radius *= birth;
        const F32 end = llclamp(1.f - remaining / FINAL_S, 0.f, 1.f);
        look.end = end;
        radius += (2.9f * DISTANCE_M - radius) * end * end * end;
        radius *= open;
        look.rs = radius / 2.6f;

        look.disk = 6.f * smooth(1.f, 6.f, age) * (1.f + 2.f * end);
        look.disk_shown = smooth(0.5f, 5.f, age) * open;
        look.space = llmin(1.f, 0.6f * smooth(0.f, 8.f, age) + 0.4f * end * end) * open;
        look.pull = (0.3f + 4.f * end * end) * open;
        look.swirl = 1.2f + 3.f * end;
        look.flash = smooth(0.f, 0.2f, age) * expf(-age * 1.8f) * open;
        look.black = (remaining <= 0.f ? 1.f : 1.f - smooth(0.f, 1.2f, remaining)) * open;
        // the sounds: a little as it grows, strongly as it swallows the world
        look.warp = llclamp(0.2f * before * before * birth + 0.8f * powf(end, 1.5f), 0.f, 1.f) * open;
        // the world stretched toward the hole: gently as it grows, up to tearing apart at the shadow's edge at the end
        look.stretch = llclamp(0.3f + 0.2f * before + 0.45f * end * end, 0.f, 0.95f) * open;
        const Wave& last = s.mWaves[(s.mNextWave + 2) % 3];
        look.beat = last.mStart >= 0.0 ? expf(-(F32)(now - last.mStart) * 4.f) * last.mStrength : 0.f;

        // a heartbeat ripple each second of the last ten
        if (remaining > 0.f && remaining < FINAL_S && s.mClose < 0.0)
        {
            const S32 beat = (S32)floorf(remaining);
            if (beat != s.mLastBeat)
            {
                s.mLastBeat = beat;
                add_wave(0.25f + 0.5f * end);
            }
        }
        return look.rs > 0.01f || look.flash > 1e-3f;
    }

    bool create_program()
    {
        sProgramTried = true;
        sProgram.mName = "FS Black Hole";
        sProgram.mShaderFiles.clear();
        sProgram.clearPermutations();
        sProgram.mShaderFiles.push_back(std::make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        sProgram.mShaderFiles.push_back(std::make_pair("deferred/fsBlackHoleF.glsl", GL_FRAGMENT_SHADER));
        sProgram.mShaderLevel = LLViewerShaderMgr::instance()->getShaderLevel(LLViewerShaderMgr::SHADER_DEFERRED);
        // optional: failing doesn't fail the viewer's shader load it may be part of
        if (!LLShaderMgr::instance()->fsCreateOptional(&sProgram))
        {
            LL_WARNS("ShaderLoading") << "FS Black Hole failed to build, no black hole on a region restart" << LL_ENDL;
            sProgram.unload();
            return false;
        }
        return true;
    }

    bool program_ready()
    {
        return sProgramTried ? sProgram.isComplete() : create_program();
    }

    void unload_program()
    {
        sProgram.unload();
        sProgramTried = false;
    }

    void shaders_loaded()
    {
        unload_program();
        // With the viewer's other shaders: built when the hole opens, it froze the viewer for 3 s
        if (feature_on())
        {
            create_program();
        }
    }

    void release_gl()
    {
        unload_program();
        fsDeleteTarget(sCopy);
    }

    FSRenderLifecycle::Registration sLife("FSBlackHole", &shaders_loaded, &release_gl);

    // FSWeatherBlackHoleSound: every sound slows (time runs slower near the hole), loses its highs and, at 0, fades
    // out; each heartbeat ripple bends the pitch down for a moment. Back to neutral for a second when it ends, then
    // the audio backend is left as before.
    bool sSoundEngaged = false;
    LLFrameTimer sSoundNeutral;

    void sound_warp(const Look* look)
    {
        static LLCachedControl<bool> sound_on(gSavedSettings, "FSWeatherBlackHoleSound", true);
        if (look && sound_on && look->warp > 1e-3f)
        {
            const F32 w = look->warp;
            const F32 t = (F32)fmod(now_s(), 1000.0);
            const F32 wobble = 0.025f * w * sinf(t * 1.7f) + 0.012f * w * sinf(t * 4.3f);
            const F32 pitch = 1.f - 0.6f * w - 0.12f * look->beat + wobble;
            const F32 gain_hf = powf(0.02f, w);
            const F32 gain = 1.f - look->black;
            FSAudioWarp::set(pitch, gain_hf, gain);
            sSoundEngaged = true;
            sSoundNeutral.reset();
            return;
        }
        if (!sSoundEngaged)
        {
            return;
        }
        FSAudioWarp::set(1.f, 1.f, 1.f);
        if (sSoundNeutral.getElapsedTimeF32() > 1.f)
        {
            FSAudioWarp::disengage();
            sSoundEngaged = false;
        }
    }

    bool black_hole_active()
    {
        // FSWeatherBlackHoleTest: a pretend countdown of that many seconds, 0 to close it
        static LLCachedControl<S32> test(gSavedSettings, "FSWeatherBlackHoleTest", 0);
        if (test != sLastTest)
        {
            sLastTest = test;
            if (test > 0)
            {
                if (sState.mActive && sState.mTest)
                {
                    sState = State(); // a new test starts over
                }
                open_hole(test, true);
            }
            else if (sState.mTest)
            {
                close_hole();
            }
        }
        if (!feature_on())
        {
            if (sState.mActive && sState.mTest)
            {
                sState = State();
            }
            sound_warp(nullptr);
            return false;
        }
        if (!sState.mActive)
        {
            sound_warp(nullptr);
        }
        return sState.mActive && !gCubeSnapshot;
    }

    void black_hole_run(FSFrameHookContext& ctx)
    {
        LLPipeline& pipe = ctx.mPipe;
        Look look;
        const bool shown = step(look);
        sound_warp(shown ? &look : nullptr); // before anything below can skip the draw: the sounds follow the hole anyway
        if (!shown || !pipe.mRT || pipe.mScreenTriangleVB.isNull() || !program_ready())
        {
            return;
        }
        const FSFrameData& frame = FSFrameData::get();
        if (frame.mActive && !frame.mCameraTaken)
        {
            return;
        }
        // a snapshot (or its tile) has its own camera, the one its depth was drawn with, and no jitter
        FSPrecipitation::SceneCameraScope scene_camera("black hole");
        LLRenderTarget& screen = pipe.mRT->screen;
        const U32 width = screen.getWidth();
        const U32 height = screen.getHeight();
        if (width == 0 || height == 0)
        {
            return;
        }

        // as the scene's depth was written: the frame's camera with its jitter, in the depth's own convention
        const glm::mat4 view = frame.mActive ? frame.mCamera.mView : get_current_modelview();
        const glm::mat4 proj = FSReverseZ::rasterProjection(
            frame.mActive ? glm::mat4(FSFrameData::jittered(glm::dmat4(frame.mCamera.mProj), frame.mJitterX, frame.mJitterY)) : get_current_projection());
        const glm::mat4 inv_proj = glm::inverse(proj);

        const LLVector3 center_agent = gAgent.getPosAgentFromGlobal(sState.mCenter);
        const glm::vec4 hc = view * glm::vec4(center_agent.mV[VX], center_agent.mV[VY], center_agent.mV[VZ], 1.f);
        const glm::mat3 rot(view);
        const glm::vec3 normal = glm::normalize(rot * glm::vec3(sState.mNormal.mV[VX], sState.mNormal.mV[VY], sState.mNormal.mV[VZ]));
        const glm::vec3 e1 = glm::normalize(rot * glm::vec3(sState.mE1.mV[VX], sState.mE1.mV[VY], sState.mE1.mV[VZ]));
        const glm::vec3 hc3(hc);
        const F32 hole_dist = glm::length(hc3);

        // The ripples now: radius and width in radians from the hole, fading as they run out
        const F64 now = now_s();
        F32 waves[12] = {};
        bool wave_on = false;
        for (U32 i = 0; i < 3; ++i)
        {
            const Wave& w = sState.mWaves[i];
            if (w.mStart < 0.0)
            {
                continue;
            }
            const F32 age = (F32)(now - w.mStart);
            const F32 radius = 0.9f * age;
            const F32 strength = w.mStrength * expf(-age * 0.7f);
            if (radius > F_PI || strength < 0.01f)
            {
                continue;
            }
            waves[i * 4 + 0] = radius;
            waves[i * 4 + 1] = 0.03f + 0.02f * age;
            waves[i * 4 + 2] = strength;
            wave_on = true;
        }

        // The box the pass draws in: the whole screen with ripples running or near the end; else around the hole,
        // as far as its traced rays and the space around it reach
        F32 box[4] = { 0.f, 0.f, 1.f, 1.f };
        if (!wave_on && look.end <= 0.f && hole_dist > 1.f)
        {
            const F32 shadow = asinf(llclamp(2.6f * look.rs / hole_dist, 0.f, 1.f));
            // as far as the traced rays, and as far as the sky darkens around it (the shader's fs_bh_space_share,
            // under 1 % past 2.2 times its reach), so nothing shows at the box's edge
            const F32 space_reach = shadow * (5.f + 35.f * look.space * look.space);
            const F32 reach = llmax(asinf(llclamp(MARCH_R * look.rs / hole_dist, 0.f, 1.f)), 2.2f * space_reach) + 0.02f;
            const glm::vec3 axis = hc3 / hole_dist;
            bool whole = reach > 1.2f;
            F32 lo[2] = { 2.f, 2.f };
            F32 hi[2] = { -2.f, -2.f };
            const glm::vec3 up = std::fabs(axis.y) < 0.99f ? glm::vec3(0.f, 1.f, 0.f) : glm::vec3(1.f, 0.f, 0.f);
            const glm::vec3 t1 = glm::normalize(glm::cross(up, axis));
            const glm::vec3 t2 = glm::cross(axis, t1);
            for (S32 i = 0; i < 16 && !whole; ++i)
            {
                const F32 a = (F32)i / 16.f * 2.f * F_PI;
                const glm::vec3 d = axis * cosf(reach) + (t1 * cosf(a) + t2 * sinf(a)) * sinf(reach);
                if (d.z > -0.02f)
                {
                    whole = true; // reaches behind the camera
                    break;
                }
                const glm::vec4 c = proj * glm::vec4(d, 1.f);
                for (S32 k = 0; k < 2; ++k)
                {
                    const F32 v = c[k] / c.w * 0.5f + 0.5f;
                    lo[k] = llmin(lo[k], v);
                    hi[k] = llmax(hi[k], v);
                }
            }
            if (!whole)
            {
                if (hi[0] < 0.f || hi[1] < 0.f || lo[0] > 1.f || lo[1] > 1.f)
                {
                    return; // all of it off the screen
                }
                box[0] = llclamp(lo[0], 0.f, 1.f);
                box[1] = llclamp(lo[1], 0.f, 1.f);
                box[2] = llclamp(hi[0], 0.f, 1.f);
                box[3] = llclamp(hi[1], 0.f, 1.f);
            }
        }
        const S32 x0 = llmax((S32)floorf(box[0] * width) - 2, 0);
        const S32 y0 = llmax((S32)floorf(box[1] * height) - 2, 0);
        const S32 x1 = llmin((S32)ceilf(box[2] * width) + 2, (S32)width);
        const S32 y1 = llmin((S32)ceilf(box[3] * height) + 2, (S32)height);
        if (x1 <= x0 || y1 <= y0)
        {
            return;
        }
        if (fsEnsureTarget(sCopy, width, height, GL_RGBA16F) == FSTargetResult::Failed)
        {
            return;
        }
        sCopy->copyContents(screen, x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        const F32 rect[4] = { (F32)x0 / width, (F32)y0 / height, (F32)x1 / width, (F32)y1 / height };

        static LLStaticHashedString s_inv_proj("fs_inv_proj");
        static LLStaticHashedString s_proj("fs_proj");
        static LLStaticHashedString s_center("fs_bh_center");
        static LLStaticHashedString s_normal("fs_bh_normal");
        static LLStaticHashedString s_e1("fs_bh_e1");
        static LLStaticHashedString s_params("fs_bh_params");
        static LLStaticHashedString s_pull("fs_bh_pull");
        static LLStaticHashedString s_wave("fs_bh_wave");
        static LLStaticHashedString s_rect("fs_bh_rect");
        static LLStaticHashedString s_far("fs_bh_far");
        static LLStaticHashedString s_box_fade("fs_bh_box_fade");
        static LLStaticHashedString s_stretch("fs_bh_stretch");

        LLGLDepthTest depth(GL_FALSE, GL_FALSE);
        LLGLDisable blend(GL_BLEND);
        LLGLDisable cull(GL_CULL_FACE);
        screen.bindTarget();
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(x0, y0, x1 - x0, y1 - y0);
        gGL.setColorMask(true, false); // the screen's alpha is glow: kept
        sProgram.bind();
        sProgram.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, sCopy, false, LLTexUnit::TFO_BILINEAR);
        sProgram.bindTexture(LLShaderMgr::DEFERRED_DEPTH, &pipe.mRT->deferredScreen, true, LLTexUnit::TFO_POINT);
        sProgram.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (F32)width, (F32)height);
        sProgram.uniformMatrix4fv(s_inv_proj, 1, GL_FALSE, glm::value_ptr(inv_proj));
        sProgram.uniformMatrix4fv(s_proj, 1, GL_FALSE, glm::value_ptr(proj));
        sProgram.uniform4f(s_center, hc.x, hc.y, hc.z, look.rs);
        sProgram.uniform3f(s_normal, normal.x, normal.y, normal.z);
        sProgram.uniform3f(s_e1, e1.x, e1.y, e1.z);
        sProgram.uniform4f(s_params, (F32)fmod(now - sState.mSpawn, 1000.0), look.disk, look.space, look.black);
        sProgram.uniform4f(s_pull, look.pull, look.swirl, look.flash, look.disk_shown);
        sProgram.uniform4fv(s_wave, 3, waves);
        sProgram.uniform4fv(s_rect, 1, rect);
        sProgram.uniform1f(s_far, LLViewerCamera::getInstance()->getFar());
        sProgram.uniform1f(s_box_fade, (x0 > 0 || y0 > 0 || x1 < (S32)width || y1 < (S32)height) ? 1.f : 0.f);
        sProgram.uniform1f(s_stretch, look.stretch);
        fsDrawScreenTriangle(pipe.mScreenTriangleVB);
        sProgram.unbindTexture(LLShaderMgr::DEFERRED_DIFFUSE);
        sProgram.unbindTexture(LLShaderMgr::DEFERRED_DEPTH);
        sProgram.unbind();
        gGL.setColorMask(true, true);
        screen.flush();
    }

    // On the HDR scene before FSR's masks, bloom, exposure and the reflections' copy: the disk blooms, water
    // reflects it, and FSR takes it as part of the scene
    FSFrameHooks::Registration sBlackHoleHook(FSFramePoint::PostHDRScene, -200, "FS Weather Black Hole", FTM_FS_BLACK_HOLE,
                                              &black_hole_run, &black_hole_active,
                                              { FSFrameHooks::reads(FSFrameResource::DEPTH, FSGPU::SAMPLED_READ),
                                                FSFrameHooks::readsWrites(FSFrameResource::SCENE, FSGPU::SAMPLED_READ, FSGPU::ATTACHMENT) },
                                              true); // in snapshots too
}

void FSBlackHole::restartCountdown(S32 seconds)
{
    if (seconds < 0)
    {
        close_hole();
        return;
    }
    // kept with the feature off too, so turning it on during a countdown shows it
    open_hole(seconds, false);
}

bool FSBlackHole::isShown()
{
    return sState.mActive && feature_on() && !gCubeSnapshot;
}
