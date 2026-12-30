#include "install_engine.h"

#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <cstdio>

namespace macinstall {
namespace {

constexpr PCWSTR kWinlogonKey = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
constexpr PCWSTR kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr PCWSTR kPersonalizeKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

bool FileExistsW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ReadRegStringHKCU(PCWSTR subKey, PCWSTR valueName) {
    DWORD sz = 0, type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, subKey, valueName, RRF_RT_REG_SZ, &type, nullptr, &sz) != ERROR_SUCCESS ||
        sz < sizeof(WCHAR)) {
        return {};
    }
    std::wstring buf(sz / sizeof(WCHAR), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, subKey, valueName, RRF_RT_REG_SZ, &type, buf.data(), &sz) != ERROR_SUCCESS) {
        return {};
    }
    buf.resize(wcsnlen(buf.c_str(), buf.size()));
    return buf;
}

void DeleteRegValueHKCU(PCWSTR subKey, PCWSTR valueName) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS) {
        RegDeleteValueW(hk, valueName);
        RegCloseKey(hk);
    }
}

bool SetRegStringHKCU(PCWSTR subKey, PCWSTR valueName, const std::wstring& val) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((val.size() + 1) * sizeof(WCHAR));
    LSTATUS st = RegSetValueExW(hk, valueName, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(val.c_str()), bytes);
    RegCloseKey(hk);
    return st == ERROR_SUCCESS;
}

bool IsProcessRunningW(PCWSTR exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

std::wstring GetPowerShellExe() {
    WCHAR sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    return std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}

bool ContainsInsensitive(const std::wstring& hay, PCWSTR needle) {
    if (hay.empty() || !needle || !needle[0]) return false;
    std::wstring h = hay;
    std::wstring n = needle;
    CharLowerBuffW(h.data(), static_cast<DWORD>(h.size()));
    CharLowerBuffW(n.data(), static_cast<DWORD>(n.size()));
    return h.find(n) != std::wstring::npos;
}

}  // namespace

std::wstring GetProgramFilesInstallDir() {
    PWSTR pf = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)) && pf) {
        std::wstring d = std::wstring(pf) + L"\\MacIslandDock";
        CoTaskMemFree(pf);
        return d;
    }
    return L"C:\\Program Files\\MacIslandDock";
}

std::wstring GetExeDirectory() {
    WCHAR mod[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (!n || n >= ARRAYSIZE(mod)) return {};
    std::wstring p(mod, n);
    size_t sl = p.find_last_of(L"\\/");
    return (sl == std::wstring::npos) ? p : p.substr(0, sl);
}

bool IsInstalledInProgramFiles() {
    return FileExistsW(GetProgramFilesInstallDir() + L"\\MacIslandDock.exe");
}

InstallMode DetectCurrentInstallMode() {
    const std::wstring wl = ReadRegStringHKCU(kWinlogonKey, L"Shell");
    if (ContainsInsensitive(wl, L"MacIslandLauncher") || ContainsInsensitive(wl, L"MacIslandDock")) {
        return InstallMode::Shell;
    }
    const std::wstring run = ReadRegStringHKCU(kRunKey, L"MacIslandDock");
    if (!run.empty() && ContainsInsensitive(run, L"MacIslandDock")) {
        return InstallMode::App;
    }
    return InstallMode::None;
}

bool IsWindowsTransparencyDisabled() {
    DWORD val = 1, sz = sizeof(val), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKey, L"EnableTransparency",
                     RRF_RT_REG_DWORD, &type, &val, &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

bool EnableWindowsTransparencyNow() {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kPersonalizeKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD one = 1;
    LSTATUS st = RegSetValueExW(hk, L"EnableTransparency", 0, REG_DWORD,
                                reinterpret_cast<const BYTE*>(&one), sizeof(one));
    RegCloseKey(hk);
    if (st != ERROR_SUCCESS) return false;
    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                        SMTO_ABORTIFHUNG, 500, &res);
    return true;
}

bool FindInstallScript(const std::wstring& baseDir, std::wstring& outScript) {
    outScript.clear();
    const std::wstring c1 = baseDir + L"\\scripts\\install_uiaccess.ps1";
    const std::wstring c2 = baseDir + L"\\install_uiaccess.ps1";
    if (FileExistsW(c1)) { outScript = c1; return true; }
    if (FileExistsW(c2)) { outScript = c2; return true; }
    return false;
}

bool FindUninstallScript(const std::wstring& baseDir, std::wstring& outScript) {
    outScript.clear();
    const std::wstring c1 = baseDir + L"\\scripts\\uninstall.ps1";
    const std::wstring c2 = baseDir + L"\\uninstall.ps1";
    if (FileExistsW(c1)) { outScript = c1; return true; }
    if (FileExistsW(c2)) { outScript = c2; return true; }
    return false;
}

bool HasLocalPackageBinaries(const std::wstring& dir) {
    std::wstring script;
    if (!FindInstallScript(dir, script)) return false;
    const bool hasRoot = FileExistsW(dir + L"\\MacIslandDock_uiaccess.exe") ||
                         FileExistsW(dir + L"\\MacIslandDock.exe");
    const bool hasBuild = FileExistsW(dir + L"\\build\\MacIslandDock_uiaccess.exe") ||
                          FileExistsW(dir + L"\\build\\MacIslandDock.exe");
    return hasRoot || hasBuild;
}

bool SwitchInstallMode(InstallMode mode, std::wstring& outErr) {
    outErr.clear();
    const std::wstring pfDir = GetProgramFilesInstallDir();
    const std::wstring dockExe = pfDir + L"\\MacIslandDock.exe";
    const std::wstring launcherExe = pfDir + L"\\MacIslandLauncher.exe";
    if (mode == InstallMode::None) {
        DeleteRegValueHKCU(kWinlogonKey, L"Shell");
        DeleteRegValueHKCU(kRunKey, L"MacIslandDock");
        return true;
    }
    if (!FileExistsW(dockExe)) {
        outErr = L"IslandShell is not installed in Program Files.";
        return false;
    }
    if (mode == InstallMode::App) {
        DeleteRegValueHKCU(kWinlogonKey, L"Shell");
        if (!SetRegStringHKCU(kRunKey, L"MacIslandDock", L"\"" + dockExe + L"\" --hide-taskbar")) {
            outErr = L"Could not update Run registry key.";
            return false;
        }
        return true;
    }
    DeleteRegValueHKCU(kRunKey, L"MacIslandDock");
    const std::wstring target = FileExistsW(launcherExe) ? launcherExe : dockExe;
    if (!SetRegStringHKCU(kWinlogonKey, L"Shell", L"\"" + target + L"\" --shell")) {
        outErr = L"Could not update Winlogon\\Shell registry key.";
        return false;
    }
    return true;
}

bool LaunchInstalledMode(const std::wstring& installDir, InstallMode mode, std::wstring& outErr) {
    outErr.clear();
    if (mode == InstallMode::App) {
        const std::wstring dockExe = installDir + L"\\MacIslandDock.exe";
        if (FileExistsW(dockExe)) {
            std::wstring cmd = L"\"" + dockExe + L"\" --hide-taskbar";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(dockExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                               0, nullptr, installDir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                return true;
            }
        }
        outErr = L"Could not launch MacIslandDock.exe.";
        return false;
    }
    const std::wstring launcher = installDir + L"\\MacIslandLauncher.exe";
    if (FileExistsW(launcher)) {
        std::wstring cmd = L"\"" + launcher + L"\" --shell --no-startup";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(launcher.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                           0, nullptr, installDir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }
    WCHAR winDir[MAX_PATH]{};
    GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir));
    const std::wstring exp = std::wstring(winDir) + L"\\explorer.exe";
    ShellExecuteW(nullptr, L"open", exp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
}

bool RunInstallFromPackage(const std::wstring& pkgDir,
                           InstallMode mode,
                           bool registerFinder,
                           bool enableTransparency,
                           std::wstring& outErr) {
    outErr.clear();
    std::wstring psScript;
    if (!FindInstallScript(pkgDir, psScript)) {
        outErr = L"Missing scripts\\install_uiaccess.ps1 in package.";
        return false;
    }

    const std::wstring modeStr = (mode == InstallMode::App) ? L"app" : L"shell";
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + psScript +
                          L"\" -SkipBuild -Mode " + modeStr;
    if (enableTransparency) params += L" -EnableTransparency";
    if (registerFinder) params += L" -RegisterDefaultFinder";

    const std::wstring psExe = GetPowerShellExe();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = psExe.c_str();
    sei.lpParameters = params.c_str();
    sei.lpDirectory = pkgDir.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        outErr = L"Installation cancelled or Administrator permission denied.";
        return false;
    }

    WaitForSingleObject(sei.hProcess, 180000);
    DWORD ec = 1;
    GetExitCodeProcess(sei.hProcess, &ec);
    CloseHandle(sei.hProcess);
    if (ec != 0) {
        WCHAR buf[96]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"Installer failed (exit code %lu).", static_cast<unsigned long>(ec));
        outErr = buf;
        return false;
    }
    return true;
}

