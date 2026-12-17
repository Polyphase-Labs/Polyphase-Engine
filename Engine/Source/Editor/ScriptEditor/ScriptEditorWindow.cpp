#if EDITOR

// Zep single-header build — pulls all Zep source into this TU.
// Suppress warnings in third-party code (compiled with TreatWarningAsError).
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif

#define ZEP_SINGLE_HEADER_BUILD
#define ZEP_FEATURE_CPP_FILE_SYSTEM
#include "zep.h"

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "ScriptEditorWindow.h"
#include "EditorImgui.h"
#include "Preferences/JsonSettings.h"
#include "Log.h"
#include "System/System.h"
#include "AssetManager.h"
#include "UI/UIDocument.h"

#include "LuaDebugger/LuaDebugger.h"
#include "Hotkeys/EditorHotkeyMap.h"

#include "imgui.h"
#include "imgui_dock.h"
#include "EditorIcons.h"
#include "document.h"
#include "writer.h"
#include "stringbuffer.h"

#include <fstream>
#include <sstream>
#include <algorithm>

using namespace Zep;

// ---------------------------------------------------------------------------
// Lua syntax keywords/identifiers for .lua registration
// (Zep ships these in syntax_providers.cpp but doesn't map them to .lua)
// ---------------------------------------------------------------------------
static std::unordered_set<std::string> sLuaKeywords = {
    "and", "break", "do", "else", "elseif", "end", "false", "for",
    "function", "goto", "if", "in", "local", "nil", "not", "or",
    "repeat", "return", "then", "true", "until", "while"
};

static std::unordered_set<std::string> sLuaIdentifiers = {
    "assert", "collectgarbage", "dofile", "error", "getmetatable",
    "ipairs", "loadfile", "load", "loadstring", "next", "pairs",
    "pcall", "print", "rawequal", "rawlen", "rawget", "rawset",
    "require", "select", "setmetatable", "tonumber", "tostring",
    "type", "xpcall", "self", "string", "table", "math", "io",
    "os", "coroutine", "debug", "package", "bit32"
};

// ---------------------------------------------------------------------------
// Singleton
// ---------------------------------------------------------------------------
static ScriptEditorWindow sScriptEditorWindow;

