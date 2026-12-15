#if PLATFORM_WINDOWS

#include "System/System.h"
#include "System/SystemUtils.h"
#include "Graphics/Graphics.h"

#include "Engine.h"
#include "Renderer.h"
#include "Log.h"
#include "Input/Input.h"
#include "EmbeddedFile.h"

#include <direct.h>
#include <stb_image.h>
#include <chrono>
#include <psapi.h>
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")

#if API_VULKAN
#include "Graphics/Vulkan/VramAllocator.h"
#endif
#include <Shlobj.h>
#include <shellapi.h>
#include <assert.h>
#include <errno.h>

#if EDITOR
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "EditorState.h"
#include "TutorialRecorder/UiAutomation.h"
#include <sys/stat.h>
#include <string>
#include <fstream>

// Forward declare message handler from imgui_impl_win32.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif // EDITOR

#define OCT_WINDOWED_STYLE_FLAGS (WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_SYSMENU)
#define OCT_FULLSCREEN_STYLE_FLAGS (OCT_WINDOWED_STYLE_FLAGS & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU))

// MS-Windows event handling function:
// Declared in Input_Windows.cpp — sets the HID-enumeration dirty flag so the
// next INP_Update does an enum pass. Replaces the old 2s periodic enum.
extern "C" void INP_NotifyDeviceChange();

#if EDITOR
// Files dropped on the editor window via WM_DROPFILES, drained once per frame
// by SYS_DrainDroppedFiles. The Win32 message loop is single-threaded on the
// UI thread so a plain vector is safe.
static std::vector<std::string> gDroppedFiles;
#endif

LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
#if EDITOR
    // While a scripted pointer is driving the editor, the real mouse and
    // keyboard reach neither ImGui nor the engine. Escape stops the script.
    if (UiAutomation_OwnsInput())
    {
        const bool isMouse = (uMsg >= WM_MOUSEFIRST && uMsg <= WM_MOUSELAST) || uMsg == WM_MOUSELEAVE;
        const bool isKey = (uMsg >= WM_KEYFIRST && uMsg <= WM_KEYLAST);
        if (isKey && uMsg == WM_KEYDOWN && wParam == VK_ESCAPE)
        {
            UiAutomation_RequestAbort();
        }
        if (isMouse || isKey)
        {
            return 0;
        }
        if (uMsg == WM_INPUT)
        {
            return DefWindowProc(hWnd, uMsg, wParam, lParam);
        }
    }

    // ImGui lets go of every held key when it hears the window lost focus,
    // which would drop a modifier a script is holding. A script is often
    // driven while the user is in another window, so ImGui isn't told.
    const bool hideFocusLoss = (uMsg == WM_KILLFOCUS) && UiAutomation_OwnsInput();

    if (!hideFocusLoss && ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam))
        return true;
