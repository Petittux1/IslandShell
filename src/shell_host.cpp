#include "shell_host.h"
#include "island_core.h"
#include "mac_gradient_theme.h"
#include "mac_i18n.h"
#include "shell_context_actions.h"
#include "windhawk_shim.h"
#include "window_animator.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <propsys.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {

constexpr int kVolSourceKbLL = 1;
constexpr int kVolSourceHidRaw = 2;
constexpr int kVolSourceAppCmd = 3;

using PfnHidPGetUsages = LONG(WINAPI*)(int reportType, USHORT usagePage, USHORT linkCollection,
                                       PUSHORT usageList, PULONG usageLength,
                                       PVOID preparsedData, PCHAR report, ULONG reportLength);

ShellHost* g_shellHost = nullptr;
std::atomic<bool> g_altTabSwitching{false};

constexpr UINT_PTR kTrayBroadcastTimerId = 1;
constexpr UINT_PTR kWallpaperReloadTimerId = 2;
constexpr UINT_PTR kWallpaperFollowupTimerId = 3;
constexpr UINT_PTR kDisplaySyncTimerId = 4;
constexpr UINT_PTR kDisplaySyncFollowupTimerId = 5;
constexpr UINT_PTR kGameLaunchFocusTimerId = 6;
constexpr UINT WM_APP_OPEN_START = WM_APP + 211;
constexpr UINT WM_APP_ALTTAB_STEP = WM_APP + 212;
constexpr UINT WM_APP_ALTTAB_DONE = WM_APP + 213;
constexpr UINT WM_APP_ALTTAB_CLOSE = WM_APP + 214;
constexpr UINT WM_APP_OPEN_RUN = WM_APP + 215;
constexpr UINT WM_APP_OPEN_EXPLORER = WM_APP + 216;
constexpr UINT WM_APP_OPEN_SETTINGS = WM_APP + 217;
constexpr UINT WM_APP_TOGGLE_DESKTOP = WM_APP + 218;
constexpr UINT WM_APP_OPEN_SNIP = WM_APP + 219;
constexpr UINT WM_APP_CYCLE_LANG = WM_APP + 220;
constexpr UINT WM_APP_VOLUME_KEY = WM_APP + 221;
constexpr UINT WM_APP_SYNC_WALLPAPER = WM_APP + 222;
constexpr UINT WM_APP_OPEN_MONITOR = WM_APP + 223;
constexpr UINT WM_APP_RELOAD_WALLPAPER = WM_APP + 224;
constexpr UINT WM_APP_PREPARE_CLOSE_ANIM = WM_APP + 225;
constexpr UINT WM_APP_WIN_SNAP = WM_APP + 226;
constexpr UINT WM_APP_MINIMIZE_ALL = WM_APP + 227;
constexpr UINT WM_APP_GAME_LAUNCH_FOCUS = WM_APP + 228;

bool IsWallpaperSettingChange(WPARAM wParam, LPARAM lParam) {
    if (wParam == SPI_SETDESKWALLPAPER) return true;
    if (wParam != 0) return false;
    if (!lParam) return true;
    PCWSTR section = reinterpret_cast<PCWSTR>(lParam);
    return _wcsicmp(section, L"Control Panel\\Desktop") == 0 ||
           _wcsicmp(section, L"Control Panel\\Colors") == 0 ||
           _wcsicmp(section, L"WindowsThemeElement") == 0 ||
           _wcsicmp(section, L"ImmersiveColorSet") == 0;
}

COLORREF ParseDesktopBgColor() {
    WCHAR buf[64]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Background",
                     RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS && buf[0]) {
        int r = 18, g = 20, b = 26;
        if (swscanf_s(buf, L"%d %d %d", &r, &g, &b) == 3) {
            return RGB(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
        }
    }
    return RGB(18, 20, 26);
}

int ParseRegIntString(HKEY root, PCWSTR subkey, PCWSTR name, int fallback) {
    WCHAR buf[32]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(root, subkey, name, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS && buf[0]) {
        return _wtoi(buf);
    }
    return fallback;
}

void ResolveActiveWallpaperState(
    std::wstring& wpPathOut,
    FILETIME& mtimeOut,
    ULONGLONG& sizeOut,
    int& styleOut,
    int& tileOut,
    COLORREF& bgColorOut,
    bool& solidOnlyOut) {
    wpPathOut.clear();
    mtimeOut = {};
    sizeOut = 0;
    bgColorOut = ParseDesktopBgColor();
    styleOut = ParseRegIntString(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallpaperStyle", 10);
    tileOut = ParseRegIntString(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"TileWallpaper", 0);
    solidOnlyOut = false;

    WCHAR regPath[MAX_PATH * 4]{};
    DWORD sz = sizeof(regPath);
    LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallPaper",
                              RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, regPath, &sz);
    if (st == ERROR_SUCCESS) {
        if (!regPath[0]) {
            solidOnlyOut = true;
            return;
        }
        DWORD attr = GetFileAttributesW(regPath);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            wpPathOut = regPath;
        }
    }

    if (wpPathOut.empty()) {
        PWSTR appData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
            std::wstring transcoded = std::wstring(appData) + L"\\Microsoft\\Windows\\Themes\\TranscodedWallpaper";
            CoTaskMemFree(appData);
            DWORD attr = GetFileAttributesW(transcoded.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                wpPathOut = std::move(transcoded);
            }
        }
    }

    if (!wpPathOut.empty()) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(wpPathOut.c_str(), GetFileExInfoStandard, &fad)) {
            mtimeOut = fad.ftLastWriteTime;
            sizeOut = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }
    }
}

void LaunchSiblingOrFallback(PCWSTR siblingExe, PCWSTR args, PCWSTR fallbackExe, PCWSTR fallbackArgs) {
    WCHAR mod[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n > 0 && n < ARRAYSIZE(mod)) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            *(slash + 1) = L'\0';
            std::wstring cand = std::wstring(mod) + siblingExe;
            if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring cmd = L"\"" + cand + L"\"";
                if (args && args[0]) {
                    cmd += L" ";
                    cmd += args;
                }
                STARTUPINFOW si{sizeof(si)};
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(cand.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_DEFAULT_ERROR_MODE, nullptr, mod, &si, &pi)) {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                    return;
                }
                ShellExecuteW(nullptr, L"open", cand.c_str(), args, mod, SW_SHOWNORMAL);
                return;
            }
        }
    }
    ShellExecuteW(nullptr, L"open", fallbackExe, fallbackArgs, nullptr, SW_SHOWNORMAL);
}

void SendDummyKey() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0xE8;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0xE8;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void SendWinTapRelease(DWORD winVk) {
    INPUT inputs[3]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0xE8;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0xE8;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = static_cast<WORD>(winVk);
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(3, inputs, sizeof(INPUT));
}

bool IsProcessRunningByName(PCWSTR exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{sizeof(pe)};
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

void KeepDialogInsideMonitor(HWND hWnd) {
    if (!hWnd || !IsWindowVisible(hWnd) || IsIconic(hWnd) || IsZoomed(hWnd)) return;
    if (GetAncestor(hWnd, GA_ROOT) != hWnd) return;
    LONG_PTR ex = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return;
    if ((GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return;

    WCHAR cls[64]{};
    GetClassNameW(hWnd, cls, ARRAYSIZE(cls));
    if (_wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return;
    }

    RECT r{};
    if (!GetWindowRect(hWnd, &r) || r.right <= r.left || r.bottom <= r.top) return;
    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONULL);
    if (!mon) return;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;

    const RECT& a = mi.rcWork;
    int w = r.right - r.left;
    int h = r.bottom - r.top;
    if (w > (a.right - a.left) || h > (a.bottom - a.top)) return;

    int nx = std::clamp(static_cast<int>(r.left), static_cast<int>(a.left), static_cast<int>(a.right - w));
    int ny = std::clamp(static_cast<int>(r.top), static_cast<int>(a.top), static_cast<int>(a.bottom - h));
    if (nx != r.left || ny != r.top) {
        SetWindowPos(hWnd, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

bool IsNewlyLaunchedFullscreenGame(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd) || !IsWindowVisible(hWnd) || IsIconic(hWnd)) return false;
    if (GetAncestor(hWnd, GA_ROOT) != hWnd) return false;
    if (GetWindow(hWnd, GW_OWNER) != nullptr) return false;
    const LONG_PTR ex = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) return false;

    WCHAR cls[64]{};
    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls))) return false;
    if (_wcsicmp(cls, L"Progman") == 0 ||
        _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        _wcsicmp(cls, L"IslandWindow") == 0 ||
        wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return false;
    }

    if (_wcsicmp(cls, L"RiotWindowClass") == 0) return true;

    const LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    if ((style & WS_POPUP) == 0 || (style & WS_CAPTION) == WS_CAPTION) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    RECT rc{};
    if (!GetWindowRect(hWnd, &rc)) return false;
    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!mon || !GetMonitorInfoW(mon, &mi)) return false;
    return rc.left <= mi.rcMonitor.left + 2 &&
           rc.top <= mi.rcMonitor.top + 2 &&
           rc.right >= mi.rcMonitor.right - 2 &&
           rc.bottom >= mi.rcMonitor.bottom - 2;
}

bool IsStartupEntryDisabled(HKEY root, PCWSTR approvedSubkey, DWORD samFlags, PCWSTR valueName) {
    if (!valueName || !valueName[0]) return false;
    std::wstring path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";
    path += approvedSubkey;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | samFlags, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    BYTE buf[64]{};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    bool disabled = false;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, buf, &sz) == ERROR_SUCCESS &&
        type == REG_BINARY && sz >= 1 && (buf[0] & 1) != 0) {
        disabled = true;
    }
    RegCloseKey(hKey);
    return disabled;
}

void SplitCommandFallback(const std::wstring& s, std::wstring& file, std::wstring& params) {
    if (s.empty()) return;
    if (s[0] == L'"') {
        size_t q2 = s.find(L'"', 1);
        if (q2 != std::wstring::npos) {
            file = s.substr(1, q2 - 1);
            if (q2 + 1 < s.size()) params = s.substr(q2 + 1);
        } else {
            file = s;
        }
        return;
    }
    if (GetFileAttributesW(s.c_str()) != INVALID_FILE_ATTRIBUTES) {
        file = s;
        return;
    }
    // Scan known executable/shortcut extension boundaries before falling back to first space
    std::wstring lower = s;
    for (auto& ch : lower) ch = static_cast<WCHAR>(towlower(ch));
    for (PCWSTR ext : {L".exe ", L".cmd ", L".bat ", L".lnk "}) {
        size_t pos = lower.find(ext);
        if (pos != std::wstring::npos) {
            size_t split = pos + wcslen(ext) - 1;
            file = s.substr(0, split);
            params = s.substr(split + 1);
            return;
        }
    }
    size_t sp = s.find(L' ');
    if (sp != std::wstring::npos) {
        file = s.substr(0, sp);
        params = s.substr(sp + 1);
    } else {
        file = s;
    }
}

