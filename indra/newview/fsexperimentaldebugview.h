/**
 * @file fsexperimentaldebugview.h
 * @brief Normal and debug views of Preferences > Experimental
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

#ifndef FS_EXPERIMENTALDEBUGVIEW_H
#define FS_EXPERIMENTALDEBUGVIEW_H

#include "llrect.h"

#include <string>
#include <unordered_set>
#include <vector>

class LLPanel;
class LLView;

// The Experimental tabs show the settings most people want: features, quality and the main
// performance switches. Settings for diagnosing problems and fine tuning (the panel's
// debug_view_settings string) only show with the Debug view checkbox on (FSExperimentalDebugView).
//
// The tabs are laid out with fixed positions, so hiding a row would leave a gap. Instead each
// settings page is split into rows by position; rows whose settings are all debug settings are
// hidden and the rows below move up. A section heading whose rows are all hidden goes too, and so
// does a line of text under a hidden setting. The original layout is kept, so turning the debug
// view on puts every row back where the XUI file has it.
class FSExperimentalDebugView
{
public:
    // Reads the layout. Call from the panel's postBuild, before anything adds views to the pages
    // (the cost marks follow their controls by themselves).
    void build(LLPanel* panel);

    // Lays the pages out again when the setting changed. Call from the panel's draw().
    void update();

private:
    struct Item
    {
        LLView* mView = nullptr;
        LLRect mRect;           // as in the XUI file
        bool mVisible = true;   // as in the XUI file
    };
    struct Row
    {
        S32 mTop = 0;           // from the page's top
        S32 mNextTop = 0;       // where the next row starts (the page's height for the last)
        std::vector<size_t> mItems;
        bool mBound = false;    // holds at least one setting
        bool mDebug = false;    // every setting it holds is a debug setting
        bool mHeading = false;  // a section heading
    };
    struct Page
    {
        LLView* mPanel = nullptr;
        LLRect mRect;
        std::vector<Item> mItems;
        std::vector<Row> mRows;
    };

    void readPage(LLView* page);
    void apply(bool debug_view);

    std::unordered_set<std::string> mDebugSettings;
    std::vector<Page> mPages;
    S32 mApplied = -1;
};

#endif // FS_EXPERIMENTALDEBUGVIEW_H
