#if EDITOR

#include "TutorialAuthor.h"
#include "UiAutomation.h"

#include "Input/Input.h"
#include "Input/InputMap.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace
{
    const char* kMainMenuBar = "##MainMenuBar";
    const char* kMenuPrefix = "##Menu_";

    // A press that travels further than this before release was a drag.
    const float kDragDistance = 12.0f;

    struct RecordedKey
    {
        ImGuiKey mImGui;
        int32_t mEngine;
    };

    // Keys worth a step on their own. Letters are only recorded with Ctrl.
    const RecordedKey kPlainKeys[] =
    {
        { ImGuiKey_Enter, POLYPHASE_KEY_ENTER }, { ImGuiKey_Tab, POLYPHASE_KEY_TAB }, { ImGuiKey_Escape, POLYPHASE_KEY_ESCAPE },
        { ImGuiKey_Delete, POLYPHASE_KEY_DELETE }, { ImGuiKey_LeftArrow, POLYPHASE_KEY_LEFT }, { ImGuiKey_RightArrow, POLYPHASE_KEY_RIGHT },
        { ImGuiKey_UpArrow, POLYPHASE_KEY_UP }, { ImGuiKey_DownArrow, POLYPHASE_KEY_DOWN }, { ImGuiKey_Home, POLYPHASE_KEY_HOME },
        { ImGuiKey_End, POLYPHASE_KEY_END },
        { ImGuiKey_F1, POLYPHASE_KEY_F1 }, { ImGuiKey_F2, POLYPHASE_KEY_F2 }, { ImGuiKey_F3, POLYPHASE_KEY_F3 }, { ImGuiKey_F4, POLYPHASE_KEY_F4 },
        { ImGuiKey_F5, POLYPHASE_KEY_F5 }, { ImGuiKey_F6, POLYPHASE_KEY_F6 }, { ImGuiKey_F7, POLYPHASE_KEY_F7 }, { ImGuiKey_F8, POLYPHASE_KEY_F8 },
        { ImGuiKey_F9, POLYPHASE_KEY_F9 }, { ImGuiKey_F10, POLYPHASE_KEY_F10 }, { ImGuiKey_F11, POLYPHASE_KEY_F11 }, { ImGuiKey_F12, POLYPHASE_KEY_F12 },
    };

    const RecordedKey kLetterKeys[] =
    {
        { ImGuiKey_A, POLYPHASE_KEY_A }, { ImGuiKey_B, POLYPHASE_KEY_B }, { ImGuiKey_C, POLYPHASE_KEY_C }, { ImGuiKey_D, POLYPHASE_KEY_D },
        { ImGuiKey_E, POLYPHASE_KEY_E }, { ImGuiKey_F, POLYPHASE_KEY_F }, { ImGuiKey_G, POLYPHASE_KEY_G }, { ImGuiKey_H, POLYPHASE_KEY_H },
        { ImGuiKey_I, POLYPHASE_KEY_I }, { ImGuiKey_J, POLYPHASE_KEY_J }, { ImGuiKey_K, POLYPHASE_KEY_K }, { ImGuiKey_L, POLYPHASE_KEY_L },
        { ImGuiKey_M, POLYPHASE_KEY_M }, { ImGuiKey_N, POLYPHASE_KEY_N }, { ImGuiKey_O, POLYPHASE_KEY_O }, { ImGuiKey_P, POLYPHASE_KEY_P },
        { ImGuiKey_Q, POLYPHASE_KEY_Q }, { ImGuiKey_R, POLYPHASE_KEY_R }, { ImGuiKey_S, POLYPHASE_KEY_S }, { ImGuiKey_T, POLYPHASE_KEY_T },
        { ImGuiKey_U, POLYPHASE_KEY_U }, { ImGuiKey_V, POLYPHASE_KEY_V }, { ImGuiKey_W, POLYPHASE_KEY_W }, { ImGuiKey_X, POLYPHASE_KEY_X },
        { ImGuiKey_Y, POLYPHASE_KEY_Y }, { ImGuiKey_Z, POLYPHASE_KEY_Z },
    };

    float InterfaceScale()
    {
        const float scale = ImGui::GetIO().PolyphaseInterfaceScale;
        return scale > 0.0f ? scale : 1.0f;
    }

    std::string Quote(const std::string& text)
    {
        std::string out = "\"";
        for (char c : text)
        {
            switch (c)
            {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20)
                {
                    char escape[8];
                    snprintf(escape, sizeof(escape), "\\u%04x", (unsigned char)c);
                    out += escape;
                }
                else
                {
                    out += c;
                }
                break;
            }
        }
        out += "\"";
        return out;
    }

    std::string PointJson(float x, float y)
    {
        char text[48];
        snprintf(text, sizeof(text), "[%d, %d]", (int)std::lround(x), (int)std::lround(y));
        return text;
    }

    // An icon-only button's label is its glyph: nothing a person could type.
    bool IsReadableLabel(const std::string& label)
    {
        return !label.empty() && (unsigned char)label[0] < 0x80;
    }

    // "EditorDock/##EditorDock_2DD00711/  Scene##EditorDock_E350FC26" -> "Scene".
    // Enough to tell two panels apart, and it survives a relaunch, which the
    // hashed parts of the full name are not promised to.
    std::string ShortWindowName(const std::string& window)
    {
        const size_t slash = window.find_last_of('/');
        std::string name = slash == std::string::npos ? window : window.substr(slash + 1);

        const size_t hash = name.find("##");
        if (hash != std::string::npos && hash > 0)
        {
            name = name.substr(0, hash);
        }

        size_t first = 0;
        size_t last = name.size();
        auto isNoise = [](char c) { return (unsigned char)c >= 0x80 || c == ' '; };
        while (first < last && isNoise(name[first])) ++first;
        while (last > first && isNoise(name[last - 1])) --last;
        name = name.substr(first, last - first);

        return name.empty() ? window : name;
    }

    bool IsMenuWindow(const std::string& window)
    {
        return window == kMainMenuBar || window.rfind(kMenuPrefix, 0) == 0;
    }

    // The main menu bar is the root; "##Menu_00" hangs off it, "##Menu_01" off that.
    int MenuDepth(const std::string& window)
    {
        if (window == kMainMenuBar)
        {
            return -1;
        }
        return atoi(window.c_str() + strlen(kMenuPrefix));
    }

    bool IsOpenable(const UiItem& item)
    {
        return (item.mStatusFlags & ImGuiItemStatusFlags_Openable) != 0;
    }

    std::string KeyName(int32_t engineKey)
    {
        const char* name = InputMap::GetKeyCodeName(engineKey);
        return name != nullptr ? name : "";
    }
}