void ExecuteShellTarget(PCWSTR cmdLine) {
    if (!cmdLine || !cmdLine[0]) return;
    WCHAR buf[2048]{};
    ExpandEnvironmentStringsW(cmdLine, buf, ARRAYSIZE(buf));
    std::wstring s = buf;
    size_t first = s.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return;
    size_t last = s.find_last_not_of(L" \t");
    s = s.substr(first, last - first + 1);

    // Let CreateProcessW handle both quoted and unquoted paths containing spaces natively
    std::wstring mutableCmd = s;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                       CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return;
    }

    std::wstring file, params;
    SplitCommandFallback(s, file, params);
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_ASYNCOK;
    sei.lpVerb = L"open";
    sei.lpFile = file.c_str();
    sei.lpParameters = params.empty() ? nullptr : params.c_str();
    sei.nShow = SW_SHOWDEFAULT;
    ShellExecuteExW(&sei);
}

void RunRegistryRunKey(HKEY root, PCWSTR subkey, PCWSTR approvedSubkey, DWORD samFlags) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | samFlags, &hKey) != ERROR_SUCCESS) {
        return;
    }
    DWORD count = 0, maxName = 0, maxData = 0;
    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                         &count, &maxName, &maxData, nullptr, nullptr) == ERROR_SUCCESS) {
        std::vector<WCHAR> name(maxName + 2);
        std::vector<BYTE> data(maxData + 4);
        for (DWORD i = 0; i < count; i++) {
            DWORD nl = static_cast<DWORD>(name.size());
            DWORD dl = static_cast<DWORD>(data.size());
            DWORD type = 0;
            if (RegEnumValueW(hKey, i, name.data(), &nl, nullptr, &type, data.data(), &dl) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ) && dl >= sizeof(WCHAR)) {
                if (IsStartupEntryDisabled(root, approvedSubkey, samFlags, name.data())) {
                    continue;
                }
                ExecuteShellTarget(reinterpret_cast<PCWSTR>(data.data()));
            }
        }
    }
    RegCloseKey(hKey);
}

void RunStartupFolder(REFKNOWNFOLDERID folderId, HKEY approvedRoot) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &path)) || !path) return;
    std::wstring dir(path);
    CoTaskMemFree(path);
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (_wcsicmp(fd.cFileName, L"desktop.ini") == 0) continue;
        if (IsStartupEntryDisabled(approvedRoot, L"StartupFolder", 0, fd.cFileName)) {
            continue;
        }
        std::wstring full = dir + L"\\" + fd.cFileName;
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_ASYNCOK;
        sei.lpVerb = L"open";
        sei.lpFile = full.c_str();
        sei.nShow = SW_SHOWDEFAULT;
        ShellExecuteExW(&sei);
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

}  // namespace

ShellHost::~ShellHost() {
    Stop();
}

bool ShellHost::Start(bool shellMode, bool hideStockTaskbar) {
    g_shellHost = this;
    m_shellMode = shellMode;
    m_hideTaskbar = hideStockTaskbar;
    m_taskbarBroadcastDone = false;
    m_msgSendTrayIcons = RegisterWindowMessageW(L"WindhawkMacIslandDock_SendTrayIcons");
    m_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    m_msgWallpaperChanged = shellact::GetWallpaperChangedMessage();
    m_msgDesktopLimit = RegisterWindowMessageW(L"MacIslandDock_DesktopLimitChanged");

    if (HWND existing = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(existing, &pid);
        if (pid && pid != GetCurrentProcessId()) {
            m_realExplorerTrayWnd = existing;
        }
    }

    if (m_shellMode) {
        if (!StartShellWindows()) {
            return false;
        }
        m_altTab.Init(&g_altTabSwitching);
        RegisterShellHotkeys();
        RegisterVolumeInput();
        m_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc,
                                     GetModuleHandleW(nullptr), 0);
        m_strayHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr,
                                      StrayWindowProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        EnsureInputMethodHostAsync();
        StartWallpaperWatcher();
        GlobalWindowAnimator().Start(true);
    } else {
        if (m_hideTaskbar) {
            HideStockTaskbars();
            SaveAndResetWorkAreas();
        }
        CreateTrayProxyWindow();
        GlobalWindowAnimator().Start(false);
    }
    return true;
}

void ShellHost::Stop() {
    StopWallpaperWatcher();
    StandaloneIslandKeepTrayIcons();
    ReleaseWallpaperCache();
    g_altTabSwitching.store(false, std::memory_order_release);
    if (m_strayHook) {
        UnhookWinEvent(m_strayHook);
        m_strayHook = nullptr;
    }
    if (m_kbHook) {
        UnhookWindowsHookEx(m_kbHook);
        m_kbHook = nullptr;
    }
    m_altTab.Shutdown();
    m_runDialog.Shutdown();
    m_volumeOsd.Shutdown();
    m_audioIfaceCtl.Shutdown();
    GlobalWindowAnimator().Stop();
    if (m_startupMutex) {
        CloseHandle(m_startupMutex);
        m_startupMutex = nullptr;
    }
    if (m_trayWnd) {
        KillTimer(m_trayWnd, kTrayBroadcastTimerId);
        KillTimer(m_trayWnd, kGameLaunchFocusTimerId);
    }
    if (m_shellMode) {
        UnregisterVolumeInput();
        UnregisterShellHotkeys();
        if (m_trayNotifyWnd) { DestroyWindow(m_trayNotifyWnd); m_trayNotifyWnd = nullptr; }
        if (m_trayWnd) { DestroyWindow(m_trayWnd); m_trayWnd = nullptr; }
        DestroyWallpaperWindows();
    } else {
        if (m_trayNotifyWnd) { DestroyWindow(m_trayNotifyWnd); m_trayNotifyWnd = nullptr; }
        if (m_trayWnd) { DestroyWindow(m_trayWnd); m_trayWnd = nullptr; }
        RestoreStockTaskbars();
        RestoreSavedWorkAreas();
        if (m_realExplorerTrayWnd && IsWindow(m_realExplorerTrayWnd) && m_msgTaskbarCreated) {
            PostMessageW(HWND_BROADCAST, m_msgTaskbarCreated, 0, 0);
        }
    }
    if (g_shellHost == this) {
        g_shellHost = nullptr;
    }
}

void ShellHost::HideStockTaskbars() {
    m_hiddenTaskbars.clear();
    if (HWND mainBar = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (IsWindowVisible(mainBar)) {
            ShowWindow(mainBar, SW_HIDE);
            m_hiddenTaskbars.push_back(mainBar);
        }
    }
    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* list = reinterpret_cast<std::vector<HWND>*>(lParam);
        WCHAR cls[64]{};
        if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) &&
            _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 &&
            IsWindowVisible(hwnd)) {
            ShowWindow(hwnd, SW_HIDE);
            list->push_back(hwnd);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&m_hiddenTaskbars));
}

void ShellHost::RestoreStockTaskbars() {
    for (HWND hwnd : m_hiddenTaskbars) {
        if (hwnd && IsWindow(hwnd)) {
            ShowWindow(hwnd, SW_SHOWNA);
        }
    }
    m_hiddenTaskbars.clear();
}

void ShellHost::SaveAndResetWorkAreas() {
    m_savedWorkAreas.clear();
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* saved = reinterpret_cast<std::vector<SavedWorkArea>*>(lp);
            MONITORINFO mi{sizeof(mi)};
            if (!GetMonitorInfoW(mon, &mi)) return TRUE;
            saved->push_back({mon, mi.rcWork});
            if (!EqualRect(&mi.rcWork, &mi.rcMonitor)) {
                RECT full = mi.rcMonitor;
                SystemParametersInfoW(SPI_SETWORKAREA, 0, &full, SPIF_SENDCHANGE);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&m_savedWorkAreas));
}

void ShellHost::RestoreSavedWorkAreas() {
    for (const auto& entry : m_savedWorkAreas) {
        MONITORINFO cur{sizeof(cur)};
        if (!GetMonitorInfoW(entry.monitor, &cur)) continue;
        // Only restore when the saved rect still fits the current monitor layout.
        if (entry.work.left >= cur.rcMonitor.left && entry.work.top >= cur.rcMonitor.top &&
            entry.work.right <= cur.rcMonitor.right && entry.work.bottom <= cur.rcMonitor.bottom &&
            entry.work.right > entry.work.left && entry.work.bottom > entry.work.top) {
            RECT r = entry.work;
            SystemParametersInfoW(SPI_SETWORKAREA, 0, &r, SPIF_SENDCHANGE);
        }
    }
    m_savedWorkAreas.clear();
}

static bool IsFullscreenOrGameModeActive() {
    QUERY_USER_NOTIFICATION_STATE qns = QUNS_ACCEPTS_NOTIFICATIONS;
    const bool haveQns = SUCCEEDED(SHQueryUserNotificationState(&qns));
    if (haveQns && (qns == QUNS_RUNNING_D3D_FULL_SCREEN || qns == QUNS_PRESENTATION_MODE)) {
        return true;
    }

    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;

    WCHAR cls[64]{};
    if (!GetClassNameW(fg, cls, ARRAYSIZE(cls))) return false;
    if (_wcsicmp(cls, L"RiotWindowClass") == 0) return true;
    if (_wcsicmp(cls, L"Progman") == 0 ||
        _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcsncmp(cls, L"MacIslandDock_", 14) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return false;
    }

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!mon || !GetMonitorInfoW(mon, &mi)) return false;
    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    const bool covers = wr.left <= mi.rcMonitor.left + 2 &&
                        wr.top <= mi.rcMonitor.top + 2 &&
                        wr.right >= mi.rcMonitor.right - 2 &&
                        wr.bottom >= mi.rcMonitor.bottom - 2;
    if (!covers) return false;

    const LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    const bool isBorderless = !hasCaption || (style & WS_POPUP) != 0;
    if (haveQns && qns == QUNS_BUSY &&
        !(hasCaption && IsZoomed(fg) && !EqualRect(&wr, &mi.rcMonitor))) {
        return true;
    }
    return isBorderless && !(hasCaption && IsZoomed(fg));
}

