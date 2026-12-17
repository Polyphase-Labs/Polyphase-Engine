#include "Assets/SoundWave.h"

#include "Log.h"
#include "Stream.h"
#include "Property.h"
#include "AudioManager.h"

#include "Audio/Audio.h"
#include "System/System.h"

#if EDITOR
#include "SoundWaveImportFixup/SoundWaveImportFixupModal.h"
#endif

FORCE_LINK_DEF(SoundWave);
DEFINE_ASSET(SoundWave);

// This is causing very loud sound corruption on 3DS, need to
// debug this if we are going to turn it back on.
#define LQ_CONSOLE_AUDIO 0

bool SoundWave::HandlePropChange(Datum* datum, uint32_t index, const void* newValue)
{
    Property* prop = static_cast<Property*>(datum);
    SoundWave* soundWave = (SoundWave*)prop->mOwner;
    bool handled = false;

    if (prop->mName == "Play")
    {
        AudioManager::PlaySound2D(soundWave);
        handled = true;
    }
    else if (prop->mName == "Stop")
    {
        AudioManager::StopSounds(soundWave);
        handled = true;
    }
    else
    {
        HandleAssetPropChange(datum, index, newValue);
    }

    return handled;
}

SoundWave::SoundWave()
{
    mType = SoundWave::GetStaticType();
}

SoundWave::~SoundWave()
{

}

void SoundWave::LoadStream(Stream& stream, Platform platform)
{
    Asset::LoadStream(stream, platform);

    // Properties
    mVolumeMultiplier = stream.ReadFloat();
    mPitchMultiplier = stream.ReadFloat();
    mAudioClass = stream.ReadInt8();
    mCompress = stream.ReadBool();
    mCompressInternal = stream.ReadBool();
    mStreaming = (mVersion >= ASSET_VERSION_SOUNDWAVE_STREAMING) ? stream.ReadBool() : false;

    // Waveform Format
    mNumChannels = stream.ReadUint32();
    mBitsPerSample = stream.ReadUint32();
    mSampleRate = stream.ReadUint32();
    mNumSamples = stream.ReadUint32();
    mBlockAlign = stream.ReadUint32();
    mByteRate = stream.ReadUint32();

    bool compressed = stream.ReadBool();

    if (compressed)
    {
        uint32_t compressedSize = stream.ReadUint32();
        OCT_UNUSED(compressedSize); // Unused in non-editor

#if EDITOR
        // In Editor, we want to keep the compressed data around so in case we save the file again,
        // we won't be recompressing the sound a second time (adding more artifacts / distortion).
        mCompressedData = new uint8_t[compressedSize];
        mCompressedSize = compressedSize;
        memcpy(mCompressedData, stream.GetData() + stream.GetPos(), compressedSize);
#endif

        Stream outStream;
        PcmFormat format;
        format.mBytesPerSample = (mBitsPerSample / 8);
        format.mNumChannels = mNumChannels;
        format.mSampleRate = mSampleRate;
        AUD_DecodeVorbis(stream, outStream, format);

        mWaveDataSize = outStream.GetSize();
        mWaveData = AUD_AllocWaveBuffer(mWaveDataSize);
        if (mWaveData != nullptr)
        {
            memcpy(mWaveData, outStream.GetData(), mWaveDataSize);
        }
        else
        {
            LogWarning("SoundWave::LoadStream: AUD_AllocWaveBuffer(%u) failed; sound disabled.", mWaveDataSize);
            mWaveDataSize = 0;
        }
    }
    else
    {
        // Waveform
        mWaveDataSize = stream.ReadUint32();

        // Streaming: don't decode the whole PCM into RAM. Record where it lives in
        // the .oct (the current stream position IS the file byte offset, since the
        // whole file was loaded into this Stream) and its size, then bail — the
        // AudioManager streaming pump re-opens the file and reads it in chunks.
        //
        // ONLY at runtime. In the editor the asset must fully load its PCM: packaging
        // re-serializes this in-memory SoundWave via SaveStream, and a skipped load
        // would write waveDataSize=0 — shipping a streaming .oct with no audio (the
        // "0 PCM bytes" bug). The RAM win only matters on the memory-tight console
        // runtime anyway; the editor host has room to spare.
#if !EDITOR
        if (mStreaming && mWaveDataSize > 0)
        {
            mStreamPcmOffset = (uint64_t)stream.GetPos();
            mStreamPcmSize   = mWaveDataSize;
            mWaveData        = nullptr;
            mWaveDataSize    = 0;
            return;   // skip the resident allocation + AUD_ProcessWaveBuffer
        }
#endif

        // A capped LoadFile (GetLoadByteCap) can hand us a truncated stream. That's
        // harmless for the streaming path above (it never reads the PCM), but a
        // non-streaming clip whose PCM didn't fully load would run Stream::Read off
        // the end and assert. Detect the shortfall and disable the sound gracefully.
        if ((uint64_t)stream.GetPos() + (uint64_t)mWaveDataSize > (uint64_t)stream.GetSize())
        {
            LogWarning("SoundWave::LoadStream: '%s' PCM (%u bytes) exceeds the load cap and is not "
                       "marked streaming; sound disabled. Mark large audio as streaming.",
                       GetName().c_str(), mWaveDataSize);
            mWaveData = nullptr;
            mWaveDataSize = 0;
            return;
        }

        mWaveData = AUD_AllocWaveBuffer(mWaveDataSize);
        if (mWaveData != nullptr)
        {
            stream.ReadBytes(mWaveData, mWaveDataSize);
        }
        else
        {
            // Advance stream past the wave data so subsequent reads stay aligned,
            // then mark the asset as empty.
            LogWarning("SoundWave::LoadStream: AUD_AllocWaveBuffer(%u) failed; sound disabled.", mWaveDataSize);
            stream.SetPos(stream.GetPos() + mWaveDataSize);
            mWaveDataSize = 0;
        }
    }

    AUD_ProcessWaveBuffer(this);
}

