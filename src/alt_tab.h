#pragma once

#include <windows.h>
#include <dwmapi.h>

#include "hyper_glass.h"
#include "mac_gradient_theme.h"
#include "mac_ui_theme.h"

#include <atomic>
#include <string>
#include <vector>

class AltTabSwitcher {
   public:
    AltTabSwitcher() = default;
    ~AltTabSwitcher();

    bool Init(std::atomic<bool>* switchingFlag);
    void Shutdown();

    void Step(bool backwards);
    void Commit(bool cancel);
    void CloseSelected();
    bool IsOpen() const { return m_open; }

   private:
    struct Entry {
        HWND hwnd = nullptr;
        std::wstring title;
        HICON icon = nullptr;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> iconBmp;  // made once per surface render target
        uint64_t iconBmpGen = 0;
        bool iconic = false;
        HTHUMBNAIL thumb = nullptr;
        RECT cardRc{};
    };

    void CollectWindows();
    void ClearEntries();
    void UnregisterThumbs();
    void LayoutAndRegister();
    void Paint(HDC hdc, const RECT& dirty);
    void SelectCard(size_t idx);
    void StartSlide();
    void InvalidateCard(size_t idx);
    void InvalidateSelGlass();
    int HitTestCard(int x, int y) const;
    RECT CloseButtonRect(const RECT& cardRc) const;
    void CloseCardAt(size_t idx);
    int Sc(int dip) const;

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    macui::MacGlassSurface m_surface;
    hyperglass::HyperGlassHost m_hyperGlass;
    macui::HighResFramePacer m_slidePacer;
    macui::GradientTheme m_cachedHgTheme{};
    bool UsesGlassHost() const { return m_backdropMode >= 1; }
    hyperglass::HyperGlassParams BuildGlassParams(bool includeLens) const;

    bool m_slidingActive = false;
    int m_backdropMode = 0;  // 0 = Acrylic, 1 = HyperGlass, 2 = UltraGlass
    bool m_useSlidingGlass = true;
    D2D1_RECT_F m_selGlassRect{};
    bool m_hasSelGlassRect = false;
    LARGE_INTEGER m_lastSlideQpc{};
    LARGE_INTEGER m_qpcFreq{};
    std::atomic<bool>* m_switchingFlag = nullptr;
    bool m_open = false;
    bool m_inLayout = false;
    bool m_hoverArmed = false;
    POINT m_openCursor{};
    HMONITOR m_layoutMon = nullptr;
    RECT m_layoutMonRect{};
    UINT m_layoutDpi = 96;
    float m_dpiScale = 1.0f;
    int m_winW = 0;
    int m_winH = 0;
    size_t m_sel = 0;
    std::vector<Entry> m_entries;
};
