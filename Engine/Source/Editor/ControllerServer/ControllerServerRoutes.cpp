#if EDITOR

// WinSock2 must be included before Windows.h to avoid winsock.h conflict with ASIO
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <WinSock2.h>
#include <Ws2tcpip.h>
#include <Windows.h>
#endif

#include "ControllerServerRoutes.h"
#include "ControllerServer.h"

#include "Engine.h"
#include "World.h"
#include "Log.h"
#include "AssetManager.h"
#include "Assets/Font.h"
#include "Assets/Scene.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Node3d.h"
#include "Property.h"
#include "Script.h"
#include "EditorState.h"
#include "ActionManager.h"
#include "EditorUIHookManager.h"
#include "Addons/NativeAddonManager.h"
#include "DebugLog/DebugLogWindow.h"
#include "GamePreview/GamePreview.h"
#include "ProjectSelect/ProjectSelectWindow.h"
#include "EditorImgui.h"
#include "TextureImportFixup/TextureImportFixupModal.h"
#include "SoundWaveImportFixup/SoundWaveImportFixupModal.h"
#include "EditorScreenshot.h"
#include "OcclusionData.h"
#include "Renderer.h"
#include "Nodes/3D/Primitive3d.h"
#include "Nodes/3D/Camera3d.h"

#include <chrono>
#include <thread>

#include <cstdlib>
#include <vector>

#include <stb_image_write.h>
#include <stb_image_resize2.h>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#include "crow.h"

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include "ControllerServerApp.h"

// Nobody can click a modal for a controller import, so for its duration the
// import dialogs resolve themselves. The import runs synchronously inside the
// queued command, so nothing else sees the policy.
struct ScopedImportChoices
{
    ScopedImportChoices(TextureImportFixupModal::AutoChoice texture, SoundWaveImportFixupModal::AutoChoice sound)
    {
        TextureImportFixupModal::Get()->SetAutoChoice(texture);
        SoundWaveImportFixupModal::Get()->SetAutoChoice(sound);
    }

    ~ScopedImportChoices()
    {
        TextureImportFixupModal::Get()->SetAutoChoice(TextureImportFixupModal::AutoChoice::Prompt);
        SoundWaveImportFixupModal::Get()->SetAutoChoice(SoundWaveImportFixupModal::AutoChoice::Prompt);
        TextureImportFixupModal::Get()->TakeAutoFixes();
        SoundWaveImportFixupModal::Get()->TakeAutoFixes();
    }
};

// ---------------------------------------------------------------------------
// JSON Helpers
// ---------------------------------------------------------------------------

static crow::json::wvalue ErrorJson(const std::string& msg)
{
    crow::json::wvalue j;
    j["error"] = msg;
    return j;
}

static std::string Base64Encode(const uint8_t* data, size_t len)
{
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string out;
    out.resize(((len + 2) / 3) * 4);
    size_t o = 0;

    size_t i = 0;
    for (; i + 2 < len; i += 3)
    {
        uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | uint32_t(data[i + 2]);
        out[o++] = kTable[(v >> 18) & 0x3F];
        out[o++] = kTable[(v >> 12) & 0x3F];
        out[o++] = kTable[(v >>  6) & 0x3F];
        out[o++] = kTable[ v        & 0x3F];
    }
    if (i < len)
    {
        uint32_t v = uint32_t(data[i]) << 16;
        bool two = (i + 1 < len);
        if (two)
            v |= uint32_t(data[i + 1]) << 8;

        out[o++] = kTable[(v >> 18) & 0x3F];
        out[o++] = kTable[(v >> 12) & 0x3F];
        out[o++] = two ? kTable[(v >> 6) & 0x3F] : '=';
        out[o++] = '=';
    }

    return out;
}

static void PngWriteToVector(void* context, void* data, int size)
{
    auto* buf = static_cast<std::vector<uint8_t>*>(context);
    buf->insert(buf->end(),
                static_cast<uint8_t*>(data),
                static_cast<uint8_t*>(data) + size);
}

// Encode an RGBA buffer as a base64 PNG JSON response, optionally downscaling
// to targetWidth (preserves aspect; only resizes when smaller than native).
// rgba is mutated by resize.
static std::string EncodeScreenshotResponse(std::vector<uint8_t>& rgba,
                                            uint32_t w,
                                            uint32_t h,
                                            uint32_t targetWidth)
{
    if (targetWidth != 0 && targetWidth < w)
    {
        uint32_t newW = targetWidth;
        uint32_t newH = std::max<uint32_t>(1, (uint32_t)((uint64_t)h * newW / w));

        std::vector<uint8_t> resized(size_t(newW) * newH * 4);
        unsigned char* ok = stbir_resize_uint8_linear(
            rgba.data(), (int)w, (int)h, 0,
            resized.data(), (int)newW, (int)newH, 0,
            STBIR_RGBA);

        if (ok == nullptr)
            return ErrorJson("Failed to resize screenshot").dump();

        rgba.swap(resized);
        w = newW;
        h = newH;
    }

    std::vector<uint8_t> png;
    png.reserve(size_t(w) * h);
    int wr = stbi_write_png_to_func(
        &PngWriteToVector, &png,
        (int)w, (int)h, 4, rgba.data(), (int)(w * 4));

    if (!wr || png.empty())
        return ErrorJson("Failed to encode PNG").dump();

    std::string b64 = Base64Encode(png.data(), png.size());

    crow::json::wvalue j;
    j["format"] = "png";
    j["width"] = static_cast<int>(w);
    j["height"] = static_cast<int>(h);
    j["data"] = std::move(b64);
    return j.dump();
}

static crow::json::wvalue Vec3ToJson(const glm::vec3& v)
{
    crow::json::wvalue j;
    j[0] = v.x;
    j[1] = v.y;
    j[2] = v.z;
    return j;
}

static glm::vec3 JsonToVec3(const crow::json::rvalue& j)
{
    glm::vec3 v(0.0f);
    if (j.size() >= 3)
    {
        v.x = static_cast<float>(j[0].d());
        v.y = static_cast<float>(j[1].d());
        v.z = static_cast<float>(j[2].d());
    }
    return v;
}

static glm::vec2 JsonToVec2(const crow::json::rvalue& j)
{
    glm::vec2 v(0.0f);
    if (j.size() >= 2)
    {
        v.x = static_cast<float>(j[0].d());
        v.y = static_cast<float>(j[1].d());
    }
    return v;
}

static glm::vec4 JsonToColor(const crow::json::rvalue& j)
{
    glm::vec4 c(0.0f, 0.0f, 0.0f, 1.0f);
    if (j.size() >= 1) c.r = static_cast<float>(j[0].d());
    if (j.size() >= 2) c.g = static_cast<float>(j[1].d());
    if (j.size() >= 3) c.b = static_cast<float>(j[2].d());
    if (j.size() >= 4) c.a = static_cast<float>(j[3].d());
    return c;
}

static Node* FindNodeByIdentifier(World* world, const std::string& identifier);

