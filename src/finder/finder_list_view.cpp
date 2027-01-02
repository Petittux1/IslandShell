#include "finder_list_view.h"
#include "finder_layout.h"
#include "finder_tags.h"
#include "../mac_i18n.h"
#include "../mac_icon_pack.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kListViewClass = L"MacFinder_D2DListView";
constexpr UINT WM_APP_LV_SCROLL_TICK = WM_APP + 51;
constexpr UINT_PTR kVisNotifyTimerId = 2;
constexpr float kScrollDecay = 20.0f;
constexpr float kSbStripDip = 10.0f;
constexpr float kPadX = 10.0f;
constexpr float kGridPadX = 12.0f;
constexpr float kGridPadY = 10.0f;
constexpr size_t kMaxCachedThumbs = 300;
constexpr size_t kMaxThumbCacheBytes = 96ULL * 1024 * 1024;

D2D1_COLOR_F ColorFromRef(COLORREF c, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, alpha);
}

std::wstring LowerKey(const std::wstring& s) {
    std::wstring out = s;
    for (auto& c : out) c = static_cast<wchar_t>(std::towlower(c));
    return out;
}

uint64_t FileTimeU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

uint64_t IconCacheKey(int iconIdx, int pxSize, bool large) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(iconIdx)) << 32) |
           (static_cast<uint64_t>(static_cast<uint32_t>(pxSize)) << 1) |
           (large ? 1ULL : 0ULL);
}

}  // namespace

FinderListView::~FinderListView() {
    CancelInlineRename();
    StopScrollTimer();
    m_scrollPacer.Shutdown();
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kVisNotifyTimerId);
    }
    if (m_renameFont) { DeleteObject(m_renameFont); m_renameFont = nullptr; }
    if (m_renameBgBrush) { DeleteObject(m_renameBgBrush); m_renameBgBrush = nullptr; }
    DiscardD2D();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool FinderListView::Create(HWND parent, const FinderListCallbacks& cb) {
    m_parent = parent;
    m_cb = cb;
    m_dpiScale = macui::GetWindowDpiScale(parent);
    m_theme = macui::LoadGradientTheme();
    QueryPerformanceFrequency(&m_qpcFreq);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kListViewClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            s_registered = true;
        }
    }

    m_hwnd = CreateWindowExW(
        0, kListViewClass, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100,
        parent, nullptr, hInst, this);
    if (!m_hwnd) return false;

    macui::InstallResizeBorderPassThrough(m_hwnd, parent);
    return true;
}

void FinderListView::SetBounds(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, w), std::max(1, h),
                 SWP_NOZORDER | SWP_NOACTIVATE);
    float viewW = macui::PxToDip(std::max(1, w), m_dpiScale);
    float viewH = macui::PxToDip(std::max(1, h), m_dpiScale);
    if (std::fabs(viewW - m_lastLayoutW) > 0.5f) {
        ComputeColWidths(viewW);
    }
    ClampScroll(viewW, viewH);
    if (IsWindowVisible(m_hwnd)) Paint();
}

void FinderListView::SetVisible(bool visible) {
    if (!m_hwnd) return;
    if (!visible) {
        CancelInlineRename();
        m_autoScroll.Stop(m_hwnd);
        StopScrollTimer();
    }
    ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        m_packIconFailed.clear();
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
        float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
        ComputeColWidths(vw);
        ClampScroll(vw, vh);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FinderListView::SetTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    m_packIconCache.clear();
    m_packIconFailed.clear();
    if (m_renameBgBrush) {
        DeleteObject(m_renameBgBrush);
        m_renameBgBrush = nullptr;
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FinderListView::SetDpiScale(float dpiScale) {
    if (dpiScale <= 0.0f || std::fabs(dpiScale - m_dpiScale) < 0.001f) return;
    m_dpiScale = dpiScale;
    DiscardD2D();
    if (m_renameFont) { DeleteObject(m_renameFont); m_renameFont = nullptr; }
    m_lastLayoutW = 0.0f;
    Invalidate();
}

void FinderListView::SetDataSource(const std::vector<FinderItem>* items,
                                   const std::vector<int>* visibleIndices,
                                   ColSchema schema,
                                   const std::wstring& currentPath,
                                   bool isArchive,
                                   bool loading,
                                   const std::wstring& searchQuery,
                                   bool resetScroll) {
    m_items = items;
    m_visibleIndices = visibleIndices;
    m_schema = schema;
    m_currentPath = currentPath;
    m_isArchive = isArchive;
    m_loading = loading;
    m_searchQuery = searchQuery;

    if (resetScroll) {
        CancelInlineRename();
        m_autoScroll.Stop(m_hwnd);
        m_scrollY = m_targetScrollY = 0.0f;
        StopScrollTimer();
        m_selectedRows.clear();
        m_anchorRow = -1;
        m_focusRow = -1;
        m_hoverRow = -1;
    } else {
        const int count = ItemCount();
        for (auto it = m_selectedRows.begin(); it != m_selectedRows.end();) {
            if (*it < 0 || *it >= count) it = m_selectedRows.erase(it);
            else ++it;
        }
        if (m_focusRow >= count) m_focusRow = (count > 0) ? (count - 1) : -1;
        if (m_anchorRow >= count) m_anchorRow = m_focusRow;
        if (m_hwnd) {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            ClampScroll(vw, vh);
        }
    }
    Invalidate();
}

void FinderListView::SetViewMode(ViewMode mode) {
    if (m_viewMode == mode) return;
    CancelInlineRename();
    m_viewMode = mode;
    m_scrollY = m_targetScrollY = 0.0f;
    StopScrollTimer();
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
        ComputeColWidths(vw);
    }
    Invalidate();
}

void FinderListView::SetDetailsZoom(float iconDip, float fontDip) {
    m_detailsIconDip = std::clamp(iconDip, 14.0f, 52.0f);
    m_detailsFontDip = std::clamp(fontDip, 10.5f, 22.0f);
    m_cachedFontDip = 0.0f;
    m_fontRow.Reset();
    m_fontRowRight.Reset();
    m_iconCache.clear();
    m_iconFailed.clear();
    Invalidate();
}

void FinderListView::SetGridZoom(float tileDip) {
    m_gridTileDip = std::clamp(tileDip, 56.0f, 200.0f);
    m_iconCache.clear();
    m_iconFailed.clear();
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
        float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
        ClampScroll(vw, vh);
    }
    Invalidate();
}

void FinderListView::SetSortIndicator(int col, bool asc) {
    m_sortCol = col;
    m_sortAsc = asc;
    Invalidate();
}

void FinderListView::SetColumnHeaders(const std::wstring titles[4], const bool rightAlign[4]) {
    for (int i = 0; i < 4; i++) {
        m_colTitles[i] = titles[i];
        m_colRightAlign[i] = rightAlign[i];
    }
    Invalidate();
}

void FinderListView::SetSystemIconLists(IImageList* smallIl, IImageList* largeIl, IImageList* jumboIl) {
    m_sysSmall = smallIl;
    m_sysLarge = largeIl;
    m_sysJumbo = jumboIl;
    m_iconCache.clear();
    m_iconFailed.clear();
    Invalidate();
}

int FinderListView::ItemCount() const {
    return (m_items && m_visibleIndices) ? static_cast<int>(m_visibleIndices->size()) : 0;
}

const FinderItem* FinderListView::ItemAtRow(int row) const {
    if (!m_items || !m_visibleIndices || row < 0 || row >= static_cast<int>(m_visibleIndices->size())) {
        return nullptr;
    }
    int idx = (*m_visibleIndices)[row];
    if (idx < 0 || idx >= static_cast<int>(m_items->size())) return nullptr;
    return &(*m_items)[idx];
}

int FinderListView::GridCols(float viewW) const {
    const float avail = std::max(80.0f, viewW - kSbStripDip - kGridPadX * 2.0f);
    const float minCell = m_gridTileDip + 22.0f;
    return std::max(1, static_cast<int>(std::floor(avail / minCell)));
}

float FinderListView::GridCellWidthDip(float viewW) const {
    const float avail = std::max(80.0f, viewW - kSbStripDip - kGridPadX * 2.0f);
    return avail / static_cast<float>(GridCols(viewW));
}

float FinderListView::GridCellHeightDip() const {
    return m_gridTileDip + 44.0f;
}

float FinderListView::TotalContentHeightDip(float viewW) const {
    const int count = ItemCount();
    if (count == 0) return 0.0f;
    if (IsDetails()) {
        return static_cast<float>(count) * DetailsRowHeightDip() + 10.0f;
    }
    const int cols = GridCols(viewW);
    const int rows = (count + cols - 1) / cols;
    return kGridPadY * 2.0f + static_cast<float>(rows) * GridCellHeightDip();
}

