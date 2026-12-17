#include "ScriptUtils.h"
#include "Script.h"
#include "AssetManager.h"
#include "ContentObfuscation.h"
#include "ContentPak.h"
#include "System/System.h"
#include "LuaBindings/Node_Lua.h"
#include "Plugins/RuntimePluginManager.h"

#if EDITOR
#include "LuaDebugger/LuaDebugger.h"
#endif

#include <cstring>

std::unordered_map<std::string, std::string> ScriptUtils::sLoadedLuaFiles;
std::unordered_set<std::string> ScriptUtils::sLoadingLuaFiles;
EmbeddedFile* ScriptUtils::sEmbeddedScripts = nullptr;
uint32_t ScriptUtils::sNumEmbeddedScripts = 0;
uint32_t ScriptUtils::sNumScriptInstances = 0;
bool ScriptUtils::sBreakOnScriptError = false;

static std::string AppendLuaExtension(const std::string& str)
{
    std::string ret = str;
    if (ret.length() < 4 ||
    ret.compare(ret.length() - 4, 4, ".lua") != 0)
    {
        ret.append(".lua");
    }

    return ret;
}

bool ScriptUtils::IsScriptLoaded(const std::string& className)
{
    return sLoadedLuaFiles.find(className) != sLoadedLuaFiles.end();
}

bool ScriptUtils::ReloadScriptFile(const std::string& fileName)
{
    std::string className = GetClassNameFromFileName(fileName);

    auto it = sLoadedLuaFiles.find(className);
    if (it != sLoadedLuaFiles.end())
    {
        sLoadedLuaFiles.erase(it);
    }

    bool success = LoadScriptFile(fileName, className);

    return success;
}

#if LUA_ENABLED
// Message handler for CallLuaFunc: turns "file:line: message" into the message
// plus the chain of calls that led there.
static int LuaTracebackHandler(lua_State* L)
{
    const char* message = lua_tostring(L, 1);
    if (message == nullptr)
    {
        return 1;
    }

#if EDITOR
    // The debugger's pause sentinel is matched by its text: pass it on untouched.
    if (std::strstr(message, LuaDebugger::GetPauseSentinel()) != nullptr)
    {
        return 1;
    }
#endif

    luaL_traceback(L, L, message, 1);
    return 1;
}
#endif

bool ScriptUtils::CallLuaFunc(int numArgs, int numResults)
{
    bool success = true;

#if LUA_ENABLED
    lua_State* L = GetLua();

    // The handler sits under the function and its arguments, and comes off again
    // once the call is over whether it failed or not.
    const int handlerIndex = lua_gettop(L) - numArgs;
    lua_pushcfunction(L, LuaTracebackHandler);
    lua_insert(L, handlerIndex);

    const int status = lua_pcall(L, numArgs, numResults, handlerIndex);
    lua_remove(L, handlerIndex);

    if (status)
    {
        const char* errMsg = lua_tostring(L, -1);

#if EDITOR
        // The in-engine Lua debugger uses a sentinel error to longjmp out of
        // a paused script. Swallow it silently -- it's not a real error.
        if (errMsg != nullptr && std::strstr(errMsg, LuaDebugger::GetPauseSentinel()) != nullptr)
        {
            lua_pop(L, 1); // pop the sentinel error
            return false;
        }
#endif

        if (errMsg)
        {
            LogError("Lua Error:\n%s", errMsg);
        }
        if (sBreakOnScriptError) { OCT_ASSERT(0); }

        // lua_pcall leaves the error object on the stack. Callbacks that error
        // every frame (a bad network/http handler, say) would otherwise grow
        // the stack without bound.
        lua_pop(L, 1);
        success = false;
    }
#endif

    return success;
}

