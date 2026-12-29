#include <windows.h>
#include <dwmapi.h>

#include <cstdint>
#include <cwchar>

#include "anim_hook_shared.h"

namespace {

constexpr PCWSTR kCloakedProp = L"MacAnim_Cloaked";
constexpr PCWSTR kCloakedAtProp = L"MacAnim_CloakedAt";
constexpr PCWSTR kAlphaCloakedProp = L"MacAnim_AlphaCloaked";
constexpr PCWSTR kSeenShownProp = L"MacAnim_SeenShown";
constexpr PCWSTR kClosingProp = L"MacAnim_Closing";
constexpr DWORD kMaxCloakMs = 2000;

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

bool CloakSelf(HWND hwnd, bool allowAlphaBackup = false) {
    if (!hwnd) return false;
    DWORD stamp = GetTickCount();
    if (stamp == 0) stamp = 1u;
    SetPropW(hwnd, kCloakedProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
    SetPropW(hwnd, kCloakedAtProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(stamp)));
    BOOL yes = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
    if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes)))) {
        if (allowAlphaBackup) {
            // Do NOT add WS_EX_LAYERED to windows using Win11 Acrylic/Mica system backdrops —
            // toggling WS_EX_LAYERED destroys DWMWA_SYSTEMBACKDROP_TYPE composition (turns flat gray).
            DWORD backdropType = 0;
            const bool hasSystemBackdrop =
                (SUCCEEDED(DwmGetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38),
                                                 &backdropType, sizeof(backdropType))) &&
                 backdropType >= 2) ||
                GetPropW(hwnd, L"MacAcrylicFallback") != nullptr;
            const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (!hasSystemBackdrop && (ex & (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP)) == 0) {
                SetPropW(hwnd, kAlphaCloakedProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
                if ((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0) {
                    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
                } else {
                    RemovePropW(hwnd, kAlphaCloakedProp);
                }
            }
        }
        return true;
    }
    RemovePropW(hwnd, kCloakedProp);
    RemovePropW(hwnd, kCloakedAtProp);
    return false;
}

void RefreshSystemBackdropAfterUncloak(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    DWORD curBackdrop = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38),
                                        &curBackdrop, sizeof(curBackdrop))) &&
        curBackdrop >= 2) {
        DWORD none = 1u;
        DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &none, sizeof(none));
        DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &curBackdrop, sizeof(curBackdrop));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else if (GetPropW(hwnd, L"MacAcrylicFallback") != nullptr) {
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

void UncloakSelf(HWND hwnd) {
    if (!hwnd) return;
    if (GetPropW(hwnd, kAlphaCloakedProp)) {
        RemovePropW(hwnd, kAlphaCloakedProp);
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_LAYERED) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        }
    }
    if (GetPropW(hwnd, kCloakedProp) || GetPropW(hwnd, kCloakedAtProp)) {
        BOOL no = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
        RemovePropW(hwnd, kCloakedProp);
        RemovePropW(hwnd, kCloakedAtProp);
        RefreshSystemBackdropAfterUncloak(hwnd);
    }
}

bool IsCloakStale(HWND hwnd) {
    if (!hwnd) return false;
    const uintptr_t raw = reinterpret_cast<uintptr_t>(GetPropW(hwnd, kCloakedAtProp));
    // Orphaned/legacy cloak from an older session without timestamp: always heal immediately.
    if (raw == 0) return true;
    const DWORD stamped = static_cast<DWORD>(raw);
    const int32_t elapsed = static_cast<int32_t>(GetTickCount() - stamped);
    return elapsed > static_cast<int32_t>(kMaxCloakMs);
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
        L"OperationStatusWindow",
        L"MacFinder_QuickLook",
        L"MacFinder_NewShortcutDlg",
        L"MacFinder_BulkRenameDlg",
        L"RiotWindowClass",
        L"RCLIENT",
    };
    for (PCWSTR b : kBlocked) {
        if (_wcsicmp(cls, b) == 0) return true;
    }
    if (_wcsicmp(cls, L"#32770") == 0 && GetWindow(hwnd, GW_OWNER) != nullptr) {
        return true;
    }
    if (wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return true;
    }
    return false;
}

