// Included by ControllerServerRoutes.cpp: shares its static JSON and lookup helpers.
//
// Routes an agent needs to build and test a whole game: types, undo, batching,
// prefabs, scripts, Lua, simulated input, frame stepping, selection, the editor
// camera, projects and builds. See .llm/ControlServer.md.

#include "AssetDir.h"
#include "ScriptUtils.h"
#include "Input/Input.h"
#include "Input/InputMap.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

Platform StringToPlatform(const char* str); // Engine.cpp

extern "C"
{
#include "lua.h"
#include "lauxlib.h"
}

// ---------------------------------------------------------------------------
// Input and stepping that outlive one request. Applied every editor tick.
// ---------------------------------------------------------------------------

struct ControllerHeldInput
{
    int32_t mCode = 0;
    int32_t mFramesLeft = -1;   // -1 = until released
};

struct ControllerGamepadAxis
{
    int32_t mGamepad = 0;
    int32_t mAxis = 0;
    float mValue = 0.0f;
};

struct ControllerGamepadButton
{
    int32_t mGamepad = 0;
    int32_t mButton = 0;
    int32_t mFramesLeft = -1;
};

static std::vector<ControllerHeldInput> sHeldKeys;
static std::vector<ControllerHeldInput> sHeldMouseButtons;
static std::vector<ControllerGamepadAxis> sGamepadAxes;
static std::vector<ControllerGamepadButton> sGamepadButtons;
static int32_t sPendingFrameSteps = 0;

static bool sMouseExclusive = false;
static int32_t sPendingMouseDeltaX = 0;
static int32_t sPendingMouseDeltaY = 0;

// Set as the engine's post-input callback, so presses land after INP_Update has
// cleared the previous frame's "just pressed" list and before the game reads it,
// and after the OS pump has added any real mouse movement.
void ControllerInputTick()
{
    for (size_t i = 0; i < sHeldKeys.size();)
    {
        ControllerHeldInput& held = sHeldKeys[i];
        if (held.mFramesLeft == 0)
        {
            INP_ClearKey(held.mCode);
            sHeldKeys.erase(sHeldKeys.begin() + i);
            continue;
        }
        if (!INP_IsKeyDown(held.mCode))
        {
            INP_SetKey(held.mCode);
        }
        if (held.mFramesLeft > 0)
        {
            --held.mFramesLeft;
        }
        ++i;
    }

    for (size_t i = 0; i < sHeldMouseButtons.size();)
    {
        ControllerHeldInput& held = sHeldMouseButtons[i];
        if (held.mFramesLeft == 0)
        {
            INP_ClearMouseButton(held.mCode);
            sHeldMouseButtons.erase(sHeldMouseButtons.begin() + i);
            continue;
        }
        if (!INP_IsMouseButtonDown(held.mCode))
        {
            INP_SetMouseButton(held.mCode);
        }
        if (held.mFramesLeft > 0)
        {
            --held.mFramesLeft;
        }
        ++i;
    }

    InputState& input = GetEngineState()->mInput;
    for (const ControllerGamepadAxis& axis : sGamepadAxes)
    {
        input.mGamepads[axis.mGamepad].mConnected = true;
        input.mGamepads[axis.mGamepad].mAxes[axis.mAxis] = axis.mValue;
    }
    for (size_t i = 0; i < sGamepadButtons.size();)
    {
        ControllerGamepadButton& held = sGamepadButtons[i];
        input.mGamepads[held.mGamepad].mConnected = true;
        input.mGamepads[held.mGamepad].mButtons[held.mButton] = (held.mFramesLeft == 0) ? 0 : 1;
        if (held.mFramesLeft == 0)
        {
            sGamepadButtons.erase(sGamepadButtons.begin() + i);
            continue;
        }
        if (held.mFramesLeft > 0)
        {
            --held.mFramesLeft;
        }
        ++i;
    }

    if (sMouseExclusive)
    {
        input.mMouseDeltaX = sPendingMouseDeltaX;
        input.mMouseDeltaY = sPendingMouseDeltaY;
    }
    else if (sPendingMouseDeltaX != 0 || sPendingMouseDeltaY != 0)
    {
        input.mMouseDeltaX += sPendingMouseDeltaX;
        input.mMouseDeltaY += sPendingMouseDeltaY;
    }
    sPendingMouseDeltaX = 0;
    sPendingMouseDeltaY = 0;
}

void ControllerGameTick()
{
    if (sPendingFrameSteps > 0)
    {
        FrameStep();
        --sPendingFrameSteps;
    }
}

static void ReleaseAllControllerInput()
{
    for (const ControllerHeldInput& held : sHeldKeys)
    {
        INP_ClearKey(held.mCode);
    }
    for (const ControllerHeldInput& held : sHeldMouseButtons)
    {
        INP_ClearMouseButton(held.mCode);
    }
    sHeldKeys.clear();
    sHeldMouseButtons.clear();
    InputState& input = GetEngineState()->mInput;
    for (const ControllerGamepadAxis& axis : sGamepadAxes)
    {
        input.mGamepads[axis.mGamepad].mAxes[axis.mAxis] = 0.0f;
    }
    for (const ControllerGamepadButton& held : sGamepadButtons)
    {
        input.mGamepads[held.mGamepad].mButtons[held.mButton] = 0;
    }
    sGamepadAxes.clear();
    sGamepadButtons.clear();
    sMouseExclusive = false;
    sPendingMouseDeltaX = 0;
    sPendingMouseDeltaY = 0;
}

