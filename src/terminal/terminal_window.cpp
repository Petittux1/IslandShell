#include "terminal_window.h"
#include "../mac_glass_menu.h"
#include "../mac_i18n.h"

#include <shlobj.h>
#include <wincodec.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace macterm {
namespace {

constexpr PCWSTR kTermClass = L"MacTerminal_Wnd";
constexpr float kTitlebarH = 40.0f;
constexpr float kFrameInset = 8.0f;
constexpr float kPanePad = 10.0f;
constexpr UINT_PTR kBlinkTimerId = 1;
constexpr UINT_PTR kAnimTimerId = 2;

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F RgbColor(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                        static_cast<float>(rgb & 0xFF) / 255.0f, a);
}

std::wstring ShellLabel(ShellKind k) {
    if (k == ShellKind::PowerShell7) return L"PowerShell 7";
    if (k == ShellKind::Cmd) return L"CMD";
    return L"PowerShell";
}

std::wstring TermIniPath(bool ensureDir) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) return L"";
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\terminal_settings.ini";
}

std::string EncodeCodepointUtf8(char32_t cp) {
    std::string s;
    if (cp < 0x80) s.push_back(static_cast<char>(cp));
    else if (cp < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    return s;
}

std::wstring CodepointToWide(char32_t cp) {
    std::wstring out;
    if (cp <= 0xFFFF) out.push_back(static_cast<wchar_t>(cp));
    else {
        cp -= 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
    }
    return out;
}

std::wstring SaveClipboardImageToPng(HWND owner) {
    if (!OpenClipboard(owner)) return L"";
    HBITMAP hBmp = nullptr;
    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        hBmp = reinterpret_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
    }
    if (!hBmp) {
        CloseClipboard();
        return L"";
    }
    BITMAP bm{};
    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        CloseClipboard();
        return L"";
    }
    int w = bm.bmWidth, h = bm.bmHeight;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    HDC hdc = GetDC(nullptr);
    GetDIBits(hdc, hBmp, 0, static_cast<UINT>(h), pixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    CloseClipboard();

    // Ensure opaque alpha when source clipboard bitmap has 0 alpha
    bool anyA = false;
    for (size_t i = 3; i < pixels.size(); i += 4) if (pixels[i] != 0) { anyA = true; break; }
    if (!anyA) for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;

    WCHAR tmpDir[MAX_PATH]{};
    GetTempPathW(ARRAYSIZE(tmpDir), tmpDir);
    std::wstring path = std::wstring(tmpDir) + L"MacTerminal_paste_" + std::to_wstring(GetTickCount64()) + L".png";

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) return L"";
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h)))) {
        return L"";
    }
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&pf);
    frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w * 4), static_cast<UINT>(pixels.size()), pixels.data());
    frame->Commit();
    enc->Commit();
    return path;
}

}  // namespace

MacTerminalWindow::~MacTerminalWindow() {
    m_hyperGlass.Detach();
    m_tabs.clear();
    DiscardD2D();
}

void MacTerminalWindow::LoadSettings() {
    std::wstring ini = TermIniPath(false);
    if (ini.empty()) return;
    int sh = GetPrivateProfileIntW(L"Terminal", L"defaultShell", 0, ini.c_str());
    m_settings.defaultShell = static_cast<ShellKind>(std::clamp(sh, 0, 2));
    m_settings.fontSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Terminal", L"fontSize", 13, ini.c_str())), 11, 20);
    m_settings.cursorStyle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Terminal", L"cursorStyle", 0, ini.c_str())), 0, 2);
}

void MacTerminalWindow::SaveSettings() const {
    std::wstring ini = TermIniPath(true);
    if (ini.empty()) return;
    WritePrivateProfileStringW(L"Terminal", L"defaultShell", std::to_wstring(static_cast<int>(m_settings.defaultShell)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Terminal", L"fontSize", std::to_wstring(m_settings.fontSize).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Terminal", L"cursorStyle", std::to_wstring(m_settings.cursorStyle).c_str(), ini.c_str());
}

bool MacTerminalWindow::Create(const std::wstring& initialCwd, ShellKind initialShell, bool useExplicitShell) {
    LoadSettings();
    m_defaultCwd = initialCwd;
    if (m_defaultCwd.empty()) {
        PWSTR home = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &home)) && home) {
            m_defaultCwd = home;
            CoTaskMemFree(home);
        }
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.lpszClassName = kTermClass;
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);

    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY)) || dpi == 0) dpi = 96;
    int w = std::min<int>(mi.rcWork.right - mi.rcWork.left - 80, macui::DipToPx(960.0f, dpi / 96.0f));
    int h = std::min<int>(mi.rcWork.bottom - mi.rcWork.top - 80, macui::DipToPx(620.0f, dpi / 96.0f));
    int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, kTermClass, L"MacTerminal",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
        x, y, w, h, nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;

    ChangeWindowMessageFilterEx(m_hwnd, macui::GetGradientThemeChangedMessage(), MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, maci18n::GetLangChangedMessage(), MSGFLT_ALLOW, nullptr);

    m_dpiScale = macui::GetWindowDpiScale(m_hwnd);
    m_theme = macui::LoadGradientTheme();
    EnsureD2D();
    RebuildFonts();
    ApplyTheme(m_theme);

    AddTab(useExplicitShell ? initialShell : m_settings.defaultShell, m_defaultCwd);
    macui::ShowWindowWithOpenAnim(m_hwnd);
    SetTimer(m_hwnd, kBlinkTimerId, 530, nullptr);
    return true;
}

