#if PLATFORM_LINUX

#include "System/System.h"
#include "System/SystemUtils.h"
#include "Graphics/Graphics.h"

#include "Engine.h"
#include "Renderer.h"
#include "Log.h"
#include "Input/Input.h"
#include "EmbeddedFile.h"

#include <cstring>
#include <cerrno>

#include <chrono>
#include <malloc.h>
#include <stdlib.h>
#include <string>
#include <sstream>
#include <vector>
#include <assert.h>
#include <signal.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>

#if API_VULKAN
#include "Graphics/Vulkan/VramAllocator.h"
#endif

#if EDITOR
#include "imgui.h"
#include "imgui_impl_xcb.h"
#include "TutorialRecorder/UiAutomation.h"
#endif

extern bool gWarpCursor;
extern int32_t gWarpCursorX;
extern int32_t gWarpCursorY;

static std::string sClipboardString;

static xcb_atom_t InternAtom(const char* atomId)
{
    SystemState& system = GetEngineState()->mSystem;
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(system.mXcbConnection, 0, strlen(atomId), atomId);
    xcb_generic_error_t* error = nullptr;
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(system.mXcbConnection, cookie, &error);
    
    if (error)
    {
        LogError("Intern: %d", (int) error->error_code);
    }

    xcb_atom_t retAtom = reply->atom;

    free(reply);

    return retAtom;
}

std::string GetAtomName(xcb_atom_t atom)
{
    std::string retName;

    SystemState& system = GetEngineState()->mSystem;
    xcb_get_atom_name_reply_t* atomNameRep = xcb_get_atom_name_reply(system.mXcbConnection, xcb_get_atom_name(system.mXcbConnection, atom), nullptr);

    int nameLen = xcb_get_atom_name_name_length(atomNameRep);
    char* nameStr = xcb_get_atom_name_name(atomNameRep);

    if (nameLen > 0)
    {
        retName.assign(nameStr, (size_t)nameLen);
    }

    free(atomNameRep);

    return retName;
}

static void HandleSelectionRequest(const xcb_selection_request_event_t* sev)
{
    SystemState& system = GetEngineState()->mSystem;

    xcb_atom_t stringAtom = InternAtom("STRING");
    xcb_atom_t utf8Atom = InternAtom("UTF8_STRING");
    xcb_atom_t targetsAtom = InternAtom("TARGETS");

    std::string targetName = GetAtomName(sev->target);
    LogDebug("[0x%08X] Selection request for target %s.", sev->requestor, targetName.c_str());

    if (!(sev->target == stringAtom || sev->target == utf8Atom || sev->target == targetsAtom) || sev->property == XCB_ATOM_NONE)
    {
        xcb_selection_notify_event_t ssev = {};

        ssev.response_type = XCB_SELECTION_NOTIFY;
        ssev.requestor = sev->requestor;
        ssev.selection = sev->selection;
        ssev.target = sev->target;
        ssev.property = XCB_ATOM_NONE;
        ssev.time = sev->time;

        xcb_send_event(system.mXcbConnection, 1, sev->requestor, XCB_EVENT_MASK_NO_EVENT, (const char*)&ssev);
    }
    else if (sev->target == targetsAtom)
    {
        // Send back a list of targets (but we only support STRING so our list is just size 1)
        xcb_selection_notify_event_t ssev = {};

        xcb_change_property(
            system.mXcbConnection,
            XCB_PROP_MODE_REPLACE,
            sev->requestor, 
            sev->property,
            XCB_ATOM_ATOM,
            32,
            1,
            &stringAtom);

        ssev.response_type = XCB_SELECTION_NOTIFY;
        ssev.requestor = sev->requestor;
        ssev.selection = sev->selection;
        ssev.target = sev->target;
        ssev.property = sev->property;
        ssev.time = sev->time;

        xcb_send_event(system.mXcbConnection, 1, sev->requestor, XCB_EVENT_MASK_NO_EVENT, (const char*)&ssev);
    }
    else
    {
        xcb_selection_notify_event_t ssev = {};

        xcb_change_property(
            system.mXcbConnection,
            XCB_PROP_MODE_REPLACE,
            sev->requestor, 
            sev->property,
            sev->target,
            8,
            sClipboardString.size(),
            sClipboardString.data());

        ssev.response_type = XCB_SELECTION_NOTIFY;
        ssev.requestor = sev->requestor;
        ssev.selection = sev->selection;
        ssev.target = sev->target;
        ssev.property = sev->property;
        ssev.time = sev->time;

        xcb_send_event(system.mXcbConnection, 1, sev->requestor, XCB_EVENT_MASK_NO_EVENT, (const char*)&ssev);
    }

    xcb_flush(system.mXcbConnection);
}

