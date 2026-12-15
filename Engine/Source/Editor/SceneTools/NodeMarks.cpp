#if EDITOR

#include "NodeMarks.h"

#include "EditorState.h"
#include "EditorIcons.h"
#include "Favorites/FavoritesPanel.h"
#include "Preferences/JsonSettings.h"

#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "Engine.h"
#include "Log.h"
#include "Utilities.h"
#include "System/System.h"

#include "document.h"
#include "imgui.h"

#include <algorithm>
#include <cstring>

static NodeMarks sNodeMarks;

NodeMarks* NodeMarks::Get()
{
    return &sNodeMarks;
}

static const glm::vec3 kSwatches[] =
{
    { 0.90f, 0.33f, 0.33f }, { 0.93f, 0.58f, 0.24f }, { 0.90f, 0.82f, 0.30f }, { 0.42f, 0.78f, 0.40f },
    { 0.30f, 0.76f, 0.76f }, { 0.36f, 0.56f, 0.95f }, { 0.64f, 0.45f, 0.92f }, { 0.88f, 0.44f, 0.72f },
};

static std::string FilePath()
{
    return GetEngineState()->mProjectDirectory + "EditorData/SceneMarks.json";
}

static Scene* OpenScene()
{
    EditScene* editScene = GetEditorState()->GetEditScene();
    return editScene ? editScene->mSceneAsset.Get<Scene>() : nullptr;
}

static std::string NodePath(Node* node)
{
    std::string path;
    while (node != nullptr && node->GetParent() != nullptr)
    {
        path = path.empty() ? node->GetName() : (node->GetName() + "/" + path);
        node = node->GetParent();
    }
    return path;
}

static std::string FirstLine(const std::string& text)
{
    size_t end = text.find('\n');
    return end == std::string::npos ? text : text.substr(0, end);
}

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------

void NodeMarks::EnsureLoaded()
{
    if (!mLoaded || mLoadedProject != GetEngineState()->mProjectDirectory)
        Load();
}

void NodeMarks::Load()
{
    mScenes.clear();
    mLoaded = true;
    mDirty = false;
    mLookupDirty = true;
    mLoadedProject = GetEngineState()->mProjectDirectory;

    rapidjson::Document doc;
    if (mLoadedProject.empty() || !SYS_DoesFileExist(FilePath().c_str(), false) ||
        !JsonSettings::LoadFromFile(FilePath(), doc) || !doc.IsObject() ||
        !doc.HasMember("scenes") || !doc["scenes"].IsArray())
    {
        return;
    }

    auto str = [](const rapidjson::Value& v, const char* key) -> std::string
    {
        return (v.HasMember(key) && v[key].IsString()) ? v[key].GetString() : "";
    };
    auto flag = [](const rapidjson::Value& v, const char* key) -> bool
    {
        return v.HasMember(key) && v[key].IsBool() && v[key].GetBool();
    };

    for (rapidjson::SizeType s = 0; s < doc["scenes"].Size(); ++s)
    {
        const rapidjson::Value& sv = doc["scenes"][s];
        if (!sv.IsObject())
            continue;

        SceneMarks scene;
        scene.mSceneUuid = strtoull(str(sv, "scene").c_str(), nullptr, 10);
        scene.mSceneName = str(sv, "name");

        if (sv.HasMember("marks") && sv["marks"].IsArray())
        {
            for (rapidjson::SizeType m = 0; m < sv["marks"].Size(); ++m)
            {
                const rapidjson::Value& mv = sv["marks"][m];
                if (!mv.IsObject())
                    continue;

                NodeMark mark;
                mark.mNodeUuid = strtoull(str(mv, "node").c_str(), nullptr, 10);
                mark.mNodePath = str(mv, "path");
                mark.mLabel = str(mv, "label");
                mark.mNote = str(mv, "note");
                mark.mDone = flag(mv, "done");
                mark.mHeader = flag(mv, "header");
                if (mv.HasMember("color") && mv["color"].IsArray() && mv["color"].Size() >= 3)
                {
                    mark.mHasColor = true;
                    mark.mColor = glm::vec3(mv["color"][0].GetFloat(), mv["color"][1].GetFloat(), mv["color"][2].GetFloat());
                }
                scene.mMarks.push_back(mark);
            }
        }
        mScenes.push_back(scene);
    }
}

