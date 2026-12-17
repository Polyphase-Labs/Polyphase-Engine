#if EDITOR

#include "AddonsWindow.h"
#include "EditorWidgets.h"
#include "AddonsMenu.h"
#include "AddonManager.h"
#include "AddonCreator.h"
#include "AddonDependencyResolver.h"
#include "EditorImgui.h"
#include "NativeAddonManager.h"
#include "Git/GitService.h"
#include "Git/GitWorkspaceWindow.h"
#include "../ProjectSelect/TemplateData.h"
#include "Preferences/JsonSettings.h"

#include "Engine.h"
#include "Log.h"
#include "System/System.h"
#include "AssetManager.h"
#include "AssetDir.h"
#include "EditorState.h"

#include "imgui.h"

#include "document.h"

#include "EditorImageCache.h"

#include <algorithm>

static AddonsWindow sAddonsWindow;

// Update is offered when a check found something newer, or on demand while Alt is held:
// pulls latest even when the check never ran, failed (GitHub rate limit) or says up to
// date. A pinned addon stays on the commit its dependency asked for.
static bool ShouldShowUpdateButton(AddonManager* am, const std::string& addonId)
{
    if (am == nullptr)
    {
        return false;
    }
    if (am->HasUpdate(addonId))
    {
        return true;
    }
    return ImGui::GetIO().KeyAlt && am->GetUpdateStatus(addonId).mKind != AddonUpdateStatus::Pinned;
}

static void UpdateButtonTooltip(AddonManager* am, const std::string& addonId)
{
    if (ImGui::IsItemHovered() && am != nullptr && !am->HasUpdate(addonId))
    {
        ImGui::SetTooltip("Re-download the latest version (shown while Alt is held).");
    }
}

AddonsWindow* GetAddonsWindow()
{
    return &sAddonsWindow;
}

AddonsWindow::AddonsWindow()
{
    memset(mSearchBuffer, 0, sizeof(mSearchBuffer));
    memset(mRepoUrlBuffer, 0, sizeof(mRepoUrlBuffer));
    // View-mode preference is loaded lazily in Open() to avoid touching the
    // filesystem during static initialization.
}

AddonsWindow::~AddonsWindow()
{
    // sAddonsWindow is a translation-unit static; this runs after Engine /
    // VulkanContext have already been destroyed, so we MUST NOT touch the
    // GPU here. Thumbnails are owned by EditorImageCache, which is torn down
    // from EditorImguiPreShutdown() while the device is still alive.
}

void AddonsWindow::Shutdown()
{
    ClearThumbnailCache();
}

void AddonsWindow::ClearThumbnailCache()
{
    // Drop the path memo and ask the shared cache to forget the entries, so a
    // freshly installed / re-exported thumbnail is picked up next time. The
    // GPU release is deferred to the start of the next frame -- important,
    // because Close() runs mid-Draw().
    for (const auto& pair : mThumbnailPaths)
    {
        if (!pair.second.empty())
        {
            EditorImageCache::Invalidate(pair.second);
        }
    }
    mThumbnailPaths.clear();
}

ImTextureID AddonsWindow::GetAddonThumbnail(const std::string& addonId)
{
    auto it = mThumbnailPaths.find(addonId);
    if (it == mThumbnailPaths.end())
    {
        // Try installed path first: {ProjectDir}/Packages/{addonId}/thumbnail.png
        std::string thumbPath;
        const std::string& projDir = GetEngineState()->mProjectDirectory;
        if (!projDir.empty())
        {
            thumbPath = projDir + "Packages/" + addonId + "/thumbnail.png";
            if (!SYS_DoesFileExist(thumbPath.c_str(), false))
            {
                thumbPath.clear();
            }
        }

        // Try addon cache: {CacheDir}/{addonId}/thumbnail.png
        if (thumbPath.empty())
        {
            AddonManager* am = AddonManager::Get();
            if (am != nullptr)
            {
                std::string cachePath = am->GetAddonCacheDirectory() + "/" + addonId + "/thumbnail.png";
                if (SYS_DoesFileExist(cachePath.c_str(), false))
                {
                    thumbPath = cachePath;
                }
            }
        }

        it = mThumbnailPaths.emplace(addonId, thumbPath).first;
    }

    if (it->second.empty())
    {
        return 0;
    }

    return EditorImageCache::Get(it->second);
}

void AddonsWindow::Open()
{
    mIsOpen = true;
    mSelectedTab = 0;
    mShowAddonDetails = false;
    mShowAddRepoPopup = false;
    mSelectedAddonId.clear();
    mErrorMessage.clear();
    mStatusMessage.clear();

    // Load view-mode preference once per session.
    static bool sLoadedViewSettings = false;
    if (!sLoadedViewSettings)
    {
        LoadViewSettings();
        sLoadedViewSettings = true;
    }

    // Load installed addons when opening
    AddonManager* am = AddonManager::Get();
    if (am != nullptr)
    {
        am->LoadInstalledAddons();

        // Refresh on first open
        if (mNeedsRefresh)
        {
            OnRefreshRepositories();
            mNeedsRefresh = false;
        }
    }
}

void AddonsWindow::Close()
{
    mIsOpen = false;
    ClearThumbnailCache();
}

