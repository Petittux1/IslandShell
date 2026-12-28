#pragma once

#include "finder_shell.h"
#include "../hyper_glass.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace finder {

class QuickLookWindow {
public:
    QuickLookWindow() = default;
    ~QuickLookWindow();

    QuickLookWindow(const QuickLookWindow&) = delete;
    QuickLookWindow& operator=(const QuickLookWindow&) = delete;

    // Toggles Quick Look for item: if already visible on the same item, hides it;
    // otherwise shows/updates it centered over owner.
    bool ShowOrToggle(HWND owner,
                      const FinderItem& item,
                      std::function<void(int delta)> onStepItem,
                      std::function<void(const std::wstring& path)> onOpenItem);

    void UpdateItem(const FinderItem& item);
    void SetTheme(const macui::GradientTheme& theme);
    void Hide();
    bool IsVisible() const;
    HWND Hwnd() const { return m_hwnd; }

private:
    enum class ContentKind {
        Loading,
        Image,
        Text,
        ShellThumb,
        Empty,
    };

    struct LoadedPayload {
        uint64_t gen = 0;
        std::wstring path;
        ContentKind kind = ContentKind::Empty;
        std::wstring subtitle;
        std::wstring textContent;
        std::wstring metaLine1;
        std::wstring metaLine2;
        std::vector<uint8_t> bgraPixels;
        int pxW = 0;
        int pxH = 0;
        int origW = 0;
        int origH = 0;
        int pdfPageCount = 0;
        uint32_t pdfPageIndex = 0;
        bool isPdf = false;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                 UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    bool EnsureCreated(HWND owner);
    void PositionOverOwner(HWND owner);
    void LayoutChildren();
    void RebuildMonoFont();
    void EnsureD2D();
    void DiscardD2D();
    void ApplyBackdrop(bool forceRefresh = false);
    void SyncHyperGlass(bool forceParams = false);
    void BounceHgSurfaceIfNeeded();
    void Paint(HDC targetDc = nullptr);
    void StartLoadForItem(const FinderItem& item, uint32_t pdfPage = 0);
    void StepPdfPage(int delta);
    void ApplyLoadedPayload();
    void HandleKey(WPARAM vk);

    HWND m_hwnd = nullptr;
    HWND m_owner = nullptr;
    HWND m_textEdit = nullptr;
    HFONT m_monoFont = nullptr;
    HBRUSH m_textBgBrush = nullptr;

    float m_dpiScale = 1.0f;
    macui::GradientTheme m_theme;
    int m_lastBackdropMode = -1;
    bool m_lastAcrylicEnabled = false;
    bool m_active = true;
    bool m_needHgSurfaceBounce = false;
    hyperglass::HyperGlassHost m_hyperGlass;
    std::wstring m_currentPath;
    FinderItem m_currentItem;
    std::wstring m_title;
    std::wstring m_subtitle;
    std::wstring m_metaLine1;
    std::wstring m_metaLine2;
    uint8_t m_tagId = 0;
    bool m_isPdf = false;
    uint32_t m_pdfPageIndex = 0;
    int m_pdfPageCount = 0;
    ContentKind m_kind = ContentKind::Loading;

    std::vector<uint8_t> m_pixels;
    int m_pxW = 0;
    int m_pxH = 0;
    int m_origW = 0;
    int m_origH = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_bitmap;

    D2D1_RECT_F m_openBtnRect{};
    D2D1_RECT_F m_closeBtnRect{};
    D2D1_RECT_F m_prevPageRect{};
    D2D1_RECT_F m_nextPageRect{};
    D2D1_RECT_F m_pageLabelRect{};
    int m_hoverBtn = 0;  // 0 none, 1 open, 2 close, 3 prevPage, 4 nextPage
    bool m_trackingMouse = false;

    std::function<void(int delta)> m_onStepItem;
    std::function<void(const std::wstring& path)> m_onOpenItem;

    // Shared with the detached loader threads, which can outlive this window.
    struct LoadShared {
        std::atomic<uint64_t> gen{0};
        std::mutex mu;
        LoadedPayload pending;
    };
    std::shared_ptr<LoadShared> m_load = std::make_shared<LoadShared>();

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontSub;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBtn;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontMeta;
    macui::MacGlassSurface m_surface;
};

}  // namespace finder
