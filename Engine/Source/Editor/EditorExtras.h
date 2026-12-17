#pragma once

#if EDITOR

class Node;
class AssetDir;
struct AssetStub;
class CommandPalette;

// The one place the main editor UI calls into the workflow panels and tools
// (Favorites, command palette, asset references, storage view, scene tools).
// EditorImgui.cpp and EditorMainMenu.cpp call these; each feature lives in its own folder.
namespace EditorExtras
{
    enum class Panel
    {
        Favorites,
        References,
        Storage,
        Notes,
        SceneCheck,
        SceneSearch,
        AssetGrid,
        SceneDiff,
        UndoHistory,
    };

    void TogglePanel(Panel panel);
    void ToggleThumbnailRows();
    void RegisterPaletteCommands();

    void DrawDocks();
    void DrawWindows();
    void DrawPanelsMenu();
    void DrawToolsMenu();
    void DrawEditMenu();

    // Named dock layouts, saved under Preferences/Layouts. A layout is applied
    // between frames, from BeforeNewFrame.
    void DrawLayoutsMenu();
    void BeforeNewFrame();
    void RegisterLayoutCommands();

    // Script bookmarks (ScriptBookmarks.cpp).
    void ToggleScriptBookmark();
    void NextScriptBookmark();
    void DrawScriptBookmarksMenu();
    void UpdateScriptBookmarkHotkeys();
    void AddScriptBookmarkCommands(CommandPalette* palette);

    // Sets the Game Preview resolution and the Scene Check budget to one target.
    void PreviewAs(const char* target);
    void DrawPreviewAsMenu();
    void DrawNodeContextItems(Node* node);
    void DrawNodeRowDecoration(Node* node);
    void DrawAssetContextItems(AssetStub* stub, AssetDir* dir);

    // Tooltip for the asset row that was just drawn, when it is hovered.
    void DrawAssetHoverPreview(AssetStub* stub);

    // When thumbnail rows are on: draws the asset's picture, stays on the same line, and
    // returns the row height to use. Returns 0 when they are off.
    float DrawAssetRowThumbnail(AssetStub* stub);

    // Offscreen passes (thumbnails). Called from the renderer once per frame.
    void RenderOffscreen();

    // Frames the selected node in the 3D viewport on the next frame.
    void RequestFocusSelection();

    void ShowReferences(AssetStub* stub);

    // Called before a scene is captured for saving and before play starts: undoes
    // editor-only changes to the node tree (isolate) so they never reach the asset.
    void OnBeforeSceneCapture();

    // A dock the layout doesn't know yet is tabbed next to destLabel when it first opens,
    // instead of floating at full window size. Once placed it stays where the user leaves it.
    void PlaceNewDock(const char* dockLabel, const char* destLabel);
}

#endif
