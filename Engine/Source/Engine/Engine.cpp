#include <stdio.h>

#include "Gizmos.h"
#include "Renderer.h"
#include "World.h"
#include "LoadingMenu.h"
#include "InputDevices.h"
#include "Input/PlayerInputSystem.h"
#include "Input/InputPromptResolver.h"
#include "Engine.h"
#include "Log.h"
#include "Script.h"
#include "Utils/Sha256.h"
#if EDITOR
#include "LuaDebugger/LuaDebugger.h"

#if EDITOR
#include "Editor/Addons/NativeAddonManager.h"
#include "Editor/EditorImgui.h"
#endif
#endif
#include "Assets/Scene.h"
#include "Assets/Timeline.h"
#include "Assets/NodeGraphAsset.h"
#include "Assets/TinyLLMAsset.h"
#include "Assets/TinyLLMTokenizerAsset.h"
#include "TinyLLMManager.h"
#include "TweenManager.h"
#include "Timeline/TimelineTrack.h"
#include "Timeline/TimelineClip.h"
#include "Timeline/Tracks/TransformTrack.h"
#include "Timeline/Tracks/TransformClip.h"
#include "Timeline/Tracks/AudioTrack.h"
#include "Timeline/Tracks/AudioClip.h"
#include "Timeline/Tracks/AnimationTrack.h"
#include "Timeline/Tracks/AnimationClip.h"
#include "Timeline/Tracks/ScriptValueTrack.h"
#include "Timeline/Tracks/ScriptValueClip.h"
#include "Timeline/Tracks/ActivateTrack.h"
#include "Timeline/Tracks/ActivateClip.h"
#include "Timeline/Tracks/FunctionCallTrack.h"
#include "Timeline/Tracks/FunctionCallClip.h"
#include "Nodes/TimelinePlayer.h"
#include "Nodes/NodeGraphPlayer.h"
#include "AssetManager.h"
#include "ContentPak.h"
#include "NetworkManager.h"
#include "Network/Http/HttpClient.h"
#include "Network/WebSocketClient.h"
#include "SerialManager.h"
#include "BluetoothManager.h"
#include "WindowManager.h"
#include "ToolTipManager.h"
#include "AudioManager.h"
#include "Constants.h"
#include "Utilities.h"
#include "Profiler.h"
#include "Maths.h"
#include "ScriptAutoReg.h"
#include "ScriptFunc.h"
#include "TimerManager.h"
#include "SignalBus.h"
#include "Nodes/Widgets/Button.h"
#include "FileWatcher.h"
#include "ScriptUtils.h"

#include "System/System.h"
#include "Graphics/Graphics.h"
#include "Input/Input.h"
#include "Audio/Audio.h"
#include "Plugins/RuntimePluginManager.h"
#include "NodeGraph/GraphDomainManager.h"
#include "NodeGraph/Domains/MaterialDomain.h"
#include "NodeGraph/Domains/ShaderDomain.h"
#include "NodeGraph/Domains/ProceduralDomain.h"
#include "NodeGraph/Domains/AnimationDomain.h"
#include "NodeGraph/Domains/FSMDomain.h"
#include "NodeGraph/Domains/SceneGraphDomain.h"

#if PLATFORM_WINDOWS
// I think this is needed for the WinMain parameters
#include <Windows.h>
#endif

#define OCT_LUA_DEBUGGING (PLATFORM_WINDOWS)

#if OCT_LUA_DEBUGGING
#include "LuaSocket/luasocket.h"
#endif

#if EDITOR
#include "EditorState.h"
#include "CSharp/CSharpManager.h"
#include <chrono>
#include "EditorImgui.h"
#include "FileDropImport/FileDropImportModal.h"
#include "EditorUIHookManager.h"
#include "TutorialRecorder/UiAutomation.h"
#include "SecondScreenPreview/SecondScreenPreview.h"
#include "GamePreview/GamePreview.h"

// Located in Editor/EditorMain.cpp
void EditorMain(int32_t argc, char** argv);
#endif

static EngineState sEngineState;
static EngineConfig sEngineConfig;

static std::vector<World*> sWorlds;
static Clock sClock;

// Default scene names to try when no explicit scene is specified
static std::vector<std::string> sDefaultSceneNames = {
    "SC_Default",
    "SC_Main",
    "SC_MainMenu"
};

const std::vector<std::string>& GetDefaultSceneNames()
{
    return sDefaultSceneNames;
}

void SetDefaultSceneNames(const std::vector<std::string>& names)
{
    sDefaultSceneNames = names;
}

#if EDITOR
// Debounced C# transpile request: a burst of .cs saves (IDE "save all") should
// trigger exactly one transpiler run. Serviced in Update() right after the
// watcher pump; <= 0 means idle. Uses raw chrono so it works before worlds exist.
static std::chrono::steady_clock::time_point sCSharpTranspileDeadline{};
static bool sCSharpTranspilePending = false;
#endif

// File watcher callback for script hot-reloading
void OnScriptFileChanged(const FileChangeEvent& event)
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    if (projectDir.empty())
    {
        return;
    }

#if EDITOR
    // C# source changed → schedule a transpile (any action, including deletes —
    // the tool also removes orphaned generated .lua). The transpiler rewrites
    // only content-changed .lua files, and THOSE events drive the normal
    // per-file Lua hot reload below.
    if (event.filePath.size() > 3 &&
        event.filePath.compare(event.filePath.size() - 3, 3, ".cs") == 0)
    {
        if (GetEngineConfig()->mCSharpScripting)
        {
            sCSharpTranspilePending = true;
            sCSharpTranspileDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        }
        return;
    }
#endif

    if (event.action != FileAction::Modified && event.action != FileAction::Added)
    {
        return;
    }

    // Normalize incoming path to forward slashes once — mProjectDirectory is derived
    // from whatever separators the .octp path arrived with, and the script bookkeeping
    // is forward-slash only.
    std::string evPath = event.filePath;
    for (size_t i = 0; i < evPath.length(); ++i)
    {
        if (evPath[i] == '\\') evPath[i] = '/';
    }

    std::string projectDirFwd = projectDir;
    for (size_t i = 0; i < projectDirFwd.length(); ++i)
    {
        if (projectDirFwd[i] == '\\') projectDirFwd[i] = '/';
    }

    // Resolve the watched path to the "Packages/<addonName>/<sub>/Foo.lua" /
    // "<sub>/Foo.lua" form Script components serialize, so we can both reload
    // the right entry in ScriptUtils and match it against live Script nodes.
    std::string scriptDir = projectDirFwd + "Scripts/";
    std::string packagesDir = projectDirFwd + "Packages/";
    std::string relativePath;

    if (evPath.find(scriptDir) == 0)
    {
        relativePath = evPath.substr(scriptDir.length());
    }
    else if (evPath.find(packagesDir) == 0)
    {
        // <projectDir>/Packages/<addonName>/Scripts/<sub>/Foo.lua →
        // Packages/<addonName>/<sub>/Foo.lua
        std::string afterPackages = evPath.substr(packagesDir.length());
        size_t firstSlash = afterPackages.find('/');
        if (firstSlash == std::string::npos)
        {
            return;
        }
        std::string addonName = afterPackages.substr(0, firstSlash);
        std::string rest = afterPackages.substr(firstSlash + 1);
        const std::string scriptsPrefix = "Scripts/";
        if (rest.find(scriptsPrefix) != 0)
        {
            return; // Edit was in Assets/, Source/, etc. — not our concern.
        }
        relativePath = "Packages/" + addonName + "/" + rest.substr(scriptsPrefix.length());
    }
    else
    {
        return;
    }

    // Same exclusion the reload-all sweep uses: a save on a one-shot boot
    // script must not re-execute it. StartLuaPanda.lua in particular would
    // reopen the debugger socket and take the Lua hook away from LuaDebugger
    // for the rest of the session.
    if (ScriptUtils::IsReloadExcludedScript(relativePath))
    {
        LogDebug("Skipping hot-reload of boot script: %s", relativePath.c_str());
        return;
    }

    // Find all script instances using this file and save their properties
    std::vector<Script*> affectedScripts;
    std::vector<std::vector<Property>> scriptProps;
    std::vector<Node*> nodes;

    for (uint32_t i = 0; i < sWorlds.size(); ++i)
    {
        sWorlds[i]->GatherNodes(nodes);
    }

    for (uint32_t i = 0; i < nodes.size(); ++i)
    {
        Script* script = nodes[i]->GetScript();
        if (script != nullptr)
        {
            // if string doesnt end with .lua, add it for comparison
            std::string scriptFileName = script->GetFile();
            if (scriptFileName.length() > 4
                && scriptFileName.substr(scriptFileName.length() - 4) != ".lua")
            {
                scriptFileName += ".lua";
            }
            if (scriptFileName == relativePath)
            {
                affectedScripts.push_back(script);
                scriptProps.push_back(script->GetScriptProperties());
            }
        }
    }
    // Reload the specific script file
    if (ScriptUtils::ReloadScriptFile(relativePath))
    {
        // Restart affected script instances from any nodes running in play mode
        for (uint32_t i = 0; i < affectedScripts.size(); ++i)
        {
            affectedScripts[i]->RestartScript();
            affectedScripts[i]->SetScriptProperties(scriptProps[i]);
        }
    }
    else
    {
        LogWarning("Failed to hot-reload script: %s", relativePath.c_str());
    }
}

