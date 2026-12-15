#if EDITOR

#include "UiAutomation.h"

#include "Engine.h"
#include "Input/Input.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstring>

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

namespace
{
    // The Add Node probe draws addon menus into a transparent full-viewport
    // window (EditorUIHookManager.cpp). Nothing in it can be clicked.
    const char* kProbeWindowName = "##AddNodeHookProbe";

    const float kTypeInterval = 1.0f / 40.0f;
    const float kRippleLife = 0.45f;

    float InterfaceScale()
    {
        const float scale = ImGui::GetIO().PolyphaseInterfaceScale;
        return scale > 0.0f ? scale : 1.0f;
    }

    std::string Lower(const std::string& text)
    {
        std::string out = text;
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return out;
    }

    bool ContainsNoCase(const std::string& haystack, const std::string& needle)
    {
        return Lower(haystack).find(Lower(needle)) != std::string::npos;
    }

    // Panel titles and buttons lead with an icon glyph and padding
    // ("<icon>  Input Tester"). Nobody types the glyph, so it goes.
    std::string TrimLabel(const char* begin, const char* end)
    {
        const char* first = begin;
        const char* last = end;
        auto isNoise = [](char c) { return (unsigned char)c >= 0x80 || std::isspace((unsigned char)c); };
        while (first < last && isNoise(*first)) ++first;
        while (last > first && isNoise(*(last - 1))) --last;
        if (first == last)
        {
            return std::string(begin, end);
        }
        return std::string(first, last);
    }

    float EaseInOut(float t)
    {
        return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f;
    }

    struct KeyPair
    {
        int32_t mEngine;
        ImGuiKey mImGui;
    };

    // A table, not a switch: some platforms give two of these the same code.
    ImGuiKey ToImGuiKey(int32_t engineKey)
    {
        static const KeyPair kKeys[] =
        {
            { POLYPHASE_KEY_TAB, ImGuiKey_Tab }, { POLYPHASE_KEY_LEFT, ImGuiKey_LeftArrow }, { POLYPHASE_KEY_RIGHT, ImGuiKey_RightArrow },
            { POLYPHASE_KEY_UP, ImGuiKey_UpArrow }, { POLYPHASE_KEY_DOWN, ImGuiKey_DownArrow }, { POLYPHASE_KEY_PAGE_UP, ImGuiKey_PageUp },
            { POLYPHASE_KEY_PAGE_DOWN, ImGuiKey_PageDown }, { POLYPHASE_KEY_HOME, ImGuiKey_Home }, { POLYPHASE_KEY_END, ImGuiKey_End },
            { POLYPHASE_KEY_INSERT, ImGuiKey_Insert }, { POLYPHASE_KEY_DELETE, ImGuiKey_Delete }, { POLYPHASE_KEY_BACKSPACE, ImGuiKey_Backspace },
            { POLYPHASE_KEY_SPACE, ImGuiKey_Space }, { POLYPHASE_KEY_ENTER, ImGuiKey_Enter }, { POLYPHASE_KEY_ESCAPE, ImGuiKey_Escape },
            { POLYPHASE_KEY_0, ImGuiKey_0 }, { POLYPHASE_KEY_1, ImGuiKey_1 }, { POLYPHASE_KEY_2, ImGuiKey_2 }, { POLYPHASE_KEY_3, ImGuiKey_3 },
            { POLYPHASE_KEY_4, ImGuiKey_4 }, { POLYPHASE_KEY_5, ImGuiKey_5 }, { POLYPHASE_KEY_6, ImGuiKey_6 }, { POLYPHASE_KEY_7, ImGuiKey_7 },
            { POLYPHASE_KEY_8, ImGuiKey_8 }, { POLYPHASE_KEY_9, ImGuiKey_9 },
            { POLYPHASE_KEY_A, ImGuiKey_A }, { POLYPHASE_KEY_B, ImGuiKey_B }, { POLYPHASE_KEY_C, ImGuiKey_C }, { POLYPHASE_KEY_D, ImGuiKey_D },
            { POLYPHASE_KEY_E, ImGuiKey_E }, { POLYPHASE_KEY_F, ImGuiKey_F }, { POLYPHASE_KEY_G, ImGuiKey_G }, { POLYPHASE_KEY_H, ImGuiKey_H },
            { POLYPHASE_KEY_I, ImGuiKey_I }, { POLYPHASE_KEY_J, ImGuiKey_J }, { POLYPHASE_KEY_K, ImGuiKey_K }, { POLYPHASE_KEY_L, ImGuiKey_L },
            { POLYPHASE_KEY_M, ImGuiKey_M }, { POLYPHASE_KEY_N, ImGuiKey_N }, { POLYPHASE_KEY_O, ImGuiKey_O }, { POLYPHASE_KEY_P, ImGuiKey_P },
            { POLYPHASE_KEY_Q, ImGuiKey_Q }, { POLYPHASE_KEY_R, ImGuiKey_R }, { POLYPHASE_KEY_S, ImGuiKey_S }, { POLYPHASE_KEY_T, ImGuiKey_T },
            { POLYPHASE_KEY_U, ImGuiKey_U }, { POLYPHASE_KEY_V, ImGuiKey_V }, { POLYPHASE_KEY_W, ImGuiKey_W }, { POLYPHASE_KEY_X, ImGuiKey_X },
            { POLYPHASE_KEY_Y, ImGuiKey_Y }, { POLYPHASE_KEY_Z, ImGuiKey_Z },
            { POLYPHASE_KEY_F1, ImGuiKey_F1 }, { POLYPHASE_KEY_F2, ImGuiKey_F2 }, { POLYPHASE_KEY_F3, ImGuiKey_F3 }, { POLYPHASE_KEY_F4, ImGuiKey_F4 },
            { POLYPHASE_KEY_F5, ImGuiKey_F5 }, { POLYPHASE_KEY_F6, ImGuiKey_F6 }, { POLYPHASE_KEY_F7, ImGuiKey_F7 }, { POLYPHASE_KEY_F8, ImGuiKey_F8 },
            { POLYPHASE_KEY_F9, ImGuiKey_F9 }, { POLYPHASE_KEY_F10, ImGuiKey_F10 }, { POLYPHASE_KEY_F11, ImGuiKey_F11 }, { POLYPHASE_KEY_F12, ImGuiKey_F12 },
        };

        for (const KeyPair& pair : kKeys)
        {
            if (pair.mEngine == engineKey)
            {
                return pair.mImGui;
            }
        }
        return ImGuiKey_None;
    }

