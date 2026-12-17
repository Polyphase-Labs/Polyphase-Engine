#if EDITOR

#include <stdint.h>
#include <stdio.h>
#include <cstdlib>   // getenv for addon-recovery sentinel path resolution
#if PLATFORM_MAC
#include "Packaging/MacBundlePackager.h"
#include "Preferences/JsonSettings.h"
#include "document.h"
#endif
#include <chrono>

#if PLATFORM_WINDOWS
#include <Windows.h>
#endif

#undef min
#undef max

#include "Engine.h"
#include "World.h"
#include "Clock.h"
#include "Renderer.h"
#include "Log.h"

#include "Nodes/Widgets/Quad.h"
#include "Nodes/Widgets/Text.h"
#include "Nodes/Widgets/Canvas.h"

#include "Nodes/3D/StaticMesh3d.h"
#include "Nodes/3D/PointLight3d.h"
#include "Nodes/3D/TestSpinner.h"

#include "ActionManager.h"
#include "BuildCache.h"
#include "InputManager.h"
#include "CliTerminal/TerminalPanel.h"
#include "Preferences/PreferencesManager.h"
#include "Preferences/General/GeneralModule.h"
#include "Preferences/JsonSettings.h"
#include "ProjectSelect/TemplateManager.h"
#include "ProjectSelect/ProjectSelectWindow.h"
#include "Addons/AddonManager.h"
#include "Addons/AddonsWindow.h"
#include "Addons/NativeAddonManager.h"
#include "EditorUIHookManager.h"
#include "Packaging/PackagingSettings.h"
#include "Packaging/BuiltInBuildTargets.h"
#include "ControllerServer/ControllerServer.h"
#include "Preferences/Network/NetworkModule.h"
#include "Preferences/Updates/UpdatesModule.h"
#include "AutoUpdater/AutoUpdater.h"
#include "AutoUpdater/HttpClient.h"
#include "Profiling/ProfilingWindow.h"
#include "Grid.h"
#include "Assets/StaticMesh.h"
#include "Assets/Font.h"
#include "Assets/Scene.h"
#include "AssetManager.h"
#include "EditorState.h"
#include "EditorImgui.h"
#include "SceneTools/Autosave.h"
#include "BuildDependencyWindow.h"
#include "Input/InputMap.h"
#include "Input/PlayerInputSystem.h"
#include "Input/InputPromptResolver.h"
#include "Hotkeys/EditorHotkeyMap.h"
#include "Git/GitService.h"
#include "OcclusionBake/OcclusionBaker.h"
#include "Utilities.h"
#include "Stream.h"

#include <string>

#if PLATFORM_WINDOWS
// If a prior packaging build (or a Visual Studio link) was interrupted by a BSOD,
// power loss, or hard kill, `Standalone/Standalone.vcxproj` can be left truncated
// — ends in a run of null bytes instead of `</Project>` — which both VS and our
// own packager choke on. Our injection keeps a pristine `.orig` next to it, so
// detecting a malformed `.vcxproj` and restoring from `.orig` is safe and
// automatic. Same crash tends to corrupt whatever was mid-write in the
// Standalone build/intermediate trees, so wipe those too — they regenerate on
// the next build, and leaving garbage behind silently fails later links.
static void SelfHealStandaloneIfCrashed()
{
    const std::string vcxprojPath = "Standalone/Standalone.vcxproj";
    const std::string origPath    = "Standalone/Standalone.vcxproj.orig";

    if (!SYS_DoesFileExist(origPath.c_str(), false))
        return;

    Stream live;
    if (!live.ReadFile(vcxprojPath.c_str(), false) || live.GetSize() == 0)
    {
        // Live file missing or zero-length — treat as corrupt, fall through to restore.
    }
    else
    {
        // A healthy vcxproj ends with `</Project>` (possibly followed by whitespace).
        // Anything else — truncation, null-byte tail — is treated as corrupt.
        const std::string content(live.GetData(), live.GetSize());
        if (content.find("</Project>") != std::string::npos)
            return;
    }

    LogWarning("Standalone.vcxproj appears corrupt (likely interrupted by crash). Restoring from .orig.");

    Stream orig;
    if (!orig.ReadFile(origPath.c_str(), false) || orig.GetSize() == 0)
    {
        LogWarning("SelfHealStandaloneIfCrashed: .orig unreadable; skipping.");
        return;
    }
    Stream writeBack(orig.GetData(), orig.GetSize());
    writeBack.WriteFile(vcxprojPath.c_str());

    // Wipe per-config Standalone intermediate + output artifacts. Engine.vcxproj is
    // shared and expensive to rebuild; leave it alone — its intermediates usually
    // survive crashes intact, and a Force Rebuild from the editor can clear them.
    const char* configs[] = { "Release", "ReleaseSteam", "DebugEditor", "ReleaseEditor", "Debug" };
    for (const char* cfg : configs)
    {
        const std::string intDir = std::string("Standalone/Intermediate/Windows/x64/") + cfg + "/Standalone/";
        if (DoesDirExist(intDir.c_str()))
        {
            RemoveDir(intDir.c_str());
        }
        const std::string buildDir = std::string("Standalone/Build/Windows/x64/") + cfg + "/";
        SYS_RemoveFile((buildDir + "Polyphase.exe").c_str());
        SYS_RemoveFile((buildDir + "Polyphase.ilk").c_str());
        SYS_RemoveFile((buildDir + "Polyphase.pdb").c_str());
    }

    LogWarning("Self-heal complete. Standalone build state reset.");
}
#endif

