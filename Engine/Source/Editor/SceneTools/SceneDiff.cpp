#if EDITOR

#include "SceneDiff.h"

#include "EditorExtras.h"
#include "EditorState.h"

#include "Asset.h"
#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "Property.h"
#include "Stream.h"
#include "World.h"
#include "Engine.h"

#include "imgui.h"

#include <cstring>
#include <unordered_map>

static SceneDiff sSceneDiff;

SceneDiff* GetSceneDiff()
{
    return &sSceneDiff;
}

static std::string ValueText(const Property& prop)
{
    std::string out;
    char buffer[96];
    const uint32_t count = prop.GetCount();

    for (uint32_t i = 0; i < count && i < 4; ++i)
    {
        if (i > 0)
            out += ", ";

        switch (prop.GetType())
        {
        case DatumType::Integer: snprintf(buffer, sizeof(buffer), "%d", prop.GetInteger(i)); out += buffer; break;
        case DatumType::Byte:    snprintf(buffer, sizeof(buffer), "%d", (int32_t)prop.GetByte(i)); out += buffer; break;
        case DatumType::Short:   snprintf(buffer, sizeof(buffer), "%d", (int32_t)prop.GetShort(i)); out += buffer; break;
        case DatumType::Float:   snprintf(buffer, sizeof(buffer), "%g", prop.GetFloat(i)); out += buffer; break;
        case DatumType::Bool:    out += prop.GetBool(i) ? "true" : "false"; break;
        case DatumType::String:  out += "\"" + prop.GetString(i) + "\""; break;
        case DatumType::Vector2D:
        {
            const glm::vec2& v = prop.GetVector2D(i);
            snprintf(buffer, sizeof(buffer), "(%g, %g)", v.x, v.y);
            out += buffer;
            break;
        }
        case DatumType::Vector:
        {
            const glm::vec3& v = prop.GetVector(i);
            snprintf(buffer, sizeof(buffer), "(%g, %g, %g)", v.x, v.y, v.z);
            out += buffer;
            break;
        }
        case DatumType::Color:
        {
            const glm::vec4& v = prop.GetColor(i);
            snprintf(buffer, sizeof(buffer), "(%g, %g, %g, %g)", v.x, v.y, v.z, v.w);
            out += buffer;
            break;
        }
        case DatumType::Asset:
        {
            Asset* asset = prop.GetAsset(i);
            out += asset ? asset->GetName() : "none";
            break;
        }
        default:
            out += "...";
            break;
        }
    }

    if (count > 4)
        out += ", ...";
    return out;
}

// Two properties hold the same value when they serialize to the same bytes.
static bool SameValue(const Property& a, const Property& b)
{
    if (a.GetType() != b.GetType() || a.GetCount() != b.GetCount())
        return false;

    Stream sa;
    Stream sb;
    a.WriteStream(sa, false);
    b.WriteStream(sb, false);
    return sa.GetPos() == sb.GetPos() && memcmp(sa.GetData(), sb.GetData(), sa.GetPos()) == 0;
}

static std::string PathOf(const std::vector<SceneNodeDef>& defs, int32_t index)
{
    std::string path;
    int32_t guard = 0;
    while (index >= 0 && index < (int32_t)defs.size() && guard++ < 256)
    {
        path = path.empty() ? defs[index].mName : (defs[index].mName + "/" + path);
        if (index == 0)
            break;
        index = defs[index].mParentIndex;
    }
    return path;
}

