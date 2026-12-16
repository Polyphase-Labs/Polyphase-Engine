#pragma once

#include "Asset.h"

class POLYPHASE_API SoundWave : public Asset
{
public:

    DECLARE_ASSET(SoundWave, Asset);

    SoundWave();
    ~SoundWave();

    virtual void LoadStream(Stream& stream, Platform platform) override;
    virtual void SaveStream(Stream& stream, Platform platform) override;
    virtual void Create() override;
    virtual void Destroy() override;
    virtual bool Import(const std::string& path, ImportOptions* options) override;
    virtual void GatherProperties(std::vector<Property>& outProps) override;
    virtual glm::vec4 GetTypeColor() override;
    virtual const char* GetTypeName() override;
    virtual const char* GetTypeImportExt() override;

    void SetPcmData(uint8_t* data, uint32_t size, uint32_t numSamples, uint32_t bitsPerSample, uint32_t numChannels, uint32_t sampleRate);

    // Decode an in-memory WAV (8 or 16 bit PCM) or Ogg Vorbis (mono or stereo)
    // buffer into `out` and Create() it. Format detected via magic bytes:
    // RIFF/WAVE for WAV, "OggS" for OGG. formatHint ("wav"/"ogg") is only used
    // when the bytes match neither. Runtime-safe.
    static bool LoadFromMemory(const uint8_t* data, size_t size, const char* formatHint, SoundWave& out);

    // Set `out` up to play a WAV (8/16 bit PCM) or Ogg Vorbis file from disk in
    // small chunks. Only the header is read here; nothing is decoded up front,
    // so a long track costs a read buffer rather than its whole PCM. Plays
    // through the same calls as any other sound. 2D only, and at most a few at once.
    static bool OpenFileStream(const std::string& path, SoundWave& out);

    void SetVolumeMultiplier(float volume);
    float GetVolumeMultiplier() const;

    void SetPitchMultiplier(float pitch);
    float GetPitchMultiplier() const;

    void SetAudioClass(int8_t audioClass);
    int8_t GetAudioClass() const;

    uint8_t* GetWaveData() const;
    uint32_t GetWaveDataSize() const;

    // Streaming (long BGM): when set, LoadStream does NOT decode the whole PCM into
    // RAM. Instead it records where the PCM lives in the .oct so AudioManager can
    // stream it from disk in chunks. GetWaveData() returns nullptr for these.
    bool IsStreaming() const { return mStreaming; }
    uint64_t GetStreamPcmOffset() const { return mStreamPcmOffset; }
    uint32_t GetStreamPcmSize() const { return mStreamPcmSize; }
    // Set when the PCM comes from a loose file (OpenFileStream) rather than the asset's .oct.
    const std::string& GetStreamFilePath() const { return mStreamFilePath; }
    bool IsStreamVorbis() const { return mStreamVorbis; }

    uint32_t GetNumChannels() const;
    uint32_t GetBitsPerSample() const;
    uint32_t GetSampleRate() const;
    // Interleaved sample count (frames * channels).
    uint32_t GetNumSamples() const;
    // Per-channel sample count; what playback cursors and durations are measured in.
    uint32_t GetNumFrames() const;
    uint32_t GetBlockAlign() const;
    uint32_t GetByteRate() const;

    float GetDuration() const;

protected:

    static bool HandlePropChange(Datum* datum, uint32_t index, const void* newValue);

    // Parsed view of a RIFF/WAVE buffer. mPcm points into the source buffer.
    struct WavInfo
    {
        uint16_t mNumChannels = 0;
        uint16_t mBlockAlign = 0;
        uint16_t mBitsPerSample = 0;
        uint32_t mSampleRate = 0;
        uint32_t mByteRate = 0;
        const uint8_t* mPcm = nullptr;
        uint32_t mPcmSize = 0;
    };

    // Walks the RIFF chunks (skipping LIST/fact/JUNK/etc.) to find fmt + data.
    // Validates PCM format, 8/16-bit, 1/2 channels. Logs and returns false on failure.
    static bool ParseWav(const uint8_t* data, size_t size, const char* debugName, WavInfo& out);

    uint8_t* mWaveData = nullptr;
    uint32_t mWaveDataSize = 0;

    uint8_t* mCompressedData = nullptr;
    uint32_t mCompressedSize = 0;

    // Properties
    float mVolumeMultiplier = 1.0f;
    float mPitchMultiplier = 1.0f;
    int8_t mAudioClass = 0;
    bool mCompress = false;
    bool mCompressInternal = false;
    bool mStreaming = false;

    // Streaming metadata (valid when mStreaming): where the raw PCM lives in the
    // .oct file, so it can be re-opened and read in chunks instead of resident.
    uint64_t mStreamPcmOffset = 0;
    uint32_t mStreamPcmSize = 0;
    std::string mStreamFilePath;
    bool mStreamVorbis = false;

    // Soundwave Format
    uint32_t mNumChannels = 1;
    uint32_t mBitsPerSample = 8;
    uint32_t mSampleRate = 22050;
    uint32_t mNumSamples = 0;
    uint32_t mBlockAlign = 0;
    uint32_t mByteRate = 0;
};
