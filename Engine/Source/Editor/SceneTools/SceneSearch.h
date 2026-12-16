#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

#include "SmartPointer.h"

class Node;

// Find nodes in the open scene by name, type, tag and a property condition, then
// select them or set a property on all of them in one undo step.
class SceneSearch
{
public:
    void DrawContent();

    bool mVisible = false;

private:
    enum class Compare { Equals, NotEquals, Less, Greater, Contains };

    void Run();
    void ApplyEdit();

    char mName[64] = {};
    char mType[64] = {};
    char mTag[64] = {};
    char mProperty[64] = {};
    char mValue[64] = {};
    int32_t mCompare = 0;

    char mEditProperty[64] = {};
    char mEditValue[64] = {};
    std::string mStatus;

    std::vector<WeakPtr<Node>> mResults;
    bool mDirty = true;
    float mTimer = 0.0f;
};

SceneSearch* GetSceneSearch();

#endif
