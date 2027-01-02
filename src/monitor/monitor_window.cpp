#include "monitor_window.h"
#include "../mac_glass_menu.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

using Microsoft::WRL::ComPtr;

namespace monitor {
namespace {

constexpr PCWSTR kMonitorWndClass = L"MacActivityMonitor_Wnd";

PCWSTR SearchPlaceholder() {
    return maci18n::Pick(maci18n::GetUiLang(), L"Search process or PID\u2026",
                         L"Rechercher un processus ou PID\u2026", L"\u641c\u7d22\u8fdb\u7a0b\u6216 PID\u2026");
}
constexpr float kTitlebarH = 48.0f;
constexpr float kFilterBarH = 40.0f;
constexpr float kFooterH = 42.0f;
constexpr float kRailW = 228.0f;
constexpr float kFrameInset = 8.0f;
constexpr float kCardRadius = 12.0f;
constexpr UINT_PTR kAnimTimerId = 10;
constexpr UINT_PTR kScrollFlushTimerId = 11;

enum {
    kCmdEndTask = 41001,
    kCmdEndTree,
    kCmdEcoToggle,
    kCmdQuietToggle,
    kCmdPriorityMenu,
    kCmdAffinityMenu,
    kCmdOpenLoc,
    kCmdCopyPath,
    kCmdRestartAdmin,
    kCmdProperties,
};

bool PointInRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring FormatUptimeZh(uint64_t sec, maci18n::UiLang lang) {
    uint64_t days = sec / 86400;
    uint64_t hrs = (sec % 86400) / 3600;
    uint64_t mins = (sec % 3600) / 60;
    uint64_t rem = sec % 60;
    WCHAR buf[64]{};
    if (days > 0) {
        PCWSTR unit = maci18n::Pick(lang, L"d", L"j", L"\u5929");
        swprintf_s(buf, L"%llu%s %02llu:%02llu:%02llu",
                   static_cast<unsigned long long>(days),
                   unit,
                   static_cast<unsigned long long>(hrs),
                   static_cast<unsigned long long>(mins),
                   static_cast<unsigned long long>(rem));
    } else {
        swprintf_s(buf, L"%02llu:%02llu:%02llu",
                   static_cast<unsigned long long>(hrs),
                   static_cast<unsigned long long>(mins),
                   static_cast<unsigned long long>(rem));
    }
    return buf;
}

std::wstring FormatPct1(double pct) {
    WCHAR buf[32]{};
    swprintf_s(buf, L"%.1f%%", pct);
    return buf;
}

std::wstring FormatMemMb(uint64_t bytes) {
    WCHAR buf[32]{};
    swprintf_s(buf, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buf;
}

std::wstring FormatMbps(double bps) {
    double mbps = bps * 8.0 / 1000000.0;
    WCHAR buf[48]{};
    if (mbps < 1.0) {
        swprintf_s(buf, L"%.0f Kbps", bps * 8.0 / 1000.0);
    } else {
        swprintf_s(buf, L"%.2f Mbps", mbps);
    }
    return buf;
}

void CopyTextToClipboard(HWND owner, const std::wstring& txt) {
    if (txt.empty() || !OpenClipboard(owner)) return;
    EmptyClipboard();
    SIZE_T sz = (txt.size() + 1) * sizeof(WCHAR);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (hg) {
        void* p = GlobalLock(hg);
        memcpy(p, txt.c_str(), sz);
        GlobalUnlock(hg);
        if (!SetClipboardData(CF_UNICODETEXT, hg)) GlobalFree(hg);
    }
    CloseClipboard();
}

}  // namespace

MacMonitorWindow::~MacMonitorWindow() {
    m_runDialog.Shutdown();
    m_sampler.Stop();
    DiscardD2D();
    if (m_editFont) {
        DeleteObject(m_editFont);
        m_editFont = nullptr;
    }
    if (m_editBgBrush) {
        DeleteObject(m_editBgBrush);
        m_editBgBrush = nullptr;
    }
}

bool MacMonitorWindow::Create() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMonitorWndClass;
    wc.hIcon = ExtractIconW(hInst, L"shell32.dll", 12);
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);

    m_editBgBrush = CreateSolidBrush(macui::kSurfaceColorRef);

    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dpi = GetDpiForWindow(GetDesktopWindow());
    if (HMODULE shcore = GetModuleHandleW(L"shcore.dll")) {
        using GetDpiForMon_t = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto fn = reinterpret_cast<GetDpiForMon_t>(GetProcAddress(shcore, "GetDpiForMonitor"))) {
            UINT dx = 96, dy = 96;
            if (SUCCEEDED(fn(mon, 0, &dx, &dy)) && dx > 0) dpi = dx;
        }
    }
    float scale = dpi ? (dpi / 96.0f) : 1.0f;
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    int winW = std::min(workW - 40, macui::DipToPx(980.0f, scale));
    int winH = std::min(workH - 40, macui::DipToPx(660.0f, scale));
    int x = mi.rcWork.left + (workW - winW) / 2;
    int y = mi.rcWork.top + (workH - winH) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kMonitorWndClass,
        maci18n::T(L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668"),
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
        x, y, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;
    ChangeWindowMessageFilterEx(m_hwnd, macui::GetGradientThemeChangedMessage(), MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, maci18n::GetLangChangedMessage(), MSGFLT_ALLOW, nullptr);

    m_theme = macui::LoadGradientTheme();
    m_lastAcrylicEnabled = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
    m_lastBackdropMode = m_theme.backdropMode;
    m_dpiScale = macui::GetWindowDpiScale(m_hwnd);
    UpdateLiquidGlassMargins();
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    CreateChildControls();
    ApplyTheme(m_theme);
    RefreshStartupList();
    SwitchTab(MonitorTab::Processes);

    macui::ShowWindowWithOpenAnim(m_hwnd);

    m_sampler.Start(m_hwnd);
    return true;
}

void MacMonitorWindow::CreateChildControls() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    IImageList* smallList = nullptr;
    SHGetImageList(SHIL_SMALL, IID_PPV_ARGS(&smallList));

    // Process Direct2D virtualized table
    const maci18n::UiLang lang = maci18n::GetUiLang();
    {
        macui::D2DTableCallbacks cb;
        cb.getRowCount = [this]() -> int {
            return m_snap ? static_cast<int>(m_procIndices.size()) : 0;
        };
        cb.getRowIconIndex = [this](int row) -> int {
            if (!m_snap || row < 0 || row >= static_cast<int>(m_procIndices.size())) return -1;
            return m_snap->processes[m_procIndices[row]].iconIndex;
        };
        cb.getCell = [this](int row, int col, macui::D2DTableCell& out) {
            if (!m_snap || row < 0 || row >= static_cast<int>(m_procIndices.size())) return;
            const auto& pr = m_snap->processes[m_procIndices[row]];
            WCHAR buf[64]{};
            switch (col) {
                case 0:
                    out.text = pr.name;
                    out.color = RGB(240, 243, 250);
                    out.useCustomColor = true;
                    out.ecoBadge = pr.efficiencyMode;
                    break;
                case 1:
                    swprintf_s(buf, L"%u", pr.pid);
                    out.text = buf;
                    out.color = RGB(205, 212, 224);
                    out.useCustomColor = true;
                    break;
                case 2:
                    swprintf_s(buf, L"%.1f%%", pr.cpuPercent);
                    out.text = buf;
                    out.useCustomColor = true;
                    if (pr.cpuPercent >= 50.0) out.color = RGB(255, 92, 82);
                    else if (pr.cpuPercent >= 15.0) out.color = RGB(255, 184, 64);
                    else if (pr.cpuPercent < 0.05) out.color = RGB(192, 198, 212);
                    else out.color = RGB(240, 243, 250);
                    break;
                case 3:
                    swprintf_s(buf, L"%.1f MB", static_cast<double>(pr.workingSetPrivateBytes) / (1024.0 * 1024.0));
                    out.text = buf;
                    out.color = RGB(240, 243, 250);
                    out.useCustomColor = true;
                    break;
                case 4:
                    if (pr.gpuPercent > 0.05) {
                        swprintf_s(buf, L"%.1f%%", pr.gpuPercent);
                        out.text = buf;
                    } else {
                        out.text = L"0%";
                    }
                    out.useCustomColor = true;
                    if (pr.gpuPercent >= 30.0) out.color = RGB(198, 124, 252);
                    else if (pr.gpuPercent < 0.05) out.color = RGB(192, 198, 212);
                    else out.color = RGB(240, 243, 250);
                    break;
                case 5:
                    if (pr.diskBytesPerSec > 100.0) {
                        out.text = macui::FormatRateZh(pr.diskBytesPerSec);
                        out.color = RGB(240, 243, 250);
                    } else {
                        out.text = L"0 MB/s";
                        out.color = RGB(192, 198, 212);
                    }
                    out.useCustomColor = true;
                    break;
                case 6:
                    swprintf_s(buf, L"%u", pr.threadCount);
                    out.text = buf;
                    out.color = RGB(240, 243, 250);
                    out.useCustomColor = true;
                    break;
            }
        };
        cb.onColumnClick = [this](int col) {
            if (m_sortCol == col) m_sortAsc = !m_sortAsc;
            else { m_sortCol = col; m_sortAsc = (m_sortCol == 0 || m_sortCol == 1); }
            if (m_procTable) m_procTable->SetSortIndicator(m_sortCol, m_sortAsc);
            RebuildFilteredProcesses();
        };
        cb.onSelectionChanged = [this](int) { Render(); };
        cb.onContextMenu = [this](int, POINT pt) { ShowProcessContextMenu(pt); };
        cb.onKeyDown = [this](WPARAM vk) {
            if (vk == VK_DELETE && m_tab == MonitorTab::Processes) EndSelectedProcess(false);
        };
        m_procTable = std::make_unique<macui::D2DTableView>();
        m_procTable->Create(m_hwnd, cb);
        m_procTable->SetDpiScale(m_dpiScale);
        m_procTable->SetTheme(m_theme);
        m_procTable->SetSystemIcons(smallList);
        m_procTable->SetColumns({
            {maci18n::Pick(lang, L"Process Name", L"Nom du processus", L"\u8fdb\u7a0b\u540d\u79f0"), 260, 140, false, true},
            {L"PID", 76, 48, true, false},
            {L"CPU", 82, 52, true, false},
            {maci18n::Pick(lang, L"Memory (Private)", L"M\u00e9moire (priv\u00e9e)", L"\u5185\u5b58 (\u4e13\u7528)"), 122, 68, true, false},
            {L"GPU", 80, 52, true, false},
            {maci18n::Pick(lang, L"Disk", L"Disque", L"\u78c1\u76d8"), 96, 58, true, false},
            {maci18n::Pick(lang, L"Threads", L"Threads", L"\u7ebf\u7a0b"), 74, 52, true, false},
        });
        m_procTable->SetSortIndicator(m_sortCol, m_sortAsc);
        m_procTable->SetOnDragEnd([this]() {
            if (m_pendingSnapRefresh && !m_inSizeMove) {
                m_pendingSnapRefresh = false;
                if (m_tab == MonitorTab::Processes) RebuildFilteredProcesses();
                Render();
            }
        });
    }

    // Startup apps Direct2D virtualized table
    {
        macui::D2DTableCallbacks cb;
        cb.getRowCount = [this]() -> int { return static_cast<int>(m_startupItems.size()); };
        cb.getCell = [this](int row, int col, macui::D2DTableCell& out) {
            if (row < 0 || row >= static_cast<int>(m_startupItems.size())) return;
            const auto& it = m_startupItems[row];
            const maci18n::UiLang curLang = maci18n::GetUiLang();
            out.useCustomColor = true;
            switch (col) {
                case 0:
                    out.text = it.name;
                    out.color = RGB(240, 243, 250);
                    break;
                case 1:
                    out.text = it.enabled
                        ? maci18n::Pick(curLang, L"Enabled", L"Activ\u00e9", L"\u5df2\u542f\u7528")
                        : maci18n::Pick(curLang, L"Disabled", L"D\u00e9sactiv\u00e9", L"\u5df2\u7981\u7528");
                    out.color = it.enabled ? RGB(48, 209, 88) : RGB(125, 130, 145);
                    break;
                case 2:
                    out.text = it.scopeLabel;
                    out.color = RGB(205, 212, 224);
                    break;
                case 3:
                    out.text = it.command;
                    out.color = RGB(205, 212, 224);
                    break;
            }
        };
        cb.onSelectionChanged = [this](int) { Render(); };
        cb.onDoubleClick = [this](int) { ToggleSelectedStartup(); };
        cb.onKeyDown = [this](WPARAM vk) {
            if (vk == VK_F5 && m_tab == MonitorTab::Startup) RefreshStartupList();
        };
        m_startupTable = std::make_unique<macui::D2DTableView>();
        m_startupTable->Create(m_hwnd, cb);
        m_startupTable->SetDpiScale(m_dpiScale);
        m_startupTable->SetTheme(m_theme);
        m_startupTable->SetColumns({
            {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 210, 110, false, false},
            {maci18n::Pick(lang, L"Status", L"\u00c9tat", L"\u72b6\u6001"), 96, 64, false, false},
            {maci18n::Pick(lang, L"Scope", L"Port\u00e9e", L"\u8303\u56f4"), 168, 90, false, false},
            {maci18n::Pick(lang, L"Command Line", L"Ligne de commande", L"\u547d\u4ee4\u884c"), 420, 180, false, true},
        });
    }

    m_searchEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 100, 20,
        m_hwnd, reinterpret_cast<HMENU>(2003), hInst, nullptr);
    RebuildEditFont();
    macui::SetSearchCue(m_searchEdit, m_theme.backdropMode >= 2, SearchPlaceholder());

    SetWindowLongPtrW(m_searchEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origSearchProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_searchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SearchEditProc)));
}