float FinderListView::MaxScrollY(float viewW, float viewH) const {
    const float bodyH = std::max(1.0f, viewH - HeaderHeightDip());
    return std::max(0.0f, TotalContentHeightDip(viewW) - bodyH);
}

void FinderListView::ClampScroll(float viewW, float viewH) {
    float maxS = MaxScrollY(viewW, viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxS);
    m_targetScrollY = std::clamp(m_targetScrollY, 0.0f, maxS);
}

void FinderListView::ComputeColWidths(float viewW) {
    m_lastLayoutW = viewW;
    const float avail = std::max(120.0f, viewW - kSbStripDip - 4.0f);
    // The drives' free space (3) matters more than their type (1); elsewhere the type (2) goes first.
    finderlayout::FitColumns(avail, m_colBaseWidths, m_detailsFontDip / 12.0f,
                             m_schema == ColSchema::ThisPc ? 1 : 2, m_colWidths);

    float x = 2.0f;
    for (int c = 0; c < 4; c++) {
        m_colLefts[c] = x;
        x += m_colWidths[c];
    }
}

FinderListView::ScrollbarMetrics FinderListView::ComputeScrollbarMetrics(float viewW, float viewH) const {
    ScrollbarMetrics sm;
    const float contentH = TotalContentHeightDip(viewW);
    const float hdrH = HeaderHeightDip();
    const float bodyH = std::max(1.0f, viewH - hdrH);
    const float maxS = std::max(0.0f, contentH - bodyH);
    if (maxS <= 0.5f) return sm;

    const float topY = hdrH + 4.0f;
    const float trackH = std::max(1.0f, viewH - topY - 4.0f);
    const float thumbH = std::clamp((bodyH / contentH) * trackH, 28.0f, trackH);
    const float ratio = std::clamp(m_scrollY / maxS, 0.0f, 1.0f);

    sm.valid = true;
    sm.topY = topY;
    sm.trackH = trackH;
    sm.thumbH = thumbH;
    sm.thumbY = topY + ratio * (trackH - thumbH);
    sm.maxScroll = maxS;
    return sm;
}

D2D1_RECT_F FinderListView::RectForRow(int row, float viewW) const {
    if (IsDetails()) {
        const float rh = DetailsRowHeightDip();
        const float y = static_cast<float>(row) * rh;
        return D2D1::RectF(4.0f, y, std::max(20.0f, viewW - kSbStripDip - 2.0f), y + rh);
    }
    const int cols = GridCols(viewW);
    const float cw = GridCellWidthDip(viewW);
    const float ch = GridCellHeightDip();
    const int r = row / cols;
    const int c = row % cols;
    const float x = kGridPadX + static_cast<float>(c) * cw;
    const float y = kGridPadY + static_cast<float>(r) * ch;
    return D2D1::RectF(x + 3.0f, y + 3.0f, x + cw - 3.0f, y + ch - 3.0f);
}

int FinderListView::HitTestRowDip(float dipX, float dipY, float viewW, float viewH) const {
    const float hdrH = HeaderHeightDip();
    if (dipY < hdrH || dipY > viewH) return -1;
    const int count = ItemCount();
    if (count == 0) return -1;
    const float cy = (dipY - hdrH) + m_scrollY;
    if (cy < 0.0f) return -1;

    if (IsDetails()) {
        int r = static_cast<int>(cy / DetailsRowHeightDip());
        return (r >= 0 && r < count) ? r : -1;
    }
    if (dipX < kGridPadX || dipX >= viewW - kSbStripDip - kGridPadX) return -1;
    const int cols = GridCols(viewW);
    const float cw = GridCellWidthDip(viewW);
    const float ch = GridCellHeightDip();
    const float relY = cy - kGridPadY;
    if (relY < 0.0f) return -1;
    const int c = static_cast<int>((dipX - kGridPadX) / cw);
    const int r = static_cast<int>(relY / ch);
    if (c < 0 || c >= cols || r < 0) return -1;
    const int idx = r * cols + c;
    return (idx >= 0 && idx < count) ? idx : -1;
}

int FinderListView::HitTestHeaderCol(float dipX, float dipY) const {
    if (!IsDetails() || dipY < 0.0f || dipY > HeaderHeightDip()) return -1;
    for (int c = 0; c < 4; c++) {
        if (dipX >= m_colLefts[c] && dipX < m_colLefts[c] + m_colWidths[c]) return c;
    }
    return -1;
}

int FinderListView::HitTestHeaderDivider(float dipX, float dipY) const {
    if (!IsDetails() || dipY < 0.0f || dipY > HeaderHeightDip()) return -1;
    for (int c = 0; c < 3; c++) {
        float divX = m_colLefts[c] + m_colWidths[c];
        if (std::fabs(dipX - divX) <= 4.0f) return c;
    }
    return -1;
}

int FinderListView::HitTestRowAtClientPt(POINT clientPt) const {
    if (!m_hwnd) return -1;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
    float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
    return HitTestRowDip(macui::PxToDip(clientPt.x, m_dpiScale),
                         macui::PxToDip(clientPt.y, m_dpiScale), vw, vh);
}

void FinderListView::GetVisibleRowRange(int& outFrom, int& outTo) const {
    outFrom = 0;
    outTo = 0;
    const int count = ItemCount();
    if (!m_hwnd || count == 0) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
    const float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
    const float bodyH = std::max(1.0f, vh - HeaderHeightDip());
    if (IsDetails()) {
        const float rh = DetailsRowHeightDip();
        outFrom = std::max(0, static_cast<int>(std::floor(m_scrollY / rh)));
        outTo = std::min(count - 1, static_cast<int>(std::ceil((m_scrollY + bodyH) / rh)));
    } else {
        const int cols = GridCols(vw);
        const float ch = GridCellHeightDip();
        const int firstR = std::max(0, static_cast<int>(std::floor((m_scrollY - kGridPadY) / ch)));
        const int lastR = std::max(0, static_cast<int>(std::ceil((m_scrollY + bodyH - kGridPadY) / ch)));
        outFrom = std::clamp(firstR * cols, 0, count - 1);
        outTo = std::clamp((lastR + 1) * cols - 1, outFrom, count - 1);
    }
}

void FinderListView::SetThumbnailForPath(const std::wstring& path,
                                         uint64_t sizeBytes,
                                         uint64_t mtime,
                                         std::vector<uint8_t> bgra,
                                         int pxW,
                                         int pxH) {
    if (path.empty() || bgra.empty() || pxW <= 0 || pxH <= 0) return;
    std::wstring key = LowerKey(path);
    const size_t newBytes = bgra.size();
    if (auto it = m_thumbCache.find(key); it != m_thumbCache.end()) {
        if (m_thumbCacheBytes >= it->second.bgra.size()) m_thumbCacheBytes -= it->second.bgra.size();
        else m_thumbCacheBytes = 0;
        m_thumbLru.erase(it->second.lruIt);
        m_thumbCache.erase(it);
    }
    m_thumbLru.push_front(key);
    CachedThumb ct;
    ct.bgra = std::move(bgra);
    ct.pxW = pxW;
    ct.pxH = pxH;
    ct.sizeBytes = sizeBytes;
    ct.mtime = mtime;
    ct.lruIt = m_thumbLru.begin();
    m_thumbCacheBytes += newBytes;
    m_thumbCache[key] = std::move(ct);
    EvictThumbLruIfNeeded();
}

void FinderListView::ClearThumbnailCache() {
    m_thumbCache.clear();
    m_thumbLru.clear();
    m_thumbCacheBytes = 0;
}

void FinderListView::EvictThumbLruIfNeeded() {
    while ((m_thumbCache.size() > kMaxCachedThumbs || m_thumbCacheBytes > kMaxThumbCacheBytes) &&
           !m_thumbLru.empty()) {
        std::wstring back = m_thumbLru.back();
        m_thumbLru.pop_back();
        if (auto it = m_thumbCache.find(back); it != m_thumbCache.end()) {
            if (m_thumbCacheBytes >= it->second.bgra.size()) m_thumbCacheBytes -= it->second.bgra.size();
            else m_thumbCacheBytes = 0;
            m_thumbCache.erase(it);
        }
    }
}

std::vector<int> FinderListView::GetSelectedRows() const {
    std::vector<int> rows(m_selectedRows.begin(), m_selectedRows.end());
    std::sort(rows.begin(), rows.end());
    return rows;
}

std::vector<FinderItem> FinderListView::GetSelectedItems() const {
    std::vector<FinderItem> out;
    auto rows = GetSelectedRows();
    out.reserve(rows.size());
    for (int r : rows) {
        if (const FinderItem* it = ItemAtRow(r)) out.push_back(*it);
    }
    return out;
}

std::vector<std::wstring> FinderListView::GetSelectedPaths() const {
    std::vector<std::wstring> out;
    for (int r : GetSelectedRows()) {
        if (const FinderItem* it = ItemAtRow(r); it && !it->fullPath.empty()) {
            out.push_back(it->fullPath);
        }
    }
    return out;
}

