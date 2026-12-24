#include "finder_convert.h"
#include "finder_archive.h"

#include <objbase.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <mutex>
#include <sstream>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

std::wstring LowerExt(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    std::wstring ext = path.substr(dot);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

void SplitPathParts(const std::wstring& fullPath, std::wstring& outDir, std::wstring& outStem, std::wstring& outExt) {
    size_t sep = fullPath.find_last_of(L"\\/");
    if (sep == std::wstring::npos) {
        outDir.clear();
        outStem = fullPath;
    } else {
        outDir = fullPath.substr(0, sep);
        outStem = fullPath.substr(sep + 1);
    }
    size_t dot = outStem.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        outExt = outStem.substr(dot);
        outStem = outStem.substr(0, dot);
    } else {
        outExt.clear();
    }
}

std::wstring MakeUniqueOutputPath(const std::wstring& dir, const std::wstring& stem, const std::wstring& ext) {
    std::wstring baseDir = dir;
    if (!baseDir.empty() && baseDir.back() != L'\\' && baseDir.back() != L'/') baseDir.push_back(L'\\');
    std::wstring cand = baseDir + stem + ext;
    if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) return cand;
    for (int i = 2; i < 10000; i++) {
        cand = baseDir + stem + L" (" + std::to_wstring(i) + L")" + ext;
        if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) return cand;
    }
    return baseDir + stem + L"_" + std::to_wstring(GetTickCount64()) + ext;
}

std::wstring GetFfmpegPath() {
    static std::once_flag once;
    static std::wstring s_path;
    std::call_once(once, []() {
        WCHAR buf[MAX_PATH * 2]{};
        if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, ARRAYSIZE(buf), buf, nullptr) > 0) {
            s_path = buf;
            return;
        }
        WCHAR localApp[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp))) {
            std::wstring wingetLink = std::wstring(localApp) + L"\\Microsoft\\WinGet\\Links\\ffmpeg.exe";
            if (GetFileAttributesW(wingetLink.c_str()) != INVALID_FILE_ATTRIBUTES) {
                s_path = wingetLink;
                return;
            }
        }
    });
    return s_path;
}

bool IsConvImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" ||
           ext == L".tif" || ext == L".tiff" || ext == L".webp" || ext == L".gif" ||
           ext == L".heic" || ext == L".heif" || ext == L".ico";
}

bool IsDocTextExt(const std::wstring& ext) {
    return ext == L".md" || ext == L".markdown" || ext == L".txt" || ext == L".log";
}

bool IsVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".mkv" || ext == L".mov" || ext == L".avi" ||
           ext == L".webm" || ext == L".wmv" || ext == L".flv" || ext == L".m4v" ||
           ext == L".ts" || ext == L".mpg" || ext == L".mpeg";
}

bool IsAudioExt(const std::wstring& ext) {
    return ext == L".mp3" || ext == L".wav" || ext == L".flac" || ext == L".m4a" ||
           ext == L".aac" || ext == L".ogg" || ext == L".opus" || ext == L".wma";
}

bool ReadStreamToBytes(IStream* stream, std::vector<uint8_t>& out) {
    out.clear();
    if (!stream) return false;
    STATSTG st{};
    if (FAILED(stream->Stat(&st, STATFLAG_NONAME))) return false;
    if (st.cbSize.QuadPart == 0 || st.cbSize.QuadPart > 128ULL * 1024 * 1024) return false;
    LARGE_INTEGER zero{};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) return false;
    out.resize(static_cast<size_t>(st.cbSize.QuadPart));
    size_t off = 0;
    while (off < out.size()) {
        ULONG chunk = static_cast<ULONG>(std::min<size_t>(out.size() - off, 1 << 20));
        ULONG got = 0;
        if (FAILED(stream->Read(out.data() + off, chunk, &got)) || got == 0) break;
        off += got;
    }
    out.resize(off);
    return !out.empty();
}

