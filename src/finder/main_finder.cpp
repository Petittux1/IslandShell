#include "finder_window.h"
#include "finder_default_fm.h"
#include "finder_drive.h"
#include "../mac_ui_theme.h"

#include <commctrl.h>
#include <ole2.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <cwctype>
#include <string>

namespace {

LONG WINAPI FinderCrashFilter(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        PWSTR local = nullptr;
        std::wstring logPath = L"finder_crash.log";
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) {
            std::wstring dir = std::wstring(local) + L"\\MacIslandDock";
            CreateDirectoryW(dir.c_str(), nullptr);
            logPath = dir + L"\\finder_crash.log";
            CoTaskMemFree(local);
        }

        WCHAR modName[MAX_PATH] = L"<unknown>";
        uintptr_t rva = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        HMODULE hMod = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<PCWSTR>(ep->ExceptionRecord->ExceptionAddress),
                &hMod) &&
            hMod) {
            GetModuleFileNameW(hMod, modName, ARRAYSIZE(modName));
            rva -= reinterpret_cast<uintptr_t>(hMod);
        }

        FILE* fp = _wfopen(logPath.c_str(), L"a+, ccs=UTF-8");
        if (fp) {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            fwprintf(fp, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] code=0x%08lX mod=%s +0x%llX\n",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                     ep->ExceptionRecord->ExceptionCode, modName,
                     static_cast<unsigned long long>(rva));
            fclose(fp);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

std::wstring UnquoteTrim(std::wstring s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'"')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'"')) {
        s.pop_back();
    }
    return s;
}

void ParseInitialLaunchTarget(std::wstring& outDir, std::wstring& outSelectName,
                              std::wstring& testCtxPath, bool& outForwardedToExplorer,
                              int& outCliExitCode) {
    outDir = finder::kPathThisPc;
    outSelectName.clear();
    testCtxPath.clear();
    outForwardedToExplorer = false;
    outCliExitCode = -1;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;

    if (argc >= 2) {
        if (_wcsicmp(argv[1], L"--register-default") == 0) {
            WCHAR exePath[MAX_PATH * 2]{};
            GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
            outCliExitCode = finder::RegisterDefaultFileManager(exePath) ? 0 : 1;
            LocalFree(argv);
            return;
        }
        if (_wcsicmp(argv[1], L"--unregister-default") == 0) {
            outCliExitCode = finder::UnregisterDefaultFileManager() ? 0 : 1;
            LocalFree(argv);
            return;
        }
        if (_wcsicmp(argv[1], L"--status-default") == 0) {
            outCliExitCode = finder::IsDefaultFileManagerRegistered() ? 0 : 1;
            LocalFree(argv);
            return;
        }
        if (_wcsicmp(argv[1], L"--format-drive") == 0 && argc >= 3) {
            outCliExitCode = finder::RunElevatedFormatDriveCli(argv[2]);
            LocalFree(argv);
            return;
        }
        if (_wcsicmp(argv[1], L"--rename-drive") == 0 && argc >= 3) {
            outCliExitCode = finder::RunElevatedRenameDriveCli(argv[2], argc >= 4 ? argv[3] : L"");
            LocalFree(argv);
            return;
        }
    }

    if (argc >= 3 && _wcsicmp(argv[1], L"--test-ctxmenu") == 0) {
        testCtxPath = UnquoteTrim(argv[2]);
        LocalFree(argv);
        return;
    }

    std::wstring rawArg;
    for (int i = 1; i < argc; i++) {
        if (i > 1) rawArg.push_back(L' ');
        rawArg += argv[i];
    }
    std::wstring arg1 = (argc >= 2) ? argv[1] : L"";
    LocalFree(argv);

    if (arg1.empty()) return;

    std::wstring trimmed = UnquoteTrim(rawArg);
    std::wstring lowTrimmed = trimmed;
    for (auto& ch : lowTrimmed) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    size_t selPos = lowTrimmed.find(L"/select,");
    if (selPos != std::wstring::npos) {
        std::wstring target = UnquoteTrim(trimmed.substr(selPos + 8));
        if (!target.empty()) {
            size_t sep = target.find_last_of(L"\\/");
            if (sep != std::wstring::npos) {
                outDir = (sep == 2 && target[1] == L':') ? target.substr(0, 3) : target.substr(0, sep);
                outSelectName = target.substr(sep + 1);
            }
        }
        return;
    }

    std::wstring single = UnquoteTrim(arg1);
    if (_wcsicmp(single.c_str(), L"shell:RecycleBinFolder") == 0 ||
        _wcsicmp(single.c_str(), L"::{645FF040-5081-101B-9F08-00AA002F954E}") == 0) {
        outDir = finder::kPathRecycleBin;
        return;
    }
    if (_wcsicmp(single.c_str(), L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}") == 0 ||
        _wcsicmp(single.c_str(), L"shell:MyComputerFolder") == 0) {
        outDir = finder::kPathThisPc;
        return;
    }
    if (finder::ShouldForwardVirtualArgToExplorer(single)) {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", trimmed.c_str(), nullptr, SW_SHOWNORMAL);
        outForwardedToExplorer = true;
        return;
    }

    DWORD attr = GetFileAttributesW(single.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            outDir = single;
        } else {
            size_t sep = single.find_last_of(L"\\/");
            if (sep != std::wstring::npos) {
                outDir = (sep == 2 && single[1] == L':') ? single.substr(0, 3) : single.substr(0, sep);
                outSelectName = single.substr(sep + 1);
            }
        }
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetUnhandledExceptionFilter(FinderCrashFilter);
    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    macui::EnableMacDarkModeForApp();

    std::wstring initialDir;
    std::wstring selectName;
    std::wstring testCtxPath;
    bool forwarded = false;
    int cliExitCode = -1;
    ParseInitialLaunchTarget(initialDir, selectName, testCtxPath, forwarded, cliExitCode);

    if (cliExitCode >= 0) {
        OleUninitialize();
        return cliExitCode;
    }
    if (forwarded) {
        OleUninitialize();
        return 0;
    }

    if (!testCtxPath.empty()) {
        bool ok = finder::TestNativeShellContextMenu(testCtxPath);
        OleUninitialize();
        return ok ? 0 : 2;
    }

    finder::MacFinderWindow win;
    if (!win.Create(initialDir, selectName)) {
        OleUninitialize();
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (win.HandleAccelerator(msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    OleUninitialize();
    return static_cast<int>(msg.wParam);
}