void MacTerminalWindow::ApplyTheme(const macui::GradientTheme& th) {
    m_theme = th;
    const bool wantHg = (m_theme.backdropMode >= 2);
    const bool hadHg = (m_lastBackdropMode >= 2);
    const bool wantAcrylic = (m_theme.backdropMode == 1) && m_theme.transparency > 0.005f;
    if (!wantHg) {
        macui::GlassExposeHandler() = nullptr;
        m_hyperGlass.Detach();
    }
    if (m_hwnd && (m_lastBackdropMode < 0 || wantHg != hadHg || wantAcrylic != m_lastAcrylic)) {
        m_lastAcrylic = wantAcrylic;
        MARGINS m{-1, -1, -1, -1};
        macui::ApplyMacLiquidGlassBackdrop(m_hwnd, m, wantAcrylic, false, wantHg);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    m_lastBackdropMode = m_theme.backdropMode;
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
    Render();
}

void MacTerminalWindow::EnsureD2D() {
    if (!m_d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    if (!m_dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    if (m_dw && !m_fontUi) {
        m_dw->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.0f, L"", &m_fontUi);
        if (m_fontUi) {
            m_fontUi->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontUi->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dw->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.0f, L"", &m_fontGlyph);
        if (m_fontGlyph) {
            m_fontGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontGlyph->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void MacTerminalWindow::RebuildFonts() {
    if (!m_dw) return;
    m_fontMono.Reset();
    const float sz = static_cast<float>(m_settings.fontSize);
    HRESULT hr = m_dw->CreateTextFormat(L"Cascadia Mono", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        sz, L"zh-CN", &m_fontMono);
    if (FAILED(hr) || !m_fontMono) {
        m_dw->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               sz, L"zh-CN", &m_fontMono);
    }
    if (m_fontMono) {
        m_fontMono->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(m_dw->CreateTextLayout(L"MMMMMMMMMM", 10, m_fontMono.Get(), 1000.0f, 100.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            tl->GetMetrics(&tm);
            m_cellW = std::max(5.0f, tm.width / 10.0f);
            m_cellH = std::max(12.0f, std::ceil(tm.height + 2.0f));
        }
    }
}

void MacTerminalWindow::DiscardD2D() {
    m_surface.Release();
    m_fontMono.Reset();
    m_fontUi.Reset();
    m_fontGlyph.Reset();
    m_dw.Reset();
    m_d2d.Reset();
}

MacTerminalWindow::Tab* MacTerminalWindow::ActiveTab() {
    if (m_activeTab >= 0 && m_activeTab < static_cast<int>(m_tabs.size())) return &m_tabs[m_activeTab];
    return nullptr;
}

MacTerminalWindow::Pane* MacTerminalWindow::ActivePane() {
    Tab* t = ActiveTab();
    if (!t || t->panes.empty()) return nullptr;
    if (t->activePane >= 0 && t->activePane < static_cast<int>(t->panes.size())) return t->panes[t->activePane].get();
    return t->panes[0].get();
}

void MacTerminalWindow::ComputeLayout(float winW, float winH) {
    const float tabsL = 88.0f;
    m_gearRect = D2D1::RectF(winW - 38.0f, 7.0f, winW - 10.0f, 33.0f);
    const float maxR = m_gearRect.left - 34.0f;
    const int n = static_cast<int>(m_tabs.size());
    float tw = n > 0 ? std::clamp((maxR - tabsL - (n - 1) * 6.0f) / n, 24.0f, 180.0f) : 140.0f;
    float x = tabsL;
    for (int i = 0; i < n; i++) {
        m_tabs[i].tabRect = D2D1::RectF(x, 6.0f, x + tw, 34.0f);
        // Many tabs: no close button on a tab too narrow to be clicked beside it.
        m_tabs[i].closeRect = tw < 60.0f ? D2D1::RectF(0, 0, 0, 0) : D2D1::RectF(x + tw - 22.0f, 10.0f, x + tw - 4.0f, 30.0f);
        x += tw + 6.0f;
    }
    m_newTabRect = D2D1::RectF(std::min(x + 2.0f, m_gearRect.left - 30.0f), 8.0f, std::min(x + 26.0f, m_gearRect.left - 6.0f), 32.0f);

    if (Tab* t = ActiveTab()) {
        float l = kFrameInset;
        float tp = kTitlebarH;
        float r = winW - kFrameInset;
        float b = winH - kFrameInset;
        const size_t np = t->panes.size();
        if (np == 1) {
            t->panes[0]->rect = D2D1::RectF(l, tp, r, b);
        } else if (np == 2) {
            if (t->splitVertical) {
                float mid = (tp + b) * 0.5f;
                t->panes[0]->rect = D2D1::RectF(l, tp, r, mid - 2.0f);
                t->panes[1]->rect = D2D1::RectF(l, mid + 2.0f, r, b);
            } else {
                float mid = (l + r) * 0.5f;
                t->panes[0]->rect = D2D1::RectF(l, tp, mid - 2.0f, b);
                t->panes[1]->rect = D2D1::RectF(mid + 2.0f, tp, r, b);
            }
        } else {
            float midX = (l + r) * 0.5f;
            float midY = (tp + b) * 0.5f;
            if (np >= 1) t->panes[0]->rect = D2D1::RectF(l, tp, midX - 2.0f, midY - 2.0f);
            if (np >= 2) t->panes[1]->rect = D2D1::RectF(midX + 2.0f, tp, r, midY - 2.0f);
            if (np >= 3) t->panes[2]->rect = D2D1::RectF(l, midY + 2.0f, np == 3 ? r : (midX - 2.0f), b);
            if (np >= 4) t->panes[3]->rect = D2D1::RectF(midX + 2.0f, midY + 2.0f, r, b);
        }
    }
}

void MacTerminalWindow::ResizeAllPtys() {
    if (!m_hwnd) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    ComputeLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale), macui::PxToDip(rc.bottom - rc.top, m_dpiScale));
    if (Tab* t = ActiveTab()) {
        for (auto& p : t->panes) {
            if (!p->session) continue;
            int cols = std::max(16, static_cast<int>((p->rect.right - p->rect.left - kPanePad * 2.0f) / m_cellW));
            int rows = std::max(4, static_cast<int>((p->rect.bottom - p->rect.top - kPanePad * 2.0f) / m_cellH));
            p->session->Resize(cols, rows);
            p->session->CopySnapshot(p->snap);
        }
    }
}

void MacTerminalWindow::AddTab(ShellKind shell, const std::wstring& cwd) {
    Tab t;
    t.title = ShellLabel(shell);
    auto p = std::make_unique<Pane>();
    p->session = std::make_unique<ConPtySession>();
    t.panes.push_back(std::move(p));
    m_tabs.push_back(std::move(t));
    m_activeTab = static_cast<int>(m_tabs.size()) - 1;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    ComputeLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale), macui::PxToDip(rc.bottom - rc.top, m_dpiScale));
    Pane* np = ActivePane();
    int cols = np ? std::max(16, static_cast<int>((np->rect.right - np->rect.left - kPanePad * 2.0f) / m_cellW)) : 80;
    int rows = np ? std::max(4, static_cast<int>((np->rect.bottom - np->rect.top - kPanePad * 2.0f) / m_cellH)) : 24;
    if (np) {
        np->session->Start(m_hwnd, shell, cwd, cols, rows);
        np->session->CopySnapshot(np->snap);
    }
    Render();
}

void MacTerminalWindow::CloseTab(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_tabs.size())) return;
    m_tabs.erase(m_tabs.begin() + idx);
    if (m_tabs.empty()) {
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        return;
    }
    m_activeTab = std::clamp(m_activeTab, 0, static_cast<int>(m_tabs.size()) - 1);
    ResizeAllPtys();
    Render();
}

void MacTerminalWindow::SplitActivePane(bool vertical) {
    Tab* t = ActiveTab();
    if (!t || t->panes.size() >= 4) return;
    t->splitVertical = vertical;
    auto p = std::make_unique<Pane>();
    p->session = std::make_unique<ConPtySession>();
    t->panes.push_back(std::move(p));
    t->activePane = static_cast<int>(t->panes.size()) - 1;
    ResizeAllPtys();
    if (Pane* np = ActivePane()) {
        int cols = std::max(16, static_cast<int>((np->rect.right - np->rect.left - kPanePad * 2.0f) / m_cellW));
        int rows = std::max(4, static_cast<int>((np->rect.bottom - np->rect.top - kPanePad * 2.0f) / m_cellH));
        np->session->Start(m_hwnd, m_settings.defaultShell, m_defaultCwd, cols, rows);
        np->session->CopySnapshot(np->snap);
    }
    Render();
}