#endif

    EngineState* engineState = GetEngineState();

    switch (uMsg) {
#if EDITOR
    case WM_DROPFILES:
    {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileA(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            const UINT need = DragQueryFileA(hDrop, i, nullptr, 0);
            if (need == 0)
                continue;
            std::string path(need, '\0');
            DragQueryFileA(hDrop, i, path.data(), need + 1);
            for (char& c : path) if (c == '\\') c = '/';
            gDroppedFiles.push_back(std::move(path));
        }
        DragFinish(hDrop);
        return 0;
    }
#endif
    case WM_DEVICECHANGE:
        // Arrive / remove / generic change — just mark input as dirty. The
        // input layer does the right amount of re-enumeration on its own.
        INP_NotifyDeviceChange();
        break;
    case WM_CLOSE:
#if EDITOR
        // In Play Full Screen the editor UI is hidden and the window is running
        // the game — the X button is the natural way to end PIE, not to quit
        // the whole app. Route it to end PIE instead.
        {
            EditorState* es = GetEditorState();
            if (es != nullptr && es->mPlayInEditor && !es->mPlayInGameWindow)
            {
                es->RequestEndPlayInEditor();
                return 0;
            }
        }
#endif
        // Do not post quit message, we want the editor to handle the unsaved check.
        // So simply set the quit flag.
        //PostQuitMessage(0);
        GetEngineState()->mQuit = true;
        return 0;

    case WM_SIZE:
    {
        WORD width = LOWORD(lParam);
        WORD height = HIWORD(lParam);

        ResizeWindow(width, height);
        break;
    }
    case WM_KEYDOWN:
    {
        INP_SetKey((int32_t)wParam);
        return 0;
    }

    case WM_KEYUP:
    {
        INP_ClearKey((int32_t)wParam);
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        INP_SetMouseButton(MOUSE_LEFT);
        return 0;
    }

    case WM_RBUTTONDOWN:
    {
        INP_SetMouseButton(MOUSE_RIGHT);
        return 0;
    }

    case WM_MBUTTONDOWN:
    {
        INP_SetMouseButton(MOUSE_MIDDLE);
        return 0;
    }

    case WM_XBUTTONDOWN:
    {
        int nButton = HIWORD(wParam);

        if (nButton == 1)
        {
            INP_SetMouseButton(MOUSE_X1);
        }
        else if (nButton == 2)
        {
            INP_SetMouseButton(MOUSE_X2);
        }

        return 0;
    }

    case WM_LBUTTONUP:
    {
        INP_ClearMouseButton(MOUSE_LEFT);
        return 0;
    }

    case WM_RBUTTONUP:
    {
        INP_ClearMouseButton(MOUSE_RIGHT);
        return 0;
    }

    case WM_MBUTTONUP:
    {
        INP_ClearMouseButton(MOUSE_MIDDLE);
        return 0;
    }

    case WM_XBUTTONUP:
    {
        int nButton = HIWORD(wParam);

        if (nButton == 1)
        {
            INP_ClearMouseButton(MOUSE_X1);
        }
        else if (nButton == 2)
        {
            INP_ClearMouseButton(MOUSE_X2);
        }

        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        INP_SetScrollWheelDelta(GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA);

        return 0;
    }
    case WM_MOUSEMOVE:
    {
        int nX = LOWORD(lParam);
        int nY = HIWORD(lParam);
        INP_SetMousePosition(nX, nY);

        return 0;
    }

    case WM_INPUT:
    {
        uint8_t buffer[128];

        uint32_t bufferSize = 0;
        GetRawInputData((HRAWINPUT)lParam, RID_INPUT, NULL, &bufferSize, sizeof(RAWINPUTHEADER));

        OCT_ASSERT(bufferSize < 128);

        GetRawInputData((HRAWINPUT)lParam, RID_INPUT, buffer, &bufferSize, sizeof(RAWINPUTHEADER));

        RAWINPUT *raw = (RAWINPUT*)buffer;
        if (raw->header.dwType == RIM_TYPEMOUSE)
        {
            int32_t x = raw->data.mouse.lLastX;
            int32_t y = raw->data.mouse.lLastY;

            if (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
            {
                static int32_t prevX = x;
                static int32_t prevY = y;

                engineState->mInput.mMouseDeltaX += (x - prevX);
                engineState->mInput.mMouseDeltaY += (y - prevY);

                prevX = x;
                prevY = y;
            }
            else
            {
                engineState->mInput.mMouseDeltaX += x;
                engineState->mInput.mMouseDeltaY += y;
            }
        }

        return 0;
    }

    case WM_SYSKEYDOWN:
    {
        INP_SetKey((int32_t)wParam);
        return 0;
    }

    case WM_SYSKEYUP:
    {
        INP_ClearKey((int32_t)wParam);
        return 0;
    }

    case WM_MENUCHAR:
    {
        return (MNC_CLOSE << 16);
    }

    case WM_SETFOCUS:
    {
        engineState->mSystem.mWindowHasFocus = true;

        INP_TrapCursor(INP_IsCursorTrapped());

        return 0;
    }

    case WM_KILLFOCUS:
    {
        engineState->mSystem.mWindowHasFocus = false;
        INP_ClearAllKeys();
        INP_ClearAllMouseButtons();

        ClipCursor(nullptr);

        return 0;
    }

    //case WM_PAINT:
    //    // The validation callback calls MessageBox which can generate paint
    //    // events - don't make more Vulkan calls if we got here from the
    //    // callback
    //    if (!sEngineState.mInCallback)
    //    {
    //        if (Renderer::Get() != nullptr)
    //        {
    //            Renderer::Get()->Render();
    //        }
    //    }
    //    break;
    case WM_GETMINMAXINFO:     // set window's minimum size
        ((MINMAXINFO*)lParam)->ptMinTrackSize = engineState->mSystem.mMinSize;
        return 0;
    default:
        break;
    }
    return (DefWindowProc(hWnd, uMsg, wParam, lParam));
}

void SYS_Initialize()
{
    // Without the CoInitialize call I'm getting heap corruption??
    // Apparently this is needed for anything using COM objects??
    // I think XAudio and XInput require this.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

#if EDITOR
    // The editor frame-rate cap (Engine::Update) sleeps in 1 ms slices; at
    // Windows' default 15.6 ms scheduler period each of those would become
    // a 15 ms nap and the cap would land well under its target.
    timeBeginPeriod(1);
#endif

    // Headless builds (-headless -project ... -build <Platform>) don't have a
    // window or an ImGui context. Mirror System_Linux.cpp's early return so
    // ImGui_ImplWin32_Init below isn't called without a context.
    if (IsHeadless())
    {
        LogDebug("SYS_Initialize: Headless mode, skipping window creation");
        return;
    }

    EngineState* engineState = GetEngineState();
    HINSTANCE hInst = GetModuleHandle(NULL); // hInstance
    engineState->mSystem.mConnection = hInst;

    WNDCLASSEX win_class;

    char exeName[1024];
    GetModuleFileName(hInst, exeName, 1024);
    HICON icon = ExtractIcon(hInst, exeName, 0);

    // Check for custom project icon
    const std::string& iconPath = GetEngineConfig()->mIconPath;
    if (!iconPath.empty())
    {
        std::string fullIconPath = GetEngineState()->mProjectDirectory + iconPath;
        if (SYS_DoesFileExist(fullIconPath.c_str(), false))
        {
            HICON customIcon = (HICON)LoadImage(
                NULL,
                fullIconPath.c_str(),
                IMAGE_ICON,
                0, 0,
                LR_LOADFROMFILE | LR_DEFAULTSIZE);
            if (customIcon != NULL)
            {
                icon = customIcon;
            }
        }
    }

    // Initialize the window class structure:
    win_class.cbSize = sizeof(WNDCLASSEX);
    win_class.style = CS_HREDRAW | CS_VREDRAW;
    win_class.lpfnWndProc = WndProc;
    win_class.cbClsExtra = 0;
    win_class.cbWndExtra = 0;
    win_class.hInstance = hInst;
    win_class.hIcon = icon;
    win_class.hCursor = LoadCursor(NULL, IDC_ARROW);
    win_class.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    win_class.lpszMenuName = NULL;
    win_class.lpszClassName = engineState->mProjectName.c_str();
    win_class.hIconSm = icon;

    // Register window class:
    if (!RegisterClassEx(&win_class)) {
        // It didn't work, so try to give a useful error:
        printf("Unexpected error trying to start the application!\n");
        fflush(stdout);
        exit(1);
    }
    // Create window with the registered class:
    uint32_t winWidth = GetEngineConfig()->mWindowWidth;
    uint32_t winHeight = GetEngineConfig()->mWindowHeight;
    engineState->mWindowWidth = winWidth;
    engineState->mWindowHeight = winHeight;

    RECT wr = { 0, 0, LONG(winWidth), LONG(winHeight) };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    engineState->mSystem.mWindow = CreateWindowEx(0,
        engineState->mProjectName.c_str(), // class name
        engineState->mProjectName.c_str(), // app name
        OCT_WINDOWED_STYLE_FLAGS,
        100, 100,           // x/y coordinates
        wr.right - wr.left, // width
        wr.bottom - wr.top, // height
        NULL,               // handle to parent
        NULL,               // handle to menu
        hInst,   // hInstance
        NULL);              // no extra parameters
    if (!engineState->mSystem.mWindow)
    {
        // It didn't work, so try to give a useful error:
        LogError("Cannot create a window in which to draw!\n");
        fflush(stdout);
        exit(1);
    }
    // Window client area size must be at least 1 pixel high, to prevent crash.
    engineState->mSystem.mMinSize.x = GetSystemMetrics(SM_CXMINTRACK);
    engineState->mSystem.mMinSize.y = GetSystemMetrics(SM_CYMINTRACK) + 1;

    if (GetEngineConfig()->mFullscreen)
    {
        SYS_SetFullscreen(true);
    }

#if EDITOR
    ImGui_ImplWin32_Init(engineState->mSystem.mWindow);
    // Accept files dragged from Explorer / Finder-equivalent shells. Routes
    // through WM_DROPFILES, drained per-frame by SYS_DrainDroppedFiles.
    DragAcceptFiles(engineState->mSystem.mWindow, TRUE);
#endif
}

