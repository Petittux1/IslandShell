#include "mac_gradient_theme.h"
#include "mac_i18n.h"
#include "mac_ui_theme.h"

#include <dwrite.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace macui {
namespace {

constexpr PCWSTR kThemePickerClass = L"MacIslandDock_ThemePicker";
constexpr float kPickerW = 340.0f;
constexpr float kPickerH = 614.0f;
constexpr float kPi = 3.14159265358979323846f;

}  // namespace

const uint32_t kAccentSwatches[8] = {
    0x0A84FF,  // Blue
    0xBF5AF2,  // Purple
    0xFF375F,  // Pink
    0xFF9F0A,  // Orange
    0xFFD60A,  // Gold
    0x30D158,  // Green
    0x64D2FF,  // Cyan
    0x98A2B3,  // Silver
};

const GradientPreset kGradientPresets[6] = {
    // 0: Default graphite (gradient off)
    {false, 2, {0x242834, 0x161820, 0x14151A}, {0.22f, 0.78f, 0.50f}, {0.25f, 0.72f, 0.80f}, {0.22f, 0.16f, 0.14f}, 135.0f, 0.45f, 0.0f},
    // 1: Arc Amber (warm sunset amber + plum, matching Arke / Arc screenshot)
    {true,  3, {0xD96B27, 0x5B2852, 0x172033}, {0.14f, 0.46f, 0.86f}, {0.28f, 0.62f, 0.76f}, {0.50f, 0.28f, 0.20f}, 125.0f, 0.62f, 0.09f},
    // 2: Zen Aurora
    {true,  3, {0x2D4FE8, 0x14B8A6, 0x7C3AED}, {0.16f, 0.54f, 0.84f}, {0.24f, 0.68f, 0.28f}, {0.52f, 0.42f, 0.52f}, 135.0f, 0.58f, 0.08f},
    // 3: Sakura Dusk
    {true,  3, {0xE14D8C, 0x6B2D6C, 0x1C1E38}, {0.18f, 0.56f, 0.82f}, {0.22f, 0.58f, 0.82f}, {0.56f, 0.34f, 0.22f}, 145.0f, 0.56f, 0.08f},
    // 4: Emerald Mist
    {true,  3, {0x16A34A, 0x0D9488, 0x10222A}, {0.18f, 0.52f, 0.86f}, {0.32f, 0.64f, 0.74f}, {0.42f, 0.36f, 0.16f}, 120.0f, 0.54f, 0.07f},
    // 5: Cobalt Sunset
    {true,  3, {0x2563EB, 0xC026D3, 0xEA580C}, {0.14f, 0.52f, 0.86f}, {0.30f, 0.24f, 0.76f}, {0.50f, 0.48f, 0.52f}, 115.0f, 0.56f, 0.09f},
};

void NormalizeWindowBtnOrder(int order[3]) {
    if (!order) return;
    bool seen[3] = {false, false, false};
    bool ok = true;
    for (int i = 0; i < 3; i++) {
        if (order[i] < 0 || order[i] > 2 || seen[order[i]]) {
            ok = false;
            break;
        }
        seen[order[i]] = true;
    }
    if (!ok) {
        order[0] = 0;
        order[1] = 1;
        order[2] = 2;
    }
}

uint32_t RgbFromHsv(float hDeg, float s, float v) {
    hDeg = std::fmod(hDeg, 360.0f);
    if (hDeg < 0.0f) hDeg += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(hDeg / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0, g = 0, b = 0;
    if (hDeg < 60.0f)      { r = c; g = x; b = 0; }
    else if (hDeg < 120.0f){ r = x; g = c; b = 0; }
    else if (hDeg < 180.0f){ r = 0; g = c; b = x; }
    else if (hDeg < 240.0f){ r = 0; g = x; b = c; }
    else if (hDeg < 300.0f){ r = x; g = 0; b = c; }
    else                   { r = c; g = 0; b = x; }
    uint32_t ri = static_cast<uint32_t>(std::clamp((r + m) * 255.0f + 0.5f, 0.0f, 255.0f));
    uint32_t gi = static_cast<uint32_t>(std::clamp((g + m) * 255.0f + 0.5f, 0.0f, 255.0f));
    uint32_t bi = static_cast<uint32_t>(std::clamp((b + m) * 255.0f + 0.5f, 0.0f, 255.0f));
    return (ri << 16) | (gi << 8) | bi;
}

namespace {

void RgbToHsv(uint32_t rgb, float& hDeg, float& s, float& v) {
    float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
    float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
    float b = static_cast<float>(rgb & 0xFF) / 255.0f;
    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float d = maxC - minC;
    v = maxC;
    s = (maxC > 0.0001f) ? (d / maxC) : 0.0f;
    if (d < 0.0001f) {
        hDeg = 0.0f;
    } else if (maxC == r) {
        hDeg = 60.0f * std::fmod(((g - b) / d), 6.0f);
    } else if (maxC == g) {
        hDeg = 60.0f * (((b - r) / d) + 2.0f);
    } else {
        hDeg = 60.0f * (((r - g) / d) + 4.0f);
    }
    if (hDeg < 0.0f) hDeg += 360.0f;
}

uint32_t BoostAccentRgb(uint32_t rgb) {
    float h = 0, s = 0, v = 0;
    RgbToHsv(rgb, h, s, v);
    s = std::clamp(s, 0.45f, 0.90f);
    v = std::clamp(v, 0.78f, 1.0f);
    return RgbFromHsv(h, s, v);
}

uint32_t BlendRgb(uint32_t base, uint32_t top, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    uint32_t r = static_cast<uint32_t>(((base >> 16) & 0xFF) * inv + ((top >> 16) & 0xFF) * t + 0.5f);
    uint32_t g = static_cast<uint32_t>(((base >> 8) & 0xFF) * inv + ((top >> 8) & 0xFF) * t + 0.5f);
    uint32_t b = static_cast<uint32_t>((base & 0xFF) * inv + (top & 0xFF) * t + 0.5f);
    return (std::min(255u, r) << 16) | (std::min(255u, g) << 8) | std::min(255u, b);
}

std::wstring GetThemeIniPath(bool ensureDir) {
    WCHAR localApp[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp))) {
        return L"";
    }
    std::wstring dir = std::wstring(localApp) + L"\\MacIslandDock";
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\theme_gradient.ini";
}

uint32_t ParseHexRgb(const std::string& s, uint32_t fallback) {
    if (s.empty()) return fallback;
    char* end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (end == s.c_str()) return fallback;
    return static_cast<uint32_t>(v & 0xFFFFFF);
}