ScriptEditorWindow* GetScriptEditorWindow()
{
    return &sScriptEditorWindow;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static ZepEditor_ImGui* AsZep(void* ptr)
{
    return static_cast<ZepEditor_ImGui*>(ptr);
}

// ---------------------------------------------------------------------------
// Init / Shutdown
// ---------------------------------------------------------------------------
void ScriptEditorWindow::Init()
{
    LoadRecentFiles();
    mInitialized = true;
}

void ScriptEditorWindow::Shutdown()
{
    if (!mInitialized)
        return;

    SaveRecentFiles();

    if (mEditor)
    {
        delete AsZep(mEditor);
        mEditor = nullptr;
    }

    mInitialized = false;
}

void ScriptEditorWindow::EnsureEditor()
{
    if (mEditor)
        return;

    std::string prefsDir = JsonSettings::GetPreferencesDirectory();
    ZepEditor_ImGui* zep = new ZepEditor_ImGui(
        fs::path(prefsDir),
        NVec2f(1.0f, 1.0f));

    // Note: ZepEditor constructor already calls RegisterSyntaxProviders() internally.
    // Just register Lua syntax for .lua files (not included by default).
    zep->RegisterSyntaxFactory(
        { ".lua" },
        SyntaxProvider{ "lua", tSyntaxFactory([](ZepBuffer* pBuffer) {
            return std::make_shared<ZepSyntax>(*pBuffer, sLuaKeywords, sLuaIdentifiers);
        }) });

    // Don't call SetGlobalMode here — the constructor defaults to Vim mode,
    // and calling it before any windows exist triggers an assertion.
    // We switch to Standard mode after the first file/buffer creates a window.

    mEditor = zep;

    LogDebug("Script Editor created.");
}

void ScriptEditorWindow::OnEditorFontsRebuilt(float sizeRatio)
{
    if (!mEditor)
        return;

    ZepDisplay& display = AsZep(mEditor)->GetDisplay();
    ImFont* font = ImGui::GetIO().Fonts->Fonts.empty() ? nullptr : ImGui::GetIO().Fonts->Fonts[0];
    if (font == nullptr)
        return;

    for (int32_t i = 0; i < (int32_t)ZepTextType::Count; ++i)
    {
        ZepTextType type = (ZepTextType)i;
        int pixelHeight = int(roundf(display.GetFont(type).GetPixelHeight() * sizeRatio));
        display.SetFont(type, std::make_shared<ZepFont_ImGui>(display, font, pixelHeight));
    }

    display.SetLayoutDirty(true);
}

// ---------------------------------------------------------------------------
// DrawContent — toolbar + Zep editor
// ---------------------------------------------------------------------------
void ScriptEditorWindow::DrawContent()
{
    if (!mInitialized)
        return;

    // Show placeholder until a file is opened
    if (!mEditor)
    {
        ImGui::TextDisabled("Open a Lua script to start editing.");
        ImGui::TextDisabled("Enable 'Use Internal Editor' in Preferences > External > Editors,");
        ImGui::TextDisabled("then double-click a .lua file in the Scripts panel.");
        return;
    }

    ZepEditor_ImGui* zep = AsZep(mEditor);

    // --- Keyboard shortcuts (only when this panel is focused) ---
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
    {
        if (EditorShortcutModDown() && ImGui::IsKeyPressed(ImGuiKey_S, false))
        {
            DoSave();
        }
        else if (EditorShortcutModDown() && ImGui::IsKeyPressed(ImGuiKey_O, false))
        {
            DoOpen();
        }
        else if (EditorShortcutModDown() && ImGui::IsKeyPressed(ImGuiKey_N, false))
        {
            DoNew();
        }
        else if (EditorShortcutModDown() && (ImGui::IsKeyPressed(ImGuiKey_F, false) || ImGui::IsKeyPressed(ImGuiKey_H, false)))
        {
            mFindOpen = true;
            mFindFocus = true;
        }
        else if (mFindOpen && ImGui::IsKeyPressed(ImGuiKey_F3, false))
        {
            FindNext(!ImGui::GetIO().KeyShift);
        }

        // F9: toggle Lua breakpoint at the cursor's line in the active buffer.
        if (EditorHotkeyMap::Get() != nullptr &&
            EditorHotkeyMap::Get()->IsActionJustTriggered(EditorAction::Debug_LuaToggleBreakpoint))
        {
            ZepBuffer* curBuf = zep->GetActiveBuffer();
            ZepTabWindow* tabWin = zep->GetActiveTabWindow();
            ZepWindow* win = tabWin ? tabWin->GetActiveWindow() : nullptr;
            if (curBuf != nullptr && win != nullptr)
            {
                auto cursorIt = win->GetBufferCursor();
                long zeroBasedLine = curBuf->GetBufferLine(cursorIt);
                int line = (int)(zeroBasedLine + 1);
                std::string filePath = curBuf->GetFilePath().string();
                if (LuaDebugger::Get() != nullptr && !filePath.empty() && line > 0)
                {
                    LuaDebugger::Get()->ToggleBreakpoint(filePath, line);
                }
            }
        }
    }

    // --- Toolbar ---
    if (ImGui::Button(ICON_STREAMLINE_SHARP_NEW_FILE_REMIX "##ScriptNew"))
        DoNew();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("New (Ctrl+N)");
    ImGui::SameLine();

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_FOLDER_OPEN_SHARP "##ScriptOpen"))
        DoOpen();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open (Ctrl+O)");
    ImGui::SameLine();

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_SAVE_SHARP "##ScriptSave"))
        DoSave();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save (Ctrl+S)");
    ImGui::SameLine();

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_FILE_COPY_SHARP "##ScriptSaveAs"))
        DoSaveAs();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save As");
    ImGui::SameLine();

    if (ImGui::Button(ICON_DASHICONS_NO_ALT "##ScriptClose"))
        DoCloseCurrentBuffer();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Close");

    ImGui::SameLine();
    if (ImGui::Button(ICON_IC_BASELINE_SEARCH "##ScriptFind"))
    {
        mFindOpen = !mFindOpen;
        mFindFocus = mFindOpen;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Find and Replace (Ctrl+F)");

    // Every file that is open, to switch between them. A star marks unsaved edits.
    ImGui::SameLine();
    if (ImGui::BeginCombo("##OpenFiles", "Open Files", ImGuiComboFlags_NoPreview))
    {
        bool any = false;
        ZepBuffer* front = zep->GetActiveBuffer();
        for (auto& buf : zep->GetBuffers())
        {
            if (buf->GetFilePath().empty() && buf->GetName().find("Untitled_") != 0)
                continue;

            any = true;
            std::string label = buf->GetName();
            if (buf->HasFileFlags(FileFlags::Dirty))
                label += " *";

            ImGui::PushID(buf.get());
            if (ImGui::Selectable(label.c_str(), buf.get() == front))
            {
                if (zep->GetActiveTabWindow() && zep->GetActiveTabWindow()->GetActiveWindow())
                    zep->GetActiveTabWindow()->GetActiveWindow()->SetBuffer(buf.get());
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", buf->GetFilePath().string().c_str());
            ImGui::PopID();
        }
        if (!any)
            ImGui::TextDisabled("No files open");
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open files");

    // Recent files dropdown
    ImGui::SameLine();
    if (ImGui::BeginCombo("##RecentFiles", "Recent Files", ImGuiComboFlags_NoPreview))
    {
        if (mRecentFiles.empty())
        {
            ImGui::TextDisabled("No recent files");
        }
        else
        {
            for (size_t i = 0; i < mRecentFiles.size(); ++i)
            {
                // Show just the filename for display
                std::string displayName = mRecentFiles[i];
                size_t lastSlash = displayName.find_last_of("/\\");
                if (lastSlash != std::string::npos)
                {
                    displayName = displayName.substr(lastSlash + 1);
                }

                ImGui::PushID((int)i);
                if (ImGui::Selectable(displayName.c_str()))
                {
                    OpenFile(mRecentFiles[i]);
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s", mRecentFiles[i].c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }

    // Show current buffer name
    ZepBuffer* activeBuf = zep->GetActiveBuffer();
    if (activeBuf)
    {
        ImGui::SameLine();
        ImGui::Spacing();
        ImGui::SameLine();

        bool dirty = activeBuf->HasFileFlags(FileFlags::Dirty);
        std::string name = activeBuf->GetName();
        if (dirty)
        {
            name += " *";
        }
        ImGui::TextDisabled("%s", name.c_str());
    }

    mFindTyping = false;
    if (mFindOpen)
    {
        DrawFindBar();
    }

    // --- Zep editor region ---
    ImVec2 regionAvail = ImGui::GetContentRegionAvail();
    ImVec2 cursorPos = ImGui::GetCursorScreenPos();

    if (regionAvail.x > 0 && regionAvail.y > 0 && zep->GetActiveTabWindow())
    {
        zep->SetDisplayRegion(
            NVec2f(cursorPos.x, cursorPos.y),
            NVec2f(cursorPos.x + regionAvail.x, cursorPos.y + regionAvail.y));
        zep->Display();

        // Invisible button to capture click/keyboard input for Zep
        ImGui::InvisibleButton("##ZepInput", regionAvail);
        bool zepHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        if ((ImGui::IsItemActive() || zepHovered) && !mFindTyping)
        {
            zep->HandleInput();

            // Tell ImGui that text input is active so editor hotkeys
            // (viewport controls, spawn menus, etc.) don't fire while typing.
            ImGui::GetIO().WantTextInput = true;
            ImGui::GetIO().WantCaptureKeyboard = true;
        }
    }
}

// ---------------------------------------------------------------------------
// Find and replace
// ---------------------------------------------------------------------------
static std::string LowerCopy(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)tolower(c); });
    return text;
}

// The active buffer's text, the needle, and both lowered unless matching case.
static bool GetFindContext(ZepEditor_ImGui* zep, const char* find, bool matchCase,
    ZepBuffer*& outBuffer, ZepWindow*& outWindow, std::string& outText, std::string& outNeedle)
{
    outBuffer = zep->GetActiveBuffer();
    ZepTabWindow* tabWindow = zep->GetActiveTabWindow();
    outWindow = tabWindow ? tabWindow->GetActiveWindow() : nullptr;
    if (outBuffer == nullptr || outWindow == nullptr || find[0] == '\0')
        return false;

    outText = outBuffer->GetBufferText(outBuffer->Begin(), outBuffer->End());
    outNeedle = find;
    if (!matchCase)
    {
        outText = LowerCopy(outText);
        outNeedle = LowerCopy(outNeedle);
    }
    return true;
}

bool ScriptEditorWindow::FindNext(bool forward)
{
    if (!mInitialized || !mEditor)
        return false;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buffer = nullptr;
    ZepWindow* window = nullptr;
    std::string text;
    std::string needle;
    if (!GetFindContext(zep, mFindText, mFindMatchCase, buffer, window, text, needle))
        return false;

    const size_t cursor = (size_t)std::max(0L, window->GetBufferCursor().Index());
    size_t found = std::string::npos;

    if (forward)
    {
        found = text.find(needle, cursor + 1);
        if (found == std::string::npos)
            found = text.find(needle);
    }
    else
    {
        if (cursor > 0)
            found = text.rfind(needle, cursor - 1);
        if (found == std::string::npos)
            found = text.rfind(needle);
    }

    if (found == std::string::npos)
    {
        mFindStatus = "Not found";
        return false;
    }

    size_t count = 0;
    size_t index = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size()))
    {
        ++count;
        if (at <= found)
            index = count;
    }

    char status[48];
    snprintf(status, sizeof(status), "%d of %d", (int)index, (int)count);
    mFindStatus = status;

    window->SetBufferCursor(GlyphIterator(buffer, (unsigned long)found));
    return true;
}

void ScriptEditorWindow::ReplaceCurrent()
{
    if (!mInitialized || !mEditor)
        return;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buffer = nullptr;
    ZepWindow* window = nullptr;
    std::string text;
    std::string needle;
    if (!GetFindContext(zep, mFindText, mFindMatchCase, buffer, window, text, needle))
        return;

    // Replace the match under the cursor, or go to the next one first.
    const size_t cursor = (size_t)std::max(0L, window->GetBufferCursor().Index());
    if (text.compare(cursor, needle.size(), needle) != 0)
    {
        FindNext(true);
        return;
    }

    ChangeRecord record;
    buffer->Replace(GlyphIterator(buffer, (unsigned long)cursor), GlyphIterator(buffer, (unsigned long)(cursor + needle.size())),
        std::string(mReplaceText), ReplaceRangeMode::Replace, record);
    FindNext(true);
}

int32_t ScriptEditorWindow::ReplaceAll()
{
    if (!mInitialized || !mEditor)
        return 0;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buffer = nullptr;
    ZepWindow* window = nullptr;
    std::string text;
    std::string needle;
    if (!GetFindContext(zep, mFindText, mFindMatchCase, buffer, window, text, needle))
        return 0;

    std::vector<size_t> matches;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size()))
        matches.push_back(at);

    // Last match first, so the earlier positions stay where they were found.
    for (auto it = matches.rbegin(); it != matches.rend(); ++it)
    {
        ChangeRecord record;
        buffer->Replace(GlyphIterator(buffer, (unsigned long)*it), GlyphIterator(buffer, (unsigned long)(*it + needle.size())),
            std::string(mReplaceText), ReplaceRangeMode::Replace, record);
    }

    char status[48];
    snprintf(status, sizeof(status), "Replaced %d", (int)matches.size());
    mFindStatus = status;
    return (int32_t)matches.size();
}