bool RunUninstall(const std::wstring& baseDir, std::wstring& outErr) {
    outErr.clear();
    // Always restore stock Winlogon\Shell and Run keys first (safe even if elevated step is declined).
    std::wstring ign;
    SwitchInstallMode(InstallMode::None, ign);

    std::wstring psScript;
    if (FindUninstallScript(baseDir, psScript)) {
        const std::wstring psExe = GetPowerShellExe();
        std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + psScript + L"\"";
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = psExe.c_str();
        sei.lpParameters = params.c_str();
        sei.lpDirectory = baseDir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei) || !sei.hProcess) {
            outErr = L"Uninstall cancelled or Administrator permission denied (registry restored to stock Windows).";
            return false;
        }
        WaitForSingleObject(sei.hProcess, 120000);
        DWORD ec = 1;
        GetExitCodeProcess(sei.hProcess, &ec);
        CloseHandle(sei.hProcess);
        if (ec != 0) {
            WCHAR buf[96]{};
            std::swprintf(buf, ARRAYSIZE(buf), L"Uninstaller failed (exit code %lu).", static_cast<unsigned long>(ec));
            outErr = buf;
            return false;
        }
        return true;
    }

    // Fallback when Setup.exe is run standalone without scripts\uninstall.ps1
    const std::wstring pfDir = GetProgramFilesInstallDir();
    if (IsInstalledInProgramFiles() || IsProcessRunningW(L"MacIslandDock.exe")) {
        const std::wstring psExe = GetPowerShellExe();
        std::wstring cmd =
            L"-NoProfile -ExecutionPolicy Bypass -Command \""
            L"Get-Process MacIslandDock,MacIslandLauncher,MacFinder,MacActivityMonitor,MacTerminal,MacSnip,MacUpdater -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue; "
            L"Start-Sleep -Milliseconds 400; "
            L"Remove-Item -LiteralPath '" + pfDir + L"' -Recurse -Force -ErrorAction SilentlyContinue\"";
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = psExe.c_str();
        sei.lpParameters = cmd.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei) || !sei.hProcess) {
            outErr = L"Could not elevate to remove Program Files folder (registry restored to stock Windows).";
            return false;
        }
        WaitForSingleObject(sei.hProcess, 60000);
        CloseHandle(sei.hProcess);
    }
    return true;
}

}  // namespace macinstall
