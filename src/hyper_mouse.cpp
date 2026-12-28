#include "hyper_mouse.h"

#include <windows.h>
#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace hypermouse {
namespace {

constexpr PCWSTR kMutexName = L"Local\\MacIslandDock_HyperMouse";
constexpr PCWSTR kStopEventName = L"Local\\MacIslandDock_StopHyperMouse";
constexpr PCWSTR kReloadMsgName = L"MacIslandDock_HyperMouseReload";
constexpr PCWSTR kRegSettings = L"Software\\MacIslandDock\\Settings";
constexpr PCWSTR kOverlayClass = L"MacIslandDock_HyperMouseOverlay";
constexpr PCWSTR kInputClass = L"MacIslandDock_HyperMouseInput";

int ReadRegInt(PCWSTR name, int fallback, int lo, int hi) {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegSettings, name,
                     RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return std::clamp(static_cast<int>(val), lo, hi);
    }
    return fallback;
}

struct HmConfig {
    int opacityPct = 45;   // 15..90
    int lengthMs = 35;     // 15..80
    int speedCmS = 35;     // 10..120
};

HmConfig LoadConfig() {
    HmConfig c;
    c.opacityPct = ReadRegInt(L"hypermouse.opacity", 45, 15, 90);
    c.lengthMs = ReadRegInt(L"hypermouse.lengthMs", 35, 15, 80);
    c.speedCmS = ReadRegInt(L"hypermouse.speedCmS", 35, 10, 120);
    return c;
}

struct TrailSample {
    double tSec = 0.0;
    int x = 0;
    int y = 0;
};

struct CachedCursorBmp {
    int w = 0;
    int h = 0;
    int hotX = 0;
    int hotY = 0;
    std::vector<uint32_t> pbgra;  // premultiplied BGRA
};

bool ExtractCursorBitmap(HCURSOR hCur, CachedCursorBmp& out) {
    out = {};
    if (!hCur) return false;
    ICONINFO ii{};
    if (!GetIconInfo(hCur, &ii)) return false;

    BITMAP bmColor{};
    BITMAP bmMask{};
    bool hasColor = (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bmColor), &bmColor));
    bool hasMask = (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof(bmMask), &bmMask));
    int w = hasColor ? bmColor.bmWidth : (hasMask ? bmMask.bmWidth : 0);
    int h = hasColor ? bmColor.bmHeight : (hasMask ? bmMask.bmHeight / 2 : 0);
    if (w <= 0 || h <= 0 || w > 256 || h > 256) {
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return false;
    }

    out.w = w;
    out.h = h;
    out.hotX = static_cast<int>(ii.xHotspot);
    out.hotY = static_cast<int>(ii.yHotspot);
    out.pbgra.assign(static_cast<size_t>(w) * h, 0);

    HDC hdc = GetDC(nullptr);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    if (hasColor) {
        GetDIBits(hdc, ii.hbmColor, 0, static_cast<UINT>(h), out.pbgra.data(), &bmi, DIB_RGB_COLORS);
        bool anyAlpha = false;
        for (uint32_t px : out.pbgra) {
            if ((px >> 24) != 0) { anyAlpha = true; break; }
        }
        if (!anyAlpha && hasMask) {
            std::vector<uint32_t> maskPx(static_cast<size_t>(w) * h, 0);
            GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(h), maskPx.data(), &bmi, DIB_RGB_COLORS);
            for (size_t i = 0; i < out.pbgra.size(); i++) {
                bool transparent = (maskPx[i] & 0x00FFFFFFu) != 0;
                if (transparent) out.pbgra[i] = 0;
                else out.pbgra[i] |= 0xFF000000u;
            }
        } else if (anyAlpha) {
            // Premultiply RGB if straight alpha
            for (uint32_t& px : out.pbgra) {
                uint32_t a = (px >> 24) & 0xFF;
                uint32_t r = ((px >> 16) & 0xFF) * a / 255;
                uint32_t g = ((px >> 8) & 0xFF) * a / 255;
                uint32_t b = (px & 0xFF) * a / 255;
                px = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    } else if (hasMask) {
        // Monochrome cursor (e.g. I-beam): top half AND mask, bottom half XOR mask
        bmi.bmiHeader.biHeight = -(h * 2);
        std::vector<uint32_t> full(static_cast<size_t>(w) * h * 2, 0);
        GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(h * 2), full.data(), &bmi, DIB_RGB_COLORS);
        for (int i = 0; i < w * h; i++) {
            bool andBit = (full[i] & 0x00FFFFFFu) != 0;
            bool xorBit = (full[w * h + i] & 0x00FFFFFFu) != 0;
            if (!andBit && xorBit) out.pbgra[i] = 0xFFFFFFFFu;       // white
            else if (!andBit && !xorBit) out.pbgra[i] = 0xFF000000u; // black
            else if (andBit && xorBit) out.pbgra[i] = 0xC0FFFFFFu;   // invert hint
            else out.pbgra[i] = 0;
        }
    }

    ReleaseDC(nullptr, hdc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return true;
}