void FinderListView::SelectAll() {
    const int count = ItemCount();
    m_selectedRows.clear();
    for (int i = 0; i < count; i++) m_selectedRows.insert(i);
    if (count > 0 && m_focusRow < 0) m_focusRow = 0;
    NotifySelectionChanged();
    Invalidate();
}

void FinderListView::ClearSelection() {
    if (m_selectedRows.empty()) return;
    m_selectedRows.clear();
    NotifySelectionChanged();
    Invalidate();
}

void FinderListView::EnsureRowVisible(int row, bool center) {
    if (!m_hwnd || row < 0 || row >= ItemCount()) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
    const float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
    const float bodyH = std::max(1.0f, vh - HeaderHeightDip());
    D2D1_RECT_F r = RectForRow(row, vw);
    if (center) {
        m_scrollY = m_targetScrollY = ((r.top + r.bottom) * 0.5f) - (bodyH * 0.5f);
    } else if (r.top < m_scrollY) {
        m_scrollY = m_targetScrollY = r.top;
    } else if (r.bottom > m_scrollY + bodyH - 4.0f) {
        m_scrollY = m_targetScrollY = r.bottom - bodyH + 4.0f;
    }
    ClampScroll(vw, vh);
    ScheduleVisibleRangeNotify();
}

void FinderListView::SelectSingleRow(int row, bool ensureVisible, bool center) {
    const int count = ItemCount();
    if (row < 0 || row >= count) {
        ClearSelection();
        return;
    }
    m_selectedRows.clear();
    m_selectedRows.insert(row);
    m_anchorRow = row;
    m_focusRow = row;
    if (ensureVisible) EnsureRowVisible(row, center);
    NotifySelectionChanged();
    Invalidate();
}

bool FinderListView::StepSelection(int delta, FinderItem& outItem) {
    const int count = ItemCount();
    if (count == 0) return false;
    int next = (m_focusRow < 0) ? 0 : std::clamp(m_focusRow + delta, 0, count - 1);
    SelectSingleRow(next, true, false);
    if (const FinderItem* it = ItemAtRow(next)) {
        outItem = *it;
        return true;
    }
    return false;
}

void FinderListView::SelectRange(int a, int b, bool keepExisting) {
    if (!keepExisting) m_selectedRows.clear();
    int lo = std::min(a, b);
    int hi = std::max(a, b);
    int count = ItemCount();
    lo = std::clamp(lo, 0, std::max(0, count - 1));
    hi = std::clamp(hi, 0, std::max(0, count - 1));
    for (int i = lo; i <= hi; i++) m_selectedRows.insert(i);
}

void FinderListView::NotifySelectionChanged() {
    if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
}

void FinderListView::ScheduleVisibleRangeNotify() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        SetTimer(m_hwnd, kVisNotifyTimerId, 65, nullptr);
    }
}

void FinderListView::StartScrollTimer() {
    if (m_hwnd && !m_scrollTimerRunning) {
        if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
        QueryPerformanceCounter(&m_lastScrollQpc);
        m_scrollTimerRunning = true;
        m_scrollPacer.Start(m_hwnd, WM_APP_LV_SCROLL_TICK);
    }
}

void FinderListView::StopScrollTimer() {
    if (m_scrollTimerRunning) {
        m_scrollTimerRunning = false;
        m_scrollPacer.Stop();
    }
}

void FinderListView::BeginInlineRename(int row) {
    if (!m_hwnd || row < 0 || row >= ItemCount()) return;
    const FinderItem* item = ItemAtRow(row);
    if (!item || m_isArchive || m_schema == ColSchema::ThisPc || m_schema == ColSchema::RecycleBin) return;

    CancelInlineRename();
    EnsureRowVisible(row, false);
    m_renamingRow = row;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
    const float hdrH = HeaderHeightDip();
    D2D1_RECT_F r = RectForRow(row, vw);

    float ex = 0.0f, ey = 0.0f, ew = 160.0f, eh = 22.0f;
    if (IsDetails()) {
        ex = m_colLefts[0] + kPadX + m_detailsIconDip + 6.0f;
        eh = std::min(24.0f, DetailsRowHeightDip() - 4.0f);
        ey = hdrH + (r.top - m_scrollY) + (DetailsRowHeightDip() - eh) * 0.5f;
        ew = std::max(80.0f, m_colWidths[0] - (m_detailsIconDip + kPadX * 2.0f + 8.0f));
    } else {
        ex = r.left + 4.0f;
        ey = hdrH + (r.top - m_scrollY) + m_gridTileDip + 8.0f;
        ew = std::max(72.0f, (r.right - r.left) - 8.0f);
        eh = 22.0f;
    }

    if (!m_renameFont) {
        int px = -macui::DipToPx(m_detailsFontDip, m_dpiScale);
        m_renameFont = CreateFontW(px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    }
    const auto pal = macui::GetThemeSurfacePalette(m_theme);
    if (!m_renameBgBrush) m_renameBgBrush = CreateSolidBrush(pal.surface);

    m_renameEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", item->name.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        macui::DipToPx(ex, m_dpiScale),
        macui::DipToPx(ey, m_dpiScale),
        macui::DipToPx(ew, m_dpiScale),
        macui::DipToPx(eh, m_dpiScale),
        m_hwnd, reinterpret_cast<HMENU>(3001), GetModuleHandleW(nullptr), nullptr);
    if (!m_renameEdit) {
        m_renamingRow = -1;
        return;
    }
    if (m_theme.backdropMode >= 2) {
        LONG_PTR rex = GetWindowLongPtrW(m_renameEdit, GWL_EXSTYLE);
        SetWindowLongPtrW(m_renameEdit, GWL_EXSTYLE, rex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(m_renameEdit, 0, 245, LWA_ALPHA);
    }
    SendMessageW(m_renameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_renameFont), TRUE);
    SetWindowSubclass(m_renameEdit, RenameEditProc, 0x524E4D31, reinterpret_cast<DWORD_PTR>(this));
    SetFocus(m_renameEdit);

    if (!item->isDir) {
        size_t dot = item->name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            SendMessageW(m_renameEdit, EM_SETSEL, 0, static_cast<LPARAM>(dot));
        } else {
            SendMessageW(m_renameEdit, EM_SETSEL, 0, -1);
        }
    } else {
        SendMessageW(m_renameEdit, EM_SETSEL, 0, -1);
    }
}

void FinderListView::CommitInlineRename() {
    if (m_renameCommitting || !m_renameEdit || m_renamingRow < 0) return;
    m_renameCommitting = true;
    int row = m_renamingRow;
    WCHAR buf[1024]{};
    GetWindowTextW(m_renameEdit, buf, ARRAYSIZE(buf));
    HWND ed = m_renameEdit;
    m_renameEdit = nullptr;
    m_renamingRow = -1;
    DestroyWindow(ed);
    m_renameCommitting = false;
    SetFocus(m_hwnd);
    if (buf[0] && m_cb.onRenameCommit) {
        m_cb.onRenameCommit(row, buf);
    }
    Invalidate();
}

void FinderListView::CancelInlineRename() {
    if (m_renameCommitting) return;
    m_renameCommitting = true;
    if (m_renameEdit && IsWindow(m_renameEdit)) {
        HWND ed = m_renameEdit;
        m_renameEdit = nullptr;
        m_renamingRow = -1;
        DestroyWindow(ed);
    } else {
        m_renameEdit = nullptr;
        m_renamingRow = -1;
    }
    m_renameCommitting = false;
}