void AddonsWindow::Draw()
{
    if (!mIsOpen)
    {
        return;
    }

    // Check if project is loaded
    if (GetEngineState()->mProjectPath.empty())
    {
        ImGuiIO& io = ImGui::GetIO();
        ImVec2 windowSize(400.0f, 150.0f);
        ImVec2 windowPos((io.DisplaySize.x - windowSize.x) * 0.5f, (io.DisplaySize.y - windowSize.y) * 0.5f);
        ImGui::SetNextWindowPos(windowPos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(windowSize, ImGuiCond_Always);

        if (ImGui::Begin("Addons", &mIsOpen, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
        {
            ImGui::TextWrapped("Please open a project before browsing addons.");
            ImGui::TextWrapped("Addons are installed into the current project.");

            ImGui::Spacing();
            if (ImGui::Button("Close", ImVec2(80, 0)))
            {
                Close();
            }
        }
        ImGui::End();
        return;
    }

    // Center the window
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 windowSize(750.0f, 550.0f);
    ImVec2 windowPos((io.DisplaySize.x - windowSize.x) * 0.5f, (io.DisplaySize.y - windowSize.y) * 0.5f);
    ImGui::SetNextWindowPos(windowPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(windowSize, ImGuiCond_Always);

    ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_MenuBar;

    if (ImGui::Begin("Addons", &mIsOpen, windowFlags))
    {
        if (ImGui::BeginMenuBar())
        {
            DrawAddonsMenuBar();
            ImGui::EndMenuBar();
        }

        // Tab bar
        if (ImGui::BeginTabBar("AddonsTabs"))
        {
            if (ImGui::BeginTabItem("Browse Addons"))
            {
                mSelectedTab = 0;
                DrawAddonBrowser();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Installed"))
            {
                mSelectedTab = 1;
                DrawInstalledAddons();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Repositories"))
            {
                mSelectedTab = 2;
                DrawRepositoryManager();
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
    }
    ImGui::End();

    // Draw popups
    DrawAddonDetailsPopup();
    DrawAddRepoPopup();
    DrawUninstallConfirmPopup();
    DrawUpdateConfirmPopup();

    // Draw build log popup
    if (mShowBuildLog)
    {
        ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                                ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(820, 520), ImGuiCond_Appearing);

        if (ImGui::Begin("Build Log", &mShowBuildLog))
        {
            NativeAddonManager* nam = NativeAddonManager::Get();
            const NativeAddonState* state = nam ? nam->GetState(mBuildLogAddonId) : nullptr;

            ImGui::Text("Build Log: %s", mBuildLogAddonId.c_str());
            ImGui::Separator();

            if (state)
            {
                if (state->mBuildSucceeded)
                {
                    ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.3f, 1.0f), "Build Succeeded");
                }
                else if (!state->mBuildError.empty())
                {
                    ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Build Failed");
                }

                ImGui::Spacing();

                // Scrollable log content
                // A read-only text box rather than a label, so part of the log can be selected and copied.
                ImGui::InputTextMultiline("##AddonBuildLog", const_cast<char*>(state->mBuildLog.c_str()), state->mBuildLog.size() + 1,
                    ImVec2(-1.0f, -ImGui::GetFrameHeightWithSpacing() - 4.0f), ImGuiInputTextFlags_ReadOnly);

                if (ImGui::Button("Copy All"))
                {
                    ImGui::SetClipboardText(state->mBuildLog.c_str());
                }
                ImGui::SameLine();
            }
            else
            {
                ImGui::TextDisabled("No build log available.");
            }

            if (ImGui::Button("Close", ImVec2(80, 0)))
            {
                mShowBuildLog = false;
            }
        }
        ImGui::End();
    }
}

// ---------------------------------------------------------------------------
// View-mode + shared helpers
// ---------------------------------------------------------------------------

static const char* kViewPrefFile = "/AddonsWindow.json";
static const char* kViewPrefKey  = "useTableView";

void AddonsWindow::LoadViewSettings()
{
    rapidjson::Document doc;
    std::string path = JsonSettings::GetPreferencesDirectory() + kViewPrefFile;
    if (!JsonSettings::LoadFromFile(path, doc))
    {
        return; // first run -- keep the default (table)
    }
    mUseTableView = JsonSettings::GetBool(doc, kViewPrefKey, true);
}

void AddonsWindow::SaveViewSettings()
{
    JsonSettings::EnsurePreferencesDirectory();

    rapidjson::Document doc;
    std::string path = JsonSettings::GetPreferencesDirectory() + kViewPrefFile;
    JsonSettings::LoadFromFile(path, doc); // best-effort merge
    if (!doc.IsObject())
    {
        doc.SetObject();
    }
    JsonSettings::SetBool(doc, kViewPrefKey, mUseTableView);
    JsonSettings::SaveToFile(path, doc);
}

void AddonsWindow::DrawViewModeToggle()
{
    ImGui::TextDisabled("View:");
    ImGui::SameLine();

    auto drawOption = [this](const char* label, bool wantTable)
    {
        bool selected = (mUseTableView == wantTable);
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.8f, 1.0f));
        }
        if (ImGui::SmallButton(label))
        {
            if (mUseTableView != wantTable)
            {
                mUseTableView = wantTable;
                SaveViewSettings();
            }
        }
        if (selected)
        {
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
    };

    drawOption("Table", true);
    drawOption("Cards", false);
    ImGui::NewLine();
}

void AddonsWindow::DrawClampedName(const char* name, float maxWidth)
{
    if (name == nullptr || name[0] == '\0')
    {
        ImGui::TextUnformatted("");
        return;
    }

    ImVec2 fullSize = ImGui::CalcTextSize(name);
    if (fullSize.x <= maxWidth)
    {
        ImGui::TextUnformatted(name);
        return;
    }

    // Binary search for the longest prefix that, with ellipsis, fits in maxWidth.
    const char ellipsis[] = "...";
    float ellipsisW = ImGui::CalcTextSize(ellipsis).x;
    int len = (int)strlen(name);

    int lo = 0;
    int hi = len;
    int best = 0;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        ImVec2 sz = ImGui::CalcTextSize(name, name + mid);
        if (sz.x + ellipsisW <= maxWidth)
        {
            best = mid;
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }

    std::string truncated;
    truncated.reserve(best + 3);
    truncated.assign(name, name + best);
    truncated += ellipsis;
    ImGui::TextUnformatted(truncated.c_str());

    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", name);
    }
}

void AddonsWindow::DrawAddonTable_Browse(const std::vector<const Addon*>& filtered)
{
    if (filtered.empty())
    {
        ImGui::TextDisabled("No addons match the current filter.");
        return;
    }

    AddonManager* am = AddonManager::Get();

    ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_Borders |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_SizingStretchProp;

    if (!ImGui::BeginTable("##AddonsBrowseTable", 5, flags))
    {
        return;
    }

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##Icon",  ImGuiTableColumnFlags_WidthFixed,    28.0f);
    ImGui::TableSetupColumn("Name",    ImGuiTableColumnFlags_WidthStretch, 2.0f);
    ImGui::TableSetupColumn("Author",  ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Native",  ImGuiTableColumnFlags_WidthFixed,    70.0f);
    ImGui::TableSetupColumn("Status",  ImGuiTableColumnFlags_WidthFixed,   180.0f);
    ImGui::TableHeadersRow();

    for (const Addon* addonPtr : filtered)
    {
        const Addon& addon = *addonPtr;
        ImGui::PushID(addon.mMetadata.mId.c_str());

        ImGui::TableNextRow();

        // Icon
        ImGui::TableNextColumn();
        ImTextureID thumbTex = GetAddonThumbnail(addon.mMetadata.mId);
        if (thumbTex != 0)
        {
            ImGui::Image(thumbTex, ImVec2(24, 24));
        }
        else
        {
            ImVec2 cur = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(
                cur, ImVec2(cur.x + 24, cur.y + 24), IM_COL32(70, 70, 90, 255));
            ImGui::Dummy(ImVec2(24, 24));
        }

        // Name (clamped)
        ImGui::TableNextColumn();
        {
            float w = ImGui::GetContentRegionAvail().x;
            DrawClampedName(addon.mMetadata.mName.c_str(), w);
        }

        // Author
        ImGui::TableNextColumn();
        if (!addon.mMetadata.mAuthor.empty())
        {
            float w = ImGui::GetContentRegionAvail().x;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            DrawClampedName(addon.mMetadata.mAuthor.c_str(), w);
            ImGui::PopStyleColor();
        }
        else
        {
            ImGui::TextDisabled("--");
        }

        // Native badge
        ImGui::TableNextColumn();
        if (addon.mNative.mHasNative)
        {
            ImVec4 col = (addon.mNative.mTarget == NativeAddonTarget::EditorOnly)
                ? ImVec4(0.40f, 0.40f, 0.80f, 1.0f)
                : ImVec4(0.80f, 0.40f, 0.40f, 1.0f);
            const char* lbl = (addon.mNative.mTarget == NativeAddonTarget::EditorOnly)
                ? "Editor" : "Eng+Ed";
            ImGui::TextColored(col, "%s", lbl);
        }
        else
        {
            ImGui::TextDisabled("--");
        }

        // Status + actions
        ImGui::TableNextColumn();
        if (addon.mIsInstalled)
        {
            ImGui::TextColored(ImVec4(0.3f, 0.8f, 0.3f, 1.0f), "Installed");
            if (ShouldShowUpdateButton(am, addon.mMetadata.mId))
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Update"))
                {
                    RequestUpdate(addon.mMetadata.mId);
                }
                UpdateButtonTooltip(am, addon.mMetadata.mId);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove"))
            {
                RequestUninstall(addon.mMetadata.mId);
            }
        }
        else
        {
            if (ImGui::SmallButton("Download"))
            {
                OnDownloadAddon(addon.mMetadata.mId);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Info"))
        {
            OnViewMore(addon.mMetadata.mId);
        }

        ImGui::PopID();
    }

    ImGui::EndTable();
}

void AddonsWindow::DrawAddonTable_Installed(const std::vector<InstalledAddon>& installed)
{
    AddonManager* am = AddonManager::Get();
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_Borders |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_SizingStretchProp;

    if (!ImGui::BeginTable("##AddonsInstalledTable", 7, flags))
    {
        return;
    }

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##Icon",  ImGuiTableColumnFlags_WidthFixed,    28.0f);
    ImGui::TableSetupColumn("Name",    ImGuiTableColumnFlags_WidthStretch, 2.0f);
    ImGui::TableSetupColumn("Version", ImGuiTableColumnFlags_WidthFixed,   150.0f);
    ImGui::TableSetupColumn("Native",  ImGuiTableColumnFlags_WidthFixed,   100.0f);
    ImGui::TableSetupColumn("Enabled", ImGuiTableColumnFlags_WidthFixed,    65.0f);
    ImGui::TableSetupColumn("Status",  ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed,   260.0f);
    ImGui::TableHeadersRow();

    for (const InstalledAddon& inst : installed)
    {
        ImGui::PushID(inst.mId.c_str());

        const Addon* addon = am->FindAddon(inst.mId);
        bool hasNative = addon && addon->mNative.mHasNative;
        const NativeAddonState* nativeState = nam ? nam->GetState(inst.mId) : nullptr;
        bool isBinaryMode = (inst.mNativeMode == NativeAddonResolveMode::Binary);

        ImGui::TableNextRow();

        // Icon
        ImGui::TableNextColumn();
        ImTextureID thumbTex = GetAddonThumbnail(inst.mId);
        if (thumbTex != 0)
        {
            ImGui::Image(thumbTex, ImVec2(24, 24));
        }
        else
        {
            ImVec2 cur = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(
                cur, ImVec2(cur.x + 24, cur.y + 24), IM_COL32(70, 70, 90, 255));
            ImGui::Dummy(ImVec2(24, 24));
        }

        // Name
        ImGui::TableNextColumn();
        {
            const std::string& name = addon ? addon->mMetadata.mName : inst.mId;
            float w = ImGui::GetContentRegionAvail().x;
            DrawClampedName(name.c_str(), w);
        }

        // Version + update status
        ImGui::TableNextColumn();
        ImGui::TextDisabled("v%s", inst.mVersion.c_str());
        ImGui::SameLine();
        DrawUpdateStatusLabel(inst.mId);

        // Native (target chip + mode selector)
        ImGui::TableNextColumn();
        if (hasNative)
        {
            ImVec4 col = (addon->mNative.mTarget == NativeAddonTarget::EditorOnly)
                ? ImVec4(0.40f, 0.40f, 0.80f, 1.0f)
                : ImVec4(0.80f, 0.40f, 0.40f, 1.0f);
            const char* tgt = (addon->mNative.mTarget == NativeAddonTarget::EditorOnly)
                ? "Editor" : "Eng+Ed";
            ImGui::TextColored(col, "%s", tgt);

            const char* modeLabel = isBinaryMode ? "Binary" : "Source";
            ImGui::PushItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##Mode", modeLabel))
            {
                if (ImGui::Selectable("Source", !isBinaryMode))
                {
                    if (isBinaryMode) OnToggleNativeMode(inst.mId);
                }
                if (ImGui::Selectable("Binary", isBinaryMode))
                {
                    if (!isBinaryMode) OnToggleNativeMode(inst.mId);
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Source: compile from code\nBinary: use precompiled DLL");
            }
        }
        else
        {
            ImGui::TextDisabled("--");
        }

        // Enabled checkbox
        ImGui::TableNextColumn();
        if (hasNative)
        {
            bool enableNative = inst.mEnableNative;
            if (ImGui::Checkbox("##Enabled", &enableNative))
            {
                OnToggleNativeEnabled(inst.mId);
            }
        }
        else
        {
            ImGui::TextDisabled("--");
        }

        // Status
        ImGui::TableNextColumn();
        if (hasNative && nativeState)
        {
            if (!nativeState->mMissingDependencies.empty())
            {
                // Every one of them: fixing the first only to be told about the next is slow.
                std::string deps;
                for (const std::string& missingDep : nativeState->mMissingDependencies)
                {
                    if (!deps.empty()) deps += ", ";
                    deps += missingDep;
                }
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Missing %s: %s",
                    nativeState->mMissingDependencies.size() == 1 ? "dependency" : "dependencies", deps.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s", nativeState->mBuildError.c_str());
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Install"))
                {
                    // Copied first: installing changes the list being walked.
                    const std::vector<std::string> toInstall = nativeState->mMissingDependencies;
                    for (const std::string& missingDep : toInstall)
                        InstallAddonById(missingDep);
                }
            }
            else if (nativeState->mBuildInProgress)
            {
                ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "Building...");
            }
            else if (nam && nam->IsLoaded(inst.mId))
            {
                if (nativeState->mLoadedFromBinary)
                {
                    if (nativeState->mBinaryStatus == "Synced")
                    {
                        ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "Loaded (Synced)");
                    }
                    else
                    {
                        ImGui::TextColored(ImVec4(0.5f, 0.8f, 0.8f, 1.0f), "Loaded (Local)");
                    }
                }
                else
                {
                    ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.3f, 1.0f), "Loaded (Source)");
                }
            }
            else if (isBinaryMode && !nativeState->mBinaryStatus.empty())
            {
                if (nativeState->mBinaryStatus == "Missing Binary")
                {
                    ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Missing Binary");
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("No precompiled binary. Use Sync to download or switch to Source.");
                    }
                }
                else
                {
                    ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "%s", nativeState->mBinaryStatus.c_str());
                }
            }
            else if (nativeState->mBuildSucceeded)
            {
                ImGui::TextColored(ImVec4(0.5f, 0.8f, 0.5f, 1.0f), "Built");
            }
            else if (!nativeState->mBuildError.empty())
            {
                ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Build Failed");
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s", nativeState->mBuildError.c_str());
                }
            }
            else
            {
                ImGui::TextDisabled("--");
            }
        }
        else
        {
            ImGui::TextDisabled("--");
        }

        // Actions
        ImGui::TableNextColumn();
        bool hasUpdate = ShouldShowUpdateButton(am, inst.mId);
        if (hasUpdate)
        {
            if (ImGui::SmallButton("Update"))
            {
                RequestUpdate(inst.mId);
            }
            UpdateButtonTooltip(am, inst.mId);
            ImGui::SameLine();
        }
        if (hasNative)
        {
            if (!isBinaryMode)
            {
                if (ImGui::SmallButton("Build"))
                {
                    OnBuildNativeAddon(inst.mId);
                }
                ImGui::SameLine();
            }
            else if (addon && !addon->mNative.mBinaries.empty())
            {
                if (ImGui::SmallButton("Sync"))
                {
                    OnSyncNativeAddonBinary(inst.mId);
                }
                ImGui::SameLine();
            }
            if (ImGui::SmallButton("Reload"))
            {
                OnReloadNativeAddon(inst.mId);
            }
            ImGui::SameLine();
            if (nativeState && !nativeState->mBuildLog.empty())
            {
                if (ImGui::SmallButton("Log"))
                {
                    mShowBuildLog = true;
                    mBuildLogAddonId = inst.mId;
                }
                ImGui::SameLine();
            }
        }
        // Git workflow button — "VC" opens the addon's repo in the built-
        // in Version Control window; "Init Git" runs git init on the
        // addon dir for first-time setup. The cached DoesAddonHaveGitRepo
        // check keeps the libgit2 discover from running every frame.
        if (DoesAddonHaveGitRepo(inst.mId))
        {
            if (ImGui::SmallButton("VC"))
            {
                OpenAddonInVersionControl(inst.mId);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Open this addon's repository in Version Control");
            ImGui::SameLine();
        }
        else
        {
            if (ImGui::SmallButton("Init Git"))
            {
                InitAddonGitRepo(inst.mId);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Initialize a git repository in this addon's directory");
            ImGui::SameLine();
        }

        if (ImGui::SmallButton("Uninstall"))
        {
            RequestUninstall(inst.mId);
        }

        ImGui::PopID();
    }

    ImGui::EndTable();
}

void AddonsWindow::DrawAddonBrowser()
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        ImGui::TextDisabled("Addon manager not initialized.");
        return;
    }

    // Search and refresh bar
    ImGui::SetNextItemWidth(300);
    ImGui::InputTextWithHint("##Search", "Search addons...", mSearchBuffer, sizeof(mSearchBuffer));

    ImGui::SameLine(ImGui::GetWindowWidth() - 345);
    if (ImGui::Button("Check Updates", ImVec2(115, 0)))
    {
        if (EditorState* es = GetEditorState())
        {
            es->mCheckAddonUpdatesAtEndOfFrame = true;
            mErrorMessage.clear();
            mStatusMessage = "Checking for updates...";
        }
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Compare every installed addon against its repository's latest commit\n"
                          "and the registry. Manual only; results last for this session.");
    }

    ImGui::SameLine(ImGui::GetWindowWidth() - 220);
    if (ImGui::Button("Resolve Deps", ImVec2(110, 0)))
    {
        OnResolveDependencies();
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Scan all installed addons and download any missing dependencies.");
    }

    ImGui::SameLine(ImGui::GetWindowWidth() - 100);
    if (ImGui::Button("Refresh", ImVec2(80, 0)))
    {
        OnRefreshRepositories();
    }

    // View-mode toggle
    DrawViewModeToggle();

    // Status message
    if (!mStatusMessage.empty())
    {
        ImGui::TextColored(ImVec4(0.5f, 0.8f, 0.5f, 1.0f), "%s", mStatusMessage.c_str());
    }

    ImGui::Separator();
    ImGui::Spacing();

    const std::vector<Addon>& addons = am->GetAvailableAddons();

    if (addons.empty())
    {
        ImGui::TextDisabled("No addons found.");
        ImGui::TextDisabled("Click 'Refresh' to fetch addons from repositories.");
        return;
    }

    // Collect available tags
    mAvailableTags.clear();
    for (const Addon& addon : addons)
    {
        for (const std::string& tag : addon.mMetadata.mTags)
        {
            if (std::find(mAvailableTags.begin(), mAvailableTags.end(), tag) == mAvailableTags.end())
            {
                mAvailableTags.push_back(tag);
            }
        }
    }
    std::sort(mAvailableTags.begin(), mAvailableTags.end());

    // Tag filter buttons
    if (!mAvailableTags.empty())
    {
        ImGui::Text("Tags:");
        ImGui::SameLine();

        for (const std::string& tag : mAvailableTags)
        {
            bool selected = std::find(mSelectedTags.begin(), mSelectedTags.end(), tag) != mSelectedTags.end();

            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.8f, 1.0f));
            }

            if (ImGui::SmallButton(tag.c_str()))
            {
                if (selected)
                {
                    mSelectedTags.erase(std::find(mSelectedTags.begin(), mSelectedTags.end(), tag));
                }
                else
                {
                    mSelectedTags.push_back(tag);
                }
            }

            if (selected)
            {
                ImGui::PopStyleColor();
            }

            ImGui::SameLine();
        }

        if (!mSelectedTags.empty())
        {
            if (ImGui::SmallButton("Clear"))
            {
                mSelectedTags.clear();
            }
        }
        else
        {
            ImGui::NewLine();
        }

        ImGui::Spacing();
    }

    // Category filter — driven by the registry manifest's category dictionary, falling back
    // to the distinct category ids present on the addons (legacy repos ship no dictionary).
    {
        struct CatOption { std::string mId; std::string mLabel; };
        std::vector<CatOption> catOptions;
        catOptions.push_back({ "", "All Categories" });

        const std::vector<AddonCategory>& registryCats = am->GetCategories();
        if (!registryCats.empty())
        {
            for (const AddonCategory& c : registryCats)
                catOptions.push_back({ c.mId, c.mName.empty() ? c.mId : c.mName });
        }
        else
        {
            std::vector<std::string> seen;
            for (const Addon& addon : addons)
            {
                const std::string& cid = addon.mMetadata.mCategory;
                if (cid.empty() || std::find(seen.begin(), seen.end(), cid) != seen.end())
                    continue;
                seen.push_back(cid);
                catOptions.push_back({ cid, cid });
            }
        }

        if (catOptions.size() > 1)
        {
            std::string currentLabel = "All Categories";
            for (const CatOption& o : catOptions)
            {
                if (o.mId == mSelectedCategory) { currentLabel = o.mLabel; break; }
            }

            ImGui::Text("Category:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220);
            if (ImGui::BeginCombo("##CategoryFilter", currentLabel.c_str()))
            {
                for (const CatOption& o : catOptions)
                {
                    bool selected = (o.mId == mSelectedCategory);
                    if (ImGui::Selectable(o.mLabel.c_str(), selected))
                        mSelectedCategory = o.mId;
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::Spacing();
        }
        else
        {
            // Nothing to group by; clear any stale selection so it can't hide everything.
            mSelectedCategory.clear();
        }
    }

    // Filter addons
    std::vector<const Addon*> filteredAddons;
    std::string searchStr = mSearchBuffer;
    std::transform(searchStr.begin(), searchStr.end(), searchStr.begin(), ::tolower);

    for (const Addon& addon : addons)
    {
        // Category filter
        if (!mSelectedCategory.empty() && addon.mMetadata.mCategory != mSelectedCategory)
        {
            continue;
        }

        // Search filter
        if (!searchStr.empty())
        {
            std::string name = addon.mMetadata.mName;
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            std::string desc = addon.mMetadata.mDescription;
            std::transform(desc.begin(), desc.end(), desc.begin(), ::tolower);

            if (name.find(searchStr) == std::string::npos &&
                desc.find(searchStr) == std::string::npos)
            {
                continue;
            }
        }

        // Tag filter
        if (!mSelectedTags.empty())
        {
            bool hasTag = false;
            for (const std::string& selectedTag : mSelectedTags)
            {
                if (std::find(addon.mMetadata.mTags.begin(), addon.mMetadata.mTags.end(), selectedTag) != addon.mMetadata.mTags.end())
                {
                    hasTag = true;
                    break;
                }
            }
            if (!hasTag)
            {
                continue;
            }
        }

        filteredAddons.push_back(&addon);
    }

    if (mUseTableView)
    {
        DrawAddonTable_Browse(filteredAddons);
    }
    else
    {
        // Card grid, grouped under per-category collapsing headers.
        auto categoryLabel = [&](const std::string& cid) -> std::string {
            if (cid.empty()) return "Other";
            for (const AddonCategory& c : am->GetCategories())
            {
                if (c.mId == cid) return c.mName.empty() ? c.mId : c.mName;
            }
            return cid;
        };

        // Stable category order: registry order first, then any leftover ids in first-seen
        // order, then the empty/"Other" bucket last.
        std::vector<std::string> order;
        for (const AddonCategory& c : am->GetCategories())
            order.push_back(c.mId);
        for (const Addon* a : filteredAddons)
        {
            const std::string& cid = a->mMetadata.mCategory;
            if (cid.empty() || std::find(order.begin(), order.end(), cid) != order.end())
                continue;
            order.push_back(cid);
        }
        order.push_back(""); // Other bucket last

        ImGui::BeginChild("AddonGrid", ImVec2(0, 0), true);

        float cardWidth = 200.0f;
        float spacing = 10.0f;
        int cardsPerRow = (int)((ImGui::GetContentRegionAvail().x + spacing) / (cardWidth + spacing));
        if (cardsPerRow < 1) cardsPerRow = 1;

        for (const std::string& cid : order)
        {
            std::vector<const Addon*> group;
            for (const Addon* a : filteredAddons)
            {
                if (a->mMetadata.mCategory == cid)
                    group.push_back(a);
            }
            if (group.empty())
                continue;

            ImGui::PushID(cid.empty() ? "cat_other" : cid.c_str());
            if (ImGui::CollapsingHeader(categoryLabel(cid).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (int i = 0; i < (int)group.size(); ++i)
                {
                    if (i > 0 && i % cardsPerRow != 0)
                    {
                        ImGui::SameLine();
                    }

                    DrawAddonCard(*group[i], cardWidth);
                }
            }
            ImGui::PopID();
        }

        ImGui::EndChild();
    }
}

void AddonsWindow::DrawAddonCard(const Addon& addon, float cardWidth)
{
    ImGui::PushID(addon.mMetadata.mId.c_str());

    float cardHeight = 200.0f;
    ImVec2 cardPos = ImGui::GetCursorScreenPos();

    ImGui::BeginGroup();

    // Card background (Dummy reserves space without capturing clicks)
    ImGui::Dummy(ImVec2(cardWidth, cardHeight));

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImU32 bgColor = addon.mIsInstalled ? IM_COL32(40, 60, 40, 255) : IM_COL32(50, 50, 60, 255);
    drawList->AddRectFilled(cardPos, ImVec2(cardPos.x + cardWidth, cardPos.y + cardHeight), bgColor, 4.0f);
    drawList->AddRect(cardPos, ImVec2(cardPos.x + cardWidth, cardPos.y + cardHeight), IM_COL32(80, 80, 100, 255), 4.0f);

    // Thumbnail (square)
    ImVec2 thumbPos(cardPos.x + 5, cardPos.y + 5);
    float thumbSide = cardWidth - 10;
    ImVec2 thumbSize(thumbSide, thumbSide);
    ImTextureID thumbTex = GetAddonThumbnail(addon.mMetadata.mId);
    if (thumbTex != 0)
    {
        drawList->AddImage(thumbTex, thumbPos, ImVec2(thumbPos.x + thumbSize.x, thumbPos.y + thumbSize.y));
    }
    else
    {
        drawList->AddRectFilled(thumbPos, ImVec2(thumbPos.x + thumbSize.x, thumbPos.y + thumbSize.y), IM_COL32(70, 70, 90, 255));
    }

    // Native badge
    if (addon.mNative.mHasNative)
    {
        ImVec2 badgePos(cardPos.x + cardWidth - 55, cardPos.y + 8);
        ImU32 badgeColor = (addon.mNative.mTarget == NativeAddonTarget::EditorOnly)
            ? IM_COL32(100, 100, 200, 255)
            : IM_COL32(200, 100, 100, 255);
        drawList->AddRectFilled(badgePos, ImVec2(badgePos.x + 50, badgePos.y + 16), badgeColor, 3.0f);
        drawList->AddText(ImVec2(badgePos.x + 5, badgePos.y + 1), IM_COL32(255, 255, 255, 255), "Native");
    }

    // Name (single line, ellipsis-clamped, tooltip on hover)
    float textStartY = cardPos.y + thumbSide + 10;
    ImGui::SetCursorScreenPos(ImVec2(cardPos.x + 5, textStartY));
    DrawClampedName(addon.mMetadata.mName.c_str(), cardWidth - 10);

    // Author
    if (!addon.mMetadata.mAuthor.empty())
    {
        ImGui::SetCursorScreenPos(ImVec2(cardPos.x + 5, textStartY + 20));
        ImGui::PushTextWrapPos(cardPos.x + cardWidth - 5);
        std::string authorLine = "by " + addon.mMetadata.mAuthor;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        DrawClampedName(authorLine.c_str(), cardWidth - 10);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }

    // Buttons
    ImGui::SetCursorScreenPos(ImVec2(cardPos.x + 5, cardPos.y + cardHeight - 30));

    if (addon.mIsInstalled)
    {
        ImGui::TextColored(ImVec4(0.3f, 0.8f, 0.3f, 1.0f), "Installed");

        // Check for update
        AddonManager* am = AddonManager::Get();
        if (ShouldShowUpdateButton(am, addon.mMetadata.mId))
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Update"))
            {
                RequestUpdate(addon.mMetadata.mId);
            }
            UpdateButtonTooltip(am, addon.mMetadata.mId);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove"))
        {
            RequestUninstall(addon.mMetadata.mId);
        }
    }
    else
    {
        if (ImGui::SmallButton("Download"))
        {
            OnDownloadAddon(addon.mMetadata.mId);
        }
    }

    ImGui::SameLine();
    if (ImGui::SmallButton("Info"))
    {
        OnViewMore(addon.mMetadata.mId);
    }

    ImGui::EndGroup();
    ImGui::PopID();
}

void AddonsWindow::DrawInstalledAddons()
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        ImGui::TextDisabled("Addon manager not initialized.");
        return;
    }

    const std::vector<InstalledAddon>& installed = am->GetInstalledAddons();

    ImGui::Text("Installed Addons (%d)", (int)installed.size());
    ImGui::SameLine();
    DrawViewModeToggle();

    if (installed.empty())
    {
        ImGui::Separator();
        ImGui::TextDisabled("No addons installed in this project.");
        return;
    }

    // Update controls. The check hits the GitHub API once per repo/branch,
    // so it only ever runs on request (never automatically).
    ImGui::SameLine();
    if (ImGui::SmallButton("Check for Updates"))
    {
        EditorState* es = GetEditorState();
        if (es != nullptr)
        {
            es->mCheckAddonUpdatesAtEndOfFrame = true;
            mErrorMessage.clear();
            mStatusMessage = "Checking for updates...";
        }
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Compare each installed addon against its repository's latest commit\n"
                          "and the registry version. Manual only; results last for this session.");
    }

    int updatable = 0;
    for (const InstalledAddon& inst : installed)
    {
        if (am->HasUpdate(inst.mId)) updatable++;
    }
    if (updatable > 0)
    {
        ImGui::SameLine();
        std::string label = "Update All (" + std::to_string(updatable) + ")";
        if (ImGui::SmallButton(label.c_str()))
        {
            for (const InstalledAddon& inst : installed)
            {
                if (am->HasUpdate(inst.mId))
                {
                    OnDownloadAddon(inst.mId);
                }
            }
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Re-download every addon with an update. Files under Packages/<id> are replaced.");
        }
    }

    if (!mStatusMessage.empty())
    {
        ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "%s", mStatusMessage.c_str());
    }
    if (!mErrorMessage.empty())
    {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", mErrorMessage.c_str());
    }

    ImGui::Separator();
    ImGui::Spacing();

    if (mUseTableView)
    {
        DrawAddonTable_Installed(installed);
        return;
    }

    ImGui::BeginChild("InstalledList", ImVec2(0, 0), true);

    for (const InstalledAddon& inst : installed)
    {
        ImGui::PushID(inst.mId.c_str());

        // Find full addon info
        const Addon* addon = am->FindAddon(inst.mId);
        bool hasNative = addon && addon->mNative.mHasNative;

        // Get native state if available
        NativeAddonManager* nam = NativeAddonManager::Get();
        const NativeAddonState* nativeState = nam ? nam->GetState(inst.mId) : nullptr;

        ImGui::BeginGroup();

        // Name and version
        ImGui::Text("%s", addon ? addon->mMetadata.mName.c_str() : inst.mId.c_str());

        // Native badge
        if (hasNative)
        {
            ImGui::SameLine();
            const char* targetStr = (addon->mNative.mTarget == NativeAddonTarget::EditorOnly)
                ? "[Editor Only]" : "[Engine+Editor]";
            ImGui::TextColored(ImVec4(0.6f, 0.6f, 1.0f, 1.0f), "%s", targetStr);
        }

        ImGui::SameLine(300);
        ImGui::TextDisabled("v%s", inst.mVersion.c_str());
        ImGui::SameLine();
        DrawUpdateStatusLabel(inst.mId);

        // Check for update
        bool hasUpdate = ShouldShowUpdateButton(am, inst.mId);

        ImGui::SameLine(ImGui::GetWindowWidth() - 250);

        if (hasUpdate)
        {
            if (ImGui::SmallButton("Update"))
            {
                RequestUpdate(inst.mId);
            }
            UpdateButtonTooltip(am, inst.mId);
            ImGui::SameLine();
        }

        if (ImGui::SmallButton("Uninstall"))
        {
            RequestUninstall(inst.mId);
        }

        // Git workflow button (cards view) — mirrors the table-view entry.
        ImGui::SameLine();
        if (DoesAddonHaveGitRepo(inst.mId))
        {
            if (ImGui::SmallButton("VC"))
            {
                OpenAddonInVersionControl(inst.mId);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Open this addon's repository in Version Control");
        }
        else
        {
            if (ImGui::SmallButton("Init Git"))
            {
                InitAddonGitRepo(inst.mId);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Initialize a git repository in this addon's directory");
        }

        // Native addon controls
        if (hasNative)
        {
            bool isBinaryMode = (inst.mNativeMode == NativeAddonResolveMode::Binary);

            // Mode-aware buttons
            if (!isBinaryMode)
            {
                // Source mode: show Build button
                ImGui::SameLine();
                if (ImGui::SmallButton("Build"))
                {
                    OnBuildNativeAddon(inst.mId);
                }
            }
            else
            {
                // Binary mode: show Sync button if remote binaries are configured
                bool hasRemoteBinaries = addon && !addon->mNative.mBinaries.empty();
                if (hasRemoteBinaries)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Sync"))
                    {
                        OnSyncNativeAddonBinary(inst.mId);
                    }
                }
            }

            ImGui::SameLine();
            if (ImGui::SmallButton("Reload"))
            {
                OnReloadNativeAddon(inst.mId);
            }

            // Status indicator with mode awareness
            if (nativeState)
            {
                ImGui::SameLine();
                if (!nativeState->mMissingDependencies.empty())
                {
                    // Every one of them: fixing the first only to be told about the next is slow.
                    std::string deps;
                    for (const std::string& missingDep : nativeState->mMissingDependencies)
                    {
                        if (!deps.empty()) deps += ", ";
                        deps += missingDep;
                    }
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Missing %s: %s",
                        nativeState->mMissingDependencies.size() == 1 ? "dependency" : "dependencies", deps.c_str());
                    ImGui::PopTextWrapPos();
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("%s", nativeState->mBuildError.c_str());
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Install"))
                    {
                        // Copied first: installing changes the list being walked.
                    const std::vector<std::string> toInstall = nativeState->mMissingDependencies;
                    for (const std::string& missingDep : toInstall)
                        InstallAddonById(missingDep);
                    }
                }
                else if (nativeState->mBuildInProgress)
                {
                    ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "Building...");
                }
                else if (nam->IsLoaded(inst.mId))
                {
                    // Show load source
                    if (nativeState->mLoadedFromBinary)
                    {
                        if (nativeState->mBinaryStatus == "Synced")
                        {
                            ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "Loaded (Synced)");
                        }
                        else
                        {
                            ImGui::TextColored(ImVec4(0.5f, 0.8f, 0.8f, 1.0f), "Loaded (Local Binary)");
                        }
                    }
                    else
                    {
                        ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.3f, 1.0f), "Loaded (Source)");
                    }
                }
                else if (isBinaryMode)
                {
                    // Binary mode not loaded
                    if (!nativeState->mBinaryStatus.empty())
                    {
                        if (nativeState->mBinaryStatus == "Missing Binary")
                        {
                            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Missing Binary");
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("No precompiled binary found. Use Sync to download or switch to Source mode.");
                            }
                        }
                        else
                        {
                            ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "%s", nativeState->mBinaryStatus.c_str());
                        }
                    }
                }
                else if (nativeState->mBuildSucceeded)
                {
                    ImGui::TextColored(ImVec4(0.5f, 0.8f, 0.5f, 1.0f), "Built");
                }
                else if (!nativeState->mBuildError.empty())
                {
                    ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Build Failed");
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("%s", nativeState->mBuildError.c_str());
                    }
                }
            }
        }

        // Second row: installed date + native controls
        ImGui::TextDisabled("Installed: %s", inst.mInstalledDate.c_str());

        // Native enable checkbox and mode selector
        if (hasNative)
        {
            ImGui::SameLine(300);
            bool enableNative = inst.mEnableNative;
            if (Polyphase::Checkbox("Enable Native", &enableNative))
            {
                OnToggleNativeEnabled(inst.mId);
            }

            // Mode selector
            ImGui::SameLine();
            bool isBinaryMode = (inst.mNativeMode == NativeAddonResolveMode::Binary);
            const char* modeLabel = isBinaryMode ? "Binary" : "Source";
            ImGui::PushItemWidth(80);
            if (ImGui::BeginCombo("##Mode", modeLabel))
            {
                if (ImGui::Selectable("Source", !isBinaryMode))
                {
                    if (isBinaryMode)
                    {
                        OnToggleNativeMode(inst.mId);
                    }
                }
                if (ImGui::Selectable("Binary", isBinaryMode))
                {
                    if (!isBinaryMode)
                    {
                        OnToggleNativeMode(inst.mId);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Source: compile from code\nBinary: use precompiled DLL (no compilation)");
            }

            // Show build log button if there's a log
            if (nativeState && !nativeState->mBuildLog.empty())
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Log"))
                {
                    mShowBuildLog = true;
                    mBuildLogAddonId = inst.mId;
                }
            }

            // Show sync info if available
            if (!inst.mLastSyncAt.empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("Last sync: %s", inst.mLastSyncAt.c_str());
                if (!inst.mLastSyncStatus.empty() && ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Status: %s\nSource: %s",
                                      inst.mLastSyncStatus.c_str(),
                                      inst.mLastSyncSource.c_str());
                }
            }
        }

        ImGui::EndGroup();

        ImGui::Separator();
        ImGui::PopID();
    }

    ImGui::EndChild();
}

