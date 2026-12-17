#if EDITOR

#include "EditorExtras.h"

#include "EditorState.h"
#include "EditorIcons.h"
#include "Viewport3d.h"
#include "Favorites/FavoritesPanel.h"
#include "CommandPalette/CommandPalette.h"
#include "AssetInsight/AssetDatabase.h"
#include "AssetInsight/ReferencesPanel.h"
#include "ActionManager.h"
#include "DebugLog/DebugLogWindow.h"
#include "SceneTools/Autosave.h"
#include "AssetInsight/StorageView.h"
#include "AssetInsight/SceneCheck.h"
#include "AssetInsight/AssetGrid.h"
#include "AssetInsight/AssetThumbnails.h"
#include "SceneTools/SceneTools.h"
#include "SceneTools/NodeMarks.h"
#include "SceneTools/NodePresets.h"
#include "SceneTools/MeasureTool.h"
#include "SceneTools/SceneSearch.h"
#include "SceneTools/SceneDiff.h"
#include "SceneTools/SubSceneOverrides.h"
#include "GamePreview/GamePreview.h"
#include "Hotkeys/EditorAction.h"
#include "Hotkeys/EditorHotkeyMap.h"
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

#include <cstring>
#include <set>
#include <string>
#include <vector>

#define FAVORITES_DOCK ICON_MATERIAL_SYMBOLS_STAR "  Favorites"
#define SCENE_DOCK ICON_HIERARCHY "  Scene"
#define ASSETS_DOCK ICON_ASSETS "  Assets"
#define REFERENCES_DOCK ICON_IC_BASELINE_LINK "  References"
#define STORAGE_DOCK ICON_MDI_TABLE_SEARCH "  Storage"
#define NOTES_DOCK ICON_MATERIAL_SYMBOLS_NOTE_ADD_SHARP "  Notes"
#define SCENE_CHECK_DOCK ICON_MATERIAL_SYMBOLS_WARNING "  Scene Check"
#define SCENE_SEARCH_DOCK ICON_IC_BASELINE_SEARCH "  Find in Scene"
#define ASSET_GRID_DOCK ICON_MATERIAL_SYMBOLS_IMAGE_SEARCH_SHARP "  Asset Grid"
#define SCENE_DIFF_DOCK ICON_MATERIAL_SYMBOLS_DOCUMENT_SEARCH_SHARP "  Scene Changes"
#define UNDO_HISTORY_DOCK "Undo History"

namespace EditorExtras
{

static bool sFocusRequested = false;
static bool sThumbnailRows = false;
static bool sUndoHistoryVisible = false;

// ---------------------------------------------------------------------------
// Panel state that outlives the session: which panels are open, and which
// docks have already been given a place in the layout.
// ---------------------------------------------------------------------------

static bool sStateLoaded = false;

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

    JsonSettings::SetBool(doc, "favoritesOpen", GetFavoritesPanel()->mVisible);
    JsonSettings::SetBool(doc, "referencesOpen", GetReferencesPanel()->mVisible);
    JsonSettings::SetBool(doc, "storageOpen", GetStorageView()->mVisible);
    JsonSettings::SetBool(doc, "notesOpen", NodeMarks::Get()->mNotesVisible);
    JsonSettings::SetBool(doc, "sceneCheckOpen", GetSceneCheck()->mVisible);
    JsonSettings::SetBool(doc, "sceneSearchOpen", GetSceneSearch()->mVisible);
    JsonSettings::SetBool(doc, "assetGridOpen", GetAssetGrid()->mVisible);
    JsonSettings::SetBool(doc, "sceneDiffOpen", GetSceneDiff()->mVisible);
    JsonSettings::SetBool(doc, "undoHistoryOpen", sUndoHistoryVisible);
    JsonSettings::SetBool(doc, "thumbnailRows", sThumbnailRows);
    JsonSettings::SetBool(doc, "playModeFrame", SceneTools::PlayModeTintEnabled());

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
    GetReferencesPanel()->mVisible = JsonSettings::GetBool(doc, "referencesOpen", false);
    GetStorageView()->mVisible = JsonSettings::GetBool(doc, "storageOpen", false);
    NodeMarks::Get()->mNotesVisible = JsonSettings::GetBool(doc, "notesOpen", false);
    GetSceneCheck()->mVisible = JsonSettings::GetBool(doc, "sceneCheckOpen", false);
    GetSceneSearch()->mVisible = JsonSettings::GetBool(doc, "sceneSearchOpen", false);
    GetAssetGrid()->mVisible = JsonSettings::GetBool(doc, "assetGridOpen", false);
    GetSceneDiff()->mVisible = JsonSettings::GetBool(doc, "sceneDiffOpen", false);
    sUndoHistoryVisible = JsonSettings::GetBool(doc, "undoHistoryOpen", false);
    sThumbnailRows = JsonSettings::GetBool(doc, "thumbnailRows", false);
    SceneTools::PlayModeTintEnabled() = JsonSettings::GetBool(doc, "playModeFrame", true);
}