void MacMonitorWindow::RebuildEditFont() {
    HFONT old = m_editFont;
    int fontPx = -macui::DipToPx(13.0f, m_dpiScale);
    m_editFont = CreateFontW(fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             m_theme.backdropMode >= 2 ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    if (old) DeleteObject(old);
}

LRESULT CALLBACK MacMonitorWindow::SearchEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MacMonitorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            SetWindowTextW(hwnd, L"");
            self->m_searchQuery.clear();
            self->RebuildFilteredProcesses();
            if (self->m_procTable && self->m_procTable->Hwnd()) SetFocus(self->m_procTable->Hwnd());
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (self->m_procTable && self->m_procTable->Hwnd()) SetFocus(self->m_procTable->Hwnd());
            return 0;
        }
    }
    return CallWindowProcW(self->m_origSearchProc, hwnd, msg, wParam, lParam);
}

void MacMonitorWindow::ApplyTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    m_bgCacheValid = false;
    const bool wantHg = (m_theme.backdropMode >= 2);
    const bool hadHg = (m_lastBackdropMode >= 2);
    const bool wantAcrylic = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
    if (!wantHg) {
        macui::GlassExposeHandler() = nullptr;
        m_hyperGlass.Detach();
    }
    if (m_hwnd && (wantHg != hadHg || wantAcrylic != m_lastAcrylicEnabled)) {
        m_lastAcrylicEnabled = wantAcrylic;
        UpdateLiquidGlassMargins();
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    m_lastBackdropMode = m_theme.backdropMode;
    macui::SyncEditGlassLayer(m_searchEdit, wantHg, macui::GetThemeSurfacePalette(m_theme).surface);
    if (m_hwnd && wantHg) {
        if (m_hyperGlass.Attach(m_hwnd, false)) {
            macui::GlassExposeHandler() = [this](int phase) { m_hyperGlass.ExposeForCapture(phase); };
            hyperglass::HyperGlassParams hp{};
            hp.frost = m_theme.hgFrost;
            hp.refraction = m_theme.hgRefraction;
            hp.tint = m_theme.hgTint;
            hp.saturation = m_theme.hgSaturation;
            if (m_theme.backdropMode == 3) {
                hyperglass::ApplyUltraGlassTuning(hp, m_theme);
            }
            hp.freezeUnfocused = m_theme.hgFreezeUnfocused;
            hp.cornerRadiusPx = 12.0f * m_dpiScale;
            m_hyperGlass.SetParams(hp);
            m_hyperGlass.SetCare(m_active ? hyperglass::GlassCare::Front
                : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind));
            m_hyperGlass.RenderNow();
        }
    }
    const auto pal = macui::GetThemeSurfacePalette(m_theme);
    macui::SetDarkHeaderThemeColors(pal.header, pal.headerHot, pal.headerSep);
    if (m_searchEdit) {
        RebuildEditFont();
        macui::SetSearchCue(m_searchEdit, m_theme.backdropMode >= 2, SearchPlaceholder());
    }
    if (m_editBgBrush) DeleteObject(m_editBgBrush);
    m_editBgBrush = CreateSolidBrush(pal.surface);
    if (m_searchEdit) InvalidateRect(m_searchEdit, nullptr, TRUE);
    if (m_procTable) m_procTable->SetTheme(m_theme);
    if (m_startupTable) m_startupTable->SetTheme(m_theme);
    Render();
}

void MacMonitorWindow::ComputeGeometry(float winW, float winH) {
    // Segmented control centered in titlebar
    const float segW = 282.0f;
    const float segLeft = std::max(96.0f, (winW - segW) * 0.5f);
    const float segTop = 9.0f;
    const float segBot = 39.0f;
    const float oneSeg = segW / 3.0f;
    m_segProcRect = D2D1::RectF(segLeft, segTop, segLeft + oneSeg, segBot);
    m_segPerfRect = D2D1::RectF(segLeft + oneSeg, segTop, segLeft + oneSeg * 2.0f, segBot);
    m_segStartRect = D2D1::RectF(segLeft + oneSeg * 2.0f, segTop, segLeft + segW, segBot);

    const float cardL = (m_tab == MonitorTab::Performance) ? kRailW : kFrameInset;
    const float cardR = winW - kFrameInset;
    m_taskmgrRect = D2D1::RectF(winW - 42.0f, 10.0f, winW - 12.0f, 38.0f);
    m_themeBtnRect = D2D1::RectF(winW - 78.0f, 10.0f, winW - 48.0f, 38.0f);
    m_searchRect = D2D1::RectF(cardL + kCardRadius, kTitlebarH + 8.0f, std::min(cardL + 332.0f, cardR - kCardRadius), kTitlebarH + kFilterBarH - 4.0f);
    m_quietBtnRect = D2D1::RectF(cardR - kCardRadius - 176.0f, kTitlebarH + 8.0f, cardR - kCardRadius, kTitlebarH + kFilterBarH - 4.0f);

    // Footer buttons inside floating rounded card
    const float fTop = winH - kFrameInset - kFooterH + 7.0f;
    const float fBot = winH - kFrameInset - 7.0f;
    m_procEndRect = D2D1::RectF(cardR - 104.0f, fTop, cardR - 12.0f, fBot);
    m_procLocRect = D2D1::RectF(m_procEndRect.left - 120.0f, fTop, m_procEndRect.left - 8.0f, fBot);
    m_procNewTaskRect = D2D1::RectF(m_procLocRect.left - 120.0f, fTop, m_procLocRect.left - 8.0f, fBot);

    m_startToggleRect = D2D1::RectF(cardR - 116.0f, fTop, cardR - 12.0f, fBot);
    m_startLocRect = D2D1::RectF(m_startToggleRect.left - 120.0f, fTop, m_startToggleRect.left - 8.0f, fBot);
    m_startRefreshRect = D2D1::RectF(m_startLocRect.left - 92.0f, fTop, m_startLocRect.left - 8.0f, fBot);

    // Performance rail cards
    m_perfCards.clear();
    float cy = kTitlebarH + 12.0f;
    auto pushCard = [&](PerfCategory cat, int gpuIdx) {
        m_perfCards.push_back({cat, gpuIdx, D2D1::RectF(10.0f, cy, kRailW - 10.0f, cy + 56.0f)});
        cy += 62.0f;
    };
    pushCard(PerfCategory::Cpu, -1);
    pushCard(PerfCategory::Memory, -1);
    const int nGpus = m_snap ? static_cast<int>(m_snap->gpus.size()) : 0;
    for (int i = 0; i < nGpus; i++) {
        pushCard(PerfCategory::Gpu, i);
    }
    pushCard(PerfCategory::Disk, -1);
    pushCard(PerfCategory::Network, -1);
}

void MacMonitorWindow::LayoutChildren() {
    if (!m_hwnd) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float winW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
    float winH = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
    ComputeGeometry(winW, winH);

    int listX = macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale);
    int listY = macui::DipToPx(kTitlebarH + (m_tab == MonitorTab::Processes ? kFilterBarH + 2.0f : kCardRadius), m_dpiScale);
    int listW = std::max<int>(100, (rc.right - rc.left) - listX * 2);
    int listH = std::max<int>(40, static_cast<int>(rc.bottom - rc.top) - listY - macui::DipToPx(kFrameInset + kFooterH + 1.0f, m_dpiScale));

    if (m_procTable) {
        bool showProc = (m_tab == MonitorTab::Processes);
        m_procTable->SetBounds(listX, listY, listW, listH);
        m_procTable->SetVisible(showProc);
    }
    if (m_startupTable) {
        bool showStart = (m_tab == MonitorTab::Startup);
        m_startupTable->SetBounds(listX, listY, listW, listH);
        m_startupTable->SetVisible(showStart);
    }
    if (m_searchEdit) {
        int sx = macui::DipToPx(m_searchRect.left + 26.0f, m_dpiScale);
        int sy = macui::DipToPx(m_searchRect.top + 5.0f, m_dpiScale);
        int sw = std::max(40, macui::DipToPx(m_searchRect.right - m_searchRect.left - 34.0f, m_dpiScale));
        int sh = macui::DipToPx(18.0f, m_dpiScale);
        SetWindowPos(m_searchEdit, nullptr, sx, sy, sw, sh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void MacMonitorWindow::UpdateLiquidGlassMargins(bool forceRefresh) {
    if (!m_hwnd) return;
    const bool isHg = (m_theme.backdropMode >= 2);
    MARGINS m = isHg
        ? MARGINS{-1, -1, -1, -1}
        : MARGINS{
            macui::DipToPx(((m_tab == MonitorTab::Performance) ? kRailW : kFrameInset) + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale),
            macui::DipToPx(kTitlebarH + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale)
        };
    m_lastAcrylicEnabled = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
    m_lastBackdropMode = m_theme.backdropMode;
    macui::ApplyMacLiquidGlassBackdrop(m_hwnd, m, m_lastAcrylicEnabled, forceRefresh, isHg);
    macui::SyncEditGlassLayer(m_searchEdit, isHg, macui::GetThemeSurfacePalette(m_theme).surface);
}

void MacMonitorWindow::SwitchTab(MonitorTab tab) {
    m_tab = tab;
    if (m_hwnd) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        PCWSTR appLbl = maci18n::Pick(lang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668");
        PCWSTR tabLbl = (tab == MonitorTab::Performance)
            ? maci18n::Pick(lang, L"Performance", L"Performances", L"\u6027\u80fd")
            : (tab == MonitorTab::Startup
                ? maci18n::Pick(lang, L"Startup", L"D\u00e9marrage", L"\u542f\u52a8\u9879")
                : maci18n::Pick(lang, L"Processes", L"Processus", L"\u8fdb\u7a0b"));
        std::wstring title = std::wstring(appLbl) + L" \u2014 " + tabLbl;
        if (title != m_lastWindowTitle) {
            m_lastWindowTitle = title;
            SetWindowTextW(m_hwnd, title.c_str());
        }
    }
    UpdateLiquidGlassMargins();
    if (m_procTable) m_procTable->SetVisible(tab == MonitorTab::Processes);
    if (m_startupTable) m_startupTable->SetVisible(tab == MonitorTab::Startup);
    if (m_searchEdit) ShowWindow(m_searchEdit, tab == MonitorTab::Processes ? SW_SHOW : SW_HIDE);
    m_statusBanner.clear();
    LayoutChildren();
    if (tab == MonitorTab::Startup) {
        RefreshStartupList();
    } else {
        Render();
    }
}

void MacMonitorWindow::EnsureD2D() {
    if (!m_d2dFactory) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    }
    if (!m_dwFactory) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf()));
    }
    if (m_dwFactory && !m_fontUi12) {
        auto mkFmt = [&](float sz, DWRITE_FONT_WEIGHT w, PCWSTR fam, ComPtr<IDWriteTextFormat>& dst) {
            m_dwFactory->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &dst);
            if (dst) {
                dst->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                dst->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                ComPtr<IDWriteInlineObject> ell;
                if (SUCCEEDED(m_dwFactory->CreateEllipsisTrimmingSign(dst.Get(), &ell))) dst->SetTrimming(&trim, ell.Get());
            }
        };
        mkFmt(11.0f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontUi11);
        mkFmt(12.5f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontUi12);
        mkFmt(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontUi12Semi);
        mkFmt(18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontUi18Semi);
        mkFmt(24.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontUi24Semi);
        mkFmt(10.0f, DWRITE_FONT_WEIGHT_BOLD, macui::kFontUi, m_fontGlyph10);
        if (m_fontGlyph10) m_fontGlyph10->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        mkFmt(13.0f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontIcon, m_fontGlyph12);
        if (m_fontGlyph12) m_fontGlyph12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void MacMonitorWindow::DiscardD2D() {
    m_rt = nullptr;
    m_glassSurface.Release();
    m_backdropCache.Release();
    m_bgCacheValid = false;
}