void SYS_Shutdown()
{
    if (IsHeadless())
    {
        return;
    }

#if EDITOR
    ImGui_ImplWin32_Shutdown();
#endif
}

void SYS_Update()
{
    if (IsHeadless())
    {
        return;
    }

    MSG     msg;
    BOOL    done = FALSE;

    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (msg.message == WM_QUIT)
        {
            GetEngineState()->mQuit = true;
        }
        else
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }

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
    ImGui_ImplWin32_NewFrame();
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

    // VFS shim: check if this path was embedded into the exe via the
    // {asset}.meta `embed: true` flag at packaging time. On hit, copy the
    // embedded byte array into a malloc'd buffer so SYS_ReleaseFileData's
    // free() works without a special case.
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
    // Try executable directory first (most reliable for development)
    std::string polyphaseEXE = SYS_GetExecutablePath();
    size_t lastSlash = polyphaseEXE.find_last_of("\\/");
    std::string exeDir = polyphaseEXE.substr(0, lastSlash + 1);

    // Check if we're running from the Polyphase engine directory
    // by looking for Engine/Source which always exists in development
    if (SYS_DoesFileExist((exeDir + "Engine/Source/Engine/Engine.h").c_str(), false))
    {
        return exeDir;
    }

    // Check current directory
    std::string currentDir = SYS_GetCurrentDirectoryPath();
    if (SYS_DoesFileExist((currentDir + "Engine/Source/Engine/Engine.h").c_str(), false))
    {
        return currentDir;
    }

    // Check for Polyphase subdirectory (installed layout)
    if (SYS_DoesFileExist((currentDir + "Polyphase/imgui.ini").c_str(), false))
    {
        return currentDir + "Polyphase/";
    }

    // Fallback to executable directory
    return exeDir;
}
std::string SYS_GetExecutablePath()
{
    char path[MAX_PATH_SIZE] = {};
    GetModuleFileName(NULL, path, MAX_PATH_SIZE);
    return std::string(path);
}

std::string SYS_GetCurrentDirectoryPath()
{
    char path[MAX_PATH_SIZE] = {};
    _getcwd(path, MAX_PATH_SIZE);
    return std::string(path) + "/";
}

std::string SYS_GetAbsolutePath(const std::string& relativePath)
{
    char absPath[MAX_PATH_SIZE];
    GetFullPathName(relativePath.c_str(), MAX_PATH_SIZE, absPath, nullptr);
    return absPath;
}


std::string SYS_GetFileName(const std::string& path)
{
    char fileName[MAX_PATH_SIZE];
    _splitpath_s(
        path.c_str(),
        nullptr, 0,
        nullptr, 0,
        fileName, MAX_PATH_SIZE,
        nullptr, 0);
    return std::string(fileName);
    
}

void SYS_SetWorkingDirectory(const std::string& dirPath)
{
    _chdir(dirPath.c_str());
}

bool SYS_CreateDirectory(const char* dirPath)
{
    int32_t ret = _mkdir(dirPath);

    // EEXIST is never actionable -- nearly every caller uses this as "ensure
    // it exists" and ignores the return. Anything else is worth surfacing,
    // but only with the path attached; a bare strerror string is
    // unidentifiable in the log.
    if (ret < 0 && errno != EEXIST)
    {
        LogWarning("_mkdir failed for '%s': %s", dirPath, strerror(errno));
    }

    return (ret == 0);
}

