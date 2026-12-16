#if EDITOR

#include "StorageView.h"
#include "AssetDatabase.h"
#include "ReferencesPanel.h"

#include "EditorState.h"
#include "EditorIcons.h"
#include "Preferences/JsonSettings.h"

#include "document.h"

#include "AssetManager.h"
#include "Asset.h"
#include "Assets/Texture.h"
#include "Assets/StaticMesh.h"
#include "Assets/SoundWave.h"
#include "Engine.h"
#include "Log.h"
#include "Stream.h"
#include "Utilities.h"
#include "System/System.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>

static StorageView sStorageView;

StorageView* GetStorageView()
{
    return &sStorageView;
}

static ImU32 TypeColor(TypeId type, float brightness = 1.0f)
{
    glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(type);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r * brightness, c.g * brightness, c.b * brightness, 1.0f));
}

static std::string Lower(const std::string& text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return out;
}

// ---------------------------------------------------------------------------
// Cooked sizes
// ---------------------------------------------------------------------------

static void GatherCookedFiles(const std::string& dirPath, std::unordered_map<std::string, uint64_t>& out, int32_t depth)
{
    if (depth > 12)
        return;

    std::vector<std::string> subDirs;
    std::vector<std::string> files;

    DirEntry entry;
    SYS_OpenDirectory(dirPath, entry);
    while (entry.mValid)
    {
        if (strcmp(entry.mFilename, ".") != 0 && strcmp(entry.mFilename, "..") != 0)
        {
            std::string name = entry.mFilename;
            if (entry.mDirectory)
                subDirs.push_back(dirPath + name + "/");
            else if (name.size() > 4 && name.compare(name.size() - 4, 4, ".oct") == 0)
                files.push_back(name);
        }
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);

    for (const std::string& name : files)
    {
        FILE* file = fopen((dirPath + name).c_str(), "rb");
        if (file != nullptr)
        {
            fseek(file, 0, SEEK_END);
            out[name.substr(0, name.size() - 4)] = (uint64_t)ftell(file);
            fclose(file);
        }
    }

    for (const std::string& sub : subDirs)
        GatherCookedFiles(sub, out, depth + 1);
}

void StorageView::RefreshCookedTargets()
{
    mCookedTargetsLoaded = true;
    mCookedTargets.clear();

    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir.empty())
        return;

    DirEntry entry;
    SYS_OpenDirectory(projDir + "Packaged/", entry);
    while (entry.mValid)
    {
        if (entry.mDirectory && strcmp(entry.mFilename, ".") != 0 && strcmp(entry.mFilename, "..") != 0)
            mCookedTargets.push_back(entry.mFilename);
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);

    // Builds that left a size manifest, whether or not their loose files survived.
    DirEntry manifest;
    SYS_OpenDirectory(projDir + "Saves/BuildSizes/", manifest);
    while (manifest.mValid)
    {
        std::string file = manifest.mFilename;
        const std::string ext = ".json";
        if (!manifest.mDirectory && file.size() > ext.size() && file.compare(file.size() - ext.size(), ext.size(), ext) == 0)
        {
            const std::string name = file.substr(0, file.size() - ext.size());
            if (std::find(mCookedTargets.begin(), mCookedTargets.end(), name) == mCookedTargets.end())
                mCookedTargets.push_back(name);
        }
        SYS_IterateDirectory(manifest);
    }
    SYS_CloseDirectory(manifest);
}

void StorageView::LoadCookedSizes(const std::string& target)
{
    mCookedTarget = target;
    mCookedSizes.clear();
    if (!target.empty())
    {
        // The packager's manifest is exact and covers embedded and packed builds.
        // Without one (a build made before manifests existed), fall back to the loose files.
        const std::string manifestPath = GetEngineState()->mProjectDirectory + "Saves/BuildSizes/" + target + ".json";
        rapidjson::Document doc;
        if (SYS_DoesFileExist(manifestPath.c_str(), false) && JsonSettings::LoadFromFile(manifestPath, doc) &&
            doc.IsObject() && doc.HasMember("assets") && doc["assets"].IsObject())
        {
            for (auto it = doc["assets"].MemberBegin(); it != doc["assets"].MemberEnd(); ++it)
            {
                if (it->value.IsUint64())
                    mCookedSizes[it->name.GetString()] = it->value.GetUint64();
            }
        }
        else
        {
            GatherCookedFiles(GetEngineState()->mProjectDirectory + "Packaged/" + target + "/", mCookedSizes, 0);
        }
    }
    mRowsDirty = true;
}

