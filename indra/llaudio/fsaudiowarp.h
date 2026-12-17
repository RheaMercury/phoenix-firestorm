/**
 * @file fsaudiowarp.h
 * @brief A warp over every sound the viewer plays: slowed, muffled and faded (the region restart black hole)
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

#ifndef FS_AUDIOWARP_H
#define FS_AUDIOWARP_H

#include "stdtypes.h"

#include <atomic>

// Set on the main thread (fsblackhole.cpp), read by the audio backend as it updates each playing source
// (llaudioengine_openal.cpp). While not engaged the backend does exactly what it did before.
namespace FSAudioWarp
{
    struct State
    {
        std::atomic<bool> engaged{ false };
        std::atomic<F32> pitch{ 1.f };      // every source's pitch, 1 as recorded
        std::atomic<F32> gain_hf{ 1.f };    // the low-pass's high-frequency gain, 1 none (OpenAL EFX)
        std::atomic<F32> gain{ 1.f };       // every source's gain, times its own
    };

    inline State& state()
    {
        static State s;
        return s;
    }

    // engaged with these values; neutral (1, 1, 1) and then disengage() once every source has had them
    inline void set(F32 pitch, F32 gain_hf, F32 gain)
    {
        State& s = state();
        s.pitch = pitch;
        s.gain_hf = gain_hf;
        s.gain = gain;
        s.engaged = true;
    }

    inline void disengage()
    {
        state().engaged = false;
    }

    // OpenAL (fsaudiowarp_openal.cpp), where the backend sets a source's gain: sets gain, and while engaged also the
    // warp's gain, pitch and low-pass (an EFX filter, when the device has EFX). Run where the source's other AL calls
    // run (the audio thread with FSPerfAudioThread).
    void applyOpenAL(unsigned int source, F32 gain);
}

#endif // FS_AUDIOWARP_H
