#include "hyper_glass.h"

#include <d3d10.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <inspectable.h>
#include <shlobj.h>
#include <windows.graphics.capture.interop.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
#include <winrt/Windows.UI.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace hyperglass {
namespace {

constexpr uint32_t kShaderCacheMagic = 0x48475343u;  // 'HGSC'
constexpr uint32_t kShaderCacheVersion = 5u;
constexpr DWORD kWdaNone = 0u;
constexpr DWORD kWdaExcludeFromCapture = 0x00000011u;
constexpr DWORD kMaxLogBytes = 64u * 1024u;
constexpr PCWSTR kHgOverlayClass = L"MacIslandDock_HyperGlassUnderlay";


// Windows.Graphics.DirectX.Direct3D11 internal DXGI interop interface
constexpr GUID kIidDirect3DDxgiInterfaceAccess = {
    0xA9B3D012, 0x3DF2, 0x4EE3, {0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1}};
struct IDirect3DDxgiInterfaceAccess : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** p) = 0;
};

// Windows 11 24H2+ IDisplayGraphicsCaptureSession (per-session window exclusion list, keeps target visible to screenshots)
constexpr GUID kIidDisplayGraphicsCaptureSession = {
    0xBB91F61B, 0x218A, 0x587D, {0x85, 0x80, 0x27, 0x01, 0xA7, 0x4C, 0x05, 0x25}};
struct IDisplayGraphicsCaptureSession : public ::IInspectable {
    virtual HRESULT STDMETHODCALLTYPE SetWindowExclusionList(void* windows, uint64_t* result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindowExclusionList(void** result) = 0;
};

using CreateDirect3D11DeviceFromDXGIDeviceFn = HRESULT(WINAPI*)(IDXGIDevice*, ::IInspectable**);

CreateDirect3D11DeviceFromDXGIDeviceFn GetCreateD3D11WinrtDeviceFn() {
    static CreateDirect3D11DeviceFromDXGIDeviceFn s_fn = []() -> CreateDirect3D11DeviceFromDXGIDeviceFn {
        HMODULE h = GetModuleHandleW(L"d3d11.dll");
        if (!h) h = LoadLibraryW(L"d3d11.dll");
        return h ? reinterpret_cast<CreateDirect3D11DeviceFromDXGIDeviceFn>(
                       GetProcAddress(h, "CreateDirect3D11DeviceFromDXGIDevice"))
                 : nullptr;
    }();
    return s_fn;
}

uint64_t Fnv1a64(const char* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring GetLocalAppDir(bool ensureDir) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return L"";
    }
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring GetShaderCachePath(bool ensureDir) {
    std::wstring dir = GetLocalAppDir(ensureDir);
    return dir.empty() ? L"" : (dir + L"\\hyperglass_shaders.bin");
}

std::wstring GetLogPath(bool ensureDir) {
    std::wstring dir = GetLocalAppDir(ensureDir);
    return dir.empty() ? L"" : (dir + L"\\hyperglass.log");
}

std::mutex g_logMu;
std::unordered_set<uint64_t> g_loggedKeys;

void LogHgOnce(uint64_t key, const char* msg) {
    std::lock_guard<std::mutex> lock(g_logMu);
    if (!g_loggedKeys.insert(key).second) return;
    std::wstring path = GetLogPath(true);
    if (path.empty()) return;
    HANDLE hf = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(hf, nullptr);
    if (sz != INVALID_FILE_SIZE && sz < kMaxLogBytes) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char line[512]{};
        int n = std::snprintf(line, sizeof(line), "[%04u-%02u-%02u %02u:%02u:%02u] %s\r\n",
                              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
        if (n > 0) {
            DWORD wr = 0;
            WriteFile(hf, line, static_cast<DWORD>(n), &wr, nullptr);
        }
    }
    CloseHandle(hf);
}

void LogHgHrOnce(const char* stage, HRESULT hr, const wchar_t* adapterDesc = nullptr, const RECT* monRc = nullptr) {
    char descUtf8[160]{};
    if (adapterDesc && adapterDesc[0]) {
        WideCharToMultiByte(CP_UTF8, 0, adapterDesc, -1, descUtf8, static_cast<int>(sizeof(descUtf8) - 1), nullptr, nullptr);
    }
    char buf[384]{};
    if (monRc) {
        std::snprintf(buf, sizeof(buf), "%s hr=0x%08X adapter=\"%s\" mon=(%ld,%ld,%ld,%ld)",
                      stage, static_cast<unsigned>(hr), descUtf8,
                      monRc->left, monRc->top, monRc->right, monRc->bottom);
    } else {
        std::snprintf(buf, sizeof(buf), "%s hr=0x%08X adapter=\"%s\"",
                      stage, static_cast<unsigned>(hr), descUtf8);
    }
    uint64_t key = Fnv1a64(stage, std::strlen(stage)) ^ (static_cast<uint64_t>(static_cast<uint32_t>(hr)) * 0x9E3779B97F4A7C15ULL);
    LogHgOnce(key, buf);
}

bool SameLuid(const LUID& a, const LUID& b) {
    return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

bool IsWindowCloaked(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && (cloaked != 0);
}

RECT GetVisibleWindowRect(HWND hwnd) {
    RECT rc{};
    if (!hwnd || !IsWindow(hwnd)) return rc;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))) ||
        rc.right <= rc.left || rc.bottom <= rc.top) {
        GetWindowRect(hwnd, &rc);
    }
    return rc;
}

// Single self-contained HLSL source: fullscreen triangle VS + 13-tap Jimenez downsample PS
// + 9-tap tent upsample PS + dual-texture optical rounded-rect glass composite PS with
// exact SDF bevel normal, subtle chromatic dispersion, directional specular, and sliding lens.
const char kHyperGlassHlsl[] = R"HLSL(
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = p;
    return o;
}

Texture2D gTex      : register(t0);
Texture2D gSharpTex : register(t1);
SamplerState gSamp  : register(s0);

cbuffer GlassCB : register(b0) {
    float2 gTexelSize;     // 1/srcW, 1/srcH
    float2 gSizePx;        // output size in px
    float4 gTintColor;     // rgb + tint amount in w
    float4 gParams;        // x=frost, y=refraction, z=saturation, w=cornerRadiusPx
    float4 gLensRect;      // l, t, r, b in px
    float4 gLensParams;    // x=hasLens, y=lensRadiusPx, z=useClipRect, w=dpiScale
    float4 gClipRect;      // l, t, r, b in px
    float4 gGradC0;        // UltraGlass source: gradient stop 0 color
    float4 gGradC1;        // gradient stop 1 color
    float4 gGradC2;        // gradient stop 2 color
    float4 gGradMeta;      // x=stop count, y=intensity, z=angle radians, w=sidebar width in DIP
    float4 gSourceMix;     // x=generated source blend over the live desktop (0..1)
};

// 13-tap Jimenez dual-filter downsample
float4 PSDownsample(VSOut i) : SV_TARGET {
    float2 t = gTexelSize;
    float3 a = gTex.Sample(gSamp, i.uv + float2(-2.0, -2.0) * t).rgb;
    float3 b = gTex.Sample(gSamp, i.uv + float2( 0.0, -2.0) * t).rgb;
    float3 c = gTex.Sample(gSamp, i.uv + float2( 2.0, -2.0) * t).rgb;
    float3 d = gTex.Sample(gSamp, i.uv + float2(-1.0, -1.0) * t).rgb;
    float3 e = gTex.Sample(gSamp, i.uv + float2( 1.0, -1.0) * t).rgb;
    float3 f = gTex.Sample(gSamp, i.uv + float2(-2.0,  0.0) * t).rgb;
    float3 g = gTex.Sample(gSamp, i.uv).rgb;
    float3 h = gTex.Sample(gSamp, i.uv + float2( 2.0,  0.0) * t).rgb;
    float3 j = gTex.Sample(gSamp, i.uv + float2(-1.0,  1.0) * t).rgb;
    float3 k = gTex.Sample(gSamp, i.uv + float2( 1.0,  1.0) * t).rgb;
    float3 l = gTex.Sample(gSamp, i.uv + float2(-2.0,  2.0) * t).rgb;
    float3 m = gTex.Sample(gSamp, i.uv + float2( 0.0,  2.0) * t).rgb;
    float3 n = gTex.Sample(gSamp, i.uv + float2( 2.0,  2.0) * t).rgb;

    float3 col = g * 0.125;
    col += (d + e + j + k) * 0.125;
    col += (a + c + l + n) * 0.03125;
    col += (b + f + h + m) * 0.0625;
    return float4(col, 1.0);
}

// 9-tap tent upsample
float4 PSUpsample(VSOut i) : SV_TARGET {
    float2 t = gTexelSize;
    float3 c = 0.0;
    c += gTex.Sample(gSamp, i.uv + float2(-t.x, -t.y)).rgb * 1.0;
    c += gTex.Sample(gSamp, i.uv + float2( 0.0, -t.y)).rgb * 2.0;
    c += gTex.Sample(gSamp, i.uv + float2( t.x, -t.y)).rgb * 1.0;
    c += gTex.Sample(gSamp, i.uv + float2(-t.x,  0.0)).rgb * 2.0;
    c += gTex.Sample(gSamp, i.uv).rgb * 4.0;
    c += gTex.Sample(gSamp, i.uv + float2( t.x,  0.0)).rgb * 2.0;
    c += gTex.Sample(gSamp, i.uv + float2(-t.x,  t.y)).rgb * 1.0;
    c += gTex.Sample(gSamp, i.uv + float2( 0.0,  t.y)).rgb * 2.0;
    c += gTex.Sample(gSamp, i.uv + float2( t.x,  t.y)).rgb * 1.0;
    return float4(c / 16.0, 1.0);
}

// Keeps only pixels that differ between t0 and t1 (counted by an occlusion query, no output)
void PSDiff(VSOut i) {
    int3 p = int3(i.pos.xy, 0);
    if (all(gTex.Load(p).rgb == gSharpTex.Load(p).rgb)) discard;
}

float SdRoundBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float3 SampleMixed(float2 uv, float blurWeight) {
    float3 b = gTex.Sample(gSamp, uv).rgb;
    float3 s = gSharpTex.Sample(gSamp, uv).rgb;
    return lerp(s, b, blurWeight);
}