bool ScriptUtils::LoadScriptFile(const std::string& fileName, const std::string& className, bool reportMissingClass)
{
    bool successful = false;

    // Sanity check: Lua identifiers can't contain '.'. If the caller derived
    // className via an old code path (or pre-fix logic that stripped the
    // extension before the directory split), we'll get something like
    // "com.polyphase.formats" -- which lua_getglobal can never match.
    // Recompute from fileName so the load still has a chance of succeeding,
    // and log the bad input so we can find the rogue caller.
    if (className.find('.') != std::string::npos)
    {
        std::string fixed = GetClassNameFromFileName(fileName);
        if (fixed != className && fixed.find('.') == std::string::npos)
        {
            LogWarning("LoadScriptFile: caller passed malformed className '%s' for file '%s' "
                       "(contains '.'); recomputing to '%s'. Fix the caller -- class names "
                       "cannot contain dots.",
                       className.c_str(), fileName.c_str(), fixed.c_str());
            return LoadScriptFile(fileName, fixed, reportMissingClass);
        }
        // Couldn't recover -- both the passed-in className and the recomputed one
        // are malformed. Bail loudly so the bad call site can be found.
        LogError("LoadScriptFile: malformed className '%s' for file '%s'. Lua class names "
                 "cannot contain '.'. Most likely the fileName is wrong (e.g. the addon "
                 "directory path was passed instead of a script path under it).",
                 className.c_str(), fileName.c_str());
        return false;
    }

    // Check if file is already being loaded (circular Script.Require() dependency)
    if (sLoadingLuaFiles.find(fileName) != sLoadingLuaFiles.end())
    {
        LogDebug("Ignoring request to load %s as it is already in the process of being loaded. (Cyclical Script.Require()?)", fileName.c_str());
        return false;
    }

#if LUA_ENABLED
    sLoadingLuaFiles.insert(fileName);

    lua_State* L = GetLua();
    successful = RunScript(fileName.c_str());

    if (successful)
    {
        // Assign the __index metamethod to itself, so that tables with the class metatable
        // will have access to its methods/properties.
        lua_getglobal(L, className.c_str());
        if (lua_istable(L, -1))
        {
            int classTableIdx = lua_gettop(L);

            // Set class flag (doing a raw set here just to make sure it goes on the actual class table.
            char classFlag[64];
            snprintf(classFlag, 64, "cf%s", className.c_str());
            lua_pushstring(L, classFlag);
            lua_pushboolean(L, true);
            lua_rawset(L, classTableIdx);

            lua_pushvalue(L, classTableIdx);
            lua_setfield(L, classTableIdx, "__index");

            lua_pop(L, 1);

            successful = true;
        }
        else
        {
            // No global table named className. For a class script that's a real
            // error; for a module/library/boot script swept off disk it's the
            // normal shape, so don't spam the log with it.
            if (reportMissingClass)
            {
                LogError("Could not find table named %s in script file %s", className.c_str(), AppendLuaExtension(fileName).c_str());
            }
            else
            {
                LogDebug("%s defines no class table -- treating as a module script.", AppendLuaExtension(fileName).c_str());
            }

            lua_pop(L, 1);
            successful = false;
        }
    }

    sLoadingLuaFiles.erase(fileName);

    if (successful)
    {
        sLoadedLuaFiles[className] = fileName;
    }
#endif

    return successful;
}

// Scan <projectDir>/Packages/*/Scripts/<dir>/ recursively and append every
// .lua to outFileNames as "Packages/<addonName>/<relpathFromScriptsRoot>"
// (no .lua suffix — matches the fileName format Script components serialize
// and the one RunScript's Packages/ branch expects).
static void GatherAddonScriptFilesRecursive(
    const std::string& addonName,
    const std::string& addonScriptsRoot,
    const std::string& subDir,
    std::vector<std::string>& outFileNames)
{
    std::string fullDir = addonScriptsRoot + subDir;
    std::vector<std::string> subDirs;

    DirEntry dirEntry = {};
    SYS_OpenDirectory(fullDir, dirEntry);

    while (dirEntry.mValid)
    {
        if (dirEntry.mDirectory)
        {
            if (dirEntry.mFilename[0] != '.')
            {
                subDirs.push_back(dirEntry.mFilename);
            }
        }
        else
        {
            const char* ext = strrchr(dirEntry.mFilename, '.');
            if (ext != nullptr && strcmp(ext, ".lua") == 0)
            {
                std::string baseName(dirEntry.mFilename, ext - dirEntry.mFilename);
                outFileNames.push_back("Packages/" + addonName + "/" + subDir + baseName);
            }
        }

        SYS_IterateDirectory(dirEntry);
    }

    SYS_CloseDirectory(dirEntry);

    for (const std::string& s : subDirs)
    {
        GatherAddonScriptFilesRecursive(addonName, addonScriptsRoot, subDir + s + "/", outFileNames);
    }
}

