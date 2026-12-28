/**
 *
 * Copyright (c) 2010-2013, Kitty Barnett
 *
 * The source code in this file is provided to you under the terms of the
 * GNU Lesser General Public License, version 2.1, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE. Terms of the LGPL can be found in doc/LGPL-licence.txt
 * in this distribution, or online at http://www.gnu.org/licenses/lgpl-2.1.txt
 *
 * By copying, modifying or distributing this software, you acknowledge that
 * you have read and understood your obligations described above, and agree to
 * abide by those obligations.
 *
 */

#include "llviewerprecompiledheaders.h"

#include "llcheckboxctrl.h"
#include "llfloaterreg.h"
#include "llfloatersearchreplace.h"
#include "lllineeditor.h"
#include "llmultifloater.h"
#include "lltexteditor.h"
#include "llviewercontrol.h" // <FS:Trish/>
#include "llviewermenu.h"

// <FS:Trish>
static bool hasLinesSelected(const LLTextEditor* editor)
{
    return editor->canCopy() && editor->getSelectionString().find('\n') != std::string::npos;
}
// </FS:Trish>

// ============================================================================
// LLFloaterSearchReplace class
//

LLFloaterSearchReplace::LLFloaterSearchReplace(const LLSD& sdKey)
    : LLFloater(sdKey)
    , m_pSearchEditor(NULL)
    , m_pReplaceEditor(NULL)
    , m_pCaseInsensitiveCheck(NULL)
    , m_pSearchUpCheck(NULL)
{
}

LLFloaterSearchReplace::~LLFloaterSearchReplace()
{
}

bool LLFloaterSearchReplace::postBuild()
{
    m_pSearchEditor = getChild<LLLineEditor>("search_text");
    m_pSearchEditor->setCommitCallback(boost::bind(&LLFloaterSearchReplace::onSearchClick, this));
    m_pSearchEditor->setCommitOnFocusLost(false);
    m_pSearchEditor->setKeystrokeCallback(boost::bind(&LLFloaterSearchReplace::refreshHighlight, this), NULL);
    m_pReplaceEditor = getChild<LLLineEditor>("replace_text");

    m_pCaseInsensitiveCheck = getChild<LLCheckBoxCtrl>("case_text");
    m_pCaseInsensitiveCheck->setCommitCallback(boost::bind(&LLFloaterSearchReplace::refreshHighlight, this));
    m_pSearchUpCheck = getChild<LLCheckBoxCtrl>("find_previous");

    LLButton* pSearchBtn = getChild<LLButton>("search_btn");
    pSearchBtn->setCommitCallback(boost::bind(&LLFloaterSearchReplace::onSearchClick, this));
    setDefaultBtn(pSearchBtn);

    LLButton* pReplaceBtn = getChild<LLButton>("replace_btn");
    pReplaceBtn->setCommitCallback(boost::bind(&LLFloaterSearchReplace::onReplaceClick, this));

    LLButton* pReplaceAllBtn = getChild<LLButton>("replace_all_btn");
    pReplaceAllBtn->setCommitCallback(boost::bind(&LLFloaterSearchReplace::onReplaceAllClick, this));

    mPlainTitle = getTitle(); // <FS:Trish/>

    return true;
}

void LLFloaterSearchReplace::onOpen(const LLSD& sdKey)
{
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        // HACK-Catznip: hasSelection() is inaccessible but canCopy() is (currently) a synonym *sighs*
        //if (pEditor->canCopy())
        if (pEditor->canCopy() && !hasLinesSelected(pEditor)) // <FS:Trish/> several lines are where to replace, not what to look for
        {
            m_pSearchEditor->setText(pEditor->getSelectionString());
            m_pSearchEditor->setCursorToEnd();
        }
        pEditor->setHighlightWord(m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get());
        updateMatchCount(); // <FS:Trish/>

        m_pReplaceEditor->setEnabled( (pEditor) && (!pEditor->getReadOnly()) );
        getChild<LLButton>("replace_btn")->setEnabled( (pEditor) && (!pEditor->getReadOnly()) );
        getChild<LLButton>("replace_all_btn")->setEnabled( (pEditor) && (!pEditor->getReadOnly()) );
    }
    m_pSearchEditor->setFocus(true);
}

void LLFloaterSearchReplace::onClose(bool fQuiting)
{
    sLastSearch = m_pSearchEditor->getText(); // <FS:Trish/>
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        pEditor->clearHighlights();
    }
}