void MacTerminalWindow::CloseActivePane() {
    Tab* t = ActiveTab();
    if (!t) return;
    if (t->panes.size() <= 1) {
        CloseTab(m_activeTab);
        return;
    }
    t->panes.erase(t->panes.begin() + t->activePane);
    t->activePane = std::clamp(t->activePane, 0, static_cast<int>(t->panes.size()) - 1);
    ResizeAllPtys();
    Render();
}

std::wstring MacTerminalWindow::ExtractSelectedText(const Pane& p) const {
    if (!p.hasSel || p.snap.lines.empty()) return L"";
    int l0 = p.selStartLine, c0 = p.selStartCol;
    int l1 = p.selEndLine, c1 = p.selEndCol;
    if (l0 > l1 || (l0 == l1 && c0 > c1)) { std::swap(l0, l1); std::swap(c0, c1); }
    l0 = std::clamp(l0, 0, static_cast<int>(p.snap.lines.size()) - 1);
    l1 = std::clamp(l1, 0, static_cast<int>(p.snap.lines.size()) - 1);
    std::wstring out;
    for (int l = l0; l <= l1; l++) {
        const auto& row = p.snap.lines[l].cells;
        int start = (l == l0) ? std::max(0, c0) : 0;
        int end = (l == l1) ? std::min<int>(static_cast<int>(row.size()) - 1, c1) : static_cast<int>(row.size()) - 1;
        std::wstring line;
        for (int c = start; c <= end; c++) {
            if (row[c].flags & 0x80) continue;
            line += CodepointToWide(row[c].ch);
        }
        while (!line.empty() && line.back() == L' ') line.pop_back();
        out += line;
        if (l < l1) out += L"\r\n";
    }
    return out;
}

void MacTerminalWindow::CopySelection() {
    Pane* p = ActivePane();
    if (!p || !p->hasSel) return;
    std::wstring txt = ExtractSelectedText(*p);
    if (txt.empty() || !OpenClipboard(m_hwnd)) return;
    EmptyClipboard();
    SIZE_T sz = (txt.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (hg) {
        memcpy(GlobalLock(hg), txt.c_str(), sz);
        GlobalUnlock(hg);
        if (!SetClipboardData(CF_UNICODETEXT, hg)) GlobalFree(hg);
    }
    CloseClipboard();
}

void MacTerminalWindow::PasteClipboard() {
    Pane* p = ActivePane();
    if (!p || !p->session) return;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        if (OpenClipboard(m_hwnd)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
                    std::wstring text(w);
                    GlobalUnlock(h);
                    if (p->session->BracketedPaste()) p->session->WriteUtf8("\x1b[200~");
                    p->session->WriteWide(SanitizePaste(text));
                    if (p->session->BracketedPaste()) p->session->WriteUtf8("\x1b[201~");
                }
            }
            CloseClipboard();
        }
        return;
    }
    // Screenshot / image paste off UI thread -> writes PNG path to PTY
    if (IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_DIB)) {
        HWND hwnd = m_hwnd;
        // The pane may close while encoding: the UI thread looks the session up again.
        ConPtySession* sess = p->session.get();
        std::thread([hwnd, sess]() {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::wstring png = SaveClipboardImageToPng(hwnd);
            CoUninitialize();
            if (!png.empty()) {
                auto* quoted = new std::wstring(L"\"" + png + L"\"");
                if (!PostMessageW(hwnd, WM_APP_TERM_PASTE, reinterpret_cast<WPARAM>(sess), reinterpret_cast<LPARAM>(quoted))) delete quoted;
            }
        }).detach();
    }
}

void MacTerminalWindow::ShowShellPickerMenu(POINT screenPt) {
    auto mk = [](int id, PCWSTR lbl, bool enabled, WCHAR glyph) {
        macui::GlassMenuItem it{};
        it.id = id; it.label = lbl; it.enabled = enabled; it.iconGlyph = glyph;
        return it;
    };
    std::vector<macui::GlassMenuItem> items = {
        mk(1, L"PowerShell", true, L'\uE756'),
        mk(2, L"PowerShell 7 (pwsh)", !FindPowerShell7Path().empty(), L'\uE756'),
        mk(3, maci18n::T(L"Command Prompt (CMD)", L"Invite de commandes (CMD)", L"\u547d\u4ee4\u63d0\u793a\u7b26 (CMD)"), true, L'\uE756'),
    };
    int r = macui::ShowMacGlassMenu(m_hwnd, screenPt, items);
    if (r == 1) AddTab(ShellKind::PowerShell5, m_defaultCwd);
    else if (r == 2) AddTab(ShellKind::PowerShell7, m_defaultCwd);
    else if (r == 3) AddTab(ShellKind::Cmd, m_defaultCwd);
}