bool ScriptUtils::IsReloadExcludedScript(const std::string& fileName)
{
    // These are run exactly once, by Engine::Initialize / LoadProject. The
    // reload sweep walks every .lua on disk, so without this filter Ctrl+R
    // re-executes them -- and their side effects outlive the reload:
    //   StartLuaPanda -> LuaPanda.start() reopens the VS Code socket and
    //                    lua_sethook's LuaPanda's own hook over the top of
    //                    LuaDebugger's, which only installs at boot.
    //   LuaPanda      -> a fresh chunk orphans the closure the live hook holds
    //                    and re-wraps coroutine.create one layer deeper.
    //   EngineStartup / Startup -> one-shot boot hooks; re-running them
    //                    re-applies whatever the project did at load time.
    //   DataAssetTemplate -> a copy-me template, never a class.
    static const char* kExcluded[] =
    {
        "EngineStartup",
        "Startup",
        "StartLuaPanda",
        "LuaPanda",
        "DataAssetTemplate",
    };

    std::string className = GetClassNameFromFileName(fileName);

    for (uint32_t i = 0; i < sizeof(kExcluded) / sizeof(kExcluded[0]); ++i)
    {
        if (className == kExcluded[i])
        {
            return true;
        }
    }

    return false;
}

void ScriptUtils::ReloadAllScriptFiles(const ReloadProgressFn& onProgress)
{
    std::vector<std::string> fileNames;

    // Snapshot the existing loaded set (preserving each entry's full fileName so
    // addon-scoped scripts re-route through RunScript's Packages/ branch on reload).
    for (const auto& kv : sLoadedLuaFiles)
    {
        if (!IsReloadExcludedScript(kv.second))
        {
            fileNames.push_back(kv.second);
        }
    }

    // Everything queued so far came from sLoadedLuaFiles, i.e. it loaded as a
    // class script at least once. A missing class table on those IS an error.
    // Files appended below are discovered on disk and may legitimately be
    // plain modules, so their class-table check stays quiet.
    const size_t numKnownClassScripts = fileNames.size();

    std::unordered_set<std::string> alreadyQueued(fileNames.begin(), fileNames.end());

    // Also queue every script reachable from disk so the reload sweep covers
    // any script that was loaded into Lua via a path that bypassed
    // LoadScriptFile (notably Lua require()), AND so brand-new .lua files
    // dropped under any of the three roots show up without a restart.
    // Mirrors the three roots the asset picker (GetAvailableScriptFiles)
    // walks: Engine scripts, project scripts, addon scripts.
    auto queueFromRoot = [&](const std::string& root, const std::string& stripPrefix)
    {
        std::vector<std::string> found;
        AssetManager::Get()->GatherScriptFiles(root, found);
        for (std::string& f : found)
        {
            if (f.rfind(stripPrefix, 0) == 0)
            {
                f.erase(0, stripPrefix.size());
            }
            if (!IsReloadExcludedScript(f) && alreadyQueued.insert(f).second)
            {
                fileNames.push_back(f);
            }
        }
    };

    // Engine/Scripts/Foo.lua -> "Foo.lua"
    queueFromRoot("Engine/Scripts/", "Engine/Scripts/");

    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    if (!projectDir.empty())
    {
        // <projectDir>/Scripts/Foo.lua -> "Foo.lua"
        queueFromRoot(projectDir + "Scripts/", projectDir + "Scripts/");

        // Packages/<addon>/Scripts/Foo.lua -> "Packages/<addon>/Foo" (no .lua suffix —
        // matches the fileName format RunScript's Packages/ branch expects and
        // that Script components serialize).
        std::string packagesDir = projectDir + "Packages/";
        DirEntry pkgEntry = {};
        SYS_OpenDirectory(packagesDir, pkgEntry);

        while (pkgEntry.mValid)
        {
            if (pkgEntry.mDirectory &&
                pkgEntry.mFilename[0] != '.')
            {
                std::string addonName = pkgEntry.mFilename;
                std::string addonScriptsRoot = packagesDir + addonName + "/Scripts/";
                if (DoesDirExist(addonScriptsRoot.c_str()))
                {
                    std::vector<std::string> addonFiles;
                    GatherAddonScriptFilesRecursive(addonName, addonScriptsRoot, "", addonFiles);
                    for (const std::string& f : addonFiles)
                    {
                        if (!IsReloadExcludedScript(f) && alreadyQueued.insert(f).second)
                        {
                            fileNames.push_back(f);
                        }
                    }
                }
            }

            SYS_IterateDirectory(pkgEntry);
        }

        SYS_CloseDirectory(pkgEntry);
    }

    sLoadedLuaFiles.clear();

    const int total = (int)fileNames.size();
    for (uint32_t i = 0; i < fileNames.size(); ++i)
    {
        if (onProgress && !onProgress(fileNames[i], (int)i, total))
        {
            // Caller requested cancel. Stop reloading further files; any
            // not-yet-reloaded files keep their previous code. The
            // restart-phase in ReloadAllScripts still runs so live scripts
            // are not left stopped.
            break;
        }
        std::string className = GetClassNameFromFileName(fileNames[i]);
        LoadScriptFile(fileNames[i], className, size_t(i) < numKnownClassScripts);
    }

    // This doesn't re-gather the NetFuncs for this script file.
}

