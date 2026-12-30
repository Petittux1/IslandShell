#include "snip_ui.h"
#include "snip_trimmer.h"
#include "../mac_glass_menu.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011u
#endif

#ifndef WS_EX_NOACTIVATE
#define WS_EX_NOACTIVATE 0x08000000L
#endif

using Microsoft::WRL::ComPtr;

namespace macsnip {
namespace {

constexpr PCWSTR kOverlayClass = L"MacSnip_Overlay";
constexpr PCWSTR kToolbarClass = L"MacSnip_Toolbar";
constexpr PCWSTR kRecFrameClass = L"MacSnip_RecFrame";
constexpr PCWSTR kRecBarClass = L"MacSnip_RecBar";
constexpr PCWSTR kToastClass = L"MacSnip_Toast";

constexpr UINT_PTR kRecTimerId = 101;
constexpr UINT_PTR kToastTimerId = 102;

constexpr int kBtnModeShot = 1;
constexpr int kBtnModeVideo = 2;
constexpr int kBtnShapeRegion = 3;
constexpr int kBtnShapeWindow = 4;
constexpr int kBtnShapeFull = 5;
constexpr int kBtnFps30 = 10;
constexpr int kBtnFps50 = 11;
constexpr int kBtnFps60 = 12;
constexpr int kBtnFps120 = 13;
constexpr int kBtnAudio = 20;
constexpr int kBtnCursor = 21;
constexpr int kBtnMic = 22;
constexpr int kBtnMicDevice = 23;
constexpr int kBtnClose = 30;

constexpr int kConfirmStart = 40;
constexpr int kConfirmCancel = 41;

constexpr int kRecPause = 50;
constexpr int kRecStop = 51;
constexpr int kRecDiscard = 52;

constexpr int kToastOpen = 60;
constexpr int kToastTrim = 61;
constexpr int kToastFinder = 62;
constexpr int kToastCopy = 63;
constexpr int kToastSaveAs = 64;
constexpr int kToastClose = 65;
constexpr int kToastDelete = 66;

constexpr int kFpsOptions[4] = {30, 50, 60, 120};
constexpr int kFpsIds[4] = {kBtnFps30, kBtnFps50, kBtnFps60, kBtnFps120};

inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline int ScalePx(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

inline float ToDip(int px, float scale) {
    return static_cast<float>(px) / std::max(0.5f, scale);
}

float GetDpiScaleForMonitor(HMONITOR mon) {
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return static_cast<float>(dx) / 96.0f;
    }
    HDC dc = GetDC(nullptr);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return static_cast<float>(std::max(96, dpi)) / 96.0f;
}

BOOL CALLBACK MonitorEnumCb(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
    auto* vec = reinterpret_cast<std::vector<MONITORINFO>*>(lp);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        vec->push_back(mi);
    }
    return TRUE;
}

RECT NormalizeRect(int x0, int y0, int x1, int y1) {
    RECT r{};
    r.left = std::min(x0, x1);
    r.top = std::min(y0, y1);
    r.right = std::max(x0, x1);
    r.bottom = std::max(y0, y1);
    return r;
}

uint64_t QueryFileSizeBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        ULARGE_INTEGER u{};
        u.LowPart = fad.nFileSizeLow;
        u.HighPart = fad.nFileSizeHigh;
        return u.QuadPart;
    }
    return 0;
}

void DrawGlassPillBg(ID2D1RenderTarget* rt, const D2D1_RECT_F& fullRc,
                     const macui::GradientTheme& theme, float radius = 14.0f) {
    const bool isGlass = (theme.backdropMode != 0);
    rt->Clear(isGlass ? D2D1::ColorF(0, 0, 0, 0) : macui::kCanvasD2D());

    ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
    ComPtr<ID2D1Factory> fac;
    rt->GetFactory(&fac);
    D2D1_ROUNDED_RECT rr{fullRc, radius, radius};
    if (fac && SUCCEEDED(fac->CreateRoundedRectangleGeometry(rr, &clipGeom)) && clipGeom) {
        ComPtr<ID2D1Layer> layer;
        if (SUCCEEDED(rt->CreateLayer(&layer)) && layer) {
            rt->PushLayer(D2D1::LayerParameters(fullRc, clipGeom.Get()), layer.Get());
            macui::FillThemeGradientBackdrop(rt, fullRc, fullRc, theme, isGlass ? 0.88f : 1.0f, true);
            rt->PopLayer();
        } else {
            macui::FillThemeGradientBackdrop(rt, fullRc, fullRc, theme, isGlass ? 0.88f : 1.0f, true);
        }
    } else {
        macui::FillThemeGradientBackdrop(rt, fullRc, fullRc, theme, isGlass ? 0.88f : 1.0f, true);
    }

    ComPtr<ID2D1SolidColorBrush> borderBr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f), &borderBr))) {
        D2D1_ROUNDED_RECT inset{{fullRc.left + 0.5f, fullRc.top + 0.5f,
                                 fullRc.right - 0.5f, fullRc.bottom - 0.5f},
                                std::max(0.0f, radius - 0.5f), std::max(0.0f, radius - 0.5f)};
        rt->DrawRoundedRectangle(inset, borderBr.Get(), 1.0f);
    }
}

void DrawIconText(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, WCHAR glyph,
                  const D2D1_RECT_F& rc, ID2D1Brush* br) {
    if (!fmt || !br) return;
    WCHAR s[2]{glyph, 0};
    rt->DrawText(s, 1, fmt, rc, br);
}

void DrawLabelText(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, const std::wstring& txt,
                   const D2D1_RECT_F& rc, ID2D1Brush* br) {
    if (!fmt || !br || txt.empty()) return;
    rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, rc, br);
}

}  // namespace

UINT GetSnipActivateMessage() {
    static const UINT msg = RegisterWindowMessageW(L"MacIslandDock_SnipActivate");
    return msg;
}

SnipController::SnipController(HINSTANCE hInst) : m_hInst(hInst) {
    m_settings = LoadSnipSettings();
    m_theme = macui::LoadGradientTheme();
    m_themeMsg = macui::GetGradientThemeChangedMessage();
    m_activateMsg = GetSnipActivateMessage();
    m_langMsg = maci18n::GetLangChangedMessage();
}

SnipController::~SnipController() {
    CloseRecordingWindows();
    CloseSelectionWindows();
    CloseToastWindow();
}

