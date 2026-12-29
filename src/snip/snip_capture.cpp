#include "snip_capture.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace macsnip {
namespace {

constexpr PCWSTR kSnipRegKey = L"Software\\MacIslandDock\\Snip";

bool ReadRegDword(PCWSTR name, DWORD& outVal) {
    DWORD sz = sizeof(DWORD);
    DWORD type = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kSnipRegKey, name,
                        RRF_RT_REG_DWORD, &type, &outVal, &sz) == ERROR_SUCCESS;
}

void WriteRegDword(PCWSTR name, DWORD val) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSnipRegKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hk, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        RegCloseKey(hk);
    }
}

bool ReadRegString(PCWSTR name, std::wstring& out) {
    DWORD szBytes = 0;
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSnipRegKey, name,
                     RRF_RT_REG_SZ, &type, nullptr, &szBytes) != ERROR_SUCCESS ||
        szBytes < sizeof(WCHAR)) {
        return false;
    }
    std::wstring buf(szBytes / sizeof(WCHAR), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kSnipRegKey, name,
                     RRF_RT_REG_SZ, &type, buf.data(), &szBytes) != ERROR_SUCCESS) {
        return false;
    }
    buf.resize(wcsnlen(buf.c_str(), buf.size()));
    out = std::move(buf);
    return true;
}

void WriteRegString(PCWSTR name, const std::wstring& val) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSnipRegKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
        const DWORD bytes = static_cast<DWORD>((val.size() + 1) * sizeof(WCHAR));
        RegSetValueExW(hk, name, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()), bytes);
        RegCloseKey(hk);
    }
}

bool EncodePngToStream(const CapturedBitmap& bmp, IStream* stream) {
    if (!stream || bmp.width <= 0 || bmp.height <= 0 ||
        bmp.bgra.size() < static_cast<size_t>(bmp.width) * static_cast<size_t>(bmp.height) * 4u) {
        return false;
    }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(static_cast<UINT>(bmp.width), static_cast<UINT>(bmp.height)))) {
        return false;
    }
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&pf))) return false;
    const UINT stride = static_cast<UINT>(bmp.width) * 4u;
    const UINT total = stride * static_cast<UINT>(bmp.height);
    if (FAILED(frame->WritePixels(static_cast<UINT>(bmp.height), stride, total,
                                  const_cast<BYTE*>(bmp.bgra.data())))) {
        return false;
    }
    if (FAILED(frame->Commit()) || FAILED(enc->Commit())) {
        return false;
    }
    return true;
}

bool OpenClipboardRetry(HWND owner) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(10);
    }
    return false;
}

bool IsWindowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
           (cloaked != 0);
}

std::wstring BuildTimestampedPath(KNOWNFOLDERID folderId, PCWSTR subDir, PCWSTR prefix, PCWSTR ext) {
    std::wstring base;
    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(folderId, KF_FLAG_CREATE, nullptr, &known)) && known) {
        base = known;
        CoTaskMemFree(known);
    } else {
        WCHAR profile[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"USERPROFILE", profile, ARRAYSIZE(profile)) > 0) {
            base = profile;
        } else {
            WCHAR tmp[MAX_PATH]{};
            GetTempPathW(ARRAYSIZE(tmp), tmp);
            base = tmp;
        }
    }
    while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) {
        base.pop_back();
    }
    std::wstring dir = base + L"\\" + subDir;
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    WCHAR fileName[128]{};
    std::swprintf(fileName, ARRAYSIZE(fileName),
                  L"%ls_%04u%02u%02u_%02u%02u%02u%ls",
                  prefix, st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond, ext);
    return dir + L"\\" + fileName;
}

struct EnumCtx {
    const std::vector<HWND>* exclude = nullptr;
    std::vector<WindowTargetInfo> out;
};

BOOL CALLBACK EnumWinProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lParam);
    if (!ctx || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
    if (ctx->exclude) {
        for (HWND ex : *ctx->exclude) {
            if (ex == hwnd) return TRUE;
        }
    }
    if (IsWindowCloaked(hwnd)) return TRUE;

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) {
        return TRUE;
    }

    WCHAR cls[128]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 ||
        wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        wcscmp(cls, L"MacIslandDock_Desktop") == 0 ||
        wcscmp(cls, L"MacIslandDock_HyperGlassUnderlay") == 0 ||
        wcsncmp(cls, L"MacSnip_", 8) == 0) {
        return TRUE;
    }

    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))) ||
        rc.right <= rc.left || rc.bottom <= rc.top) {
        GetWindowRect(hwnd, &rc);
    }
    if ((rc.right - rc.left) < 40 || (rc.bottom - rc.top) < 30) {
        return TRUE;
    }

    WCHAR title[256]{};
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));

    // Skip completely untitled child-like popups that aren't normal app windows.
    if (title[0] == L'\0' && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == 0) {
        return TRUE;
    }

    WindowTargetInfo info{};
    info.hwnd = hwnd;
    info.bounds = rc;
    info.title = title;
    ctx->out.push_back(std::move(info));
    return TRUE;
}

}  // namespace