void ScriptUtils::ClearLoadedScripts()
{
    sLoadedLuaFiles.clear();
}

void ScriptUtils::LoadAllScripts()
{
    LoadScriptDirectory(".", true);
}

void ScriptUtils::LoadScriptDirectory(const std::string& dirName, bool recurse)
{
    std::string rootScriptDir = GetEngineState()->mProjectDirectory + "Scripts/";
    std::string scriptDirName = dirName;

    if (scriptDirName.size() > 0 &&
        scriptDirName[scriptDirName.size() - 1] != '/')
    {
        scriptDirName += "/";
    }

    std::string scriptDir = rootScriptDir + scriptDirName;

    std::vector<std::string> subDirectories;
    DirEntry dirEntry = {};

    SYS_OpenDirectory(scriptDir, dirEntry);

    while (dirEntry.mValid)
    {
        if (dirEntry.mDirectory)
        {
            if (dirEntry.mFilename[0] != '.')
            {
                subDirectories.push_back(dirEntry.mFilename);
            }
        }
        else
        {
            const char* extension = strrchr(dirEntry.mFilename, '.');

            if (extension != nullptr &&
                strcmp(extension, ".lua") == 0)
            {
                Stream stream;
                std::string relPath = scriptDirName + dirEntry.mFilename;

                std::string className = ScriptUtils::GetClassNameFromFileName(relPath);

                if (!ScriptUtils::IsScriptLoaded(className))
                {
                    ScriptUtils::LoadScriptFile(relPath, className);
                }
            }
        }

        SYS_IterateDirectory(dirEntry);
    }

    SYS_CloseDirectory(dirEntry);

    if (recurse)
    {
        // Discover scripts of subdirectories.
        for (uint32_t i = 0; i < subDirectories.size(); ++i)
        {
            std::string nextDirPath = scriptDirName + subDirectories[i] + "/";
            LoadScriptDirectory(nextDirPath, recurse);
        }
    }
}

std::string ScriptUtils::GetClassNameFromFileName(const std::string& fileName)
{
    // Two ABI-fragile inputs reach this function:
    //   1. "Characters/Monster/Goblin.lua"                    -> "Goblin"
    //   2. "Packages/com.<vendor>.<group>.<name>/Foo[.lua]"   -> "Foo"
    //
    // Earlier versions did find_last_of('.') BEFORE find_last_of('/'). For (2)
    // that walked into a dotted directory name and produced
    // "com.<vendor>.<group>" instead of the script's basename, after which
    // lua_getglobal failed to find the class table.
    //
    // Defensive rules now:
    //   - Strip directory FIRST so the dot search only ever sees the basename.
    //   - Accept both '/' and '\\' as separators so Windows-authored paths
    //     normalise correctly.
    //   - Strip the trailing extension ONLY if it is literally ".lua". Stripping
    //     any-last-dot meant a malformed input (e.g. the bare addon directory
    //     "Packages/com.polyphase.formats.gaussiansplat") silently sliced into
    //     the addon name — the function would "succeed" with a corrupted class
    //     name and the failure looked like a Lua bug instead of a path bug.
    std::string className = fileName;

    size_t slashLoc = className.find_last_of("/\\");
    if (slashLoc != std::string::npos)
    {
        className = className.substr(slashLoc + 1);
    }

    if (className.size() >= 4 &&
        className.compare(className.size() - 4, 4, ".lua") == 0)
    {
        className.resize(className.size() - 4);
    }

    return className;
}

void ScriptUtils::SetEmbeddedScripts(EmbeddedFile* embeddedScripts, uint32_t numEmbeddedScripts)
{
    sEmbeddedScripts = embeddedScripts;
    sNumEmbeddedScripts = numEmbeddedScripts;
}

