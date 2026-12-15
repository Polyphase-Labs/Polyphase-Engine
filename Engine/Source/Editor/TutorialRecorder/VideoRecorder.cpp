#if EDITOR

#include "VideoRecorder.h"
#include "UiAutomation.h"

#include "CliTerminal/ITerminalProcess.h"
#include "Preferences/External/RecordingModule.h"

#include "Engine.h"
#include "Log.h"

#if API_VULKAN
#include "Graphics/Vulkan/VulkanContext.h"
#endif

#include <stb_image_write.h>

#include <cstring>
#include <ctime>
#include <filesystem>

namespace
{
    // 2560x1440 is 14 MB a frame, so this is about 60 MB waiting at most.
    const size_t kMaxQueuedFrames = 4;

    const size_t kMaxProcessOutput = 4000;

    std::string TimestampName()
    {
        const std::time_t now = std::time(nullptr);
        std::tm local = {};
#if PLATFORM_WINDOWS
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char name[64];
        std::strftime(name, sizeof(name), "Recording_%Y-%m-%d_%H-%M-%S", &local);
        return name;
    }

    void PngToVector(void* context, void* data, int size)
    {
        auto* out = static_cast<std::vector<uint8_t>*>(context);
        out->insert(out->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    }
}

VideoRecorder* VideoRecorder::Get()
{
    static VideoRecorder sInstance;
    return &sInstance;
}

void VideoRecorder::SetError(const std::string& error)
{
    std::lock_guard<std::mutex> lock(mTextMutex);
    if (mError.empty())
    {
        mError = error;
    }
}

void VideoRecorder::JoinEncoder()
{
    if (mThread.joinable())
    {
        mThread.join();
    }
}

bool VideoRecorder::Start(const std::string& path, std::string& outError, bool offline)
{
    if (mRecording.load() || mFinishing.load())
    {
        outError = mRecording.load() ? "Already recording" : "The last recording is still being written";
        return false;
    }
    JoinEncoder();

#if API_VULKAN
    VulkanContext* context = GetVulkanContext();
    if (context == nullptr)
    {
        outError = "The renderer isn't running";
        return false;
    }
    if (!context->IsFrameCaptureSupported())
    {
        outError = "This display surface doesn't allow its frames to be read back";
        return false;
    }

    RecordingModule* prefs = RecordingModule::Get();
    if (prefs == nullptr)
    {
        outError = "Recording preferences aren't loaded";
        return false;
    }

    // yuv420p needs even dimensions; an odd window loses its last row or column.
    const VkExtent2D extent = context->GetSwapchainExtent();
    mWidth = extent.width & ~1u;
    mHeight = extent.height & ~1u;
    if (mWidth == 0 || mHeight == 0)
    {
        outError = "The editor window has no size";
        return false;
    }

    const VkFormat format = context->GetSwapchainFormat();
    mBgra = (format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB);
    mFrameRate = prefs->mFrameRate;

    // Looked up again if the last look found nothing, so installing ffmpeg
    // doesn't need an editor restart. Not every time: the lookup shells out.
    if (prefs->GetFfmpegPath().empty())
    {
        prefs->RefreshFfmpeg();
    }
    const std::string ffmpeg = prefs->GetFfmpegPath();
    int outputFormat = prefs->mFormat;
    if (ffmpeg.empty() && outputFormat != RecordingModule::FormatPngSequence)
    {
        LogWarning("[Recorder] ffmpeg not found, saving a PNG sequence instead. Set its path in Preferences > External > Recording.");
        outputFormat = RecordingModule::FormatPngSequence;
    }
    mUsingFfmpeg = (outputFormat != RecordingModule::FormatPngSequence);

    mPath = path;
    if (mPath.empty())
    {
        mPath = prefs->GetOutputDirectory() + TimestampName();
        if (outputFormat == RecordingModule::FormatMp4) mPath += ".mp4";
        if (outputFormat == RecordingModule::FormatWebm) mPath += ".webm";
    }

    // Tidy "a/b/../c" and mixed slashes: this path is shown to the user.
    mPath = std::filesystem::path(mPath).lexically_normal().generic_string();

    std::error_code fsError;
    const std::filesystem::path target(mPath);
    std::filesystem::create_directories(mUsingFfmpeg ? target.parent_path() : target, fsError);
    if (fsError)
    {
        outError = "Couldn't create the output folder: " + fsError.message();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mTextMutex);
        mError.clear();
        mProcessOutput.clear();
    }

