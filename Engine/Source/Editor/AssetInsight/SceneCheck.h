#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

#include "SmartPointer.h"

class Node;

// A health check for the open scene: how much it draws against a budget for the
// chosen target, and a list of things that are probably mistakes.
//
// The budgets are starting points, not hardware limits, and are meant to be edited
// to suit the game. They are saved with the editor preferences.
class SceneCheck
{
public:
    void DrawContent();
    void SetTarget(const char* name);
    const char* GetTargetName();

    bool mVisible = false;

private:
    struct Budget
    {
        const char* mName;
        int32_t mTriangles;
        int32_t mDrawCalls;
        int32_t mLights;
        int32_t mTextureMb;
        int32_t mMaxTextureSize;
        bool mNeedsPowerOfTwo;
    };

    struct Issue
    {
        bool mError = false;
        std::string mText;
        WeakPtr<Node> mNode;
    };

    void Refresh();
    void LoadBudgets();
    void SaveBudgets();
    void DrawMeter(const char* label, int64_t value, int32_t& budget, const char* unit);

    std::vector<Budget> mBudgets;
    int32_t mTarget = 0;
    bool mBudgetsLoaded = false;
    bool mEditBudgets = false;

    std::vector<Issue> mIssues;
    int32_t mNodes = 0;
    int64_t mTriangles = 0;
    int32_t mDrawCalls = 0;
    int32_t mLights = 0;
    int64_t mTextureBytes = 0;
    int32_t mTextures = 0;
    float mRefreshTimer = 0.0f;
};

SceneCheck* GetSceneCheck();

#endif