uint64_t StorageView::SizeOf(const AssetRecord& record) const
{
    if (mCookedTarget.empty())
        return record.mFileSize;

    auto it = mCookedSizes.find(record.mName);
    return it != mCookedSizes.end() ? it->second : 0;
}

// ---------------------------------------------------------------------------
// Rows
// ---------------------------------------------------------------------------

void StorageView::RebuildRows()
{
    AssetDatabase* db = AssetDatabase::Get();
    const std::vector<AssetRecord>& records = db->GetRecords();

    mRows.clear();
    mTotal = 0;
    mRowsDirty = false;
    mRowsGeneration = db->GetGeneration();

    const std::string needle = Lower(mFilter);
    const uint64_t minBytes = (uint64_t)(mMinSizeKb * 1024.0f);

    for (int32_t i = 0; i < (int32_t)records.size(); ++i)
    {
        const AssetRecord& record = records[i];

        if (record.mEngine ? !mShowEngine : (record.mAddon ? !mShowAddons : !mShowProject))
            continue;
        if (mTypeFilter != INVALID_TYPE_ID && record.mType != mTypeFilter)
            continue;
        if (mOnlyUnused && !db->IsUnreferenced(record))
            continue;
        if (!needle.empty() && Lower(record.mName).find(needle) == std::string::npos &&
            Lower(record.mDir).find(needle) == std::string::npos)
            continue;

        const uint64_t size = SizeOf(record);
        if (size < minBytes)
            continue;
        // A cooked view only lists what the build actually contains.
        if (!mCookedTarget.empty() && size == 0)
            continue;

        Row row;
        row.mRecord = i;
        row.mSize = size;
        mRows.push_back(row);
        mTotal += size;
    }

    const int32_t column = mSortColumn;
    const bool descending = mSortDescending;
    std::sort(mRows.begin(), mRows.end(), [&](const Row& a, const Row& b)
    {
        const AssetRecord& ra = records[a.mRecord];
        const AssetRecord& rb = records[b.mRecord];
        int32_t cmp = 0;
        switch (column)
        {
        case 0: cmp = ra.mName.compare(rb.mName); break;
        case 1: cmp = ra.mTypeName.compare(rb.mTypeName); break;
        case 3: cmp = (int32_t)ra.mUsedBy.size() - (int32_t)rb.mUsedBy.size(); break;
        case 4: cmp = ra.mDir.compare(rb.mDir); break;
        default: cmp = (a.mSize < b.mSize) ? -1 : (a.mSize > b.mSize ? 1 : 0); break;
        }
        if (cmp == 0)
            cmp = ra.mName.compare(rb.mName);
        return descending ? (cmp > 0) : (cmp < 0);
    });
}

