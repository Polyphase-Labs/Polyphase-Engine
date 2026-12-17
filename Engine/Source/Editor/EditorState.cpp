#if EDITOR
#include <vector>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <cstring>
#include <functional>
#include "EditorState.h"
#include "EditorExtras.h"
#include "SceneTools/SubSceneOverrides.h"
#include "EditorConstants.h"
#include "EditorIcons.h"
#include "EditorImgui.h"
#include "AssetFixup/AssetFixupModal.h"
#include "Imgui/imgui_dock.h"
#include "Log.h"
#include "Timeline/TimelineInstance.h"
#include "ActionManager.h"
#include "DebugLog/DebugLogWindow.h"
#include "Preferences/PreferencesManager.h"
#include "Preferences/General/GeneralModule.h"
#include "Nodes/Node.h"
#include "Asset.h"
#include "AssetManager.h"
#include "Stream.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Node3d.h"
#include "Nodes/3D/Camera3d.h"
#include "Nodes/Widgets/Widget.h"
#include "Nodes/Widgets/Text.h"
#include "Engine.h"
#include "LuaDebugger/LuaDebugger.h"
#include "Renderer.h"
#include "NodePath.h"
#include "Grid.h"
#include "World.h"
#include "ScriptUtils.h"
#include "NetworkManager.h"
#include "Network/Http/HttpClient.h"
#include "AssetDir.h"
#include "TimerManager.h"
#include "AudioManager.h"
#include "GamePreview/GamePreview.h"
#include "Packaging/PackagingSettings.h"
#include "Assets/Scene.h"
#include "EditorUtils.h"
#include "EditorImgui.h"
#include "Preferences/Appearance/Viewport/ViewportModule.h"
#include "Viewport3d.h"
#include "Viewport2d.h"
#include "EditorUIHookManager.h"
#include "PaintManager.h"
#include "VoxelSculpt/VoxelSculptManager.h"
#include "TerrainSculpt/TerrainSculptManager.h"
#include "TilePaint/TilePaintManager.h"
#include "Script.h"
#include "Addons/AddonCreator.h"
#include "Input/Input.h"
#include "EditorUIHookManager.h"

static EditorState sEditorState;

constexpr const char* kEditorProjectSaveFile = "EditorProject.sav";
constexpr const char* kEditorSaveFile = "Editor.sav";
// v4: per-scene camera bookmarks (View_SaveBookmark* / View_GotoBookmark*).
constexpr int32_t kEditorProjectSaveVersion = 4;
constexpr int32_t kEditorSaveVersion = 1;

// Long editor operations animate their progress modal by pumping whole
// editor frames (EditorProgress::Step -> EditorImguiDraw). Scene::Instantiate
// does it every 32 nodes, and ActionManager wraps save/open the same way. A
// pumped frame draws the scene tab bar, the outliner, the asset browser and
// every addon editor hook -- any of which can start a scene open/close while
// the operation that asked for the pump is only half-finished.
//
// That is never safe: opening shelves the active EditScene, destroys the
// world root and respawns every scene-linked node, so the outer operation is
// left holding raw Node* and external Property pointers into freed memory.
// It showed up as garbage read out of a live node -- a std::string with a
// bogus size field, or a WeakPtr<Node> whose ref count was already gone (AV
// in WeakPtr::IsValid, reached from Datum::DeepCopy).
//
// Being inside a pumped frame is the whole test. Ordinary UI-driven opens
// also run inside an ImGui frame, so "inside a frame" alone would reject
// them too. Deferring costs nothing: the tab bar re-evaluates every frame,
// so a switch skipped here just happens on the next real one.
static bool IsInsideProgressPump()
{
    return GetEditorState()->mProgressPumping;
}

constexpr const uint32_t kMaxRecentProjects = 10;
constexpr const uint32_t kMaxRecentScenes = 10;

EditorState* GetEditorState()
{
    return &sEditorState;
}

void EditorState::Init()
{
    mEditorCamera = Node::Construct<Camera3D>();
    mEditorCamera->SetName("Editor Camera");
    // TODO-NODE: This is a little sketchy because this will call World::RegisterNode(), but that's probably fine.
    mEditorCamera->SetWorld(GetWorld(0), false);
    ApplyEditorCameraSettings();

    mViewport3D = new Viewport3D();
    mViewport2D = new Viewport2D();
    mPaintManager = new PaintManager();
    mVoxelSculptManager = new VoxelSculptManager();
    mTerrainSculptManager = new TerrainSculptManager();
    mTilePaintManager = new TilePaintManager();

    mOverlayText = Node::Construct<Text>();
    mOverlayText->SetName("Overlay Text");
    mOverlayText->SetVisible(false);
    mOverlayText->SetAnchorMode(AnchorMode::TopRight);
    mOverlayText->SetHorizontalJustification(Justification::Right);
    mOverlayText->SetPosition(-200, 0);
    mOverlayText->SetDimensions(185, 50);
    mOverlayText->SetTextSize(50);

    ReadEditorSave();
}

void EditorState::Shutdown()
{
    if (IsPlayingInEditor())
    {
        EndPlayInEditor();
    }

    WriteEditorProjectSave();
    WriteEditorSave();

    InvalidateSubSceneDefaultCache();

    mEditScenes.clear();

    mOverlayText->Destroy();
    mOverlayText = nullptr;

    delete mViewport3D;
    mViewport3D = nullptr;

    delete mViewport2D;
    mViewport2D = nullptr;

    delete mPaintManager;
    mPaintManager = nullptr;

    delete mVoxelSculptManager;
    mVoxelSculptManager = nullptr;

    delete mTerrainSculptManager;
    mTerrainSculptManager = nullptr;

    delete mTilePaintManager;
    mTilePaintManager = nullptr;

    if (mTimelinePreviewInstance != nullptr)
    {
        delete mTimelinePreviewInstance;
        mTimelinePreviewInstance = nullptr;
    }

    mEditorCamera->SetWorld(nullptr, false);
    mEditorCamera->Destroy();
    mEditorCamera = nullptr;
}

void EditorState::Update(float deltaTime)
{
    // This entire function is viewport/overlay/ImGui bookkeeping (panel
    // geometry via EditorImguiGetViewport, Viewport3D::Update -- which
    // queries ImGui::GetIO() for hover state -- and the PAUSED/PLAYING
    // overlay text). Headless (-serve/-build) has no window, viewport, or
    // ImGui context at all, so none of it applies; without this guard,
    // Viewport3D::ShouldHandleInput's ImGui::GetIO() call hard-asserts with
    // no current context and aborts the whole process every frame.
    if (IsHeadless())
    {
        return;
    }

    // The Auto viewport resolution scale depends on the window's pixel size
    // (full screen on a Retina panel is five times a 1280x720 window), so
    // re-evaluate it when the size changes. A changed scale costs exactly one
    // swapchain rebuild in VulkanContext::BeginFrame.
    static uint32_t sLastWindowWidth = 0;
    static uint32_t sLastWindowHeight = 0;
    if (GetEngineState()->mWindowWidth != sLastWindowWidth ||
        GetEngineState()->mWindowHeight != sLastWindowHeight)
    {
        sLastWindowWidth = GetEngineState()->mWindowWidth;
        sLastWindowHeight = GetEngineState()->mWindowHeight;
        if (ViewportModule::Get() != nullptr)
        {
            ViewportModule::Get()->ApplyResolutionScale();
        }
    }

    // TODO-NODE: Handle Widgets/2D? Maybe split modes to 3D and 2D
    if (!mPlayInEditor || mEjected || mPlayInGameWindow)
    {
        switch (mMode)
        {
        case EditorMode::Scene:
            mViewport3D->Update(deltaTime);
            break;

        case EditorMode::Scene2D:
            mViewport2D->Update(deltaTime);
            break;

        case EditorMode::Scene3D:
            mViewport3D->Update(deltaTime);
            break;

        default:
            break;
        }
    }

    if (mPlayInEditor && !mEjected && !mPlayInGameWindow)
    {
        mViewportX = 0;
        mViewportY = 0;
        mViewportWidth = GetEngineState()->mWindowWidth;
        mViewportHeight = GetEngineState()->mWindowHeight;
    }
    else
    {
        EditorImguiGetViewport(mViewportX, mViewportY, mViewportWidth, mViewportHeight);
    }

    if (mPrevViewport.x != mViewportX ||
        mPrevViewport.y != mViewportY ||
        mPrevViewport.z != mViewportWidth ||
        mPrevViewport.w != mViewportHeight)
    {
        Renderer::Get()->DirtyAllWidgets();
    }

    mPrevViewport = { mViewportX, mViewportY, mViewportWidth, mViewportHeight };

    // Update overlay text.
    bool isPie = IsPlayingInEditor();
    bool isPaused = GetEditorState()->mPaused;
    bool isEjected = GetEditorState()->mEjected;

    if (isPaused)
    {
        mOverlayText->SetText("PAUSED");
        mOverlayText->SetColor({ 0.7f, 0.7f, 1.0f, 0.5 });
        mOverlayText->SetVisible(true);
        mOverlayText->Tick(deltaTime);
    }
    else if (isPie && isEjected)
    {
        mOverlayText->SetText("PLAYING");
        mOverlayText->SetColor({ 1.0f, 0.7f, 0.7f, 0.5 });
        mOverlayText->SetVisible(true);
        mOverlayText->Tick(deltaTime);
    }
    else
    {
        mOverlayText->SetVisible(false);
    }
}

void EditorState::GatherProperties(std::vector<Property>& props)
{

}

void EditorState::SetEditorMode(EditorMode mode)
{
    // Only allow scene editing in PIE for now.
    if (IsPlayingInEditor())
    {
        mode = EditorMode::Scene;
    }

    // Addon viewport modes are pinned to Scene3D. Leaving Scene3D — by user
    // dropdown pick, PIE forcing Scene, etc. — implicitly deactivates the
    // active addon mode so its overlays/tools don't bleed into 2D / scene-
    // selector views. SetActiveAddonViewportMode sets the id BEFORE calling
    // SetEditorMode(Scene3D), so its own activation pass never triggers
    // this clear.
    if (mode != EditorMode::Scene3D && !mActiveAddonViewportModeId.empty())
    {
        ClearActiveAddonViewportMode();
    }

    if (mMode != mode)
    {
        EditorMode prevMode = mMode;
        mMode = mode;

        static_assert(
            (int32_t)EditorMode::Scene == 0 && 
            (int32_t)EditorMode::Scene2D == 1 &&
            (int32_t)EditorMode::Scene3D == 2,
            "Update this check below.");

        // Only reset undo history when changing out of "scene editing".
        if (int32_t(prevMode) > int32_t(EditorMode::Scene3D) ||
            int32_t(mMode) > int32_t(EditorMode::Scene3D))
        {
            ActionManager::Get()->ResetUndoRedo();
        }

        if (mMode != EditorMode::Scene3D)
        {
            SetPaintMode(PaintMode::None);
        }

        if (mMode != EditorMode::Scene2D)
        {
            // Dirty all widgets since they are no longer based off of the wrapper widget
            GetWorld(0)->DirtyAllWidgets();
        }
    }
}