double QpcSec() {
    static double inv = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? 1.0 / static_cast<double>(f.QuadPart) : 0.0;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * inv;
}

struct HmState {
    HmConfig cfg;
    UINT reloadMsg = 0;
    HWND overlay = nullptr;
    bool overlayVisible = false;
    bool active = false;
    double lastMoveSec = 0.0;
    TrailSample ring[16]{};
    int ringCount = 0;
    int ringHead = 0;
    std::unordered_map<HCURSOR, CachedCursorBmp> cursorCache;
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ oldBmp = nullptr;
    uint32_t* dibBits = nullptr;
    int dibW = 0;
    int dibH = 0;

    void PushSample(double t, int x, int y) {
        ring[ringHead] = {t, x, y};
        ringHead = (ringHead + 1) % 16;
        if (ringCount < 16) ringCount++;
    }

    TrailSample GetSampleBack(int ago) const {
        int idx = (ringHead - 1 - ago + 16) % 16;
        return ring[idx];
    }

    float ComputeSpeedCmS() const {
        if (ringCount < 2) return 0.0f;
        TrailSample cur = GetSampleBack(0);
        TrailSample prev = GetSampleBack(std::min(ringCount - 1, 2));
        double dt = cur.tSec - prev.tSec;
        if (dt <= 0.0005 || dt > 0.25) return 0.0f;
        float distPx = std::hypot(static_cast<float>(cur.x - prev.x), static_cast<float>(cur.y - prev.y));
        POINT pt{cur.x, cur.y};
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
        float pxPerCm = (dx > 0 ? static_cast<float>(dx) : 96.0f) / 2.54f;
        return static_cast<float>((distPx / pxPerCm) / dt);
    }

    const CachedCursorBmp* GetCurrentCursorBmp() {
        CURSORINFO ci{sizeof(ci)};
        if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return nullptr;
        auto it = cursorCache.find(ci.hCursor);
        if (it != cursorCache.end()) return &it->second;
        if (cursorCache.size() >= 32) cursorCache.clear();
        CachedCursorBmp bmp;
        if (!ExtractCursorBitmap(ci.hCursor, bmp)) return nullptr;
        auto [ins, _] = cursorCache.emplace(ci.hCursor, std::move(bmp));
        return &ins->second;
    }

