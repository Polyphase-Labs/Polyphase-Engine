#if EDITOR

#include "FavoritesPanel.h"

#include "EditorExtras.h"
#include "EditorState.h"
#include "EditorConstants.h"
#include "EditorIcons.h"
#include "Preferences/JsonSettings.h"

#include "AssetManager.h"
#include "AssetDir.h"
#include "Asset.h"
#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "World.h"
#include "Engine.h"
#include "Log.h"
#include "Utilities.h"
#include "System/System.h"

#include "document.h"
#include "imgui.h"

#include <algorithm>
#include <cstring>
#include <functional>

static const char* kFavoritePayload = "DND_FAVORITE";
static const int32_t kSceneGroupId = -2;

struct FavoriteDragPayload
{
    int32_t mGroupId;
    int32_t mIndex;
};

static FavoritesPanel sFavoritesPanel;

// The group whose children are being drawn, so a child can name its owner when it asks to be deleted.
static int32_t sParentGroupId = -1;

FavoritesPanel* GetFavoritesPanel()
{
    return &sFavoritesPanel;
}

static std::string SharedFilePath()
{
    return GetEngineState()->mProjectDirectory + "EditorData/Favorites.json";
}

static std::string PersonalFilePath()
{
    return GetEngineState()->mProjectDirectory + "Saves/Favorites.user.json";
}

static Scene* CurrentScene()
{
    EditScene* editScene = GetEditorState()->GetEditScene();
    return editScene ? editScene->mSceneAsset.Get<Scene>() : nullptr;
}

static std::string BuildNodePath(Node* node)
{
    std::string path;
    while (node != nullptr && node->GetParent() != nullptr)
    {
        path = path.empty() ? node->GetName() : (node->GetName() + "/" + path);
        node = node->GetParent();
    }
    return path;
}

static Node* ResolveNode(const FavoriteItem& item)
{
    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (root == nullptr)
        return nullptr;

    Node* found = nullptr;
    if (item.mNodeUuid != 0)
    {
        root->ForEach([&](Node* node) -> bool
        {
            if (node->GetPersistentUuid() == item.mNodeUuid)
            {
                found = node;
                return false;
            }
            return true;
        });
    }

    if (found == nullptr && !item.mNodePath.empty())
    {
        Node* cur = root;
        size_t start = 0;
        while (cur != nullptr && start <= item.mNodePath.size())
        {
            size_t slash = item.mNodePath.find('/', start);
            std::string name = item.mNodePath.substr(start, slash == std::string::npos ? std::string::npos : slash - start);

            Node* next = nullptr;
            for (uint32_t i = 0; i < cur->GetNumChildren(); ++i)
            {
                if (cur->GetChild(i)->GetName() == name)
                {
                    next = cur->GetChild(i);
                    break;
                }
            }
            cur = next;

            if (slash == std::string::npos)
                break;
            start = slash + 1;
        }
        found = cur;
    }

    return found;
}

static AssetStub* ResolveStub(const FavoriteItem& item)
{
    AssetManager* am = AssetManager::Get();
    AssetStub* stub = (item.mAssetUuid != 0) ? am->GetAssetStubByUuid(item.mAssetUuid) : nullptr;
    if (stub == nullptr && !item.mAssetName.empty())
        stub = am->GetAssetStub(item.mAssetName);
    return stub;
}

static AssetDir* FindDirByPath(AssetDir* dir, const std::string& path)
{
    if (dir == nullptr)
        return nullptr;
    if (dir->mPath == path)
        return dir;
    for (AssetDir* child : dir->mChildDirs)
    {
        if (AssetDir* found = FindDirByPath(child, path))
            return found;
    }
    return nullptr;
}