void ShellHost::UpdateTrayProxyPosition() {
    if (!m_trayWnd || !IsWindow(m_trayWnd)) return;
    if (IsFullscreenOrGameModeActive()) {
        return;
    }
    HMONITOR prim = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    if (prim && GetMonitorInfoW(prim, &mi)) {
        int x = mi.rcMonitor.left;
        int y = mi.rcMonitor.bottom - 1;
        int w = std::max<int>(1, mi.rcMonitor.right - mi.rcMonitor.left);
        SetWindowPos(m_trayWnd, HWND_TOPMOST, x, y, w, 1, SWP_NOACTIVATE);
    }
}

void ShellHost::BroadcastTaskbarCreated() {
    if (m_taskbarBroadcastDone) return;
    m_taskbarBroadcastDone = true;
    UpdateTrayProxyPosition();
    if (m_trayWnd) {
        KillTimer(m_trayWnd, kTrayBroadcastTimerId);
    }
    if (m_msgTaskbarCreated) {
        PostMessageW(HWND_BROADCAST, m_msgTaskbarCreated, 0, 0);
    }
}

void ShellHost::CreateTrayProxyWindow() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW tc{sizeof(tc)};
    tc.lpfnWndProc = TrayWndProc;
    tc.hInstance = hInst;
    tc.lpszClassName = L"Shell_TrayWnd";
    RegisterClassExW(&tc);

    WNDCLASSEXW tnc{sizeof(tnc)};
    tnc.lpfnWndProc = DefWindowProcW;
    tnc.hInstance = hInst;
    tnc.lpszClassName = L"TrayNotifyWnd";
    RegisterClassExW(&tnc);

    int tx = 0, ty = 0, tw = 1;
    if (HMONITOR prim = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY)) {
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(prim, &mi)) {
            tx = mi.rcMonitor.left;
            ty = mi.rcMonitor.bottom - 1;
            tw = std::max<int>(1, mi.rcMonitor.right - mi.rcMonitor.left);
        }
    }

    m_trayWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        L"Shell_TrayWnd", L"", WS_POPUP,
        tx, ty, tw, 1, nullptr, nullptr, hInst, this);
    if (m_trayWnd) {
        m_trayNotifyWnd = CreateWindowExW(
            0, L"TrayNotifyWnd", L"", WS_CHILD,
            0, 0, 1, 1, m_trayWnd, nullptr, hInst, nullptr);
        UpdateTrayProxyPosition();
        ChangeWindowMessageFilterEx(m_trayWnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        if (m_msgSendTrayIcons) {
            ChangeWindowMessageFilterEx(m_trayWnd, m_msgSendTrayIcons, MSGFLT_ALLOW, nullptr);
        }
        StandaloneIslandTakeBackTrayIcons();
        SetTimer(m_trayWnd, kTrayBroadcastTimerId, 1200, nullptr);
    }
}

void ShellHost::DestroyWallpaperWindows() {
    m_desktopIcons.Detach();
    m_primaryWallpaperWnd = nullptr;
    for (HWND hw : m_wallpaperWnds) {
        if (hw && IsWindow(hw)) {
            DestroyWindow(hw);
        }
    }
    m_wallpaperWnds.clear();
    m_monitorLayouts.clear();
}

uint64_t ShellHost::ComputeMonitorLayoutSignature() const {
    std::vector<WallpaperMonitorLayout> current;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hMon, HDC, LPRECT rc, LPARAM lp) -> BOOL {
            if (!rc) return TRUE;
            int w = rc->right - rc->left;
            int h = rc->bottom - rc->top;
            if (w <= 0 || h <= 0) return TRUE;
            auto* out = reinterpret_cast<std::vector<WallpaperMonitorLayout>*>(lp);
            UINT dx = 96, dy = 96;
            if (FAILED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dx, &dy)) || dx == 0) {
                dx = 96;
            }
            MONITORINFO mi{sizeof(mi)};
            bool isPrimary = (GetMonitorInfoW(hMon, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY));
            out->push_back(WallpaperMonitorLayout{hMon, *rc, dx, isPrimary});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&current));

    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&hash](uint64_t v) {
        hash ^= v;
        hash *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(current.size()));
    for (const auto& m : current) {
        mix(static_cast<uint64_t>(static_cast<uint32_t>(m.rect.left)));
        mix(static_cast<uint64_t>(static_cast<uint32_t>(m.rect.top)));
        mix(static_cast<uint64_t>(static_cast<uint32_t>(m.rect.right)));
        mix(static_cast<uint64_t>(static_cast<uint32_t>(m.rect.bottom)));
        mix(static_cast<uint64_t>(m.dpi));
        mix(m.primary ? 1ULL : 0ULL);
    }
    return hash;
}

void ShellHost::ScheduleDisplayLayoutSync(bool forceRebuild) {
    if (forceRebuild) {
        m_pendingForceSync = true;
    }
    if (m_trayWnd && IsWindow(m_trayWnd)) {
        SetTimer(m_trayWnd, kDisplaySyncTimerId, 150, nullptr);
        SetTimer(m_trayWnd, kDisplaySyncFollowupTimerId, 650, nullptr);
    } else {
        SyncWallpaperWindows(forceRebuild);
    }
}

void ShellHost::SyncWallpaperWindows(bool forceRebuild) {
    if (!m_wallpaperWnds.empty() && IsFullscreenOrGameModeActive()) {
        return;
    }
    std::vector<WallpaperMonitorLayout> current;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hMon, HDC, LPRECT rc, LPARAM lp) -> BOOL {
            if (!rc) return TRUE;
            int w = rc->right - rc->left;
            int h = rc->bottom - rc->top;
            if (w <= 0 || h <= 0) return TRUE;
            auto* out = reinterpret_cast<std::vector<WallpaperMonitorLayout>*>(lp);
            UINT dx = 96, dy = 96;
            if (FAILED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dx, &dy)) || dx == 0) {
                dx = 96;
            }
            MONITORINFO mi{sizeof(mi)};
            bool isPrimary = (GetMonitorInfoW(hMon, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY));
            out->push_back(WallpaperMonitorLayout{hMon, *rc, dx, isPrimary});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&current));

    if (!forceRebuild && !m_wallpaperWnds.empty() && current.size() == m_monitorLayouts.size()) {
        bool same = true;
        for (size_t i = 0; i < current.size(); i++) {
            const auto& a = current[i];
            const auto& b = m_monitorLayouts[i];
            if (a.monitor != b.monitor || a.dpi != b.dpi || a.primary != b.primary ||
                !EqualRect(&a.rect, &b.rect)) {
                same = false;
                break;
            }
        }
        if (same) {
            UpdateTrayProxyPosition();
            return;
        }
    }

    DestroyWallpaperWindows();
    ReleaseWallpaperCache();
    EnsureWallpaperLoaded();

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HWND primaryHwnd = nullptr;
    float primaryDpi = 1.0f;
    HWND fallbackHwnd = nullptr;
    float fallbackDpi = 1.0f;

    // Pick which monitor hosts DesktopIcons before creating HWNDs so only that window
    // drops WS_EX_NOACTIVATE (enabling Ctrl+V, Ctrl+C, Delete, F2, F5 on the desktop).
    int primaryIdx = -1;
    for (size_t i = 0; i < current.size(); i++) {
        if (current[i].primary) {
            primaryIdx = static_cast<int>(i);
            break;
        }
    }
    if (primaryIdx < 0 && !current.empty()) primaryIdx = 0;

    for (size_t i = 0; i < current.size(); i++) {
        const auto& mon = current[i];
        int x = mon.rect.left;
        int y = mon.rect.top;
        int w = mon.rect.right - mon.rect.left;
        int h = mon.rect.bottom - mon.rect.top;
        const bool isPrimaryHost = (static_cast<int>(i) == primaryIdx);
        const DWORD exStyle = isPrimaryHost
            ? WS_EX_TOOLWINDOW
            : (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        HWND hw = CreateWindowExW(
            exStyle,
            L"MacIslandDock_Wallpaper", L"", WS_POPUP | WS_CLIPCHILDREN,
            x, y, w, h, nullptr, nullptr, hInst, this);
        if (hw) {
            // Re-assert exact physical coordinates under mixed-DPI setups before first paint
            SetWindowPos(hw, HWND_BOTTOM, x, y, w, h, SWP_NOACTIVATE);
            ShowWindow(hw, SW_SHOWNA);
            UpdateWindow(hw);
            m_wallpaperWnds.push_back(hw);

            float dpiScale = mon.dpi / 96.0f;
            if (isPrimaryHost) {
                primaryHwnd = hw;
                primaryDpi = dpiScale;
            } else if (!fallbackHwnd) {
                fallbackHwnd = hw;
                fallbackDpi = dpiScale;
            }
        }
    }
    m_monitorLayouts = std::move(current);
    m_wpLayoutSig = ComputeMonitorLayoutSignature();

    HWND target = primaryHwnd ? primaryHwnd : fallbackHwnd;
    float targetDpi = primaryHwnd ? primaryDpi : fallbackDpi;
    if (target) {
        m_primaryWallpaperWnd = target;
        // Allow Medium-integrity MacFinder broadcasts (icon pack / theme / language) through UIPI
        ChangeWindowMessageFilterEx(target, macui::GetGradientThemeChangedMessage(), MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(target, maci18n::GetLangChangedMessage(), MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(target, WM_APP_DESKTOP_REFRESH, MSGFLT_ALLOW, nullptr);
        if (m_msgDesktopLimit) ChangeWindowMessageFilterEx(target, m_msgDesktopLimit, MSGFLT_ALLOW, nullptr);
        m_desktopIcons.Attach(target, targetDpi);
    }
    UpdateTrayProxyPosition();
}

bool ShellHost::StartShellWindows() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    // Register & create one wallpaper host window per monitor (mixed-DPI safe)
    WNDCLASSEXW wpc{sizeof(wpc)};
    wpc.lpfnWndProc = WallpaperWndProc;
    wpc.hInstance = hInst;
    wpc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wpc.hbrBackground = CreateSolidBrush(RGB(18, 20, 26));
    wpc.lpszClassName = L"MacIslandDock_Wallpaper";
    RegisterClassExW(&wpc);

    SyncWallpaperWindows();

    // Hide gray minimized stubs on the desktop since the Dock tracks minimized windows
    MINIMIZEDMETRICS mm{sizeof(mm)};
    mm.iArrange = ARW_HIDE;
    SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, mm.cbSize, &mm, 0);

    // Only create Shell_TrayWnd if Explorer isn't already hosting one
    if (!m_realExplorerTrayWnd) {
        CreateTrayProxyWindow();
        if (m_trayWnd) {
            BroadcastTaskbarCreated();
        }
    }
    return true;
}

