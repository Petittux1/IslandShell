#pragma once

#include <windows.h>
#include <d2d1.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>

namespace macui {

struct GradientTheme {
    bool enabled = false;
    int colorCount = 2;              // 1..3 color stops
    uint32_t colors[3] = {0xD96B27, 0x4A2545, 0x162447};
    float dotX[3] = {0.22f, 0.78f, 0.55f};
    float dotY[3] = {0.25f, 0.72f, 0.80f};
    float dotLightness[3] = {0.50f, 0.34f, 0.26f};
    float angleDeg = 135.0f;         // 0..360
    float intensity = 0.52f;         // 0.15..0.90
    float grain = 0.08f;             // 0.0..0.35
    bool autoAccent = false;         // derive vibrant accent from colors[0] when enabled
    uint32_t accentRgb = 0x0A84FF;   // custom accent color (default macOS blue)
    bool transparencyEnabled = true; // enable Acrylic glass transparency on window chrome
    float transparency = 0.55f;      // 0.0 (solid) .. 1.0 (maximum glass transparency)
    int backdropMode = 1;            // 0 = Opaque, 1 = Acrylic, 2 = HyperGlass, 3 = UltraGlass
    int menuBackdropMode = -1;       // -1 = Auto (follow backdropMode), 0 = Opaque, 1 = Acrylic, 2 = HyperGlass, 3 = UltraGlass
    float hgFrost = 0.65f;           // 0.0 .. 1.0 (HyperGlass)
    float hgRefraction = 0.45f;      // 0.0 .. 1.0 (HyperGlass)
    float hgTint = 0.35f;            // 0.0 .. 1.0 (HyperGlass)
    float hgSaturation = 1.18f;      // 0.5 .. 1.8 (HyperGlass)
    float ugTransparency = 0.45f;    // 0.0 (opaque theme glass) .. 1.0 (fully transparent)
    float ugFrost = 0.90f;           // 0.0 .. 1.0 (UltraGlass)
    float ugRefraction = 0.45f;      // 0.0 .. 1.0 (UltraGlass)
    float ugTint = 0.35f;            // 0.0 .. 1.0 (UltraGlass)
    float ugSaturation = 1.25f;      // 0.5 .. 1.8 (UltraGlass)
    bool hgFreezeUnfocused = true;   // freeze capture when unfocused (0% GPU/CPU)
    bool macosIconsFinder = false;   // optional macOS icon pack in MacFinder
    bool macosIconsDesktop = false;  // optional macOS icon pack on Desktop
    bool macosFolderTint = false;    // optional Tahoe-style accent-tinted folders
    int windowBtnStyle = 0;          // 0 = macOS (Liquid Glass dots), 1 = Windows (stylized — □ ×)
    int windowBtnOrder[3] = {0, 1, 2}; // action at [left, mid, right]: 0=Close, 1=Minimize, 2=Maximize
    // 1 = opaque UltraGlass chrome scrim, 0 = fully transparent (controlled by ugTransparency slider)
    float UltraScrimScale() const { return std::clamp(1.0f - ugTransparency, 0.0f, 1.0f); }
    int EffectiveMenuBackdropMode() const {
        return (menuBackdropMode >= 0 && menuBackdropMode <= 3)
            ? menuBackdropMode
            : std::clamp(backdropMode, 0, 3);
    }
};

void NormalizeWindowBtnOrder(int order[3]);

struct GradientPreset {
    bool enabled;
    int colorCount;
    uint32_t colors[3];
    float dotX[3];
    float dotY[3];
    float dotLightness[3];
    float angleDeg;
    float intensity;
    float grain;
};

extern const GradientPreset kGradientPresets[6];
extern const uint32_t kAccentSwatches[8];
uint32_t RgbFromHsv(float hDeg, float s, float v);

// Cross-process broadcast message when user saves/changes the gradient or accent theme.
UINT GetGradientThemeChangedMessage();

GradientTheme LoadGradientTheme();
// The theme as theme_gradient.ini text (unknown keys ignored, values clamped on read).
GradientTheme ParseGradientTheme(const std::string& text);
std::string SerializeGradientTheme(const GradientTheme& theme);
void SaveAndBroadcastGradientTheme(const GradientTheme& theme);

struct ThemeSurfacePalette {
    COLORREF canvas = RGB(20, 21, 26);
    COLORREF header = RGB(26, 28, 35);
    COLORREF headerHot = RGB(36, 40, 52);
    COLORREF headerSep = RGB(45, 49, 60);
    COLORREF surface = RGB(36, 39, 48);
    COLORREF chromeBase = RGB(24, 26, 32);
};

// Derived color helpers
ThemeSurfacePalette GetThemeSurfacePalette(const GradientTheme& theme);
uint32_t GetEffectiveAccentRgb(const GradientTheme& theme);
D2D1_COLOR_F GetThemeAccentD2D(const GradientTheme& theme, float alpha = 1.0f);
D2D1_COLOR_F GetThemeSelectionFillD2D(const GradientTheme& theme);
COLORREF GetThemeCanvasColorRef(const GradientTheme& theme);
COLORREF GetThemeSelectionBgRef(const GradientTheme& theme);

// High-performance Direct2D gradient + atmospheric glow + optional static film grain backdrop.
// Clips to targetRect while aligning the gradient space to windowRect so titlebar, sidebar,
// toolbar, and status bar flow seamlessly like Zen Browser / Arc.
// Pass isGlassRegion=false for areas outside DwmExtendFrameIntoClientArea so they fill an
// opaque dark graphite base and never show black transparency artifacts.
void FillThemeGradientBackdrop(ID2D1RenderTarget* rt,
                               const D2D1_RECT_F& windowRect,
                               const D2D1_RECT_F& targetRect,
                               const GradientTheme& theme,
                               float surfaceAlphaScale = 1.0f,
                               bool isGlassRegion = true);

// Opens (or toggles/focuses) the interactive Zen/Arc-style gradient & accent picker window.
// Calls onLiveChange immediately during drags/clicks for smooth live preview.
void ShowGradientThemePicker(HWND owner,
                             std::function<void(const GradientTheme&)> onLiveChange = nullptr);

}  // namespace macui