void EditorState::SetPaintMode(PaintMode paintMode)
{
    // Built-in paint modes own left-click painting; an active addon mode
    // would race them for input. Switching to any built-in PaintMode
    // (anything other than None) implicitly deactivates the addon mode.
    // SetActiveAddonViewportMode calls SetPaintMode(None) — paintMode is
    // None, so this branch doesn't fire during addon activation.
    if (paintMode != PaintMode::None && !mActiveAddonViewportModeId.empty())
    {
        ClearActiveAddonViewportMode();
    }

    if (mPaintMode != paintMode)
    {
        PaintMode previousMode = mPaintMode;
        mPaintMode = paintMode;

        if (mPaintMode == PaintMode::None)
        {
            // Make sure cursor is visible and unlocked
            INP_ShowCursor(true);
            INP_LockCursor(false);
        }

        // Tile-paint mode forces an orthographic top-down editor camera so
        // tiles align cleanly with the cursor. The previous projection AND
        // camera transform are stashed and restored when the user leaves
        // tile paint.
        if (paintMode == PaintMode::TilePaint && previousMode != PaintMode::TilePaint)
        {
            if (mEditorCamera != nullptr)
            {
                mTilePaintPrevWasPerspective =
                    (mEditorCamera->GetProjectionMode() == ProjectionMode::PERSPECTIVE);
                mTilePaintProjectionStashed = true;

                // Stash the existing transform so we can put it back on exit.
                mTilePaintPrevCameraPosition = mEditorCamera->GetWorldPosition();
                mTilePaintPrevCameraRotation = mEditorCamera->GetWorldRotationQuat();
                mTilePaintTransformStashed = true;

                if (mTilePaintPrevWasPerspective)
                {
                    mEditorCamera->SetProjectionMode(ProjectionMode::ORTHOGRAPHIC);
                    ApplyEditorCameraSettings();
                }

                // Snap to a top-down view above the currently-selected
                // TileMap2D so the user immediately sees the tilemap from
                // above. Default editor camera forward is -Z (Polyphase
                // convention), so a zero-rotation transform with the camera
                // at +Z above the tilemap is a clean top-down view.
                Node* sel = GetSelectedNode();
                glm::vec3 anchor = { 0.0f, 0.0f, 0.0f };
                if (sel != nullptr && sel->IsNode3D())
                {
                    Node3D* selNode3D = static_cast<Node3D*>(sel);
                    anchor = selNode3D->GetWorldPosition();
                }
                mEditorCamera->SetWorldPosition(glm::vec3(anchor.x, anchor.y, anchor.z + 50.0f));
                mEditorCamera->SetWorldRotation(glm::vec3(0.0f, 0.0f, 0.0f));
            }
        }
        else if (previousMode == PaintMode::TilePaint && paintMode != PaintMode::TilePaint)
        {
            if (mEditorCamera != nullptr)
            {
                if (mTilePaintProjectionStashed && mTilePaintPrevWasPerspective)
                {
                    mEditorCamera->SetProjectionMode(ProjectionMode::PERSPECTIVE);
                    ApplyEditorCameraSettings();
                }
                if (mTilePaintTransformStashed)
                {
                    mEditorCamera->SetWorldPosition(mTilePaintPrevCameraPosition);
                    mEditorCamera->SetWorldRotation(mTilePaintPrevCameraRotation);
                }
            }
            mTilePaintProjectionStashed = false;
            mTilePaintTransformStashed = false;
        }
    }
}

PaintMode EditorState::GetPaintMode()
{
    return mPaintMode;
}

void EditorState::SetActiveAddonViewportMode(const std::string& modeId)
{
    // Empty id = "clear" — delegate to ClearActiveAddonViewportMode so the
    // OnDeactivate dispatch path is shared.
    if (modeId.empty())
    {
        ClearActiveAddonViewportMode();
        return;
    }

    if (mActiveAddonViewportModeId == modeId)
        return;

    EditorUIHookManager* mgr = EditorUIHookManager::Get();

    // Honour CanActivate if the addon provided one — a false gate silently
    // drops the request so the dropdown doesn't lurch back to a stale mode.
    if (mgr != nullptr && !mgr->CanActivateViewportMode(modeId))
        return;

    // Fire the previous mode's OnDeactivate before installing the new id so
    // the addon sees a clean handover. ClearActiveAddonViewportMode already
    // does this but we want to avoid the additional SetEditorMode call it
    // would make — we're about to do that ourselves below.
    if (!mActiveAddonViewportModeId.empty() && mgr != nullptr)
    {
        mgr->FireViewportModeDeactivate(mActiveAddonViewportModeId);
    }

    mActiveAddonViewportModeId = modeId;

    // Addon modes live in the 3D scene. Force Scene3D + clear any active
    // built-in PaintMode so the two systems don't fight over the viewport
    // (PaintMode owns left-click painting, addon modes own everything else).
    SetEditorMode(EditorMode::Scene3D);
    SetPaintMode(PaintMode::None);

    if (mgr != nullptr)
    {
        mgr->FireViewportModeActivate(modeId);
    }
}

void EditorState::ClearActiveAddonViewportMode()
{
    if (mActiveAddonViewportModeId.empty())
        return;

    EditorUIHookManager* mgr = EditorUIHookManager::Get();
    const std::string prev = mActiveAddonViewportModeId;
    mActiveAddonViewportModeId.clear();

    if (mgr != nullptr)
    {
        mgr->FireViewportModeDeactivate(prev);
    }
}

EditorMode EditorState::GetEditorMode()
{
    return mMode;
}

void EditorState::ReadEditorSave()
{
    std::string saveFilePath = std::string("Engine/Saves/") + kEditorSaveFile;

    if (SYS_DoesFileExist(saveFilePath.c_str(), false))
    {
        Stream stream;
        stream.ReadFile(saveFilePath.c_str(), false);

        int32_t version = stream.ReadInt32();

        if (version == kEditorSaveVersion)
        {
            uint32_t numRecentProjects = stream.ReadUint32();
            mRecentProjects.clear();
            for (uint32_t i = 0; i < numRecentProjects; ++i)
            {
                std::string recentProj;
                stream.ReadString(recentProj);
                mRecentProjects.push_back(recentProj);
            }
        }
        else
        {
            SYS_RemoveFile(saveFilePath.c_str());
        }
    }
}

void EditorState::WriteEditorSave()
{
    Stream stream;
    stream.WriteInt32(kEditorSaveVersion);
    stream.WriteUint32((uint32_t)mRecentProjects.size());
    for (uint32_t i = 0; i < mRecentProjects.size(); ++i)
    {
        stream.WriteString(mRecentProjects[i]);
    }


    bool saveDirExists = DoesDirExist("Engine/Saves");

    if (!saveDirExists)
    {
        saveDirExists = SYS_CreateDirectory("Engine/Saves");
    }

    if (saveDirExists)
    {
        std::string saveFilePath = std::string("Engine/Saves/") + kEditorSaveFile;
        stream.WriteFile(saveFilePath.c_str());
    }
    else
    {
        LogError("Failed to create Engine Saves directory while writing Editor.sav");
    }
}

void EditorState::ReadEditorProjectSave()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    std::string saveFilePath = projDir + "Saves/" + kEditorProjectSaveFile;

    // Clear previous project data
    mFavoritedDirs.clear();
    mRecentScenes.clear();
    mCameraBookmarks.clear();

    if (projDir != "" &&
        SYS_DoesFileExist(saveFilePath.c_str(), false))
    {
        // TODO: Save an ini file instead of a binary file so it can easily be
        // edited by a user, especially if something goes wrong.
        Stream stream;
        stream.ReadFile(saveFilePath.c_str(), false);

        int32_t version = stream.ReadInt32();

        if (version >= 2 && version <= kEditorProjectSaveVersion)
        {
            uint32_t numFavDirs = stream.ReadUint32();
            for (uint32_t i = 0; i < numFavDirs; ++i)
            {
                std::string favDir;
                stream.ReadString(favDir);
                mFavoritedDirs.push_back(favDir);
            }

            // Read recent scenes (v3+)
            if (version >= 3)
            {
                uint32_t numRecentScenes = stream.ReadUint32();
                for (uint32_t i = 0; i < numRecentScenes; ++i)
                {
                    RecentScene recent;
                    stream.ReadString(recent.mSceneName);
                    recent.mTimestamp = stream.ReadUint64();
                    mRecentScenes.push_back(recent);
                }
            }

            // Read camera bookmarks (v4+). Each entry: sceneName + slot count
            // + that many bookmark records (valid bit gates the payload).
            if (version >= 4)
            {
                uint32_t numSceneBookmarks = stream.ReadUint32();
                for (uint32_t s = 0; s < numSceneBookmarks; ++s)
                {
                    std::string sceneName;
                    stream.ReadString(sceneName);
                    uint32_t slotCount = stream.ReadUint32();

                    EditorCameraBookmarkArray arr{};
                    uint32_t loadCount = glm::min(slotCount, (uint32_t)kEditorCameraBookmarkSlotCount);
                    for (uint32_t i = 0; i < loadCount; ++i)
                    {
                        EditorCameraBookmark& bm = arr[i];
                        bm.mValid = stream.ReadBool();
                        if (bm.mValid)
                        {
                            bm.mPosition         = stream.ReadVec3();
                            bm.mRotation         = stream.ReadQuat();
                            bm.mProjectionMode   = (ProjectionMode)stream.ReadUint8();
                            bm.mPerspectiveNearZ = stream.ReadFloat();
                            bm.mPerspectiveFarZ  = stream.ReadFloat();
                            bm.mPerspectiveFov   = stream.ReadFloat();
                            bm.mOrthoNearZ       = stream.ReadFloat();
                            bm.mOrthoFarZ        = stream.ReadFloat();
                            bm.mOrthoWidth       = stream.ReadFloat();
                            bm.mFocalDistance    = stream.ReadFloat();
                        }
                    }
                    // Drain any extra slots saved by a future version.
                    for (uint32_t i = loadCount; i < slotCount; ++i)
                    {
                        bool valid = stream.ReadBool();
                        if (valid)
                        {
                            (void)stream.ReadVec3();
                            (void)stream.ReadQuat();
                            (void)stream.ReadUint8();
                            for (int j = 0; j < 7; ++j) (void)stream.ReadFloat();
                        }
                    }

                    if (!sceneName.empty())
                    {
                        mCameraBookmarks[sceneName] = arr;
                    }
                }
            }
        }
        else
        {
            SYS_RemoveFile(saveFilePath.c_str());
        }
    }
}

void EditorState::WriteEditorProjectSave()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir != "")
    {
        Stream stream;
        stream.WriteInt32(kEditorProjectSaveVersion);
        stream.WriteUint32((uint32_t)mFavoritedDirs.size());
        for (uint32_t i = 0; i < mFavoritedDirs.size(); ++i)
        {
            stream.WriteString(mFavoritedDirs[i]);
        }

        // Write recent scenes (filter out deleted scenes)
        std::vector<RecentScene> validScenes;
        AssetManager* assetMgr = AssetManager::Get();
        for (const RecentScene& r : mRecentScenes)
        {
            if (assetMgr && assetMgr->DoesAssetExist(r.mSceneName))
                validScenes.push_back(r);
        }
        stream.WriteUint32((uint32_t)validScenes.size());
        for (const RecentScene& r : validScenes)
        {
            stream.WriteString(r.mSceneName);
            stream.WriteUint64(r.mTimestamp);
        }

        // Camera bookmarks (v4+). Only write entries that have at least one
        // valid slot, and only those scenes that still exist on disk.
        std::vector<const std::pair<const std::string, EditorCameraBookmarkArray>*> bookmarkEntries;
        bookmarkEntries.reserve(mCameraBookmarks.size());
        for (const auto& kv : mCameraBookmarks)
        {
            if (kv.first.empty()) continue;
            if (assetMgr && !assetMgr->DoesAssetExist(kv.first)) continue;

            bool anyValid = false;
            for (const EditorCameraBookmark& bm : kv.second)
            {
                if (bm.mValid) { anyValid = true; break; }
            }
            if (!anyValid) continue;

            bookmarkEntries.push_back(&kv);
        }

        stream.WriteUint32((uint32_t)bookmarkEntries.size());
        for (const auto* entry : bookmarkEntries)
        {
            stream.WriteString(entry->first);
            stream.WriteUint32((uint32_t)kEditorCameraBookmarkSlotCount);
            for (const EditorCameraBookmark& bm : entry->second)
            {
                stream.WriteBool(bm.mValid);
                if (bm.mValid)
                {
                    stream.WriteVec3(bm.mPosition);
                    stream.WriteQuat(bm.mRotation);
                    stream.WriteUint8((uint8_t)bm.mProjectionMode);
                    stream.WriteFloat(bm.mPerspectiveNearZ);
                    stream.WriteFloat(bm.mPerspectiveFarZ);
                    stream.WriteFloat(bm.mPerspectiveFov);
                    stream.WriteFloat(bm.mOrthoNearZ);
                    stream.WriteFloat(bm.mOrthoFarZ);
                    stream.WriteFloat(bm.mOrthoWidth);
                    stream.WriteFloat(bm.mFocalDistance);
                }
            }
        }

        std::string projSavesDir = projDir + "Saves";
        bool saveDirExists = DoesDirExist(projSavesDir.c_str());

        if (!saveDirExists)
        {
            saveDirExists = SYS_CreateDirectory(projSavesDir.c_str());
        }

        if (saveDirExists)
        {
            std::string saveFilePath = projSavesDir + "/" + kEditorProjectSaveFile;
            stream.WriteFile(saveFilePath.c_str());
        }
        else
        {
            LogError("Failed to create Project Saves directory while writing EditorProject.sav");
        }
    }
}

