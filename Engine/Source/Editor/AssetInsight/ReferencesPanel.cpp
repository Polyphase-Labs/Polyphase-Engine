#if EDITOR

#include "ReferencesPanel.h"
#include "AssetDatabase.h"
#include "AssetReplace.h"

#include "EditorExtras.h"
#include "EditorState.h"
#include "EditorIcons.h"
#include "Favorites/FavoritesPanel.h"

#include "AssetManager.h"
#include "Asset.h"
#include "Assets/Scene.h"
#include "System/System.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <tuple>

static ReferencesPanel sReferencesPanel;

ReferencesPanel* GetReferencesPanel()
{
    return &sReferencesPanel;
}

AssetStub* ResolveRecordStub(const AssetRecord& record)
{
    AssetManager* am = AssetManager::Get();
    AssetStub* stub = record.mUuid != 0 ? am->GetAssetStubByUuid(record.mUuid) : nullptr;
    if (stub == nullptr)
        stub = am->GetAssetStub(record.mName);
    return stub;
}

void ActivateAssetRecord(const AssetRecord& record, bool reveal)
{
    AssetStub* stub = ResolveRecordStub(record);
    if (stub == nullptr)
        return;

    GetEditorState()->SetSelectedAssetStub(stub);
    if (reveal)
        GetEditorState()->BrowseToAsset(stub->mName);
}

