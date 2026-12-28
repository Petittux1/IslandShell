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

struct PreviewWingCallbacks {
    std::function<void()> onRequestQuickLook;
    std::function<void(const std::wstring& fullPath)> onOpenFile;
    std::function<void()> onDismissed;
};

class FinderPreviewWing {
public:
    FinderPreviewWing() = default;
    ~FinderPreviewWing();

    FinderPreviewWing(const FinderPreviewWing&) = delete;
    FinderPreviewWing& operator=(const FinderPreviewWing&) = delete;

    bool Create(HWND owner, const PreviewWingCallbacks& callbacks);

    void ShowForItem(const FinderItem& item, bool forceReload = false);
    void RequestHideDebounced(UINT delayMs = 85);
    void CloseAnimated();
    void HideImmediate();
    void SyncToOwner();

    void SetTheme(const macui::GradientTheme& theme);
    void SetOwnerActive(bool active);
    void SetDpiScale(float dpiScale);
    void RefreshVisuals();

    bool IsOpenOrOpening() const;
    HWND Hwnd() const { return m_hwnd; }

private:
    enum class AnimState {
        Hidden,
        Opening,
        Open,
        Closing,
    };

    enum class HitZone {
        None,
        CloseBtn,
        HeroImage,
        QuickLookBtn,
        OpenBtn,
    };

    struct LoadPayload {
        uint64_t gen = 0;
        std::wstring fullPath;
        std::vector<uint8_t> bgraPixels;
        int pxW = 0;
        int pxH = 0;
        int origW = 0;
        int origH = 0;
        int pageCount = 0;
        ULONGLONG durationTicks = 0;
    };

    struct SharedLoaderState {
        std::atomic<uint64_t> gen{0};
        std::mutex mu;
        LoadPayload pending;
    };

    struct Placement {
        RECT fullRect{};
        RECT animRect{};
        bool isExterior = true;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool EnsureCreated();
    void EnsureD2D();
    void DiscardD2D();
    void ApplyBackdrop(bool forceRefresh = false);
    void SyncHyperGlass(bool forceParams = false);
    void BounceHgSurfaceIfNeeded();
    Placement ComputePlacement(float progress) const;
    void PositionWindowForProgress(float progress);
    void StartLoadForCurrentItem();
    void ApplyLoadedPayload();
    void EnsureAnimTimer();
    void StopAnimTimerIfIdle();
    void OnAnimTick();
    void Paint(HDC targetDc = nullptr);
    HitZone HitTest(float dipX, float dipY) const;
    void ComputeLayout(float wingW, float wingH);

    HWND m_owner = nullptr;
    HWND m_hwnd = nullptr;
    PreviewWingCallbacks m_callbacks;

    macui::GradientTheme m_theme;
    bool m_lastAcrylicEnabled = true;
    int m_lastBackdropMode = -1;
    bool m_ownerActive = true;
    bool m_needHgSurfaceBounce = false;
    hyperglass::HyperGlassHost m_hyperGlass;
    float m_dpiScale = 1.0f;

    AnimState m_animState = AnimState::Hidden;
    float m_openProgress = 0.0f;
    float m_animStartProg = 0.0f;
    ULONGLONG m_animStartTick = 0;
    DWORD m_animDurationMs = 190;
    bool m_lastIsExterior = true;
    bool m_animTimerRunning = false;

    bool m_crossfading = false;
    float m_crossfadeProgress = 1.0f;
    ULONGLONG m_crossfadeStartTick = 0;
    DWORD m_crossfadeDurationMs = 140;
    ULONGLONG m_loadStartTick = 0;

    FinderItem m_item{};
    std::wstring m_currentPath;
    std::wstring m_extBadge;
    uint8_t m_tagId = 0;
    bool m_isVideo = false;
    bool m_isPdf = false;
    bool m_loading = false;

    std::vector<uint8_t> m_pixels;
    int m_pxW = 0;
    int m_pxH = 0;
    int m_origW = 0;
    int m_origH = 0;
    int m_pageCount = 0;
    ULONGLONG m_durationTicks = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_bitmap;

    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_prevBitmap;
    int m_prevPxW = 0;
    int m_prevPxH = 0;

    HitZone m_hoverZone = HitZone::None;
    bool m_trackingMouse = false;

    D2D1_RECT_F m_closeBtnRect{};
    D2D1_RECT_F m_heroRect{};
    D2D1_RECT_F m_qlBtnRect{};
    D2D1_RECT_F m_openBtnRect{};

    std::shared_ptr<SharedLoaderState> m_loaderState = std::make_shared<SharedLoaderState>();

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    macui::MacGlassSurface m_glassSurface;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBadge;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontMetaKey;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontMetaVal;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBtn;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontBtnSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph12;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph16;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> m_titleEllipsis;
};

}  // namespace finder
