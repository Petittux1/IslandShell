#include "finder_print.h"
#include "finder_pdf.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <winspool.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace finder {
namespace {

using Microsoft::WRL::ComPtr;

enum CtrlId : int {
    kIdPrinterCombo = 3101,
    kIdPrefsBtn,
    kIdPagesCombo,
    kIdPagesEdit,
    kIdPagesHint,
    kIdCopiesEdit,
    kIdCopiesSpin,
    kIdCollateChk,
    kIdPaperCombo,
    kIdOrientCombo,
    kIdScaleCombo,
    kIdMarginCombo,
    kIdColorCombo,
    kIdDuplexCombo,
    kIdPrevPageBtn,
    kIdNextPageBtn,
    kIdPageLabel,
    kIdPrintBtn,
    kIdCancelBtn,
};

enum class OrientMode : int { Auto = 0, Portrait = 1, Landscape = 2 };
enum class ScaleMode : int { Fit = 0, Fill = 1, Actual = 2 };
enum class MarginMode : int { Normal = 0, Narrow = 1, None = 2 };
enum class PagesMode : int { All = 0, Current = 1, Custom = 2 };

struct PaperEntry {
    WORD id = 0;
    std::wstring name;
    POINT sizeTenthsMm{2100, 2970};  // default A4
};

struct PrinterEntry {
    std::wstring name;
    std::wstring port;
    bool isDefault = false;
};

struct DecodedImage {
    std::vector<uint8_t> bgra;
    int width = 0;
    int height = 0;
    double dpiX = 96.0;
    double dpiY = 96.0;
};

struct CachedPdfPage {
    int pageIdx = -1;
    DecodedImage img;
};

struct JobSpec {
    std::vector<std::wstring> paths;
    std::vector<PrintFileKind> kinds;
    bool isMultiImageJob = false;
    bool isShellVerbJob = false;
    bool isTextJob = false;
    bool isPdfJob = false;
    std::wstring printerName;
    std::wstring printerPort;
    std::vector<BYTE> devModeBuf;
    std::vector<int> pages1Based;  // 1-based pages/items to print
    int totalPages = 1;
    int copies = 1;
    bool collate = true;
    WORD paperId = DMPAPER_A4;
    POINT paperTenthsMm{2100, 2970};
    OrientMode orient = OrientMode::Auto;
    ScaleMode scale = ScaleMode::Fit;
    MarginMode margin = MarginMode::Normal;
    bool grayscale = false;
    int duplexMode = 0;  // 0=simplex, 1=long edge, 2=short edge
    std::wstring docTitle;
    maci18n::UiLang lang = maci18n::UiLang::En;
};

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring GetFileExtLower(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    return ToLowerW(path.substr(dot));
}

std::wstring GetBaseName(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

std::wstring TrimW(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    return s;
}

bool IsImagePrintExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
           ext == L".gif" || ext == L".tif" || ext == L".tiff" || ext == L".webp" ||
           ext == L".jfif" || ext == L".ico" || ext == L".heic" || ext == L".heif";
}

bool IsTextPrintExt(const std::wstring& ext) {
    return ext == L".txt" || ext == L".md" || ext == L".markdown" || ext == L".log" ||
           ext == L".csv" || ext == L".tsv" || ext == L".json" || ext == L".xml" ||
           ext == L".yaml" || ext == L".yml" || ext == L".toml" || ext == L".ini" ||
           ext == L".cfg" || ext == L".conf" || ext == L".c" || ext == L".cc" ||
           ext == L".cpp" || ext == L".cxx" || ext == L".h" || ext == L".hh" ||
           ext == L".hpp" || ext == L".cs" || ext == L".java" || ext == L".kt" ||
           ext == L".py" || ext == L".js" || ext == L".ts" || ext == L".tsx" ||
           ext == L".jsx" || ext == L".rs" || ext == L".go" || ext == L".rb" ||
           ext == L".php" || ext == L".sql" || ext == L".sh" || ext == L".ps1" ||
           ext == L".css" || ext == L".scss" || ext == L".cmake" || ext == L".tex" ||
           ext == L".bat" || ext == L".cmd";
}

bool IsBlockedShellPrintExt(const std::wstring& ext) {
    return ext.empty() || ext == L".exe" || ext == L".com" || ext == L".msi" ||
           ext == L".lnk" || ext == L".url" || ext == L".dll" || ext == L".sys" ||
           ext == L".scr" || ext == L".vbs" || ext == L".js" || ext == L".ps1" ||
           ext == L".bat" || ext == L".cmd" || ext == L".reg" || ext == L".msc" ||
           ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" ||
           ext == L".gz" || ext == L".bz2" || ext == L".xz" || ext == L".zst" ||
           ext == L".iso" || ext == L".img" || ext == L".vhd" || ext == L".vhdx" ||
           ext == L".mp4" || ext == L".mkv" || ext == L".avi" || ext == L".mov" ||
           ext == L".wmv" || ext == L".flv" || ext == L".webm" || ext == L".m4v" ||
           ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".aac" ||
           ext == L".ogg" || ext == L".m4a" || ext == L".wma" || ext == L".opus" ||
           ext == L".bin" || ext == L".dat" || ext == L".cab";
}

bool QueryVerbCommandExists(const std::wstring& ext, PCWSTR verb) {
    WCHAR buf[16]{};
    DWORD len = ARRAYSIZE(buf);
    HRESULT hr = AssocQueryStringW(
        ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOFIXUPS,
        ASSOCSTR_COMMAND, ext.c_str(), verb, buf, &len);
    return (hr == S_OK || hr == S_FALSE || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) && len > 1;
}

bool HasCachedShellPrintVerb(const std::wstring& ext) {
    if (IsBlockedShellPrintExt(ext)) return false;
    static std::mutex s_mu;
    static std::unordered_map<std::wstring, bool> s_cache;
    {
        std::lock_guard<std::mutex> lk(s_mu);
        auto it = s_cache.find(ext);
        if (it != s_cache.end()) return it->second;
    }
    bool ok = QueryVerbCommandExists(ext, L"printto") || QueryVerbCommandExists(ext, L"print");
    {
        std::lock_guard<std::mutex> lk(s_mu);
        if (s_cache.size() < 512) s_cache.emplace(ext, ok);
    }
    return ok;
}

double MarginMmForMode(MarginMode m) {
    switch (m) {
        case MarginMode::Narrow: return 5.0;
        case MarginMode::None:   return 0.0;
        case MarginMode::Normal:
        default:                 return 12.0;
    }
}

void ConvertBgraToGrayscale(std::vector<uint8_t>& bgra) {
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        uint32_t lum = (bgra[i + 2] * 299u + bgra[i + 1] * 587u + bgra[i + 0] * 114u) / 1000u;
        uint8_t g = static_cast<uint8_t>(std::min<uint32_t>(255u, lum));
        bgra[i + 0] = g;
        bgra[i + 1] = g;
        bgra[i + 2] = g;
    }
}

// Converts premultiplied PBGRA (from Windows.Data.Pdf) onto white background (BGR opaque)
// for clean printing and paper preview.
void CompositePbgraOnWhite(std::vector<uint8_t>& bgra) {
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        uint32_t a = bgra[i + 3];
        if (a == 255) continue;
        uint32_t inv = 255u - a;
        bgra[i + 0] = static_cast<uint8_t>(std::min<uint32_t>(255u, bgra[i + 0] + inv));
        bgra[i + 1] = static_cast<uint8_t>(std::min<uint32_t>(255u, bgra[i + 1] + inv));
        bgra[i + 2] = static_cast<uint8_t>(std::min<uint32_t>(255u, bgra[i + 2] + inv));
        bgra[i + 3] = 255;
    }
}

bool LoadImageWithWic(const std::wstring& path, int maxEdgePx, DecodedImage& out) {
    out = {};
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    double dpiX = 96.0, dpiY = 96.0;
    if (FAILED(frame->GetResolution(&dpiX, &dpiY)) || dpiX < 10.0 || dpiY < 10.0) {
        dpiX = dpiY = 96.0;
    }

    ComPtr<IWICBitmapSource> src = frame;
    UINT dstW = w, dstH = h;
    if (maxEdgePx > 0 && static_cast<int>(std::max(w, h)) > maxEdgePx) {
        double scale = static_cast<double>(maxEdgePx) / static_cast<double>(std::max(w, h));
        dstW = std::max<UINT>(1u, static_cast<UINT>(w * scale + 0.5));
        dstH = std::max<UINT>(1u, static_cast<UINT>(h * scale + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(src.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            src = scaler;
        } else {
            dstW = w;
            dstH = h;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = dstW * 4u;
    out.bgra.resize(static_cast<size_t>(stride) * dstH);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out.bgra.size()), out.bgra.data()))) {
        out = {};
        return false;
    }
    CompositePbgraOnWhite(out.bgra);
    out.width = static_cast<int>(dstW);
    out.height = static_cast<int>(dstH);
    out.dpiX = dpiX;
    out.dpiY = dpiY;
    return true;
}

bool LoadTextFileDecoded(const std::wstring& path, std::wstring& outText) {
    outText.clear();
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz)) {
        CloseHandle(hFile);
        return false;
    }
    const uint64_t kMaxBytes = 4ull * 1024ull * 1024ull;
    const DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(static_cast<uint64_t>(std::max<LONGLONG>(0, sz.QuadPart)), kMaxBytes));
    std::vector<uint8_t> raw(toRead);
    DWORD readBytes = 0;
    if (toRead > 0) ReadFile(hFile, raw.data(), toRead, &readBytes, nullptr);
    CloseHandle(hFile);
    raw.resize(readBytes);

    if (raw.empty()) return true;

    // Detect BOM
    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t chars = (raw.size() - 2) / 2;
        outText.resize(chars);
        if (chars > 0) std::memcpy(outText.data(), raw.data() + 2, chars * 2);
    } else if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        size_t chars = (raw.size() - 2) / 2;
        outText.resize(chars);
        for (size_t i = 0; i < chars; i++) {
            outText[i] = static_cast<wchar_t>((raw[2 + i * 2] << 8) | raw[2 + i * 2 + 1]);
        }
    } else {
        size_t offset = (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) ? 3 : 0;
        const char* ptr = reinterpret_cast<const char*>(raw.data() + offset);
        int len = static_cast<int>(raw.size() - offset);
        int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ptr, len, nullptr, 0);
        UINT cp = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (wlen <= 0) {
            cp = CP_ACP;
            flags = 0;
            wlen = MultiByteToWideChar(cp, flags, ptr, len, nullptr, 0);
        }
        if (wlen > 0) {
            outText.resize(static_cast<size_t>(wlen));
            MultiByteToWideChar(cp, flags, ptr, len, outText.data(), wlen);
        }
    }

    // Expand tabs & normalize CRLF -> LF
    std::wstring clean;
    clean.reserve(outText.size());
    int col = 0;
    for (size_t i = 0; i < outText.size(); i++) {
        wchar_t c = outText[i];
        if (c == L'\r') {
            if (i + 1 < outText.size() && outText[i + 1] == L'\n') i++;
            clean.push_back(L'\n');
            col = 0;
        } else if (c == L'\n') {
            clean.push_back(L'\n');
            col = 0;
        } else if (c == L'\t') {
            int spaces = 4 - (col % 4);
            clean.append(static_cast<size_t>(spaces), L' ');
            col += spaces;
        } else if (c == L'\0') {
            clean.push_back(L' ');
            col++;
        } else {
            clean.push_back(c);
            col++;
        }
    }
    outText.swap(clean);
    return true;
}

