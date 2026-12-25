#include "finder_window.h"
#include "../mac_glass_menu.h"
#include "../mac_i18n.h"
#include "../shell_context_actions.h"
#include "../usn_index.h"

#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <thread>
#include <unordered_map>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kFinderWndClass = L"MacFinder_MainWindow";
constexpr float kTitlebarH = 40.0f;
constexpr float kToolbarH = 42.0f;
constexpr float kTopChromeH = kTitlebarH + kToolbarH;
constexpr float kSidebarW = 204.0f;
constexpr float kPreviewW = 248.0f;
constexpr float kStatusH = 26.0f;
constexpr float kFrameInset = 8.0f;
constexpr float kCardRadius = 12.0f;
constexpr float kGridZoomDips[] = {64.0f, 80.0f, 96.0f, 120.0f, 152.0f, 192.0f};
constexpr int kGridZoomCount = static_cast<int>(sizeof(kGridZoomDips) / sizeof(kGridZoomDips[0]));

struct DetailsZoomLevel {
    float iconDip;
    float fontDip;
};
constexpr DetailsZoomLevel kDetailsZoomLevels[] = {
    {16.0f, 12.0f},
    {20.0f, 13.0f},
    {26.0f, 14.5f},
    {32.0f, 16.0f},
    {40.0f, 18.0f},
    {48.0f, 20.0f},
};
constexpr int kDetailsZoomCount = static_cast<int>(sizeof(kDetailsZoomLevels) / sizeof(kDetailsZoomLevels[0]));

constexpr UINT_PTR kSearchDebounceTimerId = 1;
constexpr UINT_PTR kAnimTimerId = 2;
constexpr UINT WM_APP_THUMBS_READY = WM_APP + 311;
constexpr UINT WM_APP_PREVIEW_READY = WM_APP + 312;
constexpr UINT WM_APP_START_DRAG_OUT = WM_APP + 313;
constexpr UINT WM_APP_DIR_LOADED = WM_APP + 314;
constexpr UINT WM_APP_FOLDER_SIZE_READY = WM_APP + 315;
constexpr UINT WM_APP_SEARCH_READY = WM_APP + 318;
constexpr UINT WM_APP_CONVERT_DONE = WM_APP + 319;

constexpr UINT_PTR kListControlBaseId = 1001;

enum {
    kCmdNewFolder = 40001,
    kCmdNewTextFile,
    kCmdNewShortcut,
    kCmdPaste,
    kCmdPasteShortcut,
    kCmdRefresh,
    kCmdViewDetails,
    kCmdViewGrid,
    kCmdViewPhotos,
    kCmdThemePicker,
    kCmdToggleHidden,
    kCmdToggleDualPane,
    kCmdOpenTerminal,
    kCmdOpenExplorer,
    kCmdEmptyRecycleBin,
    kCmdToggleDefaultFm,
    kCmdExtractArchiveAll,
    kCmdNewShellBase = 40200,
};

bool PointInRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

const FinderItem* ItemAtVisibleRow(const FinderTab* tab, int row) {
    if (!tab || row < 0 || row >= static_cast<int>(tab->visibleIndices.size())) return nullptr;
    const int idx = tab->visibleIndices[row];
    if (idx < 0 || idx >= static_cast<int>(tab->items.size())) return nullptr;
    return &tab->items[idx];
}

FinderItem* MutableItemAtVisibleRow(FinderTab* tab, int row) {
    if (!tab || row < 0 || row >= static_cast<int>(tab->visibleIndices.size())) return nullptr;
    const int idx = tab->visibleIndices[row];
    if (idx < 0 || idx >= static_cast<int>(tab->items.size())) return nullptr;
    return &tab->items[idx];
}

std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring TrimWs(const std::wstring& raw) {
    constexpr PCWSTR kWs = L" \t\r\n";
    size_t first = raw.find_first_not_of(kWs);
    if (first == std::wstring::npos) return L"";
    size_t last = raw.find_last_not_of(kWs);
    return raw.substr(first, last - first + 1);
}

std::wstring BaseNameFromPath(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    size_t sep = clean.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? clean : clean.substr(sep + 1);
}

bool LooksLikeNavigableInput(const std::wstring& raw) {
    std::wstring s = TrimWs(raw);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = TrimWs(s.substr(1, s.size() - 2));
    }
    if (s.empty()) return false;
    if (IsArchiveUri(s)) return true;
    size_t p1 = s.find(L'%');
    if (p1 != std::wstring::npos && s.find(L'%', p1 + 1) != std::wstring::npos) return true;
    if (s == L"~" || (s.size() >= 2 && s[0] == L'~' && (s[1] == L'\\' || s[1] == L'/'))) return true;
    if (s.size() >= 6 && _wcsnicmp(s.c_str(), L"shell:", 6) == 0) return true;
    if (s.size() >= 2 && s[0] == L'\\' && s[1] == L'\\') return true;
    if (s.size() >= 2 && iswalpha(s[0]) && s[1] == L':') return true;
    return false;
}

std::wstring TitleForPath(const std::wstring& path) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (IsVirtualThisPc(path)) return maci18n::Pick(lang, L"This PC", L"Ce PC", L"\u6b64\u7535\u8111");
    if (IsVirtualRecycleBin(path)) return maci18n::Pick(lang, L"Recycle Bin", L"Corbeille", L"\u56de\u6536\u7ad9");
    if (IsArchiveUri(path)) {
        std::wstring archPath, inner;
        if (ParseArchiveUri(path, archPath, inner)) {
            if (!inner.empty()) {
                size_t slash = inner.find_last_of(L'/');
                return (slash == std::wstring::npos) ? inner : inner.substr(slash + 1);
            }
            return BaseNameFromPath(archPath);
        }
    }
    std::wstring norm = NormalizeDirectoryPath(path);
    if (norm.size() == 3 && norm[1] == L':') {
        return std::wstring(maci18n::Pick(lang, L"Local Disk (", L"Disque local (", L"\u672c\u5730\u78c1\u76d8 (")) +
               norm.substr(0, 2) + L")";
    }
    size_t pos = norm.find_last_of(L'\\');
    return (pos != std::wstring::npos && pos + 1 < norm.size()) ? norm.substr(pos + 1) : norm;
}

int CompareFileTimes(const FILETIME& a, const FILETIME& b) {
    ULARGE_INTEGER ua{a.dwLowDateTime, a.dwHighDateTime};
    ULARGE_INTEGER ub{b.dwLowDateTime, b.dwHighDateTime};
    if (ua.QuadPart < ub.QuadPart) return -1;
    if (ua.QuadPart > ub.QuadPart) return 1;
    return 0;
}

int CachedGenericExtIcon(const std::wstring& name, bool isDir, std::wstring& outTypeLabel) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (isDir) {
        static int s_dirIcon = -1;
        if (s_dirIcon < 0) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                               SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
                s_dirIcon = sfi.iIcon;
            }
        }
        outTypeLabel = maci18n::Pick(lang, L"Folder", L"Dossier", L"\u6587\u4ef6\u5939");
        return s_dirIcon;
    }
    std::wstring ext;
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) ext = ToLower(name.substr(dot));
    static std::unordered_map<std::wstring, std::pair<int, std::wstring>> s_extCache;
    auto it = s_extCache.find(ext);
    if (it != s_extCache.end()) {
        outTypeLabel = it->second.second;
        return it->second.first;
    }
    SHFILEINFOW sfi{};
    std::wstring sample = L"file" + ext;
    int icon = -1;
    std::wstring lbl;
    if (SHGetFileInfoW(sample.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
        icon = sfi.iIcon;
        lbl = sfi.szTypeName;
    }
    if (lbl.empty()) lbl = maci18n::Pick(lang, L"File", L"Fichier", L"\u6587\u4ef6");
    if (s_extCache.size() < 512) s_extCache.emplace(ext, std::make_pair(icon, lbl));
    outTypeLabel = lbl;
    return icon;
}

}  // namespace

MacFinderWindow::~MacFinderWindow() {
    if (m_shellWindowHost) {
        m_shellWindowHost->Detach();
        m_shellWindowHost->Release();
        m_shellWindowHost = nullptr;
    }
    for (auto& p : m_panes) {
        p.dirGen.fetch_add(1, std::memory_order_release);
        p.thumbGen.fetch_add(1, std::memory_order_release);
        p.watcher.Stop();
    }
    m_previewGen.fetch_add(1, std::memory_order_release);
    m_folderSizeGen.fetch_add(1, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_thumbMu);
        for (auto& u : m_pendingThumbs) {
            if (u.tileBitmap) DeleteObject(u.tileBitmap);
        }
        m_pendingThumbs.clear();
    }
    if (m_detailsImageList) {
        ImageList_Destroy(m_detailsImageList);
        m_detailsImageList = nullptr;
    }
    if (m_gridImageList) {
        ImageList_Destroy(m_gridImageList);
        m_gridImageList = nullptr;
    }
    DiscardD2D();
    if (m_listFont) { DeleteObject(m_listFont); m_listFont = nullptr; }
    if (m_headerFont) { DeleteObject(m_headerFont); m_headerFont = nullptr; }
    if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
    if (m_editBgBrush) { DeleteObject(m_editBgBrush); m_editBgBrush = nullptr; }
    if (m_canvasBrush) { DeleteObject(m_canvasBrush); m_canvasBrush = nullptr; }
}

FinderTab* MacFinderWindow::ActiveTab() {
    return ActivePane().ActiveTab();
}

const FinderTab* MacFinderWindow::ActiveTab() const {
    return ActivePane().ActiveTab();
}

int MacFinderWindow::PaneIndexForList(HWND hList) const {
    if (!hList) return -1;
    if (m_panes[0].list == hList) return 0;
    if (m_panes[1].list == hList) return 1;
    return -1;
}

void MacFinderWindow::SetActivePane(int paneIdx, bool focusList) {
    if (paneIdx < 0 || paneIdx > 1) return;
    if (paneIdx == 1 && !m_dualPane) return;
    bool changed = (m_activePane != paneIdx);
    m_activePane = paneIdx;
    if (focusList && m_panes[paneIdx].list) {
        SetFocus(m_panes[paneIdx].list);
    }
    if (changed) {
        if (const FinderTab* tab = ActiveTab()) {
            m_suppressSearchChange = true;
            SetWindowTextW(m_searchEdit, tab->searchQuery.c_str());
            m_suppressSearchChange = false;
        }
        UpdatePreviewForSelection(false);
        SyncShellWindowLocation();
        RenderChrome();
    }
}

void MacFinderWindow::ToggleDualPane() {
    m_dualPane = !m_dualPane;
    if (m_dualPane) {
        if (!m_panes[1].list) {
            m_panes[1].list = CreatePaneListView(1);
            ApplyDetailsZoom();
            EnsureGridImageList();
        }
        if (m_panes[1].tabs.empty()) {
            std::wstring startPath = ActiveTab() ? ActiveTab()->currentPath : std::wstring(kPathThisPc);
            AddTab(startPath, true, 1);
        }
        ShowWindow(m_panes[1].list, SW_SHOW);
        SetActivePane(1, true);
    } else {
        if (m_panes[1].list) ShowWindow(m_panes[1].list, SW_HIDE);
        m_panes[1].overlaySb.LayoutForArea(0, 0, 0, 0, false);
        m_activePane = 0;
        if (m_panes[0].list) SetFocus(m_panes[0].list);
    }
    LayoutChildren();
    RenderChrome();
}

bool MacFinderWindow::Create(const std::wstring& initialPath, const std::wstring& initialSelectName) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kFinderWndClass;
    wc.hIcon = ExtractIconW(hInst, L"shell32.dll", 3);
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);

    m_editBgBrush = CreateSolidBrush(macui::kSurfaceColorRef);
    m_canvasBrush = CreateSolidBrush(macui::kCanvasColorRef);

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
    int winW = std::min<int>(workW - 40, macui::DipToPx(1080.0f, scale));
    int winH = std::min<int>(workH - 40, macui::DipToPx(700.0f, scale));
    int x = mi.rcWork.left + (workW - winW) / 2;
    int y = mi.rcWork.top + (workH - winH) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        kFinderWndClass,
        maci18n::T(L"Finder - File Manager", L"Finder - Fichiers", L"\u8bbf\u8fbe - \u6587\u4ef6\u7ba1\u7406"),
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
        x, y, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;
    DragAcceptFiles(m_hwnd, TRUE);

    m_theme = macui::LoadGradientTheme();
    macui::SetGlassMenuAccentColor(macui::GetEffectiveAccentRgb(m_theme));
    m_lastAcrylicEnabled = m_theme.transparencyEnabled && m_theme.transparency > 0.005f;
    m_dpiScale = macui::GetWindowDpiScale(m_hwnd);
    MARGINS glassMargins{
        macui::DipToPx(kSidebarW + kCardRadius, m_dpiScale),
        macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale),
        macui::DipToPx(kTitlebarH + kCardRadius, m_dpiScale),
        macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale)
    };
    macui::ApplyMacLiquidGlassBackdrop(m_hwnd, glassMargins, m_lastAcrylicEnabled);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    // Warm up the unprivileged NTFS USN journal index in background (0% idle CPU).
    usnindex::GlobalIndex().EnsureStartedAsync();

    m_places = GetSidebarPlaces();
    m_cloudPlaces = GetCloudSidebarPlaces();
    {
        std::vector<FinderItem> unused;
        EnumerateThisPc(unused, m_drives);
    }

    CreateChildControls();
    ApplyTheme(m_theme);
    LayoutChildren();

    std::wstring startPath = initialPath.empty() ? std::wstring(kPathThisPc) : ResolveNavigationPath(initialPath);
    if (startPath.empty()) startPath = kPathThisPc;
    AddTab(startPath, true, 0, initialSelectName);

    m_shellWindowHost = new FinderShellWindowHost();
    m_shellWindowHost->Attach(m_hwnd, [this](const std::wstring& name) {
        RevealExternalItem(name);
    });
    SyncShellWindowLocation();

    LayoutChildren();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    macui::ShowWindowWithOpenAnim(m_hwnd);
    if (m_panes[0].list) SetFocus(m_panes[0].list);
    return true;
}

HWND MacFinderWindow::CreatePaneListView(int paneIdx) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HWND lv = CreateWindowExW(
        0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN |
            LVS_REPORT | LVS_OWNERDATA | LVS_EDITLABELS | LVS_SHOWSELALWAYS,
        0, 0, 100, 100,
        m_hwnd, reinterpret_cast<HMENU>(kListControlBaseId + paneIdx), hInst, nullptr);

    DWORD exStyle = LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP;
    ListView_SetExtendedListViewStyle(lv, exStyle);

    if (m_sysSmallIcons) {
        ListView_SetImageList(lv, reinterpret_cast<HIMAGELIST>(m_sysSmallIcons), LVSIL_SMALL);
    }
    if (m_gridImageList) {
        ListView_SetImageList(lv, m_gridImageList, LVSIL_NORMAL);
        float tileDip = kGridZoomDips[std::clamp(m_gridZoomIdx, 0, kGridZoomCount - 1)];
        ListView_SetIconSpacing(lv,
                                macui::DipToPx(tileDip + 22.0f, m_dpiScale),
                                macui::DipToPx(tileDip + 38.0f, m_dpiScale));
    }
    macui::StyleDarkListView(lv);
    macui::InstallResizeBorderPassThrough(lv, m_hwnd);
    SetWindowSubclass(lv, ListWheelSubclassProc, 0x4D414357 + paneIdx, reinterpret_cast<DWORD_PTR>(this));
    DragAcceptFiles(lv, TRUE);
    if (m_listFont) SendMessageW(lv, WM_SETFONT, reinterpret_cast<WPARAM>(m_listFont), TRUE);
    if (HWND hdr = ListView_GetHeader(lv); hdr && m_headerFont) {
        SendMessageW(hdr, WM_SETFONT, reinterpret_cast<WPARAM>(m_headerFont), TRUE);
    }
    m_panes[paneIdx].overlaySb.Create(m_hwnd, lv);
    m_panes[paneIdx].overlaySb.SetDpiScale(m_dpiScale);
    m_panes[paneIdx].overlaySb.SetCanvasColor(macui::GetThemeCanvasColorRef(m_theme));
    return lv;
}

void MacFinderWindow::CreateChildControls() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    SHGetImageList(SHIL_SMALL, IID_PPV_ARGS(&m_sysSmallIcons));
    SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&m_sysLargeIcons));
    SHGetImageList(0x4 /*SHIL_JUMBO*/, IID_PPV_ARGS(&m_sysJumboIcons));

    int hdrPx = -macui::DipToPx(12.5f, m_dpiScale);
    m_headerFont = CreateFontW(hdrPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);

    m_panes[0].list = CreatePaneListView(0);
    EnsureGridImageList();
    ApplyDetailsZoom();

    int fontPx = -macui::DipToPx(13.0f, m_dpiScale);
    m_editFont = CreateFontW(fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);

    m_addressEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | ES_AUTOHSCROLL,
        0, 0, 100, 20,
        m_hwnd, reinterpret_cast<HMENU>(1005), hInst, nullptr);
    SendMessageW(m_addressEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowLongPtrW(m_addressEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origAddrProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_addressEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(AddressEditProc)));

    m_searchEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 100, 20,
        m_hwnd, reinterpret_cast<HMENU>(1006), hInst, nullptr);
    SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(maci18n::T(
                     L"Search\u2026 (ext: size: date: type: tag:)",
                     L"Rechercher\u2026 (ext: size: date: type: tag:)",
                     L"\u641c\u7d22\u2026 (ext: size: date: type: tag:)")));
    SetWindowLongPtrW(m_searchEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origSearchProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_searchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SearchEditProc)));
}

