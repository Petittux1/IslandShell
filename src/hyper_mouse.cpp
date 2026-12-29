#include "hyper_mouse.h"

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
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
constexpr DWORD kWdaExcludeFromCapture = 0x00000011u;

constexpr double kReportGapSec = 0.030;   // bridge 125 Hz mouse reports on 180+ Hz screens
constexpr double kIdleSleepSec = 0.040;   // quickly drop back to blocking wait when mouse slows/stops
constexpr size_t kMaxTrailPoints = 512;
constexpr int kMaxCopies = 24;
constexpr int kMaxBoxPx = 1024;

inline uint32_t ScalePremul(uint32_t px, uint32_t a256) {
    uint32_t rb = ((px & 0x00FF00FFu) * a256 >> 8) & 0x00FF00FFu;
    uint32_t ag = (((px >> 8) & 0x00FF00FFu) * a256) & 0xFF00FF00u;
    return rb | ag;
}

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
    float x = 0.0f;
    float y = 0.0f;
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
            for (uint32_t& px : out.pbgra) {
                uint32_t a = (px >> 24) & 0xFF;
                uint32_t r = ((px >> 16) & 0xFF) * a / 255;
                uint32_t g = ((px >> 8) & 0xFF) * a / 255;
                uint32_t b = (px & 0xFF) * a / 255;
                px = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    } else if (hasMask) {
        bmi.bmiHeader.biHeight = -(h * 2);
        std::vector<uint32_t> full(static_cast<size_t>(w) * h * 2, 0);
        GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(h * 2), full.data(), &bmi, DIB_RGB_COLORS);
        for (int i = 0; i < w * h; i++) {
            bool andBit = (full[i] & 0x00FFFFFFu) != 0;
            bool xorBit = (full[w * h + i] & 0x00FFFFFFu) != 0;
            if (!andBit && xorBit) out.pbgra[i] = 0xFFFFFFFFu;
            else if (!andBit && !xorBit) out.pbgra[i] = 0xFF000000u;
            else if (andBit && xorBit) out.pbgra[i] = 0xC0FFFFFFu;
            else out.pbgra[i] = 0;
        }
    }

    ReleaseDC(nullptr, hdc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);

    // Tight-crop transparent border so each trail copy blits only visible cursor pixels
    int minX = out.w, minY = out.h, maxX = -1, maxY = -1;
    for (int y = 0; y < out.h; y++) {
        for (int x = 0; x < out.w; x++) {
            if ((out.pbgra[static_cast<size_t>(y) * out.w + x] >> 24) != 0) {
                if (x < minX) minX = x;
                if (y < minY) minY = y;
                if (x > maxX) maxX = x;
                if (y > maxY) maxY = y;
            }
        }
    }
    if (maxX >= minX && maxY >= minY) {
        const int cw = maxX - minX + 1;
        const int ch = maxY - minY + 1;
        if (cw < out.w || ch < out.h) {
            std::vector<uint32_t> cropped(static_cast<size_t>(cw) * ch, 0);
            for (int y = 0; y < ch; y++) {
                std::memcpy(cropped.data() + static_cast<size_t>(y) * cw,
                            out.pbgra.data() + static_cast<size_t>(minY + y) * out.w + minX,
                            static_cast<size_t>(cw) * 4);
            }
            out.pbgra.swap(cropped);
            out.w = cw;
            out.h = ch;
            out.hotX -= minX;
            out.hotY -= minY;
        }
    }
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

UINT QueryPointDpi(POINT pt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy = 96;
    if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return dx;
    }
    return 96;
}

bool IsFullscreenGameActive() {
    QUERY_USER_NOTIFICATION_STATE qns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&qns)) &&
        (qns == QUNS_RUNNING_D3D_FULL_SCREEN || qns == QUNS_BUSY)) {
        return true;
    }

    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;

    WCHAR cls[64]{};
    if (!GetClassNameW(fg, cls, ARRAYSIZE(cls))) return false;
    if (_wcsicmp(cls, L"Progman") == 0 ||
        _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
        _wcsicmp(cls, L"IslandWindow") == 0 ||
        wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return false;
    }
    if (_wcsicmp(cls, L"RiotWindowClass") == 0) return true;

    const LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    const bool isBorderless = !hasCaption || (style & WS_POPUP) != 0;
    if (!isBorderless || (hasCaption && IsZoomed(fg))) return false;

    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!mon || !GetMonitorInfoW(mon, &mi)) return false;
    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    return wr.left <= mi.rcMonitor.left + 2 &&
           wr.top <= mi.rcMonitor.top + 2 &&
           wr.right >= mi.rcMonitor.right - 2 &&
           wr.bottom >= mi.rcMonitor.bottom - 2;
}