std::vector<std::vector<std::wstring>> PaginateTextForDc(
    HDC hdc, HFONT hFont, const std::wstring& text, int maxWidthPx, int maxBodyHeightPx, int lineHeightPx) {
    std::vector<std::vector<std::wstring>> pages;
    if (maxWidthPx <= 8 || maxBodyHeightPx <= 8 || lineHeightPx <= 1) {
        pages.push_back({L""});
        return pages;
    }

    const int linesPerPage = std::max(1, maxBodyHeightPx / lineHeightPx);
    HGDIOBJ oldFont = SelectObject(hdc, hFont);

    std::vector<std::wstring> wrappedLines;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        std::wstring para = (nl == std::wstring::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        if (para.empty()) {
            wrappedLines.push_back(L"");
        } else {
            size_t start = 0;
            while (start < para.size()) {
                int fit = 0;
                SIZE sz{};
                int rem = static_cast<int>(para.size() - start);
                GetTextExtentExPointW(hdc, para.c_str() + start, rem, maxWidthPx, &fit, nullptr, &sz);
                if (fit <= 0) fit = 1;
                if (start + static_cast<size_t>(fit) < para.size()) {
                    // Prefer breaking at a space if one exists in the second half.
                    int back = fit;
                    while (back > fit / 2 && !std::iswspace(para[start + static_cast<size_t>(back - 1)])) {
                        back--;
                    }
                    if (back > fit / 2) fit = back;
                }
                std::wstring line = para.substr(start, static_cast<size_t>(fit));
                while (!line.empty() && start + static_cast<size_t>(fit) < para.size() && line.back() == L' ') {
                    line.pop_back();
                }
                wrappedLines.push_back(std::move(line));
                start += static_cast<size_t>(fit);
            }
        }
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }

    SelectObject(hdc, oldFont);

    if (wrappedLines.empty()) {
        pages.push_back({L""});
        return pages;
    }
    for (size_t i = 0; i < wrappedLines.size(); i += static_cast<size_t>(linesPerPage)) {
        size_t end = std::min(wrappedLines.size(), i + static_cast<size_t>(linesPerPage));
        pages.emplace_back(wrappedLines.begin() + static_cast<ptrdiff_t>(i),
                           wrappedLines.begin() + static_cast<ptrdiff_t>(end));
    }
    return pages;
}

