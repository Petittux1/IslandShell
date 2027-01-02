#pragma once

#include <windows.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <wrl/client.h>

#include "anim_hook/anim_hook_shared.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace macui {

// Core dark graphite & liquid glass palette tokens
inline constexpr COLORREF kCanvasColorRef = RGB(20, 21, 26);
inline constexpr COLORREF kSidebarColorRef = RGB(24, 26, 32);
inline constexpr COLORREF kTitlebarColorRef = RGB(26, 28, 35);
inline constexpr COLORREF kSurfaceColorRef = RGB(36, 39, 48);
inline constexpr COLORREF kBorderColorRef = RGB(64, 68, 80);
inline constexpr COLORREF kTextPrimaryRef = RGB(245, 246, 248);
inline constexpr COLORREF kTextSecondaryRef = RGB(165, 170, 184);
inline constexpr COLORREF kTextMutedRef = RGB(112, 118, 132);
inline constexpr COLORREF kAccentRef = RGB(10, 132, 255);
inline constexpr COLORREF kSelectionBgRef = RGB(28, 66, 114);

inline D2D1_COLOR_F D2DColor(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        alpha);
}

inline D2D1_COLOR_F kCanvasD2D() { return D2DColor(0x14151A, 1.0f); }
inline D2D1_COLOR_F kGlassTitleTintD2D() { return D2DColor(0x0B0D12, 0.74f); }
inline D2D1_COLOR_F kGlassSidebarTintD2D() { return D2DColor(0x0C0E14, 0.68f); }
inline D2D1_COLOR_F kSidebarD2D() { return D2DColor(0x181A20, 1.0f); }
inline D2D1_COLOR_F kTitlebarD2D() { return D2DColor(0x1A1C23, 1.0f); }
inline D2D1_COLOR_F kSurfaceD2D() { return D2DColor(0x262933, 0.72f); }
inline D2D1_COLOR_F kSurfaceSolidD2D() { return D2DColor(0x242730, 1.0f); }
inline D2D1_COLOR_F kSurfaceHoverD2D() { return D2DColor(0xFFFFFF, 0.11f); }
inline D2D1_COLOR_F kBorderHairlineD2D() { return D2DColor(0xFFFFFF, 0.09f); }
inline D2D1_COLOR_F kHoverOverlayD2D() { return D2DColor(0xFFFFFF, 0.08f); }
inline D2D1_COLOR_F kSelectionFillD2D() { return D2DColor(0x0A84FF, 0.25f); }
inline D2D1_COLOR_F kAccentD2D() { return D2DColor(0x0A84FF, 1.0f); }
inline D2D1_COLOR_F kTextPrimaryD2D() { return D2DColor(0xF5F6F8, 1.0f); }
inline D2D1_COLOR_F kTextSecondaryD2D() { return D2DColor(0xA5AAB8, 1.0f); }
inline D2D1_COLOR_F kTextMutedD2D() { return D2DColor(0x707684, 1.0f); }

// Semantic hardware / action colors
inline D2D1_COLOR_F kCpuBlueD2D() { return D2DColor(0x0A84FF, 1.0f); }
inline D2D1_COLOR_F kMemGreenD2D() { return D2DColor(0x30D158, 1.0f); }
inline D2D1_COLOR_F kGpu0PurpleD2D() { return D2DColor(0xBF5AF2, 1.0f); }
inline D2D1_COLOR_F kGpu1CyanD2D() { return D2DColor(0x64D2FF, 1.0f); }
inline D2D1_COLOR_F kDiskOrangeD2D() { return D2DColor(0xFF9F0A, 1.0f); }
inline D2D1_COLOR_F kNetTealD2D() { return D2DColor(0x40C8E0, 1.0f); }
inline D2D1_COLOR_F kDangerRedD2D() { return D2DColor(0xFF453A, 1.0f); }

// Spacing scale (multiples of 4 DIP)
inline constexpr float kSpace4 = 4.0f;
inline constexpr float kSpace8 = 8.0f;
inline constexpr float kSpace12 = 12.0f;
inline constexpr float kSpace16 = 16.0f;
inline constexpr float kSpace20 = 20.0f;
inline constexpr float kSpace24 = 24.0f;

// Traffic light layout constants (in DIP)
inline constexpr float kTrafficLeftMargin = 16.0f;
inline constexpr float kTrafficRadius = 6.2f;
inline constexpr float kTrafficSpacing = 20.0f;

// Fonts
inline constexpr PCWSTR kFontUi = L"Microsoft YaHei UI";
inline constexpr PCWSTR kFontMono = L"Consolas";
inline constexpr PCWSTR kFontIcon = L"Segoe Fluent Icons";

inline void EnableMacDarkModeForApp() {
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    using SetPreferredAppMode_t = int(WINAPI*)(int);
    using FlushMenuThemes_t = void(WINAPI*)();
    if (auto fn = reinterpret_cast<SetPreferredAppMode_t>(
            GetProcAddress(ux, MAKEINTRESOURCEA(135)))) {
        fn(2);
    }
    if (auto flush = reinterpret_cast<FlushMenuThemes_t>(
            GetProcAddress(ux, MAKEINTRESOURCEA(136)))) {
        flush();
    }
}

struct SystemTransparencyStatus {
    bool windowsTransparencyEnabled = true;
    bool energySaverOn = false;
    bool highContrastOn = false;
    bool HasBlocker() const { return !windowsTransparencyEnabled || energySaverOn || highContrastOn; }
};

inline SystemTransparencyStatus QuerySystemTransparencyStatus() {
    SystemTransparencyStatus st{};
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        st.windowsTransparencyEnabled = (val != 0);
    }
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        st.energySaverOn = (sps.SystemStatusFlag != 0);
    }
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        st.highContrastOn = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return st;
}

inline bool EnableWindowsTransparencyEffects() {
    DWORD one = 1;
    LSTATUS st = RegSetKeyValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency", REG_DWORD, &one, sizeof(one));
    if (st != ERROR_SUCCESS) return false;
    // Broadcast asynchronously so UI thread never stalls on a hung top-level window.
    // Dynamic Island listens for WM_SETTINGCHANGE("ImmersiveColorSet") and calls RenewAllGlass().
    HANDLE th = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                            reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                            SMTO_ABORTIFHUNG, 500, &res);
        return 0;
    }, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
    return true;
}

inline bool ApplyWin10AcrylicFallback(HWND hwnd, bool enable) {
    if (!hwnd) return false;
    struct AccentPolicy {
        int state;
        int flags;
        DWORD color;
        int animationId;
    };
    struct WinCompAttrData {
        int attrib;
        void* pvData;
        SIZE_T cbData;
    };
    using SetWca_t = BOOL(WINAPI*)(HWND, WinCompAttrData*);
    static const auto fn = reinterpret_cast<SetWca_t>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    if (!fn) return false;
    // State 4 = ACCENT_ENABLE_ACRYLICBLURBEHIND, 0 = ACCENT_DISABLED.
    // Non-zero low alpha (0x01) activates DWM blur on Win10/21H2 while letting our D2D layer control tint.
    AccentPolicy policy{enable ? 4 : 0, 0, enable ? 0x0112141Cu : 0u, 0};
    WinCompAttrData data{19 /* WCA_ACCENT_POLICY */, &policy, sizeof(policy)};
    BOOL ok = fn(hwnd, &data);
    if (enable && ok) {
        SetPropW(hwnd, L"MacAcrylicFallback", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(hwnd, L"MacAcrylicFallback");
    }
    return ok != FALSE;
}

inline void ApplyMacLiquidGlassBackdrop(HWND hwnd, const MARGINS& glassMargins,
                                        bool enableAcrylic = true, bool forceRefresh = false,
                                        bool enableTransparentGlass = false) {
    if (!hwnd) return;
    if (HMODULE ux = GetModuleHandleW(L"uxtheme.dll")) {
        using AllowDarkModeForWindow_t = BOOL(WINAPI*)(HWND, BOOL);
        if (auto fn = reinterpret_cast<AllowDarkModeForWindow_t>(
                GetProcAddress(ux, MAKEINTRESOURCEA(133)))) {
            fn(hwnd, TRUE);
        }
    }
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(20), &dark, sizeof(dark));
    DWORD corner = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(33), &corner, sizeof(corner));
    COLORREF border = kBorderColorRef;
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &border, sizeof(border));
    // Leaving HyperGlass (empty BlurBehind) straight to Acrylic leaves DWM painting a black sheet:
    // pass through a clean "opaque" state first (verified by pixel readback).
    if (!enableTransparentGlass && GetPropW(hwnd, L"MacHgTransparent")) {
        RemovePropW(hwnd, L"MacHgTransparent");
        if (GetPropW(hwnd, L"MacAcrylicFallback")) {
            ApplyWin10AcrylicFallback(hwnd, false);
        }
        DWORD none = 1u;
        DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &none, sizeof(none));
        DwmExtendFrameIntoClientArea(hwnd, &glassMargins);
        DWM_BLURBEHIND off{};
        off.dwFlags = DWM_BB_ENABLE;
        off.fEnable = FALSE;
        DwmEnableBlurBehindWindow(hwnd, &off);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        DwmFlush();
    }
    const bool enteringTransparentGlass = enableTransparentGlass && !GetPropW(hwnd, L"MacHgTransparent");
    if (enableTransparentGlass) {
        SetPropW(hwnd, L"MacHgTransparent", reinterpret_cast<HANDLE>(1));
    }
    // Tells the dock animator that this window only looks final once DWM composed its backdrop
    // (HyperGlass underlay or Acrylic): its open animation uses a composited capture.
    if (enableAcrylic || enableTransparentGlass) {
        SetPropW(hwnd, L"MacAnim_CompositeOpen", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(hwnd, L"MacAnim_CompositeOpen");
    }
    if (enableAcrylic && forceRefresh) {
        DWORD none = 1u;  // DWMSBT_NONE — forces DWM to rebuild Acrylic after DWMWA_CLOAK
        DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &none, sizeof(none));
    }
    DWORD backdrop = enableAcrylic ? 3u : 1u;  // 3 = DWMSBT_TRANSIENTWINDOW (Win11 22H2+ Acrylic), 1 = DWMSBT_NONE
    const HRESULT hrSb = DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &backdrop, sizeof(backdrop));
    if (enableAcrylic && FAILED(hrSb)) {
        // Windows 10 & Windows 11 21H2 (build < 22621) do not implement DWMWA_SYSTEMBACKDROP_TYPE (38).
        ApplyWin10AcrylicFallback(hwnd, true);
    } else if (GetPropW(hwnd, L"MacAcrylicFallback")) {
        ApplyWin10AcrylicFallback(hwnd, false);
    }
    DwmExtendFrameIntoClientArea(hwnd, &glassMargins);
    if (enableTransparentGlass) {
        // On Win11, DWMSBT_NONE + ExtendFrame renders an opaque black sheet unless
        // BlurBehind is enabled with an empty region (0x0 -> per-pixel alpha pass-through,
        // zero DWM blur, lets the HyperGlass DComp underlay shine through cleanly).
        HRGN emptyRgn = CreateRectRgn(0, 0, -1, -1);
        DWM_BLURBEHIND bb{};
        bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
        bb.fEnable = TRUE;
        bb.hRgnBlur = emptyRgn;
        DwmEnableBlurBehindWindow(hwnd, &bb);
        if (emptyRgn) DeleteObject(emptyRgn);
        // A window already shown keeps its opaque redirection surface (black sheet) until DWM
        // reallocates it on a size change; SWP_FRAMECHANGED alone is not enough (pixel-verified).
        // shortcut: a window hidden during the switch is not bounced, if it shows black later, bounce on show.
        RECT wr{};
        if (enteringTransparentGlass && IsWindowVisible(hwnd) && !IsIconic(hwnd) && GetWindowRect(hwnd, &wr)) {
            const UINT f = SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
            SetWindowPos(hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top + 1, f);
            SetWindowPos(hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, f);
        }
    } else {
        DWM_BLURBEHIND bb{};
        bb.dwFlags = DWM_BB_ENABLE;
        bb.fEnable = FALSE;
        DwmEnableBlurBehindWindow(hwnd, &bb);
    }
}

