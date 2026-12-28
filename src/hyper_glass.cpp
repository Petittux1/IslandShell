#include "hyper_glass.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace hyperglass {
namespace {

constexpr UINT_PTR kHgTimerId = 0x484701;
constexpr uint32_t kShaderCacheMagic = 0x48475343u;  // 'HGSC'
constexpr uint32_t kShaderCacheVersion = 1u;

uint64_t Fnv1a64(const char* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring GetShaderCachePath(bool ensureDir) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return L"";
    }
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\hyperglass_shaders.bin";
}

// Single self-contained HLSL source: fullscreen triangle VS + 13-tap Jimenez downsample PS
// + 9-tap tent upsample PS + optical rounded-rect glass composite PS with sliding inner lens.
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

Texture2D gTex : register(t0);
SamplerState gSamp : register(s0);

cbuffer GlassCB : register(b0) {
    float2 gTexelSize;     // 1/srcW, 1/srcH
    float2 gSizePx;        // output size in px
    float4 gTintColor;     // rgb + tint amount in w
    float4 gParams;        // x=frost, y=refraction, z=saturation, w=cornerRadiusPx
    float4 gLensRect;      // l, t, r, b in px
    float4 gLensParams;    // x=hasLens, y=lensRadiusPx, z=0, w=0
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

float SdRoundBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float4 PSComposite(VSOut i) : SV_TARGET {
    float2 px = i.uv * gSizePx;
    float2 halfSz = gSizePx * 0.5;
    float rad = min(gParams.w, min(halfSz.x, halfSz.y));
    float2 p = px - halfSz;
    float d = SdRoundBox(p, halfSz, rad);
    float outerAlpha = saturate(1.0 - smoothstep(-0.5, 1.0, d));

    // Edge refraction via SDF normal approximation
    float edgeBand = smoothstep(32.0, 0.0, -d);
    float2 nrm = normalize(p + float2(0.0001, 0.0001));
    float2 refOffset = nrm * edgeBand * gParams.y * 10.0 / max(gSizePx, float2(1.0, 1.0));
    float2 sampleUv = saturate(i.uv - refOffset);

    float3 col = gTex.Sample(gSamp, sampleUv).rgb;

    // Saturation adjustment
    float lum = dot(col, float3(0.299, 0.587, 0.114));
    col = saturate(lerp(float3(lum, lum, lum), col, gParams.z));

    // Tint mix
    col = lerp(col, gTintColor.rgb, gTintColor.w * 0.72);

    // Specular Fresnel rim highlight
    float rim = saturate(1.0 - abs(d + 1.0) / 1.8) * (0.14 + 0.16 * gParams.y);
    col += float3(rim, rim * 1.03, rim * 1.08);

    // Optional sliding elevated inner lens (e.g. Alt+Tab active card)
    if (gLensParams.x > 0.5) {
        float2 lCenter = (gLensRect.xy + gLensRect.zw) * 0.5;
        float2 lHalf = max((gLensRect.zw - gLensRect.xy) * 0.5, float2(1.0, 1.0));
        float ld = SdRoundBox(px - lCenter, lHalf, min(gLensParams.y, min(lHalf.x, lHalf.y)));
        float lMask = saturate(1.0 - smoothstep(-0.5, 1.2, ld));
        float lRim = saturate(1.0 - abs(ld + 1.0) / 2.2);
        col = lerp(col, saturate(col * 1.18 + float3(0.07, 0.09, 0.12)), lMask * 0.75);
        col += float3(0.45, 0.62, 0.92) * lRim * 0.42;
    }

    return float4(col * outerAlpha, outerAlpha);
}
)HLSL";

struct ShaderBlobs {
    std::vector<uint8_t> vs;
    std::vector<uint8_t> psDown;
    std::vector<uint8_t> psUp;
    std::vector<uint8_t> psComp;
};

struct alignas(16) GlassConstants {
    float texelSize[2];
    float sizePx[2];
    float tintColor[4];
    float params[4];
    float lensRect[4];
    float lensParams[4];
};

