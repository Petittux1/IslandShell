#pragma once

#include "finder_shell.h"
#include "../mac_autoscroll.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace finder {

struct PhotosViewCallbacks {
    std::function<void()> onSelectionChanged;
    std::function<void(const FinderItem&)> onOpenItem;
    std::function<void(POINT screenPt, bool onItem)> onContextMenu;
    std::function<void()> onFocusAcquired;
    std::function<void()> onRequestQuickLook;
    std::function<void()> onBeginDrag;
};

class PhotosViewControl {
public:
    PhotosViewControl() = default;
    ~PhotosViewControl();

    PhotosViewControl(const PhotosViewControl&) = delete;
    PhotosViewControl& operator=(const PhotosViewControl&) = delete;

    bool Create(HWND parent, const PhotosViewCallbacks& cb);
    HWND Hwnd() const { return m_hwnd; }
    void SetBounds(int x, int y, int w, int h);
    void SetVisible(bool visible);
    void SetTheme(const macui::GradientTheme& theme);
    void SetDpiScale(float dpiScale);

    void SetItems(const std::vector<FinderItem>& allItems,
                  const std::vector<int>& visibleIndices,
                  bool resetScroll = true);

    void AdjustColumns(int wheelDelta);
    int ColumnCount() const { return m_cols; }

    std::vector<FinderItem> GetSelectedItems() const;
    std::vector<std::wstring> GetSelectedPaths() const;
    void SelectAll();
    bool StepSelection(int delta, FinderItem& outItem);
    void Invalidate();

private:
    struct FolderPill {
        FinderItem item;
        D2D1_RECT_F rect{};
    };

    struct PhotoTile {
        FinderItem item;
        float aspect = 1.333f;  // width / height
        int origW = 0;
        int origH = 0;
        bool isVideo = false;
        uint32_t yearMonth = 0;
        D2D1_RECT_F rect{};  // in virtual scrolled coordinates (DIP)
    };

    struct MonthGroup {
        uint32_t yearMonth = 0;
        std::wstring label;
        float headerY = 0.0f;
        std::vector<int> tileIndices;
    };

    struct AspectUpdate {
        uint64_t gen = 0;
        std::wstring path;
        int origW = 0;
        int origH = 0;
    };

    struct ThumbResult {
        uint64_t gen = 0;
        std::wstring path;
        std::vector<uint8_t> bgra;
        int pxW = 0;
        int pxH = 0;
        int targetEdge = 0;
        uint64_t sizeBytes = 0;
        uint64_t mtime = 0;
        bool atFullRes = false;
        bool isFallbackIcon = false;
    };

    struct CachedThumb {
        std::vector<uint8_t> bgra;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
        int pxW = 0;
        int pxH = 0;
        int targetEdge = 0;
        uint64_t sizeBytes = 0;
        uint64_t mtime = 0;
        bool atFullRes = false;
        bool isFallbackIcon = false;
        std::list<std::wstring>::iterator lruIt;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureD2D();
    void DiscardD2D();
    void RebuildLayout(float viewW);
    void Paint(HDC targetDc = nullptr);
    void QueueAspectProbe();
    void QueueViewportThumbs(float viewW, float viewH);
    void ApplyAspectUpdates();
    void ApplyThumbUpdates();
    void EvictLruIfNeeded();
    void StartScrollTimer();
    void StopScrollTimer();
    int HitTestTile(float dipX, float dipY) const;
    int HitTestFolder(float dipX, float dipY) const;
    std::wstring ActiveDateLabelAtScroll(float scrollY) const;

    HWND m_hwnd = nullptr;
    HWND m_parent = nullptr;
    PhotosViewCallbacks m_cb;
    macui::GradientTheme m_theme;
    float m_dpiScale = 1.0f;
    int m_cols = 4;

    std::vector<FolderPill> m_folders;
    std::vector<PhotoTile> m_tiles;
    std::vector<MonthGroup> m_groups;
    float m_contentH = 0.0f;
    float m_scrollY = 0.0f;
    float m_targetScrollY = 0.0f;
    macui::AutoScrollState m_autoScroll;
    float m_lastLayoutW = 0.0f;
    bool m_scrollingActive = false;
    bool m_scrollTimerRunning = false;
    macui::HighResFramePacer m_scrollPacer;
    LARGE_INTEGER m_lastScrollQpc{};
    LARGE_INTEGER m_qpcFreq{};
    bool m_draggingScrollbar = false;
    float m_scrollDragOffset = 0.0f;
    bool m_dragCandidate = false;
    bool m_dragCollapseOnUp = false;
    int m_dragTileIdx = -1;
    POINT m_dragDownPx{};
    bool m_hoverScrollbar = false;
    bool m_trackingMouse = false;

    int m_hoverTile = -1;
    int m_hoverFolder = -1;
    int m_anchorTile = -1;
    int m_focusTile = -1;
    std::unordered_set<int> m_selectedTiles;

    std::atomic<uint64_t> m_gen{0};
    std::atomic<bool> m_thumbWorkerRunning{false};
    std::mutex m_aspectMu;
    std::vector<AspectUpdate> m_pendingAspects;
    std::unordered_map<std::wstring, std::pair<int, int>> m_aspectCache;

    std::mutex m_thumbMu;
    std::vector<ThumbResult> m_pendingThumbs;
    std::unordered_map<std::wstring, uint64_t> m_inFlightThumbs;
    std::unordered_map<std::wstring, int> m_failCount;
    std::unordered_map<std::wstring, int> m_fallbackRetries;
    std::list<std::wstring> m_lruList;
    std::unordered_map<std::wstring, CachedThumb> m_thumbCache;
    size_t m_thumbCacheBytes = 0;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    uint64_t m_lastRtGen = 0;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontHdr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontLabel;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    macui::MacGlassSurface m_surface;
};

}  // namespace finder
