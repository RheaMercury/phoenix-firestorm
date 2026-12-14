/**
 * @file fsthunder.cpp
 * @brief Weather: thunder and lightning strikes, their flash and claps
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

#include "fsthunder.h"

#include "fsweather.h"
#include "llagent.h"
#include "llenvironment.h"
#include "llsettingssky.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"

#include <chrono>
#include <cmath>

// Weather: thunder
namespace
{
    constexpr F32 STORM_RAIN = 0.4f;
    constexpr F32 STRIKE_FORGOTTEN = 1.5f; // s, as flashAt
    constexpr F32 STORM_DROP_M = 20.f;     // the strike's ground below the camera
    constexpr size_t MAX_CLAPS = 8;
}

void FSThunder::drop()
{
    mStrikes.clear();
    mPending.clear();
    mClaps.clear();
}

// 1 at night, 0 in full day: the current sky's total ambient luminance, so an overcast or dim sky counts as darker
// than the sun's height alone would say; 0.1 is a night's ambient, 0.6 a bright day's.
F32 FSThunder::darkness()
{
    LLSettingsSky::ptr_t sky = LLEnvironment::instance().getCurrentSky();
    if (!sky)
    {
        return 0.f;
    }
    const LLColor4 amb = sky->getTotalAmbient();
    const F32 lum = 0.2126f * amb.mV[0] + 0.7152f * amb.mV[1] + 0.0722f * amb.mV[2];
    const F32 x = llclamp((lum - 0.1f) / 0.5f, 0.f, 1.f);
    const F32 dark = 1.f - x * x * (3.f - 2.f * x);
    if (mTime >= mDarkLog)
    {
        mDarkLog = mTime + 60.f;
        LL_INFOS("FSThunder") << "dark " << dark << " (ambient luminance " << lum << ")" << LL_ENDL;
    }
    return dark;
}

void FSThunder::strike(F32 distance, const LLVector3& cam_agent)
{
    Active a; // update() seeded mRng
    a.strike = fsweather::makeStrike(mRng, distance);
    if (a.strike.bolt)
    {
        a.segments = fsweather::makeBolt(mRng);
    }
    a.origin_agent = LLVector3(cam_agent.mV[VX], cam_agent.mV[VY], cam_agent.mV[VZ] - STORM_DROP_M);
    a.origin_global = gAgent.getPosGlobalFromAgent(a.origin_agent);

    const F32 d = a.strike.distance;
    Clap clap{ fsweather::thunderClip(d, mRng.next(), a.strike.close), a.strike.close ? 1.f : fsweather::thunderGain(d), LLVector3(a.strike.dir.mV[VX], a.strike.dir.mV[VY], 0.f) };
    const F32 delay = fsweather::thunderDelay(d);
    mPending.push_back({ mTime + delay, clap });
    LL_INFOS("FSThunder") << "strike at " << d << " m, " << a.strike.strokes.size() << " strokes, bolt "
                          << (a.strike.bolt ? "yes" : "no") << ", clap in " << delay << " s" << LL_ENDL;
    mStrikes.push_back(std::move(a));
}

void FSThunder::update(F32 dt)
{
    dt = llclamp(dt, 0.f, 1.f);
    mTime += dt;

    FSWeather& weather = FSWeather::instance();
    const bool active = weather.active();
    const bool thunder_on = weather.thunder(); // the sim's while it sets the weather
    const F32 rain = weather.snow() ? 0.f : fsweather::stormRain(weather.amount(), false);
    const bool storm = active && thunder_on && rain >= STORM_RAIN;

    // reset even while weather is off, or it would fire when weather comes back
    static LLCachedControl<bool> strike_now(gSavedSettings, "FSWeatherThunderStrikeNow", false);
    bool now = strike_now;
    if (now)
    {
        gSavedSettings.setBOOL("FSWeatherThunderStrikeNow", false);
        now = active;
    }
    // a held flash shows with no strike too, toward the last strike's glow (or the default, north)
    static LLCachedControl<F32> hold_setting(gSavedSettings, "FSWeatherThunderHold", 0.f);
    const F32 hold = hold_setting;
    if (!now && !storm && mStrikes.empty() && mPending.empty() && mClaps.empty())
    {
        mStorm = false;
        mHasCam = false;
        mFlash = (active && hold > 0.f) ? hold * (0.25f + 1.75f * darkness()) : 0.f;
        return;
    }

    const LLVector3 cam = LLViewerCamera::getInstance()->getOrigin();
    const LLVector3d cam_global = gAgent.getPosGlobalFromAgent(cam);
    if (gAgent.getTeleportState() != LLAgent::TELEPORT_NONE || (mHasCam && (cam_global - mLastCam).length() > 100.0))
    {
        drop();
    }
    mLastCam = cam_global;
    mHasCam = true;

    if (!mSeeded)
    {
        mRng = fsweather::ThunderRng((U64)std::chrono::steady_clock::now().time_since_epoch().count());
        mSeeded = true;
    }

    if (now)
    {
        strike(1000.f, cam);
    }

    if (storm)
    {
        const F32 strikes = weather.thunderStrikes();
        if (!mStorm)
        {
            mNext = fsweather::thunderNextWait(mRng, rain, strikes, true);
        }
        else if (strikes != mStrikesSetting)
        {
            // the slider acts now, not after a wait drawn at the old setting
            mNext = llmin(mNext, fsweather::thunderNextWait(mRng, rain, strikes, false));
        }
        mStrikesSetting = strikes;
        mNext -= dt;
        if (mNext <= 0.f)
        {
            strike(-1.f, cam);
            mNext = fsweather::thunderNextWait(mRng, rain, strikes, false);
        }
    }
    mStorm = storm;

    // Age the strikes, keep where they struck in agent space, find the brightest
    const F32 dark = darkness();
    const F32 scale = 0.25f + 1.75f * dark;
    F32 total = 0.f, best = -1.f;
    for (size_t i = 0; i < mStrikes.size();)
    {
        Active& a = mStrikes[i];
        a.age += dt;
        if (a.age > STRIKE_FORGOTTEN)
        {
            mStrikes.erase(mStrikes.begin() + i);
            continue;
        }
        a.origin_agent = gAgent.getPosAgentFromGlobal(a.origin_global);
        const F32 f = fsweather::flashAt(a.strike, a.age);
        total += f;
        if (f > best && f > 0.f)
        {
            best = f;
            const F32 sine = std::sin(std::atan(1500.f / llmax(a.strike.distance, 1.f)));
            const F32 cosine = std::sqrt(1.f - sine * sine);
            mFlashHeight = sine;
            mFlashDir = LLVector3(a.strike.dir.mV[VX] * cosine, a.strike.dir.mV[VY] * cosine, sine);
        }
        ++i;
    }
    mFlash = (active && hold > 0.f ? hold : total) * scale; // held as a raw flash, so day and night differ as a strike's

    // Claps that came due
    for (size_t i = 0; i < mPending.size();)
    {
        if (mPending[i].due <= mTime)
        {
            LL_INFOS("FSThunder") << "clap due: clip " << (S32)mPending[i].clap.clip << ", gain " << mPending[i].clap.gain << LL_ENDL;
            mClaps.push_back(mPending[i].clap);
            if (mClaps.size() > MAX_CLAPS)
            {
                mClaps.erase(mClaps.begin());
            }
            mPending.erase(mPending.begin() + i);
        }
        else
        {
            ++i;
        }
    }
}

std::vector<FSThunder::Clap> FSThunder::takeClaps()
{
    std::vector<Clap> out;
    out.swap(mClaps);
    return out;
}
