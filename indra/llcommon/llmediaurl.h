/**
 * @file llmediaurl.h
 * @brief Which addresses media and music may be opened from
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2026, Linden Research, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#ifndef LL_LLMEDIAURL_H
#define LL_LLMEDIAURL_H

#include "lluri.h"

#include <string>

namespace LLMediaURL
{
    // The address as a browser reads it: no control characters, no blanks around it
    inline std::string clean(const std::string& url)
    {
        std::string out;
        for (char c : url)
        {
            if ((unsigned char)c >= 0x20 && c != 0x7f)
            {
                out += c;
            }
        }
        const std::string::size_type first = out.find_first_not_of(' ');
        if (first == std::string::npos)
        {
            return std::string();
        }
        return out.substr(first, out.find_last_not_of(' ') - first + 1);
    }

    // Lower case scheme, or empty when there is none ("example.com/page", "example.com:8080/page")
    inline std::string scheme(const std::string& url)
    {
        const std::string s = clean(url);
        const std::string::size_type colon = s.find_first_of(":/\\?#");
        if (colon == std::string::npos || s[colon] != ':')
        {
            return std::string();
        }
        const std::string::size_type port_end = s.find_first_not_of("0123456789", colon + 1);
        if (port_end != colon + 1 && colon + 1 < s.size() &&
            (port_end == std::string::npos || s[port_end] == '/' || s[port_end] == '?' || s[port_end] == '#'))
        {
            return std::string(); // host:port
        }
        std::string out = s.substr(0, colon);
        for (char& c : out)
        {
            if (c >= 'A' && c <= 'Z')
            {
                c += 'a' - 'A';
            }
        }
        return out;
    }

    // A file on another computer: file://host/share, //host/share, \\host\share and their other spellings
    inline bool isRemoteFile(const std::string& url)
    {
        const std::string url_scheme = scheme(url);
        const bool is_file = url_scheme == "file";
        std::string s = clean(url);
        if (is_file)
        {
            s.erase(0, s.find(':') + 1);
        }
        else if (!url_scheme.empty())
        {
            return false;
        }
        for (int i = 0; i < 3 && s.find('%') != std::string::npos; ++i)
        {
            s = clean(LLURI::unescape(s));
        }
        for (char& c : s)
        {
            if (c == '\\')
            {
                c = '/';
            }
        }
        if (is_file)
        {
            if (s.compare(0, 12, "//localhost/") == 0)
            {
                s.erase(0, 11);
            }
            else if (s.compare(0, 3, "///") == 0)
            {
                s.erase(0, 2);
            }
        }
        return s.compare(0, 2, "//") == 0 || s.compare(0, 2, "/?") == 0;
    }

    // Media shown on objects, HUDs and land. Others choose these addresses, so web addresses only,
    // and what a page can carry in itself.
    inline bool isAllowedInWorld(const std::string& url)
    {
        const std::string s = scheme(url);
        if (s.empty())
        {
            // LibVLC also takes access/demux://
            const std::string address = clean(url);
            return address.substr(0, address.find_first_of("?#")).find("://") == std::string::npos && !isRemoteFile(url);
        }
        return s == "http" || s == "https" || s == "rtsp" || s == "data" || s == "about";
    }

    // Parcel music
    inline bool isAllowedStream(const std::string& url)
    {
        const std::string s = scheme(url);
        return s == "http" || s == "https" || s == "rtsp" || s == "mms";
    }
}

#endif // LL_LLMEDIAURL_H
