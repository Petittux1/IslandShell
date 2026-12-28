#include "finder_pdf.h"

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

bool DecodeEncodedImageMemoryToPbgra(const std::vector<uint8_t>& encoded,
                                     std::vector<uint8_t>& outBgra,
                                     int& outW,
                                     int& outH) {
    outBgra.clear();
    outW = outH = 0;
    if (encoded.empty() || encoded.size() > 64u * 1024u * 1024u) return false;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(encoded.data()),
                                            static_cast<DWORD>(encoded.size())))) {
        return false;
    }

    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr,
                                            WICDecodeMetadataCacheOnLoad, &dec)) || !dec) {
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = w * 4;
    outBgra.resize(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data()))) {
        outBgra.clear();
        return false;
    }
    outW = static_cast<int>(w);
    outH = static_cast<int>(h);
    return true;
}

bool RenderPdfPageBgraImpl(const std::wstring& fullPath,
                           int maxEdgePx,
                           std::vector<uint8_t>& outBgra,
                           int& outW,
                           int& outH,
                           int& outPageCount,
                           uint32_t pageIndex) {
    outBgra.clear();
    outW = outH = outPageCount = 0;
    if (fullPath.empty()) return false;

    maxEdgePx = std::clamp(maxEdgePx, 32, 4096);

    try {
        using namespace winrt::Windows::Storage;
        using namespace winrt::Windows::Storage::Streams;
        using namespace winrt::Windows::Data::Pdf;

        auto file = StorageFile::GetFileFromPathAsync(fullPath).get();
        auto doc = PdfDocument::LoadFromFileAsync(file).get();
        const uint32_t pageCount = doc.PageCount();
        if (pageCount == 0) return false;
        outPageCount = static_cast<int>(pageCount);

        auto page = doc.GetPage(std::min(pageIndex, pageCount - 1));
        auto sz = page.Size();
        if (sz.Width <= 0.0f || sz.Height <= 0.0f) return false;

        double scale = static_cast<double>(maxEdgePx) /
                       static_cast<double>(std::max(sz.Width, sz.Height));
        uint32_t dstW = std::max<uint32_t>(16u, static_cast<uint32_t>(sz.Width * scale + 0.5));
        uint32_t dstH = std::max<uint32_t>(16u, static_cast<uint32_t>(sz.Height * scale + 0.5));

        PdfPageRenderOptions opts;
        opts.DestinationWidth(dstW);
        opts.DestinationHeight(dstH);

        InMemoryRandomAccessStream stream;
        page.RenderToStreamAsync(stream, opts).get();

        const uint64_t size64 = stream.Size();
        if (size64 == 0 || size64 > 64ull * 1024ull * 1024ull) return false;

        DataReader reader(stream.GetInputStreamAt(0));
        const uint32_t byteCount = static_cast<uint32_t>(size64);
        const uint32_t loaded = reader.LoadAsync(byteCount).get();
        if (loaded == 0) return false;

        std::vector<uint8_t> encoded(loaded);
        reader.ReadBytes(encoded);
        reader.DetachStream();

        return DecodeEncodedImageMemoryToPbgra(encoded, outBgra, outW, outH);
    } catch (...) {
        outBgra.clear();
        outW = outH = 0;
        return false;
    }
}

struct ComAptGuard {
    bool didInit = false;
    ComAptGuard() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            didInit = true;
        } catch (...) {
            didInit = false;
        }
    }
    ~ComAptGuard() {
        if (didInit) {
            winrt::uninit_apartment();
        }
    }
};

bool QueryPdfPageCountImpl(const std::wstring& fullPath, int& outPageCount) {
    outPageCount = 0;
    if (fullPath.empty()) return false;
    try {
        using namespace winrt::Windows::Storage;
        using namespace winrt::Windows::Data::Pdf;
        auto file = StorageFile::GetFileFromPathAsync(fullPath).get();
        auto doc = PdfDocument::LoadFromFileAsync(file).get();
        const uint32_t count = doc.PageCount();
        if (count == 0) return false;
        outPageCount = static_cast<int>(count);
        return true;
    } catch (...) {
        outPageCount = 0;
        return false;
    }
}

