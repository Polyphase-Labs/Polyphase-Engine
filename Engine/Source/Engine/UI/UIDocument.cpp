#include "UI/UIDocument.h"
#include "UI/UILoader.h"
#include "UI/UITypes.h"

#include "Nodes/Widgets/Widget.h"
#include "Nodes/Widgets/Button.h"
#include "Nodes/Widgets/Text.h"
#include "Stream.h"
#include "Log.h"
#include "Utilities.h"
#include "Script.h"
#include "ScriptFunc.h"
#include "Datum.h"
#include "Engine.h"

#include <cstdio>
#include <algorithm>

FORCE_LINK_DEF(UIDocument);
DEFINE_ASSET(UIDocument);

// A document listens to its buttons with its root widget as the listener node,
// so the static signal handlers can find their way back to the document.
static std::unordered_map<Node*, UIDocument*> sDocumentsByRoot;

static const char* sDefaultXml =
    "<ui>\n"
    "  <style>\n"
    "    .root {\n"
    "      anchor: full-stretch;\n"
    "    }\n"
    "  </style>\n"
    "\n"
    "  <div id=\"root\" class=\"root\">\n"
    "  </div>\n"
    "</ui>\n";

//------------------------------------------------------------
// Constructor / Destructor
//------------------------------------------------------------

UIDocument::UIDocument()
{
    mType = UIDocument::GetStaticType();
}

UIDocument::~UIDocument()
{
    DestroyWidgetTree();
}

//------------------------------------------------------------
// Asset Interface
//------------------------------------------------------------

void UIDocument::Create()
{
    Asset::Create();

    if (mXmlSource.empty())
    {
        mXmlSource = sDefaultXml;
    }
}

void UIDocument::LoadStream(Stream& stream, Platform platform)
{
    Asset::LoadStream(stream, platform);

    stream.ReadString(mXmlSource);
    stream.ReadString(mBasePath);
    stream.ReadString(mSourceFilePath);
}

void UIDocument::SaveStream(Stream& stream, Platform platform)
{
    Asset::SaveStream(stream, platform);

    stream.WriteString(mXmlSource);
    stream.WriteString(mBasePath);
    stream.WriteString(mSourceFilePath);
}

bool UIDocument::Import(const std::string& path, ImportOptions* options)
{
    // Read the XML file
    FILE* file = fopen(path.c_str(), "rb");
    if (!file)
    {
        LogError("UIDocument: Failed to open file: %s", path.c_str());
        return false;
    }

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);

    mXmlSource.resize((size_t)size);
    fread(&mXmlSource[0], 1, (size_t)size, file);
    fclose(file);

    // Extract base path for resolving relative references
    size_t lastSlash = path.find_last_of("/\\");
    if (lastSlash != std::string::npos)
        mBasePath = path.substr(0, lastSlash + 1);
    else
        mBasePath = "";

    mSourceFilePath = path;
    mName = Asset::GetNameFromPath(path);

    return true;
}

void UIDocument::GatherProperties(std::vector<Property>& outProps)
{
    Asset::GatherProperties(outProps);
    outProps.push_back(Property(DatumType::String, "Source File", this, &mSourceFilePath));
}

glm::vec4 UIDocument::GetTypeColor()
{
    return { 0.2f, 0.8f, 0.6f, 1.0f };
}

const char* UIDocument::GetTypeName()
{
    return "UIDocument";
}

const char* UIDocument::GetTypeImportExt()
{
    return "xml";
}

//------------------------------------------------------------
// Instantiate
//------------------------------------------------------------

Widget* UIDocument::Instantiate()
{
    DestroyWidgetTree();

    // In editor builds, re-read the XML from the source file if available.
    // This allows iterating on XML/CSS without needing to reimport.
    if (!mSourceFilePath.empty())
    {
        FILE* srcFile = fopen(mSourceFilePath.c_str(), "rb");
        if (srcFile)
        {
            fseek(srcFile, 0, SEEK_END);
            long size = ftell(srcFile);
            fseek(srcFile, 0, SEEK_SET);
            if (size > 0)
            {
                mXmlSource.resize((size_t)size);
                fread(&mXmlSource[0], 1, (size_t)size, srcFile);

                // Update base path from source file path
                size_t lastSlash = mSourceFilePath.find_last_of("/\\");
                if (lastSlash != std::string::npos)
                    mBasePath = mSourceFilePath.substr(0, lastSlash + 1);

                LogDebug("UIDocument: Reloaded XML from source file: %s", mSourceFilePath.c_str());
            }
            fclose(srcFile);
        }
    }

    if (mXmlSource.empty())
    {
        LogError("UIDocument::Instantiate: No XML source loaded");
        return nullptr;
    }

    mLoadResult = UILoadResult();

    bool success = UILoader::Load(mXmlSource, mBasePath, mLoadResult);
    if (!success || !mLoadResult.mRootWidget)
    {
        LogError("UIDocument::Instantiate: Failed to parse XML");
        return nullptr;
    }

    mRootWidget = mLoadResult.mRootWidget;

    // Listen to every button in the tree so on-* attributes and SetCallback()
    // handlers fire without anyone having to poll.
    ConnectButtonEvents();

    // Apply initial data bindings
    UpdateDataBindings();

    return mRootWidget;
}