void ForceLinkage()
{
    // W1: Keeps OctHookAutoRegister.obj from being GC'd by the static linker.
    // The TU's only contents are namespace-scoped static initializers, which
    // the linker doesn't see as referenced — without this call the auto-register
    // never runs and GetOctHooks() returns an empty struct.
    FORCE_LINK_CALL(OctHookAutoRegister);

    // Sha256 (Engine/Utils/Sha256.h) is POLYPHASE_API but has no Node/Asset
    // registration of its own, so FORCE_LINK_CALL doesn't apply -- its only
    // in-engine caller today is EngineRuntimeValidator.cpp, whose own call
    // chain isn't reachable from every build config. Standalone.exe exports
    // symbols for native addons to link against directly (this is where
    // com.polyphase.format.io.glb's PlatformBundler hit LNK2019 for
    // Sha256::HashHex), and MSVC only pulls an .obj out of a static library
    // into the final exe if something already-linked references it -- so
    // without a real call here, Sha256.obj gets silently dropped and the
    // export never exists for addons to import, regardless of the
    // POLYPHASE_API marking. This keeps it linked unconditionally.
    {
        const uint8_t forceLinkSha256Dummy = 0;
        (void)Sha256::HashHex(&forceLinkSha256Dummy, 1);
    }

    // Node Types
    FORCE_LINK_CALL(Node);
    FORCE_LINK_CALL(Node3D);
    FORCE_LINK_CALL(Audio3D);
    FORCE_LINK_CALL(Box3D);
    FORCE_LINK_CALL(Camera3D);
    FORCE_LINK_CALL(DirectionalLight3D);
    FORCE_LINK_CALL(Particle3D);
    FORCE_LINK_CALL(PointLight3D);
    FORCE_LINK_CALL(SpotLight3D);
    FORCE_LINK_CALL(SkeletalMesh3D);
    FORCE_LINK_CALL(Sphere3D);
    FORCE_LINK_CALL(StaticMesh3D);
    FORCE_LINK_CALL(Skybox3D);
    FORCE_LINK_CALL(Capsule3D);
    FORCE_LINK_CALL(ShadowMesh3D);
    FORCE_LINK_CALL(TextMesh3D);
    FORCE_LINK_CALL(Voxel3D);
    FORCE_LINK_CALL(Terrain3D);
    FORCE_LINK_CALL(TileMap2D);
    FORCE_LINK_CALL(InstancedMesh3D);
    FORCE_LINK_CALL(TimelinePlayer);
    FORCE_LINK_CALL(NodeGraphPlayer);
    FORCE_LINK_CALL(PlayerInputRegistrar);
    FORCE_LINK_CALL(Spline3D);
    FORCE_LINK_CALL(NavMesh3D);
    FORCE_LINK_CALL(OcclusionArea3D);
    FORCE_LINK_CALL(SpriteAnimator);
    FORCE_LINK_CALL(AnimatedSprite3D);
    FORCE_LINK_CALL(TransformAnimationNode3D);
    FORCE_LINK_CALL(TransformAnimationWidget);

    // Asset Types
    FORCE_LINK_CALL(Scene);
    FORCE_LINK_CALL(Material);
    FORCE_LINK_CALL(MaterialBase);
    FORCE_LINK_CALL(MaterialInstance);
    FORCE_LINK_CALL(MaterialLite);
    FORCE_LINK_CALL(ParticleSystem);
    FORCE_LINK_CALL(ParticleSystemInstance);
    FORCE_LINK_CALL(SkeletalMesh);
    FORCE_LINK_CALL(SkeletalAnimationAsset);
    FORCE_LINK_CALL(HumanoidAvatarAsset);
    FORCE_LINK_CALL(BoneMaskAsset);
    FORCE_LINK_CALL(SoundWave);
    FORCE_LINK_CALL(SpriteAnimation);
    FORCE_LINK_CALL(StaticMesh);
    FORCE_LINK_CALL(Texture);
    FORCE_LINK_CALL(DataAsset);
    FORCE_LINK_CALL(InputPromptMap);
    FORCE_LINK_CALL(InputPromptStyle);
    FORCE_LINK_CALL(TileSet);
    FORCE_LINK_CALL(TileMap);
    FORCE_LINK_CALL(TinyLLMAsset);
    FORCE_LINK_CALL(TinyLLMTokenizerAsset);
    FORCE_LINK_CALL(Font);
    FORCE_LINK_CALL(UIDocument);
    FORCE_LINK_CALL(Timeline);
    FORCE_LINK_CALL(TimelineTrack);
    FORCE_LINK_CALL(TimelineClip);
    FORCE_LINK_CALL(TransformTrack);
    FORCE_LINK_CALL(TransformClip);
    FORCE_LINK_CALL(AudioTrack);
    FORCE_LINK_CALL(AudioClip);
    FORCE_LINK_CALL(AnimationTrack);
    FORCE_LINK_CALL(AnimationClip);
    FORCE_LINK_CALL(ScriptValueTrack);
    FORCE_LINK_CALL(ScriptValueClip);
    FORCE_LINK_CALL(ActivateTrack);
    FORCE_LINK_CALL(ActivateClip);
    FORCE_LINK_CALL(FunctionCallTrack);
    FORCE_LINK_CALL(FunctionCallClip);
    FORCE_LINK_CALL(TransformAnimationAsset);
    FORCE_LINK_CALL(TransformAnimationTrack);
    FORCE_LINK_CALL(TransformAnimationClip);

    // Node Graph Types
    FORCE_LINK_CALL(NodeGraphAsset);
    FORCE_LINK_CALL(MathNodes);
    FORCE_LINK_CALL(ValueNodes);
    FORCE_LINK_CALL(MaterialNodes);
    FORCE_LINK_CALL(ShaderNodes);
    FORCE_LINK_CALL(ProceduralNodes);
    FORCE_LINK_CALL(AnimationNodes);
    FORCE_LINK_CALL(FSMNodes);
    FORCE_LINK_CALL(SceneGraphNodes);
    FORCE_LINK_CALL(SerialGraphNodes);
    FORCE_LINK_CALL(InputNodes);
    FORCE_LINK_CALL(FunctionNodes);
    FORCE_LINK_CALL(GizmoNodes);
    FORCE_LINK_CALL(NavMeshNodes);

    // Widget Types
    FORCE_LINK_CALL(ArrayWidget);
    FORCE_LINK_CALL(Canvas);
    FORCE_LINK_CALL(Console);
    FORCE_LINK_CALL(Quad);
    FORCE_LINK_CALL(AnimatedWidget);
    FORCE_LINK_CALL(PolyRect);
    FORCE_LINK_CALL(Poly);
    FORCE_LINK_CALL(StatsOverlay);
    FORCE_LINK_CALL(Text);
    FORCE_LINK_CALL(Widget);
    FORCE_LINK_CALL(Button);
    FORCE_LINK_CALL(InputActionPrompt);
    FORCE_LINK_CALL(Slider);
    FORCE_LINK_CALL(InputField);
    FORCE_LINK_CALL(LineEdit);
    FORCE_LINK_CALL(CheckBox);
    FORCE_LINK_CALL(ProgressBar);
    FORCE_LINK_CALL(SpinBox);
    FORCE_LINK_CALL(ComboBox);
    FORCE_LINK_CALL(ScrollContainer);
    FORCE_LINK_CALL(Window);
    FORCE_LINK_CALL(DialogWindow);
    FORCE_LINK_CALL(ToolTipWidget);
    FORCE_LINK_CALL(ListViewWidget);
    FORCE_LINK_CALL(ListViewItemWidget);
}

Platform StringToPlatform(const char* str)
{
    if (strcmp(str, "Windows") == 0) return Platform::Windows;
    if (strcmp(str, "Linux") == 0) return Platform::Linux;
    if (strcmp(str, "Android") == 0) return Platform::Android;
    if (strcmp(str, "GameCube") == 0) return Platform::GameCube;
    if (strcmp(str, "Wii") == 0) return Platform::Wii;
    if (strcmp(str, "3DS") == 0) return Platform::N3DS;
    if (strcmp(str, "PSP") == 0) return Platform::Psp;
    if (strcmp(str, "Mac") == 0) return Platform::Mac;
    return Platform::Count;  // Invalid
}

// Effective headless mode requires BOTH -headless flag AND a project path.
// This allows -headless without -project to fall back to normal editor.
bool IsHeadless()
{
    return sEngineConfig.mHeadless && sEngineConfig.mProjectPath != "";
}

bool IsHeadlessService()
{
    return IsHeadless() && sEngineConfig.mHeadlessService;
}

void ReadCommandLineArgs(int32_t argc, char** argv)
{
    for (int32_t i = 0; i < argc; ++i)
    {
        // Positional .octp file or project directory (e.g. when the OS launches
        // Polyphase by double-clicking a .octp). Absolutize now — we may chdir
        // before this path is consumed.
        if (i > 0 && argv[i][0] != '-')
        {
            const char* arg = argv[i];
            size_t len = strlen(arg);

            bool looksLikeOctp = false;
            if (len > 5)
            {
                const char* tail = arg + len - 5;
                if (tail[0] == '.' &&
                    (tail[1] == 'o' || tail[1] == 'O') &&
                    (tail[2] == 'c' || tail[2] == 'C') &&
                    (tail[3] == 't' || tail[3] == 'T') &&
                    (tail[4] == 'p' || tail[4] == 'P'))
                {
                    looksLikeOctp = true;
                }
            }

            if (looksLikeOctp || DoesDirExist(arg))
            {
                sEngineConfig.mProjectPath = SYS_GetAbsolutePath(arg);
                continue;
            }
        }

        if (strcmp(argv[i], "-project") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            sEngineConfig.mProjectPath = argv[i + 1];
            ++i;
        }
        else if (strcmp(argv[i], "-level") == 0 || strcmp(argv[i], "-scene") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            sEngineConfig.mDefaultScene = argv[i + 1];
            ++i;
        }
        else if (strcmp(argv[i], "-res") == 0)
        {
            OCT_ASSERT(i + 2 < argc);
            int32_t width = atoi(argv[i + 1]);
            int32_t height = atoi(argv[i + 2]);

            width = glm::clamp<int32_t>(width, 100, 3840);
            height = glm::clamp<int32_t>(height, 100, 2160);

            sEngineConfig.mWindowWidth = width;
            sEngineConfig.mWindowHeight = height;
            i += 2;
        }
        else if (strcmp(argv[i], "-fullscreen") == 0)
        {
            sEngineConfig.mFullscreen = true;
        }
        else if (strcmp(argv[i], "-validate") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            int32_t validate = atoi(argv[i + 1]);
            sEngineConfig.mValidateGraphics = (validate != 0);
            ++i;
        }
        else if (strcmp(argv[i], "-packageForSteam") == 0)
        {
            sEngineConfig.mPackageForSteam = true;
        }
        else if (strcmp(argv[i], "-linearColorSpace") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            int32_t linear = atoi(argv[i + 1]);
            sEngineConfig.mLinearColorSpace = linear;
        }
        else if (strcmp(argv[i], "-headless") == 0)
        {
            sEngineConfig.mHeadless = true;
        }
        else if (strcmp(argv[i], "-serve") == 0)
        {
            // Implies -headless; a bare "-serve" with no project path still
            // falls back to the normal editor via IsHeadless()'s project-path
            // check, same as a bare "-headless" does.
            sEngineConfig.mHeadless = true;
            sEngineConfig.mHeadlessService = true;

            // Optional port, e.g. "-serve 8080". Distinguish it from the next
            // flag by checking it doesn't start with '-'.
            if (i + 1 < argc && argv[i + 1][0] != '-')
            {
                sEngineConfig.mServicePort = atoi(argv[i + 1]);
                ++i;
            }
        }
        else if (strcmp(argv[i], "-bind") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            sEngineConfig.mControllerBind = argv[i + 1];
            ++i;
        }
        else if (strcmp(argv[i], "-controller") == 0 || strcmp(argv[i], "-mcp") == 0)
        {
            sEngineConfig.mControllerServer = true;
            sEngineConfig.mMcpServer = sEngineConfig.mMcpServer || strcmp(argv[i], "-mcp") == 0;

            // Optional port, e.g. "-controller 8080", same form as -serve.
            if (i + 1 < argc && argv[i + 1][0] != '-')
            {
                sEngineConfig.mControllerPort = atoi(argv[i + 1]);
                ++i;
            }
        }
        else if (strcmp(argv[i], "-build") == 0)
        {
            OCT_ASSERT(i + 1 < argc);
            // Either a platform name (3DS, Wii, ...) or a registered build
            // target id (polyphase.n3ds.cia, polyphase.linux.rpm, ...). Target
            // ids are reverse-DNS, so a dot is the discriminator.
            if (strchr(argv[i + 1], '.') != nullptr)
            {
                sEngineConfig.mBuildTargetId = argv[i + 1];
            }
            else
            {
                sEngineConfig.mBuildPlatform = StringToPlatform(argv[i + 1]);
            }
            ++i;

            // Check for optional "embedded" argument
            if (i + 1 < argc && strcmp(argv[i + 1], "embedded") == 0)
            {
                sEngineConfig.mBuildEmbedded = true;
                ++i;
            }
        }
        // --addon-recovery=<pid> — Tier-3 entry. Set by RestartEditorForAddonRecovery
        // so the new editor knows to wipe Intermediate/Plugins / PluginsCache
        // before the first OpenProject.
        else if (strncmp(argv[i], "--addon-recovery=", 17) == 0)
        {
            const char* pidStr = argv[i] + 17;
            sEngineConfig.mAddonRecoveryOldPid =
                (uint64_t)strtoull(pidStr, nullptr, 10);
        }
        // --project=<path> — alternate spelling used by the Tier-3 spawn so
        // the new editor doesn't need both -project and a sentinel parse.
        // Spaces in the path are supported when the shell hands us a single
        // argv (the launcher uses CreateProcess with a quoted exe + args
        // string, which is then re-tokenised by CRT into a single argv slot
        // for the quoted path).
        else if (strncmp(argv[i], "--project=", 10) == 0)
        {
            const char* path = argv[i] + 10;
            sEngineConfig.mProjectPath = path;
        }
    }
}

