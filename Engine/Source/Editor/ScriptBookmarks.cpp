#if EDITOR

#include "EditorExtras.h"

#include "CommandPalette/CommandPalette.h"
#include "Hotkeys/EditorAction.h"
#include "Hotkeys/EditorHotkeyMap.h"
#include "Preferences/JsonSettings.h"
#include "ScriptEditor/ScriptEditorWindow.h"

#include "Engine.h"
#include "Log.h"
#include "Utilities.h"
#include "System/System.h"

#include "document.h"
#include "imgui.h"

#include <string>
#include <vector>

namespace EditorExtras
{

// Places in script files to jump back to. Kept per project in Saves/ScriptBookmarks.json.
struct ScriptBookmark
{
    std::string mFile;
    int32_t mLine = 1;
};

static std::vector<ScriptBookmark> sBookmarks;
static std::string sBookmarksProject;
static bool sBookmarksLoaded = false;
static int32_t sBookmarkCursor = -1;

static std::string BookmarksPath()
{
    return GetEngineState()->mProjectDirectory + "Saves/ScriptBookmarks.json";
}

static std::string FileName(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

static void LoadBookmarks()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (sBookmarksLoaded && sBookmarksProject == projDir)
        return;

    sBookmarksLoaded = true;
    sBookmarksProject = projDir;
    sBookmarks.clear();
    sBookmarkCursor = -1;

    rapidjson::Document doc;
    if (projDir.empty() || !SYS_DoesFileExist(BookmarksPath().c_str(), false) ||
        !JsonSettings::LoadFromFile(BookmarksPath(), doc) || !doc.IsObject() ||
        !doc.HasMember("bookmarks") || !doc["bookmarks"].IsArray())
    {
        return;
    }

    for (rapidjson::SizeType i = 0; i < doc["bookmarks"].Size(); ++i)
    {
        const rapidjson::Value& v = doc["bookmarks"][i];
        if (!v.IsObject() || !v.HasMember("file") || !v["file"].IsString() || !v.HasMember("line") || !v["line"].IsInt())
            continue;
        ScriptBookmark bookmark;
        bookmark.mFile = v["file"].GetString();
        bookmark.mLine = v["line"].GetInt();
        sBookmarks.push_back(bookmark);
    }
}

static void SaveBookmarks()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir.empty())
        return;

    rapidjson::Document doc;
    doc.SetObject();
    rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();
    rapidjson::Value list(rapidjson::kArrayType);
    for (const ScriptBookmark& bookmark : sBookmarks)
    {
        rapidjson::Value v(rapidjson::kObjectType);
        v.AddMember("file", rapidjson::Value(bookmark.mFile.c_str(), alloc), alloc);
        v.AddMember("line", bookmark.mLine, alloc);
        list.PushBack(v, alloc);
    }
    doc.AddMember("bookmarks", list, alloc);

    if (!DoesDirExist((projDir + "Saves").c_str()))
        SYS_CreateDirectory((projDir + "Saves").c_str());
    JsonSettings::SaveToFile(BookmarksPath(), doc);
}

static void GoToBookmark(int32_t index)
{
    if (index < 0 || index >= (int32_t)sBookmarks.size())
        return;
    sBookmarkCursor = index;
    GetScriptEditorWindow()->GoToLine(sBookmarks[index].mFile, sBookmarks[index].mLine);
}

void ToggleScriptBookmark()
{
    LoadBookmarks();

    std::string file;
    int32_t line = 0;
    if (!GetScriptEditorWindow()->GetCursorLocation(file, line))
    {
        LogWarning("Bookmark: open a script in the Script Editor first.");
        return;
    }

    for (size_t i = 0; i < sBookmarks.size(); ++i)
    {
        if (sBookmarks[i].mFile == file && sBookmarks[i].mLine == line)
        {
            sBookmarks.erase(sBookmarks.begin() + i);
            SaveBookmarks();
            LogDebug("Bookmark removed: %s:%d", FileName(file).c_str(), line);
            return;
        }
    }

    ScriptBookmark bookmark;
    bookmark.mFile = file;
    bookmark.mLine = line;
    sBookmarks.push_back(bookmark);
    SaveBookmarks();
    LogDebug("Bookmark added: %s:%d", FileName(file).c_str(), line);
}

void NextScriptBookmark()
{
    LoadBookmarks();
    if (sBookmarks.empty())
        return;
    GoToBookmark((sBookmarkCursor + 1) % (int32_t)sBookmarks.size());
}

void DrawScriptBookmarksMenu()
{
    if (!ImGui::BeginMenu("Script Bookmarks"))
        return;

    LoadBookmarks();

    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    auto shortcut = [&](EditorAction action) -> std::string
    {
        KeyBinding binding = hotkeys ? hotkeys->GetBinding(action) : KeyBinding();
        return binding.IsValid() ? EditorHotkeyMap::BindingToDisplayString(binding) : std::string();
    };

    if (ImGui::MenuItem("Toggle at Cursor", shortcut(EditorAction::Script_ToggleBookmark).c_str()))
        ToggleScriptBookmark();
    if (ImGui::MenuItem("Next Bookmark", shortcut(EditorAction::Script_NextBookmark).c_str(), false, !sBookmarks.empty()))
        NextScriptBookmark();

    if (!sBookmarks.empty())
        ImGui::Separator();

    int32_t remove = -1;
    for (int32_t i = 0; i < (int32_t)sBookmarks.size(); ++i)
    {
        ImGui::PushID(i);
        char label[160];
        snprintf(label, sizeof(label), "%s : %d", FileName(sBookmarks[i].mFile).c_str(), sBookmarks[i].mLine);
        if (ImGui::MenuItem(label))
            GoToBookmark(i);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\nRight-click to remove.", sBookmarks[i].mFile.c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            remove = i;
        ImGui::PopID();
    }

    if (remove >= 0)
    {
        sBookmarks.erase(sBookmarks.begin() + remove);
        SaveBookmarks();
    }

    ImGui::EndMenu();
}

void UpdateScriptBookmarkHotkeys()
{
    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    if (hotkeys == nullptr)
        return;

    // The ImGui query is the one that fires while the script editor has the keyboard.
    if (hotkeys->IsActionJustTriggeredImGui(EditorAction::Script_ToggleBookmark))
        ToggleScriptBookmark();
    if (hotkeys->IsActionJustTriggeredImGui(EditorAction::Script_NextBookmark))
        NextScriptBookmark();
}

void AddScriptBookmarkCommands(CommandPalette* palette)
{
    LoadBookmarks();
    for (int32_t i = 0; i < (int32_t)sBookmarks.size(); ++i)
    {
        char label[160];
        snprintf(label, sizeof(label), "Bookmark: %s : %d", FileName(sBookmarks[i].mFile).c_str(), sBookmarks[i].mLine);
        palette->AddTransient(label, "Script", [i]() { GoToBookmark(i); });
    }
}

}

#endif
