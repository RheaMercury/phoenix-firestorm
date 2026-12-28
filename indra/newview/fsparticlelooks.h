/**
 * @file fsparticlelooks.h
 * @brief Particle chains: which particle textures are drawn as a chain or a rope
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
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

#ifndef FS_PARTICLELOOKS_H
#define FS_PARTICLELOOKS_H

#include "llsd.h"
#include "lluuid.h"

#include <functional>
#include <map>
#include <string>

enum class FSParticleLook { NORMAL, CHAIN, HEX, ROPE };

struct FSParticleLookEntry
{
    FSParticleLook look = FSParticleLook::NORMAL;
    F32 thickness = 0.33f; // times the particle's width: a texture often has empty margins
};

// Two files of the same form (app_settings/fs_particle_looks.xml): the shipped list, and the user's own, which wins.
class FSParticleLooks
{
public:
    void load(const std::string& shipped_file, const std::string& user_file);
    FSParticleLookEntry find(const LLUUID& texture) const;
    // Takes effect at once and keeps the texture's known thickness. False: not saved (the file cannot be read, and is left
    // as it is, or cannot be written).
    bool choose(const LLUUID& texture, FSParticleLook look);
    // The same for the thickness: times `factor`, within the limits.
    bool resize(const LLUUID& texture, F32 factor);

    // Saves then go through it (the disk thread, one after the other); the result is only in the log. When it returns
    // false, or there is none, the choice is saved at once.
    typedef std::function<bool(std::function<void()>)> post_t;
    void setPost(const post_t& post) { mPost = post; }

private:
    bool keep(const LLUUID& texture, const FSParticleLookEntry& entry);
    static bool save(const std::string& user_file, const LLUUID& texture, const FSParticleLookEntry& entry);

    typedef std::map<LLUUID, FSParticleLookEntry> entries_t;

    entries_t mShipped;
    entries_t mUser;
    std::string mUserFile;
    post_t mPost;
};

#endif // FS_PARTICLELOOKS_H
