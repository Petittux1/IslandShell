#include "window_animator.h"
#include "windhawk_api.h"
#include "anim_hook/anim_hook_shared.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

std::mutex g_traceMutex;
std::atomic<bool> g_debugTraceEnabled{false};

void TraceAnim(const char* stage, HWND hWnd, int a = 0, int b = 0) {
    if (!g_debugTraceEnabled.load(std::memory_order_relaxed)) return;
    static std::wstring s_path;
    if (s_path.empty()) {
        PWSTR localApp = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            s_path = std::wstring(localApp) + L"\\MacIslandDock\\anim_trace.log";
            CoTaskMemFree(localApp);
        } else {
            return;
        }
    }
    DWORD pid = 0;
    if (hWnd) GetWindowThreadProcessId(hWnd, &pid);
    char cls[64]{};
    if (hWnd && IsWindow(hWnd)) {
        GetClassNameA(hWnd, cls, static_cast<int>(sizeof(cls)));
    }
    DWORD cloaked = 0;
    if (hWnd && IsWindow(hWnd)) {
        DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    }
    std::lock_guard<std::mutex> lock(g_traceMutex);
    HANDLE hFile = CreateFileW(s_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(hFile, &sz) && sz.QuadPart > 32768) {
        CloseHandle(hFile);
        hFile = CreateFileW(s_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return;
    }
    char line[256]{};
    const int n = std::snprintf(line, sizeof(line), "%llu %-14s hwnd=0x%llX pid=%lu cls=%s cloak=%lu a=%d b=%d\r\n",
                                static_cast<unsigned long long>(GetTickCount64()),
                                stage ? stage : "",
                                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hWnd)),
                                static_cast<unsigned long>(pid),
                                cls[0] ? cls : "-",
                                static_cast<unsigned long>(cloaked),
                                a, b);
    if (n > 0) {
        DWORD written = 0;
        WriteFile(hFile, line, static_cast<DWORD>(n), &written, nullptr);
    }
    CloseHandle(hFile);
}

}  // namespace

struct WindowAnimator::CloseReadySignal {
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;

    void Signal() {
        {
            std::lock_guard<std::mutex> lock(m);
            ready = true;
        }
        cv.notify_all();
    }

    void WaitMs(int ms) {
        std::unique_lock<std::mutex> lock(m);
        cv.wait_for(lock, std::chrono::milliseconds(ms), [this]() { return ready; });
    }
};

namespace {

constexpr PCWSTR kGhostClass = L"MacIslandDock_AnimGhost";
constexpr PCWSTR kIpcClass = L"MacIslandDock_AnimHookIpc";

constexpr int kAnimKindOpenScale = 0;
constexpr int kAnimKindOpenPop = 1;
constexpr int kAnimKindOpenGlide3D = 2;
constexpr int kAnimKindOpenSheet3D = 3;
constexpr int kAnimKindOpenBloom = 4;
constexpr int kAnimKindSwitch = 5;
constexpr int kAnimKindMinZoom = 6;
constexpr int kAnimKindMinScale = 7;
constexpr int kAnimKindMinGlide3D = 8;
constexpr int kAnimKindRestoreZoom = 9;
constexpr int kAnimKindRestoreScale = 10;
constexpr int kAnimKindRestoreGlide3D = 11;

constexpr UINT WM_MACANIM_SCHED_IDLE_RELEASE = WM_APP + 313;
constexpr UINT WM_MACANIM_CANCEL_IDLE_RELEASE = WM_APP + 314;
constexpr UINT_PTR kGpuIdleReleaseTimerId = 9102;
constexpr UINT_PTR kGpuIdleTrimTimerId = 9103;
constexpr UINT kGpuIdleTrimMs = 5000;
constexpr UINT kGpuIdleReleaseMs = 45000;

constexpr int kGenieRows = 48;            // Silky C² curvature on 2K/4K displays
constexpr size_t kCloseCacheCapacity = 3; // Trims ~75 MB vs 8 uncompressed BGRA snapshots
constexpr ULONGLONG kCloseCacheMaxAgeMs = 12000;
constexpr int kMaxCapturePixels = 3840 * 2160;
constexpr float kPi = 3.14159265359f;

#ifndef EVENT_SYSTEM_MOVESIZEEND
#define EVENT_SYSTEM_MOVESIZEEND 0x000B
#endif

// D3DCompile typedef (dynamically loaded from d3dcompiler_47.dll)
using PfnD3DCompile = HRESULT(WINAPI*)(
    LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
    const void* pDefines, void* pInclude, LPCSTR pEntrypoint,
    LPCSTR pTarget, UINT Flags1, UINT Flags2,
    ID3DBlob** ppCode, ID3DBlob** ppErrorMsgs);

const char* kSharedHlsl = R"(
cbuffer AnimCB : register(b0) {
    float gProgress;   // 0..1
    float gAlpha;      // global alpha multiplier
    float gWidth;      // ghost width px
    float gHeight;     // ghost height px
    float gWinX;       // window left inside ghost (0..1 UV)
    float gWinY;       // window top inside ghost (0..1 UV)
    float gWinW;       // window width inside ghost (0..1 UV)
    float gWinH;       // window height inside ghost (0..1 UV)
    float gCornerRad;  // corner radius in window px (0 = disable)
    float gSeed;       // per-animation random seed
    float gWinPxW;     // original window width px
    float gWinPxH;     // original window height px
};

struct VSIn {
    float3 pos   : POSITION;
    float2 uv    : TEXCOORD0;
    float  shade : TEXCOORD1;
};
struct PSIn {
    float4 pos   : SV_POSITION;
    float2 uv    : TEXCOORD0;
    float  shade : TEXCOORD1;
};

PSIn VSMain(VSIn v) {
    PSIn o;
    // Perspective-correct clip-space coords (x*w, y*w, 0, w)
    o.pos   = float4(v.pos.x, v.pos.y, 0.0, max(0.05, v.pos.z));
    o.uv    = v.uv;
    o.shade = v.shade;
    return o;
}

Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);

float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float noise2(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float fbm3(float2 p) {
    float v = 0.0;
    float a = 0.52;
    v += a * noise2(p); p *= 2.07; a *= 0.48;
    v += a * noise2(p); p *= 2.03; a *= 0.48;
    v += a * noise2(p);
    return v;
}

float fbm4(float2 p) {
    float v = 0.0;
    float a = 0.50;
    v += a * noise2(p); p *= 2.05; a *= 0.50;
    v += a * noise2(p); p *= 2.03; a *= 0.48;
    v += a * noise2(p); p *= 2.09; a *= 0.46;
    v += a * noise2(p);
    return v;
}

float RoundedMask(float2 uv) {
    if (gCornerRad <= 0.1) return 1.0;
    float2 size = float2(max(1.0, gWinPxW), max(1.0, gWinPxH));
    float2 px = uv * size;
    float2 halfSz = size * 0.5;
    float r = min(gCornerRad, min(halfSz.x, halfSz.y));
    float2 d = abs(px - halfSz) - (halfSz - r);
    float dist = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
    return clamp(0.5 - dist, 0.0, 1.0);
}

float EaseInOutCubicF(float t) {
    t = clamp(t, 0.0, 1.0);
    return (t < 0.5) ? (4.0 * t * t * t) : (1.0 - pow(max(0.0, -2.0 * t + 2.0), 3.0) * 0.5);
}

float4 PSPassthrough(PSIn i) : SV_TARGET {
    float4 c = tex0.Sample(samp0, i.uv);
    float a = c.a * RoundedMask(i.uv) * gAlpha;
    float3 lit = c.rgb * i.shade;
    return float4(lit * a, a);
}

float4 PSBloomIn(PSIn i) : SV_TARGET {
    float p = clamp(gProgress, 0.0, 1.0);
    float2 uv = i.uv;
    float asp = gWinPxH / max(1.0, gWinPxW);
    float2 delta = (uv - 0.5) * float2(1.0, asp);
    float dist = length(delta);
    float n = fbm3(uv * float2(9.0, 9.0 * asp) + gSeed * 2.3) * 0.16;
    float maxR = length(float2(0.5, 0.5 * asp)) + 0.16;
    float front = p * (maxR + 0.14) - 0.04;
    float d = (dist + n) - front;

    // Gentle liquid refraction ripple near the expanding frontier
    float ripple = exp(-d * d * 90.0) * (1.0 - smoothstep(0.75, 1.0, p));
    float2 dir = delta / max(1e-4, dist);
    float2 refrUv = clamp(uv - dir * (ripple * 0.014), 0.0, 1.0);

    float4 c = tex0.Sample(samp0, refrUv);
    float mask = 1.0 - smoothstep(-0.025, 0.045, d);
    float ring = exp(-d * d * 240.0) * smoothstep(0.0, 0.10, p) * (1.0 - smoothstep(0.78, 1.0, p));
    float3 glowCol = float3(0.58, 0.86, 1.0);
    float3 rgb = c.rgb * i.shade + glowCol * (ring * 0.42);
    float cm = RoundedMask(uv);
    float a = clamp(max(mask * c.a, ring * 0.55), 0.0, 1.0) * cm * gAlpha;
    return float4(rgb * a, a);
}

float4 PSDisintegrate(PSIn i) : SV_TARGET {
    float p = EaseInOutCubicF(gProgress);
    float asp = gWinPxH / max(1.0, gWinPxW);
    float2 uv = i.uv;

    // 4-octave organic Perlin dissolve + diagonal sweep
    float n = fbm4(uv * float2(10.5, 10.5 * asp) + float2(gSeed * 3.1, gSeed * 1.7));
    float nFine = noise2(uv * float2(42.0, 42.0 * asp) + gSeed * 7.3);
    float sweep = (1.0 - uv.x) * 0.32 + uv.y * 0.36;
    float thresh = n * 0.46 + nFine * 0.16 + sweep * 0.38;

    float edge = p * 1.18 - 0.04;
    float dissolveDelta = edge - thresh;

    // Subtle upward/rightward lift as pixels erode
    float lift = clamp(dissolveDelta * 0.65 + 0.08, 0.0, 1.0);
    float2 sUv = uv + float2(-lift * 0.014, lift * 0.020 * asp) * smoothstep(-0.08, 0.05, dissolveDelta);

    float4 c = tex0.Sample(samp0, clamp(sUv, 0.0, 1.0));
    float mask = smoothstep(edge - 0.028, edge + 0.018, thresh);

    // Warm-to-cyan luminous erosion edge + delicate sparks
    float glowInner = smoothstep(edge - 0.014, edge + 0.010, thresh);
    float glowOuter = 1.0 - smoothstep(edge + 0.010, edge + 0.095, thresh);
    float glow = glowInner * glowOuter * smoothstep(0.0, 0.05, p) * (1.0 - smoothstep(0.88, 1.0, p));

    float sparkBand = smoothstep(edge - 0.075, edge - 0.010, thresh) * (1.0 - smoothstep(edge - 0.010, edge + 0.012, thresh));
    float spark = step(0.82, hash21(floor(uv * float2(180.0, 180.0 * asp)) + floor(p * 18.0))) * sparkBand;

    float3 glowCol = lerp(float3(0.32, 0.78, 1.0), float3(1.0, 0.96, 0.88), glowOuter);
    float3 rgb = lerp(c.rgb, glowCol, clamp(glow * 0.92, 0.0, 1.0)) + glowCol * (glow * 0.32 + spark * 0.95);

    float cm = RoundedMask(uv);
    float a = clamp(max(max(mask * c.a, glow * 0.82), spark * 0.9), 0.0, 1.0) * cm * gAlpha;
    return float4(rgb * a, a);
}

float4 PSFireBurn(PSIn i) : SV_TARGET {
    float p = clamp(gProgress, 0.0, 1.0);
    float2 winSize = float2(max(1.0, gWinPxW), max(1.0, gWinPxH));
    float2 wuv = (i.uv - float2(gWinX, gWinY)) / float2(max(1e-4, gWinW), max(1e-4, gWinH));
    float asp = winSize.y / winSize.x;

    // Animated rising flame turbulence
    float2 fUv = float2(wuv.x * 7.5, wuv.y * 5.0 * asp + p * 3.8);
    float n1 = fbm4(fUv + float2(gSeed * 1.9, p * 1.4));
    float n2 = fbm3(fUv * 1.8 - float2(p * 0.9, p * 2.6) + gSeed);
    float turb = n1 * 0.65 + n2 * 0.35;

    // Sweep upward from bottom (wuv.y = 1) toward top (wuv.y = 0) with ragged flame tongues
    float front = (1.08 - p * 1.38);
    float edgeDist = (wuv.y + (turb - 0.5) * 0.42) - front;

    float3 outRgb = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    // Intact + charred window region above the flame line
    if (wuv.x >= 0.0 && wuv.x <= 1.0 && wuv.y >= 0.0 && wuv.y <= 1.0) {
        float2 shimmer = float2((n2 - 0.5) * 0.014, -abs(n1 - 0.5) * 0.010) * smoothstep(-0.22, 0.0, edgeDist);
        float4 c = tex0.Sample(samp0, clamp(wuv + shimmer, 0.0, 1.0));
        float charMask = smoothstep(-0.10, -0.008, edgeDist);
        float burnCut = 1.0 - smoothstep(-0.015, 0.025, edgeDist);
        float3 col = lerp(c.rgb, float3(0.08, 0.03, 0.01), charMask * 0.88);
        float cm = RoundedMask(wuv);
        outA = c.a * cm * burnCut;
        outRgb = col * outA;
    }

    // Flame tongues licking upward across the burn line (including into +64 px top padding!)
    float horzBound = smoothstep(-0.06, 0.04, wuv.x) * (1.0 - smoothstep(0.96, 1.06, wuv.x));
    float bandRise = smoothstep(-0.18 + n2 * 0.08, -0.01, edgeDist) * (1.0 - smoothstep(0.01, 0.14 + n1 * 0.10, edgeDist));
    float flame = saturate(bandRise * (0.65 + n2 * 0.85)) * horzBound *
                  smoothstep(0.0, 0.06, p) * (1.0 - smoothstep(0.84, 1.0, p));

    // Fire color ramp: deep red -> vivid orange -> golden yellow -> white-hot core
    float heat = saturate(flame * (0.55 + n1 * 0.75));
    float3 fireCol = lerp(float3(0.65, 0.08, 0.01), float3(1.0, 0.42, 0.04), smoothstep(0.0, 0.38, heat));
    fireCol = lerp(fireCol, float3(1.0, 0.86, 0.25), smoothstep(0.35, 0.72, heat));
    fireCol = lerp(fireCol, float3(1.0, 0.98, 0.88), smoothstep(0.72, 1.0, heat));

    // Rising ember sparks
    float2 emberGrid = float2(wuv.x * 58.0, wuv.y * 58.0 * asp + p * 18.0);
    float emberCell = hash21(floor(emberGrid) + gSeed * 3.7);
    float emberDist = length(frac(emberGrid) - 0.5);
    float emberBand = smoothstep(-0.26, -0.02, edgeDist) * (1.0 - smoothstep(0.02, 0.10, edgeDist)) * horzBound;
    float ember = step(0.92, emberCell) * smoothstep(0.36, 0.08, emberDist) * emberBand * (1.0 - smoothstep(0.85, 1.0, p));

    float fa = saturate(flame * 0.95);
    outRgb = outRgb + fireCol * (fa * (1.0 - outA * 0.45)) + float3(1.0, 0.82, 0.32) * (ember * 1.15);
    outA = saturate(max(max(outA, fa), ember * 0.9));

    float finalA = saturate(outA * gAlpha);
    return float4(outRgb * gAlpha, finalA);
}

float4 PSThanosDust(PSIn i) : SV_TARGET {
    float p = clamp(gProgress, 0.0, 1.0);
    float2 winSize = float2(max(1.0, gWinPxW), max(1.0, gWinPxH));
    float2 wuv = (i.uv - float2(gWinX, gWinY)) / float2(max(1e-4, gWinW), max(1e-4, gWinH));
    float cellPx = 3.0; // Finer dust grains
    float2 gridRes = winSize / cellPx;

    float3 outRgb = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    if (wuv.x >= 0.0 && wuv.x <= 1.0 && wuv.y >= 0.0 && wuv.y <= 1.0) {
        float2 cell = floor(wuv * gridRes);
        float rnd = hash21(cell + gSeed * 5.1);
        float sweep = (1.0 - wuv.x) * 0.54 + wuv.y * 0.24 + fbm4(wuv * 7.5 + gSeed) * 0.22;
        float startP = sweep * 0.56 + rnd * 0.14;
        if (p < startP) {
            float4 c = tex0.Sample(samp0, wuv);
            float cm = RoundedMask(wuv);
            float a = c.a * cm;
            float prep = smoothstep(startP - 0.08, startP, p);
            float3 col = lerp(c.rgb, float3(0.92, 0.84, 0.70), prep * 0.28);
            outRgb = col * a;
            outA = a;
        }
    }

    // 5-layer Perlin-curl drifting ash dust
    [unroll]
    for (int k = 1; k <= 5; k++) {
        float fk = (float)k;
        float ageSpan = 0.30 + 0.075 * fk;
        float speedScale = 0.45 + 0.26 * fk;
        float2 windBase = float2(78.0 / winSize.x, -60.0 / winSize.y) * speedScale;
        float swirl = sin(wuv.y * 14.0 + fk * 1.7 + p * 6.5) * (12.0 / winSize.x);
        float2 drift = windBase * (0.18 * fk + p * 0.76) + float2(swirl, -abs(swirl) * 0.55);
        float2 srcUv = wuv - drift;
        if (srcUv.x < 0.0 || srcUv.x > 1.0 || srcUv.y < 0.0 || srcUv.y > 1.0) continue;

        float2 cell = floor(srcUv * gridRes);
        float rnd = hash21(cell + gSeed * 5.1);
        int bucket = 1 + (int)floor(frac(rnd * 7.13) * 5.0);
        if (bucket != k) continue;

        float sweep = (1.0 - srcUv.x) * 0.54 + srcUv.y * 0.24 +
                      (noise2(srcUv * 7.5 + gSeed) * 0.65 + noise2(srcUv * 15.3 + gSeed) * 0.35) * 0.22;
        float startP = sweep * 0.56 + rnd * 0.14;
        float age = p - startP;
        if (age <= 0.0 || age >= ageSpan) continue;

        float uLife = age / ageSpan;
        float fade = pow(max(0.0, 1.0 - uLife), 1.5);
        float2 localF = frac(srcUv * gridRes) - 0.5;
        float speck = smoothstep(0.60, 0.16, length(localF) * (1.0 + uLife * 0.85));
        float pa = speck * fade * RoundedMask(srcUv);
        if (pa <= 0.01) continue;

        float4 c = tex0.Sample(samp0, srcUv);
        float luma = dot(c.rgb, float3(0.299, 0.587, 0.114));
        float3 dustCol = lerp(c.rgb, lerp(float3(luma, luma, luma), float3(0.88, 0.78, 0.64), 0.38), smoothstep(0.0, 0.55, uLife));
        outRgb = outRgb + dustCol * (pa * (1.0 - outA));
        outA = outA + pa * (1.0 - outA);
    }

    float finalA = saturate(outA * gAlpha);
    return float4(outRgb * gAlpha, finalA);
}

float4 PSShatter(PSIn i) : SV_TARGET {
    float p = clamp(gProgress, 0.0, 1.0);
    float2 wuv = (i.uv - float2(gWinX, gWinY)) / float2(max(1e-4, gWinW), max(1e-4, gWinH));
    float2 grid = float2(9.0, 6.0);
    float asp = gWinPxW / max(1.0, gWinPxH);

    float flash = (1.0 - smoothstep(0.0, 0.09, p)) * smoothstep(0.0, 0.015, p);

    float2 baseCell = floor(wuv * grid);
    float3 outRgb = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    [unroll]
    for (int dy = -1; dy <= 1; dy++) {
        [unroll]
        for (int dx = -1; dx <= 1; dx++) {
            float2 cid = baseCell + float2((float)dx, (float)dy);
            if (cid.x < 0.0 || cid.y < 0.0 || cid.x >= grid.x || cid.y >= grid.y) continue;

            float rnd1 = hash21(cid + gSeed * 2.7);
            float rnd2 = hash21(cid + gSeed * 9.3 + 13.7);
            float rnd3 = hash21(cid + gSeed * 4.9 + 31.1);
            float delay = rnd1 * 0.14;
            float lp = clamp((p - delay) / max(0.001, 1.0 - delay), 0.0, 1.0);
            float ep = lp * lp;
            float burst = 1.0 - pow(max(0.0, 1.0 - lp), 3.0);

            // Slightly jittered shard centers for organic Voronoi glass feel
            float2 jitter = (float2(rnd1, rnd3) - 0.5) * 0.18;
            float2 center = (cid + 0.5 + jitter) / grid;
            float2 dir = center - 0.5;
            float2 ofs = dir * (burst * 0.12 + ep * 0.25) + float2(0.0, ep * 0.24);
            float ang = (rnd2 - 0.5) * 1.55 * ep;
            float ca = cos(-ang);
            float sa = sin(-ang);
            // Subtle 3D tumble foreshortening
            float flipScale = max(0.28, abs(cos((rnd3 - 0.5) * 2.1 * ep)));

            float2 rel = (wuv - ofs) - center;
            rel.x *= asp;
            float2 rotRel = float2(rel.x * ca - rel.y * sa, (rel.x * sa + rel.y * ca) / flipScale);
            rotRel.x /= asp;
            float2 srcUv = rotRel + center;

            float2 cellMin = cid / grid;
            float2 cellMax = (cid + 1.0) / grid;
            if (srcUv.x < cellMin.x || srcUv.x > cellMax.x || srcUv.y < cellMin.y || srcUv.y > cellMax.y) continue;

            float2 edgeDist = min(srcUv - cellMin, cellMax - srcUv) * grid;
            float minEdge = min(edgeDist.x, edgeDist.y);
            float crackGap = 0.024 * smoothstep(0.0, 0.10, lp);
            if (minEdge < crackGap) continue;

            float shardFade = 1.0 - smoothstep(0.46, 1.0, lp);
            float cm = RoundedMask(srcUv);
            float a = shardFade * cm;
            if (a <= 0.005) continue;

            float4 c = tex0.Sample(samp0, clamp(srcUv, 0.0, 1.0));
            float rim = (1.0 - smoothstep(crackGap, crackGap + 0.070, minEdge)) * smoothstep(0.0, 0.05, p);
            float glint = (0.85 + 0.30 * flipScale);
            float3 col = c.rgb * glint + float3(0.76, 0.90, 1.0) * (rim * 0.65 + flash * 0.24);

            if (a > outA) {
                outRgb = col * a;
                outA = a;
            }
        }
    }

    float finalA = saturate(outA * gAlpha);
    return float4(outRgb * gAlpha, finalA);
}

float4 PSTvOff(PSIn i) : SV_TARGET {
    float p = clamp(gProgress, 0.0, 1.0);
    float2 uv = i.uv;
    float2 cUv = uv - 0.5;

    float sx = 1.0;
    float sy = 1.0;
    float glowBoost = 0.0;
    float lineDot = 0.0;
    float alpha = gAlpha;
    float chroma = 0.0;

    if (p < 0.50) {
        float t1 = EaseInOutCubicF(p / 0.50);
        sy = lerp(1.0, 0.0085, t1);
        sx = lerp(1.0, 1.035, t1);
        glowBoost = pow(max(0.0, t1), 1.55) * 0.95;
        chroma = t1 * 0.008;
    } else {
        float t2 = (p - 0.50) / 0.50;
        float e2 = t2 * t2 * t2;
        sy = lerp(0.0085, 0.0022, t2);
        sx = lerp(1.035, 0.0, e2);
        glowBoost = 1.3;
        chroma = (1.0 - t2) * 0.010;
        float2 dPx = cUv * float2(gWinPxW, gWinPxH);
        float dDot = length(dPx);
        float dotRad = lerp(26.0, 1.8, t2);
        lineDot = exp(-dDot * dDot / max(3.5, dotRad * dotRad)) * (1.0 - smoothstep(0.66, 1.0, t2));
        alpha *= (1.0 - smoothstep(0.74, 1.0, t2));
    }

    float2 sampleUv = float2(cUv.x / max(1e-4, sx), cUv.y / max(1e-4, sy)) + 0.5;
    float inside = step(0.0, sampleUv.x) * step(sampleUv.x, 1.0) *
                   step(0.0, sampleUv.y) * step(sampleUv.y, 1.0);

    // Subtle RGB chromatic aberration split during horizontal collapse
    float r = tex0.Sample(samp0, clamp(sampleUv + float2(chroma, 0.0), 0.0, 1.0)).r;
    float4 texG = tex0.Sample(samp0, clamp(sampleUv, 0.0, 1.0));
    float b = tex0.Sample(samp0, clamp(sampleUv - float2(chroma, 0.0), 0.0, 1.0)).b;
    float3 rawRgb = float3(r, texG.g, b);

    float cm = RoundedMask(sampleUv);
    float3 bodyCol = lerp(rawRgb, float3(0.95, 0.98, 1.0), saturate(glowBoost * 0.72));

    float scanGlow = exp(-abs(cUv.y) * lerp(22.0, 100.0, smoothstep(0.28, 0.54, p))) *
                     smoothstep(0.26, 0.50, p) *
                     step(abs(cUv.x), sx * 0.52) *
                     (1.0 - smoothstep(0.72, 1.0, p)) * 0.78;

    float3 rgb = bodyCol * (inside * cm) +
                 float3(0.82, 0.92, 1.0) * scanGlow +
                 float3(1.0, 1.0, 1.0) * lineDot;
    float a = saturate(max(max(inside * cm * texG.a, scanGlow), lineDot) * alpha);
    return float4(rgb * alpha, a);
}
)";

