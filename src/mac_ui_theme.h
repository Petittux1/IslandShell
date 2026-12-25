#pragma once

#include <windows.h>
#include <commctrl.h>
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
#include <string>
#include <vector>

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

inline void ApplyMacLiquidGlassBackdrop(HWND hwnd, const MARGINS& glassMargins,
                                        bool enableAcrylic = true, bool forceRefresh = false) {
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
    if (enableAcrylic && forceRefresh) {
        DWORD none = 1u;  // DWMSBT_NONE — forces DWM to rebuild Acrylic after DWMWA_CLOAK
        DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &none, sizeof(none));
    }
    DWORD backdrop = enableAcrylic ? 3u : 1u;  // 3 = DWMSBT_TRANSIENTWINDOW (Win11 Acrylic), 1 = DWMSBT_NONE
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(38), &backdrop, sizeof(backdrop));
    DwmExtendFrameIntoClientArea(hwnd, &glassMargins);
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
    InvalidateRect(hwnd, nullptr, FALSE);
}

inline bool HandleOpenAnimUncloakMessage(HWND hwnd, UINT msg, WPARAM wParam) {
    static const UINT s_msgUncloak = RegisterWindowMessageW(kAnimHookUncloakMsg);
    if (msg == s_msgUncloak || (msg == WM_TIMER && wParam == kAnimUncloakFailsafeTimerId)) {
        UncloakWindowForOpenAnim(hwnd);
        return true;
    }
    return false;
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
class MacGlassSurface {
public:
    ~MacGlassSurface() { Release(); }

    uint64_t RenderTargetGen() const { return m_rtGen; }

    void Release() {
        m_rt.Reset();
        m_rtGen = 0;
        ReleaseBitmapOnly();
    }

    ID2D1DCRenderTarget* Begin(ID2D1Factory* factory, int pxW, int pxH, float dpiScale) {
        if (!EnsureSurface(factory, pxW, pxH, dpiScale)) return nullptr;
        RECT bindRc{0, 0, pxW, pxH};
        if (FAILED(m_rt->BindDC(m_dc, &bindRc))) {
            m_rt.Reset();
            m_rtGen = 0;
            return nullptr;
        }
        m_rt->BeginDraw();
        m_rt->Clear(D2D1::ColorF(0, 0, 0, 0));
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
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f * dpiScale, 96.0f * dpiScale);
            if (FAILED(factory->CreateDCRenderTarget(&props, &m_rt)) || !m_rt) {
                m_rtGen = 0;
                return false;
            }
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

inline int HitTestTrafficLights(float dipX, float dipY, float centerY) {
    const float r = 8.5f;
    for (int i = 0; i < 3; i++) {
        float cx = kTrafficLeftMargin + kTrafficRadius + i * kTrafficSpacing;
        float dx = dipX - cx;
        float dy = dipY - centerY;
        if (dx * dx + dy * dy <= r * r) {
            return i;
        }
    }
    return -1;
}

inline bool IsOverTrafficLightsGroup(float dipX, float dipY, float centerY) {
    float left = kTrafficLeftMargin - 6.0f;
    float right = kTrafficLeftMargin + kTrafficRadius * 2.0f + kTrafficSpacing * 2.0f + 6.0f;
    return dipX >= left && dipX <= right && dipY >= (centerY - 11.0f) && dipY <= (centerY + 11.0f);
}

// Liquid-glass animated vector traffic lights (no ×/−/+ glyphs on hover).
inline void DrawTrafficLights(ID2D1Factory* factory, ID2D1RenderTarget* rt,
                              float centerY, bool windowActive, float hoverAnim,
                              int hoveredBtn) {
    if (!factory || !rt) return;

    static const uint32_t kTopColors[3] = {0xFF7B74, 0xFFD052, 0x46E05C};
    static const uint32_t kBotColors[3] = {0xE03E36, 0xDE9610, 0x18A12F};
    static const uint32_t kGlowColors[3] = {0xFF5F57, 0xFEBC2E, 0x28C840};

    ID2D1SolidColorBrush* solid = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2DColor(0xFFFFFF), &solid)) || !solid) return;

    const bool colored = windowActive || hoverAnim > 0.05f;
    const float clampedAnim = std::clamp(hoverAnim, 0.0f, 1.0f);

    for (int i = 0; i < 3; i++) {
        const float cx = kTrafficLeftMargin + kTrafficRadius + i * kTrafficSpacing;
        const bool isThisHovered = (hoveredBtn == i);
        const float r = kTrafficRadius + (isThisHovered ? 0.55f * clampedAnim : 0.0f);

        // Soft liquid glow behind orb when hovered
        if (clampedAnim > 0.01f && colored) {
            float glowAlpha = isThisHovered ? 0.36f * clampedAnim : 0.14f * clampedAnim;
            solid->SetColor(D2DColor(kGlowColors[i], glowAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, centerY), r + 2.8f, r + 2.8f), solid);
        }

        D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F(cx, centerY), r, r);

        if (colored) {
            D2D1_GRADIENT_STOP orbStops[2] = {
                {0.0f, D2DColor(kTopColors[i], 0.96f)},
                {1.0f, D2DColor(kBotColors[i], 0.96f)},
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
    HDC memDc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    int w = 0;
    int h = 0;
    ULONGLONG lastWheelTick = 0;

    void Release() {
        if (memDc) {
            if (oldBmp) SelectObject(memDc, oldBmp);
            DeleteDC(memDc);
            memDc = nullptr;
        }
        if (bmp) {
            DeleteObject(bmp);
            bmp = nullptr;
        }
        oldBmp = nullptr;
        w = 0;
        h = 0;
    }

    ~ListPaintCache() { Release(); }
};

inline ULONGLONG GetListViewLastWheelTick(HWND lv) {
    if (!lv) return 0;
    if (auto* cache = reinterpret_cast<ListPaintCache*>(GetPropW(lv, L"MacListCache"))) {
        return cache->lastWheelTick;
    }
    return 0;
}

inline void SyncAttachedOverlayScrollBar(HWND lv);

inline void EraseListViewColumnLinesInDc(HWND lv, HDC memDc, int clipTop, int clipBottom) {
    if (!lv || !memDc) return;
    if ((GetWindowLongW(lv, GWL_STYLE) & LVS_TYPEMASK) != LVS_REPORT) return;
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
            : std::max<int>(lrc.left, x - 3);
        srcX = std::clamp<int>(srcX, lrc.left, lrc.right - 1);

        if (x - 1 >= lrc.left && x - 1 < lrc.right) {
            BitBlt(memDc, x - 1, topY, 1, h, memDc, srcX, topY, SRCCOPY);
        }
        if (x >= lrc.left && x < lrc.right) {
            BitBlt(memDc, x, topY, 1, h, memDc, srcX, topY, SRCCOPY);
        }
        if (x + 1 >= lrc.left && x + 1 < lrc.right) {
            BitBlt(memDc, x + 1, topY, 1, h, memDc, srcX, topY, SRCCOPY);
        }
    }

    // Erase any trailing 1 px right-edge border line
    if (lrc.right >= 4) {
        const int edgeSrc = lrc.right - 3;
        BitBlt(memDc, lrc.right - 2, topY, 1, h, memDc, edgeSrc, topY, SRCCOPY);
        BitBlt(memDc, lrc.right - 1, topY, 1, h, memDc, edgeSrc, topY, SRCCOPY);
    }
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
        if ((GetWindowLongW(hWnd, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT) {
            return 1;
        }
    } else if (uMsg == WM_PAINT) {
        if ((GetWindowLongW(hWnd, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT) {
            PAINTSTRUCT ps{};
            HDC paintDc = BeginPaint(hWnd, &ps);
            RECT crc{};
            GetClientRect(hWnd, &crc);
            const int w = crc.right - crc.left;
            const int h = crc.bottom - crc.top;
            if (w > 0 && h > 0 && paintDc && cache) {
                if (w != cache->w || h != cache->h || !cache->memDc || !cache->bmp) {
                    cache->Release();
                    cache->memDc = CreateCompatibleDC(paintDc);
                    cache->bmp = cache->memDc ? CreateCompatibleBitmap(paintDc, w, h) : nullptr;
                    if (cache->memDc && cache->bmp) {
                        cache->oldBmp = SelectObject(cache->memDc, cache->bmp);
                        cache->w = w;
                        cache->h = h;
                    } else {
                        cache->Release();
                    }
                }

                if (cache->memDc && cache->bmp) {
                    int blitTop = ps.rcPaint.top;
                    if (HWND hdr = ListView_GetHeader(hWnd); hdr && IsWindowVisible(hdr)) {
                        RECT hrc{};
                        if (GetClientRect(hdr, &hrc)) {
                            MapWindowPoints(hdr, hWnd, reinterpret_cast<POINT*>(&hrc), 2);
                            blitTop = std::max<int>(blitTop, hrc.bottom);
                        }
                    }
                    const int dirtyTop = std::max<int>(ps.rcPaint.top, blitTop);
                    const int dirtyBot = std::min<int>(ps.rcPaint.bottom, crc.bottom);
                    const int dirtyLeft = std::max<int>(ps.rcPaint.left, crc.left);
                    const int dirtyRight = std::min<int>(ps.rcPaint.right, crc.right);

                    if (dirtyTop < dirtyBot && dirtyLeft < dirtyRight) {
                        HRGN clipRgn = CreateRectRgn(dirtyLeft, dirtyTop, dirtyRight, dirtyBot);
                        if (clipRgn) {
                            SelectClipRgn(cache->memDc, clipRgn);
                            DeleteObject(clipRgn);
                        }
                        RECT dirtyRc{dirtyLeft, dirtyTop, dirtyRight, dirtyBot};
                        HBRUSH bgBr = CreateSolidBrush(ListView_GetBkColor(hWnd));
                        if (bgBr) {
                            FillRect(cache->memDc, &dirtyRc, bgBr);
                            DeleteObject(bgBr);
                        }
                        DefSubclassProc(hWnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(cache->memDc),
                                        PRF_CLIENT | PRF_ERASEBKGND);
                        EraseListViewColumnLinesInDc(hWnd, cache->memDc, dirtyTop, dirtyBot);
                        SelectClipRgn(cache->memDc, nullptr);

                        if (HWND edit = ListView_GetEditControl(hWnd); edit && IsWindowVisible(edit)) {
                            RECT erc{};
                            if (GetClientRect(edit, &erc)) {
                                MapWindowPoints(edit, hWnd, reinterpret_cast<POINT*>(&erc), 2);
                                ExcludeClipRect(paintDc, erc.left, erc.top, erc.right, erc.bottom);
                            }
                        }
                        BitBlt(paintDc, dirtyLeft, dirtyTop,
                               dirtyRight - dirtyLeft,
                               dirtyBot - dirtyTop,
                               cache->memDc, dirtyLeft, dirtyTop, SRCCOPY);
                    }
                }
            }
            EndPaint(hWnd, &ps);
            SyncAttachedOverlayScrollBar(hWnd);
            return 0;
        }
    } else if (uMsg == WM_MOUSEWHEEL) {
        if (cache) cache->lastWheelTick = GetTickCount64();
        LRESULT res = DefSubclassProc(hWnd, uMsg, wParam, lParam);
        SyncAttachedOverlayScrollBar(hWnd);
        return res;
    } else if (uMsg == WM_VSCROLL || uMsg == WM_KEYDOWN ||
               uMsg == LVM_SETITEMCOUNT || uMsg == LVM_ENSUREVISIBLE ||
               uMsg == LVM_SCROLL || uMsg == WM_SIZE) {
        LRESULT res = DefSubclassProc(hWnd, uMsg, wParam, lParam);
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
            DestroyWindow(m_hwnd);
        }
        m_hwnd = nullptr;
        m_targetLv = nullptr;
        m_parent = nullptr;
        m_surface.Release();
        m_d2d.Reset();
        m_visible = false;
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
        HRGN rgn = CreateRectRgn(0, 0, visW, m_areaH);
        if (rgn && !SetWindowRgn(m_targetLv, rgn, TRUE)) {
            DeleteObject(rgn);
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
        if ((GetWindowLongW(m_targetLv, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT) {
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
        const float ratio = std::clamp(static_cast<float>(si.nPos - si.nMin) / static_cast<float>(maxPos), 0.0f, 1.0f);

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

    void ScrollTargetToPos(int targetPos) {
        if (!m_targetLv || !IsWindow(m_targetLv)) return;
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        if (!GetScrollInfo(m_targetLv, SB_VERT, &si)) return;
        const int maxPos = std::max(si.nMin, si.nMax - static_cast<int>(si.nPage) + 1);
        targetPos = std::clamp(targetPos, si.nMin, maxPos);
        const int delta = targetPos - si.nPos;
        if (delta == 0) return;

        if ((GetWindowLongW(m_targetLv, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT) {
            int rowH = DipToPx(24.0f, m_dpiScale);
            RECT ir{};
            if (ListView_GetItemRect(m_targetLv, 0, &ir, LVIR_BOUNDS) && (ir.bottom - ir.top) > 4) {
                rowH = ir.bottom - ir.top;
            }
            ListView_Scroll(m_targetLv, 0, delta * rowH);
        } else {
            ListView_Scroll(m_targetLv, 0, delta);
        }
        Sync();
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
                    RECT rc{};
                    GetClientRect(m_hwnd, &rc);
                    const float hDip = PxToDip(rc.bottom - rc.top, m_dpiScale);
                    const float yDip = PxToDip(static_cast<int>(static_cast<short>(HIWORD(lParam))), m_dpiScale);
                    ThumbMetrics tm = ComputeMetrics(hDip);
                    if (tm.valid) {
                        const float travel = std::max(1.0f, tm.trackH - tm.thumbH);
                        const float desiredTop = std::clamp(yDip - m_dragGrabOffsetDip - tm.topPad, 0.0f, travel);
                        const int targetPos = tm.nMin + static_cast<int>(std::lround((desiredTop / travel) * tm.maxPos));
                        ScrollTargetToPos(targetPos);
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
                    ScrollTargetToPos(targetPos);
                }
                m_dragging = true;
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_LBUTTONUP:
                if (m_dragging) {
                    m_dragging = false;
                    ReleaseCapture();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    if (m_onDragEnd) m_onDragEnd();
                }
                return 0;
            case WM_CAPTURECHANGED:
                if (m_dragging) {
                    m_dragging = false;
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

}  // namespace macui
