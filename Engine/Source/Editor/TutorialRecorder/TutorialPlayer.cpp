#if EDITOR

#include "TutorialPlayer.h"
#include "VideoRecorder.h"

#include "Engine.h"
#include "Log.h"
#include "Stream.h"
#include "System/System.h"

#include <cstdio>

namespace
{
    // Input stays the script's for the whole run, however long a step waits.
    const float kRunHoldSeconds = 100000.0f;

    std::string StripExtension(const std::string& path)
    {
        const size_t slash = path.find_last_of("/\\");
        const size_t dot = path.find_last_of('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        {
            return path.substr(0, dot);
        }
        return path;
    }

    std::string SrtTime(double seconds)
    {
        if (seconds < 0.0) seconds = 0.0;
        const long long ms = (long long)(seconds * 1000.0 + 0.5);
        char text[32];
        snprintf(text, sizeof(text), "%02lld:%02lld:%02lld,%03lld",
                 ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60, ms % 1000);
        return text;
    }

    bool WriteTextFile(const std::string& path, const std::string& text)
    {
        FILE* file = fopen(path.c_str(), "wb");
        if (file == nullptr)
        {
            return false;
        }
        const bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
        fclose(file);
        return ok;
    }
}

TutorialPlayer* TutorialPlayer::Get()
{
    static TutorialPlayer sInstance;
    return &sInstance;
}

bool TutorialPlayer::StartFile(const std::string& path, std::string& outError)
{
    Stream stream;
    if (!SYS_DoesFileExist(path.c_str(), false) || !stream.ReadFile(path.c_str(), false))
    {
        outError = "Couldn't read " + path;
        return false;
    }

    TutorialScript script;
    if (!ParseTutorialScript(std::string(stream.GetData(), stream.GetSize()), script, outError))
    {
        return false;
    }
    if (script.mName.empty())
    {
        const size_t slash = path.find_last_of("/\\");
        script.mName = StripExtension(slash == std::string::npos ? path : path.substr(slash + 1));
    }
    return Start(script, outError);
}

bool TutorialPlayer::Start(const TutorialScript& script, std::string& outError)
{
    UiAutomation* ui = UiAutomation::Get();
    if (mRunning || ui->IsBusy())
    {
        outError = "Something is already driving the editor";
        return false;
    }
    if (script.mActions.empty())
    {
        outError = "The script has no steps";
        return false;
    }

    mRecording = false;
    if (script.mRecord)
    {
        VideoRecorder* recorder = VideoRecorder::Get();
        if (!recorder->Start(script.mOutput, outError, true))
        {
            return false;
        }
        mRecording = true;

        // One rendered frame is one frame of video from here to Finish.
        const int32_t frameRate = recorder->GetStatus().mFrameRate;
        SetFixedDeltaTime(1.0f / (float)(frameRate > 0 ? frameRate : 30));
    }

    mName = script.mName;
    mLast = TutorialStatus();
    mPreviousHold = ui->GetHoldSeconds();
    ui->SetHoldSeconds(kRunHoldSeconds);
    ui->ClearLastError();
    ui->BeginTimeline();

    mBaseCompleted = ui->GetCompletedCount();
    for (const UiAction& action : script.mActions)
    {
        ui->Enqueue(action);
    }

    // A beat on the last frame, so the video doesn't end on the final click.
    UiAction tail;
    tail.mType = UiActionType::Wait;
    tail.mSeconds = 0.75f;
    ui->Enqueue(tail);

    mActionsTotal = (uint32_t)script.mActions.size() + 1;
    mRunning = true;
    return true;
}

void TutorialPlayer::Stop()
{
    if (mRunning)
    {
        UiAutomation::Get()->Abort("Stopped");
    }
}

void TutorialPlayer::Update()
{
    // The queue empties when the last step finishes, and when one fails.
    if (mRunning && !UiAutomation::Get()->IsBusy())
    {
        Finish();
    }
}