// Convert a JSON value to a Datum matching the given Property's type.
// On failure, fills outError with a human-readable message and returns false.
// Handles the full settable type range — primitives, Vector/Vector2D/Color,
// Asset and all asset subtypes (Material, Scene, TileSet, TileMap, Timeline,
// NodeGraphAsset). Asset values are looked up by name from AssetManager;
// pass an empty string to clear an asset slot.
static bool BuildDatumFromJson(const Property& prop,
                               const crow::json::rvalue& jsonValue,
                               Datum& outDatum,
                               std::string& outError)
{
    DatumType type = prop.GetType();

    switch (type)
    {
    case DatumType::Integer:
        outDatum = Datum(static_cast<int32_t>(jsonValue.i()));
        return true;
    case DatumType::Short:
        outDatum = Datum(static_cast<int16_t>(jsonValue.i()));
        return true;
    case DatumType::Byte:
        outDatum = Datum(static_cast<uint8_t>(jsonValue.i()));
        return true;
    case DatumType::Float:
        outDatum = Datum(static_cast<float>(jsonValue.d()));
        return true;
    case DatumType::Bool:
        outDatum = Datum(jsonValue.b());
        return true;
    case DatumType::String:
        outDatum = Datum(std::string(jsonValue.s()));
        return true;
    case DatumType::Vector:
        outDatum = Datum(JsonToVec3(jsonValue));
        return true;
    case DatumType::Vector2D:
        outDatum = Datum(JsonToVec2(jsonValue));
        return true;
    case DatumType::Color:
        outDatum = Datum(JsonToColor(jsonValue));
        return true;
    case DatumType::Asset:
    case DatumType::Scene:
    case DatumType::Material:
    case DatumType::TileSet:
    case DatumType::TileMap:
    case DatumType::Timeline:
    case DatumType::NodeGraphAsset:
    {
        std::string assetName = jsonValue.s();
        Asset* asset = nullptr;
        if (!assetName.empty())
        {
            asset = AssetManager::Get()->LoadAsset(assetName);
            if (asset == nullptr)
            {
                outError = "Asset not found: " + assetName;
                return false;
            }
        }
        outDatum.SetType(type);
        outDatum.PushBack(AssetRef(asset));
        return true;
    }
    default:
        if (IsNodeDatumType(type))
        {
            std::string nodeName = jsonValue.s();
            Node* node = nullptr;
            if (!nodeName.empty())
            {
                node = FindNodeByIdentifier(GetWorld(0), nodeName);
                if (node == nullptr)
                {
                    outError = "Node not found: " + nodeName;
                    return false;
                }
            }
            outDatum.SetType(type);
            outDatum.PushBack(node != nullptr ? ResolveWeakPtr<Node>(node) : WeakPtr<Node>());
            return true;
        }
        outError = "Unsupported property type for set";
        return false;
    }
}

static crow::json::wvalue DatumToJson(const Datum& datum, uint32_t index = 0)
{
    crow::json::wvalue j;
    switch (datum.GetType())
    {
    case DatumType::Integer:
        j = datum.GetInteger(index);
        break;
    case DatumType::Short:
        j = static_cast<int32_t>(datum.GetShort(index));
        break;
    case DatumType::Byte:
        j = static_cast<int32_t>(datum.GetByte(index));
        break;
    case DatumType::Float:
        j = datum.GetFloat(index);
        break;
    case DatumType::Bool:
        j = datum.GetBool(index);
        break;
    case DatumType::String:
        j = datum.GetString(index);
        break;
    case DatumType::Vector2D:
    {
        glm::vec2 v2 = datum.GetVector2D(index);
        j[0] = v2.x;
        j[1] = v2.y;
        break;
    }
    case DatumType::Vector:
    {
        glm::vec3 v3 = datum.GetVector(index);
        j[0] = v3.x;
        j[1] = v3.y;
        j[2] = v3.z;
        break;
    }
    case DatumType::Color:
    {
        glm::vec4 c = datum.GetColor(index);
        j[0] = c.r;
        j[1] = c.g;
        j[2] = c.b;
        j[3] = c.a;
        break;
    }
    case DatumType::Asset:
    case DatumType::Scene:
    case DatumType::Material:
    case DatumType::TileSet:
    case DatumType::TileMap:
    case DatumType::Timeline:
    case DatumType::NodeGraphAsset:
    {
        Asset* a = datum.GetAsset(index);
        j = a ? a->GetName() : "";
        break;
    }
    default:
        if (IsNodeDatumType(datum.GetType()))
        {
            Node* node = datum.GetNode(index).Get();
            j = node != nullptr ? node->GetName() : "";
            break;
        }
        j = "(unsupported type)";
        break;
    }
    return j;
}

static const char* DatumTypeName(DatumType type)
{
    switch (type)
    {
    case DatumType::Integer: return "Integer";
    case DatumType::Short: return "Short";
    case DatumType::Byte: return "Byte";
    case DatumType::Float: return "Float";
    case DatumType::Bool: return "Bool";
    case DatumType::String: return "String";
    case DatumType::Vector: return "Vector";
    case DatumType::Vector2D: return "Vector2D";
    case DatumType::Color: return "Color";
    case DatumType::Asset: return "Asset";
    case DatumType::Scene: return "Scene";
    case DatumType::Material: return "Material";
    case DatumType::TileSet: return "TileSet";
    case DatumType::TileMap: return "TileMap";
    case DatumType::Timeline: return "Timeline";
    case DatumType::NodeGraphAsset: return "NodeGraphAsset";
    default: return IsNodeDatumType(type) ? "Node" : "Other";
    }
}

// Everything the inspector draws from GatherProperties, so a client can build the same controls.
static crow::json::wvalue PropertyToJson(const Property& prop)
{
    crow::json::wvalue j;
    j["name"] = prop.mName;
    j["type"] = static_cast<int>(prop.GetType());
    j["typeName"] = DatumTypeName(prop.GetType());
    j["displayName"] = prop.mDisplayName.empty() ? prop.mName : prop.mDisplayName;
    j["category"] = prop.mCategory != nullptr ? prop.mCategory : "";
    if (!prop.mTooltip.empty())
    {
        j["tooltip"] = prop.mTooltip;
    }
    if (prop.IsVector())
    {
        j["isArray"] = true;
        j["minCount"] = prop.mMinCount;
        j["maxCount"] = prop.mMaxCount;
    }
    if (prop.mEnumCount > 0 && prop.mEnumStrings != nullptr)
    {
        crow::json::wvalue::list options;
        for (int32_t i = 0; i < prop.mEnumCount; ++i)
        {
            options.push_back(std::string(prop.mEnumStrings[i]));
        }
        j["enum"] = std::move(options);
    }

    uint32_t count = prop.GetCount();
    if (count == 1)
    {
        j["value"] = DatumToJson(prop, 0);
    }
    else
    {
        crow::json::wvalue arr;
        for (uint32_t i = 0; i < count; ++i)
        {
            arr[i] = DatumToJson(prop, i);
        }
        j["value"] = std::move(arr);
    }
    return j;
}

static crow::json::wvalue NodeToJson(Node* node)
{
    crow::json::wvalue j;
    if (node == nullptr)
    {
        return j;
    }

    j["name"] = node->GetName();
    j["type"] = node->GetTypeName();
    node->EnsurePersistentUuid();
    j["uuid"] = std::to_string(node->GetPersistentUuid());
    j["active"] = node->IsActive();
    j["visible"] = node->IsVisible();

    if (node->IsNode3D())
    {
        Node3D* n3d = static_cast<Node3D*>(node);
        j["position"] = Vec3ToJson(n3d->GetWorldPosition());
        j["rotation"] = Vec3ToJson(n3d->GetWorldRotationEuler());
        j["scale"] = Vec3ToJson(n3d->GetWorldScale());
    }

    return j;
}

static crow::json::wvalue HierarchyToJson(Node* node)
{
    crow::json::wvalue j = NodeToJson(node);
    if (node == nullptr)
    {
        return j;
    }

    const auto& children = node->GetChildren();
    if (!children.empty())
    {
        crow::json::wvalue childArr;
        for (uint32_t i = 0; i < children.size(); ++i)
        {
            childArr[i] = HierarchyToJson(children[i].Get());
        }
        j["children"] = std::move(childArr);
    }

    return j;
}

static Node* FindNodeByIdentifier(World* world, const std::string& identifier)
{
    if (world == nullptr)
    {
        return nullptr;
    }

    // "Root" is a stable alias for the active scene's root node. Its actual name
    // is scene-specific -- CreateNewScene names it "<sceneName>_Root", an imported
    // scene names it after the source -- so callers can't hardcode it. Aliasing
    // here lets REST callers reliably parent nodes under the root (e.g. the
    // worldstream builder posting nodes with {"parent": "Root"}).
    if (identifier == "Root")
    {
        Node* root = world->GetRootNode();
        if (root != nullptr)
        {
            return root;
        }
    }

    // "uuid:<id>" from a node's JSON: stays right when names repeat.
    if (identifier.rfind("uuid:", 0) == 0)
    {
        const uint64_t uuid = strtoull(identifier.c_str() + 5, nullptr, 10);
        Node* byUuid = world->FindNodeByUuid(uuid);
        if (byUuid == nullptr && world->GetRootNode() != nullptr)
        {
            // The world's map only holds nodes registered at load, not ones made since.
            world->GetRootNode()->Traverse([&](Node* candidate)
            {
                if (byUuid == nullptr && candidate->GetPersistentUuid() == uuid)
                {
                    byUuid = candidate;
                }
                return byUuid == nullptr;
            });
        }
        return byUuid;
    }

    Node* node = world->FindNode(identifier);
    return node;
}

