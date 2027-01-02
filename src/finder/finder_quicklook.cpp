#include "finder_quicklook.h"
#include "finder_archive.h"
#include "finder_pdf.h"
#include "finder_tags.h"
#include "../mac_gradient_theme.h"
#include "../mac_i18n.h"

#include <commctrl.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kQuickLookClass = L"MacFinder_QuickLook";
constexpr UINT WM_APP_QL_READY = WM_APP + 1;
constexpr float kHeaderH = 44.0f;
constexpr float kPad = 14.0f;

bool PtInD2D(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring LowerExt(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    std::wstring ext = path.substr(dot);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

bool IsQlImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
           ext == L".gif" || ext == L".tif" || ext == L".tiff" || ext == L".webp" ||
           ext == L".heic" || ext == L".heif" || ext == L".ico";
}

bool IsKnownTextExt(const std::wstring& ext) {
    static const PCWSTR kText[] = {
        L".txt", L".md", L".markdown", L".json", L".xml", L".yaml", L".yml",
        L".toml", L".ini", L".cfg", L".conf", L".log", L".csv", L".tsv",
        L".c", L".h", L".cc", L".cpp", L".hpp", L".cxx", L".cs", L".java",
        L".py", L".js", L".mjs", L".ts", L".tsx", L".jsx", L".html", L".htm",
        L".css", L".scss", L".sql", L".sh", L".ps1", L".psm1", L".bat", L".cmd",
        L".rs", L".go", L".lua", L".rb", L".php", L".swift", L".kt", L".cmake",
        L".gitignore", L".env", L".reg", L".svg",
    };
    for (PCWSTR k : kText) {
        if (ext == k) return true;
    }
    return false;
}

bool DecodeWicBitmap(const std::wstring& path,
                     int maxEdge,
                     std::vector<uint8_t>& outPixels,
                     int& outW, int& outH, int& outOrigW, int& outOrigH) {
    outPixels.clear();
    outW = outH = outOrigW = outOrigH = 0;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    outOrigW = static_cast<int>(w);
    outOrigH = static_cast<int>(h);

    ComPtr<IWICBitmapSource> src = frame;
    if (static_cast<int>(w) > maxEdge || static_cast<int>(h) > maxEdge) {
        double scale = static_cast<double>(maxEdge) / static_cast<double>(std::max(w, h));
        UINT tw = std::max<UINT>(1, static_cast<UINT>(w * scale + 0.5));
        UINT th = std::max<UINT>(1, static_cast<UINT>(h * scale + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant))) {
            src = scaler;
            w = tw;
            h = th;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    outW = static_cast<int>(w);
    outH = static_cast<int>(h);
    UINT stride = w * 4;
    outPixels.resize(static_cast<size_t>(stride) * h);
    return SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(outPixels.size()), outPixels.data()));
}

bool ExtractHBitmapPixels(HBITMAP hbmp, std::vector<uint8_t>& outPixels, int& outW, int& outH) {
    outPixels.clear();
    outW = outH = 0;
    if (!hbmp) return false;
    BITMAP bm{};
    if (!GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return false;
    outW = bm.bmWidth;
    outH = bm.bmHeight;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = outW;
    bmi.bmiHeader.biHeight = -outH;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    outPixels.resize(static_cast<size_t>(outW) * outH * 4);
    HDC hdc = GetDC(nullptr);
    int rows = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(outH), outPixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (rows == 0) {
        outPixels.clear();
        return false;
    }
    // Check if alpha channel is all zero (common for opaque shell thumbs) and force opaque
    bool anyAlpha = false;
    for (size_t i = 3; i < outPixels.size(); i += 4) {
        if (outPixels[i] != 0) { anyAlpha = true; break; }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < outPixels.size(); i += 4) outPixels[i] = 255;
    }
    return true;
}

