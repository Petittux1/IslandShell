#include "volume_osd.h"
#include "mac_i18n.h"
#include "mac_ui_theme.h"
#include "windhawk_api.h"

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

constexpr PCWSTR kVolumeOsdClass = L"MacIslandDock_VolumeOsd";
constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT_PTR kHideTimerId = 2;
constexpr UINT kAnimIntervalMs = 16;   // ~60 Hz while actively animating only
constexpr UINT kHoldDurationMs = 1400; // Static hold with anim timer stopped (0% CPU)

UINT GetOsdAnimIntervalMs(HMONITOR mon) {
    const double targetHz = WhShim_GetMonitorEffectiveHz(mon);
    return std::clamp(static_cast<UINT>(std::lround(1000.0 / std::max(15.0, targetHz))), 4u, 33u);
}

constexpr float kCardW = 320.0f;
constexpr float kCardH = 72.0f;
constexpr float kCardRadius = 24.0f;
constexpr float kShadowPad = 14.0f;
constexpr float kTotalW = kCardW + kShadowPad * 2.0f;
constexpr float kTotalH = kCardH + kShadowPad * 2.0f + 12.0f; // Extra vertical headroom for glide
constexpr float kGlideShowDip = -10.0f;
constexpr float kGlideHideDip = -8.0f;
constexpr double kShowDurationSec = 0.22;
constexpr double kHideDurationSec = 0.26;
constexpr float kTopMarginDip = 64.0f;

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

float EaseInOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t < 0.5f) {
        return 4.0f * t * t * t;
    }
    float p = -2.0f * t + 2.0f;
    return 1.0f - (p * p * p) * 0.5f;
}

float GetMonitorScale(HMONITOR mon) {
    if (!mon) return 1.0f;
    UINT dx = 96, dy = 96;
    if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return static_cast<float>(dx) / 96.0f;
    }
    return 1.0f;
}

}  // namespace

VolumeOsd::~VolumeOsd() {
    Shutdown();
}

double VolumeOsd::QpcSeconds() {
    static double s_invFreq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? 1.0 / static_cast<double>(f.QuadPart) : 0.0;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * s_invFreq;
}

bool VolumeOsd::EnsureWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) return true;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kVolumeOsdClass;
        RegisterClassExW(&wc);
        s_registered = true;
    }

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
        kVolumeOsdClass,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, hInst, this);
    return m_hwnd != nullptr;
}

bool VolumeOsd::EnsureRenderResources(int pxW, int pxH) {
    if (!m_d2dFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf()))) {
            return false;
        }
    }
    if (!m_dwriteFactory) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf())))) {
            return false;
        }
    }
    if (!m_rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, &m_rt))) {
            return false;
        }
        m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    if (!m_fmtTitle) {
        m_dwriteFactory->CreateTextFormat(
            macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            13.5f, L"", &m_fmtTitle);
        if (m_fmtTitle) {
            m_fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_fmtTitle->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (!m_ellipsis) {
                m_dwriteFactory->CreateEllipsisTrimmingSign(m_fmtTitle.Get(), &m_ellipsis);
            }
            if (m_ellipsis) {
                DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                m_fmtTitle->SetTrimming(&tr, m_ellipsis.Get());
            }
        }
    }
    if (!m_fmtPct) {
        m_dwriteFactory->CreateTextFormat(
            macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            13.0f, L"", &m_fmtPct);
        if (m_fmtPct) {
            m_fmtPct->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_fmtPct->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fmtPct->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }

    if (m_memDc && m_dib && m_surfW == pxW && m_surfH == pxH) {
        return true;
    }

    ReleaseSurface();
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    m_memDc = CreateCompatibleDC(screenDc);
    ReleaseDC(nullptr, screenDc);
    if (!m_memDc) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    m_dib = CreateDIBSection(m_memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_dib) {
        DeleteDC(m_memDc);
        m_memDc = nullptr;
        return false;
    }
    m_oldBmp = static_cast<HBITMAP>(SelectObject(m_memDc, m_dib));
    m_surfW = pxW;
    m_surfH = pxH;
    return true;
}