static bool ItemMatches(const FavoriteItem& a, const FavoriteItem& b)
{
    if (a.mKind != b.mKind)
        return false;
    switch (a.mKind)
    {
    case FavoriteKind::Asset:  return a.mAssetUuid == b.mAssetUuid && a.mAssetName == b.mAssetName;
    case FavoriteKind::Folder: return a.mDirPath == b.mDirPath;
    case FavoriteKind::Node:   return a.mAssetUuid == b.mAssetUuid && a.mNodeUuid == b.mNodeUuid && a.mNodePath == b.mNodePath;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------

static void WriteGroup(const FavoriteGroup& group, rapidjson::Value& out, rapidjson::Document::AllocatorType& alloc)
{
    out.SetObject();
    out.AddMember("name", rapidjson::Value(group.mName.c_str(), alloc), alloc);
    out.AddMember("open", group.mOpen, alloc);
    if (group.mHasColor)
    {
        rapidjson::Value color(rapidjson::kArrayType);
        color.PushBack(group.mColor.r, alloc).PushBack(group.mColor.g, alloc).PushBack(group.mColor.b, alloc);
        out.AddMember("color", color, alloc);
    }

    rapidjson::Value items(rapidjson::kArrayType);
    for (const FavoriteItem& item : group.mItems)
    {
        rapidjson::Value v(rapidjson::kObjectType);
        const char* kind = item.mKind == FavoriteKind::Asset ? "asset" : (item.mKind == FavoriteKind::Node ? "node" : "folder");
        v.AddMember("kind", rapidjson::Value(kind, alloc), alloc);
        v.AddMember("label", rapidjson::Value(item.mLabel.c_str(), alloc), alloc);
        if (item.mKind != FavoriteKind::Folder)
        {
            // 64-bit ids go out as text: JSON numbers lose precision past 2^53.
            v.AddMember("asset", rapidjson::Value(std::to_string(item.mAssetUuid).c_str(), alloc), alloc);
            v.AddMember("assetName", rapidjson::Value(item.mAssetName.c_str(), alloc), alloc);
        }
        if (item.mKind == FavoriteKind::Node)
        {
            v.AddMember("node", rapidjson::Value(std::to_string(item.mNodeUuid).c_str(), alloc), alloc);
            v.AddMember("nodePath", rapidjson::Value(item.mNodePath.c_str(), alloc), alloc);
        }
        if (item.mKind == FavoriteKind::Folder)
        {
            v.AddMember("dir", rapidjson::Value(item.mDirPath.c_str(), alloc), alloc);
        }
        items.PushBack(v, alloc);
    }
    out.AddMember("items", items, alloc);

    rapidjson::Value groups(rapidjson::kArrayType);
    for (const FavoriteGroup& child : group.mGroups)
    {
        rapidjson::Value v;
        WriteGroup(child, v, alloc);
        groups.PushBack(v, alloc);
    }
    out.AddMember("groups", groups, alloc);
}

static std::string ReadString(const rapidjson::Value& v, const char* key)
{
    return (v.HasMember(key) && v[key].IsString()) ? v[key].GetString() : "";
}

static uint64_t ReadUuid(const rapidjson::Value& v, const char* key)
{
    std::string text = ReadString(v, key);
    return text.empty() ? 0 : strtoull(text.c_str(), nullptr, 10);
}

static void ReadGroup(const rapidjson::Value& in, FavoriteGroup& group, bool shared, int32_t& nextId)
{
    group.mId = nextId++;
    group.mShared = shared;
    group.mName = ReadString(in, "name");
    group.mOpen = !(in.HasMember("open") && in["open"].IsBool()) || in["open"].GetBool();

    if (in.HasMember("color") && in["color"].IsArray() && in["color"].Size() >= 3)
    {
        group.mHasColor = true;
        group.mColor = glm::vec4(in["color"][0].GetFloat(), in["color"][1].GetFloat(), in["color"][2].GetFloat(), 1.0f);
    }

    if (in.HasMember("items") && in["items"].IsArray())
    {
        for (rapidjson::SizeType i = 0; i < in["items"].Size(); ++i)
        {
            const rapidjson::Value& v = in["items"][i];
            if (!v.IsObject())
                continue;

            FavoriteItem item;
            std::string kind = ReadString(v, "kind");
            item.mKind = kind == "node" ? FavoriteKind::Node : (kind == "folder" ? FavoriteKind::Folder : FavoriteKind::Asset);
            item.mLabel = ReadString(v, "label");
            item.mAssetUuid = ReadUuid(v, "asset");
            item.mAssetName = ReadString(v, "assetName");
            item.mNodeUuid = ReadUuid(v, "node");
            item.mNodePath = ReadString(v, "nodePath");
            item.mDirPath = ReadString(v, "dir");
            group.mItems.push_back(item);
        }
    }

    if (in.HasMember("groups") && in["groups"].IsArray())
    {
        for (rapidjson::SizeType i = 0; i < in["groups"].Size(); ++i)
        {
            if (!in["groups"][i].IsObject())
                continue;
            group.mGroups.emplace_back();
            ReadGroup(in["groups"][i], group.mGroups.back(), shared, nextId);
        }
    }
}

void FavoritesPanel::EnsureLoaded()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (!mLoaded || projDir != mLoadedProject)
    {
        Load();
    }
}

void FavoritesPanel::Load()
{
    mGroups.clear();
    mPending.clear();
    mNextGroupId = 1;
    mLoaded = true;
    mDirty = false;
    mLoadedProject = GetEngineState()->mProjectDirectory;

    if (mLoadedProject.empty())
        return;

    const std::string paths[2] = { SharedFilePath(), PersonalFilePath() };
    for (int32_t f = 0; f < 2; ++f)
    {
        rapidjson::Document doc;
        if (!SYS_DoesFileExist(paths[f].c_str(), false) || !JsonSettings::LoadFromFile(paths[f], doc))
            continue;
        if (!doc.IsObject() || !doc.HasMember("groups") || !doc["groups"].IsArray())
            continue;

        for (rapidjson::SizeType i = 0; i < doc["groups"].Size(); ++i)
        {
            if (!doc["groups"][i].IsObject())
                continue;
            mGroups.emplace_back();
            ReadGroup(doc["groups"][i], mGroups.back(), f == 0, mNextGroupId);
        }
    }
}

void FavoritesPanel::Save()
{
    mDirty = false;
    if (mLoadedProject.empty())
        return;

    for (int32_t f = 0; f < 2; ++f)
    {
        const bool shared = (f == 0);
        const std::string path = shared ? SharedFilePath() : PersonalFilePath();

        rapidjson::Document doc;
        doc.SetObject();
        rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();
        doc.AddMember("version", 1, alloc);

        rapidjson::Value groups(rapidjson::kArrayType);
        for (const FavoriteGroup& group : mGroups)
        {
            if (group.mShared != shared)
                continue;
            rapidjson::Value v;
            WriteGroup(group, v, alloc);
            groups.PushBack(v, alloc);
        }

        // Don't create a shared file (or its folder) for a project that has no shared groups.
        if (groups.Empty() && !SYS_DoesFileExist(path.c_str(), false))
            continue;

        doc.AddMember("groups", groups, alloc);

        std::string dir = mLoadedProject + (shared ? "EditorData" : "Saves");
        if (!DoesDirExist(dir.c_str()))
            SYS_CreateDirectory(dir.c_str());

        if (!JsonSettings::SaveToFile(path, doc))
            LogWarning("Favorites: could not write '%s'", path.c_str());
    }
}

// ---------------------------------------------------------------------------
// Editing
// ---------------------------------------------------------------------------

FavoriteGroup* FavoritesPanel::FindGroupIn(std::vector<FavoriteGroup>& groups, int32_t id)
{
    for (FavoriteGroup& group : groups)
    {
        if (group.mId == id)
            return &group;
        if (FavoriteGroup* found = FindGroupIn(group.mGroups, id))
            return found;
    }
    return nullptr;
}

FavoriteGroup* FavoritesPanel::FindGroup(int32_t id)
{
    return FindGroupIn(mGroups, id);
}

FavoriteGroup* FavoritesPanel::DefaultGroup()
{
    if (mGroups.empty())
    {
        FavoriteGroup group;
        group.mId = mNextGroupId++;
        group.mName = "Favorites";
        mGroups.push_back(group);
    }
    return &mGroups[0];
}

FavoriteGroup* FavoritesPanel::TargetGroup(int32_t groupId)
{
    FavoriteGroup* group = (groupId >= 0) ? FindGroup(groupId) : nullptr;
    return group ? group : DefaultGroup();
}

void FavoritesPanel::AddItem(const FavoriteItem& item, int32_t groupId)
{
    EnsureLoaded();
    if (mLoadedProject.empty())
    {
        LogWarning("Favorites: open a project first.");
        return;
    }

    FavoriteGroup* group = TargetGroup(groupId);
    for (const FavoriteItem& existing : group->mItems)
    {
        if (ItemMatches(existing, item))
            return;
    }

    group->mItems.push_back(item);
    group->mOpen = true;
    mDirty = true;
    mVisible = true;
}

void FavoritesPanel::AddNode(Node* node, int32_t groupId)
{
    if (node == nullptr)
        return;

    Scene* scene = CurrentScene();
    if (scene == nullptr)
    {
        LogWarning("Favorites: save the scene before adding one of its nodes.");
        return;
    }

    node->EnsurePersistentUuid();

    FavoriteItem item;
    item.mKind = FavoriteKind::Node;
    item.mAssetUuid = scene->GetUuid();
    item.mAssetName = scene->GetName();
    item.mNodeUuid = node->GetPersistentUuid();
    item.mNodePath = BuildNodePath(node);
    item.mLabel = node->GetName();
    AddItem(item, groupId);
}

void FavoritesPanel::AddAsset(AssetStub* stub, int32_t groupId)
{
    if (stub == nullptr)
        return;

    FavoriteItem item;
    item.mKind = FavoriteKind::Asset;
    item.mAssetUuid = stub->mUuid;
    item.mAssetName = stub->mName;
    item.mLabel = stub->mName;
    AddItem(item, groupId);
}

void FavoritesPanel::AddFolder(AssetDir* dir, int32_t groupId)
{
    if (dir == nullptr)
        return;

    FavoriteItem item;
    item.mKind = FavoriteKind::Folder;
    item.mDirPath = dir->mPath;
    item.mLabel = dir->mName;
    AddItem(item, groupId);
}

void FavoritesPanel::Activate(const FavoriteItem& item, bool open)
{
    EditorState* es = GetEditorState();

    switch (item.mKind)
    {
    case FavoriteKind::Asset:
    {
        AssetStub* stub = ResolveStub(item);
        if (stub == nullptr)
            break;

        es->SetSelectedAssetStub(stub);
        if (open)
        {
            if (stub->mType == Scene::GetStaticType())
            {
                if (stub->mAsset == nullptr)
                    AssetManager::Get()->LoadAsset(*stub);
                Scene* scene = stub->mAsset ? stub->mAsset->As<Scene>() : nullptr;
                if (scene != nullptr)
                    es->OpenEditScene(scene);
            }
            else
            {
                es->BrowseToAsset(stub->mName);
            }
        }
        break;
    }
    case FavoriteKind::Folder:
    {
        AssetDir* dir = FindDirByPath(AssetManager::Get()->GetRootDirectory(), item.mDirPath);
        if (dir != nullptr)
            es->SetAssetDirectory(dir, true);
        break;
    }
    case FavoriteKind::Node:
    {
        Scene* scene = CurrentScene();
        const bool inThisScene = scene != nullptr &&
            (scene->GetUuid() == item.mAssetUuid || scene->GetName() == item.mAssetName);

        if (inThisScene)
        {
            Node* node = ResolveNode(item);
            if (node != nullptr)
            {
                es->SetSelectedNode(node);
                if (open)
                    EditorExtras::RequestFocusSelection();
            }
        }
        else if (open)
        {
            AssetStub* stub = ResolveStub(item);
            if (stub != nullptr)
            {
                if (stub->mAsset == nullptr)
                    AssetManager::Get()->LoadAsset(*stub);
                Scene* target = stub->mAsset ? stub->mAsset->As<Scene>() : nullptr;
                if (target != nullptr)
                {
                    es->OpenEditScene(target);
                    mPendingSelect = item;
                    mPendingSelectFrames = 120;
                }
            }
        }
        break;
    }
    }
}

void FavoritesPanel::GoToNode(uint64_t sceneUuid, const std::string& sceneName, uint64_t nodeUuid, const std::string& nodePath)
{
    FavoriteItem item;
    item.mKind = FavoriteKind::Node;
    item.mAssetUuid = sceneUuid;
    item.mAssetName = sceneName;
    item.mNodeUuid = nodeUuid;
    item.mNodePath = nodePath;
    Activate(item, true);
}

void FavoritesPanel::Update()
{
    if (mPendingSelectFrames > 0)
    {
        --mPendingSelectFrames;

        Scene* scene = CurrentScene();
        if (scene != nullptr &&
            (scene->GetUuid() == mPendingSelect.mAssetUuid || scene->GetName() == mPendingSelect.mAssetName))
        {
            Node* node = ResolveNode(mPendingSelect);
            if (node != nullptr)
            {
                GetEditorState()->SetSelectedNode(node);
                EditorExtras::RequestFocusSelection();
                mPendingSelectFrames = 0;
            }
        }
    }
}

void FavoritesPanel::ApplyPending()
{
    for (const PendingOp& op : mPending)
    {
        switch (op.mType)
        {
        case PendingOp::RemoveItem:
        {
            FavoriteGroup* group = FindGroup(op.mGroupId);
            if (group && op.mIndex >= 0 && op.mIndex < (int32_t)group->mItems.size())
                group->mItems.erase(group->mItems.begin() + op.mIndex);
            break;
        }
        case PendingOp::MoveItem:
        {
            FavoriteGroup* src = FindGroup(op.mGroupId);
            FavoriteGroup* dst = FindGroup(op.mDestGroupId);
            if (src == nullptr || dst == nullptr || op.mIndex < 0 || op.mIndex >= (int32_t)src->mItems.size())
                break;

            FavoriteItem item = src->mItems[op.mIndex];
            src->mItems.erase(src->mItems.begin() + op.mIndex);

            int32_t dest = op.mDestIndex;
            if (src == dst && dest > op.mIndex)
                --dest;
            if (dest < 0 || dest > (int32_t)dst->mItems.size())
                dest = (int32_t)dst->mItems.size();
            dst->mItems.insert(dst->mItems.begin() + dest, item);
            dst->mOpen = true;
            break;
        }
        case PendingOp::RemoveGroup:
        {
            std::vector<FavoriteGroup>* owner = &mGroups;
            FavoriteGroup* parent = FindGroup(op.mDestGroupId);
            if (parent != nullptr)
                owner = &parent->mGroups;
            for (size_t i = 0; i < owner->size(); ++i)
            {
                if ((*owner)[i].mId == op.mGroupId)
                {
                    owner->erase(owner->begin() + i);
                    break;
                }
            }
            break;
        }
        case PendingOp::AddGroup:
        {
            FavoriteGroup group;
            group.mId = mNextGroupId++;
            group.mName = "New Group";

            FavoriteGroup* parent = FindGroup(op.mGroupId);
            if (parent != nullptr)
            {
                group.mShared = parent->mShared;
                parent->mOpen = true;
                parent->mGroups.push_back(group);
            }
            else
            {
                group.mShared = op.mFlag;
                mGroups.push_back(group);
            }

            mRenameGroupId = group.mId;
            strncpy(mRenameBuffer, group.mName.c_str(), sizeof(mRenameBuffer) - 1);
            break;
        }
        case PendingOp::MoveGroup:
        {
            std::vector<FavoriteGroup>* owner = &mGroups;
            FavoriteGroup* parent = FindGroup(op.mDestGroupId);
            if (parent != nullptr)
                owner = &parent->mGroups;
            for (int32_t i = 0; i < (int32_t)owner->size(); ++i)
            {
                if ((*owner)[i].mId != op.mGroupId)
                    continue;
                int32_t other = i + op.mIndex;
                if (other >= 0 && other < (int32_t)owner->size())
                    std::swap((*owner)[i], (*owner)[other]);
                break;
            }
            break;
        }
        case PendingOp::SetShared:
        {
            // Sharing is per top-level group; its children follow it into the same file.
            std::function<void(FavoriteGroup&)> apply = [&](FavoriteGroup& g)
            {
                g.mShared = op.mFlag;
                for (FavoriteGroup& child : g.mGroups)
                    apply(child);
            };
            FavoriteGroup* group = FindGroup(op.mGroupId);
            if (group != nullptr)
                apply(*group);
            break;
        }
        default:
            break;
        }
        mDirty = true;
    }
    mPending.clear();
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void FavoritesPanel::AcceptDrops(int32_t groupId, int32_t insertIndex)
{
    if (!ImGui::BeginDragDropTarget())
        return;

    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(DRAGDROP_NODE))
    {
        AddNode(*(Node**)payload->Data, groupId);
    }
    else if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(DRAGDROP_ASSET))
    {
        AddAsset(*(AssetStub**)payload->Data, groupId);
    }
    else if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(DRAGDROP_DIR))
    {
        AddFolder(*(AssetDir**)payload->Data, groupId);
    }
    else if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kFavoritePayload))
    {
        const FavoriteDragPayload* drag = (const FavoriteDragPayload*)payload->Data;
        PendingOp op;
        op.mType = PendingOp::MoveItem;
        op.mGroupId = drag->mGroupId;
        op.mIndex = drag->mIndex;
        op.mDestGroupId = groupId >= 0 ? groupId : DefaultGroup()->mId;
        op.mDestIndex = insertIndex;
        mPending.push_back(op);
    }

    ImGui::EndDragDropTarget();
}