    if (mUsingFfmpeg)
    {
        TerminalLaunchConfig config;
        config.mExecutable = ffmpeg;
        config.mArgs =
        {
            "-y", "-hide_banner", "-loglevel", "error",
            "-f", "rawvideo", "-pix_fmt", mBgra ? "bgra" : "rgba",
            "-video_size", std::to_string(mWidth) + "x" + std::to_string(mHeight),
            "-framerate", std::to_string(mFrameRate),
            "-i", "-",
            "-an",
        };

        const std::string crf = std::to_string(prefs->GetCrf());
        if (outputFormat == RecordingModule::FormatWebm)
        {
            config.mArgs.insert(config.mArgs.end(),
                { "-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "6", "-row-mt", "1", "-crf", crf, "-b:v", "0", "-pix_fmt", "yuv420p" });
        }
        else
        {
            // veryfast keeps up with a live feed; faststart puts the index up
            // front so the file plays from a web page before it has all loaded.
            config.mArgs.insert(config.mArgs.end(),
                { "-c:v", "libx264", "-preset", "veryfast", "-crf", crf, "-pix_fmt", "yuv420p", "-movflags", "+faststart" });
        }
        config.mArgs.push_back(mPath);

        mProcess = CreateTerminalProcess();
        mProcess->SetOutputCallback([this](TerminalEntryKind, std::string text)
        {
            std::lock_guard<std::mutex> lock(mTextMutex);
            mProcessOutput += text;
            if (mProcessOutput.size() > kMaxProcessOutput)
            {
                mProcessOutput.erase(0, mProcessOutput.size() - kMaxProcessOutput);
            }
        });

        std::string launchError;
        if (!mProcess->Start(config, launchError))
        {
            delete mProcess;
            mProcess = nullptr;
            outError = "Couldn't start ffmpeg: " + launchError;
            return false;
        }
    }

    mFramesWritten = 0;
    mFramesDropped = 0;
    mNextFrame = 0;
    mLastSeconds = 0.0;
    mStopRequested = false;
    mFailed = false;
    mOffline = offline;
    mStartTime = std::chrono::steady_clock::now();
    mRecording = true;

    mThread = std::thread([this]() { EncoderThread(); });

    // The OS cursor isn't in the swapchain image, so the editor draws one.
    UiAutomation::Get()->SetFollowMouse(prefs->mShowCursor);

    context->SetFrameCaptureCallback([this](const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra)
    {
        OnFrame(pixels, width, height, bgra);
    });

    // No log line here: the viewport's on-screen log would put it in the video.
    return true;
#else
    (void)path;
    outError = "Recording needs the Vulkan renderer";
    return false;
#endif
}

void VideoRecorder::Stop()
{
    if (!mRecording.load())
        return;

#if API_VULKAN
    if (GetVulkanContext() != nullptr)
    {
        GetVulkanContext()->SetFrameCaptureCallback(nullptr);
    }
#endif
    UiAutomation::Get()->SetFollowMouse(false);

    mLastSeconds = mOffline
        ? (double)mNextFrame / (double)mFrameRate
        : std::chrono::duration<double>(std::chrono::steady_clock::now() - mStartTime).count();

    // The encoder thread drains what is queued, closes ffmpeg's input and
    // waits for it to finish the file, so the editor doesn't hitch here.
    mFinishing = true;
    mRecording = false;
    mStopRequested = true;
    mQueueSignal.notify_all();
}

void VideoRecorder::Update()
{
    // The encoder thread can't stop a recording itself: Stop swaps out the
    // capture callback, and that belongs to the main thread.
    if (mFailed.load() && mRecording.load())
    {
        Stop();
    }
}

void VideoRecorder::Toggle()
{
    if (mRecording.load())
    {
        Stop();
        return;
    }

    std::string error;
    if (!Start("", error))
    {
        SetError(error);
        LogError("[Recorder] %s", error.c_str());
    }
}

void VideoRecorder::Shutdown()
{
    Stop();
    JoinEncoder();
}

RecordingStatus VideoRecorder::GetStatus()
{
    RecordingStatus status;
    status.mRecording = mRecording.load();
    status.mFinishing = mFinishing.load();
    status.mUsingFfmpeg = mUsingFfmpeg;
    status.mPath = mPath;
    status.mWidth = mWidth;
    status.mHeight = mHeight;
    status.mFrameRate = mFrameRate;
    status.mFrames = mFramesWritten.load();
    status.mDropped = mFramesDropped.load();
    status.mSeconds = status.mRecording
        ? std::chrono::duration<double>(std::chrono::steady_clock::now() - mStartTime).count()
        : mLastSeconds;
    {
        std::lock_guard<std::mutex> lock(mTextMutex);
        status.mError = mError;
    }
    return status;
}

// Main thread, from the renderer, once per rendered frame.
void VideoRecorder::OnFrame(const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra)
{
    (void)bgra;
    if (!mRecording.load() || mFailed.load() || pixels == nullptr)
        return;

    // Which output frame the clock says is due. Ahead of it: skip this one.
    // Behind it: this frame stands in for the ones that were missed.
    // Offline, the engine clock is stepping a frame at a time, so every frame
    // is due exactly once and none may be lost.
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - mStartTime).count();
    const uint64_t due = mOffline ? mNextFrame : (uint64_t)(elapsed * mFrameRate);
    if (due < mNextFrame)
        return;

    QueuedFrame frame;
    {
        std::unique_lock<std::mutex> lock(mQueueMutex);
        if (mOffline)
        {
            mRoomSignal.wait(lock, [this]() { return mQueue.size() < kMaxQueuedFrames || mFailed.load(); });
            if (mFailed.load())
            {
                return;
            }
        }
        if (mQueue.size() >= kMaxQueuedFrames)
        {
            // The encoder is behind. Not advancing mNextFrame means the next
            // frame that does fit repeats to cover this one, so time holds.
            ++mFramesDropped;
            return;
        }
        if (!mFreeBuffers.empty())
        {
            frame.mPixels = std::move(mFreeBuffers.back());
            mFreeBuffers.pop_back();
        }
    }

    const size_t rowBytes = (size_t)mWidth * 4;
    frame.mPixels.resize(rowBytes * mHeight);

    if (width == mWidth && height >= mHeight)
    {
        memcpy(frame.mPixels.data(), pixels, frame.mPixels.size());
    }
    else
    {
        // The window was resized mid-recording. ffmpeg was told one size, so
        // keep it: the top-left of the new frame, black where it falls short.
        memset(frame.mPixels.data(), 0, frame.mPixels.size());
        const size_t copyBytes = (size_t)(width < mWidth ? width : mWidth) * 4;
        const uint32_t copyRows = height < mHeight ? height : mHeight;
        for (uint32_t row = 0; row < copyRows; ++row)
        {
            memcpy(frame.mPixels.data() + rowBytes * row, pixels + (size_t)width * 4 * row, copyBytes);
        }
    }

    frame.mRepeat = (uint32_t)(due - mNextFrame + 1);
    mNextFrame = due + 1;

    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        mQueue.push_back(std::move(frame));
    }
    mQueueSignal.notify_one();
}

