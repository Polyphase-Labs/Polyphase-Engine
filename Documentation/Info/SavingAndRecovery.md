# Saving and Recovery

What the editor does to keep work from being lost, and where to look when something was lost anyway.

| Feature | Where | Default key |
| --- | --- | --- |
| Save Scene | Scene > Save Scene | Ctrl+S |
| Save All | Scene > Save All | Ctrl+Shift+S |
| Undo History | View > Panels > Undo History | |
| Autosave | Preferences > General | on, every 5 minutes |

## Unsaved changes

The editor asks before it throws unsaved work away. The prompt appears when you:

- quit the editor
- close the project, open another one, or create a new one
- close a scene tab that has unsaved changes

It lists every asset, scene and Script Editor file with unsaved changes. **Save All** saves everything listed, **Save Selected** saves only the rows you clicked, **Don't Save** carries on without saving, and **Cancel** goes back.

A scene that has never been saved (its tab reads `*New`) and an untitled script have no file to save to, so the prompt cannot save them. It says how many there are. Cancel, then use Scene > Save Scene As or the Script Editor's Save As.

Automation is not asked: opening a project through the controller server or an addon restart goes ahead as before, because nobody is there to answer.

## Save All

Save All writes what has unsaved changes: assets, open scenes and Script Editor files. It does not touch anything else.

Tools > Resave All Assets is a different command. It loads and rewrites every asset in the project, which is meant for moving a whole project to a new asset format.

## Deleting assets

Deleting an asset or a folder asks first. For assets, the prompt says what still refers to them: other assets that use them, and scripts that name them in a string. The check reads the asset files on disk, so an asset loaded by a name that code builds at run time will not show up.

Deleted files are not removed. They are moved to `<Project>/Intermediate/Trash/<date-time>/`, keeping their path under the project. To put one back, close the editor, move the file back to where it was, and reopen the project. There is one trash folder per editor session, and the editor never empties it; delete the folder yourself when you are sure.

## Autosave and crash recovery

While **Autosave Scenes** is on, the editor writes a copy of each scene that has unsaved changes to `<Project>/Intermediate/Autosave/` every few minutes. The scene file itself is not written and the tab keeps its unsaved mark, so autosave never commits a change you have not chosen to save.

The copies are removed when the scene is saved and when the project is closed normally. If the editor crashes or is killed, they stay. The next time the project is opened, a **Recover Scenes** prompt lists them with the time each was made:

- **Restore Selected** replaces each ticked scene file with its copy and reloads the scene. The file as it was is kept in `Intermediate/Trash/BeforeRecovery/`.
- **Discard Copies** deletes them.

Autosave waits while you are dragging, typing, playing the game, or have a popup open, and writes at the next quiet moment. On a very large scene the copy can take a noticeable moment; raise the interval or turn autosave off in Preferences > General if it gets in the way.

## Safe file writes

The editor writes a file to a temporary name beside the target and then swaps it in. A crash, a power cut or a full disk part-way through a save leaves the previous version of the file intact.

## Undo

Each scene tab keeps its own undo history while another tab is in front, so switching tabs and back does not lose it. The exception is a scene that contains linked scenes: those are rebuilt from their source when you return to the tab, and the history is cleared because it would point at nodes that no longer exist. Starting play clears it too.

The **Undo History** panel lists every step, oldest first, with the steps you have undone shown dimmed. Click a row to go back or forward to the state right after that step.

Editing a material's shader parameters is undoable and marks the material as unsaved.
