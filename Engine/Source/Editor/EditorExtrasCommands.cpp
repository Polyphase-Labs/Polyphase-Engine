#if EDITOR

#include "EditorExtras.h"

#include "CommandPalette/CommandPalette.h"
#include "Favorites/FavoritesPanel.h"

#include "ActionManager.h"
#include "EditorImgui.h"
#include "EditorState.h"
#include "Grid.h"
#include "Hotkeys/EditorAction.h"
#include "Hotkeys/EditorHotkeyMap.h"
#include "Hotkeys/EditorHotkeysWindow.h"
#include "AppSettings/AppSettingsWindow.h"
#include "CliTerminal/TerminalPanel.h"
#include "Git/GitWorkspaceWindow.h"
#include "MemorySnapshot/MemorySnapshotWindow.h"
#include "Packaging/PackagingWindow.h"
#include "Preferences/PreferencesWindow.h"

#include "Nodes/3D/Spline3d.h"
#include "Renderer.h"
#include "Engine.h"

#include <string>

void EditorImgui_RequestDockReset();

namespace EditorExtras
{

static std::string Shortcut(EditorAction action)
{
    EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
    if (hotkeys == nullptr)
        return std::string();

    KeyBinding binding = hotkeys->GetBinding(action);
    return binding.IsValid() ? EditorHotkeyMap::BindingToDisplayString(binding) : std::string();
}

// An editor action whose handler polls its hotkey: fire it through the hotkey map.
static void AddAction(const char* label, const char* category, EditorAction action)
{
    GetCommandPalette()->AddCommand(label, category,
        [action]() { EditorHotkeyMap::Get()->TriggerAction(action); },
        Shortcut(action));
}

static void AddPanel(const char* label, bool EditorState::* flag)
{
    GetCommandPalette()->AddCommand(std::string("Toggle Panel: ") + label, "Panels",
        [flag]() { GetEditorState()->*flag = !(GetEditorState()->*flag); });
}

void RegisterPaletteCommands()
{
    CommandPalette* palette = GetCommandPalette();

    // File
    AddAction("Save Scene", "File", EditorAction::File_SaveScene);
    AddAction("Save All Assets", "File", EditorAction::File_SaveAllAssets);
    AddAction("Save Selected Asset", "File", EditorAction::File_SaveSelectedAsset);
    AddAction("Open Scene...", "File", EditorAction::File_OpenScene);
    AddAction("Open Project...", "File", EditorAction::File_OpenProject);
    AddAction("New Project...", "File", EditorAction::File_NewProject);
    AddAction("Import Asset...", "File", EditorAction::File_ImportAsset);
    palette->AddCommand("New Scene", "File", []() { GetEditorState()->OpenEditScene(nullptr); });
    palette->AddCommand("Build Profiles", "File", []() { GetPackagingWindow()->Open(); });

    // Edit
    palette->AddCommand("Undo", "Edit", []() { ActionManager::Get()->Undo(); }, Shortcut(EditorAction::Edit_Undo));
    palette->AddCommand("Redo", "Edit", []() { ActionManager::Get()->Redo(); }, Shortcut(EditorAction::Edit_Redo));
    palette->AddCommand("Preferences...", "Edit", []() { GetPreferencesWindow()->Open(); });
    palette->AddCommand("Editor Hotkeys...", "Edit", []() { GetEditorHotkeysWindow()->Open(); });
    palette->AddCommand("App Settings...", "Edit", []() { GetAppSettingsWindow()->Open(); });

    // Modes and play
    AddAction("Scene Mode", "Mode", EditorAction::Mode_Scene);
    AddAction("2D Mode", "Mode", EditorAction::Mode_Scene2D);
    AddAction("3D Mode", "Mode", EditorAction::Mode_Scene3D);
    AddAction("Paint Colors", "Mode", EditorAction::Mode_PaintColor);
    AddAction("Paint Instances", "Mode", EditorAction::Mode_PaintInstance);
    AddAction("Play in Editor", "Play", EditorAction::PIE_Toggle);
    AddAction("Start or Stop Recording", "Play", EditorAction::Record_Toggle);

    // View
    palette->AddCommand("Toggle Wireframe", "View", []()
    {
        Renderer* renderer = Renderer::Get();
        renderer->SetDebugMode(renderer->GetDebugMode() == DEBUG_WIREFRAME ? DEBUG_NONE : DEBUG_WIREFRAME);
    }, Shortcut(EditorAction::Debug_Wireframe));
    palette->AddCommand("Toggle Collision", "View", []()
    {
        Renderer* renderer = Renderer::Get();
        renderer->SetDebugMode(renderer->GetDebugMode() == DEBUG_COLLISION ? DEBUG_NONE : DEBUG_COLLISION);
    }, Shortcut(EditorAction::Debug_Collision));
    palette->AddCommand("Toggle Proxy Rendering", "View", []()
    {
        Renderer::Get()->EnableProxyRendering(!Renderer::Get()->IsProxyRenderingEnabled());
    }, Shortcut(EditorAction::Debug_Proxy));
    palette->AddCommand("Cycle Bounds Display", "View", []()
    {
        Renderer* renderer = Renderer::Get();
        uint32_t mode = (uint32_t(renderer->GetBoundsDebugMode()) + 1) % uint32_t(BoundsDebugMode::Count);
        renderer->SetBoundsDebugMode((BoundsDebugMode)mode);
    }, Shortcut(EditorAction::Debug_BoundsCycle));
    palette->AddCommand("Toggle Spline Lines", "View", []()
    {
        Spline3D::SetSplineLinesVisible(!Spline3D::IsSplineLinesVisible());
    });
    palette->AddCommand("Toggle Grid", "View", []() { ToggleGrid(); }, Shortcut(EditorAction::Gizmo_GridToggle));
    palette->AddCommand("Toggle Stats Overlay", "View", []()
    {
        Renderer::Get()->EnableStatsOverlay(!Renderer::Get()->IsStatsOverlayEnabled());
    });
    palette->AddCommand("Toggle Preview Lighting", "View", []()
    {
        GetEditorState()->mPreviewLighting = !GetEditorState()->mPreviewLighting;
    });
    palette->AddCommand("Toggle Perspective / Orthographic", "View", []()
    {
        GetEditorState()->ToggleEditorCameraProjection();
    }, Shortcut(EditorAction::View_PerspToggle));
    palette->AddCommand("Reset Layout", "View", []() { EditorImgui_RequestDockReset(); });
    AddAction("Toggle Interface", "View", EditorAction::UI_ToggleAll);

    // Panels
    AddPanel("Scene and Assets", &EditorState::mShowLeftPane);
    AddPanel("Properties", &EditorState::mShowRightPane);
    AddPanel("Debug Log", &EditorState::mShowBottomPane);
    AddPanel("Timeline", &EditorState::mShowTimelinePanel);
    AddPanel("3DS Preview", &EditorState::mShow3DSPreview);
    AddPanel("Game Preview", &EditorState::mShowGamePreview);
    AddPanel("Node Graph", &EditorState::mShowNodeGraphPanel);
    AddPanel("Animation Browser", &EditorState::mShowAnimationBrowser);
    AddPanel("Bone Mask Editor", &EditorState::mShowBoneMaskEditor);
    AddPanel("Profiling", &EditorState::mShowProfilingPanel);
    AddPanel("Input Tester", &EditorState::mShowInputTesterPanel);
    AddPanel("Recorder", &EditorState::mShowRecorderPanel);
    palette->AddCommand("Toggle Panel: CLI Terminal", "Panels", []()
    {
        GetTerminalPanel()->mVisible = !GetTerminalPanel()->mVisible;
    });
    palette->AddCommand("Toggle Panel: Favorites", "Panels", []() { TogglePanel(Panel::Favorites); });
    palette->AddCommand("Toggle Panel: References", "Panels", []() { TogglePanel(Panel::References); });
    palette->AddCommand("Toggle Panel: Storage", "Panels", []() { TogglePanel(Panel::Storage); });
    palette->AddCommand("Toggle Panel: Notes", "Panels", []() { TogglePanel(Panel::Notes); });
    palette->AddCommand("Toggle Panel: Scene Check", "Panels", []() { TogglePanel(Panel::SceneCheck); });
    palette->AddCommand("Toggle Panel: Find in Scene", "Panels", []() { TogglePanel(Panel::SceneSearch); });
    palette->AddCommand("Toggle Panel: Asset Grid", "Panels", []() { TogglePanel(Panel::AssetGrid); });
    palette->AddCommand("Toggle Panel: Scene Changes", "Panels", []() { TogglePanel(Panel::SceneDiff); });
    palette->AddCommand("Toggle Panel: Undo History", "Panels", []() { TogglePanel(Panel::UndoHistory); });
    palette->AddCommand("Script: Toggle Bookmark at Cursor", "Script", []() { ToggleScriptBookmark(); }, Shortcut(EditorAction::Script_ToggleBookmark));
    palette->AddCommand("Script: Next Bookmark", "Script", []() { NextScriptBookmark(); }, Shortcut(EditorAction::Script_NextBookmark));
    static const char* kPreviewTargets[] = { "Desktop", "GameCube", "Wii", "3DS", "PSP" };
    for (const char* target : kPreviewTargets)
    {
        const std::string name = target;
        palette->AddCommand("Preview As: " + name, "View", [name]() { PreviewAs(name.c_str()); });
    }
    palette->AddCommand("Toggle Thumbnails in Asset Browser", "View", []() { ToggleThumbnailRows(); });
    palette->AddCommand("Find References of Selected Asset", "Tools", []() { ShowReferences(GetEditorState()->GetSelectedAssetStub()); });

    // Tools
    palette->AddCommand("Open Git Panel", "Tools", []() { GetGitWorkspaceWindow()->Open(); }, Shortcut(EditorAction::Git_OpenPanel));
    palette->AddCommand("Memory Snapshot", "Tools", []() { GetMemorySnapshotWindow()->Open(); });
}

}

#endif
