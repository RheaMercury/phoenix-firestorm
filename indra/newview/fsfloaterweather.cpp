/**
 * @file fsfloaterweather.cpp
 * @brief Small window for the local rain and snow weather settings
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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
 */

#include "llviewerprecompiledheaders.h"

#include "fsfloaterweather.h"

#include "fsweather.h"
#include "llbutton.h"
#include "llcheckboxctrl.h"
#include "llrender.h"
#include "llviewercontrol.h"
#include "llsliderctrl.h"

// Weather
FSFloaterWeather::FSFloaterWeather(const LLSD& key)
:   LLFloater(key)
{
}

bool FSFloaterWeather::postBuild()
{
    getChild<LLCheckBoxCtrl>("follow_region_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateCompass(); });

    // Dragging the lull above the gust (or the gust below the lull) pulls the other one along
    getChild<LLSliderCtrl>("wind_min_slider")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
    {
        F32 value = (F32)ctrl->getValue().asReal();
        if (value > gSavedSettings.getF32("FSWeatherWindMax"))
        {
            gSavedSettings.setF32("FSWeatherWindMax", value);
        }
    });
    getChild<LLSliderCtrl>("wind_max_slider")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
    {
        F32 value = (F32)ctrl->getValue().asReal();
        if (value < gSavedSettings.getF32("FSWeatherWindMin"))
        {
            gSavedSettings.setF32("FSWeatherWindMin", value);
        }
    });

    getChild<LLCheckBoxCtrl>("wet_ground_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updatePuddles(); });
    getChild<LLCheckBoxCtrl>("puddles_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updatePuddles(); });
    getChild<LLCheckBoxCtrl>("enabled_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateSnow(); });
    getChild<LLUICtrl>("precipitation_radio")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateSnow(); });

    getChild<LLCheckBoxCtrl>("thunder_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateSnow(); }); // Weather: thunder
    updateCompass();
    updatePuddles();
    getChild<LLCheckBoxCtrl>("lying_snow_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateTrails(); });
    getChild<LLCheckBoxCtrl>("deep_snow_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateTrails(); }); // Weather: deep snow range
    getChild<LLButton>("fill_snow_btn")->setCommitCallback([](LLUICtrl*, const LLSD&) { gSavedSettings.setBOOL("FSWeatherFillSnow", true); });
    getChild<LLCheckBoxCtrl>("weather_let_scripts_check")->setCommitCallback([this](LLUICtrl*, const LLSD&) { updateScripts(); });
    mSimText = getChildView("weather_sim_text");

    updateTrails();
    updateSnow();
    updateScripts();
    return true;
}

void FSFloaterWeather::onOpen(const LLSD& key)
{
    LLFloater::onOpen(key);
    updateCompass(); // the floater persists after closing; the setting may have changed meanwhile
    updatePuddles();
    updateTrails();
    updateSnow();
    updateScripts();
}

void FSFloaterWeather::draw()
{
    mSimText->setVisible(FSWeather::instance().hold());
    if (mGBufferNormHDR != LLRender::sGBufferNormHDR) // the pipeline was rebuilt with or without HDR normals
    {
        updateTrails();
    }
    LLFloater::draw();
}

void FSFloaterWeather::updateCompass()
{
    getChild<LLSliderCtrl>("wind_from_slider")->setEnabled(!gSavedSettings.getBOOL("FSWeatherWindFollowRegion"));
}

void FSFloaterWeather::updatePuddles()
{
    const bool wet = gSavedSettings.getBOOL("FSWeatherWetGround");
    getChild<LLCheckBoxCtrl>("puddles_check")->setEnabled(wet);
    getChild<LLCheckBoxCtrl>("puddle_trails_check")->setEnabled(wet && gSavedSettings.getBOOL("FSWeatherPuddles"));
}

void FSFloaterWeather::updateTrails()
{
    const bool lying = gSavedSettings.getBOOL("FSWeatherLyingSnow");
    getChild<LLCheckBoxCtrl>("snow_trails_check")->setEnabled(lying);
    getChild<LLButton>("fill_snow_btn")->setEnabled(lying);
    // Weather: deep snow range
    mGBufferNormHDR = LLRender::sGBufferNormHDR;
    const bool deep = lying && mGBufferNormHDR; // the layer needs the HDR G-buffer
    getChild<LLCheckBoxCtrl>("deep_snow_check")->setEnabled(deep);
    getChild<LLSliderCtrl>("deep_snow_range_slider")->setEnabled(deep && gSavedSettings.getBOOL("FSWeatherDeepSnow"));
}

void FSFloaterWeather::updateSnow()
{
    const bool snow = gSavedSettings.getBOOL("FSWeatherEnabled") && gSavedSettings.getU32("FSWeatherPrecipitation") == 1;
    getChild<LLSliderCtrl>("flake_size_slider")->setEnabled(snow);
    getChild<LLSliderCtrl>("snow_density_slider")->setEnabled(snow);
    getChild<LLCheckBoxCtrl>("weather_on_avatars_check")->setEnabled(gSavedSettings.getBOOL("FSWeatherEnabled")); // Weather: on avatars
    // Weather: thunder
    const bool on = gSavedSettings.getBOOL("FSWeatherEnabled");
    getChild<LLCheckBoxCtrl>("thunder_check")->setEnabled(on);
    getChild<LLSliderCtrl>("strikes_slider")->setEnabled(on && gSavedSettings.getBOOL("FSWeatherThunder"));
    getChild<LLCheckBoxCtrl>("sound_check")->setEnabled(on);
}

void FSFloaterWeather::updateScripts()
{
    getChild<LLUICtrl>("weather_trusted_edit")->setEnabled(gSavedSettings.getBOOL("FSWeatherLetScripts"));
}
