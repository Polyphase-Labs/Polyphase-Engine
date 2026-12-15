// Included by ControllerServerRoutes.cpp after ControllerServerGameRoutes.inl,
// whose helpers it shares.
//
// Driving the editor's own UI: what is on screen by label, and clicks, drags,
// typing and key presses played through a synthetic cursor. /api/input feeds
// the game; this feeds the editor. See TutorialRecorder/UiAutomation.h.

#include "TutorialRecorder/UiAutomation.h"
#include "TutorialRecorder/VideoRecorder.h"
#include "TutorialRecorder/TutorialPlayer.h"
#include "TutorialRecorder/TutorialScript.h"

#include "imgui.h"
#include "imgui_internal.h"

static crow::json::wvalue UiItemJson(const UiItem& item, bool covered)
{
    char id[16];
    snprintf(id, sizeof(id), "%08X", item.mId);

    crow::json::wvalue j;
    j["id"] = id;
    j["label"] = item.mLabel;
    j["window"] = item.mWindow;

    crow::json::wvalue::list rect;
    rect.push_back(static_cast<int>(item.mMinX));
    rect.push_back(static_cast<int>(item.mMinY));
    rect.push_back(static_cast<int>(item.mMaxX - item.mMinX));
    rect.push_back(static_cast<int>(item.mMaxY - item.mMinY));
    j["rect"] = std::move(rect);

    if (item.mIsWindow) j["isWindow"] = true;
    if (!item.mVisible) j["clipped"] = true;
    if (covered) j["covered"] = true;
    if (item.mStatusFlags & ImGuiItemStatusFlags_Checkable) j["checked"] = (item.mStatusFlags & ImGuiItemStatusFlags_Checked) != 0;
    if (item.mStatusFlags & ImGuiItemStatusFlags_Openable) j["open"] = (item.mStatusFlags & ImGuiItemStatusFlags_Opened) != 0;
    if (item.mDisabled) j["disabled"] = true;
    return j;
}

static std::string UiStatusJson()
{
    UiAutomation* ui = UiAutomation::Get();
    float x = 0.0f;
    float y = 0.0f;
    ui->GetCursor(x, y);

    crow::json::wvalue j;
    j["busy"] = ui->IsBusy();
    j["queued"] = ui->GetQueuedCount();
    j["completed"] = ui->GetCompletedCount();
    j["ownsInput"] = ui->OwnsInput();
    if (!ui->GetLastError().empty())
    {
        j["error"] = ui->GetLastError();
    }
    crow::json::wvalue::list cursor;
    cursor.push_back(static_cast<int>(x));
    cursor.push_back(static_cast<int>(y));
    j["cursor"] = std::move(cursor);

    // What ImGui itself thinks is going on, for working out why a click that
    // reached its target did nothing.
    if (ImGuiContext* g = ImGui::GetCurrentContext())
    {
        crow::json::wvalue imgui;
        imgui["hoveredWindow"] = g->HoveredWindow != nullptr ? g->HoveredWindow->Name : "";
        imgui["focusedWindow"] = g->NavWindow != nullptr ? g->NavWindow->Name : "";
        imgui["activeWindow"] = g->ActiveIdWindow != nullptr ? g->ActiveIdWindow->Name : "";
        imgui["movingWindow"] = g->MovingWindow != nullptr ? g->MovingWindow->Name : "";
        imgui["activeId"] = static_cast<uint32_t>(g->ActiveId);
        imgui["hoveredId"] = static_cast<uint32_t>(g->HoveredId);
        imgui["mouseDown"] = g->IO.MouseDown[0];
        imgui["openPopups"] = g->OpenPopupStack.Size;
        imgui["wantTextInput"] = g->IO.WantTextInput;
        imgui["dragDropActive"] = g->DragDropActive;
        crow::json::wvalue::list mouse;
        mouse.push_back(static_cast<int>(g->IO.MousePos.x));
        mouse.push_back(static_cast<int>(g->IO.MousePos.y));
        imgui["mousePos"] = std::move(mouse);
        j["imgui"] = std::move(imgui);
    }
    return j.dump();
}

