#if EDITOR

#include "AssetReplace.h"
#include "AssetDatabase.h"
#include "ReferencesPanel.h"

#include "ActionManager.h"
#include "EditorState.h"

#include "AssetManager.h"
#include "Asset.h"
#include "AssetRef.h"
#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "Property.h"
#include "World.h"
#include "Engine.h"
#include "Log.h"
#include "Utilities.h"
#include "System/System.h"

#include <cstdio>
#include <cstring>

// Magic, version, type, embedded flag and the asset's own id.
static const size_t kAssetHeaderSize = 4 + 4 + 4 + 1 + 8;

std::string AssetReplaceResult::Summary() const
{
    if (!mError.empty())
        return mError;

    std::string text = std::to_string(mFilesPatched) + " file(s) updated";
    if (mLiveEdits > 0)
        text += ", " + std::to_string(mLiveEdits) + " reference(s) changed in the open scene (save it to keep them)";
    if (mSkippedUnsaved > 0)
        text += ", " + std::to_string(mSkippedUnsaved) + " skipped because they have unsaved changes";
    if (!mNeedReload.empty())
        text += ". Still in memory with the old reference until the editor restarts: " + std::to_string(mNeedReload.size());
    if (mScriptMentions > 0)
        text += ". " + std::to_string(mScriptMentions) + " script(s) mention it by name and were not changed";
    return text;
}

static bool ReadFile(const std::string& path, std::vector<uint8_t>& out)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr)
        return false;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    out.resize(size > 0 ? (size_t)size : 0);
    size_t read = out.empty() ? 0 : fread(out.data(), 1, out.size(), file);
    fclose(file);
    return read == out.size();
}

static bool WriteFile(const std::string& path, const std::vector<uint8_t>& bytes)
{
    FILE* file = fopen(path.c_str(), "wb");
    if (file == nullptr)
        return false;
    size_t written = bytes.empty() ? 0 : fwrite(bytes.data(), 1, bytes.size(), file);
    fclose(file);
    return written == bytes.size();
}

// A reference is written as a format byte of 1, the 64-bit id, then the name.
static int32_t PatchReferences(std::vector<uint8_t>& bytes, uint64_t fromUuid, uint64_t toUuid)
{
    int32_t patched = 0;
    if (bytes.size() < kAssetHeaderSize + 9)
        return 0;

    for (size_t offset = kAssetHeaderSize; offset + 8 <= bytes.size(); ++offset)
    {
        if (bytes[offset - 1] != 1)
            continue;

        uint64_t value;
        memcpy(&value, bytes.data() + offset, sizeof(value));
        if (value != fromUuid)
            continue;

        memcpy(bytes.data() + offset, &toUuid, sizeof(toUuid));
        ++patched;
        offset += 7;
    }
    return patched;
}

static int32_t ReplaceInOpenScene(Asset* fromAsset, Asset* toAsset)
{
    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (root == nullptr || fromAsset == nullptr || toAsset == nullptr)
        return 0;

    int32_t edits = 0;
    ActionManager* am = ActionManager::Get();
    am->BeginActionGroup("Replace Asset");

    root->Traverse([&](Node* node)
    {
        std::vector<Property> props;
        node->GatherProperties(props);
        for (Property& prop : props)
        {
            if (prop.GetType() != DatumType::Asset)
                continue;
            for (uint32_t i = 0; i < prop.GetCount(); ++i)
            {
                if (prop.GetAsset(i) == fromAsset)
                {
                    am->EXE_EditProperty(node, PropertyOwnerType::Node, prop.mName, i, Datum(AssetRef(toAsset)));
                    ++edits;
                }
            }
        }
        return true;
    });

    am->EndActionGroup();
    return edits;
}

AssetReplaceResult ReplaceAssetReferences(const AssetRecord& from, const AssetRecord& to)
{
    AssetReplaceResult result;

    if (from.mUuid == 0 || to.mUuid == 0)
    {
        result.mError = "Both assets need an id. Save them once and rescan.";
        return result;
    }
    if (from.mType != to.mType)
    {
        result.mError = "The replacement must be the same type of asset.";
        return result;
    }

    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();
    const std::string& projDir = GetEngineState()->mProjectDirectory;

    EditScene* editScene = GetEditorState()->GetEditScene();
    Scene* openScene = editScene ? editScene->mSceneAsset.Get<Scene>() : nullptr;

    std::string backupDir;
    if (!projDir.empty())
    {
        if (!DoesDirExist((projDir + "Saves").c_str()))
            SYS_CreateDirectory((projDir + "Saves").c_str());
        backupDir = projDir + "Saves/AssetReplaceBackup";
        if (!DoesDirExist(backupDir.c_str()))
            SYS_CreateDirectory(backupDir.c_str());
    }

    // The open scene is whatever is in the world right now, saved or not.
    AssetStub* fromStub = ResolveRecordStub(from);
    AssetStub* toStub = ResolveRecordStub(to);
    if (fromStub != nullptr && toStub != nullptr)
    {
        if (fromStub->mAsset == nullptr) AssetManager::Get()->LoadAsset(*fromStub);
        if (toStub->mAsset == nullptr)   AssetManager::Get()->LoadAsset(*toStub);
        result.mLiveEdits = ReplaceInOpenScene(fromStub->mAsset, toStub->mAsset);
    }

    std::vector<uint8_t> bytes;
    for (int32_t userIndex : from.mUsedBy)
    {
        if (userIndex < 0 || userIndex >= (int32_t)records.size())
            continue;

        const AssetRecord& user = records[userIndex];
        AssetStub* stub = ResolveRecordStub(user);

        // Handled above, in memory; the file is rewritten when the user saves.
        if (stub != nullptr && stub->mAsset != nullptr && stub->mAsset == openScene)
            continue;

        // Patching the file under an asset with unsaved edits would lose one or the other.
        if (stub != nullptr && stub->mAsset != nullptr && stub->mAsset->GetDirtyFlag())
        {
            ++result.mSkippedUnsaved;
            continue;
        }

        if (user.mEngine || !ReadFile(user.mPath, bytes))
            continue;

        const std::vector<uint8_t> original = bytes;
        if (PatchReferences(bytes, from.mUuid, to.mUuid) == 0)
            continue;

        if (!backupDir.empty())
            WriteFile(backupDir + "/" + user.mName + ".oct", original);

        if (!WriteFile(user.mPath, bytes))
        {
            LogWarning("Replace asset: could not write %s", user.mPath.c_str());
            continue;
        }
        ++result.mFilesPatched;

        // Drop the stale copy so the next load reads the patched file.
        if (stub != nullptr && stub->mAsset != nullptr && !AssetManager::Get()->UnloadAsset(*stub))
            result.mNeedReload.push_back(user.mName);
    }

    result.mScriptMentions = (int32_t)from.mScripts.size();

    LogDebug("Replace %s with %s: %s", from.mName.c_str(), to.mName.c_str(), result.Summary().c_str());
    return result;
}

#endif