LRESULT CALLBACK FinderListView::RenameEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<FinderListView*>(dwRefData);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            if (self) self->CommitInlineRename();
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            if (self) {
                HWND parent = self->m_hwnd;
                self->CancelInlineRename();
                if (parent) SetFocus(parent);
            }
            return 0;
        }
    } else if (msg == WM_KILLFOCUS) {
        if (self && !self->m_renameCommitting) {
            self->CommitInlineRename();
            return 0;
        }
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, RenameEditProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

ID2D1Bitmap* FinderListView::GetOrCreateSysIcon(ID2D1DCRenderTarget* rt, int sysIconIdx,
                                                int pxSize, bool large) {
    if (!rt || sysIconIdx < 0) return nullptr;
    IImageList* il = nullptr;
    if (large) {
        il = (pxSize > 56 && m_sysJumbo) ? m_sysJumbo : (m_sysLarge ? m_sysLarge : m_sysSmall);
    } else {
        il = (pxSize > 24 && m_sysLarge) ? m_sysLarge : m_sysSmall;
    }
    if (!il) return nullptr;

    uint64_t key = IconCacheKey(sysIconIdx, pxSize, large);
    if (auto it = m_iconCache.find(key); it != m_iconCache.end()) {
        return it->second.Get();
    }
    if (m_iconFailed.find(key) != m_iconFailed.end()) return nullptr;

    std::vector<uint8_t> bgra;
    bool extracted = false;
    if (il == m_sysJumbo) {
        HICON hJumbo = nullptr;
        if (SUCCEEDED(il->GetIcon(sysIconIdx, ILD_TRANSPARENT, &hJumbo)) && hJumbo) {
            if (!macui::IsTopLeftIconStubHicon(hJumbo, 0.45f)) {
                extracted = macui::ExtractHiconBgraResized(hJumbo, pxSize, bgra);
            }
            DestroyIcon(hJumbo);
        }
        if (!extracted && m_sysLarge) {
            HICON hLarge = nullptr;
            if (SUCCEEDED(m_sysLarge->GetIcon(sysIconIdx, ILD_TRANSPARENT, &hLarge)) && hLarge) {
                extracted = macui::ExtractHiconBgraResized(hLarge, pxSize, bgra);
                DestroyIcon(hLarge);
            }
        }
    }
    if (!extracted && !macui::ExtractImageListIconBgra(il, sysIconIdx, pxSize, bgra)) {
        m_iconFailed[key] = true;
        return nullptr;
    }
    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(pxSize), static_cast<UINT32>(pxSize)),
            bgra.data(), static_cast<UINT32>(pxSize * 4),
            D2D1::BitmapProperties(D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &bmp)) || !bmp) {
        m_iconFailed[key] = true;
        return nullptr;
    }
    if (m_iconCache.size() > 640) m_iconCache.clear();
    ID2D1Bitmap* raw = bmp.Get();
    m_iconCache[key] = std::move(bmp);
    return raw;
}

ID2D1Bitmap* FinderListView::GetOrCreatePackIcon(ID2D1DCRenderTarget* rt, const FinderItem& item,
                                                 int pxSize) {
    if (!rt || !m_theme.macosIconsFinder) return nullptr;
    pxSize = std::clamp(pxSize, 16, 256);
    const uint32_t effAccent = macui::GetEffectiveAccentRgb(m_theme);
    const uint32_t stateHash = (m_theme.macosFolderTint ? 0x80000000u : 0u) ^
                               (effAccent & 0x00FFFFFFu) ^
                               (static_cast<uint32_t>(pxSize) << 24);
    if (stateHash != m_packCacheStateHash) {
        m_packCacheStateHash = stateHash;
        m_packIconCache.clear();
        m_packIconFailed.clear();
    }

    std::wstring cat;
    std::wstring key;
    bool tint = false;
    if (m_schema == ColSchema::ThisPc) {
        cat = L"places";
        key = L"drive";
    } else if (item.isDir) {
        cat = L"places";
        key = macui::ResolveFolderIconKey(item.fullPath.empty() ? item.name : item.fullPath);
        tint = m_theme.macosFolderTint && key.rfind(L"folder", 0) == 0;
    } else {
        // Check app override for .exe / .lnk / .url first; fall back to native icon if none matches
        std::wstring extCheck = LowerKey(item.name);
        if (extCheck.size() > 4 &&
            (extCheck.compare(extCheck.size() - 4, 4, L".exe") == 0 ||
             extCheck.compare(extCheck.size() - 4, 4, L".lnk") == 0 ||
             extCheck.compare(extCheck.size() - 4, 4, L".url") == 0)) {
            std::wstring appKey = macui::ResolveAppIconKey(item.name, item.name);
            std::wstring cacheKey = L"apps/" + appKey;
            if (auto it = m_packIconCache.find(cacheKey); it != m_packIconCache.end()) {
                return it->second.Get();
            }
            if (m_packIconFailed.find(cacheKey) != m_packIconFailed.end()) {
                return nullptr;
            }
            std::wstring appPath = macui::FindPackIconFile(L"apps", appKey);
            if (!appPath.empty()) {
                std::vector<uint8_t> bgra;
                int bw = 0, bh = 0;
                if (macui::LoadIconPackBgra(appPath, pxSize, false, effAccent, bgra, bw, bh)) {
                    ComPtr<ID2D1Bitmap> bmp;
                    if (SUCCEEDED(rt->CreateBitmap(
                            D2D1::SizeU(static_cast<UINT32>(bw), static_cast<UINT32>(bh)),
                            bgra.data(), static_cast<UINT32>(bw * 4),
                            D2D1::BitmapProperties(D2D1::PixelFormat(
                                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                            &bmp)) && bmp) {
                        ID2D1Bitmap* raw = bmp.Get();
                        m_packIconCache[cacheKey] = std::move(bmp);
                        return raw;
                    }
                }
            }
            m_packIconFailed[cacheKey] = true;
            return nullptr;
        }
        cat = L"mimetypes";
        key = macui::ResolveFileIconKey(item.name);
    }

    std::wstring cacheKey = cat + L"/" + key;
    if (auto it = m_packIconCache.find(cacheKey); it != m_packIconCache.end()) {
        return it->second.Get();
    }
    if (m_packIconFailed.find(cacheKey) != m_packIconFailed.end()) {
        return nullptr;
    }

    std::wstring filePath = macui::FindPackIconFile(cat, key);
    if (filePath.empty()) {
        m_packIconFailed[cacheKey] = true;
        return nullptr;
    }
    std::vector<uint8_t> bgra;
    int bw = 0, bh = 0;
    if (!macui::LoadIconPackBgra(filePath, pxSize, tint, effAccent, bgra, bw, bh)) {
        m_packIconFailed[cacheKey] = true;
        return nullptr;
    }
    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(bw), static_cast<UINT32>(bh)),
            bgra.data(), static_cast<UINT32>(bw * 4),
            D2D1::BitmapProperties(D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &bmp)) || !bmp) {
        m_packIconFailed[cacheKey] = true;
        return nullptr;
    }
    ID2D1Bitmap* raw = bmp.Get();
    m_packIconCache[cacheKey] = std::move(bmp);
    return raw;
}

ID2D1Bitmap* FinderListView::GetThumbBitmap(ID2D1DCRenderTarget* rt, const FinderItem& item) {
    if (!rt || item.fullPath.empty()) return nullptr;
    std::wstring key = LowerKey(item.fullPath);
    auto it = m_thumbCache.find(key);
    if (it == m_thumbCache.end()) return nullptr;
    uint64_t mt = FileTimeU64(item.modifiedTime);
    if (it->second.sizeBytes != item.sizeBytes || it->second.mtime != mt) {
        return nullptr;
    }
    // Move to front of LRU
    m_thumbLru.erase(it->second.lruIt);
    m_thumbLru.push_front(key);
    it->second.lruIt = m_thumbLru.begin();

    if (!it->second.bmp && !it->second.bgra.empty() && it->second.pxW > 0 && it->second.pxH > 0) {
        rt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(it->second.pxW), static_cast<UINT32>(it->second.pxH)),
            it->second.bgra.data(), static_cast<UINT32>(it->second.pxW * 4),
            D2D1::BitmapProperties(D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &it->second.bmp);
    }
    return it->second.bmp.Get();
}

void FinderListView::EnsureD2D() {
    if (!m_d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    }
    if (!m_dw) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    }
    if (m_dw && !m_fontHdr) {
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.5f, L"", &m_fontHdr);
        if (m_fontHdr) {
            m_fontHdr->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontHdr->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontHdr.Get(), &ell))) {
                m_fontHdr->SetTrimming(&tr, ell.Get());
            }
        }
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.0f, L"", &m_fontGridLabel);
        if (m_fontGridLabel) {
            m_fontGridLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontGridLabel->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_fontGridLabel->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontGridLabel.Get(), &ell))) {
                m_fontGridLabel->SetTrimming(&tr, ell.Get());
            }
        }
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               13.0f, L"", &m_fontEmpty);
        if (m_fontEmpty) {
            m_fontEmpty->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontEmpty->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        m_dw->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               8.5f, L"", &m_fontGlyph);
        if (m_fontGlyph) {
            m_fontGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontGlyph->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    if (m_dw && (!m_fontRow || std::fabs(m_cachedFontDip - m_detailsFontDip) > 0.1f)) {
        m_cachedFontDip = m_detailsFontDip;
        m_fontRow.Reset();
        m_fontRowRight.Reset();
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               m_detailsFontDip, L"", &m_fontRow);
        if (m_fontRow) {
            m_fontRow->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontRow->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_fontRow->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontRow.Get(), &ell))) {
                m_fontRow->SetTrimming(&tr, ell.Get());
            }
        }
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               m_detailsFontDip, L"", &m_fontRowRight);
        if (m_fontRowRight) {
            m_fontRowRight->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontRowRight->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_fontRowRight->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontRowRight.Get(), &ell))) {
                m_fontRowRight->SetTrimming(&tr, ell.Get());
            }
        }
    }
}