float4 PSComposite(VSOut i) : SV_TARGET {
    float2 px = i.uv * gSizePx;
    float4 box = (gLensParams.z > 0.5) ? gClipRect : float4(0.0, 0.0, gSizePx.x, gSizePx.y);
    float2 boxSize = max(box.zw - box.xy, float2(2.0, 2.0));
    float2 boxCenter = (box.xy + box.zw) * 0.5;
    float2 halfSz = boxSize * 0.5;
    float rad = min(gParams.w, min(halfSz.x, halfSz.y));
    float2 p = px - boxCenter;
    float d = SdRoundBox(p, halfSz, rad);
    float outerAlpha = saturate(1.0 - smoothstep(-0.6, 0.8, d));
    if (outerAlpha <= 0.002) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Exact SDF gradient normal for smooth rounded-corner refraction
    float dx = SdRoundBox(p + float2(1.0, 0.0), halfSz, rad) - d;
    float dy = SdRoundBox(p + float2(0.0, 1.0), halfSz, rad) - d;
    float2 nrm = float2(dx, dy);
    float nlen = length(nrm);
    nrm = (nlen > 0.0001) ? (nrm / nlen) : normalize(p + float2(0.0001, 0.0001));

    float shortSide = min(boxSize.x, boxSize.y);
    float s = gLensParams.w;
    float rimBandW = clamp(shortSide * 0.14, 12.0 * s, 44.0 * s);
    float edgeBand = smoothstep(rimBandW, 0.0, -d);

    float2 baseRef = nrm * (edgeBand * edgeBand) * gParams.y * 26.0 * s / max(gSizePx, float2(1.0, 1.0));
    float blurW = saturate(gParams.x * (1.0 - edgeBand * 0.45));

    // Subtle chromatic dispersion along beveled glass rim
    float2 uvR = saturate(i.uv - baseRef * 0.92);
    float2 uvG = saturate(i.uv - baseRef);
    float2 uvB = saturate(i.uv - baseRef * 1.08);
    float3 col;
    col.r = SampleMixed(uvR, blurW).r;
    col.g = SampleMixed(uvG, blurW).g;
    col.b = SampleMixed(uvB, blurW).b;

    // Saturation adjustment
    float lum = dot(col, float3(0.299, 0.587, 0.114));
    col = saturate(lerp(float3(lum, lum, lum), col, gParams.z));

    // Tint mix
    col = lerp(col, gTintColor.rgb, gTintColor.w * 0.48);

    // Directional top-left glass specular highlight + Fresnel rim
    float2 lightDir = normalize(float2(-0.55, -0.83));
    float specAlign = saturate(dot(nrm, lightDir) * 0.5 + 0.5);
    float rimLine = saturate(1.0 - abs(d / s + 1.0) / 1.9);
    float rimStrength = rimLine * (0.14 + 0.22 * gParams.y + 0.16 * specAlign);
    float topSheen = saturate(1.0 - (px.y - box.y) / max(boxSize.y * 0.35, 16.0 * s)) * 0.055;
    col += float3(rimStrength, rimStrength * 1.03, rimStrength * 1.08) + float3(topSheen, topSheen, topSheen * 1.06);

    // Optional sliding elevated inner lens (e.g. Alt+Tab active card)
    if (gLensParams.x > 0.5) {
        float2 lCenter = (gLensRect.xy + gLensRect.zw) * 0.5;
        float2 lHalf = max((gLensRect.zw - gLensRect.xy) * 0.5, float2(1.0, 1.0));
        float lRad = min(gLensParams.y, min(lHalf.x, lHalf.y));
        float ld = SdRoundBox(px - lCenter, lHalf, lRad);
        float lMask = saturate(1.0 - smoothstep(-0.5, 1.2, ld));
        if (lMask > 0.002) {
            float lRim = saturate(1.0 - abs(ld + 1.0) / 2.2);
            float3 lSharp = gSharpTex.Sample(gSamp, saturate(i.uv - (px - lCenter) * 0.00055)).rgb;
            float3 lMix = lerp(lSharp, col, 0.28);
            col = lerp(col, saturate(lMix * 1.15 + float3(0.08, 0.10, 0.15)), lMask * 0.85);
            col += float3(0.55, 0.74, 1.0) * lRim * 0.58;
        }
    }

    return float4(saturate(col) * outerAlpha, outerAlpha);
}

// UltraGlass source generator: paints the theme gradient over the dark glass base exactly like
// FillThemeGradientBackdrop does on the app side, plus a subtly highlighted sidebar band and fine
// noise. Running the full glass pipeline (frost blur, refraction, saturation, tint) over this
// source keeps every HyperGlass slider meaningful while the desktop stays completely hidden.
float4 PSSourceGen(VSOut i) : SV_TARGET {
    float2 px = i.uv * gSizePx;
    const float3 kBase = float3(0.043, 0.051, 0.070);  // 0x0B0D12 dark glass base
    int count = max(1, (int)gGradMeta.x);
    float alpha = clamp(gGradMeta.y * 1.20, 0.14, 0.56);

    // Linear gradient axis matching the app: center +/- dir, dir = (cos, sin) * size * 0.62.
    float2 dir = float2(cos(gGradMeta.z), sin(gGradMeta.z)) * gSizePx * 0.62;
    float len2 = max(dot(dir, dir), 1.0);
    float t = saturate(0.5 + 0.5 * dot(px - gSizePx * 0.5, dir) / len2);

    // Piecewise evaluation of the D2D gradient stops.
    float3 stopCol;
    float stopA;
    if (count == 1) {
        stopCol = lerp(gGradC0.rgb, kBase, t);
        stopA = lerp(alpha, alpha * 0.25, t);
    } else if (count == 2) {
        stopCol = lerp(gGradC0.rgb, gGradC1.rgb, t);
        stopA = alpha;
    } else {
        float t01 = saturate(t / 0.52);
        float t12 = saturate((t - 0.52) / 0.48);
        stopCol = (t < 0.52) ? lerp(gGradC0.rgb, gGradC1.rgb, t01)
                             : lerp(gGradC1.rgb, gGradC2.rgb, t12);
        stopA = (t < 0.52) ? lerp(alpha, alpha * 0.88, t01)
                           : lerp(alpha * 0.88, alpha, t12);
    }

    float3 src = lerp(kBase, stopCol, stopA);

    // Sidebar band: strongly pushed toward the second stop color (the vivid accent edge),
    // fading out toward the card boundary so the glass keeps its depth gradient.
    float sidebarPx = gGradMeta.w * gLensParams.w;
    if (sidebarPx > 1.0) {
        float3 sideCol = (count >= 2) ? gGradC1.rgb : gGradC0.rgb;
        float fade = saturate((sidebarPx - px.x) / max(sidebarPx * 0.30, 12.0));
        src = lerp(src, sideCol, 0.55 * fade);
    }

    // Fine static noise: after frost it melts away, so the Frost slider stays visible.
    float n = frac(sin(dot(px, float2(12.9898, 78.233))) * 43758.5453);
    src += (n - 0.5) * 0.046;
    // UltraGlass transparency: blend the generated theme source over the live desktop capture.
    // 0 -> pure frosted desktop, 1 -> opaque theme glass; the whole frost/tint pipeline below
    // still runs on the result so every HyperGlass slider remains meaningful.
    float3 desktop = gTex.Sample(gSamp, i.uv).rgb;
    return float4(lerp(desktop, saturate(src), saturate(gSourceMix.x)), 1.0);
}
)HLSL";

struct ShaderBlobs {
    std::vector<uint8_t> vs;
    std::vector<uint8_t> psDown;
    std::vector<uint8_t> psUp;
    std::vector<uint8_t> psComp;
    std::vector<uint8_t> psDiff;
    std::vector<uint8_t> psSrc;
};

struct alignas(16) GlassConstants {
    float texelSize[2];
    float sizePx[2];
    float tintColor[4];
    float params[4];
    float lensRect[4];
    float lensParams[4];
    float clipRect[4];
    float gradC0[4];
    float gradC1[4];
    float gradC2[4];
    float gradMeta[4];
    float sourceMix[4];
};

bool LoadShaderCache(uint64_t hash, ShaderBlobs& out) {
    std::wstring path = GetShaderCachePath(false);
    if (path.empty()) return false;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD magic = 0, ver = 0, got = 0;
    uint64_t fhash = 0;
    uint32_t lens[6]{};
    bool ok = ReadFile(hf, &magic, 4, &got, nullptr) && got == 4 && magic == kShaderCacheMagic &&
              ReadFile(hf, &ver, 4, &got, nullptr) && got == 4 && ver == kShaderCacheVersion &&
              ReadFile(hf, &fhash, 8, &got, nullptr) && got == 8 && fhash == hash &&
              ReadFile(hf, lens, sizeof(lens), &got, nullptr) && got == sizeof(lens);
    auto rd = [&](std::vector<uint8_t>& v, uint32_t n) {
        if (!ok || n == 0 || n > 1024 * 1024) { ok = false; return; }
        v.resize(n);
        ok = ReadFile(hf, v.data(), n, &got, nullptr) && got == n;
    };
    rd(out.vs, lens[0]);
    rd(out.psDown, lens[1]);
    rd(out.psUp, lens[2]);
    rd(out.psComp, lens[3]);
    rd(out.psDiff, lens[4]);
    rd(out.psSrc, lens[5]);
    CloseHandle(hf);
    return ok;
}

void SaveShaderCache(uint64_t hash, const ShaderBlobs& blobs) {
    std::wstring path = GetShaderCachePath(true);
    if (path.empty()) return;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    uint32_t lens[6] = {
        static_cast<uint32_t>(blobs.vs.size()),
        static_cast<uint32_t>(blobs.psDown.size()),
        static_cast<uint32_t>(blobs.psUp.size()),
        static_cast<uint32_t>(blobs.psComp.size()),
        static_cast<uint32_t>(blobs.psDiff.size()),
        static_cast<uint32_t>(blobs.psSrc.size()),
    };
    WriteFile(hf, &kShaderCacheMagic, 4, &wr, nullptr);
    WriteFile(hf, &kShaderCacheVersion, 4, &wr, nullptr);
    WriteFile(hf, &hash, 8, &wr, nullptr);
    WriteFile(hf, lens, sizeof(lens), &wr, nullptr);
    WriteFile(hf, blobs.vs.data(), lens[0], &wr, nullptr);
    WriteFile(hf, blobs.psDown.data(), lens[1], &wr, nullptr);
    WriteFile(hf, blobs.psUp.data(), lens[2], &wr, nullptr);
    WriteFile(hf, blobs.psComp.data(), lens[3], &wr, nullptr);
    WriteFile(hf, blobs.psDiff.data(), lens[4], &wr, nullptr);
    WriteFile(hf, blobs.psSrc.data(), lens[5], &wr, nullptr);
    CloseHandle(hf);
}

bool CompileOrLoadShaders(ShaderBlobs& out) {
    const uint64_t hash = Fnv1a64(kHyperGlassHlsl, std::strlen(kHyperGlassHlsl));
    if (LoadShaderCache(hash, out)) return true;

    HMODULE hComp = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!hComp) {
        LogHgOnce(0xDC47, "LoadLibrary(d3dcompiler_47.dll) failed");
        return false;
    }
    auto fnCompile = reinterpret_cast<pD3DCompile>(GetProcAddress(hComp, "D3DCompile"));
    if (!fnCompile) {
        LogHgOnce(0xDC48, "GetProcAddress(D3DCompile) failed");
        return false;
    }

    auto compile = [&](const char* entry, const char* target, std::vector<uint8_t>& dst) -> bool {
        ComPtr<ID3DBlob> code, errs;
        HRESULT hr = fnCompile(kHyperGlassHlsl, std::strlen(kHyperGlassHlsl), nullptr, nullptr, nullptr,
                               entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errs);
        if (FAILED(hr) || !code) {
            LogHgHrOnce(entry, hr);
            return false;
        }
        const auto* ptr = static_cast<const uint8_t*>(code->GetBufferPointer());
        dst.assign(ptr, ptr + code->GetBufferSize());
        return true;
    };

    bool ok = compile("VSMain", "vs_5_0", out.vs) &&
              compile("PSDownsample", "ps_5_0", out.psDown) &&
              compile("PSUpsample", "ps_5_0", out.psUp) &&
              compile("PSComposite", "ps_5_0", out.psComp) &&
              compile("PSDiff", "ps_5_0", out.psDiff) &&
              compile("PSSourceGen", "ps_5_0", out.psSrc);
    if (ok) SaveShaderCache(hash, out);
    return ok;
}