void TutorialPlayer::Finish()
{
    UiAutomation* ui = UiAutomation::Get();

    mLast = TutorialStatus();
    mLast.mName = mName;
    mLast.mError = ui->GetLastError();
    mLast.mSeconds = ui->GetTimelineTime();
    mLast.mActionsDone = ui->GetCompletedCount() - mBaseCompleted;
    mLast.mActionsTotal = mActionsTotal;

    // Closes the caption still showing, so it has an end time to write.
    ui->EndTimeline();

    if (mRecording)
    {
        VideoRecorder* recorder = VideoRecorder::Get();
        recorder->Stop();
        SetFixedDeltaTime(0.0f);

        const RecordingStatus recording = recorder->GetStatus();
        mLast.mVideo = recording.mPath;

        // A failed recording has no video to sit beside.
        if (recording.mError.empty())
        {
            const std::string base = recording.mUsingFfmpeg ? StripExtension(recording.mPath) : recording.mPath + "/captions";
            if (!ui->GetCaptions().empty())
            {
                mLast.mCaptions = base + ".srt";
                WriteCaptions(mLast.mCaptions);
            }
            if (!ui->GetChapters().empty())
            {
                mLast.mChapters = base + ".chapters.txt";
                WriteChapters(mLast.mChapters);
            }
        }
        else if (mLast.mError.empty())
        {
            mLast.mError = recording.mError;
        }
    }

    ui->SetHoldSeconds(mPreviousHold);
    ui->Release();

    if (!mLast.mError.empty())
    {
        LogError("[Tutorial] '%s' stopped at step action %u of %u: %s",
                 mName.c_str(), mLast.mActionsDone + 1, mActionsTotal, mLast.mError.c_str());
    }

    mRunning = false;
    mRecording = false;
}

void TutorialPlayer::WriteCaptions(const std::string& path)
{
    const double end = UiAutomation::Get()->GetTimelineTime();

    std::string text;
    int index = 1;
    for (const UiCaption& caption : UiAutomation::Get()->GetCaptions())
    {
        const double captionEnd = caption.mEnd >= 0.0 ? caption.mEnd : end;
        if (captionEnd <= caption.mStart)
            continue;

        text += std::to_string(index++) + "\n";
        text += SrtTime(caption.mStart) + " --> " + SrtTime(captionEnd) + "\n";
        text += caption.mText + "\n\n";
    }

    if (!WriteTextFile(path, text))
    {
        LogError("[Tutorial] Couldn't write %s", path.c_str());
    }
}

// One "MM:SS Title" per line, the form video sites read chapter lists in.
void TutorialPlayer::WriteChapters(const std::string& path)
{
    std::string text;
    for (const UiChapter& chapter : UiAutomation::Get()->GetChapters())
    {
        const int seconds = (int)chapter.mTime;
        char stamp[32];
        if (seconds >= 3600)
        {
            snprintf(stamp, sizeof(stamp), "%d:%02d:%02d ", seconds / 3600, (seconds / 60) % 60, seconds % 60);
        }
        else
        {
            snprintf(stamp, sizeof(stamp), "%02d:%02d ", seconds / 60, seconds % 60);
        }
        text += stamp + chapter.mTitle + "\n";
    }

    if (!WriteTextFile(path, text))
    {
        LogError("[Tutorial] Couldn't write %s", path.c_str());
    }
}

TutorialStatus TutorialPlayer::GetStatus() const
{
    if (!mRunning)
    {
        return mLast;
    }

    TutorialStatus status;
    status.mRunning = true;
    status.mRecording = mRecording;
    status.mName = mName;
    status.mActionsDone = UiAutomation::Get()->GetCompletedCount() - mBaseCompleted;
    status.mActionsTotal = mActionsTotal;
    status.mSeconds = UiAutomation::Get()->GetTimelineTime();
    return status;
}

#endif
