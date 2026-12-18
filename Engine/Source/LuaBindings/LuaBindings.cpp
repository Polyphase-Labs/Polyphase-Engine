#include "Constants.h"

#if LUA_ENABLED

#include "LuaBindings/Vector_Lua.h"
#include "LuaBindings/Rect_Lua.h"
#include "LuaBindings/Engine_Lua.h"
#include "LuaBindings/Script_Lua.h"
#include "LuaBindings/Input_Lua.h"
#include "LuaBindings/PlayerInput_Lua.h"
#include "LuaBindings/Audio_Lua.h"
#include "LuaBindings/Gizmos_Lua.h"
#include "LuaBindings/Maths_Lua.h"
#include "LuaBindings/Network_Lua.h"
#include "LuaBindings/Http_Lua.h"
#include "LuaBindings/WebSocket_Lua.h"
#include "LuaBindings/Serial_Lua.h"
#include "LuaBindings/Bluetooth_Lua.h"
#include "LuaBindings/Renderer_Lua.h"
#include "LuaBindings/System_Lua.h"
#include "LuaBindings/Log_Lua.h"
#include "LuaBindings/Debugger_Lua.h"
#include "LuaBindings/Tween_Lua.h"
#include "LuaBindings/TransformKeyframe_Lua.h"
#include "LuaBindings/Easing_Lua.h"
#include "LuaBindings/World_Lua.h"
#include "LuaBindings/Node_Lua.h"
#include "LuaBindings/Node3d_Lua.h"
#include "LuaBindings/Primitive3d_Lua.h"
#include "LuaBindings/Mesh3d_Lua.h"
#include "LuaBindings/StaticMesh3d_Lua.h"
#include "LuaBindings/SkeletalMesh3d_Lua.h"
#include "LuaBindings/Camera3d_Lua.h"
#include "LuaBindings/Light3d_Lua.h"
#include "LuaBindings/DirectionalLight3d_Lua.h"
#include "LuaBindings/PointLight3d_Lua.h"
#include "LuaBindings/SpotLight3d_Lua.h"
#include "LuaBindings/Audio3d_Lua.h"
#include "LuaBindings/Box3d_Lua.h"
#include "LuaBindings/Capsule3d_Lua.h"
#include "LuaBindings/Particle3d_Lua.h"
#include "LuaBindings/Spline3d_Lua.h"
#include "LuaBindings/ShadowMesh3d_Lua.h"
#include "LuaBindings/InstancedMesh3d_Lua.h"
#include "LuaBindings/TextMesh3d_Lua.h"
#include "LuaBindings/Voxel3d_Lua.h"
#include "LuaBindings/Terrain3d_Lua.h"
#include "LuaBindings/TileMap2d_Lua.h"
#include "LuaBindings/Sphere3d_Lua.h"
#include "LuaBindings/Asset_Lua.h"
#include "LuaBindings/Scene_Lua.h"
#include "LuaBindings/Material_Lua.h"
#include "LuaBindings/MaterialInstance_Lua.h"
#include "LuaBindings/MaterialLite_Lua.h"
#include "LuaBindings/ParticleSystem_Lua.h"
#include "LuaBindings/ParticleSystemInstance_Lua.h"
#include "LuaBindings/StaticMesh_Lua.h"
#include "LuaBindings/SoundWave_Lua.h"
#include "LuaBindings/SkeletalMesh_Lua.h"
#include "LuaBindings/SkeletalAnimationAsset_Lua.h"
#include "LuaBindings/BoneMaskAsset_Lua.h"
#include "LuaBindings/Texture_Lua.h"
#include "LuaBindings/Font_Lua.h"
#include "LuaBindings/Timeline_Lua.h"
#include "LuaBindings/TimelinePlayer_Lua.h"
#include "LuaBindings/TransformAnimationAsset_Lua.h"
#include "LuaBindings/TransformAnimationNode3d_Lua.h"
#include "LuaBindings/TransformAnimationWidget_Lua.h"
#include "LuaBindings/DataAsset_Lua.h"
#include "LuaBindings/NodeGraphPlayer_Lua.h"
#include "LuaBindings/AssetManager_Lua.h"
#include "LuaBindings/Widget_Lua.h"
#include "LuaBindings/Quad_Lua.h"
#include "LuaBindings/SpriteAnimation_Lua.h"
#include "LuaBindings/SpriteAnimator_Lua.h"
#include "LuaBindings/AnimatedWidget_Lua.h"
#include "LuaBindings/AnimatedSprite3d_Lua.h"
#include "LuaBindings/Text_Lua.h"
#include "LuaBindings/Button_Lua.h"
#include "LuaBindings/InputActionPrompt_Lua.h"
#include "LuaBindings/Slider_Lua.h"
#include "LuaBindings/InputField_Lua.h"
#include "LuaBindings/LineEdit_Lua.h"
#include "LuaBindings/CheckBox_Lua.h"
#include "LuaBindings/ProgressBar_Lua.h"
#include "LuaBindings/SpinBox_Lua.h"
#include "LuaBindings/ComboBox_Lua.h"
#include "LuaBindings/ScrollContainer_Lua.h"
#include "LuaBindings/Window_Lua.h"
#include "LuaBindings/DialogWindow_Lua.h"
#include "LuaBindings/ToolTipWidget_Lua.h"
#include "LuaBindings/ListViewWidget_Lua.h"
#include "LuaBindings/ListViewItemWidget_Lua.h"
#include "LuaBindings/WindowManager_Lua.h"
#include "LuaBindings/ToolTipManager_Lua.h"
#include "LuaBindings/Canvas_Lua.h"
#include "LuaBindings/Poly_Lua.h"
#include "LuaBindings/PolyRect_Lua.h"
#include "LuaBindings/UIDocument_Lua.h"
#include "LuaBindings/Signal_Lua.h"
#include "LuaBindings/SignalBus_Lua.h"
#include "LuaBindings/Stream_Lua.h"
#include "LuaBindings/TimerManager_Lua.h"
#include "LuaBindings/Property_Lua.h"

