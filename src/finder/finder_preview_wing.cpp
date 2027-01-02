#include "finder_preview_wing.h"
#include "finder_pdf.h"
#include "finder_tags.h"
#include "finder_thumbs.h"
#include "../mac_i18n.h"

#include <dwmapi.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kPreviewWingClass = L"MacFinder_PreviewWing";
constexpr UINT WM_APP_WING_READY = WM_APP + 411;
constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT_PTR kHideDebounceTimerId = 2;

constexpr float kWingWidthDip = 276.0f;
constexpr float kExteriorGapDip = 8.0f;
constexpr float kOverlayRightInsetDip = 14.0f;
constexpr float kOverlayTopOffsetDip = 90.0f;     // kTopChromeH (82) + 8
constexpr float kOverlayBottomOffsetDip = 40.0f;  // kStatusH (26) + 14
constexpr float kMinAnimWidthDip = 24.0f;
constexpr float kMinWingHeightDip = 260.0f;
constexpr float kHeaderDip = 40.0f;
constexpr float kFooterDip = 52.0f;
constexpr float kPadDip = 14.0f;

constexpr DWORD kOpenAnimMs = 190;
constexpr DWORD kCloseAnimMs = 145;
constexpr DWORD kCrossfadeMs = 140;

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

float EaseInCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t;
}

bool PtInD2DRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring LowerExtension(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    std::wstring ext = path.substr(dot);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

std::wstring UpperExtBadge(const std::wstring& path) {
    std::wstring ext = LowerExtension(path);
    if (ext.size() <= 1) return L"FILE";
    ext.erase(0, 1);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towupper(c));
    if (ext.size() > 6) ext = ext.substr(0, 6);
    return ext;
}

bool IsVideoExtension(const std::wstring& extLower) {
    return extLower == L".mp4" || extLower == L".mkv" || extLower == L".mov" ||
           extLower == L".avi" || extLower == L".webm" || extLower == L".wmv" ||
           extLower == L".m4v" || extLower == L".flv" || extLower == L".ts";
}

bool IsAudioExtension(const std::wstring& extLower) {
    return extLower == L".mp3" || extLower == L".wav" || extLower == L".flac" ||
           extLower == L".m4a" || extLower == L".ogg" || extLower == L".aac" ||
           extLower == L".wma";
}

std::wstring FormatMediaDuration(ULONGLONG ticks100ns) {
    if (ticks100ns == 0) return L"";
    ULONGLONG totalSec = ticks100ns / 10000000ULL;
    ULONGLONG h = totalSec / 3600;
    ULONGLONG m = (totalSec % 3600) / 60;
    ULONGLONG s = totalSec % 60;
    WCHAR buf[64]{};
    if (h > 0) std::swprintf(buf, ARRAYSIZE(buf), L"%llu:%02llu:%02llu", h, m, s);
    else std::swprintf(buf, ARRAYSIZE(buf), L"%02llu:%02llu", m, s);
    return buf;
}

D2D1_COLOR_F MultiplyAlpha(D2D1_COLOR_F c, float factor) {
    c.a *= std::clamp(factor, 0.0f, 1.0f);
    return c;
}

}  // namespace

FinderPreviewWing::~FinderPreviewWing() {
    m_loaderState->gen.fetch_add(1, std::memory_order_release);
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kAnimTimerId);
        KillTimer(m_hwnd, kHideDebounceTimerId);
    }
    DiscardD2D();
    m_hyperGlass.Detach();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool FinderPreviewWing::Create(HWND owner, const PreviewWingCallbacks& callbacks) {
    m_owner = owner;
    m_callbacks = callbacks;
    if (owner && IsWindow(owner)) {
        m_dpiScale = macui::GetWindowDpiScale(owner);
    }
    m_theme = macui::LoadGradientTheme();
    return EnsureCreated();
}

bool FinderPreviewWing::EnsureCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return true;
    if (!m_owner || !IsWindow(m_owner)) return false;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPreviewWingClass;
        RegisterClassExW(&wc);
        s_registered = true;
    }

    // WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE with no WS_CAPTION/WS_THICKFRAME guarantees
    // MacAnimHook.dll ignores it, Alt+Tab/Dock ignore it, and focus stays in Finder.
    // Never set WS_EX_LAYERED here — it destroys Win11 Acrylic composition.
    m_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kPreviewWingClass,
        L"",
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0,
        macui::DipToPx(kWingWidthDip, m_dpiScale),
        macui::DipToPx(420.0f, m_dpiScale),
        m_owner,
        nullptr,
        hInst,
        this);
    if (!m_hwnd) return false;

    m_dpiScale = macui::GetWindowDpiScale(m_hwnd);
    BOOL disableTrans = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disableTrans, sizeof(disableTrans));
    DWORD cornerPref = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(33), &cornerPref, sizeof(cornerPref));
    ApplyBackdrop(true);
    return true;
}

void FinderPreviewWing::ApplyBackdrop(bool forceRefresh) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    const bool wantHg = (m_theme.backdropMode >= 2);
    const bool hadHg = (m_lastBackdropMode >= 2);
    const bool wantAcrylic = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
    if (!wantHg) {
        m_needHgSurfaceBounce = false;
        m_hyperGlass.Detach();
    }
    if (forceRefresh || wantHg != hadHg || wantAcrylic != m_lastAcrylicEnabled) {
        if (wantHg && !hadHg && !IsWindowVisible(m_hwnd)) {
            m_needHgSurfaceBounce = true;
        }
        m_lastAcrylicEnabled = wantAcrylic;
        macui::ApplyMacLiquidGlassBackdrop(m_hwnd, MARGINS{-1, -1, -1, -1}, wantAcrylic, forceRefresh, wantHg);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    m_lastBackdropMode = m_theme.backdropMode;
    DWORD cornerPref = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(33), &cornerPref, sizeof(cornerPref));
    COLORREF rim = RGB(74, 80, 98);
    if (m_theme.enabled) {
        uint32_t acc = macui::GetEffectiveAccentRgb(m_theme);
        int r = std::clamp(74 + static_cast<int>(((acc >> 16) & 0xFF) - 74) / 6, 48, 128);
        int g = std::clamp(80 + static_cast<int>(((acc >> 8) & 0xFF) - 80) / 6, 52, 134);
        int b = std::clamp(98 + static_cast<int>((acc & 0xFF) - 98) / 6, 62, 152);
        rim = RGB(r, g, b);
    }
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    SyncHyperGlass(true);
}

