# Controller Server

## Overview
REST server for editor remote control. Editor-only (`#if EDITOR`). Uses CrowCpp (header-only HTTP framework) with standalone ASIO. Default OFF, controlled via Preferences > Network.

## Key Files

| File | Purpose |
|------|---------|
| `Engine/Source/Editor/ControllerServer/ControllerServerTypes.h` | `ControllerCommand` struct (function + promise) |
| `Engine/Source/Editor/ControllerServer/ControllerServer.h` | Singleton class: Create/Destroy/Get/Start/Stop/Restart/Tick/QueueCommand |
| `Engine/Source/Editor/ControllerServer/ControllerServer.cpp` | Server lifecycle, Crow app management, command queue drain |
| `Engine/Source/Editor/ControllerServer/ControllerServerRoutes.h` | `RegisterRoutes()` declaration |
| `Engine/Source/Editor/ControllerServer/ControllerServerRoutes.cpp` | All endpoint handlers, JSON helpers (NodeToJson, HierarchyToJson, etc.) |
| `Engine/Source/Editor/Preferences/Network/NetworkModule.h` | Preferences module: port, enabled, log requests |
| `Engine/Source/Editor/Preferences/Network/NetworkModule.cpp` | UI rendering, settings persistence, server control buttons |
| `External/asio/` | Standalone ASIO headers (header-only) |
| `External/Crow/` | CrowCpp headers (header-only) |

## Architecture

```
HTTP Client (curl/Python/Agent)
        |
        v
  Crow I/O Thread (run_async)
        |
        v
  QueueCommand(lambda)  -->  std::queue<ControllerCommand>
        |                           |
   future.get()                     | (main thread)
        |                           v
        |                    Tick() drains queue
        |                    executes lambda on main thread
        |                           |
        v                           v
  Response returned          Engine APIs called safely
```

## Preferences (NetworkModule)

| Setting | Type | Default | JSON Key |
|---------|------|---------|----------|
| Controller Server Enabled | bool | false | `controllerServerEnabled` |
| Port | int | 7890 | `port` |
| Log Requests | bool | false | `logRequests` |

Singleton: `NetworkModule::Get()`. Registered as root module in `PreferencesManager::Create()`.

## Command Line

- `-controller [port]`: starts the server with the normal windowed editor, whatever the preference says, and doesn't change the saved preference. No port = the port from Preferences. Use this when a tool launches the editor and needs screenshots.
- `-bind <address>`: where the server listens. Default `127.0.0.1`, for the Preferences server and `-serve` too. Anything else opens it to the network; `/api/lua/eval`, `/api/scripts/write` and `/api/input` stay refused.
- `-project <path> -serve [port]`: headless service, no window. Scene, node, asset and play routes work; `/api/screenshot*` and `/api/log` don't, because nothing renders and the log window never fills.

## MCP

`POST /mcp` is a stateless Streamable HTTP MCP server on the same port, off by default. Turn it on with Preferences > Network > MCP Server, or launch with `-mcp [port]`, which also starts the controller. `ControllerServerMcp.inl` holds the tools: each action is a table row pointing at a REST route, so add a route, then add a row. Tools group routes by subject to keep the list short. REST stays as the layer underneath, and addon routes keep working. The `guide` tool (`ControllerServerGuide.inl`, route `GET /api/guide?topic=`) returns short how-to notes compiled into the editor, for agents with no repo to read: `porting`, `scripts`, `ui`, `input`, `assets`, `testing`. It works from the startup screen.

## Request Guard

`ControllerRequestGuard` (`ControllerServerApp.h`) runs before every route, addon routes included. It answers 403 to anything with an `Origin` header, because a web page can POST to localhost without a preflight and the server can run Lua. On loopback it also checks `Host`, which stops DNS rebinding. With no project open, only `/mcp`, `/api/guide`, `/api/project*`, `/api/types*`, `/api/log`, `/api/preferences`, `/api/screenshot/editor`, `/api/ui/*`, `/api/record/*` and `/api/tutorial/*` work.

## Simulated Input Timing

`ControllerInputTick` runs through `SetPostInputUpdateCallback`, after `INP_Update` and `SYS_Update`. Earlier in the frame the pump adds real mouse movement on top; later, in `ControllerServer::Tick`, `INP_Update` wipes "just pressed" before the game can read it.