void HandleXcbEvent(xcb_generic_event_t* event)
{
    EngineState& engine = *GetEngineState();
    SystemState& system = engine.mSystem;

#if EDITOR
    // While a scripted pointer is driving the editor, the real mouse and
    // keyboard reach neither ImGui nor the engine. Escape stops the script.
    if (UiAutomation_OwnsInput())
    {
        const uint8_t type = event->response_type & 0x7f;
        if (type == XCB_KEY_PRESS && ((const xcb_key_press_event_t*)event)->detail == POLYPHASE_KEY_ESCAPE)
        {
            UiAutomation_RequestAbort();
        }
        if (type == XCB_KEY_PRESS || type == XCB_KEY_RELEASE || type == XCB_BUTTON_PRESS ||
            type == XCB_BUTTON_RELEASE || type == XCB_MOTION_NOTIFY)
        {
            return;
        }
    }

    if (ImGui_ImplXcb_EventHandler(event))
        return;
#endif

    switch (event->response_type & 0x7f)
    {
    case XCB_CLIENT_MESSAGE:
    {
        if ((*(xcb_client_message_event_t*)event).data.data32[0] == (*system.mAtomDeleteWindow).atom)
        {
            engine.mQuit = true;
        }
        break;
    }
    case XCB_MOTION_NOTIFY:
    {
        xcb_motion_notify_event_t *motion = (xcb_motion_notify_event_t*) event;
        INP_SetMousePosition((int32_t)motion->event_x, (int32_t)motion->event_y);
        break;
    }
    case XCB_BUTTON_PRESS:
    {
        xcb_button_press_event_t* press = (xcb_button_press_event_t*) event;

        if (press->detail == XCB_BUTTON_INDEX_1)
            INP_SetMouseButton(MouseCode::MOUSE_LEFT);
        if (press->detail == XCB_BUTTON_INDEX_2)
            INP_SetMouseButton(MouseCode::MOUSE_MIDDLE);
        if (press->detail == XCB_BUTTON_INDEX_3)
            INP_SetMouseButton(MouseCode::MOUSE_RIGHT);
        if (press->detail == XCB_BUTTON_INDEX_4)
            INP_SetScrollWheelDelta(INP_GetScrollWheelDelta() + 1);
        if (press->detail == XCB_BUTTON_INDEX_5)
            INP_SetScrollWheelDelta(INP_GetScrollWheelDelta() - 1);
        if (press->detail == 8)
            INP_SetMouseButton(MouseCode::MOUSE_X1);
        if (press->detail == 9)
            INP_SetMouseButton(MouseCode::MOUSE_X2);
            
        break;
    }
    case XCB_BUTTON_RELEASE:
    {
        xcb_button_release_event_t* release = (xcb_button_release_event_t*) event;
        if (release->detail == XCB_BUTTON_INDEX_1)
            INP_ClearMouseButton(MouseCode::MOUSE_LEFT);
        if (release->detail == XCB_BUTTON_INDEX_2)
            INP_ClearMouseButton(MouseCode::MOUSE_MIDDLE);
        if (release->detail == XCB_BUTTON_INDEX_3)
            INP_ClearMouseButton(MouseCode::MOUSE_RIGHT);
        if (release->detail == 8)
            INP_ClearMouseButton(MouseCode::MOUSE_X1);
        if (release->detail == 9)
            INP_ClearMouseButton(MouseCode::MOUSE_X2);
        break;
    }
    case XCB_KEY_PRESS:
    {
        const xcb_key_press_event_t* keyEvent = (const xcb_key_press_event_t*)event;
        INP_SetKey(keyEvent->detail);
        //LogDebug("Key %d", keyEvent->detail);
        break;
    }
    case XCB_KEY_RELEASE:
    {
        const xcb_key_release_event_t* keyEvent = (const xcb_key_release_event_t*) event;
        INP_ClearKey(keyEvent->detail);
        break;
    }
    case XCB_FOCUS_IN:
    {
        system.mWindowHasFocus = true;
        INP_TrapCursor(INP_IsCursorTrapped());
        break;
    }
    case XCB_FOCUS_OUT:
    {
        system.mWindowHasFocus = false;
        INP_ClearAllKeys();
        INP_ClearAllMouseButtons();
        xcb_ungrab_pointer(system.mXcbConnection, XCB_CURRENT_TIME);
        break;
    }
    case XCB_DESTROY_NOTIFY:
    {
        GetEngineState()->mQuit = true;
        break;
    }
    case XCB_CONFIGURE_NOTIFY:
    {
        const xcb_configure_notify_event_t* cfgEvent = (const xcb_configure_notify_event_t*)event;

        EngineState* engineState = GetEngineState();
        uint32_t width = cfgEvent->width;
        uint32_t height = cfgEvent->height;

        ResizeWindow(width, height);
        break;
    }
    case XCB_SELECTION_CLEAR:
    {
        sClipboardString = "";
        break;
    }
    case XCB_SELECTION_REQUEST:
    {
        const xcb_selection_request_event_t* sev = (const xcb_selection_request_event_t*)event;
        HandleSelectionRequest(sev);
        break;
    }
    
    default:
        break;
    }
}