// GetKeyCodeName returns a dash for codes with no key.
static bool IsNamedKey(const char* name)
{
    return name != nullptr && name[0] != '\0' && (unsigned char)name[0] < 0x80 && strcmp(name, "-") != 0;
}

// A key by its InputMap name ("W", "Space", "Left Shift"), case ignored, or a raw code.
static int32_t ResolveKeyCode(const crow::json::rvalue& value)
{
    if (value.t() == crow::json::type::Number)
    {
        return static_cast<int32_t>(value.i());
    }
    std::string wanted = value.s();
    std::transform(wanted.begin(), wanted.end(), wanted.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    for (int32_t code = 0; code < INPUT_MAX_KEYS; ++code)
    {
        const char* name = InputMap::GetKeyCodeName(code);
        if (!IsNamedKey(name))
        {
            continue;
        }
        std::string candidate = name;
        std::transform(candidate.begin(), candidate.end(), candidate.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (candidate == wanted)
        {
            return code;
        }
    }
    return -1;
}

static void HoldInput(std::vector<ControllerHeldInput>& list, int32_t code, int32_t frames)
{
    for (ControllerHeldInput& held : list)
    {
        if (held.mCode == code)
        {
            held.mFramesLeft = frames;
            return;
        }
    }
    list.push_back({ code, frames });
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

template <typename Fn>
static crow::response RunOnMainThread(ControllerServer* server, Fn fn)
{
    RETURN_IF_SHUTTING_DOWN(server);
    auto future = server->QueueCommand(std::move(fn));
    return crow::response(200, "application/json", WaitForCommand(future));
}

// Paths inside a batch never went through the HTTP layer, so a client that encodes
// a node name the way it would for a real request needs it decoded here.
static std::string UrlDecode(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '%' && i + 2 < text.size() && isxdigit((unsigned char)text[i + 1]) && isxdigit((unsigned char)text[i + 2]))
        {
            out += char(std::stoi(text.substr(i + 1, 2), nullptr, 16));
            i += 2;
        }
        else
        {
            out += text[i];
        }
    }
    return out;
}

// The same move as dragging an asset onto a folder in the browser.
static std::string MoveAssetStub(AssetStub* stub, AssetDir* dir)
{
    if (stub->mDirectory == dir)
    {
        return "";
    }
    if (stub->mEngineAsset || dir->mEngineDir || dir->mAddonDir)
    {
        return "Engine and addon assets stay where they are";
    }
    const std::string newPath = dir->mPath + stub->mName + ".oct";
    if (SYS_DoesFileExist(newPath.c_str(), false))
    {
        return "Already a file there: " + newPath;
    }
    if (!SYS_Rename(stub->mPath.c_str(), newPath.c_str()))
    {
        return "Could not move " + stub->mPath + " to " + newPath;
    }
    stub->mDirectory->RemoveAssetStub(stub);
    dir->mAssetStubs.push_back(stub);
    stub->mDirectory = dir;
    stub->mPath = newPath;
    return "";
}

static void GatherDirAssets(AssetDir* dir, std::vector<AssetStub*>& outStubs)
{
    outStubs.insert(outStubs.end(), dir->mAssetStubs.begin(), dir->mAssetStubs.end());
    for (AssetDir* child : dir->mChildDirs)
    {
        GatherDirAssets(child, outStubs);
    }
}

static bool SameProjectPath(const std::string& a, const std::string& b)
{
    std::error_code error;
    return !a.empty() && !b.empty() && std::filesystem::equivalent(a, b, error) && !error;
}

static std::string SuccessJson()
{
    crow::json::wvalue j;
    j["success"] = true;
    return j.dump();
}

// Code execution and file writes stay off the network even under -bind.
static bool IsLocalOnlyRouteAllowed()
{
    return ControllerServer::Get() != nullptr && ControllerServer::Get()->IsLoopbackOnly();
}

static const char* kLocalOnlyError = "This route only works when the server is bound to loopback";

// A path under <project>/Scripts/, or empty when it would leave that folder.
static std::string ResolveScriptPath(const std::string& relative)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::path(GetEngineState()->mProjectDirectory) / "Scripts";
    const fs::path rel(relative);
    if (relative.empty() || rel.is_absolute() || rel.has_root_name())
    {
        return "";
    }
    for (const fs::path& part : rel)
    {
        if (part == "..")
        {
            return "";
        }
    }
    return (root / rel).generic_string();
}

// Lua's own message for a chunk that doesn't compile, or empty.
static std::string LuaSyntaxError(const std::string& source, const std::string& chunkName)
{
    lua_State* L = GetLua();
    if (L == nullptr)
    {
        return "";
    }
    std::string message;
    if (luaL_loadbuffer(L, source.c_str(), source.size(), chunkName.c_str()) != LUA_OK)
    {
        const char* text = lua_tostring(L, -1);
        message = text ? text : "Lua syntax error";
    }
    lua_pop(L, 1);
    return message;
}

static Property* FindPropertyByName(std::vector<Property>& props, const std::string& name)
{
    for (Property& prop : props)
    {
        if (prop.mName == name)
        {
            return &prop;
        }
    }
    return nullptr;
}