bool EncodeWicImage(IWICImagingFactory* wic,
                    const std::wstring& srcPath,
                    const GUID& containerGuid,
                    const WICPixelFormatGUID& targetFmt,
                    bool isJpeg,
                    const std::wstring& dstPath) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(srcPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), targetFmt, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromFilename(dstPath.c_str(), GENERIC_WRITE))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(containerGuid, nullptr, &encoder)) || !encoder) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> encFrame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&encFrame, &props)) || !encFrame) return false;
    if (isJpeg && props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var{};
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = 0.92f;
        props->Write(1, &opt, &var);
    }
    if (FAILED(encFrame->Initialize(props.Get()))) return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    encFrame->SetSize(w, h);
    WICPixelFormatGUID pf = targetFmt;
    encFrame->SetPixelFormat(&pf);
    if (FAILED(encFrame->WriteSource(conv.Get(), nullptr))) return false;
    if (FAILED(encFrame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;
    return true;
}

bool EncodeImageToIco(IWICImagingFactory* wic, const std::wstring& srcPath, const std::wstring& dstPath) {
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(srcPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0) return false;
    UINT outW = w, outH = h;
    if (outW > 256 || outH > 256) {
        double scale = 256.0 / static_cast<double>(std::max(outW, outH));
        outW = std::max<UINT>(1, static_cast<UINT>(outW * scale + 0.5));
        outH = std::max<UINT>(1, static_cast<UINT>(outH * scale + 0.5));
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) || !scaler) return false;
    if (FAILED(scaler->Initialize(frame.Get(), outW, outH, WICBitmapInterpolationModeFant))) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) || !memStream) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder) return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> encFrame;
    if (FAILED(encoder->CreateNewFrame(&encFrame, nullptr)) || !encFrame) return false;
    if (FAILED(encFrame->Initialize(nullptr))) return false;
    encFrame->SetSize(outW, outH);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    encFrame->SetPixelFormat(&pf);
    if (FAILED(encFrame->WriteSource(conv.Get(), nullptr))) return false;
    if (FAILED(encFrame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    std::vector<uint8_t> pngBytes;
    if (!ReadStreamToBytes(memStream.Get(), pngBytes)) return false;

    uint8_t header[22]{};
    header[2] = 1;  // type = ICO
    header[4] = 1;  // image count = 1
    header[6] = (outW >= 256) ? 0 : static_cast<uint8_t>(outW);
    header[7] = (outH >= 256) ? 0 : static_cast<uint8_t>(outH);
    header[10] = 1;  // planes LE
    header[12] = 32; // bpp LE
    uint32_t sz = static_cast<uint32_t>(pngBytes.size());
    uint32_t off = 22;
    std::copy_n(reinterpret_cast<const uint8_t*>(&sz), 4, header + 14);
    std::copy_n(reinterpret_cast<const uint8_t*>(&off), 4, header + 18);

    HANDLE hFile = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(hFile, header, sizeof(header), &wr, nullptr) &&
              WriteFile(hFile, pngBytes.data(), sz, &wr, nullptr);
    CloseHandle(hFile);
    if (!ok) DeleteFileW(dstPath.c_str());
    return ok != FALSE;
}

bool EncodeImageToJpegBytes(IWICImagingFactory* wic,
                            const std::wstring& srcPath,
                            std::vector<uint8_t>& outJpeg,
                            UINT& outW, UINT& outH) {
    outJpeg.clear();
    outW = outH = 0;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(srcPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;
    frame->GetSize(&outW, &outH);
    if (outW == 0 || outH == 0) return false;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) || !memStream) return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) || !encoder) return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> encFrame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&encFrame, &props)) || !encFrame) return false;
    if (props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var{};
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = 0.92f;
        props->Write(1, &opt, &var);
    }
    if (FAILED(encFrame->Initialize(props.Get()))) return false;
    encFrame->SetSize(outW, outH);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    encFrame->SetPixelFormat(&pf);
    if (FAILED(encFrame->WriteSource(conv.Get(), nullptr))) return false;
    if (FAILED(encFrame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;
    return ReadStreamToBytes(memStream.Get(), outJpeg);
}

bool ConvertImagesToPdf(IWICImagingFactory* wic,
                        const std::vector<std::wstring>& srcPaths,
                        const std::wstring& dstPath) {
    struct PdfPageImg {
        std::vector<uint8_t> jpeg;
        UINT w = 0;
        UINT h = 0;
    };
    std::vector<PdfPageImg> pages;
    pages.reserve(srcPaths.size());
    for (const auto& p : srcPaths) {
        PdfPageImg pg;
        if (EncodeImageToJpegBytes(wic, p, pg.jpeg, pg.w, pg.h)) {
            pages.push_back(std::move(pg));
        }
    }
    if (pages.empty()) return false;

    // PDF 1.4 layout:
    // obj 1: Catalog
    // obj 2: Pages
    // For each page i:
    //   base = 3 + i*3
    //   base+0: Page object
    //   base+1: Content stream
    //   base+2: Image XObject (DCTDecode)
    const int objCount = 2 + static_cast<int>(pages.size()) * 3;
    std::vector<size_t> offsets(static_cast<size_t>(objCount) + 1, 0);
    std::string pdf;
    pdf.reserve(64 * 1024);
    pdf += "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";

    auto beginObj = [&](int id) {
        offsets[static_cast<size_t>(id)] = pdf.size();
        pdf += std::to_string(id) + " 0 obj\n";
    };

    beginObj(1);
    pdf += "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

    beginObj(2);
    pdf += "<< /Type /Pages /Kids [";
    for (size_t i = 0; i < pages.size(); i++) {
        if (i > 0) pdf += " ";
        pdf += std::to_string(3 + i * 3) + " 0 R";
    }
    pdf += "] /Count " + std::to_string(pages.size()) + " >>\nendobj\n";

    for (size_t i = 0; i < pages.size(); i++) {
        const auto& pg = pages[i];
        int pageId = 3 + static_cast<int>(i) * 3;
        int contentId = pageId + 1;
        int imgId = pageId + 2;

        double ptW = std::min<double>(595.0, static_cast<double>(pg.w));
        double ptH = ptW * (static_cast<double>(pg.h) / static_cast<double>(pg.w));
        char numBuf[128]{};
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", ptW);
        std::string sW(numBuf);
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", ptH);
        std::string sH(numBuf);

        std::string content = "q\n" + sW + " 0 0 " + sH + " 0 0 cm\n/Im0 Do\nQ\n";

        beginObj(pageId);
        pdf += "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + sW + " " + sH + "]"
               " /Resources << /XObject << /Im0 " + std::to_string(imgId) + " 0 R >> >>"
               " /Contents " + std::to_string(contentId) + " 0 R >>\nendobj\n";

        beginObj(contentId);
        pdf += "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" +
               content + "endstream\nendobj\n";

        beginObj(imgId);
        pdf += "<< /Type /XObject /Subtype /Image /Width " + std::to_string(pg.w) +
               " /Height " + std::to_string(pg.h) +
               " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode"
               " /Length " + std::to_string(pg.jpeg.size()) + " >>\nstream\n";
        pdf.append(reinterpret_cast<const char*>(pg.jpeg.data()), pg.jpeg.size());
        pdf += "\nendstream\nendobj\n";
    }

    size_t xrefOff = pdf.size();
    pdf += "xref\n0 " + std::to_string(objCount + 1) + "\n";
    pdf += "0000000000 65535 f \n";
    for (int id = 1; id <= objCount; id++) {
        char entry[32]{};
        std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offsets[static_cast<size_t>(id)]);
        pdf += entry;
    }
    pdf += "trailer\n<< /Size " + std::to_string(objCount + 1) + " /Root 1 0 R >>\n";
    pdf += "startxref\n" + std::to_string(xrefOff) + "\n%%EOF\n";

    HANDLE hFile = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    size_t off = 0;
    bool ok = true;
    while (off < pdf.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(pdf.size() - off, 4u * 1024u * 1024u));
        if (!WriteFile(hFile, pdf.data() + off, chunk, &wr, nullptr) || wr == 0) {
            ok = false;
            break;
        }
        off += wr;
    }
    CloseHandle(hFile);
    if (!ok) DeleteFileW(dstPath.c_str());
    return ok;
}

