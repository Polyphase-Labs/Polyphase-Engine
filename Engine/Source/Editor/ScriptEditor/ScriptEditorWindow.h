#pragma once

#if EDITOR

#include <string>
#include <vector>

class ScriptEditorWindow
{
public:
    void Init();
    void Shutdown();
    void DrawContent();

    void OpenFile(const std::string& filePath);

    // The file and 1-based line the cursor is on. False when no file is open.
    bool GetCursorLocation(std::string& outFile, int32_t& outLine);
    // Opens the file if needed and puts the cursor at the start of the line.
    void GoToLine(const std::string& filePath, int32_t line);

    // The editor font atlas was rebuilt: Zep's cached ImFont pointers are stale.
    // sizeRatio = new text scale / old text scale.
    void OnEditorFontsRebuilt(float sizeRatio);
    bool HasUnsavedChanges() const;
    // Display names of the files with unsaved edits, untitled ones included.
    std::vector<std::string> GetUnsavedFiles() const;
    // Saves every edited file that has a path. Returns how many untitled ones
    // were left, since those need Save As.
    int32_t SaveAllUnsaved(int32_t* outSaved = nullptr);

    // Toolbar actions
    void DoNew();
    void DoOpen();
    void DoSave();
    void DoSaveAs();
    void DoCloseCurrentBuffer();

private:
    void* mEditor = nullptr; // Zep::ZepEditor_ImGui* (opaque, created on first OpenFile)
    bool mInitialized = false;

    void EnsureEditor();

    // Recent files
    std::vector<std::string> mRecentFiles;
    static const size_t kMaxRecentFiles = 10;
    void AddRecentFile(const std::string& filePath);
    void LoadRecentFiles();
    void SaveRecentFiles();
    std::string GetRecentFilesPath() const;
};

ScriptEditorWindow* GetScriptEditorWindow();

#endif
