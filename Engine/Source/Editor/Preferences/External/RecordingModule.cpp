#if EDITOR

#include "RecordingModule.h"
#include "EditorWidgets.h"

#include "../JsonSettings.h"

#include "Engine.h"
#include "System/System.h"
#include "Utilities.h"
#include "Log.h"

#include "document.h"
#include "imgui.h"

#include <cstring>

DEFINE_PREFERENCES_MODULE(RecordingModule, "Recording", "External")

RecordingModule* RecordingModule::sInstance = nullptr;

namespace
{
#if PLATFORM_WINDOWS
    const char* kFfmpegExe = "ffmpeg.exe";
#else
    const char* kFfmpegExe = "ffmpeg";
#endif

    const int kFrameRates[] = { 24, 30, 60 };

    std::string Trim(const std::string& text)
    {
        size_t first = 0;
        size_t last = text.size();
        while (first < last && isspace((unsigned char)text[first])) ++first;
        while (last > first && isspace((unsigned char)text[last - 1])) --last;
        return text.substr(first, last - first);
    }

    bool EndsWithSlash(const std::string& path)
    {
        return !path.empty() && (path.back() == '/' || path.back() == '\\');
    }

    std::string FindOnPath(const char* name)
    {
        std::string found;
#if PLATFORM_WINDOWS
        SYS_Exec((std::string("where ") + name + " 2>nul").c_str(), &found);
#else
        SYS_Exec((std::string("command -v ") + name + " 2>/dev/null").c_str(), &found);
#endif
        found = Trim(found);
        if (!found.empty() && SYS_DoesFileExist(found.c_str(), false))
        {
            return found;
        }
        return std::string();
    }
}

RecordingModule::RecordingModule()
{
    sInstance = this;
}

RecordingModule::~RecordingModule()
{
    if (sInstance == this)
    {
        sInstance = nullptr;
    }
}

const char* RecordingModule::GetFormatName(int format)
{
    switch (format)
    {
    case FormatMp4: return "MP4 (H.264)";
    case FormatWebm: return "WebM (VP9)";
    case FormatPngSequence: return "PNG sequence";
    default: return "";
    }
}

int RecordingModule::GetCrf() const
{
    // x264's scale. VP9's runs about 10 higher for the same look.
    static const int kCrf[] = { 16, 21, 27 };
    const int crf = kCrf[(mQuality >= 0 && mQuality < 3) ? mQuality : 0];
    return mFormat == FormatWebm ? crf + 10 : crf;
}

void RecordingModule::RefreshFfmpeg()
{
    mFfmpegResolved = true;
    mResolvedFfmpeg.clear();
    mFfmpegVersion.clear();

    // What the user set wins: the file itself, or a folder that holds it.
    const std::string custom = Trim(mFfmpegPath);
    if (!custom.empty())
    {
        if (DoesDirExist(custom.c_str()))
        {
            const std::string inside = custom + (EndsWithSlash(custom) ? "" : "/") + kFfmpegExe;
            if (SYS_DoesFileExist(inside.c_str(), false))
            {
                mResolvedFfmpeg = inside;
            }
        }
        else if (SYS_DoesFileExist(custom.c_str(), false))
        {
            mResolvedFfmpeg = custom;
        }
    }

    if (mResolvedFfmpeg.empty() && custom.empty())
    {
        mResolvedFfmpeg = FindOnPath("ffmpeg");
    }

    if (!mResolvedFfmpeg.empty())
    {
        // "ffmpeg version 7.1 Copyright ..." is the first line, all SYS_Exec keeps.
        std::string version;
        SYS_Exec(("\"" + mResolvedFfmpeg + "\" -version").c_str(), &version);
        version = Trim(version);
        const size_t copyright = version.find(" Copyright");
        if (copyright != std::string::npos)
        {
            version = version.substr(0, copyright);
        }
        mFfmpegVersion = version;
    }
}

const std::string& RecordingModule::GetFfmpegPath()
{
    if (!mFfmpegResolved)
    {
        RefreshFfmpeg();
    }
    return mResolvedFfmpeg;
}

const std::string& RecordingModule::GetFfmpegVersion()
{
    if (!mFfmpegResolved)
    {
        RefreshFfmpeg();
    }
    return mFfmpegVersion;
}

std::string RecordingModule::GetOutputDirectory() const
{
    std::string dir = Trim(mOutputDir);
    if (dir.empty())
    {
        const std::string& projectDir = GetEngineState()->mProjectDirectory;
        if (!projectDir.empty())
        {
            dir = projectDir + "Recordings/";
        }
        else
        {
            // No project yet (the startup screen): beside the preferences.
            dir = JsonSettings::GetPreferencesDirectory() + "/../Recordings/";
        }
    }
    if (!EndsWithSlash(dir))
    {
        dir += "/";
    }
    return dir;
}