void SoundWave::SaveStream(Stream& stream, Platform platform)
{
    Asset::SaveStream(stream, platform);

    // Properties
    stream.WriteFloat(mVolumeMultiplier);
    stream.WriteFloat(mPitchMultiplier);
    stream.WriteInt8(mAudioClass);
    stream.WriteBool(mCompress);
    stream.WriteBool(mCompressInternal);
    stream.WriteBool(mStreaming);   // ASSET_VERSION_SOUNDWAVE_STREAMING

    uint32_t numChannels = mNumChannels;
    uint32_t bitsPerSample = mBitsPerSample;
    uint32_t sampleRate = mSampleRate;
    uint32_t numSamples = mNumSamples;
    uint32_t blockAlign = mBlockAlign;
    uint32_t byteRate = mByteRate;

    uint8_t* waveData = mWaveData;
    uint32_t waveDataSize = mWaveDataSize;

    uint8_t* lqWaveData = nullptr;
    bool lqConvert = false;

#if LQ_CONSOLE_AUDIO
    if (platform == Platform::GameCube ||
        platform == Platform::Wii ||
        platform == Platform::N3DS)
    {
        // Maybe only temporary, these platforms will use low-quality audio.
        // In the future allow compressing to OGG
        lqConvert = true;

        lqWaveData = new uint8_t[mNumSamples];
        memset(lqWaveData, 0, mNumSamples);

        const uint8_t* srcData = mWaveData;
        uint8_t* dstData = lqWaveData;

        uint32_t numSamples = mNumSamples;
        uint32_t lqWaveDataSize = mWaveDataSize;

        // First convert all samples to 8 bit
        for (uint32_t i = 0; i < numSamples; ++i)
        {
            if (mBitsPerSample == 8)
            {
                *dstData = *srcData;

                dstData++;
                srcData++;
            }
            else
            {
                int16_t sample16;
                memcpy(&sample16, srcData, sizeof(int16_t));
                uint8_t sample8 = (uint8_t)((sample16 + 32768) >> 8);
                *dstData = sample8;

                dstData++;
                srcData += 2;
            }
        }

        if (mBitsPerSample == 16)
        {
            lqWaveDataSize /= 2;
        }

        // Then convert to mono by averaging left + right channels
        if (mNumChannels == 2)
        {
            for (uint32_t i = 0; i < numSamples / 2; ++i)
            {
                uint8_t sample1 = lqWaveData[i * 2 + 0];
                uint8_t sample2 = lqWaveData[i * 2 + 1];

                float sampleAvg = (float(sample1) + float(sample2)) / 2.0f;
                lqWaveData[i] = uint8_t(sampleAvg + 0.5);
            }

            numSamples /= 2;
            lqWaveDataSize /= 2;
        }

        // Lastly merge samples to make 22050 Hz (if original is 44100 Hz).
        uint32_t lowSampleRate = mSampleRate;
        if (mSampleRate == 44100)
        {
            lowSampleRate = 22050;

            for (uint32_t i = 0; i < numSamples / 2; ++i)
            {
                uint8_t sample1 = lqWaveData[i * 2 + 0];
                uint8_t sample2 = lqWaveData[i * 2 + 1];

                float sampleAvg = (float(sample1) + float(sample2)) / 2.0f;
                lqWaveData[i] = uint8_t(sampleAvg + 0.5);
            }

            numSamples /= 2;
            lqWaveDataSize /= 2;
        }

        // Then write the data to stream (using mono, 8-bit, 22050 Hz settings)
        numChannels = 1;
        bitsPerSample = 8;
        sampleRate = lowSampleRate;
        numSamples = numSamples;
        blockAlign = 1;
        byteRate = lowSampleRate;

        waveData = lqWaveData;
        waveDataSize = lqWaveDataSize;
    }
#endif

    // Waveform Format
    stream.WriteUint32(numChannels);
    stream.WriteUint32(bitsPerSample);
    stream.WriteUint32(sampleRate);
    stream.WriteUint32(numSamples);
    stream.WriteUint32(blockAlign);
    stream.WriteUint32(byteRate);

    bool compress = mCompress;
    if (platform == Platform::Count)
    {
        // In editor, we only compress the data (destructive) if the compress internal flag is set.
        // This feature is to reduce file sizes for big sounds like music. But once you compress internally,
        // storing the data uncompressed later will not result in any better audio. Use only when needed.
        compress = (mCompress && mCompressInternal);
    }
    else if (platform != Platform::Windows)
    {
        // ANY non-Windows build target ships SoundWave assets DECOMPRESSED.
        // This includes Linux (engine treats addon-target consoles like
        // PS2 / Dreamcast as basePlatform=Linux), GameCube, Wii, N3DS,
        // Android, etc.
        //
        // Runtime Vorbis decode requires IEC559 float semantics (NaN,
        // denormals, Inf) that several console FPUs don't provide — PS2
        // R5900 EE silently produces zeros from ops that should NaN-out,
        // so Vorbis-decoded buffers end up as 0x80-filled silence.
        //
        // The trade-off: shipping raw PCM on Linux desktop bloats Linux
        // builds. Acceptable because Linux ports usually run on
        // hardware with disk space to spare, and the runtime cost of
        // Vorbis-decode-at-load is a startup-time stutter even when it
        // works. Storage > load time = good trade for all non-Windows.
        compress = false;
    }

    // Streaming reads raw PCM from disk in chunks, so it must be stored uncompressed
    // (there's no per-chunk Vorbis decode). Force it regardless of the compress flags.
    if (mStreaming)
    {
        compress = false;
    }

    stream.WriteBool(compress);

    if (compress)
    {
        if (mCompressedData != nullptr && !lqConvert)
        {
            // Writeout the already-computed compressed OGG data
            stream.WriteUint32(mCompressedSize);
            stream.WriteBytes(mCompressedData, mCompressedSize);
        }
        else
        {
            // Output to a separate stream so we can determine the total size of the compressed data.
            Stream outStream;
            Stream inStream((char*)waveData, waveDataSize);

            PcmFormat format;
            format.mBytesPerSample = (bitsPerSample / 8);
            format.mNumChannels = numChannels;
            format.mSampleRate = sampleRate;

            AUD_EncodeVorbis(inStream, outStream, format);

            uint32_t compressedSize = outStream.GetSize();
            stream.WriteUint32(compressedSize);
            stream.WriteBytes((uint8_t*)outStream.GetData(), outStream.GetSize());
        }
    }
    else
    {
        // Waveform
        stream.WriteUint32(waveDataSize);
        stream.WriteBytes(waveData, waveDataSize);
    }

    if (lqWaveData != nullptr)
    {
        delete lqWaveData;
        lqWaveData = nullptr;
    }
}