struct AnimVertex {
    float x, y, w;
    float u, v;
    float shade;
};

struct AnimCBData {
    float progress;
    float alpha;
    float width;
    float height;
    float winX;
    float winY;
    float winW;
    float winH;
    float cornerRad;
    float seed;
    float winPxW;
    float winPxH;
};

constexpr uint32_t kShaderCacheMagic = 0x4348534Du;  // "MSHC"
constexpr uint32_t kShaderCacheVersion = 1u;
constexpr uint32_t kShaderBlobCount = 8u;

#pragma pack(push, 1)
struct ShaderCacheHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t hlslLen;
    uint32_t blobCount;
    uint64_t hlslHash;
    uint32_t blobSizes[kShaderBlobCount];
};
#pragma pack(pop)

uint64_t HashBytes64(const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::wstring GetShaderCachePath() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || !local) {
        return {};
    }
    std::wstring dir = std::wstring(local) + L"\\MacIslandDock";
    CoTaskMemFree(local);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\anim_shaders.bin";
}

bool LoadShaderCache(uint64_t hlslHash, uint32_t hlslLen, std::vector<uint8_t> outBlobs[kShaderBlobCount]) {
    std::wstring path = GetShaderCachePath();
    if (path.empty()) return false;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    auto readExact = [&](void* dst, DWORD cb) -> bool {
        uint8_t* p = static_cast<uint8_t*>(dst);
        DWORD total = 0;
        while (total < cb) {
            DWORD got = 0;
            if (!ReadFile(hFile, p + total, cb - total, &got, nullptr) || got == 0) return false;
            total += got;
        }
        return true;
    };

    ShaderCacheHeader hdr{};
    bool ok = readExact(&hdr, sizeof(hdr)) &&
              hdr.magic == kShaderCacheMagic &&
              hdr.version == kShaderCacheVersion &&
              hdr.hlslLen == hlslLen &&
              hdr.blobCount == kShaderBlobCount &&
              hdr.hlslHash == hlslHash;
    if (ok) {
        for (uint32_t i = 0; i < kShaderBlobCount; i++) {
            if (hdr.blobSizes[i] == 0 || hdr.blobSizes[i] > 4u * 1024u * 1024u) {
                ok = false;
                break;
            }
            outBlobs[i].resize(hdr.blobSizes[i]);
            if (!readExact(outBlobs[i].data(), hdr.blobSizes[i])) {
                ok = false;
                break;
            }
        }
    }
    CloseHandle(hFile);
    return ok;
}

void SaveShaderCache(uint64_t hlslHash, uint32_t hlslLen, const std::vector<uint8_t> blobs[kShaderBlobCount]) {
    std::wstring path = GetShaderCachePath();
    if (path.empty()) return;
    std::wstring tmp = path + L".tmp." + std::to_wstring(GetCurrentThreadId());
    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    auto writeExact = [&](const void* src, DWORD cb) -> bool {
        const uint8_t* p = static_cast<const uint8_t*>(src);
        DWORD total = 0;
        while (total < cb) {
            DWORD written = 0;
            if (!WriteFile(hFile, p + total, cb - total, &written, nullptr) || written == 0) return false;
            total += written;
        }
        return true;
    };

    ShaderCacheHeader hdr{};
    hdr.magic = kShaderCacheMagic;
    hdr.version = kShaderCacheVersion;
    hdr.hlslLen = hlslLen;
    hdr.blobCount = kShaderBlobCount;
    hdr.hlslHash = hlslHash;
    for (uint32_t i = 0; i < kShaderBlobCount; i++) {
        hdr.blobSizes[i] = static_cast<uint32_t>(blobs[i].size());
    }

    bool ok = writeExact(&hdr, sizeof(hdr));
    for (uint32_t i = 0; ok && i < kShaderBlobCount; i++) {
        ok = !blobs[i].empty() && writeExact(blobs[i].data(), static_cast<DWORD>(blobs[i].size()));
    }
    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
    }
}

double QpcSeconds() {
    static double s_invFreq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? 1.0 / static_cast<double>(f.QuadPart) : 0.0;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * s_invFreq;
}

void WaitNextAnimFrame(int targetFps, double& lastRenderSec, double startSec, double totalSec) {
    DwmFlush();
    if (targetFps > 0) {
        const double minInterval = 1.0 / static_cast<double>(std::clamp(targetFps, 15, 480));
        const double tol = std::min(0.0015, minInterval * 0.25);
        while ((QpcSeconds() - lastRenderSec) < minInterval - tol &&
               (QpcSeconds() - startSec) < totalSec) {
            DwmFlush();
        }
    }
    lastRenderSec = QpcSeconds();
}

float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

float SmootherStep(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float EaseOutQuad(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv;
}

float EaseInCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t;
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

float EaseOutExpo(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t >= 1.0f ? 1.0f : (1.0f - std::pow(2.0f, -10.0f * t));
}

float EaseInOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t < 0.5f) return 4.0f * t * t * t;
    float p = -2.0f * t + 2.0f;
    return 1.0f - (p * p * p) * 0.5f;
}

float EaseInOutQuart(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t < 0.5f) return 8.0f * t * t * t * t;
    float p = -2.0f * t + 2.0f;
    return 1.0f - (p * p * p * p) * 0.5f;
}

// Analytical damped harmonic oscillator normalized so f(0)=0, f(1)=1.
float DampedSpring(float t, float zeta, float omega) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    auto raw = [&](float x) {
        if (zeta < 1.0f) {
            const float wd = omega * std::sqrt(1.0f - zeta * zeta);
            const float env = std::exp(-zeta * omega * x);
            return 1.0f - env * (std::cos(wd * x) + (zeta * omega / wd) * std::sin(wd * x));
        }
        const float env = std::exp(-omega * x);
        return 1.0f - env * (1.0f + omega * x);
    };
    const float endVal = raw(1.0f);
    return endVal > 1e-4f ? (raw(t) / endVal) : t;
}

float CosineEase(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 0.5f - 0.5f * std::cos(t * kPi);
}

// Mathematically exact perspective-correct 3D projection into clip-space (x*w, y*w, w).
AnimVertex MakeProjVertex(float px, float py, float z, float pivX, float pivY,
                          float focal, float gw, float gh,
                          float u, float v, float shade = 1.0f) {
    const float w = std::max(0.25f, 1.0f + z / std::max(200.0f, focal));
    const float sx = pivX + (px - pivX) / w;
    const float sy = pivY + (py - pivY) / w;
    const float nx = (sx / std::max(1.0f, gw)) * 2.0f - 1.0f;
    const float ny = 1.0f - (sy / std::max(1.0f, gh)) * 2.0f;
    return {nx * w, ny * w, w, u, v, shade};
}

// Write a 3D X-axis tilted quad (pivoted at pivX, pivY) into 4 vertices.
void WriteTiltedQuad(AnimVertex* v, float l, float t, float r, float b,
                     float angleRad, float pivX, float pivY, float focal,
                     float gw, float gh, float topShade, float botShade) {
    const float c = std::cos(angleRad);
    const float s = std::sin(angleRad);
    auto rotX = [&](float px, float py, float u, float tv, float shade) {
        const float dy = py - pivY;
        const float ry = pivY + dy * c;
        const float rz = dy * s;
        return MakeProjVertex(px, ry, rz, pivX, pivY, focal, gw, gh, u, tv, shade);
    };
    v[0] = rotX(l, t, 0.0f, 0.0f, topShade);
    v[1] = rotX(r, t, 1.0f, 0.0f, topShade);
    v[2] = rotX(l, b, 0.0f, 1.0f, botShade);
    v[3] = rotX(r, b, 1.0f, 1.0f, botShade);
}

void EnsureGhostClassRegistered() {
    static std::once_flag s_flag;
    std::call_once(s_flag, []() {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kGhostClass;
        RegisterClassExW(&wc);
    });
}

void SetWindowTransitionsDisabled(HWND hWnd, BOOL disabled) {
    if (!hWnd || !IsWindow(hWnd)) return;
    DwmSetWindowAttribute(hWnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disabled, sizeof(disabled));
}

bool GetLiveVisualRect(HWND hWnd, RECT* outRc) {
    if (!hWnd || !outRc || !IsWindow(hWnd) || IsIconic(hWnd)) return false;
    RECT rc{};
    const bool gotExt = SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)));
    const bool validExt = gotExt &&
                          (rc.right - rc.left) >= 64 &&
                          (rc.bottom - rc.top) >= 64 &&
                          rc.left >= -20000 &&
                          rc.top >= -20000;
    if (!validExt) {
        if (!GetWindowRect(hWnd, &rc)) return false;
    }
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w < 64 || h < 64 || rc.left < -20000 || rc.top < -20000) return false;
    *outRc = rc;
    return true;
}

bool IsFullscreenWindow(HWND hWnd, const RECT& rc) {
    if (IsZoomed(hWnd) || (GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_MAXIMIZE) != 0) return false;
    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    if (!mon) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return false;
    return rc.left <= mi.rcMonitor.left + 2 &&
           rc.top <= mi.rcMonitor.top + 2 &&
           rc.right >= mi.rcMonitor.right - 2 &&
           rc.bottom >= mi.rcMonitor.bottom - 2;
}

bool IsExcludedWindowClass(HWND hWnd) {
    WCHAR cls[128]{};
    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls))) return true;
    static const PCWSTR kBlocked[] = {
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Progman",
        L"WorkerW",
        L"SysListView32",
        L"#32768",
        L"tooltips_class32",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"Windows.UI.Core.CoreWindow",
        L"Xaml_WindowedPopupClass",
        L"OperationStatusWindow",
        L"MacFinder_QuickLook",
        L"MacFinder_NewShortcutDlg",
        L"MacFinder_BulkRenameDlg",
        L"RiotWindowClass",
        L"RCLIENT",
    };
    for (PCWSTR b : kBlocked) {
        if (_wcsicmp(cls, b) == 0) return true;
    }
    if (_wcsicmp(cls, L"#32770") == 0 && GetWindow(hWnd, GW_OWNER) != nullptr) {
        return true;
    }
    if (wcsncmp(cls, L"MacIslandDock", 13) == 0 ||
        wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
        return true;
    }
    return false;
}

struct SharedGpuContext {
    std::mutex mtx;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIFactory2> dxgiFactory;
    ComPtr<IDCompositionDevice> dcomp;

    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> psPassthrough;
    ComPtr<ID3D11PixelShader> psBloomIn;
    ComPtr<ID3D11PixelShader> psDisintegrate;
    ComPtr<ID3D11PixelShader> psFireBurn;
    ComPtr<ID3D11PixelShader> psThanosDust;
    ComPtr<ID3D11PixelShader> psShatter;
    ComPtr<ID3D11PixelShader> psTvOff;

    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> rast;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Buffer> genieVb;
    ComPtr<ID3D11Buffer> genieIb;
    ComPtr<ID3D11Buffer> quadVb; // 8 vertices (up to 2 hinged 3D panels)
    ComPtr<ID3D11Buffer> quadIb; // 12 indices
    ComPtr<ID3D11Buffer> cb;

    void ReleaseLocked() {
        if (ctx) {
            ctx->ClearState();
            ctx->Flush();
        }
        if (dxgiDevice) {
            ComPtr<IDXGIDevice3> dxgi3;
            if (SUCCEEDED(dxgiDevice.As(&dxgi3)) && dxgi3) {
                dxgi3->Trim();
            }
        }
        cb.Reset();
        quadIb.Reset();
        quadVb.Reset();
        genieIb.Reset();
        genieVb.Reset();
        blend.Reset();
        rast.Reset();
        sampler.Reset();
        layout.Reset();
        psTvOff.Reset();
        psShatter.Reset();
        psThanosDust.Reset();
        psFireBurn.Reset();
        psDisintegrate.Reset();
        psBloomIn.Reset();
        psPassthrough.Reset();
        vs.Reset();
        dcomp.Reset();
        dxgiFactory.Reset();
        dxgiDevice.Reset();
        ctx.Reset();
        device.Reset();
    }

    void Release() {
        std::lock_guard<std::mutex> lock(mtx);
        ReleaseLocked();
    }

    void Trim() {
        std::lock_guard<std::mutex> lock(mtx);
        if (ctx) {
            ctx->ClearState();
            ctx->Flush();
        }
        if (dxgiDevice) {
            ComPtr<IDXGIDevice3> dxgi3;
            if (SUCCEEDED(dxgiDevice.As(&dxgi3)) && dxgi3) {
                dxgi3->Trim();
            }
        }
    }

    bool EnsureLocked() {
        if (device && FAILED(device->GetDeviceRemovedReason())) {
            ReleaseLocked();
        }
        if (device && psPassthrough && psBloomIn && psDisintegrate &&
            psFireBurn && psThanosDust && psShatter && psTvOff) {
            return true;
        }
        ReleaseLocked();

        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL fl{};
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                     nullptr, 0, D3D11_SDK_VERSION, &device, &fl, &ctx)) || !device) {
            ReleaseLocked();
            return false;
        }
        if (FAILED(device.As(&dxgiDevice))) {
            ReleaseLocked();
            return false;
        }
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(dxgiDevice->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory))) ||
            FAILED(DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&dcomp)))) {
            ReleaseLocked();
            return false;
        }

        const size_t srcLen = strlen(kSharedHlsl);
        const uint64_t hlslHash = HashBytes64(kSharedHlsl, srcLen);
        D3D11_INPUT_ELEMENT_DESC ied[3] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };

        auto createShadersFromBlobs = [&](const std::vector<uint8_t> blobs[kShaderBlobCount]) -> bool {
            return SUCCEEDED(device->CreateVertexShader(blobs[0].data(), blobs[0].size(), nullptr, &vs)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[1].data(), blobs[1].size(), nullptr, &psPassthrough)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[2].data(), blobs[2].size(), nullptr, &psBloomIn)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[3].data(), blobs[3].size(), nullptr, &psDisintegrate)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[4].data(), blobs[4].size(), nullptr, &psFireBurn)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[5].data(), blobs[5].size(), nullptr, &psThanosDust)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[6].data(), blobs[6].size(), nullptr, &psShatter)) &&
                   SUCCEEDED(device->CreatePixelShader(blobs[7].data(), blobs[7].size(), nullptr, &psTvOff)) &&
                   SUCCEEDED(device->CreateInputLayout(ied, 3, blobs[0].data(), blobs[0].size(), &layout));
        };

        auto resetShaders = [&]() {
            layout.Reset();
            psTvOff.Reset();
            psShatter.Reset();
            psThanosDust.Reset();
            psFireBurn.Reset();
            psDisintegrate.Reset();
            psBloomIn.Reset();
            psPassthrough.Reset();
            vs.Reset();
        };

        bool okShadersAndLayout = false;
        {
            std::vector<uint8_t> cachedBlobs[kShaderBlobCount];
            if (LoadShaderCache(hlslHash, static_cast<uint32_t>(srcLen), cachedBlobs)) {
                if (createShadersFromBlobs(cachedBlobs)) {
                    okShadersAndLayout = true;
                } else {
                    resetShaders();
                }
            }
        }

        if (!okShadersAndLayout) {
            HMODULE hComp = LoadLibraryW(L"d3dcompiler_47.dll");
            if (!hComp) {
                ReleaseLocked();
                return false;
            }
            struct LibGuard {
                HMODULE h;
                ~LibGuard() {
                    if (h) FreeLibrary(h);
                }
            } compLib{hComp};

            {
                auto fnCompile = reinterpret_cast<PfnD3DCompile>(GetProcAddress(hComp, "D3DCompile"));
                if (!fnCompile) {
                    ReleaseLocked();
                    return false;
                }

                static const char* const kEntries[kShaderBlobCount] = {
                    "VSMain", "PSPassthrough", "PSBloomIn", "PSDisintegrate",
                    "PSFireBurn", "PSThanosDust", "PSShatter", "PSTvOff"
                };
                static const char* const kTargets[kShaderBlobCount] = {
                    "vs_4_0", "ps_4_0", "ps_4_0", "ps_4_0",
                    "ps_4_0", "ps_4_0", "ps_4_0", "ps_4_0"
                };

                std::vector<uint8_t> compiledBlobs[kShaderBlobCount];
                bool allCompiled = true;
                for (uint32_t i = 0; i < kShaderBlobCount; i++) {
                    ComPtr<ID3DBlob> blob, err;
                    if (FAILED(fnCompile(kSharedHlsl, srcLen, "winanim.hlsl", nullptr, nullptr,
                                         kEntries[i], kTargets[i], 0, 0, &blob, &err)) || !blob) {
                        allCompiled = false;
                        break;
                    }
                    const auto* ptr = static_cast<const uint8_t*>(blob->GetBufferPointer());
                    compiledBlobs[i].assign(ptr, ptr + blob->GetBufferSize());
                }

                if (allCompiled && createShadersFromBlobs(compiledBlobs)) {
                    okShadersAndLayout = true;
                    SaveShaderCache(hlslHash, static_cast<uint32_t>(srcLen), compiledBlobs);
                }
            }
        }
        if (!okShadersAndLayout) {
            ReleaseLocked();
            return false;
        }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        if (FAILED(device->CreateSamplerState(&sd, &sampler))) {
            ReleaseLocked();
            return false;
        }

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        if (FAILED(device->CreateRasterizerState(&rd, &rast))) {
            ReleaseLocked();
            return false;
        }

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&bd, &blend))) {
            ReleaseLocked();
            return false;
        }

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = sizeof(AnimVertex) * (kGenieRows + 1) * 2;
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&vbd, nullptr, &genieVb))) {
            ReleaseLocked();
            return false;
        }
        std::vector<uint16_t> indices;
        indices.reserve(kGenieRows * 6);
        for (int i = 0; i < kGenieRows; i++) {
            const uint16_t a = static_cast<uint16_t>(i * 2);
            const uint16_t b = a + 1;
            const uint16_t c = a + 2;
            const uint16_t d = a + 3;
            indices.push_back(a); indices.push_back(b); indices.push_back(c);
            indices.push_back(b); indices.push_back(d); indices.push_back(c);
        }
        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint16_t));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initIdx{indices.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&ibd, &initIdx, &genieIb))) {
            ReleaseLocked();
            return false;
        }

        // Dynamic 8-vertex buffer for single quads and 2-panel hinged Origami Fold
        D3D11_BUFFER_DESC qvbd{};
        qvbd.ByteWidth = sizeof(AnimVertex) * 8;
        qvbd.Usage = D3D11_USAGE_DYNAMIC;
        qvbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        qvbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&qvbd, nullptr, &quadVb))) {
            ReleaseLocked();
            return false;
        }
        const uint16_t quadIdx[12] = {0, 1, 2, 1, 3, 2, 4, 5, 6, 5, 7, 6};
        D3D11_BUFFER_DESC qibd{};
        qibd.ByteWidth = sizeof(quadIdx);
        qibd.Usage = D3D11_USAGE_IMMUTABLE;
        qibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initQuadIdx{quadIdx, 0, 0};
        if (FAILED(device->CreateBuffer(&qibd, &initQuadIdx, &quadIb))) {
            ReleaseLocked();
            return false;
        }

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(AnimCBData);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&cbd, nullptr, &cb))) {
            ReleaseLocked();
            return false;
        }

        return true;
    }

    bool Ensure() {
        std::lock_guard<std::mutex> lock(mtx);
        return EnsureLocked();
    }
};