void NodeMarks::Prune()
{
    for (SceneMarks& scene : mScenes)
    {
        scene.mMarks.erase(std::remove_if(scene.mMarks.begin(), scene.mMarks.end(),
            [](const NodeMark& mark) { return mark.IsEmpty(); }), scene.mMarks.end());
    }
    mScenes.erase(std::remove_if(mScenes.begin(), mScenes.end(),
        [](const SceneMarks& scene) { return scene.mMarks.empty(); }), mScenes.end());
}

void NodeMarks::Save()
{
    mDirty = false;
    mLookupDirty = true;
    if (mLoadedProject.empty())
        return;

    Prune();

    // No file for a project that has never used marks.
    if (mScenes.empty() && !SYS_DoesFileExist(FilePath().c_str(), false))
        return;

    rapidjson::Document doc;
    doc.SetObject();
    rapidjson::Document::AllocatorType& alloc = doc.GetAllocator();
    doc.AddMember("version", 1, alloc);

    rapidjson::Value scenes(rapidjson::kArrayType);
    for (const SceneMarks& scene : mScenes)
    {
        rapidjson::Value sv(rapidjson::kObjectType);
        sv.AddMember("scene", rapidjson::Value(std::to_string(scene.mSceneUuid).c_str(), alloc), alloc);
        sv.AddMember("name", rapidjson::Value(scene.mSceneName.c_str(), alloc), alloc);

        rapidjson::Value marks(rapidjson::kArrayType);
        for (const NodeMark& mark : scene.mMarks)
        {
            rapidjson::Value mv(rapidjson::kObjectType);
            mv.AddMember("node", rapidjson::Value(std::to_string(mark.mNodeUuid).c_str(), alloc), alloc);
            mv.AddMember("path", rapidjson::Value(mark.mNodePath.c_str(), alloc), alloc);
            mv.AddMember("label", rapidjson::Value(mark.mLabel.c_str(), alloc), alloc);
            if (mark.mHasColor)
            {
                rapidjson::Value color(rapidjson::kArrayType);
                color.PushBack(mark.mColor.r, alloc).PushBack(mark.mColor.g, alloc).PushBack(mark.mColor.b, alloc);
                mv.AddMember("color", color, alloc);
            }
            if (mark.mHeader)
                mv.AddMember("header", true, alloc);
            if (!mark.mNote.empty())
            {
                mv.AddMember("note", rapidjson::Value(mark.mNote.c_str(), alloc), alloc);
                mv.AddMember("done", mark.mDone, alloc);
            }
            marks.PushBack(mv, alloc);
        }
        sv.AddMember("marks", marks, alloc);
        scenes.PushBack(sv, alloc);
    }
    doc.AddMember("scenes", scenes, alloc);

    std::string dir = mLoadedProject + "EditorData";
    if (!DoesDirExist(dir.c_str()))
        SYS_CreateDirectory(dir.c_str());

    if (!JsonSettings::SaveToFile(FilePath(), doc))
        LogWarning("Scene marks: could not write '%s'", FilePath().c_str());
}

// ---------------------------------------------------------------------------
// Lookup
// ---------------------------------------------------------------------------

SceneMarks* NodeMarks::CurrentScene(bool create)
{
    EnsureLoaded();

    Scene* scene = OpenScene();
    if (scene == nullptr)
        return nullptr;

    for (SceneMarks& marks : mScenes)
    {
        if (marks.mSceneUuid == scene->GetUuid() || (marks.mSceneUuid == 0 && marks.mSceneName == scene->GetName()))
            return &marks;
    }

    if (!create)
        return nullptr;

    SceneMarks marks;
    marks.mSceneUuid = scene->GetUuid();
    marks.mSceneName = scene->GetName();
    mScenes.push_back(marks);
    mLookupDirty = true;
    return &mScenes.back();
}