bool SnipController::EnsureFactories() {
    if (!m_d2d) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf()))) {
            return false;
        }
    }
    if (!m_dwrite) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) {
            return false;
        }
    }
    auto makeFmt = [&](ComPtr<IDWriteTextFormat>& out, PCWSTR fam, DWRITE_FONT_WEIGHT wt,
                       float sz, DWRITE_TEXT_ALIGNMENT ha) {
        if (out) return;
        m_dwrite->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, sz, L"", &out);
        if (out) {
            out->SetTextAlignment(ha);
            out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };
    makeFmt(m_fmtUi, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
    makeFmt(m_fmtUiBold, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
    makeFmt(m_fmtSmall, macui::kFontUi, DWRITE_FONT_WEIGHT_MEDIUM, 11.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
    makeFmt(m_fmtMono, macui::kFontMono, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
    makeFmt(m_fmtIcon, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 14.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
    makeFmt(m_fmtIconSmall, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 12.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
    return m_d2d && m_dwrite;
}

void SnipController::RegisterWindowClasses() {
    auto reg = [&](PCWSTR cls, WNDPROC proc, HCURSOR cursor = nullptr) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = proc;
        wc.hInstance = m_hInst;
        wc.hCursor = cursor ? cursor : LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = cls;
        wc.hbrBackground = nullptr;
        RegisterClassExW(&wc);
    };
    reg(kOverlayClass, OverlayWndProc, LoadCursorW(nullptr, IDC_CROSS));
    reg(kToolbarClass, ToolbarWndProc);
    reg(kRecFrameClass, DefWindowProcW);
    reg(kRecBarClass, RecBarWndProc);
    reg(kToastClass, ToastWndProc);
}

void SnipController::RefreshMonitors() {
    m_monitors.clear();
    std::vector<MONITORINFO> raw;
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumCb, reinterpret_cast<LPARAM>(&raw));
    for (const auto& mi : raw) {
        POINT c{(mi.rcMonitor.left + mi.rcMonitor.right) / 2,
                (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2};
        HMONITOR hm = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
        MonitorInfoEntry e{};
        e.hmon = hm;
        e.bounds = mi.rcMonitor;
        e.dpiScale = GetDpiScaleForMonitor(hm);
        m_monitors.push_back(e);
    }
    POINT cur{};
    GetCursorPos(&cur);
    auto m = MonitorForPoint(cur);
    m_activeMonitor = m.hmon;
    m_uiDpiScale = m.dpiScale;
}

SnipController::MonitorInfoEntry SnipController::MonitorForPoint(POINT pt) const {
    HMONITOR hm = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    for (const auto& m : m_monitors) {
        if (m.hmon == hm) return m;
    }
    if (!m_monitors.empty()) return m_monitors[0];
    MonitorInfoEntry fb{};
    fb.hmon = hm;
    fb.bounds = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    fb.dpiScale = GetDpiScaleForMonitor(hm);
    return fb;
}

void SnipController::ReloadTheme() {
    m_theme = macui::LoadGradientTheme();
    const bool isGlass = (m_theme.backdropMode != 0);
    if (m_toolbarHwnd) ApplyThemeToWindow(m_toolbarHwnd, isGlass);
    if (m_recBarHwnd) ApplyThemeToWindow(m_recBarHwnd, isGlass);
    if (m_toastHwnd) ApplyThemeToWindow(m_toastHwnd, isGlass);
    if (m_overlayHwnd) RenderOverlay();
    if (m_toolbarHwnd) RenderToolbar();
    if (m_recBarHwnd) RenderRecBar();
    if (m_toastHwnd) RenderToast();
}

void SnipController::ApplyThemeToWindow(HWND hwnd, bool isGlass) {
    if (!hwnd) return;
    MARGINS m{-1, -1, -1, -1};
    macui::ApplyMacLiquidGlassBackdrop(hwnd, m, isGlass, true, false);
}

void SnipController::QuitCleanly(int code) {
    PostQuitMessage(code);
}

bool SnipController::EnsureRenderTarget(HWND hwnd, ComPtr<ID2D1HwndRenderTarget>& rt,
                                        bool premultipliedAlpha) {
    if (!hwnd || !m_d2d) return false;
    RECT cr{};
    GetClientRect(hwnd, &cr);
    const UINT w = static_cast<UINT>(std::max(1L, cr.right - cr.left));
    const UINT h = static_cast<UINT>(std::max(1L, cr.bottom - cr.top));
    if (rt) {
        D2D1_SIZE_U cur = rt->GetPixelSize();
        if (cur.width != w || cur.height != h) {
            rt->Resize(D2D1::SizeU(w, h));
        }
        return true;
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          premultipliedAlpha ? D2D1_ALPHA_MODE_PREMULTIPLIED
                                             : D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hprops =
        D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(w, h),
                                          D2D1_PRESENT_OPTIONS_IMMEDIATELY);
    return SUCCEEDED(m_d2d->CreateHwndRenderTarget(props, hprops, &rt)) && rt;
}

int SnipController::Run() {
    if (!EnsureFactories()) return 1;
    RegisterWindowClasses();
    RefreshMonitors();

    // Capture full virtual desktop BEFORE showing any overlay window
    if (!CaptureVirtualScreen(m_snapshot)) {
        return 2;
    }
    m_windows = EnumCaptureWindows({});

    if (!CreateOverlayWindow()) return 3;
    CreateToolbarWindow();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

bool SnipController::CreateOverlayWindow() {
    m_overlayHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kOverlayClass, L"MacSnip",
        WS_POPUP | WS_CLIPCHILDREN,
        m_snapshot.originX, m_snapshot.originY,
        m_snapshot.width, m_snapshot.height,
        nullptr, nullptr, m_hInst, this);
    if (!m_overlayHwnd) return false;

    ShowWindow(m_overlayHwnd, SW_SHOW);
    SetForegroundWindow(m_overlayHwnd);
    SetFocus(m_overlayHwnd);
    UpdateWindow(m_overlayHwnd);
    return true;
}

bool SnipController::CreateToolbarWindow() {
    m_toolbarHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kToolbarClass, L"MacSnip Toolbar",
        WS_POPUP,
        0, 0, 100, 48,
        m_overlayHwnd, nullptr, m_hInst, this);
    if (!m_toolbarHwnd) return false;
    ApplyThemeToWindow(m_toolbarHwnd, m_theme.backdropMode != 0);
    PositionToolbar(false);
    ShowWindow(m_toolbarHwnd, SW_SHOWNOACTIVATE);
    RenderToolbar();
    return true;
}

void SnipController::PositionToolbar(bool keepCustomPos) {
    if (!m_toolbarHwnd) return;
    const bool video = (m_settings.mode == CaptureMode::Video);
    const float wDip = video ? 586.0f : 262.0f;
    const float hDip = 48.0f;
    const int wPx = ScalePx(wDip, m_uiDpiScale);
    const int hPx = ScalePx(hDip, m_uiDpiScale);

    POINT pos{};
    if (keepCustomPos && m_toolbarCustomPos) {
        pos = m_toolbarPos;
    } else {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(m_activeMonitor, &mi)) {
            mi.rcMonitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
        pos.x = (mi.rcMonitor.left + mi.rcMonitor.right - wPx) / 2;
        pos.y = mi.rcMonitor.top + ScalePx(18.0f, m_uiDpiScale);
        m_toolbarPos = pos;
    }
    SetWindowPos(m_toolbarHwnd, HWND_TOPMOST, pos.x, pos.y, wPx, hPx,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (m_toolbarRt) {
        m_toolbarRt->Resize(D2D1::SizeU(static_cast<UINT>(wPx), static_cast<UINT>(hPx)));
        m_toolbarRt->SetDpi(96.0f * m_uiDpiScale, 96.0f * m_uiDpiScale);
    }
}

void SnipController::CloseSelectionWindows() {
    m_overlayBmp.Reset();
    m_overlayRt.Reset();
    m_toolbarRt.Reset();
    if (m_toolbarHwnd) {
        DestroyWindow(m_toolbarHwnd);
        m_toolbarHwnd = nullptr;
    }
    if (m_overlayHwnd) {
        DestroyWindow(m_overlayHwnd);
        m_overlayHwnd = nullptr;
    }
}

void SnipController::SetMode(CaptureMode mode) {
    if (m_settings.mode == mode) return;
    m_settings.mode = mode;
    SaveSnipSettings(m_settings);
    if (m_phase == Phase::ConfirmVideo && mode == CaptureMode::Screenshot) {
        m_phase = Phase::Selecting;
        m_selRect = {};
        m_selWindow = nullptr;
    }
    PositionToolbar(true);
    RenderToolbar();
    RenderOverlay();
}

void SnipController::SetShape(CaptureShape shape) {
    m_settings.shape = shape;
    SaveSnipSettings(m_settings);
    m_phase = Phase::Selecting;
    m_selRect = {};
    m_selWindow = nullptr;
    m_selMonitor = nullptr;
    m_hasHover = false;
    RenderToolbar();
    RenderOverlay();
}

void SnipController::SetFps(int fps) {
    m_settings.fps = NormalizeSnipFps(fps);
    SaveSnipSettings(m_settings);
    RenderToolbar();
}

void SnipController::ToggleAudio() {
    m_settings.audioEnabled = !m_settings.audioEnabled;
    SaveSnipSettings(m_settings);
    RenderToolbar();
}

void SnipController::ToggleMic() {
    m_settings.micEnabled = !m_settings.micEnabled;
    SaveSnipSettings(m_settings);
    RenderToolbar();
}

void SnipController::ShowMicDeviceMenu() {
    if (!m_toolbarHwnd) return;
    macui::SetGlassMenuAccentColor(macui::GetEffectiveAccentRgb(m_theme));
    const auto devices = EnumAudioInputDevices();
    const maci18n::UiLang lang = maci18n::GetUiLang();

    std::vector<macui::GlassMenuItem> items;
    macui::GlassMenuItem defItem{};
    defItem.id = 1;
    defItem.label = maci18n::Pick(lang, L"Default microphone", L"Micro par d\u00e9faut", L"\u9ed8\u8ba4\u9ea6\u514b\u98ce");
    defItem.iconGlyph = 0xE720;
    defItem.checked = m_settings.micDeviceId.empty();
    items.push_back(std::move(defItem));

    if (!devices.empty()) {
        macui::GlassMenuItem sep{};
        sep.isSeparator = true;
        items.push_back(std::move(sep));
        for (size_t i = 0; i < devices.size(); i++) {
            macui::GlassMenuItem it{};
            it.id = 100 + static_cast<int>(i);
            it.label = devices[i].name;
            if (devices[i].isDefault) {
                it.label += maci18n::Pick(lang, L" (Default)", L" (D\u00e9faut)", L" (\u9ed8\u8ba4)");
            }
            it.iconGlyph = 0xE720;
            it.checked = (!m_settings.micDeviceId.empty() &&
                          _wcsicmp(m_settings.micDeviceId.c_str(), devices[i].id.c_str()) == 0);
            items.push_back(std::move(it));
        }
    } else {
        macui::GlassMenuItem sep{};
        sep.isSeparator = true;
        items.push_back(std::move(sep));
        macui::GlassMenuItem none{};
        none.id = 0;
        none.label = maci18n::Pick(lang, L"No microphone found", L"Aucun micro d\u00e9tect\u00e9", L"\u672a\u68c0\u6d4b\u5230\u9ea6\u514b\u98ce");
        none.enabled = false;
        items.push_back(std::move(none));
    }

    POINT anchor{ScalePx(420.0f, m_uiDpiScale), ScalePx(52.0f, m_uiDpiScale)};
    for (const auto& b : m_toolbarBtns) {
        if (b.id == kBtnMic) {
            anchor.x = ScalePx(b.rc.left, m_uiDpiScale);
            anchor.y = ScalePx(b.rc.bottom + 6.0f, m_uiDpiScale);
            break;
        }
    }
    ClientToScreen(m_toolbarHwnd, &anchor);
    const int chosen = macui::ShowMacGlassMenu(m_toolbarHwnd, anchor, items);
    if (chosen == 1) {
        m_settings.micDeviceId.clear();
        m_settings.micEnabled = true;
        SaveSnipSettings(m_settings);
        RenderToolbar();
    } else if (chosen >= 100 && chosen < 100 + static_cast<int>(devices.size())) {
        m_settings.micDeviceId = devices[static_cast<size_t>(chosen - 100)].id;
        m_settings.micEnabled = true;
        SaveSnipSettings(m_settings);
        RenderToolbar();
    }
}

void SnipController::ToggleCursor() {
    m_settings.showCursor = !m_settings.showCursor;
    SaveSnipSettings(m_settings);
    RenderToolbar();
}

const WindowTargetInfo* SnipController::FindWindowAt(POINT screenPt) const {
    for (const auto& w : m_windows) {
        if (PtInRect(&w.bounds, screenPt)) return &w;
    }
    return nullptr;
}

const SnipController::MonitorInfoEntry* SnipController::FindMonitorAt(POINT pt) const {
    for (const auto& m : m_monitors) {
        if (PtInRect(&m.bounds, pt)) return &m;
    }
    return m_monitors.empty() ? nullptr : &m_monitors[0];
}

void SnipController::ComputeConfirmBarLayout(const RECT& selScreen, D2D1_RECT_F& outBar,
                                             D2D1_RECT_F& outStartBtn,
                                             D2D1_RECT_F& outCancelBtn) const {
    const float sc = m_uiDpiScale;
    const float barW = 196.0f * sc;
    const float barH = 40.0f * sc;
    const float gap = 10.0f * sc;
    const float margin = 12.0f * sc;

    const float ox = static_cast<float>(m_snapshot.originX);
    const float oy = static_cast<float>(m_snapshot.originY);
    const float sl = static_cast<float>(selScreen.left) - ox;
    const float sr = static_cast<float>(selScreen.right) - ox;
    const float st = static_cast<float>(selScreen.top) - oy;
    const float sb = static_cast<float>(selScreen.bottom) - oy;

    // Clamp strictly to the ACTIVE monitor holding this selection (not the full multi-monitor bbox)
    POINT mid{(selScreen.left + selScreen.right) / 2, (selScreen.top + selScreen.bottom) / 2};
    const auto mon = MonitorForPoint(mid);
    const float monL = static_cast<float>(mon.bounds.left) - ox;
    const float monT = static_cast<float>(mon.bounds.top) - oy;
    const float monR = static_cast<float>(mon.bounds.right) - ox;
    const float monB = static_cast<float>(mon.bounds.bottom) - oy;

    // Track toolbar rect to avoid overlapping it when placing bar above / inside-top
    bool hasTb = false;
    float tbL = 0, tbT = 0, tbR = 0, tbB = 0;
    if (m_toolbarHwnd && IsWindowVisible(m_toolbarHwnd)) {
        RECT tbr{};
        if (GetWindowRect(m_toolbarHwnd, &tbr)) {
            hasTb = true;
            tbL = static_cast<float>(tbr.left) - ox;
            tbT = static_cast<float>(tbr.top) - oy;
            tbR = static_cast<float>(tbr.right) - ox;
            tbB = static_cast<float>(tbr.bottom) - oy;
        }
    }

    float bx = (sl + sr - barW) * 0.5f;
    bx = std::clamp(bx, monL + margin, std::max(monL + margin, monR - barW - margin));

    auto overlapsToolbar = [&](float y) -> bool {
        if (!hasTb) return false;
        const float pad = 6.0f * sc;
        return (bx < tbR + pad) && (bx + barW > tbL - pad) &&
               (y < tbB + pad) && (y + barH > tbT - pad);
    };

    float by = 0.0f;
    const float yBelow = sb + gap;
    const float yAbove = st - gap - barH;
    float yInTop = st + 14.0f * sc;
    if (overlapsToolbar(yInTop)) yInTop = tbB + 10.0f * sc;

    if (yBelow + barH <= monB - margin && !overlapsToolbar(yBelow)) {
        by = yBelow;
    } else if (yAbove >= monT + margin && !overlapsToolbar(yAbove)) {
        by = yAbove;
    } else if (yInTop + barH <= monB - margin) {
        by = yInTop;
    } else {
        by = std::clamp(sb - barH - 14.0f * sc, monT + margin, std::max(monT + margin, monB - barH - margin));
    }

    outBar = {bx, by, bx + barW, by + barH};
    const float pad = 5.0f * sc;
    outStartBtn = {bx + pad, by + pad, bx + barW - 76.0f * sc, by + barH - pad};
    outCancelBtn = {outStartBtn.right + 6.0f * sc, by + pad, bx + barW - pad, by + barH - pad};
}

int SnipController::HitTestOverlayConfirmBar(float x, float y) const {
    if (m_phase != Phase::ConfirmVideo) return 0;
    D2D1_RECT_F bar, startBtn, cancelBtn;
    ComputeConfirmBarLayout(m_selRect, bar, startBtn, cancelBtn);
    if (PtInRectF(startBtn, x, y)) return kConfirmStart;
    if (PtInRectF(cancelBtn, x, y)) return kConfirmCancel;
    return 0;
}

SnipController::DragKind SnipController::HitTestSelectionHandles(POINT pt) const {
    if (m_phase != Phase::ConfirmVideo || m_settings.shape != CaptureShape::Region) {
        return DragKind::None;
    }
    const int tol = ScalePx(10.0f, m_uiDpiScale);
    const RECT& r = m_selRect;
    const bool nearL = std::abs(pt.x - r.left) <= tol;
    const bool nearR = std::abs(pt.x - r.right) <= tol;
    const bool nearT = std::abs(pt.y - r.top) <= tol;
    const bool nearB = std::abs(pt.y - r.bottom) <= tol;
    const bool inX = pt.x >= r.left - tol && pt.x <= r.right + tol;
    const bool inY = pt.y >= r.top - tol && pt.y <= r.bottom + tol;

    if (nearL && nearT) return DragKind::ResizeNW;
    if (nearR && nearT) return DragKind::ResizeNE;
    if (nearL && nearB) return DragKind::ResizeSW;
    if (nearR && nearB) return DragKind::ResizeSE;
    if (nearT && inX) return DragKind::ResizeN;
    if (nearB && inX) return DragKind::ResizeS;
    if (nearL && inY) return DragKind::ResizeW;
    if (nearR && inY) return DragKind::ResizeE;
    if (PtInRect(&r, pt)) return DragKind::MoveRect;
    return DragKind::None;
}

HCURSOR SnipController::CursorForDrag(DragKind kind) const {
    switch (kind) {
        case DragKind::ResizeNW:
        case DragKind::ResizeSE: return LoadCursorW(nullptr, IDC_SIZENWSE);
        case DragKind::ResizeNE:
        case DragKind::ResizeSW: return LoadCursorW(nullptr, IDC_SIZENESW);
        case DragKind::ResizeN:
        case DragKind::ResizeS:  return LoadCursorW(nullptr, IDC_SIZENS);
        case DragKind::ResizeW:
        case DragKind::ResizeE:  return LoadCursorW(nullptr, IDC_SIZEWE);
        case DragKind::MoveRect: return LoadCursorW(nullptr, IDC_SIZEALL);
        default:                 return LoadCursorW(nullptr, IDC_CROSS);
    }
}

void SnipController::HandleCaptureSelection(const RECT& screenRect, HWND winHwnd, HMONITOR mon) {
    if (m_settings.mode == CaptureMode::Screenshot) {
        CommitScreenshot(screenRect);
        return;
    }
    m_selRect = screenRect;
    m_selWindow = winHwnd;
    m_selMonitor = mon;
    if (m_settings.shape == CaptureShape::Fullscreen) {
        BeginVideoRecording();
    } else {
        m_phase = Phase::ConfirmVideo;
        RenderOverlay();
    }
}

void SnipController::CommitScreenshot(const RECT& screenRect) {
    CapturedBitmap crop{};
    if (!CropBitmap(m_snapshot, screenRect, crop)) {
        QuitCleanly(1);
        return;
    }
    CloseSelectionWindows();

    const std::wstring path = MakeDefaultScreenshotPath();
    SaveBitmapAsPng(crop, path);
    CopyBitmapToClipboard(nullptr, crop);

    m_phase = Phase::Toast;
    ShowToastWindow(false, path, crop.width, crop.height, 0, 0, false, &crop);
}

void SnipController::BeginVideoRecording() {
    RecordingConfig cfg{};
    cfg.shape = m_settings.shape;
    cfg.regionScreenRect = m_selRect;
    cfg.targetWindow = m_selWindow;
    cfg.targetMonitor = m_selMonitor ? m_selMonitor : m_activeMonitor;
    cfg.fps = m_settings.fps;
    cfg.audioEnabled = m_settings.audioEnabled;
    cfg.micEnabled = m_settings.micEnabled;
    cfg.micDeviceId = m_settings.micDeviceId;
    cfg.showCursor = m_settings.showCursor;
    cfg.outputPath = MakeDefaultVideoPath();

    m_recShape = cfg.shape;
    m_recCropRect = m_selRect;
    m_recMonitor = cfg.targetMonitor;
    m_activeVideoPath = cfg.outputPath;

    CloseSelectionWindows();

    if (m_recShape == CaptureShape::Region) {
        CreateRecordingWindows(m_recCropRect, m_recMonitor);
    } else {
        CreateRecordingWindows({}, m_recMonitor);
    }

    std::wstring err;
    if (!m_recorder.Start(cfg, err)) {
        CloseRecordingWindows();
        MessageBoxW(nullptr, err.c_str(), L"MacSnip", MB_ICONERROR | MB_OK);
        QuitCleanly(2);
        return;
    }
    m_phase = Phase::Recording;
    m_recPulseOn = true;
    SetTimer(m_recBarHwnd, kRecTimerId, 500, nullptr);
    RenderRecBar();
}

void SnipController::StopVideoRecording(bool discard) {
    if (m_recBarHwnd) KillTimer(m_recBarHwnd, kRecTimerId);
    RecordingStats stats{};
    m_recorder.Stop(discard, &stats);
    CloseRecordingWindows();

    if (discard) {
        QuitCleanly(0);
        return;
    }
    m_phase = Phase::Toast;
    ShowToastWindow(true, m_activeVideoPath,
                    stats.outWidth, stats.outHeight,
                    stats.elapsedMs, m_settings.fps,
                    stats.hwAccelerated, nullptr);
}

void SnipController::TogglePauseRecording() {
    const bool next = !m_recorder.IsPaused();
    m_recorder.SetPaused(next);
    if (m_recFrameHwnd && m_recShape == CaptureShape::Region) {
        UpdateRecordingFrame(m_recCropRect, next);
    }
    RenderRecBar();
}

void SnipController::OnActivateMessage() {
    if (m_phase == Phase::Recording) {
        StopVideoRecording(false);
    } else if (m_overlayHwnd) {
        SetForegroundWindow(m_overlayHwnd);
    } else if (m_toastHwnd) {
        CloseToastWindow();
        QuitCleanly(0);
    }
}

bool SnipController::CreateRecordingWindows(const RECT& cropRect, HMONITOR mon) {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        mi.rcMonitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    m_uiDpiScale = GetDpiScaleForMonitor(mon);

    // 1. Thin red crop border (Region mode only, click-through + excluded from capture)
    if (m_recShape == CaptureShape::Region && cropRect.right > cropRect.left && cropRect.bottom > cropRect.top) {
        const int pad = 3;
        m_recFrameHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
            kRecFrameClass, L"MacSnip Frame",
            WS_POPUP,
            cropRect.left - pad, cropRect.top - pad,
            (cropRect.right - cropRect.left) + pad * 2,
            (cropRect.bottom - cropRect.top) + pad * 2,
            nullptr, nullptr, m_hInst, nullptr);
        if (m_recFrameHwnd) {
            SetWindowDisplayAffinity(m_recFrameHwnd, WDA_EXCLUDEFROMCAPTURE);
            UpdateRecordingFrame(cropRect, false);
            ShowWindow(m_recFrameHwnd, SW_SHOWNOACTIVATE);
        }
    }

    // 2. Compact draggable recording control bar (excluded from capture)
    const int barW = ScalePx(318.0f, m_uiDpiScale);
    const int barH = ScalePx(44.0f, m_uiDpiScale);
    const int bx = (mi.rcMonitor.left + mi.rcMonitor.right - barW) / 2;
    const int by = mi.rcMonitor.top + ScalePx(14.0f, m_uiDpiScale);

    m_recBarHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRecBarClass, L"MacSnip Recorder",
        WS_POPUP,
        bx, by, barW, barH,
        nullptr, nullptr, m_hInst, this);
    if (!m_recBarHwnd) return false;
    SetWindowDisplayAffinity(m_recBarHwnd, WDA_EXCLUDEFROMCAPTURE);
    ApplyThemeToWindow(m_recBarHwnd, m_theme.backdropMode != 0);
    ShowWindow(m_recBarHwnd, SW_SHOWNOACTIVATE);
    RenderRecBar();
    return true;
}

void SnipController::UpdateRecordingFrame(const RECT& cropRect, bool paused) {
    if (!m_recFrameHwnd) return;
    const int pad = 3;
    const int w = (cropRect.right - cropRect.left) + pad * 2;
    const int h = (cropRect.bottom - cropRect.top) + pad * 2;
    if (w <= 0 || h <= 0) return;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        std::memset(bits, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        auto* px = static_cast<uint32_t*>(bits);
        // Premultiplied ARGB: red #FF453A (recording) or amber #FF9F0A (paused)
        const uint32_t col = paused ? 0xE6E68F0Au : 0xE6E63E34u;
        const int thick = 2;
        for (int y = 0; y < h; y++) {
            const bool yEdge = (y < thick || y >= h - thick);
            for (int x = 0; x < w; x++) {
                if (yEdge || x < thick || x >= w - thick) {
                    px[static_cast<size_t>(y) * w + x] = col;
                }
            }
        }
        HGDIOBJ oldObj = SelectObject(memDc, dib);
        POINT dstPt{cropRect.left - pad, cropRect.top - pad};
        POINT srcPt{0, 0};
        SIZE sz{w, h};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(m_recFrameHwnd, screenDc, &dstPt, &sz, memDc, &srcPt, 0, &bf, ULW_ALPHA);
        SelectObject(memDc, oldObj);
        DeleteObject(dib);
    }
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

void SnipController::CloseRecordingWindows() {
    m_recBarRt.Reset();
    if (m_recBarHwnd) {
        KillTimer(m_recBarHwnd, kRecTimerId);
        DestroyWindow(m_recBarHwnd);
        m_recBarHwnd = nullptr;
    }
    if (m_recFrameHwnd) {
        DestroyWindow(m_recFrameHwnd);
        m_recFrameHwnd = nullptr;
    }
}

bool SnipController::ShowToastWindow(bool isVideo, const std::wstring& filePath,
                                     int width, int height, uint64_t durationMs, int fps,
                                     bool hwAccel, const CapturedBitmap* previewBmp) {
    m_toastIsVideo = isVideo;
    m_toastFilePath = filePath;
    m_toastCopiedFlash.clear();
    m_toastCopiedTicks = 0;
    m_toastD2dThumb.Reset();
    m_toastPreview = {};

    const uint64_t bytes = QueryFileSizeBytes(filePath);
    WCHAR subBuf[160]{};
    if (isVideo) {
        std::swprintf(subBuf, ARRAYSIZE(subBuf), L"%dx%d \u00B7 %ls \u00B7 %d FPS%ls \u00B7 %ls",
                      width, height, FormatTimestampMmSs(durationMs).c_str(), fps,
                      hwAccel ? L" (GPU)" : L"", FormatFileSizeLabel(bytes).c_str());
        m_toastTitle = maci18n::T(L"Recording saved", L"Enregistrement enregistr\u00e9", L"\u5f55\u5c4f\u5df2\u4fdd\u5b58");
    } else {
        std::swprintf(subBuf, ARRAYSIZE(subBuf), L"%dx%d \u00B7 %ls",
                      width, height, FormatFileSizeLabel(bytes).c_str());
        m_toastTitle = maci18n::T(L"Screenshot copied & saved", L"Capture copi\u00e9e et enregistr\u00e9e", L"\u622a\u56fe\u5df2\u590d\u5236\u5e76\u4fdd\u5b58");
        if (previewBmp && previewBmp->width > 0 && previewBmp->height > 0) {
            m_toastPreview = *previewBmp;
        }
    }
    m_toastSubtitle = subBuf;

    POINT cur{};
    GetCursorPos(&cur);
    auto mon = MonitorForPoint(cur);
    m_uiDpiScale = mon.dpiScale;
    const int tw = ScalePx(isVideo ? 426.0f : 364.0f, m_uiDpiScale);
    const int th = ScalePx(isVideo ? 116.0f : 124.0f, m_uiDpiScale);
    const int tx = mon.bounds.right - tw - ScalePx(18.0f, m_uiDpiScale);
    const int ty = mon.bounds.bottom - th - ScalePx(86.0f, m_uiDpiScale);

    m_toastHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kToastClass, L"MacSnip Toast",
        WS_POPUP,
        tx, ty, tw, th,
        nullptr, nullptr, m_hInst, this);
    if (!m_toastHwnd) {
        QuitCleanly(0);
        return false;
    }
    ApplyThemeToWindow(m_toastHwnd, m_theme.backdropMode != 0);
    ShowWindow(m_toastHwnd, SW_SHOWNOACTIVATE);
    m_toastTicksLeft = 16;  // 8s @ 500ms tick
    SetTimer(m_toastHwnd, kToastTimerId, 500, nullptr);
    RenderToast();
    return true;
}

void SnipController::CloseToastWindow() {
    m_toastD2dThumb.Reset();
    m_toastRt.Reset();
    if (m_toastHwnd) {
        KillTimer(m_toastHwnd, kToastTimerId);
        DestroyWindow(m_toastHwnd);
        m_toastHwnd = nullptr;
    }
}

void SnipController::DoToastSaveAs() {
    if (m_toastFilePath.empty()) return;
    WCHAR buf[MAX_PATH]{};
    const size_t slash = m_toastFilePath.find_last_of(L"\\/");
    std::wstring initName = (slash == std::wstring::npos) ? m_toastFilePath : m_toastFilePath.substr(slash + 1);
    wcsncpy_s(buf, initName.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_toastHwnd;
    ofn.lpstrFilter = m_toastIsVideo ? L"MP4 Video (*.mp4)\0*.mp4\0All Files\0*.*\0"
                                     : L"PNG Image (*.png)\0*.png\0All Files\0*.*\0";
    ofn.lpstrDefExt = m_toastIsVideo ? L"mp4" : L"png";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = ARRAYSIZE(buf);
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        CopyFileW(m_toastFilePath.c_str(), buf, FALSE);
        m_toastFilePath = buf;
        m_toastCopiedFlash = maci18n::T(L"Saved!", L"Enregistr\u00e9 !", L"\u5df2\u4fdd\u5b58");
        m_toastCopiedTicks = 4;
        RenderToast();
    }
}

int SnipController::HitTestButtons(const std::vector<ButtonHit>& btns, float x, float y) const {
    for (const auto& b : btns) {
        if (PtInRectF(b.rc, x, y)) return b.id;
    }
    return 0;
}

void SnipController::RenderOverlay() {
    if (!EnsureRenderTarget(m_overlayHwnd, m_overlayRt, false)) return;
    if (!m_overlayBmp && m_snapshot.width > 0 && m_snapshot.height > 0 && !m_snapshot.bgra.empty()) {
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        m_overlayRt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT>(m_snapshot.width), static_cast<UINT>(m_snapshot.height)),
            m_snapshot.bgra.data(), static_cast<UINT>(m_snapshot.width) * 4u, bp, &m_overlayBmp);
    }

    auto* rt = m_overlayRt.Get();
    rt->BeginDraw();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());

    const float fullW = static_cast<float>(m_snapshot.width);
    const float fullH = static_cast<float>(m_snapshot.height);
    if (m_overlayBmp) {
        rt->DrawBitmap(m_overlayBmp.Get(), D2D1::RectF(0, 0, fullW, fullH));
    } else {
        rt->Clear(D2D1::ColorF(0.05f, 0.05f, 0.07f, 1.0f));
    }

    const bool hasCutout =
        (m_phase == Phase::ConfirmVideo) ||
        (m_dragKind != DragKind::None) ||
        (m_hasHover && m_hoverRect.right > m_hoverRect.left && m_hoverRect.bottom > m_hoverRect.top);
    const RECT cutoutScr = (m_phase == Phase::ConfirmVideo || m_dragKind != DragKind::None)
                               ? m_selRect
                               : m_hoverRect;

    ComPtr<ID2D1SolidColorBrush> scrimBr, borderBr, glowBr, pillBgBr, textBr, accentBr, mutedBr, handleBr;
    rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.48f), &scrimBr);
    const D2D1_COLOR_F accent = (m_settings.mode == CaptureMode::Video)
                                    ? macui::kDangerRedD2D()
                                    : macui::GetThemeAccentD2D(m_theme, 1.0f);
    rt->CreateSolidColorBrush(accent, &borderBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(accent.r, accent.g, accent.b, 0.25f), &glowBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.09f, 0.10f, 0.13f, 0.88f), &pillBgBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.97f, 0.98f, 1.0f), &textBr);
    rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, 1.0f), &accentBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.75f, 0.78f, 0.84f, 1.0f), &mutedBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &handleBr);

    if (hasCutout) {
        const float ox = static_cast<float>(m_snapshot.originX);
        const float oy = static_cast<float>(m_snapshot.originY);
        const float cl = std::clamp(static_cast<float>(cutoutScr.left) - ox, 0.0f, fullW);
        const float ct = std::clamp(static_cast<float>(cutoutScr.top) - oy, 0.0f, fullH);
        const float cr = std::clamp(static_cast<float>(cutoutScr.right) - ox, 0.0f, fullW);
        const float cb = std::clamp(static_cast<float>(cutoutScr.bottom) - oy, 0.0f, fullH);

        // 4-rect scrim leaving cutout crystal clear
        if (ct > 0) rt->FillRectangle(D2D1::RectF(0, 0, fullW, ct), scrimBr.Get());
        if (cb < fullH) rt->FillRectangle(D2D1::RectF(0, cb, fullW, fullH), scrimBr.Get());
        if (cl > 0) rt->FillRectangle(D2D1::RectF(0, ct, cl, cb), scrimBr.Get());
        if (cr < fullW) rt->FillRectangle(D2D1::RectF(cr, ct, fullW, cb), scrimBr.Get());

        // Crisp accent border + subtle outer glow
        const float sc = m_uiDpiScale;
        rt->DrawRectangle(D2D1::RectF(cl - 2.0f, ct - 2.0f, cr + 2.0f, cb + 2.0f), glowBr.Get(), 4.0f);
        rt->DrawRectangle(D2D1::RectF(cl, ct, cr, cb), borderBr.Get(), 2.0f * std::max(1.0f, sc * 0.85f));

        // 8 circular resize handles in ConfirmVideo + Region mode
        if (m_phase == Phase::ConfirmVideo && m_settings.shape == CaptureShape::Region) {
            const float mx = (cl + cr) * 0.5f;
            const float my = (ct + cb) * 0.5f;
            const float pts[8][2] = {
                {cl, ct}, {mx, ct}, {cr, ct},
                {cl, my},           {cr, my},
                {cl, cb}, {mx, cb}, {cr, cb},
            };
            const float hr = 5.5f * sc;
            for (const auto& p : pts) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(p[0], p[1]), hr, hr), handleBr.Get());
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(p[0], p[1]), hr, hr), borderBr.Get(), 2.0f);
            }
        }

        // Size / title badge
        const int cw = cutoutScr.right - cutoutScr.left;
        const int ch = cutoutScr.bottom - cutoutScr.top;
        WCHAR badge[160]{};
        if (m_settings.shape == CaptureShape::Window && m_phase != Phase::ConfirmVideo && !m_hoverTitle.empty()) {
            std::wstring shortTitle = m_hoverTitle.size() > 42 ? (m_hoverTitle.substr(0, 41) + L"\u2026") : m_hoverTitle;
            std::swprintf(badge, ARRAYSIZE(badge), L"%ls  \u00B7  %d \u00D7 %d", shortTitle.c_str(), cw, ch);
        } else {
            std::swprintf(badge, ARRAYSIZE(badge), L"%d \u00D7 %d", cw, ch);
        }
        const float bw = std::max(84.0f, static_cast<float>(wcslen(badge)) * 7.8f + 22.0f) * sc;
        const float bh = 26.0f * sc;
        float bx = cl;
        float by = ct - bh - 8.0f * sc;
        if (by < 8.0f * sc) by = ct + 8.0f * sc;
        bx = std::clamp(bx, 8.0f * sc, std::max(8.0f * sc, fullW - bw - 8.0f * sc));
        D2D1_ROUNDED_RECT brr{D2D1::RectF(bx, by, bx + bw, by + bh), bh * 0.5f, bh * 0.5f};
        rt->FillRoundedRectangle(brr, pillBgBr.Get());
        ComPtr<ID2D1SolidColorBrush> hairline;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.16f), &hairline);
        rt->DrawRoundedRectangle(brr, hairline.Get(), 1.0f);
        ComPtr<IDWriteTextFormat> scaledSmall;
        m_dwrite->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   11.5f * sc, L"", &scaledSmall);
        if (scaledSmall) {
            scaledSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            scaledSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            scaledSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            rt->DrawText(badge, static_cast<UINT32>(wcslen(badge)), scaledSmall.Get(),
                         brr.rect, textBr.Get());
        }
    } else {
        rt->FillRectangle(D2D1::RectF(0, 0, fullW, fullH), scrimBr.Get());
    }

    // Video pre-start Confirm bar (Start / Cancel)
    if (m_phase == Phase::ConfirmVideo) {
        D2D1_RECT_F bar, startBtn, cancelBtn;
        ComputeConfirmBarLayout(m_selRect, bar, startBtn, cancelBtn);
        const float sc = m_uiDpiScale;

        D2D1_ROUNDED_RECT barRr{bar, 20.0f * sc, 20.0f * sc};
        rt->FillRoundedRectangle(barRr, pillBgBr.Get());
        ComPtr<ID2D1SolidColorBrush> lineBr, startBr, cancelBgBr;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.18f), &lineBr);
        rt->DrawRoundedRectangle(barRr, lineBr.Get(), 1.0f);

        const bool startHot = (m_overlayHoverBtn == kConfirmStart);
        const bool cancelHot = (m_overlayHoverBtn == kConfirmCancel);
        rt->CreateSolidColorBrush(startHot ? D2D1::ColorF(1.0f, 0.34f, 0.28f, 1.0f)
                                           : macui::kDangerRedD2D(), &startBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, cancelHot ? 0.18f : 0.08f), &cancelBgBr);

        D2D1_ROUNDED_RECT srr{startBtn, 15.0f * sc, 15.0f * sc};
        rt->FillRoundedRectangle(srr, startBr.Get());
        D2D1_ROUNDED_RECT crr{cancelBtn, 15.0f * sc, 15.0f * sc};
        rt->FillRoundedRectangle(crr, cancelBgBr.Get());

        ComPtr<IDWriteTextFormat> sfmt;
        m_dwrite->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   12.5f * sc, L"", &sfmt);
        if (sfmt) {
            sfmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            sfmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            sfmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            WCHAR startLbl[64]{};
            std::swprintf(startLbl, ARRAYSIZE(startLbl), L"\u25CF  %ls",
                          maci18n::T(L"Start", L"D\u00e9marrer", L"\u5f00\u59cb"));
            rt->DrawText(startLbl, static_cast<UINT32>(wcslen(startLbl)), sfmt.Get(), startBtn, textBr.Get());
            PCWSTR cancelLbl = maci18n::T(L"Cancel", L"Annuler", L"\u53d6\u6d88");
            rt->DrawText(cancelLbl, static_cast<UINT32>(wcslen(cancelLbl)), sfmt.Get(), cancelBtn, textBr.Get());
        }
    }

    HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        m_overlayBmp.Reset();
        m_overlayRt.Reset();
    }
}