bool VideoRecorder::WriteFrame(const QueuedFrame& frame)
{
    if (mUsingFfmpeg)
    {
        for (uint32_t i = 0; i < frame.mRepeat; ++i)
        {
            if (mProcess == nullptr || !mProcess->WriteStdin((const char*)frame.mPixels.data(), frame.mPixels.size()))
            {
                return false;
            }
            ++mFramesWritten;
        }
        return true;
    }

    // PNG sequence. Encode once, write it for each frame it stands in for.
    std::vector<uint8_t> rgba(frame.mPixels.size());
    const uint8_t* source = frame.mPixels.data();
    for (size_t i = 0; i < rgba.size(); i += 4)
    {
        rgba[i + 0] = mBgra ? source[i + 2] : source[i + 0];
        rgba[i + 1] = source[i + 1];
        rgba[i + 2] = mBgra ? source[i + 0] : source[i + 2];
        rgba[i + 3] = 255;
    }

    std::vector<uint8_t> png;
    if (!stbi_write_png_to_func(PngToVector, &png, (int)mWidth, (int)mHeight, 4, rgba.data(), (int)mWidth * 4))
    {
        return false;
    }

    for (uint32_t i = 0; i < frame.mRepeat; ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "/frame_%06llu.png", (unsigned long long)mFramesWritten.load());
        FILE* file = fopen((mPath + name).c_str(), "wb");
        if (file == nullptr)
        {
            return false;
        }
        const bool ok = fwrite(png.data(), 1, png.size(), file) == png.size();
        fclose(file);
        if (!ok)
        {
            return false;
        }
        ++mFramesWritten;
    }
    return true;
}

