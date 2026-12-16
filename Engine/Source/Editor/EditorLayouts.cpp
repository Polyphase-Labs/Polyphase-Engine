#if EDITOR

#include "EditorExtras.h"

#include "CommandPalette/CommandPalette.h"
#include "Preferences/JsonSettings.h"

#include "Log.h"
#include "Stream.h"
#include "Utilities.h"
#include "System/System.h"

#include "imgui.h"
#include "imgui_dock.h"

#include <cstring>
#include <string>
#include <vector>

void EditorImgui_RequestDockReset();

namespace EditorExtras
{

// The saved layout text waiting to be applied. Loading replaces the dock tree, so it
// can only happen while no ImGui frame is open.
static std::string sPendingLayout;
static char sNewLayoutName[48] = {};

static std::string LayoutsDir()
{
    return JsonSettings::GetPreferencesDirectory() + "/Layouts";
}

static std::vector<std::string> ListLayouts()
{
    std::vector<std::string> names;

    DirEntry entry;
    SYS_OpenDirectory(LayoutsDir() + "/", entry);
    while (entry.mValid)
    {
        std::string file = entry.mFilename;
        const std::string ext = ".ini";
        if (!entry.mDirectory && file.size() > ext.size() && file.compare(file.size() - ext.size(), ext.size(), ext) == 0)
            names.push_back(file.substr(0, file.size() - ext.size()));
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);
    return names;
}

static bool ValidName(const char* name)
{
    if (name[0] == '\0')
        return false;
    for (const char* c = name; *c != '\0'; ++c)
    {
        if (strchr("/\\:*?\"<>|", *c) != nullptr)
            return false;
    }
    return true;
}

static void SaveLayout(const std::string& name)
{
    JsonSettings::EnsurePreferencesDirectory();
    if (!DoesDirExist(LayoutsDir().c_str()))
        SYS_CreateDirectory(LayoutsDir().c_str());

    size_t size = 0;
    const char* text = ImGui::SaveIniSettingsToMemory(&size);

    const std::string path = LayoutsDir() + "/" + name + ".ini";
    Stream stream(text, (uint32_t)size);
    if (stream.WriteFile(path.c_str()))
        LogDebug("Saved layout '%s'", name.c_str());
    else
        LogWarning("Could not save layout to %s", path.c_str());
}

static void RequestLayout(const std::string& name)
{
    const std::string path = LayoutsDir() + "/" + name + ".ini";
    Stream stream;
    if (!stream.ReadFile(path.c_str(), false) || stream.GetSize() == 0)
    {
        LogWarning("Could not read layout %s", path.c_str());
        return;
    }
    sPendingLayout.assign(stream.GetData(), stream.GetSize());
}

void BeforeNewFrame()
{
    if (sPendingLayout.empty())
        return;

    // Drop the current dock tree, then let the settings loader rebuild it from the text,
    // exactly as it does from imgui.ini at startup.
    ImGui::ShutdownDock();
    ImGui::LoadIniSettingsFromMemory(sPendingLayout.c_str(), sPendingLayout.size());
    sPendingLayout.clear();
}

void DrawLayoutsMenu()
{
    if (!ImGui::BeginMenu("Layouts"))
        return;

    std::vector<std::string> names = ListLayouts();
    for (const std::string& name : names)
    {
        if (ImGui::BeginMenu(name.c_str()))
        {
            if (ImGui::MenuItem("Apply"))
                RequestLayout(name);
            if (ImGui::MenuItem("Overwrite with Current"))
                SaveLayout(name);
            if (ImGui::MenuItem("Delete"))
                SYS_RemoveFile((LayoutsDir() + "/" + name + ".ini").c_str());
            ImGui::EndMenu();
        }
    }
    if (names.empty())
        ImGui::TextDisabled("No saved layouts");

    ImGui::Separator();

    ImGui::SetNextItemWidth(180.0f);
    const bool enter = ImGui::InputTextWithHint("##NewLayout", "Name for the current layout", sNewLayoutName,
                                                sizeof(sNewLayoutName), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    const bool valid = ValidName(sNewLayoutName);
    if (!valid)
        ImGui::BeginDisabled();
    if (ImGui::Button("Save") || (enter && valid))
    {
        SaveLayout(sNewLayoutName);
        sNewLayoutName[0] = '\0';
        ImGui::CloseCurrentPopup();
    }
    if (!valid)
        ImGui::EndDisabled();

    ImGui::Separator();
    if (ImGui::MenuItem("Reset to Default"))
        EditorImgui_RequestDockReset();

    ImGui::EndMenu();
}

void RegisterLayoutCommands()
{
    // Layouts saved later appear after the next restart; the menu always lists them all.
    for (const std::string& name : ListLayouts())
    {
        GetCommandPalette()->AddCommand("Layout: " + name, "View", [name]() { RequestLayout(name); });
    }
}

}

#endif