void SnipController::RenderToolbar() {
    if (!m_toolbarHwnd || !EnsureRenderTarget(m_toolbarHwnd, m_toolbarRt, true)) return;
    m_toolbarRt->SetDpi(96.0f * m_uiDpiScale, 96.0f * m_uiDpiScale);

    RECT cr{};
    GetClientRect(m_toolbarHwnd, &cr);
    const float w = ToDip(cr.right - cr.left, m_uiDpiScale);
    const float h = ToDip(cr.bottom - cr.top, m_uiDpiScale);

    auto* rt = m_toolbarRt.Get();
    rt->BeginDraw();
    DrawGlassPillBg(rt, D2D1::RectF(0, 0, w, h), m_theme, 16.0f);

    ComPtr<ID2D1SolidColorBrush> textBr, mutedBr, hoverBr, accentBr, divBr, activeSoftBr;
    rt->CreateSolidColorBrush(macui::kTextPrimaryD2D(), &textBr);
    rt->CreateSolidColorBrush(macui::kTextSecondaryD2D(), &mutedBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.13f), &hoverBr);
    rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, 1.0f), &accentBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.14f), &divBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.16f), &activeSoftBr);

    m_toolbarBtns.clear();
    float x = 8.0f;
    const float cy = h * 0.5f;
    const float btnH = 32.0f;
    const float btnTop = cy - btnH * 0.5f;

    auto drawDivider = [&]() {
        x += 5.0f;
        rt->DrawLine(D2D1::Point2F(x, cy - 10.0f), D2D1::Point2F(x, cy + 10.0f), divBr.Get(), 1.0f);
        x += 6.0f;
    };

    auto drawIconBtn = [&](int id, WCHAR glyph, bool active, bool accentActive = false) {
        const float bw = 34.0f;
        D2D1_RECT_F rc{x, btnTop, x + bw, btnTop + btnH};
        m_toolbarBtns.push_back({id, rc});
        const bool hot = (m_toolbarHoverBtn == id);
        if (active) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9.0f, 9.0f),
                                     accentActive ? accentBr.Get() : activeSoftBr.Get());
        } else if (hot) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9.0f, 9.0f), hoverBr.Get());
        }
        DrawIconText(rt, m_fmtIcon.Get(), glyph, rc, active ? textBr.Get() : mutedBr.Get());
        x += bw + 3.0f;
    };

    // Mode switch: Screenshot / Video
    drawIconBtn(kBtnModeShot, 0xE722, m_settings.mode == CaptureMode::Screenshot, true);
    drawIconBtn(kBtnModeVideo, 0xE714, m_settings.mode == CaptureMode::Video, false);
    if (m_settings.mode == CaptureMode::Video) {
        ComPtr<ID2D1SolidColorBrush> redBr;
        rt->CreateSolidColorBrush(macui::kDangerRedD2D(), &redBr);
        rt->FillRoundedRectangle(D2D1::RoundedRect(m_toolbarBtns.back().rc, 9.0f, 9.0f), redBr.Get());
        DrawIconText(rt, m_fmtIcon.Get(), 0xE714, m_toolbarBtns.back().rc, textBr.Get());
    }

    drawDivider();

    // Target shapes: Region / Window / Fullscreen
    drawIconBtn(kBtnShapeRegion, 0xE7A8, m_settings.shape == CaptureShape::Region);
    drawIconBtn(kBtnShapeWindow, 0xE737, m_settings.shape == CaptureShape::Window);
    drawIconBtn(kBtnShapeFull, 0xE740, m_settings.shape == CaptureShape::Fullscreen);

    // Video options: FPS (30 / 50 / 60 / 120), Audio, Cursor
    if (m_settings.mode == CaptureMode::Video) {
        drawDivider();
        for (int i = 0; i < 4; i++) {
            const int fpsVal = kFpsOptions[i];
            const float bw = (fpsVal >= 100) ? 40.0f : 34.0f;
            D2D1_RECT_F rc{x, btnTop, x + bw, btnTop + btnH};
            m_toolbarBtns.push_back({kFpsIds[i], rc});
            const bool active = (m_settings.fps == fpsVal);
            const bool hot = (m_toolbarHoverBtn == kFpsIds[i]);
            if (active) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9.0f, 9.0f), accentBr.Get());
            } else if (hot) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9.0f, 9.0f), hoverBr.Get());
            }
            DrawLabelText(rt, active ? m_fmtUiBold.Get() : m_fmtSmall.Get(),
                          std::to_wstring(fpsVal), rc, active ? textBr.Get() : mutedBr.Get());
            x += bw + 3.0f;
        }
        drawDivider();
        drawIconBtn(kBtnAudio, m_settings.audioEnabled ? 0xE767 : 0xE74F, m_settings.audioEnabled);
        drawIconBtn(kBtnMic, m_settings.micEnabled ? 0xE720 : 0xEC54, m_settings.micEnabled);
        {
            x -= 2.0f;
            const float bw = 22.0f;
            D2D1_RECT_F rc{x, btnTop, x + bw, btnTop + btnH};
            m_toolbarBtns.push_back({kBtnMicDevice, rc});
            if (m_toolbarHoverBtn == kBtnMicDevice) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 7.0f, 7.0f), hoverBr.Get());
            }
            DrawLabelText(rt, m_fmtSmall.Get(), L"\u25BE", rc,
                          m_settings.micEnabled ? textBr.Get() : mutedBr.Get());
            x += bw + 3.0f;
        }
        drawIconBtn(kBtnCursor, 0xE8B0, m_settings.showCursor);
    }

    drawDivider();
    drawIconBtn(kBtnClose, 0xE711, false);

    HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) m_toolbarRt.Reset();
}