void EditorState::HandleNodeDestroy(Node* node)
{
    DeselectNode(node);
    if (GetInspectedObject() == node)
    {
        InspectObject(nullptr, true, false);
    }

    RemoveFromInspectHistory(node);

    if (mPaintManager)
    {
        mPaintManager->HandleNodeDestroy(node);
    }

    if (mVoxelSculptManager)
    {
        mVoxelSculptManager->HandleNodeDestroy(node);
    }

    if (mTerrainSculptManager)
    {
        mTerrainSculptManager->HandleNodeDestroy(node);
    }

    if (mTilePaintManager)
    {
        mTilePaintManager->HandleNodeDestroy(node);
    }
}


void EditorState::SetSelectedNode(Node* newNode)
{
    if (newNode != nullptr && newNode->GetWorld() == nullptr)
    {
        return;
    }

    if (mSelectedNodes.size() != 1 ||
        mSelectedNodes[0] != newNode)
    {
        mSelectedNodes.clear();
        mSelectedInstance = -1;

        // Block gizmo interaction until mouse is released to prevent
        // accidental gizmo manipulation when clicking to select
        mGizmoBlockedBySelection = true;

        if (newNode != nullptr)
        {
            mSelectedNodes.push_back(newNode);
            mShiftSelectAnchor = newNode;

            if (!IsPlayingInEditor())
            {
                if (newNode->IsWidget())
                {
                    SetEditorMode(EditorMode::Scene2D);
                }
                else
                {
                    SetEditorMode(EditorMode::Scene3D);
                }
            }
        }

        if (!IsShuttingDown())
        {
            if (newNode || GetSelectedNode())
            {
                InspectObject(newNode);
            }

            ActionManager::Get()->OnSelectedNodeChanged();
        }
    }
}

void EditorState::AddSelectedNode(Node* node, bool addAllChildren)
{
    if (node != nullptr && !node->IsForeign())
    {
        if (addAllChildren)
        {
            for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
            {
                AddSelectedNode(node->GetChild(i), true);
            }
        }

        std::vector<Node*>& nodes = mSelectedNodes;
        auto it = std::find(nodes.begin(), nodes.end(), node);

        if (it != nodes.end())
        {
            // Move the node to the back of the vector so that
            // it is considered the primary selected node.
            nodes.erase(it);
        }

        nodes.push_back(node);
        InspectObject(node);

        mSelectedInstance = -1;

        // Update anchor for shift-select (only for the explicitly clicked node)
        if (!addAllChildren)
        {
            mShiftSelectAnchor = node;
        }
    }
}

void EditorState::SelectNodesInRange(Node* rootNode, Node* endNode)
{
    if (mShiftSelectAnchor == nullptr || endNode == nullptr || rootNode == nullptr)
    {
        SetSelectedNode(endNode);
        return;
    }

    // Build a flat list of visible nodes in tree traversal order
    std::vector<Node*> flatNodes;
    std::function<void(Node*)> collectNodes = [&](Node* node)
    {
        if (node == nullptr || node->mHiddenInTree)
            return;

        flatNodes.push_back(node);

        for (uint32_t i = 0; i < node->GetNumChildren(); ++i)
        {
            collectNodes(node->GetChild(i));
        }
    };
    collectNodes(rootNode);

    // Find indices of anchor and end node
    int32_t anchorIdx = -1;
    int32_t endIdx = -1;
    for (int32_t i = 0; i < (int32_t)flatNodes.size(); ++i)
    {
        if (flatNodes[i] == mShiftSelectAnchor)
            anchorIdx = i;
        if (flatNodes[i] == endNode)
            endIdx = i;
    }

    if (anchorIdx == -1 || endIdx == -1)
    {
        SetSelectedNode(endNode);
        return;
    }

    // Determine range
    int32_t startIdx = std::min(anchorIdx, endIdx);
    int32_t stopIdx = std::max(anchorIdx, endIdx);

    // Clear current selection and select all nodes in range
    mSelectedNodes.clear();
    mSelectedInstance = -1;
    mGizmoBlockedBySelection = true;

    for (int32_t i = startIdx; i <= stopIdx; ++i)
    {
        Node* node = flatNodes[i];
        if (!node->IsForeign())
        {
            mSelectedNodes.push_back(node);
        }
    }

    // Inspect the end node (the one that was clicked)
    InspectObject(endNode);

    if (!IsShuttingDown())
    {
        ActionManager::Get()->OnSelectedNodeChanged();
    }
}

void EditorState::RemoveSelectedNode(Node* node)
{
    if (node != nullptr)
    {
        std::vector<Node*>& nodes = mSelectedNodes;
        auto it = std::find(nodes.begin(), nodes.end(), node);

        if (it != nodes.end())
        {
            // Move the node to the back of the vector so that 
            // it is considered the primary selected node.
            nodes.erase(it);
        }

        if (nodes.size() > 0 && GetInspectedAsset() == nullptr)
        {
            InspectObject(nodes.back());
        }
        else if (GetInspectedNode() == node)
        {
            InspectObject(nullptr);
        }

        mSelectedInstance = -1;
    }
}

void EditorState::SetSelectedAssetStub(AssetStub* newStub)
{
    ClearSelectedAssetStubs();

    if (mSelectedAssetStub != newStub)
    {
        mSelectedAssetStub = newStub;
        if (newStub != nullptr &&
            newStub->mAsset == nullptr)
        {
            AssetManager::Get()->LoadAsset(*newStub);
        }
    }

    if (newStub != nullptr)
    {
        mSelectedAssetStubs.push_back(newStub);
    }
}

void EditorState::AddSelectedAssetStub(AssetStub* stub)
{
    if (stub == nullptr)
        return;

    if (!IsAssetStubSelected(stub))
    {
        mSelectedAssetStubs.push_back(stub);
        if (stub->mAsset == nullptr)
        {
            AssetManager::Get()->LoadAsset(*stub);
        }
    }
}

void EditorState::RemoveSelectedAssetStub(AssetStub* stub)
{
    auto it = std::find(mSelectedAssetStubs.begin(), mSelectedAssetStubs.end(), stub);
    if (it != mSelectedAssetStubs.end())
    {
        mSelectedAssetStubs.erase(it);
    }
}

void EditorState::ClearSelectedAssetStubs()
{
    mSelectedAssetStubs.clear();
}

const std::vector<AssetStub*>& EditorState::GetSelectedAssetStubs()
{
    return mSelectedAssetStubs;
}

bool EditorState::IsAssetStubSelected(AssetStub* stub)
{
    return std::find(mSelectedAssetStubs.begin(), mSelectedAssetStubs.end(), stub) != mSelectedAssetStubs.end();
}

void EditorState::SetControlMode(ControlMode newMode)
{
    // Don't do anything if new mode is same as current mode or there is no component selected.
    if (mControlMode == newMode)
    {
        return;
    }

    ControlMode prevMode = mControlMode;

    mControlMode = newMode;

    if (prevMode == ControlMode::Pilot ||
        prevMode == ControlMode::Translate ||
        prevMode == ControlMode::Rotate ||
        prevMode == ControlMode::Scale ||
        prevMode == ControlMode::Pan ||
        prevMode == ControlMode::Orbit)
    {
        INP_ShowCursor(true);
        INP_LockCursor(false);
    }

    if (newMode == ControlMode::Pilot ||
        newMode == ControlMode::Translate ||
        newMode == ControlMode::Rotate ||
        newMode == ControlMode::Scale ||
        newMode == ControlMode::Pan ||
        newMode == ControlMode::Orbit)
    {
        INP_ShowCursor(false);
        INP_LockCursor(true);

        // But because of the event loop processing, we might get a bogus mouse motion event even after
        // we have just forced the position. So set a flag to let the viewport panel know that we need to
        // recenter the mouse next frame.
        mMouseNeedsRecenter = true;
    }

    // Always reset transform lock when switching control modes.
    SetTransformLock(TransformLock::None);
}

static void CopyPersistentUuids(Node* src, Node* dst)
{
    if (src == nullptr || dst == nullptr)
        return;

    dst->SetPersistentUuid(src->GetPersistentUuid());

    uint32_t count = glm::min(src->GetNumChildren(), dst->GetNumChildren());
    for (uint32_t i = 0; i < count; ++i)
    {
        CopyPersistentUuids(src->GetChild(i), dst->GetChild(i));
    }
}

// A respawned sub-scene-linked node's children are instantiated fresh from
// the same Scene asset, in the same order, as the old subtree about to be
// destroyed -- so they can be paired up positionally, same as
// CopyPersistentUuids above. Without this, only the linked node itself gets
// a replacedNodeMap entry, so a Node-property reference to something INSIDE
// the linked scene (e.g. "Car_Card_6/CarIcon") never finds its replacement
// and is left pointing at a node that's about to be destroyed.
static void MapReplacedNodeDescendants(Node* oldNode, Node* newNode, std::unordered_map<NodePtr, NodePtr>& replacedNodeMap)
{
    if (oldNode == nullptr || newNode == nullptr)
        return;

    uint32_t count = glm::min(oldNode->GetNumChildren(), newNode->GetNumChildren());
    for (uint32_t i = 0; i < count; ++i)
    {
        Node* oldChild = oldNode->GetChild(i);
        Node* newChild = newNode->GetChild(i);
        replacedNodeMap.insert({ResolvePtr(oldChild), ResolvePtr(newChild)});
        MapReplacedNodeDescendants(oldChild, newChild, replacedNodeMap);
    }
}

void EditorState::SnapshotAssetsForPie()
{
    mPieAssetSnapshots.clear();

    auto& assetMap = AssetManager::Get()->GetAssetMap();
    for (auto& kv : assetMap)
    {
        AssetStub* stub = kv.second;
        if (stub == nullptr || stub->mAsset == nullptr) continue;

        Asset* asset = stub->mAsset;
        if (!asset->IsLoaded()) continue;

        // Defensive: dangling stub->mAsset whose underlying memory was freed
        // and reused reads as non-null but with a null vtable pointer at
        // offset 0. IsLoaded() above is a plain byte read so it sneaks past,
        // then the virtual ShouldSnapshotForPie call dispatches to address 0
        // and takes the editor down on PIE entry. Skip those entries.
        void* vtablePtr = nullptr;
        std::memcpy(&vtablePtr, asset, sizeof(void*));
        if (vtablePtr == nullptr)
        {
            LogWarning("SnapshotAssetsForPie: skipping asset with null vtable (stub path='%s')",
                       stub->mPath.empty() ? "<unknown>" : stub->mPath.c_str());
            continue;
        }

        if (!asset->ShouldSnapshotForPie()) continue;

        Stream s;
        asset->SaveStream(s, Platform::Count);  // Writes header + body via base Asset::SaveStream.

        PieAssetSnapshot snap;
        char* data = s.GetData();
        uint32_t size = s.GetSize();
        snap.mBytes.assign(data, data + size);
        snap.mWasDirty = asset->GetDirtyFlag();
        mPieAssetSnapshots.emplace(asset, std::move(snap));
    }
}

void EditorState::RestoreAssetsFromPie()
{
    if (mPieAssetSnapshots.empty())
        return;

    // Build a set of live Asset* so we can skip any snapshot whose asset was
    // purged during PIE (would otherwise dereference a dangling pointer).
    std::unordered_map<Asset*, bool> liveAssets;
    auto& assetMap = AssetManager::Get()->GetAssetMap();
    liveAssets.reserve(assetMap.size());
    for (auto& kv : assetMap)
    {
        if (kv.second && kv.second->mAsset)
            liveAssets.emplace(kv.second->mAsset, true);
    }

    for (auto& kv : mPieAssetSnapshots)
    {
        Asset* asset = kv.first;
        PieAssetSnapshot& snap = kv.second;
        if (snap.mBytes.empty()) continue;
        if (liveAssets.find(asset) == liveAssets.end()) continue;

        Stream s((const char*)snap.mBytes.data(), (uint32_t)snap.mBytes.size());
        asset->LoadStream(s, Platform::Count);  // Reads header + body via base Asset::LoadStream.

        if (snap.mWasDirty) asset->SetDirtyFlag();
        else                asset->ClearDirtyFlag();
    }

    mPieAssetSnapshots.clear();
}

