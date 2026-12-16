#if EDITOR

#include "CommandPalette.h"

#include "EditorExtras.h"
#include "EditorState.h"
#include "EditorIcons.h"
#include "EditorUIHookManager.h"
#include "Preferences/JsonSettings.h"
#include "System/System.h"

#include "document.h"

#include "AssetManager.h"
#include "AssetDir.h"
#include "Asset.h"
#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "World.h"
#include "Engine.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>

static CommandPalette sCommandPalette;

CommandPalette* GetCommandPalette()
{
    return &sCommandPalette;
}

static std::string ToLower(const std::string& text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return out;
}

// Subsequence match. Higher is better; -1 means the letters don't appear in order.
// Runs of adjacent letters and letters that start a word count for more, so "savsc"
// finds "Save Scene" ahead of a long name that merely contains those letters.
static int32_t FuzzyScore(const std::string& text, const std::string& needle)
{
    if (needle.empty())
        return 0;

    int32_t score = 0;
    size_t pos = 0;
    int32_t lastMatch = -2;

    for (char c : needle)
    {
        if (c == ' ')
            continue;

        size_t found = text.find(c, pos);
        if (found == std::string::npos)
            return -1;

        score += 10;
        if ((int32_t)found == lastMatch + 1)
            score += 15;
        if (found == 0 || !std::isalnum((unsigned char)text[found - 1]))
            score += 20;
        score -= (int32_t)(found - pos);

        lastMatch = (int32_t)found;
        pos = found + 1;
    }

    // The query as one unbroken run beats scattered letters, most of all at the start of a word.
    size_t whole = text.find(needle);
    if (whole != std::string::npos)
    {
        score += 50;
        if (whole == 0 || !std::isalnum((unsigned char)text[whole - 1]))
            score += 30;
    }

    return score - (int32_t)text.size() / 4;
}

void CommandPalette::AddCommand(const std::string& label, const std::string& category,
                                std::function<void()> run, const std::string& shortcut)
{
    Entry entry;
    entry.mKind = EntryKind::Command;
    entry.mLabel = label;
    entry.mLower = ToLower(label + " " + category);
    entry.mCategory = category;
    entry.mDetail = shortcut;
    entry.mRun = run;
    mCommands.push_back(entry);
}

std::string CommandPalette::KeyOf(const Entry& entry)
{
    const char* kind = entry.mKind == EntryKind::Asset ? "a:" : (entry.mKind == EntryKind::Node ? "n:" : "c:");
    return std::string(kind) + entry.mLabel;
}

static std::string RecentPath()
{
    return JsonSettings::GetPreferencesDirectory() + "/CommandPaletteRecent.json";
}

void CommandPalette::LoadRecent()
{
    mRecentLoaded = true;
    mRecent.clear();

    rapidjson::Document doc;
    if (!SYS_DoesFileExist(RecentPath().c_str(), false) || !JsonSettings::LoadFromFile(RecentPath(), doc) ||
        !doc.IsObject() || !doc.HasMember("recent") || !doc["recent"].IsArray())
    {
        return;
    }

    for (rapidjson::SizeType i = 0; i < doc["recent"].Size(); ++i)
    {
        if (doc["recent"][i].IsString())
            mRecent.push_back(doc["recent"][i].GetString());
    }
}

void CommandPalette::SaveRecent()
{
    rapidjson::Document doc;
    doc.SetObject();
    rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();
    rapidjson::Value list(rapidjson::kArrayType);
    for (const std::string& key : mRecent)
        list.PushBack(rapidjson::Value(key.c_str(), alloc), alloc);
    doc.AddMember("recent", list, alloc);
    JsonSettings::SaveToFile(RecentPath(), doc);
}

void CommandPalette::Remember(const Entry& entry)
{
    // Nodes belong to one scene, so they aren't worth remembering across sessions.
    if (entry.mKind == EntryKind::Node)
        return;

    const std::string key = KeyOf(entry);
    mRecent.erase(std::remove(mRecent.begin(), mRecent.end(), key), mRecent.end());
    mRecent.insert(mRecent.begin(), key);
    if (mRecent.size() > 12)
        mRecent.resize(12);
    SaveRecent();
}

void CommandPalette::Open()
{
    if (!mRecentLoaded)
        LoadRecent();

    mOpen = true;
    mJustOpened = true;
    mQuery[0] = '\0';
    mLastQuery = "\x01";
    mSelected = 0;
    Gather();
}

