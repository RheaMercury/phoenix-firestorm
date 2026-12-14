/**
 * @file fsweather.h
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

#ifndef FS_WEATHER_H
#define FS_WEATHER_H

#include "llsd.h"
#include "llsingleton.h"
#include "fsweathermath.h"

// Holds the weather settings and the smoothed wind for the rain/snow draw pass.
class FSWeather : public LLSingleton<FSWeather>
{
    LLSINGLETON_EMPTY_CTOR(FSWeather);

public:
    void update(F32 dt);

    // Showing, deferred rendering on, and not drawing a cube snapshot.
    bool active() const;
    // The weather shaders and code paths are present: the user's weather on, kept ready, or a sim holding them.
    // Cached; refreshLoaded() recomputes it, and a change needs a shader reload.
    bool loaded() const { return mLoaded; }
    // The weather is on screen: the user's weather on, or while a sim holds, the sim's weather unless it says off.
    bool showing() const;
    // A sim holds the weather loaded and showing its override (runtime only, never saved); reloads the shaders when
    // loaded changes.
    void setHold(bool hold);
    bool hold() const { return mHold; }
    // Recomputes loaded from the settings and the hold; true when it changed (the caller reloads the shaders).
    bool refreshLoaded();
    // Thunder on and its strikes (0..1): the override's when it has them, else the settings.
    bool thunder() const;
    F32 thunderStrikes() const;
    bool snow() const { return mSnow; }
    F32 amount() const { return mAmount; }
    U32 quality() const;
    const fsweather::WindState& wind() const { return mWind; }

    // Weather: wet ground and puddles (0..1), and the toggles that consumers read
    F32 wetLevel() const { return mGround.wet; }
    F32 puddleLevel() const { return mGround.puddle; }
    bool groundActive() const;
    bool wetGround() const;
    bool puddles() const;
    bool puddleTrails() const; // Weather: ripples where avatars step in puddles
    bool splashes() const;
    bool rainRings() const;
    // The ground pattern's offset (fs_rain_offset): agent space's global origin wrapped at 768 m, where the puddle
    // and snow noise repeat; add it to agent xy
    LLVector2 rainOffset() const;
    // Weather: lying snow (general level 0..1)
    F32 snowLevel() const { return mSnowLevel; }
    bool snowLying() const;
    bool lyingSnow() const;
    bool snowTrails() const; // Weather: snow trails
    bool deepSnow() const; // Weather: deep snow
    F32 deepSnowRange() const; // Weather: deep snow, metres, 5-35
    bool onAvatars() const; // Weather: avatars gather snow and get wet
    // Weather: snowflake size and count, times the defaults (0.5..3)
    F32 flakeSize() const;
    F32 snowDensity() const;

    // Script-triggered weather: keys precipitation ("rain"/"snow"), amount, wind_min, wind_max, wind_from,
    // off (bool: the sim says off, nothing shows), thunder (bool), strikes (0..1).
    // Missing keys fall back to the settings. A "wind_from" key also turns off following the region wind.
    // An override shows weather only while a sim holds (setHold) or the user's weather is on.
    void setOverride(const LLSD& state);
    void clearOverride();

private:
    fsweather::WindState mWind;
    F32 mTargetHeading = 0.f;
    bool mSnow = false;
    F32 mAmount = 0.f;
    fsweather::GroundState mGround; // Weather: ground wetness
    F32 mSnowLevel = 0.f; // Weather: lying snow
    LLSD mOverride;
    bool mOverrideOff = false; // mOverride["off"]
    U32 mLastFrame = 0; // gFrameCount of the last wind step
    bool mWantsShelter = false; // holds a FSShelterMap::want
    bool mHold = false; // a sim holds the weather
    bool mLoaded = false; // see loaded()
};

#endif // FS_WEATHER_H