std::vector<PrinterEntry> EnumerateInstalledPrinters() {
    std::vector<PrinterEntry> list;
    WCHAR defName[512]{};
    DWORD defLen = ARRAYSIZE(defName);
    GetDefaultPrinterW(defName, &defLen);

    DWORD needed = 0, count = 0;
    EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 2, nullptr, 0, &needed, &count);
    if (needed == 0) return list;

    std::vector<BYTE> buf(needed);
    if (!EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, nullptr, 2,
                       buf.data(), needed, &needed, &count)) {
        return list;
    }
    const auto* infos = reinterpret_cast<const PRINTER_INFO_2W*>(buf.data());
    for (DWORD i = 0; i < count; i++) {
        if (!infos[i].pPrinterName) continue;
        PrinterEntry e;
        e.name = infos[i].pPrinterName;
        e.port = infos[i].pPortName ? infos[i].pPortName : L"";
        e.isDefault = defName[0] && (_wcsicmp(e.name.c_str(), defName) == 0);
        list.push_back(std::move(e));
    }
    // Sort default printer first, then alphabetical.
    std::sort(list.begin(), list.end(), [](const PrinterEntry& a, const PrinterEntry& b) {
        if (a.isDefault != b.isDefault) return a.isDefault;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return list;
}

std::vector<BYTE> LoadDefaultDevMode(HWND hwnd, const std::wstring& printerName) {
    HANDLE hPrinter = nullptr;
    if (!OpenPrinterW(const_cast<LPWSTR>(printerName.c_str()), &hPrinter, nullptr) || !hPrinter) {
        return {};
    }
    LONG sz = DocumentPropertiesW(hwnd, hPrinter, const_cast<LPWSTR>(printerName.c_str()),
                                  nullptr, nullptr, 0);
    std::vector<BYTE> buf;
    if (sz >= static_cast<LONG>(sizeof(DEVMODEW))) {
        buf.resize(static_cast<size_t>(sz), 0);
        if (DocumentPropertiesW(hwnd, hPrinter, const_cast<LPWSTR>(printerName.c_str()),
                                reinterpret_cast<PDEVMODEW>(buf.data()), nullptr,
                                DM_OUT_BUFFER) != IDOK) {
            buf.clear();
        }
    }
    ClosePrinter(hPrinter);
    return buf;
}

std::vector<PaperEntry> QueryPrinterPapers(const std::wstring& printerName, const std::wstring& portName) {
    std::vector<PaperEntry> out;
    PCWSTR pName = printerName.c_str();
    PCWSTR pPort = portName.c_str();
    int nIds = DeviceCapabilitiesW(pName, pPort, DC_PAPERS, nullptr, nullptr);
    int nNames = DeviceCapabilitiesW(pName, pPort, DC_PAPERNAMES, nullptr, nullptr);
    int nSizes = DeviceCapabilitiesW(pName, pPort, DC_PAPERSIZE, nullptr, nullptr);
    if (nIds > 0 && nIds == nNames) {
        std::vector<WORD> ids(static_cast<size_t>(nIds));
        std::vector<WCHAR> names(static_cast<size_t>(nNames) * 64);
        std::vector<POINT> sizes(nSizes > 0 ? static_cast<size_t>(nSizes) : 0);
        DeviceCapabilitiesW(pName, pPort, DC_PAPERS, reinterpret_cast<LPWSTR>(ids.data()), nullptr);
        DeviceCapabilitiesW(pName, pPort, DC_PAPERNAMES, names.data(), nullptr);
        if (nSizes == nIds) {
            DeviceCapabilitiesW(pName, pPort, DC_PAPERSIZE, reinterpret_cast<LPWSTR>(sizes.data()), nullptr);
        }
        for (int i = 0; i < nIds && i < 64; i++) {
            PaperEntry pe;
            pe.id = ids[static_cast<size_t>(i)];
            WCHAR raw[65]{};
            std::wcsncpy(raw, names.data() + static_cast<size_t>(i) * 64, 64);
            pe.name = TrimW(raw);
            if (nSizes == nIds && sizes[static_cast<size_t>(i)].x > 0 && sizes[static_cast<size_t>(i)].y > 0) {
                pe.sizeTenthsMm = sizes[static_cast<size_t>(i)];
            } else if (pe.id == DMPAPER_LETTER) {
                pe.sizeTenthsMm = {2159, 2794};
            }
            if (!pe.name.empty()) out.push_back(std::move(pe));
        }
    }
    if (out.empty()) {
        out.push_back({DMPAPER_A4, L"A4 (210 \u00d7 297 mm)", {2100, 2970}});
        out.push_back({DMPAPER_LETTER, L"Letter (8.5 \u00d7 11 in)", {2159, 2794}});
    }
    return out;
}

bool QueryPrinterSupportsDuplex(const std::wstring& printerName, const std::wstring& portName) {
    DWORD r = DeviceCapabilitiesW(printerName.c_str(), portName.c_str(), DC_DUPLEX, nullptr, nullptr);
    return r != static_cast<DWORD>(-1) && r > 0;
}

void ApplySettingsToDevMode(std::vector<BYTE>& buf, const JobSpec& job, bool effectiveLandscape) {
    if (buf.size() < sizeof(DEVMODEW)) return;
    auto* dm = reinterpret_cast<DEVMODEW*>(buf.data());
    if (job.paperId > 0) {
        dm->dmPaperSize = static_cast<short>(job.paperId);
        dm->dmFields |= DM_PAPERSIZE;
    }
    dm->dmOrientation = effectiveLandscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
    dm->dmFields |= DM_ORIENTATION;
    dm->dmColor = job.grayscale ? DMCOLOR_MONOCHROME : DMCOLOR_COLOR;
    dm->dmFields |= DM_COLOR;
    if (job.duplexMode == 1) {
        dm->dmDuplex = DMDUP_VERTICAL;
        dm->dmFields |= DM_DUPLEX;
    } else if (job.duplexMode == 2) {
        dm->dmDuplex = DMDUP_HORIZONTAL;
        dm->dmFields |= DM_DUPLEX;
    } else {
        dm->dmDuplex = DMDUP_SIMPLEX;
        dm->dmFields |= DM_DUPLEX;
    }
}

void BlitImageIntoRect(HDC hdc, const DecodedImage& img, const RECT& dest, ScaleMode scale) {
    const int dstW = dest.right - dest.left;
    const int dstH = dest.bottom - dest.top;
    if (dstW <= 0 || dstH <= 0 || img.width <= 0 || img.height <= 0 || img.bgra.empty()) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = img.width;
    bmi.bmiHeader.biHeight = -img.height;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, nullptr);

    if (scale == ScaleMode::Fill) {
        double srcAspect = static_cast<double>(img.width) / static_cast<double>(img.height);
        double dstAspect = static_cast<double>(dstW) / static_cast<double>(dstH);
        int srcX = 0, srcY = 0, srcW = img.width, srcH = img.height;
        if (srcAspect > dstAspect) {
            srcW = std::max(1, static_cast<int>(img.height * dstAspect + 0.5));
            srcX = (img.width - srcW) / 2;
        } else {
            srcH = std::max(1, static_cast<int>(img.width / dstAspect + 0.5));
            srcY = (img.height - srcH) / 2;
        }
        StretchDIBits(hdc, dest.left, dest.top, dstW, dstH,
                      srcX, srcY, srcW, srcH,
                      img.bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    } else if (scale == ScaleMode::Actual) {
        int dpiX = std::max(1, GetDeviceCaps(hdc, LOGPIXELSX));
        int dpiY = std::max(1, GetDeviceCaps(hdc, LOGPIXELSY));
        double physicalInW = static_cast<double>(img.width) / std::max(10.0, img.dpiX);
        double physicalInH = static_cast<double>(img.height) / std::max(10.0, img.dpiY);
        int drawW = static_cast<int>(physicalInW * dpiX + 0.5);
        int drawH = static_cast<int>(physicalInH * dpiY + 0.5);
        if (drawW > dstW || drawH > dstH) {
            double s = std::min(static_cast<double>(dstW) / std::max(1, drawW),
                                static_cast<double>(dstH) / std::max(1, drawH));
            drawW = std::max(1, static_cast<int>(drawW * s + 0.5));
            drawH = std::max(1, static_cast<int>(drawH * s + 0.5));
        }
        int x = dest.left + (dstW - drawW) / 2;
        int y = dest.top + (dstH - drawH) / 2;
        StretchDIBits(hdc, x, y, drawW, drawH,
                      0, 0, img.width, img.height,
                      img.bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    } else {
        double s = std::min(static_cast<double>(dstW) / static_cast<double>(img.width),
                            static_cast<double>(dstH) / static_cast<double>(img.height));
        int drawW = std::max(1, static_cast<int>(img.width * s + 0.5));
        int drawH = std::max(1, static_cast<int>(img.height * s + 0.5));
        int x = dest.left + (dstW - drawW) / 2;
        int y = dest.top + (dstH - drawH) / 2;
        StretchDIBits(hdc, x, y, drawW, drawH,
                      0, 0, img.width, img.height,
                      img.bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
}

RECT ComputePrintableRectPx(HDC hdc, double marginMm) {
    int dpiX = std::max(72, GetDeviceCaps(hdc, LOGPIXELSX));
    int dpiY = std::max(72, GetDeviceCaps(hdc, LOGPIXELSY));
    int horzRes = GetDeviceCaps(hdc, HORZRES);
    int vertRes = GetDeviceCaps(hdc, VERTRES);
    int physW = GetDeviceCaps(hdc, PHYSICALWIDTH);
    int physH = GetDeviceCaps(hdc, PHYSICALHEIGHT);
    int offX = GetDeviceCaps(hdc, PHYSICALOFFSETX);
    int offY = GetDeviceCaps(hdc, PHYSICALOFFSETY);
    if (physW <= 0) physW = horzRes;
    if (physH <= 0) physH = vertRes;

    int targetMarginX = static_cast<int>(std::round(marginMm / 25.4 * dpiX));
    int targetMarginY = static_cast<int>(std::round(marginMm / 25.4 * dpiY));
    int left = std::max(0, targetMarginX - offX);
    int top = std::max(0, targetMarginY - offY);
    int rightMargin = std::max(0, targetMarginX - (physW - offX - horzRes));
    int bottomMargin = std::max(0, targetMarginY - (physH - offY - vertRes));
    RECT rc{left, top, std::max(left + 16, horzRes - rightMargin), std::max(top + 16, vertRes - bottomMargin)};
    return rc;
}

void DrawTextPageOnDc(HDC hdc,
                      HFONT bodyFont,
                      HFONT metaFont,
                      const RECT& rc,
                      const std::wstring& title,
                      const std::vector<std::wstring>& lines,
                      int page1Based,
                      int totalPages,
                      int lineH,
                      int hdrH,
                      int ftrH) {
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(110, 114, 124));
    HGDIOBJ oldF = SelectObject(hdc, metaFont);
    RECT hdrRc{rc.left, rc.top, rc.right, rc.top + hdrH};
    DrawTextW(hdc, title.c_str(), -1, &hdrRc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    WCHAR pgBuf[64]{};
    swprintf_s(pgBuf, L"%d / %d", page1Based, totalPages);
    RECT ftrRc{rc.left, rc.bottom - ftrH, rc.right, rc.bottom};
    DrawTextW(hdc, pgBuf, -1, &ftrRc, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(hdc, bodyFont);
    SetTextColor(hdc, RGB(18, 20, 26));
    int y = rc.top + hdrH;
    for (const auto& line : lines) {
        if (y + lineH > rc.bottom - ftrH) break;
        if (!line.empty()) {
            TextOutW(hdc, rc.left, y, line.c_str(), static_cast<int>(line.size()));
        }
        y += lineH;
    }
    SelectObject(hdc, oldF);
}

void PostPrintStatus(HWND owner, UINT notifyMsg, WPARAM result, const std::wstring& msg) {
    if (notifyMsg != 0 && owner && IsWindow(owner)) {
        auto* heap = new std::wstring(msg);
        if (!PostMessageW(owner, notifyMsg, result, reinterpret_cast<LPARAM>(heap))) {
            delete heap;
        }
    }
}

void ExecutePrintJobWorker(HWND owner, UINT notifyMsg, JobSpec job) {
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto lang = job.lang;

    if (job.isShellVerbJob) {
        bool anyFail = false;
        for (const auto& p : job.paths) {
            std::wstring ext = GetFileExtLower(p);
            bool hasPrintTo = QueryVerbCommandExists(ext, L"printto") && !job.printerName.empty();
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.hwnd = owner;
            sei.lpFile = p.c_str();
            sei.nShow = SW_HIDE;
            std::wstring params;
            if (hasPrintTo) {
                sei.lpVerb = L"printto";
                params = L"\"" + job.printerName + L"\"";
                sei.lpParameters = params.c_str();
            } else {
                sei.lpVerb = L"print";
            }
            if (!ShellExecuteExW(&sei)) {
                if (hasPrintTo) {
                    // Fallback to generic "print" verb
                    sei.lpVerb = L"print";
                    sei.lpParameters = nullptr;
                    if (!ShellExecuteExW(&sei)) anyFail = true;
                } else {
                    anyFail = true;
                }
            }
        }
        if (anyFail) {
            PostPrintStatus(owner, notifyMsg, 0,
                            maci18n::Pick(lang, L"Could not start print job.",
                                          L"Impossible de lancer l'impression.",
                                          L"\u65e0\u6cd5\u542f\u52a8\u6253\u5370\u4efb\u52a1\u3002"));
        } else {
            PostPrintStatus(owner, notifyMsg, 1,
                            std::wstring(maci18n::Pick(lang, L"Sent to printer: ",
                                                       L"Envoy\u00e9 \u00e0 l'imprimante : ",
                                                       L"\u5df2\u53d1\u9001\u5230\u6253\u5370\u673a\uff1a")) +
                            job.docTitle);
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    if (job.printerName.empty() || job.pages1Based.empty()) {
        PostPrintStatus(owner, notifyMsg, 0,
                        maci18n::Pick(lang, L"No printer or pages selected.",
                                      L"Aucune imprimante ou page s\u00e9lectionn\u00e9e.",
                                      L"\u672a\u9009\u62e9\u6253\u5370\u673a\u6216\u9875\u9762\u3002"));
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    DWORD hwCopies = DeviceCapabilitiesW(job.printerName.c_str(), job.printerPort.c_str(),
                                         DC_COPIES, nullptr, nullptr);
    const bool useHwCopies = (hwCopies != static_cast<DWORD>(-1) && hwCopies >= static_cast<DWORD>(job.copies));

    bool initLandscape = (job.orient == OrientMode::Landscape);
    ApplySettingsToDevMode(job.devModeBuf, job, initLandscape);
    if (job.devModeBuf.size() >= sizeof(DEVMODEW)) {
        auto* dm = reinterpret_cast<DEVMODEW*>(job.devModeBuf.data());
        dm->dmCopies = useHwCopies ? static_cast<short>(job.copies) : 1;
        dm->dmCollate = job.collate ? DMCOLLATE_TRUE : DMCOLLATE_FALSE;
        dm->dmFields |= DM_COPIES | DM_COLLATE;
    }

    const DEVMODEW* dmPtr = job.devModeBuf.size() >= sizeof(DEVMODEW)
        ? reinterpret_cast<const DEVMODEW*>(job.devModeBuf.data())
        : nullptr;

    HDC hdc = CreateDCW(L"WINSPOOL", job.printerName.c_str(), nullptr, dmPtr);
    if (!hdc) {
        PostPrintStatus(owner, notifyMsg, 0,
                        maci18n::Pick(lang, L"Could not open printer device context.",
                                      L"Impossible d'ouvrir l'imprimante.",
                                      L"\u65e0\u6cd5\u6253\u5f00\u6253\u5370\u673a\u3002"));
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    DOCINFOW di{};
    di.cbSize = sizeof(di);
    di.lpszDocName = job.docTitle.c_str();
    int jobId = StartDocW(hdc, &di);
    if (jobId <= 0) {
        DWORD err = GetLastError();
        DeleteDC(hdc);
        if (err == ERROR_CANCELLED) {
            PostPrintStatus(owner, notifyMsg, 2, L"");
        } else {
            PostPrintStatus(owner, notifyMsg, 0,
                            maci18n::Pick(lang, L"Print job could not start.",
                                          L"L'impression n'a pas pu d\u00e9marrer.",
                                          L"\u6253\u5370\u4efb\u52a1\u65e0\u6cd5\u5f00\u59cb\u3002"));
        }
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return;
    }

    const int swCopyCount = useHwCopies ? 1 : std::max(1, job.copies);
    const double marginMm = MarginMmForMode(job.margin);
    bool printOk = true;
    bool curLandscape = initLandscape;

    auto ensureOrient = [&](bool wantLandscape) {
        if (job.orient != OrientMode::Auto) return;
        if (wantLandscape == curLandscape) return;
        if (job.devModeBuf.size() >= sizeof(DEVMODEW)) {
            ApplySettingsToDevMode(job.devModeBuf, job, wantLandscape);
            ResetDCW(hdc, reinterpret_cast<const DEVMODEW*>(job.devModeBuf.data()));
            curLandscape = wantLandscape;
        }
    };

    if (job.isMultiImageJob || (job.kinds.size() == 1 && job.kinds[0] == PrintFileKind::Image)) {
        std::vector<int> seq;
        if (job.collate) {
            for (int c = 0; c < swCopyCount; c++) {
                for (int p : job.pages1Based) seq.push_back(p);
            }
        } else {
            for (int p : job.pages1Based) {
                for (int c = 0; c < swCopyCount; c++) seq.push_back(p);
            }
        }
        int lastLoaded = -1;
        DecodedImage img;
        for (int p1 : seq) {
            size_t idx = static_cast<size_t>(p1 - 1);
            if (idx >= job.paths.size()) continue;
            if (p1 != lastLoaded) {
                if (!LoadImageWithWic(job.paths[idx], 0, img)) {
                    printOk = false;
                    break;
                }
                if (job.grayscale) ConvertBgraToGrayscale(img.bgra);
                lastLoaded = p1;
            }
            if (job.orient == OrientMode::Auto) ensureOrient(img.width > img.height);
            if (StartPage(hdc) <= 0) { printOk = false; break; }
            RECT dest = ComputePrintableRectPx(hdc, marginMm);
            BlitImageIntoRect(hdc, img, dest, job.scale);
            if (EndPage(hdc) <= 0) { printOk = false; break; }
        }
    } else if (job.isPdfJob && !job.paths.empty()) {
        int dpiMax = std::max(GetDeviceCaps(hdc, HORZRES), GetDeviceCaps(hdc, VERTRES));
        int renderEdge = std::clamp(dpiMax, 1200, 3600);
        std::vector<uint32_t> indices;
        indices.reserve(job.pages1Based.size());
        for (int p1 : job.pages1Based) {
            if (p1 >= 1) indices.push_back(static_cast<uint32_t>(p1 - 1));
        }

        auto renderOneCopy = [&]() -> bool {
            return RenderPdfPagesBatch(
                job.paths[0], indices, renderEdge,
                [&](uint32_t, int, const std::vector<uint8_t>& bgraIn, int w, int h) -> bool {
                    DecodedImage img;
                    img.bgra = bgraIn;
                    img.width = w;
                    img.height = h;
                    img.dpiX = img.dpiY = 150.0;
                    CompositePbgraOnWhite(img.bgra);
                    if (job.grayscale) ConvertBgraToGrayscale(img.bgra);
                    if (job.orient == OrientMode::Auto) ensureOrient(w > h);
                    if (StartPage(hdc) <= 0) return false;
                    RECT dest = ComputePrintableRectPx(hdc, marginMm);
                    BlitImageIntoRect(hdc, img, dest, job.scale);
                    return EndPage(hdc) > 0;
                });
        };

        for (int c = 0; c < swCopyCount && printOk; c++) {
            printOk = renderOneCopy();
        }
    } else if (job.isTextJob && !job.paths.empty()) {
        std::wstring text;
        if (!LoadTextFileDecoded(job.paths[0], text)) {
            printOk = false;
        } else {
            if (job.orient == OrientMode::Auto) ensureOrient(false);
            RECT dest = ComputePrintableRectPx(hdc, marginMm);
            int dpiY = std::max(72, GetDeviceCaps(hdc, LOGPIXELSY));
            int bodyPt = MulDiv(10, dpiY, 72);
            int metaPt = MulDiv(8, dpiY, 72);
            HFONT bodyFont = CreateFontW(-bodyPt, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
            HFONT metaFont = CreateFontW(-metaPt, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
            int lineH = std::max(1, static_cast<int>(bodyPt * 1.32));
            int hdrH = std::max(lineH, static_cast<int>(metaPt * 2.1));
            int ftrH = std::max(lineH, static_cast<int>(metaPt * 1.9));
            auto pages = PaginateTextForDc(hdc, bodyFont, text,
                                           dest.right - dest.left,
                                           (dest.bottom - dest.top) - hdrH - ftrH,
                                           lineH);
            const int total = static_cast<int>(pages.size());
            std::vector<int> seq;
            if (job.collate) {
                for (int c = 0; c < swCopyCount; c++) {
                    for (int p : job.pages1Based) if (p >= 1 && p <= total) seq.push_back(p);
                }
            } else {
                for (int p : job.pages1Based) {
                    if (p < 1 || p > total) continue;
                    for (int c = 0; c < swCopyCount; c++) seq.push_back(p);
                }
            }
            for (int p1 : seq) {
                if (StartPage(hdc) <= 0) { printOk = false; break; }
                DrawTextPageOnDc(hdc, bodyFont, metaFont, dest, job.docTitle,
                                 pages[static_cast<size_t>(p1 - 1)], p1, total, lineH, hdrH, ftrH);
                if (EndPage(hdc) <= 0) { printOk = false; break; }
            }
            DeleteObject(bodyFont);
            DeleteObject(metaFont);
        }
    }

    if (printOk) EndDoc(hdc);
    else AbortDoc(hdc);
    DeleteDC(hdc);

    if (printOk) {
        PostPrintStatus(owner, notifyMsg, 1,
                        std::wstring(maci18n::Pick(lang, L"Sent to printer: ",
                                                   L"Envoy\u00e9 \u00e0 l'imprimante : ",
                                                   L"\u5df2\u53d1\u9001\u5230\u6253\u5370\u673a\uff1a")) +
                        job.docTitle);
    } else {
        PostPrintStatus(owner, notifyMsg, 0,
                        maci18n::Pick(lang, L"Printing failed.",
                                      L"\u00c9chec de l'impression.",
                                      L"\u6253\u5370\u5931\u8d25\u3002"));
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
}

struct PrintDlgState {
    HWND hDlg = nullptr;
    HWND owner = nullptr;
    UINT notifyMsg = 0;
    maci18n::UiLang lang = maci18n::UiLang::En;
    UINT dpi = 96;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH ctrlBrush = nullptr;

    std::vector<std::wstring> paths;
    std::vector<PrintFileKind> kinds;
    bool isMultiImageJob = false;
    bool isShellVerbJob = false;
    bool isTextJob = false;
    bool isPdfJob = false;

    std::vector<PrinterEntry> printers;
    std::vector<PaperEntry> papers;
    std::vector<BYTE> devModeBuf;
    bool supportsDuplex = false;

    int totalPages = 1;
    int currentPreviewPage = 0;  // 0-based

    // Cached preview data
    std::deque<CachedPdfPage> pdfCache;
    int loadedImgIdx = -1;
    DecodedImage imgPreview;
    std::wstring textFull;
    std::vector<std::vector<std::wstring>> textPreviewPages;
    POINT lastTextLayoutKey{0, 0};
    HICON shellIcon = nullptr;
    uint64_t shellFileSize = 0;
    std::wstring shellTypeName;

    // UI Controls
    HWND cbPrinter = nullptr;
    HWND btnPrefs = nullptr;
    HWND cbPages = nullptr;
    HWND edPages = nullptr;
    HWND stPagesHint = nullptr;
    HWND edCopies = nullptr;
    HWND spinCopies = nullptr;
    HWND chkCollate = nullptr;
    HWND cbPaper = nullptr;
    HWND cbOrient = nullptr;
    HWND cbScale = nullptr;
    HWND cbMargin = nullptr;
    HWND cbColor = nullptr;
    HWND cbDuplex = nullptr;
    HWND btnPrev = nullptr;
    HWND btnNext = nullptr;
    HWND stPageLbl = nullptr;
    HWND btnPrint = nullptr;
    HWND btnCancel = nullptr;
    std::vector<HWND> labelHwnds;

    RECT previewRect{};
    RECT badgeRect{};
    bool accepted = false;
    bool done = false;
    bool updatingControls = false;

    int S(int v) const { return MulDiv(v, static_cast<int>(dpi), 96); }

    const PaperEntry& CurrentPaper() const {
        static const PaperEntry kFallback{DMPAPER_A4, L"A4", {2100, 2970}};
        int idx = cbPaper ? static_cast<int>(SendMessageW(cbPaper, CB_GETCURSEL, 0, 0)) : 0;
        if (idx >= 0 && idx < static_cast<int>(papers.size())) return papers[static_cast<size_t>(idx)];
        return papers.empty() ? kFallback : papers[0];
    }

    OrientMode CurrentOrient() const {
        int idx = cbOrient ? static_cast<int>(SendMessageW(cbOrient, CB_GETCURSEL, 0, 0)) : 0;
        return static_cast<OrientMode>(std::clamp(idx, 0, 2));
    }

    ScaleMode CurrentScale() const {
        int idx = cbScale ? static_cast<int>(SendMessageW(cbScale, CB_GETCURSEL, 0, 0)) : 0;
        return static_cast<ScaleMode>(std::clamp(idx, 0, 2));
    }

    MarginMode CurrentMargin() const {
        int idx = cbMargin ? static_cast<int>(SendMessageW(cbMargin, CB_GETCURSEL, 0, 0)) : 0;
        return static_cast<MarginMode>(std::clamp(idx, 0, 2));
    }

    bool CurrentGrayscale() const {
        int idx = cbColor ? static_cast<int>(SendMessageW(cbColor, CB_GETCURSEL, 0, 0)) : 0;
        return idx == 1;
    }

    int CurrentDuplex() const {
        if (!supportsDuplex || !cbDuplex) return 0;
        int idx = static_cast<int>(SendMessageW(cbDuplex, CB_GETCURSEL, 0, 0));
        return std::clamp(idx, 0, 2);
    }

    PagesMode CurrentPagesMode() const {
        int idx = cbPages ? static_cast<int>(SendMessageW(cbPages, CB_GETCURSEL, 0, 0)) : 0;
        return static_cast<PagesMode>(std::clamp(idx, 0, 2));
    }

    void EnsurePreviewForPage(int pageIdx) {
        if (isShellVerbJob || paths.empty()) return;
        pageIdx = std::clamp(pageIdx, 0, std::max(0, totalPages - 1));
        if (isMultiImageJob || (kinds.size() == 1 && kinds[0] == PrintFileKind::Image)) {
            if (loadedImgIdx != pageIdx) {
                LoadImageWithWic(paths[static_cast<size_t>(pageIdx)], 1200, imgPreview);
                loadedImgIdx = pageIdx;
            }
        } else if (isPdfJob) {
            for (const auto& entry : pdfCache) {
                if (entry.pageIdx == pageIdx) return;
            }
            CachedPdfPage cp;
            cp.pageIdx = pageIdx;
            int pc = 0;
            if (RenderPdfPageBgra(paths[0], 1100, cp.img.bgra, cp.img.width, cp.img.height, pc,
                                  static_cast<uint32_t>(pageIdx))) {
                CompositePbgraOnWhite(cp.img.bgra);
                cp.img.dpiX = cp.img.dpiY = 150.0;
                if (pc > 0) totalPages = pc;
                pdfCache.push_back(std::move(cp));
                while (pdfCache.size() > 4) pdfCache.pop_front();
            }
        }
    }

    const DecodedImage* GetCachedPdfImage(int pageIdx) const {
        for (const auto& e : pdfCache) {
            if (e.pageIdx == pageIdx) return &e.img;
        }
        return nullptr;
    }

    void EnsureTextPaginationForAspect(int paperWmm, int paperHmm, double marginMm) {
        if (!isTextJob) return;
        // Virtual 96-DPI page proportions matching the real paper size.
        int vW = std::max(120, static_cast<int>(std::round(paperWmm / 25.4 * 96.0)));
        int vH = std::max(120, static_cast<int>(std::round(paperHmm / 25.4 * 96.0)));
        int mPx = static_cast<int>(std::round(marginMm / 25.4 * 96.0));
        POINT key{vW * 10 + mPx, vH};
        if (lastTextLayoutKey.x == key.x && lastTextLayoutKey.y == key.y && !textPreviewPages.empty()) return;

        HDC memDc = CreateCompatibleDC(nullptr);
        if (!memDc) return;
        int bodyPx = MulDiv(10, 96, 72);
        int metaPx = MulDiv(8, 96, 72);
        HFONT fBody = CreateFontW(-bodyPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        int lineH = std::max(1, static_cast<int>(bodyPx * 1.32));
        int hdrH = std::max(lineH, static_cast<int>(metaPx * 2.1));
        int ftrH = std::max(lineH, static_cast<int>(metaPx * 1.9));
        textPreviewPages = PaginateTextForDc(memDc, fBody, textFull,
                                             std::max(40, vW - mPx * 2),
                                             std::max(40, vH - mPx * 2 - hdrH - ftrH),
                                             lineH);
        DeleteObject(fBody);
        DeleteDC(memDc);
        lastTextLayoutKey = key;
        totalPages = std::max(1, static_cast<int>(textPreviewPages.size()));
        if (currentPreviewPage >= totalPages) currentPreviewPage = totalPages - 1;
    }

    bool EffectiveLandscapeForPage(int pageIdx) const {
        OrientMode om = CurrentOrient();
        if (om == OrientMode::Landscape) return true;
        if (om == OrientMode::Portrait) return false;
        if (isMultiImageJob || (kinds.size() == 1 && kinds[0] == PrintFileKind::Image)) {
            if (loadedImgIdx == pageIdx && imgPreview.width > 0 && imgPreview.height > 0) {
                return imgPreview.width > imgPreview.height;
            }
        } else if (isPdfJob) {
            if (const DecodedImage* pi = GetCachedPdfImage(pageIdx)) {
                return pi->width > pi->height;
            }
        }
        return false;
    }

    void UpdatePageNavUi() {
        WCHAR buf[64]{};
        swprintf_s(buf, L"%d / %d", currentPreviewPage + 1, std::max(1, totalPages));
        if (stPageLbl) SetWindowTextW(stPageLbl, buf);
        if (btnPrev) EnableWindow(btnPrev, totalPages > 1 && currentPreviewPage > 0);
        if (btnNext) EnableWindow(btnNext, totalPages > 1 && currentPreviewPage + 1 < totalPages);
        if (stPagesHint) {
            std::vector<int> resolved;
            PagesMode pm = CurrentPagesMode();
            if (pm == PagesMode::All) {
                swprintf_s(buf, L"%d %s", totalPages,
                           totalPages == 1 ? maci18n::Pick(lang, L"page", L"page", L"\u9875")
                                           : maci18n::Pick(lang, L"pages", L"pages", L"\u9875"));
                SetWindowTextW(stPagesHint, buf);
            } else if (pm == PagesMode::Current) {
                swprintf_s(buf, L"%s %d",
                           maci18n::Pick(lang, L"Page", L"Page", L"\u7b2c"),
                           currentPreviewPage + 1);
                SetWindowTextW(stPagesHint, buf);
            } else {
                WCHAR spec[256]{};
                if (edPages) GetWindowTextW(edPages, spec, ARRAYSIZE(spec));
                if (ParsePageRangeSpec(spec, totalPages, resolved)) {
                    swprintf_s(buf, L"%d %s", static_cast<int>(resolved.size()),
                               resolved.size() == 1 ? maci18n::Pick(lang, L"page", L"page", L"\u9875")
                                                    : maci18n::Pick(lang, L"pages", L"pages", L"\u9875"));
                    SetWindowTextW(stPagesHint, buf);
                } else {
                    SetWindowTextW(stPagesHint, maci18n::Pick(lang, L"Invalid range", L"Plage invalide", L"\u9875\u7801\u65e0\u6548"));
                }
            }
        }
    }

    void SyncDevModeToControls() {
        if (devModeBuf.size() < sizeof(DEVMODEW)) return;
        const auto* dm = reinterpret_cast<const DEVMODEW*>(devModeBuf.data());
        updatingControls = true;
        if ((dm->dmFields & DM_PAPERSIZE) && cbPaper) {
            for (size_t i = 0; i < papers.size(); i++) {
                if (papers[i].id == static_cast<WORD>(dm->dmPaperSize)) {
                    SendMessageW(cbPaper, CB_SETCURSEL, i, 0);
                    break;
                }
            }
        }
        if ((dm->dmFields & DM_COLOR) && cbColor) {
            SendMessageW(cbColor, CB_SETCURSEL, (dm->dmColor == DMCOLOR_MONOCHROME) ? 1 : 0, 0);
        }
        if ((dm->dmFields & DM_DUPLEX) && supportsDuplex && cbDuplex) {
            int d = (dm->dmDuplex == DMDUP_VERTICAL) ? 1 : (dm->dmDuplex == DMDUP_HORIZONTAL ? 2 : 0);
            SendMessageW(cbDuplex, CB_SETCURSEL, d, 0);
        }
        if ((dm->dmFields & DM_COPIES) && edCopies && dm->dmCopies >= 1 && dm->dmCopies <= 99) {
            SetWindowTextW(edCopies, std::to_wstring(dm->dmCopies).c_str());
        }
        if ((dm->dmFields & DM_COLLATE) && chkCollate) {
            SendMessageW(chkCollate, BM_SETCHECK, dm->dmCollate == DMCOLLATE_TRUE ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        updatingControls = false;
    }

    void RefreshSelectedPrinter(bool resetPaperToA4 = false) {
        if (!cbPrinter) return;
        int sel = static_cast<int>(SendMessageW(cbPrinter, CB_GETCURSEL, 0, 0));
        if (sel < 0 || sel >= static_cast<int>(printers.size())) {
            papers = {{DMPAPER_A4, L"A4 (210 \u00d7 297 mm)", {2100, 2970}}};
            supportsDuplex = false;
            return;
        }
        const auto& pr = printers[static_cast<size_t>(sel)];
        devModeBuf = LoadDefaultDevMode(hDlg, pr.name);
        papers = QueryPrinterPapers(pr.name, pr.port);
        supportsDuplex = QueryPrinterSupportsDuplex(pr.name, pr.port);

        updatingControls = true;
        if (cbPaper) {
            SendMessageW(cbPaper, CB_RESETCONTENT, 0, 0);
            int pickIdx = 0;
            for (size_t i = 0; i < papers.size(); i++) {
                SendMessageW(cbPaper, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(papers[i].name.c_str()));
                if (resetPaperToA4 && papers[i].id == DMPAPER_A4) pickIdx = static_cast<int>(i);
            }
            SendMessageW(cbPaper, CB_SETCURSEL, pickIdx, 0);
        }
        if (cbDuplex) {
            EnableWindow(cbDuplex, supportsDuplex && !isShellVerbJob);
            if (!supportsDuplex) SendMessageW(cbDuplex, CB_SETCURSEL, 0, 0);
        }
        updatingControls = false;
        SyncDevModeToControls();
    }

    void OpenDriverPreferences() {
        int sel = cbPrinter ? static_cast<int>(SendMessageW(cbPrinter, CB_GETCURSEL, 0, 0)) : -1;
        if (sel < 0 || sel >= static_cast<int>(printers.size())) return;
        const auto& pr = printers[static_cast<size_t>(sel)];
        HANDLE hPrinter = nullptr;
        if (!OpenPrinterW(const_cast<LPWSTR>(pr.name.c_str()), &hPrinter, nullptr) || !hPrinter) return;

        LONG sz = DocumentPropertiesW(hDlg, hPrinter, const_cast<LPWSTR>(pr.name.c_str()),
                                      nullptr, nullptr, 0);
        if (sz >= static_cast<LONG>(sizeof(DEVMODEW))) {
            if (devModeBuf.size() < static_cast<size_t>(sz)) {
                devModeBuf = LoadDefaultDevMode(hDlg, pr.name);
            }
            std::vector<BYTE> outBuf(static_cast<size_t>(sz), 0);
            PDEVMODEW inDm = devModeBuf.size() >= sizeof(DEVMODEW)
                ? reinterpret_cast<PDEVMODEW>(devModeBuf.data()) : nullptr;
            DWORD flags = DM_OUT_BUFFER | DM_IN_PROMPT | (inDm ? DM_IN_BUFFER : 0);
            LONG r = DocumentPropertiesW(hDlg, hPrinter, const_cast<LPWSTR>(pr.name.c_str()),
                                         reinterpret_cast<PDEVMODEW>(outBuf.data()), inDm, flags);
            if (r == IDOK) {
                devModeBuf.swap(outBuf);
                SyncDevModeToControls();
                InvalidateRect(hDlg, &previewRect, FALSE);
            }
        }
        ClosePrinter(hPrinter);
    }

    void Layout() {
        if (!hDlg) return;
        RECT rc{};
        GetClientRect(hDlg, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        const int pad = S(16);
        const int rightW = std::clamp(S(340), S(300), w / 2 - pad);
        const int leftW = w - rightW - pad * 3;
        const int navH = S(34);

        previewRect = {pad, pad, pad + std::max(S(160), leftW), h - pad - navH - S(10)};
        badgeRect = {previewRect.left, previewRect.bottom + S(8), previewRect.right, previewRect.bottom + S(8) + navH};

        int navBtnW = S(34);
        int lblW = S(74);
        MoveWindow(btnPrev, previewRect.left, badgeRect.top + S(2), navBtnW, S(28), TRUE);
        MoveWindow(stPageLbl, previewRect.left + navBtnW + S(4), badgeRect.top + S(7), lblW, S(20), TRUE);
        MoveWindow(btnNext, previewRect.left + navBtnW + lblW + S(8), badgeRect.top + S(2), navBtnW, S(28), TRUE);

        int rx = previewRect.right + pad;
        int rw = w - rx - pad;
        int y = pad;
        int lblH = S(18);
        int ctrlH = S(26);
        int gap = S(10);

        size_t li = 0;
        auto placeLbl = [&](int py) {
            if (li < labelHwnds.size()) {
                MoveWindow(labelHwnds[li++], rx, py, rw, lblH, TRUE);
            }
        };

        // 0: Printer
        placeLbl(y); y += lblH + S(2);
        int prefW = S(108);
        MoveWindow(cbPrinter, rx, y, rw - prefW - S(8), ctrlH, TRUE);
        MoveWindow(btnPrefs, rx + rw - prefW, y - 1, prefW, ctrlH + 2, TRUE);
        y += ctrlH + gap;

        // 1: Pages
        placeLbl(y); y += lblH + S(2);
        int halfW = (rw - S(8)) / 2;
        MoveWindow(cbPages, rx, y, halfW, ctrlH, TRUE);
        MoveWindow(edPages, rx + halfW + S(8), y + 1, rw - halfW - S(8), ctrlH - 2, TRUE);
        y += ctrlH + S(2);
        MoveWindow(stPagesHint, rx, y, rw, S(16), TRUE);
        y += S(16) + gap - S(4);

        // 2: Copies + Collate
        placeLbl(y); y += lblH + S(2);
        MoveWindow(edCopies, rx, y + 1, S(58), ctrlH - 2, TRUE);
        MoveWindow(spinCopies, rx + S(58), y + 1, S(20), ctrlH - 2, TRUE);
        MoveWindow(chkCollate, rx + S(92), y + S(3), rw - S(92), S(20), TRUE);
        y += ctrlH + gap;

        // 3: Paper size
        placeLbl(y); y += lblH + S(2);
        MoveWindow(cbPaper, rx, y, rw, ctrlH, TRUE);
        y += ctrlH + gap;

        // 4: Orientation + 5: Scale
        int colW = (rw - S(10)) / 2;
        placeLbl(y);
        if (li < labelHwnds.size()) {
            MoveWindow(labelHwnds[li++], rx + colW + S(10), y, colW, lblH, TRUE);
        }
        y += lblH + S(2);
        MoveWindow(cbOrient, rx, y, colW, ctrlH, TRUE);
        MoveWindow(cbScale, rx + colW + S(10), y, colW, ctrlH, TRUE);
        y += ctrlH + gap;

        // 6: Margins + 7: Color
        placeLbl(y);
        if (li < labelHwnds.size()) {
            MoveWindow(labelHwnds[li++], rx + colW + S(10), y, colW, lblH, TRUE);
        }
        y += lblH + S(2);
        MoveWindow(cbMargin, rx, y, colW, ctrlH, TRUE);
        MoveWindow(cbColor, rx + colW + S(10), y, colW, ctrlH, TRUE);
        y += ctrlH + gap;

        // 8: Duplex
        placeLbl(y); y += lblH + S(2);
        MoveWindow(cbDuplex, rx, y, rw, ctrlH, TRUE);

        // Action buttons pinned bottom-right
        int btnW = S(104);
        int btnH = S(32);
        int by = h - pad - btnH;
        MoveWindow(btnCancel, rx + rw - btnW, by, btnW, btnH, TRUE);
        MoveWindow(btnPrint, rx + rw - btnW * 2 - S(10), by, btnW, btnH, TRUE);
    }

    void PaintPreview(HDC hdc) {
        const RECT pr = previewRect;
        if (pr.right <= pr.left || pr.bottom <= pr.top) return;

        const int pw = pr.right - pr.left;
        const int ph = pr.bottom - pr.top;
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, pw, ph);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

        RECT localRc{0, 0, pw, ph};
        FillRect(mem, &localRc, bgBrush);

        // Subtle preview pane border
        HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(44, 48, 58));
        HGDIOBJ oldPen = SelectObject(mem, borderPen);
        HGDIOBJ oldBr = SelectObject(mem, GetStockObject(NULL_BRUSH));
        RoundRect(mem, 0, 0, pw, ph, S(10), S(10));

        if (isShellVerbJob) {
            int cx = pw / 2;
            int cy = ph / 2 - S(20);
            if (shellIcon) {
                DrawIconEx(mem, cx - S(32), cy - S(52), shellIcon, S(64), S(64), 0, nullptr, DI_NORMAL);
            }
            SetBkMode(mem, TRANSPARENT);
            SelectObject(mem, fontBold);
            SetTextColor(mem, RGB(238, 241, 248));
            std::wstring name = paths.size() == 1
                ? GetBaseName(paths[0])
                : (std::to_wstring(paths.size()) + maci18n::Pick(lang, L" files selected", L" fichiers s\u00e9lectionn\u00e9s", L" \u4e2a\u6587\u4ef6"));
            RECT r1{S(24), cy + S(24), pw - S(24), cy + S(52)};
            DrawTextW(mem, name.c_str(), -1, &r1, DT_CENTER | DT_TOP | DT_END_ELLIPSIS | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(mem, fontSmall);
            SetTextColor(mem, RGB(154, 160, 174));
            std::wstring info = shellTypeName;
            if (paths.size() == 1 && shellFileSize > 0) {
                if (!info.empty()) info += L"  \u00b7  ";
                info += macui::FormatBytesZh(shellFileSize);
            }
            RECT r2{S(24), cy + S(52), pw - S(24), cy + S(74)};
            DrawTextW(mem, info.c_str(), -1, &r2, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

            PCWSTR note = maci18n::Pick(
                lang,
                L"Will print using the associated Windows application.",
                L"L'impression sera effectu\u00e9e via l'application associ\u00e9e.",
                L"\u5c06\u901a\u8fc7\u7cfb\u7edf\u5173\u8054\u7684\u5e94\u7528\u7a0b\u5e8f\u8fdb\u884c\u6253\u5370\u3002");
            RECT r3{S(28), cy + S(84), pw - S(28), cy + S(128)};
            DrawTextW(mem, note, -1, &r3, DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        } else {
            EnsurePreviewForPage(currentPreviewPage);
            const PaperEntry& paper = CurrentPaper();
            const bool land = EffectiveLandscapeForPage(currentPreviewPage);
            int pW = land ? std::max(paper.sizeTenthsMm.x, paper.sizeTenthsMm.y)
                          : std::min(paper.sizeTenthsMm.x, paper.sizeTenthsMm.y);
            int pH = land ? std::min(paper.sizeTenthsMm.x, paper.sizeTenthsMm.y)
                          : std::max(paper.sizeTenthsMm.x, paper.sizeTenthsMm.y);
            if (pW <= 0) pW = 2100;
            if (pH <= 0) pH = 2970;

            double marginMm = MarginMmForMode(CurrentMargin());
            if (isTextJob) EnsureTextPaginationForAspect(pW / 10, pH / 10, marginMm);

            int padIn = S(22);
            double availW = std::max(40, pw - padIn * 2);
            double availH = std::max(40, ph - padIn * 2);
            double aspect = static_cast<double>(pW) / static_cast<double>(pH);
            int sheetW = 0, sheetH = 0;
            if (availW / availH > aspect) {
                sheetH = static_cast<int>(availH);
                sheetW = std::max(20, static_cast<int>(sheetH * aspect + 0.5));
            } else {
                sheetW = static_cast<int>(availW);
                sheetH = std::max(20, static_cast<int>(sheetW / aspect + 0.5));
            }
            int sx = (pw - sheetW) / 2;
            int sy = (ph - sheetH) / 2;

            // Drop shadow
            HBRUSH shBr = CreateSolidBrush(RGB(8, 9, 12));
            RECT shRc{sx + S(4), sy + S(6), sx + sheetW + S(4), sy + sheetH + S(6)};
            FillRect(mem, &shRc, shBr);
            DeleteObject(shBr);

            // White paper sheet
            HBRUSH paperBr = CreateSolidBrush(RGB(252, 252, 253));
            RECT sheetRc{sx, sy, sx + sheetW, sy + sheetH};
            FillRect(mem, &sheetRc, paperBr);
            DeleteObject(paperBr);

            int mPxX = static_cast<int>(std::round((marginMm * 10.0) / static_cast<double>(pW) * sheetW));
            int mPxY = static_cast<int>(std::round((marginMm * 10.0) / static_cast<double>(pH) * sheetH));
            RECT contentRc{sx + mPxX, sy + mPxY, sx + sheetW - mPxX, sy + sheetH - mPxY};

            // Clip to content inside sheet
            int saveDc = SaveDC(mem);
            IntersectClipRect(mem, contentRc.left, contentRc.top, contentRc.right, contentRc.bottom);

            const bool gray = CurrentGrayscale();
            if (isMultiImageJob || (kinds.size() == 1 && kinds[0] == PrintFileKind::Image)) {
                if (!imgPreview.bgra.empty()) {
                    if (gray) {
                        DecodedImage tmp = imgPreview;
                        ConvertBgraToGrayscale(tmp.bgra);
                        BlitImageIntoRect(mem, tmp, contentRc, CurrentScale());
                    } else {
                        BlitImageIntoRect(mem, imgPreview, contentRc, CurrentScale());
                    }
                }
            } else if (isPdfJob) {
                if (const DecodedImage* pi = GetCachedPdfImage(currentPreviewPage)) {
                    if (gray) {
                        DecodedImage tmp = *pi;
                        ConvertBgraToGrayscale(tmp.bgra);
                        BlitImageIntoRect(mem, tmp, contentRc, CurrentScale());
                    } else {
                        BlitImageIntoRect(mem, *pi, contentRc, CurrentScale());
                    }
                }
            } else if (isTextJob && !textPreviewPages.empty()) {
                int idx = std::clamp(currentPreviewPage, 0, static_cast<int>(textPreviewPages.size()) - 1);
                double pxPerMm = static_cast<double>(sheetW) / (static_cast<double>(pW) / 10.0);
                int bodyPx = std::max(4, static_cast<int>(std::round(10.0 / 72.0 * 25.4 * pxPerMm)));
                int metaPx = std::max(3, static_cast<int>(std::round(8.0 / 72.0 * 25.4 * pxPerMm)));
                HFONT fBody = CreateFontW(-bodyPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
                HFONT fMeta = CreateFontW(-metaPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
                int lineH = std::max(4, static_cast<int>(bodyPx * 1.32));
                int hdrH = std::max(lineH, static_cast<int>(metaPx * 2.1));
                int ftrH = std::max(lineH, static_cast<int>(metaPx * 1.9));
                DrawTextPageOnDc(mem, fBody, fMeta, contentRc, GetBaseName(paths[0]),
                                 textPreviewPages[static_cast<size_t>(idx)],
                                 idx + 1, static_cast<int>(textPreviewPages.size()),
                                 lineH, hdrH, ftrH);
                DeleteObject(fBody);
                DeleteObject(fMeta);
            }
            RestoreDC(mem, saveDc);

            // Subtle dashed margin guide
            if (marginMm > 0.1) {
                HPEN dashPen = CreatePen(PS_DOT, 1, RGB(210, 214, 224));
                SelectObject(mem, dashPen);
                SelectObject(mem, GetStockObject(NULL_BRUSH));
                Rectangle(mem, contentRc.left, contentRc.top, contentRc.right, contentRc.bottom);
                DeleteObject(dashPen);
            }

            // Paint paper dimension badge on parent dc below preview
            RECT brc{badgeRect.left + S(160), badgeRect.top + S(6), badgeRect.right, badgeRect.bottom};
            FillRect(hdc, &brc, bgBrush);
            SetBkMode(hdc, TRANSPARENT);
            SelectObject(hdc, fontSmall);
            SetTextColor(hdc, RGB(154, 160, 174));
            WCHAR badge[128]{};
            swprintf_s(badge, L"%s \u00b7 %d \u00d7 %d mm",
                       land ? maci18n::Pick(lang, L"Landscape", L"Paysage", L"\u6a2a\u5411")
                            : maci18n::Pick(lang, L"Portrait", L"Portrait", L"\u7eb5\u5411"),
                       pW / 10, pH / 10);
            DrawTextW(hdc, badge, -1, &brc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        SelectObject(mem, oldBr);
        SelectObject(mem, oldPen);
        DeleteObject(borderPen);

        BitBlt(hdc, pr.left, pr.top, pw, ph, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    bool BuildJobSpec(JobSpec& job) {
        job = {};
        job.lang = lang;
        job.paths = paths;
        job.kinds = kinds;
        job.isMultiImageJob = isMultiImageJob;
        job.isShellVerbJob = isShellVerbJob;
        job.isTextJob = isTextJob;
        job.isPdfJob = isPdfJob;
        job.docTitle = paths.size() == 1
            ? GetBaseName(paths[0])
            : (std::to_wstring(paths.size()) + L" images");

        int pIdx = cbPrinter ? static_cast<int>(SendMessageW(cbPrinter, CB_GETCURSEL, 0, 0)) : -1;
        if (pIdx < 0 || pIdx >= static_cast<int>(printers.size())) {
            MessageBoxW(hDlg,
                        maci18n::Pick(lang, L"Please select a printer.", L"Veuillez choisir une imprimante.", L"\u8bf7\u9009\u62e9\u6253\u5370\u673a\u3002"),
                        maci18n::Pick(lang, L"Print", L"Imprimer", L"\u6253\u5370"), MB_ICONWARNING);
            return false;
        }
        job.printerName = printers[static_cast<size_t>(pIdx)].name;
        job.printerPort = printers[static_cast<size_t>(pIdx)].port;
        job.devModeBuf = devModeBuf;

        WCHAR copyBuf[32]{};
        if (edCopies) GetWindowTextW(edCopies, copyBuf, ARRAYSIZE(copyBuf));
        job.copies = std::clamp(_wtoi(copyBuf), 1, 99);
        job.collate = chkCollate && (SendMessageW(chkCollate, BM_GETCHECK, 0, 0) == BST_CHECKED);

        const PaperEntry& pe = CurrentPaper();
        job.paperId = pe.id;
        job.paperTenthsMm = pe.sizeTenthsMm;
        job.orient = CurrentOrient();
        job.scale = CurrentScale();
        job.margin = CurrentMargin();
        job.grayscale = CurrentGrayscale();
        job.duplexMode = CurrentDuplex();
        job.totalPages = std::max(1, totalPages);

        if (!isShellVerbJob) {
            PagesMode pm = CurrentPagesMode();
            if (pm == PagesMode::All) {
                for (int i = 1; i <= job.totalPages; i++) job.pages1Based.push_back(i);
            } else if (pm == PagesMode::Current) {
                job.pages1Based.push_back(std::clamp(currentPreviewPage + 1, 1, job.totalPages));
            } else {
                WCHAR spec[256]{};
                if (edPages) GetWindowTextW(edPages, spec, ARRAYSIZE(spec));
                if (!ParsePageRangeSpec(spec, job.totalPages, job.pages1Based)) {
                    MessageBoxW(hDlg,
                                maci18n::Pick(lang, L"Invalid page range (example: 1-3, 5).",
                                              L"Plage de pages invalide (exemple : 1-3, 5).",
                                              L"\u9875\u7801\u8303\u56f4\u65e0\u6548\uff08\u793a\u4f8b\uff1a1-3, 5\uff09\u3002"),
                                maci18n::Pick(lang, L"Print", L"Imprimer", L"\u6253\u5370"), MB_ICONWARNING);
                    if (edPages) SetFocus(edPages);
                    return false;
                }
            }
        }
        return true;
    }
};

LRESULT CALLBACK PrintDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PrintDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<PrintDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND: {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, st->bgBrush);
            return 1;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            st->PaintPreview(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = st->S(720);
            mmi->ptMinTrackSize.y = st->S(540);
            return 0;
        }
        case WM_SIZE:
            st->Layout();
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND c = reinterpret_cast<HWND>(lParam);
            if (c == st->stPagesHint) SetTextColor(hdc, RGB(154, 160, 174));
            else SetTextColor(hdc, RGB(224, 228, 236));
            SetBkColor(hdc, macui::kCanvasColorRef);
            return reinterpret_cast<LRESULT>(st->bgBrush);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(242, 245, 250));
            SetBkColor(hdc, macui::kSurfaceColorRef);
            return reinterpret_cast<LRESULT>(st->ctrlBrush);
        }
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(230, 234, 242));
            SetBkColor(hdc, macui::kCanvasColorRef);
            return reinterpret_cast<LRESULT>(st->bgBrush);
        }
        case WM_COMMAND: {
            if (st->updatingControls) return 0;
            const int id = LOWORD(wParam);
            const int code = HIWORD(wParam);

            if (id == kIdPrinterCombo && code == CBN_SELCHANGE) {
                st->RefreshSelectedPrinter(false);
                InvalidateRect(hwnd, &st->previewRect, FALSE);
                return 0;
            }
            if (id == kIdPrefsBtn) {
                st->OpenDriverPreferences();
                return 0;
            }
            if (id == kIdPagesCombo && code == CBN_SELCHANGE) {
                bool isCustom = (st->CurrentPagesMode() == PagesMode::Custom);
                EnableWindow(st->edPages, isCustom);
                st->UpdatePageNavUi();
                if (isCustom) SetFocus(st->edPages);
                return 0;
            }
            if (id == kIdPagesEdit && code == EN_CHANGE) {
                st->UpdatePageNavUi();
                return 0;
            }
            if ((id == kIdPaperCombo || id == kIdOrientCombo || id == kIdScaleCombo ||
                 id == kIdMarginCombo || id == kIdColorCombo) && code == CBN_SELCHANGE) {
                st->lastTextLayoutKey = {0, 0};
                InvalidateRect(hwnd, &st->previewRect, FALSE);
                InvalidateRect(hwnd, &st->badgeRect, TRUE);
                st->UpdatePageNavUi();
                return 0;
            }
            if (id == kIdPrevPageBtn && st->currentPreviewPage > 0) {
                st->currentPreviewPage--;
                st->UpdatePageNavUi();
                InvalidateRect(hwnd, &st->previewRect, FALSE);
                return 0;
            }
            if (id == kIdNextPageBtn && st->currentPreviewPage + 1 < st->totalPages) {
                st->currentPreviewPage++;
                st->UpdatePageNavUi();
                InvalidateRect(hwnd, &st->previewRect, FALSE);
                return 0;
            }
            if (id == kIdPrintBtn || id == IDOK) {
                JobSpec job;
                if (!st->BuildJobSpec(job)) return 0;
                st->accepted = true;
                st->done = true;
                HWND owner = st->owner;
                UINT nMsg = st->notifyMsg;
                DestroyWindow(hwnd);
                std::thread([owner, nMsg, j = std::move(job)]() mutable {
                    ExecutePrintJobWorker(owner, nMsg, std::move(j));
                }).detach();
                return 0;
            }
            if (id == kIdCancelBtn || id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->accepted = false;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

PrintFileKind ClassifyPrintableFile(const std::wstring& fullPath) {
    if (fullPath.empty()) return PrintFileKind::Unsupported;
    DWORD attr = GetFileAttributesW(fullPath.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return PrintFileKind::Unsupported;
    }
    std::wstring ext = GetFileExtLower(fullPath);
    if (ext.empty()) return PrintFileKind::Unsupported;
    if (IsImagePrintExt(ext)) return PrintFileKind::Image;
    if (ext == L".pdf") return PrintFileKind::Pdf;
    if (IsTextPrintExt(ext)) return PrintFileKind::Text;
    if (HasCachedShellPrintVerb(ext)) return PrintFileKind::ShellVerb;
    return PrintFileKind::Unsupported;
}

bool CanPrintSelection(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;
    for (const auto& p : paths) {
        if (ClassifyPrintableFile(p) == PrintFileKind::Unsupported) return false;
    }
    return true;
}

bool ParsePageRangeSpec(const std::wstring& spec, int maxPage, std::vector<int>& outPages) {
    outPages.clear();
    if (maxPage < 1) return false;
    std::wstring s = TrimW(spec);
    if (s.empty()) return false;

    std::set<int> uniquePages;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t comma = s.find(L',', pos);
        std::wstring tok = TrimW(comma == std::wstring::npos ? s.substr(pos) : s.substr(pos, comma - pos));
        if (tok.empty()) return false;

        size_t dash = tok.find(L'-');
        if (dash == std::wstring::npos) {
            for (wchar_t c : tok) if (!std::iswdigit(c)) return false;
            int val = _wtoi(tok.c_str());
            if (val < 1 || val > maxPage) return false;
            uniquePages.insert(val);
        } else {
            if (tok.find(L'-', dash + 1) != std::wstring::npos) return false;
            std::wstring aStr = TrimW(tok.substr(0, dash));
            std::wstring bStr = TrimW(tok.substr(dash + 1));
            if (aStr.empty() || bStr.empty()) return false;
            for (wchar_t c : aStr) if (!std::iswdigit(c)) return false;
            for (wchar_t c : bStr) if (!std::iswdigit(c)) return false;
            int a = _wtoi(aStr.c_str());
            int b = _wtoi(bStr.c_str());
            if (a < 1 || b < 1 || a > maxPage || b > maxPage || a > b) return false;
            for (int p = a; p <= b; p++) uniquePages.insert(p);
        }
        if (comma == std::wstring::npos) break;
        pos = comma + 1;
    }
    if (uniquePages.empty()) return false;
    outPages.assign(uniquePages.begin(), uniquePages.end());
    return true;
}

bool ShowNativePrintDialog(HWND owner, const std::vector<std::wstring>& paths, UINT notifyMsg) {
    if (!CanPrintSelection(paths)) return false;

    const maci18n::UiLang lang = maci18n::GetUiLang();
    PrintDlgState st;
    st.owner = owner;
    st.notifyMsg = notifyMsg;
    st.lang = lang;
    st.paths = paths;
    st.dpi = owner ? GetDpiForWindow(owner) : 96;
    if (st.dpi == 0) st.dpi = 96;

    bool allImg = true;
    st.kinds.reserve(paths.size());
    for (const auto& p : paths) {
        PrintFileKind k = ClassifyPrintableFile(p);
        st.kinds.push_back(k);
        if (k != PrintFileKind::Image) allImg = false;
    }

    if (paths.size() > 1 && allImg) {
        st.isMultiImageJob = true;
        st.totalPages = static_cast<int>(paths.size());
    } else if (paths.size() == 1 && st.kinds[0] == PrintFileKind::Image) {
        st.totalPages = 1;
    } else if (paths.size() == 1 && st.kinds[0] == PrintFileKind::Pdf) {
        st.isPdfJob = true;
        int pc = 0;
        st.totalPages = QueryPdfPageCount(paths[0], pc) && pc > 0 ? pc : 1;
    } else if (paths.size() == 1 && st.kinds[0] == PrintFileKind::Text) {
        st.isTextJob = true;
        LoadTextFileDecoded(paths[0], st.textFull);
        st.totalPages = 1;
    } else {
        st.isShellVerbJob = true;
        st.totalPages = 1;
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(paths[0].c_str(), 0, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_LARGEICON | SHGFI_TYPENAME)) {
            st.shellIcon = sfi.hIcon;
            st.shellTypeName = sfi.szTypeName;
        }
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(paths[0].c_str(), GetFileExInfoStandard, &fad)) {
            ULARGE_INTEGER u{};
            u.LowPart = fad.nFileSizeLow;
            u.HighPart = fad.nFileSizeHigh;
            st.shellFileSize = u.QuadPart;
        }
    }

    st.printers = EnumerateInstalledPrinters();
    if (st.printers.empty()) {
        if (st.shellIcon) DestroyIcon(st.shellIcon);
        MessageBoxW(owner,
                    maci18n::Pick(lang, L"No printers are installed on this PC.",
                                  L"Aucune imprimante n'est install\u00e9e sur ce PC.",
                                  L"\u6b64\u7535\u8111\u4e0a\u672a\u5b89\u88c5\u4efb\u4f55\u6253\u5370\u673a\u3002"),
                    maci18n::Pick(lang, L"Print", L"Imprimer", L"\u6253\u5370"), MB_ICONINFORMATION);
        return false;
    }

    static bool s_reg = false;
    constexpr PCWSTR kCls = L"MacFinder_NativePrintDlg";
    if (!s_reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PrintDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    st.bgBrush = CreateSolidBrush(macui::kCanvasColorRef);
    st.ctrlBrush = CreateSolidBrush(macui::kSurfaceColorRef);
    st.font = CreateFontW(-st.S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    st.fontBold = CreateFontW(-st.S(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    st.fontSmall = CreateFontW(-st.S(11), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
    RECT adj{0, 0, st.S(860), st.S(600)};
    AdjustWindowRectExForDpi(&adj, style, FALSE, WS_EX_DLGMODALFRAME, st.dpi);
    const int winW = adj.right - adj.left;
    const int winH = adj.bottom - adj.top;

    RECT pr{};
    int px = CW_USEDEFAULT, py = CW_USEDEFAULT;
    if (owner && GetWindowRect(owner, &pr)) {
        px = pr.left + ((pr.right - pr.left) - winW) / 2;
        py = pr.top + ((pr.bottom - pr.top) - winH) / 2;
    } else {
        px = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
        py = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;
    }

    std::wstring title = std::wstring(maci18n::Pick(lang, L"Print", L"Imprimer", L"\u6253\u5370")) +
                         L" \u2014 " + (paths.size() == 1 ? GetBaseName(paths[0]) : (std::to_wstring(paths.size()) + L" items"));
    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kCls, title.c_str(), style,
                                px, py, winW, winH, owner, nullptr, GetModuleHandleW(nullptr), &st);
    st.hDlg = hDlg;

    if (hDlg) {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hDlg, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(hDlg, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

        auto mk = [&](PCWSTR cls, PCWSTR txt, DWORD fl, int id, HFONT f) {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | fl,
                                     0, 0, 10, 10, hDlg,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
            if (c && f) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
            return c;
        };
        auto mkLbl = [&](PCWSTR txt) {
            HWND l = mk(L"STATIC", txt, 0, 0, st.fontBold);
            st.labelHwnds.push_back(l);
            return l;
        };

        // Preview nav controls
        st.btnPrev = mk(L"BUTTON", L"\u25C0", WS_TABSTOP | BS_PUSHBUTTON, kIdPrevPageBtn, st.fontSmall);
        st.stPageLbl = mk(L"STATIC", L"1 / 1", SS_CENTER, kIdPageLabel, st.fontSmall);
        st.btnNext = mk(L"BUTTON", L"\u25B6", WS_TABSTOP | BS_PUSHBUTTON, kIdNextPageBtn, st.fontSmall);
        SetWindowTheme(st.btnPrev, L"DarkMode_Explorer", nullptr);
        SetWindowTheme(st.btnNext, L"DarkMode_Explorer", nullptr);

        // Settings labels (order matches Layout())
        mkLbl(maci18n::Pick(lang, L"Printer", L"Imprimante", L"\u6253\u5370\u673a"));
        mkLbl(maci18n::Pick(lang, L"Pages", L"Pages", L"\u9875\u9762"));
        mkLbl(maci18n::Pick(lang, L"Copies", L"Copies", L"\u4efd\u6570"));
        mkLbl(maci18n::Pick(lang, L"Paper size", L"Format du papier", L"\u7eb8\u5f20\u5927\u5c0f"));
        mkLbl(maci18n::Pick(lang, L"Orientation", L"Orientation", L"\u65b9\u5411"));
        mkLbl(maci18n::Pick(lang, L"Scale", L"\u00c9chelle", L"\u7f29\u653e"));
        mkLbl(maci18n::Pick(lang, L"Margins", L"Marges", L"\u9875\u8fb9\u8ddd"));
        mkLbl(maci18n::Pick(lang, L"Color", L"Couleur", L"\u989c\u8272"));
        mkLbl(maci18n::Pick(lang, L"Two-sided", L"Recto-verso", L"\u53cc\u9762\u6253\u5370"));

        // Controls
        st.cbPrinter = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kIdPrinterCombo, st.font);
        st.btnPrefs = mk(L"BUTTON", maci18n::Pick(lang, L"Preferences\u2026", L"Pr\u00e9f\u00e9rences\u2026", L"\u9996\u9009\u9879\u2026"),
                         WS_TABSTOP | BS_PUSHBUTTON, kIdPrefsBtn, st.font);

        st.cbPages = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdPagesCombo, st.font);
        st.edPages = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, kIdPagesEdit, st.font);
        st.stPagesHint = mk(L"STATIC", L"", 0, kIdPagesHint, st.fontSmall);

        st.edCopies = mk(L"EDIT", L"1", WS_BORDER | WS_TABSTOP | ES_NUMBER | ES_CENTER, kIdCopiesEdit, st.font);
        st.spinCopies = mk(UPDOWN_CLASSW, L"", UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, kIdCopiesSpin, st.font);
        SendMessageW(st.spinCopies, UDM_SETBUDDY, reinterpret_cast<WPARAM>(st.edCopies), 0);
        SendMessageW(st.spinCopies, UDM_SETRANGE32, 1, 99);
        SendMessageW(st.spinCopies, UDM_SETPOS32, 0, 1);
        st.chkCollate = mk(L"BUTTON", maci18n::Pick(lang, L"Collate", L"Assembl\u00e9", L"\u9010\u4efd\u6253\u5370"),
                           BS_AUTOCHECKBOX | WS_TABSTOP, kIdCollateChk, st.font);
        SendMessageW(st.chkCollate, BM_SETCHECK, BST_CHECKED, 0);

        st.cbPaper = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kIdPaperCombo, st.font);
        st.cbOrient = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdOrientCombo, st.font);
        st.cbScale = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdScaleCombo, st.font);
        st.cbMargin = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdMarginCombo, st.font);
        st.cbColor = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdColorCombo, st.font);
        st.cbDuplex = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kIdDuplexCombo, st.font);

        st.btnPrint = mk(L"BUTTON", maci18n::Pick(lang, L"Print", L"Imprimer", L"\u6253\u5370"),
                         WS_TABSTOP | BS_DEFPUSHBUTTON, kIdPrintBtn, st.fontBold);
        st.btnCancel = mk(L"BUTTON", maci18n::Pick(lang, L"Cancel", L"Annuler", L"\u53d6\u6d88"),
                          WS_TABSTOP | BS_PUSHBUTTON, kIdCancelBtn, st.font);

        // Dark mode themes
        HWND combos[] = {st.cbPrinter, st.cbPages, st.cbPaper, st.cbOrient, st.cbScale, st.cbMargin, st.cbColor, st.cbDuplex};
        for (HWND cb : combos) SetWindowTheme(cb, L"DarkMode_CFD", nullptr);
        HWND edits[] = {st.edPages, st.edCopies};
        for (HWND ed : edits) SetWindowTheme(ed, L"DarkMode_CFD", nullptr);
        HWND btns[] = {st.btnPrefs, st.btnPrint, st.btnCancel, st.chkCollate};
        for (HWND b : btns) SetWindowTheme(b, L"DarkMode_Explorer", nullptr);

        // Populate dropdowns
        st.updatingControls = true;
        for (const auto& p : st.printers) {
            SendMessageW(st.cbPrinter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
        }
        SendMessageW(st.cbPrinter, CB_SETCURSEL, 0, 0);

        SendMessageW(st.cbPages, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"All", L"Toutes", L"\u5168\u90e8")));
        SendMessageW(st.cbPages, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Current page", L"Page actuelle", L"\u5f53\u524d\u9875")));
        SendMessageW(st.cbPages, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Custom\u2026", L"Personnalis\u00e9\u2026", L"\u81ea\u5b9a\u4e49\u2026")));
        SendMessageW(st.cbPages, CB_SETCURSEL, 0, 0);
        EnableWindow(st.edPages, FALSE);

        SendMessageW(st.cbOrient, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Auto", L"Auto", L"\u81ea\u52a8")));
        SendMessageW(st.cbOrient, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Portrait", L"Portrait", L"\u7eb5\u5411")));
        SendMessageW(st.cbOrient, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Landscape", L"Paysage", L"\u6a2a\u5411")));
        SendMessageW(st.cbOrient, CB_SETCURSEL, 0, 0);

        SendMessageW(st.cbScale, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Fit to page", L"Ajuster \u00e0 la page", L"\u9002\u5e94\u9875\u9762")));
        SendMessageW(st.cbScale, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Fill page (crop)", L"Remplir (rogner)", L"\u586b\u5145\u9875\u9762\uff08\u88c1\u526a\uff09")));
        SendMessageW(st.cbScale, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Actual size", L"Taille r\u00e9elle", L"\u5b9e\u9645\u5927\u5c0f")));
        SendMessageW(st.cbScale, CB_SETCURSEL, 0, 0);

        SendMessageW(st.cbMargin, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Normal (12 mm)", L"Normales (12 mm)", L"\u5e38\u89c4 (12 mm)")));
        SendMessageW(st.cbMargin, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Narrow (5 mm)", L"\u00c9troites (5 mm)", L"\u7a84 (5 mm)")));
        SendMessageW(st.cbMargin, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"None (0 mm)", L"Aucune (0 mm)", L"\u65e0 (0 mm)")));
        SendMessageW(st.cbMargin, CB_SETCURSEL, 0, 0);

        SendMessageW(st.cbColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Color", L"Couleur", L"\u5f69\u8272")));
        SendMessageW(st.cbColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Black & White", L"Noir et blanc", L"\u9ed1\u767d")));
        SendMessageW(st.cbColor, CB_SETCURSEL, 0, 0);

        SendMessageW(st.cbDuplex, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"One-sided", L"Recto seul", L"\u5355\u9762")));
        SendMessageW(st.cbDuplex, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Flip on long edge", L"Bord long", L"\u957f\u8fb9\u7ffb\u8f6c")));
        SendMessageW(st.cbDuplex, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(maci18n::Pick(lang, L"Flip on short edge", L"Bord court", L"\u77ed\u8fb9\u7ffb\u8f6c")));
        SendMessageW(st.cbDuplex, CB_SETCURSEL, 0, 0);
        st.updatingControls = false;

        if (st.isShellVerbJob) {
            EnableWindow(st.cbPages, FALSE);
            EnableWindow(st.edPages, FALSE);
            EnableWindow(st.edCopies, FALSE);
            EnableWindow(st.spinCopies, FALSE);
            EnableWindow(st.chkCollate, FALSE);
            EnableWindow(st.cbPaper, FALSE);
            EnableWindow(st.cbOrient, FALSE);
            EnableWindow(st.cbScale, FALSE);
            EnableWindow(st.cbMargin, FALSE);
            EnableWindow(st.cbColor, FALSE);
            EnableWindow(st.cbDuplex, FALSE);
        } else if (st.isTextJob) {
            EnableWindow(st.cbScale, FALSE);
        }

        st.RefreshSelectedPrinter(true);
        st.Layout();
        if (st.isTextJob) {
            const auto& pe = st.CurrentPaper();
            st.EnsureTextPaginationForAspect(pe.sizeTenthsMm.x / 10, pe.sizeTenthsMm.y / 10, MarginMmForMode(st.CurrentMargin()));
        }
        st.UpdatePageNavUi();

        if (owner) EnableWindow(owner, FALSE);
        ShowWindow(hDlg, SW_SHOW);
        SetFocus(st.btnPrint);

        MSG msg{};
        while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN) {
                if (msg.wParam == VK_ESCAPE) {
                    st.accepted = false;
                    st.done = true;
                    DestroyWindow(hDlg);
                    break;
                }
                HWND focus = GetFocus();
                WCHAR cls[32]{};
                if (focus) GetClassNameW(focus, cls, ARRAYSIZE(cls));
                bool inInput = (_wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"ComboBox") == 0);
                if (!inInput && msg.wParam == VK_LEFT && st.currentPreviewPage > 0) {
                    st.currentPreviewPage--;
                    st.UpdatePageNavUi();
                    InvalidateRect(hDlg, &st.previewRect, FALSE);
                    continue;
                }
                if (!inInput && msg.wParam == VK_RIGHT && st.currentPreviewPage + 1 < st.totalPages) {
                    st.currentPreviewPage++;
                    st.UpdatePageNavUi();
                    InvalidateRect(hDlg, &st.previewRect, FALSE);
                    continue;
                }
            }
            if (!IsDialogMessageW(hDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (owner) {
            EnableWindow(owner, TRUE);
            SetForegroundWindow(owner);
        }
    }

    if (st.shellIcon) DestroyIcon(st.shellIcon);
    if (st.font) DeleteObject(st.font);
    if (st.fontBold) DeleteObject(st.fontBold);
    if (st.fontSmall) DeleteObject(st.fontSmall);
    if (st.bgBrush) DeleteObject(st.bgBrush);
    if (st.ctrlBrush) DeleteObject(st.ctrlBrush);
    return st.accepted;
}

}  // namespace finder
