#pragma once

#include <windows.h>
#include <d2d1.h>
#include <algorithm>
#include <cstdint>

#include "mac_gradient_theme.h"

namespace hyperglass {

enum class GlassCare {
    Front,   // Active focused window: updates up to 60 Hz when dirty
    Behind,  // Unfocused window: throttled to 15 FPS (or Frozen if freezeUnfocused)
    Frozen,  // Keeps last rendered frame, 0% CPU/GPU
    Hidden,  // Releases DXGI duplication + mirror + Trim(), 0% CPU/GPU/VRAM
};

struct HyperGlassParams {
    float frost = 0.65f;           // 0.0 .. 1.0 (blur mix & pyramid depth)
    int extraMips = 0;             // extra blur pyramid levels on top of the frost-derived depth
    // true = glass is allowed to re-enter its own capture (feedback convergence -> opaque).
    // Both HyperGlass and UltraGlass keep this false so live desktop transparency stays available.
    bool selfCapture = false;
    // 0 = live desktop glass (HyperGlass), 0..1 = generated theme source mixed over the live
    // desktop before the frost pyramid (UltraGlass: 0 = transparent, 1 = opaque theme glass).
    float sourceBlend = 0.0f;
    float refraction = 0.45f;      // 0.0 .. 1.0 (SDF rounded-rect edge distortion)
    float tint = 0.35f;            // 0.0 .. 1.0 (dark/accent tint mix)
    float saturation = 1.18f;      // 0.5 .. 1.8 (color saturation boost)
    uint32_t tintRgb = 0x10131A;   // base tint RGB
    float cornerRadiusPx = 8.0f;   // outer rounded-rect corner radius in px (matches Win11 DWMWCP_ROUND 8 DIP)
    bool freezeUnfocused = true;
    bool tintOnly = false;         // legacy compatibility flag (unused when sourceBlend drives UltraGlass)
    // UltraGlass source description: the glass pipeline (frost/refraction/tint/saturation) runs over
    // the generated theme backdrop mixed over the live desktop according to sourceBlend.
    uint32_t gradColors[3] = {0x2A2A33, 0x2A2A33, 0x2A2A33}; // theme gradient stop colors (RGB)
    int gradColorCount = 3;        // 1..3 gradient stops used
    float gradIntensity = 0.45f;   // theme intensity 0..1
    float gradAngleDeg = 135.0f;   // theme gradient angle in degrees
    float sourceSidebarDip = 0.0f; // sidebar width in DIP highlighted in the generated source (0 = none)
    bool hasLens = false;          // optional inner elevated sliding glass card (e.g. Alt+Tab)
    D2D1_RECT_F lensRectPx{};
    float lensRadiusPx = 10.0f;
    bool useClipRect = false;      // clip glass SDF to clipRectPx instead of full target bounds (e.g. Dock pill)
    D2D1_RECT_F clipRectPx{};      // in target-local physical pixels
};

// Shared optical glass underlay engine using a monitor-matched D3D11 + DirectComposition
// device on a dedicated background worker thread, 13-tap Jimenez mip-pyramid blur,
// DXBC disk cache, persistent monitor mirror texture, and DXGI Desktop Duplication.
// Zero CPU/GPU/VRAM allocated until Attach() is actually called.
class HyperGlassHost {
public:
    HyperGlassHost();
    ~HyperGlassHost();

    HyperGlassHost(const HyperGlassHost&) = delete;
    HyperGlassHost& operator=(const HyperGlassHost&) = delete;

    // inlineBehindTopmostDcomp=true: attach IDCompositionTarget(targetWnd, FALSE) directly
    // behind targetWnd's own topmost=TRUE DComp surface (use for StandaloneDock).
    // If that fails on Windows 11, falls back cleanly to a paired underlay HWND.
    // inlineBehindTopmostDcomp=false: use a paired WS_EX_NOREDIRECTIONBITMAP underlay HWND
    // behind targetWnd (use for GDI/MacGlassSurface windows: Finder, Monitor, Terminal, AltTab).
    bool Attach(HWND targetWnd, bool inlineBehindTopmostDcomp = false);
    void Detach();
    bool IsAttached() const { return m_attached; }
    bool IsReady() const;
    static UINT ReadyMessage();

    void SetParams(const HyperGlassParams& params);
    void SetCare(GlassCare care);
    void UpdateBounds();  // Call on UI thread from WM_WINDOWPOSCHANGED / WM_SIZE / WM_ACTIVATE
    void RenderNow();     // Wakes worker for immediate refresh
    void Prewarm();       // Leaves Hidden and starts capturing before the target is shown
    // Open animation of a glass window (phases from macui::HandleGlassExposeMessage):
    // 0 = let captures see the underlay/target, 1 = sync underlay to the uncloaked target,
    // 3 = restore capture exclusion + hide the underlay again (target cloaked).
    void ExposeForCapture(int phase);
    void RevealNow();        // Underlay up immediately after the window uncloaks (ignores DWM cloak lag)

private:
    struct Impl;
    Impl* m_impl = nullptr;
    bool m_attached = false;
};

// UltraGlass (backdropMode 3) look over the live desktop: uses its own independent ug* fields
// from GradientTheme so adjusting UltraGlass never modifies Acrylic or HyperGlass.
inline void ApplyUltraGlassTuning(HyperGlassParams& hp,
                                  const macui::GradientTheme& theme,
                                  float sidebarDip = 0.0f) {
    hp.frost = std::clamp(theme.ugFrost, 0.0f, 1.0f);
    hp.refraction = std::clamp(theme.ugRefraction, 0.0f, 1.0f);
    hp.tint = std::clamp(theme.ugTint * 0.70f + 0.30f, 0.0f, 1.0f);
    hp.saturation = std::clamp(theme.ugSaturation * 1.12f, 0.5f, 1.8f);
    hp.extraMips = 1;  // one pyramid level deeper than HyperGlass: a denser, milkier frost
    hp.selfCapture = false; // no opaque feedback loop: transparency is set by hp.sourceBlend
    // Generated theme source mixed over the live desktop: 0 = fully transparent,
    // 1 = opaque theme gradient glass. Controlled by the independent ugTransparency slider.
    hp.sourceBlend = std::clamp(1.0f - theme.ugTransparency, 0.0f, 1.0f);
    for (int i = 0; i < 3; ++i) hp.gradColors[i] = theme.colors[i];
    hp.gradColorCount = std::clamp(theme.colorCount, 1, 3);
    hp.gradIntensity = theme.intensity;
    hp.gradAngleDeg = theme.angleDeg;
    hp.sourceSidebarDip = std::max(0.0f, sidebarDip);
}

}  // namespace hyperglass
