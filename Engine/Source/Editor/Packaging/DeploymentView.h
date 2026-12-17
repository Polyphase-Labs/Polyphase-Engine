#pragma once

#if EDITOR

#include <cstdint>
#include <string>
#include <vector>

#include "EngineTypes.h"

struct BuildProfile;

// "What do I copy, and where?" for one build profile.
//
// Shows the packaged folder as a tree with every entry marked as something to
// copy to the device, something already inside the executable, or something the
// device does not need. Before the first build it shows the layout the build
// will produce. It can also copy just the needed files to a folder or SD card.
class DeploymentView
{
public:
    enum class Role : uint8_t
    {
        Copy,
        InExecutable,
        NotNeeded,
        Mixed,
    };

    struct Entry
    {
        std::string mName;
        std::string mRelPath;
        std::string mNote;
        bool mDir = false;
        Role mRole = Role::Copy;
        uint64_t mSize = 0;
        uint32_t mFileCount = 0;
        std::vector<Entry> mChildren;
    };

    void Open(const BuildProfile& profile);
    void Draw();
    bool IsOpen() const { return mOpen; }

private:
    void Refresh();
    void BuildFromDisk();
    void BuildExpected();
    void Classify(Entry& entry) const;
    void DrawEntry(const Entry& entry, int depth);
    void DrawDeviceNotes();
    void CopyToFolder(const std::string& destination);

    bool mOpen = false;
    bool mFromDisk = false;
    bool mShowUnneeded = true;
    bool mHomebrewLayout = true;

    std::string mProfileName;
    std::string mTargetId;
    std::string mTargetName;
    Platform mPlatform = Platform::Windows;
    bool mEmbedded = false;
    bool mStatic = false;
    bool mPak = false;
    bool mAddonTarget = false;
    bool mUsesShaderFiles = false;

    std::string mOutputDir;
    std::string mProjectName;
    std::string mExtension;
    std::string mStatus;

    Entry mRoot;
    uint64_t mCopyBytes = 0;
    uint32_t mCopyFiles = 0;
    uint64_t mTotalBytes = 0;
};

DeploymentView* GetDeploymentView();

#endif
