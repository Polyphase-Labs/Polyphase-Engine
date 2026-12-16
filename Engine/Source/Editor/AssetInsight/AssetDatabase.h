#pragma once

#if EDITOR

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "EngineTypes.h"

struct AssetStub;

struct AssetRecord
{
    uint64_t mUuid = 0;
    std::string mName;
    std::string mPath;
    std::string mDir;
    std::string mTypeName;
    TypeId mType = INVALID_TYPE_ID;
    bool mEngine = false;
    bool mAddon = false;
    uint64_t mFileSize = 0;

    // Hash and size of everything after the header and name, so two assets with the
    // same content compare equal whatever they are called.
    uint64_t mContentHash = 0;
    uint64_t mContentSize = 0;

    // Indices into the record list.
    std::vector<int32_t> mUses;
    std::vector<int32_t> mUsedBy;

    // Script files that mention this asset's name in a string.
    std::vector<std::string> mScripts;
};

// What every asset file on disk refers to, and how big it is.
//
// Built by reading the asset files as bytes on a worker thread and looking for the
// 64-bit ids of other assets, which is how a reference is stored. No asset is loaded,
// so a scan of a large project doesn't fill memory or touch the GPU. Scripts are
// searched for asset names in quotes. Both are evidence of use, not proof of absence:
// an asset loaded by a name that code builds at run time won't show up.
class AssetDatabase
{
public:
    static AssetDatabase* Get();
    ~AssetDatabase();

    void RequestScan();
    void Update();

    bool IsScanning() const { return mScanning; }
    bool HasData() const { return mHasData; }
    float GetProgress() const;
    uint32_t GetGeneration() const { return mGeneration; }

    const std::vector<AssetRecord>& GetRecords() const { return mRecords; }
    int32_t Find(const AssetStub* stub) const;
    int32_t Find(uint64_t uuid, const std::string& name) const;

    // True when nothing on disk refers to it. Scenes are entry points and never count.
    bool IsUnreferenced(const AssetRecord& record) const;

private:
    void ScanThread();

    std::vector<AssetRecord> mRecords;
    std::vector<AssetRecord> mWork;
    std::vector<std::string> mWorkScripts;

    std::thread mThread;
    std::atomic<bool> mThreadDone{ false };
    std::atomic<int32_t> mThreadProgress{ 0 };
    int32_t mWorkTotal = 0;

    bool mScanning = false;
    bool mHasData = false;
    uint32_t mGeneration = 0;
};

const char* GetAssetTypeName(TypeId type);
std::string FormatByteSize(uint64_t bytes);

#endif