float ParseFloat(const std::string& s, float fallback, float lo, float hi) {
    if (s.empty()) return fallback;
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

std::mutex g_themeMu;
bool g_themeLoaded = false;
GradientTheme g_cachedTheme;

GradientTheme ParseThemeText(const std::string& text);

GradientTheme ReadThemeFromDisk() {
    GradientTheme t;
    std::wstring path = GetThemeIniPath(false);
    if (path.empty()) return t;

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return t;
    char buf[4096]{};
    DWORD got = 0;
    ReadFile(hFile, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(hFile);

    return ParseThemeText(std::string(buf, got));
}

GradientTheme ParseThemeText(const std::string& text) {
    GradientTheme t;
    size_t pos = 0;
    bool sawBackdropMode = false;
    bool legacyTintOnly = false;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "enabled") t.enabled = (v == "1");
            else if (k == "colorCount") t.colorCount = std::clamp(std::atoi(v.c_str()), 1, 3);
            else if (k == "color0") t.colors[0] = ParseHexRgb(v, t.colors[0]);
            else if (k == "color1") t.colors[1] = ParseHexRgb(v, t.colors[1]);
            else if (k == "color2") t.colors[2] = ParseHexRgb(v, t.colors[2]);
            else if (k == "dotX0") t.dotX[0] = ParseFloat(v, t.dotX[0], 0.0f, 1.0f);
            else if (k == "dotX1") t.dotX[1] = ParseFloat(v, t.dotX[1], 0.0f, 1.0f);
            else if (k == "dotX2") t.dotX[2] = ParseFloat(v, t.dotX[2], 0.0f, 1.0f);
            else if (k == "dotY0") t.dotY[0] = ParseFloat(v, t.dotY[0], 0.0f, 1.0f);
            else if (k == "dotY1") t.dotY[1] = ParseFloat(v, t.dotY[1], 0.0f, 1.0f);
            else if (k == "dotY2") t.dotY[2] = ParseFloat(v, t.dotY[2], 0.0f, 1.0f);
            else if (k == "dotL0") t.dotLightness[0] = ParseFloat(v, t.dotLightness[0], 0.12f, 0.85f);
            else if (k == "dotL1") t.dotLightness[1] = ParseFloat(v, t.dotLightness[1], 0.12f, 0.85f);
            else if (k == "dotL2") t.dotLightness[2] = ParseFloat(v, t.dotLightness[2], 0.12f, 0.85f);
            else if (k == "angleDeg") t.angleDeg = ParseFloat(v, t.angleDeg, 0.0f, 360.0f);
            else if (k == "intensity") t.intensity = ParseFloat(v, t.intensity, 0.15f, 0.90f);
            else if (k == "grain") t.grain = ParseFloat(v, t.grain, 0.0f, 0.35f);
            else if (k == "autoAccent") t.autoAccent = (v == "1");
            else if (k == "accentRgb") t.accentRgb = ParseHexRgb(v, t.accentRgb);
            else if (k == "transparencyEnabled") t.transparencyEnabled = (v == "1");
            else if (k == "transparency") t.transparency = ParseFloat(v, t.transparency, 0.0f, 1.0f);
            else if (k == "backdropMode") { t.backdropMode = std::clamp(std::atoi(v.c_str()), 0, 3); sawBackdropMode = true; }
            else if (k == "menuBackdropMode") t.menuBackdropMode = std::clamp(std::atoi(v.c_str()), -1, 3);
            else if (k == "hgFrost") t.hgFrost = ParseFloat(v, t.hgFrost, 0.0f, 1.0f);
            else if (k == "hgRefraction") t.hgRefraction = ParseFloat(v, t.hgRefraction, 0.0f, 1.0f);
            else if (k == "hgTint") t.hgTint = ParseFloat(v, t.hgTint, 0.0f, 1.0f);
            else if (k == "hgSaturation") t.hgSaturation = ParseFloat(v, t.hgSaturation, 0.5f, 1.8f);
            else if (k == "ugTransparency") t.ugTransparency = ParseFloat(v, t.ugTransparency, 0.0f, 1.0f);
            else if (k == "ugFrost") t.ugFrost = ParseFloat(v, t.ugFrost, 0.0f, 1.0f);
            else if (k == "ugRefraction") t.ugRefraction = ParseFloat(v, t.ugRefraction, 0.0f, 1.0f);
            else if (k == "ugTint") t.ugTint = ParseFloat(v, t.ugTint, 0.0f, 1.0f);
            else if (k == "ugSaturation") t.ugSaturation = ParseFloat(v, t.ugSaturation, 0.5f, 1.8f);
            else if (k == "hgFreezeUnfocused") t.hgFreezeUnfocused = (v == "1");
            else if (k == "hgTintOnly") legacyTintOnly = (v == "1");
            else if (k == "macosIconsFinder") t.macosIconsFinder = (v == "1");
            else if (k == "macosIconsDesktop") t.macosIconsDesktop = (v == "1");
            else if (k == "macosFolderTint") t.macosFolderTint = (v == "1");
            else if (k == "windowBtnStyle") t.windowBtnStyle = std::clamp(std::atoi(v.c_str()), 0, 1);
            else if (k == "windowBtnOrder") {
                int a = 0, b = 1, c = 2;
                if (std::sscanf(v.c_str(), "%d,%d,%d", &a, &b, &c) == 3) {
                    t.windowBtnOrder[0] = a;
                    t.windowBtnOrder[1] = b;
                    t.windowBtnOrder[2] = c;
                    NormalizeWindowBtnOrder(t.windowBtnOrder);
                }
            }
        }
        pos = (eol < text.size()) ? (eol + 1) : text.size();
    }
    if (!sawBackdropMode) {
        t.backdropMode = t.transparencyEnabled ? 1 : 0;
    } else {
        t.transparencyEnabled = (t.backdropMode != 0);
    }
    // Backward compatibility: the old HyperGlass "tinted glass" flag is now the UltraGlass mode.
    if (legacyTintOnly && t.backdropMode == 2) t.backdropMode = 3;
    return t;
}

std::string FormatThemeText(const GradientTheme& t) {
    int btnOrder[3] = {t.windowBtnOrder[0], t.windowBtnOrder[1], t.windowBtnOrder[2]};
    NormalizeWindowBtnOrder(btnOrder);

    char buf[1536]{};
    int len = std::snprintf(
        buf, sizeof(buf),
        "enabled=%d\n"
        "colorCount=%d\n"
        "color0=%06X\ncolor1=%06X\ncolor2=%06X\n"
        "dotX0=%.4f\ndotX1=%.4f\ndotX2=%.4f\n"
        "dotY0=%.4f\ndotY1=%.4f\ndotY2=%.4f\n"
        "dotL0=%.4f\ndotL1=%.4f\ndotL2=%.4f\n"
        "angleDeg=%.2f\n"
        "intensity=%.4f\n"
        "grain=%.4f\n"
        "autoAccent=%d\n"
        "accentRgb=%06X\n"
        "transparencyEnabled=%d\n"
        "transparency=%.4f\n"
        "backdropMode=%d\n"
        "menuBackdropMode=%d\n"
        "hgFrost=%.4f\n"
        "hgRefraction=%.4f\n"
        "hgTint=%.4f\n"
        "hgSaturation=%.4f\n"
        "ugTransparency=%.4f\n"
        "ugFrost=%.4f\n"
        "ugRefraction=%.4f\n"
        "ugTint=%.4f\n"
        "ugSaturation=%.4f\n"
        "hgFreezeUnfocused=%d\n"
        "macosIconsFinder=%d\n"
        "macosIconsDesktop=%d\n"
        "macosFolderTint=%d\n"
        "windowBtnStyle=%d\n"
        "windowBtnOrder=%d,%d,%d\n",
        t.enabled ? 1 : 0,
        std::clamp(t.colorCount, 1, 3),
        t.colors[0] & 0xFFFFFF, t.colors[1] & 0xFFFFFF, t.colors[2] & 0xFFFFFF,
        t.dotX[0], t.dotX[1], t.dotX[2],
        t.dotY[0], t.dotY[1], t.dotY[2],
        t.dotLightness[0], t.dotLightness[1], t.dotLightness[2],
        t.angleDeg, t.intensity, t.grain,
        t.autoAccent ? 1 : 0,
        t.accentRgb & 0xFFFFFF,
        t.transparencyEnabled ? 1 : 0,
        std::clamp(t.transparency, 0.0f, 1.0f),
        std::clamp(t.backdropMode, 0, 3),
        std::clamp(t.menuBackdropMode, -1, 3),
        std::clamp(t.hgFrost, 0.0f, 1.0f),
        std::clamp(t.hgRefraction, 0.0f, 1.0f),
        std::clamp(t.hgTint, 0.0f, 1.0f),
        std::clamp(t.hgSaturation, 0.5f, 1.8f),
        std::clamp(t.ugTransparency, 0.0f, 1.0f),
        std::clamp(t.ugFrost, 0.0f, 1.0f),
        std::clamp(t.ugRefraction, 0.0f, 1.0f),
        std::clamp(t.ugTint, 0.0f, 1.0f),
        std::clamp(t.ugSaturation, 0.5f, 1.8f),
        t.hgFreezeUnfocused ? 1 : 0,
        t.macosIconsFinder ? 1 : 0,
        t.macosIconsDesktop ? 1 : 0,
        t.macosFolderTint ? 1 : 0,
        std::clamp(t.windowBtnStyle, 0, 1),
        btnOrder[0], btnOrder[1], btnOrder[2]);
    if (len <= 0) return {};
    return std::string(buf, static_cast<size_t>(len));
}