SharedGpuContext& SharedGpu() {
    static SharedGpuContext s_gpu;
    return s_gpu;
}

float MakeSeed(HWND hWnd) {
    const uint64_t mix = (reinterpret_cast<uintptr_t>(hWnd) ^ (GetTickCount64() << 3)) * 2654435761u;
    return static_cast<float>((mix & 0xFFFFu) / 1024.0);
}

int OpenAnimKind(OpenAnimStyle s) {
    switch (s) {
        case OpenAnimStyle::PopFromDock: return kAnimKindOpenPop;
        case OpenAnimStyle::KdeGlide3D:  return kAnimKindOpenGlide3D;
        case OpenAnimStyle::SheetDrop3D: return kAnimKindOpenSheet3D;
        case OpenAnimStyle::LiquidBloom: return kAnimKindOpenBloom;
        default:                         return kAnimKindOpenScale;
    }
}

WindowAnimator* g_animInstance = nullptr;

}  // namespace

WindowAnimator& GlobalWindowAnimator() {
    static WindowAnimator s_instance;
    return s_instance;
}

WindowAnimator::~WindowAnimator() {
    Stop();
}

void WindowAnimator::Start(bool shellMode) {
    g_animInstance = this;
    m_shellMode.store(shellMode, std::memory_order_release);
    m_started.store(true, std::memory_order_release);
    ReloadSettings();
}

void WindowAnimator::Stop() {
    m_started.store(false, std::memory_order_release);
    m_enabled.store(false, std::memory_order_release);
    RemoveHooks();
    ClearCloseSnapshots();
    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_seenOpenHwnds.clear();
    }
    for (int i = 0; i < 80 && m_activeThreads.load(std::memory_order_acquire) > 0; i++) {
        Sleep(10);
    }
    RestoreAllHiddenWindows();
    SuppressSystemAnimations(false);
    SharedGpu().Release();
    if (g_animInstance == this) {
        g_animInstance = nullptr;
    }
}

void WindowAnimator::ReloadSettings() {
    const bool en = WhShim_GetSettingInt(L"anim.windowAnimations", 0) != 0;
    const int openStyle = std::clamp(WhShim_GetSettingInt(L"anim.openStyle", static_cast<int>(OpenAnimStyle::PopFromDock)), 0, 6);
    const int minStyle = std::clamp(WhShim_GetSettingInt(L"anim.minStyle", static_cast<int>(MinAnimStyle::Genie)), 0, 5);
    const int closeStyle = std::clamp(WhShim_GetSettingInt(L"anim.closeStyle", static_cast<int>(CloseAnimStyle::Disintegration)), 0, 7);
    const bool switchAnim = WhShim_GetSettingInt(L"anim.switchAnim", 1) != 0;
    int legacyMs = 260;
    switch (WhShim_GetSettingInt(L"anim.speed", 1)) {
        case 0: legacyMs = 180; break;
        case 2: legacyMs = 350; break;
        case 3: legacyMs = 440; break;
        default: legacyMs = 260; break;
    }
    const int openMs = std::clamp(WhShim_GetSettingInt(L"anim.openDurationMs", legacyMs), 100, 800);
    const int minMs = std::clamp(WhShim_GetSettingInt(L"anim.minDurationMs", legacyMs), 100, 800);
    const int closeMs = std::clamp(WhShim_GetSettingInt(L"anim.closeDurationMs", legacyMs), 100, 800);
    const int rawFps = WhShim_GetSettingInt(L"anim.frameRateHz", 60);
    const int fps = (rawFps == 0 || (rawFps >= 15 && rawFps <= 480)) ? rawFps : 60;

    m_openStyle.store(openStyle, std::memory_order_release);
    m_minStyle.store(minStyle, std::memory_order_release);
    m_closeStyle.store(closeStyle, std::memory_order_release);
    m_switchAnim.store(switchAnim, std::memory_order_release);
    m_openDurationMs.store(openMs, std::memory_order_release);
    m_minDurationMs.store(minMs, std::memory_order_release);
    m_closeDurationMs.store(closeMs, std::memory_order_release);
    m_targetFps.store(fps, std::memory_order_release);
    g_debugTraceEnabled.store(WhShim_GetSettingInt(L"anim.debugTrace", 0) != 0,
                              std::memory_order_release);
    const bool wasEnabled = m_enabled.exchange(en, std::memory_order_acq_rel);

    if (!m_started.load(std::memory_order_acquire)) return;

    if (en && !wasEnabled) {
        SuppressSystemAnimations(true);
        InstallHooks();
        PrewarmGpuAsync();
    } else if (!en && wasEnabled) {
        RemoveHooks();
        ClearCloseSnapshots();
        {
            std::lock_guard<std::mutex> lock(m_seenMutex);
            m_seenOpenHwnds.clear();
        }
        RestoreAllHiddenWindows();
        SuppressSystemAnimations(false);
        ReleaseGpuIfIdle();
    } else if (en && wasEnabled) {
        UpdateSharedHookFlags();
    }
}

void WindowAnimator::SuppressSystemAnimations(bool suppress) {
    if (suppress) {
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        if (SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0)) {
            if (!m_savedSysAnim) {
                m_origMinAnimate = ai.iMinAnimate;
                m_savedSysAnim = true;
            }
            if (ai.iMinAnimate != 0) {
                ai.iMinAnimate = 0;
                SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, SPIF_SENDCHANGE);
            }
        }
    } else if (m_savedSysAnim) {
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        ai.iMinAnimate = m_origMinAnimate;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, SPIF_SENDCHANGE);
        m_savedSysAnim = false;
    }
}

bool WindowAnimator::HideWindowForAnim(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return false;

    if (m_cwpHook.load(std::memory_order_acquire) != nullptr && m_msgCloak != 0) {
        {
            std::lock_guard<std::mutex> lock(m_cloakedMutex);
            if (m_hookCloakedHwnds.count(hWnd) > 0) return true;
        }
        DWORD_PTR res = 0;
        SendMessageTimeoutW(hWnd, m_msgCloak, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 40, &res);
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
            cloaked != 0) {
            std::lock_guard<std::mutex> lock(m_cloakedMutex);
            m_hookCloakedHwnds.insert(hWnd);
            return true;
        }
    }

    HiddenWindowState st{};
    {
        std::lock_guard<std::mutex> lock(m_hiddenMutex);
        if (m_hiddenWindows.count(hWnd) > 0) return true;
        st.origEx = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
        st.wasLayered = (st.origEx & WS_EX_LAYERED) != 0;
        if (st.wasLayered) {
            if (!GetLayeredWindowAttributes(hWnd, &st.origKey, &st.origAlpha, &st.origFlags)) {
                return false;
            }
        }
        m_hiddenWindows.emplace(hWnd, st);
    }

    if (!st.wasLayered) {
        DWORD backdropType = 0;
        const bool hasSystemBackdrop =
            (SUCCEEDED(DwmGetWindowAttribute(hWnd, static_cast<DWMWINDOWATTRIBUTE>(38),
                                             &backdropType, sizeof(backdropType))) &&
             backdropType >= 2) ||
            GetPropW(hWnd, L"MacAcrylicFallback") != nullptr;
        if (hasSystemBackdrop) {
            std::lock_guard<std::mutex> lock(m_hiddenMutex);
            m_hiddenWindows.erase(hWnd);
            return false;
        }
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, st.origEx | WS_EX_LAYERED);
        if ((GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0) {
            std::lock_guard<std::mutex> lock(m_hiddenMutex);
            m_hiddenWindows.erase(hWnd);
            return false;
        }
    }
    if (!SetLayeredWindowAttributes(hWnd, 0, 0, LWA_ALPHA)) {
        if (!st.wasLayered) {
            SetWindowLongPtrW(hWnd, GWL_EXSTYLE, st.origEx);
        }
        std::lock_guard<std::mutex> lock(m_hiddenMutex);
        m_hiddenWindows.erase(hWnd);
        return false;
    }
    return true;
}

bool WindowAnimator::EnsureStillCloaked(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return false;
    if (m_cwpHook.load(std::memory_order_acquire) == nullptr || m_msgCloak == 0) return false;
    if (GetPropW(hWnd, L"MacAnim_Cloaked") == nullptr) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked == 0) {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(hWnd, m_msgCloak, 0, 0, SMTO_NORMAL, 30, &res);
        return true;
    }
    return false;
}

void WindowAnimator::SchedulePendingUncloak(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        if (m_pendingUncloaks.find(hWnd) == m_pendingUncloaks.end()) {
            m_pendingUncloaks[hWnd] = GetTickCount64();
        }
    }
    if (m_ipcHwnd && IsWindow(m_ipcHwnd)) {
        PostMessageW(m_ipcHwnd, WM_APP + 312 /*WM_MACANIM_RETRY_UNCLOAK*/, 0, 0);
    }
}

void WindowAnimator::ProcessPendingUncloaks() {
    std::vector<std::pair<HWND, ULONGLONG>> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        snapshot.assign(m_pendingUncloaks.begin(), m_pendingUncloaks.end());
    }
    const ULONGLONG now = GetTickCount64();
    std::vector<HWND> resolved;
    for (const auto& kv : snapshot) {
        HWND h = kv.first;
        if (!IsWindow(h) || (now - kv.second) > 8000) {
            resolved.push_back(h);
            continue;
        }
        if (m_msgUncloak != 0) {
            DWORD_PTR res = 0;
            SendMessageTimeoutW(h, m_msgUncloak, 0, 0, SMTO_NORMAL, 200, &res);
        }
        DWORD cloaked = 0;
        const bool stillCloaked =
            (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
             cloaked != 0) ||
            (GetPropW(h, L"MacAnim_Cloaked") != nullptr) ||
            (GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr);
        if (!stillCloaked) {
            resolved.push_back(h);
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        for (HWND h : resolved) {
            m_pendingUncloaks.erase(h);
        }
        if (m_pendingUncloaks.empty() && m_uncloakTimerId != 0 && m_ipcHwnd) {
            KillTimer(m_ipcHwnd, 9101 /*kUncloakRetryTimerId*/);
            m_uncloakTimerId = 0;
        }
    }
}

void WindowAnimator::RestoreWindowAfterAnim(HWND hWnd) {
    bool wasHookCloaked = false;
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        wasHookCloaked = (m_hookCloakedHwnds.erase(hWnd) > 0);
    }
    const bool hasProp = IsWindow(hWnd) &&
                         ((GetPropW(hWnd, L"MacAnim_Cloaked") != nullptr) ||
                          (GetPropW(hWnd, L"MacAnim_AlphaCloaked") != nullptr));
    if ((wasHookCloaked || hasProp) && IsWindow(hWnd) && m_msgUncloak != 0) {
        DWORD_PTR res = 0;
        // The app may spend up to ~200 ms revealing its glass underlay inside this handler.
        SendMessageTimeoutW(hWnd, m_msgUncloak, 0, 0, SMTO_NORMAL, 450, &res);
        DWORD cloaked = 0;
        const bool stillCloaked =
            IsWindow(hWnd) &&
            ((SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
              cloaked != 0) ||
             (GetPropW(hWnd, L"MacAnim_Cloaked") != nullptr) ||
             (GetPropW(hWnd, L"MacAnim_AlphaCloaked") != nullptr));
        if (stillCloaked) {
            TraceAnim("uncloak_retry", hWnd, static_cast<int>(cloaked), hasProp ? 1 : 0);
            SchedulePendingUncloak(hWnd);
        } else {
            TraceAnim("uncloak_ok", hWnd, 0, hasProp ? 1 : 0);
        }
    }

    HiddenWindowState st{};
    {
        std::lock_guard<std::mutex> lock(m_hiddenMutex);
        auto it = m_hiddenWindows.find(hWnd);
        if (it == m_hiddenWindows.end()) return;
        st = it->second;
        m_hiddenWindows.erase(it);
    }
    if (!IsWindow(hWnd)) return;

    if (st.wasLayered) {
        SetLayeredWindowAttributes(hWnd, st.origKey, st.origAlpha, st.origFlags);
    } else {
        SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
        SetWindowLongPtrW(hWnd, GWL_EXSTYLE, st.origEx);
        SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

void WindowAnimator::RestoreAllHiddenWindows() {
    std::vector<HWND> cloakedCopy;
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        cloakedCopy.assign(m_hookCloakedHwnds.begin(), m_hookCloakedHwnds.end());
        for (const auto& kv : m_pendingUncloaks) {
            cloakedCopy.push_back(kv.first);
        }
        m_hookCloakedHwnds.clear();
        m_pendingUncloaks.clear();
        if (m_uncloakTimerId != 0 && m_ipcHwnd) {
            KillTimer(m_ipcHwnd, 9101 /*kUncloakRetryTimerId*/);
            m_uncloakTimerId = 0;
        }
    }
    if (m_msgUncloak != 0) {
        for (HWND h : cloakedCopy) {
            if (!IsWindow(h)) continue;
            DWORD_PTR res = 0;
            SendMessageTimeoutW(h, m_msgUncloak, 0, 0, SMTO_NORMAL, 250, &res);
        }
    }

    std::unordered_map<HWND, HiddenWindowState> copy;
    {
        std::lock_guard<std::mutex> lock(m_hiddenMutex);
        copy.swap(m_hiddenWindows);
    }
    for (const auto& kv : copy) {
        HWND hWnd = kv.first;
        const auto& st = kv.second;
        if (!IsWindow(hWnd)) continue;
        if (st.wasLayered) {
            SetLayeredWindowAttributes(hWnd, st.origKey, st.origAlpha, st.origFlags);
        } else {
            SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
            SetWindowLongPtrW(hWnd, GWL_EXSTYLE, st.origEx);
            SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
}

bool WindowAnimator::WasOriginallyLayered(HWND hWnd) const {
    if (IsWindow(hWnd) && GetPropW(hWnd, L"MacAnim_AlphaCloaked") != nullptr) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_hiddenMutex);
        auto it = m_hiddenWindows.find(hWnd);
        if (it != m_hiddenWindows.end()) {
            return it->second.wasLayered;
        }
    }
    return (GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0;
}

void WindowAnimator::PrewarmGpuAsync() {
    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this]() {
        if (m_enabled.load(std::memory_order_acquire)) {
            SharedGpu().Ensure();
        }
        m_activeThreads.fetch_sub(1, std::memory_order_acq_rel);
    }).detach();
}

void WindowAnimator::ReleaseGpuIfIdle() {
    if (m_activeThreads.load(std::memory_order_acquire) == 0) {
        SharedGpu().Release();
    }
}

void WindowAnimator::SetDockIconProvider(std::function<bool(HWND, RECT*)> fn) {
    std::lock_guard<std::mutex> lock(m_dockCbMutex);
    m_dockIconProvider = std::move(fn);
}

int WindowAnimator::OpenDurationMs() const {
    return std::clamp(m_openDurationMs.load(std::memory_order_acquire), 100, 800);
}

int WindowAnimator::MinDurationMs() const {
    return std::clamp(m_minDurationMs.load(std::memory_order_acquire), 100, 800);
}

int WindowAnimator::CloseDurationMs() const {
    return std::clamp(m_closeDurationMs.load(std::memory_order_acquire), 100, 800);
}

int WindowAnimator::TargetFps() const {
    const int fps = m_targetFps.load(std::memory_order_acquire);
    return (fps == 0 || (fps >= 15 && fps <= 480)) ? fps : 60;
}

int WindowAnimator::EffectiveFpsForMonitor(HMONITOR mon) const {
    const double hz = WhShim_GetMonitorEffectiveHz(mon);
    return std::clamp(static_cast<int>(std::lround(hz)), 15, 480);
}

OpenAnimStyle WindowAnimator::CurrentOpenStyle() const {
    return static_cast<OpenAnimStyle>(std::clamp(m_openStyle.load(std::memory_order_acquire), 0, 6));
}

MinAnimStyle WindowAnimator::CurrentMinStyle() const {
    return static_cast<MinAnimStyle>(std::clamp(m_minStyle.load(std::memory_order_acquire), 0, 5));
}

CloseAnimStyle WindowAnimator::CurrentCloseStyle() const {
    return static_cast<CloseAnimStyle>(std::clamp(m_closeStyle.load(std::memory_order_acquire), 0, 7));
}

void WindowAnimator::InstallHooks() {
    if (m_hookThread.joinable()) return;
    m_hookRunning.store(true, std::memory_order_release);
    m_hookThread = std::thread([this]() { HookThreadMain(); });
}

void WindowAnimator::RemoveHooks() {
    m_hookRunning.store(false, std::memory_order_release);
    if (m_hookState) {
        InterlockedExchange(&m_hookState->active, 0);
    }
    if (m_hookThread.joinable()) {
        for (int i = 0; i < 40 && m_hookThreadId.load(std::memory_order_acquire) == 0; i++) {
            Sleep(5);
        }
        const DWORD tid = m_hookThreadId.load(std::memory_order_acquire);
        if (tid != 0) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
        if (std::this_thread::get_id() != m_hookThread.get_id()) {
            m_hookThread.join();
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_preHideMutex);
        m_preHiddenCreate.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_recentCloseMutex);
        m_recentHookCloses.clear();
    }
}

void WindowAnimator::UpdateSharedHookFlags() {
    if (!m_hookState) return;
    InterlockedExchange(&m_hookState->openEnabled, CurrentOpenStyle() != OpenAnimStyle::Off ? 1 : 0);
    InterlockedExchange(&m_hookState->closeEnabled, CurrentCloseStyle() != CloseAnimStyle::Off ? 1 : 0);
    InterlockedExchange(&m_hookState->minEnabled, CurrentMinStyle() != MinAnimStyle::Off ? 1 : 0);
}