std::string EscapeHtml(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out.push_back(c);
    }
    return out;
}

std::string FormatInlineMarkdown(const std::string& raw) {
    std::string esc = EscapeHtml(raw);
    std::string out;
    out.reserve(esc.size() + 16);
    bool inCode = false;
    bool inBold = false;
    for (size_t i = 0; i < esc.size(); i++) {
        if (esc[i] == '`') {
            out += inCode ? "</code>" : "<code>";
            inCode = !inCode;
        } else if (!inCode && esc[i] == '*' && i + 1 < esc.size() && esc[i + 1] == '*') {
            out += inBold ? "</strong>" : "<strong>";
            inBold = !inBold;
            i++;
        } else {
            out.push_back(esc[i]);
        }
    }
    if (inCode) out += "</code>";
    if (inBold) out += "</strong>";
    return out;
}

std::string ReadTextAsUtf8(const std::wstring& path) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return "";
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(hFile);
        return "";
    }
    std::string bytes(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD got = 0;
    if (!bytes.empty()) ReadFile(hFile, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(hFile);
    bytes.resize(got);

    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xEF &&
        static_cast<uint8_t>(bytes[1]) == 0xBB && static_cast<uint8_t>(bytes[2]) == 0xBF) {
        return bytes.substr(3);
    }
    if (bytes.size() >= 2 && static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xFE) {
        int wc = static_cast<int>((bytes.size() - 2) / 2);
        const wchar_t* wp = reinterpret_cast<const wchar_t*>(bytes.data() + 2);
        int u8 = WideCharToMultiByte(CP_UTF8, 0, wp, wc, nullptr, 0, nullptr, nullptr);
        std::string out(static_cast<size_t>(std::max(0, u8)), '\0');
        if (u8 > 0) WideCharToMultiByte(CP_UTF8, 0, wp, wc, out.data(), u8, nullptr, nullptr);
        return out;
    }
    return bytes;
}

