/**
 * @file fsparticlelooks.cpp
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

#include "llviewerprecompiledheaders.h"

#include "fsparticlelooks.h"

#include "llfile.h"
#include "llsdserialize.h"

#include <cmath>

namespace
{
    constexpr F32 MIN_THICKNESS = 0.1f;
    constexpr F32 MAX_THICKNESS = 4.f;

    const char* lookName(FSParticleLook look)
    {
        return look == FSParticleLook::CHAIN ? "chain" : look == FSParticleLook::HEX ? "hex" : look == FSParticleLook::ROPE ? "rope" : "normal";
    }

    bool parseEntry(const std::string& id, const LLSD& data, FSParticleLookEntry& entry)
    {
        if (!LLUUID::validate(id) || LLUUID(id).isNull())
        {
            return false;
        }
        const std::string look = data["look"].asString();
        bool known = false;
        for (FSParticleLook l : { FSParticleLook::NORMAL, FSParticleLook::CHAIN, FSParticleLook::HEX, FSParticleLook::ROPE })
        {
            if (look == lookName(l))
            {
                entry.look = l;
                known = true;
            }
        }
        if (!known)
        {
            return false;
        }
        if (data.has("thickness"))
        {
            entry.thickness = (F32)data["thickness"].asReal(); // 0 for text that is no number
        }
        return std::isfinite(entry.thickness) && entry.thickness >= MIN_THICKNESS && entry.thickness <= MAX_THICKNESS;
    }

    // False: there is a file and it cannot be read
    bool readFile(const std::string& file, LLSD& data, std::map<LLUUID, FSParticleLookEntry>& entries)
    {
        entries.clear();
        data = LLSD::emptyMap();
        if (!LLFile::isfile(file))
        {
            return true;
        }
        llifstream in(file.c_str(), std::ios::binary);
        LLSD read;
        if (!in.is_open() || LLSDSerialize::fromXMLDocument(read, in, false) == LLSDParser::PARSE_FAILURE || !read.isMap())
        {
            return false;
        }
        data = read;
        for (LLSD::map_const_iterator it = data.beginMap(); it != data.endMap(); ++it)
        {
            FSParticleLookEntry entry;
            if (parseEntry(it->first, it->second, entry))
            {
                entries[LLUUID(it->first)] = entry;
            }
            else
            {
                LL_WARNS("FSParticleChains") << "Skipped the entry " << it->first << " in " << file << LL_ENDL;
            }
        }
        return true;
    }
}

void FSParticleLooks::load(const std::string& shipped_file, const std::string& user_file)
{
    LLSD shipped;
    if (!readFile(shipped_file, shipped, mShipped))
    {
        LL_WARNS("FSParticleChains") << "Cannot read " << shipped_file << LL_ENDL;
    }
    mUserFile = user_file;
    LLSD user;
    if (!readFile(mUserFile, user, mUser))
    {
        LL_WARNS("FSParticleChains") << "Cannot read " << mUserFile << ": it is left as it is, and new choices are not saved" << LL_ENDL;
    }
}

FSParticleLookEntry FSParticleLooks::find(const LLUUID& texture) const
{
    for (const entries_t* entries : { &mUser, &mShipped })
    {
        const auto it = entries->find(texture);
        if (it != entries->end())
        {
            return it->second;
        }
    }
    return FSParticleLookEntry();
}

bool FSParticleLooks::choose(const LLUUID& texture, FSParticleLook look)
{
    FSParticleLookEntry entry = find(texture);
    entry.look = look;
    return keep(texture, entry);
}

bool FSParticleLooks::resize(const LLUUID& texture, F32 factor)
{
    FSParticleLookEntry entry = find(texture);
    entry.thickness = llclamp(entry.thickness * factor, MIN_THICKNESS, MAX_THICKNESS);
    return keep(texture, entry);
}

bool FSParticleLooks::keep(const LLUUID& texture, const FSParticleLookEntry& entry)
{
    if (texture.isNull())
    {
        return false;
    }
    mUser[texture] = entry;
    if (mPost && mPost([file = mUserFile, texture, entry]() { save(file, texture, entry); }))
    {
        return true;
    }
    return save(mUserFile, texture, entry);
}

bool FSParticleLooks::save(const std::string& user_file, const LLUUID& texture, const FSParticleLookEntry& entry)
{
    // Added to the file as it is now: another viewer, or the user, may have changed it since it was loaded
    LLSD file;
    entries_t entries;
    if (!readFile(user_file, file, entries))
    {
        LL_WARNS("FSParticleChains") << "Cannot read " << user_file << ": the choice is not saved" << LL_ENDL;
        return false;
    }
    LLSD data;
    data["look"] = lookName(entry.look);
    data["thickness"] = entry.thickness;
    file[texture.asString()] = data;

    // Written beside it and moved over it: a crash halfway never leaves half a file
    const std::string part = user_file + ".tmp";
    llofstream out(part.c_str(), std::ios::binary | std::ios::trunc);
    if (out.is_open())
    {
        LLSDSerialize::toPrettyXML(file, out);
        out.close();
        if (out.good() && LLFile::rename(part, user_file) == 0)
        {
            return true;
        }
    }
    LL_WARNS("FSParticleChains") << "Cannot write " << user_file << LL_ENDL;
    return false;
}