struct LocatedOutput {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    DXGI_ADAPTER_DESC1 adapterDesc{};
    DXGI_OUTPUT_DESC outputDesc{};
};

bool LocateMonitorAdapter(HMONITOR mon, LocatedOutput& out) {
    out = {};
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        LogHgHrOnce("CreateDXGIFactory1", hr);
        return false;
    }
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT ai = 0; factory->EnumAdapters1(ai, &adapter) != DXGI_ERROR_NOT_FOUND; ai++, adapter.Reset()) {
        DXGI_ADAPTER_DESC1 ad{};
        if (FAILED(adapter->GetDesc1(&ad))) continue;
        ComPtr<IDXGIOutput> output;
        for (UINT oi = 0; adapter->EnumOutputs(oi, &output) != DXGI_ERROR_NOT_FOUND; oi++, output.Reset()) {
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(output->GetDesc(&od)) && od.Monitor == mon) {
                out.adapter = adapter;
                out.output = output;
                out.adapterDesc = ad;
                out.outputDesc = od;
                return true;
            }
        }
    }
    LogHgHrOnce("LocateMonitorAdapter", DXGI_ERROR_NOT_FOUND);
    return false;
}

struct WinrtApartmentGuard {
    bool inited = false;
    WinrtApartmentGuard() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            inited = true;
        } catch (...) {
            inited = false;
        }
    }
    ~WinrtApartmentGuard() {
        if (inited) {
            try { winrt::uninit_apartment(); } catch (...) {}
        }
    }
};

}  // namespace

struct HyperGlassHost::Impl {
    HWND target = nullptr;
    HWND underlay = nullptr;
    bool useInlineTarget = false;
    std::atomic<bool> appliedWdaOnTarget{false};
    std::atomic<bool> fallbackWdaActive{false};  // DXGI fallback (no WGC): WDA exclusion is in effect
    std::atomic<bool> exposeLifted{false};       // open-animation composed capture: finder must be capturable
    std::atomic<bool> selfCaptureAllowed{false}; // UltraGlass: glass re-captures itself on purpose
    std::atomic<bool> exposeShown{false};     // underlay shown for the expose, even if DWM still reports cloaked
    std::atomic<uint64_t> renderGen{0};       // bumped after every Present + DComp commit
    RECT lastUiRc{};
    bool lastUiVisible = false;
    bool lastUiTopmost = false;

    // Shared state protected by mu
    std::mutex mu;
    HyperGlassParams params{};
    GlassCare care = GlassCare::Front;
    RECT targetRc{};
    bool dirtyParams = true;
    bool dirtyBounds = true;
    bool forceRender = false;
    bool prewarm = false;
    std::atomic<bool> stopFlag{false};
    HANDLE wakeEvent = nullptr;
    HANDLE initDoneEvent = nullptr;
    bool initOk = false;
    std::atomic<bool> presented{false};
    std::atomic<bool> inlineFailed{false};
    ULONGLONG hiddenSinceTick = 0;
    std::thread worker;

    // Worker-thread-only COM/WinRT resources
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    LUID adapterLuid{};
    std::wstring adapterName;
    ComPtr<IDCompositionDevice> dcomp;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID3D11RenderTargetView> swapRtv;

    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> psDown;
    ComPtr<ID3D11PixelShader> psUp;
    ComPtr<ID3D11PixelShader> psComp;
    ComPtr<ID3D11PixelShader> psDiff;
    ComPtr<ID3D11PixelShader> psSrc;   // UltraGlass theme source generator
    ComPtr<ID3D11Query> diffQuery;
    ComPtr<ID3D11SamplerState> samp;
    ComPtr<ID3D11Buffer> cb;