void StorageView::ExportCsv()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir.empty())
        return;

    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();

    std::string csv = "Name,Type,Bytes,UsedBy,Folder,Path\n";
    for (const Row& row : mRows)
    {
        const AssetRecord& record = records[row.mRecord];
        csv += "\"" + record.mName + "\"," + record.mTypeName + "," + std::to_string(row.mSize) + "," +
            std::to_string(record.mUsedBy.size() + record.mScripts.size()) + ",\"" + record.mDir + "\",\"" + record.mPath + "\"\n";
    }

    std::string dir = projDir + "Saves";
    if (!DoesDirExist(dir.c_str()))
        SYS_CreateDirectory(dir.c_str());

    std::string path = dir + "/StorageReport.csv";
    Stream stream(csv.c_str(), (uint32_t)csv.size());
    if (stream.WriteFile(path.c_str()))
        LogDebug("Storage report written to %s", path.c_str());
    else
        LogWarning("Could not write storage report to %s", path.c_str());
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void StorageView::DrawToolbar()
{
    DrawAssetScanHeader();
    if (AssetDatabase::Get()->IsScanning())
        return;

    ImGui::SameLine();
    if (ImGui::RadioButton("Bars", mLayout == Layout::Bars)) mLayout = Layout::Bars;
    ImGui::SameLine();
    if (ImGui::RadioButton("Grid", mLayout == Layout::Grid)) mLayout = Layout::Grid;

    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    if (!mCookedTargetsLoaded)
        RefreshCookedTargets();
    std::string sizeLabel = mCookedTarget.empty() ? "Source on disk" : ("Built: " + mCookedTarget);
    if (ImGui::BeginCombo("##StorageSize", sizeLabel.c_str()))
    {
        if (ImGui::Selectable("Source on disk", mCookedTarget.empty()))
            LoadCookedSizes("");
        for (const std::string& target : mCookedTargets)
        {
            if (ImGui::Selectable(("Built: " + target).c_str(), mCookedTarget == target))
                LoadCookedSizes(target);
        }
        if (mCookedTargets.empty())
            ImGui::TextDisabled("No packaged builds yet");
        ImGui::Separator();
        if (ImGui::Selectable("Refresh build list"))
            RefreshCookedTargets();
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Source on disk is the size of each asset file in the project.\n"
                          "A built size comes from the size list the packager writes for each target.\n"
                          "Builds made before that list existed are read from their loose files instead.");

    // Types present in the data.
    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();
    std::map<std::string, TypeId> types;
    for (const AssetRecord& record : records)
        types[record.mTypeName] = record.mType;

    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    const char* typeLabel = (mTypeFilter == INVALID_TYPE_ID) ? "All types" : GetAssetTypeName(mTypeFilter);
    if (ImGui::BeginCombo("##StorageType", typeLabel))
    {
        if (ImGui::Selectable("All types", mTypeFilter == INVALID_TYPE_ID))
        {
            mTypeFilter = INVALID_TYPE_ID;
            mRowsDirty = true;
        }
        for (const auto& pair : types)
        {
            if (ImGui::Selectable(pair.first.c_str(), mTypeFilter == pair.second))
            {
                mTypeFilter = pair.second;
                mRowsDirty = true;
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::InputTextWithHint("##StorageFilter", "Filter by name or folder", mFilter, sizeof(mFilter)))
        mRowsDirty = true;

    if (ImGui::Checkbox("Project", &mShowProject)) mRowsDirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Addons", &mShowAddons)) mRowsDirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Engine", &mShowEngine)) mRowsDirty = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Only unused", &mOnlyUnused)) mRowsDirty = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Assets that no other asset or script refers to.");

    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.0f);
    if (ImGui::DragFloat("##StorageMin", &mMinSizeKb, 4.0f, 0.0f, 1048576.0f, "> %.0f KB"))
        mRowsDirty = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Hide assets smaller than this.");

    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragFloat("##StorageBudget", &mBudgetMb, 1.0f, 0.0f, 1048576.0f, mBudgetMb > 0.0f ? "Budget %.0f MB" : "No budget");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A size limit for what is listed, such as a disc or cartridge size.\nThe total turns red when it goes over.");

    if (mLayout == Layout::Grid)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        static const char* kGroupNames[] = { "No grouping", "Group by type", "Group by folder" };
        int32_t group = (int32_t)mGroupBy;
        if (ImGui::Combo("##StorageGroup", &group, kGroupNames, 3))
            mGroupBy = (GroupBy)group;
    }

    ImGui::SameLine();
    if (ImGui::Button("Export CSV"))
        ExportCsv();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Writes the listed rows to Saves/StorageReport.csv in the project.");
}