void EditorState::RequestBeginPlayInEditor()
{
    // Refuse re-entry if a progress modal is already running -- the user
    // hammered Alt+P while a previous transition is still in flight.
    if (mPlayInEditor || mBeginPieAtEndOfFrame || EditorProgress::IsActive())
        return;
    mBeginPieAtEndOfFrame = true;
}

void EditorState::RequestEndPlayInEditor()
{
    if (!mPlayInEditor || mEndPieAtEndOfFrame || EditorProgress::IsActive())
        return;
    mEndPieAtEndOfFrame = true;
}

void EditorState::RequestReloadAllScripts()
{
    if (mReloadScriptsAtEndOfFrame || EditorProgress::IsActive())
        return;
    mReloadScriptsAtEndOfFrame = true;
}

void EditorState::BeginPlayInEditor()
{
    if (mPlayInEditor)
        return;

    EditorExtras::OnBeforeSceneCapture();

    EditorProgress::Begin("Entering Play in Editor", "Preparing...");

    mPieAssetSnapshots.clear();

    GetDebugLogWindow()->OnPlayStarted();

    // Clear any stale Lua debugger pause/skip state left over from the
    // previous PIE run -- otherwise a "skip-once" armed by Continue last
    // time would silently swallow the first Debugger.Break/Snapshot of
    // this run, producing the "every other PIE skips" pattern.
    if (LuaDebugger::Get() != nullptr)
    {
        LuaDebugger::Get()->ResetTransientState();
    }

    mSavedEditorClearColor = Renderer::Get()->GetClearColor();
    Renderer::Get()->SetClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));

    SetSelectedNode(nullptr);
    SetSelectedAssetStub(nullptr);
    InspectObject(nullptr, true);

    ActionManager::Get()->ResetUndoRedo();

    // Save the current scene we want to play (and later restore)
    mPieEditSceneIdx = mEditSceneIndex;
    ShelveEditScene();

    // TODO-NODE: This is overkill since the root node of the scene should have been removed in ShelveEditScene()
    //   Maybe we just want to assert that the root node is null.
    GetWorld(0)->Clear();
    OCT_ASSERT(GetWorld(0)->GetRootNode() == nullptr);

    Renderer::Get()->EnableProxyRendering(false);
    mSavedGridEnabled = IsGridEnabled();
    if (mSavedGridEnabled)
    {
        EnableGrid(false);
    }

    if (!mPlayInGameWindow)
    {
        ShowEditorUi(false);

        // Un-maximize first so all rects/sizes are in the same coordinate space
        // regardless of whether we resize the window or switch it to fullscreen.
        mSavedWindowMaximized = SYS_IsWindowMaximized();
        if (mSavedWindowMaximized)
        {
            SYS_RestoreWindow();
        }

        SYS_GetWindowRect(mSavedWindowRect[0], mSavedWindowRect[1], mSavedWindowRect[2], mSavedWindowRect[3]);

        if (GetEngineConfig()->mFullscreen)
        {
            // AppSettings requests fullscreen — Play Full Screen should behave
            // like the packaged game would when started.
            mSavedFullscreenForPie = true;
            SYS_SetFullscreen(true);
        }
        else
        {
            // Resize the window to match the Game Preview resolution so UI widgets
            // render at the correct size regardless of the editor window dimensions.
            GamePreview* gp = GetGamePreview();
            if (gp != nullptr && gp->GetCurrentWidth() > 0 && gp->GetCurrentHeight() > 0)
            {
                int32_t chromeW = mSavedWindowRect[2] - (int32_t)GetEngineState()->mWindowWidth;
                int32_t chromeH = mSavedWindowRect[3] - (int32_t)GetEngineState()->mWindowHeight;
                int32_t outerW = (int32_t)gp->GetCurrentWidth() + chromeW;
                int32_t outerH = (int32_t)gp->GetCurrentHeight() + chromeH;

                // Center on the previous window position
                int32_t cx = mSavedWindowRect[0] + mSavedWindowRect[2] / 2;
                int32_t cy = mSavedWindowRect[1] + mSavedWindowRect[3] / 2;
                SYS_SetWindowRect(cx - outerW / 2, cy - outerH / 2, outerW, outerH);
            }
        }
    }

    SetEditorMode(EditorMode::Scene);

    mPlayInEditor = true;
    mHasEjectedOnce = false;

    if (mPlayInGameWindow)
    {
        mGamePreviewCaptured = true;
    }

    // Fake-Initialize the Game
    // W1: route through OctGameHooks (see Engine.h) so this still wires up
    // when the editor is built as PolyphaseEditor.dll.
    //OctPreInitialize();
    {
        const OctGameHooks& hooks = GetOctHooks();
        if (hooks.postInitialize) hooks.postInitialize();
    }

    // Capture mutable asset state BEFORE the play scene tree is cloned and
    // play-mode scripts can mutate shared assets (e.g. a Material's texture
    // slot via Lua). Restored in EndPlayInEditor.
    EditorProgress::SetStatus("Snapshotting assets...");
    SnapshotAssetsForPie();

    EditScene* editScene = GetEditScene(mPieEditSceneIdx);
    if (editScene != nullptr &&
        editScene->mRootNode != nullptr)
    {
        EditorProgress::SetStatus("Cloning scene...");
        NodePtr clonedRoot = editScene->mRootNode->Clone(true, false, true);
        CopyPersistentUuids(editScene->mRootNode.Get(), clonedRoot.Get());
        EditorProgress::SetStatus("Resolving node paths...");
        ResolveAllNodePathsRecursive(clonedRoot.Get());
        EditorProgress::SetStatus("Activating play world...");
        GetWorld(0)->SetRootNode(clonedRoot.Get());
    }

    // Fire OnPlayModeChanged(0 = Enter)
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr) hookMgr->FireOnPlayModeChanged(0);

    mBeginPieAtEndOfFrame = false;
    EditorProgress::End();
}

void EditorState::EndPlayInEditor()
{
    if (!mPlayInEditor)
        return;

    EditorProgress::Begin("Exiting Play in Editor", "Stopping...");

    mGamePreviewCaptured = false;
    INP_TrapCursor(false);
    INP_ShowCursor(true);
    INP_LockCursor(false);

    glm::mat4 cameraTransform(1);
    if (GetWorld(0)->GetActiveCamera())
    {
        cameraTransform = GetWorld(0)->GetActiveCamera()->GetTransform();
    }

    EditorProgress::SetStatus("Destroying scene nodes...");
    GetWorld(0)->DestroyRootNode();
    GetTimerManager()->ClearAllTimers();

    // Requests the game sent are still queued or downloading, and their callbacks
    // point at the nodes that were just destroyed.
    Http::CancelAll(true);

    EditorProgress::SetStatus("Stopping audio...");
    AudioManager::StopAllSounds();

    if (!NetIsLocal())
    {
        NetworkManager::Get()->Disconnect();
    }

    // Fake Shutdown
    // W1: route through OctGameHooks (see Engine.h).
    {
        const OctGameHooks& hooks = GetOctHooks();
        if (hooks.preShutdown)  hooks.preShutdown();
        if (hooks.postShutdown) hooks.postShutdown();
    }

    SetSelectedNode(nullptr);
    SetSelectedAssetStub(nullptr);
    InspectObject(nullptr, true);

    ActionManager::Get()->ResetUndoRedo();

    Renderer::Get()->EnableProxyRendering(true);
    if (mSavedGridEnabled)
    {
        EnableGrid(true);
    }

    if (!mPlayInGameWindow)
    {
        ShowEditorUi(true);

        // If BeginPie put us in fullscreen for AppSettings.Fullscreen, drop
        // out of fullscreen before touching the window rect.
        if (mSavedFullscreenForPie)
        {
            SYS_SetFullscreen(false);
            mSavedFullscreenForPie = false;
        }
        // Restore the window to its original size
        if (mSavedWindowRect[2] > 0 && mSavedWindowRect[3] > 0)
        {
            SYS_SetWindowRect(mSavedWindowRect[0], mSavedWindowRect[1], mSavedWindowRect[2], mSavedWindowRect[3]);
        }
        if (mSavedWindowMaximized)
        {
            SYS_MaximizeWindow();
            mSavedWindowMaximized = false;
        }
    }
    Renderer::Get()->SetClearColor(mSavedEditorClearColor);

    mPlayInEditor = false;
    mPlayInGameWindow = false;
    mEjected = false;
    mPaused = false;
    mEndPieAtEndOfFrame = false;

    EditorProgress::SetStatus("Collecting Lua garbage...");
    ScriptUtils::GarbageCollect();

    // Transient runtime textures owned by play-mode nodes/scripts have now
    // been destroyed (DestroyRootNode + game-shutdown hooks + Lua GC).
    // ASSET_LIVE_REF_TRACKING has nulled their back-refs inside any shared
    // Material assets. Re-apply the pre-PIE snapshot to restore those refs
    // (and any other script-driven mutations) before the editor scene reads
    // them again.
    EditorProgress::SetStatus("Restoring asset snapshots...");
    RestoreAssetsFromPie();

    // Restore the scene we were working on
    EditorProgress::SetStatus("Reopening edit scene...");
    OpenEditScene(mPieEditSceneIdx);

    if (GetWorld(0)->GetActiveCamera())
    {
        GetWorld(0)->GetActiveCamera()->SetTransform(cameraTransform);
    }

    // Fire OnPlayModeChanged(1 = Exit)
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr) hookMgr->FireOnPlayModeChanged(1);

    EditorProgress::End();
}

void EditorState::EjectPlayInEditor()
{
    if (mPlayInEditor &&
        !mEjected)
    {
        SetSelectedNode(nullptr);

        // Get the game's active camera. This should return the camera spawned in game, and not the editor camera,
        // as long as we get it here and not once mEjected has been set.
        Camera3D* activeCam = GetWorld(0)->GetActiveCamera();

        if (!mHasEjectedOnce && activeCam)
        {
            mEditorCamera->SetTransform(activeCam->GetTransform());
        }

        mGamePreviewCaptured = false;
        INP_TrapCursor(false);
        INP_ShowCursor(true);
        INP_LockCursor(false);

        ShowEditorUi(true);
        mEjected = true;
        mHasEjectedOnce = true;

        // Fire OnPlayModeChanged(2 = Eject)
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnPlayModeChanged(2);
    }
}

void EditorState::InjectPlayInEditor()
{
    if (mPlayInEditor &&
        mEjected)
    {
        SetSelectedNode(nullptr);

        ShowEditorUi(false);
        mEjected = false;

        // Re-capture cursor if in game window mode
        if (mPlayInGameWindow)
        {
            mGamePreviewCaptured = true;
        }
    }
}

void EditorState::SetPlayInEditorPaused(bool paused)
{
    mPaused = paused;

    if (paused && mGamePreviewCaptured)
    {
        mGamePreviewCaptured = false;
        INP_TrapCursor(false);
    }
}

bool EditorState::IsPlayInEditorPaused()
{
    return mPaused;
}

void EditorState::SetNodePropertySelect(bool enable, int32_t index, const std::string& propName)
{
    GetEditorState()->mNodePropertySelect = true;
    GetEditorState()->mNodePropertySelectIndex = index;
    GetEditorState()->mNodePropertySelectName = propName;
}

void EditorState::ClearNodePropertySelect()
{
    GetEditorState()->mNodePropertySelect = false;
    GetEditorState()->mNodePropertySelectIndex = 0;
    GetEditorState()->mNodePropertySelectName = "";
}

