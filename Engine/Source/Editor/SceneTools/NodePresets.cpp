#if EDITOR

#include "NodePresets.h"

#include "ActionManager.h"
#include "EditorState.h"

#include "Asset.h"
#include "Nodes/Node.h"
#include "Property.h"
#include "Stream.h"
#include "Engine.h"
#include "Log.h"
#include "Utilities.h"
#include "System/System.h"

#include "imgui.h"

#include <cstring>

namespace NodePresets
{

static const uint32_t kPresetMagic = 0x53525050; // "PPRS"

static bool sSaveOpen = false;
static bool sSaveFocus = false;
static char sSaveName[64] = {};
static WeakPtr<Node> sSaveNode;

static std::string TypeDir(Node* node)
{
    return GetEngineState()->mProjectDirectory + "EditorData/Presets/" + node->GetClassName() + "/";
}

static bool SkipProperty(const std::string& name)
{
    // What makes a node this node, rather than how it is set up.
    return name == "Name" || name == "Tags" || name == "Position" || name == "Rotation" || name == "Scale";
}

std::vector<std::string> List(Node* node)
{
    std::vector<std::string> names;
    if (node == nullptr || GetEngineState()->mProjectDirectory.empty())
        return names;

    DirEntry entry;
    SYS_OpenDirectory(TypeDir(node), entry);
    while (entry.mValid)
    {
        std::string file = entry.mFilename;
        const std::string ext = ".preset";
        if (!entry.mDirectory && file.size() > ext.size() && file.compare(file.size() - ext.size(), ext.size(), ext) == 0)
            names.push_back(file.substr(0, file.size() - ext.size()));
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);
    return names;
}

bool Save(Node* node, const std::string& name)
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (node == nullptr || name.empty() || projDir.empty())
        return false;

    std::vector<Property> props;
    node->GatherProperties(props);

    Stream stream;
    stream.WriteUint32(kPresetMagic);
    stream.WriteUint32(ASSET_VERSION_CURRENT);

    uint32_t count = 0;
    for (const Property& prop : props)
        count += SkipProperty(prop.mName) ? 0 : 1;
    stream.WriteUint32(count);

    for (const Property& prop : props)
    {
        if (!SkipProperty(prop.mName))
            prop.WriteStream(stream, false);
    }

    const std::string dirs[3] = { projDir + "EditorData", projDir + "EditorData/Presets", TypeDir(node) };
    for (const std::string& dir : dirs)
    {
        std::string trimmed = (dir.back() == '/') ? dir.substr(0, dir.size() - 1) : dir;
        if (!DoesDirExist(trimmed.c_str()))
            SYS_CreateDirectory(trimmed.c_str());
    }

    const std::string path = TypeDir(node) + name + ".preset";
    if (!stream.WriteFile(path.c_str()))
    {
        LogWarning("Preset: could not write '%s'", path.c_str());
        return false;
    }

    LogDebug("Saved preset '%s' for %s", name.c_str(), node->GetClassName());
    return true;
}

bool Apply(const std::string& name, const std::vector<Node*>& targets)
{
    if (targets.empty() || targets[0] == nullptr)
        return false;

    const std::string path = TypeDir(targets[0]) + name + ".preset";
    Stream stream;
    if (!stream.ReadFile(path.c_str(), false))
        return false;

    if (stream.ReadUint32() != kPresetMagic)
    {
        LogWarning("Preset: '%s' is not a preset file", path.c_str());
        return false;
    }
    const uint32_t version = stream.ReadUint32();
    const uint32_t count = stream.ReadUint32();

    std::vector<Property> values(count);
    for (uint32_t i = 0; i < count; ++i)
        values[i].ReadStream(stream, version, false, false);

    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Apply Preset");

    for (Node* target : targets)
    {
        // A preset only applies to the node type it was saved from.
        if (target == nullptr || strcmp(target->GetClassName(), targets[0]->GetClassName()) != 0)
            continue;

        std::vector<Property> props;
        target->GatherProperties(props);

        for (Property& value : values)
        {
            for (const Property& dst : props)
            {
                if (dst.mName != value.mName || dst.GetType() != value.GetType() || dst.GetCount() != value.GetCount())
                    continue;

                for (uint32_t i = 0; i < value.GetCount(); ++i)
                {
                    Datum cell;
                    cell.SetType(value.GetType());
                    cell.SetCount(1);
                    cell.SetValue(value.GetValue(i), 0, 1);
                    am->EXE_EditProperty(target, PropertyOwnerType::Node, value.mName, i, cell);
                }
                break;
            }
        }
    }

    am->EndActionGroup();
    return true;
}

void Delete(Node* node, const std::string& name)
{
    if (node == nullptr)
        return;
    SYS_RemoveFile((TypeDir(node) + name + ".preset").c_str());
}

void DrawNodeContextItems(Node* node)
{
    if (node == nullptr || !ImGui::BeginMenu("Presets"))
        return;

    if (GetEngineState()->mProjectDirectory.empty())
    {
        ImGui::TextDisabled("Open a project to use presets.");
        ImGui::EndMenu();
        return;
    }

    if (ImGui::MenuItem("Save as Preset..."))
    {
        sSaveNode = ResolveWeakPtr<Node>(node);
        sSaveName[0] = '\0';
        sSaveOpen = true;
        sSaveFocus = true;
    }

    std::vector<std::string> names = List(node);
    if (!names.empty())
        ImGui::Separator();

    for (const std::string& name : names)
    {
        if (ImGui::BeginMenu(name.c_str()))
        {
            if (ImGui::MenuItem("Apply"))
            {
                // To the whole selection when the clicked node is part of it.
                const std::vector<Node*> selected = GetEditorState()->GetSelectedNodes();
                std::vector<Node*> targets = { node };
                if (GetEditorState()->IsNodeSelected(node))
                {
                    for (Node* sel : selected)
                    {
                        if (sel != node)
                            targets.push_back(sel);
                    }
                }
                Apply(name, targets);
            }
            if (ImGui::MenuItem("Update from This Node"))
                Save(node, name);
            if (ImGui::MenuItem("Delete"))
                Delete(node, name);
            ImGui::EndMenu();
        }
    }

    if (names.empty())
        ImGui::TextDisabled("No presets for %s yet", node->GetClassName());

    ImGui::EndMenu();
}

void DrawWindows()
{
    if (!sSaveOpen)
        return;

    Node* node = sSaveNode.Get();
    if (node == nullptr)
    {
        sSaveOpen = false;
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f));
    if (ImGui::Begin("Save Preset", &sSaveOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize))
    {
        ImGui::Text("%s settings from %s", node->GetClassName(), node->GetName().c_str());
        if (sSaveFocus)
        {
            ImGui::SetKeyboardFocusHere();
            sSaveFocus = false;
        }
        const bool enter = ImGui::InputTextWithHint("##PresetName", "Preset name", sSaveName, sizeof(sSaveName),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);

        // The name becomes a file name.
        bool valid = sSaveName[0] != '\0';
        for (const char* c = sSaveName; *c != '\0'; ++c)
            valid = valid && (strchr("/\\:*?\"<>|", *c) == nullptr);

        if (!valid)
            ImGui::BeginDisabled();
        if (ImGui::Button("Save") || (enter && valid))
        {
            Save(node, sSaveName);
            sSaveOpen = false;
        }
        if (!valid)
            ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            sSaveOpen = false;
        ImGui::TextDisabled("Name and transform are left out, so a preset can be applied anywhere.");
    }
    ImGui::End();
}

}

#endif