void DrawAssetRecordContextMenu(const AssetRecord& record)
{
    AssetStub* stub = ResolveRecordStub(record);
    const bool valid = (stub != nullptr);

    if (ImGui::MenuItem("Reveal in Asset Browser", nullptr, false, valid))
        GetEditorState()->BrowseToAsset(stub->mName);
    if (ImGui::MenuItem("Reveal in File Explorer", nullptr, false, valid))
        SYS_ExplorerOpenDirectory(stub->mPath.substr(0, stub->mPath.find_last_of("/\\") + 1).c_str());
    if (ImGui::MenuItem("Find References", nullptr, false, valid))
        EditorExtras::ShowReferences(stub);
    if (valid && stub->mType == Scene::GetStaticType() && ImGui::MenuItem("Open Scene"))
    {
        if (stub->mAsset == nullptr)
            AssetManager::Get()->LoadAsset(*stub);
        Scene* scene = stub->mAsset ? stub->mAsset->As<Scene>() : nullptr;
        if (scene != nullptr)
            GetEditorState()->OpenEditScene(scene);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Add to Favorites", nullptr, false, valid))
        GetFavoritesPanel()->AddAsset(stub);
    if (ImGui::MenuItem("Copy Name"))
        ImGui::SetClipboardText(record.mName.c_str());
    if (ImGui::MenuItem("Copy Path"))
        ImGui::SetClipboardText(record.mPath.c_str());
}

void DrawAssetScanHeader()
{
    AssetDatabase* db = AssetDatabase::Get();

    if (db->IsScanning())
    {
        ImGui::ProgressBar(db->GetProgress(), ImVec2(-1.0f, 0.0f), "Scanning asset files...");
        return;
    }

    if (ImGui::Button("Rescan"))
        db->RequestScan();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reads every asset file again. Run it after importing, deleting or saving assets.");
}

static void DrawRecordRow(const AssetRecord& record, int32_t id)
{
    glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(record.mType);

    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(c.r, c.g, c.b, c.a));
    AssetStub* selected = GetEditorState()->GetSelectedAssetStub();
    const bool isSelected = selected != nullptr && selected->mName == record.mName;
    if (ImGui::Selectable(record.mName.c_str(), isSelected, ImGuiSelectableFlags_AllowDoubleClick))
        ActivateAssetRecord(record, ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
    ImGui::PopStyleColor();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s\n%s", record.mPath.c_str(), FormatByteSize(record.mFileSize).c_str());

    if (ImGui::BeginPopupContextItem("##RefRowCtx"))
    {
        DrawAssetRecordContextMenu(record);
        ImGui::EndPopup();
    }

    ImGui::SameLine();
    ImGui::TextDisabled("%s", record.mTypeName.c_str());
    ImGui::PopID();
}

void ReferencesPanel::SetTarget(AssetStub* stub)
{
    if (stub == nullptr)
        return;

    mTargetUuid = stub->mUuid;
    mTargetName = stub->mName;
    mFollowSelection = false;
    mVisible = true;

    AssetDatabase* db = AssetDatabase::Get();
    if (!db->HasData() && !db->IsScanning())
        db->RequestScan();
}

void ReferencesPanel::DrawTargetTab()
{
    AssetDatabase* db = AssetDatabase::Get();

    ImGui::Checkbox("Follow selection", &mFollowSelection);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Show references for whichever asset is selected in the asset browser.");

    if (mFollowSelection)
    {
        AssetStub* selected = GetEditorState()->GetSelectedAssetStub();
        if (selected != nullptr)
        {
            mTargetUuid = selected->mUuid;
            mTargetName = selected->mName;
        }
    }

    if (mTargetName.empty())
    {
        ImGui::TextDisabled("Select an asset, or right-click one and choose Find References.");
        return;
    }

    const int32_t index = db->Find(mTargetUuid, mTargetName);
    if (index < 0)
    {
        ImGui::Text("%s", mTargetName.c_str());
        ImGui::TextDisabled("Not in the last scan. Press Rescan.");
        return;
    }

    const std::vector<AssetRecord>& records = db->GetRecords();
    const AssetRecord& target = records[index];

    ImGui::Text("%s", target.mName.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s    %s", target.mTypeName.c_str(), FormatByteSize(target.mFileSize).c_str());

    ImGui::SameLine();
    if (ImGui::SmallButton("Replace References..."))
    {
        mReplaceOpen = true;
        mReplaceUuid = target.mUuid;
        mReplaceName = target.mName;
        mReplaceFilter[0] = '\0';
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Point everything that uses this asset at a different one of the same type.");
    if (!mLastResult.empty())
        ImGui::TextDisabled("%s", mLastResult.c_str());

    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;

    ImGui::BeginChild("##UsedBy", ImVec2(half, 0.0f), true);
    ImGui::Text("Used by (%d)", (int32_t)(target.mUsedBy.size() + target.mScripts.size()));
    ImGui::Separator();
    for (int32_t user : target.mUsedBy)
        DrawRecordRow(records[user], user);
    for (size_t i = 0; i < target.mScripts.size(); ++i)
    {
        const std::string& script = target.mScripts[i];
        const size_t slash = script.find_last_of("/\\");
        ImGui::PushID((int32_t)(100000 + i));
        ImGui::Selectable((std::string(ICON_IX_CODE) + "  " + script.substr(slash == std::string::npos ? 0 : slash + 1)).c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\nMentions this asset by name.", script.c_str());
        ImGui::PopID();
    }
    if (target.mUsedBy.empty() && target.mScripts.empty())
    {
        if (target.mType == Scene::GetStaticType())
            ImGui::TextDisabled("Nothing refers to this scene.\nScenes are usually opened by name.");
        else
            ImGui::TextDisabled("Nothing on disk refers to this asset.");
    }
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("##Uses", ImVec2(0.0f, 0.0f), true);
    ImGui::Text("Uses (%d)", (int32_t)target.mUses.size());
    ImGui::Separator();
    for (int32_t used : target.mUses)
        DrawRecordRow(records[used], used);
    if (target.mUses.empty())
        ImGui::TextDisabled("Refers to no other asset.");
    ImGui::EndChild();
}

void ReferencesPanel::DrawUnusedTab()
{
    AssetDatabase* db = AssetDatabase::Get();
    const std::vector<AssetRecord>& records = db->GetRecords();

    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##UnusedFilter", "Filter", mUnusedFilter, sizeof(mUnusedFilter));

    std::string needle = mUnusedFilter;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });

    std::vector<int32_t> unused;
    uint64_t total = 0;
    for (int32_t i = 0; i < (int32_t)records.size(); ++i)
    {
        const AssetRecord& record = records[i];
        if (record.mEngine || record.mAddon || !db->IsUnreferenced(record))
            continue;

        if (!needle.empty())
        {
            std::string lower = record.mName;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
            if (lower.find(needle) == std::string::npos)
                continue;
        }
        unused.push_back(i);
        total += record.mFileSize;
    }

    std::sort(unused.begin(), unused.end(), [&](int32_t a, int32_t b) { return records[a].mFileSize > records[b].mFileSize; });

    ImGui::SameLine();
    ImGui::Text("%d assets, %s", (int32_t)unused.size(), FormatByteSize(total).c_str());
    ImGui::TextDisabled("Project assets that no other asset or script refers to. An asset loaded by a name built in code can still be in use.");

    ImGui::BeginChild("##UnusedList", ImVec2(0.0f, 0.0f), false);
    ImGuiListClipper clipper;
    clipper.Begin((int32_t)unused.size());
    while (clipper.Step())
    {
        for (int32_t row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            const AssetRecord& record = records[unused[row]];
            DrawRecordRow(record, unused[row]);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", FormatByteSize(record.mFileSize).c_str());
        }
    }
    ImGui::EndChild();
}

void ReferencesPanel::DrawReplacePopup()
{
    if (!mReplaceOpen)
        return;

    AssetDatabase* db = AssetDatabase::Get();
    const std::vector<AssetRecord>& records = db->GetRecords();
    const int32_t fromIndex = db->Find(mReplaceUuid, mReplaceName);
    if (fromIndex < 0 || db->IsScanning())
    {
        mReplaceOpen = false;
        return;
    }
    const AssetRecord& from = records[fromIndex];

    ImGui::SetNextWindowSize(ImVec2(460.0f, 420.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Replace References", &mReplaceOpen, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::Text("Replace %s with:", from.mName.c_str());
        ImGui::TextDisabled("%d asset(s) use it. Their files are patched, with a copy of each original kept in Saves/AssetReplaceBackup.",
                            (int32_t)from.mUsedBy.size());
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##ReplaceFilter", "Filter", mReplaceFilter, sizeof(mReplaceFilter));

        std::string needle = mReplaceFilter;
        std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });

        int32_t chosen = -1;
        ImGui::BeginChild("##ReplaceList", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing()), true);
        for (int32_t i = 0; i < (int32_t)records.size(); ++i)
        {
            const AssetRecord& candidate = records[i];
            if (i == fromIndex || candidate.mType != from.mType)
                continue;
            if (!needle.empty())
            {
                std::string lower = candidate.mName;
                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
                if (lower.find(needle) == std::string::npos)
                    continue;
            }
            ImGui::PushID(i);
            if (ImGui::Selectable(candidate.mName.c_str()))
                chosen = i;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", candidate.mDir.c_str());
            ImGui::PopID();
        }
        ImGui::EndChild();

        if (ImGui::Button("Cancel"))
            mReplaceOpen = false;

        if (chosen >= 0)
        {
            mLastResult = ReplaceAssetReferences(from, records[chosen]).Summary();
            mReplaceOpen = false;
            db->RequestScan();
        }
    }
    ImGui::End();
}