bool LoadTextPreview(const std::wstring& path, bool forceCheck, std::wstring& outText, int& outLines) {
    outText.clear();
    outLines = 0;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart < 0) {
        CloseHandle(hFile);
        return false;
    }
    if (forceCheck && sz.QuadPart > 256 * 1024) {
        CloseHandle(hFile);
        return false;
    }
    constexpr size_t kMaxBytes = 64 * 1024;
    size_t toRead = static_cast<size_t>(std::min<LONGLONG>(sz.QuadPart, kMaxBytes));
    std::string raw(toRead, '\0');
    DWORD got = 0;
    if (toRead > 0) ReadFile(hFile, raw.data(), static_cast<DWORD>(toRead), &got, nullptr);
    CloseHandle(hFile);
    raw.resize(got);

    if (raw.empty()) {
        outText = L"(empty file)";
        return true;
    }

    bool isUtf16Le = (raw.size() >= 2 && static_cast<uint8_t>(raw[0]) == 0xFF && static_cast<uint8_t>(raw[1]) == 0xFE);
    bool isUtf8Bom = (raw.size() >= 3 && static_cast<uint8_t>(raw[0]) == 0xEF &&
                      static_cast<uint8_t>(raw[1]) == 0xBB && static_cast<uint8_t>(raw[2]) == 0xBF);
    if (forceCheck && !isUtf16Le && !isUtf8Bom) {
        size_t checkLen = std::min<size_t>(raw.size(), 4096);
        for (size_t i = 0; i < checkLen; i++) {
            uint8_t b = static_cast<uint8_t>(raw[i]);
            if (b == 0) return false;  // binary
        }
    }

    std::wstring wide;
    if (isUtf16Le) {
        size_t wc = (raw.size() - 2) / 2;
        wide.assign(reinterpret_cast<const wchar_t*>(raw.data() + 2), wc);
    } else {
        size_t off = isUtf8Bom ? 3 : 0;
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data() + off,
                                    static_cast<int>(raw.size() - off), nullptr, 0);
        UINT cp = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (n <= 0) {
            cp = CP_ACP;
            flags = 0;
            n = MultiByteToWideChar(cp, flags, raw.data() + off,
                                    static_cast<int>(raw.size() - off), nullptr, 0);
        }
        if (n > 0) {
            wide.resize(static_cast<size_t>(n));
            MultiByteToWideChar(cp, flags, raw.data() + off,
                                static_cast<int>(raw.size() - off), wide.data(), n);
        }
    }

    // Normalize line endings to CRLF for Win32 EDIT control
    outText.reserve(wide.size() + 256);
    int lines = 1;
    for (size_t i = 0; i < wide.size(); i++) {
        if (wide[i] == L'\r') {
            outText.push_back(L'\r');
            if (i + 1 < wide.size() && wide[i + 1] == L'\n') {
                outText.push_back(L'\n');
                i++;
            } else {
                outText.push_back(L'\n');
            }
            lines++;
        } else if (wide[i] == L'\n') {
            outText.push_back(L'\r');
            outText.push_back(L'\n');
            lines++;
        } else {
            outText.push_back(wide[i]);
        }
    }
    if (sz.QuadPart > static_cast<LONGLONG>(kMaxBytes)) {
        outText += L"\r\n\r\n\u2026 (truncated at 64 KB)";
    }
    outLines = lines;
    return true;
}

std::wstring FormatDuration(ULONGLONG ticks100ns) {
    ULONGLONG totalSec = ticks100ns / 10000000ULL;
    ULONGLONG h = totalSec / 3600;
    ULONGLONG m = (totalSec % 3600) / 60;
    ULONGLONG s = totalSec % 60;
    WCHAR buf[64]{};
    if (h > 0) std::swprintf(buf, ARRAYSIZE(buf), L"%llu:%02llu:%02llu", h, m, s);
    else std::swprintf(buf, ARRAYSIZE(buf), L"%llu:%02llu", m, s);
    return buf;
}

}  // namespace

QuickLookWindow::~QuickLookWindow() {
    m_load->gen.fetch_add(1, std::memory_order_release);
    DiscardD2D();
    m_hyperGlass.Detach();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_monoFont) { DeleteObject(m_monoFont); m_monoFont = nullptr; }
    if (m_textBgBrush) { DeleteObject(m_textBgBrush); m_textBgBrush = nullptr; }
}

bool QuickLookWindow::IsVisible() const {
    return m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd);
}

void QuickLookWindow::Hide() {
    m_load->gen.fetch_add(1, std::memory_order_release);
    if (m_hwnd && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        if (m_hyperGlass.IsAttached()) m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
    }
    if (m_owner && IsWindow(m_owner)) {
        SetForegroundWindow(m_owner);
    }
}

void QuickLookWindow::ApplyBackdrop(bool forceRefresh) {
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
    COLORREF rim = RGB(84, 92, 110);
    DwmSetWindowAttribute(m_hwnd, static_cast<DWMWINDOWATTRIBUTE>(34), &rim, sizeof(rim));
    SyncHyperGlass(true);
}