static bool DirectoryExists(const std::string& path)
{
    DirEntry entry = { };
    SYS_OpenDirectory(path, entry);
    const bool valid = entry.mValid;
    SYS_CloseDirectory(entry);
    return valid;
}

std::string GetEngineContentDir(const char* subDir)
{
    // Shipped engine content normally sits next to the project folder, so
    // "Engine/<sub>" resolves against the working directory.
    //
    // Console packages are routinely deployed into a per-project folder instead
    // (an SD card holding several games has sd:/<Game>/ per title), which puts
    // Engine/ inside the project folder while the working directory stays at the
    // card root. The root-relative lookup then misses every engine asset and the
    // game boots with no default textures, materials or fonts -- so no UI.
    // Embedded builds hide this because engine assets live in the executable.
    std::string rootRelative = std::string("Engine/") + subDir;

    // Packed builds have no engine directory on disk at all -- the pak index is
    // keyed on the canonical root-relative form, so hand that back untouched.
    if (ContentPak::IsMounted())
    {
        return rootRelative;
    }

    if (DirectoryExists(rootRelative))
    {
        return rootRelative;
    }

    const std::string& projectDir = sEngineState.mProjectDirectory;

    if (!projectDir.empty())
    {
        std::string projectRelative = projectDir + "Engine/" + subDir;

        if (DirectoryExists(projectRelative))
        {
            LogDebug("Engine content resolved next to the project: %s", projectRelative.c_str());
            return projectRelative;
        }
    }

    return rootRelative;
}

bool Initialize()
{
    InitializeLog();

    CreateProfiler();
    SCOPED_STAT("Initialize");

    Renderer::Create();
    AssetManager::Create();
    NetworkManager::Create();
    SerialManager::Create();
    BluetoothManager::Create();
    WindowManager::Create();
    ToolTipManager::Create();
    TweenManager::Create();
    TinyLLMManager::Create();

#if EDITOR
    EditorImguiInit();
#endif

    Renderer* renderer = Renderer::Get();
    renderer->SetEngineState(&sEngineState);

    sEngineState.mWindowWidth = sEngineConfig.mWindowWidth;
    sEngineState.mWindowHeight = sEngineConfig.mWindowHeight;
    sEngineState.mProjectName = (sEngineConfig.mProjectName != "") ? sEngineConfig.mProjectName : DEFAULT_GAME_NAME;
    sEngineState.mGameCode = sEngineConfig.mGameCode;
    sEngineState.mVersion = sEngineConfig.mVersion;

    {
        SCOPED_STAT("SYS_Initialize");
        SYS_Initialize();
    }

    if (sEngineConfig.mWorkingDirectory != "")
    {
        SYS_SetWorkingDirectory(sEngineConfig.mWorkingDirectory);
    }
#if PLATFORM_DOLPHIN && !EDITOR
    else if (sEngineConfig.mProjectPath == "" && sEngineConfig.mProjectName != "")
    {
        // The project folder is looked up as <Name>/<Name>.octp from the working
        // directory. Dolphin and Swiss start us at the card root, but on hardware the
        // Homebrew Channel passes argv and libfat then starts us in the .dol's own
        // folder (sd:/apps/<app>/), so a project copied to the card root is missed and
        // the game boots with no assets at all. Accept it at a device root as well.
        const std::string name = sEngineConfig.mProjectName;
        const std::string local = name + "/" + name + ".octp";

        if (!SYS_DoesFileExist(local.c_str(), false))
        {
            const char* roots[] = { "sd:/", "usb:/", "carda:/", "cardb:/" };

            for (const char* root : roots)
            {
                if (SYS_DoesFileExist((std::string(root) + local).c_str(), false))
                {
                    LogDebug("Project found at %s%s (cwd %s)", root, name.c_str(),
                             SYS_GetCurrentDirectoryPath().c_str());
                    SYS_SetWorkingDirectory(root);
                    break;
                }
            }
        }
    }
#endif

    AssetManager::Get()->Initialize();

#if !EDITOR
    // Mount Content.pak before LoadProject, so asset discovery is already routed
    // through the archive by the time anything reads content. Root-relative
    // first, then beside the project -- the same two layouts GetEngineContentDir
    // handles, because console packages are routinely deployed into a per-project
    // folder on an SD card. No pak just leaves everything on the loose path.
    {
        bool mounted = ContentPak::Mount("Content.pak");

        if (!mounted && sEngineConfig.mProjectPath != "")
        {
            const std::string& projPath = sEngineConfig.mProjectPath;
            const std::string projDir = projPath.substr(0, projPath.find_last_of("/\\") + 1);
            mounted = ContentPak::Mount((projDir + "Content.pak").c_str());
        }

        if (!mounted && sEngineConfig.mProjectName != "")
        {
            mounted = ContentPak::Mount((sEngineConfig.mProjectName + "/Content.pak").c_str());
        }

        if (mounted)
        {
            // Packed builds have no loose asset tree to walk, so directory
            // discovery would come up empty. The registry is the manifest the
            // pak is built against -- force it on rather than depending on a
            // Config.ini flag, which on a per-project console deploy is read
            // from the embedded copy and can't be rewritten at package time.
            sEngineConfig.mUseAssetRegistry = true;
        }
    }
#endif

    if (sEngineConfig.mProjectPath != "")
    {
#if EDITOR
        // Even though we aren't loading the project immediately, set the project path so 
        // graphics initialization can load shader cache correctly.
        const std::string& path = sEngineConfig.mProjectPath;
        sEngineState.mProjectPath = path;
        sEngineState.mProjectDirectory = path.substr(0, path.find_last_of("/\\") + 1);
#else
        // Editor uses ActionManager::OpenProject()
        LoadProject(sEngineConfig.mProjectPath, !sEngineConfig.mUseAssetRegistry);
#endif
    }
    else if (sEngineConfig.mProjectName != "")
    {
        std::string projectName = sEngineConfig.mProjectName;
        std::string projectPath = projectName + "/" + projectName + ".octp";
        LoadProject(projectPath, !sEngineConfig.mUseAssetRegistry);
    }

#if !EDITOR
    // Re-assert after LoadProject: it re-reads <project>/Config.ini (see
    // LoadProject), which puts mUseAssetRegistry back to the value the project
    // was authored with -- typically 0. A packed build has no loose asset tree
    // left to discover, so without this the registry step is skipped and nothing
    // registers at all: "No default scene found" on a black screen.
    if (ContentPak::IsMounted())
    {
        sEngineConfig.mUseAssetRegistry = true;
    }

    if (GetEngineState()->mProjectDirectory != "" &&
        sEngineConfig.mUseAssetRegistry)
    {
        AssetManager::Get()->DiscoverAssetRegistry((GetEngineState()->mProjectDirectory + "AssetRegistry.txt").c_str());
    }
#endif

    if (sEngineConfig.mEmbeddedAssetCount > 0 &&
        sEngineConfig.mEmbeddedAssets != nullptr)
    {
        AssetManager::Get()->DiscoverEmbeddedAssets(sEngineConfig.mEmbeddedAssets, sEngineConfig.mEmbeddedAssetCount);
    }

    if (sEngineConfig.mEmbeddedScriptCount > 0 &&
        sEngineConfig.mEmbeddedScripts != nullptr)
    {
        ScriptUtils::SetEmbeddedScripts(sEngineConfig.mEmbeddedScripts, sEngineConfig.mEmbeddedScriptCount);
    }

#if !EDITOR
    // In editor, it's expected that all engine assets are imported manually...
    // At least for now. This is to prevent breaking the editor when a file format changes.
    // Building Data (Ctrl+B) in editor will regenerate .oct files from the source data.
    if (!sEngineConfig.mUseAssetRegistry)
    {
        AssetManager::Get()->Discover("Engine", GetEngineContentDir("Assets/").c_str());
    }
#else
    // In headless mode, we need to discover engine assets for cooking.
    // Deliberately NOT gated on mUseAssetRegistry, unlike the runtime branch above:
    // AssetRegistry.txt is an *output* of packaging (ActionManager::BuildData writes it
    // into the package), never an input to the cook. Gating on the flag left the root
    // AssetDir with no "Engine" child, and BuildData null-deref'd
    // FindEngineDirectory()->mName right after "Cooking assets...".
    if (IsHeadless())
    {
        AssetManager::Get()->Discover("Engine", GetEngineContentDir("Assets/").c_str());
    }
#endif

    if (!IsHeadless())
    {
        {
            SCOPED_STAT("GFX_Initialize");
            GFX_Initialize();
        }
        {
            SCOPED_STAT("INP_Initialize");
            INP_Initialize();
        }
        {
            SCOPED_STAT("AUD_Initialize");
            AUD_Initialize();
        }

#if !EDITOR
        PlayerInputSystem::Create();
        InputPromptResolver::Create();
#endif
    }

    // AudioManager::Update() runs every frame regardless of headless mode, and it
    // locks sStreamMutex — which only exists after Initialize(). Create it here
    // unconditionally so the first Update() doesn't dereference a null mutex.
    AudioManager::Initialize();

    {
        SCOPED_STAT("NET_Initialize");
        NET_Initialize();
    }

    {
        SCOPED_STAT("Http::Initialize");
        Http::Initialize();
    }

    {
        SCOPED_STAT("WebSocket::Initialize");
        WebSocket::Initialize();
    }

#if EDITOR
    // Headless too: the PNG-backed engine textures (T_White, T_DefaultColor,
    // ...) only exist as stubs once imported, and the cook walks stubs. Without
    // this a headless package ships no engine textures and the game crashes on
    // its first UI quad (null Renderer::mWhiteTexture). Discover("Engine") above
    // has already registered the on-disk .oct files, so this only adds the
    // PNG-imported ones (CreateSubdirectory reuses existing dirs).
    AssetManager::Get()->ImportEngineAssets();
#endif

    if (!IsHeadless())
    {
        renderer->Initialize();
    }
    NetworkManager::Get()->Initialize();
    SerialManager::Get()->Initialize();
    BluetoothManager::Get()->Initialize();

#if EDITOR
    // Initialize FileWatcher for script hot-reloading
    CreateFileWatcher();
    if (GetFileWatcher())
    {
        GetFileWatcher()->Initialize();
        GetFileWatcher()->SetFileChangeCallback(OnScriptFileChanged);
        GetFileWatcher()->SetEnabled(GetEngineConfig()->mScriptHotReload);
    }
#endif

    sClock.Start();

    sWorlds.push_back(new World());

#if PLATFORM_3DS
    // So far only 3DS can support a second screen and we have a one-world-per-screen setup.
    sWorlds.push_back(new World());
#endif


    Maths::SeedRand((uint32_t)SYS_GetTimeMicroseconds());

#if LUA_ENABLED
    {
        SCOPED_STAT("Lua Init")

        extern void BindLuaInterface();
        extern void SetupLuaPath();

        sEngineState.mLua = luaL_newstate();
        luaL_openlibs(sEngineState.mLua);

        // Lua GC tuning: the default incremental collector lets the heap grow to
        // ~2x before collecting and collects aggressively when it runs — that
        // produces periodic big spikes. Reducing pause and raising stepmul makes
        // GC run more often in smaller increments, distributing the cost.
        lua_gc(sEngineState.mLua, LUA_GCSETPAUSE, 120);
        lua_gc(sEngineState.mLua, LUA_GCSETSTEPMUL, 300);

#if OCT_LUA_DEBUGGING
        luaopen_socket_core(sEngineState.mLua);
        lua_setglobal(sEngineState.mLua, "socket");
#endif

        BindLuaInterface();
        SetupLuaPath();
        InitAutoRegScripts();
        ScriptFunc::CreateRefTable();

#if OCT_LUA_DEBUGGING
        ScriptUtils::RunScript("StartLuaPanda.lua");
#endif

        // Run Startup.lua if it exists.
        ScriptUtils::RunScript("EngineStartup.lua");
        ScriptUtils::RunScript("Startup.lua");

#if EDITOR
        // Install in-engine Lua debugger AFTER Startup so LuaPanda (if used)
        // has had a chance to install its own hook -- our Install() detects
        // that and skips with a warning rather than fighting over lua_sethook.
        LuaDebugger::Create();
        LuaDebugger::Get()->Install(sEngineState.mLua);
#endif
    }
#endif

    // We need to force linkage of any class that uses the factory pattern
    // Because we need to register all of the classes by their constructors.
    ForceLinkage();

    // Initialize runtime plugin manager (for both editor and game builds)
    // This handles plugins compiled directly into the executable
    RuntimePluginManager::Create();
    if (RuntimePluginManager::Get())
    {
        RuntimePluginManager::Get()->Initialize();
    }
    else
    {
        LogError("[ENG] RPM is NULL!");
    }

    // Initialize node graph domain system
    GraphDomainManager::Create();
    GraphDomainManager::Get()->RegisterDomain(new MaterialDomain());
    GraphDomainManager::Get()->RegisterDomain(new ShaderDomain());
    GraphDomainManager::Get()->RegisterDomain(new ProceduralDomain());
    GraphDomainManager::Get()->RegisterDomain(new AnimationDomain());
    GraphDomainManager::Get()->RegisterDomain(new FSMDomain());
    GraphDomainManager::Get()->RegisterDomain(new SceneGraphDomain());
    GraphDomainManager::Get()->ProcessExternalRegistrations();

#if !EDITOR
    Scene* defaultScene = nullptr;

    // If a given default scene was provided via config, load that one.
    if (sEngineConfig.mDefaultScene != "")
    {
        defaultScene = LoadAsset<Scene>(sEngineConfig.mDefaultScene.c_str());

        if (defaultScene == nullptr)
        {
            LogWarning("Could not find specified default scene: %s", sEngineConfig.mDefaultScene.c_str());
        }
    }

    // If no explicit scene found, try each name in the default scene names list
    if (defaultScene == nullptr)
    {
        const std::vector<std::string>& defaultNames = GetDefaultSceneNames();

        if (!defaultNames.empty())
        {
            std::string namesStr;
            for (size_t i = 0; i < defaultNames.size(); ++i)
            {
                if (i > 0) namesStr += ", ";
                namesStr += "\"" + defaultNames[i] + "\"";
            }
            LogDebug("Looking for default scene (%s)", namesStr.c_str());
        }

        for (const std::string& sceneName : defaultNames)
        {
            defaultScene = LoadAsset<Scene>(sceneName.c_str());
            if (defaultScene != nullptr)
            {
                LogDebug("Found default scene: %s", sceneName.c_str());
                break;
            }
        }
    }

    // Then spawn it on world 0
    if (defaultScene != nullptr)
    {
        GetWorld(0)->LoadScene(defaultScene->GetName().c_str(), true);
    }
    else
    {
        LogWarning("No default scene found.");
    }

#endif

    // Install Bullet diagnostic reporters (degenerate-triangle logging, etc.)
    // — see World.cpp.
    extern void InstallBulletReporters();
    InstallBulletReporters();

    sEngineState.mInitialized = true;

    return true;
}