void EditorState::AssignNodePropertySelect(Node* targetNode)
{
    Node* inspNode = GetEditorState()->GetInspectedNode();
    int32_t targetIdx = GetEditorState()->mNodePropertySelectIndex;
    const std::string& targetName = GetEditorState()->mNodePropertySelectName;

    if (inspNode)
    {
        std::vector<Property> props;
        inspNode->GatherProperties(props);
        Property* prop = nullptr;
        for (uint32_t i = 0; i < props.size(); ++i)
        {
            if (props[i].mName == targetName)
            {
                prop = &props[i];
                break;
            }
        }

        bool valid = true;

        if (inspNode && inspNode->Is("Spline3D") && targetNode != nullptr)
        {
            if (targetName == "Camera") valid = targetNode->Is("Camera3D");
            else if (targetName == "Static Mesh") valid = targetNode->Is("StaticMesh3D");
            else if (targetName == "Skeletal Mesh") valid = targetNode->Is("SkeletalMesh3D");
            else if (targetName == "Particle") valid = targetNode->Is("Particle3D");
            else if (targetName == "Point Light") valid = targetNode->Is("PointLight3D");
            else if (targetName == "Audio") valid = targetNode->Is("Audio3D");
            else if (targetName == "Point Speed Target") valid = targetNode->GetName().rfind("point", 0) == 0;
        }

        if (valid && prop && prop->mExtra && prop->mExtra->GetType() == DatumType::String)
        {
            const std::string& typeName = prop->mExtra->GetString();
            if (!typeName.empty() && targetNode != nullptr)
            {
                valid = targetNode->Is(typeName.c_str());
            }
        }

        if (valid)
        {
            ActionManager::Get()->EXE_EditProperty(inspNode, PropertyOwnerType::Node, targetName, targetIdx, targetNode);
        }
    }

    GetEditorState()->ClearNodePropertySelect();
}

Camera3D* EditorState::GetEditorCamera()
{
    return mEditorCamera.Get();
}

void EditorState::ToggleEditorCameraProjection()
{
    if (mEditorCamera == nullptr)
        return;

    ProjectionMode newMode = (mEditorCamera->GetProjectionMode() == ProjectionMode::ORTHOGRAPHIC) ? ProjectionMode::PERSPECTIVE : ProjectionMode::ORTHOGRAPHIC;
    mEditorCamera->SetProjectionMode(newMode);

    ApplyEditorCameraSettings();
}

void EditorState::ApplyEditorCameraSettings()
{
    if (mEditorCamera == nullptr)
        return;

    // Update near / far planes
    if (mEditorCamera->GetProjectionMode() == ProjectionMode::PERSPECTIVE)
    {
        mEditorCamera->SetNearZ(mPerspectiveNearZ);
        mEditorCamera->SetFarZ(mPerspectiveFarZ);
        mEditorCamera->SetFieldOfView(mPerspectiveFov);
    }
    else
    {
        mEditorCamera->SetNearZ(mOrthoNearZ);
        mEditorCamera->SetFarZ(mOrthoFarZ);
        mEditorCamera->SetFieldOfView(mOrthoWidth);
    }
}

// ---------- Camera bookmarks ----------

static std::string GetActiveSceneBookmarkKey(EditorState* state)
{
    EditScene* es = state->GetEditScene();
    if (es == nullptr) return std::string();
    Scene* scene = es->mSceneAsset.Get<Scene>();
    if (scene == nullptr) return std::string();
    return scene->GetName();
}

const EditorCameraBookmarkArray* EditorState::GetActiveSceneCameraBookmarks() const
{
    std::string key = GetActiveSceneBookmarkKey(const_cast<EditorState*>(this));
    if (key.empty()) return nullptr;
    auto it = mCameraBookmarks.find(key);
    return it == mCameraBookmarks.end() ? nullptr : &it->second;
}

EditorCameraBookmarkArray* EditorState::GetOrCreateActiveSceneCameraBookmarks()
{
    std::string key = GetActiveSceneBookmarkKey(this);
    if (key.empty()) return nullptr;
    return &mCameraBookmarks[key];
}

void EditorState::SaveCameraBookmark(int32_t slot)
{
    if (slot < 0 || slot >= kEditorCameraBookmarkSlotCount)
        return;
    if (mEditorCamera == nullptr)
        return;

    EditorCameraBookmarkArray* arr = GetOrCreateActiveSceneCameraBookmarks();
    if (arr == nullptr)
    {
        LogWarning("Save the scene before placing camera bookmarks (no active scene asset).");
        return;
    }

    EditorCameraBookmark& bm = (*arr)[slot];
    bm.mValid          = true;
    bm.mPosition       = mEditorCamera->GetWorldPosition();
    bm.mRotation       = mEditorCamera->GetWorldRotationQuat();
    bm.mProjectionMode = mEditorCamera->GetProjectionMode();
    bm.mPerspectiveNearZ = mPerspectiveNearZ;
    bm.mPerspectiveFarZ  = mPerspectiveFarZ;
    bm.mPerspectiveFov   = mPerspectiveFov;
    bm.mOrthoNearZ       = mOrthoNearZ;
    bm.mOrthoFarZ        = mOrthoFarZ;
    bm.mOrthoWidth       = mOrthoWidth;
    bm.mFocalDistance    = (mViewport3D != nullptr) ? mViewport3D->GetFocalDistance() : 10.0f;

    LogDebug("Saved camera bookmark %d", slot == 9 ? 0 : (slot + 1));
}

void EditorState::RestoreCameraBookmark(int32_t slot)
{
    if (slot < 0 || slot >= kEditorCameraBookmarkSlotCount)
        return;
    if (mEditorCamera == nullptr)
        return;

    const EditorCameraBookmarkArray* arr = GetActiveSceneCameraBookmarks();
    if (arr == nullptr || !(*arr)[slot].mValid)
    {
        LogDebug("No camera bookmark %d", slot == 9 ? 0 : (slot + 1));
        return;
    }

    const EditorCameraBookmark& bm = (*arr)[slot];

    // Apply projection params + projection mode before re-applying settings
    // so ApplyEditorCameraSettings picks the right branch.
    mPerspectiveNearZ = bm.mPerspectiveNearZ;
    mPerspectiveFarZ  = bm.mPerspectiveFarZ;
    mPerspectiveFov   = bm.mPerspectiveFov;
    mOrthoNearZ       = bm.mOrthoNearZ;
    mOrthoFarZ        = bm.mOrthoFarZ;
    mOrthoWidth       = bm.mOrthoWidth;

    mEditorCamera->SetProjectionMode(bm.mProjectionMode);
    ApplyEditorCameraSettings();

    mEditorCamera->SetWorldPosition(bm.mPosition);
    mEditorCamera->SetWorldRotation(bm.mRotation);

    if (mViewport3D != nullptr)
    {
        mViewport3D->SetFocalDistance(bm.mFocalDistance);
    }

    LogDebug("Restored camera bookmark %d", slot == 9 ? 0 : (slot + 1));
}

bool EditorState::HasCameraBookmark(int32_t slot) const
{
    if (slot < 0 || slot >= kEditorCameraBookmarkSlotCount)
        return false;

    const EditorCameraBookmarkArray* arr = GetActiveSceneCameraBookmarks();
    if (arr == nullptr) return false;
    return (*arr)[slot].mValid;
}


void EditorState::LoadStartupScene()
{
    Scene* scene = nullptr;
    std::string startupSceneName = GetEngineConfig()->mDefaultEditorScene;

    // Priority 1: Config.ini DefaultEditorScene
    if (startupSceneName != "")
    {
        scene = LoadAsset<Scene>(startupSceneName);
    }

    // Priority 2: Addon projects load SC_Addon
    if (scene == nullptr)
    {
        const std::string& projDir = GetEngineState()->mProjectDirectory;
        std::string packageJsonPath = projDir + "package.json";
        PackageJsonData pkgData;
        std::string pkgError;
        if (AddonCreator::ReadPackageJson(packageJsonPath, pkgData, pkgError))
        {
            if (pkgData.mType == "addon")
            {
                scene = LoadAsset<Scene>("SC_Addon");
            }
        }
    }

    // Priority 3: Fallback to FindDefaultScene (SC_Default / SC_Main)
    if (scene == nullptr)
    {
        AssetStub* defaultScene = AssetManager::Get()->FindDefaultScene();
        if (defaultScene != nullptr)
        {
            scene = LoadAsset<Scene>(defaultScene->mName);
        }
    }

    if (scene != nullptr)
    {
        ActionManager::Get()->OpenScene(scene);
    }
}

Node* EditorState::GetSelectedNode()
{
    return (mSelectedNodes.size() > 0) ?
        mSelectedNodes.back() :
        nullptr;
}

Widget* EditorState::GetSelectedWidget()
{
    Node* selNode = GetSelectedNode();
    Widget* selWidget = selNode ? selNode->As<Widget>() : nullptr;

    return selWidget;
}

const std::vector<Node*>& EditorState::GetSelectedNodes()
{
    return mSelectedNodes;
}

bool EditorState::IsNodeSelected(Node* node)
{
    for (uint32_t i = 0; i < mSelectedNodes.size(); ++i)
    {
        if (mSelectedNodes[i] == node)
        {
            return true;
        }
    }
    return false;
}

void EditorState::DeselectNode(Node* node)
{
    bool erased = false;
    for (uint32_t i = 0; i < mSelectedNodes.size(); ++i)
    {
        if (mSelectedNodes[i] == node)
        {
            mSelectedNodes.erase(mSelectedNodes.begin() + i);
            erased = true;
            break;
        }
    }

    if (erased && !IsShuttingDown())
    {
        ActionManager::Get()->OnSelectedNodeChanged();
    }
}

int32_t EditorState::GetSelectedInstance()
{
    return mSelectedInstance;
}

void EditorState::SetSelectedInstance(int32_t instance)
{
    mSelectedInstance = instance;
}

Node* EditorState::GetSubSceneDefaultTree(Scene* src)
{
    if (src == nullptr)
        return nullptr;

    auto it = mInspectorDefaultCache.find(src);
    if (it != mInspectorDefaultCache.end() && it->second.IsValid())
    {
        return it->second.Get();
    }

    NodePtr root = src->Instantiate();
    if (root == nullptr)
        return nullptr;

    Node* raw = root.Get();
    mInspectorDefaultCache[src] = std::move(root);
    return raw;
}

void EditorState::InvalidateSubSceneDefaultCache(Scene* src)
{
    if (src == nullptr)
    {
        for (auto& kv : mInspectorDefaultCache)
        {
            if (kv.second != nullptr)
                kv.second->Destroy();
        }
        mInspectorDefaultCache.clear();
    }
    else
    {
        auto it = mInspectorDefaultCache.find(src);
        if (it != mInspectorDefaultCache.end())
        {
            if (it->second != nullptr)
                it->second->Destroy();
            mInspectorDefaultCache.erase(it);
        }
    }
}

// Same pure-structural walk that BuildDescendantPath in Utilities.cpp does.
static bool InspectorBuildDescendantPath(Node* current, Node* target, std::string& outPath)
{
    if (current == nullptr || target == nullptr)
        return false;
    for (uint32_t i = 0; i < current->GetNumChildren(); ++i)
    {
        Node* child = current->GetChild(i);
        if (child == target) { outPath = child->GetName(); return true; }
        std::string sub;
        if (InspectorBuildDescendantPath(child, target, sub))
        {
            outPath = child->GetName() + "/" + sub;
            return true;
        }
    }
    return false;
}

// Locate the default counterpart for a sub-scene-linked node by walking up
// to the sub-root, looking up the cached default tree, and resolving the
// relative path. Returns nullptr if the node isn't part of a sub-scene
// instance or no counterpart exists in the source Scene.
static Node* FindDefaultCounterpart(EditorState* state, Node* node)
{
    if (node == nullptr || state == nullptr)
        return nullptr;
    if (!node->IsSceneLinked(false) && !node->IsSceneLinkedChild(false))
        return nullptr;

    Node* subRoot = node->GetSubRoot();
    if (subRoot == nullptr)
        return nullptr;

    Scene* src = subRoot->GetScene();
    if (src == nullptr)
        return nullptr;

    Node* defaultRoot = state->GetSubSceneDefaultTree(src);
    if (defaultRoot == nullptr)
        return nullptr;

    if (node == subRoot)
        return defaultRoot;

    std::string path = FindRelativeNodePath(subRoot, node);
    if (path.empty())
    {
        InspectorBuildDescendantPath(subRoot, node, path);
    }

    const uint64_t key = GetSubSceneNodeKey(subRoot, node);
    if (path.empty() && key == 0)
        return nullptr;

    return FindSubSceneNode(defaultRoot, key, path);
}