    bool EnsureDib(int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (dib && w <= dibW && h <= dibH) return true;
        if (memDc && oldBmp) SelectObject(memDc, oldBmp);
        if (dib) { DeleteObject(dib); dib = nullptr; dibBits = nullptr; }
        if (!memDc) memDc = CreateCompatibleDC(nullptr);
        dibW = std::max(w, 128);
        dibH = std::max(h, 128);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = dibW;
        bmi.bmiHeader.biHeight = -dibH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) return false;
        dibBits = static_cast<uint32_t*>(bits);
        oldBmp = SelectObject(memDc, dib);
        return true;
    }

    void HideOverlay() {
        if (overlayVisible && overlay) {
            ShowWindow(overlay, SW_HIDE);
            overlayVisible = false;
        }
    }

    void RenderTrail(double nowSec) {
        if (!overlay || ringCount < 2) {
            HideOverlay();
            return;
        }
        const double windowSec = cfg.lengthMs / 1000.0;
        const CachedCursorBmp* cur = GetCurrentCursorBmp();
        if (!cur || cur->pbgra.empty()) {
            HideOverlay();
            return;
        }

        // Collect recent samples within trail window
        struct Ghost { int x; int y; float alpha; };
        std::vector<Ghost> ghosts;
        ghosts.reserve(8);
        TrailSample newest = GetSampleBack(0);
        for (int i = 1; i < ringCount; i++) {
            TrailSample s = GetSampleBack(i);
            double age = nowSec - s.tSec;
            if (age > windowSec) break;
            if (s.x == newest.x && s.y == newest.y) continue;
            float fade = 1.0f - static_cast<float>(age / windowSec);
            float a = fade * fade * (cfg.opacityPct / 100.0f);
            if (a > 0.02f) {
                ghosts.push_back({s.x - cur->hotX, s.y - cur->hotY, a});
                if (ghosts.size() >= 8) break;
            }
        }
        if (ghosts.empty()) {
            HideOverlay();
            return;
        }

        int minX = ghosts[0].x, minY = ghosts[0].y;
        int maxX = ghosts[0].x + cur->w, maxY = ghosts[0].y + cur->h;
        for (const auto& g : ghosts) {
            minX = std::min(minX, g.x);
            minY = std::min(minY, g.y);
            maxX = std::max(maxX, g.x + cur->w);
            maxY = std::max(maxY, g.y + cur->h);
        }
        int bw = std::clamp(maxX - minX, 1, 1024);
        int bh = std::clamp(maxY - minY, 1, 1024);
        if (!EnsureDib(bw, bh)) return;

        // Clear tight bounding box only
        for (int y = 0; y < bh; y++) {
            std::memset(dibBits + static_cast<size_t>(y) * dibW, 0, static_cast<size_t>(bw) * 4);
        }

        // Composite ghosts oldest -> newest
        for (int gi = static_cast<int>(ghosts.size()) - 1; gi >= 0; gi--) {
            const auto& g = ghosts[gi];
            const int ox = g.x - minX;
            const int oy = g.y - minY;
            const uint32_t alpha255 = static_cast<uint32_t>(std::clamp(g.alpha, 0.0f, 1.0f) * 255.0f);
            for (int sy = 0; sy < cur->h; sy++) {
                int dy = oy + sy;
                if (dy < 0 || dy >= bh) continue;
                for (int sx = 0; sx < cur->w; sx++) {
                    int dx = ox + sx;
                    if (dx < 0 || dx >= bw) continue;
                    uint32_t sp = cur->pbgra[static_cast<size_t>(sy) * cur->w + sx];
                    uint32_t sa = (sp >> 24) * alpha255 / 255;
                    if (sa == 0) continue;
                    uint32_t sr = ((sp >> 16) & 0xFF) * alpha255 / 255;
                    uint32_t sg = ((sp >> 8) & 0xFF) * alpha255 / 255;
                    uint32_t sb = (sp & 0xFF) * alpha255 / 255;

                    uint32_t& dp = dibBits[static_cast<size_t>(dy) * dibW + dx];
                    uint32_t invA = 255 - sa;
                    uint32_t da = sa + (((dp >> 24) & 0xFF) * invA / 255);
                    uint32_t dr = std::min<uint32_t>(255, sr + (((dp >> 16) & 0xFF) * invA / 255));
                    uint32_t dg = std::min<uint32_t>(255, sg + (((dp >> 8) & 0xFF) * invA / 255));
                    uint32_t db = std::min<uint32_t>(255, sb + ((dp & 0xFF) * invA / 255));
                    dp = (da << 24) | (dr << 16) | (dg << 8) | db;
                }
            }
        }

        POINT ptDst{minX, minY};
        SIZE sz{bw, bh};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!overlayVisible) {
            ShowWindow(overlay, SW_SHOWNA);
            overlayVisible = true;
        }
        UpdateLayeredWindow(overlay, nullptr, &ptDst, &sz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
    }

    ~HmState() {
        if (memDc && oldBmp) SelectObject(memDc, oldBmp);
        if (dib) DeleteObject(dib);
        if (memDc) DeleteDC(memDc);
        if (overlay && IsWindow(overlay)) DestroyWindow(overlay);
    }
};