inline void ApplyMacDarkWindowFrame(HWND hwnd) {
    MARGINS m{0, 0, 1, 0};
    ApplyMacLiquidGlassBackdrop(hwnd, m);
}

inline constexpr UINT_PTR kAnimUncloakFailsafeTimerId = 0x4D41;

inline void RefreshSystemBackdropAfterUncloak(HWND hwnd) {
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
        ApplyWin10AcrylicFallback(hwnd, false);
        ApplyWin10AcrylicFallback(hwnd, true);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

inline void UncloakWindowForOpenAnim(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    KillTimer(hwnd, kAnimUncloakFailsafeTimerId);
    if (GetPropW(hwnd, L"MacAnim_AlphaCloaked")) {
        RemovePropW(hwnd, L"MacAnim_AlphaCloaked");
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_LAYERED) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        }
    }
    if (GetPropW(hwnd, L"MacAnim_Cloaked") || GetPropW(hwnd, L"MacAnim_CloakedAt")) {
        BOOL no = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &no, sizeof(no));
        RemovePropW(hwnd, L"MacAnim_Cloaked");
        RemovePropW(hwnd, L"MacAnim_CloakedAt");
    }
    RefreshSystemBackdropAfterUncloak(hwnd);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

inline bool HandleOpenAnimUncloakMessage(HWND hwnd, UINT msg, WPARAM wParam) {
    static const UINT s_msgUncloak = RegisterWindowMessageW(kAnimHookUncloakMsg);
    if (msg == s_msgUncloak || (msg == WM_TIMER && wParam == kAnimUncloakFailsafeTimerId)) {
        UncloakWindowForOpenAnim(hwnd);
        return true;
    }
    return false;
}

// Glass windows (HyperGlass underlay or DWM Acrylic) have no opaque backing of their own: the
// final look only exists once DWM composes them. For the open animation the dock uncloaks the
// window for one composited capture while an opaque cover showing the desktop hides it, then
// cloaks it again. Phases: 0 = before uncloak (make glass capturable), 1 = after uncloak,
// 2 = before recloak, 3 = after recloak. Set by the app once its HyperGlass host is attached.
inline std::function<void(int)>& GlassExposeHandler() {
    static std::function<void(int)> handler;
    return handler;
}

inline bool HandleGlassExposeMessage(HWND hwnd, UINT msg, WPARAM wParam) {
    static const UINT s_msgExpose = RegisterWindowMessageW(kAnimHookGlassExposeMsg);
    if (msg != s_msgExpose) return false;
    const int phase = static_cast<int>(wParam);
    auto& handler = GlassExposeHandler();
    if (phase == 0 || phase == 2) {
        if (handler) handler(phase);
        return true;
    }
    const bool cloak = (phase == 3);
    if (cloak && handler) {
        // Hide the underlay immediately alongside cloaking the window so it never lingers a frame.
        handler(phase);
    }
    BOOL c = cloak ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &c, sizeof(c));
    if (!cloak) {
        RefreshSystemBackdropAfterUncloak(hwnd);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        if (handler) handler(phase);
    }
    return true;
}

inline void ShowWindowWithOpenAnim(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HWND hostHwnd = nullptr;
    if (HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, kAnimHookMapName)) {
        if (auto* st = static_cast<const AnimHookSharedState*>(
                MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(AnimHookSharedState)))) {
            if (st->magic == kAnimHookMagic && st->active && st->openEnabled) {
                hostHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(st->hostHwnd));
            }
            UnmapViewOfFile(st);
        }
        CloseHandle(hMap);
    }
    if (!hostHwnd || !IsWindow(hostHwnd)) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        return;
    }

    DWORD stamp = GetTickCount();
    if (stamp == 0) stamp = 1u;
    SetPropW(hwnd, L"MacAnim_SeenShown", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
    SetPropW(hwnd, L"MacAnim_Cloaked", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1)));
    SetPropW(hwnd, L"MacAnim_CloakedAt", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(stamp)));

    // Use pure DWMWA_CLOAK (NEVER toggle WS_EX_LAYERED — that permanently strips Win11 Acrylic!).
    BOOL yes = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &yes, sizeof(yes));
    DwmFlush();

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    if (!PostMessageW(hostHwnd, WM_MACANIM_HOOK_OPEN, reinterpret_cast<WPARAM>(hwnd), 0)) {
        UncloakWindowForOpenAnim(hwnd);
    } else {
        SetTimer(hwnd, kAnimUncloakFailsafeTimerId, 2000, nullptr);
    }
}

inline float GetWindowDpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    if (dpi == 0) dpi = 96;
    return static_cast<float>(dpi) / 96.0f;
}

// WM_GETMINMAXINFO: smallest window size in DIPs, never larger than the monitor's work area.
inline void ApplyMinTrackDip(HWND hwnd, LPARAM lp, float minW, float minH) {
    auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
    const float scale = GetWindowDpiScale(hwnd);
    mmi->ptMinTrackSize = {std::lround(minW * scale), std::lround(minH * scale)};
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        mmi->ptMinTrackSize.x = std::min(mmi->ptMinTrackSize.x, mi.rcWork.right - mi.rcWork.left);
        mmi->ptMinTrackSize.y = std::min(mmi->ptMinTrackSize.y, mi.rcWork.bottom - mi.rcWork.top);
    }
}

inline UINT GetMonitorRefreshHz(HWND hwnd) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmDisplayFrequency >= 50 && dm.dmDisplayFrequency <= 360) {
                return std::clamp<UINT>(dm.dmDisplayFrequency, 60u, 240u);
            }
        }
    }
    return 60u;
}

// High-resolution waitable-timer frame pacer (60-240 Hz).
// Uses zero CPU when idle (blocks on event, no active timer, no global timeBeginPeriod).
class HighResFramePacer {
public:
    ~HighResFramePacer() { Shutdown(); }

    void Start(HWND hwnd, UINT msg) {
        if (!hwnd) return;
        const UINT hz = GetMonitorRefreshHz(hwnd);
        HANDLE stateEv = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            if (!m_stateEvent) {
                m_stateEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            }
            if (!m_timer) {
                m_timer = CreateWaitableTimerExW(
                    nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
                if (!m_timer) {
                    m_timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
                }
            }
            if (!m_stateEvent || !m_timer) return;
            m_hwnd = hwnd;
            m_msg = msg;
            m_hz = hz;
            m_running = true;
            m_quit = false;
            stateEv = m_stateEvent;
            if (!m_thread.joinable()) {
                m_thread = std::thread([this]() { WorkerLoop(); });
            }
        }
        SetEvent(stateEv);
    }

    void Stop() {
        HANDLE stateEv = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            if (!m_running) return;
            m_running = false;
            stateEv = m_stateEvent;
        }
        if (stateEv) SetEvent(stateEv);
    }

    void AckTick() {
        m_tickPending.store(false, std::memory_order_release);
    }

    void Shutdown() {
        HANDLE stateEv = nullptr;
        std::thread th;
        {
            std::lock_guard<std::mutex> lock(m_mtx);
            m_running = false;
            m_quit = true;
            stateEv = m_stateEvent;
            th = std::move(m_thread);
        }
        if (stateEv) SetEvent(stateEv);
        if (th.joinable()) th.join();
        std::lock_guard<std::mutex> lock(m_mtx);
        if (m_timer) {
            CloseHandle(m_timer);
            m_timer = nullptr;
        }
        if (m_stateEvent) {
            CloseHandle(m_stateEvent);
            m_stateEvent = nullptr;
        }
        m_hwnd = nullptr;
        m_tickPending.store(false, std::memory_order_release);
    }

private:
    void WorkerLoop() {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart <= 0) freq.QuadPart = 10000000LL;

        for (;;) {
            HWND hwnd = nullptr;
            UINT msg = 0;
            UINT hz = 60;
            HANDLE stateEv = nullptr;
            HANDLE timer = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_mtx);
                if (m_quit) return;
                if (!m_running || !m_hwnd) {
                    stateEv = m_stateEvent;
                } else {
                    hwnd = m_hwnd;
                    msg = m_msg;
                    hz = std::clamp<UINT>(m_hz, 60u, 240u);
                    stateEv = m_stateEvent;
                    timer = m_timer;
                }
            }
            if (!hwnd) {
                if (stateEv) WaitForSingleObject(stateEv, INFINITE);
                continue;
            }

            const LONGLONG periodQpc = std::max<LONGLONG>(1, freq.QuadPart / static_cast<LONGLONG>(hz));
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            LONGLONG nextQpc = now.QuadPart + periodQpc;
            HANDLE waits[2]{stateEv, timer};

            for (;;) {
                QueryPerformanceCounter(&now);
                LONGLONG remQpc = nextQpc - now.QuadPart;
                LONGLONG rem100ns = (remQpc > 0) ? (remQpc * 10000000LL / freq.QuadPart) : 0LL;
                if (rem100ns < 2000LL) rem100ns = 2000LL;  // >= 0.2ms relative due time
                LARGE_INTEGER due{};
                due.QuadPart = -rem100ns;
                SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);

                DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (wr == WAIT_OBJECT_0) {
                    std::lock_guard<std::mutex> lock(m_mtx);
                    if (m_quit) {
                        CancelWaitableTimer(timer);
                        return;
                    }
                    if (!m_running || m_hz != hz || m_hwnd != hwnd || m_msg != msg) {
                        CancelWaitableTimer(timer);
                        break;
                    }
                    continue;
                }
                if (wr == WAIT_OBJECT_0 + 1) {
                    bool stillRunning = false;
                    {
                        std::lock_guard<std::mutex> lock(m_mtx);
                        if (m_quit) {
                            CancelWaitableTimer(timer);
                            return;
                        }
                        stillRunning = m_running && m_hwnd == hwnd && m_msg == msg && m_hz == hz;
                    }
                    if (!stillRunning) {
                        CancelWaitableTimer(timer);
                        break;
                    }
                    if (!m_tickPending.exchange(true, std::memory_order_acq_rel)) {
                        if (!PostMessageW(hwnd, msg, 0, 0)) {
                            m_tickPending.store(false, std::memory_order_release);
                        }
                    }
                    QueryPerformanceCounter(&now);
                    nextQpc += periodQpc;
                    if (nextQpc <= now.QuadPart) {
                        nextQpc = now.QuadPart + periodQpc;
                    }
                } else {
                    CancelWaitableTimer(timer);
                    break;
                }
            }
        }
    }

    std::mutex m_mtx;
    std::thread m_thread;
    HANDLE m_stateEvent = nullptr;
    HANDLE m_timer = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_msg = 0;
    UINT m_hz = 60;
    bool m_running = false;
    bool m_quit = false;
    std::atomic<bool> m_tickPending{false};
};