void MacMonitorWindow::Render(HDC targetDc) {
    if (!m_hwnd) return;
    EnsureD2D();

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = rc.right - rc.left;
    int pxH = rc.bottom - rc.top;
    if (pxW <= 0 || pxH <= 0) return;

    float winW = macui::PxToDip(pxW, m_dpiScale);
    float winH = macui::PxToDip(pxH, m_dpiScale);
    ComputeGeometry(winW, winH);

    const D2D1_RECT_F fullWinR = D2D1::RectF(0, 0, winW, winH);
    const uint32_t effAccentRgb = macui::GetEffectiveAccentRgb(m_theme);
    const D2D1_COLOR_F accentD2D = macui::GetThemeAccentD2D(m_theme);
    const auto pal = macui::GetThemeSurfacePalette(m_theme);
    const bool isHg = (m_theme.backdropMode >= 2);
    const bool isTintHg = (m_theme.backdropMode == 3);
    const D2D1_COLOR_F canvasD2D = D2D1::ColorF(
        GetRValue(pal.canvas) / 255.0f, GetGValue(pal.canvas) / 255.0f, GetBValue(pal.canvas) / 255.0f,
        isTintHg ? 0.68f * m_theme.UltraScrimScale() : (isHg ? 0.20f : 1.0f));
    const D2D1_COLOR_F surfaceD2D = D2D1::ColorF(
        GetRValue(pal.surface) / 255.0f, GetGValue(pal.surface) / 255.0f, GetBValue(pal.surface) / 255.0f, 1.0f);

    const float cardL = (m_tab == MonitorTab::Performance) ? kRailW : kFrameInset;
    const float cardT = kTitlebarH;
    const float cardR = std::max(cardL + 40.0f, winW - kFrameInset);
    const float cardB = std::max(cardT + 40.0f, winH - kFrameInset);
    D2D1_ROUNDED_RECT cardRr = D2D1::RoundedRect(D2D1::RectF(cardL, cardT, cardR, cardB), kCardRadius, kCardRadius);

    // Rebuild static gradient + rounded card backdrop ONLY when size, DPI, tab, or theme changes
    const bool needBg = !m_bgCacheValid || m_bgCacheW != pxW || m_bgCacheH != pxH ||
                        m_bgCacheDpi != m_dpiScale || m_bgCacheTab != m_tab;
    if (needBg) {
        ID2D1DCRenderTarget* bgRt = m_backdropCache.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
        if (bgRt) {
            macui::FillThemeGradientBackdrop(bgRt, fullWinR, fullWinR, m_theme, 0.96f, true);
            ComPtr<ID2D1SolidColorBrush> bgBrush;
            if (SUCCEEDED(bgRt->CreateSolidColorBrush(canvasD2D, &bgBrush)) && bgBrush) {
                bgRt->FillRoundedRectangle(cardRr, bgBrush.Get());
                bgBrush->SetColor(macui::D2DColor(0xFFFFFF, isHg ? 0.14f : 0.085f));
                bgRt->DrawRoundedRectangle(cardRr, bgBrush.Get(), 1.0f);
            }
            if (m_backdropCache.EndOnly()) {
                m_bgCacheW = pxW;
                m_bgCacheH = pxH;
                m_bgCacheDpi = m_dpiScale;
                m_bgCacheTab = m_tab;
                m_bgCacheValid = true;
            } else {
                m_backdropCache.Release();
                m_bgCacheValid = false;
            }
        }
    }

    m_rt = m_bgCacheValid
        ? m_glassSurface.BeginFromSurface(m_d2dFactory.Get(), pxW, pxH, m_dpiScale, m_backdropCache)
        : m_glassSurface.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
    if (!m_rt) return;

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(m_rt->CreateSolidColorBrush(macui::kCanvasD2D(), &brush)) || !brush) {
        m_rt->EndDraw();
        m_rt = nullptr;
        return;
    }

    if (!m_bgCacheValid) {
        macui::FillThemeGradientBackdrop(m_rt, fullWinR, fullWinR, m_theme, 0.96f, true);
        brush->SetColor(canvasD2D);
        m_rt->FillRoundedRectangle(cardRr, brush.Get());
        brush->SetColor(macui::D2DColor(0xFFFFFF, isHg ? 0.14f : 0.085f));
        m_rt->DrawRoundedRectangle(cardRr, brush.Get(), 1.0f);
    }

    // Liquid glass animated vector traffic lights
    int hovTl = (m_hoverHit.kind == HitKind::TrafficClose) ? 0
        : (m_hoverHit.kind == HitKind::TrafficMin ? 1
        : (m_hoverHit.kind == HitKind::TrafficMax ? 2 : -1));
    macui::DrawWindowButtons(m_d2dFactory.Get(), m_rt, 24.0f, m_active, m_tlHoverAnim, hovTl,
                             m_theme.windowBtnStyle, m_theme.windowBtnOrder, IsZoomed(m_hwnd) != FALSE,
                             macui::kTrafficLeftMargin, m_winBtnHover);

    const maci18n::UiLang lang = maci18n::GetUiLang();
    // Segmented Liquid Glass pill switcher: Processes | Performance | Startup
    {
        D2D1_RECT_F fullSeg = D2D1::RectF(m_segProcRect.left, m_segProcRect.top, m_segStartRect.right, m_segStartRect.bottom);
        macui::DrawLiquidGlassPill(m_rt, brush.Get(), fullSeg, 9.0f, false, false, effAccentRgb);

        auto drawSeg = [&](const D2D1_RECT_F& r, PCWSTR label, MonitorTab mt, HitKind hk) {
            bool active = (m_tab == mt);
            bool hov = (m_hoverHit.kind == hk);
            if (active || hov) {
                D2D1_RECT_F inR = D2D1::RectF(r.left + 2.0f, r.top + 2.0f, r.right - 2.0f, r.bottom - 2.0f);
                macui::DrawLiquidGlassPill(m_rt, brush.Get(), inR, 7.0f, active, hov, effAccentRgb);
            }
            m_fontUi12Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            brush->SetColor(active ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
            m_rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_fontUi12Semi.Get(), r, brush.Get());
            m_fontUi12Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        };
        drawSeg(m_segProcRect, maci18n::Pick(lang, L"Processes", L"Processus", L"\u8fdb\u7a0b"), MonitorTab::Processes, HitKind::TabProcesses);
        drawSeg(m_segPerfRect, maci18n::Pick(lang, L"Performance", L"Performances", L"\u6027\u80fd"), MonitorTab::Performance, HitKind::TabPerformance);
        drawSeg(m_segStartRect, maci18n::Pick(lang, L"Startup", L"D\u00e9marrage", L"\u542f\u52a8\u9879"), MonitorTab::Startup, HitKind::TabStartup);
    }

    // Filter bar & search box inside unified floating rounded card
    if (m_tab == MonitorTab::Processes) {
        D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(m_searchRect, 8.0f, 8.0f);
        brush->SetColor(D2D1::ColorF(surfaceD2D.r, surfaceD2D.g, surfaceD2D.b, isHg ? macui::kFieldGlassAlpha : 1.0f));
        m_rt->FillRoundedRectangle(sr, brush.Get());
        brush->SetColor(GetFocus() == m_searchEdit ? accentD2D : macui::D2DColor(0xFFFFFF, 0.065f));
        m_rt->DrawRoundedRectangle(sr, brush.Get(), 1.0f);
        if (isHg && GetWindowTextLengthW(m_searchEdit) == 0) {
            RECT er{};
            GetWindowRect(m_searchEdit, &er);
            MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&er), 2);
            brush->SetColor(macui::kTextSecondaryD2D());
            const PCWSTR ph = SearchPlaceholder();
            m_rt->DrawTextW(ph, static_cast<UINT32>(wcslen(ph)), m_fontUi12.Get(),
                D2D1::RectF(er.left / m_dpiScale, er.top / m_dpiScale, er.right / m_dpiScale, er.bottom / m_dpiScale),
                brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        brush->SetColor(macui::kTextMutedD2D());
        WCHAR g = L'\uE721';
        m_rt->DrawTextW(&g, 1, m_fontGlyph12.Get(),
                        D2D1::RectF(m_searchRect.left + 4.0f, m_searchRect.top,
                                    m_searchRect.left + 26.0f, m_searchRect.bottom),
                        brush.Get());

        // Quiet background pill in Processes toolbar
        if (m_quietBtnRect.left > m_searchRect.right + 12.0f) {
            const bool qOn = m_sampler.IsQuietBackgroundEnabled();
            const bool qHov = (m_hoverHit.kind == HitKind::ProcQuietToggle);
            D2D1_ROUNDED_RECT qrr = D2D1::RoundedRect(m_quietBtnRect, 8.0f, 8.0f);
            brush->SetColor(qOn ? macui::D2DColor(0x30D158, qHov ? 0.28f : 0.20f)
                                : (qHov ? macui::kSurfaceHoverD2D() : surfaceD2D));
            m_rt->FillRoundedRectangle(qrr, brush.Get());
            brush->SetColor(qOn ? macui::D2DColor(0x30D158, 0.65f) : macui::D2DColor(0xFFFFFF, 0.065f));
            m_rt->DrawRoundedRectangle(qrr, brush.Get(), 1.0f);

            std::wstring qLbl = maci18n::Pick(lang, L"Quiet background", L"Arri\u00e8re-plan discret", L"\u9759\u9ed8\u540e\u53f0");
            if (qOn && m_snap && m_snap->quietActiveCount > 0) {
                qLbl += L" \u00b7 " + std::to_wstring(m_snap->quietActiveCount);
            }
            brush->SetColor(qOn ? macui::D2DColor(0x5AE67E, 1.0f) : macui::kTextSecondaryD2D());
            m_fontUi11->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_rt->DrawTextW(qLbl.c_str(), static_cast<UINT32>(qLbl.size()), m_fontUi11.Get(),
                            m_quietBtnRect, brush.Get());
            m_fontUi11->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }

    // Theme & Accent palette button + fallback Taskmgr button on top right
    {
        bool themeActive = m_theme.enabled || (effAccentRgb != 0x0A84FF);
        macui::DrawLiquidGlassPill(m_rt, brush.Get(), m_themeBtnRect, 7.0f, themeActive,
                                   m_hoverHit.kind == HitKind::ThemePicker, effAccentRgb);
        brush->SetColor(themeActive ? accentD2D : macui::kTextSecondaryD2D());
        WCHAR pg = L'\uE790';
        m_rt->DrawTextW(&pg, 1, m_fontGlyph12.Get(), m_themeBtnRect, brush.Get());

        macui::DrawLiquidGlassPill(m_rt, brush.Get(), m_taskmgrRect, 7.0f, false,
                                   m_hoverHit.kind == HitKind::TaskmgrFallback, effAccentRgb);
        brush->SetColor(m_hoverHit.kind == HitKind::TaskmgrFallback ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
        WCHAR g = L'\uE9D9';
        m_rt->DrawTextW(&g, 1, m_fontGlyph12.Get(), m_taskmgrRect, brush.Get());
    }

    auto drawBtn = [&](const D2D1_RECT_F& r, PCWSTR label, HitKind hk, bool danger, bool enabled) {
        bool hov = enabled && (m_hoverHit.kind == hk);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 7.0f, 7.0f);
        if (danger && enabled) {
            brush->SetColor(hov ? macui::D2DColor(0xFF5A50, 1.0f) : macui::kDangerRedD2D());
            m_rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(macui::D2DColor(0xFFFFFF, 1.0f));
        } else {
            brush->SetColor(hov ? macui::kSurfaceHoverD2D() : macui::kSurfaceD2D());
            m_rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(macui::kBorderHairlineD2D());
            m_rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f);
            brush->SetColor(enabled ? macui::kTextPrimaryD2D() : macui::D2DColor(0x6D7280, 0.45f));
        }
        m_fontUi12Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_fontUi12Semi.Get(), r, brush.Get());
        m_fontUi12Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };

    if (m_tab == MonitorTab::Performance) {
        RenderPerformanceView(winW, winH, brush.Get());
    } else {
        // Subtle inset hairline above footer inside unified rounded card
        brush->SetColor(macui::D2DColor(0xFFFFFF, 0.042f));
        m_rt->DrawLine(D2D1::Point2F(cardL + 12.0f, cardB - kFooterH - 0.5f),
                       D2D1::Point2F(cardR - 12.0f, cardB - kFooterH - 0.5f),
                       brush.Get(), 1.0f);

        if (m_tab == MonitorTab::Processes) {
            std::wstring summary = maci18n::Pick(lang, L"Sampling\u2026", L"\u00c9chantillonnage\u2026", L"\u6b63\u5728\u91c7\u6837\u2026");
            if (m_snap) {
                double maxGpu = 0.0;
                for (const auto& g : m_snap->gpus) maxGpu = std::max(maxGpu, g.utilTotal);
                double usedGb = static_cast<double>(m_snap->ramUsedBytes) / (1024.0 * 1024.0 * 1024.0);
                double totalGb = static_cast<double>(m_snap->ramTotalBytes) / (1024.0 * 1024.0 * 1024.0);
                WCHAR sbuf[256]{};
                PCWSTR fmt = maci18n::Pick(
                    lang,
                    L"CPU %.1f%%   \u00b7   Memory %.1f / %.1f GB (%.0f%%)   \u00b7   GPU %.0f%%   \u00b7   Processes: %u",
                    L"CPU %.1f%%   \u00b7   M\u00e9moire %.1f / %.1f Go (%.0f%%)   \u00b7   GPU %.0f%%   \u00b7   Processus : %u",
                    L"CPU %.1f%%   \u00b7   \u5185\u5b58 %.1f / %.1f GB (%.0f%%)   \u00b7   GPU %.0f%%   \u00b7   \u8fdb\u7a0b %u \u4e2a");
                swprintf_s(sbuf, fmt,
                           m_snap->cpuTotalPercent, usedGb, totalGb, m_snap->ramPercent,
                           maxGpu, static_cast<unsigned>(m_snap->processes.size()));
                summary = sbuf;
            }
            brush->SetColor(macui::kTextSecondaryD2D());
            m_rt->DrawTextW(summary.c_str(), static_cast<UINT32>(summary.size()), m_fontUi12.Get(),
                            D2D1::RectF(cardL + 14.0f, cardB - kFooterH, m_procNewTaskRect.left - 12.0f, cardB), brush.Get());

            const ProcessRow* sel = SelectedProcess();
            drawBtn(m_procNewTaskRect, maci18n::Pick(lang, L"New task", L"Nouvelle t\u00e2che", L"\u8fd0\u884c\u65b0\u4efb\u52a1"),
                    HitKind::ProcNewTask, false, true);
            drawBtn(m_procLocRect, maci18n::Pick(lang, L"Open location", L"Emplacement", L"\u6253\u5f00\u4f4d\u7f6e"),
                    HitKind::ProcOpenLocation, false, sel && !sel->exePath.empty());
            drawBtn(m_procEndRect, maci18n::Pick(lang, L"End task", L"Terminer", L"\u7ed3\u675f\u4efb\u52a1"),
                    HitKind::ProcEndTask, true, sel && sel->pid > 4);
        } else {
            std::wstring countMsg;
            if (lang == maci18n::UiLang::Zh) {
                countMsg = L"\u5171 " + std::to_wstring(m_startupItems.size()) + L" \u4e2a\u542f\u52a8\u9879";
            } else if (lang == maci18n::UiLang::Fr) {
                countMsg = std::to_wstring(m_startupItems.size()) + L" \u00e9l\u00e9ments au d\u00e9marrage";
            } else {
                countMsg = std::to_wstring(m_startupItems.size()) + L" startup items";
            }
            std::wstring msg = m_statusBanner.empty() ? countMsg : m_statusBanner;
            brush->SetColor(macui::kTextSecondaryD2D());
            m_rt->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_fontUi12.Get(),
                            D2D1::RectF(cardL + 14.0f, cardB - kFooterH, m_startRefreshRect.left - 12.0f, cardB), brush.Get());

            int selRow = m_startupTable ? m_startupTable->SelectedRow() : -1;
            bool hasSel = (selRow >= 0 && selRow < static_cast<int>(m_startupItems.size()));
            PCWSTR toggleLbl = (hasSel && m_startupItems[selRow].enabled)
                ? maci18n::Pick(lang, L"Disable", L"D\u00e9sactiver", L"\u7981\u7528\u542f\u52a8\u9879")
                : maci18n::Pick(lang, L"Enable", L"Activer", L"\u542f\u7528\u542f\u52a8\u9879");
            drawBtn(m_startRefreshRect, maci18n::Pick(lang, L"Refresh", L"Actualiser", L"\u5237\u65b0"),
                    HitKind::StartupRefresh, false, true);
            drawBtn(m_startLocRect, maci18n::Pick(lang, L"Open location", L"Emplacement", L"\u6253\u5f00\u4f4d\u7f6e"),
                    HitKind::StartupOpenLoc, false, hasSel);
            drawBtn(m_startToggleRect, toggleLbl, HitKind::StartupToggle, false, hasSel);
        }
    }

    if (targetDc) {
        if (!m_glassSurface.EndAndBlit(targetDc)) DiscardD2D();
    } else {
        HDC hdc = GetDC(m_hwnd);
        if (!m_glassSurface.EndAndBlit(hdc)) DiscardD2D();
        ReleaseDC(m_hwnd, hdc);
    }
    m_rt = nullptr;
}

