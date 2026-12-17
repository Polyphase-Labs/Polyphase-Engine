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
| Find in Scene | View > Panels > Find in Scene | |
| Scene Changes | View > Panels > Scene Changes | |
| Asset Grid | View > Panels > Asset Grid | |
| Layouts | View > Layouts | |
| Preview As | View > Preview As | |
| Align, distribute, drop | Edit menu | |
| Script bookmarks | Tools > Script Bookmarks | Ctrl+Alt+B, Ctrl+Alt+N |
| Undo History | View > Panels > Undo History | |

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

With nothing typed, the palette lists what you used most recently, then the rest of the commands.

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

### Replacing an asset everywhere

Replace References, next to the asset's name, points everything that uses it at another asset of the same type.

- Asset files are changed on disk straight away. A copy of each original is written to `Saves/AssetReplaceBackup` first.
- The open scene is changed in memory, as one undo step. Save it to keep the change.
- An asset with unsaved changes is skipped, and the result line says how many were.
- Scripts that mention the old asset by name are counted but not edited.

### Duplicates

The Duplicates tab lists project assets whose contents are identical byte for byte, whatever they are called. Keep One on a copy points every reference to the others at it. The others then appear under Unused Assets and can be deleted.

## Storage

Every asset by size.

- **Bars** is a sortable table with a bar per asset. Click a column header to sort.
- **Grid** is a treemap: each asset is a rectangle sized by the space it takes, grouped by type or by folder.
- The strip at the top shows each type's share of the total.

Filter by type, by name or folder, by minimum size, and by scope (project, addons, engine). Only unused keeps the assets nothing refers to.

The size is the source file on disk by default. To see what a build contains, pick a packaged build from the same menu.

Set a budget in megabytes to compare the listed total against a disc or cartridge size; the total turns red when it goes over. Export CSV writes the listed rows to `Saves/StorageReport.csv`.

Click a row or rectangle to select the asset; double-click to show it in the asset browser. The right-click menu has Reveal in Asset Browser, Reveal in File Explorer, Find References and Add to Favorites.

Build sizes come from a list the packager writes for each target into `Saves/BuildSizes`, so they are exact and include builds that embed their assets or use `Content.pak`. Package the project once after updating the editor to get the list.

## Asset Grid and thumbnails

Asset Grid shows the asset browser's current folder as a grid of pictures. It follows the asset browser, so moving in one moves the other. Click to select, double-click to open, drag an asset out into the scene or an inspector slot.

Thumbnails in Asset Browser, in the same menu, puts the picture in front of each row of the normal asset tree instead.

A texture is shown as itself. A static mesh is rendered once, and a material is rendered on a sphere. Other asset types keep their icon. Pictures are made one per frame as they scroll into view and are kept until the editor closes.

## Scene Check

Counts what the open scene draws and compares it with a budget for the target you pick: triangles, mesh draws, lights and texture memory. It also lists likely mistakes:

- a mesh node with no mesh assigned
- two siblings with the same name
- a node scaled to zero on an axis
- a texture larger than the target allows, or not a power of two on a console target
- a scene with no camera
- changes saved for a node that a linked scene no longer has (see [Linked Scenes](LinkedScenes.md))

Click a finding to select the node it is about. Long findings wrap, and hovering one shows which node a click selects.

The budgets are starting points, not limits measured on hardware. Tick Edit budgets and set them to what your game can afford on each target. Texture memory is counted uncompressed, so a cooked console build usually uses less.

## Linked scenes

The full guide is [Linked Scenes](LinkedScenes.md). In short:

A scene placed inside another scene stays linked to it: edit the linked scene and every instance follows. What an instance changes for itself is an override, and overrides are kept across play, tab switches, saving and reopening.

Overrides are matched to their node by an id, so they survive renaming the node, in the instance or in the linked scene. Scenes saved by an older editor still load; their overrides are matched by name until the scene is saved again.

- **In the scene tree** a blue dot marks a node with overrides. The dot on the instance itself counts everything inside it.
- **In Properties** an overridden property has a blue label, checkboxes included. Right-click the label for Revert to Source or Apply to Prefab.
- **Linked Scene section** at the top of Properties lists every override of the instance, each with Revert and Apply, plus Revert All and Apply All to Prefab. Click an entry to select its node.
- **Revert** puts the linked scene's value back and can be undone. Revert All (also on the instance's right-click menu) is one undo step, and leaves the instance's name, position and rotation alone.
- **Apply to Prefab** writes the instance's value into the linked scene and saves it, so every instance gets it. It can't be undone. Other instances in the open scene that still held the old value are updated too. Close the linked scene's tab first if it is open; the editor refuses otherwise. References to other nodes are not applied.

Nodes can't be added under an instance. To change what it contains, open the linked scene, or choose Unlink Scene to turn the instance into ordinary nodes.

When a node is deleted from the linked scene, overrides that pointed at it have nowhere to go. Scene Check lists each one, names the missing node, suggests a rename when one sibling's name matches, and selects the node to fix when clicked. Saving the scene drops them.

In the New Scene dialog, tick **Prefab (root node only)** for a scene meant to be placed inside others. It starts without a camera, sky, light or canvas, so instances don't bring their own.

## Find in Scene

Lists the nodes in the open scene that match what you fill in: part of the name, part of the node type (Light, StaticMesh, Audio), a tag, and a property condition such as `Radius > 10` or `Visible = false`. Leave the value empty to find every node that has the property at all.

Select All selects the results. To change them together, name a property and a value and press Apply to All: the property is set on every result as one undo step. Numbers, text and true or false can be set this way; one number sets all three axes of a vector.

## Scene Changes

Compares the scene as it is now with the version saved on disk and lists the difference: nodes added, nodes removed, nodes renamed or moved to another parent, and every property that changed with its old and new value. Click an entry to select the node. Press Compare with Saved to refresh.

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

- **Align** moves the selected nodes onto the same X, Y or Z: the first one selected, the lowest, the middle or the highest. **Distribute Evenly** spaces three or more nodes equally between the two outermost. **Drop Selection to Ground** drops every selected node onto the surface below it.

## Layouts and previewing a target

View > Layouts saves the current panel arrangement under a name and switches to a saved one. Reset to Default restores the stock arrangement.

View > Preview As sets the Game Preview to a target's resolution and Scene Check to that target's budget in one step. With no build target chosen for the project, the Game Preview also switches to console lighting for a console target. It does not imitate a console's colour depth or texture limits.

## Script bookmarks

In the built-in script editor, Ctrl+Alt+B adds or removes a bookmark on the cursor's line and Ctrl+Alt+N jumps to the next one. Tools > Script Bookmarks lists them, and they also appear in the command palette. Right-click one in the menu to remove it.

While the game is playing in the editor, the window has a thin frame in the theme's accent colour. A reminder that changes made now are lost when play stops appears at the bottom edge for a few seconds and then fades. Turn both off with Toggle Play-Mode Frame in the command palette.

## Files these tools write

| File | Contents | Commit it? |
| --- | --- | --- |
| `EditorData/Favorites.json` | Shared favourite groups | Yes |
| `EditorData/SceneMarks.json` | Row colours, headers and notes | Yes |
| `EditorData/Presets/` | Property presets | Yes |
| `Saves/Favorites.user.json` | Personal favourite groups | No |
| `Saves/StorageReport.csv` | The last exported storage report | No |
| `Saves/AssetReplaceBackup/` | Originals of files changed by Replace References | No |
| `Saves/BuildSizes/` | Per-target asset sizes written by the packager | No |
| `Saves/ScriptBookmarks.json` | Script bookmarks | No |

A project that never uses a tool gets none of its files.