void WindowAnimator::UncloakOrphanedWindows() {
    if (m_msgUncloak == 0) return;
    std::vector<HWND> orphans;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (GetPropW(h, L"MacAnim_Cloaked") != nullptr ||
            GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr) {
            reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&orphans));
    for (HWND h : orphans) {
        if (!IsWindow(h)) continue;
        DWORD_PTR res = 0;
        SendMessageTimeoutW(h, m_msgUncloak, 0, 0, SMTO_NORMAL, 250, &res);
        DWORD cloaked = 0;
        const bool stillCloaked =
            (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
             cloaked != 0) ||
            (GetPropW(h, L"MacAnim_Cloaked") != nullptr) ||
            (GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr);
        TraceAnim("orphan_uncloak", h, stillCloaked ? 1 : 0, static_cast<int>(cloaked));
        if (stillCloaked) {
            SchedulePendingUncloak(h);
        }
    }
}

void WindowAnimator::StartCwpHookOnThread() {
    m_msgCloak = RegisterWindowMessageW(kAnimHookCloakMsg);
    m_msgUncloak = RegisterWindowMessageW(kAnimHookUncloakMsg);

    static std::once_flag s_ipcReg;
    std::call_once(s_ipcReg, []() {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = WindowAnimator::IpcWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kIpcClass;
        RegisterClassExW(&wc);
    });

    m_ipcHwnd = CreateWindowExW(0, kIpcClass, L"", WS_OVERLAPPED,
                                0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    if (!m_ipcHwnd) return;
    ChangeWindowMessageFilterEx(m_ipcHwnd, WM_MACANIM_HOOK_OPEN, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_ipcHwnd, WM_MACANIM_HOOK_CLOSE_PREP, MSGFLT_ALLOW, nullptr);

    m_hookMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                   0, sizeof(AnimHookSharedState), kAnimHookMapName);
    if (!m_hookMap) {
        DestroyWindow(m_ipcHwnd);
        m_ipcHwnd = nullptr;
        return;
    }
    m_hookState = static_cast<AnimHookSharedState*>(
        MapViewOfFile(m_hookMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(AnimHookSharedState)));
    if (!m_hookState) {
        CloseHandle(m_hookMap);
        m_hookMap = nullptr;
        DestroyWindow(m_ipcHwnd);
        m_ipcHwnd = nullptr;
        return;
    }

    m_hookState->magic = kAnimHookMagic;
    m_hookState->hostPid = GetCurrentProcessId();
    m_hookState->hostHwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(m_ipcHwnd));
    InterlockedExchange(&m_hookState->activeOpenAnims, 0);
    UpdateSharedHookFlags();
    InterlockedExchange(&m_hookState->active, 1);

    WCHAR selfPath[MAX_PATH * 2]{};
    if (!GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath))) {
        StopCwpHookOnThread();
        return;
    }
    std::wstring dllPath = selfPath;
    const size_t slash = dllPath.find_last_of(L"\\/");
    dllPath = (slash == std::wstring::npos ? L"" : dllPath.substr(0, slash + 1)) + L"MacAnimHook.dll";

    m_hookDll = LoadLibraryW(dllPath.c_str());
    if (!m_hookDll) {
        StopCwpHookOnThread();
        return;
    }
    auto proc = reinterpret_cast<HOOKPROC>(GetProcAddress(m_hookDll, "MacAnimCallWndProc"));
    if (!proc) {
        StopCwpHookOnThread();
        return;
    }
    HHOOK hHook = SetWindowsHookExW(WH_CALLWNDPROC, proc, m_hookDll, 0);
    if (!hHook) {
        StopCwpHookOnThread();
        return;
    }
    m_cwpHook.store(hHook, std::memory_order_release);
    UncloakOrphanedWindows();
}

void WindowAnimator::StopCwpHookOnThread() {
    if (m_hookState) {
        InterlockedExchange(&m_hookState->active, 0);
    }
    HHOOK hHook = m_cwpHook.exchange(nullptr, std::memory_order_acq_rel);
    if (hHook) {
        UnhookWindowsHookEx(hHook);
        SendNotifyMessageW(HWND_BROADCAST, WM_NULL, 0, 0);
    }
    RestoreAllHiddenWindows();
    if (m_ipcHwnd) {
        DestroyWindow(m_ipcHwnd);
        m_ipcHwnd = nullptr;
    }
    if (m_hookState) {
        UnmapViewOfFile(m_hookState);
        m_hookState = nullptr;
    }
    if (m_hookMap) {
        CloseHandle(m_hookMap);
        m_hookMap = nullptr;
    }
    if (m_hookDll) {
        FreeLibrary(m_hookDll);
        m_hookDll = nullptr;
    }
}

LRESULT CALLBACK WindowAnimator::IpcWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WindowAnimator* self = g_animInstance;
    if (self) {
        if (msg == (WM_APP + 312) /*WM_MACANIM_RETRY_UNCLOAK*/) {
            std::lock_guard<std::mutex> lock(self->m_cloakedMutex);
            if (self->m_uncloakTimerId == 0 && !self->m_pendingUncloaks.empty()) {
                self->m_uncloakTimerId = SetTimer(hWnd, 9101 /*kUncloakRetryTimerId*/, 100, nullptr);
            }
            return 0;
        }
        if (msg == WM_MACANIM_CANCEL_IDLE_RELEASE) {
            KillTimer(hWnd, kGpuIdleTrimTimerId);
            KillTimer(hWnd, kGpuIdleReleaseTimerId);
            return 0;
        }
        if (msg == WM_MACANIM_SCHED_IDLE_RELEASE) {
            SetTimer(hWnd, kGpuIdleTrimTimerId, kGpuIdleTrimMs, nullptr);
            SetTimer(hWnd, kGpuIdleReleaseTimerId, kGpuIdleReleaseMs, nullptr);
            return 0;
        }
        if (msg == WM_TIMER && wParam == kGpuIdleTrimTimerId) {
            KillTimer(hWnd, kGpuIdleTrimTimerId);
            if (self->m_activeThreads.load(std::memory_order_acquire) == 0) {
                SharedGpu().Trim();
            }
            return 0;
        }
        if (msg == WM_TIMER && wParam == kGpuIdleReleaseTimerId) {
            KillTimer(hWnd, kGpuIdleReleaseTimerId);
            if (self->m_activeThreads.load(std::memory_order_acquire) == 0) {
                SharedGpu().Release();
            }
            return 0;
        }
        if (msg == WM_TIMER && wParam == 9101 /*kUncloakRetryTimerId*/) {
            self->ProcessPendingUncloaks();
            return 0;
        }
        if (self->m_enabled.load(std::memory_order_acquire)) {
            if (msg == WM_MACANIM_HOOK_OPEN) {
                self->OnHookOpen(reinterpret_cast<HWND>(wParam));
                return 0;
            }
            if (msg == WM_MACANIM_HOOK_CLOSE_PREP) {
                return self->OnHookClosePrep(reinterpret_cast<HWND>(wParam));
            }
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void WindowAnimator::OnHookOpen(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    TraceAnim("hook_open", hWnd, 0, 0);
    {
        std::lock_guard<std::mutex> lock(m_cloakedMutex);
        m_hookCloakedHwnds.insert(hWnd);
    }
    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_seenOpenHwnds.insert(hWnd);
    }
    const OpenAnimStyle openStyle = CurrentOpenStyle();
    if (openStyle == OpenAnimStyle::Off) {
        RestoreWindowAfterAnim(hWnd);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_activeMutex);
        if (m_activeHwnds.count(hWnd) > 0) {
            return;
        }
    }
    RECT winRc{};
    for (int i = 0; i < 4; i++) {
        if (GetLiveVisualRect(hWnd, &winRc)) break;
        DwmFlush();
    }
    if ((winRc.right - winRc.left) < 64 || (winRc.bottom - winRc.top) < 64) {
        RestoreWindowAfterAnim(hWnd);
        return;
    }
    RECT iconRc{};
    GetTargetIconRect(hWnd, winRc, &iconRc, true);
    if (openStyle == OpenAnimStyle::GenieFromDock) {
        SpawnGenieAnim(hWnd, false, iconRc, OpenDurationMs(), nullptr, true);
    } else {
        SpawnGpuRectAnim(hWnd, OpenAnimKind(openStyle), iconRc, OpenDurationMs());
    }
}

LRESULT WindowAnimator::OnHookClosePrep(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return 0;
    const CloseAnimStyle closeStyle = CurrentCloseStyle();
    if (closeStyle == CloseAnimStyle::Off) return 0;
    {
        std::lock_guard<std::mutex> lock(m_activeMutex);
        if (m_activeHwnds.count(hWnd) > 0) return 0;
    }

    const ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_recentCloseMutex);
        m_recentHookCloses[hWnd] = now;
        for (auto it = m_recentHookCloses.begin(); it != m_recentHookCloses.end();) {
            if (now - it->second > 2500) {
                it = m_recentHookCloses.erase(it);
            } else {
                ++it;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_seenMutex);
        m_seenOpenHwnds.erase(hWnd);
    }

    RECT liveRc{};
    const bool hasLive = GetLiveVisualRect(hWnd, &liveRc);
    Snapshot snap;
    bool haveSnap = false;
    if (hasLive && GetForegroundWindow() == hWnd) {
        haveSnap = CaptureScreenRectBgra(hWnd, liveRc, snap);
    }
    if (!haveSnap) {
        haveSnap = TakeCloseSnapshot(hWnd, snap, !hasLive);
        if (haveSnap && hasLive) snap.rect = liveRc;
    }
    if (!haveSnap && hasLive) {
        haveSnap = CaptureScreenRectBgra(hWnd, liveRc, snap);
    }
    if (!haveSnap) return 0;

    auto ready = std::make_shared<CloseReadySignal>();
    SpawnCloseGpuAnim(std::move(snap), closeStyle, CloseDurationMs(), ready);
    ready->WaitMs(80);
    return 1;
}

void WindowAnimator::HookThreadMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    m_hookThreadId.store(GetCurrentThreadId(), std::memory_order_release);

    if (m_hookRunning.load(std::memory_order_acquire)) {
        StartCwpHookOnThread();
        m_hookObj = SetWinEventHook(
            EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE,
            nullptr, WinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        m_hookSys = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND,
            nullptr, WinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        while (m_hookRunning.load(std::memory_order_acquire) &&
               GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_TIMER && msg.hwnd == nullptr &&
                msg.wParam == m_watchdogTimerId) {
                SweepStalePreHidden();
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (m_watchdogTimerId != 0) {
        KillTimer(nullptr, m_watchdogTimerId);
        m_watchdogTimerId = 0;
    }
    if (m_hookObj) {
        UnhookWinEvent(m_hookObj);
        m_hookObj = nullptr;
    }
    if (m_hookSys) {
        UnhookWinEvent(m_hookSys);
        m_hookSys = nullptr;
    }
    StopCwpHookOnThread();
    m_hookThreadId.store(0, std::memory_order_release);
}

void WindowAnimator::SweepStalePreHidden() {
    const ULONGLONG now = GetTickCount64();
    std::vector<HWND> toRestore;
    bool emptyAfter = false;
    {
        std::lock_guard<std::mutex> lock(m_preHideMutex);
        for (auto it = m_preHiddenCreate.begin(); it != m_preHiddenCreate.end();) {
            HWND h = it->first;
            if (!IsWindow(h) || (now - it->second) >= 1200) {
                toRestore.push_back(h);
                it = m_preHiddenCreate.erase(it);
            } else {
                ++it;
            }
        }
        emptyAfter = m_preHiddenCreate.empty();
    }

    for (HWND h : toRestore) {
        bool active = false;
        {
            std::lock_guard<std::mutex> lock(m_activeMutex);
            active = m_activeHwnds.count(h) > 0;
        }
        if (!active) RestoreWindowAfterAnim(h);
    }

    if (emptyAfter && m_watchdogTimerId != 0) {
        KillTimer(nullptr, m_watchdogTimerId);
        m_watchdogTimerId = 0;
    }
}

bool WindowAnimator::IsEligibleWindow(HWND hWnd, bool allowIconic) const {
    if (!hWnd || !IsWindow(hWnd)) return false;
    if (GetAncestor(hWnd, GA_ROOT) != hWnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    const LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if (style & WS_CHILD) return false;
    if (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
    if ((style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0) return false;
    if (!allowIconic && IsIconic(hWnd)) return false;
    if (IsExcludedWindowClass(hWnd)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    RECT rc{};
    if (!GetWindowRect(hWnd, &rc)) return false;
    if (!allowIconic) {
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w < 160 || h < 120) return false;
        if (IsFullscreenWindow(hWnd, rc)) return false;
    } else {
        WINDOWPLACEMENT wp{sizeof(wp)};
        if (GetWindowPlacement(hWnd, &wp) && IsFullscreenWindow(hWnd, wp.rcNormalPosition)) {
            return false;
        }
    }
    return true;
}

bool WindowAnimator::GetTargetIconRect(HWND hWnd, const RECT& winRect, RECT* outRect,
                                       bool allowCursorTrayFallback) const {
    if (!outRect) return false;
    {
        std::lock_guard<std::mutex> lock(m_dockCbMutex);
        if (m_dockIconProvider && m_dockIconProvider(hWnd, outRect)) {
            if (outRect->right > outRect->left && outRect->bottom > outRect->top) {
                return true;
            }
        }
    }

    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    const bool hasMon = mon && GetMonitorInfoW(mon, &mi);

    if (allowCursorTrayFallback && hasMon) {
        POINT pt{};
        if (GetCursorPos(&pt) && PtInRect(&mi.rcMonitor, pt) && pt.y <= mi.rcMonitor.top + 220) {
            *outRect = {pt.x - 16, pt.y - 16, pt.x + 16, pt.y + 16};
            return true;
        }
    }

    if (!hasMon) {
        const int cx = (winRect.left + winRect.right) / 2;
        *outRect = {cx - 24, winRect.bottom - 52, cx + 24, winRect.bottom - 4};
        return true;
    }
    const int cx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    const int by = mi.rcMonitor.bottom - 10;
    *outRect = {cx - 24, by - 48, cx + 24, by};
    return true;
}

bool WindowAnimator::TryBeginAnim(HWND hWnd) {
    {
        std::lock_guard<std::mutex> lock(m_activeMutex);
        if (m_activeHwnds.count(hWnd) > 0) return false;
        m_activeHwnds.insert(hWnd);
    }
    if (m_ipcHwnd && IsWindow(m_ipcHwnd)) {
        PostMessageW(m_ipcHwnd, WM_MACANIM_CANCEL_IDLE_RELEASE, 0, 0);
    }
    return true;
}

void WindowAnimator::EndAnim(HWND hWnd) {
    {
        std::lock_guard<std::mutex> lock(m_activeMutex);
        m_activeHwnds.erase(hWnd);
    }
    if (m_activeThreads.load(std::memory_order_acquire) <= 1) {
        if (!m_enabled.load(std::memory_order_acquire)) {
            SharedGpu().Release();
        } else if (m_ipcHwnd && IsWindow(m_ipcHwnd)) {
            PostMessageW(m_ipcHwnd, WM_MACANIM_SCHED_IDLE_RELEASE, 0, 0);
        }
    }
}

namespace {
// True when the composed capture differs from the bare desktop by more than a few pixels.
bool PixelsDiffer(const uint8_t* a, const uint8_t* b, size_t total) {
    if (!a || !b) return true;
    const size_t step = std::max<size_t>(1, total / 4096);
    size_t diff = 0, n = 0;
    for (size_t i = 0; i < total; i += step, n++) {
        uint32_t x, y;
        memcpy(&x, a + i * 4, 4);
        memcpy(&y, b + i * 4, 4);
        const uint32_t m = x ^ y;
        if ((m & 0xFF) > 8 || ((m >> 8) & 0xFF) > 8 || ((m >> 16) & 0xFF) > 8) diff++;
    }
    return diff * 200 > n;  // > 0.5 %
}
}  // namespace

// Glass windows (HyperGlass underlay, DWM Acrylic) have no opaque backing of their own: the final
// look exists only once DWM composes them, so PrintWindow yields the chrome over black and the
// open animation plays on a black card. While the window is cloaked for its open animation:
// cover its rect with an opaque, capture-excluded window showing the desktop, uncloak the real
// window for a few frames beneath that cover, capture the composed screen rect (the cover is
// invisible to captures, the finished window is not), cloak it again. The ghost then animates
// the exact pixels the window will have when it appears.
bool WindowAnimator::CaptureCompositedGlass(HWND hWnd, const RECT& extRc, Snapshot& outSnap) {
    static const UINT kExposeMsg = RegisterWindowMessageW(kAnimHookGlassExposeMsg);
    if (!kExposeMsg) return false;
    const double start = QpcSeconds();
    // Cover the FULL GetWindowRect plus a DPI-scaled DWM drop-shadow margin, not just the visible
    // frame bounds: on Win11 (especially 150%+ DPI), DWM paints a wide translucent shadow/border
    // halo outside DWMWA_EXTENDED_FRAME_BOUNDS that would flash before the animation starts.
    RECT winRc{};
    if (!GetWindowRect(hWnd, &winRc)) return false;
    RECT padRc = winRc;
    const UINT winDpi = GetDpiForWindow(hWnd);
    const float dpiScale = (winDpi > 0) ? (static_cast<float>(winDpi) / 96.0f) : 1.0f;
    const int kPad = std::max(80, static_cast<int>(std::lround(80.0f * dpiScale)));
    padRc.left -= kPad;
    padRc.top -= kPad;
    padRc.right += kPad;
    padRc.bottom += kPad;
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromRect(&winRc, MONITOR_DEFAULTTONEAREST), &mi)) {
        padRc.left = std::max(padRc.left, mi.rcMonitor.left);
        padRc.top = std::max(padRc.top, mi.rcMonitor.top);
        padRc.right = std::min(padRc.right, mi.rcMonitor.right);
        padRc.bottom = std::min(padRc.bottom, mi.rcMonitor.bottom);
    }
    Snapshot coverSnap;
    if (!CaptureScreenRectBgra(hWnd, padRc, coverSnap)) return false;
    const int cw = coverSnap.width;
    const int ch = coverSnap.height;
    const int w = extRc.right - extRc.left;
    const int h = extRc.bottom - extRc.top;
    const int offX = extRc.left - padRc.left;
    const int offY = extRc.top - padRc.top;
    if (w < 64 || h < 64 || offX < 0 || offY < 0 || offX + w > cw || offY + h > ch) return false;

    EnsureGhostClassRegistered();
    HWND cover = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
        kGhostClass, L"", WS_POPUP, padRc.left, padRc.top, cw, ch, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    bool coverShown = false;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = cover ? CreateCompatibleDC(screenDc) : nullptr;
    void* bits = nullptr;
    HBITMAP bmp = nullptr;
    HBITMAP oldBmp = nullptr;
    if (memDc) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = cw;
        bmi.bmiHeader.biHeight = -ch;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        bmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits) {
            memcpy(bits, coverSnap.bgra.data(), coverSnap.bgra.size());
            oldBmp = static_cast<HBITMAP>(SelectObject(memDc, bmp));
        }
    }
    if (bmp && bits) {
        SetWindowDisplayAffinity(cover, WDA_EXCLUDEFROMCAPTURE);
        POINT pt{padRc.left, padRc.top};
        SIZE sz{cw, ch};
        POINT src{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, 0};
        coverShown = UpdateLayeredWindow(cover, screenDc, &pt, &sz, memDc, &src, 0, &bf, ULW_OPAQUE) != FALSE;
    }
    if (oldBmp) SelectObject(memDc, oldBmp);
    if (bmp) DeleteObject(bmp);
    if (memDc) DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    if (!coverShown) {
        if (cover) DestroyWindow(cover);
        return false;
    }
    BOOL noTrans = TRUE;
    DwmSetWindowAttribute(cover, DWMWA_TRANSITIONS_FORCEDISABLED, &noTrans, sizeof(noTrans));
    DWORD noRound = 1;  // DWMWCP_DONOTROUND
    DwmSetWindowAttribute(cover, static_cast<DWMWINDOWATTRIBUTE>(33), &noRound, sizeof(noRound));
    ShowWindow(cover, SW_SHOWNOACTIVATE);
    DwmFlush();
    DwmFlush();

    auto send = [&](int phase) {
        DWORD_PTR res = 0;
        return SendMessageTimeoutW(hWnd, kExposeMsg, static_cast<WPARAM>(phase), 0, SMTO_NORMAL, 400, &res) != 0;
    };
    bool ok = false;
    if (send(0) && send(1)) {
        // HyperGlass: the blurred backdrop lives in the app's underlay window; phase 1 does not
        // return until the worker has presented + committed a glass frame while exposed, so the
        // underlay is on screen and current as soon as send(1) returns.
        if (GetPropW(hWnd, L"MacHgTransparent") != nullptr) {
            DWORD targetPid = 0;
            GetWindowThreadProcessId(hWnd, &targetPid);
            struct Finder { DWORD pid; bool seen; } finder{targetPid, false};
            const double underlayDeadline = QpcSeconds() + 0.40;
            while (!finder.seen && QpcSeconds() < underlayDeadline) {
                EnumWindows([](HWND w, LPARAM lp) -> BOOL {
                    auto* f = reinterpret_cast<Finder*>(lp);
                    WCHAR cls[64]{};
                    DWORD wPid = 0;
                    GetWindowThreadProcessId(w, &wPid);
                    if (GetClassNameW(w, cls, 64) && wcscmp(cls, L"MacIslandDock_HyperGlassUnderlay") == 0 &&
                        wPid == f->pid && IsWindowVisible(w)) {
                        f->seen = true;
                        return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&finder));
                if (!finder.seen) { DwmFlush(); Sleep(1); }
            }
            // A freshly shown DComp underlay can take two DWM compositions to appear; one flush
            // is not enough and the snapshot would catch the uncloaked window without its glass.
            DwmFlush();
            Sleep(10);
            DwmFlush();
        }
        DwmFlush();
        const double deadline = QpcSeconds() + 0.35;
        const size_t total = static_cast<size_t>(cw) * ch;
        while (QpcSeconds() < deadline) {
            DwmFlush();
            Snapshot s;
            if (CaptureScreenRectBgra(hWnd, padRc, s) && s.width == cw && s.height == ch &&
                PixelsDiffer(coverSnap.bgra.data(), s.bgra.data(), total)) {
                // The animator needs the visible frame bounds only; crop it out of the padded capture.
                outSnap.hwnd = hWnd;
                outSnap.rect = extRc;
                outSnap.width = w;
                outSnap.height = h;
                outSnap.bgra.resize(static_cast<size_t>(w) * h * 4);
                for (int y = 0; y < h; ++y) {
                    memcpy(outSnap.bgra.data() + static_cast<size_t>(y) * w * 4,
                           s.bgra.data() + (static_cast<size_t>(y + offY) * cw + offX) * 4,
                           static_cast<size_t>(w) * 4);
                }
                outSnap.capturedTick = s.capturedTick;
                ok = true;
                break;
            }
            Sleep(1);
        }
    }
    send(2);
    send(3);
    DwmFlush();
    DwmFlush();
    DestroyWindow(cover);
    TraceAnim(ok ? "glass_cap_ok" : "glass_cap_fail", hWnd,
              static_cast<int>((QpcSeconds() - start) * 1000.0));
    return ok;
}

bool WindowAnimator::CaptureWindowBgra(HWND hWnd, Snapshot& outSnap, bool allowFallbackBitBlt) {
    if (!hWnd || !IsWindow(hWnd) || IsIconic(hWnd)) return false;
    RECT winRc{};
    if (!GetWindowRect(hWnd, &winRc)) return false;
    const int rawW = winRc.right - winRc.left;
    const int rawH = winRc.bottom - winRc.top;
    if (rawW < 64 || rawH < 64 || static_cast<int64_t>(rawW) * rawH > kMaxCapturePixels) {
        return false;
    }

    RECT extRc = winRc;
    if (FAILED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &extRc, sizeof(extRc)))) {
        extRc = winRc;
    }
    extRc.left = std::clamp(extRc.left, winRc.left, winRc.right);
    extRc.top = std::clamp(extRc.top, winRc.top, winRc.bottom);
    extRc.right = std::clamp(extRc.right, extRc.left, winRc.right);
    extRc.bottom = std::clamp(extRc.bottom, extRc.top, winRc.bottom);
    int cropW = extRc.right - extRc.left;
    int cropH = extRc.bottom - extRc.top;
    if (cropW < 64 || cropH < 64) {
        extRc = winRc;
        cropW = rawW;
        cropH = rawH;
    }

    // Open animation of a glass/acrylic window (cloaked, prop set by ApplyMacLiquidGlassBackdrop):
    // take one composed capture of the finished window under a desktop-colored cover.
    DWORD cloakedState = 0;
    const bool isCloaked =
        SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloakedState, sizeof(cloakedState))) &&
        cloakedState != 0;
    if (isCloaked && GetPropW(hWnd, L"MacAnim_CompositeOpen") != nullptr &&
        CaptureCompositedGlass(hWnd, extRc, outSnap)) {
        return true;
    }

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = rawW;
    bmi.bmiHeader.biHeight = -rawH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(memDc, hBmp));

    BOOL ok = PrintWindow(hWnd, memDc, 0x00000002 /*PW_RENDERFULLCONTENT*/);
    bool nonZero = false;
    if (ok) {
        const auto* px = static_cast<const uint32_t*>(bits);
        const size_t total = static_cast<size_t>(rawW) * rawH;
        const size_t step = std::max<size_t>(1, total / 256);
        for (size_t i = 0; i < total; i += step) {
            if ((px[i] & 0x00FFFFFFu) != 0) {
                nonZero = true;
                break;
            }
        }
    }
    if ((!ok || !nonZero) && allowFallbackBitBlt) {
        ok = BitBlt(memDc, 0, 0, rawW, rawH, screenDc, winRc.left, winRc.top, SRCCOPY | CAPTUREBLT);
        nonZero = ok != FALSE;
    }

    if (ok && nonZero) {
        const int offX = extRc.left - winRc.left;
        const int offY = extRc.top - winRc.top;
        outSnap.hwnd = hWnd;
        outSnap.rect = extRc;
        outSnap.width = cropW;
        outSnap.height = cropH;
        outSnap.bgra.resize(static_cast<size_t>(cropW) * cropH * 4);

        const uint8_t* srcBytes = static_cast<const uint8_t*>(bits);
        uint8_t* dstBytes = outSnap.bgra.data();
        const size_t srcStride = static_cast<size_t>(rawW) * 4;
        const size_t dstStride = static_cast<size_t>(cropW) * 4;
        for (int y = 0; y < cropH; y++) {
            memcpy(dstBytes + y * dstStride,
                   srcBytes + (static_cast<size_t>(y + offY) * srcStride) + static_cast<size_t>(offX) * 4,
                   dstStride);
        }

        const bool isLayered = WasOriginallyLayered(hWnd);
        bool forceOpaque = !isLayered;
        if (isLayered) {
            bool anyAlpha = false;
            const auto* px = reinterpret_cast<const uint32_t*>(dstBytes);
            const size_t total = static_cast<size_t>(cropW) * cropH;
            const size_t step = std::max<size_t>(1, total / 256);
            for (size_t i = 0; i < total; i += step) {
                if ((px[i] & 0xFF000000u) != 0) {
                    anyAlpha = true;
                    break;
                }
            }
            if (!anyAlpha) forceOpaque = true;
        }
        if (forceOpaque) {
            auto* px = reinterpret_cast<uint32_t*>(dstBytes);
            const size_t total = static_cast<size_t>(cropW) * cropH;
            for (size_t i = 0; i < total; i++) {
                px[i] |= 0xFF000000u;
            }
        }
        outSnap.capturedTick = GetTickCount64();
    }

    SelectObject(memDc, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok && nonZero;
}

