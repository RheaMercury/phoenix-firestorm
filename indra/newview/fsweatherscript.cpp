/**
 * @file fsweatherscript.cpp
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

#include "llviewerprecompiledheaders.h"

#include "fsweatherscript.h"

#include "fsweather.h"
#include "llagent.h"
#include "llavatarnamecache.h"
#include "llparcel.h"
#include "llviewercontrol.h"
#include "llviewerobject.h"
#include "llviewerobjectlist.h"
#include "llviewerparcelmgr.h"
#include "llviewerregion.h"
#include "message.h"

using namespace fsweather;

namespace
{
    // Asked once per text or deed; an answer that never comes leaves the prim untrusted until either changes.
    void requestOwner(LLViewerObject* obj)
    {
        LLViewerRegion* region = obj->getRegion();
        if (!region || !gMessageSystem)
        {
            return;
        }
        gMessageSystem->newMessageFast(_PREHASH_RequestObjectPropertiesFamily);
        gMessageSystem->nextBlockFast(_PREHASH_AgentData);
        gMessageSystem->addUUIDFast(_PREHASH_AgentID, gAgentID);
        gMessageSystem->addUUIDFast(_PREHASH_SessionID, gAgentSessionID);
        gMessageSystem->nextBlockFast(_PREHASH_ObjectData);
        gMessageSystem->addU32Fast(_PREHASH_RequestFlags, 0);
        gMessageSystem->addUUIDFast(_PREHASH_ObjectID, obj->getID());
        gMessageSystem->sendReliable(region->getHost());
    }
}

void FSWeatherScript::onHoverText(LLViewerObject* obj, const std::string& text)
{
    static LLCachedControl<bool> let_scripts(gSavedSettings, "FSWeatherLetScripts", true);
    if (!obj || !let_scripts)
    {
        return;
    }
    const LLUUID& id = obj->getID();
    ScriptWeather w;
    const CommandParse parse = parseWeatherCommand(text, w);
    if (parse == CommandParse::NotController)
    {
        mControllers.erase(id);
        return;
    }
    auto [entry, is_new] = mControllers.try_emplace(id);
    Controller& c = entry->second;
    if (c.text == text && !c.text.empty())
    {
        return; // the same text again: nothing changed, no new owner request (choose() follows mOwnerID and deeds)
    }
    c.text = text;
    if (parse == CommandParse::Valid)
    {
        c.cmd = w;
        c.has_cmd = true;
    }
    if (is_new)
    {
        // mOwnerID may be stale (full updates never write it): only a start; choose() follows owner changes and deeds
        c.owner = obj->mOwnerID;
        c.seen_owner = obj->mOwnerID;
        c.group_owned = obj->flagObjectGroupOwned();
    }
    if (c.owner.isNull()) // asked again per text: an earlier answer may have been lost
    {
        c.owner_pending = true;
        requestOwner(obj);
    }
}

void FSWeatherScript::onHoldLoadFailed()
{
    LL_WARNS("FSWeather") << "FSWeatherScript: the weather shaders failed to load for a sim's weather; sims no longer hold it this session" << LL_ENDL;
    mHoldFailed = true;
    release();
}

void FSWeatherScript::onOwnerKnown(const LLUUID& object_id, const LLUUID& owner_id)
{
    auto it = mControllers.find(object_id);
    // only answers to our own requests: others (build floater, anti-spam) may be for an older owner
    if (it != mControllers.end() && it->second.owner_pending && owner_id.notNull())
    {
        it->second.owner_pending = false;
        it->second.owner = owner_id;
        LL_INFOS("FSWeather") << "FSWeatherScript: owner of controller " << object_id << " is " << owner_id << LL_ENDL;
    }
}

void FSWeatherScript::choose()
{
    static LLCachedControl<std::string> trusted_setting(gSavedSettings, "FSWeatherTrustedOwners", "");
    if (mTrustedSetting != trusted_setting())
    {
        mTrustedSetting = trusted_setting();
        mTrusted = parseTrustedNames(mTrustedSetting);
    }

    LLViewerRegion* region = gAgent.getRegion();
    LLParcel* parcel = LLViewerParcelMgr::getInstance()->getAgentParcel();
    const LLUUID parcel_owner = parcel ? parcel->getOwnerID() : LLUUID::null;
    const LLUUID region_owner = region ? region->getOwner() : LLUUID::null;
    const LLVector3 agent_pos = gAgent.getPositionAgent();

    std::vector<ControllerCandidate> list;
    for (auto it = mControllers.begin(); it != mControllers.end();)
    {
        LLViewerObject* obj = gObjectList.findObject(it->first);
        if (!obj || obj->isDead())
        {
            it = mControllers.erase(it);
            continue;
        }
        Controller& c = it->second;
        const bool group_owned = obj->flagObjectGroupOwned();
        if (obj->mOwnerID != c.seen_owner)
        {
            // compressed and cached object updates carry the owner, a new one after a deed or sale
            c.seen_owner = obj->mOwnerID;
            if (c.seen_owner.notNull())
            {
                c.owner = c.seen_owner;
            }
        }
        else if (group_owned != c.group_owned)
        {
            // full object updates leave mOwnerID as it was: a deed shows as the group-owned flag, so ask again
            c.owner.setNull();
            c.owner_pending = true;
            requestOwner(obj);
        }
        c.group_owned = group_owned;
        if (c.has_cmd && c.owner.notNull() && region && obj->getRegion() == region)
        {
            int rank = controllerRank(c.owner, parcel_owner, region_owner, false);
            if (rank == 0 && !mTrusted.empty())
            {
                // Not cached yet: get() queues the lookup, and the next choice a second later sees the answer.
                LLAvatarName name;
                rank = controllerRank(c.owner, parcel_owner, region_owner,
                                      LLAvatarNameCache::get(c.owner, &name) &&
                                          mTrusted.count(normalizeUsername(name.getUserName())) > 0);
            }
            list.push_back({ it->first, rank, dist_vec(obj->getPositionAgent(), agent_pos) });
        }
        ++it;
    }
    const LLUUID chosen = chooseController(list, mCurrent);
    if (chosen != mCurrent)
    {
        LL_INFOS("FSWeather") << "FSWeatherScript: controller " << chosen << " (was " << mCurrent << ")" << LL_ENDL;
        mCurrent = chosen;
    }
}

void FSWeatherScript::apply(const ScriptWeather& w)
{
    LLSD s;
    if (w.kind == ScriptWeather::OFF)
    {
        s["off"] = true; // the shaders stay loaded, nothing shows
    }
    else
    {
        s["precipitation"] = w.kind == ScriptWeather::SNOW ? "snow" : "rain";
        s["amount"] = w.amount;
    }
    if (w.has_wind)
    {
        s["wind_min"] = w.wind_min;
        s["wind_max"] = w.wind_max;
    }
    if (w.has_from)
    {
        s["wind_from"] = w.from;
    }
    s["thunder"] = w.thunder > 0; // no thunder word: none, not the user's
    if (w.thunder > 0)
    {
        s["strikes"] = thunderStrikes(w.thunder);
    }
    FSWeather& weather = FSWeather::instance();
    LL_INFOS("FSWeather") << "FSWeatherScript: applying " << s << LL_ENDL;
    weather.setOverride(s);
    if (!weather.hold() && !mHoldFailed)
    {
        weather.setHold(true);
    }
    mLastApplied = w;
    mApplied = true;
    mHold.since_apply = 0.f;
}

void FSWeatherScript::release()
{
    if (mApplied)
    {
        LL_INFOS("FSWeather") << "FSWeatherScript: released" << LL_ENDL;
        FSWeather::instance().clearOverride();
        FSWeather::instance().setHold(false);
        mApplied = false;
    }
    mHold = ScriptHold();
    mCurrent.setNull();
}

void FSWeatherScript::update(F32 dt)
{
    static LLCachedControl<bool> let_scripts(gSavedSettings, "FSWeatherLetScripts", true);
    if (!let_scripts)
    {
        release();
        mControllers.clear(); // onHoverText collects nothing while off: no stale entries
        mScriptsOff = true;
        return;
    }
    if (mScriptsOff)
    {
        // on again: the hover texts already in view will not be sent again
        mScriptsOff = false;
        for (S32 i = 0; i < gObjectList.getNumObjects(); ++i)
        {
            LLViewerObject* obj = gObjectList.getObject(i);
            if (obj && !obj->isDead() && !obj->mHudText.empty())
            {
                onHoverText(obj, obj->mHudText);
            }
        }
    }

    // Crossing or teleporting, the agent parcel is the old region's until the new one's ParcelProperties:
    // no choice until then, and the current controller counts as lost (its grace applies)
    LLViewerRegion* agent_region = gAgent.getRegion();
    if (!agent_region || LLViewerParcelMgr::getInstance()->getAgentParcelRegionHandle() != agent_region->getHandle())
    {
        mCurrent.setNull();
        mSinceChoice = 1.f; // choose as soon as it has come
    }
    else
    {
        mSinceChoice += dt;
        if (mSinceChoice >= 1.f)
        {
            mSinceChoice = 0.f;
            choose();
        }
    }

    auto it = mCurrent.notNull() ? mControllers.find(mCurrent) : mControllers.end();
    const bool found = it != mControllers.end() && it->second.has_cmd; // its text was removed: lost at once
    if (advanceScriptHold(mHold, dt, found))
    {
        // Lost but in grace: the last state stays. Otherwise the newest command, at most every 0.5 s.
        if (found && (!mApplied || !(it->second.cmd == mLastApplied)) && scriptApplyDue(mHold))
        {
            apply(it->second.cmd);
        }
    }
    else if (mApplied)
    {
        release();
    }
}
