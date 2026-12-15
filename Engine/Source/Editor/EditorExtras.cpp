#if EDITOR

#include "EditorExtras.h"

#include "EditorState.h"
#include "EditorIcons.h"
#include "Viewport3d.h"
#include "Favorites/FavoritesPanel.h"
#include "Preferences/JsonSettings.h"

#include "AssetManager.h"
#include "AssetDir.h"
#include "Asset.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Node3d.h"
#include "Nodes/3D/Camera3d.h"
#include "Engine.h"
#include "Log.h"
#include "Maths.h"
#include "System/System.h"

#include "document.h"
#include "imgui.h"
#include "imgui_dock.h"

#include <set>
#include <string>
#include <vector>

#define FAVORITES_DOCK ICON_MATERIAL_SYMBOLS_STAR "  Favorites"
#define SCENE_DOCK ICON_HIERARCHY "  Scene"

namespace EditorExtras
{

static bool sFocusRequested = false;

// ---------------------------------------------------------------------------
// Panel state that outlives the session: which panels are open, and which
// docks have already been given a place in the layout.
// ---------------------------------------------------------------------------

static bool sStateLoaded = false;
static std::set<std::string> sPlacedDocks;

struct PendingDock
{
    std::string mDock;
    std::string mDest;
    int32_t mFrames = 0;
};
static std::vector<PendingDock> sPendingDocks;

static std::string StatePath()
{
    return JsonSettings::GetPreferencesDirectory() + "/EditorExtras.json";
}

static void SaveState()
{
    rapidjson::Document doc;
    doc.SetObject();
    rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();

    JsonSettings::SetBool(doc, "favoritesOpen", GetFavoritesPanel()->mVisible);

    rapidjson::Value placed(rapidjson::kArrayType);
    for (const std::string& label : sPlacedDocks)
        placed.PushBack(rapidjson::Value(label.c_str(), alloc), alloc);
    doc.AddMember("placedDocks", placed, alloc);

    JsonSettings::SaveToFile(StatePath(), doc);
}

static void LoadState()
{
    if (sStateLoaded)
        return;
    sStateLoaded = true;

    rapidjson::Document doc;
    if (!SYS_DoesFileExist(StatePath().c_str(), false) || !JsonSettings::LoadFromFile(StatePath(), doc) || !doc.IsObject())
        return;

    GetFavoritesPanel()->mVisible = JsonSettings::GetBool(doc, "favoritesOpen", false);

    if (doc.HasMember("placedDocks") && doc["placedDocks"].IsArray())
    {
        for (rapidjson::SizeType i = 0; i < doc["placedDocks"].Size(); ++i)
        {
            if (doc["placedDocks"][i].IsString())
                sPlacedDocks.insert(doc["placedDocks"][i].GetString());
        }
    }
}

void PlaceNewDock(const char* dockLabel, const char* destLabel)
{
    if (sPlacedDocks.count(dockLabel) > 0)
        return;

    sPlacedDocks.insert(dockLabel);

    // The dock only exists once BeginDock has run for it, so the move happens a frame later.
    PendingDock pending;
    pending.mDock = dockLabel;
    pending.mDest = destLabel;
    pending.mFrames = 2;
    sPendingDocks.push_back(pending);
    SaveState();
}

static void RunPendingDocks()
{
    for (size_t i = 0; i < sPendingDocks.size();)
    {
        PendingDock& pending = sPendingDocks[i];
        if (--pending.mFrames > 0)
        {
            ++i;
            continue;
        }

        ImGui::DockTo("EditorDock", pending.mDock.c_str(), pending.mDest.c_str(), ImGuiDockSlot_Tab);
        ImGui::SetDockActive("EditorDock", pending.mDock.c_str());
        sPendingDocks.erase(sPendingDocks.begin() + i);
    }
}

// Draws one closable dock panel and writes the close button back to `visible`.
template <typename DrawFn>
static void DrawDock(const char* label, const char* placeNextTo, bool& visible, ImGuiWindowFlags flags, DrawFn draw)
{
    if (!visible)
        return;

    PlaceNewDock(label, placeNextTo);

    bool open = true;
    if (ImGui::BeginDock(label, &open, flags))
    {
        draw();
    }
    ImGui::EndDock();

    if (!open)
    {
        visible = false;
        SaveState();
    }
}

void DrawDocks()
{
    LoadState();
    RunPendingDocks();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));

    DrawDock(FAVORITES_DOCK, SCENE_DOCK, GetFavoritesPanel()->mVisible, 0, []() { GetFavoritesPanel()->DrawContent(); });

    ImGui::PopStyleColor();
}

