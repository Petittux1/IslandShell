#include <windows.h>
#include <dwmapi.h>

#include <cstdint>
#include <cwchar>

#include "anim_hook_shared.h"

namespace {

constexpr PCWSTR kCloakedProp = L"MacAnim_Cloaked";
constexpr PCWSTR kClosingProp = L"MacAnim_Closing";

DWORD g_pid = 0;
UINT g_msgCloak = 0;
UINT g_msgUncloak = 0;

HANDLE g_mapHandle = nullptr;
const AnimHookSharedState* g_state = nullptr;

void CloseSharedState() {
    if (g_state) {
        UnmapViewOfFile(g_state);
        g_state = nullptr;
    }
    if (g_mapHandle) {
        CloseHandle(g_mapHandle);
        g_mapHandle = nullptr;
    }
}

const AnimHookSharedState* GetSharedState() {
    if (g_state) {
        if (g_state->magic == kAnimHookMagic) {
            return g_state;
        }
        CloseSharedState();
    }
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, kAnimHookMapName);
    if (!hMap) return nullptr;
    auto* ptr = static_cast<const AnimHookSharedState*>(
        MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(AnimHookSharedState)));
    if (!ptr) {
        CloseHandle(hMap);
        return nullptr;
    }
    if (ptr->magic != kAnimHookMagic) {
        UnmapViewOfFile(ptr);
        CloseHandle(hMap);
        return nullptr;
    }
    g_mapHandle = hMap;
    g_state = ptr;
    return g_state;
}

void UncloakSelf(HWND hwnd) {
    if (!hwnd) return;
    if (GetPropW(hwnd, kCloakedProp)) {
        BOOL no = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
        RemovePropW(hwnd, kCloakedProp);
    }
}

bool IsExcludedClass(HWND hwnd) {
    WCHAR cls[128]{};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return true;
    static const PCWSTR kBlocked[] = {
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Progman",
        L"WorkerW",
        L"SysListView32",
        L"#32768",
        L"tooltips_class32",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"Windows.UI.Core.CoreWindow",
        L"Xaml_WindowedPopupClass",
    };
    for (PCWSTR b : kBlocked) {
        if (_wcsicmp(cls, b) == 0) return true;
    }
    if (wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return true;
    }
    return false;
}

bool IsFullscreenBounds(HWND hwnd, int w, int h) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!mon) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return false;
    const int mw = mi.rcMonitor.right - mi.rcMonitor.left;
    const int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
    return (w >= mw - 4 && h >= mh - 4);
}

bool IsEligibleHookWindow(HWND hwnd, int candW, int candH) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (style & WS_CHILD) return false;
    if (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
    if ((style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0) return false;
    if (IsExcludedClass(hwnd)) return false;
    if (candW < 160 || candH < 120) return false;
    if (IsFullscreenBounds(hwnd, candW, candH)) return false;
    return true;
}

}  // namespace

BOOL APIENTRY DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hInst);
        g_pid = GetCurrentProcessId();
        g_msgCloak = RegisterWindowMessageW(kAnimHookCloakMsg);
        g_msgUncloak = RegisterWindowMessageW(kAnimHookUncloakMsg);
    } else if (reason == DLL_PROCESS_DETACH) {
        CloseSharedState();
    }
    return TRUE;
}

