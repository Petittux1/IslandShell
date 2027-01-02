#include "alt_tab.h"
#include "mac_gradient_theme.h"
#include "windhawk_shim.h"
#include "window_animator.h"

#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>

using Microsoft::WRL::ComPtr;

namespace {

struct AltTabGfx {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteTextFormat> titleFmt;
    ComPtr<IDWriteInlineObject> ellipsis;

    bool Ensure() {
        if (!d2d) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        }
        if (!dwrite) {
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
        }
        if (!wic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(&wic));
        }
        if (!d2d || !dwrite || !wic) return false;

        if (!titleFmt) {
            dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.5f, L"", &titleFmt);
            if (titleFmt) {
                titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                if (!ellipsis) {
                    dwrite->CreateEllipsisTrimmingSign(titleFmt.Get(), &ellipsis);
                }
                if (ellipsis) {
                    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    titleFmt->SetTrimming(&tr, ellipsis.Get());
                }
            }
        }
        return titleFmt != nullptr;
    }
};

AltTabGfx& GetAltTabGfx() {
    static AltTabGfx gfx;
    return gfx;
}

ComPtr<ID2D1Bitmap> CreateD2DBitmapFromHicon(ID2D1RenderTarget* rt, IWICImagingFactory* wic, HICON hIcon) {
    if (!rt || !wic || !hIcon) return nullptr;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHICON(hIcon, &wicBmp)) || !wicBmp) return nullptr;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
    if (FAILED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }
    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) {
        return nullptr;
    }
    return bmp;
}

constexpr UINT_PTR kAltTabClipTimerId = 1;
constexpr UINT WM_APP_ALTTAB_SLIDE_TICK = WM_APP + 55;

UINT QueryMonitorDpi(HMONITOR mon, HWND fallbackHwnd) {
    if (mon) {
        UINT dx = 0, dy = 0;
        if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return dx;
        }
    }
    if (fallbackHwnd) {
        UINT wdpi = GetDpiForWindow(fallbackHwnd);
        if (wdpi > 0) return wdpi;
    }
    return 96;
}

bool SameRect(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

HMONITOR PickTargetMonitor(HWND selfHwnd) {
    if (HWND fg = GetForegroundWindow(); fg && fg != selfHwnd && IsWindowVisible(fg) && !IsIconic(fg)) {
        RECT fgRc{};
        if (GetWindowRect(fg, &fgRc) && (fgRc.right - fgRc.left) > 0 && (fgRc.bottom - fgRc.top) > 0) {
            if (HMONITOR m = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)) return m;
        }
    }
    POINT pt{};
    GetCursorPos(&pt);
    return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
}

std::wstring GetExePathByPid(DWORD pid) {
    if (!pid) return {};
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    WCHAR buf[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(buf);
    std::wstring res;
    if (QueryFullProcessImageNameW(h, 0, buf, &len)) {
        res.assign(buf, len);
    }
    CloseHandle(h);
    return res;
}

bool IsAltTabCandidate(HWND hwnd, HWND selfHwnd) {
    if (!hwnd || hwnd == selfHwnd || !IsWindowVisible(hwnd)) return false;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return false;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_NOACTIVATE) {
        if (!(ex & WS_EX_APPWINDOW)) return false;
    }
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    if (GetWindow(hwnd, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    WCHAR cls[96]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (_wcsicmp(cls, L"Progman") == 0 ||
        _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return false;
    }

    if (GetWindowTextLengthW(hwnd) <= 0) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0) {
        return false;
    }
    return true;
}

HICON CopyWindowIcon(HWND hwnd, int pxSize) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring exe = GetExePathByPid(pid);
    if (!exe.empty()) {
        // Ignore generic host wrappers so each UWP/host app keeps its window icon
        const WCHAR* slash = wcsrchr(exe.c_str(), L'\\');
        const WCHAR* fname = slash ? slash + 1 : exe.c_str();
        if (_wcsicmp(fname, L"ApplicationFrameHost.exe") != 0 &&
            _wcsicmp(fname, L"rundll32.exe") != 0) {
            // Kept across openings: extracting reads every exe from disk (UI thread only).
            static std::unordered_map<std::wstring, HICON> s_icons;
            const std::wstring key = exe + L"|" + std::to_wstring(pxSize);
            if (auto it = s_icons.find(key); it != s_icons.end()) return CopyIcon(it->second);
            HICON hIcon = nullptr;
            UINT id = 0;
            if (PrivateExtractIconsW(exe.c_str(), 0, pxSize, pxSize, &hIcon, &id, 1, LR_LOADFROMFILE) > 0 && hIcon) {
                if (s_icons.size() >= 64) {
                    for (auto& [k, icon] : s_icons) DestroyIcon(icon);
                    s_icons.clear();
                }
                s_icons.emplace(key, hIcon);
                return CopyIcon(hIcon);
            }
        }
    }
    // A hung window must not block the switcher.
    auto askIcon = [hwnd](WPARAM kind) {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(hwnd, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res);
        return reinterpret_cast<HICON>(res);
    };
    HICON h = askIcon(ICON_BIG);
    if (!h) h = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!h) h = askIcon(ICON_SMALL2);
    if (!h) h = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    if (h) return CopyIcon(h);
    return CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
}

}  // namespace