void ReferencesPanel::DrawDuplicatesTab()
{
    AssetDatabase* db = AssetDatabase::Get();
    const std::vector<AssetRecord>& records = db->GetRecords();

    // Same type, same size, same hash of the content.
    std::map<std::tuple<TypeId, uint64_t, uint64_t>, std::vector<int32_t>> groups;
    for (int32_t i = 0; i < (int32_t)records.size(); ++i)
    {
        const AssetRecord& record = records[i];
        if (record.mEngine || record.mAddon || record.mContentSize == 0)
            continue;
        groups[std::make_tuple(record.mType, record.mContentSize, record.mContentHash)].push_back(i);
    }

    uint64_t wasted = 0;
    int32_t groupCount = 0;
    for (const auto& pair : groups)
    {
        if (pair.second.size() > 1)
        {
            ++groupCount;
            wasted += records[pair.second[0]].mFileSize * (pair.second.size() - 1);
        }
    }

    ImGui::Text("%d set(s) of identical assets, %s that could be saved", groupCount, FormatByteSize(wasted).c_str());
    ImGui::TextDisabled("Project assets whose contents match byte for byte. Keep One points everything at that copy; the others then show up as unused.");
    if (!mLastResult.empty())
        ImGui::TextDisabled("%s", mLastResult.c_str());

    int32_t keep = -1;
    std::vector<int32_t> others;

    ImGui::BeginChild("##DuplicateList", ImVec2(0.0f, 0.0f), false);
    int32_t groupId = 0;
    for (const auto& pair : groups)
    {
        const std::vector<int32_t>& members = pair.second;
        if (members.size() < 2)
            continue;

        ImGui::PushID(groupId++);
        const AssetRecord& first = records[members[0]];
        if (ImGui::TreeNodeEx("##DupGroup", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%d copies of %s, %s each",
                              (int32_t)members.size(), first.mTypeName.c_str(), FormatByteSize(first.mFileSize).c_str()))
        {
            for (int32_t member : members)
            {
                ImGui::PushID(member);
                if (ImGui::SmallButton("Keep One"))
                {
                    keep = member;
                    others = members;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Keep this copy and point every reference to the others at it.");
                ImGui::SameLine();
                DrawRecordRow(records[member], member);
                ImGui::SameLine();
                ImGui::TextDisabled("used by %d", (int32_t)records[member].mUsedBy.size());
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    if (keep >= 0 && !db->IsScanning())
    {
        int32_t files = 0;
        int32_t live = 0;
        int32_t skipped = 0;
        for (int32_t other : others)
        {
            if (other == keep)
                continue;
            AssetReplaceResult result = ReplaceAssetReferences(records[other], records[keep]);
            files += result.mFilesPatched;
            live += result.mLiveEdits;
            skipped += result.mSkippedUnsaved;
        }
        mLastResult = std::to_string(files) + " file(s) updated, " + std::to_string(live) + " change(s) in the open scene, " +
                      std::to_string(skipped) + " skipped for unsaved changes";
        db->RequestScan();
    }
}

void ReferencesPanel::DrawContent()
{
    AssetDatabase* db = AssetDatabase::Get();
    if (!db->HasData() && !db->IsScanning())
        db->RequestScan();

    DrawAssetScanHeader();
    if (!db->HasData())
        return;

    if (ImGui::BeginTabBar("##RefTabs"))
    {
        if (ImGui::BeginTabItem("References"))
        {
            DrawTargetTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Unused Assets"))
        {
            DrawUnusedTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Duplicates"))
        {
            DrawDuplicatesTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    DrawReplacePopup();
}

#endif
