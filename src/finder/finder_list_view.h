#pragma once

#include "finder_shell.h"
#include "../mac_autoscroll.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <commoncontrols.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace finder {

enum class ViewMode {
    Details,
    Grid,
    Photos,
};

enum class ColSchema {
    None,
    Normal,
    ThisPc,
    RecycleBin,
    Archive,
    Search,
};

struct FinderListCallbacks {
    std::function<void()> onSelectionChanged;
    std::function<void(const FinderItem&)> onOpenItem;
    std::function<void(POINT screenPt, bool onItem)> onContextMenu;
    std::function<void()> onFocusAcquired;
    std::function<void()> onRequestQuickLook;
    std::function<void()> onBeginDrag;
    std::function<void(int col)> onColumnClick;
    std::function<void(int visibleRow, const std::wstring& newName)> onRenameCommit;
    std::function<void(int wheelDelta)> onAdjustZoom;
    std::function<void()> onVisibleRangeChanged;
    std::function<void(HDROP hDrop, POINT clientPt)> onDropFiles;
};

// Pure Direct2D virtualized Details + Grid view inspired by Arke/RustyFiles and PhotosViewControl.
// Zero SysListView32, zero ScrollWindowEx, zero tearing, zero flashes, 0ms instant scrollbar drag.
class FinderListView {
public:
    FinderListView() = default;
    ~FinderListView();

    FinderListView(const FinderListView&) = delete;
    FinderListView& operator=(const FinderListView&) = delete;

    bool Create(HWND parent, const FinderListCallbacks& cb);
    HWND Hwnd() const { return m_hwnd; }

    void SetBounds(int x, int y, int w, int h);
    void SetVisible(bool visible);
    void SetTheme(const macui::GradientTheme& theme);
    void SetDpiScale(float dpiScale);
    void SetShowCloudBadges(bool show) { if (m_showCloudBadges != show) { m_showCloudBadges = show; Invalidate(); } }

    void SetDataSource(const std::vector<FinderItem>* items,
                       const std::vector<int>* visibleIndices,
                       ColSchema schema,
                       const std::wstring& currentPath,
                       bool isArchive,
                       bool loading,
                       const std::wstring& searchQuery,
                       bool resetScroll);

    void SetViewMode(ViewMode mode);
    void SetDetailsZoom(float iconDip, float fontDip);
    void SetGridZoom(float tileDip);
    void SetSortIndicator(int col, bool asc);
    void SetColumnHeaders(const std::wstring titles[4], const bool rightAlign[4]);
    void SetSystemIconLists(IImageList* smallIl, IImageList* largeIl, IImageList* jumboIl);

    void GetVisibleRowRange(int& outFrom, int& outTo) const;
    void SetThumbnailForPath(const std::wstring& path,
                             uint64_t sizeBytes,
                             uint64_t mtime,
                             std::vector<uint8_t> bgra,
                             int pxW,
                             int pxH);
    void ClearThumbnailCache();
    int HitTestRowAtClientPt(POINT clientPt) const;

    std::vector<int> GetSelectedRows() const;
    std::vector<FinderItem> GetSelectedItems() const;
    std::vector<std::wstring> GetSelectedPaths() const;
    size_t SelectedCount() const { return m_selectedRows.size(); }
    int FocusedRow() const { return m_focusRow; }

    void SelectAll();
    void ClearSelection();
    void SelectSingleRow(int row, bool ensureVisible = true, bool center = false);
    bool StepSelection(int delta, FinderItem& outItem);

    void BeginInlineRename(int row);
    bool IsRenaming() const { return m_renamingRow >= 0 && m_renameEdit != nullptr; }
    void CancelInlineRename();

    bool IsDraggingScrollbar() const { return m_draggingSb; }
    void SetOnDragEnd(std::function<void()> cb) { m_onDragEnd = std::move(cb); }

    void Invalidate();

private:
    struct ScrollbarMetrics {
        bool valid = false;
        float topY = 0.0f;
        float trackH = 1.0f;
        float thumbY = 0.0f;
        float thumbH = 1.0f;
        float maxScroll = 0.0f;
    };

    struct CachedThumb {
        std::vector<uint8_t> bgra;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
        int pxW = 0;
        int pxH = 0;
        uint64_t sizeBytes = 0;
        uint64_t mtime = 0;
        std::list<std::wstring>::iterator lruIt;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK RenameEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    int ItemCount() const;
    const FinderItem* ItemAtRow(int row) const;
    bool IsDetails() const { return m_viewMode != ViewMode::Grid; }
    float HeaderHeightDip() const { return IsDetails() ? 30.0f : 0.0f; }
    float DetailsRowHeightDip() const { return std::max(28.0f, m_detailsIconDip + 10.0f); }
    int GridCols(float viewW) const;
    float GridCellWidthDip(float viewW) const;
    float GridCellHeightDip() const;
    float TotalContentHeightDip(float viewW) const;
    float MaxScrollY(float viewW, float viewH) const;
    void ClampScroll(float viewW, float viewH);
    void ComputeColWidths(float viewW);
    ScrollbarMetrics ComputeScrollbarMetrics(float viewW, float viewH) const;
    D2D1_RECT_F RectForRow(int row, float viewW) const;
    int HitTestRowDip(float dipX, float dipY, float viewW, float viewH) const;
    int HitTestHeaderCol(float dipX, float dipY) const;
    int HitTestHeaderDivider(float dipX, float dipY) const;
    void EnsureRowVisible(int row, bool center = false);
    void SelectRange(int a, int b, bool keepExisting);
    void UpdateMarqueeSelection(float viewW);
    void NotifySelectionChanged();
    void CommitInlineRename();