#include "LuaBindings/SaveData_Lua.h"
#include "LuaBindings/Misc_Lua.h"
#include "LuaBindings/TinyLLM_Lua.h"
#include "LuaBindings/LoadingMenu_Lua.h"

#include "ScriptUtils.h"

#include <string.h>

static std::string sOriginalPath;

void BindLuaInterface()
{
    Vector_Lua::Bind();
    Rect_Lua::Bind();
    Engine_Lua::Bind();
    Script_Lua::Bind();
    Input_Lua::Bind();
    PlayerInput_Lua::Bind();
    Audio_Lua::Bind();
    Gizmos_Lua::Bind();
    Log_Lua::Bind();
    Debugger_Lua::Bind();
    Maths_Lua::Bind();
    Network_Lua::Bind();
    Http_Lua::Bind();
    WebSocket_Lua::Bind();
    Serial_Lua::Bind();
    Bluetooth_Lua::Bind();
    Renderer_Lua::Bind();
    System_Lua::Bind();
    SaveData_Lua::Bind();
    World_Lua::Bind();
    AssetManager_Lua::Bind();
    Stream_Lua::Bind();
    Signal_Lua::Bind();
    SignalBus_Lua::Bind();
    LoadingMenu_Lua::Bind();
    TimerManager_Lua::Bind();
    Easing_Lua::Bind();
    Tween_Lua::Bind();
    TransformKeyframe_Lua::Bind();
    Property_Lua::Bind();

    // Components need to be bound in hierarchy order.
    // Derived classes need to come after parent classes.
    Node_Lua::Bind();
    Node3D_Lua::Bind();
    Primitive3D_Lua::Bind();
    Mesh3D_Lua::Bind();
    StaticMesh3D_Lua::Bind();
    SkeletalMesh3D_Lua::Bind();
    Camera3D_Lua::Bind();
    Light3D_Lua::Bind();
    DirectionalLight3D_Lua::Bind();
    PointLight3D_Lua::Bind();
    SpotLight3D_Lua::Bind();
    Audio3D_Lua::Bind();
    Box3D_Lua::Bind();
    Capsule3D_Lua::Bind();
    Particle3D_Lua::Bind();
    Spline3D_Lua::Bind();
    SpriteAnimator_Lua::Bind();
    AnimatedSprite3D_Lua::Bind();
    ShadowMesh3D_Lua::Bind();
    InstancedMesh3D_Lua::Bind();
    TextMesh3D_Lua::Bind();
    Voxel3D_Lua::Bind();
    Terrain3D_Lua::Bind();
    TileMap2D_Lua::Bind();
    Sphere3D_Lua::Bind();
    TimelinePlayer_Lua::Bind();
    NodeGraphPlayer_Lua::Bind();
    TransformAnimationNode3D_Lua::Bind();
    TransformAnimationWidget_Lua::Bind();

    // Assets need to be bound in hierarchy order.
    Asset_Lua::Bind();
    Scene_Lua::Bind();
    Material_Lua::Bind();
    MaterialInstance_Lua::Bind();
    MaterialLite_Lua::Bind();
    ParticleSystem_Lua::Bind();
    ParticleSystemInstance_Lua::Bind();
    StaticMesh_Lua::Bind();
    SoundWave_Lua::Bind();
    SpriteAnimation_Lua::Bind();
    SkeletalMesh_Lua::Bind();
    SkeletalAnimationAsset_Lua::Bind();
    BoneMaskAsset_Lua::Bind();
    Texture_Lua::Bind();
    Font_Lua::Bind();
    Timeline_Lua::Bind();
    TransformAnimationAsset_Lua::Bind();
    DataAsset_Lua::Bind();
    UIDocument_Lua::Bind();

    // Widgets need to be bound in hierarchy order
    Widget_Lua::Bind();
    Quad_Lua::Bind();
    AnimatedWidget_Lua::Bind();
    Text_Lua::Bind();
    Button_Lua::Bind();
    InputActionPrompt_Lua::Bind();
    Slider_Lua::Bind();
    InputField_Lua::Bind();
    LineEdit_Lua::Bind();
    CheckBox_Lua::Bind();
    ProgressBar_Lua::Bind();
    SpinBox_Lua::Bind();
    ComboBox_Lua::Bind();
    ScrollContainer_Lua::Bind();
    Window_Lua::Bind();
    DialogWindow_Lua::Bind();
    ToolTipWidget_Lua::Bind();
    ListViewWidget_Lua::Bind();
    ListViewItemWidget_Lua::Bind();
    WindowManager_Lua::Bind();
    ToolTipManager_Lua::Bind();
    Canvas_Lua::Bind();
    Poly_Lua::Bind();
    PolyRect_Lua::Bind();

    Misc_Lua::BindMisc();

    TinyLLM_Lua_Register(GetLua());
}

