# Linked Scenes

A scene can be placed inside another scene. The placed copy is an **instance**, and it stays linked to the scene it came from: change that scene and every instance changes with it. This is how you build a lamp, an enemy or a whole room once and use it in many places.

This page covers placing instances, changing one without breaking its link, and sending a change back to the scene it came from.

## Placing an instance

Drag a scene from the asset browser into the scene tree or the viewport. The instance appears as one node with the linked scene's contents under it. Its children are drawn in a different colour in the scene tree to show they belong to the linked scene.

For a scene that is meant to be placed inside others, tick **Prefab (root node only)** in the New Scene dialog. It starts with a single root node and no camera, sky, light or canvas, so its instances do not each bring their own.

## Changing an instance

Select the instance, or any node inside it, and edit it in Properties as usual. A value that differs from the linked scene is an **override**. Overrides belong to the instance, are saved with the scene that contains it, and are used both in the editor and when the game runs.

Where overrides show up:

| Place | What you see |
| --- | --- |
| Scene tree | A blue dot on every node that has overrides. The dot on the instance counts everything inside it. |
| Properties, each property | A blue label, checkboxes included. |
| Properties, top | A **Linked Scene** section listing every override in the instance. Click an entry to select its node. |

The instance's own name, position and rotation are not counted as overrides. Every instance has its own, so they are placement, not changes.

Overrides are remembered by the node's id, not its name. Renaming a node inside an instance, or renaming it in the linked scene, keeps its overrides.

### What can't be changed in an instance

Nodes can't be added under an instance. Dropping or creating one there shows a message and does nothing. To change what an instance contains, either:

- open the linked scene and change it there, or
- right-click the instance and choose **Unlink Scene**, which turns it into ordinary nodes that no longer follow the linked scene.

## Putting a value back

**Revert to Source** puts the linked scene's value back.

- Right-click an overridden property's label and choose **Revert to Source** for one property.
- Press **Revert** beside an entry in the Linked Scene section.
- Press **Revert All** in that section, or choose **Revert All Overrides** on the instance's right-click menu, to clear every override in the instance. This is one undo step, and it leaves the instance's name, position and rotation alone.

Reverting can be undone.

## Sending a change to the linked scene

**Apply to Prefab** writes the instance's value into the linked scene and saves that scene, so every instance gets it.

- Right-click an overridden property's label and choose **Apply to Prefab** for one property.
- Press **Apply** beside an entry in the Linked Scene section, or **Apply All to Prefab** for everything.
- **Apply Overrides to Prefab** on the instance's right-click menu does the same as Apply All.

Things to know before you press it:

- It saves the linked scene's file and **can't be undone**.
- Other instances in the open scene that still held the old value are updated. An instance that had its own override for that property keeps it.
- If the linked scene is open in another tab, close that tab first. The editor refuses otherwise, so that tab's unsaved work is not overwritten.
- A property that points at another node is not applied.

## When the linked scene loses a node

If a node is deleted from the linked scene, overrides that were saved for it have nowhere to go. The same happens to overrides saved by an older editor when the node was renamed, because those were stored by name.

The editor does not drop them silently. **Scene Check** lists each one as a problem, for example:

> Inst3: changes saved for "PartA/PartB" are not applied. SC_Pre has no "PartB" under "PartA". It looks renamed to "PartB2": name it "PartB" again in SC_Pre to get them back. Saving this scene discards them.

Reading the message:

- The first name is the instance, and the quoted path is the node the changes were saved for.
- The second sentence names the part of the path that is missing and where it was expected.
- The rename hint appears only when exactly one sibling has a matching name. It is a guess from the names, so check it.
- Click the row to select the node to look at: the renamed node when there is a hint, otherwise the parent the node used to sit under.

To keep the overrides, give the node its old name back in the linked scene and reopen the scene that contains the instance **before** saving it. To accept the loss, save the scene; the dead overrides are removed.

Once a scene has been saved by this version of the editor, its overrides are stored by id and a later rename no longer causes this.

## Compatibility

| | |
| --- | --- |
| Scenes saved by older editors | Load as before. Their overrides are matched by name until the scene is saved again. |
| Scenes saved by this editor | Use scene format version 44 and do not open in older editor builds. |
| Packaged games | Overrides are applied when a scene is instantiated at run time, by id first and by name as the fallback. |

## See also

- [Workflow Tools](WorkflowTools.md) for Scene Check, Scene Changes and Find in Scene.
- [Linked Scene Overrides](../Development/LinkedSceneOverrides.md) for how overrides are stored and matched.