void StorageView::DrawSummary()
{
    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();

    struct TypeTotal { TypeId mType; std::string mName; uint64_t mBytes = 0; int32_t mCount = 0; };
    std::vector<TypeTotal> totals;
    for (const Row& row : mRows)
    {
        const AssetRecord& record = records[row.mRecord];
        TypeTotal* slot = nullptr;
        for (TypeTotal& t : totals)
        {
            if (t.mType == record.mType)
                slot = &t;
        }
        if (slot == nullptr)
        {
            totals.push_back(TypeTotal());
            slot = &totals.back();
            slot->mType = record.mType;
            slot->mName = record.mTypeName;
        }
        slot->mBytes += row.mSize;
        slot->mCount++;
    }
    std::sort(totals.begin(), totals.end(), [](const TypeTotal& a, const TypeTotal& b) { return a.mBytes > b.mBytes; });

    const uint64_t budget = (uint64_t)(mBudgetMb * 1024.0f * 1024.0f);
    const bool over = budget > 0 && mTotal > budget;

    if (over)
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
    if (budget > 0)
        ImGui::Text("%s of %s in %d assets%s", FormatByteSize(mTotal).c_str(), FormatByteSize(budget).c_str(),
                    (int32_t)mRows.size(), over ? "  (over budget)" : "");
    else
        ImGui::Text("%s in %d assets", FormatByteSize(mTotal).c_str(), (int32_t)mRows.size());
    if (over)
        ImGui::PopStyleColor();

    // One stacked bar: each type's share of the total. With a budget, the bar is
    // the budget and anything past the end is the overrun.
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImGui::GetFrameHeight() * 0.8f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg));

    const double scaleTotal = (double)std::max<uint64_t>(std::max(mTotal, budget), 1);
    float x = origin.x;
    for (const TypeTotal& t : totals)
    {
        const float w = (float)((double)t.mBytes / scaleTotal) * width;
        draw->AddRectFilled(ImVec2(x, origin.y), ImVec2(x + w, origin.y + height), TypeColor(t.mType, 0.75f));
        if (ImGui::IsMouseHoveringRect(ImVec2(x, origin.y), ImVec2(x + w, origin.y + height)))
            ImGui::SetTooltip("%s\n%s in %d assets (%.1f%%)", t.mName.c_str(), FormatByteSize(t.mBytes).c_str(), t.mCount,
                              mTotal > 0 ? 100.0 * (double)t.mBytes / (double)mTotal : 0.0);
        x += w;
    }
    if (budget > 0 && !over)
    {
        const float mark = origin.x + width;
        draw->AddLine(ImVec2(mark - 1.0f, origin.y), ImVec2(mark - 1.0f, origin.y + height), IM_COL32(255, 255, 255, 160));
    }
    ImGui::Dummy(ImVec2(width, height));

    // Legend: the largest few types.
    for (size_t i = 0; i < totals.size() && i < 6; ++i)
    {
        if (i > 0)
            ImGui::SameLine();
        glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(totals[i].mType);
        ImGui::TextColored(ImVec4(c.r, c.g, c.b, 1.0f), "%s", totals[i].mName.c_str());
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::TextDisabled("%s", FormatByteSize(totals[i].mBytes).c_str());
    }
}

void StorageView::DrawTooltip(const AssetRecord& record, uint64_t size)
{
    ImGui::BeginTooltip();
    ImGui::Text("%s", record.mName.c_str());
    ImGui::TextDisabled("%s", record.mTypeName.c_str());
    ImGui::Text("%s  (%.2f%% of listed)", FormatByteSize(size).c_str(), mTotal > 0 ? 100.0 * (double)size / (double)mTotal : 0.0);
    ImGui::Text("Used by %d, uses %d", (int32_t)(record.mUsedBy.size() + record.mScripts.size()), (int32_t)record.mUses.size());

    // Type-specific details need the asset in memory; don't load it just for a tooltip.
    AssetStub* stub = ResolveRecordStub(record);
    Asset* asset = stub ? stub->mAsset : nullptr;
    if (asset != nullptr)
    {
        if (Texture* texture = asset->As<Texture>())
            ImGui::Text("%u x %u", texture->GetWidth(), texture->GetHeight());
        else if (StaticMesh* mesh = asset->As<StaticMesh>())
            ImGui::Text("%u vertices, %u triangles", mesh->GetNumVertices(), mesh->GetNumFaces());
        else if (SoundWave* wave = asset->As<SoundWave>())
            ImGui::Text("%.1f s, %u Hz, %u ch%s", wave->GetDuration(), wave->GetSampleRate(), wave->GetNumChannels(),
                        wave->IsStreaming() ? ", streaming" : "");
    }
    ImGui::TextDisabled("%s", record.mPath.c_str());
    ImGui::EndTooltip();
}