TutorialAuthor* TutorialAuthor::Get()
{
    static TutorialAuthor sInstance;
    return &sInstance;
}

void TutorialAuthor::SetRecording(bool recording)
{
    if (mRecording == recording)
        return;

    if (!recording)
    {
        FlushText();
    }
    mRecording = recording;
    mPressActive = false;
    mLastClickStep = -1;
}

void TutorialAuthor::Clear()
{
    mSteps.clear();
    mPendingText.clear();
    mLastClickStep = -1;
}

void TutorialAuthor::RemoveLast()
{
    mPendingText.clear();
    if (!mSteps.empty())
    {
        mSteps.pop_back();
    }
    mLastClickStep = -1;
}

void TutorialAuthor::AddStep(const std::string& step)
{
    mSteps.push_back(step);
}

void TutorialAuthor::FlushText()
{
    if (!mPendingText.empty())
    {
        AddStep("{ \"type\": \"type\", \"text\": " + Quote(mPendingText) + " }");
        mPendingText.clear();
        mLastClickStep = -1;
    }
}

// The smallest labelled item under the pointer: a button inside a row inside
// a panel should come out as the button.
const UiItem* TutorialAuthor::FindHovered() const
{
    const ImGuiIO& io = ImGui::GetIO();
    if (!ImGui::IsMousePosValid(&io.MousePos))
        return nullptr;

    const float scale = InterfaceScale();
    const float x = io.MousePos.x * scale;
    const float y = io.MousePos.y * scale;

    UiAutomation* ui = UiAutomation::Get();
    const UiItem* best = nullptr;
    float bestArea = 0.0f;

    for (const UiItem& item : ui->GetItems())
    {
        if (!item.mHasInfo || !item.mHasRect || !item.mVisible || item.mIsWindow || item.mLabel.empty())
            continue;
        if (x < item.mMinX || x >= item.mMaxX || y < item.mMinY || y >= item.mMaxY)
            continue;

        const float area = (item.mMaxX - item.mMinX) * (item.mMaxY - item.mMinY);
        if (best != nullptr && area >= bestArea)
            continue;
        if (ui->IsItemCovered(item))
            continue;

        best = &item;
        bestArea = area;
    }
    return best;
}

// The shortest target that still finds this item and no other: the label, then
// the label in its panel, then one of several, then its id.
std::string TutorialAuthor::TargetJson(const UiItem* item, float x, float y) const
{
    if (item == nullptr)
    {
        return PointJson(x, y);
    }

    UiAutomation* ui = UiAutomation::Get();
    std::string unused;

    if (IsReadableLabel(item->mLabel))
    {
        UiTarget target;
        target.mLabel = item->mLabel;
        if (ui->Resolve(target, unused) == item)
        {
            return Quote(item->mLabel);
        }

        const std::string window = ShortWindowName(item->mWindow);
        target.mWindow = window;
        if (ui->Resolve(target, unused) == item)
        {
            return "{ \"label\": " + Quote(item->mLabel) + ", \"window\": " + Quote(window) + " }";
        }

        for (int32_t index = 0; index < 16; ++index)
        {
            target.mIndex = index;
            if (ui->Resolve(target, unused) == item)
            {
                return "{ \"label\": " + Quote(item->mLabel) + ", \"window\": " + Quote(window) +
                       ", \"index\": " + std::to_string(index) + " }";
            }
        }
    }

    char id[16];
    snprintf(id, sizeof(id), "%08X", item->mId);
    return std::string("{ \"id\": \"") + id + "\" }";
}