void VolumeOsd::ReleaseSurface() {
    if (m_memDc && m_oldBmp) {
        SelectObject(m_memDc, m_oldBmp);
        m_oldBmp = nullptr;
    }
    if (m_dib) {
        DeleteObject(m_dib);
        m_dib = nullptr;
    }
    if (m_memDc) {
        DeleteDC(m_memDc);
        m_memDc = nullptr;
    }
    m_surfW = 0;
    m_surfH = 0;
}

void VolumeOsd::ReleaseResources() {
    ReleaseSurface();
    m_ellipsis.Reset();
    m_fmtPct.Reset();
    m_fmtTitle.Reset();
    m_rt.Reset();
    m_dwriteFactory.Reset();
    m_d2dFactory.Reset();
}

void VolumeOsd::UpdatePositionAndSize() {
    POINT cursor{};
    HMONITOR mon = nullptr;
    if (GetCursorPos(&cursor)) {
        mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    }
    if (!mon) {
        mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }
    m_monitor = mon;
    MONITORINFO mi{sizeof(mi)};
    if (!mon || !GetMonitorInfoW(mon, &mi)) {
        mi.rcMonitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    m_dpiScale = GetMonitorScale(mon);
    const int pxW = std::max(1, static_cast<int>(std::ceil(kTotalW * m_dpiScale)));
    const int pxH = std::max(1, static_cast<int>(std::ceil(kTotalH * m_dpiScale)));
    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    m_posX = mi.rcMonitor.left + (monW - pxW) / 2;
    m_posY = mi.rcMonitor.top + static_cast<int>(std::round((kTopMarginDip - kShadowPad) * m_dpiScale));
    EnsureRenderResources(pxW, pxH);
}

void VolumeOsd::StartAnimTimer() {
    if (!m_hwnd) return;
    const UINT intervalMs = GetOsdAnimIntervalMs(m_monitor);
    if (!m_animRunning || m_animIntervalMs != intervalMs) {
        SetTimer(m_hwnd, kAnimTimerId, intervalMs, nullptr);
        m_animRunning = true;
        m_animIntervalMs = intervalMs;
    }
    m_lastTickTime = QpcSeconds();
}

void VolumeOsd::StopAnimTimer() {
    if (m_hwnd && m_animRunning) {
        KillTimer(m_hwnd, kAnimTimerId);
    }
    m_animRunning = false;
}

void VolumeOsd::RestartHideTimer() {
    if (m_hwnd) {
        SetTimer(m_hwnd, kHideTimerId, kHoldDurationMs, nullptr);
    }
}

void VolumeOsd::Show(float volumeScalar, bool muted, const std::wstring& deviceName,
                     bool hasDb, float volumeDb) {
    if (!EnsureWindow()) return;

    const float clamped = std::clamp(volumeScalar, 0.0f, 1.0f);
    m_targetVol = clamped;
    m_muted = muted;
    m_hasDb = hasDb;
    m_targetDb = volumeDb;
    m_deviceName = deviceName;

    const double now = QpcSeconds();
    if (m_phase == Phase::Hidden) {
        UpdatePositionAndSize();
        m_displayVol = clamped;
        m_displayDb = volumeDb;
        m_opacity = 0.0f;
        m_offsetY = kGlideShowDip;
        m_phaseStartOpacity = 0.0f;
        m_phaseStartOffsetY = kGlideShowDip;
        m_phaseStartTime = now;
        m_phase = Phase::Showing;
        Render();
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    } else if (m_phase == Phase::Hiding) {
        UpdatePositionAndSize();
        m_phaseStartOpacity = m_opacity;
        m_phaseStartOffsetY = m_offsetY;
        m_phaseStartTime = now;
        m_phase = Phase::Showing;
    } else {
        // Already Showing or Holding: smoothly interpolate displayVol & extend hold
        if (m_phase == Phase::Holding) {
            UpdatePositionAndSize();
        }
    }

    RestartHideTimer();
    StartAnimTimer();
    Render();
}

void VolumeOsd::Shutdown() {
    if (m_hwnd) {
        StopAnimTimer();
        KillTimer(m_hwnd, kHideTimerId);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    ReleaseResources();
    m_phase = Phase::Hidden;
    m_opacity = 0.0f;
    m_offsetY = 0.0f;
}

void VolumeOsd::OnAnimTick() {
    const double now = QpcSeconds();
    const float dt = static_cast<float>(std::clamp(now - m_lastTickTime, 0.001, 0.05));
    m_lastTickTime = now;

    bool needMoreFrames = false;

    // Smooth non-linear exponential ease-out for the volume fill bar & dB readout
    const float alpha = 1.0f - std::exp(-dt * 18.0f);
    const float targetBar = m_muted ? 0.0f : m_targetVol;
    const float diff = targetBar - m_displayVol;
    if (std::fabs(diff) > 0.001f) {
        m_displayVol += diff * alpha;
        needMoreFrames = true;
    } else {
        m_displayVol = targetBar;
    }
    if (m_hasDb) {
        const float dbDiff = m_targetDb - m_displayDb;
        if (std::fabs(dbDiff) > 0.05f) {
            m_displayDb += dbDiff * alpha;
            needMoreFrames = true;
        } else {
            m_displayDb = m_targetDb;
        }
    }

    if (m_phase == Phase::Showing) {
        const float t = static_cast<float>((now - m_phaseStartTime) / kShowDurationSec);
        if (t >= 1.0f) {
            m_opacity = 1.0f;
            m_offsetY = 0.0f;
            m_phase = Phase::Holding;
        } else {
            const float e = EaseOutCubic(t);
            m_opacity = m_phaseStartOpacity + (1.0f - m_phaseStartOpacity) * e;
            m_offsetY = m_phaseStartOffsetY + (0.0f - m_phaseStartOffsetY) * e;
            needMoreFrames = true;
        }
    } else if (m_phase == Phase::Hiding) {
        const float t = static_cast<float>((now - m_phaseStartTime) / kHideDurationSec);
        if (t >= 1.0f) {
            m_opacity = 0.0f;
            m_offsetY = kGlideHideDip;
            m_phase = Phase::Hidden;
            StopAnimTimer();
            ShowWindow(m_hwnd, SW_HIDE);
            return;
        } else {
            const float e = EaseInOutCubic(t);
            m_opacity = m_phaseStartOpacity * (1.0f - e);
            m_offsetY = m_phaseStartOffsetY + (kGlideHideDip - m_phaseStartOffsetY) * e;
            needMoreFrames = true;
        }
    }

    Render();

    if (!needMoreFrames && m_phase == Phase::Holding) {
        // Static hold: stop the 60Hz timer so idle/hold CPU drops to 0%
        StopAnimTimer();
    }
}

void VolumeOsd::DrawSpeakerIcon(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* brush,
                                float cx, float cy, float size, int waveCount,
                                bool slashed, float baseAlpha) {
    const float s = size / 16.0f;
    // Speaker body polygon
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&geo)) && geo) {
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(cx - 6.0f * s, cy - 2.6f * s), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx - 3.2f * s, cy - 2.6f * s));
            sink->AddLine(D2D1::Point2F(cx + 0.6f * s, cy - 5.6f * s));
            sink->AddLine(D2D1::Point2F(cx + 0.6f * s, cy + 5.6f * s));
            sink->AddLine(D2D1::Point2F(cx - 3.2f * s, cy + 2.6f * s));
            sink->AddLine(D2D1::Point2F(cx - 6.0f * s, cy + 2.6f * s));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            brush->SetColor(D2D1::ColorF(0.95f, 0.96f, 0.99f, baseAlpha));
            rt->FillGeometry(geo.Get(), brush);
        }
    }

    auto drawArcWave = [&](float rad, float halfAngleDeg, float alpha) {
        if (alpha <= 0.01f) return;
        const float radAng = halfAngleDeg * 3.14159265f / 180.0f;
        const float ax = cx + 0.6f * s + std::cos(radAng) * rad * s;
        const float ayTop = cy - std::sin(radAng) * rad * s;
        const float ayBot = cy + std::sin(radAng) * rad * s;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> arcGeo;
        if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&arcGeo)) && arcGeo) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arcGeo->Open(&sink)) && sink) {
                sink->BeginFigure(D2D1::Point2F(ax, ayTop), D2D1_FIGURE_BEGIN_HOLLOW);
                D2D1_ARC_SEGMENT seg{};
                seg.point = D2D1::Point2F(ax, ayBot);
                seg.size = D2D1::SizeF(rad * s, rad * s);
                seg.rotationAngle = 0.0f;
                seg.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                seg.arcSize = D2D1_ARC_SIZE_SMALL;
                sink->AddArc(seg);
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                brush->SetColor(D2D1::ColorF(0.95f, 0.96f, 0.99f, alpha));
                rt->DrawGeometry(arcGeo.Get(), brush, 1.35f * s);
            }
        }
    };

    if (slashed) {
        brush->SetColor(D2D1::ColorF(0.98f, 0.45f, 0.42f, baseAlpha));
        rt->DrawLine(D2D1::Point2F(cx - 5.2f * s, cy - 5.5f * s),
                     D2D1::Point2F(cx + 5.2f * s, cy + 5.5f * s),
                     brush, 1.5f * s);
        return;
    }

    if (waveCount >= 1) {
        const float level = m_muted ? 0.0f : m_displayVol;
        drawArcWave(3.2f, 44.0f, baseAlpha * (0.35f + 0.65f * std::clamp(level / 0.25f, 0.0f, 1.0f)));
        if (waveCount >= 2) {
            drawArcWave(5.7f, 46.0f, baseAlpha * (0.28f + 0.72f * std::clamp((level - 0.15f) / 0.40f, 0.0f, 1.0f)));
        }
        if (waveCount >= 3) {
            drawArcWave(8.2f, 48.0f, baseAlpha * (0.22f + 0.78f * std::clamp((level - 0.45f) / 0.45f, 0.0f, 1.0f)));
        }
    }
}

