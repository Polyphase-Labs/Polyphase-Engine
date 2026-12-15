#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "Maths.h"

class Node;

// Editor-only annotations on nodes: a row colour, a header band and a note.
//
// They are kept in <Project>/EditorData/SceneMarks.json, keyed by scene and node id,
// so scenes are never modified and nothing is packaged into a build.
struct NodeMark
{
    // Zero and an empty path mean the note belongs to the scene as a whole.
    uint64_t mNodeUuid = 0;
    std::string mNodePath;
    std::string mLabel;

    bool mHasColor = false;
    glm::vec3 mColor = { 1.0f, 1.0f, 1.0f };
    bool mHeader = false;

    std::string mNote;
    bool mDone = false;

    bool IsEmpty() const { return !mHasColor && !mHeader && mNote.empty(); }
};

struct SceneMarks
{
    uint64_t mSceneUuid = 0;
    std::string mSceneName;
    std::vector<NodeMark> mMarks;
};

class NodeMarks
{
public:
    static NodeMarks* Get();

    // Tint, header band and note marker for a scene-tree row. Call right after the row's item.
    void DrawRowDecoration(Node* node);
    void DrawNodeContextItems(Node* node);
    void DrawWindows();
    void DrawNotesPanel();

    bool mNotesVisible = false;

private:
    void EnsureLoaded();
    void Load();
    void Save();

    SceneMarks* CurrentScene(bool create);
    NodeMark* Find(Node* node);
    NodeMark* GetOrCreate(Node* node);
    void Prune();
    void RebuildLookup();

    std::vector<SceneMarks> mScenes;
    std::string mLoadedProject;
    bool mLoaded = false;
    bool mDirty = false;

    // Marks of the open scene by node id, rebuilt when the scene or the data changes.
    std::unordered_map<uint64_t, int32_t> mLookup;
    uint64_t mLookupScene = 0;
    bool mLookupDirty = true;

    // The note being edited.
    bool mEditorOpen = false;
    bool mEditorFocus = false;
    uint64_t mEditSceneUuid = 0;
    uint64_t mEditNodeUuid = 0;
    std::string mEditNodePath;
    int32_t mEditMarkIndex = -1;
    char mEditBuffer[1024] = {};
    bool mEditDone = false;

    bool mOnlyOpen = true;
    bool mOnlyThisScene = false;
};

#endif
