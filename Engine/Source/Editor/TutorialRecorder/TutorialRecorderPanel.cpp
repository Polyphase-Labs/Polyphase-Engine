#if EDITOR

#include "TutorialRecorderPanel.h"
#include "VideoRecorder.h"
#include "TutorialPlayer.h"
#include "TutorialAuthor.h"

#include "Log.h"

#include "Hotkeys/EditorAction.h"
#include "Hotkeys/EditorHotkeyMap.h"
#include "Preferences/External/RecordingModule.h"
#include "Preferences/PreferencesWindow.h"

#include "System/System.h"

#include "imgui.h"

#include <string>

static TutorialRecorderPanel sTutorialRecorderPanel;

TutorialRecorderPanel* GetTutorialRecorderPanel()
{
    return &sTutorialRecorderPanel;
}

void TutorialRecorderPanel::DrawContent()
{
    VideoRecorder* recorder = VideoRecorder::Get();
    RecordingModule* prefs = RecordingModule::Get();
    const RecordingStatus status = recorder->GetStatus();

    const std::string hotkey = EditorHotkeyMap::BindingToDisplayString(
        EditorHotkeyMap::Get()->GetBinding(EditorAction::Record_Toggle));

    if (status.mRecording)
    {
        if (ImGui::Button("Stop Recording", ImVec2(160.0f, 0.0f)))
        {
            recorder->Stop();
        }
        ImGui::SameLine();
        const int seconds = (int)status.mSeconds;
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Recording  %02d:%02d", seconds / 60, seconds % 60);
        ImGui::TextDisabled("%llu frames written, %llu dropped", (unsigned long long)status.mFrames, (unsigned long long)status.mDropped);
    }
    else if (status.mFinishing)
    {
        ImGui::BeginDisabled();
        ImGui::Button("Saving...", ImVec2(160.0f, 0.0f));
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Finishing the file");
    }
    else
    {
        if (ImGui::Button("Record", ImVec2(160.0f, 0.0f)))
        {
            recorder->Toggle();
        }
        if (!hotkey.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s starts and stops", hotkey.c_str());
        }
    }

    ImGui::Spacing();

    if (prefs != nullptr)
    {
        const bool hasFfmpeg = !prefs->GetFfmpegPath().empty();
        const int format = hasFfmpeg ? prefs->mFormat : (int)RecordingModule::FormatPngSequence;
        ImGui::TextDisabled("%s, %d fps, the size of the editor window. No sound.", RecordingModule::GetFormatName(format), prefs->mFrameRate);

        if (!hasFfmpeg)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "ffmpeg not found.");
            ImGui::TextWrapped("Recordings will be a PNG sequence, which is slow and drops frames. Set ffmpeg's path in Preferences.");
        }
        else if (prefs->mHidePanelWhileRecording && !status.mRecording)
        {
            ImGui::TextDisabled("This panel hides while recording.");
        }

        if (ImGui::Button("Recording Preferences..."))
        {
            GetPreferencesWindow()->Open();
            GetPreferencesWindow()->SelectModule("External/Recording");
        }
    }

    if (!status.mError.empty())
    {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "The last recording failed:");
        ImGui::TextWrapped("%s", status.mError.c_str());
    }
    else if (!status.mRecording && !status.mFinishing && !status.mPath.empty())
    {
        ImGui::Spacing();
        ImGui::Text("Last recording");
        ImGui::TextWrapped("%s", status.mPath.c_str());
        ImGui::TextDisabled("%llu frames, %.1f s, %llu dropped", (unsigned long long)status.mFrames, status.mSeconds, (unsigned long long)status.mDropped);
        if (ImGui::Button("Show in Folder"))
        {
            // The file's folder for a video, the folder itself for a PNG sequence.
            std::string folder = status.mPath;
            if (status.mUsingFfmpeg)
            {
                const size_t slash = folder.find_last_of("/\\");
                if (slash != std::string::npos)
                {
                    folder = folder.substr(0, slash);
                }
            }
            SYS_ExplorerOpenDirectory(folder);
        }
    }

    // --- Tutorial scripts ---------------------------------------------------
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("Tutorial Script");

    TutorialPlayer* player = TutorialPlayer::Get();
    const TutorialStatus tutorial = player->GetStatus();

    if (tutorial.mRunning)
    {
        if (ImGui::Button("Stop Script", ImVec2(160.0f, 0.0f)))
        {
            player->Stop();
        }
        ImGui::TextDisabled("%s: %u of %u, %.1f s. Escape stops it.",
                            tutorial.mName.c_str(), tutorial.mActionsDone, tutorial.mActionsTotal, tutorial.mSeconds);
    }
    else
    {
        if (ImGui::Button("Run Script...", ImVec2(160.0f, 0.0f)))
        {
            const std::vector<std::string> files = SYS_OpenFileDialog();
            if (!files.empty() && !files[0].empty())
            {
                mScriptError.clear();
                if (!player->StartFile(files[0], mScriptError))
                {
                    LogError("[Tutorial] %s", mScriptError.c_str());
                }
            }
        }
        ImGui::TextDisabled("A JSON list of steps that drives the editor. With \"record\": true it is rendered to a video.");

        const std::string& error = !mScriptError.empty() ? mScriptError : tutorial.mError;
        if (!error.empty())
        {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "The last script stopped early:");
            ImGui::TextWrapped("%s", error.c_str());
        }
        else if (!tutorial.mName.empty())
        {
            ImGui::TextDisabled("%s finished: %.1f s", tutorial.mName.c_str(), tutorial.mSeconds);
            if (!tutorial.mCaptions.empty())
            {
                ImGui::TextWrapped("Captions: %s", tutorial.mCaptions.c_str());
            }
            if (!tutorial.mChapters.empty())
            {
                ImGui::TextWrapped("Chapters: %s", tutorial.mChapters.c_str());
            }
        }
    }

    // --- Writing a script by using the editor --------------------------------
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("Write a Script");

    TutorialAuthor* author = TutorialAuthor::Get();
    author->SetIgnoredWindow("Recorder");

    if (ImGui::Button(author->IsRecording() ? "Stop Recording Steps" : "Record Steps", ImVec2(160.0f, 0.0f)))
    {
        author->SetRecording(!author->IsRecording());
    }
    ImGui::SameLine();
    bool inspecting = author->IsInspecting();
    if (ImGui::Checkbox("Inspect", &inspecting))
    {
        author->SetInspecting(inspecting);
    }
    ImGui::TextDisabled(author->IsRecording()
        ? "Use the editor. Each click, drag and key press is written as a step."
        : "Record Steps writes a step for what you do. Inspect names the widget under the pointer.");

    const std::vector<std::string>& steps = author->GetSteps();
    if (!steps.empty())
    {
        // The buttons go above the list: docked in a short panel, anything
        // below it is off the bottom.
        if (ImGui::Button("Copy"))
        {
            ImGui::SetClipboardText(author->BuildScript("Recorded Script").c_str());
        }
        ImGui::SameLine();
        if (ImGui::Button("Save Script..."))
        {
            std::string path = SYS_SaveFileDialog();
            if (!path.empty())
            {
                if (path.find('.', path.find_last_of("/\\") + 1) == std::string::npos)
                {
                    path += ".json";
                }
                if (!author->SaveScript(path, "Recorded Script"))
                {
                    LogError("[Tutorial] Couldn't write %s", path.c_str());
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Undo Last"))
        {
            author->RemoveLast();
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        {
            author->Clear();
        }

        ImGui::BeginChild("##RecordedSteps", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const std::string& step : steps)
        {
            ImGui::TextUnformatted(step.c_str());
        }
        if (author->IsRecording())
        {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }
}

#endif
