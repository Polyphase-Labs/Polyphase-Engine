#if EDITOR

#include "DebugLogWindow.h"
#include "EditorWidgets.h"
#include "EditorImgui.h"
#include "Editor/EditorUIHookManager.h"
#include "Engine.h"
#include "Clock.h"
#include "Log.h"
#include "imgui.h"
#include "EditorIcons.h"
#include "Preferences/Appearance/Theme/CssThemeParser.h"

#include "ScriptEditor/ScriptEditorWindow.h"
#include "imgui_dock.h"
#include "System/System.h"
#include "Stream.h"
#include "Utilities.h"

#include <cstring>
#include <cstdio>
#include <ctime>
#include <algorithm>
#include <cctype>
#include <unordered_map>

static DebugLogWindow sDebugLogWindow;

DebugLogWindow* GetDebugLogWindow()
{
    return &sDebugLogWindow;
}

void DebugLogWindow::LogCallback(LogSeverity severity, const char* message)
{
    DebugLogEntry entry;
    entry.mSeverity = severity;
    entry.mMessage = message;

    const Clock* clock = GetAppClock();
    entry.mTimestamp = clock ? clock->GetTime() : 0.0f;

    std::lock_guard<std::mutex> lock(sDebugLogWindow.mBufferMutex);
    entry.mSeq = ++sDebugLogWindow.mNextSeq;
    sDebugLogWindow.mPendingEntries.push_back(std::move(entry));
}

void DebugLogWindow::GetEntriesSnapshot(uint64_t sinceSeq,
                                        uint32_t maxCount,
                                        std::vector<DebugLogEntry>& outEntries,
                                        uint64_t& outNextSeq)
{
    DrainPendingEntries();

    outEntries.clear();
    if (maxCount == 0)
    {
        std::lock_guard<std::mutex> lock(mBufferMutex);
        outNextSeq = mNextSeq;
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mBufferMutex);
        outNextSeq = mNextSeq;
    }

    outEntries.reserve(std::min<size_t>(maxCount, mEntries.size()));
    for (const auto& entry : mEntries)
    {
        if (entry.mSeq > sinceSeq)
        {
            outEntries.push_back(entry);
            if (outEntries.size() >= maxCount)
                break;
        }
    }
}

void DebugLogWindow::DrainPendingEntries()
{
    std::lock_guard<std::mutex> lock(mBufferMutex);
    bool added = !mPendingEntries.empty();

    while (!mPendingEntries.empty())
    {
        DebugLogEntry& incoming = mPendingEntries.front();

        if (incoming.mSeverity == LogSeverity::Error)
        {
            ++mErrorCount;
            ++mUnseenErrors;

            // Only when the panel has not been drawn lately: on screen, the row itself is the notice.
            if (mErrorToasts && GetEngineState()->mFrameNumber > mLastDrawnFrame + 2)
            {
                mToastText = incoming.mMessage.substr(0, incoming.mMessage.find('\n', 12));
                if (mToastText.size() > 140)
                    mToastText = mToastText.substr(0, 140) + "...";
                mToastUntil = ImGui::GetTime() + 6.0;
            }
        }
        else if (incoming.mSeverity == LogSeverity::Warning)
        {
            ++mWarningCount;
        }

        if (!mEntries.empty() &&
            mEntries.back().mSeverity == incoming.mSeverity &&
            mEntries.back().mMessage == incoming.mMessage)
        {
            ++mEntries.back().mRepeat;
            mEntries.back().mTimestamp = incoming.mTimestamp;
        }
        else
        {
            mEntries.push_back(std::move(incoming));
        }
        mPendingEntries.pop_front();
    }

    while (mEntries.size() > kMaxEntries)
    {
        mEntries.pop_front();
    }

    if (added && mSearchActive)
    {
        UpdateSearchMatches();
    }
}

void DebugLogWindow::Clear()
{
    mEntries.clear();
    {
        std::lock_guard<std::mutex> lock(mBufferMutex);
        mPendingEntries.clear();
    }
    mSearchMatches.clear();
    mCurrentMatchIndex = -1;
    mNeedScrollToMatch = false;
    mSelectedEntries.clear();
    mLastClickedRow = -1;
    mErrorCount = 0;
    mWarningCount = 0;
    mUnseenErrors = 0;
}

