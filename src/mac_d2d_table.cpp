#include "mac_d2d_table.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace macui {
namespace {

constexpr PCWSTR kTableClass = L"MacUI_D2DTableView";
constexpr UINT WM_APP_TBL_SCROLL_TICK = WM_APP + 52;
constexpr float kScrollDecay = 20.0f;
constexpr float kHeaderDip = 30.0f;
constexpr float kRowDip = 26.0f;
constexpr float kSbStripDip = 10.0f;
constexpr float kPadX = 10.0f;
constexpr float kIconDip = 16.0f;

D2D1_COLOR_F ColorFromRef(COLORREF c, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, alpha);
}

}  // namespace

D2DTableView::~D2DTableView() {
    StopScrollTimer();
    m_scrollPacer.Shutdown();
    DiscardD2D();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool D2DTableView::Create(HWND parent, const D2DTableCallbacks& cb) {
    m_parent = parent;
    m_cb = cb;
    m_dpiScale = GetWindowDpiScale(parent);
    m_theme = LoadGradientTheme();
    QueryPerformanceFrequency(&m_qpcFreq);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kTableClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            s_registered = true;
        }
    }

    m_hwnd = CreateWindowExW(
        0, kTableClass, L"",
        WS_CHILD | WS_TABSTOP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100,
        parent, nullptr, hInst, this);
    if (!m_hwnd) return false;

    InstallResizeBorderPassThrough(m_hwnd, parent);
    return true;
}

void D2DTableView::SetBounds(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, w), std::max(1, h),
                 SWP_NOZORDER | SWP_NOACTIVATE);
    float viewW = PxToDip(std::max(1, w), m_dpiScale);
    float viewH = PxToDip(std::max(1, h), m_dpiScale);
    if (std::fabs(viewW - m_lastLayoutW) > 0.5f) {
        ComputeColWidths(viewW);
    }
    ClampScroll(viewH);
    if (IsWindowVisible(m_hwnd)) Paint();
}

void D2DTableView::SetVisible(bool visible) {
    if (!m_hwnd) return;
    if (!visible) {
        m_autoScroll.Stop(m_hwnd);
        StopScrollTimer();
    }
    ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ComputeColWidths(PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale));
        ClampScroll(PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void D2DTableView::SetTheme(const GradientTheme& theme) {
    m_theme = theme;
    Invalidate();
}

void D2DTableView::SetDpiScale(float dpiScale) {
    if (dpiScale <= 0.0f || std::fabs(dpiScale - m_dpiScale) < 0.001f) return;
    m_dpiScale = dpiScale;
    DiscardD2D();
    m_lastLayoutW = 0.0f;
    Invalidate();
}

void D2DTableView::SetSystemIcons(IImageList* smallIcons) {
    m_smallIcons = smallIcons;
    m_iconCache.clear();
    m_iconFailed.clear();
    Invalidate();
}

void D2DTableView::SetColumns(const std::vector<D2DTableColumn>& cols) {
    m_cols = cols;
    m_lastLayoutW = 0.0f;
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ComputeColWidths(PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale));
        Invalidate();
    }
}

void D2DTableView::UpdateColumnTitles(const std::vector<std::wstring>& titles) {
    for (size_t i = 0; i < m_cols.size() && i < titles.size(); i++) {
        m_cols[i].title = titles[i];
    }
    Invalidate();
}

void D2DTableView::SetSortIndicator(int col, bool asc) {
    m_sortCol = col;
    m_sortAsc = asc;
    Invalidate();
}

void D2DTableView::SetSelectedRow(int row, bool ensureVisible) {
    const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
    if (row < 0 || row >= count) row = -1;
    m_selectedRow = row;
    if (ensureVisible && row >= 0) {
        EnsureRowVisible(row);
    }
    Invalidate();
}