struct HmState {
    HmConfig cfg;
    UINT reloadMsg = 0;
    HWND overlay = nullptr;
    bool overlayVisible = false;
    bool woken = false;
    bool hasLastPt = false;
    POINT lastPt{};
    double prevFrameSec = 0.0;
    double sinceMoveSec = 0.0;
    float fade = 0.0f;
    HMONITOR cachedMon = nullptr;
    UINT cachedDpi = 96;
    double lastFsCheckSec = 0.0;
    bool pausedFullscreen = false;

    std::vector<TrailSample> trail;  // oldest -> newest, pre-reserved to kMaxTrailPoints
    std::unordered_map<HCURSOR, CachedCursorBmp> cursorCache;
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ oldBmp = nullptr;
    uint32_t* dibBits = nullptr;
    int dibW = 0;
    int dibH = 0;

    HmState() { trail.reserve(kMaxTrailPoints); }

    void ResetTrail() {
        trail.clear();
        hasLastPt = false;
        sinceMoveSec = 0.0;
        fade = 0.0f;
        prevFrameSec = 0.0;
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

    UINT GetCachedDpi(POINT pt) {
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        if (mon != cachedMon) {
            cachedMon = mon;
            cachedDpi = QueryPointDpi(pt);
        }
        return cachedDpi ? cachedDpi : 96;
    }

    void StepAndRenderFrame(double nowSec) {
        if (!overlay) return;

        // Never compete with DWM during left-button window drags
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
            HideOverlay();
            ResetTrail();
            woken = false;  // Raw Input wakes us again on the next movement
            return;
        }

        // Pause over exclusive & borderless fullscreen games (checked immediately on wake or every 350 ms)
        if (prevFrameSec == 0.0 || nowSec - lastFsCheckSec >= 0.35) {
            lastFsCheckSec = nowSec;
            cachedMon = nullptr;  // re-read the DPI: scaling can change on the same monitor
            pausedFullscreen = IsFullscreenGameActive();
        }
        if (pausedFullscreen) {
            HideOverlay();
            ResetTrail();
            woken = false;
            return;
        }

        const double windowSec = std::max(0.010, cfg.lengthMs / 1000.0);
        const double dt = (prevFrameSec > 0.0)
            ? std::clamp(nowSec - prevFrameSec, 0.001, 0.050)
            : (1.0 / 60.0);
        prevFrameSec = nowSec;

        POINT pt{};
        if (!GetCursorPos(&pt)) {
            HideOverlay();
            return;
        }

        sinceMoveSec += dt;
        if (!hasLastPt) {
            lastPt = pt;
            hasLastPt = true;
            sinceMoveSec = 0.0;
        } else if (pt.x != lastPt.x || pt.y != lastPt.y) {
            const float distPx = std::hypot(static_cast<float>(pt.x - lastPt.x),
                                            static_cast<float>(pt.y - lastPt.y));
            const double moveDt = std::max(sinceMoveSec, 0.001);
            const float speedPxPerSec = static_cast<float>(distPx / moveDt);
            const float threshPxPerSec = (static_cast<float>(cfg.speedCmS) / 2.54f) *
                                         static_cast<float>(GetCachedDpi(pt));
            if (speedPxPerSec >= threshPxPerSec) {
                fade = 1.0f;
            } else {
                fade = std::max(0.0f, fade - static_cast<float>(dt / windowSec));
            }
            lastPt = pt;
            sinceMoveSec = 0.0;
        } else if (sinceMoveSec >= kReportGapSec) {
            fade = std::max(0.0f, fade - static_cast<float>(dt / windowSec));
        }

        if (trail.size() >= kMaxTrailPoints) {
            trail.erase(trail.begin());
        }
        trail.push_back({nowSec, static_cast<float>(pt.x), static_cast<float>(pt.y)});

        // Prune samples older than trail window (keep at least newest sample)
        size_t keepFrom = 0;
        while (keepFrom + 1 < trail.size() && (nowSec - trail[keepFrom].tSec) > windowSec) {
            keepFrom++;
        }
        if (keepFrom > 0) {
            trail.erase(trail.begin(), trail.begin() + static_cast<ptrdiff_t>(keepFrom));
        }

        if (fade <= 0.01f || trail.size() < 2) {
            HideOverlay();
            if (fade <= 0.0f && sinceMoveSec >= kIdleSleepSec) {
                ResetTrail();
                woken = false;
            }
            return;
        }

        // Compute total arc length (walk newest -> oldest)
        float totalArc = 0.0f;
        for (size_t i = trail.size() - 1; i > 0; i--) {
            totalArc += std::hypot(trail[i].x - trail[i - 1].x,
                                   trail[i].y - trail[i - 1].y);
        }
        if (totalArc < 2.0f) {
            HideOverlay();
            if (fade <= 0.0f && sinceMoveSec >= kIdleSleepSec) {
                ResetTrail();
                woken = false;
            }
            return;
        }

        const CachedCursorBmp* cur = GetCurrentCursorBmp();
        if (!cur || cur->pbgra.empty()) {
            HideOverlay();
            return;
        }

        // Generate dense polyline ghost copies along the recent path (newest -> oldest)
        struct Ghost { int x; int y; float alpha; };
        std::vector<Ghost> ghosts;
        ghosts.reserve(kMaxCopies);

        const float stepPx = std::max(2.5f, totalArc / 36.0f);
        float walked = 0.0f;
        float nextSample = 1.5f;  // keep immediate real pointer crisp

        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        bool haveBox = false;
        const float maxOpacity = cfg.opacityPct / 100.0f;

        for (size_t i = trail.size() - 1; i > 0 && static_cast<int>(ghosts.size()) < kMaxCopies; i--) {
            const auto& a = trail[i];
            const auto& b = trail[i - 1];
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float segLen = std::hypot(dx, dy);
            if (segLen < 0.01f) continue;

            while (nextSample <= walked + segLen && static_cast<int>(ghosts.size()) < kMaxCopies) {
                const float frac = (nextSample - walked) / segLen;
                const float gx = a.x + dx * frac;
                const float gy = a.y + dy * frac;
                const int px = static_cast<int>(std::lround(gx)) - cur->hotX;
                const int py = static_cast<int>(std::lround(gy)) - cur->hotY;

                const int candMinX = haveBox ? std::min(minX, px) : px;
                const int candMinY = haveBox ? std::min(minY, py) : py;
                const int candMaxX = haveBox ? std::max(maxX, px + cur->w) : (px + cur->w);
                const int candMaxY = haveBox ? std::max(maxY, py + cur->h) : (py + cur->h);
                if (candMaxX - candMinX > kMaxBoxPx || candMaxY - candMinY > kMaxBoxPx) {
                    goto done_ghosts;  // drop farthest ghosts cleanly
                }

                const float u = std::clamp(nextSample / std::max(totalArc, 1.0f), 0.0f, 1.0f);
                const float inv = 1.0f - u;
                const float alpha = inv * inv * fade * maxOpacity;
                if (alpha > 0.012f) {
                    ghosts.push_back({px, py, alpha});
                    minX = candMinX;
                    minY = candMinY;
                    maxX = candMaxX;
                    maxY = candMaxY;
                    haveBox = true;
                }
                nextSample += stepPx;
            }
            walked += segLen;
        }
    done_ghosts:
        if (ghosts.empty() || !haveBox) {
            HideOverlay();
            return;
        }

        const int bw = std::clamp(maxX - minX, 1, kMaxBoxPx);
        const int bh = std::clamp(maxY - minY, 1, kMaxBoxPx);
        if (!EnsureDib(bw, bh)) return;

        for (int y = 0; y < bh; y++) {
            std::memset(dibBits + static_cast<size_t>(y) * dibW, 0, static_cast<size_t>(bw) * 4);
        }

        // Composite ghosts oldest -> newest (zero-division 2-channel premultiplied alpha-over)
        for (int gi = static_cast<int>(ghosts.size()) - 1; gi >= 0; gi--) {
            const auto& g = ghosts[gi];
            const int ox = g.x - minX;
            const int oy = g.y - minY;
            const uint32_t alpha8 = static_cast<uint32_t>(std::clamp(g.alpha, 0.0f, 1.0f) * 255.0f);
            if (alpha8 == 0) continue;
            const uint32_t a256 = alpha8 + (alpha8 >> 7);
            for (int sy = 0; sy < cur->h; sy++) {
                const int dy = oy + sy;
                if (dy < 0 || dy >= bh) continue;
                const uint32_t* srcRow = cur->pbgra.data() + static_cast<size_t>(sy) * cur->w;
                uint32_t* dstRow = dibBits + static_cast<size_t>(dy) * dibW;
                for (int sx = 0; sx < cur->w; sx++) {
                    const uint32_t sp = srcRow[sx];
                    if (sp == 0) continue;
                    const int dx = ox + sx;
                    if (dx < 0 || dx >= bw) continue;
                    const uint32_t s = ScalePremul(sp, a256);
                    uint32_t& dp = dstRow[dx];
                    dp = s + ScalePremul(dp, 256u - (s >> 24));
                }
            }
        }

        POINT ptDst{minX, minY};
        SIZE sz{bw, bh};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(overlay, nullptr, &ptDst, &sz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        if (!overlayVisible) {
            SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            overlayVisible = true;
        }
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
        g_hm->woken = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int RunHyperMouseProcess() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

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

    HWND hInput = CreateWindowExW(0, kInputClass, L"", WS_OVERLAPPED, 0, 0, 0, 0,
                                  HWND_MESSAGE, nullptr, hInst, nullptr);
    state.overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, hInst, nullptr);
    if (state.overlay) {
        // Keep cursor blur trails out of HyperGlass desktop capture.
        SetWindowDisplayAffinity(state.overlay, kWdaExcludeFromCapture);
    }

    // Raw Input is only needed while idle (to wake up); while animating we poll at
    // vsync, so unregister to avoid one WM_INPUT per mouse report (1-8 kHz).
    bool rawOn = false;
    auto setRaw = [&](bool on) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01;  // Generic Desktop
        rid.usUsage = 0x02;      // Mouse
        rid.dwFlags = on ? RIDEV_INPUTSINK : RIDEV_REMOVE;
        rid.hwndTarget = on ? hInput : nullptr;  // must be null with RIDEV_REMOVE
        return RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
    };