void ShellHost::RegisterShellHotkeys() {
    // Win+* and Alt+Tab are handled cleanly in LowLevelKeyboardProc in shell mode.
}

void ShellHost::UnregisterShellHotkeys() {
}

void ShellHost::LaunchStartupAppsAsync() {
    if (!m_shellMode) return;
    WCHAR sysDir[MAX_PATH]{};
    if (GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir))) {
        std::wstring sar = std::wstring(sysDir) + L"\\ShellAppRuntime.exe";
        if (GetFileAttributesW(sar.c_str()) != INVALID_FILE_ATTRIBUTES ||
            IsProcessRunningByName(L"ShellAppRuntime.exe")) {
            // On Windows 11 24H2+, ShellAppRuntime.exe (started in EnsureInputMethodHostAsync)
            // already executes Windows' native Run/Startup entries; running our own copy
            // causes duplicate startup apps (2x Weixin, 2x QQ, 2x SecurityHealthSystray, etc.).
            return;
        }
    }
    if (m_startupMutex) return;
    m_startupMutex = CreateMutexW(nullptr, TRUE, L"Local\\MacIslandDockStartupDone");
    if (!m_startupMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (m_startupMutex) {
            CloseHandle(m_startupMutex);
            m_startupMutex = nullptr;
        }
        return;
    }
    std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Sleep(400);
        LaunchStartupAppsOnce();
        CoUninitialize();
    }).detach();
}

void ShellHost::LaunchStartupAppsOnce() {
    RunRegistryRunKey(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Run", 0);
    RunRegistryRunKey(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Run", KEY_WOW64_64KEY);
    RunRegistryRunKey(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Run32", KEY_WOW64_32KEY);
    RunStartupFolder(FOLDERID_Startup, HKEY_CURRENT_USER);
    RunStartupFolder(FOLDERID_CommonStartup, HKEY_LOCAL_MACHINE);
}

void ShellHost::ReleaseWallpaperCache() {
    if (m_wpBitmap) {
        DeleteObject(m_wpBitmap);
        m_wpBitmap = nullptr;
    }
    m_wpLoadedPath.clear();
    m_wpLoadedMtime = {};
    m_wpLoadedSize = 0;
    m_wpWidth = 0;
    m_wpHeight = 0;
}

bool ShellHost::EnsureWallpaperLoaded() {
    std::wstring wpPath;
    FILETIME mtime{};
    ULONGLONG size = 0;
    int style = 10;
    int tile = 0;
    COLORREF bgColor = RGB(18, 20, 26);
    bool solidOnly = false;
    ResolveActiveWallpaperState(wpPath, mtime, size, style, tile, bgColor, solidOnly);

    m_wpStyle = style;
    m_wpTile = tile;
    m_wpBgColor = bgColor;
    m_wpSolidOnly = solidOnly;

    if (solidOnly || wpPath.empty()) {
        ReleaseWallpaperCache();
        return false;
    }

    if (m_wpBitmap && m_wpWidth > 0 && m_wpHeight > 0 &&
        _wcsicmp(m_wpLoadedPath.c_str(), wpPath.c_str()) == 0 &&
        CompareFileTime(&m_wpLoadedMtime, &mtime) == 0 &&
        m_wpLoadedSize == size) {
        return true;
    }

    ReleaseWallpaperCache();

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic)))) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateDecoderFromFilename(wpPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) ||
        FAILED(wic->CreateFormatConverter(&conv))) {
        return false;
    }
    UINT iw = 0, ih = 0;
    if (FAILED(frame->GetSize(&iw, &ih)) || iw == 0 || ih == 0) return false;

    // Downscale wallpaper to the largest active monitor resolution so RAM stays tiny
    struct MaxMonCtx { int maxW = 0; int maxH = 0; } monMax{};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR, HDC, LPRECT rc, LPARAM lp) -> BOOL {
            if (rc) {
                auto* m = reinterpret_cast<MaxMonCtx*>(lp);
                m->maxW = std::max(m->maxW, static_cast<int>(rc->right - rc->left));
                m->maxH = std::max(m->maxH, static_cast<int>(rc->bottom - rc->top));
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monMax));
    if (monMax.maxW <= 0) monMax.maxW = GetSystemMetrics(SM_CXSCREEN);
    if (monMax.maxH <= 0) monMax.maxH = GetSystemMetrics(SM_CYSCREEN);

    ComPtr<IWICBitmapSource> srcBmp = frame;
    double scale = std::max(static_cast<double>(monMax.maxW) / static_cast<double>(iw),
                            static_cast<double>(monMax.maxH) / static_cast<double>(ih));
    if (scale > 0.0 && scale < 1.0) {
        UINT dstW = std::max<UINT>(1, static_cast<UINT>(std::lround(iw * scale)));
        UINT dstH = std::max<UINT>(1, static_cast<UINT>(std::lround(ih * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            srcBmp = scaler;
            iw = dstW;
            ih = dstH;
        }
    }

    if (FAILED(conv->Initialize(srcBmp.Get(), GUID_WICPixelFormat32bppBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeMedianCut))) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(iw);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(ih);  // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP hBmp = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return false;
    }

    if (FAILED(conv->CopyPixels(nullptr, iw * 4, iw * ih * 4, static_cast<BYTE*>(bits)))) {
        DeleteObject(hBmp);
        return false;
    }

    m_wpBitmap = hBmp;
    m_wpWidth = iw;
    m_wpHeight = ih;
    m_wpLoadedPath = wpPath;
    m_wpLoadedMtime = mtime;
    m_wpLoadedSize = size;
    return true;
}

void ShellHost::ReloadWallpaperNow(bool force) {
    const uint64_t layoutSig = ComputeMonitorLayoutSignature();
    if (layoutSig != m_wpLayoutSig) {
        SyncWallpaperWindows(true);
        return;
    }

    std::wstring wpPath;
    FILETIME mtime{};
    ULONGLONG size = 0;
    int style = 10;
    int tile = 0;
    COLORREF bgColor = RGB(18, 20, 26);
    bool solidOnly = false;
    ResolveActiveWallpaperState(wpPath, mtime, size, style, tile, bgColor, solidOnly);

    const bool sameMeta =
        !force &&
        (layoutSig == m_wpLayoutSig) &&
        (solidOnly == m_wpSolidOnly) &&
        (bgColor == m_wpBgColor) &&
        (style == m_wpStyle) &&
        (tile == m_wpTile) &&
        (solidOnly ||
         (m_wpBitmap != nullptr &&
          _wcsicmp(m_wpLoadedPath.c_str(), wpPath.c_str()) == 0 &&
          CompareFileTime(&m_wpLoadedMtime, &mtime) == 0 &&
          m_wpLoadedSize == size));

    if (sameMeta) {
        return;
    }

    if (force) {
        ReleaseWallpaperCache();
    }
    EnsureWallpaperLoaded();
    for (HWND hw : m_wallpaperWnds) {
        if (hw && IsWindow(hw)) {
            RedrawWindow(hw, nullptr, nullptr,
                         RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
    }
}

void ShellHost::ScheduleWallpaperReload() {
    if (m_trayWnd && IsWindow(m_trayWnd)) {
        SetTimer(m_trayWnd, kWallpaperReloadTimerId, 120, nullptr);
        SetTimer(m_trayWnd, kWallpaperFollowupTimerId, 500, nullptr);
    } else {
        ReloadWallpaperNow(false);
    }
}

void ShellHost::StartWallpaperWatcher() {
    StopWallpaperWatcher();
    if (!m_trayWnd || !IsWindow(m_trayWnd)) return;

    m_wpWatchStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_wpWatchStopEvent) return;

    HWND notifyWnd = m_trayWnd;
    HANDLE stopEv = m_wpWatchStopEvent;
    m_wpWatchThread = std::thread([notifyWnd, stopEv]() {
        HKEY hDesktop = nullptr;
        HKEY hColors = nullptr;
        RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_NOTIFY, &hDesktop);
        RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Colors", 0, KEY_NOTIFY, &hColors);

        HANDLE evDesktop = hDesktop ? CreateEventW(nullptr, FALSE, FALSE, nullptr) : nullptr;
        HANDLE evColors = hColors ? CreateEventW(nullptr, FALSE, FALSE, nullptr) : nullptr;

        if (hDesktop && evDesktop) {
            RegNotifyChangeKeyValue(hDesktop, FALSE, REG_NOTIFY_CHANGE_LAST_SET, evDesktop, TRUE);
        }
        if (hColors && evColors) {
            RegNotifyChangeKeyValue(hColors, FALSE, REG_NOTIFY_CHANGE_LAST_SET, evColors, TRUE);
        }

        HANDLE hThemesDir = INVALID_HANDLE_VALUE;
        PWSTR appData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
            std::wstring themesDir = std::wstring(appData) + L"\\Microsoft\\Windows\\Themes";
            CoTaskMemFree(appData);
            if (GetFileAttributesW(themesDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
                hThemesDir = FindFirstChangeNotificationW(
                    themesDir.c_str(), FALSE,
                    FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE);
            }
        }

        HANDLE handles[4]{};
        int kinds[4]{};  // 0=stop, 1=desktop, 2=colors, 3=themes
        DWORD count = 0;
        handles[count] = stopEv;
        kinds[count++] = 0;
        if (evDesktop) {
            handles[count] = evDesktop;
            kinds[count++] = 1;
        }
        if (evColors) {
            handles[count] = evColors;
            kinds[count++] = 2;
        }
        if (hThemesDir != INVALID_HANDLE_VALUE) {
            handles[count] = hThemesDir;
            kinds[count++] = 3;
        }

        if (count > 1) {
            while (true) {
                DWORD w = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
                if (w == WAIT_FAILED) break;
                if (w < WAIT_OBJECT_0 || w >= WAIT_OBJECT_0 + count) break;
                DWORD idx = w - WAIT_OBJECT_0;
                if (kinds[idx] == 0) break;

                if (kinds[idx] == 1 && hDesktop && evDesktop) {
                    RegNotifyChangeKeyValue(hDesktop, FALSE, REG_NOTIFY_CHANGE_LAST_SET, evDesktop, TRUE);
                } else if (kinds[idx] == 2 && hColors && evColors) {
                    RegNotifyChangeKeyValue(hColors, FALSE, REG_NOTIFY_CHANGE_LAST_SET, evColors, TRUE);
                } else if (kinds[idx] == 3 && hThemesDir != INVALID_HANDLE_VALUE) {
                    FindNextChangeNotification(hThemesDir);
                }

                if (IsWindow(notifyWnd)) {
                    PostMessageW(notifyWnd, WM_APP_RELOAD_WALLPAPER, 0, 0);
                } else {
                    break;
                }
            }
        } else {
            WaitForSingleObject(stopEv, INFINITE);
        }

        if (hThemesDir != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hThemesDir);
        if (evDesktop) CloseHandle(evDesktop);
        if (evColors) CloseHandle(evColors);
        if (hDesktop) RegCloseKey(hDesktop);
        if (hColors) RegCloseKey(hColors);
    });
}