void MacFinderWindow::ApplyDetailsZoom() {
    m_detailsZoomIdx = std::clamp(m_detailsZoomIdx, 0, kDetailsZoomCount - 1);
    const auto& lvl = kDetailsZoomLevels[m_detailsZoomIdx];

    if (!m_headerFont) {
        int hdrPx = -macui::DipToPx(12.5f, m_dpiScale);
        m_headerFont = CreateFontW(hdrPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    }

    int rowFontPx = -macui::DipToPx(lvl.fontDip, m_dpiScale);
    HFONT nextFont = CreateFontW(rowFontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    if (nextFont) {
        for (auto& p : m_panes) {
            if (p.list) SendMessageW(p.list, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
        }
        if (m_listFont) DeleteObject(m_listFont);
        m_listFont = nextFont;
    }
    for (auto& p : m_panes) {
        if (!p.list) continue;
        if (HWND hdr = ListView_GetHeader(p.list); hdr && m_headerFont) {
            SendMessageW(hdr, WM_SETFONT, reinterpret_cast<WPARAM>(m_headerFont), TRUE);
        }
    }

    if (m_detailsZoomIdx == 0) {
        if (m_sysSmallIcons) {
            for (auto& p : m_panes) {
                if (p.list) ListView_SetImageList(p.list, reinterpret_cast<HIMAGELIST>(m_sysSmallIcons), LVSIL_SMALL);
            }
        }
        return;
    }

    int wantPx = macui::DipToPx(lvl.iconDip, m_dpiScale);
    if (!m_detailsImageList || m_detailsIconPx != wantPx) {
        if (m_detailsImageList) {
            ImageList_Destroy(m_detailsImageList);
            m_detailsImageList = nullptr;
        }
        m_detailsIconMap.clear();
        m_detailsIconPx = wantPx;
        m_detailsImageList = ImageList_Create(wantPx, wantPx, ILC_COLOR32, 32, 32);
    }
    if (m_detailsImageList) {
        for (auto& p : m_panes) {
            if (p.list) ListView_SetImageList(p.list, m_detailsImageList, LVSIL_SMALL);
        }
    }
}

int MacFinderWindow::GetOrAddDetailsIconTile(int sysIconIdx) {
    if (!m_detailsImageList || sysIconIdx < 0) return -1;
    if (auto it = m_detailsIconMap.find(sysIconIdx); it != m_detailsIconMap.end()) {
        return it->second;
    }
    HIMAGELIST fallback = nullptr;
    HIMAGELIST primary = PickIconList(m_detailsIconPx, fallback);
    HBITMAP tile = ComposeIconTile(primary, fallback, sysIconIdx, m_detailsIconPx);
    if (!tile) return -1;
    int idx = ImageList_Add(m_detailsImageList, tile, nullptr);
    DeleteObject(tile);
    if (idx >= 0) m_detailsIconMap[sysIconIdx] = idx;
    return idx;
}

void MacFinderWindow::EnsureGridImageList() {
    float tileDip = kGridZoomDips[std::clamp(m_gridZoomIdx, 0, kGridZoomCount - 1)];
    int wantPx = macui::DipToPx(tileDip, m_dpiScale);
    if (m_gridImageList && m_gridTilePx == wantPx) return;
    if (m_gridImageList) {
        ImageList_Destroy(m_gridImageList);
        m_gridImageList = nullptr;
    }
    m_gridTilePx = wantPx;
    m_gridPlaceholderMap.clear();
    for (auto& p : m_panes) {
        for (auto& t : p.tabs) {
            for (auto& it : t.items) it.gridImageIndex = -1;
        }
    }
    m_gridImageList = ImageList_Create(wantPx, wantPx, ILC_COLOR32, 64, 64);
    if (m_gridImageList) {
        for (auto& p : m_panes) {
            if (!p.list) continue;
            ListView_SetImageList(p.list, m_gridImageList, LVSIL_NORMAL);
            ListView_SetIconSpacing(p.list,
                                    macui::DipToPx(tileDip + 22.0f, m_dpiScale),
                                    macui::DipToPx(tileDip + 38.0f, m_dpiScale));
        }
    }
}

void MacFinderWindow::ApplyTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    m_bgCacheValid = false;
    const bool wantAcrylic = m_theme.transparencyEnabled && m_theme.transparency > 0.005f;
    if (m_hwnd && wantAcrylic != m_lastAcrylicEnabled) {
        m_lastAcrylicEnabled = wantAcrylic;
        MARGINS glassMargins{
            macui::DipToPx(kSidebarW + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale),
            macui::DipToPx(kTitlebarH + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale)
        };
        macui::ApplyMacLiquidGlassBackdrop(m_hwnd, glassMargins, m_lastAcrylicEnabled);
    }
    macui::SetGlassMenuAccentColor(macui::GetEffectiveAccentRgb(m_theme));
    const auto pal = macui::GetThemeSurfacePalette(m_theme);
    macui::SetDarkHeaderThemeColors(pal.header, pal.headerHot, pal.headerSep);

    if (m_editBgBrush) DeleteObject(m_editBgBrush);
    m_editBgBrush = CreateSolidBrush(pal.surface);
    if (m_searchEdit) InvalidateRect(m_searchEdit, nullptr, TRUE);
    if (m_addressEdit) InvalidateRect(m_addressEdit, nullptr, TRUE);

    for (auto& p : m_panes) {
        if (p.list) {
            ListView_SetBkColor(p.list, pal.canvas);
            ListView_SetTextBkColor(p.list, pal.canvas);
            InvalidateRect(p.list, nullptr, TRUE);
            if (HWND hdr = ListView_GetHeader(p.list)) InvalidateRect(hdr, nullptr, TRUE);
        }
        p.overlaySb.SetCanvasColor(pal.canvas);
        if (p.photosView) p.photosView->SetTheme(m_theme);
    }
    if (m_settingsView) m_settingsView->SetTheme(m_theme);
    RenderChrome();
}

void MacFinderWindow::EnsureSettingsView() {
    if (m_settingsView) return;
    FinderSettingsCallbacks cb;
    cb.onThemeLiveChange = [this](const macui::GradientTheme& t) {
        ApplyTheme(t);
    };
    cb.onCloseRequested = [this]() {
        ToggleSettingsPage(false);
    };
    cb.onToggleHidden = [this](bool showHid) {
        if (auto* tab = ActiveTab()) {
            tab->showHidden = showHid;
            RefreshCurrent();
        }
    };
    cb.onToggleDefaultFm = [this](bool wantDefault) {
        if (wantDefault) {
            WCHAR exePath[MAX_PATH * 2]{};
            GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
            RegisterDefaultFileManager(exePath);
        } else {
            UnregisterDefaultFileManager();
        }
    };
    cb.onChangeViewMode = [this](int mode) {
        ViewMode vm = (mode == 2) ? ViewMode::Photos : (mode == 1 ? ViewMode::Grid : ViewMode::Details);
        ApplyViewMode(vm);
        RenderChrome();
    };
    auto sv = std::make_unique<FinderSettingsView>();
    if (sv->Create(m_hwnd, cb)) {
        sv->SetDpiScale(m_dpiScale);
        sv->SetTheme(m_theme);
        m_settingsView = std::move(sv);
    }
}

void MacFinderWindow::ToggleSettingsPage(bool open) {
    if (m_settingsOpen == open) return;
    m_settingsOpen = open;
    if (open) {
        CancelAddressEdit();
        EnsureSettingsView();
        if (m_settingsView) {
            const FinderTab* tab = ActiveTab();
            int vm = tab ? (tab->viewMode == ViewMode::Photos ? 2 : (tab->viewMode == ViewMode::Grid ? 1 : 0)) : 0;
            m_settingsView->SyncFinderState(tab && tab->showHidden, IsDefaultFileManagerRegistered(), vm);
            m_settingsView->SetTheme(m_theme);
        }
    }
    LayoutChildren();
    RenderChrome();
}

void MacFinderWindow::OpenThemePicker() {
    ToggleSettingsPage(!m_settingsOpen);
}

void MacFinderWindow::EnsurePhotosView(int paneIdx) {
    if (paneIdx < 0 || paneIdx > 1) return;
    FinderPane& pane = m_panes[paneIdx];
    if (pane.photosView) return;
    PhotosViewCallbacks cb;
    cb.onSelectionChanged = [this, paneIdx]() {
        if (paneIdx == m_activePane) {
            UpdatePreviewForSelection(false);
            if (m_quickLook && m_quickLook->IsVisible()) {
                auto sel = GetSelectedItems(paneIdx);
                if (!sel.empty()) m_quickLook->UpdateItem(sel.front());
            }
        }
        RenderChrome();
    };
    cb.onOpenItem = [this, paneIdx](const FinderItem& item) {
        if (paneIdx != m_activePane) SetActivePane(paneIdx, false);
        if (item.isDir || item.isDrive) NavigateCurrent(item.fullPath, true);
        else if (!item.isArchiveEntry && IsBrowsableArchiveExt(item.fullPath))
            NavigateCurrent(MakeArchiveUri(item.fullPath, L""), true);
        else OpenItemDefault(m_hwnd, item);
    };
    cb.onContextMenu = [this, paneIdx](POINT sp, bool onItem) {
        if (paneIdx != m_activePane) SetActivePane(paneIdx, false);
        m_inContextMenu = true;
        if (onItem) {
            auto sel = GetSelectedItems(paneIdx);
            const FinderTab* tab = m_panes[paneIdx].ActiveTab();
            if (!sel.empty() && tab) ShowItemMenuAt(paneIdx, sel, tab->currentPath, sp);
        } else {
            ShowEmptyAreaMenuAt(paneIdx, sp);
        }
        m_inContextMenu = false;
        if (m_pendingDirRefresh) {
            m_pendingDirRefresh = false;
            RefreshPane(0);
            if (m_dualPane) RefreshPane(1);
        }
    };
    cb.onFocusAcquired = [this, paneIdx]() {
        if (paneIdx != m_activePane) SetActivePane(paneIdx, false);
    };
    cb.onRequestQuickLook = [this]() {
        ToggleQuickLook();
    };
    auto pv = std::make_unique<PhotosViewControl>();
    if (pv->Create(m_hwnd, cb)) {
        pv->SetDpiScale(m_dpiScale);
        pv->SetTheme(m_theme);
        pane.photosView = std::move(pv);
    }
}

void MacFinderWindow::AdjustZoom(int wheelDelta) {
    FinderPane& pane = ActivePane();
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;
    if (tab->viewMode == ViewMode::Photos && pane.photosView) {
        pane.photosView->AdjustColumns(wheelDelta);
        RenderChrome();
        return;
    }
    m_wheelAccum += wheelDelta;
    int steps = m_wheelAccum / WHEEL_DELTA;
    if (steps == 0) return;
    m_wheelAccum -= steps * WHEEL_DELTA;

    std::wstring selName;
    int selRow = pane.list ? ListView_GetNextItem(pane.list, -1, LVNI_SELECTED) : -1;
    if (const FinderItem* selIt = ItemAtVisibleRow(tab, selRow)) {
        selName = selIt->name;
    }

    if (tab->viewMode == ViewMode::Details) {
        int nextIdx = std::clamp(m_detailsZoomIdx + steps, 0, kDetailsZoomCount - 1);
        if (nextIdx == m_detailsZoomIdx) return;
        m_detailsZoomIdx = nextIdx;
        ApplyDetailsZoom();
        PopulateListView(m_activePane, selName, false);
        RenderChrome();
        return;
    }

    int nextIdx = std::clamp(m_gridZoomIdx + steps, 0, kGridZoomCount - 1);
    if (nextIdx == m_gridZoomIdx) return;
    m_gridZoomIdx = nextIdx;
    EnsureGridImageList();
    if (pane.list) SendMessageW(pane.list, LVM_SETVIEW, LV_VIEW_ICON, 0);
    PopulateListView(m_activePane, selName, false);
    StartAsyncItemMediaWorker(m_activePane);
    RenderChrome();
}

void MacFinderWindow::ResetZoom() {
    FinderPane& pane = ActivePane();
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;
    m_wheelAccum = 0;

    std::wstring selName;
    int selRow = pane.list ? ListView_GetNextItem(pane.list, -1, LVNI_SELECTED) : -1;
    if (const FinderItem* selIt = ItemAtVisibleRow(tab, selRow)) {
        selName = selIt->name;
    }

    if (tab->viewMode == ViewMode::Details) {
        m_detailsZoomIdx = 0;
        ApplyDetailsZoom();
        PopulateListView(m_activePane, selName, false);
        RenderChrome();
        return;
    }

    m_gridZoomIdx = 2;
    EnsureGridImageList();
    if (pane.list) SendMessageW(pane.list, LVM_SETVIEW, LV_VIEW_ICON, 0);
    PopulateListView(m_activePane, selName, false);
    StartAsyncItemMediaWorker(m_activePane);
    RenderChrome();
}

LRESULT CALLBACK MacFinderWindow::ListWheelSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<MacFinderWindow*>(dwRefData);
    if (msg == WM_MOUSEWHEEL && self && (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0) {
        int pIdx = self->PaneIndexForList(hwnd);
        if (pIdx >= 0) self->SetActivePane(pIdx, false);
        self->AdjustZoom(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (msg == WM_DROPFILES && self) {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        POINT pt{};
        DragQueryPoint(hDrop, &pt);
        int pIdx = self->PaneIndexForList(hwnd);
        self->HandleFileDrop(pIdx >= 0 ? pIdx : self->m_activePane, hDrop, pt, true);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN && self) {
        int pIdx = self->PaneIndexForList(hwnd);
        if (pIdx >= 0 && pIdx != self->m_activePane) {
            self->SetActivePane(pIdx, false);
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ListWheelSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

HIMAGELIST MacFinderWindow::PickIconList(int tilePx, HIMAGELIST& fallback) const {
    HIMAGELIST extra = reinterpret_cast<HIMAGELIST>(m_sysLargeIcons);
    HIMAGELIST jumbo = reinterpret_cast<HIMAGELIST>(m_sysJumboIcons);
    if (tilePx > 56 && jumbo) {
        fallback = extra;
        return jumbo;
    }
    fallback = jumbo;
    return extra;
}

int MacFinderWindow::GetOrAddGridIconTile(int sysIconIdx) {
    EnsureGridImageList();
    if (!m_gridImageList || sysIconIdx < 0) return -1;
    if (auto it = m_gridPlaceholderMap.find(sysIconIdx); it != m_gridPlaceholderMap.end()) {
        return it->second;
    }
    HIMAGELIST fallback = nullptr;
    HIMAGELIST primary = PickIconList(m_gridTilePx, fallback);
    HBITMAP tile = ComposeIconTile(primary, fallback, sysIconIdx, m_gridTilePx);
    if (!tile) return -1;
    int idx = ImageList_Add(m_gridImageList, tile, nullptr);
    DeleteObject(tile);
    if (idx >= 0) m_gridPlaceholderMap[sysIconIdx] = idx;
    return idx;
}

LRESULT CALLBACK MacFinderWindow::AddressEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MacFinderWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    if (msg == WM_CHAR && (wParam == L'\r' || wParam == 0x1B)) return 0;
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            self->CommitAddressEdit();
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            self->CancelAddressEdit();
            return 0;
        }
    } else if (msg == WM_KILLFOCUS) {
        self->CancelAddressEdit();
    }
    return CallWindowProcW(self->m_origAddrProc, hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MacFinderWindow::SearchEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MacFinderWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    if (msg == WM_CHAR && (wParam == L'\r' || wParam == 0x1B)) return 0;
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_ESCAPE) {
            SetWindowTextW(hwnd, L"");
            self->ExecuteSearchQuery(self->m_activePane, L"");
            if (self->ActivePane().list) SetFocus(self->ActivePane().list);
            return 0;
        }
        if (wParam == VK_RETURN) {
            WCHAR buf[1024]{};
            GetWindowTextW(hwnd, buf, ARRAYSIZE(buf));
            if (LooksLikeNavigableInput(buf)) {
                std::wstring target = ResolveNavigationPath(buf);
                if (!target.empty() &&
                    (IsVirtualThisPc(target) || IsVirtualRecycleBin(target) ||
                     IsArchiveUri(target) || IsRealDirectoryPath(target))) {
                    KillTimer(self->m_hwnd, kSearchDebounceTimerId);
                    self->NavigateCurrent(target, true);
                    if (self->ActivePane().list) SetFocus(self->ActivePane().list);
                    return 0;
                }
            }
            KillTimer(self->m_hwnd, kSearchDebounceTimerId);
            self->ExecuteSearchQuery(self->m_activePane, buf);
            if (self->ActivePane().list) SetFocus(self->ActivePane().list);
            return 0;
        }
    }
    return CallWindowProcW(self->m_origSearchProc, hwnd, msg, wParam, lParam);
}

bool MacFinderWindow::IsPreviewPaneVisible() const {
    if (m_previewMode == PreviewMode::ForcedOff) return false;
    if (m_previewMode == PreviewMode::ForcedOn) return true;
    return !m_previewPath.empty();
}

void MacFinderWindow::LayoutChildren() {
    if (!m_hwnd) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float winW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
    float winH = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
    ComputeGeometry(winW, winH);

    const float previewReserve = IsPreviewPaneVisible() ? kPreviewW : 0.0f;
    const int contentLeft = macui::DipToPx(kSidebarW + kCardRadius, m_dpiScale);
    const int contentTop = macui::DipToPx(kTopChromeH + 1.0f, m_dpiScale);
    const int cardRightPx = static_cast<int>(rc.right - rc.left) - macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale);
    const int contentRight = cardRightPx - macui::DipToPx(previewReserve, m_dpiScale);
    const int contentW = std::max<int>(80, contentRight - contentLeft);
    const int contentH = std::max<int>(50, static_cast<int>(rc.bottom - rc.top) - contentTop - macui::DipToPx(kFrameInset + kStatusH + 1.0f, m_dpiScale));

    if (m_settingsOpen) {
        EnsureSettingsView();
        if (m_panes[0].list) ShowWindow(m_panes[0].list, SW_HIDE);
        if (m_panes[1].list) ShowWindow(m_panes[1].list, SW_HIDE);
        m_panes[0].overlaySb.LayoutForArea(0, 0, 0, 0, false);
        m_panes[1].overlaySb.LayoutForArea(0, 0, 0, 0, false);
        if (m_panes[0].photosView) m_panes[0].photosView->SetVisible(false);
        if (m_panes[1].photosView) m_panes[1].photosView->SetVisible(false);
        int fullW = std::max<int>(80, cardRightPx - contentLeft);
        if (m_settingsView) {
            m_settingsView->SetBounds(contentLeft, contentTop, fullW, contentH);
            m_settingsView->SetVisible(true);
        }
    } else {
        if (m_settingsView) m_settingsView->SetVisible(false);
        if (!m_dualPane) {
            bool isPhotos = m_panes[0].ActiveTab() && m_panes[0].ActiveTab()->viewMode == ViewMode::Photos;
            if (isPhotos) EnsurePhotosView(0);
            if (m_panes[0].list) {
                if (isPhotos) {
                    ShowWindow(m_panes[0].list, SW_HIDE);
                    m_panes[0].overlaySb.LayoutForArea(0, 0, 0, 0, false);
                } else {
                    m_panes[0].overlaySb.LayoutForArea(contentLeft, contentTop, contentW, contentH, true);
                    ShowWindow(m_panes[0].list, SW_SHOW);
                    AutoFitListColumns(0);
                }
            }
            if (m_panes[0].photosView) {
                m_panes[0].photosView->SetBounds(contentLeft, contentTop, contentW, contentH);
                m_panes[0].photosView->SetVisible(isPhotos);
            }
            if (m_panes[1].list) ShowWindow(m_panes[1].list, SW_HIDE);
            m_panes[1].overlaySb.LayoutForArea(0, 0, 0, 0, false);
            if (m_panes[1].photosView) m_panes[1].photosView->SetVisible(false);
        } else {
            const int sepPx = macui::DipToPx(3.0f, m_dpiScale);
            const int topAccentPx = macui::DipToPx(2.0f, m_dpiScale);
            const int leftW = std::max<int>(60, (contentW - sepPx) / 2);
            const int rightW = std::max<int>(60, contentW - sepPx - leftW);
            int ph = std::max(40, contentH - topAccentPx);
            for (int pi = 0; pi < 2; pi++) {
                int px = (pi == 0) ? contentLeft : (contentLeft + leftW + sepPx);
                int pw = (pi == 0) ? leftW : rightW;
                bool isPhotos = m_panes[pi].ActiveTab() && m_panes[pi].ActiveTab()->viewMode == ViewMode::Photos;
                if (isPhotos) EnsurePhotosView(pi);
                if (m_panes[pi].list) {
                    if (isPhotos) {
                        ShowWindow(m_panes[pi].list, SW_HIDE);
                        m_panes[pi].overlaySb.LayoutForArea(0, 0, 0, 0, false);
                    } else {
                        m_panes[pi].overlaySb.LayoutForArea(px, contentTop + topAccentPx, pw, ph, true);
                        ShowWindow(m_panes[pi].list, SW_SHOW);
                        AutoFitListColumns(pi);
                    }
                }
                if (m_panes[pi].photosView) {
                    m_panes[pi].photosView->SetBounds(px, contentTop + topAccentPx, pw, ph);
                    m_panes[pi].photosView->SetVisible(isPhotos);
                }
            }
        }
    }

    if (m_searchEdit) {
        int sx = macui::DipToPx(m_searchRect.left + 26.0f, m_dpiScale);
        int sy = macui::DipToPx(m_searchRect.top + 5.0f, m_dpiScale);
        int sw = std::max<int>(40, macui::DipToPx(m_searchRect.right - m_searchRect.left - 34.0f, m_dpiScale));
        int sh = macui::DipToPx(18.0f, m_dpiScale);
        SetWindowPos(m_searchEdit, nullptr, sx, sy, sw, sh, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    if (m_addressEdit) {
        int ax = macui::DipToPx(m_pathBarRect.left + 10.0f, m_dpiScale);
        int ay = macui::DipToPx(m_pathBarRect.top + 5.0f, m_dpiScale);
        int aw = std::max<int>(60, macui::DipToPx(m_pathBarRect.right - m_pathBarRect.left - 20.0f, m_dpiScale));
        int ah = macui::DipToPx(18.0f, m_dpiScale);
        SetWindowPos(m_addressEdit, nullptr, ax, ay, aw, ah, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void MacFinderWindow::ComputeGeometry(float winW, float winH) {
    const FinderPane& pane = ActivePane();
    // 1. Tabs across Liquid Glass titlebar (showing active pane's tabs)
    const float tabsLeft = 88.0f;
    const float newTabW = 24.0f;
    m_themeBtnRect = D2D1::RectF(winW - 38.0f, 7.0f, winW - 10.0f, 33.0f);
    const float tabsRightMax = std::max(tabsLeft + 80.0f, m_themeBtnRect.left - 8.0f - newTabW - 4.0f);
    const int nTabs = static_cast<int>(pane.tabs.size());
    float availW = tabsRightMax - tabsLeft;
    float tabW = nTabs > 0 ? std::clamp((availW - (nTabs - 1) * 6.0f) / nTabs, 56.0f, 180.0f) : 140.0f;

    float curX = tabsLeft;
    auto& mutTabs = const_cast<std::vector<FinderTab>&>(pane.tabs);
    for (int i = 0; i < nTabs; i++) {
        mutTabs[i].tabRect = D2D1::RectF(curX, 6.0f, curX + tabW, 34.0f);
        mutTabs[i].closeRect = D2D1::RectF(curX + tabW - 23.0f, 11.0f, curX + tabW - 5.0f, 29.0f);
        curX += tabW + 6.0f;
    }
    float newTabX = std::min(curX + 2.0f, m_themeBtnRect.left - 8.0f - newTabW);
    m_newTabRect = D2D1::RectF(newTabX, 8.0f, newTabX + newTabW, 32.0f);

    // 2. Cleaner Toolbar (inside floating rounded content card kSidebarW .. winW - kFrameInset)
    const float tbTop = kTitlebarH + 8.0f;
    const float tbBot = tbTop + 28.0f;
    float x = kSidebarW + kCardRadius;
    m_navGroupRect = D2D1::RectF(x, tbTop, x + 56.0f, tbBot);
    m_backRect = D2D1::RectF(x, tbTop, x + 28.0f, tbBot);
    m_fwdRect = D2D1::RectF(x + 28.0f, tbTop, x + 56.0f, tbBot);
    x += 62.0f;
    m_upRect = D2D1::RectF(x, tbTop, x + 28.0f, tbBot); x += 32.0f;
    m_refreshRect = D2D1::RectF(x, tbTop, x + 28.0f, tbBot); x += 36.0f;

    const float searchW = std::clamp(winW - kSidebarW - kFrameInset - 560.0f, 112.0f, 176.0f);
    const float btnSq = 28.0f;
    const float viewPillW = 88.0f;
    float rightEdge = winW - kFrameInset - kCardRadius;

    m_searchRect = D2D1::RectF(rightEdge - searchW, tbTop, rightEdge, tbBot);
    rightEdge -= (searchW + 8.0f);

    m_previewBtnRect = D2D1::RectF(rightEdge - btnSq, tbTop, rightEdge, tbBot);
    rightEdge -= (btnSq + 6.0f);

    m_dualPaneBtnRect = D2D1::RectF(rightEdge - btnSq, tbTop, rightEdge, tbBot);
    rightEdge -= (btnSq + 6.0f);

    m_hiddenRect = D2D1::RectF(rightEdge - btnSq, tbTop, rightEdge, tbBot);
    rightEdge -= (btnSq + 6.0f);

    float third = viewPillW / 3.0f;
    m_viewDetailsRect = D2D1::RectF(rightEdge - viewPillW, tbTop, rightEdge - viewPillW + third, tbBot);
    m_viewGridRect = D2D1::RectF(rightEdge - viewPillW + third, tbTop, rightEdge - third, tbBot);
    m_viewPhotosRect = D2D1::RectF(rightEdge - third, tbTop, rightEdge, tbBot);
    rightEdge -= (viewPillW + 10.0f);

    m_pathBarRect = D2D1::RectF(x, tbTop, std::max(x + 80.0f, rightEdge), tbBot);

    m_breadcrumbs.clear();
    if (const auto* tab = ActiveTab()) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        PCWSTR thisPcLbl = maci18n::Pick(lang, L"This PC", L"Ce PC", L"\u6b64\u7535\u8111");
        PCWSTR binLbl = maci18n::Pick(lang, L"Recycle Bin", L"Corbeille", L"\u56de\u6536\u7ad9");
        std::wstring p = tab->currentPath;
        if (IsVirtualThisPc(p)) {
            m_breadcrumbs.push_back({thisPcLbl, kPathThisPc, {}});
        } else if (IsVirtualRecycleBin(p)) {
            m_breadcrumbs.push_back({thisPcLbl, kPathThisPc, {}});
            m_breadcrumbs.push_back({binLbl, kPathRecycleBin, {}});
        } else if (IsArchiveUri(p)) {
            std::wstring archPath, inner;
            if (ParseArchiveUri(p, archPath, inner)) {
                m_breadcrumbs.push_back({thisPcLbl, kPathThisPc, {}});
                std::wstring parentDir = GetParentNavigationPath(archPath);
                if (!IsVirtualThisPc(parentDir)) {
                    m_breadcrumbs.push_back({BaseNameFromPath(parentDir), parentDir, {}});
                }
                m_breadcrumbs.push_back({BaseNameFromPath(archPath), MakeArchiveUri(archPath, L""), {}});
                size_t pos = 0;
                while (pos < inner.size()) {
                    size_t next = inner.find(L'/', pos);
                    std::wstring seg = (next == std::wstring::npos) ? inner.substr(pos) : inner.substr(pos, next - pos);
                    std::wstring target = (next == std::wstring::npos) ? inner : inner.substr(0, next);
                    if (!seg.empty()) m_breadcrumbs.push_back({seg, MakeArchiveUri(archPath, target), {}});
                    if (next == std::wstring::npos) break;
                    pos = next + 1;
                }
            }
        } else {
            m_breadcrumbs.push_back({thisPcLbl, kPathThisPc, {}});
            std::wstring norm = NormalizeDirectoryPath(p);
            size_t pos = 0;
            if (norm.size() >= 3 && norm[1] == L':') {
                m_breadcrumbs.push_back({norm.substr(0, 2), norm.substr(0, 3), {}});
                pos = 3;
            }
            while (pos < norm.size()) {
                size_t next = norm.find(L'\\', pos);
                std::wstring seg = (next == std::wstring::npos) ? norm.substr(pos) : norm.substr(pos, next - pos);
                std::wstring target = (next == std::wstring::npos) ? norm : norm.substr(0, next);
                if (!seg.empty()) m_breadcrumbs.push_back({seg, target, {}});
                if (next == std::wstring::npos) break;
                pos = next + 1;
            }
        }

        if (m_dwFactory && m_fontUi12) {
            std::vector<float> segWidths(m_breadcrumbs.size(), 40.0f);
            for (size_t i = 0; i < m_breadcrumbs.size(); i++) {
                ComPtr<IDWriteTextLayout> tl;
                if (SUCCEEDED(m_dwFactory->CreateTextLayout(
                        m_breadcrumbs[i].label.c_str(),
                        static_cast<UINT32>(m_breadcrumbs[i].label.size()),
                        m_fontUi12.Get(), 400.0f, 24.0f, &tl)) && tl) {
                    DWRITE_TEXT_METRICS tm{};
                    tl->GetMetrics(&tm);
                    segWidths[i] = tm.widthIncludingTrailingWhitespace + 12.0f;
                }
            }
            float bx = m_pathBarRect.left + 8.0f;
            float maxRight = m_pathBarRect.right - 8.0f;
            size_t startIdx = 0;
            float totalW = 0.0f;
            for (float w : segWidths) totalW += w + 10.0f;
            while (totalW > (maxRight - bx) && startIdx + 2 < m_breadcrumbs.size()) {
                totalW -= (segWidths[startIdx] + 10.0f);
                startIdx++;
            }
            if (startIdx > 0) {
                m_breadcrumbs.erase(m_breadcrumbs.begin(), m_breadcrumbs.begin() + startIdx);
                segWidths.erase(segWidths.begin(), segWidths.begin() + startIdx);
            }
            for (size_t i = 0; i < m_breadcrumbs.size(); i++) {
                float w = segWidths[i];
                if (bx + w > maxRight) break;
                m_breadcrumbs[i].rect = D2D1::RectF(bx, tbTop + 3.0f, bx + w, tbBot - 3.0f);
                bx += w + 10.0f;
            }
        }
    }

    // 3. Sidebar (starts right beneath titlebar like macOS Finder & Arke)
    float sy = kTitlebarH + 10.0f + 22.0f;
    m_placeRects.resize(m_places.size());
    for (size_t i = 0; i < m_places.size(); i++) {
        m_placeRects[i] = D2D1::RectF(8.0f, sy, kSidebarW - 8.0f, sy + 29.0f);
        sy += 31.0f;
    }
    m_cloudRects.resize(m_cloudPlaces.size());
    if (!m_cloudPlaces.empty()) {
        sy += 12.0f + 22.0f;
        for (size_t i = 0; i < m_cloudPlaces.size(); i++) {
            if (sy + 29.0f > winH - kStatusH - 6.0f) {
                m_cloudRects[i] = D2D1::RectF(0, 0, 0, 0);
            } else {
                m_cloudRects[i] = D2D1::RectF(8.0f, sy, kSidebarW - 8.0f, sy + 29.0f);
            }
            sy += 31.0f;
        }
    }
    sy += 12.0f + 22.0f;
    m_driveRects.resize(m_drives.size());
    for (size_t i = 0; i < m_drives.size(); i++) {
        if (sy + 40.0f > winH - kStatusH - 6.0f) {
            m_driveRects[i] = D2D1::RectF(0, 0, 0, 0);
        } else {
            m_driveRects[i] = D2D1::RectF(8.0f, sy, kSidebarW - 8.0f, sy + 38.0f);
        }
        sy += 42.0f;
    }
}

void MacFinderWindow::EnsureD2D() {
    if (!m_d2dFactory) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    if (!m_dwFactory) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf()));
    }
    if (m_dwFactory && !m_fontUi12) {
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.5f, L"zh-CN", &m_fontUi12);
        if (m_fontUi12) {
            m_fontUi12->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontUi12->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dwFactory->CreateEllipsisTrimmingSign(m_fontUi12.Get(), &ell))) {
                m_fontUi12->SetTrimming(&trim, ell.Get());
            }
        }
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.5f, L"zh-CN", &m_fontUi12Semi);
        if (m_fontUi12Semi) {
            m_fontUi12Semi->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontUi12Semi->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dwFactory->CreateEllipsisTrimmingSign(m_fontUi12Semi.Get(), &ell))) {
                m_fontUi12Semi->SetTrimming(&trim, ell.Get());
            }
        }
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f, L"zh-CN", &m_fontUi11);
        if (m_fontUi11) {
            m_fontUi11->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontUi11->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwFactory->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f, L"en-US", &m_fontGlyph11);
        if (m_fontGlyph11) {
            m_fontGlyph11->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontGlyph11->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        m_dwFactory->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      13.5f, L"en-US", &m_fontGlyph14);
        if (m_fontGlyph14) {
            m_fontGlyph14->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontGlyph14->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
}

void MacFinderWindow::DiscardD2D() {
    m_previewBitmap.Reset();
    m_glassSurface.Release();
    m_backdropCache.Release();
    m_bgCacheValid = false;
}