void SnipController::RenderRecBar() {
    if (!m_recBarHwnd || !EnsureRenderTarget(m_recBarHwnd, m_recBarRt, true)) return;
    m_recBarRt->SetDpi(96.0f * m_uiDpiScale, 96.0f * m_uiDpiScale);

    RECT cr{};
    GetClientRect(m_recBarHwnd, &cr);
    const float w = ToDip(cr.right - cr.left, m_uiDpiScale);
    const float h = ToDip(cr.bottom - cr.top, m_uiDpiScale);
    const RecordingStats st = m_recorder.GetStats();

    auto* rt = m_recBarRt.Get();
    rt->BeginDraw();
    DrawGlassPillBg(rt, D2D1::RectF(0, 0, w, h), m_theme, 22.0f);

    ComPtr<ID2D1SolidColorBrush> textBr, mutedBr, redBr, amberBr, hoverBr, pillBr, divBr;
    rt->CreateSolidColorBrush(macui::kTextPrimaryD2D(), &textBr);
    rt->CreateSolidColorBrush(macui::kTextSecondaryD2D(), &mutedBr);
    rt->CreateSolidColorBrush(macui::kDangerRedD2D(), &redBr);
    rt->CreateSolidColorBrush(macui::kDiskOrangeD2D(), &amberBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.14f), &hoverBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.08f), &pillBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.14f), &divBr);

    const float cy = h * 0.5f;

    // Pulsing status dot
    const float dotAlpha = st.paused ? 1.0f : (m_recPulseOn ? 1.0f : 0.35f);
    ComPtr<ID2D1SolidColorBrush> dotBr;
    D2D1_COLOR_F dc = st.paused ? macui::kDiskOrangeD2D() : macui::kDangerRedD2D();
    dc.a = dotAlpha;
    rt->CreateSolidColorBrush(dc, &dotBr);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18.0f, cy), 5.0f, 5.0f), dotBr.Get());

    // Elapsed timer MM:SS
    const std::wstring ts = FormatTimestampMmSs(st.elapsedMs);
    DrawLabelText(rt, m_fmtMono.Get(), ts, D2D1::RectF(28.0f, 0, 82.0f, h), textBr.Get());

    // Target FPS badge
    WCHAR fpsTxt[32]{};
    std::swprintf(fpsTxt, ARRAYSIZE(fpsTxt), L"%d FPS", m_settings.fps);
    D2D1_RECT_F fpsRc{84.0f, cy - 11.0f, 142.0f, cy + 11.0f};
    rt->FillRoundedRectangle(D2D1::RoundedRect(fpsRc, 6.0f, 6.0f), pillBr.Get());
    DrawLabelText(rt, m_fmtSmall.Get(), fpsTxt, fpsRc, st.hwAccelerated ? textBr.Get() : mutedBr.Get());

    // Divider
    rt->DrawLine(D2D1::Point2F(152.0f, cy - 10.0f), D2D1::Point2F(152.0f, cy + 10.0f), divBr.Get(), 1.0f);

    m_recBarBtns.clear();
    const float btnTop = cy - 14.0f;

    // Pause / Resume
    D2D1_RECT_F pauseRc{162.0f, btnTop, 196.0f, btnTop + 28.0f};
    m_recBarBtns.push_back({kRecPause, pauseRc});
    if (m_recBarHoverBtn == kRecPause || st.paused) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(pauseRc, 8.0f, 8.0f), hoverBr.Get());
    }
    DrawIconText(rt, m_fmtIcon.Get(), st.paused ? 0xE768 : 0xE769, pauseRc,
                 st.paused ? amberBr.Get() : textBr.Get());

    // Stop (red pill)
    D2D1_RECT_F stopRc{202.0f, btnTop, 266.0f, btnTop + 28.0f};
    m_recBarBtns.push_back({kRecStop, stopRc});
    ComPtr<ID2D1SolidColorBrush> stopFill;
    rt->CreateSolidColorBrush(m_recBarHoverBtn == kRecStop ? D2D1::ColorF(1.0f, 0.34f, 0.28f, 1.0f)
                                                           : macui::kDangerRedD2D(), &stopFill);
    rt->FillRoundedRectangle(D2D1::RoundedRect(stopRc, 14.0f, 14.0f), stopFill.Get());
    DrawLabelText(rt, m_fmtUiBold.Get(),
                  maci18n::T(L"\u25A0 Stop", L"\u25A0 Stop", L"\u25A0 \u505c\u6b62"),
                  stopRc, textBr.Get());

    // Discard (trash)
    D2D1_RECT_F delRc{272.0f, btnTop, 306.0f, btnTop + 28.0f};
    m_recBarBtns.push_back({kRecDiscard, delRc});
    if (m_recBarHoverBtn == kRecDiscard) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(delRc, 8.0f, 8.0f), hoverBr.Get());
    }
    DrawIconText(rt, m_fmtIcon.Get(), 0xE74D, delRc,
                 m_recBarHoverBtn == kRecDiscard ? redBr.Get() : mutedBr.Get());

    HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) m_recBarRt.Reset();
}