bool LoadShaderCache(uint64_t hash, ShaderBlobs& out) {
    std::wstring path = GetShaderCachePath(false);
    if (path.empty()) return false;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD magic = 0, ver = 0, got = 0;
    uint64_t fhash = 0;
    uint32_t lens[4]{};
    bool ok = ReadFile(hf, &magic, 4, &got, nullptr) && got == 4 && magic == kShaderCacheMagic &&
              ReadFile(hf, &ver, 4, &got, nullptr) && got == 4 && ver == kShaderCacheVersion &&
              ReadFile(hf, &fhash, 8, &got, nullptr) && got == 8 && fhash == hash &&
              ReadFile(hf, lens, 16, &got, nullptr) && got == 16;
    auto rd = [&](std::vector<uint8_t>& v, uint32_t n) {
        if (!ok || n == 0 || n > 1024 * 1024) { ok = false; return; }
        v.resize(n);
        ok = ReadFile(hf, v.data(), n, &got, nullptr) && got == n;
    };
    rd(out.vs, lens[0]);
    rd(out.psDown, lens[1]);
    rd(out.psUp, lens[2]);
    rd(out.psComp, lens[3]);
    CloseHandle(hf);
    return ok;
}

void SaveShaderCache(uint64_t hash, const ShaderBlobs& blobs) {
    std::wstring path = GetShaderCachePath(true);
    if (path.empty()) return;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    uint32_t lens[4] = {
        static_cast<uint32_t>(blobs.vs.size()),
        static_cast<uint32_t>(blobs.psDown.size()),
        static_cast<uint32_t>(blobs.psUp.size()),
        static_cast<uint32_t>(blobs.psComp.size()),
    };
    WriteFile(hf, &kShaderCacheMagic, 4, &wr, nullptr);
    WriteFile(hf, &kShaderCacheVersion, 4, &wr, nullptr);
    WriteFile(hf, &hash, 8, &wr, nullptr);
    WriteFile(hf, lens, 16, &wr, nullptr);
    WriteFile(hf, blobs.vs.data(), lens[0], &wr, nullptr);
    WriteFile(hf, blobs.psDown.data(), lens[1], &wr, nullptr);
    WriteFile(hf, blobs.psUp.data(), lens[2], &wr, nullptr);
    WriteFile(hf, blobs.psComp.data(), lens[3], &wr, nullptr);
    CloseHandle(hf);
}

bool CompileOrLoadShaders(ShaderBlobs& out) {
    const uint64_t hash = Fnv1a64(kHyperGlassHlsl, std::strlen(kHyperGlassHlsl));
    if (LoadShaderCache(hash, out)) return true;

    HMODULE hComp = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!hComp) return false;
    auto fnCompile = reinterpret_cast<pD3DCompile>(GetProcAddress(hComp, "D3DCompile"));
    if (!fnCompile) return false;

    auto compile = [&](const char* entry, const char* target, std::vector<uint8_t>& dst) -> bool {
        ComPtr<ID3DBlob> code, errs;
        HRESULT hr = fnCompile(kHyperGlassHlsl, std::strlen(kHyperGlassHlsl), nullptr, nullptr, nullptr,
                               entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errs);
        if (FAILED(hr) || !code) return false;
        const auto* ptr = static_cast<const uint8_t*>(code->GetBufferPointer());
        dst.assign(ptr, ptr + code->GetBufferSize());
        return true;
    };

    bool ok = compile("VSMain", "vs_5_0", out.vs) &&
              compile("PSDownsample", "ps_5_0", out.psDown) &&
              compile("PSUpsample", "ps_5_0", out.psUp) &&
              compile("PSComposite", "ps_5_0", out.psComp);
    if (ok) SaveShaderCache(hash, out);
    return ok;
}

constexpr PCWSTR kHgOverlayClass = L"MacIslandDock_HyperGlassUnderlay";

}  // namespace

struct HyperGlassHost::Impl {
    HWND target = nullptr;
    HWND underlay = nullptr;
    HyperGlassParams params{};
    GlassCare care = GlassCare::Front;
    RECT lastScreenRc{};
    int width = 0;
    int height = 0;
    HMONITOR dupMon = nullptr;
    bool timerRunning = false;
    bool hasCapturedFrame = false;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDCompositionDevice> dcomp;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID3D11RenderTargetView> swapRtv;

    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> psDown;
    ComPtr<ID3D11PixelShader> psUp;
    ComPtr<ID3D11PixelShader> psComp;
    ComPtr<ID3D11SamplerState> samp;
    ComPtr<ID3D11Buffer> cb;

    ComPtr<IDXGIOutputDuplication> dupl;
    ComPtr<ID3D11Texture2D> captureTex;
    ComPtr<ID3D11ShaderResourceView> captureSrv;

