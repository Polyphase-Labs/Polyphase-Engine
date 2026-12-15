#pragma once

#if EDITOR

#include <string>

// The Recorder panel (Tools > Recorder): start and stop a recording of the
// editor window, see where the last one went, and run a tutorial script.
class TutorialRecorderPanel
{
public:

    void DrawContent();

private:

    std::string mScriptError;   // a script that wouldn't load or start
};

TutorialRecorderPanel* GetTutorialRecorderPanel();

#endif