void WriteThemeToDisk(const GradientTheme& t) {
    std::wstring path = GetThemeIniPath(true);
    if (path.empty()) return;
    std::wstring tmp = path + L".tmp";
    const std::string text = FormatThemeText(t);
    if (text.empty()) return;

    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    BOOL ok = WriteFile(hFile, text.data(), static_cast<DWORD>(text.size()), &wr, nullptr);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (ok) {
        MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } else {
        DeleteFileW(tmp.c_str());
    }
}

// Static 128x128 monochrome noise tile generated once (deterministic PRNG, zero runtime cost).
const std::vector<uint8_t>& GetStaticGrainPixels() {
    static std::once_flag once;
    static std::vector<uint8_t> pixels;
    std::call_once(once, []() {
        constexpr int kSize = 128;
        pixels.resize(kSize * kSize * 4);
        uint32_t state = 0x9E3779B9u;
        for (int i = 0; i < kSize * kSize; i++) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            uint8_t lum = static_cast<uint8_t>(state & 0xFF);
            uint8_t alpha = 28;  // subtle base alpha modulated by brush opacity
            uint8_t prem = static_cast<uint8_t>((static_cast<uint32_t>(lum) * alpha) / 255u);
            pixels[i * 4 + 0] = prem;
            pixels[i * 4 + 1] = prem;
            pixels[i * 4 + 2] = prem;
            pixels[i * 4 + 3] = alpha;
        }
    });
    return pixels;
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

