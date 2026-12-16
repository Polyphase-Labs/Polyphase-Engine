#if EDITOR

#include "SceneCheck.h"
#include "NodePath.h"
#include "AssetDatabase.h"

#include "EditorExtras.h"
#include "Utilities.h"
#include "EditorState.h"
#include "Preferences/JsonSettings.h"

#include "Assets/MaterialLite.h"
#include "Assets/StaticMesh.h"
#include "Assets/Texture.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Node3d.h"
#include "Nodes/3D/Camera3d.h"
#include "Nodes/3D/StaticMesh3d.h"
#include "World.h"
#include "Engine.h"
#include "System/System.h"

#include "document.h"
#include "imgui.h"

#include <cmath>
#include <cstring>
#include <set>

static SceneCheck sSceneCheck;

SceneCheck* GetSceneCheck()
{
    return &sSceneCheck;
}

static std::string BudgetsPath()
{
    return JsonSettings::GetPreferencesDirectory() + "/SceneCheckBudgets.json";
}

void SceneCheck::LoadBudgets()
{
    mBudgetsLoaded = true;

    // Starting points only. The texture size and power-of-two columns follow what the
    // consoles' texture units accept; the rest depends entirely on the game.
    mBudgets =
    {
        { "Desktop",  2000000, 4000, 64, 2048, 8192, false },
        { "GameCube",   60000,  400,  8,    8, 1024, true },
        { "Wii",       120000,  600,  8,   24, 1024, true },
        { "3DS",        30000,  250,  4,    4, 1024, true },
        { "PSP",        40000,  300,  4,    4,  512, true },
    };

    rapidjson::Document doc;
    if (!SYS_DoesFileExist(BudgetsPath().c_str(), false) || !JsonSettings::LoadFromFile(BudgetsPath(), doc) || !doc.IsObject())
        return;

    mTarget = JsonSettings::GetInt(doc, "target", 0);
    if (mTarget < 0 || mTarget >= (int32_t)mBudgets.size())
        mTarget = 0;

    for (Budget& budget : mBudgets)
    {
        if (!doc.HasMember(budget.mName) || !doc[budget.mName].IsArray() || doc[budget.mName].Size() < 5)
            continue;
        const rapidjson::Value& v = doc[budget.mName];
        budget.mTriangles = v[0].GetInt();
        budget.mDrawCalls = v[1].GetInt();
        budget.mLights = v[2].GetInt();
        budget.mTextureMb = v[3].GetInt();
        budget.mMaxTextureSize = v[4].GetInt();
    }
}

void SceneCheck::SaveBudgets()
{
    rapidjson::Document doc;
    doc.SetObject();
    rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();
    JsonSettings::SetInt(doc, "target", mTarget);

    for (const Budget& budget : mBudgets)
    {
        rapidjson::Value v(rapidjson::kArrayType);
        v.PushBack(budget.mTriangles, alloc).PushBack(budget.mDrawCalls, alloc).PushBack(budget.mLights, alloc)
         .PushBack(budget.mTextureMb, alloc).PushBack(budget.mMaxTextureSize, alloc);
        doc.AddMember(rapidjson::Value(budget.mName, alloc), v, alloc);
    }
    JsonSettings::SaveToFile(BudgetsPath(), doc);
}

