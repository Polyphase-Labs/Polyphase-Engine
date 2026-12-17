# Editor System

## Overview

The editor is built on ImGui with a docking layout. All editor code is guarded by `#if EDITOR`. The main rendering happens in `EditorImgui.cpp` (~7600 lines), with specialized panels in subdirectories.

## Key Files

All paths relative to `Engine/Source/Editor/`:

| File | Purpose |
|------|---------|
| `EditorImgui.h/.cpp` | Main UI rendering: `EditorImguiInit()`, `EditorImguiDraw()` |
| `EditorState.h/.cpp` | Global editor state singleton (`GetEditorState()`) |
| `ActionManager.h/.cpp` | Undo/redo system |
| `EditorUIHookManager.h/.cpp` | Plugin extension hooks |
| `EditorTypes.h` | Enums: ControlMode, TransformLock, EditorMode, PaintMode |
| `EditorConstants.h` | Drag-drop types, basic node names |
| `EditorUtils.h/.cpp` | Editor utility functions |
| `InputManager.h/.cpp` | Hotkey handling |
| `Viewport3d.h/.cpp` | 3D viewport camera (pilot, orbit, pan) + cursor-locked G/R/S transforms |
| `Viewport2d.h/.cpp` | 2D widget viewport + cursor-locked widget transforms |
| `TransformSnap.h/.cpp` | Transform snapping / precision rules, surface snap query, snap marker |
| `TriangleBvh.h/.cpp` | World-space triangle BVH + scene triangle gather (snapping, occlusion bake) |
| `PaintManager.h/.cpp` | Mesh instance/color painting |
| `Grid.h/.cpp` | Grid rendering |
| `CustomImgui.h/.cpp` | ImGui extensions |

## Major Panels

Rendered in `EditorImguiDraw()` via docked ImGui windows:

| Panel | Location | Purpose |
|-------|----------|---------|
| **Viewport** | `EditorImgui.cpp` | 3D/2D scene view with gizmos |
| **Scene Hierarchy** | `EditorImgui.cpp` (`DrawScenePanel()`) | Node tree, drag-drop, context menus |
| **Properties** | `EditorImgui.cpp` (`DrawPropertiesPanel()`) | Inspector for selected node/asset |
| **Assets** | `EditorImgui.cpp` | Asset browser (Project/Addons tabs) |
| **Debug Log** | `DebugLog/DebugLogWindow.h/.cpp` | Log viewer with severity filtering |
| **Scripts** | `EditorImgui.cpp` (`DrawScriptsPanel()`) | Script browser |
| **Script Editor** | `ScriptEditor/ScriptEditorWindow.h/.cpp` | Zep-based code editor |
| **Node Graph** | `NodeGraph/NodeGraphPanel.h/.cpp` | Visual scripting editor (Ctrl+C/V/D, export/import) |
| **Timeline** | `Timeline/TimelinePanel.h/.cpp` | Animation timeline editor |
| **Game Preview** | `GamePreview/GamePreview.h/.cpp` | Device resolution preview |
| **3DS Preview** | `EditorImgui.cpp` | 3DS hardware preview |
| **Theme Editor** | `ThemeEditor/ThemeEditorWindow.h/.cpp` | Theme customization |
| **Packaging** | `Packaging/PackagingWindow.h/.cpp` | Build & deploy system |

## EditorState

**Singleton accessor:** `GetEditorState()`

Key state groups:
- **Selection**: `mSelectedNodes`, `mSelectedAssetStub`, `mInspectedObject`
- **Mode**: `mMode` (Scene/Scene2D/Scene3D), `mControlMode` (Default/Pilot/Translate/Rotate/Scale/Pan/Orbit)
- **Camera**: `mEditorCamera`, perspective/ortho settings
- **Viewport**: `mViewportX/Y/Width/Height`, pane visibility toggles
- **Play In Editor**: `mPlayInEditor`, `mPaused`, `mEjected`
- **Transform**: `mTransformLock` (axis/plane locking)
- **Gizmo**: `mGizmoOperation` (Translate/Rotate/Scale), `mGizmoMode` (World/Local)
- **Paint**: `mPaintMode` (None/Color/Instance)
- **Timeline**: playhead time, zoom, scroll, selection indices
- **Asset Browser**: current directory per tab, filter strings, navigation history

## ActionManager (Undo/Redo)

