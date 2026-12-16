#pragma once

#if EDITOR

#include <cstdint>
#include <string>

struct AssetStub;
struct AssetRecord;

// "What uses this asset, and what does it use?" plus a list of assets nothing refers to.
class ReferencesPanel
{
public:
    void DrawContent();
    void SetTarget(AssetStub* stub);

    bool mVisible = false;

private:
    void DrawTargetTab();
    void DrawUnusedTab();
    void DrawDuplicatesTab();
    void DrawReplacePopup();

    uint64_t mTargetUuid = 0;
    std::string mTargetName;
    bool mFollowSelection = true;
    bool mSelectUnusedTab = false;
    char mUnusedFilter[64] = {};

    // Replace References: the asset being replaced, and the picker's state.
    bool mReplaceOpen = false;
    uint64_t mReplaceUuid = 0;
    std::string mReplaceName;
    char mReplaceFilter[64] = {};
    std::string mLastResult;
};

ReferencesPanel* GetReferencesPanel();

// Shared by the References and Storage panels.
AssetStub* ResolveRecordStub(const AssetRecord& record);
void ActivateAssetRecord(const AssetRecord& record, bool reveal);
void DrawAssetRecordContextMenu(const AssetRecord& record);
void DrawAssetScanHeader();

#endif
