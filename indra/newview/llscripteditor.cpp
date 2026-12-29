/**
 * @file llscripteditor.cpp
 * @author Cinder Roxley
 * @brief Text editor widget used for viewing and editing scripts
 *
 * $LicenseInfo:firstyear=2001&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2012, Linden Research, Inc.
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

#include "llviewerprecompiledheaders.h"
#include "llscripteditor.h"

#include "llsyntaxid.h"
#include "lllocalcliprect.h"
#include "llviewercontrol.h"
#include "llworkerthread.h"
#include <algorithm>
#include <utility>
#include "llpreviewscript.h"
#include "llfloatersearchreplace.h" // <FS:Trish/>
#include "llscrollcontainer.h" // <FS:Trish/>
#include "fscommon.h" // <FS:Trish/>
#include "llviewermenu.h" // <FS:Trish/> gMenuBarView
#include "llwindow.h" // <FS:Trish/>

static LLWorkerThread& getSyntaxWorkerThread()
{
    static LLWorkerThread* sThread = new LLWorkerThread("SyntaxParse", true);
    return *sThread;
}

class LLScriptEditorSyntaxWorker final : public LLWorkerClass
{
public:
    struct Request
    {
        LLWString       text;
        S32             text_generation = 0;
        U32             keywords_generation = 0;
        bool            disable_highlight = false;
        LLKeywords*     keywords = nullptr;
    };

    struct Result
    {
        LLWString                   text;
        LLKeywords::segment_ops_t   ops;
        S32                         text_generation = 0;
        U32                         keywords_generation = 0;
        bool                        disable_highlight = false;
        LLKeywords*                 keywords = nullptr;
    };

    LLScriptEditorSyntaxWorker(LLWorkerThread* thread, LLScriptEditor* editor)
    :   LLWorkerClass(thread, "ScriptEditorSyntax"),
        mEditor(editor),
        mHasPending(false),
        mDropResults(false)
    {
    }

    void queueRequest(const Request& request)
    {
        bool should_add = false;
        {
            LLMutexLock lock(&mRequestMutex);
            mPendingRequest = request;
            mHasPending = true;
            should_add = (!haveWork() && !isWorking());
        }
        if (should_add)
        {
            addWork(0);
        }
    }

    void pump()
    {
        checkWork();
        bool should_add = false;
        {
            LLMutexLock lock(&mRequestMutex);
            should_add = (!haveWork() && !isWorking() && mHasPending);
        }
        if (should_add)
        {
            addWork(0);
        }
    }

    void waitForIdle(bool drop_results)
    {
        mDropResults = drop_results;
        {
            LLMutexLock lock(&mRequestMutex);
            mHasPending = false;
        }
        if (mRequestHandle != LLWorkerThread::nullHandle())
        {
            mWorkerThread->waitForResult(mRequestHandle, false);
            checkWork();
        }
        mDropResults = false;
    }

    void shutdown()
    {
        mEditor = nullptr;
        waitForIdle(true);
        scheduleDelete();
    }

private:
    void startWork(S32 param) override
    {
        LLMutexLock lock(&mRequestMutex);
        if (!mHasPending)
        {
            return;
        }
        mActiveRequest = mPendingRequest;
        mHasPending = false;
    }

    bool doWork(S32 param) override
    {
        Request request;
        {
            LLMutexLock lock(&mRequestMutex);
            request = mActiveRequest;
        }

        Result result;
        result.text = request.text;
        result.text_generation = request.text_generation;
        result.keywords_generation = request.keywords_generation;
        result.disable_highlight = request.disable_highlight;
        result.keywords = request.keywords;

        if (request.keywords)
        {
            request.keywords->collectSegmentOps(result.ops, request.text, request.disable_highlight);
        }

        {
            LLMutexLock lock(&mResultMutex);
            mResult = std::move(result);
        }
        return true;
    }

    void endWork(S32 param, bool aborted) override
    {
        if (aborted || mDropResults || !mEditor)
        {
            return;
        }

        Result result;
        {
            LLMutexLock lock(&mResultMutex);
            result = std::move(mResult);
        }

        if (mEditor->getTextGeneration() != result.text_generation)
        {
            return;
        }
        if (mEditor->getKeywordsGeneration() != result.keywords_generation)
        {
            return;
        }
        if (&mEditor->getKeywords() != result.keywords)
        {
            return;
        }

        mEditor->queueSyntaxApply(std::move(result.text),
                                  std::move(result.ops),
                                  result.text_generation,
                                  result.keywords_generation,
                                  result.disable_highlight,
                                  result.keywords);
    }

    LLScriptEditor* mEditor;
    LLMutex mRequestMutex;
    LLMutex mResultMutex;
    Request mPendingRequest;
    Request mActiveRequest;
    Result mResult;
    bool mHasPending;
    bool mDropResults;
};

// <FS:Ansariel> FIRE-23047: Increase width of line number column
//const S32 UI_TEXTEDITOR_LINE_NUMBER_MARGIN = 32;
const S32   UI_TEXTEDITOR_LINE_NUMBER_MARGIN = 40;

static LLDefaultChildRegistry::Register<LLScriptEditor> r("script_editor");

LLScriptEditor::Params::Params()
:   show_line_numbers("show_line_numbers", true),
    default_font_size("default_font_size", false)
{}


LLScriptEditor::LLScriptEditor(const Params& p)
:   LLTextEditor(p)
,   mShowLineNumbers(p.show_line_numbers),
    mUseDefaultFontSize(p.default_font_size),
    mLuauLanguage(false),
    mKeywordsGeneration(0),
    mLastQueuedTextGeneration(-1),
    mLastQueuedKeywordsGeneration(0),
    mLastQueuedDisableHighlight(false),
    mLastQueuedKeywords(nullptr),
    mSyntaxWorker(nullptr),
    mSyntaxApplyState(SyntaxApplyState::Idle),
    mPendingApplyOpIndex(0),
    mPendingApplySegmentIndex(0),
    mPendingApplyTextGeneration(-1),
    mPendingApplyKeywordsGeneration(0),
    mPendingApplyDisableHighlight(false),
    mPendingApplyKeywords(nullptr)
{
    if (mShowLineNumbers)
    {
        mHPad += UI_TEXTEDITOR_LINE_NUMBER_MARGIN;
        updateRects();
    }
}

LLScriptEditor::~LLScriptEditor()
{
    if (mSyntaxWorker)
    {
        mSyntaxWorker->shutdown();
        getSyntaxWorkerThread().update(0.f);
        mSyntaxWorker = nullptr;
    }
}

bool LLScriptEditor::postBuild()
{
    // <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
    //gSavedSettings.getControl("LSLFontSizeName")->getCommitSignal()->connect(boost::bind(&LLScriptEditor::onFontSizeChange, this));
    bool result = LLTextEditor::postBuild();
    // <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
    //setFont(getScriptFont());
    setFont(getFont());
    // </FS:Ansariel>
    return result;
}

void LLScriptEditor::draw()
{
    {
        // pad clipping rectangle so that cursor can draw at full width
        // when at left edge of mVisibleTextRect
        LLRect clip_rect(mVisibleTextRect);
        clip_rect.stretch(1);
        LLLocalClipRect clip(clip_rect);
    }

    LLTextBase::draw();
    drawLineNumbers();

    drawPreeditMarker();

    //RN: the decision was made to always show the orange border for keyboard focus but do not put an insertion caret
    // when in readonly mode
    mBorder->setKeyboardFocusHighlight( hasFocus() );// && !mReadOnly);
}

void LLScriptEditor::drawLineNumbers()
{
    LLGLSUIDefault gls_ui;
    LLRect scrolled_view_rect = getVisibleDocumentRect();
    LLRect content_rect = getVisibleTextRect();
    LLLocalClipRect clip(content_rect);
    S32 first_line = getFirstVisibleLine();
    S32 num_lines = getLineCount();
    if (first_line >= num_lines)
    {
        return;
    }

    S32 cursor_line = mLineInfoList[getLineNumFromDocIndex(mCursorPos)].mLineNum;

    if (mShowLineNumbers)
    {
        //S32 left = 0; // <FS:Ansariel> FIRE-6955: Line numbers not using correct transparency
        S32 top = getRect().getHeight();
        S32 bottom = 0;

        // <FS:Ansariel> FIRE-6955: Line numbers not using correct transparency
        //gl_rect_2d(left, top, UI_TEXTEDITOR_LINE_NUMBER_MARGIN, bottom, mReadOnlyBgColor.get() ); // line number area always read-only
        //gl_rect_2d(UI_TEXTEDITOR_LINE_NUMBER_MARGIN, top, UI_TEXTEDITOR_LINE_NUMBER_MARGIN-1, bottom, LLColor4::grey3); // separator
        gl_rect_2d(UI_TEXTEDITOR_LINE_NUMBER_MARGIN, top, UI_TEXTEDITOR_LINE_NUMBER_MARGIN-1, bottom, LLColor4::grey3 % getCurrentTransparency()); // separator
        // </FS:Ansariel>

        S32 last_line_num = -1;

        for (S32 cur_line = first_line; cur_line < num_lines; cur_line++)
        {
            line_info& line = mLineInfoList[cur_line];

            if ((line.mRect.mTop - scrolled_view_rect.mBottom) < mVisibleTextRect.mBottom)
            {
                break;
            }

            S32 line_bottom = line.mRect.mBottom - scrolled_view_rect.mBottom + mVisibleTextRect.mBottom;
            // draw the line numbers
            if(line.mLineNum != last_line_num && line.mRect.mTop <= scrolled_view_rect.mTop)
            {
                const LLWString ltext = utf8str_to_wstring(llformat("%d", mLuauLanguage ? line.mLineNum + 1 : line.mLineNum));
                bool is_cur_line = cursor_line == line.mLineNum;
                const U8 style = is_cur_line ? LLFontGL::BOLD : LLFontGL::NORMAL;
                const LLColor4& fg_color = is_cur_line ? mCursorColor : mReadOnlyFgColor;
                getFont()->render(
                                 ltext, // string to draw
                                 0, // begin offset
                                 UI_TEXTEDITOR_LINE_NUMBER_MARGIN - 2, // x
                                 (F32)line_bottom, // y
                                 fg_color,
                                 LLFontGL::RIGHT, // horizontal alignment
                                 LLFontGL::BOTTOM, // vertical alignment
                                 style,
                                 LLFontGL::NO_SHADOW,
                                 S32_MAX, // max chars
                                 UI_TEXTEDITOR_LINE_NUMBER_MARGIN - 2); // max pixels
                last_line_num = line.mLineNum;
            }
        }
    }
}

void LLScriptEditor::initKeywords(bool luau_language)
{
    mKeywordsLua.initialize(LLSyntaxDefCache::getInstance()->getLuaKeywords(), true);
    mKeywordsLSL.initialize(LLSyntaxDefCache::getInstance()->getLSLKeywords(), false);

    mLuauLanguage = luau_language;

}

void LLScriptEditor::loadKeywords()
{
    LL_PROFILE_ZONE_SCOPED;
    ensureSyntaxWorker();
    mSyntaxWorker->waitForIdle(true);
    resetPendingSyntaxApply();
    getKeywords().processTokens();
    ++mKeywordsGeneration;

    LLKeywords::segment_ops_t ops;
    const LLWString& text = getWText();
    const llwchar* base = text.c_str();
    for (const llwchar* cur = base; *cur; ++cur)
    {
        if (*cur == '\n')
        {
            ops.push_back({LLKeywords::SegmentOp::OP_LINE_BREAK, (S32)(cur - base), 0, nullptr});
        }
    }
    applySyntaxSegments(text, ops);
    queueSyntaxParse();
}

// <FS:Ansariel> Re-add legacy format support
void LLScriptEditor::loadKeywords(const std::string& filename,
                                const std::vector<std::string>& funcs,
                                const std::vector<std::string>& tooltips,
                                const LLColor3& color)
{
    LL_PROFILE_ZONE_SCOPED;
    // <FS:Trish> 
    ensureSyntaxWorker();
    mSyntaxWorker->waitForIdle(true);
    resetPendingSyntaxApply();
    // </FS:Trish>
    if (mKeywordsLSL.loadFromLegacyFile(filename))
    {
        auto count = llmin(funcs.size(), tooltips.size());
        for (size_t i = 0; i < count; i++)
        {
            std::string name = utf8str_trim(funcs[i]);
            mKeywordsLSL.addToken(LLKeywordToken::TT_WORD, name, LLUIColor(color), tooltips[i] );
        }
        // <FS:Trish> rebuilt by loadKeywords()
        //segment_vec_t segment_list;
        //LLStyleConstSP style = new LLStyle(LLStyle::Params().font(getFont()).color(mDefaultColor.get()));
        //mKeywordsLSL.findSegments(&segment_list, getWText(), *this, style);
        //
        //mSegments.clear();
        //segment_set_t::iterator insert_it = mSegments.begin();
        //for (segment_vec_t::iterator list_it = segment_list.begin(); list_it != segment_list.end(); ++list_it)
        //{
        //    insert_it = mSegments.insert(insert_it, *list_it);
        //}
        // </FS:Trish>
    }
}
// </FS:Ansariel>

void LLScriptEditor::updateSegments()
{
    if (getKeywords().isLoaded() && mParseOnTheFly)
    {
        LL_PROFILE_ZONE_SCOPED;
        ensureSyntaxWorker();
        mSyntaxWorker->pump();
        if (mReflowIndex < S32_MAX)
        {
            queueSyntaxParse();
        }
        processPendingSyntaxApply();
    }

    LLTextBase::updateSegments();
}

void LLScriptEditor::ensureSyntaxWorker()
{
    if (!mSyntaxWorker)
    {
        mSyntaxWorker = new LLScriptEditorSyntaxWorker(&getSyntaxWorkerThread(), this);
    }
}

void LLScriptEditor::queueSyntaxParse()
{
    static LLCachedControl<bool> sDisableSyntaxHighlighting(gSavedSettings, "ScriptEditorDisableSyntaxHighlight", false);
    const bool disable_syntax_highlighting = sDisableSyntaxHighlighting;

    LLKeywords* keywords = &getKeywords();
    const S32 text_generation = getTextGeneration();

    if (mLastQueuedTextGeneration == text_generation
        && mLastQueuedKeywordsGeneration == mKeywordsGeneration
        && mLastQueuedDisableHighlight == disable_syntax_highlighting
        && mLastQueuedKeywords == keywords)
    {
        return;
    }

    mLastQueuedTextGeneration = text_generation;
    mLastQueuedKeywordsGeneration = mKeywordsGeneration;
    mLastQueuedDisableHighlight = disable_syntax_highlighting;
    mLastQueuedKeywords = keywords;

    LLScriptEditorSyntaxWorker::Request request;
    request.text = getWText();
    request.text_generation = text_generation;
    request.keywords_generation = mKeywordsGeneration;
    request.disable_highlight = disable_syntax_highlighting;
    request.keywords = keywords;
    mSyntaxWorker->queueRequest(request);
}

void LLScriptEditor::queueSyntaxApply(LLWString text,
                                      LLKeywords::segment_ops_t ops,
                                      S32 text_generation,
                                      U32 keywords_generation,
                                      bool disable_highlight,
                                      LLKeywords* keywords)
{
    if (text_generation != getTextGeneration()
        || keywords_generation != mKeywordsGeneration
        || keywords != &getKeywords())
    {
        return;
    }

    resetPendingSyntaxApply();

    // Small updates can apply synchronously; larger ones use background slices.
    constexpr size_t kImmediateOpsThreshold = 500;
    if (ops.size() <= kImmediateOpsThreshold)
    {
        applySyntaxSegments(text, ops);
        return;
    }

    mPendingApplyText = std::move(text);
    mPendingApplyOps = std::move(ops);
    mPendingApplyTextGeneration = text_generation;
    mPendingApplyKeywordsGeneration = keywords_generation;
    mPendingApplyDisableHighlight = disable_highlight;
    mPendingApplyKeywords = keywords;
    mPendingApplyOpIndex = 0;
    mPendingApplySegmentIndex = 0;
    mPendingApplySegments.clear();
    mPendingApplySegmentSet.clear();
    // <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
    //mPendingApplyStyle = new LLStyle(LLStyle::Params().font(getScriptFont()).color(mDefaultColor.get()));
    mPendingApplyStyle = new LLStyle(LLStyle::Params().font(getFont()).color(mDefaultColor.get()));
    // </FS:Ansariel>
    mSyntaxApplyState = SyntaxApplyState::Building;
}

void LLScriptEditor::processPendingSyntaxApply()
{
    if (mSyntaxApplyState == SyntaxApplyState::Idle)
    {
        return;
    }

    static LLCachedControl<bool> sDisableSyntaxHighlighting(gSavedSettings, "ScriptEditorDisableSyntaxHighlight", false);
    if (mPendingApplyTextGeneration != getTextGeneration()
        || mPendingApplyKeywordsGeneration != mKeywordsGeneration
        || mPendingApplyKeywords != &getKeywords()
        || mPendingApplyDisableHighlight != sDisableSyntaxHighlighting)
    {
        resetPendingSyntaxApply();
        return;
    }

    // Slice sizes control UI budget while applying large highlight updates.
    constexpr size_t kOpsPerSlice = 250;
    constexpr size_t kSegmentsPerSlice = 250;

    if (mSyntaxApplyState == SyntaxApplyState::Building)
    {
        if (mPendingApplyStyle.isNull())
        {
            // <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
            //mPendingApplyStyle = new LLStyle(LLStyle::Params().font(getScriptFont()).color(mDefaultColor.get()));
            mPendingApplyStyle = new LLStyle(LLStyle::Params().font(getFont()).color(mDefaultColor.get()));
            // </FS:Ansariel>
        }
        bool done = getKeywords().applySegmentOpsRange(&mPendingApplySegments,
                                                      mPendingApplyText,
                                                      mPendingApplyOps,
                                                      mPendingApplyOpIndex,
                                                      kOpsPerSlice,
                                                      *this,
                                                      mPendingApplyStyle);
        if (done)
        {
            mSyntaxApplyState = SyntaxApplyState::Inserting;
        }
        return;
    }

    size_t end_index = std::min(mPendingApplySegmentIndex + kSegmentsPerSlice, mPendingApplySegments.size());
    for (; mPendingApplySegmentIndex < end_index; ++mPendingApplySegmentIndex)
    {
        LLTextSegmentPtr segment = mPendingApplySegments[mPendingApplySegmentIndex];
        segment->linkToDocument(this);
        mPendingApplySegmentSet.insert(segment);
    }

    if (mPendingApplySegmentIndex >= mPendingApplySegments.size())
    {
        S32 saved_scroll_index = mScrollIndex;
        segment_set_t old_segments;
        old_segments.swap(mSegments);
        mSegments.swap(mPendingApplySegmentSet);
        mScrollIndex = saved_scroll_index;
        needsReflow(0);
        resetPendingSyntaxApply();
    }
}

void LLScriptEditor::resetPendingSyntaxApply()
{
    mSyntaxApplyState = SyntaxApplyState::Idle;
    mPendingApplyText.clear();
    mPendingApplyOps.clear();
    mPendingApplySegments.clear();
    mPendingApplySegmentSet.clear();
    mPendingApplyOpIndex = 0;
    mPendingApplySegmentIndex = 0;
    mPendingApplyStyle = LLStyleConstSP();
    mPendingApplyTextGeneration = -1;
    mPendingApplyKeywordsGeneration = 0;
    mPendingApplyDisableHighlight = false;
    mPendingApplyKeywords = nullptr;
}

void LLScriptEditor::applySyntaxSegments(const LLWString& text, const LLKeywords::segment_ops_t& ops)
{
    // <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
    //LLStyleConstSP style = new LLStyle(LLStyle::Params().font(getScriptFont()).color(mDefaultColor.get()));
    LLStyleConstSP style = new LLStyle(LLStyle::Params().font(getFont()).color(mDefaultColor.get()));

    segment_vec_t segment_list;
    getKeywords().applySegmentOps(&segment_list, text, ops, *this, style);

    clearSegments();
    for (segment_vec_t::iterator list_it = segment_list.begin(); list_it != segment_list.end(); ++list_it)
    {
        insertSegment(*list_it);
    }
}

void LLScriptEditor::clearSegments()
{
    if (!mSegments.empty())
    {
        mSegments.clear();
    }
}

LLKeywords::keyword_iterator_t LLScriptEditor::keywordsBegin()
{
    return getKeywords().begin();
}

LLKeywords::keyword_iterator_t LLScriptEditor::keywordsEnd()
{
    return getKeywords().end();
}

LLKeywords& LLScriptEditor::getKeywords()
{
    return mLuauLanguage ? mKeywordsLua : mKeywordsLSL;
}

// Most of this is shamelessly copied from LLTextBase
// <FS:Trish> A double click on a word marks the same word everywhere, until the next click
bool LLScriptEditor::isBeingSearched() const
{
    // The marks are those of the search window then
    LLFloaterSearchReplace* search = LLFloaterSearchReplace::findInstance();
    return search && search->getEditor() == this;
}

bool LLScriptEditor::handleMouseDown(S32 x, S32 y, MASK mask)
{
    const bool handled = LLTextEditor::handleMouseDown(x, y, mask);
    // A click on the scroll bar keeps the selection, and the marks with it
    if (mWordMarked && !hasSelection())
    {
        mWordMarked = false;
        if (!isBeingSearched())
        {
            clearHighlights();
        }
    }
    // A click on a line number selects the line, and dragging on selects more lines
    mLineDragStart = -1;
    if (mShowLineNumbers && x < UI_TEXTEDITOR_LINE_NUMBER_MARGIN && mask == MASK_NONE && mIsSelecting && hasMouseCapture())
    {
        mIsSelecting = false;
        mLineDragStart = mCursorPos;
        selectLinesTo(mCursorPos);
    }
    // Ctrl+click goes to where the name is defined, and from there back again
    else if (mask == MASK_CONTROL && mIsSelecting && hasMouseCapture())
    {
        goToDefinition();
    }
    return handled;
}

bool LLScriptEditor::handleHover(S32 x, S32 y, MASK mask)
{
    if (mLineDragStart < 0 || !hasMouseCapture())
    {
        return LLTextEditor::handleHover(x, y, mask);
    }
    if (getScrollContainer())
    {
        getScrollContainer()->autoScroll(x, y);
    }
    selectLinesTo(getDocIndexFromLocalCoord(mVisibleTextRect.mLeft, llclamp(y, mVisibleTextRect.mBottom, mVisibleTextRect.mTop), true));
    getWindow()->setCursor(UI_CURSOR_IBEAM);
    return true;
}

// Whole lines, from the one where the drag began to the one with pos
void LLScriptEditor::selectLinesTo(S32 pos)
{
    const LLWString text = getWText();
    const S32 length = (S32)text.size();
    const S32 first = llclamp(llmin(mLineDragStart, pos), 0, length);
    const S32 last = llclamp(llmax(mLineDragStart, pos), 0, length);
    const size_t before = first > 0 ? text.rfind('\n', first - 1) : LLWString::npos;
    const size_t after = text.find('\n', last);
    const S32 start = before == LLWString::npos ? 0 : (S32)before + 1;
    const S32 end = after == LLWString::npos ? length : (S32)after + 1;
    const bool backwards = pos < mLineDragStart;
    mSelectionStart = backwards ? end : start;
    mSelectionEnd = backwards ? start : end;
    setCursorPos(mSelectionEnd);
    mScrollNeeded = false; // the cursor is on the line after, which would scroll on and on at the bottom of the view
}

// With a string or a comment at i, moves i to its last character
static bool skip_string_or_comment(const LLWString& text, S32& i, bool luau)
{
    const S32 length = (S32)text.size();
    const llwchar c = text[i];
    const llwchar next = (i + 1 < length) ? text[i + 1] : 0;
    if (c == '"' || (luau && c == '\''))
    {
        for (++i; i < length && text[i] != c; ++i)
        {
            if (text[i] == '\\')
            {
                ++i;
            }
        }
        return true;
    }
    if (luau ? (c == '-' && next == '-') : (c == '/' && next == '/'))
    {
        while (i < length && text[i] != '\n')
        {
            ++i;
        }
        return true;
    }
    if (!luau && c == '/' && next == '*')
    {
        for (i += 3; i < length && !(text[i - 1] == '*' && text[i] == '/'); ++i) {}
        return true;
    }
    return false;
}

// Where the function, variable or state called name is defined, seen from pos, or -1
static S32 find_definition(const LLWString& text, const LLWString& name, S32 pos, bool luau)
{
    static const std::set<std::string> lsl_words{ "integer", "float", "string", "key", "vector", "rotation", "quaternion", "list" };
    static const std::set<std::string> luau_words{ "local", "function" };
    const std::set<std::string>& defining_words = luau ? luau_words : lsl_words;

    const S32 length = (S32)text.size();
    S32 depth = 0;
    S32 global = -1; // outside of all brackets, LSL has the definition first
    S32 local = -1;  // the last one before pos, in the same function
    std::string previous; // the word before, with only spaces in between
    for (S32 i = 0; i < length; ++i)
    {
        const llwchar c = text[i];
        if (skip_string_or_comment(text, i, luau))
        {
            previous.clear();
        }
        else if (LLWStringUtil::isPartOfWord(c))
        {
            const S32 start = i;
            while (i + 1 < length && LLWStringUtil::isPartOfWord(text[i + 1]))
            {
                ++i;
            }
            const bool defines = defining_words.count(previous) > 0;
            if (i + 1 - start == (S32)name.size() && text.compare(start, name.size(), name) == 0)
            {
                if (defines && start <= pos)
                {
                    local = start;
                }
                if (global < 0 && (luau ? defines : depth == 0))
                {
                    global = start;
                }
            }
            previous = wstring_to_utf8str(text.substr(start, i + 1 - start));
        }
        else if (c == '(' || c == '[' || c == '{')
        {
            ++depth;
            previous.clear();
        }
        else if (c == ')' || c == ']' || c == '}')
        {
            depth = llmax(depth - 1, 0);
            previous.clear();
            if (!luau && c == '}' && depth == 0 && i < pos)
            {
                local = -1; // that function ends before pos
            }
        }
        else if (!LLStringOps::isSpace(c))
        {
            previous.clear();
        }
    }
    return local >= 0 ? local : global;
}

// The bracket that belongs to the one at pos, or -1. Brackets in strings and comments do not count.
static S32 find_matching_bracket(const LLWString& text, S32 pos, bool luau)
{
    const S32 length = (S32)text.size();
    std::vector<S32> open;
    for (S32 i = 0; i < length; ++i)
    {
        const llwchar c = text[i];
        if (skip_string_or_comment(text, i, luau)) {}
        else if (c == '(' || c == '[' || c == '{')
        {
            open.push_back(i);
        }
        else if (c == ')' || c == ']' || c == '}')
        {
            const llwchar opening = (c == ')') ? '(' : (c == ']') ? '[' : '{';
            if (open.empty() || text[open.back()] != opening)
            {
                return -1; // they do not add up before this point
            }
            if (open.back() == pos || i == pos)
            {
                return (i == pos) ? open.back() : i;
            }
            open.pop_back();
        }
        if (i >= pos && open.empty())
        {
            break; // in a string or comment
        }
    }
    return -1;
}

void LLScriptEditor::goToDefinition()
{
    const LLWString text = getWText();
    const S32 length = (S32)text.size();
    S32 start = llclamp(mCursorPos, 0, length);
    S32 end = start;
    while (start > 0 && LLWStringUtil::isPartOfWord(text[start - 1]))
    {
        --start;
    }
    while (end < length && LLWStringUtil::isPartOfWord(text[end]))
    {
        ++end;
    }
    const S32 size = end - start;
    if (size == 0)
    {
        return;
    }

    S32 target = find_definition(text, text.substr(start, size), start, mLuauLanguage);
    if (target == start)
    {
        target = mJumpedFrom;
        if (target < 0 || target + size > length || text.compare(target, size, text, start, size) != 0)
        {
            return; // did not come from there, or the text was changed
        }
    }
    if (target >= 0)
    {
        mJumpedFrom = start;
        mIsSelecting = false;
        mSelectionStart = target;
        mSelectionEnd = target + size;
        setCursorPos(mSelectionEnd);
        needsScroll();
    }
}

bool LLScriptEditor::handleDoubleClick(S32 x, S32 y, MASK mask)
{
    if (mShowLineNumbers && x < UI_TEXTEDITOR_LINE_NUMBER_MARGIN)
    {
        return handleMouseDown(x, y, mask); // selects the line, not the word in it
    }
    const bool handled = LLTextEditor::handleDoubleClick(x, y, mask);
    // On a bracket, select up to the one it belongs to. The cursor stays at the clicked end, so the view does not move.
    if (const S32 clicked = llmin(mSelectionStart, mSelectionEnd); llabs(mSelectionEnd - mSelectionStart) == 1)
    {
        const S32 other = find_matching_bracket(getWText(), clicked, mLuauLanguage);
        if (other >= 0)
        {
            mSelectionStart = (other < clicked) ? other : other + 1;
            mSelectionEnd = (other < clicked) ? clicked + 1 : clicked;
            setCursorPos(mSelectionEnd);
            return handled;
        }
    }
    if (hasSelection() && !isBeingSearched())
    {
        const std::string word = getSelectionString();
        const LLWString wide_word = utf8str_to_wstring(word);
        if (std::all_of(wide_word.begin(), wide_word.end(), [](llwchar c) { return LLWStringUtil::isPartOfWord(c); }))
        {
            setHighlightWord(word, false, true);
            mWordMarked = true;
        }
    }
    return handled;
}
// </FS:Trish>

void LLScriptEditor::drawSelectionBackground()
{
    // Draw selection even if we don't have keyboard focus for search/replace
    if( hasSelection() && !mLineInfoList.empty())
    {
        std::vector<LLRect> selection_rects = getSelectionRects();

        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        const LLColor4& color = mReadOnly ? mReadOnlyFgColor : mFgColor;
        F32 alpha = hasFocus() ? 0.7f : 0.3f;
        alpha *= getDrawContext().mAlpha;
        // We want to shift the color to something readable but distinct
        LLColor4 selection_color((1.f + color.mV[VRED]) * 0.5f,
                                 (1.f + color.mV[VGREEN]) * 0.5f,
                                 (1.f + color.mV[VBLUE]) * 0.5f,
                                 alpha);
        LLRect content_display_rect = getVisibleDocumentRect();

        for (std::vector<LLRect>::iterator rect_it = selection_rects.begin();
             rect_it != selection_rects.end();
             ++rect_it)
        {
            LLRect selection_rect = *rect_it;
            selection_rect.translate(mVisibleTextRect.mLeft - content_display_rect.mLeft, mVisibleTextRect.mBottom - content_display_rect.mBottom);
            gl_rect_2d(selection_rect, selection_color);
        }
    }
}

// <FS:Ansariel> FIRE-20818: User-selectable font and size for script editor
//std::string LLScriptEditor::getScriptFontSize()
//{
//    static LLCachedControl<std::string> size_name(gSavedSettings, "LSLFontSizeName", "Monospace");
//    return size_name;
//}
//
//LLFontGL* LLScriptEditor::getScriptFont()
//{
//    std::string font_size_name = mUseDefaultFontSize ? "Monospace" : getScriptFontSize();
//    return LLFontGL::getFont(LLFontDescriptor("Monospace", font_size_name, 0));
//}
//
//void LLScriptEditor::onFontSizeChange()
//{
//    if (!mUseDefaultFontSize)
//    {
//        setFont(getScriptFont());
//        needsReflow();
//    }
//}
// </FS:Ansariel>

// <FS> Improved Home-key behavior
//virtual
void LLScriptEditor::startOfLine()
{
    const LLWString& text = getWText();
    const S32 line_start_pos = mCursorPos - getLineOffsetFromDocIndex(mCursorPos);

    S32 line_end_pos;
    S32 line = getLineNumFromDocIndex(mCursorPos);
    S32 num_lines = getLineCount();
    if (line + 1 >= num_lines)
    {
        line_end_pos = getLength();
    }
    else
    {
        line_end_pos = getLineStart(line + 1) - 1;
    }

    S32 trimmed_line_start_pos = line_start_pos;
    while (trimmed_line_start_pos < line_end_pos && LLStringOps::isSpace(text[trimmed_line_start_pos]))
    {
        ++trimmed_line_start_pos;
    }

    if (mCursorPos != trimmed_line_start_pos || mCursorPos == line_start_pos)
    {
        setCursorPos(trimmed_line_start_pos);
    }
    else if (mCursorPos == trimmed_line_start_pos)
    {
        setCursorPos(line_start_pos);
    }
}
// </FS>

// <FS:Ansariel> Show keyword help on F1
bool LLScriptEditor::handleKeyHere(KEY key, MASK mask)
{
    if (key == KEY_F1 && mask == MASK_NONE)
    {
        if (LLScriptEdCore* parent = getParentByType<LLScriptEdCore>(); parent != nullptr)
        {
            parent->onBtnDynamicHelp();
            return true;
        }
    }

    // <FS:Trish> Ctrl+/ comments lines out and back in
    if (key == KEY_DIVIDE && mask == MASK_CONTROL && !getReadOnly())
    {
        toggleComment();
        return true;
    }

    // Alt+Up and Alt+Down move lines, with Shift they copy them
    if ((key == KEY_UP || key == KEY_DOWN) && (mask & ~MASK_SHIFT) == MASK_ALT && !getReadOnly())
    {
        moveLines(key == KEY_UP, mask & MASK_SHIFT);
        if (gMenuBarView)
        {
            gMenuBarView->resetMenuTrigger(); // this was not a tap on Alt to get to the menu
        }
        return true;
    }

    // Ctrl+Up and Ctrl+Down scroll by a line and leave the cursor where it is
    if ((key == KEY_UP || key == KEY_DOWN) && mask == MASK_CONTROL && getScrollContainer())
    {
        getScrollContainer()->handleScrollWheel(0, 0, key == KEY_UP ? -1 : 1);
        return true;
    }

    // Ctrl+Shift+K deletes lines
    if (key == 'K' && mask == (MASK_CONTROL | MASK_SHIFT) && !getReadOnly())
    {
        deleteLines();
        return true;
    }

    // Ctrl+Enter opens a line below this one, with Shift above it
    if (key == KEY_RETURN && (mask & ~MASK_SHIFT) == MASK_CONTROL && !getReadOnly())
    {
        openLine(mask & MASK_SHIFT);
        return true;
    }
    // </FS:Trish>

    return LLTextEditor::handleKeyHere(key, mask);
}
// </FS:Ansariel>

// <FS:Trish> Ctrl+wheel changes the font size
bool LLScriptEditor::handleScrollWheel(S32 x, S32 y, S32 clicks)
{
    return FSCommon::handleFontSizeWheel("FSScriptingFontSize", clicks) || LLTextEditor::handleScrollWheel(x, y, clicks);
}
// </FS:Trish>

// <FS:Trish> An opening bracket or a quote goes around the selection, which stays selected
bool LLScriptEditor::handleUnicodeCharHere(llwchar uni_char)
{
    static const std::string openers("([{\"");
    static const std::string closers(")]}\"");
    const size_t type = uni_char < 0x80 ? openers.find((char)uni_char) : std::string::npos;
    if (type == std::string::npos || getReadOnly() || !hasSelection())
    {
        return LLTextEditor::handleUnicodeCharHere(uni_char);
    }

    const S32 left = llmin(mSelectionStart, mSelectionEnd);
    const S32 right = llmax(mSelectionStart, mSelectionEnd);
    insert(right, LLWString(1, (llwchar)closers[type]), true, LLTextSegmentPtr());
    insert(left, LLWString(1, uni_char), false, LLTextSegmentPtr());
    mSelectionStart = left + 1;
    mSelectionEnd = right + 1;
    setCursorPos(right + 1);
    needsScroll();
    return true;
}
// </FS:Trish>

// <FS:Trish> Editing whole lines
// The lines the cursor or selection is in, without the line break after the last one
void LLScriptEditor::getSelectedLines(S32& start, S32& end) const
{
    const LLWString text = getWText();
    const S32 left = hasSelection() ? llmin(mSelectionStart, mSelectionEnd) : mCursorPos;
    S32 right = hasSelection() ? llmax(mSelectionStart, mSelectionEnd) : mCursorPos;
    if (right > left && text[right - 1] == '\n')
    {
        --right; // the selection ends before the first character of a line, which doesn't count
    }
    const size_t before = left > 0 ? text.rfind('\n', left - 1) : LLWString::npos;
    const size_t after = text.find('\n', right);
    start = before == LLWString::npos ? 0 : (S32)before + 1;
    end = after == LLWString::npos ? (S32)text.size() : (S32)after;
}

// In one step for undo. Set the cursor or selection afterwards.
void LLScriptEditor::replaceLines(S32 start, S32 end, const LLWString& text)
{
    deselect();
    if (end > start)
    {
        remove(start, end - start, !text.empty());
    }
    if (!text.empty())
    {
        insert(start, text, false, LLTextSegmentPtr());
    }
}

void LLScriptEditor::moveLines(bool up, bool copy)
{
    S32 start, end;
    getSelectedLines(start, end);
    const LLWString text = getWText();
    const LLWString lines = text.substr(start, end - start);
    const LLWString line_break(1, '\n');
    const bool selected = hasSelection();
    const S32 selection_start = mSelectionStart;
    const S32 selection_end = mSelectionEnd;
    const S32 cursor = mCursorPos;
    S32 delta = 0;

    if (copy)
    {
        replaceLines(end, end, line_break + lines);
        delta = up ? 0 : end - start + 1;
    }
    else if (up)
    {
        if (start == 0)
        {
            return;
        }
        const size_t before = start > 1 ? text.rfind('\n', start - 2) : LLWString::npos;
        const S32 other = before == LLWString::npos ? 0 : (S32)before + 1;
        replaceLines(other, end, lines + line_break + text.substr(other, start - 1 - other));
        delta = other - start;
    }
    else
    {
        if (end >= (S32)text.size())
        {
            return;
        }
        const size_t after = text.find('\n', end + 1);
        const S32 other = after == LLWString::npos ? (S32)text.size() : (S32)after;
        replaceLines(start, other, text.substr(end + 1, other - end - 1) + line_break + lines);
        delta = other - end;
    }

    if (selected)
    {
        mSelectionStart = llmin(selection_start + delta, (S32)getLength());
        mSelectionEnd = llmin(selection_end + delta, (S32)getLength());
    }
    setCursorPos(llmin(cursor + delta, (S32)getLength()));
    needsScroll();
}

// A new line above or below, indented like this one, wherever the cursor is in it
void LLScriptEditor::openLine(bool above)
{
    S32 start, end;
    getSelectedLines(start, end);
    const LLWString text = getWText();
    S32 indent = 0;
    while (start + indent < end && text[start + indent] == ' ')
    {
        ++indent;
    }
    if (!above && end > start && text[end - 1] == '{')
    {
        indent += 4; // as after Enter
    }

    deselect();
    const LLWString spaces(indent, (llwchar)' ');
    const LLWString line_break(1, (llwchar)'\n');
    insert(above ? start : end, above ? spaces + line_break : line_break + spaces, false, LLTextSegmentPtr());
    setCursorPos(above ? start + indent : end + 1 + indent);
    needsScroll();
}

void LLScriptEditor::deleteLines()
{
    S32 start, end;
    getSelectedLines(start, end);
    if (end < (S32)getLength())
    {
        ++end; // with the line break after them
    }
    else if (start > 0)
    {
        --start; // the last line goes with the line break before it
    }
    replaceLines(start, end, LLWString());
    setCursorPos(start);
    needsScroll();
}

void LLScriptEditor::toggleComment()
{
    S32 start, end;
    getSelectedLines(start, end);
    const bool selected = hasSelection();
    const S32 to_end = end - mCursorPos;

    const LLWString token = utf8str_to_wstring(mLuauLanguage ? "--" : "//");
    const LLWString old_text = getWText().substr(start, end - start);

    std::vector<LLWString> lines(1);
    for (llwchar c : old_text)
    {
        if (c == '\n')
        {
            lines.emplace_back();
        }
        else
        {
            lines.back() += c;
        }
    }

    // Comments go at the indentation of the line that has the least. Blank lines don't count.
    const LLWString blanks = utf8str_to_wstring(" \t");
    size_t indent = LLWString::npos;
    bool all_commented = true;
    for (const LLWString& line : lines)
    {
        const size_t first = line.find_first_not_of(blanks);
        if (first != LLWString::npos)
        {
            indent = llmin(indent, first);
            all_commented &= line.compare(first, token.size(), token) == 0;
        }
    }
    if (indent == LLWString::npos)
    {
        return;
    }

    LLWString new_text;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        LLWString& line = lines[i];
        const size_t first = line.find_first_not_of(blanks);
        if (first != LLWString::npos)
        {
            if (all_commented)
            {
                const size_t space = first + token.size();
                line.erase(first, token.size() + (space < line.size() && line[space] == ' ' ? 1 : 0));
            }
            else
            {
                line.insert(indent, token + utf8str_to_wstring(" "));
            }
        }
        if (i > 0)
        {
            new_text += '\n';
        }
        new_text += line;
    }

    replaceLines(start, end, new_text);
    const S32 new_end = start + (S32)new_text.size();
    if (selected)
    {
        mSelectionStart = start;
        mSelectionEnd = new_end;
        setCursorPos(new_end);
    }
    else
    {
        setCursorPos(llmax(start, new_end - to_end));
    }
    needsScroll();
}
// </FS:Trish>