static void (*sPostInputUpdateCallback)() = nullptr;

void SetPostInputUpdateCallback(void (*callback)())
{
    sPostInputUpdateCallback = callback;
}

bool Update()
{
    // In case there is a Lua stack leak, just reset it to 0 every frame.
    lua_State* L = GetLua();
    lua_settop(L, 0);

#if EDITOR
    // Update FileWatcher for script hot-reloading
    if (GetFileWatcher())
    {
        GetFileWatcher()->Update();
    }

    // Debounced C# transpile (scheduled by OnScriptFileChanged on .cs saves).
    // The generated .lua writes are picked up by the watcher next poll and hot
    // reload through the normal per-file Lua path.
    if (sCSharpTranspilePending &&
        std::chrono::steady_clock::now() >= sCSharpTranspileDeadline &&
        !IsHeadless())
    {
        sCSharpTranspilePending = false;
        CSharpManager::Get()->Transpile();
    }
#endif

    if (sEngineState.mSuspended)
    {
        SYS_Update();
        return !sEngineState.mQuit;
    }

    sEngineState.mFrameNumber++;
    GetProfiler()->BeginFrame();
    BEGIN_FRAME_STAT("Frame");

    // Begin the gizmo queue for this frame BEFORE any code can push into it.
    // The queue must span the entire frame so pushes from World::Update,
    // Graph node Evaluate, EditorImguiDraw addon overlays, and Renderer
    // internals all accumulate together and reach the gizmo render pass
    // later inside Renderer::Render. BeginFrame is idempotent within a
    // single frame, so Renderer::Render's own call becomes a no-op.
    Gizmos::BeginFrame();

    {
        SCOPED_FRAME_STAT("Audio");
        AUD_Update();
    }

    {
        SCOPED_FRAME_STAT("INP");
        INP_Update();
    }
    {
        SCOPED_FRAME_STAT("SYS");
        SYS_Update();
        if (sPostInputUpdateCallback != nullptr)
        {
            sPostInputUpdateCallback();
        }
#if EDITOR
        // After the OS pump for the same reason as the callback above, and
        // after it so a scripted pointer wins over /api/input's.
        UiAutomation_InputTick();
#endif
    }

    if (sEngineState.mQuit)
    {
        return false;
    }

    sClock.Update();
    {
        SCOPED_FRAME_STAT("AudioMgr");
        AudioManager::Update(sClock.DeltaTime());
    }

    {
        SCOPED_FRAME_STAT("NetPre");
        NetworkManager::Get()->PreTickUpdate(sClock.DeltaTime());
    }

    {
        SCOPED_FRAME_STAT("HttpTick");
        Http::Tick();
    }

    {
        SCOPED_FRAME_STAT("WebSocketTick");
        WebSocket::Tick();
    }

    {
        SCOPED_FRAME_STAT("SerialPre");
        SerialManager::Get()->PreTickUpdate(sClock.DeltaTime());
    }

    {
        SCOPED_FRAME_STAT("BluetoothPre");
        BluetoothManager::Get()->PreTickUpdate(sClock.DeltaTime());
    }

    // Update PlayerInputSystem after raw input and clock
    if (PlayerInputSystem::Get() != nullptr)
    {
        SCOPED_FRAME_STAT("PlayerInput");
        PlayerInputSystem::Get()->Update(sClock.DeltaTime());
    }

    // Limit delta time in World::Update(). Prevent crazy issues.
    float realDeltaTime = sClock.DeltaTime();
    float gameDeltaTime = glm::min(realDeltaTime, 0.33333f);

    gameDeltaTime *= GetTimeDilation();

    if (IsPaused())
    {
        gameDeltaTime = 0.0f;
    }

#if EDITOR
    if (IsPlayingInEditor() &&
        GetEditorState()->IsPlayInEditorPaused())
    {
        gameDeltaTime = 0.0f;
    }

    // Freeze the world (physics, animations, particles, audio playback) while
    // the in-engine Lua debugger is paused. Same mechanism as PIE pause: set
    // game delta time to 0 so World::Update / physics / anim sampling all see
    // no time passing. Lua Tick is independently gated in Script::CallTick.
    {
        LuaDebugger* dbg = LuaDebugger::Get();
        if (dbg != nullptr && dbg->IsPaused())
        {
            gameDeltaTime = 0.0f;
        }
    }

    {
        SCOPED_FRAME_STAT("EditorState");
        GetEditorState()->Update(realDeltaTime);
    }
#endif

    bool doFrameStep = sEngineState.mFrameStep;
    if (gameDeltaTime == 0.0f && doFrameStep)
    {
        // Force a 60 fps frame
        gameDeltaTime = 0.016f;
    }

    sEngineState.mRealDeltaTime = realDeltaTime;
    sEngineState.mGameDeltaTime = gameDeltaTime;
    sEngineState.mGameElapsedTime += gameDeltaTime;
    sEngineState.mRealElapsedTime += realDeltaTime;

    Button::StaticUpdate();

    {
        SCOPED_FRAME_STAT("Timers");
        GetTimerManager()->Update(gameDeltaTime);
    }
    {
        SCOPED_FRAME_STAT("Tween");
        GetTweenManager()->Update(gameDeltaTime);
    }

#if EDITOR
    GetGamePreview()->BeginInputRemap();
    GetSecondScreenPreview()->BeginInputRemap();
#endif

    {
        SCOPED_FRAME_STAT("Worlds");
        for (uint32_t i = 0; i < sWorlds.size(); ++i)
        {
            GetLoadingMenu()->Update(gameDeltaTime, (int32_t)i);
            sWorlds[i]->Update(gameDeltaTime);
        }
    }

    // Update tooltip system after widgets
    if (ToolTipManager::Get() != nullptr)
    {
        SCOPED_FRAME_STAT("ToolTip");
        ToolTipManager::Get()->Tick(realDeltaTime);
    }

#if EDITOR
    GetSecondScreenPreview()->EndInputRemap();
    GetGamePreview()->EndInputRemap();
#endif

#if EDITOR
    if (GetSecondScreenPreview()->IsEnabled())
    {
        GetSecondScreenPreview()->Update(gameDeltaTime);
    }
#endif

    // Tick all runtime plugins
    if (RuntimePluginManager::Get())
    {
        SCOPED_FRAME_STAT("Plugins");
        RuntimePluginManager::Get()->TickAllPlugins(gameDeltaTime);
    }

    {
        SCOPED_FRAME_STAT("NetPost");
        NetworkManager::Get()->PostTickUpdate(realDeltaTime);
    }

#if EDITOR
    {
        SCOPED_FRAME_STAT("EditorUI");

        // Drain any files the OS dropped on the editor window this frame
        // (WM_DROPFILES on Windows). Plugins (Batch 14) get first crack via
        // EditorUIHookManager::DispatchFileDrop — a handler returning true
        // claims the drop so the built-in import modal stays out of the
        // way (Level Builder's `.kit` import is the motivating case).
        std::vector<std::string> droppedFiles;
        SYS_DrainDroppedFiles(droppedFiles);
        if (!droppedFiles.empty())
        {
            bool claimedByPlugin = false;
            if (EditorUIHookManager* uiMgr = EditorUIHookManager::Get())
            {
                claimedByPlugin = uiMgr->DispatchFileDrop(droppedFiles);
            }
            if (!claimedByPlugin)
            {
                FileDropImportModal::Get()->EnqueueDroppedPaths(droppedFiles);
            }
        }

        EditorImguiDraw();
    }
#endif

    // Headless (-serve/-build) never creates a graphics device/swapchain --
    // GFX_CreateTextureResource and friends check IsHeadless() individually
    // because texture creation is reachable from genuinely headless asset
    // work (cooking/import), but the render pipeline itself assumes a live
    // context throughout with no such checks (e.g. GFX_MakePerspectiveMatrix
    // dereferences the global VulkanContext singleton unconditionally, which
    // is null headless -- segfaults instead of erroring). Skip the whole
    // pass here rather than patching every leaf GFX_* call.
    if (!IsHeadless())
    {
        SCOPED_FRAME_STAT("Render");
        for (int32_t i = 0; i < int32_t(sWorlds.size()); ++i)
        {
            World* renderWorld = sWorlds[i];

#if PLATFORM_3DS
            // A game that drives the screens explicitly (Engine.GetWorld(2):SetRootNode /
            // :LoadScene) owns this world and wins. Otherwise the whole scene was loaded
            // into world 0, and its subtrees carry the authored Target Screen -- so render
            // world 0 again here and let Renderer's screen filter pick out this screen's
            // half. Without this the second screen just draws an empty world.
            if (renderWorld->GetRootNode() == nullptr)
            {
                renderWorld = sWorlds[0];
            }
#endif

            Renderer::Get()->Render(renderWorld, i);
        }
    }

    {
        SCOPED_FRAME_STAT("AssetMgr");
        AssetManager::Get()->Update(realDeltaTime);
    }

    END_FRAME_STAT("Frame");

    GetProfiler()->EndFrame();

    if (doFrameStep)
    {
        sEngineState.mFrameStep = false;
    }

#if EDITOR
    // Editor frame-rate cap. Vsync paces presentation, but on a 120 Hz
    // display (or with vsync off) the editor otherwise runs the whole frame
    // at the refresh rate, which is wasted heat on a laptop and starves
    // background builds. Play In Editor is exempt so the game previews at
    // full rate. Coarse 1 ms sleeps first, then a short spin for the
    // remainder, because SYS_Sleep only has millisecond granularity.
    if (!IsHeadless() && !GetEditorState()->mPlayInEditor && GetEditorState()->mEditorFrameRateCap > 0)
    {
        static uint64_t sNextFrameUs = 0;
        const uint64_t frameUs = 1000000ull / (uint64_t)GetEditorState()->mEditorFrameRateCap;
        uint64_t nowUs = SYS_GetTimeMicroseconds();
        while (nowUs + 2000 < sNextFrameUs)
        {
            SYS_Sleep(1);
            nowUs = SYS_GetTimeMicroseconds();
        }
        while (nowUs < sNextFrameUs)
        {
            nowUs = SYS_GetTimeMicroseconds();
        }
        // Schedule the next deadline relative to this one so the average rate
        // holds; if we fell more than a frame behind (PIE just ended, a slow
        // frame) restart from now instead of racing to catch up.
        sNextFrameUs = (nowUs > sNextFrameUs + frameUs) ? nowUs + frameUs : sNextFrameUs + frameUs;
    }
#endif

    return !sEngineState.mQuit;
}