void MacMonitorWindow::DrawAreaChart(const D2D1_RECT_F& rect, const float* values, int count,
                                     float maxScale, const D2D1_COLOR_F& color,
                                     const float* secondaryValues,
                                     const D2D1_COLOR_F& secondaryColor) {
    ComPtr<ID2D1SolidColorBrush> brush;
    auto palPerf = macui::GetThemeSurfacePalette(m_theme);
    D2D1_COLOR_F cardPerfBg = D2D1::ColorF(
        GetRValue(palPerf.surface) / 255.0f, GetGValue(palPerf.surface) / 255.0f, GetBValue(palPerf.surface) / 255.0f,
        (m_theme.backdropMode == 3) ? 0.60f * m_theme.UltraScrimScale() : ((m_theme.backdropMode == 2) ? 0.36f : 0.72f));
    m_rt->CreateSolidColorBrush(cardPerfBg, &brush);
    if (!brush) return;

    m_rt->FillRoundedRectangle(D2D1::RoundedRect(rect, 10.0f, 10.0f), brush.Get());
    brush->SetColor(macui::kBorderHairlineD2D());
    m_rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, 10.0f, 10.0f), brush.Get(), 1.0f);

    const float pad = 12.0f;
    const float left = rect.left + pad;
    const float top = rect.top + pad;
    const float right = rect.right - pad;
    const float bot = rect.bottom - pad;
    const float w = std::max(10.0f, right - left);
    const float h = std::max(10.0f, bot - top);

    // Subtle 25/50/75% gridlines
    brush->SetColor(macui::D2DColor(0xFFFFFF, 0.05f));
    for (int g = 1; g <= 3; g++) {
        float y = top + h * (0.25f * g);
        m_rt->DrawLine(D2D1::Point2F(left, y), D2D1::Point2F(right, y), brush.Get(), 1.0f);
    }

    auto drawSeries = [&](const float* vals, const D2D1_COLOR_F& col, bool fillArea) {
        if (!vals || count < 2 || maxScale <= 0.0f) return;

        ComPtr<ID2D1PathGeometry> lineGeo;
        ComPtr<ID2D1PathGeometry> areaGeo;
        m_d2dFactory->CreatePathGeometry(&lineGeo);
        if (fillArea) m_d2dFactory->CreatePathGeometry(&areaGeo);
        if (!lineGeo) return;

        ComPtr<ID2D1GeometrySink> lineSink;
        ComPtr<ID2D1GeometrySink> areaSink;
        lineGeo->Open(&lineSink);
        if (areaGeo) areaGeo->Open(&areaSink);

        for (int i = 0; i < count; i++) {
            float x = left + w * (static_cast<float>(i) / static_cast<float>(count - 1));
            float norm = std::clamp(vals[i] / maxScale, 0.0f, 1.0f);
            float y = bot - h * norm;
            D2D1_POINT_2F pt = D2D1::Point2F(x, y);
            if (i == 0) {
                lineSink->BeginFigure(pt, D2D1_FIGURE_BEGIN_HOLLOW);
                if (areaSink) {
                    areaSink->BeginFigure(D2D1::Point2F(x, bot), D2D1_FIGURE_BEGIN_FILLED);
                    areaSink->AddLine(pt);
                }
            } else {
                lineSink->AddLine(pt);
                if (areaSink) areaSink->AddLine(pt);
            }
        }
        lineSink->EndFigure(D2D1_FIGURE_END_OPEN);
        lineSink->Close();
        if (areaSink) {
            areaSink->AddLine(D2D1::Point2F(right, bot));
            areaSink->EndFigure(D2D1_FIGURE_END_CLOSED);
            areaSink->Close();
        }

        if (areaGeo) {
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, D2D1::ColorF(col.r, col.g, col.b, 0.30f)},
                {1.0f, D2D1::ColorF(col.r, col.g, col.b, 0.02f)},
            };
            ComPtr<ID2D1GradientStopCollection> stopCol;
            m_rt->CreateGradientStopCollection(stops, 2, &stopCol);
            if (stopCol) {
                ComPtr<ID2D1LinearGradientBrush> grad;
                m_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, top), D2D1::Point2F(0, bot)),
                    stopCol.Get(), &grad);
                if (grad) {
                    m_rt->FillGeometry(areaGeo.Get(), grad.Get());
                }
            }
        }

        brush->SetColor(col);
        m_rt->DrawGeometry(lineGeo.Get(), brush.Get(), 2.0f);
    };

    drawSeries(values, color, true);
    if (secondaryValues) {
        drawSeries(secondaryValues, secondaryColor, false);
    }
}

