#include "snip_trimmer.h"
#include "snip_capture.h"
#include "../mac_gradient_theme.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <audioclient.h>
#include <codecapi.h>
#include <icodecapi.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <wrl/client.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace macsnip {
namespace {

constexpr PCWSTR kTrimmerClass = L"MacSnip_Trimmer";
constexpr UINT_PTR kPlayTimerId = 201;
constexpr UINT WM_APP_TRIM_PROGRESS = WM_APP + 410;
constexpr UINT WM_APP_TRIM_DONE = WM_APP + 411;
constexpr UINT WM_APP_THUMBS_READY = WM_APP + 412;

constexpr GUID kCodecApiGopSizeTrim = {
    0x95f31b26, 0x95a4, 0x41aa, {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}};
constexpr GUID kKsDataFormatSubtypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr int kFilmstripCount = 10;
constexpr int64_t kMinTrimDuration100ns = 2000000LL;  // 0.2 s

constexpr int kBtnClose = 1;
constexpr int kBtnPlayPause = 2;
constexpr int kBtnReset = 3;
constexpr int kBtnSaveAs = 4;
constexpr int kBtnReplace = 5;
constexpr int kBtnMute = 6;

struct MfSessionGuard {
    bool ok = false;
    MfSessionGuard() { ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL)); }
    ~MfSessionGuard() { if (ok) MFShutdown(); }
};

struct FrameBgra {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;  // top-down 32bpp BGRA
};

inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline int ScalePx(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

inline float ToDip(int px, float scale) {
    return static_cast<float>(px) / std::max(0.5f, scale);
}

std::wstring FormatTimeSecTenth(int64_t t100ns) {
    if (t100ns < 0) t100ns = 0;
    const double secTotal = static_cast<double>(t100ns) / 10000000.0;
    const int mins = static_cast<int>(secTotal) / 60;
    const double rem = secTotal - static_cast<double>(mins * 60);
    WCHAR buf[48]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"%02d:%04.1f", mins, rem);
    return buf;
}

HRESULT SeekSourceReader(IMFSourceReader* reader, int64_t pos100ns) {
    if (!reader) return E_POINTER;
    PROPVARIANT var{};
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = std::max<int64_t>(0, pos100ns);
    HRESULT hr = reader->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);
    return hr;
}

bool QueryReaderDuration(IMFSourceReader* reader, int64_t& outDur100ns) {
    outDur100ns = 0;
    if (!reader) return false;
    PROPVARIANT var{};
    PropVariantInit(&var);
    HRESULT hr = reader->GetPresentationAttribute(
        static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var);
    if (SUCCEEDED(hr)) {
        if (var.vt == VT_UI8) outDur100ns = static_cast<int64_t>(var.uhVal.QuadPart);
        else if (var.vt == VT_I8) outDur100ns = var.hVal.QuadPart;
    }
    PropVariantClear(&var);
    return outDur100ns > 0;
}

struct VideoTypeInfo {
    int bufW = 0;
    int bufH = 0;
    int visX = 0;
    int visY = 0;
    int visW = 0;
    int visH = 0;
    int32_t stride = 0;
};

// Reads current video sample into top-down BGRA using IMF2DBuffer::Lock2D when available
// so macroblock-padded H.264 widths (e.g. 1612 -> 1616) never produce diagonal stripes.
bool SampleToBgra(IMFSample* sample, const VideoTypeInfo& vti,
                  int maxOutW, FrameBgra& out) {
    if (!sample || vti.visW <= 0 || vti.visH <= 0) return false;

    const int srcW = vti.visW;
    const int srcH = vti.visH;
    int dstW = srcW;
    int dstH = srcH;
    if (maxOutW > 0 && srcW > maxOutW) {
        dstW = maxOutW;
        dstH = std::max(1, static_cast<int>(std::llround(static_cast<double>(srcH) * maxOutW / srcW)));
    }

    auto copyFrom2d = [&](const BYTE* scanline0, LONG pitch) -> bool {
        if (!scanline0 || pitch == 0) return false;
        out.width = dstW;
        out.height = dstH;
        out.pixels.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u);
        for (int y = 0; y < dstH; y++) {
            const int sy = (dstH == srcH) ? y : (y * srcH / dstH);
            const int srcY = std::clamp(vti.visY + sy, 0, std::max(0, vti.bufH - 1));
            const BYTE* srcRow = scanline0 + static_cast<ptrdiff_t>(srcY) * static_cast<ptrdiff_t>(pitch) +
                                 static_cast<ptrdiff_t>(vti.visX) * 4;
            uint8_t* dstRow = out.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u;
            if (dstW == srcW) {
                std::memcpy(dstRow, srcRow, static_cast<size_t>(dstW) * 4u);
            } else {
                for (int x = 0; x < dstW; x++) {
                    const int sx = x * srcW / dstW;
                    std::memcpy(dstRow + static_cast<size_t>(x) * 4u,
                                srcRow + static_cast<size_t>(sx) * 4u, 4u);
                }
            }
            for (int x = 0; x < dstW; x++) {
                dstRow[static_cast<size_t>(x) * 4u + 3u] = 0xFF;
            }
        }
        return true;
    };

    // Preferred path: IMF2DBuffer::Lock2D (scanline0 is ALWAYS the top row, pitch is signed!)
    ComPtr<IMFMediaBuffer> buf0;
    if (SUCCEEDED(sample->GetBufferByIndex(0, &buf0)) && buf0) {
        ComPtr<IMF2DBuffer> buf2d;
        if (SUCCEEDED(buf0.As(&buf2d)) && buf2d) {
            BYTE* scanline0 = nullptr;
            LONG pitch = 0;
            if (SUCCEEDED(buf2d->Lock2D(&scanline0, &pitch)) && scanline0 && pitch != 0) {
                const bool ok = copyFrom2d(scanline0, pitch);
                buf2d->Unlock2D();
                if (ok) return true;
            }
        }
    }

    // Fallback path: contiguous buffer with negotiated MF_MT_DEFAULT_STRIDE
    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) return false;
    BYTE* data = nullptr;
    DWORD curLen = 0;
    if (FAILED(buf->Lock(&data, nullptr, &curLen)) || !data) return false;

    const int32_t stride = (vti.stride != 0) ? vti.stride : (vti.bufW * 4);
    const int absStride = std::abs(stride);
    const size_t minNeed = static_cast<size_t>(absStride) * static_cast<size_t>(std::max(1, vti.bufH - 1)) +
                           static_cast<size_t>(vti.bufW) * 4u;
    bool ok = false;
    if (curLen >= minNeed) {
        if (stride < 0) {
            const BYTE* topRow = data + static_cast<size_t>(vti.bufH - 1) * static_cast<size_t>(absStride);
            ok = copyFrom2d(topRow, -static_cast<LONG>(absStride));
        } else {
            ok = copyFrom2d(data, static_cast<LONG>(absStride));
        }
    }
    buf->Unlock();
    return ok;
}

bool GetVideoTypeInfo(IMFSourceReader* reader, VideoTypeInfo& out) {
    out = {};
    ComPtr<IMFMediaType> mt;
    if (FAILED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &mt)) || !mt) {
        return false;
    }
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0) {
        return false;
    }
    out.bufW = static_cast<int>(w);
    out.bufH = static_cast<int>(h);
    out.visX = 0;
    out.visY = 0;
    out.visW = out.bufW;
    out.visH = out.bufH;

    // Respect MF_MT_MINIMUM_DISPLAY_APERTURE when decoder pads dimensions to macroblock multiples
    MFVideoArea area{};
    UINT32 blobSz = 0;
    if (SUCCEEDED(mt->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area),
                              sizeof(area), &blobSz)) &&
        blobSz == sizeof(area) && area.Area.cx > 0 && area.Area.cy > 0) {
        out.visX = std::clamp(static_cast<int>(area.OffsetX.value), 0, std::max(0, out.bufW - 1));
        out.visY = std::clamp(static_cast<int>(area.OffsetY.value), 0, std::max(0, out.bufH - 1));
        out.visW = std::clamp(static_cast<int>(area.Area.cx), 1, out.bufW - out.visX);
        out.visH = std::clamp(static_cast<int>(area.Area.cy), 1, out.bufH - out.visY);
    }

    UINT32 rawStride = 0;
    if (SUCCEEDED(mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride)) && rawStride != 0) {
        out.stride = static_cast<int32_t>(rawStride);
    } else {
        LONG calcStride = 0;
        if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(BI_RGB, w, &calcStride)) && calcStride != 0) {
            out.stride = static_cast<int32_t>(calcStride);
        } else {
            out.stride = static_cast<int32_t>(w) * 4;
        }
    }
    return true;
}

bool ReadNextVideoSample(IMFSourceReader* reader, VideoTypeInfo& vti,
                         ComPtr<IMFSample>& outSample, LONGLONG& outTs, bool& outEos) {
    outSample.Reset();
    outTs = 0;
    outEos = false;
    if (!reader) return false;
    for (int attempt = 0; attempt < 12; attempt++) {
        DWORD streamFlags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        HRESULT hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                        0, nullptr, &streamFlags, &ts, &sample);
        if (FAILED(hr)) return false;
        if (streamFlags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            GetVideoTypeInfo(reader, vti);
            continue;
        }
        if (streamFlags & MF_SOURCE_READERF_ENDOFSTREAM) {
            outEos = true;
            return false;
        }
        if (!sample) continue;
        outSample = std::move(sample);
        outTs = ts;
        return true;
    }
    return false;
}

bool SeekAndDecodeExactVideoFrame(IMFSourceReader* reader, VideoTypeInfo& vti,
                                  int64_t target100ns, int maxSkipFrames, int maxOutW,
                                  FrameBgra& outFrame, LONGLONG& outActualTs) {
    outActualTs = 0;
    if (!reader) return false;
    if (FAILED(SeekSourceReader(reader, target100ns))) return false;
    ComPtr<IMFSample> bestSample;
    LONGLONG bestTs = 0;
    for (int i = 0; i < maxSkipFrames; i++) {
        ComPtr<IMFSample> sample;
        LONGLONG ts = 0;
        bool eos = false;
        if (!ReadNextVideoSample(reader, vti, sample, ts, eos)) break;
        bestSample = std::move(sample);
        bestTs = ts;
        if (ts >= target100ns - 80000LL) break;  // within 8 ms of target
    }
    if (!bestSample) return false;
    if (!SampleToBgra(bestSample.Get(), vti, maxOutW, outFrame)) return false;
    outActualTs = bestTs;
    return true;
}