## REST Endpoints

### Scene
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/scene` | `scene`, `editScene`, play/paused state. During play `scene` is what's running, so it follows an in-game `LoadScene`; `editScene` is the open tab, empty during play |
| POST | `/api/scene/new` | Create new scene asset (`{name, type:"3D"\|"2D", createCamera, directory, open}`); built-in 2D/3D only. `directory` is an asset folder, default the current one |
| POST | `/api/scene/open` | Open scene by name |
| POST | `/api/scene/save` | Save current scene |
| GET | `/api/scene/hierarchy` | Recursive node tree JSON |
| PUT | `/api/scene/hierarchy` | Reparent node |

### Nodes
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/nodes/<name>` | Node info (type, transform, visibility) |
| POST | `/api/nodes` | Create node by type name |
| POST | `/api/nodes/<name>/delete` | Delete node |
| PUT | `/api/nodes/<name>/transform` | Set pos/rot/scale |
| PUT | `/api/nodes/<name>/move` | Set position |
| PUT | `/api/nodes/<name>/rotate` | Set rotation (degrees) |
| PUT | `/api/nodes/<name>/scale` | Set scale |
| PUT | `/api/nodes/<name>/visibility` | Show/hide |

### Properties
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/nodes/<name>/properties` | All reflected properties |
| PUT | `/api/nodes/<name>/properties` | Set property by name |
| GET | `/api/nodes/<name>/script-properties` | Script fields |
| PUT | `/api/nodes/<name>/script-properties` | Set script field |

### Play Mode
| POST | `/api/play/start` | BeginPlayInEditor |
| POST | `/api/play/stop` | EndPlayInEditor |
| POST | `/api/play/pause` | Pause |
| POST | `/api/play/resume` | Resume |

### Assets
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/assets` | List registered assets (query: `type`, `prefix`, `engine`) |
| GET | `/api/assets/<name>` | Asset summary (type, path, uuid) |
| GET | `/api/assets/<name>/properties` | All reflected properties of an asset |
| PUT | `/api/assets/<name>/properties` | Set an asset property by name |
| POST | `/api/assets` | Create+register a new asset (`{type, name, directory}`) |
| POST | `/api/assets/<name>/save` | Persist a dirty asset to disk |
| POST | `/api/assets/<name>/delete` | Purge an asset |
| POST | `/api/assets/import` | Import asset from disk path. See Importing below |

### Importing
`POST /api/assets/import` takes `path` and optionally `directory`.

- Models as scenes: `scene: true`, `sceneName`, `importMeshes`, `importMaterials`, `importTextures`, `importLights`, `importCameras`, `enableCollision`, `applyGltfExtras`, `shareAssets`, `sharedFolder`. glTF `baseColorFactor` and alpha become the material's Color and Opacity, converted to display space unless the project is linear. `sharedFolder` is one folder name. In share mode an embedded texture is named from a hash of its bytes, so files embedding the same image share it and different images never meet; a material of the same name is reused only if it looks the same, and otherwise lands as `M_<scene>_<name>`.
- Dialogs: an import never waits on one. `nonPowerOfTwo` is `resize` (default) or `pad`, `sampleRate` is `resample` (default) or `keep`. The result lists changes in `fixups`, and answers with an error and `pendingDialogs` if a row is still waiting.
- Fonts: `.ttf`, `.otf` (TrueType or CFF outlines) and `.woff` import directly; a `.woff` unpacks to its sfnt in `Font::Import`. `.woff2` is refused with the conversion command, as the engine has no brotli. `fontSize` sets the atlas size, up to 96. Text larger than the atlas blurs. Set the font with the node property `Font`.

The open scene stays open across a scene import.

