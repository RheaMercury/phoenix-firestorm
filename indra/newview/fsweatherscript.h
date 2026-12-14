/**
 * @file fsweatherscript.h
 * @brief Weather: sims set the weather through a controller prim's hover text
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

#ifndef FS_WEATHERSCRIPT_H
#define FS_WEATHERSCRIPT_H

#include "llsingleton.h"
#include "lluuid.h"
#include "fsweathermath.h"

#include <map>
#include <set>
#include <string>

class LLViewerObject;

// Collects prims whose hover text starts with "weather:", asks the sim for unknown owners, picks the trusted
// controller in the agent's region and drives FSWeather's override and hold. Runtime only, nothing is saved.
class FSWeatherScript : public LLSingleton<FSWeatherScript>
{
    LLSINGLETON_EMPTY_CTOR(FSWeatherScript);

public:
    void onHoverText(LLViewerObject* obj, const std::string& text); // every hover-text set or clear ("" on clear)
    void onOwnerKnown(const LLUUID& object_id, const LLUUID& owner_id); // from processObjectPropertiesFamily
    void update(F32 dt);
    void onHoldLoadFailed(); // the shader load our hold asked for failed: release, and hold no more this session

private:
    struct Controller
    {
        std::string text;
        bool has_cmd = false; // a Valid command was seen; an Invalid one later keeps it
        fsweather::ScriptWeather cmd;
        LLUUID owner; // null until known
        LLUUID seen_owner; // the object's mOwnerID when last looked at: a change is a new owner, a stale one is not
        bool group_owned = false; // a change (a deed) asks for the owner again
        bool owner_pending = false; // a PropertiesFamily request is out; onOwnerKnown takes only answers to it
    };
    void choose();
    void apply(const fsweather::ScriptWeather& w);
    void release();

    std::map<LLUUID, Controller> mControllers;
    LLUUID mCurrent;
    fsweather::ScriptHold mHold;
    F32 mSinceChoice = 1.f; // the first update chooses at once
    bool mApplied = false; // our override and hold are set on FSWeather
    bool mHoldFailed = false; // the weather shaders failed to load for a hold: overrides only show with the user's weather on
    bool mScriptsOff = false; // FSWeatherLetScripts was off: turned on again, the prims in view are read anew
    fsweather::ScriptWeather mLastApplied;
    std::string mTrustedSetting;
    std::set<std::string> mTrusted;
};

#endif // FS_WEATHERSCRIPT_H