    int32_t ToEngineButton(int32_t button)
    {
        switch (button)
        {
        case 1: return MOUSE_RIGHT;
        case 2: return MOUSE_MIDDLE;
        default: return MOUSE_LEFT;
        }
    }

    // What a click at this point would land on. Windows are kept back to front.
    ImGuiWindow* TopWindowAt(const ImVec2& point)
    {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        for (int i = g.Windows.Size - 1; i >= 0; --i)
        {
            ImGuiWindow* window = g.Windows[i];
            if (!window->Active || window->Hidden)
                continue;
            if (window->Flags & ImGuiWindowFlags_NoMouseInputs)
                continue;
            if (!window->OuterRectClipped.Contains(point))
                continue;
            return window;
        }
        return nullptr;
    }
}

// ---------------------------------------------------------------------------
// Platform entry points
// ---------------------------------------------------------------------------

bool UiAutomation_OwnsInput()
{
    return UiAutomation::Get()->OwnsInput();
}

void UiAutomation_RequestAbort()
{
    UiAutomation::Get()->RequestAbortFromPlatform();
}

void UiAutomation_InputTick()
{
    UiAutomation::Get()->InputTick();
}

UiAutomation* UiAutomation::Get()
{
    static UiAutomation sInstance;
    return &sInstance;
}

// ---------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------

void UiAutomation::RequestCapture(int32_t frames)
{
    mCaptureFrames = std::max(mCaptureFrames, frames);
}

void UiAutomation::BeginFrame()
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (ctx == nullptr)
        return;

    // Readers see the list between two BeginFrames: the REST tick at the end of
    // the frame that filled it, and the input tick at the start of the next.
    mItems.clear();
    mItemIndex.clear();

    mHookActive = mCaptureFrames > 0;
    if (mCaptureFrames > 0)
    {
        --mCaptureFrames;
    }
    ctx->TestEngineHookItems = mHookActive;
}

void UiAutomation::OnItemAdd(ImGuiContext* ctx, uint32_t id, const ImRect& bb, const ImGuiLastItemData* data)
{
    if (!mHookActive || ctx == nullptr || id == 0)
        return;

    ImGuiWindow* window = ctx->CurrentWindow;
    if (window == nullptr || strcmp(window->Name, kProbeWindowName) == 0)
        return;

    const bool isWindow = (data == nullptr && id == window->ID);

    ImRect rect = bb;
    bool visible = !window->Hidden;
    if (!isWindow)
    {
        visible = visible && bb.Overlaps(window->ClipRect);
        if (visible)
        {
            // Aim at the part that shows, so a row half under a scroll edge
            // still gets a click that lands.
            rect.ClipWith(window->ClipRect);
        }
    }

    const float scale = InterfaceScale();

    size_t index = 0;
    auto it = mItemIndex.find(id);
    if (it == mItemIndex.end())
    {
        index = mItems.size();
        mItems.emplace_back();
        mItemIndex[id] = index;
    }
    else
    {
        index = it->second;
    }

    UiItem& item = mItems[index];
    item.mId = id;
    item.mWindow = window->Name;
    item.mWindowId = window->ID;
    item.mWindowFlags = (uint32_t)window->Flags;
    item.mMinX = rect.Min.x * scale;
    item.mMinY = rect.Min.y * scale;
    item.mMaxX = rect.Max.x * scale;
    item.mMaxY = rect.Max.y * scale;
    item.mVisible = visible;
    item.mHasRect = true;
    item.mIsWindow = isWindow;
    item.mDisabled = (data != nullptr) && (data->InFlags & ImGuiItemFlags_Disabled) != 0;
}

void UiAutomation::OnItemInfo(ImGuiContext* ctx, uint32_t id, const char* label, uint32_t statusFlags)
{
    if (!mHookActive || ctx == nullptr || label == nullptr)
        return;

    // Most widgets report after ItemAdd. A tab reports before it, so the entry
    // may have to start here and get its rect afterwards.
    size_t index = 0;
    auto it = mItemIndex.find(id);
    if (it == mItemIndex.end())
    {
        index = mItems.size();
        mItems.emplace_back();
        mItems[index].mId = id;
        mItemIndex[id] = index;
    }
    else
    {
        index = it->second;
    }

    UiItem& item = mItems[index];
    item.mStatusFlags |= statusFlags;

    // MenuItem reports twice, first for its inner Selectable(""). Keep the
    // label that has text.
    const char* labelEnd = item.mIsWindow ? label + strlen(label) : ImGui::FindRenderedTextEnd(label);
    if (labelEnd == label)
        return;

    item.mLabel = TrimLabel(label, labelEnd);
    item.mHasInfo = true;
}

