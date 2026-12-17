/**
 * @file fsaudiowarp_openal.cpp
 * @brief The sound warp (fsaudiowarp.h) on OpenAL sources: pitch, gain and an EFX low-pass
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

#include "linden_common.h"

#include "fsaudiowarp.h"

#include "llmath.h"

#include "AL/al.h"
#include "AL/alc.h"
#include "AL/efx.h"

namespace
{
    // EFX entry points, looked up once on the thread that makes AL calls
    LPALGENFILTERS sGenFilters = nullptr;
    LPALISFILTER sIsFilter = nullptr;
    LPALFILTERI sFilteri = nullptr;
    LPALFILTERF sFilterf = nullptr;
    bool sLookedUp = false;
    ALuint sFilter = 0;
    // each source left warped, so it gets the neutral values once after the warp ends: a source is touched only while
    // the warp is engaged or still marked here
    constexpr U32 MAX_MARKED = 256;
    ALuint sMarked[MAX_MARKED];
    U32 sMarkedCount = 0;

    bool filter_ready()
    {
        if (!sLookedUp)
        {
            sLookedUp = true;
            ALCcontext* ctx = alcGetCurrentContext();
            ALCdevice* device = ctx ? alcGetContextsDevice(ctx) : nullptr;
            if (device && alcIsExtensionPresent(device, "ALC_EXT_EFX"))
            {
                sGenFilters = (LPALGENFILTERS)alGetProcAddress("alGenFilters");
                sIsFilter = (LPALISFILTER)alGetProcAddress("alIsFilter");
                sFilteri = (LPALFILTERI)alGetProcAddress("alFilteri");
                sFilterf = (LPALFILTERF)alGetProcAddress("alFilterf");
            }
        }
        if (!sGenFilters || !sIsFilter || !sFilteri || !sFilterf)
        {
            return false;
        }
        if (sFilter == 0 || !sIsFilter(sFilter)) // a reopened device has a new context
        {
            sFilter = 0;
            sGenFilters(1, &sFilter);
            if (alGetError() != AL_NO_ERROR || sFilter == 0)
            {
                sFilter = 0;
                sGenFilters = nullptr; // no EFX after all: pitch and gain only
                return false;
            }
            sFilteri(sFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
        }
        return true;
    }

    bool marked(ALuint source, bool remove)
    {
        for (U32 i = 0; i < sMarkedCount; ++i)
        {
            if (sMarked[i] == source)
            {
                if (remove)
                {
                    sMarked[i] = sMarked[--sMarkedCount];
                }
                return true;
            }
        }
        return false;
    }
}

void FSAudioWarp::applyOpenAL(unsigned int source, F32 gain)
{
    const State& s = state();
    if (!s.engaged)
    {
        if (sMarkedCount > 0 && marked(source, true))
        {
            alSourcef(source, AL_PITCH, 1.f);
            if (sFilter != 0)
            {
                alSourcei(source, AL_DIRECT_FILTER, AL_FILTER_NULL);
            }
        }
        alSourcef(source, AL_GAIN, gain); // as before
        return;
    }
    alSourcef(source, AL_GAIN, gain * llclamp((F32)s.gain, 0.f, 1.f));
    alSourcef(source, AL_PITCH, llclamp((F32)s.pitch, 0.1f, 4.f));
    const F32 hf = llclamp((F32)s.gain_hf, 0.f, 1.f);
    if (filter_ready())
    {
        sFilterf(sFilter, AL_LOWPASS_GAIN, 1.f);
        sFilterf(sFilter, AL_LOWPASS_GAINHF, hf);
        alSourcei(source, AL_DIRECT_FILTER, (ALint)sFilter); // the filter's values are copied when attached
    }
    if (!marked(source, false) && sMarkedCount < MAX_MARKED)
    {
        sMarked[sMarkedCount++] = source;
    }
}