void RecordingModule::Render()
{
    bool changed = false;

    ImGui::Text("FFmpeg");
    ImGui::Separator();

    if (DrawPathInput("##RecordingFfmpeg", mFfmpegPath, false))
    {
        changed = true;
        mFfmpegResolved = false;
    }
    ImGui::TextDisabled("The ffmpeg executable, or the folder it is in. Leave blank to use the one on PATH.");

    const std::string& ffmpeg = GetFfmpegPath();
    if (!ffmpeg.empty())
    {
        ImGui::TextDisabled("Found: %s", ffmpeg.c_str());
        if (!mFfmpegVersion.empty())
        {
            ImGui::TextDisabled("%s", mFfmpegVersion.c_str());
        }
    }
    else
    {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "ffmpeg not found.");
        ImGui::TextWrapped("Without it, recordings are saved as a PNG sequence, which is slow and drops frames. "
                           "Install ffmpeg from ffmpeg.org, then set its path here or add it to PATH.");
    }
    if (ImGui::Button("Look Again"))
    {
        RefreshFfmpeg();
    }

    ImGui::Spacing();
    ImGui::Text("Video");
    ImGui::Separator();

    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo("Format##Recording", GetFormatName(mFormat)))
    {
        for (int i = 0; i < FormatCount; ++i)
        {
            if (ImGui::Selectable(GetFormatName(i), i == mFormat))
            {
                mFormat = i;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }

    char rateLabel[32];
    snprintf(rateLabel, sizeof(rateLabel), "%d fps", mFrameRate);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo("Frame Rate##Recording", rateLabel))
    {
        for (int rate : kFrameRates)
        {
            char label[32];
            snprintf(label, sizeof(label), "%d fps", rate);
            if (ImGui::Selectable(label, rate == mFrameRate))
            {
                mFrameRate = rate;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }

    const char* qualities[] = { "High", "Medium", "Small file" };
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::Combo("Quality##Recording", &mQuality, qualities, IM_ARRAYSIZE(qualities)))
    {
        changed = true;
    }
    ImGui::TextDisabled("Recordings are the size of the editor window. Sound is not recorded.");

    ImGui::Spacing();
    ImGui::Text("Output Folder");
    ImGui::Separator();

    if (DrawPathInput("##RecordingOutput", mOutputDir, true))
    {
        changed = true;
    }
    ImGui::TextDisabled("Saving to: %s", GetOutputDirectory().c_str());

    ImGui::Spacing();
    ImGui::Text("While Recording");
    ImGui::Separator();

    if (Polyphase::Checkbox("Draw a cursor", &mShowCursor))
    {
        changed = true;
    }
    ImGui::TextDisabled("The system cursor isn't part of the captured frame, so the editor draws its own.");
    if (Polyphase::Checkbox("Hide the Recorder panel", &mHidePanelWhileRecording))
    {
        changed = true;
    }

    if (changed)
    {
        SetDirty(true);
    }
}

void RecordingModule::LoadSettings(const rapidjson::Document& doc)
{
    mFfmpegPath              = JsonSettings::GetString(doc, "ffmpegPath", "");
    mFormat                  = JsonSettings::GetInt(doc, "format", FormatMp4);
    mFrameRate               = JsonSettings::GetInt(doc, "frameRate", 30);
    mQuality                 = JsonSettings::GetInt(doc, "quality", 0);
    mOutputDir               = JsonSettings::GetString(doc, "outputDir", "");
    mShowCursor              = JsonSettings::GetBool(doc, "showCursor", true);
    mHidePanelWhileRecording = JsonSettings::GetBool(doc, "hidePanelWhileRecording", true);

    if (mFormat < 0 || mFormat >= FormatCount) mFormat = FormatMp4;
    if (mFrameRate < 1 || mFrameRate > 120) mFrameRate = 30;
    if (mQuality < 0 || mQuality > 2) mQuality = 0;

    mFfmpegResolved = false;
}

void RecordingModule::SaveSettings(rapidjson::Document& doc)
{
    JsonSettings::SetString(doc, "ffmpegPath",              mFfmpegPath);
    JsonSettings::SetInt   (doc, "format",                  mFormat);
    JsonSettings::SetInt   (doc, "frameRate",               mFrameRate);
    JsonSettings::SetInt   (doc, "quality",                 mQuality);
    JsonSettings::SetString(doc, "outputDir",               mOutputDir);
    JsonSettings::SetBool  (doc, "showCursor",              mShowCursor);
    JsonSettings::SetBool  (doc, "hidePanelWhileRecording", mHidePanelWhileRecording);
}

bool RecordingModule::DrawPathInput(const char* label, std::string& path, bool folder)
{
    bool changed = false;

    ImGui::PushID(label);

    const float buttonWidth = 70.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float inputWidth = ImGui::GetContentRegionAvail().x - buttonWidth - spacing;

    ImGui::SetNextItemWidth(inputWidth);
    char pathBuffer[512];
    std::strncpy(pathBuffer, path.c_str(), sizeof(pathBuffer) - 1);
    pathBuffer[sizeof(pathBuffer) - 1] = '\0';
    if (ImGui::InputText("##path", pathBuffer, sizeof(pathBuffer)))
    {
        path = pathBuffer;
        changed = true;
    }

    ImGui::SameLine();

    if (ImGui::Button("Browse...", ImVec2(buttonWidth, 0)))
    {
        std::string picked;
        if (folder)
        {
            picked = SYS_SelectFolderDialog();
        }
        else
        {
            std::vector<std::string> files = SYS_OpenFileDialog();
            if (!files.empty())
            {
                picked = files[0];
            }
        }
        if (!picked.empty())
        {
            path = picked;
            changed = true;
        }
    }

    ImGui::PopID();

    return changed;
}

#endif
