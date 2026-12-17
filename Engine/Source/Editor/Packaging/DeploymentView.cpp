#if EDITOR

#include "Packaging/DeploymentView.h"
#include "Packaging/BuildProfile.h"
#include "Packaging/BuildTargetRegistry.h"

#include "ActionManager.h"
#include "AssetInsight/AssetDatabase.h"
#include "AssetManager.h"
#include "EditorUIHookManager.h"
#include "EditorWidgets.h"
#include "Engine.h"
#include "Log.h"
#include "System/System.h"

#include "imgui.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cstdarg>

namespace fs = std::filesystem;

static DeploymentView sDeploymentView;

DeploymentView* GetDeploymentView()
{
    return &sDeploymentView;
}

static const ImVec4 kCopyColor(0.45f, 0.85f, 0.50f, 1.0f);
static const ImVec4 kBuiltInColor(0.55f, 0.72f, 1.0f, 1.0f);

static std::string ToLower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)tolower(c); });
    return text;
}

static bool EndsWith(const std::string& text, const char* suffix)
{
    const size_t length = strlen(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

static bool StartsWith(const std::string& text, const std::string& prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

void DeploymentView::Open(const BuildProfile& profile)
{
    mProfileName = profile.mName;
    mTargetId = profile.mTargetId;
    mPlatform = profile.mTargetPlatform;

    // A disc-content target always ships a pak, whatever the checkboxes say.
    const auto discOption = profile.mTargetOptions.find(POLYPHASE_OPT_DISC_CONTENT);
    const bool discContent = (discOption != profile.mTargetOptions.end() && discOption->second == "1");
    mEmbedded = discContent ? false : profile.mEmbedded;
    mStatic = discContent || profile.mStaticContent;
    mPak = discContent || (profile.mStaticContent && profile.mContentPak);

    mTargetName = GetPlatformString(mPlatform);
    mAddonTarget = false;
    if (!mTargetId.empty() && EditorUIHookManager::Get() != nullptr)
    {
        const RegisteredBuildTarget* target = EditorUIHookManager::Get()->GetBuildTargets().Find(mTargetId.c_str());
        if (target != nullptr)
        {
            mAddonTarget = !target->mIsBuiltIn;
            if (!target->mDisplayName.empty())
                mTargetName = target->mDisplayName;
        }
    }

    mUsesShaderFiles = PlatformUsesShaderFiles(mPlatform) && !mAddonTarget;
    mProjectName = GetEngineState()->mProjectName;
    mExtension = GetPlatformOutputExtension(mPlatform);
    mOutputDir = ActionManager::Get()->GetPackagedDir(mTargetId, mPlatform);
    mStatus.clear();
    mOpen = true;

    Refresh();
}

void DeploymentView::Classify(Entry& entry) const
{
    const std::string& path = entry.mRelPath;
    const std::string lower = ToLower(path);
    const bool topLevel = path.find('/') == std::string::npos;
    const bool romfs = (mPlatform == Platform::N3DS && mEmbedded && !mAddonTarget);

    entry.mRole = Role::Copy;
    entry.mNote.clear();

    if (topLevel && lower == ToLower(mProjectName + mExtension))
    {
        entry.mNote = "the game";
        return;
    }

    if (topLevel && (EndsWith(lower, ".log") || lower == "build_log.txt"))
    {
        entry.mRole = Role::NotNeeded;
        entry.mNote = "a log file";
        return;
    }

    if (StartsWith(lower, ToLower(mProjectName) + "/saves/"))
    {
        entry.mRole = Role::NotNeeded;
        entry.mNote = "save data written by a test run";
        return;
    }

    // An addon target lays its package out its own way: assume it all ships.
    if (mAddonTarget)
    {
        return;
    }

    if (mPlatform == Platform::Android)
    {
        if (!(topLevel && EndsWith(lower, ".apk")))
        {
            entry.mRole = Role::NotNeeded;
            entry.mNote = "already inside the APK";
        }
        return;
    }

    if (mPlatform == Platform::N3DS && topLevel && (EndsWith(lower, ".3dsx") || EndsWith(lower, ".cia")))
    {
        entry.mNote = EndsWith(lower, ".cia") ? "installable title, instead of the .3dsx" : "the game";
        return;
    }

    if (topLevel && lower == "content.pak")
    {
        entry.mNote = "all assets and scripts";
        return;
    }

    if (StartsWith(lower, "engine/shaders/"))
    {
        if (mUsesShaderFiles)
        {
            entry.mNote = "shaders are loaded from disk on this platform";
        }
        else
        {
            entry.mRole = Role::NotNeeded;
            entry.mNote = "this platform has no shader files";
        }
        return;
    }

    if (romfs)
    {
        entry.mRole = Role::InExecutable;
        entry.mNote = "inside the .3dsx (romfs)";
        return;
    }

    if (!mEmbedded)
    {
        return;
    }

    const bool config = EndsWith(lower, "config.ini") || EndsWith(lower, ".octp") || EndsWith(lower, "assetregistry.txt");
    if (EndsWith(lower, ".oct") || EndsWith(lower, ".lua") || config)
    {
        entry.mRole = Role::InExecutable;
        return;
    }

    // A raw file (.png, .json, .mp4) is only built in when it is marked Embed.
    const std::string projectPrefix = ToLower(mProjectName) + "/assets/";
    std::string sourcePath;
    if (StartsWith(lower, projectPrefix))
        sourcePath = GetEngineState()->mProjectDirectory + path.substr(mProjectName.size() + 1);
    else if (StartsWith(lower, "engine/assets/"))
        sourcePath = SYS_GetPolyphasePath() + path;

    if (!sourcePath.empty())
    {
        if (AssetManager::LoadAssetMeta(sourcePath).mEmbed)
        {
            entry.mRole = Role::InExecutable;
            entry.mNote = "marked Embed";
        }
        else
        {
            entry.mNote = "raw file, opened from disk when the game runs";
        }
    }
}

static void SortEntries(std::vector<DeploymentView::Entry>& entries)
{
    std::sort(entries.begin(), entries.end(), [](const DeploymentView::Entry& a, const DeploymentView::Entry& b)
    {
        if (a.mDir != b.mDir)
            return a.mDir;
        return a.mName < b.mName;
    });
}

// A folder takes the role its contents share, or Mixed.
static void SummarizeFolder(DeploymentView::Entry& entry)
{
    if (!entry.mDir || entry.mChildren.empty())
        return;

    entry.mSize = 0;
    entry.mFileCount = 0;
    bool first = true;

    for (DeploymentView::Entry& child : entry.mChildren)
    {
        SummarizeFolder(child);
        entry.mSize += child.mSize;
        entry.mFileCount += child.mDir ? child.mFileCount : 1;

        if (first)
        {
            entry.mRole = child.mRole;
            entry.mNote = child.mNote;
            first = false;
        }
        else if (entry.mRole != child.mRole)
        {
            entry.mRole = DeploymentView::Role::Mixed;
        }

        if (entry.mNote != child.mNote)
            entry.mNote.clear();
    }

    SortEntries(entry.mChildren);
}

static void SumCopied(const DeploymentView::Entry& entry, uint64_t& bytes, uint32_t& files)
{
    if (!entry.mDir)
    {
        if (entry.mRole == DeploymentView::Role::Copy)
        {
            bytes += entry.mSize;
            ++files;
        }
        return;
    }

    for (const DeploymentView::Entry& child : entry.mChildren)
        SumCopied(child, bytes, files);
}

void DeploymentView::BuildFromDisk()
{
    std::error_code ec;
    const fs::path rootPath(mOutputDir);

    std::function<void(const fs::path&, Entry&)> scan = [&](const fs::path& dir, Entry& parent)
    {
        for (const fs::directory_entry& item : fs::directory_iterator(dir, ec))
        {
            Entry entry;
            entry.mName = item.path().filename().string();
            entry.mRelPath = fs::relative(item.path(), rootPath, ec).generic_string();
            entry.mDir = item.is_directory(ec);

            if (entry.mDir)
            {
                // A macOS app bundle is one thing to copy, not a tree to pick through.
                if (mPlatform == Platform::Mac && EndsWith(ToLower(entry.mName), ".app"))
                {
                    for (const fs::directory_entry& inner : fs::recursive_directory_iterator(item.path(), ec))
                    {
                        if (inner.is_regular_file(ec))
                        {
                            entry.mSize += inner.file_size(ec);
                            ++entry.mFileCount;
                        }
                    }
                    entry.mRole = Role::Copy;
                    entry.mNote = "the game";
                }
                else
                {
                    scan(item.path(), entry);
                }
            }
            else
            {
                entry.mSize = item.file_size(ec);
                Classify(entry);
            }

            parent.mChildren.push_back(std::move(entry));
        }
    };

    scan(rootPath, mRoot);

    // Once the .app exists, the loose files beside it are what it was built from.
    if (mPlatform == Platform::Mac && !mAddonTarget)
    {
        bool hasBundle = false;
        for (const Entry& child : mRoot.mChildren)
            hasBundle = hasBundle || (child.mDir && child.mChildren.empty() && child.mNote == "the game");

        if (hasBundle)
        {
            std::function<void(Entry&)> demote = [&](Entry& entry)
            {
                if (entry.mDir && !entry.mChildren.empty())
                {
                    for (Entry& child : entry.mChildren)
                        demote(child);
                }
                else if (!(entry.mDir && entry.mNote == "the game"))
                {
                    entry.mRole = Role::NotNeeded;
                    entry.mNote = "already inside the .app";
                }
            };
            for (Entry& child : mRoot.mChildren)
                demote(child);
        }
    }
}

void DeploymentView::BuildExpected()
{
    auto add = [&](Entry& parent, const std::string& relPath, bool dir) -> Entry&
    {
        Entry entry;
        entry.mRelPath = relPath;
        entry.mName = relPath.substr(relPath.find_last_of('/') == std::string::npos ? 0 : relPath.find_last_of('/') + 1);
        entry.mDir = dir;
        parent.mChildren.push_back(entry);
        return parent.mChildren.back();
    };

    // A folder in the expected layout stands for its typical contents.
    auto addFolder = [&](Entry& parent, const std::string& relPath, const std::string& typicalFile)
    {
        Entry& folder = add(parent, relPath, true);
        Entry probe;
        probe.mRelPath = relPath + "/" + typicalFile;
        Classify(probe);
        folder.mRole = probe.mRole;
        folder.mNote = probe.mNote;
    };

    auto addFile = [&](Entry& parent, const std::string& relPath)
    {
        Entry& file = add(parent, relPath, false);
        Classify(file);
    };

    const std::string& name = mProjectName;
    addFile(mRoot, name + mExtension);

    if (mAddonTarget || mPlatform == Platform::Android)
        return;

    if (mPak)
    {
        addFile(mRoot, "Content.pak");
    }
    else
    {
        Entry& engine = add(mRoot, "Engine", true);
        addFolder(engine, "Engine/Assets", "x.oct");
        if (!mEmbedded)
            addFolder(engine, "Engine/Scripts", "x.lua");
        if (mUsesShaderFiles)
            addFolder(engine, "Engine/Shaders", "GLSL/bin/x.spv");

        Entry& project = add(mRoot, name, true);
        addFolder(project, name + "/Assets", "x.oct");
        if (!mEmbedded)
            addFolder(project, name + "/Scripts", "x.lua");
        addFile(project, name + "/AssetRegistry.txt");
        addFile(project, name + "/Config.ini");
        addFile(project, name + "/" + name + ".octp");
    }

    if (mPak && mUsesShaderFiles)
    {
        Entry& engine = add(mRoot, "Engine", true);
        addFolder(engine, "Engine/Shaders", "GLSL/bin/x.spv");
    }

    addFile(mRoot, "Config.ini");
    addFile(mRoot, name + ".octp");
}

void DeploymentView::Refresh()
{
    mRoot = Entry();
    mRoot.mDir = true;

    std::error_code ec;
    mFromDisk = fs::is_directory(mOutputDir, ec) && !fs::is_empty(mOutputDir, ec);

    if (mFromDisk)
        BuildFromDisk();
    else
        BuildExpected();

    for (Entry& child : mRoot.mChildren)
        SummarizeFolder(child);
    SortEntries(mRoot.mChildren);

    mCopyBytes = 0;
    mCopyFiles = 0;
    mTotalBytes = 0;
    for (const Entry& child : mRoot.mChildren)
    {
        SumCopied(child, mCopyBytes, mCopyFiles);
        mTotalBytes += child.mSize;
    }
}

static const char* RoleText(DeploymentView::Role role)
{
    switch (role)
    {
    case DeploymentView::Role::Copy: return "Copy to the device";
    case DeploymentView::Role::InExecutable: return "Inside the executable";
    case DeploymentView::Role::NotNeeded: return "Not needed";
    default: return "Some of it";
    }
}

static ImVec4 RoleColor(DeploymentView::Role role)
{
    switch (role)
    {
    case DeploymentView::Role::Copy: return kCopyColor;
    case DeploymentView::Role::InExecutable: return kBuiltInColor;
    case DeploymentView::Role::NotNeeded: return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    default: return ImGui::GetStyleColorVec4(ImGuiCol_Text);
    }
}

void DeploymentView::DrawEntry(const Entry& entry, int depth)
{
    if (!mShowUnneeded && entry.mRole != Role::Copy && entry.mRole != Role::Mixed)
        return;

    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(entry.mRelPath.c_str());

    bool open = false;
    const bool hasChildren = entry.mDir && !entry.mChildren.empty();

    if (hasChildren)
    {
        // The first two levels start open: that is where the layout is decided.
        ImGui::SetNextItemOpen(depth < 1, ImGuiCond_Once);
        open = ImGui::TreeNodeEx("##node", ImGuiTreeNodeFlags_SpanAvailWidth, "%s/", entry.mName.c_str());
    }
    else
    {
        ImGui::TreeNodeEx("##leaf", ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
            entry.mDir ? "%s/" : "%s", entry.mName.c_str());
    }

    ImGui::TableNextColumn();
    ImGui::PushStyleColor(ImGuiCol_Text, RoleColor(entry.mRole));
    ImGui::TextUnformatted(RoleText(entry.mRole));
    ImGui::PopStyleColor();
    if (!entry.mNote.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", entry.mNote.c_str());
    }

    ImGui::TableNextColumn();
    if (mFromDisk)
    {
        if (entry.mDir)
            ImGui::TextDisabled("%s, %u files", FormatByteSize(entry.mSize).c_str(), entry.mFileCount);
        else
            ImGui::TextDisabled("%s", FormatByteSize(entry.mSize).c_str());
    }

    if (open)
    {
        // A folder of thousands of cooked assets says nothing more past the first screenful.
        const size_t kMaxShown = 300;
        const size_t shown = std::min(entry.mChildren.size(), kMaxShown);
        for (size_t i = 0; i < shown; ++i)
            DrawEntry(entry.mChildren[i], depth + 1);

        if (entry.mChildren.size() > shown)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TreeNodeEx("##more", ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen,
                "... and %d more", (int)(entry.mChildren.size() - shown));
        }
        ImGui::TreePop();
    }

    ImGui::PopID();
}

void DeploymentView::DrawDeviceNotes()
{
    const char* name = mProjectName.c_str();
    const bool loose = !mEmbedded;

    auto line = [](const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        char buffer[512];
        vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", buffer);
    };

    if (mAddonTarget)
    {
        line("%s is provided by an addon, which lays the package out its own way. Everything it produced is listed as needed; its own documentation says where the files go on the device.", mTargetName.c_str());
        return;
    }

    switch (mPlatform)
    {
    case Platform::Windows:
    case Platform::Linux:
        line("Copy the green entries into one folder, keeping the folder structure, and run %s%s from there.", name, mExtension.c_str());
        if (mEmbedded)
            line("Assets and scripts are inside the executable. The shader folder still has to sit beside it.");
        break;

    case Platform::Mac:
        line("%s.app is the whole game. Copy it to Applications or anywhere else.", name);
        break;

    case Platform::Android:
        line("The .apk holds everything. Install it with `adb install` or by opening it on the device.");
        break;

    case Platform::GameCube:
        if (loose)
        {
            line("Copy the green entries to the root of the SD card, keeping the folders: the card ends up with %s/, Engine/ and the .dol.", name);
            line("The game looks for %s/%s.octp from where it was started, then at sd:/, carda:/ and cardb:/.", name, name);
        }
        else
        {
            line("%s.dol is the whole game. Put it anywhere Swiss or your loader can start it from.", name);
        }
        break;

    case Platform::Wii:
        line("Homebrew Channel: the .dol goes to sd:/apps/%s/boot.dol, with meta.xml beside it.", name);
        if (loose)
        {
            line("The content folders (%s/ and Engine/) go to the root of the SD card or USB drive, not into apps/.", name);
            line("The game looks for %s/%s.octp from where it was started, then at sd:/ and usb:/.", name, name);
        }
        else
        {
            line("Assets and scripts are inside the .dol, so nothing else has to be copied.");
        }
        line("\"Copy Needed Files To\" with the Homebrew Channel layout ticked sets all of this up on the card.");
        break;

    case Platform::N3DS:
        line("Homebrew Launcher: copy %s.3dsx to sdmc:/3ds/. A .cia, if the profile makes one, is installed with a title manager instead.", name);
        if (loose)
            line("The content folders (%s/ and Engine/) go beside the .3dsx, in the same folder.", name);
        else
            line("Assets and scripts are inside the .3dsx, so nothing else has to be copied.");
        line("Sound needs sdmc:/3ds/dspfirm.cdc, dumped from your own console. Without it the game runs silent.");
        break;

    default:
        line("Copy the green entries to the device, keeping the folder structure.");
        break;
    }

    if (mPak)
        line("Content.pak holds every asset and script. Raw files (.png, .json, .mp4) stay loose beside it because addon code opens them directly.");
}

static bool CopyOneFile(const fs::path& source, const fs::path& target)
{
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    ec.clear();
    fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        LogError("Deployment: could not copy %s: %s", source.generic_string().c_str(), ec.message().c_str());
        return false;
    }
    return true;
}

void DeploymentView::CopyToFolder(const std::string& destination)
{
    const fs::path source(mOutputDir);
    const fs::path target(destination);
    const bool homebrew = (mPlatform == Platform::Wii && mHomebrewLayout && !mAddonTarget);
    const std::string game = ToLower(mProjectName + mExtension);

    uint32_t copied = 0;
    uint32_t failed = 0;

    std::function<void(const Entry&)> copy = [&](const Entry& entry)
    {
        if (entry.mDir && !entry.mChildren.empty())
        {
            for (const Entry& child : entry.mChildren)
                copy(child);
            return;
        }

        if (entry.mRole != Role::Copy)
            return;

        if (entry.mDir)
        {
            // An app bundle: copied whole.
            std::error_code ec;
            fs::create_directories(target / entry.mRelPath, ec);
            fs::copy(source / entry.mRelPath, target / entry.mRelPath,
                fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            ec ? ++failed : ++copied;
            return;
        }

        fs::path destinationPath = target / entry.mRelPath;
        if (homebrew && ToLower(entry.mRelPath) == game)
            destinationPath = target / "apps" / mProjectName / "boot.dol";

        CopyOneFile(source / entry.mRelPath, destinationPath) ? ++copied : ++failed;
    };

    for (const Entry& child : mRoot.mChildren)
        copy(child);

    if (homebrew)
    {
        // Written once: the Homebrew Channel shows this, and it is the user's to edit after.
        const fs::path metaPath = target / "apps" / mProjectName / "meta.xml";
        std::error_code ec;
        if (!fs::exists(metaPath, ec))
        {
            fs::create_directories(metaPath.parent_path(), ec);
            std::ofstream meta(metaPath);
            meta << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                 << "<app version=\"1\">\n"
                 << "  <name>" << mProjectName << "</name>\n"
                 << "  <coder></coder>\n"
                 << "  <version>1.0</version>\n"
                 << "  <short_description>Made with Polyphase Engine</short_description>\n"
                 << "  <long_description></long_description>\n"
                 << "</app>\n";
        }
    }

    char status[256];
    if (failed == 0)
        snprintf(status, sizeof(status), "Copied %u files to %s", copied, destination.c_str());
    else
        snprintf(status, sizeof(status), "Copied %u files, %u failed. See the Debug Log.", copied, failed);
    mStatus = status;
    LogDebug("Deployment: %s", status);
}

void DeploymentView::Draw()
{
    if (!mOpen)
        return;

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowSize(ImVec2(820.0f, 640.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));

    if (!ImGui::Begin("Deployment File Structure", &mOpen, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }

    const char* mode = mPak ? "Content Pak" : (mEmbedded ? "Embedded" : (mStatic ? "Static Content (loose files, obfuscated)" : "Loose files"));
    ImGui::Text("%s", mProfileName.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s, %s%s", mTargetName.c_str(), mode, (mEmbedded && mStatic && !mPak) ? ", obfuscated" : "");

    ImGui::TextDisabled("%s", mOutputDir.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!mFromDisk);
    if (ImGui::SmallButton("Open Folder"))
        SYS_ExplorerOpenDirectory(mOutputDir);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh"))
        Refresh();

    if (!mFromDisk)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Not built yet. This is the layout the build will produce.");
    }
    else
    {
        ImGui::Text("Copy %u files, %s.", mCopyFiles, FormatByteSize(mCopyBytes).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("The folder holds %s.", FormatByteSize(mTotalBytes).c_str());
    }

    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Where it goes", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawDeviceNotes();
    }
    ImGui::Spacing();

    const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f + 6.0f;
    const ImGuiTableFlags tableFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("##deployTree", 3, tableFlags, ImVec2(0.0f, -footerHeight)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("File or folder", ImGuiTableColumnFlags_WidthStretch, 0.42f);
        ImGui::TableSetupColumn("What to do with it", ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch, 0.18f);
        ImGui::TableHeadersRow();

        for (const Entry& child : mRoot.mChildren)
            DrawEntry(child, 0);

        ImGui::EndTable();
    }

    Polyphase::Checkbox("Show what is not copied", &mShowUnneeded);

    if (mPlatform == Platform::Wii && !mAddonTarget)
    {
        ImGui::SameLine();
        Polyphase::Checkbox("Homebrew Channel layout", &mHomebrewLayout);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Put the .dol at apps/%s/boot.dol and write a meta.xml beside it,\nso the game shows up in the Homebrew Channel.", mProjectName.c_str());
    }

    ImGui::BeginDisabled(!mFromDisk || mCopyFiles == 0);
    if (ImGui::Button("Copy Needed Files To..."))
    {
        std::string folder = SYS_SelectFolderDialog();
        if (!folder.empty())
            CopyToFolder(folder);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip(mFromDisk
            ? "Pick the SD card or a folder. Only the entries marked Copy are written there,\nwith the same folder structure. Files already there with the same name are replaced."
            : "Build the profile first.");
    }

    if (!mStatus.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", mStatus.c_str());
    }

    ImGui::End();
}

#endif