void SYS_Initialize()
{
    EngineState& engine = *GetEngineState();
    SystemState& system = engine.mSystem;

    // Skip window creation in headless mode
    if (IsHeadless())
    {
        LogDebug("SYS_Initialize: Headless mode, skipping XCB window creation");
        return;
    }

    // Create a window with XCB
    system.mXcbConnection = xcb_connect(NULL, NULL);

    int32_t error = xcb_connection_has_error(system.mXcbConnection);
    if (error != 0)
    {
        LogError("Failed to open XCB connection");
        OCT_ASSERT(0);
    }

    LogDebug("XCB connection opened");

    const xcb_setup_t* setup = xcb_get_setup(system.mXcbConnection);
    xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
    system.mXcbScreen = iter.data;

    LogDebug("XCB using screen %p", system.mXcbScreen);

    system.mXcbWindow = xcb_generate_id(system.mXcbConnection);

    uint32_t valueMask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;;
    uint32_t valueList[32] = {};
    valueList[0] = 0x00000000;
    valueList[1] =
        XCB_EVENT_MASK_KEY_RELEASE |
        XCB_EVENT_MASK_KEY_PRESS |
        XCB_EVENT_MASK_EXPOSURE |
        XCB_EVENT_MASK_STRUCTURE_NOTIFY |
        XCB_EVENT_MASK_POINTER_MOTION |
        XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE | 
        XCB_EVENT_MASK_FOCUS_CHANGE;

    xcb_create_window(
                    system.mXcbConnection, 
                    XCB_COPY_FROM_PARENT, 
                    system.mXcbWindow,
                    system.mXcbScreen->root, 
                    0, 
                    0, 
                    GetEngineConfig()->mWindowWidth,
                    GetEngineConfig()->mWindowHeight,
                    0,
                    XCB_WINDOW_CLASS_INPUT_OUTPUT, 
                    system.mXcbScreen->root_visual, 
                    valueMask, 
                    valueList);

    // BEGIN - Code taken from Sascha Willems' vulkan samples
    // https://github.com/SaschaWillems/Vulkan/blob/master/base/vulkanexamplebase.cpp

    /* Magic code that will send notification when window is destroyed */
    auto intern_atom_helper = [](xcb_connection_t *conn, bool only_if_exists, const char *str) -> xcb_intern_atom_reply_t*
    {
        xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, only_if_exists, strlen(str), str);
        return xcb_intern_atom_reply(conn, cookie, NULL);
    };

    xcb_intern_atom_reply_t* reply = intern_atom_helper(system.mXcbConnection, true, "WM_PROTOCOLS");
    system.mAtomDeleteWindow = intern_atom_helper(system.mXcbConnection, false, "WM_DELETE_WINDOW");

    xcb_change_property(system.mXcbConnection, XCB_PROP_MODE_REPLACE,
        system.mXcbWindow, (*reply).atom, 4, 32, 1,
        &(*system.mAtomDeleteWindow).atom);

    std::string windowTitle = GetEngineState()->mProjectName;
    xcb_change_property(system.mXcbConnection, XCB_PROP_MODE_REPLACE,
        system.mXcbWindow, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
        windowTitle.size(), windowTitle.c_str());

    free(reply);

    if (GetEngineConfig()->mFullscreen)
    {
        xcb_atom_t atomState = InternAtom("_NET_WM_STATE");
        xcb_atom_t atomFullscreen = InternAtom("_NET_WM_STATE_FULLSCREEN");

        xcb_change_property(
            system.mXcbConnection,
            XCB_PROP_MODE_REPLACE,
            system.mXcbWindow,
            atomState,
            XCB_ATOM_ATOM,
            32,
            1,
            &(atomFullscreen));
    }

    // /**
    //  * Set the WM_CLASS property to display
    //  * title in dash tooltip and application menu
    //  * on GNOME and other desktop environments
    //  */
    // std::string wm_class;
    // wm_class = wm_class.insert(0, name);
    // wm_class = wm_class.insert(name.size(), 1, '\0');
    // wm_class = wm_class.insert(name.size() + 1, title);
    // wm_class = wm_class.insert(wm_class.size(), 1, '\0');
    // xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, wm_class.size() + 2, wm_class.c_str());

    // END - Code taken from Sascha Willems' vulkan samples


    xcb_map_window(system.mXcbConnection, system.mXcbWindow);   
    xcb_flush(system.mXcbConnection);

    LogDebug("XCB window created (%x)", system.mXcbWindow);

    // Create a blank cursor so we can hide it if needed.
    const xcb_font_t cursorFont = xcb_generate_id(system.mXcbConnection);
    xcb_void_cookie_t openFontCookie = xcb_open_font_checked(system.mXcbConnection, cursorFont, strlen("fixed"), "fixed");
    system.mNullCursor = xcb_generate_id(system.mXcbConnection);

    xcb_generic_error_t* fontError = xcb_request_check(system.mXcbConnection, openFontCookie);
    if (fontError != nullptr)
    {
            LogError("ERROR: Could not open font: %d", fontError->error_code);
            LogError("You can check available fonts on the system by using 'xlsfonts' command in the terminal.");
            exit(1);
    }

    xcb_create_glyph_cursor (
        system.mXcbConnection,
        system.mNullCursor,
        cursorFont, /* font for the source glyph */
        cursorFont, /* font for the mask glyph or XCB_NONE */
        ' ',        /* character glyph for the source */
        ' ',        /* character glyph for the mask */
        0,          /* red value for the foreground of the source */
        0,          /* green value for the foreground of the source */
        0,          /* blue value for the foreground of the source */
        0,          /* red value for the background of the source */
        0,          /* green value for the background of the source */
        0 );        /* blue value for the background of the source */

    if (GetEngineConfig()->mFullscreen)
    {
        SYS_SetFullscreen(true);
    }

#if EDITOR
    ImGui_ImplXcb_Init(system.mXcbWindow);
#endif
}

void SYS_Shutdown()
{
    // Skip in headless mode since we didn't create any XCB resources
    if (IsHeadless())
    {
        LogDebug("SYS_Shutdown: Headless mode, skipping XCB cleanup");
        return;
    }

    SystemState& system = GetEngineState()->mSystem;

#if EDITOR
    ImGui_ImplXcb_Shutdown();
#endif

    xcb_free_cursor (system.mXcbConnection, system.mNullCursor);

    if (system.mXcbWindow != 0)
    {
        xcb_destroy_window(system.mXcbConnection, system.mXcbWindow);
    }

    if (system.mXcbConnection != nullptr)
    {
        xcb_disconnect(system.mXcbConnection);
    }
}

void SYS_Update()
{
    // Skip in headless mode since we didn't create any XCB resources (see
    // SYS_Initialize's matching skip and SYS_Shutdown's equivalent guard).
    // This whole function exists to translate XCB window events into engine
    // input state -- with no window/connection, xcb_poll_for_event dereferences
    // a null XCB connection and segfaults instead of erroring gracefully.
    if (IsHeadless())
    {
        return;
    }

    int32_t prevMouseX = 0;
    int32_t prevMouseY = 0;
    INP_GetMousePosition(prevMouseX, prevMouseY);

    SystemState& system = GetEngineState()->mSystem;
    xcb_generic_event_t* event;
    while ((event = xcb_poll_for_event(system.mXcbConnection)))
    {
        HandleXcbEvent(event);
        free(event);
    }

    static bool sPrevWarped = false;
    bool warped = false;

    if (gWarpCursor)
    {
        warped = true;
        SystemState& system = GetEngineState()->mSystem;
        xcb_warp_pointer(
            system.mXcbConnection,
            XCB_NONE,
            system.mXcbWindow,
            0,
            0,
            0,
            0,
            gWarpCursorX,
            gWarpCursorY);

        xcb_flush(system.mXcbConnection);


        gWarpCursor = false;
    }

    if (warped != sPrevWarped)
    {
        GetEngineState()->mInput.mMouseDeltaX = 0;
        GetEngineState()->mInput.mMouseDeltaY = 0;
    }
    else
    {
        int32_t newMouseX = 0;
        int32_t newMouseY = 0;
        INP_GetMousePosition(newMouseX, newMouseY);

        GetEngineState()->mInput.mMouseDeltaX = (newMouseX - prevMouseX);
        GetEngineState()->mInput.mMouseDeltaY = (newMouseY - prevMouseY);
    }

    sPrevWarped = warped;

    if (INP_IsKeyDown(POLYPHASE_KEY_ALT_L) || INP_IsKeyDown(POLYPHASE_KEY_ALT_R))
    {
        if (INP_IsKeyJustDown(POLYPHASE_KEY_ENTER))
        {
            SYS_SetFullscreen(!GetEngineState()->mSystem.mFullscreen);
        }

        if (INP_IsKeyJustDown(POLYPHASE_KEY_F4))
        {
            Quit();
        }
    }

#if EDITOR
    ImGui_ImplXcb_NewFrame();
#endif
}

