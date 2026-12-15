#pragma once

#if EDITOR

// Drives the editor's own UI: a per-frame registry of what ImGui drew (label,
// rect, window), a queue of pointer and keyboard actions played through a
// synthetic cursor, and the cursor overlay itself.
//
// Input goes two ways because the editor reads it two ways. Panels, menus and
// gizmos read ImGui's IO; the viewports read the engine's INP_* state. Every
// synthetic event is written to both.
//
// All coordinates here are window pixels, the same space as INP_GetMousePosition
// and the editor screenshot. ImGui works in window pixels / interface scale.

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct ImGuiContext;
struct ImDrawList;
struct ImRect;
struct ImGuiLastItemData;

// For the platform layers, which shouldn't need the class.
bool UiAutomation_OwnsInput();      // real mouse and keyboard are shut out
void UiAutomation_RequestAbort();   // the user pressed Escape while shut out
void UiAutomation_InputTick();      // after the OS pump, before anything reads input

struct UiItem
{
    uint32_t mId = 0;
    std::string mLabel;         // rendered text, icon glyphs and padding trimmed
    std::string mWindow;
    uint32_t mWindowId = 0;
    uint32_t mWindowFlags = 0;
    uint32_t mStatusFlags = 0;  // ImGuiItemStatusFlags
    float mMinX = 0.0f;
    float mMinY = 0.0f;
    float mMaxX = 0.0f;
    float mMaxY = 0.0f;
    bool mVisible = false;      // inside its window's clip rect
    bool mIsWindow = false;
    bool mDisabled = false;
    bool mHasInfo = false;
    bool mHasRect = false;
};

struct UiTarget
{
    bool mHasPoint = false;
    float mX = 0.0f;
    float mY = 0.0f;
    std::string mLabel;
    std::string mWindow;        // must be part of the item's window name
    std::string mPreferWindow;  // breaks a tie, never rules a match out
    uint32_t mId = 0;
    int32_t mIndex = -1;        // which match, when several are meant
    bool mPreferLast = false;   // the newest popup, for walking menus
    bool mPartial = false;      // the label may be part of the item's, not all of it

    bool IsSet() const { return mHasPoint || mId != 0 || !mLabel.empty(); }
};

enum class UiActionType
{
    Move,
    Click,
    Drag,
    Type,
    Key,
    Scroll,
    Wait,
    WaitFor,
    Menu,       // a walk from the menu bar, one click per level
    Caption,   // text along the bottom of the window; empty text clears it
    Highlight,  // a box drawn round a target
    Chapter,    // a named point on the timeline, drawn nowhere
    Call,       // editor code, run every tick until it says it is done
};

// Returns true when finished. Filling the error fails the whole queue.
typedef std::function<bool(float deltaTime, std::string& outError)> UiCallFunction;

struct UiCaption
{
    double mStart = 0.0;
    double mEnd = -1.0;     // -1 while it is still showing
    std::string mText;
};

struct UiChapter
{
    double mTime = 0.0;
    std::string mTitle;
};

struct UiAction
{
    UiActionType mType = UiActionType::Wait;
    UiTarget mTarget;
    UiTarget mTargetTo;         // drag destination
    int32_t mButton = 0;        // 0 left, 1 right, 2 middle
    int32_t mClicks = 1;
    std::string mText;
    int32_t mKey = -1;          // engine key code
    bool mCtrl = false;
    bool mShift = false;
    bool mAlt = false;
    float mSeconds = 0.0f;
    float mScroll = 0.0f;
    float mTimeout = 3.0f;      // how long a label may take to show up
    bool mSkipIfOpen = false;   // a menu that is already open isn't pressed again
    bool mBlocking = false;     // caption, highlight: hold the queue for mSeconds
    UiCallFunction mCall;
    std::vector<std::string> mPath;     // menu: "View", "Panels", "Timeline"
    int32_t mPathIndex = 0;
    int32_t mMenuRetries = 0;

    // Playback state.
    int32_t mPhase = 0;
    int32_t mTicks = 0;
    float mTime = 0.0f;
    float mWaited = 0.0f;
    float mFromX = 0.0f;
    float mFromY = 0.0f;
    float mToX = 0.0f;
    float mToY = 0.0f;
    float mDuration = 0.0f;
    int32_t mRetargets = 0;
    int32_t mClicksDone = 0;
    size_t mTextPos = 0;
};

class UiAutomation
{
public:

    static UiAutomation* Get();

    // ImGui test-engine hooks, forwarded from EditorUIHookManager.cpp.
    void OnItemAdd(ImGuiContext* ctx, uint32_t id, const ImRect& bb, const ImGuiLastItemData* data);
    void OnItemInfo(ImGuiContext* ctx, uint32_t id, const char* label, uint32_t statusFlags);