bool UiAutomation::IsItemCovered(const UiItem& item) const
{
    ImGuiWindow* itemWindow = ImGui::FindWindowByID(item.mWindowId);
    if (itemWindow == nullptr)
        return true;

    // Nothing behind an open modal takes a click, wherever the modal sits.
    ImGuiWindow* modal = ImGui::GetTopMostPopupModal();
    if (modal != nullptr && !ImGui::IsWindowChildOf(itemWindow, modal, true))
        return true;

    const float scale = InterfaceScale();
    const ImVec2 center((item.mMinX + item.mMaxX) * 0.5f / scale, (item.mMinY + item.mMaxY) * 0.5f / scale);

    ImGuiWindow* top = TopWindowAt(center);
    if (top == nullptr)
        return true;

    return top->RootWindow != itemWindow->RootWindow;
}

const UiItem* UiAutomation::Resolve(const UiTarget& target, std::string& outError) const
{
    if (target.mId != 0)
    {
        auto it = mItemIndex.find(target.mId);
        if (it == mItemIndex.end())
        {
            outError = "No item with that id was drawn this frame";
            return nullptr;
        }
        const UiItem& item = mItems[it->second];
        if (!item.mVisible || IsItemCovered(item))
        {
            outError = "That item is scrolled out of view or covered";
            return nullptr;
        }
        return &item;
    }

    const std::string wanted = Lower(target.mLabel);
    std::vector<const UiItem*> exact;
    std::vector<const UiItem*> partial;

    for (const UiItem& item : mItems)
    {
        if (!item.mHasInfo || !item.mHasRect || item.mIsWindow || item.mLabel.empty())
            continue;
        if (!target.mWindow.empty() && !ContainsNoCase(item.mWindow, target.mWindow))
            continue;

        const std::string label = Lower(item.mLabel);
        if (label == wanted)
        {
            exact.push_back(&item);
        }
        else if (label.find(wanted) != std::string::npos)
        {
            partial.push_back(&item);
        }
    }

    // A clipped item returns before it reports a label, so a row scrolled out
    // of a list looks the same as one that doesn't exist.
    // Part of a label only when asked for. Falling back to it quietly sent a
    // click meant for a menu item that hadn't opened yet to a log line that
    // happened to contain the word.
    const std::vector<const UiItem*>& found = (exact.empty() && target.mPartial) ? partial : exact;
    if (found.empty())
    {
        outError = "Nothing labelled '" + target.mLabel + "' is showing. It may be scrolled out of view or inside a closed menu";
        return nullptr;
    }

    std::vector<const UiItem*> usable;
    for (const UiItem* item : found)
    {
        if (item->mVisible && !IsItemCovered(*item))
        {
            usable.push_back(item);
        }
    }
    if (usable.empty())
    {
        outError = "'" + target.mLabel + "' is drawn but scrolled out of view or covered by another window";
        return nullptr;
    }

    if (target.mIndex >= 0)
    {
        if (target.mIndex < (int32_t)usable.size())
        {
            return usable[target.mIndex];
        }
        outError = "'" + target.mLabel + "' has only " + std::to_string(usable.size()) + " matches";
        return nullptr;
    }

    if (usable.size() > 1 && !target.mPreferWindow.empty())
    {
        std::vector<const UiItem*> narrowed;
        for (const UiItem* item : usable)
        {
            if (ContainsNoCase(item->mWindow, target.mPreferWindow))
            {
                narrowed.push_back(item);
            }
        }
        if (!narrowed.empty())
        {
            usable = narrowed;
        }
    }

    if (usable.size() > 1)
    {
        std::vector<const UiItem*> popups;
        for (const UiItem* item : usable)
        {
            if (item->mWindowFlags & ImGuiWindowFlags_Popup)
            {
                popups.push_back(item);
            }
        }
        if (!popups.empty())
        {
            usable = popups;
        }
    }

    if (usable.size() == 1 || target.mPreferLast)
    {
        return usable.back();
    }

    outError = "'" + target.mLabel + "' matches " + std::to_string(usable.size()) + " items, in:";
    for (const UiItem* item : usable)
    {
        outError += " [" + item->mWindow + "]";
    }
    outError += ". Add a window or an index";
    return nullptr;
}

// ---------------------------------------------------------------------------
// Synthetic input
// ---------------------------------------------------------------------------

void UiAutomation::PushMousePosition()
{
    // ImGui divides queued positions by the interface scale itself (imgui.cpp,
    // "Polyphase Hack"), so both sides take window pixels.
    ImGui::GetIO().AddMousePosEvent(mCursorX, mCursorY);
    INP_SetMousePosition((int32_t)mCursorX, (int32_t)mCursorY);
}

void UiAutomation::SetButton(int32_t button, bool down)
{
    if (button < 0 || button > 2 || mButtonsDown[button] == down)
        return;

    mButtonsDown[button] = down;
    ImGui::GetIO().AddMouseButtonEvent(button, down);
    if (down)
    {
        INP_SetMouseButton(ToEngineButton(button));
        mRipples.push_back({ mCursorX, mCursorY, 0.0f });
    }
    else
    {
        INP_ClearMouseButton(ToEngineButton(button));
    }
}

void UiAutomation::SetKey(int32_t engineKey, bool down)
{
    if (engineKey < 0)
        return;

    const ImGuiKey key = ToImGuiKey(engineKey);
    if (key != ImGuiKey_None)
    {
        ImGui::GetIO().AddKeyEvent(key, down);
    }

    auto it = std::find(mKeysDown.begin(), mKeysDown.end(), engineKey);
    if (down)
    {
        INP_SetKey(engineKey);
        if (it == mKeysDown.end())
        {
            mKeysDown.push_back(engineKey);
        }
    }
    else
    {
        INP_ClearKey(engineKey);
        if (it != mKeysDown.end())
        {
            mKeysDown.erase(it);
        }
    }
}