**Pattern:** Every undoable operation creates an `Action` subclass with `Execute()` and `Reverse()` methods, pushed to the history stack.

Key high-level methods (all `EXE_*` prefixed):
- `EXE_SpawnNode()`, `EXE_DeleteNodes()`, `EXE_AttachNode()`
- `EXE_EditTransform()`, `EXE_SetWorldPosition/Rotation/Scale()`
- `EXE_EditProperty()` — generic property editing
- `EXE_TimelineAddTrack/RemoveTrack/AddClip/RemoveClip()`

Also: `CreateNewProject()`, `OpenProject()`, `SaveScene()`, `ImportAsset()`, `BuildData()`, `DuplicateNodes()`.

**Per-tab history.** `EditorState::ShelveEditScene` parks the stacks on the `EditScene` (`StashUndoRedo`) and `OpenEditScene(idx)` brings them back (`RestoreUndoRedo`), unless that open re-instantiated scene-linked nodes, in which case they are discarded: the actions hold raw `Node*` to the destroyed nodes. `PurgePluginActions` walks the parked stacks too. `UndoRedoTo(count)` backs the Undo History panel in `EditorExtras.cpp`.

## Saving and Unsaved Work

- `EditorHasUnsavedWork()` / `EditorGuardUnsaved(reason, then, cancel)` in `EditorImgui.cpp` are the one unsaved-changes prompt. Quit (`EditorMain.cpp`), `RequestOpenProject` / `RequestCloseProject` (both take `confirmUnsaved`, false for automation), new project and `EditorCloseSceneTab` all go through it. It covers dirty assets, Script Editor buffers (`ScriptEditorWindow::GetUnsavedFiles` / `SaveAllUnsaved`) and never-saved scene tabs.
- `ActionManager::SaveAllDirty` (Ctrl+Shift+S) saves what is dirty. `ResaveAllAssets` rewrites everything and is a migration tool.
- Saving a dirty `Scene` through `AssetManager::SaveAsset` is correct for an open tab: `Scene::SaveStream` captures the live tree first.
- `ActionManager::DeleteAsset` / `DeleteAssetDir` move files to `<Project>/Intermediate/Trash/<stamp>/`. UI deletes go through `EditorRequestDeleteAssets`, which asks and lists referencers from `AssetDatabase`.
- `Stream::WriteFile` in editor builds writes `<path>.tmp` and renames it over the target.
- `SceneTools/Autosave`: `Scene::SaveSnapshot` captures the live tree into a transient scene and writes it with the real asset's header, so the asset and its dirty flag are untouched. Copies live in `Intermediate/Autosave/` and are deleted on save and on a normal project close or quit; any found by `OnProjectOpened` mean a crash.

User guide: `Documentation/Info/SavingAndRecovery.md`.

## EditorUIHookManager (Extension System)

Enables addons/plugins to extend the editor UI. Categories of hooks:

- **Menus**: `RegisteredMenuItem`, top-level menus, context menus
- **Windows**: Custom dockable windows
- **Inspectors**: Per-node-type custom property UI
- **Toolbar**: Custom toolbar items
- **Node/Asset Creation**: Extend "Add Node" and "Create Asset" menus
- **Scene Types**: Custom scene creation templates
- **Viewport Overlays**: Render over the viewport
- **Preferences Panels**: Custom settings pages
- **Shortcuts**: Keyboard shortcuts with key parsing
- **Property Drawers**: Custom UI for specific property types
- **Drag-Drop & Import**: Custom handlers and importers
- **Gizmo Tools**: Custom transform tools
- **Play Targets**: Custom launch targets (emulators, devices)

Events: `FireOnProjectOpen/Close()`, `FireOnSceneOpen/Close()`, `FireOnSelectionChanged()`, `FireOnPlayModeChanged()`, `FireOnAssetImported/Deleted/Saved()`, etc.

Cleanup: `RemoveAllHooks(hookId)` removes all hooks for a given addon.

## Preferences System

**Files:** `Preferences/PreferencesManager.h/.cpp`, `Preferences/PreferencesModule.h/.cpp`

Hierarchical module system. Each module: `Render()`, `LoadSettings()`, `SaveSettings()`.

Modules: General (autosave, debug flags), Appearance (text scale, interface scale, tab rounding) > Theme (CSS themes, font) + Viewport (colors, grid, resolution scale, transform snapping increments, transform precision), External > Editors + Launchers, Packaging > Docker, Input (gamepad emulation), Editor Hotkeys (rebindable editor shortcuts).