int NormalizeSnipFps(int fps) {
    if (fps == 30 || fps == 50 || fps == 60 || fps == 120) return fps;
    if (fps < 40) return 30;
    if (fps < 55) return 50;
    if (fps < 90) return 60;
    return 120;
}

SnipSettings LoadSnipSettings() {
    SnipSettings s{};
    DWORD v = 0;
    if (ReadRegDword(L"Mode", v)) {
        s.mode = (v == 1) ? CaptureMode::Video : CaptureMode::Screenshot;
    }
    if (ReadRegDword(L"Shape", v) && v <= 2) {
        s.shape = static_cast<CaptureShape>(v);
    }
    if (ReadRegDword(L"Fps", v)) {
        s.fps = NormalizeSnipFps(static_cast<int>(v));
    }
    if (ReadRegDword(L"AudioEnabled", v)) {
        s.audioEnabled = (v != 0);
    }
    if (ReadRegDword(L"MicEnabled", v)) {
        s.micEnabled = (v != 0);
    }
    ReadRegString(L"MicDeviceId", s.micDeviceId);
    if (ReadRegDword(L"ShowCursor", v)) {
        s.showCursor = (v != 0);
    }
    return s;
}

void SaveSnipSettings(const SnipSettings& s) {
    WriteRegDword(L"Mode", static_cast<DWORD>(s.mode));
    WriteRegDword(L"Shape", static_cast<DWORD>(s.shape));
    WriteRegDword(L"Fps", static_cast<DWORD>(NormalizeSnipFps(s.fps)));
    WriteRegDword(L"AudioEnabled", s.audioEnabled ? 1u : 0u);
    WriteRegDword(L"MicEnabled", s.micEnabled ? 1u : 0u);
    WriteRegString(L"MicDeviceId", s.micDeviceId);
    WriteRegDword(L"ShowCursor", s.showCursor ? 1u : 0u);
}

bool CaptureVirtualScreen(CapturedBitmap& out) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) return false;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = vw;
    bmi.bmiHeader.biHeight = -vh;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(memDc, dib);
    const BOOL ok = BitBlt(memDc, 0, 0, vw, vh, screenDc, vx, vy, SRCCOPY | CAPTUREBLT);
    GdiFlush();

    if (ok) {
        const size_t totalBytes = static_cast<size_t>(vw) * static_cast<size_t>(vh) * 4u;
        out.originX = vx;
        out.originY = vy;
        out.width = vw;
        out.height = vh;
        out.bgra.resize(totalBytes);
        std::memcpy(out.bgra.data(), bits, totalBytes);
        for (size_t i = 3; i < totalBytes; i += 4) {
            out.bgra[i] = 0xFF;
        }
    }

    SelectObject(memDc, oldObj);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok != FALSE;
}

bool CropBitmap(const CapturedBitmap& full, const RECT& screenRect, CapturedBitmap& out) {
    if (full.width <= 0 || full.height <= 0 || full.bgra.empty()) return false;
    const int l = std::max(full.originX, static_cast<int>(screenRect.left));
    const int t = std::max(full.originY, static_cast<int>(screenRect.top));
    const int r = std::min(full.originX + full.width, static_cast<int>(screenRect.right));
    const int b = std::min(full.originY + full.height, static_cast<int>(screenRect.bottom));
    if (r <= l || b <= t) return false;

    const int w = r - l;
    const int h = b - t;
    const int srcOffX = l - full.originX;
    const int srcOffY = t - full.originY;
    const size_t srcStride = static_cast<size_t>(full.width) * 4u;
    const size_t dstStride = static_cast<size_t>(w) * 4u;

    out.originX = l;
    out.originY = t;
    out.width = w;
    out.height = h;
    out.bgra.resize(dstStride * static_cast<size_t>(h));

    for (int y = 0; y < h; y++) {
        const uint8_t* srcRow = full.bgra.data() + static_cast<size_t>(srcOffY + y) * srcStride +
                                static_cast<size_t>(srcOffX) * 4u;
        uint8_t* dstRow = out.bgra.data() + static_cast<size_t>(y) * dstStride;
        std::memcpy(dstRow, srcRow, dstStride);
    }
    return true;
}

bool SaveBitmapAsPng(const CapturedBitmap& bmp, const std::wstring& path) {
    if (path.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
        return false;
    }
    return EncodePngToStream(bmp, stream.Get());
}