void QuickLookWindow::SyncHyperGlass(bool forceParams) {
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
                hp.cornerRadiusPx = 10.0f * m_dpiScale;
                m_hyperGlass.SetParams(hp);
            }
            const bool visible = IsWindowVisible(m_hwnd);
            m_hyperGlass.SetCare(visible
                ? (m_active ? hyperglass::GlassCare::Front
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

void QuickLookWindow::BounceHgSurfaceIfNeeded() {
    if (!m_needHgSurfaceBounce || m_theme.backdropMode < 2 || !m_hwnd || !IsWindowVisible(m_hwnd)) return;
    m_needHgSurfaceBounce = false;
    RECT wr{};
    if (GetWindowRect(m_hwnd, &wr)) {
        const UINT f = SWP_NOMOVE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
        SetWindowPos(m_hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top + 1, f);
        SetWindowPos(m_hwnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, f);
    }
}

void QuickLookWindow::SetTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    ApplyBackdrop(false);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void QuickLookWindow::PositionOverOwner(HWND owner) {
    RECT prc{};
    if (owner && IsWindow(owner)) GetWindowRect(owner, &prc);
    else {
        prc = {100, 100, 1100, 780};
    }
    HMONITOR mon = MonitorFromRect(&prc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        mi.rcWork = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    // Move to the owner's monitor first, so the size below uses that screen's scale.
    RECT cur{};
    GetWindowRect(m_hwnd, &cur);
    SetWindowPos(m_hwnd, nullptr, mi.rcWork.left + (workW - (cur.right - cur.left)) / 2,
                 mi.rcWork.top + (workH - (cur.bottom - cur.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const float scale = macui::GetWindowDpiScale(m_hwnd);
    if (scale != m_dpiScale) {
        m_dpiScale = scale;
        RebuildMonoFont();
    }
    int w = std::clamp(static_cast<int>(workW * 0.56), macui::DipToPx(560.0f, m_dpiScale), macui::DipToPx(980.0f, m_dpiScale));
    int h = std::clamp(static_cast<int>(workH * 0.64), macui::DipToPx(420.0f, m_dpiScale), macui::DipToPx(720.0f, m_dpiScale));
    int x = prc.left + ((prc.right - prc.left) - w) / 2;
    int y = prc.top + ((prc.bottom - prc.top) - h) / 2;
    x = std::clamp(x, static_cast<int>(mi.rcWork.left + 16), static_cast<int>(mi.rcWork.right - w - 16));
    y = std::clamp(y, static_cast<int>(mi.rcWork.top + 16), static_cast<int>(mi.rcWork.bottom - h - 16));
    SetWindowPos(m_hwnd, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
}

bool QuickLookWindow::EnsureCreated(HWND owner) {
    if (m_hwnd && IsWindow(m_hwnd)) return true;
    m_owner = owner;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kQuickLookClass;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    m_hwnd = CreateWindowExW(
        0, kQuickLookClass, L"Quick Look",
        WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
        100, 100, 760, 540,
        owner, nullptr, hInst, this);
    if (!m_hwnd) return false;

    m_dpiScale = macui::GetWindowDpiScale(m_hwnd);
    m_theme = macui::LoadGradientTheme();
    ApplyBackdrop(true);

    if (!m_textBgBrush) m_textBgBrush = CreateSolidBrush(RGB(18, 21, 28));

    m_textEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
        0, 0, 100, 100, m_hwnd, reinterpret_cast<HMENU>(2001), hInst, nullptr);
    if (m_textEdit) {
        SetWindowTheme(m_textEdit, L"DarkMode_Explorer", nullptr);
        RebuildMonoFont();
        SendMessageW(m_textEdit, EM_SETLIMITTEXT, 0, 0);
        SetWindowSubclass(m_textEdit, TextEditSubclassProc, 0x514C4B31, reinterpret_cast<DWORD_PTR>(this));
    }

    PositionOverOwner(owner);
    LayoutChildren();
    return true;
}

bool QuickLookWindow::ShowOrToggle(HWND owner,
                                   const FinderItem& item,
                                   std::function<void(int delta)> onStepItem,
                                   std::function<void(const std::wstring& path)> onOpenItem) {
    m_onStepItem = std::move(onStepItem);
    m_onOpenItem = std::move(onOpenItem);

    if (IsVisible() && _wcsicmp(m_currentPath.c_str(), item.fullPath.c_str()) == 0) {
        Hide();
        return false;
    }

    bool wasHidden = !IsVisible();
    if (!EnsureCreated(owner)) return false;
    if (wasHidden) PositionOverOwner(owner);
    SetTheme(macui::LoadGradientTheme());
    StartLoadForItem(item);
    ShowWindow(m_hwnd, SW_SHOW);
    BounceHgSurfaceIfNeeded();
    SyncHyperGlass(false);
    SetForegroundWindow(m_hwnd);
    SetFocus(m_kind == ContentKind::Text && m_textEdit ? m_textEdit : m_hwnd);
    return true;
}

void QuickLookWindow::UpdateItem(const FinderItem& item) {
    if (!IsVisible()) return;
    if (_wcsicmp(m_currentPath.c_str(), item.fullPath.c_str()) == 0) return;
    StartLoadForItem(item);
}

void QuickLookWindow::StartLoadForItem(const FinderItem& item, uint32_t pdfPage) {
    const uint64_t myGen = m_load->gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_currentPath = item.fullPath;
    m_currentItem = item;
    m_title = item.name;
    m_tagId = GetFileTag(item.fullPath);
    m_isPdf = (!item.isDir && !item.isArchiveEntry && IsPdfExt(item.fullPath));
    m_pdfPageIndex = pdfPage;
    if (!m_isPdf) m_pdfPageCount = 0;
    m_subtitle = maci18n::T(L"Loading\u2026", L"Chargement\u2026", L"\u6b63\u5728\u52a0\u8f7d\u2026");
    m_metaLine1.clear();
    m_metaLine2.clear();
    m_kind = ContentKind::Loading;
    m_bitmap.Reset();
    m_pixels.clear();
    if (m_textEdit) ShowWindow(m_textEdit, SW_HIDE);
    InvalidateRect(m_hwnd, nullptr, FALSE);

    HWND notify = m_hwnd;
    FinderItem copy = item;
    std::thread([load = m_load, myGen, notify, copy, pdfPage]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LoadedPayload pay;
        pay.gen = myGen;
        pay.path = copy.fullPath;

        const maci18n::UiLang lang = maci18n::GetUiLang();
        std::wstring sizeStr = copy.isDir ? L"" : macui::FormatBytesZh(copy.sizeBytes);
        std::wstring modStr = macui::FormatFileTimeZh(copy.modifiedTime);
        pay.metaLine1 = copy.typeLabel;
        if (!sizeStr.empty()) pay.metaLine1 += (pay.metaLine1.empty() ? L"" : L"  \u2022  ") + sizeStr;
        if (!modStr.empty()) pay.metaLine1 += (pay.metaLine1.empty() ? L"" : L"  \u2022  ") + modStr;
        pay.metaLine2 = copy.fullPath;

        std::wstring ext = LowerExt(copy.fullPath);

        if (!copy.isDir && !copy.isArchiveEntry && IsPdfExt(copy.fullPath)) {
            int pageCount = 0;
            if (RenderPdfPageBgra(copy.fullPath, 1400, pay.bgraPixels, pay.pxW, pay.pxH, pageCount, pdfPage)) {
                pay.kind = ContentKind::Image;
                pay.origW = pay.pxW;
                pay.origH = pay.pxH;
                pay.isPdf = true;
                pay.pdfPageCount = pageCount;
                pay.pdfPageIndex = (pageCount > 0 && pdfPage >= static_cast<uint32_t>(pageCount))
                    ? static_cast<uint32_t>(pageCount - 1) : pdfPage;
                pay.subtitle = maci18n::Pick(lang, L"Page ", L"Page ", L"\u7b2c ") +
                               std::to_wstring(pay.pdfPageIndex + 1) + L" / " + std::to_wstring(pageCount) +
                               (lang == maci18n::UiLang::Zh ? L" \u9875" : L"") +
                               (sizeStr.empty() ? L"" : (L"  \u2022  " + sizeStr));
            }
        }

        if (pay.kind == ContentKind::Empty && !copy.isDir && !copy.isArchiveEntry && IsQlImageExt(ext) &&
            DecodeWicBitmap(copy.fullPath, 2048, pay.bgraPixels, pay.pxW, pay.pxH, pay.origW, pay.origH)) {
            pay.kind = ContentKind::Image;
            pay.subtitle = std::to_wstring(pay.origW) + L"\u00d7" + std::to_wstring(pay.origH) +
                           (sizeStr.empty() ? L"" : (L"  \u2022  " + sizeStr));
        } else if (!copy.isDir && !copy.isArchiveEntry && IsBrowsableArchiveExt(copy.fullPath)) {
            std::vector<ArchiveEntry> entries;
            if (ListArchiveEntries(copy.fullPath, entries)) {
                pay.kind = ContentKind::Text;
                uint64_t totalSz = 0;
                for (const auto& e : entries) totalSz += e.sizeBytes;
                pay.subtitle = std::to_wstring(entries.size()) + L" " +
                               maci18n::Pick(lang, L"entries", L"\u00e9l\u00e9ments", L"\u9879") +
                               L"  \u2022  " + macui::FormatBytesZh(totalSz);
                std::wstring text;
                text.reserve(std::min<size_t>(entries.size(), 200) * 64);
                size_t limit = std::min<size_t>(entries.size(), 200);
                for (size_t i = 0; i < limit; i++) {
                    const auto& e = entries[i];
                    text += e.isDir ? L"[DIR]  " : L"       ";
                    text += e.innerPath;
                    if (!e.isDir) {
                        text += L"  (" + macui::FormatBytesZh(e.sizeBytes) + L")";
                    }
                    text += L"\r\n";
                }
                if (entries.size() > limit) {
                    text += L"\r\n\u2026 +" + std::to_wstring(entries.size() - limit) + L" more entries";
                }
                pay.textContent = std::move(text);
            }
        } else if (!copy.isDir && !copy.isArchiveEntry && IsKnownTextExt(ext)) {
            int lines = 0;
            if (LoadTextPreview(copy.fullPath, false, pay.textContent, lines)) {
                pay.kind = ContentKind::Text;
                pay.subtitle = std::to_wstring(lines) + L" " +
                               maci18n::Pick(lang, L"lines", L"lignes", L"\u884c") +
                               (sizeStr.empty() ? L"" : (L"  \u2022  " + sizeStr));
            }
        }

        if (pay.kind == ContentKind::Empty) {
            // Try shell thumbnail (covers PDF, Office, Video, Audio album art, folders)
            ComPtr<IShellItemImageFactory> factory;
            if (SUCCEEDED(SHCreateItemFromParsingName(copy.fullPath.c_str(), nullptr, IID_PPV_ARGS(&factory))) && factory) {
                HBITMAP hb = nullptr;
                SIZE want{768, 768};
                if (SUCCEEDED(factory->GetImage(want, SIIGBF_BIGGERSIZEOK, &hb)) && hb) {
                    if (ExtractHBitmapPixels(hb, pay.bgraPixels, pay.pxW, pay.pxH)) {
                        pay.kind = ContentKind::ShellThumb;
                        pay.origW = pay.pxW;
                        pay.origH = pay.pxH;
                    }
                    DeleteObject(hb);
                }
            }
            // Also try media metadata (duration, resolution)
            ComPtr<IPropertyStore> ps;
            if (SUCCEEDED(SHGetPropertyStoreFromParsingName(copy.fullPath.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps))) && ps) {
                PROPVARIANT pv{};
                PropVariantInit(&pv);
                std::wstring extra;
                if (SUCCEEDED(ps->GetValue(PKEY_Video_FrameWidth, &pv)) && pv.vt == VT_UI4 && pv.ulVal > 0) {
                    UINT vw = pv.ulVal;
                    PropVariantClear(&pv);
                    if (SUCCEEDED(ps->GetValue(PKEY_Video_FrameHeight, &pv)) && pv.vt == VT_UI4 && pv.ulVal > 0) {
                        extra += std::to_wstring(vw) + L"\u00d7" + std::to_wstring(pv.ulVal);
                    }
                }
                PropVariantClear(&pv);
                if (SUCCEEDED(ps->GetValue(PKEY_Media_Duration, &pv)) && pv.vt == VT_UI8 && pv.uhVal.QuadPart > 0) {
                    if (!extra.empty()) extra += L"  \u2022  ";
                    extra += FormatDuration(pv.uhVal.QuadPart);
                }
                PropVariantClear(&pv);
                if (!extra.empty()) {
                    pay.subtitle = extra + (sizeStr.empty() ? L"" : (L"  \u2022  " + sizeStr));
                }
            }
            if (pay.subtitle.empty()) {
                pay.subtitle = sizeStr.empty() ? copy.typeLabel : sizeStr;
            }
            // If shell thumbnail failed on an unknown small file, try auto-detecting text.
            if (pay.kind == ContentKind::Empty && !copy.isDir && !copy.isArchiveEntry) {
                int lines = 0;
                if (LoadTextPreview(copy.fullPath, true, pay.textContent, lines)) {
                    pay.kind = ContentKind::Text;
                    pay.subtitle = std::to_wstring(lines) + L" " +
                                   maci18n::Pick(lang, L"lines", L"lignes", L"\u884c") +
                                   (sizeStr.empty() ? L"" : (L"  \u2022  " + sizeStr));
                }
            }
        }

        CoUninitialize();
        if (load->gen.load(std::memory_order_acquire) != myGen) return;
        {
            std::lock_guard<std::mutex> lock(load->mu);
            load->pending = std::move(pay);
        }
        if (IsWindow(notify)) PostMessageW(notify, WM_APP_QL_READY, 0, 0);
    }).detach();
}

void QuickLookWindow::StepPdfPage(int delta) {
    if (!m_isPdf || m_pdfPageCount <= 1) return;
    int next = static_cast<int>(m_pdfPageIndex) + delta;
    next = std::clamp(next, 0, m_pdfPageCount - 1);
    if (static_cast<uint32_t>(next) != m_pdfPageIndex) {
        StartLoadForItem(m_currentItem, static_cast<uint32_t>(next));
    }
}

void QuickLookWindow::ApplyLoadedPayload() {
    LoadedPayload pay;
    {
        std::lock_guard<std::mutex> lock(m_load->mu);
        pay = std::move(m_load->pending);
    }
    if (pay.gen != m_load->gen.load(std::memory_order_acquire)) return;

    m_kind = pay.kind;
    m_subtitle = std::move(pay.subtitle);
    m_metaLine1 = std::move(pay.metaLine1);
    m_metaLine2 = std::move(pay.metaLine2);
    m_pixels = std::move(pay.bgraPixels);
    m_pxW = pay.pxW;
    m_pxH = pay.pxH;
    m_origW = pay.origW;
    m_origH = pay.origH;
    m_isPdf = pay.isPdf;
    m_pdfPageCount = pay.pdfPageCount;
    m_pdfPageIndex = pay.pdfPageIndex;
    m_bitmap.Reset();

    if (m_kind == ContentKind::Text && m_textEdit) {
        SetWindowTextW(m_textEdit, pay.textContent.c_str());
        ShowWindow(m_textEdit, SW_SHOW);
        LayoutChildren();
        SetFocus(m_textEdit);
    } else if (m_textEdit) {
        ShowWindow(m_textEdit, SW_HIDE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void QuickLookWindow::EnsureD2D() {
    if (!m_d2dFactory) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    }
    if (!m_dwFactory) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf()));
    }
    if (m_dwFactory && !m_fontTitle) {
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      13.5f, L"", &m_fontTitle);
        if (m_fontTitle) {
            m_fontTitle->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.5f, L"", &m_fontSub);
        if (m_fontSub) {
            m_fontSub->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontSub->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.0f, L"", &m_fontBtn);
        if (m_fontBtn) {
            m_fontBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontBtn->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        m_dwFactory->CreateTextFormat(macui::kFontUi, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.0f, L"", &m_fontMeta);
        if (m_fontMeta) {
            m_fontMeta->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontMeta->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_fontMeta->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
}

void QuickLookWindow::DiscardD2D() {
    m_bitmap.Reset();
    m_surface.Release();
    m_fontTitle.Reset();
    m_fontSub.Reset();
    m_fontBtn.Reset();
    m_fontMeta.Reset();
    m_dwFactory.Reset();
    m_d2dFactory.Reset();
}

void QuickLookWindow::RebuildMonoFont() {
    HFONT old = m_monoFont;
    m_monoFont = CreateFontW(-macui::DipToPx(12.5f, m_dpiScale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (m_textEdit) SendMessageW(m_textEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_monoFont), TRUE);
    if (old) DeleteObject(old);
}

void QuickLookWindow::LayoutChildren() {
    if (!m_hwnd) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    float dipW = macui::PxToDip(rc.right - rc.left, m_dpiScale);
    m_closeBtnRect = D2D1::RectF(dipW - 38.0f, 9.0f, dipW - 12.0f, 35.0f);
    m_openBtnRect = D2D1::RectF(dipW - 116.0f, 9.0f, dipW - 46.0f, 35.0f);
    m_nextPageRect = D2D1::RectF(m_openBtnRect.left - 34.0f, 9.0f, m_openBtnRect.left - 10.0f, 35.0f);
    m_pageLabelRect = D2D1::RectF(m_nextPageRect.left - 64.0f, 9.0f, m_nextPageRect.left - 4.0f, 35.0f);
    m_prevPageRect = D2D1::RectF(m_pageLabelRect.left - 28.0f, 9.0f, m_pageLabelRect.left - 4.0f, 35.0f);

    if (m_textEdit) {
        int x = macui::DipToPx(kPad, m_dpiScale);
        int y = macui::DipToPx(kHeaderH + 8.0f, m_dpiScale);
        int w = std::max<int>(40, (rc.right - rc.left) - x * 2);
        int h = std::max<int>(40, (rc.bottom - rc.top) - y - macui::DipToPx(kPad, m_dpiScale));
        SetWindowPos(m_textEdit, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        // Scroll bars only when the text needs them (an edit control always keeps both).
        ShowScrollBar(m_textEdit, SB_BOTH, TRUE);
        for (int bar : {SB_VERT, SB_HORZ}) {
            SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE};
            if (GetScrollInfo(m_textEdit, bar, &si) && si.nMax - si.nMin < static_cast<int>(si.nPage)) {
                ShowScrollBar(m_textEdit, bar, FALSE);
            }
        }
    }
}

void QuickLookWindow::Paint(HDC targetDc) {
    EnsureD2D();
    if (!m_d2dFactory || !m_dwFactory) return;

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = std::max<int>(1, rc.right - rc.left);
    int pxH = std::max<int>(1, rc.bottom - rc.top);
    float dipW = macui::PxToDip(pxW, m_dpiScale);
    float dipH = macui::PxToDip(pxH, m_dpiScale);

    HDC hdc = targetDc ? targetDc : GetDC(m_hwnd);
    if (!hdc) return;

    ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2dFactory.Get(), pxW, pxH, m_dpiScale);
    if (rt) {
        ComPtr<ID2D1SolidColorBrush> br;
        rt->CreateSolidColorBrush(macui::D2DColor(0x0D1017, 0.72f), &br);
        if (br) {
            const D2D1_COLOR_F qlAccent = macui::GetThemeAccentD2D(m_theme, 0.88f);
            // Base dark Liquid Glass background
            macui::FillThemeGradientBackdrop(rt, D2D1::RectF(0, 0, dipW, dipH), D2D1::RectF(0, 0, dipW, dipH), m_theme, 0.96f, true);

            // Header bar separator
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.05f));
            rt->FillRectangle(D2D1::RectF(0, 0, dipW, kHeaderH), br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.12f));
            rt->FillRectangle(D2D1::RectF(0, kHeaderH, dipW, kHeaderH + 1.0f), br.Get());

            // Tag dot + title + subtitle
            float titleLeft = 16.0f;
            if (m_tagId != 0) {
                uint32_t rgb = GetTagColorRgb(m_tagId);
                br->SetColor(D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f,
                                          ((rgb >> 8) & 0xFF) / 255.0f,
                                          (rgb & 0xFF) / 255.0f, 1.0f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(20.0f, kHeaderH * 0.5f), 4.5f, 4.5f), br.Get());
                titleLeft = 32.0f;
            }
            float titleRight = (m_isPdf && m_pdfPageCount > 1) ? (m_prevPageRect.left - 10.0f) : (m_openBtnRect.left - 12.0f);
            br->SetColor(macui::D2DColor(0xF5F7FA, 0.98f));
            rt->DrawText(m_title.c_str(), static_cast<UINT32>(m_title.size()),
                         m_fontTitle.Get(), D2D1::RectF(titleLeft, 4.0f, std::max(titleLeft + 40.0f, titleRight), 24.0f),
                         br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            br->SetColor(macui::D2DColor(0x9AA3B5, 0.92f));
            rt->DrawText(m_subtitle.c_str(), static_cast<UINT32>(m_subtitle.size()),
                         m_fontSub.Get(), D2D1::RectF(titleLeft, 23.0f, std::max(titleLeft + 40.0f, titleRight), 40.0f),
                         br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            if (m_isPdf && m_pdfPageCount > 1) {
                auto drawNavBtn = [&](const D2D1_RECT_F& r, PCWSTR txt, bool enabled, bool hov) {
                    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
                    br->SetColor(hov && enabled ? macui::D2DColor(0xFFFFFF, 0.22f) : macui::D2DColor(0xFFFFFF, 0.10f));
                    rt->FillRoundedRectangle(rr, br.Get());
                    br->SetColor(macui::D2DColor(0xFFFFFF, enabled ? 0.96f : 0.30f));
                    rt->DrawText(txt, static_cast<UINT32>(wcslen(txt)), m_fontBtn.Get(), r, br.Get());
                };
                drawNavBtn(m_prevPageRect, L"\u2039", m_pdfPageIndex > 0, m_hoverBtn == 3);
                drawNavBtn(m_nextPageRect, L"\u203a", static_cast<int>(m_pdfPageIndex) + 1 < m_pdfPageCount, m_hoverBtn == 4);
                std::wstring pl = std::to_wstring(m_pdfPageIndex + 1) + L" / " + std::to_wstring(m_pdfPageCount);
                br->SetColor(macui::D2DColor(0xDCE2EE, 0.94f));
                rt->DrawText(pl.c_str(), static_cast<UINT32>(pl.size()), m_fontMeta.Get(), m_pageLabelRect, br.Get());
            }

            // Open button
            D2D1_ROUNDED_RECT openRr = D2D1::RoundedRect(m_openBtnRect, 6.0f, 6.0f);
            br->SetColor(m_hoverBtn == 1 ? qlAccent : macui::D2DColor(0xFFFFFF, 0.12f));
            rt->FillRoundedRectangle(openRr, br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.18f));
            rt->DrawRoundedRectangle(openRr, br.Get(), 1.0f);
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.98f));
            PCWSTR openLbl = maci18n::T(L"Open", L"Ouvrir", L"\u6253\u5f00");
            rt->DrawText(openLbl, static_cast<UINT32>(wcslen(openLbl)), m_fontBtn.Get(), m_openBtnRect, br.Get());

            // Close button
            D2D1_ROUNDED_RECT clsRr = D2D1::RoundedRect(m_closeBtnRect, 6.0f, 6.0f);
            if (m_hoverBtn == 2) {
                br->SetColor(macui::D2DColor(0xFF453A, 0.65f));
                rt->FillRoundedRectangle(clsRr, br.Get());
            }
            float cx = (m_closeBtnRect.left + m_closeBtnRect.right) * 0.5f;
            float cy = (m_closeBtnRect.top + m_closeBtnRect.bottom) * 0.5f;
            br->SetColor(macui::D2DColor(0xFFFFFF, m_hoverBtn == 2 ? 1.0f : 0.78f));
            rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), br.Get(), 1.5f);
            rt->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), br.Get(), 1.5f);

            // Content body
            const float bodyTop = kHeaderH + kPad;
            const float metaReserve = (m_kind == ContentKind::ShellThumb || m_kind == ContentKind::Empty) ? 54.0f : 0.0f;
            const float bodyBot = dipH - kPad - metaReserve;
            const float bodyW = std::max(40.0f, dipW - kPad * 2.0f);
            const float bodyH = std::max(40.0f, bodyBot - bodyTop);

            if ((m_kind == ContentKind::Image || m_kind == ContentKind::ShellThumb) &&
                !m_pixels.empty() && m_pxW > 0 && m_pxH > 0) {
                if (!m_bitmap) {
                    D2D1_BITMAP_PROPERTIES bp{};
                    bp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                    bp.dpiX = 96.0f;
                    bp.dpiY = 96.0f;
                    rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(m_pxW), static_cast<UINT32>(m_pxH)),
                                     m_pixels.data(), static_cast<UINT32>(m_pxW * 4), bp, &m_bitmap);
                }
                if (m_bitmap) {
                    float scale = std::min(bodyW / static_cast<float>(m_pxW),
                                           bodyH / static_cast<float>(m_pxH));
                    if (m_kind == ContentKind::ShellThumb) scale = std::min(scale, 1.0f);
                    float drawW = m_pxW * scale;
                    float drawH = m_pxH * scale;
                    float dx = kPad + (bodyW - drawW) * 0.5f;
                    float dy = bodyTop + (bodyH - drawH) * 0.5f;
                    D2D1_RECT_F dst = D2D1::RectF(dx, dy, dx + drawW, dy + drawH);
                    rt->DrawBitmap(m_bitmap.Get(), dst, 1.0f,
                                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            } else if (m_kind == ContentKind::Loading) {
                br->SetColor(macui::D2DColor(0x9AA3B5, 0.85f));
                PCWSTR msg = maci18n::T(L"Loading preview\u2026", L"Chargement de l'aper\u00e7u\u2026", L"\u6b63\u5728\u52a0\u8f7d\u9884\u89c8\u2026");
                rt->DrawText(msg, static_cast<UINT32>(wcslen(msg)), m_fontMeta.Get(),
                             D2D1::RectF(kPad, bodyTop, dipW - kPad, bodyBot), br.Get());
            } else if (m_kind == ContentKind::Empty) {
                br->SetColor(macui::D2DColor(0x9AA3B5, 0.85f));
                PCWSTR msg = maci18n::T(L"No preview available", L"Aucun aper\u00e7u disponible", L"\u6682\u65e0\u53ef\u7528\u9884\u89c8");
                rt->DrawText(msg, static_cast<UINT32>(wcslen(msg)), m_fontMeta.Get(),
                             D2D1::RectF(kPad, bodyTop, dipW - kPad, bodyBot), br.Get());
            }

            if (metaReserve > 0.0f) {
                float my = dipH - metaReserve;
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.08f));
                rt->FillRectangle(D2D1::RectF(kPad, my, dipW - kPad, my + 1.0f), br.Get());
                br->SetColor(macui::D2DColor(0xDCE2EE, 0.92f));
                rt->DrawText(m_metaLine1.c_str(), static_cast<UINT32>(m_metaLine1.size()),
                             m_fontMeta.Get(), D2D1::RectF(kPad, my + 6.0f, dipW - kPad, my + 26.0f),
                             br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                br->SetColor(macui::D2DColor(0x8C95A8, 0.85f));
                rt->DrawText(m_metaLine2.c_str(), static_cast<UINT32>(m_metaLine2.size()),
                             m_fontSub.Get(), D2D1::RectF(kPad, my + 27.0f, dipW - kPad, my + 46.0f),
                             br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        m_surface.EndAndBlit(hdc);
    }

    if (!targetDc) ReleaseDC(m_hwnd, hdc);
}