// A click on a menu item, as the whole route to it from the menu bar. The
// levels above were opened by clicking or just by hovering; either way they
// are the open menus on screen now.
bool TutorialAuthor::BuildMenuPath(const UiItem& leaf, std::vector<std::string>& outPath) const
{
    if (leaf.mWindow.rfind(kMenuPrefix, 0) != 0)
        return false;

    const int leafDepth = MenuDepth(leaf.mWindow);

    std::vector<const UiItem*> open;
    for (const UiItem& item : UiAutomation::Get()->GetItems())
    {
        if (!item.mHasInfo || !IsOpenable(item) || !(item.mStatusFlags & ImGuiItemStatusFlags_Opened))
            continue;
        if (!IsMenuWindow(item.mWindow) || MenuDepth(item.mWindow) >= leafDepth)
            continue;
        open.push_back(&item);
    }
    std::sort(open.begin(), open.end(), [](const UiItem* a, const UiItem* b)
    {
        return MenuDepth(a->mWindow) < MenuDepth(b->mWindow);
    });

    // No root on the menu bar: a right-click menu, which a menu step can't open.
    if (open.empty() || open.front()->mWindow != kMainMenuBar)
        return false;

    for (const UiItem* item : open)
    {
        outPath.push_back(item->mLabel);
    }
    outPath.push_back(leaf.mLabel);
    return true;
}

// Typed characters sit in ImGui's queue only from NewFrame until the text field
// that has focus draws: it reads them and empties the queue. So they are read
// here, between the two, and not with everything else at the end of the frame.
void TutorialAuthor::CaptureTyping()
{
    if (!mRecording || UiAutomation::Get()->OwnsInput())
        return;

    const ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput)
        return;

    for (int i = 0; i < io.InputQueueCharacters.Size; ++i)
    {
        const unsigned int c = io.InputQueueCharacters[i];
        if (c >= 32 && c != 127)
        {
            char utf8[5] = {};
            ImTextCharToUtf8(utf8, c);
            mPendingText += utf8;
        }
    }
}