static bool PassesFilter(const FavoriteItem& item, const char* filter)
{
    if (filter[0] == '\0')
        return true;

    std::string label = item.mLabel;
    std::string needle = filter;
    std::transform(label.begin(), label.end(), label.begin(), [](unsigned char c) { return (char)tolower(c); });
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char c) { return (char)tolower(c); });
    return label.find(needle) != std::string::npos;
}

void FavoritesPanel::DrawItem(FavoriteGroup& group, int32_t index)
{
    FavoriteItem& item = group.mItems[index];
    if (!PassesFilter(item, mFilter))
        return;

    AssetStub* stub = (item.mKind != FavoriteKind::Folder) ? ResolveStub(item) : nullptr;
    Scene* scene = CurrentScene();
    const bool nodeInThisScene = item.mKind == FavoriteKind::Node && scene != nullptr &&
        (scene->GetUuid() == item.mAssetUuid || scene->GetName() == item.mAssetName);
    Node* node = nodeInThisScene ? ResolveNode(item) : nullptr;

    bool missing = false;
    const char* icon = ICON_ASSETS;
    ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    std::string detail;

    switch (item.mKind)
    {
    case FavoriteKind::Asset:
        missing = (stub == nullptr);
        if (stub != nullptr)
        {
            glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(stub->mType);
            color = ImVec4(c.r, c.g, c.b, c.a);
            item.mLabel = stub->mName;
            if (stub->mType == Scene::GetStaticType())
                icon = ICON_SCENE;
        }
        break;
    case FavoriteKind::Folder:
        icon = ICON_MATERIAL_SYMBOLS_FOLDER_SHARP;
        missing = FindDirByPath(AssetManager::Get()->GetRootDirectory(), item.mDirPath) == nullptr;
        break;
    case FavoriteKind::Node:
        icon = ICON_HIERARCHY;
        missing = (stub == nullptr) || (nodeInThisScene && node == nullptr);
        if (node != nullptr)
            item.mLabel = node->GetName();
        detail = stub ? stub->mName : item.mAssetName;
        break;
    }

    ImGui::PushID(index);

    if (missing)
        color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);

    std::string label = std::string(icon) + "  " + item.mLabel;
    if (missing)
        label += "  (missing)";

    const bool selected =
        (node != nullptr && GetEditorState()->IsNodeSelected(node)) ||
        (item.mKind == FavoriteKind::Asset && stub != nullptr && GetEditorState()->GetSelectedAssetStub() == stub);

    ImGui::PushStyleColor(ImGuiCol_Text, color);
    if (ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
    {
        if (!missing)
            Activate(item, ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
    }
    ImGui::PopStyleColor();

    if (!detail.empty() && !nodeInThisScene)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", detail.c_str());
    }

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    {
        switch (item.mKind)
        {
        case FavoriteKind::Asset:  ImGui::SetTooltip("%s", stub ? stub->mPath.c_str() : item.mAssetName.c_str()); break;
        case FavoriteKind::Folder: ImGui::SetTooltip("%s", item.mDirPath.c_str()); break;
        case FavoriteKind::Node:   ImGui::SetTooltip("%s\nin %s", item.mNodePath.c_str(), item.mAssetName.c_str()); break;
        }
    }

    if (ImGui::BeginDragDropSource())
    {
        // Carry the real asset or node so the item can be dropped into an inspector slot,
        // the viewport or the scene tree; otherwise it is a reorder within this panel.
        static AssetStub* sDragStub = nullptr;
        static Node* sDragNode = nullptr;
        if (item.mKind == FavoriteKind::Asset && stub != nullptr && !ImGui::GetIO().KeyAlt)
        {
            sDragStub = stub;
            ImGui::SetDragDropPayload(DRAGDROP_ASSET, &sDragStub, sizeof(AssetStub*));
        }
        else if (item.mKind == FavoriteKind::Node && node != nullptr && !ImGui::GetIO().KeyAlt)
        {
            sDragNode = node;
            ImGui::SetDragDropPayload(DRAGDROP_NODE, &sDragNode, sizeof(Node*));
        }
        else
        {
            FavoriteDragPayload drag = { group.mId, index };
            ImGui::SetDragDropPayload(kFavoritePayload, &drag, sizeof(drag));
        }
        ImGui::Text("%s", item.mLabel.c_str());
        ImGui::EndDragDropSource();
    }

    AcceptDrops(group.mId, index);

    if (ImGui::BeginPopupContextItem("##FavItemCtx"))
    {
        if (item.mKind == FavoriteKind::Asset)
        {
            if (ImGui::MenuItem("Open", nullptr, false, !missing))
                Activate(item, true);
            if (ImGui::MenuItem("Reveal in Assets", nullptr, false, !missing))
                GetEditorState()->BrowseToAsset(stub->mName);
            if (ImGui::MenuItem("Find References", nullptr, false, !missing))
                EditorExtras::ShowReferences(stub);
        }
        else if (item.mKind == FavoriteKind::Node)
        {
            if (ImGui::MenuItem(nodeInThisScene ? "Select and Frame" : "Open Scene and Select", nullptr, false, !missing))
                Activate(item, true);
        }
        else
        {
            if (ImGui::MenuItem("Show in Assets", nullptr, false, !missing))
                Activate(item, true);
        }

        ImGui::Separator();
        if (ImGui::MenuItem("Move Up", nullptr, false, index > 0))
        {
            PendingOp op;
            op.mType = PendingOp::MoveItem;
            op.mGroupId = op.mDestGroupId = group.mId;
            op.mIndex = index;
            op.mDestIndex = index - 1;
            mPending.push_back(op);
        }
        if (ImGui::MenuItem("Move Down", nullptr, false, index + 1 < (int32_t)group.mItems.size()))
        {
            PendingOp op;
            op.mType = PendingOp::MoveItem;
            op.mGroupId = op.mDestGroupId = group.mId;
            op.mIndex = index;
            op.mDestIndex = index + 2;
            mPending.push_back(op);
        }
        if (ImGui::MenuItem("Remove"))
        {
            PendingOp op;
            op.mType = PendingOp::RemoveItem;
            op.mGroupId = group.mId;
            op.mIndex = index;
            mPending.push_back(op);
        }
        ImGui::EndPopup();
    }

    ImGui::PopID();
}