void FinderPreviewWing::SyncHyperGlass(bool forceParams) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (m_theme.backdropMode >= 2) {
        const bool newlyAttached = !m_hyperGlass.IsAttached();
        if (m_hyperGlass.Attach(m_hwnd, false)) {
            if (newlyAttached || forceParams) {
                hyperglass::HyperGlassParams hp{};
                hp.frost = m_theme.hgFrost;
                hp.refraction = m_theme.hgRefraction;
                hp.tint = m_theme.hgTint;
                hp.saturation = m_theme.hgSaturation;
                if (m_theme.backdropMode == 3) {
                    hyperglass::ApplyUltraGlassTuning(hp, m_theme);
                }
                hp.freezeUnfocused = m_theme.hgFreezeUnfocused;
                hp.cornerRadiusPx = 11.0f * m_dpiScale;
                m_hyperGlass.SetParams(hp);
            }
            const bool visible = IsWindowVisible(m_hwnd) && m_animState != AnimState::Hidden;
            m_hyperGlass.SetCare(visible
                ? (m_ownerActive ? hyperglass::GlassCare::Front
                    : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind))
                : hyperglass::GlassCare::Hidden);
            if (visible) {
                m_hyperGlass.UpdateBounds();
                m_hyperGlass.RenderNow();
            }
        }
    } else {
        m_hyperGlass.Detach();
    }
}

void FinderPreviewWing::BounceHgSurfaceIfNeeded() {
    if (!m_needHgSurfaceBounce || m_theme.backdropMode < 2 || !m_hwnd || !IsWindowVisible(m_hwnd)) return;
    m_needHgSurfaceBounce = false;
    RECT wr{};
    if (GetWindowRect(m_hwnd, &wr)) {
        const UINT f = SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
        SetWindowPos(m_hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top + 1, f);
        SetWindowPos(m_hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, f);
    }
}

bool FinderPreviewWing::IsOpenOrOpening() const {
    return m_animState == AnimState::Opening || m_animState == AnimState::Open;
}

void FinderPreviewWing::SetTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    ApplyBackdrop(false);
    if (m_hwnd && IsWindowVisible(m_hwnd)) Paint();
}

void FinderPreviewWing::SetOwnerActive(bool active) {
    m_ownerActive = active;
    if (m_hyperGlass.IsAttached()) SyncHyperGlass(false);
}

void FinderPreviewWing::SetDpiScale(float dpiScale) {
    if (dpiScale <= 0.0f) return;
    if (std::fabs(dpiScale - m_dpiScale) < 0.001f) return;
    m_dpiScale = dpiScale;
    DiscardD2D();
    if (m_hyperGlass.IsAttached()) SyncHyperGlass(true);
    SyncToOwner();
}

void FinderPreviewWing::RefreshVisuals() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) Paint();
}