void AddonsWindow::DrawRepositoryManager()
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        ImGui::TextDisabled("Addon manager not initialized.");
        return;
    }

    // Header with Add button
    if (ImGui::Button("+ Add Repository"))
    {
        mShowAddRepoPopup = true;
        memset(mRepoUrlBuffer, 0, sizeof(mRepoUrlBuffer));
        mErrorMessage.clear();
    }

    ImGui::Separator();
    ImGui::Spacing();

    const std::vector<AddonRepository>& repos = am->GetRepositories();

    if (repos.empty())
    {
        ImGui::TextDisabled("No repositories configured.");
        return;
    }

    ImGui::BeginChild("RepoList", ImVec2(0, 0), true);

    for (const AddonRepository& repo : repos)
    {
        ImGui::PushID(repo.mUrl.c_str());

        ImGui::BeginGroup();

        ImGui::Text("%s", repo.mName.c_str());
        ImGui::SameLine(ImGui::GetWindowWidth() - 100);
        if (ImGui::SmallButton("Remove"))
        {
            OnRemoveRepository(repo.mUrl);
        }

        ImGui::TextDisabled("%s", repo.mUrl.c_str());

        if (!repo.mAddonIds.empty())
        {
            ImGui::TextDisabled("%d addon(s)", (int)repo.mAddonIds.size());
        }

        ImGui::EndGroup();

        ImGui::Separator();
        ImGui::PopID();
    }

    ImGui::EndChild();
}