void SoundWave::Create()
{
    Asset::Create();
}

void SoundWave::Destroy()
{
    Asset::Destroy();

    if (mWaveData != nullptr)
    {
        AudioManager::StopSounds(this);
        AUD_FreeWaveBuffer(mWaveData);
        mWaveData = nullptr;
    }

    if (mCompressedData != nullptr)
    {
#if !EDITOR
        // We should only have compressed data in EDITOR.
        OCT_ASSERT(0);
#endif
        delete mCompressedData;
    }
}


bool SoundWave::ParseWav(const uint8_t* data, size_t size, const char* debugName, WavInfo& out)
{
    // Layout:
    //   offset  size  field
    //        0     4  "RIFF"
    //        4     4  file size (-8)
    //        8     4  "WAVE"
    //       12     4  "fmt " chunk id
    //       16     4  fmt chunk size (16 for PCM, 18 or 40 for extended)
    //       20     2  audio format (1 = PCM)
    //       22     2  num channels
    //       24     4  sample rate
    //       28     4  byte rate
    //       32     2  block align
    //       34     2  bits per sample
    //       (next chunks: "data", optionally "fact", "LIST", "JUNK", etc.)
    // The data chunk is NOT guaranteed to follow fmt directly. DAWs and
    // content-credential tools commonly insert a LIST/INFO chunk before it and
    // trailing chunks (e.g. C2PA) after it, so we must walk the chunk list.
    if (data == nullptr || size < 44)
    {
        LogError("SoundWave::%s: buffer too small to be a WAV", debugName);
        return false;
    }

    if (memcmp(data, "RIFF", 4) != 0
        || memcmp(data + 8, "WAVE", 4) != 0
        || memcmp(data + 12, "fmt ", 4) != 0)
    {
        LogError("SoundWave::%s: not a RIFF/WAVE file (or fmt chunk not first)", debugName);
        return false;
    }

    // WAV is little endian whatever the host is. Reading the fields through a cast
    // gives byte-swapped values on the big endian consoles (format 1 reads as 256).
    auto readLE16 = [data](size_t at) -> uint16_t
    {
        return uint16_t(uint16_t(data[at]) | (uint16_t(data[at + 1]) << 8));
    };
    auto readLE32 = [data](size_t at) -> uint32_t
    {
        return uint32_t(data[at]) | (uint32_t(data[at + 1]) << 8) | (uint32_t(data[at + 2]) << 16) | (uint32_t(data[at + 3]) << 24);
    };

    const uint16_t audioFormat = readLE16(20);
    if (audioFormat != 1)
    {
        LogError("SoundWave::%s: unsupported WAV audio format %u (expected PCM=1)", debugName, (unsigned)audioFormat);
        return false;
    }

    out.mNumChannels   = readLE16(22);
    out.mSampleRate    = readLE32(24);
    out.mByteRate      = readLE32(28);
    out.mBlockAlign    = readLE16(32);
    out.mBitsPerSample = readLE16(34);

    const uint32_t fmtSize = readLE32(16);
    size_t offset = 20 + fmtSize;
    if (fmtSize & 1) ++offset;

    out.mPcm = nullptr;
    out.mPcmSize = 0;
    while (offset + 8 <= size)
    {
        const char* id = (const char*)(data + offset);
        const uint32_t chunkSize = readLE32(offset + 4);
        if (memcmp(id, "data", 4) == 0)
        {
            out.mPcm = data + offset + 8;
            out.mPcmSize = chunkSize;
            break;
        }
        offset += 8 + chunkSize;
        if (chunkSize & 1) ++offset;     // chunks are word-aligned
    }

    if (out.mPcm == nullptr)
    {
        LogError("SoundWave::%s: no data chunk found", debugName);
        return false;
    }

    const size_t pcmOffset = (size_t)(out.mPcm - data);
    if (pcmOffset + out.mPcmSize > size)
    {
        LogWarning("SoundWave::%s: data chunk size %u exceeds file; truncating to %u",
            debugName, out.mPcmSize, (unsigned)(size - pcmOffset));
        out.mPcmSize = (uint32_t)(size - pcmOffset);
    }

    const bool validBitDepth    = (out.mBitsPerSample == 8 || out.mBitsPerSample == 16);
    const bool validNumChannels = (out.mNumChannels == 1 || out.mNumChannels == 2);
    if (!validBitDepth || !validNumChannels)
    {
        LogError("SoundWave::%s: unsupported WAV format: BitDepth=%u (expected 8 or 16) NumChannels=%u (expected 1 or 2)",
            debugName, (unsigned)out.mBitsPerSample, (unsigned)out.mNumChannels);
        return false;
    }

    return true;
}