void CommandPalette::AddTransient(const std::string& label, const std::string& category, std::function<void()> run)
{
    Entry entry;
    entry.mKind = EntryKind::Command;
    entry.mLabel = label;
    entry.mLower = ToLower(label + " " + category);
    entry.mCategory = category;
    entry.mRun = run;
    mEntries.push_back(entry);
}

void CommandPalette::Close()
{
    mOpen = false;
    mEntries.clear();
    mResults.clear();
}

void CommandPalette::Gather()
{
    mEntries = mCommands;

    if (mProvider)
        mProvider(this);

    // Menu items that addons registered.
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr)
    {
        static const char* kMenus[] = { "File", "Edit", "View", "World", "Tools", "Help" };
        for (const char* menu : kMenus)
        {
            for (const RegisteredMenuItem& item : hookMgr->GetMenuItems(menu))
            {
                if (item.mIsSeparator || item.mCallback == nullptr)
                    continue;

                Entry entry;
                entry.mKind = EntryKind::Command;
                entry.mLabel = item.mItemPath;
                entry.mCategory = std::string(menu) + " (addon)";
                entry.mLower = ToLower(entry.mLabel + " " + menu);
                entry.mDetail = item.mShortcut;
                MenuCallback callback = item.mCallback;
                void* userData = item.mUserData;
                entry.mRun = [callback, userData]() { callback(userData); };
                mEntries.push_back(entry);
            }
        }
    }

    for (const auto& pair : AssetManager::Get()->GetAssetMap())
    {
        AssetStub* stub = pair.second;
        if (stub == nullptr)
            continue;

        Entry entry;
        entry.mKind = EntryKind::Asset;
        entry.mLabel = stub->mName;
        entry.mLower = ToLower(stub->mName);
        entry.mCategory = (stub->mType == Scene::GetStaticType()) ? "Scene" : "Asset";
        entry.mDetail = stub->mDirectory ? stub->mDirectory->mPath : "";
        const uint64_t uuid = stub->mUuid;
        const std::string name = stub->mName;
        entry.mRun = [uuid, name]()
        {
            AssetManager* am = AssetManager::Get();
            AssetStub* target = uuid != 0 ? am->GetAssetStubByUuid(uuid) : nullptr;
            if (target == nullptr)
                target = am->GetAssetStub(name);
            if (target == nullptr)
                return;

            if (target->mType == Scene::GetStaticType())
            {
                if (target->mAsset == nullptr)
                    am->LoadAsset(*target);
                Scene* scene = target->mAsset ? target->mAsset->As<Scene>() : nullptr;
                if (scene != nullptr)
                    GetEditorState()->OpenEditScene(scene);
            }
            else
            {
                GetEditorState()->SetSelectedAssetStub(target);
                GetEditorState()->BrowseToAsset(target->mName);
            }
        };
        mEntries.push_back(entry);
    }

    World* world = GetWorld(0);
    Node* root = world ? world->GetRootNode() : nullptr;
    if (root != nullptr)
    {
        root->Traverse([&](Node* node)
        {
            Entry entry;
            entry.mKind = EntryKind::Node;
            entry.mLabel = node->GetName();
            entry.mLower = ToLower(node->GetName());
            entry.mCategory = "Node";
            entry.mDetail = node->GetParent() ? node->GetParent()->GetName() : "";
            WeakPtr<Node> weak = ResolveWeakPtr<Node>(node);
            entry.mRun = [weak]()
            {
                Node* target = weak.Get();
                if (target != nullptr)
                {
                    GetEditorState()->SetSelectedNode(target);
                    EditorExtras::RequestFocusSelection();
                }
            };
            mEntries.push_back(entry);
            return true;
        });
    }
}

