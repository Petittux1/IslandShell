#include "finder_thumbs.h"
#include "finder_pdf.h"
#include "finder_shell.h"

#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr uint32_t kThumbCacheMagic = 0x3243544Du;  // "MTC2" (bumped to invalidate UltraHDR gainmap cache)
constexpr size_t kMaxHeaderRead = 512 * 1024;
constexpr size_t kMaxEmbeddedJpegBytes = 16 * 1024 * 1024;

#pragma pack(push, 1)
struct ThumbCacheHeader {
    uint32_t magic;
    uint32_t width;
    uint32_t height;
};
#pragma pack(pop)

std::mutex g_cacheDirMu;
std::wstring g_cacheDirOverride;
std::atomic<uint32_t> g_cacheWritesSincePrune{0};
std::atomic<bool> g_pruneRunning{false};

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring GetExtLower(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLowerW(path.substr(dot));
}

bool IsJpegExt(const std::wstring& ext) {
    return ext == L".jpg" || ext == L".jpeg" || ext == L".jfif";
}

uint64_t Fnv1a64(const void* data, size_t len, uint64_t seed) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint64_t h = seed;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<uint64_t>(bytes[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::wstring GetCacheRootDir() {
    {
        std::lock_guard<std::mutex> lock(g_cacheDirMu);
        if (!g_cacheDirOverride.empty()) return g_cacheDirOverride;
    }
    static std::wstring s_defaultDir;
    static std::once_flag s_once;
    std::call_once(s_once, []() {
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) {
            s_defaultDir = std::wstring(local) + L"\\MacIslandDock\\thumbcache";
            CoTaskMemFree(local);
        }
    });
    return s_defaultDir;
}

void EnsureDirExistsRecursive(const std::wstring& path) {
    if (path.empty()) return;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    size_t pos = path.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 2) {
        EnsureDirExistsRecursive(path.substr(0, pos));
    }
    CreateDirectoryW(path.c_str(), nullptr);
}

// Endian-safe TIFF readers
uint16_t ReadU16(const uint8_t* p, bool le) {
    return le ? static_cast<uint16_t>(p[0] | (p[1] << 8))
              : static_cast<uint16_t>((p[0] << 8) | p[1]);
}

uint32_t ReadU32(const uint8_t* p, bool le) {
    return le ? (static_cast<uint32_t>(p[0]) |
                 (static_cast<uint32_t>(p[1]) << 8) |
                 (static_cast<uint32_t>(p[2]) << 16) |
                 (static_cast<uint32_t>(p[3]) << 24))
              : ((static_cast<uint32_t>(p[0]) << 24) |
                 (static_cast<uint32_t>(p[1]) << 16) |
                 (static_cast<uint32_t>(p[2]) << 8) |
                 static_cast<uint32_t>(p[3]));
}

struct EmbeddedSlice {
    uint64_t offset = 0;   // absolute offset in file
    uint32_t length = 0;
    uint16_t orientation = 1;
};