inline int DipToPx(float dip, float scale) {
    return static_cast<int>(dip * scale + 0.5f);
}

inline float PxToDip(int px, float scale) {
    return scale > 0.0f ? (static_cast<float>(px) / scale) : static_cast<float>(px);
}

inline bool HandleBorderlessNcCalcSize(HWND hwnd, WPARAM wParam, LPARAM lParam, LRESULT* out) {
    if (!wParam || !lParam) {
        *out = 0;
        return true;
    }
    if (IsZoomed(hwnd)) {
        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            params->rgrc[0] = mi.rcWork;
        }
    }
    *out = 0;
    return true;
}

// 32-bit premultiplied BGRA surface enabling true DWM Acrylic alpha blending.
// True when DWM composes this monitor in linear light (HDR or advanced colour on).
inline bool IsAdvancedColorMonitor(HMONITOR mon) {
    thread_local HMONITOR s_mon = nullptr;
    thread_local ULONGLONG s_at = 0;
    thread_local bool s_on = false;
    const ULONGLONG now = GetTickCount64();
    if (mon == s_mon && now - s_at < 2000) return s_on;  // re-read: HDR can be toggled at any time
    s_mon = mon;
    s_at = now;
    s_on = false;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    UINT32 np = 0, nm = 0;
    if (!mon || !GetMonitorInfoW(mon, &mi) ||
        GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(src), paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS || wcscmp(src.viewGdiDeviceName, mi.szDevice) != 0) continue;
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO col{};
        col.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(col), paths[i].targetInfo.adapterId, paths[i].targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&col.header) == ERROR_SUCCESS && col.advancedColorEnabled) s_on = true;
    }
    return s_on;
}

// There DWM mixes in linear light with a luminance-dependent alpha, a' = a + a(1-a)((g0 f + g1)a + g2 f + g3)
// (fitted on 560 measured patches, mean error 1/255): a faint coloured tint over dark glass comes out much
// lighter and more saturated than on an SDR monitor. Returns the premultiplied pixel that looks like SDR blending.
// shortcut: exact only for glass around 48/255, off by ~10-20 levels over very light or black glass;
// for an exact match, blend the window and the glass in one surface.
inline uint32_t CompensateLinearBlend(uint32_t v) {
    auto lin = [](float x) { return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); };
    auto enc = [](float x) { return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f; };
    constexpr float kGlass = 48.0f / 255.0f;
    static const float s_glassLin = lin(kGlass);
    const float a = (v >> 24) / 255.0f;
    float c[3];  // B, G, R in linear light
    for (int i = 0; i < 3; i++) {
        const float want = std::min(1.0f, ((v >> (8 * i)) & 0xFF) / 255.0f + (1.0f - a) * kGlass);
        c[i] = std::clamp((lin(want) - (1.0f - a) * s_glassLin) / a, 0.0f, 1.0f);
    }
    const float f = 0.114f * c[0] + 0.587f * c[1] + 0.299f * c[2];
    float lo = 0.0f, hi = 1.0f;  // alpha that DWM turns into `a`
    for (int i = 0; i < 12; i++) {
        const float m = (lo + hi) * 0.5f;
        const float got = m + m * (1.0f - m) * ((0.1371f * f - 0.1609f) * m - 1.7387f * f + 0.9138f);
        (got < a ? lo : hi) = m;
    }
    const uint32_t outA = std::max(1u, static_cast<uint32_t>(std::lround(hi * 255.0f)));
    uint32_t out = outA << 24;
    for (int i = 0; i < 3; i++) out |= static_cast<uint32_t>(std::lround(enc(c[i]) * outA)) << (8 * i);
    return out;
}

inline void CompensateLinearBlend(uint32_t* px, size_t count) {
    struct Entry { uint32_t in, out; };
    thread_local std::vector<Entry> cache(8192);  // {0,0} is valid: 0 maps to 0
    for (size_t i = 0; i < count; i++) {
        const uint32_t v = px[i];
        const uint32_t a = v >> 24;
        if (a == 0 || a == 255) continue;
        Entry& e = cache[(v * 2654435761u) >> 19];
        if (e.in != v) e = {v, CompensateLinearBlend(v)};
        px[i] = e.out;
    }
}

// Call from WM_WINDOWPOSCHANGED: monitors can blend differently even at the same DPI.
inline void RepaintOnMonitorChange(HWND hwnd, HMONITOR& last) {
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (mon == last) return;
    last = mon;
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

// HyperGlass text fields: the parent paints a thin veil and the edit's own background is colour-keyed
// away, so the veil and glass show through while text stays opaque.
inline constexpr float kFieldGlassAlpha = 0.25f;

inline void SyncEditGlassLayer(HWND edit, bool fullGlass, COLORREF background) {
    if (!edit || !IsWindow(edit)) return;
    const LONG_PTR ex = GetWindowLongPtrW(edit, GWL_EXSTYLE);
    if (fullGlass) {
        if (!(ex & WS_EX_LAYERED)) SetWindowLongPtrW(edit, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(edit, background, 0, LWA_COLORKEY);
        RedrawWindow(edit, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    } else if (ex & WS_EX_LAYERED) {
        SetWindowLongPtrW(edit, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
    }
}

// GDI text blends its edges with the key colour, which survives keying and shows as a dark second copy over
// bright glass. So in HyperGlass the parent draws the placeholder (and the edit font is grayscale-smoothed).
inline void SetSearchCue(HWND edit, bool fullGlass, PCWSTR text) {
    SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(fullGlass ? L"" : text));
}

// Colour-keyed pixels are click-through: hand the parent's mouse messages back to the edit under them.
inline bool ForwardToKeyedEdit(HWND parent, HWND edit, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg != WM_SETCURSOR && msg != WM_LBUTTONDOWN && msg != WM_LBUTTONDBLCLK &&
        msg != WM_RBUTTONDOWN && msg != WM_RBUTTONUP) return false;
    if (!edit || !(GetWindowLongPtrW(edit, GWL_STYLE) & WS_VISIBLE) ||
        !(GetWindowLongPtrW(edit, GWL_EXSTYLE) & WS_EX_LAYERED)) return false;
    POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
    if (msg == WM_SETCURSOR) GetCursorPos(&pt);
    else ClientToScreen(parent, &pt);
    RECT r{};
    GetWindowRect(edit, &r);
    if (!PtInRect(&r, pt)) return false;
    if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
    } else {
        ScreenToClient(edit, &pt);
        SendMessageW(edit, msg, wParam, MAKELPARAM(pt.x, pt.y));
    }
    return true;
}

class MacGlassSurface {
public:
    ~MacGlassSurface() { Release(); }

    // CPU rasterizer: no GPU device to create (~0.7 s cold) and no GPU->DIB readback on each frame.
    // Faster for small or partial redraws; set before the first Begin().
    bool preferSoftware = false;

    uint64_t RenderTargetGen() const { return m_rtGen; }

    void Release() {
        m_rt.Reset();
        m_rtGen = 0;
        ReleaseBitmapOnly();
    }

    ID2D1DCRenderTarget* Begin(ID2D1Factory* factory, int pxW, int pxH, float dpiScale, bool clear = true) {
        if (!EnsureSurface(factory, pxW, pxH, dpiScale)) return nullptr;
        RECT bindRc{0, 0, pxW, pxH};
        if (FAILED(m_rt->BindDC(m_dc, &bindRc))) {
            m_rt.Reset();
            m_rtGen = 0;
            return nullptr;
        }
        m_rt->BeginDraw();
        if (clear) m_rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        return m_rt.Get();
    }

    ID2D1DCRenderTarget* BeginFromSurface(ID2D1Factory* factory, int pxW, int pxH, float dpiScale,
                                          const MacGlassSurface& src) {
        if (!EnsureSurface(factory, pxW, pxH, dpiScale)) return nullptr;
        if (src.m_bits && m_bits && src.m_w == pxW && src.m_h == pxH) {
            std::memcpy(m_bits, src.m_bits, static_cast<size_t>(pxW) * static_cast<size_t>(pxH) * 4u);
        }
        RECT bindRc{0, 0, pxW, pxH};
        if (FAILED(m_rt->BindDC(m_dc, &bindRc))) {
            m_rt.Reset();
            m_rtGen = 0;
            return nullptr;
        }
        m_rt->BeginDraw();
        return m_rt.Get();
    }

    bool EndOnly() {
        if (!m_rt) return false;
        HRESULT hr = m_rt->EndDraw();
        if (FAILED(hr)) {
            m_rt.Reset();
            m_rtGen = 0;
            return false;
        }
        return true;
    }

    bool EndAndBlit(HDC dstDc) {
        if (!m_rt || !m_dc || !dstDc) return false;
        HRESULT hr = m_rt->EndDraw();
        if (FAILED(hr)) {
            m_rt.Reset();
            m_rtGen = 0;
            return false;
        }
        HWND root = GetAncestor(WindowFromDC(dstDc), GA_ROOT);
        if (root && GetPropW(root, L"MacHgTransparent") &&
            IsAdvancedColorMonitor(MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST))) {
            GdiFlush();
            auto* bits = static_cast<uint32_t*>(m_bits);
            if (preferSoftware) {
                // Partial redraws build on these pixels: convert only the rows shown now, then put them back.
                RECT clip{};
                GetClipBox(dstDc, &clip);
                const int top = std::clamp(static_cast<int>(clip.top), 0, m_h);
                const int bottom = std::clamp(static_cast<int>(clip.bottom), top, m_h);
                uint32_t* first = bits + static_cast<size_t>(top) * m_w;
                const std::vector<uint32_t> keep(first, first + static_cast<size_t>(bottom - top) * m_w);
                CompensateLinearBlend(first, keep.size());
                BitBlt(dstDc, 0, 0, m_w, m_h, m_dc, 0, 0, SRCCOPY);
                GdiFlush();
                std::copy(keep.begin(), keep.end(), first);
                return true;
            }
            CompensateLinearBlend(bits, static_cast<size_t>(m_w) * m_h);
        }
        BitBlt(dstDc, 0, 0, m_w, m_h, m_dc, 0, 0, SRCCOPY);
        return true;
    }

private:
    void ReleaseBitmapOnly() {
        if (m_dc) {
            if (m_oldBmp) SelectObject(m_dc, m_oldBmp);
            DeleteDC(m_dc);
            m_dc = nullptr;
        }
        if (m_bmp) {
            DeleteObject(m_bmp);
            m_bmp = nullptr;
        }
        m_oldBmp = nullptr;
        m_bits = nullptr;
        m_w = 0;
        m_h = 0;
    }

    bool EnsureSurface(ID2D1Factory* factory, int pxW, int pxH, float dpiScale) {
        if (!factory || pxW <= 0 || pxH <= 0) return false;
        if (pxW != m_w || pxH != m_h || !m_dc || !m_bmp || !m_bits) {
            ReleaseBitmapOnly();
            HDC screen = GetDC(nullptr);
            m_dc = CreateCompatibleDC(screen);
            ReleaseDC(nullptr, screen);
            if (!m_dc) return false;

            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = pxW;
            bmi.bmiHeader.biHeight = -pxH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            m_bmp = CreateDIBSection(m_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!m_bmp || !bits) {
                ReleaseBitmapOnly();
                return false;
            }
            m_bits = bits;
            m_oldBmp = static_cast<HBITMAP>(SelectObject(m_dc, m_bmp));
            m_w = pxW;
            m_h = pxH;
        }

        if (!m_rt) {
            D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                preferSoftware ? D2D1_RENDER_TARGET_TYPE_SOFTWARE : D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f * dpiScale, 96.0f * dpiScale);
            if (FAILED(factory->CreateDCRenderTarget(&props, &m_rt)) || !m_rt) {
                m_rtGen = 0;
                return false;
            }
            m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            static std::atomic<uint64_t> s_nextRtGen{1};
            m_rtGen = s_nextRtGen.fetch_add(1, std::memory_order_relaxed);
        } else {
            m_rt->SetDpi(96.0f * dpiScale, 96.0f * dpiScale);
        }
        return true;
    }

    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_rt;
    uint64_t m_rtGen = 0;
    HDC m_dc = nullptr;
    HBITMAP m_bmp = nullptr;
    HBITMAP m_oldBmp = nullptr;
    void* m_bits = nullptr;
    int m_w = 0;
    int m_h = 0;
};