bool ReadVideoFrameBgra(IMFSourceReader* reader, VideoTypeInfo& vti,
                        int maxOutW, FrameBgra& out, LONGLONG* outTs = nullptr,
                        bool* outEos = nullptr) {
    if (outEos) *outEos = false;
    if (!reader) return false;
    for (int attempt = 0; attempt < 12; attempt++) {
        ComPtr<IMFSample> sample;
        LONGLONG ts = 0;
        bool eos = false;
        if (!ReadNextVideoSample(reader, vti, sample, ts, eos)) {
            if (outEos) *outEos = eos;
            return false;
        }
        if (SampleToBgra(sample.Get(), vti, maxOutW, out)) {
            if (outTs) *outTs = ts;
            return true;
        }
    }
    return false;
}

std::wstring FormatHr(PCWSTR stage, HRESULT hr) {
    WCHAR buf[192]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"%ls (0x%08X)", stage, static_cast<unsigned>(hr));
    return buf;
}

bool CreateRgb32PreviewReader(const std::wstring& path,
                              ComPtr<IMFSourceReader>& outReader,
                              VideoTypeInfo& outVti) {
    outReader.Reset();
    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 2))) return false;
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &outReader)) || !outReader) {
        return false;
    }
    ComPtr<IMFMediaType> rgb;
    if (FAILED(MFCreateMediaType(&rgb))) return false;
    rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(outReader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                              nullptr, rgb.Get()))) {
        return false;
    }
    return GetVideoTypeInfo(outReader.Get(), outVti);
}

std::vector<FrameBgra> ExtractFilmstrip(const std::wstring& path, int64_t duration100ns, int count) {
    std::vector<FrameBgra> out;
    if (duration100ns <= 0 || count <= 0) return out;
    MfSessionGuard mf;
    if (!mf.ok) return out;

    ComPtr<IMFSourceReader> reader;
    VideoTypeInfo vti{};
    if (!CreateRgb32PreviewReader(path, reader, vti)) return out;

    out.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; i++) {
        const int64_t target =
            static_cast<int64_t>((static_cast<double>(i) + 0.5) * static_cast<double>(duration100ns) /
                                 static_cast<double>(count));
        if (FAILED(SeekSourceReader(reader.Get(), target))) continue;
        FrameBgra f{};
        if (ReadVideoFrameBgra(reader.Get(), vti, 160, f)) {
            out.push_back(std::move(f));
        }
    }
    return out;
}

float GetDpiScaleForMonitor(HMONITOR mon) {
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return static_cast<float>(dx) / 96.0f;
    }
    return 1.0f;
}

void DrawGlassBg(ID2D1RenderTarget* rt, const D2D1_RECT_F& fullRc,
                 const macui::GradientTheme& theme) {
    const bool isGlass = (theme.backdropMode != 0);
    rt->Clear(isGlass ? D2D1::ColorF(0, 0, 0, 0) : macui::kCanvasD2D());
    macui::FillThemeGradientBackdrop(rt, fullRc, fullRc, theme, isGlass ? 0.90f : 1.0f, true);
    ComPtr<ID2D1SolidColorBrush> borderBr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.12f), &borderBr))) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, fullRc.right - 0.5f, fullRc.bottom - 0.5f),
                          borderBr.Get(), 1.0f);
    }
}

void DrawTextLabel(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, const std::wstring& txt,
                   const D2D1_RECT_F& rc, ID2D1Brush* br) {
    if (!fmt || !br || txt.empty()) return;
    rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, rc, br);
}

void DrawGlyph(ID2D1RenderTarget* rt, IDWriteTextFormat* fmt, WCHAR g,
               const D2D1_RECT_F& rc, ID2D1Brush* br) {
    if (!fmt || !br) return;
    WCHAR s[2]{g, 0};
    rt->DrawText(s, 1, fmt, rc, br);
}

struct TrimmerAudioSession {
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    UINT32 bitsPerSample = 0;
    UINT32 blockAlign = 0;
    UINT32 bufFrames = 0;
    bool isFloat = false;
};

bool InitTrimmerAudioSession(const std::wstring& path, TrimmerAudioSession& out) {
    out = {};
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &out.reader)) || !out.reader) {
        return false;
    }
    const DWORD kAllStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
    const DWORD kAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    if (FAILED(out.reader->SetStreamSelection(kAllStreams, FALSE))) return false;
    if (FAILED(out.reader->SetStreamSelection(kAudioStream, TRUE))) return false;

    auto trySetAudioSubtype = [&](const GUID& subtype) -> bool {
        ComPtr<IMFMediaType> wantMt;
        if (FAILED(MFCreateMediaType(&wantMt)) || !wantMt) return false;
        wantMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        wantMt->SetGUID(MF_MT_SUBTYPE, subtype);
        return SUCCEEDED(out.reader->SetCurrentMediaType(kAudioStream, nullptr, wantMt.Get()));
    };
    if (!trySetAudioSubtype(MFAudioFormat_Float) && !trySetAudioSubtype(MFAudioFormat_PCM)) {
        return false;
    }

    ComPtr<IMFMediaType> actualMt;
    if (FAILED(out.reader->GetCurrentMediaType(kAudioStream, &actualMt)) || !actualMt) {
        return false;
    }
    GUID subtype{};
    if (FAILED(actualMt->GetGUID(MF_MT_SUBTYPE, &subtype))) return false;
    out.isFloat = (subtype == MFAudioFormat_Float || subtype == kKsDataFormatSubtypeIeeeFloat);
    if (!out.isFloat && subtype != MFAudioFormat_PCM) return false;

    actualMt->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &out.sampleRate);
    actualMt->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &out.channels);
    actualMt->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &out.bitsPerSample);
    actualMt->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &out.blockAlign);
    if (out.bitsPerSample == 0) out.bitsPerSample = out.isFloat ? 32 : 16;
    if (out.blockAlign == 0) out.blockAlign = out.channels * (out.bitsPerSample / 8);
    if (out.sampleRate == 0 || out.channels == 0 ||
        (out.bitsPerSample != 16 && out.bitsPerSample != 32) || out.blockAlign == 0) {
        return false;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = out.isFloat ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    wfx.nChannels = static_cast<WORD>(out.channels);
    wfx.nSamplesPerSec = out.sampleRate;
    wfx.wBitsPerSample = static_cast<WORD>(out.bitsPerSample);
    wfx.nBlockAlign = static_cast<WORD>(out.blockAlign);
    wfx.nAvgBytesPerSec = out.sampleRate * out.blockAlign;
    wfx.cbSize = 0;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &out.device)) || !out.device) {
        return false;
    }
    if (FAILED(out.device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(out.client.GetAddressOf()))) || !out.client) {
        return false;
    }
    const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(out.client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, &wfx, nullptr))) {
        return false;
    }
    if (FAILED(out.client->GetBufferSize(&out.bufFrames)) || out.bufFrames == 0) {
        return false;
    }
    if (FAILED(out.client->GetService(__uuidof(IAudioRenderClient),
                                      reinterpret_cast<void**>(out.render.GetAddressOf()))) || !out.render) {
        return false;
    }
    return true;
}

}  // namespace

bool ProbeMp4Meta(const std::wstring& path, VideoMeta& out) {
    out = {};
    MfSessionGuard mf;
    if (!mf.ok) return false;

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) || !reader) {
        return false;
    }
    QueryReaderDuration(reader.Get(), out.duration100ns);

    ComPtr<IMFMediaType> vmt;
    if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &vmt)) && vmt) {
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(vmt.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
            out.width = static_cast<int>(w);
            out.height = static_cast<int>(h);
        }
        UINT32 fn = 60, fd = 1;
        if (SUCCEEDED(MFGetAttributeRatio(vmt.Get(), MF_MT_FRAME_RATE, &fn, &fd)) && fd > 0 && fn > 0) {
            out.fpsNum = fn;
            out.fpsDen = fd;
        }
    }
    ComPtr<IMFMediaType> amt;
    if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &amt)) && amt) {
        out.hasAudio = true;
    }
    return (out.width > 0 && out.height > 0 && out.duration100ns > 0);
}