void DebugLogWindow::DrawToast()
{
    if (mToastUntil <= ImGui::GetTime() || mToastText.empty())
        return;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 16.0f, viewport->WorkPos.y + viewport->WorkSize.y - 16.0f),
        ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.95f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.45f, 0.45f, 0.9f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    if (ImGui::Begin("##ErrorToast", nullptr, flags))
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 420.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), ICON_DASHICONS_NO_ALT "  %s", mToastText.c_str());
        ImGui::PopTextWrapPos();
        ImGui::TextDisabled("Click to open the Debug Log");

        if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            ImGui::SetDockActive("EditorDock", ICON_STREAMLINE_LOG_SOLID "  Debug Log");
            mToastUntil = 0.0;
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DebugLogWindow::OnPlayStarted()
{
    if (mClearOnPlay)
        Clear();
}

static std::string FormatLogLine(const DebugLogEntry& entry)
{
    int totalSec = (int)entry.mTimestamp;
    char stamp[48];
    snprintf(stamp, sizeof(stamp), "[%02d:%02d:%02d] ", totalSec / 3600, (totalSec % 3600) / 60, totalSec % 60);

    std::string line = stamp;
    line += entry.mMessage;
    if (entry.mRepeat > 1)
        line += "  (x" + std::to_string(entry.mRepeat) + ")";
    return line;
}

// The script file and line a message points at: "Scripts/Foo.lua:12:" or
// [string "Foo.lua"]:12:. False when the message names no script.
static bool FindScriptLocation(const std::string& message, std::string& outFile, int32_t& outLine)
{
    size_t pos = 0;
    while ((pos = message.find(".lua", pos)) != std::string::npos)
    {
        const size_t end = pos + 4;
        size_t start = pos;
        while (start > 0)
        {
            const char ch = message[start - 1];
            if (ch == '"' || ch == '\'' || ch == '[' || ch == '(' || ch == '\n' || ch == '\t' || ch == ' ')
                break;
            --start;
        }

        size_t cursor = end;
        if (cursor < message.size() && message[cursor] == '"') ++cursor;
        if (cursor < message.size() && message[cursor] == ']') ++cursor;

        if (cursor < message.size() && message[cursor] == ':' && cursor + 1 < message.size() && isdigit((unsigned char)message[cursor + 1]))
        {
            outFile = message.substr(start, end - start);
            outLine = atoi(message.c_str() + cursor + 1);
            return !outFile.empty();
        }

        pos = end;
    }
    return false;
}

static std::string ResolveScriptPath(const std::string& file)
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    const std::string candidates[] = {
        file,
        projectDir + file,
        projectDir + "Scripts/" + file,
        SYS_GetPolyphasePath() + file,
        SYS_GetPolyphasePath() + "Engine/Scripts/" + file,
    };

    for (const std::string& candidate : candidates)
    {
        if (SYS_DoesFileExist(candidate.c_str(), false))
            return candidate;
    }
    return std::string();
}

static bool OpenScriptAt(const std::string& message)
{
    std::string file;
    int32_t line = 0;
    if (!FindScriptLocation(message, file, line))
        return false;

    const std::string path = ResolveScriptPath(file);
    if (path.empty())
        return false;

    GetScriptEditorWindow()->GoToLine(path, line);
    return true;
}

void DebugLogWindow::SaveToFile()
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    if (projectDir.empty())
        return;

    const std::string dir = projectDir + "Intermediate/Logs/";
    if (!DoesDirExist(dir.c_str()))
    {
        if (!DoesDirExist((projectDir + "Intermediate/").c_str()))
            CreateDir((projectDir + "Intermediate/").c_str());
        CreateDir(dir.c_str());
    }

    time_t now = time(nullptr);
    struct tm local = {};
#if PLATFORM_WINDOWS
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);

    std::string text;
    for (const DebugLogEntry& entry : mEntries)
    {
        const char* level = entry.mSeverity == LogSeverity::Error ? "ERROR " : (entry.mSeverity == LogSeverity::Warning ? "WARN  " : "      ");
        text += level;
        text += FormatLogLine(entry);
        text += "\n";
    }

    const std::string path = dir + "EditorLog-" + stamp + ".txt";
    Stream stream(text.c_str(), (uint32_t)text.size());
    if (stream.WriteFile(path.c_str()))
    {
        LogDebug("Debug Log saved to %s", path.c_str());
        SYS_ExplorerOpenDirectory(dir);
    }
}