static std::string ResizeVectorProperty(std::vector<Property>& props, const std::string& body)
{
    auto parsed = crow::json::load(body);
    if (!parsed || !parsed.has("name") || !parsed.has("count"))
    {
        return ErrorJson("Missing 'name' or 'count'").dump();
    }
    Property* prop = FindPropertyByName(props, parsed["name"].s());
    if (prop == nullptr)
    {
        return ErrorJson("Property not found").dump();
    }
    if (!prop->IsVector())
    {
        return ErrorJson("Property is not an array").dump();
    }
    const int64_t count = parsed["count"].i();
    if (count < prop->mMinCount || count > prop->mMaxCount)
    {
        return ErrorJson("Count must be between " + std::to_string(prop->mMinCount) + " and " + std::to_string(prop->mMaxCount)).dump();
    }
    prop->ResizeVector(static_cast<uint32_t>(count));
    return SuccessJson();
}

// ---------------------------------------------------------------------------
// Routes
// ---------------------------------------------------------------------------

static void RegisterGameRoutes(ControllerApp& app, ControllerServer* server)
{
    // --- Discovery ---------------------------------------------------------
    CROW_ROUTE(app, "/api/types").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            crow::json::wvalue::list nodes;
            for (Factory* factory : Node::GetFactoryList())
            {
                nodes.push_back(std::string(factory->GetClassName()));
            }
            crow::json::wvalue::list assets;
            for (Factory* factory : Asset::GetFactoryList())
            {
                assets.push_back(std::string(factory->GetClassName()));
            }
            crow::json::wvalue j;
            j["nodes"] = std::move(nodes);
            j["assets"] = std::move(assets);
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/input/keys").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            crow::json::wvalue::list keys;
            for (int32_t code = 0; code < INPUT_MAX_KEYS; ++code)
            {
                const char* name = InputMap::GetKeyCodeName(code);
                if (IsNamedKey(name))
                {
                    keys.push_back(std::string(name));
                }
            }
            crow::json::wvalue j;
            j["keys"] = std::move(keys);
            return j.dump();
        });
    });

    // --- Undo --------------------------------------------------------------
    CROW_ROUTE(app, "/api/undo").methods("POST"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            ActionManager::Get()->Undo();
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/redo").methods("POST"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            ActionManager::Get()->Redo();
            return SuccessJson();
        });
    });

    // --- Batch: many calls in one request, in order ------------------------
    CROW_ROUTE(app, "/api/batch").methods("POST"_method)
    ([&app, server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);
        auto parsed = crow::json::load(req.body);
        if (!parsed || !parsed.has("requests"))
        {
            return crow::response(200, "application/json", ErrorJson("Missing 'requests' array").dump());
        }
        const bool stopOnError = !parsed.has("stopOnError") || parsed["stopOnError"].b();

        crow::json::wvalue::list results;
        bool stopped = false;
        for (const crow::json::rvalue& item : parsed["requests"])
        {
            std::string path = item["path"].s();
            if (path.rfind("/api/batch", 0) == 0)
            {
                return crow::response(200, "application/json", ErrorJson("Batches can't nest").dump());
            }

            crow::request sub;
            sub.method = ::method_from_string(std::string(item["method"].s()).c_str());
            sub.raw_url = path;
            sub.url = UrlDecode(path.substr(0, path.find('?')));
            sub.url_params = crow::query_string(path);
            sub.body = item.has("body") ? crow::json::wvalue(item["body"]).dump() : "";

            crow::response res;
            app.handle_full(sub, res);

            crow::json::wvalue result;
            result["path"] = path;
            result["status"] = res.code;
            auto body = crow::json::load(res.body);
            if (body)
            {
                result["body"] = crow::json::wvalue(body);
            }
            else
            {
                result["body"] = res.body;
            }
            results.push_back(std::move(result));

            if (stopOnError && body && body.t() == crow::json::type::Object && body.has("error"))
            {
                stopped = true;
                break;
            }
        }

        crow::json::wvalue j;
        j["stopped"] = stopped;
        j["results"] = std::move(results);
        return crow::response(200, "application/json", j.dump());
    });

    // --- Nodes -------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/duplicate").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }
            // A copy of the root goes under the root: it's the only other place in the scene.
            Node* parent = node->GetParent() != nullptr ? node->GetParent() : node;
            ControllerActionGroup undoStep("Duplicate Node");
            Node* copy = ActionManager::Get()->EXE_SpawnNode(node);
            if (copy == nullptr)
            {
                return ErrorJson("Could not duplicate: " + nodeName).dump();
            }
            if (copy->GetParent() == nullptr)
            {
                ActionManager::Get()->EXE_AttachNode(copy, parent, -1, -1);
            }
            auto parsed = crow::json::load(body);
            if (parsed && parsed.has("name"))
            {
                copy->SetName(parsed["name"].s());
            }
            return NodeToJson(copy).dump();
        });
    });

    CROW_ROUTE(app, "/api/nodes/<string>/properties/resize").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string nodeName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [nodeName, body]() -> std::string
        {
            Node* node = FindNodeByIdentifier(GetWorld(0), nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }
            std::vector<Property> props;
            node->GatherProperties(props);
            return ResizeVectorProperty(props, body);
        });
    });

    CROW_ROUTE(app, "/api/assets/<string>/properties/resize").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string assetName = name;
        std::string body = req.body;
        return RunOnMainThread(server, [assetName, body]() -> std::string
        {
            Asset* asset = LoadAsset(assetName);
            if (asset == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }
            std::vector<Property> props;
            asset->GatherProperties(props);
            return ResizeVectorProperty(props, body);
        });
    });

    // --- Asset folders -----------------------------------------------------
    CROW_ROUTE(app, "/api/assets/directories").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path'").dump();
            }
            AssetDir* dir = AssetManager::Get()->FindProjectDirectory();
            if (dir == nullptr)
            {
                return ErrorJson("No project directory").dump();
            }
            std::stringstream parts{ std::string(parsed["path"].s()) };
            std::string part;
            while (std::getline(parts, part, '/'))
            {
                if (part.empty() || part == "." )
                {
                    continue;
                }
                if (part == "..")
                {
                    return ErrorJson("Path can't leave the project").dump();
                }
                dir = dir->CreateSubdirectory(part);
                std::error_code error;
                std::filesystem::create_directories(dir->mPath, error);
                if (error)
                {
                    return ErrorJson("Could not create " + dir->mPath + ": " + error.message()).dump();
                }
            }
            crow::json::wvalue j;
            j["success"] = true;
            j["path"] = dir->mPath;
            return j.dump();
        });
    });

    // POST /api/directories/delete — { path, recursive }. A folder with assets in it only
    // goes with recursive true. A tab showing one of its scenes closes, unless it's the
    // scene you're on.
    CROW_ROUTE(app, "/api/directories/delete").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path'").dump();
            }
            const std::string path = parsed["path"].s();
            AssetDir* dir = AssetManager::Get()->GetAssetDirFromPath(path);
            if (dir == nullptr)
            {
                return ErrorJson("Asset directory not found: " + path).dump();
            }
            if (dir == AssetManager::Get()->FindProjectDirectory() || dir->mEngineDir || dir->mAddonDir)
            {
                return ErrorJson("Can't delete this folder: " + path).dump();
            }

            std::vector<AssetStub*> stubs;
            GatherDirAssets(dir, stubs);
            const bool recursive = parsed.has("recursive") && parsed["recursive"].b();
            if (!stubs.empty() && !recursive)
            {
                return ErrorJson(path + " has " + std::to_string(stubs.size()) + " assets in it. Pass recursive true to delete them too").dump();
            }
            auto isDoomed = [&stubs](const EditScene& scene)
            {
                return scene.mSceneAsset.Get() != nullptr &&
                       std::any_of(stubs.begin(), stubs.end(), [&scene](AssetStub* stub) { return stub->mAsset == scene.mSceneAsset.Get(); });
            };
            EditScene* current = GetEditorState()->GetEditScene();
            if (current != nullptr && isDoomed(*current))
            {
                return ErrorJson("Open another scene first: " + current->mSceneAsset.Get()->GetName() + " is in this folder").dump();
            }
            std::vector<EditScene>& tabs = GetEditorState()->mEditScenes;
            for (int32_t i = int32_t(tabs.size()) - 1; i >= 0; --i)
            {
                if (isDoomed(tabs[i]))
                {
                    GetEditorState()->CloseEditScene(i);
                }
            }

            const std::string diskPath = dir->mPath;
            for (AssetStub* stub : stubs)
            {
                ActionManager::Get()->DeleteAsset(stub);
            }
            ActionManager::Get()->DeleteAssetDir(dir);

            std::error_code error;
            std::filesystem::remove_all(diskPath, error);
            if (error)
            {
                return ErrorJson("Folder removed but still on disk: " + diskPath + ": " + error.message()).dump();
            }
            crow::json::wvalue j;
            j["success"] = true;
            j["deletedAssets"] = stubs.size();
            return j.dump();
        });
    });

    // POST /api/assets/<name>/move — { directory, name }: another folder, a new name, or both.
    CROW_ROUTE(app, "/api/assets/<string>/move").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string body = req.body;
        std::string assetName = name;
        return RunOnMainThread(server, [body, assetName]() -> std::string
        {
            auto parsed = crow::json::load(body);
            AssetStub* stub = AssetManager::Get()->GetAssetStub(assetName);
            if (!parsed || stub == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }
            if (parsed.has("directory"))
            {
                const std::string directory = parsed["directory"].s();
                AssetDir* dir = directory.empty() ? AssetManager::Get()->FindProjectDirectory()
                                                  : AssetManager::Get()->GetAssetDirFromPath(directory);
                if (dir == nullptr)
                {
                    return ErrorJson("Asset directory not found: " + directory).dump();
                }
                const std::string error = MoveAssetStub(stub, dir);
                if (!error.empty())
                {
                    return ErrorJson(error).dump();
                }
            }
            if (parsed.has("name") && std::string(parsed["name"].s()) != stub->mName)
            {
                const std::string newName = parsed["name"].s();
                if (stub->mEngineAsset)
                {
                    return ErrorJson("Engine assets can't be renamed: " + assetName).dump();
                }
                if (AssetManager::Get()->DoesAssetExist(newName))
                {
                    return ErrorJson("An asset is already called " + newName).dump();
                }
                if (stub->mAsset == nullptr)
                {
                    AssetManager::Get()->LoadAsset(*stub);
                }
                if (stub->mAsset == nullptr || !AssetManager::Get()->RenameAsset(stub->mAsset, newName))
                {
                    return ErrorJson("Could not rename " + assetName).dump();
                }
                // RenameAsset only renames in memory. Saving writes <newName>.oct and removes
                // the old file, as the asset browser's Rename does; without it the asset gets
                // its old name back from the file on the next load (a restart, a headless build,
                // the packaged game).
                AssetManager::Get()->SaveAsset(*stub);
            }
            crow::json::wvalue j;
            j["success"] = true;
            j["name"] = stub->mName;
            j["path"] = stub->mPath;
            return j.dump();
        });
    });

    // POST /api/assets/<name>/copy — { name, directory }: a save-as. The copy gets its own
    // uuid, and a number after the name if the name is taken.
    CROW_ROUTE(app, "/api/assets/<string>/copy").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        std::string body = req.body;
        std::string assetName = name;
        return RunOnMainThread(server, [body, assetName]() -> std::string
        {
            auto parsed = crow::json::load(body);
            AssetStub* source = AssetManager::Get()->GetAssetStub(assetName);
            if (!parsed || source == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }
            if (!parsed.has("name"))
            {
                return ErrorJson("Missing 'name'").dump();
            }

            AssetDir* dir = source->mDirectory;
            if (parsed.has("directory"))
            {
                const std::string directory = parsed["directory"].s();
                dir = directory.empty() ? AssetManager::Get()->FindProjectDirectory()
                                        : AssetManager::Get()->GetAssetDirFromPath(directory);
                if (dir == nullptr)
                {
                    return ErrorJson("Asset directory not found: " + directory).dump();
                }
            }

            const std::string newName = parsed["name"].s();
            if (AssetManager::Get()->DoesAssetExist(newName))
            {
                return ErrorJson("An asset is already called " + newName).dump();
            }
            GetEditorState()->DuplicateAsset(source, newName.c_str());
            AssetStub* copy = AssetManager::Get()->GetAssetStub(newName);
            if (copy == nullptr)
            {
                return ErrorJson("Failed to copy " + assetName).dump();
            }
            const std::string error = MoveAssetStub(copy, dir);
            if (!error.empty())
            {
                return ErrorJson(error).dump();
            }
            crow::json::wvalue j;
            j["success"] = true;
            j["name"] = copy->mName;
            j["path"] = copy->mPath;
            return j.dump();
        });
    });

    // --- Scripts -----------------------------------------------------------
    CROW_ROUTE(app, "/api/scripts").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            namespace fs = std::filesystem;
            const fs::path root = fs::path(GetEngineState()->mProjectDirectory) / "Scripts";
            crow::json::wvalue::list files;
            std::error_code error;
            if (fs::exists(root, error))
            {
                for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root, error))
                {
                    if (entry.is_regular_file() && entry.path().extension() == ".lua")
                    {
                        files.push_back(fs::relative(entry.path(), root).generic_string());
                    }
                }
            }
            crow::json::wvalue j;
            j["scripts"] = std::move(files);
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/scripts/read").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path'").dump();
            }
            const std::string path = ResolveScriptPath(parsed["path"].s());
            if (path.empty())
            {
                return ErrorJson("Path must stay inside Scripts/").dump();
            }
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                return ErrorJson("Script not found: " + path).dump();
            }
            std::stringstream content;
            content << file.rdbuf();
            crow::json::wvalue j;
            j["content"] = content.str();
            return j.dump();
        });
    });

    // Refuses Lua that doesn't compile and leaves the file alone, unless force is set.
    CROW_ROUTE(app, "/api/scripts/write").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path") || !parsed.has("content"))
            {
                return ErrorJson("Missing 'path' or 'content'").dump();
            }
            const std::string relative = parsed["path"].s();
            const std::string path = ResolveScriptPath(relative);
            if (path.empty())
            {
                return ErrorJson("Path must stay inside Scripts/").dump();
            }
            const std::string content = parsed["content"].s();
            const bool force = parsed.has("force") && parsed["force"].b();
            const std::string syntax = LuaSyntaxError(content, "@" + relative);
            if (!syntax.empty() && !force)
            {
                return ErrorJson(syntax).dump();
            }
            std::error_code error;
            std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file)
            {
                return ErrorJson("Could not write " + path).dump();
            }
            file << content;
            file.close();
            const bool reloaded = ScriptUtils::ReloadScriptFile(relative);
            crow::json::wvalue j;
            j["success"] = true;
            j["reloaded"] = reloaded;
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/scripts/reload").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (parsed && parsed.has("path"))
            {
                crow::json::wvalue j;
                j["success"] = ScriptUtils::ReloadScriptFile(parsed["path"].s());
                return j.dump();
            }
            ScriptUtils::ReloadAllScriptFiles();
            return SuccessJson();
        });
    });

    // Runs in the live Lua state, so it can read the game while it plays.
    CROW_ROUTE(app, "/api/lua/eval").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("code"))
            {
                return ErrorJson("Missing 'code'").dump();
            }
            lua_State* L = GetLua();
            if (L == nullptr)
            {
                return ErrorJson("Lua is not running").dump();
            }
            const std::string code = parsed["code"].s();
            const int top = lua_gettop(L);

            // An expression first, so "return" isn't needed to see a value.
            const std::string asExpression = "return " + code;
            if (luaL_loadbuffer(L, asExpression.c_str(), asExpression.size(), "=eval") != LUA_OK)
            {
                lua_pop(L, 1);
                if (luaL_loadbuffer(L, code.c_str(), code.size(), "=eval") != LUA_OK)
                {
                    const std::string message = lua_tostring(L, -1);
                    lua_settop(L, top);
                    return ErrorJson(message).dump();
                }
            }
            if (lua_pcall(L, 0, LUA_MULTRET, 0) != LUA_OK)
            {
                const char* text = lua_tostring(L, -1);
                const std::string message = text ? text : "Lua error";
                lua_settop(L, top);
                return ErrorJson(message).dump();
            }
            crow::json::wvalue::list results;
            const int end = lua_gettop(L);
            for (int i = top + 1; i <= end; ++i)
            {
                size_t length = 0;
                const char* text = luaL_tolstring(L, i, &length);
                results.push_back(std::string(text ? text : "", length));
                lua_pop(L, 1);
            }
            lua_settop(L, top);
            crow::json::wvalue j;
            j["results"] = std::move(results);
            return j.dump();
        });
    });

    // --- Simulated input ---------------------------------------------------
    // { "events": [ {"type":"key","key":"W","action":"down"}, ... ] }
    //   key / mouseButton: action down, up, or tap (+ frames, default 2)
    //   mouseMove: dx, dy (relative) or x, y (absolute)
    //   mouseDelta: dx, dy for one frame, what mouse look reads
    //   mouseExclusive: value true shuts out the real mouse until /api/input/release
    //   scroll: delta
    //   gamepadAxis: gamepad, axis, value    gamepadButton: gamepad, button, action, frames
    CROW_ROUTE(app, "/api/input").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("events"))
            {
                return ErrorJson("Missing 'events'").dump();
            }
            for (const crow::json::rvalue& event : parsed["events"])
            {
                const std::string type = event["type"].s();
                const std::string action = event.has("action") ? std::string(event["action"].s()) : "tap";
                const int32_t frames = event.has("frames") ? static_cast<int32_t>(event["frames"].i()) : 2;
                const int32_t heldFrames = (action == "down") ? -1 : (action == "up" ? 0 : frames);

                if (type == "key")
                {
                    const int32_t code = ResolveKeyCode(event["key"]);
                    if (code < 0)
                    {
                        return ErrorJson("Unknown key. GET /api/input/keys lists them").dump();
                    }
                    HoldInput(sHeldKeys, code, heldFrames);
                }
                else if (type == "mouseButton")
                {
                    HoldInput(sHeldMouseButtons, static_cast<int32_t>(event["button"].i()), heldFrames);
                }
                else if (type == "mouseMove")
                {
                    int32_t x = 0;
                    int32_t y = 0;
                    INP_GetMousePosition(x, y);
                    if (event.has("x")) x = static_cast<int32_t>(event["x"].i());
                    if (event.has("y")) y = static_cast<int32_t>(event["y"].i());
                    if (event.has("dx")) x += static_cast<int32_t>(event["dx"].i());
                    if (event.has("dy")) y += static_cast<int32_t>(event["dy"].i());
                    INP_SetMousePosition(x, y);
                }
                else if (type == "mouseDelta")
                {
                    sPendingMouseDeltaX += static_cast<int32_t>(event["dx"].i());
                    sPendingMouseDeltaY += static_cast<int32_t>(event["dy"].i());
                }
                else if (type == "mouseExclusive")
                {
                    sMouseExclusive = event["value"].b();
                }
                else if (type == "scroll")
                {
                    INP_SetScrollWheelDelta(static_cast<int32_t>(event["delta"].i()));
                }
                else if (type == "gamepadAxis" || type == "gamepadButton")
                {
                    const int32_t gamepad = event.has("gamepad") ? static_cast<int32_t>(event["gamepad"].i()) : 0;
                    if (gamepad < 0 || gamepad >= INPUT_MAX_GAMEPADS)
                    {
                        return ErrorJson("Gamepad index out of range").dump();
                    }
                    if (type == "gamepadAxis")
                    {
                        const int32_t axis = static_cast<int32_t>(event["axis"].i());
                        if (axis < 0 || axis >= GAMEPAD_AXIS_COUNT)
                        {
                            return ErrorJson("Axis out of range").dump();
                        }
                        const float value = static_cast<float>(event["value"].d());
                        sGamepadAxes.erase(std::remove_if(sGamepadAxes.begin(), sGamepadAxes.end(),
                            [&](const ControllerGamepadAxis& a) { return a.mGamepad == gamepad && a.mAxis == axis; }), sGamepadAxes.end());
                        sGamepadAxes.push_back({ gamepad, axis, value });
                    }
                    else
                    {
                        const int32_t button = static_cast<int32_t>(event["button"].i());
                        if (button < 0 || button >= GAMEPAD_BUTTON_COUNT)
                        {
                            return ErrorJson("Button out of range").dump();
                        }
                        // One entry per button, or an "up" leaves the earlier "down" holding it.
                        bool found = false;
                        for (ControllerGamepadButton& held : sGamepadButtons)
                        {
                            if (held.mGamepad == gamepad && held.mButton == button)
                            {
                                held.mFramesLeft = heldFrames;
                                found = true;
                            }
                        }
                        if (!found)
                        {
                            sGamepadButtons.push_back({ gamepad, button, heldFrames });
                        }
                    }
                }
                else
                {
                    return ErrorJson("Unknown event type: " + type).dump();
                }
            }
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/input/release").methods("POST"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            ReleaseAllControllerInput();
            return SuccessJson();
        });
    });

    // --- Play control ------------------------------------------------------
    CROW_ROUTE(app, "/api/play/state").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            EditorState* state = GetEditorState();
            crow::json::wvalue j;
            j["playing"] = state->mPlayInEditor;
            j["paused"] = state->mPaused;
            j["timeScale"] = GetTimeDilation();
            j["time"] = GetAppClock()->GetTime();
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/play/step").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            const int32_t frames = (parsed && parsed.has("frames")) ? static_cast<int32_t>(parsed["frames"].i()) : 1;
            sPendingFrameSteps += std::max(frames, 0);
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/play/timescale").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("scale"))
            {
                return ErrorJson("Missing 'scale'").dump();
            }
            SetTimeDilation(static_cast<float>(parsed["scale"].d()));
            return SuccessJson();
        });
    });

    // --- Selection and the editor camera -----------------------------------
    CROW_ROUTE(app, "/api/selection").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            crow::json::wvalue::list nodes;
            for (Node* node : GetEditorState()->GetSelectedNodes())
            {
                nodes.push_back(NodeToJson(node));
            }
            crow::json::wvalue j;
            j["nodes"] = std::move(nodes);
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/selection").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("nodes"))
            {
                return ErrorJson("Missing 'nodes'").dump();
            }
            GetEditorState()->SetSelectedNode(nullptr);
            for (const crow::json::rvalue& item : parsed["nodes"])
            {
                const std::string name = item.s();
                Node* node = FindNodeByIdentifier(GetWorld(0), name);
                if (node == nullptr)
                {
                    return ErrorJson("Node not found: " + name).dump();
                }
                GetEditorState()->AddSelectedNode(node, false);
            }
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/editor/camera").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            Camera3D* camera = GetEditorState()->GetEditorCamera();
            if (camera == nullptr)
            {
                return ErrorJson("No editor camera").dump();
            }
            return NodeToJson(camera).dump();
        });
    });

    // { position?: [x,y,z], rotation?: [x,y,z], lookAt?: [x,y,z] }
    CROW_ROUTE(app, "/api/editor/camera").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            Camera3D* camera = GetEditorState()->GetEditorCamera();
            auto parsed = crow::json::load(body);
            if (camera == nullptr || !parsed)
            {
                return ErrorJson("No editor camera or bad JSON").dump();
            }
            if (parsed.has("position"))
            {
                camera->SetWorldPosition(JsonToVec3(parsed["position"]));
            }
            if (parsed.has("rotation"))
            {
                camera->SetWorldRotation(glm::quat(glm::radians(JsonToVec3(parsed["rotation"]))));
            }
            if (parsed.has("lookAt"))
            {
                camera->LookAt(JsonToVec3(parsed["lookAt"]), glm::vec3(0.0f, 1.0f, 0.0f));
            }
            return NodeToJson(camera).dump();
        });
    });

    // --- Project -----------------------------------------------------------
    CROW_ROUTE(app, "/api/project").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            EngineState* engine = GetEngineState();
            crow::json::wvalue j;
            j["name"] = engine->mProjectName;
            j["path"] = engine->mProjectPath;
            j["directory"] = engine->mProjectDirectory;
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/project/open").methods("POST"_method)
    ([server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);
        std::string body = req.body;
        auto request = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path'").dump();
            }
            const std::string path = parsed["path"].s();
            if (!SYS_DoesFileExist(path.c_str(), false))
            {
                return ErrorJson("Project not found: " + path).dump();
            }
            // OpenProject closes the open scenes first, which never finishes during play.
            if (GetEditorState()->mPlayInEditor)
            {
                return ErrorJson("Stop play before opening a project").dump();
            }
            if (SameProjectPath(GetEngineState()->mProjectPath, path))
            {
                GetProjectSelectWindow()->Close();
                crow::json::wvalue j;
                j["success"] = true;
                j["project"] = GetEngineState()->mProjectPath;
                j["alreadyOpen"] = true;
                return j.dump();
            }
            ActionManager::Get()->RequestOpenProject(path.c_str(), false);
            if (!GetEditorState()->mOpenProjectAtEndOfFrame)
            {
                return ErrorJson("The editor is busy and didn't take the request; try again").dump();
            }
            return SuccessJson();
        });
        const std::string requested = WaitForCommand(request);
        if (requested.find("\"error\"") != std::string::npos || requested.find("alreadyOpen") != std::string::npos)
        {
            return crow::response(200, "application/json", requested);
        }
        const std::string wantedPath = crow::json::load(body)["path"].s();

        // The open happens at the end of a frame. Answer once it has, so the next call
        // can rely on the project, rather than failing with "no project is open".
        // Loading pumps frames, so these checks also run in the middle of it: wait until
        // the path has landed, and until it has stayed quiet for a few checks in a row.
        int32_t settled = 0;
        for (int32_t attempt = 0; attempt < 600; ++attempt)
        {
            RETURN_IF_SHUTTING_DOWN(server);
            auto check = server->QueueCommand([wantedPath, &settled]() -> std::string
            {
                if (GetEditorState()->mOpenProjectAtEndOfFrame || EditorProgress::IsActive() ||
                    !SameProjectPath(GetEngineState()->mProjectPath, wantedPath))
                {
                    settled = 0;
                    return "";
                }
                if (++settled < 3)
                {
                    return "";
                }
                GetProjectSelectWindow()->Close();
                crow::json::wvalue j;
                j["success"] = true;
                j["project"] = GetEngineState()->mProjectPath;
                return j.dump();
            });
            const std::string done = WaitForCommand(check);
            if (!done.empty())
            {
                return crow::response(200, "application/json", done);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return crow::response(200, "application/json", ErrorJson("Timed out waiting for the project to open").dump());
    });

    // Project settings the editor keeps in Config.ini.
    CROW_ROUTE(app, "/api/project/settings").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            const EngineConfig* config = GetEngineConfig();
            crow::json::wvalue j;
            j["defaultScene"] = config->mDefaultScene;
            j["defaultEditorScene"] = config->mDefaultEditorScene;
            j["windowWidth"] = config->mWindowWidth;
            j["windowHeight"] = config->mWindowHeight;
            j["fullscreen"] = config->mFullscreen;
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/project/settings").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed)
            {
                return ErrorJson("Invalid JSON body").dump();
            }
            EngineConfig* config = GetMutableEngineConfig();
            for (const char* key : { "defaultScene", "defaultEditorScene" })
            {
                if (parsed.has(key) && AssetManager::Get()->GetAssetStub(parsed[key].s()) == nullptr)
                {
                    return ErrorJson("Scene not found: " + std::string(parsed[key].s())).dump();
                }
            }
            if (parsed.has("defaultScene")) config->mDefaultScene = parsed["defaultScene"].s();
            if (parsed.has("defaultEditorScene")) config->mDefaultEditorScene = parsed["defaultEditorScene"].s();
            if (parsed.has("windowWidth")) config->mWindowWidth = int32_t(parsed["windowWidth"].i());
            if (parsed.has("windowHeight")) config->mWindowHeight = int32_t(parsed["windowHeight"].i());
            if (parsed.has("fullscreen")) config->mFullscreen = parsed["fullscreen"].b();
            WriteEngineConfig();

            GetGamePreview()->ApplyProjectDefaults();
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/project/new").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path'").dump();
            }
            const std::string path = parsed["path"].s();
            const std::string scene = parsed.has("scene") ? std::string(parsed["scene"].s()) : "SC_Default";
            ActionManager::Get()->CreateNewProject(path.c_str(), false, scene.c_str());
            GetProjectSelectWindow()->Close();

            // Land in the starting scene, ready to work in.
            Asset* sceneAsset = LoadAsset(scene);
            if (sceneAsset != nullptr && sceneAsset->Is(Scene::ClassRuntimeId()))
            {
                GetEditorState()->OpenEditScene(static_cast<Scene*>(sceneAsset));

                // And land there again next time the project opens.
                GetMutableEngineConfig()->mDefaultScene = scene;
                GetMutableEngineConfig()->mDefaultEditorScene = scene;
                WriteEngineConfig();
            }
            crow::json::wvalue j;
            j["success"] = true;
            j["project"] = GetEngineState()->mProjectPath;
            j["scene"] = sceneAsset != nullptr ? scene : "";
            return j.dump();
        });
    });

    // --- Builds ------------------------------------------------------------
    // { "target": "polyphase.linux.rpm" } or { "platform": "Windows", "embedded": false }
    CROW_ROUTE(app, "/api/build").methods("POST"_method)
    ([server](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || (!parsed.has("target") && !parsed.has("platform")))
            {
                return ErrorJson("Missing 'target' or 'platform'").dump();
            }
            if (ActionManager::Get()->IsBuildRunning())
            {
                return ErrorJson("A build is already running").dump();
            }
            const bool embedded = parsed.has("embedded") && parsed["embedded"].b();
            if (parsed.has("target"))
            {
                ActionManager::Get()->BuildData(std::string(parsed["target"].s()), embedded);
            }
            else
            {
                const std::string name = parsed["platform"].s();
                const Platform platform = StringToPlatform(name.c_str());
                if (platform == Platform::Count)
                {
                    return ErrorJson("Unknown platform: " + name).dump();
                }
                ActionManager::Get()->BuildData(platform, embedded);
            }
            return SuccessJson();
        });
    });

    CROW_ROUTE(app, "/api/build/status").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            LocalBuildState& build = ActionManager::Get()->GetBuildState();
            crow::json::wvalue j;
            j["running"] = ActionManager::Get()->IsBuildRunning();
            j["exitCode"] = build.mExitCode.load();
            {
                std::lock_guard<std::mutex> lock(build.mOutputMutex);
                const size_t keep = 8000;
                j["output"] = build.mOutput.size() > keep ? build.mOutput.substr(build.mOutput.size() - keep) : build.mOutput;
            }
            return j.dump();
        });
    });
}