void VideoRecorder::EncoderThread()
{
    bool failed = false;

    for (;;)
    {
        QueuedFrame frame;
        {
            std::unique_lock<std::mutex> lock(mQueueMutex);
            mQueueSignal.wait(lock, [this]() { return !mQueue.empty() || mStopRequested.load(); });
            if (mQueue.empty())
            {
                break;
            }
            frame = std::move(mQueue.front());
            mQueue.pop_front();
        }

        if (!failed && !WriteFrame(frame))
        {
            failed = true;
            mFailed = true;
            SetError(mUsingFfmpeg ? "ffmpeg stopped taking frames" : "Couldn't write a frame to the output folder");
            LogError("[Recorder] Stopped: the output can't be written to");
        }

        {
            std::lock_guard<std::mutex> lock(mQueueMutex);
            mFreeBuffers.push_back(std::move(frame.mPixels));
        }
        mRoomSignal.notify_all();
    }

    FinishOutput();

    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        mFreeBuffers.clear();
        mQueue.clear();
    }
    mFinishing = false;
}

void VideoRecorder::FinishOutput()
{
    if (mProcess == nullptr)
    {
        LogDebug("[Recorder] Saved %llu frames to %s", (unsigned long long)mFramesWritten.load(), mPath.c_str());
        return;
    }

    // End of input is ffmpeg's cue to flush the encoder and write the index.
    mProcess->RequestStop();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (mProcess->IsRunning() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (mProcess->IsRunning())
    {
        mProcess->ForceKill();
        SetError("ffmpeg didn't finish the file in time and was stopped");
    }
    mProcess->Join();

    const int exitCode = mProcess->GetExitCode();
    if (exitCode != 0)
    {
        std::string output;
        {
            std::lock_guard<std::mutex> lock(mTextMutex);
            output = mProcessOutput;
        }
        SetError("ffmpeg exited with code " + std::to_string(exitCode) + (output.empty() ? "" : ": " + output));
        LogError("[Recorder] ffmpeg exited with code %d. %s", exitCode, output.c_str());
    }
    else
    {
        LogDebug("[Recorder] Saved %llu frames to %s", (unsigned long long)mFramesWritten.load(), mPath.c_str());
    }

    delete mProcess;
    mProcess = nullptr;
}

#endif
