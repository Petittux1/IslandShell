#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "windhawk_shim.h"
#include "hyper_mouse.h"
#include "island_core.h"
#include "launch_as_user.h"
#include "standalone_dock.h"
#include "shell_host.h"
#include "updater/updater_core.h"
#include "window_animator.h"
#include "shared_shell_gpu.h"

namespace {

constexpr PCWSTR kSingleInstanceMutex = L"Local\\MacIslandDockStandalone_SingleInstance";
constexpr PCWSTR kSupervisorMutex = L"Local\\MacIslandDock_Supervisor";
constexpr PCWSTR kStopSupervisorEvent = L"Local\\MacIslandDock_StopSupervisor";
constexpr PCWSTR kCtrlClassName = L"MacIslandDock_Control";
constexpr UINT WM_APP_QUERY_TRAY_COUNT = WM_APP + 205;
std::atomic<bool> g_cleanExiting{false};

void LogCrashLine(const std::wstring& line) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return;
    }
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\crash.log";

    FILE* f = _wfopen(path.c_str(), L"a, ccs=UTF-8");
    if (!f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(f, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] %ls\n",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
             line.c_str());
    fclose(f);
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    if (g_cleanExiting.load(std::memory_order_acquire)) {
        TerminateProcess(GetCurrentProcess(), 0);
    }
    DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    HMODULE mod = nullptr;
    unsigned long long rva = 0;
    if (addr && GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(addr), &mod) &&
        mod) {
        rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    }
    WCHAR buf[224]{};
    swprintf_s(buf, L"Unhandled exception code=0x%08X addr=0x%p rva=0x%llX",
               static_cast<unsigned>(code), addr, rva);
    LogCrashLine(buf);
    void* frames[16]{};
    const USHORT n = RtlCaptureStackBackTrace(1, 16, frames, nullptr);
    for (USHORT i = 0; i < n; ++i) {
        HMODULE fm = nullptr;
        if (frames[i] && GetModuleHandleExW(
                             GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(frames[i]), &fm) &&
            fm) {
            WCHAR fpath[MAX_PATH]{};
            GetModuleFileNameW(fm, fpath, MAX_PATH);
            const WCHAR* base = wcsrchr(fpath, L'\\');
            base = base ? base + 1 : fpath;
            WCHAR fl[288]{};
            swprintf_s(fl, L"  frame %u: %s+0x%llX", static_cast<unsigned>(i), base,
                       static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i]) -
                                                       reinterpret_cast<uintptr_t>(fm)));
            LogCrashLine(fl);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

int RunSupervisor(bool noStartup, bool noDock, bool enableLog) {
    HANDLE hSupMutex = CreateMutexW(nullptr, TRUE, kSupervisorMutex);
    if (!hSupMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hSupMutex) CloseHandle(hSupMutex);
        return 0;
    }

    HANDLE hStopEvt = CreateEventW(nullptr, TRUE, FALSE, kStopSupervisorEvent);
    if (!hStopEvt) {
        CloseHandle(hSupMutex);
        return 1;
    }
    ResetEvent(hStopEvt);

    WCHAR selfPath[MAX_PATH * 2]{};
    if (!GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath))) {
        CloseHandle(hStopEvt);
        CloseHandle(hSupMutex);
        return 1;
    }

    std::vector<ULONGLONG> recentCrashes;
    bool firstLaunch = true;

    for (;;) {
        if (WaitForSingleObject(hStopEvt, 0) == WAIT_OBJECT_0) {
            break;
        }

        std::wstring childArgs = L"--shell --supervised-child";
        if (!firstLaunch || noStartup) childArgs += L" --no-startup";
        if (noDock) childArgs += L" --no-dock";
        if (enableLog) childArgs += L" --log";
        firstLaunch = false;

        std::wstring cmd = std::wstring(L"\"") + selfPath + L"\" " + childArgs;

        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        HANDLE hChildProc = nullptr;
        HANDLE hChildThread = nullptr;
        if (CreateProcessW(selfPath, cmd.data(), nullptr, nullptr, FALSE,
                           CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi)) {
            hChildProc = pi.hProcess;
            hChildThread = pi.hThread;
        } else if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
            SHELLEXECUTEINFOW sei{sizeof(sei)};
            sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            sei.lpVerb = L"open";
            sei.lpFile = selfPath;
            sei.lpParameters = childArgs.c_str();
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                hChildProc = sei.hProcess;
            }
        }
        if (!hChildProc) {
            LogCrashLine(L"Supervisor failed to spawn child process");
            break;
        }

        HANDLE waitHandles[2] = {hChildProc, hStopEvt};
        DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0 + 1) {
            WaitForSingleObject(hChildProc, 5000);
            if (hChildThread) CloseHandle(hChildThread);
            CloseHandle(hChildProc);
            break;
        }

        DWORD exitCode = 0;
        GetExitCodeProcess(hChildProc, &exitCode);
        if (hChildThread) CloseHandle(hChildThread);
        CloseHandle(hChildProc);

        if (exitCode == 0) {
            break;
        }

        WCHAR msg[160]{};
        swprintf_s(msg, L"Shell child exited unexpectedly (exit=0x%08X), restarting...",
                   static_cast<unsigned>(exitCode));
        LogCrashLine(msg);

        ULONGLONG now = GetTickCount64();
        recentCrashes.push_back(now);
        std::erase_if(recentCrashes, [now](ULONGLONG t) { return (now - t) > 60000ULL; });
        if (recentCrashes.size() >= 5) {
            LogCrashLine(L"Too many crashes in 60s (>=5); launching explorer.exe fallback.");
            ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
            CloseHandle(hStopEvt);
            CloseHandle(hSupMutex);
            return 1;
        }

        if (WaitForSingleObject(hStopEvt, 400) == WAIT_OBJECT_0) {
            break;
        }
    }

    CloseHandle(hStopEvt);
    CloseHandle(hSupMutex);
    return 0;
}