void LLFloaterSearchReplace::closeFloater(bool app_quitting)
{
    // If this floater is minimized while dependent on a script/notecard window,
    // closing it should not restore the dependee. Detach first so the base
    // close path's unminimize doesn't propagate back to the parent floater.
    if (isMinimized())
    {
        if (LLFloater* dependee = getDependee())
        {
            dependee->removeDependentFloater(this);
        }
    }

    LLFloater::closeFloater(app_quitting);
}

bool LLFloaterSearchReplace::hasAccelerators() const
{
    const LLView* pView = dynamic_cast<LLTextEditor*>(m_EditorHandle.get());
    while (pView)
    {
        if (pView->hasAccelerators())
            return true;
        pView = pView->getParent();
    }
    return false;
}

bool LLFloaterSearchReplace::handleKeyHere(KEY key, MASK mask)
{
    // <FS:Trish> Shift+Enter searches the other way
    if (key == KEY_RETURN && mask == MASK_SHIFT && m_pSearchEditor->hasFocus())
    {
        if (LLTextEditor* editor = getEditor())
        {
            editor->selectNext(m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get(), true, !m_pSearchUpCheck->get());
            updateMatchCount();
        }
        return true;
    }
    // </FS:Trish>

    // Pass this on to the editor we're operating on (or any view up along its hierarchy) if we don't handle the key ourselves
    // (allows Ctrl-F to work when the floater itself has focus - see changeset 0c8947e5f433)
    bool handled = LLFloater::handleKeyHere(key, mask);
    if (!handled)
    {
        // Check if one of our children currently has keyboard focus and if so route edit accellerators to it
        if (gFocusMgr.childHasKeyboardFocus(this))
        {
            LLView* pEditView = dynamic_cast<LLView*>(LLEditMenuHandler::gEditMenuHandler);
            if ( (pEditView) && (pEditView->hasAncestor(this)) && (gEditMenu) && (gEditMenu->handleAcceleratorKey(key, mask)) )
            {
                return true;
            }
        }

        LLView* pView = m_EditorHandle.get();
        while (pView)
        {
            if ( (pView->hasAccelerators()) && (pView->handleKeyHere(key, mask)) )
                return true;
            pView = pView->getParent();
        }
    }
    return handled;
}

//static
LLFloaterSearchReplace* LLFloaterSearchReplace::show(LLTextEditor* pEditor)
{
    LLFloaterSearchReplace* pSelf = LLFloaterReg::getTypedInstance<LLFloaterSearchReplace>("search_replace");
    if ( (!pSelf) || (!pEditor) )
        return NULL;

    LLFloater *pDependeeNew = NULL, *pDependeeOld = pSelf->getDependee();
    LLView* pView = pEditor->getParent();
    while (pView)
    {
        pDependeeNew = dynamic_cast<LLFloater*>(pView);
        if (pDependeeNew)
        {
            if (pDependeeNew != pDependeeOld)
            {
                if (pDependeeOld)
                {
                    if (pSelf->getEditor())
                        pSelf->getEditor()->clearHighlights();
                    pDependeeOld->removeDependentFloater(pSelf);
                }

                if (!pDependeeNew->getHost())
                    pDependeeNew->addDependentFloater(pSelf);
                else
                    pDependeeNew->getHost()->addDependentFloater(pSelf);
            }
            break;
        }
        pView = pView->getParent();
    }

    pSelf->m_EditorHandle = pEditor->getHandle();
    pSelf->openFloater();

    return pSelf;
}

//static
LLFloaterSearchReplace* LLFloaterSearchReplace::findInstance()
{
    return LLFloaterReg::findTypedInstance<LLFloaterSearchReplace>("search_replace");
}

// <FS:Trish> F3 goes to the next match and Shift+F3 to the previous one, also after the window was closed
std::string LLFloaterSearchReplace::sLastSearch;

//static
bool LLFloaterSearchReplace::handleFindNextKey(LLTextEditor* pEditor, KEY key, MASK mask)
{
    if (!pEditor || key != KEY_F3 || (mask != MASK_NONE && mask != MASK_SHIFT))
    {
        return false;
    }

    LLFloaterSearchReplace* pSelf = findInstance();
    const std::string text = pSelf ? pSelf->m_pSearchEditor->getText() : sLastSearch;
    if (text.empty())
    {
        return false;
    }

    pEditor->selectNext(text, gSavedSettings.getBOOL("LSLFindCaseInsensitivity"), true, mask == MASK_SHIFT);
    if (pSelf && pSelf->getEditor() == pEditor)
    {
        pSelf->updateMatchCount();
    }
    return true;
}
// </FS:Trish>