void MacFinderWindow::RenderChrome(HDC targetDc) {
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
    const D2D1_COLOR_F selFillD2D = macui::GetThemeSelectionFillD2D(m_theme);
    const auto pal = macui::GetThemeSurfacePalette(m_theme);
    const D2D1_COLOR_F canvasD2D = D2D1::ColorF(
        GetRValue(pal.canvas) / 255.0f, GetGValue(pal.canvas) / 255.0f, GetBValue(pal.canvas) / 255.0f, 1.0f);
    const D2D1_COLOR_F surfaceD2D = D2D1::ColorF(
        GetRValue(pal.surface) / 255.0f, GetGValue(pal.surface) / 255.0f, GetBValue(pal.surface) / 255.0f, 1.0f);

    const float cardL = kSidebarW;
    const float cardT = kTitlebarH;
    const float cardR = std::max(cardL + 40.0f, winW - kFrameInset);
    const float cardB = std::max(cardT + 40.0f, winH - kFrameInset);
    D2D1_ROUNDED_RECT cardRr = D2D1::RoundedRect(D2D1::RectF(cardL, cardT, cardR, cardB), kCardRadius, kCardRadius);

    const bool needBg = !m_bgCacheValid || m_bgCacheW != pxW || m_bgCacheH != pxH || m_bgCacheDpi != m_dpiScale;
    if (needBg) {
        ID2D1DCRenderTarget* bgRt = m_backdropCache.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
        if (bgRt) {
            macui::FillThemeGradientBackdrop(bgRt, fullWinR, fullWinR, m_theme, 0.96f, true);
            ComPtr<ID2D1SolidColorBrush> bgBrush;
            if (SUCCEEDED(bgRt->CreateSolidColorBrush(canvasD2D, &bgBrush)) && bgBrush) {
                bgRt->FillRoundedRectangle(cardRr, bgBrush.Get());
                bgBrush->SetColor(macui::D2DColor(0xFFFFFF, 0.085f));
                bgRt->DrawRoundedRectangle(cardRr, bgBrush.Get(), 1.0f);
            }
            if (m_backdropCache.EndOnly()) {
                m_bgCacheW = pxW;
                m_bgCacheH = pxH;
                m_bgCacheDpi = m_dpiScale;
                m_bgCacheValid = true;
            } else {
                m_backdropCache.Release();
                m_bgCacheValid = false;
            }
        }
    }

    ID2D1DCRenderTarget* rt = m_bgCacheValid
        ? m_glassSurface.BeginFromSurface(m_d2dFactory.Get(), pxW, pxH, m_dpiScale, m_backdropCache)
        : m_glassSurface.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
    if (!rt) return;

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(macui::kCanvasD2D(), &brush)) || !brush) {
        rt->EndDraw();
        return;
    }

    if (!m_bgCacheValid) {
        macui::FillThemeGradientBackdrop(rt, fullWinR, fullWinR, m_theme, 0.96f, true);
        brush->SetColor(canvasD2D);
        rt->FillRoundedRectangle(cardRr, brush.Get());
        brush->SetColor(macui::D2DColor(0xFFFFFF, 0.085f));
        rt->DrawRoundedRectangle(cardRr, brush.Get(), 1.0f);
    }

    // Subtle inset hairline above status bar (no redundant line below toolbar, Arke style)
    brush->SetColor(macui::D2DColor(0xFFFFFF, 0.042f));
    rt->DrawLine(D2D1::Point2F(cardL + 12.0f, cardB - kStatusH - 0.5f),
                 D2D1::Point2F(cardR - 12.0f, cardB - kStatusH - 0.5f), brush.Get(), 1.0f);

    // Dual-pane divider & active pane top focus indicator
    if (m_dualPane) {
        const float pvReserve = IsPreviewPaneVisible() ? kPreviewW : 0.0f;
        const float cLeft = cardL + kCardRadius;
        const float cRight = cardR - pvReserve - kCardRadius;
        const float mid = cLeft + (cRight - cLeft) * 0.5f;
        brush->SetColor(macui::D2DColor(0xFFFFFF, 0.055f));
        rt->DrawLine(D2D1::Point2F(mid, kTopChromeH + 6.0f), D2D1::Point2F(mid, cardB - kStatusH - 6.0f), brush.Get(), 1.0f);

        brush->SetColor(accentD2D);
        if (m_activePane == 0) {
            rt->FillRectangle(D2D1::RectF(cLeft, kTopChromeH + 1.0f, mid - 1.0f, kTopChromeH + 3.0f), brush.Get());
        } else {
            rt->FillRectangle(D2D1::RectF(mid + 1.0f, kTopChromeH + 1.0f, cRight, kTopChromeH + 3.0f), brush.Get());
        }
    }

    // Traffic lights
    int hoveredLight = (m_hoverHit.kind == ChromeHitKind::TrafficClose) ? 0
        : (m_hoverHit.kind == ChromeHitKind::TrafficMin ? 1
        : (m_hoverHit.kind == ChromeHitKind::TrafficMax ? 2 : -1));
    macui::DrawTrafficLights(m_d2dFactory.Get(), rt, 20.0f, m_active, m_tlHoverAnim, hoveredLight);

    // Tabs (active pane)
    const FinderPane& pane = ActivePane();
    for (int i = 0; i < static_cast<int>(pane.tabs.size()); i++) {
        const auto& t = pane.tabs[i];
        bool isActiveTab = (i == pane.activeTab);
        bool isHovered = (m_hoverHit.kind == ChromeHitKind::Tab && m_hoverHit.index == i) ||
                         (m_hoverHit.kind == ChromeHitKind::TabClose && m_hoverHit.index == i);

        if (isActiveTab || isHovered) {
            macui::DrawLiquidGlassPill(rt, brush.Get(), t.tabRect, 8.0f, false, isActiveTab || isHovered);
        }

        brush->SetColor(isActiveTab ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
        float titleRight = (pane.tabs.size() > 1) ? (t.closeRect.left - 4.0f) : (t.tabRect.right - 10.0f);
        D2D1_RECT_F titleRect = D2D1::RectF(t.tabRect.left + 12.0f, t.tabRect.top,
                                            std::max(t.tabRect.left + 20.0f, titleRight), t.tabRect.bottom);
        rt->DrawTextW(t.title.c_str(), static_cast<UINT32>(t.title.size()),
                      isActiveTab ? m_fontUi12Semi.Get() : m_fontUi12.Get(), titleRect, brush.Get());

        if (pane.tabs.size() > 1 && (isActiveTab || isHovered)) {
            const bool closeHover = (m_hoverHit.kind == ChromeHitKind::TabClose && m_hoverHit.index == i);
            if (closeHover) {
                brush->SetColor(macui::D2DColor(0xFFFFFF, 0.14f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(t.closeRect, 5.0f, 5.0f), brush.Get());
                brush->SetColor(macui::kTextPrimaryD2D());
            } else {
                brush->SetColor(macui::kTextSecondaryD2D());
            }
            float cx = (t.closeRect.left + t.closeRect.right) * 0.5f;
            float cy = (t.closeRect.top + t.closeRect.bottom) * 0.5f;
            float r = 3.4f;
            rt->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), brush.Get(), 1.4f);
            rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), brush.Get(), 1.4f);
        }
    }

    // New Tab '+'
    const bool newTabHover = (m_hoverHit.kind == ChromeHitKind::NewTab);
    if (newTabHover) macui::DrawLiquidGlassPill(rt, brush.Get(), m_newTabRect, 6.0f, false, true, effAccentRgb);
    brush->SetColor(newTabHover ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
    {
        float ncx = (m_newTabRect.left + m_newTabRect.right) * 0.5f;
        float ncy = (m_newTabRect.top + m_newTabRect.bottom) * 0.5f;
        float nr = 4.6f;
        rt->DrawLine(D2D1::Point2F(ncx - nr, ncy), D2D1::Point2F(ncx + nr, ncy), brush.Get(), 1.5f);
        rt->DrawLine(D2D1::Point2F(ncx, ncy - nr), D2D1::Point2F(ncx, ncy + nr), brush.Get(), 1.5f);
    }

    // Settings button (top-right gear icon)
    {
        macui::DrawLiquidGlassPill(rt, brush.Get(), m_themeBtnRect, 7.0f, m_settingsOpen,
                                   m_hoverHit.kind == ChromeHitKind::ThemePicker, effAccentRgb);
        brush->SetColor(m_settingsOpen ? accentD2D : macui::kTextSecondaryD2D());
        WCHAR gearGlyph = L'\uE713';
        rt->DrawTextW(&gearGlyph, 1, m_fontGlyph14.Get(), m_themeBtnRect, brush.Get());
    }

    const FinderTab* tab = ActiveTab();
    const bool canBack = tab && tab->historyIndex > 0;
    const bool canFwd = tab && tab->historyIndex + 1 < static_cast<int>(tab->history.size());
    const bool canUp = tab && !IsVirtualThisPc(tab->currentPath);

    macui::DrawLiquidGlassPill(rt, brush.Get(), m_navGroupRect, 7.0f, false, false);
    auto drawNavGlyph = [&](const D2D1_RECT_F& r, WCHAR glyph, bool enabled, ChromeHitKind hk, bool standalone) {
        if (enabled && m_hoverHit.kind == hk) {
            if (standalone) macui::DrawLiquidGlassPill(rt, brush.Get(), r, 7.0f, false, true);
            else {
                brush->SetColor(macui::kHoverOverlayD2D());
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), brush.Get());
            }
        }
        brush->SetColor(enabled
            ? (m_hoverHit.kind == hk ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D())
            : macui::D2DColor(0x707684, 0.32f));
        rt->DrawTextW(&glyph, 1, m_fontGlyph14.Get(), r, brush.Get());
    };
    drawNavGlyph(m_backRect, L'\uE72B', canBack, ChromeHitKind::NavBack, false);
    drawNavGlyph(m_fwdRect, L'\uE72A', canFwd, ChromeHitKind::NavForward, false);
    drawNavGlyph(m_upRect, L'\uE74A', canUp, ChromeHitKind::NavUp, true);
    drawNavGlyph(m_refreshRect, L'\uE72C', true, ChromeHitKind::NavRefresh, true);

    // Path bar
    {
        D2D1_ROUNDED_RECT pr = D2D1::RoundedRect(m_pathBarRect, 8.0f, 8.0f);
        brush->SetColor(surfaceD2D);
        rt->FillRoundedRectangle(pr, brush.Get());
        brush->SetColor(m_addressEditing ? accentD2D : macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawRoundedRectangle(pr, brush.Get(), 1.0f);

        if (!m_addressEditing) {
            for (size_t i = 0; i < m_breadcrumbs.size(); i++) {
                const auto& b = m_breadcrumbs[i];
                if (b.rect.right <= b.rect.left) continue;
                bool hov = (m_hoverHit.kind == ChromeHitKind::BreadcrumbSegment &&
                            m_hoverHit.index == static_cast<int>(i));
                if (hov) {
                    brush->SetColor(macui::kHoverOverlayD2D());
                    rt->FillRoundedRectangle(D2D1::RoundedRect(b.rect, 5.0f, 5.0f), brush.Get());
                }
                bool isLast = (i + 1 == m_breadcrumbs.size());
                brush->SetColor(isLast || hov ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
                D2D1_RECT_F txtR = D2D1::RectF(b.rect.left + 5.0f, b.rect.top, b.rect.right - 5.0f, b.rect.bottom);
                rt->DrawTextW(b.label.c_str(), static_cast<UINT32>(b.label.size()),
                              isLast ? m_fontUi12Semi.Get() : m_fontUi12.Get(), txtR, brush.Get());
                if (i + 1 < m_breadcrumbs.size()) {
                    brush->SetColor(macui::kTextMutedD2D());
                    D2D1_RECT_F sepR = D2D1::RectF(b.rect.right, b.rect.top, b.rect.right + 10.0f, b.rect.bottom);
                    rt->DrawTextW(L"\u203A", 1, m_fontUi12.Get(), sepR, brush.Get());
                }
            }
        }
    }

    // View mode pill (Details | Grid | Photos)
    {
        D2D1_RECT_F fullView = D2D1::RectF(m_viewDetailsRect.left, m_viewDetailsRect.top,
                                            m_viewPhotosRect.right, m_viewPhotosRect.bottom);
        macui::DrawLiquidGlassPill(rt, brush.Get(), fullView, 7.0f, false, false, effAccentRgb);
        ViewMode vm = tab ? tab->viewMode : ViewMode::Details;
        auto drawViewPart = [&](const D2D1_RECT_F& r, WCHAR g, bool activePart, ChromeHitKind hk) {
            if (activePart) {
                brush->SetColor(selFillD2D);
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), brush.Get());
            } else if (m_hoverHit.kind == hk) {
                brush->SetColor(macui::kHoverOverlayD2D());
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), brush.Get());
            }
            brush->SetColor(activePart ? accentD2D : macui::kTextSecondaryD2D());
            rt->DrawTextW(&g, 1, m_fontGlyph14.Get(), r, brush.Get());
        };
        drawViewPart(m_viewDetailsRect, L'\uE8FD', vm == ViewMode::Details, ChromeHitKind::ViewDetails);
        drawViewPart(m_viewGridRect, L'\uF0E2', vm == ViewMode::Grid, ChromeHitKind::ViewGrid);
        drawViewPart(m_viewPhotosRect, L'\uEB9F', vm == ViewMode::Photos, ChromeHitKind::ViewPhotos);
    }

    // Hidden, Dual-Pane (F3), and Preview toggle pills
    {
        bool showHid = tab && tab->showHidden;
        macui::DrawLiquidGlassPill(rt, brush.Get(), m_hiddenRect, 7.0f, showHid,
                                   m_hoverHit.kind == ChromeHitKind::ToggleHidden, effAccentRgb);
        brush->SetColor(showHid ? accentD2D : macui::kTextSecondaryD2D());
        WCHAR eyeGlyph = showHid ? L'\uE7B3' : L'\uED1A';
        rt->DrawTextW(&eyeGlyph, 1, m_fontGlyph14.Get(), m_hiddenRect, brush.Get());

        macui::DrawLiquidGlassPill(rt, brush.Get(), m_dualPaneBtnRect, 7.0f, m_dualPane,
                                   m_hoverHit.kind == ChromeHitKind::ToggleDualPane, effAccentRgb);
        brush->SetColor(m_dualPane ? accentD2D : macui::kTextSecondaryD2D());
        WCHAR splitGlyph = L'\uE8A9';
        rt->DrawTextW(&splitGlyph, 1, m_fontGlyph14.Get(), m_dualPaneBtnRect, brush.Get());

        bool pvOpen = IsPreviewPaneVisible();
        macui::DrawLiquidGlassPill(rt, brush.Get(), m_previewBtnRect, 7.0f, pvOpen,
                                   m_hoverHit.kind == ChromeHitKind::TogglePreview, effAccentRgb);
        brush->SetColor(pvOpen ? accentD2D : macui::kTextSecondaryD2D());
        WCHAR pvGlyph = L'\uE8A0';
        rt->DrawTextW(&pvGlyph, 1, m_fontGlyph14.Get(), m_previewBtnRect, brush.Get());
    }

    // Search box (matches m_editBgBrush pixel-for-pixel)
    {
        D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(m_searchRect, 8.0f, 8.0f);
        brush->SetColor(surfaceD2D);
        rt->FillRoundedRectangle(sr, brush.Get());
        brush->SetColor(GetFocus() == m_searchEdit ? accentD2D : macui::D2DColor(0xFFFFFF, 0.08f));
        rt->DrawRoundedRectangle(sr, brush.Get(), 1.0f);

        brush->SetColor(macui::kTextMutedD2D());
        D2D1_RECT_F iconR = D2D1::RectF(m_searchRect.left + 4.0f, m_searchRect.top,
                                        m_searchRect.left + 26.0f, m_searchRect.bottom);
        WCHAR searchGlyph = L'\uE721';
        rt->DrawTextW(&searchGlyph, 1, m_fontGlyph11.Get(), iconR, brush.Get());
    }

    // Sidebar
    const maci18n::UiLang lang = maci18n::GetUiLang();
    {
        brush->SetColor(macui::kTextMutedD2D());
        PCWSTR favHdr = maci18n::Pick(lang, L"Favorites", L"Favoris", L"\u5e38\u7528");
        rt->DrawTextW(favHdr, static_cast<UINT32>(wcslen(favHdr)), m_fontUi11.Get(),
                      D2D1::RectF(16.0f, kTitlebarH + 8.0f, kSidebarW - 12.0f, kTitlebarH + 28.0f),
                      brush.Get());

        std::wstring curNorm = tab ? NormalizeDirectoryPath(tab->currentPath) : L"";
        const size_t placeCount = std::min(m_places.size(), m_placeRects.size());
        for (size_t i = 0; i < placeCount; i++) {
            const auto& r = m_placeRects[i];
            bool activePlace = (_wcsicmp(curNorm.c_str(), NormalizeDirectoryPath(m_places[i].targetPath).c_str()) == 0);
            bool hov = (m_hoverHit.kind == ChromeHitKind::SidebarPlace &&
                        m_hoverHit.index == static_cast<int>(i));
            if (activePlace || hov) macui::DrawLiquidGlassPill(rt, brush.Get(), r, 7.0f, activePlace, hov, effAccentRgb);
            brush->SetColor(activePlace ? accentD2D : macui::kTextSecondaryD2D());
            D2D1_RECT_F gR = D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom);
            rt->DrawTextW(&m_places[i].iconGlyph, 1, m_fontGlyph14.Get(), gR, brush.Get());

            brush->SetColor(activePlace ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
            D2D1_RECT_F tR = D2D1::RectF(r.left + 32.0f, r.top, r.right - 8.0f, r.bottom);
            rt->DrawTextW(m_places[i].label.c_str(), static_cast<UINT32>(m_places[i].label.size()),
                          activePlace ? m_fontUi12Semi.Get() : m_fontUi12.Get(), tR, brush.Get());
        }

        float nextHdrTop = !m_placeRects.empty() ? (m_placeRects.back().bottom + 14.0f) : (kTopChromeH + 10.0f);

        if (!m_cloudPlaces.empty() && !m_cloudRects.empty() && m_cloudRects[0].bottom > m_cloudRects[0].top) {
            brush->SetColor(macui::kTextMutedD2D());
            PCWSTR cloudHdr = maci18n::Pick(lang, L"Cloud", L"Cloud", L"\u4e91\u76d8");
            rt->DrawTextW(cloudHdr, static_cast<UINT32>(wcslen(cloudHdr)), m_fontUi11.Get(),
                          D2D1::RectF(16.0f, nextHdrTop, kSidebarW - 12.0f, nextHdrTop + 20.0f),
                          brush.Get());

            float lastVisibleBottom = nextHdrTop + 20.0f;
            const size_t cloudCount = std::min(m_cloudPlaces.size(), m_cloudRects.size());
            for (size_t i = 0; i < cloudCount; i++) {
                const auto& r = m_cloudRects[i];
                if (r.bottom <= r.top) continue;
                bool activeCloud = (_wcsicmp(curNorm.c_str(), NormalizeDirectoryPath(m_cloudPlaces[i].targetPath).c_str()) == 0);
                bool hov = (m_hoverHit.kind == ChromeHitKind::SidebarCloud &&
                            m_hoverHit.index == static_cast<int>(i));
                if (activeCloud || hov) macui::DrawLiquidGlassPill(rt, brush.Get(), r, 7.0f, activeCloud, hov, effAccentRgb);
                brush->SetColor(activeCloud ? accentD2D : macui::kTextSecondaryD2D());
                D2D1_RECT_F gR = D2D1::RectF(r.left + 8.0f, r.top, r.left + 28.0f, r.bottom);
                rt->DrawTextW(&m_cloudPlaces[i].iconGlyph, 1, m_fontGlyph14.Get(), gR, brush.Get());

                brush->SetColor(activeCloud ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
                D2D1_RECT_F tR = D2D1::RectF(r.left + 32.0f, r.top, r.right - 8.0f, r.bottom);
                rt->DrawTextW(m_cloudPlaces[i].label.c_str(), static_cast<UINT32>(m_cloudPlaces[i].label.size()),
                              activeCloud ? m_fontUi12Semi.Get() : m_fontUi12.Get(), tR, brush.Get());
                lastVisibleBottom = r.bottom;
            }
            nextHdrTop = lastVisibleBottom + 14.0f;
        }

        if (!m_drives.empty() && !m_driveRects.empty() && m_driveRects[0].bottom > m_driveRects[0].top) {
            float drvHdrTop = nextHdrTop;
            brush->SetColor(macui::kTextMutedD2D());
            PCWSTR drvHdr = maci18n::Pick(lang, L"Devices & Drives",
                                          L"P\u00e9riph\u00e9riques et lecteurs",
                                          L"\u8bbe\u5907\u4e0e\u9a71\u52a8\u5668");
            rt->DrawTextW(drvHdr, static_cast<UINT32>(wcslen(drvHdr)), m_fontUi11.Get(),
                          D2D1::RectF(16.0f, drvHdrTop, kSidebarW - 12.0f, drvHdrTop + 20.0f),
                          brush.Get());

            const size_t driveCount = std::min(m_drives.size(), m_driveRects.size());
            for (size_t i = 0; i < driveCount; i++) {
                const auto& r = m_driveRects[i];
                if (r.bottom <= r.top) continue;
                bool activeDrv = (_wcsicmp(curNorm.c_str(), NormalizeDirectoryPath(m_drives[i].root).c_str()) == 0);
                bool hov = (m_hoverHit.kind == ChromeHitKind::SidebarDrive &&
                            m_hoverHit.index == static_cast<int>(i));
                if (activeDrv || hov) macui::DrawLiquidGlassPill(rt, brush.Get(), r, 7.0f, activeDrv, hov, effAccentRgb);

                brush->SetColor(activeDrv ? accentD2D : macui::kTextSecondaryD2D());
                WCHAR drvGlyph = L'\uEDA2';
                rt->DrawTextW(&drvGlyph, 1, m_fontGlyph14.Get(),
                              D2D1::RectF(r.left + 8.0f, r.top + 3.0f, r.left + 28.0f, r.top + 22.0f),
                              brush.Get());
                brush->SetColor(activeDrv ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
                rt->DrawTextW(m_drives[i].displayName.c_str(),
                              static_cast<UINT32>(m_drives[i].displayName.size()),
                              activeDrv ? m_fontUi12Semi.Get() : m_fontUi12.Get(),
                              D2D1::RectF(r.left + 32.0f, r.top + 2.0f, r.right - 8.0f, r.top + 19.0f),
                              brush.Get());

                if (m_drives[i].totalBytes > 0) {
                    double usedRatio = static_cast<double>(m_drives[i].totalBytes - m_drives[i].freeBytes) /
                                       static_cast<double>(m_drives[i].totalBytes);
                    usedRatio = std::clamp(usedRatio, 0.0, 1.0);
                    D2D1_RECT_F track = D2D1::RectF(r.left + 32.0f, r.top + 24.0f, r.right - 10.0f, r.top + 27.0f);
                    brush->SetColor(macui::D2DColor(0xFFFFFF, 0.12f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(track, 1.5f, 1.5f), brush.Get());

                    float fillW = (track.right - track.left) * static_cast<float>(usedRatio);
                    D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + std::max(3.0f, fillW), track.bottom);
                    brush->SetColor(usedRatio > 0.90 ? macui::kDangerRedD2D()
                        : (usedRatio > 0.78 ? macui::kDiskOrangeD2D() : accentD2D));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 1.5f, 1.5f), brush.Get());

                    std::wstring freeText = macui::FormatBytesZh(m_drives[i].freeBytes) +
                                            maci18n::Pick(lang, L" free", L" libres", L" \u53ef\u7528");
                    brush->SetColor(macui::kTextMutedD2D());
                    rt->DrawTextW(freeText.c_str(), static_cast<UINT32>(freeText.size()),
                                  m_fontUi11.Get(),
                                  D2D1::RectF(r.left + 32.0f, r.top + 27.0f, r.right - 8.0f, r.top + 39.0f),
                                  brush.Get());
                }
            }
        }
    }

    // Preview Pane (inside floating rounded card)
    if (IsPreviewPaneVisible()) {
        const float pvLeft = cardR - kPreviewW;
        const float pvTop = kTopChromeH + 2.0f;
        const float pvBot = cardB - kStatusH - 2.0f;
        const float pvRight = cardR - 2.0f;
        brush->SetColor(macui::D2DColor(0xFFFFFF, 0.055f));
        rt->DrawLine(D2D1::Point2F(pvLeft + 0.5f, pvTop + 6.0f), D2D1::Point2F(pvLeft + 0.5f, pvBot - 6.0f), brush.Get(), 1.0f);

        if (m_previewPath.empty()) {
            brush->SetColor(macui::kTextMutedD2D());
            m_fontUi12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            PCWSTR emptyPv = maci18n::Pick(lang, L"Select an image or file to preview",
                                           L"S\u00e9lectionnez une image ou un fichier",
                                           L"\u9009\u62e9\u56fe\u7247\u6216\u6587\u4ef6\u4ee5\u9884\u89c8");
            rt->DrawTextW(emptyPv, static_cast<UINT32>(wcslen(emptyPv)), m_fontUi12.Get(),
                          D2D1::RectF(pvLeft + 16.0f, pvTop + 40.0f, pvRight - 16.0f, pvTop + 100.0f),
                          brush.Get());
            m_fontUi12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        } else {
            const float pad = 14.0f;
            const float boxW = (pvRight - pvLeft) - pad * 2.0f;
            const float boxH = std::min(boxW, std::max(140.0f, (pvBot - pvTop) * 0.48f));
            D2D1_RECT_F imgBox = D2D1::RectF(pvLeft + pad, pvTop + pad, pvRight - pad, pvTop + pad + boxH);
            brush->SetColor(surfaceD2D);
            rt->FillRoundedRectangle(D2D1::RoundedRect(imgBox, 10.0f, 10.0f), brush.Get());
            brush->SetColor(macui::D2DColor(0xFFFFFF, 0.06f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(imgBox, 10.0f, 10.0f), brush.Get(), 1.0f);

            if (!m_previewPixels.empty() && m_previewPxW > 0 && m_previewPxH > 0) {
                if (!m_previewBitmap) {
                    rt->CreateBitmap(
                        D2D1::SizeU(static_cast<UINT32>(m_previewPxW), static_cast<UINT32>(m_previewPxH)),
                        m_previewPixels.data(), static_cast<UINT32>(m_previewPxW * 4),
                        D2D1::BitmapProperties(D2D1::PixelFormat(
                            DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                        &m_previewBitmap);
                }
                if (m_previewBitmap) {
                    const float innerPad = 8.0f;
                    const float aw = (imgBox.right - imgBox.left) - innerPad * 2.0f;
                    const float ah = (imgBox.bottom - imgBox.top) - innerPad * 2.0f;
                    float scale = std::min(aw / m_previewPxW, ah / m_previewPxH);
                    float dw = m_previewPxW * scale, dh = m_previewPxH * scale;
                    float dx = imgBox.left + innerPad + (aw - dw) * 0.5f;
                    float dy = imgBox.top + innerPad + (ah - dh) * 0.5f;
                    rt->DrawBitmap(m_previewBitmap.Get(), D2D1::RectF(dx, dy, dx + dw, dy + dh),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            } else {
                PCWSTR msg = m_previewLoading
                    ? maci18n::Pick(lang, L"Loading preview\u2026", L"Chargement\u2026", L"\u6b63\u5728\u52a0\u8f7d\u9884\u89c8\u2026")
                    : maci18n::Pick(lang, L"No thumbnail", L"Aucun aper\u00e7u", L"\u6682\u65e0\u7f29\u7565\u56fe");
                brush->SetColor(macui::kTextMutedD2D());
                m_fontUi12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), m_fontUi12.Get(), imgBox, brush.Get());
                m_fontUi12->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }

            float my = imgBox.bottom + 14.0f;
            brush->SetColor(macui::kTextPrimaryD2D());
            rt->DrawTextW(m_previewItemMeta.name.c_str(),
                          static_cast<UINT32>(m_previewItemMeta.name.size()),
                          m_fontUi12Semi.Get(),
                          D2D1::RectF(pvLeft + pad, my, winW - pad, my + 20.0f), brush.Get());
            my += 22.0f;
            auto drawMetaRow = [&](PCWSTR k, const std::wstring& v) {
                if (v.empty() || my + 18.0f > pvBot - 8.0f) return;
                brush->SetColor(macui::kTextMutedD2D());
                rt->DrawTextW(k, static_cast<UINT32>(wcslen(k)), m_fontUi11.Get(),
                              D2D1::RectF(pvLeft + pad, my, pvLeft + pad + 64.0f, my + 18.0f), brush.Get());
                brush->SetColor(macui::kTextSecondaryD2D());
                rt->DrawTextW(v.c_str(), static_cast<UINT32>(v.size()), m_fontUi11.Get(),
                              D2D1::RectF(pvLeft + pad + 64.0f, my, winW - pad, my + 18.0f), brush.Get());
                my += 20.0f;
            };
            drawMetaRow(maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), m_previewItemMeta.typeLabel);
            if (m_previewOrigW > 0 && m_previewOrigH > 0) {
                drawMetaRow(maci18n::Pick(lang, L"Dimensions", L"Dimensions", L"\u5c3a\u5bf8"),
                            std::to_wstring(m_previewOrigW) + L" \u00d7 " + std::to_wstring(m_previewOrigH));
            }
            if (!m_previewItemMeta.isDir || m_previewItemMeta.folderSizeComputed) {
                drawMetaRow(maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"),
                            macui::FormatBytesZh(m_previewItemMeta.sizeBytes));
            }
            drawMetaRow(maci18n::Pick(lang, L"Modified", L"Modifi\u00e9", L"\u4fee\u6539\u65e5\u671f"),
                        macui::FormatFileTimeZh(m_previewItemMeta.modifiedTime));
        }
    }

    // Status bar
    {
        const size_t totalCount = tab ? tab->visibleIndices.size() : 0;
        const auto selected = GetSelectedItems(m_activePane);
        std::wstring status;
        if (pane.loading) {
            status = maci18n::Pick(lang, L"Loading\u2026", L"Chargement\u2026", L"\u6b63\u5728\u52a0\u8f7d\u2026");
        } else if (lang == maci18n::UiLang::Zh) {
            status = L"\u5171 " + std::to_wstring(totalCount) + L" \u4e2a\u9879\u76ee";
        } else if (lang == maci18n::UiLang::Fr) {
            status = std::to_wstring(totalCount) + (totalCount <= 1 ? L" \u00e9l\u00e9ment" : L" \u00e9l\u00e9ments");
        } else {
            status = std::to_wstring(totalCount) + (totalCount == 1 ? L" item" : L" items");
        }
        if (tab && tab->globalSearchMode) {
            status += maci18n::Pick(lang, L"   \u00b7   PC Index", L"   \u00b7   Index PC", L"   \u00b7   \u5168\u76d8\u7d22\u5f15");
        }
        if (!selected.empty()) {
            uint64_t selBytes = 0;
            bool anySize = false;
            for (const auto& s : selected) {
                if (!s.isDir || s.folderSizeComputed) {
                    selBytes += s.sizeBytes;
                    anySize = true;
                }
            }
            if (lang == maci18n::UiLang::Zh) {
                status += L"   \u00b7   \u5df2\u9009 " + std::to_wstring(selected.size()) + L" \u9879";
            } else if (lang == maci18n::UiLang::Fr) {
                status += L"   \u00b7   " + std::to_wstring(selected.size()) +
                          (selected.size() <= 1 ? L" s\u00e9lectionn\u00e9" : L" s\u00e9lectionn\u00e9s");
            } else {
                status += L"   \u00b7   " + std::to_wstring(selected.size()) + L" selected";
            }
            if (anySize || selBytes > 0) status += L" (" + macui::FormatBytesZh(selBytes) + L")";
        }
        if (tab && IsRealDirectoryPath(tab->currentPath)) {
            ULARGE_INTEGER freeB{};
            if (GetDiskFreeSpaceExW(tab->currentPath.c_str(), &freeB, nullptr, nullptr)) {
                if (lang == maci18n::UiLang::Zh) status += L"   \u00b7   \u53ef\u7528 " + macui::FormatBytesZh(freeB.QuadPart);
                else if (lang == maci18n::UiLang::Fr) status += L"   \u00b7   " + macui::FormatBytesZh(freeB.QuadPart) + L" libres";
                else status += L"   \u00b7   " + macui::FormatBytesZh(freeB.QuadPart) + L" free";
            }
        }
        if (tab && tab->viewMode == ViewMode::Grid) {
            int px = static_cast<int>(kGridZoomDips[std::clamp(m_gridZoomIdx, 0, kGridZoomCount - 1)]);
            if (lang == maci18n::UiLang::Zh) status += L"   \u00b7   \u7f29\u7565\u56fe " + std::to_wstring(px) + L"px (Ctrl+\u6eda\u8f6e)";
            else if (lang == maci18n::UiLang::Fr) status += L"   \u00b7   Miniatures " + std::to_wstring(px) + L"px (Ctrl+Molette)";
            else status += L"   \u00b7   Thumbnails " + std::to_wstring(px) + L"px (Ctrl+Wheel)";
        } else if (tab && tab->viewMode == ViewMode::Photos && ActivePane().photosView) {
            int cols = ActivePane().photosView->ColumnCount();
            if (lang == maci18n::UiLang::Zh) status += L"   \u00b7   " + std::to_wstring(cols) + L" \u5217 (Ctrl+\u6eda\u8f6e)";
            else if (lang == maci18n::UiLang::Fr) status += L"   \u00b7   " + std::to_wstring(cols) + L" colonnes (Ctrl+Molette)";
            else status += L"   \u00b7   " + std::to_wstring(cols) + L" columns (Ctrl+Wheel)";
        }

        brush->SetColor(macui::kTextMutedD2D());
        rt->DrawTextW(status.c_str(), static_cast<UINT32>(status.size()), m_fontUi11.Get(),
                      D2D1::RectF(cardL + 14.0f, cardB - kStatusH, cardR - 14.0f, cardB),
                      brush.Get());
    }

    if (targetDc) {
        if (!m_glassSurface.EndAndBlit(targetDc)) DiscardD2D();
    } else {
        HDC hdc = GetDC(m_hwnd);
        if (!m_glassSurface.EndAndBlit(hdc)) DiscardD2D();
        ReleaseDC(m_hwnd, hdc);
    }
}

void MacFinderWindow::AddTab(const std::wstring& path, bool switchTo, int paneIdx,
                             const std::wstring& selectName) {
    if (paneIdx < 0) paneIdx = m_activePane;
    if (paneIdx < 0 || paneIdx > 1) return;
    FinderTab tab;
    tab.currentPath = NormalizeDirectoryPath(path);
    tab.title = TitleForPath(tab.currentPath);
    tab.history.push_back(tab.currentPath);
    tab.historyIndex = 0;
    m_panes[paneIdx].tabs.push_back(std::move(tab));
    if (switchTo) {
        m_panes[paneIdx].activeTab = static_cast<int>(m_panes[paneIdx].tabs.size()) - 1;
        if (paneIdx == m_activePane) {
            SwitchToTab(m_panes[paneIdx].activeTab, selectName);
        } else {
            RefreshPane(paneIdx, selectName, IsVirtualThisPc(path), true);
        }
    } else {
        LayoutChildren();
        RenderChrome();
    }
}

void MacFinderWindow::CloseTab(int index) {
    FinderPane& pane = ActivePane();
    if (pane.tabs.size() <= 1) {
        if (m_dualPane) {
            ToggleDualPane();
            return;
        }
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (index < 0 || index >= static_cast<int>(pane.tabs.size())) return;
    pane.tabs.erase(pane.tabs.begin() + index);
    if (pane.activeTab >= static_cast<int>(pane.tabs.size())) {
        pane.activeTab = static_cast<int>(pane.tabs.size()) - 1;
    }
    SwitchToTab(pane.activeTab);
}

void MacFinderWindow::SwitchToTab(int index, const std::wstring& initialSelectName) {
    FinderPane& pane = ActivePane();
    if (index < 0 || index >= static_cast<int>(pane.tabs.size())) return;
    CancelAddressEdit();
    if (m_settingsOpen) {
        m_settingsOpen = false;
        LayoutChildren();
    }
    pane.activeTab = index;
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;

    m_suppressSearchChange = true;
    SetWindowTextW(m_searchEdit, tab->searchQuery.c_str());
    m_suppressSearchChange = false;

    ApplyViewMode(tab->viewMode);
    SyncShellWindowLocation();
    if (tab->items.empty()) {
        if (!initialSelectName.empty()) {
            pane.pendingExternalSelect = initialSelectName;
        }
        RefreshPane(m_activePane, initialSelectName, IsVirtualThisPc(tab->currentPath), true);
    } else {
        pane.watcher.Watch(m_hwnd, tab->currentPath);
        RebuildVisibleItems(m_activePane);
        SetupListViewColumns(m_activePane, false);
        PopulateListView(m_activePane, initialSelectName, false, !initialSelectName.empty());
        StartAsyncItemMediaWorker(m_activePane);
        UpdatePreviewForSelection(true);
        LayoutChildren();
        RenderChrome();
    }
}

void MacFinderWindow::SyncShellWindowLocation() {
    if (!m_shellWindowHost) return;
    const FinderTab* tab = ActiveTab();
    if (tab) {
        m_shellWindowHost->NotifyNavigated(tab->currentPath);
    }
}

void MacFinderWindow::RevealExternalItem(const std::wstring& fileName) {
    if (fileName.empty() || !m_hwnd) return;
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);

    FinderPane& pane = ActivePane();
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;

    if (pane.loading) {
        pane.pendingExternalSelect = fileName;
        return;
    }

    if (!tab->searchQuery.empty() || tab->globalSearchMode) {
        tab->searchQuery.clear();
        tab->globalSearchMode = false;
        m_suppressSearchChange = true;
        SetWindowTextW(m_searchEdit, L"");
        m_suppressSearchChange = false;
        RebuildVisibleItems(m_activePane);
        SetupListViewColumns(m_activePane, false);
        PopulateListView(m_activePane, L"", false, false);
    }

    if (SelectItemByName(m_activePane, fileName, true)) {
        return;
    }

    // Item might be newly created (watcher hasn't fired yet) or hidden.
    if (IsRealDirectoryPath(tab->currentPath)) {
        std::wstring full = tab->currentPath;
        if (!full.empty() && full.back() != L'\\' && full.back() != L'/') full.push_back(L'\\');
        full += fileName;
        DWORD attr = GetFileAttributesW(full.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            if ((attr & FILE_ATTRIBUTE_HIDDEN) && !tab->showHidden) {
                tab->showHidden = true;
            }
            pane.pendingExternalSelect = fileName;
            RefreshPane(m_activePane, fileName, false, false);
        }
    }
}

void MacFinderWindow::NavigateCurrent(const std::wstring& path, bool recordHistory,
                                      const std::wstring& selectName, int paneIdx) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;
    CancelAddressEdit();
    if (m_settingsOpen) {
        m_settingsOpen = false;
        LayoutChildren();
    }

    std::wstring norm = ResolveNavigationPath(path);
    if (norm.empty()) return;
    if (!IsVirtualThisPc(norm) && !IsVirtualRecycleBin(norm) &&
        !IsArchiveUri(norm) && !IsRealDirectoryPath(norm)) {
        if (IsBrowsableArchiveExt(norm) && GetFileAttributesW(norm.c_str()) != INVALID_FILE_ATTRIBUTES) {
            norm = MakeArchiveUri(norm, L"");
        } else {
            SHELLEXECUTEINFOW sei{sizeof(sei)};
            sei.hwnd = m_hwnd;
            sei.lpVerb = L"open";
            sei.lpFile = norm.c_str();
            sei.nShow = SW_SHOWNORMAL;
            ShellExecuteExW(&sei);
            return;
        }
    }

    if (recordHistory) {
        if (tab->historyIndex + 1 < static_cast<int>(tab->history.size())) {
            tab->history.erase(tab->history.begin() + tab->historyIndex + 1, tab->history.end());
        }
        if (tab->history.empty() || _wcsicmp(tab->history.back().c_str(), norm.c_str()) != 0) {
            tab->history.push_back(norm);
            tab->historyIndex = static_cast<int>(tab->history.size()) - 1;
        }
    }

    tab->currentPath = norm;
    tab->title = TitleForPath(norm);
    tab->searchQuery.clear();
    tab->globalSearchMode = false;
    pane.searchGen.fetch_add(1, std::memory_order_acq_rel);
    if (paneIdx == m_activePane) {
        m_suppressSearchChange = true;
        SetWindowTextW(m_searchEdit, L"");
        m_suppressSearchChange = false;
        SyncShellWindowLocation();
    }

    RefreshPane(paneIdx, selectName, IsVirtualThisPc(norm), true);
}