void FinderPreviewWing::EnsureD2D() {
    if (!m_d2dFactory) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    }
    if (!m_dwFactory) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf()));
    }
    if (m_dwFactory && !m_fontTitle) {
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.0f, L"", &m_fontBadge);
        if (m_fontBadge) {
            m_fontBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontBadge->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontBadge->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      13.0f, L"", &m_fontTitle);
        if (m_fontTitle) {
            m_fontTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            m_fontTitle->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_dwFactory->CreateEllipsisTrimmingSign(m_fontTitle.Get(), &m_titleEllipsis);
            if (m_titleEllipsis) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                m_fontTitle->SetTrimming(&trim, m_titleEllipsis.Get());
            }
        }

        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f, L"", &m_fontMetaKey);
        if (m_fontMetaKey) {
            m_fontMetaKey->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontMetaKey->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f, L"", &m_fontMetaVal);
        if (m_fontMetaVal) {
            m_fontMetaVal->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontMetaVal->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_fontMetaVal->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.5f, L"", &m_fontBtn);
        if (m_fontBtn) {
            m_fontBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontBtn->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontBtn->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.5f, L"", &m_fontBtnSmall);
        if (m_fontBtnSmall) {
            m_fontBtnSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontBtnSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontBtnSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        m_dwFactory->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.5f, L"", &m_fontGlyph12);
        if (m_fontGlyph12) {
            m_fontGlyph12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontGlyph12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        m_dwFactory->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      15.0f, L"", &m_fontGlyph16);
        if (m_fontGlyph16) {
            m_fontGlyph16->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontGlyph16->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void FinderPreviewWing::DiscardD2D() {
    m_bitmap.Reset();
    m_prevBitmap.Reset();
    m_glassSurface.Release();
    m_titleEllipsis.Reset();
    m_fontBadge.Reset();
    m_fontTitle.Reset();
    m_fontMetaKey.Reset();
    m_fontMetaVal.Reset();
    m_fontBtn.Reset();
    m_fontBtnSmall.Reset();
    m_fontGlyph12.Reset();
    m_fontGlyph16.Reset();
    m_dwFactory.Reset();
    m_d2dFactory.Reset();
}

FinderPreviewWing::Placement FinderPreviewWing::ComputePlacement(float progress) const {
    Placement out{};
    if (!m_owner || !IsWindow(m_owner)) return out;

    RECT ownerRc{};
    GetWindowRect(m_owner, &ownerRc);
    HMONITOR mon = MonitorFromWindow(m_owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        mi.rcWork = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    const int wingW = macui::DipToPx(kWingWidthDip, m_dpiScale);
    const int gapPx = macui::DipToPx(kExteriorGapDip, m_dpiScale);
    const int minAnimW = std::min(wingW, macui::DipToPx(kMinAnimWidthDip, m_dpiScale));
    const int minH = macui::DipToPx(kMinWingHeightDip, m_dpiScale);
    const bool useExterior = !IsZoomed(m_owner) && (ownerRc.right + gapPx + wingW <= mi.rcWork.right);
    out.isExterior = useExterior;

    float eased = (m_animState == AnimState::Closing) ? (1.0f - EaseInCubic(1.0f - progress))
                                                      : EaseOutCubic(progress);
    eased = std::clamp(eased, 0.0f, 1.0f);
    int curW = std::max(minAnimW, static_cast<int>(std::lround(wingW * (0.14f + 0.86f * eased))));

    if (useExterior) {
        int top = std::max<int>(mi.rcWork.top, ownerRc.top);
        int bottom = std::min<int>(mi.rcWork.bottom, ownerRc.bottom);
        if (bottom - top < minH) {
            bottom = std::min<int>(mi.rcWork.bottom, top + minH);
        }
        int fullLeft = ownerRc.right + gapPx;
        out.fullRect = {fullLeft, top, fullLeft + wingW, bottom};

        int curLeft = ownerRc.right + static_cast<int>(std::lround(gapPx * eased));
        if (curLeft + curW > mi.rcWork.right) {
            curW = std::max(minAnimW, static_cast<int>(mi.rcWork.right - curLeft));
        }
        out.animRect = {curLeft, top, curLeft + curW, bottom};
    } else {
        const int rightInset = macui::DipToPx(8.0f + kOverlayRightInsetDip, m_dpiScale);
        const int topOff = macui::DipToPx(kOverlayTopOffsetDip, m_dpiScale);
        const int botOff = macui::DipToPx(kOverlayBottomOffsetDip, m_dpiScale);
        int right = ownerRc.right - rightInset;
        int top = ownerRc.top + topOff;
        int bottom = ownerRc.bottom - botOff;
        if (bottom - top < minH) {
            bottom = std::min<int>(ownerRc.bottom - 8, top + minH);
        }
        out.fullRect = {right - wingW, top, right, bottom};
        out.animRect = {right - curW, top, right, bottom};
    }
    return out;
}

void FinderPreviewWing::PositionWindowForProgress(float progress) {
    if (!m_hwnd || !IsWindow(m_hwnd) || !m_owner || !IsWindow(m_owner)) return;
    Placement pl = ComputePlacement(progress);
    m_lastIsExterior = pl.isExterior;
    int x = pl.animRect.left;
    int y = pl.animRect.top;
    int w = std::max<int>(1, pl.animRect.right - pl.animRect.left);
    int h = std::max<int>(1, pl.animRect.bottom - pl.animRect.top);
    SetWindowPos(m_hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    if (m_hyperGlass.IsAttached()) m_hyperGlass.UpdateBounds();
}

void FinderPreviewWing::EnsureAnimTimer() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (!m_animTimerRunning) {
        SetTimer(m_hwnd, kAnimTimerId, 12, nullptr);
        m_animTimerRunning = true;
    }
}

void FinderPreviewWing::StopAnimTimerIfIdle() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    bool needAnim = (m_animState == AnimState::Opening || m_animState == AnimState::Closing || m_crossfading);
    if (!needAnim && m_animTimerRunning) {
        KillTimer(m_hwnd, kAnimTimerId);
        m_animTimerRunning = false;
    }
}

void FinderPreviewWing::ShowForItem(const FinderItem& item, bool forceReload) {
    if (!EnsureCreated() || !m_owner || !IsWindow(m_owner)) return;
    if (IsIconic(m_owner) || !IsWindowVisible(m_owner)) return;

    KillTimer(m_hwnd, kHideDebounceTimerId);

    const bool sameItem = !m_currentPath.empty() && _wcsicmp(m_currentPath.c_str(), item.fullPath.c_str()) == 0;
    if (sameItem && !forceReload) {
        m_item = item;
        m_tagId = GetFileTag(item.fullPath);
        if (m_animState == AnimState::Hidden || m_animState == AnimState::Closing) {
            m_animState = AnimState::Opening;
            m_animStartProg = m_openProgress;
            m_animStartTick = GetTickCount64();
            m_animDurationMs = kOpenAnimMs;
            PositionWindowForProgress(m_openProgress);
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
            BounceHgSurfaceIfNeeded();
            SyncHyperGlass(false);
            EnsureAnimTimer();
        }
        Paint();
        return;
    }

    // Preserve previous bitmap for smooth crossfade when switching A -> B while already visible.
    if ((m_animState == AnimState::Open || m_animState == AnimState::Opening) && m_bitmap) {
        m_prevBitmap = m_bitmap;
        m_prevPxW = m_pxW;
        m_prevPxH = m_pxH;
    } else {
        m_prevBitmap.Reset();
        m_prevPxW = m_prevPxH = 0;
    }
    m_crossfading = false;
    m_crossfadeProgress = 1.0f;

    m_item = item;
    m_currentPath = item.fullPath;
    std::wstring extLow = LowerExtension(item.fullPath);
    m_extBadge = UpperExtBadge(item.fullPath);
    m_isVideo = IsVideoExtension(extLow);
    m_isPdf = IsPdfExt(item.fullPath);
    m_tagId = GetFileTag(item.fullPath);

    m_pixels.clear();
    m_bitmap.Reset();
    m_pxW = m_pxH = m_origW = m_origH = m_pageCount = 0;
    m_durationTicks = 0;
    m_loading = true;
    m_loadStartTick = GetTickCount64();

    StartLoadForCurrentItem();

    if (m_animState == AnimState::Hidden || m_animState == AnimState::Closing) {
        m_animState = AnimState::Opening;
        m_animStartProg = m_openProgress;
        m_animStartTick = GetTickCount64();
        m_animDurationMs = kOpenAnimMs;
        PositionWindowForProgress(m_openProgress);
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        BounceHgSurfaceIfNeeded();
        SyncHyperGlass(false);
        EnsureAnimTimer();
    } else {
        PositionWindowForProgress(m_openProgress);
    }
    Paint();
}

void FinderPreviewWing::StartLoadForCurrentItem() {
    const uint64_t gen = m_loaderState->gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    std::wstring path = m_currentPath;
    std::wstring extLow = LowerExtension(path);
    const bool isPdf = IsPdfExt(path);
    const bool queryMediaProps = IsVideoExtension(extLow) || IsAudioExtension(extLow);
    HWND notify = m_hwnd;
    const int targetPx = macui::DipToPx(480.0f, m_dpiScale);
    auto shared = m_loaderState;

    std::thread([shared, gen, path, isPdf, queryMediaProps, targetPx, notify]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        LoadPayload pay;
        pay.gen = gen;
        pay.fullPath = path;

        if (isPdf) {
            RenderPdfPageBgra(path, targetPx, pay.bgraPixels, pay.pxW, pay.pxH, pay.pageCount, 0);
        } else {
            QueryImageDimensions(path, pay.origW, pay.origH);

            if (queryMediaProps || pay.origW == 0) {
                ComPtr<IPropertyStore> ps;
                if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                                IID_PPV_ARGS(&ps))) && ps) {
                    PROPVARIANT pv{};
                    PropVariantInit(&pv);
                    if (pay.origW == 0) {
                        if (SUCCEEDED(ps->GetValue(PKEY_Video_FrameWidth, &pv)) && pv.vt == VT_UI4 && pv.ulVal > 0) {
                            pay.origW = static_cast<int>(pv.ulVal);
                        }
                        PropVariantClear(&pv);
                        if (SUCCEEDED(ps->GetValue(PKEY_Video_FrameHeight, &pv)) && pv.vt == VT_UI4 && pv.ulVal > 0) {
                            pay.origH = static_cast<int>(pv.ulVal);
                        }
                        PropVariantClear(&pv);
                    }
                    if (queryMediaProps) {
                        if (SUCCEEDED(ps->GetValue(PKEY_Media_Duration, &pv)) && pv.vt == VT_UI8 && pv.uhVal.QuadPart > 0) {
                            pay.durationTicks = pv.uhVal.QuadPart;
                        }
                        PropVariantClear(&pv);
                    }
                }
            }

            if (shared->gen.load(std::memory_order_acquire) == gen) {
                HBITMAP hBmp = DecodeEmbeddedPreviewHBitmap(path, targetPx);
                if (!hBmp) hBmp = LoadShellThumbnailHBitmap(path, targetPx);
                if (hBmp) {
                    pay.bgraPixels = ExtractBgraPixels(hBmp, pay.pxW, pay.pxH);
                    DeleteObject(hBmp);
                }
            }
        }

        if (shared->gen.load(std::memory_order_acquire) == gen) {
            {
                std::lock_guard<std::mutex> lock(shared->mu);
                shared->pending = std::move(pay);
            }
            if (notify && IsWindow(notify)) {
                PostMessageW(notify, WM_APP_WING_READY, 0, 0);
            }
        }
        CoUninitialize();
    }).detach();
}