void UiAutomation::SetModifiers(bool ctrl, bool shift, bool alt, bool down)
{
    // The ImGuiMod_ keys, not LeftShift and friends: the Win32 backend lets go
    // of a Shift key the real keyboard isn't holding.
    ImGuiIO& io = ImGui::GetIO();
    if (ctrl && mCtrlDown != down)
    {
        mCtrlDown = down;
        io.AddKeyEvent(ImGuiMod_Ctrl, down);
        down ? INP_SetKey(POLYPHASE_KEY_CONTROL_L) : INP_ClearKey(POLYPHASE_KEY_CONTROL_L);
    }
    if (shift && mShiftDown != down)
    {
        mShiftDown = down;
        io.AddKeyEvent(ImGuiMod_Shift, down);
        down ? INP_SetKey(POLYPHASE_KEY_SHIFT_L) : INP_ClearKey(POLYPHASE_KEY_SHIFT_L);
    }
    if (alt && mAltDown != down)
    {
        mAltDown = down;
        io.AddKeyEvent(ImGuiMod_Alt, down);
        down ? INP_SetKey(POLYPHASE_KEY_ALT_L) : INP_ClearKey(POLYPHASE_KEY_ALT_L);
    }
}

void UiAutomation::ReleaseHeldInput()
{
    if (ImGui::GetCurrentContext() == nullptr)
        return;

    for (int32_t button = 0; button < 3; ++button)
    {
        SetButton(button, false);
    }
    while (!mKeysDown.empty())
    {
        SetKey(mKeysDown.back(), false);
    }
    SetModifiers(true, true, true, false);
}