bool EditorState::IsPropertyOverridden(Node* node, const std::string& propName)
{
    // Where an instance sits and what it is called are set by the scene that places it.
    if (node != nullptr && node->IsSceneLinked(false) &&
        (propName == "Name" || propName == "Position" || propName == "Rotation"))
    {
        return false;
    }

    Node* defaultNode = FindDefaultCounterpart(this, node);
    if (defaultNode == nullptr)
        return false;

    std::vector<Property> liveProps;
    node->GatherProperties(liveProps);
    Property* liveProp = FindProperty(liveProps, propName);
    if (liveProp == nullptr)
        return false;

    std::vector<Property> defProps;
    defaultNode->GatherProperties(defProps);
    Property* defProp = FindProperty(defProps, propName);
    if (defProp == nullptr)
    {
        // Property exists on live node but not on default — treat as override.
        return true;
    }

    return *liveProp != *defProp;
}

void EditorState::RevertPropertyToSource(Node* node, const std::string& propName)
{
    Node* defaultNode = FindDefaultCounterpart(this, node);
    if (defaultNode == nullptr)
        return;

    std::vector<Property> defProps;
    defaultNode->GatherProperties(defProps);
    Property* defProp = FindProperty(defProps, propName);
    if (defProp == nullptr)
        return;

    // Route through ActionManager so the revert is undoable. We send one
    // cell at a time — construct a 1-count Datum holding defProp[i].
    PropertyOwnerType ownerType = PropertyOwnerType::Node;
    for (uint32_t i = 0; i < defProp->GetCount(); ++i)
    {
        Datum cell;
        cell.SetType(defProp->GetType());
        cell.SetCount(1);
        cell.SetValue(defProp->GetValue(i), 0, 1);
        ActionManager::Get()->EXE_EditProperty(node, ownerType, propName, i, cell);
    }
}

void CacheEditSceneLinkedProps(EditScene& editScene)
{
    editScene.mLinkedSceneProps.clear();

    // GatherNonDefaultProperties / GatherSubSceneOverrides instantiate the
    // linked scene, and Scene::Instantiate pumps editor frames. Build the
    // list in a local and only write it back once the walk is finished, so
    // nothing in a pumped frame can reallocate the vector out from under a
    // LinkedSceneProps& we're still filling in.
    std::vector<LinkedSceneProps> gathered;

    auto saveSceneLinkedProps = [&](Node* node) -> bool
    {
        if (node->IsSceneLinked())
        {
            Scene* linkedScene = node->GetScene();
            if (linkedScene != nullptr)
            {
                // The gather below can pump editor frames; keep the node
                // alive for the duration so its external Property data can't
                // be freed while we're reading through it.
                NodePtr nodeRef = ResolvePtr(node);

                LinkedSceneProps linkedSceneProps;
                linkedSceneProps.mNode = node;

                // One default instance for the root props and every child
                // override (see Scene::AddNodeDef).
                NodePtr defaultRoot = linkedScene->Instantiate();
                GatherNonDefaultProperties(node, linkedSceneProps.mProps, defaultRoot);

                // Cache subscene overrides of child nodes
                Node* sceneRoot = node;
                for (uint32_t i = 0; i < sceneRoot->GetNumChildren(); ++i)
                {
                    Node* child = sceneRoot->GetChild(i);
                    GatherSubSceneOverrides(child, sceneRoot, linkedSceneProps.mSubSceneOverrides, defaultRoot.Get());
                }

                RecordNodePaths(node, linkedSceneProps.mProps);

                gathered.push_back(std::move(linkedSceneProps));
            }

            return false;
        }

        return true;
    };

    if (editScene.mRootNode != nullptr)
    {
        editScene.mRootNode->Traverse(saveSceneLinkedProps);
    }

    editScene.mLinkedSceneProps = std::move(gathered);
}

void EditorState::OpenEditScene(Scene* scene)
{
    if (IsInsideProgressPump())
        return;

    int32_t editSceneIdx = -1;
    EditScene* editScene = nullptr;

    // Allow opening multiple null scenes.
    if (scene != nullptr)
    {
        for (uint32_t i = 0; i < mEditScenes.size(); ++i)
        {
            if (mEditScenes[i].mSceneAsset == scene)
            {
                editScene = &mEditScenes[i];
                editSceneIdx = (int32_t)i;
                break;
            }
        }
    }

    if (editScene == nullptr)
    {
        // Instantiate BEFORE registering the EditScene entry.
        //
        // Scene::Instantiate's loop calls EditorProgress::Step every 32 nodes,
        // which can fire a Pump frame mid-build (the throttle window opens
        // wider whenever the most recent prior Pump was a while ago -- e.g.
        // after LoadProject's Discover phase, the next Pump inside this
        // Instantiate is unthrottled). That Pump runs EditorImguiDraw, which
        // renders the scene tab bar. The tab bar's "user clicked a different
        // tab" detection (EditorImgui.cpp:9224 -- `!sceneJustChanged &&
        // openedTab != activeSceneIdx`) fires when:
        //   - mEditSceneIndex is still -1 (or stale) for this open,
        //   - but the half-built EditScene entry is visible as the only tab,
        //   - so ImGui auto-activates it and openedTab becomes 0.
        // That triggers a reentrant OpenEditScene(0) which sets mEditSceneIndex
        // to 0 and SetRootNodes from the still-null mRootNode. When our own
        // OpenEditScene(idx) below then runs ShelveEditScene, it reads the
        // world's (null) root back into mRootNode -- erasing the tree we just
        // built. Result: tab visible, hierarchy empty.
        //
        // Building the tree off-list first and only push_back-ing once the
        // EditScene fields are final closes the reentrancy window.
        NodePtr instantiatedRoot;
        if (scene != nullptr)
        {
            instantiatedRoot = scene->Instantiate();
        }

        mEditScenes.push_back(EditScene());
        EditScene& newEditScene = mEditScenes.back();
        newEditScene.mSceneAsset = scene;
        newEditScene.mRootNode = instantiatedRoot;
        newEditScene.mCameraTransform = glm::translate(glm::vec3(0.0f, 2.5f, 10.0f));

        editScene = &newEditScene;
        editSceneIdx = int32_t(mEditScenes.size()) - 1;

        CacheEditSceneLinkedProps(*editScene);
    }

    OCT_ASSERT(editScene != nullptr);
    OCT_ASSERT(editSceneIdx != -1);

    OpenEditScene(editSceneIdx);

    // Scan the freshly-instantiated tree for wrong-type widget asset refs
    // (the import-clash modal stops *new* collisions, but already-saved
    // scenes can still carry them). Surfaces a modal to let the user
    // rebind or clear each bad slot.
    if (editScene->mRootNode.Get() != nullptr)
    {
        AssetFixupModal::Get()->ScanWidgetTree(editScene->mRootNode.Get());
    }

    // Fire OnSceneOpen hook
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr)
    {
        const char* sceneName = scene ? scene->GetName().c_str() : "";
        hookMgr->FireOnSceneOpen(sceneName);
    }

    // Track in recent scenes
    if (scene != nullptr)
    {
        AddRecentScene(scene->GetName());
    }
}

void EditorState::OpenEditScene(int32_t idx)
{
    // Lock scene open/close during PIE
    if (mPlayInEditor)
        return;

    if (IsInsideProgressPump())
        return;

    // A linked scene may have been edited in the tab being left.
    InvalidateSubSceneDefaultCache();
    SubSceneOverrides::Invalidate();

    // Shelve whatever we are working on.
    ShelveEditScene();
    
    if (GetWorld(0)->GetRootNode() != nullptr)
    {
        LogWarning("Destroying nodes without associated EditScene.");
        GetWorld(0)->DestroyRootNode();
    }

    if (idx >= 0 && idx < int32_t(mEditScenes.size()))
    {
        std::vector<NodePtr> nodesWithNodeRefs;
        std::unordered_map<NodePtr, NodePtr> replacedNodeMap;
        bool nodesReplaced = false;

        const EditScene& editScene = mEditScenes[idx];
        mEditSceneIndex = idx;
        std::vector<Camera3D*> cams;

        GetWorld(0)->SetRootNode(editScene.mRootNode.Get()); // could be nullptr.
		Camera3D* activeCam =  GetWorld(0)->GetMainCamera(); // Ensure active camera is valid.
        if (activeCam) {
            GetEditorCamera()->SetTransform(activeCam->GetTransform());
        }
        else {
            GetEditorCamera()->SetTransform(editScene.mCameraTransform);
        }
        auto findExistingNodeProps = [&](Node* node) -> bool
        {
            std::vector<Property> props;
            node->GatherProperties(props);

            for (auto& prop : props)
            {
                if (IsNodeDatumType(prop.GetType()) &&
                    prop.GetCount() > 0 &&
                    prop.GetNode() != nullptr)
                {
                    nodesWithNodeRefs.push_back(ResolvePtr(node));
                    break;
                }
            }

            return true;
        };

        // Reinstantiate scene-linked nodes
        auto respawnSceneLinks = [&](Node* node) -> bool
        {
            if (node->IsSceneLinked())
            {
                const std::vector<Property>* nonDefProps = nullptr;
                const std::vector<SubSceneOverride>* subSceneOverrides = nullptr;

                for (uint32_t i = 0; i < editScene.mLinkedSceneProps.size(); ++i)
                {
                    if (editScene.mLinkedSceneProps[i].mNode == node)
                    {
                        nonDefProps = &editScene.mLinkedSceneProps[i].mProps;
                        subSceneOverrides = &editScene.mLinkedSceneProps[i].mSubSceneOverrides;

                        break;
                    }
                }

                // Replace this scene-linked node with a newly instantiated version
                // to make sure we grab new changes that have been made to the scene.
                NodePtr newNode = node->GetScene()->Instantiate(); // node->Clone(true);
                // The replacement is the same instance, not a new one.
                newNode->SetPersistentUuid(node->GetPersistentUuid());
                Node* parent = node->GetParent();
                int32_t nodeIdx = parent->FindChildIndex(node);

                // Preserve transient status
                // Doing this because in Navi, we can load transient neighbor cells to give
                // use some reference when editing a cell.
                bool transient = node->IsTransient();

                replacedNodeMap.insert({ResolvePtr(node), newNode});
                MapReplacedNodeDescendants(node, newNode.Get(), replacedNodeMap);
                node->Detach();

                parent->AddChild(newNode.Get(), nodeIdx);

                // Copy non-default props.
                if (nonDefProps != nullptr)
                {
                    const std::vector<Property>& srcProps = *nonDefProps;
                    std::vector<Property> dstProps;
                    newNode->GatherProperties(dstProps);
                    CopyPropertyValues(dstProps, srcProps);

                    if (newNode->GetScript())
                    {
                        dstProps.clear();
                        newNode->GatherProperties(dstProps);
                        CopyPropertyValues(dstProps, srcProps);

                        std::vector<Property>& scriptProps = newNode->GetScript()->GetScriptProperties();

                        // Manually copy node path extras to ScriptProps
                        for (uint32_t p = 0; p < srcProps.size(); ++p)
                        {
                            if (IsNodeDatumType(srcProps[p].mType) &&
                                srcProps[p].mExtra != nullptr)
                            {
                                Property* dstProp = FindProperty(scriptProps, srcProps[p].mName);
                                if (dstProp)
                                {
                                    dstProp->DestroyExtraData();
                                    dstProp->CreateExtraData();
                                    *dstProp->mExtra = *srcProps[p].mExtra;
                                }
                            }
                        }
                    }
                }

                if (subSceneOverrides != nullptr)
                {
                    for (auto& over : *subSceneOverrides)
                    {
                        ApplySubSceneOverride(newNode.Get(), over);
                    }
                }

                newNode->SetTransient(transient);
            }

            return true;
        };

        if (editScene.mRootNode != nullptr)
        {
            editScene.mRootNode->Traverse(findExistingNodeProps);
            editScene.mRootNode->Traverse(respawnSceneLinks);

            // Go through all existing nodes with node props.
            // For each node prop, if the node is in the replacement map,
            // replace it with the new node.
            for (auto& nodeWithRefs : nodesWithNodeRefs)
            {
                std::vector<Property> props;
                nodeWithRefs->GatherProperties(props);

                for (auto& prop : props)
                {
                    if (IsNodeDatumType(prop.GetType()))
                    {
                        for (uint32_t nodeIdx = 0; nodeIdx < prop.GetCount(); ++nodeIdx)
                        {
                            if (prop.GetNode(nodeIdx) != nullptr)
                            {
                                auto it = replacedNodeMap.find(prop.GetNode(nodeIdx).Lock());
                                if (it != replacedNodeMap.end())
                                {
                                    prop.SetNode(it->second, nodeIdx);
                                }
                            }
                        }
                    }
                }
            }

            // Destroy the old nodes.
            for (auto it : replacedNodeMap)
            {
                it.first->Destroy();
            }
            nodesReplaced = !replacedNodeMap.empty();
            replacedNodeMap.clear();

            ResolveAllNodePathsRecursive(editScene.mRootNode.Get());

            if (editScene.mRootNode->IsNode3D())
                GetEditorState()->SetEditorMode(EditorMode::Scene3D);
            else if (editScene.mRootNode->IsWidget())
                GetEditorState()->SetEditorMode(EditorMode::Scene2D);
        }

        // The tab's undo history comes back with it, unless linked scenes were
        // re-instantiated above: its actions would point at the destroyed nodes.
        ActionManager::Get()->ResetUndoRedo();
        if (nodesReplaced)
            ActionManager::Get()->DiscardStashedUndoRedo(mEditScenes[idx]);
        else
            ActionManager::Get()->RestoreUndoRedo(mEditScenes[idx]);
    }
}