extern "C" __declspec(dllexport)
LRESULT CALLBACK MacAnimCallWndProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode < 0 || !lParam) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const auto* cwp = reinterpret_cast<const CWPSTRUCT*>(lParam);
    const UINT msg = cwp->message;

    // Ultra-fast reject (~5 ns) for 99.99% of messages.
    if (msg != WM_WINDOWPOSCHANGING && msg != WM_DESTROY &&
        msg != g_msgCloak && msg != g_msgUncloak) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    HWND hwnd = cwp->hwnd;
    if (msg == g_msgUncloak) {
        BOOL no = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
        RemovePropW(hwnd, kCloakedProp);
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == g_msgCloak) {
        BOOL yes = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes)))) {
            SetPropW(hwnd, kCloakedProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const AnimHookSharedState* st = GetSharedState();
    if (!st || !st->active || st->hostPid == g_pid) {
        UncloakSelf(hwnd);
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    HWND hostHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(st->hostHwnd));
    if (!hostHwnd || !IsWindow(hostHwnd)) {
        UncloakSelf(hwnd);
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == WM_WINDOWPOSCHANGING) {
        const auto* wp = reinterpret_cast<const WINDOWPOS*>(cwp->lParam);
        if (!wp) return CallNextHookEx(nullptr, nCode, wParam, lParam);

        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const bool isVisible = IsWindowVisible(hwnd) != FALSE;
        const bool isIconic = IsIconic(hwnd) != FALSE;

        // Case A: Opening / showing a hidden window (including tray re-opens!)
        if ((wp->flags & SWP_SHOWWINDOW) && !isVisible && !isIconic && st->openEnabled) {
            RemovePropW(hwnd, kClosingProp);
            int candW = 0, candH = 0;
            if (!(wp->flags & SWP_NOSIZE) && wp->cx > 0 && wp->cy > 0) {
                candW = wp->cx;
                candH = wp->cy;
            } else {
                RECT rc{};
                if (GetWindowRect(hwnd, &rc)) {
                    candW = rc.right - rc.left;
                    candH = rc.bottom - rc.top;
                }
            }
            if (!GetPropW(hwnd, kCloakedProp) && IsEligibleHookWindow(hwnd, candW, candH)) {
                BOOL yes = TRUE;
                DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
                if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes)))) {
                    SetPropW(hwnd, kCloakedProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                    if (!PostMessageW(hostHwnd, WM_MACANIM_HOOK_OPEN,
                                      reinterpret_cast<WPARAM>(hwnd), 0)) {
                        // Safety fallback: never leave a window stuck cloaked if IPC is rejected.
                        BOOL no = FALSE;
                        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
                        RemovePropW(hwnd, kCloakedProp);
                    }
                }
            }
        }
        // Case B: Hiding / closing a visible non-minimized window
        else if ((wp->flags & SWP_HIDEWINDOW) && isVisible && !isIconic &&
                 !(style & WS_MINIMIZE) && st->closeEnabled) {
            if (!GetPropW(hwnd, kCloakedProp) && !GetPropW(hwnd, kClosingProp)) {
                RECT rc{};
                if (GetWindowRect(hwnd, &rc) &&
                    IsEligibleHookWindow(hwnd, rc.right - rc.left, rc.bottom - rc.top)) {
                    SetPropW(hwnd, kClosingProp,
                             reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                    BOOL yes = TRUE;
                    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
                    DWORD_PTR res = 0;
                    SendMessageTimeoutW(hostHwnd, WM_MACANIM_HOOK_CLOSE_PREP,
                                        reinterpret_cast<WPARAM>(hwnd), 0,
                                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, &res);
                }
            }
        }
    } else if (msg == WM_DESTROY) {
        if (st->closeEnabled && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
            !GetPropW(hwnd, kCloakedProp) && !GetPropW(hwnd, kClosingProp)) {
            RECT rc{};
            if (GetWindowRect(hwnd, &rc) &&
                IsEligibleHookWindow(hwnd, rc.right - rc.left, rc.bottom - rc.top)) {
                SetPropW(hwnd, kClosingProp,
                         reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                BOOL yes = TRUE;
                DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
                DWORD_PTR res = 0;
                SendMessageTimeoutW(hostHwnd, WM_MACANIM_HOOK_CLOSE_PREP,
                                    reinterpret_cast<WPARAM>(hwnd), 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, &res);
            }
        }
        RemovePropW(hwnd, kCloakedProp);
        RemovePropW(hwnd, kClosingProp);
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}