bool ConvertDocToHtml(const std::wstring& srcPath, const std::wstring& dstPath) {
    std::string text = ReadTextAsUtf8(srcPath);
    std::wstring dir, stem, ext;
    SplitPathParts(srcPath, dir, stem, ext);
    int u8TitleLen = WideCharToMultiByte(CP_UTF8, 0, stem.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string titleUtf8(static_cast<size_t>(std::max(1, u8TitleLen - 1)), '\0');
    if (u8TitleLen > 1) {
        WideCharToMultiByte(CP_UTF8, 0, stem.c_str(), -1, titleUtf8.data(), u8TitleLen, nullptr, nullptr);
    }

    std::string html;
    html.reserve(text.size() + 1024);
    html += "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"UTF-8\">"
            "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
            "<title>" + EscapeHtml(titleUtf8) + "</title>"
            "<style>body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;"
            "max-width:860px;margin:40px auto;padding:0 24px;line-height:1.65;"
            "background:#11141a;color:#e6eaf2}h1,h2,h3{color:#fff;margin-top:1.4em}"
            "code{background:#222834;padding:2px 6px;border-radius:4px;font-family:Consolas,monospace}"
            "pre{background:#181c24;padding:14px;border-radius:8px;overflow:auto;border:1px solid #2b3242}"
            "pre code{background:none;padding:0}ul{padding-left:22px}</style></head><body>\n";

    bool isMd = (ext == L".md" || ext == L".markdown" || ext == L".MD");
    if (!isMd) {
        html += "<pre><code>" + EscapeHtml(text) + "</code></pre>\n";
    } else {
        bool inFence = false;
        bool inList = false;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t eol = text.find('\n', pos);
            std::string line = (eol == std::string::npos) ? text.substr(pos) : text.substr(pos, eol - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("```", 0) == 0) {
                if (inList) { html += "</ul>\n"; inList = false; }
                html += inFence ? "</code></pre>\n" : "<pre><code>";
                inFence = !inFence;
            } else if (inFence) {
                html += EscapeHtml(line) + "\n";
            } else if (line.rfind("### ", 0) == 0) {
                if (inList) { html += "</ul>\n"; inList = false; }
                html += "<h3>" + FormatInlineMarkdown(line.substr(4)) + "</h3>\n";
            } else if (line.rfind("## ", 0) == 0) {
                if (inList) { html += "</ul>\n"; inList = false; }
                html += "<h2>" + FormatInlineMarkdown(line.substr(3)) + "</h2>\n";
            } else if (line.rfind("# ", 0) == 0) {
                if (inList) { html += "</ul>\n"; inList = false; }
                html += "<h1>" + FormatInlineMarkdown(line.substr(2)) + "</h1>\n";
            } else if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) {
                if (!inList) { html += "<ul>\n"; inList = true; }
                html += "<li>" + FormatInlineMarkdown(line.substr(2)) + "</li>\n";
            } else if (line.empty()) {
                if (inList) { html += "</ul>\n"; inList = false; }
            } else {
                if (inList) { html += "</ul>\n"; inList = false; }
                html += "<p>" + FormatInlineMarkdown(line) + "</p>\n";
            }
            if (eol == std::string::npos) break;
            pos = eol + 1;
        }
        if (inList) html += "</ul>\n";
        if (inFence) html += "</code></pre>\n";
    }
    html += "</body></html>\n";

    HANDLE hFile = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(hFile, html.data(), static_cast<DWORD>(html.size()), &wr, nullptr);
    CloseHandle(hFile);
    return ok != FALSE;
}

void DeleteDirectoryRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring pat = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                DeleteDirectoryRecursive(p);
            } else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

bool ConvertArchive(HWND owner, const std::wstring& srcPath, ArchiveFormat fmt, std::wstring& outPath) {
    WCHAR tempBase[MAX_PATH]{};
    if (!GetTempPathW(ARRAYSIZE(tempBase), tempBase)) return false;
    std::wstring tmpDir = std::wstring(tempBase) + L"MacFinderConv_" + std::to_wstring(GetTickCount64());
    CreateDirectoryW(tmpDir.c_str(), nullptr);

    bool ok = false;
    if (ExtractArchiveToFolder(owner, srcPath, tmpDir, false)) {
        std::vector<std::wstring> topEntries;
        WIN32_FIND_DATAW fd{};
        std::wstring pat = tmpDir + L"\\*";
        HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                topEntries.push_back(tmpDir + L"\\" + fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (!topEntries.empty()) {
            std::wstring dir, stem, ext;
            SplitPathParts(srcPath, dir, stem, ext);
            ok = CompressToArchive(owner, topEntries, dir, fmt, &outPath);
        }
    }
    DeleteDirectoryRecursive(tmpDir);
    return ok;
}

bool RunFfmpegConversion(const std::wstring& ffmpegPath,
                         const std::wstring& srcPath,
                         const std::wstring& dstPath,
                         ConvertTarget target) {
    std::wstring args;
    switch (target) {
        case ConvertTarget::VidMp4:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -c:v libx264 -preset fast -crf 22 -c:a aac -b:a 192k \"" + dstPath + L"\"";
            break;
        case ConvertTarget::VidWebm:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -c:v libvpx-vp9 -crf 32 -b:v 0 -c:a libopus \"" + dstPath + L"\"";
            break;
        case ConvertTarget::VidGif:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -vf \"fps=15,scale=640:-1:flags=lanczos\" \"" + dstPath + L"\"";
            break;
        case ConvertTarget::AudMp3:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -vn -c:a libmp3lame -q:a 2 \"" + dstPath + L"\"";
            break;
        case ConvertTarget::AudWav:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -vn -c:a pcm_s16le \"" + dstPath + L"\"";
            break;
        case ConvertTarget::AudFlac:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -vn -c:a flac \"" + dstPath + L"\"";
            break;
        case ConvertTarget::AudM4a:
            args = L"-y -hide_banner -loglevel error -i \"" + srcPath +
                   L"\" -vn -c:a aac -b:a 192k \"" + dstPath + L"\"";
            break;
        default:
            return false;
    }

    std::wstring cmd = L"\"" + ffmpegPath + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) {
        DeleteFileW(dstPath.c_str());
        return false;
    }
    return true;
}

}  // namespace

bool IsFfmpegAvailable() {
    return !GetFfmpegPath().empty();
}