// Files
bool SYS_DoesFileExist(const char* path, bool isAsset)
{
    struct stat info;
    bool exists = false;

    int32_t retStatus = stat(path, &info);

    if (retStatus == 0)
    {
        // If the file is actually a directory, than return false.
        exists = !(info.st_mode & S_IFDIR);
    }

    return exists;
}

void SYS_AcquireFileData(const char* path, bool isAsset, int32_t maxSize, char*& outData, uint32_t& outSize)
{
    outData = nullptr;
    outSize = 0;

    // VFS shim: check the embedded raw-asset table before opening from disk.
    // See SystemUtils.cpp::SYS_LookupEmbeddedRawAsset for details.
    {
        uint32_t embeddedSize = 0;
        const char* embeddedData = SYS_LookupEmbeddedRawAsset(path, embeddedSize);
        if (embeddedData != nullptr)
        {
            uint32_t copySize = (maxSize > 0 && uint32_t(maxSize) < embeddedSize)
                ? uint32_t(maxSize)
                : embeddedSize;
            outData = (char*)malloc(copySize);
            outSize = copySize;
            memcpy(outData, embeddedData, copySize);
            return;
        }
    }

    FILE* file = fopen(path, "rb");

    if (file != nullptr)
    {
        int32_t fileSize = 0;
        fseek(file, 0, SEEK_END);
        fileSize = ftell(file);
        fseek(file, 0, SEEK_SET);

        if (maxSize > 0)
        {
            fileSize = glm::min(fileSize, maxSize);
        }

        outData = (char*)malloc(fileSize);
        outSize = uint32_t(fileSize);
        fread(outData, fileSize, 1, file);

        fclose(file);
        file = nullptr;
    }
    else
    {
        LogError("Failed to open file: %s", path);
    }
}

void SYS_ReleaseFileData(char* data)
{
    if (data != nullptr)
    {
        free(data);
    }
}

std::string SYS_GetPolyphasePath()
{
    std::string polyphaseDirectory = SYS_GetCurrentDirectoryPath();
    if(SYS_DoesFileExist((polyphaseDirectory + "Polyphase/imgui.ini").c_str(), false)){
        polyphaseDirectory = polyphaseDirectory + "Polyphase/";
        }
    if(!SYS_DoesFileExist((polyphaseDirectory + "Standalone/Standalone.rc").c_str(), false)){
        std::string polyphaseEXE = SYS_GetExecutablePath();
        size_t lastSlash = polyphaseEXE.find_last_of("/");
        polyphaseDirectory = polyphaseEXE.substr(0, lastSlash + 1);
    }
    return polyphaseDirectory;
}
std::string SYS_GetExecutablePath()
{
    char path[MAX_PATH_SIZE] = {};
    ssize_t len = readlink("/proc/self/exe", path, MAX_PATH_SIZE - 1);
    if (len > 0)
    {
        path[len] = '\0';
        return std::string(path);
    }
    return "";
}

std::string SYS_GetCurrentDirectoryPath()
{
    char path[MAX_PATH_SIZE] = {};
    getcwd(path, MAX_PATH_SIZE);
    return std::string(path) + "/";
}

std::string SYS_GetAbsolutePath(const std::string& relativePath)
{
    std::string absPath;
    char* resolvedPath = realpath(relativePath.c_str(), nullptr);
    if (resolvedPath != nullptr)
    {
        absPath = resolvedPath;
        free(resolvedPath);
    }
    else
    {
        // realpath fails if path doesn't exist - resolve manually
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) != nullptr)
        {
            std::string fullPath = relativePath;
            if (relativePath[0] != '/')
            {
                fullPath = std::string(cwd) + "/" + relativePath;
            }

            // Normalize path by resolving . and ..
            std::vector<std::string> parts;
            std::stringstream ss(fullPath);
            std::string part;
            while (std::getline(ss, part, '/'))
            {
                if (part == ".." && !parts.empty() && parts.back() != "..")
                {
                    parts.pop_back();
                }
                else if (part != "." && part != "")
                {
                    parts.push_back(part);
                }
            }

            for (const auto& p : parts)
            {
                absPath += "/" + p;
            }
        }
    }

    if (absPath != "" && DoesDirExist(absPath.c_str()))
        absPath += "/";

    return absPath;
}

void SYS_SetWorkingDirectory(const std::string& dirPath)
{
    chdir(dirPath.c_str());
}

bool SYS_CreateDirectory(const char* dirPath)
{
    int32_t ret = mkdir(dirPath, 0777);

    // EEXIST is never actionable -- nearly every caller uses this as "ensure
    // it exists" and ignores the return. Anything else is worth surfacing,
    // but only with the path attached.
    if (ret < 0 && errno != EEXIST)
    {
        LogWarning("mkdir failed for '%s': %s", dirPath, strerror(errno));
    }

    return (ret == 0);
}

void SYS_RemoveDirectory(const char* dirPath)
{
    std::string cmdStr = std::string("rm -rf ") + "\""+dirPath+ "\"";
    SYS_Exec(cmdStr.c_str());
}

void SYS_RemoveFile(const char* path)
{
    remove(path);
}

bool SYS_Rename(const char* oldPath, const char* newPath)
{
    return (rename(oldPath, newPath) == 0);
}