void SYS_RemoveDirectory(const char* dirPath)
{
    std::string path = dirPath;
    for (uint32_t i = 0; i < path.length(); ++i)
    {
        if (path[i] == '/')
        {
            path[i] = '\\';
        }
    }
    // check if path includes a space, if so wrap in quotes
    std::string quotedPath = "\"" + path + "\"";
    std::string cmd = "rmdir /s /q " + quotedPath;
    SYS_Exec(cmd.c_str());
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

    std::string dirString = dirPath + "*";
    outDirEntry.mFindHandle = FindFirstFile(dirString.c_str(), &outDirEntry.mFindData);
    if (outDirEntry.mFindHandle == INVALID_HANDLE_VALUE)
    {
        // Directory doesn't exist or is empty — not an error, caller checks mValid.
        return;
    }

    // Init first DirEntry
    memcpy(outDirEntry.mFilename, outDirEntry.mFindData.cFileName, MAX_PATH_SIZE);
    outDirEntry.mDirectory = outDirEntry.mFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    outDirEntry.mValid = true;
}

void SYS_IterateDirectory(DirEntry& dirEntry)
{
    if (FindNextFile(dirEntry.mFindHandle, &dirEntry.mFindData))
    {
        memcpy(dirEntry.mFilename, dirEntry.mFindData.cFileName, MAX_PATH_SIZE);
        dirEntry.mDirectory = dirEntry.mFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        dirEntry.mValid = true;
    }
    else
    {
        dirEntry.mValid = false;
    }
}

void SYS_CloseDirectory(DirEntry& dirEntry)
{
    FindClose(dirEntry.mFindHandle);
    dirEntry.mFindHandle = nullptr;
}

void SYS_DrainDroppedFiles(std::vector<std::string>& outPaths)
{
#if EDITOR
    if (gDroppedFiles.empty())
        return;
    if (outPaths.empty())
    {
        outPaths = std::move(gDroppedFiles);
    }
    else
    {
        for (std::string& p : gDroppedFiles)
            outPaths.push_back(std::move(p));
    }
    gDroppedFiles.clear();
#else
    (void)outPaths;
#endif
}

std::vector<std::string> SYS_OpenFileDialog()
{
    std::vector<std::string> retPaths;

    OPENFILENAME ofn; // common dialog box structure
    char szFile[1024 * 16]; // buffer for file name
    HWND hwnd = GetActiveWindow(); // owner window

    // Initialize OPENFILENAME
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = szFile;
    // Set lpstrFile[0] to '\0' so that GetOpenFileName does not 
    // use the contents of szFile to initialize itself.
    ofn.lpstrFile[0] = '\0';
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrFilter = nullptr;
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = NULL;
    ofn.nMaxFileTitle = 0;
    ofn.lpstrInitialDir = NULL;
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

    // Display the Open dialog box. 
    if (GetOpenFileName(&ofn) != 0)
    {
        // First string contains directory path
        char* str = ofn.lpstrFile;
        std::string firstStr = str;
        str += (firstStr.length() + 1);

        if (*str != '\0')
        {
            std::string dirStr = firstStr;

            // There are multiple files. First string was dir name.
            while (*str)
            {
                std::string fileStr = str;
                str += (fileStr.length() + 1);

                fileStr = dirStr + "/" + fileStr;
                retPaths.push_back(fileStr);
            }
        }
        else
        {
            // There was only one file
            retPaths.push_back(firstStr);
        }
    }

    // Convert backslash to forward slashes.
    for (uint32_t i = 0; i < retPaths.size(); ++i)
    {
        std::string& retPath = retPaths[i];
        for (uint32_t i = 0; i < retPath.size(); ++i)
        {
            if (retPath[i] == '\\')
            {
                retPath[i] = '/';
            }
        }
    }

    return retPaths;
}

std::string SYS_SaveFileDialog()
{
    std::string retPath = "";

    OPENFILENAME ofn; // common dialog box structure
    char szFile[260]; // buffer for file name
    HWND hwnd = GetActiveWindow(); // owner window

    // Initialize OPENFILENAME
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = szFile;
    // Set lpstrFile[0] to '\0' so that GetOpenFileName does not 
    // use the contents of szFile to initialize itself.
    ofn.lpstrFile[0] = '\0';
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrFilter = nullptr;
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = NULL;
    ofn.nMaxFileTitle = 0;
    ofn.lpstrInitialDir = NULL;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;

    if (GetSaveFileName(&ofn) != 0)
    {
        retPath = ofn.lpstrFile;
    }

    // Convert backslash to forward slashes.
    for (uint32_t i = 0; i < retPath.size(); ++i)
    {
        if (retPath[i] == '\\')
        {
            retPath[i] = '/';
        }
    }

    return retPath;
}

static int CALLBACK BrowseCallbackProc(HWND hwnd, UINT uMsg, LPARAM lParam, LPARAM lpData)
{
    if (uMsg == BFFM_INITIALIZED)
    {
        std::string tmp = (const char *)lpData;
        LogDebug("path: %s", tmp.c_str());
        SendMessage(hwnd, BFFM_SETSELECTION, TRUE, lpData);
    }

    return 0;
}