// Groups the actions of one request into a single undo step, whichever way the route returns.
struct ControllerActionGroup
{
    explicit ControllerActionGroup(const char* name) { ActionManager::Get()->BeginActionGroup(name); }
    ~ControllerActionGroup() { ActionManager::Get()->EndActionGroup(); }
};

static void LogRequest(ControllerServer* server, const char* method, const char* path)
{
    if (server && server->GetLogRequests())
    {
        LogDebug("[ControllerServer] %s %s", method, path);
    }
}

// ---------------------------------------------------------------------------
// Route Registration
// ---------------------------------------------------------------------------

#include "ControllerServerGameRoutes.inl"
#include "ControllerServerUiRoutes.inl"
#include "ControllerServerWorldRoutes.inl"
#include "ControllerServerGuide.inl"
#include "ControllerServerMcp.inl"

void RegisterRoutes(void* appPtr, ControllerServer* server)
{
    ControllerApp& app = *static_cast<ControllerApp*>(appPtr);

    RegisterGameRoutes(app, server);
    RegisterUiRoutes(app, server);
    RegisterWorldRoutes(app, server);
    RegisterGuideRoutes(app, server);
    RegisterMcpRoutes(app, server);

    // ------------------------------------------------------------------
    // GET /api/scene — Current scene info
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/scene");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            crow::json::wvalue j;

            EditorState* editorState = GetEditorState();
            EditScene* editScene = editorState->GetEditScene();

            const std::string editName = editScene && editScene->mSceneAsset.Get() != nullptr
                ? editScene->mSceneAsset.Get()->GetName() : std::string();
            std::string sceneName = editName;

            // During play the game can LoadScene away from the tab that started it, and
            // what's running is the question. editScene stays the tab.
            World* world = GetWorld(0);
            if (editorState->mPlayInEditor && world != nullptr && world->GetRootNode() != nullptr)
            {
                Scene* running = world->GetRootNode()->GetScene();
                if (running != nullptr)
                {
                    sceneName = running->GetName();
                }
            }

            j["scene"] = sceneName;
            j["editScene"] = editName;
            j["playing"] = editorState->mPlayInEditor;
            j["paused"] = editorState->mPaused;

            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/scene/new — Create a new scene asset
    //   Body: { "name": string (required),
    //           "type": "3D" | "2D" (default "3D"),
    //           "createCamera": bool (default true, 3D only),
    //           "createSkybox": bool (default true, 3D only),
    //           "createDirectionalLight": bool (default true, 3D only),
    //           "createUICanvas": bool (default true, 3D only),
    //           "directory": string (asset folder, default the current one),
    //           "open": bool (default true) }
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene/new").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/scene/new");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("name"))
            {
                return ErrorJson("Missing 'name' field").dump();
            }

            std::string sceneName = parsed["name"].s();
            if (sceneName.empty())
            {
                return ErrorJson("Scene name must be non-empty").dump();
            }

            int sceneTypeInt = 1; // 3D default
            if (parsed.has("type"))
            {
                std::string typeStr = parsed["type"].s();
                if (typeStr == "2D" || typeStr == "2d")
                    sceneTypeInt = 0;
                else if (typeStr == "3D" || typeStr == "3d")
                    sceneTypeInt = 1;
                else
                    return ErrorJson("Invalid 'type' — expected \"3D\" or \"2D\"").dump();
            }

            bool createSkybox = true;
            bool createCamera = true;
            bool createDirectionalLight = true;
            bool createUICanvas = true;
            if (parsed.has("createCamera"))
                createCamera = parsed["createCamera"].b();
            if (parsed.has("createSkybox"))
                createSkybox = parsed["createSkybox"].b();
            if (parsed.has("createDirectionalLight"))
                createDirectionalLight = parsed["createDirectionalLight"].b();
            if (parsed.has("createUICanvas"))
                createUICanvas = parsed["createUICanvas"].b();

            bool open = true;
            if (parsed.has("open"))
                open = parsed["open"].b();

            AssetDir* targetDir = nullptr;
            if (parsed.has("directory"))
            {
                const std::string directory = parsed["directory"].s();
                targetDir = directory.empty() ? AssetManager::Get()->FindProjectDirectory()
                                              : AssetManager::Get()->GetAssetDirFromPath(directory);
                if (targetDir == nullptr)
                {
                    return ErrorJson("Asset directory not found: " + directory).dump();
                }
            }

            Scene* scene = ActionManager::Get()->CreateNewScene(sceneName.c_str(), sceneTypeInt, createCamera, createSkybox, createDirectionalLight, createUICanvas, targetDir);
            if (scene == nullptr)
            {
                return ErrorJson("Failed to create scene: " + sceneName).dump();
            }

            if (open)
            {
                GetEditorState()->OpenEditScene(scene);
            }

            crow::json::wvalue j;
            j["success"] = true;
            j["scene"] = scene->GetName();
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/scene/open — Open a scene by name
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene/open").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/scene/open");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("name"))
            {
                return ErrorJson("Missing 'name' field").dump();
            }

            std::string sceneName = parsed["name"].s();
            // LoadAsset, not GetAsset: after a project opens, scenes are on disk but not in memory yet.
            Asset* asset = LoadAsset(sceneName);
            Scene* scene = asset ? asset->As<Scene>() : nullptr;

            if (scene == nullptr)
            {
                return ErrorJson("Scene not found: " + sceneName).dump();
            }

            GetEditorState()->OpenEditScene(scene);

            crow::json::wvalue j;
            j["success"] = true;
            j["scene"] = sceneName;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/scene/save — Save current scene
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene/save").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/scene/save");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            ActionManager::Get()->SaveScene(false);

            crow::json::wvalue j;
            j["success"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/occlusion/bake — Bake occlusion culling for the current scene.
    // The bake runs in the end-of-frame dispatcher (it drives the progress
    // modal), so poll /api/occlusion/status or /api/log for completion.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/occlusion/bake").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/occlusion/bake");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            ActionManager::Get()->RequestBakeOcclusion();

            crow::json::wvalue j;
            j["success"] = true;
            j["queued"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/occlusion/clear — Drop the current scene's occlusion data.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/occlusion/clear").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/occlusion/clear");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            ActionManager::Get()->RequestClearOcclusion();

            crow::json::wvalue j;
            j["success"] = true;
            j["queued"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/occlusion/status — Baked data summary + live cull counters.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/occlusion/status").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/occlusion/status");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            const OcclusionData* data = world->GetOcclusionData();
            Renderer* renderer = Renderer::Get();

            crow::json::wvalue j;
            j["enabled"] = world->IsOcclusionCullingEnabled();
            j["stale"] = world->IsOcclusionDataStale();
            j["resolvePending"] = world->IsOccludeeResolvePending();
            j["baking"] = GetEditorState()->mBakeOcclusionAtEndOfFrame;
            j["hasData"] = (data != nullptr && data->IsValid());
            j["occludees"] = data ? (int)data->mOccludees.size() : 0;
            j["occluders"] = data ? (int)data->mOccluders.size() : 0;
            j["cells"] = data ? (int)data->GetNumCells() : 0;
            j["uniqueSets"] = data ? (int)data->GetNumUniqueSets() : 0;
            j["bytes"] = data ? (int)data->GetMemoryBytes() : 0;
            j["cellSize"] = data ? data->mCellSize : 0.0f;
            j["frustumCulled"] = renderer->GetNumFrustumCulled();
            j["occlusionCulled"] = renderer->GetNumOcclusionCulled();
            j["previewEnabled"] = renderer->IsOcclusionPreviewEnabled();

            Camera3D* camera = world->GetActiveCamera();
            if (camera != nullptr)
            {
                glm::vec3 camPos = camera->GetWorldPosition();
                j["cameraPos"] = std::vector<double>{ camPos.x, camPos.y, camPos.z };
                j["cameraIsEditor"] = camera->IsEditorCamera();
                j["cameraCell"] = data ? data->FindCell(camPos) : -1;
            }

            std::vector<crow::json::wvalue> nodes;
            Node* root = world->GetRootNode();
            if (root != nullptr)
            {
                root->Traverse([&](Node* node) -> bool
                {
                    if (node->IsPrimitive3D())
                    {
                        Primitive3D* prim = static_cast<Primitive3D*>(node);
                        if (prim->IsOccludee() || prim->IsOccluder())
                        {
                            crow::json::wvalue n;
                            n["name"] = prim->GetName();
                            n["occluder"] = prim->IsOccluder();
                            n["occludee"] = prim->IsOccludee();
                            n["slot"] = (int)prim->GetOcclusionSlot();
                            glm::vec3 c = prim->GetBounds().mCenter;
                            glm::vec3 b = prim->GetOcclusionBakedCenter();
                            n["moved"] = glm::distance2(c, b) > world->GetOcclusionMoveEpsilon2();
                            AABB box = prim->GetAABB();
                            n["min"] = std::vector<double>{ box.mMin.x, box.mMin.y, box.mMin.z };
                            n["max"] = std::vector<double>{ box.mMax.x, box.mMax.y, box.mMax.z };
                            nodes.push_back(std::move(n));
                        }
                    }
                    return true;
                });
            }
            j["nodes"] = std::move(nodes);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/occlusion/preview — {"enabled": true|false}
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/occlusion/preview").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "PUT", "/api/occlusion/preview");
        RETURN_IF_SHUTTING_DOWN(server);

        auto body = crow::json::load(req.body);
        if (!body || !body.has("enabled"))
        {
            return crow::response(200, "application/json", ErrorJson("Missing 'enabled'").dump());
        }
        bool enabled = body["enabled"].b();

        auto future = server->QueueCommand([enabled]() -> std::string
        {
            Renderer::Get()->EnableOcclusionPreview(enabled);

            crow::json::wvalue j;
            j["success"] = true;
            j["previewEnabled"] = Renderer::Get()->IsOcclusionPreviewEnabled();
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/scene/hierarchy — Recursive node tree
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene/hierarchy").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/scene/hierarchy");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* root = world->GetRootNode();
            crow::json::wvalue j = HierarchyToJson(root);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/scene/hierarchy — Reparent a node
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/scene/hierarchy").methods("PUT"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "PUT", "/api/scene/hierarchy");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("node") || !parsed.has("parent"))
            {
                return ErrorJson("Missing 'node' or 'parent' field").dump();
            }

            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            std::string nodeName = parsed["node"].s();
            std::string parentName = parsed["parent"].s();

            Node* node = FindNodeByIdentifier(world, nodeName);
            Node* parent = FindNodeByIdentifier(world, parentName);

            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }
            if (parent == nullptr)
            {
                return ErrorJson("Parent not found: " + parentName).dump();
            }

            int32_t childIndex = -1;
            if (parsed.has("index"))
            {
                childIndex = static_cast<int32_t>(parsed["index"].i());
            }

            ActionManager::Get()->EXE_AttachNode(node, parent, childIndex, -1);

            crow::json::wvalue j;
            j["success"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/nodes/<name> — Node info
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>").methods("GET"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "GET", "/api/nodes/<name>");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        auto future = server->QueueCommand([nodeName]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            return NodeToJson(node).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/nodes — Create a node
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/nodes");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || (!parsed.has("type") && !parsed.has("scene")))
            {
                return ErrorJson("Missing 'type' or 'scene' field").dump();
            }

            // Look up the parent first: a failed request mustn't leave a spawned node behind.
            Node* parent = nullptr;
            if (parsed.has("parent"))
            {
                std::string parentName = parsed["parent"].s();
                parent = FindNodeByIdentifier(GetWorld(0), parentName);
                if (parent == nullptr)
                {
                    // Report rather than silently leaving the node detached from
                    // the scene tree -- an orphaned node isn't findable by later
                    // calls, which surfaces confusingly as "Node not found" on the
                    // next request against it.
                    return ErrorJson("Parent node not found: " + parentName).dump();
                }
                if (parent->IsSceneLinkedChild() || parent->IsSceneLinked())
                {
                    return ErrorJson("Can't add a child inside a linked scene: " + parentName).dump();
                }
            }

            // One undo step for the whole request, not spawn, attach and each transform.
            ControllerActionGroup undoStep("Create Node");

            Node* newNode = nullptr;
            if (parsed.has("scene"))
            {
                // A saved scene placed as a linked instance: the engine's prefab.
                const std::string sceneName = parsed["scene"].s();
                Asset* sceneAsset = LoadAsset(sceneName);
                if (sceneAsset == nullptr || !sceneAsset->Is(Scene::ClassRuntimeId()))
                {
                    return ErrorJson("Scene not found: " + sceneName).dump();
                }
                newNode = ActionManager::Get()->EXE_SpawnNode(static_cast<Scene*>(sceneAsset));
                if (newNode == nullptr)
                {
                    return ErrorJson("Scene is empty: " + sceneName).dump();
                }
            }
            else
            {
                std::string typeName = parsed["type"].s();
                newNode = ActionManager::Get()->EXE_SpawnNode(typeName.c_str());
                if (newNode == nullptr)
                {
                    return ErrorJson("Failed to spawn node of type: " + typeName).dump();
                }
            }

            if (parsed.has("name"))
            {
                newNode->SetName(parsed["name"].s());
            }

            if (parent != nullptr)
            {
                ActionManager::Get()->EXE_AttachNode(newNode, parent, -1, -1);
            }
            else if (newNode->GetParent() == nullptr)
            {
                // EXE_SpawnNode leaves the node detached, so with no parent it
                // would never join the scene.
                Node* root = GetWorld(0)->GetRootNode();
                if (root == nullptr)
                {
                    // An empty scene: this is its root.
                    GetWorld(0)->SetRootNode(newNode);
                }
                else if (root != newNode)
                {
                    ActionManager::Get()->EXE_AttachNode(newNode, root, -1, -1);
                }
            }

            if (newNode->IsNode3D())
            {
                Node3D* n3d = static_cast<Node3D*>(newNode);
                if (parsed.has("position")) ActionManager::Get()->EXE_SetWorldPosition(n3d, JsonToVec3(parsed["position"]));
                if (parsed.has("rotation")) ActionManager::Get()->EXE_SetWorldRotation(n3d, glm::quat(glm::radians(JsonToVec3(parsed["rotation"]))));
                if (parsed.has("scale")) ActionManager::Get()->EXE_SetWorldScale(n3d, JsonToVec3(parsed["scale"]));
            }

            return NodeToJson(newNode).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // DELETE /api/nodes/<name> — Delete a node
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/delete").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "POST", "/api/nodes/<name>/delete");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        auto future = server->QueueCommand([nodeName]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            ActionManager::Get()->EXE_DeleteNode(node);

            crow::json::wvalue j;
            j["success"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/transform — Set full transform
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/transform").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/transform");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }
            if (!node->IsNode3D())
            {
                return ErrorJson("Node is not a 3D node").dump();
            }

            Node3D* n3d = static_cast<Node3D*>(node);
            auto parsed = crow::json::load(body);
            if (!parsed)
            {
                return ErrorJson("Invalid JSON body").dump();
            }

            if (parsed.has("position"))
            {
                glm::vec3 pos = JsonToVec3(parsed["position"]);
                ActionManager::Get()->EXE_SetWorldPosition(n3d, pos);
            }
            if (parsed.has("rotation"))
            {
                glm::vec3 rot = JsonToVec3(parsed["rotation"]);
                ActionManager::Get()->EXE_SetWorldRotation(n3d, glm::quat(glm::radians(rot)));
            }
            if (parsed.has("scale"))
            {
                glm::vec3 scl = JsonToVec3(parsed["scale"]);
                ActionManager::Get()->EXE_SetWorldScale(n3d, scl);
            }

            return NodeToJson(n3d).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/move — Set position
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/move").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/move");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr || !node->IsNode3D())
            {
                return ErrorJson("3D Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("position"))
            {
                return ErrorJson("Missing 'position' field").dump();
            }

            Node3D* n3d = static_cast<Node3D*>(node);
            glm::vec3 pos = JsonToVec3(parsed["position"]);
            ActionManager::Get()->EXE_SetWorldPosition(n3d, pos);

            return NodeToJson(n3d).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/rotate — Set rotation
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/rotate").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/rotate");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr || !node->IsNode3D())
            {
                return ErrorJson("3D Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("rotation"))
            {
                return ErrorJson("Missing 'rotation' field").dump();
            }

            Node3D* n3d = static_cast<Node3D*>(node);
            glm::vec3 rot = JsonToVec3(parsed["rotation"]);
            ActionManager::Get()->EXE_SetWorldRotation(n3d, glm::quat(glm::radians(rot)));

            return NodeToJson(n3d).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/scale — Set scale
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/scale").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/scale");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr || !node->IsNode3D())
            {
                return ErrorJson("3D Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("scale"))
            {
                return ErrorJson("Missing 'scale' field").dump();
            }

            Node3D* n3d = static_cast<Node3D*>(node);
            glm::vec3 scl = JsonToVec3(parsed["scale"]);
            ActionManager::Get()->EXE_SetWorldScale(n3d, scl);

            return NodeToJson(n3d).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/visibility — Set visibility
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/visibility").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/visibility");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("visible"))
            {
                return ErrorJson("Missing 'visible' field").dump();
            }

            node->SetVisible(parsed["visible"].b());

            crow::json::wvalue j;
            j["success"] = true;
            j["visible"] = node->IsVisible();
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/nodes/<name>/properties — All reflected properties
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/properties").methods("GET"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "GET", "/api/nodes/<name>/properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        auto future = server->QueueCommand([nodeName]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            std::vector<Property> props;
            node->GatherProperties(props);

            crow::json::wvalue j;
            crow::json::wvalue propArr;
            for (uint32_t i = 0; i < props.size(); ++i)
            {
                propArr[i] = PropertyToJson(props[i]);
            }
            j["properties"] = std::move(propArr);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/properties — Set a property by name
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/properties").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("name") || !parsed.has("value"))
            {
                return ErrorJson("Missing 'name' or 'value' field").dump();
            }

            std::string propName = parsed["name"].s();

            std::vector<Property> props;
            node->GatherProperties(props);

            for (auto& prop : props)
            {
                if (prop.mName == propName)
                {
                    Datum newValue;
                    std::string err;
                    if (!BuildDatumFromJson(prop, parsed["value"], newValue, err))
                    {
                        return ErrorJson(err).dump();
                    }

                    ActionManager::Get()->EXE_EditProperty(
                        node, PropertyOwnerType::Node, propName, 0, newValue);

                    crow::json::wvalue j;
                    j["success"] = true;
                    return j.dump();
                }
            }

            return ErrorJson("Property not found: " + propName).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/nodes/<name>/script-properties — Script fields
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/script-properties").methods("GET"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "GET", "/api/nodes/<name>/script-properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        auto future = server->QueueCommand([nodeName]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            Script* script = node->GetScript();
            if (script == nullptr)
            {
                crow::json::wvalue j;
                crow::json::wvalue emptyArr;
                j["properties"] = std::move(emptyArr);
                return j.dump();
            }

            const std::vector<Property>& scriptProps = script->GetScriptProperties();

            crow::json::wvalue j;
            crow::json::wvalue propArr;
            for (uint32_t i = 0; i < scriptProps.size(); ++i)
            {
                propArr[i] = PropertyToJson(scriptProps[i]);
            }
            j["properties"] = std::move(propArr);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/nodes/<name>/script-properties — Set script field
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/nodes/<string>/script-properties").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/nodes/<name>/script-properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string nodeName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([nodeName, body]() -> std::string
        {
            World* world = GetWorld(0);
            if (world == nullptr)
            {
                return ErrorJson("No active world").dump();
            }

            Node* node = FindNodeByIdentifier(world, nodeName);
            if (node == nullptr)
            {
                return ErrorJson("Node not found: " + nodeName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("name") || !parsed.has("value"))
            {
                return ErrorJson("Missing 'name' or 'value' field").dump();
            }

            std::string fieldName = parsed["name"].s();

            Script* script = node->GetScript();
            if (script == nullptr)
            {
                return ErrorJson("Node has no script").dump();
            }

            // Find the script property to determine type
            const std::vector<Property>& scriptProps = script->GetScriptProperties();
            for (const auto& prop : scriptProps)
            {
                if (prop.mName == fieldName)
                {
                    Datum newValue;
                    std::string err;
                    if (!BuildDatumFromJson(prop, parsed["value"], newValue, err))
                    {
                        return ErrorJson(err).dump();
                    }

                    // Route through EXE_EditProperty (not Script::SetField). The action
                    // re-gathers properties via Node::GatherProperties → Script::AppendScriptProperties,
                    // and the change handler updates BOTH the C++ Property cache (mScriptProps,
                    // which is what scene save reads) AND propagates to Lua via UploadDatum.
                    // Direct Script::SetField only updates Lua, leaving the cache stale —
                    // which is why REST-set values used to disappear after save / scene reload.
                    ActionManager::Get()->EXE_EditProperty(
                        node, PropertyOwnerType::Node, fieldName, 0, newValue);

                    crow::json::wvalue j;
                    j["success"] = true;
                    return j.dump();
                }
            }

            return ErrorJson("Script property not found: " + fieldName).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/play/start — Begin play in editor
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/play/start").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/play/start");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            EditorState* state = GetEditorState();
            if (!state->mPlayInEditor)
            {
                state->BeginPlayInEditor();
            }

            crow::json::wvalue j;
            j["success"] = true;
            j["playing"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/play/stop — End play in editor
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/play/stop").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/play/stop");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            EditorState* state = GetEditorState();
            if (state->mPlayInEditor)
            {
                state->EndPlayInEditor();
            }

            crow::json::wvalue j;
            j["success"] = true;
            j["playing"] = false;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/play/pause — Pause play
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/play/pause").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/play/pause");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            GetEditorState()->SetPlayInEditorPaused(true);

            crow::json::wvalue j;
            j["success"] = true;
            j["paused"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/play/resume — Resume play
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/play/resume").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/play/resume");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            GetEditorState()->SetPlayInEditorPaused(false);

            crow::json::wvalue j;
            j["success"] = true;
            j["paused"] = false;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/assets/import — Import an asset from disk path
    //
    // Body: { "path": "<file>",  ["scene": true],  ["sceneName": "..."],
    //         [import{Meshes,Materials,Textures,Lights,Cameras}: bool],
    //         [enableCollision: bool], [applyGltfExtras: bool],
    //         ["nonPowerOfTwo": "resize"|"pad"], ["sampleRate": "resample"|"keep"] }
    //
    // No import here waits on a dialog. nonPowerOfTwo (default resize) answers the
    // non-power-of-two texture modal and sampleRate (default resample) answers the
    // non-44.1 kHz sound modal, for the file and anything it pulls in, such as a
    // model's textures. Whatever got changed comes back in "fixups". "pendingDialogs"
    // counts rows someone left open in those modals; they don't affect this import.
    //
    // Default: single-asset import (one StaticMesh per primitive for meshes),
    // matching the editor's "As Multiple Objects" behavior with no options.
    //
    // With "scene": true, a .glb/.gltf/.dae/.blend is imported through the same
    // "As Scene" pipeline the editor uses: a subfolder named after the file is
    // created and filled with SC_/SM_/M_/T_ assets plus the node hierarchy. The
    // returned asset is the Scene (name "SC_<sceneName>", type "Scene").
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/import").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/assets/import");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("path"))
            {
                return ErrorJson("Missing 'path' field").dump();
            }

            std::string path = parsed["path"].s();
            bool wantScene = parsed.has("scene") && parsed["scene"].b();

            // No brotli in the engine. The tool that made the .woff2 can give a .ttf.
            if (path.size() > 6 && path.compare(path.size() - 6, 6, ".woff2") == 0)
            {
                return ErrorJson("WOFF2 needs converting first: python -m fontTools.ttLib.woff2 decompress <font>.woff2, then import the .ttf. .ttf, .otf and .woff import directly").dump();
            }

            TextureImportFixupModal::AutoChoice textureChoice = TextureImportFixupModal::AutoChoice::Resize;
            if (parsed.has("nonPowerOfTwo"))
            {
                const std::string choice = parsed["nonPowerOfTwo"].s();
                if (choice == "pad") textureChoice = TextureImportFixupModal::AutoChoice::Pad;
                else if (choice != "resize") return ErrorJson("nonPowerOfTwo must be resize or pad, not: " + choice).dump();
            }

            SoundWaveImportFixupModal::AutoChoice soundChoice = SoundWaveImportFixupModal::AutoChoice::Resample;
            if (parsed.has("sampleRate"))
            {
                const std::string choice = parsed["sampleRate"].s();
                if (choice == "keep") soundChoice = SoundWaveImportFixupModal::AutoChoice::Keep;
                else if (choice != "resample") return ErrorJson("sampleRate must be resample or keep, not: " + choice).dump();
            }

            const uint32_t dialogsBefore = TextureImportFixupModal::Get()->GetNumUnresolved() +
                                           SoundWaveImportFixupModal::Get()->GetNumUnresolved();
            ScopedImportChoices importChoices(textureChoice, soundChoice);

            if (parsed.has("directory"))
            {
                const std::string directory = parsed["directory"].s();
                AssetDir* importDir = directory.empty() ? AssetManager::Get()->FindProjectDirectory()
                                                        : AssetManager::Get()->GetAssetDirFromPath(directory);
                if (importDir == nullptr)
                {
                    return ErrorJson("Asset directory not found: " + directory).dump();
                }
                GetEditorState()->SetAssetDirectory(importDir, false);
            }

            Asset* imported = nullptr;
            if (wantScene)
            {
                SceneImportOptions opts;
                opts.mFilePath = path;

                // Scene name defaults to the source file basename (no dir, no ext),
                // matching the editor's Import Scene modal.
                if (parsed.has("sceneName"))
                {
                    opts.mSceneName = parsed["sceneName"].s();
                }
                else
                {
                    std::string base = path;
                    size_t slash = base.find_last_of("/\\");
                    if (slash != std::string::npos) base = base.substr(slash + 1);
                    size_t dot = base.find_last_of('.');
                    if (dot != std::string::npos) base = base.substr(0, dot);
                    opts.mSceneName = base;
                }

                if (parsed.has("importMeshes"))    opts.mImportMeshes    = parsed["importMeshes"].b();
                if (parsed.has("importMaterials")) opts.mImportMaterials = parsed["importMaterials"].b();
                if (parsed.has("importTextures"))  opts.mImportTextures  = parsed["importTextures"].b();
                if (parsed.has("importLights"))    opts.mImportLights    = parsed["importLights"].b();
                if (parsed.has("importCameras"))   opts.mImportCameras   = parsed["importCameras"].b();
                if (parsed.has("enableCollision")) opts.mEnableCollision = parsed["enableCollision"].b();
                if (parsed.has("applyGltfExtras")) opts.mApplyGltfExtras = parsed["applyGltfExtras"].b();

                // Share materials/textures across scene imports (dedup by name into
                // a shared folder) instead of namespacing them per-scene.
                if (parsed.has("shareAssets"))     opts.mShareAssets     = parsed["shareAssets"].b();
                if (parsed.has("sharedFolder"))    opts.mSharedAssetDir  = parsed["sharedFolder"].s();

                // The shared folder is one folder beside the scene folders. A nested
                // path makes the materials fail to write, and the import still succeeds.
                if (opts.mSharedAssetDir.find_first_of("/\\") != std::string::npos)
                {
                    return ErrorJson("sharedFolder is a single folder name, not a path: " + opts.mSharedAssetDir).dump();
                }

                // ImportScene creates its folder under the current asset dir and
                // then sets the current dir to that new folder on exit. Capture and
                // restore it so a batch of scene imports lands as siblings rather
                // than nesting each sector inside the previous one.
                AssetDir* prevDir = GetEditorState()->GetAssetDirectory();
                EditScene* openScene = GetEditorState()->GetEditScene();
                SceneRef prevScene = openScene != nullptr ? openScene->mSceneAsset : SceneRef();
                imported = ActionManager::Get()->ImportScene(opts);
                GetEditorState()->SetAssetDirectory(prevDir, true);

                if (imported == nullptr)
                {
                    return ErrorJson("Failed to import scene: " + path).dump();
                }

                // ImportScene opens what it made. A caller importing a batch of models
                // keeps working in its own scene, and later node calls must not land
                // in the last import.
                Scene* restore = prevScene.Get<Scene>();
                if (restore != nullptr && restore != imported)
                {
                    std::vector<EditScene>& scenes = GetEditorState()->mEditScenes;
                    for (int32_t i = int32_t(scenes.size()) - 1; i >= 0; --i)
                    {
                        if (scenes[i].mSceneAsset.Get<Scene>() == imported)
                        {
                            GetEditorState()->CloseEditScene(i);
                        }
                    }
                    GetEditorState()->OpenEditScene(restore);
                }
            }
            else if (parsed.has("combine") && parsed["combine"].b())
            {
                // One asset from every mesh in the file. A skinned model comes out as one
                // SkeletalMesh with a section per mesh and the file's clips, where ImportAsset
                // makes an asset per mesh. Materials and textures land beside it.
                MeshImportOptions meshOptions;
                meshOptions.mPlaceInSubdirectory = false;
                if (parsed.has("importMaterials")) meshOptions.mImportMaterials = parsed["importMaterials"].b();
                if (parsed.has("importTextures"))  meshOptions.mImportTextures  = parsed["importTextures"].b();
                const std::string assetName = parsed.has("name") ? std::string(parsed["name"].s()) : std::string();
                imported = ActionManager::Get()->ImportAssetCombined(path, assetName, &meshOptions);
                if (imported == nullptr)
                {
                    return ErrorJson("Failed to import asset: " + path).dump();
                }
            }
            else
            {
                imported = ActionManager::Get()->ImportAsset(path);
                if (imported == nullptr)
                {
                    return ErrorJson("Failed to import asset: " + path).dump();
                }
            }

            // An import that still parked a row hasn't finished: the asset has no
            // pixels or .oct until someone answers. Say so instead of reporting success.
            const uint32_t dialogsAfter = TextureImportFixupModal::Get()->GetNumUnresolved() +
                                          SoundWaveImportFixupModal::Get()->GetNumUnresolved();
            if (dialogsAfter > dialogsBefore)
            {
                crow::json::wvalue pending = ErrorJson("Import is waiting on an editor dialog: " + path);
                pending["pendingDialogs"] = dialogsAfter;
                return pending.dump();
            }

            crow::json::wvalue::list fixups;
            for (const TextureImportFixupModal::AutoFix& fix : TextureImportFixupModal::Get()->TakeAutoFixes())
            {
                using FixChoice = TextureImportFixupModal::FixChoice;
                crow::json::wvalue item;
                item["kind"] = "nonPowerOfTwo";
                item["source"] = fix.mSourcePath;
                item["choice"] = fix.mChoice == FixChoice::Padded ? "padded" : fix.mChoice == FixChoice::Resized ? "resized" : "failed";
                item["from"] = crow::json::wvalue::list{ fix.mSrcWidth, fix.mSrcHeight };
                item["to"] = crow::json::wvalue::list{ fix.mDstWidth, fix.mDstHeight };
                fixups.push_back(std::move(item));
            }
            for (const SoundWaveImportFixupModal::AutoFix& fix : SoundWaveImportFixupModal::Get()->TakeAutoFixes())
            {
                using FixChoice = SoundWaveImportFixupModal::FixChoice;
                crow::json::wvalue item;
                item["kind"] = "sampleRate";
                item["source"] = fix.mSourcePath;
                item["choice"] = fix.mChoice == FixChoice::Resampled ? "resampled" : fix.mChoice == FixChoice::Kept ? "kept" : "failed";
                item["from"] = fix.mSrcSampleRate;
                item["to"] = fix.mDstSampleRate;
                fixups.push_back(std::move(item));
            }

            // The atlas bakes at one size and text above it blurs, so a font for big
            // headings wants its size set here. 96 is the most the atlas takes.
            if (parsed.has("fontSize") && imported->GetType() == Font::GetStaticType())
            {
                static_cast<Font*>(imported)->SetSize(int32_t(parsed["fontSize"].i()));
                AssetManager::Get()->SaveAsset(imported->GetName());
            }

            crow::json::wvalue j;
            j["success"] = true;
            j["name"] = imported->GetName();
            j["type"] = imported->GetTypeName();
            j["fixups"] = std::move(fixups);
            j["pendingDialogs"] = dialogsAfter;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/assets — List all registered assets
    //
    // Query params (all optional):
    //   type    — filter by asset class name (e.g. "MaterialLite", "Texture",
    //             "StaticMesh", "Scene"). Match is exact, case-sensitive.
    //   prefix  — case-sensitive substring match against asset name.
    //   engine  — "1" includes engine assets in the result (default excludes them
    //             so the LLM only sees project-level assets).
    //
    // Response: { "assets": [{name, type, path, uuid, engine}, ...] }
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/assets");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string typeFilter;
        std::string prefixFilter;
        bool includeEngine = false;
        if (const char* s = req.url_params.get("type"))    typeFilter = s;
        if (const char* s = req.url_params.get("prefix"))  prefixFilter = s;
        if (const char* s = req.url_params.get("engine"))  includeEngine = (std::atoi(s) != 0);

        auto future = server->QueueCommand([typeFilter, prefixFilter, includeEngine]() -> std::string
        {
            crow::json::wvalue j;
            crow::json::wvalue arr;
            uint32_t outIdx = 0;

            const auto& assetMap = AssetManager::Get()->GetAssetMap();
            for (const auto& kv : assetMap)
            {
                AssetStub* stub = kv.second;
                if (stub == nullptr) continue;
                if (!includeEngine && stub->mEngineAsset) continue;

                const char* typeName = Asset::GetNameFromTypeId(stub->mType);
                if (!typeFilter.empty() && typeFilter != typeName) continue;

                const std::string& name = kv.first;
                if (!prefixFilter.empty() && name.find(prefixFilter) == std::string::npos) continue;

                crow::json::wvalue item;
                item["name"] = name;
                item["type"] = typeName;
                item["path"] = stub->mPath;
                item["uuid"] = static_cast<int64_t>(stub->mUuid);
                item["engine"] = stub->mEngineAsset;
                arr[outIdx++] = std::move(item);
            }

            j["assets"] = std::move(arr);
            j["count"] = static_cast<int>(outIdx);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/assets/<name> — Asset summary (info, no properties)
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/<string>").methods("GET"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "GET", "/api/assets/<name>");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string assetName = name;
        auto future = server->QueueCommand([assetName]() -> std::string
        {
            AssetStub* stub = AssetManager::Get()->GetAssetStub(assetName);
            if (stub == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }

            crow::json::wvalue j;
            j["name"] = assetName;
            j["type"] = Asset::GetNameFromTypeId(stub->mType);
            j["path"] = stub->mPath;
            j["uuid"] = static_cast<int64_t>(stub->mUuid);
            j["engine"] = stub->mEngineAsset;
            j["loaded"] = (stub->mAsset != nullptr);
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/assets/<name>/properties — All reflected properties of an asset
    //
    // Loads the asset on demand. Same response shape as
    // /api/nodes/<name>/properties.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/<string>/properties").methods("GET"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "GET", "/api/assets/<name>/properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string assetName = name;
        auto future = server->QueueCommand([assetName]() -> std::string
        {
            Asset* asset = AssetManager::Get()->LoadAsset(assetName);
            if (asset == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }

            std::vector<Property> props;
            asset->GatherProperties(props);

            crow::json::wvalue j;
            crow::json::wvalue propArr;
            for (uint32_t i = 0; i < props.size(); ++i)
            {
                propArr[i] = PropertyToJson(props[i]);
            }
            j["properties"] = std::move(propArr);
            j["type"] = asset->GetTypeName();
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // PUT /api/assets/<name>/properties — Set a property by name
    //
    // Body: { "name": "Color", "value": [1.0, 1.0, 1.0, 1.0] }
    //
    // Goes through ActionManager::EXE_EditProperty so the asset is marked
    // dirty and undo/redo works. Asset is NOT automatically saved — call
    // POST /api/assets/<name>/save to persist.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/<string>/properties").methods("PUT"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "PUT", "/api/assets/<name>/properties");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string assetName = name;
        std::string body = req.body;
        auto future = server->QueueCommand([assetName, body]() -> std::string
        {
            Asset* asset = AssetManager::Get()->LoadAsset(assetName);
            if (asset == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }

            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("name") || !parsed.has("value"))
            {
                return ErrorJson("Missing 'name' or 'value' field").dump();
            }

            std::string propName = parsed["name"].s();

            std::vector<Property> props;
            asset->GatherProperties(props);

            for (auto& prop : props)
            {
                if (prop.mName == propName)
                {
                    Datum newValue;
                    std::string err;
                    if (!BuildDatumFromJson(prop, parsed["value"], newValue, err))
                    {
                        return ErrorJson(err).dump();
                    }

                    ActionManager::Get()->EXE_EditProperty(
                        asset, PropertyOwnerType::Asset, propName, 0, newValue);

                    crow::json::wvalue j;
                    j["success"] = true;
                    return j.dump();
                }
            }

            return ErrorJson("Property not found: " + propName).dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/assets — Create and register a new asset
    //
    // Body: { "type": "MaterialLite", "name": "M_Background", "directory": "Materials" }
    //
    // The directory path is project-relative (e.g. "Materials" creates the
    // asset under <Project>/Materials). Returns the new asset's name + type
    // on success.
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets").methods("POST"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "POST", "/api/assets");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string body = req.body;
        auto future = server->QueueCommand([body]() -> std::string
        {
            auto parsed = crow::json::load(body);
            if (!parsed || !parsed.has("type") || !parsed.has("name") || !parsed.has("directory"))
            {
                return ErrorJson("Missing required field: 'type', 'name', or 'directory'").dump();
            }

            std::string typeStr = parsed["type"].s();
            std::string assetName = parsed["name"].s();
            std::string dirPath = parsed["directory"].s();

            TypeId typeId = Asset::GetTypeIdFromName(typeStr.c_str());
            if (typeId == INVALID_TYPE_ID)
            {
                return ErrorJson("Unknown asset type: " + typeStr).dump();
            }

            // Empty = the project's asset root. POST /api/assets/directories makes folders.
            AssetDir* dir = dirPath.empty() ? AssetManager::Get()->FindProjectDirectory()
                                            : AssetManager::Get()->GetAssetDirFromPath(dirPath);
            if (dir == nullptr)
            {
                return ErrorJson("Asset directory not found: " + dirPath).dump();
            }

            AssetStub* stub = AssetManager::Get()->CreateAndRegisterAsset(typeId, dir, assetName, false);
            if (stub == nullptr || stub->mAsset == nullptr)
            {
                return ErrorJson("Failed to create asset (name may already exist)").dump();
            }

            crow::json::wvalue j;
            j["success"] = true;
            j["name"] = stub->mAsset->GetName();
            j["type"] = stub->mAsset->GetTypeName();
            j["path"] = stub->mPath;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/assets/<name>/save — Persist a dirty asset to disk
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/<string>/save").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "POST", "/api/assets/<name>/save");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string assetName = name;
        auto future = server->QueueCommand([assetName]() -> std::string
        {
            AssetStub* stub = AssetManager::Get()->GetAssetStub(assetName);
            if (stub == nullptr)
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }

            AssetManager::Get()->SaveAsset(assetName);

            crow::json::wvalue j;
            j["success"] = true;
            j["name"] = assetName;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // POST /api/assets/<name>/delete — Purge an asset
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/assets/<string>/delete").methods("POST"_method)
    ([server](const crow::request& req, const std::string& name)
    {
        LogRequest(server, "POST", "/api/assets/<name>/delete");
        RETURN_IF_SHUTTING_DOWN(server);

        std::string assetName = name;
        auto future = server->QueueCommand([assetName]() -> std::string
        {
            if (!AssetManager::Get()->DoesAssetExist(assetName))
            {
                return ErrorJson("Asset not found: " + assetName).dump();
            }

            // The editor's delete: PurgeAsset alone only forgets the asset, so its
            // .oct stayed on disk and the asset came back on the next project load.
            AssetStub* stub = AssetManager::Get()->GetAssetStub(assetName);
            if (stub == nullptr)
            {
                return ErrorJson("Failed to delete asset: " + assetName).dump();
            }
            const std::string assetPath = stub->mPath;
            ActionManager::Get()->DeleteAsset(stub);
            if (SYS_DoesFileExist(assetPath.c_str(), false))
            {
                return ErrorJson("Asset removed but its file is still on disk: " + assetPath).dump();
            }

            crow::json::wvalue j;
            j["success"] = true;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/log — Tail editor debug log entries
    //
    // Query params (all optional):
    //   since        — return entries with seq > since (default 0 = all buffered)
    //   limit        — max entries to return (default 200, capped at 2048)
    //   minSeverity  — 0=Debug (all), 1=Warning+, 2=Error only (default 0)
    //
    // Response:
    //   { "entries": [{seq, severity, severityName, timestamp, message}, ...],
    //     "nextSeq": <latest seq>,
    //     "dropped": <bool — true if older entries were evicted from the ring> }
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/log").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/log");
        RETURN_IF_SHUTTING_DOWN(server);

        uint64_t sinceSeq = 0;
        uint32_t limit = 200;
        uint32_t minSeverity = 0;

        if (const char* s = req.url_params.get("since"))
            sinceSeq = static_cast<uint64_t>(std::strtoull(s, nullptr, 10));
        if (const char* s = req.url_params.get("limit"))
        {
            int v = std::atoi(s);
            if (v < 1) v = 1;
            if (v > 2048) v = 2048;
            limit = static_cast<uint32_t>(v);
        }
        if (const char* s = req.url_params.get("minSeverity"))
        {
            int v = std::atoi(s);
            if (v < 0) v = 0;
            if (v > 2) v = 2;
            minSeverity = static_cast<uint32_t>(v);
        }

        auto future = server->QueueCommand([sinceSeq, limit, minSeverity]() -> std::string
        {
            DebugLogWindow* logWin = GetDebugLogWindow();
            if (logWin == nullptr)
            {
                return ErrorJson("Debug log unavailable").dump();
            }

            std::vector<DebugLogEntry> entries;
            uint64_t nextSeq = 0;
            logWin->GetEntriesSnapshot(sinceSeq, limit, entries, nextSeq);

            crow::json::wvalue j;
            crow::json::wvalue arr;
            uint32_t outIdx = 0;
            for (const auto& e : entries)
            {
                if (static_cast<uint32_t>(e.mSeverity) < minSeverity)
                    continue;

                const char* sevName = "Debug";
                switch (e.mSeverity)
                {
                case LogSeverity::Warning: sevName = "Warning"; break;
                case LogSeverity::Error:   sevName = "Error";   break;
                default:                   sevName = "Debug";   break;
                }

                crow::json::wvalue item;
                item["seq"] = static_cast<int64_t>(e.mSeq);
                item["severity"] = static_cast<int>(e.mSeverity);
                item["severityName"] = sevName;
                item["timestamp"] = e.mTimestamp;
                item["message"] = e.mMessage;
                arr[outIdx++] = std::move(item);
            }

            bool dropped = false;
            if (sinceSeq > 0 && !entries.empty() && entries.front().mSeq > sinceSeq + 1)
                dropped = true;

            j["entries"] = std::move(arr);
            j["nextSeq"] = static_cast<int64_t>(nextSeq);
            j["dropped"] = dropped;
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/screenshot — PNG of the Game Preview viewport
    //
    // Query params (all optional):
    //   width  — downscale to this width (preserves aspect; only if < native)
    //
    // Response:
    //   { "format": "png", "width": <w>, "height": <h>, "data": "<base64>" }
    //
    // Requires Game Preview to be enabled and rendered at least once.
    // Vulkan-only (other backends return an error).
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/screenshot").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/screenshot");
        RETURN_IF_SHUTTING_DOWN(server);

        uint32_t targetWidth = 0; // 0 = native
        if (const char* s = req.url_params.get("width"))
        {
            int v = std::atoi(s);
            if (v < 16) v = 16;
            if (v > 8192) v = 8192;
            targetWidth = static_cast<uint32_t>(v);
        }

        auto future = server->QueueCommand([targetWidth]() -> std::string
        {
            GamePreview* preview = GetGamePreview();
            if (preview == nullptr)
            {
                return ErrorJson("Game Preview unavailable").dump();
            }

            std::vector<uint8_t> rgba;
            uint32_t w = 0;
            uint32_t h = 0;
            if (!preview->CaptureScreenshotToMemory(rgba, w, h))
            {
                return ErrorJson("Game Preview not currently rendered (enable it in the editor)").dump();
            }

            return EncodeScreenshotResponse(rgba, w, h, targetWidth);
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // GET /api/screenshot/editor — PNG of the entire editor window
    //
    // Captures the swapchain image after the next frame is rendered, so the
    // result includes ImGui chrome (inspector, hierarchy, debug log) plus the
    // Game Preview viewport. Useful for inspecting UI/widget authoring or any
    // editor panel state — anything you'd see by glancing at the editor.
    //
    // Query params (all optional):
    //   width  — downscale to this width (preserves aspect; only if < native)
    //
    // Response: same shape as /api/screenshot.
    // Vulkan-only. Latency: one render frame (~16 ms typical).
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/screenshot/editor").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/screenshot/editor");
        RETURN_IF_SHUTTING_DOWN(server);

        uint32_t targetWidth = 0;
        if (const char* s = req.url_params.get("width"))
        {
            int v = std::atoi(s);
            if (v < 16) v = 16;
            if (v > 8192) v = 8192;
            targetWidth = static_cast<uint32_t>(v);
        }

        // Capture happens at post-render time; not via QueueCommand. The
        // promise is fulfilled by ProcessPendingEditorScreenshots() during
        // the next Renderer::Render call, just before vkQueuePresent.
        auto promise = std::make_shared<std::promise<EditorScreenshotData>>();
        auto future = promise->get_future();
        RequestEditorScreenshot(promise);

        auto status = future.wait_for(std::chrono::seconds(2));
        if (status != std::future_status::ready)
        {
            return crow::response(200, "application/json",
                ErrorJson("Editor screenshot timed out (no render frame within 2s)").dump());
        }

        EditorScreenshotData shot = future.get();
        if (!shot.mOk)
        {
            std::string msg = shot.mError.empty() ? std::string("Editor screenshot failed") : shot.mError;
            return crow::response(200, "application/json", ErrorJson(msg).dump());
        }

        std::string result = EncodeScreenshotResponse(shot.mRgba, shot.mWidth, shot.mHeight, targetWidth);
        return crow::response(200, "application/json", result);
    });

    // ------------------------------------------------------------------
    // GET /api/preferences — Dump all preferences
    // ------------------------------------------------------------------
    CROW_ROUTE(app, "/api/preferences").methods("GET"_method)
    ([server](const crow::request& req)
    {
        LogRequest(server, "GET", "/api/preferences");
        RETURN_IF_SHUTTING_DOWN(server);

        auto future = server->QueueCommand([]() -> std::string
        {
            crow::json::wvalue j;
            j["controllerServer"]["enabled"] = true;
            j["controllerServer"]["running"] = ControllerServer::Get()->IsRunning();
            return j.dump();
        });

        return crow::response(200, "application/json", WaitForCommand(future));
    });

    // ------------------------------------------------------------------
    // Addon routes — Forward to registered addon callbacks
    // ------------------------------------------------------------------
    CROW_CATCHALL_ROUTE(app)
    ([server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);

        // Check addon routes
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr)
        {
            const auto& addonRoutes = hookMgr->GetControllerRoutes();
            for (const auto& route : addonRoutes)
            {
                if (route.mPath == req.url && route.mMethod == crow::method_name(req.method))
                {
                    LogRequest(server, route.mMethod.c_str(), route.mPath.c_str());

                    // Heap-backed, not a stack array: this used to be a
                    // plain `char responseBuffer[4096]`, which was fine at
                    // 4KB but became a real concern once addon routes
                    // started wanting much larger single responses (e.g.
                    // com.polyphase.format.io.glb's chunked bundle download,
                    // upsized from 4KB to cut a ~600-request download for a
                    // ~2MB file down to a handful) -- Crow worker threads
                    // aren't guaranteed a large default stack, so a big
                    // local array here risked overflowing it under
                    // concurrent load. std::vector<char> costs one heap
                    // allocation per addon-route request instead.
                    constexpr size_t kAddonResponseBufferSize = 256 * 1024;
                    std::vector<char> responseBuffer(kAddonResponseBufferSize, '\0');
                    route.mCallback(
                        route.mMethod.c_str(),
                        route.mPath.c_str(),
                        req.body.c_str(),
                        responseBuffer.data(),
                        (int32_t)responseBuffer.size(),
                        route.mUserData);

                    return crow::response(200, "application/json", std::string(responseBuffer.data()));
                }
            }
        }

        return crow::response(404, "application/json",
            ErrorJson("Unknown endpoint: " + req.url).dump());
    });
}

#endif
