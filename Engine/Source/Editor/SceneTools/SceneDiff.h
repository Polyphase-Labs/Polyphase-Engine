#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

// What has changed in the open scene since it was last saved: nodes added, removed,
// renamed or moved, and every property whose value differs.
//
// The comparison captures the live node tree the same way saving does and lines it up
// with the saved asset node by node, by persistent id (by path for nodes without one).
class SceneDiff
{
public:
    void DrawContent();
    void Refresh();

    bool mVisible = false;

private:
    enum class Kind { Added, Removed, Changed };

    struct Entry
    {
        Kind mKind = Kind::Changed;
        std::string mPath;
        uint64_t mUuid = 0;
        std::vector<std::string> mDetails;
    };

    std::vector<Entry> mEntries;
    std::string mStatus;
    std::string mSceneName;
    bool mHasRun = false;
};

SceneDiff* GetSceneDiff();

#endif