std::string SYS_SelectFolderDialog()
{
    std::string retString = "";
    IFileDialog* fileDialog = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fileDialog));

    if (SUCCEEDED(hr))
    {
        hr = fileDialog->SetOptions(FOS_PICKFOLDERS);

        if (SUCCEEDED(hr))
        {
            hr = fileDialog->Show(NULL);

            if (SUCCEEDED(hr))
            {
                IShellItem *selectedShellItem;
                hr = fileDialog->GetResult(&selectedShellItem);

                if (SUCCEEDED(hr))
                {
                    PWSTR wName;
                    hr = selectedShellItem->GetDisplayName(SIGDN_FILESYSPATH, &wName);

                    if (SUCCEEDED(hr))
                    {
                        std::wstring wideString = wName;
                        for (uint32_t i = 0; i < wideString.length(); ++i)
                        {
                            char ansiChar = (char) wideString.at(i);
                            retString.push_back(ansiChar);
                        }

                        CoTaskMemFree(wName);
                    }

                    selectedShellItem->Release();
                }
            }
        }

        fileDialog->Release();
    }

    return retString;
}


// Threads
ThreadObject* SYS_CreateThread(ThreadFuncFP func, void* arg)
{
    ThreadObject* retThread = new ThreadObject();

    *retThread = CreateThread(
        NULL,                   // default security attributes
        0,                      // use default stack size  
        func,                   // thread function name
        arg,                    // argument to thread function 
        0,                      // use default creation flags 
        nullptr);               // returns the thread identifier 

    if (*retThread == 0)
    {
        LogError("Failed to create Thread");
    }

    return retThread;
}

void SYS_JoinThread(ThreadObject* thread)
{
    WaitForSingleObject(*thread, INFINITE);
}

void SYS_DestroyThread(ThreadObject* thread)
{
    CloseHandle(*thread);
    delete thread;
}

MutexObject* SYS_CreateMutex()
{
    MutexObject* retMutex = new MutexObject();

    *retMutex = CreateMutex(
        NULL,              // default security attributes
        FALSE,             // initially not owned
        NULL);             // unnamed mutex

    if (*retMutex == 0)
    {
        LogError("Failed to create Mutex");
    }

    return retMutex;
}

bool SYS_CopyDirectoryRecursive(const std::string& sourceDir,
                                const std::string& destDir)
{
    std::string source = sourceDir;
    std::string dest = destDir;

    for (char& c : source) if (c == '/') c = '\\';
    for (char& c : dest)   if (c == '/') c = '\\';

    std::string cmd =
        "xcopy \"" + source + "\\*\" \"" + dest + "\\\" /E /I /Y /Q";

    SYS_Exec(cmd.c_str());
	return true;
}


void SYS_CopyDirectory(const char* sourceDir, const char* destDir)
{
    std::string source = sourceDir;
    std::string dest = destDir;
    for (uint32_t i = 0; i < source.length(); ++i)
    {
        if (source[i] == '/')
        {
            source[i] = '\\';
        }
    }
    for (uint32_t i = 0; i < dest.length(); ++i)
    {
        if (dest[i] == '/')
        {
            dest[i] = '\\';
        }
    }
    std::string cmd = std::string("xcopy \"") + source + "\" \"" + dest + "\" /E /I /Y";
    SYS_Exec(cmd.c_str());
}

bool SYS_CopyFile(const char* sourcePath, const char* destPath)
{
    std::string source = sourcePath;
    std::string dest = destPath;
    for (uint32_t i = 0; i < source.length(); ++i)
    {
        if (source[i] == '/')
        {
            source[i] = '\\';
        }
    }
    for (uint32_t i = 0; i < dest.length(); ++i)
    {
        if (dest[i] == '/')
        {
            dest[i] = '\\';
        }
    }
    std::string cmd = std::string("copy \"") + source + "\" \"" + dest + "\" /Y";
    SYS_Exec(cmd.c_str());

    // `copy` is a CMD intrinsic and its exit code doesn't reliably surface, so
    // confirm success by checking the destination actually exists afterwards.
    struct stat info;
    return (stat(destPath, &info) == 0) && !(info.st_mode & S_IFDIR);
}

bool SYS_MoveDirectory(const char* sourceDir, const char* destDir)
{
    std::string source = sourceDir;
    std::string dest = destDir;
    for (uint32_t i = 0; i < source.length(); ++i)
    {
        if (source[i] == '/')
        {
            source[i] = '\\';
        }
    }
    for (uint32_t i = 0; i < dest.length(); ++i)
    {
        if (dest[i] == '/')
        {
            dest[i] = '\\';
        }
    }
    std::string cmd = std::string("move \"") + source + "\" \"" + dest + "\"";
    return SYS_ExecFull(cmd.c_str(), nullptr, nullptr, nullptr);
}

void SYS_MoveFile(const char* sourcePath, const char* destPath)
{
    std::string source = sourcePath;
    std::string dest = destPath;
    for (uint32_t i = 0; i < source.length(); ++i)
    {
        if (source[i] == '/')
        {
            source[i] = '\\';
        }
    }
    for (uint32_t i = 0; i < dest.length(); ++i)
    {
        if (dest[i] == '/')
        {
            dest[i] = '\\';
        }
    }
    std::string cmd = std::string("move \"") + source + "\" \"" + dest + "\"";
    SYS_Exec(cmd.c_str());
}

void SYS_LockMutex(MutexObject* mutex)
{
    DWORD dwWaitResult = WaitForSingleObject(
        *mutex,      // handle to mutex
        INFINITE);  // no time-out interval

    OCT_UNUSED(dwWaitResult);
}

void SYS_UnlockMutex(MutexObject* mutex)
{
    if (!ReleaseMutex(*mutex))
    {
        LogError("Error releasing mutex");
    }
}