void UiAutomation::TakeOwnership()
{
    if (mOwned)
        return;

    // Start from where the real pointer is, so the first move doesn't jump.
    int32_t x = 0;
    int32_t y = 0;
    INP_GetMousePosition(x, y);
    mCursorX = (float)x;
    mCursorY = (float)y;
    mOwned = true;
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void UiAutomation::Enqueue(const UiAction& action)
{
    mQueue.push_back(action);
}

void UiAutomation::BuildMenuActions(const std::vector<std::string>& path, float timeout, std::vector<UiAction>& out)
{
    UiAction menu;
    menu.mType = UiActionType::Menu;
    menu.mPath = path;
    menu.mTimeout = timeout;
    out.push_back(menu);
}

// One level of the path at a time: find it, travel, rest, click. Phases 0-2
// are the pointer's, 10-12 the click's, and then the next level starts at 0.
//
// A menu can shut between two levels for reasons that have nothing to do with
// the script (another window taking focus as the editor starts up is one).
// The next level then never appears, so rather than fail, the walk starts
// again from the menu bar, twice at most.
bool UiAutomation::StepMenu(UiAction& action, float deltaTime)
{
    if (action.mPathIndex >= (int32_t)action.mPath.size())
        return true;

    UiTarget target;
    target.mLabel = action.mPath[action.mPathIndex];
    if (action.mPathIndex == 0)
    {
        target.mPreferWindow = "##MainMenuBar";
    }
    else
    {
        // Each level opens a newer popup, drawn after the ones before it.
        target.mPreferLast = true;
    }

    if (action.mPhase < 10)
    {
        const bool canRetry = action.mPathIndex > 0 && action.mMenuRetries < 2;
        if (canRetry && action.mPhase == 0 && action.mWaited > std::min(action.mTimeout, 1.2f))
        {
            ++action.mMenuRetries;
            action.mPathIndex = 0;
            action.mWaited = 0.0f;
            action.mRetargets = 0;
            SetPhase(action, 0);
            return false;
        }

        // Out of tries on a submenu level. Say what the menu did hold: "not
        // found" alone doesn't tell a renamed item from a menu that never opened.
        // (One tick early, or the pointer step below gives its own plainer error.)
        if (action.mPathIndex > 0 && action.mPhase == 0 && action.mWaited + deltaTime > action.mTimeout)
        {
            const std::string& parent = action.mPath[action.mPathIndex - 1];
            bool parentOpen = false;
            std::string shown;
            int count = 0;
            for (const UiItem& item : mItems)
            {
                if (!item.mHasInfo || item.mLabel.empty())
                    continue;
                if (Lower(item.mLabel) == Lower(parent) && (item.mStatusFlags & ImGuiItemStatusFlags_Opened))
                {
                    parentOpen = true;
                }
                if (item.mWindow.rfind("##Menu_", 0) == 0 && count < 16)
                {
                    shown += (count++ == 0 ? "" : ", ") + item.mLabel;
                }
            }

            std::string error = "Menu item '" + target.mLabel + "' wasn't found. '" + parent + "' ";
            error += parentOpen ? "is open" : "did not open";
            error += shown.empty() ? ", and no menu is showing any items" : ". Showing: " + shown;
            Fail(error);
            return false;
        }

        bool failed = false;
        if (StepPointerTo(action, target, deltaTime, failed))
        {
            SetPhase(action, 10);
        }
        return false;
    }

    if (action.mPhase == 10)
    {
        // Already open, from an earlier request or because the pointer
        // arriving opened it: pressing it again would close it.
        std::string unused;
        const UiItem* item = Resolve(target, unused);
        const bool open = item != nullptr && (item->mStatusFlags & ImGuiItemStatusFlags_Openable) &&
                          (item->mStatusFlags & ImGuiItemStatusFlags_Opened);
        if (open)
        {
            SetPhase(action, 12);
            return false;
        }
        SetButton(0, true);
        SetPhase(action, 11);
        return false;
    }

    if (action.mPhase == 11)
    {
        if (action.mTicks >= 2 && action.mTime >= 0.07f)
        {
            SetButton(0, false);
            SetPhase(action, 12);
        }
        return false;
    }

    if (action.mTicks >= 2 && action.mTime >= 0.09f)
    {
        ++action.mPathIndex;
        action.mWaited = 0.0f;
        action.mRetargets = 0;
        SetPhase(action, 0);
        return action.mPathIndex >= (int32_t)action.mPath.size();
    }
    return false;
}

void UiAutomation::Fail(const std::string& reason)
{
    mLastError = reason;
    mQueue.clear();
    ReleaseHeldInput();
}

void UiAutomation::Abort(const char* reason)
{
    Fail(reason != nullptr ? reason : "");
}

void UiAutomation::Release()
{
    mQueue.clear();
    ReleaseHeldInput();
    mOwned = false;
    mHoldLeft = 0.0f;
    mCursorPinned = false;
}

void UiAutomation::SetPhase(UiAction& action, int32_t phase)
{
    action.mPhase = phase;
    action.mTime = 0.0f;
    action.mTicks = 0;
}

// Phases base+0 (find the target), base+1 (travel), base+2 (rest on it). True
// once the cursor has rested on the target.
bool UiAutomation::StepPointerTo(UiAction& action, const UiTarget& target, float deltaTime, bool& outFailed)
{
    const int32_t base = (action.mPhase / 10) * 10;
    const int32_t step = action.mPhase - base;

    auto locate = [&](float& x, float& y, std::string& error) -> bool
    {
        if (target.mHasPoint)
        {
            x = target.mX;
            y = target.mY;
            return true;
        }
        if (!mHookActive)
        {
            error = "The UI registry isn't filling. Is the editor window drawing?";
            return false;
        }
        const UiItem* item = Resolve(target, error);
        if (item == nullptr)
        {
            return false;
        }
        x = (item->mMinX + item->mMaxX) * 0.5f;
        y = (item->mMinY + item->mMaxY) * 0.5f;
        return true;
    };

    if (step == 0)
    {
        float x = 0.0f;
        float y = 0.0f;
        std::string error;
        if (!locate(x, y, error))
        {
            action.mWaited += deltaTime;
            if (action.mWaited > action.mTimeout)
            {
                Fail(error);
                outFailed = true;
            }
            return false;
        }

        action.mFromX = mCursorX;
        action.mFromY = mCursorY;
        action.mToX = x;
        action.mToY = y;

        const float distance = std::sqrt((x - mCursorX) * (x - mCursorX) + (y - mCursorY) * (y - mCursorY));
        action.mDuration = distance < 2.0f ? 0.0f : std::min(0.75f, std::max(0.18f, distance / 1400.0f));
        SetPhase(action, base + 1);
        return false;
    }

    if (step == 1)
    {
        const float t = action.mDuration > 0.0f ? std::min(1.0f, action.mTime / action.mDuration) : 1.0f;
        const float eased = EaseInOut(t);
        mCursorX = action.mFromX + (action.mToX - action.mFromX) * eased;
        mCursorY = action.mFromY + (action.mToY - action.mFromY) * eased;
        if (t >= 1.0f)
        {
            SetPhase(action, base + 2);
        }
        return false;
    }

    // ImGui needs a frame with the pointer over an item before a press counts.
    if (action.mTicks < 3 || action.mTime < 0.08f)
    {
        return false;
    }

    // Hovering can move things: a menu opens, a row highlights and reflows.
    if (!target.mHasPoint)
    {
        float x = 0.0f;
        float y = 0.0f;
        std::string error;
        const bool found = locate(x, y, error);
        const bool moved = found && (std::fabs(x - action.mToX) > 3.0f || std::fabs(y - action.mToY) > 3.0f);
        if ((!found || moved) && action.mRetargets < 4)
        {
            ++action.mRetargets;
            action.mWaited = 0.0f;
            SetPhase(action, base);
            return false;
        }
    }
    return true;
}

// True when the action has finished. A failure empties the queue instead.
bool UiAutomation::StepAction(UiAction& action, float deltaTime)
{
    bool failed = false;

    switch (action.mType)
    {
    case UiActionType::Move:
    {
        return StepPointerTo(action, action.mTarget, deltaTime, failed);
    }

    case UiActionType::Click:
    {
        if (action.mPhase < 10)
        {
            if (StepPointerTo(action, action.mTarget, deltaTime, failed))
            {
                SetPhase(action, 10);
            }
            return false;
        }
        if (action.mPhase == 10)
        {
            // A menu left open by an earlier request, or one that opened as
            // the pointer arrived: pressing it again would close it.
            if (action.mSkipIfOpen)
            {
                std::string unused;
                const UiItem* item = Resolve(action.mTarget, unused);
                if (item != nullptr && (item->mStatusFlags & ImGuiItemStatusFlags_Openable) && (item->mStatusFlags & ImGuiItemStatusFlags_Opened))
                {
                    return true;
                }
            }
            SetButton(action.mButton, true);
            SetPhase(action, 11);
            return false;
        }
        if (action.mPhase == 11)
        {
            if (action.mTicks >= 2 && action.mTime >= 0.07f)
            {
                SetButton(action.mButton, false);
                ++action.mClicksDone;
                SetPhase(action, 12);
            }
            return false;
        }
        if (action.mTicks >= 2 && action.mTime >= 0.09f)
        {
            if (action.mClicksDone < action.mClicks)
            {
                SetPhase(action, 10);
                return false;
            }
            return true;
        }
        return false;
    }

    case UiActionType::Drag:
    {
        if (action.mPhase < 10)
        {
            if (StepPointerTo(action, action.mTarget, deltaTime, failed))
            {
                SetPhase(action, 10);
            }
            return false;
        }
        if (action.mPhase == 10)
        {
            SetButton(action.mButton, true);
            SetPhase(action, 11);
            return false;
        }
        if (action.mPhase == 11)
        {
            if (action.mTicks >= 2 && action.mTime >= 0.12f)
            {
                action.mWaited = 0.0f;
                action.mRetargets = 0;
                SetPhase(action, 20);
            }
            return false;
        }
        if (action.mPhase < 30)
        {
            if (StepPointerTo(action, action.mTargetTo, deltaTime, failed))
            {
                SetPhase(action, 30);
            }
            return false;
        }
        if (action.mPhase == 30)
        {
            if (action.mTicks >= 2 && action.mTime >= 0.12f)
            {
                SetButton(action.mButton, false);
                SetPhase(action, 31);
            }
            return false;
        }
        return action.mTicks >= 2 && action.mTime >= 0.08f;
    }

    case UiActionType::Scroll:
    {
        if (action.mPhase < 10)
        {
            if (!action.mTarget.IsSet() || StepPointerTo(action, action.mTarget, deltaTime, failed))
            {
                SetPhase(action, 10);
            }
            return false;
        }
        if (action.mPhase == 10)
        {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, action.mScroll);
            INP_SetScrollWheelDelta((int32_t)action.mScroll);
            SetPhase(action, 11);
            return false;
        }
        return action.mTicks >= 2 && action.mTime >= 0.1f;
    }

    case UiActionType::Type:
    {
        if (action.mPhase == 0)
        {
            while (action.mTime >= kTypeInterval && action.mTextPos < action.mText.size())
            {
                // One code point at a time: a lead byte and its continuations.
                size_t end = action.mTextPos + 1;
                while (end < action.mText.size() && ((unsigned char)action.mText[end] & 0xC0) == 0x80)
                {
                    ++end;
                }
                const std::string glyph = action.mText.substr(action.mTextPos, end - action.mTextPos);
                ImGui::GetIO().AddInputCharactersUTF8(glyph.c_str());
                action.mTextPos = end;
                action.mTime -= kTypeInterval;
            }
            if (action.mTextPos >= action.mText.size())
            {
                SetPhase(action, 1);
            }
            return false;
        }
        return action.mTicks >= 2 && action.mTime >= 0.1f;
    }

    case UiActionType::Key:
    {
        if (action.mPhase == 0)
        {
            SetModifiers(action.mCtrl, action.mShift, action.mAlt, true);
            SetPhase(action, 1);
            return false;
        }
        if (action.mPhase == 1)
        {
            SetKey(action.mKey, true);
            SetPhase(action, 2);
            return false;
        }
        if (action.mPhase == 2)
        {
            // mSeconds holds the key down, for a game that reads it every frame.
            if (action.mTicks >= 2 && action.mTime >= std::max(0.05f, action.mSeconds))
            {
                SetKey(action.mKey, false);
                SetPhase(action, 3);
            }
            return false;
        }
        if (action.mPhase == 3)
        {
            SetModifiers(action.mCtrl, action.mShift, action.mAlt, false);
            SetPhase(action, 4);
            return false;
        }
        return action.mTicks >= 2 && action.mTime >= 0.05f;
    }

    case UiActionType::Wait:
    {
        return action.mTime >= action.mSeconds;
    }

    case UiActionType::WaitFor:
    {
        std::string error = "The UI registry isn't filling. Is the editor window drawing?";
        if (mHookActive && Resolve(action.mTarget, error) != nullptr)
        {
            return true;
        }
        action.mWaited += deltaTime;
        if (action.mWaited > action.mTimeout)
        {
            Fail(error);
        }
        return false;
    }

    case UiActionType::Menu:
    {
        return StepMenu(action, deltaTime);
    }

    case UiActionType::Caption:
    {
        if (action.mPhase == 0)
        {
            SetCaption(action.mText, action.mSeconds);
            if (!action.mBlocking)
            {
                return true;
            }
            SetPhase(action, 1);
            return false;
        }
        return action.mTime >= action.mSeconds;
    }

    case UiActionType::Highlight:
    {
        if (action.mPhase == 0)
        {
            std::string error = "The UI registry isn't filling. Is the editor window drawing?";
            const UiItem* item = mHookActive ? Resolve(action.mTarget, error) : nullptr;
            if (item == nullptr)
            {
                action.mWaited += deltaTime;
                if (action.mWaited > action.mTimeout)
                {
                    Fail(error);
                }
                return false;
            }

            mHighlightId = item->mId;
            mHighlightRect[0] = item->mMinX;
            mHighlightRect[1] = item->mMinY;
            mHighlightRect[2] = item->mMaxX;
            mHighlightRect[3] = item->mMaxY;
            mHighlightLeft = action.mSeconds;
            mHighlightAge = 0.0f;
            if (!action.mBlocking)
            {
                return true;
            }
            SetPhase(action, 1);
            return false;
        }
        return action.mTime >= action.mSeconds;
    }

    case UiActionType::Chapter:
    {
        mChapters.push_back({ mTimelineTime, action.mText });
        return true;
    }

    case UiActionType::Call:
    {
        if (!action.mCall)
        {
            return true;
        }
        std::string error;
        const bool done = action.mCall(deltaTime, error);
        if (!error.empty())
        {
            Fail(error);
            return false;
        }
        return done;
    }
    }

    return true;
}