void StorageView::DrawBars()
{
    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();

    const ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;

    if (!ImGui::BeginTable("##StorageTable", 5, flags))
        return;

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f, 0);
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1.2f, 1);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending, 2.5f, 2);
    ImGui::TableSetupColumn("Used by", ImGuiTableColumnFlags_WidthStretch, 0.7f, 3);
    ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch, 2.5f, 4);
    ImGui::TableHeadersRow();

    if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs())
    {
        if (specs->SpecsDirty && specs->SpecsCount > 0)
        {
            mSortColumn = (int32_t)specs->Specs[0].ColumnUserID;
            mSortDescending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            specs->SpecsDirty = false;
            RebuildRows();
        }
    }

    const uint64_t largest = mRows.empty() ? 1 : std::max<uint64_t>(1,
        std::max_element(mRows.begin(), mRows.end(), [](const Row& a, const Row& b) { return a.mSize < b.mSize; })->mSize);

    AssetStub* selected = GetEditorState()->GetSelectedAssetStub();

    ImGuiListClipper clipper;
    clipper.Begin((int32_t)mRows.size());
    while (clipper.Step())
    {
        for (int32_t i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const Row& row = mRows[i];
            const AssetRecord& record = records[row.mRecord];
            glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(record.mType);

            ImGui::PushID(row.mRecord);
            ImGui::TableNextRow();

            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(c.r, c.g, c.b, 1.0f));
            const bool isSelected = selected != nullptr && selected->mName == record.mName;
            if (ImGui::Selectable(record.mName.c_str(), isSelected,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
            {
                ActivateAssetRecord(record, ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
            }
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                DrawTooltip(record, row.mSize);
            if (ImGui::BeginPopupContextItem("##StorageRowCtx"))
            {
                DrawAssetRecordContextMenu(record);
                ImGui::EndPopup();
            }

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(record.mTypeName.c_str());

            ImGui::TableNextColumn();
            {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float avail = ImGui::GetContentRegionAvail().x;
                const float barWidth = avail * (float)((double)row.mSize / (double)largest);
                const float h = ImGui::GetTextLineHeight();
                ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + barWidth, pos.y + h), TypeColor(record.mType, 0.45f));
                ImGui::Text(" %s  %.1f%%", FormatByteSize(row.mSize).c_str(),
                            mTotal > 0 ? 100.0 * (double)row.mSize / (double)mTotal : 0.0);
            }

            ImGui::TableNextColumn();
            const int32_t users = (int32_t)(record.mUsedBy.size() + record.mScripts.size());
            if (users == 0 && AssetDatabase::Get()->IsUnreferenced(record))
                ImGui::TextDisabled("unused");
            else
                ImGui::Text("%d", users);

            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", record.mDir.c_str());

            ImGui::PopID();
        }
    }

    ImGui::EndTable();
}

// ---------------------------------------------------------------------------
// Treemap
// ---------------------------------------------------------------------------

struct MapRect
{
    float x, y, w, h;
};