void SYS_OpenDirectory(const std::string& dirPath, DirEntry& outDirEntry)
{
    strncpy(outDirEntry.mDirectoryPath, dirPath.c_str(), MAX_PATH_SIZE);

    outDirEntry.mDir = opendir(dirPath.c_str());
    if (outDirEntry.mDir == nullptr)
    {
        // Directory doesn't exist or can't be opened — not an error, caller checks mValid.
        return;
    }

    dirent* ent = readdir(outDirEntry.mDir);
    if (ent == nullptr)
    {
        outDirEntry.mValid = false;
    }
    else
    {
        memcpy(outDirEntry.mFilename, ent->d_name, MAX_PATH_SIZE);

        struct stat statbuf;
        std::string fullPath = dirPath + outDirEntry.mFilename;
        stat(fullPath.c_str(), &statbuf);

        outDirEntry.mDirectory = S_ISDIR(statbuf.st_mode);
        outDirEntry.mValid = true;
    }
}

void SYS_IterateDirectory(DirEntry& dirEntry)
{
    dirent* ent = readdir(dirEntry.mDir);
    if (ent == nullptr)
    {
        dirEntry.mValid = false;
    }
    else
    {
        memcpy(dirEntry.mFilename, ent->d_name, MAX_PATH_SIZE);

        struct stat statbuf;
        std::string fullPath = std::string(dirEntry.mDirectoryPath) + dirEntry.mFilename;
        stat(fullPath.c_str(), &statbuf);

        dirEntry.mDirectory = S_ISDIR(statbuf.st_mode);
        dirEntry.mValid = true;
    }
}

void SYS_CloseDirectory(DirEntry& dirEntry)
{
    closedir(dirEntry.mDir);
    dirEntry.mDir = nullptr;
}

void SYS_DrainDroppedFiles(std::vector<std::string>& outPaths)
{
    (void)outPaths;  // XCB drag-drop plumbing not implemented yet.
}

std::vector<std::string> SYS_OpenFileDialog()
{
    std::vector<std::string> retFilenames;
    char filename[1024] = {};
    char command[1024] = {};

    const std::string& projDir = SYS_GetCurrentDirectoryPath() + GetEngineState()->mProjectDirectory;
    snprintf(command, 1024, "zenity --file-selection --filename=%s", projDir.c_str());
    
    FILE *f = popen(command, "r");
    fgets(filename, 1024, f);

    if (filename[0] != 0)
    {
        char* newLineChar = strrchr(filename, '\n');

        if (newLineChar != nullptr)
        {
            *newLineChar = 0;
        }
    }

    pclose(f);

    retFilenames.push_back(std::string(filename));
    return retFilenames;
}

std::string SYS_SaveFileDialog()
{
    char filename[1024];
    char command[1024];

    const std::string& projDir = GetEngineState()->mProjectDirectory;
    snprintf(command, 1024, "zenity --file-selection --save --filename=%s", projDir.c_str());

    FILE *f = popen(command, "r");
    fgets(filename, 1024, f);

    char* newLineChar = strrchr(filename, '\n');
    *newLineChar = 0;

    return std::string(filename);
}

std::string SYS_SelectFolderDialog()
{
    char filename[1024] = {};
    char command[1024] = {};

    const std::string& projDir = GetEngineState()->mProjectDirectory;
    snprintf(command, 1024, "zenity --file-selection --directory --filename=%s", projDir.c_str());

    FILE *f = popen(command, "r");
    fgets(filename, 1024, f);

    if (filename[0] != 0)
    {
        char* newLineChar = strrchr(filename, '\n');

        if (newLineChar != nullptr)
        {
            *newLineChar = 0;
        }
    }

    pclose(f);

    return std::string(filename);
}

// Threads
ThreadObject* SYS_CreateThread(ThreadFuncFP func, void* arg)
{
    ThreadObject* retThread = new ThreadObject();

    int status = pthread_create(
        retThread,
        nullptr,
        func,
        arg
    );
    
    if (status != 0)
    {
        LogError("Failed to create Thread");
    }

    return retThread;
}

void SYS_JoinThread(ThreadObject* thread)
{
    pthread_join(*thread, nullptr);
}

void SYS_DestroyThread(ThreadObject* thread)
{
    delete thread;
}

MutexObject* SYS_CreateMutex()
{
    MutexObject* retMutex = new MutexObject();

    pthread_mutexattr_t mutexAttrib;
    pthread_mutexattr_init(&mutexAttrib);
    pthread_mutexattr_settype(&mutexAttrib, PTHREAD_MUTEX_RECURSIVE);

    int status = pthread_mutex_init(retMutex, &mutexAttrib);

    pthread_mutexattr_destroy(&mutexAttrib);

    if (status != 0)
    {
        LogError("Failed to create Mutex");
    }

    return retMutex;
}

void SYS_LockMutex(MutexObject* mutex)
{
    int status = pthread_mutex_lock(mutex);

    if (status != 0)
    {
        LogError("Failed to lock mutex");
    }
}

void SYS_UnlockMutex(MutexObject* mutex)
{
    int status = pthread_mutex_unlock(mutex);

    if (status != 0)
    {
        LogError("Failed to unlock mutex");
    }
}

void SYS_DestroyMutex(MutexObject* mutex)
{
    pthread_mutex_destroy(mutex);
    delete mutex;
}

void SYS_Sleep(uint32_t milliseconds)
{
    usleep(milliseconds * 1000);
}

// Time
uint64_t SYS_GetTimeMicroseconds()
{
    // If doing it this way is a problem, also see about returning the 
    // number of micro seconds since the program started. Maybe save off a 
    // static timepoint in SYS_Init().
    auto now = std::chrono::high_resolution_clock::now();
    auto now_us = std::chrono::time_point_cast<std::chrono::microseconds>(now);
    auto epoch = now_us.time_since_epoch();
    auto value = std::chrono::duration_cast<std::chrono::microseconds>(epoch);
    return value.count();
}


std::string SYS_GetFileName(const std::string& relativePath)
{
    // Strip directory
    size_t slash = relativePath.find_last_of("/\\");
    size_t start = (slash == std::string::npos) ? 0 : slash + 1;

    // Strip extension (last '.' after the last slash)
    size_t dot = relativePath.find_last_of('.');
    if (dot == std::string::npos || dot < start) {
        dot = relativePath.size(); // no extension
    }

    return relativePath.substr(start, dot - start);

}