HmState* g_hm = nullptr;

LRESULT CALLBACK InputWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_hm && msg == g_hm->reloadMsg && g_hm->reloadMsg != 0) {
        g_hm->cfg = LoadConfig();
        return 0;
    }
    if (g_hm && msg == WM_INPUT) {
        POINT pt{};
        if (GetCursorPos(&pt)) {
            double now = QpcSec();
            g_hm->PushSample(now, pt.x, pt.y);
            if (g_hm->ComputeSpeedCmS() >= static_cast<float>(g_hm->cfg.speedCmS)) {
                g_hm->active = true;
                g_hm->lastMoveSec = now;
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int RunHyperMouseProcess() {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!hMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    HANDLE hStop = CreateEventW(nullptr, TRUE, FALSE, kStopEventName);
    if (!hStop) {
        CloseHandle(hMutex);
        return 1;
    }
    ResetEvent(hStop);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wcIn{sizeof(wcIn)};
    wcIn.lpfnWndProc = InputWndProc;
    wcIn.hInstance = hInst;
    wcIn.lpszClassName = kInputClass;
    RegisterClassExW(&wcIn);

    WNDCLASSEXW wcOv{sizeof(wcOv)};
    wcOv.lpfnWndProc = DefWindowProcW;
    wcOv.hInstance = hInst;
    wcOv.lpszClassName = kOverlayClass;
    RegisterClassExW(&wcOv);

    HmState state;
    state.cfg = LoadConfig();
    state.reloadMsg = RegisterWindowMessageW(kReloadMsgName);
    g_hm = &state;

    HWND hInput = CreateWindowExW(0, kInputClass, L"", WS_OVERLAPPED, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, nullptr);
    state.overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hInst, nullptr);

    if (hInput) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01;  // Generic Desktop
        rid.usUsage = 0x02;      // Mouse
        rid.dwFlags = RIDEV_INPUTSINK;
        rid.hwndTarget = hInput;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
    }

    bool running = true;
    while (running) {
        // Sleep in kernel wait when idle -> 0.000% CPU usage
        DWORD timeout = state.active ? 0 : INFINITE;
        DWORD wr = MsgWaitForMultipleObjects(1, &hStop, FALSE, timeout, QS_ALLINPUT);
        if (wr == WAIT_OBJECT_0) {
            break;
        }
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        if (state.active) {
            double now = QpcSec();
            if (now - state.lastMoveSec > 0.100) {
                state.HideOverlay();
                state.active = false;
                state.ringCount = 0;
            } else {
                state.RenderTrail(now);
                if (FAILED(DwmFlush())) Sleep(16);
            }
        }
    }

    state.HideOverlay();
    if (hInput && IsWindow(hInput)) DestroyWindow(hInput);
    g_hm = nullptr;
    CloseHandle(hStop);
    CloseHandle(hMutex);
    return 0;
}

void StopHyperMouseProcess() {
    if (HANDLE hStop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEventName)) {
        SetEvent(hStop);
        CloseHandle(hStop);
    }
}

void SyncHyperMouseProcess() {
    const int enabled = ReadRegInt(L"hypermouse.enabled", 0, 0, 1);
    if (!enabled) {
        StopHyperMouseProcess();
        return;
    }

    HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, kMutexName);
    if (existing) {
        CloseHandle(existing);
        UINT reloadMsg = RegisterWindowMessageW(kReloadMsgName);
        if (reloadMsg) {
            PostMessageW(HWND_BROADCAST, reloadMsg, 0, 0);
        }
        return;
    }

    WCHAR selfPath[MAX_PATH * 2]{};
    if (!GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath))) return;
    std::wstring cmd = std::wstring(L"\"") + selfPath + L"\" --hypermouse";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(selfPath, cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

}  // namespace hypermouse
