#pragma once

#if EDITOR

class Node;
class AssetDir;
struct AssetStub;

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
    };

    void TogglePanel(Panel panel);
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
    void DrawNodeContextItems(Node* node);
    void DrawNodeRowDecoration(Node* node);
    void DrawAssetContextItems(AssetStub* stub, AssetDir* dir);

    // Tooltip for the asset row that was just drawn, when it is hovered.
    void DrawAssetHoverPreview(AssetStub* stub);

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