// <FS:Trish> The title shows how many matches there are and which of them is selected
// The number of matches, and the selected one counted from 1 or 0 when none is
static std::pair<S32, S32> countMatches(const LLTextEditor* editor, const std::string& search_text, bool case_insensitive)
{
    std::pair<S32, S32> result(0, 0);
    LLWString search = utf8str_to_wstring(search_text);
    if (search.empty())
    {
        return result;
    }
    LLWString text = editor->getWText();
    LLWString selected = editor->canCopy() ? utf8str_to_wstring(editor->getSelectionString()) : LLWString();
    if (case_insensitive)
    {
        LLWStringUtil::toLower(search);
        LLWStringUtil::toLower(text);
        LLWStringUtil::toLower(selected);
    }
    const size_t cursor = selected == search ? (size_t)editor->getCursorPos() : 0;
    for (size_t pos = text.find(search); pos != LLWString::npos; pos = text.find(search, pos + search.size()))
    {
        ++result.first;
        if (selected == search && pos <= cursor)
        {
            result.second = result.first;
        }
    }
    return result;
}

void LLFloaterSearchReplace::updateMatchCount(S32 replaced, bool in_selection)
{
    LLTextEditor* editor = getEditor();
    if (!editor || m_pSearchEditor->getText().empty())
    {
        setTitle(mPlainTitle);
        return;
    }
    const auto [count, index] = countMatches(editor, m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get());
    LLStringUtil::format_map_t args;
    args["[TITLE]"] = mPlainTitle;
    args["[INDEX]"] = llformat("%d", index);
    args["[COUNT]"] = llformat("%d", replaced > 0 ? replaced : count);
    if (in_selection)
    {
        args["[COUNT]"] = llformat("%d", replaced);
        setTitle(getString("replaced_in_selection", args));
        return;
    }
    setTitle(getString(replaced > 0 ? "replaced_count" : count == 0 ? "no_match" : index == 0 ? "match_count" : "match_position", args));
}
// </FS:Trish>

LLTextEditor* LLFloaterSearchReplace::getEditor() const
{
    return dynamic_cast<LLTextEditor*>(m_EditorHandle.get());
}

void LLFloaterSearchReplace::refreshHighlight()
{
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        pEditor->setHighlightWord(m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get());
        updateMatchCount(); // <FS:Trish/>
    }
}

void LLFloaterSearchReplace::onSearchClick()
{
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        pEditor->selectNext(m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get(), true, m_pSearchUpCheck->get());
        updateMatchCount(); // <FS:Trish/>
    }
}

void LLFloaterSearchReplace::onReplaceClick()
{
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        pEditor->replaceText(m_pSearchEditor->getText(), m_pReplaceEditor->getText(), m_pCaseInsensitiveCheck->get(), true, m_pSearchUpCheck->get());
        updateMatchCount(); // <FS:Trish/>
    }
}

void LLFloaterSearchReplace::onReplaceAllClick()
{
    LLTextEditor* pEditor = getEditor();
    if (pEditor)
    {
        // <FS:Trish> With several lines selected, only in those
        if (hasLinesSelected(pEditor))
        {
            updateMatchCount(pEditor->replaceTextInSelection(m_pSearchEditor->getText(), m_pReplaceEditor->getText(), m_pCaseInsensitiveCheck->get()), true);
            return;
        }
        // </FS:Trish>
        const S32 count = countMatches(pEditor, m_pSearchEditor->getText(), m_pCaseInsensitiveCheck->get()).first; // <FS:Trish/>
        pEditor->replaceTextAll(m_pSearchEditor->getText(), m_pReplaceEditor->getText(), m_pCaseInsensitiveCheck->get());
        updateMatchCount(count); // <FS:Trish/>
    }
}

void LLFloaterSearchReplace::setCanReplace(bool can_replace)
{
    m_pReplaceEditor->setEnabled(can_replace);
    getChild<LLButton>("replace_btn")->setEnabled(can_replace);
    getChild<LLButton>("replace_all_btn")->setEnabled(can_replace);
}
// ============================================================================