bool SoundWave::OpenFileStream(const std::string& path, SoundWave& out)
{
    FILE* file = fopen(path.c_str(), "rb");
    if (file == nullptr)
    {
        LogWarning("SoundWave::OpenFileStream: cannot open '%s'", path.c_str());
        return false;
    }

    uint8_t head[12] = {};
    const size_t headRead = fread(head, 1, sizeof(head), file);

    uint32_t numChannels = 0;
    uint32_t sampleRate = 0;
    uint32_t bitsPerSample = 16;
    uint64_t pcmOffset = 0;
    uint64_t pcmSize = 0;
    bool vorbis = false;

    if (headRead == sizeof(head) && memcmp(head, "RIFF", 4) == 0 && memcmp(head + 8, "WAVE", 4) == 0)
    {
        // Walk the chunks: "fmt " and "data" can sit anywhere, with LIST and others between.
        bool haveFormat = false;
        uint8_t chunk[8];
        while (fread(chunk, 1, 8, file) == 8)
        {
            const uint32_t chunkSize = uint32_t(chunk[4]) | (uint32_t(chunk[5]) << 8) | (uint32_t(chunk[6]) << 16) | (uint32_t(chunk[7]) << 24);
            if (memcmp(chunk, "fmt ", 4) == 0 && chunkSize >= 16)
            {
                uint8_t fmt[16];
                if (fread(fmt, 1, 16, file) != 16)
                    break;

                const uint32_t audioFormat = uint32_t(fmt[0]) | (uint32_t(fmt[1]) << 8);
                numChannels = uint32_t(fmt[2]) | (uint32_t(fmt[3]) << 8);
                sampleRate = uint32_t(fmt[4]) | (uint32_t(fmt[5]) << 8) | (uint32_t(fmt[6]) << 16) | (uint32_t(fmt[7]) << 24);
                bitsPerSample = uint32_t(fmt[14]) | (uint32_t(fmt[15]) << 8);
                haveFormat = (audioFormat == 1);
                fseek(file, (long)((chunkSize - 16) + (chunkSize & 1)), SEEK_CUR);
            }
            else if (memcmp(chunk, "data", 4) == 0)
            {
                pcmOffset = (uint64_t)ftell(file);
                pcmSize = chunkSize;
                break;
            }
            else
            {
                fseek(file, (long)(chunkSize + (chunkSize & 1)), SEEK_CUR);
            }
        }
        fclose(file);

        if (!haveFormat || pcmSize == 0 || numChannels < 1 || numChannels > 2 ||
            (bitsPerSample != 8 && bitsPerSample != 16) || sampleRate == 0)
        {
            LogWarning("SoundWave::OpenFileStream: '%s' is not an 8 or 16 bit PCM WAV with one or two channels", path.c_str());
            return false;
        }
    }
    else if (headRead >= 4 && memcmp(head, "OggS", 4) == 0)
    {
        fclose(file);

        uint64_t numFrames = 0;
        VorbisFileReader* reader = AUD_OpenVorbisFile(path.c_str(), numChannels, sampleRate, numFrames);
        if (reader == nullptr)
        {
            LogWarning("SoundWave::OpenFileStream: '%s' is not a mono or stereo Ogg Vorbis file, or it is damaged", path.c_str());
            return false;
        }
        AUD_CloseVorbisFile(reader);

        vorbis = true;
        bitsPerSample = 16;
        pcmSize = numFrames * numChannels * 2;
    }
    else
    {
        fclose(file);
        LogWarning("SoundWave::OpenFileStream: '%s' is neither WAV nor Ogg Vorbis", path.c_str());
        return false;
    }

    if (pcmSize > 0xffffffffull)
    {
        LogWarning("SoundWave::OpenFileStream: '%s' is longer than 4 GB of PCM", path.c_str());
        return false;
    }

    out.mStreaming       = true;
    out.mStreamFilePath  = path;
    out.mStreamVorbis    = vorbis;
    out.mStreamPcmOffset = pcmOffset;
    out.mStreamPcmSize   = (uint32_t)pcmSize;

    out.mNumChannels   = numChannels;
    out.mBitsPerSample = bitsPerSample;
    out.mSampleRate    = sampleRate;
    out.mNumSamples    = (uint32_t)(pcmSize / (bitsPerSample / 8));
    out.mBlockAlign    = numChannels * (bitsPerSample / 8);
    out.mByteRate      = sampleRate * out.mBlockAlign;

    out.Create();
    return true;
}