**Text Scale** (`AppearanceModule`) re-bakes the ImGui font atlas: ImGui is 1.89 (no dynamic fonts), so `RequestEditorFontRebuild(scale)` queues a rebuild that `EditorImguiDraw()` runs before `ImGui::NewFrame()` (`LoadEditorFonts` -> `VulkanContext::RebuildImguiFontTexture`, which uses the backported `ImGui_ImplVulkan_DestroyFontsTexture`). Anything caching an `ImFont*` must refresh afterwards (`sTerminalFont`, Zep via `ScriptEditorWindow::OnEditorFontsRebuilt`). **Interface Scale** stays in `EngineConfig::mEditorInterfaceScale` / `Config.ini`; use `ApplyEditorInterfaceScale()` and `GetDefaultEditorInterfaceScale()` (display scale on Retina Macs, else 1.0).

`PreferencesManager::Get()->RegisterModule(module)`, `LoadAllSettings()`, `SaveAllSettings()`.

## Editor Hotkey System

Every rebindable editor hotkey routes through a central registry so users can remap shortcuts and viewport movement keys. Game code in PIE never sees keys the editor owns when input is in editor scope.

### Files (all under `Engine/Source/Editor/`)

| File | Role |
|------|------|
| `Hotkeys/EditorAction.h/.cpp` | `enum class EditorAction` + `struct KeyBinding` + static metadata table (display name, category, description, default binding, stable serialize key, symbolic key-name conversion). |
| `Hotkeys/EditorHotkeyMap.h/.cpp` | Singleton (`Create/Destroy/Get`). Query API, PIE-aware gate, preset save/load/delete, JSON serialization, conflict detection, file-based import/export. |
| `Hotkeys/EditorHotkeysWindow.h/.cpp` | ImGui remap dialog. Preset bar, search, category-collapsing rows, capture overlay with timeout, conflict warnings. Opened from **Edit > Editor Hotkeys...** or the Preferences module. |
| `Preferences/EditorHotkeys/EditorHotkeysModule.h/.cpp` | `PreferencesModule` subclass that persists the binding map through `LoadSettings`/`SaveSettings`. Registered in `PreferencesManager::Create()`. |

### Query API contract

```cpp
EditorHotkeyMap* h = EditorHotkeyMap::Get();
if (h->IsActionJustTriggered(EditorAction::Debug_Wireframe))  { ... }   // one-shot, menus/toggles
if (h->IsActionDown(EditorAction::Camera_Forward))            { ... }   // continuous, camera movement
if (h->IsActionJustReleased(EditorAction::Some_Action))       { ... }   // release-edge
h->ConsumeBindingKey(EditorAction::File_SaveScene);                     // explicit consume helper
```

`IsActionJustTriggered` does **not** auto-consume the key — instead the gate below stops the editor from reading at all during captured PIE. Some callers (Ctrl+S, Ctrl+P) call `ConsumeBindingKey` after handling to mirror the legacy "clear stuck modifier" behavior.

### PIE hand-off rule

`EditorHotkeyMap::AreEditorHotkeysActive()` is `true` iff one of:
1. Not in PIE (`!mPlayInEditor`)
2. PIE running but ejected (`mEjected` — toggled by F8)
3. PIE running but the cursor is not captured by the game preview (`!mGamePreviewCaptured` — toggled by Ctrl+Alt+P or by clicking outside the Game Preview window)

When the gate is `false` every editor hotkey query returns `false`, so the editor goes silent and game code in PIE owns the keyboard. Clicking back into the Game Preview re-captures the cursor (`GamePreview.cpp:604-609`) which closes the gate again.

### Hardcoded exceptions (NOT routed through `EditorAction`)