bool CopyBitmapToClipboard(HWND owner, const CapturedBitmap& bmp) {
    if (bmp.width <= 0 || bmp.height <= 0 || bmp.bgra.empty()) return false;
    if (!OpenClipboardRetry(owner)) return false;
    EmptyClipboard();

    bool ok = false;

    // 1. CF_DIB (bottom-up 32bpp BI_RGB)
    const size_t rowBytes = static_cast<size_t>(bmp.width) * 4u;
    const size_t imgBytes = rowBytes * static_cast<size_t>(bmp.height);
    if (HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + imgBytes)) {
        if (auto* ptr = static_cast<uint8_t*>(GlobalLock(hDib))) {
            BITMAPINFOHEADER bih{};
            bih.biSize = sizeof(BITMAPINFOHEADER);
            bih.biWidth = bmp.width;
            bih.biHeight = bmp.height;  // positive = bottom-up
            bih.biPlanes = 1;
            bih.biBitCount = 32;
            bih.biCompression = BI_RGB;
            bih.biSizeImage = static_cast<DWORD>(imgBytes);
            std::memcpy(ptr, &bih, sizeof(bih));
            uint8_t* dst = ptr + sizeof(bih);
            for (int y = 0; y < bmp.height; y++) {
                const uint8_t* srcRow = bmp.bgra.data() + static_cast<size_t>(bmp.height - 1 - y) * rowBytes;
                std::memcpy(dst + static_cast<size_t>(y) * rowBytes, srcRow, rowBytes);
            }
            GlobalUnlock(hDib);
            if (SetClipboardData(CF_DIB, hDib)) {
                ok = true;
            } else {
                GlobalFree(hDib);
            }
        } else {
            GlobalFree(hDib);
        }
    }

    // 2. Registered "PNG" format for apps that prefer lossless PNG
    ComPtr<IStream> memStream;
    if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, FALSE, &memStream)) && memStream) {
        if (EncodePngToStream(bmp, memStream.Get())) {
            HGLOBAL hPng = nullptr;
            if (SUCCEEDED(GetHGlobalFromStream(memStream.Get(), &hPng)) && hPng) {
                const UINT pngFmt = RegisterClipboardFormatW(L"PNG");
                if (pngFmt && SetClipboardData(pngFmt, hPng)) {
                    ok = true;
                } else {
                    GlobalFree(hPng);
                }
            }
        } else {
            HGLOBAL hPng = nullptr;
            if (SUCCEEDED(GetHGlobalFromStream(memStream.Get(), &hPng)) && hPng) {
                GlobalFree(hPng);
            }
        }
    }

    CloseClipboard();
    return ok;
}

bool CopyFilePathToClipboard(HWND owner, const std::wstring& path) {
    if (path.empty()) return false;
    if (!OpenClipboardRetry(owner)) return false;
    EmptyClipboard();

    const size_t chars = path.size() + 2;  // double null terminator
    const size_t total = sizeof(DROPFILES) + chars * sizeof(wchar_t);
    bool ok = false;
    if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, total)) {
        if (auto* df = static_cast<DROPFILES*>(GlobalLock(hMem))) {
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<uint8_t*>(df) + sizeof(DROPFILES));
            std::memcpy(dst, path.c_str(), path.size() * sizeof(wchar_t));
            GlobalUnlock(hMem);
            if (SetClipboardData(CF_HDROP, hMem)) {
                ok = true;
            } else {
                GlobalFree(hMem);
            }
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring MakeDefaultScreenshotPath() {
    return BuildTimestampedPath(FOLDERID_Pictures, L"Screenshots", L"Screenshot", L".png");
}

std::wstring MakeDefaultVideoPath() {
    return BuildTimestampedPath(FOLDERID_Videos, L"Captures", L"Recording", L".mp4");
}

std::wstring FormatTimestampMmSs(uint64_t ms) {
    const uint64_t totalSec = ms / 1000ULL;
    const uint64_t hrs = totalSec / 3600ULL;
    const uint64_t mins = (totalSec % 3600ULL) / 60ULL;
    const uint64_t secs = totalSec % 60ULL;
    WCHAR buf[32]{};
    if (hrs > 0) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%llu:%02llu:%02llu",
                      static_cast<unsigned long long>(hrs),
                      static_cast<unsigned long long>(mins),
                      static_cast<unsigned long long>(secs));
    } else {
        std::swprintf(buf, ARRAYSIZE(buf), L"%02llu:%02llu",
                      static_cast<unsigned long long>(mins),
                      static_cast<unsigned long long>(secs));
    }
    return buf;
}

std::wstring FormatFileSizeLabel(uint64_t bytes) {
    WCHAR buf[48]{};
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.2f GB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.1f MB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.0f KB",
                      static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, ARRAYSIZE(buf), L"%llu B",
                      static_cast<unsigned long long>(bytes));
    }
    return buf;
}

std::vector<WindowTargetInfo> EnumCaptureWindows(const std::vector<HWND>& excludeHwnds) {
    EnumCtx ctx{};
    ctx.exclude = &excludeHwnds;
    EnumWindows(EnumWinProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.out;
}

void OpenInMacFinder(const std::wstring& filePath) {
    if (filePath.empty()) return;
    WCHAR mod[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    std::wstring finderPath;
    if (n > 0 && n < ARRAYSIZE(mod)) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            slash[1] = L'\0';
            std::wstring candidate = std::wstring(mod) + L"MacFinder.exe";
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                finderPath = std::move(candidate);
            }
        }
    }
    std::wstring args = L"/select,\"" + filePath + L"\"";
    if (!finderPath.empty()) {
        HINSTANCE hi = ShellExecuteW(nullptr, L"open", finderPath.c_str(), args.c_str(),
                                     nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<intptr_t>(hi) > 32) return;
    }
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

void LaunchDefaultViewer(const std::wstring& filePath) {
    if (filePath.empty()) return;
    ShellExecuteW(nullptr, L"open", filePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace macsnip