void SYS_DestroyMutex(MutexObject* mutex)
{
    CloseHandle(*mutex);
    delete mutex;
}

void SYS_Sleep(uint32_t milliseconds)
{
    Sleep(milliseconds);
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

    // taskkill /F /IM <name>  — synchronous. Exit code 0 = killed, 128 = no
    // match. We treat both as a successful no-op outcome for callers (the
    // observable post-state is "no process by that name is running"), but
    // only return true when something was actually terminated so callers
    // that want diagnostic logging can distinguish.
    std::string cmd = std::string("taskkill /F /IM \"") + processName + "\" >nul 2>&1";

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

    // Build mutable cmdline: argv0 must be the executable path (quoted in
    // case of spaces) followed by any user args verbatim.
    std::string cmdLine;
    cmdLine.reserve(strlen(exePath) + (args ? strlen(args) : 0) + 4);
    cmdLine.push_back('"');
    cmdLine.append(exePath);
    cmdLine.push_back('"');
    if (args && *args)
    {
        cmdLine.push_back(' ');
        cmdLine.append(args);
    }

    STARTUPINFOA si = {};
    si.cb = sizeof(si);

    PROCESS_INFORMATION pi = {};

    // DETACHED_PROCESS: no console inheritance.
    // CREATE_NEW_PROCESS_GROUP: independent Ctrl+C group from the parent.
    // CREATE_BREAKAWAY_FROM_JOB: critical — the parent (editor) belongs to
    //   the editor's Job Object with KILL_ON_JOB_CLOSE; without breakaway the
    //   new editor instance would die the moment the current editor exits,
    //   defeating the whole point of the restart-with-cleanup flow.
    DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB;

    BOOL ok = CreateProcessA(
        nullptr,
        &cmdLine[0],
        nullptr, nullptr,
        FALSE,        // bInheritHandles — must be FALSE; new editor must not inherit pipes.
        flags,
        nullptr, nullptr,
        &si, &pi);

    if (!ok)
    {
        // Retry without breakaway if the parent's Job forbids it. Better to
        // have the new editor die with the old one than to fail to launch.
        DWORD gle = GetLastError();
        if (gle == ERROR_ACCESS_DENIED)
        {
            flags &= ~CREATE_BREAKAWAY_FROM_JOB;
            ok = CreateProcessA(
                nullptr,
                &cmdLine[0],
                nullptr, nullptr,
                FALSE,
                flags,
                nullptr, nullptr,
                &si, &pi);
        }
    }

    if (!ok)
    {
        LogError("SYS_SpawnDetachedExecutable failed (gle=%lu) for: %s", GetLastError(), cmdLine.c_str());
        return false;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Memory
void* SYS_AlignedMalloc(uint32_t size, uint32_t alignment)
{
    return _aligned_malloc(size, alignment);
}

void SYS_AlignedFree(void* pointer)
{
    OCT_ASSERT(pointer != nullptr);
    _aligned_free(pointer);
}

std::vector<MemoryStat> SYS_GetMemoryStats()
{
    std::vector<MemoryStat> stats;

    HANDLE procHandle = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS counters;
    GetProcessMemoryInfo(procHandle, &counters, sizeof(PROCESS_MEMORY_COUNTERS));
    
    {
        MemoryStat stat;
        stat.mName = "Main";
        stat.mBytesFree = 0;
        stat.mBytesAllocated = counters.WorkingSetSize;
        stats.push_back(stat);
    }

    return stats;
}

float SYS_GetRAMUsage()
{
    HANDLE procHandle = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS counters;
    GetProcessMemoryInfo(procHandle, &counters, sizeof(PROCESS_MEMORY_COUNTERS));
    return (float)(counters.WorkingSetSize / (1024.0 * 1024.0));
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
    static ULONGLONG sPrevCpuTime = 0;
    static uint64_t sPrevWallUs = 0;
    static float sCpuUsage = 0.0f;

    FILETIME ftCreation, ftExit, ftKernel, ftUser;
    if (!GetProcessTimes(GetCurrentProcess(), &ftCreation, &ftExit, &ftKernel, &ftUser))
        return sCpuUsage;

    ULARGE_INTEGER kernel, user;
    kernel.LowPart = ftKernel.dwLowDateTime;
    kernel.HighPart = ftKernel.dwHighDateTime;
    user.LowPart = ftUser.dwLowDateTime;
    user.HighPart = ftUser.dwHighDateTime;

    // Combined CPU time in 100ns intervals
    ULONGLONG curCpuTime = kernel.QuadPart + user.QuadPart;
    uint64_t curWallUs = SYS_GetTimeMicroseconds();

    if (sPrevWallUs != 0)
    {
        double cpuSeconds = (double)(curCpuTime - sPrevCpuTime) / 10000000.0;
        double wallSeconds = (double)(curWallUs - sPrevWallUs) / 1000000.0;

        if (wallSeconds > 0.001)
        {
            sCpuUsage = (float)(cpuSeconds / wallSeconds * 100.0);
        }
    }

    sPrevCpuTime = curCpuTime;
    sPrevWallUs = curWallUs;

    return sCpuUsage;
}

float SYS_GetTotalRAM()
{
    MEMORYSTATUSEX memInfo;
    memInfo.dwLength = sizeof(MEMORYSTATUSEX);
    GlobalMemoryStatusEx(&memInfo);
    return (float)(memInfo.ullTotalPhys / (1024.0 * 1024.0));
}

float SYS_GetTotalVRAM()
{
#if API_VULKAN
    // Report allocated as best estimate; no total query without DXGI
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
bool SYS_ReadSave(const char* saveName, Stream& outStream)
{
    bool success = false;
    if (GetEngineState()->mProjectDirectory != "")
    {
        if (SYS_DoesSaveExist(saveName))
        {
            std::string savePath = GetEngineState()->mProjectDirectory + "Saves/" + saveName;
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

    if (GetEngineState()->mProjectDirectory != "")
    {
        std::string saveDir = GetEngineState()->mProjectDirectory + "Saves";
        bool saveDirExists = DoesDirExist(saveDir.c_str());

        if (!saveDirExists)
        {
            saveDirExists = SYS_CreateDirectory(saveDir.c_str());
        }

        if (saveDirExists)
        {
            std::string savePath = saveDir + "/" + saveName;
            stream.WriteFile(savePath.c_str());
            success = true;
            LogDebug("Save written: %s (%d bytes)", saveName, stream.GetSize());
        }
        else
        {
            LogError("Failed to open Saves directory");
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

    if (GetEngineState()->mProjectDirectory != "")
    {
        std::string savePath = GetEngineState()->mProjectDirectory + "Saves/" + saveName;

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

    if (GetEngineState()->mProjectDirectory != "")
    {
        std::string savePath = GetEngineState()->mProjectDirectory + "Saves/" + saveName;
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
    SystemState& system = GetEngineState()->mSystem;

    if (!OpenClipboard(system.mWindow))
    {
        LogError("Failed to open clipboard.");
        return;
    }

    EmptyClipboard();

    HGLOBAL hglb = GlobalAlloc(GMEM_MOVEABLE, str.size() + 1);
    if (hglb == nullptr)
    {
        CloseClipboard();
        LogError("Failed to allocate clipboard data.");
        return;
    }

    char* copyStr = (char*) GlobalLock(hglb);
    memcpy(copyStr, str.data(), str.size());
    copyStr[(int32_t)str.size()] = 0;
    GlobalUnlock(hglb);

    SetClipboardData(CF_TEXT, hglb);

    CloseClipboard();
}

std::string SYS_GetClipboardText()
{
    std::string retStr;

    SystemState& system = GetEngineState()->mSystem;

    if (!IsClipboardFormatAvailable(CF_TEXT))
    {
        return retStr;
    }

    if (!OpenClipboard(system.mWindow))
    {
        LogError("Failed to open clipboard.");
        return retStr;
    }

    HGLOBAL hglb = GetClipboardData(CF_TEXT);
    if (hglb != nullptr)
    {
        char* srcStr = (char*) GlobalLock(hglb);
        if (srcStr != nullptr)
        {
            retStr = srcStr;
            GlobalUnlock(hglb);
        }
    }

    CloseClipboard();

    return retStr;
}

// Misc

void SYS_Log(LogSeverity severity, const char* format, va_list arg)
{
    vprintf(format, arg);
    printf("\n");

    // Also print to visual studio
    char msg[1024];
    vsnprintf(msg, 1024, format, arg);
    OutputDebugString(msg);
    OutputDebugString("\n");
}

POLYPHASE_API void SYS_Assert(const char* exprString, const char* fileString, uint32_t lineNumber)
{
    const char* fileName = strrchr(fileString, '\\') ? strrchr(fileString, '\\') + 1 : fileString;
    LogError("[Assert] %s, %s, line %d", exprString, fileName, lineNumber);

    if (IsDebuggerPresent())
    {
        DebugBreak();
    }
}

void SYS_Alert(const char* message)
{
    LogError("%s", message);

    if (IsDebuggerPresent())
    {
        DebugBreak();
    }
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
    SetWindowText(GetEngineState()->mSystem.mWindow, title);
}

void SYS_SetWindowIcon(const char* iconPath)
{
    HWND hwnd = GetEngineState()->mSystem.mWindow;
    if (hwnd == NULL)
    {
        return;
    }

    if (iconPath == nullptr || iconPath[0] == '\0')
    {
        // Reset to default (extract from executable)
        HINSTANCE hInst = GetModuleHandle(NULL);
        char exeName[1024];
        GetModuleFileName(hInst, exeName, 1024);
        HICON defaultIcon = ExtractIcon(hInst, exeName, 0);
        if (defaultIcon != NULL)
        {
            SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)defaultIcon);
            SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)defaultIcon);
        }
        return;
    }

    HICON icon = (HICON)LoadImage(
        NULL,
        iconPath,
        IMAGE_ICON,
        0, 0,
        LR_LOADFROMFILE | LR_DEFAULTSIZE);

    if (icon == NULL)
    {
        // Not a .ico: the project icon may be a PNG (packaging converts it for the exe).
        int w = 0, h = 0, comps = 0;
        unsigned char* rgba = stbi_load(iconPath, &w, &h, &comps, 4);
        if (rgba != nullptr)
        {
            BITMAPV5HEADER bi = {};
            bi.bV5Size = sizeof(bi);
            bi.bV5Width = w;
            bi.bV5Height = -h; // top-down
            bi.bV5Planes = 1;
            bi.bV5BitCount = 32;
            bi.bV5Compression = BI_BITFIELDS;
            bi.bV5RedMask = 0x00FF0000;
            bi.bV5GreenMask = 0x0000FF00;
            bi.bV5BlueMask = 0x000000FF;
            bi.bV5AlphaMask = 0xFF000000;

            void* bits = nullptr;
            HDC dc = GetDC(NULL);
            HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
            ReleaseDC(NULL, dc);
            HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL);
            if (color != NULL && mask != NULL && bits != nullptr)
            {
                uint8_t* dst = (uint8_t*)bits;
                for (int i = 0; i < w * h; ++i)
                {
                    dst[i * 4 + 0] = rgba[i * 4 + 2];
                    dst[i * 4 + 1] = rgba[i * 4 + 1];
                    dst[i * 4 + 2] = rgba[i * 4 + 0];
                    dst[i * 4 + 3] = rgba[i * 4 + 3];
                }
                ICONINFO ii = {};
                ii.fIcon = TRUE;
                ii.hbmColor = color;
                ii.hbmMask = mask;
                icon = CreateIconIndirect(&ii);
            }
            if (color != NULL) DeleteObject(color);
            if (mask != NULL) DeleteObject(mask);
            stbi_image_free(rgba);
        }
    }

    if (icon != NULL)
    {
        SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    }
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
    static int sSavedX = 0;
    static int sSavedY = 0;
    static int sSavedWidth = 0;
    static int sSavedHeight = 0;
    static int sSavedClientWidth = 0;
    static int sSavedClientHeight = 0;

    SystemState& system = GetEngineState()->mSystem;
    if (system.mFullscreen != fullscreen)
    {
        system.mFullscreen = fullscreen;

        if (fullscreen)
        {
            // First, save the windowed pos and size so we can restore it to the correct location.
            RECT winRect;
            GetWindowRect(system.mWindow, &winRect);

            sSavedX = winRect.left;
            sSavedY = winRect.top;
            sSavedWidth = winRect.right - winRect.left;
            sSavedHeight = winRect.bottom - winRect.top;
            sSavedClientWidth = GetEngineState()->mWindowWidth;
            sSavedClientHeight = GetEngineState()->mWindowHeight;

            int width = GetSystemMetrics(SM_CXSCREEN);
            int height = GetSystemMetrics(SM_CYSCREEN);

            SetWindowLong(system.mWindow, GWL_STYLE, OCT_FULLSCREEN_STYLE_FLAGS);
            SetWindowPos(system.mWindow, HWND_TOP, 0, 0, width, height, 0);
            ResizeWindow(width, height);
        }
        else
        {
            SetWindowLong(system.mWindow, GWL_STYLE, OCT_WINDOWED_STYLE_FLAGS);
            SetWindowPos(system.mWindow, HWND_TOP, sSavedX, sSavedY, sSavedWidth, sSavedHeight, 0);
            ResizeWindow(sSavedClientWidth, sSavedClientHeight);
        }
    }
}

bool SYS_IsFullscreen()
{
    return GetEngineState()->mSystem.mFullscreen;
}

void SYS_SetWindowRect(int32_t x, int32_t y, int32_t width, int32_t height)
{
    if (!SYS_IsFullscreen())
    {
        SystemState& system = GetEngineState()->mSystem;

        SetWindowPos(system.mWindow, HWND_TOP, x, y, width, height, 0);
    }
}

void SYS_GetWindowRect(int32_t& outX, int32_t& outY, int32_t& outWidth, int32_t& outHeight)
{
    SystemState& system = GetEngineState()->mSystem;

    // When the window is maximized, GetWindowRect returns the maximized rect — useless
    // for "restore on next launch" since the OS will re-maximize from saved state and
    // we want the underlying restored size. GetWindowPlacement.rcNormalPosition gives
    // the un-maximized rect even while currently maximized.
    WINDOWPLACEMENT placement = {};
    placement.length = sizeof(placement);
    if (GetWindowPlacement(system.mWindow, &placement))
    {
        outX = placement.rcNormalPosition.left;
        outY = placement.rcNormalPosition.top;
        outWidth = placement.rcNormalPosition.right - placement.rcNormalPosition.left;
        outHeight = placement.rcNormalPosition.bottom - placement.rcNormalPosition.top;
        return;
    }

    RECT winRect;
    GetWindowRect(system.mWindow, &winRect);

    outX = winRect.left;
    outY = winRect.top;
    outWidth = winRect.right - winRect.left;
    outHeight = winRect.bottom - winRect.top;
}

bool SYS_IsWindowMaximized()
{
    SystemState& system = GetEngineState()->mSystem;
    return system.mWindow != nullptr && IsZoomed(system.mWindow) != 0;
}

void SYS_MaximizeWindow()
{
    SystemState& system = GetEngineState()->mSystem;
    if (system.mWindow != nullptr)
    {
        ShowWindow(system.mWindow, SW_MAXIMIZE);
    }
}

void SYS_RestoreWindow()
{
    SystemState& system = GetEngineState()->mSystem;
    if (system.mWindow != nullptr && IsZoomed(system.mWindow) != 0)
    {
        // SW_RESTORE clears WS_MAXIMIZE and synchronously dispatches WM_SIZE
        // through our WndProc, so GetEngineState()->mWindowWidth/mWindowHeight
        // are updated before this call returns.
        ShowWindow(system.mWindow, SW_RESTORE);
    }
}

void SYS_ExplorerOpenDirectory(const std::string& dirPath)
{
    ShellExecute(NULL, "open", dirPath.c_str(), NULL, NULL, SW_SHOWDEFAULT);
}

void SYS_OpenFileWithDefaultApp(const std::string& filePath)
{
    ShellExecute(NULL, "open", filePath.c_str(), NULL, NULL, SW_SHOWDEFAULT);
}

#endif