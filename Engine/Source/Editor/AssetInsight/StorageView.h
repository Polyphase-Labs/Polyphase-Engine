#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "EngineTypes.h"

struct AssetRecord;

// Where the project's bytes go: every asset by size, as a sortable list with bars
// or as a treemap, filtered by type, folder scope and name.
class StorageView
{
public:
    void DrawContent();

    bool mVisible = false;

private:
    enum class Layout { Bars, Grid };
    enum class GroupBy { None, Type, Folder };

    struct Row
    {
        int32_t mRecord = -1;
        uint64_t mSize = 0;
    };

    void RebuildRows();
    void RefreshCookedTargets();
    void LoadCookedSizes(const std::string& target);
    uint64_t SizeOf(const AssetRecord& record) const;

    void DrawToolbar();
    void DrawSummary();
    void DrawBars();
    void DrawGrid();
    void DrawTooltip(const AssetRecord& record, uint64_t size);
    void ExportCsv();

    std::vector<Row> mRows;
    uint64_t mTotal = 0;
    uint32_t mRowsGeneration = 0xffffffff;
    bool mRowsDirty = true;

    Layout mLayout = Layout::Bars;
    GroupBy mGroupBy = GroupBy::Type;
    char mFilter[64] = {};
    TypeId mTypeFilter = INVALID_TYPE_ID;
    bool mShowProject = true;
    bool mShowAddons = false;
    bool mShowEngine = false;
    bool mOnlyUnused = false;
    float mMinSizeKb = 0.0f;
    float mBudgetMb = 0.0f;

    int32_t mSortColumn = 2;
    bool mSortDescending = true;

    // Empty = source files on disk. Otherwise a folder under <Project>/Packaged.
    std::string mCookedTarget;
    std::vector<std::string> mCookedTargets;
    std::unordered_map<std::string, uint64_t> mCookedSizes;
    bool mCookedTargetsLoaded = false;
};

StorageView* GetStorageView();

#endif