void D2DTableView::RefreshData(bool resetScroll) {
    if (!m_hwnd) return;
    const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
    if (m_selectedRow >= count) m_selectedRow = (count > 0) ? (count - 1) : -1;
    if (resetScroll) {
        m_autoScroll.Stop(m_hwnd);
        m_scrollY = m_targetScrollY = 0.0f;
        StopScrollTimer();
    } else {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ClampScroll(PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale));
    }
    if (IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void D2DTableView::Invalidate() {
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void D2DTableView::EnsureD2D() {
    if (!m_d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    }
    if (!m_dw) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    }
    if (m_dw && !m_fontHdr) {
        m_dw->CreateTextFormat(kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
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
        m_dw->CreateTextFormat(kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.0f, L"", &m_fontCellLeft);
        if (m_fontCellLeft) {
            m_fontCellLeft->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontCellLeft->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_fontCellLeft->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontCellLeft.Get(), &ell))) {
                m_fontCellLeft->SetTrimming(&tr, ell.Get());
            }
        }
        m_dw->CreateTextFormat(kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.0f, L"", &m_fontCellRight);
        if (m_fontCellRight) {
            m_fontCellRight->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontCellRight->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_fontCellRight->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dw->CreateEllipsisTrimmingSign(m_fontCellRight.Get(), &ell))) {
                m_fontCellRight->SetTrimming(&tr, ell.Get());
            }
        }
        m_dw->CreateTextFormat(kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               8.5f, L"", &m_fontGlyph);
        if (m_fontGlyph) {
            m_fontGlyph->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
}

void D2DTableView::DiscardD2D() {
    m_iconCache.clear();
    m_surface.Release();
    m_lastRtGen = 0;
    m_fontHdr.Reset();
    m_fontCellLeft.Reset();
    m_fontCellRight.Reset();
    m_fontGlyph.Reset();
    m_dw.Reset();
    m_d2d.Reset();
}

void D2DTableView::ComputeColWidths(float viewW) {
    m_lastLayoutW = viewW;
    const size_t n = m_cols.size();
    m_colWidths.assign(n, 0.0f);
    m_colLefts.assign(n, 0.0f);
    if (n == 0) return;

    const float avail = std::max(80.0f, viewW - kSbStripDip - 4.0f);
    float fixedSum = 0.0f;
    int flexIdx = -1;
    for (size_t i = 0; i < n; i++) {
        if (m_cols[i].flex && flexIdx < 0) {
            flexIdx = static_cast<int>(i);
        } else {
            m_colWidths[i] = std::max(m_cols[i].minWidthDip, m_cols[i].widthDip);
            fixedSum += m_colWidths[i];
        }
    }
    if (flexIdx < 0) flexIdx = 0;

    float flexMin = std::max(m_cols[flexIdx].minWidthDip, 100.0f);
    if (fixedSum + flexMin > avail && fixedSum > 0.0f) {
        float budget = std::max(60.0f, avail - flexMin);
        float scale = budget / fixedSum;
        fixedSum = 0.0f;
        for (size_t i = 0; i < n; i++) {
            if (static_cast<int>(i) == flexIdx) continue;
            m_colWidths[i] = std::max(36.0f, m_colWidths[i] * scale);
            fixedSum += m_colWidths[i];
        }
    }
    m_colWidths[flexIdx] = std::max(flexMin, avail - fixedSum);

    float x = 2.0f;
    for (size_t i = 0; i < n; i++) {
        m_colLefts[i] = x;
        x += m_colWidths[i];
    }
}

float D2DTableView::MaxScrollY(float viewH) const {
    const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
    const float contentH = static_cast<float>(count) * kRowDip + 8.0f;
    const float bodyH = std::max(1.0f, viewH - kHeaderDip);
    return std::max(0.0f, contentH - bodyH);
}

void D2DTableView::ClampScroll(float viewH) {
    float maxS = MaxScrollY(viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxS);
    m_targetScrollY = std::clamp(m_targetScrollY, 0.0f, maxS);
}