void AddonsWindow::DrawAddonDetailsPopup()
{
    if (!mShowAddonDetails)
    {
        return;
    }

    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        mShowAddonDetails = false;
        return;
    }

    const Addon* addon = am->FindAddon(mSelectedAddonId);
    if (addon == nullptr)
    {
        mShowAddonDetails = false;
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(450, 450));

    if (ImGui::Begin("Addon Details", &mShowAddonDetails,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
    {
        ImGui::Text("%s", addon->mMetadata.mName.c_str());
        ImGui::Separator();
        ImGui::Spacing();

        // Thumbnail (square)
        ImVec2 thumbSize(200, 200);
        ImTextureID thumbTex = GetAddonThumbnail(addon->mMetadata.mId);
        if (thumbTex != 0)
        {
            ImGui::Image(thumbTex, thumbSize);
        }
        else
        {
            ImGui::Dummy(thumbSize);
            ImVec2 thumbPos = ImGui::GetItemRectMin();
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(thumbPos, ImVec2(thumbPos.x + thumbSize.x, thumbPos.y + thumbSize.y), IM_COL32(60, 60, 80, 255));
        }

        ImGui::Spacing();

        if (!addon->mMetadata.mAuthor.empty())
        {
            ImGui::Text("Author: %s", addon->mMetadata.mAuthor.c_str());
        }

        if (!addon->mMetadata.mVersion.empty())
        {
            ImGui::Text("Version: %s", addon->mMetadata.mVersion.c_str());
        }

        if (!addon->mMetadata.mUpdated.empty())
        {
            ImGui::Text("Updated: %s", addon->mMetadata.mUpdated.c_str());
        }

        ImGui::Spacing();

        if (!addon->mMetadata.mDescription.empty())
        {
            ImGui::TextWrapped("%s", addon->mMetadata.mDescription.c_str());
        }

        ImGui::Spacing();

        // Tags
        if (!addon->mMetadata.mTags.empty())
        {
            ImGui::Text("Tags:");
            ImGui::SameLine();
            for (const std::string& tag : addon->mMetadata.mTags)
            {
                ImGui::SmallButton(tag.c_str());
                ImGui::SameLine();
            }
            ImGui::NewLine();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Buttons
        if (addon->mIsInstalled)
        {
            ImGui::TextColored(ImVec4(0.3f, 0.8f, 0.3f, 1.0f), "Already installed (v%s)", addon->mInstalledVersion.c_str());
            ImGui::SameLine();
            DrawUpdateStatusLabel(addon->mMetadata.mId);

            if (ShouldShowUpdateButton(am, addon->mMetadata.mId))
            {
                ImGui::SameLine();
                if (ImGui::Button("Update"))
                {
                    RequestUpdate(addon->mMetadata.mId);
                    mShowAddonDetails = false;
                }
                UpdateButtonTooltip(am, addon->mMetadata.mId);
            }
            else
            {
                ImGui::SameLine();
                if (ImGui::Button("Check for Updates"))
                {
                    if (EditorState* es = GetEditorState())
                    {
                        es->mCheckAddonUpdatesAtEndOfFrame = true;
                        mErrorMessage.clear();
                        mStatusMessage = "Checking for updates...";
                    }
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("Compare every installed addon against its repository's latest commit.");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove"))
            {
                RequestUninstall(addon->mMetadata.mId);
                mShowAddonDetails = false;
            }
        }
        else
        {
            if (ImGui::Button("Download", ImVec2(100, 0)))
            {
                OnDownloadAddon(addon->mMetadata.mId);
                mShowAddonDetails = false;
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Close", ImVec2(80, 0)))
        {
            mShowAddonDetails = false;
        }

        if (!mErrorMessage.empty())
        {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", mErrorMessage.c_str());
        }
    }
    ImGui::End();
}

void AddonsWindow::DrawAddRepoPopup()
{
    if (!mShowAddRepoPopup)
    {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(450, 200));

    if (ImGui::Begin("Add Repository", &mShowAddRepoPopup,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
    {
        ImGui::Text("Repository URL:");
        ImGui::SetNextItemWidth(420);
        ImGui::InputText("##RepoUrl", mRepoUrlBuffer, sizeof(mRepoUrlBuffer));

        ImGui::Spacing();
        ImGui::TextWrapped("Enter a GitHub repository URL containing addons.");
        ImGui::TextWrapped("The repository must have a package.json at its root listing available addons.");

        if (!mErrorMessage.empty())
        {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", mErrorMessage.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::Button("Add", ImVec2(80, 0)))
        {
            OnAddRepository();
        }

        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(80, 0)))
        {
            mShowAddRepoPopup = false;
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Git-repo integration for installed addons
// ---------------------------------------------------------------------------

std::string AddonsWindow::GetAddonDirectory(const std::string& addonId) const
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir.empty() || addonId.empty()) return {};
    std::string out = projDir;
    if (out.back() != '/' && out.back() != '\\') out += '/';
    out += "Packages/";
    out += addonId;
    return out;
}

void AddonsWindow::InvalidateAddonGitRepoCacheIfProjectChanged()
{
    const std::string& projDir = GetEngineState()->mProjectDirectory;
    if (projDir != mGitRepoCacheProjectDir)
    {
        mAddonGitRepoCache.clear();
        mGitRepoCacheProjectDir = projDir;
    }
}

bool AddonsWindow::DoesAddonHaveGitRepo(const std::string& addonId)
{
    InvalidateAddonGitRepoCacheIfProjectChanged();

    auto it = mAddonGitRepoCache.find(addonId);
    if (it != mAddonGitRepoCache.end()) return it->second;

    const std::string addonDir = GetAddonDirectory(addonId);
    const bool has = !addonDir.empty() && AddonCreator::HasGitRepo(addonDir);
    mAddonGitRepoCache[addonId] = has;
    return has;
}

void AddonsWindow::OpenAddonInVersionControl(const std::string& addonId)
{
    const std::string addonDir = GetAddonDirectory(addonId);
    if (addonDir.empty())
    {
        LogError("AddonsWindow: cannot resolve addon directory for '%s'", addonId.c_str());
        return;
    }

    // Walk to the actual repo root so the Version Control window opens the
    // working tree, not a nested subdir libgit2 might quietly accept.
    std::string repoRoot = AddonCreator::DiscoverGitRepoRoot(addonDir);
    if (repoRoot.empty()) repoRoot = addonDir;

    GitService* svc = GitService::Get();
    GitWorkspaceWindow* win = GetGitWorkspaceWindow();
    if (svc == nullptr || win == nullptr)
    {
        LogError("AddonsWindow: Git subsystem unavailable");
        return;
    }

    if (!svc->OpenRepository(repoRoot))
    {
        LogError("AddonsWindow: failed to open repository at %s", repoRoot.c_str());
        return;
    }
    win->Open();
}

void AddonsWindow::InitAddonGitRepo(const std::string& addonId)
{
    const std::string addonDir = GetAddonDirectory(addonId);
    if (addonDir.empty())
    {
        LogError("AddonsWindow: cannot resolve addon directory for '%s'", addonId.c_str());
        return;
    }

    std::string err;
    if (!AddonCreator::InitGitRepo(addonDir, err))
    {
        LogError("AddonsWindow: git init failed for '%s': %s", addonId.c_str(), err.c_str());
        return;
    }
    // Invalidate the cache so the next row draw flips the button to "VC".
    mAddonGitRepoCache.erase(addonId);
}

void AddonsWindow::OnDownloadAddon(const std::string& addonId)
{
    // Button handlers run inside the ImGui frame, where the synchronous curl
    // download would freeze the editor with no feedback. Queue the id; the
    // end-of-frame dispatcher runs ProcessPendingInstalls under a progress
    // modal.
    EditorState* es = GetEditorState();
    if (es == nullptr)
    {
        return;
    }
    for (const std::string& pending : es->mPendingAddonInstalls)
    {
        if (pending == addonId)
        {
            return;
        }
    }
    es->mPendingAddonInstalls.push_back(addonId);
    es->mInstallAddonsAtEndOfFrame = true;
    mErrorMessage.clear();
    mStatusMessage = "Downloading " + addonId + "...";
}

void AddonsWindow::ProcessPendingInstalls()
{
    EditorState* es = GetEditorState();
    AddonManager* am = AddonManager::Get();
    if (es == nullptr)
    {
        return;
    }
    std::vector<std::string> queue;
    queue.swap(es->mPendingAddonInstalls);
    if (queue.empty() || am == nullptr)
    {
        return;
    }

    std::vector<std::string> installed;
    std::vector<std::string> failed;
    std::vector<std::string> missingDeps;

    EditorProgress::Begin("Installing Addons", "Preparing...");

    const int total = (int)queue.size();
    for (int i = 0; i < total; ++i)
    {
        const std::string& addonId = queue[i];

        // The registry list is only populated by a repository refresh, which
        // normally happens the first time this window opens. An install
        // triggered from the problem modal can run before that.
        if (am->FindAddon(addonId) == nullptr && !am->HasRefreshedRepositories())
        {
            EditorProgress::SetStatus("Refreshing addon repositories...");
            am->RefreshAllRepositories();
            mNeedsRefresh = false;
        }

        const Addon* addon = am->FindAddon(addonId);
        const InstalledAddon* record = (addon == nullptr) ? am->FindInstalled(addonId) : nullptr;
        if (addon == nullptr && (record == nullptr || record->mRepoUrl.empty() || record->mPinned))
        {
            failed.push_back(addonId + " is not in any configured repository. Add its repository "
                             "in the Repositories tab, or copy the addon folder into "
                             "<project>/Packages/" + addonId + "/ and reopen the project.");
            LogError("Cannot install addon '%s': not found in any configured repository.", addonId.c_str());
            continue;
        }

        std::string label = "Downloading " + (addon ? addon->mMetadata.mName : addonId) + "...";
        EditorProgress::Step(label.c_str(), i, total);

        std::string error;
        // A dependency that was installed straight from a URL has no registry
        // entry; re-download it from the source recorded at install time.
        bool ok = (addon != nullptr)
            ? am->DownloadAddon(*addon, error)
            : am->DownloadAndInstallFromUrl(addonId, record->mRepoUrl, record->mBranch, error);
        if (ok)
        {
            installed.push_back(addonId);
            for (const std::string& dep : am->GetLastInstallMissingDependencies())
            {
                missingDeps.push_back(dep);
            }
        }
        else
        {
            failed.push_back((addon ? addon->mMetadata.mName : addonId) + ": " + error);
            LogError("Failed to install addon %s: %s", addonId.c_str(), error.c_str());
        }
    }

    if (!installed.empty())
    {
        EditorProgress::SetStatus("Refreshing packages...");

        // Re-discover addon packages so the new addon shows up in the Assets panel
        AssetDir* rootDir = AssetManager::Get()->GetRootDirectory();
        if (rootDir != nullptr)
        {
            AssetDir* oldPackages = AssetManager::Get()->FindPackagesDirectory();
            if (oldPackages != nullptr)
            {
                rootDir->DeleteSubdirectory("Packages");
            }

            std::string packagesDir = GetEngineState()->mProjectDirectory + "Packages/";
            AssetManager::Get()->DiscoverAddonPackages(packagesDir);

            // Update Addons tab directory
            GetEditorState()->mTabCurrentDir[(int)AssetBrowserTab::Addons] = AssetManager::Get()->FindPackagesDirectory();
        }

        ClearThumbnailCache();
    }

    EditorProgress::End();

    // Status line for the Addons window.
    mStatusMessage.clear();
    mErrorMessage.clear();
    if (!installed.empty())
    {
        mStatusMessage = (installed.size() == 1)
            ? installed.front() + " installed."
            : std::to_string(installed.size()) + " addons installed.";
        if (!missingDeps.empty())
        {
            mStatusMessage += " Dependencies that could not be fetched: ";
            for (size_t i = 0; i < missingDeps.size(); ++i)
            {
                if (i > 0) mStatusMessage += ", ";
                mStatusMessage += missingDeps[i];
            }
            mStatusMessage += ". Install them from the Browse tab or copy them into Packages/.";
        }
    }
    if (!failed.empty())
    {
        mErrorMessage = "Failed to install: ";
        for (size_t i = 0; i < failed.size(); ++i)
        {
            if (i > 0) mErrorMessage += " | ";
            mErrorMessage += failed[i];
        }
        if (!mIsOpen)
        {
            Open();
        }
    }

    if (installed.empty())
    {
        return;
    }

    // Native follow-up. Register each new package with NativeAddonManager
    // (only native ones get a state), clear the blocked flag on addons whose
    // missing dependency just arrived, then rebuild + load that set through
    // the vtable-safe project-restart path. Pure Lua/asset addons need none
    // of this and are live as soon as the package rescan above finishes.
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        return;
    }

    std::vector<std::string> targets;
    for (const std::string& addonId : installed)
    {
        if (nam->DiscoverAddonPackage(addonId))
        {
            targets.push_back(addonId);
        }
    }
    // Dependencies first (they were just installed), dependents after.
    for (const std::string& addonId : nam->RefreshMissingDependencies())
    {
        if (std::find(targets.begin(), targets.end(), addonId) == targets.end())
        {
            targets.push_back(addonId);
        }
    }

    if (targets.empty())
    {
        return;
    }

    std::string reason = "addon installed: ";
    for (size_t i = 0; i < targets.size(); ++i)
    {
        if (i > 0) reason += ", ";
        reason += targets[i];
    }
    nam->ReloadNativeAddonsWithProjectRestart(targets, /*forceRebuild=*/false, reason.c_str());
}

void AddonsWindow::InstallAddonById(const std::string& addonId)
{
    OnDownloadAddon(addonId);
}

void AddonsWindow::OnViewMore(const std::string& addonId)
{
    mSelectedAddonId = addonId;
    mShowAddonDetails = true;
    mErrorMessage.clear();
}

static std::string AddonDisplayName(const std::string& addonId)
{
    AddonManager* am = AddonManager::Get();
    const Addon* addon = am ? am->FindAddon(addonId) : nullptr;
    return (addon != nullptr && !addon->mMetadata.mName.empty()) ? addon->mMetadata.mName : addonId;
}

void AddonsWindow::RequestUninstall(const std::string& addonId)
{
    mUninstallAddonId = addonId;
    AddonDependencyResolver::CollectDependents(addonId, mUninstallDependents, mUninstallLocalDependents);

    mUninstallNeedsRestart = false;
    if (NativeAddonManager* nam = NativeAddonManager::Get())
    {
        mUninstallNeedsRestart = nam->IsLoaded(addonId);
        for (const std::string& dep : mUninstallDependents)
        {
            if (nam->IsLoaded(dep)) mUninstallNeedsRestart = true;
        }
    }

    mShowUninstallConfirm = true;
    mUninstallPopupRequested = true;
    mErrorMessage.clear();
}

void AddonsWindow::OnUninstallAddon(const std::string& addonId)
{
    EditorState* es = GetEditorState();
    if (es == nullptr)
    {
        return;
    }

    // Dependents first so no package is ever left declaring a dependency
    // that has already been deleted.
    std::vector<std::string> order = mUninstallDependents;
    order.push_back(addonId);
    for (const std::string& id : order)
    {
        if (std::find(es->mPendingAddonUninstalls.begin(), es->mPendingAddonUninstalls.end(), id) ==
            es->mPendingAddonUninstalls.end())
        {
            es->mPendingAddonUninstalls.push_back(id);
        }
    }
    es->mUninstallAddonsAtEndOfFrame = true;
    mErrorMessage.clear();
    mStatusMessage = "Removing " + addonId + "...";
}

void AddonsWindow::DrawUninstallConfirmPopup()
{
    const char* kPopupName = "Remove Addon##AddonsUninstall";

    if (!mShowUninstallConfirm)
    {
        return;
    }
    if (mUninstallPopupRequested)
    {
        mUninstallPopupRequested = false;
        ImGui::OpenPopup(kPopupName);
    }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Always);

    if (!ImGui::BeginPopupModal(kPopupName, nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize))
    {
        // Closed from outside (e.g. Escape); drop the request.
        mShowUninstallConfirm = false;
        return;
    }

    const bool pieActive = IsPlayingInEditor();
    const int  removeCount = 1 + (int)mUninstallDependents.size();

    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Remove \"%s\" from this project?",
                       AddonDisplayName(mUninstallAddonId).c_str());
    ImGui::Separator();
    ImGui::TextWrapped("Deletes Packages/%s and its build output.", mUninstallAddonId.c_str());

    if (!mUninstallDependents.empty())
    {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           "These installed addons depend on it and will also be removed:");
        for (const std::string& dep : mUninstallDependents)
        {
            ImGui::BulletText("%s  (%s)", AddonDisplayName(dep).c_str(), dep.c_str());
        }
    }

    if (!mUninstallLocalDependents.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("These local packages depend on it and will be left in place. They will "
                           "show \"Missing dependency\", and with Auto-Resolve Dependencies on the "
                           "addon is downloaded again the next time the project opens:");
        for (const std::string& dep : mUninstallLocalDependents)
        {
            ImGui::BulletText("%s", dep.c_str());
        }
    }

    if (mUninstallNeedsRestart)
    {
        ImGui::Spacing();
        ImGui::TextWrapped("A loaded native addon is involved. The project will be closed and "
                           "reopened so its DLL can be unloaded safely; unsaved scenes prompt first.");
    }

    if (pieActive)
    {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Stop play-in-editor before removing addons.");
    }

    ImGui::Separator();
    ImGui::Spacing();

    const float btnW = 150.0f;
    float spaceForButtons = btnW * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    float xOffset = ImGui::GetWindowWidth() - spaceForButtons - ImGui::GetStyle().WindowPadding.x;
    if (xOffset > 0) ImGui::SetCursorPosX(xOffset);

    if (ImGui::Button("Cancel", ImVec2(btnW, 0)))
    {
        mShowUninstallConfirm = false;
        mUninstallAddonId.clear();
        mUninstallDependents.clear();
        mUninstallLocalDependents.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(pieActive);
    std::string removeLabel = (removeCount > 1)
        ? "Remove " + std::to_string(removeCount) + " addons"
        : std::string("Remove");
    if (ImGui::Button(removeLabel.c_str(), ImVec2(btnW, 0)))
    {
        OnUninstallAddon(mUninstallAddonId);
        mShowUninstallConfirm = false;
        mUninstallAddonId.clear();
        mUninstallDependents.clear();
        mUninstallLocalDependents.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();

    ImGui::EndPopup();
}

void AddonsWindow::ProcessPendingUninstalls()
{
    EditorState* es = GetEditorState();
    AddonManager* am = AddonManager::Get();
    if (es == nullptr)
    {
        return;
    }
    std::vector<std::string> queue;
    queue.swap(es->mPendingAddonUninstalls);
    if (queue.empty() || am == nullptr)
    {
        return;
    }

    NativeAddonManager* nam = NativeAddonManager::Get();
    if (IsPlayingInEditor())
    {
        mStatusMessage.clear();
        mErrorMessage = "Stop play-in-editor before removing addons.";
        return;
    }
    if (nam != nullptr && (nam->IsProjectRestartActive() || nam->IsBuildingAsync()))
    {
        mStatusMessage.clear();
        mErrorMessage = "A native addon reload or build is in progress; try again when it finishes.";
        return;
    }

    for (const std::string& id : queue)
    {
        mAddonGitRepoCache.erase(id);
        mThumbnailPaths.erase(id);
    }

    // Any loaded DLL in the batch means live nodes may hold vtables into it:
    // hand the whole batch to the project-restart machine, which deletes
    // everything with no scenes open and reopens the project. No
    // EditorProgress here — OpenProject runs its own modal and the two
    // don't nest.
    bool anyLoaded = false;
    if (nam != nullptr)
    {
        for (const std::string& id : queue)
        {
            if (nam->IsLoaded(id)) anyLoaded = true;
        }
    }
    if (anyLoaded)
    {
        std::string reason = "removing addon";
        for (size_t i = 0; i < queue.size(); ++i)
        {
            reason += (i == 0) ? " " : ", ";
            reason += queue[i];
        }
        if (nam->RemoveNativeAddonsWithProjectRestart(queue, reason.c_str()))
        {
            mErrorMessage.clear();
            mStatusMessage = (queue.size() == 1)
                ? queue.front() + " removed."
                : std::to_string(queue.size()) + " addons removed.";
        }
        else
        {
            mStatusMessage.clear();
            mErrorMessage = "Could not start the removal (see log).";
        }
        return;
    }

    EditorProgress::Begin("Removing Addons", "Preparing...");

    std::vector<std::string> removed;
    std::vector<std::string> failed;
    const int total = (int)queue.size();
    for (int i = 0; i < total; ++i)
    {
        const std::string& id = queue[i];
        std::string label = "Removing " + id + "...";
        EditorProgress::Step(label.c_str(), i, total);

        if (nam != nullptr)
        {
            nam->ForgetAddon(id);
        }
        if (am->UninstallAddon(id))
        {
            removed.push_back(id);
        }
        else
        {
            failed.push_back(id);
            LogError("Failed to uninstall addon '%s': no install record.", id.c_str());
        }
    }

    if (!removed.empty())
    {
        EditorProgress::SetStatus("Refreshing packages...");

        AssetDir* rootDir = AssetManager::Get()->GetRootDirectory();
        if (rootDir != nullptr)
        {
            if (AssetManager::Get()->FindPackagesDirectory() != nullptr)
            {
                rootDir->DeleteSubdirectory("Packages");
            }
            std::string packagesDir = GetEngineState()->mProjectDirectory + "Packages/";
            if (DoesDirExist(packagesDir.c_str()))
            {
                AssetManager::Get()->DiscoverAddonPackages(packagesDir);
            }
            GetEditorState()->mTabCurrentDir[(int)AssetBrowserTab::Addons] = AssetManager::Get()->FindPackagesDirectory();
        }

        if (nam != nullptr)
        {
            nam->RefreshMissingDependencies();
        }
        ClearThumbnailCache();
    }

    EditorProgress::End();

    mStatusMessage.clear();
    mErrorMessage.clear();
    if (!removed.empty())
    {
        mStatusMessage = (removed.size() == 1)
            ? removed.front() + " removed."
            : std::to_string(removed.size()) + " addons removed.";
    }
    if (!failed.empty())
    {
        mErrorMessage = "Failed to remove: ";
        for (size_t i = 0; i < failed.size(); ++i)
        {
            if (i > 0) mErrorMessage += ", ";
            mErrorMessage += failed[i];
        }
    }
}

void AddonsWindow::RequestUpdate(const std::string& addonId)
{
    mUpdateAddonId = addonId;

    // Only warn about a repo that lives inside the addon folder itself.
    // A discover walking upward is true for every addon whenever the
    // project is a git checkout, which says nothing about local edits.
    mUpdateAddonHasOwnRepo = false;
    std::string addonDir = GetAddonDirectory(addonId);
    if (!addonDir.empty())
    {
        std::string root = AddonCreator::DiscoverGitRepoRoot(addonDir);
        for (char& c : root) { if (c == '\\') c = '/'; }
        for (char& c : addonDir) { if (c == '\\') c = '/'; }
        while (!root.empty() && root.back() == '/') root.pop_back();
        while (!addonDir.empty() && addonDir.back() == '/') addonDir.pop_back();
        mUpdateAddonHasOwnRepo = !root.empty() && root == addonDir;
    }

    mShowUpdateConfirm = true;
    mUpdatePopupRequested = true;
    mErrorMessage.clear();
}

void AddonsWindow::DrawUpdateConfirmPopup()
{
    const char* kPopupName = "Update Addon##AddonsUpdate";

    if (!mShowUpdateConfirm)
    {
        return;
    }
    if (mUpdatePopupRequested)
    {
        mUpdatePopupRequested = false;
        ImGui::OpenPopup(kPopupName);
    }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(480, 0), ImGuiCond_Always);

    if (!ImGui::BeginPopupModal(kPopupName, nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize))
    {
        mShowUpdateConfirm = false;
        return;
    }

    AddonManager* am = AddonManager::Get();
    AddonUpdateStatus status = am ? am->GetUpdateStatus(mUpdateAddonId) : AddonUpdateStatus();

    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Update \"%s\"?",
                       AddonDisplayName(mUpdateAddonId).c_str());
    ImGui::Separator();
    if (!status.mDetail.empty())
    {
        ImGui::TextWrapped("%s", status.mDetail.c_str());
        ImGui::Spacing();
    }
    ImGui::TextWrapped("The contents of Packages/%s are replaced with the latest download. "
                       "Any local edits inside that folder are lost.", mUpdateAddonId.c_str());
    if (mUpdateAddonHasOwnRepo)
    {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                           "This folder is its own git repository. Commit or push your changes first.");
    }
    if (NativeAddonManager* nam = NativeAddonManager::Get())
    {
        if (nam->IsLoaded(mUpdateAddonId))
        {
            ImGui::Spacing();
            ImGui::TextWrapped("This native addon is loaded: after the download the project is closed "
                               "and reopened to rebuild it.");
        }
    }

    ImGui::Separator();
    ImGui::Spacing();

    const float btnW = 130.0f;
    float spaceForButtons = btnW * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    float xOffset = ImGui::GetWindowWidth() - spaceForButtons - ImGui::GetStyle().WindowPadding.x;
    if (xOffset > 0) ImGui::SetCursorPosX(xOffset);

    if (ImGui::Button("Cancel", ImVec2(btnW, 0)))
    {
        mShowUpdateConfirm = false;
        mUpdateAddonId.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Update", ImVec2(btnW, 0)))
    {
        OnDownloadAddon(mUpdateAddonId);
        mShowUpdateConfirm = false;
        mUpdateAddonId.clear();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

void AddonsWindow::DrawUpdateStatusLabel(const std::string& addonId)
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    AddonUpdateStatus status = am->GetUpdateStatus(addonId);
    const char* text = "";
    ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    switch (status.mKind)
    {
        case AddonUpdateStatus::NewCommits: text = "New commits"; color = ImVec4(1.0f, 0.6f, 0.2f, 1.0f); break;
        case AddonUpdateStatus::NewVersion: text = "New version"; color = ImVec4(1.0f, 0.6f, 0.2f, 1.0f); break;
        case AddonUpdateStatus::UpToDate:   text = "Up to date";  color = ImVec4(0.3f, 0.8f, 0.3f, 1.0f); break;
        case AddonUpdateStatus::Error:      text = "Check failed"; color = ImVec4(1.0f, 0.35f, 0.35f, 1.0f); break;
        case AddonUpdateStatus::Pinned:     text = "Pinned"; break;
        case AddonUpdateStatus::NoSource:   text = "No source"; break;
        case AddonUpdateStatus::NotChecked:
        default:                            text = "Not checked"; break;
    }

    ImGui::TextColored(color, "%s", text);
    if (ImGui::IsItemHovered() && !status.mDetail.empty())
    {
        ImGui::SetTooltip("%s", status.mDetail.c_str());
    }
}

void AddonsWindow::ProcessPendingUpdateCheck()
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    EditorProgress::Begin("Checking for Updates", "Refreshing addon repositories...");
    std::string summary;
    int available = am->CheckForUpdates(summary);
    mNeedsRefresh = false;
    EditorProgress::End();

    mErrorMessage.clear();
    mStatusMessage = (available > 0)
        ? std::to_string(available) + " update(s) available. " + summary
        : "No updates available. " + summary;
}

void AddonsWindow::OnAddRepository()
{
    std::string url = mRepoUrlBuffer;
    if (url.empty())
    {
        mErrorMessage = "Please enter a repository URL.";
        return;
    }

    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        mErrorMessage = "Addon manager not initialized.";
        return;
    }

    am->AddRepository(url);
    mShowAddRepoPopup = false;
    mErrorMessage.clear();
    mStatusMessage = "Repository added. Refreshing...";

    // Refresh to get addon list
    am->RefreshRepository(url);
    mStatusMessage = "Repository added successfully.";
}

void AddonsWindow::OnRemoveRepository(const std::string& url)
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    am->RemoveRepository(url);
    mStatusMessage = "Repository removed.";
}

void AddonsWindow::OnRefreshRepositories()
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    mStatusMessage = "Refreshing repositories...";
    mIsRefreshing = true;

    am->RefreshAllRepositories();

    mStatusMessage = "Repositories refreshed.";
    mIsRefreshing = false;
}

void AddonsWindow::OnResolveDependencies()
{
    mStatusMessage = "Resolving addon dependencies...";
    std::vector<std::string> order;
    std::vector<std::string> missing;
    std::string err;
    AddonDependencyResolver::ResolveAll(order, missing, err);

    if (!err.empty())
    {
        mErrorMessage = err;
    }

    if (missing.empty())
    {
        mStatusMessage = "All dependencies satisfied.";
    }
    else
    {
        std::string msg = "Unresolved dependencies: ";
        for (size_t i = 0; i < missing.size(); ++i)
        {
            if (i > 0) msg += ", ";
            msg += missing[i];
        }
        mStatusMessage = msg;
    }
}

void AddonsWindow::OnBuildNativeAddon(const std::string& addonId)
{
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        mErrorMessage = "Native addon manager not initialized.";
        return;
    }

    mStatusMessage = "Building native addon...";

    std::string error;
    if (nam->BuildNativeAddon(addonId, error))
    {
        mStatusMessage = "Native addon built successfully!";
        mErrorMessage.clear();
    }
    else
    {
        mStatusMessage.clear();
        mErrorMessage = "Build failed: " + error;
    }
}

