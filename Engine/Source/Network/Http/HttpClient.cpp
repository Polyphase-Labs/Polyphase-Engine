#include "Network/Http/HttpClient.h"
#include "Engine.h"

namespace Http
{
    std::string ResolveDownloadPath(const std::string& path)
    {
        const bool absolute = !path.empty() &&
            (path[0] == '/' || path[0] == '\\' || path.find(':') != std::string::npos);
        if (absolute)
            return path;
        return GetEngineState()->mProjectDirectory + "Saves/" + path;
    }

    HttpHandle Download(const std::string& url, const std::string& path, HttpResponseCallback cb)
    {
        HttpRequest request(HttpVerb::Get, url);
        request.SaveTo(ResolveDownloadPath(path));
        return Send(std::move(request), std::move(cb));
    }
}

// Addon platforms (m68k, etc.) have no usable threading primitives in
// libstdc++ — the desktop HTTP client uses std::thread / std::mutex /
// std::condition_variable for a worker-queue model. Stub the whole TU at
// the bottom of this file for those targets. NET_* and HttpBackend_Stub
// already return failure cleanly; the Http::* stubs below just need to
// be no-ops so engine code that calls Http::Tick etc. doesn't link-fail.
//
// PLATFORM_WEB is a third case: also single-threaded, but the browser has a
// perfectly good async HTTP facility. It supplies the entire Http:: namespace
// itself from the WebGL2 addon (Runtime/Web/Http_Web.cpp), built on fetch()
// with a main-thread completion queue drained in Http::Tick — so this TU
// compiles to nothing there. Same arrangement as NET_*, which Network_Web.cpp
// provides for the addon build.
#if !defined(POLYPHASE_PLATFORM_ADDON)

#include "Network/Http/Backends/HttpBackend.h"
#include "Log.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#if PLATFORM_DOLPHIN
#include <ogc/lwp.h>
#endif

namespace
{
    struct PendingRequest
    {
        uint64_t                              id = 0;
        HttpRequest                           request;
        HttpResponseCallback                  callback;
        std::shared_ptr<std::atomic<bool>>    cancelFlag;
        std::shared_ptr<HttpProgress>         progress;
        bool                                  duringPlay = false;
    };

    struct CompletedRequest
    {
        uint64_t                              id = 0;
        HttpResponseCallback                  callback;
        HttpResponse                          response;
        bool                                  duringPlay = false;
        bool                                  dropped = false;   // cancelled by CancelAll: never call back
    };

    // A request a worker is running right now. Guarded by ClientState::queueMutex.
    struct ActiveRequest
    {
        std::shared_ptr<std::atomic<bool>>    cancelFlag;
        bool                                  duringPlay = false;
        bool                                  dropped = false;   // CancelAll hit it while it ran
    };

    struct ClientState
    {
        std::unique_ptr<HttpBackend>      backend;

        std::mutex                        queueMutex;
        std::condition_variable           queueCv;
        std::deque<PendingRequest>        queue;
        std::vector<std::shared_ptr<ActiveRequest>> active;    // one per busy worker

        std::mutex                        completedMutex;
        std::deque<CompletedRequest>      completed;

#if PLATFORM_DOLPHIN
        std::vector<lwp_t>                workers;
#else
        std::vector<std::thread>          workers;
#endif
        std::atomic<bool>                 running{ false };
        // 32-bit ID counter — devkitPPC (PowerPC 32) has no native 8-byte
        // atomics and doesn't ship libatomic, so std::atomic<uint64_t>::fetch_add
        // would fail to link. 4 billion request IDs per session is more than
        // enough; on the rare wraparound the counter just rolls over.
        std::atomic<uint32_t>             nextId{ 1 };
    };

    ClientState* sState = nullptr;