void PlaceNewDock(const char* dockLabel, const char* destLabel)
{
    if (ImGui::DockExists("EditorDock", dockLabel))
        return;

    for (const PendingDock& queued : sPendingDocks)
    {
        if (queued.mDock == dockLabel)
            return;
    }

    // The dock only exists once BeginDock has run for it, so the move happens a frame later.
    PendingDock pending;
    pending.mDock = dockLabel;
    pending.mDest = destLabel;
    pending.mFrames = 2;
    sPendingDocks.push_back(pending);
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

// Every step that can be undone or redone, oldest first. Clicking a row goes
// back or forward to the state right after that step.
static void DrawUndoHistory()
{
    ActionManager* am = ActionManager::Get();
    const std::vector<Action*>& history = am->GetActionHistory();
    const std::vector<Action*>& future = am->GetActionFuture();

    if (history.empty() && future.empty())
    {
        ImGui::TextDisabled("Nothing to undo in this scene yet.");
        return;
    }

    int32_t jumpTo = -1;
    const int32_t applied = (int32_t)history.size();

    if (ImGui::Selectable("(scene as opened)", applied == 0))
        jumpTo = 0;

    for (int32_t i = 0; i < applied; ++i)
    {
        ImGui::PushID(i);
        char label[160];
        snprintf(label, sizeof(label), "%d  %s", i + 1, history[i]->GetName());
        if (ImGui::Selectable(label, i == applied - 1))
            jumpTo = i + 1;
        if (i == applied - 1 && ImGui::IsWindowAppearing())
            ImGui::SetScrollHereY(1.0f);
        ImGui::PopID();
    }

    // The redo stack is newest-undone last, so it reads backwards.
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    for (int32_t i = (int32_t)future.size() - 1; i >= 0; --i)
    {
        const int32_t step = applied + ((int32_t)future.size() - i);
        ImGui::PushID(1000000 + i);
        char label[160];
        snprintf(label, sizeof(label), "%d  %s", step, future[i]->GetName());
        if (ImGui::Selectable(label, false))
            jumpTo = step;
        ImGui::PopID();
    }
    ImGui::PopStyleColor();

    if (jumpTo >= 0 && jumpTo != applied)
    {
        am->UndoRedoTo(jumpTo);
    }
}

void DrawDocks()
{
    LoadState();
    RunPendingDocks();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));

    DrawDock(FAVORITES_DOCK, SCENE_DOCK, GetFavoritesPanel()->mVisible, 0, []() { GetFavoritesPanel()->DrawContent(); });
    DrawDock(REFERENCES_DOCK, ASSETS_DOCK, GetReferencesPanel()->mVisible, 0, []() { GetReferencesPanel()->DrawContent(); });
    DrawDock(STORAGE_DOCK, ASSETS_DOCK, GetStorageView()->mVisible, 0, []() { GetStorageView()->DrawContent(); });
    DrawDock(NOTES_DOCK, ASSETS_DOCK, NodeMarks::Get()->mNotesVisible, 0, []() { NodeMarks::Get()->DrawNotesPanel(); });
    DrawDock(SCENE_CHECK_DOCK, ASSETS_DOCK, GetSceneCheck()->mVisible, 0, []() { GetSceneCheck()->DrawContent(); });
    DrawDock(SCENE_SEARCH_DOCK, ASSETS_DOCK, GetSceneSearch()->mVisible, 0, []() { GetSceneSearch()->DrawContent(); });
    DrawDock(ASSET_GRID_DOCK, ASSETS_DOCK, GetAssetGrid()->mVisible, 0, []() { GetAssetGrid()->DrawContent(); });
    DrawDock(SCENE_DIFF_DOCK, ASSETS_DOCK, GetSceneDiff()->mVisible, 0, []() { GetSceneDiff()->DrawContent(); });
    DrawDock(UNDO_HISTORY_DOCK, ASSETS_DOCK, sUndoHistoryVisible, 0, []() { DrawUndoHistory(); });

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