void QuickLookWindow::HandleKey(WPARAM vk) {
    if (vk == VK_SPACE || vk == VK_ESCAPE) {
        Hide();
    } else if (vk == VK_RETURN) {
        std::wstring path = m_currentPath;
        Hide();
        if (m_onOpenItem && !path.empty()) m_onOpenItem(path);
    } else if (vk == VK_PRIOR) {
        if (m_isPdf && m_pdfPageCount > 1) StepPdfPage(-1);
    } else if (vk == VK_NEXT) {
        if (m_isPdf && m_pdfPageCount > 1) StepPdfPage(1);
    } else if (vk == VK_LEFT) {
        if (m_isPdf && m_pdfPageCount > 1) StepPdfPage(-1);
        else if (m_onStepItem) m_onStepItem(-1);
    } else if (vk == VK_RIGHT) {
        if (m_isPdf && m_pdfPageCount > 1) StepPdfPage(1);
        else if (m_onStepItem) m_onStepItem(1);
    } else if (vk == VK_UP) {
        if (m_onStepItem) m_onStepItem(-1);
    } else if (vk == VK_DOWN) {
        if (m_onStepItem) m_onStepItem(1);
    }
}

LRESULT CALLBACK QuickLookWindow::TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                       UINT_PTR, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<QuickLookWindow*>(dwRefData);
    if (msg == WM_KEYDOWN && self) {
        if (wParam == VK_SPACE || wParam == VK_ESCAPE) {
            self->Hide();
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK QuickLookWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<QuickLookWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<QuickLookWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT QuickLookWindow::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == macui::GetGradientThemeChangedMessage()) {
        SetTheme(macui::LoadGradientTheme());
        return 0;
    }
    if (msg == hyperglass::HyperGlassHost::ReadyMessage()) {
        m_hyperGlass.UpdateBounds();
        if (IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
        case WM_ACTIVATE:
            m_active = (LOWORD(wParam) != WA_INACTIVE);
            if (m_hyperGlass.IsAttached()) SyncHyperGlass(false);
            break;
        case WM_WINDOWPOSCHANGED:
            if (m_hyperGlass.IsAttached()) m_hyperGlass.UpdateBounds();
            break;
        case WM_NCCALCSIZE:
            return 0;
        case WM_NCACTIVATE:
            // -1: no classic white frame painted over the window when the focus changes.
            return DefWindowProcW(m_hwnd, msg, wParam, static_cast<LPARAM>(-1));
        case WM_NCPAINT:
            return 0;
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT wr{};
            GetWindowRect(m_hwnd, &wr);
            int b = macui::DipToPx(6.0f, m_dpiScale);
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
            ScreenToClient(m_hwnd, &pt);
            float dx = macui::PxToDip(pt.x, m_dpiScale);
            float dy = macui::PxToDip(pt.y, m_dpiScale);
            if (dy < kHeaderH && !PtInD2D(m_openBtnRect, dx, dy) && !PtInD2D(m_closeBtnRect, dx, dy) &&
                !(m_isPdf && m_pdfPageCount > 1 && (PtInD2D(m_prevPageRect, dx, dy) || PtInD2D(m_nextPageRect, dx, dy)))) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_DPICHANGED: {
            m_dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
            RebuildMonoFont();
            const auto* prc = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(m_hwnd, nullptr, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            if (m_hyperGlass.IsAttached()) SyncHyperGlass(true);
            LayoutChildren();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_SIZE:
            LayoutChildren();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(232, 236, 244));
            SetBkColor(hdc, RGB(18, 21, 28));
            return reinterpret_cast<LRESULT>(m_textBgBrush);
        }
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int hov = PtInD2D(m_openBtnRect, dx, dy) ? 1
                : (PtInD2D(m_closeBtnRect, dx, dy) ? 2
                : ((m_isPdf && m_pdfPageCount > 1 && PtInD2D(m_prevPageRect, dx, dy)) ? 3
                : ((m_isPdf && m_pdfPageCount > 1 && PtInD2D(m_nextPageRect, dx, dy)) ? 4 : 0)));
            if (hov != m_hoverBtn) {
                m_hoverBtn = hov;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverBtn != 0) {
                m_hoverBtn = 0;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (PtInD2D(m_closeBtnRect, dx, dy)) {
                Hide();
            } else if (m_isPdf && m_pdfPageCount > 1 && PtInD2D(m_prevPageRect, dx, dy)) {
                StepPdfPage(-1);
            } else if (m_isPdf && m_pdfPageCount > 1 && PtInD2D(m_nextPageRect, dx, dy)) {
                StepPdfPage(1);
            } else if (PtInD2D(m_openBtnRect, dx, dy)) {
                std::wstring path = m_currentPath;
                Hide();
                if (m_onOpenItem && !path.empty()) m_onOpenItem(path);
            }
            return 0;
        }
        case WM_KEYDOWN:
            HandleKey(wParam);
            return 0;
        case WM_CLOSE:
            Hide();
            return 0;
        case WM_APP_QL_READY:
            ApplyLoadedPayload();
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