EmbeddedFile* ScriptUtils::FindEmbeddedScript(const std::string& className)
{
    EmbeddedFile* retFile = nullptr;

    for (uint32_t i = 0; i < sNumEmbeddedScripts; ++i)
    {
        if (className == sEmbeddedScripts[i].mName)
        {
            retFile = &sEmbeddedScripts[i];
            break;
        }
    }

    return retFile;
}

// Scripts may be packed into Content.pak, in which case there is nothing on disk
// to stat. Check the archive first, then fall back to the filesystem so loose and
// packed builds both resolve.
static bool ScriptFileExists(const std::string& path)
{
    return ContentPak::Exists(path.c_str()) || SYS_DoesFileExist(path.c_str(), true);
}

// A Static build obfuscates the embedded script table too. The caller already
// holds a copy of the rodata bytes, so this decodes in place. Disk and pak
// sources need nothing -- Stream::ReadFile decodes on the way in.
static bool DecodeEmbeddedScript(std::string& source, const char* className)
{
    if (!ContentObfuscation::IsContainer(source.data(), uint32_t(source.size())))
    {
        return true;
    }

    uint32_t decodedSize = 0;

    if (!ContentObfuscation::DecodeInPlace(&source[0], uint32_t(source.size()), &decodedSize, nullptr))
    {
        LogError("Failed to decode obfuscated script: %s", className);
        return false;
    }

    source.resize(decodedSize);
    return true;
}

bool ScriptUtils::ReadScriptSource(const char* fileName, std::string& outSource)
{
    outSource.clear();

    const std::string className = GetClassNameFromFileName(fileName);
    const std::string relativeFileName = AppendLuaExtension(className);

    if (sEmbeddedScripts != nullptr &&
        sNumEmbeddedScripts > 0)
    {
        EmbeddedFile* embeddedScript = FindEmbeddedScript(className);

        if (embeddedScript != nullptr)
        {
            outSource.assign(embeddedScript->mData, embeddedScript->mSize);
            return DecodeEmbeddedScript(outSource, className.c_str());
        }
    }

    // Only the two plain roots. RunScript's extra Packages/{addon}/{script}
    // resolution exists for scene-authored script paths; a require() module
    // name is always a bare class name, so it never reaches those branches.
    const std::string candidates[] =
    {
        GetEngineState()->mProjectDirectory + "Scripts/" + relativeFileName,
        GetEngineContentDir("Scripts/") + relativeFileName
    };

    for (const std::string& path : candidates)
    {
        if (ScriptFileExists(path))
        {
            Stream luaStream;
            luaStream.ReadFile(path.c_str(), true);
            outSource.assign(luaStream.GetData(), luaStream.GetSize());
            return true;
        }
    }

    return false;
}

