#if EDITOR

#include "AssetDatabase.h"

#include "AssetManager.h"
#include "AssetDir.h"
#include "Asset.h"
#include "Assets/Scene.h"
#include "Engine.h"
#include "Log.h"
#include "System/System.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

static AssetDatabase sAssetDatabase;

AssetDatabase* AssetDatabase::Get()
{
    return &sAssetDatabase;
}

AssetDatabase::~AssetDatabase()
{
    if (mThread.joinable())
        mThread.join();
}

const char* GetAssetTypeName(TypeId type)
{
    for (Factory* factory : Asset::GetFactoryList())
    {
        if (factory->GetType() == type)
            return factory->GetClassName();
    }
    return "Asset";
}

std::string FormatByteSize(uint64_t bytes)
{
    char text[32];
    if (bytes >= 1024ull * 1024ull * 1024ull)
        snprintf(text, sizeof(text), "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024ull * 1024ull)
        snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ull)
        snprintf(text, sizeof(text), "%.1f KB", bytes / 1024.0);
    else
        snprintf(text, sizeof(text), "%u B", (uint32_t)bytes);
    return text;
}

static void GatherStubs(AssetDir* dir, std::vector<AssetRecord>& out)
{
    if (dir == nullptr)
        return;

    for (AssetStub* stub : dir->mAssetStubs)
    {
        if (stub == nullptr || stub->mPath.empty())
            continue;

        AssetRecord record;
        record.mUuid = stub->mUuid;
        record.mName = stub->mName;
        record.mPath = stub->mPath;
        record.mDir = dir->mPath;
        record.mType = stub->mType;
        record.mTypeName = GetAssetTypeName(stub->mType);
        record.mEngine = stub->mEngineAsset;
        record.mAddon = dir->mAddonDir;
        out.push_back(record);
    }

    for (AssetDir* child : dir->mChildDirs)
        GatherStubs(child, out);
}

static void GatherScripts(const std::string& dirPath, std::vector<std::string>& out, int32_t depth = 0)
{
    if (depth > 16)
        return;

    std::vector<std::string> subDirs;

    DirEntry entry;
    SYS_OpenDirectory(dirPath, entry);
    while (entry.mValid)
    {
        if (strcmp(entry.mFilename, ".") != 0 && strcmp(entry.mFilename, "..") != 0)
        {
            std::string name = entry.mFilename;
            if (entry.mDirectory)
            {
                subDirs.push_back(dirPath + name + "/");
            }
            else
            {
                size_t dot = name.find_last_of('.');
                std::string ext = (dot != std::string::npos) ? name.substr(dot) : "";
                if (ext == ".lua" || ext == ".cs" || ext == ".xml")
                    out.push_back(dirPath + name);
            }
        }
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);

    // Recurse after the handle is closed: some platforms drop entries when directory
    // iteration is interleaved with other file access.
    for (const std::string& sub : subDirs)
        GatherScripts(sub, out, depth + 1);
}

void AssetDatabase::RequestScan()
{
    if (mScanning)
        return;

    if (mThread.joinable())
        mThread.join();

    mWork.clear();
    mWorkScripts.clear();
    GatherStubs(AssetManager::Get()->GetRootDirectory(), mWork);

    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (!projDir.empty())
    {
        GatherScripts(projDir + "Scripts/", mWorkScripts);
        GatherScripts(projDir + "Assets/", mWorkScripts);
    }

    mWorkTotal = (int32_t)(mWork.size() + mWorkScripts.size());
    mThreadProgress = 0;
    mThreadDone = false;
    mScanning = true;
    mThread = std::thread(&AssetDatabase::ScanThread, this);
}

static bool ReadWholeFile(const std::string& path, std::vector<uint8_t>& out)
{
    out.clear();
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr)
        return false;

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size > 0)
    {
        out.resize((size_t)size);
        size_t read = fread(out.data(), 1, (size_t)size, file);
        out.resize(read);
    }
    fclose(file);
    return true;
}