bool SYS_CopyDirectoryRecursive(const std::string& sourceDir,
                                const std::string& destDir)
{
    std::string cmd =
    std::string("cp -R \"") + sourceDir + "/.\" \"" + destDir + "\"";

    SYS_Exec(cmd.c_str());
    return true;
}

void SYS_CopyDirectory(const char* sourceDir, const char* destDir)
{
    std::string cmd = std::string("cp -r \"") + sourceDir + "\" \"" + destDir + "\"";
    SYS_Exec(cmd.c_str());
}

bool SYS_CopyFile(const char* sourcePath, const char* destPath)
{
    std::string cmd = std::string("cp \"") + sourcePath + "\" \"" + destPath + "\"";
    SYS_Exec(cmd.c_str());

    // Confirm the copy landed; a failed cp (e.g. unwritable destination dir)
    // must be reported so packaging can abort instead of shipping a broken build.
    struct stat info;
    return (stat(destPath, &info) == 0) && !S_ISDIR(info.st_mode);
}

bool SYS_MoveDirectory(const char* sourceDir, const char* destDir)
{
    std::string cmd = std::string("mv \"") + sourceDir + "\" \"" + destDir + "\"";
    return SYS_ExecFull(cmd.c_str(), nullptr, nullptr, nullptr);
}

void SYS_MoveFile(const char* sourcePath, const char* destPath)
{
    std::string cmd = std::string("mv \"") + sourcePath + "\" \"" + destPath + "\"";
    SYS_Exec(cmd.c_str());
}


// Process
void SYS_Exec(const char* cmd, std::string* output)
{
    ExecCommon(cmd, output);
}

void SYS_ExecDetached(const char* cmd)
{
    ExecCommonDetached(cmd);
}

bool SYS_KillProcessByName(const char* processName)
{
    if (processName == nullptr || *processName == 0) return false;

    std::string cmd = std::string("pkill -9 ") + processName + " >/dev/null 2>&1";

    std::string out;
    int exitCode = -1;
    SYS_ExecFull(cmd.c_str(), &out, nullptr, &exitCode);

    if (exitCode == 0)
    {
        LogDebug("SYS_KillProcessByName: terminated %s", processName);
        return true;
    }
    LogDebug("SYS_KillProcessByName: no live %s (exit=%d)", processName, exitCode);
    return false;
}

bool SYS_SpawnDetachedExecutable(const char* exePath, const char* args)
{
    if (exePath == nullptr || *exePath == 0) return false;

    // Double-fork so the grandchild reparents to init and survives the parent.
    pid_t pid = fork();
    if (pid < 0)
    {
        LogError("SYS_SpawnDetachedExecutable: fork failed for %s", exePath);
        return false;
    }
    if (pid == 0)
    {
        setsid();
        pid_t grand = fork();
        if (grand == 0)
        {
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0)
            {
                dup2(devnull, 0); dup2(devnull, 1); dup2(devnull, 2);
                if (devnull > 2) close(devnull);
            }
            // Use the shell to handle quoted args without us needing argv splitting.
            std::string full = std::string("exec \"") + exePath + "\"";
            if (args && *args) { full += ' '; full += args; }
            execlp("/bin/sh", "sh", "-c", full.c_str(), (char*)nullptr);
            _exit(127);
        }
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return true;
}

// Memory
void* SYS_AlignedMalloc(uint32_t size, uint32_t alignment)
{
    return memalign(alignment, size);
}

void SYS_AlignedFree(void* pointer)
{
    OCT_ASSERT(pointer != nullptr);
    free(pointer);
}

std::vector<MemoryStat> SYS_GetMemoryStats()
{
    // What do?
    return {};
}

float SYS_GetRAMUsage()
{
    float ramMB = 0.0f;
    FILE* file = fopen("/proc/self/status", "r");
    if (file != nullptr)
    {
        char line[256];
        while (fgets(line, sizeof(line), file))
        {
            if (strncmp(line, "VmRSS:", 6) == 0)
            {
                long rssKB = 0;
                sscanf(line + 6, "%ld", &rssKB);
                ramMB = (float)(rssKB / 1024.0);
                break;
            }
        }
        fclose(file);
    }
    return ramMB;
}

float SYS_GetVRAMUsage()
{
#if API_VULKAN
    return (float)(VramAllocator::GetNumAllocatedBytes() / (1024.0 * 1024.0));
#else
    return 0.0f;
#endif
}

float SYS_GetRAM1Usage()
{
    return 0.0f;
}

float SYS_GetRAM2Usage()
{
    return 0.0f;
}

float SYS_GetCPUUsage()
{
    static long sPrevUtime = 0;
    static long sPrevStime = 0;
    static uint64_t sPrevWallUs = 0;
    static float sCpuUsage = 0.0f;

    long utime = 0;
    long stime = 0;

    FILE* file = fopen("/proc/self/stat", "r");
    if (file != nullptr)
    {
        char buf[1024];
        if (fgets(buf, sizeof(buf), file))
        {
            char* afterComm = strrchr(buf, ')');
            if (afterComm != nullptr)
            {
                afterComm += 2;
                char state;
                int ppid, pgrp, session, ttyNr, tpgid;
                unsigned int flags;
                long unsigned minflt, cminflt, majflt, cmajflt;

                sscanf(afterComm, "%c %d %d %d %d %d %u %lu %lu %lu %lu %ld %ld",
                    &state, &ppid, &pgrp, &session, &ttyNr, &tpgid,
                    &flags, &minflt, &cminflt, &majflt, &cmajflt, &utime, &stime);
            }
        }
        fclose(file);
    }

    uint64_t wallUs = SYS_GetTimeMicroseconds();

    if (sPrevWallUs != 0)
    {
        long cpuTicksDelta = (utime - sPrevUtime) + (stime - sPrevStime);
        double cpuSecondsDelta = (double)cpuTicksDelta / sysconf(_SC_CLK_TCK);
        double wallSecondsDelta = (double)(wallUs - sPrevWallUs) / 1000000.0;

        if (wallSecondsDelta > 0.0)
        {
            sCpuUsage = (float)(100.0 * cpuSecondsDelta / wallSecondsDelta);
        }
    }

    sPrevUtime = utime;
    sPrevStime = stime;
    sPrevWallUs = wallUs;

    return sCpuUsage;
}