bool WindowAnimator::CaptureScreenRectBgra(HWND hWnd, const RECT& extRc, Snapshot& outSnap) {
    const int cropW = extRc.right - extRc.left;
    const int cropH = extRc.bottom - extRc.top;
    if (cropW < 64 || cropH < 64 || static_cast<int64_t>(cropW) * cropH > kMaxCapturePixels) {
        return false;
    }
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cropW;
    bmi.bmiHeader.biHeight = -cropH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(memDc, hBmp));
    const BOOL ok = BitBlt(memDc, 0, 0, cropW, cropH, screenDc, extRc.left, extRc.top,
                           SRCCOPY | CAPTUREBLT);
    if (ok) {
        outSnap.hwnd = hWnd;
        outSnap.rect = extRc;
        outSnap.width = cropW;
        outSnap.height = cropH;
        const size_t total = static_cast<size_t>(cropW) * cropH;
        outSnap.bgra.resize(total * 4);
        memcpy(outSnap.bgra.data(), bits, total * 4);
        auto* px = reinterpret_cast<uint32_t*>(outSnap.bgra.data());
        for (size_t i = 0; i < total; i++) {
            px[i] |= 0xFF000000u;
        }
        outSnap.capturedTick = GetTickCount64();
    }
    SelectObject(memDc, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok != FALSE;
}

void WindowAnimator::StoreCloseSnapshot(Snapshot&& snap) {
    if (snap.hwnd == nullptr || snap.bgra.empty() || snap.width <= 0 || snap.height <= 0) return;
    std::lock_guard<std::mutex> lock(m_closeMutex);
    for (auto it = m_closeCacheList.begin(); it != m_closeCacheList.end(); ++it) {
        if (it->hwnd == snap.hwnd) {
            *it = std::move(snap);
            return;
        }
    }
    if (m_closeCacheList.size() >= kCloseCacheCapacity) {
        m_closeCacheList.pop_front();
    }
    m_closeCacheList.push_back(std::move(snap));
}

bool WindowAnimator::TakeCloseSnapshot(HWND hWnd, Snapshot& outSnap, bool requireFreshIfNoLiveRect) {
    std::lock_guard<std::mutex> lock(m_closeMutex);
    const ULONGLONG now = GetTickCount64();
    for (auto it = m_closeCacheList.begin(); it != m_closeCacheList.end(); ++it) {
        if (it->hwnd == hWnd) {
            const bool fresh = (now - it->capturedTick <= kCloseCacheMaxAgeMs);
            if (!fresh && requireFreshIfNoLiveRect) {
                m_closeCacheList.erase(it);
                return false;
            }
            outSnap = std::move(*it);
            m_closeCacheList.erase(it);
            return true;
        }
    }
    return false;
}

bool WindowAnimator::PeekCloseSnapshot(HWND hWnd, Snapshot& outSnap) {
    std::lock_guard<std::mutex> lock(m_closeMutex);
    for (auto it = m_closeCacheList.begin(); it != m_closeCacheList.end(); ++it) {
        if (it->hwnd == hWnd && !it->bgra.empty() && it->width > 0 && it->height > 0) {
            outSnap.hwnd = it->hwnd;
            outSnap.rect = it->rect;
            outSnap.width = it->width;
            outSnap.height = it->height;
            outSnap.bgra = it->bgra;
            outSnap.capturedTick = it->capturedTick;
            return true;
        }
    }
    return false;
}

void WindowAnimator::ClearCloseSnapshots() {
    std::lock_guard<std::mutex> lock(m_closeMutex);
    m_closeCacheList.clear();
}

void WindowAnimator::CaptureCloseCandidateAsync(HWND hWnd) {
    if (!m_enabled.load(std::memory_order_acquire)) return;
    if (CurrentCloseStyle() == CloseAnimStyle::Off) return;
    if (!IsEligibleWindow(hWnd, false)) return;
    bool expected = false;
    if (!m_capturingClose.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this, hWnd]() {
        bool isHidden = false;
        {
            std::lock_guard<std::mutex> lock(m_hiddenMutex);
            isHidden = m_hiddenWindows.count(hWnd) > 0;
        }
        Snapshot snap;
        if (m_enabled.load(std::memory_order_acquire) &&
            CaptureWindowBgra(hWnd, snap, !isHidden)) {
            StoreCloseSnapshot(std::move(snap));
        }
        m_capturingClose.store(false, std::memory_order_release);
        m_activeThreads.fetch_sub(1, std::memory_order_acq_rel);
    }).detach();
}

void WindowAnimator::NotifyClose(HWND hWnd) {
    if (!m_enabled.load(std::memory_order_acquire)) return;
    if (CurrentCloseStyle() == CloseAnimStyle::Off) return;
    if (!IsEligibleWindow(hWnd, false)) return;
    Snapshot snap;
    if (CaptureWindowBgra(hWnd, snap, true)) {
        StoreCloseSnapshot(std::move(snap));
    }
}

