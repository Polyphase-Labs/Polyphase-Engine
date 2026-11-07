---
name: polyphase-port
description: Port a game from another engine into Polyphase by driving the running editor over MCP. Use when the user wants to bring a game, level or prototype into Polyphase, rebuild a Kitlig Play, three.js, Unity, Godot or web game as a Polyphase project, convert scenes, models, audio, fonts or HTML UI for it, or test a port by playing it. Kitlig Play is the worked example. For decompiled console games use polyphase-recomp instead.
---

# Porting a Game into Polyphase

You build the game in the running editor over its MCP server, write the logic as Lua, and prove it by
playing it with simulated input. Tools are in `Tools/Port/`, with usage in `Tools/Port/README.md`. The
mapping tables and Lua equivalents are in `.llm/Porting.md`. The endpoints are in the `polyphase-controller`
skill and `.llm/ControlServer.md`.

With no repo to hand, call the MCP `guide` tool: topics `porting`, `scripts`, `ui`, `input`, `assets`, `testing`.

A port goes in its Kitlig project, at `<kitlig project>/dev/<slug>`, with the slug of the source in `web/<slug>`, which
stays read only. `portTarget` in `Tools/Port/common.mjs` gives the paths. Kitlig is the intended front end: it will
launch the editor with `-mcp`, connect as an MCP client, and offer Port to Polyphase and Send to Polyphase. So any tool
you add or change in `Tools/Port` stays an importable function with JSON in and out and a thin CLI on top, with no
dependence on Claude, this repo's location or a shell, paths and the port passed in, progress through `onEvent`, and
failures as `PortError`. See "Using these from an app" in `Tools/Port/README.md`.

## Rules for the whole job

- Keep a script for every step, so the game rebuilds from an empty project. Hand edits over MCP vanish the
  next time a scene is rebuilt, so put each fix in the script that makes that thing.
- Port the logic line for line: same constants, same order of updates. Don't improve it while porting.
- Test after each scene, by playing it. A clean build proves nothing about a game.
- Save explicitly. Nothing saves itself: `scene save`, `assets save`.
- Keep one editor on one port. Close it before building the engine.

## 1. Set up

Launch the editor, with `-project` if the project exists:

```bash
Polyphase.exe -mcp 7932 -project "C:/Work/MyKitligProject/dev/my-game/my-game.octp"
```

```bash
node Tools/Port/pmcp.mjs project '{"action":"new","path":"C:/Work/MyKitligProject/dev/my-game","scene":"SC_Start"}'
node Tools/Port/pmcp.mjs project '{"action":"set_settings","windowWidth":1920,"windowHeight":1080}'
```

Read the source before writing anything: list its scenes, entities, assets, scripts and every API call it
makes, and count them. That list is your checklist, and the mapping tells you which of it needs work by hand.

## 2. Assets

Convert first, then import, so nothing is changed behind your back.

```bash
node Tools/Port/prep-assets.mjs audio  src/sfx   --out out/audio --prefix sfx_
node Tools/Port/prep-assets.mjs textures src/sky --out out/sky --max 2048
node Tools/Port/prep-assets.mjs fonts  src/fonts --out out/fonts
```

Make the folders first with `assets mkdir`: an import into a folder that isn't there is refused.

Import models as scenes, with collision off unless the game uses it, and share materials across a kit:

```json
{ "action": "import", "path": "C:/src/car.glb", "scene": true, "sceneName": "car", "directory": "Models",
  "enableCollision": false, "shareAssets": true, "sharedFolder": "Shared" }
```

That gives `SC_car` and `SM_car_<mesh>`. Check the result's `fixups` and `pendingDialogs`.

Rigged models are different: a scene import makes them static. Use `combine` for one `SkeletalMesh` with every mesh and
clip in the file. Check a `.glb` for `skins` and `animations` before choosing:

```json
{ "action": "import", "path": "C:/src/hero.glb", "combine": true, "name": "SK_hero", "directory": "Models/Chars" }
```

## 3. Scripts

Port the game logic to Lua (`.llm/Porting.md` has the equivalents). Write with `scripts write`, which refuses
code that doesn't compile. A script is a global table named after its file, with `Create`, `GatherProperties`,
`Start` and `Tick(dt)`. Move data such as track points into generated Lua tables.