bool TrimMp4Native(const std::wstring& inPath,
                   const std::wstring& outPath,
                   int64_t start100ns,
                   int64_t end100ns,
                   std::function<void(float)> onProgress,
                   std::wstring& errOut) {
    if (end100ns <= start100ns) {
        errOut = L"Invalid trim range.";
        return false;
    }
    MfSessionGuard mf;
    if (!mf.ok) {
        errOut = L"Media Foundation startup failed.";
        return false;
    }

    auto tryTrimWithFormat = [&](bool useNv12) -> HRESULT {
        ComPtr<IMFAttributes> rAttrs;
        HRESULT hr = MFCreateAttributes(&rAttrs, 2);
        if (FAILED(hr)) return hr;
        rAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        ComPtr<IMFSourceReader> reader;
        if (FAILED(hr = MFCreateSourceReaderFromURL(inPath.c_str(), rAttrs.Get(), &reader)) || !reader) {
            return FAILED(hr) ? hr : E_FAIL;
        }

        // Discover actual 0-based stream indices (ReadSample with ANY_STREAM returns real indices, not sentinels)
        DWORD vInIdx = static_cast<DWORD>(-1);
        DWORD aInIdx = static_cast<DWORD>(-1);
        for (DWORD si = 0; si < 8; si++) {
            ComPtr<IMFMediaType> mt;
            if (FAILED(reader->GetNativeMediaType(si, 0, &mt)) || !mt) break;
            GUID major{};
            if (SUCCEEDED(mt->GetGUID(MF_MT_MAJOR_TYPE, &major))) {
                if (major == MFMediaType_Video && vInIdx == static_cast<DWORD>(-1)) vInIdx = si;
                else if (major == MFMediaType_Audio && aInIdx == static_cast<DWORD>(-1)) aInIdx = si;
            }
        }
        if (vInIdx == static_cast<DWORD>(-1)) return E_FAIL;

        // Video metadata
        ComPtr<IMFMediaType> nativeV;
        if (FAILED(hr = reader->GetNativeMediaType(vInIdx, 0, &nativeV))) {
            return hr;
        }
        UINT32 w = 0, h = 0;
        if (FAILED(hr = MFGetAttributeSize(nativeV.Get(), MF_MT_FRAME_SIZE, &w, &h)) || w < 16 || h < 16) {
            return FAILED(hr) ? hr : E_FAIL;
        }
        const UINT32 outW = w & ~1u;
        const UINT32 outH = h & ~1u;
        UINT32 fpsNum = 60, fpsDen = 1;
        if (FAILED(MFGetAttributeRatio(nativeV.Get(), MF_MT_FRAME_RATE, &fpsNum, &fpsDen)) ||
            fpsNum == 0 || fpsDen == 0) {
            fpsNum = 60;
            fpsDen = 1;
        }

        // Configure reader video output
        ComPtr<IMFMediaType> readV;
        if (FAILED(hr = MFCreateMediaType(&readV))) return hr;
        readV->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        readV->SetGUID(MF_MT_SUBTYPE, useNv12 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
        MFSetAttributeSize(readV.Get(), MF_MT_FRAME_SIZE, outW, outH);
        if (FAILED(hr = reader->SetCurrentMediaType(vInIdx, nullptr, readV.Get()))) {
            return hr;
        }

        ComPtr<IMFMediaType> actualReadV;
        reader->GetCurrentMediaType(vInIdx, &actualReadV);
        UINT32 readStride = 0;
        const bool hasReadStride = actualReadV && SUCCEEDED(actualReadV->GetUINT32(MF_MT_DEFAULT_STRIDE, &readStride));

        // Optional audio stream (decode to PCM16 -> AAC 192 kbps)
        bool hasAudio = false;
        ComPtr<IMFMediaType> negotiatedReadA;
        if (aInIdx != static_cast<DWORD>(-1)) {
            ComPtr<IMFMediaType> readA;
            if (SUCCEEDED(MFCreateMediaType(&readA))) {
                readA->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                readA->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                readA->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                readA->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
                readA->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
                HRESULT aHr = reader->SetCurrentMediaType(aInIdx, nullptr, readA.Get());
                if (FAILED(aHr)) {
                    // Minimal partial type lets MF AAC decoder pick its preferred PCM layout
                    ComPtr<IMFMediaType> partialA;
                    if (SUCCEEDED(MFCreateMediaType(&partialA))) {
                        partialA->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                        partialA->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                        aHr = reader->SetCurrentMediaType(aInIdx, nullptr, partialA.Get());
                    }
                }
                if (SUCCEEDED(aHr) && SUCCEEDED(reader->GetCurrentMediaType(aInIdx, &negotiatedReadA)) && negotiatedReadA) {
                    hasAudio = true;
                }
            }
        }

        // Create SinkWriter
        ComPtr<IMFAttributes> wAttrs;
        if (FAILED(hr = MFCreateAttributes(&wAttrs, 2))) return hr;
        wAttrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

        ComPtr<IMFSinkWriter> writer;
        if (FAILED(hr = MFCreateSinkWriterFromURL(outPath.c_str(), nullptr, wAttrs.Get(), &writer)) || !writer) {
            return FAILED(hr) ? hr : E_FAIL;
        }

        const double fps = static_cast<double>(fpsNum) / static_cast<double>(fpsDen);
        const uint64_t rawBps = static_cast<uint64_t>(static_cast<double>(outW) * outH * fps * 0.18);
        const UINT32 bitrate = static_cast<UINT32>(std::clamp<uint64_t>(rawBps, 4000000ULL, 55000000ULL));

        DWORD vOutIdx = 0;
        ComPtr<IMFMediaType> outV;
        if (FAILED(hr = MFCreateMediaType(&outV))) return hr;
        outV->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outV->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outV->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        outV->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outV->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(outV.Get(), MF_MT_FRAME_SIZE, outW, outH);
        MFSetAttributeRatio(outV.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(outV.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(hr = writer->AddStream(outV.Get(), &vOutIdx))) return hr;

        ComPtr<IMFMediaType> inV;
        if (FAILED(hr = MFCreateMediaType(&inV))) return hr;
        inV->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inV->SetGUID(MF_MT_SUBTYPE, useNv12 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
        if (!useNv12) {
            inV->SetUINT32(MF_MT_DEFAULT_STRIDE, hasReadStride ? readStride : (outW * 4));
        }
        inV->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inV.Get(), MF_MT_FRAME_SIZE, outW, outH);
        MFSetAttributeRatio(inV.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(inV.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(hr = writer->SetInputMediaType(vOutIdx, inV.Get(), nullptr))) return hr;

        // Best-effort 1-second GOP
        {
            ComPtr<ICodecAPI> codecApi;
            if (SUCCEEDED(writer->GetServiceForStream(vOutIdx, GUID_NULL, IID_PPV_ARGS(&codecApi))) && codecApi) {
                VARIANT v{};
                v.vt = VT_UI4;
                v.ulVal = static_cast<ULONG>(std::max(1, static_cast<int>(std::lround(fps))));
                codecApi->SetValue(&kCodecApiGopSizeTrim, &v);
            }
        }

        DWORD aOutIdx = 0;
        if (hasAudio && negotiatedReadA) {
            UINT32 aSr = 48000, aCh = 2;
            negotiatedReadA->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &aSr);
            negotiatedReadA->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &aCh);
            ComPtr<IMFMediaType> outA;
            if (SUCCEEDED(MFCreateMediaType(&outA))) {
                outA->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                outA->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
                outA->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                outA->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, aSr);
                outA->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, aCh);
                outA->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
                outA->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
                if (SUCCEEDED(writer->AddStream(outA.Get(), &aOutIdx))) {
                    if (FAILED(writer->SetInputMediaType(aOutIdx, negotiatedReadA.Get(), nullptr))) {
                        hasAudio = false;
                    }
                } else {
                    hasAudio = false;
                }
            } else {
                hasAudio = false;
            }
        }

        if (FAILED(hr = writer->BeginWriting())) return hr;

        // Seek slightly before start so decoder lands cleanly on a keyframe
        const int64_t seekTarget = std::max<int64_t>(0, start100ns - 20000000LL);
        SeekSourceReader(reader.Get(), seekTarget);

        bool vDone = false;
        bool aDone = !hasAudio;
        LONGLONG lastVTs = -1;
        LONGLONG lastATs = -1;
        const int64_t span = std::max<int64_t>(1, end100ns - start100ns);
        uint64_t writtenV = 0;

        while (!vDone || !aDone) {
            DWORD streamIdx = 0;
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            HRESULT rdHr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM),
                                              0, &streamIdx, &flags, &ts, &sample);
            if (FAILED(rdHr)) {
                return rdHr;
            }
            const bool isVideo = (streamIdx == vInIdx);
            const bool isAudio = (aInIdx != static_cast<DWORD>(-1) && streamIdx == aInIdx);

            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (isVideo) vDone = true;
                else if (isAudio) aDone = true;
                else {
                    vDone = true;
                    aDone = true;
                }
                continue;
            }
            if (!sample) continue;

            if (isVideo) {
                if (ts < start100ns) continue;
                if (ts > end100ns) {
                    vDone = true;
                    continue;
                }
                LONGLONG newTs = std::max<LONGLONG>(0, ts - start100ns);
                if (lastVTs >= 0 && newTs <= lastVTs) newTs = lastVTs + 1000LL;
                lastVTs = newTs;
                sample->SetSampleTime(newTs);
                if (FAILED(writer->WriteSample(vOutIdx, sample.Get()))) {
                    return E_FAIL;
                }
                writtenV++;
                if (onProgress) {
                    onProgress(std::clamp(static_cast<float>(newTs) / static_cast<float>(span), 0.0f, 0.99f));
                }
            } else if (isAudio && hasAudio) {
                if (ts < start100ns) continue;
                if (ts > end100ns) {
                    aDone = true;
                    continue;
                }
                LONGLONG newTs = std::max<LONGLONG>(0, ts - start100ns);
                if (lastATs >= 0 && newTs <= lastATs) newTs = lastATs + 1000LL;
                lastATs = newTs;
                sample->SetSampleTime(newTs);
                writer->WriteSample(aOutIdx, sample.Get());
            }
        }

        if (writtenV == 0) return E_FAIL;
        hr = writer->Finalize();
        if (SUCCEEDED(hr) && onProgress) onProgress(1.0f);
        return hr;
    };

    HRESULT hr = tryTrimWithFormat(true);
    if (FAILED(hr)) {
        DeleteFileW(outPath.c_str());
        hr = tryTrimWithFormat(false);
    }
    if (FAILED(hr)) {
        DeleteFileW(outPath.c_str());
        errOut = FormatHr(L"Trim export failed", hr);
        return false;
    }
    return true;
}

namespace {

class VideoTrimmerWindow {
public:
    VideoTrimmerWindow(HINSTANCE hInst, const std::wstring& path)
        : m_hInst(hInst), m_videoPath(path) {
        m_theme = macui::LoadGradientTheme();
        m_themeMsg = macui::GetGradientThemeChangedMessage();
        m_langMsg = maci18n::GetLangChangedMessage();
    }

    ~VideoTrimmerWindow() {
        StopAudioPlayback();
        m_thumbsCancel.store(true, std::memory_order_release);
        if (m_thumbsThread.joinable()) m_thumbsThread.join();
        if (m_exportThread.joinable()) m_exportThread.join();
        ReleasePreview();
    }

    int Run() {
        if (!ProbeMp4Meta(m_videoPath, m_meta)) {
            MessageBoxW(nullptr, maci18n::T(L"Unable to open video file.",
                                            L"Impossible d'ouvrir la vid\u00e9o.",
                                            L"\u65e0\u6cd5\u6253\u5f00\u89c6\u9891\u6587\u4ef6\u3002"),
                        L"MacSnip", MB_ICONERROR | MB_OK);
            return 1;
        }
        m_trimStart = 0;
        m_trimEnd = m_meta.duration100ns;
        m_playhead = 0;

        if (!InitFactories()) return 1;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = m_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kTrimmerClass;
        RegisterClassExW(&wc);

        POINT cur{};
        GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
        m_dpiScale = GetDpiScaleForMonitor(mon);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);