    void WorkerLoop()
    {
        while (sState != nullptr && sState->running.load(std::memory_order_acquire))
        {
            PendingRequest pending;
            std::shared_ptr<ActiveRequest> slot;
            bool gotOne = false;
            {
                std::unique_lock<std::mutex> lock(sState->queueMutex);
                sState->queueCv.wait(lock, [] {
                    return !sState->running.load(std::memory_order_acquire)
                        || !sState->queue.empty();
                });

                if (!sState->running.load(std::memory_order_acquire))
                {
                    break;
                }

                if (!sState->queue.empty())
                {
                    pending = std::move(sState->queue.front());
                    sState->queue.pop_front();
                    slot = std::make_shared<ActiveRequest>();
                    slot->cancelFlag = pending.cancelFlag;
                    slot->duringPlay = pending.duringPlay;
                    sState->active.push_back(slot);
                    gotOne = true;
                }
            }

            if (!gotOne)
            {
                continue;
            }

            HttpResponse response;

            if (pending.cancelFlag != nullptr
                && pending.cancelFlag->load(std::memory_order_acquire))
            {
                response.SetError(HttpError::Cancelled, "Cancelled before send");
            }
            else if (sState->backend == nullptr || !sState->backend->IsAvailable())
            {
                response.SetError(HttpError::Unavailable,
                    sState->backend != nullptr ? sState->backend->GetMissingDependencyMessage()
                                               : "HTTP backend not initialized");
            }
            else
            {
                const std::string& savePath = pending.request.GetSavePath();
                response.SetProgress(pending.progress);
                if (!savePath.empty() && !response.BeginBodyFile(savePath))
                {
                    response.SetError(HttpError::Unknown, "Could not open the download file for writing: " + savePath);
                }
                else
                {
                    std::atomic<bool>& flag = *pending.cancelFlag;
                    sState->backend->PerformRequest(pending.request, flag, response);
                    if (!savePath.empty() && !response.EndBodyFile(response.IsSuccess()) && response.IsSuccess())
                    {
                        response.SetError(HttpError::Unknown, "Could not write the download file: " + savePath);
                    }
                }
                response.SetProgress(nullptr);
            }

            // Leave the running slot before queueing the result, so CancelAll
            // sees the request in exactly one place.
            bool dropped = false;
            {
                std::lock_guard<std::mutex> lock(sState->queueMutex);
                dropped = slot->dropped;
                for (size_t i = 0; i < sState->active.size(); ++i)
                {
                    if (sState->active[i] == slot)
                    {
                        sState->active.erase(sState->active.begin() + i);
                        break;
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lock(sState->completedMutex);
                CompletedRequest done;
                done.id         = pending.id;
                done.callback   = std::move(pending.callback);
                done.response   = std::move(response);
                done.duringPlay = pending.duringPlay;
                done.dropped    = dropped;
                sState->completed.emplace_back(std::move(done));
            }
        }
    }
}

#if PLATFORM_DOLPHIN
namespace
{
    // A std::thread on libogc gets the 8 KB default stack. The worker's receive
    // buffer, the socket stack below it, TLS on top of that and whatever interrupt
    // handler happens to run on this thread (the sound mixer does) do not fit:
    // the overflow corrupted the heap and took the console down once audio was
    // playing. Create the worker directly so it can have a real stack.
    constexpr uint32_t kWorkerStackSize = 128 * 1024;

    void* WorkerEntry(void*)
    {
        WorkerLoop();
        return nullptr;
    }
}
#endif

namespace Http
{
    void Initialize()
    {
        if (sState != nullptr)
        {
            return;
        }

        sState = new ClientState();
        sState->backend = CreatePlatformHttpBackend();

        if (sState->backend != nullptr)
        {
            const bool ok = sState->backend->Initialize();
            if (!ok)
            {
                LogWarning("HTTP backend Initialize() returned false: %s",
                    sState->backend->GetMissingDependencyMessage());
            }
        }

        // Several workers only where the backend says it can take it; everywhere
        // else requests still run one at a time, in the order they were sent.
        int32_t workerCount = sState->backend != nullptr ? sState->backend->GetMaxConcurrentRequests() : 1;
        if (workerCount < 1) workerCount = 1;
        if (workerCount > 8) workerCount = 8;

        sState->running.store(true, std::memory_order_release);
        for (int32_t i = 0; i < workerCount; ++i)
        {
#if PLATFORM_DOLPHIN
            lwp_t handle = LWP_THREAD_NULL;
            if (LWP_CreateThread(&handle, WorkerEntry, nullptr, nullptr, kWorkerStackSize, 64) == 0)
            {
                sState->workers.push_back(handle);
            }
            else
            {
                LogError("Http: could not create a worker thread");
            }
#else
            sState->workers.emplace_back(WorkerLoop);
#endif
        }
    }

    void Shutdown()
    {
        if (sState == nullptr)
        {
            return;
        }

        sState->running.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(sState->queueMutex);
            for (auto& p : sState->queue)
            {
                if (p.cancelFlag != nullptr)
                {
                    p.cancelFlag->store(true, std::memory_order_release);
                }
            }
            for (auto& running : sState->active)
            {
                if (running->cancelFlag != nullptr)
                {
                    running->cancelFlag->store(true, std::memory_order_release);
                }
            }
        }
        sState->queueCv.notify_all();

#if PLATFORM_DOLPHIN
        for (lwp_t worker : sState->workers)
        {
            LWP_JoinThread(worker, nullptr);
        }
#else
        for (std::thread& worker : sState->workers)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
#endif

        // Drain the completion queue once so callbacks waiting on results can
        // observe a Cancelled response. Callers that registered after Shutdown
        // simply leak their callback (logged below).
        Tick();

        size_t leaked = 0;
        {
            std::lock_guard<std::mutex> lock(sState->completedMutex);
            leaked = sState->completed.size();
            sState->completed.clear();
        }
        if (leaked != 0)
        {
            LogWarning("Http::Shutdown discarded %zu pending completions", leaked);
        }

        if (sState->backend != nullptr)
        {
            sState->backend->Shutdown();
        }

        delete sState;
        sState = nullptr;
    }

    void Tick()
    {
        if (sState == nullptr)
        {
            return;
        }

        std::deque<CompletedRequest> drained;
        {
            std::lock_guard<std::mutex> lock(sState->completedMutex);
            drained.swap(sState->completed);
        }

        // A dropped request still ends here so its callback is destroyed on the
        // main thread (a Lua callback releases its registry ref).
        for (auto& done : drained)
        {
            if (done.callback && !done.dropped)
            {
                done.callback(done.response);
            }
        }
    }

    void CancelAll(bool playSessionOnly)
    {
        if (sState == nullptr)
        {
            return;
        }

        std::deque<PendingRequest> removed;
        {
            std::lock_guard<std::mutex> lock(sState->queueMutex);
            for (auto it = sState->queue.begin(); it != sState->queue.end();)
            {
                if (!playSessionOnly || it->duringPlay)
                {
                    if (it->cancelFlag != nullptr)
                    {
                        it->cancelFlag->store(true, std::memory_order_release);
                    }
                    removed.emplace_back(std::move(*it));
                    it = sState->queue.erase(it);
                }
                else
                {
                    ++it;
                }
            }

            for (auto& running : sState->active)
            {
                if (!playSessionOnly || running->duringPlay)
                {
                    if (running->cancelFlag != nullptr)
                    {
                        running->cancelFlag->store(true, std::memory_order_release);
                    }
                    running->dropped = true;
                }
            }
        }

        std::deque<CompletedRequest> finished;
        {
            std::lock_guard<std::mutex> lock(sState->completedMutex);
            for (auto it = sState->completed.begin(); it != sState->completed.end();)
            {
                if (!playSessionOnly || it->duringPlay)
                {
                    finished.emplace_back(std::move(*it));
                    it = sState->completed.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        if (!removed.empty() || !finished.empty())
        {
            LogDebug("Http: cancelled %d queued and %d finished request(s)", (int)removed.size(), (int)finished.size());
        }
        // removed and finished go out of scope here, on the main thread, taking
        // their callbacks with them.
    }

    bool IsAvailable()
    {
        return sState != nullptr
            && sState->backend != nullptr
            && sState->backend->IsAvailable();
    }

    const char* GetMissingDependencyMessage()
    {
        if (sState == nullptr || sState->backend == nullptr) return "Not initialized";
        return sState->backend->GetMissingDependencyMessage();
    }

    HttpHandle Send(HttpRequest req, HttpResponseCallback cb)
    {
        if (sState == nullptr)
        {
            // Return an immediately-completing error response on the next Tick.
            HttpResponse r;
            r.SetError(HttpError::NotInitialized, "Http::Initialize() was not called");
            HttpResponse copy = r;
            std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(false);
            // No queue exists; just call back synchronously.
            if (cb) cb(copy);
            return HttpHandle(0, flag);
        }

        std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(false);
        const uint64_t id = sState->nextId.fetch_add(1, std::memory_order_relaxed);

        PendingRequest p;
        p.id         = id;
        p.request    = std::move(req);
        p.callback   = std::move(cb);
        p.cancelFlag = flag;
        p.progress   = std::make_shared<HttpProgress>();
#if EDITOR
        p.duringPlay = IsPlayingInEditor();
#endif
        std::shared_ptr<HttpProgress> progress = p.progress;

        {
            std::lock_guard<std::mutex> lock(sState->queueMutex);
            sState->queue.emplace_back(std::move(p));
        }
        sState->queueCv.notify_one();

        return HttpHandle(id, flag, progress);
    }

    HttpHandle Get(const std::string& url, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Get, url), std::move(cb));
    }

    HttpHandle Post(const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Post, url).Body(std::move(body)), std::move(cb));
    }

