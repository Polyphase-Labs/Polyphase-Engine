#pragma once

#if EDITOR

// Writes tutorial script steps by watching you use the editor.
//
// While it is recording, each real click, drag, typed text and key press on
// the editor's UI is turned into the step that would replay it: a click on a
// labelled widget becomes a click on that label, a walk through the menu bar
// becomes one menu step, a click on the viewport becomes a point. The result
// is the "steps" array of a TutorialScript, ready to edit by hand, add
// captions to and run.
//
// Inspecting is the same lookup without the recording: the widget under the
// pointer is outlined and named, to see what a script should call it.

#include <cstdint>
#include <string>
#include <vector>

struct UiItem;

class TutorialAuthor
{
public:

    static TutorialAuthor* Get();

    void SetRecording(bool recording);
    bool IsRecording() const { return mRecording; }

    void SetInspecting(bool inspecting) { mInspecting = inspecting; }
    bool IsInspecting() const { return mInspecting; }

    // Right after ImGui::NewFrame, before any panel draws.
    void CaptureTyping();

    // Inside the ImGui frame, after every panel has drawn.
    void Update();

    // Each step as one line of JSON.
    const std::vector<std::string>& GetSteps() const { return mSteps; }
    void Clear();
    void RemoveLast();

    // The steps wrapped as a whole script.
    std::string BuildScript(const std::string& name) const;
    bool SaveScript(const std::string& path, const std::string& name) const;

    // Clicks in a window whose name contains this are left out, so the panel
    // that starts and stops the recording doesn't record itself.
    void SetIgnoredWindow(const std::string& name) { mIgnoredWindow = name; }

private:

    const UiItem* FindHovered() const;
    std::string TargetJson(const UiItem* item, float x, float y) const;
    bool BuildMenuPath(const UiItem& leaf, std::vector<std::string>& outPath) const;
    void AddStep(const std::string& step);
    void FlushText();

    bool mRecording = false;
    bool mInspecting = false;
    std::vector<std::string> mSteps;
    std::string mIgnoredWindow;

    // A press waits for its release to learn whether it was a click or a drag.
    bool mPressActive = false;
    int32_t mPressButton = 0;
    float mPressX = 0.0f;
    float mPressY = 0.0f;
    std::string mPressTarget;
    std::string mPressStep;         // what it is if it turns out to be a click
    bool mPressIgnored = false;

    std::string mPendingText;       // typed characters not yet made a step
    int32_t mLastClickStep = -1;    // for turning a second click into doubleClick
};

#endif