// Squarified treemap: lays `sizes` (largest first) into `area`, keeping each
// rectangle as close to square as the row it shares allows.
static void Squarify(const std::vector<double>& sizes, MapRect area, std::vector<MapRect>& out)
{
    out.clear();
    out.resize(sizes.size(), MapRect{ 0, 0, 0, 0 });

    double total = 0.0;
    for (double s : sizes)
        total += s;
    if (total <= 0.0 || area.w <= 0.0f || area.h <= 0.0f)
        return;

    const double scale = (double)area.w * (double)area.h / total;

    size_t start = 0;
    while (start < sizes.size())
    {
        const double side = std::min(area.w, area.h);
        if (side <= 0.0)
            break;

        // Grow the row while its worst aspect ratio keeps improving.
        size_t end = start;
        double rowSum = 0.0;
        double worst = 1e30;
        while (end < sizes.size())
        {
            const double candidate = rowSum + sizes[end] * scale;
            const double biggest = sizes[start] * scale;
            const double smallest = sizes[end] * scale;
            const double s2 = side * side;
            const double ratio = std::max((s2 * biggest) / (candidate * candidate),
                                          (candidate * candidate) / (s2 * std::max(smallest, 1e-9)));
            if (end > start && ratio > worst)
                break;
            worst = ratio;
            rowSum = candidate;
            ++end;
        }

        const float thickness = (float)(rowSum / side);
        float offset = 0.0f;
        for (size_t i = start; i < end; ++i)
        {
            const float length = (float)(sizes[i] * scale / std::max(thickness, 1e-6f));
            if (area.w >= area.h)
                out[i] = MapRect{ area.x, area.y + offset, thickness, length };
            else
                out[i] = MapRect{ area.x + offset, area.y, length, thickness };
            offset += length;
        }

        if (area.w >= area.h)
        {
            area.x += thickness;
            area.w -= thickness;
        }
        else
        {
            area.y += thickness;
            area.h -= thickness;
        }
        start = end;
    }
}