void ShellHost::StopWallpaperWatcher() {
    if (m_wpWatchStopEvent) {
        SetEvent(m_wpWatchStopEvent);
    }
    if (m_wpWatchThread.joinable()) {
        m_wpWatchThread.join();
    }
    if (m_wpWatchStopEvent) {
        CloseHandle(m_wpWatchStopEvent);
        m_wpWatchStopEvent = nullptr;
    }
}

void ShellHost::PaintWallpaper(HWND hwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int dstW = rc.right - rc.left;
    int dstH = rc.bottom - rc.top;
    if (dstW <= 0 || dstH <= 0) return;

    const bool hasImg = EnsureWallpaperLoaded() && !m_wpSolidOnly &&
                        m_wpBitmap != nullptr && m_wpWidth > 0 && m_wpHeight > 0;

    HBRUSH bgBrush = CreateSolidBrush(m_wpBgColor);
    FillRect(hdc, &rc, bgBrush);
    DeleteObject(bgBrush);

    if (!hasImg) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (!memDc) return;
    HGDIOBJ oldBmp = SelectObject(memDc, m_wpBitmap);
    SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, nullptr);

    if (m_wpStyle == 2) {
        // Stretch
        StretchBlt(hdc, 0, 0, dstW, dstH, memDc, 0, 0, m_wpWidth, m_wpHeight, SRCCOPY);
    } else if (m_wpStyle == 6) {
        // Fit
        double scale = std::min(static_cast<double>(dstW) / static_cast<double>(m_wpWidth),
                                static_cast<double>(dstH) / static_cast<double>(m_wpHeight));
        int fitW = std::max(1, static_cast<int>(std::lround(m_wpWidth * scale)));
        int fitH = std::max(1, static_cast<int>(std::lround(m_wpHeight * scale)));
        int dx = (dstW - fitW) / 2;
        int dy = (dstH - fitH) / 2;
        StretchBlt(hdc, dx, dy, fitW, fitH, memDc, 0, 0, m_wpWidth, m_wpHeight, SRCCOPY);
    } else if (m_wpStyle == 0 && m_wpTile != 0) {
        // Tile
        const int tw = static_cast<int>(m_wpWidth);
        const int th = static_cast<int>(m_wpHeight);
        for (int y = 0; y < dstH; y += th) {
            int ch = std::min(th, dstH - y);
            for (int x = 0; x < dstW; x += tw) {
                int cw = std::min(tw, dstW - x);
                BitBlt(hdc, x, y, cw, ch, memDc, 0, 0, SRCCOPY);
            }
        }
    } else if (m_wpStyle == 0) {
        // Center
        int dx = (dstW - static_cast<int>(m_wpWidth)) / 2;
        int dy = (dstH - static_cast<int>(m_wpHeight)) / 2;
        BitBlt(hdc, dx, dy, static_cast<int>(m_wpWidth), static_cast<int>(m_wpHeight),
               memDc, 0, 0, SRCCOPY);
    } else {
        // Aspect-fill (cover, centered crop) for Fill (10) / Span (22) / default
        double imgAspect = static_cast<double>(m_wpWidth) / static_cast<double>(m_wpHeight);
        double monAspect = static_cast<double>(dstW) / static_cast<double>(dstH);
        int srcX = 0, srcY = 0;
        int srcW = static_cast<int>(m_wpWidth);
        int srcH = static_cast<int>(m_wpHeight);
        if (imgAspect > monAspect) {
            srcW = std::max(1, static_cast<int>(std::lround(m_wpHeight * monAspect)));
            srcX = std::max(0, (static_cast<int>(m_wpWidth) - srcW) / 2);
        } else if (monAspect > imgAspect) {
            srcH = std::max(1, static_cast<int>(std::lround(m_wpWidth / monAspect)));
            srcY = std::max(0, (static_cast<int>(m_wpHeight) - srcH) / 2);
        }
        StretchBlt(hdc, 0, 0, dstW, dstH, memDc, srcX, srcY, srcW, srcH, SRCCOPY);
    }

    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

void CALLBACK ShellHost::StrayWindowProc(HWINEVENTHOOK, DWORD, HWND hwnd,
                                         LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd) {
        KeepDialogInsideMonitor(hwnd);
        if (g_shellHost && g_shellHost->m_trayWnd && IsNewlyLaunchedFullscreenGame(hwnd)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
            PostMessageW(g_shellHost->m_trayWnd, WM_APP_GAME_LAUNCH_FOCUS,
                         reinterpret_cast<WPARAM>(hwnd), 0);
        }
    }
}

void ShellHost::OpenRunDialog() {
    ClipCursor(nullptr);
    AllowSetForegroundWindow(GetCurrentProcessId());
    m_runDialog.Show();
}

void ShellHost::ToggleDesktop() {
    bool hadLiveVisible = false;
    struct CheckCtx { bool* any; } chk{&hadLiveVisible};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
        if (GetAncestor(h, GA_ROOT) != h) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;
        WCHAR cls[64]{};
        GetClassNameW(h, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            wcsncmp(cls, L"MacIslandDock", 13) == 0 || wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
            return TRUE;
        }
        if (GetWindowTextLengthW(h) > 0) {
            *reinterpret_cast<CheckCtx*>(lp)->any = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&chk));

    if (!hadLiveVisible && !m_desktopMinimized.empty()) {
        for (auto it = m_desktopMinimized.rbegin(); it != m_desktopMinimized.rend(); ++it) {
            if (*it && IsWindow(*it) && IsIconic(*it)) {
                ShowWindowAsync(*it, SW_RESTORE);
            }
        }
        m_desktopMinimized.clear();
        return;
    }

    m_desktopMinimized.clear();
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* list = reinterpret_cast<std::vector<HWND>*>(lp);
        if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
        if (GetAncestor(h, GA_ROOT) != h) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;
        WCHAR cls[64]{};
        GetClassNameW(h, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            wcsncmp(cls, L"MacIslandDock", 13) == 0 || wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
            return TRUE;
        }
        if (GetWindowTextLengthW(h) > 0) {
            list->push_back(h);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&m_desktopMinimized));

    for (HWND h : m_desktopMinimized) {
        ShowWindowAsync(h, SW_MINIMIZE);
    }
}

void ShellHost::SnapForegroundWindow(int dir) {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg) || !IsWindowVisible(fg)) return;
    if (GetAncestor(fg, GA_ROOT) != fg) return;
    LONG_PTR ex = GetWindowLongPtrW(fg, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return;
    WCHAR cls[64]{};
    GetClassNameW(fg, cls, ARRAYSIZE(cls));
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return;
    }

    // Prune dead HWNDs from snap state map
    for (auto it = m_snapStates.begin(); it != m_snapStates.end();) {
        if (!IsWindow(it->first)) it = m_snapStates.erase(it);
        else ++it;
    }

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;

    int cur = 0;
    if (auto it = m_snapStates.find(fg); it != m_snapStates.end()) {
        cur = it->second;
    }
    const bool zoomed = IsZoomed(fg) != FALSE;

    // 0=None, 1=Left, 2=Right, 3=TopLeft, 4=BottomLeft, 5=TopRight, 6=BottomRight
    int next = cur;
    auto applyRect = [&](const RECT& target) {
        if (zoomed || IsIconic(fg)) ShowWindow(fg, SW_RESTORE);
        RECT wr{}, ext{};
        int padL = 0, padT = 0, padR = 0, padB = 0;
        if (GetWindowRect(fg, &wr) &&
            SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext)))) {
            padL = ext.left - wr.left;
            padT = ext.top - wr.top;
            padR = wr.right - ext.right;
            padB = wr.bottom - ext.bottom;
        }
        SetWindowPos(fg, nullptr,
                     target.left - padL,
                     target.top - padT,
                     (target.right - target.left) + padL + padR,
                     (target.bottom - target.top) + padT + padB,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    };

    const RECT wa = mi.rcWork;
    const int midX = (wa.left + wa.right) / 2;
    const int midY = (wa.top + wa.bottom) / 2;

    if (dir == 0) {  // Win+Left
        if (cur == 2 || cur == 5 || cur == 6) {
            ShowWindow(fg, SW_RESTORE);
            m_snapStates[fg] = 0;
            return;
        }
        if (cur == 1) {
            // Move to monitor on the left if available
            POINT probe{mi.rcMonitor.left - 16, (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2};
            HMONITOR prevMon = MonitorFromPoint(probe, MONITOR_DEFAULTTONULL);
            if (prevMon && prevMon != mon) {
                MONITORINFO pmi{sizeof(pmi)};
                if (GetMonitorInfoW(prevMon, &pmi)) {
                    int pmx = (pmi.rcWork.left + pmi.rcWork.right) / 2;
                    applyRect({pmx, pmi.rcWork.top, pmi.rcWork.right, pmi.rcWork.bottom});
                    m_snapStates[fg] = 2;
                    return;
                }
            }
        }
        applyRect({wa.left, wa.top, midX, wa.bottom});
        m_snapStates[fg] = 1;
    } else if (dir == 1) {  // Win+Right
        if (cur == 1 || cur == 3 || cur == 4) {
            ShowWindow(fg, SW_RESTORE);
            m_snapStates[fg] = 0;
            return;
        }
        if (cur == 2) {
            POINT probe{mi.rcMonitor.right + 16, (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2};
            HMONITOR nextMon = MonitorFromPoint(probe, MONITOR_DEFAULTTONULL);
            if (nextMon && nextMon != mon) {
                MONITORINFO nmi{sizeof(nmi)};
                if (GetMonitorInfoW(nextMon, &nmi)) {
                    int nmx = (nmi.rcWork.left + nmi.rcWork.right) / 2;
                    applyRect({nmi.rcWork.left, nmi.rcWork.top, nmx, nmi.rcWork.bottom});
                    m_snapStates[fg] = 1;
                    return;
                }
            }
        }
        applyRect({midX, wa.top, wa.right, wa.bottom});
        m_snapStates[fg] = 2;
    } else if (dir == 2) {  // Win+Up
        if (cur == 1) { applyRect({wa.left, wa.top, midX, midY}); next = 3; }
        else if (cur == 2) { applyRect({midX, wa.top, wa.right, midY}); next = 5; }
        else if (cur == 4) { applyRect({wa.left, wa.top, midX, wa.bottom}); next = 1; }
        else if (cur == 6) { applyRect({midX, wa.top, wa.right, wa.bottom}); next = 2; }
        else { ShowWindow(fg, SW_MAXIMIZE); next = 0; }
        m_snapStates[fg] = next;
    } else if (dir == 3) {  // Win+Down
        if (zoomed) { ShowWindow(fg, SW_RESTORE); next = 0; }
        else if (cur == 1) { applyRect({wa.left, midY, midX, wa.bottom}); next = 4; }
        else if (cur == 2) { applyRect({midX, midY, wa.right, wa.bottom}); next = 6; }
        else if (cur == 3) { applyRect({wa.left, wa.top, midX, wa.bottom}); next = 1; }
        else if (cur == 5) { applyRect({midX, wa.top, wa.right, wa.bottom}); next = 2; }
        else { ShowWindowAsync(fg, SW_MINIMIZE); next = 0; }
        m_snapStates[fg] = next;
    }
}

void ShellHost::MinimizeAllWindows() {
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
        if (GetAncestor(h, GA_ROOT) != h) return TRUE;
        LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        if (!(style & WS_MINIMIZEBOX)) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) return TRUE;
        WCHAR cls[64]{};
        GetClassNameW(h, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            wcsncmp(cls, L"MacIslandDock", 13) == 0 || wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
            return TRUE;
        }
        ShowWindowAsync(h, SW_MINIMIZE);
        return TRUE;
    }, 0);
}