bool SoundWave::LoadFromMemory(const uint8_t* data, size_t size, const char* formatHint, SoundWave& out)
{
    if (data == nullptr || size < 44)
    {
        return false;
    }

    // The bytes decide: RIFF/WAVE = WAV, "OggS" at offset 0 = OGG. A server's
    // Content-Type is often wrong or generic, so the hint only breaks a tie.
    bool isWav = false;
    bool isOgg = false;
    if (memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0)
    {
        isWav = true;
    }
    else if (memcmp(data, "OggS", 4) == 0)
    {
        isOgg = true;
    }
    else if (formatHint != nullptr && *formatHint != '\0')
    {
        isWav = (strcmp(formatHint, "wav") == 0);
        isOgg = (strcmp(formatHint, "ogg") == 0);
    }

    if (isOgg)
    {
        std::vector<uint8_t> pcm;
        uint32_t numChannels = 0;
        uint32_t sampleRate = 0;
        if (!AUD_DecodeVorbisMemory(data, size, pcm, numChannels, sampleRate))
        {
            LogWarning("SoundWave::LoadFromMemory: not a mono or stereo Ogg Vorbis file, or it is damaged");
            return false;
        }

        out.mWaveDataSize = (uint32_t)pcm.size();
        // The platform's own wave allocator, not plain malloc: 3DS can only play
        // from its linear heap, and Destroy() frees with the matching call.
        out.mWaveData     = AUD_AllocWaveBuffer(out.mWaveDataSize);
        if (out.mWaveData == nullptr)
        {
            LogWarning("SoundWave::LoadFromMemory: no memory for %u bytes of audio", out.mWaveDataSize);
            out.mWaveDataSize = 0;
            return false;
        }
        memcpy(out.mWaveData, pcm.data(), pcm.size());

        out.mNumChannels   = numChannels;
        out.mBitsPerSample = 16;
        out.mSampleRate    = sampleRate;
        out.mNumSamples    = (uint32_t)(pcm.size() / 2);
        out.mBlockAlign    = numChannels * 2;
        out.mByteRate      = sampleRate * numChannels * 2;

        AUD_ProcessWaveBuffer(&out);
        out.Create();
        return true;
    }

    if (!isWav)
    {
        LogWarning("SoundWave::LoadFromMemory: %u bytes that are neither WAV nor Ogg Vorbis", (uint32_t)size);
        return false;
    }

    WavInfo wav;
    if (!ParseWav(data, size, "LoadFromMemory", wav))
    {
        return false;
    }

    const uint32_t bytesPerSample = wav.mBitsPerSample / 8;
    const uint32_t numSamples = wav.mPcmSize / bytesPerSample;

    out.mWaveDataSize = wav.mPcmSize;
    out.mWaveData     = AUD_AllocWaveBuffer(wav.mPcmSize);
    if (out.mWaveData == nullptr)
    {
        LogWarning("SoundWave::LoadFromMemory: no memory for %u bytes of audio", wav.mPcmSize);
        out.mWaveDataSize = 0;
        return false;
    }
    memcpy(out.mWaveData, wav.mPcm, wav.mPcmSize);

    out.mNumChannels   = (uint32_t)wav.mNumChannels;
    out.mBitsPerSample = (uint32_t)wav.mBitsPerSample;
    out.mSampleRate    = wav.mSampleRate;
    out.mNumSamples    = numSamples;
    out.mBlockAlign    = wav.mBlockAlign;
    out.mByteRate      = wav.mByteRate;

    AUD_ProcessWaveBuffer(&out);
    out.Create();
    return true;
}


