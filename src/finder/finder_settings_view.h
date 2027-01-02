#pragma once

#include "finder_prefs.h"
#include "../hyper_glass.h"
#include "../mac_autoscroll.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"
#include "../updater/updater_core.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>

namespace finder {

struct FinderSettingsCallbacks {
    std::function<void(const macui::GradientTheme&)> onThemeLiveChange;
    std::function<void()> onCloseRequested;
    std::function<void(bool)> onToggleHidden;
    std::function<void(bool)> onToggleDefaultFm;
    std::function<void(int)> onChangeViewMode;  // 0=Details, 1=Grid, 2=Photos
    std::function<void(const FinderPrefs&)> onPrefsChanged;
};

class FinderSettingsView {
public:
    FinderSettingsView() = default;
    ~FinderSettingsView();

    FinderSettingsView(const FinderSettingsView&) = delete;
    FinderSettingsView& operator=(const FinderSettingsView&) = delete;

    bool Create(HWND parent, const FinderSettingsCallbacks& cb);
    HWND Hwnd() const { return m_hwnd; }
    void SetBounds(int x, int y, int w, int h);
    void SetVisible(bool visible);
    void SetTheme(const macui::GradientTheme& theme);
    void SetDpiScale(float dpiScale);
    void SyncFinderState(bool showHidden, bool isDefaultFm, int currentViewMode);
    void SyncPrefs(const FinderPrefs& prefs);
    void RefreshSystemTransparencyStatus();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureD2D();
    void DiscardD2D();
    void EnsureSpectrumBitmap(ID2D1RenderTarget* rt);
    void ComputeLayout(float viewW);
    void UpdateDotFromPad(float dx, float dy);
    void NotifyTheme(bool persist);
    void Paint(HDC targetDc = nullptr);
    int HitId(float x, float y) const;

    HWND m_hwnd = nullptr;
    HWND m_parent = nullptr;
    FinderSettingsCallbacks m_cb;
    macui::GradientTheme m_theme;
    float m_dpiScale = 1.0f;

    bool m_showHidden = false;
    bool m_isDefaultFm = false;
    int m_viewMode = 0;
    FinderPrefs m_prefs;
    macupdater::UpdaterSettings m_updSettings{};
    macui::SystemTransparencyStatus m_sysTransp{};

    float m_scrollY = 0.0f;
    float m_contentH = 660.0f;
    macui::AutoScrollState m_autoScroll;
    macui::HighResFramePacer m_scrollPacer;
    bool m_scrollTimerRunning = false;
    LARGE_INTEGER m_lastScrollQpc{};
    LARGE_INTEGER m_qpcFreq{};
    void StartScrollTimer();
    void StopScrollTimer();
    int m_selectedDot = 0;
    int m_selectedBtnSlot = -1;
    int m_previewHoverAct = -1;
    int m_dragMode = 0;  // 0=none, 1=padDot, 2=light, 3=intensity, 4=angle, 5=acrylicTransp, 6=frost, 7=refract, 8=tint, 9=sat, 10=ugTransp
    int m_hoverId = 0;
    bool m_trackingMouse = false;

    // Layout rects (virtual DIP before scroll)
    D2D1_RECT_F m_backBtnRect{};
    D2D1_RECT_F m_cardGradRect{};
    D2D1_RECT_F m_gradToggleRect{};
    D2D1_RECT_F m_padRect{};
    D2D1_RECT_F m_btnAddRect{};
    D2D1_RECT_F m_btnRemRect{};
    D2D1_RECT_F m_btnRandRect{};
    D2D1_RECT_F m_presetRects[6]{};
    D2D1_RECT_F m_sldLightRect{};
    D2D1_RECT_F m_sldIntRect{};
    D2D1_RECT_F m_sldAngleRect{};
    D2D1_RECT_F m_grainPillRect{};
    D2D1_RECT_F m_btnResetRect{};
    D2D1_RECT_F m_cardAccentRect{};
    D2D1_RECT_F m_swatchRects[9]{};
    D2D1_RECT_F m_cardTranspRect{};
    D2D1_RECT_F m_transpToggleRect{};
    D2D1_RECT_F m_backdropSegRects[4]{};
    D2D1_RECT_F m_sldTranspRect{};
    D2D1_RECT_F m_sldUgTranspRect{};
    D2D1_RECT_F m_sldHgFrostRect{};
    D2D1_RECT_F m_sldHgRefractRect{};
    D2D1_RECT_F m_sldHgTintRect{};
    D2D1_RECT_F m_sldHgSatRect{};
    D2D1_RECT_F m_hgFreezeToggleRect{};
    D2D1_RECT_F m_sysTranspBannerRect{};
    D2D1_RECT_F m_sysTranspBtnRect{};
    D2D1_RECT_F m_cardIconPackRect{};
    D2D1_RECT_F m_iconFinderToggleRect{};
    D2D1_RECT_F m_iconDesktopToggleRect{};
    D2D1_RECT_F m_iconTintToggleRect{};
    D2D1_RECT_F m_btnOpenIconsDirRect{};
    D2D1_RECT_F m_cardWinBtnRect{};
    D2D1_RECT_F m_winBtnPreviewRect{};
    D2D1_RECT_F m_winBtnStyleSegRects[2]{};
    D2D1_RECT_F m_winBtnOrderPresetRects[2]{};
    D2D1_RECT_F m_winBtnSlotRects[3]{};
    D2D1_RECT_F m_winBtnSwapRects[2]{};
    D2D1_RECT_F m_cardGenRect{};
    D2D1_RECT_F m_defaultFmToggleRect{};
    D2D1_RECT_F m_hiddenToggleRect{};
    D2D1_RECT_F m_shelfToggleRect{};
    D2D1_RECT_F m_workspacesToggleRect{};
    D2D1_RECT_F m_cloudBadgesToggleRect{};
    D2D1_RECT_F m_quickFavToggleRect{};
    D2D1_RECT_F m_recentFilesToggleRect{};
    D2D1_RECT_F m_viewSegRects[3]{};
    D2D1_RECT_F m_cardCtxMenuRect{};
    D2D1_RECT_F m_ctxBackdropSegRects[5]{};
    D2D1_RECT_F m_ctxXiaomiToggleRect{};
    D2D1_RECT_F m_cardUpdateRect{};
    D2D1_RECT_F m_btnCheckUpdateRect{};
    D2D1_RECT_F m_updSrcSegRects[3]{};
    D2D1_RECT_F m_updAutoToggleRect{};

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    uint64_t m_lastRtGen = 0;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontPageTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontCardTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontLabel;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_spectrumBmp;
    float m_cachedPadLight = -1.0f;
    macui::MacGlassSurface m_surface;
};

}  // namespace finder