void Shutdown()
{
#if EDITOR
    // Shutdown FileWatcher first
    DestroyFileWatcher();
    GetSecondScreenPreview()->Disable();
#endif

    NetworkManager::Get()->Shutdown();
    SerialManager::Get()->Shutdown();
    BluetoothManager::Get()->Shutdown();
    GetLoadingMenu()->ForceClose();
    GetSignalBus()->Clear();

    for (uint32_t i = 0; i < sWorlds.size(); ++i)
    {
        sWorlds[i]->Destroy();
        delete sWorlds[i];
        sWorlds[i] = nullptr;
    }

    sWorlds.clear();

    GraphDomainManager::Destroy();

    // Shutdown runtime plugins before Lua closes
    RuntimePluginManager::Destroy();

#if LUA_ENABLED
#if EDITOR
    LuaDebugger::Destroy();
#endif
    lua_close(sEngineState.mLua);
    sEngineState.mLua = nullptr;
#endif

#if EDITOR
    EditorImguiPreShutdown();
#endif

    TinyLLMManager::Destroy();
    TweenManager::Destroy();
    ToolTipManager::Destroy();
    WindowManager::Destroy();
    NetworkManager::Destroy();
    SerialManager::Destroy();
    BluetoothManager::Destroy();
    Renderer::Destroy();
    AssetManager::Destroy();

#if !EDITOR
    InputPromptResolver::Destroy();
    PlayerInputSystem::Destroy();
#endif

    Http::Shutdown();
    WebSocket::Shutdown();
    NET_Shutdown();
    AudioManager::Shutdown();
    if (!IsHeadless())
    {
        AUD_Shutdown();
        INP_Shutdown();
        GFX_Shutdown();
    }
    SYS_Shutdown();

#if EDITOR
    EditorImguiShutdown();
#endif

    DestroyProfiler();

    LogDebug("Shutdown Complete");
    ShutdownLog();

    sEngineState.mInitialized = false;
}

void Quit()
{
    sEngineState.mQuit = true;
}

World* GetWorld(int32_t index)
{
    // Right now only supports two worlds
    index = glm::clamp<int32_t>(index, 0, int32_t(sWorlds.size()) - 1);
    return  sWorlds[index];
}

int32_t GetNumWorlds()
{
    return int32_t(sWorlds.size());
}

EngineState* GetEngineState()
{
    return &sEngineState;
}

const EngineConfig* GetEngineConfig()
{
    return &sEngineConfig;
}

EngineConfig* GetMutableEngineConfig()
{
    return &sEngineConfig;
}

// W1: Oct* game-hook indirection (see Engine.h for the full rationale). Storage
// lives in this TU; readers go through GetOctHooks(); the static-init wiring
// for static-lib builds is in OctHookAutoRegister.cpp; DLL-consumer exes call
// RegisterOctHooks() directly.
static OctGameHooks sOctHooks;

void RegisterOctHooks(const OctGameHooks& hooks)
{
    sOctHooks = hooks;
}

const OctGameHooks& GetOctHooks()
{
    return sOctHooks;
}

const Clock* GetAppClock()
{
    return &sClock;
}

void SetFixedDeltaTime(float seconds)
{
    sClock.SetFixedDelta(seconds);
}

bool IsShuttingDown()
{
    return sEngineState.mQuit;
}

#if EDITOR
void CloseProject(bool unloadNativeAddons)
{
    if (IsHeadless()) return;

    EditorProgress::SetStatus("Stopping play mode...");
    GetEditorState()->EndPlayInEditor();
    EditorProgress::SetStatus("Closing open scenes...");
    GetEditorState()->CloseAllEditScenes();

    if (sEngineState.mProjectDirectory == "")
    {
        // No project loaded — close-of-nothing is a no-op, not an error
        // (the editor calls CloseProject() unconditionally during a project
        // switch and during Tier-2 recovery).
        return;
    }

    EditorProgress::SetStatus("Saving editor state...");
    GetEditorState()->WriteEditorProjectSave();
    EditorProgress::SetStatus("Purging previous project assets...");
    AssetManager::Get()->Purge(false);
    EditorProgress::SetStatus("Unloading previous project directory...");
    AssetManager::Get()->UnloadProjectDirectory();

    // Wipe the loaded-script registry. Lua state itself persists across
    // project switches (lua_close only runs at engine shutdown), so the
    // IsScriptLoaded fast-path in Script::LoadScript would otherwise
    // skip re-reading files — meaning addon Lua edits made between
    // sessions stay invisible until the user touches the file in the
    // current session. Clear so the next Script attach reloads from disk.
    ScriptUtils::ClearLoadedScripts();

    // Drop the hot-reload watches too. LoadProject registers a watch per
    // Scripts tree (the project's plus one per addon), so without this they
    // stack up on every project switch and keep reporting paths belonging to
    // projects that are no longer open.
    if (GetFileWatcher())
    {
        GetFileWatcher()->UnwatchAll();
    }

    if (unloadNativeAddons)
    {
        // Drop every loaded addon DLL's handle on its way to recovery /
        // shutdown. This is the only path the editor exposes today for
        // "release every addon FreeLibrary at once" without a full editor
        // exit — Tier-2 RecoverFromStuckAddons and Tools > Close Project
        // both rely on it. Skipped during normal project-switch LoadProject
        // because that path's later ReloadAllNativeAddons does targeted
        // per-addon reloads of only the ones that need it.
        NativeAddonManager* nam = NativeAddonManager::Get();
        if (nam != nullptr)
        {
            EditorProgress::SetStatus("Unloading native addons...");
            nam->UnloadAllNativeAddons();
        }
    }

    sEngineState.mProjectName = "";
    sEngineState.mProjectPath = "";
    sEngineState.mProjectDirectory = "";
    sEngineConfig.mProjectPath = "";
}
#endif