    // WGC (Windows 11 24H2+) per-session exclusion backend — keeps target visible to screenshots
    bool usingWgc = false;
    bool wgcUnsupported = false;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice wgcDevice{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem wgcItem{nullptr};  // outlives sessions: ~100 ms to create
    HMONITOR wgcItemMon = nullptr;
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool wgcPool{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession wgcSession{nullptr};
    winrt::event_token wgcFrameToken{};
    int wgcPoolW = 0;
    int wgcPoolH = 0;
    int lastWgcIntervalMs = 33;
    // Window set the active WGC session excludes (worker thread only): target/underlay when the
    // glass must not see itself, plus every animation ghost window currently on screen.
    bool wgcExclSelf = false;
    std::vector<HWND> wgcExclGhosts;

    // DXGI Desktop Duplication fallback
    ComPtr<IDXGIOutputDuplication> dupl;
    HMONITOR dupMon = nullptr;
    RECT monRc{};
    ComPtr<ID3D11Texture2D> mirrorTex;
    int mirrorW = 0;
    int mirrorH = 0;
    DXGI_FORMAT mirrorFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    bool hasMirrorFrame = false;

    int width = 0;
    int height = 0;
    ComPtr<ID3D11Texture2D> captureTex;
    ComPtr<ID3D11ShaderResourceView> captureSrv;
    // UltraGlass (tintOnly) source: generated theme backdrop, refreshed before every redraw.
    ComPtr<ID3D11Texture2D> sourceTex;
    ComPtr<ID3D11ShaderResourceView> sourceSrv;
    ComPtr<ID3D11RenderTargetView> sourceRtv;
    ComPtr<ID3D11Texture2D> renderedTex;  // backdrop used by the last Present
    ComPtr<ID3D11ShaderResourceView> renderedSrv;
    bool renderedValid = false;           // false = params/bounds changed since, must redraw
    bool visualNeedsBind = false;         // bind swapChain to dcompVisual only after first Present

    static constexpr int kMipLevels = 6;
    ComPtr<ID3D11Texture2D> mipTex[kMipLevels];
    ComPtr<ID3D11RenderTargetView> mipRtv[kMipLevels];
    ComPtr<ID3D11ShaderResourceView> mipSrv[kMipLevels];
    int mipW[kMipLevels]{};
    int mipH[kMipLevels]{};

    int duplBackoffMs = 0;
    ULONGLONG nextDuplTryMs = 0;

    void ReleaseSurfaces() {
        presented.store(false, std::memory_order_release);
        visualNeedsBind = false;
        swapRtv.Reset();
        if (dcompVisual) dcompVisual->SetContent(nullptr);
        if (dcomp) dcomp->Commit();
        swapChain.Reset();
        captureSrv.Reset();
        captureTex.Reset();
        sourceSrv.Reset();
        sourceRtv.Reset();
        sourceTex.Reset();
        renderedSrv.Reset();
        renderedTex.Reset();
        renderedValid = false;
        for (int i = 0; i < kMipLevels; i++) {
            mipSrv[i].Reset();
            mipRtv[i].Reset();
            mipTex[i].Reset();
            mipW[i] = mipH[i] = 0;
        }
        width = height = 0;
    }

    void ReleaseMirror() {
        mirrorTex.Reset();
        mirrorW = mirrorH = 0;
        hasMirrorFrame = false;
    }

    void ReleaseWgc() {
        try {
            if (wgcPool && wgcFrameToken.value != 0) {
                wgcPool.FrameArrived(wgcFrameToken);
                wgcFrameToken = {};
            }
            if (wgcSession) {
                wgcSession.Close();
                wgcSession = nullptr;
            }
            if (wgcPool) {
                wgcPool.Close();
                wgcPool = nullptr;
            }
        } catch (...) {
            wgcFrameToken = {};
            wgcSession = nullptr;
            wgcPool = nullptr;
        }
        wgcDevice = nullptr;
        wgcPoolW = wgcPoolH = 0;
        usingWgc = false;
    }

    void ReleaseDuplication() {
        ReleaseWgc();
        dupl.Reset();
        dupMon = nullptr;
    }

    void ReleaseAllD3D() {
        ReleaseSurfaces();
        ReleaseDuplication();
        ReleaseMirror();
        if (dcompTarget) dcompTarget->SetRoot(nullptr);
        if (dcomp) dcomp->Commit();
        dcompVisual.Reset();
        dcompTarget.Reset();
        dcomp.Reset();
        cb.Reset();
        samp.Reset();
        psComp.Reset();
        psDiff.Reset();
        psSrc.Reset();
        diffQuery.Reset();
        psUp.Reset();
        psDown.Reset();
        vs.Reset();
        if (ctx) {
            ctx->ClearState();
            ctx->Flush();
        }
        TrimDevice();
        ctx.Reset();
        device.Reset();
        adapterLuid = {};
        adapterName.clear();
    }

    void TrimDevice() {
        ComPtr<IDXGIDevice3> d3;
        if (device && SUCCEEDED(device.As(&d3)) && d3) {
            d3->Trim();
        }
    }

    // WGC per-session exclusion: only the glass's own target/underlay (unless UltraGlass wants to
    // see itself) plus the open/close animation ghost windows, which show a snapshot of this very
    // window on top of it (capturing them would freeze that "photo" into the backdrop). Everything
    // else - and the target/underlay for BitBlt, screenshots, Snipping Tool, OBS - stays visible.
    static void CollectAnimGhosts(std::vector<HWND>& out) {
        out.clear();
        for (HWND h = FindWindowExW(nullptr, nullptr, L"MacIslandDock_AnimGhost", nullptr); h;
             h = FindWindowExW(nullptr, h, L"MacIslandDock_AnimGhost", nullptr)) {
            if (IsWindow(h)) out.push_back(h);
        }
        std::sort(out.begin(), out.end());
    }

    // DXGI Desktop Duplication fallback only: it has no per-session exclusion, so the windows
    // themselves must carry WDA_EXCLUDEFROMCAPTURE (which also hides them from screenshots).
    void EnsureFallbackWdaOnTarget() {
        if (exposeLifted.load(std::memory_order_acquire)) return;
        if (selfCaptureAllowed.load(std::memory_order_acquire)) return;
        fallbackWdaActive.store(true, std::memory_order_release);
        if (!appliedWdaOnTarget.load(std::memory_order_acquire) && target && IsWindow(target)) {
            if (SetWindowDisplayAffinity(target, kWdaExcludeFromCapture)) {
                appliedWdaOnTarget.store(true, std::memory_order_release);
            }
        }
        if (underlay && IsWindow(underlay)) {
            SetWindowDisplayAffinity(underlay, kWdaExcludeFromCapture);
        }
    }

    // WGC is usable: make sure the fallback's WDA is gone so screenshots see the window again.
    void ClearFallbackWda() {
        if (!fallbackWdaActive.exchange(false, std::memory_order_acq_rel)) return;
        if (appliedWdaOnTarget.exchange(false, std::memory_order_acq_rel) && target && IsWindow(target)) {
            SetWindowDisplayAffinity(target, kWdaNone);
        }
        if (underlay && IsWindow(underlay)) {
            SetWindowDisplayAffinity(underlay, kWdaNone);
        }
    }

    bool InitDeviceForMonitor(HMONITOR mon) {
        ReleaseAllD3D();

        LocatedOutput loc;
        ComPtr<IDXGIAdapter1> chosenAdapter;
        D3D_DRIVER_TYPE drvType = D3D_DRIVER_TYPE_HARDWARE;
        if (mon && LocateMonitorAdapter(mon, loc)) {
            chosenAdapter = loc.adapter;
            drvType = D3D_DRIVER_TYPE_UNKNOWN;  // REQUIRED when adapter != nullptr
            adapterLuid = loc.adapterDesc.AdapterLuid;
            adapterName = loc.adapterDesc.Description;
            monRc = loc.outputDesc.DesktopCoordinates;
        } else {
            adapterLuid = {};
            adapterName = L"default";
        }

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL flOut = D3D_FEATURE_LEVEL_11_0;
        const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        HRESULT hr = D3D11CreateDevice(chosenAdapter.Get(), drvType, nullptr, flags,
                                       fls, 2, D3D11_SDK_VERSION, &device, &flOut, &ctx);
        if (FAILED(hr) || !device) {
            LogHgHrOnce("D3D11CreateDevice", hr, adapterName.c_str(), &monRc);
            return false;
        }

        // Required for WinRT WGC capture service sharing the D3D11 device
        ComPtr<ID3D10Multithread> mt;
        if (SUCCEEDED(device.As(&mt)) && mt) {
            mt->SetMultithreadProtected(TRUE);
        }

        ShaderBlobs blobs;
        if (!CompileOrLoadShaders(blobs)) return false;
        if (FAILED(hr = device->CreateVertexShader(blobs.vs.data(), blobs.vs.size(), nullptr, &vs)) ||
            FAILED(hr = device->CreatePixelShader(blobs.psDown.data(), blobs.psDown.size(), nullptr, &psDown)) ||
            FAILED(hr = device->CreatePixelShader(blobs.psUp.data(), blobs.psUp.size(), nullptr, &psUp)) ||
            FAILED(hr = device->CreatePixelShader(blobs.psComp.data(), blobs.psComp.size(), nullptr, &psComp)) ||
            FAILED(hr = device->CreatePixelShader(blobs.psDiff.data(), blobs.psDiff.size(), nullptr, &psDiff)) ||
            FAILED(hr = device->CreatePixelShader(blobs.psSrc.data(), blobs.psSrc.size(), nullptr, &psSrc))) {
            LogHgHrOnce("CreateShader", hr, adapterName.c_str());
            return false;
        }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(hr = device->CreateSamplerState(&sd, &samp))) {
            LogHgHrOnce("CreateSamplerState", hr, adapterName.c_str());
            return false;
        }

        D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
        if (FAILED(hr = device->CreateQuery(&qd, &diffQuery))) {
            LogHgHrOnce("CreateQuery", hr, adapterName.c_str());
            return false;
        }

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(GlassConstants);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(hr = device->CreateBuffer(&bd, nullptr, &cb))) {
            LogHgHrOnce("CreateBuffer", hr, adapterName.c_str());
            return false;
        }

        ComPtr<IDXGIDevice> dxgiDev;
        if (FAILED(hr = device.As(&dxgiDev))) {
            LogHgHrOnce("QI_IDXGIDevice", hr, adapterName.c_str());
            return false;
        }
        if (FAILED(hr = DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&dcomp)))) {
            LogHgHrOnce("DCompositionCreateDevice", hr, adapterName.c_str());
            return false;
        }

        HWND dcompHwnd = useInlineTarget ? target : underlay;
        BOOL topmost = useInlineTarget ? FALSE : TRUE;
        if (!dcompHwnd || !IsWindow(dcompHwnd)) return false;
        if (FAILED(hr = dcomp->CreateTargetForHwnd(dcompHwnd, topmost, &dcompTarget)) ||
            FAILED(hr = dcomp->CreateVisual(&dcompVisual)) ||
            FAILED(hr = dcompTarget->SetRoot(dcompVisual.Get()))) {
            LogHgHrOnce(useInlineTarget ? "DComp_InlineTarget" : "DComp_UnderlayTarget", hr, adapterName.c_str());
            return false;
        }
        return true;
    }

    bool ResizeAuxTextures(int w, int h) {
        captureSrv.Reset();
        captureTex.Reset();
        sourceSrv.Reset();
        sourceRtv.Reset();
        sourceTex.Reset();
        renderedSrv.Reset();
        renderedTex.Reset();
        renderedValid = false;
        for (int i = 0; i < kMipLevels; i++) {
            mipSrv[i].Reset();
            mipRtv[i].Reset();
            mipTex[i].Reset();
            mipW[i] = mipH[i] = 0;
        }

        HRESULT hr = S_OK;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &captureTex)) ||
            FAILED(hr = device->CreateShaderResourceView(captureTex.Get(), nullptr, &captureSrv)) ||
            FAILED(hr = device->CreateTexture2D(&td, nullptr, &renderedTex)) ||
            FAILED(hr = device->CreateShaderResourceView(renderedTex.Get(), nullptr, &renderedSrv))) {
            LogHgHrOnce("CreateCaptureTex", hr, adapterName.c_str());
            return false;
        }

        // UltraGlass theme source (render target so PSSourceGen can fill it, shader input for the pyramid).
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &sourceTex)) ||
            FAILED(hr = device->CreateShaderResourceView(sourceTex.Get(), nullptr, &sourceSrv)) ||
            FAILED(hr = device->CreateRenderTargetView(sourceTex.Get(), nullptr, &sourceRtv))) {
            LogHgHrOnce("CreateSourceTex", hr, adapterName.c_str());
            return false;
        }

        int mw = w, mh = h;
        for (int i = 0; i < kMipLevels; i++) {
            mw = std::max(1, mw / 2);
            mh = std::max(1, mh / 2);
            mipW[i] = mw;
            mipH[i] = mh;
            td.Width = static_cast<UINT>(mw);
            td.Height = static_cast<UINT>(mh);
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &mipTex[i])) ||
                FAILED(hr = device->CreateRenderTargetView(mipTex[i].Get(), nullptr, &mipRtv[i])) ||
                FAILED(hr = device->CreateShaderResourceView(mipTex[i].Get(), nullptr, &mipSrv[i]))) {
                LogHgHrOnce("CreateMipTex", hr, adapterName.c_str());
                return false;
            }
        }
        width = w;
        height = h;
        return true;
    }

    bool EnsureSized(int w, int h) {
        if (w <= 4 || h <= 4 || !device || !dcomp || !dcompVisual) return false;
        if (w == width && h == height && swapChain && captureTex) return true;

        // Zero-flash fast resize path: resize buffers in place without unbinding dcompVisual
        // or clearing `presented`, so DWM always keeps the previous rendered frame until the new one Presents.
        if (swapChain) {
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
            swapRtv.Reset();
            HRESULT hr = swapChain->ResizeBuffers(2, static_cast<UINT>(w), static_cast<UINT>(h),
                                                  DXGI_FORMAT_B8G8R8A8_UNORM, 0);
            if (SUCCEEDED(hr)) {
                ComPtr<ID3D11Texture2D> backBuf;
                if (SUCCEEDED(hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) &&
                    SUCCEEDED(hr = device->CreateRenderTargetView(backBuf.Get(), nullptr, &swapRtv))) {
                    return ResizeAuxTextures(w, h);
                }
                LogHgHrOnce("SwapChain_ResizeRTV", hr, adapterName.c_str());
            } else {
                LogHgHrOnce("SwapChain_ResizeBuffers", hr, adapterName.c_str());
            }
        }

        // First-time creation or ResizeBuffers fallback: never commit SetContent(nullptr)
        // or an unpresented swapChain to DWM; bind atomically in RenderPass after Present.
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        swapRtv.Reset();
        swapChain.Reset();

        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        HRESULT hr = S_OK;
        if (FAILED(hr = device.As(&dxgiDev)) || FAILED(hr = dxgiDev->GetAdapter(&adapter)) ||
            FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&factory)))) {
            LogHgHrOnce("EnsureSized_Factory", hr, adapterName.c_str());
            return false;
        }

        DXGI_SWAP_CHAIN_DESC1 scd{};
        scd.Width = static_cast<UINT>(w);
        scd.Height = static_cast<UINT>(h);
        scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.SampleDesc.Count = 1;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount = 2;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(hr = factory->CreateSwapChainForComposition(device.Get(), &scd, nullptr, &swapChain))) {
            LogHgHrOnce("CreateSwapChainForComposition", hr, adapterName.c_str());
            return false;
        }

        ComPtr<ID3D11Texture2D> backBuf;
        if (FAILED(hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) ||
            FAILED(hr = device->CreateRenderTargetView(backBuf.Get(), nullptr, &swapRtv))) {
            LogHgHrOnce("SwapChain_RTV", hr, adapterName.c_str());
            return false;
        }
        visualNeedsBind = true;
        return ResizeAuxTextures(w, h);
    }

    bool TryStartWgcForMonitor(HMONITOR mon, const RECT& expectedMonRc) {
        if (wgcUnsupported || !device) {
            return false;
        }
        auto createFn = GetCreateD3D11WinrtDeviceFn();
        if (!createFn) {
            wgcUnsupported = true;
            return false;
        }
        const bool cachedItem = wgcItem && wgcItemMon == mon;
        // A cached item can be stale (display change): try once more with a new one.
        auto retryFresh = [&]() {
            ReleaseWgc();
            wgcItem = nullptr;
            return cachedItem && TryStartWgcForMonitor(mon, expectedMonRc);
        };
        try {
            using namespace winrt::Windows::Graphics::Capture;
            using namespace winrt::Windows::Graphics::DirectX;
            using namespace winrt::Windows::Graphics::DirectX::Direct3D11;

            ComPtr<IDXGIDevice> dxgiDev;
            if (FAILED(device.As(&dxgiDev)) || !dxgiDev) return false;
            ComPtr<::IInspectable> winrtInsp;
            HRESULT hr = createFn(dxgiDev.Get(), &winrtInsp);
            if (FAILED(hr) || !winrtInsp) {
                LogHgHrOnce("WGC_CreateD3D11Device", hr, adapterName.c_str(), &expectedMonRc);
                return false;
            }
            wgcDevice = winrt::com_ptr<::IInspectable>{winrtInsp.Get(), winrt::take_ownership_from_abi}
                            .try_as<IDirect3DDevice>();
            winrtInsp.Detach();
            if (!wgcDevice) return false;

            if (!cachedItem) {
                wgcItem = nullptr;
                auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
                hr = interop->CreateForMonitor(mon, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(wgcItem));
                if (FAILED(hr) || !wgcItem) {
                    LogHgHrOnce("WGC_CreateForMonitor", hr, adapterName.c_str(), &expectedMonRc);
                    ReleaseWgc();
                    return false;
                }
                wgcItemMon = mon;
            }

            auto sz = wgcItem.Size();
            if (sz.Width <= 0 || sz.Height <= 0) {
                return retryFresh();
            }

            wgcPool = Direct3D11CaptureFramePool::CreateFreeThreaded(
                wgcDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, sz);
            wgcSession = wgcPool.CreateCaptureSession(wgcItem);

            // Check Windows 11 24H2+ per-session window exclusion interface
            ComPtr<IDisplayGraphicsCaptureSession> disp;
            ::IUnknown* sessUnk = static_cast<::IUnknown*>(winrt::get_abi(wgcSession));
            hr = sessUnk ? sessUnk->QueryInterface(kIidDisplayGraphicsCaptureSession, reinterpret_cast<void**>(disp.GetAddressOf())) : E_NOINTERFACE;
            if (FAILED(hr) || !disp) {
                LogHgHrOnce("WGC_IDisplayGraphicsCaptureSession", hr, adapterName.c_str(), &expectedMonRc);
                wgcUnsupported = true;
                ReleaseWgc();
                return false;
            }

            wgcSession.IsBorderRequired(false);
            wgcSession.IsCursorCaptureEnabled(false);
            if (wgcSession.IsBorderRequired() || wgcSession.IsCursorCaptureEnabled()) {
                LogHgOnce(0x57474302, "WGC_BorderOrCursorStillOn");
                wgcUnsupported = true;
                ReleaseWgc();
                return false;
            }

            try {
                wgcSession.MinUpdateInterval(std::chrono::milliseconds(33));
                lastWgcIntervalMs = 33;
            } catch (...) {}

            // Exclude our own target & underlay windows from THIS capture session ONLY
            // (they remain 100% visible to Snipping Tool, WeChat, Discord, OBS, etc.)
            // Also exclude open/close animation ghost windows (MacIslandDock_AnimGhost): they are
            // snapshots of this very window shown on top of it during the open animation, so
            // capturing them would feed the window's own gradient back into the glass.
            // UltraGlass (selfCapture) deliberately lifts the target/underlay exclusion: the glass
            // is meant to re-capture itself and converge to the dense theme-coloured frost.
            const bool self = selfCaptureAllowed.load(std::memory_order_acquire);
            std::vector<HWND> ghosts;
            CollectAnimGhosts(ghosts);
            auto excl = winrt::single_threaded_vector<winrt::Windows::UI::WindowId>();
            if (!self) {
                if (target && IsWindow(target)) {
                    excl.Append(winrt::Windows::UI::WindowId{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(target))});
                }
                if (underlay && IsWindow(underlay)) {
                    excl.Append(winrt::Windows::UI::WindowId{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(underlay))});
                }
            }
            for (HWND g : ghosts) {
                excl.Append(winrt::Windows::UI::WindowId{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(g))});
            }
            auto iter = excl.as<winrt::Windows::Foundation::Collections::IIterable<winrt::Windows::UI::WindowId>>();
            uint64_t cfgIter = 0;
            hr = disp->SetWindowExclusionList(winrt::get_abi(iter), &cfgIter);
            if (FAILED(hr)) {
                LogHgHrOnce("WGC_SetWindowExclusionList", hr, adapterName.c_str(), &expectedMonRc);
                wgcUnsupported = true;
                ReleaseWgc();
                return false;
            }
            wgcExclSelf = self;
            wgcExclGhosts = std::move(ghosts);

            wgcFrameToken = wgcPool.FrameArrived([wake = wakeEvent](auto&&, auto&&) {
                if (wake) SetEvent(wake);
            });
            wgcSession.StartCapture();

            usingWgc = true;
            wgcPoolW = sz.Width;
            wgcPoolH = sz.Height;
            dupMon = mon;
            monRc = expectedMonRc;
            duplBackoffMs = 0;
            nextDuplTryMs = 0;
            // WGC no longer needs WDA on target/underlay: screenshots can see the glass again.
            ClearFallbackWda();
            return true;
        } catch (const winrt::hresult_error& e) {
            LogHgHrOnce("WGC_Exception", static_cast<HRESULT>(e.code()), adapterName.c_str(), &expectedMonRc);
            return retryFresh();
        } catch (...) {
            LogHgOnce(0x57474303, "WGC_UnknownException");
            return retryFresh();
        }
    }

    bool EnsureCaptureForMonitor(HMONITOR mon) {
        if ((usingWgc || dupl) && dupMon == mon) return true;
        ULONGLONG nowMs = GetTickCount64();
        if (nowMs < nextDuplTryMs) return false;

        ReleaseDuplication();
        LocatedOutput loc;
        if (!LocateMonitorAdapter(mon, loc)) {
            duplBackoffMs = duplBackoffMs == 0 ? 200 : std::min(2000, duplBackoffMs * 2);
            nextDuplTryMs = nowMs + static_cast<ULONGLONG>(duplBackoffMs);
            return false;
        }

        // If window moved to a monitor owned by a different GPU adapter (hybrid AMD+NVIDIA), rebuild device.
        if (!SameLuid(loc.adapterDesc.AdapterLuid, adapterLuid)) {
            ReleaseMirror();
            if (!InitDeviceForMonitor(mon)) {
                duplBackoffMs = duplBackoffMs == 0 ? 200 : std::min(2000, duplBackoffMs * 2);
                nextDuplTryMs = nowMs + static_cast<ULONGLONG>(duplBackoffMs);
                return false;
            }
            if (!LocateMonitorAdapter(mon, loc)) return false;
        }

        // Prefer WGC with per-session exclusion list so target stays visible in screenshots.
        if (TryStartWgcForMonitor(mon, loc.outputDesc.DesktopCoordinates)) {
            return true;
        }

        // Fallback: DXGI Desktop Duplication (+ WDA_EXCLUDEFROMCAPTURE on target/underlay).
        EnsureFallbackWdaOnTarget();

        ComPtr<IDXGIOutput1> out1;
        HRESULT hr = loc.output.As(&out1);
        if (FAILED(hr) || !out1) {
            LogHgHrOnce("QI_IDXGIOutput1", hr, adapterName.c_str(), &loc.outputDesc.DesktopCoordinates);
            duplBackoffMs = duplBackoffMs == 0 ? 200 : std::min(2000, duplBackoffMs * 2);
            nextDuplTryMs = nowMs + static_cast<ULONGLONG>(duplBackoffMs);
            return false;
        }

        hr = out1->DuplicateOutput(device.Get(), &dupl);
        if (FAILED(hr) || !dupl) {
            LogHgHrOnce("DuplicateOutput", hr, adapterName.c_str(), &loc.outputDesc.DesktopCoordinates);
            duplBackoffMs = duplBackoffMs == 0 ? 200 : std::min(2000, duplBackoffMs * 2);
            nextDuplTryMs = nowMs + static_cast<ULONGLONG>(duplBackoffMs);
            return false;
        }

        dupMon = mon;
        monRc = loc.outputDesc.DesktopCoordinates;
        duplBackoffMs = 0;
        nextDuplTryMs = 0;
        return true;
    }

    bool CopyTextureToMirror(ID3D11Texture2D* srcTex) {
        if (!srcTex) return false;
        D3D11_TEXTURE2D_DESC dd{};
        srcTex->GetDesc(&dd);
        if (!mirrorTex || mirrorW != static_cast<int>(dd.Width) ||
            mirrorH != static_cast<int>(dd.Height) || mirrorFmt != dd.Format) {
            ReleaseMirror();
            D3D11_TEXTURE2D_DESC md = dd;
            md.BindFlags = 0;
            md.CPUAccessFlags = 0;
            md.MiscFlags = 0;
            md.Usage = D3D11_USAGE_DEFAULT;
            if (SUCCEEDED(device->CreateTexture2D(&md, nullptr, &mirrorTex))) {
                mirrorW = static_cast<int>(dd.Width);
                mirrorH = static_cast<int>(dd.Height);
                mirrorFmt = dd.Format;
            }
        }
        if (mirrorTex) {
            ctx->CopyResource(mirrorTex.Get(), srcTex);
            hasMirrorFrame = true;
            return true;
        }
        return false;
    }

    bool UpdateMirror(HMONITOR mon, bool& gotNewDesktopFrame) {
        gotNewDesktopFrame = false;
        if (!EnsureCaptureForMonitor(mon)) return hasMirrorFrame;

        if (usingWgc && wgcPool) {
            try {
                winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame latest{nullptr};
                while (auto next = wgcPool.TryGetNextFrame()) {
                    if (latest) latest.Close();
                    latest = std::move(next);
                }
                if (latest) {
                    auto csz = latest.ContentSize();
                    if (csz.Width > 0 && csz.Height > 0 &&
                        (csz.Width != wgcPoolW || csz.Height != wgcPoolH)) {
                        wgcPool.Recreate(wgcDevice,
                                         winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                         2, csz);
                        wgcPoolW = csz.Width;
                        wgcPoolH = csz.Height;
                        latest.Close();
                        return hasMirrorFrame;
                    }
                    auto surf = latest.Surface();
                    if (surf) {
                        ComPtr<IDirect3DDxgiInterfaceAccess> acc;
                        ::IUnknown* surfUnk = static_cast<::IUnknown*>(winrt::get_abi(surf));
                        if (surfUnk && SUCCEEDED(surfUnk->QueryInterface(kIidDirect3DDxgiInterfaceAccess, reinterpret_cast<void**>(acc.GetAddressOf()))) && acc) {
                            ComPtr<ID3D11Texture2D> srcTex;
                            if (SUCCEEDED(acc->GetInterface(__uuidof(ID3D11Texture2D),
                                                            reinterpret_cast<void**>(srcTex.GetAddressOf()))) && srcTex) {
                                if (CopyTextureToMirror(srcTex.Get())) {
                                    gotNewDesktopFrame = true;
                                }
                            }
                        }
                    }
                    latest.Close();
                }
                return hasMirrorFrame;
            } catch (const winrt::hresult_error& e) {
                LogHgHrOnce("WGC_TryGetNextFrame", static_cast<HRESULT>(e.code()), adapterName.c_str(), &monRc);
                ReleaseWgc();
                duplBackoffMs = 200;
                nextDuplTryMs = GetTickCount64() + 200;
                return hasMirrorFrame;
            } catch (...) {
                ReleaseWgc();
                duplBackoffMs = 200;
                nextDuplTryMs = GetTickCount64() + 200;
                return hasMirrorFrame;
            }
        }

        // DXGI Desktop Duplication fallback
        DXGI_OUTDUPL_FRAME_INFO fi{};
        ComPtr<IDXGIResource> res;
        HRESULT hr = dupl->AcquireNextFrame(0, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            return hasMirrorFrame;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
            LogHgHrOnce("AcquireNextFrame_Lost", hr, adapterName.c_str(), &monRc);
            ReleaseDuplication();
            duplBackoffMs = 200;
            nextDuplTryMs = GetTickCount64() + 200;
            return hasMirrorFrame;
        }
        if (FAILED(hr) || !res) {
            LogHgHrOnce("AcquireNextFrame", hr, adapterName.c_str(), &monRc);
            return hasMirrorFrame;
        }

        ComPtr<ID3D11Texture2D> desktopTex;
        if (SUCCEEDED(res.As(&desktopTex)) && desktopTex) {
            if (CopyTextureToMirror(desktopTex.Get())) {
                gotNewDesktopFrame = true;
            }
        }
        dupl->ReleaseFrame();
        return hasMirrorFrame;
    }

    bool CropFromMirror(const RECT& sr) {
        if (!hasMirrorFrame || !mirrorTex || !captureTex) return false;
        int lx = std::clamp(static_cast<int>(sr.left - monRc.left), 0, std::max(0, mirrorW - 1));
        int ly = std::clamp(static_cast<int>(sr.top - monRc.top), 0, std::max(0, mirrorH - 1));
        int cw = std::min(width, mirrorW - lx);
        int ch = std::min(height, mirrorH - ly);
        if (cw <= 0 || ch <= 0) return false;
        D3D11_BOX box{static_cast<UINT>(lx), static_cast<UINT>(ly), 0,
                      static_cast<UINT>(lx + cw), static_cast<UINT>(ly + ch), 1};
        ctx->CopySubresourceRegion(captureTex.Get(), 0, 0, 0, 0, mirrorTex.Get(), 0, &box);
        return true;
    }

    // Our own Present marks our rect dirty, so WGC sends a new frame even though we are excluded from
    // it; redrawing on every frame therefore loops at ~30 fps forever on a still desktop.
    bool BackdropChanged() {
        if (!renderedValid) return true;
        ID3D11ShaderResourceView* srvs[2] = {captureSrv.Get(), renderedSrv.Get()};
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->RSSetViewports(1, &vp);
        ctx->VSSetShader(vs.Get(), nullptr, 0);
        ctx->PSSetShader(psDiff.Get(), nullptr, 0);
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->Begin(diffQuery.Get());
        ctx->Draw(3, 0);
        ctx->End(diffQuery.Get());
        ctx->PSSetShaderResources(0, 2, nullSrvs);
        BOOL differs = TRUE;
        HRESULT hr = S_FALSE;
        bool woken = false;
        bool newWork = false;
        for (int i = 0; i < 20 && !newWork &&
                        (hr = ctx->GetData(diffQuery.Get(), &differs, sizeof(differs), 0)) == S_FALSE; i++) {
            // A 1 ms wait lasts ~16 ms in practice: new params (sliding lens) must cut it short.
            if (woken) {
                Sleep(1);
            } else if (WaitForSingleObject(wakeEvent, 1) == WAIT_OBJECT_0) {
                woken = true;
                std::lock_guard<std::mutex> lock(mu);
                newWork = dirtyParams || dirtyBounds || forceRender;
            }
        }
        if (woken) SetEvent(wakeEvent);
        if (newWork) return false;  // the next loop redraws with this backdrop anyway
        return hr != S_OK || differs;
    }

    // UltraGlass: fill the theme source texture (gradient + sidebar band + fine noise) so the
    // full glass pipeline below runs over theme colors instead of a desktop capture.
    void RenderSource(const HyperGlassParams& p, float dpiScale) {
        if (!psSrc || !sourceRtv || !sourceSrv) return;
        GlassConstants k{};
        k.sizePx[0] = static_cast<float>(width);
        k.sizePx[1] = static_cast<float>(height);
        k.lensParams[3] = dpiScale;
        auto putCol = [](float* dst, uint32_t rgb) {
            dst[0] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
            dst[1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
            dst[2] = static_cast<float>(rgb & 0xFF) / 255.0f;
            dst[3] = 1.0f;
        };
        putCol(k.gradC0, p.gradColors[0]);
        putCol(k.gradC1, p.gradColors[1]);
        putCol(k.gradC2, p.gradColors[2]);
        k.gradMeta[0] = static_cast<float>(std::clamp(p.gradColorCount, 1, 3));
        k.gradMeta[1] = std::clamp(p.gradIntensity, 0.0f, 1.0f);
        k.gradMeta[2] = p.gradAngleDeg * (3.14159265f / 180.0f);
        k.gradMeta[3] = std::max(0.0f, p.sourceSidebarDip);
        k.sourceMix[0] = p.tintOnly ? 1.0f : std::clamp(p.sourceBlend, 0.0f, 1.0f);
        ctx->UpdateSubresource(cb.Get(), 0, nullptr, &k, 0, 0);
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(vs.Get(), nullptr, 0);
        ctx->PSSetSamplers(0, 1, samp.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetRenderTargets(1, sourceRtv.GetAddressOf(), nullptr);
        ctx->PSSetShader(psSrc.Get(), nullptr, 0);
        ID3D11ShaderResourceView* desktopSrv = captureSrv.Get();
        ctx->PSSetShaderResources(0, 1, &desktopSrv);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx->PSSetShaderResources(0, 1, &nullSrv);
        // Unbind immediately: sourceSrv becomes a shader input in the pyramid below.
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    }

    void RenderPass(const HyperGlassParams& p) {
        // tintOnly (UltraGlass): no desktop capture; the glass pipeline (frost pyramid blur,
        // refraction, saturation, tint) runs over a generated theme source at zero capture cost.
        if (!swapRtv || !vs || !psDown || !psUp || !psComp) return;
        if (!p.tintOnly && !captureSrv) return;
        const bool useSource = (p.tintOnly || p.sourceBlend > 0.001f) && sourceSrv != nullptr;
        if ((p.tintOnly || p.sourceBlend > 0.001f) && !sourceSrv) return;
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(vs.Get(), nullptr, 0);
        ctx->PSSetSamplers(0, 1, samp.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());

        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        // One more level per DPI doubling keeps the same blur radius in DIPs on every monitor.
        const float dpiScale = std::max(1.0f, GetDpiForWindow(target) / 96.0f);
        const int depth = std::clamp(static_cast<int>(std::lround(1.0f + p.frost * 3.0f + std::log2(dpiScale) + static_cast<float>(p.extraMips))), 1, kMipLevels);

        ID3D11ShaderResourceView* baseSrv = useSource ? sourceSrv.Get() : captureSrv.Get();
        if (useSource) RenderSource(p, dpiScale);
        ID3D11ShaderResourceView* curSrc = baseSrv;
        int srcW = width, srcH = height;
        // Downsample pyramid
        ctx->PSSetShader(psDown.Get(), nullptr, 0);
        for (int i = 0; i < depth; i++) {
            GlassConstants k{};
            k.texelSize[0] = 1.0f / static_cast<float>(std::max(1, srcW));
            k.texelSize[1] = 1.0f / static_cast<float>(std::max(1, srcH));
            ctx->UpdateSubresource(cb.Get(), 0, nullptr, &k, 0, 0);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(mipW[i]), static_cast<float>(mipH[i]), 0, 1};
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, mipRtv[i].GetAddressOf(), nullptr);
            ctx->PSSetShaderResources(0, 1, &curSrc);
            ctx->Draw(3, 0);
            ctx->PSSetShaderResources(0, 2, nullSrvs);
            curSrc = mipSrv[i].Get();
            srcW = mipW[i];
            srcH = mipH[i];
        }

        // Upsample pyramid back to level 0
        ctx->PSSetShader(psUp.Get(), nullptr, 0);
        for (int i = depth - 2; i >= 0; i--) {
            GlassConstants k{};
            k.texelSize[0] = 1.0f / static_cast<float>(std::max(1, srcW));
            k.texelSize[1] = 1.0f / static_cast<float>(std::max(1, srcH));
            ctx->UpdateSubresource(cb.Get(), 0, nullptr, &k, 0, 0);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(mipW[i]), static_cast<float>(mipH[i]), 0, 1};
            ctx->RSSetViewports(1, &vp);
            ctx->OMSetRenderTargets(1, mipRtv[i].GetAddressOf(), nullptr);
            ctx->PSSetShaderResources(0, 1, &curSrc);
            ctx->Draw(3, 0);
            ctx->PSSetShaderResources(0, 2, nullSrvs);
            curSrc = mipSrv[i].Get();
            srcW = mipW[i];
            srcH = mipH[i];
        }

        // Final dual-texture optical glass composite pass (t0=blurred, t1=sharp)
        GlassConstants k{};
        k.texelSize[0] = 1.0f / static_cast<float>(std::max(1, srcW));
        k.texelSize[1] = 1.0f / static_cast<float>(std::max(1, srcH));
        k.sizePx[0] = static_cast<float>(width);
        k.sizePx[1] = static_cast<float>(height);
        k.tintColor[0] = static_cast<float>((p.tintRgb >> 16) & 0xFF) / 255.0f;
        k.tintColor[1] = static_cast<float>((p.tintRgb >> 8) & 0xFF) / 255.0f;
        k.tintColor[2] = static_cast<float>(p.tintRgb & 0xFF) / 255.0f;
        k.tintColor[3] = std::clamp(p.tint, 0.0f, 1.0f);
        k.params[0] = std::clamp(p.frost, 0.0f, 1.0f);
        k.params[1] = std::clamp(p.refraction, 0.0f, 1.0f);
        k.params[2] = std::clamp(p.saturation, 0.5f, 1.8f);
        k.params[3] = (!p.useClipRect && target && IsWindow(target) && IsZoomed(target))
            ? 0.0f
            : std::max(0.0f, p.cornerRadiusPx);
        k.lensRect[0] = p.lensRectPx.left;
        k.lensRect[1] = p.lensRectPx.top;
        k.lensRect[2] = p.lensRectPx.right;
        k.lensRect[3] = p.lensRectPx.bottom;
        k.lensParams[0] = p.hasLens ? 1.0f : 0.0f;
        k.lensParams[1] = p.lensRadiusPx;
        k.lensParams[2] = p.useClipRect ? 1.0f : 0.0f;
        k.lensParams[3] = dpiScale;
        k.clipRect[0] = p.clipRectPx.left;
        k.clipRect[1] = p.clipRectPx.top;
        k.clipRect[2] = p.clipRectPx.right;
        k.clipRect[3] = p.clipRectPx.bottom;
        ctx->UpdateSubresource(cb.Get(), 0, nullptr, &k, 0, 0);

        D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        ctx->RSSetViewports(1, &vp);
        const float clr[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(swapRtv.Get(), clr);
        ctx->OMSetRenderTargets(1, swapRtv.GetAddressOf(), nullptr);
        ID3D11ShaderResourceView* sharpSrv = baseSrv;
        ID3D11ShaderResourceView* srvs[2] = {curSrc, sharpSrv};
        ctx->PSSetShader(psComp.Get(), nullptr, 0);
        ctx->PSSetShaderResources(0, 2, srvs);
        ctx->Draw(3, 0);
        ctx->PSSetShaderResources(0, 2, nullSrvs);
        swapChain->Present(0, 0);
        if (!p.tintOnly && renderedTex && captureTex) {
            ctx->CopyResource(renderedTex.Get(), captureTex.Get());
        }
        renderedValid = true;
        if (visualNeedsBind) {
            dcompVisual->SetContent(swapChain.Get());
            visualNeedsBind = false;
        }
        dcomp->Commit();
        renderGen.fetch_add(1, std::memory_order_release);
        if (!presented.exchange(true, std::memory_order_acq_rel) && target && IsWindow(target)) {
            PostMessageW(target, HyperGlassHost::ReadyMessage(), 0, 0);
        }
    }

    void WorkerMain() {
        WinrtApartmentGuard mtaGuard;
        RECT initRc{};
        {
            std::lock_guard<std::mutex> lock(mu);
            initRc = targetRc;
        }
        HMONITOR initMon = (initRc.right > initRc.left && initRc.bottom > initRc.top)
            ? MonitorFromRect(&initRc, MONITOR_DEFAULTTONEAREST)
            : MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);

        initOk = InitDeviceForMonitor(initMon);
        if (initDoneEvent) SetEvent(initDoneEvent);
        if (!initOk) {
            ReleaseAllD3D();
            if (useInlineTarget) {
                inlineFailed.store(true, std::memory_order_release);
                return;  // UpdateBounds() on UI thread falls back to underlay
            }
        }

        constexpr ULONGLONG kHiddenDeviceReleaseMs = 45000ull;
        bool hasRenderedFrozenFrame = false;
        int frozenRetries = 0;
        DWORD initBackoffMs = 1000;
        constexpr int kFrozenMaxRetries = 30;  // 30 x 100 ms: give up after 3 s if capture never delivers
        while (!stopFlag.load(std::memory_order_acquire)) {
            // Peek care first so a wake while Hidden never unnecessarily re-initializes D3D.
            GlassCare peekCare;
            {
                std::lock_guard<std::mutex> lock(mu);
                peekCare = care;
            }
            if (peekCare == GlassCare::Hidden && !device) {
                WaitForSingleObject(wakeEvent, INFINITE);
                continue;
            }

            // GPU reset / driver update, or a failed adapter switch: rebuild instead of staying blank.
            if (!device || !dcompVisual || FAILED(device->GetDeviceRemovedReason())) {
                RECT rc{};
                {
                    std::lock_guard<std::mutex> lock(mu);
                    rc = targetRc;
                    forceRender = true;
                }
                if (!InitDeviceForMonitor(MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST))) {
                    ReleaseAllD3D();
                    WaitForSingleObject(wakeEvent, initBackoffMs);
                    initBackoffMs = std::min<DWORD>(initBackoffMs * 2, 30000u);
                    continue;
                }
                initBackoffMs = 1000;
            }
            HyperGlassParams p;
            GlassCare c;
            RECT sr{};
            bool dParams = false, dBounds = false, fRender = false, warm = false;
            {
                std::lock_guard<std::mutex> lock(mu);
                p = params;
                c = care;
                sr = targetRc;
                dParams = dirtyParams;
                dBounds = dirtyBounds;
                fRender = forceRender;
                warm = prewarm;
                prewarm = false;
                dirtyParams = false;
                dirtyBounds = false;
                forceRender = false;
            }
            if (dParams || dBounds || fRender) renderedValid = false;  // sticky until actually rendered

            // WGC exclusion list is fixed per capture session. Restart the session when UltraGlass
            // self-capture toggles, or when a NEW animation ghost appears (it would feed a snapshot
            // of this window into the glass). Ghosts disappearing need no restart: the session's
            // stale handle is harmless and restarting at the end of the open animation would
            // stall the first glass frame right when the window uncloaks (dark flash).
            if (usingWgc && device) {
                std::vector<HWND> ghosts;
                CollectAnimGhosts(ghosts);
                bool newGhost = false;
                for (HWND g : ghosts) {
                    if (std::find(wgcExclGhosts.begin(), wgcExclGhosts.end(), g) == wgcExclGhosts.end()) {
                        newGhost = true;
                        break;
                    }
                }
                if (selfCaptureAllowed.load(std::memory_order_acquire) != wgcExclSelf || newGhost) {
                    ReleaseWgc();
                    renderedValid = false;
                    hasRenderedFrozenFrame = false;
                } else {
                    wgcExclGhosts = std::move(ghosts);
                }
            }

            if (c == GlassCare::Hidden) {
                // This picture shows again until the first new frame: not with the lens on an old card.
                if (p.hasLens && usingWgc && hasMirrorFrame && width > 0) {
                    p.hasLens = false;
                    RenderPass(p);
                    renderedValid = false;
                } else {
                    ReleaseSurfaces();
                }
                ReleaseDuplication();
                ReleaseMirror();
                TrimDevice();
                hasRenderedFrozenFrame = false;
                if (device) {
                    if (hiddenSinceTick == 0) hiddenSinceTick = GetTickCount64();
                    ULONGLONG elapsed = GetTickCount64() - hiddenSinceTick;
                    if (elapsed >= kHiddenDeviceReleaseMs) {
                        ReleaseAllD3D();
                        wgcItem = nullptr;
                        WaitForSingleObject(wakeEvent, INFINITE);
                    } else {
                        WaitForSingleObject(wakeEvent, static_cast<DWORD>(kHiddenDeviceReleaseMs - elapsed));
                    }
                } else {
                    WaitForSingleObject(wakeEvent, INFINITE);
                }
                continue;
            }
            hiddenSinceTick = 0;

            const bool targetVisible = target && IsWindow(target) && IsWindowVisible(target) &&
                                       !IsIconic(target) &&
                                       (!IsWindowCloaked(target) ||
                                        exposeShown.load(std::memory_order_acquire));
            if (!targetVisible) {
                if (warm) {
                    // Prewarm: start the capture AND render the first frame while the window is
                    // still hidden/cloaked. The capture then contains the desktop WITHOUT our
                    // window (the cleanest possible backdrop), and the first Present posts the
                    // ready message, so UpdateBounds can show the underlay the moment the window
                    // uncloaks — no black backing and no glass pop-in after the open animation.
                    HMONITOR mon = MonitorFromRect(&sr, MONITOR_DEFAULTTONEAREST);
                    const int w = sr.right - sr.left;
                    const int h = sr.bottom - sr.top;
                    if (EnsureCaptureForMonitor(mon) && w > 4 && h > 4 && EnsureSized(w, h)) {
                        bool gotNew = false;
                        if (UpdateMirror(mon, gotNew) && CropFromMirror(sr)) {
                            RenderPass(p);
                        }
                    }
                }
                WaitForSingleObject(wakeEvent, 66u);
                continue;
            }

            if (p.tintOnly) {
                // Static tinted glass: render once per param/bounds change, no capture session.
                // Free any capture session left over from a previous HyperGlass phase.
                ReleaseDuplication();
                ReleaseMirror();
                if (sr.right > sr.left && sr.bottom > sr.top) {
                    const int w = sr.right - sr.left;
                    const int h = sr.bottom - sr.top;
                    if (EnsureSized(w, h) && !renderedValid) {
                        RenderPass(p);
                    }
                }
                WaitForSingleObject(wakeEvent, INFINITE);
                continue;
            }

            const bool wantFrozen = (c == GlassCare::Frozen) || (c == GlassCare::Behind && p.freezeUnfocused);
            if (wantFrozen) {
                bool frozenPending = !renderedValid || !hasRenderedFrozenFrame;
                if (frozenPending && sr.right > sr.left && sr.bottom > sr.top) {
                    int w = sr.right - sr.left;
                    int h = sr.bottom - sr.top;
                    if (EnsureSized(w, h)) {
                        HMONITOR mon = MonitorFromRect(&sr, MONITOR_DEFAULTTONEAREST);
                        bool gotNew = false;
                        if (UpdateMirror(mon, gotNew) && CropFromMirror(sr)) {
                            RenderPass(p);
                            hasRenderedFrozenFrame = true;
                            frozenPending = false;
                        }
                    }
                }
                // A freshly started WGC/DDA session delivers its first frame asynchronously (FrameArrived
                // sets wakeEvent): keep it alive until that frame is rendered, else the swap chain is never
                // presented and the window stays black until it is focused.
                if (frozenPending && frozenRetries < kFrozenMaxRetries) {
                    frozenRetries++;
                    WaitForSingleObject(wakeEvent, 100u);
                    continue;
                }
                frozenRetries = 0;
                // Shut down WGC/duplication session while unfocused & frozen (0% CPU/GPU + frees dwm.exe memory)
                ReleaseDuplication();
                ReleaseMirror();
                TrimDevice();
                WaitForSingleObject(wakeEvent, INFINITE);
                continue;
            }

            hasRenderedFrozenFrame = false;
            frozenRetries = 0;

            // Active Front or un-frozen Behind
            if (sr.right > sr.left && sr.bottom > sr.top) {
                int w = sr.right - sr.left;
                int h = sr.bottom - sr.top;
                if (EnsureSized(w, h)) {
                    HMONITOR mon = MonitorFromRect(&sr, MONITOR_DEFAULTTONEAREST);
                    bool gotNew = false;
                    bool haveMirror = UpdateMirror(mon, gotNew);
                    if (usingWgc && wgcSession) {
                        const int wantMs = (c == GlassCare::Front) ? 33 : 100;
                        if (wantMs != lastWgcIntervalMs) {
                            try {
                                wgcSession.MinUpdateInterval(std::chrono::milliseconds(wantMs));
                                lastWgcIntervalMs = wantMs;
                            } catch (...) {}
                        }
                    }
                    if (haveMirror && (gotNew || !renderedValid)) {
                        if (CropFromMirror(sr) && BackdropChanged()) {
                            RenderPass(p);
                        }
                    }
                }
            }

            DWORD waitMs = usingWgc ? 250u : ((c == GlassCare::Front) ? 33u : 100u);
            WaitForSingleObject(wakeEvent, waitMs);
        }

        ReleaseAllD3D();
        wgcItem = nullptr;
    }

    bool CreateUnderlayHwnd() {
        if (underlay && IsWindow(underlay)) return true;
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        static bool s_reg = false;
        if (!s_reg) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = hInst;
            wc.lpszClassName = kHgOverlayClass;
            RegisterClassExW(&wc);
            s_reg = true;
        }
        bool isTopmost = (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP;
        if (isTopmost) ex |= WS_EX_TOPMOST;
        underlay = CreateWindowExW(ex, kHgOverlayClass, L"", WS_POPUP,
                                   0, 0, 16, 16, nullptr, nullptr, hInst, nullptr);
        if (!underlay) return false;
        // No WDA_EXCLUDEFROMCAPTURE here: the underlay must stay visible to screenshots and
        // BitBlt (open-animation capture). WGC excludes it from THIS session's capture only;
        // the DXGI fallback applies WDA itself in EnsureFallbackWdaOnTarget().
        lastUiTopmost = isTopmost;
        lastUiRc = {};
        lastUiVisible = false;
        return true;
    }

    void StartWorker() {
        stopFlag.store(false, std::memory_order_release);
        initOk = false;
        inlineFailed.store(false, std::memory_order_release);
        presented.store(false, std::memory_order_release);
        hiddenSinceTick = 0;
        ResetEvent(initDoneEvent);
        worker = std::thread([this]() { WorkerMain(); });
    }

    void StopWorker() {
        if (worker.joinable()) {
            stopFlag.store(true, std::memory_order_release);
            if (wakeEvent) SetEvent(wakeEvent);
            worker.join();
        }
    }
};