static bool IsPowerOfTwo(uint32_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

void SceneCheck::SetTarget(const char* name)
{
    if (!mBudgetsLoaded)
        LoadBudgets();
    for (int32_t i = 0; i < (int32_t)mBudgets.size(); ++i)
    {
        if (strcmp(mBudgets[i].mName, name) == 0)
        {
            mTarget = i;
            mRefreshTimer = 0.0f;
            SaveBudgets();
        }
    }
}

const char* SceneCheck::GetTargetName()
{
    if (!mBudgetsLoaded)
        LoadBudgets();
    return mBudgets[mTarget].mName;
}

void SceneCheck::Refresh()
{
    mIssues.clear();
    mNodes = 0;
    mTriangles = 0;
    mDrawCalls = 0;
    mLights = 0;
    mTextureBytes = 0;
    mTextures = 0;

    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (root == nullptr)
        return;

    const Budget& budget = mBudgets[mTarget];
    std::set<Texture*> textures;
    bool hasCamera = false;

    auto addIssue = [&](bool error, Node* node, const std::string& text)
    {
        Issue issue;
        issue.mError = error;
        issue.mText = text;
        if (node != nullptr)
            issue.mNode = ResolveWeakPtr<Node>(node);
        mIssues.push_back(issue);
    };

    root->Traverse([&](Node* node)
    {
        // A hidden branch costs nothing to draw.
        if (!node->IsVisible())
            return false;

        ++mNodes;

        if (node->As<Camera3D>() != nullptr)
            hasCamera = true;

        if (strstr(node->GetClassName(), "Light") != nullptr)
            ++mLights;

        // Two children with one name make name lookups pick whichever comes first.
        std::set<std::string> names;
        for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
        {
            Node* child = node->GetChild((int32_t)i);
            if (!names.insert(child->GetName()).second)
                addIssue(false, child, "\"" + child->GetName() + "\" shares its name with a sibling");
        }

        if (node->IsNode3D())
        {
            const glm::vec3 scale = static_cast<Node3D*>(node)->GetWorldScale();
            if (std::fabs(scale.x) < 1e-6f || std::fabs(scale.y) < 1e-6f || std::fabs(scale.z) < 1e-6f)
                addIssue(false, node, "\"" + node->GetName() + "\" has a scale of zero on an axis");
        }

        if (StaticMesh3D* meshNode = node->As<StaticMesh3D>())
        {
            StaticMesh* mesh = meshNode->GetStaticMesh();
            if (mesh == nullptr)
            {
                addIssue(true, node, "\"" + node->GetName() + "\" has no mesh assigned");
            }
            else
            {
                mTriangles += mesh->GetNumFaces();
                ++mDrawCalls;
            }

            Material* material = meshNode->GetMaterial();
            MaterialLite* lite = material ? material->As<MaterialLite>() : nullptr;
            if (lite != nullptr)
            {
                for (uint32_t slot = 0; slot < MATERIAL_LITE_MAX_TEXTURES; ++slot)
                {
                    if (Texture* texture = lite->GetTexture(slot))
                        textures.insert(texture);
                }
            }
        }

        return true;
    });

    for (Texture* texture : textures)
    {
        const uint32_t w = texture->GetWidth();
        const uint32_t h = texture->GetHeight();
        // Counted as 32-bit: the editor holds them uncompressed. A cooked console
        // texture is usually smaller, so this errs on the side of caution.
        mTextureBytes += (int64_t)w * h * 4;

        if ((int32_t)w > budget.mMaxTextureSize || (int32_t)h > budget.mMaxTextureSize)
        {
            addIssue(true, nullptr, "Texture " + texture->GetName() + " is " + std::to_string(w) + "x" + std::to_string(h) +
                     ", over the " + std::to_string(budget.mMaxTextureSize) + " limit for " + budget.mName);
        }
        if (budget.mNeedsPowerOfTwo && (!IsPowerOfTwo(w) || !IsPowerOfTwo(h)))
        {
            addIssue(false, nullptr, "Texture " + texture->GetName() + " is " + std::to_string(w) + "x" + std::to_string(h) +
                     ", not a power of two");
        }
    }
    mTextures = (int32_t)textures.size();

    for (const std::string& lost : GetUnresolvedSubSceneOverrides())
    {
        const size_t tab = lost.find('\t');
        const size_t tab2 = tab != std::string::npos ? lost.find('\t', tab + 1) : std::string::npos;
        if (tab2 == std::string::npos)
        {
            addIssue(true, nullptr, lost);
            continue;
        }

        Node* target = root->FindChild(lost.substr(0, tab), true);
        const std::string lookAt = lost.substr(tab + 1, tab2 - tab - 1);
        if (target != nullptr && !lookAt.empty())
        {
            if (Node* inner = ResolveNodePath(target, lookAt))
                target = inner;
        }
        addIssue(true, target, lost.substr(tab2 + 1));
    }

    if (!hasCamera)
        addIssue(false, nullptr, "The scene has no camera. A fallback is used, and UI can lay out wrongly on some targets");
}

void SceneCheck::DrawMeter(const char* label, int64_t value, int32_t& budget, const char* unit)
{
    const float fraction = budget > 0 ? (float)value / (float)budget : 0.0f;
    const bool over = budget > 0 && value > budget;

    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", label);
    ImGui::SameLine(110.0f * ImGui::GetFontSize() / 15.0f);

    char text[64];
    snprintf(text, sizeof(text), "%lld / %d %s", (long long)value, budget, unit);

    if (over)
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.25f, 0.25f, 1.0f));
    else if (fraction > 0.8f)
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.65f, 0.2f, 1.0f));
    else
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.3f, 0.65f, 0.4f, 1.0f));

    const float editWidth = mEditBudgets ? 110.0f : 0.0f;
    ImGui::ProgressBar(fraction > 1.0f ? 1.0f : fraction, ImVec2(-1.0f - editWidth, 0.0f), text);
    ImGui::PopStyleColor();

    if (mEditBudgets)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        if (ImGui::InputInt("##Budget", &budget, 0))
        {
            if (budget < 0)
                budget = 0;
            SaveBudgets();
        }
    }
    ImGui::PopID();
}

