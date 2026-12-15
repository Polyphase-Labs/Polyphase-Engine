# Recorder and Tutorial Scripts

The editor can record its own window to a video, and it can be driven by a script: a list of steps that
clicks, types and walks menus through a visible cursor. Put together, a script plus a recording is a
tutorial video you can render again whenever the interface changes.

Everything here is editor-only and needs the Vulkan renderer.

- [Recording the window](#recording-the-window)
- [Preferences](#preferences)
- [Tutorial scripts](#tutorial-scripts)
- [Step reference](#step-reference)
- [Targets](#targets)
- [Writing a script by using the editor](#writing-a-script-by-using-the-editor)
- [From a tool or an AI agent](#from-a-tool-or-an-ai-agent)
- [Limits](#limits)

## Recording the window

Open **Tools > Recorder**, press **Record**, use the editor, press **Stop Recording**. `Ctrl+Alt+R` starts
and stops from anywhere, including during Play In Editor; rebind it under Preferences > Editor Hotkeys.

The video is the size of the editor window when recording started, with the whole interface in it. The
Recorder panel hides itself while recording unless you turn that off. The system cursor is not part of
what the renderer draws, so the editor draws its own, with a ring on each click.

Recordings go to `<Project>/Recordings/`, or beside the editor's preferences when no project is open.

Sound is not recorded.

## Preferences

**Preferences > External > Recording**

| Setting | What it does |
|---|---|
| FFmpeg | The `ffmpeg` executable, or the folder it is in. Blank uses the one on `PATH`. The page shows what it found. |
| Format | MP4 (H.264), WebM (VP9), or a PNG sequence |
| Frame Rate | 24, 30 or 60 |
| Quality | High, Medium, Small file |
| Output Folder | Where recordings go. Blank is `<Project>/Recordings/` |
| Draw a cursor | The editor's own cursor in recordings |
| Hide the Recorder panel | Keep the panel out of the video |

The editor does not include a video encoder. It pipes frames to [ffmpeg](https://ffmpeg.org), which you
install yourself. Without it, recordings are saved as a PNG sequence, which is slow and drops frames.

## Tutorial scripts

A script is a JSON file:

```json
{
  "name": "Editor Tour",
  "record": true,
  "steps": [
    { "type": "chapter", "title": "Menus" },
    { "type": "caption", "text": "Every panel can be opened from View > Panels." },
    { "type": "menu", "path": "View/Panels/Timeline" },
    { "type": "highlight", "target": "Timeline", "seconds": 2, "wait": true },
    { "type": "click", "target": "Create New" },
    { "type": "type", "text": "My Game" },
    { "type": "key", "key": "Enter" }
  ]
}
```

Run one from **Tools > Recorder > Run Script...**. While it plays, your mouse and keyboard are shut out
so they can't disturb it; **Escape** stops it.

`Tools/TutorialScripts/EditorTour.json` is a working example that runs from the startup screen.

| Field | Meaning |
|---|---|
| `name` | Shown in the panel and the log |
| `record` | `true` renders the run to a video |
| `output` | The video file. Left out, it gets a dated name in the output folder |
| `steps` | The steps, in order |

### What a recorded run produces

- **The video.** A recorded script does not run in real time. The editor's clock is stepped by exactly one
  video frame for each frame it draws, and every frame is kept, so the result has no dropped frames and
  is the same on a fast machine and a slow one.
- **`<video>.srt`**, the captions with their times, for upload as subtitles.
- **`<video>.chapters.txt`**, one `MM:SS Title` per line, the form video sites read chapter lists in.

If a step fails, the run stops there, the reason is shown in the panel, and the video up to that point
is kept.

## Step reference

Pointer and keyboard:

| Step | Fields | |
|---|---|---|
| `click` | `target`, `button`, `count` | `button` is `left`, `right` or `middle` |
| `doubleClick` | `target` | |
| `rightClick` | `target` | |
| `move` | `target` | Move the cursor there without clicking |
| `drag` | `from`, `to`, `button` | Press on one target, release on the other |
| `scroll` | `delta`, `target` | Wheel notches, positive is up. Moves to `target` first if given |
| `type` | `text` | Types into whatever has the text cursor. Click the field first |
| `key` | `key`, `ctrl`, `shift`, `alt`, `seconds` | A key by name: `Enter`, `Tab`, `S`, `F5`. `seconds` holds it down, for a game that reads it every frame |
| `menu` | `path` | A walk from the menu bar: `"View/Panels/Timeline"`, or an array if a label has a slash in it |

Timing:

| Step | Fields | |
|---|---|---|
| `wait` | `seconds` | |
| `waitFor` | `target`, `timeout` | Until the target is on screen |

For the viewer:

| Step | Fields | |
|---|---|---|
| `caption` | `text`, `seconds`, `wait` | Text along the bottom. It stays until the next caption, or for `seconds`. Empty `text` clears it. `wait: true` holds the script for `seconds` |
| `highlight` | `target`, `seconds`, `wait` | A box round the target |
| `chapter` | `title` | A named point in the video. Draws nothing |

Straight to the editor, for setting a scene up without showing the clicks:

| Step | Fields | |
|---|---|---|
| `select` | `nodes` or `node` | Select nodes by name |
| `openScene` | `name` | Open a scene asset |
| `play` | `action` | `start` or `stop` Play In Editor |
| `camera` | `position`, `rotation`, `lookAt`, `seconds` | Ease the editor camera to a pose. Each is `[x, y, z]`; rotation is degrees |

Any step that takes a labelled target waits up to `timeout` seconds (3 by default) for it to appear, so a
click right after something that opens a window needs no `wait` in between.

## Targets

A target says where a step points. It is one of:

| Form | Meaning |
|---|---|
| `"Create New"` | The widget with that label |
| `[640, 360]` | A point in window pixels. For the viewport, where nothing has a label |
| `{ "label": "Close", "window": "Timeline" }` | That label, in a window whose name contains `Timeline` |
| `{ "label": "Delete", "window": "Assets", "index": 1 }` | The second of several |
| `{ "label": "Recent", "partial": true }` | The label may be part of the widget's text |
| `{ "id": "8F03B6D2" }` | A widget by its id, for buttons that are only an icon |

Labels are matched whole, ignoring case and the icon in front of them. If two widgets on screen have
the same label the step fails and names the windows they are in, unless one of them is in a popup or
menu, which wins.

A point target breaks when the layout changes. A label target does not, so prefer labels.

## Writing a script by using the editor

You don't have to write steps by hand. In the Recorder panel:

- **Record Steps** watches what you do and writes the step for each action: a click on a labelled widget
  becomes a click on that label, a trip through the menu bar becomes one `menu` step, typing becomes a
  `type` step, a click in the viewport becomes a point. Use the editor normally, then press
  **Stop Recording Steps**.
- **Inspect** outlines the widget under the pointer and shows the target a script would use for it.
- **Copy** puts the script on the clipboard; **Save Script...** writes it to a file; **Undo Last** drops
  a step you didn't mean.

Recorded steps are a starting point. Open the file and add `caption`, `highlight`, `chapter` and `wait`
steps, set `"record": true`, and run it.

## From a tool or an AI agent

The same things are on the editor's REST controller and its MCP server
(see [ControlServer](../Development/Networking/ControlServer.md)):

| Route | |
|---|---|
| `GET /api/ui/items` | What is on screen: label, window, rectangle |
| `POST /api/ui/actions` | Run steps now: `{ "actions": [...] }` |
| `POST /api/tutorial/run` | Run a whole script, as the body or `{ "file": "..." }` |
| `GET /api/tutorial/status`, `POST /api/tutorial/stop` | |
| `POST /api/record/start`, `/stop`, `GET /api/record/status` | Record without a script |

Over MCP these are the `ui`, `tutorial` and `record` tools.

## Limits

- **No sound.** Add narration afterwards; the `.srt` gives you the script and the timings.
- **System file dialogs** are separate windows the editor neither draws nor controls. A script can't use
  them; open scenes with `openScene` instead.
- **Icon-only buttons and unlabelled fields** have no name to match. Use their `id` (Inspect shows it)
  or a point.
- **Long lists** only draw the rows in view, so a row scrolled out of sight can't be found until a
  `scroll` step brings it in.
- **Flying the camera** with the mouse recentres the real pointer, which a script can't do. Use `camera`.
- **Escape doesn't close menus** in the editor. To close one from a script, click its header on the menu
  bar again, or click somewhere else.
- **The on-screen log** in the viewport is part of the frame, so its messages appear in the video.
- **Resizing the window** while recording crops or pads the picture to the size it started at.