HyperGlassHost::HyperGlassHost() = default;
HyperGlassHost::~HyperGlassHost() { Detach(); }

bool HyperGlassHost::Attach(HWND targetWnd, bool inlineBehindTopmostDcomp) {
    if (!targetWnd || !IsWindow(targetWnd)) return false;
    if (m_attached && m_impl && m_impl->target == targetWnd) return true;
    Detach();

    auto* impl = new Impl();
    impl->target = targetWnd;
    impl->useInlineTarget = inlineBehindTopmostDcomp;
    impl->wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    impl->initDoneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    impl->targetRc = GetVisibleWindowRect(targetWnd);
    if (!impl->wakeEvent || !impl->initDoneEvent) {
        if (impl->wakeEvent) CloseHandle(impl->wakeEvent);
        if (impl->initDoneEvent) CloseHandle(impl->initDoneEvent);
        delete impl;
        return false;
    }

    if (!impl->useInlineTarget) {
        if (!impl->CreateUnderlayHwnd()) {
            CloseHandle(impl->wakeEvent);
            CloseHandle(impl->initDoneEvent);
            delete impl;
            return false;
        }
    }

    impl->StartWorker();

    if (!impl->worker.joinable()) {
        if (impl->appliedWdaOnTarget.load(std::memory_order_acquire)) {
            SetWindowDisplayAffinity(targetWnd, kWdaNone);
        }
        CloseHandle(impl->wakeEvent);
        CloseHandle(impl->initDoneEvent);
        delete impl;
        return false;
    }

    m_impl = impl;
    m_attached = true;
    UpdateBounds();
    return true;
}