// Interactive Zen/Arc-style Theme Picker State
struct ThemePickerState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    float dpiScale = 1.0f;
    GradientTheme theme;
    int selectedDot = 0;
    int dragMode = 0;  // 0=none, 1=padDot, 2=sliderLight, 3=sliderIntensity, 4=sliderAngle
    bool trackingMouse = false;
    bool lastAcrylicEnabled = true;
    int hoverId = 0;
    std::function<void(const GradientTheme&)> onLiveChange;

    // Layout rects (DIP)
    D2D1_RECT_F toggleRect{};
    D2D1_RECT_F closeRect{};
    D2D1_RECT_F padRect{};
    D2D1_RECT_F btnAddRect{};
    D2D1_RECT_F btnRemRect{};
    D2D1_RECT_F btnRandRect{};
    D2D1_RECT_F presetRects[6]{};
    D2D1_RECT_F sldLightRect{};
    D2D1_RECT_F sldIntRect{};
    D2D1_RECT_F sldAngleRect{};
    D2D1_RECT_F grainPillRect{};
    D2D1_RECT_F swatchRects[9]{};  // 0 = Auto, 1..8 = fixed colors
    D2D1_RECT_F transpToggleRect{};
    D2D1_RECT_F sldTranspRect{};
    D2D1_RECT_F btnResetRect{};
    D2D1_RECT_F btnDoneRect{};

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IDWriteTextFormat> fmtTitle;
    ComPtr<IDWriteTextFormat> fmtLabel;
    ComPtr<IDWriteTextFormat> fmtSmall;
    ComPtr<IDWriteTextFormat> fmtGlyph;
    ComPtr<ID2D1Bitmap> padSpectrumBmp;
    float cachedPadLight = -1.0f;
    MacGlassSurface surface;

    void ComputeLayout() {
        closeRect = D2D1::RectF(kPickerW - 38.0f, 10.0f, kPickerW - 12.0f, 36.0f);
        toggleRect = D2D1::RectF(kPickerW - 92.0f, 12.0f, kPickerW - 46.0f, 34.0f);
        padRect = D2D1::RectF(20.0f, 52.0f, kPickerW - 20.0f, 214.0f);

        float ay = 222.0f;
        btnAddRect = D2D1::RectF(20.0f, ay, 52.0f, ay + 24.0f);
        btnRemRect = D2D1::RectF(58.0f, ay, 90.0f, ay + 24.0f);
        btnRandRect = D2D1::RectF(kPickerW - 116.0f, ay, kPickerW - 20.0f, ay + 24.0f);

        float py = 272.0f;
        float pw = 45.0f;
        float gap = 5.0f;
        for (int i = 0; i < 6; i++) {
            float x = 20.0f + i * (pw + gap);
            presetRects[i] = D2D1::RectF(x, py, x + pw, py + 28.0f);
        }

        sldLightRect = D2D1::RectF(20.0f, 326.0f, kPickerW - 20.0f, 346.0f);
        sldIntRect = D2D1::RectF(20.0f, 368.0f, kPickerW - 20.0f, 388.0f);
        sldAngleRect = D2D1::RectF(20.0f, 410.0f, kPickerW - 94.0f, 430.0f);
        grainPillRect = D2D1::RectF(kPickerW - 84.0f, 408.0f, kPickerW - 20.0f, 432.0f);

        float sy = 460.0f;
        for (int i = 0; i < 9; i++) {
            float cx = 34.0f + i * 33.5f;
            swatchRects[i] = D2D1::RectF(cx - 12.0f, sy - 12.0f, cx + 12.0f, sy + 12.0f);
        }

        transpToggleRect = D2D1::RectF(kPickerW - 60.0f, 488.0f, kPickerW - 20.0f, 508.0f);
        sldTranspRect = D2D1::RectF(20.0f, 532.0f, kPickerW - 20.0f, 550.0f);

        btnResetRect = D2D1::RectF(20.0f, kPickerH - 46.0f, 128.0f, kPickerH - 16.0f);
        btnDoneRect = D2D1::RectF(kPickerW - 128.0f, kPickerH - 46.0f, kPickerW - 20.0f, kPickerH - 16.0f);
    }

    void EnsureD2D() {
        if (!d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        if (!dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                     reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
        if (dw && !fmtTitle) {
            auto mk = [&](float sz, DWRITE_FONT_WEIGHT w, PCWSTR fam, ComPtr<IDWriteTextFormat>& out) {
                dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, sz, L"", &out);
                if (out) {
                    out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                }
            };
            mk(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, kFontUi, fmtTitle);
            mk(11.5f, DWRITE_FONT_WEIGHT_NORMAL, kFontUi, fmtLabel);
            mk(10.5f, DWRITE_FONT_WEIGHT_NORMAL, kFontUi, fmtSmall);
            mk(12.0f, DWRITE_FONT_WEIGHT_NORMAL, kFontIcon, fmtGlyph);
            if (fmtGlyph) fmtGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    void EnsureSpectrumBitmap(ID2D1RenderTarget* rt) {
        float light = (selectedDot >= 0 && selectedDot < theme.colorCount)
            ? theme.dotLightness[selectedDot] : 0.50f;
        float val = std::clamp(0.32f + light * 0.90f, 0.35f, 1.0f);
        if (padSpectrumBmp && std::fabs(cachedPadLight - val) < 0.01f) return;
        cachedPadLight = val;
        padSpectrumBmp.Reset();

        constexpr int kW = 240;
        constexpr int kH = 140;
        std::vector<uint8_t> buf(kW * kH * 4);
        for (int y = 0; y < kH; y++) {
            float sat = std::clamp(1.0f - (static_cast<float>(y) / (kH - 1)) * 0.88f, 0.12f, 1.0f);
            for (int x = 0; x < kW; x++) {
                float hue = (static_cast<float>(x) / (kW - 1)) * 360.0f;
                uint32_t rgb = RgbFromHsv(hue, sat, val);
                int idx = (y * kW + x) * 4;
                buf[idx + 0] = static_cast<uint8_t>(rgb & 0xFF);
                buf[idx + 1] = static_cast<uint8_t>((rgb >> 8) & 0xFF);
                buf[idx + 2] = static_cast<uint8_t>((rgb >> 16) & 0xFF);
                buf[idx + 3] = 255;
            }
        }
        D2D1_BITMAP_PROPERTIES bp{};
        bp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        bp.dpiX = 96.0f;
        bp.dpiY = 96.0f;
        rt->CreateBitmap(D2D1::SizeU(kW, kH), buf.data(), kW * 4, bp, &padSpectrumBmp);
    }

    void NotifyLive(bool persist) {
        const bool wantAcrylic = theme.transparencyEnabled && theme.transparency > 0.005f;
        if (hwnd && wantAcrylic != lastAcrylicEnabled) {
            lastAcrylicEnabled = wantAcrylic;
            ApplyMacLiquidGlassBackdrop(hwnd, MARGINS{-1, -1, -1, -1}, lastAcrylicEnabled);
        }
        if (onLiveChange) onLiveChange(theme);
        if (persist) SaveAndBroadcastGradientTheme(theme);
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void UpdateDotFromPad(float dx, float dy) {
        if (selectedDot < 0 || selectedDot >= theme.colorCount) return;
        float nx = std::clamp((dx - padRect.left) / (padRect.right - padRect.left), 0.0f, 1.0f);
        float ny = std::clamp((dy - padRect.top) / (padRect.bottom - padRect.top), 0.0f, 1.0f);
        theme.dotX[selectedDot] = nx;
        theme.dotY[selectedDot] = ny;
        float hue = nx * 360.0f;
        float sat = std::clamp(1.0f - ny * 0.88f, 0.12f, 1.0f);
        float val = std::clamp(0.32f + theme.dotLightness[selectedDot] * 0.90f, 0.35f, 1.0f);
        theme.colors[selectedDot] = RgbFromHsv(hue, sat, val);
        theme.enabled = true;
        NotifyLive(false);
    }

    void Paint(HDC targetDc) {
        EnsureD2D();
        if (!d2d || !dw) return;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int pxW = std::max(1, static_cast<int>(rc.right - rc.left));
        int pxH = std::max(1, static_cast<int>(rc.bottom - rc.top));
        float dipW = PxToDip(pxW, dpiScale);
        float dipH = PxToDip(pxH, dpiScale);
        ComputeLayout();

        ID2D1DCRenderTarget* rt = surface.Begin(d2d.Get(), pxW, pxH, dpiScale);
        if (!rt) return;

        ComPtr<ID2D1SolidColorBrush> br;
        rt->CreateSolidColorBrush(D2DColor(0x0E1017, 0.82f), &br);
        if (br) {
            D2D1_RECT_F full = D2D1::RectF(0, 0, dipW, dipH);
            FillThemeGradientBackdrop(rt, full, full, theme, 0.92f);

            const maci18n::UiLang lang = maci18n::GetUiLang();
            const D2D1_COLOR_F accent = GetThemeAccentD2D(theme);

            // Header
            br->SetColor(D2DColor(0xF5F6F8, 0.98f));
            PCWSTR title = maci18n::Pick(lang, L"Theme & Accent", L"Th\u00e8me & Couleurs", L"\u4e3b\u9898\u4e0e\u6e10\u53d8");
            rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), fmtTitle.Get(),
                          D2D1::RectF(20.0f, 8.0f, toggleRect.left - 8.0f, 40.0f), br.Get());

            // Gradient On/Off toggle switch
            {
                D2D1_ROUNDED_RECT sw = D2D1::RoundedRect(toggleRect, 11.0f, 11.0f);
                br->SetColor(theme.enabled ? accent : D2DColor(0xFFFFFF, 0.16f));
                rt->FillRoundedRectangle(sw, br.Get());
                float kx = theme.enabled ? (toggleRect.right - 11.0f) : (toggleRect.left + 11.0f);
                float ky = (toggleRect.top + toggleRect.bottom) * 0.5f;
                br->SetColor(D2DColor(0xFFFFFF, 0.98f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, ky), 8.2f, 8.2f), br.Get());
            }

            // Close button
            {
                if (hoverId == 99) {
                    br->SetColor(D2DColor(0xFF453A, 0.65f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(closeRect, 6.0f, 6.0f), br.Get());
                }
                float cx = (closeRect.left + closeRect.right) * 0.5f;
                float cy = (closeRect.top + closeRect.bottom) * 0.5f;
                br->SetColor(D2DColor(0xFFFFFF, hoverId == 99 ? 1.0f : 0.78f));
                rt->DrawLine(D2D1::Point2F(cx - 4.2f, cy - 4.2f), D2D1::Point2F(cx + 4.2f, cy + 4.2f), br.Get(), 1.5f);
                rt->DrawLine(D2D1::Point2F(cx + 4.2f, cy - 4.2f), D2D1::Point2F(cx - 4.2f, cy + 4.2f), br.Get(), 1.5f);
            }

            // Interactive 2D HSV Pad
            EnsureSpectrumBitmap(rt);
            D2D1_ROUNDED_RECT padRr = D2D1::RoundedRect(padRect, 12.0f, 12.0f);
            if (padSpectrumBmp) {
                ComPtr<ID2D1BitmapBrush> bb;
                if (SUCCEEDED(rt->CreateBitmapBrush(padSpectrumBmp.Get(), &bb)) && bb) {
                    D2D1_SIZE_F bs = padSpectrumBmp->GetSize();
                    float sx = (padRect.right - padRect.left) / bs.width;
                    float sy = (padRect.bottom - padRect.top) / bs.height;
                    bb->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) *
                                     D2D1::Matrix3x2F::Translation(padRect.left, padRect.top));
                    rt->FillRoundedRectangle(padRr, bb.Get());
                }
            }
            br->SetColor(D2DColor(0xFFFFFF, 0.22f));
            rt->DrawRoundedRectangle(padRr, br.Get(), 1.0f);

            // Draggable dots on pad
            for (int i = 0; i < theme.colorCount; i++) {
                float dx = padRect.left + theme.dotX[i] * (padRect.right - padRect.left);
                float dy = padRect.top + theme.dotY[i] * (padRect.bottom - padRect.top);
                bool sel = (i == selectedDot);
                float rad = sel ? 10.5f : 8.0f;
                br->SetColor(D2DColor(0x000000, 0.45f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy + 1.5f), rad + 1.5f, rad + 1.5f), br.Get());
                br->SetColor(D2DColor(theme.colors[i], 1.0f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), rad, rad), br.Get());
                br->SetColor(D2DColor(0xFFFFFF, sel ? 1.0f : 0.78f));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), rad, rad), br.Get(), sel ? 2.6f : 1.6f);
            }

            // Dot action pills (+, -, Random)
            auto drawMiniBtn = [&](const D2D1_RECT_F& r, PCWSTR txt, bool enabled, int id) {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
                br->SetColor(enabled && hoverId == id ? D2DColor(0xFFFFFF, 0.16f) : D2DColor(0xFFFFFF, 0.08f));
                rt->FillRoundedRectangle(rr, br.Get());
                br->SetColor(D2DColor(0xFFFFFF, enabled ? 0.16f : 0.06f));
                rt->DrawRoundedRectangle(rr, br.Get(), 1.0f);
                br->SetColor(D2DColor(0xF5F6F8, enabled ? 0.95f : 0.35f));
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(txt, static_cast<UINT32>(wcslen(txt)), fmtSmall.Get(), r, br.Get());
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            };
            drawMiniBtn(btnAddRect, L"+", theme.colorCount < 3, 1);
            drawMiniBtn(btnRemRect, L"\u2212", theme.colorCount > 1, 2);
            drawMiniBtn(btnRandRect, maci18n::Pick(lang, L"Randomize", L"Al\u00e9atoire", L"\u968f\u673a\u914d\u8272"), true, 3);

            // Presets row
            br->SetColor(D2DColor(0xB4BCCB, 0.90f));
            PCWSTR presLbl = maci18n::Pick(lang, L"Presets", L"Pr\u00e9r\u00e9glages", L"\u9884\u8bbe");
            rt->DrawTextW(presLbl, static_cast<UINT32>(wcslen(presLbl)), fmtSmall.Get(),
                          D2D1::RectF(20.0f, 252.0f, 200.0f, 270.0f), br.Get());
            for (int i = 0; i < 6; i++) {
                const auto& pr = kGradientPresets[i];
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(presetRects[i], 7.0f, 7.0f);
                D2D1_GRADIENT_STOP stops[2] = {
                    {0.0f, D2DColor(pr.colors[0], 1.0f)},
                    {1.0f, D2DColor(pr.colors[pr.colorCount > 1 ? 1 : 0], 1.0f)},
                };
                ComPtr<ID2D1GradientStopCollection> sc;
                if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &sc)) && sc) {
                    ComPtr<ID2D1LinearGradientBrush> lg;
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(
                                D2D1::Point2F(presetRects[i].left, presetRects[i].top),
                                D2D1::Point2F(presetRects[i].right, presetRects[i].bottom)),
                            sc.Get(), &lg)) && lg) {
                        rt->FillRoundedRectangle(rr, lg.Get());
                    }
                }
                bool isOff = (i == 0 && !theme.enabled);
                br->SetColor(isOff ? accent : D2DColor(0xFFFFFF, hoverId == 10 + i ? 0.55f : 0.20f));
                rt->DrawRoundedRectangle(rr, br.Get(), isOff ? 2.0f : 1.0f);
                if (i == 0) {
                    br->SetColor(D2DColor(0xFFFFFF, 0.72f));
                    fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    PCWSTR offLbl = maci18n::Pick(lang, L"Off", L"Off", L"\u5173");
                    rt->DrawTextW(offLbl, static_cast<UINT32>(wcslen(offLbl)), fmtSmall.Get(), presetRects[i], br.Get());
                    fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }

            // Sliders helper
            auto drawSlider = [&](const D2D1_RECT_F& r, PCWSTR lbl, float valNorm, const std::wstring& valStr) {
                br->SetColor(D2DColor(0xC5CCD9, 0.92f));
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), fmtLabel.Get(),
                              D2D1::RectF(r.left, r.top - 18.0f, r.right - 50.0f, r.top), br.Get());
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                br->SetColor(D2DColor(0x9BA4B5, 0.90f));
                rt->DrawTextW(valStr.c_str(), static_cast<UINT32>(valStr.size()), fmtSmall.Get(),
                              D2D1::RectF(r.right - 64.0f, r.top - 18.0f, r.right, r.top), br.Get());
                fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

                float midY = (r.top + r.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(r.left, midY - 2.5f, r.right, midY + 2.5f);
                br->SetColor(D2DColor(0xFFFFFF, 0.14f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(track, 2.5f, 2.5f), br.Get());

                float fillW = std::max(5.0f, (r.right - r.left) * std::clamp(valNorm, 0.0f, 1.0f));
                D2D1_RECT_F fill = D2D1::RectF(r.left, midY - 2.5f, r.left + fillW, midY + 2.5f);
                br->SetColor(accent);
                rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 2.5f, 2.5f), br.Get());

                float kx = r.left + (r.right - r.left) * std::clamp(valNorm, 0.0f, 1.0f);
                br->SetColor(D2DColor(0xFFFFFF, 0.98f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, midY), 6.8f, 6.8f), br.Get());
            };

            float curL = theme.dotLightness[std::clamp(selectedDot, 0, 2)];
            drawSlider(sldLightRect, maci18n::Pick(lang, L"Lightness", L"Luminosit\u00e9", L"\u660e\u5ea6"),
                       (curL - 0.12f) / (0.85f - 0.12f),
                       std::to_wstring(static_cast<int>(curL * 100.0f)) + L"%");
            drawSlider(sldIntRect, maci18n::Pick(lang, L"Intensity", L"Intensit\u00e9", L"\u5f3a\u5ea6"),
                       (theme.intensity - 0.15f) / (0.90f - 0.15f),
                       std::to_wstring(static_cast<int>(theme.intensity * 100.0f)) + L"%");
            drawSlider(sldAngleRect, maci18n::Pick(lang, L"Angle", L"Angle", L"\u89d2\u5ea6"),
                       theme.angleDeg / 360.0f,
                       std::to_wstring(static_cast<int>(theme.angleDeg)) + L"\u00b0");

            // Grain pill
            int grainPct = static_cast<int>(theme.grain * 100.0f + 0.5f);
            std::wstring grainLbl = std::wstring(maci18n::Pick(lang, L"Grain ", L"Grain ", L"\u8d28\u611f ")) +
                                    std::to_wstring(grainPct) + L"%";
            drawMiniBtn(grainPillRect, grainLbl.c_str(), true, 4);

            // Accent Color section
            br->SetColor(D2DColor(0xC5CCD9, 0.92f));
            PCWSTR accLbl = maci18n::Pick(lang, L"Accent Color", L"Couleur d'accentuation", L"\u5f3a\u8c03\u8272");
            rt->DrawTextW(accLbl, static_cast<UINT32>(wcslen(accLbl)), fmtLabel.Get(),
                          D2D1::RectF(20.0f, 434.0f, 260.0f, 449.0f), br.Get());

            for (int i = 0; i < 9; i++) {
                float cx = (swatchRects[i].left + swatchRects[i].right) * 0.5f;
                float cy = (swatchRects[i].top + swatchRects[i].bottom) * 0.5f;
                bool active = (i == 0) ? theme.autoAccent : (!theme.autoAccent && (theme.accentRgb & 0xFFFFFF) == kAccentSwatches[i - 1]);
                D2D1_ELLIPSE ell = D2D1::Ellipse(D2D1::Point2F(cx, cy), 10.5f, 10.5f);
                if (i == 0) {
                    D2D1_GRADIENT_STOP st[2] = {
                        {0.0f, D2DColor(theme.colors[0], 1.0f)},
                        {1.0f, D2DColor(theme.colors[theme.colorCount > 1 ? 1 : 0], 1.0f)},
                    };
                    ComPtr<ID2D1GradientStopCollection> sc;
                    if (SUCCEEDED(rt->CreateGradientStopCollection(st, 2, &sc)) && sc) {
                        ComPtr<ID2D1LinearGradientBrush> lg;
                        if (SUCCEEDED(rt->CreateLinearGradientBrush(
                                D2D1::LinearGradientBrushProperties(
                                    D2D1::Point2F(cx - 10, cy - 10), D2D1::Point2F(cx + 10, cy + 10)),
                                sc.Get(), &lg)) && lg) {
                            rt->FillEllipse(ell, lg.Get());
                        }
                    }
                    br->SetColor(D2DColor(0xFFFFFF, 0.92f));
                    fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    rt->DrawTextW(L"A", 1, fmtSmall.Get(), swatchRects[0], br.Get());
                    fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                } else {
                    br->SetColor(D2DColor(kAccentSwatches[i - 1], 1.0f));
                    rt->FillEllipse(ell, br.Get());
                }
                if (active) {
                    br->SetColor(D2DColor(0xFFFFFF, 0.98f));
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.8f, 12.8f), br.Get(), 2.0f);
                } else if (hoverId == 30 + i) {
                    br->SetColor(D2DColor(0xFFFFFF, 0.55f));
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.0f, 12.0f), br.Get(), 1.2f);
                }
            }

            // Transparency / Acrylic section
            {
                br->SetColor(D2DColor(0xC5CCD9, 0.92f));
                PCWSTR trLbl = maci18n::Pick(lang,
                                             L"Transparency / Acrylic",
                                             L"Transparence / Acrylique",
                                             L"\u900f\u660e\u5ea6 / \u4e9a\u514b\u529b");
                rt->DrawTextW(trLbl, static_cast<UINT32>(wcslen(trLbl)), fmtLabel.Get(),
                              D2D1::RectF(20.0f, 486.0f, transpToggleRect.left - 8.0f, 510.0f), br.Get());

                D2D1_ROUNDED_RECT trPill = D2D1::RoundedRect(transpToggleRect, 10.0f, 10.0f);
                br->SetColor(theme.transparencyEnabled ? accent : D2DColor(0xFFFFFF, 0.16f));
                rt->FillRoundedRectangle(trPill, br.Get());
                float tkx = theme.transparencyEnabled ? (transpToggleRect.right - 10.0f) : (transpToggleRect.left + 10.0f);
                float tky = (transpToggleRect.top + transpToggleRect.bottom) * 0.5f;
                br->SetColor(D2DColor(0xFFFFFF, 0.98f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tkx, tky), 7.5f, 7.5f), br.Get());

                const int trPct = static_cast<int>(std::clamp(theme.transparency, 0.0f, 1.0f) * 100.0f + 0.5f);
                const std::wstring trVal = theme.transparencyEnabled
                    ? (std::to_wstring(trPct) + L"%")
                    : std::wstring(maci18n::Pick(lang, L"Off", L"Off", L"\u5173"));
                drawSlider(sldTranspRect,
                           maci18n::Pick(lang, L"Opacity / Blur", L"Transparence", L"\u900f\u660e\u5ea6"),
                           theme.transparencyEnabled ? theme.transparency : 0.0f,
                           trVal);
            }

            // Footer buttons
            drawMiniBtn(btnResetRect, maci18n::Pick(lang, L"Reset", L"R\u00e9initialiser", L"\u91cd\u7f6e"), true, 5);
            {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(btnDoneRect, 7.0f, 7.0f);
                br->SetColor(accent);
                rt->FillRoundedRectangle(rr, br.Get());
                br->SetColor(D2DColor(0xFFFFFF, 0.98f));
                fmtLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                PCWSTR doneLbl = maci18n::Pick(lang, L"Done", L"Terminer", L"\u5b8c\u6210");
                rt->DrawTextW(doneLbl, static_cast<UINT32>(wcslen(doneLbl)), fmtLabel.Get(), btnDoneRect, br.Get());
                fmtLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }

        surface.EndAndBlit(targetDc);
    }

    int HitId(float x, float y) const {
        if (PtIn(closeRect, x, y)) return 99;
        if (PtIn(toggleRect, x, y)) return 98;
        if (PtIn(transpToggleRect, x, y)) return 97;
        if (PtIn(btnAddRect, x, y)) return 1;
        if (PtIn(btnRemRect, x, y)) return 2;
        if (PtIn(btnRandRect, x, y)) return 3;
        if (PtIn(grainPillRect, x, y)) return 4;
        if (PtIn(btnResetRect, x, y)) return 5;
        if (PtIn(btnDoneRect, x, y)) return 6;
        for (int i = 0; i < 6; i++) if (PtIn(presetRects[i], x, y)) return 10 + i;
        for (int i = 0; i < 9; i++) if (PtIn(swatchRects[i], x, y)) return 30 + i;
        return 0;
    }
};

