#pragma once

#if EDITOR
#include "EngineTypes.h"
#include "PolyphaseAPI.h"

#include <cstdint>
#include <vector>
#include <functional>
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

class Object;
class Property;
struct AssetStub;

typedef void(*FileBrowserCallbackFP)(const std::vector<std::string>& filePaths);


void EditorImguiInit();
void EditorImguiDraw();

/**
 * The platform's shortcut modifier as ImGui resolves it: Cmd on macOS, Ctrl
 * everywhere else. Use this instead of io.KeyCtrl for editor shortcuts and
 * multi-select modifiers -- on Mac the two are distinct, and io.KeyCtrl means
 * the physical Control key (which a terminal still needs for control codes).
 */
inline bool EditorShortcutModDown()
{
    return ImGui::IsKeyDown(ImGuiMod_Shortcut);
}

/**
 * Returns the monospace terminal font (Roboto Mono with extended Unicode
 * coverage) loaded at editor init for the CLI Terminal panel. May return
 * nullptr if the font file was missing — callers should handle that case
 * gracefully and fall back to the current font.
 */
ImFont* GetEditorTerminalFont();

// Queues a rebuild of the editor font atlas at 15px * textScale (0.75 - 2.0).
// Applied at the start of the next frame.
void RequestEditorFontRebuild(float textScale);
float GetEditorTextScale();

// 1.0, or the display's backing scale on Retina Macs.
float GetDefaultEditorInterfaceScale();
// Sets EngineConfig::mEditorInterfaceScale (clamped 0.5 - 3.0) and writes Config.ini.
void ApplyEditorInterfaceScale(float scale);

void EditorImguiShutdown();
void EditorImguiPreShutdown();

void EditorImguiGetViewport(uint32_t& x, uint32_t& y, uint32_t& width, uint32_t& height);
bool EditorIsInterfaceVisible();
bool EditorImguiIsViewportHovered();
void EditorImguiGetViewportRect(float* outX, float* outY, float* outW, float* outH);
void EditorOpenFileBrowser(FileBrowserCallbackFP callback, bool folderMode);
void EditorSetFileBrowserDir(const std::string& dir);

// True when an asset, an open scene or a script editor file has unsaved changes.
bool EditorHasUnsavedWork();
// Runs `then` at once when nothing is unsaved. Otherwise asks first: Save All,
// Save Selected and Don't Save go on to `then`, Cancel runs `cancel`.
void EditorGuardUnsaved(const char* reason, std::function<void()> then, std::function<void()> cancel = nullptr);
// Closes a scene tab, asking first when the scene has unsaved changes.
void EditorCloseSceneTab(int32_t index);
// Asks before deleting, showing what still refers to the assets. Pass stubs or a folder.
void EditorRequestDeleteAssets(const std::vector<AssetStub*>& stubs, class AssetDir* dir);

/**
 * Queue a modal alert popup from any engine-side code. Safe to call multiple
 * times in one frame -- the first call sets the title/message, subsequent
 * calls increment a "+N more errors" counter under the message until the user
 * dismisses the popup (full detail goes to the debug log either way).
 *
 * Use for non-fatal-but-must-tell-the-user conditions: detected memory
 * corruption that we refused to dereference, scene-load aborts, save failures
 * inside long synchronous operations, etc.
 */
void EditorShowAlert(const char* title, const char* message);

POLYPHASE_API void DrawAssetProperty(Property& prop, uint32_t index, Object* owner, PropertyOwnerType ownerType);

/**
 * Forget the cached "Add Node" submenu categorization so the next time the
 * Scene Hierarchy right-click menu opens, DiscoverNodeClasses re-scans the
 * Node factory list. Call this after any event that adds or removes
 * factories — most commonly NativeAddonManager::LoadNativeAddon /
 * UnloadNativeAddon, which strip + re-register Factory* objects mid-session.
 * Without this call, addon nodes loaded after the editor's first menu open
 * silently never appear in the menu until the next editor launch.
 */
void InvalidateAddNodeMenuCache();

/**
 * Force the inspector's Script picker autocomplete cache to walk the disk on
 * its next activation. Call this after any event that adds/removes/reloads
 * .lua files the picker should see — most commonly the "Reload All Scripts"
 * paths (Ctrl+R, the hammer toolbar button, the Edit > Reload All Scripts
 * menu). Without this, the picker's 2-second debounce can hide a script that
 * the reload sweep just (re)loaded.
 */
void InvalidateScriptPickerCache();

// Animated progress modal for long-running editor operations (scene save,
// asset save, enter/exit PIE, reload scripts). Long synchronous work in
// these paths would otherwise freeze the UI; calling Pump() at safe
// checkpoints renders one editor frame so the modal animates and the
// status label updates. Only valid to call from non-ImGui contexts -- i.e.
// from the deferred-end-of-frame dispatcher in EditorMain.cpp after
// EditorImguiDraw has returned. Begin/SetStatus/Step/End perform their
// own (throttled) pump.
namespace EditorProgress
{
    // Open the modal. status text is shown immediately. If cancellable is
    // true a Cancel button is rendered; loops should poll WasCancelled().
    void Begin(const char* title, const char* status, bool cancellable = false);

    // Update the status label and pump a frame (subject to ~60Hz throttle).
    void SetStatus(const char* msg);

    // Set the progress bar. Negative = indeterminate sine marquee; 0..1 =
    // determinate fill. No pump (use SetStatus or Step to redraw).
    void SetFraction(float f);

    // Convenience for "Step N of M" loops: updates label + determinate
    // fraction + pumps.
    void Step(const char* msg, int done, int total);

    // Force-render one editor frame. Throttled to ~60Hz; ignored when not
    // active. Asserts if called inside an ImGui frame scope.
    void Pump();

    // Close the modal and render one final frame.
    void End();

    bool IsActive();
    bool WasCancelled();
}

#endif