void SceneCheck::DrawContent()
{
    if (!mBudgetsLoaded)
        LoadBudgets();

    // Cheap enough to keep current while the panel is open.
    mRefreshTimer -= ImGui::GetIO().DeltaTime;
    if (mRefreshTimer <= 0.0f)
    {
        mRefreshTimer = 1.0f;
        Refresh();
    }

    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::BeginCombo("Target", mBudgets[mTarget].mName))
    {
        for (int32_t i = 0; i < (int32_t)mBudgets.size(); ++i)
        {
            if (ImGui::Selectable(mBudgets[i].mName, i == mTarget))
            {
                mTarget = i;
                mRefreshTimer = 0.0f;
                SaveBudgets();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Edit budgets", &mEditBudgets);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The budgets are starting points. Set them to what your game can afford on this target.");
    ImGui::SameLine();
    ImGui::TextDisabled("%d visible nodes", mNodes);

    Budget& budget = mBudgets[mTarget];

    DrawMeter("Triangles", mTriangles, budget.mTriangles, "");
    DrawMeter("Mesh draws", mDrawCalls, budget.mDrawCalls, "");
    DrawMeter("Lights", mLights, budget.mLights, "");
    DrawMeter("Textures", mTextureBytes / (1024 * 1024), budget.mTextureMb, "MB");
    ImGui::TextDisabled("Static meshes and their textures in the open scene, counted uncompressed. %d textures in use.", mTextures);

    ImGui::Separator();

    int32_t errors = 0;
    for (const Issue& issue : mIssues)
        errors += issue.mError ? 1 : 0;

    if (mIssues.empty())
        ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.5f, 1.0f), "No problems found.");
    else
        ImGui::Text("%d problems, %d to look at", errors, (int32_t)mIssues.size() - errors);

    ImGui::BeginChild("##SceneIssues", ImVec2(0.0f, 0.0f), false);
    for (int32_t i = 0; i < (int32_t)mIssues.size(); ++i)
    {
        const Issue& issue = mIssues[i];
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_Text, issue.mError ? ImVec4(1.0f, 0.5f, 0.5f, 1.0f) : ImVec4(1.0f, 0.9f, 0.5f, 1.0f));
        const float wrapWidth = ImGui::GetContentRegionAvail().x;
        const ImVec2 textSize = ImGui::CalcTextSize(issue.mText.c_str(), nullptr, false, wrapWidth);
        const ImVec2 rowPos = ImGui::GetCursorPos();
        const bool clicked = ImGui::Selectable("##issue", false, 0, ImVec2(0.0f, textSize.y));
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 nextPos = ImGui::GetCursorPos();
        ImGui::SetCursorPos(rowPos);
        ImGui::PushTextWrapPos(rowPos.x + wrapWidth);
        ImGui::TextUnformatted(issue.mText.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SetCursorPos(nextPos);
        if (clicked)
        {
            Node* node = issue.mNode.Get();
            if (node != nullptr && node->GetWorld() != nullptr)
            {
                GetEditorState()->SetSelectedNode(node);
                EditorExtras::RequestFocusSelection();
            }
        }
        ImGui::PopStyleColor();
        if (hovered && issue.mNode.Get() != nullptr)
            ImGui::SetTooltip("Click to select \"%s\"", issue.mNode.Get()->GetName().c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
}

#endif