bool ForceActivateWindow(HWND target) {
    if (!target || !IsWindow(target)) return false;
    DWORD targetPid = 0;
    const DWORD targetTid = GetWindowThreadProcessId(target, &targetPid);
    AllowSetForegroundWindow(targetPid ? targetPid : ASFW_ANY);

    if (IsIconic(target)) {
        ShowWindowAsync(target, SW_RESTORE);
    }

    // Fast path when caller already owns the foreground lock (e.g. Alt+Tab Commit before SW_HIDE).
    BringWindowToTop(target);
    SetForegroundWindow(target);

    if (GetForegroundWindow() != target) {
        const DWORD curTid = GetCurrentThreadId();
        const HWND fg = GetForegroundWindow();
        const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        const bool attFg = (fgTid && fgTid != curTid) && AttachThreadInput(curTid, fgTid, TRUE);
        const bool attTgt = (targetTid && targetTid != curTid && targetTid != fgTid) &&
                            AttachThreadInput(curTid, targetTid, TRUE);
        BringWindowToTop(target);
        if ((GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
            SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        }
        SetForegroundWindow(target);
        if (attTgt) AttachThreadInput(curTid, targetTid, FALSE);
        if (attFg) AttachThreadInput(curTid, fgTid, FALSE);
    }

    if (GetForegroundWindow() != target) {
        SwitchToThisWindow(target, TRUE);
        SetForegroundWindow(target);
    }

    if (GetForegroundWindow() == target) {
        if ((GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
            SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        }
        return true;
    }
    return false;
}

void WindowAnimator::NotifySwitch(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    if (!m_enabled.load(std::memory_order_acquire) ||
        !m_switchAnim.load(std::memory_order_acquire) ||
        !IsEligibleWindow(hWnd, false) ||
        hWnd == GetForegroundWindow()) {
        ForceActivateWindow(hWnd);
        return;
    }

    SetWindowTransitionsDisabled(hWnd, TRUE);
    const bool hidden = HideWindowForAnim(hWnd);
    ForceActivateWindow(hWnd);
    if (!hidden) return;

    RECT rc{};
    if (!GetLiveVisualRect(hWnd, &rc)) {
        RestoreWindowAfterAnim(hWnd);
        return;
    }
    SpawnGpuRectAnim(hWnd, kAnimKindSwitch, rc, std::min(220, OpenDurationMs()));
}

void WindowAnimator::NotifyDockMinimize(HWND hWnd) {
    const MinAnimStyle style = CurrentMinStyle();
    if (!m_enabled.load(std::memory_order_acquire) ||
        style == MinAnimStyle::Off ||
        !IsEligibleWindow(hWnd, false)) {
        ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    RECT winRc{};
    if (!GetLiveVisualRect(hWnd, &winRc)) {
        ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    Snapshot snap;
    const bool captured = CaptureWindowBgra(hWnd, snap, true);
    SetWindowTransitionsDisabled(hWnd, TRUE);
    HideWindowForAnim(hWnd);

    if (!captured) {
        RestoreWindowAfterAnim(hWnd);
        ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    RECT iconRc{};
    GetTargetIconRect(hWnd, winRc, &iconRc, false);
    const int minDur = MinDurationMs();
    if (style == MinAnimStyle::Genie) {
        SpawnGenieAnim(hWnd, true, iconRc, minDur, &snap, false, true);
    } else if (style == MinAnimStyle::OrigamiFold) {
        SpawnFoldAnim(hWnd, true, iconRc, minDur, &snap, true);
    } else if (style == MinAnimStyle::KdeGlide3D) {
        SpawnGpuRectAnim(hWnd, kAnimKindMinGlide3D, iconRc, minDur, &snap, true);
    } else if (style == MinAnimStyle::DockSpring) {
        SpawnGpuRectAnim(hWnd, kAnimKindMinZoom, iconRc, minDur, &snap, true);
    } else {
        SpawnGpuRectAnim(hWnd, kAnimKindMinScale, winRc, minDur, &snap, true);
    }
}

static void CleanupAnimResources(SharedGpuContext& gpu,
                                 ComPtr<IDCompositionTarget>& dcompTarget,
                                 ComPtr<IDCompositionVisual>& dcompVisual,
                                 ComPtr<IDXGISwapChain1>& swapChain,
                                 ComPtr<ID3D11RenderTargetView>& rtv,
                                 ComPtr<ID3D11Texture2D>& backBuf,
                                 ComPtr<ID3D11ShaderResourceView>& srv,
                                 ComPtr<ID3D11Texture2D>& srcTex) {
    std::lock_guard<std::mutex> lock(gpu.mtx);
    if (dcompVisual) dcompVisual->SetContent(nullptr);
    if (dcompTarget) dcompTarget->SetRoot(nullptr);
    if (gpu.dcomp) gpu.dcomp->Commit();
    if (gpu.ctx) {
        gpu.ctx->ClearState();
        gpu.ctx->Flush();
    }
    rtv.Reset();
    backBuf.Reset();
    swapChain.Reset();
    srv.Reset();
    srcTex.Reset();
    dcompVisual.Reset();
    dcompTarget.Reset();
}

void WindowAnimator::NotifyDockRestore(HWND hWnd) {
    const MinAnimStyle style = CurrentMinStyle();
    if (!m_enabled.load(std::memory_order_acquire) ||
        style == MinAnimStyle::Off ||
        !IsEligibleWindow(hWnd, true)) {
        ShowWindowAsync(hWnd, SW_RESTORE);
        ForceActivateWindow(hWnd);
        return;
    }
    WINDOWPLACEMENT wp{sizeof(wp)};
    RECT targetRc{};
    if (GetWindowPlacement(hWnd, &wp)) targetRc = wp.rcNormalPosition;
    RECT iconRc{};
    GetTargetIconRect(hWnd, targetRc, &iconRc, false);

    SetWindowTransitionsDisabled(hWnd, TRUE);
    const bool hidden = HideWindowForAnim(hWnd);
    ShowWindowAsync(hWnd, SW_RESTORE);
    ForceActivateWindow(hWnd);
    if (!hidden) return;

    const int minDur = MinDurationMs();
    if (style == MinAnimStyle::Genie) {
        SpawnGenieAnim(hWnd, false, iconRc, minDur, nullptr, false);
    } else if (style == MinAnimStyle::OrigamiFold) {
        SpawnFoldAnim(hWnd, false, iconRc, minDur, nullptr, false);
    } else if (style == MinAnimStyle::KdeGlide3D) {
        SpawnGpuRectAnim(hWnd, kAnimKindRestoreGlide3D, iconRc, minDur);
    } else if (style == MinAnimStyle::DockSpring) {
        SpawnGpuRectAnim(hWnd, kAnimKindRestoreZoom, iconRc, minDur);
    } else {
        SpawnGpuRectAnim(hWnd, kAnimKindRestoreScale, targetRc, minDur);
    }
}

void WindowAnimator::SpawnGpuRectAnim(HWND hWnd, int kind, const RECT& targetRect, int durationMs,
                                      Snapshot* preCaptured, bool minimizeAfterBegin) {
    const bool isMinimize =
        (kind == kAnimKindMinZoom || kind == kAnimKindMinScale || kind == kAnimKindMinGlide3D);
    if (!TryBeginAnim(hWnd)) {
        if (minimizeAfterBegin) ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    if (minimizeAfterBegin) {
        ShowWindowAsync(hWnd, SW_MINIMIZE);
    }

    Snapshot ownedSnap;
    bool hasPreCaptured = false;
    if (preCaptured && !preCaptured->bgra.empty() && preCaptured->width > 0 && preCaptured->height > 0) {
        ownedSnap = std::move(*preCaptured);
        hasPreCaptured = true;
    }

    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this, hWnd, kind, targetRect, durationMs, ownedSnap = std::move(ownedSnap),
                 hasPreCaptured, isMinimize]() mutable {
        struct Guard {
            WindowAnimator* self;
            HWND h;
            bool restored = false;
            bool openCounted = false;
            void ReleaseOpenCount() {
                if (openCounted) {
                    openCounted = false;
                    if (self->m_hookState) {
                        InterlockedDecrement(&self->m_hookState->activeOpenAnims);
                    }
                }
            }
            ~Guard() {
                ReleaseOpenCount();
                if (!restored || (IsWindow(h) &&
                                  ((GetPropW(h, L"MacAnim_Cloaked") != nullptr) ||
                                   (GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr)))) {
                    self->RestoreWindowAfterAnim(h);
                }
                self->EndAnim(h);
                self->m_activeThreads.fetch_sub(1, std::memory_order_acq_rel);
            }
        } guard{this, hWnd};

        EnsureGhostClassRegistered();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        const bool isRestore =
            (kind == kAnimKindRestoreZoom || kind == kAnimKindRestoreScale || kind == kAnimKindRestoreGlide3D);
        const bool isOpen =
            (kind == kAnimKindOpenPop || kind == kAnimKindOpenScale ||
             kind == kAnimKindOpenGlide3D || kind == kAnimKindOpenSheet3D || kind == kAnimKindOpenBloom);
        if ((isOpen || isRestore) && m_hookState) {
            InterlockedIncrement(&m_hookState->activeOpenAnims);
            guard.openCounted = true;
        }

        RECT winRc{};
        if (hasPreCaptured) {
            winRc = ownedSnap.rect;
        } else if (isRestore) {
            for (int i = 0; i < 12; i++) {
                if (!IsWindow(hWnd)) return;
                if (!IsIconic(hWnd) && GetLiveVisualRect(hWnd, &winRc)) break;
                DwmFlush();
            }
        } else {
            GetLiveVisualRect(hWnd, &winRc);
        }
        if (!IsWindow(hWnd) || (winRc.right - winRc.left) < 64 || (winRc.bottom - winRc.top) < 64) {
            return;
        }

        Snapshot snap;
        if (hasPreCaptured) {
            snap = std::move(ownedSnap);
        } else {
            bool captured = false;
            if (isOpen || isRestore) {
                const double capStart = QpcSeconds();
                const double capDeadline = capStart + 0.45;
                int reCloaked = 0;
                while (!captured && IsWindow(hWnd)) {
                    if (EnsureStillCloaked(hWnd)) reCloaked++;
                    if (IsWindowVisible(hWnd)) {
                        captured = CaptureWindowBgra(hWnd, snap, false);
                    }
                    if (!captured) {
                        if (QpcSeconds() >= capDeadline) break;
                        Sleep(4);
                    }
                }
                const int elapsedMs = static_cast<int>((QpcSeconds() - capStart) * 1000.0);
                TraceAnim(captured ? "cap_ok" : "cap_fail", hWnd, elapsedMs, reCloaked);
            } else {
                for (int i = 0; i < 2 && !captured; i++) {
                    if (!IsWindow(hWnd)) return;
                    captured = CaptureWindowBgra(hWnd, snap, false);
                    if (!captured && i + 1 < 2) DwmFlush();
                }
            }
            if (!captured) return;
        }

        auto& gpu = SharedGpu();
        if (!gpu.Ensure()) return;

        const bool useDockTarget =
            (kind == kAnimKindOpenPop || kind == kAnimKindMinZoom || kind == kAnimKindRestoreZoom);
        const bool is3D =
            (kind == kAnimKindOpenGlide3D || kind == kAnimKindOpenSheet3D ||
             kind == kAnimKindMinGlide3D || kind == kAnimKindRestoreGlide3D ||
             kind == kAnimKindSwitch);

        RECT bounds = snap.rect;
        if (useDockTarget) UnionRect(&bounds, &snap.rect, &targetRect);
        const int pad = is3D ? 48 : 36;
        const int gx = bounds.left - pad;
        const int gy = bounds.top - pad;
        const int gw = std::max(1, static_cast<int>(bounds.right - bounds.left) + pad * 2);
        const int gh = std::max(1, static_cast<int>(bounds.bottom - bounds.top) + pad * 2);

        HWND hGhost = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            kGhostClass, L"", WS_POPUP,
            gx, gy, gw, gh, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hGhost) return;
        // Keep animation ghosts out of every capture (WGC desktop mirror, screenshots, OBS).
        // A HyperGlass session started before the ghost was created cannot exclude it via
        // SetWindowExclusionList, and a captured ghost feeds the window's own gradient back
        // into the glass (frozen blue/indigo tint until the window is focused again).
        SetWindowDisplayAffinity(hGhost, WDA_EXCLUDEFROMCAPTURE);

        ComPtr<ID3D11Texture2D> srcTex;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<IDXGISwapChain1> swapChain;
        ComPtr<IDCompositionTarget> dcompTarget;
        ComPtr<IDCompositionVisual> dcompVisual;
        ComPtr<ID3D11Texture2D> backBuf;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11PixelShader> ps;

        bool gpuOk = false;
        {
            std::lock_guard<std::mutex> lock(gpu.mtx);
            ps = (kind == kAnimKindOpenBloom) ? gpu.psBloomIn : gpu.psPassthrough;

            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(snap.width);
            td.Height = static_cast<UINT>(snap.height);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{snap.bgra.data(), static_cast<UINT>(snap.width * 4), 0};

            DXGI_SWAP_CHAIN_DESC1 scd{};
            scd.Width = static_cast<UINT>(gw);
            scd.Height = static_cast<UINT>(gh);
            scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.BufferCount = 2;
            scd.SampleDesc.Count = 1;
            scd.Scaling = DXGI_SCALING_STRETCH;
            scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

            gpuOk = gpu.device && ps &&
                    SUCCEEDED(gpu.device->CreateTexture2D(&td, &sd, &srcTex)) &&
                    SUCCEEDED(gpu.device->CreateShaderResourceView(srcTex.Get(), nullptr, &srv)) &&
                    SUCCEEDED(gpu.dxgiFactory->CreateSwapChainForComposition(gpu.dxgiDevice.Get(), &scd, nullptr, &swapChain)) &&
                    SUCCEEDED(gpu.dcomp->CreateTargetForHwnd(hGhost, TRUE, &dcompTarget)) &&
                    SUCCEEDED(gpu.dcomp->CreateVisual(&dcompVisual)) &&
                    SUCCEEDED(dcompVisual->SetContent(swapChain.Get())) &&
                    SUCCEEDED(dcompTarget->SetRoot(dcompVisual.Get())) &&
                    SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) &&
                    SUCCEEDED(gpu.device->CreateRenderTargetView(backBuf.Get(), nullptr, &rtv));
        }

        if (!gpuOk) {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            return;
        }

        const float wL = static_cast<float>(snap.rect.left - gx);
        const float wT = static_cast<float>(snap.rect.top - gy);
        const float wR = static_cast<float>(snap.rect.right - gx);
        const float wB = static_cast<float>(snap.rect.bottom - gy);
        const float wCx = (wL + wR) * 0.5f;
        const float wCy = (wT + wB) * 0.5f;
        const float winW = static_cast<float>(snap.width);
        const float winH = static_cast<float>(snap.height);
        const float focal = std::max(winW, winH) * 1.45f;
        const float seed = MakeSeed(hWnd);

        const float iL = useDockTarget ? static_cast<float>(targetRect.left - gx) : wCx - winW * 0.44f;
        const float iT = useDockTarget ? static_cast<float>(targetRect.top - gy) : wCy - winH * 0.44f;
        const float iR = useDockTarget ? static_cast<float>(targetRect.right - gx) : wCx + winW * 0.44f;
        const float iB = useDockTarget ? static_cast<float>(targetRect.bottom - gy) : wCy + winH * 0.44f;

        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(gw), static_cast<float>(gh), 0.0f, 1.0f};
        const UINT stride = sizeof(AnimVertex);
        const UINT offset = 0;

        auto drawVerts = [&](const AnimVertex* verts4, float progress, float alpha) {
            std::lock_guard<std::mutex> lock(gpu.mtx);
            if (!gpu.ctx) return;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.quadVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                memcpy(mapped.pData, verts4, sizeof(AnimVertex) * 4);
                gpu.ctx->Unmap(gpu.quadVb.Get(), 0);
            }
            D3D11_MAPPED_SUBRESOURCE cbMap{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap))) {
                AnimCBData data{};
                data.progress = std::clamp(progress, 0.0f, 1.0f);
                data.alpha = std::clamp(alpha, 0.0f, 1.0f);
                data.width = static_cast<float>(gw);
                data.height = static_cast<float>(gh);
                data.winW = 1.0f;
                data.winH = 1.0f;
                data.cornerRad = 8.0f;
                data.seed = seed;
                data.winPxW = winW;
                data.winPxH = winH;
                memcpy(cbMap.pData, &data, sizeof(data));
                gpu.ctx->Unmap(gpu.cb.Get(), 0);
            }
            const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            gpu.ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            gpu.ctx->ClearRenderTargetView(rtv.Get(), clear);
            gpu.ctx->RSSetViewports(1, &vp);
            gpu.ctx->RSSetState(gpu.rast.Get());
            gpu.ctx->OMSetBlendState(gpu.blend.Get(), nullptr, 0xFFFFFFFF);
            gpu.ctx->IASetInputLayout(gpu.layout.Get());
            gpu.ctx->IASetVertexBuffers(0, 1, gpu.quadVb.GetAddressOf(), &stride, &offset);
            gpu.ctx->IASetIndexBuffer(gpu.quadIb.Get(), DXGI_FORMAT_R16_UINT, 0);
            gpu.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            gpu.ctx->VSSetShader(gpu.vs.Get(), nullptr, 0);
            gpu.ctx->PSSetShader(ps.Get(), nullptr, 0);
            gpu.ctx->PSSetShaderResources(0, 1, srv.GetAddressOf());
            gpu.ctx->PSSetSamplers(0, 1, gpu.sampler.GetAddressOf());
            gpu.ctx->PSSetConstantBuffers(0, 1, gpu.cb.GetAddressOf());
            gpu.ctx->DrawIndexed(6, 0, 0);
            swapChain->Present(0, 0);
            gpu.dcomp->Commit();
        };

        auto renderAt = [&](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            AnimVertex v[4]{};

            if (kind == kAnimKindOpenPop) {
                // MyDockFinder / macOS damped spring + graceful upward arc
                const float ePos = DampedSpring(t, 0.78f, 10.5f);
                const float arc = -18.0f * std::sin(t * kPi);
                const float l = Lerp(iL, wL, ePos);
                const float r = Lerp(iR, wR, ePos);
                const float top = Lerp(iT, wT, ePos) + arc;
                const float bot = Lerp(iB, wB, ePos) + arc;
                const float op = EaseOutCubic(std::clamp(t / 0.24f, 0.0f, 1.0f));
                WriteTiltedQuad(v, l, top, r, bot, 0.0f, (l + r) * 0.5f, (top + bot) * 0.5f, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, op);
            } else if (kind == kAnimKindOpenGlide3D) {
                // KDE Plasma Glide: 3D X-axis perspective tilt (+14 deg -> 0) + EaseOutExpo
                const float e = EaseOutExpo(t);
                const float s = Lerp(0.88f, 1.0f, e);
                const float dy = Lerp(-16.0f, 0.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                const float ang = Lerp(14.0f * kPi / 180.0f, 0.0f, e);
                const float op = EaseOutCubic(std::clamp(t / 0.48f, 0.0f, 1.0f));
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy,
                                ang, wCx, wCy + dy, focal, gw, gh, Lerp(0.92f, 1.0f, e), Lerp(1.04f, 1.0f, e));
                drawVerts(v, t, op);
            } else if (kind == kAnimKindOpenSheet3D) {
                // macOS Sheet Drop: 3D top-edge hinge swinging smoothly (-20 deg -> 0)
                const float e = DampedSpring(t, 0.85f, 9.8f);
                const float ang = Lerp(-20.0f * kPi / 180.0f, 0.0f, e);
                const float op = EaseOutCubic(std::clamp(t / 0.35f, 0.0f, 1.0f));
                WriteTiltedQuad(v, wL, wT, wR, wB, ang, wCx, wT, focal, gw, gh, 1.0f, Lerp(0.86f, 1.0f, std::clamp(e, 0.0f, 1.0f)));
                drawVerts(v, t, op);
            } else if (kind == kAnimKindOpenBloom) {
                const float e = EaseOutCubic(t);
                const float s = Lerp(0.95f, 1.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                WriteTiltedQuad(v, wCx - hw, wCy - hh, wCx + hw, wCy + hh, 0.0f, wCx, wCy, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, e, 1.0f);
            } else if (kind == kAnimKindMinZoom) {
                // Dock Spring Minimize: organic curved-arc glide (X leads slightly, Y arches)
                const float eX = EaseInOutQuart(t);
                const float eY = EaseInCubic(t);
                const float arc = -22.0f * std::sin(t * kPi);
                const float l = Lerp(wL, iL, eX);
                const float r = Lerp(wR, iR, eX);
                const float top = Lerp(wT, iT, eY) + arc;
                const float bot = Lerp(wB, iB, eY) + arc;
                const float op = 1.0f - EaseOutCubic(std::clamp((t - 0.42f) / 0.58f, 0.0f, 1.0f));
                WriteTiltedQuad(v, l, top, r, bot, 0.0f, (l + r) * 0.5f, (top + bot) * 0.5f, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, op);
            } else if (kind == kAnimKindMinGlide3D) {
                const float e = EaseInOutQuart(t);
                const float s = Lerp(1.0f, 0.86f, e);
                const float dy = Lerp(0.0f, 18.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                const float ang = Lerp(0.0f, -15.0f * kPi / 180.0f, e);
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy,
                                ang, wCx, wCy + dy, focal, gw, gh, Lerp(1.0f, 0.90f, e), Lerp(1.0f, 1.04f, e));
                drawVerts(v, t, 1.0f - EaseOutCubic(t));
            } else if (kind == kAnimKindMinScale) {
                const float e = EaseInOutCubic(t);
                const float s = Lerp(1.0f, 0.86f, e);
                const float dy = Lerp(0.0f, 14.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy, 0.0f, wCx, wCy + dy, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, 1.0f - e);
            } else if (kind == kAnimKindRestoreZoom) {
                const float ePos = DampedSpring(t, 0.80f, 10.2f);
                const float arc = -16.0f * std::sin(t * kPi);
                const float l = Lerp(iL, wL, ePos);
                const float r = Lerp(iR, wR, ePos);
                const float top = Lerp(iT, wT, ePos) + arc;
                const float bot = Lerp(iB, wB, ePos) + arc;
                const float op = EaseOutCubic(std::clamp(t / 0.34f, 0.0f, 1.0f));
                WriteTiltedQuad(v, l, top, r, bot, 0.0f, (l + r) * 0.5f, (top + bot) * 0.5f, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, op);
            } else if (kind == kAnimKindRestoreGlide3D) {
                const float e = EaseOutExpo(t);
                const float s = Lerp(0.86f, 1.0f, e);
                const float dy = Lerp(16.0f, 0.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                const float ang = Lerp(15.0f * kPi / 180.0f, 0.0f, e);
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy,
                                ang, wCx, wCy + dy, focal, gw, gh, Lerp(0.92f, 1.0f, e), Lerp(1.04f, 1.0f, e));
                drawVerts(v, t, EaseOutCubic(std::clamp(t / 0.45f, 0.0f, 1.0f)));
            } else if (kind == kAnimKindSwitch) {
                // Subtle KDE-inspired 3 deg 3D tilt-in + EaseOutExpo
                const float e = EaseOutExpo(t);
                const float s = Lerp(0.965f, 1.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                const float ang = Lerp(3.0f * kPi / 180.0f, 0.0f, e);
                WriteTiltedQuad(v, wCx - hw, wCy - hh, wCx + hw, wCy + hh,
                                ang, wCx, wCy, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, Lerp(0.55f, 1.0f, e));
            } else {
                // SpringScale (macOS Sequoia)
                const float e = DampedSpring(t, 0.84f, 10.0f);
                const float s = Lerp(0.88f, 1.0f, e);
                const float dy = Lerp(18.0f, 0.0f, e);
                const float hw = winW * 0.5f * s;
                const float hh = winH * 0.5f * s;
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy, 0.0f, wCx, wCy + dy, focal, gw, gh, 1.0f, 1.0f);
                drawVerts(v, t, EaseOutCubic(std::clamp(t / 0.42f, 0.0f, 1.0f)));
            }
        };

        renderAt(0.0f);
        if (!isMinimize && EnsureStillCloaked(hWnd)) {
            DwmFlush();
        }
        ShowWindow(hGhost, SW_SHOWNOACTIVATE);
        DwmFlush();

        const double startSec = QpcSeconds();
        double lastRenderSec = startSec;
        const int targetFps = EffectiveFpsForMonitor(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST));
        const double totalSec = std::max(0.08, static_cast<double>(durationMs) / 1000.0);
        for (;;) {
            if (!m_enabled.load(std::memory_order_acquire) || !IsWindow(hWnd)) break;
            const float t = static_cast<float>((QpcSeconds() - startSec) / totalSec);
            if (t >= 1.0f) break;
            renderAt(t);
            WaitNextAnimFrame(targetFps, lastRenderSec, startSec, totalSec);
        }

        if (!isMinimize && IsWindow(hWnd)) {
            AnimVertex finalV[4]{};
            WriteTiltedQuad(finalV, wL, wT, wR, wB, 0.0f, wCx, wCy, focal, gw, gh, 1.0f, 1.0f);
            drawVerts(finalV, 1.0f, 1.0f);
            guard.ReleaseOpenCount();
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
            // Let the re-revealed glass underlay be composited (two frames) before the ghost goes
            // away, otherwise one dark glass-less frame flashes at the end of the animation.
            DwmFlush();
            Sleep(8);
            DwmFlush();
            StoreCloseSnapshot(std::move(snap));
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
        } else {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            guard.ReleaseOpenCount();
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
        }
    }).detach();
}

