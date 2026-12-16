#if EDITOR

#include "AssetGrid.h"
#include "AssetThumbnails.h"

#include "EditorConstants.h"
#include "EditorExtras.h"
#include "EditorIcons.h"
#include "EditorState.h"
#include "Favorites/FavoritesPanel.h"

#include "AssetManager.h"
#include "AssetDir.h"
#include "Asset.h"
#include "Assets/Scene.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <string>

static AssetGrid sAssetGrid;

AssetGrid* GetAssetGrid()
{
    return &sAssetGrid;
}

static std::string Lower(const std::string& text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return out;
}

// One cell: a selectable square with a picture or icon and the name underneath.
// Returns true when it was double-clicked.
static bool DrawCell(const char* id, const char* name, ImTextureID image, const char* icon, ImVec4 tint,
                     bool selected, float size, float textHeight)
{
    ImGui::PushID(id);
    const bool clicked = ImGui::Selectable("##cell", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(size, size + textHeight));
    const bool doubleClicked = clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    ImGui::PopID();

    const ImVec2 min = ImGui::GetItemRectMin();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float pad = 4.0f;

    if (image != 0)
    {
        draw->AddImage(image, ImVec2(min.x + pad, min.y + pad), ImVec2(min.x + size - pad, min.y + size - pad));
    }
    else
    {
        draw->AddRectFilled(ImVec2(min.x + pad, min.y + pad), ImVec2(min.x + size - pad, min.y + size - pad),
                            ImGui::GetColorU32(ImGuiCol_FrameBg));
        const ImVec2 iconSize = ImGui::CalcTextSize(icon);
        draw->AddText(ImVec2(min.x + (size - iconSize.x) * 0.5f, min.y + (size - iconSize.y) * 0.5f),
                      ImGui::ColorConvertFloat4ToU32(tint), icon);
    }

    // The name, cut off at the cell's edge.
    draw->PushClipRect(ImVec2(min.x + 2.0f, min.y + size), ImVec2(min.x + size - 2.0f, min.y + size + textHeight), true);
    const float nameWidth = ImGui::CalcTextSize(name).x;
    const float x = nameWidth < size - 4.0f ? min.x + (size - nameWidth) * 0.5f : min.x + 2.0f;
    draw->AddText(ImVec2(x, min.y + size), ImGui::ColorConvertFloat4ToU32(tint), name);
    draw->PopClipRect();

    return doubleClicked;
}

void AssetGrid::DrawContent()
{
    EditorState* es = GetEditorState();
    AssetDir* dir = es->GetAssetDirectory();
    if (dir == nullptr)
        dir = AssetManager::Get()->FindProjectDirectory();
    if (dir == nullptr)
    {
        ImGui::TextDisabled("Open a project to browse its assets.");
        return;
    }

    if (ImGui::Button("Up") && dir->mParentDir != nullptr)
        es->SetAssetDirectory(dir->mParentDir, true);
    ImGui::SameLine();
    ImGui::TextUnformatted(dir->mPath.empty() ? dir->mName.c_str() : dir->mPath.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("##GridFilter", "Filter", mFilter, sizeof(mFilter));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("##GridSize", &mCellSize, 56.0f, 176.0f, "Size %.0f");

    const std::string needle = Lower(mFilter);
    const float textHeight = ImGui::GetTextLineHeightWithSpacing();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;

    ImGui::BeginChild("##GridCells", ImVec2(0.0f, 0.0f), false);

    const float avail = ImGui::GetContentRegionAvail().x;
    const int32_t columns = std::max(1, (int32_t)((avail + spacing) / (mCellSize + spacing)));
    int32_t column = 0;

    auto nextCell = [&]()
    {
        if (column > 0)
            ImGui::SameLine();
        column = (column + 1) % columns;
    };

    AssetDir* enter = nullptr;

    for (AssetDir* child : dir->mChildDirs)
    {
        if (!needle.empty() && Lower(child->mName).find(needle) == std::string::npos)
            continue;

        nextCell();
        if (DrawCell(child->mPath.c_str(), child->mName.c_str(), 0, ICON_MATERIAL_SYMBOLS_FOLDER_SHARP,
                     ImGui::GetStyleColorVec4(ImGuiCol_Text), false, mCellSize, textHeight))
        {
            enter = child;
        }
        if (ImGui::BeginDragDropSource())
        {
            static AssetDir* sDragDir = nullptr;
            sDragDir = child;
            ImGui::SetDragDropPayload(DRAGDROP_DIR, &sDragDir, sizeof(AssetDir*));
            ImGui::Text("%s", child->mName.c_str());
            ImGui::EndDragDropSource();
        }
    }

    for (AssetStub* stub : dir->mAssetStubs)
    {
        if (stub == nullptr || (!needle.empty() && Lower(stub->mName).find(needle) == std::string::npos))
            continue;

        nextCell();

        glm::vec4 c = AssetManager::Get()->GetEditorAssetColor(stub->mType);
        const bool selected = es->IsAssetStubSelected(stub);
        const char* icon = stub->mType == Scene::GetStaticType() ? ICON_SCENE : ICON_ASSETS;

        // Only ask for pictures of cells that are on screen.
        ImTextureID image = 0;
        if (ImGui::IsRectVisible(ImVec2(mCellSize, mCellSize + textHeight)))
            image = AssetThumbnails::Get(stub);

        const bool doubleClicked = DrawCell(stub->mName.c_str(), stub->mName.c_str(), image, icon,
                                            ImVec4(c.r, c.g, c.b, 1.0f), selected, mCellSize, textHeight);

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
            es->SetSelectedAssetStub(stub);

        if (doubleClicked)
        {
            if (stub->mType == Scene::GetStaticType())
            {
                if (stub->mAsset == nullptr)
                    AssetManager::Get()->LoadAsset(*stub);
                Scene* scene = stub->mAsset ? stub->mAsset->As<Scene>() : nullptr;
                if (scene != nullptr)
                    es->OpenEditScene(scene);
            }
            else if (stub->mAsset != nullptr)
            {
                es->InspectObject(stub->mAsset);
            }
        }

        if (ImGui::BeginDragDropSource())
        {
            static AssetStub* sDragStub = nullptr;
            sDragStub = stub;
            ImGui::SetDragDropPayload(DRAGDROP_ASSET, &sDragStub, sizeof(AssetStub*));
            ImGui::Text("%s", stub->mName.c_str());
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem(stub->mName.c_str()))
        {
            if (ImGui::MenuItem("Reveal in Asset Browser"))
                es->BrowseToAsset(stub->mName);
            if (ImGui::MenuItem("Find References"))
                EditorExtras::ShowReferences(stub);
            if (ImGui::MenuItem("Add to Favorites"))
                GetFavoritesPanel()->AddAsset(stub);
            if (ImGui::MenuItem("Copy Name"))
                ImGui::SetClipboardText(stub->mName.c_str());
            ImGui::EndPopup();
        }
        else
        {
            EditorExtras::DrawAssetHoverPreview(stub);
        }
    }

    if (dir->mChildDirs.empty() && dir->mAssetStubs.empty())
        ImGui::TextDisabled("This folder is empty.");

    ImGui::EndChild();

    if (enter != nullptr)
        es->SetAssetDirectory(enter, true);
}

#endif
