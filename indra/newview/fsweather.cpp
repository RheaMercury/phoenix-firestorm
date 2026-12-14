/**
 * @file fsweather.cpp
 * @brief Weather: per-frame rain/snow state (settings, wind)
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

#include "fsweather.h"

#include "fsshelter.h"
#include "fsavatarweather.h" // Weather: "Fill snow now"
#include "fssnowmemory.h" // Weather: "Fill snow now"
#include "fsrender/environment/fswaterripples.h"
#include "llagent.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llwind.h"
#include "pipeline.h"

#include <algorithm>
#include <cmath>

extern U32 gFrameCount;

extern bool gCubeSnapshot;

bool FSWeather::active() const
{
    return showing() && LLPipeline::sRenderDeferred && !gCubeSnapshot;
}

bool FSWeather::showing() const
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSWeatherEnabled", false);
    static LLCachedControl<bool> keep_ready(gSavedSettings, "FSWeatherKeepReady", false);
    return fsweather::weatherGates(enabled, keep_ready, mHold, mOverrideOff).showing;
}

bool FSWeather::refreshLoaded()
{
    // the settings' own values: this runs from their change listeners, which a cached control may not have seen yet
    const bool loaded = fsweather::weatherGates(gSavedSettings.getBOOL("FSWeatherEnabled"), gSavedSettings.getBOOL("FSWeatherKeepReady"),
                                                mHold, mOverrideOff).loaded;
    if (loaded == mLoaded)
    {
        return false;
    }
    mLoaded = loaded;
    LL_INFOS("FSWeather") << "Weather shaders " << (loaded ? "loaded" : "unloaded") << " (hold " << mHold << ")" << LL_ENDL;
    return true;
}

void FSWeather::setHold(bool hold)
{
    mHold = hold;
    if (refreshLoaded())
    {
        if (hold)
        {
            fs_note_weather_hold_reload(); // a failed load then drops the hold, not the user's shader settings
        }
        handleSetShaderChanged(LLSD(true));
    }
}

bool FSWeather::thunder() const
{
    static LLCachedControl<bool> thunder_on(gSavedSettings, "FSWeatherThunder", false);
    return mOverride.has("thunder") ? mOverride["thunder"].asBoolean() : (bool)thunder_on;
}

F32 FSWeather::thunderStrikes() const
{
    static LLCachedControl<F32> strikes(gSavedSettings, "FSWeatherThunderStrikes", 0.5f);
    return llclamp(mOverride.has("strikes") ? (F32)mOverride["strikes"].asReal() : (F32)strikes, 0.f, 1.f);
}

// Weather: in F64 until wrapped, as agent space moves with the agent's region
LLVector2 FSWeather::rainOffset() const
{
    constexpr F64 PERIOD = 768.0; // metres: 128 cells of 6 m, 384 of 2 m, 1536 of 0.5 m
    const LLVector3d origin = gAgent.getPosGlobalFromAgent(LLVector3::zero);
    return LLVector2((F32)fmod(origin.mdV[VX], PERIOD), (F32)fmod(origin.mdV[VY], PERIOD));
}

U32 FSWeather::quality() const
{
    static LLCachedControl<U32> quality(gSavedSettings, "FSWeatherQuality", 2);
    return std::min<U32>(quality, 2);
}

void FSWeather::setOverride(const LLSD& state)
{
    mOverride = state;
    mOverrideOff = state["off"].asBoolean(); // showing() asks every frame, many times
}

void FSWeather::clearOverride()
{
    mOverride = LLSD();
    mOverrideOff = false;
}

void FSWeather::update(F32 dt)
{
    FSWaterRipples::idle(); // Weather: the rain rings' maps go when the rain is over, water in view or not
    // Weather: weather off dries the ground at once
    if (!active())
    {
        mGround = fsweather::GroundState();
        mSnowLevel = 0.f;
    }
    // the rain needs to know where the roofs are while it can fall, and the wet ground while it dries
    const bool wants_shelter = active() || groundActive();
    if (wants_shelter != mWantsShelter)
    {
        mWantsShelter = wants_shelter;
        FSShelterMap::instance().want(mWantsShelter);
    }

    // Weather: "Fill snow now" (testing): the general level full and the memory's cells start over from
    // it, the prints kept, the avatars out in the open full too; with the weather off it only resets
    static LLCachedControl<bool> fill(gSavedSettings, "FSWeatherFillSnow", false);
    if (fill)
    {
        if (active())
        {
            fsweather::fillSnow(mSnowLevel);
            FSSnowMemory::instance().clearCells();
            FSAvatarWeather::instance().fillSnow();
        }
        gSavedSettings.setBOOL("FSWeatherFillSnow", false);
    }

    if (!showing()) // a sim holding shows its override with the user's weather off
    {
        return;
    }
    static LLCachedControl<U32> precipitation(gSavedSettings, "FSWeatherPrecipitation", 0);
    static LLCachedControl<F32> amount(gSavedSettings, "FSWeatherAmount", 0.2f);
    static LLCachedControl<F32> wind_min(gSavedSettings, "FSWeatherWindMin", 0.1f);
    static LLCachedControl<F32> wind_max(gSavedSettings, "FSWeatherWindMax", 0.35f);
    static LLCachedControl<bool> follow(gSavedSettings, "FSWeatherWindFollowRegion", true);
    static LLCachedControl<F32> wind_from(gSavedSettings, "FSWeatherWindFrom", 270.f);

    const bool has_override = mOverride.isMap();
    mSnow = precipitation == 1;
    mAmount = amount;
    F32 lull = wind_min, gust = wind_max, from = wind_from;
    bool follow_region = follow;
    if (has_override)
    {
        if (mOverride.has("precipitation")) mSnow = mOverride["precipitation"].asString() == "snow";
        if (mOverride.has("amount")) mAmount = (F32)mOverride["amount"].asReal();
        if (mOverride.has("wind_min")) lull = (F32)mOverride["wind_min"].asReal();
        if (mOverride.has("wind_max")) gust = (F32)mOverride["wind_max"].asReal();
        if (mOverride.has("wind_from"))
        {
            from = (F32)mOverride["wind_from"].asReal();
            follow_region = false; // a script that names a direction means it
        }
    }
    mAmount = llclamp(mAmount, 0.f, 1.f);
    // A storm (thunder on) rains 20 % harder; every reader of amount() follows, the setting stays
    mAmount = fsweather::stormBoost(mAmount, thunder(), mSnow, 1.f);

    LLViewerRegion* region = gAgent.getRegion();
    if (follow_region && region)
    {
        const LLVector3 pos = region->getPosRegionFromAgent(LLViewerCamera::getInstance()->getOrigin());
        const LLVector3 v = region->mWind.getVelocity(pos); // +x east, +y north, the way it blows to
        if (v.mV[VX] * v.mV[VX] + v.mV[VY] * v.mV[VY] > 1e-4f)
        {
            mTargetHeading = std::atan2(v.mV[VY], v.mV[VX]);
        }
    }
    else
    {
        const LLVector2 d = fsweather::windDirFromCompass(from);
        mTargetHeading = std::atan2(d.mV[VY], d.mV[VX]);
    }

    // Weather: tiled snapshots call display() once per tile; the wind moves once per frame
    if (gFrameCount == mLastFrame)
    {
        return;
    }
    mLastFrame = gFrameCount;
    const fsweather::WindParams p{ lull, std::max(lull, gust), follow_region };
    fsweather::advanceWind(mWind, p, dt, mTargetHeading);
    // Weather: ground wetness
    fsweather::advanceGround(mGround, dt, active() && !mSnow && mAmount > 0.f, mAmount);
    fsweather::advanceSnow(mSnowLevel, dt, active() && mSnow && mAmount > 0.f, active() && !mSnow && mAmount > 0.f, mAmount);
}

bool FSWeather::groundActive() const
{
    // Weather: also while drawing a cube snapshot, so the reflection probes see the wet ground.
    // update() runs outside snapshots and zeroes the levels whenever the weather is off.
    return showing() && LLPipeline::sRenderDeferred && std::max(mGround.wet, mGround.puddle) > 0.001f;
}

// Weather: lying snow; true during cube snapshots too, like groundActive()
bool FSWeather::snowLying() const
{
    return showing() && LLPipeline::sRenderDeferred && mSnowLevel > 0.001f;
}

bool FSWeather::lyingSnow() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherLyingSnow", true);
    return v;
}

// Weather: snow trails
bool FSWeather::snowTrails() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherSnowTrails", true);
    return v;
}

// Weather: deep snow
bool FSWeather::deepSnow() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherDeepSnow", true);
    return v;
}

// Weather: on avatars
bool FSWeather::onAvatars() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherOnAvatars", true);
    return active() && v;
}

// Weather: deep snow range
F32 FSWeather::deepSnowRange() const
{
    static LLCachedControl<F32> v(gSavedSettings, "FSWeatherDeepSnowRange", 15.f);
    return v >= 5.f ? llmin((F32)v, 35.f) : 5.f; // NaN takes the low end
}

// Weather: snowflake size and count, times the defaults, 0.5 to 3
F32 FSWeather::flakeSize() const
{
    static LLCachedControl<F32> v(gSavedSettings, "FSWeatherFlakeSize", 1.f);
    return v > 0.5f ? llmin((F32)v, 3.f) : 0.5f; // NaN takes the low end
}

F32 FSWeather::snowDensity() const
{
    static LLCachedControl<F32> v(gSavedSettings, "FSWeatherSnowDensity", 1.f);
    return v > 0.5f ? llmin((F32)v, 3.f) : 0.5f; // NaN takes the low end
}

bool FSWeather::wetGround() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherWetGround", true);
    return v;
}

bool FSWeather::puddles() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherPuddles", true);
    return v;
}

bool FSWeather::puddleTrails() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherPuddleTrails", true);
    return v;
}

bool FSWeather::splashes() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherSplashes", true);
    return v;
}

bool FSWeather::rainRings() const
{
    static LLCachedControl<bool> v(gSavedSettings, "FSWeatherRainRings", true);
    return v;
}
