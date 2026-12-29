#include "snip_recorder.h"

#include <audioclient.h>
#include <codecapi.h>
#include <icodecapi.h>
#include <d3d10.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <inspectable.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <propsys.h>
#include <propvarutil.h>
#include <windows.graphics.capture.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#ifndef AUDCLNT_STREAMFLAGS_LOOPBACK
#define AUDCLNT_STREAMFLAGS_LOOPBACK 0x00020000
#endif

using Microsoft::WRL::ComPtr;

namespace macsnip {
namespace {

// Explicit GUIDs for MinGW Clang 20 (avoids missing ksguid/codecapi/declspec uuid symbols)
constexpr GUID kKsDataFormatSubtypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kIidDirect3DDxgiInterfaceAccess = {
    0xA9B3D012, 0x3DF2, 0x4EE3, {0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1}};
constexpr GUID kCodecApiGopSize = {
    0x95f31b26, 0x95a4, 0x41aa, {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}};
constexpr GUID kSampleSlotTokenGuid = {
    0x7E4B2F91, 0x3C6A, 0x4D82, {0xA1, 0x55, 0x0C, 0x8F, 0x62, 0x93, 0xB4, 0x2E}};
constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

constexpr int kNv12PoolSize = 8;

struct IDirect3DDxgiInterfaceAccess : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** p) = 0;
};

// Lightweight thread-safe slot pool so in-flight async HW encoder samples never collide
// with the next frame's VideoProcessorBlt destination texture.
struct Nv12SlotPool {
    std::mutex mu;
    std::vector<int> freeSlots;
    HANDLE availEvent = nullptr;

    explicit Nv12SlotPool(int count) {
        availEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        freeSlots.reserve(static_cast<size_t>(count));
        for (int i = count - 1; i >= 0; --i) {
            freeSlots.push_back(i);
        }
    }
    ~Nv12SlotPool() {
        if (availEvent) {
            CloseHandle(availEvent);
            availEvent = nullptr;
        }
    }
    int Acquire(DWORD timeoutMs) {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (!freeSlots.empty()) {
                const int s = freeSlots.back();
                freeSlots.pop_back();
                return s;
            }
        }
        if (availEvent && WaitForSingleObject(availEvent, timeoutMs) == WAIT_OBJECT_0) {
            std::lock_guard<std::mutex> lock(mu);
            if (!freeSlots.empty()) {
                const int s = freeSlots.back();
                freeSlots.pop_back();
                return s;
            }
        }
        return -1;
    }
    void Release(int slot) {
        {
            std::lock_guard<std::mutex> lock(mu);
            freeSlots.push_back(slot);
        }
        if (availEvent) SetEvent(availEvent);
    }
};

class Nv12SlotToken final : public IUnknown {
public:
    Nv12SlotToken(std::shared_ptr<Nv12SlotPool> pool, int slot)
        : m_pool(std::move(pool)), m_slot(slot) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_ref));
    }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (r == 0) delete this;
        return r;
    }

private:
    ~Nv12SlotToken() {
        if (m_pool && m_slot >= 0) {
            m_pool->Release(m_slot);
        }
    }

    LONG m_ref = 1;
    std::shared_ptr<Nv12SlotPool> m_pool;
    int m_slot = -1;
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

std::wstring FormatHrError(PCWSTR stage, HRESULT hr) {
    WCHAR buf[192]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"%ls (0x%08X)", stage, static_cast<unsigned>(hr));
    return buf;
}

struct ScopedTimerPeriod {
    bool active = false;
    explicit ScopedTimerPeriod(UINT ms = 1) {
        active = (timeBeginPeriod(ms) == TIMERR_NOERROR);
    }
    ~ScopedTimerPeriod() {
        if (active) timeEndPeriod(1);
    }
};

struct WinrtApartmentGuard {
    bool ok = false;
    WinrtApartmentGuard() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            ok = true;
        } catch (...) {
            ok = false;
        }
    }
    ~WinrtApartmentGuard() {
        if (ok) {
            try { winrt::uninit_apartment(); } catch (...) {}
        }
    }
};

struct MfGuard {
    bool ok = false;
    MfGuard() { ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL)); }
    ~MfGuard() { if (ok) MFShutdown(); }
};

ComPtr<IDXGIAdapter1> LocateMonitorAdapter(HMONITOR mon) {
    if (!mon) return nullptr;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) return nullptr;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT ai = 0; factory->EnumAdapters1(ai, &adapter) != DXGI_ERROR_NOT_FOUND; ai++, adapter.Reset()) {
        ComPtr<IDXGIOutput> output;
        for (UINT oi = 0; adapter->EnumOutputs(oi, &output) != DXGI_ERROR_NOT_FOUND; oi++, output.Reset()) {
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(output->GetDesc(&od)) && od.Monitor == mon) {
                return adapter;
            }
        }
    }
    return nullptr;
}

bool CreateRecorderD3DDevice(HMONITOR mon,
                             ComPtr<ID3D11Device>& outDev,
                             ComPtr<ID3D11DeviceContext>& outCtx) {
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
    };
    ComPtr<IDXGIAdapter1> adapter = LocateMonitorAdapter(mon);
    const UINT flagSets[] = {
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
    };
    for (UINT flags : flagSets) {
        if (adapter) {
            HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                           flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                           &outDev, nullptr, &outCtx);
            if (SUCCEEDED(hr) && outDev && outCtx) break;
            outDev.Reset();
            outCtx.Reset();
        }
    }
    if (!outDev) {
        for (UINT flags : flagSets) {
            HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                           flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                           &outDev, nullptr, &outCtx);
            if (SUCCEEDED(hr) && outDev && outCtx) break;
            outDev.Reset();
            outCtx.Reset();
        }
    }
    if (!outDev || !outCtx) return false;
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(outDev.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }
    return true;
}