void CommandPalette::Refilter()
{
    mResults.clear();

    std::string query = ToLower(mQuery);
    bool onlyCommands = false, onlyAssets = false, onlyNodes = false;
    if (!query.empty())
    {
        onlyCommands = (query[0] == '>');
        onlyAssets = (query[0] == '#');
        onlyNodes = (query[0] == '@');
        if (onlyCommands || onlyAssets || onlyNodes)
            query.erase(0, 1);
    }
    while (!query.empty() && query[0] == ' ')
        query.erase(0, 1);

    // With nothing typed, list the commands: there can be thousands of assets.
    const bool commandsByDefault = query.empty() && !onlyAssets && !onlyNodes;

    std::vector<std::pair<int32_t, int32_t>> scored;
    for (int32_t i = 0; i < (int32_t)mEntries.size(); ++i)
    {
        const Entry& entry = mEntries[i];
        if ((onlyCommands || commandsByDefault) && entry.mKind != EntryKind::Command) continue;
        if (onlyAssets && entry.mKind != EntryKind::Asset) continue;
        if (onlyNodes && entry.mKind != EntryKind::Node) continue;

        int32_t score = FuzzyScore(entry.mLower, query);
        if (score < 0)
            continue;

        // Commands first on a tie: they are what a short query usually means.
        if (entry.mKind == EntryKind::Command)
            score += 5;
        scored.push_back({ score, i });
    }

    std::stable_sort(scored.begin(), scored.end(),
        [](const std::pair<int32_t, int32_t>& a, const std::pair<int32_t, int32_t>& b) { return a.first > b.first; });

    for (Entry& entry : mEntries)
        entry.mRecent = false;

    // Nothing typed: what was used last comes first, then the rest of the commands.
    if (commandsByDefault)
    {
        for (const std::string& key : mRecent)
        {
            for (int32_t i = 0; i < (int32_t)mEntries.size(); ++i)
            {
                if (KeyOf(mEntries[i]) == key)
                {
                    mEntries[i].mRecent = true;
                    mResults.push_back(i);
                    break;
                }
            }
        }
    }

    const size_t kMaxResults = 80;
    for (size_t i = 0; i < scored.size() && mResults.size() < kMaxResults; ++i)
    {
        if (!mEntries[scored[i].second].mRecent)
            mResults.push_back(scored[i].second);
    }

    mSelected = 0;
    mScrollToSelected = true;
}

void CommandPalette::Draw()
{
    if (!mOpen)
        return;

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(720.0f * ImGui::GetFontSize() / 15.0f, viewport->Size.x * 0.7f);
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + (viewport->Size.x - width) * 0.5f,
                                   viewport->Pos.y + viewport->Size.y * 0.16f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    if (mJustOpened)
        ImGui::SetNextWindowFocus();

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar;

    std::function<void()> run;
    bool close = false;

    if (ImGui::Begin("##CommandPalette", nullptr, flags))
    {
        if (mJustOpened)
            ImGui::SetKeyboardFocusHere();

        ImGui::SetNextItemWidth(-1.0f);
        const bool enter = ImGui::InputTextWithHint("##PaletteQuery",
            "Search commands, assets and nodes    > commands    # assets    @ nodes",
            mQuery, sizeof(mQuery), ImGuiInputTextFlags_EnterReturnsTrue);

        if (mLastQuery != mQuery)
        {
            mLastQuery = mQuery;
            Refilter();
        }

        const int32_t count = (int32_t)mResults.size();
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && count > 0)
        {
            mSelected = (mSelected + 1) % count;
            mScrollToSelected = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && count > 0)
        {
            mSelected = (mSelected + count - 1) % count;
            mScrollToSelected = true;
        }

        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        const int32_t visibleRows = std::max(1, std::min(count, 14));
        ImGui::BeginChild("##PaletteList", ImVec2(0.0f, rowHeight * visibleRows + ImGui::GetStyle().ItemSpacing.y), false);

        if (count == 0)
            ImGui::TextDisabled("Nothing matches.");

        for (int32_t row = 0; row < count; ++row)
        {
            const Entry& entry = mEntries[mResults[row]];
            ImGui::PushID(row);

            const char* icon = entry.mKind == EntryKind::Asset ? ICON_ASSETS
                : (entry.mKind == EntryKind::Node ? ICON_HIERARCHY : ICON_IX_CODE);
            std::string label = std::string(icon) + "  " + entry.mLabel;

            if (ImGui::Selectable(label.c_str(), row == mSelected, ImGuiSelectableFlags_SpanAllColumns))
            {
                run = entry.mRun;
                Remember(entry);
                close = true;
            }
            if (row == mSelected && mScrollToSelected)
            {
                ImGui::SetScrollHereY(0.5f);
                mScrollToSelected = false;
            }

            std::string right = entry.mRecent ? ("recent    " + entry.mCategory) : entry.mCategory;
            if (!entry.mDetail.empty())
                right = entry.mDetail + "    " + right;
            const float rightWidth = ImGui::CalcTextSize(right.c_str()).x;
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - rightWidth - ImGui::GetStyle().ItemSpacing.x);
            ImGui::TextDisabled("%s", right.c_str());

            ImGui::PopID();
        }
        ImGui::EndChild();

        if (enter && count > 0)
        {
            run = mEntries[mResults[mSelected]].mRun;
            Remember(mEntries[mResults[mSelected]]);
            close = true;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            close = true;
        if (!mJustOpened && !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            close = true;

        mJustOpened = false;
    }
    ImGui::End();

    if (close)
        Close();
    if (run)
        run();
}

#endif