inline void DrawLiquidGlassPill(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* solid,
                                const D2D1_RECT_F& rect, float radius,
                                bool active, bool hovered, uint32_t accentRgb = 0x0A84FF) {
    if (!rt || !solid) return;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, radius, radius);

    if (active) {
        solid->SetColor(D2DColor(accentRgb, 0.24f));
        rt->FillRoundedRectangle(rr, solid);
    } else if (hovered) {
        solid->SetColor(D2DColor(0xFFFFFF, 0.11f));
        rt->FillRoundedRectangle(rr, solid);
    } else {
        solid->SetColor(D2DColor(0xFFFFFF, 0.055f));
        rt->FillRoundedRectangle(rr, solid);
    }

    // Top specular glass gradient rim
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, D2DColor(0xFFFFFF, active ? 0.34f : (hovered ? 0.26f : 0.18f))},
        {0.45f, D2DColor(0xFFFFFF, 0.06f)},
        {1.0f, D2DColor(0xFFFFFF, 0.03f)},
    };
    ID2D1GradientStopCollection* sc = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, &sc)) && sc) {
        ID2D1LinearGradientBrush* rim = nullptr;
        if (SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(rect.left, rect.top), D2D1::Point2F(rect.left, rect.bottom)),
                sc, &rim)) && rim) {
            rt->DrawRoundedRectangle(rr, rim, 1.0f);
            rim->Release();
        }
        sc->Release();
    }
}

inline int HitTestWindowButtons(float dipX, float dipY, float centerY,
                                int style, const int order[3],
                                float originX = kTrafficLeftMargin) {
    static const int kDefaultOrder[3] = {0, 1, 2};
    const int* ord = order ? order : kDefaultOrder;
    if (style == 1) {
        for (int s = 0; s < 3; s++) {
            float cx = originX + 6.0f + s * 24.0f;
            if (std::fabs(dipX - cx) <= 11.5f && std::fabs(dipY - centerY) <= 12.5f) {
                return std::clamp(ord[s], 0, 2);
            }
        }
        return -1;
    }
    const float r = 8.5f;
    for (int s = 0; s < 3; s++) {
        float cx = originX + kTrafficRadius + s * kTrafficSpacing;
        float dx = dipX - cx;
        float dy = dipY - centerY;
        if (dx * dx + dy * dy <= r * r) {
            return std::clamp(ord[s], 0, 2);
        }
    }
    return -1;
}

inline int HitTestTrafficLights(float dipX, float dipY, float centerY) {
    static const int kDefaultOrder[3] = {0, 1, 2};
    return HitTestWindowButtons(dipX, dipY, centerY, 0, kDefaultOrder);
}

inline bool IsOverWindowButtonsGroup(float dipX, float dipY, float centerY,
                                     int style, float originX = kTrafficLeftMargin) {
    if (style == 1) {
        float left = originX - 8.0f;
        float right = originX + 68.0f;
        return dipX >= left && dipX <= right && dipY >= (centerY - 14.0f) && dipY <= (centerY + 14.0f);
    }
    float left = originX - 6.0f;
    float right = originX + kTrafficRadius * 2.0f + kTrafficSpacing * 2.0f + 6.0f;
    return dipX >= left && dipX <= right && dipY >= (centerY - 11.0f) && dipY <= (centerY + 11.0f);
}

inline bool IsOverTrafficLightsGroup(float dipX, float dipY, float centerY) {
    return IsOverWindowButtonsGroup(dipX, dipY, centerY, 0);
}

// Customizable window control buttons (style: 0=macOS Liquid Glass orbs, 1=borderless Windows icons
// with soft radial circular hover glow; order: permutation of action IDs 0=Close, 1=Minimize, 2=Maximize
// placed at [left, mid, right]; optional btnHover[3] is indexed by action ID for smooth per-button fade).
inline void DrawWindowButtons(ID2D1Factory* factory, ID2D1RenderTarget* rt,
                              float centerY, bool windowActive, float hoverAnim,
                              int hoveredAction, int style, const int order[3],
                              bool isMaximized = false,
                              float originX = kTrafficLeftMargin,
                              const float btnHover[3] = nullptr) {
    if (!factory || !rt) return;

    static const int kDefaultOrder[3] = {0, 1, 2};
    const int* ord = order ? order : kDefaultOrder;
    const float clampedAnim = std::clamp(hoverAnim, 0.0f, 1.0f);

    ID2D1SolidColorBrush* solid = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2DColor(0xFFFFFF), &solid)) || !solid) return;

    if (style == 1) {
        // Borderless Windows vector glyphs (— / □ or ❐ / ×) with feathered radial hover glow
        const D2D1_ANTIALIAS_MODE prevAa = rt->GetAntialiasMode();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        ID2D1StrokeStyle* roundStroke = nullptr;
        factory->CreateStrokeStyle(
            D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND),
            nullptr, 0, &roundStroke);

        for (int s = 0; s < 3; s++) {
            const int act = std::clamp(ord[s], 0, 2);
            const float cx = originX + 6.0f + s * 24.0f;
            const float a = btnHover
                ? std::clamp(btnHover[act], 0.0f, 1.0f)
                : ((hoveredAction == act) ? std::max(clampedAnim, 0.35f) : 0.0f);
            const float ease = 1.0f - (1.0f - a) * (1.0f - a);

            // Feathered radial circular hover glow (no square/border at rest)
            if (ease > 0.005f) {
                const float haloR = 10.5f + 4.0f * ease;
                D2D1_GRADIENT_STOP gs[5];
                if (act == 0) {
                    gs[0] = {0.0f,  D2DColor(0xFF453A, 0.48f * ease)};
                    gs[1] = {0.30f, D2DColor(0xF4322A, 0.33f * ease)};
                    gs[2] = {0.58f, D2DColor(0xE81123, 0.15f * ease)};
                    gs[3] = {0.82f, D2DColor(0xE81123, 0.035f * ease)};
                    gs[4] = {1.0f,  D2DColor(0xE81123, 0.0f)};
                } else {
                    gs[0] = {0.0f,  D2DColor(0xFFFFFF, 0.21f * ease)};
                    gs[1] = {0.30f, D2DColor(0xFFFFFF, 0.15f * ease)};
                    gs[2] = {0.58f, D2DColor(0xFFFFFF, 0.075f * ease)};
                    gs[3] = {0.82f, D2DColor(0xFFFFFF, 0.020f * ease)};
                    gs[4] = {1.0f,  D2DColor(0xFFFFFF, 0.0f)};
                }
                ID2D1GradientStopCollection* gsc = nullptr;
                if (SUCCEEDED(rt->CreateGradientStopCollection(gs, 5, &gsc)) && gsc) {
                    ID2D1RadialGradientBrush* radBrush = nullptr;
                    if (SUCCEEDED(rt->CreateRadialGradientBrush(
                            D2D1::RadialGradientBrushProperties(
                                D2D1::Point2F(cx, centerY), D2D1::Point2F(0.0f, 0.0f), haloR, haloR),
                            gsc, &radBrush)) && radBrush) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), haloR, haloR), radBrush);
                        radBrush->Release();
                    }
                    gsc->Release();
                }
            }

            // Crisp, anti-aliased vector icon glyph
            const float idleA = windowActive ? 0.80f : 0.38f;
            const float glyphA = idleA + (0.98f - idleA) * ease;
            const uint32_t glyphRgb = (ease > 0.4f) ? 0xFFFFFF : 0xEDEFF5;
            solid->SetColor(D2DColor(glyphRgb, glyphA));

            if (act == 1) {
                // Minimize (—)
                const float lineY = std::floor(centerY) + 0.5f;
                rt->DrawLine(D2D1::Point2F(cx - 4.7f, lineY),
                             D2D1::Point2F(cx + 4.7f, lineY), solid, 1.25f, roundStroke);
            } else if (act == 2) {
                // Maximize (□) or Restore (❐)
                if (!isMaximized) {
                    rt->DrawRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(cx - 4.4f, centerY - 4.4f, cx + 4.4f, centerY + 4.4f),
                            1.5f, 1.5f),
                        solid, 1.25f, roundStroke);
                } else {
                    // Front rounded square
                    rt->DrawRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(cx - 4.5f, centerY - 2.9f, cx + 2.9f, centerY + 4.5f),
                            1.3f, 1.3f),
                        solid, 1.2f, roundStroke);
                    // Back peek L-arc via path geometry
                    ID2D1PathGeometry* backGeo = nullptr;
                    if (SUCCEEDED(factory->CreatePathGeometry(&backGeo)) && backGeo) {
                        ID2D1GeometrySink* sink = nullptr;
                        if (SUCCEEDED(backGeo->Open(&sink)) && sink) {
                            sink->BeginFigure(D2D1::Point2F(cx - 2.4f, centerY - 4.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                            sink->AddLine(D2D1::Point2F(cx + 3.2f, centerY - 4.5f));
                            sink->AddArc(D2D1::ArcSegment(
                                D2D1::Point2F(cx + 4.5f, centerY - 3.2f),
                                D2D1::SizeF(1.3f, 1.3f),
                                0.0f,
                                D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                D2D1_ARC_SIZE_SMALL));
                            sink->AddLine(D2D1::Point2F(cx + 4.5f, centerY + 2.4f));
                            sink->EndFigure(D2D1_FIGURE_END_OPEN);
                            if (SUCCEEDED(sink->Close())) {
                                rt->DrawGeometry(backGeo, solid, 1.2f, roundStroke);
                            }
                            sink->Release();
                        }
                        backGeo->Release();
                    }
                }
            } else {
                // Close (×)
                rt->DrawLine(D2D1::Point2F(cx - 4.2f, centerY - 4.2f),
                             D2D1::Point2F(cx + 4.2f, centerY + 4.2f), solid, 1.3f, roundStroke);
                rt->DrawLine(D2D1::Point2F(cx + 4.2f, centerY - 4.2f),
                             D2D1::Point2F(cx - 4.2f, centerY + 4.2f), solid, 1.3f, roundStroke);
            }
        }
        if (roundStroke) roundStroke->Release();
        rt->SetAntialiasMode(prevAa);
        solid->Release();
        return;
    }

    // macOS Liquid Glass animated vector orbs (respecting custom button order)
    static const uint32_t kTopColors[3] = {0xFF7B74, 0xFFD052, 0x46E05C};
    static const uint32_t kBotColors[3] = {0xE03E36, 0xDE9610, 0x18A12F};
    static const uint32_t kGlowColors[3] = {0xFF5F57, 0xFEBC2E, 0x28C840};
    const bool colored = windowActive || clampedAnim > 0.05f;

    for (int s = 0; s < 3; s++) {
        const int act = std::clamp(ord[s], 0, 2);
        const float cx = originX + kTrafficRadius + s * kTrafficSpacing;
        const bool isThisHovered = (hoveredAction == act);
        const float r = kTrafficRadius + (isThisHovered ? 0.55f * clampedAnim : 0.0f);

        // Soft liquid glow behind orb when hovered
        if (clampedAnim > 0.01f && colored) {
            float glowAlpha = isThisHovered ? 0.36f * clampedAnim : 0.14f * clampedAnim;
            solid->SetColor(D2DColor(kGlowColors[act], glowAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r + 2.8f, r + 2.8f), solid);
        }

        D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F(cx, centerY), r, r);

        if (colored) {
            D2D1_GRADIENT_STOP orbStops[2] = {
                {0.0f, D2DColor(kTopColors[act], 0.96f)},
                {1.0f, D2DColor(kBotColors[act], 0.96f)},
            };
            ID2D1GradientStopCollection* sc = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(orbStops, 2, &sc)) && sc) {
                ID2D1LinearGradientBrush* grad = nullptr;
                if (SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(cx, centerY - r), D2D1::Point2F(cx, centerY + r)),
                        sc, &grad)) && grad) {
                    rt->FillEllipse(el, grad);
                    grad->Release();
                }
                sc->Release();
            }
        } else {
            // Frosted translucent glass pill when inactive
            solid->SetColor(D2DColor(0xFFFFFF, 0.16f));
            rt->FillEllipse(el, solid);
        }

        // Specular liquid glass crescent highlight in top half
        {
            D2D1_GRADIENT_STOP specStops[2] = {
                {0.0f, D2DColor(0xFFFFFF, colored ? 0.58f : 0.25f)},
                {1.0f, D2DColor(0xFFFFFF, 0.0f)},
            };
            ID2D1GradientStopCollection* sc = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(specStops, 2, &sc)) && sc) {
                ID2D1LinearGradientBrush* spec = nullptr;
                D2D1_ELLIPSE specEl = D2D1::Ellipse(
                    D2D1::Point2F(cx, centerY - r * 0.30f), r * 0.72f, r * 0.42f);
                if (SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(cx, centerY - r * 0.72f), D2D1::Point2F(cx, centerY + r * 0.12f)),
                        sc, &spec)) && spec) {
                    rt->FillEllipse(specEl, spec);
                    spec->Release();
                }
                sc->Release();
            }
        }

        // Subtle glass rim
        solid->SetColor(D2DColor(0xFFFFFF, isThisHovered ? 0.46f : 0.22f));
        rt->DrawEllipse(el, solid, 0.85f);
    }

    solid->Release();
}

