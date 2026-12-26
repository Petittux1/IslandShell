#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace finder {

// Returns true if pathOrName ends with ".pdf" (case-insensitive).
bool IsPdfExt(const std::wstring& pathOrName);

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