void MacMonitorWindow::RenderPerformanceView(float winW, float winH, ID2D1SolidColorBrush* brush) {
    // Left rail sits directly on the outer Liquid Glass gradient shell
    const uint32_t effAccentRgb = macui::GetEffectiveAccentRgb(m_theme);
    const D2D1_COLOR_F accentD2D = macui::GetThemeAccentD2D(m_theme);

    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (!m_snap) {
        brush->SetColor(macui::kTextSecondaryD2D());
        PCWSTR collecting = maci18n::Pick(
            lang,
            L"Collecting hardware telemetry\u2026",
            L"Collecte des donn\u00e9es mat\u00e9rielles\u2026",
            L"\u6b63\u5728\u91c7\u96c6\u786c\u4ef6\u6027\u80fd\u6570\u636e\u2026");
        m_rt->DrawTextW(collecting, static_cast<UINT32>(wcslen(collecting)),
                        m_fontUi12.Get(),
                        D2D1::RectF(kRailW + 24.0f, kTitlebarH + 24.0f, winW - 24.0f, kTitlebarH + 60.0f),
                        brush);
        return;
    }

    // Draw rail selector cards with live mini sparklines
    for (size_t i = 0; i < m_perfCards.size(); i++) {
        const auto& card = m_perfCards[i];
        bool selected = (card.category == m_perfCategory) &&
                        (card.category != PerfCategory::Gpu || card.gpuIndex == m_perfGpuIndex);
        bool hov = (m_hoverHit.kind == HitKind::PerfNavCard && m_hoverHit.index == static_cast<int>(i));

        if (selected || hov) {
            macui::DrawLiquidGlassPill(m_rt, brush, card.rect, 8.0f, selected, hov, effAccentRgb);
        }

        std::wstring title, sub;
        D2D1_COLOR_F accent = accentD2D;
        const float* spark = nullptr;
        float sparkMax = 100.0f;

        switch (card.category) {
            case PerfCategory::Cpu: {
                title = L"CPU";
                WCHAR b[64]{};
                swprintf_s(b, L"%.0f%%  \u00b7  %.2f GHz", m_snap->cpuTotalPercent, m_snap->baseMhz / 1000.0);
                sub = b;
                accent = accentD2D;
                spark = m_snap->cpuHistory.data();
                break;
            }
            case PerfCategory::Memory: {
                title = maci18n::Pick(lang, L"Memory", L"M\u00e9moire", L"\u5185\u5b58");
                double u = static_cast<double>(m_snap->ramUsedBytes) / (1024.0 * 1024.0 * 1024.0);
                double t = static_cast<double>(m_snap->ramTotalBytes) / (1024.0 * 1024.0 * 1024.0);
                WCHAR b[64]{};
                swprintf_s(b, L"%.1f/%.0f GB (%.0f%%)", u, t, m_snap->ramPercent);
                sub = b;
                accent = macui::kMemGreenD2D();
                spark = m_snap->ramHistory.data();
                break;
            }
            case PerfCategory::Gpu: {
                const auto& g = m_snap->gpus[card.gpuIndex];
                title = L"GPU " + std::to_wstring(card.gpuIndex);
                WCHAR b[96]{};
                swprintf_s(b, L"%s  %.0f%%", g.shortName.c_str(), g.utilTotal);
                sub = b;
                accent = (card.gpuIndex == 0) ? macui::kGpu0PurpleD2D() : macui::kGpu1CyanD2D();
                spark = g.history.data();
                break;
            }
            case PerfCategory::Disk: {
                title = maci18n::Pick(lang, L"Disk", L"Disque", L"\u78c1\u76d8");
                sub = FormatPct1(m_snap->diskActivePercent) + L"  " + macui::FormatRateZh(m_snap->diskReadBps + m_snap->diskWriteBps);
                accent = macui::kDiskOrangeD2D();
                spark = m_snap->diskHistory.data();
                break;
            }
            case PerfCategory::Network: {
                title = maci18n::Pick(lang, L"Network", L"R\u00e9seau", L"\u7f51\u7edc");
                sub = L"\u2193 " + FormatMbps(m_snap->netRecvBps);
                accent = macui::kNetTealD2D();
                spark = m_snap->netRecvHistory.data();
                sparkMax = 10.0f;
                for (float v : m_snap->netRecvHistory) sparkMax = std::max(sparkMax, v * 1.25f);
                break;
            }
        }

        // Mini sparkline box on left of card
        D2D1_RECT_F spR = D2D1::RectF(card.rect.left + 8.0f, card.rect.top + 10.0f,
                                      card.rect.left + 58.0f, card.rect.bottom - 10.0f);
        brush->SetColor(macui::D2DColor(0x14151A, 1.0f));
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(spR, 5.0f, 5.0f), brush);
        if (spark) {
            ComPtr<ID2D1PathGeometry> geo;
            m_d2dFactory->CreatePathGeometry(&geo);
            if (geo) {
                ComPtr<ID2D1GeometrySink> sink;
                geo->Open(&sink);
                float sw = spR.right - spR.left - 4.0f;
                float sh = spR.bottom - spR.top - 6.0f;
                for (int k = 0; k < kHistoryLen; k++) {
                    float px = spR.left + 2.0f + sw * (static_cast<float>(k) / (kHistoryLen - 1));
                    float py = (spR.bottom - 3.0f) - sh * std::clamp(spark[k] / sparkMax, 0.0f, 1.0f);
                    if (k == 0) sink->BeginFigure(D2D1::Point2F(px, py), D2D1_FIGURE_BEGIN_HOLLOW);
                    else sink->AddLine(D2D1::Point2F(px, py));
                }
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                brush->SetColor(accent);
                m_rt->PushAxisAlignedClip(spR, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);  // miter joins overshoot on spikes
                m_rt->DrawGeometry(geo.Get(), brush, 1.5f);
                m_rt->PopAxisAlignedClip();
            }
        }

        brush->SetColor(selected ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
        m_rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), m_fontUi12Semi.Get(),
                        D2D1::RectF(spR.right + 10.0f, card.rect.top + 8.0f, card.rect.right - 8.0f, card.rect.top + 27.0f),
                        brush);
        brush->SetColor(macui::kTextMutedD2D());
        m_rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), m_fontUi11.Get(),
                        D2D1::RectF(spR.right + 10.0f, card.rect.top + 28.0f, card.rect.right - 8.0f, card.rect.bottom - 8.0f),
                        brush);
    }

    // Right detailed canvas inside floating rounded card
    const float pLeft = kRailW + 20.0f;
    const float pRight = winW - kFrameInset - 20.0f;
    float pTop = kTitlebarH + 18.0f;

    std::wstring headerTitle, headerModel, bigStat;
    D2D1_COLOR_F mainColor = macui::kCpuBlueD2D();
    const float* series1 = nullptr;
    const float* series2 = nullptr;
    D2D1_COLOR_F secColor = macui::kGpu0PurpleD2D();
    float chartScale = 100.0f;

    if (m_perfCategory == PerfCategory::Cpu) {
        headerTitle = L"CPU";
        headerModel = m_snap->cpuName;
        bigStat = FormatPct1(m_snap->cpuTotalPercent);
        mainColor = accentD2D;
        series1 = m_snap->cpuHistory.data();
    } else if (m_perfCategory == PerfCategory::Memory) {
        headerTitle = maci18n::Pick(lang, L"Memory", L"M\u00e9moire", L"\u5185\u5b58");
        double totalGb = static_cast<double>(m_snap->ramTotalBytes) / (1024.0 * 1024.0 * 1024.0);
        double usedGb = static_cast<double>(m_snap->ramUsedBytes) / (1024.0 * 1024.0 * 1024.0);
        WCHAR buf[64]{};
        swprintf_s(buf, maci18n::Pick(
            lang, L"%.1f GB Physical Memory", L"%.1f Go de m\u00e9moire physique", L"%.1f GB \u7269\u7406\u5185\u5b58"), totalGb);
        headerModel = buf;
        swprintf_s(buf, L"%.1f / %.0f GB", usedGb, totalGb);
        bigStat = buf;
        mainColor = macui::kMemGreenD2D();
        series1 = m_snap->ramHistory.data();
    } else if (m_perfCategory == PerfCategory::Gpu &&
               m_perfGpuIndex >= 0 && m_perfGpuIndex < static_cast<int>(m_snap->gpus.size())) {
        const auto& g = m_snap->gpus[m_perfGpuIndex];
        headerTitle = L"GPU " + std::to_wstring(m_perfGpuIndex);
        headerModel = g.name;
        bigStat = FormatPct1(g.utilTotal);
        mainColor = (m_perfGpuIndex == 0) ? macui::kGpu0PurpleD2D() : macui::kGpu1CyanD2D();
        series1 = g.history.data();
    } else if (m_perfCategory == PerfCategory::Disk) {
        headerTitle = maci18n::Pick(lang, L"Disk Activity", L"Activit\u00e9 du disque", L"\u78c1\u76d8\u6d3b\u52a8");
        headerModel = maci18n::Pick(
            lang,
            L"All physical disks (Read / Write)",
            L"Tous les disques physiques (Lecture / \u00c9criture)",
            L"\u6240\u6709\u7269\u7406\u78c1\u76d8 (\u8bfb\u53d6 / \u5199\u5165)");
        bigStat = FormatPct1(m_snap->diskActivePercent);
        mainColor = macui::kDiskOrangeD2D();
        series1 = m_snap->diskHistory.data();
    } else {
        headerTitle = maci18n::Pick(lang, L"Network", L"R\u00e9seau", L"\u7f51\u7edc");
        headerModel = m_snap->netAdapterName.empty()
            ? maci18n::Pick(lang, L"Ethernet / WLAN", L"Ethernet / Wi-Fi", L"\u4ee5\u592a\u7f51 / WLAN")
            : m_snap->netAdapterName;
        bigStat = FormatMbps(m_snap->netRecvBps);
        mainColor = macui::kNetTealD2D();
        series1 = m_snap->netRecvHistory.data();
        series2 = m_snap->netSendHistory.data();
        secColor = macui::kDiskOrangeD2D();
        chartScale = 10.0f;
        for (int k = 0; k < kHistoryLen; k++) {
            chartScale = std::max(chartScale, std::max(series1[k], series2[k]) * 1.25f);
        }
    }

    // Header text + big live metric
    brush->SetColor(macui::kTextPrimaryD2D());
    m_rt->DrawTextW(headerTitle.c_str(), static_cast<UINT32>(headerTitle.size()), m_fontUi18Semi.Get(),
                    D2D1::RectF(pLeft, pTop, pRight - 180.0f, pTop + 26.0f), brush);
    brush->SetColor(macui::kTextSecondaryD2D());
    m_rt->DrawTextW(headerModel.c_str(), static_cast<UINT32>(headerModel.size()), m_fontUi12.Get(),
                    D2D1::RectF(pLeft, pTop + 26.0f, pRight - 180.0f, pTop + 46.0f), brush);

    brush->SetColor(mainColor);
    m_fontUi24Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    m_rt->DrawTextW(bigStat.c_str(), static_cast<UINT32>(bigStat.size()), m_fontUi24Semi.Get(),
                    D2D1::RectF(pRight - 220.0f, pTop, pRight, pTop + 42.0f), brush);
    m_fontUi24Semi->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

    pTop += 54.0f;
    float chartH = std::clamp((winH - pTop) * 0.42f, 136.0f, 220.0f);
    DrawAreaChart(D2D1::RectF(pLeft, pTop, pRight, pTop + chartH), series1, kHistoryLen,
                  chartScale, mainColor, series2, secColor);
    pTop += chartH + 14.0f;

    const auto palMetric = macui::GetThemeSurfacePalette(m_theme);
    const D2D1_COLOR_F cardPerfBg = D2D1::ColorF(
        GetRValue(palMetric.surface) / 255.0f, GetGValue(palMetric.surface) / 255.0f,
        GetBValue(palMetric.surface) / 255.0f, 0.72f);

    auto drawMetricGrid = [&](const std::vector<std::pair<std::wstring, std::wstring>>& items,
                              int cols, float startY) {
        const float gap = 10.0f;
        const float cw = (pRight - pLeft - gap * (cols - 1)) / cols;
        const float ch = 52.0f;
        for (size_t i = 0; i < items.size(); i++) {
            int col = static_cast<int>(i) % cols;
            int row = static_cast<int>(i) / cols;
            float cx = pLeft + col * (cw + gap);
            float cy = startY + row * (ch + gap);
            D2D1_RECT_F cr = D2D1::RectF(cx, cy, cx + cw, cy + ch);
            brush->SetColor(cardPerfBg);
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 8.0f, 8.0f), brush);
            brush->SetColor(macui::kBorderHairlineD2D());
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 8.0f, 8.0f), brush, 1.0f);

            brush->SetColor(macui::kTextMutedD2D());
            m_rt->DrawTextW(items[i].first.c_str(), static_cast<UINT32>(items[i].first.size()),
                            m_fontUi11.Get(),
                            D2D1::RectF(cx + 12.0f, cy + 6.0f, cx + cw - 12.0f, cy + 23.0f),
                            brush);
            brush->SetColor(macui::kTextPrimaryD2D());
            m_rt->DrawTextW(items[i].second.c_str(), static_cast<UINT32>(items[i].second.size()),
                            m_fontUi12Semi.Get(),
                            D2D1::RectF(cx + 12.0f, cy + 24.0f, cx + cw - 12.0f, cy + 45.0f),
                            brush);
        }
    };

    if (m_perfCategory == PerfCategory::Cpu) {
        // Per-core mini utilization bars across up to 12 columns
        const int cores = static_cast<int>(m_snap->corePercents.size());
        if (cores > 0) {
            if (m_snap->isHybridCpu) {
                int pCnt = 0, eCnt = 0, lpeCnt = 0;
                for (uint8_t cls : m_snap->coreClasses) {
                    if (cls == 1) pCnt++;
                    else if (cls == 3) lpeCnt++;
                    else if (cls == 2) eCnt++;
                }
                WCHAR hbuf[96]{};
                if (lpeCnt > 0) {
                    swprintf_s(hbuf, L"P-Cores: %d  \u00b7  E-Cores: %d  \u00b7  LP-E: %d", pCnt, eCnt, lpeCnt);
                } else {
                    swprintf_s(hbuf, L"P-Cores: %d  \u00b7  E-Cores: %d", pCnt, eCnt);
                }
                brush->SetColor(macui::kTextSecondaryD2D());
                m_rt->DrawTextW(hbuf, static_cast<UINT32>(wcslen(hbuf)), m_fontUi11.Get(),
                                D2D1::RectF(pLeft, pTop - 2.0f, pRight, pTop + 14.0f), brush);
                pTop += 16.0f;
            }
            const int cols = std::min(12, cores);
            const int rows = (cores + cols - 1) / cols;
            const float gapX = 6.0f;
            const float gapY = 6.0f;
            const float barW = (pRight - pLeft - gapX * (cols - 1)) / cols;
            const float barH = (rows <= 2) ? 26.0f : 18.0f;
            for (int c = 0; c < cores; c++) {
                int rIdx = c / cols;
                int cIdx = c % cols;
                float bx = pLeft + cIdx * (barW + gapX);
                float by = pTop + rIdx * (barH + gapY);
                D2D1_RECT_F tr = D2D1::RectF(bx, by, bx + barW, by + barH);
                const uint8_t cls = (c < static_cast<int>(m_snap->coreClasses.size())) ? m_snap->coreClasses[c] : 0;
                brush->SetColor(macui::kSurfaceD2D());
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 4.0f, 4.0f), brush);

                float pct = std::clamp(m_snap->corePercents[c] / 100.0f, 0.0f, 1.0f);
                if (pct > 0.01f) {
                    float fh = std::max(3.0f, barH * pct);
                    D2D1_RECT_F fr = D2D1::RectF(bx, by + (barH - fh), bx + barW, by + barH);
                    D2D1_COLOR_F baseCol = (cls == 2) ? macui::kNetTealD2D()
                        : ((cls == 3) ? macui::kMemGreenD2D() : accentD2D);
                    brush->SetColor(pct > 0.85f ? macui::kDangerRedD2D()
                        : (pct > 0.60f ? macui::kDiskOrangeD2D() : baseCol));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(fr, 4.0f, 4.0f), brush);
                }
            }
            pTop += rows * (barH + gapY) + 10.0f;
        }
        WCHAR freqStr[32]{};
        swprintf_s(freqStr, L"%.2f GHz", m_snap->baseMhz / 1000.0);
        drawMetricGrid({
            {maci18n::Pick(lang, L"Total Utilization", L"Utilisation totale", L"\u603b\u5229\u7528\u7387"), FormatPct1(m_snap->cpuTotalPercent)},
            {maci18n::Pick(lang, L"Base Speed", L"Fr\u00e9quence de base", L"\u57fa\u51c6\u9891\u7387"), freqStr},
            {maci18n::Pick(lang, L"Logical Processors", L"Processeurs logiques", L"\u903b\u8f91\u5904\u7406\u5668"), std::to_wstring(m_snap->logicalCores)},
            {maci18n::Pick(lang, L"Processes / Threads", L"Processus / Threads", L"\u8fdb\u7a0b / \u7ebf\u7a0b"), std::to_wstring(m_snap->processCount) + L" / " + std::to_wstring(m_snap->threadCount)},
            {maci18n::Pick(lang, L"Handles", L"Handles", L"\u53e5\u67c4\u6570"), std::to_wstring(m_snap->handleCount)},
            {maci18n::Pick(lang, L"Uptime", L"Dur\u00e9e d'activit\u00e9", L"\u8fd0\u884c\u65f6\u95f4"), FormatUptimeZh(m_snap->uptimeSeconds, lang)},
        }, 3, pTop);
    } else if (m_perfCategory == PerfCategory::Memory) {
        // Segmented physical memory composition bar
        const float barH = 14.0f;
        D2D1_RECT_F bar = D2D1::RectF(pLeft, pTop, pRight, pTop + barH);
        brush->SetColor(macui::kSurfaceD2D());
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(bar, 7.0f, 7.0f), brush);
        if (m_snap->ramTotalBytes > 0) {
            float fullW = pRight - pLeft;
            float usedW = fullW * static_cast<float>(
                static_cast<double>(m_snap->ramUsedBytes) / m_snap->ramTotalBytes);
            brush->SetColor(macui::kMemGreenD2D());
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pLeft, pTop, pLeft + std::max(8.0f, usedW), pTop + barH),
                                                         7.0f, 7.0f), brush);
        }
        pTop += barH + 14.0f;

        drawMetricGrid({
            {maci18n::Pick(lang, L"In use", L"Utilis\u00e9e", L"\u4f7f\u7528\u4e2d"), macui::FormatBytesZh(m_snap->ramUsedBytes)},
            {maci18n::Pick(lang, L"Available", L"Disponible", L"\u53ef\u7528\u5185\u5b58"), macui::FormatBytesZh(m_snap->ramAvailBytes)},
            {maci18n::Pick(lang, L"Committed", L"Valid\u00e9e", L"\u5df2\u63d0\u4ea4"), macui::FormatBytesZh(m_snap->ramCommitBytes) + L" / " + macui::FormatBytesZh(m_snap->ramCommitLimitBytes)},
            {maci18n::Pick(lang, L"Cached", L"Mise en cache", L"\u5df2\u7f13\u5b58"), macui::FormatBytesZh(m_snap->ramCachedBytes)},
            {maci18n::Pick(lang, L"Paged pool", L"R\u00e9serve pagin\u00e9e", L"\u5206\u9875\u7f13\u51b2\u6c60"), macui::FormatBytesZh(m_snap->ramPagedPoolBytes)},
            {maci18n::Pick(lang, L"Non-paged pool", L"R\u00e9serve non pagin\u00e9e", L"\u975e\u5206\u9875\u7f13\u51b2\u6c60"), macui::FormatBytesZh(m_snap->ramNonPagedPoolBytes)},
        }, 3, pTop);
    } else if (m_perfCategory == PerfCategory::Gpu &&
               m_perfGpuIndex >= 0 && m_perfGpuIndex < static_cast<int>(m_snap->gpus.size())) {
        const auto& g = m_snap->gpus[m_perfGpuIndex];
        auto drawMemBar = [&](PCWSTR lbl, uint64_t used, uint64_t total, float y) {
            std::wstring txt = std::wstring(lbl) + L":  " + macui::FormatBytesZh(used) + L" / " + macui::FormatBytesZh(total);
            brush->SetColor(macui::kTextSecondaryD2D());
            m_rt->DrawTextW(txt.c_str(), static_cast<UINT32>(txt.size()), m_fontUi12.Get(),
                            D2D1::RectF(pLeft, y, pRight, y + 18.0f), brush);
            D2D1_RECT_F tr = D2D1::RectF(pLeft, y + 22.0f, pRight, y + 32.0f);
            brush->SetColor(macui::kSurfaceD2D());
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 5.0f, 5.0f), brush);
            if (total > 0 && used > 0) {
                float r = std::clamp(static_cast<float>(static_cast<double>(used) / total), 0.0f, 1.0f);
                D2D1_RECT_F fr = D2D1::RectF(pLeft, tr.top, pLeft + std::max(6.0f, (pRight - pLeft) * r), tr.bottom);
                brush->SetColor(mainColor);
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(fr, 5.0f, 5.0f), brush);
            }
        };
        drawMemBar(maci18n::Pick(lang, L"Dedicated GPU Memory (VRAM)", L"M\u00e9moire GPU d\u00e9di\u00e9e (VRAM)", L"\u4e13\u7528 GPU \u5185\u5b58 (VRAM)"), g.vramUsedBytes, g.vramTotalBytes, pTop);
        pTop += 42.0f;
        drawMemBar(maci18n::Pick(lang, L"Shared GPU Memory", L"M\u00e9moire GPU partag\u00e9e", L"\u5171\u4eab GPU \u5185\u5b58"), g.sharedUsedBytes, g.sharedTotalBytes, pTop);
        pTop += 44.0f;

        drawMetricGrid({
            {maci18n::Pick(lang, L"3D Engine", L"Moteur 3D", L"3D \u5f15\u64ce"), FormatPct1(g.util3D)},
            {maci18n::Pick(lang, L"Copy Engine", L"Moteur de copie", L"\u590d\u5236\u5f15\u64ce"), FormatPct1(g.utilCopy)},
            {maci18n::Pick(lang, L"Video Encode/Decode", L"Encodage/D\u00e9codage vid\u00e9o", L"\u89c6\u9891\u7f16\u89e3\u7801"), FormatPct1(g.utilVideo)},
        }, 3, pTop);
    } else if (m_perfCategory == PerfCategory::Disk) {
        drawMetricGrid({
            {maci18n::Pick(lang, L"Active time", L"Temps d'activit\u00e9", L"\u6d3b\u52a8\u65f6\u95f4"), FormatPct1(m_snap->diskActivePercent)},
            {maci18n::Pick(lang, L"Read speed", L"Vitesse de lecture", L"\u8bfb\u53d6\u901f\u5ea6"), macui::FormatRateZh(m_snap->diskReadBps)},
            {maci18n::Pick(lang, L"Write speed", L"Vitesse d'\u00e9criture", L"\u5199\u5165\u901f\u5ea6"), macui::FormatRateZh(m_snap->diskWriteBps)},
        }, 3, pTop);
    } else {
        std::wstring linkStr = m_snap->netLinkMbps > 0
            ? (std::to_wstring(m_snap->netLinkMbps) + L" Mbps") : L"-";
        drawMetricGrid({
            {maci18n::Pick(lang, L"Receive speed", L"R\u00e9ception", L"\u63a5\u6536\u901f\u5ea6"), FormatMbps(m_snap->netRecvBps)},
            {maci18n::Pick(lang, L"Send speed", L"Envoi", L"\u53d1\u9001\u901f\u5ea6"), FormatMbps(m_snap->netSendBps)},
            {maci18n::Pick(lang, L"Link speed", L"Vitesse de liaison", L"\u94fe\u8def\u901f\u5ea6"), linkStr},
        }, 3, pTop);
    }
}

