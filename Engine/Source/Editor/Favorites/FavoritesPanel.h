#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

#include "Maths.h"

class Node;
class AssetDir;
struct AssetStub;

enum class FavoriteKind : uint8_t
{
    Asset,
    Node,
    Folder
};

struct FavoriteItem
{
    FavoriteKind mKind = FavoriteKind::Asset;

    // Asset: the asset itself. Node: the scene that owns the node.
    uint64_t mAssetUuid = 0;
    std::string mAssetName;

    // Node only. The path is the fallback for nodes saved before they had a UUID.
    uint64_t mNodeUuid = 0;
    std::string mNodePath;

    // Folder only.
    std::string mDirPath;

    std::string mLabel;
};

struct FavoriteGroup
{
    int32_t mId = 0;
    std::string mName;
    bool mShared = false;
    bool mOpen = true;
    bool mHasColor = false;
    glm::vec4 mColor = { 1.0f, 1.0f, 1.0f, 1.0f };
    std::vector<FavoriteItem> mItems;
    std::vector<FavoriteGroup> mGroups;
};

// Pinned assets, scenes, folders and nodes for the open project.
// Shared groups are written to <Project>/EditorData/Favorites.json so they can be
// committed; personal groups go to <Project>/Saves/Favorites.user.json.
class FavoritesPanel
{
public:
    void DrawContent();
    void Update();

    void AddNode(Node* node, int32_t groupId = -1);
    void AddAsset(AssetStub* stub, int32_t groupId = -1);
    void AddFolder(AssetDir* dir, int32_t groupId = -1);

    // Opens the scene if it isn't the open one, then selects and frames the node.
    void GoToNode(uint64_t sceneUuid, const std::string& sceneName, uint64_t nodeUuid, const std::string& nodePath);

    bool mVisible = false;

private:
    void EnsureLoaded();
    void Load();
    void Save();

    FavoriteGroup* FindGroup(int32_t id);
    FavoriteGroup* FindGroupIn(std::vector<FavoriteGroup>& groups, int32_t id);
    FavoriteGroup* DefaultGroup();
    FavoriteGroup* TargetGroup(int32_t groupId);
    void AddItem(const FavoriteItem& item, int32_t groupId);

    void DrawGroup(FavoriteGroup& group, bool shared);
    void DrawItem(FavoriteGroup& group, int32_t index);
    void DrawSceneGroup();
    void AcceptDrops(int32_t groupId, int32_t insertIndex);
    void Activate(const FavoriteItem& item, bool open);
    void ApplyPending();

    std::vector<FavoriteGroup> mGroups;
    std::string mLoadedProject;
    int32_t mNextGroupId = 1;
    bool mLoaded = false;
    bool mDirty = false;
    char mFilter[64] = {};

    // Edits queued while drawing, applied once the tree has been walked.
    struct PendingOp
    {
        enum Type { None, RemoveItem, MoveItem, RemoveGroup, AddGroup, MoveGroup, SetShared } mType = None;
        int32_t mGroupId = -1;
        int32_t mIndex = -1;
        int32_t mDestGroupId = -1;
        int32_t mDestIndex = -1;
        bool mFlag = false;
    };
    std::vector<PendingOp> mPending;

    int32_t mRenameGroupId = -1;
    char mRenameBuffer[64] = {};

    // A node favourite in another scene: open the scene, then select once it is loaded.
    FavoriteItem mPendingSelect;
    int32_t mPendingSelectFrames = 0;
};

FavoritesPanel* GetFavoritesPanel();

#endif