void FinderPreviewWing::ApplyLoadedPayload() {
    LoadPayload pay;
    {
        std::lock_guard<std::mutex> lock(m_loaderState->mu);
        pay = std::move(m_loaderState->pending);
    }
    if (pay.gen != m_loaderState->gen.load(std::memory_order_acquire)) return;
    if (_wcsicmp(pay.fullPath.c_str(), m_currentPath.c_str()) != 0) return;

    m_loading = false;
    m_pixels = std::move(pay.bgraPixels);
    m_pxW = pay.pxW;
    m_pxH = pay.pxH;
    m_origW = pay.origW;
    m_origH = pay.origH;
    m_pageCount = pay.pageCount;
    m_durationTicks = pay.durationTicks;
    m_bitmap.Reset();

    if (!m_pixels.empty()) {
        // Smooth bloom fade-in on fresh open (185ms) and crossfade on A -> B switch (140ms).
        m_crossfading = true;
        m_crossfadeProgress = 0.0f;
        m_crossfadeStartTick = GetTickCount64();
        m_crossfadeDurationMs = m_prevBitmap ? kCrossfadeMs : 185u;
        EnsureAnimTimer();
    } else {
        m_prevBitmap.Reset();
        m_crossfading = false;
        m_crossfadeProgress = 1.0f;
    }

    if (m_hwnd && IsWindowVisible(m_hwnd)) Paint();
}

void FinderPreviewWing::RequestHideDebounced(UINT delayMs) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (m_animState == AnimState::Hidden || m_animState == AnimState::Closing) return;
    SetTimer(m_hwnd, kHideDebounceTimerId, delayMs, nullptr);
}

void FinderPreviewWing::CloseAnimated() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    KillTimer(m_hwnd, kHideDebounceTimerId);
    m_loaderState->gen.fetch_add(1, std::memory_order_release);
    if (m_animState == AnimState::Hidden || m_animState == AnimState::Closing) return;

    m_animState = AnimState::Closing;
    m_animStartProg = m_openProgress;
    m_animStartTick = GetTickCount64();
    m_animDurationMs = kCloseAnimMs;
    EnsureAnimTimer();
}

void FinderPreviewWing::HideImmediate() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    KillTimer(m_hwnd, kHideDebounceTimerId);
    if (m_animTimerRunning) {
        KillTimer(m_hwnd, kAnimTimerId);
        m_animTimerRunning = false;
    }
    m_loaderState->gen.fetch_add(1, std::memory_order_release);
    m_animState = AnimState::Hidden;
    m_openProgress = 0.0f;
    m_crossfading = false;
    m_crossfadeProgress = 1.0f;
    m_prevBitmap.Reset();
    m_hoverZone = HitZone::None;
    ShowWindow(m_hwnd, SW_HIDE);
    if (m_hyperGlass.IsAttached()) m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
}

void FinderPreviewWing::SyncToOwner() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (!m_owner || !IsWindow(m_owner) || IsIconic(m_owner) || !IsWindowVisible(m_owner)) {
        HideImmediate();
        return;
    }
    if (m_animState == AnimState::Hidden) return;
    PositionWindowForProgress(m_openProgress);
    Paint();
}

void FinderPreviewWing::OnAnimTick() {
    ULONGLONG now = GetTickCount64();
    bool needPaint = false;

    if (m_animState == AnimState::Opening) {
        float t = m_animDurationMs > 0
            ? static_cast<float>(now - m_animStartTick) / static_cast<float>(m_animDurationMs)
            : 1.0f;
        if (t >= 1.0f) {
            m_openProgress = 1.0f;
            m_animState = AnimState::Open;
        } else {
            m_openProgress = m_animStartProg + (1.0f - m_animStartProg) * std::clamp(t, 0.0f, 1.0f);
        }
        PositionWindowForProgress(m_openProgress);
        needPaint = true;
    } else if (m_animState == AnimState::Closing) {
        float t = m_animDurationMs > 0
            ? static_cast<float>(now - m_animStartTick) / static_cast<float>(m_animDurationMs)
            : 1.0f;
        if (t >= 1.0f) {
            m_openProgress = 0.0f;
            m_animState = AnimState::Hidden;
            m_crossfading = false;
            m_prevBitmap.Reset();
            m_hoverZone = HitZone::None;
            ShowWindow(m_hwnd, SW_HIDE);
            if (m_hyperGlass.IsAttached()) m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
            StopAnimTimerIfIdle();
            return;
        }
        m_openProgress = m_animStartProg * (1.0f - std::clamp(t, 0.0f, 1.0f));
        PositionWindowForProgress(m_openProgress);
        needPaint = true;
    }

    if (m_crossfading) {
        const float dur = static_cast<float>(m_crossfadeDurationMs > 0 ? m_crossfadeDurationMs : kCrossfadeMs);
        float t = static_cast<float>(now - m_crossfadeStartTick) / dur;
        if (t >= 1.0f) {
            m_crossfadeProgress = 1.0f;
            m_crossfading = false;
            m_prevBitmap.Reset();
        } else {
            m_crossfadeProgress = EaseOutCubic(t);
        }
        needPaint = true;
    }

    StopAnimTimerIfIdle();
    if (needPaint && IsWindowVisible(m_hwnd)) Paint();
}