// Legacy wrapper (macOS style, default order).
inline void DrawTrafficLights(ID2D1Factory* factory, ID2D1RenderTarget* rt,
                              float centerY, bool windowActive, float hoverAnim,
                              int hoveredBtn) {
    static const int kDefaultOrder[3] = {0, 1, 2};
    DrawWindowButtons(factory, rt, centerY, windowActive, hoverAnim, hoveredBtn, 0, kDefaultOrder);
}

inline COLORREF& DarkHeaderBgRef() { static COLORREF c = kTitlebarColorRef; return c; }
inline COLORREF& DarkHeaderHotRef() { static COLORREF c = RGB(36, 40, 52); return c; }
inline COLORREF& DarkHeaderSepRef() { static COLORREF c = RGB(45, 49, 60); return c; }
inline void SetDarkHeaderThemeColors(COLORREF bg, COLORREF hotBg, COLORREF sep) {
    DarkHeaderBgRef() = bg;
    DarkHeaderHotRef() = hotBg;
    DarkHeaderSepRef() = sep;
}

inline bool HandleDarkHeaderCustomDraw(HWND listView, NMHDR* nmh, LRESULT* out) {
    if (!listView || !nmh || !out || nmh->code != NM_CUSTOMDRAW) return false;
    HWND hdr = ListView_GetHeader(listView);
    if (!hdr || nmh->hwndFrom != hdr) return false;

    auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(nmh);
    if (cd->dwDrawStage == CDDS_PREPAINT) {
        RECT hrc{};
        GetClientRect(hdr, &hrc);
        HBRUSH bg = CreateSolidBrush(DarkHeaderBgRef());
        FillRect(cd->hdc, &hrc, bg);
        DeleteObject(bg);
        HPEN bp = CreatePen(PS_SOLID, 1, DarkHeaderSepRef());
        HGDIOBJ op = SelectObject(cd->hdc, bp);
        MoveToEx(cd->hdc, hrc.left + 8, hrc.bottom - 1, nullptr);
        LineTo(cd->hdc, hrc.right - 8, hrc.bottom - 1);
        SelectObject(cd->hdc, op);
        DeleteObject(bp);

        *out = CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        return true;
    }
    if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
        int idx = static_cast<int>(cd->dwItemSpec);
        WCHAR text[256]{};
        HDITEMW hdi{};
        hdi.mask = HDI_TEXT | HDI_FORMAT;
        hdi.pszText = text;
        hdi.cchTextMax = ARRAYSIZE(text);
        Header_GetItem(hdr, idx, &hdi);

        const bool hot = (cd->uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
        const bool sorted = (hdi.fmt & (HDF_SORTUP | HDF_SORTDOWN)) != 0;
        HBRUSH bgBrush = CreateSolidBrush(hot ? DarkHeaderHotRef() : DarkHeaderBgRef());
        FillRect(cd->hdc, &cd->rc, bgBrush);
        DeleteObject(bgBrush);

        HPEN sepPen = CreatePen(PS_SOLID, 1, DarkHeaderSepRef());
        HGDIOBJ oldPen = SelectObject(cd->hdc, sepPen);
        MoveToEx(cd->hdc, cd->rc.left, cd->rc.bottom - 1, nullptr);
        LineTo(cd->hdc, cd->rc.right, cd->rc.bottom - 1);
        SelectObject(cd->hdc, oldPen);
        DeleteObject(sepPen);

        std::wstring label = text;
        if (hdi.fmt & HDF_SORTUP) label += L" \u25B4";
        else if (hdi.fmt & HDF_SORTDOWN) label += L" \u25BE";

        RECT tr = cd->rc;
        tr.left += 8;
        tr.right -= 8;
        int oldBk = SetBkMode(cd->hdc, TRANSPARENT);
        COLORREF oldClr = SetTextColor(cd->hdc, (hot || sorted) ? RGB(228, 232, 240) : RGB(154, 160, 176));
        UINT dtFlags = DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       ((hdi.fmt & HDF_RIGHT) ? DT_RIGHT : DT_LEFT);
        DrawTextW(cd->hdc, label.c_str(), static_cast<int>(label.size()), &tr, dtFlags);
        SetTextColor(cd->hdc, oldClr);
        SetBkMode(cd->hdc, oldBk);

        *out = CDRF_SKIPDEFAULT;
        return true;
    }
    if (cd->dwDrawStage == CDDS_POSTPAINT) {
        RECT hrc{};
        GetClientRect(hdr, &hrc);
        int count = Header_GetItemCount(hdr);
        int tailLeft = hrc.left;
        if (count > 0) {
            RECT lastRc{};
            if (Header_GetItemRect(hdr, count - 1, &lastRc)) {
                tailLeft = lastRc.right;
            }
        }
        if (tailLeft < hrc.right) {
            RECT tailRc{tailLeft, hrc.top, hrc.right, hrc.bottom};
            HBRUSH bg = CreateSolidBrush(DarkHeaderBgRef());
            FillRect(cd->hdc, &tailRc, bg);
            DeleteObject(bg);
            HPEN bp = CreatePen(PS_SOLID, 1, DarkHeaderSepRef());
            HGDIOBJ op = SelectObject(cd->hdc, bp);
            MoveToEx(cd->hdc, tailLeft, hrc.bottom - 1, nullptr);
            LineTo(cd->hdc, hrc.right, hrc.bottom - 1);
            SelectObject(cd->hdc, op);
            DeleteObject(bp);
        }
        *out = CDRF_DODEFAULT;
        return true;
    }
    return false;
}

struct ListPaintCache {
    ULONGLONG lastWheelTick = 0;
};

inline ULONGLONG GetListViewLastWheelTick(HWND lv) {
    if (!lv) return 0;
    if (auto* cache = reinterpret_cast<ListPaintCache*>(GetPropW(lv, L"MacListCache"))) {
        return cache->lastWheelTick;
    }
    return 0;
}

inline void SyncAttachedOverlayScrollBar(HWND lv);

inline bool IsListViewDetailsMode(HWND lv) {
    return lv && (ListView_GetView(lv) == LV_VIEW_DETAILS);
}

inline void EraseListViewColumnLinesInDc(HWND lv, HDC memDc, int clipTop, int clipBottom) {
    if (!lv || !memDc) return;
    if (!IsListViewDetailsMode(lv)) return;
    HWND hdr = ListView_GetHeader(lv);
    if (!hdr) return;

    RECT lrc{};
    GetClientRect(lv, &lrc);
    RECT hdrRc{};
    GetClientRect(hdr, &hdrRc);
    const int topY = std::max<int>(hdrRc.bottom, clipTop);
    const int botY = std::min<int>(lrc.bottom, clipBottom);
    const int h = botY - topY;
    if (h <= 0 || lrc.right <= 4) return;

    const int colCount = Header_GetItemCount(hdr);
    for (int c = 0; c < colCount; c++) {
        RECT hrc{};
        if (!Header_GetItemRect(hdr, c, &hrc)) continue;
        MapWindowPoints(hdr, lv, reinterpret_cast<POINT*>(&hrc), 2);
        const int x = hrc.right;
        if (x <= 0 || x > lrc.right + 1) continue;

        int srcX = (c + 1 < colCount && x + 2 < lrc.right)
            ? (x + 2)
            : std::max<int>(lrc.left, x - 4);
        srcX = std::clamp<int>(srcX, lrc.left, lrc.right - 1);

        for (int dx = -2; dx <= 1; dx++) {
            const int px = x + dx;
            if (px >= lrc.left && px < lrc.right) {
                BitBlt(memDc, px, topY, 1, h, memDc, srcX, topY, SRCCOPY);
            }
        }
    }

    // Erase any trailing 2 px right-edge border line
    if (lrc.right >= 5) {
        const int edgeSrc = lrc.right - 4;
        BitBlt(memDc, lrc.right - 2, topY, 1, h, memDc, edgeSrc, topY, SRCCOPY);
        BitBlt(memDc, lrc.right - 1, topY, 1, h, memDc, edgeSrc, topY, SRCCOPY);
    }
}