void AssetDatabase::ScanThread()
{
    std::unordered_map<uint64_t, int32_t> byUuid;
    std::unordered_map<std::string, int32_t> byName;

    // A 64K bitmap on the low 16 bits rejects almost every window before the hash lookup.
    std::vector<bool> prefilter(65536, false);

    for (int32_t i = 0; i < (int32_t)mWork.size(); ++i)
    {
        if (mWork[i].mUuid != 0)
        {
            byUuid[mWork[i].mUuid] = i;
            prefilter[mWork[i].mUuid & 0xFFFF] = true;
        }
        byName.emplace(mWork[i].mName, i);
    }

    std::vector<uint8_t> bytes;

    for (int32_t i = 0; i < (int32_t)mWork.size(); ++i)
    {
        AssetRecord& record = mWork[i];
        if (ReadWholeFile(record.mPath, bytes))
        {
            record.mFileSize = bytes.size();

            // Header: magic, version, type, embedded flag, id (21 bytes), then the name
            // as a 32-bit length and its characters.
            const size_t kHeader = 21;
            if (bytes.size() > kHeader + 4)
            {
                uint32_t nameLength = 0;
                memcpy(&nameLength, bytes.data() + kHeader, sizeof(nameLength));
                const size_t start = kHeader + 4 + (size_t)nameLength;
                if (nameLength < 1024 && start < bytes.size())
                {
                    uint64_t hash = 1469598103934665603ull; // FNV-1a
                    for (size_t b = start; b < bytes.size(); ++b)
                    {
                        hash ^= bytes[b];
                        hash *= 1099511628211ull;
                    }
                    record.mContentHash = hash;
                    record.mContentSize = bytes.size() - start;
                }
            }

            const size_t count = bytes.size() >= 8 ? bytes.size() - 7 : 0;
            const uint8_t* data = bytes.data();
            for (size_t offset = 0; offset < count; ++offset)
            {
                const uint16_t low = (uint16_t)(data[offset] | (data[offset + 1] << 8));
                if (!prefilter[low])
                    continue;

                uint64_t value;
                memcpy(&value, data + offset, sizeof(value));

                auto it = byUuid.find(value);
                if (it == byUuid.end() || it->second == i)
                    continue;

                if (std::find(record.mUses.begin(), record.mUses.end(), it->second) == record.mUses.end())
                    record.mUses.push_back(it->second);
            }
        }
        mThreadProgress = i + 1;
    }

    for (int32_t i = 0; i < (int32_t)mWork.size(); ++i)
    {
        for (int32_t used : mWork[i].mUses)
            mWork[used].mUsedBy.push_back(i);
    }

    // Scripts and UI documents refer to assets by name, in quotes.
    for (size_t s = 0; s < mWorkScripts.size(); ++s)
    {
        if (ReadWholeFile(mWorkScripts[s], bytes))
        {
            const char* text = (const char*)bytes.data();
            const size_t size = bytes.size();
            size_t pos = 0;
            while (pos < size)
            {
                const char quote = text[pos];
                if (quote != '"' && quote != '\'')
                {
                    ++pos;
                    continue;
                }

                size_t end = pos + 1;
                while (end < size && text[end] != quote && text[end] != '\n' && end - pos < 200)
                    ++end;

                if (end < size && text[end] == quote && end > pos + 1)
                {
                    std::string token(text + pos + 1, end - pos - 1);

                    // "Folder/Name" and "Name.oct" both mean the asset called Name.
                    size_t slash = token.find_last_of("/\\");
                    if (slash != std::string::npos)
                        token = token.substr(slash + 1);
                    size_t dot = token.find_last_of('.');
                    if (dot != std::string::npos)
                        token = token.substr(0, dot);

                    auto it = byName.find(token);
                    if (it != byName.end())
                    {
                        std::vector<std::string>& scripts = mWork[it->second].mScripts;
                        if (std::find(scripts.begin(), scripts.end(), mWorkScripts[s]) == scripts.end())
                            scripts.push_back(mWorkScripts[s]);
                    }
                    pos = end + 1;
                }
                else
                {
                    ++pos;
                }
            }
        }
        mThreadProgress = (int32_t)(mWork.size() + s + 1);
    }

    mThreadDone = true;
}

void AssetDatabase::Update()
{
    if (mScanning && mThreadDone)
    {
        mThread.join();
        mRecords.swap(mWork);
        mWork.clear();
        mWorkScripts.clear();
        mScanning = false;
        mHasData = true;
        ++mGeneration;
    }
}

float AssetDatabase::GetProgress() const
{
    return mWorkTotal > 0 ? (float)mThreadProgress.load() / (float)mWorkTotal : 0.0f;
}

int32_t AssetDatabase::Find(uint64_t uuid, const std::string& name) const
{
    for (int32_t i = 0; i < (int32_t)mRecords.size(); ++i)
    {
        if (uuid != 0 && mRecords[i].mUuid == uuid)
            return i;
    }
    for (int32_t i = 0; i < (int32_t)mRecords.size(); ++i)
    {
        if (mRecords[i].mName == name)
            return i;
    }
    return -1;
}

int32_t AssetDatabase::Find(const AssetStub* stub) const
{
    return stub ? Find(stub->mUuid, stub->mName) : -1;
}

bool AssetDatabase::IsUnreferenced(const AssetRecord& record) const
{
    if (record.mType == Scene::GetStaticType())
        return false;
    return record.mUsedBy.empty() && record.mScripts.empty();
}

#endif