        const int ww = ScalePx(760.0f, m_dpiScale);
        const int wh = ScalePx(540.0f, m_dpiScale);
        const int wx = (mi.rcWork.left + mi.rcWork.right - ww) / 2;
        const int wy = (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;

        m_hwnd = CreateWindowExW(
            WS_EX_APPWINDOW,
            kTrimmerClass,
            maci18n::T(L"Trim Video - MacSnip", L"Couper la vid\u00e9o - MacSnip", L"\u526a\u8f91\u89c6\u9891 - MacSnip"),
            WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
            wx, wy, ww, wh,
            nullptr, nullptr, m_hInst, this);
        if (!m_hwnd) return 2;

        MARGINS m{-1, -1, -1, -1};
        macui::ApplyMacLiquidGlassBackdrop(m_hwnd, m, m_theme.backdropMode != 0, false, false);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        ShowWindow(m_hwnd, SW_SHOW);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(m_hwnd);

        OpenPreviewAndSeek(0);
        StartFilmstripLoader();

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    enum class DragMode { None, Start, End, Playhead };
    struct BtnHit { int id; D2D1_RECT_F rc; };

    bool InitFactories() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf()))) return false;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) return false;
        auto mk = [&](ComPtr<IDWriteTextFormat>& f, PCWSTR fam, DWRITE_FONT_WEIGHT wt,
                      float sz, DWRITE_TEXT_ALIGNMENT ha) {
            m_dwrite->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, sz, L"", &f);
            if (f) {
                f->SetTextAlignment(ha);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        };
        mk(m_fmtTitle, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtUi, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtUiBold, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtSmall, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtMono, macui::kFontMono, DWRITE_FONT_WEIGHT_MEDIUM, 11.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtIcon, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 14.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        return true;
    }

    void StopAudioPlayback() {
        m_audioStop.store(true, std::memory_order_release);
        if (m_audioThread.joinable()) m_audioThread.join();
        m_audioClockPts.store(-1, std::memory_order_release);
        m_audioClockFailed.store(false, std::memory_order_release);
    }

    void StartAudioPlayback(int64_t startPts100ns, int64_t endPts100ns) {
        StopAudioPlayback();
        if (!m_meta.hasAudio || endPts100ns <= startPts100ns) {
            m_audioClockFailed.store(true, std::memory_order_release);
            return;
        }
        m_audioStop.store(false, std::memory_order_release);
        m_audioClockPts.store(-1, std::memory_order_release);
        m_audioClockFailed.store(false, std::memory_order_release);
        const std::wstring path = m_videoPath;
        m_audioThread = std::thread([this, path, startPts100ns, endPts100ns]() {
            const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            {
                TrimmerAudioSession ses{};
                if (!InitTrimmerAudioSession(path, ses)) {
                    m_audioClockFailed.store(true, std::memory_order_release);
                } else {
                    const DWORD kAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
                    SeekSourceReader(ses.reader.Get(), startPts100ns);
                    uint64_t totalFramesQueued = 0;
                    bool clientStarted = false;
                    bool hasActualStart = false;
                    int64_t actualStartPts = startPts100ns;
                    const UINT32 prefillFrames =
                        std::min<UINT32>(ses.bufFrames / 2, std::max<UINT32>(1, ses.sampleRate / 40));

                    auto updateAudioClock = [&]() {
                        if (!clientStarted || !hasActualStart) return;
                        UINT32 pad = 0;
                        if (SUCCEEDED(ses.client->GetCurrentPadding(&pad))) {
                            const uint64_t played = (totalFramesQueued > pad) ? (totalFramesQueued - pad) : 0;
                            const int64_t played100ns =
                                static_cast<int64_t>(played) * 10000000LL / static_cast<int64_t>(ses.sampleRate);
                            m_audioClockPts.store(actualStartPts + played100ns, std::memory_order_release);
                        }
                    };

                    auto ensureStarted = [&]() -> bool {
                        if (clientStarted) return true;
                        if (FAILED(ses.client->Start())) {
                            m_audioClockFailed.store(true, std::memory_order_release);
                            return false;
                        }
                        clientStarted = true;
                        updateAudioClock();
                        return true;
                    };

                    while (!m_audioStop.load(std::memory_order_acquire)) {
                        DWORD flags = 0;
                        LONGLONG ts = 0;
                        ComPtr<IMFSample> sample;
                        const HRESULT hr = ses.reader->ReadSample(
                            kAudioStream, 0, nullptr, &flags, &ts, &sample);
                        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
                        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) continue;
                        if (!sample) continue;
                        if (ts >= endPts100ns) break;

                        LONGLONG sampleDur = 0;
                        sample->GetSampleDuration(&sampleDur);

                        ComPtr<IMFMediaBuffer> buf;
                        if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) continue;
                        BYTE* data = nullptr;
                        DWORD curLen = 0;
                        if (FAILED(buf->Lock(&data, nullptr, &curLen)) || !data) continue;

                        const UINT32 totalFrames = curLen / ses.blockAlign;
                        if (totalFrames > 0) {
                            if (sampleDur <= 0) {
                                sampleDur = static_cast<LONGLONG>(totalFrames) * 10000000LL /
                                            static_cast<LONGLONG>(ses.sampleRate);
                            }
                            if (ts + sampleDur > startPts100ns) {
                                UINT32 skipFrames = 0;
                                if (ts < startPts100ns) {
                                    const int64_t skip64 =
                                        (startPts100ns - ts) * static_cast<int64_t>(ses.sampleRate) / 10000000LL;
                                    skipFrames = static_cast<UINT32>(std::max<int64_t>(0, skip64));
                                }
                                if (skipFrames < totalFrames) {
                                    UINT32 framesLeft = totalFrames - skipFrames;
                                    if (ts + sampleDur > endPts100ns) {
                                        const int64_t keepMax =
                                            (endPts100ns - std::max<int64_t>(ts, startPts100ns)) *
                                            static_cast<int64_t>(ses.sampleRate) / 10000000LL;
                                        framesLeft = std::min<UINT32>(
                                            framesLeft, static_cast<UINT32>(std::max<int64_t>(0, keepMax)));
                                    }
                                    if (framesLeft > 0 && !hasActualStart) {
                                        actualStartPts = std::max<int64_t>(ts, startPts100ns);
                                        hasActualStart = true;
                                    }
                                    const BYTE* srcPtr =
                                        data + static_cast<size_t>(skipFrames) * ses.blockAlign;
                                    while (framesLeft > 0 && !m_audioStop.load(std::memory_order_acquire)) {
                                        UINT32 padding = 0;
                                        if (FAILED(ses.client->GetCurrentPadding(&padding))) break;
                                        const UINT32 avail =
                                            (ses.bufFrames > padding) ? (ses.bufFrames - padding) : 0;
                                        if (avail == 0) {
                                            if (!ensureStarted()) break;
                                            updateAudioClock();
                                            Sleep(3);
                                            continue;
                                        }
                                        const UINT32 chunk = std::min(framesLeft, avail);
                                        BYTE* dst = nullptr;
                                        if (FAILED(ses.render->GetBuffer(chunk, &dst)) || !dst) break;
                                        if (m_muted.load(std::memory_order_acquire)) {
                                            ses.render->ReleaseBuffer(chunk, AUDCLNT_BUFFERFLAGS_SILENT);
                                        } else {
                                            std::memcpy(dst, srcPtr, static_cast<size_t>(chunk) * ses.blockAlign);
                                            ses.render->ReleaseBuffer(chunk, 0);
                                        }
                                        totalFramesQueued += chunk;
                                        srcPtr += static_cast<size_t>(chunk) * ses.blockAlign;
                                        framesLeft -= chunk;
                                        if (!clientStarted && totalFramesQueued >= prefillFrames) {
                                            if (!ensureStarted()) break;
                                        }
                                        updateAudioClock();
                                    }
                                }
                            }
                        }
                        buf->Unlock();
                    }
                    if (!m_audioStop.load(std::memory_order_acquire)) {
                        if (totalFramesQueued > 0 && ensureStarted()) {
                            for (int wait = 0; wait < 50 && !m_audioStop.load(std::memory_order_acquire); wait++) {
                                UINT32 padding = 0;
                                if (FAILED(ses.client->GetCurrentPadding(&padding))) break;
                                updateAudioClock();
                                if (padding == 0) break;
                                Sleep(4);
                            }
                        }
                        if (!m_audioStop.load(std::memory_order_acquire) &&
                            !m_audioClockFailed.load(std::memory_order_acquire)) {
                            m_audioClockPts.store(endPts100ns, std::memory_order_release);
                        }
                    }
                    if (clientStarted) {
                        ses.client->Stop();
                        ses.client->Reset();
                    }
                }
            }
            if (SUCCEEDED(coHr)) CoUninitialize();
        });
    }

    void ReleasePreview() {
        StopAudioPlayback();
        m_previewBmp.Reset();
        m_reader.Reset();
    }

    void OpenPreviewAndSeek(int64_t pos100ns) {
        ReleasePreview();
        if (CreateRgb32PreviewReader(m_videoPath, m_reader, m_prevVti)) {
            SeekAndReadFrame(pos100ns);
        }
    }

    void SeekAndReadFrame(int64_t pos100ns, bool exactForPlay = false) {
        // Always move playhead immediately so timeline dragging stays responsive
        m_playhead = std::clamp<int64_t>(pos100ns, 0, m_meta.duration100ns);
        if (!m_reader) {
            if (!CreateRgb32PreviewReader(m_videoPath, m_reader, m_prevVti)) return;
        }
        FrameBgra f{};
        LONGLONG actualTs = 0;
        if (SeekAndDecodeExactVideoFrame(m_reader.Get(), m_prevVti, m_playhead,
                                         exactForPlay ? 240 : 90, 1440, f, actualTs)) {
            m_latestFrame = std::move(f);
            m_previewDirty = true;
            m_lastDecodedVideoTs = actualTs;
        }
    }

    bool ReadNextFrame(bool isLoopAdvance) {
        if (!m_reader) return false;
        FrameBgra f{};
        LONGLONG ts = 0;
        bool eos = false;
        if (!ReadVideoFrameBgra(m_reader.Get(), m_prevVti, 0, f, &ts, &eos)) {
            if (eos && isLoopAdvance) {
                SeekAndReadFrame(m_trimStart);
                QueryPerformanceCounter(&m_playStartQpc);
                m_playStartPts = m_trimStart;
            }
            return false;
        }
        m_latestFrame = std::move(f);
        m_previewDirty = true;
        if (isLoopAdvance) {
            m_playhead = std::clamp<int64_t>(ts, m_trimStart, m_trimEnd);
            if (ts >= m_trimEnd) {
                SeekAndReadFrame(m_trimStart);
                QueryPerformanceCounter(&m_playStartQpc);
                m_playStartPts = m_trimStart;
            }
        }
        return true;
    }

    void StartFilmstripLoader() {
        m_thumbsCancel.store(true, std::memory_order_release);
        if (m_thumbsThread.joinable()) m_thumbsThread.join();
        m_thumbsCancel.store(false, std::memory_order_release);
        m_thumbBmps.clear();

        const std::wstring p = m_videoPath;
        const int64_t dur = m_meta.duration100ns;
        HWND hwnd = m_hwnd;
        m_thumbsThread = std::thread([this, p, dur, hwnd]() {
            auto frames = ExtractFilmstrip(p, dur, kFilmstripCount);
            if (m_thumbsCancel.load(std::memory_order_acquire)) return;
            {
                std::lock_guard<std::mutex> lock(m_thumbsMu);
                m_pendingThumbs = std::move(frames);
            }
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_THUMBS_READY, 0, 0);
        });
    }

    void TogglePlay() {
        if (m_exporting) return;
        m_playing = !m_playing;
        if (m_playing) {
            if (m_playhead < m_trimStart || m_playhead >= m_trimEnd - 1000000LL) {
                m_playhead = m_trimStart;
            }
            SeekAndReadFrame(m_playhead, true);
            QueryPerformanceFrequency(&m_qpcFreq);
            QueryPerformanceCounter(&m_playStartQpc);
            m_playStartPts = m_playhead;
            StartAudioPlayback(m_playhead, m_trimEnd);
            SetTimer(m_hwnd, kPlayTimerId, 10, nullptr);
        } else {
            KillTimer(m_hwnd, kPlayTimerId);
            StopAudioPlayback();
        }
        Render();
    }

    void RestartPlaybackLoop() {
        SeekAndReadFrame(m_trimStart, true);
        QueryPerformanceCounter(&m_playStartQpc);
        m_playStartPts = m_trimStart;
        StartAudioPlayback(m_trimStart, m_trimEnd);
    }

    void AdvancePlaybackTick() {
        if (!m_playing || !m_reader) return;
        int64_t targetPts = 0;
        if (m_meta.hasAudio && !m_audioClockFailed.load(std::memory_order_acquire)) {
            const int64_t audioPts = m_audioClockPts.load(std::memory_order_acquire);
            if (audioPts < 0) {
                QueryPerformanceCounter(&m_playStartQpc);
                return;  // Wait until WASAPI actually begins rendering audio
            }
            targetPts = audioPts;
        } else {
            if (m_qpcFreq.QuadPart <= 0) return;
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            const int64_t elapsed100ns = static_cast<int64_t>(
                static_cast<double>(now.QuadPart - m_playStartQpc.QuadPart) * 10000000.0 /
                static_cast<double>(m_qpcFreq.QuadPart));
            targetPts = m_playStartPts + elapsed100ns;
        }
        if (targetPts >= m_trimEnd) {
            RestartPlaybackLoop();
            Render();
            return;
        }
        m_playhead = std::clamp<int64_t>(targetPts, m_trimStart, m_trimEnd);
        if (m_lastDecodedVideoTs >= targetPts) {
            Render();
            return;
        }
        // Skip intermediate frames at sample level (no SampleToBgra cost) to stay locked to audio clock
        ComPtr<IMFSample> bestSample;
        LONGLONG bestTs = 0;
        bool hitLoop = false;
        for (int i = 0; i < 64; i++) {
            ComPtr<IMFSample> sample;
            LONGLONG ts = 0;
            bool eos = false;
            if (!ReadNextVideoSample(m_reader.Get(), m_prevVti, sample, ts, eos)) {
                if (eos) hitLoop = true;
                break;
            }
            bestSample = std::move(sample);
            bestTs = ts;
            if (ts >= m_trimEnd) {
                hitLoop = true;
                break;
            }
            if (ts >= targetPts) break;
        }
        if (hitLoop && !bestSample) {
            RestartPlaybackLoop();
            Render();
            return;
        }
        if (bestSample) {
            FrameBgra f{};
            if (SampleToBgra(bestSample.Get(), m_prevVti, 1440, f)) {
                m_latestFrame = std::move(f);
                m_previewDirty = true;
                m_lastDecodedVideoTs = bestTs;
            }
        }
        Render();
    }

    void BeginExport(const std::wstring& destPath, bool replaceOriginal) {
        if (m_exporting) return;
        if (m_playing) TogglePlay();
        StopAudioPlayback();
        m_exporting = true;
        m_exportProgress = 0.0f;
        m_statusFlash.clear();
        m_replacePending = replaceOriginal;
        m_exportTargetPath = destPath;
        const std::wstring inPath = m_videoPath;
        const std::wstring tmpPath = replaceOriginal ? (inPath + L".trimtmp.mp4") : destPath;
        const int64_t s = m_trimStart;
        const int64_t e = m_trimEnd;
        HWND hwnd = m_hwnd;

        if (m_exportThread.joinable()) m_exportThread.join();
        m_exportThread = std::thread([this, inPath, tmpPath, s, e, hwnd]() {
            std::wstring err;
            const bool ok = TrimMp4Native(inPath, tmpPath, s, e, [hwnd](float p) {
                if (IsWindow(hwnd)) {
                    PostMessageW(hwnd, WM_APP_TRIM_PROGRESS,
                                 static_cast<WPARAM>(std::lround(p * 1000.0f)), 0);
                }
            }, err);
            m_exportOk = ok;
            m_exportError = err;
            m_exportTmpPath = tmpPath;
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_TRIM_DONE, 0, 0);
        });
        Render();
    }

    void OnExportFinished() {
        if (m_exportThread.joinable()) m_exportThread.join();
        m_exporting = false;
        if (!m_exportOk) {
            MessageBoxW(m_hwnd, m_exportError.c_str(), L"MacSnip", MB_ICONERROR | MB_OK);
            Render();
            return;
        }
        if (m_replacePending) {
            // Release preview reader BEFORE replacing the source file on disk
            ReleasePreview();
            if (!MoveFileExW(m_exportTmpPath.c_str(), m_videoPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(m_exportTmpPath.c_str());
                MessageBoxW(m_hwnd, maci18n::T(L"Could not replace the original file.",
                                               L"Impossible de remplacer le fichier original.",
                                               L"\u65e0\u6cd5\u66ff\u6362\u539f\u59cb\u6587\u4ef6\u3002"),
                            L"MacSnip", MB_ICONERROR | MB_OK);
                OpenPreviewAndSeek(m_playhead);
                Render();
                return;
            }
            ProbeMp4Meta(m_videoPath, m_meta);
            m_trimStart = 0;
            m_trimEnd = m_meta.duration100ns;
            m_playhead = 0;
            OpenPreviewAndSeek(0);
            StartFilmstripLoader();
        }
        m_statusFlash = maci18n::T(L"Saved!", L"Enregistr\u00e9 !", L"\u5df2\u4fdd\u5b58");
        Render();
    }

    void DoSaveAs() {
        if (m_exporting) return;
        WCHAR buf[MAX_PATH]{};
        const size_t slash = m_videoPath.find_last_of(L"\\/");
        std::wstring base = (slash == std::wstring::npos) ? m_videoPath : m_videoPath.substr(slash + 1);
        const size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos) base = base.substr(0, dot);
        base += L"_trimmed.mp4";
        wcsncpy_s(buf, base.c_str(), _TRUNCATE);

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = L"MP4 Video (*.mp4)\0*.mp4\0All Files\0*.*\0";
        ofn.lpstrDefExt = L"mp4";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = ARRAYSIZE(buf);
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (GetSaveFileNameW(&ofn)) {
            BeginExport(buf, false);
        }
    }

    bool EnsureRt() {
        if (!m_hwnd || !m_d2d) return false;
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        const UINT w = static_cast<UINT>(std::max(1L, cr.right - cr.left));
        const UINT h = static_cast<UINT>(std::max(1L, cr.bottom - cr.top));
        if (m_rt) {
            D2D1_SIZE_U sz = m_rt->GetPixelSize();
            if (sz.width != w || sz.height != h) m_rt->Resize(D2D1::SizeU(w, h));
            m_rt->SetDpi(96.0f * m_dpiScale, 96.0f * m_dpiScale);
            return true;
        }
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f * m_dpiScale, 96.0f * m_dpiScale);
        D2D1_HWND_RENDER_TARGET_PROPERTIES hp =
            D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        return SUCCEEDED(m_d2d->CreateHwndRenderTarget(props, hp, &m_rt)) && m_rt;
    }

    D2D1_RECT_F TimelineRect(float w, float h) const {
        return D2D1::RectF(24.0f, h - 128.0f, w - 24.0f, h - 78.0f);
    }

    float TimeToX(const D2D1_RECT_F& tr, int64_t t100ns) const {
        const double frac = (m_meta.duration100ns > 0)
                                ? std::clamp(static_cast<double>(t100ns) / static_cast<double>(m_meta.duration100ns), 0.0, 1.0)
                                : 0.0;
        return tr.left + static_cast<float>(frac * (tr.right - tr.left));
    }

    int64_t XToTime(const D2D1_RECT_F& tr, float x) const {
        const float w = std::max(1.0f, tr.right - tr.left);
        const double frac = std::clamp(static_cast<double>(x - tr.left) / static_cast<double>(w), 0.0, 1.0);
        return static_cast<int64_t>(std::llround(frac * static_cast<double>(m_meta.duration100ns)));
    }

    void Render() {
        if (!m_hwnd || IsIconic(m_hwnd)) return;
        if (!EnsureRt()) return;

        // Upload pending preview frame bitmap (reuse GPU bitmap in place when size matches)
        if (m_previewDirty && !m_latestFrame.pixels.empty()) {
            const UINT fw = static_cast<UINT>(m_latestFrame.width);
            const UINT fh = static_cast<UINT>(m_latestFrame.height);
            if (m_previewBmp) {
                const D2D1_SIZE_U sz = m_previewBmp->GetPixelSize();
                if (sz.width == fw && sz.height == fh) {
                    m_previewBmp->CopyFromMemory(nullptr, m_latestFrame.pixels.data(), fw * 4u);
                } else {
                    m_previewBmp.Reset();
                }
            }
            if (!m_previewBmp) {
                D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
                m_rt->CreateBitmap(D2D1::SizeU(fw, fh),
                                   m_latestFrame.pixels.data(),
                                   fw * 4u, bp, &m_previewBmp);
            }
            m_previewDirty = false;
        }
        // Upload pending filmstrip thumbnails
        {
            std::lock_guard<std::mutex> lock(m_thumbsMu);
            if (!m_pendingThumbs.empty()) {
                m_thumbBmps.clear();
                D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
                for (const auto& f : m_pendingThumbs) {
                    ComPtr<ID2D1Bitmap> b;
                    if (SUCCEEDED(m_rt->CreateBitmap(D2D1::SizeU(static_cast<UINT>(f.width), static_cast<UINT>(f.height)),
                                                     f.pixels.data(), static_cast<UINT>(f.width) * 4u, bp, &b)) && b) {
                        m_thumbBmps.push_back(b);
                    }
                }
                m_pendingThumbs.clear();
            }
        }

        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        const float w = ToDip(cr.right - cr.left, m_dpiScale);
        const float h = ToDip(cr.bottom - cr.top, m_dpiScale);

        auto* rt = m_rt.Get();
        rt->BeginDraw();
        DrawGlassBg(rt, D2D1::RectF(0, 0, w, h), m_theme);

        ComPtr<ID2D1SolidColorBrush> textBr, mutedBr, surfaceBr, hoverBr, accentBr, dimBr, whiteBr, greenBr;
        rt->CreateSolidColorBrush(macui::kTextPrimaryD2D(), &textBr);
        rt->CreateSolidColorBrush(macui::kTextSecondaryD2D(), &mutedBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.08f), &surfaceBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.16f), &hoverBr);
        rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, 1.0f), &accentBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.58f), &dimBr);
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.95f), &whiteBr);
        rt->CreateSolidColorBrush(macui::kMemGreenD2D(), &greenBr);

        m_btns.clear();

        // Header bar (44 DIP)
        const bool isMacBtns = (m_theme.windowBtnStyle == 0);
        const float titleX = isMacBtns ? 88.0f : 20.0f;
        const std::wstring headerTitle = m_statusFlash.empty()
            ? maci18n::T(L"Trim Video", L"Couper la vid\u00e9o", L"\u526a\u8f91\u89c6\u9891")
            : m_statusFlash;
        float titleW = 90.0f;
        if (m_dwrite && m_fmtTitle) {
            ComPtr<IDWriteTextLayout> tl;
            if (SUCCEEDED(m_dwrite->CreateTextLayout(headerTitle.c_str(),
                                                     static_cast<UINT32>(headerTitle.size()),
                                                     m_fmtTitle.Get(), 300.0f, 44.0f, &tl)) && tl) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(tl->GetMetrics(&tm))) {
                    titleW = std::clamp(tm.widthIncludingTrailingWhitespace, 40.0f, 220.0f);
                }
            }
        }
        DrawTextLabel(rt, m_fmtTitle.Get(), headerTitle,
                      D2D1::RectF(titleX, 0, titleX + titleW + 6.0f, 44.0f),
                      m_statusFlash.empty() ? textBr.Get() : greenBr.Get());

        const size_t sl = m_videoPath.find_last_of(L"\\/");
        const std::wstring fname = (sl == std::wstring::npos) ? m_videoPath : m_videoPath.substr(sl + 1);
        const int fpsRound = static_cast<int>(std::lround(static_cast<double>(m_meta.fpsNum) / std::max(1u, m_meta.fpsDen)));
        WCHAR infoBuf[192]{};
        std::swprintf(infoBuf, ARRAYSIZE(infoBuf), L"%ls  \u00B7  %dx%d  \u00B7  %d FPS",
                      fname.c_str(), m_meta.width, m_meta.height, fpsRound);
        const float infoRight = isMacBtns ? (w - 20.0f) : (w - 54.0f);
        DrawTextLabel(rt, m_fmtSmall.Get(), infoBuf,
                      D2D1::RectF(titleX + titleW + 16.0f, 0, infoRight, 44.0f), mutedBr.Get());

        if (isMacBtns) {
            macui::DrawWindowButtons(m_d2d.Get(), rt, 22.0f, m_active,
                                     m_tlHoverGroup ? 1.0f : 0.0f, m_hoverWinBtn,
                                     0, m_theme.windowBtnOrder,
                                     IsZoomed(m_hwnd) != FALSE, 18.0f);
        } else {
            D2D1_RECT_F closeRc{w - 42.0f, 8.0f, w - 14.0f, 36.0f};
            m_btns.push_back({kBtnClose, closeRc});
            if (m_hoverBtn == kBtnClose) {
                ComPtr<ID2D1SolidColorBrush> closeHoverBr;
                rt->CreateSolidColorBrush(D2D1::ColorF(0.91f, 0.14f, 0.18f, 0.85f), &closeHoverBr);
                if (closeHoverBr) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(closeRc, 8.0f, 8.0f), closeHoverBr.Get());
                }
            }
            DrawGlyph(rt, m_fmtIcon.Get(), 0xE711, closeRc,
                      (m_hoverBtn == kBtnClose) ? whiteBr.Get() : mutedBr.Get());
        }

        // Preview viewport
        D2D1_RECT_F vpRc{20.0f, 48.0f, w - 20.0f, h - 166.0f};
        ComPtr<ID2D1SolidColorBrush> blackBr;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.03f, 0.03f, 0.04f, 0.85f), &blackBr);
        rt->FillRoundedRectangle(D2D1::RoundedRect(vpRc, 12.0f, 12.0f), blackBr.Get());
        if (m_previewBmp) {
            const float vw = m_previewBmp->GetSize().width;
            const float vh = m_previewBmp->GetSize().height;
            const float aw = vpRc.right - vpRc.left - 8.0f;
            const float ah = vpRc.bottom - vpRc.top - 8.0f;
            const float sc = std::min(aw / std::max(1.0f, vw), ah / std::max(1.0f, vh));
            const float dw = vw * sc;
            const float dh = vh * sc;
            const float dx = vpRc.left + 4.0f + (aw - dw) * 0.5f;
            const float dy = vpRc.top + 4.0f + (ah - dh) * 0.5f;
            rt->DrawBitmap(m_previewBmp.Get(), D2D1::RectF(dx, dy, dx + dw, dy + dh));
        }

        // Timestamp row
        const float timeY = h - 156.0f;
        const std::wstring startStr = maci18n::T(L"Start ", L"D\u00e9but ", L"\u8d77\u70b9 ") + FormatTimeSecTenth(m_trimStart);
        const std::wstring durStr = maci18n::T(L"Duration ", L"Dur\u00e9e ", L"\u65f6\u957f ") + FormatTimeSecTenth(m_trimEnd - m_trimStart);
        const std::wstring endStr = maci18n::T(L"End ", L"Fin ", L"\u7ec8\u70b9 ") + FormatTimeSecTenth(m_trimEnd);
        DrawTextLabel(rt, m_fmtMono.Get(), startStr, D2D1::RectF(24.0f, timeY, 170.0f, timeY + 22.0f), mutedBr.Get());
        DrawTextLabel(rt, m_fmtMono.Get(), durStr, D2D1::RectF(w * 0.5f - 85.0f, timeY, w * 0.5f + 85.0f, timeY + 22.0f), textBr.Get());
        DrawTextLabel(rt, m_fmtMono.Get(), endStr, D2D1::RectF(w - 170.0f, timeY, w - 24.0f, timeY + 22.0f), mutedBr.Get());

        // Filmstrip timeline
        D2D1_RECT_F tr = TimelineRect(w, h);
        rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 8.0f, 8.0f), surfaceBr.Get());
        if (!m_thumbBmps.empty()) {
            const float cellW = (tr.right - tr.left) / static_cast<float>(m_thumbBmps.size());
            for (size_t i = 0; i < m_thumbBmps.size(); i++) {
                D2D1_RECT_F cell{tr.left + i * cellW, tr.top + 2.0f, tr.left + (i + 1) * cellW, tr.bottom - 2.0f};
                rt->DrawBitmap(m_thumbBmps[i].Get(), cell);
            }
        }

        const float sx = TimeToX(tr, m_trimStart);
        const float ex = TimeToX(tr, m_trimEnd);
        const float px = TimeToX(tr, m_playhead);

        // Dim excluded start & end areas
        if (sx > tr.left) rt->FillRectangle(D2D1::RectF(tr.left, tr.top, sx, tr.bottom), dimBr.Get());
        if (ex < tr.right) rt->FillRectangle(D2D1::RectF(ex, tr.top, tr.right, tr.bottom), dimBr.Get());

        // Active accent frame + left/right grab handles with crisp vertical grip bars
        rt->DrawRectangle(D2D1::RectF(sx, tr.top, ex, tr.bottom), accentBr.Get(), 2.5f);
        const float hw = 12.0f;
        D2D1_RECT_F leftHandle{sx - hw * 0.5f, tr.top - 2.0f, sx + hw * 0.5f, tr.bottom + 2.0f};
        D2D1_RECT_F rightHandle{ex - hw * 0.5f, tr.top - 2.0f, ex + hw * 0.5f, tr.bottom + 2.0f};
        rt->FillRoundedRectangle(D2D1::RoundedRect(leftHandle, 4.0f, 4.0f), accentBr.Get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(rightHandle, 4.0f, 4.0f), accentBr.Get());
        const float gripTop = tr.top + 11.0f;
        const float gripBot = tr.bottom - 11.0f;
        rt->DrawLine(D2D1::Point2F(sx - 1.8f, gripTop), D2D1::Point2F(sx - 1.8f, gripBot), whiteBr.Get(), 1.3f);
        rt->DrawLine(D2D1::Point2F(sx + 1.8f, gripTop), D2D1::Point2F(sx + 1.8f, gripBot), whiteBr.Get(), 1.3f);
        rt->DrawLine(D2D1::Point2F(ex - 1.8f, gripTop), D2D1::Point2F(ex - 1.8f, gripBot), whiteBr.Get(), 1.3f);
        rt->DrawLine(D2D1::Point2F(ex + 1.8f, gripTop), D2D1::Point2F(ex + 1.8f, gripBot), whiteBr.Get(), 1.3f);

        // Draggable white playhead
        rt->DrawLine(D2D1::Point2F(px, tr.top - 6.0f), D2D1::Point2F(px, tr.bottom + 6.0f), whiteBr.Get(), 2.0f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, tr.top - 6.0f), 4.5f, 4.5f), whiteBr.Get());

        // Export progress bar
        if (m_exporting) {
            D2D1_RECT_F pbBg{24.0f, h - 62.0f, w - 24.0f, h - 56.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbBg, 3.0f, 3.0f), surfaceBr.Get());
            D2D1_RECT_F pbFg{pbBg.left, pbBg.top, pbBg.left + (pbBg.right - pbBg.left) * m_exportProgress, pbBg.bottom};
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbFg, 3.0f, 3.0f), accentBr.Get());
        }

        // Bottom controls row
        const float btnY = h - 48.0f;
        const float btnH = 34.0f;
        auto drawBtn = [&](int id, const D2D1_RECT_F& rc, PCWSTR label, bool primary, bool disabled = false) {
            if (!disabled) m_btns.push_back({id, rc});
            const bool hot = (!disabled && m_hoverBtn == id);
            ComPtr<ID2D1SolidColorBrush> fillBr;
            if (primary) {
                D2D1_COLOR_F c = macui::GetThemeAccentD2D(m_theme, disabled ? 0.45f : (hot ? 0.88f : 1.0f));
                rt->CreateSolidColorBrush(c, &fillBr);
            } else {
                rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, disabled ? 0.04f : (hot ? 0.16f : 0.09f)), &fillBr);
            }
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 9.0f, 9.0f), fillBr.Get());
            DrawTextLabel(rt, primary ? m_fmtUiBold.Get() : m_fmtUi.Get(), label, rc,
                          disabled ? mutedBr.Get() : textBr.Get());
        };

        drawBtn(kBtnPlayPause, D2D1::RectF(24.0f, btnY, 122.0f, btnY + btnH),
                m_playing ? maci18n::T(L"Pause", L"Pause", L"\u6682\u505c")
                          : maci18n::T(L"Play", L"Lire", L"\u64ad\u653e"),
                false, m_exporting);
        drawBtn(kBtnReset, D2D1::RectF(132.0f, btnY, 224.0f, btnY + btnH),
                maci18n::T(L"Reset", L"R\u00e9init.", L"\u91cd\u7f6e"),
                false, m_exporting);

        if (m_meta.hasAudio) {
            D2D1_RECT_F muteRc{234.0f, btnY, 272.0f, btnY + btnH};
            if (!m_exporting) m_btns.push_back({kBtnMute, muteRc});
            const bool hot = (!m_exporting && m_hoverBtn == kBtnMute);
            const bool muted = m_muted.load(std::memory_order_acquire);
            ComPtr<ID2D1SolidColorBrush> fillBr;
            rt->CreateSolidColorBrush(
                D2D1::ColorF(1, 1, 1, m_exporting ? 0.04f : (hot ? 0.16f : 0.09f)), &fillBr);
            rt->FillRoundedRectangle(D2D1::RoundedRect(muteRc, 9.0f, 9.0f), fillBr.Get());
            DrawGlyph(rt, m_fmtIcon.Get(), muted ? 0xE74F : 0xE767, muteRc,
                      (muted || m_exporting) ? mutedBr.Get() : textBr.Get());
        }

        drawBtn(kBtnReplace, D2D1::RectF(w - 134.0f, btnY, w - 24.0f, btnY + btnH),
                maci18n::T(L"Replace", L"Remplacer", L"\u66ff\u6362\u539f\u6587\u4ef6"),
                true, m_exporting);
        drawBtn(kBtnSaveAs, D2D1::RectF(w - 284.0f, btnY, w - 144.0f, btnY + btnH),
                maci18n::T(L"Save As\u2026", L"Enreg. sous\u2026", L"\u53e6\u5b58\u4e3a\u2026"),
                false, m_exporting);

        HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            m_previewBmp.Reset();
            m_thumbBmps.clear();
            m_rt.Reset();
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        VideoTrimmerWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<VideoTrimmerWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<VideoTrimmerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (macui::HandleOpenAnimUncloakMessage(hwnd, msg, wp)) {
            self->Render();
            return 0;
        }

        if (msg == self->m_themeMsg || msg == self->m_langMsg) {
            self->m_theme = macui::LoadGradientTheme();
            MARGINS m{-1, -1, -1, -1};
            macui::ApplyMacLiquidGlassBackdrop(hwnd, m, self->m_theme.backdropMode != 0, true, false);
            self->Render();
            return 0;
        }

        switch (msg) {
            case WM_NCCALCSIZE: {
                LRESULT out = 0;
                if (macui::HandleBorderlessNcCalcSize(hwnd, wp, lp, &out)) return out;
                break;
            }
            case WM_NCACTIVATE: {
                if (IsIconic(hwnd)) break;
                self->m_active = (wp != FALSE);
                LRESULT res = DefWindowProcW(hwnd, msg, wp, static_cast<LPARAM>(-1));
                self->Render();
                return res;
            }
            case WM_NCPAINT:
                return 0;
            case WM_ACTIVATE:
                self->m_active = (LOWORD(wp) != WA_INACTIVE);
                self->Render();
                return 0;
            case WM_NCLBUTTONDBLCLK:
                if (wp == HTCAPTION) {
                    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                    return 0;
                }
                break;
            case WM_SETTINGCHANGE:
            case WM_POWERBROADCAST: {
                const bool isSettingRefresh = (msg == WM_SETTINGCHANGE) &&
                    (lp == 0 ||
                     _wcsicmp(reinterpret_cast<PCWSTR>(lp), L"ImmersiveColorSet") == 0 ||
                     wp == SPI_SETHIGHCONTRAST);
                const bool isPowerRefresh = (msg == WM_POWERBROADCAST) && (wp == PBT_APMPOWERSTATUSCHANGE);
                if ((isSettingRefresh || isPowerRefresh) && self->m_theme.backdropMode != 0) {
                    MARGINS m{-1, -1, -1, -1};
                    macui::ApplyMacLiquidGlassBackdrop(hwnd, m, true, true, false);
                    self->Render();
                }
                break;
            }
            case WM_DPICHANGED: {
                self->m_dpiScale = static_cast<float>(HIWORD(wp)) / 96.0f;
                const auto* prc = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                self->Render();
                return 0;
            }
            case WM_GETMINMAXINFO: {
                auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
                mmi->ptMinTrackSize.x = ScalePx(580.0f, self->m_dpiScale);
                mmi->ptMinTrackSize.y = ScalePx(440.0f, self->m_dpiScale);
                return 0;
            }
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                self->Render();
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_SIZE:
                if (wp != SIZE_MINIMIZED) self->Render();
                return 0;
            case WM_TIMER:
                if (wp == kPlayTimerId && self->m_playing) {
                    self->AdvancePlaybackTick();
                }
                return 0;
            case WM_SETCURSOR: {
                if (LOWORD(lp) != HTCLIENT) return DefWindowProcW(hwnd, msg, wp, lp);
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                const float dx = ToDip(pt.x, self->m_dpiScale);
                const float dy = ToDip(pt.y, self->m_dpiScale);
                if (self->m_drag == DragMode::Start || self->m_drag == DragMode::End) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
                if (self->m_drag == DragMode::Playhead) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                if (self->m_hoverBtn != 0 || (self->m_theme.windowBtnStyle == 0 && self->m_hoverWinBtn >= 0)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                RECT cr{};
                GetClientRect(hwnd, &cr);
                const float w = ToDip(cr.right - cr.left, self->m_dpiScale);
                const float h = ToDip(cr.bottom - cr.top, self->m_dpiScale);
                D2D1_RECT_F tr = self->TimelineRect(w, h);
                if (dy >= tr.top - 12.0f && dy <= tr.bottom + 12.0f && dx >= tr.left - 14.0f && dx <= tr.right + 14.0f) {
                    const float sx = self->TimeToX(tr, self->m_trimStart);
                    const float ex = self->TimeToX(tr, self->m_trimEnd);
                    if (std::fabs(dx - sx) <= 14.0f || std::fabs(dx - ex) <= 14.0f) {
                        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                    } else {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    }
                    return TRUE;
                }
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            case WM_APP_THUMBS_READY:
                self->Render();
                return 0;
            case WM_APP_TRIM_PROGRESS:
                self->m_exportProgress = static_cast<float>(wp) / 1000.0f;
                self->Render();
                return 0;
            case WM_APP_TRIM_DONE:
                self->OnExportFinished();
                return 0;
            case WM_KEYDOWN:
                if (wp == VK_ESCAPE) {
                    DestroyWindow(hwnd);
                    return 0;
                }
                if (wp == VK_SPACE) {
                    self->TogglePlay();
                    return 0;
                }
                if (wp == 'M' && self->m_meta.hasAudio && !self->m_exporting) {
                    self->m_muted.store(!self->m_muted.load(std::memory_order_acquire),
                                        std::memory_order_release);
                    self->Render();
                    return 0;
                }
                return 0;
            case WM_NCHITTEST: {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                if (!IsZoomed(hwnd)) {
                    RECT wr{};
                    GetWindowRect(hwnd, &wr);
                    const int b = ScalePx(7.0f, self->m_dpiScale);
                    const bool l = pt.x < wr.left + b;
                    const bool r = pt.x >= wr.right - b;
                    const bool t = pt.y < wr.top + b;
                    const bool bt = pt.y >= wr.bottom - b;
                    if (t && l) return HTTOPLEFT;
                    if (t && r) return HTTOPRIGHT;
                    if (bt && l) return HTBOTTOMLEFT;
                    if (bt && r) return HTBOTTOMRIGHT;
                    if (l) return HTLEFT;
                    if (r) return HTRIGHT;
                    if (t) return HTTOP;
                    if (bt) return HTBOTTOM;
                }
                ScreenToClient(hwnd, &pt);
                const float dy = ToDip(pt.y, self->m_dpiScale);
                const float dx = ToDip(pt.x, self->m_dpiScale);
                RECT cr{};
                GetClientRect(hwnd, &cr);
                const float w = ToDip(cr.right - cr.left, self->m_dpiScale);
                if (dy >= 0.0f && dy < 44.0f) {
                    if (self->m_theme.windowBtnStyle == 0) {
                        if (macui::IsOverWindowButtonsGroup(dx, dy, 22.0f, 0, 18.0f)) return HTCLIENT;
                        return HTCAPTION;
                    }
                    if (dx < w - 48.0f) return HTCAPTION;
                    return HTCLIENT;
                }
                return HTCLIENT;
            }
            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                const float dx = ToDip(GET_X_LPARAM(lp), self->m_dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->m_dpiScale);
                RECT cr{};
                GetClientRect(hwnd, &cr);
                const float w = ToDip(cr.right - cr.left, self->m_dpiScale);
                const float h = ToDip(cr.bottom - cr.top, self->m_dpiScale);
                D2D1_RECT_F tr = self->TimelineRect(w, h);

                if (self->m_drag != DragMode::None) {
                    const int64_t t = self->XToTime(tr, dx);
                    if (self->m_drag == DragMode::Start) {
                        self->m_trimStart = std::clamp<int64_t>(t, 0, self->m_trimEnd - kMinTrimDuration100ns);
                        self->SeekAndReadFrame(self->m_trimStart);
                    } else if (self->m_drag == DragMode::End) {
                        self->m_trimEnd = std::clamp<int64_t>(t, self->m_trimStart + kMinTrimDuration100ns, self->m_meta.duration100ns);
                        self->SeekAndReadFrame(self->m_trimEnd);
                    } else if (self->m_drag == DragMode::Playhead) {
                        self->SeekAndReadFrame(std::clamp(t, self->m_trimStart, self->m_trimEnd));
                    }
                    self->Render();
                    return 0;
                }

                bool newTlGroup = false;
                int newWinBtn = -1;
                if (self->m_theme.windowBtnStyle == 0) {
                    newTlGroup = macui::IsOverWindowButtonsGroup(dx, dy, 22.0f, 0, 18.0f);
                    newWinBtn = macui::HitTestWindowButtons(dx, dy, 22.0f, 0, self->m_theme.windowBtnOrder, 18.0f);
                }
                int hot = 0;
                for (const auto& b : self->m_btns) {
                    if (PtInRectF(b.rc, dx, dy)) { hot = b.id; break; }
                }
                if (hot != self->m_hoverBtn || newTlGroup != self->m_tlHoverGroup || newWinBtn != self->m_hoverWinBtn) {
                    self->m_hoverBtn = hot;
                    self->m_tlHoverGroup = newTlGroup;
                    self->m_hoverWinBtn = newWinBtn;
                    self->Render();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->m_hoverBtn != 0 || self->m_tlHoverGroup || self->m_hoverWinBtn != -1) {
                    self->m_hoverBtn = 0;
                    self->m_tlHoverGroup = false;
                    self->m_hoverWinBtn = -1;
                    self->Render();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                const float dx = ToDip(GET_X_LPARAM(lp), self->m_dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->m_dpiScale);
                if (self->m_theme.windowBtnStyle == 0) {
                    const int act = macui::HitTestWindowButtons(dx, dy, 22.0f, 0, self->m_theme.windowBtnOrder, 18.0f);
                    if (act == 0) { DestroyWindow(hwnd); return 0; }
                    if (act == 1) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
                    if (act == 2) { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
                }
                for (const auto& b : self->m_btns) {
                    if (PtInRectF(b.rc, dx, dy)) {
                        if (b.id == kBtnClose) DestroyWindow(hwnd);
                        else if (b.id == kBtnPlayPause) self->TogglePlay();
                        else if (b.id == kBtnMute) {
                            self->m_muted.store(!self->m_muted.load(std::memory_order_acquire),
                                                std::memory_order_release);
                            self->Render();
                        } else if (b.id == kBtnReset) {
                            if (self->m_playing) self->TogglePlay();
                            self->m_trimStart = 0;
                            self->m_trimEnd = self->m_meta.duration100ns;
                            self->SeekAndReadFrame(0);
                            self->Render();
                        } else if (b.id == kBtnSaveAs) self->DoSaveAs();
                        else if (b.id == kBtnReplace) self->BeginExport(self->m_videoPath, true);
                        return 0;
                    }
                }
                if (!self->m_exporting) {
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    const float w = ToDip(cr.right - cr.left, self->m_dpiScale);
                    const float h = ToDip(cr.bottom - cr.top, self->m_dpiScale);
                    D2D1_RECT_F tr = self->TimelineRect(w, h);
                    if (dy >= tr.top - 12.0f && dy <= tr.bottom + 12.0f && dx >= tr.left - 14.0f && dx <= tr.right + 14.0f) {
                        if (self->m_playing) self->TogglePlay();
                        const float sx = self->TimeToX(tr, self->m_trimStart);
                        const float ex = self->TimeToX(tr, self->m_trimEnd);
                        const float ds = std::fabs(dx - sx);
                        const float de = std::fabs(dx - ex);
                        if (ds <= 14.0f && (ds <= de || de > 14.0f)) {
                            self->m_drag = DragMode::Start;
                            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                        } else if (de <= 14.0f) {
                            self->m_drag = DragMode::End;
                            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                        } else {
                            self->m_drag = DragMode::Playhead;
                            self->SeekAndReadFrame(std::clamp(self->XToTime(tr, dx), self->m_trimStart, self->m_trimEnd));
                            SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        }
                        self->Render();
                        SetCapture(hwnd);
                        return 0;
                    }
                }
                return 0;
            }
            case WM_LBUTTONUP:
                if (self->m_drag != DragMode::None) {
                    self->m_drag = DragMode::None;
                    ReleaseCapture();
                }
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, kPlayTimerId);
                self->StopAudioPlayback();
                PostQuitMessage(0);
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // Keep Media Foundation initialized for the entire lifetime of VideoTrimmerWindow
    // (must precede m_reader so it is constructed first and destroyed last).
    MfSessionGuard m_mfGuard;

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    std::wstring m_videoPath;
    VideoMeta m_meta{};
    macui::GradientTheme m_theme{};
    UINT m_themeMsg = 0;
    UINT m_langMsg = 0;
    float m_dpiScale = 1.0f;

    int64_t m_trimStart = 0;
    int64_t m_trimEnd = 0;
    int64_t m_playhead = 0;
    bool m_playing = false;
    LARGE_INTEGER m_qpcFreq{};
    LARGE_INTEGER m_playStartQpc{};
    int64_t m_playStartPts = 0;
    DragMode m_drag = DragMode::None;

    std::vector<BtnHit> m_btns;
    int m_hoverBtn = 0;
    bool m_active = true;
    bool m_tlHoverGroup = false;
    int m_hoverWinBtn = -1;

    // Preview reader & latest frame
    ComPtr<IMFSourceReader> m_reader;
    VideoTypeInfo m_prevVti{};
    FrameBgra m_latestFrame{};
    bool m_previewDirty = false;

    // Audio playback worker (master clock for A/V sync)
    std::atomic<bool> m_audioStop{false};
    std::atomic<bool> m_muted{false};
    std::atomic<int64_t> m_audioClockPts{-1};
    std::atomic<bool> m_audioClockFailed{false};
    int64_t m_lastDecodedVideoTs = -1;
    std::thread m_audioThread;

    // Filmstrip thumbnails
    std::atomic<bool> m_thumbsCancel{false};
    std::thread m_thumbsThread;
    std::mutex m_thumbsMu;
    std::vector<FrameBgra> m_pendingThumbs;
    std::vector<ComPtr<ID2D1Bitmap>> m_thumbBmps;

    // Export worker
    bool m_exporting = false;
    bool m_exportOk = false;
    bool m_replacePending = false;
    float m_exportProgress = 0.0f;
    std::wstring m_exportTargetPath;
    std::wstring m_exportTmpPath;
    std::wstring m_exportError;
    std::wstring m_statusFlash;
    std::thread m_exportThread;

    // D2D / DWrite
    ComPtr<ID2D1Factory> m_d2d;
    ComPtr<IDWriteFactory> m_dwrite;
    ComPtr<IDWriteTextFormat> m_fmtTitle;
    ComPtr<IDWriteTextFormat> m_fmtUi;
    ComPtr<IDWriteTextFormat> m_fmtUiBold;
    ComPtr<IDWriteTextFormat> m_fmtSmall;
    ComPtr<IDWriteTextFormat> m_fmtMono;
    ComPtr<IDWriteTextFormat> m_fmtIcon;
    ComPtr<ID2D1HwndRenderTarget> m_rt;
    ComPtr<ID2D1Bitmap> m_previewBmp;
};

}  // namespace

bool ReadFirstPreviewFramePng(const std::wstring& videoPath,
                              const std::wstring& outPngPath,
                              int& outW,
                              int& outH) {
    outW = 0;
    outH = 0;
    MfSessionGuard mf;
    if (!mf.ok) return false;
    ComPtr<IMFSourceReader> reader;
    VideoTypeInfo vti{};
    if (!CreateRgb32PreviewReader(videoPath, reader, vti)) return false;
    FrameBgra f{};
    if (!ReadVideoFrameBgra(reader.Get(), vti, 0, f)) return false;
    CapturedBitmap bmp{};
    bmp.width = f.width;
    bmp.height = f.height;
    bmp.bgra = std::move(f.pixels);
    outW = bmp.width;
    outH = bmp.height;
    return SaveBitmapAsPng(bmp, outPngPath);
}

bool TestTrimmerPlaybackSequence(const std::wstring& videoPath, std::string& reportOut) {
    MfSessionGuard mf;
    if (!mf.ok) {
        reportOut = "ERR mf_startup_failed";
        return false;
    }
    VideoMeta meta{};
    if (!ProbeMp4Meta(videoPath, meta)) {
        reportOut = "ERR probe_failed";
        return false;
    }
    ComPtr<IMFSourceReader> reader;
    VideoTypeInfo vti{};
    if (!CreateRgb32PreviewReader(videoPath, reader, vti) || !reader) {
        reportOut = "ERR create_reader_failed";
        return false;
    }
    const int64_t mid = meta.duration100ns / 2;
    FrameBgra f0{};
    LONGLONG firstTs = -1;
    if (!SeekAndDecodeExactVideoFrame(reader.Get(), vti, mid, 240, 1440, f0, firstTs) || f0.pixels.empty()) {
        reportOut = "ERR exact_seek_failed";
        return false;
    }
    LONGLONG lastTs = firstTs;
    int okFrames = 1;
    for (int i = 0; i < 5; i++) {
        FrameBgra f{};
        LONGLONG ts = 0;
        bool eos = false;
        if (ReadVideoFrameBgra(reader.Get(), vti, 1440, f, &ts, &eos) && !f.pixels.empty()) {
            lastTs = ts;
            okFrames++;
        }
    }
    char buf[256]{};
    std::snprintf(buf, sizeof(buf),
                  "OK trim_play frames=%d size=%dx%d dur=%.2fs target=%.3fs first=%.3fs last=%.3fs",
                  okFrames, vti.visW, vti.visH,
                  static_cast<double>(meta.duration100ns) / 10000000.0,
                  static_cast<double>(mid) / 10000000.0,
                  static_cast<double>(firstTs) / 10000000.0,
                  static_cast<double>(lastTs) / 10000000.0);
    reportOut = buf;
    return okFrames >= 5 && lastTs > firstTs && std::llabs(firstTs - mid) <= 1000000LL;
}

bool TestTrimmerAudioPlaybackInit(const std::wstring& videoPath, std::string& reportOut) {
    MfSessionGuard mf;
    if (!mf.ok) {
        reportOut = "ERR mf_startup_failed";
        return false;
    }
    VideoMeta meta{};
    if (!ProbeMp4Meta(videoPath, meta)) {
        reportOut = "ERR probe_failed";
        return false;
    }
    if (!meta.hasAudio) {
        reportOut = "ERR no_audio_stream";
        return false;
    }
    TrimmerAudioSession ses{};
    if (!InitTrimmerAudioSession(videoPath, ses)) {
        reportOut = "ERR audio_session_init_failed";
        return false;
    }
    const DWORD kAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    if (FAILED(SeekSourceReader(ses.reader.Get(), meta.duration100ns / 2))) {
        reportOut = "ERR audio_seek_failed";
        return false;
    }
    int okSamples = 0;
    uint64_t totalFrames = 0;
    for (int i = 0; i < 12 && okSamples < 5; i++) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(ses.reader->ReadSample(kAudioStream, 0, nullptr, &flags, &ts, &sample))) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) continue;
        BYTE* data = nullptr;
        DWORD curLen = 0;
        if (FAILED(buf->Lock(&data, nullptr, &curLen)) || !data) continue;
        const UINT32 frames = curLen / ses.blockAlign;
        buf->Unlock();
        if (frames > 0) {
            okSamples++;
            totalFrames += frames;
        }
    }
    const UINT32 minFrames = std::min<UINT32>(ses.bufFrames, 64u);
    BYTE* dst = nullptr;
    const bool bufOk = SUCCEEDED(ses.render->GetBuffer(minFrames, &dst)) && dst &&
                       SUCCEEDED(ses.render->ReleaseBuffer(minFrames, AUDCLNT_BUFFERFLAGS_SILENT));
    char outBuf[256]{};
    std::snprintf(outBuf, sizeof(outBuf),
                  "%s trim_audio samples=%d frames=%llu sr=%u ch=%u bits=%u float=%d wasapi_buf=%u silent_ok=%d",
                  (bufOk && okSamples >= 5 && totalFrames > 0) ? "OK" : "ERR",
                  okSamples, static_cast<unsigned long long>(totalFrames),
                  ses.sampleRate, ses.channels, ses.bitsPerSample,
                  ses.isFloat ? 1 : 0, ses.bufFrames, bufOk ? 1 : 0);
    reportOut = outBuf;
    return bufOk && okSamples >= 5 && totalFrames > 0;
}

void ShowVideoTrimmerModal(HINSTANCE hInst, const std::wstring& videoPath) {
    VideoTrimmerWindow wnd(hInst, videoPath);
    wnd.Run();
}

}  // namespace macsnip