float SYS_GetTotalRAM()
{
    long pages = sysconf(_SC_PHYS_PAGES);
    long pageSize = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && pageSize > 0)
        return (float)((double)pages * pageSize / (1024.0 * 1024.0));
    return 0.0f;
}

float SYS_GetTotalVRAM()
{
#if API_VULKAN
    return (float)(VramAllocator::GetNumAllocatedBytes() / (1024.0 * 1024.0));
#else
    return 0.0f;
#endif
}

float SYS_GetTotalRAM1()
{
    return 0.0f;
}

float SYS_GetTotalRAM2()
{
    return 0.0f;
}

// Save Game

// mkdir -p. SYS_CreateDirectory is a single-level mkdir, and the XDG fallback
// below needs to create up to three missing components.
static bool EnsureDirPath(const std::string& path)
{
    if (path.empty() || path == "/")
        return false;

    if (DoesDirExist(path.c_str()))
        return true;

    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0)
    {
        EnsureDirPath(path.substr(0, slash));
    }

    // Re-test after mkdir: a concurrent process may have won the race.
    return SYS_CreateDirectory(path.c_str()) || DoesDirExist(path.c_str());
}

// Resolve the directory game saves live in.
//
//   1. $POLYPHASE_SAVE_DIR              — explicit override.
//   2. <projectDir>/Saves               — when the project dir is writable.
//   3. $XDG_DATA_HOME/<Project>/Saves   — else ~/.local/share/<Project>/Saves.
//
// Keeping (2) ahead of (3) is what makes this non-breaking: every existing
// install and every editor/PIE session keeps saving next to the project. The
// XDG fallback only engages when the install root is read-only, which is
// exactly the AppImage / system-wide package case. Returns "" if the project
// directory is unset, which every caller already treats as failure.
static std::string GetSaveDir()
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;

    if (projectDir == "")
        return "";

    const char* envOverride = getenv("POLYPHASE_SAVE_DIR");
    if (envOverride != nullptr && envOverride[0] != '\0')
        return std::string(envOverride);

    // Probe the project dir rather than Saves/ — Saves/ legitimately may not
    // exist yet on a first run, and we still want the legacy location then.
    if (access(projectDir.c_str(), W_OK) == 0)
        return projectDir + "Saves";

    std::string base;
    const char* xdgDataHome = getenv("XDG_DATA_HOME");

    if (xdgDataHome != nullptr && xdgDataHome[0] != '\0')
    {
        base = xdgDataHome;
    }
    else
    {
        const char* home = getenv("HOME");

        if (home == nullptr || home[0] == '\0')
        {
            // No writable project dir and no HOME. Fall back to the legacy
            // path so the failure surfaces in the existing error logs.
            return projectDir + "Saves";
        }

        base = std::string(home) + "/.local/share";
    }

    std::string projectName = GetEngineState()->mProjectName;
    if (projectName == "")
    {
        projectName = "Polyphase";
    }

    return base + "/" + projectName + "/Saves";
}

bool SYS_ReadSave(const char* saveName, Stream& outStream)
{
    bool success = false;
    std::string saveDir = GetSaveDir();

    if (saveDir != "")
    {
        if (SYS_DoesSaveExist(saveName))
        {
            std::string savePath = saveDir + "/" + saveName;
            outStream.ReadFile(savePath.c_str(), false);
            success = true;
        }
        else
        {
            LogError("Failed to read save.");
        }
    }
    else
    {
        LogError("Failed to read save. Project directory is unset.");
    }

    return success;
}

bool SYS_WriteSave(const char* saveName, Stream& stream)
{
    bool success = false;
    std::string saveDir = GetSaveDir();

    if (saveDir != "")
    {
        if (EnsureDirPath(saveDir))
        {
            std::string savePath = saveDir + "/" + saveName;
            stream.WriteFile(savePath.c_str());
            success = true;
            LogDebug("Save written: %s (%d bytes)", saveName, stream.GetSize());
        }
        else
        {
            LogError("Failed to open Saves directory: %s", saveDir.c_str());
        }
    }
    else
    {
        LogError("Failed to write save");
    }

    return success;
}

bool SYS_DoesSaveExist(const char* saveName)
{
    bool exists = false;
    std::string saveDir = GetSaveDir();

    if (saveDir != "")
    {
        std::string savePath = saveDir + "/" + saveName;

        FILE* file = fopen(savePath.c_str(), "rb");

        if (file != nullptr)
        {
            exists = true;
            fclose(file);
            file = nullptr;
        }
    }

    return exists;
}

bool SYS_DeleteSave(const char* saveName)
{
    bool success = false;
    std::string saveDir = GetSaveDir();

    if (saveDir != "")
    {
        std::string savePath = saveDir + "/" + saveName;
        SYS_RemoveFile(savePath.c_str());
        success = true;
    }

    return success;
}

void SYS_UnmountMemoryCard()
{

}

// Clipboard
void SYS_SetClipboardText(const std::string& str)
{
    sClipboardString = str;

    SystemState& system = GetEngineState()->mSystem;
    xcb_atom_t selection = InternAtom("CLIPBOARD");
    xcb_set_selection_owner(system.mXcbConnection, system.mXcbWindow, selection, XCB_CURRENT_TIME);
    xcb_flush(system.mXcbConnection);

}