void ShellHost::CycleKeyboardLayout(bool backwards) {
    HKL list[32]{};
    int n = GetKeyboardLayoutList(ARRAYSIZE(list), list);
    if (n < 2) return;

    HWND fg = GetForegroundWindow();
    DWORD tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    HKL cur = GetKeyboardLayout(tid);

    int idx = -1;
    for (int i = 0; i < n; i++) {
        if (list[i] == cur) {
            idx = i;
            break;
        }
    }
    int nextIdx = (idx < 0) ? 0 : (backwards ? (idx + n - 1) % n : (idx + 1) % n);
    HKL nextHkl = list[nextIdx];

    HWND target = fg;
    if (tid) {
        GUITHREADINFO gti{sizeof(gti)};
        if (GetGUIThreadInfo(tid, &gti) && gti.hwndFocus) {
            target = gti.hwndFocus;
        }
    }
    if (target) {
        PostMessageW(target, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(nextHkl));
    }
}

void ShellHost::AdjustSystemVolume(int action) {
    static const CLSID kClsidMMDeviceEnumerator = {
        0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
    static const IID kIidIMMDeviceEnumerator = {
        0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
    static const IID kIidIAudioEndpointVolume = {
        0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};

    ComPtr<IMMDeviceEnumerator> devEnum;
    if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
                                kIidIMMDeviceEnumerator, &devEnum)) || !devEnum) {
        return;
    }
    ComPtr<IMMDevice> device;
    if (FAILED(devEnum->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
        return;
    }

    std::wstring devName;
    static const PROPERTYKEY kPkeyDeviceFriendlyName = {
        {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};
    {
        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT pv{};
            PropVariantInit(&pv);
            if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                devName = pv.pwszVal;
            }
            PropVariantClear(&pv);
        }
    }

    // Try hardware audio interface control (e.g. LEWITT CONNECT 6 DSP) when enabled and active
    {
        HwVolumeResult hw = m_audioIfaceCtl.Adjust(action, devName);
        if (hw.handled) {
            m_volumeOsd.Show(hw.volumeScalar, hw.muted, hw.label, hw.hasDb, hw.volumeDb);
            return;
        }
    }

    ComPtr<IAudioEndpointVolume> epVol;
    if (FAILED(device->Activate(kIidIAudioEndpointVolume, CLSCTX_INPROC_SERVER, nullptr, &epVol)) || !epVol) {
        return;
    }

    BOOL outMuted = FALSE;
    float outVol = 0.0f;
    bool haveState = false;
    if (action == 2) {
        BOOL muted = FALSE;
        if (SUCCEEDED(epVol->GetMute(&muted))) {
            outMuted = !muted;
            epVol->SetMute(outMuted, nullptr);
            epVol->GetMasterVolumeLevelScalar(&outVol);
            haveState = true;
        }
    } else {
        float vol = 0.0f;
        if (SUCCEEDED(epVol->GetMasterVolumeLevelScalar(&vol))) {
            if (action == 0) {
                epVol->SetMute(FALSE, nullptr);
                vol = std::min(1.0f, vol + 0.02f);
                outMuted = FALSE;
            } else {
                vol = std::max(0.0f, vol - 0.02f);
                epVol->GetMute(&outMuted);
            }
            epVol->SetMasterVolumeLevelScalar(vol, nullptr);
            outVol = vol;
            haveState = true;
        }
    }

    if (haveState) {
        float outDb = 0.0f;
        const bool hasDb = SUCCEEDED(epVol->GetMasterVolumeLevel(&outDb));
        m_volumeOsd.Show(outVol, outMuted != FALSE, devName, hasDb, outDb);
    }
}

void ShellHost::HandleVolumeAction(int action, int source) {
    if (action < 0 || action > 2) return;
    const ULONGLONG now = GetTickCount64();
    if (source != m_lastVolSource && action == m_lastVolAction && (now - m_lastVolTick) < 80) {
        return;
    }
    m_lastVolTick = now;
    m_lastVolAction = action;
    m_lastVolSource = source;
    AdjustSystemVolume(action);
}

void ShellHost::RegisterVolumeInput() {
    if (!m_trayWnd || !IsWindow(m_trayWnd)) return;
    m_msgShellHook = RegisterWindowMessageW(L"SHELLHOOK");
    if (RegisterShellHookWindow(m_trayWnd)) {
        m_shellHookRegistered = true;
    }
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x0C;  // Consumer Controls
    rid.usUsage = 0x01;      // Consumer Control
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = m_trayWnd;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        m_rawHidRegistered = true;
    }
    if (!m_hidModule) {
        m_hidModule = LoadLibraryW(L"hid.dll");
    }
}

void ShellHost::UnregisterVolumeInput() {
    if (m_rawHidRegistered) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x0C;
        rid.usUsage = 0x01;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
        m_rawHidRegistered = false;
    }
    if (m_shellHookRegistered && m_trayWnd && IsWindow(m_trayWnd)) {
        DeregisterShellHookWindow(m_trayWnd);
    }
    m_shellHookRegistered = false;
    m_hidPreparsed.clear();
    m_hidPrevMask.clear();
    if (m_hidModule) {
        FreeLibrary(m_hidModule);
        m_hidModule = nullptr;
    }
}

void ShellHost::HandleRawHidInput(HRAWINPUT hRawInput) {
    if (!hRawInput || !m_hidModule) return;
    static PfnHidPGetUsages s_getUsages = nullptr;
    if (!s_getUsages) {
        s_getUsages = reinterpret_cast<PfnHidPGetUsages>(GetProcAddress(m_hidModule, "HidP_GetUsages"));
        if (!s_getUsages) return;
    }

    UINT cbSize = 0;
    if (GetRawInputData(hRawInput, RID_INPUT, nullptr, &cbSize, sizeof(RAWINPUTHEADER)) != 0 || cbSize == 0) {
        return;
    }
    BYTE stackBuf[256];
    std::vector<BYTE> heapBuf;
    BYTE* buf = stackBuf;
    if (cbSize > sizeof(stackBuf)) {
        heapBuf.resize(cbSize);
        buf = heapBuf.data();
    }
    if (GetRawInputData(hRawInput, RID_INPUT, buf, &cbSize, sizeof(RAWINPUTHEADER)) != cbSize) {
        return;
    }
    const auto* raw = reinterpret_cast<const RAWINPUT*>(buf);
    if (raw->header.dwType != RIM_TYPEHID || raw->data.hid.dwSizeHid == 0 || raw->data.hid.dwCount == 0) {
        return;
    }

    const HANDLE hDev = raw->header.hDevice;
    auto& preparsed = m_hidPreparsed[hDev];
    if (preparsed.empty()) {
        UINT ppSize = 0;
        if (GetRawInputDeviceInfoW(hDev, RIDI_PREPARSEDDATA, nullptr, &ppSize) == 0 && ppSize > 0) {
            preparsed.resize(ppSize);
            if (GetRawInputDeviceInfoW(hDev, RIDI_PREPARSEDDATA, preparsed.data(), &ppSize) == static_cast<UINT>(-1)) {
                preparsed.clear();
                return;
            }
        } else {
            return;
        }
    }

    const DWORD repSize = raw->data.hid.dwSizeHid;
    const DWORD repCount = raw->data.hid.dwCount;
    const BYTE* reports = raw->data.hid.bRawData;
    uint8_t prevMask = m_hidPrevMask[hDev];

    for (DWORD r = 0; r < repCount; r++) {
        USHORT usages[16]{};
        ULONG usageLen = ARRAYSIZE(usages);
        const char* repPtr = reinterpret_cast<const char*>(reports + r * repSize);
        LONG st = s_getUsages(0 /*HidP_Input*/, 0x0C /*Consumer*/, 0,
                              usages, &usageLen, preparsed.data(),
                              const_cast<char*>(repPtr), repSize);
        if (st >= 0) {
            uint8_t mask = 0;
            for (ULONG i = 0; i < usageLen; i++) {
                if (usages[i] == 0xE9) mask |= 1;       // Volume Increment
                else if (usages[i] == 0xEA) mask |= 2;  // Volume Decrement
                else if (usages[i] == 0xE2) mask |= 4;  // Mute
            }
            if (mask & 1) {
                HandleVolumeAction(0, kVolSourceHidRaw);
            } else if (mask & 2) {
                HandleVolumeAction(1, kVolSourceHidRaw);
            }
            if ((mask & 4) && !(prevMask & 4)) {
                HandleVolumeAction(2, kVolSourceHidRaw);
            }
            prevMask = mask;
        }
    }
    m_hidPrevMask[hDev] = prevMask;
}

