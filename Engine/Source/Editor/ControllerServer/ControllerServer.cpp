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

#include "ControllerServer.h"
#include "ControllerServerTypes.h"
#include "ControllerServerRoutes.h"

#include "Log.h"
#include "EditorUIHookManager.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#include "crow.h"

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include "ControllerServerApp.h"
#include "Engine.h"
#include "Preferences/Network/NetworkModule.h"

// PIMPL implementation — owns the Crow app instance
struct ControllerServerImpl
{
    std::unique_ptr<ControllerApp> mApp;
};

ControllerServer* ControllerServer::sInstance = nullptr;

ControllerServer::ControllerServer()
    : mImpl(std::make_unique<ControllerServerImpl>())
{
}

ControllerServer::~ControllerServer()
{
    Stop();
}

void ControllerServer::Create()
{
    Destroy();
    sInstance = new ControllerServer();
}

void ControllerServer::Destroy()
{
    if (sInstance != nullptr)
    {
        delete sInstance;
        sInstance = nullptr;
    }
}

ControllerServer* ControllerServer::Get()
{
    return sInstance;
}

// Crow's workers can't read these safely, so the main thread publishes them.
static void UpdateGuardState()
{
    ControllerRequestGuard::sProjectOpen.store(!GetEngineState()->mProjectPath.empty());
    // Opening a project reloads the engine config, so -mcp has to be remembered from launch.
    static bool sLaunchedWithMcp = false;
    sLaunchedWithMcp = sLaunchedWithMcp || GetEngineConfig()->mMcpServer;
    NetworkModule* network = NetworkModule::Get();
    ControllerRequestGuard::sMcpEnabled.store(sLaunchedWithMcp || (network != nullptr && network->GetMcpEnabled()));
}

void ControllerServer::Start(int port)
{
    if (mRunning.load())
    {
        return;
    }

    mPort = port;
    mImpl->mApp = std::make_unique<ControllerApp>();

    // Don't let Crow register signal handlers (would interfere with editor)
    mImpl->mApp->signal_clear();
    mImpl->mApp->port(static_cast<uint16_t>(mPort));

    const std::string& configuredBind = GetEngineConfig()->mControllerBind;
    const std::string bindAddress = configuredBind.empty() ? "127.0.0.1" : configuredBind;
    mLoopbackOnly = (bindAddress == "127.0.0.1");
    mImpl->mApp->bindaddr(bindAddress);
    mImpl->mApp->get_middleware<ControllerRequestGuard>().mLoopbackOnly = mLoopbackOnly;
    mImpl->mApp->loglevel(crow::LogLevel::Warning);

    // Register all REST endpoints
    RegisterRoutes(mImpl->mApp.get(), this);

    mRunning.store(true);
    UpdateGuardState();
    mServerFuture = mImpl->mApp->run_async();
    SetPostInputUpdateCallback(&ControllerInputTick);

    LogDebug("Controller Server started on port %d", mPort);

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr)
    {
        hookMgr->FireOnControllerServerStateChanged(0); // Started
    }
}

void ControllerServer::Stop()
{
    if (!mRunning.load())
    {
        return;
    }

    SetPostInputUpdateCallback(nullptr);

    // Reject new requests so Crow workers never park on a future that will
    // never be ticked once the main thread enters Engine::Shutdown.
    mShuttingDown.store(true);

    // Drain anything queued since the last frame so legitimate in-flight
    // requests get a real response, then cancel whatever is left so any
    // Crow worker still blocked in WaitForCommand wakes up immediately.
    Tick();
    DrainAndCancelQueue();

    mRunning.store(false);

    // Wake any worker parked in accept() on our listening socket BEFORE asking
    // Crow to stop. A loopback connect bypasses LSPs/AV that may have hooked
    // WSAAccept (the failure mode the leak-fallback below was added for), so
    // the worker returns from accept(), Crow's stop signal propagates cleanly,
    // and the future actually completes within the 4s window in the common case.
#ifdef _WIN32
    if (mPort > 0)
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s != INVALID_SOCKET)
        {
            // Short send/recv timeouts so this can never block shutdown itself.
            DWORD tmo = 200;
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof(tmo));
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));

            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons((u_short)mPort);
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

            connect(s, (sockaddr*)&addr, sizeof(addr));
            closesocket(s);
        }
    }
#endif

    if (mImpl->mApp)
    {
        mImpl->mApp->stop();
    }

    if (mServerFuture.valid())
    {
        // Bounded outer wait. The future returned by Crow's run_async() is a
        // std::async future whose destructor BLOCKS until the task completes,
        // so on timeout we cannot just let it fall out of scope — we must
        // move both it and the Crow app onto the heap and intentionally leak.
        // We're inside the editor's shutdown path; the OS reclaims memory at
        // process exit. Without this, the editor process can become unkillable
        // on Windows when a worker thread is wedged inside an LSP/AV/VPN.
        if (mServerFuture.wait_for(std::chrono::seconds(4)) != std::future_status::ready)
        {
            LogWarning("ControllerServer: Crow worker did not exit in 4s; "
                       "leaking app + future to allow process to exit cleanly.");
            new std::future<void>(std::move(mServerFuture));
            (void)mImpl->mApp.release();
        }
    }

    mImpl->mApp.reset();
    mShuttingDown.store(false);

    LogDebug("Controller Server stopped");

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr)
    {
        hookMgr->FireOnControllerServerStateChanged(1); // Stopped
    }
}

void ControllerServer::Restart(int port)
{
    Stop();
    Start(port);
}

bool ControllerServer::IsRunning() const
{
    return mRunning.load();
}

void ControllerServer::SetLogRequests(bool log)
{
    mLogRequests.store(log);
}

bool ControllerServer::GetLogRequests() const
{
    return mLogRequests.load();
}

std::future<std::string> ControllerServer::QueueCommand(std::function<std::string()> fn)
{
    auto cmd = std::make_unique<ControllerCommand>();
    cmd->mFunction = std::move(fn);
    std::future<std::string> future = cmd->mPromise.get_future();

    if (mShuttingDown.load())
    {
        cmd->mPromise.set_value(R"({"error":"server_shutting_down"})");
        return future;
    }

    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        mCommandQueue.push(std::move(cmd));
    }

    return future;
}

void ControllerServer::Tick()
{
    UpdateGuardState();
    ControllerGameTick();

    std::queue<std::unique_ptr<ControllerCommand>> batch;

    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        std::swap(batch, mCommandQueue);
    }

    while (!batch.empty())
    {
        auto cmd = std::move(batch.front());
        batch.pop();

        try
        {
            std::string result = cmd->mFunction();
            cmd->mPromise.set_value(std::move(result));
        }
        catch (...)
        {
            try
            {
                cmd->mPromise.set_exception(std::current_exception());
            }
            catch (...) {}
        }
    }
}

void ControllerServer::DrainAndCancelQueue()
{
    std::queue<std::unique_ptr<ControllerCommand>> batch;

    {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        std::swap(batch, mCommandQueue);
    }

    while (!batch.empty())
    {
        auto cmd = std::move(batch.front());
        batch.pop();

        try
        {
            cmd->mPromise.set_value(R"({"error":"server_shutting_down"})");
        }
        catch (...) {} // promise already satisfied — ignore
    }
}

#endif