void FavoritesPanel::DrawGroup(FavoriteGroup& group, bool topLevel)
{
    ImGui::PushID(group.mId);

    if (mRenameGroupId == group.mId)
    {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::SetKeyboardFocusHere();
        if (ImGui::InputText("##FavRename", mRenameBuffer, sizeof(mRenameBuffer),
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
        {
            if (mRenameBuffer[0] != '\0')
                group.mName = mRenameBuffer;
            mRenameGroupId = -1;
            mDirty = true;
        }
        else if (ImGui::IsItemDeactivated())
        {
            mRenameGroupId = -1;
        }
        ImGui::PopID();
        return;
    }

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    ImGui::SetNextItemOpen(group.mOpen || mFilter[0] != '\0');

    if (group.mHasColor)
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(group.mColor.r, group.mColor.g, group.mColor.b, 1.0f));

    std::string label = std::string(group.mOpen ? ICON_MATERIAL_SYMBOLS_FOLDER_OPEN_SHARP : ICON_MATERIAL_SYMBOLS_FOLDER_SHARP) +
        "  " + group.mName + "###grp";
    bool open = ImGui::TreeNodeEx(label.c_str(), flags);

    if (group.mHasColor)
        ImGui::PopStyleColor();

    if (mFilter[0] == '\0' && ImGui::IsItemToggledOpen())
    {
        group.mOpen = open;
        mDirty = true;
    }

    AcceptDrops(group.mId, -1);

    if (topLevel && group.mShared)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("shared");
    }

    if (ImGui::BeginPopupContextItem("##FavGroupCtx"))
    {
        if (ImGui::MenuItem("Rename"))
        {
            mRenameGroupId = group.mId;
            strncpy(mRenameBuffer, group.mName.c_str(), sizeof(mRenameBuffer) - 1);
            mRenameBuffer[sizeof(mRenameBuffer) - 1] = '\0';
        }
        if (ImGui::MenuItem("New Sub-group"))
        {
            PendingOp op;
            op.mType = PendingOp::AddGroup;
            op.mGroupId = group.mId;
            mPending.push_back(op);
        }

        if (ImGui::BeginMenu("Color"))
        {
            float color[3] = { group.mColor.r, group.mColor.g, group.mColor.b };
            if (ImGui::ColorEdit3("##FavGroupColor", color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_PickerHueWheel))
            {
                group.mColor = glm::vec4(color[0], color[1], color[2], 1.0f);
                group.mHasColor = true;
                mDirty = true;
            }
            if (ImGui::MenuItem("Clear Color", nullptr, false, group.mHasColor))
            {
                group.mHasColor = false;
                mDirty = true;
            }
            ImGui::EndMenu();
        }

        if (topLevel)
        {
            if (ImGui::MenuItem("Shared with Team", nullptr, group.mShared))
            {
                PendingOp op;
                op.mType = PendingOp::SetShared;
                op.mGroupId = group.mId;
                op.mFlag = !group.mShared;
                mPending.push_back(op);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Shared groups are saved to EditorData/Favorites.json, which can be committed.\nPersonal groups stay in Saves/Favorites.user.json.");
        }

        ImGui::Separator();
        if (ImGui::MenuItem("Delete Group"))
        {
            PendingOp op;
            op.mType = PendingOp::RemoveGroup;
            op.mGroupId = group.mId;
            op.mDestGroupId = sParentGroupId;
            mPending.push_back(op);
        }
        ImGui::EndPopup();
    }

    if (open)
    {
        const int32_t savedParent = sParentGroupId;
        sParentGroupId = group.mId;
        for (FavoriteGroup& child : group.mGroups)
            DrawGroup(child, false);
        sParentGroupId = savedParent;

        for (int32_t i = 0; i < (int32_t)group.mItems.size(); ++i)
            DrawItem(group, i);

        if (group.mItems.empty() && group.mGroups.empty())
            ImGui::TextDisabled("Drag nodes, assets or folders here");

        ImGui::TreePop();
    }

    ImGui::PopID();
}

void FavoritesPanel::DrawSceneGroup()
{
    Scene* scene = CurrentScene();
    if (scene == nullptr)
        return;

    // Every node favourite that lives in the open scene, wherever it is filed.
    std::vector<std::pair<FavoriteGroup*, int32_t>> entries;
    std::function<void(std::vector<FavoriteGroup>&)> gather = [&](std::vector<FavoriteGroup>& groups)
    {
        for (FavoriteGroup& group : groups)
        {
            for (int32_t i = 0; i < (int32_t)group.mItems.size(); ++i)
            {
                const FavoriteItem& item = group.mItems[i];
                if (item.mKind == FavoriteKind::Node &&
                    (item.mAssetUuid == scene->GetUuid() || item.mAssetName == scene->GetName()))
                {
                    entries.push_back({ &group, i });
                }
            }
            gather(group.mGroups);
        }
    };
    gather(mGroups);

    if (entries.empty())
        return;

    std::string label = std::string(ICON_SCENE) + "  This Scene (" + scene->GetName() + ")###SceneGroup";
    if (ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
    {
        ImGui::PushID(kSceneGroupId);
        for (const auto& entry : entries)
        {
            ImGui::PushID(entry.first->mId);
            DrawItem(*entry.first, entry.second);
            ImGui::PopID();
        }
        ImGui::PopID();
        ImGui::TreePop();
    }
    ImGui::Separator();
}

void FavoritesPanel::DrawContent()
{
    EnsureLoaded();

    if (mLoadedProject.empty())
    {
        ImGui::TextDisabled("Open a project to use Favorites.");
        return;
    }

    if (ImGui::Button(ICON_MATERIAL_SYMBOLS_FOLDER_SHARP "  New Group"))
    {
        PendingOp op;
        op.mType = PendingOp::AddGroup;
        mPending.push_back(op);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##FavFilter", "Filter", mFilter, sizeof(mFilter));

    ImGui::BeginChild("##FavList", ImVec2(0, 0), false);

    DrawSceneGroup();

    sParentGroupId = -1;
    for (FavoriteGroup& group : mGroups)
        DrawGroup(group, true);

    if (mGroups.empty())
    {
        ImGui::TextDisabled("Nothing pinned yet.");
        ImGui::TextDisabled("Drag a node, an asset or a folder in here,");
        ImGui::TextDisabled("or right-click one and choose Add to Favorites.");
    }

    // The empty space below the list takes drops too, into the first group.
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.y > 8.0f && ImGui::GetDragDropPayload() != nullptr)
    {
        ImGui::InvisibleButton("##FavDropArea", ImVec2(avail.x > 1.0f ? avail.x : 1.0f, avail.y));
        AcceptDrops(-1, -1);
    }

    ImGui::EndChild();

    ApplyPending();
    if (mDirty)
        Save();
}

#endif