Add one read-only function that returns the game's state as JSON, such as `Race.Snapshot()`. Every test reads
this, and you'll want it the first time something misbehaves.

## 4. Scenes

Write one build script per scene that sends `batch` requests, and clears its own groups first so it can
re-run. `Tools/Port/kitlig-scene.mjs` shows the shape and does this for Kitlig Play; for another engine, write
a front end the same way.

- Group nodes under a few parents, such as Scenery, Cars and Pools.
- Put repeated uniform-scale props in one `InstancedMesh3D` per mesh, with `paint instances`.
- Make pooled things, such as rockets and sparks, ahead of time and park them out of sight.
- Turn `Collision`, `Overlaps` and `Physics` off on scenery. Games with their own movement want all three off.
- Road or track kits: don't place rigid tiles along a curve. See step 5.

## 5. Roads, rails and anything following a curve

Rigid tiles turned to a curve leave wedge gaps on the outer edge of every bend, and the source may hide them
with a dark base. Bend the kit's own meshes along the centreline instead: `Tools/Port/ribbon.mjs` takes a
centreline and kit meshes and writes one seamless `.glb`, one mesh per material. It also cuts node counts by
well over 90%.

## 6. UI

Rebuild the HTML or canvas overlay as widgets under the scene's Canvas, using the source's own pixel sizes at
one resolution, then scale in Lua:

```lua
Renderer.SetGlobalUiScale(Renderer.GetScreenResolution(1).y / 1080)
```

Widgets only draw during play, so `play start` before `view game`.

Run `Tools/Port/font-map.mjs` on the CSS to list the font assets needed. Each weight and style is its own
asset. Set `Font` on each widget, and `Outline Size` and `Outline Color` for a stroke.

Every screen must work by gamepad. Set these on each screen's buttons:

| Property | Set on |
|---|---|
| `Default Focus` | The button a screen should open on |
| `Cancel Button` | The back or close button |
| `Selected Border Width`, `Selected Border Color` | Every button, or nobody can see the selection |

Move focus when a panel opens: `Button.SetSelected(backButton)`. Direction finding is automatic.

## 7. Verify

Test by playing, with input over MCP only. `lua eval` may read state. If it writes game state, the test proves
nothing, apart from setup steps that are clearly marked and kept out of the shipped game.

```bash
node Tools/Port/drive-test.mjs rules.mjs -- 1 1          # plays the game; fails unless every control worked
node Tools/Port/drive-test.mjs rules.mjs --pad -- 1 1    # the same on a simulated gamepad
node Tools/Port/nav-test.mjs nav-steps.json --shots out  # every menu by pad, keyboard and mouse
```

Add a stuck test for anything that walks: every wall, corner and doorway by input, reading position, with enemies
switched off as marked setup. Every wait in a test needs a hard timeout, and no change for 40 s should fail the run.

The bar for done:

1. The game plays start to finish, by keyboard and by gamepad, with zero errors in `view log`.
2. Every screen with buttons works by gamepad alone. That includes a whole loop with no mouse: menu, game,
   results, next, menu. Check that a held stick moves once, and that the press opening a screen doesn't also
   press its first button.
3. `view game` matches the original at the same camera spots. Run the original beside it, and fit light and
   sky to a real frame.
4. The packaged game runs. The MCP server isn't in a packaged game, so drive that with real input.
5. A rebuild from an empty project works.

## 8. Package

An engine change needs a fresh Release build first, because the package reuses `Release/Polyphase.exe`.
Shader source changes need `Engine/Shaders/GLSL/compile.bat` too.

```bash
msbuild Polyphase.sln -p:Configuration=Release -p:Platform=x64 -m    # with the editor closed
node Tools/Port/pmcp.mjs build '{"action":"start","platform":"Windows"}'
node Tools/Port/pmcp.mjs build '{"action":"status"}'
```

`build status` times out while assets cook, because the editor's main thread is busy. Keep polling. Copy licence
files into the package afterwards.

## Traps

