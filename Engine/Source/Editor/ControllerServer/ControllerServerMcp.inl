// Included by ControllerServerRoutes.cpp after the other route files.
//
// The Model Context Protocol endpoint, POST /mcp, stateless Streamable HTTP.
// Off unless Preferences > Network > MCP Server is on or the editor was launched
// with -mcp. Each tool action is a row in kMcpTools that points at a REST route,
// so MCP and REST can't drift apart: add a route, add a row.

struct McpAction
{
    const char* mAction;
    const char* mMethod;
    const char* mPath;      // {name} takes that argument out of the body
};

struct McpTool
{
    const char* mName;
    const char* mDescription;
    const char* mProperties;    // JSON Schema properties, without "action"
    std::vector<McpAction> mActions;
};

static const std::vector<McpTool>& GetMcpTools()
{
    static const std::vector<McpTool> kMcpTools =
    {
        { "project", "The open project. info: path and name. open: path to a .octp; it returns once the project is open. new: path to a new folder, scene for the starting scene, and it opens there. settings: read Config.ini values. set_settings: defaultScene, defaultEditorScene, windowWidth, windowHeight, fullscreen; the Game Preview and the window during play follow the size. Most tools need a project open.",
          R"("path":{"type":"string"},"scene":{"type":"string"},"defaultScene":{"type":"string"},"defaultEditorScene":{"type":"string"},"windowWidth":{"type":"integer"},"windowHeight":{"type":"integer"},"fullscreen":{"type":"boolean"})",
          { { "info", "GET", "/api/project" }, { "open", "POST", "/api/project/open" }, { "new", "POST", "/api/project/new" }, { "settings", "GET", "/api/project/settings" }, { "set_settings", "PUT", "/api/project/settings" } } },

        { "types", "What exists. nodes: node and asset type names. editors: timeline track, clip and graph node types. keys: key names for the input tool.",
          "",
          { { "nodes", "GET", "/api/types" }, { "editors", "GET", "/api/types/editors" }, { "keys", "GET", "/api/input/keys" } } },

        { "scene", "The open scene. info: scene is what is running during play, even after the game loads another scene, and editScene is the open tab, empty during play. hierarchy: read. new: name, type 3D or 2D, createCamera, directory (asset folder), open. open: name. save. reparent: node, parent, index.",
          R"("name":{"type":"string"},"type":{"type":"string"},"createCamera":{"type":"boolean"},"open":{"type":"boolean"},"directory":{"type":"string"},"node":{"type":"string"},"parent":{"type":"string"},"index":{"type":"integer"})",
          { { "info", "GET", "/api/scene" }, { "hierarchy", "GET", "/api/scene/hierarchy" }, { "new", "POST", "/api/scene/new" }, { "open", "POST", "/api/scene/open" }, { "save", "POST", "/api/scene/save" }, { "reparent", "PUT", "/api/scene/hierarchy" } } },

        { "node", "Nodes in the open scene, addressed by name or uuid:<id>. create: type (from types) or scene (a saved scene, placed as a linked prefab), plus name, parent (default the scene root), position, rotation, scale. get, delete, duplicate (name for the copy). transform: position, rotation, scale. visibility: visible. Rotation is degrees.",
          R"("node":{"type":"string"},"type":{"type":"string"},"scene":{"type":"string"},"name":{"type":"string"},"parent":{"type":"string"},"position":{"type":"array","items":{"type":"number"}},"rotation":{"type":"array","items":{"type":"number"}},"scale":{"type":"array","items":{"type":"number"}},"visible":{"type":"boolean"})",
          { { "create", "POST", "/api/nodes" }, { "get", "GET", "/api/nodes/{node}" }, { "delete", "POST", "/api/nodes/{node}/delete" }, { "duplicate", "POST", "/api/nodes/{node}/duplicate" }, { "transform", "PUT", "/api/nodes/{node}/transform" }, { "visibility", "PUT", "/api/nodes/{node}/visibility" } } },

        { "node_properties", "A node's inspector properties from GatherProperties, with category, enum options and array limits. get. set: name, value, index for arrays. resize: name, count. script_get and script_set: fields a Lua script exposes. Attach a script with set, name Script. Physics makes a body dynamic; static level geometry wants Collision only. A node reference takes the node's name.",
          R"("node":{"type":"string"},"name":{"type":"string"},"value":{},"index":{"type":"integer"},"count":{"type":"integer"})",
          { { "get", "GET", "/api/nodes/{node}/properties" }, { "set", "PUT", "/api/nodes/{node}/properties" }, { "resize", "POST", "/api/nodes/{node}/properties/resize" }, { "script_get", "GET", "/api/nodes/{node}/script-properties" }, { "script_set", "PUT", "/api/nodes/{node}/script-properties" } } },

        { "assets", "Project assets. list: type, prefix, engine. get, save, delete: asset. create: type, name, directory (empty = asset root). import: path to a file on disk (png, jpg, bmp, tga, glb, gltf, fbx, dae, obj, wav, ttf, otf, woff, xml), scene true to import a model as a scene, sceneName, directory, shareAssets true to reuse materials and textures across models in sharedFolder (one folder name, beside the scene folders; an embedded texture is shared only with the same image, a material only with the same look). A skinned model in a scene import comes in as static meshes: for a rigged character use combine true instead of scene, with name, for one SkeletalMesh holding all its meshes and clips. The open scene stays open. A font bakes one atlas: fontSize sets its pixel size, up to 96, and text larger than that blurs. Set it on a Text with node_properties Font. woff2 needs converting to ttf first. Import never waits on a dialog: nonPowerOfTwo resize (default) or pad decides textures that aren't power-of-two, sampleRate resample (default) or keep decides sounds that aren't 44.1 kHz, and the result lists what changed in fixups. mkdir: path. rmdir: path, recursive true if it holds assets; tabs on its scenes close, but not the scene you're on. move: asset, directory, name, either or both. copy: asset, name, directory, a save-as.",
          R"("asset":{"type":"string"},"type":{"type":"string"},"prefix":{"type":"string"},"engine":{"type":"integer"},"name":{"type":"string"},"directory":{"type":"string"},"path":{"type":"string"},"scene":{"type":"boolean"},"sceneName":{"type":"string"},"shareAssets":{"type":"boolean"},"sharedFolder":{"type":"string"},"nonPowerOfTwo":{"type":"string","enum":["resize","pad"]},"sampleRate":{"type":"string","enum":["resample","keep"]},"fontSize":{"type":"integer"},"recursive":{"type":"boolean"})",
          { { "list", "GET", "/api/assets" }, { "get", "GET", "/api/assets/{asset}" }, { "create", "POST", "/api/assets" }, { "import", "POST", "/api/assets/import" }, { "save", "POST", "/api/assets/{asset}/save" }, { "delete", "POST", "/api/assets/{asset}/delete" }, { "mkdir", "POST", "/api/assets/directories" }, { "rmdir", "POST", "/api/directories/delete" }, { "move", "POST", "/api/assets/{asset}/move" }, { "copy", "POST", "/api/assets/{asset}/copy" } } },

        { "asset_properties", "An asset's properties, same shape as node_properties. get. set: name, value, index. resize: name, count. Save afterwards with assets save.",
          R"("asset":{"type":"string"},"name":{"type":"string"},"value":{},"index":{"type":"integer"},"count":{"type":"integer"})",
          { { "get", "GET", "/api/assets/{asset}/properties" }, { "set", "PUT", "/api/assets/{asset}/properties" }, { "resize", "POST", "/api/assets/{asset}/properties/resize" } } },

        { "scripts", "Lua under the project's Scripts folder. list. read: path. write: path, content, and it refuses code that doesn't compile unless force is true. reload: path, or all without one. A script is a global table with Create, GatherProperties, Start and Tick(dt) methods.",
          R"("path":{"type":"string"},"content":{"type":"string"},"force":{"type":"boolean"})",
          { { "list", "GET", "/api/scripts" }, { "read", "POST", "/api/scripts/read" }, { "write", "POST", "/api/scripts/write" }, { "reload", "POST", "/api/scripts/reload" } } },

        { "lua", "Run Lua in the live state and get the results as strings. Works during play, so it can read game state. code is an expression or statements.",
          R"("code":{"type":"string"})",
          { { "eval", "POST", "/api/lua/eval" } } },

        { "play", "Play in editor. start, stop, pause, resume, state. step: frames, while paused. timescale: scale.",
          R"("frames":{"type":"integer"},"scale":{"type":"number"})",
          { { "start", "POST", "/api/play/start" }, { "stop", "POST", "/api/play/stop" }, { "pause", "POST", "/api/play/pause" }, { "resume", "POST", "/api/play/resume" }, { "state", "GET", "/api/play/state" }, { "step", "POST", "/api/play/step" }, { "timescale", "PUT", "/api/play/timescale" } } },

        { "input", "Simulated input. send: events, an array of {type:key,key,action:down|up|tap,frames}, {type:mouseButton,button,action}, {type:mouseMove,x,y or dx,dy}, {type:mouseDelta,dx,dy} for mouse look, {type:mouseExclusive,value} to shut out the real mouse, {type:scroll,delta}, {type:gamepadAxis,gamepad,axis,value}, {type:gamepadButton,gamepad,button,action}. release: lets everything go. For repeatable tests set mouseExclusive before play start.",
          R"("events":{"type":"array","items":{"type":"object"}})",
          { { "send", "POST", "/api/input" }, { "release", "POST", "/api/input/release" } } },

        { "ui", "Drive the editor's own interface with a visible synthetic cursor, the way a person would. items: what is on screen, each with id, label, window and rect in window pixels; label and window narrow it, all true adds windows and anything clipped or covered. act: actions, an array run in order, of {type:click,target} (also doubleClick, rightClick, move, waitFor), {type:drag,from,to}, {type:scroll,delta,target}, {type:type,text}, {type:key,key,ctrl,shift,alt}, {type:wait,seconds}, {type:menu,path:\"View/Panels/Input Tester\"}. A target is a label (matched whole, case ignored), [x,y], or {label,window,index,partial,id}. It returns when they finish or wait seconds pass (default 15). The real mouse and keyboard are shut out while it runs and for hold seconds after (default 2); Escape stops it. status. release: stop and hand input back. Works with no project open. To change the scene itself the node and scene tools are quicker; use this to show or test the interface.",
          R"("label":{"type":"string"},"window":{"type":"string"},"all":{"type":"boolean"},"actions":{"type":"array","items":{"type":"object"}},"wait":{"type":"number"},"hold":{"type":"number"})",
          { { "items", "GET", "/api/ui/items" }, { "act", "POST", "/api/ui/actions" }, { "status", "GET", "/api/ui/status" }, { "release", "POST", "/api/ui/release" } } },

        { "tutorial", "Play a whole tutorial script through the editor, and render it to a video. run: steps, an array of the ui tool's actions plus {type:caption,text,seconds,wait} for text along the bottom, {type:highlight,target,seconds,wait} for a box round an item, {type:chapter,title}, {type:select,nodes}, {type:openScene,name}, {type:play,action:start|stop} and {type:camera,position,rotation,lookAt,seconds} to ease the editor camera. name. record true renders it to a video with the engine clock stepped a frame at a time, so no frame is dropped and the same script gives the same video; output is the file. Or file, the path of a script on disk. It returns once started. status: running, done and total actions, seconds, error, and when finished video, captions (a .srt) and chapters (a .chapters.txt); the video is ready when finishing is false. stop. The real mouse and keyboard are shut out for the run; Escape stops it. Works with no project open.",
          R"("name":{"type":"string"},"steps":{"type":"array","items":{"type":"object"}},"record":{"type":"boolean"},"output":{"type":"string"},"file":{"type":"string"})",
          { { "run", "POST", "/api/tutorial/run" }, { "status", "GET", "/api/tutorial/status" }, { "stop", "POST", "/api/tutorial/stop" } } },

        { "record", "Record the editor window to a video file, interface and synthetic cursor included, no sound. start: path for the file, or none for a dated file in the recordings folder. stop: returns at once. status: recording, finishing, path, frames, dropped, seconds, error; the file is ready once finishing is false. Format, frame rate and the ffmpeg path are the user's, in Preferences > External > Recording; without ffmpeg it saves a PNG sequence. Works with no project open.",
          R"("path":{"type":"string"})",
          { { "start", "POST", "/api/record/start" }, { "stop", "POST", "/api/record/stop" }, { "status", "GET", "/api/record/status" } } },

        { "view", "See the editor. game: the Game Preview as an image. editor: the whole window as an image, and it works from the startup screen. width scales the image. log: since, limit, minSeverity. selection and select: nodes, an array of names. camera and move_camera: position, rotation or lookAt for the editor camera.",
          R"("width":{"type":"integer"},"since":{"type":"integer"},"limit":{"type":"integer"},"minSeverity":{"type":"integer"},"nodes":{"type":"array","items":{"type":"string"}},"position":{"type":"array","items":{"type":"number"}},"rotation":{"type":"array","items":{"type":"number"}},"lookAt":{"type":"array","items":{"type":"number"}})",
          { { "game", "GET", "/api/screenshot" }, { "editor", "GET", "/api/screenshot/editor" }, { "log", "GET", "/api/log" }, { "selection", "GET", "/api/selection" }, { "select", "PUT", "/api/selection" }, { "camera", "GET", "/api/editor/camera" }, { "move_camera", "PUT", "/api/editor/camera" } } },

        { "history", "Editor undo and redo. Node, property, terrain, voxel, tile, instance and timeline structure edits are undoable. Timeline keyframes and node graph edits aren't.",
          "",
          { { "undo", "POST", "/api/undo" }, { "redo", "POST", "/api/redo" } } },

        { "batch", "Many REST calls in one go, in order: requests is an array of {method, path, body}, stopOnError defaults to true. Paths are the /api routes in .llm/ControlServer.md. Use this for building a level.",
          R"("requests":{"type":"array","items":{"type":"object"}},"stopOnError":{"type":"boolean"})",
          { { "run", "POST", "/api/batch" } } },

        { "terrain", "A Terrain3D node. get: resolution and heights. set: cells of {x,z,height}, or heights as a full grid row by row.",
          R"("node":{"type":"string"},"cells":{"type":"array","items":{"type":"object"}},"heights":{"type":"array","items":{"type":"number"}})",
          { { "get", "GET", "/api/terrain/{node}" }, { "set", "POST", "/api/terrain/{node}/heights" } } },

        { "paint", "Edit a node's contents. voxels: cells of {x,y,z,value} and/or box {min,max,value}. tiles: cells of {x,y,tile,layer,flags}, tile -1 erases. instances: instances of {position,rotation,scale}, replacing them all.",
          R"("node":{"type":"string"},"cells":{"type":"array","items":{"type":"object"}},"box":{"type":"object"},"instances":{"type":"array","items":{"type":"object"}})",
          { { "voxels", "POST", "/api/voxels/{node}" }, { "tiles", "POST", "/api/tiles/{node}" }, { "instances", "POST", "/api/instances/{node}" } } },

        { "timeline", "A Timeline asset. get. add_track: type. add_clip: track, type, start, duration. bind: track, node. add_keyframe: track, clip, time, node, recording the node's current state, so move the node first. clip_properties and set_clip_property: track, clip, name, value.",
          R"("asset":{"type":"string"},"type":{"type":"string"},"track":{"type":"integer"},"clip":{"type":"integer"},"start":{"type":"number"},"duration":{"type":"number"},"time":{"type":"number"},"node":{"type":"string"},"name":{"type":"string"},"value":{})",
          { { "get", "GET", "/api/timelines/{asset}" }, { "add_track", "POST", "/api/timelines/{asset}/tracks" }, { "add_clip", "POST", "/api/timelines/{asset}/clips" }, { "bind", "POST", "/api/timelines/{asset}/bind" }, { "add_keyframe", "POST", "/api/timelines/{asset}/keyframes" }, { "clip_properties", "GET", "/api/timelines/{asset}/clips/{track}/{clip}/properties" }, { "set_clip_property", "PUT", "/api/timelines/{asset}/clips/{track}/{clip}/properties" } } },

        { "graph", "A NodeGraphAsset. get: nodes with pin ids, and links. add_node: type, position. delete_node: id. link: output and input pin ids. unlink: id. set_pin: pin, value, for an unlinked input.",
          R"("asset":{"type":"string"},"type":{"type":"string"},"position":{"type":"array","items":{"type":"number"}},"id":{"type":"integer"},"output":{"type":"integer"},"input":{"type":"integer"},"pin":{"type":"integer"},"value":{})",
          { { "get", "GET", "/api/graphs/{asset}" }, { "add_node", "POST", "/api/graphs/{asset}/nodes" }, { "delete_node", "POST", "/api/graphs/{asset}/nodes/{id}/delete" }, { "link", "POST", "/api/graphs/{asset}/links" }, { "unlink", "POST", "/api/graphs/{asset}/links/{id}/delete" }, { "set_pin", "PUT", "/api/graphs/{asset}/pins" } } },

        { "build", "Package the game. start: platform (Windows, Linux, Android, GameCube, Wii, 3DS, PSP, Mac) or target, embedded. status: running, exit code and the end of the output. Poll status until running is false.",
          R"("platform":{"type":"string"},"target":{"type":"string"},"embedded":{"type":"boolean"})",
          { { "start", "POST", "/api/build" }, { "status", "GET", "/api/build/status" } } },

        { "guide", "How to work in Polyphase, as short notes. topic: porting (start here), scripts, ui, input, assets, testing. Works with no project open.",
          R"("topic":{"type":"string","enum":["porting","scripts","ui","input","assets","testing"]})",
          { { "read", "GET", "/api/guide" } } },

        { "occlusion", "Occlusion culling data for the open scene. bake, clear, status.",
          "",
          { { "bake", "POST", "/api/occlusion/bake" }, { "clear", "POST", "/api/occlusion/clear" }, { "status", "GET", "/api/occlusion/status" } } },
    };
    return kMcpTools;
}