void MacMonitorWindow::RebuildFilteredProcesses() {
    if (!m_snap) return;

    // Remember previously focused PID before updating index vector
    int selRow = m_procTable ? m_procTable->SelectedRow() : -1;
    if (selRow >= 0 && selRow < static_cast<int>(m_procIndices.size())) {
        m_selectedPid = m_snap->processes[m_procIndices[selRow]].pid;
    }

    std::wstring qLow = ToLower(m_searchQuery);
    std::vector<int> filtered;
    filtered.reserve(m_snap->processes.size());
    for (int i = 0; i < static_cast<int>(m_snap->processes.size()); i++) {
        const auto& p = m_snap->processes[i];
        if (!qLow.empty()) {
            bool matchName = ToLower(p.name).find(qLow) != std::wstring::npos;
            bool matchPid = std::to_wstring(p.pid).find(qLow) != std::wstring::npos;
            if (!matchName && !matchPid) continue;
        }
        filtered.push_back(i);
    }

    const int col = m_sortCol;
    const bool asc = m_sortAsc;
    std::sort(filtered.begin(), filtered.end(), [&](int ia, int ib) {
        const auto& a = m_snap->processes[ia];
        const auto& b = m_snap->processes[ib];
        int cmp = 0;
        switch (col) {
            case 0: cmp = _wcsicmp(a.name.c_str(), b.name.c_str()); break;
            case 1: cmp = (a.pid < b.pid ? -1 : (a.pid > b.pid ? 1 : 0)); break;
            case 2: cmp = (a.cpuPercent < b.cpuPercent ? -1 : (a.cpuPercent > b.cpuPercent ? 1 : 0)); break;
            case 3: cmp = (a.workingSetPrivateBytes < b.workingSetPrivateBytes ? -1 : (a.workingSetPrivateBytes > b.workingSetPrivateBytes ? 1 : 0)); break;
            case 4: cmp = (a.gpuPercent < b.gpuPercent ? -1 : (a.gpuPercent > b.gpuPercent ? 1 : 0)); break;
            case 5: cmp = (a.diskBytesPerSec < b.diskBytesPerSec ? -1 : (a.diskBytesPerSec > b.diskBytesPerSec ? 1 : 0)); break;
            case 6: cmp = (a.threadCount < b.threadCount ? -1 : (a.threadCount > b.threadCount ? 1 : 0)); break;
        }
        if (cmp == 0) cmp = (a.pid < b.pid ? -1 : (a.pid > b.pid ? 1 : 0));
        return asc ? (cmp < 0) : (cmp > 0);
    });

    m_procIndices = std::move(filtered);
    if (m_procTable) {
        if (m_selectedPid != 0) {
            int newRow = -1;
            for (int r = 0; r < static_cast<int>(m_procIndices.size()); r++) {
                if (m_snap->processes[m_procIndices[r]].pid == m_selectedPid) {
                    newRow = r;
                    break;
                }
            }
            m_procTable->SetSelectedRow(newRow, false);
        }
        m_procTable->RefreshData(false);
    }
}

void MacMonitorWindow::RefreshStartupList() {
    m_startupItems = EnumerateStartupItems();
    if (m_startupTable) m_startupTable->RefreshData(false);
    Render();
}

void MacMonitorWindow::ToggleSelectedStartup() {
    int row = m_startupTable ? m_startupTable->SelectedRow() : -1;
    if (row < 0 || row >= static_cast<int>(m_startupItems.size())) return;
    DWORD err = ERROR_SUCCESS;
    bool nextState = !m_startupItems[row].enabled;
    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (SetStartupItemEnabled(m_startupItems[row], nextState, &err)) {
        m_statusBanner = std::wstring(maci18n::Pick(
            lang, L"Updated startup item: ", L"D\u00e9marrage mis \u00e0 jour : ", L"\u5df2\u66f4\u65b0\u542f\u52a8\u9879\u72b6\u6001: ")) +
            m_startupItems[row].name;
        RefreshStartupList();
        if (m_startupTable) m_startupTable->SetSelectedRow(row, true);
    } else if (err == ERROR_ACCESS_DENIED) {
        m_statusBanner = maci18n::Pick(
            lang,
            L"Administrator privileges required to modify system startup items",
            L"Droits administrateur requis pour modifier cet \u00e9l\u00e9ment syst\u00e8me",
            L"\u4fee\u6539\u7cfb\u7edf\u7ea7\u542f\u52a8\u9879\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650");
        Render();
    }
}

void MacMonitorWindow::OpenSelectedStartupLocation() {
    int row = m_startupTable ? m_startupTable->SelectedRow() : -1;
    if (row < 0 || row >= static_cast<int>(m_startupItems.size())) return;
    OpenProcessFileLocation(m_startupItems[row].exePath);
}

const ProcessRow* MacMonitorWindow::SelectedProcess() const {
    if (!m_snap || !m_procTable) return nullptr;
    int row = m_procTable->SelectedRow();
    if (row < 0 || row >= static_cast<int>(m_procIndices.size())) return nullptr;
    int idx = m_procIndices[row];
    if (idx < 0 || idx >= static_cast<int>(m_snap->processes.size())) return nullptr;
    return &m_snap->processes[idx];
}

void MacMonitorWindow::EndSelectedProcess(bool tree) {
    const ProcessRow* p = SelectedProcess();
    if (!p || p->pid <= 4) return;
    DWORD err = ERROR_SUCCESS;
    bool ok = tree
        ? TerminateProcessTree(p->pid, m_snap->processes, &err)
        : TerminateProcessByPid(p->pid, &err);
    if (!ok && err == ERROR_ACCESS_DENIED) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        MessageBoxW(m_hwnd,
                    maci18n::Pick(
                        lang,
                        L"Unable to end this system or protected process. Try running Activity Monitor as administrator.",
                        L"Impossible de terminer ce processus syst\u00e8me ou prot\u00e9g\u00e9. Essayez en tant qu'administrateur.",
                        L"\u65e0\u6cd5\u7ed3\u675f\u8be5\u7cfb\u7edf/\u53d7\u4fdd\u62a4\u8fdb\u7a0b\uff0c\u53ef\u5c1d\u8bd5\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\u3002"),
                    maci18n::Pick(lang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668"),
                    MB_OK | MB_ICONWARNING);
    }
}

void MacMonitorWindow::OpenSelectedProcessLocation() {
    if (const ProcessRow* p = SelectedProcess()) {
        OpenProcessFileLocation(p->exePath);
    }
}

void MacMonitorWindow::OpenNewTask() {
    m_runDialog.Show();
}

void MacMonitorWindow::RestartSelectedProcessAdmin() {
    if (const ProcessRow* p = SelectedProcess()) {
        RestartProcessAsAdmin(p->exePath);
    }
}

void MacMonitorWindow::CopySelectedProcessPath() {
    if (const ProcessRow* p = SelectedProcess()) {
        CopyTextToClipboard(m_hwnd, !p->exePath.empty() ? p->exePath : p->name);
    }
}

void MacMonitorWindow::ShowSelectedProcessProperties() {
    if (const ProcessRow* p = SelectedProcess()) {
        ShowFilePropertiesDialog(m_hwnd, p->exePath);
    }
}