void EditorState::CloseEditScene(int32_t idx)
{
    // Lock scene open/close during PIE
    if (mPlayInEditor)
        return;

    if (IsInsideProgressPump())
        return;

    // The cached default trees may reference sub-scene assets that go out
    // of scope as scenes close; drop them all and let the next inspector
    // probe rebuild what it needs.
    InvalidateSubSceneDefaultCache();

    if (idx >= 0 && idx < int32_t(mEditScenes.size()))
    {
        // Fire OnSceneClose hook before destroying
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr)
        {
            Scene* scene = mEditScenes[idx].mSceneAsset.Get<Scene>();
            const char* sceneName = scene ? scene->GetName().c_str() : "";
            hookMgr->FireOnSceneClose(sceneName);
        }

        if (idx == mEditSceneIndex)
        {
            // Is this the active EditScene? If so, shelve it first.
            ShelveEditScene();
        }

        ActionManager::Get()->DiscardStashedUndoRedo(mEditScenes[idx]);

        // Destroy the root node
        if (mEditScenes[idx].mRootNode)
        {
            mEditScenes[idx].mRootNode->Destroy();
        }

        // Remove this EditScene entry.
        mEditScenes.erase(mEditScenes.begin() + idx);

        // If we removed an editscene below the active editscene, we need to adjust the active editscene index.
        if (idx < mEditSceneIndex)
        {
            --mEditSceneIndex;
        }

        // If that was the active edit scene, then load the next one it's place.
        if (mEditSceneIndex == -1 && 
            mEditScenes.size() > 0)
        {
            if (idx >= int32_t(mEditScenes.size()))
            {
                idx = int32_t(mEditScenes.size() - 1);
            }

            OpenEditScene(idx);
        }

#if 0
        // Do we want to always have a scene open?
        if (mEditScenes.size() == 0)
        {
            // Open a blank edit scene.
            OpenEditScene(nullptr);
        }
#endif
    }
}

//void EditorState::OpenDefaultEditScene()
//{
//    // The scene isn't open yet,
//    mEditScenes.push_back(EditScene());
//    EditScene& newEditScene = mEditScenes.back();
//    newEditScene.mCameraTransform = glm::mat4(1);
//
//    OpenEditScene(int32_t(mEditScenes.size()) - 1);
//}

// Not an entry point -- only ever called as a step of OpenEditScene /
// CloseEditScene / EndPlayInEditor, which do the reentrancy check themselves.
// It must never bail out early: its callers destroy the world root right
// after, and skipping the shelve orphans that tree ("Destroying nodes without
// associated EditScene") and leaves the EditScene holding a freed root.
void EditorState::ShelveEditScene()
{
    if (mEditSceneIndex >= 0)
    {
        EditScene& editScene = mEditScenes[mEditSceneIndex];
        editScene.mRootNode = GetWorld(0)->GetRootNodePtr();
        editScene.mCameraTransform = GetEditorCamera()->GetTransform();
        GetWorld(0)->SetRootNode(nullptr);

        CacheEditSceneLinkedProps(editScene);

        GetEditorState()->SetSelectedNode(nullptr);

        mEditSceneIndex = -1;

        ActionManager::Get()->StashUndoRedo(editScene);
        ActionManager::Get()->ResetUndoRedo();
    }
}

EditScene* EditorState::GetEditScene(int32_t idx)
{
    EditScene* ret = nullptr;

    if (idx == -1)
    {
        // -1 means the current edit scene index.
        idx = mEditSceneIndex;
    }

    if (idx >= 0 &&
        idx < int32_t(mEditScenes.size()))
    {
        ret = &mEditScenes[idx];
    }

    return ret;
}

void EditorState::CloseAllEditScenes()
{
    while (mEditScenes.size() > 0)
    {
        CloseEditScene(0);
    }
}

void EditorState::EnsureActiveScene()
{
    if (!IsPlayingInEditor() && 
        GetEditorState()->GetEditScene() == nullptr)
    {
        // Save whatever is in the world and move it to the new scene.
        // For instance, the user has no open editscene, but spawns a Node3D.
        Node* curWorldRoot = GetWorld(0)->GetRootNode();
        GetWorld(0)->SetRootNode(nullptr);

        GetEditorState()->OpenEditScene(nullptr);

        GetWorld(0)->SetRootNode(curWorldRoot);
    }
}

void EditorState::ShowEditorUi(bool show)
{
    mUiEnabled = show;
}

Asset* EditorState::GetSelectedAsset()
{
    return  mSelectedAssetStub ? mSelectedAssetStub->mAsset : nullptr;
}

AssetStub* EditorState::GetSelectedAssetStub()
{
    return mSelectedAssetStub;
}

ControlMode EditorState::GetControlMode()
{
    return mControlMode;
}

glm::vec3 EditorState::GetTransformLockVector(TransformLock lock)
{
    glm::vec3 ret = glm::vec3(1.0, 1.0, 1.0);

    switch (lock)
    {
    case TransformLock::AxisX: ret = glm::vec3(1.0f, 0.0f, 0.0f); break;
    case TransformLock::AxisY: ret = glm::vec3(0.0f, 1.0f, 0.0f); break;
    case TransformLock::AxisZ: ret = glm::vec3(0.0f, 0.0f, 1.0f); break;
    case TransformLock::PlaneYZ: ret = glm::vec3(0.0f, 1.0f, 1.0f); break;
    case TransformLock::PlaneXZ: ret = glm::vec3(1.0f, 0.0f, 1.0f); break;
    case TransformLock::PlaneXY: ret = glm::vec3(1.0f, 1.0f, 0.0f); break;
    default: ret = glm::vec3(1.0, 1.0, 1.0); break;
    }

    return ret;
}

void EditorState::SetTransformLock(TransformLock lock)
{
    static Line lineX = Line({ 0,0,0 }, { 10, 0, 0 }, { 1.0f, 0.4f, 0.4f, 1.0f }, -1.0f);
    static Line lineY = Line({ 0,0,0 }, { 0, 10, 0 }, { 0.4f, 1.0f ,0.4f, 1.0f }, -1.0f);
    static Line lineZ = Line({ 0,0,0 }, { 0, 0, 10 }, { 0.4f, 0.4f, 1.0f, 1.0f }, -1.0f);

    mTransformLock = lock;

    World* world = GetWorld(0);

    if (world != nullptr)
    {
        world->RemoveLine(lineX);
        world->RemoveLine(lineY);
        world->RemoveLine(lineZ);

        Node* node = GetSelectedNode();
        if (node != nullptr && node->IsNode3D())
        {
            glm::vec3 pos = static_cast<Node3D*>(node)->GetWorldPosition();

            if (node->As<InstancedMesh3D>() &&
                mSelectedInstance != -1)
            {
                InstancedMesh3D* instMesh = node->As<InstancedMesh3D>();
                if (mSelectedInstance >= 0 &&
                    mSelectedInstance < (int32_t)instMesh->GetNumInstances())
                {
                    MeshInstanceData instData = instMesh->GetInstanceData(mSelectedInstance);
                    glm::mat4 instTransform = MakeTransform(instData.mPosition, instData.mRotation, instData.mScale);
                    glm::mat4 totalTransform = instMesh->GetTransform() * instTransform;
                    pos = totalTransform * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                }
            }

            lineX.mStart = pos - glm::vec3(10000, 0, 0);
            lineY.mStart = pos - glm::vec3(0, 10000, 0);
            lineZ.mStart = pos - glm::vec3(0, 0, 10000);
            lineX.mEnd = pos + glm::vec3(10000,0,0);
            lineY.mEnd = pos + glm::vec3(0, 10000, 0);
            lineZ.mEnd = pos + glm::vec3(0, 0, 10000);

            switch (lock)
            {
            case TransformLock::AxisX:
                world->AddLine(lineX);
                break;
            case TransformLock::AxisY:
                world->AddLine(lineY);
                break;
            case TransformLock::AxisZ:
                world->AddLine(lineZ);
                break;
            case TransformLock::PlaneYZ:
                world->AddLine(lineY);
                world->AddLine(lineZ);
                break;
            case TransformLock::PlaneXZ:
                world->AddLine(lineX);
                world->AddLine(lineZ);
                break;
            case TransformLock::PlaneXY:
                world->AddLine(lineX);
                world->AddLine(lineY);
                break;
            default:
                break;
            }

        }
    }
}

Object* EditorState::GetInspectedObject()
{
    return mInspectedObject;
}

Node* EditorState::GetInspectedNode()
{
    return mInspectedObject ? mInspectedObject->As<Node>() : nullptr;
}

Asset* EditorState::GetInspectedAsset()
{
    return mInspectedObject ? mInspectedObject->As<Asset>() : nullptr;
}

void EditorState::InspectObject(Object* obj, bool force, bool recordHistory)
{
    if (force || !mInspectLocked)
    {
        mInspectedObject = obj;
        mInspectedAsset = obj ? obj->As<Asset>() : nullptr;
        mInspectLocked = false;
    }

    if (recordHistory)
    {
        RecordInspectHistory();
    }
}

void EditorState::LockInspect(bool lock)
{
    // Don't allow locking inspection if nothing is inspected.
    lock = (mInspectedObject != nullptr) ? lock : false;

    mInspectLocked = lock;
}

bool EditorState::IsInspectLocked()
{
    return mInspectLocked;
}

void EditorState::RecordInspectHistory()
{
    if (mPrevInspectedObject != mInspectedObject)
    {
        if (mPrevInspectedObject != nullptr)
        {
            mInspectPast.push_back(mPrevInspectedObject);
            mInspectFuture.clear();
        }

        mPrevInspectedObject = mInspectedObject;
    }
}

void EditorState::ClearInspectHistory()
{
    mInspectPast.clear();
    mInspectFuture.clear();
    mPrevInspectedObject = nullptr;
    mInspectedObject = nullptr;
}

void EditorState::RemoveFromInspectHistory(Object* obj)
{
    if (obj == nullptr)
        return;

    mInspectPast.erase(
        std::remove(mInspectPast.begin(), mInspectPast.end(), obj),
        mInspectPast.end());

    mInspectFuture.erase(
        std::remove(mInspectFuture.begin(), mInspectFuture.end(), obj),
        mInspectFuture.end());

    if (mPrevInspectedObject == obj)
    {
        mPrevInspectedObject = nullptr;
    }
}

void EditorState::ProgressInspectFuture()
{
    if (mInspectFuture.size() > 0)
    {
        if (mInspectedObject != nullptr)
        {
            mInspectPast.push_back(mInspectedObject);
        }

        Object* futureObj = mInspectFuture.back();
        OCT_ASSERT(futureObj != nullptr);
        mInspectFuture.pop_back();

        // Should we prevent moving through history (at a higher level) if the object properties are locked?
        InspectObject(futureObj, true, false);

        mPrevInspectedObject = mInspectedObject;
    }
}

void EditorState::RegressInspectPast()
{
    if (mInspectPast.size() > 0)
    {
        if (mInspectedObject != nullptr)
        {
            mInspectFuture.push_back(mInspectedObject);
        }

        Object* pastObj = mInspectPast.back();
        OCT_ASSERT(pastObj != nullptr);
        mInspectPast.pop_back();

        // Should we prevent moving through history (at a higher level) if the object properties are locked?
        InspectObject(pastObj, true, false);

        mPrevInspectedObject = mInspectedObject;
    }
}