void FinderPreviewWing::ComputeLayout(float wingW, float wingH) {
    m_closeBtnRect = D2D1::RectF(wingW - 36.0f, 7.0f, wingW - 10.0f, 33.0f);

    float availForHero = std::max(140.0f, wingH - kHeaderDip - kFooterDip - 150.0f);
    float heroH = std::clamp(availForHero * 0.85f, 145.0f, 290.0f);
    if (wingH < 390.0f) {
        heroH = std::max(96.0f, wingH - kHeaderDip - kFooterDip - 140.0f);
    }
    m_heroRect = D2D1::RectF(kPadDip, kHeaderDip + 4.0f, wingW - kPadDip, kHeaderDip + 4.0f + heroH);

    float btnY = wingH - kFooterDip + 11.0f;
    float btnH = 30.0f;
    float gap = 8.0f;
    float totalBtnW = wingW - kPadDip * 2.0f - gap;
    float leftW = std::floor(totalBtnW * 0.56f);
    m_qlBtnRect = D2D1::RectF(kPadDip, btnY, kPadDip + leftW, btnY + btnH);
    m_openBtnRect = D2D1::RectF(kPadDip + leftW + gap, btnY, wingW - kPadDip, btnY + btnH);
}

FinderPreviewWing::HitZone FinderPreviewWing::HitTest(float dipX, float dipY) const {
    if (PtInD2DRect(m_closeBtnRect, dipX, dipY)) return HitZone::CloseBtn;
    if (PtInD2DRect(m_qlBtnRect, dipX, dipY)) return HitZone::QuickLookBtn;
    if (PtInD2DRect(m_openBtnRect, dipX, dipY)) return HitZone::OpenBtn;
    if (PtInD2DRect(m_heroRect, dipX, dipY)) return HitZone::HeroImage;
    return HitZone::None;
}

