#include <windows.h>
#include <shellapi.h>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR lpCmdLine, int) {
    WCHAR mod[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n == 0 || n >= ARRAYSIZE(mod)) {
        return 1;
    }

    WCHAR* slash = wcsrchr(mod, L'\\');
    if (!slash) {
        return 1;
    }
    *(slash + 1) = L'\0';

    std::wstring target = std::wstring(mod) + L"MacIslandDock.exe";
    std::wstring params = (lpCmdLine && lpCmdLine[0]) ? lpCmdLine : L"--shell";
    while (!params.empty() && (params.front() == L' ' || params.front() == L'\t')) {
        params.erase(params.begin());
    }
    if (params.empty()) {
        params = L"--shell";
    }

    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"open";
    sei.lpFile = target.c_str();
    sei.lpParameters = params.c_str();
    sei.lpDirectory = mod;
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        return static_cast<int>(GetLastError());
    }
    return 0;
}
