#pragma once

#if EDITOR

#include "Nodes/Node.h"

#include <string>
#include <vector>

// What an instance of a scene changes relative to the scene it links to, and the
// two ways to settle a change: put the linked scene's value back, or write the
// instance's value into the linked scene.
namespace SubSceneOverrides
{
    struct Entry
    {
        WeakPtr<Node> mNode;
        std::string mProperty;
        std::string mLabel;
    };

    // The instance a node belongs to: itself when it is one, else the nearest one
    // above it. Null for a node that is not part of a linked scene.
    Node* GetInstanceRoot(Node* node);

    // Every overridden property in the instance, its root included. Recomputed a
    // couple of times a second, so it is cheap to ask for every frame.
    const std::vector<Entry>& GetOverrides(Node* instanceRoot);

    bool NodeHasOverrides(Node* node);

    void RevertAll(Node* instanceRoot);

    // Writes the instance's values into the linked scene and saves it. Other
    // instances in the open scene that still held the old value follow.
    bool ApplyToSource(Node* instanceRoot, const std::vector<Entry>& entries);
    bool ApplyPropertyToSource(Node* node, const std::string& propName);

    void DrawRowDecoration(Node* node);
    void DrawNodeContextItems(Node* node);
    void DrawInspectorSection(Node* node);

    void Invalidate();
}

#endif