void MacMonitorWindow::ShowProcessContextMenu(POINT screenPt) {
    const ProcessRow* p = SelectedProcess();
    if (!p) return;

    auto makeIconItem = [](int id, PCWSTR label, WCHAR glyph,
                           PCWSTR shortcut = L"", bool enabled = true,
                           bool checked = false, bool isDefault = false,
                           bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDefault = isDefault;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };

    const maci18n::UiLang lang = maci18n::GetUiLang();
    const bool canKill = (p->pid > 4);
    const bool hasPath = !p->exePath.empty();
    macui::SetGlassMenuAccentColor(macui::GetEffectiveAccentRgb(m_theme));

    std::vector<macui::GlassMenuItem> items;
    items.push_back(makeIconItem(
        kCmdEndTask,
        maci18n::Pick(lang, L"End task", L"Fin de t\u00e2che", L"\u7ed3\u675f\u4efb\u52a1"),
        L'\uE711', maci18n::Pick(lang, L"Del", L"Suppr", L"Del"),
        canKill, false, false, true));
    items.push_back(makeIconItem(
        kCmdEndTree,
        maci18n::Pick(lang, L"End process tree", L"Terminer l'arborescence", L"\u7ed3\u675f\u8fdb\u7a0b\u6811"),
        L'\uE8BB', L"", canKill, false, false, true));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(
        kCmdEcoToggle,
        maci18n::Pick(lang, L"Efficiency Mode (EcoQoS)", L"Mode Efficacit\u00e9 (EcoQoS)", L"\u6548\u7387\u6a21\u5f0f (EcoQoS)"),
        L'\uEC0A', L"", canKill, p->efficiencyMode));
    items.push_back(makeIconItem(
        kCmdQuietToggle,
        maci18n::Pick(lang, L"Quiet in background", L"Discret en arri\u00e8re-plan", L"\u540e\u53f0\u9759\u9ed8\u964d\u9891"),
        L'\uE708', L"", canKill, p->isQuietListed));
    items.push_back(makeIconItem(
        kCmdPriorityMenu,
        maci18n::Pick(lang, L"Set priority\u2026", L"D\u00e9finir la priorit\u00e9\u2026", L"\u8bbe\u7f6e\u4f18\u5148\u7ea7\u2026"),
        L'\uE9D9', L"", canKill));
    items.push_back(makeIconItem(
        kCmdAffinityMenu,
        maci18n::Pick(lang, L"Set affinity\u2026", L"D\u00e9finir l'affinit\u00e9\u2026", L"\u8bbe\u7f6e\u76f8\u5173\u6027\u2026"),
        L'\uE950', L"", canKill));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(
        kCmdOpenLoc,
        maci18n::Pick(lang, L"Open file location", L"Ouvrir l'emplacement du fichier", L"\u6253\u5f00\u6587\u4ef6\u4f4d\u7f6e"),
        L'\uED25', L"", hasPath));
    items.push_back(makeIconItem(
        kCmdCopyPath,
        maci18n::Pick(lang, L"Copy path", L"Copier le chemin", L"\u590d\u5236\u8def\u5f84"),
        L'\uE71B', L"", true));
    items.push_back(makeIconItem(
        kCmdRestartAdmin,
        maci18n::Pick(lang, L"Run as administrator", L"Ex\u00e9cuter en tant qu'administrateur", L"\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u542f\u52a8"),
        L'\uE83D', L"", hasPath));
    items.push_back(makeIconItem(
        kCmdProperties,
        maci18n::Pick(lang, L"Properties", L"Propri\u00e9t\u00e9s", L"\u5c5e\u6027"),
        L'\uE946', L"", hasPath));

    const uint32_t targetPid = p->pid;
    const std::wstring targetName = p->name;
    const bool wasEco = p->efficiencyMode;
    const DWORD curPrio = p->priorityClass;

    int cmd = macui::ShowMacGlassMenu(m_hwnd, screenPt, items);

    switch (cmd) {
        case kCmdEndTask: EndSelectedProcess(false); break;
        case kCmdEndTree: EndSelectedProcess(true); break;
        case kCmdEcoToggle: {
            DWORD err = ERROR_SUCCESS;
            if (!SetProcessEfficiencyMode(targetPid, !wasEco, &err) && err == ERROR_ACCESS_DENIED) {
                MessageBoxW(m_hwnd,
                            maci18n::Pick(lang, L"Administrator privileges required.",
                                          L"Droits administrateur requis.",
                                          L"\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650\u3002"),
                            maci18n::Pick(lang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668"),
                            MB_OK | MB_ICONWARNING);
            } else {
                m_sampler.RequestImmediateRefresh();
            }
            break;
        }
        case kCmdQuietToggle:
            m_sampler.ToggleProcessQuietListed(targetName);
            break;
        case kCmdPriorityMenu: {
            struct PrioOpt { int id; DWORD cls; PCWSTR en; PCWSTR fr; PCWSTR zh; };
            static const PrioOpt kPrios[] = {
                {1, REALTIME_PRIORITY_CLASS, L"Realtime", L"Temps r\u00e9el", L"\u5b9e\u65f6"},
                {2, HIGH_PRIORITY_CLASS, L"High", L"Haute", L"\u9ad8"},
                {3, ABOVE_NORMAL_PRIORITY_CLASS, L"Above normal", L"Sup\u00e9rieure \u00e0 la normale", L"\u9ad8\u4e8e\u6b63\u5e38"},
                {4, NORMAL_PRIORITY_CLASS, L"Normal", L"Normale", L"\u6b63\u5e38"},
                {5, BELOW_NORMAL_PRIORITY_CLASS, L"Below normal", L"Inf\u00e9rieure \u00e0 la normale", L"\u4f4e\u4e8e\u6b63\u5e38"},
                {6, IDLE_PRIORITY_CLASS, L"Low", L"Basse", L"\u4f4e"},
            };
            std::vector<macui::GlassMenuItem> pm;
            for (const auto& po : kPrios) {
                pm.push_back(makeIconItem(po.id, maci18n::Pick(lang, po.en, po.fr, po.zh),
                                          L'\uE915', L"", true, curPrio == po.cls));
            }
            int pc = macui::ShowMacGlassMenu(m_hwnd, screenPt, pm);
            for (const auto& po : kPrios) {
                if (po.id == pc) {
                    DWORD err = ERROR_SUCCESS;
                    if (!SetProcessPriorityByPid(targetPid, po.cls, &err) && err == ERROR_ACCESS_DENIED) {
                        MessageBoxW(m_hwnd,
                                    maci18n::Pick(lang, L"Administrator privileges required.",
                                                  L"Droits administrateur requis.",
                                                  L"\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650\u3002"),
                                    maci18n::Pick(lang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668"),
                                    MB_OK | MB_ICONWARNING);
                    } else {
                        m_sampler.RequestImmediateRefresh();
                    }
                    break;
                }
            }
            break;
        }
        case kCmdAffinityMenu: {
            DWORD_PTR procMask = 0, sysMask = 0;
            if (!GetProcessAffinityByPid(targetPid, procMask, sysMask) || sysMask == 0) break;
            std::vector<macui::GlassMenuItem> am;
            am.push_back(makeIconItem(1, maci18n::Pick(lang, L"All cores", L"Tous les c\u0153urs", L"\u5168\u90e8\u6838\u5fc3"),
                                      L'\uE950', L"", true, procMask == sysMask));
            DWORD_PTR pMask = 0, eMask = 0;
            if (m_snap && m_snap->isHybridCpu) {
                for (size_t c = 0; c < m_snap->coreClasses.size() && c < 64; c++) {
                    if (m_snap->coreClasses[c] == 1) pMask |= (DWORD_PTR{1} << c);
                    else if (m_snap->coreClasses[c] >= 2) eMask |= (DWORD_PTR{1} << c);
                }
                pMask &= sysMask;
                eMask &= sysMask;
                if (pMask) {
                    am.push_back(makeIconItem(2, maci18n::Pick(lang, L"P-Cores only", L"C\u0153urs P uniquement", L"\u4ec5 P \u6838"),
                                              L'\uE945', L"", true, procMask == pMask));
                }
                if (eMask) {
                    am.push_back(makeIconItem(3, maci18n::Pick(lang, L"E-Cores only", L"C\u0153urs E uniquement", L"\u4ec5 E \u6838"),
                                              L'\uEC0A', L"", true, procMask == eMask));
                }
            }
            am.push_back({0, L"", L"", true});
            std::vector<std::wstring> coreLabels;
            coreLabels.reserve(32);
            for (int c = 0; c < 32; c++) {
                if (!(sysMask & (DWORD_PTR{1} << c))) continue;
                std::wstring lbl = L"CPU " + std::to_wstring(c);
                if (m_snap && c < static_cast<int>(m_snap->coreClasses.size())) {
                    if (m_snap->coreClasses[c] == 1) lbl += L" (P)";
                    else if (m_snap->coreClasses[c] == 3) lbl += L" (LP-E)";
                    else if (m_snap->coreClasses[c] == 2) lbl += L" (E)";
                }
                coreLabels.push_back(std::move(lbl));
                am.push_back(makeIconItem(100 + c, coreLabels.back().c_str(), L'\uE950', L"", true,
                                          (procMask & (DWORD_PTR{1} << c)) != 0));
            }
            int ac = macui::ShowMacGlassMenu(m_hwnd, screenPt, am);
            DWORD_PTR nextMask = 0;
            if (ac == 1) nextMask = sysMask;
            else if (ac == 2 && pMask) nextMask = pMask;
            else if (ac == 3 && eMask) nextMask = eMask;
            else if (ac >= 100 && ac < 132) {
                DWORD_PTR bit = DWORD_PTR{1} << (ac - 100);
                nextMask = procMask ^ bit;
                if (nextMask == 0) nextMask = bit;
            }
            if (nextMask != 0) {
                SetProcessAffinityByPid(targetPid, nextMask, nullptr);
            }
            break;
        }
        case kCmdOpenLoc: OpenSelectedProcessLocation(); break;
        case kCmdCopyPath: CopySelectedProcessPath(); break;
        case kCmdRestartAdmin: RestartSelectedProcessAdmin(); break;
        case kCmdProperties: ShowSelectedProcessProperties(); break;
    }
}

MacMonitorWindow::Hit MacMonitorWindow::HitTest(float dipX, float dipY) const {
    if (dipY < kTitlebarH) {
        int tl = macui::HitTestWindowButtons(dipX, dipY, 24.0f, m_theme.windowBtnStyle, m_theme.windowBtnOrder);
        if (tl == 0) return {HitKind::TrafficClose, 0};
        if (tl == 1) return {HitKind::TrafficMin, 1};
        if (tl == 2) return {HitKind::TrafficMax, 2};
        if (PointInRect(m_segProcRect, dipX, dipY)) return {HitKind::TabProcesses, 0};
        if (PointInRect(m_segPerfRect, dipX, dipY)) return {HitKind::TabPerformance, 1};
        if (PointInRect(m_segStartRect, dipX, dipY)) return {HitKind::TabStartup, 2};
        if (PointInRect(m_themeBtnRect, dipX, dipY)) return {HitKind::ThemePicker, 0};
        if (PointInRect(m_taskmgrRect, dipX, dipY)) return {HitKind::TaskmgrFallback, 0};
        return {};
    }

    if (m_tab == MonitorTab::Performance) {
        for (int i = 0; i < static_cast<int>(m_perfCards.size()); i++) {
            if (PointInRect(m_perfCards[i].rect, dipX, dipY)) {
                return {HitKind::PerfNavCard, i};
            }
        }
        return {};
    }

    if (m_tab == MonitorTab::Processes) {
        if (m_quietBtnRect.left > m_searchRect.right + 12.0f && PointInRect(m_quietBtnRect, dipX, dipY)) {
            return {HitKind::ProcQuietToggle, 0};
        }
        if (PointInRect(m_procEndRect, dipX, dipY)) return {HitKind::ProcEndTask, 0};
        if (PointInRect(m_procLocRect, dipX, dipY)) return {HitKind::ProcOpenLocation, 0};
        if (PointInRect(m_procNewTaskRect, dipX, dipY)) return {HitKind::ProcNewTask, 0};
    } else if (m_tab == MonitorTab::Startup) {
        if (PointInRect(m_startToggleRect, dipX, dipY)) return {HitKind::StartupToggle, 0};
        if (PointInRect(m_startLocRect, dipX, dipY)) return {HitKind::StartupOpenLoc, 0};
        if (PointInRect(m_startRefreshRect, dipX, dipY)) return {HitKind::StartupRefresh, 0};
    }
    return {};
}

bool MacMonitorWindow::HandleAccelerator(const MSG& msg) {
    if (!m_hwnd) return false;
    if (msg.hwnd != m_hwnd && !IsChild(m_hwnd, msg.hwnd)) return false;
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) return false;

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const WPARAM vk = msg.wParam;

    if (ctrl && vk == 'F' && m_tab == MonitorTab::Processes && m_searchEdit) {
        SetFocus(m_searchEdit);
        SendMessageW(m_searchEdit, EM_SETSEL, 0, -1);
        return true;
    }
    if (ctrl && vk == 'N' && m_tab == MonitorTab::Processes) {
        OpenNewTask();
        return true;
    }
    if (ctrl && vk == '1') { SwitchTab(MonitorTab::Processes); return true; }
    if (ctrl && vk == '2') { SwitchTab(MonitorTab::Performance); return true; }
    if (ctrl && vk == '3') { SwitchTab(MonitorTab::Startup); return true; }
    if (vk == VK_DELETE && m_tab == MonitorTab::Processes && m_procTable && GetFocus() == m_procTable->Hwnd()) {
        EndSelectedProcess(false);
        return true;
    }
    if (vk == VK_F5 && m_tab == MonitorTab::Startup) {
        RefreshStartupList();
        return true;
    }
    return false;
}