void MacFinderWindow::NavigateBack() {
    FinderTab* tab = ActiveTab();
    if (!tab || tab->historyIndex <= 0) return;
    tab->historyIndex--;
    NavigateCurrent(tab->history[tab->historyIndex], false);
}

void MacFinderWindow::NavigateForward() {
    FinderTab* tab = ActiveTab();
    if (!tab || tab->historyIndex + 1 >= static_cast<int>(tab->history.size())) return;
    tab->historyIndex++;
    NavigateCurrent(tab->history[tab->historyIndex], false);
}

void MacFinderWindow::NavigateUp() {
    FinderTab* tab = ActiveTab();
    if (!tab || IsVirtualThisPc(tab->currentPath)) return;
    std::wstring prevName = TitleForPath(tab->currentPath);
    if (IsArchiveUri(tab->currentPath)) {
        std::wstring archPath, inner;
        if (ParseArchiveUri(tab->currentPath, archPath, inner) && inner.empty()) {
            prevName = BaseNameFromPath(archPath);
        }
    }
    std::wstring parent = GetParentNavigationPath(tab->currentPath);
    NavigateCurrent(parent, true, IsVirtualThisPc(parent) ? L"" : prevName);
}

void MacFinderWindow::RefreshCurrent(const std::wstring& preserveOrSelectName, bool refreshDrives) {
    RefreshPane(m_activePane, preserveOrSelectName, refreshDrives, false);
}

void MacFinderWindow::RefreshPane(int paneIdx, const std::wstring& preserveOrSelectName,
                                  bool refreshDrives, bool resetScroll) {
    if (paneIdx < 0 || paneIdx > 1) return;
    FinderPane& pane = m_panes[paneIdx];
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;

    std::wstring toSelect = preserveOrSelectName;
    if (toSelect.empty() && pane.list) {
        int focusIdx = ListView_GetNextItem(pane.list, -1, LVNI_FOCUSED);
        if (const FinderItem* fit = ItemAtVisibleRow(tab, focusIdx)) {
            toSelect = fit->name;
        }
    }

    const std::wstring targetPath = tab->currentPath;
    const bool showHidden = tab->showHidden;
    const uint64_t gen = pane.dirGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    pane.thumbGen.fetch_add(1, std::memory_order_release);
    pane.loading = true;

    if (IsRealDirectoryPath(targetPath)) {
        pane.watcher.Watch(m_hwnd, targetPath);
    } else {
        pane.watcher.Stop();
    }

    RenderChrome();

    HWND notify = m_hwnd;
    std::thread([this, paneIdx, gen, notify, targetPath, showHidden, toSelect, refreshDrives, resetScroll]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        AsyncDirResult res;
        res.paneIdx = paneIdx;
        res.gen = gen;
        res.loadedPath = targetPath;
        res.selectName = toSelect;
        res.resetScroll = resetScroll;

        if (IsVirtualThisPc(targetPath) || refreshDrives) {
            std::vector<FinderItem> pcItems;
            EnumerateThisPc(pcItems, res.drives);
            res.updatedDrives = true;
            if (IsVirtualThisPc(targetPath)) {
                res.items = std::move(pcItems);
            }
        }
        if (IsVirtualRecycleBin(targetPath)) {
            EnumerateRecycleBin(res.items);
        } else if (IsArchiveUri(targetPath)) {
            EnumerateArchiveDirectory(targetPath, res.items);
        } else if (!IsVirtualThisPc(targetPath)) {
            EnumerateDirectory(targetPath, showHidden, res.items);
        }

        CoUninitialize();
        if (m_panes[paneIdx].dirGen.load(std::memory_order_acquire) != gen) return;

        {
            std::lock_guard<std::mutex> lock(m_dirMu);
            m_pendingDirs.push_back(std::move(res));
        }
        if (IsWindow(notify)) PostMessageW(notify, WM_APP_DIR_LOADED, static_cast<WPARAM>(paneIdx), 0);
    }).detach();
}

void MacFinderWindow::ApplyCompletedDirLoads() {
    std::vector<AsyncDirResult> batch;
    {
        std::lock_guard<std::mutex> lock(m_dirMu);
        batch.swap(m_pendingDirs);
    }
    if (batch.empty()) return;

    for (auto& res : batch) {
        if (res.paneIdx < 0 || res.paneIdx > 1) continue;
        FinderPane& pane = m_panes[res.paneIdx];
        if (res.gen != pane.dirGen.load(std::memory_order_acquire)) continue;

        pane.loading = false;
        if (res.updatedDrives) {
            m_drives = std::move(res.drives);
            m_cloudPlaces = GetCloudSidebarPlaces();
            LayoutChildren();
        }

        FinderTab* tab = pane.ActiveTab();
        if (!tab || _wcsicmp(tab->currentPath.c_str(), res.loadedPath.c_str()) != 0) continue;

        if (tab->globalSearchMode && !tab->searchQuery.empty()) {
            // Do not wipe active search results on a background directory watcher refresh.
            continue;
        }
        tab->items = std::move(res.items);
        RebuildVisibleItems(res.paneIdx);
        SetupListViewColumns(res.paneIdx, false);
        LayoutChildren();

        std::wstring targetSelect = res.selectName;
        bool centerAndFocus = (!res.selectName.empty() && res.resetScroll);
        if (!pane.pendingExternalSelect.empty()) {
            targetSelect = std::move(pane.pendingExternalSelect);
            pane.pendingExternalSelect.clear();
            centerAndFocus = true;
        }

        PopulateListView(res.paneIdx, targetSelect, res.resetScroll, centerAndFocus);
        StartAsyncItemMediaWorker(res.paneIdx);
        if (res.paneIdx == m_activePane) {
            SyncShellWindowLocation();
            UpdatePreviewForSelection(true);
        }
    }
    LayoutChildren();
    RenderChrome();
}

void MacFinderWindow::ApplyCompletedFolderSizes() {
    std::vector<AsyncFolderSizeResult> batch;
    {
        std::lock_guard<std::mutex> lock(m_folderSizeMu);
        batch.swap(m_pendingFolderSizes);
    }
    if (batch.empty()) return;

    for (const auto& res : batch) {
        if (res.paneIdx < 0 || res.paneIdx > 1) continue;
        FinderPane& pane = m_panes[res.paneIdx];
        if (res.dirGen != pane.dirGen.load(std::memory_order_acquire)) continue;
        FinderTab* tab = pane.ActiveTab();
        if (!tab || !pane.list) continue;

        for (int row = 0; row < static_cast<int>(tab->visibleIndices.size()); row++) {
            FinderItem* item = MutableItemAtVisibleRow(tab, row);
            if (!item) continue;
            if (_wcsicmp(item->fullPath.c_str(), res.folderPath.c_str()) == 0) {
                item->sizeBytes = res.totalBytes;
                item->folderSizeComputed = true;
                ListView_RedrawItems(pane.list, row, row);
                break;
            }
        }
    }
    RenderChrome();
}

void MacFinderWindow::SetupListViewColumns(int paneIdx, bool force) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    if (!pane.list) return;
    const FinderTab* tab = pane.ActiveTab();

    ColSchema schema = ColSchema::Normal;
    if (tab && tab->globalSearchMode) schema = ColSchema::Search;
    else if (tab && IsVirtualThisPc(tab->currentPath)) schema = ColSchema::ThisPc;
    else if (tab && IsVirtualRecycleBin(tab->currentPath)) schema = ColSchema::RecycleBin;
    else if (tab && IsArchiveUri(tab->currentPath)) schema = ColSchema::Archive;

    int sortCol = tab ? tab->sortColumn : 0;
    bool sortAsc = tab ? tab->sortAscending : true;

    if (!force && schema == pane.colSchema && pane.lastSortCol == sortCol && pane.lastSortAsc == sortAsc) {
        return;
    }

    if (force || schema != pane.colSchema) {
        const maci18n::UiLang lang = maci18n::GetUiLang();
        ListView_SetItemCountEx(pane.list, tab ? static_cast<int>(tab->visibleIndices.size()) : 0,
                                LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        while (ListView_DeleteColumn(pane.list, 0)) {}
        struct ColSpec { PCWSTR title; int dipWidth; int fmt; };
        ColSpec cols[4]{};
        if (schema == ColSchema::ThisPc) {
            cols[0] = {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 240, LVCFMT_LEFT};
            cols[1] = {maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), 130, LVCFMT_LEFT};
            cols[2] = {maci18n::Pick(lang, L"Total Size", L"Taille totale", L"\u603b\u5927\u5c0f"), 120, LVCFMT_RIGHT};
            cols[3] = {maci18n::Pick(lang, L"Free Space", L"Espace libre", L"\u53ef\u7528\u7a7a\u95f4"), 220, LVCFMT_LEFT};
        } else if (schema == ColSchema::RecycleBin) {
            cols[0] = {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 240, LVCFMT_LEFT};
            cols[1] = {maci18n::Pick(lang, L"Original Location", L"Emplacement d'origine", L"\u539f\u4f4d\u7f6e"), 260, LVCFMT_LEFT};
            cols[2] = {maci18n::Pick(lang, L"Date Deleted", L"Date de suppression", L"\u5220\u9664\u65e5\u671f"), 150, LVCFMT_LEFT};
            cols[3] = {maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"), 100, LVCFMT_RIGHT};
        } else if (schema == ColSchema::Search) {
            cols[0] = {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 260, LVCFMT_LEFT};
            cols[1] = {maci18n::Pick(lang, L"Location", L"Emplacement", L"\u4f4d\u7f6e"), 300, LVCFMT_LEFT};
            cols[2] = {maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), 120, LVCFMT_LEFT};
            cols[3] = {maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"), 100, LVCFMT_RIGHT};
        } else if (schema == ColSchema::Archive) {
            cols[0] = {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 340, LVCFMT_LEFT};
            cols[1] = {maci18n::Pick(lang, L"Modified", L"Modifi\u00e9", L"\u4fee\u6539\u65e5\u671f"), 130, LVCFMT_LEFT};
            cols[2] = {maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), 148, LVCFMT_LEFT};
            cols[3] = {maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"), 110, LVCFMT_RIGHT};
        } else {
            cols[0] = {maci18n::Pick(lang, L"Name", L"Nom", L"\u540d\u79f0"), 330, LVCFMT_LEFT};
            cols[1] = {maci18n::Pick(lang, L"Date Modified", L"Modifi\u00e9 le", L"\u4fee\u6539\u65e5\u671f"), 148, LVCFMT_LEFT};
            cols[2] = {maci18n::Pick(lang, L"Type", L"Type", L"\u7c7b\u578b"), 148, LVCFMT_LEFT};
            cols[3] = {maci18n::Pick(lang, L"Size", L"Taille", L"\u5927\u5c0f"), 106, LVCFMT_RIGHT};
        }
        for (int i = 0; i < 4; i++) {
            LVCOLUMNW lvc{};
            lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
            lvc.fmt = cols[i].fmt;
            lvc.cx = macui::DipToPx(static_cast<float>(cols[i].dipWidth), m_dpiScale);
            lvc.pszText = const_cast<LPWSTR>(cols[i].title);
            lvc.iSubItem = i;
            ListView_InsertColumn(pane.list, i, &lvc);
        }
        pane.colSchema = schema;
    }

    if (HWND hdr = ListView_GetHeader(pane.list)) {
        macui::InstallResizeBorderPassThrough(hdr, m_hwnd);
        for (int i = 0; i < 4; i++) {
            HDITEMW hdi{};
            hdi.mask = HDI_FORMAT;
            if (Header_GetItem(hdr, i, &hdi)) {
                hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
                if (i == sortCol) hdi.fmt |= sortAsc ? HDF_SORTUP : HDF_SORTDOWN;
                Header_SetItem(hdr, i, &hdi);
            }
        }
    }
    pane.lastSortCol = sortCol;
    pane.lastSortAsc = sortAsc;
    AutoFitListColumns(paneIdx);
}

void MacFinderWindow::AutoFitListColumns(int paneIdx) {
    static thread_local bool s_inAutoFit = false;
    if (s_inAutoFit) return;
    if (paneIdx < 0) paneIdx = m_activePane;
    if (paneIdx < 0 || paneIdx > 1) return;
    HWND lv = m_panes[paneIdx].list;
    if (!lv || !IsWindow(lv)) return;
    HWND hdr = ListView_GetHeader(lv);
    if (!hdr || Header_GetItemCount(hdr) < 4) return;
    RECT lrc{};
    GetClientRect(lv, &lrc);
    int listW = lrc.right - lrc.left;
    if (listW < 240) return;
    s_inAutoFit = true;
    int fixedOther = 0;
    for (int c = 1; c < 4; c++) {
        fixedOther += ListView_GetColumnWidth(lv, c);
    }
    int minCol0 = macui::DipToPx(180.0f, m_dpiScale);
    int wantCol0 = std::max(minCol0, listW - fixedOther);
    if (std::abs(ListView_GetColumnWidth(lv, 0) - wantCol0) > 0) {
        ListView_SetColumnWidth(lv, 0, wantCol0);
    }
    s_inAutoFit = false;
}

static bool FlatItemMatchesSearch(const std::wstring& rawQuery, const FinderItem& item);

void MacFinderWindow::RebuildVisibleItems(int paneIdx) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderTab* tab = m_panes[paneIdx].ActiveTab();
    if (!tab) return;
    tab->visibleIndices.clear();
    if (tab->globalSearchMode) {
        tab->visibleIndices.reserve(tab->items.size());
        for (int i = 0; i < static_cast<int>(tab->items.size()); i++) {
            tab->visibleIndices.push_back(i);
        }
        return;
    }

    tab->visibleIndices.reserve(tab->items.size());
    for (int i = 0; i < static_cast<int>(tab->items.size()); i++) {
        if (!tab->searchQuery.empty() && !FlatItemMatchesSearch(tab->searchQuery, tab->items[i])) {
            continue;
        }
        tab->visibleIndices.push_back(i);
    }

    const int col = tab->sortColumn;
    const bool asc = tab->sortAscending;
    const bool isPc = IsVirtualThisPc(tab->currentPath);
    const bool isBin = IsVirtualRecycleBin(tab->currentPath);

    std::sort(tab->visibleIndices.begin(), tab->visibleIndices.end(), [&](int ia, int ib) {
        const FinderItem& a = tab->items[ia];
        const FinderItem& b = tab->items[ib];
        if (!isPc && a.isDir != b.isDir) return a.isDir;
        int cmp = 0;
        if (isPc) {
            if (col == 0) cmp = _wcsicmp(a.fullPath.c_str(), b.fullPath.c_str());
            else if (col == 1) cmp = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
            else if (col == 2) cmp = (a.sizeBytes < b.sizeBytes ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0));
            else cmp = (a.freeBytes < b.freeBytes ? -1 : (a.freeBytes > b.freeBytes ? 1 : 0));
        } else if (isBin) {
            if (col == 0) cmp = _wcsicmp(a.name.c_str(), b.name.c_str());
            else if (col == 1) cmp = _wcsicmp(a.extraColumn.c_str(), b.extraColumn.c_str());
            else if (col == 2) cmp = CompareFileTimes(a.modifiedTime, b.modifiedTime);
            else cmp = (a.sizeBytes < b.sizeBytes ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0));
        } else {
            if (col == 0) cmp = _wcsicmp(a.name.c_str(), b.name.c_str());
            else if (col == 1) cmp = CompareFileTimes(a.modifiedTime, b.modifiedTime);
            else if (col == 2) cmp = _wcsicmp(a.typeLabel.c_str(), b.typeLabel.c_str());
            else cmp = (a.sizeBytes < b.sizeBytes ? -1 : (a.sizeBytes > b.sizeBytes ? 1 : 0));
        }
        if (cmp == 0) cmp = _wcsicmp(a.name.c_str(), b.name.c_str());
        return asc ? (cmp < 0) : (cmp > 0);
    });
}