// Persisted across sessions in %APPDATA%/PolyphaseEditor/Preferences/WindowState.json
// (or ~/.config/... on Linux). Captured on close, applied right after the OS window
// exists on next startup. Per-app, not per-project — the window is shared across all
// projects and the project-select screen.
static const char* kWindowStateFile = "WindowState.json";

static void RestoreEditorWindowState()
{
    std::string path = JsonSettings::GetPreferencesDirectory() + "/" + kWindowStateFile;
    rapidjson::Document doc;
    if (!JsonSettings::LoadFromFile(path, doc) || !doc.IsObject())
    {
        return;
    }

    int width = JsonSettings::GetInt(doc, "width", -1);
    int height = JsonSettings::GetInt(doc, "height", -1);
    int x = JsonSettings::GetInt(doc, "x", 0);
    int y = JsonSettings::GetInt(doc, "y", 0);
    bool maximized = JsonSettings::GetBool(doc, "maximized", false);

    if (width > 0 && height > 0)
    {
        SYS_SetWindowRect(x, y, width, height);
    }
    if (maximized)
    {
        SYS_MaximizeWindow();
    }
}

static void SaveEditorWindowState()
{
    // Bail if Play-in-Editor is using the editor window — EditorState::BeginPlayInEditor
    // temporarily resizes it to game preview resolution and queryng now would record the
    // wrong rect. Tolerable edge case to skip the save; the previous saved state stays.
    EditorState* es = GetEditorState();
    if (es != nullptr && es->mPlayInEditor && !es->mPlayInGameWindow)
    {
        return;
    }

    // SYS_GetWindowRect on Windows uses GetWindowPlacement.rcNormalPosition, so the
    // rect we save is the un-maximized rect even when currently maximized — restore
    // then puts the window back to the right size if the user un-maximizes.
    int x = 0, y = 0, w = 0, h = 0;
    SYS_GetWindowRect(x, y, w, h);
    bool maximized = SYS_IsWindowMaximized();

    rapidjson::Document doc;
    doc.SetObject();
    JsonSettings::SetInt(doc, "x", x);
    JsonSettings::SetInt(doc, "y", y);
    JsonSettings::SetInt(doc, "width", w);
    JsonSettings::SetInt(doc, "height", h);
    JsonSettings::SetBool(doc, "maximized", maximized);

    JsonSettings::EnsurePreferencesDirectory();
    std::string path = JsonSettings::GetPreferencesDirectory() + "/" + kWindowStateFile;
    JsonSettings::SaveToFile(path, doc);
}

void OctPreInitialize(EngineConfig& config);

#if PLATFORM_MAC
// See the call site in EditorMain(). Reads the External preferences file
// directly because PreferencesManager is created after Initialize().
static void SetupMacToolchainEnvironment()
{
    std::string sdkRoot;

    // 1. Explicit preference (Preferences > External > Vulkan SDK Root).
    {
        std::string prefsPath = JsonSettings::GetPreferencesDirectory() + "/External.json";
        char* data = nullptr;
        uint32_t size = 0;
        if (SYS_DoesFileExist(prefsPath.c_str(), false))
        {
            SYS_AcquireFileData(prefsPath.c_str(), false, 0, data, size);
        }
        if (data != nullptr)
        {
            rapidjson::Document doc;
            doc.Parse(data, size);
            SYS_ReleaseFileData(data);
            if (!doc.HasParseError() && doc.IsObject() &&
                doc.HasMember("vulkanSdkPath") && doc["vulkanSdkPath"].IsString())
            {
                sdkRoot = doc["vulkanSdkPath"].GetString();
                if (!sdkRoot.empty() && sdkRoot[0] == '~')
                {
                    const char* home = std::getenv("HOME");
                    if (home != nullptr) sdkRoot = std::string(home) + sdkRoot.substr(1);
                }
                while (!sdkRoot.empty() && sdkRoot.back() == '/') sdkRoot.pop_back();
                if (!SYS_DoesFileExist((sdkRoot + "/lib/libMoltenVK.dylib").c_str(), false))
                {
                    LogWarning("Vulkan SDK Root preference '%s' has no lib/libMoltenVK.dylib; ignoring.", sdkRoot.c_str());
                    sdkRoot.clear();
                }
            }
        }
    }

    // 2. $VULKAN_SDK, then the newest ~/VulkanSDK/<ver>/macOS.
    if (sdkRoot.empty())
    {
        sdkRoot = MacBundlePackager::ResolveVulkanSdkRoot();
    }

    // Inside a bundle the loader finds Contents/Resources/vulkan/icd.d on its
    // own; a bare dev binary needs to be pointed at the SDK's manifest.
    const bool bundled = SYS_GetBundleResourcePath() != "";

    if (!sdkRoot.empty())
    {
        setenv("VULKAN_SDK", sdkRoot.c_str(), 0);

        if (!bundled && std::getenv("VK_DRIVER_FILES") == nullptr && std::getenv("VK_ICD_FILENAMES") == nullptr)
        {
            std::string icd = sdkRoot + "/share/vulkan/icd.d/MoltenVK_icd.json";
            if (SYS_DoesFileExist(icd.c_str(), false))
            {
                setenv("VK_DRIVER_FILES", icd.c_str(), 0);
            }
        }
        if (std::getenv("VK_ADD_LAYER_PATH") == nullptr && std::getenv("VK_LAYER_PATH") == nullptr)
        {
            std::string layers = sdkRoot + "/share/vulkan/explicit_layer.d";
            if (DoesDirExist(layers.c_str()))
            {
                setenv("VK_ADD_LAYER_PATH", layers.c_str(), 0);
            }
        }
    }

    // devkitPro (GameCube / Wii / 3DS). The pkg installer writes DEVKITPRO,
    // DEVKITPPC and DEVKITARM to /etc/profile.d/devkit-env.sh, which only
    // login shells read; the console Makefiles need them in our environment
    // because make inherits it from us.
    const bool haveDevkitPro = DoesDirExist("/opt/devkitpro");
    if (haveDevkitPro)
    {
        setenv("DEVKITPRO", "/opt/devkitpro", 0);
        if (DoesDirExist("/opt/devkitpro/devkitPPC")) setenv("DEVKITPPC", "/opt/devkitpro/devkitPPC", 0);
        if (DoesDirExist("/opt/devkitpro/devkitARM")) setenv("DEVKITARM", "/opt/devkitpro/devkitARM", 0);
    }

    // PATH for the child processes (make, glslc, cmake, git, python3, ...).
    {
        std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
        std::string prefix;
        if (haveDevkitPro)
        {
            for (const char* dir : { "/opt/devkitpro/tools/bin", "/opt/devkitpro/devkitPPC/bin", "/opt/devkitpro/devkitARM/bin" })
            {
                if (path.find(dir) == std::string::npos && DoesDirExist(dir))
                {
                    prefix += std::string(dir) + ":";
                }
            }
        }
        if (!sdkRoot.empty() && path.find(sdkRoot + "/bin") == std::string::npos)
        {
            prefix += sdkRoot + "/bin:";
        }
        for (const char* dir : { "/opt/homebrew/bin", "/usr/local/bin" })
        {
            if (path.find(dir) == std::string::npos && DoesDirExist(dir))
            {
                prefix += std::string(dir) + ":";
            }
        }
        if (!prefix.empty())
        {
            setenv("PATH", (prefix + path).c_str(), 1);
        }
    }

    if (sdkRoot.empty())
    {
        LogWarning("No macOS Vulkan SDK found (VULKAN_SDK unset, nothing under ~/VulkanSDK). "
                   "Packaging and native addon builds need it; see Documentation/Development/SetupEnvironment/Mac.md");
    }
    else
    {
        LogDebug("Vulkan SDK root: %s", sdkRoot.c_str());
    }
}
#endif

