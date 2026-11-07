// Included by ControllerServerRoutes.cpp before the MCP routes.
//
// Text behind the MCP guide tool. An agent on an installed editor has no repo to read, so what it
// needs to port a game lives in the binary. Keep each topic short, and keep it in step with
// .claude/skills/polyphase-port/SKILL.md and .llm/Porting.md, which carry the long versions.

struct McpGuideTopic
{
    const char* mName;
    const char* mText;
};

static const McpGuideTopic kMcpGuideTopics[] =
{
    { "porting", R"GUIDE(Porting a game into Polyphase

Order of work:
1. project new, then project set_settings for the window size. Launch with -mcp <port>. A port of a Kitlig game goes in its Kitlig project at dev/<slug>, the slug of its web/<slug> folder; project new names the project after the folder.
2. Convert assets first (guide assets). Import models as scenes, rigged models with combine, then sound, textures and fonts.
3. Write the Lua (guide scripts). Port game logic as is: same constants, same order of updates.
4. Build each scene with batch, a few hundred requests at a time. Use one script per scene so a scene can be rebuilt.
5. Build the UI (guide ui), then wire gamepad focus.
6. Test by driving it (guide testing). Do this after every scene, not at the end.
7. Compare screenshots with the original at the same camera spot, then tune light and sky.
8. build start, poll build status. The package reuses Release/Polyphase.exe, so an engine change needs a fresh Release build first.

Mapping in brief: entity to node; parent to parent, then set Position, Rotation and Scale on the child, because node create takes world values and attaching keeps the world transform; primitive box to SM_Cube (it's 2 units wide, so halve the scale); model to a linked scene or StaticMesh3D; rigged model to SkeletalMesh3D; repeated uniform-scale props to InstancedMesh3D; directional or point light to DirectionalLight3D or PointLight3D; HTML overlay to widgets under a Canvas; CSS font to one Font asset per weight and style; shader material to MaterialLite plus Lua animating UVs or colour.

Keep a script that rebuilds everything from an empty project. Hand edits over MCP are lost the next time a scene is rebuilt.

Check the licence of everything you bring in. System fonts such as Segoe UI can't ship with a game.)GUIDE" },

    { "scripts", R"GUIDE(Lua in Polyphase

A script is a global table named after its file, attached with node_properties set name Script. The table's functions run with self as the node:
  Race = {}
  function Race:Create() self.speed = 1 end
  function Race:GatherProperties() return { { name = 'speed', type = DatumType.Float } } end
  function Race:Start() local world = self:GetWorld() end
  function Race:Tick(dt) end

Write with scripts write; it refuses code that doesn't compile. Other files load with Script.Load('Name').

Start order isn't guaranteed, and it can differ on the first play after launch, so a script mustn't count on another's Start having run: have each call a shared setup that does its work once per scene, keyed on root:GetNodeId(). Test with a freshly launched editor, not only a warm one.
world:GetLoadedSceneName() is empty for the scene play started in; the root node's name, SC_Level1_Root, gives it.

Common calls: world:FindNode('Name'), node:FindChild('Name'), node:SetPosition(Vec(x, y, z)), node:SetRotation(Vec(x, y, z)) in degrees, node:SetVisible(on), cam:LookAt(point), world:LoadScene('SC_Name'), LoadAsset('name'), Audio.PlaySound2D(asset, volume, pitch, start, loop), Audio.StopAllSounds(), particle:EnableEmission(on), particle:Reset().

Numbers are 32-bit: Lua is built with LUA_32BITS, floats have about 7 digits and integers stop at 2147483647. Physics ported from doubles needs a small tolerance in its overlap tests.

From JavaScript: arrays start at 1, and a table given [0]= keeps source indices. != is ~=, && is and, || is or. 0 and '' are true. String joins use .. and there's no ++ or +=. Math.atan2(y, x) is math.atan(y, x).

SetRotation applies Z, Y, X. three.js Euler XYZ is the other order, so a node turning on more than one axis needs SetRotationQuat(Vec(x, y, z, w)).

Push text only when it changes; SetText lays the widget out again. Button callbacks are fields: button.OnActivated = function() end.
LoadScene isn't instant when called from a script. Stop looping sounds yourself: they outlive the scene.)GUIDE" },

    { "ui", R"GUIDE(Widgets

Create widgets under the scene's Canvas: Quad, Text, Button, Poly. Set Anchor (0 top left, 1 top middle, 2 top right, 3 middle left, 4 middle, 5 middle right, 6 bottom left, 7 bottom middle, 8 bottom right, 16 fill), then Offset and Size in pixels. For fill, Offset and Size are margins, so [0,0].

Lay out at one resolution, then scale in Lua: Renderer.SetGlobalUiScale(Renderer.GetScreenResolution(1).y / 1080).

Widgets only draw during play. Use play start before view game to see them.

A widget's colour alpha carries to its children. Don't put text or buttons inside a see-through Quad: make a plain Widget, then a Quad backdrop and the content as siblings under it.

Quad has Corner Radius, Border Width and Border Color. A border grows outward, and a Button's Scissor crops it. Poly draws lines from AddVertex.

Text: Font, Text Size, Hori and Vert Justification, Outline Size, Outline Color (Vulkan only). There's no text shadow. A font bakes one atlas at its size, and text larger than that blurs.

Button: set Normal, Hovered and Pressed Color, Text-Color, Font. It answers mouse, gamepad and keyboard with no script. See guide input for focus.)GUIDE" },

    { "input", R"GUIDE(Input

Lua: Input.IsKeyDown(Key.W), Input.IsKeyPressed(Key.F), Input.IsGamepadDown(Gamepad.A), Input.IsGamepadPressed(Gamepad.A), Input.GetGamepadAxis(Gamepad.AxisLX), Input.IsGamepadConnected(0), Input.ShowCursor(on), Input.LockCursor(on).

Menus need no script. On a Button:
  Default Focus: selected when the screen opens. Give every screen one.
  Cancel Button: answers B and Escape.
  Selected Border Width and Color: shows which button is selected.
Direction goes to the nearest visible button, or to Nav Up, Down, Left, Right where set. A, Enter and Space confirm. Button.SetSelected(button) moves focus from Lua, for instance when a panel opens. Only Button takes part: CheckBox, Slider and the rest need their own handling.

Simulated input with the input tool: {type:key,key:'W',action:'down'} (key names have spaces, such as Left Shift: types keys), {type:gamepadButton,gamepad:0,button:0,action:'tap',frames:3}, {type:gamepadAxis,gamepad:0,axis:2,value:1}. Read button and axis numbers from Lua: return Gamepad.A, Gamepad.AxisLX. A gamepad button needs an explicit up, or use tap. Key names come from types keys.

Send {type:mouseExclusive,value:true} before play start, or the real mouse interferes. input release lets everything go.

Escape stops play in the editor, so test it in the packaged game.)GUIDE" },

    { "assets", R"GUIDE(Assets

Formats: png, jpg, bmp, tga; glb, gltf, fbx, dae, obj; wav; ttf, otf, woff, xml. No mp3 or ogg: convert to wav. woff2 is refused: convert to ttf, or use the woff beside it.

Sound: 44.1 kHz. Other rates are resampled unless sampleRate is keep; convert first and it's exact.
Textures: power-of-two sides. Others are resized unless nonPowerOfTwo is pad. Keep big panoramas to 2048 wide.
The result lists anything changed in fixups. If pendingDialogs is above 0, the import stalled on an editor dialog.

Folders first: assets mkdir path. An import into a missing folder is refused.

Models: assets import scene true, sceneName, directory, enableCollision false for scenery, shareAssets true with sharedFolder (one name) to reuse materials and textures across a kit. Colours and alpha from glTF arrive on the material. Meshes are named SM_<scene>_<mesh>, and a scene SC_<scene>. Imported nodes have Collision on: turn it off unless you need it.

Rigged models: a scene import makes them static. assets import combine true, name SK_<name>, directory gives one SkeletalMesh with all the file's meshes and clips. Put it on a SkeletalMesh3D, Skeletal Mesh property, and PlayAnimation(name, 0, loop, 1, 1).

A glb can carry a node offset, so a pivot may not be at the mesh's centre.

Physics means a dynamic body. Static geometry wants Collision alone. Games with their own movement want neither.

Node scale: a node with children is forced to uniform scale, so stretch only leaf nodes. InstancedMesh3D instances scale per axis.
SM_Cube is 2 units wide. Engine assets show with assets list engine 1.

Road kits: rigid tiles turned along a curve leave wedge gaps on the outer edge. Bend the tile meshes along the centreline into one mesh per material and import that as a glb. It's seamless and far fewer nodes.

Fonts: one asset per weight and style; there's no synthetic bold or italic. fontSize sets the atlas, up to 96. The font's bytes ship with the game, so its licence has to allow that, and most ask for the licence text beside it.

Move and tidy with assets move, copy, mkdir, rmdir. Nothing saves itself: scene save and assets save.)GUIDE" },

    { "testing", R"GUIDE(Testing a port

Build a test that plays the game with the input tool only. lua eval reads state; it doesn't write game state, or the test proves nothing.

Give the game one read-only function that returns its state as JSON, for example Race.Snapshot(). Keep test-only writes out of shipped scripts.

Driving test: send mouseExclusive, play start, then loop: read state, decide, send only changed keys, about 20 times a second. Exit non-zero unless every control was seen working and a goal was reached. Run it with gamepad events too.

Menu test: every screen, by gamepad alone. After each press read Button.GetSelected():GetName(). Check the default on opening, D-pad and stick, that a held stick moves once, that the press opening a screen doesn't press its first button, B, then keyboard, then mouse. Do one whole loop with no mouse: menu, game, results, next, menu.

Screenshots: view game. Move the camera to fixed spots for before and after, and restore it. view game is the preview at the project's window size.

Stuck test: walk every wall, corner and doorway by input and read position over time. Give every wait in a test a hard timeout, and fail when nothing changes.

Log: view log with minSeverity 2 after every run. Zero Lua errors is part of passing.

scene info gives the running scene during play. play timescale speeds up waiting.

Then package and run the exe: an editor pass doesn't prove the package. The MCP server isn't in a packaged game, so drive that with real input, and try Escape there.)GUIDE" },
};

static const char* FindMcpGuide(const std::string& topic)
{
    for (const McpGuideTopic& entry : kMcpGuideTopics)
    {
        if (topic == entry.mName)
        {
            return entry.mText;
        }
    }
    return nullptr;
}

static void RegisterGuideRoutes(ControllerApp& app, ControllerServer* server)
{
    CROW_ROUTE(app, "/api/guide").methods("GET"_method)
    ([server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);
        crow::json::wvalue j;
        const char* topic = req.url_params.get("topic");
        const char* text = FindMcpGuide(topic != nullptr ? topic : "porting");
        if (text == nullptr)
        {
            j["error"] = std::string("Unknown topic: ") + topic;
        }
        else
        {
            j["text"] = text;
        }
        crow::json::wvalue::list topics;
        for (const McpGuideTopic& entry : kMcpGuideTopics)
        {
            topics.push_back(entry.mName);
        }
        j["topics"] = std::move(topics);
        return crow::response(200, "application/json", j.dump());
    });
}
