# Port tools

Scripts for bringing a game into Polyphase over the editor's MCP server. The procedure is in
`.claude/skills/polyphase-port/SKILL.md`, and the mapping tables in `.llm/Porting.md`.

They need Node 18 or later and no packages. `prep-assets.mjs` also needs `ffmpeg` and `ffprobe`, and Python with
`fonttools` and `brotli` only for a `.woff2` that has no `.woff` beside it. On PATH by default, or passed in.

Tools that talk to the editor need it running with `-mcp 7932`. Set `PMCP_PORT` or `--port` for another port.

## Where a port goes

A port lives inside its Kitlig project: the source game in `web/<slug>`, the Polyphase project beside it in
`dev/<slug>`, with the same slug. `project new` takes the project's name from the folder, so that gives
`dev/<slug>/<slug>.octp`.

```js
import { portTarget } from './index.mjs'
const { source, project, octp } = portTarget('C:/Work/MyKitligProject', 'dungeon-blaster')
await editor.call('project', { action: 'new', path: project, scene: 'SC_Menu' })
```

`web/` stays read only. A game with no Kitlig project can go anywhere, but keep the slug-named folder.

## Using these from an app

Kitlig is the intended front end: it launches `Polyphase.exe -mcp <port>`, connects as an MCP client, and offers
**Port to Polyphase** on a game and **Send to Polyphase** on assets. So every tool here is a library first and a CLI
second, and has to stay that way:

- One options object in, plain JSON out. `index.mjs` exports them all.
- Nothing depends on Claude, this repo's location, the working directory or a shell. Paths, the MCP port and the
  programs to run are passed in. Child processes run with `execFile`, never through a shell.
- Progress goes to `onEvent`, one object per event: `{ tool, type, ...data }`, with `type` one of `start`, `progress`
  (`done`, `total`), `log` (`level`), `check` (`ok`, `what`, `got`) and `done`. `message` is a line fit to show.
- Failures throw `PortError`, whose `toJSON()` is `{ code, message, details }`. `ERRORS` lists the codes: `no-editor`,
  `tool-error`, `rpc-error`, `missing-program`, `bad-input`, `test-failed`. A test that fails is a result, not a throw.

```js
import { createClient, prepAssets, portTarget, PortError } from './index.mjs'
const editor = createClient({ port: 7932, onEvent: (e) => sendToUi(e) })
await editor.waitForEditor()
const audio = prepAssets({ kind: 'audio', inputs: ['web/game/assets/sfx'], out: 'tmp/audio', prefix: 'sfx_', programs: { ffmpeg: bundledFfmpeg, ffprobe: bundledFfprobe }, onEvent })
```

| Function | Takes | Returns |
|---|---|---|
| `createClient` | `port`, `host`, `onEvent` | `{ call, lua, batch, listTools, waitForEditor, stopPlay }` |
| `portTarget` | Kitlig project folder, slug | `{ source, project, octp }` |
| `prepAssets` | `kind`, `inputs`, `out`, `prefix`, `max`, `programs`, `onEvent` | `{ files, failed }` |
| `buildRibbon` | `config`, `baseDir`, `out`, `onEvent` | `{ out, length, groups }` |
| `fontMap` | `files`, `fontsource` | the plan, one entry per font asset |
| `sceneRequests`, `applyScene` | `scene`, `parent`, `meshScene`, `staticPrefix`, `kitOffset`, `client` | `{ requests, unmapped, errors }` |
| `driveTest` | `rules`, `usePad`, `shot`, `args`, `client`, `onEvent` | `{ passed, timedOut, controls, errors }` |
| `navTest` | `plan`, `baseDir`, `shots`, `client`, `onEvent` | `{ passed, failed, checks }` |

| Tool | Generic? |
|---|---|
| `pmcp.mjs` | Yes |
| `prep-assets.mjs` | Yes |
| `ribbon.mjs` | Yes, for anything with a centreline and kit meshes in `.glb` |
| `font-map.mjs` | Yes for CSS and HTML. Reads Kitlig Play scene JSON too |
| `drive-test.mjs`, `follow-line.mjs` | Yes. You write a small rules module |
| `nav-test.mjs` | Yes, for any game using `Button` |
| `kitlig-scene.mjs` | No: Kitlig Play only. Copy it as the shape for another engine's front end |
| `common.mjs`, `index.mjs` | Shared errors, events and `portTarget`; the library entry point |

## pmcp.mjs

The MCP client. Use it from the command line or import it.

```bash
node pmcp.mjs --list
node pmcp.mjs guide '{"topic":"porting"}'
node pmcp.mjs scene '{"action":"info"}'
node pmcp.mjs view '{"action":"game","width":1280}' --out shot.png
```