void StorageView::DrawGrid()
{
    const std::vector<AssetRecord>& records = AssetDatabase::Get()->GetRecords();

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 40.0f || avail.y < 40.0f || mRows.empty())
    {
        if (mRows.empty())
            ImGui::TextDisabled("Nothing to show with these filters.");
        return;
    }

    ImGui::InvisibleButton("##StorageMap", avail);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, ImVec2(origin.x + avail.x, origin.y + avail.y), true);

    // Group the rows, largest group first; rows inside a group stay largest first.
    struct Group { std::string mName; uint64_t mBytes = 0; std::vector<int32_t> mRowIndices; };
    std::vector<Group> groups;
    std::vector<int32_t> bySize(mRows.size());
    for (int32_t i = 0; i < (int32_t)mRows.size(); ++i)
        bySize[i] = i;
    std::sort(bySize.begin(), bySize.end(), [&](int32_t a, int32_t b) { return mRows[a].mSize > mRows[b].mSize; });

    for (int32_t rowIndex : bySize)
    {
        const AssetRecord& record = records[mRows[rowIndex].mRecord];
        std::string key;
        if (mGroupBy == GroupBy::Type)
            key = record.mTypeName;
        else if (mGroupBy == GroupBy::Folder)
            key = record.mDir;

        Group* group = nullptr;
        for (Group& g : groups)
        {
            if (g.mName == key)
                group = &g;
        }
        if (group == nullptr)
        {
            groups.push_back(Group());
            group = &groups.back();
            group->mName = key;
        }
        group->mBytes += mRows[rowIndex].mSize;
        group->mRowIndices.push_back(rowIndex);
    }
    std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.mBytes > b.mBytes; });

    std::vector<double> groupSizes;
    for (const Group& g : groups)
        groupSizes.push_back((double)std::max<uint64_t>(g.mBytes, 1));

    std::vector<MapRect> groupRects;
    Squarify(groupSizes, MapRect{ origin.x, origin.y, avail.x, avail.y }, groupRects);

    const float labelHeight = ImGui::GetTextLineHeight();
    const ImU32 borderColor = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 textColor = IM_COL32(255, 255, 255, 230);
    AssetStub* selected = GetEditorState()->GetSelectedAssetStub();

    int32_t hoveredRow = -1;
    std::vector<double> itemSizes;
    std::vector<MapRect> itemRects;

    for (size_t g = 0; g < groups.size(); ++g)
    {
        MapRect area = groupRects[g];
        const bool header = mGroupBy != GroupBy::None && area.h > labelHeight * 2.5f && area.w > 60.0f;
        if (header)
        {
            draw->AddRectFilled(ImVec2(area.x, area.y), ImVec2(area.x + area.w, area.y + labelHeight + 2.0f),
                                ImGui::GetColorU32(ImGuiCol_TitleBg));
            draw->PushClipRect(ImVec2(area.x, area.y), ImVec2(area.x + area.w, area.y + labelHeight + 2.0f), true);
            std::string title = groups[g].mName + "  " + FormatByteSize(groups[g].mBytes);
            draw->AddText(ImVec2(area.x + 4.0f, area.y + 1.0f), textColor, title.c_str());
            draw->PopClipRect();
            area.y += labelHeight + 2.0f;
            area.h -= labelHeight + 2.0f;
        }

        itemSizes.clear();
        for (int32_t rowIndex : groups[g].mRowIndices)
            itemSizes.push_back((double)std::max<uint64_t>(mRows[rowIndex].mSize, 1));
        Squarify(itemSizes, area, itemRects);

        for (size_t i = 0; i < itemRects.size(); ++i)
        {
            const MapRect& r = itemRects[i];
            if (r.w < 1.0f || r.h < 1.0f)
                continue;

            const int32_t rowIndex = groups[g].mRowIndices[i];
            const AssetRecord& record = records[mRows[rowIndex].mRecord];
            const ImVec2 min(r.x, r.y);
            const ImVec2 max(r.x + r.w, r.y + r.h);
            const bool isHovered = hovered && mouse.x >= min.x && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y;
            const bool isSelected = selected != nullptr && selected->mName == record.mName;

            draw->AddRectFilled(min, max, TypeColor(record.mType, isHovered ? 0.8f : 0.55f));
            draw->AddRect(min, max, isSelected ? IM_COL32(255, 255, 255, 255) : borderColor, 0.0f, 0, isSelected ? 2.0f : 1.0f);

            if (r.w > 50.0f && r.h > labelHeight + 4.0f)
            {
                draw->PushClipRect(ImVec2(min.x + 2.0f, min.y), ImVec2(max.x - 2.0f, max.y), true);
                draw->AddText(ImVec2(min.x + 4.0f, min.y + 2.0f), textColor, record.mName.c_str());
                if (r.h > labelHeight * 2.0f + 6.0f)
                    draw->AddText(ImVec2(min.x + 4.0f, min.y + 2.0f + labelHeight), IM_COL32(255, 255, 255, 170),
                                  FormatByteSize(mRows[rowIndex].mSize).c_str());
                draw->PopClipRect();
            }

            if (isHovered)
                hoveredRow = rowIndex;
        }
    }

    draw->PopClipRect();

    static int32_t sContextRecord = -1;
    if (hoveredRow >= 0)
    {
        const AssetRecord& record = records[mRows[hoveredRow].mRecord];
        DrawTooltip(record, mRows[hoveredRow].mSize);

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            ActivateAssetRecord(record, false);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            ActivateAssetRecord(record, true);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            sContextRecord = mRows[hoveredRow].mRecord;
            ImGui::OpenPopup("##StorageMapCtx");
        }
    }

    if (ImGui::BeginPopup("##StorageMapCtx"))
    {
        if (sContextRecord >= 0 && sContextRecord < (int32_t)records.size())
            DrawAssetRecordContextMenu(records[sContextRecord]);
        ImGui::EndPopup();
    }
}

void StorageView::DrawContent()
{
    AssetDatabase* db = AssetDatabase::Get();
    if (!db->HasData() && !db->IsScanning())
        db->RequestScan();

    DrawToolbar();
    if (!db->HasData() || db->IsScanning())
        return;

    if (mRowsDirty || mRowsGeneration != db->GetGeneration())
        RebuildRows();

    DrawSummary();
    ImGui::Separator();

    if (mLayout == Layout::Bars)
        DrawBars();
    else
        DrawGrid();
}

#endif
