/**
 * @file fssnapshotnames.cpp
 * @brief The next free file name for a snapshot saved to disk, called from LLViewerWindow::saveImageLocal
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

#include "fssnapshotnames.h"

#include "lldir.h"
#include "llfile.h"
#include "llstring.h"

#include <filesystem>
#include <set>
#include <unordered_map>

namespace
{
    // the number to try first for each name (dir, base, stamp and extension): the one after the last saved
    std::unordered_map<std::string, S32> sNext;

    std::string snapshot_path(const std::string& prefix, S32 number, const std::string& extension)
    {
        return prefix + llformat("_%.3d", number) + extension;
    }

    bool exists(const std::string& path)
    {
        llstat stat_info;
        return LLFile::stat(path, &stat_info) != -1;
    }

    // The numbers already used in the folder: one listing, where checking each name took a disk access per name
    std::set<S32> used_numbers(const std::string& dir, const std::string& name_prefix, const std::string& extension)
    {
        std::set<S32> used;
        std::string prefix = name_prefix + "_";
        std::string ext = extension;
        LLStringUtil::toLower(prefix);
        LLStringUtil::toLower(ext);
        std::error_code ec;
#if LL_WINDOWS
        const std::filesystem::path folder(ll_convert_string_to_wide(dir));
#else
        const std::filesystem::path folder(dir);
#endif
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
#if LL_WINDOWS
            std::string name = ll_convert_wide_to_string(it->path().filename().wstring());
#else
            std::string name = it->path().filename().string();
#endif
            LLStringUtil::toLower(name);
            if (name.size() <= prefix.size() + ext.size() || name.compare(0, prefix.size(), prefix) != 0 ||
                name.compare(name.size() - ext.size(), ext.size(), ext) != 0)
            {
                continue;
            }
            const std::string digits = name.substr(prefix.size(), name.size() - prefix.size() - ext.size());
            if (digits.empty() || digits.size() > 9 || digits.find_first_not_of("0123456789") != std::string::npos)
            {
                continue;
            }
            used.insert(std::stoi(digits));
        }
        return used;
    }
}

std::string fs_next_snapshot_path(const std::string& dir, const std::string& base, const std::string& stamp,
                                  const std::string& extension)
{
    const std::string name_prefix = base + stamp;
    const std::string prefix = dir + gDirUtilp->getDirDelimiter() + name_prefix;
    const std::string key = prefix + "|" + extension;
    auto found = sNext.find(key);
    S32 number = found != sNext.end() ? found->second : 1;
    std::string path = snapshot_path(prefix, number, extension);
    if (exists(path))
    {
        // taken: the lowest free number from 1, as before, from one listing of the folder
        const std::set<S32> used = used_numbers(dir, name_prefix, extension);
        number = 1;
        for (S32 n : used)
        {
            if (n > number)
            {
                break;
            }
            if (n == number)
            {
                ++number;
            }
        }
        path = snapshot_path(prefix, number, extension);
        // a name the listing missed (written meanwhile, or not listed): carry on one at a time, as before
        while (exists(path))
        {
            path = snapshot_path(prefix, ++number, extension);
        }
    }
    sNext[key] = number + 1;
    return path;
}
