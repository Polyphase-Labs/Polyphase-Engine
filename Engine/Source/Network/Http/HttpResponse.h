#pragma once

#include <stdint.h>
#include <string>
#include <vector>

#include <memory>

#include "PolyphaseAPI.h"
#include "Network/Http/HttpTypes.h"
#include "Network/Http/HttpRequest.h"

class Stream;
class Texture;
class SoundWave;
struct HttpProgress;

class POLYPHASE_API HttpResponse
{
public:
    // Out-of-line so the engine DLL is the single owner of the class's
    // construction/destruction/copy/move code paths. Forces every consumer
    // through one canonical implementation regardless of the TU's view of
    // std::string's ABI.
    HttpResponse();
    ~HttpResponse();
    HttpResponse(const HttpResponse&);
    HttpResponse(HttpResponse&&) noexcept;
    HttpResponse& operator=(const HttpResponse&);
    HttpResponse& operator=(HttpResponse&&) noexcept;

    int                  GetStatus()      const { return mStatusCode;   }
    HttpError            GetError()       const { return mError;        }
    const std::string&   GetErrorMessage()const { return mErrorMessage; }
    const HttpHeaderMap& GetHeaders()     const { return mHeaders;      }
    const std::vector<uint8_t>& GetBody() const { return mBody;         }
    const std::string&   GetFinalUrl()    const { return mFinalUrl;     }

    bool IsSuccess() const { return HttpStatusIsSuccess(mStatusCode) && mError == HttpError::None; }

    // Header lookup (case-insensitive). Returns "" when missing.
    const std::string& GetHeader(const std::string& name) const;
    bool               HasHeader(const std::string& name) const;

    // Body-as-string view. Doesn't copy; reinterprets the byte buffer as a
    // std::string_view-equivalent (returned by value as std::string for ABI
    // simplicity). Use GetBody() for raw byte access.
    std::string GetBodyAsString() const;

    // Wraps the body as a Stream without copying. The Stream's lifetime must
    // not exceed this HttpResponse's lifetime.
    Stream GetStream() const;

    // Decode the body as a PNG/JPG/TGA texture. Returns nullptr on failure.
    // The returned Texture is allocated via the engine factory; callers own
    // the lifetime via AssetRef in normal use. maxSize > 0 scales the image
    // down so neither side exceeds it, which is what keeps a wall of
    // thumbnails cheap; mipmapped = false saves another third.
    Texture*   GetTexture(uint32_t maxSize = 0, bool mipmapped = true) const;

    // Decode the body as a WAV (8/16 bit PCM) or Ogg Vorbis (mono/stereo) sound.
    // Format detected via magic bytes; Content-Type is only a fallback.
    // Returns nullptr on failure.
    SoundWave* GetSoundWave() const;

    // For a response saved with HttpRequest::SaveTo: a SoundWave that plays the
    // WAV or Ogg Vorbis file from disk in small chunks instead of decoding it
    // all into memory. Returns nullptr on failure.
    SoundWave* GetSoundStream() const;

    // Where the body went when the request used SaveTo; empty otherwise, and
    // empty when the request failed (a partial file is deleted).
    const std::string& GetFilePath() const { return mFilePath; }
    // Body size, whether it is in memory or in a file.
    int64_t GetBodyBytes() const { return mFilePath.empty() ? (int64_t)mBody.size() : mBodyBytes; }

    // Body sink (used by HttpClient internals and backends). A backend that
    // calls WriteBody for each piece it reads streams straight to the file; one
    // that fills MutableBody() instead still works, the file is written at the end.
    bool BeginBodyFile(const std::string& path);
    bool EndBodyFile(bool keep);
    bool WriteBody(const uint8_t* data, size_t size);
    void SetProgress(std::shared_ptr<HttpProgress> progress) { mProgress = std::move(progress); }
    void SetExpectedBodyBytes(int64_t bytes);

    // Mutators (used by HttpClient internals).
    void SetStatus(int code)                                { mStatusCode = code; }
    void SetError(HttpError err, std::string msg = {})      { mError = err; mErrorMessage = std::move(msg); }
    void SetFinalUrl(std::string url)                       { mFinalUrl = std::move(url); }
    HttpHeaderMap&        MutableHeaders()                  { return mHeaders; }
    std::vector<uint8_t>& MutableBody()                     { return mBody; }

private:
    int                  mStatusCode = 0;
    HttpError            mError      = HttpError::None;
    std::string          mErrorMessage;
    HttpHeaderMap        mHeaders;
    std::vector<uint8_t> mBody;
    std::string          mFinalUrl;

    std::string          mFilePath;
    std::string          mPartPath;
    void*                mFile       = nullptr;   // FILE*, open only while the worker runs the request
    int64_t              mBodyBytes  = 0;
    std::shared_ptr<HttpProgress> mProgress;
};