bool ScriptUtils::RunScript(const char* fileName, Datum* ret)
{
    bool successful = false;

#if LUA_ENABLED
    lua_State* L = GetLua();

    std::string relativeFileName = AppendLuaExtension(fileName);

    bool fileExists = false;
    std::string className = GetClassNameFromFileName(fileName);
    EmbeddedFile* embeddedScript = nullptr;

    if (sEmbeddedScripts != nullptr &&
        sNumEmbeddedScripts > 0)
    {
        embeddedScript = FindEmbeddedScript(className);
        fileExists = (embeddedScript != nullptr);
    }

    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    std::string fullFileName = projectDir + "Scripts/" + relativeFileName;

    if (!fileExists)
    {
        fileExists = ScriptFileExists(fullFileName);
    }

    // Check for Packages/{packageName}/{scriptName} path format
    // fileName could be "Packages/MyAddon/MyScript" or just "MyScript"
    // The actual file is at {projectDir}/Packages/{packageName}/Scripts/{scriptName}.lua
    if (!fileExists && strncmp(fileName, "Packages/", 9) == 0)
    {
        // Parse out the package name and script name
        // Format: "Packages/{packageName}/{scriptName}"
        const char* afterPackages = fileName + 9; // Skip "Packages/"
        const char* secondSlash = strchr(afterPackages, '/');

        if (secondSlash != nullptr)
        {
            // Extract package name (between "Packages/" and the second slash)
            std::string packageName(afterPackages, secondSlash - afterPackages);
            // Extract script name (after the second slash)
            std::string scriptName = secondSlash + 1;
            if (scriptName.length() < 4 || scriptName.compare(scriptName.length() - 4, 4, ".lua") != 0)
            {
                scriptName.append(".lua");
            }

            // Build the full path: {projectDir}/Packages/{packageName}/Scripts/{scriptName}.lua
            fullFileName = projectDir + "Packages/" + packageName + "/Scripts/" + scriptName;
            fileExists = ScriptFileExists(fullFileName);

            // Tolerant fallback: a scene may carry a legacy package name (e.g. the addon
            // was renamed since the scene was authored). Scan every Packages/* dir for
            // a matching Scripts/{scriptName}.lua and use the first hit.
            if (!fileExists)
            {
                DirEntry pkgDir = {};
                SYS_OpenDirectory(projectDir + "Packages/", pkgDir);
                while (pkgDir.mValid)
                {
                    if (pkgDir.mDirectory && pkgDir.mFilename[0] != '.')
                    {
                        std::string candidate = projectDir + "Packages/" + pkgDir.mFilename
                                              + "/Scripts/" + scriptName;
                        if (ScriptFileExists(candidate))
                        {
                            fullFileName = candidate;
                            fileExists = true;
                            break;
                        }
                    }
                    SYS_IterateDirectory(pkgDir);
                }
                SYS_CloseDirectory(pkgDir);
            }
        }
    }

    if (!fileExists)
    {
        // Fall back to Engine script directory. GetEngineContentDir also handles
        // the console case where the package was deployed into a per-project
        // folder, so Engine/ sits beside the project rather than at the root.
        fullFileName = GetEngineContentDir("Scripts/") + relativeFileName;
        fileExists = ScriptFileExists(fullFileName);
    }

    if (fileExists)
    {
        LogDebug("Loading script: %s", className.c_str());

        std::string luaString;

        if (embeddedScript != nullptr)
        {
            luaString.assign(embeddedScript->mData, embeddedScript->mSize);

            if (!DecodeEmbeddedScript(luaString, className.c_str()))
            {
                return false;
            }
        }
        else
        {
            Stream luaStream;
            luaStream.ReadFile(fullFileName.c_str(), true);
            luaString.assign(luaStream.GetData(), luaStream.GetSize());
        }

        // The chunk runs with LUA_MULTRET, so a module-style script ("return M")
        // leaves its results on the stack -- and a failed load leaves the error
        // object. Neither was ever popped, so every reload sweep grew the main
        // thread's stack by a slot per script. Snapshot the top, restore it below.
        const int stackTop = lua_gettop(L);

        std::string chunkName = "@" + className + ".lua";
        if (luaL_loadbuffer(L, luaString.c_str(), luaString.size(), chunkName.c_str()) || lua_pcall(L, 0, LUA_MULTRET, 0))
        {
            const char* errMsg = lua_tostring(L, -1);
            if (errMsg)
            {
                LogError("Lua Load Error (%s):\n%s", className.c_str(), errMsg);
            }
            if (sBreakOnScriptError) { OCT_ASSERT(0); }
        }
        else
        {
            successful = true;
        }

        if (successful && ret != nullptr && lua_gettop(L) > stackTop)
        {
            LuaObjectToDatum(L, -1, *ret);
        }

        lua_settop(L, stackTop);
    }
#endif

    return successful;
}

uint32_t ScriptUtils::GetNextScriptInstanceNumber()
{
    uint32_t retNum = sNumScriptInstances;
    ++sNumScriptInstances;
    return retNum;
}

void ScriptUtils::CallMethod(Node* node, const char* funcName, uint32_t numParams, const Datum** params, Datum* ret)
{
    lua_State* L = GetLua();

    Node_Lua::Create(L, node);
    OCT_ASSERT(lua_isuserdata(L, -1));
    lua_getfield(L, -1, funcName);

    // Only call the function if it has been defined.
    if (lua_isfunction(L, -1))
    {
        // Push self param
        lua_pushvalue(L, -2);

        for (uint32_t i = 0; i < numParams; ++i)
        {
            LuaPushDatum(L, *params[i]);
        }

        int totalParams = numParams + 1; // Always pass self table
        int numReturns = (ret != nullptr) ? 1 : 0;
        bool success = CallLuaFunc(totalParams, numReturns);

        if (ret != nullptr && success)
        {
            LuaObjectToDatum(L, -1, *ret);
            lua_pop(L, 1);
        }
    }
    else
    {
        lua_pop(L, 1);
    }

    lua_pop(L, 1);
}