void EditorState::ClearAssetDirHistory()
{
    for (int i = 0; i < (int)AssetBrowserTab::Count; ++i)
    {
        mTabDirPast[i].clear();
        mTabDirFuture[i].clear();
    }
}

void EditorState::SetAssetDirectory(AssetDir* assetDir, bool recordHistory)
{
    int tab = ActiveTab();
    if (mTabCurrentDir[tab] != assetDir)
    {
        if (recordHistory && mTabCurrentDir[tab] != nullptr)
        {
            mTabDirPast[tab].push_back(mTabCurrentDir[tab]);
            mTabDirFuture[tab].clear();
        }

        mTabCurrentDir[tab] = assetDir;

        if (mTabCurrentDir[tab] != nullptr)
        {
            mTabCurrentDir[tab]->SortChildrenAlphabetically();
        }

        GetEditorState()->SetSelectedAssetStub(nullptr);
    }
}

AssetDir* EditorState::GetAssetDirectory()
{
    return mTabCurrentDir[ActiveTab()];
}

void EditorState::BrowseToAsset(const std::string& name)
{
    AssetStub* stub = AssetManager::Get()->GetAssetStub(name);

    if (stub != nullptr)
    {
        // Auto-switch to the correct tab based on asset location
        if (stub->mDirectory && stub->mDirectory->mAddonDir)
        {
            mActiveAssetTab = AssetBrowserTab::Addons;
        }
        else
        {
            mActiveAssetTab = AssetBrowserTab::Project;
        }

        // Build the list of directories to expand (from asset's dir up to root)
        mRevealAssetExpandDirs.clear();
        AssetDir* dir = stub->mDirectory;
        while (dir != nullptr)
        {
            mRevealAssetExpandDirs.insert(dir);
            dir = dir->mParentDir;
        }

        SetAssetDirectory(stub->mDirectory, true);
        SetSelectedAssetStub(stub);

        mTrackSelectedAsset = true;

        // Activate the Assets panel
        ImGui::SetDockActive("EditorDock", ICON_ASSETS "  Assets");
    }
}

void EditorState::BrowseToScript(const std::string& scriptName)
{
    if (!scriptName.empty())
    {
        mRevealScriptName = scriptName;
        mRevealScriptPath.clear();

        // Activate the Scripts panel
        ImGui::SetDockActive("EditorDock", ICON_IX_CODE "  Scripts");
    }
}

// Reveal by absolute file path rather than display name. Callers that just
// wrote a file (the script creator) know the exact path but not the
// root-relative display name the panel keys off; the panel holds both, so it
// does the mapping instead of every caller re-deriving it.
void EditorState::BrowseToScriptPath(const std::string& fullPath)
{
    if (!fullPath.empty())
    {
        mRevealScriptPath = fullPath;
        mRevealScriptName.clear();

        // Activate the Scripts panel
        ImGui::SetDockActive("EditorDock", ICON_IX_CODE "  Scripts");
    }
}

void EditorState::CaptureAndSaveScene(AssetStub* stub, Node* rootNode)
{
    if (stub == nullptr)
    {
        stub = EditorAddUniqueAsset("SC_Scene", mTabCurrentDir[ActiveTab()], Scene::GetStaticType(), true);
    }

    if (stub->mAsset == nullptr)
    {
        AssetManager::Get()->LoadAsset(*stub);
    }

    if (rootNode == nullptr)
    {
        rootNode = GetWorld(0)->GetRootNode();
    }

    if (rootNode == nullptr)
    {
        rootNode = GetWorld(0)->SpawnNode<Node>();
        rootNode->SetName(stub ? stub->mName : "Root");
    }

    bool worldRoot = (rootNode == GetWorld(0)->GetRootNode());

    bool hasSavedPos = false;
    glm::vec3 savedPos = {};

    if (!worldRoot)
    {
        if (rootNode->As<Node3D>())
        {
            savedPos = rootNode->As<Node3D>()->GetPosition();
            rootNode->As<Node3D>()->SetPosition(glm::vec3(0.0f, 0.0f, 0.0f));
            hasSavedPos = true;
        }

        if (rootNode->As<Widget>())
        {
            savedPos = glm::vec3(rootNode->As<Widget>()->GetOffset(), 0.0f);
            rootNode->As<Widget>()->SetOffset(0.0f, 0.0f);
            hasSavedPos = true;
        }
    }

    Scene* scene = (Scene*)stub->mAsset;
    scene->Capture(rootNode);
    rootNode->SetScene(scene);

    if (worldRoot)
    {
        EditScene* editScene = GetEditScene();
        if (editScene)
        {
            editScene->mSceneAsset = scene;
        }
    }

    AssetManager::Get()->SaveAsset(*stub);

    // Fire OnAssetSaved and OnProjectSave hooks
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr)
    {
        hookMgr->FireOnAssetSaved(stub->mName.c_str());
        hookMgr->FireOnProjectSave(stub->mName.c_str());
    }

    if (hasSavedPos)
    {
        if (rootNode->As<Node3D>())
        {
            rootNode->As<Node3D>()->SetPosition(savedPos);
        }

        if (rootNode->As<Widget>())
        {
            rootNode->As<Widget>()->SetOffset(savedPos.x, savedPos.y);
        }
    }
}

void EditorState::DuplicateAsset(AssetStub* srcStub, const char* overrideName)
{
    if (srcStub != nullptr)
    {
        Asset* srcAsset = nullptr;
        if (srcStub->mAsset == nullptr)
        {
            AssetManager::Get()->LoadAsset(*srcStub);
        }

        srcAsset = srcStub->mAsset;

        if (srcAsset != nullptr)
        {
            const char* baseName = overrideName ? overrideName : srcAsset->GetName().c_str();
            AssetDir* destDir = srcStub->mDirectory ? srcStub->mDirectory : mTabCurrentDir[ActiveTab()];
            AssetStub* stub = EditorAddUniqueAsset(baseName, destDir, srcAsset->GetType(), false);

            if (stub != nullptr)
            {
                // Preserve the new UUID since Copy() will overwrite it with the source's UUID
                uint64_t newUuid = stub->mUuid;
                stub->mAsset->Copy(srcAsset);
                stub->mAsset->SetUuid(newUuid);
                stub->mAsset->SetName(stub->mName);
                stub->mAsset->Create();
                AssetManager::Get()->SaveAsset(*stub);
            }
        }
    }
}

void EditorState::ProgressDirFuture()
{
    int tab = ActiveTab();
    if (mTabDirFuture[tab].size() > 0)
    {
        if (mTabCurrentDir[tab] != nullptr)
        {
            mTabDirPast[tab].push_back(mTabCurrentDir[tab]);
        }

        AssetDir* dir = mTabDirFuture[tab].back();
        OCT_ASSERT(dir);
        mTabDirFuture[tab].pop_back();

        SetAssetDirectory(dir, false);
    }
}

void EditorState::RegressDirPast()
{
    int tab = ActiveTab();
    if (mTabDirPast[tab].size() > 0)
    {
        if (mTabCurrentDir[tab] != nullptr)
        {
            // Record the current dir.
            mTabDirFuture[tab].push_back(mTabCurrentDir[tab]);
        }

        AssetDir* dir = mTabDirPast[tab].back();
        OCT_ASSERT(dir);
        mTabDirPast[tab].pop_back();

        SetAssetDirectory(dir, false);
    }
}

void EditorState::RemoveFilteredAssetStub(AssetStub* stub)
{
    int tab = ActiveTab();
    for (int32_t i = int32_t(mTabFilteredStubs[tab].size()) - 1; i >= 0; --i)
    {
        if (mTabFilteredStubs[tab][i] == stub)
        {
            mTabFilteredStubs[tab].erase(mTabFilteredStubs[tab].begin() + i);
            break;
        }
    }
}

Viewport3D* EditorState::GetViewport3D()
{
    return mViewport3D;
}

Viewport2D* EditorState::GetViewport2D()
{
    return mViewport2D;
}

// Case-insensitive check for retro console names in a build-target id
// (e.g. "homebrew.dreamcast") or a Game Preview preset name (e.g. "PSP  480x272").
static bool IsConsoleLookName(const std::string& name)
{
    static const char* kConsoleTokens[] =
    {
        "gamecube", "gcn", "wii", "3ds", "psp", "ps2", "ps1", "psx", "ps3",
        "n64", "dreamcast", "saturn", "genesis", "megadrive", "xbox", "nds"
    };

    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return (char)std::tolower(c); });

    for (const char* token : kConsoleTokens)
    {
        if (lower.find(token) != std::string::npos)
            return true;
    }

    return false;
}

bool EditorState::ShouldPreviewConsoleLighting()
{
    // The project's current build target is authoritative when one is set.
    PackagingSettings* pkgSettings = PackagingSettings::Get();
    BuildProfile* target = pkgSettings ? pkgSettings->GetCurrentTargetProfile() : nullptr;

    if (target != nullptr)
    {
        if (!target->mTargetId.empty())
            return IsConsoleLookName(target->mTargetId);

        switch (target->mTargetPlatform)
        {
        case Platform::GameCube:
        case Platform::Wii:
        case Platform::N3DS:
        case Platform::Psp:
            return true;
        default:
            return false;
        }
    }

    // No build target set: fall back to the Game Preview's selected preset.
    // Console presets are named after their platform ("GameCube  640x480",
    // addon-registered "PSP  480x272", ...); the synthetic "* Project
    // Settings" preset and the desktop presets never match.
    GamePreview* preview = GetGamePreview();
    if (preview != nullptr)
    {
        return IsConsoleLookName(preview->GetSelectedPresetName());
    }

    return false;
}

bool EditorState::IsDirFavorited(const std::string& dirPath)
{
    bool favorited = false;

    for (uint32_t i = 0; i < mFavoritedDirs.size(); ++i)
    {
        if (mFavoritedDirs[i] == dirPath)
        {
            favorited = true;
        }
    }

    return favorited;
}

void EditorState::AddFavoriteDir(const std::string& dirPath)
{
    if (std::find(mFavoritedDirs.begin(), mFavoritedDirs.end(), dirPath) == mFavoritedDirs.end())
    {
        mFavoritedDirs.push_back(dirPath);
    }
}

void EditorState::RemoveFavoriteDir(const std::string& dirPath)
{
    auto it = std::find(mFavoritedDirs.begin(), mFavoritedDirs.end(), dirPath);
    if (it != mFavoritedDirs.end())
    {
        mFavoritedDirs.erase(it);
    }
}

void EditorState::AddRecentProject(const std::string& projPath)
{
    std::string fullPath = SYS_GetAbsolutePath(projPath);

    // Remove if already in the recent project list.
    for (uint32_t i = 0; i < mRecentProjects.size(); ++i)
    {
        if (mRecentProjects[i] == fullPath)
        {
            mRecentProjects.erase(mRecentProjects.begin() + i);
            break;
        }
    }

    uint32_t limit = kMaxRecentProjects;
    GeneralModule* general = static_cast<GeneralModule*>(PreferencesManager::Get()->FindModule("General"));
    if (general != nullptr && general->GetRecentProjectsLimit() > 0)
    {
        limit = (uint32_t)general->GetRecentProjectsLimit();
    }

    while (mRecentProjects.size() >= limit)
    {
        mRecentProjects.pop_back();
    }

    // Insert this project at the front (most-recent).
    mRecentProjects.insert(mRecentProjects.begin(), fullPath);
}

void EditorState::AddRecentScene(const std::string& sceneName)
{
    if (sceneName.empty())
        return;

    // Remove if already in the list
    for (uint32_t i = 0; i < mRecentScenes.size(); ++i)
    {
        if (mRecentScenes[i].mSceneName == sceneName)
        {
            mRecentScenes.erase(mRecentScenes.begin() + i);
            break;
        }
    }

    while (mRecentScenes.size() >= kMaxRecentScenes)
    {
        mRecentScenes.pop_back();
    }

    RecentScene recent;
    recent.mSceneName = sceneName;
    recent.mTimestamp = (uint64_t)time(nullptr);
    mRecentScenes.insert(mRecentScenes.begin(), recent);
}

#endif