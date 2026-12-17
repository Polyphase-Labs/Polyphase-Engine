#pragma once

#if EDITOR

// Crash recovery for open scenes.
//
// Every few minutes a copy of each scene tab with unsaved changes is written to
// <Project>/Intermediate/Autosave/. The scene asset itself is not touched and stays
// marked unsaved. The copies are removed when the scene is saved and when the
// project is closed normally, so one found on opening a project means the editor
// did not exit cleanly, and the user is offered the copy.
namespace Autosave
{
    void Update();
    void DrawWindows();

    // Looks for copies left behind by a crash. Call once a project has finished opening.
    void OnProjectOpened();
    // A normal close or quit: the copies are no longer wanted.
    void OnProjectClosing();

    bool& Enabled();
    int& IntervalMinutes();
}

#endif
