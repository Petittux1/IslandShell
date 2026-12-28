#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace finder {

enum class PrintFileKind : uint8_t {
    Unsupported = 0,
    Image,      // WIC-decodable image (.png, .jpg, .jpeg, .bmp, .gif, .tif, .tiff, .webp, .jfif, .ico, .heic, .heif)
    Pdf,        // .pdf via Windows.Data.Pdf
    Text,       // plain text / markdown / code / config / csv / json / xml
    ShellVerb,  // registered Windows "printto" or "print" shell verb (.docx, .xlsx, .pptx, .rtf, .odt, etc.)
};

PrintFileKind ClassifyPrintableFile(const std::wstring& fullPath);
bool CanPrintSelection(const std::vector<std::wstring>& paths);

// Parses "1-3, 5, 7-9" into sorted unique 1-based page numbers within [1, maxPage].
// Returns false on empty input, malformed syntax, reversed range, or out-of-bounds page.
bool ParsePageRangeSpec(const std::wstring& spec, int maxPage, std::vector<int>& outPages);

// Opens the Native Print Preview & Settings Dialog modally over `owner`.
// If user clicks Print, dispatches the actual print job on a background thread and posts
// `notifyMsg` to `owner` (wParam = 1 on success / 0 on failure / 2 on cancel,
// lParam = new std::wstring* status text, caller frees).
// Returns true if user confirmed Print, false if canceled.
bool ShowNativePrintDialog(HWND owner,
                           const std::vector<std::wstring>& paths,
                           UINT notifyMsg = 0);

}  // namespace finder