    static constexpr int kMipLevels = 4;
    ComPtr<ID3D11Texture2D> mipTex[kMipLevels];
    ComPtr<ID3D11RenderTargetView> mipRtv[kMipLevels];
    ComPtr<ID3D11ShaderResourceView> mipSrv[kMipLevels];
    int mipW[kMipLevels]{};
    int mipH[kMipLevels]{};

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (msg == WM_TIMER && wp == kHgTimerId && self) {
            self->Tick();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    bool InitDevice() {
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL flOut = D3D_FEATURE_LEVEL_11_0;
        const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                     fls, 2, D3D11_SDK_VERSION, &device, &flOut, &ctx)) || !device) {
            return false;
        }

        ShaderBlobs blobs;
        if (!CompileOrLoadShaders(blobs)) return false;
        if (FAILED(device->CreateVertexShader(blobs.vs.data(), blobs.vs.size(), nullptr, &vs)) ||
            FAILED(device->CreatePixelShader(blobs.psDown.data(), blobs.psDown.size(), nullptr, &psDown)) ||
            FAILED(device->CreatePixelShader(blobs.psUp.data(), blobs.psUp.size(), nullptr, &psUp)) ||
            FAILED(device->CreatePixelShader(blobs.psComp.data(), blobs.psComp.size(), nullptr, &psComp))) {
            return false;
        }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sd, &samp))) return false;

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(GlassConstants);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &cb))) return false;

        ComPtr<IDXGIDevice> dxgiDev;
        if (FAILED(device.As(&dxgiDev))) return false;
        if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&dcomp)))) return false;
        return true;
    }

    bool EnsureUnderlayWindow() {
        if (underlay && IsWindow(underlay)) return true;
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        static bool s_reg = false;
        if (!s_reg) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = WndProc;
            wc.hInstance = hInst;
            wc.lpszClassName = kHgOverlayClass;
            RegisterClassExW(&wc);
            s_reg = true;
        }
        underlay = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
            kHgOverlayClass, L"", WS_POPUP,
            0, 0, 16, 16, nullptr, nullptr, hInst, this);
        if (!underlay) return false;
        // Exclude underlay from capture to prevent self-feedback loops
        SetWindowDisplayAffinity(underlay, 0x00000011u /* WDA_EXCLUDEFROMCAPTURE */);
        if (FAILED(dcomp->CreateTargetForHwnd(underlay, TRUE, &dcompTarget)) ||
            FAILED(dcomp->CreateVisual(&dcompVisual)) ||
            FAILED(dcompTarget->SetRoot(dcompVisual.Get()))) {
            return false;
        }
        return true;
    }

    void ReleaseSurfaces() {
        swapRtv.Reset();
        if (dcompVisual) dcompVisual->SetContent(nullptr);
        if (dcomp) dcomp->Commit();
        swapChain.Reset();
        captureSrv.Reset();
        captureTex.Reset();
        for (int i = 0; i < kMipLevels; i++) {
            mipSrv[i].Reset();
            mipRtv[i].Reset();
            mipTex[i].Reset();
            mipW[i] = mipH[i] = 0;
        }
        hasCapturedFrame = false;
    }

    void ReleaseDuplication() {
        dupl.Reset();
        dupMon = nullptr;
    }

    void TrimDevice() {
        ComPtr<IDXGIDevice3> d3;
        if (device && SUCCEEDED(device.As(&d3)) && d3) {
            d3->Trim();
        }
    }

    bool EnsureSized(int w, int h) {
        if (w <= 4 || h <= 4) return false;
        if (w == width && h == height && swapChain && captureTex) return true;
        ReleaseSurfaces();
        width = w;
        height = h;

        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(device.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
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
        if (FAILED(factory->CreateSwapChainForComposition(device.Get(), &scd, nullptr, &swapChain))) {
            return false;
        }

        ComPtr<ID3D11Texture2D> backBuf;
        if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf))) ||
            FAILED(device->CreateRenderTargetView(backBuf.Get(), nullptr, &swapRtv))) {
            return false;
        }
        dcompVisual->SetContent(swapChain.Get());
        dcomp->Commit();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &captureTex)) ||
            FAILED(device->CreateShaderResourceView(captureTex.Get(), nullptr, &captureSrv))) {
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
            if (FAILED(device->CreateTexture2D(&td, nullptr, &mipTex[i])) ||
                FAILED(device->CreateRenderTargetView(mipTex[i].Get(), nullptr, &mipRtv[i])) ||
                FAILED(device->CreateShaderResourceView(mipTex[i].Get(), nullptr, &mipSrv[i]))) {
                return false;
            }
        }
        return true;
    }

    bool EnsureDuplicationForMonitor(HMONITOR mon) {
        if (dupl && dupMon == mon) return true;
        ReleaseDuplication();
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(device.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter))) return false;
        ComPtr<IDXGIOutput> output;
        for (UINT i = 0; adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND; i++, output.Reset()) {
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(output->GetDesc(&od)) && od.Monitor == mon) {
                ComPtr<IDXGIOutput1> out1;
                if (SUCCEEDED(output.As(&out1)) && out1) {
                    if (SUCCEEDED(out1->DuplicateOutput(device.Get(), &dupl)) && dupl) {
                        dupMon = mon;
                        return true;
                    }
                }
                break;
            }
        }
        return false;
    }

    bool CaptureBehindRect(const RECT& sr) {
        HMONITOR mon = MonitorFromRect(&sr, MONITOR_DEFAULTTONEAREST);
        if (!EnsureDuplicationForMonitor(mon)) return false;

        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(mon, &mi)) return false;

        DXGI_OUTDUPL_FRAME_INFO fi{};
        ComPtr<IDXGIResource> res;
        HRESULT hr = dupl->AcquireNextFrame(0, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            return hasCapturedFrame;  // reuse last frame cleanly
        }
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
            ReleaseDuplication();
            return false;
        }
        if (FAILED(hr) || !res) return false;

        ComPtr<ID3D11Texture2D> desktopTex;
        if (SUCCEEDED(res.As(&desktopTex)) && desktopTex) {
            D3D11_TEXTURE2D_DESC dd{};
            desktopTex->GetDesc(&dd);
            int lx = std::clamp(static_cast<int>(sr.left - mi.rcMonitor.left), 0, static_cast<int>(dd.Width) - 1);
            int ly = std::clamp(static_cast<int>(sr.top - mi.rcMonitor.top), 0, static_cast<int>(dd.Height) - 1);
            int cw = std::min(width, static_cast<int>(dd.Width) - lx);
            int ch = std::min(height, static_cast<int>(dd.Height) - ly);
            if (cw > 0 && ch > 0) {
                D3D11_BOX box{static_cast<UINT>(lx), static_cast<UINT>(ly), 0,
                              static_cast<UINT>(lx + cw), static_cast<UINT>(ly + ch), 1};
                ctx->CopySubresourceRegion(captureTex.Get(), 0, 0, 0, 0, desktopTex.Get(), 0, &box);
                hasCapturedFrame = true;
            }
        }
        dupl->ReleaseFrame();
        return hasCapturedFrame;
    }

    void RenderPass() {
        if (!swapRtv || !captureSrv || !vs || !psDown || !psUp || !psComp) return;
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(vs.Get(), nullptr, 0);
        ctx->PSSetSamplers(0, 1, samp.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());

        ID3D11ShaderResourceView* nullSrv = nullptr;
        const int depth = std::clamp(static_cast<int>(std::lround(1.0f + params.frost * 3.0f)), 1, kMipLevels);

        // Downsample pyramid
        ID3D11ShaderResourceView* curSrc = captureSrv.Get();
        int srcW = width, srcH = height;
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
            ctx->PSSetShaderResources(0, 1, &nullSrv);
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
            ctx->PSSetShaderResources(0, 1, &nullSrv);
            curSrc = mipSrv[i].Get();
            srcW = mipW[i];
            srcH = mipH[i];
        }

        // Final optical glass composite pass
        GlassConstants k{};
        k.texelSize[0] = 1.0f / static_cast<float>(std::max(1, srcW));
        k.texelSize[1] = 1.0f / static_cast<float>(std::max(1, srcH));
        k.sizePx[0] = static_cast<float>(width);
        k.sizePx[1] = static_cast<float>(height);
        k.tintColor[0] = static_cast<float>((params.tintRgb >> 16) & 0xFF) / 255.0f;
        k.tintColor[1] = static_cast<float>((params.tintRgb >> 8) & 0xFF) / 255.0f;
        k.tintColor[2] = static_cast<float>(params.tintRgb & 0xFF) / 255.0f;
        k.tintColor[3] = std::clamp(params.tint, 0.0f, 1.0f);
        k.params[0] = std::clamp(params.frost, 0.0f, 1.0f);
        k.params[1] = std::clamp(params.refraction, 0.0f, 1.0f);
        k.params[2] = std::clamp(params.saturation, 0.5f, 1.8f);
        k.params[3] = std::max(0.0f, params.cornerRadiusPx);
        k.lensRect[0] = params.lensRectPx.left;
        k.lensRect[1] = params.lensRectPx.top;
        k.lensRect[2] = params.lensRectPx.right;
        k.lensRect[3] = params.lensRectPx.bottom;
        k.lensParams[0] = params.hasLens ? 1.0f : 0.0f;
        k.lensParams[1] = params.lensRadiusPx;
        ctx->UpdateSubresource(cb.Get(), 0, nullptr, &k, 0, 0);

        D3D11_VIEWPORT vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        ctx->RSSetViewports(1, &vp);
        const float clr[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(swapRtv.Get(), clr);
        ctx->OMSetRenderTargets(1, swapRtv.GetAddressOf(), nullptr);
        ctx->PSSetShader(psComp.Get(), nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &curSrc);
        ctx->Draw(3, 0);
        ctx->PSSetShaderResources(0, 1, &nullSrv);
        swapChain->Present(0, 0);
        dcomp->Commit();
    }

    void UpdateTimer() {
        if (!underlay || !IsWindow(underlay)) return;
        UINT interval = 0;
        if (care == GlassCare::Front) interval = 16;
        else if (care == GlassCare::Behind && !params.freezeUnfocused) interval = 66;  // ~15 FPS
        if (interval > 0) {
            SetTimer(underlay, kHgTimerId, interval, nullptr);
            timerRunning = true;
        } else if (timerRunning) {
            KillTimer(underlay, kHgTimerId);
            timerRunning = false;
        }
    }

    void Tick() {
        if (!target || !IsWindow(target) || !IsWindowVisible(target) || IsIconic(target)) {
            if (underlay) ShowWindow(underlay, SW_HIDE);
            ReleaseDuplication();
            return;
        }
        RECT sr{};
        if (!GetWindowRect(target, &sr)) return;
        int w = sr.right - sr.left;
        int h = sr.bottom - sr.top;
        if (w <= 4 || h <= 4) return;
        if (!EnsureSized(w, h)) return;
        SetWindowPos(underlay, target, sr.left, sr.top, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        lastScreenRc = sr;
        if (CaptureBehindRect(sr)) {
            RenderPass();
        }
    }
};