void ScriptEditorWindow::DrawFindBar()
{
    ImGui::SetNextItemWidth(220.0f);
    if (mFindFocus)
    {
        ImGui::SetKeyboardFocusHere();
        mFindFocus = false;
    }
    if (ImGui::InputTextWithHint("##ScriptFindText", "Find", mFindText, sizeof(mFindText), ImGuiInputTextFlags_EnterReturnsTrue))
    {
        FindNext(!ImGui::GetIO().KeyShift);
        mFindFocus = true;
    }
    mFindTyping = mFindTyping || ImGui::IsItemActive();

    ImGui::SameLine();
    if (ImGui::Button("<##ScriptFindPrev")) FindNext(false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous (Shift+F3)");
    ImGui::SameLine();
    if (ImGui::Button(">##ScriptFindNext")) FindNext(true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next (F3 or Enter)");

    // Beside the arrows, so it stays in view on a narrow panel.
    ImGui::SameLine();
    ImGui::TextDisabled("%s", mFindStatus.empty() ? "       " : mFindStatus.c_str());

    ImGui::SameLine();
    ImGui::Checkbox("Match case", &mFindMatchCase);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputTextWithHint("##ScriptReplaceText", "Replace with", mReplaceText, sizeof(mReplaceText));
    mFindTyping = mFindTyping || ImGui::IsItemActive();

    ImGui::SameLine();
    if (ImGui::Button("Replace")) ReplaceCurrent();
    ImGui::SameLine();
    if (ImGui::Button("Replace All")) ReplaceAll();

    ImGui::SameLine();
    if (ImGui::Button("X##ScriptFindClose") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        mFindOpen = false;
    }
}

// ---------------------------------------------------------------------------
// File operations
// ---------------------------------------------------------------------------
bool ScriptEditorWindow::GetCursorLocation(std::string& outFile, int32_t& outLine)
{
    if (!mInitialized || !mEditor)
        return false;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buffer = zep->GetActiveBuffer();
    ZepTabWindow* tabWindow = zep->GetActiveTabWindow();
    ZepWindow* window = tabWindow ? tabWindow->GetActiveWindow() : nullptr;
    if (buffer == nullptr || window == nullptr)
        return false;

    outFile = buffer->GetFilePath().string();
    outLine = (int32_t)buffer->GetBufferLine(window->GetBufferCursor()) + 1;
    return !outFile.empty();
}

void ScriptEditorWindow::GoToLine(const std::string& filePath, int32_t line)
{
    OpenFile(filePath);
    if (!mInitialized || !mEditor)
        return;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buffer = zep->GetActiveBuffer();
    ZepTabWindow* tabWindow = zep->GetActiveTabWindow();
    ZepWindow* window = tabWindow ? tabWindow->GetActiveWindow() : nullptr;
    if (buffer == nullptr || window == nullptr)
        return;

    ByteRange range;
    if (buffer->GetLineOffsets((long)(line > 0 ? line - 1 : 0), range))
        window->SetBufferCursor(GlyphIterator(buffer, (unsigned long)range.first));
}

void ScriptEditorWindow::OpenFile(const std::string& filePath)
{
    if (!mInitialized)
        return;

    EnsureEditor();

    ZepEditor_ImGui* zep = AsZep(mEditor);

    // If this is the first file, use InitWithFileOrDir to set up tab window properly
    bool firstFile = (zep->GetActiveTabWindow() == nullptr);
    if (firstFile)
    {
        zep->InitWithFileOrDir(filePath);
        // Now that windows exist, switch from default Vim to Standard mode
        zep->SetGlobalMode(ZepMode_Standard::StaticName());
    }
    else
    {
        ZepBuffer* buf = zep->GetFileBuffer(fs::path(filePath));
        // Switch the active window to show the newly opened buffer
        if (buf && zep->GetActiveTabWindow() && zep->GetActiveTabWindow()->GetActiveWindow())
        {
            zep->GetActiveTabWindow()->GetActiveWindow()->SetBuffer(buf);
        }
    }

    AddRecentFile(filePath);

    // Auto-focus the Script Editor dock tab
    ImGui::SetDockActive("EditorDock", ICON_IX_CODE "  Script Editor");

    LogDebug("Script Editor opened: %s", filePath.c_str());
}

static void SyncUIDocumentAfterSave(const fs::path& filePath);

static bool IsUntitledScriptBuffer(const ZepBuffer& buffer)
{
    fs::path filePath = buffer.GetFilePath();
    return filePath.empty() || filePath.filename().string().find("Untitled_") == 0;
}

// Zep keeps buffers of its own (the command line, search results). Only
// buffers shown as files count as the user's work.
static bool IsUnsavedScriptBuffer(const ZepBuffer& buffer)
{
    if (!buffer.HasFileFlags(FileFlags::Dirty))
        return false;
    if (buffer.HasFileFlags(FileFlags::Locked) || buffer.HasFileFlags(FileFlags::ReadOnly))
        return false;
    return !buffer.GetName().empty();
}

bool ScriptEditorWindow::HasUnsavedChanges() const
{
    return !GetUnsavedFiles().empty();
}

std::vector<std::string> ScriptEditorWindow::GetUnsavedFiles() const
{
    std::vector<std::string> files;
    if (!mInitialized || !mEditor)
        return files;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    for (auto& buf : zep->GetBuffers())
    {
        if (IsUnsavedScriptBuffer(*buf))
        {
            files.push_back(buf->GetName());
        }
    }
    return files;
}

int32_t ScriptEditorWindow::SaveAllUnsaved(int32_t* outSaved)
{
    int32_t saved = 0;
    int32_t left = 0;

    if (mInitialized && mEditor)
    {
        ZepEditor_ImGui* zep = AsZep(mEditor);
        for (auto& buf : zep->GetBuffers())
        {
            if (!IsUnsavedScriptBuffer(*buf))
                continue;

            if (IsUntitledScriptBuffer(*buf))
            {
                ++left;
                continue;
            }

            fs::path filePath = buf->GetFilePath();
            zep->SaveBuffer(*buf);
            SyncUIDocumentAfterSave(filePath);
            ++saved;
        }
    }

    if (outSaved != nullptr)
        *outSaved = saved;
    return left;
}

void ScriptEditorWindow::DoNew()
{
    if (!mInitialized)
        return;

    EnsureEditor();

    ZepEditor_ImGui* zep = AsZep(mEditor);

    // Generate a unique untitled name
    static int sUntitledCounter = 1;
    std::string name = "Untitled_" + std::to_string(sUntitledCounter++) + ".lua";

    if (!zep->GetActiveTabWindow())
    {
        zep->InitWithText(name, "");
        zep->SetGlobalMode(ZepMode_Standard::StaticName());
    }
    else
    {
        zep->GetEmptyBuffer(name);
    }
}

void ScriptEditorWindow::DoOpen()
{
    if (!mInitialized)
        return;

    std::vector<std::string> files = SYS_OpenFileDialog();
    if (!files.empty() && !files[0].empty())
    {
        OpenFile(files[0]);
    }
}

static void SyncUIDocumentAfterSave(const fs::path& filePath)
{
    std::string ext = filePath.extension().string();
    if (ext != ".xml")
        return;

    std::string pathStr = filePath.string();
    AssetManager* assetMgr = AssetManager::Get();
    if (!assetMgr)
        return;

    auto& assetMap = assetMgr->GetAssetMap();
    TypeId uiDocType = UIDocument::GetStaticType();

    for (auto& pair : assetMap)
    {
        AssetStub* stub = pair.second;
        if (!stub || stub->mType != uiDocType || !stub->mAsset)
            continue;

        UIDocument* doc = stub->mAsset->As<UIDocument>();
        if (doc && doc->GetSourceFilePath() == pathStr)
        {
            doc->Import(pathStr, nullptr);
            assetMgr->SaveAsset(*stub);
            LogDebug("UIDocument asset synced: %s", doc->GetName().c_str());
            break;
        }
    }
}

void ScriptEditorWindow::DoSave()
{
    if (!mInitialized || !mEditor)
        return;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buf = zep->GetActiveBuffer();
    if (!buf)
        return;

    fs::path filePath = buf->GetFilePath();

    // If buffer has no real path (untitled), do Save As instead
    if (filePath.empty() || filePath.filename().string().find("Untitled_") == 0)
    {
        DoSaveAs();
        return;
    }

    zep->SaveBuffer(*buf);
    LogDebug("Script Editor saved: %s", filePath.string().c_str());
    SyncUIDocumentAfterSave(filePath);
}

void ScriptEditorWindow::DoSaveAs()
{
    if (!mInitialized || !mEditor)
        return;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buf = zep->GetActiveBuffer();
    if (!buf)
        return;

    std::string savePath = SYS_SaveFileDialog();
    if (savePath.empty())
        return;

    zep->SaveBufferAs(*buf, fs::path(savePath));
    AddRecentFile(savePath);
    LogDebug("Script Editor saved as: %s", savePath.c_str());
    SyncUIDocumentAfterSave(fs::path(savePath));
}

void ScriptEditorWindow::DoCloseCurrentBuffer()
{
    if (!mInitialized || !mEditor)
        return;

    ZepEditor_ImGui* zep = AsZep(mEditor);
    ZepBuffer* buf = zep->GetActiveBuffer();
    if (!buf)
        return;

    zep->RemoveBuffer(buf);
}

// ---------------------------------------------------------------------------
// Recent files persistence
// ---------------------------------------------------------------------------
std::string ScriptEditorWindow::GetRecentFilesPath() const
{
    return JsonSettings::GetPreferencesDirectory() + "/script_editor_recent.json";
}

void ScriptEditorWindow::AddRecentFile(const std::string& filePath)
{
    // Remove duplicate if present
    auto it = std::find(mRecentFiles.begin(), mRecentFiles.end(), filePath);
    if (it != mRecentFiles.end())
    {
        mRecentFiles.erase(it);
    }

    // Insert at front
    mRecentFiles.insert(mRecentFiles.begin(), filePath);

    // Trim to max
    if (mRecentFiles.size() > kMaxRecentFiles)
    {
        mRecentFiles.resize(kMaxRecentFiles);
    }
}

void ScriptEditorWindow::LoadRecentFiles()
{
    mRecentFiles.clear();

    std::string path = GetRecentFilesPath();
    rapidjson::Document doc;
    if (!JsonSettings::LoadFromFile(path, doc))
        return;

    if (!doc.HasMember("recentFiles") || !doc["recentFiles"].IsArray())
        return;

    const auto& arr = doc["recentFiles"];
    for (rapidjson::SizeType i = 0; i < arr.Size(); ++i)
    {
        if (arr[i].IsString())
        {
            mRecentFiles.push_back(arr[i].GetString());
        }
    }
}

void ScriptEditorWindow::SaveRecentFiles()
{
    rapidjson::Document doc;
    doc.SetObject();

    rapidjson::Value arr(rapidjson::kArrayType);
    for (const auto& file : mRecentFiles)
    {
        arr.PushBack(
            rapidjson::Value(file.c_str(), doc.GetAllocator()).Move(),
            doc.GetAllocator());
    }

    doc.AddMember("recentFiles", arr, doc.GetAllocator());

    JsonSettings::EnsurePreferencesDirectory();
    JsonSettings::SaveToFile(GetRecentFilesPath(), doc);
}

#endif