AltTabSwitcher::~AltTabSwitcher() {
    Shutdown();
}

int AltTabSwitcher::Sc(int dip) const {
    return std::max(1, static_cast<int>(std::lround(dip * m_dpiScale)));
}

bool AltTabSwitcher::Init(std::atomic<bool>* switchingFlag) {
    m_switchingFlag = switchingFlag;
    m_surface.preferSoftware = true;
    macui::EnableMacDarkModeForApp();
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MacIslandDock_AltTab";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MacIslandDock_AltTab", L"", WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
        0, 0, 100, 100, nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;

    macui::ApplyMacLiquidGlassBackdrop(m_hwnd, MARGINS{-1, -1, -1, -1}, !UsesGlassHost(), false, UsesGlassHost());
    COLORREF rim = RGB(78, 84, 98);
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return true;
}

hyperglass::HyperGlassParams AltTabSwitcher::BuildGlassParams(bool includeLens) const {
    const auto& th = m_cachedHgTheme;
    hyperglass::HyperGlassParams hp{};
    hp.frost = th.hgFrost;
    hp.refraction = th.hgRefraction;
    hp.tint = th.hgTint;
    hp.saturation = th.hgSaturation;
    if (m_backdropMode == 2) {
        hyperglass::ApplyUltraGlassTuning(hp, th);
    }
    hp.freezeUnfocused = false;
    hp.cornerRadiusPx = 8.0f * m_dpiScale;
    hp.hasLens = includeLens;
    hp.lensRectPx = m_selGlassRect;
    hp.lensRadiusPx = 10.0f * m_dpiScale;
    return hp;
}

void AltTabSwitcher::Shutdown() {
    Commit(true);
    m_slidePacer.Shutdown();
    m_hyperGlass.Detach();
    m_surface.Release();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void AltTabSwitcher::ClearEntries() {
    UnregisterThumbs();
    for (auto& e : m_entries) {
        if (e.icon) {
            DestroyIcon(e.icon);
            e.icon = nullptr;
        }
    }
    m_entries.clear();
}

void AltTabSwitcher::UnregisterThumbs() {
    for (auto& e : m_entries) {
        if (e.thumb) {
            DwmUnregisterThumbnail(e.thumb);
            e.thumb = nullptr;
        }
    }
}

void AltTabSwitcher::CollectWindows() {
    ClearEntries();
    struct Ctx {
        HWND self;
        std::vector<Entry>* out;
    } ctx{m_hwnd, &m_entries};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsAltTabCandidate(hwnd, c->self)) return TRUE;
        WCHAR buf[256]{};
        GetWindowTextW(hwnd, buf, ARRAYSIZE(buf));
        Entry e;
        e.hwnd = hwnd;
        e.title = buf;
        e.iconic = IsIconic(hwnd) != 0;
        c->out->push_back(std::move(e));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Order matches Z-order (active first); put minimized windows after active/open ones
    std::stable_sort(m_entries.begin(), m_entries.end(),
                     [](const Entry& a, const Entry& b) { return !a.iconic && b.iconic; });
}

