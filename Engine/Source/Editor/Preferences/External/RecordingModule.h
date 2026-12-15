#pragma once

#if EDITOR

#include "../PreferencesModule.h"

#include <string>

/**
 * @brief Preferences for recording the editor window (External/Recording).
 *
 * Holds where ffmpeg is, what to encode, and where recordings go. The
 * recorder pipes raw frames to ffmpeg; without one it falls back to a PNG
 * sequence. See TutorialRecorder/VideoRecorder.h.
 */
class RecordingModule : public PreferencesModule
{
public:
    DECLARE_PREFERENCES_MODULE(RecordingModule)

    enum Format
    {
        FormatMp4 = 0,
        FormatWebm,
        FormatPngSequence,
        FormatCount
    };

    RecordingModule();
    virtual ~RecordingModule();

    static RecordingModule* Get() { return sInstance; }

    virtual const char* GetName() const override { return GetStaticName(); }
    virtual const char* GetParentPath() const override { return GetStaticParentPath(); }
    virtual void Render() override;
    virtual void LoadSettings(const rapidjson::Document& doc) override;
    virtual void SaveSettings(rapidjson::Document& doc) override;

    // The ffmpeg to run, or empty. Looked up once and remembered, because the
    // PATH search shells out; RefreshFfmpeg looks again.
    const std::string& GetFfmpegPath();
    const std::string& GetFfmpegVersion();
    void RefreshFfmpeg();

    // Always ends in a slash. <Project>/Recordings/ unless one is set.
    std::string GetOutputDirectory() const;

    int GetCrf() const;
    static const char* GetFormatName(int format);

    std::string mFfmpegPath;            // a file, a folder holding it, or blank for PATH
    int         mFormat = FormatMp4;
    int         mFrameRate = 30;
    int         mQuality = 0;           // 0 high, 1 medium, 2 small
    std::string mOutputDir;
    bool        mShowCursor = true;
    bool        mHidePanelWhileRecording = true;

private:
    bool DrawPathInput(const char* label, std::string& path, bool folder);

    static RecordingModule* sInstance;

    bool        mFfmpegResolved = false;
    std::string mResolvedFfmpeg;
    std::string mFfmpegVersion;
};

#endif