void SnipController::RenderToast() {
    if (!m_toastHwnd || !EnsureRenderTarget(m_toastHwnd, m_toastRt, true)) return;
    m_toastRt->SetDpi(96.0f * m_uiDpiScale, 96.0f * m_uiDpiScale);

    if (!m_toastIsVideo && !m_toastD2dThumb && !m_toastPreview.bgra.empty()) {
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        m_toastRt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT>(m_toastPreview.width), static_cast<UINT>(m_toastPreview.height)),
            m_toastPreview.bgra.data(), static_cast<UINT>(m_toastPreview.width) * 4u, bp, &m_toastD2dThumb);
    }

    RECT cr{};
    GetClientRect(m_toastHwnd, &cr);
    const float w = ToDip(cr.right - cr.left, m_uiDpiScale);
    const float h = ToDip(cr.bottom - cr.top, m_uiDpiScale);

    auto* rt = m_toastRt.Get();
    rt->BeginDraw();
    DrawGlassPillBg(rt, D2D1::RectF(0, 0, w, h), m_theme, 16.0f);

    ComPtr<ID2D1SolidColorBrush> textBr, mutedBr, hoverBr, accentBr, surfaceBr, greenBr;
    rt->CreateSolidColorBrush(macui::kTextPrimaryD2D(), &textBr);
    rt->CreateSolidColorBrush(macui::kTextSecondaryD2D(), &mutedBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.14f), &hoverBr);
    rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, 1.0f), &accentBr);
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.08f), &surfaceBr);
    rt->CreateSolidColorBrush(macui::kMemGreenD2D(), &greenBr);

    // Thumbnail or video badge on left
    D2D1_RECT_F thumbRc{12.0f, 12.0f, 76.0f, 64.0f};
    if (m_toastD2dThumb) {
        const float bw = static_cast<float>(m_toastPreview.width);
        const float bh = static_cast<float>(m_toastPreview.height);
        const float scale = std::min((thumbRc.right - thumbRc.left) / bw, (thumbRc.bottom - thumbRc.top) / bh);
        const float dw = bw * scale;
        const float dh = bh * scale;
        const float dx = thumbRc.left + ((thumbRc.right - thumbRc.left) - dw) * 0.5f;
        const float dy = thumbRc.top + ((thumbRc.bottom - thumbRc.top) - dh) * 0.5f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(thumbRc, 8.0f, 8.0f), surfaceBr.Get());
        rt->DrawBitmap(m_toastD2dThumb.Get(), D2D1::RectF(dx, dy, dx + dw, dy + dh));
    } else {
        rt->FillRoundedRectangle(D2D1::RoundedRect(thumbRc, 10.0f, 10.0f), surfaceBr.Get());
        DrawIconText(rt, m_fmtIcon.Get(), m_toastIsVideo ? 0xE714 : 0xE722, thumbRc,
                     m_toastIsVideo ? accentBr.Get() : textBr.Get());
    }

    // Header title + subtitle
    ComPtr<IDWriteTextFormat> fmtLeftBold, fmtLeftSmall;
    m_dwrite->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               13.0f, L"", &fmtLeftBold);
    m_dwrite->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.5f, L"", &fmtLeftSmall);
    if (fmtLeftBold) {
        fmtLeftBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtLeftBold->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        const std::wstring& titleStr = m_toastCopiedFlash.empty() ? m_toastTitle : m_toastCopiedFlash;
        DrawLabelText(rt, fmtLeftBold.Get(), titleStr, D2D1::RectF(88.0f, 12.0f, w - 66.0f, 36.0f),
                      m_toastCopiedFlash.empty() ? textBr.Get() : greenBr.Get());
    }
    if (fmtLeftSmall) {
        fmtLeftSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmtLeftSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DrawLabelText(rt, fmtLeftSmall.Get(), m_toastSubtitle, D2D1::RectF(88.0f, 36.0f, w - 16.0f, 60.0f),
                      mutedBr.Get());
    }

    m_toastBtns.clear();

    // Trash (delete capture) and Close buttons top-right
    D2D1_RECT_F delRc{w - 60.0f, 10.0f, w - 38.0f, 32.0f};
    D2D1_RECT_F closeRc{w - 32.0f, 10.0f, w - 10.0f, 32.0f};
    m_toastBtns.push_back({kToastDelete, delRc});
    m_toastBtns.push_back({kToastClose, closeRc});
    IDWriteTextFormat* btnIconFmt = m_fmtIconSmall ? m_fmtIconSmall.Get() : m_fmtIcon.Get();

    if (m_toastHoverBtn == kToastDelete) {
        ComPtr<ID2D1SolidColorBrush> delHoverBr, delIconBr;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.92f, 0.26f, 0.28f, 0.28f), &delHoverBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.45f, 0.45f, 1.0f), &delIconBr);
        if (delHoverBr) rt->FillRoundedRectangle(D2D1::RoundedRect(delRc, 7.0f, 7.0f), delHoverBr.Get());
        DrawIconText(rt, btnIconFmt, 0xE74D, delRc, delIconBr ? delIconBr.Get() : textBr.Get());
    } else {
        DrawIconText(rt, btnIconFmt, 0xE74D, delRc, mutedBr.Get());
    }

    if (m_theme.windowBtnStyle == 0) {
        const D2D1_POINT_2F cc{(closeRc.left + closeRc.right) * 0.5f, (closeRc.top + closeRc.bottom) * 0.5f};
        const float rOrb = 6.5f;
        const bool hot = (m_toastHoverBtn == kToastClose);
        ComPtr<ID2D1SolidColorBrush> orbBr, rimBr, crossBr;
        rt->CreateSolidColorBrush(hot ? D2D1::ColorF(1.0f, 0.44f, 0.41f, 1.0f)
                                      : D2D1::ColorF(1.0f, 0.373f, 0.341f, 1.0f), &orbBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.22f, 0.20f, 0.85f), &rimBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(0.32f, 0.04f, 0.04f, 0.90f), &crossBr);
        if (orbBr) rt->FillEllipse(D2D1::Ellipse(cc, rOrb, rOrb), orbBr.Get());
        if (rimBr) rt->DrawEllipse(D2D1::Ellipse(cc, rOrb, rOrb), rimBr.Get(), 0.75f);
        if (hot && crossBr) {
            const float d = 2.8f;
            rt->DrawLine(D2D1::Point2F(cc.x - d, cc.y - d), D2D1::Point2F(cc.x + d, cc.y + d), crossBr.Get(), 1.25f);
            rt->DrawLine(D2D1::Point2F(cc.x + d, cc.y - d), D2D1::Point2F(cc.x - d, cc.y + d), crossBr.Get(), 1.25f);
        }
    } else {
        if (m_toastHoverBtn == kToastClose) {
            ComPtr<ID2D1SolidColorBrush> closeHoverBr, whiteBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.90f, 0.25f, 0.28f, 0.82f), &closeHoverBr);
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &whiteBr);
            if (closeHoverBr) rt->FillRoundedRectangle(D2D1::RoundedRect(closeRc, 7.0f, 7.0f), closeHoverBr.Get());
            DrawIconText(rt, btnIconFmt, 0xE711, closeRc, whiteBr ? whiteBr.Get() : textBr.Get());
        } else {
            DrawIconText(rt, btnIconFmt, 0xE711, closeRc, mutedBr.Get());
        }
    }

    // Action row (5 buttons for video incl. Trim, 4 for screenshot)
    const float rowTop = h - 42.0f;
    const float rowH = 30.0f;
    const float pad = 12.0f;
    const float gap = 6.0f;
    struct ToastAction { int id; PCWSTR lbl; bool primary; };
    const ToastAction videoActions[5] = {
        {kToastOpen,   maci18n::T(L"Play", L"Lire", L"\u64ad\u653e"), true},
        {kToastTrim,   maci18n::T(L"Trim", L"Couper", L"\u526a\u8f91"), false},
        {kToastFinder, L"Finder", false},
        {kToastCopy,   maci18n::T(L"Copy", L"Copier", L"\u590d\u5236"), false},
        {kToastSaveAs, maci18n::T(L"Save", L"Enreg.", L"\u53e6\u5b58"), false},
    };
    const ToastAction shotActions[4] = {
        {kToastOpen,   maci18n::T(L"Open", L"Ouvrir", L"\u6253\u5f00"), true},
        {kToastFinder, L"Finder", false},
        {kToastCopy,   maci18n::T(L"Copy", L"Copier", L"\u590d\u5236"), false},
        {kToastSaveAs, maci18n::T(L"Save", L"Enreg.", L"\u53e6\u5b58"), false},
    };
    const int actionCount = m_toastIsVideo ? 5 : 4;
    const ToastAction* actions = m_toastIsVideo ? videoActions : shotActions;
    const float btnW = (w - pad * 2.0f - gap * static_cast<float>(actionCount - 1)) / static_cast<float>(actionCount);
    for (int i = 0; i < actionCount; i++) {
        D2D1_RECT_F rc{pad + i * (btnW + gap), rowTop, pad + i * (btnW + gap) + btnW, rowTop + rowH};
        m_toastBtns.push_back({actions[i].id, rc});
        const bool hot = (m_toastHoverBtn == actions[i].id);
        if (actions[i].primary) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.0f, 8.0f), accentBr.Get());
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.0f, 8.0f),
                                     hot ? hoverBr.Get() : surfaceBr.Get());
        }
        DrawLabelText(rt, actions[i].primary ? m_fmtUiBold.Get() : m_fmtSmall.Get(),
                      actions[i].lbl, rc, textBr.Get());
    }

    HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        m_toastD2dThumb.Reset();
        m_toastRt.Reset();
    }
}