//------------------------------------------------------------
// Mount / Unmount
//------------------------------------------------------------

void UIDocument::Mount(Widget* parent)
{
    if (!parent)
    {
        LogError("UIDocument::Mount: Null parent");
        return;
    }

    if (!mRootWidget)
    {
        Instantiate();
    }

    if (mRootWidget)
    {
        mMountParent = parent;
        parent->AddChild(mRootWidget);

        // Propagate the parent's target screen to the entire UI widget tree
        uint8_t targetScreen = parent->GetTargetScreen();
        mRootWidget->Traverse([targetScreen](Node* node) -> bool {
            node->SetTargetScreen(targetScreen);
            return true;
        });
    }
}

void UIDocument::Unmount()
{
    if (mRootWidget && mMountParent)
    {
        // Find and remove the root widget from the mount parent
        for (uint32_t i = 0; i < mMountParent->GetNumChildren(); ++i)
        {
            if (mMountParent->GetChild(i) == mRootWidget)
            {
                mMountParent->RemoveChild(i);
                break;
            }
        }
    }
    mMountParent = nullptr;
}

//------------------------------------------------------------
// Queries
//------------------------------------------------------------

Widget* UIDocument::FindById(const std::string& id) const
{
    auto it = mLoadResult.mIdMap.find(id);
    if (it != mLoadResult.mIdMap.end())
        return it->second;
    return nullptr;
}

std::vector<Widget*> UIDocument::FindByClass(const std::string& className) const
{
    auto it = mLoadResult.mClassMap.find(className);
    if (it != mLoadResult.mClassMap.end())
        return it->second;
    return {};
}

Widget* UIDocument::GetRootWidget() const
{
    return mRootWidget;
}

//------------------------------------------------------------
// Data Binding
//------------------------------------------------------------

static const std::string sEmptyString;

void UIDocument::SetData(const std::string& key, const std::string& value)
{
    mDataStore[key] = value;
    UpdateDataBindings();
}

const std::string& UIDocument::GetData(const std::string& key) const
{
    auto it = mDataStore.find(key);
    if (it != mDataStore.end())
        return it->second;
    return sEmptyString;
}

void UIDocument::UpdateDataBindings()
{
    for (UIDataBinding& db : mLoadResult.mDataBindings)
    {
        if (!db.mWidget) continue;

        std::string result = db.mTemplateText;

        // Replace all {{key}} with data values
        size_t pos = 0;
        while ((pos = result.find("{{", pos)) != std::string::npos)
        {
            size_t end = result.find("}}", pos + 2);
            if (end == std::string::npos) break;

            std::string key = result.substr(pos + 2, end - pos - 2);

            // Trim whitespace from key
            size_t ks = key.find_first_not_of(" \t");
            size_t ke = key.find_last_not_of(" \t");
            if (ks != std::string::npos)
                key = key.substr(ks, ke - ks + 1);

            auto it = mDataStore.find(key);
            std::string replacement = (it != mDataStore.end()) ? it->second : "";

            result.replace(pos, end - pos + 2, replacement);
            pos += replacement.size();
        }

        // Apply result to the text widget
        if (db.mWidget->Is("Text"))
        {
            static_cast<Text*>(db.mWidget)->SetText(result);
        }
    }
}

//------------------------------------------------------------
// Event Callbacks
//------------------------------------------------------------

void UIDocument::SetCallback(
    const std::string& elementId,
    const std::string& eventName,
    const std::string& funcName)
{
    std::string key = elementId + ":" + eventName;
    mCallbacks[key].mFuncName = funcName;
}

void UIDocument::SetCallbackRef(
    const std::string& elementId,
    const std::string& eventName,
    int luaRef)
{
    std::string key = elementId + ":" + eventName;
    mCallbacks[key].mLuaRef = luaRef;
}

void UIDocument::Tick()
{
    // Nothing to poll: see ConnectButtonEvents().
}

void UIDocument::ConnectButtonEvents()
{
    DisconnectButtonEvents();

    if (mRootWidget == nullptr)
        return;

    sDocumentsByRoot[mRootWidget] = this;

    Widget* root = mRootWidget;
    mRootWidget->Traverse([this, root](Node* node) -> bool {
        if (node->Is("Button"))
        {
            Button* button = static_cast<Button*>(node);
            mButtonStates[node] = (uint8_t)button->GetState();
            node->ConnectSignal("Activated", root, &UIDocument::HandleButtonActivated);
            node->ConnectSignal("StateChanged", root, &UIDocument::HandleButtonStateChanged);
        }
        return true;
    });
}

void UIDocument::DisconnectButtonEvents()
{
    if (mRootWidget != nullptr)
    {
        auto it = sDocumentsByRoot.find(mRootWidget);
        if (it != sDocumentsByRoot.end() && it->second == this)
            sDocumentsByRoot.erase(it);
    }

    mButtonStates.clear();
}