void MacFinderWindow::PopulateListView(int paneIdx, const std::wstring& selectName,
                                       bool resetScroll, bool centerAndFocus) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    if (!pane.list) return;
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;

    DWORD flags = resetScroll ? 0 : (LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    ListView_SetItemCountEx(pane.list, static_cast<int>(tab->visibleIndices.size()), flags);
    pane.overlaySb.Sync();
    AutoFitListColumns(paneIdx);
    if (resetScroll) {
        ListView_SetItemState(pane.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    }
    if (!selectName.empty()) {
        SelectItemByName(paneIdx, selectName, centerAndFocus);
    }
    InvalidateRect(pane.list, nullptr, TRUE);
    if (tab->viewMode == ViewMode::Photos) {
        EnsurePhotosView(paneIdx);
        if (pane.photosView) pane.photosView->SetItems(tab->items, tab->visibleIndices, resetScroll);
    }
}

void MacFinderWindow::ApplyCompletedSearches() {
    std::vector<AsyncSearchResult> batch;
    {
        std::lock_guard<std::mutex> lock(m_searchMu);
        batch.swap(m_pendingSearches);
    }
    for (auto& res : batch) {
        if (res.paneIdx < 0 || res.paneIdx > 1) continue;
        FinderPane& pane = m_panes[res.paneIdx];
        if (res.searchGen != pane.searchGen.load(std::memory_order_acquire)) continue;
        FinderTab* tab = pane.ActiveTab();
        if (!tab || !tab->globalSearchMode) continue;
        if (_wcsicmp(tab->currentPath.c_str(), res.rootPath.c_str()) != 0) continue;

        tab->items = std::move(res.items);
        RebuildVisibleItems(res.paneIdx);
        SetupListViewColumns(res.paneIdx, false);
        PopulateListView(res.paneIdx, L"", true);
        StartAsyncItemMediaWorker(res.paneIdx);
        RenderChrome();
    }
}

namespace {

std::wstring LowerCaseWin32(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

bool MatchesWildcardI(const wchar_t* pat, const wchar_t* str) {
    const wchar_t* star = nullptr;
    const wchar_t* sBack = nullptr;
    while (*str) {
        if (*pat == L'*') {
            star = pat++;
            sBack = str;
        } else if (*pat == L'?' || *pat == *str) {
            pat++;
            str++;
        } else if (star) {
            pat = star + 1;
            str = ++sBack;
        } else {
            return false;
        }
    }
    while (*pat == L'*') pat++;
    return *pat == L'\0';
}

enum class SearchTypeFilter {
    None,
    Image,
    Video,
    Audio,
    Document,
    Archive,
    Code,
    Folder,
    File,
};

struct ParsedSearchQuery {
    std::vector<std::wstring> nameTokens;
    std::wstring wildcardLower;
    std::vector<std::wstring> exts;  // lowercase with leading '.'
    bool hasMinSize = false;
    uint64_t minSize = 0;
    bool hasMaxSize = false;
    uint64_t maxSize = 0;
    bool hasMinTime = false;
    FILETIME minTime{};
    bool hasMaxTime = false;
    FILETIME maxTime{};
    SearchTypeFilter typeFilter = SearchTypeFilter::None;
    int tagFilter = 0;  // 0 = none, -1 = any tag, 1..7 = specific tag

    bool HasFilters() const {
        return !exts.empty() || hasMinSize || hasMaxSize || hasMinTime || hasMaxTime ||
               typeFilter != SearchTypeFilter::None || tagFilter != 0;
    }
    bool Empty() const {
        return nameTokens.empty() && wildcardLower.empty() && !HasFilters();
    }
};

std::wstring FileExtLower(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return LowerCaseWin32(name.substr(dot));
}

bool ParseSizeValue(const std::wstring& raw, uint64_t& outBytes) {
    if (raw.empty()) return false;
    size_t idx = 0;
    double val = 0.0;
    try {
        val = std::stod(raw, &idx);
    } catch (...) {
        return false;
    }
    if (idx == 0 || val < 0.0) return false;
    std::wstring unit = LowerCaseWin32(raw.substr(idx));
    double mult = 1.0;
    if (unit.empty() || unit == L"b" || unit == L"o") mult = 1.0;
    else if (unit == L"k" || unit == L"kb" || unit == L"ko" || unit == L"kib") mult = 1024.0;
    else if (unit == L"m" || unit == L"mb" || unit == L"mo" || unit == L"mib") mult = 1024.0 * 1024.0;
    else if (unit == L"g" || unit == L"gb" || unit == L"go" || unit == L"gib") mult = 1024.0 * 1024.0 * 1024.0;
    else return false;
    outBytes = static_cast<uint64_t>(val * mult);
    return true;
}

FILETIME SubtractDaysFromNow(int days, bool startOfDay) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (startOfDay) {
        st.wHour = 0; st.wMinute = 0; st.wSecond = 0; st.wMilliseconds = 0;
    }
    FILETIME ftLocal{}, ftUtc{};
    SystemTimeToFileTime(&st, &ftLocal);
    LocalFileTimeToFileTime(&ftLocal, &ftUtc);
    ULARGE_INTEGER u{ftUtc.dwLowDateTime, ftUtc.dwHighDateTime};
    const ULONGLONG delta = static_cast<ULONGLONG>(days) * 86400ULL * 10000000ULL;
    u.QuadPart = (u.QuadPart > delta) ? (u.QuadPart - delta) : 0;
    FILETIME out{u.LowPart, u.HighPart};
    return out;
}

bool ParseYmdToFileTime(const std::wstring& s, bool endOfDay, FILETIME& outFt) {
    int y = 0, m = 1, d = 1;
    if (s.size() == 4 && iswdigit(s[0]) && iswdigit(s[1]) && iswdigit(s[2]) && iswdigit(s[3])) {
        y = std::stoi(s);
        if (endOfDay) { m = 12; d = 31; }
    } else if (s.size() == 10 && s[4] == L'-' && s[7] == L'-') {
        try {
            y = std::stoi(s.substr(0, 4));
            m = std::stoi(s.substr(5, 2));
            d = std::stoi(s.substr(8, 2));
        } catch (...) {
            return false;
        }
    } else {
        return false;
    }
    if (y < 1601 || y > 3000 || m < 1 || m > 12 || d < 1 || d > 31) return false;
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(y);
    st.wMonth = static_cast<WORD>(m);
    st.wDay = static_cast<WORD>(d);
    if (endOfDay) { st.wHour = 23; st.wMinute = 59; st.wSecond = 59; st.wMilliseconds = 999; }
    FILETIME ftLocal{};
    if (!SystemTimeToFileTime(&st, &ftLocal)) return false;
    return LocalFileTimeToFileTime(&ftLocal, &outFt) != FALSE;
}

ParsedSearchQuery ParseSearchQuery(const std::wstring& raw) {
    ParsedSearchQuery p;
    std::wstring q = TrimWs(raw);
    size_t pos = 0;
    while (pos < q.size()) {
        while (pos < q.size() && iswspace(q[pos])) pos++;
        if (pos >= q.size()) break;
        size_t end = pos;
        while (end < q.size() && !iswspace(q[end])) end++;
        std::wstring tok = q.substr(pos, end - pos);
        pos = end;
        std::wstring low = LowerCaseWin32(tok);

        if (low.rfind(L"ext:", 0) == 0 && low.size() > 4) {
            std::wstring list = low.substr(4);
            size_t lp = 0;
            while (lp < list.size()) {
                size_t cm = list.find(L',', lp);
                if (cm == std::wstring::npos) cm = list.size();
                std::wstring e = list.substr(lp, cm - lp);
                if (!e.empty()) {
                    if (e[0] != L'.') e.insert(e.begin(), L'.');
                    p.exts.push_back(std::move(e));
                }
                lp = cm + 1;
            }
            continue;
        }
        if (low.rfind(L"size:", 0) == 0 && low.size() > 5) {
            std::wstring val = low.substr(5);
            uint64_t b = 0;
            if (val.rfind(L">=", 0) == 0 && ParseSizeValue(val.substr(2), b)) { p.hasMinSize = true; p.minSize = b; continue; }
            if (val.rfind(L"<=", 0) == 0 && ParseSizeValue(val.substr(2), b)) { p.hasMaxSize = true; p.maxSize = b; continue; }
            if (val[0] == L'>' && ParseSizeValue(val.substr(1), b)) { p.hasMinSize = true; p.minSize = b; continue; }
            if (val[0] == L'<' && ParseSizeValue(val.substr(1), b)) { p.hasMaxSize = true; p.maxSize = b; continue; }
        }
        if ((low[0] == L'>' || low[0] == L'<') && low.size() > 1 && iswdigit(low[1])) {
            uint64_t b = 0;
            if (ParseSizeValue(low.substr(1), b)) {
                if (low[0] == L'>') { p.hasMinSize = true; p.minSize = b; }
                else { p.hasMaxSize = true; p.maxSize = b; }
                continue;
            }
        }
        if (low.rfind(L"date:", 0) == 0 && low.size() > 5) {
            std::wstring val = low.substr(5);
            if (val == L"today" || val == L"aujourdhui" || val == L"aujourd'hui" || val == L"\u4eca\u5929") {
                p.hasMinTime = true; p.minTime = SubtractDaysFromNow(0, true); continue;
            }
            if (val == L"yesterday" || val == L"hier" || val == L"\u6628\u5929") {
                p.hasMinTime = true; p.minTime = SubtractDaysFromNow(1, true);
                p.hasMaxTime = true; p.maxTime = SubtractDaysFromNow(0, true); continue;
            }
            if (val == L"7d" || val == L"week" || val == L"semaine" || val == L"7j") {
                p.hasMinTime = true; p.minTime = SubtractDaysFromNow(7, true); continue;
            }
            if (val == L"30d" || val == L"month" || val == L"mois" || val == L"30j") {
                p.hasMinTime = true; p.minTime = SubtractDaysFromNow(30, true); continue;
            }
            if (val[0] == L'>' && ParseYmdToFileTime(val.substr(1), false, p.minTime)) { p.hasMinTime = true; continue; }
            if (val[0] == L'<' && ParseYmdToFileTime(val.substr(1), true, p.maxTime)) { p.hasMaxTime = true; continue; }
            if (val.size() == 4 && ParseYmdToFileTime(val, false, p.minTime) && ParseYmdToFileTime(val, true, p.maxTime)) {
                p.hasMinTime = true; p.hasMaxTime = true; continue;
            }
            if (val.size() == 10 && ParseYmdToFileTime(val, false, p.minTime) && ParseYmdToFileTime(val, true, p.maxTime)) {
                p.hasMinTime = true; p.hasMaxTime = true; continue;
            }
        }
        if (low.rfind(L"type:", 0) == 0 && low.size() > 5) {
            std::wstring val = low.substr(5);
            if (val == L"image" || val == L"img" || val == L"photo" || val == L"\u56fe\u7247") { p.typeFilter = SearchTypeFilter::Image; continue; }
            if (val == L"video" || val == L"vid" || val == L"vid\u00e9o" || val == L"\u89c6\u9891") { p.typeFilter = SearchTypeFilter::Video; continue; }
            if (val == L"audio" || val == L"music" || val == L"son" || val == L"musique" || val == L"\u97f3\u9891") { p.typeFilter = SearchTypeFilter::Audio; continue; }
            if (val == L"doc" || val == L"document" || val == L"pdf" || val == L"\u6587\u6863") { p.typeFilter = SearchTypeFilter::Document; continue; }
            if (val == L"archive" || val == L"zip" || val == L"\u538b\u7f29\u5305") { p.typeFilter = SearchTypeFilter::Archive; continue; }
            if (val == L"code" || val == L"src" || val == L"\u4ee3\u7801") { p.typeFilter = SearchTypeFilter::Code; continue; }
            if (val == L"folder" || val == L"dir" || val == L"dossier" || val == L"\u6587\u4ef6\u5939") { p.typeFilter = SearchTypeFilter::Folder; continue; }
            if (val == L"file" || val == L"fichier" || val == L"\u6587\u4ef6") { p.typeFilter = SearchTypeFilter::File; continue; }
        }
        if (low.rfind(L"tag:", 0) == 0 && low.size() > 4) {
            int tf = ParseTagFilterToken(low.substr(4));
            if (tf != 0) { p.tagFilter = tf; continue; }
        }

        if (low.find(L'*') != std::wstring::npos || low.find(L'?') != std::wstring::npos) {
            p.wildcardLower = std::move(low);
        } else {
            p.nameTokens.push_back(std::move(low));
        }
    }
    return p;
}

bool MatchesTypeFilter(SearchTypeFilter tf, const std::wstring& ext, bool isDir) {
    switch (tf) {
        case SearchTypeFilter::None: return true;
        case SearchTypeFilter::Folder: return isDir;
        case SearchTypeFilter::File: return !isDir;
        case SearchTypeFilter::Image:
            if (isDir) return false;
            return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
                   ext == L".gif" || ext == L".webp" || ext == L".tif" || ext == L".tiff" ||
                   ext == L".heic" || ext == L".heif" || ext == L".ico" || ext == L".svg" || ext == L".psd";
        case SearchTypeFilter::Video:
            if (isDir) return false;
            return ext == L".mp4" || ext == L".mkv" || ext == L".mov" || ext == L".avi" ||
                   ext == L".webm" || ext == L".wmv" || ext == L".flv" || ext == L".m4v" || ext == L".ts";
        case SearchTypeFilter::Audio:
            if (isDir) return false;
            return ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".m4a" ||
                   ext == L".aac" || ext == L".ogg" || ext == L".opus" || ext == L".wma";
        case SearchTypeFilter::Document:
            if (isDir) return false;
            return ext == L".pdf" || ext == L".doc" || ext == L".docx" || ext == L".xls" ||
                   ext == L".xlsx" || ext == L".ppt" || ext == L".pptx" || ext == L".txt" ||
                   ext == L".md" || ext == L".rtf" || ext == L".odt" || ext == L".csv";
        case SearchTypeFilter::Archive:
            if (isDir) return false;
            return ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" ||
                   ext == L".gz" || ext == L".tgz" || ext == L".bz2" || ext == L".xz" || ext == L".zst";
        case SearchTypeFilter::Code:
            if (isDir) return false;
            return ext == L".c" || ext == L".h" || ext == L".cpp" || ext == L".hpp" || ext == L".cc" ||
                   ext == L".py" || ext == L".js" || ext == L".ts" || ext == L".tsx" || ext == L".jsx" ||
                   ext == L".rs" || ext == L".go" || ext == L".java" || ext == L".cs" || ext == L".html" ||
                   ext == L".css" || ext == L".json" || ext == L".xml" || ext == L".yaml" || ext == L".yml" ||
                   ext == L".sql" || ext == L".ps1" || ext == L".sh" || ext == L".lua" || ext == L".rb";
    }
    return true;
}

bool MatchesParsedSearch(const ParsedSearchQuery& p,
                         const std::wstring& nameLower,
                         const std::wstring& fullPath,
                         bool isDir,
                         uint64_t sizeBytes,
                         const FILETIME& mtime) {
    if (!p.wildcardLower.empty() && !MatchesWildcardI(p.wildcardLower.c_str(), nameLower.c_str())) {
        return false;
    }
    for (const auto& tok : p.nameTokens) {
        if (nameLower.find(tok) == std::wstring::npos) return false;
    }
    if (!p.exts.empty() || p.typeFilter != SearchTypeFilter::None) {
        std::wstring ext = isDir ? L"" : FileExtLower(nameLower);
        if (!p.exts.empty()) {
            if (isDir) return false;
            bool matchExt = false;
            for (const auto& want : p.exts) {
                if (ext == want) { matchExt = true; break; }
            }
            if (!matchExt) return false;
        }
        if (!MatchesTypeFilter(p.typeFilter, ext, isDir)) return false;
    }
    if (p.hasMinSize || p.hasMaxSize) {
        if (isDir) return false;
        if (p.hasMinSize && sizeBytes < p.minSize) return false;
        if (p.hasMaxSize && sizeBytes > p.maxSize) return false;
    }
    if (p.hasMinTime && CompareFileTimes(mtime, p.minTime) < 0) return false;
    if (p.hasMaxTime && CompareFileTimes(mtime, p.maxTime) > 0) return false;
    if (p.tagFilter != 0) {
        uint8_t tag = GetFileTag(fullPath);
        if (p.tagFilter == -1) {
            if (tag == 0) return false;
        } else if (tag != static_cast<uint8_t>(p.tagFilter)) {
            return false;
        }
    }
    return true;
}

int CountPathDepth(const std::wstring& p) {
    int depth = 0;
    for (wchar_t c : p) {
        if (c == L'\\' || c == L'/') depth++;
    }
    return depth;
}

}  // namespace

static bool FlatItemMatchesSearch(const std::wstring& rawQuery, const FinderItem& item) {
    ParsedSearchQuery parsed = ParseSearchQuery(rawQuery);
    if (parsed.Empty()) return true;
    std::wstring nameLow = LowerCaseWin32(item.name);
    return MatchesParsedSearch(parsed, nameLow, item.fullPath, item.isDir, item.sizeBytes, item.modifiedTime);
}

void MacFinderWindow::ExecuteSearchQuery(int paneIdx, const std::wstring& rawQuery) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    FinderTab* tab = pane.ActiveTab();
    if (!tab) return;

    const uint64_t mySearchGen = pane.searchGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    std::wstring q = TrimWs(rawQuery);
    tab->searchQuery = q;

    bool wantPc = false;
    bool wantFlatOnly = false;
    bool wantRecursive = false;
    std::wstring effectiveQuery = q;

    if (q.size() >= 3 && _wcsnicmp(q.c_str(), L"pc:", 3) == 0) {
        wantPc = true;
        effectiveQuery = TrimWs(q.substr(3));
    } else if (!q.empty() && q[0] == L'=') {
        wantFlatOnly = true;
        effectiveQuery = TrimWs(q.substr(1));
    } else if (!q.empty() && q[0] == L'*' && q.find(L'.') == std::wstring::npos) {
        // Explicit "*query" prefix (not a glob like "*.pdf")
        wantRecursive = IsRealDirectoryPath(tab->currentPath);
        effectiveQuery = TrimWs(q.substr(1));
    } else if (IsVirtualThisPc(tab->currentPath) && q.size() >= 2) {
        wantPc = true;
    } else if (IsRealDirectoryPath(tab->currentPath) && q.size() >= 2 && !wantFlatOnly) {
        // Default in any real directory: search subfolders recursively!
        wantRecursive = true;
    }

    ParsedSearchQuery parsed = ParseSearchQuery(effectiveQuery);
    if (!wantPc && !wantFlatOnly && IsRealDirectoryPath(tab->currentPath) &&
        (effectiveQuery.size() >= 2 || parsed.HasFilters())) {
        wantRecursive = true;
    }

    if (wantPc && !effectiveQuery.empty() && usnindex::GlobalIndex().IsReady()) {
        tab->globalSearchMode = true;
        usnindex::GlobalIndex().TriggerRefreshIfStale(30000);
        std::wstring usnText;
        for (size_t i = 0; i < parsed.nameTokens.size(); i++) {
            if (i > 0) usnText.push_back(L' ');
            usnText += parsed.nameTokens[i];
        }
        auto hits = usnindex::GlobalIndex().Search(usnText.empty() ? effectiveQuery : usnText,
                                                   L"", nullptr, 0, parsed.HasFilters() ? 2000 : 500, tab->showHidden);

        tab->items.clear();
        tab->items.reserve(hits.size());
        for (auto& h : hits) {
            std::wstring nLow = LowerCaseWin32(h.name);
            if (!MatchesParsedSearch(parsed, nLow, h.fullPath, h.isDir, h.sizeBytes, h.mtime)) continue;
            FinderItem it;
            it.name = std::move(h.name);
            it.fullPath = std::move(h.fullPath);
            it.extraColumn = std::move(h.dir);
            it.sizeBytes = h.sizeBytes;
            it.modifiedTime = h.mtime;
            it.isDir = h.isDir;
            it.isSearchResult = true;
            it.isPreviewable = !it.isDir && IsPreviewableMediaExt(it.name);
            it.iconIndex = CachedGenericExtIcon(it.name, it.isDir, it.typeLabel);
            it.needsAsyncIcon = it.isPreviewable;
            tab->items.push_back(std::move(it));
            if (tab->items.size() >= 500) break;
        }
        RebuildVisibleItems(paneIdx);
        SetupListViewColumns(paneIdx, false);
        PopulateListView(paneIdx, L"", true);
        StartAsyncItemMediaWorker(paneIdx);
        RenderChrome();
        return;
    }

    if (wantRecursive && !parsed.Empty()) {
        tab->globalSearchMode = true;
        const std::wstring rootPath = NormalizeDirectoryPath(tab->currentPath);
        const bool showHidden = tab->showHidden;

        // Stage 1: instant USN hits (if ready and text tokens are present)
        std::vector<FinderItem> seedItems;
        std::unordered_set<std::wstring> seenLower;
        if (!parsed.nameTokens.empty() && parsed.wildcardLower.empty() && usnindex::GlobalIndex().IsReady()) {
            usnindex::GlobalIndex().TriggerRefreshIfStale(30000);
            std::wstring usnText;
            for (size_t i = 0; i < parsed.nameTokens.size(); i++) {
                if (i > 0) usnText.push_back(L' ');
                usnText += parsed.nameTokens[i];
            }
            auto hits = usnindex::GlobalIndex().Search(usnText, rootPath, nullptr, 0,
                                                       parsed.HasFilters() ? 2000 : 500, showHidden);
            seedItems.reserve(hits.size());
            for (auto& h : hits) {
                std::wstring nLow = LowerCaseWin32(h.name);
                if (!MatchesParsedSearch(parsed, nLow, h.fullPath, h.isDir, h.sizeBytes, h.mtime)) continue;
                std::wstring key = LowerCaseWin32(h.fullPath);
                if (!seenLower.insert(key).second) continue;
                FinderItem it;
                it.name = std::move(h.name);
                it.fullPath = std::move(h.fullPath);
                it.extraColumn = std::move(h.dir);
                it.sizeBytes = h.sizeBytes;
                it.modifiedTime = h.mtime;
                it.isDir = h.isDir;
                it.isSearchResult = true;
                it.isPreviewable = !it.isDir && IsPreviewableMediaExt(it.name);
                it.iconIndex = CachedGenericExtIcon(it.name, it.isDir, it.typeLabel);
                it.needsAsyncIcon = it.isPreviewable;
                seedItems.push_back(std::move(it));
                if (seedItems.size() >= 500) break;
            }
            tab->items = seedItems;
            RebuildVisibleItems(paneIdx);
            SetupListViewColumns(paneIdx, false);
            PopulateListView(paneIdx, L"", true);
            StartAsyncItemMediaWorker(paneIdx);
            RenderChrome();
        }

        // Stage 2: live cancellable recursive walk (guarantees freshly created/nested files are always found!)
        HWND notify = m_hwnd;
        std::thread([this, paneIdx, mySearchGen, notify, rootPath, effectiveQuery, parsed, showHidden,
                     seedItems = std::move(seedItems), seenLower = std::move(seenLower)]() mutable {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

            constexpr size_t kMaxHits = 500;
            constexpr size_t kMaxScanned = 80000;
            std::vector<FinderItem> merged = std::move(seedItems);
            std::vector<std::wstring> queue;
            queue.reserve(256);
            queue.push_back(rootPath);
            size_t qIdx = 0;
            size_t scanned = 0;
            bool foundNew = false;
            const bool initialEmpty = merged.empty();

            while (qIdx < queue.size() && merged.size() < kMaxHits && scanned < kMaxScanned) {
                if (m_panes[paneIdx].searchGen.load(std::memory_order_acquire) != mySearchGen) return;
                std::wstring curDir = std::move(queue[qIdx++]);
                std::wstring pat = curDir;
                if (!pat.empty() && pat.back() != L'\\' && pat.back() != L'/') pat.push_back(L'\\');
                pat.push_back(L'*');

                WIN32_FIND_DATAW fd{};
                HANDLE hFind = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &fd,
                                                FindExSearchNameMatch, nullptr,
                                                FIND_FIRST_EX_LARGE_FETCH);
                if (hFind == INVALID_HANDLE_VALUE) continue;
                do {
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                    scanned++;
                    const bool isHidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
                    if (isHidden && !showHidden) continue;

                    std::wstring full = curDir;
                    if (!full.empty() && full.back() != L'\\' && full.back() != L'/') full.push_back(L'\\');
                    full += fd.cFileName;

                    const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    const bool isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                    if (isDir && !isReparse) {
                        queue.push_back(full);
                    }

                    ULARGE_INTEGER sz{};
                    sz.LowPart = fd.nFileSizeLow;
                    sz.HighPart = fd.nFileSizeHigh;
                    uint64_t fsize = isDir ? 0 : sz.QuadPart;

                    std::wstring nameLower = LowerCaseWin32(fd.cFileName);
                    if (MatchesParsedSearch(parsed, nameLower, full, isDir, fsize, fd.ftLastWriteTime)) {
                        std::wstring key = LowerCaseWin32(full);
                        if (seenLower.insert(key).second) {
                            FinderItem it;
                            it.name = fd.cFileName;
                            it.fullPath = std::move(full);
                            it.extraColumn = curDir;
                            it.isDir = isDir;
                            it.isHidden = isHidden;
                            it.sizeBytes = fsize;
                            it.modifiedTime = fd.ftLastWriteTime;
                            it.isSearchResult = true;
                            it.isPreviewable = !isDir && IsPreviewableMediaExt(it.name);
                            it.iconIndex = CachedGenericExtIcon(it.name, isDir, it.typeLabel);
                            it.needsAsyncIcon = it.isPreviewable;
                            merged.push_back(std::move(it));
                            foundNew = true;
                            if (merged.size() >= kMaxHits) break;
                        }
                    }
                } while (FindNextFileW(hFind, &fd) && scanned < kMaxScanned);
                FindClose(hFind);
            }

            if (m_panes[paneIdx].searchGen.load(std::memory_order_acquire) != mySearchGen) return;
            if (!foundNew && !initialEmpty) return;

            std::sort(merged.begin(), merged.end(), [](const FinderItem& a, const FinderItem& b) {
                int da = CountPathDepth(a.extraColumn);
                int db = CountPathDepth(b.extraColumn);
                if (da != db) return da < db;
                if (a.isDir != b.isDir) return a.isDir;
                return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
            });

            {
                std::lock_guard<std::mutex> lock(m_searchMu);
                m_pendingSearches.push_back({paneIdx, mySearchGen, rootPath, effectiveQuery, std::move(merged)});
            }
            if (IsWindow(notify)) PostMessageW(notify, WM_APP_SEARCH_READY, 0, 0);
        }).detach();
        return;
    }

    if (tab->globalSearchMode) {
        tab->globalSearchMode = false;
        RefreshPane(paneIdx, L"", false, true);
        return;
    }

    if (wantFlatOnly) {
        tab->searchQuery = effectiveQuery;
    }
    RebuildVisibleItems(paneIdx);
    SetupListViewColumns(paneIdx, false);
    PopulateListView(paneIdx, L"", false);
    StartAsyncItemMediaWorker(paneIdx);
    RenderChrome();
}

void MacFinderWindow::ApplyViewMode(ViewMode mode) {
    FinderPane& pane = ActivePane();
    FinderTab* tab = pane.ActiveTab();
    bool changed = tab && (tab->viewMode != mode);
    if (tab) tab->viewMode = mode;
    if (!pane.list) return;

    if (mode == ViewMode::Photos) {
        EnsurePhotosView(m_activePane);
        if (pane.photosView && tab) {
            pane.photosView->SetItems(tab->items, tab->visibleIndices, true);
        }
        LayoutChildren();
        return;
    }

    if (mode == ViewMode::Grid) EnsureGridImageList();
    else ApplyDetailsZoom();
    DWORD lvView = (mode == ViewMode::Grid) ? LV_VIEW_ICON : LV_VIEW_DETAILS;
    SendMessageW(pane.list, LVM_SETVIEW, lvView, 0);
    LayoutChildren();

    if (changed && tab) {
        PopulateListView(m_activePane, L"", false);
        StartAsyncItemMediaWorker(m_activePane);
    }
}

bool MacFinderWindow::SelectItemByName(int paneIdx, const std::wstring& name, bool centerAndFocus) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    const FinderTab* tab = pane.ActiveTab();
    if (!tab || !pane.list || name.empty()) return false;
    for (int row = 0; row < static_cast<int>(tab->visibleIndices.size()); row++) {
        const FinderItem* item = ItemAtVisibleRow(tab, row);
        if (!item) continue;
        if (_wcsicmp(item->name.c_str(), name.c_str()) == 0) {
            ListView_SetItemState(pane.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(pane.list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetSelectionMark(pane.list, row);
            ListView_EnsureVisible(pane.list, row, FALSE);

            RECT ir{};
            RECT cr{};
            if (ListView_GetItemRect(pane.list, row, &ir, LVIR_BOUNDS) &&
                GetClientRect(pane.list, &cr)) {
                int headerH = 0;
                if (tab->viewMode == ViewMode::Details) {
                    HWND hdr = ListView_GetHeader(pane.list);
                    if (hdr) {
                        RECT hr{};
                        if (GetWindowRect(hdr, &hr)) {
                            headerH = hr.bottom - hr.top;
                        }
                    }
                }
                int itemH = ir.bottom - ir.top;
                int viewH = cr.bottom - headerH;
                if (itemH > 0 && viewH > itemH) {
                    int targetTop = headerH + (viewH - itemH) / 2;
                    int dy = ir.top - targetTop;
                    if (std::abs(dy) > itemH / 2) {
                        ListView_Scroll(pane.list, 0, dy);
                        ListView_EnsureVisible(pane.list, row, FALSE);
                    }
                }
            }

            if (centerAndFocus) {
                SetFocus(pane.list);
                UpdatePreviewForSelection(true);
            }
            return true;
        }
    }
    return false;
}

void MacFinderWindow::StartAsyncItemMediaWorker(int paneIdx) {
    if (paneIdx < 0) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    const FinderTab* tab = pane.ActiveTab();
    if (!tab || IsVirtualThisPc(tab->currentPath) || IsVirtualRecycleBin(tab->currentPath) ||
        IsArchiveUri(tab->currentPath)) {
        pane.thumbGen.fetch_add(1, std::memory_order_release);
        return;
    }

    struct WorkItem {
        int itemIdx = -1;
        std::wstring fullPath;
        uint64_t sizeBytes = 0;
        FILETIME mtime{};
        bool isDir = false;
        bool needThumb = false;
        bool needIcon = false;
        bool visible = false;
    };

    const bool wantGridThumbs = (tab->viewMode == ViewMode::Grid);
    const int tilePx = m_gridTilePx;
    const int visFrom = std::max(0, pane.cacheHintFrom - 8);
    const int visTo = pane.cacheHintTo + 16;

    std::vector<WorkItem> jobs;
    jobs.reserve(tab->visibleIndices.size());

    for (int row = 0; row < static_cast<int>(tab->visibleIndices.size()); row++) {
        int visIdx = tab->visibleIndices[row];
        const auto& item = tab->items[visIdx];
        bool wantThumb = wantGridThumbs && item.isPreviewable && item.gridImageIndex < 0;
        bool wantIcon = item.needsAsyncIcon;
        if (wantThumb || wantIcon) {
            bool isVis = (row >= visFrom && row <= visTo);
            jobs.push_back({visIdx, item.fullPath, item.sizeBytes, item.modifiedTime,
                            item.isDir, wantThumb, wantIcon, isVis});
        }
    }
    if (jobs.empty()) return;

    // Prioritize visible rows first so thumbnails pop in instantly while scrolling.
    std::stable_partition(jobs.begin(), jobs.end(), [](const WorkItem& w) { return w.visible; });

    const uint64_t gen = pane.thumbGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    HWND notify = m_hwnd;

    std::thread([this, paneIdx, gen, notify, wantGridThumbs, tilePx, jobs = std::move(jobs)]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        std::vector<AsyncThumbUpdate> batch;
        batch.reserve(8);

        for (const auto& j : jobs) {
            if (m_panes[paneIdx].thumbGen.load(std::memory_order_acquire) != gen) break;

            AsyncThumbUpdate upd;
            upd.paneIdx = paneIdx;
            upd.gen = gen;
            upd.itemIndex = j.itemIdx;
            if (j.needIcon) {
                upd.sysIconIndex = FetchExactSystemIconIndex(j.fullPath, j.isDir);
            }
            if (wantGridThumbs && j.needThumb) {
                upd.tileBitmap = LoadOrBuildThumbTile(j.fullPath, j.sizeBytes, j.mtime, tilePx);
            }

            if (upd.sysIconIndex >= 0 || upd.tileBitmap != nullptr) {
                batch.push_back(upd);
            }
            if (batch.size() >= 8) {
                {
                    std::lock_guard<std::mutex> lock(m_thumbMu);
                    m_pendingThumbs.insert(m_pendingThumbs.end(), batch.begin(), batch.end());
                }
                batch.clear();
                if (IsWindow(notify)) PostMessageW(notify, WM_APP_THUMBS_READY, 0, 0);
            }
        }

        if (!batch.empty() && m_panes[paneIdx].thumbGen.load(std::memory_order_acquire) == gen) {
            {
                std::lock_guard<std::mutex> lock(m_thumbMu);
                m_pendingThumbs.insert(m_pendingThumbs.end(), batch.begin(), batch.end());
            }
            if (IsWindow(notify)) PostMessageW(notify, WM_APP_THUMBS_READY, 0, 0);
        }

        CoUninitialize();
    }).detach();
}

void MacFinderWindow::ApplyCompletedThumbs() {
    std::vector<AsyncThumbUpdate> ready;
    {
        std::lock_guard<std::mutex> lock(m_thumbMu);
        ready.swap(m_pendingThumbs);
    }
    if (ready.empty()) return;

    std::unordered_map<int, int> rowMap[2];
    bool rowMapBuilt[2]{false, false};
    int minDirty[2]{INT_MAX, INT_MAX};
    int maxDirty[2]{-1, -1};

    for (auto& u : ready) {
        if (u.paneIdx < 0 || u.paneIdx > 1) {
            if (u.tileBitmap) DeleteObject(u.tileBitmap);
            continue;
        }
        FinderPane& pane = m_panes[u.paneIdx];
        FinderTab* tab = pane.ActiveTab();
        if (!tab || !pane.list || u.gen != pane.thumbGen.load(std::memory_order_acquire) ||
            u.itemIndex < 0 || u.itemIndex >= static_cast<int>(tab->items.size())) {
            if (u.tileBitmap) DeleteObject(u.tileBitmap);
            continue;
        }

        if (!rowMapBuilt[u.paneIdx]) {
            rowMap[u.paneIdx].reserve(tab->visibleIndices.size());
            for (int r = 0; r < static_cast<int>(tab->visibleIndices.size()); r++) {
                rowMap[u.paneIdx][tab->visibleIndices[r]] = r;
            }
            rowMapBuilt[u.paneIdx] = true;
        }

        auto& item = tab->items[u.itemIndex];
        item.needsAsyncIcon = false;
        if (u.sysIconIndex >= 0) item.iconIndex = u.sysIconIndex;
        if (u.tileBitmap) {
            EnsureGridImageList();
            if (m_gridImageList) {
                int imgIdx = ImageList_Add(m_gridImageList, u.tileBitmap, nullptr);
                if (imgIdx >= 0) item.gridImageIndex = imgIdx;
            }
            DeleteObject(u.tileBitmap);
            u.tileBitmap = nullptr;
        }

        if (auto it = rowMap[u.paneIdx].find(u.itemIndex); it != rowMap[u.paneIdx].end()) {
            minDirty[u.paneIdx] = std::min(minDirty[u.paneIdx], it->second);
            maxDirty[u.paneIdx] = std::max(maxDirty[u.paneIdx], it->second);
        }
    }

    for (int p = 0; p < 2; p++) {
        if (maxDirty[p] >= minDirty[p] && m_panes[p].list) {
            ListView_RedrawItems(m_panes[p].list, minDirty[p], maxDirty[p]);
        }
    }
}

void MacFinderWindow::UpdatePreviewForSelection(bool forceReload) {
    bool wasVisible = IsPreviewPaneVisible();
    auto sel = GetSelectedItems(m_activePane);

    if (sel.size() != 1 || sel[0].isDir || sel[0].isDrive || sel[0].isRecycleItem ||
        sel[0].isArchiveEntry || !sel[0].isPreviewable) {
        bool cleared = !m_previewPath.empty();
        m_previewPath.clear();
        m_previewPixels.clear();
        m_previewBitmap.Reset();
        m_previewPxW = m_previewPxH = m_previewOrigW = m_previewOrigH = 0;
        m_previewLoading = false;
        m_previewGen.fetch_add(1, std::memory_order_release);
        if (wasVisible != IsPreviewPaneVisible()) LayoutChildren();
        if (cleared || wasVisible != IsPreviewPaneVisible()) RenderChrome();
        return;
    }

    const FinderItem& item = sel[0];
    if (!forceReload && _wcsicmp(m_previewPath.c_str(), item.fullPath.c_str()) == 0) {
        if (wasVisible != IsPreviewPaneVisible()) { LayoutChildren(); RenderChrome(); }
        return;
    }

    m_previewPath = item.fullPath;
    m_previewItemMeta = item;
    m_previewPixels.clear();
    m_previewBitmap.Reset();
    m_previewPxW = m_previewPxH = m_previewOrigW = m_previewOrigH = 0;
    m_previewLoading = true;

    if (wasVisible != IsPreviewPaneVisible()) LayoutChildren();
    RenderChrome();

    const uint64_t gen = m_previewGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    std::wstring path = item.fullPath;
    HWND notify = m_hwnd;
    const int targetPx = macui::DipToPx(440.0f, m_dpiScale);

    std::thread([this, gen, path, targetPx, notify]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        AsyncPreviewResult res;
        res.gen = gen;
        res.fullPath = path;
        QueryImageDimensions(path, res.origW, res.origH);
        HBITMAP hBmp = DecodeEmbeddedPreviewHBitmap(path, targetPx);
        if (!hBmp) hBmp = LoadShellThumbnailHBitmap(path, targetPx);
        if (hBmp) {
            res.bgraPixels = ExtractBgraPixels(hBmp, res.pxW, res.pxH);
            DeleteObject(hBmp);
        }
        {
            std::lock_guard<std::mutex> lock(m_previewMu);
            m_pendingPreview = std::move(res);
        }
        if (IsWindow(notify)) PostMessageW(notify, WM_APP_PREVIEW_READY, 0, 0);
        CoUninitialize();
    }).detach();
}