static void RegisterUiRoutes(ControllerApp& app, ControllerServer* server)
{
    // --- What is on screen -------------------------------------------------
    // ?label= and ?window= narrow it. ?all=1 adds windows, and items that are
    // clipped or covered. The registry only fills while someone is asking, so
    // the first request waits a frame or two for it.
    CROW_ROUTE(app, "/api/ui/items").methods("GET"_method)
    ([server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);

        const char* labelParam = req.url_params.get("label");
        const char* windowParam = req.url_params.get("window");
        const char* allParam = req.url_params.get("all");
        const std::string labelFilter = labelParam ? labelParam : "";
        const std::string windowFilter = windowParam ? windowParam : "";
        const bool all = allParam != nullptr && strcmp(allParam, "0") != 0 && strcmp(allParam, "false") != 0;

        auto lower = [](std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            return text;
        };
        const std::string labelLower = lower(labelFilter);
        const std::string windowLower = lower(windowFilter);

        for (int attempt = 0; attempt < 60; ++attempt)
        {
            auto future = server->QueueCommand([=]() -> std::string
            {
                UiAutomation* ui = UiAutomation::Get();
                ui->RequestCapture();
                if (!ui->IsRegistryReady())
                {
                    return std::string();
                }

                const size_t kMaxItems = 1500;
                crow::json::wvalue::list items;
                bool truncated = false;
                for (const UiItem& item : ui->GetItems())
                {
                    if (!item.mHasInfo || !item.mHasRect || item.mLabel.empty())
                        continue;
                    if (item.mIsWindow && !all)
                        continue;
                    if (!labelLower.empty() && lower(item.mLabel).find(labelLower) == std::string::npos)
                        continue;
                    if (!windowLower.empty() && lower(item.mWindow).find(windowLower) == std::string::npos)
                        continue;

                    const bool covered = item.mVisible && !item.mIsWindow && ui->IsItemCovered(item);
                    if (!all && (!item.mVisible || covered))
                        continue;

                    if (items.size() >= kMaxItems)
                    {
                        truncated = true;
                        break;
                    }
                    items.push_back(UiItemJson(item, covered));
                }

                crow::json::wvalue j;
                j["items"] = std::move(items);
                if (truncated)
                {
                    j["truncated"] = true;
                }
                return j.dump();
            });

            std::string result = WaitForCommand(future);
            if (!result.empty())
            {
                return crow::response(200, "application/json", result);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return crow::response(200, "application/json", ErrorJson("The editor window isn't drawing, so there is nothing to list").dump());
    });

    // --- Act on it ---------------------------------------------------------
    // { "actions": [ {"type":"click","target":"Play"}, ... ], "wait": 15, "hold": 2 }
    // The actions are the steps of a tutorial script; TutorialScript.h lists
    // them. wait is how long the request stays open for them to finish, 0 to
    // return at once. hold is how long the real mouse stays shut out afterwards.
    CROW_ROUTE(app, "/api/ui/actions").methods("POST"_method)
    ([server](const crow::request& req)
    {
        RETURN_IF_SHUTTING_DOWN(server);

        const std::string body = req.body;
        double waitSeconds = 15.0;
        {
            auto parsed = crow::json::load(body);
            if (parsed && parsed.has("wait"))
            {
                waitSeconds = parsed["wait"].d();
            }
        }

        auto queued = server->QueueCommand([body]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }
            if (TutorialPlayer::Get()->IsRunning())
            {
                return ErrorJson("A tutorial script is running. POST /api/tutorial/stop to end it").dump();
            }

            TutorialScript script;
            std::string error;
            if (!ParseTutorialScript(body, script, error))
            {
                return ErrorJson(error).dump();
            }

            UiAutomation* ui = UiAutomation::Get();
            if (script.mHold >= 0.0f)
            {
                ui->SetHoldSeconds(script.mHold);
            }
            ui->ClearLastError();
            ui->RequestCapture();
            for (const UiAction& action : script.mActions)
            {
                ui->Enqueue(action);
            }
            return std::string();
        });

        const std::string refusal = WaitForCommand(queued);
        if (!refusal.empty())
        {
            return crow::response(200, "application/json", refusal);
        }
        if (waitSeconds <= 0.0)
        {
            return crow::response(200, "application/json", SuccessJson());
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int64_t>(waitSeconds * 1000.0));
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (server->IsShuttingDown())
            {
                break;
            }
            auto future = server->QueueCommand([]() -> std::string
            {
                return UiAutomation::Get()->IsBusy() ? std::string() : UiStatusJson();
            });
            const std::string result = WaitForCommand(future);
            if (!result.empty())
            {
                return crow::response(200, "application/json", result);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        return crow::response(200, "application/json",
            ErrorJson("Still running when the wait ran out. GET /api/ui/status to follow it, POST /api/ui/release to stop it").dump());
    });

    // What ImGui made of the scripted input, a line per frame, newest last.
    CROW_ROUTE(app, "/api/ui/trace").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            crow::json::wvalue::list lines;
            for (const std::string& line : UiAutomation::Get()->GetTrace())
            {
                lines.push_back(line);
            }
            crow::json::wvalue j;
            j["frames"] = std::move(lines);
            return j.dump();
        });
    });

    CROW_ROUTE(app, "/api/ui/status").methods("GET"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            return UiStatusJson();
        });
    });

    // --- Recording the editor window ----------------------------------------
    // start: { "path": "C:/out/clip.mp4" }, or no path for a dated file in the
    // output folder. Format, frame rate and ffmpeg come from Preferences >
    // External > Recording. stop returns at once; the file is finished when
    // status stops saying finishing.
    auto recordStatus = []() -> std::string
    {
        const RecordingStatus status = VideoRecorder::Get()->GetStatus();
        crow::json::wvalue j;
        j["recording"] = status.mRecording;
        j["finishing"] = status.mFinishing;
        j["path"] = status.mPath;
        j["usingFfmpeg"] = status.mUsingFfmpeg;
        j["width"] = status.mWidth;
        j["height"] = status.mHeight;
        j["frameRate"] = status.mFrameRate;
        j["frames"] = status.mFrames;
        j["dropped"] = status.mDropped;
        j["seconds"] = status.mSeconds;
        if (!status.mError.empty())
        {
            j["error"] = status.mError;
        }
        return j.dump();
    };

    CROW_ROUTE(app, "/api/record/start").methods("POST"_method)
    ([server, recordStatus](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body, recordStatus]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }
            std::string path;
            auto parsed = crow::json::load(body);
            if (parsed && parsed.has("path"))
            {
                path = parsed["path"].s();
            }
            std::string error;
            if (!VideoRecorder::Get()->Start(path, error))
            {
                return ErrorJson(error).dump();
            }
            return recordStatus();
        });
    });

    CROW_ROUTE(app, "/api/record/stop").methods("POST"_method)
    ([server, recordStatus](const crow::request&)
    {
        return RunOnMainThread(server, [recordStatus]() -> std::string
        {
            VideoRecorder::Get()->Stop();
            return recordStatus();
        });
    });

    CROW_ROUTE(app, "/api/record/status").methods("GET"_method)
    ([server, recordStatus](const crow::request&)
    {
        return RunOnMainThread(server, [recordStatus]() -> std::string
        {
            return recordStatus();
        });
    });

    // --- Tutorial scripts ----------------------------------------------------
    // run: a script as the body (TutorialScript.h), or { "file": "C:/t.json" }.
    // With "record": true it is rendered to a video at a fixed step, with a
    // .srt of its captions and a .chapters.txt beside it. It returns once the
    // script has started; status says how far it has got.
    auto tutorialStatus = []() -> std::string
    {
        const TutorialStatus status = TutorialPlayer::Get()->GetStatus();
        crow::json::wvalue j;
        j["running"] = status.mRunning;
        j["recording"] = status.mRecording;
        j["name"] = status.mName;
        j["done"] = status.mActionsDone;
        j["total"] = status.mActionsTotal;
        j["seconds"] = status.mSeconds;
        if (!status.mError.empty()) j["error"] = status.mError;
        if (!status.mVideo.empty()) j["video"] = status.mVideo;
        if (!status.mCaptions.empty()) j["captions"] = status.mCaptions;
        if (!status.mChapters.empty()) j["chapters"] = status.mChapters;
        if (!status.mRunning && !status.mVideo.empty())
        {
            // The script is over but ffmpeg may still be closing the file.
            j["finishing"] = VideoRecorder::Get()->IsFinishing();
        }
        return j.dump();
    };

    CROW_ROUTE(app, "/api/tutorial/run").methods("POST"_method)
    ([server, tutorialStatus](const crow::request& req)
    {
        std::string body = req.body;
        return RunOnMainThread(server, [body, tutorialStatus]() -> std::string
        {
            if (!IsLocalOnlyRouteAllowed())
            {
                return ErrorJson(kLocalOnlyError).dump();
            }

            std::string error;
            bool started = false;
            auto parsed = crow::json::load(body);
            if (parsed && parsed.has("file"))
            {
                started = TutorialPlayer::Get()->StartFile(parsed["file"].s(), error);
            }
            else
            {
                TutorialScript script;
                started = ParseTutorialScript(body, script, error) && TutorialPlayer::Get()->Start(script, error);
            }
            if (!started)
            {
                return ErrorJson(error).dump();
            }
            return tutorialStatus();
        });
    });

    CROW_ROUTE(app, "/api/tutorial/stop").methods("POST"_method)
    ([server, tutorialStatus](const crow::request&)
    {
        return RunOnMainThread(server, [tutorialStatus]() -> std::string
        {
            TutorialPlayer::Get()->Stop();
            return tutorialStatus();
        });
    });

    CROW_ROUTE(app, "/api/tutorial/status").methods("GET"_method)
    ([server, tutorialStatus](const crow::request&)
    {
        return RunOnMainThread(server, [tutorialStatus]() -> std::string
        {
            return tutorialStatus();
        });
    });

    // Stops anything queued, hands the mouse and keyboard back and hides the cursor.
    CROW_ROUTE(app, "/api/ui/release").methods("POST"_method)
    ([server](const crow::request&)
    {
        return RunOnMainThread(server, []() -> std::string
        {
            UiAutomation::Get()->Release();
            return SuccessJson();
        });
    });
}