- **PIE safety keys:** F8 / Alt+P / F10 / Ctrl+Alt+P inside `InputManager.cpp::UpdateHotkeys()`. These are always-on safety controls during PIE and must work even if the user has rebound everything else. Stopping play is the one remappable PIE key: `EditorAction::PIE_Stop` (Escape by default), read with `EditorHotkeyMap::IsPlayStopJustTriggered()`, which skips the PIE gate, allows extra modifiers, and falls back to Escape when the binding is cleared.
- **Transform axis-lock:** X / Y / Z while inside an active rotate/scale mode at `Viewport3d.cpp::HandleAxisLocking()`. These are semantic — pressing X means lock to the X axis, that's not a "hotkey".
- **Transform modifiers:** hold Shift = invert snapping, hold Control = precision, read with `IsShiftDown()` / `IsControlDown()` in `TransformSnap.cpp`. A `KeyBinding` cannot be a bare modifier (exact-modifier matching), so these are not `EditorAction`s; the snap *toggle* and mode cycle are (`Gizmo_SnapToggle`, `Gizmo_SnapCycleMode`). Because Control is held mid-transform, `InputManager` suppresses Undo / Redo / Save while a transform is active.
- **Modal Enter/Escape:** Confirm/cancel keys inside ImGui dialogs (`EditorImgui.cpp:1308`, `1418`, `1499`) are dialog UI, not editor hotkeys.

### Preset storage and sharing

JSON presets live in:

- **Windows:** `%APPDATA%/PolyphaseEditor/HotkeyPresets/*.json`
- **Linux:** `~/.config/PolyphaseEditor/HotkeyPresets/*.json`

The preset bar in the remap window supports save / load / delete plus import-from-file and export-to-file (any path) and an "Open Presets Folder" button for sharing presets between users.

Bindings serialize by **symbolic key name** (`"Z"`, `"Numpad 5"`, `"F11"`) — not by numeric `POLYPHASE_KEY_*` value — because the codes differ across Windows/Linux/Android/3DS. This makes presets fully portable.

## Packaging System

**Files:** `Packaging/PackagingWindow.h/.cpp`, `PackagingSettings.h`, `BuildProfile.h`

Multi-platform build system with build profiles. Supports Docker for console builds. Targets: Windows, Linux, GameCube, Wii, 3DS. Features: asset embedding, emulator launching, 3dslink support.

`Packaging/DeploymentView` shows what a profile's package needs on the device. It scans `ActionManager::GetPackagedDir(targetId, platform)` and classifies every entry in `DeploymentView::Classify` (copy, inside the executable, not needed) from the profile's Embedded / Static / Pak flags and the platform; before a first build it synthesises the expected layout in `BuildExpected`. The rules there mirror what `BuildPhase1` writes and what `Engine.cpp::Initialize` reads at boot, so a change to either needs the same change in `Classify` and in the tables in `Documentation/Info/BuildProfiles.md`. `ActionManager::FinishPackagedOutput` runs at the end of every successful build (cache hits included): it records the last-build line and copies the package to the profile's Output Directory when one is set.

## ImGuizmo Integration

**File:** `ImGuizmo/ImGuizmo.cpp`

3D/2D transform gizmos: Translate, Rotate, Scale in World/Local space. Configured via `EditorState::mGizmoOperation` and `mGizmoMode`.

The vendored ImGuizmo carries two small `// Polyphase:` patches: `SetPrecisionScale()` (manipulations follow a virtual mouse that advances by the real mouse delta times the scale, so Control-precision can engage mid-drag without a jump) and `GetTranslationConstraint()` (axis / plane of the active translate handle).

## Transform Snapping

**Files:** `TransformSnap.h/.cpp`, `TriangleBvh.h/.cpp`; settings in `Preferences/Appearance/Viewport/ViewportModule`.

`TransformSnap::IsActive()` = snapping preference XOR Shift. Two transform paths consume it:

- **ImGuizmo handles** (`DrawImGuizmo` / `DrawImGuizmo2D` in `EditorImgui.cpp`): increments use ImGuizmo's native snap argument. Vertex / Edge / Face (translate only) feed ImGuizmo an unsnapped "shadow" pivot and place the nodes from `TransformSnap::SnapToSurface()`, projected onto the handle's axis / plane.
- **Cursor-locked G/R/S** (`Viewport3D::HandleTransformControls`, `Viewport2D::HandleTransformControls`): mouse deltas accumulate into a `TransformSnapAccum`; the accumulated value is snapped and the nodes are placed relative to their saved pre-transforms. The accumulator resets in `SavePreTransforms` / `RestorePreTransforms`.

`SnapToSurface` casts a ray from the camera through the unsnapped pivot against a `TriangleBvh` of the visible scene (selection subtree excluded), built lazily on the first snapped frame of a drag and dropped at drag end. `TriangleBvh` is shared with the occlusion baker. Snapping is relative to the drag start, not an absolute world grid. Widgets snap offset / size to a pixel increment; stretched axes are left unsnapped.