void ParseTiffIfdForPreview(const uint8_t* tiffBase,
                            size_t tiffLen,
                            uint64_t fileBaseOffset,
                            bool le,
                            uint32_t ifdRelOffset,
                            int depth,
                            uint16_t& orientationInOut,
                            EmbeddedSlice& bestSlice) {
    if (depth > 3 || ifdRelOffset == 0 || static_cast<size_t>(ifdRelOffset) + 2 > tiffLen) return;
    uint16_t count = ReadU16(tiffBase + ifdRelOffset, le);
    if (count > 512) return;

    uint32_t jpegOff = 0;
    uint32_t jpegLen = 0;
    uint32_t stripOff = 0;
    uint32_t stripLen = 0;
    std::vector<uint32_t> subIfds;

    size_t pos = static_cast<size_t>(ifdRelOffset) + 2;
    for (uint16_t i = 0; i < count; i++) {
        if (pos + 12 > tiffLen) return;
        uint16_t tag = ReadU16(tiffBase + pos, le);
        uint16_t type = ReadU16(tiffBase + pos + 2, le);
        uint32_t num = ReadU32(tiffBase + pos + 4, le);
        const uint8_t* valPtr = tiffBase + pos + 8;

        auto readScalar = [&]() -> uint32_t {
            if (type == 3 && num >= 1) return ReadU16(valPtr, le);  // SHORT
            if (type == 4 && num >= 1) return ReadU32(valPtr, le);  // LONG
            return 0;
        };

        if (tag == 0x0112 && depth == 0) {
            uint32_t o = readScalar();
            if (o >= 1 && o <= 8) orientationInOut = static_cast<uint16_t>(o);
        } else if (tag == 0x0201) {
            jpegOff = readScalar();
        } else if (tag == 0x0202) {
            jpegLen = readScalar();
        } else if (tag == 0x0111 && num == 1) {
            stripOff = readScalar();
        } else if (tag == 0x0117 && num == 1) {
            stripLen = readScalar();
        } else if (tag == 0x014A && num > 0 && num <= 8) {
            if (num == 1) {
                uint32_t s = ReadU32(valPtr, le);
                if (s) subIfds.push_back(s);
            } else {
                uint32_t arrOff = ReadU32(valPtr, le);
                if (static_cast<size_t>(arrOff) + num * 4 <= tiffLen) {
                    for (uint32_t k = 0; k < num; k++) {
                        uint32_t s = ReadU32(tiffBase + arrOff + k * 4, le);
                        if (s) subIfds.push_back(s);
                    }
                }
            }
        }
        pos += 12;
    }

    auto consider = [&](uint32_t off, uint32_t len) {
        if (off > 0 && len >= 128 && len <= kMaxEmbeddedJpegBytes) {
            if (len > bestSlice.length) {
                bestSlice.offset = fileBaseOffset + off;
                bestSlice.length = len;
                bestSlice.orientation = orientationInOut;
            }
        }
    };

    consider(jpegOff, jpegLen);
    // Some RAW formats (e.g. CR2 IFD0/IFD1) store full preview JPEG in StripOffsets/StripByteCounts
    if (jpegOff == 0 && stripOff > 0 && stripLen >= 4096 && stripLen <= kMaxEmbeddedJpegBytes) {
        consider(stripOff, stripLen);
    }

    for (uint32_t s : subIfds) {
        ParseTiffIfdForPreview(tiffBase, tiffLen, fileBaseOffset, le, s, depth + 1,
                               orientationInOut, bestSlice);
    }

    // Next IFD pointer (IFD1 often holds the EXIF JPEG thumbnail)
    if (pos + 4 <= tiffLen) {
        uint32_t nextIfd = ReadU32(tiffBase + pos, le);
        if (nextIfd != 0 && nextIfd != ifdRelOffset) {
            ParseTiffIfdForPreview(tiffBase, tiffLen, fileBaseOffset, le, nextIfd, depth + 1,
                                   orientationInOut, bestSlice);
        }
    }
}

bool ParseTiffBuffer(const uint8_t* tiffBase,
                     size_t tiffLen,
                     uint64_t fileBaseOffset,
                     uint16_t& orientationOut,
                     EmbeddedSlice& bestSlice) {
    if (tiffLen < 8) return false;
    bool le = false;
    if (tiffBase[0] == 'I' && tiffBase[1] == 'I') le = true;
    else if (tiffBase[0] == 'M' && tiffBase[1] == 'M') le = false;
    else return false;

    uint16_t magic = ReadU16(tiffBase + 2, le);
    if (magic != 42 && magic != 0x55 /* Panasonic RW2 */) return false;

    uint32_t firstIfd = ReadU32(tiffBase + 4, le);
    orientationOut = 1;
    ParseTiffIfdForPreview(tiffBase, tiffLen, fileBaseOffset, le, firstIfd, 0,
                           orientationOut, bestSlice);
    return bestSlice.length > 0;
}