    bool running = true;
    while (running) {
        if (state.pausedFullscreen) {
            if (hInput && rawOn) {
                if (setRaw(false)) rawOn = false;
            }
            state.woken = false;
            DWORD wr = MsgWaitForMultipleObjects(1, &hStop, FALSE, 500, QS_ALLINPUT);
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
            state.pausedFullscreen = IsFullscreenGameActive();
            state.lastFsCheckSec = QpcSec();
            continue;
        }

        // Invariant: raw input is on whenever we are about to block (woken == false),
        // so every path that clears `woken` re-registers here. If (re)registering
        // fails, keep polling (woken = true) rather than block forever.
        if (hInput && rawOn == state.woken) {
            if (setRaw(!state.woken)) rawOn = !state.woken;
            else if (!state.woken) state.woken = true;
        }
        // Sleep in kernel wait when idle -> 0.000% CPU usage
        DWORD timeout = state.woken ? 0 : INFINITE;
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

        if (state.woken) {
            if (FAILED(DwmFlush())) Sleep(8);
            state.StepAndRenderFrame(QpcSec());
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
            if (HWND hIn = FindWindowExW(HWND_MESSAGE, nullptr, kInputClass, nullptr)) {
                PostMessageW(hIn, reloadMsg, 0, 0);
            }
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
    } else if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = L"open";
        sei.lpFile = selfPath;
        sei.lpParameters = L"--hypermouse";
        sei.nShow = SW_HIDE;
        ShellExecuteExW(&sei);
    }
}

}  // namespace hypermouse