void FinderPreviewWing::Paint(HDC targetDc) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    EnsureD2D();
    if (!m_d2dFactory || !m_dwFactory) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = rc.right - rc.left;
    int pxH = rc.bottom - rc.top;
    if (pxW <= 0 || pxH <= 0) return;

    float curDipW = macui::PxToDip(pxW, m_dpiScale);
    float wingH = macui::PxToDip(pxH, m_dpiScale);
    ComputeLayout(kWingWidthDip, wingH);

    HDC hdc = targetDc ? targetDc : GetDC(m_hwnd);
    if (!hdc) return;

    ID2D1DCRenderTarget* rt = m_glassSurface.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
    if (rt) {
        ComPtr<ID2D1SolidColorBrush> br;
        rt->CreateSolidColorBrush(macui::D2DColor(0xFFFFFF, 1.0f), &br);
        if (br) {
            const maci18n::UiLang lang = maci18n::GetUiLang();
            const bool isHg = (m_theme.backdropMode >= 2);
            const bool acrylicOn = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
            const D2D1_COLOR_F accent = macui::GetThemeAccentD2D(m_theme, 1.0f);
            const D2D1_RECT_F localRect = D2D1::RectF(0, 0, curDipW, wingH);

            // Align gradient space with Finder owner window so Zen/Arc colors flow seamlessly.
            D2D1_RECT_F alignedOwnerRect = D2D1::RectF(-kWingWidthDip * 2.0f, 0.0f, curDipW, wingH);
            if (m_owner && IsWindow(m_owner)) {
                RECT ownerRc{}, selfRc{};
                GetWindowRect(m_owner, &ownerRc);
                GetWindowRect(m_hwnd, &selfRc);
                alignedOwnerRect = D2D1::RectF(
                    macui::PxToDip(ownerRc.left - selfRc.left, m_dpiScale),
                    macui::PxToDip(ownerRc.top - selfRc.top, m_dpiScale),
                    macui::PxToDip(ownerRc.right - selfRc.left, m_dpiScale),
                    macui::PxToDip(ownerRc.bottom - selfRc.top, m_dpiScale));
            }
            macui::FillThemeGradientBackdrop(rt, alignedOwnerRect, localRect, m_theme, 1.0f, true);

            // Exterior mode keeps glass airy; Overlay mode uses richer frosted scrim so Size column never bleeds through.
            const bool isTintHg = (m_theme.backdropMode == 3);
            float veilAlpha = isTintHg
                ? (m_lastIsExterior ? 0.38f : 0.68f) * m_theme.UltraScrimScale()
                : isHg
                ? (m_lastIsExterior ? 0.08f : 0.36f)
                : (m_lastIsExterior ? (acrylicOn ? 0.30f : 0.58f) : (acrylicOn ? 0.78f : 0.94f));
            br->SetColor(macui::D2DColor(0x0A0D14, veilAlpha));
            rt->FillRectangle(localRect, br.Get());

            // Subtle ambient accent glow from top edge.
            D2D1_GRADIENT_STOP glowStops[2]{
                {0.0f, MultiplyAlpha(accent, 0.11f)},
                {1.0f, MultiplyAlpha(accent, 0.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> glowCol;
            if (SUCCEEDED(rt->CreateGradientStopCollection(glowStops, 2, &glowCol)) && glowCol) {
                ComPtr<ID2D1RadialGradientBrush> glowBr;
                D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rp = D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(curDipW * 0.5f, 0.0f), D2D1::Point2F(0, 0),
                    std::max(140.0f, curDipW * 0.95f), 170.0f);
                if (SUCCEEDED(rt->CreateRadialGradientBrush(rp, glowCol.Get(), &glowBr)) && glowBr) {
                    rt->FillRectangle(D2D1::RectF(0, 0, curDipW, 180.0f), glowBr.Get());
                }
            }

            // Content slides smoothly without squishing during drawer unfold.
            float contentAlpha = std::clamp((m_openProgress - 0.12f) / 0.88f, 0.0f, 1.0f);
            float tx = m_lastIsExterior ? (curDipW - kWingWidthDip) : 0.0f;
            rt->SetTransform(D2D1::Matrix3x2F::Translation(tx, 0.0f));

            // 1. Header: extension badge + tag dot + close button
            {
                float badgeW = std::clamp(22.0f + static_cast<float>(m_extBadge.size()) * 6.8f, 44.0f, 76.0f);
                D2D1_RECT_F badgeRc = D2D1::RectF(kPadDip, 10.0f, kPadDip + badgeW, 30.0f);
                br->SetColor(MultiplyAlpha(accent, 0.22f * contentAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 6.0f, 6.0f), br.Get());
                br->SetColor(MultiplyAlpha(accent, 0.42f * contentAlpha));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(badgeRc, 6.0f, 6.0f), br.Get(), 1.0f);
                br->SetColor(macui::D2DColor(0xF5F8FF, 0.95f * contentAlpha));
                rt->DrawTextW(m_extBadge.c_str(), static_cast<UINT32>(m_extBadge.size()),
                              m_fontBadge.Get(), badgeRc, br.Get());

                if (m_tagId != 0) {
                    uint32_t rgb = GetTagColorRgb(m_tagId);
                    D2D1_COLOR_F tagCol = D2D1::ColorF(
                        ((rgb >> 16) & 0xFF) / 255.0f,
                        ((rgb >> 8) & 0xFF) / 255.0f,
                        (rgb & 0xFF) / 255.0f,
                        contentAlpha);
                    br->SetColor(tagCol);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(badgeRc.right + 12.0f, 20.0f), 4.5f, 4.5f), br.Get());
                }

                // Close button
                bool hovClose = (m_hoverZone == HitZone::CloseBtn);
                D2D1_ELLIPSE ce = D2D1::Ellipse(
                    D2D1::Point2F((m_closeBtnRect.left + m_closeBtnRect.right) * 0.5f,
                                  (m_closeBtnRect.top + m_closeBtnRect.bottom) * 0.5f),
                    12.0f, 12.0f);
                br->SetColor(macui::D2DColor(0xFFFFFF, (hovClose ? 0.16f : 0.06f) * contentAlpha));
                rt->FillEllipse(ce, br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, (hovClose ? 0.95f : 0.65f) * contentAlpha));
                WCHAR closeGlyph = L'\uE711';
                rt->DrawTextW(&closeGlyph, 1, m_fontGlyph12.Get(), m_closeBtnRect, br.Get());
            }

            // 2. Hero Preview Stage
            {
                D2D1_ROUNDED_RECT heroRR = D2D1::RoundedRect(m_heroRect, 12.0f, 12.0f);
                br->SetColor(macui::D2DColor(0x080B12, (isHg ? 0.28f : 0.52f) * contentAlpha));
                rt->FillRoundedRectangle(heroRR, br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, (m_hoverZone == HitZone::HeroImage ? 0.16f : 0.09f) * contentAlpha));
                rt->DrawRoundedRectangle(heroRR, br.Get(), 1.0f);

                if (!m_bitmap && !m_pixels.empty() && m_pxW > 0 && m_pxH > 0) {
                    rt->CreateBitmap(
                        D2D1::SizeU(static_cast<UINT32>(m_pxW), static_cast<UINT32>(m_pxH)),
                        m_pixels.data(),
                        static_cast<UINT32>(m_pxW * 4),
                        D2D1::BitmapProperties(D2D1::PixelFormat(
                            DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                        &m_bitmap);
                }

                auto drawFitBitmap = [&](ID2D1Bitmap* bmp, int bw, int bh, float opacity, float scaleMul = 1.0f) {
                    if (!bmp || bw <= 0 || bh <= 0 || opacity <= 0.005f) return;
                    const float innerPad = 6.0f;
                    const float aw = (m_heroRect.right - m_heroRect.left) - innerPad * 2.0f;
                    const float ah = (m_heroRect.bottom - m_heroRect.top) - innerPad * 2.0f;
                    if (aw <= 4.0f || ah <= 4.0f) return;
                    float scale = std::min(aw / static_cast<float>(bw), ah / static_cast<float>(bh)) * scaleMul;
                    float dw = bw * scale;
                    float dh = bh * scale;
                    float dx = m_heroRect.left + innerPad + (aw - dw) * 0.5f;
                    float dy = m_heroRect.top + innerPad + (ah - dh) * 0.5f;
                    D2D1_RECT_F dst = D2D1::RectF(dx, dy, dx + dw, dy + dh);

                    ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
                    if (SUCCEEDED(m_d2dFactory->CreateRoundedRectangleGeometry(
                            D2D1::RoundedRect(dst, 8.0f, 8.0f), &clipGeo)) && clipGeo) {
                        rt->PushLayer(D2D1::LayerParameters(dst, clipGeo.Get()), nullptr);
                        rt->DrawBitmap(bmp, dst, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        rt->PopLayer();
                    } else {
                        rt->DrawBitmap(bmp, dst, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    }
                };

                if (m_prevBitmap && m_crossfading) {
                    drawFitBitmap(m_prevBitmap.Get(), m_prevPxW, m_prevPxH, (1.0f - m_crossfadeProgress) * contentAlpha);
                } else if (m_prevBitmap && !m_bitmap) {
                    drawFitBitmap(m_prevBitmap.Get(), m_prevPxW, m_prevPxH, contentAlpha);
                }
                if (m_bitmap) {
                    float op = m_crossfading ? (m_crossfadeProgress * contentAlpha) : contentAlpha;
                    float scaleMul = (!m_prevBitmap && m_crossfading) ? (0.965f + 0.035f * m_crossfadeProgress) : 1.0f;
                    drawFitBitmap(m_bitmap.Get(), m_pxW, m_pxH, op, scaleMul);
                } else if (!m_prevBitmap) {
                    const bool showLoading = m_loading && (GetTickCount64() - m_loadStartTick >= 180);
                    if (!m_loading || showLoading) {
                        PCWSTR msg = showLoading
                            ? maci18n::Pick(lang, L"Loading\u2026", L"Chargement\u2026", L"\u52a0\u8f7d\u4e2d\u2026")
                            : maci18n::Pick(lang, L"No preview", L"Aucun aper\u00e7u", L"\u6682\u65e0\u9884\u89c8");
                        br->SetColor(macui::D2DColor(0xAAB2C4, 0.72f * contentAlpha));
                        DWRITE_TEXT_ALIGNMENT prevAlign = m_fontBtn->GetTextAlignment();
                        m_fontBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        rt->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), m_fontBtn.Get(), m_heroRect, br.Get());
                        m_fontBtn->SetTextAlignment(prevAlign);
                    }
                }

                // PDF page badge pill inside hero stage
                if (m_isPdf && m_pageCount > 0) {
                    std::wstring pageTxt = (m_pageCount > 1)
                        ? (L"1 / " + std::to_wstring(m_pageCount))
                        : L"1 p.";
                    float pw = std::clamp(22.0f + static_cast<float>(pageTxt.size()) * 6.5f, 40.0f, 76.0f);
                    D2D1_RECT_F badgeRc = D2D1::RectF(
                        m_heroRect.right - 10.0f - pw, m_heroRect.bottom - 31.0f,
                        m_heroRect.right - 10.0f, m_heroRect.bottom - 11.0f);
                    br->SetColor(macui::D2DColor(0x0B0E16, 0.72f * contentAlpha));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 6.0f, 6.0f), br.Get());
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.16f * contentAlpha));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(badgeRc, 6.0f, 6.0f), br.Get(), 1.0f);
                    br->SetColor(macui::D2DColor(0xF0F4FF, 0.94f * contentAlpha));
                    rt->DrawTextW(pageTxt.c_str(), static_cast<UINT32>(pageTxt.size()),
                                  m_fontBtnSmall.Get(), badgeRc, br.Get());
                }

                // Video play glyph & frosted duration pill inside hero stage
                if (m_isVideo) {
                    D2D1_RECT_F playRc = D2D1::RectF(
                        m_heroRect.left + 10.0f, m_heroRect.bottom - 38.0f,
                        m_heroRect.left + 38.0f, m_heroRect.bottom - 10.0f);
                    D2D1_ELLIPSE pe = D2D1::Ellipse(
                        D2D1::Point2F((playRc.left + playRc.right) * 0.5f,
                                      (playRc.top + playRc.bottom) * 0.5f),
                        13.0f, 13.0f);
                    br->SetColor(macui::D2DColor(0x0B0E16, 0.68f * contentAlpha));
                    rt->FillEllipse(pe, br.Get());
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.24f * contentAlpha));
                    rt->DrawEllipse(pe, br.Get(), 1.0f);
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.94f * contentAlpha));
                    WCHAR playGlyph = L'\uE768';
                    rt->DrawTextW(&playGlyph, 1, m_fontGlyph12.Get(),
                                  D2D1::RectF(playRc.left + 1.5f, playRc.top, playRc.right + 1.5f, playRc.bottom),
                                  br.Get());

                    std::wstring dur = FormatMediaDuration(m_durationTicks);
                    if (!dur.empty()) {
                        float pw = 46.0f + (dur.size() > 5 ? 16.0f : 0.0f);
                        D2D1_RECT_F durRc = D2D1::RectF(
                            m_heroRect.right - 10.0f - pw, m_heroRect.bottom - 31.0f,
                            m_heroRect.right - 10.0f, m_heroRect.bottom - 11.0f);
                        br->SetColor(macui::D2DColor(0x0B0E16, 0.72f * contentAlpha));
                        rt->FillRoundedRectangle(D2D1::RoundedRect(durRc, 6.0f, 6.0f), br.Get());
                        br->SetColor(macui::D2DColor(0xFFFFFF, 0.16f * contentAlpha));
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(durRc, 6.0f, 6.0f), br.Get(), 1.0f);
                        br->SetColor(macui::D2DColor(0xF0F4FF, 0.94f * contentAlpha));
                        rt->DrawTextW(dur.c_str(), static_cast<UINT32>(dur.size()),
                                      m_fontBtnSmall.Get(), durRc, br.Get());
                    }
                }
            }

            // 3. Title & Metadata
            {
                float y = m_heroRect.bottom + 14.0f;
                float maxMetaY = wingH - kFooterDip - 8.0f;
                D2D1_RECT_F titleRc = D2D1::RectF(kPadDip, y, kWingWidthDip - kPadDip, std::min(y + 38.0f, maxMetaY));
                if (titleRc.bottom > titleRc.top + 8.0f) {
                    br->SetColor(macui::D2DColor(0xF4F7FC, 0.96f * contentAlpha));
                    rt->DrawTextW(m_item.name.c_str(), static_cast<UINT32>(m_item.name.size()),
                                  m_fontTitle.Get(), titleRc, br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                y += 42.0f;

                if (y + 4.0f < maxMetaY) {
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f * contentAlpha));
                    rt->DrawLine(D2D1::Point2F(kPadDip, y), D2D1::Point2F(kWingWidthDip - kPadDip, y), br.Get(), 1.0f);
                    y += 10.0f;
                }

                auto drawRow = [&](PCWSTR key, const std::wstring& val) {
                    if (val.empty() || y + 20.0f > maxMetaY) return;
                    br->SetColor(macui::D2DColor(0xA7B0C2, 0.78f * contentAlpha));
                    rt->DrawTextW(key, static_cast<UINT32>(wcslen(key)), m_fontMetaKey.Get(),
                                  D2D1::RectF(kPadDip, y, kPadDip + 78.0f, y + 20.0f), br.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    br->SetColor(macui::D2DColor(0xE8EDF7, 0.92f * contentAlpha));
                    rt->DrawTextW(val.c_str(), static_cast<UINT32>(val.size()), m_fontMetaVal.Get(),
                                  D2D1::RectF(kPadDip + 80.0f, y, kWingWidthDip - kPadDip, y + 20.0f), br.Get(),
                                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    y += 22.0f;
                };

                drawRow(maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), m_item.typeLabel);
                if (m_pageCount > 0) {
                    drawRow(maci18n::Pick(lang, L"Pages", L"Pages", L"\u9875\u6570"),
                            std::to_wstring(m_pageCount));
                }
                if (m_origW > 0 && m_origH > 0) {
                    drawRow(maci18n::Pick(lang, L"Dimensions", L"Dimensions", L"\u5c3a\u5bf8"),
                            std::to_wstring(m_origW) + L" \u00d7 " + std::to_wstring(m_origH));
                }
                if (m_durationTicks > 0) {
                    drawRow(maci18n::Pick(lang, L"Duration", L"Dur\u00e9e", L"\u65f6\u957f"),
                            FormatMediaDuration(m_durationTicks));
                }
                if (!m_item.isDir || m_item.folderSizeComputed) {
                    drawRow(maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"),
                            macui::FormatBytesZh(m_item.sizeBytes));
                }
                drawRow(maci18n::Pick(lang, L"Modified", L"Modifi\u00e9", L"\u4fee\u6539\u65e5\u671f"),
                        macui::FormatFileTimeZh(m_item.modifiedTime));
            }

            // 4. Action Footer
            {
                float sepY = wingH - kFooterDip;
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f * contentAlpha));
                rt->DrawLine(D2D1::Point2F(kPadDip, sepY), D2D1::Point2F(kWingWidthDip - kPadDip, sepY), br.Get(), 1.0f);

                // Left button: Quick Look
                bool hovQl = (m_hoverZone == HitZone::QuickLookBtn);
                br->SetColor(macui::D2DColor(0xFFFFFF, (hovQl ? 0.14f : 0.075f) * contentAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_qlBtnRect, 8.0f, 8.0f), br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, (hovQl ? 0.22f : 0.11f) * contentAlpha));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(m_qlBtnRect, 8.0f, 8.0f), br.Get(), 1.0f);
                br->SetColor(macui::D2DColor(0xF2F5FC, 0.94f * contentAlpha));
                WCHAR qlGlyph = L'\uE890';
                rt->DrawTextW(&qlGlyph, 1, m_fontGlyph12.Get(),
                              D2D1::RectF(m_qlBtnRect.left + 8.0f, m_qlBtnRect.top, m_qlBtnRect.left + 28.0f, m_qlBtnRect.bottom),
                              br.Get());
                PCWSTR qlTxt = maci18n::Pick(lang, L"Quick Look", L"Aper\u00e7u", L"\u5feb\u901f\u67e5\u770b");
                rt->DrawTextW(qlTxt, static_cast<UINT32>(wcslen(qlTxt)), m_fontBtn.Get(),
                              D2D1::RectF(m_qlBtnRect.left + 22.0f, m_qlBtnRect.top, m_qlBtnRect.right - 6.0f, m_qlBtnRect.bottom),
                              br.Get());

                // Right button: Open (accent primary pill)
                bool hovOpen = (m_hoverZone == HitZone::OpenBtn);
                br->SetColor(MultiplyAlpha(accent, (hovOpen ? 0.42f : 0.28f) * contentAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(m_openBtnRect, 8.0f, 8.0f), br.Get());
                br->SetColor(MultiplyAlpha(accent, (hovOpen ? 0.68f : 0.50f) * contentAlpha));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(m_openBtnRect, 8.0f, 8.0f), br.Get(), 1.0f);
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.96f * contentAlpha));
                WCHAR openGlyph = L'\uE8A7';
                rt->DrawTextW(&openGlyph, 1, m_fontGlyph12.Get(),
                              D2D1::RectF(m_openBtnRect.left + 8.0f, m_openBtnRect.top, m_openBtnRect.left + 28.0f, m_openBtnRect.bottom),
                              br.Get());
                PCWSTR openTxt = maci18n::Pick(lang, L"Open", L"Ouvrir", L"\u6253\u5f00");
                rt->DrawTextW(openTxt, static_cast<UINT32>(wcslen(openTxt)), m_fontBtn.Get(),
                              D2D1::RectF(m_openBtnRect.left + 22.0f, m_openBtnRect.top, m_openBtnRect.right - 6.0f, m_openBtnRect.bottom),
                              br.Get());
            }

            // Crisp outer 1px liquid-glass rim in untransformed window coordinates.
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, curDipW - 0.5f, wingH - 0.5f), 11.0f, 11.0f), br.Get(), 1.0f);
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.14f));
            rt->DrawLine(D2D1::Point2F(12.0f, 0.5f), D2D1::Point2F(std::max(12.0f, curDipW - 12.0f), 0.5f), br.Get(), 1.0f);
        }
        if (!m_glassSurface.EndAndBlit(hdc)) DiscardD2D();
    } else {
        m_glassSurface.EndAndBlit(hdc);
    }

    if (!targetDc) ReleaseDC(m_hwnd, hdc);
}

