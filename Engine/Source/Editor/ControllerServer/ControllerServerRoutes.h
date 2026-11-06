#pragma once

#if EDITOR

class ControllerServer;

// app is a ControllerApp* — crow types are hidden from headers to avoid WinSock conflicts.
void RegisterRoutes(void* app, ControllerServer* server);

// Frame steps and simulated input from the game routes. Both run on the main thread.
void ControllerGameTick();
void ControllerInputTick();

// Used at the top of every route handler so requests arriving while the editor
// is tearing down get a 503 instead of parking a Crow worker on a future that
// will never be ticked. Keeps the diff in ControllerServerRoutes.cpp readable.
#define RETURN_IF_SHUTTING_DOWN(serverPtr)                                      \
    do {                                                                        \
        if ((serverPtr) && (serverPtr)->IsShuttingDown())                       \
            return crow::response(503, "application/json",                      \
                                  R"({"error":"shutting_down"})");              \
    } while (0)

#endif