D2DTableView::ScrollbarMetrics D2DTableView::ComputeScrollbarMetrics(float viewH) const {
    ScrollbarMetrics sm;
    const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
    const float contentH = static_cast<float>(count) * kRowDip + 8.0f;
    const float bodyH = std::max(1.0f, viewH - kHeaderDip);
    const float maxS = std::max(0.0f, contentH - bodyH);
    if (maxS <= 0.5f) return sm;

    const float topY = kHeaderDip + 4.0f;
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

void D2DTableView::EnsureRowVisible(int row) {
    if (!m_hwnd || row < 0) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
    const float bodyH = std::max(1.0f, viewH - kHeaderDip);
    const float rowTop = static_cast<float>(row) * kRowDip;
    const float rowBot = rowTop + kRowDip;
    if (rowTop < m_scrollY) {
        m_scrollY = m_targetScrollY = rowTop;
    } else if (rowBot > m_scrollY + bodyH - 4.0f) {
        m_scrollY = m_targetScrollY = rowBot - bodyH + 4.0f;
    }
    ClampScroll(viewH);
}

int D2DTableView::HitTestRow(float dipY, float viewH) const {
    if (dipY < kHeaderDip || dipY > viewH) return -1;
    const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
    const float contentY = (dipY - kHeaderDip) + m_scrollY;
    if (contentY < 0.0f) return -1;
    int row = static_cast<int>(contentY / kRowDip);
    return (row >= 0 && row < count) ? row : -1;
}

int D2DTableView::HitTestHeaderCol(float dipX, float dipY) const {
    if (dipY < 0.0f || dipY > kHeaderDip) return -1;
    for (size_t i = 0; i < m_cols.size(); i++) {
        if (dipX >= m_colLefts[i] && dipX < m_colLefts[i] + m_colWidths[i]) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int D2DTableView::HitTestHeaderDivider(float dipX, float dipY) const {
    if (dipY < 0.0f || dipY > kHeaderDip) return -1;
    for (size_t i = 0; i + 1 < m_cols.size(); i++) {
        float divX = m_colLefts[i] + m_colWidths[i];
        if (std::fabs(dipX - divX) <= 4.0f) return static_cast<int>(i);
    }
    return -1;
}

ID2D1Bitmap* D2DTableView::GetOrCreateIconBitmap(ID2D1DCRenderTarget* rt, int sysIconIdx) {
    if (!rt || !m_smallIcons || sysIconIdx < 0) return nullptr;
    if (auto it = m_iconCache.find(sysIconIdx); it != m_iconCache.end()) {
        return it->second.Get();
    }
    if (m_iconFailed.find(sysIconIdx) != m_iconFailed.end()) return nullptr;

    const int iconPx = std::max(16, DipToPx(kIconDip, m_dpiScale));
    std::vector<uint8_t> bgra;
    if (!ExtractImageListIconBgra(m_smallIcons, sysIconIdx, iconPx, bgra)) {
        m_iconFailed[sysIconIdx] = true;
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(iconPx), static_cast<UINT32>(iconPx)),
            bgra.data(),
            static_cast<UINT32>(iconPx * 4),
            D2D1::BitmapProperties(D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            &bmp)) || !bmp) {
        m_iconFailed[sysIconIdx] = true;
        return nullptr;
    }
    if (m_iconCache.size() > 512) m_iconCache.clear();
    ID2D1Bitmap* raw = bmp.Get();
    m_iconCache[sysIconIdx] = std::move(bmp);
    return raw;
}

void D2DTableView::StartScrollTimer() {
    if (m_hwnd && !m_scrollTimerRunning) {
        if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
        QueryPerformanceCounter(&m_lastScrollQpc);
        m_scrollTimerRunning = true;
        m_scrollPacer.Start(m_hwnd, WM_APP_TBL_SCROLL_TICK);
    }
}

void D2DTableView::StopScrollTimer() {
    if (m_scrollTimerRunning) {
        m_scrollTimerRunning = false;
        m_scrollPacer.Stop();
    }
}

void D2DTableView::Paint(HDC targetDc) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    EnsureD2D();
    if (!m_d2d || !m_dw) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int pxW = std::max<int>(1, rc.right - rc.left);
    const int pxH = std::max<int>(1, rc.bottom - rc.top);
    const float viewW = PxToDip(pxW, m_dpiScale);
    const float viewH = PxToDip(pxH, m_dpiScale);
    if (std::fabs(viewW - m_lastLayoutW) > 0.5f || m_colWidths.size() != m_cols.size()) {
        ComputeColWidths(viewW);
    }
    ClampScroll(viewH);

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
        m_brush.Reset();
    }

    if (!m_brush) {
        rt->CreateSolidColorBrush(kCanvasD2D(), &m_brush);
    }
    ComPtr<ID2D1SolidColorBrush> br = m_brush;
    if (br) {
        const auto pal = GetThemeSurfacePalette(m_theme);
        const bool isHg = (m_theme.backdropMode >= 2);
        const bool isTintHg = (m_theme.backdropMode == 3);
        const float ugScale = isTintHg ? m_theme.UltraScrimScale() : 1.0f;
        const D2D1_COLOR_F canvasCol = ColorFromRef(pal.canvas, isTintHg ? 0.68f * ugScale : (isHg ? 0.20f : 1.0f));
        const D2D1_COLOR_F hdrCol = ColorFromRef(pal.header, isTintHg ? 0.64f * ugScale : (isHg ? 0.30f : 1.0f));
        const D2D1_COLOR_F hdrHotCol = ColorFromRef(pal.headerHot, isTintHg ? 0.72f * ugScale : (isHg ? 0.42f : 1.0f));
        const D2D1_COLOR_F selFill = GetThemeSelectionFillD2D(m_theme);
        const D2D1_COLOR_F accent = GetThemeAccentD2D(m_theme, 0.42f);

        // Background
        rt->Clear(canvasCol);

        // Virtualized rows (clipped below sticky header)
        const int rowCount = m_cb.getRowCount ? m_cb.getRowCount() : 0;
        if (rowCount > 0 && !m_cols.empty()) {
            rt->PushAxisAlignedClip(D2D1::RectF(0, kHeaderDip, viewW, viewH), D2D1_ANTIALIAS_MODE_ALIASED);

            const int firstRow = std::max(0, static_cast<int>(std::floor(m_scrollY / kRowDip)));
            const int lastRow = std::min(rowCount - 1,
                                         static_cast<int>(std::ceil((m_scrollY + (viewH - kHeaderDip)) / kRowDip)));
            const float rowRight = std::max(20.0f, viewW - kSbStripDip - 2.0f);
            D2DTableCell cell;

            for (int r = firstRow; r <= lastRow; r++) {
                const float y = kHeaderDip + static_cast<float>(r) * kRowDip - m_scrollY;
                const bool isSel = (r == m_selectedRow);
                const bool isHov = (r == m_hoverRow);
                if (isSel || isHov) {
                    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                        D2D1::RectF(4.0f, y + 1.0f, rowRight, y + kRowDip - 1.0f), 6.0f, 6.0f);
                    br->SetColor(isSel ? selFill : D2DColor(0xFFFFFF, 0.045f));
                    rt->FillRoundedRectangle(pill, br.Get());
                    if (isSel) {
                        br->SetColor(accent);
                        rt->DrawRoundedRectangle(pill, br.Get(), 0.75f);
                    }
                }

                float iconReserve = 0.0f;
                if (m_cb.getRowIconIndex && m_smallIcons) {
                    int iconIdx = m_cb.getRowIconIndex(r);
                    if (ID2D1Bitmap* bmp = GetOrCreateIconBitmap(rt, iconIdx)) {
                        float iy = y + (kRowDip - kIconDip) * 0.5f;
                        rt->DrawBitmap(bmp, D2D1::RectF(m_colLefts[0] + kPadX, iy,
                                                        m_colLefts[0] + kPadX + kIconDip, iy + kIconDip),
                                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        iconReserve = kIconDip + 7.0f;
                    }
                }

                for (size_t c = 0; c < m_cols.size(); c++) {
                    cell.text.clear();
                    cell.useCustomColor = false;
                    cell.color = kTextPrimaryRef;
                    cell.ecoBadge = false;
                    if (m_cb.getCell) m_cb.getCell(r, static_cast<int>(c), cell);
                    if (cell.text.empty()) continue;

                    float left = m_colLefts[c] + kPadX + (c == 0 ? iconReserve : 0.0f);
                    float right = m_colLefts[c] + m_colWidths[c] - kPadX;
                    if (c == 0 && cell.ecoBadge && right - left > 58.0f) {
                        const float badgeW = 32.0f;
                        const float badgeH = 15.0f;
                        const float bx = right - badgeW;
                        const float by = y + (kRowDip - badgeH) * 0.5f;
                        D2D1_ROUNDED_RECT ecoRr = D2D1::RoundedRect(
                            D2D1::RectF(bx, by, bx + badgeW, by + badgeH), 7.5f, 7.5f);
                        br->SetColor(D2DColor(0x30D158, 0.20f));
                        rt->FillRoundedRectangle(ecoRr, br.Get());
                        br->SetColor(D2DColor(0x30D158, 0.65f));
                        rt->DrawRoundedRectangle(ecoRr, br.Get(), 0.8f);
                        if (m_fontGlyph) {
                            // Draw crisp mini leaf + "E" label using cell font
                            ComPtr<IDWriteTextFormat> prevFmt;
                            m_fontHdr->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                            br->SetColor(D2DColor(0x52E078, 0.98f));
                            rt->DrawTextW(L"Eco", 3, m_fontHdr.Get(),
                                          D2D1::RectF(bx, by - 0.5f, bx + badgeW, by + badgeH),
                                          br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        }
                        right = bx - 6.0f;
                    }
                    if (right <= left + 4.0f) continue;

                    br->SetColor(cell.useCustomColor ? ColorFromRef(cell.color, 1.0f)
                        : (c == 0 ? D2DColor(0xF0F3FA, 1.0f) : D2DColor(0xCBD2E0, 1.0f)));
                    IDWriteTextFormat* fmt = m_cols[c].rightAlign ? m_fontCellRight.Get() : m_fontCellLeft.Get();
                    rt->DrawTextW(cell.text.c_str(), static_cast<UINT32>(cell.text.size()),
                                  fmt, D2D1::RectF(left, y, right, y + kRowDip), br.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }

            rt->PopAxisAlignedClip();
        }

        // Sticky Header
        br->SetColor(hdrCol);
        rt->FillRectangle(D2D1::RectF(0, 0, viewW, kHeaderDip), br.Get());
        for (size_t c = 0; c < m_cols.size(); c++) {
            float cl = m_colLefts[c];
            float cr = cl + m_colWidths[c];
            if (static_cast<int>(c) == m_hoverCol) {
                br->SetColor(hdrHotCol);
                rt->FillRectangle(D2D1::RectF(cl, 0, cr, kHeaderDip), br.Get());
            }
            const bool isSorted = (static_cast<int>(c) == m_sortCol);
            const float arrowReserve = isSorted ? 14.0f : 0.0f;
            float tl = cl + kPadX;
            float tr = cr - kPadX - (m_cols[c].rightAlign ? arrowReserve : 0.0f);
            if (m_cols[c].rightAlign) {
                m_fontHdr->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                m_fontHdr->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            br->SetColor(isSorted ? D2DColor(0xF2F5FC, 0.96f) : D2DColor(0xB4BCCB, 0.88f));
            rt->DrawTextW(m_cols[c].title.c_str(), static_cast<UINT32>(m_cols[c].title.size()),
                          m_fontHdr.Get(), D2D1::RectF(tl, 0, std::max(tl + 4.0f, tr), kHeaderDip),
                          br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (isSorted) {
                WCHAR arrow = m_sortAsc ? L'\uE70E' : L'\uE70D';
                D2D1_RECT_F ar = m_cols[c].rightAlign
                    ? D2D1::RectF(cr - kPadX - 11.0f, 0, cr - kPadX + 2.0f, kHeaderDip)
                    : D2D1::RectF(cr - kPadX - 12.0f, 0, cr - kPadX, kHeaderDip);
                br->SetColor(GetThemeAccentD2D(m_theme, 0.92f));
                rt->DrawTextW(&arrow, 1, m_fontGlyph.Get(), ar, br.Get());
            }
        }
        // Subtle bottom hairline below sticky header (no harsh vertical column lines)
        br->SetColor(D2DColor(0xFFFFFF, 0.065f));
        rt->DrawLine(D2D1::Point2F(0.0f, kHeaderDip - 0.5f), D2D1::Point2F(viewW, kHeaderDip - 0.5f), br.Get(), 1.0f);

        // Built-in thin macOS overlay scrollbar inside the same atomic D2D blit
        ScrollbarMetrics sm = ComputeScrollbarMetrics(viewH);
        if (sm.valid) {
            float alpha = m_draggingSb ? 0.58f : (m_hoverSb ? 0.42f : 0.24f);
            br->SetColor(D2DColor(0xFFFFFF, alpha));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(viewW - 6.5f, sm.thumbY, viewW - 2.0f, sm.thumbY + sm.thumbH),
                    2.25f, 2.25f),
                br.Get());
        }
        m_autoScroll.DrawIndicator(rt, br.Get(), GetEffectiveAccentRgb(m_theme));
    }

    if (!m_surface.EndAndBlit(hdc)) {
        m_surface.Release();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (!targetDc) ReleaseDC(m_hwnd, hdc);
}

LRESULT CALLBACK D2DTableView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<D2DTableView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<D2DTableView*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT D2DTableView::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            m_autoScroll.Stop(m_hwnd);
            StopScrollTimer();
            m_scrollPacer.Shutdown();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_SIZE: {
            float viewW = PxToDip(std::max<int>(1, LOWORD(lParam)), m_dpiScale);
            float viewH = PxToDip(std::max<int>(1, HIWORD(lParam)), m_dpiScale);
            ComputeColWidths(viewW);
            ClampScroll(viewH);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_APP_TBL_SCROLL_TICK: {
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
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            if (m_autoScroll.active) {
                m_autoScroll.Step(m_hwnd, m_dpiScale, dtSec, m_scrollY, m_targetScrollY, MaxScrollY(viewH));
                Paint();
                m_scrollPacer.AckTick();
                return 0;
            }
            float diff = m_targetScrollY - m_scrollY;
            if (std::fabs(diff) <= 0.35f) {
                m_scrollY = m_targetScrollY;
                StopScrollTimer();
            } else {
                float alpha = 1.0f - std::exp(-kScrollDecay * dtSec);
                m_scrollY += diff * alpha;
            }
            ClampScroll(viewH);
            Paint();
            m_scrollPacer.AckTick();
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                if (m_onDragEnd) m_onDragEnd();
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            m_lastWheelTick = GetTickCount64();
            float step = -static_cast<float>(delta) / 120.0f * (kRowDip * 3.0f);
            const bool wasRunning = m_scrollTimerRunning;
            m_targetScrollY = std::clamp(m_targetScrollY + step, 0.0f, MaxScrollY(viewH));
            StartScrollTimer();
            if (!wasRunning) {
                float initDt = 1.0f / static_cast<float>(GetMonitorRefreshHz(m_hwnd));
                float alpha = 1.0f - std::exp(-kScrollDecay * initDt);
                m_scrollY += (m_targetScrollY - m_scrollY) * alpha;
                ClampScroll(viewH);
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                if (m_onDragEnd) m_onDragEnd();
                return 0;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_autoScroll.Begin(m_hwnd, dipX, dipY, MaxScrollY(viewH))) {
                StartScrollTimer();
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            if (m_autoScroll.OnMiddleUp(m_hwnd)) {
                StopScrollTimer();
                Paint();
                if (m_onDragEnd) m_onDragEnd();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                if (m_onDragEnd) m_onDragEnd();
                return 0;
            }
            break;
        }
        case WM_KILLFOCUS: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                if (m_onDragEnd) m_onDragEnd();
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
            float viewW = PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);

            if (m_draggingSb) {
                POINT livePt{};
                GetCursorPos(&livePt);
                ScreenToClient(m_hwnd, &livePt);
                float yDip = PxToDip(livePt.y, m_dpiScale);
                ScrollbarMetrics sm = ComputeScrollbarMetrics(viewH);
                if (sm.valid) {
                    float travel = std::max(1.0f, sm.trackH - sm.thumbH);
                    float ratio = std::clamp((yDip - m_sbDragOffsetDip - sm.topY) / travel, 0.0f, 1.0f);
                    m_scrollY = m_targetScrollY = ratio * sm.maxScroll;
                    StopScrollTimer();
                    Paint();
                }
                return 0;
            }

            float dipX = PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);

            if (m_resizeCol >= 0 && m_resizeCol < static_cast<int>(m_cols.size())) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                float nw = std::max(m_cols[m_resizeCol].minWidthDip,
                                    m_resizeStartWidth + (dipX - m_resizeStartDipX));
                m_cols[m_resizeCol].widthDip = nw;
                m_cols[m_resizeCol].flex = false;
                ComputeColWidths(viewW);
                Paint();
                return 0;
            }

            int divCol = HitTestHeaderDivider(dipX, dipY);
            ScrollbarMetrics sm = ComputeScrollbarMetrics(viewH);
            bool overSb = sm.valid && dipX >= viewW - kSbStripDip - 4.0f && dipY >= kHeaderDip;
            int hovCol = (divCol < 0 && !overSb) ? HitTestHeaderCol(dipX, dipY) : -1;
            int hovRow = (!overSb && dipY >= kHeaderDip) ? HitTestRow(dipY, viewH) : -1;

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
                Paint();
                if (m_onDragEnd) m_onDragEnd();
                return 0;
            }
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float viewW = PxToDip(std::max(1, static_cast<int>(rc.right - rc.left)), m_dpiScale);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipX = PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);

            // 1. Header divider resize
            int divCol = HitTestHeaderDivider(dipX, dipY);
            if (divCol >= 0) {
                m_resizeCol = divCol;
                m_resizeStartDipX = dipX;
                m_resizeStartWidth = m_colWidths[divCol];
                SetCapture(m_hwnd);
                return 0;
            }
            // 2. Header sort click
            int hCol = HitTestHeaderCol(dipX, dipY);
            if (hCol >= 0) {
                if (m_cb.onColumnClick) m_cb.onColumnClick(hCol);
                return 0;
            }
            // 3. Scrollbar drag / jump
            ScrollbarMetrics sm = ComputeScrollbarMetrics(viewH);
            if (sm.valid && dipX >= viewW - kSbStripDip - 4.0f && dipY >= kHeaderDip) {
                if (dipY >= sm.thumbY && dipY <= sm.thumbY + sm.thumbH) {
                    m_sbDragOffsetDip = dipY - sm.thumbY;
                } else {
                    m_sbDragOffsetDip = sm.thumbH * 0.5f;
                    float travel = std::max(1.0f, sm.trackH - sm.thumbH);
                    float ratio = std::clamp((dipY - m_sbDragOffsetDip - sm.topY) / travel, 0.0f, 1.0f);
                    m_scrollY = m_targetScrollY = ratio * sm.maxScroll;
                    StopScrollTimer();
                }
                m_draggingSb = true;
                SetCapture(m_hwnd);
                Paint();
                return 0;
            }
            // 4. Row select
            int row = HitTestRow(dipY, viewH);
            if (row != m_selectedRow) {
                m_selectedRow = row;
                if (m_cb.onSelectionChanged) m_cb.onSelectionChanged(row);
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
                if (m_onDragEnd) m_onDragEnd();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                if (m_onDragEnd) m_onDragEnd();
            }
            m_resizeCol = -1;
            if (m_draggingSb) {
                m_draggingSb = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                if (m_onDragEnd) m_onDragEnd();
            }
            return 0;
        case WM_LBUTTONDBLCLK: {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipY = PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int row = HitTestRow(dipY, viewH);
            if (row >= 0) {
                m_selectedRow = row;
                if (m_cb.onDoubleClick) m_cb.onDoubleClick(row);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            SetFocus(m_hwnd);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float viewH = PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale);
            float dipY = PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int row = HitTestRow(dipY, viewH);
            if (row >= 0 && row != m_selectedRow) {
                m_selectedRow = row;
                if (m_cb.onSelectionChanged) m_cb.onSelectionChanged(row);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            if (row >= 0 && m_cb.onContextMenu) {
                POINT sp{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(m_hwnd, &sp);
                m_cb.onContextMenu(row, sp);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE && m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                if (m_onDragEnd) m_onDragEnd();
                return 0;
            }
            const int count = m_cb.getRowCount ? m_cb.getRowCount() : 0;
            if (count > 0) {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                float bodyH = std::max(kRowDip, PxToDip(std::max(1, static_cast<int>(rc.bottom - rc.top)), m_dpiScale) - kHeaderDip);
                int page = std::max(1, static_cast<int>(bodyH / kRowDip) - 1);
                int next = m_selectedRow;
                bool nav = true;
                switch (wParam) {
                    case VK_UP: next = (m_selectedRow < 0) ? 0 : std::max(0, m_selectedRow - 1); break;
                    case VK_DOWN: next = (m_selectedRow < 0) ? 0 : std::min(count - 1, m_selectedRow + 1); break;
                    case VK_PRIOR: next = (m_selectedRow < 0) ? 0 : std::max(0, m_selectedRow - page); break;
                    case VK_NEXT: next = (m_selectedRow < 0) ? 0 : std::min(count - 1, m_selectedRow + page); break;
                    case VK_HOME: next = 0; break;
                    case VK_END: next = count - 1; break;
                    default: nav = false; break;
                }
                if (nav) {
                    m_selectedRow = next;
                    EnsureRowVisible(next);
                    if (m_cb.onSelectionChanged) m_cb.onSelectionChanged(next);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            if (m_cb.onKeyDown) m_cb.onKeyDown(wParam);
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace macui