void MacTerminalWindow::ShowSettingsMenu() {
    POINT pt{macui::DipToPx(m_gearRect.left, m_dpiScale), macui::DipToPx(m_gearRect.bottom + 4.0f, m_dpiScale)};
    ClientToScreen(m_hwnd, &pt);

    auto mk = [](int id, PCWSTR lbl, bool chk = false, WCHAR glyph = 0) {
        macui::GlassMenuItem it{};
        it.id = id; it.label = lbl; it.checked = chk; it.iconGlyph = glyph;
        return it;
    };
    macui::GlassMenuItem shMenu{}; shMenu.label = maci18n::T(L"Default Shell", L"Shell par d\u00e9faut", L"\u9ed8\u8ba4 Shell"); shMenu.iconGlyph = L'\uE756';
    shMenu.children = {
        mk(10, L"PowerShell", m_settings.defaultShell == ShellKind::PowerShell5),
        mk(11, L"PowerShell 7", m_settings.defaultShell == ShellKind::PowerShell7),
        mk(12, L"CMD", m_settings.defaultShell == ShellKind::Cmd),
    };
    macui::GlassMenuItem szMenu{}; szMenu.label = maci18n::T(L"Font Size", L"Taille de police", L"\u5b57\u4f53\u5927\u5c0f"); szMenu.iconGlyph = L'\uE8D2';
    szMenu.children = {
        mk(20, L"11 pt", m_settings.fontSize == 11),
        mk(21, L"12 pt", m_settings.fontSize == 12),
        mk(22, L"13 pt", m_settings.fontSize == 13),
        mk(23, L"14 pt", m_settings.fontSize == 14),
        mk(24, L"16 pt", m_settings.fontSize == 16),
        mk(25, L"18 pt", m_settings.fontSize == 18),
    };
    macui::GlassMenuItem bgMenu{}; bgMenu.label = maci18n::T(L"Backdrop", L"Arri\u00e8re-plan", L"\u80cc\u666f\u6750\u8d28"); bgMenu.iconGlyph = L'\uE790';
    bgMenu.children = {
        mk(30, maci18n::T(L"Opaque", L"Opaque", L"\u4e0d\u900f\u660e"), m_theme.backdropMode == 0),
        mk(31, maci18n::T(L"Acrylic", L"Acrylique", L"\u4e9a\u514b\u529b"), m_theme.backdropMode == 1),
        mk(32, L"HyperGlass", m_theme.backdropMode == 2),
        mk(33, L"UltraGlass", m_theme.backdropMode == 3),
    };
    macui::GlassMenuItem cuMenu{}; cuMenu.label = maci18n::T(L"Cursor Style", L"Style du curseur", L"\u5149\u6807\u6837\u5f0f"); cuMenu.iconGlyph = L'\uE70F';
    cuMenu.children = {
        mk(40, maci18n::T(L"Bar", L"Barre", L"\u7ad6\u7ebf"), m_settings.cursorStyle == 0),
        mk(41, maci18n::T(L"Block", L"Bloc", L"\u65b9\u5757"), m_settings.cursorStyle == 1),
        mk(42, maci18n::T(L"Underline", L"Soulign\u00e9", L"\u4e0b\u5212\u7ebf"), m_settings.cursorStyle == 2),
    };

    std::vector<macui::GlassMenuItem> items = {shMenu, szMenu, bgMenu, cuMenu};
    // HyperGlass / UltraGlass presets: ids 100+ (10 per setting), values in percent.
    const bool isUgMenu = (m_theme.backdropMode == 3);
    float* const hgFields[4] = {
        isUgMenu ? &m_theme.ugFrost : &m_theme.hgFrost,
        isUgMenu ? &m_theme.ugRefraction : &m_theme.hgRefraction,
        isUgMenu ? &m_theme.ugTint : &m_theme.hgTint,
        isUgMenu ? &m_theme.ugSaturation : &m_theme.hgSaturation,
    };
    static const int kPresets[4][5] = {{0, 25, 45, 65, 90}, {0, 25, 45, 65, 90}, {0, 20, 35, 55, 80}, {80, 100, 118, 140, 170}};
    static const int kUgTrPresets[5] = {0, 25, 45, 65, 85};
    std::wstring presetText[4][5];
    std::wstring ugTrText[5];
    if (m_theme.backdropMode >= 2) {
        if (isUgMenu) {
            macui::GlassMenuItem trMenu{};
            trMenu.label = maci18n::T(L"UltraGlass Transparency", L"Transparence UltraGlass", L"UltraGlass \u900f\u660e\u5ea6");
            trMenu.iconGlyph = L'\uE790';
            for (int i = 0; i < 5; i++) {
                ugTrText[i] = std::to_wstring(kUgTrPresets[i]) + L"%";
                trMenu.children.push_back(mk(160 + i, ugTrText[i].c_str(),
                                             std::lround(m_theme.ugTransparency * 100.0f) == kUgTrPresets[i]));
            }
            items.push_back(trMenu);
        }
        const PCWSTR names[4] = {
            maci18n::T(L"Frost (Blur)", L"Givre (Flou)", L"\u78e8\u7802 (\u6a21\u7cca)"), maci18n::T(L"Refraction", L"R\u00e9fraction", L"\u6298\u5c04"),
            maci18n::T(L"Tint", L"Teinte", L"\u7740\u8272"), maci18n::T(L"Saturation", L"Saturation", L"\u9971\u548c\u5ea6")};
        for (int f = 0; f < 4; f++) {
            macui::GlassMenuItem menu{}; menu.label = names[f]; menu.iconGlyph = L'\uE790';
            for (int i = 0; i < 5; i++) {
                presetText[f][i] = std::to_wstring(kPresets[f][i]) + L"%";
                menu.children.push_back(mk(100 + f * 10 + i, presetText[f][i].c_str(),
                                           std::lround(*hgFields[f] * 100.0f) == kPresets[f][i]));
            }
            items.push_back(menu);
        }
        items.push_back(mk(150, maci18n::T(L"Freeze when unfocused", L"Figer hors focus", L"\u5931\u7126\u65f6\u51bb\u7ed3"), m_theme.hgFreezeUnfocused));
    }
    int cmd = macui::ShowMacGlassMenu(m_hwnd, pt, items);
    if (cmd >= 10 && cmd <= 12) { m_settings.defaultShell = static_cast<ShellKind>(cmd - 10); SaveSettings(); }
    else if (cmd >= 20 && cmd <= 25) {
        static const int kSizes[6] = {11, 12, 13, 14, 16, 18};
        m_settings.fontSize = kSizes[cmd - 20];
        SaveSettings();
        RebuildFonts();
        ResizeAllPtys();
    } else if (cmd >= 30 && cmd <= 33) {
        m_theme.backdropMode = cmd - 30;
        m_theme.transparencyEnabled = (m_theme.backdropMode != 0);
        macui::SaveAndBroadcastGradientTheme(m_theme);
        ApplyTheme(m_theme);
    } else if (cmd >= 160 && cmd < 165) {
        m_theme.ugTransparency = kUgTrPresets[cmd - 160] / 100.0f;
        macui::SaveAndBroadcastGradientTheme(m_theme);
        ApplyTheme(m_theme);
    } else if ((cmd >= 100 && cmd < 140) || cmd == 150) {
        if (cmd == 150) m_theme.hgFreezeUnfocused = !m_theme.hgFreezeUnfocused;
        else *hgFields[(cmd - 100) / 10] = kPresets[(cmd - 100) / 10][(cmd - 100) % 10] / 100.0f;
        macui::SaveAndBroadcastGradientTheme(m_theme);
        ApplyTheme(m_theme);
    } else if (cmd >= 40 && cmd <= 42) {
        m_settings.cursorStyle = cmd - 40;
        SaveSettings();
    }
    Render();
}

bool MacTerminalWindow::HitTestCell(const Pane& p, float dipX, float dipY, int& outLine, int& outCol) const {
    if (!PtIn(p.rect, dipX, dipY) || p.snap.lines.empty()) return false;
    int col = std::clamp(static_cast<int>((dipX - p.rect.left - kPanePad) / m_cellW), 0, p.snap.cols - 1);
    int visRow = std::clamp(static_cast<int>((dipY - p.rect.top - kPanePad) / m_cellH), 0, p.snap.rows - 1);
    int total = static_cast<int>(p.snap.lines.size());
    int base = std::max(0, total - p.snap.rows - p.scrollOffset);
    outLine = std::clamp(base + visRow, 0, total - 1);
    outCol = col;
    return true;
}

