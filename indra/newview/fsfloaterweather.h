/**
 * @file fsfloaterweather.h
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

#ifndef FS_FLOATERWEATHER_H
#define FS_FLOATERWEATHER_H

#include "llfloater.h"

// Weather. The controls are bound to the FSWeather* settings in the XUI; this only greys the
// compass while following the region wind and keeps the lull at or below the gust.
class FSFloaterWeather : public LLFloater
{
public:
    FSFloaterWeather(const LLSD& key);

    bool postBuild() override;
    void onOpen(const LLSD& key) override;
    void draw() override; // follows the HDR G-buffer (the deep snow controls) and a sim's hold while open

private:
    void updateCompass();
    void updatePuddles(); // Puddles only make sense while Wet ground is on
    void updateSnow(); // Flake size and snow density only while snow is showing
    void updateTrails(); // Footprints and deep snow only make sense while Lying snow is on
    void updateScripts(); // The trusted names only while sims may set the weather
    bool mGBufferNormHDR = false; // LLRender::sGBufferNormHDR as updateTrails last saw it
    LLView* mSimText = nullptr; // "The sim sets the weather", shown while a sim holds
};

#endif // FS_FLOATERWEATHER_H
