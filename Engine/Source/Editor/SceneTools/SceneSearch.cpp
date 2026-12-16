#if EDITOR

#include "SceneSearch.h"

#include "ActionManager.h"
#include "EditorExtras.h"
#include "EditorState.h"

#include "Asset.h"
#include "Nodes/Node.h"
#include "Property.h"
#include "World.h"
#include "Engine.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

static SceneSearch sSceneSearch;

SceneSearch* GetSceneSearch()
{
    return &sSceneSearch;
}

static std::string Lower(const std::string& text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return out;
}

static bool IsNumeric(DatumType type)
{
    return type == DatumType::Integer || type == DatumType::Float || type == DatumType::Byte || type == DatumType::Short;
}

static double NumberOf(const Property& prop, uint32_t index)
{
    switch (prop.GetType())
    {
    case DatumType::Integer: return (double)prop.GetInteger(index);
    case DatumType::Float:   return (double)prop.GetFloat(index);
    case DatumType::Byte:    return (double)prop.GetByte(index);
    case DatumType::Short:   return (double)prop.GetShort(index);
    default:                 return 0.0;
    }
}

// The value as the inspector would show it, for types that have an obvious text form.
static bool TextOf(const Property& prop, uint32_t index, std::string& out)
{
    char buffer[96];
    switch (prop.GetType())
    {
    case DatumType::Integer:
    case DatumType::Byte:
    case DatumType::Short:
        snprintf(buffer, sizeof(buffer), "%d", (int32_t)NumberOf(prop, index));
        out = buffer;
        return true;
    case DatumType::Float:
        snprintf(buffer, sizeof(buffer), "%g", prop.GetFloat(index));
        out = buffer;
        return true;
    case DatumType::Bool:
        out = prop.GetBool(index) ? "true" : "false";
        return true;
    case DatumType::String:
        out = prop.GetString(index);
        return true;
    case DatumType::Asset:
    {
        Asset* asset = prop.GetAsset(index);
        out = asset ? asset->GetName() : "";
        return true;
    }
    case DatumType::Vector:
    {
        glm::vec3 v = prop.GetVector(index);
        snprintf(buffer, sizeof(buffer), "%g %g %g", v.x, v.y, v.z);
        out = buffer;
        return true;
    }
    default:
        return false;
    }
}

static bool ParseBool(const std::string& text, bool& out)
{
    const std::string lower = Lower(text);
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") { out = true; return true; }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off") { out = false; return true; }
    return false;
}

void SceneSearch::Run()
{
    mResults.clear();
    mDirty = false;

    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (root == nullptr)
        return;

    const std::string name = Lower(mName);
    const std::string type = Lower(mType);
    const std::string tag = mTag;
    const std::string propName = Lower(mProperty);
    const std::string value = mValue;
    const Compare compare = (Compare)mCompare;

    // With every box empty there is nothing to look for; listing the whole scene helps nobody.
    if (name.empty() && type.empty() && tag.empty() && propName.empty())
        return;

    root->Traverse([&](Node* node)
    {
        if (!name.empty() && Lower(node->GetName()).find(name) == std::string::npos)
            return true;
        if (!type.empty() && Lower(node->GetClassName()).find(type) == std::string::npos)
            return true;
        if (!tag.empty() && !node->HasTag(tag))
            return true;

        if (!propName.empty())
        {
            std::vector<Property> props;
            node->GatherProperties(props);

            bool matched = false;
            for (const Property& prop : props)
            {
                if (Lower(prop.mName) != propName || prop.GetCount() == 0)
                    continue;

                // A bare property name means "has this property".
                if (value.empty())
                {
                    matched = true;
                    break;
                }

                if (IsNumeric(prop.GetType()) && compare != Compare::Contains)
                {
                    const double a = NumberOf(prop, 0);
                    const double b = atof(value.c_str());
                    matched = (compare == Compare::Equals && a == b) || (compare == Compare::NotEquals && a != b) ||
                              (compare == Compare::Less && a < b) || (compare == Compare::Greater && a > b);
                }
                else
                {
                    std::string text;
                    if (!TextOf(prop, 0, text))
                        break;
                    const std::string a = Lower(text);
                    const std::string b = Lower(value);
                    matched = (compare == Compare::Equals && a == b) || (compare == Compare::NotEquals && a != b) ||
                              (compare == Compare::Contains && a.find(b) != std::string::npos) ||
                              (compare == Compare::Less && a < b) || (compare == Compare::Greater && a > b);
                }
                break;
            }
            if (!matched)
                return true;
        }

        mResults.push_back(ResolveWeakPtr<Node>(node));
        return true;
    });
}