void FinderListView::DiscardD2D() {
    m_iconCache.clear();
    m_packIconCache.clear();
    m_packIconFailed.clear();
    for (auto& kv : m_thumbCache) kv.second.bmp.Reset();
    m_brush.Reset();
    m_surface.Release();
    m_lastRtGen = 0;
    m_fontHdr.Reset();
    m_fontRow.Reset();
    m_fontRowRight.Reset();
    m_fontGridLabel.Reset();
    m_fontEmpty.Reset();
    m_fontGlyph.Reset();
    m_dw.Reset();
    m_d2d.Reset();
}

void FinderListView::UpdateMarqueeSelection(float viewW) {
    float left = std::min(m_marqueeStartX, m_marqueeCurX);
    float right = std::max(m_marqueeStartX, m_marqueeCurX);
    float top = std::min(m_marqueeStartContentY, m_marqueeCurContentY);
    float bot = std::max(m_marqueeStartContentY, m_marqueeCurContentY);
    m_selectedRows.clear();
    const int count = ItemCount();
    for (int i = 0; i < count; i++) {
        D2D1_RECT_F r = RectForRow(i, viewW);
        if (r.right >= left && r.left <= right && r.bottom >= top && r.top <= bot) {
            m_selectedRows.insert(i);
        }
    }
}