void EditorMain(int32_t argc, char** argv)
{
    GetEngineState()->mArgC = argc;
    GetEngineState()->mArgV = argv;

    ReadCommandLineArgs(argc, argv);

    // If the editor's built-in assets aren't reachable from the current working
    // directory (e.g. the OS launched the editor by double-clicking a .octp file
    // and set cwd to the project folder), pivot cwd to the engine root so every
    // "Engine/Assets/..." relative-path lookup resolves. ReadCommandLineArgs has
    // already absolutized the project path, so the pivot doesn't strand it.
    //
    // W1: For DLL editor builds the exe lives several directories deep under
    // Standalone/Build/Windows/x64/<config>/, so the old "pivot to exe dir"
    // fallback didn't help — Engine/Assets was still unreachable. SYS_GetPolyphasePath()
    // walks back from the exe to find the engine root (looks for Engine/Source/Engine/Engine.h
    // and similar markers); use that as the primary pivot target, falling back
    // to the exe dir for compatibility with whatever the previous behavior was.
    if (!SYS_DoesFileExist("Engine/Assets/Fonts/F_InterRegular18.ttf", false))
    {
        const char* kAssetMarker = "Engine/Assets/Fonts/F_InterRegular18.ttf";
        bool pivoted = false;

        std::string polyphaseRoot = SYS_GetPolyphasePath();
        if (!polyphaseRoot.empty() &&
            SYS_DoesFileExist((polyphaseRoot + kAssetMarker).c_str(), false))
        {
            SYS_SetWorkingDirectory(polyphaseRoot);
            pivoted = true;
        }

        // W1: For DLL editor builds the exe lives several dirs below the engine root
        // (Standalone/Build/Windows/x64/<config>/), so SYS_GetPolyphasePath's
        // "look in exe dir" heuristic doesn't find Engine/. Walk up from the exe
        // directory checking each ancestor for the marker asset before giving up.
        if (!pivoted)
        {
            std::string exePath = SYS_GetExecutablePath();
            size_t lastSlash = exePath.find_last_of("\\/");
            std::string dir = (lastSlash != std::string::npos)
                                  ? exePath.substr(0, lastSlash)
                                  : std::string(".");
            for (int hops = 0; hops < 8 && !pivoted; ++hops)
            {
                if (SYS_DoesFileExist((dir + "/" + kAssetMarker).c_str(), false))
                {
                    SYS_SetWorkingDirectory(dir);
                    pivoted = true;
                    break;
                }
                size_t up = dir.find_last_of("\\/");
                if (up == std::string::npos) break;
                dir = dir.substr(0, up);
            }
        }

        if (!pivoted)
        {
            // Last-resort: pivot to the exe dir so at least the binary's own
            // side-by-side assets are reachable (preserves the previous fallback
            // behavior for setups where engine assets just don't exist anywhere
            // walkable from the exe).
            std::string exePath = SYS_GetExecutablePath();
            size_t lastSlash = exePath.find_last_of("\\/");
            if (lastSlash != std::string::npos)
            {
                SYS_SetWorkingDirectory(exePath.substr(0, lastSlash));
            }
        }
    }

    {
        EngineConfig* mutableConfig = GetMutableEngineConfig();
        // W1: route through OctGameHooks so this works inside the editor DLL too.
        const OctGameHooks& hooks = GetOctHooks();
        if (hooks.preInitialize) hooks.preInitialize(*mutableConfig);
    }

    ReadEngineConfig();

#if PLATFORM_MAC
    // Finder / Dock launches carry no shell environment: no VULKAN_SDK, no
    // Homebrew on PATH, no ICD manifest. Fill those in from the preference or
    // the newest ~/VulkanSDK install so the loader finds MoltenVK and the
    // child make/glslc/cmake processes the editor spawns still work.
    SetupMacToolchainEnvironment();

    // The engine works in backing pixels, so on a Retina display the UI would
    // render at half size. Default the interface scale to the display scale
    // unless Config.ini pinned one.
    {
        EngineConfig* mutableConfig = GetMutableEngineConfig();
        float displayScale = SYS_GetDisplayScale();
        if (!mutableConfig->mEditorInterfaceScaleExplicit && displayScale > 1.0f)
        {
            mutableConfig->mEditorInterfaceScale = displayScale;
        }
    }
#endif

    Initialize();

#if PLATFORM_WINDOWS
    // Must run before anything looks at Standalone.vcxproj (headless BuildData, interactive
    // packaging, etc). No-op on a clean install — only acts when the last run crashed.
    SelfHealStandaloneIfCrashed();
#endif

    const EngineConfig* engineConfig = GetEngineConfig();

    // Headless build mode - minimal initialization, run build, and exit
    if (IsHeadless())
    {
        LogDebug("Headless mode: Starting");
        LogDebug("Headless mode: Project path = %s", engineConfig->mProjectPath.c_str());

        // -serve: a long-running service that loads native addons and serves
        // ControllerServer's REST API, as opposed to the one-shot -build cook
        // below. Split out early because the two share almost nothing past
        // ActionManager::Create()/BuildCache::Create() -- the service needs
        // addons, EditorState and a main loop that the cook path has no use for.
        if (IsHeadlessService())
        {
            LogDebug("Headless service: starting on port %d", engineConfig->mServicePort);

            ActionManager::Create();
            BuildCache::Create();
            EditorUIHookManager::Create();
            PreferencesManager::Create();
            NativeAddonManager::Create();
            AddonManager::Create();

            // Wire addon-registered EditorUIHooks (REST routes, node/asset
            // categories, ...) into the engine API addons receive in OnLoad --
            // same connection the interactive editor makes after these Creates.
            if (NativeAddonManager::Get() != nullptr && EditorUIHookManager::Get() != nullptr)
            {
                NativeAddonManager::Get()->GetEngineAPI()->editorUI = EditorUIHookManager::Get()->GetHooks();
            }

            if (engineConfig->mProjectPath != "")
            {
                // Loads native addons as a side effect (Engine.cpp's
                // ReloadAllNativeAddons gate allows this under
                // IsHeadlessService()), same ordering the interactive editor
                // relies on: addon node/asset types must register before any
                // scene deserializes.
                LoadProject(engineConfig->mProjectPath);

                if (ActionManager::Get()->CheckProjectNeedsUpgrade())
                {
                    LogDebug("Headless service: Auto-upgrading assets to new UUID format...");
                    ActionManager::Get()->UpgradeProject();
                }
            }
            else
            {
                LogError("Headless service: -serve requires -project <path>");
            }

            // EditorState::Init() only constructs an editor camera, viewports
            // and the paint/sculpt managers -- every GFX call it reaches is
            // IsHeadless()-guarded (see Graphics_Vulkan.cpp), so it's safe with
            // no renderer. It's what makes GetEditorState()->GetAssetDirectory()
            // and OpenEditScene's GetEditorCamera() non-null for any addon
            // route that touches them.
            GetEditorState()->Init();

            // Plain LoadProject() above leaves GetAssetDirectory() null (only
            // ActionManager::OpenProject or the asset browser populate it),
            // and a null AssetDir* makes RegisterAsset produce an empty mPath
            // -- assets would register in memory and never reach disk. Fix it
            // up explicitly rather than routing through the interactive-only
            // OpenProject.
            GetEditorState()->SetAssetDirectory(AssetManager::Get()->FindProjectDirectory(), false);

            ControllerServer::Create();
            ControllerServer::Get()->Start(engineConfig->mServicePort);
            LogDebug("Headless service: listening on port %d", engineConfig->mServicePort);

            bool running = true;
            while (running)
            {
                running = Update();
                if (!running)
                    break;

                if (NativeAddonManager::Get() != nullptr)
                {
                    const float deltaTime = GetAppClock()->DeltaTime();
                    NativeAddonManager::Get()->TickAsyncBuilds();
                    NativeAddonManager::Get()->TickEditorAllPlugins(deltaTime);
                }

                if (ControllerServer::Get() != nullptr)
                {
                    ControllerServer::Get()->Tick();
                }

                SYS_Sleep(4);
            }

            LogDebug("Headless service: shutting down");

            ControllerServer::Destroy();
            AddonManager::Destroy();
            NativeAddonManager::Destroy();
            PreferencesManager::Destroy();
            EditorUIHookManager::Destroy();
            BuildCache::Destroy();
            ActionManager::Destroy();
            Shutdown();
            return;
        }

        LogDebug("Headless mode: Build platform = %d", (int)engineConfig->mBuildPlatform);

        ActionManager::Create();
        BuildCache::Create();
        // The build-target registry (built-in packagers such as the 3DS CIA
        // target) lives on the hook manager. Creating it here is cheap and
        // lets `-build <targetId>` resolve; addon-provided targets are not
        // loaded in headless mode.
        EditorUIHookManager::Create();

        // Load project directly without editor state
        if (engineConfig->mProjectPath != "")
        {
            LoadProject(engineConfig->mProjectPath);

            // Check and auto-upgrade assets to new UUID format
            if (ActionManager::Get()->CheckProjectNeedsUpgrade())
            {
                LogDebug("Headless mode: Auto-upgrading assets to new UUID format...");
                ActionManager::Get()->UpgradeProject();
            }
        }

        // Pick up the project's saved build profile for the requested target so
        // headless/CI builds get the same target options (3DS title/icon, CIA
        // product code, banner, ...) and content flags as the editor would.
        // The headless BuildData path does not Reset() the build state, so
        // these survive into cook, compile and PostPackage.
        if (engineConfig->mProjectPath != "")
        {
            PackagingSettings::Create();
            PackagingSettings::Get()->LoadSettings();

            const BuildProfile* match = nullptr;
            for (const BuildProfile& profile : PackagingSettings::Get()->GetProfiles())
            {
                const bool targetMatch = !engineConfig->mBuildTargetId.empty()
                    ? (profile.mTargetId == engineConfig->mBuildTargetId)
                    : (profile.mTargetPlatform == engineConfig->mBuildPlatform &&
                       (profile.mTargetId.empty() ||
                        profile.mTargetId == BuiltInBuildTargets::IdForPlatform((int)engineConfig->mBuildPlatform)));
                if (targetMatch)
                {
                    match = &profile;
                    break;
                }
            }

            if (match != nullptr)
            {
                LogDebug("Headless mode: using build profile '%s' (%zu target option(s))",
                         match->mName.c_str(), match->mTargetOptions.size());
                ActionManager::Get()->GetBuildState().mTargetOptions = match->mTargetOptions;
                ActionManager::Get()->GetBuildState().mStaticContent = match->mStaticContent;
                ActionManager::Get()->GetBuildState().mContentPak = match->mContentPak;
            }
        }

        if (!engineConfig->mBuildTargetId.empty())
        {
            LogDebug("Headless mode: Building target %s (embedded=%d)",
                     engineConfig->mBuildTargetId.c_str(),
                     engineConfig->mBuildEmbedded ? 1 : 0);

            ActionManager::Get()->BuildData(engineConfig->mBuildTargetId, engineConfig->mBuildEmbedded);

            LogDebug("Headless mode: Build complete");
        }
        else if (engineConfig->mBuildPlatform != Platform::Count)
        {
            LogDebug("Headless mode: Building for %s (embedded=%d)",
                     GetPlatformString(engineConfig->mBuildPlatform),
                     engineConfig->mBuildEmbedded ? 1 : 0);

            ActionManager::Get()->BuildData(engineConfig->mBuildPlatform, engineConfig->mBuildEmbedded);

            LogDebug("Headless mode: Build complete");
        }
        else
        {
            LogError("Headless mode: No build platform specified. Use -build <platform|targetId>");
        }

        // Cleanup and exit
        PackagingSettings::Destroy();
        BuildCache::Destroy();
        EditorUIHookManager::Destroy();
        ActionManager::Destroy();
        Shutdown();
        return;
    }

    // Normal editor initialization
    GetEditorState()->Init();

    // Window already exists from Initialize() above. Apply last-session size/maximize
    // state if we have one — overrides Config.ini's WindowWidth/Height for the editor.
    RestoreEditorWindowState();

    ActionManager::Create();
    BuildCache::Create();
    InputManager::Create();
    InputMap::Create();
    EditorHotkeyMap::Create();
    GitService::Create();
    PlayerInputSystem::Create();
    InputPromptResolver::Create();
    PreferencesManager::Create();

    // Auto-start controller server if enabled in preferences (must be after PreferencesManager::Create)
    NetworkModule* netModule = NetworkModule::Get();
    if (engineConfig->mControllerServer)
    {
        // -controller wins over the preference.
        int controllerPort = engineConfig->mControllerPort;
        if (controllerPort <= 0)
        {
            controllerPort = netModule ? netModule->GetPort() : engineConfig->mServicePort;
        }
        ControllerServer::Get()->Start(controllerPort);
        if (netModule)
        {
            ControllerServer::Get()->SetLogRequests(netModule->GetLogRequests());
        }
    }
    else if (netModule && netModule->GetControllerServerEnabled())
    {
        ControllerServer::Get()->Start(netModule->GetPort());
        ControllerServer::Get()->SetLogRequests(netModule->GetLogRequests());
    }

    TemplateManager::Create();
    AddonManager::Create();
    EditorUIHookManager::Create();
    NativeAddonManager::Create();
    AutoUpdater::Create();

    // Connect EditorUIHooks to NativeAddonManager's engine API
    if (NativeAddonManager::Get() && EditorUIHookManager::Get())
    {
        NativeAddonManager::Get()->GetEngineAPI()->editorUI = EditorUIHookManager::Get()->GetHooks();
    }

    InitializeGrid();

    // Tier-3 addon-recovery handoff. The prior editor process spawned us with
    // --addon-recovery=<pid> and dropped a sentinel JSON describing the
    // project to reopen. Run the kill-and-wipe sequence BEFORE any
    // OpenProject so the rebuild that follows hits a fully clean tree —
    // even if the prior editor never managed to release the .pdb.
    //
    // GetEngineConfig() returns a const view of the singleton; we need to
    // patch mProjectPath / clear mAddonRecoveryOldPid here so cast it away.
    // No other concurrent reader exists this early in EditorMain.
    EngineConfig* mutableEngineConfig = const_cast<EngineConfig*>(engineConfig);
    if (mutableEngineConfig->mAddonRecoveryOldPid != 0)
    {
        const uint64_t oldPid = mutableEngineConfig->mAddonRecoveryOldPid;
        LogWarning("Addon-recovery startup: prior PID=%llu",
                   (unsigned long long)oldPid);

        // Look up the sentinel JSON: same path the spawner wrote it to.
        std::string sentinelDir;
#if PLATFORM_WINDOWS
        const char* appData = std::getenv("LOCALAPPDATA");
        if (appData != nullptr && *appData != 0)
        {
            sentinelDir = std::string(appData) + "\\Polyphase\\";
            for (char& c : sentinelDir) { if (c == '/') c = '\\'; }
        }
        else
        {
            sentinelDir = SYS_GetAbsolutePath("./");
        }
#elif PLATFORM_MAC
        const char* home = std::getenv("HOME");
        if (home != nullptr && *home != 0)
        {
            sentinelDir = std::string(home) + "/Library/Application Support/Polyphase/";
        }
        else
        {
            sentinelDir = SYS_GetAbsolutePath("./");
        }
#elif PLATFORM_LINUX
        const char* home = std::getenv("HOME");
        if (home != nullptr && *home != 0)
        {
            sentinelDir = std::string(home) + "/.local/share/Polyphase/";
        }
        else
        {
            sentinelDir = SYS_GetAbsolutePath("./");
        }
#else
        sentinelDir = SYS_GetAbsolutePath("./");
#endif
        char sentinelName[64];
        snprintf(sentinelName, sizeof(sentinelName),
                 "addon-recovery-%llu.json",
                 (unsigned long long)oldPid);
        std::string sentinelPath = sentinelDir + sentinelName;

        // If we don't yet have a project path (argv was mangled), pull one
        // from the sentinel — that's why we wrote it.
        std::string projectFromSentinel;
        std::string reason;
        {
            rapidjson::Document doc;
            if (JsonSettings::LoadFromFile(sentinelPath, doc) && doc.IsObject())
            {
                projectFromSentinel = JsonSettings::GetString(doc, "projectPath", "");
                reason = JsonSettings::GetString(doc, "reason", "");
                LogWarning("Addon-recovery: sentinel %s  reason='%s'",
                           sentinelPath.c_str(), reason.c_str());
            }
            else
            {
                LogWarning("Addon-recovery: sentinel missing (%s) — proceeding "
                           "with argv-supplied path only.", sentinelPath.c_str());
            }
        }
        if (mutableEngineConfig->mProjectPath.empty() && !projectFromSentinel.empty())
        {
            mutableEngineConfig->mProjectPath = projectFromSentinel;
        }

        // Mop up the off-process lock holders the prior editor couldn't
        // shake. The prior editor's Job Object died with the process — but
        // mspdbsrv has a habit of detaching from its parent in subtle ways,
        // so kill by image name to be safe.
        LogWarning("Addon-recovery: terminating mspdbsrv / link / mspdbcmf...");
#if PLATFORM_WINDOWS
        SYS_KillProcessByName("mspdbsrv.exe");
        SYS_KillProcessByName("mspdbcmf.exe");
        SYS_KillProcessByName("link.exe");
#endif
        SYS_Sleep(1000);

        // Wipe both Intermediate trees for the project. This is the action
        // Tier 1 and Tier 2 couldn't pull off; the locked files are now
        // releasable because the old editor is gone and we've reaped its
        // build child processes.
        if (!mutableEngineConfig->mProjectPath.empty())
        {
            const std::string& pp = mutableEngineConfig->mProjectPath;
            std::string projectDir = pp.substr(0, pp.find_last_of("/\\") + 1);
            std::string pluginsDir = projectDir + "Intermediate/Plugins/";
            std::string cacheDir   = projectDir + "Intermediate/PluginsCache/";
            LogWarning("Addon-recovery: rmdir %s", pluginsDir.c_str());
            SYS_RemoveDirectory(pluginsDir.c_str());
            LogWarning("Addon-recovery: rmdir %s", cacheDir.c_str());
            SYS_RemoveDirectory(cacheDir.c_str());
        }

        // Sentinel served its purpose; drop it so a future crash doesn't
        // accidentally re-trigger the recovery sweep without an explicit
        // request from the user.
        SYS_RemoveFile(sentinelPath.c_str());
        mutableEngineConfig->mAddonRecoveryOldPid = 0;
        LogWarning("Addon-recovery: cleanup complete — opening project clean.");
    }

    if (engineConfig->mProjectPath != "")
    {
        // Clear the project path so we don't overwrite the EditorProject.sav file with default data.
        // This would have been set earlier in Initialize() to ensure that shader cache is loaded correctly.
        // TODO: Seems like we don't need to be storing shader cache in project folder when running the editor?
        GetEngineState()->mProjectName = "";
        GetEngineState()->mProjectPath = "";
        GetEngineState()->mProjectDirectory = "";

        ActionManager::Get()->OpenProject(engineConfig->mProjectPath.c_str());

        if (PlayerInputSystem::Get() != nullptr)
        {
            PlayerInputSystem::Get()->LoadProjectActions();
        }
    }

    // Spawn starting scene if a default wasn't loaded
    if (GetEditorState()->GetEditScene() == nullptr)
    {
        GetEditorState()->OpenEditScene(nullptr);
        GetWorld(0)->SpawnNode<TestSpinner>();
    }

    // Show Project Select window if no project is loaded
    if (GetEngineState()->mProjectPath.empty())
    {
        GetProjectSelectWindow()->Open();
    }

    // Fire OnEditorReady on all loaded plugins
    if (NativeAddonManager::Get() != nullptr)
    {
        NativeAddonManager::Get()->CallOnEditorReady();
    }

    Renderer::Get()->EnableConsole(true);
    Renderer::Get()->EnableStatsOverlay(false);

    GeneralModule* generalModule = static_cast<GeneralModule*>(
        PreferencesManager::Get()->FindModule("General"));
    if (generalModule != nullptr && generalModule->GetCheckBuildDepsOnStartup())
    {
        GetBuildDependencyWindow()->RunChecks();
        if (GetBuildDependencyWindow()->HasMissing())
        {
            GetBuildDependencyWindow()->Open();
        }
    }

    // Check for updates on startup if enabled
    UpdatesModule* updatesModule = UpdatesModule::Get();
    if (updatesModule && updatesModule->GetCheckOnStartup() && HttpClient::IsAvailable())
    {
        // Check if enough time has passed since last check
        int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        int64_t lastCheck = updatesModule->GetLastCheckTime();
        int64_t intervalNs = (int64_t)updatesModule->GetCheckIntervalHours() * 3600LL * 1000000000LL;

        if (lastCheck == 0 || (now - lastCheck) > intervalNs)
        {
            AutoUpdater::Get()->CheckForUpdates(false);
        }
    }

    bool ret = true;

    while (ret)
    {
        InputManager::Get()->Update();
        ActionManager::Get()->Update();
        AutoUpdater::Get()->Update();
        GitService::Get()->Update();

        bool playInEditor = GetEditorState()->mPlayInEditor;

        if (playInEditor)
        {
            // W1: route through OctGameHooks (see Engine.h).
            const OctGameHooks& hooks = GetOctHooks();
            if (hooks.preUpdate) hooks.preUpdate();
        }

        ret = Update();

        // Tick native addon plugins
        if (NativeAddonManager::Get() != nullptr)
        {
            float deltaTime = GetAppClock()->DeltaTime();

            // Drive any in-flight async addon builds (worker thread →
            // main-thread finalize → MOD_Load + register types).
            NativeAddonManager::Get()->TickAsyncBuilds();

            // TickEditor runs every frame in editor (regardless of play state)
            NativeAddonManager::Get()->TickEditorAllPlugins(deltaTime);

            // Tick only runs during gameplay (Play In Editor)
            if (playInEditor)
            {
                NativeAddonManager::Get()->TickAllPlugins(deltaTime);
            }
        }

        // Tick profiling window to record frame time history
        GetProfilingWindow()->Tick();

        // Tick CLI terminal panel: drains output buffer and advances session state
        GetTerminalPanel()->Tick();

        // Deferred dispatcher for long-running editor ops. Each worker now
        // wraps itself in EditorProgress::Begin()/End() which pumps editor
        // frames during the work so the modal animates instead of freezing.
        // The two-frame pre-roll counter is gone -- Begin() itself pumps a
        // couple of frames to let the popup open and lay out before the
        // blocking work starts. Only run one op per frame so the progress
        // modal from one doesn't bleed into the next.
        {
            EditorState* es = GetEditorState();
            if (es->mEndPieAtEndOfFrame)
            {
                es->EndPlayInEditor();
            }
            else if (es->mBeginPieAtEndOfFrame)
            {
                es->BeginPlayInEditor();
            }
            else if (es->mSaveSceneAtEndOfFrame)
            {
                es->mSaveSceneAtEndOfFrame = false;
                ActionManager::Get()->SaveScene(es->mRequestSaveSceneAs);
                es->mRequestSaveSceneAs = false;
            }
            else if (es->mSaveSelectedAssetAtEndOfFrame)
            {
                es->mSaveSelectedAssetAtEndOfFrame = false;
                ActionManager::Get()->SaveSelectedAsset();
            }
            else if (es->mResaveAllAtEndOfFrame)
            {
                es->mResaveAllAtEndOfFrame = false;
                ActionManager::Get()->ResaveAllAssets();
            }
            else if (es->mSaveAllDirtyAtEndOfFrame)
            {
                es->mSaveAllDirtyAtEndOfFrame = false;
                ActionManager::Get()->SaveAllDirty();
            }
            else if (es->mBakeOcclusionAtEndOfFrame)
            {
                es->mBakeOcclusionAtEndOfFrame = false;
                OcclusionBaker::BakeCurrentScene();
            }
            else if (es->mClearOcclusionAtEndOfFrame)
            {
                es->mClearOcclusionAtEndOfFrame = false;
                OcclusionBaker::ClearCurrentScene();
            }
            else if (es->mReloadScriptsAtEndOfFrame)
            {
                es->mReloadScriptsAtEndOfFrame = false;
                ::ReloadAllScripts();
            }
            else if (es->mOpenProjectAtEndOfFrame)
            {
                es->mOpenProjectAtEndOfFrame = false;
                std::string p = es->mPendingOpenProjectPath;
                es->mPendingOpenProjectPath.clear();
                ActionManager::Get()->OpenProject(p.empty() ? nullptr : p.c_str());
            }
            else if (es->mCloseProjectAtEndOfFrame)
            {
                es->mCloseProjectAtEndOfFrame = false;
                ActionManager::Get()->CloseProject();
            }
            else if (es->mAddonRecoveryAtEndOfFrame)
            {
                es->mAddonRecoveryAtEndOfFrame = false;
                std::string r = es->mPendingAddonRecoveryReason;
                es->mPendingAddonRecoveryReason.clear();
                ActionManager::Get()->RecoverFromStuckAddons(r.c_str());
            }
            else if (es->mEditorRestartAtEndOfFrame)
            {
                es->mEditorRestartAtEndOfFrame = false;
                std::string r = es->mPendingEditorRestartReason;
                es->mPendingEditorRestartReason.clear();
                ActionManager::Get()->RestartEditorForAddonRecovery(r.c_str());
            }
            else if (es->mInstallAddonsAtEndOfFrame)
            {
                es->mInstallAddonsAtEndOfFrame = false;
                GetAddonsWindow()->ProcessPendingInstalls();
            }
            else if (es->mUninstallAddonsAtEndOfFrame)
            {
                es->mUninstallAddonsAtEndOfFrame = false;
                GetAddonsWindow()->ProcessPendingUninstalls();
            }
            else if (es->mCheckAddonUpdatesAtEndOfFrame)
            {
                es->mCheckAddonUpdatesAtEndOfFrame = false;
                GetAddonsWindow()->ProcessPendingUpdateCheck();
            }
            else if (es->mImportAssetsAtEndOfFrame)
            {
                es->mImportAssetsAtEndOfFrame = false;
                ActionManager::Get()->ImportPendingAssets();
            }
            else if (es->mOpenSceneAtEndOfFrame)
            {
                es->mOpenSceneAtEndOfFrame = false;
                AssetStub* stub = es->mPendingOpenSceneStub;
                es->mPendingOpenSceneStub = nullptr;
                if (stub != nullptr)
                {
                    // Ensure the asset is loaded, then open it via the
                    // Scene* overload so OpenScene's progress modal wraps
                    // the (potentially heavy) Instantiate.
                    AssetManager::Get()->LoadAsset(*stub);
                    if (stub->mAsset != nullptr && stub->mType == Scene::GetStaticType())
                    {
                        ActionManager::Get()->OpenScene((Scene*)stub->mAsset);
                    }
                    else
                    {
                        LogWarning("OpenScene dispatch: stub '%s' is not a Scene", stub->mName.c_str());
                    }
                }
                else
                {
                    // Pop the OS file dialog and load whatever the user picks.
                    ActionManager::Get()->OpenScene();
                }
            }
        }

        // We are trying to quit, and haven't done the shutdown check yet
        if (!ret && !GetEditorState()->mShutdownUnsavedCheck)
        {
            GetEditorState()->mShutdownUnsavedCheck = true;
            if (EditorHasUnsavedWork())
            {
                // Need to wait on user response.
                ret = true;
                GetEngineState()->mQuit = false;

                EditorGuardUnsaved("quitting",
                    []()
                    {
                        GetEditorState()->mShutdownUnsavedCheck = true;
                        GetEngineState()->mQuit = true;
                    },
                    []()
                    {
                        GetEditorState()->mShutdownUnsavedCheck = false;
                        GetEngineState()->mQuit = false;
                    });
            }
        }

        if (playInEditor)
        {
            // W1: route through OctGameHooks (see Engine.h).
            const OctGameHooks& hooks = GetOctHooks();
            if (hooks.postUpdate) hooks.postUpdate();
        }
    }

    // A normal exit: the crash-recovery copies of open scenes are done with.
    Autosave::OnProjectClosing();

    // Fire OnEditorShutdown before cleanup
    if (EditorUIHookManager::Get() != nullptr)
    {
        EditorUIHookManager::Get()->FireOnEditorShutdown();
    }

    // Capture window size/maximize state before Shutdown() destroys the OS window.
    SaveEditorWindowState();

    GitService::Destroy();
    AutoUpdater::Destroy();
    // NOTE: NativeAddonManager::Destroy() is sandwiched between Shutdown() and
    // EditorUIHookManager::Destroy() to satisfy two ordering constraints:
    //   (A) Worlds must be destroyed BEFORE addon DLLs are unloaded — scene nodes
    //       whose type came from an addon (e.g. VideoPlayer3D) have vtables in the
    //       addon DLL; freeing the DLL first leaves dangling vtables and ~Node crashes.
    //   (B) EditorUIHookManager must outlive addon unload — each addon's OnUnload()
    //       calls hooks->RemoveAllHooks(hookId), and UnloadNativeAddon itself also
    //       does the same on the way out. Both dereference the editorUI pointer that
    //       points into EditorUIHookManager's mHooks struct.
    AddonManager::Destroy();
    TemplateManager::Destroy();
    BuildCache::Destroy();
    PreferencesManager::Destroy();
    InputPromptResolver::Destroy();
    PlayerInputSystem::Destroy();
    InputMap::Destroy();
    GetEditorState()->Shutdown();
    // EditorHotkeyMap outlives EditorState::Shutdown because Shutdown may call
    // EndPlayInEditor, which pumps ImGui frames via EditorProgress that in turn
    // exercise DrawMainMenuBar's EditorHotkeyMap::Get()->IsActionJustTriggered.
    EditorHotkeyMap::Destroy();
    Shutdown();
    // Worlds/nodes destroyed and Lua state closed — safe to FreeLibrary addon DLLs.
    NativeAddonManager::Destroy();
    // Addons are gone, no one will dereference editorUI any more.
    EditorUIHookManager::Destroy();
}

#endif