bool RenderPdfPagesBatchImpl(
    const std::wstring& fullPath,
    const std::vector<uint32_t>& pageIndices,
    int maxEdgePx,
    const std::function<bool(uint32_t pageIdx, int pageCount,
                             const std::vector<uint8_t>& bgra, int w, int h)>& onPage) {
    if (fullPath.empty() || pageIndices.empty() || !onPage) return false;
    maxEdgePx = std::clamp(maxEdgePx, 32, 4096);
    try {
        using namespace winrt::Windows::Storage;
        using namespace winrt::Windows::Storage::Streams;
        using namespace winrt::Windows::Data::Pdf;

        auto file = StorageFile::GetFileFromPathAsync(fullPath).get();
        auto doc = PdfDocument::LoadFromFileAsync(file).get();
        const uint32_t pageCountU = doc.PageCount();
        if (pageCountU == 0) return false;
        const int pageCount = static_cast<int>(pageCountU);

        std::vector<uint8_t> encoded;
        std::vector<uint8_t> bgra;
        for (uint32_t idx : pageIndices) {
            if (idx >= pageCountU) continue;
            auto page = doc.GetPage(idx);
            auto sz = page.Size();
            if (sz.Width <= 0.0f || sz.Height <= 0.0f) return false;

            double scale = static_cast<double>(maxEdgePx) /
                           static_cast<double>(std::max(sz.Width, sz.Height));
            uint32_t dstW = std::max<uint32_t>(16u, static_cast<uint32_t>(sz.Width * scale + 0.5));
            uint32_t dstH = std::max<uint32_t>(16u, static_cast<uint32_t>(sz.Height * scale + 0.5));

            PdfPageRenderOptions opts;
            opts.DestinationWidth(dstW);
            opts.DestinationHeight(dstH);

            InMemoryRandomAccessStream stream;
            page.RenderToStreamAsync(stream, opts).get();

            const uint64_t size64 = stream.Size();
            if (size64 == 0 || size64 > 64ull * 1024ull * 1024ull) return false;

            DataReader reader(stream.GetInputStreamAt(0));
            const uint32_t byteCount = static_cast<uint32_t>(size64);
            const uint32_t loaded = reader.LoadAsync(byteCount).get();
            if (loaded == 0) return false;

            encoded.resize(loaded);
            reader.ReadBytes(encoded);
            reader.DetachStream();

            int w = 0, h = 0;
            if (!DecodeEncodedImageMemoryToPbgra(encoded, bgra, w, h)) return false;
            if (!onPage(idx, pageCount, bgra, w, h)) return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool IsCurrentThreadSta() {
    APTTYPE aptType = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qual = APTTYPEQUALIFIER_NONE;
    HRESULT hrApt = CoGetApartmentType(&aptType, &qual);
    return SUCCEEDED(hrApt) && (aptType == APTTYPE_STA || aptType == APTTYPE_MAINSTA);
}

}  // namespace

bool IsPdfExt(const std::wstring& pathOrName) {
    size_t sep = pathOrName.find_last_of(L"\\/");
    size_t dot = pathOrName.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return false;
    if (pathOrName.size() - dot != 4) return false;
    return std::towlower(pathOrName[dot + 1]) == L'p' &&
           std::towlower(pathOrName[dot + 2]) == L'd' &&
           std::towlower(pathOrName[dot + 3]) == L'f';
}

bool QueryPdfPageCount(const std::wstring& fullPath, int& outPageCount) {
    outPageCount = 0;
    if (fullPath.empty()) return false;
    if (IsCurrentThreadSta()) {
        bool ok = false;
        std::thread worker([&]() {
            ComAptGuard guard;
            ok = QueryPdfPageCountImpl(fullPath, outPageCount);
        });
        worker.join();
        return ok;
    }
    ComAptGuard guard;
    return QueryPdfPageCountImpl(fullPath, outPageCount);
}

bool RenderPdfPagesBatch(
    const std::wstring& fullPath,
    const std::vector<uint32_t>& pageIndices,
    int maxEdgePx,
    const std::function<bool(uint32_t pageIdx, int pageCount,
                             const std::vector<uint8_t>& bgra, int w, int h)>& onPage) {
    if (fullPath.empty() || pageIndices.empty() || !onPage) return false;
    if (IsCurrentThreadSta()) {
        bool ok = false;
        std::thread worker([&]() {
            ComAptGuard guard;
            ok = RenderPdfPagesBatchImpl(fullPath, pageIndices, maxEdgePx, onPage);
        });
        worker.join();
        return ok;
    }
    ComAptGuard guard;
    return RenderPdfPagesBatchImpl(fullPath, pageIndices, maxEdgePx, onPage);
}

bool RenderPdfPageBgra(const std::wstring& fullPath,
                       int maxEdgePx,
                       std::vector<uint8_t>& outBgra,
                       int& outW,
                       int& outH,
                       int& outPageCount,
                       uint32_t pageIndex) {
    outBgra.clear();
    outW = outH = outPageCount = 0;
    if (fullPath.empty()) return false;

    APTTYPE aptType = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qual = APTTYPEQUALIFIER_NONE;
    HRESULT hrApt = CoGetApartmentType(&aptType, &qual);
    const bool isSta = SUCCEEDED(hrApt) && (aptType == APTTYPE_STA || aptType == APTTYPE_MAINSTA);

    if (isSta) {
        bool ok = false;
        std::thread worker([&]() {
            ComAptGuard guard;
            ok = RenderPdfPageBgraImpl(fullPath, maxEdgePx, outBgra, outW, outH, outPageCount, pageIndex);
        });
        worker.join();
        return ok;
    }

    ComAptGuard guard;
    return RenderPdfPageBgraImpl(fullPath, maxEdgePx, outBgra, outW, outH, outPageCount, pageIndex);
}

HBITMAP RenderPdfPageHBitmap(const std::wstring& fullPath,
                             int maxEdgePx,
                             int* outPageCount,
                             uint32_t pageIndex) {
    std::vector<uint8_t> bgra;
    int w = 0, h = 0, pageCount = 0;
    if (!RenderPdfPageBgra(fullPath, maxEdgePx, bgra, w, h, pageCount, pageIndex) ||
        w <= 0 || h <= 0 || bgra.size() < static_cast<size_t>(w) * h * 4u) {
        return nullptr;
    }
    if (outPageCount) *outPageCount = pageCount;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return nullptr;
    }
    std::memcpy(bits, bgra.data(), static_cast<size_t>(w) * h * 4u);
    return hBmp;
}

}  // namespace finder