std::string SYS_GetClipboardText()
{
    std::string retStr;

    if (sClipboardString != "")
    {
        // This application is controlling the clipboard already.
        retStr = sClipboardString;
        return retStr;
    }

    SystemState& system = GetEngineState()->mSystem;

    xcb_connection_t* conn = system.mXcbConnection;
    
    xcb_atom_t selection = InternAtom("CLIPBOARD");
    xcb_atom_t target    = InternAtom("STRING");
    xcb_atom_t property  = InternAtom("OCTAVETEMP");

    xcb_convert_selection(conn, system.mXcbWindow, selection, target, property, XCB_CURRENT_TIME);
    xcb_flush(conn);

    // Wait until we get the notify (or we wait a long time?)
    bool gotNotify = false;
    xcb_generic_event_t* event = nullptr;
    int numAttempts = 0;
    while (!gotNotify && numAttempts < 10)
    {
        while (event = xcb_poll_for_event(system.mXcbConnection))
        {
            if ((event->response_type & 0x7f) == XCB_SELECTION_NOTIFY)
            {
                gotNotify = true;
            }

            free(event);

            if (gotNotify)
            {
                break;
            }
        }

        numAttempts++;

        SYS_Sleep(1);
    }

    xcb_get_property_cookie_t getPropCookie = xcb_get_property(conn, 0, system.mXcbWindow, property, target, 0, UINT_MAX/4);
    xcb_get_property_reply_t* getPropReply  = xcb_get_property_reply(conn, getPropCookie, NULL);
    
    int clipboardDataSize = 0;
    char* clipboardData = nullptr;

    if(getPropReply != nullptr)
    {
        clipboardDataSize = xcb_get_property_value_length(getPropReply);
        clipboardData = new char[clipboardDataSize + 1];

        memcpy(clipboardData, xcb_get_property_value(getPropReply), clipboardDataSize);
        clipboardData[clipboardDataSize] = 0;
    }

    free(getPropReply);
    xcb_delete_property(conn, system.mXcbWindow, property);

    if (clipboardData != nullptr)
    {
        retStr = clipboardData;

        delete [] clipboardData;
        clipboardData = nullptr;
    }

    return retStr;
}

// Misc
void SYS_Log(LogSeverity severity, const char* format, va_list arg)
{
    vprintf(format, arg);
    printf("\n");
}

POLYPHASE_API void SYS_Assert(const char* exprString, const char* fileString, uint32_t lineNumber)
{
    const char* fileName = strrchr(fileString, '/') ? strrchr(fileString, '/') + 1 : fileString;
    LogError("[Assert] %s, %s, line %d", exprString, fileName, lineNumber);
    raise(SIGTRAP);
}

void SYS_Alert(const char* message)
{
    LogError("%s", message);
    raise(SIGTRAP);
}

void SYS_UpdateConsole()
{

}

int32_t SYS_GetPlatformTier()
{
    return 2;
}

void SYS_SetWindowTitle(const char* title)
{
    SystemState& system = GetEngineState()->mSystem;
    xcb_change_property(system.mXcbConnection, XCB_PROP_MODE_REPLACE,
        system.mXcbWindow, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
        strlen(title), title);
}

void SYS_SetWindowIcon(const char* iconPath)
{
}

bool SYS_DoesWindowHaveFocus()
{
    return GetEngineState()->mSystem.mWindowHasFocus;
}

void SYS_SetScreenOrientation(ScreenOrientation orientation)
{

}

ScreenOrientation SYS_GetScreenOrientation()
{
    return ScreenOrientation::Landscape;
}

void SYS_SetFullscreen(bool fullscreen)
{
    SystemState& system = GetEngineState()->mSystem;

    if (system.mFullscreen != fullscreen)
    {
        system.mFullscreen = fullscreen;

        xcb_atom_t atomState = InternAtom("_NET_WM_STATE");
        xcb_atom_t atomFullscreen = InternAtom("_NET_WM_STATE_FULLSCREEN");

        xcb_client_message_event_t ev = {0};
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.type = atomState;
        ev.window = system.mXcbWindow;
        ev.format = 32;
        ev.data.data32[0] = fullscreen ? 1 : 0;
        ev.data.data32[1] = atomFullscreen;
        ev.data.data32[2] = 0;

        xcb_send_event(system.mXcbConnection, 0, system.mXcbScreen->root, XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (char *)&ev);
        xcb_flush(system.mXcbConnection);
    }
}

bool SYS_IsFullscreen()
{
    return GetEngineState()->mSystem.mFullscreen;
}

void SYS_SetWindowRect(int32_t x, int32_t y, int32_t width, int32_t height)
{
    SystemState& system = GetEngineState()->mSystem;
    uint32_t values[] = { (uint32_t)x, (uint32_t)y, (uint32_t)width, (uint32_t)height };
    xcb_configure_window(system.mXcbConnection, system.mXcbWindow, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values);
}

void SYS_ExplorerOpenDirectory(const std::string& dirPath)
{
    std::string cmd = "xdg-open \"" + dirPath + "\" &";
    SYS_Exec(cmd.c_str());
}

void SYS_OpenFileWithDefaultApp(const std::string& filePath)
{
    std::string cmd = "xdg-open \"" + filePath + "\" &";
    SYS_Exec(cmd.c_str());
}

void SYS_GetWindowRect(int32_t& outX, int32_t& outY, int32_t& outWidth, int32_t& outHeight)
{
    SystemState& system = GetEngineState()->mSystem;
    xcb_get_geometry_reply_t* geom = xcb_get_geometry_reply(system.mXcbConnection, xcb_get_geometry(system.mXcbConnection, system.mXcbWindow), NULL);

    /* Do something with the fields of geom */

    outX = (int32_t)geom->x;
    outY = (int32_t)geom->y;
    outWidth = (int32_t)geom->width;
    outHeight = (int32_t)geom->height;

    free(geom);
    geom = nullptr;
}

bool SYS_IsWindowMaximized()
{
    // TODO: query _NET_WM_STATE for _NET_WM_STATE_MAXIMIZED_VERT/HORZ via xcb.
    return false;
}

void SYS_MaximizeWindow()
{
    // TODO: send a _NET_WM_STATE client message setting _NET_WM_STATE_MAXIMIZED_VERT
    // and _NET_WM_STATE_MAXIMIZED_HORZ via xcb. Linux users still get rect restore
    // via SYS_SetWindowRect — only the maximize state is dropped on this platform.
}

void SYS_RestoreWindow()
{
    // TODO: send _NET_WM_STATE client message clearing MAXIMIZED_VERT/HORZ.
    // Rect-based restore path already covers the un-maximize on Linux.
}

#endif
