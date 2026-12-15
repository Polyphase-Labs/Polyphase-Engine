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
    void DrawDocks();
    void DrawWindows();
    void DrawPanelsMenu();
    void DrawToolsMenu();
    void DrawNodeContextItems(Node* node);
    void DrawAssetContextItems(AssetStub* stub, AssetDir* dir);

    // Frames the selected node in the 3D viewport on the next frame.
    void RequestFocusSelection();

    void ShowReferences(AssetStub* stub);

    // A dock that has never been shown is tabbed next to destLabel the first time it opens.
    // After that it stays wherever the user left it.
    void PlaceNewDock(const char* dockLabel, const char* destLabel);
}

#endif
