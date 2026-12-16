#if EDITOR

#include "SubSceneOverrides.h"

#include "ActionManager.h"
#include "EditorImgui.h"
#include "EditorState.h"

#include "AssetManager.h"
#include "Assets/Scene.h"
#include "Clock.h"
#include "Engine.h"
#include "Log.h"
#include "NodePath.h"
#include "Property.h"
#include "Utilities.h"
#include "World.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

namespace SubSceneOverrides
{

static const float kRefreshSeconds = 0.5f;
static const ImVec4 kOverrideColor(0.40f, 0.75f, 1.00f, 1.00f);

struct Cached
{
    WeakPtr<Node> mRoot;
    float mTime = -1000.0f;
    std::vector<Entry> mEntries;
};

static std::unordered_map<Node*, Cached> sCache;

Node* GetInstanceRoot(Node* node)
{
    if (node == nullptr)
        return nullptr;
    if (!node->IsSceneLinked(false) && !node->IsSceneLinkedChild(false))
        return nullptr;

    Node* root = node->GetSubRoot();
    return (root != nullptr && root->IsSceneLinked(false)) ? root : nullptr;
}

// Where an instance sits and what it is called belong to the scene that places it.
static bool IsPlacementProperty(const std::string& name)
{
    return name == "Name" || name == "Position" || name == "Rotation";
}

static Node* FindCounterpart(Node* instanceRoot, Node* node, Node* otherRoot)
{
    if (node == instanceRoot)
        return otherRoot;
    return FindSubSceneNode(otherRoot, GetSubSceneNodeKey(instanceRoot, node), FindRelativeNodePath(instanceRoot, node));
}

static void Compute(Node* instanceRoot, std::vector<Entry>& out)
{
    out.clear();

    Scene* scene = instanceRoot->GetScene();
    Node* defaultRoot = scene ? GetEditorState()->GetSubSceneDefaultTree(scene) : nullptr;
    if (defaultRoot == nullptr)
        return;

    std::vector<Node*> nodes;
    instanceRoot->Traverse([&](Node* node)
    {
        if (node->GetSubRoot() == instanceRoot)
            nodes.push_back(node);
        return true;
    });

    for (Node* node : nodes)
    {
        Node* def = FindCounterpart(instanceRoot, node, defaultRoot);
        if (def == nullptr || def->GetType() != node->GetType())
            continue;

        std::vector<Property> liveProps;
        std::vector<Property> defProps;
        node->GatherProperties(liveProps);
        def->GatherProperties(defProps);

        for (Property& prop : liveProps)
        {
            if (prop.mType == DatumType::Function)
                continue;
            if (node == instanceRoot && IsPlacementProperty(prop.mName))
                continue;

            Property* defProp = FindProperty(defProps, prop.mName);
            if (defProp != nullptr && (defProp->mType != prop.mType || prop == *defProp))
                continue;

            Entry entry;
            entry.mNode = ResolveWeakPtr<Node>(node);
            entry.mProperty = prop.mName;
            entry.mLabel = node->GetName() + "  " + (prop.mDisplayName.empty() ? prop.mName : prop.mDisplayName);
            out.push_back(entry);
        }
    }
}

const std::vector<Entry>& GetOverrides(Node* instanceRoot)
{
    static const std::vector<Entry> sNone;
    if (instanceRoot == nullptr || instanceRoot->GetScene() == nullptr)
        return sNone;

    const float now = GetAppClock()->GetTime();

    Cached& cached = sCache[instanceRoot];
    if (cached.mRoot.Get() != instanceRoot || now - cached.mTime > kRefreshSeconds || now < cached.mTime)
    {
        // Drop records of instances that are gone before the map grows without bound.
        if (sCache.size() > 256)
        {
            for (auto it = sCache.begin(); it != sCache.end();)
            {
                if (it->first != instanceRoot && it->second.mRoot.Get() == nullptr)
                    it = sCache.erase(it);
                else
                    ++it;
            }
        }

        Cached& fresh = sCache[instanceRoot];
        fresh.mRoot = ResolveWeakPtr<Node>(instanceRoot);
        fresh.mTime = now;
        Compute(instanceRoot, fresh.mEntries);
        return fresh.mEntries;
    }

    return cached.mEntries;
}

void Invalidate()
{
    sCache.clear();
}

bool NodeHasOverrides(Node* node)
{
    Node* root = GetInstanceRoot(node);
    if (root == nullptr)
        return false;

    for (const Entry& entry : GetOverrides(root))
    {
        if (entry.mNode.Get() == node)
            return true;
    }
    return false;
}

void RevertAll(Node* instanceRoot)
{
    if (instanceRoot == nullptr)
        return;
    ActionManager::Get()->EXE_ResetScene(instanceRoot);
    Invalidate();
}

static bool SceneIsOpenInTab(Scene* scene)
{
    for (const EditScene& editScene : GetEditorState()->mEditScenes)
    {
        if (editScene.mSceneAsset.Get<Scene>() == scene)
            return true;
    }
    return false;
}

static void WriteProperty(Node* node, const Property& value)
{
    std::vector<Property> values;
    values.emplace_back();
    values.back().DeepCopy(value, true);

    std::vector<Property> props;
    node->GatherProperties(props);
    CopyPropertyValues(props, values);
}

bool ApplyToSource(Node* instanceRoot, const std::vector<Entry>& entriesIn)
{
    Scene* scene = instanceRoot ? instanceRoot->GetScene() : nullptr;
    if (scene == nullptr || entriesIn.empty())
        return false;

    if (SceneIsOpenInTab(scene))
    {
        EditorShowAlert("Apply to Prefab",
            "The linked scene is open in another tab. Close that tab first, so its copy there can't overwrite what is applied.");
        return false;
    }

    // The list the caller holds lives in the cache this function clears.
    const std::vector<Entry> entries = entriesIn;

    NodePtr oldRoot = scene->Instantiate();
    NodePtr newRoot = scene->Instantiate();
    if (oldRoot == nullptr || newRoot == nullptr)
        return false;

    // Other instances of the same scene in the open world. One that still holds the
    // linked scene's old value has no override there, so it takes the new value;
    // left alone, the stale value would be saved as an override of its own.
    std::vector<Node*> others;
    Node* worldRoot = instanceRoot->GetRoot();
    worldRoot->Traverse([&](Node* node)
    {
        if (node != instanceRoot && node->GetScene() == scene && node->IsSceneLinked(false))
            others.push_back(node);
        return true;
    });

    int32_t applied = 0;
    int32_t skipped = 0;

    for (const Entry& entry : entries)
    {
        Node* live = entry.mNode.Get();
        if (live == nullptr)
            continue;

        Node* target = FindCounterpart(instanceRoot, live, newRoot.Get());
        Node* previous = FindCounterpart(instanceRoot, live, oldRoot.Get());
        if (target == nullptr || previous == nullptr)
        {
            ++skipped;
            continue;
        }

        std::vector<Property> liveProps;
        live->GatherProperties(liveProps);
        Property* liveProp = FindProperty(liveProps, entry.mProperty);

        // A reference to another node points into this scene's tree and means
        // nothing inside the linked scene's own.
        if (liveProp == nullptr || liveProp->mType == DatumType::Node)
        {
            ++skipped;
            continue;
        }

        WriteProperty(target, *liveProp);
        ++applied;

        std::vector<Property> oldProps;
        previous->GatherProperties(oldProps);
        Property* oldProp = FindProperty(oldProps, entry.mProperty);

        for (Node* other : others)
        {
            Node* otherNode = FindCounterpart(newRoot.Get(), target, other);
            if (otherNode == nullptr || oldProp == nullptr)
                continue;

            std::vector<Property> otherProps;
            otherNode->GatherProperties(otherProps);
            Property* otherProp = FindProperty(otherProps, entry.mProperty);
            if (otherProp != nullptr && otherProp->mType == oldProp->mType && *otherProp == *oldProp)
                WriteProperty(otherNode, *liveProp);
        }
    }

    if (applied > 0)
    {
        scene->Capture(newRoot.Get());
        AssetManager::Get()->SaveAsset(scene->GetName());
        LogDebug("Applied %d override(s) from '%s' to scene '%s'", applied, instanceRoot->GetName().c_str(), scene->GetName().c_str());
    }

    oldRoot->Destroy();
    newRoot->Destroy();

    GetEditorState()->InvalidateSubSceneDefaultCache(scene);
    Invalidate();

    if (skipped > 0)
    {
        LogWarning("%d override(s) could not be applied to scene '%s' (node references, or nodes the scene does not have)",
                   skipped, scene->GetName().c_str());
    }

    return applied > 0;
}

bool ApplyPropertyToSource(Node* node, const std::string& propName)
{
    Node* root = GetInstanceRoot(node);
    if (root == nullptr)
        return false;

    Entry entry;
    entry.mNode = ResolveWeakPtr<Node>(node);
    entry.mProperty = propName;
    return ApplyToSource(root, { entry });
}

void DrawRowDecoration(Node* node)
{
    if (node == nullptr || node->GetParent() == nullptr)
        return;

    Node* root = GetInstanceRoot(node);
    if (root == nullptr)
        return;

    const std::vector<Entry>& overrides = GetOverrides(root);
    if (overrides.empty())
        return;

    int32_t own = 0;
    for (const Entry& entry : overrides)
    {
        if (entry.mNode.Get() == node)
            ++own;
    }

    // The instance's own row counts everything inside it; a child's row only its own.
    const bool isRoot = (node == root);
    if (own == 0 && !isRoot)
        return;

    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    const float midY = (min.y + max.y) * 0.5f;
    const ImU32 color = ImGui::ColorConvertFloat4ToU32(kOverrideColor);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Left of the active and visible toggles at the end of the row.
    const float dotX = right - 46.0f;
    draw->AddCircleFilled(ImVec2(dotX, midY), 3.0f, color);

    if (ImGui::IsMouseHoveringRect(ImVec2(dotX - 7.0f, min.y), ImVec2(dotX + 7.0f, max.y)))
    {
        const int32_t count = isRoot ? (int32_t)overrides.size() : own;
        ImGui::SetTooltip(isRoot ? "%d change(s) from the linked scene" : "%d changed propert%s on this node",
                          count, count == 1 ? "y" : "ies");
    }
}

void DrawNodeContextItems(Node* node)
{
    Node* root = GetInstanceRoot(node);
    if (root == nullptr || node != root)
        return;

    const std::vector<Entry>& overrides = GetOverrides(root);
    if (ImGui::MenuItem("Apply Overrides to Prefab", nullptr, false, !overrides.empty()))
        ApplyToSource(root, overrides);
}

void DrawInspectorSection(Node* node)
{
    Node* root = GetInstanceRoot(node);
    if (root == nullptr || IsPlaying())
        return;

    Scene* scene = root->GetScene();
    const std::vector<Entry>& overrides = GetOverrides(root);

    char header[160];
    snprintf(header, sizeof(header), "Linked Scene: %s  (%d change%s)###SubSceneOverrides",
             scene->GetName().c_str(), (int32_t)overrides.size(), overrides.size() == 1 ? "" : "s");

    if (!ImGui::CollapsingHeader(header))
        return;

    ImGui::PushID("SubSceneOverrides");

    if (overrides.empty())
    {
        ImGui::TextDisabled("Matches the linked scene.");
        ImGui::PopID();
        return;
    }

    bool acted = false;

    if (ImGui::Button("Revert All"))
    {
        RevertAll(root);
        acted = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Put every value back to what %s holds. Undo brings them back.", scene->GetName().c_str());

    ImGui::SameLine();
    if (!acted && ImGui::Button("Apply All to Prefab"))
    {
        ApplyToSource(root, overrides);
        acted = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Write these values into %s and save it. Every instance gets them. This can't be undone.", scene->GetName().c_str());

    if (!acted)
    {
        const float buttonWidth = ImGui::CalcTextSize("Revert").x + ImGui::CalcTextSize("Apply").x +
            ImGui::GetStyle().FramePadding.x * 4.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;

        for (int32_t i = 0; i < (int32_t)overrides.size() && !acted; ++i)
        {
            const Entry& entry = overrides[i];
            Node* target = entry.mNode.Get();
            if (target == nullptr)
                continue;

            ImGui::PushID(i);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kOverrideColor, "%s", entry.mLabel.c_str());
            if (ImGui::IsItemClicked() && target != node)
                GetEditorState()->SetSelectedNode(target);

            ImGui::SameLine(std::max(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - buttonWidth, 120.0f));
            if (ImGui::SmallButton("Revert"))
            {
                GetEditorState()->RevertPropertyToSource(target, entry.mProperty);
                Invalidate();
                acted = true;
            }
            ImGui::SameLine();
            if (!acted && ImGui::SmallButton("Apply"))
            {
                ApplyPropertyToSource(target, entry.mProperty);
                acted = true;
            }
            ImGui::PopID();
        }
    }

    ImGui::PopID();
}

}

#endif