void HyperGlassHost::Detach() {
    if (!m_impl) return;
    HWND target = m_impl->target;
    HWND underlay = m_impl->underlay;
    m_impl->StopWorker();
    bool hadWda = m_impl->appliedWdaOnTarget.load(std::memory_order_acquire);  // after join: the worker sets it
    if (underlay && IsWindow(underlay)) {
        DestroyWindow(underlay);
    }
    if (hadWda && target && IsWindow(target)) {
        SetWindowDisplayAffinity(target, kWdaNone);
    }
    if (m_impl->wakeEvent) CloseHandle(m_impl->wakeEvent);
    if (m_impl->initDoneEvent) CloseHandle(m_impl->initDoneEvent);
    delete m_impl;
    m_impl = nullptr;
    m_attached = false;
}

bool HyperGlassHost::IsReady() const {
    return m_attached && m_impl && m_impl->presented.load(std::memory_order_acquire);
}

UINT HyperGlassHost::ReadyMessage() {
    static const UINT s_msg = RegisterWindowMessageW(L"IslandShell_HyperGlassReady");
    return s_msg;
}

void HyperGlassHost::SetParams(const HyperGlassParams& params) {
    if (!m_impl) return;
    {
        const bool selfCapture = params.selfCapture;
        m_impl->selfCaptureAllowed.store(selfCapture, std::memory_order_release);
        if (m_impl->fallbackWdaActive.load(std::memory_order_acquire)) {
            const DWORD wda = selfCapture ? kWdaNone : kWdaExcludeFromCapture;
            if (m_impl->underlay && IsWindow(m_impl->underlay)) {
                SetWindowDisplayAffinity(m_impl->underlay, wda);
            }
            if (selfCapture && m_impl->appliedWdaOnTarget.load(std::memory_order_acquire) &&
                m_impl->target && IsWindow(m_impl->target)) {
                SetWindowDisplayAffinity(m_impl->target, kWdaNone);
                m_impl->appliedWdaOnTarget.store(false, std::memory_order_release);
            }
        }
        std::lock_guard<std::mutex> lock(m_impl->mu);
        m_impl->params = params;
        m_impl->dirtyParams = true;
    }
    if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
}

