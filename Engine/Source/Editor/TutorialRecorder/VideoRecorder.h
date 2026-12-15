#pragma once

#if EDITOR

// Records the editor window to a video file.
//
// Each finished frame comes back from the renderer (VulkanContext's frame
// capture), is copied into a pooled buffer on the main thread and handed to an
// encoder thread, which pipes it raw to an ffmpeg child process. The engine
// links no encoder. Without ffmpeg the thread writes a PNG sequence instead.
//
// Recording runs in real time at a fixed output frame rate: a frame that comes
// too soon is skipped, and one that comes late is written more than once, so
// the video keeps the clock's pace whatever the editor's frame rate does.
// Settings come from Preferences > External > Recording.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class ITerminalProcess;

struct RecordingStatus
{
    bool mRecording = false;
    bool mFinishing = false;        // stopped, ffmpeg still writing the file out
    bool mUsingFfmpeg = false;
    std::string mPath;              // the file, or the folder of a PNG sequence
    std::string mError;             // why the last recording failed, if it did
    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    int32_t mFrameRate = 0;
    uint64_t mFrames = 0;           // written to the output
    uint64_t mDropped = 0;          // captured but the encoder was behind
    double mSeconds = 0.0;
};

class VideoRecorder
{
public:

    static VideoRecorder* Get();

    // path is the output file; empty picks a dated name in the output folder.
    // offline is for rendering a scripted tutorial with the engine clock
    // stepped (Clock::SetFixedDelta): every rendered frame becomes exactly one
    // frame of video, and the editor waits for the encoder rather than drop one.
    bool Start(const std::string& path, std::string& outError, bool offline = false);
    void Stop();
    void Toggle();
    void Update();      // once a frame, on the main thread

    // Stops and waits for the file to be finished. For editor shutdown.
    void Shutdown();

    bool IsRecording() const { return mRecording.load(); }
    bool IsFinishing() const { return mFinishing.load(); }
    RecordingStatus GetStatus();

private:

    struct QueuedFrame
    {
        std::vector<uint8_t> mPixels;
        uint32_t mRepeat = 1;
    };

    void OnFrame(const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra);
    void EncoderThread();
    bool WriteFrame(const QueuedFrame& frame);
    void FinishOutput();
    void SetError(const std::string& error);
    void JoinEncoder();

    std::atomic<bool> mRecording{ false };
    std::atomic<bool> mFinishing{ false };
    std::atomic<bool> mStopRequested{ false };
    std::atomic<bool> mFailed{ false };
    std::atomic<uint64_t> mFramesWritten{ 0 };
    std::atomic<uint64_t> mFramesDropped{ 0 };

    // Fixed for one recording.
    std::string mPath;
    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    int32_t mFrameRate = 30;
    bool mBgra = true;
    bool mUsingFfmpeg = false;
    bool mOffline = false;
    std::condition_variable mRoomSignal;
    std::chrono::steady_clock::time_point mStartTime;
    double mLastSeconds = 0.0;

    // Main thread only.
    uint64_t mNextFrame = 0;

    std::thread mThread;
    std::mutex mQueueMutex;
    std::condition_variable mQueueSignal;
    std::deque<QueuedFrame> mQueue;
    std::vector<std::vector<uint8_t>> mFreeBuffers;

    ITerminalProcess* mProcess = nullptr;
    std::mutex mTextMutex;
    std::string mProcessOutput;     // the tail of what ffmpeg printed
    std::string mError;
};

#endif