void ParseMpfPayload(const uint8_t* mpfBase,
                     size_t mpfLen,
                     uint64_t mpfFileOffset,
                     uint16_t orientation,
                     EmbeddedSlice& bestSlice) {
    if (mpfLen < 8) return;
    bool le = false;
    if (mpfBase[0] == 'I' && mpfBase[1] == 'I') le = true;
    else if (mpfBase[0] == 'M' && mpfBase[1] == 'M') le = false;
    else return;
    if (ReadU16(mpfBase + 2, le) != 42) return;

    uint32_t ifdOff = ReadU32(mpfBase + 4, le);
    if (static_cast<size_t>(ifdOff) + 2 > mpfLen) return;
    uint16_t count = ReadU16(mpfBase + ifdOff, le);
    if (count > 64) return;

    uint32_t mpCount = 0;
    uint32_t mpEntryOff = 0;
    size_t pos = static_cast<size_t>(ifdOff) + 2;
    for (uint16_t i = 0; i < count; i++) {
        if (pos + 12 > mpfLen) break;
        uint16_t tag = ReadU16(mpfBase + pos, le);
        uint32_t num = ReadU32(mpfBase + pos + 4, le);
        const uint8_t* valPtr = mpfBase + pos + 8;
        if (tag == 0xB001) {
            mpCount = ReadU32(valPtr, le);
        } else if (tag == 0xB002 && num >= 16) {
            mpEntryOff = ReadU32(valPtr, le);
        }
        pos += 12;
    }

    if (mpCount < 2 || mpEntryOff == 0) return;
    for (uint32_t i = 1; i < mpCount && i < 8; i++) {
        size_t eOff = static_cast<size_t>(mpEntryOff) + i * 16;
        if (eOff + 16 > mpfLen) break;
        uint32_t attr = ReadU32(mpfBase + eOff, le);
        uint32_t sz = ReadU32(mpfBase + eOff + 4, le);
        uint32_t dataOff = ReadU32(mpfBase + eOff + 8, le);
        // Bit 24..26: type code 0x010001 = large thumbnail, 0x010002 = full-res preview.
        // Never accept 0x000000 (Undefined) — UltraHDR phone photos store a grayscale HDR gainmap there!
        uint32_t typeCode = attr & 0x00FFFFFFu;
        if ((typeCode == 0x010001u || typeCode == 0x010002u) &&
            dataOff > 0 && sz >= 1024 && sz <= kMaxEmbeddedJpegBytes) {
            uint64_t absOff = mpfFileOffset + dataOff;
            if (sz > bestSlice.length) {
                bestSlice.offset = absOff;
                bestSlice.length = sz;
                bestSlice.orientation = orientation;
            }
        }
    }
}

bool FindEmbeddedPreviewSlice(HANDLE hFile,
                              uint64_t fileSize,
                              bool isJpeg,
                              EmbeddedSlice& outSlice) {
    outSlice = {};
    if (fileSize < 16) return false;

    size_t readLen = static_cast<size_t>(std::min<uint64_t>(fileSize, kMaxHeaderRead));
    std::vector<uint8_t> buf(readLen);
    DWORD got = 0;
    if (!ReadFile(hFile, buf.data(), static_cast<DWORD>(readLen), &got, nullptr) || got < 16) {
        return false;
    }
    buf.resize(got);

    if (!isJpeg) {
        uint16_t orient = 1;
        ParseTiffBuffer(buf.data(), buf.size(), 0, orient, outSlice);
        if (outSlice.length > 0 && outSlice.offset + outSlice.length <= fileSize) {
            return true;
        }
        return false;
    }

    // JPEG SOI check
    if (buf[0] != 0xFF || buf[1] != 0xD8) return false;

    uint16_t orientation = 1;
    size_t pos = 2;
    while (pos + 4 <= buf.size()) {
        if (buf[pos] != 0xFF) break;
        while (pos < buf.size() && buf[pos] == 0xFF) pos++;
        if (pos >= buf.size()) break;
        uint8_t marker = buf[pos++];
        if (marker == 0xDA || marker == 0xD9) break;  // SOS / EOI
        if (pos + 2 > buf.size()) break;
        uint16_t segLen = static_cast<uint16_t>((buf[pos] << 8) | buf[pos + 1]);
        if (segLen < 2 || pos + segLen > buf.size()) break;
        const uint8_t* payload = buf.data() + pos + 2;
        size_t payloadLen = segLen - 2;
        uint64_t payloadFileOff = pos + 2;

        if (marker == 0xE1 && payloadLen >= 14 &&
            std::memcmp(payload, "Exif\0\0", 6) == 0) {
            uint16_t o = 1;
            ParseTiffBuffer(payload + 6, payloadLen - 6, payloadFileOff + 6, o, outSlice);
            orientation = o;
            outSlice.orientation = orientation;
        } else if (marker == 0xE2 && payloadLen >= 12 &&
                   std::memcmp(payload, "MPF\0", 4) == 0) {
            ParseMpfPayload(payload + 4, payloadLen - 4, payloadFileOff + 4, orientation, outSlice);
        }
        pos += segLen;
    }

    if (outSlice.length > 0 && outSlice.offset + outSlice.length <= fileSize) {
        outSlice.orientation = orientation;
        return true;
    }
    return false;
}