void TogglePanel(Panel panel)
{
    LoadState();

    switch (panel)
    {
    case Panel::Favorites: GetFavoritesPanel()->mVisible = !GetFavoritesPanel()->mVisible; break;
    case Panel::References: GetReferencesPanel()->mVisible = !GetReferencesPanel()->mVisible; break;
    case Panel::Storage: GetStorageView()->mVisible = !GetStorageView()->mVisible; break;
    case Panel::Notes: NodeMarks::Get()->mNotesVisible = !NodeMarks::Get()->mNotesVisible; break;
    case Panel::SceneCheck: GetSceneCheck()->mVisible = !GetSceneCheck()->mVisible; break;
    case Panel::SceneSearch: GetSceneSearch()->mVisible = !GetSceneSearch()->mVisible; break;
    case Panel::AssetGrid: GetAssetGrid()->mVisible = !GetAssetGrid()->mVisible; break;
    case Panel::SceneDiff:
        GetSceneDiff()->mVisible = !GetSceneDiff()->mVisible;
        if (GetSceneDiff()->mVisible)
            GetSceneDiff()->Refresh();
        break;
    case Panel::UndoHistory: sUndoHistoryVisible = !sUndoHistoryVisible; break;
    }
    SaveState();
}

static void UpdateHotkeys()
{
    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    if (hotkeys == nullptr)
        return;

    if (hotkeys->IsActionJustTriggered(EditorAction::UI_CommandPalette))
    {
        if (GetCommandPalette()->IsOpen())
            GetCommandPalette()->Close();
        else
            GetCommandPalette()->Open();
    }
}

void DrawWindows()
{
    LoadState();

    static bool sCommandsRegistered = false;
    if (!sCommandsRegistered)
    {
        sCommandsRegistered = true;
        RegisterPaletteCommands();
        SceneTools::RegisterCommands(GetCommandPalette());
        RegisterLayoutCommands();
        GetCommandPalette()->SetProvider([](CommandPalette* palette) { AddScriptBookmarkCommands(palette); });
    }

    UpdateHotkeys();
    UpdateScriptBookmarkHotkeys();
    SceneTools::Update();
    SceneTools::DrawWindows();
    Autosave::Update();
    Autosave::DrawWindows();
    GetDebugLogWindow()->DrawToast();
    NodeMarks::Get()->DrawWindows();
    NodePresets::DrawWindows();
    GetCommandPalette()->Draw();
    AssetDatabase::Get()->Update();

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
        TogglePanel(Panel::Favorites);
    if (ImGui::MenuItem("References", nullptr, GetReferencesPanel()->mVisible))
        TogglePanel(Panel::References);
    if (ImGui::MenuItem("Storage", nullptr, GetStorageView()->mVisible))
        TogglePanel(Panel::Storage);
    if (ImGui::MenuItem("Notes", nullptr, NodeMarks::Get()->mNotesVisible))
        TogglePanel(Panel::Notes);
    if (ImGui::MenuItem("Scene Check", nullptr, GetSceneCheck()->mVisible))
        TogglePanel(Panel::SceneCheck);
    if (ImGui::MenuItem("Find in Scene", nullptr, GetSceneSearch()->mVisible))
        TogglePanel(Panel::SceneSearch);
    if (ImGui::MenuItem("Asset Grid", nullptr, GetAssetGrid()->mVisible))
        TogglePanel(Panel::AssetGrid);
    if (ImGui::MenuItem("Scene Changes", nullptr, GetSceneDiff()->mVisible))
        TogglePanel(Panel::SceneDiff);
    if (ImGui::MenuItem("Undo History", nullptr, sUndoHistoryVisible))
        TogglePanel(Panel::UndoHistory);
    ImGui::Separator();
    if (ImGui::MenuItem("Thumbnails in Asset Browser", nullptr, sThumbnailRows))
        ToggleThumbnailRows();
}

void DrawToolsMenu()
{
    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    std::string shortcut = hotkeys ? EditorHotkeyMap::BindingToDisplayString(hotkeys->GetBinding(EditorAction::UI_CommandPalette)) : std::string();
    if (ImGui::MenuItem("Command Palette...", shortcut.c_str()))
        GetCommandPalette()->Open();
    if (ImGui::MenuItem("Measure", nullptr, MeasureTool::IsActive()))
        MeasureTool::Toggle();
    DrawScriptBookmarksMenu();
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
    SubSceneOverrides::DrawNodeContextItems(node);
    SceneTools::DrawNodeContextItems(node);
    NodeMarks::Get()->DrawNodeContextItems(node);
    NodePresets::DrawNodeContextItems(node);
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
    if (stub != nullptr && ImGui::Selectable(ICON_IC_BASELINE_LINK "  Find References"))
        ShowReferences(stub);
    ImGui::Separator();
}

