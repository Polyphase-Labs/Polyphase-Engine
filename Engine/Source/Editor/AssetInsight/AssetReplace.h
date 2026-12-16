#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

struct AssetRecord;

struct AssetReplaceResult
{
    int32_t mFilesPatched = 0;
    int32_t mLiveEdits = 0;
    int32_t mSkippedUnsaved = 0;
    int32_t mScriptMentions = 0;
    std::vector<std::string> mNeedReload;
    std::string mError;

    std::string Summary() const;
};

// Points every reference to `from` at `to` instead.
//
// Asset files are patched in place: a reference stores the target's 64-bit id, so the
// swap changes eight bytes and nothing moves. The original of each patched file is
// copied to <Project>/Saves/AssetReplaceBackup first. The open scene is edited through
// the undo system instead, so it is changed in memory and saved by the user as usual.
// Assets with unsaved changes are skipped rather than overwritten.
//
// Call AssetDatabase::RequestScan afterwards.
AssetReplaceResult ReplaceAssetReferences(const AssetRecord& from, const AssetRecord& to);

#endif