    ID2D1Bitmap* GetOrCreateSysIcon(ID2D1DCRenderTarget* rt, int sysIconIdx, int pxSize, bool large);
    ID2D1Bitmap* GetOrCreatePackIcon(ID2D1DCRenderTarget* rt, const FinderItem& item, int pxSize);
    ID2D1Bitmap* GetThumbBitmap(ID2D1DCRenderTarget* rt, const FinderItem& item);
    void EvictThumbLruIfNeeded();

    void EnsureD2D();
    void DiscardD2D();
    void Paint(HDC targetDc = nullptr);
    void StartScrollTimer();
    void StopScrollTimer();
    void ScheduleVisibleRangeNotify();

    HWND m_parent = nullptr;
    HWND m_hwnd = nullptr;
    FinderListCallbacks m_cb;
    macui::GradientTheme m_theme;
    float m_dpiScale = 1.0f;

    const std::vector<FinderItem>* m_items = nullptr;
    const std::vector<int>* m_visibleIndices = nullptr;
    ColSchema m_schema = ColSchema::Normal;
    std::wstring m_currentPath;
    bool m_isArchive = false;
    bool m_loading = false;
    bool m_showCloudBadges = true;
    std::wstring m_searchQuery;

    ViewMode m_viewMode = ViewMode::Details;
    float m_detailsIconDip = 16.0f;
    float m_detailsFontDip = 12.0f;
    float m_gridTileDip = 96.0f;

    std::wstring m_colTitles[4];
    bool m_colRightAlign[4]{false, false, false, true};
    float m_colBaseWidths[4]{320.0f, 152.0f, 146.0f, 102.0f};
    float m_colWidths[4]{320.0f, 152.0f, 146.0f, 102.0f};
    float m_colLefts[4]{0.0f, 320.0f, 472.0f, 618.0f};
    float m_lastLayoutW = 0.0f;

    int m_sortCol = 0;
    bool m_sortAsc = true;
    int m_hoverRow = -1;
    int m_hoverCol = -1;
    int m_resizeCol = -1;
    float m_resizeStartDipX = 0.0f;
    float m_resizeStartWidth = 0.0f;

    std::unordered_set<int> m_selectedRows;
    int m_anchorRow = -1;
    int m_focusRow = -1;

    float m_scrollY = 0.0f;
    float m_targetScrollY = 0.0f;
    macui::AutoScrollState m_autoScroll;
    bool m_scrollTimerRunning = false;
    macui::HighResFramePacer m_scrollPacer;
    LARGE_INTEGER m_lastScrollQpc{};
    LARGE_INTEGER m_qpcFreq{};
    bool m_draggingSb = false;
    float m_sbDragOffsetDip = 0.0f;
    bool m_hoverSb = false;
    bool m_trackingMouse = false;
    std::function<void()> m_onDragEnd;

    bool m_dragCandidate = false;
    bool m_dragCollapseOnUp = false;
    int m_dragRow = -1;
    POINT m_dragDownPx{};

    bool m_marqueeActive = false;
    float m_marqueeStartX = 0.0f;
    float m_marqueeStartContentY = 0.0f;
    float m_marqueeCurX = 0.0f;
    float m_marqueeCurContentY = 0.0f;

    std::wstring m_typeAhead;
    ULONGLONG m_typeAheadTick = 0;

    HWND m_renameEdit = nullptr;
    HFONT m_renameFont = nullptr;
    HBRUSH m_renameBgBrush = nullptr;
    int m_renamingRow = -1;
    bool m_renameCommitting = false;

    IImageList* m_sysSmall = nullptr;
    IImageList* m_sysLarge = nullptr;
    IImageList* m_sysJumbo = nullptr;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1Bitmap>> m_iconCache;
    std::unordered_map<uint64_t, bool> m_iconFailed;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>> m_packIconCache;
    std::unordered_map<std::wstring, bool> m_packIconFailed;
    uint32_t m_packCacheStateHash = 0;

    std::list<std::wstring> m_thumbLru;
    std::unordered_map<std::wstring, CachedThumb> m_thumbCache;
    size_t m_thumbCacheBytes = 0;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    uint64_t m_lastRtGen = 0;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontHdr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontRow;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontRowRight;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGridLabel;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontEmpty;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    float m_cachedFontDip = 0.0f;
    macui::MacGlassSurface m_surface;
};

}  // namespace finder