WICBitmapTransformOptions OrientationToWicTransform(uint16_t orient) {
    switch (orient) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return static_cast<WICBitmapTransformOptions>(
            WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

HBITMAP DecodeJpegMemoryWithWic(const uint8_t* data,
                                size_t len,
                                uint16_t orientation,
                                int targetPx,
                                bool rejectTinyPreview) {
    if (!data || len < 4 || data[0] != 0xFF || data[1] != 0xD8) return nullptr;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return nullptr;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(len)))) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr,
                                            WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) return nullptr;
    if (rejectTinyPreview) {
        // Reject 1-channel grayscale embedded JPEGs (e.g. UltraHDR gainmaps / depth maps)
        // so caller falls back to full color primary image decoding.
        WICPixelFormatGUID pf{};
        if (SUCCEEDED(frame->GetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat8bppGray)) {
            return nullptr;
        }
        if (targetPx > 0 && std::max(srcW, srcH) < static_cast<UINT>(std::max(32, targetPx / 2))) {
            return nullptr;
        }
    }

    ComPtr<IWICBitmapSource> source = frame;
    if (targetPx > 0 && (srcW > static_cast<UINT>(targetPx) || srcH > static_cast<UINT>(targetPx))) {
        double scale = static_cast<double>(targetPx) / static_cast<double>(std::max(srcW, srcH));
        UINT dstW = std::max<UINT>(1, static_cast<UINT>(srcW * scale + 0.5));
        UINT dstH = std::max<UINT>(1, static_cast<UINT>(srcH * scale + 0.5));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(source.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            source = scaler;
        }
    }

    WICBitmapTransformOptions xf = OrientationToWicTransform(orientation);
    if (xf != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmapFlipRotator> rot;
        if (SUCCEEDED(wic->CreateBitmapFlipRotator(&rot)) && rot &&
            SUCCEEDED(rot->Initialize(source.Get(), xf))) {
            source = rot;
        }
    }

    UINT outW = 0, outH = 0;
    if (FAILED(source->GetSize(&outW, &outH)) || outW == 0 || outH == 0) return nullptr;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
    if (FAILED(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(outW);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(outH);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return nullptr;
    }

    UINT stride = outW * 4;
    if (FAILED(conv->CopyPixels(nullptr, stride, stride * outH, static_cast<BYTE*>(bits)))) {
        DeleteObject(hBmp);
        return nullptr;
    }
    return hBmp;
}

bool WriteThumbCacheFile(const std::wstring& cachePath, HBITMAP tileBmp) {
    if (cachePath.empty() || !tileBmp) return false;
    int w = 0, h = 0;
    std::vector<uint8_t> pixels = ExtractBgraPixels(tileBmp, w, h);
    if (pixels.empty() || w <= 0 || h <= 0) return false;

    size_t slash = cachePath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        EnsureDirExistsRecursive(cachePath.substr(0, slash));
    }

    std::wstring tmpPath = cachePath + L".tmp." + std::to_wstring(GetCurrentThreadId());
    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    ThumbCacheHeader hdr{kThumbCacheMagic, static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, &hdr, sizeof(hdr), &written, nullptr) && written == sizeof(hdr);
    if (ok) {
        ok = WriteFile(hFile, pixels.data(), static_cast<DWORD>(pixels.size()), &written, nullptr) &&
             written == static_cast<DWORD>(pixels.size());
    }
    CloseHandle(hFile);

    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), cachePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

}  // namespace

bool IsRawImageExt(const std::wstring& nameOrPath) {
    std::wstring ext = GetExtLower(nameOrPath);
    return ext == L".cr2" || ext == L".cr3" || ext == L".nef" || ext == L".nrw" ||
           ext == L".arw" || ext == L".srf" || ext == L".dng" || ext == L".orf" ||
           ext == L".rw2" || ext == L".pef" || ext == L".raf" || ext == L".srw";
}