ShellHost* g_activeShell = nullptr;
StandaloneDock* g_activeDock = nullptr;

// Quit from the Dock in Shell mode would leave a bare desktop: bring Explorer back.
// Explorer only starts as the desktop shell while Winlogon\Shell names it, so
// the HKCU value is pointed at it for the launch, then put back.
// It is started with the user's normal token (see launch_as_user.h).
void RelaunchExplorerShell() {
    if (FindWindowW(L"Shell_TrayWnd", nullptr)) return;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", 0,
                        nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return;
    }
    BYTE old[2048]{};
    DWORD size = sizeof(old), type = 0;
    const LSTATUS had = RegQueryValueExW(key, L"Shell", nullptr, &type, old, &size);
    if (had != ERROR_SUCCESS && had != ERROR_FILE_NOT_FOUND) {  // unreadable: don't overwrite it
        RegCloseKey(key);
        return;
    }
    static const wchar_t kExplorer[] = L"explorer.exe";
    RegSetValueExW(key, L"Shell", 0, REG_SZ, reinterpret_cast<const BYTE*>(kExplorer), sizeof(kExplorer));
    wchar_t path[MAX_PATH]{};
    GetWindowsDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\explorer.exe");
    PROCESS_INFORMATION pi{};
    if (LaunchAsShellUser(path, 0, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        for (int i = 0; i < 100 && !FindWindowW(L"Shell_TrayWnd", nullptr); i++) Sleep(100);
    }
    if (had == ERROR_SUCCESS) RegSetValueExW(key, L"Shell", 0, type, old, size);
    else RegDeleteValueW(key, L"Shell");
    RegCloseKey(key);
}
void CleanupAtExit() {
    if (g_activeDock) {
        g_activeDock->Stop();
    }
    if (g_activeShell) {
        g_activeShell->Stop();
    }
    hypermouse::StopHyperMouseProcess();
}

