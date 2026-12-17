#if EDITOR

#include "SceneTools/Autosave.h"
#include "SceneTools/SceneTools.h"

#include "AssetManager.h"
#include "Assets/Scene.h"
#include "EditorImgui.h"
#include "EditorState.h"
#include "Engine.h"
#include "Log.h"
#include "Stream.h"
#include "World.h"

#include "imgui.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace Autosave
{

static bool sEnabled = true;
static int sIntervalMinutes = 5;

static double sLastWriteTime = 0.0;
static double sLastSweepTime = 0.0;

struct RecoveredScene
{
    std::string mName;
    std::string mPath;
    std::string mWhen;
    bool mSelected = true;
};

static std::vector<RecoveredScene> sRecovered;
static bool sRecoveryOpen = false;

bool& Enabled() { return sEnabled; }
int& IntervalMinutes() { return sIntervalMinutes; }

static double Now()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static std::string AutosaveDir()
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    return projectDir.empty() ? std::string() : projectDir + "Intermediate/Autosave/";
}

static bool CanWriteNow()
{
    EditorState* es = GetEditorState();
    if (es->mPlayInEditor || EditorProgress::IsActive() || SceneTools::IsIsolating())
        return false;

    // Not in the middle of a drag, a text edit or a popup.
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] || io.WantTextInput)
        return false;
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        return false;

    return true;
}

static void WriteCopies()
{
    const std::string dir = AutosaveDir();
    if (dir.empty())
        return;

    EditorState* es = GetEditorState();
    int32_t written = 0;

    for (int32_t i = 0; i < (int32_t)es->mEditScenes.size(); ++i)
    {
        EditScene& editScene = es->mEditScenes[i];
        Scene* scene = editScene.mSceneAsset.Get<Scene>();
        if (scene == nullptr || !scene->GetDirtyFlag())
            continue;

        Node* root = (i == es->mEditSceneIndex) ? GetWorld(0)->GetRootNode() : editScene.mRootNode.Get();
        if (root == nullptr)
            continue;

        std::error_code ec;
        fs::create_directories(dir, ec);

        Stream stream;
        scene->SaveSnapshot(stream, root);
        if (stream.WriteFile((dir + scene->GetName() + ".oct").c_str()))
            ++written;
    }

    if (written > 0)
    {
        LogDebug("Autosave: wrote a recovery copy of %d scene%s.", written, written == 1 ? "" : "s");
    }
}

// A saved scene no longer needs its copy.
static void SweepSavedScenes()
{
    const std::string dir = AutosaveDir();
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec))
        return;

    for (const EditScene& editScene : GetEditorState()->mEditScenes)
    {
        Scene* scene = editScene.mSceneAsset.Get<Scene>();
        if (scene != nullptr && !scene->GetDirtyFlag())
        {
            fs::remove(dir + scene->GetName() + ".oct", ec);
        }
    }
}

void Update()
{
    if (GetEngineState()->mProjectDirectory.empty() || sRecoveryOpen)
        return;

    const double now = Now();

    if (now - sLastSweepTime > 5.0)
    {
        sLastSweepTime = now;
        SweepSavedScenes();
    }

    if (!sEnabled)
        return;

    if (sLastWriteTime == 0.0)
        sLastWriteTime = now;

    const double interval = (double)(sIntervalMinutes < 1 ? 1 : sIntervalMinutes) * 60.0;
    if (now - sLastWriteTime < interval || !CanWriteNow())
        return;

    sLastWriteTime = now;
    WriteCopies();
}

void OnProjectClosing()
{
    const std::string dir = AutosaveDir();
    if (dir.empty())
        return;

    std::error_code ec;
    fs::remove_all(dir, ec);
    sRecovered.clear();
    sRecoveryOpen = false;
}