```js
import { call, batch, lua, sleep, waitForEditor, P, C, hex } from './pmcp.mjs'
await waitForEditor()
await batch([C({ type: 'Node3D', name: 'Group' }), P('Group', 'Visible', false)])
console.log((await lua('return 1 + 1')).results[0])
```

## prep-assets.mjs

```bash
node prep-assets.mjs audio src/sfx --out out/audio --prefix sfx_     # 16-bit 44.1 kHz wav
node prep-assets.mjs textures src/sky --out out/sky --max 2048       # power-of-two sides
node prep-assets.mjs fonts src/fonts --out out/fonts                 # .woff2 to .woff or .ttf
```

## ribbon.mjs

Bends kit tiles along a centreline into one `.glb`, one mesh per material, with no gaps on bends.

```bash
node ribbon.mjs track.json --out Track1Road.glb
```

```json
{
  "centreline": "centreline.json",
  "closed": true,
  "width": 16,
  "road": { "mesh": "roadStraight.glb", "xRange": [0, 1], "skirt": -0.12 },
  "start": { "mesh": "roadStart.glb", "xRange": [0.13, 1.13], "from": -6, "to": 2 },
  "walls": [{ "mesh": "barrierWall.glb", "lateral": [-8.5, 8.5], "pitch": 6, "height": 5, "depth": 5 }]
}
```

`centreline` is a file or an inline array of `[x, z]`, or `{"pts": [...]}`. Tile x runs across the road and z
along it. Wall x runs along the wall. The tool stops if a bend is too tight for the width. Import the result
with `scene: true`, then place the `SM_` meshes with `Collision` off.

## font-map.mjs

```bash
node font-map.mjs style.css index.html scene.json --fontsource node_modules/@fontsource
```

Lists one font asset per family, weight and style, the selectors using it, and whether it can ship. Add
`--json` for the plan as data. It reads rules one at a time, so inheritance is approximate: a rule that only
sets a weight takes the first family found.

## kitlig-scene.mjs

```bash
node kitlig-scene.mjs scene.json --report                 # what maps, and what's left by hand
node kitlig-scene.mjs scene.json --out requests.json
node kitlig-scene.mjs scene.json --apply --kit-offset=-0.35,-0.01,-0.65
```

Open the target scene first. It handles the entity tree, primitives, models, lights and cameras. Everything
else is listed by `--report`, because it becomes widgets, Lua or assets rather than one node each.

## drive-test.mjs

Plays the game with simulated input from a rules module, and exits non-zero unless the rules say it passed
with a clean log. Lua only reads state.

```bash
node drive-test.mjs rules.mjs --shot out.png -- 1 3
node drive-test.mjs rules.mjs --pad
```

```js
import { purePursuit } from './follow-line.mjs'
export const scene = 'SC_Level1'
export const state = 'return Game.Snapshot()'             // Lua returning one JSON string
export const keys = { accel: 'W', left: 'A', right: 'D' } // control to key name
export const pad = { accel: 'A', steerAxis: 'AxisLX' }    // control to Gamepad.<name>
export const timeLimit = 120000
export function decide(state, now) { return { hold: ['accel'], tap: [], axis: 0 } }
export function check(state, seen) { return { done: state.lap > 1, passed: seen.has('accel'), note: '' } }
export function setup(args) {}                            // optional: what follows --
```

## nav-test.mjs

Walks the menus from a steps file. It needs `Button`, and shuts out the real mouse.

```bash
node nav-test.mjs nav-steps.json --shots out
```

```json
{
  "scene": "SC_Menu",
  "steps": [
    { "selected": "BtnPlay", "why": "opens on Play" },
    { "pad": "down" }, { "selected": "BtnOptions", "why": "D-pad down" },
    { "stick": "up", "hold": 1500 }, { "selected": "BtnPlay", "why": "a held stick moves once" },
    { "pad": "a" }, { "scene": "SC_Level1", "why": "A starts the game" }
  ]
}
```

Steps: `pad` (up, down, left, right, a, b), `stick` with `hold` or `wobble`, `key`, `mouse`, `click`, `selected`,
`visible` with `is`, `scene`, `lua` with `equals` (`@file.lua` runs a file beside the steps), `wait`, `shot`.

## Worked examples

`dev/kart-crash-circuit/Tools` and `dev/dungeon-blaster/Tools` in the test project are whole ports using these. In the
second, `rebuild.mjs` makes the game from an empty project, reading the source's scene JSON, `play-test.mjs` plays it
to the win by keyboard or gamepad, `walk-test.mjs` is the stuck test, and `reference-physics.mjs` runs the original's
collision in Node to compare with.
