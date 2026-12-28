/**
 * @file fssnapshotnames.cpp
 * @brief Saving a snapshot to disk without holding up the viewer, called from LLViewerWindow::saveImageLocal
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

#include "llviewerprecompiledheaders.h"

#include "fssnapshotnames.h"

#include "fscommon.h"
#include "fsyspath.h"
#include "lldate.h"
#include "lldir.h"
#include "llfile.h"
#include "llimage.h"
#include "llnotificationsutil.h"
#include "llresmgr.h"
#include "llstring.h"
#include "lltrans.h"
#include "llviewercontrol.h"
#include "threadpool.h"
#include "workqueue.h"

#include <algorithm>
#include <filesystem>
#include <list>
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

namespace
{
    enum class SaveResult { SAVED, NO_FOLDER, NO_SPACE, FAILED };

    // A save under way. Main thread only: the callbacks hold UI objects, so the save thread never sees them.
    struct PendingSave
    {
        U32 mID;
        LLPointer<LLImageFormatted> mImage;
        LLViewerWindow::snapshot_saved_signal_t::slot_type mSuccess;
        LLViewerWindow::snapshot_saved_signal_t::slot_type mFailure;
    };
    std::list<PendingSave> sPending;
    U32 sNextID = 0;

    // A callback whose window has closed since, or that was the default temporary signal, has expired: calling it throws
    void call_back(const LLViewerWindow::snapshot_saved_signal_t::slot_type& callback)
    {
        if (!callback.expired())
        {
            callback();
        }
    }

    // Main thread, once the save has ended: what LLViewerWindow::saveImageLocal does after its own
    void finish_save(U32 id, SaveResult result, const std::string& dir, const std::string& path, U64 free_bytes)
    {
        auto found = std::find_if(sPending.begin(), sPending.end(), [id](const PendingSave& save) { return save.mID == id; });
        if (found == sPending.end())
        {
            return;
        }
        const PendingSave save = *found;
        sPending.erase(found);
        if (!gViewerWindow)
        {
            return;
        }

        LLSD args;
        switch (result)
        {
            case SaveResult::SAVED:
                gViewerWindow->playSnapshotAnimAndSound();
                if (gSavedSettings.getBOOL("FSLogSnapshotsToLocal"))
                {
                    LLStringUtil::format_map_t chatlog_args;
                    chatlog_args["FILENAME"] = path;
                    FSCommon::report_to_nearby_chat(LLTrans::getString("SnapshotSavedToDisk", chatlog_args));
                }
                call_back(save.mSuccess);
                return;
            case SaveResult::NO_FOLDER:
                args["PATH"] = dir;
                LLNotificationsUtil::add("SnapshotToLocalDirNotExist", args);
                gViewerWindow->resetSnapshotLoc();
                break;
            case SaveResult::NO_SPACE:
            {
                std::string need_kb;
                std::string free_kb;
                LLResMgr::getInstance()->getIntegerString(need_kb, save.mImage->getDataSize() >> 10);
                LLResMgr::getInstance()->getIntegerString(free_kb, (S32)(free_bytes >> 10));
                args["PATH"] = dir;
                args["NEED_MEMORY"] = need_kb;
                args["FREE_MEMORY"] = free_kb;
                LLNotificationsUtil::add("SnapshotToComputerFailed", args);
                break;
            }
            case SaveResult::FAILED:
                LL_WARNS("Snapshot") << "Could not write " << path << LL_ENDL;
                break;
        }
        call_back(save.mFailure);
    }
}

bool fs_save_snapshot(LLImageFormatted* image, const LLViewerWindow::snapshot_saved_signal_t::slot_type& success_cb,
                      const LLViewerWindow::snapshot_saved_signal_t::slot_type& failure_cb)
{
    const std::string dir = LLViewerWindow::getLastSnapshotDir();
    if (!image || dir.empty())
    {
        return false;
    }

    // One thread, so saves keep their order and two never pick the same name. Not the "General" pool, which can be a
    // single thread, nor the cache's disk thread: a slow save would hold up their work. It closes with the viewer,
    // after finishing what it was given.
    static LL::ThreadPool* sPool = nullptr;
    if (!sPool)
    {
        sPool = new LL::ThreadPool("FSSnapshotSave", 1);
        sPool->start();
    }

    const std::string base = gSavedPerAccountSettings.getString("SnapshotBaseName");
    const std::string stamp = gSavedSettings.getBOOL("FSSnapshotLocalNamesWithTimestamps")
                                  ? LLDate::now().toLocalDateString("_%Y-%m-%d_%H%M%S") : std::string();
    const std::string extension = "." + image->getExtension();
    const U32 id = ++sNextID;
    LLPointer<LLImageFormatted> formatted = image;
    sPending.push_back(PendingSave{ id, formatted, success_cb, failure_cb });

    const bool posted = sPool->getQueue().post([id, formatted, dir, base, stamp, extension]() // on the save thread
    {
        SaveResult result = SaveResult::NO_FOLDER;
        std::string path;
        U64 free_bytes = 0;
        std::error_code ec;
        const std::filesystem::path folder = fsyspath(dir);
        if (std::filesystem::is_directory(folder, ec) && !ec)
        {
            const std::filesystem::space_info space = std::filesystem::space(folder, ec);
            if (!ec)
            {
                free_bytes = (U64)space.free;
                if (free_bytes < (U64)formatted->getDataSize())
                {
                    result = SaveResult::NO_SPACE;
                }
                else
                {
                    path = fs_next_snapshot_path(dir, base, stamp, extension);
                    LL_INFOS("Snapshot") << "Saving snapshot to " << path << LL_ENDL;
                    LLPointer<LLImageFormatted> target = formatted; // the capture is const
                    result = target->save(path) ? SaveResult::SAVED : SaveResult::FAILED;
                }
            }
        }
        LL::WorkQueue::postToMainLoop([id, result, dir, path, free_bytes]()
        {
            finish_save(id, result, dir, path, free_bytes);
        });
    });
    if (!posted)
    {
        sPending.pop_back();
    }
    return posted;
}