HBITMAP DecodeEmbeddedPreviewHBitmap(const std::wstring& fullPath, int targetPx) {
    if (fullPath.empty() || targetPx <= 0) return nullptr;
    std::wstring ext = GetExtLower(fullPath);
    const bool isJpeg = IsJpegExt(ext);
    const bool isRaw = IsRawImageExt(fullPath);
    if (!isJpeg && !isRaw) return nullptr;

    HANDLE hFile = CreateFileW(fullPath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return nullptr;

    LARGE_INTEGER fileSizeLi{};
    if (!GetFileSizeEx(hFile, &fileSizeLi) || fileSizeLi.QuadPart <= 0) {
        CloseHandle(hFile);
        return nullptr;
    }

    EmbeddedSlice slice;
    bool found = FindEmbeddedPreviewSlice(hFile, static_cast<uint64_t>(fileSizeLi.QuadPart), isJpeg, slice);
    if (!found || slice.length == 0) {
        CloseHandle(hFile);
        return nullptr;
    }

    LARGE_INTEGER seekPos{};
    seekPos.QuadPart = static_cast<LONGLONG>(slice.offset);
    if (!SetFilePointerEx(hFile, seekPos, nullptr, FILE_BEGIN)) {
        CloseHandle(hFile);
        return nullptr;
    }

    std::vector<uint8_t> jpegBuf(slice.length);
    DWORD got = 0;
    BOOL readOk = ReadFile(hFile, jpegBuf.data(), slice.length, &got, nullptr);
    CloseHandle(hFile);
    if (!readOk || got != slice.length) return nullptr;

    // For normal JPEGs, reject tiny EXIF thumbnails so we don't upscale 160px to 192px poorly.
    // For RAW files, accept embedded previews down to smaller sizes since full RAW decode is very slow.
    return DecodeJpegMemoryWithWic(jpegBuf.data(), jpegBuf.size(), slice.orientation, targetPx, isJpeg);
}

void SetThumbCacheRootOverride(const std::wstring& dir) {
    std::lock_guard<std::mutex> lock(g_cacheDirMu);
    g_cacheDirOverride = dir;
}

std::wstring GetThumbCachePath(const std::wstring& fullPath,
                               uint64_t sizeBytes,
                               const FILETIME& mtime,
                               int tilePx) {
    std::wstring root = GetCacheRootDir();
    if (root.empty() || fullPath.empty() || tilePx <= 0) return L"";

    std::wstring low = ToLowerW(fullPath);
    ULARGE_INTEGER mt{};
    mt.LowPart = mtime.dwLowDateTime;
    mt.HighPart = mtime.dwHighDateTime;

    std::wstring key = low + L"|" + std::to_wstring(sizeBytes) + L"|" +
                       std::to_wstring(mt.QuadPart) + L"|" + std::to_wstring(tilePx);

    const void* data = key.data();
    size_t len = key.size() * sizeof(wchar_t);
    uint64_t h1 = Fnv1a64(data, len, 14695981039346656037ull);
    uint64_t h2 = Fnv1a64(data, len, 0x9E3779B97F4A7C15ull ^ (h1 >> 17));

    WCHAR shard[4]{};
    swprintf_s(shard, L"%02x", static_cast<unsigned>(h1 & 0xFFu));
    WCHAR fileName[48]{};
    swprintf_s(fileName, L"%016llx%016llx.mtc",
               static_cast<unsigned long long>(h1),
               static_cast<unsigned long long>(h2));

    return root + L"\\" + shard + L"\\" + fileName;
}

HBITMAP ReadThumbCacheTile(const std::wstring& fullPath,
                           uint64_t sizeBytes,
                           const FILETIME& mtime,
                           int tilePx) {
    std::wstring cachePath = GetThumbCachePath(fullPath, sizeBytes, mtime, tilePx);
    if (cachePath.empty()) return nullptr;

    HANDLE hFile = CreateFileW(cachePath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return nullptr;

    ThumbCacheHeader hdr{};
    DWORD got = 0;
    if (!ReadFile(hFile, &hdr, sizeof(hdr), &got, nullptr) || got != sizeof(hdr) ||
        hdr.magic != kThumbCacheMagic || hdr.width == 0 || hdr.height == 0 ||
        hdr.width != static_cast<uint32_t>(tilePx) || hdr.height != static_cast<uint32_t>(tilePx)) {
        CloseHandle(hFile);
        return nullptr;
    }

    const size_t byteCount = static_cast<size_t>(hdr.width) * hdr.height * 4;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(hdr.width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(hdr.height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        CloseHandle(hFile);
        return nullptr;
    }

    BOOL ok = ReadFile(hFile, bits, static_cast<DWORD>(byteCount), &got, nullptr) &&
              got == static_cast<DWORD>(byteCount);
    CloseHandle(hFile);
    if (!ok) {
        DeleteObject(hBmp);
        return nullptr;
    }
    return hBmp;
}

HBITMAP LoadOrBuildThumbTile(const std::wstring& fullPath,
                             uint64_t sizeBytes,
                             const FILETIME& mtime,
                             int tilePx,
                             bool* outCacheHit) {
    if (outCacheHit) *outCacheHit = false;
    if (fullPath.empty() || tilePx <= 0) return nullptr;

    if (HBITMAP cached = ReadThumbCacheTile(fullPath, sizeBytes, mtime, tilePx)) {
        if (outCacheHit) *outCacheHit = true;
        return cached;
    }

    HBITMAP raw = nullptr;
    if (IsPdfExt(fullPath)) {
        raw = RenderPdfPageHBitmap(fullPath, tilePx);
    }
    if (!raw) {
        raw = DecodeEmbeddedPreviewHBitmap(fullPath, tilePx);
    }
    if (!raw) {
        raw = LoadShellThumbnailHBitmap(fullPath, tilePx);
    }
    if (!raw) return nullptr;

    HBITMAP tile = ComposeThumbnailTile(raw, tilePx);
    DeleteObject(raw);
    if (!tile) return nullptr;

    std::wstring cachePath = GetThumbCachePath(fullPath, sizeBytes, mtime, tilePx);
    if (!cachePath.empty() && WriteThumbCacheFile(cachePath, tile)) {
        MaybeScheduleThumbCachePrune();
    }
    return tile;
}

void PruneThumbCacheIfNeeded(uint64_t maxBytes, uint64_t targetBytes) {
    std::wstring root = GetCacheRootDir();
    if (root.empty()) return;

    struct CacheEntry {
        std::wstring path;
        uint64_t size;
        uint64_t mtime;
    };

    std::vector<CacheEntry> entries;
    uint64_t totalSize = 0;

    std::wstring shardPattern = root + L"\\*";
    WIN32_FIND_DATAW sd{};
    HANDLE hShard = FindFirstFileExW(shardPattern.c_str(), FindExInfoBasic, &sd,
                                     FindExSearchLimitToDirectories, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hShard == INVALID_HANDLE_VALUE) return;

    do {
        if (!(sd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(sd.cFileName, L".") == 0 || wcscmp(sd.cFileName, L"..") == 0) continue;

        std::wstring shardDir = root + L"\\" + sd.cFileName;
        std::wstring pat = shardDir + L"\\*.mtc";
        WIN32_FIND_DATAW fd{};
        HANDLE hFile = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &fd,
                                        FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFile == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            ULARGE_INTEGER mt{};
            mt.LowPart = fd.ftLastWriteTime.dwLowDateTime;
            mt.HighPart = fd.ftLastWriteTime.dwHighDateTime;
            totalSize += sz.QuadPart;
            entries.push_back({shardDir + L"\\" + fd.cFileName, sz.QuadPart, mt.QuadPart});
        } while (FindNextFileW(hFile, &fd));
        FindClose(hFile);
    } while (FindNextFileW(hShard, &sd));
    FindClose(hShard);

    if (totalSize <= maxBytes) return;

    std::sort(entries.begin(), entries.end(), [](const CacheEntry& a, const CacheEntry& b) {
        return a.mtime < b.mtime;
    });

    for (const auto& e : entries) {
        if (totalSize <= targetBytes) break;
        if (DeleteFileW(e.path.c_str())) {
            totalSize = (e.size <= totalSize) ? (totalSize - e.size) : 0;
        }
    }
}

void MaybeScheduleThumbCachePrune() {
    uint32_t writes = g_cacheWritesSincePrune.fetch_add(1, std::memory_order_relaxed) + 1;
    if (writes < 128) return;
    g_cacheWritesSincePrune.store(0, std::memory_order_relaxed);
    bool expected = false;
    if (!g_pruneRunning.compare_exchange_strong(expected, true)) return;

    std::thread([]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        PruneThumbCacheIfNeeded();
        g_pruneRunning.store(false, std::memory_order_release);
    }).detach();
}

}  // namespace finder
