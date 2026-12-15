# Workflow Tools

A set of editor panels and commands for finding things, keeping a scene tidy and checking what a project costs. None of them change the scene or asset formats, and none are needed to open an existing project. Everything they store sits beside the project, not inside it.

| Tool | Where | Default key |
| --- | --- | --- |
| Command palette | Tools > Command Palette | Ctrl+K |
| Favorites | View > Panels > Favorites | |
| References | View > Panels > References, or Find References on an asset | |
| Storage | View > Panels > Storage | |
| Scene Check | View > Panels > Scene Check | |
| Notes | View > Panels > Notes | |
| Copy / paste transform | Edit menu, node right-click menu | Ctrl+Shift+C / Ctrl+Shift+V |
| Group / ungroup | Edit menu, node right-click menu | Ctrl+Shift+G |
| Batch rename | Edit menu, node right-click menu | Ctrl+F2 |
| Selection back / forward | Edit menu | Alt+Left / Alt+Right |
| Isolate selection | Edit menu, node right-click menu | Shift+H |
| Measure | Tools > Measure | unbound |

Every key can be changed in Edit > Editor Hotkeys.

## Command palette

Type to search editor commands, menu items added by addons, assets and the nodes of the open scene. The match is fuzzy, so `savsc` finds Save Scene. Enter runs the highlighted row; Up and Down move through the list.

Start the query with a symbol to narrow it:

| Prefix | Shows only |
| --- | --- |
| `>` | commands |
| `#` | assets |
| `@` | nodes in the open scene |

Choosing a scene opens it. Choosing another asset selects it and shows it in the asset browser. Choosing a node selects it and frames it in the viewport.

## Favorites

Pin the things you return to: assets, scenes, asset folders, and individual nodes inside a scene.

- Drag a node from the scene tree, or an asset or folder from the asset browser, into the panel. Add to Favorites on their right-click menus does the same.
- Click a favourite to select it. Double-click to go there: a scene opens, a folder is shown in the asset browser, and a node favourite opens its scene if needed, then selects and frames the node.
- An asset favourite can be dragged out again, into an inspector slot or the viewport. Hold Alt while dragging to reorder inside the panel instead.
- Groups can be nested, renamed and given a colour from their right-click menu.
- Node favourites for the open scene are also listed together under This Scene at the top.
- A favourite whose asset or node no longer exists is greyed out and marked missing, not removed.

A group marked Shared with Team is saved to `EditorData/Favorites.json` in the project, which can be committed. Other groups are saved to `Saves/Favorites.user.json`.

## References

Shows what uses an asset and what the asset uses. Right-click an asset and choose Find References, or leave Follow selection ticked to track the asset browser.

The Unused Assets tab lists project assets that no other asset and no script refers to, largest first.

The editor finds references by reading the asset files, without loading them, so a scan of a large project is quick and uses little memory. Scripts and UI documents are searched for asset names in quotes. An asset that is only ever loaded by a name put together in code will be listed as unused, so check before deleting. Press Rescan after importing, deleting or saving assets.

## Storage

Every asset by size.

- **Bars** is a sortable table with a bar per asset. Click a column header to sort.
- **Grid** is a treemap: each asset is a rectangle sized by the space it takes, grouped by type or by folder.
- The strip at the top shows each type's share of the total.

Filter by type, by name or folder, by minimum size, and by scope (project, addons, engine). Only unused keeps the assets nothing refers to.

The size is the source file on disk by default. To see what a build contains, pick a packaged build from the same menu: the sizes then come from the loose asset files in `Packaged/<target>`. A build that embeds its assets or packs them into `Content.pak` has no loose files to read.

Set a budget in megabytes to compare the listed total against a disc or cartridge size; the total turns red when it goes over. Export CSV writes the listed rows to `Saves/StorageReport.csv`.

Click a row or rectangle to select the asset; double-click to show it in the asset browser. The right-click menu has Reveal in Asset Browser, Reveal in File Explorer, Find References and Add to Favorites.

## Scene Check

Counts what the open scene draws and compares it with a budget for the target you pick: triangles, mesh draws, lights and texture memory. It also lists likely mistakes:

- a mesh node with no mesh assigned
- two siblings with the same name
- a node scaled to zero on an axis
- a texture larger than the target allows, or not a power of two on a console target
- a scene with no camera

Click a finding to select the node.

The budgets are starting points, not limits measured on hardware. Tick Edit budgets and set them to what your game can afford on each target. Texture memory is counted uncompressed, so a cooked console build usually uses less.

## Marks, notes and presets

Right-click a node in the scene tree:

- **Mark** gives the row a colour, turns it into a header band for organising a long tree, or attaches a note. A node with a note gets a small flag; hover it to read the note.
- **Presets** saves the node's settings under a name and applies a saved preset to other nodes of the same type. Name and transform are left out so a preset can be applied anywhere.

The Notes panel lists the notes from every scene with a done checkbox. Double-click one to open its scene and select the node. Add Scene Note attaches a note to the scene as a whole.

Marks are saved to `EditorData/SceneMarks.json` and presets to `EditorData/Presets/`. Neither is written into a scene, and neither is packaged.

## Editing tools

- **Copy and paste transform** copies the selected node's position, rotation and scale and pastes them onto every selected node.
- **Copy / Paste Values** on the node right-click menu does the same for all of a node's properties.
- Right-click a property's name in the inspector to copy, paste or reset that one value.
- **Group** puts the selected nodes under a new parent placed at their centre. **Ungroup** moves a node's children up a level and removes it. Both keep world transforms and are one undo step.
- **Batch Rename** renames every selected node, or every selected asset, with find and replace, a prefix, a suffix and numbering. The table shows the result before anything changes. Asset renames cannot be undone.
- **Selection back and forward** step through what you had selected, nodes and assets alike.
- **Isolate** hides everything except the selection. Lights stay on. Press the key again to show everything. Isolation is undone automatically before a scene is saved and before play starts, so it is never saved by accident.
- **Measure** lets you click points in the 3D viewport and shows each segment's length, the total and the angle at every corner. A point lands on whatever has collision under the cursor, and on the ground plane otherwise. Right-click removes the last point; Esc ends.

While the game is playing in the editor, the window has a coloured frame and a reminder that changes made now are lost when play stops. Turn it off with Toggle Play-Mode Frame in the command palette.

## Files these tools write

| File | Contents | Commit it? |
| --- | --- | --- |
| `EditorData/Favorites.json` | Shared favourite groups | Yes |
| `EditorData/SceneMarks.json` | Row colours, headers and notes | Yes |
| `EditorData/Presets/` | Property presets | Yes |
| `Saves/Favorites.user.json` | Personal favourite groups | No |
| `Saves/StorageReport.csv` | The last exported storage report | No |

A project that never uses a tool gets none of its files.