static const char* kMcpInstructions =
    "Drives the Polyphase editor. Read the guide tool first: topic porting to bring a game in, then scripts, ui, input, assets, testing. "
    "Open a project with the project tool. "
    "Build scenes with node, set inspector values with node_properties, write Lua with scripts, "
    "then test: play start, input send, node get or lua eval, view game. "
    "Check the log with view log after play. Save with scene save and assets save; nothing saves itself.";

static std::string BuildMcpToolList()
{
    std::string out = "{\"tools\":[";
    bool firstTool = true;
    for (const McpTool& tool : GetMcpTools())
    {
        if (!firstTool) out += ",";
        firstTool = false;

        std::string actions;
        for (const McpAction& action : tool.mActions)
        {
            if (!actions.empty()) actions += ",";
            actions += std::string("\"") + action.mAction + "\"";
        }
        out += std::string("{\"name\":\"") + tool.mName + "\",\"description\":" + crow::json::wvalue(std::string(tool.mDescription)).dump()
            + ",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[" + actions + "]}";
        if (tool.mProperties[0] != '\0')
        {
            out += std::string(",") + tool.mProperties;
        }
        out += "},\"required\":[\"action\"]}}";
    }
    out += "]}";
    return out;
}

static std::string McpResult(const std::string& idJson, const std::string& resultJson)
{
    return "{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}";
}

