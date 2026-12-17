# Http (Lua API)

Async HTTP/HTTPS client. Available globally as `Http`. All callbacks fire on the main thread, so you can touch any engine state — node properties, asset references, UI widgets — directly from inside without locking.

For architecture, platform support, and the C++ surface, see [Networking → HTTP Client](../../Development/Networking/Http.md).

```lua
Http.Get("https://api.example.com/status", function(r)
    if r:IsSuccess() then
        print("OK", r:GetStatus(), #r:GetBody(), "bytes")
    else
        print("Error", r:GetStatus(), r:GetError())
    end
end)
```

## Top-level functions

### `Http.Get(url, callback) → handle`

Performs a GET. The callback fires on the main thread when the response arrives.

```lua
Http.Get("https://example.com/foo", function(r) print(r:GetStatus()) end)
```

### `Http.Post(url, body, callback) → handle`

Performs a POST with `body` as raw bytes. Set `Content-Type` via the [Request builder](#request-builder) if needed.

```lua
Http.Post("https://example.com/items", "name=test&count=3", function(r) ... end)
```

### `Http.Put(url, body, callback) → handle`
### `Http.Patch(url, body, callback) → handle`
### `Http.Delete(url, callback) → handle`

Same shapes as `Post` (DELETE has no body).

### `Http.Download(url, path, callback) → handle`

GET straight into a file. The body is written to disk as it arrives, so a large asset never sits in memory and the 64 MiB body limit does not apply. A relative `path` lands in the project's `Saves` folder; missing folders are created. On success `r:GetFilePath()` is the finished file. On failure no file is left behind.

```lua
local handle = Http.Download("https://example.com/song.ogg", "Downloads/song.ogg", function(r)
    if not r:IsSuccess() then return end
    local music = r:GetSoundStream()     -- plays from the file, see below
    Audio.PlaySound2D(music, 1.0, 1.0, 0.0, true)
end)
```

### `Http.Request(verb, url) → request`

Returns a chainable [request builder](#request-builder). Use this when you need headers, body content-type control, custom timeout, or SSL toggle.

`verb` is `"GET"`, `"POST"`, `"PUT"`, `"PATCH"`, `"DELETE"`, `"HEAD"`, or `"OPTIONS"` (case-insensitive).

```lua
Http.Request("POST", "https://example.com/api")
    :Header("Content-Type", "application/json")
    :Body('{"foo":"bar"}')
    :Send(function(r) print(r:GetStatus()) end)
```

### `Http.IsAvailable() → bool`

Returns `false` on platforms without HTTP support (Android), or on Linux when `libcurl4` isn't installed. Always `true` on Windows / 3DS / Wii / GCN with the standard build.

### `Http.GetMissingDependencyMessage() → string`

Diagnostic string when `IsAvailable()` is `false`. Empty string otherwise.

```lua
if not Http.IsAvailable() then
    Log.Warning("HTTP unavailable: " .. Http.GetMissingDependencyMessage())
end
```

## Request builder

Returned by `Http.Request(verb, url)`. Every method except `:Send` returns the same request, so they chain.

| Method                 | Purpose                                                                              |
|------------------------|--------------------------------------------------------------------------------------|
| `:Header(name, value)` | Add (or replace) a request header. Names are case-insensitive.                       |
| `:Body(string)`        | Set the request body. Raw bytes — set `Content-Type` separately if needed.           |
| `:Timeout(ms)`         | Per-request timeout in milliseconds. Default 10000.                                  |
| `:VerifySsl(bool)`     | Toggle TLS certificate verification. Default `true`.                                 |
| `:SaveTo(path)`        | Write the response body to a file instead of memory, as `Http.Download` does.        |
| `:Send(callback)`      | Sends the request and returns a handle. Callback fires on main thread on completion. |

```lua
local req = Http.Request("POST", "https://api.example.com/login")
    :Header("Content-Type", "application/json")
    :Header("Accept", "application/json")
    :Body('{"user":"alice","password":"hunter2"}')
    :Timeout(3000)

local handle = req:Send(function(r)
    if r:IsSuccess() then
        local data = r:GetJson()
        SaveToken(data.token)
    else
        print("Login failed:", r:GetStatus(), r:GetError())
    end
end)
```

## Response object

Passed to your callback. Every method below is non-blocking and safe to call multiple times.

| Method                  | Returns                                                                                                  |
|-------------------------|----------------------------------------------------------------------------------------------------------|
| `:IsSuccess()`          | `true` when status is in `[200, 300)` and there was no transport / TLS / cancel / parse error.           |
| `:GetStatus()`          | HTTP status code as integer (200, 404, 500, …). `0` when the request never reached the server.          |
| `:GetError()`           | Error string (`"Cancelled"`, `"Timeout"`, `"Network"`, …) or `nil` when none.                            |
| `:GetBody()`            | Response body as a Lua string (raw bytes — may contain nulls).                                          |
| `:GetHeader(name)`      | Header value (case-insensitive lookup), or `nil` if absent.                                              |
| `:GetHeaders()`         | Lua table of all response headers, name → value.                                                         |
| `:GetFinalUrl()`        | URL after following any redirects.                                                                       |
| `:GetJson()`            | Lua table parsed from a JSON body. Returns `nil, errMessage` on parse failure.                           |
| `:GetTexture(maxSize, mipmapped)` | New `Texture` asset decoded from a PNG/JPG body, or from the file of a downloaded response. `nil` on failure; the reason is logged. Both arguments are optional: `maxSize` scales the image down so neither side is larger, `mipmapped` defaults to `true`. |
| `:GetSoundWave()`       | New `SoundWave` asset decoded from a WAV or Ogg Vorbis body. `nil` on failure; the reason is logged. |
| `:GetSoundStream()`     | For a response saved to a file: a `SoundWave` that plays the WAV or Ogg Vorbis file from disk in small pieces. `nil` on failure. |
| `:GetFilePath()`        | Path of the saved file for `Http.Download` / `:SaveTo`, or `nil`.                                        |
| `:GetBodySize()`        | Body size in bytes, whether it is in memory or in a file.                                                |

### `:GetJson()` shapes

JSON values map to Lua as follows:

| JSON                  | Lua                                                |
|-----------------------|----------------------------------------------------|
| `null`                | `nil`                                              |
| `true` / `false`      | `true` / `false`                                   |
| number (integer)      | integer                                            |
| number (float)        | number                                             |
| string                | string                                             |
| array `[a, b, c]`     | table with integer keys `1..n`                     |
| object `{"k": v}`     | table with string keys                             |

Nested structures recurse. JSON booleans / nulls round-trip cleanly; numeric precision matches Polyphase's Lua build (single-precision float on console builds).

```lua
Http.Get("https://api.example.com/scores", function(r)
    local data, err = r:GetJson()
    if data == nil then
        Log.Error("JSON parse failed: " .. tostring(err))
        return
    end

    -- e.g. data = { scores = { { name="alice", value=1200 }, ... } }
    for i, entry in ipairs(data.scores) do
        print(i, entry.name, entry.value)
    end
end)
```

## Request handle

Returned by every send variant. Lets you cancel an in-flight request and check whether it was cancelled.

| Method            | Purpose                                                                                  |
|-------------------|------------------------------------------------------------------------------------------|
| `:Cancel()`       | Mark the request for cancellation. Safe to call from anywhere, multiple times. The callback still fires with `IsSuccess()` false and `GetError()` set. |
| `:IsCancelled()`  | `true` if `:Cancel()` has been called.                                                   |

```lua
local handle = Http.Get("https://example.com/slow-endpoint", onResponse)

-- Later, when the player abandons the operation:
handle:Cancel()
```

`handle:GetProgress()` returns two numbers: the body bytes received so far and the total the server announced (`0` when it did not say). Read it from `Tick` to draw a progress bar.

## Keeping memory low

`GetTexture()` and `GetSoundWave()` hold the whole decoded asset in memory. That is right for small things and wrong for a browser full of covers or a music track.

- **Thumbnails:** `r:GetTexture(256, false)` turns a 2048 pixel cover into a 256 pixel one with no mip chain, about a hundredth of the memory.
- **Music and long sounds:** `Http.Download` the file, then `r:GetSoundStream()` (or `Audio.OpenFileStream(path)` for a file that is already on disk). The sound plays through the usual `Audio.PlaySound2D`, `Audio.StopSounds` and `Audio.IsSoundPlaying` calls, but only a small read buffer is in memory: a three minute track costs well under a megabyte instead of about 30.
- **Limits of a streamed sound:** 2D only, a handful at once (four on desktop), no pitch change and no start offset. Use `GetSoundWave()` for short effects that need those.
- **The file is yours:** downloads stay in `Saves` until you delete them, which also makes them a cache. Check for the file before downloading again.

## Defaults

| Field          | Default      |
|----------------|--------------|
| Timeout        | 10000 ms (10s) |
| Max redirects  | 5            |
| Max body size  | 64 MiB       |
| SSL verify     | on           |
| User-Agent     | `Polyphase/1.0` |

Override via the [request builder](#request-builder).

## Worked examples

### Fetch JSON and update a node

```lua
Http.Get("https://api.example.com/status", function(r)
    if not r:IsSuccess() then return end
    local data = r:GetJson()
    if data and data.online then
        statusLabel:SetText("Server online")
    else
        statusLabel:SetText("Server down")
    end
end)
```

### Send a JSON body

Most APIs that take JSON expect a `Content-Type: application/json` header. Use the builder so you can set it.

```lua
local payload = '{"event":"player_died","level":3}'
Http.Request("POST", "https://api.example.com/telemetry")
    :Header("Content-Type", "application/json")
    :Body(payload)
    :Send(function(r)
        if not r:IsSuccess() then
            Log.Warning("Telemetry failed: " .. r:GetStatus())
        end
    end)
```

### Download an avatar texture

```lua
Http.Get(player.avatarUrl, function(r)
    local tex = r:GetTexture()
    if tex == nil then
        Log.Warning("Avatar decode failed for " .. player.name)
        return
    end
    avatarWidget:SetTexture(tex)
end)
```

> Any image size works. On desktop the image is used as is; on console targets a non-power-of-two image is scaled down to the nearest power of two (1024 at most), so serve power-of-two art there if you need exact pixels.

### Play a downloaded sound effect

```lua
Http.Get("https://cdn.example.com/sfx/bell.wav", function(r)
    local snd = r:GetSoundWave()
    if snd then Audio.PlaySound2D(snd, 1.0, 1.0) end
end)
```

WAV decode supports 8/16-bit PCM, mono and stereo, any sample rate. Ogg Vorbis is supported in mono and stereo. The format is read from the file itself, so a wrong `Content-Type` from the server does not matter. The whole sound is decoded into memory: a three minute stereo track is about 30 MB.

### Download music and play it from disk

A long track should not be decoded into memory. Download it to a file, keep it as a cache, and stream it.

```lua
MusicPlayer = {}

function MusicPlayer:Start()
    self.handle = Http.Download("https://cdn.example.com/music/theme.ogg", "Music/theme.ogg", function(r)
        self.handle = nil
        if not r:IsSuccess() then
            Log.Warning("Music download failed: " .. tostring(r:GetError() or r:GetStatus()))
            return
        end
        self.music = r:GetSoundStream()
        if self.music then
            Audio.PlaySound2D(self.music, 0.8, 1.0, 0.0, true)   -- volume, pitch, start, loop
        end
    end)
end

function MusicPlayer:Tick(dt)
    if self.handle then
        local got, total = self.handle:GetProgress()
        if total > 0 then
            self.progressBar:SetScale(Vec(got / total, 1))
        end
    end
end

function MusicPlayer:Stop()
    if self.handle then self.handle:Cancel() end
    if self.music then Audio.StopSounds(self.music) end
end
```

`r:GetFilePath()` is the full path of the saved file. Store it (in your save data, for example) and on a later run play the file without downloading again:

```lua
local music = Audio.OpenFileStream(savedPath)   -- nil if the file is gone or not a WAV / Ogg Vorbis
if music then
    Audio.PlaySound2D(music, 0.8, 1.0, 0.0, true)
else
    -- download it again
end
```

### A grid of cover thumbnails

Ask for the size you draw. Thirty 1024 pixel covers at full size are about 160 MB; at 128 pixels without mipmaps they are under 2 MB.

```lua
for i, song in ipairs(songs) do
    Http.Get(song.coverUrl, function(r)
        local tex = r:GetTexture(128, false)
        if tex then covers[i]:SetTexture(tex) end
    end)
end
```

### Cancel on scene change

```lua
local MyScript = {}

function MyScript:Start()
    self.handle = Http.Get(longPollUrl, function(r)
        if r:IsSuccess() and r:GetError() ~= "Cancelled" then
            self:OnDataReceived(r:GetJson())
        end
    end)
end

function MyScript:Destroy()
    if self.handle then self.handle:Cancel() end
end

return MyScript
```

### Custom timeout for a slow endpoint

```lua
Http.Request("GET", "https://api.example.com/heavy-report")
    :Timeout(60000)               -- 60 seconds
    :Send(function(r)
        if r:GetError() == "Timeout" then
            print("Report took too long, giving up")
            return
        end
        ProcessReport(r:GetBody())
    end)
```

### Check that HTTP is wired up before kicking off a flow

```lua
if not Http.IsAvailable() then
    Log.Error("HTTP unavailable: " .. Http.GetMissingDependencyMessage())
    return
end
```

## Common pitfalls

- **Capturing `self` in callbacks.** Define your callback as a closure that captures `self` from the enclosing function — Lua doesn't auto-bind methods, so passing `self.OnReply` directly drops the `self` argument.

   ```lua
   function MyScript:Fetch()
       Http.Get(url, function(r) self:OnReply(r) end)   -- ✅
       Http.Get(url, self.OnReply)                       -- ❌ self lost
   end
   ```

- **Using the response after the callback returns.** The response object is alive as long as your Lua state holds a reference. If you stash `r` in `self.lastResponse`, that's fine. If you let the callback exit and the local goes out of scope, the response is GC'd.

- **Forgetting `Content-Type` on POST.** Many APIs return 415 (Unsupported Media Type) without it. Use the builder and `:Header("Content-Type", "application/json")`.

- **Treating cancelled callbacks as failures.** A cancelled request still calls your callback. Check `r:GetError() == "Cancelled"` before logging or retrying — it's not a real failure.

- **Large downloads.** The whole response and the decoded texture or sound live in memory. Serve thumbnails at the size you draw them, and keep long music out of `GetSoundWave()`.

- **Assuming callbacks come back in order.** On desktop several requests run at once, so the second request can finish before the first. Capture what each callback needs (an index, a name) instead of relying on arrival order. Consoles run one request at a time.
- **GameCube: don't play downloaded sound while requests are still running.** In Dolphin this combination crashes the emulator; the cause is not known and real hardware is untested. Let the downloads finish, then play. Wii is not affected. Details are in the developer guide under "Wii and GameCube in Dolphin".
- **Requests when play stops in the editor.** Stopping play cancels every request the game sent that is still queued or downloading. Their callbacks never run and a half-finished download is deleted. A packaged game has no such moment: there, cancel what you no longer want yourself, as in [Cancel on scene change](#cancel-on-scene-change).
- **Holding a texture or sound only in a local.** The asset is freed once nothing refers to it. Setting it on a widget or playing it keeps it alive; a value you plan to use later must be stored in a field such as `self.cover`.
- **Expecting a streamed sound to behave like a loaded one.** A sound from `GetSoundStream()` ignores pitch and start time, is 2D only, and only a few play at once. `GetWaveDataSize()` is `0` for it because nothing is held in memory.
- **Long downloads timing out.** The default timeout is 10 seconds. On Linux it covers the whole transfer, so give a large `Http.Request(...):SaveTo(path)` a longer `:Timeout(ms)`.

## See also

- [Networking → HTTP Client](../../Development/Networking/Http.md) — architecture, C++ API, platform / TLS details, JSON helpers.
- [Lua Audio API](../Systems/Audio.md) — pair `:GetSoundWave()` with `Audio.PlaySound2D()`.
- [Texture Lua API](../Assets/Texture.md) — what you can do with the `Texture` returned by `:GetTexture()`.
- `Polyphase-Examples/HTTP-Client-Demo/Scripts/` — runnable verification tests for every feature documented here.