void MacFinderWindow::ApplyCompletedPreview() {
    AsyncPreviewResult res;
    {
        std::lock_guard<std::mutex> lock(m_previewMu);
        res = std::move(m_pendingPreview);
    }
    if (res.gen != m_previewGen.load(std::memory_order_acquire)) return;
    if (_wcsicmp(res.fullPath.c_str(), m_previewPath.c_str()) != 0) return;

    m_previewLoading = false;
    m_previewPixels = std::move(res.bgraPixels);
    m_previewPxW = res.pxW;
    m_previewPxH = res.pxH;
    m_previewOrigW = res.origW;
    m_previewOrigH = res.origH;
    m_previewBitmap.Reset();
    RenderChrome();
}

void MacFinderWindow::BeginAddressEdit() {
    const FinderTab* tab = ActiveTab();
    if (!tab || !m_addressEdit) return;
    m_addressEditing = true;
    SetWindowTextW(m_addressEdit, IsVirtualThisPc(tab->currentPath) ? L"" : tab->currentPath.c_str());
    ShowWindow(m_addressEdit, SW_SHOW);
    SetFocus(m_addressEdit);
    SendMessageW(m_addressEdit, EM_SETSEL, 0, -1);
    RenderChrome();
}

void MacFinderWindow::RunAddressBarCommand(const std::wstring& cmdLine, const std::wstring& cwd) {
    std::wstring trimmed = TrimWs(cmdLine);
    if (trimmed.empty()) return;
    std::wstring workDir = IsRealDirectoryPath(cwd) ? NormalizeDirectoryPath(cwd) : L"";
    std::wstring exe, args;

    if (trimmed[0] == L'"') {
        size_t close = trimmed.find(L'"', 1);
        if (close != std::wstring::npos) {
            exe = trimmed.substr(1, close - 1);
            args = TrimWs(trimmed.substr(close + 1));
        } else {
            exe = trimmed.substr(1);
        }
    } else {
        size_t sp = trimmed.find_first_of(L" \t");
        if (sp == std::wstring::npos) {
            exe = trimmed;
        } else {
            exe = trimmed.substr(0, sp);
            args = TrimWs(trimmed.substr(sp + 1));
        }
    }

    std::wstring exeLow = ToLower(exe);
    if (exeLow == L"wt" || exeLow == L"wt.exe") {
        exe = L"wt.exe";
        if (!workDir.empty() && args.find(L"-d ") == std::wstring::npos) {
            args = L"-d \"" + workDir + L"\"" + (args.empty() ? L"" : (L" " + args));
        }
    } else if (exeLow == L"cmd" || exeLow == L"cmd.exe") {
        exe = L"cmd.exe";
        if (args.empty()) args = L"/K";
    } else if (exeLow == L"powershell" || exeLow == L"powershell.exe" || exeLow == L"pwsh" || exeLow == L"pwsh.exe") {
        if (args.empty()) args = L"-NoExit";
    }

    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.hwnd = m_hwnd;
    sei.lpVerb = L"open";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

void MacFinderWindow::CommitAddressEdit() {
    if (!m_addressEditing || !m_addressEdit) return;
    WCHAR buf[1024]{};
    GetWindowTextW(m_addressEdit, buf, ARRAYSIZE(buf));
    m_addressEditing = false;
    ShowWindow(m_addressEdit, SW_HIDE);
    if (ActivePane().list) SetFocus(ActivePane().list);

    std::wstring raw = TrimWs(buf);
    if (raw.empty()) {
        RenderChrome();
        return;
    }

    if (LooksLikeNavigableInput(raw)) {
        NavigateCurrent(raw, true);
        return;
    }

    // Check if it resolves to a real folder/file relative to current directory.
    const FinderTab* tab = ActiveTab();
    std::wstring cwd = (tab && IsRealDirectoryPath(tab->currentPath)) ? tab->currentPath : L"";
    if (!cwd.empty()) {
        std::wstring cand = cwd + (cwd.back() == L'\\' ? L"" : L"\\") + raw;
        DWORD attr = GetFileAttributesW(cand.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            NavigateCurrent(cand, true);
            return;
        }
    }

    // Otherwise execute as a command in the current directory (e.g. wt, cmd, powershell, code .).
    RunAddressBarCommand(raw, cwd);
    RenderChrome();
}

void MacFinderWindow::CancelAddressEdit() {
    if (!m_addressEditing) return;
    m_addressEditing = false;
    if (m_addressEdit) ShowWindow(m_addressEdit, SW_HIDE);
    if (ActivePane().list && GetFocus() == m_addressEdit) SetFocus(ActivePane().list);
    RenderChrome();
}

void MacFinderWindow::FocusSearchBox() {
    if (!m_searchEdit) return;
    SetFocus(m_searchEdit);
    SendMessageW(m_searchEdit, EM_SETSEL, 0, -1);
    RenderChrome();
}

std::vector<FinderItem> MacFinderWindow::GetSelectedItems(int paneIdx) const {
    std::vector<FinderItem> res;
    if (paneIdx < 0) paneIdx = m_activePane;
    const FinderPane& pane = m_panes[paneIdx];
    const FinderTab* tab = pane.ActiveTab();
    if (!tab) return res;
    if (tab->viewMode == ViewMode::Photos && pane.photosView) {
        return pane.photosView->GetSelectedItems();
    }
    if (!pane.list) return res;
    int idx = -1;
    while ((idx = ListView_GetNextItem(pane.list, idx, LVNI_SELECTED)) != -1) {
        if (const FinderItem* it = ItemAtVisibleRow(tab, idx)) {
            res.push_back(*it);
        }
    }
    return res;
}

std::vector<std::wstring> MacFinderWindow::GetSelectedPaths(int paneIdx) const {
    std::vector<std::wstring> paths;
    for (const auto& it : GetSelectedItems(paneIdx)) {
        if (!it.fullPath.empty()) paths.push_back(it.fullPath);
    }
    return paths;
}

void MacFinderWindow::ToggleQuickLook() {
    auto sel = GetSelectedItems(m_activePane);
    if (sel.empty()) {
        if (m_quickLook && m_quickLook->IsVisible()) m_quickLook->Hide();
        return;
    }
    if (!m_quickLook) m_quickLook = std::make_unique<QuickLookWindow>();
    m_quickLook->ShowOrToggle(
        m_hwnd,
        sel.front(),
        [this](int delta) { StepSelectionForQuickLook(delta); },
        [this](const std::wstring&) { OpenSelection(); });
}

void MacFinderWindow::StepSelectionForQuickLook(int delta) {
    FinderPane& pane = ActivePane();
    const FinderTab* tab = pane.ActiveTab();
    if (!tab) return;
    if (tab->viewMode == ViewMode::Photos && pane.photosView) {
        FinderItem nextItem;
        if (pane.photosView->StepSelection(delta, nextItem) && m_quickLook && m_quickLook->IsVisible()) {
            m_quickLook->UpdateItem(nextItem);
        }
        RenderChrome();
        return;
    }
    if (!pane.list || tab->visibleIndices.empty()) return;
    int cur = ListView_GetNextItem(pane.list, -1, LVNI_FOCUSED);
    if (cur < 0) cur = ListView_GetNextItem(pane.list, -1, LVNI_SELECTED);
    int count = static_cast<int>(tab->visibleIndices.size());
    int next = std::clamp((cur < 0 ? 0 : cur + delta), 0, count - 1);
    if (next == cur && cur >= 0) return;
    ListView_SetItemState(pane.list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(pane.list, next, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetSelectionMark(pane.list, next);
    ListView_EnsureVisible(pane.list, next, FALSE);
    if (m_quickLook && m_quickLook->IsVisible()) {
        if (const FinderItem* nextIt = ItemAtVisibleRow(tab, next)) {
            m_quickLook->UpdateItem(*nextIt);
        }
    }
    RenderChrome();
}

void MacFinderWindow::OpenSelection() {
    auto sel = GetSelectedItems(m_activePane);
    if (sel.empty()) return;
    const auto& first = sel.front();
    if (first.isRecycleItem) {
        OpenItemDefault(m_hwnd, first);
        return;
    }
    if (first.isDir || first.isDrive) {
        NavigateCurrent(first.fullPath, true);
        return;
    }
    if (sel.size() == 1 && !first.isArchiveEntry && IsBrowsableArchiveExt(first.fullPath)) {
        NavigateCurrent(MakeArchiveUri(first.fullPath, L""), true);
        return;
    }
    for (const auto& it : sel) {
        OpenItemDefault(m_hwnd, it);
    }
}

void MacFinderWindow::CopySelection(bool cut) {
    const FinderTab* tab = ActiveTab();
    if (!tab || IsVirtualThisPc(tab->currentPath) || IsVirtualRecycleBin(tab->currentPath) ||
        IsArchiveUri(tab->currentPath)) return;
    auto paths = GetSelectedPaths(m_activePane);
    if (!paths.empty()) SetClipboardFiles(m_hwnd, paths, cut);
}

void MacFinderWindow::PasteIntoCurrent() {
    const FinderTab* tab = ActiveTab();
    if (!tab || !IsRealDirectoryPath(tab->currentPath)) return;

    if (HasClipboardFiles()) {
        if (!OpenClipboard(m_hwnd)) return;
        std::vector<std::wstring> paths;
        bool isCut = false;
        if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
            auto* df = reinterpret_cast<HDROP>(hDrop);
            UINT count = DragQueryFileW(df, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; i++) {
                UINT len = DragQueryFileW(df, i, nullptr, 0);
                if (len > 0) {
                    std::wstring p(len, L'\0');
                    DragQueryFileW(df, i, p.data(), len + 1);
                    paths.push_back(std::move(p));
                }
            }
        }
        UINT fmtEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        if (HANDLE hEff = GetClipboardData(fmtEffect)) {
            if (const auto* eff = static_cast<const DWORD*>(GlobalLock(hEff))) {
                isCut = ((*eff & DROPEFFECT_MOVE) != 0);
                GlobalUnlock(hEff);
            }
        }
        CloseClipboard();

        if (!paths.empty()) {
            std::vector<std::pair<std::wstring, std::wstring>> ops;
            if (FastCopyOrMove(m_hwnd, paths, tab->currentPath, isCut, &ops)) {
                if (!ops.empty()) {
                    m_undoStack.Push({isCut ? UndoActionKind::Move : UndoActionKind::Copy, std::move(ops)});
                }
                if (isCut && OpenClipboard(m_hwnd)) {
                    EmptyClipboard();
                    CloseClipboard();
                }
                RefreshCurrent();
            }
        }
        return;
    }

    // Paste screenshot image or text directly as a file!
    std::wstring created;
    if (PasteClipboardAsFile(m_hwnd, tab->currentPath, created) && !created.empty()) {
        m_undoStack.Push({UndoActionKind::CreateItem, {{L"", created}}});
        RefreshCurrent(BaseNameFromPath(created));
    }
}

void MacFinderWindow::DeleteSelection(bool permanent) {
    const FinderTab* tab = ActiveTab();
    if (!tab || IsVirtualThisPc(tab->currentPath) || IsArchiveUri(tab->currentPath)) return;
    auto sel = GetSelectedItems(m_activePane);
    if (sel.empty()) return;

    if (IsVirtualRecycleBin(tab->currentPath)) {
        POINT pt{};
        GetCursorPos(&pt);
        ShowContextMenuAt(m_activePane, pt);
        return;
    }

    auto paths = GetSelectedPaths(m_activePane);
    if (paths.empty()) return;
    bool ok = permanent ? FastPermanentDelete(m_hwnd, paths) : DeleteFiles(m_hwnd, paths, false);
    if (ok) RefreshCurrent();
}

void MacFinderWindow::RenameSelection() {
    FinderPane& pane = ActivePane();
    const FinderTab* tab = pane.ActiveTab();
    if (!tab || !pane.list || IsVirtualThisPc(tab->currentPath) ||
        IsVirtualRecycleBin(tab->currentPath) || IsArchiveUri(tab->currentPath)) return;
    auto sel = GetSelectedItems(m_activePane);
    if (sel.size() >= 2) {
        BulkRenameSelection();
        return;
    }
    int idx = ListView_GetNextItem(pane.list, -1, LVNI_SELECTED);
    if (idx >= 0) {
        SetForegroundWindow(m_hwnd);
        SetFocus(pane.list);
        ListView_EditLabel(pane.list, idx);
    }
}

void MacFinderWindow::BulkRenameSelection() {
    auto sel = GetSelectedItems(m_activePane);
    if (sel.empty()) return;
    std::vector<std::pair<std::wstring, std::wstring>> pairs;
    if (ShowBulkRenameDialog(m_hwnd, sel, pairs) && !pairs.empty()) {
        m_undoStack.Push({UndoActionKind::BulkRename, std::move(pairs)});
        RefreshCurrent();
    }
}

void MacFinderWindow::CalculateSelectedFolderSizes() {
    const int paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    auto sel = GetSelectedItems(paneIdx);
    const uint64_t dirGen = pane.dirGen.load(std::memory_order_acquire);
    HWND notify = m_hwnd;

    for (const auto& item : sel) {
        if (!item.isDir || item.isDrive || item.isRecycleItem || item.isArchiveEntry) continue;
        std::wstring path = item.fullPath;
        std::thread([this, paneIdx, dirGen, notify, path]() {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            FolderSizeResult r = CalculateFolderSize(path, &m_panes[paneIdx].dirGen, dirGen);
            if (r.cancelled) return;
            {
                std::lock_guard<std::mutex> lock(m_folderSizeMu);
                m_pendingFolderSizes.push_back({paneIdx, dirGen, path, r.totalBytes});
            }
            if (IsWindow(notify)) PostMessageW(notify, WM_APP_FOLDER_SIZE_READY, 0, 0);
        }).detach();
    }
}

void MacFinderWindow::CreateFolderAndRename() {
    const FinderTab* tab = ActiveTab();
    if (!tab || !IsRealDirectoryPath(tab->currentPath)) return;
    std::wstring created = CreateNewFolder(tab->currentPath);
    if (!created.empty()) {
        std::wstring full = NormalizeDirectoryPath(tab->currentPath);
        if (full.back() != L'\\') full.push_back(L'\\');
        full += created;
        m_undoStack.Push({UndoActionKind::CreateItem, {{L"", full}}});
        RefreshCurrent(created);
    }
}

void MacFinderWindow::CreateTextFileAndSelect() {
    const FinderTab* tab = ActiveTab();
    if (!tab || !IsRealDirectoryPath(tab->currentPath)) return;
    std::wstring created = CreateNewTextFile(tab->currentPath);
    if (!created.empty()) {
        std::wstring full = NormalizeDirectoryPath(tab->currentPath);
        if (full.back() != L'\\') full.push_back(L'\\');
        full += created;
        m_undoStack.Push({UndoActionKind::CreateItem, {{L"", full}}});
        RefreshCurrent(created);
    }
}

void MacFinderWindow::HandleFileDrop(int paneIdx, HDROP hDrop, POINT clientPt, bool fromList) {
    if (paneIdx < 0 || paneIdx > 1) paneIdx = m_activePane;
    FinderPane& pane = m_panes[paneIdx];
    FinderTab* tab = pane.ActiveTab();
    std::wstring target = (tab && IsRealDirectoryPath(tab->currentPath))
        ? NormalizeDirectoryPath(tab->currentPath)
        : std::wstring();

    std::vector<std::wstring> paths;
    if (hDrop) {
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < cnt; i++) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0) continue;
            std::wstring p(len, L'\0');
            if (DragQueryFileW(hDrop, i, p.data(), len + 1) == len) paths.push_back(std::move(p));
        }
    }

    if (fromList && pane.list && tab && !paths.empty()) {
        LVHITTESTINFO ht{};
        ht.pt = clientPt;
        int row = ListView_HitTest(pane.list, &ht);
        if (const FinderItem* hitItem = ItemAtVisibleRow(tab, row)) {
            if (hitItem->isDir && !hitItem->isArchiveEntry && !hitItem->fullPath.empty()) {
                target = NormalizeDirectoryPath(hitItem->fullPath);
            }
        }
    }

    if (hDrop) DragFinish(hDrop);
    if (paths.empty() || target.empty()) return;

    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const std::wstring currentDir = NormalizeDirectoryPath(tab->currentPath);
    if (m_inDragOut && !currentDir.empty() && _wcsicmp(target.c_str(), currentDir.c_str()) == 0) return;

    const bool sameDrive = !target.empty() && towupper(paths[0][0]) == towupper(target[0]);
    const bool move = shift || (!ctrl && sameDrive);

    std::vector<std::wstring> filtered;
    for (const auto& p : paths) {
        std::wstring src = NormalizeDirectoryPath(p);
        if (src.empty() || _wcsicmp(src.c_str(), target.c_str()) == 0) continue;
        std::wstring srcParent = finder::GetParentNavigationPath(src);
        if (move && !srcParent.empty() &&
            _wcsicmp(NormalizeDirectoryPath(srcParent).c_str(), target.c_str()) == 0) continue;
        std::wstring prefix = src;
        if (!prefix.empty() && prefix.back() != L'\\') prefix.push_back(L'\\');
        if (_wcsicmp(target.substr(0, prefix.size()).c_str(), prefix.c_str()) == 0) continue;
        filtered.push_back(p);
    }
    if (filtered.empty()) return;

    std::vector<std::pair<std::wstring, std::wstring>> ops;
    if (FastCopyOrMove(m_hwnd, filtered, target, move, &ops)) {
        if (!ops.empty()) {
            m_undoStack.Push({move ? UndoActionKind::Move : UndoActionKind::Copy, std::move(ops)});
        }
        RefreshPane(paneIdx);
        if (m_dualPane) RefreshPane(1 - paneIdx);
    }
}

void MacFinderWindow::CompressSelection(ArchiveFormat fmt) {
    const FinderTab* tab = ActiveTab();
    if (!tab || !IsRealDirectoryPath(tab->currentPath)) return;
    std::vector<std::wstring> paths = GetSelectedPaths(m_activePane);
    if (paths.empty()) return;
    std::wstring destDir = NormalizeDirectoryPath(tab->currentPath);
    HWND owner = m_hwnd;
    std::thread([owner, paths, destDir, fmt]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (CompressToArchive(owner, paths, destDir, fmt) && owner && IsWindow(owner)) {
            PostMessageW(owner, WM_APP_DIR_CHANGED, 0, 0);
        }
        CoUninitialize();
    }).detach();
}

void MacFinderWindow::ExtractArchiveSelection(const std::wstring& archivePath, const std::wstring& destDir) {
    if (archivePath.empty() || !IsRealDirectoryPath(destDir)) return;
    std::wstring dir = NormalizeDirectoryPath(destDir);
    HWND owner = m_hwnd;
    std::thread([owner, archivePath, dir]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (ExtractArchiveToFolder(owner, archivePath, dir, true) && owner && IsWindow(owner)) {
            PostMessageW(owner, WM_APP_DIR_CHANGED, 0, 0);
        }
        CoUninitialize();
    }).detach();
}

void MacFinderWindow::ShowSelectionProperties() {
    auto sel = GetSelectedItems(m_activePane);
    if (sel.empty() || sel.front().isArchiveEntry) return;
    ShowItemProperties(m_hwnd, sel.front().fullPath);
}

void MacFinderWindow::ShowContextMenuAt(int paneIdx, POINT screenPt) {
    if (m_inContextMenu) return;
    SetActivePane(paneIdx, false);
    const FinderTab* tab = m_panes[paneIdx].ActiveTab();
    if (!tab) return;

    m_inContextMenu = true;
    m_pendingDirRefresh = false;
    m_panes[paneIdx].thumbGen.fetch_add(1, std::memory_order_release);
    m_previewGen.fetch_add(1, std::memory_order_release);

    auto sel = GetSelectedItems(paneIdx);
    const std::wstring currentDir = tab->currentPath;
    if (!sel.empty()) ShowItemMenuAt(paneIdx, sel, currentDir, screenPt);
    else ShowEmptyAreaMenuAt(paneIdx, screenPt);

    m_inContextMenu = false;
    if (m_pendingDirRefresh) {
        m_pendingDirRefresh = false;
        RefreshPane(paneIdx);
    }
}