void WindowAnimator::SpawnGenieAnim(HWND hWnd, bool minimize, const RECT& iconRect, int durationMs,
                                    Snapshot* preCaptured, bool isOpenLaunch, bool minimizeAfterBegin) {
    if (!TryBeginAnim(hWnd)) {
        if (minimizeAfterBegin) ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    if (minimizeAfterBegin) ShowWindowAsync(hWnd, SW_MINIMIZE);

    Snapshot ownedSnap;
    bool hasPreCaptured = false;
    if (preCaptured && !preCaptured->bgra.empty() && preCaptured->width > 0 && preCaptured->height > 0) {
        ownedSnap = std::move(*preCaptured);
        hasPreCaptured = true;
    }

    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this, hWnd, minimize, iconRect, durationMs, ownedSnap = std::move(ownedSnap),
                 hasPreCaptured, isOpenLaunch]() mutable {
        struct Guard {
            WindowAnimator* self;
            HWND h;
            bool restored = false;
            bool openCounted = false;
            void ReleaseOpenCount() {
                if (openCounted) {
                    openCounted = false;
                    if (self->m_hookState) {
                        InterlockedDecrement(&self->m_hookState->activeOpenAnims);
                    }
                }
            }
            ~Guard() {
                ReleaseOpenCount();
                if (!restored || (IsWindow(h) &&
                                  ((GetPropW(h, L"MacAnim_Cloaked") != nullptr) ||
                                   (GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr)))) {
                    self->RestoreWindowAfterAnim(h);
                }
                self->EndAnim(h);
                self->m_activeThreads.fetch_sub(1, std::memory_order_acq_rel);
            }
        } guard{this, hWnd};

        EnsureGhostClassRegistered();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        if (!minimize && m_hookState) {
            InterlockedIncrement(&m_hookState->activeOpenAnims);
            guard.openCounted = true;
        }

        RECT winRc{};
        if (hasPreCaptured) {
            winRc = ownedSnap.rect;
        } else if (!minimize) {
            for (int i = 0; i < 12; i++) {
                if (!IsWindow(hWnd)) return;
                if (!IsIconic(hWnd) && GetLiveVisualRect(hWnd, &winRc)) break;
                DwmFlush();
            }
        } else {
            GetLiveVisualRect(hWnd, &winRc);
        }
        if (!IsWindow(hWnd) || (winRc.right - winRc.left) < 64 || (winRc.bottom - winRc.top) < 64) {
            return;
        }

        Snapshot snap;
        if (hasPreCaptured) {
            snap = std::move(ownedSnap);
        } else {
            bool captured = false;
            const double capStart = QpcSeconds();
            const double capDeadline = capStart + 0.45;
            int reCloaked = 0;
            while (!captured && IsWindow(hWnd)) {
                if (EnsureStillCloaked(hWnd)) reCloaked++;
                if (IsWindowVisible(hWnd)) {
                    captured = CaptureWindowBgra(hWnd, snap, false);
                }
                if (!captured) {
                    if (QpcSeconds() >= capDeadline) break;
                    Sleep(4);
                }
            }
            const int elapsedMs = static_cast<int>((QpcSeconds() - capStart) * 1000.0);
            TraceAnim(captured ? "cap_ok" : "cap_fail", hWnd, elapsedMs, reCloaked);
            if (!captured) return;
        }

        auto& gpu = SharedGpu();
        if (!gpu.Ensure()) {
            guard.restored = true;
            EndAnim(hWnd);
            SpawnGpuRectAnim(hWnd,
                             minimize ? kAnimKindMinZoom
                                      : (isOpenLaunch ? kAnimKindOpenPop : kAnimKindRestoreZoom),
                             iconRect, durationMs, &snap);
            return;
        }

        RECT bounds{};
        UnionRect(&bounds, &snap.rect, &iconRect);
        const int gx = bounds.left - 8;
        const int gy = bounds.top - 8;
        const int gw = std::max(1, static_cast<int>(bounds.right - bounds.left) + 16);
        const int gh = std::max(1, static_cast<int>(bounds.bottom - bounds.top) + 16);

        HWND hGhost = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            kGhostClass, L"", WS_POPUP,
            gx, gy, gw, gh, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hGhost) return;
        // Keep animation ghosts out of every capture (WGC desktop mirror, screenshots, OBS).
        // A HyperGlass session started before the ghost was created cannot exclude it via
        // SetWindowExclusionList, and a captured ghost feeds the window's own gradient back
        // into the glass (frozen blue/indigo tint until the window is focused again).
        SetWindowDisplayAffinity(hGhost, WDA_EXCLUDEFROMCAPTURE);

        ComPtr<ID3D11Texture2D> srcTex;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<IDXGISwapChain1> swapChain;
        ComPtr<IDCompositionTarget> dcompTarget;
        ComPtr<IDCompositionVisual> dcompVisual;
        ComPtr<ID3D11Texture2D> backBuf;
        ComPtr<ID3D11RenderTargetView> rtv;

        bool gpuOk = false;
        {
            std::lock_guard<std::mutex> lock(gpu.mtx);
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(snap.width);
            td.Height = static_cast<UINT>(snap.height);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{snap.bgra.data(), static_cast<UINT>(snap.width * 4), 0};

            DXGI_SWAP_CHAIN_DESC1 scd{};
            scd.Width = static_cast<UINT>(gw);
            scd.Height = static_cast<UINT>(gh);
            scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.BufferCount = 2;
            scd.SampleDesc.Count = 1;
            scd.Scaling = DXGI_SCALING_STRETCH;
            scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

            gpuOk = gpu.device &&
                    SUCCEEDED(gpu.device->CreateTexture2D(&td, &sd, &srcTex)) &&
                    SUCCEEDED(gpu.device->CreateShaderResourceView(srcTex.Get(), nullptr, &srv)) &&
                    SUCCEEDED(gpu.dxgiFactory->CreateSwapChainForComposition(gpu.dxgiDevice.Get(), &scd, nullptr, &swapChain)) &&
                    SUCCEEDED(gpu.dcomp->CreateTargetForHwnd(hGhost, TRUE, &dcompTarget)) &&
                    SUCCEEDED(gpu.dcomp->CreateVisual(&dcompVisual)) &&
                    SUCCEEDED(dcompVisual->SetContent(swapChain.Get())) &&
                    SUCCEEDED(dcompTarget->SetRoot(dcompVisual.Get())) &&
                    SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) &&
                    SUCCEEDED(gpu.device->CreateRenderTargetView(backBuf.Get(), nullptr, &rtv));
        }

        if (!gpuOk) {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            return;
        }

        const float wL = static_cast<float>(snap.rect.left - gx);
        const float wT = static_cast<float>(snap.rect.top - gy);
        const float wR = static_cast<float>(snap.rect.right - gx);
        const float wB = static_cast<float>(snap.rect.bottom - gy);
        const float iL = static_cast<float>(iconRect.left - gx);
        const float iT = static_cast<float>(iconRect.top - gy);
        const float iR = static_cast<float>(iconRect.right - gx);
        const float iB = static_cast<float>(iconRect.bottom - gy);
        const bool dockBelow = (iconRect.top + iconRect.bottom) >= (snap.rect.top + snap.rect.bottom);

        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(gw), static_cast<float>(gh), 0.0f, 1.0f};
        const UINT stride = sizeof(AnimVertex);
        const UINT offset = 0;

        auto renderFrame = [&](float rawT) {
            // C² quintic SmootherStep for velvety macOS Genie curvature
            const float p = minimize ? rawT : (1.0f - SmootherStep(rawT));
            const float pinch = SmootherStep(std::min(1.0f, p / 0.44f));
            const float slide = std::clamp((p - 0.20f) / 0.80f, 0.0f, 1.0f);
            const float alpha = (p > 0.88f) ? std::clamp((1.0f - p) / 0.12f, 0.0f, 1.0f) : 1.0f;

            float topY = 0.0f, botY = 0.0f;
            if (dockBelow) {
                topY = Lerp(wT, iT, EaseInCubic(slide));
                botY = Lerp(wB, iB, pinch);
            } else {
                topY = Lerp(wT, iT, pinch);
                botY = Lerp(wB, iB, EaseInCubic(slide));
            }
            if (botY <= topY + 1.0f) botY = topY + 1.0f;

            std::lock_guard<std::mutex> lock(gpu.mtx);
            if (!gpu.ctx) return;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.genieVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                auto* verts = static_cast<AnimVertex*>(mapped.pData);
                const float spanY = dockBelow ? std::max(1.0f, iT - wT) : std::max(1.0f, wB - iB);
                for (int r = 0; r <= kGenieRows; r++) {
                    const float v = static_cast<float>(r) / static_cast<float>(kGenieRows);
                    const float y = Lerp(topY, botY, v);
                    const float tY = dockBelow
                                         ? std::clamp((y - wT) / spanY, 0.0f, 1.0f)
                                         : std::clamp((wB - y) / spanY, 0.0f, 1.0f);
                    const float s = CosineEase(tY) * pinch;
                    const float xL = Lerp(wL, iL, s);
                    const float xR = std::max(xL + 1.0f, Lerp(wR, iR, s));
                    // Subtle curvature bend shading makes the 3D funnel feel tangible
                    const float shade = 1.0f - 0.12f * std::sin(tY * kPi) * pinch;

                    const float ndcY = 1.0f - (y / static_cast<float>(gh)) * 2.0f;
                    const float ndcL = (xL / static_cast<float>(gw)) * 2.0f - 1.0f;
                    const float ndcR = (xR / static_cast<float>(gw)) * 2.0f - 1.0f;
                    verts[r * 2 + 0] = {ndcL, ndcY, 1.0f, 0.0f, v, shade};
                    verts[r * 2 + 1] = {ndcR, ndcY, 1.0f, 1.0f, v, shade};
                }
                gpu.ctx->Unmap(gpu.genieVb.Get(), 0);
            }

            D3D11_MAPPED_SUBRESOURCE cbMap{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap))) {
                AnimCBData data{};
                data.progress = p;
                data.alpha = alpha;
                data.width = static_cast<float>(gw);
                data.height = static_cast<float>(gh);
                data.winW = 1.0f;
                data.winH = 1.0f;
                data.cornerRad = 8.0f;
                data.winPxW = static_cast<float>(snap.width);
                data.winPxH = static_cast<float>(snap.height);
                memcpy(cbMap.pData, &data, sizeof(data));
                gpu.ctx->Unmap(gpu.cb.Get(), 0);
            }

            const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            gpu.ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            gpu.ctx->ClearRenderTargetView(rtv.Get(), clear);
            gpu.ctx->RSSetViewports(1, &vp);
            gpu.ctx->RSSetState(gpu.rast.Get());
            gpu.ctx->OMSetBlendState(gpu.blend.Get(), nullptr, 0xFFFFFFFF);
            gpu.ctx->IASetInputLayout(gpu.layout.Get());
            gpu.ctx->IASetVertexBuffers(0, 1, gpu.genieVb.GetAddressOf(), &stride, &offset);
            gpu.ctx->IASetIndexBuffer(gpu.genieIb.Get(), DXGI_FORMAT_R16_UINT, 0);
            gpu.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            gpu.ctx->VSSetShader(gpu.vs.Get(), nullptr, 0);
            gpu.ctx->PSSetShader(gpu.psPassthrough.Get(), nullptr, 0);
            gpu.ctx->PSSetShaderResources(0, 1, srv.GetAddressOf());
            gpu.ctx->PSSetSamplers(0, 1, gpu.sampler.GetAddressOf());
            gpu.ctx->PSSetConstantBuffers(0, 1, gpu.cb.GetAddressOf());
            gpu.ctx->DrawIndexed(kGenieRows * 6, 0, 0);
            swapChain->Present(0, 0);
            gpu.dcomp->Commit();
        };

        renderFrame(0.0f);
        if (!minimize && EnsureStillCloaked(hWnd)) {
            DwmFlush();
        }
        ShowWindow(hGhost, SW_SHOWNOACTIVATE);
        DwmFlush();

        const double startSec = QpcSeconds();
        double lastRenderSec = startSec;
        const int targetFps = EffectiveFpsForMonitor(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST));
        const double totalSec = std::max(0.14, static_cast<double>(durationMs) / 1000.0);
        for (;;) {
            if (!m_enabled.load(std::memory_order_acquire) || !IsWindow(hWnd)) break;
            const float rawT = static_cast<float>((QpcSeconds() - startSec) / totalSec);
            if (rawT >= 1.0f) break;
            renderFrame(rawT);
            WaitNextAnimFrame(targetFps, lastRenderSec, startSec, totalSec);
        }

        if (!minimize && IsWindow(hWnd)) {
            renderFrame(1.0f);
            guard.ReleaseOpenCount();
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
            // Let the re-revealed glass underlay be composited (two frames) before the ghost goes
            // away, otherwise one dark glass-less frame flashes at the end of the animation.
            DwmFlush();
            Sleep(8);
            DwmFlush();
            StoreCloseSnapshot(std::move(snap));
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
        } else {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            guard.ReleaseOpenCount();
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
        }
    }).detach();
}

void WindowAnimator::SpawnFoldAnim(HWND hWnd, bool minimize, const RECT& iconRect, int durationMs,
                                   Snapshot* preCaptured, bool minimizeAfterBegin) {
    if (!TryBeginAnim(hWnd)) {
        if (minimizeAfterBegin) ShowWindowAsync(hWnd, SW_MINIMIZE);
        return;
    }
    if (minimizeAfterBegin) ShowWindowAsync(hWnd, SW_MINIMIZE);

    Snapshot ownedSnap;
    bool hasPreCaptured = false;
    if (preCaptured && !preCaptured->bgra.empty() && preCaptured->width > 0 && preCaptured->height > 0) {
        ownedSnap = std::move(*preCaptured);
        hasPreCaptured = true;
    }

    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this, hWnd, minimize, iconRect, durationMs, ownedSnap = std::move(ownedSnap),
                 hasPreCaptured]() mutable {
        struct Guard {
            WindowAnimator* self;
            HWND h;
            bool restored = false;
            ~Guard() {
                if (!restored || (IsWindow(h) &&
                                  ((GetPropW(h, L"MacAnim_Cloaked") != nullptr) ||
                                   (GetPropW(h, L"MacAnim_AlphaCloaked") != nullptr)))) {
                    self->RestoreWindowAfterAnim(h);
                }
                self->EndAnim(h);
                self->m_activeThreads.fetch_sub(1, std::memory_order_acq_rel);
            }
        } guard{this, hWnd};

        EnsureGhostClassRegistered();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        RECT winRc{};
        if (hasPreCaptured) {
            winRc = ownedSnap.rect;
        } else if (!minimize) {
            for (int i = 0; i < 12; i++) {
                if (!IsWindow(hWnd)) return;
                if (!IsIconic(hWnd) && GetLiveVisualRect(hWnd, &winRc)) break;
                DwmFlush();
            }
        } else {
            GetLiveVisualRect(hWnd, &winRc);
        }
        if (!IsWindow(hWnd) || (winRc.right - winRc.left) < 64 || (winRc.bottom - winRc.top) < 64) {
            return;
        }

        Snapshot snap;
        if (hasPreCaptured) {
            snap = std::move(ownedSnap);
        } else {
            bool captured = false;
            for (int i = 0; i < 6 && !captured; i++) {
                if (!IsWindow(hWnd)) return;
                if (!IsWindowVisible(hWnd)) {
                    DwmFlush();
                    continue;
                }
                captured = CaptureWindowBgra(hWnd, snap, false);
                if (!captured && i + 1 < 6) DwmFlush();
            }
            if (!captured) return;
        }

        auto& gpu = SharedGpu();
        if (!gpu.Ensure()) return;

        RECT bounds{};
        UnionRect(&bounds, &snap.rect, &iconRect);
        const int pad = 48;
        const int gx = bounds.left - pad;
        const int gy = bounds.top - pad;
        const int gw = std::max(1, static_cast<int>(bounds.right - bounds.left) + pad * 2);
        const int gh = std::max(1, static_cast<int>(bounds.bottom - bounds.top) + pad * 2);

        HWND hGhost = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            kGhostClass, L"", WS_POPUP,
            gx, gy, gw, gh, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hGhost) return;
        // Keep animation ghosts out of every capture (WGC desktop mirror, screenshots, OBS).
        // A HyperGlass session started before the ghost was created cannot exclude it via
        // SetWindowExclusionList, and a captured ghost feeds the window's own gradient back
        // into the glass (frozen blue/indigo tint until the window is focused again).
        SetWindowDisplayAffinity(hGhost, WDA_EXCLUDEFROMCAPTURE);

        ComPtr<ID3D11Texture2D> srcTex;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<IDXGISwapChain1> swapChain;
        ComPtr<IDCompositionTarget> dcompTarget;
        ComPtr<IDCompositionVisual> dcompVisual;
        ComPtr<ID3D11Texture2D> backBuf;
        ComPtr<ID3D11RenderTargetView> rtv;

        bool gpuOk = false;
        {
            std::lock_guard<std::mutex> lock(gpu.mtx);
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(snap.width);
            td.Height = static_cast<UINT>(snap.height);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{snap.bgra.data(), static_cast<UINT>(snap.width * 4), 0};

            DXGI_SWAP_CHAIN_DESC1 scd{};
            scd.Width = static_cast<UINT>(gw);
            scd.Height = static_cast<UINT>(gh);
            scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.BufferCount = 2;
            scd.SampleDesc.Count = 1;
            scd.Scaling = DXGI_SCALING_STRETCH;
            scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

            gpuOk = gpu.device &&
                    SUCCEEDED(gpu.device->CreateTexture2D(&td, &sd, &srcTex)) &&
                    SUCCEEDED(gpu.device->CreateShaderResourceView(srcTex.Get(), nullptr, &srv)) &&
                    SUCCEEDED(gpu.dxgiFactory->CreateSwapChainForComposition(gpu.dxgiDevice.Get(), &scd, nullptr, &swapChain)) &&
                    SUCCEEDED(gpu.dcomp->CreateTargetForHwnd(hGhost, TRUE, &dcompTarget)) &&
                    SUCCEEDED(gpu.dcomp->CreateVisual(&dcompVisual)) &&
                    SUCCEEDED(dcompVisual->SetContent(swapChain.Get())) &&
                    SUCCEEDED(dcompTarget->SetRoot(dcompVisual.Get())) &&
                    SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) &&
                    SUCCEEDED(gpu.device->CreateRenderTargetView(backBuf.Get(), nullptr, &rtv));
        }

        if (!gpuOk) {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            return;
        }

        const float wL = static_cast<float>(snap.rect.left - gx);
        const float wT = static_cast<float>(snap.rect.top - gy);
        const float wR = static_cast<float>(snap.rect.right - gx);
        const float wB = static_cast<float>(snap.rect.bottom - gy);
        const float wCx = (wL + wR) * 0.5f;
        const float wCy = (wT + wB) * 0.5f;
        const float winW = static_cast<float>(snap.width);
        const float winH = static_cast<float>(snap.height);
        const float focal = std::max(winW, winH) * 1.40f;
        const float iCx = static_cast<float>(iconRect.left + iconRect.right) * 0.5f - gx;
        const float iCy = static_cast<float>(iconRect.top + iconRect.bottom) * 0.5f - gy;

        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(gw), static_cast<float>(gh), 0.0f, 1.0f};
        const UINT stride = sizeof(AnimVertex);
        const UINT offset = 0;

        auto renderFold = [&](float rawT) {
            const float p = minimize ? rawT : (1.0f - SmootherStep(rawT));
            const float foldT = EaseInOutQuart(std::min(1.0f, p / 0.65f));
            const float flyT = EaseInOutCubic(std::clamp((p - 0.35f) / 0.65f, 0.0f, 1.0f));
            const float ang = foldT * (62.0f * kPi / 180.0f);
            const float s = Lerp(1.0f, 0.16f, flyT);
            const float cx = Lerp(wCx, iCx, flyT);
            const float cy = Lerp(wCy, iCy, flyT);
            const float hw = winW * 0.5f * s;
            const float hh = winH * 0.5f * s;
            const float alpha = 1.0f - EaseOutCubic(std::clamp((p - 0.72f) / 0.28f, 0.0f, 1.0f));

            // 2 hinged panels folding inward toward the horizontal center crease
            const float topOuterZ = hh * std::sin(ang);
            const float topOuterY = cy - hh * std::cos(ang);
            const float botOuterZ = hh * std::sin(ang);
            const float botOuterY = cy + hh * std::cos(ang);
            const float creaseShade = Lerp(1.0f, 0.78f, foldT);
            const float outerShade = Lerp(1.0f, 1.06f, foldT);

            AnimVertex v[8]{};
            // Top half
            v[0] = MakeProjVertex(cx - hw, topOuterY, topOuterZ, cx, cy, focal, gw, gh, 0.0f, 0.0f, outerShade);
            v[1] = MakeProjVertex(cx + hw, topOuterY, topOuterZ, cx, cy, focal, gw, gh, 1.0f, 0.0f, outerShade);
            v[2] = MakeProjVertex(cx - hw, cy, 0.0f, cx, cy, focal, gw, gh, 0.0f, 0.5f, creaseShade);
            v[3] = MakeProjVertex(cx + hw, cy, 0.0f, cx, cy, focal, gw, gh, 1.0f, 0.5f, creaseShade);
            // Bottom half
            v[4] = MakeProjVertex(cx - hw, cy, 0.0f, cx, cy, focal, gw, gh, 0.0f, 0.5f, creaseShade);
            v[5] = MakeProjVertex(cx + hw, cy, 0.0f, cx, cy, focal, gw, gh, 1.0f, 0.5f, creaseShade);
            v[6] = MakeProjVertex(cx - hw, botOuterY, botOuterZ, cx, cy, focal, gw, gh, 0.0f, 1.0f, outerShade);
            v[7] = MakeProjVertex(cx + hw, botOuterY, botOuterZ, cx, cy, focal, gw, gh, 1.0f, 1.0f, outerShade);

            std::lock_guard<std::mutex> lock(gpu.mtx);
            if (!gpu.ctx) return;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.quadVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                memcpy(mapped.pData, v, sizeof(v));
                gpu.ctx->Unmap(gpu.quadVb.Get(), 0);
            }
            D3D11_MAPPED_SUBRESOURCE cbMap{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap))) {
                AnimCBData data{};
                data.progress = p;
                data.alpha = alpha;
                data.width = static_cast<float>(gw);
                data.height = static_cast<float>(gh);
                data.winW = 1.0f;
                data.winH = 1.0f;
                data.cornerRad = 8.0f;
                data.winPxW = winW;
                data.winPxH = winH;
                memcpy(cbMap.pData, &data, sizeof(data));
                gpu.ctx->Unmap(gpu.cb.Get(), 0);
            }
            const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            gpu.ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            gpu.ctx->ClearRenderTargetView(rtv.Get(), clear);
            gpu.ctx->RSSetViewports(1, &vp);
            gpu.ctx->RSSetState(gpu.rast.Get());
            gpu.ctx->OMSetBlendState(gpu.blend.Get(), nullptr, 0xFFFFFFFF);
            gpu.ctx->IASetInputLayout(gpu.layout.Get());
            gpu.ctx->IASetVertexBuffers(0, 1, gpu.quadVb.GetAddressOf(), &stride, &offset);
            gpu.ctx->IASetIndexBuffer(gpu.quadIb.Get(), DXGI_FORMAT_R16_UINT, 0);
            gpu.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            gpu.ctx->VSSetShader(gpu.vs.Get(), nullptr, 0);
            gpu.ctx->PSSetShader(gpu.psPassthrough.Get(), nullptr, 0);
            gpu.ctx->PSSetShaderResources(0, 1, srv.GetAddressOf());
            gpu.ctx->PSSetSamplers(0, 1, gpu.sampler.GetAddressOf());
            gpu.ctx->PSSetConstantBuffers(0, 1, gpu.cb.GetAddressOf());
            gpu.ctx->DrawIndexed(12, 0, 0);
            swapChain->Present(0, 0);
            gpu.dcomp->Commit();
        };

        renderFold(0.0f);
        ShowWindow(hGhost, SW_SHOWNOACTIVATE);
        DwmFlush();

        const double startSec = QpcSeconds();
        double lastRenderSec = startSec;
        const int targetFps = EffectiveFpsForMonitor(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST));
        const double totalSec = std::max(0.14, static_cast<double>(durationMs) / 1000.0);
        for (;;) {
            if (!m_enabled.load(std::memory_order_acquire) || !IsWindow(hWnd)) break;
            const float rawT = static_cast<float>((QpcSeconds() - startSec) / totalSec);
            if (rawT >= 1.0f) break;
            renderFold(rawT);
            WaitNextAnimFrame(targetFps, lastRenderSec, startSec, totalSec);
        }

        if (!minimize && IsWindow(hWnd)) {
            renderFold(1.0f);
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
            DwmFlush();
            StoreCloseSnapshot(std::move(snap));
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
        } else {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            RestoreWindowAfterAnim(hWnd);
            guard.restored = true;
        }
    }).detach();
}