void FinderListView::Paint(HDC targetDc) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    EnsureD2D();
    if (!m_d2d || !m_dw) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int pxW = std::max<int>(1, rc.right - rc.left);
    const int pxH = std::max<int>(1, rc.bottom - rc.top);
    const float viewW = macui::PxToDip(pxW, m_dpiScale);
    const float viewH = macui::PxToDip(pxH, m_dpiScale);
    ComputeColWidths(viewW);  // also follows the zoom and the kind of folder
    ClampScroll(viewW, viewH);

    HDC hdc = targetDc ? targetDc : GetDC(m_hwnd);
    if (!hdc) return;

    ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale, false);
    if (!rt) {
        if (!targetDc) ReleaseDC(m_hwnd, hdc);
        return;
    }

    if (m_surface.RenderTargetGen() != m_lastRtGen) {
        m_lastRtGen = m_surface.RenderTargetGen();
        m_iconCache.clear();
        m_packIconCache.clear();
        m_packIconFailed.clear();
        for (auto& kv : m_thumbCache) kv.second.bmp.Reset();
        m_brush.Reset();
    }

    if (!m_brush) {
        rt->CreateSolidColorBrush(macui::kCanvasD2D(), &m_brush);
    }
    ComPtr<ID2D1SolidColorBrush> br = m_brush;
    if (br) {
        const auto pal = macui::GetThemeSurfacePalette(m_theme);
        const bool isHg = (m_theme.backdropMode >= 2);
        const bool isTintHg = (m_theme.backdropMode == 3);
        const float ultraScale = m_theme.UltraScrimScale();
        const D2D1_COLOR_F canvasCol = ColorFromRef(pal.canvas, isTintHg ? 0.78f * ultraScale : (isHg ? 0.20f : 1.0f));
        const D2D1_COLOR_F hdrCol = ColorFromRef(pal.header, isTintHg ? 0.74f * ultraScale : (isHg ? 0.30f : 1.0f));
        const D2D1_COLOR_F hdrHotCol = ColorFromRef(pal.headerHot, isTintHg ? 0.80f * ultraScale : (isHg ? 0.42f : 1.0f));
        const D2D1_COLOR_F selFill = macui::GetThemeSelectionFillD2D(m_theme);
        const D2D1_COLOR_F accent = macui::GetThemeAccentD2D(m_theme, 1.0f);
        const D2D1_COLOR_F accentRim = macui::GetThemeAccentD2D(m_theme, 0.45f);
        const float hdrH = HeaderHeightDip();

        rt->Clear(canvasCol);

        const int count = ItemCount();
        if (count == 0) {
            const maci18n::UiLang lang = maci18n::GetUiLang();
            PCWSTR msg = m_loading
                ? maci18n::Pick(lang, L"Loading\u2026", L"Chargement\u2026", L"\u6b63\u5728\u52a0\u8f7d\u2026")
                : (!m_searchQuery.empty()
                    ? maci18n::Pick(lang, L"No matching items found", L"Aucun \u00e9l\u00e9ment correspondant", L"\u672a\u627e\u5230\u5339\u914d\u7684\u9879\u76ee")
                    : maci18n::Pick(lang, L"This folder is empty", L"Ce dossier est vide", L"\u6b64\u6587\u4ef6\u5939\u4e3a\u7a7a"));
            br->SetColor(macui::kTextMutedD2D());
            rt->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), m_fontEmpty.Get(),
                          D2D1::RectF(20.0f, hdrH, viewW - 20.0f, viewH), br.Get());
        } else if (IsDetails()) {
            // Virtualized Details rows
            rt->PushAxisAlignedClip(D2D1::RectF(0, hdrH, viewW, viewH), D2D1_ANTIALIAS_MODE_ALIASED);
            const float rh = DetailsRowHeightDip();
            const int firstRow = std::max(0, static_cast<int>(std::floor(m_scrollY / rh)));
            const int lastRow = std::min(count - 1, static_cast<int>(std::ceil((m_scrollY + (viewH - hdrH)) / rh)));
            const float rowRight = std::max(20.0f, viewW - kSbStripDip - 2.0f);
            const int iconPx = std::max(16, macui::DipToPx(m_detailsIconDip, m_dpiScale));

            for (int r = firstRow; r <= lastRow; r++) {
                const FinderItem* item = ItemAtRow(r);
                if (!item) continue;
                const float y = hdrH + static_cast<float>(r) * rh - m_scrollY;
                const bool isSel = (m_selectedRows.find(r) != m_selectedRows.end());
                const bool isHov = (r == m_hoverRow);
                if (isSel || isHov) {
                    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                        D2D1::RectF(4.0f, y + 1.5f, rowRight, y + rh - 1.5f), 6.0f, 6.0f);
                    br->SetColor(isSel ? selFill : macui::D2DColor(0xFFFFFF, 0.045f));
                    rt->FillRoundedRectangle(pill, br.Get());
                    if (isSel) {
                        br->SetColor(accentRim);
                        rt->DrawRoundedRectangle(pill, br.Get(), 0.75f);
                    }
                }

                // Icon
                float iconX = m_colLefts[0] + kPadX;
                float iconY = y + (rh - m_detailsIconDip) * 0.5f;
                ID2D1Bitmap* bmp = GetOrCreatePackIcon(rt, *item, iconPx);
                if (!bmp) bmp = GetOrCreateSysIcon(rt, item->iconIndex, iconPx, false);
                if (bmp) {
                    rt->DrawBitmap(bmp, D2D1::RectF(iconX, iconY, iconX + m_detailsIconDip, iconY + m_detailsIconDip),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }

                // Tag dot + Cloud sync badge next to name
                uint8_t tag = GetFileTag(item->fullPath);
                bool showCloud = m_showCloudBadges && (item->cloudState != CloudSyncState::None);
                float trailReserve = (tag != 0 ? 14.0f : 0.0f) + (showCloud ? 16.0f : 0.0f);
                float nameLeft = iconX + m_detailsIconDip + 8.0f;
                float nameRight = m_colLefts[0] + m_colWidths[0] - kPadX - trailReserve;
                if (nameRight > nameLeft + 4.0f) {
                    br->SetColor(item->isHidden ? macui::kTextSecondaryD2D() : macui::kTextPrimaryD2D());
                    rt->DrawTextW(item->name.c_str(), static_cast<UINT32>(item->name.size()),
                                  m_fontRow.Get(), D2D1::RectF(nameLeft, y, nameRight, y + rh), br.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    float rx = m_colLefts[0] + m_colWidths[0] - kPadX;
                    if (tag != 0) {
                        br->SetColor(ColorFromRef(GetTagColorRef(tag), 1.0f));
                        rt->FillEllipse(D2D1::Ellipse(
                            D2D1::Point2F(rx - 4.0f, y + rh * 0.5f), 3.8f, 3.8f), br.Get());
                        rx -= 14.0f;
                    }
                    if (showCloud && m_fontGlyph) {
                        WCHAR cg = (item->cloudState == CloudSyncState::CloudOnly) ? L'\uE753' : L'\uE73E';
                        br->SetColor(item->cloudState == CloudSyncState::CloudOnly
                                         ? macui::D2DColor(0x64D2FF, 0.90f)
                                         : macui::D2DColor(0x30D158, 0.90f));
                        rt->DrawTextW(&cg, 1, m_fontGlyph.Get(),
                                      D2D1::RectF(rx - 12.0f, y, rx, y + rh), br.Get());
                    }
                }

                // Columns 1..3
                std::wstring vals[3];
                if (m_schema == ColSchema::Search) {
                    vals[0] = item->extraColumn;
                    vals[1] = item->typeLabel;
                    vals[2] = (item->isDir && !item->folderSizeComputed) ? L"" : macui::FormatBytesZh(item->sizeBytes);
                } else if (m_schema == ColSchema::ThisPc) {
                    vals[0] = item->typeLabel;
                    vals[1] = item->sizeBytes > 0 ? macui::FormatBytesZh(item->sizeBytes) : L"";
                    vals[2] = item->extraColumn;
                } else if (m_schema == ColSchema::RecycleBin) {
                    vals[0] = item->extraColumn;
                    vals[1] = macui::FormatFileTimeZh(item->modifiedTime);
                    vals[2] = item->sizeBytes > 0 ? macui::FormatBytesZh(item->sizeBytes) : L"";
                } else {
                    bool hasTime = (item->modifiedTime.dwLowDateTime != 0 || item->modifiedTime.dwHighDateTime != 0);
                    vals[0] = (m_isArchive && !hasTime) ? L"" : macui::FormatFileTimeZh(item->modifiedTime);
                    vals[1] = item->typeLabel;
                    vals[2] = (item->isDir && !item->folderSizeComputed) ? L"" : macui::FormatBytesZh(item->sizeBytes);
                }

                br->SetColor(macui::kTextSecondaryD2D());
                for (int c = 1; c < 4; c++) {
                    const std::wstring& v = vals[c - 1];
                    if (v.empty()) continue;
                    float cl = m_colLefts[c] + kPadX;
                    float cr = m_colLefts[c] + m_colWidths[c] - kPadX;
                    if (cr <= cl + 4.0f) continue;
                    IDWriteTextFormat* fmt = m_colRightAlign[c] ? m_fontRowRight.Get() : m_fontRow.Get();
                    rt->DrawTextW(v.c_str(), static_cast<UINT32>(v.size()), fmt,
                                  D2D1::RectF(cl, y, cr, y + rh), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            rt->PopAxisAlignedClip();
        } else {
            // Virtualized Grid tiles
            const int cols = GridCols(viewW);
            const float cw = GridCellWidthDip(viewW);
            const float ch = GridCellHeightDip();
            const int firstR = std::max(0, static_cast<int>(std::floor((m_scrollY - kGridPadY) / ch)));
            const int lastR = std::max(0, static_cast<int>(std::ceil((m_scrollY + viewH - kGridPadY) / ch)));
            const int firstIdx = std::max(0, firstR * cols);
            const int lastIdx = std::min(count - 1, (lastR + 1) * cols - 1);
            const int iconPx = std::clamp(macui::DipToPx(m_gridTileDip * 0.72f, m_dpiScale), 32, 192);

            for (int i = firstIdx; i <= lastIdx; i++) {
                const FinderItem* item = ItemAtRow(i);
                if (!item) continue;
                const int r = i / cols;
                const int c = i % cols;
                const float x = kGridPadX + static_cast<float>(c) * cw;
                const float y = kGridPadY + static_cast<float>(r) * ch - m_scrollY;
                D2D1_RECT_F card = D2D1::RectF(x + 3.0f, y + 3.0f, x + cw - 3.0f, y + ch - 3.0f);
                const bool isSel = (m_selectedRows.find(i) != m_selectedRows.end());
                const bool isHov = (i == m_hoverRow);
                if (isSel || isHov) {
                    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(card, 10.0f, 10.0f);
                    br->SetColor(isSel ? selFill : macui::D2DColor(0xFFFFFF, 0.055f));
                    rt->FillRoundedRectangle(rr, br.Get());
                    if (isSel) {
                        br->SetColor(accentRim);
                        rt->DrawRoundedRectangle(rr, br.Get(), 1.0f);
                    }
                }

                const float thumbBoxW = std::min(m_gridTileDip, (card.right - card.left) - 10.0f);
                const float thumbBoxH = m_gridTileDip;
                const float bx = (card.left + card.right - thumbBoxW) * 0.5f;
                const float by = card.top + 6.0f;
                D2D1_RECT_F thumbBox = D2D1::RectF(bx, by, bx + thumbBoxW, by + thumbBoxH);

                if (ID2D1Bitmap* tb = GetThumbBitmap(rt, *item)) {
                    D2D1_SIZE_F sz = tb->GetSize();
                    if (sz.width > 0 && sz.height > 0) {
                        float scale = std::min(thumbBoxW / sz.width, thumbBoxH / sz.height);
                        float dw = sz.width * scale;
                        float dh = sz.height * scale;
                        float dx = bx + (thumbBoxW - dw) * 0.5f;
                        float dy = by + (thumbBoxH - dh) * 0.5f;
                        D2D1_RECT_F dst = D2D1::RectF(dx, dy, dx + dw, dy + dh);
                        ComPtr<ID2D1RoundedRectangleGeometry> geo;
                        if (SUCCEEDED(m_d2d->CreateRoundedRectangleGeometry(
                                D2D1::RoundedRect(dst, 7.0f, 7.0f), &geo)) && geo) {
                            rt->PushLayer(D2D1::LayerParameters(dst, geo.Get()), nullptr);
                            rt->DrawBitmap(tb, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            rt->PopLayer();
                        } else {
                            rt->DrawBitmap(tb, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        }
                    }
                } else {
                    ID2D1Bitmap* ic = GetOrCreatePackIcon(rt, *item, iconPx);
                    if (!ic) ic = GetOrCreateSysIcon(rt, item->iconIndex, iconPx, true);
                    if (ic) {
                        float isz = std::min(thumbBoxW * 0.72f, thumbBoxH * 0.72f);
                        float dx = bx + (thumbBoxW - isz) * 0.5f;
                        float dy = by + (thumbBoxH - isz) * 0.5f;
                        rt->DrawBitmap(ic, D2D1::RectF(dx, dy, dx + isz, dy + isz),
                                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    }
                }

                uint8_t tag = GetFileTag(item->fullPath);
                if (tag != 0) {
                    br->SetColor(ColorFromRef(GetTagColorRef(tag), 1.0f));
                    rt->FillEllipse(D2D1::Ellipse(
                        D2D1::Point2F(card.right - 10.0f, card.top + 10.0f), 4.5f, 4.5f), br.Get());
                }
                if (m_showCloudBadges && item->cloudState != CloudSyncState::None && m_fontGlyph) {
                    D2D1_RECT_F badgeR = D2D1::RectF(card.left + 6.0f, card.top + 6.0f, card.left + 22.0f, card.top + 22.0f);
                    br->SetColor(macui::D2DColor(0x10131A, 0.72f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(card.left + 14.0f, card.top + 14.0f), 8.0f, 8.0f), br.Get());
                    WCHAR cg = (item->cloudState == CloudSyncState::CloudOnly) ? L'\uE753' : L'\uE73E';
                    br->SetColor(item->cloudState == CloudSyncState::CloudOnly
                                     ? macui::D2DColor(0x64D2FF, 0.96f)
                                     : macui::D2DColor(0x30D158, 0.96f));
                    rt->DrawTextW(&cg, 1, m_fontGlyph.Get(), badgeR, br.Get());
                }

                D2D1_RECT_F lblRc = D2D1::RectF(card.left + 4.0f, thumbBox.bottom + 3.0f,
                                                card.right - 4.0f, card.bottom - 2.0f);
                br->SetColor(item->isHidden ? macui::kTextSecondaryD2D() : macui::kTextPrimaryD2D());
                rt->DrawTextW(item->name.c_str(), static_cast<UINT32>(item->name.size()),
                              m_fontGridLabel.Get(), lblRc, br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        // Rubber-band marquee lasso
        if (m_marqueeActive) {
            float l = std::min(m_marqueeStartX, m_marqueeCurX);
            float r = std::max(m_marqueeStartX, m_marqueeCurX);
            float t = hdrH + std::min(m_marqueeStartContentY, m_marqueeCurContentY) - m_scrollY;
            float b = hdrH + std::max(m_marqueeStartContentY, m_marqueeCurContentY) - m_scrollY;
            D2D1_RECT_F mr = D2D1::RectF(l, t, r, b);
            br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.16f));
            rt->FillRectangle(mr, br.Get());
            br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.65f));
            rt->DrawRectangle(mr, br.Get(), 1.0f);
        }

        // Sticky Details header
        if (IsDetails()) {
            br->SetColor(hdrCol);
            rt->FillRectangle(D2D1::RectF(0, 0, viewW, hdrH), br.Get());
            for (int c = 0; c < 4; c++) {
                float cl = m_colLefts[c];
                float cr = cl + m_colWidths[c];
                if (cr <= cl) continue;  // dropped (narrow window)
                if (c == m_hoverCol) {
                    br->SetColor(hdrHotCol);
                    rt->FillRectangle(D2D1::RectF(cl, 0, cr, hdrH), br.Get());
                }
                const bool isSorted = (c == m_sortCol);
                float tl = cl + kPadX;
                float tr = cr - kPadX - (isSorted ? 14.0f : 0.0f);
                m_fontHdr->SetTextAlignment(m_colRightAlign[c] ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                               : DWRITE_TEXT_ALIGNMENT_LEADING);
                br->SetColor(isSorted ? macui::D2DColor(0xF2F5FC, 0.96f) : macui::D2DColor(0xB4BCCB, 0.88f));
                rt->DrawTextW(m_colTitles[c].c_str(), static_cast<UINT32>(m_colTitles[c].size()),
                              m_fontHdr.Get(), D2D1::RectF(tl, 0, std::max(tl + 4.0f, tr), hdrH),
                              br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                if (isSorted) {
                    WCHAR arrow = m_sortAsc ? L'\uE70E' : L'\uE70D';
                    D2D1_RECT_F ar = m_colRightAlign[c]
                        ? D2D1::RectF(cr - kPadX - 11.0f, 0, cr - kPadX + 2.0f, hdrH)
                        : D2D1::RectF(cr - kPadX - 12.0f, 0, cr - kPadX, hdrH);
                    br->SetColor(accent);
                    rt->DrawTextW(&arrow, 1, m_fontGlyph.Get(), ar, br.Get());
                }
            }
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.065f));
            rt->DrawLine(D2D1::Point2F(0.0f, hdrH - 0.5f), D2D1::Point2F(viewW, hdrH - 0.5f), br.Get(), 1.0f);
        }

        // Built-in thin macOS overlay scrollbar inside the same atomic blit
        ScrollbarMetrics sm = ComputeScrollbarMetrics(viewW, viewH);
        if (sm.valid) {
            float alpha = m_draggingSb ? 0.58f : (m_hoverSb ? 0.42f : 0.24f);
            br->SetColor(macui::D2DColor(0xFFFFFF, alpha));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(viewW - 6.5f, sm.thumbY, viewW - 2.0f, sm.thumbY + sm.thumbH),
                    2.25f, 2.25f),
                br.Get());
        }
        m_autoScroll.DrawIndicator(rt, br.Get(), macui::GetEffectiveAccentRgb(m_theme));
    }

    if (!m_surface.EndAndBlit(hdc)) {
        m_surface.Release();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (!targetDc) ReleaseDC(m_hwnd, hdc);
}

void FinderListView::Invalidate() {
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK FinderListView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<FinderListView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<FinderListView*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT FinderListView::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            m_autoScroll.Stop(m_hwnd);
            StopScrollTimer();
            m_scrollPacer.Shutdown();
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, macui::kTextPrimaryRef);
            const auto pal = macui::GetThemeSurfacePalette(m_theme);
            SetBkColor(hdc, pal.surface);
            if (!m_renameBgBrush) m_renameBgBrush = CreateSolidBrush(pal.surface);
            return reinterpret_cast<LRESULT>(m_renameBgBrush);
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_SIZE: {
            CancelInlineRename();
            float vw = macui::PxToDip(std::max<int>(1, LOWORD(lParam)), m_dpiScale);
            float vh = macui::PxToDip(std::max<int>(1, HIWORD(lParam)), m_dpiScale);
            ComputeColWidths(vw);
            ClampScroll(vw, vh);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            ScheduleVisibleRangeNotify();
            return 0;
        }
        case WM_APP_LV_SCROLL_TICK: {
            if (!m_scrollTimerRunning) {
                m_scrollPacer.AckTick();
                return 0;
            }
            if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            float dtSec = (m_lastScrollQpc.QuadPart > 0 && m_qpcFreq.QuadPart > 0)
                ? static_cast<float>(now.QuadPart - m_lastScrollQpc.QuadPart) / static_cast<float>(m_qpcFreq.QuadPart)
                : (1.0f / 60.0f);
            m_lastScrollQpc = now;
            dtSec = std::clamp(dtSec, 0.001f, 0.050f);

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            if (m_autoScroll.active) {
                if (m_autoScroll.Step(m_hwnd, m_dpiScale, dtSec, m_scrollY, m_targetScrollY, MaxScrollY(vw, vh))) {
                    ScheduleVisibleRangeNotify();
                }
                Paint();
                m_scrollPacer.AckTick();
                return 0;
            }
            float diff = m_targetScrollY - m_scrollY;
            if (std::fabs(diff) <= 0.35f) {
                m_scrollY = m_targetScrollY;
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
            } else {
                float alpha = 1.0f - std::exp(-kScrollDecay * dtSec);
                m_scrollY += diff * alpha;
            }
            ClampScroll(vw, vh);
            Paint();
            m_scrollPacer.AckTick();
            return 0;
        }
        case WM_TIMER:
            if (wParam == kVisNotifyTimerId) {
                KillTimer(m_hwnd, kVisNotifyTimerId);
                if (m_cb.onVisibleRangeChanged) m_cb.onVisibleRangeChanged();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
            }
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if ((GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0) {
                if (m_cb.onAdjustZoom) m_cb.onAdjustZoom(delta);
                return 0;
            }
            CancelInlineRename();
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float stepDip = IsDetails() ? (DetailsRowHeightDip() * 3.0f) : (GridCellHeightDip() * 0.75f);
            float step = -static_cast<float>(delta) / 120.0f * stepDip;
            const bool wasRunning = m_scrollTimerRunning;
            m_targetScrollY = std::clamp(m_targetScrollY + step, 0.0f, MaxScrollY(vw, vh));
            StartScrollTimer();
            ScheduleVisibleRangeNotify();
            if (!wasRunning) {
                float initDt = 1.0f / static_cast<float>(macui::GetMonitorRefreshHz(m_hwnd));
                float alpha = 1.0f - std::exp(-kScrollDecay * initDt);
                m_scrollY += (m_targetScrollY - m_scrollY) * alpha;
                ClampScroll(vw, vh);
                Paint();
            }
            return 0;
        }
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            POINT pt{};
            DragQueryPoint(hDrop, &pt);
            if (m_cb.onDropFiles) m_cb.onDropFiles(hDrop, pt);
            else DragFinish(hDrop);
            return 0;
        }
        case WM_MBUTTONDOWN: {
            CancelInlineRename();
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
                return 0;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_autoScroll.Begin(m_hwnd, dipX, dipY, MaxScrollY(vw, vh))) {
                StartScrollTimer();
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            if (m_autoScroll.OnMiddleUp(m_hwnd)) {
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
                return 0;
            }
            break;
        }
        case WM_KILLFOCUS: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
            }
            break;
        }
        case WM_MOUSEMOVE: {
            if (m_autoScroll.active) {
                m_autoScroll.UpdateCursor(m_hwnd, m_dpiScale);
                return 0;
            }
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);

            if (m_draggingSb) {
                POINT livePt{};
                GetCursorPos(&livePt);
                ScreenToClient(m_hwnd, &livePt);
                float yDip = macui::PxToDip(livePt.y, m_dpiScale);
                ScrollbarMetrics sm = ComputeScrollbarMetrics(vw, vh);
                if (sm.valid) {
                    float travel = std::max(1.0f, sm.trackH - sm.thumbH);
                    float ratio = std::clamp((yDip - m_sbDragOffsetDip - sm.topY) / travel, 0.0f, 1.0f);
                    m_scrollY = m_targetScrollY = ratio * sm.maxScroll;
                    StopScrollTimer();
                    Paint();
                }
                return 0;
            }

            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);

            if (m_resizeCol >= 0 && m_resizeCol < 4) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                float nw = std::max(48.0f, m_resizeStartWidth + (dipX - m_resizeStartDipX));
                m_colBaseWidths[m_resizeCol] = nw;
                ComputeColWidths(vw);
                Paint();
                return 0;
            }

            if (m_dragCandidate) {
                int dx = std::abs(GET_X_LPARAM(lParam) - m_dragDownPx.x);
                int dy = std::abs(GET_Y_LPARAM(lParam) - m_dragDownPx.y);
                if (dx >= 5 || dy >= 5) {
                    m_dragCandidate = false;
                    m_dragCollapseOnUp = false;
                    ReleaseCapture();
                    if (m_cb.onBeginDrag) m_cb.onBeginDrag();
                }
                return 0;
            }

            if (m_marqueeActive) {
                m_marqueeCurX = dipX;
                m_marqueeCurContentY = (dipY - HeaderHeightDip()) + m_scrollY;
                UpdateMarqueeSelection(vw);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }

            int divCol = HitTestHeaderDivider(dipX, dipY);
            ScrollbarMetrics sm = ComputeScrollbarMetrics(vw, vh);
            bool overSb = sm.valid && dipX >= vw - kSbStripDip - 4.0f && dipY >= HeaderHeightDip();
            int hovCol = (divCol < 0 && !overSb) ? HitTestHeaderCol(dipX, dipY) : -1;
            int hovRow = (!overSb && dipY >= HeaderHeightDip()) ? HitTestRowDip(dipX, dipY, vw, vh) : -1;

            if (divCol >= 0) SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            else if (hovCol >= 0) SetCursor(LoadCursorW(nullptr, IDC_HAND));
            else SetCursor(LoadCursorW(nullptr, IDC_ARROW));

            if (overSb != m_hoverSb || hovCol != m_hoverCol || hovRow != m_hoverRow) {
                m_hoverSb = overSb;
                m_hoverCol = hovCol;
                m_hoverRow = hovRow;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverRow != -1 || m_hoverCol != -1 || m_hoverSb) {
                m_hoverRow = -1;
                m_hoverCol = -1;
                m_hoverSb = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
                return 0;
            }
            if (m_renameEdit) CommitInlineRename();
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);

            // Header divider resize
            int divCol = HitTestHeaderDivider(dipX, dipY);
            if (divCol >= 0) {
                m_resizeCol = divCol;
                m_resizeStartDipX = dipX;
                m_resizeStartWidth = m_colWidths[divCol];
                SetCapture(m_hwnd);
                return 0;
            }
            // Header click sort
            int hCol = HitTestHeaderCol(dipX, dipY);
            if (hCol >= 0) {
                if (m_cb.onColumnClick) m_cb.onColumnClick(hCol);
                return 0;
            }
            // Scrollbar thumb drag / track jump
            ScrollbarMetrics sm = ComputeScrollbarMetrics(vw, vh);
            if (sm.valid && dipX >= vw - kSbStripDip - 4.0f && dipY >= HeaderHeightDip()) {
                if (dipY >= sm.thumbY && dipY <= sm.thumbY + sm.thumbH) {
                    m_sbDragOffsetDip = dipY - sm.thumbY;
                } else {
                    m_sbDragOffsetDip = sm.thumbH * 0.5f;
                    float travel = std::max(1.0f, sm.trackH - sm.thumbH);
                    float ratio = std::clamp((dipY - m_sbDragOffsetDip - sm.topY) / travel, 0.0f, 1.0f);
                    m_scrollY = m_targetScrollY = ratio * sm.maxScroll;
                    StopScrollTimer();
                    ScheduleVisibleRangeNotify();
                }
                m_draggingSb = true;
                SetCapture(m_hwnd);
                Paint();
                return 0;
            }

            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            int row = HitTestRowDip(dipX, dipY, vw, vh);
            if (row >= 0) {
                const bool wasSel = (m_selectedRows.find(row) != m_selectedRows.end());
                m_dragCollapseOnUp = false;
                if (shift && m_anchorRow >= 0) {
                    SelectRange(m_anchorRow, row, ctrl);
                    m_focusRow = row;
                    NotifySelectionChanged();
                } else if (ctrl) {
                    if (wasSel) m_selectedRows.erase(row);
                    else m_selectedRows.insert(row);
                    m_anchorRow = row;
                    m_focusRow = row;
                    NotifySelectionChanged();
                } else if (wasSel && m_selectedRows.size() > 1) {
                    // Defer collapsing multi-selection so dragging moves all selected items.
                    m_dragCollapseOnUp = true;
                    m_focusRow = row;
                } else {
                    m_selectedRows.clear();
                    m_selectedRows.insert(row);
                    m_anchorRow = row;
                    m_focusRow = row;
                    NotifySelectionChanged();
                }
                m_dragCandidate = true;
                m_dragRow = row;
                m_dragDownPx = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else {
                if (!ctrl && !shift && !m_selectedRows.empty()) {
                    m_selectedRows.clear();
                    NotifySelectionChanged();
                }
                m_marqueeActive = true;
                m_marqueeStartX = m_marqueeCurX = dipX;
                m_marqueeStartContentY = m_marqueeCurContentY = (dipY - HeaderHeightDip()) + m_scrollY;
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (m_resizeCol >= 0) {
                m_resizeCol = -1;
                ReleaseCapture();
            }
            if (m_draggingSb) {
                m_draggingSb = false;
                ReleaseCapture();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                ScheduleVisibleRangeNotify();
                if (m_onDragEnd) m_onDragEnd();
            }
            if (m_dragCandidate) {
                m_dragCandidate = false;
                ReleaseCapture();
                if (m_dragCollapseOnUp && m_dragRow >= 0) {
                    m_selectedRows.clear();
                    m_selectedRows.insert(m_dragRow);
                    m_anchorRow = m_focusRow = m_dragRow;
                    NotifySelectionChanged();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                m_dragCollapseOnUp = false;
            }
            if (m_marqueeActive) {
                m_marqueeActive = false;
                ReleaseCapture();
                NotifySelectionChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            m_resizeCol = -1;
            m_dragCandidate = false;
            m_dragCollapseOnUp = false;
            if (m_marqueeActive) {
                m_marqueeActive = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            if (m_draggingSb) {
                m_draggingSb = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                ScheduleVisibleRangeNotify();
                if (m_onDragEnd) m_onDragEnd();
            }
            return 0;
        case WM_LBUTTONDBLCLK: {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int row = HitTestRowDip(dipX, dipY, vw, vh);
            if (row >= 0) {
                if (const FinderItem* it = ItemAtRow(row)) {
                    if (m_cb.onOpenItem) m_cb.onOpenItem(*it);
                }
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (m_renameEdit) CommitInlineRename();
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int row = HitTestRowDip(dipX, dipY, vw, vh);
            if (row >= 0) {
                if (m_selectedRows.find(row) == m_selectedRows.end()) {
                    m_selectedRows.clear();
                    m_selectedRows.insert(row);
                    m_anchorRow = m_focusRow = row;
                    NotifySelectionChanged();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            } else if (!m_selectedRows.empty()) {
                m_selectedRows.clear();
                NotifySelectionChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            if (m_cb.onContextMenu) {
                POINT sp{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(m_hwnd, &sp);
                m_cb.onContextMenu(sp, row >= 0);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE && m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                ScheduleVisibleRangeNotify();
                Paint();
                return 0;
            }
            if (m_renameEdit) return 0;
            const int count = ItemCount();
            if (count == 0) return 0;
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float vh = macui::PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            int cols = IsDetails() ? 1 : GridCols(vw);
            float bodyH = std::max(28.0f, vh - HeaderHeightDip());
            float rowStepH = IsDetails() ? DetailsRowHeightDip() : GridCellHeightDip();
            int pageRows = std::max(1, static_cast<int>(bodyH / rowStepH) - 1);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

            int next = (m_focusRow < 0) ? 0 : m_focusRow;
            bool nav = true;
            switch (wParam) {
                case VK_UP: next = std::max(0, next - cols); break;
                case VK_DOWN: next = std::min(count - 1, next + cols); break;
                case VK_LEFT: next = IsDetails() ? next : std::max(0, next - 1); break;
                case VK_RIGHT: next = IsDetails() ? next : std::min(count - 1, next + 1); break;
                case VK_PRIOR: next = std::max(0, next - pageRows * cols); break;
                case VK_NEXT: next = std::min(count - 1, next + pageRows * cols); break;
                case VK_HOME: next = 0; break;
                case VK_END: next = count - 1; break;
                case VK_SPACE:
                    if (m_cb.onRequestQuickLook) m_cb.onRequestQuickLook();
                    return 0;
                case VK_RETURN:
                    if (const FinderItem* it = ItemAtRow(m_focusRow)) {
                        if (m_cb.onOpenItem) m_cb.onOpenItem(*it);
                    }
                    return 0;
                case VK_F2:
                    if (m_focusRow >= 0) BeginInlineRename(m_focusRow);
                    return 0;
                default: nav = false; break;
            }
            if (nav) {
                if (shift && m_anchorRow >= 0) {
                    SelectRange(m_anchorRow, next, false);
                } else {
                    m_selectedRows.clear();
                    m_selectedRows.insert(next);
                    m_anchorRow = next;
                }
                m_focusRow = next;
                EnsureRowVisible(next, false);
                NotifySelectionChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        }
        case WM_CHAR: {
            if (m_renameEdit) return 0;
            wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch < 32 || (GetKeyState(VK_CONTROL) & 0x8000) != 0 ||
                (GetKeyState(VK_MENU) & 0x8000) != 0) {
                return 0;
            }
            ULONGLONG now = GetTickCount64();
            if (now - m_typeAheadTick > 800) m_typeAhead.clear();
            m_typeAheadTick = now;
            m_typeAhead.push_back(static_cast<wchar_t>(std::towlower(ch)));

            const int count = ItemCount();
            for (int i = 0; i < count; i++) {
                if (const FinderItem* it = ItemAtRow(i)) {
                    if (it->name.size() >= m_typeAhead.size() &&
                        _wcsnicmp(it->name.c_str(), m_typeAhead.c_str(), m_typeAhead.size()) == 0) {
                        SelectSingleRow(i, true, false);
                        break;
                    }
                }
            }
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