// Converts a WASAPI mix-format buffer into stereo 48 kHz 16-bit PCM.
void ConvertToStereo48kPcm16(const uint8_t* src,
                             UINT32 srcFrames,
                             const WAVEFORMATEX* fmt,
                             bool silent,
                             std::vector<int16_t>& outPcm) {
    outPcm.clear();
    if (!fmt || srcFrames == 0 || fmt->nSamplesPerSec == 0 || fmt->nChannels == 0) return;

    const bool isFloat =
        (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
        (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22 &&
         std::memcmp(&reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt)->SubFormat,
                     &kKsDataFormatSubtypeIeeeFloat, sizeof(GUID)) == 0);
    const bool isPcm16 = (fmt->wBitsPerSample == 16 && !isFloat);
    const bool isPcm32 = (fmt->wBitsPerSample == 32 && !isFloat);

    const double ratio = 48000.0 / static_cast<double>(fmt->nSamplesPerSec);
    const UINT32 dstFrames = std::max(1u, static_cast<UINT32>(std::llround(static_cast<double>(srcFrames) * ratio)));
    outPcm.resize(static_cast<size_t>(dstFrames) * 2u, 0);
    if (silent || !src) return;

    auto readSample = [&](UINT32 frameIdx, UINT32 ch) -> float {
        if (frameIdx >= srcFrames) frameIdx = srcFrames - 1;
        if (ch >= fmt->nChannels) ch = fmt->nChannels - 1;
        const size_t byteOff = static_cast<size_t>(frameIdx) * fmt->nBlockAlign +
                               static_cast<size_t>(ch) * (fmt->wBitsPerSample / 8u);
        if (isFloat && fmt->wBitsPerSample == 32) {
            float v = 0.0f;
            std::memcpy(&v, src + byteOff, sizeof(float));
            return std::clamp(v, -1.0f, 1.0f);
        }
        if (isPcm16) {
            int16_t v = 0;
            std::memcpy(&v, src + byteOff, sizeof(int16_t));
            return static_cast<float>(v) / 32768.0f;
        }
        if (isPcm32) {
            int32_t v = 0;
            std::memcpy(&v, src + byteOff, sizeof(int32_t));
            return static_cast<float>(static_cast<double>(v) / 2147483648.0);
        }
        return 0.0f;
    };

    const UINT32 rightCh = (fmt->nChannels >= 2) ? 1u : 0u;
    for (UINT32 i = 0; i < dstFrames; i++) {
        const double srcPos = static_cast<double>(i) / ratio;
        const UINT32 i0 = std::min(srcFrames - 1u, static_cast<UINT32>(srcPos));
        const UINT32 i1 = std::min(srcFrames - 1u, i0 + 1u);
        const float frac = static_cast<float>(srcPos - static_cast<double>(i0));
        const float l = readSample(i0, 0) * (1.0f - frac) + readSample(i1, 0) * frac;
        const float r = readSample(i0, rightCh) * (1.0f - frac) + readSample(i1, rightCh) * frac;
        outPcm[static_cast<size_t>(i) * 2u] = static_cast<int16_t>(std::lround(std::clamp(l, -1.0f, 1.0f) * 32767.0f));
        outPcm[static_cast<size_t>(i) * 2u + 1u] = static_cast<int16_t>(std::lround(std::clamp(r, -1.0f, 1.0f) * 32767.0f));
    }
}

struct AudioCaptureCtx {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    WAVEFORMATEX* mixFmt = nullptr;
    DWORD streamIndex = 0;
    bool active = false;

    void Release() {
        if (client) client->Stop();
        capture.Reset();
        client.Reset();
        device.Reset();
        if (mixFmt) {
            CoTaskMemFree(mixFmt);
            mixFmt = nullptr;
        }
        active = false;
    }
};

bool InitWasapiLoopback(AudioCaptureCtx& ctx) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &ctx.device)) || !ctx.device) {
        return false;
    }
    if (FAILED(ctx.device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(ctx.client.GetAddressOf()))) || !ctx.client) {
        ctx.Release();
        return false;
    }
    if (FAILED(ctx.client->GetMixFormat(&ctx.mixFmt)) || !ctx.mixFmt) {
        ctx.Release();
        return false;
    }
    // 200 ms shared loopback buffer
    const REFERENCE_TIME bufDur = 2000000;
    if (FAILED(ctx.client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                      bufDur, 0, ctx.mixFmt, nullptr))) {
        ctx.Release();
        return false;
    }
    if (FAILED(ctx.client->GetService(__uuidof(IAudioCaptureClient),
                                      reinterpret_cast<void**>(ctx.capture.GetAddressOf()))) || !ctx.capture) {
        ctx.Release();
        return false;
    }
    return true;
}

bool InitWasapiMic(AudioCaptureCtx& ctx, const std::wstring& deviceId) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    if (!deviceId.empty()) {
        ComPtr<IMMDevice> dev;
        if (SUCCEEDED(enumerator->GetDevice(deviceId.c_str(), &dev)) && dev) {
            DWORD st = 0;
            if (SUCCEEDED(dev->GetState(&st)) && st == DEVICE_STATE_ACTIVE) {
                ctx.device = dev;
            }
        }
    }
    if (!ctx.device) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &ctx.device)) || !ctx.device) {
            return false;
        }
    }
    if (FAILED(ctx.device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(ctx.client.GetAddressOf()))) || !ctx.client) {
        ctx.Release();
        return false;
    }
    if (FAILED(ctx.client->GetMixFormat(&ctx.mixFmt)) || !ctx.mixFmt) {
        ctx.Release();
        return false;
    }
    // 200 ms shared capture buffer
    const REFERENCE_TIME bufDur = 2000000;
    if (FAILED(ctx.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0,
                                      bufDur, 0, ctx.mixFmt, nullptr))) {
        ctx.Release();
        return false;
    }
    if (FAILED(ctx.client->GetService(__uuidof(IAudioCaptureClient),
                                      reinterpret_cast<void**>(ctx.capture.GetAddressOf()))) || !ctx.capture) {
        ctx.Release();
        return false;
    }
    return true;
}

bool AddAacAudioStream(IMFSinkWriter* writer, DWORD& outStreamIdx) {
    ComPtr<IMFMediaType> outType;
    if (FAILED(MFCreateMediaType(&outType))) return false;
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);  // 192 kbps
    outType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
    if (FAILED(writer->AddStream(outType.Get(), &outStreamIdx))) {
        return false;
    }

    ComPtr<IMFMediaType> inType;
    if (FAILED(MFCreateMediaType(&inType))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    inType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    inType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    inType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
    inType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    inType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    inType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 4);
    if (FAILED(writer->SetInputMediaType(outStreamIdx, inType.Get(), nullptr))) {
        return false;
    }
    return true;
}

struct Nv12Slot {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11VideoProcessorOutputView> outView;
};

}  // namespace

