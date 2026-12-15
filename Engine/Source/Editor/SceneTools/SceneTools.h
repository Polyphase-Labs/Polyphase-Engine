#pragma once

#if EDITOR

#include "EditorTypes.h"

class Node;
class Object;
class Property;
class CommandPalette;
enum class PropertyOwnerType;

// Small scene-editing tools: copy and paste of transforms and property values,
// grouping, batch rename, selection history, isolate and the play-mode frame.
namespace SceneTools
{
    void Update();
    void DrawWindows();
    void RegisterCommands(CommandPalette* palette);

    void DrawNodeContextItems(Node* node);

    // Right-click menu on a property's label in the inspector.
    void DrawPropertyContextMenu(Object* owner, PropertyOwnerType ownerType, Property& prop);

    void CopyTransform();
    void PasteTransform();
    void CopyProperties();
    void PasteProperties();

    void GroupSelected();
    void UngroupSelected();
    void OpenBatchRename();

    void SelectionBack();
    void SelectionForward();

    // Hides every node outside the selection until toggled off. The hidden state is
    // undone before a scene is saved or played, so it never ends up in the asset.
    void ToggleIsolate();
    void EndIsolate();
    bool IsIsolating();

    bool& PlayModeTintEnabled();
}

#endif