Full write-ups: `Documentation/Development/TransformSnapping.md` and `Documentation/Development/EditorTextScaling.md` (internals), `Documentation/Info/TransformSnapping.md` and `Documentation/Info/InterfaceScaling.md` (user guides). When adding editor UI: never cache an `ImFont*` across frames, add fonts only inside `LoadEditorFonts()`, and size text-bearing widgets from `ImGui::GetFontSize()` / `GetEditorTextScale()` rather than fixed pixels.

## Editor Widget Library

**Files:** `EditorWidgets.h/.cpp`, `EditorWidgetsInternal.h` (private bridge to `EditorImgui.cpp`).

Canonical, theme-aware ImGui widgets shared across the editor. Everything here is `#if EDITOR`-gated. Use these instead of hand-rolling equivalents — they keep behavior, theming, drag-drop, and asset-system integration consistent everywhere.

| Widget | Use for |
|--------|---------|
| `Polyphase::Checkbox(label, bool*)` | Any checkbox. Constrains visual box to `gCheckboxSize` so rows align with adjacent buttons regardless of theme `FramePadding`. |
| `Polyphase::AssetRefPicker(label, AssetRef&, typeFilter, flags, undo*)` | **Every** "drop an asset here / pick / clear" affordance — inspector slots, custom panels, addon UI. Renders Browse / autocomplete / X clear / Inspect / Reveal. Accepts `DRAGDROP_ASSET`. Handles Material polymorphism + asset-color tint + (optional) `ActionManager` undo wrapping. |

**Anti-pattern — do not do this:**

```cpp
ImGui::Button("Drop X Here", ...);
if (ImGui::BeginDragDropTarget()) {
    if (auto* p = ImGui::AcceptDragDropPayload(DRAGDROP_ASSET)) { ... }
    ImGui::EndDragDropTarget();
}
```

Use `Polyphase::AssetRefPicker(label, ref, typeFilter)` instead. The inspector's `DrawAssetProperty` is now a thin Property→widget adapter on top of the same function.

See `Documentation/Development/EditorWidgets.md` for flag combinations, undo wiring, and full examples.

## Workflow Tools (EditorExtras)

**Entry point:** `EditorExtras.h/.cpp` (+ `EditorExtrasCommands.cpp` for palette commands). `EditorImgui.cpp` and `EditorMainMenu.cpp` call only these functions; each feature lives in its own folder. Add a new workflow panel by drawing it from `EditorExtras::DrawDocks()` with `DrawDock(label, neighbour, visibleFlag, ...)`, adding a `Panel` enum value, and registering a palette command.

| Hook | Called from |
|------|-------------|
| `DrawDocks()` | `DrawDockspace()`, before the CLI Terminal dock |
| `DrawWindows()` | the per-frame floating-window block; also runs hotkeys and per-frame updates |
| `DrawPanelsMenu()` / `DrawEditMenu()` / `DrawToolsMenu()` | View > Panels, Edit, Tools |
| `DrawNodeContextItems(node)` / `DrawNodeRowDecoration(node)` | scene-tree row context menu / right after the row's `TreeNodeEx` |
| `DrawAssetContextItems(stub, dir)` / `DrawAssetHoverPreview(stub)` | asset browser context menu / asset row |
| `OnBeforeSceneCapture()` | `Scene::Capture` and `EditorState::BeginPlayInEditor`: undoes editor-only node changes (isolate) |

| Folder | Contents |
|--------|----------|
| `Favorites/` | `FavoritesPanel`: pinned assets, folders and nodes in nestable groups. Shared groups in `<Project>/EditorData/Favorites.json`, personal in `Saves/Favorites.user.json` |
| `CommandPalette/` | `CommandPalette`: fuzzy search over commands, addon menu items, assets, nodes. Commands are registered with `AddCommand(label, category, fn, shortcut)` |
| `AssetInsight/` | `AssetDatabase` (worker-thread scan of asset files for the 64-bit ids of other assets: references and sizes without loading anything), `ReferencesPanel`, `StorageView` (table + squarified treemap), `SceneCheck` (budgets + findings), `AssetPreview` (hover tooltip) |
| `SceneTools/` | `SceneTools` (copy/paste values, group, batch rename, selection history, isolate, play-mode frame), `NodeMarks` (row colours, headers, notes in `EditorData/SceneMarks.json`), `NodePresets`, `MeasureTool` |