// ---------------------------------------------------------------------------
// Window Procedures
// ---------------------------------------------------------------------------

LRESULT CALLBACK SnipController::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SnipController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<SnipController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SnipController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == self->m_themeMsg || msg == self->m_langMsg) {
        self->ReloadTheme();
        return 0;
    }
    if (msg == self->m_activateMsg) {
        self->OnActivateMessage();
        return 0;
    }

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->RenderOverlay();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_KEYDOWN: {
            if (wp == VK_ESCAPE) {
                if (self->m_phase == Phase::ConfirmVideo) {
                    self->m_phase = Phase::Selecting;
                    self->m_selRect = {};
                    self->m_selWindow = nullptr;
                    self->RenderOverlay();
                } else {
                    self->CloseSelectionWindows();
                    self->QuitCleanly(0);
                }
                return 0;
            }
            if ((wp == VK_RETURN || wp == VK_SPACE) && self->m_phase == Phase::ConfirmVideo) {
                self->BeginVideoRecording();
                return 0;
            }
            if (wp == '1') { self->SetShape(CaptureShape::Region); return 0; }
            if (wp == '2') { self->SetShape(CaptureShape::Window); return 0; }
            if (wp == '3') { self->SetShape(CaptureShape::Fullscreen); return 0; }
            return 0;
        }
        case WM_SETCURSOR: {
            if (self->m_phase == Phase::ConfirmVideo && self->m_overlayHoverBtn != 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            POINT pt{};
            GetCursorPos(&pt);
            if (self->m_dragKind != DragKind::None) {
                SetCursor(self->CursorForDrag(self->m_dragKind));
                return TRUE;
            }
            if (self->m_phase == Phase::ConfirmVideo) {
                DragKind dk = self->HitTestSelectionHandles(pt);
                SetCursor(self->CursorForDrag(dk));
                return TRUE;
            }
            SetCursor(LoadCursorW(nullptr,
                                  self->m_settings.shape == CaptureShape::Region ? IDC_CROSS : IDC_HAND));
            return TRUE;
        }
        case WM_LBUTTONDOWN: {
            const float cx = static_cast<float>(GET_X_LPARAM(lp));
            const float cy = static_cast<float>(GET_Y_LPARAM(lp));
            POINT scrPt{static_cast<int>(cx) + self->m_snapshot.originX,
                        static_cast<int>(cy) + self->m_snapshot.originY};

            if (self->m_phase == Phase::ConfirmVideo) {
                const int hit = self->HitTestOverlayConfirmBar(cx, cy);
                if (hit == kConfirmStart) {
                    self->BeginVideoRecording();
                    return 0;
                }
                if (hit == kConfirmCancel) {
                    self->m_phase = Phase::Selecting;
                    self->m_selRect = {};
                    self->m_selWindow = nullptr;
                    self->RenderOverlay();
                    return 0;
                }
                DragKind dk = self->HitTestSelectionHandles(scrPt);
                if (dk != DragKind::None) {
                    self->m_dragKind = dk;
                    self->m_dragStart = scrPt;
                    self->m_dragOrigRect = self->m_selRect;
                    SetCapture(hwnd);
                    return 0;
                }
            }

            if (self->m_settings.shape == CaptureShape::Window) {
                if (const auto* w = self->FindWindowAt(scrPt)) {
                    self->HandleCaptureSelection(w->bounds, w->hwnd,
                                                 MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST));
                }
                return 0;
            }
            if (self->m_settings.shape == CaptureShape::Fullscreen) {
                if (const auto* m = self->FindMonitorAt(scrPt)) {
                    self->HandleCaptureSelection(m->bounds, nullptr, m->hmon);
                }
                return 0;
            }

            // Start new region drag
            self->m_phase = Phase::Selecting;
            self->m_dragKind = DragKind::NewRect;
            self->m_dragStart = scrPt;
            self->m_selRect = {scrPt.x, scrPt.y, scrPt.x, scrPt.y};
            SetCapture(hwnd);
            self->RenderOverlay();
            return 0;
        }
        case WM_MOUSEMOVE: {
            const float cx = static_cast<float>(GET_X_LPARAM(lp));
            const float cy = static_cast<float>(GET_Y_LPARAM(lp));
            POINT scrPt{static_cast<int>(cx) + self->m_snapshot.originX,
                        static_cast<int>(cy) + self->m_snapshot.originY};

            if (self->m_dragKind != DragKind::None) {
                const int dx = scrPt.x - self->m_dragStart.x;
                const int dy = scrPt.y - self->m_dragStart.y;
                RECT r = self->m_dragOrigRect;
                const int minX = self->m_snapshot.originX;
                const int minY = self->m_snapshot.originY;
                const int maxX = self->m_snapshot.originX + self->m_snapshot.width;
                const int maxY = self->m_snapshot.originY + self->m_snapshot.height;
                switch (self->m_dragKind) {
                    case DragKind::NewRect:
                        r = NormalizeRect(self->m_dragStart.x, self->m_dragStart.y, scrPt.x, scrPt.y);
                        break;
                    case DragKind::MoveRect: {
                        const int w = r.right - r.left;
                        const int h = r.bottom - r.top;
                        r.left = std::clamp(static_cast<int>(r.left) + dx, minX, maxX - w);
                        r.top = std::clamp(static_cast<int>(r.top) + dy, minY, maxY - h);
                        r.right = r.left + w;
                        r.bottom = r.top + h;
                        break;
                    }
                    case DragKind::ResizeNW: r = NormalizeRect(r.left + dx, r.top + dy, r.right, r.bottom); break;
                    case DragKind::ResizeNE: r = NormalizeRect(r.left, r.top + dy, r.right + dx, r.bottom); break;
                    case DragKind::ResizeSW: r = NormalizeRect(r.left + dx, r.top, r.right, r.bottom + dy); break;
                    case DragKind::ResizeSE: r = NormalizeRect(r.left, r.top, r.right + dx, r.bottom + dy); break;
                    case DragKind::ResizeN:  r = NormalizeRect(r.left, r.top + dy, r.right, r.bottom); break;
                    case DragKind::ResizeS:  r = NormalizeRect(r.left, r.top, r.right, r.bottom + dy); break;
                    case DragKind::ResizeW:  r = NormalizeRect(r.left + dx, r.top, r.right, r.bottom); break;
                    case DragKind::ResizeE:  r = NormalizeRect(r.left, r.top, r.right + dx, r.bottom); break;
                    default: break;
                }
                self->m_selRect = r;
                self->RenderOverlay();
                return 0;
            }

            if (self->m_phase == Phase::ConfirmVideo) {
                const int hot = self->HitTestOverlayConfirmBar(cx, cy);
                if (hot != self->m_overlayHoverBtn) {
                    self->m_overlayHoverBtn = hot;
                    self->RenderOverlay();
                }
                return 0;
            }

            bool dirty = false;
            if (self->m_settings.shape == CaptureShape::Window) {
                if (const auto* w = self->FindWindowAt(scrPt)) {
                    if (!self->m_hasHover || self->m_hoverWindow != w->hwnd) {
                        self->m_hasHover = true;
                        self->m_hoverWindow = w->hwnd;
                        self->m_hoverRect = w->bounds;
                        self->m_hoverTitle = w->title;
                        dirty = true;
                    }
                } else if (self->m_hasHover) {
                    self->m_hasHover = false;
                    self->m_hoverWindow = nullptr;
                    dirty = true;
                }
            } else if (self->m_settings.shape == CaptureShape::Fullscreen) {
                if (const auto* m = self->FindMonitorAt(scrPt)) {
                    if (!self->m_hasHover || self->m_hoverMonitor != m->hmon) {
                        self->m_hasHover = true;
                        self->m_hoverMonitor = m->hmon;
                        self->m_hoverRect = m->bounds;
                        self->m_hoverTitle.clear();
                        dirty = true;
                    }
                }
            }
            if (dirty) self->RenderOverlay();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (self->m_dragKind == DragKind::None) return 0;
            ReleaseCapture();
            const DragKind finished = self->m_dragKind;
            self->m_dragKind = DragKind::None;

            const int w = self->m_selRect.right - self->m_selRect.left;
            const int h = self->m_selRect.bottom - self->m_selRect.top;
            if (w < 8 || h < 8) {
                if (finished == DragKind::NewRect) {
                    self->m_selRect = {};
                    self->m_phase = Phase::Selecting;
                    self->RenderOverlay();
                }
                return 0;
            }

            if (finished == DragKind::NewRect) {
                POINT mid{(self->m_selRect.left + self->m_selRect.right) / 2,
                          (self->m_selRect.top + self->m_selRect.bottom) / 2};
                self->HandleCaptureSelection(self->m_selRect, nullptr,
                                             MonitorFromPoint(mid, MONITOR_DEFAULTTONEAREST));
            } else {
                self->RenderOverlay();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (self->m_phase == Phase::ConfirmVideo) {
                self->m_phase = Phase::Selecting;
                self->m_selRect = {};
                self->RenderOverlay();
            } else {
                self->CloseSelectionWindows();
                self->QuitCleanly(0);
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK SnipController::ToolbarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SnipController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<SnipController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SnipController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == self->m_themeMsg || msg == self->m_langMsg) {
        self->ReloadTheme();
        return 0;
    }

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->RenderToolbar();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (self->m_toolbarDragging) {
                POINT cur{};
                GetCursorPos(&cur);
                self->m_toolbarPos = {cur.x - self->m_toolbarDragOff.x,
                                      cur.y - self->m_toolbarDragOff.y};
                self->m_toolbarCustomPos = true;
                SetWindowPos(hwnd, HWND_TOPMOST, self->m_toolbarPos.x, self->m_toolbarPos.y,
                             0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int hot = self->HitTestButtons(self->m_toolbarBtns, dx, dy);
            if (hot != self->m_toolbarHoverBtn) {
                self->m_toolbarHoverBtn = hot;
                self->RenderToolbar();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->m_toolbarHoverBtn != 0) {
                self->m_toolbarHoverBtn = 0;
                self->RenderToolbar();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int id = self->HitTestButtons(self->m_toolbarBtns, dx, dy);
            if (id == 0) {
                POINT cur{};
                GetCursorPos(&cur);
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                self->m_toolbarDragging = true;
                self->m_toolbarDragOff = {cur.x - wr.left, cur.y - wr.top};
                SetCapture(hwnd);
                return 0;
            }
            switch (id) {
                case kBtnModeShot:    self->SetMode(CaptureMode::Screenshot); break;
                case kBtnModeVideo:   self->SetMode(CaptureMode::Video); break;
                case kBtnShapeRegion: self->SetShape(CaptureShape::Region); break;
                case kBtnShapeWindow: self->SetShape(CaptureShape::Window); break;
                case kBtnShapeFull:   self->SetShape(CaptureShape::Fullscreen); break;
                case kBtnFps30:       self->SetFps(30); break;
                case kBtnFps50:       self->SetFps(50); break;
                case kBtnFps60:       self->SetFps(60); break;
                case kBtnFps120:      self->SetFps(120); break;
                case kBtnAudio:       self->ToggleAudio(); break;
                case kBtnMic:         self->ToggleMic(); break;
                case kBtnMicDevice:   self->ShowMicDeviceMenu(); break;
                case kBtnCursor:      self->ToggleCursor(); break;
                case kBtnClose:
                    self->CloseSelectionWindows();
                    self->QuitCleanly(0);
                    break;
                default: break;
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int id = self->HitTestButtons(self->m_toolbarBtns, dx, dy);
            if (id == kBtnMic || id == kBtnMicDevice) {
                self->ShowMicDeviceMenu();
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (self->m_toolbarDragging) {
                self->m_toolbarDragging = false;
                ReleaseCapture();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK SnipController::RecBarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SnipController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<SnipController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SnipController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == self->m_themeMsg || msg == self->m_langMsg) {
        self->ReloadTheme();
        return 0;
    }
    if (msg == self->m_activateMsg) {
        self->OnActivateMessage();
        return 0;
    }

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->RenderRecBar();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wp == kRecTimerId) {
                self->m_recPulseOn = !self->m_recPulseOn;
                self->RenderRecBar();
            }
            return 0;
        case WM_MOUSEMOVE: {
            if (self->m_recBarDragging) {
                POINT cur{};
                GetCursorPos(&cur);
                SetWindowPos(hwnd, HWND_TOPMOST,
                             cur.x - self->m_recBarDragOff.x,
                             cur.y - self->m_recBarDragOff.y,
                             0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int hot = self->HitTestButtons(self->m_recBarBtns, dx, dy);
            if (hot != self->m_recBarHoverBtn) {
                self->m_recBarHoverBtn = hot;
                self->RenderRecBar();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->m_recBarHoverBtn != 0) {
                self->m_recBarHoverBtn = 0;
                self->RenderRecBar();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int id = self->HitTestButtons(self->m_recBarBtns, dx, dy);
            if (id == 0) {
                POINT cur{};
                GetCursorPos(&cur);
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                self->m_recBarDragging = true;
                self->m_recBarDragOff = {cur.x - wr.left, cur.y - wr.top};
                SetCapture(hwnd);
                return 0;
            }
            if (id == kRecPause) self->TogglePauseRecording();
            else if (id == kRecStop) self->StopVideoRecording(false);
            else if (id == kRecDiscard) self->StopVideoRecording(true);
            return 0;
        }
        case WM_LBUTTONUP:
            if (self->m_recBarDragging) {
                self->m_recBarDragging = false;
                ReleaseCapture();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK SnipController::ToastWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SnipController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<SnipController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SnipController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == self->m_themeMsg || msg == self->m_langMsg) {
        self->ReloadTheme();
        return 0;
    }

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->RenderToast();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wp == kToastTimerId) {
                if (self->m_toastCopiedTicks > 0) {
                    self->m_toastCopiedTicks--;
                    if (self->m_toastCopiedTicks == 0) {
                        self->m_toastCopiedFlash.clear();
                        self->RenderToast();
                    }
                }
                if (!self->m_toastHovered) {
                    self->m_toastTicksLeft--;
                    if (self->m_toastTicksLeft <= 0) {
                        self->CloseToastWindow();
                        self->QuitCleanly(0);
                    }
                }
            }
            return 0;
        case WM_MOUSEMOVE: {
            self->m_toastHovered = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int hot = self->HitTestButtons(self->m_toastBtns, dx, dy);
            if (hot != self->m_toastHoverBtn) {
                self->m_toastHoverBtn = hot;
                self->RenderToast();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_toastHovered = false;
            if (self->m_toastHoverBtn != 0) {
                self->m_toastHoverBtn = 0;
                self->RenderToast();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const float dx = ToDip(GET_X_LPARAM(lp), self->m_uiDpiScale);
            const float dy = ToDip(GET_Y_LPARAM(lp), self->m_uiDpiScale);
            const int id = self->HitTestButtons(self->m_toastBtns, dx, dy);
            if (id == kToastOpen) {
                LaunchDefaultViewer(self->m_toastFilePath);
                self->CloseToastWindow();
                self->QuitCleanly(0);
            } else if (id == kToastTrim) {
                const std::wstring vpath = self->m_toastFilePath;
                self->CloseToastWindow();
                ShowVideoTrimmerModal(self->m_hInst, vpath);
                self->QuitCleanly(0);
            } else if (id == kToastFinder) {
                OpenInMacFinder(self->m_toastFilePath);
                self->CloseToastWindow();
                self->QuitCleanly(0);
            } else if (id == kToastCopy) {
                if (!self->m_toastIsVideo && !self->m_toastPreview.bgra.empty()) {
                    CopyBitmapToClipboard(hwnd, self->m_toastPreview);
                } else {
                    CopyFilePathToClipboard(hwnd, self->m_toastFilePath);
                }
                self->m_toastCopiedFlash = maci18n::T(L"Copied!", L"Copi\u00e9 !", L"\u5df2\u590d\u5236");
                self->m_toastCopiedTicks = 4;
                self->RenderToast();
            } else if (id == kToastSaveAs) {
                self->m_toastHovered = true;
                self->DoToastSaveAs();
                self->m_toastHovered = false;
            } else if (id == kToastDelete) {
                const std::wstring pathToDelete = self->m_toastFilePath;
                self->CloseToastWindow();
                if (!pathToDelete.empty()) {
                    DeleteFileW(pathToDelete.c_str());
                }
                self->QuitCleanly(0);
            } else if (id == kToastClose) {
                self->CloseToastWindow();
                self->QuitCleanly(0);
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

}  // namespace macsnip