static std::string McpError(const std::string& idJson, int code, const std::string& message)
{
    return "{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"error\":{\"code\":" + std::to_string(code)
        + ",\"message\":" + crow::json::wvalue(message).dump() + "}}";
}

static std::string McpToolText(const std::string& text, bool isError)
{
    crow::json::wvalue item;
    item["type"] = "text";
    item["text"] = text;
    crow::json::wvalue::list content;
    content.push_back(std::move(item));
    crow::json::wvalue j;
    j["content"] = std::move(content);
    j["isError"] = isError;
    return j.dump();
}

static std::string JsonScalarToString(const crow::json::rvalue& value)
{
    if (value.t() == crow::json::type::String)
    {
        return value.s();
    }
    return crow::json::wvalue(value).dump();
}

static std::string UrlEncode(const std::string& text)
{
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text)
    {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
        {
            out += static_cast<char>(c);
        }
        else
        {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

// Runs one tool action through the REST route it names.
static std::string CallMcpTool(ControllerApp& app, const crow::json::rvalue& params)
{
    if (!params.has("name"))
    {
        return McpToolText("Missing tool name", true);
    }
    const std::string toolName = params["name"].s();
    const McpTool* tool = nullptr;
    for (const McpTool& candidate : GetMcpTools())
    {
        if (toolName == candidate.mName)
        {
            tool = &candidate;
        }
    }
    if (tool == nullptr)
    {
        return McpToolText("Unknown tool: " + toolName, true);
    }

    crow::json::rvalue args;
    const bool hasArgs = params.has("arguments") && params["arguments"].t() == crow::json::type::Object;
    if (hasArgs)
    {
        args = params["arguments"];
    }
    const McpAction* action = nullptr;
    if (hasArgs && args.has("action"))
    {
        const std::string wanted = args["action"].s();
        for (const McpAction& candidate : tool->mActions)
        {
            if (wanted == candidate.mAction)
            {
                action = &candidate;
            }
        }
    }
    else if (tool->mActions.size() == 1)
    {
        action = &tool->mActions[0];
    }
    if (action == nullptr)
    {
        return McpToolText("Missing or unknown action for " + toolName, true);
    }

    // Fill {placeholders} from the arguments. Whatever's left goes in the body or query.
    std::string path = action->mPath;
    std::vector<std::string> used = { "action" };
    size_t open = 0;
    while ((open = path.find('{', open)) != std::string::npos)
    {
        const size_t close = path.find('}', open);
        const std::string name = path.substr(open + 1, close - open - 1);
        if (!hasArgs || !args.has(name))
        {
            return McpToolText("Missing argument: " + name, true);
        }
        const std::string value = JsonScalarToString(args[name]);
        path.replace(open, close - open + 1, value);
        open += value.size();
        used.push_back(name);
    }

    if (!ControllerRequestGuard::sProjectOpen.load() && !ControllerRequestGuard::WorksWithoutProject(path))
    {
        return McpToolText("No project is open. Use the project tool: open or new.", true);
    }

    const bool isGet = strcmp(action->mMethod, "GET") == 0;
    std::string query;
    crow::json::wvalue body = crow::json::wvalue::object();
    if (hasArgs)
    {
        for (const crow::json::rvalue& arg : args)
        {
            const std::string key = arg.key();
            if (std::find(used.begin(), used.end(), key) != used.end())
            {
                continue;
            }
            if (isGet)
            {
                query += (query.empty() ? "?" : "&") + UrlEncode(key) + "=" + UrlEncode(JsonScalarToString(arg));
            }
            else
            {
                body[key] = crow::json::wvalue(arg);
            }
        }
    }

    crow::request sub;
    sub.method = ::method_from_string(action->mMethod);
    sub.raw_url = path + query;
    sub.url = path;
    sub.url_params = crow::query_string(path + query);
    sub.body = isGet ? "" : body.dump();

    crow::response res;
    app.handle_full(sub, res);

    auto parsed = crow::json::load(res.body);
    const bool isObject = parsed && parsed.t() == crow::json::type::Object;
    const bool failed = res.code >= 400 || (isObject && parsed.has("error"));

    if (!failed && toolName == "guide" && isObject && parsed.has("text"))
    {
        return McpToolText(parsed["text"].s(), false);
    }

    if (!failed && isObject && parsed.has("data") && parsed.has("format"))
    {
        crow::json::wvalue item;
        item["type"] = "image";
        item["mimeType"] = "image/png";
        item["data"] = std::string(parsed["data"].s());
        crow::json::wvalue::list content;
        content.push_back(std::move(item));
        crow::json::wvalue j;
        j["content"] = std::move(content);
        return j.dump();
    }
    return McpToolText(res.body, failed);
}

static void RegisterMcpRoutes(ControllerApp& app, ControllerServer* server)
{
    CROW_ROUTE(app, "/mcp").methods("POST"_method, "GET"_method, "DELETE"_method)
    ([&app, server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);
        if (!ControllerRequestGuard::sMcpEnabled.load())
        {
            return crow::response(404, "application/json", ErrorJson("MCP is off. Turn it on in Preferences > Network, or launch with -mcp").dump());
        }
        if (req.method != crow::HTTPMethod::Post)
        {
            // Stateless server: no event stream to open and no session to end.
            return crow::response(405);
        }

        auto message = crow::json::load(req.body);
        if (!message || message.t() != crow::json::type::Object || !message.has("method"))
        {
            return crow::response(200, "application/json", McpError("null", -32600, "Invalid request"));
        }
        const std::string method = message["method"].s();
        if (!message.has("id"))
        {
            return crow::response(202);     // A notification: nothing to answer.
        }
        const std::string id = crow::json::wvalue(message["id"]).dump();

        std::string body;
        if (method == "initialize")
        {
            std::string version = "2025-06-18";
            if (message.has("params") && message["params"].has("protocolVersion"))
            {
                version = message["params"]["protocolVersion"].s();
            }
            crow::json::wvalue j;
            j["protocolVersion"] = version;
            j["capabilities"]["tools"] = crow::json::wvalue::object();
            j["serverInfo"]["name"] = "polyphase";
            j["serverInfo"]["version"] = POLYPHASE_VERSION_STRING;
            j["instructions"] = kMcpInstructions;
            body = McpResult(id, j.dump());
        }
        else if (method == "ping")
        {
            body = McpResult(id, "{}");
        }
        else if (method == "tools/list")
        {
            body = McpResult(id, BuildMcpToolList());
        }
        else if (method == "tools/call")
        {
            if (!message.has("params"))
            {
                body = McpError(id, -32602, "Missing params");
            }
            else
            {
                body = McpResult(id, CallMcpTool(app, message["params"]));
            }
        }
        else
        {
            body = McpError(id, -32601, "Method not found: " + method);
        }
        return crow::response(200, "application/json", body);
    });
}