    HttpHandle Put(const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Put, url).Body(std::move(body)), std::move(cb));
    }

    HttpHandle Patch(const std::string& url, std::vector<uint8_t> body, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Patch, url).Body(std::move(body)), std::move(cb));
    }

    HttpHandle Delete(const std::string& url, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Delete, url), std::move(cb));
    }

    HttpHandle PostString(const std::string& url, const std::string& body, HttpResponseCallback cb)
    {
        return Send(HttpRequest(HttpVerb::Post, url).Body(body), std::move(cb));
    }

    HttpResponse SendSync(HttpRequest req)
    {
        HttpResponse response;
        if (sState == nullptr || sState->backend == nullptr || !sState->backend->IsAvailable())
        {
            response.SetError(HttpError::Unavailable,
                sState != nullptr && sState->backend != nullptr
                    ? sState->backend->GetMissingDependencyMessage()
                    : "HTTP not initialized");
            return response;
        }

        std::atomic<bool> cancel{ false };
        sState->backend->PerformRequest(req, cancel, response);
        return response;
    }
}

#elif (defined(PLATFORM_WEB) && PLATFORM_WEB) || defined(POLYPHASE_HTTP_ADDON_PROVIDED)

// ---------------------------------------------------------------------------
// Nothing here. The WebGL2 addon's Runtime/Web/Http_Web.cpp defines every
// Http::* symbol against the browser's fetch() API. Other build-target addons
// that have threads and a real HttpBackend (the PSP's Runtime/PSP/Http_PSP.cpp
// on sceKernel threads + sceNetInet) define POLYPHASE_HTTP_ADDON_PROVIDED and
// supply the namespace the same way, so the stubs below stay out of the link.
// ---------------------------------------------------------------------------

