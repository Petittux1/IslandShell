#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace finder {

// Returns true if pathOrName ends with ".pdf" (case-insensitive).
bool IsPdfExt(const std::wstring& pathOrName);

// Queries the total page count of a PDF via Windows.Data.Pdf.
// Safe to call from STA, MTA, or uninitialized threads.
bool QueryPdfPageCount(const std::wstring& fullPath, int& outPageCount);

// Renders multiple PDF pages while loading PdfDocument ONCE on an MTA worker thread.
// Calls onPage(pageIndex, pageCount, bgraPixels, w, h) for each requested 0-based page index.
// Returning false from onPage stops early and returns false.
bool RenderPdfPagesBatch(
    const std::wstring& fullPath,
    const std::vector<uint32_t>& pageIndices,
    int maxEdgePx,
    const std::function<bool(uint32_t pageIdx, int pageCount,
                             const std::vector<uint8_t>& bgra, int w, int h)>& onPage);

// Renders a PDF page via native Windows 11 Windows.Data.Pdf into top-down 32-bit
// premultiplied BGRA pixels. Safe to call from STA, MTA, or uninitialized threads
// (automatically hops to a short MTA worker thread if invoked on STA).
bool RenderPdfPageBgra(const std::wstring& fullPath,
                       int maxEdgePx,
                       std::vector<uint8_t>& outBgra,
                       int& outW,
                       int& outH,
                       int& outPageCount,
                       uint32_t pageIndex = 0);

// Convenience wrapper returning a top-down 32-bit DIB HBITMAP for thumbnail caches.
HBITMAP RenderPdfPageHBitmap(const std::wstring& fullPath,
                             int maxEdgePx,
                             int* outPageCount = nullptr,
                             uint32_t pageIndex = 0);

}  // namespace finder