bool SoundWave::Import(const std::string& path, ImportOptions* options)
{
    bool success = Asset::Import(path, options);
    if (!success)
    {
        return false;
    }

#if EDITOR
    Stream wavStream;
    wavStream.ReadFile(path.c_str(), false);
    const uint8_t* wavData = (const uint8_t*)wavStream.GetData();
    const size_t wavSize = (size_t)wavStream.GetSize();

    WavInfo wav;
    if (!ParseWav(wavData, wavSize, "Import", wav))
    {
        LogError("Failed to parse WAV: %s", path.c_str());
        return false;
    }

    const uint32_t bytesPerSample = wav.mBitsPerSample / 8;
    const uint32_t numSamples = wav.mPcmSize / bytesPerSample;

    mWaveDataSize = numSamples * bytesPerSample;
    mWaveData = (uint8_t*)SYS_AlignedMalloc(mWaveDataSize, 32);
    memcpy(mWaveData, wav.mPcm, mWaveDataSize);

    mNumChannels = (uint32_t)wav.mNumChannels;
    mBitsPerSample = (uint32_t)wav.mBitsPerSample;
    mSampleRate = wav.mSampleRate;
    mNumSamples = numSamples;
    mBlockAlign = wav.mBlockAlign;
    mByteRate = wav.mByteRate;

    LogDebug("SoundWave import '%s': %u Hz, %u-bit, %u ch, %u bytes PCM",
        path.c_str(), mSampleRate, mBitsPerSample, mNumChannels, mWaveDataSize);

    AUD_ProcessWaveBuffer(this);

    // Desktop backends play any rate, but Android hard-locks to 44.1 kHz and the
    // console cook paths assume it. Let the user decide whether to resample now.
    if (mSampleRate != 44100 && mSampleRate != 22050)
    {
        SoundWaveImportFixupModal::Get()->Enqueue(this, path);
    }
#endif

    return success;
}

