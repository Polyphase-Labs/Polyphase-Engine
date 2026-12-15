#pragma once

#if EDITOR

#include <string>
#include <vector>

class Node;

// Named sets of property values for a node type, saved under
// <Project>/EditorData/Presets/<NodeType>/<Name>.preset and applied to other
// nodes of that type as one undo step.
namespace NodePresets
{
    void DrawNodeContextItems(Node* node);
    void DrawWindows();

    std::vector<std::string> List(Node* node);
    bool Save(Node* node, const std::string& name);
    bool Apply(const std::string& name, const std::vector<Node*>& targets);
    void Delete(Node* node, const std::string& name);
}

#endif