void TutorialAuthor::Update()
{
    if (!mRecording && !mInspecting)
        return;

    UiAutomation* ui = UiAutomation::Get();
    ui->RequestCapture(30);

    // A script is driving: none of this input is the user's.
    if (!ui->IsRegistryReady() || ui->OwnsInput())
        return;

    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiIO& io = ImGui::GetIO();
    const float scale = InterfaceScale();
    const float x = io.MousePos.x * scale;
    const float y = io.MousePos.y * scale;

    const UiItem* hovered = FindHovered();

    if (mInspecting && hovered != nullptr)
    {
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        const ImVec2 min(hovered->mMinX / scale, hovered->mMinY / scale);
        const ImVec2 max(hovered->mMaxX / scale, hovered->mMaxY / scale);
        drawList->AddRect(min, max, IM_COL32(80, 200, 255, 255), 3.0f, 0, 2.0f);

        const std::string text = TargetJson(hovered, x, y);
        const ImVec2 textSize = ImGui::CalcTextSize(text.c_str());
        const ImVec2 pad(6.0f, 4.0f);
        ImVec2 chip(io.MousePos.x + 18.0f, io.MousePos.y + 22.0f);
        chip.x = std::min(chip.x, io.DisplaySize.x - textSize.x - pad.x * 2.0f - 4.0f);
        chip.y = std::min(chip.y, io.DisplaySize.y - textSize.y - pad.y * 2.0f - 4.0f);
        drawList->AddRectFilled(chip, ImVec2(chip.x + textSize.x + pad.x * 2.0f, chip.y + textSize.y + pad.y * 2.0f), IM_COL32(14, 14, 18, 235), 4.0f);
        drawList->AddText(ImVec2(chip.x + pad.x, chip.y + pad.y), IM_COL32(255, 255, 255, 255), text.c_str());
    }

    if (!mRecording)
        return;

    // --- Typing ------------------------------------------------------------
    // The characters themselves were taken in CaptureTyping, at the top of
    // the frame. Leaving the field ends the run of text.
    if (!io.WantTextInput)
    {
        FlushText();
    }

    // --- Keys --------------------------------------------------------------
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true))
    {
        if (!mPendingText.empty())
        {
            // Take back one character: a lead byte and its continuations.
            size_t cut = mPendingText.size() - 1;
            while (cut > 0 && ((unsigned char)mPendingText[cut] & 0xC0) == 0x80)
            {
                --cut;
            }
            mPendingText.erase(cut);
        }
        else
        {
            AddStep("{ \"type\": \"key\", \"key\": " + Quote(KeyName(POLYPHASE_KEY_BACKSPACE)) + " }");
        }
    }

    for (const RecordedKey& key : kPlainKeys)
    {
        if (ImGui::IsKeyPressed(key.mImGui, false))
        {
            FlushText();
            AddStep("{ \"type\": \"key\", \"key\": " + Quote(KeyName(key.mEngine)) + " }");
            mLastClickStep = -1;
        }
    }

    if (io.KeyCtrl)
    {
        for (const RecordedKey& key : kLetterKeys)
        {
            if (ImGui::IsKeyPressed(key.mImGui, false))
            {
                FlushText();
                std::string step = "{ \"type\": \"key\", \"key\": " + Quote(KeyName(key.mEngine)) + ", \"ctrl\": true";
                if (io.KeyShift) step += ", \"shift\": true";
                if (io.KeyAlt) step += ", \"alt\": true";
                step += " }";
                AddStep(step);
                mLastClickStep = -1;
            }
        }
    }

    // --- Pointer -----------------------------------------------------------
    for (int button = 0; button < 2 && !mPressActive; ++button)
    {
        if (!ImGui::IsMouseClicked(button))
            continue;

        FlushText();

        mPressActive = true;
        mPressButton = button;
        mPressX = x;
        mPressY = y;
        mPressStep.clear();
        mPressTarget = TargetJson(hovered, x, y);

        const ImGuiWindow* window = g.HoveredWindow;
        mPressIgnored = !mIgnoredWindow.empty() && window != nullptr && strstr(window->Name, mIgnoredWindow.c_str()) != nullptr;
        if (mPressIgnored)
            continue;

        // A second click on the same thing: the step before becomes a double click.
        if (button == 0 && ImGui::IsMouseDoubleClicked(0) && mLastClickStep == (int32_t)mSteps.size() - 1 && mLastClickStep >= 0)
        {
            mSteps.back() = "{ \"type\": \"doubleClick\", \"target\": " + mPressTarget + " }";
            mPressIgnored = true;
            mLastClickStep = -1;
            continue;
        }

        std::vector<std::string> menuPath;
        if (button == 0 && hovered != nullptr && IsMenuWindow(hovered->mWindow) && IsOpenable(*hovered))
        {
            // A menu or submenu header. The item chosen inside it records the
            // whole path, so this click adds nothing.
        }
        else if (button == 0 && hovered != nullptr && BuildMenuPath(*hovered, menuPath))
        {
            mPressStep = "{ \"type\": \"menu\", \"path\": [";
            for (size_t i = 0; i < menuPath.size(); ++i)
            {
                mPressStep += (i == 0 ? "" : ", ") + Quote(menuPath[i]);
            }
            mPressStep += "] }";
        }
        else
        {
            mPressStep = std::string("{ \"type\": \"") + (button == 1 ? "rightClick" : "click") + "\", \"target\": " + mPressTarget + " }";
        }
    }

    if (mPressActive && ImGui::IsMouseReleased(mPressButton))
    {
        mPressActive = false;
        if (!mPressIgnored)
        {
            const float distance = std::sqrt((x - mPressX) * (x - mPressX) + (y - mPressY) * (y - mPressY));
            if (mPressButton == 0 && distance > kDragDistance * scale)
            {
                AddStep("{ \"type\": \"drag\", \"from\": " + mPressTarget + ", \"to\": " + PointJson(x, y) + " }");
                mLastClickStep = -1;
            }
            else if (!mPressStep.empty())
            {
                AddStep(mPressStep);
                mLastClickStep = (mPressButton == 0 && mPressStep.find("\"click\"") != std::string::npos) ? (int32_t)mSteps.size() - 1 : -1;
            }
        }
    }
}

std::string TutorialAuthor::BuildScript(const std::string& name) const
{
    std::string text = "{\n";
    text += "  \"name\": " + Quote(name) + ",\n";
    text += "  \"record\": false,\n";
    text += "  \"steps\": [\n";
    for (size_t i = 0; i < mSteps.size(); ++i)
    {
        text += "    " + mSteps[i] + (i + 1 < mSteps.size() ? ",\n" : "\n");
    }
    text += "  ]\n";
    text += "}\n";
    return text;
}

bool TutorialAuthor::SaveScript(const std::string& path, const std::string& name) const
{
    FILE* file = fopen(path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }
    const std::string text = BuildScript(name);
    const bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
    fclose(file);
    return ok;
}

#endif