bool IsFullscreenBounds(HWND hwnd, int w, int h) {
    if (IsZoomed(hwnd) || (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_MAXIMIZE) != 0) return false;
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
    const bool checkPaint = (msg == WM_PAINT || msg == WM_NCPAINT);
    if (!checkPaint &&
        msg != WM_WINDOWPOSCHANGING && msg != WM_WINDOWPOSCHANGED &&
        msg != WM_SHOWWINDOW && msg != WM_ACTIVATE && msg != WM_SETFOCUS &&
        msg != WM_DESTROY && msg != g_msgCloak && msg != g_msgUncloak) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    HWND hwnd = cwp->hwnd;
    if (checkPaint) {
        const AnimHookSharedState* stPaint = g_state;
        if (!stPaint || stPaint->magic != kAnimHookMagic || stPaint->activeOpenAnims <= 0) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }
        if (GetPropW(hwnd, kCloakedProp)) {
            if (IsCloakStale(hwnd)) {
                UncloakSelf(hwnd);
            } else {
                DWORD cloaked = 0;
                if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
                    cloaked == 0) {
                    BOOL yes = TRUE;
                    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes));
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == g_msgUncloak) {
        if (GetPropW(hwnd, kAlphaCloakedProp)) {
            RemovePropW(hwnd, kAlphaCloakedProp);
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (ex & WS_EX_LAYERED) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
            }
        }
        BOOL no = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
        RemovePropW(hwnd, kCloakedProp);
        RemovePropW(hwnd, kCloakedAtProp);
        RefreshSystemBackdropAfterUncloak(hwnd);
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == g_msgCloak) {
        CloakSelf(hwnd, false);
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    // Self-healing watchdog: never leave a window stuck cloaked if IPC fails or times out.
    if ((msg == WM_ACTIVATE || msg == WM_SETFOCUS ||
         msg == WM_WINDOWPOSCHANGING || msg == WM_WINDOWPOSCHANGED) &&
        GetPropW(hwnd, kCloakedProp) && IsCloakStale(hwnd)) {
        UncloakSelf(hwnd);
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

    // Anti-self-uncloak for Electron / VS Code: re-apply cloak immediately if app cleared it during open animation.
    if (msg == WM_WINDOWPOSCHANGED || msg == WM_ACTIVATE) {
        if (GetPropW(hwnd, kCloakedProp) && !IsCloakStale(hwnd)) {
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
                cloaked == 0) {
                BOOL yes = TRUE;
                DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes));
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == WM_SETFOCUS) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == WM_SHOWWINDOW) {
        if (cwp->wParam == TRUE && cwp->lParam == 0 && !IsIconic(hwnd) && st->openEnabled) {
            RemovePropW(hwnd, kClosingProp);
            RECT rc{};
            const bool needOpen = (!IsWindowVisible(hwnd) || !GetPropW(hwnd, kSeenShownProp));
            if (needOpen && !GetPropW(hwnd, kCloakedProp) && GetWindowRect(hwnd, &rc) &&
                IsEligibleHookWindow(hwnd, rc.right - rc.left, rc.bottom - rc.top)) {
                SetPropW(hwnd, kSeenShownProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                if (CloakSelf(hwnd, true)) {
                    if (!PostMessageW(hostHwnd, WM_MACANIM_HOOK_OPEN,
                                      reinterpret_cast<WPARAM>(hwnd), 0)) {
                        UncloakSelf(hwnd);
                    }
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (msg == WM_WINDOWPOSCHANGING) {
        const auto* wp = reinterpret_cast<const WINDOWPOS*>(cwp->lParam);
        if (!wp) return CallNextHookEx(nullptr, nCode, wParam, lParam);

        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const bool isVisible = IsWindowVisible(hwnd) != FALSE;
        const bool isIconic = IsIconic(hwnd) != FALSE;

        // Case A1: Opening / showing a hidden or first-seen WS_VISIBLE window (incl. tray re-opens)
        if ((wp->flags & SWP_SHOWWINDOW) && (!isVisible || !GetPropW(hwnd, kSeenShownProp)) &&
            !isIconic && st->openEnabled) {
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
                SetPropW(hwnd, kSeenShownProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                if (CloakSelf(hwnd, true)) {
                    if (!PostMessageW(hostHwnd, WM_MACANIM_HOOK_OPEN,
                                      reinterpret_cast<WPARAM>(hwnd), 0)) {
                        // Safety fallback: never leave a window stuck cloaked if IPC is rejected.
                        UncloakSelf(hwnd);
                    }
                }
            }
        }
        // Case A2: First real-size transition for windows shown at <160x120 then resized (e.g. Electron)
        else if (isVisible && !isIconic && !GetPropW(hwnd, kSeenShownProp) &&
                 !(wp->flags & SWP_NOSIZE) && wp->cx >= 160 && wp->cy >= 120 &&
                 st->openEnabled) {
            if (!GetPropW(hwnd, kCloakedProp) && IsEligibleHookWindow(hwnd, wp->cx, wp->cy)) {
                SetPropW(hwnd, kSeenShownProp, reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
                if (CloakSelf(hwnd, true)) {
                    if (!PostMessageW(hostHwnd, WM_MACANIM_HOOK_OPEN,
                                      reinterpret_cast<WPARAM>(hwnd), 0)) {
                        UncloakSelf(hwnd);
                    }
                }
            }
        }
        // Case B: Hiding / closing a visible non-minimized window
        else if ((wp->flags & SWP_HIDEWINDOW) && isVisible && !isIconic &&
                 !(style & WS_MINIMIZE) && st->closeEnabled) {
            RemovePropW(hwnd, kSeenShownProp);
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
        else if ((wp->flags & SWP_HIDEWINDOW) && isVisible && !isIconic && !(style & WS_MINIMIZE)) {
            RemovePropW(hwnd, kSeenShownProp);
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
        RemovePropW(hwnd, kSeenShownProp);
        RemovePropW(hwnd, kAlphaCloakedProp);
        RemovePropW(hwnd, kCloakedProp);
        RemovePropW(hwnd, kCloakedAtProp);
        RemovePropW(hwnd, kClosingProp);
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}