### Game Development (ControllerServerGameRoutes.inl)
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/types`, `/api/types/editors` | Node and asset types; timeline track, clip and graph node types |
| POST | `/api/undo`, `/api/redo` | Editor undo and redo |
| POST | `/api/batch` | `{requests:[{method,path,body}], stopOnError}`, in order. Can't nest |
| POST | `/api/nodes/<name>/duplicate` | Copy a node |
| POST | `/api/nodes/<name>/properties/resize`, `/api/assets/<name>/properties/resize` | Resize an array property |
| POST | `/api/assets/directories` | Create asset folders. `directory: ""` on `POST /api/assets` and `/api/assets/import` means the asset root |
| POST | `/api/directories/delete` | `{path, recursive}`. A folder holding assets needs `recursive: true`. Tabs on its scenes close; the scene you're on refuses, and so does the project root |
| POST | `/api/assets/<name>/move` | `{directory, name}`, either or both. A new name renames the `.oct` file too (the asset is saved), so it lasts past a restart and into builds. A name another asset has is refused, and so is renaming an engine asset |
| POST | `/api/assets/<name>/copy` | `{name, directory}`: a save-as, with its own uuid |
| GET, POST | `/api/scripts`, `/api/scripts/read`, `/api/scripts/write`, `/api/scripts/reload` | Lua under `Scripts/`. Write refuses code that doesn't compile unless `force` is set |
| POST | `/api/lua/eval` | `{code}` in the live Lua state; returns the results as strings |
| POST | `/api/input`, `/api/input/release` | `{events:[...]}`: key, mouseButton, mouseMove, mouseDelta, mouseExclusive, scroll, gamepadAxis, gamepadButton |
| GET | `/api/input/keys` | Key names |
| GET, POST, PUT | `/api/play/state`, `/api/play/step`, `/api/play/timescale` | Inspect, frame step (pause first), time scale |
| GET, PUT | `/api/selection`, `/api/editor/camera` | Selection; editor camera position, rotation or lookAt |
| GET, POST | `/api/project`, `/api/project/open`, `/api/project/new` | Project info, open, create. New lands in its scene and sets it as the default |
| POST, GET | `/api/build`, `/api/build/status` | `{platform}` or `{target}`, then poll. Without a prebuilt `Release/Polyphase.exe` this compiles the engine |

`POST /api/nodes` also takes `scene` (place a saved scene as a linked instance), `position`, `rotation` and `scale`, and defaults `parent` to the scene root. Nodes can be addressed as `uuid:<id>` as well as by name. Property JSON carries `typeName`, `displayName`, `category`, `tooltip`, `isArray`, `minCount`, `maxCount` and `enum`, which is what the inspector draws from GatherProperties. Node reference properties read and write as the node's name.

### Editor UI (ControllerServerUiRoutes.inl)
Drives the editor's own interface through a synthetic cursor (`TutorialRecorder/UiAutomation`). `/api/input` feeds the game; this feeds ImGui and the engine input state together, so panels, menus, gizmos and the viewports all respond.

| Method | Path | Action |
|--------|------|--------|
| GET | `/api/ui/items` | What is on screen: `id`, `label`, `window`, `rect` `[x,y,w,h]` in window pixels, plus `checked`, `open`, `disabled` where they apply. Query: `label`, `window` (substring), `all=1` to add windows and items that are `clipped` or `covered` |
| POST | `/api/ui/actions` | `{actions:[...], wait, hold}`. Loopback only |
| GET | `/api/ui/status` | `busy`, `queued`, `completed`, `ownsInput`, `error`, `cursor`, and `imgui`: hovered, focused and active window, mouse position and button, open popup count |
| GET | `/api/ui/trace` | The last 240 frames a script had the pointer, a line each: position, buttons, hovered and focused window, popups. For a click that reached its target and did nothing; polling `status` every frame instead changes the timing being looked at |
| POST | `/api/ui/release` | Stop the queue, hand input back, hide the cursor |

Actions run in order: `click`, `doubleClick`, `rightClick`, `move`, `waitFor` (`target`; `click` also takes `button`, `count`), `drag` (`from`, `to`), `scroll` (`delta`, `target`), `type` (`text`), `key` (`key`, `ctrl`, `shift`, `alt`), `wait` (`seconds`), `menu` (`path`, `"View/Panels/Input Tester"` or an array). A target is a label, `[x, y]`, or `{label, window, index, partial, id}`. Labels match whole, without their icon glyph, case ignored; `partial: true` lets the label be part of the item's. Two matches is an error naming the windows, unless one is in a popup. A label target waits up to `timeout` seconds (default 3) to appear. One failure drops the rest of the queue.

The request stays open until the actions finish or `wait` seconds pass (default 15, 0 returns at once). While actions run, and for `hold` seconds after (default 2), the real mouse and keyboard are shut out so they can't close a menu between requests; Escape stops the queue. Works with no project open. The registry behind `items` only fills while it is being asked for, and a row a list clipper skipped isn't in it until scrolled into view. Native file dialogs are OS windows and can't be driven.

### Recording (ControllerServerUiRoutes.inl)
Records the editor window to a video (`TutorialRecorder/VideoRecorder`): the interface and the synthetic cursor are in it, sound is not.

| Method | Path | Action |
|--------|------|--------|
| POST | `/api/record/start` | `{path}` for the output file, or nothing for a dated file in the recordings folder. Loopback only |
| POST | `/api/record/stop` | Returns at once; the file is still being finished |
| GET | `/api/record/status` | `recording`, `finishing`, `path`, `usingFfmpeg`, `width`, `height`, `frameRate`, `frames`, `dropped`, `seconds`, `error` |

Format (MP4 H.264, WebM VP9, PNG sequence), frame rate, quality, output folder and the ffmpeg path are the user's, in Preferences > External > Recording; a `path` here should carry the matching extension. Frames are read back from the swapchain in `VulkanContext::EndFrame` and piped raw to an ffmpeg child process, so the engine links no encoder. Without ffmpeg it writes a PNG sequence, slowly. The video is the size the window had at `start`; a resize mid-recording is cropped or padded to it. It runs in real time at a fixed frame rate: late frames repeat, early ones are skipped. The file is ready when `finishing` goes false. Vulkan only; nothing renders under `-serve`. In the editor: Tools > Recorder, or Ctrl+Alt+R.

### Tutorial Scripts (ControllerServerUiRoutes.inl)
A whole scripted walkthrough, played by `TutorialRecorder/TutorialPlayer` and optionally rendered to video.

| Method | Path | Action |
|--------|------|--------|
| POST | `/api/tutorial/run` | A script as the body, or `{file}` for one on disk. Returns once started. Loopback only |
| GET | `/api/tutorial/status` | `running`, `recording`, `name`, `done`, `total`, `seconds`, `error`; when over, `video`, `captions`, `chapters`, `finishing` |
| POST | `/api/tutorial/stop` | Stop it; the video so far is still finished |

A script is `{name, record, output, steps:[...]}`. Steps are the `/api/ui/actions` actions plus `caption` (`text`, `seconds`, `wait`; empty text clears it), `highlight` (`target`, `seconds`, `wait`), `chapter` (`title`), `select` (`nodes` or `node`), `openScene` (`name`), `play` (`action` start or stop) and `camera` (`position`, `rotation`, `lookAt`, `seconds`: eases the editor camera). One parser, `TutorialScript.cpp`, serves this route, `/api/ui/actions` and script files; its header lists every step. `Tools/TutorialScripts/EditorTour.json` is a worked example that runs from the startup screen.

With `record: true` the engine clock is stepped by one video frame per rendered frame (`Clock::SetFixedDelta`) and the recorder takes every frame, waiting for the encoder rather than dropping one, so the same script gives the same video on any machine. Captions go to a `.srt` beside the video and chapters to a `.chapters.txt` (`MM:SS Title` per line), both in video time. A step that fails ends the run and is reported in `error`; the video up to that point is kept. Also in the editor under Tools > Recorder > Run Script.

### Editors (ControllerServerWorldRoutes.inl)
| Method | Path | Action |
|--------|------|--------|
| GET, POST | `/api/terrain/<node>`, `/api/terrain/<node>/heights` | Read heights; set `cells` or a full `heights` grid. Undoable |
| POST | `/api/voxels/<node>` | `cells` and/or `box`. Undoable |
| POST | `/api/tiles/<node>` | `cells`, tile -1 erases. Undoable |
| POST | `/api/instances/<node>` | Replace all instances. Undoable |
| GET, POST, PUT | `/api/timelines/<asset>` + `/tracks`, `/clips`, `/bind`, `/keyframes`, `/clips/<t>/<c>/properties` | Tracks, clips and binding are undoable. A keyframe records the node's current state; keyframes and clip properties aren't undoable |
| GET, POST, PUT | `/api/graphs/<asset>` + `/nodes`, `/nodes/<id>/delete`, `/links`, `/links/<id>/delete`, `/pins` | Node graphs. Not undoable; the editor has no actions for them |

### Diagnostics
| Method | Path | Action |
|--------|------|--------|
| GET | `/api/log` | Tail editor debug log (query: `since`, `limit`, `minSeverity`) |
| GET | `/api/screenshot` | PNG of the Game Preview viewport (query: `width`) |
| GET | `/api/screenshot/editor` | PNG of the entire editor window incl. ImGui chrome (query: `width`) |

The log endpoint reads from the existing `DebugLogWindow` ring buffer (cap 2048 entries) — no parallel buffer is maintained. Each entry has a monotonic `seq` so clients can poll with `?since=<lastSeq>`. Response body: `{ "entries": [{seq, severity, severityName, timestamp, message}, ...], "nextSeq", "dropped" }`. `dropped: true` means older entries the caller hadn't seen yet were evicted from the ring before this poll.

`/api/screenshot` reuses `GamePreview::CaptureScreenshotToMemory` (Vulkan-only) — same readback path as the editor's "Screenshot" button, but returns the PNG inline instead of writing to disk. Captures the Game Preview viewport only (no imgui chrome). Requires Game Preview enabled and rendered at least once.

`/api/screenshot/editor` does a full swapchain readback in `EditorScreenshot.cpp`, hooked into `Renderer::Render` just before `EndFrame()`. Use this for UI/widget authoring or any task where you need to see imgui panels (inspector, hierarchy, debug log) — the Game Preview only renders 3D-camera scenes through `GamePreview::Render`, so it's not useful for UI work outside play mode. The route handler enqueues a `std::promise<EditorScreenshotData>` via `RequestEditorScreenshot`, which the post-render hook `ProcessPendingEditorScreenshots` fulfills — typical latency is one render frame (~16ms). Times out at 2s if no render frame happens (e.g. editor window minimized).

Both screenshot endpoints share the same JSON shape: `{ "format": "png", "width", "height", "data": "<base64>" }`, support optional `?width=N` downscale via `stbir_resize_uint8_linear` (preserves aspect, won't upscale), and are Vulkan-only.

## Thread Safety Model

1. Crow runs on its own I/O thread via `run_async()`
2. Route handlers receive requests on Crow's thread
3. Handlers call `QueueCommand(lambda)` — lambda captures request data, returns JSON string
4. `QueueCommand` packages lambda + `std::promise` into queue, returns `std::future`
5. Handler calls `future.get()` to block until main thread executes
6. `Tick()` on main thread drains queue, executes lambdas, fulfills promises
7. All engine API calls happen only on main thread

Logging is safe on a Crow worker: `Console::WriteOutput` only records the line, and the console's child widgets change on the main thread in `Console::Tick`. Keep it that way. Anything that moves a node between parents off the main thread leaves a null in `mChildren` for an instant, because `std::vector` shifts `SharedPtr`s by move, and the renderer will walk straight into it.

## Native Addon Hooks

Added to `EditorUIHooks.h`:
```c
typedef void (*ControllerRouteCallback)(const char* method, const char* path, const char* body, char* responseBuffer, int32_t bufferSize, void* userData);
typedef void (*ControllerServerEventCallback)(int32_t state, void* userData);
```

Function pointers in `EditorUIHooks` struct:
- `RegisterControllerRoute(hookId, method, path, callback, userData)`
- `UnregisterControllerRoute(hookId, path)`
- `RegisterOnControllerServerStateChanged(hookId, callback, userData)`

Storage in `EditorUIHookManager`: `mControllerRoutes`, `mOnControllerServerStateChanged`

Addon routes handled via `CROW_CATCHALL_ROUTE` — unmatched requests checked against registered addon routes.

## EditorImgui Integration

- `EditorImguiInit()`: `ControllerServer::Create()`, auto-start if enabled
- `EditorImguiDraw()`: `ControllerServer::Get()->Tick()` before `ImGui::Render()`
- `EditorImguiPreShutdown()`: `ControllerServer::Destroy()`

## Adding New Endpoints

1. Add route in `ControllerServerRoutes.cpp` using `CROW_ROUTE(app, "/api/...")`
2. Wrap engine calls in `server->QueueCommand(lambda)` for thread safety
3. Use `crow::json::wvalue` to build response JSON
4. Call `future.get()` and return `crow::response(200, "application/json", result)`
5. Add `LogRequest()` call at handler start for request logging support
