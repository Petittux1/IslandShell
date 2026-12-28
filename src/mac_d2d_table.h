#pragma once

#include "mac_autoscroll.h"
#include "mac_gradient_theme.h"
#include "mac_ui_theme.h"

#include <commoncontrols.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace macui {

struct D2DTableColumn {
    std::wstring title;
    float widthDip = 100.0f;
    float minWidthDip = 48.0f;
    bool rightAlign = false;
    bool flex = false;
};

struct D2DTableCell {
    std::wstring text;
    COLORREF color = kTextPrimaryRef;
    bool useCustomColor = false;
    bool ecoBadge = false;
};

struct D2DTableCallbacks {
    std::function<int()> getRowCount;
    std::function<int(int row)> getRowIconIndex;
    std::function<void(int row, int col, D2DTableCell& out)> getCell;
    std::function<void(int col)> onColumnClick;
    std::function<void(int row)> onSelectionChanged;
    std::function<void(int row)> onDoubleClick;
    std::function<void(int row, POINT screenPt)> onContextMenu;
    std::function<void()> onFocusAcquired;
    std::function<void(WPARAM vk)> onKeyDown;
};

// Pure Direct2D virtualized table view with zero ScrollWindowEx, zero tearing,
// sticky header with sort indicators and resizable columns, and 0ms overlay scrollbar drag.
class D2DTableView {
public:
    D2DTableView() = default;
    ~D2DTableView();

    D2DTableView(const D2DTableView&) = delete;
    D2DTableView& operator=(const D2DTableView&) = delete;

    bool Create(HWND parent, const D2DTableCallbacks& cb);
    HWND Hwnd() const { return m_hwnd; }

    void SetBounds(int x, int y, int w, int h);
    void SetVisible(bool visible);
    void SetTheme(const GradientTheme& theme);
    void SetDpiScale(float dpiScale);
    void SetSystemIcons(IImageList* smallIcons);

    void SetColumns(const std::vector<D2DTableColumn>& cols);
    void UpdateColumnTitles(const std::vector<std::wstring>& titles);
    void SetSortIndicator(int col, bool asc);
    void SetSelectedRow(int row, bool ensureVisible = false);
    int SelectedRow() const { return m_selectedRow; }

    bool IsDraggingScrollbar() const { return m_draggingSb || m_autoScroll.active; }
    ULONGLONG LastWheelTick() const { return m_lastWheelTick; }
    void SetOnDragEnd(std::function<void()> cb) { m_onDragEnd = std::move(cb); }

    void RefreshData(bool resetScroll = false);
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

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureD2D();
    void DiscardD2D();
    void ComputeColWidths(float viewW);
    ScrollbarMetrics ComputeScrollbarMetrics(float viewH) const;
    float MaxScrollY(float viewH) const;
    void ClampScroll(float viewH);
    void EnsureRowVisible(int row);
    int HitTestRow(float dipY, float viewH) const;
    int HitTestHeaderCol(float dipX, float dipY) const;
    int HitTestHeaderDivider(float dipX, float dipY) const;
    ID2D1Bitmap* GetOrCreateIconBitmap(ID2D1DCRenderTarget* rt, int sysIconIdx);
    void Paint(HDC targetDc = nullptr);
    void StartScrollTimer();
    void StopScrollTimer();

    HWND m_parent = nullptr;
    HWND m_hwnd = nullptr;
    D2DTableCallbacks m_cb;
    GradientTheme m_theme;
    float m_dpiScale = 1.0f;

    std::vector<D2DTableColumn> m_cols;
    std::vector<float> m_colWidths;
    std::vector<float> m_colLefts;
    float m_lastLayoutW = 0.0f;

    int m_sortCol = -1;
    bool m_sortAsc = true;
    int m_selectedRow = -1;
    int m_hoverRow = -1;
    int m_hoverCol = -1;
    int m_resizeCol = -1;
    float m_resizeStartDipX = 0.0f;
    float m_resizeStartWidth = 0.0f;

    float m_scrollY = 0.0f;
    float m_targetScrollY = 0.0f;
    AutoScrollState m_autoScroll;
    bool m_scrollTimerRunning = false;
    HighResFramePacer m_scrollPacer;
    LARGE_INTEGER m_lastScrollQpc{};
    LARGE_INTEGER m_qpcFreq{};
    bool m_draggingSb = false;
    float m_sbDragOffsetDip = 0.0f;
    bool m_hoverSb = false;
    bool m_trackingMouse = false;
    ULONGLONG m_lastWheelTick = 0;
    std::function<void()> m_onDragEnd;

    IImageList* m_smallIcons = nullptr;
    std::unordered_map<int, Microsoft::WRL::ComPtr<ID2D1Bitmap>> m_iconCache;
    std::unordered_map<int, bool> m_iconFailed;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    uint64_t m_lastRtGen = 0;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontHdr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontCellLeft;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontCellRight;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    MacGlassSurface m_surface;
};

}  // namespace macui
