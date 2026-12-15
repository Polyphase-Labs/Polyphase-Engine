#pragma once

#if EDITOR

// A tutorial script: JSON that turns into a list of UiActions.
//
//   {
//     "name": "First Scene",
//     "record": true,                  render it to a video while it plays
//     "output": "C:/out/first.mp4",    optional; a dated file otherwise
//     "steps": [
//       { "type": "chapter", "title": "Opening a panel" },
//       { "type": "caption", "text": "Panels live under View." },
//       { "type": "menu", "path": "View/Panels/Timeline" },
//       { "type": "highlight", "target": "Timeline", "seconds": 2 },
//       { "type": "click", "target": "Create New" },
//       { "type": "type", "text": "My Game" },
//       { "type": "key", "key": "Enter" },
//       { "type": "wait", "seconds": 1 }
//     ]
//   }
//
// "actions" is accepted in place of "steps"; it is what POST /api/ui/actions
// sends, and this is the one parser behind both. Step types:
//
//   click, doubleClick, rightClick, move, waitFor   target (click: button, count)
//   drag                                            from, to, button
//   scroll                                          delta, target
//   type                                            text
//   key                                             key, ctrl, shift, alt, seconds (held)
//   wait                                            seconds
//   menu                                            path: "A/B/C" or ["A", "B", "C"]
//   caption                                         text, seconds, wait
//   highlight                                       target, seconds, wait
//   chapter                                         title
//   select                                          nodes: ["Name", ...] or node
//   openScene                                       name
//   play                                            action: start or stop
//   camera                                          position, rotation, lookAt, seconds
//
// A target is "Label", [x, y] in window pixels, or
// { label, window, index, partial, id }.

#include "UiAutomation.h"

#include <string>
#include <vector>

struct TutorialScript
{
    std::string mName;
    bool mRecord = false;
    std::string mOutput;
    float mHold = -1.0f;        // below zero: leave the hold time as it is
    double mWait = 15.0;        // /api/ui/actions: how long the request stays open
    std::vector<UiAction> mActions;
    uint32_t mStepCount = 0;    // steps as written; a menu step is several actions
};

bool ParseTutorialScript(const std::string& json, TutorialScript& out, std::string& outError);

#endif