void MacFinderWindow::ShowItemMenuAt(int paneIdx, const std::vector<FinderItem>& sel,
                                     const std::wstring& currentDir, POINT screenPt) {
    if (sel.empty()) return;

    enum ItemCmd {
        kItemOpen = 1,
        kItemQuickLook,
        kItemOpenNewTab,
        kItemOpenAdmin,
        kItemOpenWith,
        kItemSetWallpaper,
        kItemOpenTerminal,
        kItemCut,
        kItemCopy,
        kItemPasteIntoFolder,
        kItemPasteShortcutIntoFolder,
        kItemCopyPath,
        kItemCalcFolderSize,
        kItemBrowseArchive,
        kItemExtractHere,
        kItemExtractSelected,
        kItemCompressZip,
        kItemCompress7z,
        kItemCompressRar,
        kItemXiaomiShare,
        kItemDefenderScan,
        kItemRename,
        kItemBulkRename,
        kItemDelete,
        kItemShowExplorer,
        kItemProperties,
        kItemRestore,
        kItemDeletePerm,
        kItemEmptyBin,
        kItemTagClear = 100,
        kItemTagBase = 100,
        kItemConvertBase = 200,
    };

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
    const bool single = (sel.size() == 1);
    const FinderItem& lead = sel.front();
    const bool isBin = IsVirtualRecycleBin(currentDir);
    const bool isThisPc = IsVirtualThisPc(currentDir) || lead.isDrive;
    const bool isArch = IsArchiveUri(currentDir);
    std::vector<std::wstring> paths;
    paths.reserve(sel.size());
    for (const auto& it : sel) {
        if (!it.fullPath.empty()) paths.push_back(it.fullPath);
    }
    const bool hasXiaomi = !isArch && !paths.empty() && shellact::IsXiaomiShareAvailable();
    const bool hasDefender = !isArch && !paths.empty() && shellact::IsMicrosoftDefenderScanAvailable();
    const auto convertOpts = (!isArch && !isBin && !isThisPc)
        ? GetConvertOptionsForSelection(sel, lang)
        : std::vector<ConvertOption>{};

    std::vector<macui::GlassMenuItem> items;
    if (isArch) {
        items.push_back(makeIconItem(kItemOpen, maci18n::Pick(lang, L"Open", L"Ouvrir", L"\u6253\u5f00"), L'\uE8E5', L"", true, false, true, false));
        items.push_back(makeIconItem(kItemExtractSelected, maci18n::Pick(
            lang, L"Extract selected to parent folder", L"Extraire la s\u00e9lection ici", L"\u89e3\u538b\u9009\u4e2d\u9879\u5230\u4e0a\u7ea7\u76ee\u5f55"), L'\uF012'));
        items.push_back(makeIconItem(kItemExtractHere, maci18n::Pick(
            lang, L"Extract entire archive here", L"Extraire toute l'archive ici", L"\u89e3\u538b\u6574\u4e2a\u538b\u7f29\u5305"), L'\uF012'));
    } else if (isBin) {
        items.push_back(makeIconItem(kItemRestore, maci18n::Pick(lang, L"Restore", L"Restaurer", L"\u8fd8\u539f"), L'\uE7A7', L"", true, false, true, false));
        items.push_back(makeIconItem(kItemDeletePerm, maci18n::Pick(lang, L"Delete permanently", L"Supprimer d\u00e9finitivement", L"\u6c38\u4e45\u5220\u9664"), L'\uE74D', L"", true, false, false, true));
        items.push_back({0, L"", L"", true});
        items.push_back(makeIconItem(kItemEmptyBin, maci18n::Pick(lang, L"Empty Recycle Bin", L"Vider la Corbeille", L"\u6e05\u7a7a\u56de\u6536\u7ad9"), L'\uE74D', L"", true, false, false, true));
    } else if (isThisPc) {
        items.push_back(makeIconItem(kItemOpen, maci18n::Pick(lang, L"Open", L"Ouvrir", L"\u6253\u5f00"), L'\uE8E5', L"", true, false, true, false));
        if (single && !lead.fullPath.empty()) {
            items.push_back(makeIconItem(kItemOpenNewTab, maci18n::Pick(lang, L"Open in new tab", L"Ouvrir dans un nouvel onglet", L"\u5728\u65b0\u6807\u7b7e\u9875\u4e2d\u6253\u5f00"), L'\uE8A7'));
            items.push_back(makeIconItem(kItemOpenTerminal, maci18n::Pick(lang, L"Open in Terminal", L"Ouvrir dans le Terminal", L"\u5728\u7ec8\u7aef\u4e2d\u6253\u5f00"), L'\uE756'));
            if (hasDefender) {
                items.push_back({0, L"", L"", true});
                items.push_back(makeIconItem(kItemDefenderScan, maci18n::Pick(
                    lang, L"Scan with Microsoft Defender\u2026",
                    L"Analyser avec Microsoft Defender\u2026",
                    L"\u4f7f\u7528 Microsoft Defender \u626b\u63cf\u2026"), L'\uEA18'));
            }
            items.push_back({0, L"", L"", true});
            items.push_back(makeIconItem(kItemShowExplorer, maci18n::Pick(lang, L"Show in Windows Explorer", L"Afficher dans l'Explorateur Windows", L"\u5728 Windows \u8d44\u6e90\u7ba1\u7406\u5668\u4e2d\u663e\u793a"), L'\uEC50'));
            items.push_back(makeIconItem(kItemProperties, maci18n::Pick(lang, L"Properties", L"Propri\u00e9t\u00e9s", L"\u5c5e\u6027"), L'\uE946', L"Alt+Enter"));
        }
    } else {
        items.push_back(makeIconItem(kItemOpen, maci18n::Pick(lang, L"Open", L"Ouvrir", L"\u6253\u5f00"), L'\uE8E5', L"", true, false, true, false));
        if (single && !lead.fullPath.empty()) {
            items.push_back(makeIconItem(kItemQuickLook, maci18n::Pick(lang, L"Quick Look", L"Aper\u00e7u rapide", L"\u5feb\u901f\u9884\u89c8"),
                                         L'\uE890', maci18n::Pick(lang, L"Space", L"Espace", L"Space")));
        }
        if (single && lead.isDir) {
            items.push_back(makeIconItem(kItemOpenNewTab, maci18n::Pick(lang, L"Open in new tab", L"Ouvrir dans un nouvel onglet", L"\u5728\u65b0\u6807\u7b7e\u9875\u4e2d\u6253\u5f00"), L'\uE8A7'));
            items.push_back(makeIconItem(kItemOpenTerminal, maci18n::Pick(lang, L"Open in Terminal", L"Ouvrir dans le Terminal", L"\u5728\u7ec8\u7aef\u4e2d\u6253\u5f00"), L'\uE756'));
            items.push_back(makeIconItem(kItemCalcFolderSize, maci18n::Pick(lang, L"Calculate folder size", L"Calculer la taille du dossier", L"\u8ba1\u7b97\u6587\u4ef6\u5939\u5927\u5c0f"), L'\uE8EF'));
        } else if (single && !lead.isDir) {
            if (IsBrowsableArchiveExt(lead.fullPath)) {
                items.push_back(makeIconItem(kItemBrowseArchive, maci18n::Pick(lang, L"Browse archive", L"Parcourir l'archive", L"\u6d4f\u89c8\u538b\u7f29\u5305"), L'\uF012'));
            }
            if (IsExecutableExt(lead.fullPath)) {
                items.push_back(makeIconItem(kItemOpenAdmin, maci18n::Pick(lang, L"Run as administrator", L"Ex\u00e9cuter en tant qu'administrateur", L"\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c"), L'\uE83D'));
            }
            items.push_back(makeIconItem(kItemOpenWith, maci18n::Pick(lang, L"Open with\u2026", L"Ouvrir avec\u2026", L"\u6253\u5f00\u65b9\u5f0f\u2026"), L'\uE7AC'));
            if (shellact::IsWallpaperImageFile(lead.fullPath)) {
                items.push_back(makeIconItem(kItemSetWallpaper, maci18n::Pick(
                    lang, L"Set as desktop background",
                    L"D\u00e9finir en tant qu'arri\u00e8re-plan du Bureau",
                    L"\u8bbe\u7f6e\u4e3a\u684c\u9762\u80cc\u666f"), L'\uEB9F'));
            }
        } else if (!single) {
            bool anyDir = false;
            for (const auto& s : sel) { if (s.isDir) anyDir = true; }
            if (anyDir) {
                items.push_back(makeIconItem(kItemCalcFolderSize, maci18n::Pick(lang, L"Calculate folder sizes", L"Calculer la taille des dossiers", L"\u8ba1\u7b97\u6587\u4ef6\u5939\u5927\u5c0f"), L'\uE8EF'));
            }
        }
        items.push_back({0, L"", L"", true});
        items.push_back(makeIconItem(kItemCut, maci18n::Pick(lang, L"Cut", L"Couper", L"\u526a\u5207"), L'\uE8C6', L"Ctrl+X"));
        items.push_back(makeIconItem(kItemCopy, maci18n::Pick(lang, L"Copy", L"Copier", L"\u590d\u5236"), L'\uE8C8', L"Ctrl+C"));
        if (single && lead.isDir) {
            items.push_back(makeIconItem(kItemPasteIntoFolder, maci18n::Pick(lang, L"Paste into folder", L"Coller dans le dossier", L"\u7c98\u8d34\u5230\u6b64\u6587\u4ef6\u5939"),
                                         L'\uE77F', L"Ctrl+V", HasClipboardFiles()));
            items.push_back(makeIconItem(kItemPasteShortcutIntoFolder, maci18n::Pick(
                lang, L"Paste shortcut into folder", L"Coller le raccourci dans le dossier", L"\u5c06\u5feb\u6377\u65b9\u5f0f\u7c98\u8d34\u5230\u6b64\u6587\u4ef6\u5939"),
                L'\uE71B', L"", shellact::CanPasteShortcutFromClipboard(m_hwnd)));
        }
        items.push_back(makeIconItem(kItemCopyPath, maci18n::Pick(lang, L"Copy as path", L"Copier en tant que chemin", L"\u590d\u5236\u6587\u4ef6\u8def\u5f84"), L'\uE71B'));
        items.push_back({0, L"", L"", true});
        if (single && !lead.isDir && IsBrowsableArchiveExt(lead.fullPath)) {
            items.push_back(makeIconItem(kItemExtractHere, maci18n::Pick(lang, L"Extract here", L"Extraire ici", L"\u89e3\u538b\u5230\u6b64\u5904"), L'\uF012'));
        }
        {
            const bool rarOk = IsRarCreationAvailable();
            macui::GlassMenuItem compressMenu{};
            compressMenu.label = maci18n::Pick(lang, L"Compress", L"Compresser", L"\u538b\u7f29");
            compressMenu.iconGlyph = L'\uE7B8';
            compressMenu.children = {
                makeIconItem(kItemCompressZip, L"ZIP (.zip)", L'\uE7B8'),
                makeIconItem(kItemCompress7z, L"7-Zip (.7z)", L'\uE7B8'),
                makeIconItem(kItemCompressRar, L"RAR (.rar)", L'\uE7B8', rarOk ? L"" : L"WinRAR", rarOk),
            };
            items.push_back(std::move(compressMenu));
        }
        if (!convertOpts.empty()) {
            macui::GlassMenuItem convMenu{};
            convMenu.label = maci18n::Pick(lang, L"Convert", L"Convertir", L"\u683c\u5f0f\u8f6c\u6362");
            convMenu.iconGlyph = L'\uE8AB';
            for (size_t i = 0; i < convertOpts.size() && i < 32; i++) {
                convMenu.children.push_back(makeIconItem(
                    kItemConvertBase + static_cast<int>(i),
                    convertOpts[i].label.c_str(),
                    convertOpts[i].iconGlyph));
            }
            items.push_back(std::move(convMenu));
        }
        if (!paths.empty()) {
            uint8_t leadTag = GetFileTag(lead.fullPath);
            macui::GlassMenuItem tagMenu{};
            tagMenu.label = maci18n::Pick(lang, L"Tags", L"\u00c9tiquettes", L"\u989c\u8272\u6807\u7b7e");
            tagMenu.iconGlyph = L'\uE8EC';
            for (uint8_t t = 1; t <= kTagCount; t++) {
                macui::GlassMenuItem tc{};
                tc.id = kItemTagBase + static_cast<int>(t);
                tc.label = GetTagLabel(t, lang);
                tc.dotColorRgb = GetTagColorRgb(t);
                tc.checked = (leadTag == t);
                tagMenu.children.push_back(std::move(tc));
            }
            tagMenu.children.push_back({0, L"", L"", true});
            tagMenu.children.push_back(makeIconItem(kItemTagClear,
                maci18n::Pick(lang, L"Clear tag", L"Retirer l'\u00e9tiquette", L"\u6e05\u9664\u6807\u7b7e"),
                L'\uE711', L"", leadTag != 0 || !single));
            items.push_back(std::move(tagMenu));
        }
        if (hasXiaomi) {
            items.push_back(makeIconItem(kItemXiaomiShare, maci18n::Pick(
                lang, L"Send with Xiaomi Share", L"Envoyer avec Xiaomi Share", L"\u4f7f\u7528\u5c0f\u7c73\u4e92\u4f20\u53d1\u9001"), L'\uE72D'));
        }
        if (hasDefender) {
            items.push_back(makeIconItem(kItemDefenderScan, maci18n::Pick(
                lang, L"Scan with Microsoft Defender\u2026",
                L"Analyser avec Microsoft Defender\u2026",
                L"\u4f7f\u7528 Microsoft Defender \u626b\u63cf\u2026"), L'\uEA18'));
        }
        items.push_back({0, L"", L"", true});
        if (single) {
            items.push_back(makeIconItem(kItemRename, maci18n::Pick(lang, L"Rename", L"Renommer", L"\u91cd\u547d\u540d"), L'\uE8AC', L"F2"));
        } else {
            items.push_back(makeIconItem(kItemBulkRename, maci18n::Pick(lang, L"Bulk rename\u2026", L"Renommer en lot\u2026", L"\u6279\u91cf\u91cd\u547d\u540d\u2026"), L'\uE8AC', L"F2"));
        }
        items.push_back(makeIconItem(kItemDelete, maci18n::Pick(lang, L"Delete", L"Supprimer", L"\u5220\u9664"),
                                     L'\uE74D', maci18n::Pick(lang, L"Del", L"Suppr", L"Del"), true, false, false, true));
        if (single) {
            items.push_back({0, L"", L"", true});
            items.push_back(makeIconItem(kItemShowExplorer, maci18n::Pick(lang, L"Show in Windows Explorer", L"Afficher dans l'Explorateur Windows", L"\u5728 Windows \u8d44\u6e90\u7ba1\u7406\u5668\u4e2d\u663e\u793a"), L'\uEC50'));
            items.push_back(makeIconItem(kItemProperties, maci18n::Pick(lang, L"Properties", L"Propri\u00e9t\u00e9s", L"\u5c5e\u6027"),
                                         L'\uE946', maci18n::Pick(lang, L"Alt+Enter", L"Alt+Entr\u00e9e", L"Alt+Enter")));
        }
    }

    int cmd = macui::ShowMacGlassMenu(m_hwnd, screenPt, items);
    switch (cmd) {
        case kItemOpen: OpenSelection(); break;
        case kItemQuickLook: ToggleQuickLook(); break;
        case kItemBrowseArchive:
            if (single && !lead.fullPath.empty()) NavigateCurrent(MakeArchiveUri(lead.fullPath, L""), true);
            break;
        case kItemOpenNewTab:
            if (single && !lead.fullPath.empty()) AddTab(lead.fullPath, true, paneIdx);
            break;
        case kItemOpenAdmin:
            if (single && !lead.fullPath.empty()) OpenItemAsAdmin(lead.fullPath);
            break;
        case kItemOpenWith:
            if (single && !lead.fullPath.empty()) OpenWithDialog(lead.fullPath);
            break;
        case kItemSetWallpaper:
            if (single && !lead.fullPath.empty()) shellact::SetDesktopWallpaperAsync(lead.fullPath);
            break;
        case kItemOpenTerminal:
            if (single && !lead.fullPath.empty()) OpenPathInTerminal(lead.fullPath);
            break;
        case kItemCalcFolderSize:
            CalculateSelectedFolderSizes();
            break;
        case kItemCut: CopySelection(true); break;
        case kItemCopy: CopySelection(false); break;
        case kItemPasteIntoFolder:
            if (single && lead.isDir && PasteClipboardFiles(m_hwnd, lead.fullPath)) m_pendingDirRefresh = true;
            break;
        case kItemPasteShortcutIntoFolder:
            if (single && lead.isDir && shellact::PasteShortcutsFromClipboard(m_hwnd, lead.fullPath)) m_pendingDirRefresh = true;
            break;
        case kItemCopyPath: CopyPathsAsTextToClipboard(m_hwnd, paths); break;
        case kItemCompressZip: CompressSelection(ArchiveFormat::Zip); break;
        case kItemCompress7z: CompressSelection(ArchiveFormat::SevenZip); break;
        case kItemCompressRar: CompressSelection(ArchiveFormat::Rar); break;
        case kItemExtractHere:
            if (isArch) {
                std::wstring archPath, inner;
                if (ParseArchiveUri(currentDir, archPath, inner)) {
                    ExtractArchiveSelection(archPath, GetParentNavigationPath(archPath));
                }
            } else if (single && !lead.fullPath.empty()) {
                ExtractArchiveSelection(lead.fullPath, currentDir);
            }
            break;
        case kItemExtractSelected:
            if (isArch) {
                std::wstring archPath, inner;
                if (ParseArchiveUri(currentDir, archPath, inner)) {
                    std::vector<std::wstring> innerPaths;
                    for (const auto& s : sel) {
                        std::wstring ap, ip;
                        if (ParseArchiveUri(s.fullPath, ap, ip) && !ip.empty()) innerPaths.push_back(ip);
                    }
                    std::wstring dest = GetParentNavigationPath(archPath);
                    HWND owner = m_hwnd;
                    std::thread([owner, archPath, innerPaths, dest]() {
                        ExtractArchiveMembers(owner, archPath, innerPaths, dest);
                    }).detach();
                }
            }
            break;
        case kItemXiaomiShare:
            if (!paths.empty()) shellact::InvokeXiaomiShareAsync(paths);
            break;
        case kItemDefenderScan:
            if (!paths.empty()) shellact::InvokeMicrosoftDefenderScanAsync(paths);
            break;
        case kItemRename:
            if (single) RenameSelection();
            break;
        case kItemBulkRename:
            BulkRenameSelection();
            break;
        case kItemDelete:
            DeleteSelection((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            break;
        case kItemShowExplorer:
            if (single && !lead.fullPath.empty()) ShowInStockExplorerSelect(lead.fullPath);
            break;
        case kItemProperties:
            if (single && !lead.fullPath.empty()) ShowItemProperties(m_hwnd, lead.fullPath);
            break;
        case kItemRestore:
            if (InvokeRecycleBinVerb(m_hwnd, sel, "undelete")) m_pendingDirRefresh = true;
            break;
        case kItemDeletePerm:
            if (InvokeRecycleBinVerb(m_hwnd, sel, "delete")) m_pendingDirRefresh = true;
            break;
        case kItemEmptyBin:
            if (EmptyRecycleBin(m_hwnd)) m_pendingDirRefresh = true;
            break;
        default:
            if (cmd == kItemTagClear) {
                SetFilesTag(paths, kTagNone);
                if (m_panes[paneIdx].list) InvalidateRect(m_panes[paneIdx].list, nullptr, FALSE);
            } else if (cmd > kItemTagBase && cmd <= kItemTagBase + kTagCount) {
                SetFilesTag(paths, static_cast<uint8_t>(cmd - kItemTagBase));
                if (m_panes[paneIdx].list) InvalidateRect(m_panes[paneIdx].list, nullptr, FALSE);
            } else if (cmd >= kItemConvertBase && cmd < kItemConvertBase + static_cast<int>(convertOpts.size())) {
                ConvertTarget target = convertOpts[static_cast<size_t>(cmd - kItemConvertBase)].target;
                HWND owner = m_hwnd;
                std::thread([owner, paneIdx, paths, target]() {
                    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    std::wstring firstCreated;
                    bool ok = ConvertFiles(owner, paths, target, firstCreated);
                    CoUninitialize();
                    if (ok && IsWindow(owner)) {
                        std::wstring selectName = BaseNameFromPath(firstCreated);
                        auto* heapName = selectName.empty() ? nullptr : new std::wstring(std::move(selectName));
                        PostMessageW(owner, WM_APP_CONVERT_DONE, static_cast<WPARAM>(paneIdx),
                                     reinterpret_cast<LPARAM>(heapName));
                    }
                }).detach();
            }
            break;
    }
}

void MacFinderWindow::ShowEmptyAreaMenuAt(int paneIdx, POINT screenPt) {
    FinderTab* tab = m_panes[paneIdx].ActiveTab();
    if (!tab) return;

    auto makeEmptyItem = [](int id, PCWSTR label, WCHAR glyph,
                            PCWSTR shortcut = L"", bool enabled = true,
                            bool checked = false, bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };

    const maci18n::UiLang lang = maci18n::GetUiLang();
    const bool realDir = IsRealDirectoryPath(tab->currentPath);
    const bool isBin = IsVirtualRecycleBin(tab->currentPath);
    const bool isArch = IsArchiveUri(tab->currentPath);
    const bool isDefaultFm = IsDefaultFileManagerRegistered();

    std::vector<macui::GlassMenuItem> items;
    if (realDir) {
        const auto& shellNew = GetShellNewEntries();
        macui::GlassMenuItem newMenu{};
        newMenu.label = maci18n::Pick(lang, L"New", L"Nouveau", L"\u65b0\u5efa");
        newMenu.iconGlyph = L'\uE710';
        newMenu.children.push_back(makeEmptyItem(kCmdNewFolder, maci18n::Pick(lang, L"Folder", L"Dossier", L"\u6587\u4ef6\u5939"), L'\uE8F4'));
        newMenu.children.push_back(makeEmptyItem(kCmdNewShortcut, maci18n::Pick(lang, L"Shortcut...", L"Raccourci...", L"\u5feb\u6377\u65b9\u5f0f..."), L'\uE71B'));
        newMenu.children.push_back({0, L"", L"", true});
        for (size_t i = 0; i < shellNew.size() && i < 32; i++) {
            newMenu.children.push_back(makeEmptyItem(kCmdNewShellBase + static_cast<int>(i), shellNew[i].label.c_str(), L'\uE8A5'));
        }
        items.push_back(std::move(newMenu));
        items.push_back({0, L"", L"", true});
        items.push_back(makeEmptyItem(kCmdPaste, maci18n::Pick(lang, L"Paste", L"Coller", L"\u7c98\u8d34"), L'\uE77F', L"Ctrl+V", HasPasteableClipboardContent()));
        items.push_back(makeEmptyItem(kCmdPasteShortcut, maci18n::Pick(lang, L"Paste shortcut", L"Coller le raccourci", L"\u7c98\u8d34\u5feb\u6377\u65b9\u5f0f"),
                                      L'\uE71B', L"", shellact::CanPasteShortcutFromClipboard(m_hwnd)));
        items.push_back({0, L"", L"", true});
    } else if (isArch) {
        items.push_back(makeEmptyItem(kCmdExtractArchiveAll, maci18n::Pick(lang, L"Extract entire archive here", L"Extraire toute l'archive ici", L"\u89e3\u538b\u6574\u4e2a\u538b\u7f29\u5305"), L'\uF012'));
        items.push_back({0, L"", L"", true});
    } else if (isBin) {
        items.push_back(makeEmptyItem(kCmdEmptyRecycleBin, maci18n::Pick(lang, L"Empty Recycle Bin", L"Vider la Corbeille", L"\u6e05\u7a7a\u56de\u6536\u7ad9"),
                                      L'\uE74D', L"", !tab->items.empty(), false, true));
        items.push_back({0, L"", L"", true});
    }

    items.push_back(makeEmptyItem(kCmdRefresh, maci18n::Pick(lang, L"Refresh", L"Actualiser", L"\u5237\u65b0"), L'\uE72C', L"F5"));
    items.push_back({0, L"", L"", true});
    items.push_back(makeEmptyItem(kCmdViewDetails, maci18n::Pick(lang, L"Details view", L"Vue D\u00e9tails", L"\u8be6\u7ec6\u4fe1\u606f\u89c6\u56fe"),
                                  L'\uE8FD', L"", true, tab->viewMode == ViewMode::Details));
    items.push_back(makeEmptyItem(kCmdViewGrid, maci18n::Pick(lang, L"Large icons view", L"Vue Grandes ic\u00f4nes", L"\u5927\u56fe\u6807\u9884\u89c8\u89c6\u56fe"),
                                  L'\uF0E2', L"", true, tab->viewMode == ViewMode::Grid));
    items.push_back(makeEmptyItem(kCmdViewPhotos, maci18n::Pick(lang, L"Photos view", L"Vue Photos", L"\u7167\u7247\u89c6\u56fe"),
                                  L'\uEB9F', L"", true, tab->viewMode == ViewMode::Photos));
    items.push_back(makeEmptyItem(kCmdThemePicker, maci18n::Pick(lang, L"Settings\u2026", L"Param\u00e8tres\u2026", L"\u8bbe\u7f6e\u2026"),
                                  L'\uE713'));
    items.push_back(makeEmptyItem(kCmdToggleHidden, maci18n::Pick(lang, L"Show hidden items", L"Afficher les \u00e9l\u00e9ments cach\u00e9s", L"\u663e\u793a\u9690\u85cf\u9879\u76ee"),
                                  L'\uED1A', L"Ctrl+H", true, tab->showHidden));
    items.push_back(makeEmptyItem(kCmdToggleDualPane, maci18n::Pick(lang, L"Dual pane", L"Double volet", L"\u53cc\u680f\u89c6\u56fe"),
                                  L'\uE8A9', L"F3", true, m_dualPane));
    items.push_back({0, L"", L"", true});
    items.push_back(makeEmptyItem(kCmdToggleDefaultFm, maci18n::Pick(
        lang,
        L"Set MacFinder as default file manager",
        L"D\u00e9finir MacFinder par d\u00e9faut",
        L"\u5c06 MacFinder \u8bbe\u4e3a\u9ed8\u8ba4\u6587\u4ef6\u7ba1\u7406\u5668"),
        L'\uE73E', L"", true, isDefaultFm));
    if (realDir) {
        items.push_back(makeEmptyItem(kCmdOpenTerminal, maci18n::Pick(lang, L"Open in Terminal", L"Ouvrir dans le Terminal", L"\u5728\u6b64\u5904\u6253\u5f00\u7ec8\u7aef"), L'\uE756'));
    }
    if (!isArch) {
        items.push_back(makeEmptyItem(kCmdOpenExplorer, maci18n::Pick(lang, L"Open in Windows Explorer", L"Ouvrir dans l'Explorateur Windows", L"\u5728 Windows \u8d44\u6e90\u7ba1\u7406\u5668\u4e2d\u6253\u5f00"), L'\uEC50'));
    }

    int cmd = macui::ShowMacGlassMenu(m_hwnd, screenPt, items);
    tab = m_panes[paneIdx].ActiveTab();
    if (!tab) return;

    switch (cmd) {
        case kCmdNewFolder: CreateFolderAndRename(); break;
        case kCmdNewTextFile: CreateTextFileAndSelect(); break;
        case kCmdNewShortcut:
            if (IsRealDirectoryPath(tab->currentPath)) {
                std::wstring created = CreateNewShortcutDialog(m_hwnd, tab->currentPath);
                if (!created.empty()) {
                    std::wstring full = NormalizeDirectoryPath(tab->currentPath);
                    if (full.back() != L'\\') full.push_back(L'\\');
                    full += created;
                    m_undoStack.Push({UndoActionKind::CreateItem, {{L"", full}}});
                    RefreshCurrent(created);
                }
            }
            break;
        case kCmdPaste: PasteIntoCurrent(); break;
        case kCmdPasteShortcut:
            if (IsRealDirectoryPath(tab->currentPath) &&
                shellact::PasteShortcutsFromClipboard(m_hwnd, tab->currentPath)) {
                RefreshPane(paneIdx);
            }
            break;
        case kCmdExtractArchiveAll:
            if (isArch) {
                std::wstring archPath, inner;
                if (ParseArchiveUri(tab->currentPath, archPath, inner)) {
                    ExtractArchiveSelection(archPath, GetParentNavigationPath(archPath));
                }
            }
            break;
        case kCmdRefresh: RefreshPane(paneIdx); break;
        case kCmdViewDetails: m_settingsOpen = false; ApplyViewMode(ViewMode::Details); RenderChrome(); break;
        case kCmdViewGrid: m_settingsOpen = false; ApplyViewMode(ViewMode::Grid); RenderChrome(); break;
        case kCmdViewPhotos: m_settingsOpen = false; ApplyViewMode(ViewMode::Photos); RenderChrome(); break;
        case kCmdThemePicker: ToggleSettingsPage(true); break;
        case kCmdToggleHidden:
            tab->showHidden = !tab->showHidden;
            RefreshPane(paneIdx);
            break;
        case kCmdToggleDualPane: ToggleDualPane(); break;
        case kCmdToggleDefaultFm:
            if (isDefaultFm) {
                UnregisterDefaultFileManager();
            } else {
                WCHAR exePath[MAX_PATH * 2]{};
                GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
                RegisterDefaultFileManager(exePath);
            }
            break;
        case kCmdOpenTerminal: OpenPathInTerminal(tab->currentPath); break;
        case kCmdOpenExplorer: OpenInStockExplorer(tab->currentPath); break;
        case kCmdEmptyRecycleBin:
            if (EmptyRecycleBin(m_hwnd)) RefreshPane(paneIdx);
            break;
        default:
            if (cmd >= kCmdNewShellBase && cmd < kCmdNewShellBase + 32 && IsRealDirectoryPath(tab->currentPath)) {
                const auto& shellNew = GetShellNewEntries();
                size_t idx = static_cast<size_t>(cmd - kCmdNewShellBase);
                if (idx < shellNew.size()) {
                    std::wstring created = CreateNewFromShellNew(tab->currentPath, shellNew[idx]);
                    if (!created.empty()) {
                        std::wstring full = NormalizeDirectoryPath(tab->currentPath);
                        if (full.back() != L'\\') full.push_back(L'\\');
                        full += created;
                        m_undoStack.Push({UndoActionKind::CreateItem, {{L"", full}}});
                        RefreshCurrent(created);
                    }
                }
            }
            break;
    }
}

MacFinderWindow::ChromeHit MacFinderWindow::HitTestChrome(float dipX, float dipY) const {
    if (dipY < kTitlebarH) {
        int tl = macui::HitTestTrafficLights(dipX, dipY, 20.0f);
        if (tl == 0) return {ChromeHitKind::TrafficClose, 0};
        if (tl == 1) return {ChromeHitKind::TrafficMin, 1};
        if (tl == 2) return {ChromeHitKind::TrafficMax, 2};
        if (PointInRect(m_newTabRect, dipX, dipY)) return {ChromeHitKind::NewTab, 0};
        if (PointInRect(m_themeBtnRect, dipX, dipY)) return {ChromeHitKind::ThemePicker, 0};
        const FinderPane& pane = ActivePane();
        for (int i = 0; i < static_cast<int>(pane.tabs.size()); i++) {
            if (pane.tabs.size() > 1 && PointInRect(pane.tabs[i].closeRect, dipX, dipY)) {
                return {ChromeHitKind::TabClose, i};
            }
            if (PointInRect(pane.tabs[i].tabRect, dipX, dipY)) return {ChromeHitKind::Tab, i};
        }
        return {};
    }

    if (dipX > kSidebarW && dipY < kTopChromeH) {
        if (PointInRect(m_backRect, dipX, dipY)) return {ChromeHitKind::NavBack, 0};
        if (PointInRect(m_fwdRect, dipX, dipY)) return {ChromeHitKind::NavForward, 0};
        if (PointInRect(m_upRect, dipX, dipY)) return {ChromeHitKind::NavUp, 0};
        if (PointInRect(m_refreshRect, dipX, dipY)) return {ChromeHitKind::NavRefresh, 0};
        if (PointInRect(m_viewDetailsRect, dipX, dipY)) return {ChromeHitKind::ViewDetails, 0};
        if (PointInRect(m_viewGridRect, dipX, dipY)) return {ChromeHitKind::ViewGrid, 0};
        if (PointInRect(m_viewPhotosRect, dipX, dipY)) return {ChromeHitKind::ViewPhotos, 0};
        if (PointInRect(m_hiddenRect, dipX, dipY)) return {ChromeHitKind::ToggleHidden, 0};
        if (PointInRect(m_dualPaneBtnRect, dipX, dipY)) return {ChromeHitKind::ToggleDualPane, 0};
        if (PointInRect(m_previewBtnRect, dipX, dipY)) return {ChromeHitKind::TogglePreview, 0};
        if (PointInRect(m_pathBarRect, dipX, dipY)) {
            for (int i = 0; i < static_cast<int>(m_breadcrumbs.size()); i++) {
                if (PointInRect(m_breadcrumbs[i].rect, dipX, dipY)) return {ChromeHitKind::BreadcrumbSegment, i};
            }
            return {ChromeHitKind::BreadcrumbArea, 0};
        }
        return {};
    }

    if (dipX <= kSidebarW && dipY >= kTitlebarH) {
        for (int i = 0; i < static_cast<int>(m_placeRects.size()); i++) {
            if (PointInRect(m_placeRects[i], dipX, dipY)) return {ChromeHitKind::SidebarPlace, i};
        }
        for (int i = 0; i < static_cast<int>(m_cloudRects.size()); i++) {
            if (PointInRect(m_cloudRects[i], dipX, dipY)) return {ChromeHitKind::SidebarCloud, i};
        }
        for (int i = 0; i < static_cast<int>(m_driveRects.size()); i++) {
            if (PointInRect(m_driveRects[i], dipX, dipY)) return {ChromeHitKind::SidebarDrive, i};
        }
    }
    return {};
}

void MacFinderWindow::UpdateCursorForHit(const ChromeHit& hit) {
    bool hand = hit.kind != ChromeHitKind::None && hit.kind != ChromeHitKind::BreadcrumbArea;
    SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : (hit.kind == ChromeHitKind::BreadcrumbArea ? IDC_IBEAM : IDC_ARROW)));
}

