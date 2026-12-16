#pragma once

#if EDITOR

#include <functional>
#include <string>
#include <vector>

// A search box over editor commands, assets and the nodes of the open scene.
// Typing narrows the list with a fuzzy match; a leading '>' keeps only commands,
// '#' only assets and '@' only nodes.
class CommandPalette
{
public:
    void Open();
    void Close();
    bool IsOpen() const { return mOpen; }
    void Draw();

    // A command that is always offered. Registered once, at startup.
    void AddCommand(const std::string& label, const std::string& category,
                    std::function<void()> run, const std::string& shortcut = "");

    // A command for this opening only, added from the provider below.
    void AddTransient(const std::string& label, const std::string& category, std::function<void()> run);
    // Called each time the palette opens, to add commands whose list changes at run time.
    void SetProvider(std::function<void(CommandPalette*)> provider) { mProvider = provider; }

private:
    enum class EntryKind { Command, Asset, Node };

    struct Entry
    {
        EntryKind mKind = EntryKind::Command;
        std::string mLabel;
        std::string mLower;
        std::string mCategory;
        std::string mDetail;
        std::function<void()> mRun;
        bool mRecent = false;
    };

    void Gather();
    void Refilter();
    void Remember(const Entry& entry);
    void LoadRecent();
    void SaveRecent();
    static std::string KeyOf(const Entry& entry);

    std::vector<Entry> mCommands;
    std::function<void(CommandPalette*)> mProvider;
    std::vector<Entry> mEntries;
    std::vector<int32_t> mResults;

    // Most recent first. Shown at the top when nothing has been typed.
    std::vector<std::string> mRecent;
    bool mRecentLoaded = false;

    char mQuery[128] = {};
    std::string mLastQuery;
    int32_t mSelected = 0;
    bool mOpen = false;
    bool mJustOpened = false;
    bool mScrollToSelected = false;
};

CommandPalette* GetCommandPalette();

#endif