void LoadProject(const std::string& path, bool discoverAssets)
{
    SCOPED_STAT("LoadProject");

#if EDITOR
    // Close the existing project (if any) before loading the new one. Pass
    // unloadNativeAddons=false: ReloadAllNativeAddons below does targeted
    // per-addon reloads only for addons whose source or fingerprint changed,
    // which is cheaper and avoids the rebuild-on-every-project-switch tax.
    if (!IsHeadless())
    {
        CloseProject(/*unloadNativeAddons*/ false);
    }
#endif

#if EDITOR
    if (!IsHeadless())
    {
        ResetEngineConfig();
    }
#endif

    // After ResetEngineConfig: it clears this too, and readers such as the Game Preview's
    // Project Settings preset go by the config however the project was opened.
    sEngineConfig.mProjectPath = path;
    sEngineState.mProjectPath = path;
    sEngineState.mProjectDirectory = path.substr(0, path.find_last_of("/\\") + 1);

    LogDebug("Loading project '%s'", path.c_str());
    Stream projFileStream;
    projFileStream.ReadFile(path.c_str(), true);

    if (projFileStream.GetData() != nullptr)
    {
        char key[MAX_PATH_SIZE] = {};
        char value[MAX_PATH_SIZE] = {};

        // %[^\n] (not %s) so values containing spaces — e.g. name=Updater Launcher Demo —
        // are read whole. %s stops at the first whitespace and would silently truncate.
        while (projFileStream.Scan("%[^=]=%[^\n]", key, value) != -1)
        {
            if (strncmp(key, "name", MAX_PATH_SIZE) == 0)
            {
                sEngineState.mProjectName = value;
            }
            else if (strncmp(key, "assets", MAX_PATH_SIZE) == 0)
            {
                sEngineState.mAssetDirectory = value;
            }
            else if (strncmp(key, "solution", MAX_PATH_SIZE) == 0)
            {
                sEngineState.mSolutionPath = sEngineState.mProjectDirectory + value;
            }
            strcpy(key, "");
            strcpy(value, "");
        }
    }

    std::string configPath = sEngineState.mProjectDirectory + "Config.ini";
    ReadEngineConfig(configPath);

#if EDITOR
    // mLogging is per-project (it lives in the project's Config.ini, read just above),
    // but the log gate is otherwise only synced from it once, at engine Initialize(),
    // which runs before any project is open. Headless cooks keep logging so packaging
    // failures stay diagnosable.
    if (!IsHeadless())
    {
        EnableLog(sEngineConfig.mLogging);
    }
#endif

#if EDITOR
    // .octp `name=` is the canonical project name (it's what packaging reads to derive
    // the final exe name). Config.ini's `Project=` is a mirror used by the standalone
    // game runtime. When they drift — e.g. the .octp was edited by hand or by Create
    // New Project — rewrite Config.ini so the two agree. Editor-only because a shipped
    // game has no .octp to sync from.
    if (!IsHeadless() &&
        !sEngineState.mProjectName.empty() &&
        sEngineState.mProjectName != sEngineConfig.mProjectName)
    {
        LogDebug("Syncing Config.ini Project= to .octp name= (\"%s\" -> \"%s\")",
                 sEngineConfig.mProjectName.c_str(), sEngineState.mProjectName.c_str());
        sEngineConfig.mProjectName = sEngineState.mProjectName;
        WriteEngineConfig(configPath);
    }
#endif

#if EDITOR
    // Load native addons BEFORE discovering assets. Addon DLLs register custom node types
    // via DEFINE_NODE's static initializers; if scenes deserialize first, those node types
    // are unknown and get replaced with their nearest registered parent class (e.g.
    // VideoPlayer3D -> Node3D), silently corrupting the scene's type layout.
    //
    // A one-shot -headless -build cook skips this (NativeAddonManager is never
    // even created for it -- see EditorMain.cpp). A -serve headless service
    // does create it and needs the same load-before-discover ordering as the
    // interactive editor.
    if (!IsHeadless() || IsHeadlessService())
    {
        NativeAddonManager* nam = NativeAddonManager::Get();
        if (nam != nullptr)
        {
            EditorProgress::SetStatus("Loading native addons...");
            nam->ReloadAllNativeAddons();
        }
    }
#endif

    if (discoverAssets &&
        sEngineState.mProjectName != "")
    {
#if EDITOR
        EditorProgress::SetStatus("Discovering project assets...");
#endif
        AssetManager::Get()->Discover(sEngineState.mProjectName.c_str(), (sEngineState.mProjectDirectory + "Assets/").c_str());

#if EDITOR
        EditorProgress::SetStatus("Discovering addon packages...");
#endif
        std::string packagesDir = sEngineState.mProjectDirectory + "Packages/";
        AssetManager::Get()->DiscoverAddonPackages(packagesDir);
    }

    if (!IsHeadless())
    {
        char windowName[1024] = {};
        sprintf(windowName, "%s", GetEngineState()->mProjectName.c_str());
        SYS_SetWindowTitle(windowName);
    }

#if LUA_ENABLED
    extern void UpdateLuaPath();
    UpdateLuaPath();

    if (GetEngineState()->mInitialized)
    {
        // If the engine is already initialized, then run the new startup script.
        // Otherwise, it will get run on Initialize().
        ScriptUtils::RunScript("Startup.lua");
    }
#endif

#if !EDITOR
    if (PlayerInputSystem::Get() != nullptr)
    {
        PlayerInputSystem::Get()->LoadProjectActions();
    }
#endif

#if EDITOR
    // Start watching the Scripts directory for hot-reloading. Skipped when headless:
    // there's nothing to hot-reload into during a cook, and the watcher polls, so
    // leaving it armed would walk the Scripts tree twice a second for the whole build.
    if (GetFileWatcher() && sEngineState.mProjectDirectory != "" && !IsHeadless())
    {
        // mScriptHotReload is per-project (it lives in the project's Config.ini, read a
        // few lines up by ReadEngineConfig), but FileWatcher::mEnabled is otherwise only
        // synced from it once, at engine Initialize() — which runs before any project is
        // open. Without this, opening a project with ScriptHotReload=1 from the picker
        // leaves the watcher collecting events that Update() throws away, and the user
        // has to toggle the preference off and on again to revive hot-reload.
        GetFileWatcher()->SetEnabled(IsScriptHotReloadEnabled());

        std::string scriptsDir = sEngineState.mProjectDirectory + "Scripts";

        // Check if Scripts directory exists by trying to open it as a directory
        DirEntry dirEntry = {};
        SYS_OpenDirectory(scriptsDir, dirEntry);
        bool scriptsExists = dirEntry.mValid;
        if (dirEntry.mValid)
        {
            SYS_CloseDirectory(dirEntry);
        }

        if (scriptsExists)
        {
            // With C# enabled the same root also watches .cs sources — a save
            // schedules a debounced transpile whose .lua output then hot-reloads
            // through this very watcher.
            if (GetEngineConfig()->mCSharpScripting)
            {
                GetFileWatcher()->WatchDirectory(scriptsDir, true, { ".lua", ".cs" });
            }
            else
            {
                GetFileWatcher()->WatchDirectory(scriptsDir, true);
            }
        }

        // Also watch each addon's Scripts/ tree. Without this, edits to
        // Packages/<Addon>/Scripts/*.lua never trigger OnScriptFileChanged
        // and the dev has to "Reload All Scripts" by hand for every save —
        // the same papercut that the manual reload was originally added for.
        std::string packagesDir = sEngineState.mProjectDirectory + "Packages/";
        DirEntry pkgEntry = {};
        SYS_OpenDirectory(packagesDir, pkgEntry);
        while (pkgEntry.mValid)
        {
            if (pkgEntry.mDirectory && pkgEntry.mFilename[0] != '.')
            {
                std::string addonScriptsDir = packagesDir + pkgEntry.mFilename + "/Scripts";
                if (DoesDirExist(addonScriptsDir.c_str()))
                {
                    GetFileWatcher()->WatchDirectory(addonScriptsDir, true);
                }
            }
            SYS_IterateDirectory(pkgEntry);
        }
        SYS_CloseDirectory(pkgEntry);
    }
#endif

#if EDITOR
    // Auto-create .luarc.json for Lua IntelliSense if it doesn't exist
    if (sEngineState.mProjectDirectory != "")
    {
        std::string luarcPath = sEngineState.mProjectDirectory + ".luarc.json";
        if (!SYS_DoesFileExist(luarcPath.c_str(), false))
        {
            std::string polyphasePath = SYS_GetPolyphasePath();
            std::string luaMetaPath = polyphasePath + "Engine/Generated/LuaMeta";

            if (!DoesDirExist(luaMetaPath.c_str()))
            {
                polyphasePath = SYS_GetCurrentDirectoryPath();
                luaMetaPath = polyphasePath + "Engine/Generated/LuaMeta";
            }

            if (DoesDirExist(luaMetaPath.c_str()))
            {
                std::replace(luaMetaPath.begin(), luaMetaPath.end(), '\\', '/');

                FILE* luarcFile = fopen(luarcPath.c_str(), "w");
                if (luarcFile != nullptr)
                {
                    fprintf(luarcFile,
                        "{\n"
                        "    \"runtime\": {\n"
                        "        \"version\": \"Lua 5.3\"\n"
                        "    },\n"
                        "    \"workspace\": {\n"
                        "        \"library\": [\n"
                        "            \"%s\"\n"
                        "        ]\n"
                        "    },\n"
                        "    \"diagnostics\": {\n"
                        "        \"globals\": [\n"
                        "            \"self\"\n"
                        "        ]\n"
                        "    }\n"
                        "}\n",
                        luaMetaPath.c_str());
                    fclose(luarcFile);
                    luarcFile = nullptr;
                }
            }
        }
    }

    // Keep the C# project's engine-API source reference pointing at THIS engine
    // install — the path is machine-local, so a project moved between machines
    // (or an engine moved on disk) would otherwise lose IntelliSense. The line
    // is tagged with a marker comment by the scaffolder (CSharpManager).
    if (sEngineState.mProjectDirectory != "" && sEngineConfig.mCSharpScripting)
    {
        std::string csprojPath = sEngineState.mProjectDirectory + "Scripts/CSharp/Game.csproj";
        if (SYS_DoesFileExist(csprojPath.c_str(), false))
        {
            std::string engineDir = SYS_GetPolyphasePath();
            std::replace(engineDir.begin(), engineDir.end(), '\\', '/');
            if (!engineDir.empty() && engineDir.back() != '/')
                engineDir += "/";
            std::string wantInclude = "    <Compile Include=\"" + engineDir +
                "Tools/PolyphaseSharp/Polyphase.Engine/Polyphase/**/*.cs\" Link=\"EngineApi/%(Filename)%(Extension)\" />";

            Stream csprojStream;
            if (csprojStream.ReadFile(csprojPath.c_str(), false))
            {
                std::string content(csprojStream.GetData(), csprojStream.GetSize());
                const char* marker = "POLYPHASE_ENGINE_API";
                size_t markerPos = content.find(marker);
                if (markerPos != std::string::npos)
                {
                    size_t lineStart = content.find('\n', markerPos);
                    if (lineStart != std::string::npos)
                    {
                        ++lineStart;
                        size_t lineEnd = content.find('\n', lineStart);
                        if (lineEnd != std::string::npos)
                        {
                            std::string currentLine = content.substr(lineStart, lineEnd - lineStart);
                            while (!currentLine.empty() && currentLine.back() == '\r')
                                currentLine.pop_back();
                            if (currentLine != wantInclude)
                            {
                                content = content.substr(0, lineStart) + wantInclude + content.substr(lineEnd);
                                FILE* csprojFile = fopen(csprojPath.c_str(), "wb");
                                if (csprojFile != nullptr)
                                {
                                    fwrite(content.data(), 1, content.size(), csprojFile);
                                    fclose(csprojFile);
                                    LogDebug("[CSharp] refreshed engine API path in Game.csproj");
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Auto-create .gitignore if it doesn't exist
    {
        std::string gitignorePath = sEngineState.mProjectDirectory + ".gitignore";
        if (!SYS_DoesFileExist(gitignorePath.c_str(), false))
        {
            FILE* gitignoreFile = fopen(gitignorePath.c_str(), "w");
            if (gitignoreFile != nullptr)
            {
                fprintf(gitignoreFile,
                    "Packaged/\n"
                    "Generated/\n"
                    "Intermediate/\n");
                fclose(gitignoreFile);
                gitignoreFile = nullptr;
            }
        }
    }
#endif

#if EDITOR
    if (!IsHeadless())
    {
        GetEditorState()->ReadEditorProjectSave();
        GetEditorState()->LoadStartupScene();
        if (sEngineState.mProjectPath != "")
        {
            GetEditorState()->AddRecentProject(sEngineState.mProjectPath);
            GetEditorState()->WriteEditorProjectSave();
        }
    }
#endif
}

void EnableConsole(bool enable)
{
    sEngineState.mConsoleMode = enable;
    SYS_UpdateConsole();
}

void ResizeWindow(uint32_t width, uint32_t height)
{
    if (width != 0 &&
        height != 0)
    {
        LogDebug("Window resized to %ux%u", width, height);
        sEngineState.mWindowMinimized = false;
        sEngineState.mWindowWidth = width;
        sEngineState.mWindowHeight = height;
        GFX_ResizeWindow();
    }
    else
    {
        sEngineState.mWindowMinimized = true;
    }

    Renderer::Get()->DirtyAllWidgets();
}

bool IsPlayingInEditor()
{
#if EDITOR
    return GetEditorState()->mPlayInEditor;
#else
    return false;
#endif
}

bool IsPlaying()
{
#if EDITOR
    return GetEditorState()->mPlayInEditor;
#else
    return true;
#endif
}

bool IsGameTickEnabled()
{
#if EDITOR
    return (IsPlayingInEditor() && (!GetEditorState()->mPaused || GetEngineState()->mFrameStep));
#else
    return true;
#endif
}

void ReloadAllScripts(bool restartComponents)
{
#if LUA_ENABLED
    // Pause Lua's incremental GC for the duration of the reload. ReloadAllScriptFiles
    // calls lua_pcall on every class file's top-level chunk, which can trigger a GC
    // step at any allocation. If a Node_Lua wrapper happens to be eligible for
    // collection at that moment, NodeWrapperGarbageCollect runs reentrantly while
    // we're tearing down/rebuilding script state — observed crashing in
    // ~Datum/SYS_AlignedFree because a Node was deleted mid-flight via the GC
    // path. Pausing GC here serialises destruction to a stable point.
    lua_State* L = GetLua();
    if (L != nullptr)
    {
        lua_gc(L, LUA_GCSTOP, 0);
    }

#if EDITOR
    EditorProgress::Begin("Reload All Scripts", "Gathering script nodes...", /*cancellable*/ true);
#endif

    std::vector<Script*> scripts;
    std::vector<std::vector<Property> > scriptProps;

    std::vector<Node*> nodes;

    for (uint32_t i = 0; i < sWorlds.size(); ++i)
    {
        sWorlds[i]->GatherNodes(nodes);
    }

    if (restartComponents)
    {
        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            Script* script = nodes[i]->GetScript();

            if (script != nullptr)
            {
                scripts.push_back(script);
                scriptProps.push_back(script->GetScriptProperties());
            }
        }

        // Stop the script instances. Don't honor cancel here: if we stop
        // some scripts but skip the corresponding restart we leave the world
        // in a half-functional state. Cancel can only take effect at the
        // file-reload phase below.
        const int stopTotal = (int)scripts.size();
        for (uint32_t i = 0; i < scripts.size(); ++i)
        {
#if EDITOR
            std::string label = std::string("Stopping ") + scripts[i]->GetScriptClassName();
            EditorProgress::Step(label.c_str(), (int)i, stopTotal);
#endif
            scripts[i]->StopScript();
        }
    }

    // Reload script files. Pass a callback so each file shows up in the
    // modal, and so the user can cancel mid-flight; the restart phase below
    // still runs to ensure scripts are not left stopped.
#if EDITOR
    ScriptUtils::ReloadAllScriptFiles(
        [](const std::string& fileName, int done, int total) -> bool {
            std::string label = std::string("Reloading ") + fileName;
            EditorProgress::Step(label.c_str(), done, total);
            return !EditorProgress::WasCancelled();
        });
#else
    ScriptUtils::ReloadAllScriptFiles();
#endif

    if (restartComponents)
    {
        // Start script instances again
        const int startTotal = (int)scripts.size();
        for (uint32_t i = 0; i < scripts.size(); ++i)
        {
#if EDITOR
            std::string label = std::string("Restarting ") + scripts[i]->GetScriptClassName();
            EditorProgress::Step(label.c_str(), (int)i, startTotal);
#endif
            scripts[i]->StartScript();
            scripts[i]->SetScriptProperties(scriptProps[i]);
        }
    }

    // Resume incremental GC. Don't force a full collection here — that would
    // immediately re-fire any finalizers we just deferred, defeating the point.
    // Let the next normal allocation drive collection at a stable boundary.
    if (L != nullptr)
    {
        lua_gc(L, LUA_GCRESTART, 0);
    }

#if EDITOR
    EditorProgress::End();
#endif

    LogDebug("--Reloaded All Scripts--");

#endif
}

void SetScriptHotReloadEnabled(bool enabled)
{
#if EDITOR
    GetMutableEngineConfig()->mScriptHotReload = enabled;
    if (GetFileWatcher())
    {
        GetFileWatcher()->SetEnabled(enabled);
    }
#endif
}

bool IsScriptHotReloadEnabled()
{
#if EDITOR
    return GetEngineConfig()->mScriptHotReload;
#endif
    return false;
}

void SetPaused(bool paused)
{
    sEngineState.mPaused = paused;
}

bool IsPaused()
{
    return sEngineState.mPaused;
}

void FrameStep()
{
    sEngineState.mFrameStep = true;
}

void SetTimeDilation(float timeDilation)
{
    sEngineState.mTimeDilation = timeDilation;
}

float GetTimeDilation()
{
    return sEngineState.mTimeDilation;
}

void GarbageCollect()
{
    ScriptUtils::GarbageCollect();
    AssetManager::Get()->RefSweep();
}

void GatherGlobalProperties(std::vector<Property>& props)
{
    Renderer::Get()->GatherProperties(props);

#if EDITOR
    GetEditorState()->GatherProperties(props);
#endif
}

void SetScreenOrientation(ScreenOrientation mode)
{
    SYS_SetScreenOrientation(mode);
}

ScreenOrientation GetScreenOrientation()
{
    return SYS_GetScreenOrientation();
}

void WriteProjectFile(const std::string& path, const std::string& newName)
{
    if (path.empty())
    {
        LogError("WriteProjectFile: empty path");
        return;
    }

    // Read existing lines so we preserve assets= / solution= / unknown keys.
    std::vector<std::string> lines;
    bool replacedNameLine = false;
    {
        FILE* f = fopen(path.c_str(), "r");
        if (f != nullptr)
        {
            char buf[4096];
            while (fgets(buf, sizeof(buf), f) != nullptr)
            {
                lines.emplace_back(buf);
            }
            fclose(f);
        }
    }

    const std::string newNameLine = "name=" + newName + "\n";
    for (std::string& line : lines)
    {
        if (line.compare(0, 5, "name=") == 0)
        {
            line = newNameLine;
            replacedNameLine = true;
        }
    }
    if (!replacedNameLine)
    {
        lines.insert(lines.begin(), newNameLine);
    }

    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr)
    {
        LogError("WriteProjectFile: failed to open %s for writing", path.c_str());
        return;
    }
    for (const std::string& line : lines)
    {
        fputs(line.c_str(), f);
    }
    fclose(f);
}

void WriteEngineConfig(std::string path)
{
    if (path == "")
    {
        if (GetEngineState()->mProjectDirectory != "")
        {
            path = GetEngineState()->mProjectDirectory + "/Config.ini";
        }
    }

    if (path == "")
    {
        LogError("Cannot save config. Invalid project directory");
        return;
    }

    // Write out an Engine.ini file which is used by Standalone game exe.
    FILE* configIni = fopen(path.c_str(), "w");
    if (configIni != nullptr)
    {
        std::string projName = sEngineConfig.mProjectName;
        if (projName == "")
        {
            projName = GetEngineState()->mProjectName;
        }

        fprintf(configIni, "Project=%s\n", projName.c_str());
        //fprintf(configIni, "Standalone=%d\n", sEngineConfig.mStandalone);

        fprintf(configIni, "DefaultScene=%s\n", sEngineConfig.mDefaultScene.c_str());
        fprintf(configIni, "DefaultEditorScene=%s\n", sEngineConfig.mDefaultEditorScene.c_str());
        fprintf(configIni, "DefaultLoadingScene=%s\n", sEngineConfig.mDefaultLoadingScene.c_str());
        fprintf(configIni, "LoadingMinDisplaySeconds=%f\n", sEngineConfig.mLoadingMinDisplaySeconds);
        fprintf(configIni, "LoadingTimeoutSeconds=%f\n", sEngineConfig.mLoadingTimeoutSeconds);
        fprintf(configIni, "GameCode=%u\n", sEngineConfig.mGameCode);
        fprintf(configIni, "Version=%u\n", sEngineConfig.mVersion);
        fprintf(configIni, "WindowWidth=%u\n", sEngineConfig.mWindowWidth);
        fprintf(configIni, "WindowHeight=%u\n", sEngineConfig.mWindowHeight);

        fprintf(configIni, "Fullscreen=%d\n", sEngineConfig.mFullscreen);
        fprintf(configIni, "ValidateGraphics=%d\n", sEngineConfig.mValidateGraphics);
        fprintf(configIni, "LinearColorSpace=%d\n", sEngineConfig.mLinearColorSpace);
        fprintf(configIni, "PackageForSteam=%d\n", sEngineConfig.mPackageForSteam);
        fprintf(configIni, "UseAssetRegistry=%d\n", sEngineConfig.mUseAssetRegistry);
        fprintf(configIni, "Logging=%d\n", sEngineConfig.mLogging);
        fprintf(configIni, "LogToFile=%d\n", sEngineConfig.mLogToFile);

        fprintf(configIni, "LqMaxTextureSize=%d\n", sEngineConfig.mLqMaxTextureSize);
        fprintf(configIni, "LqEnableMipMaps=%d\n", sEngineConfig.mLqEnableMipMaps);

        fprintf(configIni, "EditorInterfaceScale=%f\n", sEngineConfig.mEditorInterfaceScale);
        fprintf(configIni, "ScriptHotReload=%d\n", sEngineConfig.mScriptHotReload);
        fprintf(configIni, "CSharpScripting=%d\n", sEngineConfig.mCSharpScripting);
        fprintf(configIni, "ColorScale=%d\n", sEngineConfig.mColorScale);
        fprintf(configIni, "Icon=%s\n", sEngineConfig.mIconPath.c_str());

        fclose(configIni);
        configIni = nullptr;
    }
}

void ReadEngineConfig(std::string path)
{
    // Config is generally read twice:
    // (1) When game/editor is first launched, Config.ini is read in working directory.
    //     or if a project commandline arg was passed, the config is read from that directory.
    // (2) Whenever a project is loaded, ProjectDir/Config.ini is read.
    if (path == "")
    {
        // Initial Config.ini is loaded from working directory in packaged game.
        path = "Config.ini";

        // But if we pass in a project via commandline when running unpackaged,
        // use the project directory to search for Config.ini.
        const std::string& projPath = sEngineConfig.mProjectPath;
        std::string projDir = projPath.substr(0, projPath.find_last_of("/\\") + 1);
        std::string projIni = projDir + "Config.ini";
        const bool projIniExists = SYS_DoesFileExist(projIni.c_str(), true);
        if (projIniExists)
        {
            path = projIni;
        }
    }

    Stream iniStream;
#if PLATFORM_3DS
    // The working directory on 3DS is the root of the SD card, which every homebrew
    // title shares. A Config.ini left there by another project names that project,
    // and this title would then load it instead of its own. What ships inside the
    // title (romfs) wins; a loose file is only the fallback.
    iniStream.ReadFile(path.c_str(), true);

    if (iniStream.GetSize() == 0)
    {
        iniStream.ReadFile(path.c_str(), false);
    }
#else
    // First check non-nonembedded files
    iniStream.ReadFile(path.c_str(), false);

    // If no loose config, check the embedded config (for instance, on 3DS's romfs)
    if (iniStream.GetSize() == 0)
    {
        iniStream.ReadFile(path.c_str(), true);
    }
#endif

    // Attempt to read embedded config in executable
    if (iniStream.GetSize() == 0 &&
        GetEngineConfig()->mEmbeddedConfig != nullptr &&
        GetEngineConfig()->mEmbeddedConfigSize > 0)
    {
        iniStream.SetExternalData(GetEngineConfig()->mEmbeddedConfig, GetEngineConfig()->mEmbeddedConfigSize);
    }

    if (iniStream.GetSize() > 0)
    {
        char key[MAX_PATH_SIZE] = {};
        char value[MAX_PATH_SIZE] = {};

        std::string keyStr;
        std::string valueStr;

        auto strToBool = [](const std::string& str)
            {
                if (str == "true") return true;
                if (str == "false") return false;

                int32_t intVal = atoi(str.c_str());
                return (intVal != 0);
            };

        // %[^\n] (not %s) so values containing spaces — e.g. Project=Updater Launcher Demo
        // or Icon=Some Icon Path.png — are read whole instead of truncated at whitespace.
        while (iniStream.Scan("%[^=]=%[^\n]", key, value) != -1)
        {
            keyStr = key;
            valueStr = value;

            if (keyStr == "Project")
                sEngineConfig.mProjectName = value;
            else if (keyStr == "DefaultScene")
                sEngineConfig.mDefaultScene = value;
            else if (keyStr == "DefaultEditorScene")
                sEngineConfig.mDefaultEditorScene = value;
            else if (keyStr == "DefaultLoadingScene")
                sEngineConfig.mDefaultLoadingScene = value;
            else if (keyStr == "LoadingMinDisplaySeconds")
                sEngineConfig.mLoadingMinDisplaySeconds = (float)atof(value);
            else if (keyStr == "LoadingTimeoutSeconds")
                sEngineConfig.mLoadingTimeoutSeconds = (float)atof(value);
            else if (keyStr == "GameCode")
                sEngineConfig.mGameCode = (uint32_t)atoi(value);
            else if (keyStr == "Version")
                sEngineConfig.mVersion = (uint32_t)atoi(value);
            else if (keyStr == "WindowWidth")
                sEngineConfig.mWindowWidth = atoi(value);
            else if (keyStr == "WindowHeight")
                sEngineConfig.mWindowHeight = atoi(value);

            else if (keyStr == "Fullscreen")
                sEngineConfig.mFullscreen = strToBool(value);
            else if (keyStr == "ValidateGraphics")
                sEngineConfig.mValidateGraphics = strToBool(value);
            else if (keyStr == "LinearColorSpace")
                sEngineConfig.mLinearColorSpace = strToBool(value);
            else if (keyStr == "PackageForSteam")
                sEngineConfig.mPackageForSteam = strToBool(value);
            else if (keyStr == "UseAssetRegistry")
                sEngineConfig.mUseAssetRegistry = strToBool(value);
            else if (keyStr == "Logging")
                sEngineConfig.mLogging = strToBool(value);
            else if (keyStr == "LogToFile")
                sEngineConfig.mLogToFile = strToBool(value);

            else if (keyStr == "LqMaxTextureSize")
                sEngineConfig.mLqMaxTextureSize = atoi(value);
            else if (keyStr == "LqEnableMipMaps")
                sEngineConfig.mLqEnableMipMaps = strToBool(value);

            else if (keyStr == "EditorInterfaceScale")
            {
                sEngineConfig.mEditorInterfaceScale = (float)atof(value);
                sEngineConfig.mEditorInterfaceScaleExplicit = true;
            }
            else if (keyStr == "ScriptHotReload")
                sEngineConfig.mScriptHotReload = strToBool(value);
            else if (keyStr == "CSharpScripting")
                sEngineConfig.mCSharpScripting = strToBool(value);
            else if (keyStr == "ColorScale")
                sEngineConfig.mColorScale = atoi(value);
            else if (keyStr == "Icon")
                sEngineConfig.mIconPath = value;

            strcpy(key, "");
            strcpy(value, "");
        }

        // On consoles, force UseAssetRegistry=true for faster loading performance.
        bool forceAssetRegistry =
            GetPlatform() == Platform::Android ||
            GetPlatform() == Platform::GameCube ||
            GetPlatform() == Platform::Wii ||
            GetPlatform() == Platform::N3DS;

        // Addon-target console builds (PSP, PS2, Dreamcast, ...) must also use the
        // registry. They are POLYPHASE_PLATFORM_ADDON builds that don't map to a
        // Platform enum above, and on PSP directory scanning is not just slow —
        // sceIoDread silently drops entries when file I/O is interleaved, so some
        // assets never register (symptom: the configured default scene isn't found
        // and it falls back to SC_Default). The registry avoids the scan entirely.
#if defined(POLYPHASE_PLATFORM_ADDON)
        forceAssetRegistry = true;
#endif

        if (forceAssetRegistry)
        {
            // Use the asset registry to make loading faster. On consoles, scanning the SD card directories
            // can be extremely slow. Android used to require the asset registry, but I did add support for
            // iterating over the assets directory via Java. It's still probably faster to use the asset registry though.
            sEngineConfig.mUseAssetRegistry = true;
        }

        Renderer* renderer = Renderer::Get();
        if (renderer)
        {
            Renderer::Get()->SetColorScale((float)sEngineConfig.mColorScale);
        }
    }
}

void ResetEngineConfig()
{
    sEngineConfig = EngineConfig();
}

#if LUA_ENABLED
lua_State* GetLua()
{
    return sEngineState.mLua;
}
#endif

// W1: Entry-point block (GameMain + main/WinMain/android_main) is gated out of
// the engine DLL build. When POLYPHASE_DLL_BUILD=1 (set only in Engine.vcxproj's
// Debug Shared / Release Shared configs), the DLL has no main and does not call
// Oct* hooks; the consuming exe (Standalone with POLYPHASE_DLL_CONSUMER=1)
// provides its own copy. All static-lib configs (Win/Android/3DS/Wii/GCN/Linux)
// keep this block compiled exactly as before — bit-identical output.
#if !POLYPHASE_DLL_BUILD

#if !EDITOR
void GameMain(int32_t argc, char** argv)
{
    sEngineState.mArgC = argc;
    sEngineState.mArgV = argv;

#if PLATFORM_MAC
    // Launched from Finder / `open`, a bundled game starts with cwd=/ while its
    // Config.ini and content sit in Contents/Resources. Pivot there before the
    // config is read.
    if (!SYS_DoesFileExist("Config.ini", false))
    {
        std::string resources = SYS_GetBundleResourcePath();
        if (resources != "")
        {
            SYS_SetWorkingDirectory(resources);
        }
    }
#endif

    ReadCommandLineArgs(argc, argv);
    OctPreInitialize(sEngineConfig);
    ReadEngineConfig();
    Initialize();
    OctPostInitialize();

    EnableConsole(true);
    EnableConsole(false);

    bool loop = true;
    while (loop)
    {
        OctPreUpdate();
        loop = Update();
        OctPostUpdate();
    }

    OctPreShutdown();
    Shutdown();
    OctPostShutdown();
}
#endif

// Polyphase main function — gated out when the build is driven by an addon
// runtime (e.g. PSP via Main_PSP.cpp). The addon provides its own `int main`
// with platform-specific entry decorations (PSP_MODULE_INFO etc.) and calls
// GameMain() directly.
#if !defined(POLYPHASE_PLATFORM_ADDON)

#if PLATFORM_WINDOWS && !_DEBUG && !EDITOR
int32_t WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR pCmdLine, int32_t nCmdShow)
{
    int32_t argc = __argc;
    char** argv = __argv;
#elif PLATFORM_ANDROID
void android_main(struct android_app* state)
{
    sEngineState.mSystem.mState = state;

    int32_t argc = 0;
    char** argv = nullptr;

    // For now, just enable validation
    //GetEngineConfig()->mValidateGraphics = true;

#else
int main(int argc, char** argv)
{
#endif

#if EDITOR
    EditorMain(argc, argv);
#else
    GameMain(argc, argv);
#endif

#if PLATFORM_ANDROID
    exit(0);
#else
    return 0;
#endif
}

#endif // !POLYPHASE_PLATFORM_ADDON

#endif  // !POLYPHASE_DLL_BUILD