void SoundWave::GatherProperties(std::vector<Property>& outProps)
{
    Asset::GatherProperties(outProps);

    static bool sFakePlay = false;
    outProps.push_back(Property(DatumType::Bool, "Play", this, &sFakePlay, 1, HandlePropChange));

    static bool sFakeStop = false;
    outProps.push_back(Property(DatumType::Bool, "Stop", this, &sFakeStop, 1, HandlePropChange));

    outProps.push_back(Property(DatumType::Float, "Volume Multiplier", this, &mVolumeMultiplier, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Float, "Pitch Multiplier", this, &mPitchMultiplier, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Byte, "Audio Class", this, &mAudioClass, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Bool, "Compress", this, &mCompress, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Bool, "Compress Internal", this, &mCompressInternal, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Bool, "Streaming", this, &mStreaming, 1, HandlePropChange));
}

glm::vec4 SoundWave::GetTypeColor()
{
    return glm::vec4(0.5f, 0.1f, 1.0f, 1.0f);
}

const char* SoundWave::GetTypeName()
{
    return "SoundWave";
}

const char* SoundWave::GetTypeImportExt()
{
    return ".wav";
}

void SoundWave::SetPitchMultiplier(float pitch)
{
    mPitchMultiplier = pitch;
}

float SoundWave::GetPitchMultiplier() const
{
    return mPitchMultiplier;
}

void SoundWave::SetAudioClass(int8_t audioClass)
{
    mAudioClass = audioClass;
}

int8_t SoundWave::GetAudioClass() const
{
    return mAudioClass;
}

void SoundWave::SetVolumeMultiplier(float volume)
{
    mVolumeMultiplier = volume;
}

void SoundWave::SetPcmData(uint8_t* data, uint32_t size, uint32_t numSamples, uint32_t bitsPerSample, uint32_t numChannels, uint32_t sampleRate)
{
    // Caller should make sure data is allocated with AUD_AllocWaveBuffer and freeing the previous buffer.
    mWaveData = data;
    mWaveDataSize = size;
    mNumSamples = numSamples;
    mBitsPerSample = bitsPerSample;
    mNumChannels = numChannels;
    mSampleRate = sampleRate;
    mBlockAlign = (numChannels * bitsPerSample) / 8;
    mByteRate = (sampleRate * numChannels * bitsPerSample) / 8;
}

float SoundWave::GetVolumeMultiplier() const
{
    return mVolumeMultiplier;
}

uint8_t* SoundWave::GetWaveData() const
{
    return mWaveData;
}

uint32_t SoundWave::GetWaveDataSize() const
{
    return mWaveDataSize;
}

uint32_t SoundWave::GetNumChannels() const
{
    return mNumChannels;
}

uint32_t SoundWave::GetBitsPerSample() const
{
    return mBitsPerSample;
}

uint32_t SoundWave::GetSampleRate() const
{
    return mSampleRate;
}

uint32_t SoundWave::GetNumSamples() const
{
    return mNumSamples;
}

uint32_t SoundWave::GetNumFrames() const
{
    return mNumSamples / (mNumChannels > 0 ? mNumChannels : 1);
}

float SoundWave::GetDuration() const
{
    // mNumSamples is interleaved, so divide by channels first or stereo reads 2x.
    return (mSampleRate > 0) ? float(GetNumFrames()) / mSampleRate : 0.0f;
}

uint32_t SoundWave::GetBlockAlign() const
{
    return mBlockAlign;
}

uint32_t SoundWave::GetByteRate() const
{
    return mByteRate;
}
