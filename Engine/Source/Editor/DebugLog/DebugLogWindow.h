#pragma once

#if EDITOR

#include "System/SystemTypes.h"
#include <string>
#include <deque>
#include <vector>
#include <set>
#include <mutex>

struct DebugLogEntry
{
    LogSeverity mSeverity;
    std::string mMessage;
    float mTimestamp; // seconds since engine start
    uint64_t mSeq = 0; // monotonic sequence number; 0 = unassigned
    // How many times in a row this exact message arrived. A message logged every
    // frame takes one row instead of pushing everything else out of the buffer.
    uint32_t mRepeat = 1;
};

class DebugLogWindow
{
public:
    void Draw();
    void DrawContent();
    void Clear();
    static void LogCallback(LogSeverity severity, const char* message);

    // Snapshot recent entries for external consumers (e.g. REST controller).
    // Returns entries with seq > sinceSeq, up to maxCount. outNextSeq receives
    // the latest sequence number produced so far (use it as the next sinceSeq).
    // Must be called from the main thread.
    void GetEntriesSnapshot(uint64_t sinceSeq,
                            uint32_t maxCount,
                            std::vector<DebugLogEntry>& outEntries,
                            uint64_t& outNextSeq);

    bool mShowDebug = true;
    bool mShowWarnings = true;
    bool mShowErrors = true;
    bool mAutoScroll = true;
    // One row per distinct message, with a count, wherever in the log the repeats are.
    bool mCollapse = false;
    // With a search typed in, show only the rows that match it.
    bool mSearchFilters = false;
    bool mClearOnPlay = false;
    // A short pop-up in the corner when an error is logged while the panel is out of sight.
    bool mErrorToasts = true;
    void DrawToast();

    // Errors logged since the panel was last on screen. Drives the menu bar badge.
    uint32_t GetUnseenErrorCount() const { return mUnseenErrors; }
    void OnPlayStarted();
    // Takes in what was logged since the last frame. Called every frame, so the
    // counts are right even while the panel is behind another tab.
    void Update() { DrainPendingEntries(); }

private:
    std::deque<DebugLogEntry> mEntries;
    std::deque<DebugLogEntry> mPendingEntries;
    std::mutex mBufferMutex;
    uint64_t mNextSeq = 0; // last assigned seq; guarded by mBufferMutex
    static const size_t kMaxEntries = 2048;

    char mSearchBuffer[256] = {};
    bool mSearchActive = false;
    std::vector<int> mSearchMatches;
    int mCurrentMatchIndex = -1;
    bool mNeedScrollToMatch = false;

    // By sequence number, so the selection stays on the same messages when old
    // entries fall off the front of the buffer.
    std::set<uint64_t> mSelectedEntries;
    int mLastClickedRow = -1;

    uint32_t mUnseenErrors = 0;
    uint32_t mLastDrawnFrame = 0;
    std::string mToastText;
    double mToastUntil = 0.0;
    uint32_t mErrorCount = 0;
    uint32_t mWarningCount = 0;

    void DrainPendingEntries();
    void CopyAllToClipboard();
    void CopySelectedToClipboard();
    void SaveToFile();
    void UpdateSearchMatches();
    void GoToNextMatch();
    void GoToPrevMatch();
};

DebugLogWindow* GetDebugLogWindow();

#endif