inline void EraseListViewColumnLinesOnPostPaint(HWND lv, const NMCUSTOMDRAW& nmcd) {
    if (!lv || !nmcd.hdc) return;
    RECT clip{};
    int clipType = GetClipBox(nmcd.hdc, &clip);
    if (clipType == NULLREGION) return;
    RECT crc{};
    GetClientRect(lv, &crc);
    const int top = (clipType == ERROR) ? 0 : std::max<int>(0, clip.top);
    const int bot = (clipType == ERROR) ? crc.bottom : std::min<int>(crc.bottom, clip.bottom);
    EraseListViewColumnLinesInDc(lv, nmcd.hdc, top, bot);
}

inline LRESULT CALLBACK DarkListViewHeaderSubclassProc(
    HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* cache = reinterpret_cast<ListPaintCache*>(dwRefData);
    if (uMsg == WM_NOTIFY) {
        auto* nmh = reinterpret_cast<NMHDR*>(lParam);
        LRESULT res = 0;
        if (HandleDarkHeaderCustomDraw(hWnd, nmh, &res)) {
            return res;
        }
    } else if (uMsg == WM_ERASEBKGND) {
        // Suppress live window-DC background erasure (triggered by ScrollWindowEx SW_ERASE)
        // which wipes visible pixels before LVS_EX_DOUBLEBUFFER blits -> eliminates flashes.
        // Offscreen double-buffer memory DCs have WindowFromDC(hdc) == nullptr and still fill normally.
        HDC hdc = reinterpret_cast<HDC>(wParam);
        if (hdc && WindowFromDC(hdc) == hWnd) {
            return 1;
        }
    } else if (uMsg == WM_MOUSEWHEEL) {
        if (cache) cache->lastWheelTick = GetTickCount64();
        LRESULT res = DefSubclassProc(hWnd, uMsg, wParam, lParam);
        SyncAttachedOverlayScrollBar(hWnd);
        return res;
    } else if (uMsg == WM_PAINT || uMsg == WM_VSCROLL || uMsg == WM_HSCROLL ||
               uMsg == WM_KEYDOWN || uMsg == LVM_SETITEMCOUNT ||
               uMsg == LVM_ENSUREVISIBLE || uMsg == LVM_SCROLL ||
               uMsg == LVM_SETCOLUMNW || uMsg == LVM_DELETECOLUMN ||
               uMsg == LVM_INSERTCOLUMNW || uMsg == WM_SIZE) {
        LRESULT res = DefSubclassProc(hWnd, uMsg, wParam, lParam);
        if (uMsg == LVM_SETCOLUMNW || uMsg == LVM_DELETECOLUMN || uMsg == LVM_INSERTCOLUMNW) {
            InvalidateRect(hWnd, nullptr, FALSE);
            if (HWND hdr = ListView_GetHeader(hWnd)) InvalidateRect(hdr, nullptr, FALSE);
        }
        SyncAttachedOverlayScrollBar(hWnd);
        return res;
    } else if (uMsg == WM_NCDESTROY) {
        RemovePropW(hWnd, L"MacListCache");
        RemoveWindowSubclass(hWnd, DarkListViewHeaderSubclassProc, uIdSubclass);
        delete cache;
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

inline LRESULT CALLBACK ResizeBorderPassThroughSubclassProc(
    HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    if (uMsg == WM_NCHITTEST) {
        HWND topWnd = reinterpret_cast<HWND>(dwRefData);
        if (topWnd && IsWindow(topWnd) && !IsZoomed(topWnd)) {
            POINT pt{
                static_cast<int>(static_cast<short>(LOWORD(lParam))),
                static_cast<int>(static_cast<short>(HIWORD(lParam)))
            };
            RECT wr{};
            if (GetWindowRect(topWnd, &wr)) {
                const int b = DipToPx(7.0f, GetWindowDpiScale(topWnd));
                if (pt.x < wr.left + b || pt.x >= wr.right - b ||
                    pt.y < wr.top + b || pt.y >= wr.bottom - b) {
                    return HTTRANSPARENT;
                }
            }
        }
    } else if (uMsg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ResizeBorderPassThroughSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

inline void InstallResizeBorderPassThrough(HWND child, HWND topWindow) {
    if (!child || !topWindow) return;
    constexpr UINT_PTR kResizePassThroughId = 0x4D414352;
    SetWindowSubclass(child, ResizeBorderPassThroughSubclassProc,
                      kResizePassThroughId, reinterpret_cast<DWORD_PTR>(topWindow));
    WCHAR cls[32]{};
    if (GetClassNameW(child, cls, ARRAYSIZE(cls)) > 0 && _wcsicmp(cls, WC_LISTVIEWW) == 0) {
        if (HWND hdr = ListView_GetHeader(child)) {
            SetWindowSubclass(hdr, ResizeBorderPassThroughSubclassProc,
                              kResizePassThroughId, reinterpret_cast<DWORD_PTR>(topWindow));
        }
    }
}

class OverlayScrollBar {
public:
    OverlayScrollBar() = default;
    ~OverlayScrollBar() { Destroy(); }

    OverlayScrollBar(const OverlayScrollBar&) = delete;
    OverlayScrollBar& operator=(const OverlayScrollBar&) = delete;

    bool Create(HWND parent, HWND targetLv) {
        Destroy();
        if (!parent || !targetLv) return false;
        m_parent = parent;
        m_targetLv = targetLv;
        m_dpiScale = GetWindowDpiScale(parent);

        static bool s_registered = false;
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        if (!s_registered) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = WndProc;
            wc.hInstance = hInst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"MacOverlayScrollBar_Wnd";
            if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
                s_registered = true;
            }
        }

        m_hwnd = CreateWindowExW(
            0, L"MacOverlayScrollBar_Wnd", L"",
            WS_CHILD | WS_CLIPSIBLINGS,
            0, 0, 10, 10,
            parent, nullptr, hInst, this);
        if (!m_hwnd) {
            m_targetLv = nullptr;
            return false;
        }
        SetPropW(m_targetLv, L"MacOverlaySB", this);
        InstallResizeBorderPassThrough(m_hwnd, parent);
        return true;
    }

    void Destroy() {
        if (m_targetLv && IsWindow(m_targetLv)) {
            if (GetPropW(m_targetLv, L"MacOverlaySB") == this) {
                RemovePropW(m_targetLv, L"MacOverlaySB");
            }
        }
        if (m_hwnd && IsWindow(m_hwnd)) {
            KillTimer(m_hwnd, kDragFlushTimerId);
            DestroyWindow(m_hwnd);
        }
        m_hwnd = nullptr;
        m_targetLv = nullptr;
        m_parent = nullptr;
        m_surface.Release();
        m_d2d.Reset();
        m_visible = false;
        m_lastRgnW = -1;
        m_lastRgnH = -1;
        m_dragTimerArmed = false;
        m_hasPendingDrag = false;
        m_useVisualDragPos = false;
    }

    void SetDpiScale(float dpi) {
        m_dpiScale = dpi > 0.0f ? dpi : 1.0f;
        m_surface.Release();
        if (m_visible && m_areaW > 0 && m_areaH > 0) {
            ApplyTargetBounds();
        }
        if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void SetCanvasColor(COLORREF canvas) {
        m_canvasRef = canvas;
        if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void LayoutForArea(int areaX, int areaY, int areaW, int areaH, bool visible) {
        m_areaX = areaX;
        m_areaY = areaY;
        m_areaW = areaW;
        m_areaH = areaH;
        m_visible = visible;
        if (!visible) {
            if (m_hwnd && IsWindow(m_hwnd)) ShowWindow(m_hwnd, SW_HIDE);
            return;
        }
        if (!m_targetLv || !IsWindow(m_targetLv)) return;
        ApplyTargetBounds();
        if (m_hwnd && IsWindow(m_hwnd)) {
            ShowWindow(m_hwnd, SW_SHOWNA);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        Sync();
    }

    bool IsDragging() const { return m_dragging; }

    void SetOnDragEnd(std::function<void()> cb) {
        m_onDragEnd = std::move(cb);
    }

    bool Sync() {
        if (m_inSync || !m_visible || !m_hwnd || !m_targetLv || !IsWindow(m_targetLv)) return false;
        m_inSync = true;
        bool boundsChanged = false;
        const bool hasVScroll = (GetWindowLongW(m_targetLv, GWL_STYLE) & WS_VSCROLL) != 0;
        if (hasVScroll != m_lastHasVScroll && m_areaW > 0 && m_areaH > 0) {
            ApplyTargetBounds();
            boundsChanged = true;
        }
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(m_targetLv, SB_VERT, &si);
        if (hasVScroll != m_cachedHasVScroll ||
            si.nMin != m_cachedMin || si.nMax != m_cachedMax ||
            si.nPage != m_cachedPage || si.nPos != m_cachedPos) {
            m_cachedHasVScroll = hasVScroll;
            m_cachedMin = si.nMin;
            m_cachedMax = si.nMax;
            m_cachedPage = si.nPage;
            m_cachedPos = si.nPos;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        m_inSync = false;
        return boundsChanged;
    }

private:
    static constexpr UINT_PTR kDragFlushTimerId = 0x5342;

    struct ThumbMetrics {
        bool valid = false;
        float thumbY = 0.0f;
        float thumbH = 0.0f;
        float topPad = 4.0f;
        float trackH = 1.0f;
        int nMin = 0;
        int nMax = 0;
        UINT nPage = 0;
        int nPos = 0;
        int maxPos = 1;
    };

    void ApplyTargetBounds() {
        if (!m_targetLv || !IsWindow(m_targetLv)) return;
        const int barW = DipToPx(10.0f, m_dpiScale);
        const int visW = std::max<int>(60, m_areaW - barW);
        const bool hasVScroll = (GetWindowLongW(m_targetLv, GWL_STYLE) & WS_VSCROLL) != 0;
        const int sbW = hasVScroll ? GetSystemMetrics(SM_CXVSCROLL) : 0;
        SetWindowPos(m_targetLv, nullptr, m_areaX, m_areaY, visW + sbW, m_areaH,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (visW != m_lastRgnW || m_areaH != m_lastRgnH) {
            HRGN rgn = CreateRectRgn(0, 0, visW, m_areaH);
            if (rgn && SetWindowRgn(m_targetLv, rgn, FALSE)) {
                m_lastRgnW = visW;
                m_lastRgnH = m_areaH;
            } else if (rgn) {
                DeleteObject(rgn);
            }
        }
        if (m_hwnd && IsWindow(m_hwnd)) {
            SetWindowPos(m_hwnd, nullptr, m_areaX + visW, m_areaY, barW, m_areaH,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        m_lastHasVScroll = hasVScroll;
    }

    ThumbMetrics ComputeMetrics(float hDip) const {
        ThumbMetrics tm;
        if (!m_targetLv || !IsWindow(m_targetLv)) return tm;
        const bool hasVScroll = (GetWindowLongW(m_targetLv, GWL_STYLE) & WS_VSCROLL) != 0;
        if (!hasVScroll) return tm;

        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        if (!GetScrollInfo(m_targetLv, SB_VERT, &si)) return tm;
        if (si.nPage == 0 || si.nMax < static_cast<int>(si.nPage)) return tm;

        float topPad = 4.0f;
        if (IsListViewDetailsMode(m_targetLv)) {
            if (HWND hdr = ListView_GetHeader(m_targetLv); hdr && IsWindowVisible(hdr)) {
                RECT hdrRc{};
                if (GetClientRect(hdr, &hdrRc) && hdrRc.bottom > 0) {
                    topPad = PxToDip(hdrRc.bottom, m_dpiScale) + 4.0f;
                }
            }
        }
        const float trackH = std::max(1.0f, hDip - topPad - 4.0f);
        const float totalRange = static_cast<float>(si.nMax - si.nMin + 1);
        const float thumbH = std::clamp((static_cast<float>(si.nPage) / totalRange) * trackH, 28.0f, trackH);
        const int maxPos = std::max(1, si.nMax - static_cast<int>(si.nPage) + 1 - si.nMin);
        const int effPos = (m_dragging && m_useVisualDragPos)
            ? std::clamp(m_visualDragPos, si.nMin, si.nMin + maxPos)
            : si.nPos;
        const float ratio = std::clamp(static_cast<float>(effPos - si.nMin) / static_cast<float>(maxPos), 0.0f, 1.0f);

        tm.valid = true;
        tm.topPad = topPad;
        tm.trackH = trackH;
        tm.thumbH = thumbH;
        tm.thumbY = topPad + ratio * (trackH - thumbH);
        tm.nMin = si.nMin;
        tm.nMax = si.nMax;
        tm.nPage = si.nPage;
        tm.nPos = si.nPos;
        tm.maxPos = maxPos;
        return tm;
    }

    int ComputeTargetPosFromLiveCursor() const {
        if (!m_hwnd || !IsWindow(m_hwnd)) return -1;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const float hDip = PxToDip(rc.bottom - rc.top, m_dpiScale);
        POINT livePt{};
        GetCursorPos(&livePt);
        ScreenToClient(m_hwnd, &livePt);
        const float yDip = PxToDip(livePt.y, m_dpiScale);
        ThumbMetrics tm = ComputeMetrics(hDip);
        if (!tm.valid) return -1;
        const float travel = std::max(1.0f, tm.trackH - tm.thumbH);
        const float desiredTop = std::clamp(yDip - m_dragGrabOffsetDip - tm.topPad, 0.0f, travel);
        return tm.nMin + static_cast<int>(std::lround((desiredTop / travel) * tm.maxPos));
    }

    void FlushPendingDragScroll(bool syncToVsync) {
        if (!m_hasPendingDrag) return;
        m_hasPendingDrag = false;
        m_lastDragFlushTick = GetTickCount64();
        ScrollTargetToPos(m_pendingDragPos, syncToVsync);
    }

    void ScrollTargetToPos(int targetPos, bool syncToVsync = false) {
        if (!m_targetLv || !IsWindow(m_targetLv)) return;
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        if (!GetScrollInfo(m_targetLv, SB_VERT, &si)) return;
        const int maxPos = std::max(si.nMin, si.nMax - static_cast<int>(si.nPage) + 1);
        targetPos = std::clamp(targetPos, si.nMin, maxPos);
        const int delta = targetPos - si.nPos;
        if (delta == 0) return;

        if (syncToVsync) {
            BOOL dwmOn = FALSE;
            if (SUCCEEDED(DwmIsCompositionEnabled(&dwmOn)) && dwmOn) {
                DwmFlush();
            }
        }

        const bool isDetails = IsListViewDetailsMode(m_targetLv);
        int dy = delta;
        if (isDetails) {
            int rowH = DipToPx(24.0f, m_dpiScale);
            RECT ir{};
            if (ListView_GetItemRect(m_targetLv, 0, &ir, LVIR_BOUNDS) && (ir.bottom - ir.top) > 4) {
                rowH = ir.bottom - ir.top;
            }
            dy = delta * rowH;
        }
        ListView_Scroll(m_targetLv, 0, dy);
        RECT crc{};
        GetClientRect(m_targetLv, &crc);
        const int viewH = std::max<int>(1, crc.bottom - crc.top);
        // Full double-buffered repaint in Details mode eliminates bottom partial-row tearing.
        if (isDetails || std::abs(dy) >= viewH / 2) {
            InvalidateRect(m_targetLv, nullptr, FALSE);
        }
        // Flush ComCtl32's native double-buffered paint atomically inside this DWM frame.
        UpdateWindow(m_targetLv);
        Sync();
        if (m_hwnd && IsWindow(m_hwnd)) UpdateWindow(m_hwnd);
    }

    void Paint(HDC targetDc) {
        if (!m_hwnd) return;
        if (!m_d2d) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
        }
        if (!m_d2d) return;

        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int pxW = std::max(1, static_cast<int>(rc.right - rc.left));
        const int pxH = std::max(1, static_cast<int>(rc.bottom - rc.top));
        const float wDip = PxToDip(pxW, m_dpiScale);
        const float hDip = PxToDip(pxH, m_dpiScale);

        ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale);
        if (!rt) return;

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> br;
        D2D1_COLOR_F bgCol = D2D1::ColorF(
            GetRValue(m_canvasRef) / 255.0f,
            GetGValue(m_canvasRef) / 255.0f,
            GetBValue(m_canvasRef) / 255.0f, 1.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(bgCol, &br)) && br) {
            rt->FillRectangle(D2D1::RectF(0, 0, wDip, hDip), br.Get());
            ThumbMetrics tm = ComputeMetrics(hDip);
            if (tm.valid) {
                float alpha = m_dragging ? 0.56f : (m_hovered ? 0.40f : 0.24f);
                br->SetColor(D2DColor(0xFFFFFF, alpha));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(wDip - 6.5f, tm.thumbY, wDip - 2.0f, tm.thumbY + tm.thumbH),
                        2.25f, 2.25f),
                    br.Get());
            }
        }
        if (!m_surface.EndAndBlit(targetDc)) {
            m_surface.Release();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<OverlayScrollBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = reinterpret_cast<OverlayScrollBar*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self) self->m_hwnd = hwnd;
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
        return self->OnMessage(msg, wParam, lParam);
    }

    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(m_hwnd, &ps);
                Paint(hdc);
                EndPaint(m_hwnd, &ps);
                return 0;
            }
            case WM_MOUSEMOVE: {
                if (!m_tracking) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_tracking = true;
                }
                if (m_dragging) {
                    const int targetPos = ComputeTargetPosFromLiveCursor();
                    if (targetPos >= 0) {
                        // Move the visual thumb immediately; WM_PAINT outranks WM_TIMER for 0ms lag.
                        m_visualDragPos = targetPos;
                        m_useVisualDragPos = true;
                        InvalidateRect(m_hwnd, nullptr, FALSE);

                        m_pendingDragPos = targetPos;
                        m_hasPendingDrag = true;
                        if (!m_dragTimerArmed) {
                            SetTimer(m_hwnd, kDragFlushTimerId, 10, nullptr);
                            m_dragTimerArmed = true;
                        }
                    }
                    return 0;
                }
                if (!m_hovered) {
                    m_hovered = true;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                m_tracking = false;
                if (m_hovered && !m_dragging) {
                    m_hovered = false;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            case WM_LBUTTONDOWN: {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const float hDip = PxToDip(rc.bottom - rc.top, m_dpiScale);
                const float yDip = PxToDip(static_cast<int>(static_cast<short>(HIWORD(lParam))), m_dpiScale);
                ThumbMetrics tm = ComputeMetrics(hDip);
                if (!tm.valid) return 0;

                if (yDip >= tm.thumbY && yDip <= tm.thumbY + tm.thumbH) {
                    m_dragGrabOffsetDip = yDip - tm.thumbY;
                } else {
                    m_dragGrabOffsetDip = tm.thumbH * 0.5f;
                    const float travel = std::max(1.0f, tm.trackH - tm.thumbH);
                    const float desiredTop = std::clamp(yDip - m_dragGrabOffsetDip - tm.topPad, 0.0f, travel);
                    const int targetPos = tm.nMin + static_cast<int>(std::lround((desiredTop / travel) * tm.maxPos));
                    ScrollTargetToPos(targetPos, false);
                }
                m_dragging = true;
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_TIMER:
                if (wParam == kDragFlushTimerId) {
                    KillTimer(m_hwnd, kDragFlushTimerId);
                    m_dragTimerArmed = false;
                    if (m_dragging) {
                        const int livePos = ComputeTargetPosFromLiveCursor();
                        if (livePos >= 0) {
                            m_visualDragPos = livePos;
                            m_pendingDragPos = livePos;
                            m_hasPendingDrag = true;
                        }
                    }
                    FlushPendingDragScroll(true);
                }
                return 0;
            case WM_LBUTTONUP:
                if (m_dragging) {
                    KillTimer(m_hwnd, kDragFlushTimerId);
                    m_dragTimerArmed = false;
                    FlushPendingDragScroll(false);
                    m_dragging = false;
                    m_useVisualDragPos = false;
                    ReleaseCapture();
                    Sync();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    if (m_onDragEnd) m_onDragEnd();
                }
                return 0;
            case WM_CAPTURECHANGED:
                if (m_dragging) {
                    KillTimer(m_hwnd, kDragFlushTimerId);
                    m_dragTimerArmed = false;
                    FlushPendingDragScroll(false);
                    m_dragging = false;
                    m_useVisualDragPos = false;
                    Sync();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    if (m_onDragEnd) m_onDragEnd();
                }
                return 0;
            case WM_MOUSEWHEEL:
                if (m_targetLv && IsWindow(m_targetLv)) {
                    SendMessageW(m_targetLv, WM_MOUSEWHEEL, wParam, lParam);
                    Sync();
                }
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    HWND m_parent = nullptr;
    HWND m_targetLv = nullptr;
    HWND m_hwnd = nullptr;
    float m_dpiScale = 1.0f;
    COLORREF m_canvasRef = kCanvasColorRef;
    int m_areaX = 0;
    int m_areaY = 0;
    int m_areaW = 0;
    int m_areaH = 0;
    int m_lastRgnW = -1;
    int m_lastRgnH = -1;
    bool m_visible = false;
    bool m_lastHasVScroll = false;
    bool m_inSync = false;
    bool m_cachedHasVScroll = false;
    int m_cachedMin = 0;
    int m_cachedMax = 0;
    UINT m_cachedPage = 0;
    int m_cachedPos = 0;
    bool m_hovered = false;
    bool m_tracking = false;
    bool m_dragging = false;
    bool m_dragTimerArmed = false;
    bool m_hasPendingDrag = false;
    int m_pendingDragPos = 0;
    int m_visualDragPos = 0;
    bool m_useVisualDragPos = false;
    ULONGLONG m_lastDragFlushTick = 0;
    float m_dragGrabOffsetDip = 0.0f;
    std::function<void()> m_onDragEnd;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    MacGlassSurface m_surface;
};

inline void SyncAttachedOverlayScrollBar(HWND lv) {
    if (!lv) return;
    if (auto* sb = reinterpret_cast<OverlayScrollBar*>(GetPropW(lv, L"MacOverlaySB"))) {
        sb->Sync();
    }
}

inline void StyleDarkListView(HWND lv) {
    if (!lv) return;
    if (HMODULE ux = GetModuleHandleW(L"uxtheme.dll")) {
        using AllowDarkModeForWindow_t = BOOL(WINAPI*)(HWND, BOOL);
        if (auto fn = reinterpret_cast<AllowDarkModeForWindow_t>(
                GetProcAddress(ux, MAKEINTRESOURCEA(133)))) {
            fn(lv, TRUE);
        }
    }
    SetWindowTheme(lv, L"DarkMode_Explorer", nullptr);
    ListView_SetBkColor(lv, kCanvasColorRef);
    ListView_SetTextBkColor(lv, kCanvasColorRef);
    ListView_SetTextColor(lv, kTextPrimaryRef);
    if (HWND hdr = ListView_GetHeader(lv)) {
        SetWindowTheme(hdr, L"DarkMode_ItemsView", nullptr);
    }
    auto* cache = new ListPaintCache();
    SetPropW(lv, L"MacListCache", cache);
    SetWindowSubclass(lv, DarkListViewHeaderSubclassProc, 0x4D414348, reinterpret_cast<DWORD_PTR>(cache));
}

inline std::wstring FormatBytesZh(uint64_t bytes) {
    WCHAR buf[64]{};
    const double b = static_cast<double>(bytes);
    if (bytes < 1024ULL) {
        swprintf_s(buf, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.1f KB", b / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.1f MB", b / (1024.0 * 1024.0));
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
    } else {
        swprintf_s(buf, L"%.2f TB", b / (1024.0 * 1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

inline std::wstring FormatRateZh(double bytesPerSec) {
    WCHAR buf[64]{};
    if (bytesPerSec < 1024.0) {
        swprintf_s(buf, L"%.0f B/s", bytesPerSec);
    } else if (bytesPerSec < 1024.0 * 1024.0) {
        swprintf_s(buf, L"%.1f KB/s", bytesPerSec / 1024.0);
    } else if (bytesPerSec < 1024.0 * 1024.0 * 1024.0) {
        swprintf_s(buf, L"%.2f MB/s", bytesPerSec / (1024.0 * 1024.0));
    } else {
        swprintf_s(buf, L"%.2f GB/s", bytesPerSec / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

inline std::wstring FormatFileTimeZh(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return L"";
    FILETIME local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) {
        return L"";
    }
    WCHAR buf[64]{};
    swprintf_s(buf, L"%04u/%02u/%02u %02u:%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

inline bool ExtractImageListIconBgra(IImageList* il, int iconIdx, int pxSize,
                                     std::vector<uint8_t>& outBgra) {
    outBgra.clear();
    if (!il || iconIdx < 0 || pxSize <= 0) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxSize;
    bmi.bmiHeader.biHeight = -pxSize;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return false;
    }

    const size_t totalBytes = static_cast<size_t>(pxSize) * static_cast<size_t>(pxSize) * 4u;
    std::memset(bits, 0, totalBytes);

    HDC memDc = CreateCompatibleDC(nullptr);
    if (!memDc) {
        DeleteObject(hBmp);
        return false;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, hBmp);

    IMAGELISTDRAWPARAMS dp{};
    dp.cbSize = sizeof(dp);
    dp.himl = reinterpret_cast<HIMAGELIST>(il);
    dp.i = iconIdx;
    dp.hdcDst = memDc;
    dp.x = 0;
    dp.y = 0;
    dp.cx = pxSize;
    dp.cy = pxSize;
    dp.xBitmap = 0;
    dp.yBitmap = 0;
    dp.rgbBk = CLR_NONE;
    dp.rgbFg = CLR_NONE;
    dp.fStyle = ILD_TRANSPARENT | ILD_SCALE;
    dp.dwRop = SRCCOPY;
    const HRESULT hr = il->Draw(&dp);

    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);

    if (FAILED(hr)) {
        DeleteObject(hBmp);
        return false;
    }

    outBgra.resize(totalBytes);
    std::memcpy(outBgra.data(), bits, totalBytes);
    DeleteObject(hBmp);

    // Fix legacy 24-bit icons that leave alpha = 0 across all pixels.
    bool anyAlpha = false;
    for (size_t i = 3; i < totalBytes; i += 4) {
        if (outBgra[i] != 0) {
            anyAlpha = true;
            break;
        }
    }
    if (!anyAlpha) {
        for (size_t i = 0; i + 3 < totalBytes; i += 4) {
            if (outBgra[i] != 0 || outBgra[i + 1] != 0 || outBgra[i + 2] != 0) {
                outBgra[i + 3] = 255;
            }
        }
    }
    return true;
}

// Reads native color bitmap BGRA bits from an HICON (respecting hbmMask if all alpha bytes are 0).
inline bool ReadHiconNativeBgra(HICON hIcon, int& outW, int& outH, std::vector<uint8_t>& outBgra) {
    outW = 0;
    outH = 0;
    outBgra.clear();
    if (!hIcon) return false;
    ICONINFO ii{};
    if (!GetIconInfo(hIcon, &ii)) return false;
    if (!ii.hbmColor) {
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return false;
    }
    BITMAP bm{};
    if (GetObjectW(ii.hbmColor, sizeof(bm), &bm) <= 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return false;
    }
    const int w = bm.bmWidth;
    const int h = bm.bmHeight;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    outBgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    HDC dc = CreateCompatibleDC(nullptr);
    const int got = dc ? GetDIBits(dc, ii.hbmColor, 0, static_cast<UINT>(h), outBgra.data(), &bmi, DIB_RGB_COLORS) : 0;
    bool anyAlpha = false;
    if (got == h) {
        for (size_t i = 3; i < outBgra.size(); i += 4) {
            if (outBgra[i] != 0) { anyAlpha = true; break; }
        }
        if (!anyAlpha && ii.hbmMask && dc) {
            std::vector<uint8_t> maskBits(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            if (GetDIBits(dc, ii.hbmMask, 0, static_cast<UINT>(h), maskBits.data(), &bmi, DIB_RGB_COLORS) == h) {
                for (size_t i = 0; i + 3 < outBgra.size(); i += 4) {
                    // AND mask: 0 = opaque icon pixel, 255 = transparent background
                    outBgra[i + 3] = (maskBits[i] == 0) ? 255 : 0;
                }
                anyAlpha = true;
            }
        }
        if (!anyAlpha) {
            for (size_t i = 0; i + 3 < outBgra.size(); i += 4) {
                if (outBgra[i] != 0 || outBgra[i + 1] != 0 || outBgra[i + 2] != 0) outBgra[i + 3] = 255;
            }
        }
    }
    if (dc) DeleteDC(dc);
    DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (got != h) {
        outBgra.clear();
        return false;
    }
    outW = w;
    outH = h;
    return true;
}

// Detects Windows SHIL_JUMBO (256x256) or SHIL_EXTRALARGE (48x48) stub icons where the shell
// stamped a smaller bitmap into the top-left corner of the native icon canvas.
inline bool IsTopLeftIconStubHicon(HICON hIcon, float maxFrac = 0.45f) {
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;
    if (!ReadHiconNativeBgra(hIcon, w, h, bgra) || w <= 0 || h <= 0) return false;
    int maxX = -1, maxY = -1;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
        for (int x = 0; x < w; ++x) {
            if (row[x * 4 + 3] > 8) {
                if (x > maxX) maxX = x;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX < 0 || maxY < 0) return false;
    const int limitX = static_cast<int>(std::ceil(static_cast<float>(w) * maxFrac));
    const int limitY = static_cast<int>(std::ceil(static_cast<float>(h) * maxFrac));
    return (maxX < limitX) && (maxY < limitY);
}

// Extracts and cleanly bilinear-resamples an HICON into a dstPx x dstPx BGRA buffer.
inline bool ExtractHiconBgraResized(HICON hIcon, int dstPx, std::vector<uint8_t>& outBgra) {
    outBgra.clear();
    if (!hIcon || dstPx <= 0) return false;
    int srcW = 0, srcH = 0;
    std::vector<uint8_t> src;
    if (!ReadHiconNativeBgra(hIcon, srcW, srcH, src)) return false;
    if (srcW == dstPx && srcH == dstPx) {
        outBgra = std::move(src);
        return true;
    }
    outBgra.resize(static_cast<size_t>(dstPx) * static_cast<size_t>(dstPx) * 4u);
    const float sx = static_cast<float>(srcW) / static_cast<float>(dstPx);
    const float sy = static_cast<float>(srcH) / static_cast<float>(dstPx);
    for (int y = 0; y < dstPx; ++y) {
        const float fy = std::max(0.0f, (static_cast<float>(y) + 0.5f) * sy - 0.5f);
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, srcH - 1);
        const int y1 = std::min(y0 + 1, srcH - 1);
        const float wy = fy - static_cast<float>(y0);
        for (int x = 0; x < dstPx; ++x) {
            const float fx = std::max(0.0f, (static_cast<float>(x) + 0.5f) * sx - 0.5f);
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, srcW - 1);
            const int x1 = std::min(x0 + 1, srcW - 1);
            const float wx = fx - static_cast<float>(x0);
            const float w00 = (1.0f - wx) * (1.0f - wy);
            const float w10 = wx * (1.0f - wy);
            const float w01 = (1.0f - wx) * wy;
            const float w11 = wx * wy;
            const uint8_t* p00 = src.data() + (static_cast<size_t>(y0) * srcW + x0) * 4u;
            const uint8_t* p10 = src.data() + (static_cast<size_t>(y0) * srcW + x1) * 4u;
            const uint8_t* p01 = src.data() + (static_cast<size_t>(y1) * srcW + x0) * 4u;
            const uint8_t* p11 = src.data() + (static_cast<size_t>(y1) * srcW + x1) * 4u;
            uint8_t* dst = outBgra.data() + (static_cast<size_t>(y) * dstPx + x) * 4u;
            for (int c = 0; c < 4; ++c) {
                const float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                dst[c] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
            }
        }
    }
    return true;
}

// Consumes hIcon and returns a cleanly resized dstPx x dstPx HICON (alpha preserved).
inline HICON ResizeHiconClean(HICON hIcon, int dstPx) {
    if (!hIcon) return nullptr;
    if (dstPx <= 0) return hIcon;
    std::vector<uint8_t> resized;
    if (!ExtractHiconBgraResized(hIcon, dstPx, resized)) {
        return hIcon;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = dstPx;
    bmi.bmiHeader.biHeight = -dstPx;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return hIcon;
    }
    std::memcpy(bits, resized.data(), resized.size());
    HBITMAP hMask = CreateBitmap(dstPx, dstPx, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON out = CreateIconIndirect(&ii);
    if (hMask) DeleteObject(hMask);
    DeleteObject(hColor);
    if (out) {
        DestroyIcon(hIcon);
        return out;
    }
    return hIcon;
}

}  // namespace macui