LRESULT CALLBACK ControlWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_APP_QUERY_TRAY_COUNT:
            return static_cast<LRESULT>(StandaloneIslandGetTrayIconCount());
        case WM_CLOSE:
        case WM_ENDSESSION:
            PostQuitMessage(0);
            return 0;
        case WM_DISPLAYCHANGE:
            if (g_activeDock) {
                g_activeDock->OnDisplayChange();
            }
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icce{sizeof(icce), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icce);

    bool shellMode = false;
    bool hideTaskbar = false;
    bool noDock = false;
    bool noStartup = false;
    bool enableLog = false;
    bool quitExisting = false;
    bool supervisedChild = false;
    bool noSupervise = false;
    bool hyperMouseMode = false;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"--shell") == 0) shellMode = true;
            else if (_wcsicmp(argv[i], L"--hide-taskbar") == 0) hideTaskbar = true;
            else if (_wcsicmp(argv[i], L"--no-dock") == 0) noDock = true;
            else if (_wcsicmp(argv[i], L"--no-startup") == 0) noStartup = true;
            else if (_wcsicmp(argv[i], L"--log") == 0) enableLog = true;
            else if (_wcsicmp(argv[i], L"--quit") == 0) quitExisting = true;
            else if (_wcsicmp(argv[i], L"--supervised-child") == 0) supervisedChild = true;
            else if (_wcsicmp(argv[i], L"--no-supervise") == 0) noSupervise = true;
            else if (_wcsicmp(argv[i], L"--hypermouse") == 0) hyperMouseMode = true;
        }
        LocalFree(argv);
    }

    if (hyperMouseMode) {
        return hypermouse::RunHyperMouseProcess();
    }

    if (quitExisting) {
        hypermouse::StopHyperMouseProcess();
        if (HANDLE hStop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopSupervisorEvent)) {
            SetEvent(hStop);
            CloseHandle(hStop);
        }
        HWND prev = nullptr;
        while (HWND ctrl = FindWindowExW(HWND_MESSAGE, prev, kCtrlClassName, nullptr)) {
            PostMessageW(ctrl, WM_CLOSE, 0, 0);
            prev = ctrl;
        }
        return 0;
    }

    if (shellMode && !supervisedChild && !noSupervise) {
        return RunSupervisor(noStartup, noDock, enableLog);
    }

    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    SetUnhandledExceptionFilter(CrashFilter);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    OleInitialize(nullptr);
    WhShim_Init(enableLog);
    WhShim_MigrateFromWindhawkIfNeeded();

    WNDCLASSEXW ctrlWc{sizeof(ctrlWc)};
    ctrlWc.lpfnWndProc = ControlWndProc;
    ctrlWc.hInstance = hInstance;
    ctrlWc.lpszClassName = kCtrlClassName;
    RegisterClassExW(&ctrlWc);
    HWND hCtrl = CreateWindowExW(0, kCtrlClassName, L"MacIslandDockControl",
                                 WS_OVERLAPPED, 0, 0, 0, 0, HWND_MESSAGE,
                                 nullptr, hInstance, nullptr);

    std::atexit(CleanupAtExit);

    ShellHost shell;
    g_activeShell = &shell;
    shell.Start(shellMode, hideTaskbar);

    StandaloneIslandInit();

    StandaloneDock dock;
    if (!noDock) {
        g_activeDock = &dock;
        dock.SetShellMode(shellMode);
        dock.Start();
        shell.SetOnStartKey([&dock]() { dock.OnStartKeyPressed(); });
        GlobalWindowAnimator().SetDockIconProvider(
            [&dock](HWND hwnd, RECT* rc) { return dock.GetIconScreenRectForHwnd(hwnd, rc); });
    }

    if (shellMode && !noStartup) {
        shell.LaunchStartupAppsAsync();
    }
    hypermouse::SyncHyperMouseProcess();

    if (macupdater::ShouldRunQuietAutoCheck()) {
        std::thread([]() {
            for (int i = 0; i < 30 && !g_cleanExiting.load(std::memory_order_acquire); i++) {
                Sleep(500);
            }
            if (!g_cleanExiting.load(std::memory_order_acquire)) {
                macupdater::LaunchMacUpdater(L"--check-quiet");
            }
        }).detach();
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_cleanExiting.store(true, std::memory_order_release);
    GlobalWindowAnimator().SetDockIconProvider({});
    if (!noDock) {
        dock.Stop();
        g_activeDock = nullptr;
    }
    shell.Stop();
    g_activeShell = nullptr;
    // After shell.Stop(): our Shell_TrayWnd must be gone before Explorer looks for one.
    if (shellMode && dock.UserQuit()) RelaunchExplorerShell();
    StandaloneIslandUninit();
    ResetSharedShellGpu();

    if (hCtrl) DestroyWindow(hCtrl);
    WhShim_Shutdown();
    OleUninitialize();
    CloseHandle(hMutex);
    hypermouse::StopHyperMouseProcess();  // atexit never runs past TerminateProcess
    // Avoid MinGW static libc++abi/libunwind teardown crash in scan_eh_tab on clean exit
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
