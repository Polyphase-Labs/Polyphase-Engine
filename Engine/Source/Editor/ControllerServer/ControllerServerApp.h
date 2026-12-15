#pragma once

#if EDITOR

// Include after crow.h. Crow types stay out of ControllerServer.h to avoid the
// WinSock conflict, so this header is only for the two .cpp files that need them.

#include <atomic>
#include <string>

// Runs before every route, addon routes included.
//
// The server can run code (/api/lua/eval) and write files. A web page can POST
// to localhost without any CORS preflight, so being bound to loopback isn't
// enough: any site open in a browser could otherwise reach it. Browsers always
// send Origin on those requests and tools don't, so anything carrying one is
// refused. The Host check stops DNS rebinding, where a page's own domain is
// pointed at 127.0.0.1.
struct ControllerRequestGuard
{
    struct context
    {
    };

    bool mLoopbackOnly = true;

    // Written each main-thread tick. Crow's workers can't read the project path safely.
    static inline std::atomic<bool> sProjectOpen{ false };
    static inline std::atomic<bool> sMcpEnabled{ false };

    // What still works from the startup screen: everything else needs a project.
    static bool WorksWithoutProject(const std::string& url)
    {
        return url == "/mcp" || url == "/api/guide" || url.rfind("/api/project", 0) == 0 || url.rfind("/api/types", 0) == 0 || url == "/api/log"
            || url == "/api/preferences" || url == "/api/screenshot/editor" || url.rfind("/api/ui/", 0) == 0 || url.rfind("/api/record/", 0) == 0 || url.rfind("/api/tutorial/", 0) == 0;
    }

    static bool IsLoopbackHost(const std::string& hostHeader)
    {
        std::string host = hostHeader;
        if (!host.empty() && host[0] == '[')
        {
            return host.rfind("[::1]", 0) == 0;
        }
        const size_t colon = host.find(':');
        if (colon != std::string::npos)
        {
            host = host.substr(0, colon);
        }
        return host == "127.0.0.1" || host == "localhost";
    }

    void before_handle(crow::request& req, crow::response& res, context&)
    {
        const char* refusal = nullptr;
        if (!req.get_header_value("Origin").empty())
        {
            refusal = "Requests from web pages are not allowed";
        }
        else if (mLoopbackOnly && !IsLoopbackHost(req.get_header_value("Host")))
        {
            refusal = "Host must be localhost or 127.0.0.1";
        }
        else if (!sProjectOpen.load() && !WorksWithoutProject(req.url))
        {
            refusal = "No project is open. Use POST /api/project/open or /api/project/new first";
        }

        if (refusal != nullptr)
        {
            res.code = 403;
            res.set_header("Content-Type", "application/json");
            res.body = std::string("{\"error\":\"") + refusal + "\"}";
            res.end();
        }
    }

    void after_handle(crow::request&, crow::response&, context&)
    {
    }
};

using ControllerApp = crow::App<ControllerRequestGuard>;

#endif