void DrawNodeRowDecoration(Node* node)
{
    NodeMarks::Get()->DrawRowDecoration(node);
    SubSceneOverrides::DrawRowDecoration(node);
}

void DrawEditMenu()
{
    auto shortcut = [](EditorAction action) -> std::string
    {
        EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
        KeyBinding binding = hotkeys ? hotkeys->GetBinding(action) : KeyBinding();
        return binding.IsValid() ? EditorHotkeyMap::BindingToDisplayString(binding) : std::string();
    };

    const bool hasNodes = !GetEditorState()->GetSelectedNodes().empty();

    if (ImGui::MenuItem("Copy Transform", shortcut(EditorAction::Edit_CopyTransform).c_str(), false, hasNodes))
        SceneTools::CopyTransform();
    if (ImGui::MenuItem("Paste Transform", shortcut(EditorAction::Edit_PasteTransform).c_str(), false, hasNodes))
        SceneTools::PasteTransform();
    if (ImGui::MenuItem("Group", shortcut(EditorAction::Edit_GroupSelected).c_str(), false, hasNodes))
        SceneTools::GroupSelected();
    if (ImGui::MenuItem("Ungroup", nullptr, false, hasNodes))
        SceneTools::UngroupSelected();
    if (ImGui::MenuItem("Batch Rename...", shortcut(EditorAction::Edit_BatchRename).c_str()))
        SceneTools::OpenBatchRename();
    SceneTools::DrawAlignMenu();
    ImGui::Separator();
    if (ImGui::MenuItem("Selection Back", shortcut(EditorAction::Select_Back).c_str()))
        SceneTools::SelectionBack();
    if (ImGui::MenuItem("Selection Forward", shortcut(EditorAction::Select_Forward).c_str()))
        SceneTools::SelectionForward();
    if (ImGui::MenuItem("Isolate Selection", shortcut(EditorAction::View_IsolateSelection).c_str(), SceneTools::IsIsolating()))
        SceneTools::ToggleIsolate();
}

void OnBeforeSceneCapture()
{
    SceneTools::EndIsolate();
}

void PreviewAs(const char* target)
{
    // The Game Preview's console lighting follows its preset name when no build target
    // is set, so picking the preset is what switches the look.
    const bool desktop = strcmp(target, "Desktop") == 0;
    GetGamePreview()->SelectPresetByName(desktop ? "Project Settings" : target);
    GetSceneCheck()->SetTarget(target);
}

void DrawPreviewAsMenu()
{
    if (!ImGui::BeginMenu("Preview As"))
        return;

    static const char* kTargets[] = { "Desktop", "GameCube", "Wii", "3DS", "PSP" };
    const char* current = GetSceneCheck()->GetTargetName();
    for (const char* target : kTargets)
    {
        if (ImGui::MenuItem(target, nullptr, strcmp(current, target) == 0))
            PreviewAs(target);
    }
    ImGui::Separator();
    ImGui::TextDisabled("Sets the Game Preview resolution and the Scene Check budget.");
    ImGui::EndMenu();
}

void ToggleThumbnailRows()
{
    LoadState();
    sThumbnailRows = !sThumbnailRows;
    SaveState();
}

float DrawAssetRowThumbnail(AssetStub* stub)
{
    if (!sThumbnailRows || !AssetThumbnails::IsSupported(stub))
        return 0.0f;

    const float size = ImGui::GetTextLineHeight() * 2.6f;

    // Rows scrolled out of view don't ask for a picture, so only what is on screen gets loaded.
    ImTextureID image = ImGui::IsRectVisible(ImVec2(size, size)) ? AssetThumbnails::Get(stub) : (ImTextureID)0;
    if (image != 0)
        ImGui::Image(image, ImVec2(size, size));
    else
        ImGui::Dummy(ImVec2(size, size));
    ImGui::SameLine();
    return size;
}

void RenderOffscreen()
{
    AssetThumbnails::Render();
}

void RequestFocusSelection()
{
    sFocusRequested = true;
}

void ShowReferences(AssetStub* stub)
{
    LoadState();
    GetReferencesPanel()->SetTarget(stub);
    SaveState();
    ImGui::SetDockActive("EditorDock", REFERENCES_DOCK);
}

}

#endif