LRESULT CALLBACK FinderPreviewWing::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<FinderPreviewWing*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<FinderPreviewWing*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT FinderPreviewWing::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == hyperglass::HyperGlassHost::ReadyMessage()) {
        m_hyperGlass.UpdateBounds();
        if (IsWindowVisible(m_hwnd)) Paint();
        return 0;
    }
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_WINDOWPOSCHANGED:
            if (m_hyperGlass.IsAttached()) m_hyperGlass.UpdateBounds();
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_APP_WING_READY:
            ApplyLoadedPayload();
            return 0;
        case WM_TIMER:
            if (wParam == kHideDebounceTimerId) {
                KillTimer(m_hwnd, kHideDebounceTimerId);
                CloseAnimated();
            } else if (wParam == kAnimTimerId) {
                OnAnimTick();
            }
            return 0;
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_lastIsExterior) {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                float curW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
                dipX -= (curW - kWingWidthDip);
            }
            HitZone hz = HitTest(dipX, dipY);
            SetCursor(LoadCursorW(nullptr, hz == HitZone::None ? IDC_ARROW : IDC_HAND));
            if (hz != m_hoverZone) {
                m_hoverZone = hz;
                Paint();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverZone != HitZone::None) {
                m_hoverZone = HitZone::None;
                Paint();
            }
            return 0;
        case WM_LBUTTONUP: {
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_lastIsExterior) {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                float curW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
                dipX -= (curW - kWingWidthDip);
            }
            HitZone hz = HitTest(dipX, dipY);
            if (hz == HitZone::CloseBtn) {
                CloseAnimated();
                if (m_callbacks.onDismissed) m_callbacks.onDismissed();
            } else if (hz == HitZone::QuickLookBtn) {
                if (m_callbacks.onRequestQuickLook) m_callbacks.onRequestQuickLook();
            } else if (hz == HitZone::OpenBtn) {
                if (m_callbacks.onOpenFile && !m_currentPath.empty()) {
                    m_callbacks.onOpenFile(m_currentPath);
                }
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_lastIsExterior) {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                float curW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
                dipX -= (curW - kWingWidthDip);
            }
            if (HitTest(dipX, dipY) == HitZone::HeroImage) {
                if (m_callbacks.onRequestQuickLook) m_callbacks.onRequestQuickLook();
                else if (m_callbacks.onOpenFile && !m_currentPath.empty()) m_callbacks.onOpenFile(m_currentPath);
            }
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