#else  // POLYPHASE_PLATFORM_ADDON

// ---------------------------------------------------------------------------
// Addon-platform stubs. Every Http::* function is a no-op / failure return.
// No worker thread, no mutex queue — just enough to satisfy the linker for
// engine code that unconditionally calls Http::Initialize / Tick / Shutdown.
// ---------------------------------------------------------------------------

namespace Http
{
    void  Initialize() {}
    void  Shutdown()   {}
    void  Tick()       {}
    void  CancelAll(bool) {}

    bool  IsAvailable() { return false; }
    const char* GetMissingDependencyMessage()
    {
        return "HTTP not supported on this platform.";
    }

    HttpHandle Send(HttpRequest, HttpResponseCallback)                            { return HttpHandle{}; }
    HttpHandle Get(const std::string&, HttpResponseCallback)                      { return HttpHandle{}; }
    HttpHandle Post(const std::string&, std::vector<uint8_t>, HttpResponseCallback)   { return HttpHandle{}; }
    HttpHandle Put(const std::string&, std::vector<uint8_t>, HttpResponseCallback)    { return HttpHandle{}; }
    HttpHandle Patch(const std::string&, std::vector<uint8_t>, HttpResponseCallback)  { return HttpHandle{}; }
    HttpHandle Delete(const std::string&, HttpResponseCallback)                   { return HttpHandle{}; }
    HttpHandle PostString(const std::string&, const std::string&, HttpResponseCallback) { return HttpHandle{}; }

    HttpResponse SendSync(HttpRequest)
    {
        return HttpResponse{};
    }
}

#endif  // POLYPHASE_PLATFORM_ADDON