void AddonsWindow::OnReloadNativeAddon(const std::string& addonId)
{
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        mErrorMessage = "Native addon manager not initialized.";
        return;
    }

    // Route through the project-restart chokepoint. The user gets a confirm
    // modal + per-scene dirty prompt; the project closes, the addon rebuilds,
    // and the project reopens with all scenes restored. Direct
    // ReloadNativeAddon() is unsafe with open scenes (dangling vtables on
    // live nodes; orphaned Node factory entries → Node3D fallback on reopen).
    //
    // forceRebuild=true so the user gets a fresh source compile every time
    // they click Reload — even on resolveMode=binary addons where the
    // synced binary cache would otherwise short-circuit the build. The
    // restart path additionally sets mForceSourceForNextLoad so the
    // subsequent LoadNativeAddon() ignores binary mode for this load and
    // picks up the freshly built source DLL. Auto-sync (first install of
    // a CI-published addon) is handled separately inside LoadNativeAddon
    // when no override is set.
    std::string reason = "Reload requested for addon '" + addonId + "'";
    nam->ReloadNativeAddonsWithProjectRestart({addonId}, /*forceRebuild*/true,
                                              reason.c_str());
    mStatusMessage = "Reload staged. Confirm in the dialog to close + reopen the project.";
    mErrorMessage.clear();
}