RECT AltTabSwitcher::CloseButtonRect(const RECT& cardRc) const {
    int s = Sc(20);
    int m = Sc(6);
    return RECT{cardRc.right - s - m, cardRc.top + m, cardRc.right - m, cardRc.top + m + s};
}

void AltTabSwitcher::LayoutAndRegister() {
    if (!m_hwnd || m_entries.empty() || m_inLayout) return;
    struct LayoutGuard {
        bool& flag;
        explicit LayoutGuard(bool& f) : flag(f) { flag = true; }
        ~LayoutGuard() { flag = false; }
    } guard(m_inLayout);

    HMONITOR mon = PickTargetMonitor(m_hwnd);
    if (!mon) return;

    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;

    // Query the TARGET monitor's live DPI directly instead of GetDpiForWindow(m_hwnd),
    // which returns the PREVIOUS monitor's stale DPI while the popup is still hidden or moving.
    UINT dpi = QueryMonitorDpi(mon, m_hwnd);
    float nextScale = std::clamp(static_cast<float>(dpi) / 96.0f, 1.0f, 3.0f);
    bool scaleChanged = (std::fabs(nextScale - m_dpiScale) > 0.01f);
    m_dpiScale = nextScale;
    m_layoutMon = mon;
    m_layoutMonRect = mi.rcMonitor;
    m_layoutDpi = dpi;

    int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    int pad = Sc(16);
    int gap = Sc(12);
    int maxAw = static_cast<int>(monW * 0.88) - pad * 2;
    int maxAh = static_cast<int>(monH * 0.78) - pad * 2;
    int baseCw = Sc(240);
    int baseCh = Sc(170);

    size_t n = m_entries.size();
    float s = 1.0f;
    int cw = baseCw, ch = baseCh;
    size_t rows = 1, cols = n;
    for (;;) {
        cw = std::max(1, static_cast<int>(baseCw * s));
        ch = std::max(1, static_cast<int>(baseCh * s));
        size_t fit = static_cast<size_t>(std::max(1, (maxAw + gap) / (cw + gap)));
        rows = (n + fit - 1) / fit;
        int needH = static_cast<int>(rows) * (ch + gap) - gap;
        if (needH <= maxAh || s < 0.35f) {
            cols = (n + rows - 1) / rows;
            break;
        }
        s *= 0.9f;
    }

    int prevW = m_winW;
    int prevH = m_winH;
    int gridW = static_cast<int>(cols) * (cw + gap) - gap;
    int gridH = static_cast<int>(rows) * (ch + gap) - gap;
    m_winW = gridW + pad * 2;
    m_winH = gridH + pad * 2;

    if (scaleChanged || prevW != m_winW || prevH != m_winH) {
        m_surface.Release();
    }

    int winX = mi.rcMonitor.left + (monW - m_winW) / 2;
    int winY = mi.rcMonitor.top + (monH - m_winH) / 2;

    for (size_t i = 0; i < n; i++) {
        size_t r = i / cols;
        size_t c = i % cols;
        size_t rowCount = std::min(cols, n - r * cols);
        int rowW = static_cast<int>(rowCount) * (cw + gap) - gap;
        int x0 = pad + (gridW - rowW) / 2;
        int x = x0 + static_cast<int>(c) * (cw + gap);
        int y = pad + static_cast<int>(r) * (ch + gap);
        m_entries[i].cardRc = RECT{x, y, x + cw, y + ch};
        if (scaleChanged && m_entries[i].icon) {
            DestroyIcon(m_entries[i].icon);
            m_entries[i].icon = nullptr;
            m_entries[i].iconBmp.Reset();
        }
        if (!m_entries[i].icon) {
            m_entries[i].icon = CopyWindowIcon(m_entries[i].hwnd, Sc(40));
        }
    }

    if (!m_hasSelGlassRect && m_sel < n) {  // opening: the pill starts on the selected card
        const RECT& r = m_entries[m_sel].cardRc;
        m_selGlassRect = D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                                     static_cast<float>(r.right), static_cast<float>(r.bottom));
        m_hasSelGlassRect = true;
    }

    // Temporarily clear WS_EX_NOACTIVATE so fullscreen games release ClipCursor on SetForegroundWindow
    LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);
    macui::ApplyMacLiquidGlassBackdrop(m_hwnd, MARGINS{-1, -1, -1, -1}, !UsesGlassHost(), false, UsesGlassHost());
    COLORREF rim = RGB(78, 84, 98);
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    // Opening: stay cloaked until thumbnails and cards are drawn, or an empty/stale frame flashes.
    const bool opening = !IsWindowVisible(m_hwnd);
    if (opening) {
        BOOL cloak = TRUE;
        DwmSetWindowAttribute(m_hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    }
    SetWindowPos(m_hwnd, HWND_TOPMOST, winX, winY, m_winW, m_winH,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    UnregisterThumbs();
    int titleH = Sc(30);
    int innerPad = Sc(8);
    for (auto& e : m_entries) {
        if (e.iconic) continue;
        HTHUMBNAIL th = nullptr;
        if (FAILED(DwmRegisterThumbnail(m_hwnd, e.hwnd, &th)) || !th) continue;
        SIZE src{};
        DwmQueryThumbnailSourceSize(th, &src);
        RECT area{e.cardRc.left + innerPad, e.cardRc.top + titleH,
                  e.cardRc.right - innerPad, e.cardRc.bottom - innerPad};
        int aw = std::max(1, static_cast<int>(area.right - area.left));
        int ah = std::max(1, static_cast<int>(area.bottom - area.top));
        double k = (src.cx > 0 && src.cy > 0)
                       ? std::min({static_cast<double>(aw) / src.cx, static_cast<double>(ah) / src.cy, 1.0})
                       : 1.0;
        int dw = std::max(1, static_cast<int>(std::lround(src.cx * k)));
        int dh = std::max(1, static_cast<int>(std::lround(src.cy * k)));
        int dx = area.left + (aw - dw) / 2;
        int dy = area.top + (ah - dh) / 2;

        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
        props.rcDestination = RECT{dx, dy, dx + dw, dy + dh};
        props.fVisible = TRUE;
        props.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(th, &props);
        e.thumb = th;
    }

    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (opening) {
        UpdateWindow(m_hwnd);
        BOOL cloak = FALSE;
        DwmSetWindowAttribute(m_hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
        macui::RefreshSystemBackdropAfterUncloak(m_hwnd);  // Acrylic only; no-op for HyperGlass
        return;  // Step() takes the focus once the glass is up too
    }
    ForceActivateWindow(m_hwnd);
    ClipCursor(nullptr);
}

void AltTabSwitcher::InvalidateCard(size_t idx) {
    if (idx >= m_entries.size()) return;
    RECT rc = m_entries[idx].cardRc;
    InflateRect(&rc, Sc(3), Sc(3));  // borders are drawn centered on the edge
    InvalidateRect(m_hwnd, &rc, FALSE);
}

void AltTabSwitcher::InvalidateSelGlass() {
    RECT rc{static_cast<LONG>(std::floor(m_selGlassRect.left)), static_cast<LONG>(std::floor(m_selGlassRect.top)),
            static_cast<LONG>(std::ceil(m_selGlassRect.right)), static_cast<LONG>(std::ceil(m_selGlassRect.bottom))};
    InflateRect(&rc, Sc(3), Sc(3));
    InvalidateRect(m_hwnd, &rc, FALSE);
}

void AltTabSwitcher::StartSlide() {
    if (!m_useSlidingGlass) return;
    if (!m_slidingActive) {
        QueryPerformanceFrequency(&m_qpcFreq);
        QueryPerformanceCounter(&m_lastSlideQpc);
        m_slidingActive = true;
    }
    m_slidePacer.Start(m_hwnd, WM_APP_ALTTAB_SLIDE_TICK);
}

void AltTabSwitcher::SelectCard(size_t idx) {
    InvalidateCard(m_sel);
    m_sel = idx;
    InvalidateCard(m_sel);
    StartSlide();
}

void AltTabSwitcher::Step(bool backwards) {
    if (!m_hwnd) return;
    if (!m_open) {
        m_backdropMode = std::clamp(WhShim_GetSettingInt(L"alttab.backdropMode", 0), 0, 2);
        if (UsesGlassHost()) {
            m_cachedHgTheme = macui::LoadGradientTheme();
            if (m_hyperGlass.Attach(m_hwnd, false)) {
                m_hyperGlass.SetParams(BuildGlassParams(false));
                m_hyperGlass.Prewarm();  // capture takes ~60 ms to start
            }
        } else {
            m_hyperGlass.Detach();
        }
        CollectWindows();
        if (m_entries.empty()) {
            m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
            if (m_switchingFlag) m_switchingFlag->store(false, std::memory_order_release);
            return;
        }
        m_open = true;
        m_hoverArmed = false;
        GetCursorPos(&m_openCursor);
        m_sel = m_entries.size() > 1 ? (backwards ? m_entries.size() - 1 : 1) : 0;
        m_useSlidingGlass = (WhShim_GetSettingInt(L"alttab.slidingGlass", 1) != 0);
        m_hasSelGlassRect = false;
        if (m_switchingFlag) m_switchingFlag->store(true, std::memory_order_release);
        LayoutAndRegister();
        if (UsesGlassHost() && m_hyperGlass.IsAttached()) {
            m_hyperGlass.SetParams(BuildGlassParams(m_useSlidingGlass && m_hasSelGlassRect));
            // Behind = 10 captures/s, enough under a blur; 30/s takes frames from the sliding lens.
            m_hyperGlass.SetCare(hyperglass::GlassCare::Behind);
            m_hyperGlass.RevealNow();
        }
        ForceActivateWindow(m_hwnd);
        ClipCursor(nullptr);
        SetTimer(m_hwnd, kAltTabClipTimerId, 25, nullptr);
    } else if (!m_entries.empty()) {
        size_t n = m_entries.size();
        SelectCard(backwards ? (m_sel == 0 ? n - 1 : m_sel - 1) : ((m_sel + 1) % n));
    }
}

void AltTabSwitcher::Commit(bool cancel) {
    if (!m_open) {
        if (m_switchingFlag) m_switchingFlag->store(false, std::memory_order_release);
        return;
    }
    HWND target = (!cancel && m_sel < m_entries.size()) ? m_entries[m_sel].hwnd : nullptr;
    m_open = false;
    if (m_switchingFlag) m_switchingFlag->store(false, std::memory_order_release);

    if (m_hwnd) {
        KillTimer(m_hwnd, kAltTabClipTimerId);
    }
    // Stop HyperGlass WGC desktop capture before handing focus to a fullscreen game.
    m_slidingActive = false;
    m_slidePacer.Stop();
    m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);

    // Activate target BEFORE hiding m_hwnd so we hand off our Win32 foreground lock cleanly.
    if (target && IsWindow(target)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
        if (IsIconic(target)) {
            GlobalWindowAnimator().NotifyDockRestore(target);
        } else {
            GlobalWindowAnimator().NotifySwitch(target);
        }
    }

    if (m_hwnd) {
        ShowWindow(m_hwnd, SW_HIDE);
        LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
    }
    m_surface.Release();
    ClearEntries();
}

void AltTabSwitcher::CloseCardAt(size_t idx) {
    if (idx >= m_entries.size()) return;
    HWND target = m_entries[idx].hwnd;
    if (target && IsWindow(target)) {
        GlobalWindowAnimator().NotifyClose(target);
        PostMessageW(target, WM_CLOSE, 0, 0);
    }
    if (m_entries[idx].thumb) DwmUnregisterThumbnail(m_entries[idx].thumb);
    if (m_entries[idx].icon) DestroyIcon(m_entries[idx].icon);
    m_entries.erase(m_entries.begin() + static_cast<ptrdiff_t>(idx));
    if (m_entries.empty()) {
        Commit(true);
        return;
    }
    if (m_sel >= m_entries.size()) m_sel = m_entries.size() - 1;
    LayoutAndRegister();
    StartSlide();
}

void AltTabSwitcher::CloseSelected() {
    if (m_open && m_sel < m_entries.size()) {
        CloseCardAt(m_sel);
    }
}

int AltTabSwitcher::HitTestCard(int x, int y) const {
    POINT pt{x, y};
    for (size_t i = 0; i < m_entries.size(); i++) {
        if (PtInRect(&m_entries[i].cardRc, pt)) return static_cast<int>(i);
    }
    return -1;
}

// Redraws only `dirty`; the surface keeps the rest from earlier frames.
void AltTabSwitcher::Paint(HDC hdc, const RECT& dirty) {
    if (m_winW <= 0 || m_winH <= 0 || IsRectEmpty(&dirty)) return;
    auto& gfx = GetAltTabGfx();
    if (!gfx.Ensure()) return;

    ID2D1DCRenderTarget* rt = m_surface.Begin(gfx.d2d.Get(), m_winW, m_winH, m_dpiScale, false);
    if (!rt) return;
    rt->PushAxisAlignedClip(D2D1::RectF(macui::PxToDip(dirty.left, m_dpiScale), macui::PxToDip(dirty.top, m_dpiScale),
                                        macui::PxToDip(dirty.right, m_dpiScale), macui::PxToDip(dirty.bottom, m_dpiScale)),
                            D2D1_ANTIALIAS_MODE_ALIASED);
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    const float dipW = macui::PxToDip(m_winW, m_dpiScale);
    const float dipH = macui::PxToDip(m_winH, m_dpiScale);
    const float titleH = 30.0f;
    const float smallIcon = 16.0f;
    const float bigIcon = 44.0f;

    ComPtr<ID2D1SolidColorBrush> brush;
    const float scrimAlpha = (m_backdropMode == 2)
        ? 0.26f * m_cachedHgTheme.UltraScrimScale()
        : (m_backdropMode == 1 ? 0.06f : 0.52f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(macui::D2DColor(0x0B0D13, scrimAlpha), &brush)) && brush) {
        // Dark smoky Liquid Glass tint over Win11 Acrylic blur
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, dipW, dipH), brush.Get());

        // Soft top Liquid Glass specular sheen
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, macui::D2DColor(0xFFFFFF, 0.05f)},
            {1.0f, macui::D2DColor(0xFFFFFF, 0.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> stopCol;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &stopCol)) && stopCol) {
            ComPtr<ID2D1LinearGradientBrush> sheen;
            if (SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f),
                                                        D2D1::Point2F(0.0f, 44.0f)),
                    stopCol.Get(), &sheen)) && sheen) {
                rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, dipW, std::min(dipH, 44.0f)), sheen.Get());
            }
        }

        // Subtle 1 DIP top inner specular hairline
        brush->SetColor(macui::D2DColor(0xFFFFFF, 0.13f));
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, dipW, 1.0f), brush.Get());

        // Spring-animated sliding glass selection pill behind cards
        if (m_useSlidingGlass && m_hasSelGlassRect) {
            // Subpixel position: whole pixels make the end of the slide step visibly.
            D2D1_RECT_F sDip{m_selGlassRect.left / m_dpiScale, m_selGlassRect.top / m_dpiScale,
                             m_selGlassRect.right / m_dpiScale, m_selGlassRect.bottom / m_dpiScale};
            D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(sDip, 10.5f, 10.5f);
            brush->SetColor(macui::D2DColor(0x3D8BFF, 0.24f));
            rt->FillRoundedRectangle(srr, brush.Get());
            brush->SetColor(macui::D2DColor(0x7AC0FF, 0.85f));
            rt->DrawRoundedRectangle(srr, brush.Get(), 2.0f);
        }

        for (size_t i = 0; i < m_entries.size(); i++) {
            auto& e = m_entries[i];
            RECT reach = e.cardRc, hit{};
            InflateRect(&reach, Sc(3), Sc(3));
            if (!IntersectRect(&hit, &reach, &dirty)) continue;
            const bool isSel = (i == m_sel);
            D2D1_RECT_F card{
                macui::PxToDip(e.cardRc.left, m_dpiScale),
                macui::PxToDip(e.cardRc.top, m_dpiScale),
                macui::PxToDip(e.cardRc.right, m_dpiScale),
                macui::PxToDip(e.cardRc.bottom, m_dpiScale),
            };
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(card, 10.0f, 10.0f);

            brush->SetColor(isSel ? macui::D2DColor(0x1A2538, 0.72f)
                                  : macui::D2DColor(0x161922, 0.56f));
            rt->FillRoundedRectangle(rr, brush.Get());

            brush->SetColor(isSel ? macui::D2DColor(0x4CA6FF, 0.92f)
                                  : macui::D2DColor(0xFFFFFF, 0.10f));
            rt->DrawRoundedRectangle(rr, brush.Get(), isSel ? 2.0f : 1.0f);

            if (e.icon && (!e.iconBmp || e.iconBmpGen != m_surface.RenderTargetGen())) {
                e.iconBmp = CreateD2DBitmapFromHicon(rt, gfx.wic.Get(), e.icon);
                e.iconBmpGen = m_surface.RenderTargetGen();
            }
            const auto& iconBmp = e.iconBmp;

            if (iconBmp) {
                float ix = card.left + 8.0f;
                float iy = card.top + (titleH - smallIcon) * 0.5f;
                rt->DrawBitmap(iconBmp.Get(), D2D1::RectF(ix, iy, ix + smallIcon, iy + smallIcon),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }

            RECT closePx = CloseButtonRect(e.cardRc);
            D2D1_RECT_F closeRc{
                macui::PxToDip(closePx.left, m_dpiScale),
                macui::PxToDip(closePx.top, m_dpiScale),
                macui::PxToDip(closePx.right, m_dpiScale),
                macui::PxToDip(closePx.bottom, m_dpiScale),
            };
            D2D1_RECT_F textRc{card.left + 30.0f, card.top + 2.0f,
                               std::max(card.left + 38.0f, closeRc.left - 4.0f), card.top + titleH};
            brush->SetColor(isSel ? macui::D2DColor(0xFFFFFF, 1.0f)
                                  : macui::D2DColor(0xD8DCE6, 0.95f));
            rt->DrawText(e.title.c_str(), static_cast<UINT32>(e.title.size()),
                         gfx.titleFmt.Get(), textRc, brush.Get(),
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);

            if (isSel) {
                D2D1_ROUNDED_RECT closePill = D2D1::RoundedRect(closeRc, 5.0f, 5.0f);
                brush->SetColor(macui::D2DColor(0xFFFFFF, 0.14f));
                rt->FillRoundedRectangle(closePill, brush.Get());

                float cx = (closeRc.left + closeRc.right) * 0.5f;
                float cy = (closeRc.top + closeRc.bottom) * 0.5f;
                float r = 3.8f;
                brush->SetColor(macui::D2DColor(0xDCE1EB, 0.95f));
                rt->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), brush.Get(), 1.4f);
                rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), brush.Get(), 1.4f);
            }

            if (e.iconic && iconBmp) {
                float cx = (card.left + card.right - bigIcon) * 0.5f;
                float cy = card.top + titleH + ((card.bottom - card.top - titleH) - bigIcon) * 0.5f;
                rt->DrawBitmap(iconBmp.Get(), D2D1::RectF(cx, cy, cx + bigIcon, cy + bigIcon),
                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
    }

    rt->PopAxisAlignedClip();
    m_surface.EndAndBlit(hdc);
}