    void BeginFrame();      // right before ImGui::NewFrame
    void InputTick();
    void DrawOverlay();     // right before ImGui::Render

    // The registry costs a hook call per item, so it only fills while someone
    // has asked for it recently.
    void RequestCapture(int32_t frames = 120);
    bool IsRegistryReady() const { return mHookActive; }
    const std::vector<UiItem>& GetItems() const { return mItems; }
    bool IsItemCovered(const UiItem& item) const;

    // Null with a reason when nothing matches, or when several do.
    const UiItem* Resolve(const UiTarget& target, std::string& outError) const;

    void Enqueue(const UiAction& action);
    // "View", "Panels", "Timeline" as one action that clicks down the levels.
    static void BuildMenuActions(const std::vector<std::string>& path, float timeout, std::vector<UiAction>& out);
    void Abort(const char* reason);
    void Release();         // abort, hand input back and hide the cursor now

    bool IsBusy() const { return !mQueue.empty(); }
    bool OwnsInput() const { return mOwned; }
    uint32_t GetQueuedCount() const { return (uint32_t)mQueue.size(); }
    uint32_t GetCompletedCount() const { return mCompleted; }
    const std::string& GetLastError() const { return mLastError; }
    void ClearLastError() { mLastError.clear(); }
    void GetCursor(float& x, float& y) const { x = mCursorX; y = mCursorY; }

    // How long input stays ours after the last action, so a real mouse sitting
    // over the window can't close a menu between two requests.
    void SetHoldSeconds(float seconds) { mHoldSeconds = seconds; }
    float GetHoldSeconds() const { return mHoldSeconds; }

    // The timeline is what captions and chapters are timed against: seconds of
    // engine time since BeginTimeline, which is video time when a tutorial is
    // being rendered at a fixed step.
    void BeginTimeline();
    void EndTimeline();
    double GetTimelineTime() const { return mTimelineTime; }
    const std::vector<UiCaption>& GetCaptions() const { return mCaptions; }
    const std::vector<UiChapter>& GetChapters() const { return mChapters; }
    void SetCursorPinned(bool pinned) { mCursorPinned = pinned; }

    // Draw the cursor at the real pointer, with a ripple on each real click.
    // For recording, where the OS cursor isn't part of the captured frame.
    void SetFollowMouse(bool follow) { mFollowMouse = follow; }

    void RequestAbortFromPlatform() { mAbortRequested = true; }

    // The last few seconds of frames while a script had the pointer.
    const std::deque<std::string>& GetTrace() const { return mTrace; }

private:

    struct Ripple
    {
        float mX = 0.0f;
        float mY = 0.0f;
        float mAge = 0.0f;
    };

    bool StepAction(UiAction& action, float deltaTime);
    bool StepPointerTo(UiAction& action, const UiTarget& target, float deltaTime, bool& outFailed);
    bool StepMenu(UiAction& action, float deltaTime);
    void SetPhase(UiAction& action, int32_t phase);
    void Fail(const std::string& reason);

    void PushMousePosition();
    void SetButton(int32_t button, bool down);
    void SetKey(int32_t engineKey, bool down);
    void SetModifiers(bool ctrl, bool shift, bool alt, bool down);
    void ReleaseHeldInput();
    void TakeOwnership();

    std::vector<UiItem> mItems;
    std::unordered_map<uint32_t, size_t> mItemIndex;
    bool mHookActive = false;
    int32_t mCaptureFrames = 0;

    std::deque<UiAction> mQueue;
    uint32_t mCompleted = 0;
    std::string mLastError;

    bool mOwned = false;
    bool mAbortRequested = false;
    float mHoldSeconds = 2.0f;
    float mHoldLeft = 0.0f;
    bool mCursorPinned = false;
    bool mFollowMouse = false;

    float mCursorX = 0.0f;
    float mCursorY = 0.0f;
    bool mButtonsDown[3] = {};
    std::vector<int32_t> mKeysDown;
    bool mCtrlDown = false;
    bool mShiftDown = false;
    bool mAltDown = false;

    std::vector<Ripple> mRipples;
    std::deque<std::string> mTrace;

    void SetCaption(const std::string& text, float seconds);
    void DrawCaption(ImDrawList* drawList);
    void DrawHighlight(ImDrawList* drawList);
    void DrawCursor(ImDrawList* drawList);

    bool mTimelineActive = false;
    double mTimelineTime = 0.0;
    std::vector<UiCaption> mCaptions;
    std::vector<UiChapter> mChapters;
    bool mCaptionShowing = false;
    float mCaptionLeft = -1.0f;     // below zero: until the next caption

    uint32_t mHighlightId = 0;
    float mHighlightRect[4] = {};   // min x, min y, max x, max y, window pixels
    float mHighlightLeft = 0.0f;
    float mHighlightAge = 0.0f;
};

#endif