void SceneDiff::Refresh()
{
    mEntries.clear();
    mStatus.clear();
    mHasRun = true;

    EditScene* editScene = GetEditorState()->GetEditScene();
    Scene* saved = editScene ? editScene->mSceneAsset.Get<Scene>() : nullptr;
    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;

    if (saved == nullptr)
    {
        mSceneName.clear();
        mStatus = "This scene has never been saved, so there is nothing to compare it with.";
        return;
    }
    if (root == nullptr)
    {
        mStatus = "The scene is empty.";
        return;
    }
    mSceneName = saved->GetName();

    // The live tree, captured exactly as a save would capture it.
    Scene* live = new Scene();
    live->Capture(root);

    const std::vector<SceneNodeDef>& oldDefs = saved->GetNodeDefs();
    const std::vector<SceneNodeDef>& newDefs = live->GetNodeDefs();

    // Nodes are matched by persistent id; a node saved before ids existed is matched by path.
    auto keyOf = [](const std::vector<SceneNodeDef>& defs, int32_t i) -> std::string
    {
        if (defs[i].mPersistentUuid != 0)
            return "u" + std::to_string(defs[i].mPersistentUuid);
        return "p" + PathOf(defs, i);
    };

    std::unordered_map<std::string, int32_t> oldByKey;
    for (int32_t i = 0; i < (int32_t)oldDefs.size(); ++i)
        oldByKey[keyOf(oldDefs, i)] = i;

    std::unordered_map<std::string, int32_t> newByKey;
    for (int32_t i = 0; i < (int32_t)newDefs.size(); ++i)
        newByKey[keyOf(newDefs, i)] = i;

    for (int32_t i = 0; i < (int32_t)newDefs.size(); ++i)
    {
        const SceneNodeDef& now = newDefs[i];
        auto it = oldByKey.find(keyOf(newDefs, i));
        if (it == oldByKey.end())
        {
            Entry entry;
            entry.mKind = Kind::Added;
            entry.mPath = PathOf(newDefs, i);
            entry.mUuid = now.mPersistentUuid;
            mEntries.push_back(entry);
            continue;
        }

        const SceneNodeDef& before = oldDefs[it->second];
        Entry entry;
        entry.mKind = Kind::Changed;
        entry.mPath = PathOf(newDefs, i);
        entry.mUuid = now.mPersistentUuid;

        if (before.mName != now.mName)
            entry.mDetails.push_back("Renamed from \"" + before.mName + "\"");

        if (i > 0 && it->second > 0)
        {
            const std::string oldParent = PathOf(oldDefs, before.mParentIndex);
            const std::string newParent = PathOf(newDefs, now.mParentIndex);
            // A rename further up changes every path below it; only report a real move.
            const bool parentKeysMatch = before.mParentIndex >= 0 && now.mParentIndex >= 0 &&
                before.mParentIndex < (int32_t)oldDefs.size() && now.mParentIndex < (int32_t)newDefs.size() &&
                keyOf(oldDefs, before.mParentIndex) == keyOf(newDefs, now.mParentIndex);
            if (!parentKeysMatch && oldParent != newParent)
                entry.mDetails.push_back("Moved from under \"" + oldParent + "\"");
        }

        if (before.mType != now.mType)
            entry.mDetails.push_back("Node type changed");

        for (const Property& prop : now.mProperties)
        {
            if (prop.mName == "Name")
                continue;

            const Property* match = nullptr;
            for (const Property& oldProp : before.mProperties)
            {
                if (oldProp.mName == prop.mName)
                {
                    match = &oldProp;
                    break;
                }
            }

            if (match == nullptr)
                entry.mDetails.push_back(prop.mName + ": set to " + ValueText(prop));
            else if (!SameValue(*match, prop))
                entry.mDetails.push_back(prop.mName + ": " + ValueText(*match) + "  ->  " + ValueText(prop));
        }

        for (const Property& oldProp : before.mProperties)
        {
            bool stillThere = false;
            for (const Property& prop : now.mProperties)
                stillThere = stillThere || (prop.mName == oldProp.mName);
            if (!stillThere && oldProp.mName != "Name")
                entry.mDetails.push_back(oldProp.mName + ": back to its default");
        }

        if (!entry.mDetails.empty())
            mEntries.push_back(entry);
    }

    for (int32_t i = 0; i < (int32_t)oldDefs.size(); ++i)
    {
        if (newByKey.find(keyOf(oldDefs, i)) == newByKey.end())
        {
            Entry entry;
            entry.mKind = Kind::Removed;
            entry.mPath = PathOf(oldDefs, i);
            mEntries.push_back(entry);
        }
    }

    delete live;

    if (mEntries.empty())
        mStatus = "No changes since the last save.";
}

void SceneDiff::DrawContent()
{
    if (!mHasRun)
        Refresh();

    if (ImGui::Button("Compare with Saved"))
        Refresh();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Compares the scene as it is now with the version on disk.");
    if (!mSceneName.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", mSceneName.c_str());
    }

    int32_t added = 0, removed = 0, changed = 0;
    for (const Entry& entry : mEntries)
    {
        added += entry.mKind == Kind::Added ? 1 : 0;
        removed += entry.mKind == Kind::Removed ? 1 : 0;
        changed += entry.mKind == Kind::Changed ? 1 : 0;
    }

    if (!mStatus.empty())
        ImGui::TextDisabled("%s", mStatus.c_str());
    else
        ImGui::Text("%d added, %d removed, %d changed", added, removed, changed);

    ImGui::Separator();
    ImGui::BeginChild("##DiffList", ImVec2(0.0f, 0.0f), false);

    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;

    for (int32_t i = 0; i < (int32_t)mEntries.size(); ++i)
    {
        const Entry& entry = mEntries[i];
        ImGui::PushID(i);

        const char* tag = entry.mKind == Kind::Added ? "+ " : (entry.mKind == Kind::Removed ? "- " : "~ ");
        const ImVec4 color = entry.mKind == Kind::Added ? ImVec4(0.5f, 0.9f, 0.55f, 1.0f)
            : (entry.mKind == Kind::Removed ? ImVec4(1.0f, 0.5f, 0.5f, 1.0f) : ImVec4(1.0f, 0.9f, 0.5f, 1.0f));

        ImGui::PushStyleColor(ImGuiCol_Text, color);
        const bool clicked = ImGui::Selectable((std::string(tag) + entry.mPath).c_str());
        ImGui::PopStyleColor();

        // A removed node no longer exists to select.
        if (clicked && entry.mKind != Kind::Removed && entry.mUuid != 0 && root != nullptr)
        {
            Node* found = nullptr;
            root->ForEach([&](Node* node) -> bool
            {
                if (node->GetPersistentUuid() == entry.mUuid)
                {
                    found = node;
                    return false;
                }
                return true;
            });
            if (found != nullptr)
            {
                GetEditorState()->SetSelectedNode(found);
                EditorExtras::RequestFocusSelection();
            }
        }

        for (const std::string& detail : entry.mDetails)
        {
            ImGui::Indent();
            ImGui::TextDisabled("%s", detail.c_str());
            ImGui::Unindent();
        }
        ImGui::PopID();
    }

    ImGui::EndChild();
}

#endif