SnipRecorder::SnipRecorder() {
    m_initEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

SnipRecorder::~SnipRecorder() {
    Stop(false, nullptr);
    if (m_initEvent) {
        CloseHandle(m_initEvent);
        m_initEvent = nullptr;
    }
}

RecordingStats SnipRecorder::GetStats() const {
    std::lock_guard<std::mutex> lock(m_statsMu);
    return m_stats;
}

void SnipRecorder::SetPaused(bool paused) {
    m_paused.store(paused, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_statsMu);
    m_stats.paused = paused;
}

bool SnipRecorder::Start(const RecordingConfig& cfg, std::wstring& errOut) {
    Stop(false, nullptr);
    m_stopFlag.store(false, std::memory_order_release);
    m_discardFlag.store(false, std::memory_order_release);
    m_paused.store(false, std::memory_order_release);
    m_initDone.store(false, std::memory_order_release);
    m_initOk = false;
    if (m_initEvent) ResetEvent(m_initEvent);

    {
        std::lock_guard<std::mutex> lock(m_statsMu);
        m_stats = {};
    }

    RecordingConfig norm = cfg;
    norm.fps = NormalizeSnipFps(norm.fps);
    if (norm.outputPath.empty()) {
        norm.outputPath = MakeDefaultVideoPath();
    }

    m_worker = std::thread([this, norm]() { WorkerMain(norm); });

    if (m_initEvent) {
        WaitForSingleObject(m_initEvent, 10000);
    }
    if (!m_initOk) {
        if (m_worker.joinable()) m_worker.join();
        std::lock_guard<std::mutex> lock(m_statsMu);
        errOut = m_stats.lastError.empty() ? L"Failed to initialize recorder." : m_stats.lastError;
        return false;
    }
    return true;
}

bool SnipRecorder::Stop(bool discard, RecordingStats* finalStats) {
    m_discardFlag.store(discard, std::memory_order_release);
    m_stopFlag.store(true, std::memory_order_release);
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (finalStats) {
        *finalStats = GetStats();
    }
    return !discard;
}

void SnipRecorder::WorkerMain(RecordingConfig cfg) {
    auto signalInit = [&](bool ok, const std::wstring& err) {
        {
            std::lock_guard<std::mutex> lock(m_statsMu);
            if (!err.empty()) m_stats.lastError = err;
            m_stats.active = ok;
        }
        m_initOk = ok;
        m_active.store(ok, std::memory_order_release);
        m_initDone.store(true, std::memory_order_release);
        if (m_initEvent) SetEvent(m_initEvent);
    };

    WinrtApartmentGuard winrtGuard;
    MfGuard mfGuard;
    if (!mfGuard.ok) {
        signalInit(false, L"Media Foundation startup failed.");
        return;
    }
    ScopedTimerPeriod timerGuard(1);

    // 1. Resolve target monitor & WGC item
    HMONITOR mon = cfg.targetMonitor;
    if (cfg.shape == CaptureShape::Window && cfg.targetWindow && IsWindow(cfg.targetWindow)) {
        mon = MonitorFromWindow(cfg.targetWindow, MONITOR_DEFAULTTONEAREST);
    } else if (!mon) {
        if (cfg.shape == CaptureShape::Region) {
            POINT c{(cfg.regionScreenRect.left + cfg.regionScreenRect.right) / 2,
                    (cfg.regionScreenRect.top + cfg.regionScreenRect.bottom) / 2};
            mon = MonitorFromPoint(c, MONITOR_DEFAULTTOPRIMARY);
        } else {
            POINT zero{0, 0};
            mon = MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY);
        }
    }
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        signalInit(false, L"Monitor info query failed.");
        return;
    }

    // 2. Adapter-matched D3D11 device
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    if (!CreateRecorderD3DDevice(mon, device, ctx)) {
        signalInit(false, L"D3D11 device creation failed.");
        return;
    }

    auto createWinrtDev = GetCreateD3D11WinrtDeviceFn();
    if (!createWinrtDev) {
        signalInit(false, L"CreateDirect3D11DeviceFromDXGIDevice unavailable.");
        return;
    }

    using namespace winrt::Windows::Graphics::Capture;
    using namespace winrt::Windows::Graphics::DirectX;
    using namespace winrt::Windows::Graphics::DirectX::Direct3D11;

    IDirect3DDevice wgcDevice{nullptr};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool framePool{nullptr};
    GraphicsCaptureSession session{nullptr};

    try {
        ComPtr<IDXGIDevice> dxgiDev;
        HRESULT hr = device.As(&dxgiDev);
        if (FAILED(hr) || !dxgiDev) {
            signalInit(false, FormatHrError(L"Query IDXGIDevice", hr));
            return;
        }
        ComPtr<::IInspectable> insp;
        hr = createWinrtDev(dxgiDev.Get(), &insp);
        if (FAILED(hr) || !insp) {
            signalInit(false, FormatHrError(L"CreateDirect3D11DeviceFromDXGIDevice", hr));
            return;
        }
        wgcDevice = winrt::com_ptr<::IInspectable>{insp.Get(), winrt::take_ownership_from_abi}
                        .try_as<IDirect3DDevice>();
        insp.Detach();
        if (!wgcDevice) {
            signalInit(false, L"Failed to acquire WinRT IDirect3DDevice.");
            return;
        }

        auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        if (cfg.shape == CaptureShape::Window && cfg.targetWindow && IsWindow(cfg.targetWindow)) {
            hr = interop->CreateForWindow(cfg.targetWindow, winrt::guid_of<GraphicsCaptureItem>(),
                                          winrt::put_abi(item));
        } else {
            hr = interop->CreateForMonitor(mon, winrt::guid_of<GraphicsCaptureItem>(),
                                           winrt::put_abi(item));
        }
        if (FAILED(hr) || !item) {
            signalInit(false, FormatHrError(L"WGC CreateCaptureItem", hr));
            return;
        }
    } catch (const winrt::hresult_error& e) {
        signalInit(false, FormatHrError(L"WGC setup exception", static_cast<HRESULT>(e.code())));
        return;
    } catch (...) {
        signalInit(false, L"WGC setup unknown exception.");
        return;
    }

    auto itemSize = item.Size();
    if (itemSize.Width <= 0 || itemSize.Height <= 0) {
        signalInit(false, L"Invalid capture source size.");
        return;
    }

    // 3. Compute monitor-relative crop & even output dimensions (>= 16x16)
    int cropX = 0;
    int cropY = 0;
    int rawW = itemSize.Width;
    int rawH = itemSize.Height;
    if (cfg.shape == CaptureShape::Region) {
        int l = std::max(static_cast<int>(mi.rcMonitor.left), static_cast<int>(cfg.regionScreenRect.left));
        int t = std::max(static_cast<int>(mi.rcMonitor.top), static_cast<int>(cfg.regionScreenRect.top));
        int r = std::min(static_cast<int>(mi.rcMonitor.right), static_cast<int>(cfg.regionScreenRect.right));
        int b = std::min(static_cast<int>(mi.rcMonitor.bottom), static_cast<int>(cfg.regionScreenRect.bottom));
        if (r > l + 16 && b > t + 16) {
            cropX = l - static_cast<int>(mi.rcMonitor.left);
            cropY = t - static_cast<int>(mi.rcMonitor.top);
            rawW = r - l;
            rawH = b - t;
        }
    }
    cropX = std::clamp(cropX, 0, std::max(0, itemSize.Width - 16));
    cropY = std::clamp(cropY, 0, std::max(0, itemSize.Height - 16));
    int maxW = std::max(16, itemSize.Width - cropX);
    int maxH = std::max(16, itemSize.Height - cropY);
    int outW = std::min((rawW + 1) & ~1, maxW & ~1);
    int outH = std::min((rawH + 1) & ~1, maxH & ~1);
    if (outW < 16) outW = 16;
    if (outH < 16) outH = 16;

    // Persistent cropped BGRA GPU texture
    ComPtr<ID3D11Texture2D> latestBgraTex;
    {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(outW);
        td.Height = static_cast<UINT>(outH);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = device->CreateTexture2D(&td, nullptr, &latestBgraTex);
        if (FAILED(hr) || !latestBgraTex) {
            signalInit(false, FormatHrError(L"CreateTexture2D(BGRA)", hr));
            return;
        }
    }

    // 4. Setup GPU VideoProcessor (BGRA -> 6-slot NV12 pool) + Media Foundation DXGI Device Manager
    bool useGpuNv12 = false;
    UINT dxgiResetToken = 0;
    ComPtr<IMFDXGIDeviceManager> dxgiMgr;
    ComPtr<ID3D11VideoDevice> videoDev;
    ComPtr<ID3D11VideoContext> videoCtx;
    ComPtr<ID3D11VideoProcessorEnumerator> vpEnum;
    ComPtr<ID3D11VideoProcessor> vp;
    ComPtr<ID3D11VideoProcessorInputView> vpInView;
    Nv12Slot nv12Slots[kNv12PoolSize]{};
    auto nv12Pool = std::make_shared<Nv12SlotPool>(kNv12PoolSize);

    auto tryInitGpuNv12 = [&]() -> bool {
        if (FAILED(MFCreateDXGIDeviceManager(&dxgiResetToken, &dxgiMgr)) || !dxgiMgr) return false;
        if (FAILED(dxgiMgr->ResetDevice(device.Get(), dxgiResetToken))) return false;
        if (FAILED(device.As(&videoDev)) || !videoDev) return false;
        if (FAILED(ctx.As(&videoCtx)) || !videoCtx) return false;

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputFrameRate.Numerator = static_cast<UINT>(cfg.fps);
        cd.InputFrameRate.Denominator = 1;
        cd.InputWidth = static_cast<UINT>(outW);
        cd.InputHeight = static_cast<UINT>(outH);
        cd.OutputFrameRate.Numerator = static_cast<UINT>(cfg.fps);
        cd.OutputFrameRate.Denominator = 1;
        cd.OutputWidth = static_cast<UINT>(outW);
        cd.OutputHeight = static_cast<UINT>(outH);
        cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (FAILED(videoDev->CreateVideoProcessorEnumerator(&cd, &vpEnum)) || !vpEnum) return false;
        if (FAILED(videoDev->CreateVideoProcessor(vpEnum.Get(), 0, &vp)) || !vp) return false;

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
        ivd.FourCC = 0;
        ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivd.Texture2D.MipSlice = 0;
        ivd.Texture2D.ArraySlice = 0;
        if (FAILED(videoDev->CreateVideoProcessorInputView(latestBgraTex.Get(), vpEnum.Get(), &ivd, &vpInView)) || !vpInView) {
            return false;
        }

        D3D11_TEXTURE2D_DESC nd{};
        nd.Width = static_cast<UINT>(outW);
        nd.Height = static_cast<UINT>(outH);
        nd.MipLevels = 1;
        nd.ArraySize = 1;
        nd.Format = DXGI_FORMAT_NV12;
        nd.SampleDesc.Count = 1;
        nd.Usage = D3D11_USAGE_DEFAULT;
        nd.BindFlags = D3D11_BIND_RENDER_TARGET;

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
        ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        ovd.Texture2D.MipSlice = 0;

        for (int i = 0; i < kNv12PoolSize; i++) {
            if (FAILED(device->CreateTexture2D(&nd, nullptr, &nv12Slots[i].tex)) || !nv12Slots[i].tex) {
                return false;
            }
            if (FAILED(videoDev->CreateVideoProcessorOutputView(nv12Slots[i].tex.Get(), vpEnum.Get(),
                                                                &ovd, &nv12Slots[i].outView)) ||
                !nv12Slots[i].outView) {
                return false;
            }
        }
        return true;
    };

    useGpuNv12 = cfg.forceCpuPath ? false : tryInitGpuNv12();

    // 5. Create Media Foundation IMFSinkWriter (H.264 High Profile, optional GPU D3D manager)
    ComPtr<IMFSinkWriter> sinkWriter;
    DWORD videoStreamIdx = 0;

    auto createWriter = [&](bool withGpuNv12) -> HRESULT {
        sinkWriter.Reset();
        ComPtr<IMFAttributes> attrs;
        HRESULT hr = MFCreateAttributes(&attrs, 4);
        if (FAILED(hr)) return hr;
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        if (withGpuNv12 && dxgiMgr) {
            attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, dxgiMgr.Get());
        }
        hr = MFCreateSinkWriterFromURL(cfg.outputPath.c_str(), nullptr, attrs.Get(), &sinkWriter);
        if (FAILED(hr) || !sinkWriter) return FAILED(hr) ? hr : E_FAIL;

        const uint64_t rawBps =
            static_cast<uint64_t>(outW) * static_cast<uint64_t>(outH) *
            static_cast<uint64_t>(cfg.fps) * 18ULL / 100ULL;
        const UINT32 bitrate = static_cast<UINT32>(
            std::clamp<uint64_t>(rawBps, 4000000ULL, 55000000ULL));

        ComPtr<IMFMediaType> outType;
        if (FAILED(hr = MFCreateMediaType(&outType))) return hr;
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(outW), static_cast<UINT32>(outH));
        MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.fps), 1);
        MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(hr = sinkWriter->AddStream(outType.Get(), &videoStreamIdx))) return hr;

        ComPtr<IMFMediaType> inType;
        if (FAILED(hr = MFCreateMediaType(&inType))) return hr;
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (withGpuNv12) {
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        } else {
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            inType->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(outW * 4));
        }
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(outW), static_cast<UINT32>(outH));
        MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.fps), 1);
        MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        return sinkWriter->SetInputMediaType(videoStreamIdx, inType.Get(), nullptr);
    };

    HRESULT writerHr = createWriter(useGpuNv12);
    if (FAILED(writerHr) && useGpuNv12) {
        useGpuNv12 = false;
        for (int i = 0; i < kNv12PoolSize; i++) {
            nv12Slots[i].outView.Reset();
            nv12Slots[i].tex.Reset();
        }
        vpInView.Reset();
        vp.Reset();
        vpEnum.Reset();
        videoCtx.Reset();
        videoDev.Reset();
        dxgiMgr.Reset();
        writerHr = createWriter(false);
    }
    if (FAILED(writerHr) || !sinkWriter) {
        signalInit(false, FormatHrError(L"MF SinkWriter H.264 init", writerHr));
        return;
    }

    // Best-effort 1-second GOP keyframe interval for crisp scrubbing and trimming
    {
        ComPtr<ICodecAPI> codecApi;
        if (SUCCEEDED(sinkWriter->GetServiceForStream(videoStreamIdx, GUID_NULL, IID_PPV_ARGS(&codecApi))) && codecApi) {
            VARIANT v{};
            v.vt = VT_UI4;
            v.ulVal = static_cast<ULONG>(cfg.fps);
            codecApi->SetValue(&kCodecApiGopSize, &v);
        }
    }

    // Staging texture only if falling back to CPU RGB32 path
    ComPtr<ID3D11Texture2D> stagingTex;
    if (!useGpuNv12) {
        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = static_cast<UINT>(outW);
        sd.Height = static_cast<UINT>(outH);
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&sd, nullptr, &stagingTex)) || !stagingTex) {
            signalInit(false, L"Staging texture creation failed.");
            return;
        }
    }

    // 6. Optional WASAPI system audio loopback and/or microphone -> unified AAC stream
    AudioCaptureCtx sysCtx{};
    AudioCaptureCtx micCtx{};
    DWORD audioStreamIdx = 0;
    bool hasAudioStream = false;
    if (cfg.audioEnabled) {
        InitWasapiLoopback(sysCtx);
    }
    if (cfg.micEnabled) {
        InitWasapiMic(micCtx, cfg.micDeviceId);
    }
    if (sysCtx.client || micCtx.client) {
        if (AddAacAudioStream(sinkWriter.Get(), audioStreamIdx)) {
            hasAudioStream = true;
            sysCtx.active = (sysCtx.client != nullptr);
            micCtx.active = (micCtx.client != nullptr);
        } else {
            sysCtx.Release();
            micCtx.Release();
        }
    }

    HRESULT beginHr = sinkWriter->BeginWriting();
    if (FAILED(beginHr)) {
        sysCtx.Release();
        micCtx.Release();
        signalInit(false, FormatHrError(L"SinkWriter BeginWriting", beginHr));
        return;
    }

    // 7. Start WGC FramePool + CaptureSession (drained exclusively on pacing thread)
    bool hasFrame = false;
    uint64_t wgcFramesReceived = 0;
    uint64_t writeErrors = 0;
    uint64_t bltErrors = 0;
    uint64_t audioPackets = 0;
    uint32_t bgraHashChanges = 0;
    HRESULT devRemovedHr = S_OK;
    int lastPoolW = itemSize.Width;
    int lastPoolH = itemSize.Height;

    try {
        framePool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            wgcDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 3, itemSize);
        session = framePool.CreateCaptureSession(item);
        try { session.IsBorderRequired(false); } catch (...) {}
        try { session.IsCursorCaptureEnabled(cfg.showCursor); } catch (...) {}
        try { session.MinUpdateInterval(std::chrono::milliseconds(0)); } catch (...) {}
        session.StartCapture();
    } catch (const winrt::hresult_error& e) {
        sysCtx.Release();
        micCtx.Release();
        signalInit(false, FormatHrError(L"WGC StartCapture", static_cast<HRESULT>(e.code())));
        return;
    } catch (...) {
        sysCtx.Release();
        micCtx.Release();
        signalInit(false, L"WGC StartCapture failed.");
        return;
    }

    // Drains all queued WGC frames, keeps only the newest, and ALWAYS calls .Close()
    // so the 3-slot pool never starves on 144/180/240 Hz monitors.
    auto drainWgcFrame = [&]() {
        if (!framePool) return;
        try {
            Direct3D11CaptureFrame latest{nullptr};
            while (auto next = framePool.TryGetNextFrame()) {
                if (latest) latest.Close();
                latest = std::move(next);
            }
            if (!latest) return;

            auto csz = latest.ContentSize();
            if (csz.Width > 0 && csz.Height > 0 &&
                (csz.Width != lastPoolW || csz.Height != lastPoolH)) {
                lastPoolW = csz.Width;
                lastPoolH = csz.Height;
                latest.Close();
                framePool.Recreate(wgcDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 3, csz);
                return;
            }

            {
                auto surf = latest.Surface();
                if (surf) {
                    ComPtr<IDirect3DDxgiInterfaceAccess> access;
                    ::IUnknown* unk = static_cast<::IUnknown*>(winrt::get_abi(surf));
                    if (unk &&
                        SUCCEEDED(unk->QueryInterface(kIidDirect3DDxgiInterfaceAccess,
                                                      reinterpret_cast<void**>(access.GetAddressOf()))) &&
                        access) {
                        ComPtr<ID3D11Texture2D> srcTex;
                        if (SUCCEEDED(access->GetInterface(IID_PPV_ARGS(&srcTex))) && srcTex) {
                            D3D11_TEXTURE2D_DESC srcDesc{};
                            srcTex->GetDesc(&srcDesc);

                            const int copyX = (cfg.shape == CaptureShape::Region)
                                                  ? std::clamp(cropX, 0, std::max(0, static_cast<int>(srcDesc.Width) - 1))
                                                  : 0;
                            const int copyY = (cfg.shape == CaptureShape::Region)
                                                  ? std::clamp(cropY, 0, std::max(0, static_cast<int>(srcDesc.Height) - 1))
                                                  : 0;
                            const int copyW = std::min(outW, std::max(0, static_cast<int>(srcDesc.Width) - copyX));
                            const int copyH = std::min(outH, std::max(0, static_cast<int>(srcDesc.Height) - copyY));

                            if (copyW > 0 && copyH > 0) {
                                D3D11_BOX box{};
                                box.left = static_cast<UINT>(copyX);
                                box.top = static_cast<UINT>(copyY);
                                box.right = static_cast<UINT>(copyX + copyW);
                                box.bottom = static_cast<UINT>(copyY + copyH);
                                box.front = 0;
                                box.back = 1;
                                ctx->CopySubresourceRegion(latestBgraTex.Get(), 0, 0, 0, 0,
                                                           srcTex.Get(), 0, &box);
                                hasFrame = true;
                                wgcFramesReceived++;
                            }
                        }
                    }
                }
            }
            latest.Close();
        } catch (...) {}
    };

    // Wait briefly (up to 500 ms) for first WGC frame so recording never starts black
    for (int i = 0; i < 50; i++) {
        drainWgcFrame();
        if (hasFrame || m_stopFlag.load(std::memory_order_acquire)) break;
        Sleep(10);
    }

    {
        std::lock_guard<std::mutex> lock(m_statsMu);
        m_stats.hwAccelerated = useGpuNv12;
        m_stats.audioActive = sysCtx.active || micCtx.active;
        m_stats.micActive = micCtx.active;
        m_stats.outWidth = outW;
        m_stats.outHeight = outH;
        m_stats.wgcFramesReceived = wgcFramesReceived;
    }
    signalInit(true, L"");

    // Shared QPC clock & pause offset
    LARGE_INTEGER qpcFreq{};
    QueryPerformanceFrequency(&qpcFreq);
    LARGE_INTEGER qpcStart{};
    QueryPerformanceCounter(&qpcStart);

    std::atomic<int64_t> pausedTicksTotal{0};
    std::mutex writerMu;
    std::atomic<bool> audioStop{false};

    // Start unified WASAPI system + mic mixer thread with strictly monotonic 20 ms chunks.
    // Windows WASAPI loopback emits 0 packets during silence, which stalls MF's MP4 muxer at ~2s;
    // emitting continuous 20 ms mixed PCM frames keeps audio tightly interleaved with zero drift.
    std::thread audioThread;
    if (hasAudioStream) {
        if (sysCtx.active && FAILED(sysCtx.client->Start())) {
            sysCtx.Release();
        }
        if (micCtx.active && FAILED(micCtx.client->Start())) {
            micCtx.Release();
        }
        {
            std::lock_guard<std::mutex> lock(m_statsMu);
            m_stats.audioActive = sysCtx.active || micCtx.active;
            m_stats.micActive = micCtx.active;
        }
        if (sysCtx.active || micCtx.active) {
            audioThread = std::thread([&]() {
                constexpr size_t kChunkFrames = 960u;                // 20 ms @ 48 kHz
                constexpr size_t kChunkSamples = kChunkFrames * 2u;  // stereo int16
                constexpr LONGLONG kChunkDur100ns = 200000LL;        // 20 ms
                constexpr size_t kMaxQueueSamples = 15360u;          // 160 ms latency cap

                std::deque<int16_t> sysQ;
                std::deque<int16_t> micQ;
                std::vector<int16_t> pcm;
                std::vector<int16_t> mixChunk(kChunkSamples, 0);
                LONGLONG nextAudioTime100ns = 0;

                auto writeAudioPcm = [&](const int16_t* samples, size_t sampleCount,
                                         LONGLONG sampleTime, LONGLONG sampleDur) {
                    const DWORD byteCount = static_cast<DWORD>(sampleCount * sizeof(int16_t));
                    ComPtr<IMFMediaBuffer> buf;
                    if (SUCCEEDED(MFCreateMemoryBuffer(byteCount, &buf)) && buf) {
                        BYTE* dst = nullptr;
                        if (SUCCEEDED(buf->Lock(&dst, nullptr, nullptr)) && dst) {
                            std::memcpy(dst, samples, byteCount);
                            buf->Unlock();
                            buf->SetCurrentLength(byteCount);
                            ComPtr<IMFSample> sample;
                            if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                                sample->AddBuffer(buf.Get());
                                sample->SetSampleTime(sampleTime);
                                sample->SetSampleDuration(sampleDur);
                                std::lock_guard<std::mutex> wlock(writerMu);
                                HRESULT wrHr = sinkWriter->WriteSample(audioStreamIdx, sample.Get());
                                if (FAILED(wrHr)) {
                                    writeErrors++;
                                } else {
                                    audioPackets++;
                                }
                            }
                        }
                    }
                };

                auto drainCapture = [&](AudioCaptureCtx& c, std::deque<int16_t>& q, bool discardSamples) {
                    if (!c.active || !c.capture) return;
                    for (int iter = 0; iter < 16; iter++) {
                        UINT32 pktFrames = 0;
                        if (FAILED(c.capture->GetNextPacketSize(&pktFrames)) || pktFrames == 0) break;
                        BYTE* data = nullptr;
                        UINT32 framesRead = 0;
                        DWORD flags = 0;
                        if (FAILED(c.capture->GetBuffer(&data, &framesRead, &flags, nullptr, nullptr))) break;
                        if (!discardSamples && framesRead > 0) {
                            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                            ConvertToStereo48kPcm16(data, framesRead, c.mixFmt, silent, pcm);
                            for (int16_t s : pcm) q.push_back(s);
                            if (q.size() > kMaxQueueSamples) {
                                const size_t drop = q.size() - kMaxQueueSamples;
                                q.erase(q.begin(), q.begin() + static_cast<ptrdiff_t>(drop));
                            }
                        }
                        c.capture->ReleaseBuffer(framesRead);
                    }
                };

                while (!audioStop.load(std::memory_order_acquire)) {
                    const bool isPaused = m_paused.load(std::memory_order_acquire);
                    if (isPaused) {
                        drainCapture(sysCtx, sysQ, true);
                        drainCapture(micCtx, micQ, true);
                        sysQ.clear();
                        micQ.clear();
                        Sleep(10);
                        continue;
                    }

                    drainCapture(sysCtx, sysQ, false);
                    drainCapture(micCtx, micQ, false);

                    LARGE_INTEGER nowQpc{};
                    QueryPerformanceCounter(&nowQpc);
                    const int64_t activeTicks =
                        std::max<int64_t>(0, (nowQpc.QuadPart - qpcStart.QuadPart) -
                                                 pausedTicksTotal.load(std::memory_order_relaxed));
                    const LONGLONG now100ns =
                        static_cast<LONGLONG>(static_cast<double>(activeTicks) * 10000000.0 /
                                              static_cast<double>(qpcFreq.QuadPart));
                    int emitted = 0;
                    while (now100ns - nextAudioTime100ns >= kChunkDur100ns && emitted < 4) {
                        for (size_t i = 0; i < kChunkSamples; i++) {
                            int32_t s = 0;
                            if (!sysQ.empty()) {
                                s += sysQ.front();
                                sysQ.pop_front();
                            }
                            if (!micQ.empty()) {
                                s += micQ.front();
                                micQ.pop_front();
                            }
                            mixChunk[i] = static_cast<int16_t>(std::clamp<int32_t>(s, -32768, 32767));
                        }
                        writeAudioPcm(mixChunk.data(), mixChunk.size(),
                                      nextAudioTime100ns, kChunkDur100ns);
                        nextAudioTime100ns += kChunkDur100ns;
                        emitted++;
                    }
                    Sleep(4);
                }
            });
        }
    }

    // 8. Constant-FPS QPC pacing loop (30 / 50 / 60 / 120 FPS)
    HANDLE waitTimer = CreateWaitableTimerExW(nullptr, nullptr,
                                              CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                              TIMER_ALL_ACCESS);
    if (!waitTimer) {
        waitTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }

    const int64_t frameDur100ns = 10000000LL / cfg.fps;
    const double ticksPerFrame = static_cast<double>(qpcFreq.QuadPart) / static_cast<double>(cfg.fps);
    uint64_t encodedFrames = 0;
    bool wasPaused = false;
    int64_t pauseBeginTicks = 0;
    uint64_t fpsWindowFrames = 0;
    int64_t fpsWindowStart = qpcStart.QuadPart;
    double rollingFps = static_cast<double>(cfg.fps);

    while (!m_stopFlag.load(std::memory_order_acquire)) {
        const bool isPaused = m_paused.load(std::memory_order_acquire);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);

        if (isPaused) {
            if (!wasPaused) {
                wasPaused = true;
                pauseBeginTicks = now.QuadPart;
            }
            drainWgcFrame();  // keep draining while paused so pool never fills
            Sleep(15);
            continue;
        }
        if (wasPaused) {
            pausedTicksTotal.fetch_add(now.QuadPart - pauseBeginTicks, std::memory_order_relaxed);
            wasPaused = false;
            fpsWindowStart = now.QuadPart;
            fpsWindowFrames = 0;
        }

        const int64_t targetTick =
            qpcStart.QuadPart + pausedTicksTotal.load(std::memory_order_relaxed) +
            static_cast<int64_t>(std::llround(static_cast<double>(encodedFrames) * ticksPerFrame));

        int64_t remainTicks = targetTick - now.QuadPart;
        if (remainTicks > 0 && waitTimer) {
            const double remain100ns =
                static_cast<double>(remainTicks) * 10000000.0 / static_cast<double>(qpcFreq.QuadPart);
            if (remain100ns > 5000.0) {
                LARGE_INTEGER due{};
                due.QuadPart = -static_cast<LONGLONG>(remain100ns - 2000.0);
                SetWaitableTimer(waitTimer, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(waitTimer, 100);
            }
        }
        // Short spin for sub-millisecond cadence accuracy (critical at 120 FPS = 8.33 ms)
        while (!m_stopFlag.load(std::memory_order_acquire)) {
            QueryPerformanceCounter(&now);
            if (now.QuadPart >= targetTick) break;
            YieldProcessor();
        }
        if (m_stopFlag.load(std::memory_order_acquire)) break;

        // Drain queued WGC frames right before encoding this tick
        drainWgcFrame();

        ComPtr<IMFMediaBuffer> outBuf;
        ComPtr<IUnknown> slotToken;
        bool sampleReady = false;

        if (useGpuNv12) {
            int slot = nv12Pool->Acquire(0);
            const bool pooled = (slot >= 0);
            if (!pooled) {
                // Never deadlock when the async HW MFT buffers more than kNv12PoolSize samples:
                // cycle safely through the ring instead of starving the encoder.
                slot = static_cast<int>(encodedFrames % kNv12PoolSize);
            }
            D3D11_VIDEO_PROCESSOR_STREAM stream{};
            stream.Enable = TRUE;
            stream.pInputSurface = vpInView.Get();
            HRESULT bltHr = videoCtx->VideoProcessorBlt(vp.Get(), nv12Slots[slot].outView.Get(), 0, 1, &stream);
            if (SUCCEEDED(bltHr)) {
                ctx->Flush();
                HRESULT mbHr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D),
                                                         nv12Slots[slot].tex.Get(), 0, FALSE, &outBuf);
                if (SUCCEEDED(mbHr) && outBuf) {
                    ComPtr<IMF2DBuffer> buf2d;
                    DWORD len = 0;
                    if (SUCCEEDED(outBuf.As(&buf2d)) && buf2d &&
                        SUCCEEDED(buf2d->GetContiguousLength(&len))) {
                        outBuf->SetCurrentLength(len);
                    } else {
                        outBuf->SetCurrentLength(static_cast<DWORD>(outW * outH * 3 / 2));
                    }
                    if (pooled) {
                        slotToken.Attach(new Nv12SlotToken(nv12Pool, slot));
                    }
                    sampleReady = true;
                } else {
                    if (pooled) nv12Pool->Release(slot);
                    bltErrors++;
                }
            } else {
                bltErrors++;
            }
        } else if (stagingTex) {
            ctx->CopyResource(stagingTex.Get(), latestBgraTex.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(ctx->Map(stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                const DWORD dstStride = static_cast<DWORD>(outW * 4);
                const DWORD totalBytes = dstStride * static_cast<DWORD>(outH);
                if (SUCCEEDED(MFCreateMemoryBuffer(totalBytes, &outBuf)) && outBuf) {
                    BYTE* dst = nullptr;
                    if (SUCCEEDED(outBuf->Lock(&dst, nullptr, nullptr)) && dst) {
                        const auto* srcBytes = static_cast<const uint8_t*>(mapped.pData);
                        for (int y = 0; y < outH; y++) {
                            std::memcpy(dst + static_cast<size_t>(y) * dstStride,
                                        srcBytes + static_cast<size_t>(y) * mapped.RowPitch,
                                        dstStride);
                        }
                        outBuf->Unlock();
                        outBuf->SetCurrentLength(totalBytes);
                        sampleReady = true;
                    }
                }
                ctx->Unmap(stagingTex.Get(), 0);
            }
        }

        if (sampleReady && outBuf) {
            ComPtr<IMFSample> sample;
            if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                sample->AddBuffer(outBuf.Get());
                if (slotToken) {
                    sample->SetUnknown(kSampleSlotTokenGuid, slotToken.Get());
                }
                sample->SetSampleTime(static_cast<LONGLONG>(encodedFrames) * frameDur100ns);
                sample->SetSampleDuration(frameDur100ns);
                std::lock_guard<std::mutex> wlock(writerMu);
                HRESULT wrHr = sinkWriter->WriteSample(videoStreamIdx, sample.Get());
                if (FAILED(wrHr)) {
                    writeErrors++;
                }
            }
        }

        encodedFrames++;
        fpsWindowFrames++;

        QueryPerformanceCounter(&now);
        const int64_t activeTicks =
            std::max<int64_t>(0, (now.QuadPart - qpcStart.QuadPart) -
                                     pausedTicksTotal.load(std::memory_order_relaxed));
        const uint64_t elapsedMs =
            static_cast<uint64_t>(static_cast<double>(activeTicks) * 1000.0 /
                                  static_cast<double>(qpcFreq.QuadPart));
        const double winSec =
            static_cast<double>(now.QuadPart - fpsWindowStart) / static_cast<double>(qpcFreq.QuadPart);
        if (winSec >= 0.4) {
            rollingFps = static_cast<double>(fpsWindowFrames) / winSec;
            fpsWindowFrames = 0;
            fpsWindowStart = now.QuadPart;
        }
        {
            std::lock_guard<std::mutex> lock(m_statsMu);
            m_stats.encodedFrames = encodedFrames;
            m_stats.wgcFramesReceived = wgcFramesReceived;
            m_stats.writeErrors = writeErrors;
            m_stats.bltErrors = bltErrors;
            m_stats.audioPackets = audioPackets;
            m_stats.bgraHashChanges = bgraHashChanges;
            m_stats.devRemovedHr = devRemovedHr;
            m_stats.elapsedMs = elapsedMs;
            m_stats.actualFps = rollingFps;
        }
    }

    if (waitTimer) CloseHandle(waitTimer);

    // 9. Clean teardown in strict reverse order
    audioStop.store(true, std::memory_order_release);
    if (audioThread.joinable()) audioThread.join();
    sysCtx.Release();
    micCtx.Release();

    try {
        if (session) session.Close();
        if (framePool) framePool.Close();
    } catch (...) {}
    session = nullptr;
    framePool = nullptr;
    item = nullptr;
    wgcDevice = nullptr;

    const bool discard = m_discardFlag.load(std::memory_order_acquire);
    if (sinkWriter && !discard) {
        std::lock_guard<std::mutex> wlock(writerMu);
        HRESULT finHr = sinkWriter->Finalize();
        if (FAILED(finHr)) {
            std::lock_guard<std::mutex> lock(m_statsMu);
            m_stats.lastError = FormatHrError(L"SinkWriter Finalize", finHr);
        }
    }
    sinkWriter.Reset();

    if (discard && !cfg.outputPath.empty()) {
        DeleteFileW(cfg.outputPath.c_str());
    }

    for (int i = 0; i < kNv12PoolSize; i++) {
        nv12Slots[i].outView.Reset();
        nv12Slots[i].tex.Reset();
    }
    vpInView.Reset();
    vp.Reset();
    vpEnum.Reset();
    videoCtx.Reset();
    videoDev.Reset();
    dxgiMgr.Reset();
    stagingTex.Reset();
    latestBgraTex.Reset();
    ctx.Reset();
    device.Reset();

    {
        std::lock_guard<std::mutex> lock(m_statsMu);
        m_stats.active = false;
        m_stats.paused = false;
    }
    m_active.store(false, std::memory_order_release);
}

