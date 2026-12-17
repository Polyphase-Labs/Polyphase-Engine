#if EDITOR

#include "InputManager.h"
#include "ActionManager.h"
#include "InputDevices.h"
#include "EditorUtils.h"
#include "EditorState.h"
#include "TutorialRecorder/VideoRecorder.h"
#include "Renderer.h"
#include "Viewport3d.h"
#include "Viewport2d.h"
#include "Assets/Scene.h"
#include "Assets/Timeline.h"
#include "AssetManager.h"

#include "Input/Input.h"
#include "Hotkeys/EditorHotkeyMap.h"

#include "imgui.h"
#include "./ImGuizmo/ImGuizmo.h"

#include "EditorImgui.h"

InputManager* InputManager::sInstance = nullptr;

void InputManager::Create()
{
    Destroy();
    sInstance = new InputManager();
}

void InputManager::Destroy()
{
    if (sInstance != nullptr)
    {
        delete sInstance;
        sInstance = nullptr;
    }
}

InputManager* InputManager::Get()
{
    return sInstance;
}

InputManager::InputManager()
{

}

InputManager::~InputManager()
{

}

void InputManager::Update()
{
    UpdateHotkeys();
}

void InputManager::UpdateHotkeys()
{
    // Belt-and-suspenders: while a progress modal is up, swallow all
    // hotkeys so the user can't queue a second long operation that would
    // start immediately when the current one finishes. The Request*
    // methods also check IsActive, but blocking the entire dispatch is
    // simpler than auditing every entry point.
    if (EditorProgress::IsActive())
        return;

    // ctrlDown / altDown are still needed by the PIE safety block below
    // (Ctrl+Alt+P releases the cursor, Alt+P pauses). Everything else now
    // routes through EditorHotkeyMap which handles modifier matching itself.
    const bool ctrlDown = IsControlDown();
    const bool altDown = IsAltDown();

    const bool textFieldActive = ImGui::GetIO().WantTextInput;

    bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);

    // Ahead of the PIE and popup gates: a recording has to be stoppable from
    // wherever it was started, with a menu open or the game running.
    if (!textFieldActive && EditorHotkeyMap::Get()->IsActionJustTriggered(EditorAction::Record_Toggle))
    {
        VideoRecorder::Get()->Toggle();
        EditorHotkeyMap::Get()->ConsumeBindingKey(EditorAction::Record_Toggle);
    }

    if (GetEditorState()->mPlayInEditor)
    {
        if (GetEditorState()->mNodePropertySelect && IsKeyJustDown(POLYPHASE_KEY_ESCAPE))
        {
            GetEditorState()->ClearNodePropertySelect();
        }
        else if (EditorHotkeyMap::Get()->IsPlayStopJustTriggered())
        {
            GetEditorState()->RequestEndPlayInEditor();
        }
        else if (IsKeyJustDown(POLYPHASE_KEY_P) && altDown && ctrlDown)
        {
            // Ctrl+Alt+P: release cursor capture without ending PIE
            if (GetEditorState()->mGamePreviewCaptured)
            {
                GetEditorState()->mGamePreviewCaptured = false;
                INP_TrapCursor(false);
            }
        }
        else if (IsKeyJustDown(POLYPHASE_KEY_P) && altDown)
        {
            bool pause = !GetEditorState()->IsPlayInEditorPaused();
            GetEditorState()->SetPlayInEditorPaused(pause);
        }
        else if (IsKeyJustDown(POLYPHASE_KEY_F8))
        {
            if (GetEditorState()->mEjected)
            {
                GetEditorState()->InjectPlayInEditor();
            }
            else
            {
                GetEditorState()->EjectPlayInEditor();
            }
        }
        else if (IsKeyJustDown(POLYPHASE_KEY_F10))
        {
            FrameStep();
        }
    }
    else if (!popupOpen)
    {
        EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
        EditorMode editorMode = GetEditorState()->GetEditorMode();
        const bool isScene = (editorMode == EditorMode::Scene) || (editorMode == EditorMode::Scene2D) || (editorMode == EditorMode::Scene3D);

        // Control is the precision modifier while transforming, so Ctrl+Z / Ctrl+Y /
        // Ctrl+S must not fire mid-drag (Z and Y are also the axis-lock keys).
        const ControlMode controlMode = GetEditorState()->GetControlMode();
        const WidgetControlMode widgetMode = GetEditorState()->GetViewport2D()->GetWidgetControlMode();
        const bool transforming =
            controlMode == ControlMode::Translate || controlMode == ControlMode::Rotate || controlMode == ControlMode::Scale ||
            widgetMode == WidgetControlMode::Translate || widgetMode == WidgetControlMode::Rotate || widgetMode == WidgetControlMode::Scale ||
            ImGuizmo::IsUsing();

        if (hotkeys->IsActionJustTriggered(EditorAction::File_NewProject))
        {
            EditorGuardUnsaved("creating a new project", []() { ActionManager::Get()->CreateNewProject(); });
            // Fix issue where Ctrl+Shift+P modifiers feel stuck after the project dialog opens.
            ClearControlDown();
            ClearShiftDown();
            hotkeys->ConsumeBindingKey(EditorAction::File_NewProject);
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::File_OpenProject))
        {
            ActionManager::Get()->RequestOpenProject(nullptr);
            ClearControlDown();
            ClearShiftDown();
            hotkeys->ConsumeBindingKey(EditorAction::File_OpenProject);
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::PIE_Toggle))
        {
            if (GetEditorState()->mPlayTarget == 0) // PlayInEditor (game window)
                GetEditorState()->mPlayInGameWindow = true;
            GetEditorState()->RequestBeginPlayInEditor();
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::File_SaveAllAssets))
        {
            if (isScene && !transforming)
            {
                ActionManager::Get()->RequestSaveAllDirty();
                ClearControlDown();
                ClearShiftDown();
                hotkeys->ConsumeBindingKey(EditorAction::File_SaveAllAssets);
            }
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::File_SaveScene))
        {
            if (isScene && !transforming)
            {
                ActionManager::Get()->RequestSaveScene(false);

                // Save the edited timeline if one is open. This is a small
                // serialization separate from the scene save and remains
                // synchronous; the user will see the scene save modal which
                // already covers the perceived wait.
                Timeline* editedTimeline = GetEditorState()->mEditedTimelineRef.Get<Timeline>();
                if (editedTimeline != nullptr)
                {
                    AssetManager::Get()->SaveAsset(editedTimeline->GetName());
                }

                ClearControlDown();
                ClearShiftDown();
                hotkeys->ConsumeBindingKey(EditorAction::File_SaveScene);
            }
        }
        else if (!textFieldActive && hotkeys->IsActionJustTriggered(EditorAction::File_SaveSelectedAsset))
        {
            ActionManager::Get()->RequestSaveSelectedAsset();
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::File_OpenScene))
        {
            ActionManager::Get()->RequestOpenSceneFromDialog();
            ClearControlDown();
            hotkeys->ConsumeBindingKey(EditorAction::File_OpenScene);
        }
        else if (hotkeys->IsActionJustTriggered(EditorAction::File_ImportAsset))
        {
            ActionManager::Get()->ImportAsset();
            ClearControlDown();
            hotkeys->ConsumeBindingKey(EditorAction::File_ImportAsset);
        }
        else if (!textFieldActive && !transforming && hotkeys->IsActionJustTriggered(EditorAction::Edit_Redo))
        {
            ActionManager::Get()->Redo();
        }
        else if (!textFieldActive && !transforming && hotkeys->IsActionJustTriggered(EditorAction::Edit_Undo))
        {
            ActionManager::Get()->Undo();
        }
        // Edit_ReloadScripts (Ctrl+R) is handled in EditorImgui.cpp's hotkey
        // pass — it does the Lua reload plus an asset-directory refresh.
        // Avoid a second handler here: IsActionJustTriggered is non-consuming,
        // so both handlers would fire on the same press and ReloadAllScripts
        // would run twice.

        // Mode switches require viewport focus to avoid stomping Ctrl+number in text fields.
        if (GetEditorState()->GetViewport3D()->ShouldHandleInput() ||
            GetEditorState()->GetViewport2D()->ShouldHandleInput())
        {
            if (hotkeys->IsActionJustTriggered(EditorAction::Mode_Scene))
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene);
            }
            else if (hotkeys->IsActionJustTriggered(EditorAction::Mode_Scene2D))
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene2D);
            }
            else if (hotkeys->IsActionJustTriggered(EditorAction::Mode_Scene3D))
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene3D);
                GetEditorState()->SetPaintMode(PaintMode::None);
            }
            else if (hotkeys->IsActionJustTriggered(EditorAction::Mode_PaintColor))
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene3D);
                GetEditorState()->SetPaintMode(PaintMode::Color);
            }
            else if (hotkeys->IsActionJustTriggered(EditorAction::Mode_PaintInstance))
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene3D);
                GetEditorState()->SetPaintMode(PaintMode::Instance);
            }
        }

        // Escape stays hardcoded -- it's a safety key for clearing selection / mode.
        if (IsKeyJustDown(POLYPHASE_KEY_ESCAPE))
        {
            if (GetEditorState()->mNodePropertySelect)
            {
                GetEditorState()->ClearNodePropertySelect();
            }
            else
            {
                GetEditorState()->SetEditorMode(EditorMode::Scene);
            }
        }
    }

    // Clicked but nothing was selected? Just clear node prop select mode.
    if (GetEditorState()->mNodePropertySelect &&
        IsMouseButtonJustDown(MOUSE_LEFT))
    {
        GetEditorState()->ClearNodePropertySelect();
    }

    if (!IsPlaying() || GetEditorState()->mEjected)
    {
        EditorHotkeyMap* hotkeys = EditorHotkeyMap::Get();
        if (!textFieldActive && hotkeys->IsActionJustTriggered(EditorAction::UI_ToggleLeftPane))
        {
            GetEditorState()->mShowLeftPane = !GetEditorState()->mShowLeftPane;
        }
        else if (!textFieldActive && hotkeys->IsActionJustTriggered(EditorAction::UI_ToggleRightPane))
        {
            GetEditorState()->mShowRightPane = !GetEditorState()->mShowRightPane;
        }
        else if (!textFieldActive && hotkeys->IsActionJustTriggered(EditorAction::UI_ToggleAll))
        {
            GetEditorState()->mShowInterface = !GetEditorState()->mShowInterface;
        }
    }
}

#endif