ThemePickerState* g_picker = nullptr;

LRESULT CALLBACK ThemePickerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ThemePickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<ThemePickerState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        if (st) st->hwnd = hwnd;
        return TRUE;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_NCCALCSIZE:
            return 0;
        case WM_NCACTIVATE:
            // -1: no classic white frame painted over the window when the focus changes.
            return DefWindowProcW(hwnd, msg, wParam, static_cast<LPARAM>(-1));
        case WM_NCPAINT:
            return 0;
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pt);
            float dx = PxToDip(pt.x, st->dpiScale);
            float dy = PxToDip(pt.y, st->dpiScale);
            if (dy < 44.0f && !PtIn(st->closeRect, dx, dy) && !PtIn(st->toggleRect, dx, dy)) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            st->Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float dx = PxToDip(GET_X_LPARAM(lParam), st->dpiScale);
            float dy = PxToDip(GET_Y_LPARAM(lParam), st->dpiScale);
            if (PtIn(st->padRect, dx, dy)) {
                int best = st->selectedDot;
                float bestDist = 1e9f;
                for (int i = 0; i < st->theme.colorCount; i++) {
                    float px = st->padRect.left + st->theme.dotX[i] * (st->padRect.right - st->padRect.left);
                    float py = st->padRect.top + st->theme.dotY[i] * (st->padRect.bottom - st->padRect.top);
                    float d = (dx - px) * (dx - px) + (dy - py) * (dy - py);
                    if (d < bestDist) { bestDist = d; best = i; }
                }
                if (best >= 0 && best < st->theme.colorCount) st->selectedDot = best;
                st->dragMode = 1;
                SetCapture(hwnd);
                st->UpdateDotFromPad(dx, dy);
                return 0;
            }
            if (PtIn(st->sldLightRect, dx, dy)) {
                st->dragMode = 2;
                SetCapture(hwnd);
                float t = std::clamp((dx - st->sldLightRect.left) / (st->sldLightRect.right - st->sldLightRect.left), 0.0f, 1.0f);
                st->theme.dotLightness[st->selectedDot] = 0.12f + t * (0.85f - 0.12f);
                float h = st->theme.dotX[st->selectedDot] * 360.0f;
                float s = std::clamp(1.0f - st->theme.dotY[st->selectedDot] * 0.88f, 0.12f, 1.0f);
                float v = std::clamp(0.32f + st->theme.dotLightness[st->selectedDot] * 0.90f, 0.35f, 1.0f);
                st->theme.colors[st->selectedDot] = RgbFromHsv(h, s, v);
                st->NotifyLive(false);
                return 0;
            }
            if (PtIn(st->sldIntRect, dx, dy)) {
                st->dragMode = 3;
                SetCapture(hwnd);
                float t = std::clamp((dx - st->sldIntRect.left) / (st->sldIntRect.right - st->sldIntRect.left), 0.0f, 1.0f);
                st->theme.intensity = 0.15f + t * (0.90f - 0.15f);
                st->NotifyLive(false);
                return 0;
            }
            if (PtIn(st->sldAngleRect, dx, dy)) {
                st->dragMode = 4;
                SetCapture(hwnd);
                float t = std::clamp((dx - st->sldAngleRect.left) / (st->sldAngleRect.right - st->sldAngleRect.left), 0.0f, 1.0f);
                st->theme.angleDeg = t * 360.0f;
                st->NotifyLive(false);
                return 0;
            }
            if (PtIn(st->sldTranspRect, dx, dy)) {
                st->dragMode = 5;
                SetCapture(hwnd);
                float t = std::clamp((dx - st->sldTranspRect.left) / (st->sldTranspRect.right - st->sldTranspRect.left), 0.0f, 1.0f);
                st->theme.transparencyEnabled = true;
                st->theme.transparency = t;
                st->NotifyLive(false);
                return 0;
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            float dx = PxToDip(GET_X_LPARAM(lParam), st->dpiScale);
            float dy = PxToDip(GET_Y_LPARAM(lParam), st->dpiScale);
            if (st->dragMode == 1) {
                st->UpdateDotFromPad(dx, dy);
                return 0;
            } else if (st->dragMode == 2) {
                float t = std::clamp((dx - st->sldLightRect.left) / (st->sldLightRect.right - st->sldLightRect.left), 0.0f, 1.0f);
                st->theme.dotLightness[st->selectedDot] = 0.12f + t * (0.85f - 0.12f);
                float h = st->theme.dotX[st->selectedDot] * 360.0f;
                float s = std::clamp(1.0f - st->theme.dotY[st->selectedDot] * 0.88f, 0.12f, 1.0f);
                float v = std::clamp(0.32f + st->theme.dotLightness[st->selectedDot] * 0.90f, 0.35f, 1.0f);
                st->theme.colors[st->selectedDot] = RgbFromHsv(h, s, v);
                st->NotifyLive(false);
                return 0;
            } else if (st->dragMode == 3) {
                float t = std::clamp((dx - st->sldIntRect.left) / (st->sldIntRect.right - st->sldIntRect.left), 0.0f, 1.0f);
                st->theme.intensity = 0.15f + t * (0.90f - 0.15f);
                st->NotifyLive(false);
                return 0;
            } else if (st->dragMode == 4) {
                float t = std::clamp((dx - st->sldAngleRect.left) / (st->sldAngleRect.right - st->sldAngleRect.left), 0.0f, 1.0f);
                st->theme.angleDeg = t * 360.0f;
                st->NotifyLive(false);
                return 0;
            } else if (st->dragMode == 5) {
                float t = std::clamp((dx - st->sldTranspRect.left) / (st->sldTranspRect.right - st->sldTranspRect.left), 0.0f, 1.0f);
                st->theme.transparencyEnabled = true;
                st->theme.transparency = t;
                st->NotifyLive(false);
                return 0;
            }
            if (!st->trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                st->trackingMouse = true;
            }
            int hid = st->HitId(dx, dy);
            if (hid != st->hoverId) {
                st->hoverId = hid;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            st->trackingMouse = false;
            if (st->hoverId != 0) { st->hoverId = 0; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        case WM_LBUTTONUP: {
            if (st->dragMode != 0) {
                st->dragMode = 0;
                ReleaseCapture();
                st->NotifyLive(true);
                return 0;
            }
            float dx = PxToDip(GET_X_LPARAM(lParam), st->dpiScale);
            float dy = PxToDip(GET_Y_LPARAM(lParam), st->dpiScale);
            int id = st->HitId(dx, dy);
            if (id == 99 || id == 6) {
                SaveAndBroadcastGradientTheme(st->theme);
                DestroyWindow(hwnd);
            } else if (id == 98) {
                st->theme.enabled = !st->theme.enabled;
                st->NotifyLive(true);
            } else if (id == 97) {
                st->theme.transparencyEnabled = !st->theme.transparencyEnabled;
                st->NotifyLive(true);
            } else if (id == 1 && st->theme.colorCount < 3) {
                int idx = st->theme.colorCount++;
                st->theme.dotX[idx] = std::fmod(st->theme.dotX[0] + 0.33f * idx, 1.0f);
                st->theme.dotY[idx] = 0.28f + 0.25f * (idx % 2);
                st->theme.dotLightness[idx] = 0.45f;
                st->theme.colors[idx] = RgbFromHsv(st->theme.dotX[idx] * 360.0f, 0.72f, 0.72f);
                st->selectedDot = idx;
                st->theme.enabled = true;
                st->NotifyLive(true);
            } else if (id == 2 && st->theme.colorCount > 1) {
                st->theme.colorCount--;
                if (st->selectedDot >= st->theme.colorCount) st->selectedDot = st->theme.colorCount - 1;
                st->NotifyLive(true);
            } else if (id == 3) {
                static uint32_t seed = 0x12345678u;
                seed = seed * 1664525u + 1013904223u + GetTickCount();
                float baseHue = static_cast<float>((seed >> 8) % 360);
                st->theme.enabled = true;
                st->theme.colorCount = 3;
                for (int i = 0; i < 3; i++) {
                    float h = std::fmod(baseHue + i * 48.0f + ((i == 2) ? 140.0f : 0.0f), 360.0f);
                    st->theme.dotX[i] = h / 360.0f;
                    st->theme.dotY[i] = 0.18f + i * 0.20f;
                    st->theme.dotLightness[i] = (i == 0) ? 0.56f : ((i == 1) ? 0.42f : 0.26f);
                    st->theme.colors[i] = RgbFromHsv(h, 0.78f - i * 0.10f, 0.34f + st->theme.dotLightness[i] * 0.85f);
                }
                st->theme.angleDeg = static_cast<float>(90 + (seed % 90));
                st->NotifyLive(true);
            } else if (id == 4) {
                if (st->theme.grain < 0.05f) st->theme.grain = 0.10f;
                else if (st->theme.grain < 0.16f) st->theme.grain = 0.22f;
                else st->theme.grain = 0.0f;
                st->NotifyLive(true);
            } else if (id == 5) {
                GradientTheme def;
                st->theme = def;
                st->selectedDot = 0;
                st->NotifyLive(true);
            } else if (id >= 10 && id < 16) {
                const auto& pr = kGradientPresets[id - 10];
                st->theme.enabled = pr.enabled;
                st->theme.colorCount = pr.colorCount;
                for (int i = 0; i < 3; i++) {
                    st->theme.colors[i] = pr.colors[i];
                    st->theme.dotX[i] = pr.dotX[i];
                    st->theme.dotY[i] = pr.dotY[i];
                    st->theme.dotLightness[i] = pr.dotLightness[i];
                }
                st->theme.angleDeg = pr.angleDeg;
                st->theme.intensity = pr.intensity;
                st->theme.grain = pr.grain;
                st->selectedDot = 0;
                st->NotifyLive(true);
            } else if (id >= 30 && id < 39) {
                if (id == 30) {
                    st->theme.autoAccent = true;
                } else {
                    st->theme.autoAccent = false;
                    st->theme.accentRgb = kAccentSwatches[id - 31];
                }
                st->NotifyLive(true);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                SaveAndBroadcastGradientTheme(st->theme);
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_DESTROY:
            if (g_picker == st) {
                delete g_picker;
                g_picker = nullptr;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

UINT GetGradientThemeChangedMessage() {
    static UINT msg = RegisterWindowMessageW(L"MacIslandDock_GradientThemeChanged");
    return msg;
}

GradientTheme ParseGradientTheme(const std::string& text) { return ParseThemeText(text); }
std::string SerializeGradientTheme(const GradientTheme& theme) { return FormatThemeText(theme); }

GradientTheme LoadGradientTheme() {
    std::lock_guard<std::mutex> lock(g_themeMu);
    g_cachedTheme = ReadThemeFromDisk();
    g_themeLoaded = true;
    return g_cachedTheme;
}

void SaveAndBroadcastGradientTheme(const GradientTheme& theme) {
    {
        std::lock_guard<std::mutex> lock(g_themeMu);
        g_cachedTheme = theme;
        g_themeLoaded = true;
    }
    WriteThemeToDisk(theme);
    PostMessageW(HWND_BROADCAST, GetGradientThemeChangedMessage(), 0, 0);
}

uint32_t GetEffectiveAccentRgb(const GradientTheme& theme) {
    if (theme.enabled && theme.autoAccent) {
        return BoostAccentRgb(theme.colors[0]);
    }
    return (theme.accentRgb & 0xFFFFFF) ? (theme.accentRgb & 0xFFFFFF) : 0x0A84FF;
}

D2D1_COLOR_F GetThemeAccentD2D(const GradientTheme& theme, float alpha) {
    return D2DColor(GetEffectiveAccentRgb(theme), alpha);
}

D2D1_COLOR_F GetThemeSelectionFillD2D(const GradientTheme& theme) {
    return D2DColor(GetEffectiveAccentRgb(theme), 0.26f);
}

static COLORREF ToColorRef(uint32_t rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

ThemeSurfacePalette GetThemeSurfacePalette(const GradientTheme& theme) {
    ThemeSurfacePalette pal;
    if (!theme.enabled) {
        pal.canvas = RGB(20, 21, 26);
        pal.header = RGB(20, 21, 26);
        pal.headerHot = RGB(31, 33, 42);
        pal.headerSep = RGB(29, 31, 39);
        pal.surface = RGB(30, 32, 40);
        pal.chromeBase = RGB(22, 24, 30);
        return pal;
    }
    uint32_t mix = (theme.colorCount >= 2) ? BlendRgb(theme.colors[0], theme.colors[1], 0.45f) : theme.colors[0];
    float tCanvas = std::clamp(theme.intensity * 0.22f, 0.08f, 0.20f);
    float tChrome = std::clamp(theme.intensity * 0.26f, 0.10f, 0.24f);

    uint32_t canvasRgb = BlendRgb(0x131419, mix, tCanvas);
    uint32_t headerRgb = canvasRgb;  // seamless with file rows (Arke style)
    uint32_t headerHotRgb = BlendRgb(canvasRgb, 0xFFFFFF, 0.07f);
    uint32_t headerSepRgb = BlendRgb(canvasRgb, 0xFFFFFF, 0.042f);
    uint32_t surfaceRgb = BlendRgb(canvasRgb, 0xFFFFFF, 0.055f);
    uint32_t chromeRgb = BlendRgb(0x16171F, mix, tChrome);

    pal.canvas = ToColorRef(canvasRgb);
    pal.header = ToColorRef(headerRgb);
    pal.headerHot = ToColorRef(headerHotRgb);
    pal.headerSep = ToColorRef(headerSepRgb);
    pal.surface = ToColorRef(surfaceRgb);
    pal.chromeBase = ToColorRef(chromeRgb);
    return pal;
}

COLORREF GetThemeCanvasColorRef(const GradientTheme& theme) {
    return GetThemeSurfacePalette(theme).canvas;
}

COLORREF GetThemeSelectionBgRef(const GradientTheme& theme) {
    COLORREF c = GetThemeCanvasColorRef(theme);
    uint32_t canvasRgb = (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
    uint32_t rgb = BlendRgb(canvasRgb, GetEffectiveAccentRgb(theme), 0.30f);
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

void FillThemeGradientBackdrop(ID2D1RenderTarget* rt,
                               const D2D1_RECT_F& windowRect,
                               const D2D1_RECT_F& targetRect,
                               const GradientTheme& theme,
                               float surfaceAlphaScale,
                               bool isGlassRegion) {
    if (!rt) return;
    rt->PushAxisAlignedClip(targetRect, D2D1_ANTIALIAS_MODE_ALIASED);

    ComPtr<ID2D1SolidColorBrush> base;
    ThemeSurfacePalette pal = GetThemeSurfacePalette(theme);
    const bool isHg = isGlassRegion && (theme.backdropMode >= 2);
    const bool isTintHg = isGlassRegion && (theme.backdropMode == 3);
    const bool useGlass = isGlassRegion && theme.transparencyEnabled && theme.transparency > 0.005f;
    const float tr = std::clamp(theme.transparency, 0.0f, 1.0f);
    if (isTintHg) {
        // UltraGlass (backdropMode 3): the underlay already mixes the generated theme source
        // with the live desktop according to the transparency slider. Only a neutral scrim
        // scaled by the same slider is added here for text contrast, never a second gradient.
        const float veil = std::clamp(0.40f * theme.UltraScrimScale() / std::max(0.05f, surfaceAlphaScale),
                                      0.0f, 0.60f);
        if (veil > 0.004f && SUCCEEDED(rt->CreateSolidColorBrush(D2DColor(0x0B0D12, veil), &base)) && base) {
            rt->FillRectangle(targetRect, base.Get());
        }
    } else if (isHg) {
        // HyperGlass: only a neutral scrim here. The underlay supplies all color/blur; stacking
        // a second D2D gradient on top makes theme gradients fight the desktop behind the glass
        // (colored patches and legible underlying text on the sidebar/sides).
        const float veil = std::clamp(0.18f / std::max(0.05f, surfaceAlphaScale), 0.0f, 0.28f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(D2DColor(0x0B0D12, veil), &base)) && base) {
            rt->FillRectangle(targetRect, base.Get());
        }
    } else if (useGlass) {
        const float baseAlpha = std::clamp(0.78f * (1.0f - tr) * surfaceAlphaScale, 0.0f, 1.0f);
        if (baseAlpha > 0.004f && SUCCEEDED(rt->CreateSolidColorBrush(D2DColor(0x0B0D12, baseAlpha), &base)) && base) {
            rt->FillRectangle(targetRect, base.Get());
        }
    } else {
        D2D1_COLOR_F baseCol = D2D1::ColorF(GetRValue(pal.chromeBase) / 255.0f,
                                            GetGValue(pal.chromeBase) / 255.0f,
                                            GetBValue(pal.chromeBase) / 255.0f, 1.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(baseCol, &base)) && base) {
            rt->FillRectangle(targetRect, base.Get());
        }
    }

    // HyperGlass / UltraGlass: no D2D gradient/glow overlay — the optical glass underlay
    // is the single source of color, so theme gradients never fight the desktop behind it.
    if (theme.enabled && !isHg && !isTintHg) {
        float winW = std::max(1.0f, windowRect.right - windowRect.left);
        float winH = std::max(1.0f, windowRect.bottom - windowRect.top);
        float cx = windowRect.left + winW * 0.5f;
        float cy = windowRect.top + winH * 0.5f;
        float rad = theme.angleDeg * (kPi / 180.0f);
        float dx = std::cos(rad) * winW * 0.62f;
        float dy = std::sin(rad) * winH * 0.62f;
        float alpha = useGlass
            ? std::clamp(theme.intensity * (0.56f - tr * 0.28f) * surfaceAlphaScale, 0.08f, 0.56f)
            : std::clamp(theme.intensity * 0.56f * surfaceAlphaScale, 0.06f, 0.60f);

        int count = std::clamp(theme.colorCount, 1, 3);
        D2D1_GRADIENT_STOP stops[3]{};
        if (count == 1) {
            stops[0] = {0.0f, D2DColor(theme.colors[0], alpha)};
            stops[1] = {1.0f, D2DColor(0x0B0D12, alpha * 0.25f)};
            count = 2;
        } else if (count == 2) {
            stops[0] = {0.0f, D2DColor(theme.colors[0], alpha)};
            stops[1] = {1.0f, D2DColor(theme.colors[1], alpha)};
        } else {
            stops[0] = {0.0f, D2DColor(theme.colors[0], alpha)};
            stops[1] = {0.52f, D2DColor(theme.colors[1], alpha * 0.88f)};
            stops[2] = {1.0f, D2DColor(theme.colors[2], alpha)};
        }

        ComPtr<ID2D1GradientStopCollection> sc;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, static_cast<UINT32>(count), &sc)) && sc) {
            ComPtr<ID2D1LinearGradientBrush> lg;
            if (SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(cx - dx, cy - dy),
                        D2D1::Point2F(cx + dx, cy + dy)),
                    sc.Get(), &lg)) && lg) {
                rt->FillRectangle(targetRect, lg.Get());
            }
        }

        // Soft atmospheric radial glows for authentic Zen / Arc depth
        int glowCount = std::clamp(theme.colorCount, 1, 3);
        float glowR = std::max(winW, winH) * 0.52f;
        for (int i = 0; i < glowCount; i++) {
            float gx = windowRect.left + theme.dotX[i] * winW;
            float gy = windowRect.top + theme.dotY[i] * winH;
            D2D1_GRADIENT_STOP gs[2] = {
                {0.0f, D2DColor(theme.colors[i], alpha * (useGlass ? 0.36f : 0.42f))},
                {1.0f, D2DColor(theme.colors[i], 0.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> gsc;
            if (SUCCEEDED(rt->CreateGradientStopCollection(gs, 2, &gsc)) && gsc) {
                ComPtr<ID2D1RadialGradientBrush> rg;
                if (SUCCEEDED(rt->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(D2D1::Point2F(gx, gy), D2D1::Point2F(0, 0), glowR, glowR),
                        gsc.Get(), &rg)) && rg) {
                    rt->FillRectangle(targetRect, rg.Get());
                }
            }
        }

        // Optional static monochrome film grain overlay (cached noise tile)
        if (theme.grain > 0.005f) {
            const auto& noise = GetStaticGrainPixels();
            D2D1_BITMAP_PROPERTIES bp{};
            bp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
            bp.dpiX = 96.0f;
            bp.dpiY = 96.0f;
            ComPtr<ID2D1Bitmap> grainBmp;
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(128, 128), noise.data(), 128 * 4, bp, &grainBmp)) && grainBmp) {
                D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
                    D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                ComPtr<ID2D1BitmapBrush> gb;
                if (SUCCEEDED(rt->CreateBitmapBrush(grainBmp.Get(), bbp, &gb)) && gb) {
                    gb->SetOpacity(std::clamp(theme.grain * 2.2f, 0.0f, 0.65f));
                    rt->FillRectangle(targetRect, gb.Get());
                }
            }
        }
    }

    rt->PopAxisAlignedClip();
}