void NodeMarks::RebuildLookup()
{
    mLookup.clear();
    mLookupDirty = false;

    Scene* scene = OpenScene();
    mLookupScene = scene ? scene->GetUuid() : 0;

    SceneMarks* marks = CurrentScene(false);
    if (marks == nullptr)
        return;

    for (int32_t i = 0; i < (int32_t)marks->mMarks.size(); ++i)
    {
        if (marks->mMarks[i].mNodeUuid != 0)
            mLookup[marks->mMarks[i].mNodeUuid] = i;
    }
}

NodeMark* NodeMarks::Find(Node* node)
{
    if (node == nullptr || node->GetPersistentUuid() == 0)
        return nullptr;

    Scene* scene = OpenScene();
    if (mLookupDirty || mLookupScene != (scene ? scene->GetUuid() : 0))
        RebuildLookup();

    auto it = mLookup.find(node->GetPersistentUuid());
    if (it == mLookup.end())
        return nullptr;

    SceneMarks* marks = CurrentScene(false);
    return (marks && it->second < (int32_t)marks->mMarks.size()) ? &marks->mMarks[it->second] : nullptr;
}

NodeMark* NodeMarks::GetOrCreate(Node* node)
{
    if (NodeMark* existing = Find(node))
        return existing;

    SceneMarks* marks = CurrentScene(true);
    if (marks == nullptr || node == nullptr)
        return nullptr;

    node->EnsurePersistentUuid();

    NodeMark mark;
    mark.mNodeUuid = node->GetPersistentUuid();
    mark.mNodePath = NodePath(node);
    mark.mLabel = node->GetName();
    marks->mMarks.push_back(mark);
    mLookupDirty = true;
    return &marks->mMarks.back();
}

// ---------------------------------------------------------------------------
// Scene tree
// ---------------------------------------------------------------------------

void NodeMarks::DrawRowDecoration(Node* node)
{
    EnsureLoaded();
    if (mScenes.empty())
        return;

    NodeMark* mark = Find(node);
    if (mark == nullptr)
        return;

    ImVec2 min = ImGui::GetItemRectMin();
    ImVec2 max = ImGui::GetItemRectMax();
    const float left = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();

    const glm::vec3 c = mark->mHasColor ? mark->mColor : glm::vec3(0.7f, 0.7f, 0.75f);

    if (mark->mHeader)
        draw->AddRectFilled(ImVec2(left, min.y), ImVec2(right, max.y), ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 0.30f)));
    else if (mark->mHasColor)
        draw->AddRectFilled(ImVec2(left, min.y), ImVec2(right, max.y), ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 0.18f)));

    if (mark->mHasColor || mark->mHeader)
        draw->AddRectFilled(ImVec2(left, min.y), ImVec2(left + 3.0f, max.y), ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 1.0f)));

    if (!mark->mNote.empty())
    {
        // A small corner flag; the note itself shows on hover.
        const ImU32 flagColor = mark->mDone ? IM_COL32(120, 200, 120, 255) : IM_COL32(240, 200, 80, 255);
        draw->AddTriangleFilled(ImVec2(left + 4.0f, min.y), ImVec2(left + 12.0f, min.y), ImVec2(left + 4.0f, min.y + 8.0f), flagColor);

        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s%s", mark->mDone ? "(done) " : "", mark->mNote.c_str());
    }
}

