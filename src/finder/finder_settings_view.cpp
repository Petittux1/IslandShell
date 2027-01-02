#include "finder_settings_view.h"
#include "../mac_i18n.h"
#include "../mac_icon_pack.h"
#include "../version.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kSettingsViewClass = L"MacFinder_SettingsView";
constexpr UINT WM_APP_SET_SCROLL_TICK = WM_APP + 52;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

}  // namespace

FinderSettingsView::~FinderSettingsView() {
    m_autoScroll.Stop(m_hwnd);
    StopScrollTimer();
    m_scrollPacer.Shutdown();
    DiscardD2D();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void FinderSettingsView::StartScrollTimer() {
    if (m_hwnd && !m_scrollTimerRunning) {
        if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
        QueryPerformanceCounter(&m_lastScrollQpc);
        m_scrollTimerRunning = true;
        m_scrollPacer.Start(m_hwnd, WM_APP_SET_SCROLL_TICK);
    }
}

void FinderSettingsView::StopScrollTimer() {
    if (m_scrollTimerRunning) {
        m_scrollTimerRunning = false;
        m_scrollPacer.Stop();
    }
}

bool FinderSettingsView::Create(HWND parent, const FinderSettingsCallbacks& cb) {
    m_parent = parent;
    m_cb = cb;
    m_dpiScale = macui::GetWindowDpiScale(parent);
    m_theme = macui::LoadGradientTheme();
    m_updSettings = macupdater::LoadUpdaterSettings();
    m_sysTransp = macui::QuerySystemTransparencyStatus();

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSettingsViewClass;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    m_hwnd = CreateWindowExW(
        0, kSettingsViewClass, L"",
        WS_CHILD | WS_TABSTOP | WS_CLIPCHILDREN,
        0, 0, 100, 100,
        parent, nullptr, hInst, this);
    if (!m_hwnd) return false;
    macui::InstallResizeBorderPassThrough(m_hwnd, parent);
    return true;
}

void FinderSettingsView::SetBounds(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    SetWindowPos(m_hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    ComputeLayout(macui::PxToDip(w, m_dpiScale));
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FinderSettingsView::SetVisible(bool visible) {
    if (!m_hwnd) return;
    if (!visible) {
        m_autoScroll.Stop(m_hwnd);
        StopScrollTimer();
    }
    ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
    if (visible) {
        m_theme = macui::LoadGradientTheme();
        m_updSettings = macupdater::LoadUpdaterSettings();
        m_sysTransp = macui::QuerySystemTransparencyStatus();
        m_scrollY = 0.0f;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FinderSettingsView::SetTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FinderSettingsView::SetDpiScale(float dpiScale) {
    m_dpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
    DiscardD2D();
    if (m_hwnd && IsWindow(m_hwnd)) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ComputeLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FinderSettingsView::SyncFinderState(bool showHidden, bool isDefaultFm, int currentViewMode) {
    m_showHidden = showHidden;
    m_isDefaultFm = isDefaultFm;
    m_viewMode = std::clamp(currentViewMode, 0, 2);
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FinderSettingsView::SyncPrefs(const FinderPrefs& prefs) {
    m_prefs = prefs;
    m_updSettings = macupdater::LoadUpdaterSettings();
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FinderSettingsView::RefreshSystemTransparencyStatus() {
    m_sysTransp = macui::QuerySystemTransparencyStatus();
    if (m_hwnd && IsWindow(m_hwnd)) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ComputeLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FinderSettingsView::EnsureD2D() {
    if (!m_d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    if (!m_dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    if (m_dw && !m_fontPageTitle) {
        auto mk = [&](float sz, DWRITE_FONT_WEIGHT w, PCWSTR fam, ComPtr<IDWriteTextFormat>& out) {
            m_dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, sz, L"", &out);
            if (out) {
                out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        };
        mk(20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontPageTitle);
        mk(14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontCardTitle);
        mk(12.5f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontLabel);
        mk(11.0f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontSmall);
        mk(12.5f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontIcon, m_fontGlyph);
        if (m_fontGlyph) m_fontGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void FinderSettingsView::DiscardD2D() {
    m_lastRtGen = 0;
    m_spectrumBmp.Reset();
    m_cachedPadLight = -1.0f;
    m_surface.Release();
}

void FinderSettingsView::EnsureSpectrumBitmap(ID2D1RenderTarget* rt) {
    float light = (m_selectedDot >= 0 && m_selectedDot < m_theme.colorCount)
        ? m_theme.dotLightness[m_selectedDot] : 0.50f;
    float val = std::clamp(0.32f + light * 0.90f, 0.35f, 1.0f);
    if (m_spectrumBmp && std::fabs(m_cachedPadLight - val) < 0.01f) return;
    m_cachedPadLight = val;
    m_spectrumBmp.Reset();

    constexpr int kW = 240;
    constexpr int kH = 148;
    std::vector<uint8_t> buf(kW * kH * 4);
    for (int y = 0; y < kH; y++) {
        float sat = std::clamp(1.0f - (static_cast<float>(y) / (kH - 1)) * 0.88f, 0.12f, 1.0f);
        for (int x = 0; x < kW; x++) {
            float hue = (static_cast<float>(x) / (kW - 1)) * 360.0f;
            uint32_t rgb = macui::RgbFromHsv(hue, sat, val);
            int idx = (y * kW + x) * 4;
            buf[idx + 0] = static_cast<uint8_t>(rgb & 0xFF);
            buf[idx + 1] = static_cast<uint8_t>((rgb >> 8) & 0xFF);
            buf[idx + 2] = static_cast<uint8_t>((rgb >> 16) & 0xFF);
            buf[idx + 3] = 255;
        }
    }
    D2D1_BITMAP_PROPERTIES bp{};
    bp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    bp.dpiX = 96.0f;
    bp.dpiY = 96.0f;
    rt->CreateBitmap(D2D1::SizeU(kW, kH), buf.data(), kW * 4, bp, &m_spectrumBmp);
}

void FinderSettingsView::ComputeLayout(float viewW) {
    const float padX = 28.0f;
    const float containerW = std::clamp(viewW - padX * 2.0f, 360.0f, 700.0f);
    const float left = std::max(padX, (viewW - containerW) * 0.5f);
    const float right = left + containerW;

    m_backBtnRect = D2D1::RectF(left, 14.0f, left + 88.0f, 42.0f);

    // Card 1: Background Gradient (clean vertical rhythm, zero overlap)
    float y = 58.0f;
    const bool wide = (containerW >= 580.0f);
    m_cardGradRect = D2D1::RectF(left, y, right, y + 272.0f);
    m_gradToggleRect = D2D1::RectF(right - 66.0f, y + 14.0f, right - 18.0f, y + 36.0f);

    const float padW = wide ? 276.0f : (containerW - 36.0f);
    m_padRect = D2D1::RectF(left + 18.0f, y + 48.0f, left + 18.0f + padW, y + 220.0f);
    m_btnAddRect = D2D1::RectF(m_padRect.left, y + 234.0f, m_padRect.left + 34.0f, y + 258.0f);
    m_btnRemRect = D2D1::RectF(m_padRect.left + 40.0f, y + 234.0f, m_padRect.left + 74.0f, y + 258.0f);
    m_btnRandRect = D2D1::RectF(m_padRect.right - 98.0f, y + 234.0f, m_padRect.right, y + 258.0f);

    float rx = wide ? (m_padRect.right + 24.0f) : (left + 18.0f);
    float rRight = right - 18.0f;
    float rw = std::max(140.0f, rRight - rx);
    float ry = wide ? (y + 48.0f) : (y + 272.0f);

    // 2x3 preset tiles
    float pg = 8.0f;
    float pw = (rw - pg * 2.0f) / 3.0f;
    for (int i = 0; i < 6; i++) {
        int col = i % 3;
        int row = i / 3;
        float px = rx + col * (pw + pg);
        float py = ry + row * (30.0f + 6.0f);
        m_presetRects[i] = D2D1::RectF(px, py, px + pw, py + 30.0f);
    }

    float sy = ry + 84.0f;
    m_sldLightRect = D2D1::RectF(rx, sy, rRight, sy + 16.0f);
    sy += 34.0f;
    m_sldIntRect = D2D1::RectF(rx, sy, rRight, sy + 16.0f);
    sy += 34.0f;
    m_sldAngleRect = D2D1::RectF(rx, sy, rRight - 78.0f, sy + 16.0f);
    m_grainPillRect = D2D1::RectF(rRight - 70.0f, sy - 4.0f, rRight, sy + 20.0f);
    m_btnResetRect = D2D1::RectF(rRight - 96.0f, wide ? (y + 234.0f) : (sy + 32.0f),
                                 rRight, wide ? (y + 258.0f) : (sy + 56.0f));
    if (!wide) {
        m_cardGradRect.bottom = m_btnResetRect.bottom + 16.0f;
    }

    // Card 2: Accent Color
    y = m_cardGradRect.bottom + 12.0f;
    m_cardAccentRect = D2D1::RectF(left, y, right, y + 96.0f);
    float swY = y + 63.0f;
    float swStep = std::min(44.0f, (containerW - 60.0f) / 8.0f);
    for (int i = 0; i < 9; i++) {
        float cx = left + 32.0f + i * swStep;
        m_swatchRects[i] = D2D1::RectF(cx - 13.0f, swY - 13.0f, cx + 13.0f, swY + 13.0f);
    }

    // Card 2.5: Glass & Backdrop (Opaque | Acrylic | HyperGlass | UltraGlass)
    y = m_cardAccentRect.bottom + 12.0f;
    const bool isHg = (m_theme.backdropMode == 2);
    const bool isUg = (m_theme.backdropMode == 3);
    const bool isAnyHg = (m_theme.backdropMode >= 2);
    const bool showSysWarn = m_sysTransp.HasBlocker();
    const float baseCardH = (m_theme.backdropMode == 0) ? 74.0f
                          : (m_theme.backdropMode == 1) ? 124.0f
                          : isHg                        ? 202.0f
                                                        : 250.0f;
    m_cardTranspRect = D2D1::RectF(left, y, right, y + baseCardH + (showSysWarn ? 48.0f : 0.0f));
    m_transpToggleRect = D2D1::RectF(0, 0, 0, 0);
    {
        float bSegW = 320.0f;
        float bSegX = right - 18.0f - bSegW;
        float oneB = bSegW / 4.0f;
        for (int i = 0; i < 4; i++) {
            m_backdropSegRects[i] = D2D1::RectF(bSegX + i * oneB, y + 14.0f, bSegX + (i + 1) * oneB, y + 40.0f);
        }
    }
    m_sldTranspRect = D2D1::RectF(0, 0, 0, 0);
    m_sldUgTranspRect = D2D1::RectF(0, 0, 0, 0);
    m_sldHgFrostRect = m_sldHgRefractRect = m_sldHgTintRect = m_sldHgSatRect = D2D1::RectF(0, 0, 0, 0);
    m_hgFreezeToggleRect = D2D1::RectF(0, 0, 0, 0);
    if (m_theme.backdropMode == 1) {
        m_sldTranspRect = D2D1::RectF(left + 18.0f, y + 78.0f, right - 18.0f, y + 98.0f);
    } else if (isAnyHg) {
        float halfW = (containerW - 52.0f) * 0.5f;
        float lCol = left + 18.0f;
        float rCol = lCol + halfW + 16.0f;
        float rowY = y + 78.0f;
        if (isUg) {
            m_sldUgTranspRect = D2D1::RectF(left + 18.0f, rowY, right - 18.0f, rowY + 20.0f);
            rowY += 48.0f;
        }
        m_sldHgFrostRect = D2D1::RectF(lCol, rowY, lCol + halfW, rowY + 20.0f);
        m_sldHgRefractRect = D2D1::RectF(rCol, rowY, rCol + halfW, rowY + 20.0f);
        m_sldHgTintRect = D2D1::RectF(lCol, rowY + 48.0f, lCol + halfW, rowY + 68.0f);
        m_sldHgSatRect = D2D1::RectF(rCol, rowY + 48.0f, rCol + halfW, rowY + 68.0f);
        m_hgFreezeToggleRect = D2D1::RectF(right - 66.0f, rowY + 92.0f, right - 18.0f, rowY + 114.0f);
    }
    if (showSysWarn) {
        m_sysTranspBannerRect = D2D1::RectF(left + 16.0f, m_cardTranspRect.bottom - 44.0f, right - 16.0f, m_cardTranspRect.bottom - 10.0f);
        m_sysTranspBtnRect = D2D1::RectF(m_sysTranspBannerRect.right - 118.0f, m_sysTranspBannerRect.top + 4.0f,
                                         m_sysTranspBannerRect.right - 6.0f, m_sysTranspBannerRect.bottom - 4.0f);
    } else {
        m_sysTranspBannerRect = D2D1::RectF(0, 0, 0, 0);
        m_sysTranspBtnRect = D2D1::RectF(0, 0, 0, 0);
    }

    // Card 2.8: macOS Icon Pack
    y = m_cardTranspRect.bottom + 12.0f;
    m_cardIconPackRect = D2D1::RectF(left, y, right, y + 184.0f);
    m_iconFinderToggleRect = D2D1::RectF(right - 66.0f, y + 48.0f, right - 18.0f, y + 70.0f);
    m_iconDesktopToggleRect = D2D1::RectF(right - 66.0f, y + 82.0f, right - 18.0f, y + 104.0f);
    m_iconTintToggleRect = D2D1::RectF(right - 66.0f, y + 116.0f, right - 18.0f, y + 138.0f);
    m_btnOpenIconsDirRect = D2D1::RectF(left + 18.0f, y + 146.0f, std::min(right - 18.0f, left + 272.0f), y + 174.0f);

    // Card 2.9: Window Control Buttons (style + custom order)
    y = m_cardIconPackRect.bottom + 12.0f;
    m_cardWinBtnRect = D2D1::RectF(left, y, right, y + 190.0f);
    m_winBtnPreviewRect = D2D1::RectF(right - 18.0f - 98.0f, y + 12.0f, right - 18.0f, y + 38.0f);
    {
        float stW = 176.0f;
        float stX = right - 18.0f - stW;
        m_winBtnStyleSegRects[0] = D2D1::RectF(stX, y + 48.0f, stX + stW * 0.5f, y + 74.0f);
        m_winBtnStyleSegRects[1] = D2D1::RectF(stX + stW * 0.5f, y + 48.0f, stX + stW, y + 74.0f);

        float opW = 216.0f;
        float opX = right - 18.0f - opW;
        m_winBtnOrderPresetRects[0] = D2D1::RectF(opX, y + 84.0f, opX + opW * 0.5f, y + 110.0f);
        m_winBtnOrderPresetRects[1] = D2D1::RectF(opX + opW * 0.5f, y + 84.0f, opX + opW, y + 110.0f);

        float slotAreaX = left + 18.0f;
        float slotAreaW = containerW - 36.0f;
        float swapW = 26.0f;
        float gap = 6.0f;
        float slotW = std::max(76.0f, (slotAreaW - swapW * 2.0f - gap * 4.0f) / 3.0f);
        float sy = y + 144.0f;
        float sh = 32.0f;
        float sx = slotAreaX;
        for (int i = 0; i < 3; i++) {
            m_winBtnSlotRects[i] = D2D1::RectF(sx, sy, sx + slotW, sy + sh);
            sx += slotW + gap;
            if (i < 2) {
                m_winBtnSwapRects[i] = D2D1::RectF(sx, sy + 2.0f, sx + swapW, sy + sh - 2.0f);
                sx += swapW + gap;
            }
        }
    }

    // Card 3: General
    y = m_cardWinBtnRect.bottom + 12.0f;
    m_cardGenRect = D2D1::RectF(left, y, right, y + 330.0f);
    m_defaultFmToggleRect = D2D1::RectF(right - 66.0f, y + 48.0f, right - 18.0f, y + 70.0f);
    m_hiddenToggleRect = D2D1::RectF(right - 66.0f, y + 84.0f, right - 18.0f, y + 106.0f);
    m_shelfToggleRect = D2D1::RectF(right - 66.0f, y + 120.0f, right - 18.0f, y + 142.0f);
    m_workspacesToggleRect = D2D1::RectF(right - 66.0f, y + 156.0f, right - 18.0f, y + 178.0f);
    m_cloudBadgesToggleRect = D2D1::RectF(right - 66.0f, y + 192.0f, right - 18.0f, y + 214.0f);
    m_quickFavToggleRect = D2D1::RectF(right - 66.0f, y + 228.0f, right - 18.0f, y + 250.0f);
    m_recentFilesToggleRect = D2D1::RectF(right - 66.0f, y + 264.0f, right - 18.0f, y + 286.0f);
    float segW = 228.0f;
    float segX = right - 18.0f - segW;
    float oneSeg = segW / 3.0f;
    for (int i = 0; i < 3; i++) {
        m_viewSegRects[i] = D2D1::RectF(segX + i * oneSeg, y + 295.0f, segX + (i + 1) * oneSeg, y + 321.0f);
    }

    // Card 4: Context Menu (backdrop style + extensible optional right-click items)
    y = m_cardGenRect.bottom + 12.0f;
    m_cardCtxMenuRect = D2D1::RectF(left, y, right, y + 158.0f);
    {
        float cSegW = std::min(340.0f, std::max(250.0f, (right - left) - 150.0f));
        float cSegX = right - 18.0f - cSegW;
        float cOne = cSegW / 5.0f;
        for (int i = 0; i < 5; i++) {
            m_ctxBackdropSegRects[i] = D2D1::RectF(cSegX + i * cOne, y + 70.0f, cSegX + (i + 1) * cOne, y + 96.0f);
        }
    }
    m_ctxXiaomiToggleRect = D2D1::RectF(right - 66.0f, y + 116.0f, right - 18.0f, y + 138.0f);

    // Card 5: Updates (GitHub + GitCode China Mirror)
    y = m_cardCtxMenuRect.bottom + 12.0f;
    m_cardUpdateRect = D2D1::RectF(left, y, right, y + 150.0f);
    m_btnCheckUpdateRect = D2D1::RectF(right - 18.0f - 156.0f, y + 11.0f, right - 18.0f, y + 37.0f);
    {
        float uSegW = 240.0f;
        float uSegX = right - 18.0f - uSegW;
        float uOne = uSegW / 3.0f;
        for (int i = 0; i < 3; i++) {
            m_updSrcSegRects[i] = D2D1::RectF(uSegX + i * uOne, y + 58.0f, uSegX + (i + 1) * uOne, y + 84.0f);
        }
    }
    m_updAutoToggleRect = D2D1::RectF(right - 66.0f, y + 106.0f, right - 18.0f, y + 128.0f);

    m_contentH = m_cardUpdateRect.bottom + 20.0f;
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
        m_scrollY = std::clamp(m_scrollY, 0.0f, std::max(0.0f, m_contentH - vh));
    }
}

void FinderSettingsView::NotifyTheme(bool persist) {
    if (m_cb.onThemeLiveChange) m_cb.onThemeLiveChange(m_theme);
    if (persist) macui::SaveAndBroadcastGradientTheme(m_theme);
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FinderSettingsView::UpdateDotFromPad(float dx, float dy) {
    if (m_selectedDot < 0 || m_selectedDot >= m_theme.colorCount) return;
    float nx = std::clamp((dx - m_padRect.left) / (m_padRect.right - m_padRect.left), 0.0f, 1.0f);
    float ny = std::clamp((dy - m_padRect.top) / (m_padRect.bottom - m_padRect.top), 0.0f, 1.0f);
    m_theme.dotX[m_selectedDot] = nx;
    m_theme.dotY[m_selectedDot] = ny;
    float hue = nx * 360.0f;
    float sat = std::clamp(1.0f - ny * 0.88f, 0.12f, 1.0f);
    float val = std::clamp(0.32f + m_theme.dotLightness[m_selectedDot] * 0.90f, 0.35f, 1.0f);
    m_theme.colors[m_selectedDot] = macui::RgbFromHsv(hue, sat, val);
    m_theme.enabled = true;
    NotifyTheme(false);
}

void FinderSettingsView::Paint(HDC targetDc) {
    EnsureD2D();
    if (!m_d2d || !m_dw) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = std::max(1, static_cast<int>(rc.right - rc.left));
    int pxH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    float viewW = macui::PxToDip(pxW, m_dpiScale);
    float viewH = macui::PxToDip(pxH, m_dpiScale);
    ComputeLayout(viewW);

    ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale);
    if (!rt) return;

    const uint64_t rtGen = m_surface.RenderTargetGen();
    if (rtGen != m_lastRtGen) {
        m_spectrumBmp.Reset();
        m_cachedPadLight = -1.0f;
        m_lastRtGen = rtGen;
    }

    ComPtr<ID2D1SolidColorBrush> br;
    rt->CreateSolidColorBrush(macui::kCanvasD2D(), &br);
    if (br) {
        const bool isHg = (m_theme.backdropMode >= 2);
        const bool isTintHg = (m_theme.backdropMode == 3);
        COLORREF cRef = macui::GetThemeCanvasColorRef(m_theme);
        br->SetColor(D2D1::ColorF(GetRValue(cRef) / 255.0f, GetGValue(cRef) / 255.0f, GetBValue(cRef) / 255.0f,
                                  isTintHg ? 0.68f * m_theme.UltraScrimScale() : (isHg ? 0.16f : 1.0f)));
        rt->FillRectangle(D2D1::RectF(0, 0, viewW, viewH), br.Get());

        if (m_theme.enabled && m_theme.backdropMode != 2) {
            if (m_theme.backdropMode != 3) {
                macui::FillThemeGradientBackdrop(rt, D2D1::RectF(0, 0, viewW, viewH), D2D1::RectF(0, 0, viewW, viewH), m_theme, 0.22f, false);
            }
        }

        rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -m_scrollY));

        const maci18n::UiLang lang = maci18n::GetUiLang();
        const uint32_t effAccentRgb = macui::GetEffectiveAccentRgb(m_theme);
        const D2D1_COLOR_F accent = macui::GetThemeAccentD2D(m_theme);

        // Header: Back pill + Page Title
        macui::DrawLiquidGlassPill(rt, br.Get(), m_backBtnRect, 8.0f, false, m_hoverId == 100, effAccentRgb);
        br->SetColor(macui::kTextPrimaryD2D());
        WCHAR bkGlyph = L'\uE72B';
        rt->DrawTextW(&bkGlyph, 1, m_fontGlyph.Get(),
                      D2D1::RectF(m_backBtnRect.left + 8.0f, m_backBtnRect.top, m_backBtnRect.left + 28.0f, m_backBtnRect.bottom), br.Get());
        PCWSTR bkLbl = maci18n::Pick(lang, L"Back", L"Retour", L"\u8fd4\u56de");
        rt->DrawTextW(bkLbl, static_cast<UINT32>(wcslen(bkLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_backBtnRect.left + 30.0f, m_backBtnRect.top, m_backBtnRect.right - 8.0f, m_backBtnRect.bottom), br.Get());

        PCWSTR pageTitle = maci18n::Pick(lang, L"Finder Settings", L"Param\u00e8tres du Finder", L"\u8bbf\u8fbe\u8bbe\u7f6e");
        rt->DrawTextW(pageTitle, static_cast<UINT32>(wcslen(pageTitle)), m_fontPageTitle.Get(),
                      D2D1::RectF(m_backBtnRect.right + 16.0f, 12.0f, m_cardGradRect.right, 44.0f), br.Get());

        auto pal = macui::GetThemeSurfacePalette(m_theme);
        D2D1_COLOR_F cardFill = D2D1::ColorF(
            GetRValue(pal.surface) / 255.0f, GetGValue(pal.surface) / 255.0f, GetBValue(pal.surface) / 255.0f,
            isHg ? 0.42f : 0.86f);
        auto drawCard = [&](const D2D1_RECT_F& r) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 12.0f, 12.0f);
            br->SetColor(cardFill);
            rt->FillRoundedRectangle(rr, br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, isHg ? 0.14f : 0.08f));
            rt->DrawRoundedRectangle(rr, br.Get(), 1.0f);
        };
        auto drawToggle = [&](const D2D1_RECT_F& r, bool on) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 11.0f, 11.0f);
            br->SetColor(on ? accent : macui::D2DColor(0xFFFFFF, 0.16f));
            rt->FillRoundedRectangle(rr, br.Get());
            float kx = on ? (r.right - 11.0f) : (r.left + 11.0f);
            float ky = (r.top + r.bottom) * 0.5f;
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.98f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, ky), 8.2f, 8.2f), br.Get());
        };
        auto drawMiniBtn = [&](const D2D1_RECT_F& r, PCWSTR txt, bool enabled, int id) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
            br->SetColor(enabled && m_hoverId == id ? macui::D2DColor(0xFFFFFF, 0.16f) : macui::D2DColor(0xFFFFFF, 0.08f));
            rt->FillRoundedRectangle(rr, br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, enabled ? 0.18f : 0.06f));
            rt->DrawRoundedRectangle(rr, br.Get(), 1.0f);
            br->SetColor(macui::D2DColor(0xF5F6F8, enabled ? 0.96f : 0.35f));
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(txt, static_cast<UINT32>(wcslen(txt)), m_fontSmall.Get(), r, br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        };
        auto drawSlider = [&](const D2D1_RECT_F& r, PCWSTR lbl, float valNorm, const std::wstring& valStr) {
            br->SetColor(macui::D2DColor(0xC5CCD9, 0.92f));
            rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_fontSmall.Get(),
                          D2D1::RectF(r.left, r.top - 17.0f, r.right - 56.0f, r.top), br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            br->SetColor(macui::D2DColor(0x9BA4B5, 0.90f));
            rt->DrawTextW(valStr.c_str(), static_cast<UINT32>(valStr.size()), m_fontSmall.Get(),
                          D2D1::RectF(r.right - 64.0f, r.top - 17.0f, r.right, r.top), br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

            float my = (r.top + r.bottom) * 0.5f;
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.14f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left, my - 2.5f, r.right, my + 2.5f), 2.5f, 2.5f), br.Get());
            float fw = std::max(5.0f, (r.right - r.left) * std::clamp(valNorm, 0.0f, 1.0f));
            br->SetColor(accent);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left, my - 2.5f, r.left + fw, my + 2.5f), 2.5f, 2.5f), br.Get());
            float kx = r.left + (r.right - r.left) * std::clamp(valNorm, 0.0f, 1.0f);
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.98f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, my), 6.8f, 6.8f), br.Get());
        };

        // Card 1: Background Gradient
        drawCard(m_cardGradRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR gradTitle = maci18n::Pick(lang, L"Background Gradient (Zen / Arc)", L"D\u00e9grad\u00e9 d'arri\u00e8re-plan (Zen / Arc)", L"\u80cc\u666f\u6e10\u53d8 (Zen / Arc)");
        rt->DrawTextW(gradTitle, static_cast<UINT32>(wcslen(gradTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardGradRect.left + 18.0f, m_cardGradRect.top + 12.0f, m_gradToggleRect.left - 12.0f, m_cardGradRect.top + 42.0f), br.Get());
        drawToggle(m_gradToggleRect, m_theme.enabled);

        EnsureSpectrumBitmap(rt);
        D2D1_ROUNDED_RECT padRr = D2D1::RoundedRect(m_padRect, 10.0f, 10.0f);
        if (m_spectrumBmp) {
            ComPtr<ID2D1BitmapBrush> bb;
            if (SUCCEEDED(rt->CreateBitmapBrush(m_spectrumBmp.Get(), &bb)) && bb) {
                D2D1_SIZE_F bs = m_spectrumBmp->GetSize();
                float sx = (m_padRect.right - m_padRect.left) / bs.width;
                float sy = (m_padRect.bottom - m_padRect.top) / bs.height;
                bb->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(m_padRect.left, m_padRect.top));
                rt->FillRoundedRectangle(padRr, bb.Get());
            }
        }
        br->SetColor(macui::D2DColor(0xFFFFFF, 0.22f));
        rt->DrawRoundedRectangle(padRr, br.Get(), 1.0f);

        for (int i = 0; i < m_theme.colorCount; i++) {
            float dx = m_padRect.left + m_theme.dotX[i] * (m_padRect.right - m_padRect.left);
            float dy = m_padRect.top + m_theme.dotY[i] * (m_padRect.bottom - m_padRect.top);
            bool sel = (i == m_selectedDot);
            float rad = sel ? 10.5f : 8.0f;
            br->SetColor(macui::D2DColor(0x000000, 0.45f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy + 1.5f), rad + 1.5f, rad + 1.5f), br.Get());
            br->SetColor(macui::D2DColor(m_theme.colors[i], 1.0f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), rad, rad), br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, sel ? 1.0f : 0.80f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), rad, rad), br.Get(), sel ? 2.5f : 1.5f);
        }

        drawMiniBtn(m_btnAddRect, L"+", m_theme.colorCount < 3, 1);
        drawMiniBtn(m_btnRemRect, L"\u2212", m_theme.colorCount > 1, 2);
        drawMiniBtn(m_btnRandRect, maci18n::Pick(lang, L"Randomize", L"Al\u00e9atoire", L"\u968f\u673a\u914d\u8272"), true, 3);

        for (int i = 0; i < 6; i++) {
            const auto& pr = macui::kGradientPresets[i];
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(m_presetRects[i], 7.0f, 7.0f);
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, macui::D2DColor(pr.colors[0], 1.0f)},
                {1.0f, macui::D2DColor(pr.colors[pr.colorCount > 1 ? 1 : 0], 1.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> sc;
            if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &sc)) && sc) {
                ComPtr<ID2D1LinearGradientBrush> lg;
                if (SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(m_presetRects[i].left, m_presetRects[i].top),
                            D2D1::Point2F(m_presetRects[i].right, m_presetRects[i].bottom)),
                        sc.Get(), &lg)) && lg) {
                    rt->FillRoundedRectangle(rr, lg.Get());
                }
            }
            bool isOff = (i == 0 && !m_theme.enabled);
            br->SetColor(isOff ? accent : macui::D2DColor(0xFFFFFF, m_hoverId == 10 + i ? 0.55f : 0.22f));
            rt->DrawRoundedRectangle(rr, br.Get(), isOff ? 2.0f : 1.0f);
            if (i == 0) {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.78f));
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                PCWSTR offLbl = maci18n::Pick(lang, L"Off", L"Off", L"\u5173");
                rt->DrawTextW(offLbl, static_cast<UINT32>(wcslen(offLbl)), m_fontSmall.Get(), m_presetRects[i], br.Get());
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }

        float curL = m_theme.dotLightness[std::clamp(m_selectedDot, 0, 2)];
        drawSlider(m_sldLightRect, maci18n::Pick(lang, L"Lightness", L"Luminosit\u00e9", L"\u660e\u5ea6"),
                   (curL - 0.12f) / (0.85f - 0.12f), std::to_wstring(static_cast<int>(curL * 100.0f)) + L"%");
        drawSlider(m_sldIntRect, maci18n::Pick(lang, L"Intensity", L"Intensit\u00e9", L"\u5f3a\u5ea6"),
                   (m_theme.intensity - 0.15f) / (0.90f - 0.15f), std::to_wstring(static_cast<int>(m_theme.intensity * 100.0f)) + L"%");
        drawSlider(m_sldAngleRect, maci18n::Pick(lang, L"Angle", L"Angle", L"\u89d2\u5ea6"),
                   m_theme.angleDeg / 360.0f, std::to_wstring(static_cast<int>(m_theme.angleDeg)) + L"\u00b0");

        int gPct = static_cast<int>(m_theme.grain * 100.0f + 0.5f);
        std::wstring gLbl = std::wstring(maci18n::Pick(lang, L"Grain ", L"Grain ", L"\u8d28\u611f ")) + std::to_wstring(gPct) + L"%";
        drawMiniBtn(m_grainPillRect, gLbl.c_str(), true, 4);
        drawMiniBtn(m_btnResetRect, maci18n::Pick(lang, L"Reset", L"R\u00e9initialiser", L"\u91cd\u7f6e"), true, 5);

        // Card 2: Accent Color
        drawCard(m_cardAccentRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR accTitle = maci18n::Pick(lang, L"Accent Color", L"Couleur d'accentuation", L"\u5f3a\u8c03\u8272");
        rt->DrawTextW(accTitle, static_cast<UINT32>(wcslen(accTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardAccentRect.left + 18.0f, m_cardAccentRect.top + 10.0f, m_cardAccentRect.right - 18.0f, m_cardAccentRect.top + 34.0f), br.Get());
        br->SetColor(macui::kTextSecondaryD2D());
        PCWSTR accSub = maci18n::Pick(
            lang,
            L"Applies to selected folders, drive bars, focus rings, context menus & Activity Monitor",
            L"S'applique aux dossiers s\u00e9lectionn\u00e9s, barres de disque, menus & Moniteur d'activit\u00e9",
            L"\u5e94\u7528\u4e8e\u9009\u4e2d\u6587\u4ef6\u5939\u3001\u78c1\u76d8\u8fdb\u5ea6\u6761\u3001\u83dc\u5355\u548c\u6d3b\u52a8\u76d1\u89c6\u5668");
        rt->DrawTextW(accSub, static_cast<UINT32>(wcslen(accSub)), m_fontSmall.Get(),
                      D2D1::RectF(m_cardAccentRect.left + 18.0f, m_cardAccentRect.top + 30.0f, m_cardAccentRect.right - 18.0f, m_cardAccentRect.top + 48.0f), br.Get());

        for (int i = 0; i < 9; i++) {
            float cx = (m_swatchRects[i].left + m_swatchRects[i].right) * 0.5f;
            float cy = (m_swatchRects[i].top + m_swatchRects[i].bottom) * 0.5f;
            bool active = (i == 0) ? m_theme.autoAccent
                : (!m_theme.autoAccent && (m_theme.accentRgb & 0xFFFFFF) == macui::kAccentSwatches[i - 1]);
            D2D1_ELLIPSE ell = D2D1::Ellipse(D2D1::Point2F(cx, cy), 11.5f, 11.5f);
            if (i == 0) {
                D2D1_GRADIENT_STOP st[2] = {
                    {0.0f, macui::D2DColor(m_theme.colors[0], 1.0f)},
                    {1.0f, macui::D2DColor(m_theme.colors[m_theme.colorCount > 1 ? 1 : 0], 1.0f)},
                };
                ComPtr<ID2D1GradientStopCollection> sc;
                if (SUCCEEDED(rt->CreateGradientStopCollection(st, 2, &sc)) && sc) {
                    ComPtr<ID2D1LinearGradientBrush> lg;
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - 11, cy - 11), D2D1::Point2F(cx + 11, cy + 11)),
                            sc.Get(), &lg)) && lg) {
                        rt->FillEllipse(ell, lg.Get());
                    }
                }
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.95f));
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(L"A", 1, m_fontSmall.Get(), m_swatchRects[0], br.Get());
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            } else {
                br->SetColor(macui::D2DColor(macui::kAccentSwatches[i - 1], 1.0f));
                rt->FillEllipse(ell, br.Get());
            }
            if (active) {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.98f));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.0f, 14.0f), br.Get(), 2.0f);
            } else if (m_hoverId == 30 + i) {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.55f));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 13.2f, 13.2f), br.Get(), 1.2f);
            }
        }

        // Card 2.5: Glass & Backdrop (Opaque | Acrylic | HyperGlass)
        drawCard(m_cardTranspRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR trTitle = maci18n::Pick(lang, L"Glass & Backdrop", L"Verre & Arri\u00e8re-plan", L"\u73bb\u7483\u4e0e\u80cc\u666f");
        rt->DrawTextW(trTitle, static_cast<UINT32>(wcslen(trTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardTranspRect.left + 18.0f, m_cardTranspRect.top + 10.0f, m_backdropSegRects[0].left - 10.0f, m_cardTranspRect.top + 34.0f), br.Get());
        br->SetColor(macui::kTextSecondaryD2D());
        PCWSTR trSub = maci18n::Pick(
            lang,
            L"Synced across Finder, Monitor & Terminal",
            L"Synchronis\u00e9 : Finder, Moniteur & Terminal",
            L"\u540c\u6b65\u81f3\u8bbf\u8fbe\u3001\u76d1\u89c6\u5668\u4e0e\u7ec8\u7aef");
        rt->DrawTextW(trSub, static_cast<UINT32>(wcslen(trSub)), m_fontSmall.Get(),
                      D2D1::RectF(m_cardTranspRect.left + 18.0f, m_cardTranspRect.top + 30.0f, m_backdropSegRects[0].left - 10.0f, m_cardTranspRect.top + 48.0f), br.Get());

        D2D1_RECT_F fullBSeg = D2D1::RectF(m_backdropSegRects[0].left, m_backdropSegRects[0].top, m_backdropSegRects[3].right, m_backdropSegRects[3].bottom);
        macui::DrawLiquidGlassPill(rt, br.Get(), fullBSeg, 7.0f, false, false, effAccentRgb);
        PCWSTR bmLabels[4] = {
            maci18n::Pick(lang, L"Opaque", L"Opaque", L"\u4e0d\u900f\u660e"),
            maci18n::Pick(lang, L"Acrylic", L"Acrylique", L"\u4e9a\u514b\u529b"),
            L"HyperGlass",
            L"UltraGlass",
        };
        for (int i = 0; i < 4; i++) {
            bool act = (i < 3) ? (m_theme.backdropMode == i) : (m_theme.backdropMode == 3);
            if (act) {
                br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_backdropSegRects[i], 6.0f, 6.0f), br.Get());
            }
            br->SetColor(act ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(bmLabels[i], static_cast<UINT32>(wcslen(bmLabels[i])), m_fontSmall.Get(), m_backdropSegRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        if (m_theme.backdropMode >= 2) {
            const bool isUg = (m_theme.backdropMode == 3);
            auto pctStr = [](float v) { return std::to_wstring(static_cast<int>(v * 100.0f + 0.5f)) + L"%"; };
            if (isUg) {
                const int trPct = static_cast<int>(std::clamp(m_theme.ugTransparency, 0.0f, 1.0f) * 100.0f + 0.5f);
                drawSlider(m_sldUgTranspRect,
                           maci18n::Pick(lang, L"UltraGlass Transparency", L"Transparence UltraGlass", L"UltraGlass \u900f\u660e\u5ea6"),
                           m_theme.ugTransparency,
                           std::to_wstring(trPct) + L"%");
            }
            const float fVal = isUg ? m_theme.ugFrost : m_theme.hgFrost;
            const float rVal = isUg ? m_theme.ugRefraction : m_theme.hgRefraction;
            const float tVal = isUg ? m_theme.ugTint : m_theme.hgTint;
            const float sVal = isUg ? m_theme.ugSaturation : m_theme.hgSaturation;
            drawSlider(m_sldHgFrostRect, maci18n::Pick(lang, L"Frost (Blur)", L"Givre (Flou)", L"\u78e8\u7802 (\u6a21\u7cca)"), fVal, pctStr(fVal));
            drawSlider(m_sldHgRefractRect, maci18n::Pick(lang, L"Refraction", L"R\u00e9fraction", L"\u6298\u5c04"), rVal, pctStr(rVal));
            drawSlider(m_sldHgTintRect, maci18n::Pick(lang, L"Tint", L"Teinte", L"\u7740\u8272"), tVal, pctStr(tVal));
            float satNorm = std::clamp((sVal - 0.5f) / 1.3f, 0.0f, 1.0f);
            drawSlider(m_sldHgSatRect, maci18n::Pick(lang, L"Saturation", L"Saturation", L"\u9971\u548c\u5ea6"), satNorm, pctStr(sVal));
            br->SetColor(macui::kTextPrimaryD2D());
            PCWSTR frzLbl = maci18n::Pick(lang, L"Freeze unfocused (0% GPU/CPU)", L"Geler en arri\u00e8re-plan (0% GPU/CPU)", L"\u5931\u7126\u51bb\u7ed3 (0% GPU/CPU)");
            rt->DrawTextW(frzLbl, static_cast<UINT32>(wcslen(frzLbl)), m_fontLabel.Get(),
                          D2D1::RectF(m_cardTranspRect.left + 18.0f, m_hgFreezeToggleRect.top - 4.0f,
                                      m_hgFreezeToggleRect.left - 12.0f, m_hgFreezeToggleRect.bottom + 4.0f), br.Get());
            drawToggle(m_hgFreezeToggleRect, m_theme.hgFreezeUnfocused);
        } else if (m_theme.backdropMode == 1) {
            const int trPct = static_cast<int>(std::clamp(m_theme.transparency, 0.0f, 1.0f) * 100.0f + 0.5f);
            drawSlider(m_sldTranspRect,
                       maci18n::Pick(lang, L"Glass Transparency", L"Transparence du verre", L"\u73bb\u7483\u900f\u660e\u5ea6"),
                       m_theme.transparency,
                       std::to_wstring(trPct) + L"%");
        }

        if (m_sysTransp.HasBlocker()) {
            D2D1_ROUNDED_RECT bRr = D2D1::RoundedRect(m_sysTranspBannerRect, 8.0f, 8.0f);
            br->SetColor(macui::D2DColor(0xFFB830, 0.12f));
            rt->FillRoundedRectangle(bRr, br.Get());
            br->SetColor(macui::D2DColor(0xFFB830, 0.34f));
            rt->DrawRoundedRectangle(bRr, br.Get(), 1.0f);

            WCHAR warnGlyph = L'\uE7BA';
            br->SetColor(macui::D2DColor(0xFFCA52, 0.96f));
            if (m_fontGlyph) {
                rt->DrawTextW(&warnGlyph, 1, m_fontGlyph.Get(),
                              D2D1::RectF(m_sysTranspBannerRect.left + 8.0f, m_sysTranspBannerRect.top,
                                          m_sysTranspBannerRect.left + 28.0f, m_sysTranspBannerRect.bottom),
                              br.Get());
            }

            PCWSTR warnMsg = nullptr;
            PCWSTR warnBtn = nullptr;
            if (!m_sysTransp.windowsTransparencyEnabled) {
                warnMsg = maci18n::Pick(
                    lang,
                    L"Windows Transparency Effects are OFF (blocks Acrylic & Island Glass)",
                    L"Transparence Windows d\u00e9sactiv\u00e9e (bloque Acrylique et Island)",
                    L"Windows \u900f\u660e\u6548\u679c\u5df2\u5173\u95ed\uff08\u4e9a\u514b\u529b\u4e0e\u7075\u52a8\u5c9b\u73bb\u7483\u4e0d\u53ef\u7528\uff09");
                warnBtn = maci18n::Pick(lang, L"Enable now", L"Activer", L"\u7acb\u5373\u5f00\u542f");
            } else if (m_sysTransp.energySaverOn) {
                warnMsg = maci18n::Pick(
                    lang,
                    L"Windows Energy Saver is ON (disables Acrylic & Island Glass)",
                    L"\u00c9conomiseur d'\u00e9nergie actif (d\u00e9sactive Acrylique et Island)",
                    L"Windows \u8282\u80fd\u6a21\u5f0f\u5df2\u5f00\u542f\uff08\u7cfb\u7edf\u7981\u7528\u4e9a\u514b\u529b\u4e0e\u73bb\u7483\uff09");
                warnBtn = maci18n::Pick(lang, L"Power Settings", L"Alimentation", L"\u7535\u6e90\u8bbe\u7f6e");
            } else {
                warnMsg = maci18n::Pick(
                    lang,
                    L"Windows High Contrast is ON (disables system glass)",
                    L"Contraste \u00e9lev\u00e9 Windows actif (d\u00e9sactive le verre)",
                    L"Windows \u9ad8\u5bf9\u6bd4\u5ea6\u5df2\u5f00\u542f\uff08\u7981\u7528\u7cfb\u7edf\u73bb\u7483\uff09");
                warnBtn = maci18n::Pick(lang, L"Settings", L"Param\u00e8tres", L"\u6253\u5f00\u8bbe\u7f6e");
            }

            br->SetColor(macui::D2DColor(0xFFE3A1, 0.96f));
            ComPtr<IDWriteInlineObject> ellipsis;
            m_dw->CreateEllipsisTrimmingSign(m_fontSmall.Get(), &ellipsis);
            DWRITE_TRIMMING prevTrim{};
            ComPtr<IDWriteInlineObject> prevSign;
            m_fontSmall->GetTrimming(&prevTrim, &prevSign);
            if (ellipsis) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                m_fontSmall->SetTrimming(&trim, ellipsis.Get());
            }
            rt->DrawTextW(warnMsg, static_cast<UINT32>(wcslen(warnMsg)), m_fontSmall.Get(),
                          D2D1::RectF(m_sysTranspBannerRect.left + 32.0f, m_sysTranspBannerRect.top,
                                      m_sysTranspBtnRect.left - 8.0f, m_sysTranspBannerRect.bottom),
                          br.Get());
            m_fontSmall->SetTrimming(&prevTrim, prevSign.Get());

            macui::DrawLiquidGlassPill(rt, br.Get(), m_sysTranspBtnRect, 6.0f, false, m_hoverId == 97, effAccentRgb);
            br->SetColor(macui::kTextPrimaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(warnBtn, static_cast<UINT32>(wcslen(warnBtn)), m_fontSmall.Get(), m_sysTranspBtnRect, br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Card 2.8: macOS Icon Pack
        drawCard(m_cardIconPackRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR ipTitle = maci18n::Pick(
            lang,
            L"macOS Icon Pack",
            L"Pack d'ic\u00f4nes macOS",
            L"macOS \u56fe\u6807\u5305");
        rt->DrawTextW(ipTitle, static_cast<UINT32>(wcslen(ipTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardIconPackRect.left + 18.0f, m_cardIconPackRect.top + 10.0f, m_cardIconPackRect.right - 18.0f, m_cardIconPackRect.top + 34.0f), br.Get());
        br->SetColor(macui::kTextSecondaryD2D());
        PCWSTR ipSub = maci18n::Pick(
            lang,
            L"Optional icons for folders, files and Desktop (supports custom PNG overrides)",
            L"Ic\u00f4nes optionnelles pour dossiers, fichiers et Bureau (surcharges PNG)",
            L"\u53ef\u9009\u7684\u6587\u4ef6\u5939\u3001\u6587\u4ef6\u4e0e\u684c\u9762\u56fe\u6807\uff08\u652f\u6301\u81ea\u5b9a\u4e49 PNG \u8986\u76d6\uff09");
        rt->DrawTextW(ipSub, static_cast<UINT32>(wcslen(ipSub)), m_fontSmall.Get(),
                      D2D1::RectF(m_cardIconPackRect.left + 18.0f, m_cardIconPackRect.top + 28.0f, m_cardIconPackRect.right - 18.0f, m_cardIconPackRect.top + 44.0f), br.Get());

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR ipF = maci18n::Pick(
            lang,
            L"Use macOS icons in Finder",
            L"Utiliser les ic\u00f4nes macOS dans le Finder",
            L"\u5728\u8bbf\u8fbe\u4e2d\u4f7f\u7528 macOS \u56fe\u6807");
        rt->DrawTextW(ipF, static_cast<UINT32>(wcslen(ipF)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardIconPackRect.left + 18.0f, m_cardIconPackRect.top + 46.0f, m_iconFinderToggleRect.left - 12.0f, m_cardIconPackRect.top + 72.0f), br.Get());
        drawToggle(m_iconFinderToggleRect, m_theme.macosIconsFinder);

        PCWSTR ipD = maci18n::Pick(
            lang,
            L"Apply to Desktop icons",
            L"Appliquer aussi sur le Bureau",
            L"\u540c\u65f6\u5e94\u7528\u4e8e\u684c\u9762\u56fe\u6807");
        rt->DrawTextW(ipD, static_cast<UINT32>(wcslen(ipD)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardIconPackRect.left + 18.0f, m_cardIconPackRect.top + 80.0f, m_iconDesktopToggleRect.left - 12.0f, m_cardIconPackRect.top + 106.0f), br.Get());
        drawToggle(m_iconDesktopToggleRect, m_theme.macosIconsDesktop);

        PCWSTR ipT = maci18n::Pick(
            lang,
            L"Accent-tinted folders (macOS Tahoe)",
            L"Dossiers teint\u00e9s selon l'accent (macOS Tahoe)",
            L"\u968f\u5f3a\u8c03\u8272\u7740\u8272\u6587\u4ef6\u5939\uff08macOS Tahoe\uff09");
        rt->DrawTextW(ipT, static_cast<UINT32>(wcslen(ipT)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardIconPackRect.left + 18.0f, m_cardIconPackRect.top + 114.0f, m_iconTintToggleRect.left - 12.0f, m_cardIconPackRect.top + 140.0f), br.Get());
        drawToggle(m_iconTintToggleRect, m_theme.macosFolderTint);

        macui::DrawLiquidGlassPill(rt, br.Get(), m_btnOpenIconsDirRect, 7.0f, false, m_hoverId == 73, effAccentRgb);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR openDirLbl = maci18n::Pick(
            lang,
            L"Open Custom Icons Folder",
            L"Ouvrir le dossier d'ic\u00f4nes perso",
            L"\u6253\u5f00\u81ea\u5b9a\u4e49\u56fe\u6807\u6587\u4ef6\u5939");
        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawTextW(openDirLbl, static_cast<UINT32>(wcslen(openDirLbl)), m_fontSmall.Get(), m_btnOpenIconsDirRect, br.Get());
        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        // Card 2.9: Window Control Buttons
        drawCard(m_cardWinBtnRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR wbTitle = maci18n::Pick(lang, L"Window Buttons", L"Boutons de fen\u00eatre", L"\u7a97\u53e3\u6309\u94ae");
        rt->DrawTextW(wbTitle, static_cast<UINT32>(wcslen(wbTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardWinBtnRect.left + 18.0f, m_cardWinBtnRect.top + 12.0f, m_winBtnPreviewRect.left - 12.0f, m_cardWinBtnRect.top + 38.0f), br.Get());

        // Live preview pill
        macui::DrawLiquidGlassPill(rt, br.Get(), m_winBtnPreviewRect, 8.0f, false, false, effAccentRgb);
        {
            const float prevMidX = (m_winBtnPreviewRect.left + m_winBtnPreviewRect.right) * 0.5f;
            const float prevOriginX = (m_theme.windowBtnStyle == 1)
                ? (prevMidX - 30.0f)
                : (prevMidX - 26.2f);
            const float prevCy = (m_winBtnPreviewRect.top + m_winBtnPreviewRect.bottom) * 0.5f;
            const float prevHoverAnim = (m_previewHoverAct >= 0) ? 1.0f : 0.0f;
            macui::DrawWindowButtons(m_d2d.Get(), rt, prevCy, true, prevHoverAnim, m_previewHoverAct,
                                     m_theme.windowBtnStyle, m_theme.windowBtnOrder, false, prevOriginX);
        }

        br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawLine(D2D1::Point2F(m_cardWinBtnRect.left + 18.0f, m_cardWinBtnRect.top + 43.0f),
                     D2D1::Point2F(m_cardWinBtnRect.right - 18.0f, m_cardWinBtnRect.top + 43.0f), br.Get(), 1.0f);

        // Row 1: Style (macOS | Windows)
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR stLbl = maci18n::Pick(lang, L"Button style", L"Style des boutons", L"\u6309\u94ae\u6837\u5f0f");
        rt->DrawTextW(stLbl, static_cast<UINT32>(wcslen(stLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardWinBtnRect.left + 18.0f, m_cardWinBtnRect.top + 48.0f, m_winBtnStyleSegRects[0].left - 12.0f, m_cardWinBtnRect.top + 74.0f), br.Get());
        D2D1_RECT_F fullStyleSeg = D2D1::RectF(m_winBtnStyleSegRects[0].left, m_winBtnStyleSegRects[0].top,
                                                m_winBtnStyleSegRects[1].right, m_winBtnStyleSegRects[1].bottom);
        macui::DrawLiquidGlassPill(rt, br.Get(), fullStyleSeg, 7.0f, false, false, effAccentRgb);
        PCWSTR styleNames[2] = {L"macOS", L"Windows"};
        for (int i = 0; i < 2; i++) {
            bool act = (m_theme.windowBtnStyle == i);
            if (act) {
                br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_winBtnStyleSegRects[i], 6.0f, 6.0f), br.Get());
            }
            br->SetColor(act ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(styleNames[i], static_cast<UINT32>(wcslen(styleNames[i])), m_fontSmall.Get(), m_winBtnStyleSegRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 2: Order preset (macOS | Windows)
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR opLbl = maci18n::Pick(lang, L"Order preset", L"Ordre pr\u00e9d\u00e9fini", L"\u9884\u8bbe\u987a\u5e8f");
        rt->DrawTextW(opLbl, static_cast<UINT32>(wcslen(opLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardWinBtnRect.left + 18.0f, m_cardWinBtnRect.top + 84.0f, m_winBtnOrderPresetRects[0].left - 12.0f, m_cardWinBtnRect.top + 110.0f), br.Get());
        D2D1_RECT_F fullOpSeg = D2D1::RectF(m_winBtnOrderPresetRects[0].left, m_winBtnOrderPresetRects[0].top,
                                             m_winBtnOrderPresetRects[1].right, m_winBtnOrderPresetRects[1].bottom);
        macui::DrawLiquidGlassPill(rt, br.Get(), fullOpSeg, 7.0f, false, false, effAccentRgb);
        const bool isMacOrd = (m_theme.windowBtnOrder[0] == 0 && m_theme.windowBtnOrder[1] == 1 && m_theme.windowBtnOrder[2] == 2);
        const bool isWinOrd = (m_theme.windowBtnOrder[0] == 1 && m_theme.windowBtnOrder[1] == 2 && m_theme.windowBtnOrder[2] == 0);
        PCWSTR opNames[2] = {L"macOS", L"Windows"};
        bool opAct[2] = {isMacOrd, isWinOrd};
        for (int i = 0; i < 2; i++) {
            if (opAct[i]) {
                br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_winBtnOrderPresetRects[i], 6.0f, 6.0f), br.Get());
            }
            br->SetColor(opAct[i] ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(opNames[i], static_cast<UINT32>(wcslen(opNames[i])), m_fontSmall.Get(), m_winBtnOrderPresetRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Row 3: Interactive custom order slots + swap arrows
        br->SetColor(macui::kTextSecondaryD2D());
        PCWSTR hintLbl = maci18n::Pick(
            lang,
            L"Custom order (click two slots or \u21C4 to swap)",
            L"Ordre personnalis\u00e9 (cliquez 2 boutons ou \u21C4 pour inverser)",
            L"\u81ea\u5b9a\u4e49\u987a\u5e8f\uff08\u70b9\u51fb\u4e24\u4e2a\u4f4d\u7f6e\u6216 \u21C4 \u4e92\u6362\uff09");
        rt->DrawTextW(hintLbl, static_cast<UINT32>(wcslen(hintLbl)), m_fontSmall.Get(),
                      D2D1::RectF(m_cardWinBtnRect.left + 18.0f, m_cardWinBtnRect.top + 118.0f, m_cardWinBtnRect.right - 18.0f, m_cardWinBtnRect.top + 140.0f), br.Get());

        static const uint32_t kActOrbColors[3] = {0xFF5F57, 0xFEBC2E, 0x28C840};
        PCWSTR actLabels[3] = {
            maci18n::Pick(lang, L"Close", L"Fermer", L"\u5173\u95ed"),
            maci18n::Pick(lang, L"Minimize", L"R\u00e9duire", L"\u6700\u5c0f\u5316"),
            maci18n::Pick(lang, L"Maximize", L"Agrandir", L"\u6700\u5927\u5316"),
        };
        ComPtr<ID2D1StrokeStyle> slotRoundStroke;
        if (m_theme.windowBtnStyle == 1 && m_d2d) {
            m_d2d->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_LINE_JOIN_ROUND),
                nullptr, 0, &slotRoundStroke);
        }
        for (int i = 0; i < 3; i++) {
            const int act = std::clamp(m_theme.windowBtnOrder[i], 0, 2);
            const bool sel = (m_selectedBtnSlot == i);
            const bool hov = (m_hoverId == 86 + i);
            macui::DrawLiquidGlassPill(rt, br.Get(), m_winBtnSlotRects[i], 8.0f, sel, hov, effAccentRgb);
            const float cy = (m_winBtnSlotRects[i].top + m_winBtnSlotRects[i].bottom) * 0.5f;
            const float ix = m_winBtnSlotRects[i].left + 16.0f;
            if (m_theme.windowBtnStyle == 1) {
                br->SetColor(macui::D2DColor(sel || hov ? 0xFFFFFF : 0xEDEFF5, sel || hov ? 0.96f : 0.80f));
                if (act == 1) {
                    const float ly = std::floor(cy) + 0.5f;
                    rt->DrawLine(D2D1::Point2F(ix - 4.2f, ly), D2D1::Point2F(ix + 4.2f, ly), br.Get(), 1.25f, slotRoundStroke.Get());
                } else if (act == 2) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix - 3.9f, cy - 3.9f, ix + 3.9f, cy + 3.9f), 1.3f, 1.3f), br.Get(), 1.25f, slotRoundStroke.Get());
                } else {
                    rt->DrawLine(D2D1::Point2F(ix - 3.7f, cy - 3.7f), D2D1::Point2F(ix + 3.7f, cy + 3.7f), br.Get(), 1.3f, slotRoundStroke.Get());
                    rt->DrawLine(D2D1::Point2F(ix + 3.7f, cy - 3.7f), D2D1::Point2F(ix - 3.7f, cy + 3.7f), br.Get(), 1.3f, slotRoundStroke.Get());
                }
            } else {
                br->SetColor(macui::D2DColor(kActOrbColors[act], 0.96f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ix, cy), 5.0f, 5.0f), br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.28f));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ix, cy), 5.0f, 5.0f), br.Get(), 0.8f);
            }
            br->SetColor(sel ? accent : macui::kTextPrimaryD2D());
            D2D1_RECT_F tr = D2D1::RectF(ix + 10.0f, m_winBtnSlotRects[i].top, m_winBtnSlotRects[i].right - 6.0f, m_winBtnSlotRects[i].bottom);
            rt->DrawTextW(actLabels[act], static_cast<UINT32>(wcslen(actLabels[act])), m_fontSmall.Get(), tr, br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        for (int i = 0; i < 2; i++) {
            const bool hov = (m_hoverId == 84 + i);
            macui::DrawLiquidGlassPill(rt, br.Get(), m_winBtnSwapRects[i], 7.0f, false, hov, effAccentRgb);
            br->SetColor(hov ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(L"\u21C4", 1, m_fontSmall.Get(), m_winBtnSwapRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Card 3: General
        drawCard(m_cardGenRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR genTitle = maci18n::Pick(lang, L"General", L"G\u00e9n\u00e9ral", L"\u5e38\u89c4");
        rt->DrawTextW(genTitle, static_cast<UINT32>(wcslen(genTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 12.0f, m_cardGenRect.right - 18.0f, m_cardGenRect.top + 38.0f), br.Get());

        br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawLine(D2D1::Point2F(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 44.0f),
                     D2D1::Point2F(m_cardGenRect.right - 18.0f, m_cardGenRect.top + 44.0f), br.Get(), 1.0f);

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR defLbl = maci18n::Pick(lang, L"Set MacFinder as default file manager", L"D\u00e9finir MacFinder par d\u00e9faut", L"\u5c06 MacFinder \u8bbe\u4e3a\u9ed8\u8ba4\u6587\u4ef6\u7ba1\u7406\u5668");
        rt->DrawTextW(defLbl, static_cast<UINT32>(wcslen(defLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 44.0f, m_defaultFmToggleRect.left - 12.0f, m_cardGenRect.top + 74.0f), br.Get());
        drawToggle(m_defaultFmToggleRect, m_isDefaultFm);

        PCWSTR hidLbl = maci18n::Pick(lang, L"Show hidden files and folders", L"Afficher les fichiers et dossiers cach\u00e9s", L"\u663e\u793a\u9690\u85cf\u6587\u4ef6\u548c\u6587\u4ef6\u5939");
        rt->DrawTextW(hidLbl, static_cast<UINT32>(wcslen(hidLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 80.0f, m_hiddenToggleRect.left - 12.0f, m_cardGenRect.top + 110.0f), br.Get());
        drawToggle(m_hiddenToggleRect, m_showHidden);

        PCWSTR shelfLbl = maci18n::Pick(lang, L"Enable File Shelf (drop tray)", L"Activer l'\u00e9tag\u00e8re de fichiers (Shelf)", L"\u542f\u7528\u6587\u4ef6\u6682\u5b58\u67b6 (Shelf)");
        rt->DrawTextW(shelfLbl, static_cast<UINT32>(wcslen(shelfLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 116.0f, m_shelfToggleRect.left - 12.0f, m_cardGenRect.top + 146.0f), br.Get());
        drawToggle(m_shelfToggleRect, m_prefs.shelfEnabled);

        PCWSTR wsLbl = maci18n::Pick(lang, L"Enable saved tab Workspaces", L"Activer les espaces d'onglets sauvegard\u00e9s", L"\u542f\u7528\u6807\u7b7e\u5de5\u4f5c\u533a");
        rt->DrawTextW(wsLbl, static_cast<UINT32>(wcslen(wsLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 152.0f, m_workspacesToggleRect.left - 12.0f, m_cardGenRect.top + 182.0f), br.Get());
        drawToggle(m_workspacesToggleRect, m_prefs.workspacesEnabled);

        PCWSTR cbLbl = maci18n::Pick(lang, L"Show cloud sync badges", L"Afficher les badges de synchro cloud", L"\u663e\u793a\u4e91\u540c\u6b65\u89d2\u6807");
        rt->DrawTextW(cbLbl, static_cast<UINT32>(wcslen(cbLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 188.0f, m_cloudBadgesToggleRect.left - 12.0f, m_cardGenRect.top + 218.0f), br.Get());
        drawToggle(m_cloudBadgesToggleRect, m_prefs.cloudBadgesEnabled);

        PCWSTR qfLbl = maci18n::Pick(lang, L"Quick Paths: favorite folders", L"Chemins fr\u00e9quents : dossiers favoris", L"\u5e38\u7528\u8def\u5f84\uff1a\u6536\u85cf\u6587\u4ef6\u5939");
        rt->DrawTextW(qfLbl, static_cast<UINT32>(wcslen(qfLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 224.0f, m_quickFavToggleRect.left - 12.0f, m_cardGenRect.top + 254.0f), br.Get());
        drawToggle(m_quickFavToggleRect, m_prefs.quickPathsFavoritesEnabled);

        PCWSTR rfLbl = maci18n::Pick(lang, L"Quick Paths: recent files", L"Chemins fr\u00e9quents : fichiers r\u00e9cents", L"\u5e38\u7528\u8def\u5f84\uff1a\u6700\u8fd1\u6253\u5f00\u7684\u6587\u4ef6");
        rt->DrawTextW(rfLbl, static_cast<UINT32>(wcslen(rfLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 260.0f, m_recentFilesToggleRect.left - 12.0f, m_cardGenRect.top + 290.0f), br.Get());
        drawToggle(m_recentFilesToggleRect, m_prefs.recentFilesEnabled);

        PCWSTR vmLbl = maci18n::Pick(lang, L"Current view mode", L"Mode d'affichage actuel", L"\u5f53\u524d\u89c6\u56fe\u6a21\u5f0f");
        rt->DrawTextW(vmLbl, static_cast<UINT32>(wcslen(vmLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardGenRect.left + 18.0f, m_cardGenRect.top + 294.0f, m_viewSegRects[0].left - 12.0f, m_cardGenRect.top + 322.0f), br.Get());

        D2D1_RECT_F fullSeg = D2D1::RectF(m_viewSegRects[0].left, m_viewSegRects[0].top, m_viewSegRects[2].right, m_viewSegRects[2].bottom);
        macui::DrawLiquidGlassPill(rt, br.Get(), fullSeg, 7.0f, false, false, effAccentRgb);
        PCWSTR vmNames[3] = {
            maci18n::Pick(lang, L"Details", L"D\u00e9tails", L"\u8be6\u7ec6"),
            maci18n::Pick(lang, L"Grid", L"Grille", L"\u7f51\u683c"),
            maci18n::Pick(lang, L"Photos", L"Photos", L"\u7167\u7247"),
        };
        for (int i = 0; i < 3; i++) {
            bool act = (m_viewMode == i);
            if (act) {
                br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_viewSegRects[i], 6.0f, 6.0f), br.Get());
            }
            br->SetColor(act ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(vmNames[i], static_cast<UINT32>(wcslen(vmNames[i])), m_fontSmall.Get(), m_viewSegRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Card 4: Context Menu (backdrop style + extensible optional right-click items)
        drawCard(m_cardCtxMenuRect);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR ctxTitle = maci18n::Pick(lang, L"Context Menu", L"Menu contextuel", L"\u53f3\u952e\u83dc\u5355");
        rt->DrawTextW(ctxTitle, static_cast<UINT32>(wcslen(ctxTitle)), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 12.0f,
                                  m_cardCtxMenuRect.right - 18.0f, m_cardCtxMenuRect.top + 38.0f), br.Get());
        br->SetColor(macui::kTextSecondaryD2D());
        PCWSTR ctxSub = maci18n::Pick(
            lang,
            L"Menu backdrop style and optional right-click items",
            L"Style d'arri\u00e8re-plan et options du menu clic droit",
            L"\u53f3\u952e\u83dc\u5355\u80cc\u666f\u6837\u5f0f\u4e0e\u53ef\u9009\u9879");
        rt->DrawTextW(ctxSub, static_cast<UINT32>(wcslen(ctxSub)), m_fontSmall.Get(),
                      D2D1::RectF(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 36.0f,
                                  m_cardCtxMenuRect.right - 18.0f, m_cardCtxMenuRect.top + 56.0f), br.Get());

        br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawLine(D2D1::Point2F(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 62.0f),
                     D2D1::Point2F(m_cardCtxMenuRect.right - 18.0f, m_cardCtxMenuRect.top + 62.0f), br.Get(), 1.0f);

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR ctxBgLbl = maci18n::Pick(lang, L"Backdrop", L"Arri\u00e8re-plan", L"\u80cc\u666f\u6837\u5f0f");
        rt->DrawTextW(ctxBgLbl, static_cast<UINT32>(wcslen(ctxBgLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 68.0f,
                                  m_ctxBackdropSegRects[0].left - 10.0f, m_cardCtxMenuRect.top + 98.0f), br.Get());
        {
            D2D1_RECT_F fullCSeg = D2D1::RectF(m_ctxBackdropSegRects[0].left, m_ctxBackdropSegRects[0].top,
                                               m_ctxBackdropSegRects[4].right, m_ctxBackdropSegRects[4].bottom);
            macui::DrawLiquidGlassPill(rt, br.Get(), fullCSeg, 7.0f, false, false, effAccentRgb);
            PCWSTR cmLabels[5] = {
                maci18n::Pick(lang, L"Auto", L"Auto", L"\u81ea\u52a8"),
                maci18n::Pick(lang, L"Opaque", L"Opaque", L"\u4e0d\u900f\u660e"),
                maci18n::Pick(lang, L"Acrylic", L"Acrylique", L"\u4e9a\u514b\u529b"),
                L"HyperGlass",
                L"UltraGlass",
            };
            for (int i = 0; i < 5; i++) {
                const bool act = (m_theme.menuBackdropMode == (i - 1));
                if (act) {
                    br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(m_ctxBackdropSegRects[i], 6.0f, 6.0f), br.Get());
                }
                br->SetColor(act ? accent : macui::kTextSecondaryD2D());
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(cmLabels[i], static_cast<UINT32>(wcslen(cmLabels[i])), m_fontSmall.Get(),
                              m_ctxBackdropSegRects[i], br.Get());
                m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }

        br->SetColor(macui::D2DColor(0xFFFFFF, 0.06f));
        rt->DrawLine(D2D1::Point2F(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 106.0f),
                     D2D1::Point2F(m_cardCtxMenuRect.right - 18.0f, m_cardCtxMenuRect.top + 106.0f), br.Get(), 1.0f);

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR xmLbl = maci18n::Pick(
            lang,
            L"Send with Xiaomi Share",
            L"Envoyer avec Xiaomi Share",
            L"\u4f7f\u7528\u5c0f\u7c73\u4e92\u4f20\u53d1\u9001");
        rt->DrawTextW(xmLbl, static_cast<UINT32>(wcslen(xmLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardCtxMenuRect.left + 18.0f, m_cardCtxMenuRect.top + 112.0f,
                                  m_ctxXiaomiToggleRect.left - 12.0f, m_cardCtxMenuRect.top + 142.0f), br.Get());
        drawToggle(m_ctxXiaomiToggleRect, m_prefs.ctxShowXiaomiShare);

        // Card 5: Updates
        drawCard(m_cardUpdateRect);
        br->SetColor(macui::kTextPrimaryD2D());
        std::wstring updTitle = maci18n::Pick(lang, L"Updates  \u00B7  v", L"Mises \u00e0 jour  \u00B7  v", L"\u66f4\u65b0  \u00B7  v");
        updTitle += ISLANDSHELL_VERSION;
        rt->DrawTextW(updTitle.c_str(), static_cast<UINT32>(updTitle.size()), m_fontCardTitle.Get(),
                      D2D1::RectF(m_cardUpdateRect.left + 18.0f, m_cardUpdateRect.top + 12.0f,
                                  m_btnCheckUpdateRect.left - 12.0f, m_cardUpdateRect.top + 38.0f), br.Get());

        macui::DrawLiquidGlassPill(rt, br.Get(), m_btnCheckUpdateRect, 8.0f, false, m_hoverId == 56, effAccentRgb);
        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR chkLbl = maci18n::Pick(lang, L"Check for updates", L"V\u00e9rifier", L"\u68c0\u67e5\u66f4\u65b0");
        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawTextW(chkLbl, static_cast<UINT32>(wcslen(chkLbl)), m_fontSmall.Get(), m_btnCheckUpdateRect, br.Get());
        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawLine(D2D1::Point2F(m_cardUpdateRect.left + 18.0f, m_cardUpdateRect.top + 48.0f),
                     D2D1::Point2F(m_cardUpdateRect.right - 18.0f, m_cardUpdateRect.top + 48.0f), br.Get(), 1.0f);

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR srcLbl = maci18n::Pick(lang, L"Update source", L"Source de mise \u00e0 jour", L"\u66f4\u65b0\u6e90");
        rt->DrawTextW(srcLbl, static_cast<UINT32>(wcslen(srcLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardUpdateRect.left + 18.0f, m_cardUpdateRect.top + 56.0f,
                                  m_updSrcSegRects[0].left - 12.0f, m_cardUpdateRect.top + 86.0f), br.Get());
        D2D1_RECT_F fullUpdSeg = D2D1::RectF(m_updSrcSegRects[0].left, m_updSrcSegRects[0].top,
                                             m_updSrcSegRects[2].right, m_updSrcSegRects[2].bottom);
        macui::DrawLiquidGlassPill(rt, br.Get(), fullUpdSeg, 7.0f, false, false, effAccentRgb);
        PCWSTR updNames[3] = {
            maci18n::Pick(lang, L"Auto", L"Auto", L"\u81ea\u52a8"),
            L"GitHub",
            L"GitCode",
        };
        for (int i = 0; i < 3; i++) {
            const bool act = (static_cast<int>(m_updSettings.source) == i);
            if (act) {
                br->SetColor(macui::GetThemeSelectionFillD2D(m_theme));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_updSrcSegRects[i], 6.0f, 6.0f), br.Get());
            }
            br->SetColor(act ? accent : macui::kTextSecondaryD2D());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawTextW(updNames[i], static_cast<UINT32>(wcslen(updNames[i])), m_fontSmall.Get(), m_updSrcSegRects[i], br.Get());
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        br->SetColor(macui::kTextPrimaryD2D());
        PCWSTR acLbl = maci18n::Pick(lang, L"Check automatically (daily)",
                                     L"V\u00e9rifier automatiquement (1/jour)",
                                     L"\u6bcf\u65e5\u81ea\u52a8\u68c0\u67e5\u66f4\u65b0");
        rt->DrawTextW(acLbl, static_cast<UINT32>(wcslen(acLbl)), m_fontLabel.Get(),
                      D2D1::RectF(m_cardUpdateRect.left + 18.0f, m_cardUpdateRect.top + 102.0f,
                                  m_updAutoToggleRect.left - 12.0f, m_cardUpdateRect.top + 132.0f), br.Get());
        drawToggle(m_updAutoToggleRect, m_updSettings.autoCheck);

        rt->SetTransform(D2D1::Matrix3x2F::Identity());

        // Subtle scrollbar thumb when content exceeds viewport height
        if (m_contentH > viewH + 2.0f) {
            float maxScroll = m_contentH - viewH;
            float thumbH = std::clamp((viewH / m_contentH) * viewH, 28.0f, viewH - 16.0f);
            float thumbY = (m_scrollY / maxScroll) * (viewH - thumbH);
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.24f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(viewW - 8.0f, thumbY + 4.0f, viewW - 3.5f, thumbY + thumbH - 4.0f), 2.5f, 2.5f), br.Get());
        }
        m_autoScroll.DrawIndicator(rt, br.Get(), effAccentRgb);
    }

    bool ok = false;
    if (targetDc) ok = m_surface.EndAndBlit(targetDc);
    else {
        HDC hdc = GetDC(m_hwnd);
        ok = m_surface.EndAndBlit(hdc);
        ReleaseDC(m_hwnd, hdc);
    }
    if (!ok) {
        DiscardD2D();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

int FinderSettingsView::HitId(float x, float y) const {
    if (PtIn(m_backBtnRect, x, y)) return 100;
    if (PtIn(m_gradToggleRect, x, y)) return 98;
    for (int i = 0; i < 4; i++) if (PtIn(m_backdropSegRects[i], x, y)) return 92 + i;
    if (m_theme.backdropMode >= 2 && PtIn(m_hgFreezeToggleRect, x, y)) return 99;
    if (m_sysTransp.HasBlocker() && PtIn(m_sysTranspBtnRect, x, y)) return 97;
    if (PtIn(m_transpToggleRect, x, y)) return 96;
    if (PtIn(m_btnAddRect, x, y)) return 1;
    if (PtIn(m_btnRemRect, x, y)) return 2;
    if (PtIn(m_btnRandRect, x, y)) return 3;
    if (PtIn(m_grainPillRect, x, y)) return 4;
    if (PtIn(m_btnResetRect, x, y)) return 5;
    for (int i = 0; i < 6; i++) if (PtIn(m_presetRects[i], x, y)) return 10 + i;
    for (int i = 0; i < 9; i++) if (PtIn(m_swatchRects[i], x, y)) return 30 + i;
    if (PtIn(m_defaultFmToggleRect, x, y)) return 50;
    if (PtIn(m_hiddenToggleRect, x, y)) return 51;
    if (PtIn(m_shelfToggleRect, x, y)) return 52;
    if (PtIn(m_workspacesToggleRect, x, y)) return 53;
    if (PtIn(m_cloudBadgesToggleRect, x, y)) return 54;
    if (PtIn(m_quickFavToggleRect, x, y)) return 64;
    if (PtIn(m_recentFilesToggleRect, x, y)) return 65;
    for (int i = 0; i < 5; i++) if (PtIn(m_ctxBackdropSegRects[i], x, y)) return 110 + i;
    if (PtIn(m_ctxXiaomiToggleRect, x, y)) return 55;
    if (PtIn(m_btnCheckUpdateRect, x, y)) return 56;
    for (int i = 0; i < 3; i++) if (PtIn(m_updSrcSegRects[i], x, y)) return 57 + i;
    if (PtIn(m_updAutoToggleRect, x, y)) return 63;
    for (int i = 0; i < 3; i++) if (PtIn(m_viewSegRects[i], x, y)) return 60 + i;
    if (PtIn(m_iconFinderToggleRect, x, y)) return 70;
    if (PtIn(m_iconDesktopToggleRect, x, y)) return 71;
    if (PtIn(m_iconTintToggleRect, x, y)) return 72;
    if (PtIn(m_btnOpenIconsDirRect, x, y)) return 73;
    for (int i = 0; i < 2; i++) if (PtIn(m_winBtnStyleSegRects[i], x, y)) return 80 + i;
    for (int i = 0; i < 2; i++) if (PtIn(m_winBtnOrderPresetRects[i], x, y)) return 82 + i;
    for (int i = 0; i < 2; i++) if (PtIn(m_winBtnSwapRects[i], x, y)) return 84 + i;
    for (int i = 0; i < 3; i++) if (PtIn(m_winBtnSlotRects[i], x, y)) return 86 + i;
    return 0;
}

LRESULT CALLBACK FinderSettingsView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<FinderSettingsView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<FinderSettingsView*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT FinderSettingsView::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            m_autoScroll.Stop(m_hwnd);
            StopScrollTimer();
            m_scrollPacer.Shutdown();
            return 0;
        case WM_SIZE: {
            ComputeLayout(macui::PxToDip(LOWORD(lParam), m_dpiScale));
            float vh = macui::PxToDip(HIWORD(lParam), m_dpiScale);
            m_scrollY = std::clamp(m_scrollY, 0.0f, std::max(0.0f, m_contentH - vh));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_APP_SET_SCROLL_TICK: {
            if (!m_scrollTimerRunning || !m_autoScroll.active) {
                StopScrollTimer();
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
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            float target = m_scrollY;
            m_autoScroll.Step(m_hwnd, m_dpiScale, dtSec, m_scrollY, target, std::max(0.0f, m_contentH - vh));
            Paint();
            m_scrollPacer.AckTick();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
            }
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            m_scrollY = std::clamp(m_scrollY - (delta / 120.0f) * 60.0f, 0.0f, std::max(0.0f, m_contentH - vh));
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MBUTTONDOWN: {
            SetFocus(m_hwnd);
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_autoScroll.Begin(m_hwnd, dx, dy, std::max(0.0f, m_contentH - vh))) {
                StartScrollTimer();
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            if (m_autoScroll.OnMiddleUp(m_hwnd)) {
                StopScrollTimer();
                Paint();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            break;
        }
        case WM_KILLFOCUS: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
            }
            break;
        }
        case WM_CAPTURECHANGED: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            SetFocus(m_hwnd);
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale) + m_scrollY;
            if (PtIn(m_padRect, dx, dy)) {
                int best = m_selectedDot;
                float bestDist = 1e9f;
                for (int i = 0; i < m_theme.colorCount; i++) {
                    float px = m_padRect.left + m_theme.dotX[i] * (m_padRect.right - m_padRect.left);
                    float py = m_padRect.top + m_theme.dotY[i] * (m_padRect.bottom - m_padRect.top);
                    float d = (dx - px) * (dx - px) + (dy - py) * (dy - py);
                    if (d < bestDist) { bestDist = d; best = i; }
                }
                if (best >= 0 && best < m_theme.colorCount) m_selectedDot = best;
                m_dragMode = 1;
                SetCapture(m_hwnd);
                UpdateDotFromPad(dx, dy);
                return 0;
            }
            auto applySliderValue = [&](int mode, float mx) {
                const D2D1_RECT_F& r =
                    (mode == 2)  ? m_sldLightRect :
                    (mode == 3)  ? m_sldIntRect :
                    (mode == 4)  ? m_sldAngleRect :
                    (mode == 5)  ? m_sldTranspRect :
                    (mode == 6)  ? m_sldHgFrostRect :
                    (mode == 7)  ? m_sldHgRefractRect :
                    (mode == 8)  ? m_sldHgTintRect :
                    (mode == 9)  ? m_sldHgSatRect :
                                   m_sldUgTranspRect;
                const float denom = std::max(1.0f, r.right - r.left);
                const float t = std::clamp((mx - r.left) / denom, 0.0f, 1.0f);
                const bool isUg = (m_theme.backdropMode == 3);
                if (mode == 2) {
                    m_theme.dotLightness[m_selectedDot] = 0.12f + t * (0.85f - 0.12f);
                    float h = m_theme.dotX[m_selectedDot] * 360.0f;
                    float s = std::clamp(1.0f - m_theme.dotY[m_selectedDot] * 0.88f, 0.12f, 1.0f);
                    float v = std::clamp(0.32f + m_theme.dotLightness[m_selectedDot] * 0.90f, 0.35f, 1.0f);
                    m_theme.colors[m_selectedDot] = macui::RgbFromHsv(h, s, v);
                } else if (mode == 3) {
                    m_theme.intensity = 0.15f + t * (0.90f - 0.15f);
                } else if (mode == 4) {
                    m_theme.angleDeg = t * 360.0f;
                } else if (mode == 5) {
                    m_theme.transparency = t;
                } else if (mode == 6) {
                    (isUg ? m_theme.ugFrost : m_theme.hgFrost) = t;
                } else if (mode == 7) {
                    (isUg ? m_theme.ugRefraction : m_theme.hgRefraction) = t;
                } else if (mode == 8) {
                    (isUg ? m_theme.ugTint : m_theme.hgTint) = t;
                } else if (mode == 9) {
                    (isUg ? m_theme.ugSaturation : m_theme.hgSaturation) = 0.5f + t * 1.3f;
                } else if (mode == 10) {
                    m_theme.ugTransparency = t;
                }
                NotifyTheme(false);
            };
            auto beginSlider = [&](int mode) {
                m_dragMode = mode;
                SetCapture(m_hwnd);
                applySliderValue(mode, dx);
            };
            if (PtIn(m_sldLightRect, dx, dy)) { beginSlider(2); return 0; }
            if (PtIn(m_sldIntRect, dx, dy)) { beginSlider(3); return 0; }
            if (PtIn(m_sldAngleRect, dx, dy)) { beginSlider(4); return 0; }
            if (m_theme.backdropMode == 1 && PtIn(m_sldTranspRect, dx, dy)) {
                beginSlider(5); return 0;
            }
            if (m_theme.backdropMode == 3 && PtIn(m_sldUgTranspRect, dx, dy)) {
                beginSlider(10); return 0;
            }
            if (m_theme.backdropMode >= 2) {
                if (PtIn(m_sldHgFrostRect, dx, dy)) { beginSlider(6); return 0; }
                if (PtIn(m_sldHgRefractRect, dx, dy)) { beginSlider(7); return 0; }
                if (PtIn(m_sldHgTintRect, dx, dy)) { beginSlider(8); return 0; }
                if (PtIn(m_sldHgSatRect, dx, dy)) { beginSlider(9); return 0; }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (m_autoScroll.active) {
                m_autoScroll.UpdateCursor(m_hwnd, m_dpiScale);
                return 0;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale) + m_scrollY;
            if (m_dragMode == 1) { UpdateDotFromPad(dx, dy); return 0; }
            if (m_dragMode >= 2 && m_dragMode <= 10) {
                const D2D1_RECT_F& r =
                    (m_dragMode == 2)  ? m_sldLightRect :
                    (m_dragMode == 3)  ? m_sldIntRect :
                    (m_dragMode == 4)  ? m_sldAngleRect :
                    (m_dragMode == 5)  ? m_sldTranspRect :
                    (m_dragMode == 6)  ? m_sldHgFrostRect :
                    (m_dragMode == 7)  ? m_sldHgRefractRect :
                    (m_dragMode == 8)  ? m_sldHgTintRect :
                    (m_dragMode == 9)  ? m_sldHgSatRect :
                                         m_sldUgTranspRect;
                const float denom = std::max(1.0f, r.right - r.left);
                const float t = std::clamp((dx - r.left) / denom, 0.0f, 1.0f);
                const bool isUg = (m_theme.backdropMode == 3);
                if (m_dragMode == 2) {
                    m_theme.dotLightness[m_selectedDot] = 0.12f + t * (0.85f - 0.12f);
                    float h = m_theme.dotX[m_selectedDot] * 360.0f;
                    float s = std::clamp(1.0f - m_theme.dotY[m_selectedDot] * 0.88f, 0.12f, 1.0f);
                    float v = std::clamp(0.32f + m_theme.dotLightness[m_selectedDot] * 0.90f, 0.35f, 1.0f);
                    m_theme.colors[m_selectedDot] = macui::RgbFromHsv(h, s, v);
                } else if (m_dragMode == 3) {
                    m_theme.intensity = 0.15f + t * (0.90f - 0.15f);
                } else if (m_dragMode == 4) {
                    m_theme.angleDeg = t * 360.0f;
                } else if (m_dragMode == 5) {
                    m_theme.transparency = t;
                } else if (m_dragMode == 6) {
                    (isUg ? m_theme.ugFrost : m_theme.hgFrost) = t;
                } else if (m_dragMode == 7) {
                    (isUg ? m_theme.ugRefraction : m_theme.hgRefraction) = t;
                } else if (m_dragMode == 8) {
                    (isUg ? m_theme.ugTint : m_theme.hgTint) = t;
                } else if (m_dragMode == 9) {
                    (isUg ? m_theme.ugSaturation : m_theme.hgSaturation) = 0.5f + t * 1.3f;
                } else if (m_dragMode == 10) {
                    m_theme.ugTransparency = t;
                }
                NotifyTheme(false);
                return 0;
            }
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            int newPrevAct = -1;
            if (PtIn(m_winBtnPreviewRect, dx, dy)) {
                const float prevMidX = (m_winBtnPreviewRect.left + m_winBtnPreviewRect.right) * 0.5f;
                const float prevOriginX = (m_theme.windowBtnStyle == 1)
                    ? (prevMidX - 30.0f)
                    : (prevMidX - 26.2f);
                const float prevCy = (m_winBtnPreviewRect.top + m_winBtnPreviewRect.bottom) * 0.5f;
                newPrevAct = macui::HitTestWindowButtons(dx, dy, prevCy, m_theme.windowBtnStyle, m_theme.windowBtnOrder, prevOriginX);
            }
            int hid = HitId(dx, dy);
            if (hid != m_hoverId || newPrevAct != m_previewHoverAct) {
                m_hoverId = hid;
                m_previewHoverAct = newPrevAct;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hid != 0 ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverId != 0 || m_previewHoverAct != -1) {
                m_hoverId = 0;
                m_previewHoverAct = -1;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            if (m_dragMode != 0) {
                m_dragMode = 0;
                ReleaseCapture();
                NotifyTheme(true);
                return 0;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale) + m_scrollY;
            int id = HitId(dx, dy);
            if (id == 100) {
                if (m_cb.onCloseRequested) m_cb.onCloseRequested();
            } else if (id == 98) {
                m_theme.enabled = !m_theme.enabled;
                NotifyTheme(true);
            } else if (id >= 92 && id <= 95) {
                const int sel = id - 92;
                m_theme.backdropMode = (sel == 3) ? 3 : sel;
                m_theme.transparencyEnabled = (m_theme.backdropMode != 0);
                NotifyTheme(true);
            } else if (id >= 110 && id <= 114) {
                m_theme.menuBackdropMode = (id - 110) - 1;
                NotifyTheme(true);
            } else if (id == 99) {
                m_theme.hgFreezeUnfocused = !m_theme.hgFreezeUnfocused;
                NotifyTheme(true);
            } else if (id == 96) {
                m_theme.transparencyEnabled = !m_theme.transparencyEnabled;
                m_theme.backdropMode = m_theme.transparencyEnabled ? 1 : 0;
                NotifyTheme(true);
            } else if (id == 97) {
                if (!m_sysTransp.windowsTransparencyEnabled) {
                    macui::EnableWindowsTransparencyEffects();
                    m_sysTransp = macui::QuerySystemTransparencyStatus();
                    RECT rc{};
                    GetClientRect(m_hwnd, &rc);
                    ComputeLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    if (m_parent && IsWindow(m_parent)) {
                        PostMessageW(m_parent, WM_SETTINGCHANGE, 0, 0);
                    }
                } else if (m_sysTransp.energySaverOn) {
                    ShellExecuteW(m_hwnd, L"open", L"ms-settings:powersleep", nullptr, nullptr, SW_SHOWNORMAL);
                } else {
                    ShellExecuteW(m_hwnd, L"open", L"ms-settings:easeofaccess-highcontrast", nullptr, nullptr, SW_SHOWNORMAL);
                }
            } else if (id == 1 && m_theme.colorCount < 3) {
                int idx = m_theme.colorCount++;
                m_theme.dotX[idx] = std::fmod(m_theme.dotX[0] + 0.33f * idx, 1.0f);
                m_theme.dotY[idx] = 0.28f + 0.25f * (idx % 2);
                m_theme.dotLightness[idx] = 0.45f;
                m_theme.colors[idx] = macui::RgbFromHsv(m_theme.dotX[idx] * 360.0f, 0.72f, 0.72f);
                m_selectedDot = idx;
                m_theme.enabled = true;
                NotifyTheme(true);
            } else if (id == 2 && m_theme.colorCount > 1) {
                m_theme.colorCount--;
                if (m_selectedDot >= m_theme.colorCount) m_selectedDot = m_theme.colorCount - 1;
                NotifyTheme(true);
            } else if (id == 3) {
                static uint32_t seed = 0x9E3779B9u;
                seed = seed * 1664525u + 1013904223u + GetTickCount();
                float baseHue = static_cast<float>((seed >> 8) % 360);
                m_theme.enabled = true;
                m_theme.colorCount = 3;
                for (int i = 0; i < 3; i++) {
                    float h = std::fmod(baseHue + i * 48.0f + ((i == 2) ? 140.0f : 0.0f), 360.0f);
                    m_theme.dotX[i] = h / 360.0f;
                    m_theme.dotY[i] = 0.18f + i * 0.20f;
                    m_theme.dotLightness[i] = (i == 0) ? 0.56f : ((i == 1) ? 0.42f : 0.26f);
                    m_theme.colors[i] = macui::RgbFromHsv(h, 0.78f - i * 0.10f, 0.34f + m_theme.dotLightness[i] * 0.85f);
                }
                m_theme.angleDeg = static_cast<float>(90 + (seed % 90));
                NotifyTheme(true);
            } else if (id == 4) {
                if (m_theme.grain < 0.05f) m_theme.grain = 0.10f;
                else if (m_theme.grain < 0.16f) m_theme.grain = 0.22f;
                else m_theme.grain = 0.0f;
                NotifyTheme(true);
            } else if (id == 5) {
                m_theme = macui::GradientTheme{};
                m_selectedDot = 0;
                m_selectedBtnSlot = -1;
                NotifyTheme(true);
            } else if (id >= 10 && id < 16) {
                const auto& pr = macui::kGradientPresets[id - 10];
                m_theme.enabled = pr.enabled;
                m_theme.colorCount = pr.colorCount;
                for (int i = 0; i < 3; i++) {
                    m_theme.colors[i] = pr.colors[i];
                    m_theme.dotX[i] = pr.dotX[i];
                    m_theme.dotY[i] = pr.dotY[i];
                    m_theme.dotLightness[i] = pr.dotLightness[i];
                }
                m_theme.angleDeg = pr.angleDeg;
                m_theme.intensity = pr.intensity;
                m_theme.grain = pr.grain;
                m_selectedDot = 0;
                NotifyTheme(true);
            } else if (id >= 30 && id < 39) {
                if (id == 30) {
                    m_theme.autoAccent = true;
                } else {
                    m_theme.autoAccent = false;
                    m_theme.accentRgb = macui::kAccentSwatches[id - 31];
                }
                NotifyTheme(true);
            } else if (id == 50) {
                m_isDefaultFm = !m_isDefaultFm;
                if (m_cb.onToggleDefaultFm) m_cb.onToggleDefaultFm(m_isDefaultFm);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 51) {
                m_showHidden = !m_showHidden;
                if (m_cb.onToggleHidden) m_cb.onToggleHidden(m_showHidden);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 52) {
                m_prefs.shelfEnabled = !m_prefs.shelfEnabled;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 53) {
                m_prefs.workspacesEnabled = !m_prefs.workspacesEnabled;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 54) {
                m_prefs.cloudBadgesEnabled = !m_prefs.cloudBadgesEnabled;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 55) {
                m_prefs.ctxShowXiaomiShare = !m_prefs.ctxShowXiaomiShare;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 64) {
                m_prefs.quickPathsFavoritesEnabled = !m_prefs.quickPathsFavoritesEnabled;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 65) {
                m_prefs.recentFilesEnabled = !m_prefs.recentFilesEnabled;
                SaveFinderPrefs(m_prefs);
                if (m_cb.onPrefsChanged) m_cb.onPrefsChanged(m_prefs);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 56) {
                macupdater::LaunchMacUpdater();
            } else if (id >= 57 && id <= 59) {
                m_updSettings.source = static_cast<macupdater::UpdateSource>(id - 57);
                macupdater::SaveUpdaterSettings(m_updSettings);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 63) {
                m_updSettings.autoCheck = !m_updSettings.autoCheck;
                macupdater::SaveUpdaterSettings(m_updSettings);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id >= 60 && id < 63) {
                m_viewMode = id - 60;
                if (m_cb.onChangeViewMode) m_cb.onChangeViewMode(m_viewMode);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (id == 70) {
                m_theme.macosIconsFinder = !m_theme.macosIconsFinder;
                NotifyTheme(true);
            } else if (id == 71) {
                m_theme.macosIconsDesktop = !m_theme.macosIconsDesktop;
                NotifyTheme(true);
            } else if (id == 72) {
                m_theme.macosFolderTint = !m_theme.macosFolderTint;
                NotifyTheme(true);
            } else if (id == 73) {
                macui::OpenCustomIconsFolder();
            } else if (id == 80 || id == 81) {
                m_theme.windowBtnStyle = id - 80;
                NotifyTheme(true);
            } else if (id == 82) {
                m_theme.windowBtnOrder[0] = 0;
                m_theme.windowBtnOrder[1] = 1;
                m_theme.windowBtnOrder[2] = 2;
                m_selectedBtnSlot = -1;
                NotifyTheme(true);
            } else if (id == 83) {
                m_theme.windowBtnOrder[0] = 1;
                m_theme.windowBtnOrder[1] = 2;
                m_theme.windowBtnOrder[2] = 0;
                m_selectedBtnSlot = -1;
                NotifyTheme(true);
            } else if (id == 84) {
                std::swap(m_theme.windowBtnOrder[0], m_theme.windowBtnOrder[1]);
                m_selectedBtnSlot = -1;
                NotifyTheme(true);
            } else if (id == 85) {
                std::swap(m_theme.windowBtnOrder[1], m_theme.windowBtnOrder[2]);
                m_selectedBtnSlot = -1;
                NotifyTheme(true);
            } else if (id >= 86 && id <= 88) {
                int slot = id - 86;
                if (m_selectedBtnSlot < 0) {
                    m_selectedBtnSlot = slot;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                } else if (m_selectedBtnSlot == slot) {
                    m_selectedBtnSlot = -1;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                } else {
                    std::swap(m_theme.windowBtnOrder[m_selectedBtnSlot], m_theme.windowBtnOrder[slot]);
                    m_selectedBtnSlot = -1;
                    NotifyTheme(true);
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (m_autoScroll.active) {
                    m_autoScroll.Stop(m_hwnd);
                    StopScrollTimer();
                    Paint();
                    return 0;
                }
                if (m_cb.onCloseRequested) m_cb.onCloseRequested();
                return 0;
            }
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