void DebugLogWindow::CopyAllToClipboard()
{
    std::string text;
    text.reserve(mEntries.size() * 80);

    for (const auto& entry : mEntries)
    {
        bool show = true;
        if (entry.mSeverity == LogSeverity::Debug && !mShowDebug) show = false;
        if (entry.mSeverity == LogSeverity::Warning && !mShowWarnings) show = false;
        if (entry.mSeverity == LogSeverity::Error && !mShowErrors) show = false;
        if (!show) continue;

        text += FormatLogLine(entry);
        text += "\n";
    }

    if (!text.empty())
    {
        ImGui::SetClipboardText(text.c_str());
    }
}

void DebugLogWindow::CopySelectedToClipboard()
{
    std::string text;
    text.reserve(mSelectedEntries.size() * 80);

    for (const auto& entry : mEntries)
    {
        if (mSelectedEntries.count(entry.mSeq) == 0)
            continue;

        text += FormatLogLine(entry);
        text += "\n";
    }

    if (!text.empty())
    {
        ImGui::SetClipboardText(text.c_str());
    }
}

static bool CaseInsensitiveFind(const std::string& haystack, const char* needle)
{
    if (needle[0] == '\0')
        return false;

    size_t needleLen = strlen(needle);
    if (needleLen > haystack.size())
        return false;

    for (size_t i = 0; i <= haystack.size() - needleLen; ++i)
    {
        bool match = true;
        for (size_t j = 0; j < needleLen; ++j)
        {
            if (tolower((unsigned char)haystack[i + j]) != tolower((unsigned char)needle[j]))
            {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

void DebugLogWindow::UpdateSearchMatches()
{
    mSearchMatches.clear();
    mCurrentMatchIndex = -1;

    if (mSearchBuffer[0] == '\0')
        return;

    for (int i = 0; i < (int)mEntries.size(); ++i)
    {
        const auto& entry = mEntries[i];
        bool show = true;
        if (entry.mSeverity == LogSeverity::Debug && !mShowDebug) show = false;
        if (entry.mSeverity == LogSeverity::Warning && !mShowWarnings) show = false;
        if (entry.mSeverity == LogSeverity::Error && !mShowErrors) show = false;
        if (!show) continue;

        if (CaseInsensitiveFind(entry.mMessage, mSearchBuffer))
        {
            mSearchMatches.push_back(i);
        }
    }

    if (!mSearchMatches.empty())
    {
        mCurrentMatchIndex = 0;
        mNeedScrollToMatch = true;
    }
}

void DebugLogWindow::GoToNextMatch()
{
    if (mSearchMatches.empty()) return;
    mCurrentMatchIndex = (mCurrentMatchIndex + 1) % (int)mSearchMatches.size();
    mNeedScrollToMatch = true;
}

void DebugLogWindow::GoToPrevMatch()
{
    if (mSearchMatches.empty()) return;
    mCurrentMatchIndex = (mCurrentMatchIndex - 1 + (int)mSearchMatches.size()) % (int)mSearchMatches.size();
    mNeedScrollToMatch = true;
}

void DebugLogWindow::Draw()
{
    DrainPendingEntries();

    const float dispWidth = ImGui::GetIO().DisplaySize.x;
    const float dispHeight = ImGui::GetIO().DisplaySize.y;

    ImGui::SetNextWindowPos(ImVec2(0.0f, dispHeight - 200.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(dispWidth, 200.0f), ImGuiCond_FirstUseEver);

    ImGui::Begin("Debug Log", nullptr, ImGuiWindowFlags_NoCollapse);
    DrawContent();
    ImGui::End();
}

void DebugLogWindow::DrawContent()
{
    DrainPendingEntries();

    // Toolbar row
    if (ImGui::Button(ICON_ZONDICONS_TRASH "##LogClear"))
        Clear();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear");
    ImGui::SameLine();

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_FILE_COPY_SHARP "##LogCopy"))
        CopyAllToClipboard();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy All");
    ImGui::SameLine();

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_SAVE_SHARP "##LogSave"))
        SaveToFile();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save the log to a text file in the project's Intermediate/Logs folder");
    ImGui::SameLine();

    if (ImGui::Button(ICON_IC_BASELINE_SEARCH "##LogFind"))
    {
        mSearchActive = !mSearchActive;
        if (!mSearchActive)
        {
            mSearchBuffer[0] = '\0';
            mSearchMatches.clear();
            mCurrentMatchIndex = -1;
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Find");
    ImGui::SameLine();

    ImGui::Spacing();
    ImGui::SameLine();

    // Severity filter toggles
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 1.0f, 0.5f, 1.0f));
    Polyphase::Checkbox(ICON_MDI_BUG "##FilterDebug", &mShowDebug);
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Debug");
    ImGui::SameLine();

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.5f, 1.0f));
    Polyphase::Checkbox(ICON_MATERIAL_SYMBOLS_WARNING "##FilterWarning", &mShowWarnings);
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Warnings: %u", mWarningCount);
    if (mWarningCount > 0)
    {
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.5f, 1.0f), "%u", mWarningCount);
    }
    ImGui::SameLine();

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.5f, 0.5f, 1.0f));
    Polyphase::Checkbox(ICON_DASHICONS_NO_ALT "##FilterError", &mShowErrors);
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Errors: %u", mErrorCount);
    if (mErrorCount > 0)
    {
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%u", mErrorCount);
    }
    ImGui::SameLine();

    ImGui::Spacing();
    ImGui::SameLine();
    Polyphase::Checkbox(ICON_BXS_ARROW_TO_BOTTOM "##AutoScroll", &mAutoScroll);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Auto-scroll");

    ImGui::SameLine();
    Polyphase::Checkbox("Collapse", &mCollapse);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show each distinct message once, with how many times it was logged");

    ImGui::SameLine();
    Polyphase::Checkbox("Clear on Play", &mClearOnPlay);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Empty the log each time play starts");

    // The panel is on screen, so its errors have been seen.
    mUnseenErrors = 0;
    mLastDrawnFrame = GetEngineState()->mFrameNumber;
    mToastUntil = 0.0;

    // Search bar
    if (mSearchActive)
    {
        bool searchChanged = false;

        ImGui::PushItemWidth(200.0f);
        if (ImGui::InputText("##Search", mSearchBuffer, sizeof(mSearchBuffer)))
        {
            searchChanged = true;
        }
        ImGui::PopItemWidth();

        // Focus search box when it first opens
        if (ImGui::IsWindowAppearing())
        {
            ImGui::SetKeyboardFocusHere(-1);
        }

        ImGui::SameLine();

        if (ImGui::Button("<"))
        {
            GoToPrevMatch();
        }
        ImGui::SameLine();
        if (ImGui::Button(">"))
        {
            GoToNextMatch();
        }
        ImGui::SameLine();

        if (!mSearchMatches.empty())
        {
            ImGui::Text("%d/%d", mCurrentMatchIndex + 1, (int)mSearchMatches.size());
        }
        else if (mSearchBuffer[0] != '\0')
        {
            ImGui::Text("0/0");
        }

        ImGui::SameLine();
        Polyphase::Checkbox("Only matches", &mSearchFilters);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide the rows that do not contain the search text");

        ImGui::SameLine();
        if (ImGui::Button("X##CloseSearch"))
        {
            mSearchActive = false;
            mSearchBuffer[0] = '\0';
            mSearchMatches.clear();
            mCurrentMatchIndex = -1;
        }

        // Handle Escape to close search
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            mSearchActive = false;
            mSearchBuffer[0] = '\0';
            mSearchMatches.clear();
            mCurrentMatchIndex = -1;
        }

        if (searchChanged)
        {
            UpdateSearchMatches();
        }
    }

    // Build filtered list for clipper
    std::vector<int> filteredIndices;
    std::vector<uint32_t> rowCounts;
    filteredIndices.reserve(mEntries.size());
    rowCounts.reserve(mEntries.size());

    const bool onlyMatches = mSearchActive && mSearchFilters && mSearchBuffer[0] != '\0';
    std::unordered_map<std::string, int> collapsedRows;

    for (int i = 0; i < (int)mEntries.size(); ++i)
    {
        const auto& entry = mEntries[i];
        if (entry.mSeverity == LogSeverity::Debug && !mShowDebug) continue;
        if (entry.mSeverity == LogSeverity::Warning && !mShowWarnings) continue;
        if (entry.mSeverity == LogSeverity::Error && !mShowErrors) continue;
        if (onlyMatches && !CaseInsensitiveFind(entry.mMessage, mSearchBuffer)) continue;

        if (mCollapse)
        {
            // Keyed with the severity, so a warning and an error with the same text stay apart.
            std::string key = entry.mMessage;
            key.push_back((char)('0' + (int)entry.mSeverity));
            auto found = collapsedRows.find(key);
            if (found != collapsedRows.end())
            {
                rowCounts[found->second] += entry.mRepeat;
                filteredIndices[found->second] = i;
                continue;
            }
            collapsedRows[key] = (int)filteredIndices.size();
        }

        filteredIndices.push_back(i);
        rowCounts.push_back(entry.mRepeat);
    }

    // Determine which entry index is the current match target for scrolling
    int currentMatchEntryIdx = -1;
    if (mSearchActive && mCurrentMatchIndex >= 0 && mCurrentMatchIndex < (int)mSearchMatches.size())
    {
        currentMatchEntryIdx = mSearchMatches[mCurrentMatchIndex];
    }

    ImGui::BeginChild("LogScroll", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);

    // Alternating row color (theme-aware)
    ImU32 altRowColor;
    {
        const auto& style = ImGui::GetStyle();
        ImVec4 windowBg = style.Colors[ImGuiCol_WindowBg];
        float luminance = windowBg.x * 0.299f + windowBg.y * 0.587f + windowBg.z * 0.114f;
        ImVec4 themeAltRow;
        if (CssThemeParser::GetRowAltBg(themeAltRow))
            altRowColor = ImGui::ColorConvertFloat4ToU32(themeAltRow);
        else if (luminance < 0.5f)
            altRowColor = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.02f));
        else
            altRowColor = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, 0.03f));
    }

    ImGuiListClipper clipper;
    clipper.Begin((int)filteredIndices.size());

    while (clipper.Step())
    {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            int entryIdx = filteredIndices[row];
            const auto& entry = mEntries[entryIdx];

            int totalSec = (int)entry.mTimestamp;
            int hours = totalSec / 3600;
            int mins = (totalSec % 3600) / 60;
            int secs = totalSec % 60;

            const char* severityIcon = ICON_MDI_BUG;
            switch (entry.mSeverity)
            {
                case LogSeverity::Warning: severityIcon = ICON_MATERIAL_SYMBOLS_WARNING; break;
                case LogSeverity::Error:   severityIcon = ICON_DASHICONS_NO_ALT; break;
                default: break;
            }

            // Replace newlines with visual separator for single-line display
            // (full message preserved in entry.mMessage for copy operations)
            std::string displayMsg = entry.mMessage;
            for (size_t i = 0; i < displayMsg.size(); ++i)
            {
                if (displayMsg[i] == '\n' || displayMsg[i] == '\r')
                    displayMsg[i] = ' ';
            }

            char prefix[64];
            snprintf(prefix, sizeof(prefix), "%s [%02d:%02d:%02d] ", severityIcon, hours, mins, secs);
            std::string labelText = prefix;
            labelText += displayMsg;
            if (rowCounts[row] > 1)
                labelText += "   (x" + std::to_string(rowCounts[row]) + ")";
            const char* label = labelText.c_str();

            ImVec4 color;
            switch (entry.mSeverity)
            {
                case LogSeverity::Warning: color = ImVec4(1.0f, 1.0f, 0.5f, 1.0f); break;
                case LogSeverity::Error:   color = ImVec4(1.0f, 0.5f, 0.5f, 1.0f); break;
                default:                   color = ImVec4(0.8f, 0.8f, 0.8f, 1.0f); break;
            }

            // Highlight current search match
            bool isCurrentMatch = (entryIdx == currentMatchEntryIdx);
            bool isSearchMatch = false;

            if (mSearchActive && mSearchBuffer[0] != '\0')
            {
                for (int mi : mSearchMatches)
                {
                    if (mi == entryIdx)
                    {
                        isSearchMatch = true;
                        break;
                    }
                }
            }

            bool isSelected = mSelectedEntries.count(entry.mSeq) > 0;

            if (isCurrentMatch)
            {
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.4f, 0.4f, 0.1f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.5f, 0.5f, 0.15f, 1.0f));
            }
            else if (isSearchMatch)
            {
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.2f, 0.2f, 0.05f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.3f, 0.3f, 0.1f, 1.0f));
            }
            else if (isSelected)
            {
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.15f, 0.35f, 0.6f, 0.6f));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.2f, 0.4f, 0.65f, 0.7f));
            }

            ImGui::PushStyleColor(ImGuiCol_Text, color);

            ImGui::PushID(entryIdx);
            bool highlight = isSelected || isCurrentMatch || isSearchMatch;
            if (ImGui::Selectable(label, highlight, ImGuiSelectableFlags_AllowDoubleClick))
            {
                const ImGuiIO& io = ImGui::GetIO();
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    // Double-click: go to the script line the message names.
                    OpenScriptAt(entry.mMessage);
                }
                else if (EditorShortcutModDown())
                {
                    // Ctrl+Click (Cmd on Mac): toggle this entry
                    if (isSelected)
                        mSelectedEntries.erase(entry.mSeq);
                    else
                        mSelectedEntries.insert(entry.mSeq);
                }
                else if (io.KeyShift && mLastClickedRow >= 0)
                {
                    // Shift+Click: select range
                    int rangeStart = std::min(mLastClickedRow, row);
                    int rangeEnd = std::max(mLastClickedRow, row);
                    for (int r = rangeStart; r <= rangeEnd; ++r)
                    {
                        if (r >= 0 && r < (int)filteredIndices.size())
                            mSelectedEntries.insert(mEntries[filteredIndices[r]].mSeq);
                    }
                }
                else
                {
                    // Plain click: select only this entry
                    mSelectedEntries.clear();
                    mSelectedEntries.insert(entry.mSeq);
                }
                mLastClickedRow = row;
            }

            // Alternating row background
            if (row % 2 == 1)
            {
                ImVec2 rMin = ImGui::GetItemRectMin();
                ImVec2 rMax = ImGui::GetItemRectMax();
                rMin.x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
                rMax.x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                ImGui::GetWindowDrawList()->AddRectFilled(rMin, rMax, altRowColor);
            }

            // Right-click context menu
            if (ImGui::BeginPopupContextItem("LogEntryCtx"))
            {
                if (ImGui::Selectable("Copy"))
                {
                    if (mSelectedEntries.size() > 1)
                    {
                        CopySelectedToClipboard();
                    }
                    else
                    {
                        // The whole message, newlines and all, however long it is.
                        ImGui::SetClipboardText(FormatLogLine(entry).c_str());
                    }
                }

                {
                    std::string scriptFile;
                    int32_t scriptLine = 0;
                    if (FindScriptLocation(entry.mMessage, scriptFile, scriptLine))
                    {
                        char openLabel[256];
                        snprintf(openLabel, sizeof(openLabel), "Open %s at line %d", scriptFile.c_str(), scriptLine);
                        if (ImGui::Selectable(openLabel))
                            OpenScriptAt(entry.mMessage);
                    }
                }
                if (ImGui::Selectable("Copy All"))
                {
                    CopyAllToClipboard();
                }

                // Addon debug log context items (Batch 8)
                EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
                if (hookMgr != nullptr)
                {
                    hookMgr->DrawDebugLogContextItems();
                }

                ImGui::EndPopup();
            }

            ImGui::PopID();
            ImGui::PopStyleColor(); // Text color

            if (isCurrentMatch || isSearchMatch || isSelected)
            {
                ImGui::PopStyleColor(2); // Header colors
            }
        }
    }

    clipper.End();

    // Scroll to current match
    if (mNeedScrollToMatch && currentMatchEntryIdx >= 0)
    {
        // Find the row in filteredIndices
        for (int row = 0; row < (int)filteredIndices.size(); ++row)
        {
            if (filteredIndices[row] == currentMatchEntryIdx)
            {
                float itemHeight = ImGui::GetTextLineHeightWithSpacing();
                ImGui::SetScrollY(row * itemHeight);
                break;
            }
        }
        mNeedScrollToMatch = false;
    }
    else if (mAutoScroll && !mSearchActive && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 10.0f)
    {
        ImGui::SetScrollHereY(1.0f);
    }

    // Keyboard shortcuts (when log child is hovered and no popup open)
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    {
        if (EditorShortcutModDown() && ImGui::IsKeyPressed(ImGuiKey_C))
        {
            if (!mSelectedEntries.empty())
                CopySelectedToClipboard();
        }
        if (EditorShortcutModDown() && ImGui::IsKeyPressed(ImGuiKey_A))
        {
            mSelectedEntries.clear();
            for (int idx : filteredIndices)
                mSelectedEntries.insert(mEntries[idx].mSeq);
        }
    }

    ImGui::EndChild();
}

#endif
