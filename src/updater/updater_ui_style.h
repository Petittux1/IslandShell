#pragma once

#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <windows.h>

#include <algorithm>

namespace updaterui {

inline macui::GradientTheme MakeAcrylicDialogTheme(const macui::GradientTheme& src) {
    macui::GradientTheme t = src;
    // Always render Setup & Updater as true dark Acrylic (never HyperGlass alpha=0 skip or Opaque).
    t.backdropMode = 1;
    t.transparencyEnabled = true;
    t.transparency = std::clamp(src.transparency, 0.50f, 0.72f);
    return t;
}

inline void ApplyAcrylicDialogBackdrop(HWND hwnd, bool forceRefresh = false) {
    if (!hwnd) return;
    macui::ApplyMacLiquidGlassBackdrop(hwnd, MARGINS{-1, -1, -1, -1}, true, forceRefresh, false);
    COLORREF rim = RGB(78, 84, 98);
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

inline void DrawAcrylicDialogBackdrop(ID2D1RenderTarget* rt, float dipW, float dipH,
                                      const macui::GradientTheme& theme) {
    if (!rt) return;
    const D2D1_RECT_F full = D2D1::RectF(0.0f, 0.0f, dipW, dipH);
    macui::FillThemeGradientBackdrop(rt, full, full, MakeAcrylicDialogTheme(theme), 0.85f, true);
}

inline D2D1_COLOR_F kCardFill() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f); }
inline D2D1_COLOR_F kCardHover() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.105f); }
inline D2D1_COLOR_F kCardBorder() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f); }
inline D2D1_COLOR_F kPillFill() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f); }
inline D2D1_COLOR_F kPillHover() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.155f); }
inline D2D1_COLOR_F kPillActive() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f); }
inline D2D1_COLOR_F kPillDisabled() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.04f); }
inline D2D1_COLOR_F kPillBorder() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f); }
inline D2D1_COLOR_F kDivider() { return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f); }
inline D2D1_COLOR_F kCloseHover() { return D2D1::ColorF(0.90f, 0.25f, 0.28f, 0.80f); }
inline D2D1_COLOR_F kDangerFill(bool hot) { return D2D1::ColorF(0.88f, 0.28f, 0.30f, hot ? 0.34f : 0.20f); }
inline D2D1_COLOR_F kDangerBorder() { return D2D1::ColorF(0.96f, 0.44f, 0.46f, 0.42f); }

}  // namespace updaterui
