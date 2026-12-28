/**
 * @file fsexperimentaldebugview.cpp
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

#include "llviewerprecompiledheaders.h"

#include "fsexperimentaldebugview.h"

#include "llcontrol.h"
#include "llpanel.h"
#include "llscrollcontainer.h"
#include "lluictrl.h"
#include "llview.h"
#include "llviewercontrol.h"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <list>

namespace
{
    // Controls whose tops are this close belong to one row (a label sits a few pixels off its
    // spinner); rows are 26 to 28 pixels apart
    constexpr S32 ROW_TOLERANCE = 6;

    // The settings a view and the views inside it are bound to
    void collectSettings(LLView* view, std::vector<std::string>& names)
    {
        if (LLUICtrl* ctrl = dynamic_cast<LLUICtrl*>(view))
        {
            if (LLControlVariable* control = ctrl->getControlVariable())
            {
                names.push_back(control->getName());
            }
        }
        for (LLView* child : *view->getChildList())
        {
            collectSettings(child, names);
        }
    }

    bool isHeading(const LLView* view)
    {
        // Each section starts with a bold heading ("..._heading") and its "Reset to default" button
        // ("reset_...")
        const std::string& name = view->getName();
        return name.rfind("reset_", 0) == 0 || name.find("_heading") != std::string::npos;
    }
}

void FSExperimentalDebugView::build(LLPanel* panel)
{
    if (panel->hasString("debug_view_settings"))
    {
        std::vector<std::string> names;
        std::string list = panel->getString("debug_view_settings");
        boost::split(names, list, boost::is_any_of(", \n\t"), boost::token_compress_on);
        for (const std::string& name : names)
        {
            if (!name.empty())
            {
                mDebugSettings.insert(name);
            }
        }
    }

    // Every settings page is the panel inside a scroll container
    std::list<LLView*> view_stack{ panel };
    while (!view_stack.empty())
    {
        LLView* view = view_stack.front();
        view_stack.pop_front();
        if (LLScrollContainer* scroll = dynamic_cast<LLScrollContainer*>(view))
        {
            for (LLView* child : *scroll->getChildList())
            {
                if (dynamic_cast<LLPanel*>(child))
                {
                    readPage(child);
                }
            }
            continue;
        }
        for (LLView* child : *view->getChildList())
        {
            view_stack.push_back(child);
        }
    }
    update();
}

void FSExperimentalDebugView::readPage(LLView* page_view)
{
    Page page;
    page.mPanel = page_view;
    page.mRect = page_view->getRect();
    const S32 height = page.mRect.getHeight();

    for (LLView* child : *page_view->getChildList())
    {
        page.mItems.push_back({ child, child->getRect(), child->getVisible() });
    }

    // Rows top to bottom: an item starts a new row when it is lower than the current row's top by
    // more than the tolerance
    std::vector<size_t> order(page.mItems.size());
    for (size_t i = 0; i < order.size(); ++i)
    {
        order[i] = i;
    }
    auto from_top = [&](size_t i) { return height - page.mItems[i].mRect.mTop; };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return from_top(a) < from_top(b); });
    for (size_t i : order)
    {
        const S32 top = from_top(i);
        if (page.mRows.empty() || top > page.mRows.back().mTop + ROW_TOLERANCE)
        {
            Row row;
            row.mTop = top;
            page.mRows.push_back(row);
        }
        page.mRows.back().mItems.push_back(i);
    }

    for (size_t r = 0; r < page.mRows.size(); ++r)
    {
        Row& row = page.mRows[r];
        row.mNextTop = r + 1 < page.mRows.size() ? page.mRows[r + 1].mTop : height;
        std::vector<std::string> names;
        for (size_t i : row.mItems)
        {
            collectSettings(page.mItems[i].mView, names);
            row.mHeading = row.mHeading || isHeading(page.mItems[i].mView);
        }
        row.mBound = !names.empty();
        row.mDebug = row.mBound && std::all_of(names.begin(), names.end(),
                                               [this](const std::string& name) { return mDebugSettings.count(name) > 0; });
    }
    mPages.push_back(std::move(page));
}

void FSExperimentalDebugView::update()
{
    static LLCachedControl<bool> debug_view(gSavedSettings, "FSExperimentalDebugView", false);
    const S32 state = debug_view ? 1 : 0;
    if (state != mApplied)
    {
        mApplied = state;
        apply(state != 0);
    }
}

void FSExperimentalDebugView::apply(bool debug_view)
{
    for (Page& page : mPages)
    {
        const size_t count = page.mRows.size();
        std::vector<bool> hidden(count, false);
        if (!debug_view)
        {
            // Settings rows first
            for (size_t r = 0; r < count; ++r)
            {
                hidden[r] = page.mRows[r].mDebug;
            }
            // A line of text without a setting goes with the setting row above it, in its section
            for (size_t r = 1; r < count; ++r)
            {
                const Row& row = page.mRows[r];
                if (!row.mBound && !row.mHeading)
                {
                    for (size_t above = r; above-- > 0;)
                    {
                        if (page.mRows[above].mHeading)
                        {
                            break;
                        }
                        if (page.mRows[above].mBound)
                        {
                            hidden[r] = hidden[above];
                            break;
                        }
                    }
                }
            }
            // A heading goes when it has settings under it and all of them are hidden
            for (size_t r = 0; r < count; ++r)
            {
                if (!page.mRows[r].mHeading)
                {
                    continue;
                }
                bool any_setting = false;
                bool any_shown = false;
                for (size_t below = r + 1; below < count && !page.mRows[below].mHeading; ++below)
                {
                    if (page.mRows[below].mBound)
                    {
                        any_setting = true;
                        any_shown = any_shown || !hidden[below];
                    }
                }
                hidden[r] = any_setting && !any_shown;
                if (hidden[r])
                {
                    // and so does the text of its section that is still showing
                    for (size_t below = r + 1; below < count && !page.mRows[below].mHeading; ++below)
                    {
                        hidden[below] = true;
                    }
                }
            }
        }

        // The rows that stay move up by the space of the hidden rows above them
        const S32 height = page.mRect.getHeight();
        std::vector<S32> shift(count, 0);
        S32 removed = 0;
        for (size_t r = 0; r < count; ++r)
        {
            shift[r] = removed;
            if (hidden[r])
            {
                removed += page.mRows[r].mNextTop - page.mRows[r].mTop;
            }
        }
        const S32 new_height = llmax(height - removed, 1);
        page.mPanel->reshape(page.mRect.getWidth(), new_height, false);
        for (size_t r = 0; r < count; ++r)
        {
            for (size_t i : page.mRows[r].mItems)
            {
                Item& item = page.mItems[i];
                LLRect rect = item.mRect;
                // the same distance from the page's top, less the hidden rows above
                rect.translate(0, new_height - height + shift[r]);
                item.mView->setRect(rect);
                item.mView->setVisible(item.mVisible && !hidden[r]);
            }
        }
    }
}
