#if EDITOR

#include "GeneralModule.h"
#include "EditorWidgets.h"
#include "../JsonSettings.h"
#include "Log.h"
#include "Engine.h"
#include "EditorState.h"
#include "SceneTools/Autosave.h"
#include "DebugLog/DebugLogWindow.h"

#include "document.h"
#include "imgui.h"

DEFINE_PREFERENCES_MODULE(GeneralModule, "General", "")

GeneralModule::GeneralModule()
{
}

GeneralModule::~GeneralModule()
{
}

void GeneralModule::Render()
{
    bool changed = false;

    if (Polyphase::Checkbox("Auto-save Settings", &mAutoSave))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save changed settings when the Preferences window is closed with its X button.");

    ImGui::Spacing();

    if (Polyphase::Checkbox("Autosave Scenes", &Autosave::Enabled()))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep a recovery copy of each scene that has unsaved changes.\nThe scene file itself is not written. After a crash, the editor offers the copy when the project is opened again.");

    ImGui::BeginDisabled(!Autosave::Enabled());
    if (ImGui::SliderInt("Autosave Every", &Autosave::IntervalMinutes(), 1, 30, "%d min"))
    {
        changed = true;
    }
    ImGui::EndDisabled();

    ImGui::Spacing();

    if (ImGui::SliderInt("Recent Projects Limit", &mRecentProjectsLimit, 1, 20))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Maximum number of recent projects to remember.");

    ImGui::Spacing();

    if (ImGui::SliderInt("Editor Frame Rate Cap", &mEditorFrameRateCap, 0, 240,
                         mEditorFrameRateCap == 0 ? "Uncapped" : "%d fps"))
    {
        changed = true;
        ApplyFrameRateCap();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Upper limit for the editor's frame rate outside Play In Editor.\n0 removes the cap. Lower values reduce heat and fan noise on laptops.");

    ImGui::Spacing();

    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Debugging");
    ImGui::Spacing();

    if (Polyphase::Checkbox("Show Debug Log In Editor", &mShowDebugInEditor))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show the debug log panel in the editor.");

    ImGui::Spacing();

    if (Polyphase::Checkbox("Pop Up Errors", &GetDebugLogWindow()->mErrorToasts))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show a short notice in the corner when an error is logged while the Debug Log is behind another tab.");

    ImGui::Spacing();

    if (Polyphase::Checkbox("Show Debug Logs In Build", &mShowDebugLogsInBuild))
    {
        SetDebugLogsInBuildEnabled(mShowDebugLogsInBuild);
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show debug log messages in the in-game console during builds.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Build");
    ImGui::Spacing();

    if (Polyphase::Checkbox("Check Build Dependencies On Startup", &mCheckBuildDepsOnStartup))
    {
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Check for missing build tools at startup and show a warning window if any are missing.");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Scripting");
    ImGui::Spacing();

    bool hotReloadEnabled = IsScriptHotReloadEnabled();
    if (Polyphase::Checkbox("Enable Script Hot-Reload", &hotReloadEnabled))
    {
        SetScriptHotReloadEnabled(hotReloadEnabled);
        WriteEngineConfig();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reload Lua scripts automatically when source files change on disk.");

    if (changed)
    {
        SetDirty(true);
    }
}

void GeneralModule::SetCheckBuildDepsOnStartup(bool value)
{
    mCheckBuildDepsOnStartup = value;
    SetDirty(true);
}

void GeneralModule::LoadSettings(const rapidjson::Document& doc)
{
    mAutoSave = JsonSettings::GetBool(doc, "autoSave", true);
    mRecentProjectsLimit = JsonSettings::GetInt(doc, "recentProjectsLimit", 10);
    mShowWelcomeScreen = JsonSettings::GetBool(doc, "showWelcomeScreen", true);
    Autosave::Enabled() = JsonSettings::GetBool(doc, "autosaveScenes", true);
    GetDebugLogWindow()->mErrorToasts = JsonSettings::GetBool(doc, "errorToasts", true);
    Autosave::IntervalMinutes() = JsonSettings::GetInt(doc, "autosaveMinutes", 5);
    mShowDebugInEditor = JsonSettings::GetBool(doc, "showDebugInEditor", true);
    mShowDebugLogsInBuild = JsonSettings::GetBool(doc, "showDebugLogsInBuild", true);
    SetDebugLogsInBuildEnabled(mShowDebugLogsInBuild);
    mCheckBuildDepsOnStartup = JsonSettings::GetBool(doc, "checkBuildDepsOnStartup", true);
    mEditorFrameRateCap = JsonSettings::GetInt(doc, "editorFrameRateCap", 60);
    ApplyFrameRateCap();
}

void GeneralModule::ApplyFrameRateCap() const
{
    if (GetEditorState() != nullptr)
    {
        GetEditorState()->mEditorFrameRateCap = mEditorFrameRateCap;
    }
}

void GeneralModule::SaveSettings(rapidjson::Document& doc)
{
    JsonSettings::SetBool(doc, "autoSave", mAutoSave);
    JsonSettings::SetInt(doc, "recentProjectsLimit", mRecentProjectsLimit);
    JsonSettings::SetBool(doc, "showWelcomeScreen", mShowWelcomeScreen);
    JsonSettings::SetBool(doc, "autosaveScenes", Autosave::Enabled());
    JsonSettings::SetBool(doc, "errorToasts", GetDebugLogWindow()->mErrorToasts);
    JsonSettings::SetInt(doc, "autosaveMinutes", Autosave::IntervalMinutes());
    JsonSettings::SetBool(doc, "showDebugInEditor", mShowDebugInEditor);
    JsonSettings::SetBool(doc, "showDebugLogsInBuild", mShowDebugLogsInBuild);
    JsonSettings::SetBool(doc, "checkBuildDepsOnStartup", mCheckBuildDepsOnStartup);
    JsonSettings::SetInt(doc, "editorFrameRateCap", mEditorFrameRateCap);
}

#endif