void HyperGlassHost::SetCare(GlassCare care) {
    if (!m_impl) return;
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        m_impl->care = care;
        m_impl->dirtyBounds = true;
    }
    if (care == GlassCare::Hidden && !m_impl->useInlineTarget &&
        m_impl->underlay && IsWindow(m_impl->underlay) && m_impl->lastUiVisible) {
        ShowWindow(m_impl->underlay, SW_HIDE);
        m_impl->lastUiVisible = false;
    }
    if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
}

void HyperGlassHost::UpdateBounds() {
    if (!m_impl || !m_impl->target || !IsWindow(m_impl->target)) return;

    if (m_impl->useInlineTarget && m_impl->inlineFailed.load(std::memory_order_acquire)) {
        m_impl->StopWorker();
        m_impl->inlineFailed.store(false, std::memory_order_release);
        m_impl->useInlineTarget = false;
        if (m_impl->CreateUnderlayHwnd()) {
            m_impl->StartWorker();
        }
    }

    GlassCare curCare;
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        curCare = m_impl->care;
    }

    // exposeShown: during the open-animation expose DWMWA_CLOAKED still reports the window as
    // cloaked for a few frames after DWMWA_CLOAK=FALSE; the underlay must not wait for that.
    const bool windowUp = (curCare != GlassCare::Hidden) && IsWindowVisible(m_impl->target) &&
                          !IsIconic(m_impl->target);
    if (!windowUp) m_impl->exposeShown.store(false, std::memory_order_release);
    const bool targetShown = windowUp &&
                             (m_impl->exposeShown.load(std::memory_order_acquire) || !IsWindowCloaked(m_impl->target));
    // A freshly created underlay has an empty DirectComposition visual, which DWM paints opaque
    // black. Keep it hidden until the first frame is presented (ready message wakes the target),
    // so the window shows the desktop through its transparent glass instead of a black flash.
    const bool underlayReady = m_impl->presented.load(std::memory_order_acquire);
    if (!targetShown || !underlayReady) {
        if (!m_impl->useInlineTarget && m_impl->underlay && IsWindow(m_impl->underlay) && m_impl->lastUiVisible) {
            ShowWindow(m_impl->underlay, SW_HIDE);
            m_impl->lastUiVisible = false;
        }
        if (!targetShown) return;
    }

    RECT sr = GetVisibleWindowRect(m_impl->target);
    int w = sr.right - sr.left;
    int h = sr.bottom - sr.top;
    if (w <= 4 || h <= 4) return;

    bool boundsChanged = false;
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        if (!EqualRect(&m_impl->targetRc, &sr)) {
            m_impl->targetRc = sr;
            m_impl->dirtyBounds = true;
            boundsChanged = true;
        }
    }

    if (underlayReady && !m_impl->useInlineTarget && m_impl->underlay && IsWindow(m_impl->underlay)) {
        const bool isTopmost = (GetWindowLongPtrW(m_impl->target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (isTopmost != m_impl->lastUiTopmost) {
            LONG_PTR ex = GetWindowLongPtrW(m_impl->underlay, GWL_EXSTYLE);
            SetWindowLongPtrW(m_impl->underlay, GWL_EXSTYLE,
                              isTopmost ? (ex | WS_EX_TOPMOST) : (ex & ~WS_EX_TOPMOST));
            m_impl->lastUiTopmost = isTopmost;
        }
        const bool needZOrder = (GetWindow(m_impl->target, GW_HWNDNEXT) != m_impl->underlay);
        const bool needPos = !EqualRect(&sr, &m_impl->lastUiRc) || needZOrder || !m_impl->lastUiVisible;
        if (needPos) {
            SetWindowPos(m_impl->underlay, m_impl->target, sr.left, sr.top, w, h,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING);
            m_impl->lastUiRc = sr;
            m_impl->lastUiVisible = true;
        }
    }

    if (boundsChanged && m_impl->wakeEvent) {
        SetEvent(m_impl->wakeEvent);
    }
}

// Open-animation expose. In the WGC path the target/underlay are never hidden from captures
// (the WGC session excludes only the glass's own windows), so nothing needs lifting: the
// animator's BitBlt capture already sees the composed window. Only the DXGI fallback, which
// relies on WDA_EXCLUDEFROMCAPTURE, has to lift/restore the exclusion around the capture.
void HyperGlassHost::ExposeForCapture(int phase) {
    if (!m_impl) return;
    // 0 lifts the exclusion (window about to be uncloaked under the animator's cover), 1 keeps
    // it lifted, 2 restores it while the window is still uncloaked (capture is done by then),
    // 3 hides the underlay again after the window has been re-cloaked.
    const bool lifted = (phase < 2);
    m_impl->exposeLifted.store(lifted, std::memory_order_release);
    if (m_impl->fallbackWdaActive.load(std::memory_order_acquire) &&
        !m_impl->selfCaptureAllowed.load(std::memory_order_acquire)) {
        const DWORD wda = lifted ? kWdaNone : kWdaExcludeFromCapture;
        if (m_impl->underlay && IsWindow(m_impl->underlay)) {
            SetWindowDisplayAffinity(m_impl->underlay, wda);
        }
        if (m_impl->appliedWdaOnTarget.load(std::memory_order_acquire) &&
            m_impl->target && IsWindow(m_impl->target)) {
            SetWindowDisplayAffinity(m_impl->target, wda);
        }
    }
    if (phase == 1) {
        m_impl->exposeShown.store(true, std::memory_order_release);
        UpdateBounds();
        // Wait (bounded) until the worker has presented + committed a glass frame rendered while
        // the window is exposed: the animator's screen capture happens right after this returns,
        // and taking it before the underlay shows its glass grabs a dark glass-less frame.
        if (!m_impl->selfCaptureAllowed.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> lock(m_impl->mu);
                m_impl->forceRender = true;
            }
            if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
            const uint64_t gen0 = m_impl->renderGen.load(std::memory_order_acquire);
            const ULONGLONG deadline = GetTickCount64() + 300;
            while (m_impl->renderGen.load(std::memory_order_acquire) == gen0 &&
                   GetTickCount64() < deadline) {
                Sleep(1);
            }
            UpdateBounds();
        }
    } else if (phase == 3) {
        // Target is being re-cloaked: hide the underlay now (DWM may still report it uncloaked
        // for a frame); the window's own show path re-shows it on the real uncloak.
        m_impl->exposeShown.store(false, std::memory_order_release);
        if (!m_impl->useInlineTarget && m_impl->underlay && IsWindow(m_impl->underlay) && m_impl->lastUiVisible) {
            ShowWindow(m_impl->underlay, SW_HIDE);
            m_impl->lastUiVisible = false;
        }
    }
}