void ShowGradientThemePicker(HWND owner,
                             std::function<void(const GradientTheme&)> onLiveChange) {
    if (g_picker && g_picker->hwnd && IsWindow(g_picker->hwnd)) {
        g_picker->onLiveChange = std::move(onLiveChange);
        SetForegroundWindow(g_picker->hwnd);
        return;
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = ThemePickerWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kThemePickerClass;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    auto* st = new ThemePickerState();
    st->owner = owner;
    st->theme = LoadGradientTheme();
    st->onLiveChange = std::move(onLiveChange);
    st->dpiScale = owner ? GetWindowDpiScale(owner) : 1.0f;
    st->ComputeLayout();

    int pxW = DipToPx(kPickerW, st->dpiScale);
    int pxH = DipToPx(kPickerH, st->dpiScale);
    int x = 200, y = 160;
    if (owner && IsWindow(owner)) {
        RECT orc{};
        GetWindowRect(owner, &orc);
        x = std::max<int>(16, orc.right - pxW - 24);
        y = std::max<int>(16, orc.top + DipToPx(56.0f, st->dpiScale));
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW, kThemePickerClass, L"Theme & Accent",
        WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
        x, y, pxW, pxH,
        owner, nullptr, hInst, st);
    if (!hwnd) {
        delete st;
        return;
    }

    st->lastAcrylicEnabled = st->theme.transparencyEnabled && st->theme.transparency > 0.005f;
    ApplyMacLiquidGlassBackdrop(hwnd, MARGINS{-1, -1, -1, -1}, st->lastAcrylicEnabled);
    COLORREF rim = RGB(84, 92, 110);
    DwmSetWindowAttribute(hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    SetWindowPos(hwnd, HWND_TOP, x, y, pxW, pxH, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    g_picker = st;
}

}  // namespace macui