| Trap | What to do |
|---|---|
| `Physics` makes a body dynamic | Static geometry wants `Collision` alone. Scenery in a game with its own movement wants neither |
| A node with children is forced to uniform scale, by design | Stretch only leaf nodes: a Node3D parent with one leaf per mesh. `InstancedMesh3D` instances scale per axis |
| Rigid kit tiles on a curve leave wedge gaps | Bend them with `ribbon.mjs` |
| Kit `.glb` files can carry a node offset | A linked scene keeps it. A mesh placed by hand loses it, so add it back, scaled by the node's scale |
| `SM_Cube` is 2 units wide | Halve a unit-cube scale. Other engine meshes are similar: check before scaling |
| Widget colour alpha carries to its children | Never put text or buttons inside a see-through Quad. Use a plain Widget with a backdrop Quad and the content as siblings |
| Widgets don't draw while editing | `play start` before `view game` |
| A border grows outward and a Button's scissor crops it | Use `Selected Border`, which handles this, rather than `Border Width` on a Button |
| Non-power-of-two textures | Resized by default. Convert first, or pass `nonPowerOfTwo` |
| `node create` with `parent` keeps the world transform | A child under a placed parent lands at the origin. Set `Position`, `Rotation` and `Scale` properties after, which are local |
| `node create` positions are world | Same reason: use the properties for anything under a parent |
| Names are global to `FindNode` | Give a repeated child a unique name, set its properties, then rename it last with `Name` |
| A skinned model comes in static | Import with `combine`, not `scene` |
| `GetLoadedSceneName` is empty in the first scene | The root node's name gives it: `SC_Level1_Root` |
| Lua numbers are 32-bit | `LUA_32BITS`: a source's double maths loses precision. Strict "touching isn't overlapping" tests need a tolerance |
| A character that seems stuck | Check it's not your test bot first, then run the source's algorithm in Node on the same colliders: the stop may be in the original |
| Start order isn't tree order | It can differ on the first play after launch. Shared setup runs once per scene from every script's Start, keyed on the root node's id. Test in a freshly launched editor too |
| Sound must be 44.1 kHz wav | Convert first. No mp3 or ogg import |
| Font weights and italics are separate assets | Import each. There's no synthetic bold or italic |
| Font atlas is one size, 96 at most | Text above its size blurs. Set `fontSize` on import |
| `.woff2` is refused | Use the `.woff` beside it, or `prep-assets.mjs fonts` |
| Real mouse interferes with tests | Send `{type:mouseExclusive,value:true}` before `play start`, and `input release` after |
| A gamepad button set `down` stays held | Send `up`, or use `tap` with `frames` |
| Escape stops play in the editor | Test it in the package |
| `SetRotation` applies Z, Y, X; three.js Euler XYZ doesn't | For rotation on more than one axis, compute a quaternion and use `SetRotationQuat` |
| Looping sounds outlive a scene | `Audio.StopAllSounds()` before `LoadScene` |
| Lighting doesn't carry over | Fit it to a screenshot of the original. Expect intensities far from the source's numbers, and keep the tuned values in the build script |
| A full scene rebuild loses anything set after it | Put tuning in the build script, not a one-off |
| Changed `.glsl` source | Run `compile.bat`. `Engine/Shaders/GLSL/bin` isn't tracked |
| Package ships old engine code | Build Release first |
| `build status` errors during cooking | The editor is busy. Poll again |
| `-mcp` port already taken | One editor per port. Check for a stale process first |
| System fonts and bought assets | Segoe UI and the like can't ship. Pick an open face, check every asset's licence, and ship licence text with the game |

## Worked example: Kitlig Play

A Kitlig Play game is a folder with `scene.json` and `scenes/*.json`, `assets/`, `scripts/*.js` and `themes/`.

1. `kitlig-scene.mjs scene.json --report` lists what maps directly and what's left by hand.
2. `prep-assets.mjs` for `assets/music`, `assets/sfx` and `assets/sky`.
3. Import `assets/**/*.glb` with `shareAssets`.
4. Port `scripts/*.js`, whose `api.*` calls are in the table in `.llm/Porting.md`.
5. `font-map.mjs` on the scene's `UIOverlay` HTML, then rebuild it as widgets.
6. Track data files become generated Lua tables.
