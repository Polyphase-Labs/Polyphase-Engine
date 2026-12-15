#pragma once

#if EDITOR

// Plays a tutorial script (TutorialScript.h) through UiAutomation and, when
// the script asks, renders it to a video.
//
// A recorded run steps the engine clock by one video frame per rendered frame,
// so the result doesn't depend on how fast the machine draws: no frame is
// skipped or repeated, and the same script gives the same video. Captions go
// to a .srt beside the video and chapters to a .chapters.txt, both timed in
// video time.

#include "TutorialScript.h"

#include <cstdint>
#include <string>

struct TutorialStatus
{
    bool mRunning = false;
    bool mRecording = false;
    std::string mName;
    uint32_t mActionsDone = 0;
    uint32_t mActionsTotal = 0;
    double mSeconds = 0.0;      // on the script's timeline
    std::string mError;         // why the last run stopped early, if it did
    std::string mVideo;
    std::string mCaptions;
    std::string mChapters;
};

class TutorialPlayer
{
public:

    static TutorialPlayer* Get();

    bool Start(const TutorialScript& script, std::string& outError);
    bool StartFile(const std::string& path, std::string& outError);
    void Stop();
    void Update();      // once a frame, on the main thread

    bool IsRunning() const { return mRunning; }
    TutorialStatus GetStatus() const;

private:

    void Finish();
    void WriteCaptions(const std::string& path);
    void WriteChapters(const std::string& path);

    bool mRunning = false;
    bool mRecording = false;
    std::string mName;
    uint32_t mBaseCompleted = 0;
    uint32_t mActionsTotal = 0;
    float mPreviousHold = 2.0f;

    TutorialStatus mLast;
};

#endif
