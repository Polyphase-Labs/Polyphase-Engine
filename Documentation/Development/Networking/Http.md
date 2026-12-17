# HTTP / REST Client

Polyphase ships a runtime-callable HTTP/HTTPS client at `Engine/Source/Network/Http/`. It's the same API everywhere — C++, Lua, and addons all see one client. Async by default with synchronous escape hatch, full verb set, custom headers, request and response bodies, redirects, cancellation, per-request timeouts, response→`Texture`/`SoundWave` decoders, and built-in JSON parsing.

If you're writing Lua, jump to the [Lua reference](../../Lua/Networking/Http.md).

## Quick start

```cpp
#include "Network/Http/HttpClient.h"

Http::Get("https://api.example.com/status", [](const HttpResponse& r) {
    if (r.IsSuccess())
        LogDebug("HTTP %d, %zu bytes", r.GetStatus(), r.GetBody().size());
    else
        LogWarning("Request failed: %s", r.GetErrorMessage().c_str());
});
```

The callback runs **on the main thread** during `Http::Tick()`. You can touch any engine state from inside it without locking.

## Platforms and TLS

| Platform        | Backend                | TLS                          | Notes                                                                                                              |
|-----------------|-----------------------|------------------------------|--------------------------------------------------------------------------------------------------------------------|
| Windows         | WinHTTP                | SChannel (system)            | No external dependency. Built into the OS.                                                                         |
| Linux           | libcurl via `dlopen`   | system OpenSSL via libcurl   | `IsAvailable()` returns false if `libcurl.so.4` isn't installed (`sudo apt install libcurl4`).                     |
| 3DS             | libctru `httpc`        | Nintendo system stack        | Already linked via `-lctru`. No vendoring.                                                                         |
| Wii / GameCube  | libogc TCP + mbedTLS   | vendored mbedTLS             | Requires `External/mbedtls/lib-{wii,gcn}/` (built once via `build_dolphin_docker.sh`) + `External/CACerts/cacert.pem`. |
| Android         | Stub                   | n/a                          | `IsAvailable()` returns false; calls fail cleanly.                                                                 |

The same C++ / Lua call works on every platform. The platform-specific code lives behind `HttpBackend` and is never exposed to gameplay.

## Lifecycle

`Engine::Initialize()` calls `Http::Initialize()` after `NET_Initialize()`. That:

1. Creates the platform backend via `CreatePlatformHttpBackend()` (only one `HttpBackend_*.cpp` is compiled per build, gated by `#if PLATFORM_*`).
2. Spawns the worker threads: as many as the backend allows at once (see [Parallel requests](#parallel-requests)).
3. Begins accepting requests.

`Engine::Update()` calls `Http::Tick()` once per frame. Tick drains the main-thread completion queue and invokes each pending callback on the main thread. This is what makes Lua callbacks safe — they always run when no other Lua code is on the stack.

`Engine::Shutdown()` calls `Http::Shutdown()`, which:

1. Sets the cancel flag on every queued request.
2. Joins the worker threads (they abort whatever they are doing).
3. Drains and discards any leftover completions, logging a warning if there are any.
4. Tears down the backend.

## Public C++ API

### `Http::Send` and verb shortcuts

```cpp
namespace Http
{
    HttpHandle Send(HttpRequest req, HttpResponseCallback cb);
    HttpHandle Get   (const std::string& url, HttpResponseCallback cb);
    HttpHandle Post  (const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb);
    HttpHandle Put   (const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb);
    HttpHandle Patch (const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb);
    HttpHandle Delete(const std::string& url, HttpResponseCallback cb);
    HttpHandle PostString(const std::string& url, const std::string& body, HttpResponseCallback cb);
    HttpResponse SendSync(HttpRequest req);   // tools/tests only — never on main thread
    bool        IsAvailable();
    const char* GetMissingDependencyMessage();
}
```

### `HttpRequest` builder

```cpp
HttpRequest req(HttpVerb::Post, "https://api.example.com/items");
req.Header("Content-Type", "application/json")
   .Header("Authorization", "Bearer " + token)
   .Body(R"({"name":"test"})")
   .TimeoutMs(5000)
   .MaxRedirects(3)
   .MaxBodyBytes(2 * 1024 * 1024)
   .VerifySsl(true);

Http::Send(std::move(req), [](const HttpResponse& r) { /* ... */ });
```

Every setter returns `*this`, so you can chain. Bodies accept `std::string`, `std::vector<uint8_t>`, or `(const uint8_t*, size_t)`. Headers are case-insensitive on the way in and out.

### `HttpResponse` accessors

```cpp
const HttpResponse& r = ...;

r.GetStatus();                                  // 200, 404, ...
r.IsSuccess();                                  // 2xx and no transport error
r.GetError();                                   // HttpError enum
r.GetErrorMessage();                            // human-readable detail
r.GetHeader("Content-Type");                    // case-insensitive lookup
r.HasHeader("Location");
r.GetHeaders();                                 // const HttpHeaderMap&
r.GetBody();                                    // const std::vector<uint8_t>&
r.GetBodyAsString();                            // copies body into a std::string
r.GetStream();                                  // wraps body in a Stream (no copy)
r.GetFinalUrl();                                // URL after any redirects

// Asset decoders — return nullptr on failure.
Texture*   t = r.GetTexture();                  // PNG/JPG/TGA/BMP via stb_image
SoundWave* s = r.GetSoundWave();                // WAV (8/16-bit PCM) or Ogg Vorbis
Texture*   small = r.GetTexture(256, false);    // scaled to fit 256, no mips

// Large assets: body goes to disk as it arrives, then plays from the file.
HttpHandle h = Http::Download(url, "Downloads/song.ogg", [](const HttpResponse& r) {
    SoundWaveRef music = r.GetSoundStream();    // SoundWave::OpenFileStream(r.GetFilePath())
});
h.GetReceivedBytes(); h.GetTotalBytes();        // progress, safe from any thread
```

### Saving to a file

```cpp
HttpHandle h = Http::Download(url, "Downloads/song.ogg", callback);

// The same thing through the builder, with the other options available:
Http::Send(HttpRequest(HttpVerb::Get, url)
               .SaveTo(Http::ResolveDownloadPath("Downloads/song.ogg"))
               .TimeoutMs(120000),
           callback);
```

- `SaveTo(path)` makes the worker write the body to `path` instead of `HttpResponse::mBody`. It also raises `MaxBodyBytes` from 64 MiB to 2 GiB; call `MaxBodyBytes` after `SaveTo` to set a different limit.
- `Http::Download` is `Get` plus `SaveTo(ResolveDownloadPath(path))`. `ResolveDownloadPath` leaves an absolute path alone and puts a relative one under `<project>/Saves/`.
- The body is written to `path + ".part"` and renamed when the request succeeds. On any failure, including a non-2xx status and a cancel, the partial file is deleted and `GetFilePath()` is empty.
- In the callback, `GetFilePath()` is the finished file, `GetBody()` is empty and `GetBodyBytes()` is the file size.
- Missing folders in the path are created.

### Progress

```cpp
uint32_t received = h.GetReceivedBytes();
uint32_t total    = h.GetTotalBytes();     // 0 until the server says, or if it never does
```

Both are atomics shared with the worker (`HttpProgress` in `HttpHandle.h`) and can be read from any thread. They are 32 bit because PowerPC consoles have no 64 bit atomics, so they wrap past 4 GiB.

### Assets from a response

| Call | Result | Memory |
| --- | --- | --- |
| `GetTexture(maxSize = 0, mipmapped = true)` | `Texture*` decoded from the body, or from the file of a `SaveTo` response | Decoded RGBA: width x height x 4, plus a third with mips |
| `GetSoundWave()` | `SoundWave*` with the whole sound decoded | Full PCM: about 10 MB per minute of 44.1 kHz stereo |
| `GetSoundStream()` | `SoundWave*` that plays the file of a `SaveTo` response from disk | A read buffer |

All three return `nullptr` on failure and log why. Each returned asset is registered with `AssetManager::RegisterTransientAsset`, so hold it in an `AssetRef` (`TextureRef`, `SoundWaveRef`): it is deleted by the next `RefSweep` once nothing refers to it.

- `GetTexture` accepts any size on Vulkan. On the console backends a non-power-of-two image is scaled down to the nearest power of two, 1024 at most. `maxSize` scales the image so that neither side exceeds it, keeping its shape. Both use a box filter in `Texture::LoadFromMemory`.
- `GetSoundWave` reads the format from the first bytes of the body (`RIFF`/`WAVE` or `OggS`); `Content-Type` is used only when neither matches. WAV must be 8 or 16 bit PCM. Ogg Vorbis must be mono or stereo and is decoded by `AUD_DecodeVorbisMemory`.
- `GetSoundStream` calls `SoundWave::OpenFileStream`, described under [Streaming](#streaming).

### `HttpHandle` — cancellation

```cpp
HttpHandle h = Http::Get(url, callback);

// At any time, from any thread:
h.Cancel();
bool wasCancelled = h.IsCancelled();
```

`Http::CancelAll(playSessionOnly = false)` cancels every queued and running request and discards the callbacks without running them, for use when the objects those callbacks capture are being destroyed. It must be called on the main thread. The editor calls `Http::CancelAll(true)` when play stops, which touches only requests sent during play and leaves requests from the editor and from addons alone.

`Cancel()` flips an `std::atomic<bool>` shared with the worker thread. Backends poll the flag during their request loop and abort cleanly. The callback still fires with `HttpError::Cancelled`.

### `HttpVerb` and `HttpError` enums

```cpp
enum class HttpVerb : uint8_t
{
    Get, Post, Put, Patch, Delete, Head, Options, Count
};

enum class HttpError : uint8_t
{
    None,
    NotInitialized,    // Http::Initialize() wasn't called
    Unavailable,       // backend disabled (e.g. missing libcurl)
    InvalidUrl,
    Network,           // connect / send / recv failure
    Tls,               // TLS handshake / cert error
    Timeout,
    TooLarge,          // response body exceeded MaxBodyBytes
    Cancelled,
    BadResponse,       // malformed HTTP response
    Unknown,
    Count
};

// Helpers:
const char* HttpVerbToString(HttpVerb verb);
HttpVerb    HttpVerbFromString(const char* s);
const char* HttpErrorToString(HttpError err);
bool        HttpStatusIsSuccess(int statusCode);
bool        HttpStatusIsRedirect(int statusCode);
```

## JSON

`JsonHelpers.h` exposes a thin `rapidjson` wrapper. The Lua bindings build on it.

```cpp
#include "Network/Http/JsonHelpers.h"
#include "document.h"   // rapidjson — bundled at External/Assimp/contrib/rapidjson

void HandleResponse(const HttpResponse& r)
{
    rapidjson::Document doc;
    std::string err;
    if (!ParseJsonBytes(r.GetBody().data(), r.GetBody().size(), doc, err))
    {
        LogWarning("JSON parse error: %s", err.c_str());
        return;
    }

    if (doc.IsObject() && doc.HasMember("status"))
    {
        const auto& status = doc["status"];
        if (status.IsString())
            LogDebug("status = %s", status.GetString());
    }
}
```

For Lua, `response:GetJson()` does the conversion to a Lua table directly — see the [Lua reference](../../Lua/Networking/Http.md).

## Defaults

| Field          | Default      | Override                                                         |
|----------------|--------------|------------------------------------------------------------------|
| `timeoutMs`    | 10000 (10s)  | `req.TimeoutMs(ms)` / Lua `request:Timeout(ms)`                  |
| `maxRedirects` | 5            | `req.MaxRedirects(n)`                                            |
| `maxBodyBytes` | 64 MiB       | `req.MaxBodyBytes(n)` — guard against runaway downloads          |
| `verifySsl`    | true         | `req.VerifySsl(false)` for self-signed / dev / pinned servers    |
| `User-Agent`   | `Polyphase/1.0` | `req.Header("User-Agent", "...")`                              |

Disabling SSL verification is per-request and only honoured by backends that allow it (Windows / Linux / Wii / GCN). 3DS routes through Nintendo's system services, which always verify; you can't disable it there.

## Threading and async model

```
┌─ main thread ───────────────────────────────────────────────┐
│  Http::Send(req, cb)                                        │
│    → enqueue { id, req, cb, cancelFlag } to queue           │
│    → return HttpHandle                                       │
│                                                              │
│  Http::Tick() each frame                                    │
│    → drain completion queue                                  │
│    → invoke each (cb, response) pair                         │
└─────────────────────────────────────────────────────────────┘
                  ▲
                  │ atomic completion queue
                  │
┌─ worker thread (one or more) ────────────────────────────────┐
│  loop:                                                       │
│    pull next request from queue (cv.wait if empty)           │
│    backend->PerformRequest(req, cancelFlag, response)        │
│       (synchronous call into WinHTTP / libcurl / httpc /     │
│        mbedTLS / ...)                                        │
│    push (cb, response) onto completion queue                 │
└─────────────────────────────────────────────────────────────┘
```

Key implications:

- How many requests run at once depends on the platform; see [Parallel requests](#parallel-requests). Where it is more than one, **callbacks can arrive in a different order than the requests were sent**.
- Callbacks always fire on the main thread. **No mutexes needed** when touching engine state from inside.
- Cancellation works mid-flight — the backend checks the flag during its read loop.
- `SendSync` runs the request inline on the calling thread. Use it from worker threads or tools, never from the main thread (it would block the frame).

This mirrors the existing `GitOperationQueue` (`Engine/Source/Editor/Git/GitOperationQueue.h`) and `ControllerServer::QueueCommand` (`Engine/Source/Editor/ControllerServer/ControllerServer.cpp:173`) patterns.

## Recipes

### Fetch JSON, dispatch to gameplay

```cpp
Http::Get("https://api.example.com/leaderboard", [](const HttpResponse& r) {
    if (!r.IsSuccess()) return;
    rapidjson::Document doc;
    std::string err;
    if (!ParseJsonBytes(r.GetBody().data(), r.GetBody().size(), doc, err)) return;

    auto* world = GetWorld(0);
    if (auto* node = world->FindNode<LeaderboardNode>("Leaderboard"))
        node->ApplyJson(doc);
});
```

### POST a binary blob

```cpp
std::vector<uint8_t> snapshotBytes = CaptureScreenshotPng();

HttpRequest req(HttpVerb::Post, "https://api.example.com/snapshots");
req.Header("Content-Type", "image/png")
   .Header("Authorization", "Bearer " + token)
   .Body(std::move(snapshotBytes));

Http::Send(std::move(req), [](const HttpResponse& r) {
    LogDebug("Upload status: %d", r.GetStatus());
});
```

### Download an avatar texture

```cpp
Http::Get(player.avatarUrl, [&](const HttpResponse& r) {
    Texture* tex = r.GetTexture();
    if (tex == nullptr) {
        LogWarning("Avatar decode failed");
        return;
    }
    avatarWidget->SetTexture(tex);
});
```

The texture will be freed via the normal asset lifecycle when nothing references it. Hold an `AssetRef<Texture>` to keep it alive.

### Cancellable request driven by gameplay

```cpp
class MyNode : public Node3D {
    HttpHandle mPendingRequest;
public:
    void StartFetch() {
        mPendingRequest = Http::Get(url, [this](const HttpResponse& r) {
            if (r.GetError() == HttpError::Cancelled) return;
            // ... use r ...
        });
    }
    void Destroy() override {
        mPendingRequest.Cancel();   // safe whether or not it's still running
        Node3D::Destroy();
    }
};
```

### Synchronous from a tool / test

```cpp
// Editor command-line tools, unit tests — DO NOT call from gameplay.
HttpResponse r = Http::SendSync(HttpRequest(HttpVerb::Get, url).TimeoutMs(2000));
if (r.IsSuccess())
    std::cout << r.GetBodyAsString() << '\n';
```

## Parallel requests

`HttpBackend::GetMaxConcurrentRequests()` says how many requests the backend may run at the same time. `Http::Initialize` starts that many worker threads (8 at most), all taking from one queue.

| Platform | At once | Why |
| --- | --- | --- |
| Windows | 4 | A WinHTTP session handle may be shared between threads |
| Linux, Mac | 1 | The libcurl calls are made without `CURLOPT_NOSIGNAL`, which is not safe from several threads |
| Android | 1 | Not verified from several threads |
| 3DS, Wii / GameCube | 1 | Small memory and a network stack that is not known to be re-entrant |
| Addon platforms with their own client (Web, PSP) | their own | They do not use this queue |

With one worker, requests run in the order they were sent and a slow host delays everything behind it. With several, a slow host occupies one worker and the rest carry on, but completion order is no longer the send order.

Raising the number for a platform is a one-line override in its backend. Before doing it, check three things: the network library is safe to enter from several threads, the backend keeps no per-request state in members, and the platform has memory for that many connections plus that many response bodies held at once (a TLS session alone costs tens of kilobytes on the consoles).

## Adding a new backend

To support a new platform:

1. Create `Engine/Source/Network/Http/Backends/HttpBackend_<Platform>.cpp`.
2. Wrap everything in `#if PLATFORM_*`.
3. Subclass `HttpBackend` and implement `Initialize` / `Shutdown` / `IsAvailable` / `PerformRequest` / `GetMissingDependencyMessage`.
4. Implement `CreatePlatformHttpBackend()` returning your backend. Exactly one of these is compiled per build (the others' `#if` guards skip them).
5. Register the file in `Engine.vcxproj` + `.filters` and the platform's `Makefile_*`.

See `HttpBackend_Windows.cpp` (cleanest reference) and `HttpBackend_Dolphin.cpp` (most involved — manual HTTP/1.1 framing + mbedTLS).

6. Hand each piece of the body to `outResponse.WriteBody(data, size)` as it is read, and call `outResponse.SetExpectedBodyBytes(n)` when the server gives a `Content-Length`. That is what makes a `SaveTo` request land on disk piece by piece and gives the handle its progress. A backend that fills `outResponse.MutableBody()` instead still works: `HttpClient` writes the buffered body to the file when the request ends, but the whole body is in memory until then and progress only jumps to the end.

| Backend | Writes a `SaveTo` body as it arrives |
| --- | --- |
| Windows (WinHTTP) | Yes |
| Linux and Mac (libcurl), Android, 3DS, Wii / GameCube | No: buffered, written once at the end |

## Streaming

There is no per-chunk callback for request code. What exists is narrower and covers the common needs:

- **Body to disk:** `SaveTo` / `Http::Download`, above.
- **Sound from disk:** `SoundWave::OpenFileStream(path, out)` reads only the header of a WAV or Ogg Vorbis file and marks the SoundWave as streaming from that file. Playing it goes through the same pump in `AudioManager.cpp` that plays packaged Streaming sounds: a slot in `sStreamingSources` feeds an `AUD_OpenStream` voice with chunks read by `SYS_FileRead` (WAV) or `AUD_ReadVorbisFile` (Ogg Vorbis). Loop, stop and is-playing work through the normal `AudioManager` calls. The pump is 2D only, has `kMaxStreamingSources` slots, and does not apply pitch or a start offset.

```cpp
SoundWave* music = NewTransientAsset<SoundWave>();
if (SoundWave::OpenFileStream(path, *music))
{
    mMusic = music;                                   // SoundWaveRef member
    AudioManager::PlaySound2D(music, 1.0f, 1.0f, 0.0f, true);
}
```

The Ogg Vorbis readers are in `Audio/Audio.h`: `AUD_DecodeVorbisMemory` decodes a whole file held in memory, and `AUD_OpenVorbisFile` / `AUD_ReadVorbisFile` / `AUD_RewindVorbisFile` / `AUD_CloseVorbisFile` read one from disk a piece at a time. Unlike `AUD_DecodeVorbis`, which only reads the engine's own cooked data and asserts on anything else, these return failure on bad input and are safe on bytes from the network.

## Wii and GameCube in Dolphin

What was found testing HTTP on both consoles in Dolphin 2609. "Works" here means the HTTP test suite (textures, WAV and OGG sounds, JSON, redirects, POST/PUT/PATCH/DELETE) passed in the emulator; none of it has been run on real hardware.

| | Wii | GameCube |
| --- | --- | --- |
| Network | Built in. Works without any Dolphin setup | Needs a Broadband Adapter: Config > GameCube > SP1 > Broadband Adapter (HLE) |
| HTTP suite | Passes, with sounds playing, for a full minute | Images and data pass. See the known problem below |
| `127.0.0.1` | The PC running Dolphin | The console itself. The adapter also gives the console the PC's own LAN address, so that address points back at the console too. To reach a server on the same PC, use another address the PC has (a virtual switch or VPN interface) |
| Speed | Normal | A few seconds per request |

### Known problem: GameCube, sound and network together

On GameCube, Dolphin itself crashes (a host access violation, not a console error screen) a few seconds after a sound starts playing while requests are still running. It does not happen on Wii.

- **Reproduced by:** the full suite, where twenty requests are queued at once and each downloaded sound is played as it arrives.
- **Not reproduced by:** downloading and playing one sound with nothing else queued; a single request made while a sound plays; decoding OGG; the same requests with no sound played.
- **Also seen:** a download of about 200 KB or more stalls.
- **Cause:** not found. It needs sound and sustained network traffic together and does not fail on the same request each time, which points below the engine, at the SDK's network driver or Dolphin's emulated adapter.

Until that is understood, on GameCube finish the downloads first and play downloaded audio afterwards, and keep downloads small.

### Dolphin itself

- **"Failed to init core" on a `.dol`:** Dolphin 2609 refuses a `.dol` whose last section is not a multiple of 32 bytes, and devkitPro's `elf2dol` does not round it. Packaging pads the sections for GameCube and Wii, so a package made by a current editor boots. A `.dol` built some other way can still hit it; the same build as an `.elf` boots.
- **A long blank window before a Wii game starts:** with SD card folder sync on, Dolphin rebuilds the whole SD image from `Load/WiiSDSync` before every Wii game. The editor copies each packaged project into that folder, so it grows; a few gigabytes means minutes of waiting. Remove projects you no longer need from it, or turn folder sync off for a quick run.
- **Two Dolphin windows at once** share the SD image and get in each other's way. Close one before starting another Wii game.

## Migration notes

If your code currently uses `Editor/AutoUpdater/HttpClient.h`:

- That file is editor-only (`#if EDITOR`) and stays where it is. It's a deliberately tiny WinHTTP-vs-libcurl shim for the auto-updater and won't be promoted to runtime.
- For new gameplay-side HTTP, use this client (`Network/Http/HttpClient.h`) — full verb set, async, available at runtime.
- AutoUpdater's `HttpClient::Get(url, timeoutMs)` becomes `Http::SendSync(HttpRequest(HttpVerb::Get, url).TimeoutMs(timeoutMs))` — but only on a worker thread, never the main thread.

## Troubleshooting

| Symptom                                                | Likely cause                                                                                                                      |
|--------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------|
| `Http.IsAvailable()` returns false on Linux            | `libcurl.so.4` not installed. `sudo apt install libcurl4`.                                                                        |
| HTTPS fails with TLS error on Wii / GCN                | `External/mbedtls/lib-{wii,gcn}/*.a` not built or `External/CACerts/cacert.pem` missing. See `External/mbedtls/README.md`.        |
| Callback never fires                                   | `Http::Tick()` not called this frame. Must run from the main loop after `Http::Initialize()`.                                     |
| Custom REST routes return 404                          | This client makes outbound requests. To **serve** routes from the editor, use the controller server (`polyphase-controller` skill). |
| Wii cert verification fails on every site              | CA bundle missing or stale. `curl -o External/CACerts/cacert.pem https://curl.se/ca/cacert.pem`.                                  |
| HTTP works, HTTPS fails on Wii                         | mbedTLS initialised but `mbedtls_hardware_poll` returned no entropy. Confirm `HttpBackend_Dolphin.cpp` is compiled with TLS enabled. |
| Response body unexpectedly small / truncated           | Hit `maxBodyBytes` cap. Bump it via `req.MaxBodyBytes(n)` for known-large responses.                                              |
| A Quad shows white for a texture made at run time      | The texture is not registered with the asset manager, so `Quad::GetTexture` treats it as a dangling pointer and drops it. Create run-time assets with `NewTransientAsset<T>()` or call `RegisterTransientAsset`. |
| `GetTexture()` returns nullptr                         | The body is not a PNG/JPG/TGA/BMP that stb_image can decode; the reason is logged as a warning. Any size is accepted: Vulkan uses it as is, console backends scale a non-power-of-two image down to the nearest power of two. |
| Memory grows when running thousands of requests        | Each in-flight request holds its own `cancelFlag` shared_ptr + buffered body. Use `MaxBodyBytes` and let handles drop out of scope. |

## See also

- [Lua HTTP API](../../Lua/Networking/Http.md) — full Lua reference with examples.
- [Native Addons](../NativeAddon/NativeAddon.md) — addons can call the same `Http::*` API.
- [polyphase-controller skill](../../../.claude/skills/polyphase-controller/SKILL.md) — for the editor's *inbound* REST server (different direction).
- `Engine/Source/Network/Http/` — the source. `HttpBackend.h` for the backend contract.
- `External/mbedtls/README.md` — Wii/GCN TLS setup.
- `Polyphase-Examples/HTTP-Client-Demo/Scripts/` — runnable verification tests.