Rules these follow, and new ones should too: nothing is written into scenes or assets (sidecar JSON keyed by scene UUID + node persistent UUID, with the node path as fallback); panel visibility persists in `Preferences/EditorExtras.json`; a dock the saved layout doesn't know is tabbed beside a neighbour via `PlaceNewDock` (a brand-new dock otherwise floats at full window size, see `ImGui::DockExists`); anything that touches node state for display only must be undone in `OnBeforeSceneCapture`.

`EditorHotkeyMap::TriggerAction(action)` makes the JustTriggered queries report an action as pressed for one frame, two frames later. The palette uses it for actions handled in `InputManager::UpdateHotkeys`. Viewport-only actions need the cursor over the viewport, so the palette calls those directly instead.

Added since: `AssetInsight/AssetThumbnails` (per-asset 128 px images; meshes and materials go through `Renderer::RenderSecondScreen` in a private world, one per frame, from `EditorExtras::RenderOffscreen` which `Renderer.cpp` calls beside the animation browser's pass), `AssetGrid`, `AssetReplace` (patches the 8-byte id of a reference in asset files; the open scene goes through the undo system instead), duplicate detection (`AssetRecord::mContentHash`, a hash of the file after its header and name), `SceneTools/SceneSearch`, `SceneTools/SceneDiff` (captures the live tree into a temporary `Scene` and compares `Scene::GetNodeDefs()` by persistent id), `EditorLayouts.cpp` (layout presets: `ImGui::ShutdownDock()` + `LoadIniSettingsFromMemory`, only from `EditorExtras::BeforeNewFrame`), `ScriptBookmarks.cpp` (uses `ScriptEditorWindow::GetCursorLocation` / `GoToLine`). The packager writes `Saves/BuildSizes/<target>.json` after the cook loop in `ActionManager::BuildPhase1`; the Storage panel reads it.

User guide: `Documentation/Info/WorkflowTools.md`.

## Key Constants

```cpp
// EditorConstants.h
DRAGDROP_NODE "DND_NODE"
DRAGDROP_ASSET "DND_ASSET"
BASIC_STATIC_MESH "Static Mesh"
BASIC_BOX "Box"
// etc.

// EditorTypes.h
enum class ControlMode { Default, Pilot, Translate, Rotate, Scale, Pan, Orbit };
enum class EditorMode { Scene, Scene2D, Scene3D };
enum class PaintMode { None, Color, Instance };
```

## Editor Subdirectories

| Directory | Contents |
|-----------|----------|
| `Addons/` | AddonManager, AddonCreator, NativeAddonManager, AddonsWindow |
| `AssetInsight/` | Asset reference scan, References panel, Storage view, Scene Check (budgets, scene mistakes, and overrides a linked scene can no longer place: reads `GetUnresolvedSubSceneOverrides()`, whose entries are `instance\tnode path to select\tmessage`) |
| `CharacterCreator/` | Tools > Create > First/Third Person Character. `CharacterRigBuilder` builds the capsule + camera (+ pivot/mesh) + Controller rig the built-in `Engine/Scripts/*PersonController.lua` expect, either cloned into the open scene (one undo step) or captured to a `<Name>.oct` Scene asset and instanced. The dialog is a regular `ImGui::Begin` window, not a popup modal, because `AssetRefPicker` autocomplete/drag-drop breaks under modals. |
| `CommandPalette/` | Ctrl+K search over commands, assets and nodes |
| `DebugLog/` | DebugLogWindow (bottom panel log viewer) |
| `Favorites/` | Favorites panel |
| `GamePreview/` | Device resolution preview |
| `ImGuizmo/` | Transform gizmo library |
| `NodeGraph/` | Node graph editor panel |
| `Packaging/` | Build profiles and deployment |
| `Preferences/` | Settings hierarchy (General, Appearance, External, Packaging) |
| `ProjectSelect/` | Project creation and selection |
| `SceneTools/` | Copy/paste values, group, batch rename, isolate, marks, notes, presets, measure. `SubSceneOverrides` lists, reverts and applies what a scene instance changes relative to its linked scene; see `Documentation/Development/LinkedSceneOverrides.md` |
| `ScriptCreator/` | Lua/C++ script creation dialogs |
| `ScriptEditor/` | Zep-based code editor |
| `SecondScreenPreview/` | Second display preview |
| `ThemeEditor/` | Theme editor with CSS export |
| `Timeline/` | Timeline animation editor |