void AddonsWindow::OnToggleNativeEnabled(const std::string& addonId)
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    // Get mutable access to installed addons (need to add method or make this work)
    // For now, we'll reload the installed addons list
    std::vector<InstalledAddon>& installedAddons =
        const_cast<std::vector<InstalledAddon>&>(am->GetInstalledAddons());

    for (InstalledAddon& inst : installedAddons)
    {
        if (inst.mId == addonId)
        {
            inst.mEnableNative = !inst.mEnableNative;

            // Unload or load based on new state
            NativeAddonManager* nam = NativeAddonManager::Get();
            if (nam != nullptr)
            {
                if (!inst.mEnableNative)
                {
                    nam->UnloadNativeAddon(addonId);
                    mStatusMessage = "Native addon disabled and unloaded.";
                }
                else
                {
                    std::string error;
                    if (nam->LoadNativeAddon(addonId, error))
                    {
                        mStatusMessage = "Native addon enabled and loaded.";
                    }
                    else
                    {
                        mErrorMessage = "Failed to load: " + error;
                    }
                }
            }

            // Save the change
            am->SaveInstalledAddons();
            break;
        }
    }
}

void AddonsWindow::OnToggleNativeMode(const std::string& addonId)
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        return;
    }

    std::vector<InstalledAddon>& installedAddons = am->GetInstalledAddonsMutable();

    for (InstalledAddon& inst : installedAddons)
    {
        if (inst.mId == addonId)
        {
            // Toggle between Source and Binary
            if (inst.mNativeMode == NativeAddonResolveMode::Source)
            {
                inst.mNativeMode = NativeAddonResolveMode::Binary;
                mStatusMessage = "Switched to Binary mode. Reload to apply.";
            }
            else
            {
                inst.mNativeMode = NativeAddonResolveMode::Source;
                mStatusMessage = "Switched to Source mode. Reload to apply.";
            }

            am->SaveInstalledAddons();
            break;
        }
    }
}

void AddonsWindow::OnSyncNativeAddonBinary(const std::string& addonId)
{
    AddonManager* am = AddonManager::Get();
    if (am == nullptr)
    {
        mErrorMessage = "Addon manager not initialized.";
        return;
    }

    mStatusMessage = "Syncing binary for " + addonId + "...";

    std::string error;
    if (am->SyncNativeAddonBinary(addonId, error))
    {
        mStatusMessage = "Binary synced successfully! Reload to apply.";
        mErrorMessage.clear();
    }
    else
    {
        mStatusMessage.clear();
        mErrorMessage = "Sync failed: " + error;
    }
}

#endif