HyperGlassHost::HyperGlassHost() = default;
HyperGlassHost::~HyperGlassHost() { Detach(); }

bool HyperGlassHost::Attach(HWND targetWnd) {
    if (!targetWnd || !IsWindow(targetWnd)) return false;
    if (m_attached && m_impl && m_impl->target == targetWnd) return true;
    Detach();
    auto* impl = new Impl();
    impl->target = targetWnd;
    if (!impl->InitDevice() || !impl->EnsureUnderlayWindow()) {
        impl->ReleaseSurfaces();
        impl->ReleaseDuplication();
        if (impl->underlay && IsWindow(impl->underlay)) DestroyWindow(impl->underlay);
        delete impl;
        return false;
    }
    m_impl = impl;
    m_attached = true;
    UpdateBounds();
    impl->UpdateTimer();
    return true;
}

void HyperGlassHost::Detach() {
    if (!m_impl) return;
    if (m_impl->underlay && IsWindow(m_impl->underlay)) {
        KillTimer(m_impl->underlay, kHgTimerId);
        ShowWindow(m_impl->underlay, SW_HIDE);
    }
    m_impl->ReleaseSurfaces();
    m_impl->ReleaseDuplication();
    m_impl->TrimDevice();
    if (m_impl->underlay && IsWindow(m_impl->underlay)) {
        DestroyWindow(m_impl->underlay);
    }
    delete m_impl;
    m_impl = nullptr;
    m_attached = false;
}

