#if EDITOR

#include "TutorialScript.h"

#include "Engine.h"
#include "World.h"
#include "AssetManager.h"
#include "Assets/Scene.h"
#include "EditorState.h"
#include "Input/Input.h"
#include "Input/InputMap.h"
#include "Nodes/Node.h"
#include "Nodes/3D/Camera3d.h"

#include "document.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <sstream>

namespace
{
    typedef rapidjson::Value Json;

    std::string Lower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return text;
    }

    bool Has(const Json& value, const char* key)
    {
        return value.IsObject() && value.HasMember(key);
    }

    std::string GetString(const Json& value, const char* key, const std::string& fallback = "")
    {
        return (Has(value, key) && value[key].IsString()) ? std::string(value[key].GetString()) : fallback;
    }

    float GetFloat(const Json& value, const char* key, float fallback)
    {
        return (Has(value, key) && value[key].IsNumber()) ? value[key].GetFloat() : fallback;
    }

    int32_t GetInt(const Json& value, const char* key, int32_t fallback)
    {
        return (Has(value, key) && value[key].IsNumber()) ? (int32_t)value[key].GetDouble() : fallback;
    }

    bool GetBool(const Json& value, const char* key, bool fallback)
    {
        return (Has(value, key) && value[key].IsBool()) ? value[key].GetBool() : fallback;
    }

    bool GetVec3(const Json& value, const char* key, glm::vec3& out)
    {
        if (!Has(value, key) || !value[key].IsArray() || value[key].Size() != 3)
            return false;
        const Json& list = value[key];
        if (!list[0].IsNumber() || !list[1].IsNumber() || !list[2].IsNumber())
            return false;
        out = glm::vec3(list[0].GetFloat(), list[1].GetFloat(), list[2].GetFloat());
        return true;
    }

    // A key by its InputMap name ("W", "Space", "Enter"), case ignored, or a raw code.
    int32_t ResolveKey(const Json& value)
    {
        if (value.IsNumber())
        {
            return (int32_t)value.GetDouble();
        }
        if (!value.IsString())
        {
            return -1;
        }
        const std::string wanted = Lower(value.GetString());
        for (int32_t code = 0; code < INPUT_MAX_KEYS; ++code)
        {
            const char* name = InputMap::GetKeyCodeName(code);
            if (name == nullptr || name[0] == '\0' || (unsigned char)name[0] >= 0x80 || strcmp(name, "-") == 0)
                continue;
            if (Lower(name) == wanted)
            {
                return code;
            }
        }
        return -1;
    }

    bool ParseTarget(const Json& value, UiTarget& out, std::string& error)
    {
        if (value.IsString())
        {
            out.mLabel = value.GetString();
        }
        else if (value.IsArray())
        {
            if (value.Size() != 2 || !value[0].IsNumber() || !value[1].IsNumber())
            {
                error = "A point target is [x, y]";
                return false;
            }
            out.mHasPoint = true;
            out.mX = value[0].GetFloat();
            out.mY = value[1].GetFloat();
        }
        else if (value.IsObject())
        {
            if (Has(value, "x") && Has(value, "y"))
            {
                out.mHasPoint = true;
                out.mX = GetFloat(value, "x", 0.0f);
                out.mY = GetFloat(value, "y", 0.0f);
            }
            out.mLabel = GetString(value, "label");
            out.mWindow = GetString(value, "window");
            out.mIndex = GetInt(value, "index", -1);
            out.mPartial = GetBool(value, "partial", false);
            const std::string id = GetString(value, "id");
            if (!id.empty())
            {
                out.mId = (uint32_t)strtoul(id.c_str(), nullptr, 16);
            }
        }

        if (!out.IsSet())
        {
            error = "A target is a label, [x, y], or an object with label, id, or x and y";
            return false;
        }
        return true;
    }

    bool ParseTargetField(const Json& step, const char* key, const std::string& type, UiTarget& out, std::string& error)
    {
        if (!Has(step, key))
        {
            error = type + " needs '" + key + "'";
            return false;
        }
        return ParseTarget(step[key], out, error);
    }

    int32_t ParseButton(const Json& step)
    {
        if (!Has(step, "button"))
            return 0;
        if (step["button"].IsNumber())
            return (int32_t)step["button"].GetDouble();
        const std::string name = GetString(step, "button");
        if (name == "right") return 1;
        if (name == "middle") return 2;
        return 0;
    }

    UiAction MakeCall(UiCallFunction function)
    {
        UiAction action;
        action.mType = UiActionType::Call;
        action.mCall = std::move(function);
        return action;
    }

    // --- Steps that change the editor directly rather than through its UI ----

    bool ParseSelect(const Json& step, std::vector<UiAction>& out, std::string& error)
    {
        std::vector<std::string> names;
        if (Has(step, "nodes") && step["nodes"].IsArray())
        {
            for (const Json& name : step["nodes"].GetArray())
            {
                if (name.IsString())
                {
                    names.push_back(name.GetString());
                }
            }
        }
        else if (Has(step, "node"))
        {
            names.push_back(GetString(step, "node"));
        }
        else
        {
            error = "select needs nodes or node";
            return false;
        }

        out.push_back(MakeCall([names](float, std::string& callError) -> bool
        {
            GetEditorState()->SetSelectedNode(nullptr);
            for (const std::string& name : names)
            {
                Node* node = GetWorld(0) != nullptr ? GetWorld(0)->FindNode(name) : nullptr;
                if (node == nullptr)
                {
                    callError = "select: no node named '" + name + "' in the open scene";
                    return true;
                }
                GetEditorState()->AddSelectedNode(node, false);
            }
            return true;
        }));
        return true;
    }

    bool ParseOpenScene(const Json& step, std::vector<UiAction>& out, std::string& error)
    {
        const std::string name = GetString(step, "name");
        if (name.empty())
        {
            error = "openScene needs a name";
            return false;
        }

        out.push_back(MakeCall([name](float, std::string& callError) -> bool
        {
            // LoadAsset, not GetAsset: scenes are on disk until something opens them.
            Asset* asset = LoadAsset(name);
            Scene* scene = asset != nullptr ? asset->As<Scene>() : nullptr;
            if (scene == nullptr)
            {
                callError = "openScene: no scene named '" + name + "'";
                return true;
            }
            GetEditorState()->OpenEditScene(scene);
            return true;
        }));

        // The hierarchy and viewport fill in over the next frames.
        UiAction settle;
        settle.mType = UiActionType::Wait;
        settle.mSeconds = 0.3f;
        out.push_back(settle);
        return true;
    }

    bool ParsePlay(const Json& step, std::vector<UiAction>& out, std::string& error)
    {
        const std::string action = GetString(step, "action", "start");
        if (action != "start" && action != "stop")
        {
            error = "play takes action start or stop";
            return false;
        }
        const bool start = (action == "start");

        out.push_back(MakeCall([start](float, std::string&) -> bool
        {
            EditorState* state = GetEditorState();
            if (start && !state->mPlayInEditor)
            {
                state->RequestBeginPlayInEditor();
            }
            else if (!start && state->mPlayInEditor)
            {
                state->RequestEndPlayInEditor();
            }
            return true;
        }));

        UiAction settle;
        settle.mType = UiActionType::Wait;
        settle.mSeconds = 0.3f;
        out.push_back(settle);
        return true;
    }

    // The fly camera recentres the real pointer, so a script moves the editor
    // camera by easing it to a pose instead of steering it.
    bool ParseCamera(const Json& step, std::vector<UiAction>& out, std::string& error)
    {
        struct Move
        {
            bool mHasPosition = false;
            bool mHasRotation = false;
            bool mHasLookAt = false;
            glm::vec3 mPosition = {};
            glm::vec3 mRotation = {};
            glm::vec3 mLookAt = {};
            float mSeconds = 1.0f;

            bool mStarted = false;
            float mTime = 0.0f;
            glm::vec3 mFromPosition = {};
            glm::quat mFromRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            glm::quat mToRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        };

        auto move = std::make_shared<Move>();
        move->mHasPosition = GetVec3(step, "position", move->mPosition);
        move->mHasRotation = GetVec3(step, "rotation", move->mRotation);
        move->mHasLookAt = GetVec3(step, "lookAt", move->mLookAt);
        move->mSeconds = GetFloat(step, "seconds", 1.0f);
        if (!move->mHasPosition && !move->mHasRotation && !move->mHasLookAt)
        {
            error = "camera needs position, rotation or lookAt, each [x, y, z]";
            return false;
        }

        out.push_back(MakeCall([move](float deltaTime, std::string& callError) -> bool
        {
            Camera3D* camera = GetEditorState()->GetEditorCamera();
            if (camera == nullptr)
            {
                callError = "camera: there is no editor camera";
                return true;
            }

            if (!move->mStarted)
            {
                move->mStarted = true;
                move->mFromPosition = camera->GetWorldPosition();
                move->mFromRotation = camera->GetWorldRotationQuat();
                if (!move->mHasPosition)
                {
                    move->mPosition = move->mFromPosition;
                }

                // Where it should face at the end: found by putting it there
                // for a moment, since LookAt works from the current position.
                move->mToRotation = move->mFromRotation;
                if (move->mHasRotation)
                {
                    move->mToRotation = glm::quat(glm::radians(move->mRotation));
                }
                if (move->mHasLookAt)
                {
                    camera->SetWorldPosition(move->mPosition);
                    camera->LookAt(move->mLookAt, glm::vec3(0.0f, 1.0f, 0.0f));
                    move->mToRotation = camera->GetWorldRotationQuat();
                    camera->SetWorldPosition(move->mFromPosition);
                    camera->SetWorldRotation(move->mFromRotation);
                }
            }

            move->mTime += deltaTime;
            float t = move->mSeconds > 0.0f ? std::min(1.0f, move->mTime / move->mSeconds) : 1.0f;
            const float eased = t * t * (3.0f - 2.0f * t);

            camera->SetWorldPosition(glm::mix(move->mFromPosition, move->mPosition, eased));
            camera->SetWorldRotation(glm::slerp(move->mFromRotation, move->mToRotation, eased));
            return t >= 1.0f;
        }));
        return true;
    }

    // One written step can become several queued actions.
    bool ParseStep(const Json& step, std::vector<UiAction>& out, std::string& error)
    {
        if (!step.IsObject())
        {
            error = "A step is an object";
            return false;
        }
        const std::string type = GetString(step, "type");
        if (type.empty())
        {
            error = "A step needs a type";
            return false;
        }

        UiAction action;
        action.mTimeout = GetFloat(step, "timeout", 3.0f);

        if (type == "menu")
        {
            std::vector<std::string> path;
            if (Has(step, "path") && step["path"].IsArray())
            {
                for (const Json& part : step["path"].GetArray())
                {
                    if (part.IsString())
                    {
                        path.push_back(part.GetString());
                    }
                }
            }
            else
            {
                // "View/Panels/Timeline". A label with a slash in it needs the array form.
                std::stringstream stream(GetString(step, "path"));
                std::string part;
                while (std::getline(stream, part, '/'))
                {
                    if (!part.empty())
                    {
                        path.push_back(part);
                    }
                }
            }
            if (path.empty())
            {
                error = "menu needs a path";
                return false;
            }
            UiAutomation::BuildMenuActions(path, action.mTimeout, out);
            return true;
        }

        if (type == "select") return ParseSelect(step, out, error);
        if (type == "openScene") return ParseOpenScene(step, out, error);
        if (type == "play") return ParsePlay(step, out, error);
        if (type == "camera") return ParseCamera(step, out, error);

        if (type == "move" || type == "click" || type == "doubleClick" || type == "rightClick" || type == "waitFor")
        {
            if (!ParseTargetField(step, "target", type, action.mTarget, error))
            {
                return false;
            }
            if (type == "move")
            {
                action.mType = UiActionType::Move;
            }
            else if (type == "waitFor")
            {
                action.mType = UiActionType::WaitFor;
            }
            else
            {
                action.mType = UiActionType::Click;
                action.mButton = (type == "rightClick") ? 1 : ParseButton(step);
                action.mClicks = (type == "doubleClick") ? 2 : GetInt(step, "count", 1);
            }
        }
        else if (type == "drag")
        {
            if (!ParseTargetField(step, "from", type, action.mTarget, error) ||
                !ParseTargetField(step, "to", type, action.mTargetTo, error))
            {
                return false;
            }
            action.mType = UiActionType::Drag;
            action.mButton = ParseButton(step);
        }
        else if (type == "scroll")
        {
            if (!Has(step, "delta"))
            {
                error = "scroll needs a delta";
                return false;
            }
            if (Has(step, "target") && !ParseTarget(step["target"], action.mTarget, error))
            {
                return false;
            }
            action.mType = UiActionType::Scroll;
            action.mScroll = GetFloat(step, "delta", 0.0f);
        }
        else if (type == "type")
        {
            if (!Has(step, "text"))
            {
                error = "type needs text";
                return false;
            }
            action.mType = UiActionType::Type;
            action.mText = GetString(step, "text");
        }
        else if (type == "key")
        {
            if (!Has(step, "key"))
            {
                error = "key needs a key";
                return false;
            }
            action.mType = UiActionType::Key;
            action.mKey = ResolveKey(step["key"]);
            if (action.mKey < 0)
            {
                error = "Unknown key. GET /api/input/keys lists them";
                return false;
            }
            action.mCtrl = GetBool(step, "ctrl", false);
            action.mShift = GetBool(step, "shift", false);
            action.mAlt = GetBool(step, "alt", false);
            action.mSeconds = GetFloat(step, "seconds", 0.0f);
        }
        else if (type == "wait")
        {
            action.mType = UiActionType::Wait;
            action.mSeconds = GetFloat(step, "seconds", 0.5f);
        }
        else if (type == "caption")
        {
            action.mType = UiActionType::Caption;
            action.mText = GetString(step, "text");
            action.mSeconds = GetFloat(step, "seconds", 0.0f);
            action.mBlocking = GetBool(step, "wait", false) && action.mSeconds > 0.0f;
        }
        else if (type == "highlight")
        {
            if (!ParseTargetField(step, "target", type, action.mTarget, error))
            {
                return false;
            }
            action.mType = UiActionType::Highlight;
            action.mSeconds = GetFloat(step, "seconds", 1.5f);
            action.mBlocking = GetBool(step, "wait", false);
        }
        else if (type == "chapter")
        {
            action.mType = UiActionType::Chapter;
            action.mText = GetString(step, "title");
            if (action.mText.empty())
            {
                error = "chapter needs a title";
                return false;
            }
        }
        else
        {
            error = "Unknown step type: " + type;
            return false;
        }

        out.push_back(action);
        return true;
    }
}

bool ParseTutorialScript(const std::string& json, TutorialScript& out, std::string& outError)
{
    rapidjson::Document doc;
    doc.Parse(json.c_str());
    if (doc.HasParseError() || !doc.IsObject())
    {
        outError = "The script isn't valid JSON";
        return false;
    }

    const char* listKey = doc.HasMember("steps") ? "steps" : "actions";
    if (!doc.HasMember(listKey) || !doc[listKey].IsArray())
    {
        outError = "Missing 'steps'";
        return false;
    }

    out.mName = GetString(doc, "name");
    out.mRecord = GetBool(doc, "record", false);
    out.mOutput = GetString(doc, "output");
    out.mHold = GetFloat(doc, "hold", -1.0f);
    out.mWait = (double)GetFloat(doc, "wait", 15.0f);

    // All or nothing: half a sequence is worse than none.
    uint32_t index = 0;
    for (const Json& step : doc[listKey].GetArray())
    {
        ++index;
        std::string error;
        if (!ParseStep(step, out.mActions, error))
        {
            outError = "Step " + std::to_string(index) + ": " + error;
            return false;
        }
    }
    out.mStepCount = index;
    return true;
}

#endif