void MacTerminalWindow::Render(HDC targetDc) {
    if (!m_hwnd) return;
    EnsureD2D();
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = std::max<int>(1, rc.right - rc.left);
    int pxH = std::max<int>(1, rc.bottom - rc.top);
    float winW = macui::PxToDip(pxW, m_dpiScale);
    float winH = macui::PxToDip(pxH, m_dpiScale);
    ComputeLayout(winW, winH);

    ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale);
    if (!rt) return;

    ComPtr<ID2D1SolidColorBrush> br;
    rt->CreateSolidColorBrush(macui::kCanvasD2D(), &br);
    if (br) {
        const D2D1_RECT_F fullR = D2D1::RectF(0, 0, winW, winH);
        const float bgAlpha = (m_theme.backdropMode == 0) ? 1.0f
            : (m_theme.backdropMode == 2 ? 0.12f : (m_theme.backdropMode == 3 ? 0.68f * m_theme.UltraScrimScale() : 0.78f));
        macui::FillThemeGradientBackdrop(rt, fullR, fullR, m_theme, bgAlpha, m_theme.backdropMode != 0);

        const uint32_t effAccent = macui::GetEffectiveAccentRgb(m_theme);
        const D2D1_COLOR_F accent = macui::GetThemeAccentD2D(m_theme);

        // Titlebar window buttons (macOS/Windows synced)
        int hovAct = (m_hoverKind == 1) ? 0 : (m_hoverKind == 2 ? 1 : (m_hoverKind == 3 ? 2 : -1));
        macui::DrawWindowButtons(m_d2d.Get(), rt, 20.0f, m_active, m_tlHoverAnim, hovAct,
                                 m_theme.windowBtnStyle, m_theme.windowBtnOrder, IsZoomed(m_hwnd) != FALSE,
                                 macui::kTrafficLeftMargin, m_winBtnHover);

        // Tabs
        for (size_t i = 0; i < m_tabs.size(); i++) {
            const bool act = (static_cast<int>(i) == m_activeTab);
            const bool hasClose = m_tabs[i].closeRect.right > 0.0f;
            const bool hov = (m_hoverKind == 6 || m_hoverKind == 7) && m_hoverIdx == static_cast<int>(i);
            macui::DrawLiquidGlassPill(rt, br.Get(), m_tabs[i].tabRect, 7.0f, act, hov, effAccent);
            br->SetColor(act ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
            rt->DrawTextW(m_tabs[i].title.c_str(), static_cast<UINT32>(m_tabs[i].title.size()),
                          m_fontUi.Get(),
                          D2D1::RectF(m_tabs[i].tabRect.left + (hasClose ? 10.0f : 6.0f), m_tabs[i].tabRect.top,
                                      hasClose ? m_tabs[i].closeRect.left - 2.0f : m_tabs[i].tabRect.right - 2.0f,
                                      m_tabs[i].tabRect.bottom),
                          br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (hasClose && (act || hov)) {
                br->SetColor(macui::kTextMutedD2D());
                rt->DrawTextW(L"\u00d7", 1, m_fontUi.Get(), m_tabs[i].closeRect, br.Get());
            }
        }

        // '+' and gear buttons
        if (m_hoverKind == 4) macui::DrawLiquidGlassPill(rt, br.Get(), m_newTabRect, 6.0f, false, true, effAccent);
        br->SetColor(m_hoverKind == 4 ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
        rt->DrawTextW(L"\uE710", 1, m_fontGlyph.Get(), m_newTabRect, br.Get());
        if (m_hoverKind == 5) macui::DrawLiquidGlassPill(rt, br.Get(), m_gearRect, 6.0f, false, true, effAccent);
        br->SetColor(m_hoverKind == 5 ? macui::kTextPrimaryD2D() : macui::kTextSecondaryD2D());
        rt->DrawTextW(L"\uE713", 1, m_fontGlyph.Get(), m_gearRect, br.Get());

        // Active tab panes
        if (Tab* tab = ActiveTab()) {
            for (size_t pi = 0; pi < tab->panes.size(); pi++) {
                const Pane& pane = *tab->panes[pi];
                const bool focusedPane = (static_cast<int>(pi) == tab->activePane);
                D2D1_ROUNDED_RECT prr = D2D1::RoundedRect(pane.rect, 10.0f, 10.0f);
                br->SetColor(RgbColor(0x0E1017, m_theme.backdropMode == 0 ? 0.96f
                    : (m_theme.backdropMode == 2 ? 0.18f : (m_theme.backdropMode == 3 ? 0.68f * m_theme.UltraScrimScale() : 0.72f))));
                rt->FillRoundedRectangle(prr, br.Get());
                br->SetColor(focusedPane && tab->panes.size() > 1 ? accent : RgbColor(0xFFFFFF, 0.09f));
                rt->DrawRoundedRectangle(prr, br.Get(), focusedPane && tab->panes.size() > 1 ? 1.5f : 1.0f);

                rt->PushAxisAlignedClip(pane.rect, D2D1_ANTIALIAS_MODE_ALIASED);
                const auto& snap = pane.snap;
                const int total = static_cast<int>(snap.lines.size());
                const int base = std::max(0, total - snap.rows - pane.scrollOffset);

                int sL0 = 0, sC0 = 0, sL1 = 0, sC1 = 0;
                if (pane.hasSel) {
                    sL0 = pane.selStartLine; sC0 = pane.selStartCol;
                    sL1 = pane.selEndLine; sC1 = pane.selEndCol;
                    if (sL0 > sL1 || (sL0 == sL1 && sC0 > sC1)) { std::swap(sL0, sL1); std::swap(sC0, sC1); }
                }

                for (int r = 0; r < snap.rows; r++) {
                    int lineIdx = base + r;
                    if (lineIdx < 0 || lineIdx >= total) continue;
                    const auto& cells = snap.lines[lineIdx].cells;
                    float y = pane.rect.top + kPanePad + r * m_cellH;

                    // Selection highlight
                    if (pane.hasSel && lineIdx >= sL0 && lineIdx <= sL1) {
                        int cA = (lineIdx == sL0) ? sC0 : 0;
                        int cB = (lineIdx == sL1) ? sC1 : (snap.cols - 1);
                        br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.34f));
                        rt->FillRectangle(D2D1::RectF(pane.rect.left + kPanePad + cA * m_cellW, y,
                                                      pane.rect.left + kPanePad + (cB + 1) * m_cellW, y + m_cellH), br.Get());
                    }

                    // Batch same-color text runs for fast GPU rendering
                    int c = 0;
                    while (c < static_cast<int>(cells.size()) && c < snap.cols) {
                        const auto& cell = cells[c];
                        if (cell.flags & 0x80) { c++; continue; }
                        uint32_t fg = (cell.flags & 0x10) ? ((cell.flags & 0x20) ? cell.bg : 0x12151E) : cell.fg;
                        uint32_t bg = (cell.flags & 0x10) ? cell.fg : cell.bg;
                        bool hasBg = (cell.flags & 0x20) != 0 || (cell.flags & 0x10) != 0;

                        std::wstring run;
                        int startC = c;
                        while (c < static_cast<int>(cells.size()) && c < snap.cols) {
                            const auto& cc = cells[c];
                            if (cc.flags & 0x80) { c++; continue; }
                            uint32_t cfg = (cc.flags & 0x10) ? ((cc.flags & 0x20) ? cc.bg : 0x12151E) : cc.fg;
                            uint32_t cbg = (cc.flags & 0x10) ? cc.fg : cc.bg;
                            bool chasBg = (cc.flags & 0x20) != 0 || (cc.flags & 0x10) != 0;
                            if (cfg != fg || cbg != bg || chasBg != hasBg) break;
                            run += CodepointToWide(cc.ch);
                            c++;
                        }
                        int span = c - startC;
                        float x = pane.rect.left + kPanePad + startC * m_cellW;
                        if (hasBg) {
                            br->SetColor(RgbColor(bg, 0.92f));
                            rt->FillRectangle(D2D1::RectF(x, y, x + span * m_cellW, y + m_cellH), br.Get());
                        }
                        bool allSpaces = true;
                        for (wchar_t ch : run) if (ch != L' ') { allSpaces = false; break; }
                        if (!allSpaces && m_fontMono) {
                            br->SetColor(RgbColor(fg, 1.0f));
                            rt->DrawTextW(run.c_str(), static_cast<UINT32>(run.size()), m_fontMono.Get(),
                                          D2D1::RectF(x, y, x + span * m_cellW + 8.0f, y + m_cellH),
                                          br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        }
                    }
                }

                // Cursor
                if (focusedPane && m_active && pane.scrollOffset == 0 && snap.cursorVisible && m_cursorBlinkOn) {
                    float cx = pane.rect.left + kPanePad + snap.cursorX * m_cellW;
                    float cy = pane.rect.top + kPanePad + snap.cursorY * m_cellH;
                    br->SetColor(accent);
                    if (m_settings.cursorStyle == 0) {
                        rt->FillRectangle(D2D1::RectF(cx, cy + 1.0f, cx + 2.0f, cy + m_cellH - 1.0f), br.Get());
                    } else if (m_settings.cursorStyle == 1) {
                        br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.55f));
                        rt->FillRectangle(D2D1::RectF(cx, cy + 1.0f, cx + m_cellW, cy + m_cellH - 1.0f), br.Get());
                    } else {
                        rt->FillRectangle(D2D1::RectF(cx, cy + m_cellH - 3.0f, cx + m_cellW, cy + m_cellH - 1.0f), br.Get());
                    }
                }
                rt->PopAxisAlignedClip();
            }
        }
    }

    if (targetDc) m_surface.EndAndBlit(targetDc);
    else {
        HDC hdc = GetDC(m_hwnd);
        m_surface.EndAndBlit(hdc);
        ReleaseDC(m_hwnd, hdc);
    }
}

