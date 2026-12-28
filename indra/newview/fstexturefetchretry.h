/**
 * @file fstexturefetchretry.h
 * @brief Back-off for texture fetches that finish without data.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#ifndef FS_TEXTUREFETCHRETRY_H
#define FS_TEXTUREFETCHRETRY_H

// One per LLViewerFetchedTexture. A fetch that finishes without data asks again after
// 1, 2 and then 4 seconds; a fourth failure in a row means the caller gives up as it used
// to do at the first one (holds the texture at its level, or marks it missing).
// Good data and Refresh Textures clear it.
class FSTextureFetchRetry
{
public:
    static constexpr int ATTEMPTS = 3;

    // A fetch finished without data at time now (seconds, the texture clock).
    // Returns true when another attempt is scheduled, false when they are used up.
    bool failed(float now)
    {
        if (mAttempts >= ATTEMPTS)
        {
            return false;
        }
        static constexpr float delays[ATTEMPTS] = { 1.f, 2.f, 4.f };
        mNotBefore = now + delays[mAttempts++];
        return true;
    }

    // False while a scheduled attempt is still waiting for its time.
    bool ready(float now) const { return now >= mNotBefore; }

    void clear()
    {
        mAttempts = 0;
        mNotBefore = 0.f;
    }

    int attempts() const { return mAttempts; }
    float notBefore() const { return mNotBefore; }

private:
    int mAttempts = 0;
    float mNotBefore = 0.f;
};

#endif // FS_TEXTUREFETCHRETRY_H