void ScriptUtils::SetBreakOnScriptError(bool enableBreak)
{
    sBreakOnScriptError = enableBreak;
}

void ScriptUtils::GarbageCollect()
{
#if LUA_ENABLED
    lua_State* L = GetLua();

    lua_getglobal(L, "collectgarbage");
    OCT_ASSERT(lua_isfunction(L, -1));

    lua_pushstring(L, "collect");

    CallLuaFunc(1);
#endif
}

Datum ScriptUtils::GetField(Node* node, const char* key)
{
    Datum ret;

#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    Node_Lua::Create(L, node);
    OCT_ASSERT(lua_isuserdata(L, -1));
    lua_getfield(L, -1, key);

    LuaObjectToDatum(L, -1, ret);

    // Pop field and userdata
    lua_pop(L, 2);
#endif

    return ret;
}

void ScriptUtils::SetField(Node* node, const char* key, const Datum& value)
{
#if LUA_ENABLED
    lua_State* L = GetLua();

    Node_Lua::Create(L, node);
    OCT_ASSERT(lua_isuserdata(L, -1));

    LuaPushDatum(L, value);
    lua_setfield(L, -2, key);

    // Pop userdata
    lua_pop(L, 1);
#endif
}

Datum ScriptUtils::GetField(Node* node, int32_t key)
{
    Datum ret;

#if LUA_ENABLED
    lua_State* L = GetLua();

    Node_Lua::Create(L, node);
    OCT_ASSERT(lua_isuserdata(L, -1));
    lua_geti(L, -1, key);

    LuaObjectToDatum(L, -1, ret);

    // Pop field and userdata
    lua_pop(L, 2);
#endif

    return ret;
}

void ScriptUtils::SetField(Node* node, int32_t key, const Datum& value)
{
#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    Node_Lua::Create(L, node);
    OCT_ASSERT(lua_isuserdata(L, -1));

    LuaPushDatum(L, value);
    lua_seti(L, -2, key);

    // Pop userdata
    lua_pop(L, 1);
#endif
}

Datum ScriptUtils::GetField(const char* table, const char* key)
{
    Datum ret;

#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    lua_getglobal(L, table);
    OCT_ASSERT(lua_istable(L, -1));
    lua_getfield(L, -1, key);

    LuaObjectToDatum(L, -1, ret);

    // Pop field and instance table
    lua_pop(L, 2);
#endif

    return ret;
}

void ScriptUtils::SetField(const char* table, const char* key, const Datum& value)
{
#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    lua_getglobal(L, table);
    OCT_ASSERT(lua_istable(L, -1));

    LuaPushDatum(L, value);
    lua_setfield(L, -2, key);

    // Pop instance table
    lua_pop(L, 1);
#endif
}

Datum ScriptUtils::GetField(const char* table, int32_t key)
{
    Datum ret;

#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    lua_getglobal(L, table);
    OCT_ASSERT(lua_istable(L, -1));
    lua_geti(L, -1, key);

    LuaObjectToDatum(L, -1, ret);

    // Pop field and instance table
    lua_pop(L, 2);
#endif

    return ret;
}

void ScriptUtils::SetField(const char* table, int32_t key, const Datum& value)
{
#if LUA_ENABLED
    lua_State* L = GetLua();

    // Grab the script instance table
    lua_getglobal(L, table);
    OCT_ASSERT(lua_istable(L, -1));

    LuaPushDatum(L, value);
    lua_seti(L, -2, key);

    // Pop instance table
    lua_pop(L, 1);
#endif
}


void ScriptUtils::DumpStack()
{
    lua_State* L = GetLua();

    // Taken from https://www.lua.org/pil/24.2.3.html

    LogWarning("===== LUA STACK =====");

    int i;
    int top = lua_gettop(L);
    for (i = 1; i <= top; i++)
    {
        int t = lua_type(L, i);
        switch (t)
        {
        case LUA_TSTRING:
            LogWarning("[%d] `%s'", i, lua_tostring(L, i));
            break;

        case LUA_TBOOLEAN:
            LogWarning("[%d] %s", i, lua_toboolean(L, i) ? "true" : "false");
            break;

        case LUA_TNUMBER:
            LogWarning("[%d] %g", i, lua_tonumber(L, i));
            break;

        default:
            LogWarning("[%d] %s", i, lua_typename(L, t));
            break;
        }
    }

    LogWarning("=====================");

}