LRESULT CALLBACK MacTerminalWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<MacTerminalWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<MacTerminalWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->OnMessage(msg, wp, lp);
}

LRESULT MacTerminalWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (macui::HandleGlassExposeMessage(m_hwnd, msg, wp)) return 0;
    if (macui::HandleOpenAnimUncloakMessage(m_hwnd, msg, wp)) {
        ApplyTheme(m_theme);
        if (m_hyperGlass.IsAttached()) {
            m_hyperGlass.RevealNow();
            m_hyperGlass.RenderNow();
        }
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

    switch (msg) {
        case WM_NCCALCSIZE: {
            LRESULT out = 0;
            if (macui::HandleBorderlessNcCalcSize(m_hwnd, wp, lp, &out)) return out;
            break;
        }
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT wr{}; GetWindowRect(m_hwnd, &wr);
            if (!IsZoomed(m_hwnd)) {
                int b = macui::DipToPx(7.0f, m_dpiScale);
                bool l = pt.x < wr.left + b, r = pt.x >= wr.right - b;
                bool t = pt.y < wr.top + b, bt = pt.y >= wr.bottom - b;
                if (t && l) return HTTOPLEFT;
                if (t && r) return HTTOPRIGHT;
                if (bt && l) return HTBOTTOMLEFT;
                if (bt && r) return HTBOTTOMRIGHT;
                if (l) return HTLEFT;
                if (r) return HTRIGHT;
                if (t) return HTTOP;
                if (bt) return HTBOTTOM;
            }
            ScreenToClient(m_hwnd, &pt);
            float dx = macui::PxToDip(pt.x, m_dpiScale);
            float dy = macui::PxToDip(pt.y, m_dpiScale);
            if (dy < kTitlebarH) {
                if (macui::HitTestWindowButtons(dx, dy, 20.0f, m_theme.windowBtnStyle, m_theme.windowBtnOrder) >= 0) return HTCLIENT;
                if (PtIn(m_newTabRect, dx, dy) || PtIn(m_gearRect, dx, dy)) return HTCLIENT;
                for (const auto& t : m_tabs) if (PtIn(t.tabRect, dx, dy)) return HTCLIENT;
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_NCLBUTTONDBLCLK:
            if (wp == HTCAPTION) { ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
            break;
        case WM_NCACTIVATE:
            if (IsIconic(m_hwnd)) break;
            // -1: no classic white frame painted over the window when the focus changes.
            return DefWindowProcW(m_hwnd, msg, wp, static_cast<LPARAM>(-1));
        case WM_NCPAINT:
            return 0;
        case WM_ACTIVATE:
            m_active = (LOWORD(wp) != WA_INACTIVE);
            if (m_active) {
                m_cursorBlinkOn = true;
                SetTimer(m_hwnd, kBlinkTimerId, 530, nullptr);
            } else {
                KillTimer(m_hwnd, kBlinkTimerId);  // 0% idle CPU when unfocused
            }
            if (m_hyperGlass.IsAttached()) {
                m_hyperGlass.SetCare(m_active ? hyperglass::GlassCare::Front
                    : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind));
                m_hyperGlass.UpdateBounds();
            }
            Render();
            return 0;
        case WM_SETTINGCHANGE:
        case WM_POWERBROADCAST: {
            const bool isSettingRefresh = (msg == WM_SETTINGCHANGE) &&
                (lp == 0 ||
                 _wcsicmp(reinterpret_cast<PCWSTR>(lp), L"ImmersiveColorSet") == 0 ||
                 wp == SPI_SETHIGHCONTRAST);
            const bool isPowerRefresh = (msg == WM_POWERBROADCAST) && (wp == PBT_APMPOWERSTATUSCHANGE);
            if ((isSettingRefresh || isPowerRefresh) && m_theme.backdropMode == 1) {
                MARGINS m{-1, -1, -1, -1};
                macui::ApplyMacLiquidGlassBackdrop(m_hwnd, m, true, true, false);
                Render();
            }
            break;
        }
        case WM_GETMINMAXINFO:
            macui::ApplyMinTrackDip(m_hwnd, lp, 420.0f, 240.0f);
            return 0;
        case WM_DPICHANGED: {
            m_dpiScale = static_cast<float>(HIWORD(wp)) / 96.0f;
            const auto* prc = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(m_hwnd, nullptr, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeAllPtys();
            ApplyTheme(m_theme);  // glass corner radius is in px; also repaints
            return 0;
        }
        case WM_WINDOWPOSCHANGED:
            macui::RepaintOnMonitorChange(m_hwnd, m_paintMonitor);
            if (m_hyperGlass.IsAttached()) m_hyperGlass.UpdateBounds();
            break;
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) {
                KillTimer(m_hwnd, kBlinkTimerId);
                if (m_hyperGlass.IsAttached()) m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
                SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                return 0;
            }
            if (m_active) SetTimer(m_hwnd, kBlinkTimerId, 530, nullptr);
            if (m_hyperGlass.IsAttached()) {
                m_hyperGlass.SetCare(m_active ? hyperglass::GlassCare::Front
                    : (m_theme.hgFreezeUnfocused ? hyperglass::GlassCare::Frozen : hyperglass::GlassCare::Behind));
                m_hyperGlass.UpdateBounds();
            }
            ResizeAllPtys();
            Render();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Render(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wp == kBlinkTimerId) {
                m_cursorBlinkOn = !m_cursorBlinkOn;
                Render();
            } else if (wp == kAnimTimerId) {
                bool any = false;
                float d = m_tlHoverTarget - m_tlHoverAnim;
                if (std::fabs(d) <= 0.04f) m_tlHoverAnim = m_tlHoverTarget;
                else { m_tlHoverAnim += d * 0.28f; any = true; }
                int hovAct = (m_hoverKind == 1) ? 0 : (m_hoverKind == 2 ? 1 : (m_hoverKind == 3 ? 2 : -1));
                for (int i = 0; i < 3; i++) {
                    float t = (i == hovAct) ? 1.0f : 0.0f;
                    float bd = t - m_winBtnHover[i];
                    if (std::fabs(bd) <= 0.008f) m_winBtnHover[i] = t;
                    else { m_winBtnHover[i] += bd * 0.24f; any = true; }
                }
                if (!any) KillTimer(m_hwnd, kAnimTimerId);
                Render();
            }
            return 0;
        case WM_APP_TERM_DIRTY:
            if (Tab* t = ActiveTab()) {
                for (auto& p : t->panes) if (p->session) p->session->CopySnapshot(p->snap);
            }
            Render();
            return 0;
        case WM_APP_TERM_TITLE:
            if (Tab* t = ActiveTab()) {
                if (Pane* p = ActivePane(); p && p->session) {
                    std::wstring tt = p->session->Title();
                    if (!tt.empty()) t->title = tt;
                }
            }
            Render();
            return 0;
        case WM_APP_TERM_PASTE: {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
            for (auto& tab : m_tabs) {
                for (auto& pane : tab.panes) {
                    ConPtySession* s = pane->session.get();
                    if (s == reinterpret_cast<ConPtySession*>(wp) && s->IsAlive()) s->WriteWide(*text);
                }
            }
            return 0;
        }
        case WM_APP_TERM_EXITED: {
            auto* dead = reinterpret_cast<ConPtySession*>(wp);
            for (size_t ti = 0; ti < m_tabs.size(); ti++) {
                for (size_t pi = 0; pi < m_tabs[ti].panes.size(); pi++) {
                    if (m_tabs[ti].panes[pi]->session.get() == dead) {
                        if (m_tabs[ti].panes.size() > 1) {
                            m_tabs[ti].panes.erase(m_tabs[ti].panes.begin() + static_cast<ptrdiff_t>(pi));
                            m_tabs[ti].activePane = std::clamp(m_tabs[ti].activePane, 0, static_cast<int>(m_tabs[ti].panes.size()) - 1);
                            ResizeAllPtys();
                            Render();
                        } else {
                            CloseTab(static_cast<int>(ti));
                        }
                        return 0;
                    }
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lp), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lp), m_dpiScale);
            if (m_selecting) {
                if (Pane* p = ActivePane()) {
                    HitTestCell(*p, dx, dy, p->selEndLine, p->selEndCol);
                    Render();
                }
                return 0;
            }
            int hk = 0, hi = -1;
            if (dy < kTitlebarH) {
                int tl = macui::HitTestWindowButtons(dx, dy, 20.0f, m_theme.windowBtnStyle, m_theme.windowBtnOrder);
                if (tl >= 0) hk = 1 + tl;
                else if (PtIn(m_newTabRect, dx, dy)) hk = 4;
                else if (PtIn(m_gearRect, dx, dy)) hk = 5;
                else {
                    for (int i = 0; i < static_cast<int>(m_tabs.size()); i++) {
                        if (PtIn(m_tabs[i].closeRect, dx, dy)) { hk = 7; hi = i; break; }
                        if (PtIn(m_tabs[i].tabRect, dx, dy)) { hk = 6; hi = i; break; }
                    }
                }
            }
            float nt = macui::IsOverWindowButtonsGroup(dx, dy, 20.0f, m_theme.windowBtnStyle) ? 1.0f : 0.0f;
            if (nt != m_tlHoverTarget || (m_theme.windowBtnStyle == 1 && hk != m_hoverKind)) {
                m_tlHoverTarget = nt;
                SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            }
            if (hk != m_hoverKind || hi != m_hoverIdx) {
                m_hoverKind = hk; m_hoverIdx = hi;
                SetCursor(LoadCursorW(nullptr, hk != 0 ? IDC_HAND : IDC_IBEAM));
                Render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            m_tlHoverTarget = 0.0f;
            SetTimer(m_hwnd, kAnimTimerId, 16, nullptr);
            if (m_hoverKind != 0) { m_hoverKind = 0; m_hoverIdx = -1; Render(); }
            return 0;
        case WM_LBUTTONDOWN: {
            float dx = macui::PxToDip(GET_X_LPARAM(lp), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lp), m_dpiScale);
            if (dy >= kTitlebarH) {
                if (Tab* t = ActiveTab()) {
                    for (size_t i = 0; i < t->panes.size(); i++) {
                        if (PtIn(t->panes[i]->rect, dx, dy)) {
                            t->activePane = static_cast<int>(i);
                            auto& p = *t->panes[i];
                            if (HitTestCell(p, dx, dy, p.selStartLine, p.selStartCol)) {
                                p.selEndLine = p.selStartLine;
                                p.selEndCol = p.selStartCol;
                                p.hasSel = false;
                                m_selecting = true;
                                SetCapture(m_hwnd);
                            }
                            Render();
                            break;
                        }
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (m_selecting) {
                m_selecting = false;
                ReleaseCapture();
                if (Pane* p = ActivePane()) {
                    p->hasSel = (p->selStartLine != p->selEndLine || p->selStartCol != p->selEndCol);
                }
                Render();
                return 0;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lp), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lp), m_dpiScale);
            if (dy < kTitlebarH) {
                int tl = macui::HitTestWindowButtons(dx, dy, 20.0f, m_theme.windowBtnStyle, m_theme.windowBtnOrder);
                if (tl == 0) { PostMessageW(m_hwnd, WM_CLOSE, 0, 0); return 0; }
                if (tl == 1) { ShowWindow(m_hwnd, SW_MINIMIZE); return 0; }
                if (tl == 2) { ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
                if (PtIn(m_newTabRect, dx, dy)) { AddTab(m_settings.defaultShell, m_defaultCwd); return 0; }
                if (PtIn(m_gearRect, dx, dy)) { ShowSettingsMenu(); return 0; }
                for (int i = 0; i < static_cast<int>(m_tabs.size()); i++) {
                    if (PtIn(m_tabs[i].closeRect, dx, dy)) { CloseTab(i); return 0; }
                    if (PtIn(m_tabs[i].tabRect, dx, dy)) { m_activeTab = i; ResizeAllPtys(); Render(); return 0; }
                }
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            float dx = macui::PxToDip(GET_X_LPARAM(lp), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lp), m_dpiScale);
            POINT sp{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(m_hwnd, &sp);
            if (dy < kTitlebarH && PtIn(m_newTabRect, dx, dy)) {
                ShowShellPickerMenu(sp);
                return 0;
            }
            if (dy >= kTitlebarH) {
                Pane* p = ActivePane();
                auto mk = [](int id, PCWSTR lbl, PCWSTR sc, bool en, WCHAR glyph) {
                    macui::GlassMenuItem it{};
                    it.id = id; it.label = lbl; it.shortcut = sc; it.enabled = en; it.iconGlyph = glyph;
                    return it;
                };
                std::vector<macui::GlassMenuItem> items = {
                    mk(1, maci18n::T(L"Copy", L"Copier", L"\u590d\u5236"), L"Ctrl+Shift+C", p && p->hasSel, L'\uE8C8'),
                    mk(2, maci18n::T(L"Paste", L"Coller", L"\u7c98\u8d34"), L"Ctrl+Shift+V", true, L'\uE77F'),
                    {0, L"", L"", true},
                    mk(3, maci18n::T(L"Split Right", L"Scinder \u00e0 droite", L"\u5411\u53f3\u5206\u5c4f"), L"Ctrl+Shift+D", true, L'\uE8A9'),
                    mk(4, maci18n::T(L"Split Down", L"Scinder en bas", L"\u5411\u4e0b\u5206\u5c4f"), L"Ctrl+Shift+E", true, L'\uE8A9'),
                    mk(5, maci18n::T(L"New Tab", L"Nouvel onglet", L"\u65b0\u5efa\u6807\u7b7e\u9875"), L"Ctrl+Shift+T", true, L'\uE710'),
                };
                int cmd = macui::ShowMacGlassMenu(m_hwnd, sp, items);
                if (cmd == 1) CopySelection();
                else if (cmd == 2) PasteClipboard();
                else if (cmd == 3) SplitActivePane(false);
                else if (cmd == 4) SplitActivePane(true);
                else if (cmd == 5) AddTab(m_settings.defaultShell, m_defaultCwd);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (Pane* p = ActivePane()) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                int maxOff = std::max(0, p->snap.scrollbackCount);
                p->scrollOffset = std::clamp(p->scrollOffset + (delta > 0 ? 3 : -3), 0, maxOff);
                Render();
            }
            return 0;
        }
        case WM_CHAR: {
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 && (GetKeyState(VK_SHIFT) & 0x8000) != 0) return 0;
            Pane* p = ActivePane();
            if (!p || !p->session) return 0;
            wchar_t wc = static_cast<wchar_t>(wp);
            if (wc == 3 && p->hasSel) return 0;  // handled as Copy in WM_KEYDOWN
            if (wc == 22) return 0;              // Ctrl+V handled in WM_KEYDOWN
            // ConPTY reads 0x08 as Ctrl+Backspace (delete word), so swap the two.
            if (wc == 0x08) wc = 0x7F;
            else if (wc == 0x7F) wc = 0x08;
            p->scrollOffset = 0;
            p->hasSel = false;
            p->session->WriteUtf8(EncodeCodepointUtf8(static_cast<char32_t>(wc)));
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (ctrl && wp == VK_OEM_COMMA) { ShowSettingsMenu(); return 0; }
            if (ctrl && shift && wp == 'T') { AddTab(m_settings.defaultShell, m_defaultCwd); return 0; }
            if (ctrl && shift && wp == 'W') { CloseActivePane(); return 0; }
            if (ctrl && shift && wp == 'D') { SplitActivePane(false); return 0; }
            if (ctrl && shift && wp == 'E') { SplitActivePane(true); return 0; }
            if (ctrl && shift && wp == 'C') { CopySelection(); return 0; }
            if (ctrl && (wp == 'V' || (shift && wp == 'V'))) { PasteClipboard(); return 0; }
            Pane* p = ActivePane();
            if (ctrl && wp == 'C' && p && p->hasSel) { CopySelection(); p->hasSel = false; Render(); return 0; }
            if (alt && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN)) {
                if (Tab* t = ActiveTab(); t && t->panes.size() > 1) {
                    int dir = (wp == VK_RIGHT || wp == VK_DOWN) ? 1 : -1;
                    int np = static_cast<int>(t->panes.size());
                    t->activePane = (t->activePane + dir + np) % np;
                    Render();
                }
                return 0;
            }
            if (msg == WM_SYSKEYDOWN) break;  // DefWindowProc: Alt+F4, Alt+Space, F10
            if (!p || !p->session) return 0;
            switch (wp) {
                case VK_UP: p->session->WriteUtf8("\x1b[A"); return 0;
                case VK_DOWN: p->session->WriteUtf8("\x1b[B"); return 0;
                case VK_RIGHT: p->session->WriteUtf8("\x1b[C"); return 0;
                case VK_LEFT: p->session->WriteUtf8("\x1b[D"); return 0;
                case VK_HOME: p->session->WriteUtf8("\x1b[H"); return 0;
                case VK_END: p->session->WriteUtf8("\x1b[F"); return 0;
                case VK_DELETE: p->session->WriteUtf8("\x1b[3~"); return 0;
                case VK_PRIOR: p->session->WriteUtf8("\x1b[5~"); return 0;
                case VK_NEXT: p->session->WriteUtf8("\x1b[6~"); return 0;
            }
            return 0;
        }
        case WM_DESTROY:
            KillTimer(m_hwnd, kBlinkTimerId);
            KillTimer(m_hwnd, kAnimTimerId);
            m_hyperGlass.Detach();
            m_tabs.clear();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

}  // namespace macterm