bool MacFinderWindow::HandleAccelerator(const MSG& msg) {
    if (!m_hwnd) return false;
    if (msg.hwnd != m_hwnd && !IsChild(m_hwnd, msg.hwnd)) return false;
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) return false;

    const HWND focus = GetFocus();
    HWND curList = ActivePane().list;
    const HWND renameEdit = curList ? ListView_GetEditControl(curList) : nullptr;
    const bool inTextEdit = (focus == m_addressEdit || focus == m_searchEdit ||
                             (renameEdit && focus == renameEdit));
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const WPARAM vk = msg.wParam;

    if (vk == VK_F5 && !ctrl && !alt) { RefreshCurrent(L"", true); return true; }
    if (vk == VK_F3 && !ctrl && !alt) { ToggleDualPane(); return true; }
    if (ctrl && !alt && vk == 'T') {
        const FinderTab* t = ActiveTab();
        AddTab(t ? t->currentPath : kPathThisPc, true);
        return true;
    }
    if (ctrl && !alt && vk == 'W') { CloseTab(ActivePane().activeTab); return true; }
    if (ctrl && !alt && vk == VK_TAB) {
        FinderPane& pane = ActivePane();
        if (pane.tabs.size() > 1) {
            int delta = shift ? -1 : 1;
            int next = (pane.activeTab + delta + static_cast<int>(pane.tabs.size())) % static_cast<int>(pane.tabs.size());
            SwitchToTab(next);
        }
        return true;
    }
    if (ctrl && !alt && !shift && vk == 'F') { FocusSearchBox(); return true; }
    if (ctrl && shift && !alt && vk == 'F') {
        FocusSearchBox();
        WCHAR buf[256]{};
        GetWindowTextW(m_searchEdit, buf, ARRAYSIZE(buf));
        std::wstring s = TrimWs(buf);
        if (s.rfind(L"pc:", 0) != 0) {
            std::wstring prefixed = L"pc:" + s;
            m_suppressSearchChange = true;
            SetWindowTextW(m_searchEdit, prefixed.c_str());
            m_suppressSearchChange = false;
            SendMessageW(m_searchEdit, EM_SETSEL, static_cast<WPARAM>(prefixed.size()), static_cast<LPARAM>(prefixed.size()));
        }
        return true;
    }
    if ((ctrl && !alt && vk == 'L') || (alt && !ctrl && vk == 'D')) { BeginAddressEdit(); return true; }
    if (ctrl && !alt && vk == 'H') {
        if (auto* tab = ActiveTab()) {
            tab->showHidden = !tab->showHidden;
            RefreshCurrent();
        }
        return true;
    }
    if (ctrl && !alt && (vk == VK_OEM_PLUS || vk == VK_ADD)) { AdjustZoom(WHEEL_DELTA); return true; }
    if (ctrl && !alt && (vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) { AdjustZoom(-WHEEL_DELTA); return true; }
    if (ctrl && !alt && (vk == '0' || vk == VK_NUMPAD0)) { ResetZoom(); return true; }

    if (inTextEdit) return false;

    if (vk == VK_TAB && !ctrl && !alt && m_dualPane) {
        SetActivePane(1 - m_activePane, true);
        return true;
    }
    if (ctrl && !alt && !shift && vk == 'Z') {
        if (m_undoStack.Undo(m_hwnd)) {
            RefreshPane(0);
            if (m_dualPane) RefreshPane(1);
        }
        return true;
    }
    if (ctrl && !alt && ((vk == 'Y' && !shift) || (vk == 'Z' && shift))) {
        if (m_undoStack.Redo(m_hwnd)) {
            RefreshPane(0);
            if (m_dualPane) RefreshPane(1);
        }
        return true;
    }
    if (vk == VK_SPACE && !ctrl && !alt && !shift && focus == curList) {
        ToggleQuickLook();
        return true;
    }
    if (alt && !ctrl && !shift && vk == 'P') {
        m_previewMode = IsPreviewPaneVisible() ? PreviewMode::ForcedOff : PreviewMode::ForcedOn;
        LayoutChildren();
        RenderChrome();
        return true;
    }
    if (alt && !ctrl && vk == VK_LEFT) { NavigateBack(); return true; }
    if (alt && !ctrl && vk == VK_RIGHT) { NavigateForward(); return true; }
    if (alt && !ctrl && vk == VK_UP) { NavigateUp(); return true; }
    if (vk == VK_BACK && !ctrl && !alt) { NavigateUp(); return true; }
    if (vk == VK_RETURN && alt && !ctrl) { ShowSelectionProperties(); return true; }
    if (vk == VK_RETURN && !ctrl && !alt && focus == curList) { OpenSelection(); return true; }
    if (vk == VK_F2 && !ctrl && !alt) { RenameSelection(); return true; }
    if (vk == VK_DELETE && !ctrl && !alt) { DeleteSelection(shift); return true; }
    if (ctrl && shift && !alt && vk == 'N') { CreateFolderAndRename(); return true; }
    if (ctrl && !alt && !shift && vk == 'C') { CopySelection(false); return true; }
    if (ctrl && !alt && !shift && vk == 'X') { CopySelection(true); return true; }
    if (ctrl && !alt && !shift && vk == 'V') { PasteIntoCurrent(); return true; }
    if (ctrl && !alt && !shift && vk == 'A') {
        if (ActiveTab() && ActiveTab()->viewMode == ViewMode::Photos && ActivePane().photosView) {
            ActivePane().photosView->SelectAll();
            return true;
        }
        if (focus == curList) {
            ListView_SetItemState(curList, -1, LVIS_SELECTED, LVIS_SELECTED);
            RenderChrome();
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK MacFinderWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MacFinderWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MacFinderWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT MacFinderWindow::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (macui::HandleOpenAnimUncloakMessage(m_hwnd, msg, wParam)) {
        MARGINS glassMargins{
            macui::DipToPx(kSidebarW + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale),
            macui::DipToPx(kTitlebarH + kCardRadius, m_dpiScale),
            macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale)
        };
        m_lastAcrylicEnabled = m_theme.transparencyEnabled && m_theme.transparency > 0.005f;
        macui::ApplyMacLiquidGlassBackdrop(m_hwnd, glassMargins, m_lastAcrylicEnabled, true);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        RenderChrome();
        return 0;
    }
    if (msg == macui::GetGradientThemeChangedMessage()) {
        ApplyTheme(macui::LoadGradientTheme());
        return 0;
    }
    if (msg == maci18n::GetLangChangedMessage()) {
        SetWindowTextW(m_hwnd, maci18n::T(
            L"Finder - File Manager", L"Finder - Fichiers", L"\u8bbf\u8fbe - \u6587\u4ef6\u7ba1\u7406"));
        if (m_searchEdit) {
            SendMessageW(m_searchEdit, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(maci18n::T(
                             L"Search\u2026 (ext: size: date: type: tag:)",
                             L"Rechercher\u2026 (ext: size: date: type: tag:)",
                             L"\u641c\u7d22\u2026 (ext: size: date: type: tag:)")));
        }
        m_places = GetSidebarPlaces();
        m_cloudPlaces = GetCloudSidebarPlaces();
        LayoutChildren();
        for (auto& p : m_panes) {
            for (auto& t : p.tabs) t.title = TitleForPath(t.currentPath);
            if (p.list) SetupListViewColumns(PaneIndexForList(p.list), true);
        }
        RefreshPane(0, L"", true, false);
        if (m_dualPane) RefreshPane(1, L"", false, false);
        RenderChrome();
        return 0;
    }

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
                bool left = pt.x < wr.left + b, right = pt.x >= wr.right - b;
                bool top = pt.y < wr.top + b, bot = pt.y >= wr.bottom - b;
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
            if (dipY < kTitlebarH && HitTestChrome(dipX, dipY).kind == ChromeHitKind::None) return HTCAPTION;
            if (dipX <= kSidebarW && dipY >= kTitlebarH &&
                HitTestChrome(dipX, dipY).kind == ChromeHitKind::None) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_NCACTIVATE: {
            if (IsIconic(m_hwnd)) break;
            m_active = (wParam != FALSE);
            // Pass lParam = -1 so DWM updates active Acrylic state without painting a classic white NC bar.
            LRESULT res = DefWindowProcW(m_hwnd, msg, wParam, static_cast<LPARAM>(-1));
            RenderChrome();
            return res;
        }
        case WM_NCPAINT:
            return 0;
        case WM_ACTIVATE:
            m_active = (LOWORD(wParam) != WA_INACTIVE);
            RenderChrome();
            return 0;
        case WM_DPICHANGED: {
            m_dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
            DiscardD2D();
            if (m_headerFont) { DeleteObject(m_headerFont); m_headerFont = nullptr; }
            ApplyDetailsZoom();
            MARGINS glassMargins{
                macui::DipToPx(kSidebarW + kCardRadius, m_dpiScale),
                macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale),
                macui::DipToPx(kTitlebarH + kCardRadius, m_dpiScale),
                macui::DipToPx(kFrameInset + kCardRadius, m_dpiScale)
            };
            m_lastAcrylicEnabled = m_theme.transparencyEnabled && m_theme.transparency > 0.005f;
            macui::ApplyMacLiquidGlassBackdrop(m_hwnd, glassMargins, m_lastAcrylicEnabled);
            for (auto& p : m_panes) {
                p.overlaySb.SetDpiScale(m_dpiScale);
                if (p.photosView) p.photosView->SetDpiScale(m_dpiScale);
            }
            if (m_settingsView) m_settingsView->SetDpiScale(m_dpiScale);
            const auto* prc = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(m_hwnd, nullptr, prc->left, prc->top,
                         prc->right - prc->left, prc->bottom - prc->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutChildren();
            RenderChrome();
            return 0;
        }
        case WM_SIZE:
            m_previewBitmap.Reset();
            LayoutChildren();
            RenderChrome();
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            RenderChrome(hdc);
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
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            ChromeHit hit = HitTestChrome(dipX, dipY);
            UpdateCursorForHit(hit);
            float newTarget = macui::IsOverTrafficLightsGroup(dipX, dipY, 20.0f) ? 1.0f : 0.0f;
            if (newTarget != m_tlHoverTarget) {
                m_tlHoverTarget = newTarget;
                SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            }
            if (hit != m_hoverHit) {
                m_hoverHit = hit;
                RenderChrome();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            m_tlHoverTarget = 0.0f;
            SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            if (m_hoverHit.kind != ChromeHitKind::None) {
                m_hoverHit = {};
                RenderChrome();
            }
            return 0;
        case WM_LBUTTONUP: {
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            ChromeHit hit = HitTestChrome(dipX, dipY);
            switch (hit.kind) {
                case ChromeHitKind::TrafficClose: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); break;
                case ChromeHitKind::TrafficMin: ShowWindow(m_hwnd, SW_MINIMIZE); break;
                case ChromeHitKind::TrafficMax: ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); break;
                case ChromeHitKind::Tab: SwitchToTab(hit.index); break;
                case ChromeHitKind::TabClose: CloseTab(hit.index); break;
                case ChromeHitKind::NewTab: AddTab(ActiveTab() ? ActiveTab()->currentPath : kPathThisPc, true); break;
                case ChromeHitKind::NavBack: NavigateBack(); break;
                case ChromeHitKind::NavForward: NavigateForward(); break;
                case ChromeHitKind::NavUp: NavigateUp(); break;
                case ChromeHitKind::NavRefresh: RefreshCurrent(L"", true); break;
                case ChromeHitKind::BreadcrumbSegment:
                    if (hit.index >= 0 && hit.index < static_cast<int>(m_breadcrumbs.size())) {
                        NavigateCurrent(m_breadcrumbs[hit.index].targetPath, true);
                    }
                    break;
                case ChromeHitKind::BreadcrumbArea: BeginAddressEdit(); break;
                case ChromeHitKind::ViewDetails: m_settingsOpen = false; ApplyViewMode(ViewMode::Details); RenderChrome(); break;
                case ChromeHitKind::ViewGrid: m_settingsOpen = false; ApplyViewMode(ViewMode::Grid); RenderChrome(); break;
                case ChromeHitKind::ViewPhotos: m_settingsOpen = false; ApplyViewMode(ViewMode::Photos); RenderChrome(); break;
                case ChromeHitKind::ThemePicker: ToggleSettingsPage(!m_settingsOpen); break;
                case ChromeHitKind::ToggleHidden:
                    if (auto* tab = ActiveTab()) {
                        tab->showHidden = !tab->showHidden;
                        RefreshCurrent();
                    }
                    break;
                case ChromeHitKind::ToggleDualPane:
                    ToggleDualPane();
                    break;
                case ChromeHitKind::TogglePreview:
                    m_previewMode = IsPreviewPaneVisible() ? PreviewMode::ForcedOff : PreviewMode::ForcedOn;
                    LayoutChildren();
                    RenderChrome();
                    break;
                case ChromeHitKind::SidebarPlace:
                    if (hit.index >= 0 && hit.index < static_cast<int>(m_places.size())) {
                        NavigateCurrent(m_places[hit.index].targetPath, true);
                    }
                    break;
                case ChromeHitKind::SidebarCloud:
                    if (hit.index >= 0 && hit.index < static_cast<int>(m_cloudPlaces.size())) {
                        NavigateCurrent(m_cloudPlaces[hit.index].targetPath, true);
                    }
                    break;
                case ChromeHitKind::SidebarDrive:
                    if (hit.index >= 0 && hit.index < static_cast<int>(m_drives.size())) {
                        NavigateCurrent(m_drives[hit.index].root, true);
                    }
                    break;
                default: break;
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            float dipX = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dipY = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            ChromeHit hit = HitTestChrome(dipX, dipY);
            if (hit.kind == ChromeHitKind::Tab || hit.kind == ChromeHitKind::TabClose) CloseTab(hit.index);
            else if (hit.kind == ChromeHitKind::SidebarPlace &&
                     hit.index >= 0 && hit.index < static_cast<int>(m_places.size())) {
                AddTab(m_places[hit.index].targetPath, true);
            } else if (hit.kind == ChromeHitKind::SidebarCloud &&
                       hit.index >= 0 && hit.index < static_cast<int>(m_cloudPlaces.size())) {
                AddTab(m_cloudPlaces[hit.index].targetPath, true);
            } else if (hit.kind == ChromeHitKind::SidebarDrive &&
                       hit.index >= 0 && hit.index < static_cast<int>(m_drives.size())) {
                AddTab(m_drives[hit.index].root, true);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            if ((GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0) {
                AdjustZoom(GET_WHEEL_DELTA_WPARAM(wParam));
                return 0;
            }
            break;
        case WM_XBUTTONUP: {
            WORD xb = GET_XBUTTON_WPARAM(wParam);
            if (xb == XBUTTON1) NavigateBack();
            else if (xb == XBUTTON2) NavigateForward();
            return TRUE;
        }
        case WM_COMMAND:
            if (reinterpret_cast<HWND>(lParam) == m_searchEdit && HIWORD(wParam) == EN_CHANGE && !m_suppressSearchChange) {
                SetTimer(m_hwnd, kSearchDebounceTimerId, 140, nullptr);
            } else if (reinterpret_cast<HWND>(lParam) == m_searchEdit &&
                       (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
                RenderChrome();
            }
            return 0;
        case WM_TIMER:
            if (wParam == kSearchDebounceTimerId) {
                KillTimer(m_hwnd, kSearchDebounceTimerId);
                WCHAR q[512]{};
                GetWindowTextW(m_searchEdit, q, ARRAYSIZE(q));
                ExecuteSearchQuery(m_activePane, q);
            } else if (wParam == kAnimTimerId) {
                float diff = m_tlHoverTarget - m_tlHoverAnim;
                if (std::fabs(diff) <= 0.04f) {
                    m_tlHoverAnim = m_tlHoverTarget;
                    KillTimer(m_hwnd, kAnimTimerId);
                } else {
                    m_tlHoverAnim += diff * 0.28f;
                }
                RenderChrome();
            }
            return 0;
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            POINT pt{};
            DragQueryPoint(hDrop, &pt);
            HandleFileDrop(m_activePane, hDrop, pt, false);
            return 0;
        }
        case WM_DEVICECHANGE:
            RefreshPane(0, L"", true, false);
            if (m_dualPane) RefreshPane(1, L"", false, false);
            return 0;
        case WM_APP_START_DRAG_OUT: {
            auto paths = GetSelectedPaths(m_activePane);
            if (!paths.empty() && StartFileDragAndDrop(m_hwnd, paths)) RefreshCurrent();
            return 0;
        }
        case WM_APP_DIR_CHANGED:
            if (m_inContextMenu) m_pendingDirRefresh = true;
            else {
                RefreshPane(0);
                if (m_dualPane) RefreshPane(1);
            }
            return 0;
        case WM_APP_DIR_LOADED:
            ApplyCompletedDirLoads();
            return 0;
        case WM_APP_FOLDER_SIZE_READY:
            ApplyCompletedFolderSizes();
            return 0;
        case WM_APP_SEARCH_READY:
            ApplyCompletedSearches();
            return 0;
        case WM_APP_CONVERT_DONE: {
            int pIdx = static_cast<int>(wParam);
            auto* heapName = reinterpret_cast<std::wstring*>(lParam);
            std::wstring selectName;
            if (heapName) {
                selectName = std::move(*heapName);
                delete heapName;
            }
            if (pIdx >= 0 && pIdx < 2) {
                RefreshPane(pIdx, selectName, false, false);
            }
            return 0;
        }
        case WM_APP_THUMBS_READY:
            if (!m_inContextMenu) ApplyCompletedThumbs();
            return 0;
        case WM_APP_PREVIEW_READY:
            if (!m_inContextMenu) ApplyCompletedPreview();
            return 0;
        case WM_NOTIFY: {
            auto* nmh = reinterpret_cast<NMHDR*>(lParam);
            if (!nmh) break;
            for (int p = 0; p < 2; p++) {
                if (!m_panes[p].list) continue;
                LRESULT hdrRes = 0;
                if (macui::HandleDarkHeaderCustomDraw(m_panes[p].list, nmh, &hdrRes)) return hdrRes;
            }
            int pIdx = PaneIndexForList(nmh->hwndFrom);
            if (pIdx < 0) break;

            FinderPane& pane = m_panes[pIdx];
            FinderTab* tab = pane.ActiveTab();

            switch (nmh->code) {
                case NM_SETFOCUS:
                    if (pIdx != m_activePane) SetActivePane(pIdx, false);
                    return 0;
                case NM_CLICK:
                    if (pIdx != m_activePane) SetActivePane(pIdx, false);
                    return 0;
                case NM_DBLCLK:
                    if (pIdx != m_activePane) SetActivePane(pIdx, false);
                    OpenSelection();
                    return 0;
                case LVN_ODCACHEHINT: {
                    auto* hint = reinterpret_cast<NMLVCACHEHINT*>(lParam);
                    if (hint) {
                        pane.cacheHintFrom = hint->iFrom;
                        pane.cacheHintTo = hint->iTo;
                    }
                    return 0;
                }
                case LVN_GETDISPINFOW: {
                    auto* disp = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                    if (!disp || !tab) return 0;
                    int row = disp->item.iItem;
                    const FinderItem* itemPtr = ItemAtVisibleRow(tab, row);
                    if (!itemPtr) return 0;
                    const FinderItem& item = *itemPtr;

                    if (disp->item.mask & LVIF_IMAGE) {
                        int imgIdx = item.iconIndex;
                        if (tab->viewMode == ViewMode::Grid) {
                            imgIdx = (item.gridImageIndex >= 0)
                                ? item.gridImageIndex
                                : GetOrAddGridIconTile(item.iconIndex);
                        } else if (m_detailsZoomIdx > 0) {
                            int tileIdx = GetOrAddDetailsIconTile(item.iconIndex);
                            if (tileIdx >= 0) imgIdx = tileIdx;
                        }
                        disp->item.iImage = imgIdx;
                    }

                    if (disp->item.mask & LVIF_TEXT) {
                        std::wstring& buf = pane.dispTextBuf;
                        buf.clear();
                        const int sub = disp->item.iSubItem;
                        if (sub == 0) {
                            buf = item.name;
                        } else if (tab->globalSearchMode) {
                            if (sub == 1) buf = item.extraColumn;
                            else if (sub == 2) buf = item.typeLabel;
                            else buf = (item.isDir && !item.folderSizeComputed) ? L"" : macui::FormatBytesZh(item.sizeBytes);
                        } else if (IsVirtualThisPc(tab->currentPath)) {
                            if (sub == 1) buf = item.typeLabel;
                            else if (sub == 2) buf = item.sizeBytes > 0 ? macui::FormatBytesZh(item.sizeBytes) : L"";
                            else buf = item.extraColumn;
                        } else if (IsVirtualRecycleBin(tab->currentPath)) {
                            if (sub == 1) buf = item.extraColumn;
                            else if (sub == 2) buf = macui::FormatFileTimeZh(item.modifiedTime);
                            else buf = item.sizeBytes > 0 ? macui::FormatBytesZh(item.sizeBytes) : L"";
                        } else {
                            if (sub == 1) buf = IsArchiveUri(tab->currentPath) ? L"" : macui::FormatFileTimeZh(item.modifiedTime);
                            else if (sub == 2) buf = item.typeLabel;
                            else buf = (item.isDir && !item.folderSizeComputed) ? L"" : macui::FormatBytesZh(item.sizeBytes);
                        }
                        wcsncpy_s(disp->item.pszText, disp->item.cchTextMax, buf.c_str(), _TRUNCATE);
                    }
                    return 0;
                }
                case LVN_BEGINDRAG: {
                    auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                    if (!m_inDragOut && tab && !IsArchiveUri(tab->currentPath)) {
                        auto paths = GetSelectedPaths(pIdx);
                        if (paths.empty() && nmlv) {
                            if (const FinderItem* it = ItemAtVisibleRow(tab, nmlv->iItem)) {
                                if (!it->fullPath.empty() && !it->isRecycleItem) paths.push_back(it->fullPath);
                            }
                        }
                        if (!paths.empty()) {
                            if (GetCapture() == pane.list || GetCapture() == m_hwnd) ReleaseCapture();
                            m_inDragOut = true;
                            bool dropped = StartFileDragAndDrop(m_hwnd, paths);
                            m_inDragOut = false;
                            if (dropped) {
                                RefreshPane(0);
                                if (m_dualPane) RefreshPane(1);
                            }
                        }
                    }
                    return 0;
                }
                case LVN_ITEMCHANGED:
                    if (pIdx == m_activePane && !m_inContextMenu && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) == 0) {
                        UpdatePreviewForSelection(false);
                        if (m_quickLook && m_quickLook->IsVisible()) {
                            auto selItems = GetSelectedItems(pIdx);
                            if (!selItems.empty()) m_quickLook->UpdateItem(selItems.front());
                        }
                    }
                    RenderChrome();
                    return 0;
                case LVN_COLUMNCLICK: {
                    auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                    if (tab) {
                        if (tab->sortColumn == nmlv->iSubItem) tab->sortAscending = !tab->sortAscending;
                        else { tab->sortColumn = nmlv->iSubItem; tab->sortAscending = true; }
                        RebuildVisibleItems(pIdx);
                        SetupListViewColumns(pIdx, false);
                        PopulateListView(pIdx, L"", false);
                        StartAsyncItemMediaWorker(pIdx);
                    }
                    return 0;
                }
                case LVN_BEGINLABELEDITW: {
                    if (!tab || IsVirtualThisPc(tab->currentPath) ||
                        IsVirtualRecycleBin(tab->currentPath) || IsArchiveUri(tab->currentPath)) {
                        return TRUE;
                    }
                    HWND edit = ListView_GetEditControl(pane.list);
                    if (edit) {
                        auto* disp = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                        int row = disp->item.iItem;
                        if (const FinderItem* item = ItemAtVisibleRow(tab, row)) {
                            if (!item->isDir) {
                                size_t dot = item->name.find_last_of(L'.');
                                if (dot != std::wstring::npos && dot > 0) {
                                    PostMessageW(edit, EM_SETSEL, 0, static_cast<LPARAM>(dot));
                                }
                            }
                        }
                    }
                    return FALSE;
                }
                case LVN_ENDLABELEDITW: {
                    auto* disp = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                    if (!tab || !disp->item.pszText || !disp->item.pszText[0]) return FALSE;
                    int row = disp->item.iItem;
                    const FinderItem* itemPtr = ItemAtVisibleRow(tab, row);
                    if (!itemPtr) return FALSE;
                    const FinderItem& item = *itemPtr;
                    std::wstring oldPath = item.fullPath;
                    std::wstring newName = disp->item.pszText;
                    if (RenameFileOrFolder(m_hwnd, oldPath, newName)) {
                        size_t sep = oldPath.find_last_of(L'\\');
                        if (sep != std::wstring::npos) {
                            std::wstring newPath = oldPath.substr(0, sep + 1) + newName;
                            RenameFileTagPath(oldPath, newPath);
                            m_undoStack.Push({UndoActionKind::Rename, {{oldPath, newPath}}});
                        }
                        RefreshPane(pIdx, newName, false, false);
                        return TRUE;
                    }
                    return FALSE;
                }
                case LVN_GETEMPTYMARKUP: {
                    auto* em = reinterpret_cast<NMLVEMPTYMARKUP*>(lParam);
                    em->dwFlags = EMF_CENTERED;
                    PCWSTR text = pane.loading
                        ? maci18n::T(L"Loading\u2026", L"Chargement\u2026", L"\u6b63\u5728\u52a0\u8f7d\u2026")
                        : ((tab && !tab->searchQuery.empty())
                            ? maci18n::T(L"No matching items found", L"Aucun \u00e9l\u00e9ment correspondant", L"\u672a\u627e\u5230\u5339\u914d\u7684\u9879\u76ee")
                            : maci18n::T(L"This folder is empty", L"Ce dossier est vide", L"\u6b64\u6587\u4ef6\u5939\u4e3a\u7a7a"));
                    wcsncpy_s(em->szMarkup, text, ARRAYSIZE(em->szMarkup) - 1);
                    return TRUE;
                }
                case NM_CUSTOMDRAW: {
                    auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                    if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                        return CDRF_NOTIFYITEMDRAW;
                    }
                    if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                        return CDRF_NOTIFYSUBITEMDRAW | CDRF_NOTIFYPOSTPAINT;
                    }
                    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                        int row = static_cast<int>(cd->nmcd.dwItemSpec);
                        bool sel = (ListView_GetItemState(pane.list, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                        bool hidden = false;
                        if (const FinderItem* it = ItemAtVisibleRow(tab, row)) {
                            hidden = it->isHidden;
                        }
                        cd->clrTextBk = sel ? macui::GetThemeSelectionBgRef(m_theme) : macui::GetThemeCanvasColorRef(m_theme);
                        cd->clrText = (cd->iSubItem == 0)
                            ? (hidden ? macui::kTextSecondaryRef : macui::kTextPrimaryRef)
                            : macui::kTextSecondaryRef;
                        return (cd->iSubItem == 0) ? (CDRF_NEWFONT | CDRF_NOTIFYPOSTPAINT) : CDRF_NEWFONT;
                    }
                    if (cd->nmcd.dwDrawStage == (CDDS_ITEMPOSTPAINT | CDDS_SUBITEM) && cd->iSubItem == 0 &&
                        tab && tab->viewMode == ViewMode::Details) {
                        int row = static_cast<int>(cd->nmcd.dwItemSpec);
                        if (const FinderItem* it = ItemAtVisibleRow(tab, row)) {
                            uint8_t tag = GetFileTag(it->fullPath);
                            if (tag != 0) {
                                RECT lblRc{};
                                ListView_GetSubItemRect(pane.list, row, 0, LVIR_LABEL, &lblRc);
                                SIZE ts{};
                                HGDIOBJ oldFont = m_listFont ? SelectObject(cd->nmcd.hdc, m_listFont) : nullptr;
                                GetTextExtentPoint32W(cd->nmcd.hdc, it->name.c_str(),
                                                      static_cast<int>(it->name.size()), &ts);
                                if (oldFont) SelectObject(cd->nmcd.hdc, oldFont);
                                int dotPx = std::max(6, macui::DipToPx(8.0f, m_dpiScale));
                                int gapPx = macui::DipToPx(6.0f, m_dpiScale);
                                int dx = std::min<int>(lblRc.left + ts.cx + gapPx, lblRc.right - dotPx - 4);
                                int dy = lblRc.top + ((lblRc.bottom - lblRc.top) - dotPx) / 2;
                                if (dx > lblRc.left) {
                                    HBRUSH b = CreateSolidBrush(GetTagColorRef(tag));
                                    HPEN p = CreatePen(PS_SOLID, 1, RGB(20, 22, 28));
                                    HGDIOBJ ob = SelectObject(cd->nmcd.hdc, b);
                                    HGDIOBJ op = SelectObject(cd->nmcd.hdc, p);
                                    Ellipse(cd->nmcd.hdc, dx, dy, dx + dotPx, dy + dotPx);
                                    SelectObject(cd->nmcd.hdc, ob);
                                    SelectObject(cd->nmcd.hdc, op);
                                    DeleteObject(b);
                                    DeleteObject(p);
                                }
                            }
                        }
                        return CDRF_DODEFAULT;
                    }
                    if (cd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT &&
                        tab && tab->viewMode == ViewMode::Grid) {
                        int row = static_cast<int>(cd->nmcd.dwItemSpec);
                        if (const FinderItem* it = ItemAtVisibleRow(tab, row)) {
                            uint8_t tag = GetFileTag(it->fullPath);
                            if (tag != 0) {
                                RECT ir{};
                                if (ListView_GetItemRect(pane.list, row, &ir, LVIR_ICON)) {
                                    int dotPx = std::max(8, macui::DipToPx(10.0f, m_dpiScale));
                                    int dx = ir.right - dotPx - 4;
                                    int dy = ir.top + 4;
                                    HBRUSH b = CreateSolidBrush(GetTagColorRef(tag));
                                    HPEN p = CreatePen(PS_SOLID, 1, RGB(18, 20, 26));
                                    HGDIOBJ ob = SelectObject(cd->nmcd.hdc, b);
                                    HGDIOBJ op = SelectObject(cd->nmcd.hdc, p);
                                    Ellipse(cd->nmcd.hdc, dx, dy, dx + dotPx, dy + dotPx);
                                    SelectObject(cd->nmcd.hdc, ob);
                                    SelectObject(cd->nmcd.hdc, op);
                                    DeleteObject(b);
                                    DeleteObject(p);
                                }
                            }
                        }
                        return CDRF_DODEFAULT;
                    }
                    break;
                }
            }
            break;
        }
        case WM_CONTEXTMENU: {
            int pIdx = PaneIndexForList(reinterpret_cast<HWND>(wParam));
            if (pIdx >= 0) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (pt.x == -1 && pt.y == -1) {
                    RECT lr{};
                    GetWindowRect(m_panes[pIdx].list, &lr);
                    pt = {lr.left + 40, lr.top + 40};
                }
                ShowContextMenuAt(pIdx, pt);
                return 0;
            }
            break;
        }
        case WM_DESTROY:
            m_settingsView.reset();
            m_quickLook.reset();
            if (m_shellWindowHost) {
                m_shellWindowHost->Detach();
                m_shellWindowHost->Release();
                m_shellWindowHost = nullptr;
            }
            for (auto& p : m_panes) {
                p.overlaySb.Destroy();
                p.dirGen.fetch_add(1, std::memory_order_release);
                p.thumbGen.fetch_add(1, std::memory_order_release);
                p.watcher.Stop();
            }
            m_previewGen.fetch_add(1, std::memory_order_release);
            m_folderSizeGen.fetch_add(1, std::memory_order_release);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