// ---------------------------------------------------------------------------
// Timeline, captions
// ---------------------------------------------------------------------------

void UiAutomation::BeginTimeline()
{
    mTimelineActive = true;
    mTimelineTime = 0.0;
    mCaptions.clear();
    mChapters.clear();
    mCaptionShowing = false;
    mCaptionLeft = -1.0f;
    mHighlightLeft = 0.0f;
}

void UiAutomation::EndTimeline()
{
    SetCaption("", 0.0f);
    mTimelineActive = false;
    mHighlightLeft = 0.0f;
}

void UiAutomation::SetCaption(const std::string& text, float seconds)
{
    if (mCaptionShowing && !mCaptions.empty())
    {
        mCaptions.back().mEnd = mTimelineTime;
    }
    mCaptionShowing = !text.empty();
    mCaptionLeft = seconds > 0.0f ? seconds : -1.0f;
    if (mCaptionShowing)
    {
        mCaptions.push_back({ mTimelineTime, -1.0, text });
    }
}

void UiAutomation::InputTick()
{
    if (ImGui::GetCurrentContext() == nullptr)
        return;

    float deltaTime = GetEngineState()->mRealDeltaTime;
    if (deltaTime <= 0.0f)
    {
        deltaTime = 1.0f / 60.0f;
    }
    deltaTime = std::min(deltaTime, 0.1f);

    if (mAbortRequested)
    {
        mAbortRequested = false;
        if (mOwned)
        {
            Abort("Stopped with Escape");
            mHoldLeft = 0.0f;
        }
    }

    if (mTimelineActive)
    {
        mTimelineTime += deltaTime;
    }
    if (mCaptionShowing && mCaptionLeft > 0.0f)
    {
        mCaptionLeft -= deltaTime;
        if (mCaptionLeft <= 0.0f)
        {
            SetCaption("", 0.0f);
        }
    }
    if (mHighlightLeft > 0.0f)
    {
        mHighlightLeft -= deltaTime;
        mHighlightAge += deltaTime;

        // Follow the item if it moves: a panel scrolls, a window is dragged.
        RequestCapture(30);
        auto it = mItemIndex.find(mHighlightId);
        if (mHookActive && it != mItemIndex.end() && mItems[it->second].mHasRect)
        {
            const UiItem& item = mItems[it->second];
            mHighlightRect[0] = item.mMinX;
            mHighlightRect[1] = item.mMinY;
            mHighlightRect[2] = item.mMaxX;
            mHighlightRect[3] = item.mMaxY;
        }
    }

    if (!mQueue.empty())
    {
        TakeOwnership();
        RequestCapture(30);
        mHoldLeft = mHoldSeconds;

        // The pointer's position has to be in ImGui's queue BEFORE any button
        // or key the step below adds. The Win32 backend, when the window has
        // focus and the real pointer is outside it, queues the real position
        // at the top of every frame; ImGui then applies events in order and
        // stops at the first position change that follows a button change.
        // Position after button meant: real position, press, stop, and the
        // click landed wherever the real pointer was. On empty space that
        // clears focus and shuts every open menu.
        PushMousePosition();

        UiAction& action = mQueue.front();
        ++action.mTicks;
        action.mTime += deltaTime;

        // A failure clears the queue, taking this action with it.
        const bool done = StepAction(action, deltaTime);
        if (done && !mQueue.empty())
        {
            mQueue.pop_front();
            ++mCompleted;
        }
    }
    else if (mOwned)
    {
        mHoldLeft -= deltaTime;
        if (mHoldLeft <= 0.0f)
        {
            ReleaseHeldInput();
            mOwned = false;
        }
    }

    // Every frame, because the platform backend queues the real pointer's
    // position ahead of this and the last position in the queue wins. Again
    // here for a step that moved the pointer; a duplicate is dropped by ImGui.
    if (mOwned)
    {
        PushMousePosition();
    }
}