std::vector<AudioInputDevice> EnumAudioInputDevices() {
    std::vector<AudioInputDevice> out;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       IID_PPV_ARGS(&enumerator))) && enumerator) {
            std::wstring defaultId;
            ComPtr<IMMDevice> defDev;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &defDev)) && defDev) {
                LPWSTR idPtr = nullptr;
                if (SUCCEEDED(defDev->GetId(&idPtr)) && idPtr) {
                    defaultId = idPtr;
                    CoTaskMemFree(idPtr);
                }
            }
            ComPtr<IMMDeviceCollection> coll;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &coll)) && coll) {
                UINT count = 0;
                if (SUCCEEDED(coll->GetCount(&count))) {
                    for (UINT i = 0; i < count; i++) {
                        ComPtr<IMMDevice> dev;
                        if (FAILED(coll->Item(i, &dev)) || !dev) continue;
                        LPWSTR idPtr = nullptr;
                        if (FAILED(dev->GetId(&idPtr)) || !idPtr) continue;
                        AudioInputDevice entry{};
                        entry.id = idPtr;
                        CoTaskMemFree(idPtr);
                        entry.isDefault = (!defaultId.empty() && _wcsicmp(entry.id.c_str(), defaultId.c_str()) == 0);
                        entry.name = entry.id;
                        ComPtr<IPropertyStore> store;
                        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
                            PROPVARIANT pv{};
                            PropVariantInit(&pv);
                            if (SUCCEEDED(store->GetValue(kPkeyDeviceFriendlyName, &pv)) &&
                                pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0]) {
                                entry.name = pv.pwszVal;
                            }
                            PropVariantClear(&pv);
                        }
                        out.push_back(std::move(entry));
                    }
                }
            }
        }
    }
    if (SUCCEEDED(coHr)) CoUninitialize();
    return out;
}

}  // namespace macsnip
