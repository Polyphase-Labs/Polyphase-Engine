#pragma once

#if EDITOR

#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <string>

struct ControllerCommand
{
    std::function<std::string()> mFunction;
    std::promise<std::string> mPromise;
};

// Bounded wait for a queued command. Returns the result, or a JSON error body
// if the wait expires. Used by every route handler so a wedged or no-longer-
// ticking main thread never strands a Crow worker forever (see ControllerServer
// shutdown notes).
inline std::string WaitForCommand(std::future<std::string>& f, int timeoutMs = 2000)
{
    if (f.wait_for(std::chrono::milliseconds(timeoutMs)) == std::future_status::ready)
    {
        try
        {
            return f.get();
        }
        catch (const std::exception& e)
        {
            // A body that doesn't parse as what the route expected, such as a number for a
            // vector, throws from the JSON reader. Say so rather than answering with nothing.
            std::string detail = e.what();
            for (char& c : detail)
            {
                if (c == '"' || c == '\\' || c == '\n') c = ' ';
            }
            return std::string(R"({"error":"bad request","detail":")") + detail + R"("})";
        }
    }
    return R"({"error":"timeout","detail":"command did not complete in time"})";
}

#endif
