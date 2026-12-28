#pragma once

#include <windows.h>
#include <d2d1.h>
#include <cstdint>

namespace hyperglass {

enum class GlassCare {
    Front,   // Active focused window: updates up to 60 Hz when dirty
    Behind,  // Unfocused window: throttled to 15 FPS (or Frozen if freezeUnfocused)
    Frozen,  // Keeps last rendered frame, 0% CPU/GPU
    Hidden,  // Releases DXGI duplication + Trim(), 0% CPU/GPU/VRAM
};

struct HyperGlassParams {
    float frost = 0.65f;           // 0.0 .. 1.0 (blur pyramid depth)
    float refraction = 0.45f;      // 0.0 .. 1.0 (SDF rounded-rect edge distortion)
    float tint = 0.35f;            // 0.0 .. 1.0 (dark/accent tint mix)
    float saturation = 1.18f;      // 0.5 .. 1.8 (color saturation boost)
    uint32_t tintRgb = 0x10131A;   // base tint RGB
    float cornerRadiusPx = 12.0f;  // outer rounded-rect corner radius in px
    bool freezeUnfocused = true;
    bool hasLens = false;          // optional inner elevated sliding glass card (e.g. Alt+Tab)
    D2D1_RECT_F lensRectPx{};
    float lensRadiusPx = 10.0f;
};

// Shared optical glass underlay engine using an isolated D3D11 + DirectComposition
// device, 13-tap Jimenez mip-pyramid blur, DXBC disk cache, and DXGI Desktop Duplication.
// Zero CPU/GPU/VRAM allocated until Attach() is actually called.
class HyperGlassHost {
public:
    HyperGlassHost();
    ~HyperGlassHost();

    HyperGlassHost(const HyperGlassHost&) = delete;
    HyperGlassHost& operator=(const HyperGlassHost&) = delete;

    // Creates/attaches an optical glass backdrop surface tracking targetWnd.
    // Returns false cleanly if D3D11/DXGI/d3dcompiler_47 is unavailable.
    bool Attach(HWND targetWnd);
    void Detach();
    bool IsAttached() const { return m_attached; }

    void SetParams(const HyperGlassParams& params);
    void SetCare(GlassCare care);
    void UpdateBounds();  // Call on WM_MOVE / WM_SIZE / WM_DPICHANGED
    void RenderNow();     // Immediate refresh (e.g. during Alt+Tab sliding lens animation)

private:
    struct Impl;
    Impl* m_impl = nullptr;
    bool m_attached = false;
};

}  // namespace hyperglass