LRESULT CALLBACK AltTabSwitcher::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<AltTabSwitcher*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<AltTabSwitcher*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self) return DefWindowProcW(hWnd, msg, wParam, lParam);

    if (msg == hyperglass::HyperGlassHost::ReadyMessage()) {
        if (self->m_open && self->UsesGlassHost() && self->m_hyperGlass.IsAttached()) {
            self->m_hyperGlass.UpdateBounds();
            InvalidateRect(hWnd, nullptr, FALSE);
        }
        return 0;
    }

    switch (msg) {
        case WM_NCCALCSIZE:
            return 0;
        case WM_NCACTIVATE:
            // -1: no classic white frame painted over the client area when the focus changes.
            return DefWindowProcW(hWnd, msg, wParam, -1);
        case WM_NCPAINT:
            return 0;
        case WM_NCHITTEST:
            return HTCLIENT;
        case WM_ERASEBKGND:
            return 1;
        case WM_APP_ALTTAB_SLIDE_TICK: {
            if (!self->m_open || !self->m_slidingActive || self->m_sel >= self->m_entries.size()) {
                self->m_slidingActive = false;
                self->m_slidePacer.Stop();
                self->m_slidePacer.AckTick();
                return 0;
            }
            if (self->m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&self->m_qpcFreq);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            float dt = (self->m_lastSlideQpc.QuadPart > 0)
                ? static_cast<float>(now.QuadPart - self->m_lastSlideQpc.QuadPart) / static_cast<float>(self->m_qpcFreq.QuadPart)
                : (1.0f / 60.0f);
            self->m_lastSlideQpc = now;
            dt = std::clamp(dt, 0.001f, 0.050f);
            const auto& tr = self->m_entries[self->m_sel].cardRc;
            float a = 1.0f - std::exp(-24.0f * dt);
            auto lerp = [a](float cur, float dst) { return cur + (dst - cur) * a; };
            self->InvalidateSelGlass();  // where it was
            self->m_selGlassRect.left = lerp(self->m_selGlassRect.left, static_cast<float>(tr.left));
            self->m_selGlassRect.top = lerp(self->m_selGlassRect.top, static_cast<float>(tr.top));
            self->m_selGlassRect.right = lerp(self->m_selGlassRect.right, static_cast<float>(tr.right));
            self->m_selGlassRect.bottom = lerp(self->m_selGlassRect.bottom, static_cast<float>(tr.bottom));
            float err = std::fabs(self->m_selGlassRect.left - tr.left) + std::fabs(self->m_selGlassRect.top - tr.top) +
                        std::fabs(self->m_selGlassRect.right - tr.right) + std::fabs(self->m_selGlassRect.bottom - tr.bottom);
            if (err < 0.75f) {
                self->m_selGlassRect = D2D1::RectF(
                    static_cast<float>(tr.left), static_cast<float>(tr.top),
                    static_cast<float>(tr.right), static_cast<float>(tr.bottom));
                self->m_slidingActive = false;
                self->m_slidePacer.Stop();
            }
            if (self->UsesGlassHost() && self->m_hyperGlass.IsAttached()) {
                self->m_hyperGlass.SetParams(self->BuildGlassParams(true));
            }
            self->InvalidateSelGlass();  // where it is now
            UpdateWindow(hWnd);
            self->m_slidePacer.AckTick();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hWnd, &ps);
            self->Paint(hdc, ps.rcPaint);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_DPICHANGED:
            if (self->m_open && !self->m_inLayout) {
                self->LayoutAndRegister();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            if (self->m_open && !self->m_inLayout) {
                self->LayoutAndRegister();
            }
            return 0;
        case WM_TIMER:
            if (wParam == kAltTabClipTimerId) {
                ClipCursor(nullptr);
                if (self->m_open && !self->m_inLayout && self->m_layoutMon) {
                    MONITORINFO curMi{sizeof(curMi)};
                    if (GetMonitorInfoW(self->m_layoutMon, &curMi)) {
                        UINT curDpi = QueryMonitorDpi(self->m_layoutMon, hWnd);
                        if (!SameRect(curMi.rcMonitor, self->m_layoutMonRect) || curDpi != self->m_layoutDpi) {
                            self->LayoutAndRegister();
                        }
                    }
                }
                return 0;
            }
            break;
        case WM_MOUSEMOVE: {
            if (!self->m_open) return 0;
            if (!self->m_hoverArmed) {
                POINT cur{};
                GetCursorPos(&cur);
                if (std::abs(cur.x - self->m_openCursor.x) <= 4 &&
                    std::abs(cur.y - self->m_openCursor.y) <= 4) {
                    return 0;
                }
                self->m_hoverArmed = true;
            }
            int idx = self->HitTestCard(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            if (idx >= 0 && static_cast<size_t>(idx) != self->m_sel) {
                self->SelectCard(static_cast<size_t>(idx));
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!self->m_open) return 0;
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            int idx = self->HitTestCard(x, y);
            if (idx < 0) return 0;
            POINT pt{x, y};
            RECT cr = self->CloseButtonRect(self->m_entries[idx].cardRc);
            if (PtInRect(&cr, pt)) {
                self->CloseCardAt(static_cast<size_t>(idx));
            } else {
                self->m_sel = static_cast<size_t>(idx);
                self->Commit(false);
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            if (!self->m_open) return 0;
            int idx = self->HitTestCard(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            if (idx >= 0) self->CloseCardAt(static_cast<size_t>(idx));
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (!self->m_open) return 0;
            short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            self->Step(delta > 0);
            return 0;
        }
        case WM_KILLFOCUS:
            if (self->m_open) {
                self->Commit(true);
            }
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
