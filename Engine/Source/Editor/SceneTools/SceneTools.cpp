#if EDITOR

#include "SceneTools.h"
#include "MeasureTool.h"

#include "ActionManager.h"
#include "EditorState.h"
#include "EditorIcons.h"
#include "CommandPalette/CommandPalette.h"
#include "Hotkeys/EditorAction.h"
#include "Hotkeys/EditorHotkeyMap.h"

#include "AssetManager.h"
#include "Asset.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Node3d.h"
#include "Nodes/3D/Primitive3d.h"
#include "Property.h"
#include "World.h"
#include "Engine.h"
#include "Log.h"

#include "imgui.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace SceneTools
{

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static std::vector<Node3D*> SelectedNode3Ds()
{
    std::vector<Node3D*> out;
    for (Node* node : GetEditorState()->GetSelectedNodes())
    {
        if (node != nullptr && node->IsNode3D())
            out.push_back(static_cast<Node3D*>(node));
    }
    return out;
}

static std::string Shortcut(EditorAction action)
{
    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    if (hotkeys == nullptr)
        return std::string();

    KeyBinding binding = hotkeys->GetBinding(action);
    return binding.IsValid() ? EditorHotkeyMap::BindingToDisplayString(binding) : std::string();
}

// ---------------------------------------------------------------------------
// Copy / paste: transforms and property values
// ---------------------------------------------------------------------------

static bool sHasTransform = false;
static glm::mat4 sTransform(1.0f);

static std::vector<Property> sNodeProperties;
static TypeId sNodePropertiesType = INVALID_TYPE_ID;

static Property sClipProperty;
static bool sHasClipProperty = false;

void CopyTransform()
{
    std::vector<Node3D*> nodes = SelectedNode3Ds();
    if (nodes.empty())
        return;

    sTransform = nodes[0]->GetTransform();
    sHasTransform = true;
    LogDebug("Copied the transform of %s", nodes[0]->GetName().c_str());
}

void PasteTransform()
{
    std::vector<Node3D*> nodes = SelectedNode3Ds();
    if (!sHasTransform || nodes.empty())
        return;

    std::vector<glm::mat4> transforms(nodes.size(), sTransform);
    ActionManager::Get()->EXE_EditTransforms(nodes, transforms);
}

// Properties that identify a node rather than configure it.
static bool IsIdentityProperty(const std::string& name)
{
    return name == "Name" || name == "Tags";
}

void CopyProperties()
{
    Node* node = GetEditorState()->GetSelectedNode();
    if (node == nullptr)
        return;

    std::vector<Property> props;
    node->GatherProperties(props);

    sNodeProperties.clear();
    sNodeProperties.reserve(props.size());
    for (const Property& prop : props)
    {
        if (IsIdentityProperty(prop.mName))
            continue;

        // Detach the copy from the node's memory: the node may be gone by paste time.
        sNodeProperties.emplace_back();
        sNodeProperties.back().DeepCopy(prop, true);
    }
    sNodePropertiesType = node->GetType();
    LogDebug("Copied %d properties from %s", (int32_t)sNodeProperties.size(), node->GetName().c_str());
}

void PasteProperties()
{
    const std::vector<Node*> targets = GetEditorState()->GetSelectedNodes();
    if (sNodeProperties.empty() || targets.empty())
        return;

    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Paste Properties");

    for (Node* target : targets)
    {
        if (target == nullptr)
            continue;

        std::vector<Property> props;
        target->GatherProperties(props);

        for (Property& src : sNodeProperties)
        {
            for (const Property& dst : props)
            {
                if (dst.mName != src.mName || dst.GetType() != src.GetType() || dst.GetCount() != src.GetCount())
                    continue;

                for (uint32_t i = 0; i < src.GetCount(); ++i)
                {
                    Datum cell;
                    cell.SetType(src.GetType());
                    cell.SetCount(1);
                    cell.SetValue(src.GetValue(i), 0, 1);
                    am->EXE_EditProperty(target, PropertyOwnerType::Node, src.mName, i, cell);
                }
                break;
            }
        }
    }

    am->EndActionGroup();
}

static void ApplyProperty(Object* owner, PropertyOwnerType ownerType, Property& value)
{
    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Paste Value");
    for (uint32_t i = 0; i < value.GetCount(); ++i)
    {
        Datum cell;
        cell.SetType(value.GetType());
        cell.SetCount(1);
        cell.SetValue(value.GetValue(i), 0, 1);
        am->EXE_EditPropertyOnSelection(owner, ownerType, value.mName, i, cell);
    }
    am->EndActionGroup();
}

void DrawPropertyContextMenu(Object* owner, PropertyOwnerType ownerType, Property& prop)
{
    if (owner == nullptr || !ImGui::BeginPopupContextItem("##PropValueCtx"))
        return;

    if (ImGui::MenuItem("Copy Value"))
    {
        sClipProperty = Property();
        sClipProperty.DeepCopy(prop, true);
        sClipProperty.mName = prop.mName;
        sHasClipProperty = true;
    }

    const bool canPaste = sHasClipProperty && sClipProperty.GetType() == prop.GetType() &&
        sClipProperty.GetCount() == prop.GetCount();
    if (ImGui::MenuItem("Paste Value", nullptr, false, canPaste))
    {
        Property value;
        value.DeepCopy(sClipProperty, true);
        value.mName = prop.mName;
        ApplyProperty(owner, ownerType, value);
    }

    if (ownerType == PropertyOwnerType::Node && ImGui::MenuItem("Reset to Default"))
    {
        // A fresh node of the same type holds the defaults.
        Node* node = static_cast<Node*>(owner);
        NodePtr fresh = Node::Construct(node->GetType());
        if (fresh != nullptr)
        {
            std::vector<Property> defaults;
            fresh->GatherProperties(defaults);
            for (Property& def : defaults)
            {
                if (def.mName == prop.mName && def.GetType() == prop.GetType() && def.GetCount() == prop.GetCount())
                {
                    Property value;
                    value.DeepCopy(def, true);
                    value.mName = prop.mName;
                    ApplyProperty(owner, ownerType, value);
                    break;
                }
            }
        }
    }

    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Group / ungroup
// ---------------------------------------------------------------------------

void GroupSelected()
{
    std::vector<Node*> nodes;
    for (Node* node : GetEditorState()->GetSelectedNodes())
    {
        if (node != nullptr && node->GetParent() != nullptr && !node->IsSceneLinkedChild())
            nodes.push_back(node);
    }
    if (nodes.empty())
        return;

    // Nodes already under another selected node come along with it.
    std::vector<Node*> roots;
    for (Node* node : nodes)
    {
        bool underSelected = false;
        for (Node* p = node->GetParent(); p != nullptr; p = p->GetParent())
            underSelected = underSelected || (std::find(nodes.begin(), nodes.end(), p) != nodes.end());
        if (!underSelected)
            roots.push_back(node);
    }

    Node* parent = roots[0]->GetParent();
    bool all3d = true;
    glm::vec3 centre(0.0f);
    for (Node* node : roots)
    {
        all3d = all3d && node->IsNode3D();
        if (node->IsNode3D())
            centre += static_cast<Node3D*>(node)->GetWorldPosition();
    }
    centre /= (float)roots.size();

    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Group");

    Node* group = am->EXE_SpawnNode(all3d ? Node3D::GetStaticType() : Node::GetStaticType());
    if (group != nullptr)
    {
        group->SetName("Group");
        if (group->GetParent() != parent)
            am->EXE_AttachNode(group, parent, -1, -1);
        if (all3d)
            static_cast<Node3D*>(group)->SetWorldPosition(centre);

        for (Node* node : roots)
            am->EXE_AttachNode(node, group, -1, -1);

        GetEditorState()->SetSelectedNode(group);
    }

    am->EndActionGroup();
}

void UngroupSelected()
{
    std::vector<Node*> groups;
    for (Node* node : GetEditorState()->GetSelectedNodes())
    {
        if (node != nullptr && node->GetParent() != nullptr && node->GetNumChildren() > 0 &&
            !node->IsSceneLinked() && !node->IsSceneLinkedChild())
        {
            groups.push_back(node);
        }
    }
    if (groups.empty())
        return;

    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Ungroup");

    for (Node* group : groups)
    {
        Node* parent = group->GetParent();
        std::vector<Node*> children;
        for (uint32_t i = 0; i < group->GetNumChildren(); ++i)
            children.push_back(group->GetChild((int32_t)i));
        for (Node* child : children)
            am->EXE_AttachNode(child, parent, -1, -1);
        am->EXE_DeleteNode(group);
    }

    am->EndActionGroup();
}

// ---------------------------------------------------------------------------
// Align / distribute / drop
// ---------------------------------------------------------------------------

void AlignSelected(int32_t axis, AlignMode mode)
{
    std::vector<Node3D*> nodes = SelectedNode3Ds();
    if (nodes.size() < 2 || axis < 0 || axis > 2)
        return;

    float lo = nodes[0]->GetWorldPosition()[axis];
    float hi = lo;
    for (Node3D* node : nodes)
    {
        const float v = node->GetWorldPosition()[axis];
        lo = glm::min(lo, v);
        hi = glm::max(hi, v);
    }

    float target = nodes[0]->GetWorldPosition()[axis];
    if (mode == AlignMode::Min) target = lo;
    if (mode == AlignMode::Max) target = hi;
    if (mode == AlignMode::Center) target = (lo + hi) * 0.5f;

    std::vector<glm::mat4> transforms;
    for (Node3D* node : nodes)
    {
        glm::mat4 transform = node->GetTransform();
        transform[3][axis] = target;
        transforms.push_back(transform);
    }
    ActionManager::Get()->EXE_EditTransforms(nodes, transforms);
}

void DistributeSelected(int32_t axis)
{
    std::vector<Node3D*> nodes = SelectedNode3Ds();
    if (nodes.size() < 3 || axis < 0 || axis > 2)
        return;

    std::sort(nodes.begin(), nodes.end(), [axis](Node3D* a, Node3D* b)
    {
        return a->GetWorldPosition()[axis] < b->GetWorldPosition()[axis];
    });

    const float lo = nodes.front()->GetWorldPosition()[axis];
    const float hi = nodes.back()->GetWorldPosition()[axis];
    const float step = (hi - lo) / (float)(nodes.size() - 1);

    std::vector<glm::mat4> transforms;
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        glm::mat4 transform = nodes[i]->GetTransform();
        transform[3][axis] = lo + step * (float)i;
        transforms.push_back(transform);
    }
    ActionManager::Get()->EXE_EditTransforms(nodes, transforms);
}

void DropSelectedToGround()
{
    std::vector<Node3D*> nodes = SelectedNode3Ds();
    World* world = GetWorld(0);
    if (nodes.empty() || world == nullptr)
        return;

    std::vector<Node3D*> moved;
    std::vector<glm::mat4> transforms;

    for (Node3D* node : nodes)
    {
        // Its own collision must not catch the ray.
        Primitive3D* primitive = node->As<Primitive3D>();
        const bool hadCollision = primitive != nullptr && primitive->IsCollisionEnabled();
        if (hadCollision)
            primitive->EnableCollision(false);

        const glm::vec3 start = node->GetWorldPosition();
        RayTestResult hit;
        // Group 0x02 is the engine's convention for static environment, as the single-node drop uses.
        world->RayTest(start, start + glm::vec3(0.0f, -1000.0f, 0.0f), 0x02, hit);

        if (hadCollision)
            primitive->EnableCollision(true);

        if (hit.mHitNode == nullptr)
            continue;

        glm::mat4 transform = node->GetTransform();
        transform[3][1] = hit.mHitPosition.y;
        moved.push_back(node);
        transforms.push_back(transform);
    }

    if (!moved.empty())
        ActionManager::Get()->EXE_EditTransforms(moved, transforms);
}

void DrawAlignMenu()
{
    const size_t count = SelectedNode3Ds().size();

    if (ImGui::BeginMenu("Align", count >= 2))
    {
        static const char* kAxes[3] = { "X", "Y", "Z" };
        for (int32_t axis = 0; axis < 3; ++axis)
        {
            if (ImGui::BeginMenu(kAxes[axis]))
            {
                if (ImGui::MenuItem("To First Selected")) AlignSelected(axis, AlignMode::First);
                if (ImGui::MenuItem("To Lowest"))         AlignSelected(axis, AlignMode::Min);
                if (ImGui::MenuItem("To Middle"))         AlignSelected(axis, AlignMode::Center);
                if (ImGui::MenuItem("To Highest"))        AlignSelected(axis, AlignMode::Max);
                ImGui::EndMenu();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Distribute Evenly", count >= 3))
    {
        if (ImGui::MenuItem("Along X")) DistributeSelected(0);
        if (ImGui::MenuItem("Along Y")) DistributeSelected(1);
        if (ImGui::MenuItem("Along Z")) DistributeSelected(2);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Drop Selection to Ground", nullptr, false, count >= 1))
        DropSelectedToGround();
}

// ---------------------------------------------------------------------------
// Batch rename
// ---------------------------------------------------------------------------

struct BatchRenameState
{
    bool mOpen = false;
    bool mFocus = false;
    char mBase[64] = {};
    char mFind[64] = {};
    char mReplace[64] = {};
    char mPrefix[32] = {};
    char mSuffix[32] = {};
    bool mNumber = false;
    int32_t mStart = 1;
    int32_t mDigits = 2;
};
static BatchRenameState sRename;

void OpenBatchRename()
{
    sRename.mOpen = true;
    sRename.mFocus = true;
}

static std::string BuildName(const std::string& original, int32_t index)
{
    std::string name = sRename.mBase[0] != '\0' ? std::string(sRename.mBase) : original;

    if (sRename.mFind[0] != '\0')
    {
        const std::string find = sRename.mFind;
        const std::string replace = sRename.mReplace;
        size_t pos = 0;
        while ((pos = name.find(find, pos)) != std::string::npos)
        {
            name.replace(pos, find.size(), replace);
            pos += replace.size();
        }
    }

    name = std::string(sRename.mPrefix) + name + sRename.mSuffix;

    if (sRename.mNumber)
    {
        char number[24];
        snprintf(number, sizeof(number), "%0*d", std::max(1, std::min(sRename.mDigits, 8)), sRename.mStart + index);
        name += number;
    }
    return name;
}

static void DrawBatchRename()
{
    if (!sRename.mOpen)
        return;

    const std::vector<Node*>& nodes = GetEditorState()->GetSelectedNodes();
    const std::vector<AssetStub*>& stubs = GetEditorState()->GetSelectedAssetStubs();
    const bool renameNodes = !nodes.empty();

    ImGui::SetNextWindowSize(ImVec2(520.0f, 460.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Batch Rename", &sRename.mOpen, ImGuiWindowFlags_NoCollapse))
    {
        const int32_t count = renameNodes ? (int32_t)nodes.size() : (int32_t)stubs.size();
        ImGui::Text("%d %s selected", count, renameNodes ? "nodes" : "assets");

        if (sRename.mFocus)
        {
            ImGui::SetKeyboardFocusHere();
            sRename.mFocus = false;
        }
        ImGui::InputTextWithHint("New name", "Keep each name", sRename.mBase, sizeof(sRename.mBase));
        ImGui::InputText("Find", sRename.mFind, sizeof(sRename.mFind));
        ImGui::InputText("Replace with", sRename.mReplace, sizeof(sRename.mReplace));
        ImGui::InputText("Prefix", sRename.mPrefix, sizeof(sRename.mPrefix));
        ImGui::InputText("Suffix", sRename.mSuffix, sizeof(sRename.mSuffix));
        ImGui::Checkbox("Add a number", &sRename.mNumber);
        if (sRename.mNumber)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("Start", &sRename.mStart);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputInt("Digits", &sRename.mDigits);
        }

        ImGui::Separator();

        std::vector<std::string> oldNames;
        std::vector<std::string> newNames;
        for (int32_t i = 0; i < count; ++i)
        {
            const std::string name = renameNodes ? nodes[i]->GetName() : stubs[i]->mName;
            oldNames.push_back(name);
            newNames.push_back(BuildName(name, i));
        }

        // Two assets can't share a name, and an empty name is never valid.
        bool valid = count > 0;
        std::set<std::string> seen;
        for (const std::string& name : newNames)
        {
            if (name.empty() || (!renameNodes && !seen.insert(name).second))
                valid = false;
        }

        const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        if (ImGui::BeginTable("##RenamePreview", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
                              ImVec2(0.0f, -footer)))
        {
            ImGui::TableSetupColumn("Now");
            ImGui::TableSetupColumn("After");
            ImGui::TableHeadersRow();
            for (int32_t i = 0; i < count; ++i)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(oldNames[i].c_str());
                ImGui::TableNextColumn();
                if (oldNames[i] == newNames[i])
                    ImGui::TextDisabled("%s", newNames[i].c_str());
                else
                    ImGui::TextUnformatted(newNames[i].c_str());
            }
            ImGui::EndTable();
        }

        if (!valid)
            ImGui::BeginDisabled();
        if (ImGui::Button("Rename"))
        {
            if (renameNodes)
            {
                ActionManager* am = ActionManager::Get();
                am->BeginActionGroup("Batch Rename");
                const std::vector<Node*> targets = nodes;
                for (int32_t i = 0; i < (int32_t)targets.size(); ++i)
                {
                    if (oldNames[i] != newNames[i])
                        am->EXE_EditProperty(targets[i], PropertyOwnerType::Node, "Name", 0, newNames[i]);
                }
                am->EndActionGroup();
            }
            else
            {
                const std::vector<AssetStub*> targets = stubs;
                for (int32_t i = 0; i < (int32_t)targets.size(); ++i)
                {
                    if (oldNames[i] == newNames[i] || targets[i] == nullptr)
                        continue;
                    Asset* asset = AssetManager::Get()->LoadAsset(*targets[i]);
                    if (asset != nullptr && AssetManager::Get()->RenameAsset(asset, newNames[i]))
                        AssetManager::Get()->SaveAsset(*targets[i]);
                }
            }
            sRename.mOpen = false;
        }
        if (!valid)
            ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            sRename.mOpen = false;
        if (!valid && count > 0)
        {
            ImGui::SameLine();
            ImGui::TextDisabled(renameNodes ? "A name is empty." : "Names must be unique and not empty.");
        }
        if (!renameNodes && count > 0)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("Asset renames can't be undone.");
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Selection history
// ---------------------------------------------------------------------------

struct SelectionEntry
{
    std::vector<WeakPtr<Node>> mNodes;
    uint64_t mAssetUuid = 0;
    std::string mAssetName;
};

static std::vector<SelectionEntry> sHistory;
static int32_t sHistoryIndex = -1;
static std::vector<Node*> sLastNodes;
static AssetStub* sLastStub = nullptr;

static void RecordSelection()
{
    const std::vector<Node*>& nodes = GetEditorState()->GetSelectedNodes();
    AssetStub* stub = GetEditorState()->GetSelectedAssetStub();

    if (nodes == sLastNodes && stub == sLastStub)
        return;

    const bool nodesChanged = (nodes != sLastNodes);
    sLastNodes = nodes;
    sLastStub = stub;

    SelectionEntry entry;
    if (nodesChanged)
    {
        for (Node* node : nodes)
            entry.mNodes.push_back(ResolveWeakPtr<Node>(node));
    }
    else if (stub != nullptr)
    {
        entry.mAssetUuid = stub->mUuid;
        entry.mAssetName = stub->mName;
    }

    if (entry.mNodes.empty() && entry.mAssetName.empty())
        return;

    // A new selection after going back drops the entries that were ahead.
    if (sHistoryIndex + 1 < (int32_t)sHistory.size())
        sHistory.resize(sHistoryIndex + 1);

    sHistory.push_back(entry);
    if (sHistory.size() > 64)
        sHistory.erase(sHistory.begin());
    sHistoryIndex = (int32_t)sHistory.size() - 1;
}

static bool ApplySelection(const SelectionEntry& entry)
{
    EditorState* es = GetEditorState();

    if (!entry.mAssetName.empty())
    {
        AssetStub* stub = entry.mAssetUuid != 0 ? AssetManager::Get()->GetAssetStubByUuid(entry.mAssetUuid) : nullptr;
        if (stub == nullptr)
            stub = AssetManager::Get()->GetAssetStub(entry.mAssetName);
        if (stub == nullptr)
            return false;
        es->SetSelectedAssetStub(stub);
    }
    else
    {
        bool any = false;
        for (const WeakPtr<Node>& weak : entry.mNodes)
        {
            Node* node = weak.Get();
            if (node == nullptr || node->GetWorld() == nullptr)
                continue;
            if (!any)
                es->SetSelectedNode(node);
            else
                es->AddSelectedNode(node, false);
            any = true;
        }
        if (!any)
            return false;
    }

    // Don't record the selection we just restored as a new step.
    sLastNodes = es->GetSelectedNodes();
    sLastStub = es->GetSelectedAssetStub();
    return true;
}

static void StepSelection(int32_t direction)
{
    int32_t index = sHistoryIndex + direction;
    while (index >= 0 && index < (int32_t)sHistory.size())
    {
        // Entries whose nodes were deleted are skipped.
        if (ApplySelection(sHistory[index]))
        {
            sHistoryIndex = index;
            return;
        }
        index += direction;
    }
}

void SelectionBack()
{
    StepSelection(-1);
}

void SelectionForward()
{
    StepSelection(1);
}

// ---------------------------------------------------------------------------
// Isolate
// ---------------------------------------------------------------------------

static std::vector<WeakPtr<Node>> sIsolateHidden;
static bool sIsolating = false;

bool IsIsolating()
{
    return sIsolating;
}

void EndIsolate()
{
    if (!sIsolating)
        return;

    for (const WeakPtr<Node>& weak : sIsolateHidden)
    {
        Node* node = weak.Get();
        if (node != nullptr)
            node->SetVisible(true);
    }
    sIsolateHidden.clear();
    sIsolating = false;
}

void ToggleIsolate()
{
    if (sIsolating)
    {
        EndIsolate();
        return;
    }

    const std::vector<Node*>& selected = GetEditorState()->GetSelectedNodes();
    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (selected.empty() || root == nullptr)
        return;

    // Keep the selection, everything under it, and the chain of parents above it.
    std::set<Node*> keep;
    for (Node* node : selected)
    {
        node->Traverse([&](Node* child) { keep.insert(child); return true; });
        for (Node* p = node->GetParent(); p != nullptr; p = p->GetParent())
            keep.insert(p);
    }

    root->Traverse([&](Node* node)
    {
        if (keep.count(node) > 0)
            return true;

        // Lights stay on so the isolated nodes are still lit.
        if (strstr(node->GetClassName(), "Light") != nullptr)
            return true;

        if (node->IsVisible())
        {
            node->SetVisible(false);
            sIsolateHidden.push_back(ResolveWeakPtr<Node>(node));
        }
        // Its children are hidden with it; no need to walk them.
        return false;
    });

    sIsolating = true;
}

// ---------------------------------------------------------------------------
// Play-mode frame
// ---------------------------------------------------------------------------

static bool sPlayModeTint = true;

bool& PlayModeTintEnabled()
{
    return sPlayModeTint;
}

// A small pill along the bottom edge, in the theme's own colours: popup background,
// normal text, and the accent as an outline and marker. `row` stacks pills upward.
static void DrawBanner(const char* text, const ImVec4& accent, int32_t row, float alpha)
{
    if (alpha <= 0.0f)
        return;

    const ImGuiStyle& style = ImGui::GetStyle();
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetForegroundDrawList();

    ImVec4 background = style.Colors[ImGuiCol_PopupBg];
    background.w = 0.94f * alpha;
    ImVec4 outline = accent;
    outline.w *= alpha;
    ImVec4 textColor = style.Colors[ImGuiCol_Text];
    textColor.w *= alpha;

    const ImVec2 size = ImGui::CalcTextSize(text);
    const float dot = size.y * 0.45f;
    const ImVec2 pad(style.FramePadding.x + 6.0f, style.FramePadding.y + 2.0f);
    const float width = size.x + dot + 8.0f + pad.x * 2.0f;
    const float height = size.y + pad.y * 2.0f;
    const ImVec2 min(viewport->Pos.x + (viewport->Size.x - width) * 0.5f,
                     viewport->Pos.y + viewport->Size.y - 12.0f - (height + 6.0f) * float(row + 1) + 6.0f);
    const ImVec2 max(min.x + width, min.y + height);
    const float rounding = style.FrameRounding > 0.0f ? style.FrameRounding : 3.0f;

    draw->AddRectFilled(min, max, ImGui::GetColorU32(background), rounding);
    draw->AddRect(min, max, ImGui::GetColorU32(outline), rounding, 0, 1.0f);
    draw->AddCircleFilled(ImVec2(min.x + pad.x + dot * 0.5f, (min.y + max.y) * 0.5f), dot * 0.5f, ImGui::GetColorU32(outline));
    draw->AddText(ImVec2(min.x + pad.x + dot + 8.0f, min.y + pad.y), ImGui::GetColorU32(textColor), text);
}

static void DrawOverlays()
{
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec4 accent = style.Colors[ImGuiCol_CheckMark];
    int32_t row = 0;

    static float sPlayTime = 0.0f;
    if (sPlayModeTint && IsPlayingInEditor())
    {
        // The frame stays for as long as the game runs. The sentence is a
        // reminder, not a status: it shows for a few seconds and then fades.
        ImVec4 frame = accent;
        frame.w *= 0.85f;
        ImGui::GetForegroundDrawList()->AddRect(viewport->Pos,
            ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y), ImGui::GetColorU32(frame), 0.0f, 0, 2.0f);

        sPlayTime += ImGui::GetIO().DeltaTime;
        const float alpha = glm::clamp(5.0f - sPlayTime, 0.0f, 1.0f);
        if (alpha > 0.0f)
        {
            DrawBanner("Playing: changes made now are lost when play stops", accent, row, alpha);
            ++row;
        }
    }
    else
    {
        sPlayTime = 0.0f;
    }

    if (sIsolating)
    {
        std::string text = "Isolating the selection";
        const std::string key = Shortcut(EditorAction::View_IsolateSelection);
        if (!key.empty())
            text += "  (" + key + " to show everything)";
        DrawBanner(text.c_str(), accent, row, 1.0f);
    }
}

// ---------------------------------------------------------------------------
// Per-frame
// ---------------------------------------------------------------------------

void Update()
{
    RecordSelection();
    MeasureTool::Update();

    // Isolation must not leak into play: the game runs on a copy of the scene.
    if (sIsolating && IsPlayingInEditor())
        EndIsolate();

    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    if (hotkeys == nullptr || ImGui::GetIO().WantTextInput)
        return;

    if (hotkeys->IsActionJustTriggered(EditorAction::Edit_GroupSelected))      GroupSelected();
    if (hotkeys->IsActionJustTriggered(EditorAction::Edit_BatchRename))        OpenBatchRename();
    if (hotkeys->IsActionJustTriggered(EditorAction::Edit_CopyTransform))      CopyTransform();
    if (hotkeys->IsActionJustTriggered(EditorAction::Edit_PasteTransform))     PasteTransform();
    if (hotkeys->IsActionJustTriggered(EditorAction::Select_Back))             SelectionBack();
    if (hotkeys->IsActionJustTriggered(EditorAction::Select_Forward))          SelectionForward();
    if (hotkeys->IsActionJustTriggered(EditorAction::View_IsolateSelection))   ToggleIsolate();
    if (hotkeys->IsActionJustTriggered(EditorAction::Tool_Measure))            MeasureTool::Toggle();
}

void DrawWindows()
{
    DrawBatchRename();
    DrawOverlays();
    MeasureTool::Draw();
}

void DrawNodeContextItems(Node* node)
{
    if (node == nullptr)
        return;

    if (ImGui::BeginMenu("Copy / Paste Values"))
    {
        if (ImGui::MenuItem("Copy Transform", Shortcut(EditorAction::Edit_CopyTransform).c_str(), false, node->IsNode3D()))
            CopyTransform();
        if (ImGui::MenuItem("Paste Transform", Shortcut(EditorAction::Edit_PasteTransform).c_str(), false, sHasTransform && node->IsNode3D()))
            PasteTransform();
        ImGui::Separator();
        if (ImGui::MenuItem("Copy All Properties"))
            CopyProperties();
        if (ImGui::MenuItem("Paste Properties", nullptr, false, !sNodeProperties.empty()))
            PasteProperties();
        ImGui::EndMenu();
    }

    if (ImGui::MenuItem("Group", Shortcut(EditorAction::Edit_GroupSelected).c_str()))
        GroupSelected();
    if (ImGui::MenuItem("Ungroup", nullptr, false, node->GetNumChildren() > 0 && node->GetParent() != nullptr))
        UngroupSelected();
    if (ImGui::MenuItem("Batch Rename...", Shortcut(EditorAction::Edit_BatchRename).c_str()))
        OpenBatchRename();
    if (ImGui::MenuItem(sIsolating ? "Show Everything" : "Isolate", Shortcut(EditorAction::View_IsolateSelection).c_str()))
        ToggleIsolate();
}

void RegisterCommands(CommandPalette* palette)
{
    palette->AddCommand("Copy Transform", "Edit", []() { CopyTransform(); }, Shortcut(EditorAction::Edit_CopyTransform));
    palette->AddCommand("Paste Transform", "Edit", []() { PasteTransform(); }, Shortcut(EditorAction::Edit_PasteTransform));
    palette->AddCommand("Copy All Properties", "Edit", []() { CopyProperties(); });
    palette->AddCommand("Paste Properties", "Edit", []() { PasteProperties(); });
    palette->AddCommand("Group Selected", "Edit", []() { GroupSelected(); }, Shortcut(EditorAction::Edit_GroupSelected));
    palette->AddCommand("Ungroup Selected", "Edit", []() { UngroupSelected(); });
    palette->AddCommand("Batch Rename...", "Edit", []() { OpenBatchRename(); }, Shortcut(EditorAction::Edit_BatchRename));
    palette->AddCommand("Selection: Back", "Edit", []() { SelectionBack(); }, Shortcut(EditorAction::Select_Back));
    palette->AddCommand("Selection: Forward", "Edit", []() { SelectionForward(); }, Shortcut(EditorAction::Select_Forward));
    palette->AddCommand("Isolate Selection", "View", []() { ToggleIsolate(); }, Shortcut(EditorAction::View_IsolateSelection));
    palette->AddCommand("Toggle Play-Mode Frame", "View", []() { sPlayModeTint = !sPlayModeTint; });
    palette->AddCommand("Measure Tool", "Tools", []() { MeasureTool::Toggle(); }, Shortcut(EditorAction::Tool_Measure));
    palette->AddCommand("Drop Selection to Ground", "Edit", []() { DropSelectedToGround(); });
    static const char* kAxisNames[3] = { "X", "Y", "Z" };
    for (int32_t axis = 0; axis < 3; ++axis)
    {
        const std::string name = kAxisNames[axis];
        palette->AddCommand("Align " + name + " to First Selected", "Edit", [axis]() { AlignSelected(axis, AlignMode::First); });
        palette->AddCommand("Align " + name + " to Middle", "Edit", [axis]() { AlignSelected(axis, AlignMode::Center); });
        palette->AddCommand("Distribute Evenly Along " + name, "Edit", [axis]() { DistributeSelected(axis); });
    }
}

}

#endif