std::vector<ConvertOption> GetConvertOptionsForSelection(
    const std::vector<FinderItem>& sel,
    maci18n::UiLang lang) {
    std::vector<ConvertOption> opts;
    if (sel.empty()) return opts;

    bool allImg = true, allDoc = true, allVid = true, allAud = true, allArch = true;
    for (const auto& it : sel) {
        if (it.isDir || it.isDrive || it.isRecycleItem || it.isArchiveEntry || it.fullPath.empty()) {
            return opts;
        }
        std::wstring ext = LowerExt(it.fullPath);
        if (!IsConvImageExt(ext)) allImg = false;
        if (!IsDocTextExt(ext)) allDoc = false;
        if (!IsVideoExt(ext)) allVid = false;
        if (!IsAudioExt(ext)) allAud = false;
        if (!IsBrowsableArchiveExt(it.fullPath)) allArch = false;
    }

    const bool single = (sel.size() == 1);
    const std::wstring singleExt = single ? LowerExt(sel.front().fullPath) : L"";

    if (allImg) {
        if (!(single && singleExt == L".png"))
            opts.push_back({ConvertTarget::ImgPng, L"PNG (.png)", L'\uEB9F'});
        if (!(single && (singleExt == L".jpg" || singleExt == L".jpeg")))
            opts.push_back({ConvertTarget::ImgJpg, L"JPEG (.jpg)", L'\uEB9F'});
        if (!(single && singleExt == L".bmp"))
            opts.push_back({ConvertTarget::ImgBmp, L"BMP (.bmp)", L'\uEB9F'});
        if (!(single && (singleExt == L".tif" || singleExt == L".tiff")))
            opts.push_back({ConvertTarget::ImgTiff, L"TIFF (.tiff)", L'\uEB9F'});
        if (!(single && singleExt == L".ico"))
            opts.push_back({ConvertTarget::ImgIco, L"ICO (.ico)", L'\uEB9F'});
        opts.push_back({ConvertTarget::ImgPdf,
            single ? std::wstring(maci18n::Pick(lang, L"PDF (.pdf)", L"PDF (.pdf)", L"PDF (.pdf)"))
                   : std::wstring(maci18n::Pick(lang, L"Combine to PDF (.pdf)", L"Combiner en PDF (.pdf)", L"\u5408\u5e76\u4e3a PDF (.pdf)")),
            L'\uEA90'});
        return opts;
    }

    if (allDoc) {
        opts.push_back({ConvertTarget::DocHtml, L"HTML (.html)", L'\uE774'});
        return opts;
    }

    if (allArch && single) {
        if (singleExt != L".zip")
            opts.push_back({ConvertTarget::ArchZip, L"ZIP (.zip)", L'\uE7B8'});
        if (singleExt != L".7z")
            opts.push_back({ConvertTarget::Arch7z, L"7-Zip (.7z)", L'\uE7B8'});
        return opts;
    }

    if (IsFfmpegAvailable()) {
        if (allVid) {
            if (!(single && singleExt == L".mp4"))
                opts.push_back({ConvertTarget::VidMp4, L"MP4 (.mp4)", L'\uE714'});
            if (!(single && singleExt == L".webm"))
                opts.push_back({ConvertTarget::VidWebm, L"WebM (.webm)", L'\uE714'});
            opts.push_back({ConvertTarget::VidGif, L"GIF (.gif)", L'\uEB9F'});
            opts.push_back({ConvertTarget::AudMp3, maci18n::Pick(lang, L"Extract MP3 (.mp3)", L"Extraire en MP3 (.mp3)", L"\u63d0\u53d6\u4e3a MP3 (.mp3)"), L'\uE8D6'});
            opts.push_back({ConvertTarget::AudWav, maci18n::Pick(lang, L"Extract WAV (.wav)", L"Extraire en WAV (.wav)", L"\u63d0\u53d6\u4e3a WAV (.wav)"), L'\uE8D6'});
            return opts;
        }
        if (allAud) {
            if (!(single && singleExt == L".mp3"))
                opts.push_back({ConvertTarget::AudMp3, L"MP3 (.mp3)", L'\uE8D6'});
            if (!(single && singleExt == L".wav"))
                opts.push_back({ConvertTarget::AudWav, L"WAV (.wav)", L'\uE8D6'});
            if (!(single && singleExt == L".flac"))
                opts.push_back({ConvertTarget::AudFlac, L"FLAC (.flac)", L'\uE8D6'});
            if (!(single && singleExt == L".m4a"))
                opts.push_back({ConvertTarget::AudM4a, L"M4A (.m4a)", L'\uE8D6'});
            return opts;
        }
    }

    return opts;
}