void SceneSearch::ApplyEdit()
{
    const std::string propName = Lower(mEditProperty);
    const std::string value = mEditValue;
    if (propName.empty())
    {
        mStatus = "Name the property to set.";
        return;
    }

    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Set Property on Search Results");

    int32_t changed = 0;
    int32_t skipped = 0;
    for (const WeakPtr<Node>& weak : mResults)
    {
        Node* node = weak.Get();
        if (node == nullptr)
            continue;

        std::vector<Property> props;
        node->GatherProperties(props);

        bool done = false;
        for (const Property& prop : props)
        {
            if (Lower(prop.mName) != propName)
                continue;

            bool ok = true;
            for (uint32_t i = 0; i < prop.GetCount() && ok; ++i)
            {
                switch (prop.GetType())
                {
                case DatumType::Integer: am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum((int32_t)atoi(value.c_str()))); break;
                case DatumType::Float:   am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum((float)atof(value.c_str()))); break;
                case DatumType::String:  am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum(value)); break;
                // One number for a vector means that number on every axis.
                case DatumType::Vector:  am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum(glm::vec3((float)atof(value.c_str())))); break;
                case DatumType::Bool:
                {
                    bool flag = false;
                    if (ParseBool(value, flag))
                        am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum(flag));
                    else
                        ok = false;
                    break;
                }
                default:
                    ok = false;
                    break;
                }
            }
            done = ok;
            break;
        }

        if (done)
            ++changed;
        else
            ++skipped;
    }

    am->EndActionGroup();

    mStatus = "Set on " + std::to_string(changed) + " node(s)";
    if (skipped > 0)
        mStatus += ", " + std::to_string(skipped) + " skipped (no such property, or a type that can't be typed in)";
    mDirty = true;
}

void SceneSearch::DrawContent()
{
    // The scene changes under the panel, so the list is refreshed a few times a second.
    mTimer -= ImGui::GetIO().DeltaTime;
    if (mTimer <= 0.0f)
    {
        mTimer = 0.5f;
        mDirty = true;
    }

    const float w = 150.0f * ImGui::GetFontSize() / 15.0f;

    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint("##SearchName", "Name contains", mName, sizeof(mName))) mDirty = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint("##SearchType", "Type contains", mType, sizeof(mType))) mDirty = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Part of the node type, such as Light, StaticMesh or Audio.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint("##SearchTag", "Has tag", mTag, sizeof(mTag))) mDirty = true;

    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint("##SearchProp", "Property", mProperty, sizeof(mProperty))) mDirty = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A property name as the inspector shows it, such as Radius, Visible or Script.\nLeave the value empty to find every node that has the property.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    static const char* kCompare[] = { "=", "not =", "<", ">", "contains" };
    if (ImGui::Combo("##SearchCompare", &mCompare, kCompare, 5)) mDirty = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint("##SearchValue", "Value", mValue, sizeof(mValue))) mDirty = true;

    if (mDirty)
        Run();

    // Count what is still alive: nodes can be deleted between refreshes.
    std::vector<Node*> alive;
    for (const WeakPtr<Node>& weak : mResults)
    {
        Node* node = weak.Get();
        if (node != nullptr && node->GetWorld() != nullptr)
            alive.push_back(node);
    }

    ImGui::Separator();
    ImGui::Text("%d found", (int32_t)alive.size());
    ImGui::SameLine();
    if (alive.empty())
        ImGui::BeginDisabled();
    if (ImGui::Button("Select All"))
    {
        GetEditorState()->SetSelectedNode(alive[0]);
        for (size_t i = 1; i < alive.size(); ++i)
            GetEditorState()->AddSelectedNode(alive[i], false);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("|  Set");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    ImGui::InputTextWithHint("##EditProp", "Property", mEditProperty, sizeof(mEditProperty));
    ImGui::SameLine();
    ImGui::TextDisabled("to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w);
    ImGui::InputTextWithHint("##EditValue", "Value", mEditValue, sizeof(mEditValue));
    ImGui::SameLine();
    if (ImGui::Button("Apply to All"))
        ApplyEdit();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Sets the property on every node found, as one undo step.\nNumbers, text and true/false can be set this way.");
    if (alive.empty())
        ImGui::EndDisabled();

    if (!mStatus.empty())
        ImGui::TextDisabled("%s", mStatus.c_str());

    ImGui::BeginChild("##SearchResults", ImVec2(0.0f, 0.0f), false);
    ImGuiListClipper clipper;
    clipper.Begin((int32_t)alive.size());
    while (clipper.Step())
    {
        for (int32_t i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            Node* node = alive[i];
            ImGui::PushID(i);
            if (ImGui::Selectable(node->GetName().c_str(), GetEditorState()->IsNodeSelected(node), ImGuiSelectableFlags_AllowDoubleClick))
            {
                if (ImGui::GetIO().KeyCtrl)
                    GetEditorState()->AddSelectedNode(node, false);
                else
                    GetEditorState()->SetSelectedNode(node);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    EditorExtras::RequestFocusSelection();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", node->GetClassName());
            ImGui::PopID();
        }
    }
    if (alive.empty() && (mName[0] || mType[0] || mTag[0] || mProperty[0]))
        ImGui::TextDisabled("Nothing in the open scene matches.");
    else if (alive.empty())
        ImGui::TextDisabled("Fill in any box above to search the open scene.");
    ImGui::EndChild();
}

#endif