void HyperGlassHost::SetParams(const HyperGlassParams& params) {
    if (!m_impl) return;
    m_impl->params = params;
    m_impl->UpdateTimer();
    if (m_impl->hasCapturedFrame) m_impl->RenderPass();
}

void HyperGlassHost::SetCare(GlassCare care) {
    if (!m_impl) return;
    m_impl->care = care;
    if (care == GlassCare::Hidden) {
        if (m_impl->underlay) ShowWindow(m_impl->underlay, SW_HIDE);
        m_impl->ReleaseDuplication();
        m_impl->TrimDevice();
    }
    m_impl->UpdateTimer();
}

void HyperGlassHost::UpdateBounds() {
    if (!m_impl || !m_impl->target || !IsWindow(m_impl->target)) return;
    if (m_impl->care == GlassCare::Hidden || !IsWindowVisible(m_impl->target) || IsIconic(m_impl->target)) {
        if (m_impl->underlay) ShowWindow(m_impl->underlay, SW_HIDE);
        return;
    }
    RECT sr{};
    if (!GetWindowRect(m_impl->target, &sr)) return;
    int w = sr.right - sr.left;
    int h = sr.bottom - sr.top;
    if (w > 4 && h > 4 && m_impl->EnsureSized(w, h)) {
        SetWindowPos(m_impl->underlay, m_impl->target, sr.left, sr.top, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        m_impl->lastScreenRc = sr;
    }
}

void HyperGlassHost::RenderNow() {
    if (!m_impl) return;
    m_impl->Tick();
}

}  // namespace hyperglass
