# Linked Scene Overrides

How a scene instance records what it changes relative to the scene it links to, how those changes find their node again, and the editor code that shows and settles them. The user-facing guide is [Linked Scenes](../Info/LinkedScenes.md).

## Terms

| Term | Meaning in code |
| --- | --- |
| Linked scene, source | The `Scene` asset in `Node::mScene` of the instance root |
| Instance root | A node with `mScene` set and a parent: `Node::IsSceneLinked()` |
| Linked child | A node below an instance root: `Node::IsSceneLinkedChild()`, `Node::GetSubRoot()` gives its instance root |
| Override | One `SubSceneOverride`: a target node plus the properties that differ from the source |

## Storage

A scene stores one `SceneNodeDef` per node. The def of an instance root carries the list of overrides for everything inside that instance.

```cpp
struct SubSceneOverride
{
    uint64_t mNodeKey = 0;            // target node, see below. 0 in files older than version 44
    std::string mPath;                // target node as a name path, the fallback
    std::vector<Property> mProperties;
    bool mOverrideColors = false;
    bool mBakedLighting = false;
    std::vector<uint32_t> mInstanceColors;
};
```

`mNodeKey` is written and read behind `ASSET_VERSION_SUB_SCENE_OVERRIDE_KEY` (44) in `Scene.cpp`. A file older than that loads with `mNodeKey == 0` and is matched by `mPath` alone, which is the behaviour it always had.

## Finding the target node

Both functions live in `Utilities.h`.

```cpp
uint64_t GetSubSceneNodeKey(Node* sceneRoot, Node* node);
Node*    FindSubSceneNode(Node* sceneRoot, uint64_t key, const std::string& path);
```

- **The key** is the node's persistent id (`Node::GetPersistentUuid()`). Children of an instance keep the ids they have in the source scene, which is what makes the match possible.
- **Nested instances:** two instances of the same inner scene contain nodes with identical ids. For every instance root between `sceneRoot` and the node, that root's id is folded into the key, so each copy gets a different key and the same node in a fresh instance of the outer scene gets the same one.
- **Lookup order:** `FindSubSceneNode` searches by key first, then falls back to `ResolveNodePath(sceneRoot, path)`. The key wins so that a rename on either side does not break the match; the path is there for old files and for nodes without an id.
- **Instance roots need their own id.** An instance placed in the editor is given a fresh persistent id (`ActionManager`, `Node::Clone`), and `Scene::Instantiate` gives duplicate instance-root ids a deterministic unique one. Without this, two instances of one scene would be indistinguishable to an outer scene.

## Gathering and applying

```cpp
void GatherSubSceneOverrides(Node* node, Node* sceneRoot, std::vector<SubSceneOverride>& overs,
                             Node* defaultSceneRoot = nullptr);
void ApplySubSceneOverride(Node* sceneRoot, const SubSceneOverride& over);
```

- **Gather** runs when a scene is captured for saving. It instantiates the source once as a default tree, finds each instance node's counterpart in it with `FindSubSceneNode`, and records the properties that differ. A node with no counterpart is one the instance added itself and is not an override.
- **Apply** runs inside `Scene::Instantiate`, in the editor and in a packaged game. It finds the target and writes each property.
- **A target that can't be found** is logged. In the editor it is also added to `GetUnresolvedSubSceneOverrides()`, which Scene Check reads. Each entry is `instance<TAB>path of the node to look at<TAB>message`; the message is built by `DescribeLostSubSceneOverride` in `Utilities.cpp`, which walks the path to name the missing part and offers a rename hint when exactly one sibling shares its leading characters. The list is cleared when the scene is saved.

## Editor code

`Engine/Source/Editor/SceneTools/SubSceneOverrides.h` (editor only):

```cpp
namespace SubSceneOverrides
{
    Node* GetInstanceRoot(Node* node);
    const std::vector<Entry>& GetOverrides(Node* instanceRoot);   // cached for half a second
    bool NodeHasOverrides(Node* node);

    void RevertAll(Node* instanceRoot);                           // one undo step
    bool ApplyToSource(Node* instanceRoot, const std::vector<Entry>& entries);
    bool ApplyPropertyToSource(Node* node, const std::string& propName);

    void DrawRowDecoration(Node* node);       // blue dot in the scene tree
    void DrawNodeContextItems(Node* node);    // "Apply Overrides to Prefab"
    void DrawInspectorSection(Node* node);    // "Linked Scene" section in Properties
    void Invalidate();
}
```

Related pieces elsewhere:

| Where | What |
| --- | --- |
| `EditorState::GetSubSceneDefaultTree(scene)` | Cached default instance of a source scene, used to decide whether a property is overridden |
| `EditorState::IsPropertyOverridden` | Per-property test behind the blue labels. Returns false for Name, Position and Rotation on an instance root |
| `EditorState::RevertPropertyToSource` | Revert for one property |
| `ActionManager::EXE_ResetScene` | Revert All, with per-property undo data |
| `ActionManager::EXE_AttachNode` | Refuses to add a node under an instance |
| `EditorImgui.cpp`, `DrawPropertyLabelMenu` | Revert to Source and Apply to Prefab on a property label |

## Rules to keep when changing this code

- **Invalidate the caches when a source scene changes.** The default-tree cache and the override cache must both be dropped when a scene is opened for editing and when one is saved. A stale default tree makes unchanged values look like overrides.
- **Apply to Prefab refuses while the source is open in a tab.** It rewrites the source asset on disk; an open tab would hold an older copy and overwrite it on its next save.
- **Apply to Prefab skips node-reference properties.** A reference recorded inside an instance is a path relative to that instance and is not meaningful in the source.
- **Never match by name when a key is present and resolves.** The path is the fallback only.
- **Adding a field to `SubSceneOverride`** means a new asset version and a version gate on both the read and the write in `Scene.cpp`.