void UpdateLuaPath()
{
    lua_State* L = GetLua();

    if (L != nullptr)
    {
        std::string projectScriptPath = GetEngineState()->mProjectDirectory + "Scripts/?.lua;";
        std::string engineScriptPath = "Engine/Scripts/?.lua;";

        lua_getglobal(L, "package"); // 1
        lua_pushstring(L, sOriginalPath.c_str()); // 2
        lua_pushstring(L, projectScriptPath.c_str()); // 3
        lua_pushstring(L, engineScriptPath.c_str()); // 4

        lua_concat(L, 3); // 2
        lua_setfield(L, -2, "path"); // 1

        lua_pop(L, 1); // pop package table
    }
}

// Lua's stock searchers only know package.path, i.e. loose .lua files sitting on
// a filesystem. That works in the editor and then fails in every packaged build,
// where scripts live in the embedded table (gEmbeddedScripts) or inside
// Content.pak and there is nothing on disk to find -- require() reports
// "module 'Foo' not found" for a script the build definitely shipped. Resolve
// through ScriptUtils instead, which knows all three sources.
//
// Dotted module names are left alone: Lua maps those onto directory paths, which
// the flat class-name registry has no equivalent for. They keep falling through
// to the stock searchers.
static int EngineScriptSearcher(lua_State* L)
{
    const char* moduleName = luaL_checkstring(L, 1);

    std::string source;
    if (strchr(moduleName, '.') != nullptr ||
        !ScriptUtils::ReadScriptSource(moduleName, source))
    {
        lua_pushfstring(L, "\n\tno engine script '%s' (embedded table, Content.pak, or Scripts/)", moduleName);
        return 1;
    }

    const std::string chunkName = std::string("@") + moduleName + ".lua";

    if (luaL_loadbuffer(L, source.c_str(), source.size(), chunkName.c_str()) != LUA_OK)
    {
        return luaL_error(L, "error loading module '%s':\n\t%s", moduleName, lua_tostring(L, -1));
    }

    // require calls the loader as loader(name, extraValue).
    lua_pushstring(L, moduleName);
    return 2;
}

// Appended after the stock searchers, not ahead of them, so a loose .lua on disk
// still wins in the editor and script edits keep taking effect without a
// repackage. The engine sources are the fallback.
static void InstallEngineScriptSearcher()
{
    lua_State* L = GetLua();

    if (L == nullptr)
    {
        return;
    }

    lua_getglobal(L, "package");            // 1
    lua_getfield(L, -1, "searchers");       // 2

    if (lua_istable(L, -1))
    {
        const int numSearchers = (int)lua_rawlen(L, -1);
        lua_pushcfunction(L, EngineScriptSearcher);
        lua_rawseti(L, -2, numSearchers + 1);
    }

    lua_pop(L, 2);
}

void SetupLuaPath()
{
    // Grab and save the initial path so we can update it if the project changes.
    lua_State* L = GetLua();

    lua_getglobal(L, "package"); // 1
    lua_getfield(L, -1, "path"); // 2

    sOriginalPath = lua_tostring(L, -1);
    sOriginalPath += ";";

    lua_pop(L, 2); // pop package table and path string

    // Then update the package.path variable to include our script folders.
    UpdateLuaPath();

    InstallEngineScriptSearcher();
}

#endif