bool ConvertFiles(HWND owner,
                  const std::vector<std::wstring>& srcPaths,
                  ConvertTarget target,
                  std::wstring& outFirstCreatedPath) {
    outFirstCreatedPath.clear();
    if (srcPaths.empty()) return false;

    if (target == ConvertTarget::ArchZip || target == ConvertTarget::Arch7z) {
        ArchiveFormat fmt = (target == ConvertTarget::ArchZip) ? ArchiveFormat::Zip : ArchiveFormat::SevenZip;
        bool any = false;
        for (const auto& src : srcPaths) {
            std::wstring out;
            if (ConvertArchive(owner, src, fmt, out)) {
                if (outFirstCreatedPath.empty()) outFirstCreatedPath = out;
                any = true;
            }
        }
        return any;
    }

    if (target == ConvertTarget::DocHtml) {
        bool any = false;
        for (const auto& src : srcPaths) {
            std::wstring dir, stem, ext;
            SplitPathParts(src, dir, stem, ext);
            std::wstring dst = MakeUniqueOutputPath(dir, stem, L".html");
            if (ConvertDocToHtml(src, dst)) {
                if (outFirstCreatedPath.empty()) outFirstCreatedPath = dst;
                any = true;
            }
        }
        return any;
    }

    if (target == ConvertTarget::VidMp4 || target == ConvertTarget::VidWebm ||
        target == ConvertTarget::VidGif || target == ConvertTarget::AudMp3 ||
        target == ConvertTarget::AudWav || target == ConvertTarget::AudFlac ||
        target == ConvertTarget::AudM4a) {
        std::wstring ff = GetFfmpegPath();
        if (ff.empty()) return false;
        std::wstring outExt;
        switch (target) {
            case ConvertTarget::VidMp4:  outExt = L".mp4"; break;
            case ConvertTarget::VidWebm: outExt = L".webm"; break;
            case ConvertTarget::VidGif:  outExt = L".gif"; break;
            case ConvertTarget::AudMp3:  outExt = L".mp3"; break;
            case ConvertTarget::AudWav:  outExt = L".wav"; break;
            case ConvertTarget::AudFlac: outExt = L".flac"; break;
            case ConvertTarget::AudM4a:  outExt = L".m4a"; break;
            default: break;
        }
        bool any = false;
        for (const auto& src : srcPaths) {
            std::wstring dir, stem, ext;
            SplitPathParts(src, dir, stem, ext);
            std::wstring dst = MakeUniqueOutputPath(dir, stem, outExt);
            if (RunFfmpegConversion(ff, src, dst, target)) {
                if (outFirstCreatedPath.empty()) outFirstCreatedPath = dst;
                any = true;
            }
        }
        return any;
    }

    // Native WIC image conversions + Image(s) -> PDF
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }

    if (target == ConvertTarget::ImgPdf) {
        std::wstring dir, stem, ext;
        SplitPathParts(srcPaths.front(), dir, stem, ext);
        std::wstring outStem = (srcPaths.size() > 1) ? (stem + L"_combined") : stem;
        std::wstring dst = MakeUniqueOutputPath(dir, outStem, L".pdf");
        if (ConvertImagesToPdf(wic.Get(), srcPaths, dst)) {
            outFirstCreatedPath = dst;
            return true;
        }
        return false;
    }

    bool any = false;
    for (const auto& src : srcPaths) {
        std::wstring dir, stem, ext;
        SplitPathParts(src, dir, stem, ext);
        bool ok = false;
        std::wstring dst;
        if (target == ConvertTarget::ImgPng) {
            dst = MakeUniqueOutputPath(dir, stem, L".png");
            ok = EncodeWicImage(wic.Get(), src, GUID_ContainerFormatPng, GUID_WICPixelFormat32bppBGRA, false, dst);
        } else if (target == ConvertTarget::ImgJpg) {
            dst = MakeUniqueOutputPath(dir, stem, L".jpg");
            ok = EncodeWicImage(wic.Get(), src, GUID_ContainerFormatJpeg, GUID_WICPixelFormat24bppBGR, true, dst);
        } else if (target == ConvertTarget::ImgBmp) {
            dst = MakeUniqueOutputPath(dir, stem, L".bmp");
            ok = EncodeWicImage(wic.Get(), src, GUID_ContainerFormatBmp, GUID_WICPixelFormat24bppBGR, false, dst);
        } else if (target == ConvertTarget::ImgTiff) {
            dst = MakeUniqueOutputPath(dir, stem, L".tiff");
            ok = EncodeWicImage(wic.Get(), src, GUID_ContainerFormatTiff, GUID_WICPixelFormat32bppBGRA, false, dst);
        } else if (target == ConvertTarget::ImgIco) {
            dst = MakeUniqueOutputPath(dir, stem, L".ico");
            ok = EncodeImageToIco(wic.Get(), src, dst);
        }
        if (ok) {
            if (outFirstCreatedPath.empty()) outFirstCreatedPath = dst;
            any = true;
        } else if (!dst.empty()) {
            DeleteFileW(dst.c_str());
        }
    }
    return any;
}

}  // namespace finder