void UIDocument::HandleButtonActivated(Node* listener, const std::vector<Datum>& args)
{
    auto it = sDocumentsByRoot.find(listener);
    if (it == sDocumentsByRoot.end() || args.empty())
        return;

    Node* node = args[0].GetNode().Get();
    if (node != nullptr && node->Is("Button"))
    {
        it->second->DispatchEvent(static_cast<Widget*>(node), "click");
    }
}

void UIDocument::HandleButtonStateChanged(Node* listener, const std::vector<Datum>& args)
{
    auto it = sDocumentsByRoot.find(listener);
    if (it == sDocumentsByRoot.end() || args.empty())
        return;

    Node* node = args[0].GetNode().Get();
    if (node == nullptr || !node->Is("Button"))
        return;

    UIDocument* doc = it->second;
    auto stateIt = doc->mButtonStates.find(node);
    if (stateIt == doc->mButtonStates.end())
        return;

    ButtonState prev = (ButtonState)stateIt->second;
    ButtonState cur = static_cast<Button*>(node)->GetState();
    stateIt->second = (uint8_t)cur;

    // A handler may destroy the document (loading another scene, say), so work
    // out which events happened first and touch nothing of ours afterwards.
    const char* events[2] = { nullptr, nullptr };
    int numEvents = 0;

    if (prev == ButtonState::Pressed && cur != ButtonState::Pressed)
        events[numEvents++] = "release";

    if (cur == ButtonState::Pressed && prev != ButtonState::Pressed)
        events[numEvents++] = "press";
    else if (cur == ButtonState::Hovered && prev == ButtonState::Normal)
        events[numEvents++] = "hover";

    Widget* widget = static_cast<Widget*>(node);
    for (int i = 0; i < numEvents; ++i)
    {
        // Look the document up again each time in case the last handler freed it.
        auto again = sDocumentsByRoot.find(listener);
        if (again == sDocumentsByRoot.end())
            break;
        again->second->DispatchEvent(widget, events[i]);
    }
}

void UIDocument::DispatchEvent(Widget* widget, const char* eventName)
{
#if LUA_ENABLED
    if (widget == nullptr)
        return;

    // Copy everything needed up front: the handler can destroy this document.
    std::string funcName;
    int luaRef = -1;

    // Callbacks registered from script (doc:SetCallback) are keyed by element id
    // and take priority over the XML attribute.
    for (auto& kv : mLoadResult.mIdMap)
    {
        if (kv.second == widget)
        {
            auto cbIt = mCallbacks.find(kv.first + ":" + eventName);
            if (cbIt != mCallbacks.end())
            {
                luaRef = cbIt->second.mLuaRef;
                funcName = cbIt->second.mFuncName;
            }
            break;
        }
    }

    if (luaRef < 0 && funcName.empty())
    {
        for (const UIEventBinding& eb : mLoadResult.mEventBindings)
        {
            if (eb.mWidget == widget && eb.mEventName == eventName)
            {
                funcName = eb.mHandlerName;
                break;
            }
        }
    }

    if (luaRef < 0 && funcName.empty())
        return;

    lua_State* L = GetLua();
    if (L == nullptr)
        return;

    Datum widgetArg(static_cast<Node*>(widget));

    // 1. A function passed to doc:SetCallback().
    if (luaRef >= 0)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, luaRef);
        if (lua_isfunction(L, -1))
        {
            ScriptFunc func(L, -1);
            lua_pop(L, 1);
            func.Call(1, &widgetArg);
        }
        else
        {
            lua_pop(L, 1);
        }
        return;
    }

    // 2. A method of that name on the nearest scripted node above the element:
    //    the Canvas showing the document, or whatever it sits under. This is the
    //    usual case: function MainMenu:OnPlay(button).
    for (Node* node = widget->GetParent(); node != nullptr; node = node->GetParent())
    {
        Script* script = node->GetScript();
        if (script != nullptr && script->HasFunction(funcName.c_str()))
        {
            node->CallFunction(funcName, { widgetArg });
            return;
        }
    }

    // 3. A global Lua function of that name.
    lua_getglobal(L, funcName.c_str());
    if (lua_isfunction(L, -1))
    {
        ScriptFunc func(L, -1);
        lua_pop(L, 1);
        func.Call(1, &widgetArg);
        return;
    }
    lua_pop(L, 1);

    LogWarning("UIDocument: on-%s handler '%s' was not found. Define it as a method on the "
               "script of the Canvas showing the document (or a node above it), or as a global function.",
               eventName, funcName.c_str());
#endif
}

//------------------------------------------------------------
// Cleanup
//------------------------------------------------------------

void UIDocument::DestroyWidgetTree()
{
    DisconnectButtonEvents();

    if (mRootWidget && mMountParent)
    {
        Unmount();
    }

    mRootWidget = nullptr;
    mMountParent = nullptr;
    mLoadResult = UILoadResult();
}