// Called right after the window uncloaks (end of its open animation): DWMWA_CLOAKED can keep
// reporting "cloaked" for a few frames after DWMWA_CLOAK=FALSE, which would leave the underlay
// hidden (unblurred window) until some later bounds update. Show the underlay now.
void HyperGlassHost::RevealNow() {
    if (!m_impl) return;
    m_impl->exposeShown.store(true, std::memory_order_release);
    UpdateBounds();
    // The underlay was hidden during the open animation; re-showing it does not re-present its
    // DComp visual. Wait (bounded) for a fresh frame presented after the reveal so the glass is
    // on screen before the animator removes its animation ghost (otherwise a dark flash).
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        m_impl->forceRender = true;
    }
    if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
    const uint64_t gen0 = m_impl->renderGen.load(std::memory_order_acquire);
    const ULONGLONG deadline = GetTickCount64() + 300;
    while (m_impl->renderGen.load(std::memory_order_acquire) == gen0 &&
           GetTickCount64() < deadline) {
        Sleep(1);
    }
    UpdateBounds();
}

void HyperGlassHost::Prewarm() {
    if (!m_impl) return;
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        m_impl->care = GlassCare::Front;
        m_impl->prewarm = true;
    }
    if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
}

void HyperGlassHost::RenderNow() {
    if (!m_impl) return;
    {
        std::lock_guard<std::mutex> lock(m_impl->mu);
        m_impl->forceRender = true;
    }
    if (m_impl->wakeEvent) SetEvent(m_impl->wakeEvent);
}

}  // namespace hyperglass