void ShellHost::EnsureInputMethodHostAsync() {
    if (!m_shellMode) return;
    std::thread([]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Sleep(150);

        WCHAR sysDir[MAX_PATH]{};
        if (GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir))) {
            // 1. Start ShellAppRuntime.exe when Explorer is absent: unlocks TextInputHost.exe (Pinyin UI) & Store apps
            if (!GetShellWindow() && !IsProcessRunningByName(L"ShellAppRuntime.exe")) {
                std::wstring sar = std::wstring(sysDir) + L"\\ShellAppRuntime.exe";
                if (GetFileAttributesW(sar.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    STARTUPINFOW si{sizeof(si)};
                    PROCESS_INFORMATION pi{};
                    if (CreateProcessW(sar.c_str(), nullptr, nullptr, nullptr, FALSE,
                                       CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi)) {
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
                    }
                }
            }

            // 2. Ensure CTF Text Services Framework loader is running
            if (!FindWindowW(L"CicLoaderWndClass", nullptr) && !IsProcessRunningByName(L"ctfmon.exe")) {
                std::wstring ctf = std::wstring(sysDir) + L"\\ctfmon.exe";
                STARTUPINFOW si{sizeof(si)};
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(ctf.c_str(), nullptr, nullptr, nullptr, FALSE,
                                   CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi)) {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                }
            }
        }
        CoUninitialize();
    }).detach();
}