void NodeMarks::DrawNodeContextItems(Node* node)
{
    if (node == nullptr || !ImGui::BeginMenu("Mark"))
        return;

    if (OpenScene() == nullptr)
    {
        ImGui::TextDisabled("Save the scene to mark its nodes.");
        ImGui::EndMenu();
        return;
    }

    NodeMark* mark = Find(node);

    for (int32_t i = 0; i < (int32_t)(sizeof(kSwatches) / sizeof(kSwatches[0])); ++i)
    {
        if (i > 0)
            ImGui::SameLine();
        ImGui::PushID(i);
        const glm::vec3& c = kSwatches[i];
        if (ImGui::ColorButton("##MarkSwatch", ImVec4(c.r, c.g, c.b, 1.0f), ImGuiColorEditFlags_NoTooltip))
        {
            // Applies to the whole selection when the clicked row is part of it.
            const std::vector<Node*> selected = GetEditorState()->GetSelectedNodes();
            const bool inSelection = std::find(selected.begin(), selected.end(), node) != selected.end();
            std::vector<Node*> targets = (inSelection && selected.size() > 1) ? selected : std::vector<Node*>{ node };
            for (Node* target : targets)
            {
                if (NodeMark* m = GetOrCreate(target))
                {
                    m->mHasColor = true;
                    m->mColor = c;
                }
            }
            mDirty = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopID();
    }

    if (ImGui::MenuItem("Clear Color", nullptr, false, mark != nullptr && mark->mHasColor))
    {
        mark->mHasColor = false;
        mDirty = true;
    }
    if (ImGui::MenuItem("Show as Header", nullptr, mark != nullptr && mark->mHeader))
    {
        if (NodeMark* m = GetOrCreate(node))
        {
            m->mHeader = !m->mHeader;
            mDirty = true;
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem((mark != nullptr && !mark->mNote.empty()) ? "Edit Note..." : "Add Note..."))
    {
        Scene* scene = OpenScene();
        node->EnsurePersistentUuid();
        mEditSceneUuid = scene->GetUuid();
        mEditNodeUuid = node->GetPersistentUuid();
        mEditNodePath = NodePath(node);
        mEditMarkIndex = -1;
        mEditDone = mark ? mark->mDone : false;
        strncpy(mEditBuffer, mark ? mark->mNote.c_str() : "", sizeof(mEditBuffer) - 1);
        mEditBuffer[sizeof(mEditBuffer) - 1] = '\0';
        mEditorOpen = true;
        mEditorFocus = true;
    }

    ImGui::EndMenu();

    if (mDirty)
        Save();
}

// ---------------------------------------------------------------------------
// Notes
// ---------------------------------------------------------------------------

void NodeMarks::DrawWindows()
{
    if (!mEditorOpen)
        return;

    ImGui::SetNextWindowSize(ImVec2(420.0f, 260.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Note", &mEditorOpen, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::TextDisabled("%s", mEditNodePath.empty() ? "Scene note" : mEditNodePath.c_str());

        if (mEditorFocus)
        {
            ImGui::SetKeyboardFocusHere();
            mEditorFocus = false;
        }
        const float footer = ImGui::GetFrameHeightWithSpacing() * 2.0f;
        ImGui::InputTextMultiline("##NoteText", mEditBuffer, sizeof(mEditBuffer), ImVec2(-1.0f, -footer));
        ImGui::Checkbox("Done", &mEditDone);

        if (ImGui::Button("Save"))
        {
            EnsureLoaded();
            SceneMarks* target = nullptr;
            for (SceneMarks& scene : mScenes)
            {
                if (scene.mSceneUuid == mEditSceneUuid)
                    target = &scene;
            }
            if (target == nullptr)
            {
                Scene* scene = OpenScene();
                SceneMarks created;
                created.mSceneUuid = mEditSceneUuid;
                created.mSceneName = (scene && scene->GetUuid() == mEditSceneUuid) ? scene->GetName() : "";
                mScenes.push_back(created);
                target = &mScenes.back();
            }

            // An existing note is edited in place. Otherwise a node has one note, and a
            // scene note is always a new entry.
            NodeMark* mark = nullptr;
            if (mEditMarkIndex >= 0 && mEditMarkIndex < (int32_t)target->mMarks.size())
                mark = &target->mMarks[mEditMarkIndex];
            for (NodeMark& m : target->mMarks)
            {
                if (mark == nullptr && mEditNodeUuid != 0 && m.mNodeUuid == mEditNodeUuid)
                    mark = &m;
            }
            if (mark == nullptr)
            {
                NodeMark created;
                created.mNodeUuid = mEditNodeUuid;
                created.mNodePath = mEditNodePath;
                size_t slash = mEditNodePath.find_last_of('/');
                created.mLabel = slash == std::string::npos ? mEditNodePath : mEditNodePath.substr(slash + 1);
                target->mMarks.push_back(created);
                mark = &target->mMarks.back();
            }

            mark->mNote = mEditBuffer;
            mark->mDone = mEditDone;
            Save();
            mEditorOpen = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            mEditorOpen = false;
    }
    ImGui::End();
}

void NodeMarks::DrawNotesPanel()
{
    EnsureLoaded();

    if (mLoadedProject.empty())
    {
        ImGui::TextDisabled("Open a project to use notes.");
        return;
    }

    Scene* scene = OpenScene();

    if (ImGui::Button("Add Scene Note") && scene != nullptr)
    {
        mEditSceneUuid = scene->GetUuid();
        mEditNodeUuid = 0;
        mEditMarkIndex = -1;
        mEditNodePath.clear();
        mEditBuffer[0] = '\0';
        mEditDone = false;
        mEditorOpen = true;
        mEditorFocus = true;
    }
    if (scene == nullptr && ImGui::IsItemHovered())
        ImGui::SetTooltip("Save the scene first.");
    ImGui::SameLine();
    ImGui::Checkbox("Open only", &mOnlyOpen);
    ImGui::SameLine();
    ImGui::Checkbox("This scene only", &mOnlyThisScene);
    ImGui::TextDisabled("Right-click a node in the scene tree and choose Mark > Add Note to attach one to it.");
    ImGui::Separator();

    bool changed = false;
    int32_t shown = 0;

    ImGui::BeginChild("##NotesList", ImVec2(0.0f, 0.0f), false);
    for (int32_t s = 0; s < (int32_t)mScenes.size(); ++s)
    {
        SceneMarks& marks = mScenes[s];
        const bool isOpenScene = scene != nullptr && marks.mSceneUuid == scene->GetUuid();
        if (mOnlyThisScene && !isOpenScene)
            continue;

        bool any = false;
        for (const NodeMark& mark : marks.mMarks)
            any = any || (!mark.mNote.empty() && !(mOnlyOpen && mark.mDone));
        if (!any)
            continue;

        ImGui::PushID(s);
        if (ImGui::TreeNodeEx((std::string(ICON_SCENE) + "  " + marks.mSceneName).c_str(),
                              ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            for (int32_t m = 0; m < (int32_t)marks.mMarks.size(); ++m)
            {
                NodeMark& mark = marks.mMarks[m];
                if (mark.mNote.empty() || (mOnlyOpen && mark.mDone))
                    continue;

                ++shown;
                ImGui::PushID(m);
                if (ImGui::Checkbox("##NoteDone", &mark.mDone))
                    changed = true;
                ImGui::SameLine();

                std::string line = FirstLine(mark.mNote);
                if (ImGui::Selectable(line.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick))
                {
                    if (mark.mNodeUuid != 0 || !mark.mNodePath.empty())
                        GetFavoritesPanel()->GoToNode(marks.mSceneUuid, marks.mSceneName, mark.mNodeUuid, mark.mNodePath);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s\n\n%s", mark.mNote.c_str(), mark.mNodePath.empty() ? "Scene note" : mark.mNodePath.c_str());

                if (ImGui::BeginPopupContextItem("##NoteCtx"))
                {
                    if (ImGui::MenuItem("Edit..."))
                    {
                        mEditSceneUuid = marks.mSceneUuid;
                        mEditNodeUuid = mark.mNodeUuid;
                        mEditNodePath = mark.mNodePath;
                        mEditDone = mark.mDone;
                        strncpy(mEditBuffer, mark.mNote.c_str(), sizeof(mEditBuffer) - 1);
                        mEditBuffer[sizeof(mEditBuffer) - 1] = '\0';
                        mEditMarkIndex = m;
                        mEditorOpen = true;
                        mEditorFocus = true;
                    }
                    if (ImGui::MenuItem("Delete Note"))
                    {
                        mark.mNote.clear();
                        changed = true;
                    }
                    ImGui::EndPopup();
                }

                if (!mark.mLabel.empty())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", mark.mLabel.c_str());
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    if (shown == 0)
        ImGui::TextDisabled(mOnlyOpen ? "No open notes." : "No notes yet.");
    ImGui::EndChild();

    if (changed)
        Save();
}

#endif