// ---------------------------------------------------------------------------
// Cursor overlay
// ---------------------------------------------------------------------------

void UiAutomation::DrawOverlay()
{
    if (ImGui::GetCurrentContext() == nullptr)
        return;

    ImDrawList* drawList = ImGui::GetForegroundDrawList();
    DrawHighlight(drawList);
    DrawCaption(drawList);
    DrawCursor(drawList);

    // One line per frame of what ImGui made of the input, while a script has
    // the pointer. Read back through GetTrace when a click lands and nothing
    // happens: asking from outside every frame changes what is being measured.
    if (mOwned)
    {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        char line[320];
        snprintf(line, sizeof(line), "f%d pos=%d,%d down=%d%d%d clicked=%d owned=%d hov=[%s] hovId=%08X nav=[%s] popups=%d active=%08X queue=%d",
                 g.FrameCount, (int)g.IO.MousePos.x, (int)g.IO.MousePos.y,
                 g.IO.MouseDown[0] ? 1 : 0, g.IO.MouseDown[1] ? 1 : 0, g.IO.MouseDown[2] ? 1 : 0,
                 g.IO.MouseClicked[0] ? 1 : 0, g.IO.MouseDownOwned[0] ? 1 : 0,
                 g.HoveredWindow != nullptr ? g.HoveredWindow->Name : "",
                 g.HoveredId,
                 g.NavWindow != nullptr ? g.NavWindow->Name : "",
                 g.OpenPopupStack.Size, g.ActiveId, g.InputEventsQueue.Size);
        mTrace.push_back(line);
        if (mTrace.size() > 240)
        {
            mTrace.pop_front();
        }
    }
}

