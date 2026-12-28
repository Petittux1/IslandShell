#include "terminal_window.h"

#include <ole2.h>
#include <shellapi.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    macui::EnableMacDarkModeForApp();

    std::wstring cwd;
    macterm::ShellKind shell = macterm::ShellKind::PowerShell5;
    bool explicitShell = false;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"--cwd") == 0 && i + 1 < argc) {
                cwd = argv[++i];
            } else if (_wcsicmp(argv[i], L"--shell") == 0 && i + 1 < argc) {
                std::wstring s = argv[++i];
                explicitShell = true;
                if (_wcsicmp(s.c_str(), L"pwsh") == 0 || _wcsicmp(s.c_str(), L"pwsh7") == 0) {
                    shell = macterm::ShellKind::PowerShell7;
                } else if (_wcsicmp(s.c_str(), L"cmd") == 0) {
                    shell = macterm::ShellKind::Cmd;
                } else {
                    shell = macterm::ShellKind::PowerShell5;
                }
            }
        }
        LocalFree(argv);
    }

    macterm::MacTerminalWindow win;
    if (!win.Create(cwd, shell, explicitShell)) {
        OleUninitialize();
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    OleUninitialize();
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
