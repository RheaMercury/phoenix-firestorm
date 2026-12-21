/**
 * @file fsgpubandwidth.cpp
 * @brief Keeps the GPU class steady when the start up memory bandwidth benchmark reads low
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
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "fsgpubandwidth.h"

#include "llgl.h"
#include "llviewercontrol.h"

// The benchmark times a few texture draws right at start up, while the GPU may still be at idle clocks or busy
// with another program: the same card has measured anywhere from 40 to 290 GB/s. A low reading puts the GPU in a
// lower class, which caps graphics settings for the whole session. The best reading is kept per GPU (the renderer
// string), and a reading under half of it counts as that best one.
F32 fsSteadyGPUBandwidth(F32 measured)
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSPerfSteadyGPUClass", true);
    if (!enabled || measured <= 0.f)
    {
        return measured;
    }
    // the benchmark runs before this session's renderer string is read: the last session's names the card
    std::string gpu = gGLManager.getRawGLString();
    if (gpu.empty())
    {
        gpu = gSavedSettings.getString("LastGPUString");
    }
    const std::string kept_gpu = gSavedSettings.getString("FSGPUBandwidthGPU");
    const F32 kept = kept_gpu == gpu ? gSavedSettings.getF32("FSGPUBandwidthBest") : 0.f;
    if (measured >= kept)
    {
        gSavedSettings.setString("FSGPUBandwidthGPU", gpu);
        gSavedSettings.setF32("FSGPUBandwidthBest", measured);
        return measured;
    }
    if (measured < kept * 0.5f)
    {
        LL_INFOS("RenderInit") << "GPU benchmark read " << measured << " GB/sec, under half of this GPU's best of " << kept
                               << "; using the best (FSPerfSteadyGPUClass)" << LL_ENDL;
        return kept;
    }
    return measured;
}