LRESULT CALLBACK MacMonitorWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MacMonitorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MacMonitorWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT MacMonitorWindow::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (macui::HandleGlassExposeMessage(m_hwnd, msg, wParam)) return 0;
    if (macui::HandleOpenAnimUncloakMessage(m_hwnd, msg, wParam)) {
        UpdateLiquidGlassMargins(true);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (m_hyperGlass.IsAttached()) {
            m_hyperGlass.RevealNow();
            m_hyperGlass.RenderNow();
        }
        Render();
        return 0;
    }
    if (msg == hyperglass::HyperGlassHost::ReadyMessage()) {
        if (m_hyperGlass.IsAttached()) {
            m_hyperGlass.UpdateBounds();
            Render();
        }
        return 0;
    }
    if (msg == macui::GetGradientThemeChangedMessage()) {
        ApplyTheme(macui::LoadGradientTheme());
        return 0;
    }
    if (msg == maci18n::GetLangChangedMessage()) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        {
            PCWSTR appLbl = maci18n::Pick(lang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668");
            PCWSTR tabLbl = (m_tab == MonitorTab::Performance)
                ? maci18n::Pick(lang, L"Performance", L"Performances", L"\u6027\u80fd")
                : (m_tab == MonitorTab::Startup
                    ? maci18n::Pick(lang, L"Startup", L"D\u00e9marrage", L"\u542f\u52a8\u9879")
                    : maci18n::Pick(lang, L"Processes", L"Processus", L"\u8fdb\u7a0b"));
            std::wstring title = std::wstring(appLbl) + L" \u2014 " + tabLbl;
            if (title != m_lastWindowTitle) {
                m_lastWindowTitle = title;
                SetWindowTextW(m_hwnd, title.c_str());
            }
        }
        if (m_searchEdit) {
            macui::SetSearchCue(m_searchEdit, m_theme.backdropMode >= 2, SearchPlaceholder());

        }
        if (m_procTable) {
            m_procTable->UpdateColumnTitles({
                maci18n::Pick(lang, L"Process Name", L"Nom du processus", L"\u8fdb\u7a0b\u540d\u79f0"),
                L"PID",
                L"CPU",
                maci18n::Pick(lang, L"Memory (Private)", L"M\u00e9moire (priv\u00e9e)", L"\u5185\u5b58 (\u4e13\u7528)"),
                L"GPU",
                maci18n::Pick(lang, L"Disk", L"Disque", L"\u78c1\u76d8"),
                maci18n::Pick(lang, L"Threads", L"Threads", L"\u7ebf\u7a0b"),
            });
        }
        if (m_startupTable) {
            m_startupTable->UpdateColumnTitles({
                maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"),
                maci18n::Pick(lang, L"Status", L"\u00c9tat", L"\u72b6\u6001"),
                maci18n::Pick(lang, L"Scope", L"Port\u00e9e", L"\u8303\u56f4"),
                maci18n::Pick(lang, L"Command Line", L"Ligne de commande", L"\u547d\u4ee4\u884c"),
            });
        }
        RefreshStartupList();
        Render();
        return 0;
    }
    if (macui::ForwardToKeyedEdit(m_hwnd, m_searchEdit, msg, wParam, lParam)) return msg == WM_SETCURSOR;
    switch (msg) {
        case WM_NCLBUTTONDBLCLK:
            if (wParam == HTCAPTION) {
                ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;
        case WM_NCCALCSIZE: {
            LRESULT out = 0;
            if (macui::HandleBorderlessNcCalcSize(m_hwnd, wParam, lParam, &out)) return out;
            break;
        }
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT wr{};
            GetWindowRect(m_hwnd, &wr);
            if (!IsZoomed(m_hwnd)) {
                const int b = macui::DipToPx(7.0f, m_dpiScale);
                bool left = pt.x < wr.left + b;
                bool right = pt.x >= wr.right - b;
                bool top = pt.y < wr.top + b;
                bool bot = pt.y >= wr.bottom - b;
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bot && left) return HTBOTTOMLEFT;
                if (bot && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bot) return HTBOTTOM;
            }
            ScreenToClient(m_hwnd, &pt);
            float dipX = macui::PxToDip(pt.x, m_dpiScale);
            float dipY = macui::PxToDip(pt.y, m_dpiScale);
            if (dipY < kTitlebarH) {
                if (HitTest(dipX, dipY).kind == HitKind::None) return HTCAPTION;
            }
            if (m_tab == MonitorTab::Performance && dipX <= kRailW && dipY >= kTitlebarH) {
                if (HitTest(dipX, dipY).kind == HitKind::None) return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_NCACTIVATE: {
            if (IsIconic(m_hwnd)) break;
            m_active = (wParam != FALSE);
            // Pass lParam = -1 so DWM updates active Acrylic state without painting a classic white NC bar.
            LRESULT res = DefWindowProcW(m_hwnd, msg, wParam, static_cast<LPARAM>(-1));
            Render();
            return res;
        }
        case WM_NCPAINT:
            return 0;
        case WM_ACTIVATE:
            m_active = (LOWORD(wParam) != WA_INACTIVE);
            if (m_hyperGlass.IsAttached()) {
                m_hyperGlass.SetCare(m_active ? hyperglass::GlassCare::Front
                    : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind));
                m_hyperGlass.UpdateBounds();
            }
            Render();
            return 0;
        case WM_WINDOWPOSCHANGED:
            macui::RepaintOnMonitorChange(m_hwnd, m_paintMonitor);
            if (m_hyperGlass.IsAttached()) m_hyperGlass.UpdateBounds();
            break;
        case WM_SETTINGCHANGE:
        case WM_POWERBROADCAST: {
            const bool isSettingRefresh = (msg == WM_SETTINGCHANGE) &&
                (lParam == 0 ||
                 _wcsicmp(reinterpret_cast<PCWSTR>(lParam), L"ImmersiveColorSet") == 0 ||
                 wParam == SPI_SETHIGHCONTRAST);
            const bool isPowerRefresh = (msg == WM_POWERBROADCAST) && (wParam == PBT_APMPOWERSTATUSCHANGE);
            if ((isSettingRefresh || isPowerRefresh) && m_theme.backdropMode == 1) {
                UpdateLiquidGlassMargins(true);
                Render();
            }
            break;
        }
        case WM_GETMINMAXINFO:
            macui::ApplyMinTrackDip(m_hwnd, lParam, 640.0f, 560.0f);
            return 0;
        case WM_DPICHANGED: {
            m_dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
            DiscardD2D();
            if (m_procTable) m_procTable->SetDpiScale(m_dpiScale);
            if (m_startupTable) m_startupTable->SetDpiScale(m_dpiScale);
            UpdateLiquidGlassMargins();
            const auto* prc = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(m_hwnd, nullptr, prc->left, prc->top,
                         prc->right - prc->left, prc->bottom - prc->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            RebuildEditFont();
            LayoutChildren();
            ApplyTheme(m_theme);  // glass corner radius is in px; also repaints
            return 0;
        }
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                m_sampler.SetMinimized(true);
                if (m_hyperGlass.IsAttached()) m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
                SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                return 0;
            }
            m_sampler.SetMinimized(false);
            if (m_hyperGlass.IsAttached()) {
                m_hyperGlass.SetCare(m_active ? hyperglass::GlassCare::Front
                    : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind));
                m_hyperGlass.UpdateBounds();
            }
            LayoutChildren();
            Render();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Render(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, macui::kTextPrimaryRef);
            SetBkColor(hdc, macui::GetThemeSurfacePalette(m_theme).surface);
            return reinterpret_cast<LRESULT>(m_editBgBrush);
        }
        case WM_ENTERSIZEMOVE:
            m_inSizeMove = true;
            return 0;
        case WM_EXITSIZEMOVE:
            m_inSizeMove = false;
            if (m_pendingSnapRefresh) {
                m_pendingSnapRefresh = false;
                if (m_tab == MonitorTab::Processes) RebuildFilteredProcesses();
                Render();
            }
            return 0;
        case WM_APP_SNAPSHOT_READY: {
            m_snap = m_sampler.Latest();
            if (IsIconic(m_hwnd)) return 0;
            const bool scrolling = (m_tab == MonitorTab::Processes) && m_procTable &&
                (m_procTable->IsDraggingScrollbar() || (GetTickCount64() - m_procTable->LastWheelTick() < 250));
            if (m_inSizeMove || scrolling) {
                m_pendingSnapRefresh = true;
                if (!m_inSizeMove && (!m_procTable || !m_procTable->IsDraggingScrollbar())) {
                    SetTimer(m_hwnd, kScrollFlushTimerId, 280, nullptr);
                }
                return 0;
            }
            KillTimer(m_hwnd, kScrollFlushTimerId);
            m_pendingSnapRefresh = false;
            if (m_tab == MonitorTab::Processes) {
                RebuildFilteredProcesses();
            }
            Render();
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            Hit h = HitTest(dipX, dipY);
            SetCursor(LoadCursorW(nullptr, h.kind != HitKind::None ? IDC_HAND : IDC_ARROW));
            float newTarget = macui::IsOverWindowButtonsGroup(dipX, dipY, 24.0f, m_theme.windowBtnStyle) ? 1.0f : 0.0f;
            int hovAct = (h.kind == HitKind::TrafficClose) ? 0
                : (h.kind == HitKind::TrafficMin ? 1
                : (h.kind == HitKind::TrafficMax ? 2 : -1));
            bool needBtnAnim = false;
            if (m_theme.windowBtnStyle == 1) {
                for (int i = 0; i < 3; i++) {
                    float bt = (i == hovAct) ? 1.0f : 0.0f;
                    if (std::fabs(bt - m_winBtnHover[i]) > 0.005f) {
                        needBtnAnim = true;
                        break;
                    }
                }
            }
            if (newTarget != m_tlHoverTarget || needBtnAnim) {
                m_tlHoverTarget = newTarget;
                SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            }
            if (h != m_hoverHit) {
                m_hoverHit = h;
                Render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            m_tlHoverTarget = 0.0f;
            SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            if (m_hoverHit.kind != HitKind::None) {
                m_hoverHit = {};
                Render();
            }
            return 0;
        case WM_TIMER:
            if (wParam == kAnimTimerId) {
                bool anyActive = false;
                float diff = m_tlHoverTarget - m_tlHoverAnim;
                if (std::fabs(diff) <= 0.04f) {
                    m_tlHoverAnim = m_tlHoverTarget;
                } else {
                    m_tlHoverAnim += diff * 0.28f;
                    anyActive = true;
                }
                int hovAct = (m_hoverHit.kind == HitKind::TrafficClose) ? 0
                    : (m_hoverHit.kind == HitKind::TrafficMin ? 1
                    : (m_hoverHit.kind == HitKind::TrafficMax ? 2 : -1));
                for (int i = 0; i < 3; i++) {
                    float t = (i == hovAct) ? 1.0f : 0.0f;
                    float bd = t - m_winBtnHover[i];
                    if (std::fabs(bd) <= 0.008f) {
                        m_winBtnHover[i] = t;
                    } else {
                        m_winBtnHover[i] += bd * (bd > 0.0f ? 0.26f : 0.18f);
                        anyActive = true;
                    }
                }
                if (!anyActive) {
                    KillTimer(m_hwnd, kAnimTimerId);
                }
                Render();
            } else if (wParam == kScrollFlushTimerId) {
                KillTimer(m_hwnd, kScrollFlushTimerId);
                if (m_pendingSnapRefresh && !m_inSizeMove && (!m_procTable || !m_procTable->IsDraggingScrollbar())) {
                    if (m_procTable && GetTickCount64() - m_procTable->LastWheelTick() < 220) {
                        SetTimer(m_hwnd, kScrollFlushTimerId, 240, nullptr);
                    } else {
                        m_pendingSnapRefresh = false;
                        if (m_tab == MonitorTab::Processes) RebuildFilteredProcesses();
                        Render();
                    }
                }
            }
            return 0;
        case WM_LBUTTONUP: {
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            Hit h = HitTest(dipX, dipY);
            switch (h.kind) {
                case HitKind::TrafficClose: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); break;
                case HitKind::TrafficMin: ShowWindow(m_hwnd, SW_MINIMIZE); break;
                case HitKind::TrafficMax: ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); break;
                case HitKind::TabProcesses: SwitchTab(MonitorTab::Processes); break;
                case HitKind::TabPerformance: SwitchTab(MonitorTab::Performance); break;
                case HitKind::TabStartup: SwitchTab(MonitorTab::Startup); break;
                case HitKind::ThemePicker:
                    macui::ShowGradientThemePicker(m_hwnd, [this](const macui::GradientTheme& t) {
                        ApplyTheme(t);
                    });
                    break;
                case HitKind::TaskmgrFallback:
                    ShellExecuteW(nullptr, L"open", L"Taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                case HitKind::ProcEndTask: EndSelectedProcess(false); break;
                case HitKind::ProcOpenLocation: OpenSelectedProcessLocation(); break;
                case HitKind::ProcNewTask: OpenNewTask(); break;
                case HitKind::ProcQuietToggle:
                    m_sampler.SetQuietBackgroundEnabled(!m_sampler.IsQuietBackgroundEnabled());
                    Render();
                    break;
                case HitKind::PerfNavCard:
                    if (h.index >= 0 && h.index < static_cast<int>(m_perfCards.size())) {
                        m_perfCategory = m_perfCards[h.index].category;
                        m_perfGpuIndex = m_perfCards[h.index].gpuIndex;
                        Render();
                    }
                    break;
                case HitKind::StartupToggle: ToggleSelectedStartup(); break;
                case HitKind::StartupOpenLoc: OpenSelectedStartupLocation(); break;
                case HitKind::StartupRefresh: RefreshStartupList(); break;
                default: break;
            }
            return 0;
        }
        case WM_COMMAND:
            if (reinterpret_cast<HWND>(lParam) == m_searchEdit && HIWORD(wParam) == EN_CHANGE) {
                WCHAR buf[128]{};
                GetWindowTextW(m_searchEdit, buf, ARRAYSIZE(buf));
                m_searchQuery = buf;
                RebuildFilteredProcesses();
                Render();
            } else if (reinterpret_cast<HWND>(lParam) == m_searchEdit &&
                       (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
                Render();
            }
            return 0;
        case WM_DESTROY:
            m_procTable.reset();
            m_startupTable.reset();
            m_sampler.Stop();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace monitor