void OnProjectOpened()
{
    sRecovered.clear();
    sLastWriteTime = 0.0;

    const std::string dir = AutosaveDir();
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec))
        return;

    for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec))
    {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".oct")
            continue;

        RecoveredScene found;
        found.mName = entry.path().stem().string();
        found.mPath = entry.path().string();

        // Only a scene the project still has can be put back.
        if (AssetManager::Get()->GetAssetStub(found.mName) == nullptr)
            continue;

        const auto fileTime = fs::last_write_time(entry.path(), ec);
        if (!ec)
        {
            const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                fileTime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            const time_t stamp = std::chrono::system_clock::to_time_t(systemTime);
            struct tm local = {};
#if PLATFORM_WINDOWS
            localtime_s(&local, &stamp);
#else
            localtime_r(&stamp, &local);
#endif
            char buffer[48];
            strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local);
            found.mWhen = buffer;
        }

        sRecovered.push_back(found);
    }

    sRecoveryOpen = !sRecovered.empty();
}

static void Restore(const RecoveredScene& recovered)
{
    AssetStub* stub = AssetManager::Get()->GetAssetStub(recovered.mName);
    if (stub == nullptr)
        return;

    EditorState* es = GetEditorState();

    // Close its tab first: the tree in it was built from the file being replaced.
    bool wasOpen = false;
    for (int32_t i = 0; i < (int32_t)es->mEditScenes.size(); ++i)
    {
        Scene* open = es->mEditScenes[i].mSceneAsset.Get<Scene>();
        if (open != nullptr && open->GetName() == recovered.mName)
        {
            es->CloseEditScene(i);
            wasOpen = true;
            break;
        }
    }

    // The file as it was is kept, in case the copy turns out to be the worse one.
    std::error_code ec;
    const std::string keepDir = GetEngineState()->mProjectDirectory + "Intermediate/Trash/BeforeRecovery/";
    fs::create_directories(keepDir, ec);
    fs::copy_file(stub->mPath, keepDir + recovered.mName + ".oct", fs::copy_options::overwrite_existing, ec);

    ec.clear();
    fs::copy_file(recovered.mPath, stub->mPath, fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        LogError("Autosave: could not restore %s: %s", recovered.mName.c_str(), ec.message().c_str());
        return;
    }

    // Read back into the scene object that is already loaded: other assets and
    // open tabs may hold a reference to it, so it cannot simply be unloaded.
    Scene* loaded = stub->mAsset ? stub->mAsset->As<Scene>() : nullptr;
    if (loaded != nullptr)
    {
        Stream stream;
        if (stream.ReadFile(stub->mPath.c_str(), true))
        {
            loaded->LoadStream(stream, GetPlatform());
            loaded->ClearDirtyFlag();
        }
    }
    LogDebug("Autosave: restored %s from the copy made at %s.", recovered.mName.c_str(), recovered.mWhen.c_str());

    if (wasOpen)
    {
        Scene* scene = LoadAsset<Scene>(recovered.mName);
        if (scene != nullptr)
            es->OpenEditScene(scene);
    }
}

void DrawWindows()
{
    if (!sRecoveryOpen)
        return;

    ImGui::OpenPopup("Recover Scenes");

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));

    if (!ImGui::BeginPopupModal("Recover Scenes", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
        return;

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 460.0f);
    ImGui::TextUnformatted("The editor did not close normally last time. These scenes had unsaved changes, and a copy of each was kept:");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    for (size_t i = 0; i < sRecovered.size(); ++i)
    {
        RecoveredScene& recovered = sRecovered[i];
        ImGui::PushID((int)i);
        ImGui::Checkbox("##pick", &recovered.mSelected);
        ImGui::SameLine();
        ImGui::Text("%s", recovered.mName.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("copy from %s", recovered.mWhen.c_str());
        ImGui::PopID();
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 460.0f);
    ImGui::TextDisabled("Restoring replaces the scene file with the copy. The file as it is now is kept in Intermediate/Trash/BeforeRecovery.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    bool close = false;

    if (ImGui::Button("Restore Selected"))
    {
        std::vector<RecoveredScene> restore = sRecovered;
        for (const RecoveredScene& recovered : restore)
        {
            if (recovered.mSelected)
                Restore(recovered);
        }

        std::error_code ec;
        for (const RecoveredScene& recovered : restore)
            fs::remove(recovered.mPath, ec);
        close = true;
    }

    ImGui::SameLine();
    if (ImGui::Button("Discard Copies"))
    {
        std::error_code ec;
        for (const RecoveredScene& recovered : sRecovered)
            fs::remove(recovered.mPath, ec);
        close = true;
    }

    if (close)
    {
        sRecoveryOpen = false;
        sRecovered.clear();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

}

#endif