void WindowAnimator::SpawnCloseGpuAnim(Snapshot&& snap, CloseAnimStyle style, int durationMs,
                                       std::shared_ptr<CloseReadySignal> ready) {
    if (style == CloseAnimStyle::Off || snap.width <= 0 || snap.height <= 0 || snap.bgra.empty()) {
        if (ready) ready->Signal();
        return;
    }
    m_activeThreads.fetch_add(1, std::memory_order_acq_rel);
    std::thread([this, s = std::move(snap), style, durationMs, ready]() mutable {
        struct Guard {
            WindowAnimator* self;
            std::shared_ptr<CloseReadySignal> sig;
            ~Guard() {
                if (sig) sig->Signal();
                if (self->m_activeThreads.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    if (!self->m_enabled.load(std::memory_order_acquire)) {
                        SharedGpu().Release();
                    } else if (self->m_ipcHwnd && IsWindow(self->m_ipcHwnd)) {
                        PostMessageW(self->m_ipcHwnd, WM_MACANIM_SCHED_IDLE_RELEASE, 0, 0);
                    }
                }
            }
        } guard{this, ready};

        EnsureGhostClassRegistered();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

        auto& gpu = SharedGpu();
        if (!gpu.Ensure()) return;

        int padL = 0, padT = 0, padR = 0, padB = 0;
        if (style == CloseAnimStyle::ThanosDust) {
            padT = 76;
            padR = 76;
        } else if (style == CloseAnimStyle::GlassShatter) {
            padL = 60;
            padT = 60;
            padR = 60;
            padB = 60;
        } else if (style == CloseAnimStyle::FireBurn) {
            padL = 24;
            padT = 64;
            padR = 24;
            padB = 12;
        } else if (style == CloseAnimStyle::KdeGlide3D || style == CloseAnimStyle::SpringFade) {
            padL = 40;
            padT = 40;
            padR = 40;
            padB = 40;
        }

        const int gx = s.rect.left - padL;
        const int gy = s.rect.top - padT;
        const int gw = s.width + padL + padR;
        const int gh = s.height + padT + padB;

        HWND hGhost = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            kGhostClass, L"", WS_POPUP,
            gx, gy, gw, gh, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hGhost) return;
        // Keep animation ghosts out of every capture (WGC desktop mirror, screenshots, OBS).
        // A HyperGlass session started before the ghost was created cannot exclude it via
        // SetWindowExclusionList, and a captured ghost feeds the window's own gradient back
        // into the glass (frozen blue/indigo tint until the window is focused again).
        SetWindowDisplayAffinity(hGhost, WDA_EXCLUDEFROMCAPTURE);

        ComPtr<ID3D11Texture2D> srcTex;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<IDXGISwapChain1> swapChain;
        ComPtr<IDCompositionTarget> dcompTarget;
        ComPtr<IDCompositionVisual> dcompVisual;
        ComPtr<ID3D11Texture2D> backBuf;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11PixelShader> ps;

        bool gpuOk = false;
        {
            std::lock_guard<std::mutex> lock(gpu.mtx);
            switch (style) {
                case CloseAnimStyle::Disintegration: ps = gpu.psDisintegrate; break;
                case CloseAnimStyle::ThanosDust:     ps = gpu.psThanosDust; break;
                case CloseAnimStyle::GlassShatter:   ps = gpu.psShatter; break;
                case CloseAnimStyle::RetroTvOff:     ps = gpu.psTvOff; break;
                case CloseAnimStyle::FireBurn:       ps = gpu.psFireBurn; break;
                default:                             ps = gpu.psPassthrough; break;
            }

            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(s.width);
            td.Height = static_cast<UINT>(s.height);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{s.bgra.data(), static_cast<UINT>(s.width * 4), 0};

            DXGI_SWAP_CHAIN_DESC1 scd{};
            scd.Width = static_cast<UINT>(gw);
            scd.Height = static_cast<UINT>(gh);
            scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.BufferCount = 2;
            scd.SampleDesc.Count = 1;
            scd.Scaling = DXGI_SCALING_STRETCH;
            scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

            gpuOk = gpu.device && ps &&
                    SUCCEEDED(gpu.device->CreateTexture2D(&td, &sd, &srcTex)) &&
                    SUCCEEDED(gpu.device->CreateShaderResourceView(srcTex.Get(), nullptr, &srv)) &&
                    SUCCEEDED(gpu.dxgiFactory->CreateSwapChainForComposition(gpu.dxgiDevice.Get(), &scd, nullptr, &swapChain)) &&
                    SUCCEEDED(gpu.dcomp->CreateTargetForHwnd(hGhost, TRUE, &dcompTarget)) &&
                    SUCCEEDED(gpu.dcomp->CreateVisual(&dcompVisual)) &&
                    SUCCEEDED(dcompVisual->SetContent(swapChain.Get())) &&
                    SUCCEEDED(dcompTarget->SetRoot(dcompVisual.Get())) &&
                    SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) &&
                    SUCCEEDED(gpu.device->CreateRenderTargetView(backBuf.Get(), nullptr, &rtv));
        }

        if (!gpuOk) {
            CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
            DestroyWindow(hGhost);
            return;
        }

        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(gw), static_cast<float>(gh), 0.0f, 1.0f};
        const UINT stride = sizeof(AnimVertex);
        const UINT offset = 0;
        const float seed = MakeSeed(s.hwnd);
        const float winW = static_cast<float>(s.width);
        const float winH = static_cast<float>(s.height);
        const float focal = std::max(winW, winH) * 1.45f;
        const float winX = static_cast<float>(padL) / static_cast<float>(gw);
        const float winY = static_cast<float>(padT) / static_cast<float>(gh);
        const float winUVw = winW / static_cast<float>(gw);
        const float winUVh = winH / static_cast<float>(gh);
        const float wL = static_cast<float>(padL);
        const float wT = static_cast<float>(padT);
        const float wR = wL + winW;
        const float wB = wT + winH;
        const float wCx = (wL + wR) * 0.5f;
        const float wCy = (wT + wB) * 0.5f;

        const int effDurationMs = (style == CloseAnimStyle::SpringFade || style == CloseAnimStyle::KdeGlide3D)
                                      ? std::min(250, durationMs)
                                      : (style == CloseAnimStyle::FireBurn ? std::max(durationMs, 380)
                                                                           : std::max(durationMs, 290));

        auto renderClose = [&](float t) {
            AnimVertex v[4]{};
            float alpha = 1.0f;

            if (style == CloseAnimStyle::SpringFade) {
                const float e = EaseOutExpo(t);
                const float sc = Lerp(1.0f, 0.88f, e);
                const float dy = Lerp(0.0f, 14.0f, e);
                const float hw = winW * 0.5f * sc;
                const float hh = winH * 0.5f * sc;
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy, 0.0f, wCx, wCy + dy, focal, gw, gh, 1.0f, 1.0f);
                alpha = 1.0f - e;
            } else if (style == CloseAnimStyle::KdeGlide3D) {
                const float e = EaseOutExpo(t);
                const float sc = Lerp(1.0f, 0.86f, e);
                const float dy = Lerp(0.0f, 18.0f, e);
                const float hw = winW * 0.5f * sc;
                const float hh = winH * 0.5f * sc;
                const float ang = Lerp(0.0f, -16.0f * kPi / 180.0f, e);
                WriteTiltedQuad(v, wCx - hw, wCy - hh + dy, wCx + hw, wCy + hh + dy,
                                ang, wCx, wCy + dy, focal, gw, gh, Lerp(1.0f, 0.90f, e), Lerp(1.0f, 1.04f, e));
                alpha = 1.0f - e;
            } else {
                v[0] = {-1.0f,  1.0f, 1.0f, 0.0f, 0.0f, 1.0f};
                v[1] = { 1.0f,  1.0f, 1.0f, 1.0f, 0.0f, 1.0f};
                v[2] = {-1.0f, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f};
                v[3] = { 1.0f, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
            }

            std::lock_guard<std::mutex> lock(gpu.mtx);
            if (!gpu.ctx) return;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.quadVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                memcpy(mapped.pData, v, sizeof(v));
                gpu.ctx->Unmap(gpu.quadVb.Get(), 0);
            }
            D3D11_MAPPED_SUBRESOURCE cbMap{};
            if (SUCCEEDED(gpu.ctx->Map(gpu.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap))) {
                AnimCBData data{};
                data.progress = t;
                data.alpha = alpha;
                data.width = static_cast<float>(gw);
                data.height = static_cast<float>(gh);
                data.winX = winX;
                data.winY = winY;
                data.winW = winUVw;
                data.winH = winUVh;
                data.cornerRad = 8.0f;
                data.seed = seed;
                data.winPxW = winW;
                data.winPxH = winH;
                memcpy(cbMap.pData, &data, sizeof(data));
                gpu.ctx->Unmap(gpu.cb.Get(), 0);
            }

            const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            gpu.ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            gpu.ctx->ClearRenderTargetView(rtv.Get(), clear);
            gpu.ctx->RSSetViewports(1, &vp);
            gpu.ctx->RSSetState(gpu.rast.Get());
            gpu.ctx->OMSetBlendState(gpu.blend.Get(), nullptr, 0xFFFFFFFF);
            gpu.ctx->IASetInputLayout(gpu.layout.Get());
            gpu.ctx->IASetVertexBuffers(0, 1, gpu.quadVb.GetAddressOf(), &stride, &offset);
            gpu.ctx->IASetIndexBuffer(gpu.quadIb.Get(), DXGI_FORMAT_R16_UINT, 0);
            gpu.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            gpu.ctx->VSSetShader(gpu.vs.Get(), nullptr, 0);
            gpu.ctx->PSSetShader(ps.Get(), nullptr, 0);
            gpu.ctx->PSSetShaderResources(0, 1, srv.GetAddressOf());
            gpu.ctx->PSSetSamplers(0, 1, gpu.sampler.GetAddressOf());
            gpu.ctx->PSSetConstantBuffers(0, 1, gpu.cb.GetAddressOf());
            gpu.ctx->DrawIndexed(6, 0, 0);
            swapChain->Present(0, 0);
            gpu.dcomp->Commit();
        };

        renderClose(0.0f);
        ShowWindow(hGhost, SW_SHOWNOACTIVATE);
        DwmFlush();
        if (ready) {
            ready->Signal();
            guard.sig.reset();
        }

        const double startSec = QpcSeconds();
        double lastRenderSec = startSec;
        const int targetFps = EffectiveFpsForMonitor(MonitorFromRect(&s.rect, MONITOR_DEFAULTTONEAREST));
        const double totalSec = std::max(0.10, static_cast<double>(effDurationMs) / 1000.0);
        for (;;) {
            if (!m_enabled.load(std::memory_order_acquire)) break;
            const float t = static_cast<float>((QpcSeconds() - startSec) / totalSec);
            if (t >= 1.0f) break;
            renderClose(t);
            WaitNextAnimFrame(targetFps, lastRenderSec, startSec, totalSec);
        }
        CleanupAnimResources(gpu, dcompTarget, dcompVisual, swapChain, rtv, backBuf, srv, srcTex);
        DestroyWindow(hGhost);
    }).detach();
}

void CALLBACK WindowAnimator::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                           LONG idObject, LONG idChild, DWORD, DWORD) {
    WindowAnimator* self = g_animInstance;
    if (!self || !self->m_enabled.load(std::memory_order_acquire)) return;
    if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;

    if (event == EVENT_OBJECT_CREATE) {
        if (self->m_cwpHook.load(std::memory_order_acquire) != nullptr) return;
        const OpenAnimStyle openStyle = self->CurrentOpenStyle();
        if (openStyle == OpenAnimStyle::Off) return;
        if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == GetCurrentProcessId()) return;
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (style & WS_CHILD) return;
        if (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return;
        if ((style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0) return;
        if (IsExcludedWindowClass(hwnd)) return;

        SetWindowTransitionsDisabled(hwnd, TRUE);
        if (self->HideWindowForAnim(hwnd)) {
            std::lock_guard<std::mutex> lock(self->m_preHideMutex);
            self->m_preHiddenCreate[hwnd] = GetTickCount64();
            if (self->m_watchdogTimerId == 0) {
                self->m_watchdogTimerId = SetTimer(nullptr, 0, 400, nullptr);
            }
        }
        return;
    }

    if (event == EVENT_OBJECT_SHOW) {
        bool wasPreHidden = false;
        {
            std::lock_guard<std::mutex> lock(self->m_preHideMutex);
            wasPreHidden = (self->m_preHiddenCreate.erase(hwnd) > 0);
        }
        if (GetPropW(hwnd, L"MacAnim_Cloaked") != nullptr ||
            GetPropW(hwnd, L"MacAnim_SeenShown") != nullptr) {
            return;
        }
        if (!wasPreHidden && self->m_cwpHook.load(std::memory_order_acquire) != nullptr) {
            std::lock_guard<std::mutex> lock(self->m_seenMutex);
            self->m_seenOpenHwnds.insert(hwnd);
            return;
        }
        if (!self->IsEligibleWindow(hwnd, false)) {
            if (wasPreHidden) self->RestoreWindowAfterAnim(hwnd);
            return;
        }
        TraceAnim("winevent_show", hwnd, wasPreHidden ? 1 : 0, 0);
        SetWindowTransitionsDisabled(hwnd, TRUE);

        const OpenAnimStyle openStyle = self->CurrentOpenStyle();
        if (openStyle == OpenAnimStyle::Off) {
            if (wasPreHidden) self->RestoreWindowAfterAnim(hwnd);
            return;
        }
        bool isNew = false;
        {
            std::lock_guard<std::mutex> lock(self->m_seenMutex);
            if (self->m_seenOpenHwnds.insert(hwnd).second) isNew = true;
        }
        if (isNew) {
            {
                std::lock_guard<std::mutex> lock(self->m_activeMutex);
                if (self->m_activeHwnds.count(hwnd) > 0) return;
            }
            RECT winRc{};
            if (!GetLiveVisualRect(hwnd, &winRc)) {
                if (wasPreHidden) self->RestoreWindowAfterAnim(hwnd);
                return;
            }
            if (!self->HideWindowForAnim(hwnd)) return;

            RECT iconRc{};
            self->GetTargetIconRect(hwnd, winRc, &iconRc, true);
            if (openStyle == OpenAnimStyle::GenieFromDock) {
                self->SpawnGenieAnim(hwnd, false, iconRc, self->OpenDurationMs(), nullptr, true);
            } else {
                self->SpawnGpuRectAnim(hwnd, OpenAnimKind(openStyle), iconRc, self->OpenDurationMs());
            }
        } else if (wasPreHidden) {
            self->RestoreWindowAfterAnim(hwnd);
        }
        return;
    }

    if (event == EVENT_SYSTEM_MINIMIZESTART) {
        const MinAnimStyle minStyle = self->CurrentMinStyle();
        if (minStyle == MinAnimStyle::Off) return;
        {
            std::lock_guard<std::mutex> lock(self->m_activeMutex);
            if (self->m_activeHwnds.count(hwnd) > 0) return;
        }
        if (!self->IsEligibleWindow(hwnd, true)) return;

        Snapshot snap;
        bool haveSnap = self->PeekCloseSnapshot(hwnd, snap);
        RECT liveRc{};
        const bool hasLive = GetLiveVisualRect(hwnd, &liveRc);
        if (hasLive) {
            if (haveSnap) {
                snap.rect = liveRc;
            } else {
                haveSnap = self->CaptureWindowBgra(hwnd, snap, true);
            }
        }
        if (!haveSnap) return;

        if (!IsIconic(hwnd)) {
            SetWindowTransitionsDisabled(hwnd, TRUE);
            self->HideWindowForAnim(hwnd);
        }

        RECT iconRc{};
        self->GetTargetIconRect(hwnd, snap.rect, &iconRc, false);
        const int minDur = self->MinDurationMs();
        if (minStyle == MinAnimStyle::Genie) {
            self->SpawnGenieAnim(hwnd, true, iconRc, minDur, &snap, false);
        } else if (minStyle == MinAnimStyle::OrigamiFold) {
            self->SpawnFoldAnim(hwnd, true, iconRc, minDur, &snap, false);
        } else if (minStyle == MinAnimStyle::KdeGlide3D) {
            self->SpawnGpuRectAnim(hwnd, kAnimKindMinGlide3D, iconRc, minDur, &snap);
        } else if (minStyle == MinAnimStyle::DockSpring) {
            self->SpawnGpuRectAnim(hwnd, kAnimKindMinZoom, iconRc, minDur, &snap);
        } else {
            self->SpawnGpuRectAnim(hwnd, kAnimKindMinScale, snap.rect, minDur, &snap);
        }
        return;
    }

    if (event == EVENT_SYSTEM_MINIMIZEEND) {
        const MinAnimStyle minStyle = self->CurrentMinStyle();
        if (minStyle == MinAnimStyle::Off) return;
        {
            std::lock_guard<std::mutex> lock(self->m_activeMutex);
            if (self->m_activeHwnds.count(hwnd) > 0) return;
        }
        if (!self->IsEligibleWindow(hwnd, true)) return;

        WINDOWPLACEMENT wp{sizeof(wp)};
        RECT targetRc{};
        if (GetWindowPlacement(hwnd, &wp)) targetRc = wp.rcNormalPosition;
        RECT liveRc{};
        if (GetLiveVisualRect(hwnd, &liveRc)) targetRc = liveRc;
        RECT iconRc{};
        self->GetTargetIconRect(hwnd, targetRc, &iconRc, false);

        SetWindowTransitionsDisabled(hwnd, TRUE);
        if (!self->HideWindowForAnim(hwnd)) return;

        const int minDur = self->MinDurationMs();
        if (minStyle == MinAnimStyle::Genie) {
            self->SpawnGenieAnim(hwnd, false, iconRc, minDur, nullptr, false);
        } else if (minStyle == MinAnimStyle::OrigamiFold) {
            self->SpawnFoldAnim(hwnd, false, iconRc, minDur, nullptr, false);
        } else if (minStyle == MinAnimStyle::KdeGlide3D) {
            self->SpawnGpuRectAnim(hwnd, kAnimKindRestoreGlide3D, iconRc, minDur);
        } else if (minStyle == MinAnimStyle::DockSpring) {
            self->SpawnGpuRectAnim(hwnd, kAnimKindRestoreZoom, iconRc, minDur);
        } else {
            self->SpawnGpuRectAnim(hwnd, kAnimKindRestoreScale, targetRc, minDur);
        }
        return;
    }

    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        {
            std::lock_guard<std::mutex> lock(self->m_preHideMutex);
            self->m_preHiddenCreate.erase(hwnd);
        }
        const bool isIconic = (event == EVENT_OBJECT_HIDE && IsIconic(hwnd));
        if (event == EVENT_OBJECT_DESTROY || !isIconic) {
            std::lock_guard<std::mutex> lock(self->m_seenMutex);
            self->m_seenOpenHwnds.erase(hwnd);
        }
        if (isIconic) return;

        const CloseAnimStyle closeStyle = self->CurrentCloseStyle();
        if (closeStyle == CloseAnimStyle::Off) return;

        {
            const ULONGLONG now = GetTickCount64();
            std::lock_guard<std::mutex> lock(self->m_recentCloseMutex);
            auto it = self->m_recentHookCloses.find(hwnd);
            if (it != self->m_recentHookCloses.end() && (now - it->second) < 800) return;
        }
        {
            std::lock_guard<std::mutex> lock(self->m_activeMutex);
            if (self->m_activeHwnds.count(hwnd) > 0) return;
        }

        RECT liveRc{};
        const bool hasLive = GetLiveVisualRect(hwnd, &liveRc);
        Snapshot snap;
        if (!self->TakeCloseSnapshot(hwnd, snap, !hasLive)) {
            if (hasLive && IsWindowVisible(hwnd) && self->CaptureWindowBgra(hwnd, snap, true)) {
                // captured fresh
            } else {
                return;
            }
        }
        if (hasLive) snap.rect = liveRc;
        self->SpawnCloseGpuAnim(std::move(snap), closeStyle, self->CloseDurationMs());
        return;
    }

    if (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_MOVESIZEEND) {
        if (self->IsEligibleWindow(hwnd, false)) {
            SetWindowTransitionsDisabled(hwnd, TRUE);
            self->CaptureCloseCandidateAsync(hwnd);
        }
        return;
    }

    if (event == EVENT_SYSTEM_CAPTURESTART) {
        HWND fg = GetForegroundWindow();
        if (fg == hwnd && self->IsEligibleWindow(hwnd, false)) {
            POINT pt{};
            RECT rc{};
            if (GetCursorPos(&pt) && GetWindowRect(hwnd, &rc)) {
                if (pt.y >= rc.top - 4 && pt.y <= rc.top + 60 &&
                    pt.x >= rc.left && pt.x <= rc.right) {
                    self->CaptureCloseCandidateAsync(hwnd);
                }
            }
        }
        return;
    }
}
