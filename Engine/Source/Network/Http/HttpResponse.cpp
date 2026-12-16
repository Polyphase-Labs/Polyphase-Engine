#include "Network/Http/HttpResponse.h"
#include "AssetManager.h"

#include "Stream.h"
#include "Log.h"
#include "Assets/Texture.h"
#include "Assets/SoundWave.h"
#include "Network/Http/HttpHandle.h"
#include "System/System.h"

#include <stdio.h>

bool HttpResponse::BeginBodyFile(const std::string& path)
{
    // Make the folders on the way. A failure here just means they already exist.
    for (size_t i = 1; i < path.size(); ++i)
    {
        if ((path[i] == '/' || path[i] == '\\') && path[i - 1] != ':')
        {
            SYS_CreateDirectory(path.substr(0, i).c_str());
        }
    }

    mFilePath = path;
    mPartPath = path + ".part";
    mBodyBytes = 0;
    mFile = fopen(mPartPath.c_str(), "wb");
    if (mFile == nullptr)
    {
        mFilePath.clear();
        mPartPath.clear();
        return false;
    }
    return true;
}

bool HttpResponse::WriteBody(const uint8_t* data, size_t size)
{
    if (mFile != nullptr)
    {
        if (fwrite(data, 1, size, (FILE*)mFile) != size)
            return false;
        mBodyBytes += (int64_t)size;
    }
    else
    {
        mBody.insert(mBody.end(), data, data + size);
        mBodyBytes = (int64_t)mBody.size();
    }

    if (mProgress != nullptr)
        mProgress->mReceived.store((uint32_t)mBodyBytes, std::memory_order_relaxed);
    return true;
}

void HttpResponse::SetExpectedBodyBytes(int64_t bytes)
{
    if (mProgress != nullptr && bytes > 0)
        mProgress->mTotal.store((uint32_t)bytes, std::memory_order_relaxed);
}

bool HttpResponse::EndBodyFile(bool keep)
{
    if (mFile == nullptr)
        return false;

    bool ok = true;
    if (!mBody.empty())
    {
        // The backend filled the in-memory body instead of calling WriteBody.
        ok = fwrite(mBody.data(), 1, mBody.size(), (FILE*)mFile) == mBody.size();
        mBodyBytes = (int64_t)mBody.size();
        std::vector<uint8_t>().swap(mBody);
    }
    ok = (fclose((FILE*)mFile) == 0) && ok;
    mFile = nullptr;

    if (keep && ok)
    {
        SYS_RemoveFile(mFilePath.c_str());
        ok = SYS_Rename(mPartPath.c_str(), mFilePath.c_str());
    }

    if (!keep || !ok)
    {
        SYS_RemoveFile(mPartPath.c_str());
        mFilePath.clear();
    }

    if (mProgress != nullptr)
        mProgress->mReceived.store((uint32_t)mBodyBytes, std::memory_order_relaxed);
    mPartPath.clear();
    mProgress.reset();
    return ok;
}

HttpResponse::HttpResponse() = default;
HttpResponse::~HttpResponse() = default;
HttpResponse::HttpResponse(const HttpResponse&) = default;
HttpResponse::HttpResponse(HttpResponse&&) noexcept = default;
HttpResponse& HttpResponse::operator=(const HttpResponse&) = default;
HttpResponse& HttpResponse::operator=(HttpResponse&&) noexcept = default;

const std::string& HttpResponse::GetHeader(const std::string& name) const
{
    static const std::string sEmpty;
    auto it = mHeaders.find(name);
    return (it != mHeaders.end()) ? it->second : sEmpty;
}

bool HttpResponse::HasHeader(const std::string& name) const
{
    return mHeaders.find(name) != mHeaders.end();
}

std::string HttpResponse::GetBodyAsString() const
{
    if (mBody.empty()) return std::string();
    return std::string(reinterpret_cast<const char*>(mBody.data()), mBody.size());
}

Stream HttpResponse::GetStream() const
{
    return Stream(reinterpret_cast<const char*>(mBody.data()), static_cast<uint32_t>(mBody.size()));
}

Texture* HttpResponse::GetTexture(uint32_t maxSize, bool mipmapped) const
{
    // An image is small next to its decoded pixels, so a response saved to a
    // file is simply read back for the decode.
    Stream fileBytes;
    const uint8_t* data = mBody.data();
    size_t size = mBody.size();
    if (!mFilePath.empty())
    {
        fileBytes.ReadFile(mFilePath.c_str(), false);
        data = (const uint8_t*)fileBytes.GetData();
        size = fileBytes.GetSize();
    }

    if (data == nullptr || size == 0)
    {
        return nullptr;
    }

    Texture* tex = new Texture();
    if (!Texture::LoadFromMemory(data, size, *tex, maxSize, mipmapped))
    {
        delete tex;
        return nullptr;
    }
    // Widgets drop a texture the asset manager doesn't know (see ResolveQuadTexture),
    // and registering is also what frees it once nothing references it.
    AssetManager::Get()->RegisterTransientAsset(tex);
    return tex;
}

SoundWave* HttpResponse::GetSoundStream() const
{
    if (mFilePath.empty())
    {
        LogWarning("HttpResponse::GetSoundStream: the request was not saved to a file (use SaveTo / Http.Download)");
        return nullptr;
    }

    SoundWave* snd = new SoundWave();
    if (!SoundWave::OpenFileStream(mFilePath, *snd))
    {
        delete snd;
        return nullptr;
    }
    AssetManager::Get()->RegisterTransientAsset(snd);
    return snd;
}

SoundWave* HttpResponse::GetSoundWave() const
{
    if (mBody.empty())
    {
        return nullptr;
    }

    SoundWave* snd = new SoundWave();
    const char* hint = nullptr;
    auto ct = mHeaders.find("Content-Type");
    if (ct != mHeaders.end())
    {
        const std::string& v = ct->second;
        if      (v.find("audio/wav")    != std::string::npos) hint = "wav";
        else if (v.find("audio/x-wav")  != std::string::npos) hint = "wav";
        else if (v.find("audio/wave")   != std::string::npos) hint = "wav";
        else if (v.find("audio/ogg")    != std::string::npos) hint = "ogg";
        else if (v.find("audio/vorbis") != std::string::npos) hint = "ogg";
    }

    if (!SoundWave::LoadFromMemory(mBody.data(), mBody.size(), hint, *snd))
    {
        delete snd;
        return nullptr;
    }
    AssetManager::Get()->RegisterTransientAsset(snd);
    return snd;
}