void VolumeOsd::Render() {
    if (!m_hwnd || !m_rt || !m_memDc || m_surfW <= 0 || m_surfH <= 0) return;

    RECT bindRc{0, 0, m_surfW, m_surfH};
    if (FAILED(m_rt->BindDC(m_memDc, &bindRc))) return;

    m_rt->SetDpi(96.0f * m_dpiScale, 96.0f * m_dpiScale);
    m_rt->BeginDraw();
    m_rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    const float op = std::clamp(m_opacity, 0.0f, 1.0f);
    if (op > 0.004f) {
        const float left = kShadowPad;
        const float top = kShadowPad + 8.0f + m_offsetY;
        const float right = left + kCardW;
        const float bottom = top + kCardH;
        const D2D1_ROUNDED_RECT cardRR = D2D1::RoundedRect(
            D2D1::RectF(left, top, right, bottom), kCardRadius, kCardRadius);

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solid;
        m_rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solid);

        // 1. Soft ambient shadow layers behind the glass capsule
        if (solid) {
            const float spreads[4] = {10.0f, 7.0f, 4.0f, 1.8f};
            const float alphas[4] = {0.045f, 0.075f, 0.11f, 0.14f};
            for (int i = 0; i < 4; i++) {
                const float sp = spreads[i];
                D2D1_ROUNDED_RECT sh = D2D1::RoundedRect(
                    D2D1::RectF(left - sp * 0.65f, top + sp * 0.45f,
                                right + sp * 0.65f, bottom + sp * 0.85f),
                    kCardRadius + sp * 0.65f, kCardRadius + sp * 0.65f);
                solid->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, alphas[i] * op));
                m_rt->FillRoundedRectangle(sh, solid.Get());
            }
        }

        // 2. Dark frosted Liquid Glass body
        {
            D2D1_GRADIENT_STOP bodyStops[2] = {
                {0.0f, D2D1::ColorF(0.095f, 0.115f, 0.165f, 0.84f * op)},
                {1.0f, D2D1::ColorF(0.065f, 0.078f, 0.112f, 0.88f * op)},
            };
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> bodyStopCol;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(bodyStops, 2, &bodyStopCol)) && bodyStopCol) {
                Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> bodyBrush;
                if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(left, top), D2D1::Point2F(right, bottom)),
                        bodyStopCol.Get(), &bodyBrush)) && bodyBrush) {
                    m_rt->FillRoundedRectangle(cardRR, bodyBrush.Get());
                }
            }
        }

        // 3. Subtle cool Liquid Glass specular sheen
        {
            D2D1_GRADIENT_STOP sheenStops[3] = {
                {0.0f, D2D1::ColorF(0.75f, 0.85f, 1.0f, 0.15f * op)},
                {0.42f, D2D1::ColorF(0.45f, 0.62f, 0.98f, 0.045f * op)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.015f * op)},
            };
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> sheenStopCol;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(sheenStops, 3, &sheenStopCol)) && sheenStopCol) {
                Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> sheenBrush;
                if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(left, top), D2D1::Point2F(left, bottom)),
                        sheenStopCol.Get(), &sheenBrush)) && sheenBrush) {
                    m_rt->FillRoundedRectangle(cardRR, sheenBrush.Get());
                }
            }
        }

        // 4. Crisp 1px luminous gradient glass rim
        {
            D2D1_GRADIENT_STOP rimStops[3] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f * op)},
                {0.5f, D2D1::ColorF(0.62f, 0.78f, 1.0f, 0.12f * op)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.19f * op)},
            };
            Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> rimStopCol;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(rimStops, 3, &rimStopCol)) && rimStopCol) {
                Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> rimBrush;
                if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(
                            D2D1::Point2F(left, top), D2D1::Point2F(right, bottom)),
                        rimStopCol.Get(), &rimBrush)) && rimBrush) {
                    D2D1_ROUNDED_RECT rimRR = D2D1::RoundedRect(
                        D2D1::RectF(left + 0.5f, top + 0.5f, right - 0.5f, bottom - 0.5f),
                        kCardRadius - 0.5f, kCardRadius - 0.5f);
                    m_rt->DrawRoundedRectangle(rimRR, rimBrush.Get(), 1.0f);
                }
            }
        }

        const maci18n::UiLang lang = maci18n::GetUiLang();
        const std::wstring title = m_deviceName.empty()
                                       ? maci18n::Pick(lang, L"Volume", L"Volume", L"\u97f3\u91cf")
                                       : m_deviceName;
        std::wstring rightText;
        if (m_muted) {
            rightText = maci18n::Pick(lang, L"Muted", L"Muet", L"\u5df2\u9759\u97f3");
        } else if (m_hasDb) {
            const int pct = std::clamp(static_cast<int>(std::lround(m_displayVol * 100.0f)), 0, 100);
            float dbShown = m_displayDb;
            if (std::fabs(dbShown) < 0.05f) dbShown = 0.0f;
            WCHAR buf[48]{};
            swprintf_s(buf, L"%.1f dB \u00B7 %d%%", dbShown, pct);
            rightText = buf;
        } else {
            const int pct = std::clamp(static_cast<int>(std::lround(m_displayVol * 100.0f)), 0, 100);
            WCHAR buf[16]{};
            swprintf_s(buf, L"%d%%", pct);
            rightText = buf;
        }

        // Top row: Device / Volume title (left) + dB / Percentage / Muted (right)
        if (solid && m_fmtTitle) {
            solid->SetColor(D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.96f * op));
            D2D1_RECT_F titleRc = D2D1::RectF(left + 20.0f, top + 11.0f, right - 134.0f, top + 34.0f);
            m_rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()),
                            m_fmtTitle.Get(), titleRc, solid.Get());
        }
        if (solid && m_fmtPct) {
            solid->SetColor(m_muted
                                ? D2D1::ColorF(0.98f, 0.48f, 0.45f, 0.94f * op)
                                : D2D1::ColorF(0.84f, 0.87f, 0.94f, 0.92f * op));
            D2D1_RECT_F pctRc = D2D1::RectF(right - 132.0f, top + 11.0f, right - 20.0f, top + 34.0f);
            m_rt->DrawTextW(rightText.c_str(), static_cast<UINT32>(rightText.size()),
                            m_fmtPct.Get(), pctRc, solid.Get());
        }

        // Bottom row: Speaker icons + sleek Liquid Glass pill slider
        const float barCy = top + 49.0f;
        const float trackLeft = left + 46.0f;
        const float trackRight = right - 46.0f;
        const float trackW = trackRight - trackLeft;
        const float trackH = 7.0f;
        const float trackTop = barCy - trackH * 0.5f;
        const float trackBot = barCy + trackH * 0.5f;

        if (solid) {
            DrawSpeakerIcon(m_rt.Get(), solid.Get(), left + 27.0f, barCy, 15.0f,
                            m_muted ? 0 : 1, m_muted, 0.92f * op);
            DrawSpeakerIcon(m_rt.Get(), solid.Get(), right - 27.0f, barCy, 15.0f,
                            3, false, (m_muted ? 0.42f : 0.92f) * op);

            // Track background
            D2D1_ROUNDED_RECT trackRR = D2D1::RoundedRect(
                D2D1::RectF(trackLeft, trackTop, trackRight, trackBot),
                trackH * 0.5f, trackH * 0.5f);
            solid->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * op));
            m_rt->FillRoundedRectangle(trackRR, solid.Get());

            const float fillFrac = m_muted ? 0.0f : std::clamp(m_displayVol, 0.0f, 1.0f);
            const float fillW = trackW * fillFrac;
            if (fillW > 0.5f) {
                const float fillRight = trackLeft + std::max(trackH, fillW);
                const float clampedRight = std::min(trackRight, fillRight);

                // Subtle soft outer glow behind active fill
                D2D1_ROUNDED_RECT glowRR = D2D1::RoundedRect(
                    D2D1::RectF(trackLeft - 1.0f, trackTop - 2.0f,
                                clampedRight + 1.0f, trackBot + 2.0f),
                    trackH * 0.5f + 2.0f, trackH * 0.5f + 2.0f);
                solid->SetColor(D2D1::ColorF(0.75f, 0.88f, 1.0f, 0.18f * op));
                m_rt->FillRoundedRectangle(glowRR, solid.Get());

                // Luminous white active bar
                D2D1_ROUNDED_RECT fillRR = D2D1::RoundedRect(
                    D2D1::RectF(trackLeft, trackTop, clampedRight, trackBot),
                    trackH * 0.5f, trackH * 0.5f);
                solid->SetColor(D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.96f * op));
                m_rt->FillRoundedRectangle(fillRR, solid.Get());
            }

            // Sleek rounded pill thumb/cap at bar tip
            const float thumbW = 14.0f;
            const float thumbH = 11.0f;
            const float thumbCx = std::clamp(trackLeft + fillW,
                                             trackLeft + thumbW * 0.35f,
                                             trackRight - thumbW * 0.35f);
            D2D1_ROUNDED_RECT thumbShadow = D2D1::RoundedRect(
                D2D1::RectF(thumbCx - thumbW * 0.5f - 1.0f, barCy - thumbH * 0.5f + 0.5f,
                            thumbCx + thumbW * 0.5f + 1.0f, barCy + thumbH * 0.5f + 2.5f),
                thumbH * 0.5f + 1.0f, thumbH * 0.5f + 1.0f);
            solid->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.28f * op));
            m_rt->FillRoundedRectangle(thumbShadow, solid.Get());

            D2D1_ROUNDED_RECT thumbRR = D2D1::RoundedRect(
                D2D1::RectF(thumbCx - thumbW * 0.5f, barCy - thumbH * 0.5f,
                            thumbCx + thumbW * 0.5f, barCy + thumbH * 0.5f),
                thumbH * 0.5f, thumbH * 0.5f);
            solid->SetColor(m_muted
                                ? D2D1::ColorF(0.68f, 0.71f, 0.77f, 0.85f * op)
                                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f * op));
            m_rt->FillRoundedRectangle(thumbRR, solid.Get());
        }
    }

    m_rt->EndDraw();

    POINT dstPt{m_posX, m_posY};
    SIZE dstSz{m_surfW, m_surfH};
    POINT srcPt{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(m_hwnd, nullptr, &dstPt, &dstSz, m_memDc, &srcPt, 0, &bf, ULW_ALPHA);
}

LRESULT CALLBACK VolumeOsd::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<VolumeOsd*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<VolumeOsd*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self) return DefWindowProcW(hWnd, msg, wParam, lParam);

    switch (msg) {
        case WM_TIMER:
            if (wParam == kAnimTimerId) {
                self->OnAnimTick();
                return 0;
            }
            if (wParam == kHideTimerId) {
                KillTimer(hWnd, kHideTimerId);
                if (self->m_phase != Phase::Hidden && self->m_phase != Phase::Hiding) {
                    self->m_phaseStartOpacity = self->m_opacity;
                    self->m_phaseStartOffsetY = self->m_offsetY;
                    self->m_phaseStartTime = QpcSeconds();
                    self->m_phase = Phase::Hiding;
                    self->StartAnimTimer();
                }
                return 0;
            }
            break;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