LRESULT CALLBACK ShellHost::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam && g_shellHost && g_shellHost->m_trayWnd) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const HWND tray = g_shellHost->m_trayWnd;
        const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);

        // Volume keys (also accept injected events from hidserv/Bluetooth/keyboard drivers)
        if (kb->vkCode == VK_VOLUME_UP || kb->vkCode == VK_VOLUME_DOWN || kb->vkCode == VK_VOLUME_MUTE) {
            if (down) {
                int act = (kb->vkCode == VK_VOLUME_UP) ? 0 : (kb->vkCode == VK_VOLUME_DOWN ? 1 : 2);
                PostMessageW(tray, WM_APP_VOLUME_KEY, act, kVolSourceKbLL);
            }
            return 1;
        }

        if ((kb->flags & LLKHF_INJECTED) == 0) {
            static bool s_winDown = false;
            static bool s_winCombo = false;

            auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            bool shiftHeld = held(VK_SHIFT);
            bool ctrlHeld = held(VK_CONTROL);
            bool winHeld = s_winDown || held(VK_LWIN) || held(VK_RWIN);
            bool altHeld = (kb->flags & LLKHF_ALTDOWN) != 0;

            // Capture close animation snapshot lazily on Alt+F4 / Ctrl+W
            if (down && ((kb->vkCode == VK_F4 && altHeld && !ctrlHeld && !winHeld) ||
                         (kb->vkCode == 'W' && ctrlHeld && !altHeld && !winHeld))) {
                PostMessageW(tray, WM_APP_PREPARE_CLOSE_ANIM, 0, 0);
            }

            // Ctrl+Shift+Esc -> Activity Monitor
            if (kb->vkCode == VK_ESCAPE && ctrlHeld && shiftHeld && !altHeld && !winHeld) {
                if (down) {
                    SendDummyKey();
                    PostMessageW(tray, WM_APP_OPEN_MONITOR, 0, 0);
                }
                return 1;
            }

            // Print Screen (bare or Win+PrintScreen) -> MacSnip
            if (kb->vkCode == VK_SNAPSHOT && !ctrlHeld && !altHeld && !shiftHeld) {
                if (down) {
                    if (winHeld) {
                        s_winCombo = true;
                        SendDummyKey();
                    }
                    PostMessageW(tray, WM_APP_OPEN_SNIP, 0, 0);
                }
                return 1;
            }

            // Alt+Tab live preview switcher
            if (kb->vkCode == VK_TAB && altHeld && !ctrlHeld) {
                if (down) {
                    g_altTabSwitching.store(true, std::memory_order_release);
                    PostMessageW(tray, WM_APP_ALTTAB_STEP, shiftHeld ? 1 : 0, 0);
                }
                return 1;
            }

            if (g_altTabSwitching.load(std::memory_order_acquire)) {
                if (kb->vkCode == VK_ESCAPE && down) {
                    g_altTabSwitching.store(false, std::memory_order_release);
                    PostMessageW(tray, WM_APP_ALTTAB_DONE, 1, 0);
                    return 1;
                }
                if (kb->vkCode == VK_LEFT || kb->vkCode == VK_UP ||
                    kb->vkCode == VK_RIGHT || kb->vkCode == VK_DOWN ||
                    kb->vkCode == VK_DELETE || kb->vkCode == VK_RETURN) {
                    if (down) {
                        if (kb->vkCode == VK_LEFT || kb->vkCode == VK_UP) {
                            PostMessageW(tray, WM_APP_ALTTAB_STEP, 1, 0);
                        } else if (kb->vkCode == VK_RIGHT || kb->vkCode == VK_DOWN) {
                            PostMessageW(tray, WM_APP_ALTTAB_STEP, 0, 0);
                        } else if (kb->vkCode == VK_DELETE) {
                            PostMessageW(tray, WM_APP_ALTTAB_CLOSE, 0, 0);
                        } else {
                            g_altTabSwitching.store(false, std::memory_order_release);
                            SendDummyKey();
                            PostMessageW(tray, WM_APP_ALTTAB_DONE, 0, 0);
                        }
                    }
                    return 1;
                }
                if ((kb->vkCode == VK_LMENU || kb->vkCode == VK_RMENU || kb->vkCode == VK_MENU) && !down) {
                    g_altTabSwitching.store(false, std::memory_order_release);
                    SendDummyKey();
                    PostMessageW(tray, WM_APP_ALTTAB_DONE, 0, 0);
                }
            }

            bool isWin = (kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN);
            if (isWin) {
                if (down) {
                    if (!s_winDown) {
                        s_winDown = true;
                        s_winCombo = (ctrlHeld || altHeld || shiftHeld);
                    }
                } else if (s_winDown) {
                    bool cleanTap = !s_winCombo;
                    s_winDown = false;
                    s_winCombo = false;
                    if (cleanTap) {
                        // Atomically inject dummy key + Win key-up while Win is already down in Win32k,
                        // and swallow the raw hardware key-up so Windows never sees a solo Win tap
                        // and never opens StartMenuExperienceHost, while Win+Arrow/Win+L/etc. still work.
                        SendWinTapRelease(kb->vkCode);
                        PostMessageW(tray, WM_APP_OPEN_START, 0, 0);
                        return 1;
                    }
                }
            } else if (winHeld) {
                if (down) s_winCombo = true;

                if (kb->vkCode == VK_SPACE && !ctrlHeld && !altHeld) {
                    if (down) {
                        SendDummyKey();
                        PostMessageW(tray, WM_APP_CYCLE_LANG, shiftHeld ? 1 : 0, 0);
                    }
                    return 1;
                }
                if (!ctrlHeld && !altHeld) {
                    UINT msg = 0;
                    if (kb->vkCode == 'R' && !shiftHeld) msg = WM_APP_OPEN_RUN;
                    else if (kb->vkCode == 'E' && !shiftHeld) msg = WM_APP_OPEN_EXPLORER;
                    else if (kb->vkCode == 'I' && !shiftHeld) msg = WM_APP_OPEN_SETTINGS;
                    else if (kb->vkCode == 'D' && !shiftHeld) msg = WM_APP_TOGGLE_DESKTOP;
                    else if (kb->vkCode == 'S' && shiftHeld) msg = WM_APP_OPEN_SNIP;
                    if (msg) {
                        if (down) {
                            SendDummyKey();
                            PostMessageW(tray, msg, 0, 0);
                        }
                        return 1;
                    }
                    if (!shiftHeld && WhShim_GetSettingInt(L"shell.winSnap", 1) != 0) {
                        if (kb->vkCode == 'M') {
                            if (down) {
                                SendDummyKey();
                                PostMessageW(tray, WM_APP_MINIMIZE_ALL, 0, 0);
                            }
                            return 1;
                        }
                        int snapDir = -1;
                        if (kb->vkCode == VK_LEFT) snapDir = 0;
                        else if (kb->vkCode == VK_RIGHT) snapDir = 1;
                        else if (kb->vkCode == VK_UP) snapDir = 2;
                        else if (kb->vkCode == VK_DOWN) snapDir = 3;
                        if (snapDir >= 0) {
                            if (down) {
                                SendDummyKey();
                                PostMessageW(tray, WM_APP_WIN_SNAP, static_cast<WPARAM>(snapDir), 0);
                            }
                            return 1;
                        }
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

LRESULT CALLBACK ShellHost::TrayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ShellHost*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ShellHost*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self) return DefWindowProcW(hWnd, msg, wParam, lParam);

    if (msg == self->m_msgSendTrayIcons && self->m_msgSendTrayIcons) {
        StandaloneIslandSendTrayIcons();
        return 0;
    }
    if (msg == self->m_msgWallpaperChanged && self->m_msgWallpaperChanged) {
        self->ReloadWallpaperNow(true);
        return 0;
    }
    if (self->m_shellMode && msg == self->m_msgShellHook && self->m_msgShellHook && wParam == HSHELL_APPCOMMAND) {
        const short cmd = GET_APPCOMMAND_LPARAM(lParam);
        if (cmd == APPCOMMAND_VOLUME_UP) {
            self->HandleVolumeAction(0, kVolSourceAppCmd);
            return TRUE;
        }
        if (cmd == APPCOMMAND_VOLUME_DOWN) {
            self->HandleVolumeAction(1, kVolSourceAppCmd);
            return TRUE;
        }
        if (cmd == APPCOMMAND_VOLUME_MUTE) {
            self->HandleVolumeAction(2, kVolSourceAppCmd);
            return TRUE;
        }
        return 0;
    }

    switch (msg) {
        case WM_APP_OPEN_START:
            ClipCursor(nullptr);
            AllowSetForegroundWindow(GetCurrentProcessId());
            if (self->m_onStartKey) {
                self->m_onStartKey();
            }
            StandaloneIslandTriggerLauncher();
            return 0;
        case WM_APP_ALTTAB_STEP:
            self->m_altTab.Step(wParam != 0);
            return 0;
        case WM_APP_ALTTAB_DONE:
            self->m_altTab.Commit(wParam != 0);
            return 0;
        case WM_APP_ALTTAB_CLOSE:
            self->m_altTab.CloseSelected();
            return 0;
        case WM_APP_OPEN_RUN:
            self->OpenRunDialog();
            return 0;
        case WM_APP_OPEN_EXPLORER:
            LaunchSiblingOrFallback(L"MacFinder.exe", nullptr, L"explorer.exe", nullptr);
            return 0;
        case WM_APP_OPEN_MONITOR:
            LaunchSiblingOrFallback(L"MacActivityMonitor.exe", nullptr, L"Taskmgr.exe", nullptr);
            return 0;
        case WM_APP_OPEN_SETTINGS:
            ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        case WM_APP_TOGGLE_DESKTOP:
            self->ToggleDesktop();
            return 0;
        case WM_APP_WIN_SNAP:
            self->SnapForegroundWindow(static_cast<int>(wParam));
            return 0;
        case WM_APP_MINIMIZE_ALL:
            self->MinimizeAllWindows();
            return 0;
        case WM_APP_OPEN_SNIP:
            LaunchSiblingOrFallback(L"MacSnip.exe", nullptr, L"ms-screenclip:", nullptr);
            return 0;
        case WM_APP_CYCLE_LANG:
            self->CycleKeyboardLayout(wParam != 0);
            return 0;
        case WM_APP_VOLUME_KEY:
            self->HandleVolumeAction(static_cast<int>(wParam),
                                     lParam ? static_cast<int>(lParam) : kVolSourceKbLL);
            return 0;
        case WM_APP_PREPARE_CLOSE_ANIM:
            GlobalWindowAnimator().CaptureCloseCandidateAsync(GetForegroundWindow());
            return 0;
        case WM_INPUT:
            if (self->m_shellMode) {
                self->HandleRawHidInput(reinterpret_cast<HRAWINPUT>(lParam));
                return 0;
            }
            break;
        case WM_APPCOMMAND:
            if (self->m_shellMode) {
                const short cmd = GET_APPCOMMAND_LPARAM(lParam);
                if (cmd == APPCOMMAND_VOLUME_UP) {
                    self->HandleVolumeAction(0, kVolSourceAppCmd);
                    return TRUE;
                }
                if (cmd == APPCOMMAND_VOLUME_DOWN) {
                    self->HandleVolumeAction(1, kVolSourceAppCmd);
                    return TRUE;
                }
                if (cmd == APPCOMMAND_VOLUME_MUTE) {
                    self->HandleVolumeAction(2, kVolSourceAppCmd);
                    return TRUE;
                }
            }
            break;
        case WM_APP_SYNC_WALLPAPER:
            self->SyncWallpaperWindows(wParam != 0);
            return 0;
        case WM_APP_RELOAD_WALLPAPER:
            self->ScheduleWallpaperReload();
            return 0;
        case WM_APP_GAME_LAUNCH_FOCUS: {
            HWND target = reinterpret_cast<HWND>(wParam);
            if (!target || !IsWindow(target) || target == self->m_lastPromotedGameHwnd) {
                return 0;
            }
            self->m_lastPromotedGameHwnd = target;
            if (g_altTabSwitching.load(std::memory_order_acquire)) {
                return 0;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(target, &pid);
            AllowSetForegroundWindow(pid ? pid : ASFW_ANY);

            RECT rc{};
            const bool expanded = GetWindowRect(target, &rc) &&
                                  (rc.right - rc.left) > 64 && (rc.bottom - rc.top) > 64;
            if (expanded) {
                if (GetForegroundWindow() != target) {
                    ForceActivateWindow(target);
                }
            } else {
                // Still 1x1 initializing DXGI: grant permission only and wait for expansion.
                self->m_pendingGameHwnd = target;
                self->m_pendingGameRetries = 8;
                SetTimer(hWnd, kGameLaunchFocusTimerId, 400, nullptr);
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            self->ScheduleDisplayLayoutSync(false);
            return 0;
        case WM_SETTINGCHANGE:
            if (IsWallpaperSettingChange(wParam, lParam)) {
                self->ScheduleWallpaperReload();
            }
            return 0;
        case WM_TIMER:
            if (wParam == kTrayBroadcastTimerId) {
                KillTimer(hWnd, kTrayBroadcastTimerId);
                self->BroadcastTaskbarCreated();
                return 0;
            }
            if (wParam == kWallpaperReloadTimerId || wParam == kWallpaperFollowupTimerId) {
                KillTimer(hWnd, wParam);
                self->ReloadWallpaperNow(false);
                return 0;
            }
            if (wParam == kDisplaySyncTimerId) {
                KillTimer(hWnd, kDisplaySyncTimerId);
                bool force = self->m_pendingForceSync;
                self->m_pendingForceSync = false;
                self->SyncWallpaperWindows(force);
                return 0;
            }
            if (wParam == kDisplaySyncFollowupTimerId) {
                KillTimer(hWnd, kDisplaySyncFollowupTimerId);
                self->SyncWallpaperWindows(false);
                return 0;
            }
            if (wParam == kGameLaunchFocusTimerId) {
                HWND target = self->m_pendingGameHwnd;
                if (!target || !IsWindow(target) || !IsWindowVisible(target) ||
                    self->m_pendingGameRetries <= 0 ||
                    g_altTabSwitching.load(std::memory_order_acquire)) {
                    KillTimer(hWnd, kGameLaunchFocusTimerId);
                    self->m_pendingGameHwnd = nullptr;
                    self->m_pendingGameRetries = 0;
                    return 0;
                }
                self->m_pendingGameRetries--;
                RECT rc{};
                const bool expanded = GetWindowRect(target, &rc) &&
                                      (rc.right - rc.left) > 64 && (rc.bottom - rc.top) > 64;
                if (!expanded) {
                    HWND fg = GetForegroundWindow();
                    DWORD fgPid = 0;
                    if (fg) GetWindowThreadProcessId(fg, &fgPid);
                    if (fgPid == GetCurrentProcessId()) {
                        DWORD pid = 0;
                        GetWindowThreadProcessId(target, &pid);
                        AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
                    }
                    if (self->m_pendingGameRetries <= 0) {
                        KillTimer(hWnd, kGameLaunchFocusTimerId);
                        self->m_pendingGameHwnd = nullptr;
                        self->m_pendingGameRetries = 0;
                    }
                    return 0;
                }
                KillTimer(hWnd, kGameLaunchFocusTimerId);
                self->m_pendingGameHwnd = nullptr;
                self->m_pendingGameRetries = 0;
                if (GetForegroundWindow() != target) {
                    ForceActivateWindow(target);
                }
                return 0;
            }
            break;
        case WM_COPYDATA: {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            LRESULT ipcRes = 0;
            bool shouldBroadcast = false;
            if (StandaloneIslandHandleTaskbarIpc(reinterpret_cast<HWND>(wParam), cds,
                                                 &ipcRes, &shouldBroadcast)) {
                if (shouldBroadcast) {
                    self->BroadcastTaskbarCreated();
                }
                return ipcRes;
            }
            HWND realTb = self->m_realExplorerTrayWnd;
            if (realTb && !IsWindow(realTb)) {
                realTb = nullptr;
                self->m_realExplorerTrayWnd = nullptr;
            }
            if (cds && cds->dwData == 3) {
                if (LRESULT r = StandaloneIslandHandleTrayRect(cds, true, false)) {
                    return r;
                }
                DWORD_PTR fwdRes = 0;
                if (realTb && SendMessageTimeoutW(realTb, WM_COPYDATA, wParam, lParam,
                                                  SMTO_ABORTIFHUNG | SMTO_NORMAL, 100, &fwdRes) &&
                    fwdRes) {
                    return static_cast<LRESULT>(fwdRes);
                }
                if (LRESULT r = StandaloneIslandHandleTrayRect(cds, false, false)) {
                    return r;
                }
                if (LRESULT r = StandaloneIslandHandleTrayRect(cds, false, true)) {
                    return r;
                }
                return 0;
            }
            if (cds && cds->dwData == 1) {
                DWORD_PTR fwdRes = TRUE;
                BOOL fwdOk = FALSE;
                if (realTb) {
                    fwdOk = SendMessageTimeoutW(realTb, WM_COPYDATA, wParam, lParam,
                                                SMTO_ABORTIFHUNG | SMTO_NORMAL, 100, &fwdRes);
                }
                StandaloneIslandHandleTrayCopyData(cds);
                return (realTb && fwdOk) ? static_cast<LRESULT>(fwdRes) : TRUE;
            }
            if (realTb && cds) {
                DWORD_PTR fwdRes = 0;
                if (SendMessageTimeoutW(realTb, WM_COPYDATA, wParam, lParam,
                                        SMTO_ABORTIFHUNG | SMTO_NORMAL, 100, &fwdRes)) {
                    return static_cast<LRESULT>(fwdRes);
                }
            }
            break;
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK ShellHost::WallpaperWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<ShellHost*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ShellHost*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self) return DefWindowProcW(hWnd, msg, wParam, lParam);

    if (msg == self->m_msgWallpaperChanged && self->m_msgWallpaperChanged) {
        self->ReloadWallpaperNow(true);
        return 0;
    }

    if ((msg == WM_APP_DESKTOP_REFRESH || (self->m_msgDesktopLimit && msg == self->m_msgDesktopLimit)) && self->m_primaryWallpaperWnd) {
        LRESULT iconRes = 0;
        if (self->m_desktopIcons.HandleParentMessage(self->m_primaryWallpaperWnd, WM_APP_DESKTOP_REFRESH, wParam, lParam, &iconRes)) {
            return iconRes;
        }
    }

    if (hWnd == self->m_primaryWallpaperWnd) {
        if (msg == maci18n::GetLangChangedMessage() || msg == macui::GetGradientThemeChangedMessage()) {
            self->m_desktopIcons.Refresh();
            return 0;
        }
        LRESULT iconRes = 0;
        if (self->m_desktopIcons.HandleParentMessage(hWnd, msg, wParam, lParam, &iconRes)) {
            return iconRes;
        }
    }

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return (hWnd == self->m_primaryWallpaperWnd) ? MA_ACTIVATE : MA_NOACTIVATE;
        case WM_ACTIVATE:
            if (hWnd == self->m_primaryWallpaperWnd && LOWORD(wParam) != WA_INACTIVE) {
                AllowSetForegroundWindow(ASFW_ANY);
                self->m_desktopIcons.FocusList();
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            if (hWnd == self->m_primaryWallpaperWnd) {
                self->m_desktopIcons.FocusList();
            }
            return 0;
        case WM_ERASEBKGND:
            if (WindowFromDC(reinterpret_cast<HDC>(wParam)) != hWnd) {
                self->PaintWallpaper(hWnd, reinterpret_cast<HDC>(wParam));
            }
            return 1;
        case WM_PRINTCLIENT:
            self->PaintWallpaper(hWnd, reinterpret_cast<HDC>(wParam));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hWnd, &ps);
            self->PaintWallpaper(hWnd, hdc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_SIZE:
            if (hWnd == self->m_primaryWallpaperWnd) {
                self->m_desktopIcons.Resize();
            }
            return 0;
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
            self->ScheduleDisplayLayoutSync(false);
            return 0;
        case WM_SETTINGCHANGE:
            if (IsWallpaperSettingChange(wParam, lParam)) {
                self->ScheduleWallpaperReload();
            }
            return 0;
        case WM_WINDOWPOSCHANGING: {
            auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
            wp->hwndInsertAfter = HWND_BOTTOM;
            return 0;
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