void UiAutomation::DrawHighlight(ImDrawList* drawList)
{
    if (mHighlightLeft <= 0.0f)
        return;

    const float scale = InterfaceScale();
    const float size = ImGui::GetFontSize() / 13.0f;

    // A slow pulse, and a short fade at each end so it doesn't pop.
    const float fade = std::min(1.0f, std::min(mHighlightAge / 0.15f, mHighlightLeft / 0.25f));
    const float pulse = 0.75f + 0.25f * std::sin(mHighlightAge * 6.0f);
    const float pad = 5.0f * size;

    const ImVec2 min(mHighlightRect[0] / scale - pad, mHighlightRect[1] / scale - pad);
    const ImVec2 max(mHighlightRect[2] / scale + pad, mHighlightRect[3] / scale + pad);

    drawList->AddRectFilled(min, max, IM_COL32(255, 190, 40, (int)(38.0f * fade)), 6.0f * size);
    drawList->AddRect(min, max, IM_COL32(255, 190, 40, (int)(255.0f * fade * pulse)), 6.0f * size, 0, 2.5f * size);
}

void UiAutomation::DrawCaption(ImDrawList* drawList)
{
    if (!mCaptionShowing || mCaptions.empty())
        return;

    const std::string& text = mCaptions.back().mText;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize() * 1.5f;
    const float unit = ImGui::GetFontSize() / 13.0f;

    const float wrapWidth = std::min(display.x * 0.7f, 900.0f * unit);
    const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, wrapWidth, text.c_str());

    const ImVec2 padding(18.0f * unit, 12.0f * unit);
    const ImVec2 boxSize(textSize.x + padding.x * 2.0f, textSize.y + padding.y * 2.0f);
    const ImVec2 boxMin((display.x - boxSize.x) * 0.5f, display.y - boxSize.y - 56.0f * unit);
    const ImVec2 boxMax(boxMin.x + boxSize.x, boxMin.y + boxSize.y);

    drawList->AddRectFilled(boxMin, boxMax, IM_COL32(14, 14, 18, 230), 8.0f * unit);
    drawList->AddRect(boxMin, boxMax, IM_COL32(255, 255, 255, 40), 8.0f * unit);
    drawList->AddText(font, fontSize, ImVec2(boxMin.x + padding.x, boxMin.y + padding.y),
                      IM_COL32(255, 255, 255, 255), text.c_str(), nullptr, wrapWidth);
}

void UiAutomation::DrawCursor(ImDrawList* drawList)
{
    const float deltaTime = ImGui::GetIO().DeltaTime;
    for (size_t i = 0; i < mRipples.size();)
    {
        mRipples[i].mAge += deltaTime;
        if (mRipples[i].mAge >= kRippleLife)
        {
            mRipples.erase(mRipples.begin() + i);
            continue;
        }
        ++i;
    }

    const float scale = InterfaceScale();

    // Following the real pointer: ImGui already has where it is and what it
    // is pressing. A scripted pointer takes over whenever one is running.
    const bool following = mFollowMouse && !mOwned;
    ImVec2 tip(mCursorX / scale, mCursorY / scale);
    bool pressed = mButtonsDown[0] || mButtonsDown[1] || mButtonsDown[2];
    if (following)
    {
        ImGuiIO& io = ImGui::GetIO();
        if (!ImGui::IsMousePosValid(&io.MousePos))
            return;

        tip = io.MousePos;
        pressed = io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2];
        if (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2))
        {
            mRipples.push_back({ tip.x * scale, tip.y * scale, 0.0f });
        }
    }
    else if (!mOwned && !mCursorPinned)
    {
        return;
    }

    const float size = ImGui::GetFontSize() / 13.0f * 1.25f;

    for (const Ripple& ripple : mRipples)
    {
        const float t = ripple.mAge / kRippleLife;
        const ImVec2 center(ripple.mX / scale, ripple.mY / scale);
        const int alpha = (int)(220.0f * (1.0f - t));
        drawList->AddCircle(center, (6.0f + 22.0f * t) * size, IM_COL32(255, 190, 40, alpha), 32, 2.5f * size);
    }

    if (pressed)
    {
        drawList->AddCircleFilled(tip, 7.0f * size, IM_COL32(255, 190, 40, 150), 24);
    }

    // An arrow: a head triangle and a tail quad, since the fill has to be convex.
    auto at = [&](float x, float y) { return ImVec2(tip.x + x * size, tip.y + y * size); };

    const ImVec2 head[3] = { at(0.0f, 0.0f), at(0.0f, 16.0f), at(11.6f, 11.6f) };
    const ImVec2 tail[4] = { at(4.0f, 12.4f), at(6.8f, 18.6f), at(9.2f, 17.5f), at(6.5f, 11.6f) };
    const ImVec2 outline[7] =
    {
        at(0.0f, 0.0f), at(0.0f, 16.0f), at(4.0f, 12.4f), at(6.8f, 18.6f),
        at(9.2f, 17.5f), at(6.5f, 11.6f), at(11.6f, 11.6f),
    };

    const ImVec2 shadowOffset(1.5f * size, 2.0f * size);
    ImVec2 shadow[7];
    for (int i = 0; i < 7; ++i)
    {
        shadow[i] = ImVec2(outline[i].x + shadowOffset.x, outline[i].y + shadowOffset.y);
    }
    drawList->AddPolyline(shadow, 7, IM_COL32(0, 0, 0, 70), ImDrawFlags_Closed, 2.5f * size);

    drawList->AddConvexPolyFilled(head, 3, IM_COL32(255, 255, 255, 255));
    drawList->AddConvexPolyFilled(tail, 4, IM_COL32(255, 255, 255, 255));
    drawList->AddPolyline(outline, 7, IM_COL32(20, 20, 20, 255), ImDrawFlags_Closed, 1.4f * size);
}

#endif