static void FocusSelection()
{
    Camera3D* camera = GetEditorState()->GetEditorCamera();
    Node* node = GetEditorState()->GetSelectedNode();
    Node3D* node3d = (node && node->IsNode3D()) ? static_cast<Node3D*>(node) : nullptr;
    if (camera == nullptr || node3d == nullptr || node3d == camera)
        return;

    glm::vec3 target = node3d->GetWorldPosition();
    float radius = 0.0f;

    AABB aabb = node3d->GetHierarchyAABB();
    if (aabb.IsValid() && !aabb.IsLarge())
    {
        target = aabb.GetCenter();
        radius = aabb.GetRadius();
    }

    const float distance = glm::max(radius + 1.0f, 2.0f);
    glm::vec3 toCamera = Maths::SafeNormalize(camera->GetWorldPosition() - target);
    camera->SetWorldPosition(target + toCamera * distance);
    camera->SetWorldRotation(glm::conjugate(glm::toQuat(glm::lookAt(toCamera, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)))));
    GetEditorState()->GetViewport3D()->SetFocalDistance(distance);
}

void DrawWindows()
{
    LoadState();

    GetFavoritesPanel()->Update();

    if (sFocusRequested)
    {
        sFocusRequested = false;
        FocusSelection();
    }
}

void DrawPanelsMenu()
{
    LoadState();

    if (ImGui::MenuItem("Favorites", nullptr, GetFavoritesPanel()->mVisible))
    {
        GetFavoritesPanel()->mVisible = !GetFavoritesPanel()->mVisible;
        SaveState();
    }
}

void DrawToolsMenu()
{
}

void DrawNodeContextItems(Node* node)
{
    if (node == nullptr)
        return;

    if (ImGui::Selectable(ICON_MATERIAL_SYMBOLS_STAR "  Add to Favorites"))
    {
        const std::vector<Node*>& selected = GetEditorState()->GetSelectedNodes();
        if (selected.size() > 1 && GetEditorState()->IsNodeSelected(node))
        {
            for (Node* sel : selected)
                GetFavoritesPanel()->AddNode(sel);
        }
        else
        {
            GetFavoritesPanel()->AddNode(node);
        }
        SaveState();
    }
    ImGui::Separator();
}

void DrawAssetContextItems(AssetStub* stub, AssetDir* dir)
{
    if (stub == nullptr && dir == nullptr)
        return;

    if (ImGui::Selectable(ICON_MATERIAL_SYMBOLS_STAR "  Add to Favorites"))
    {
        if (stub != nullptr)
        {
            const std::vector<AssetStub*>& selected = GetEditorState()->GetSelectedAssetStubs();
            bool inSelection = false;
            for (AssetStub* sel : selected)
                inSelection = inSelection || (sel == stub);

            if (inSelection && selected.size() > 1)
            {
                for (AssetStub* sel : selected)
                    GetFavoritesPanel()->AddAsset(sel);
            }
            else
            {
                GetFavoritesPanel()->AddAsset(stub);
            }
        }
        else
        {
            GetFavoritesPanel()->AddFolder(dir);
        }
        SaveState();
    }
    ImGui::Separator();
}

void RequestFocusSelection()
{
    sFocusRequested = true;
}

void ShowReferences(AssetStub* stub)
{
    (void)stub;
}

}

#endif
