#pragma once

#include "finder_shell.h"
#include "../mac_i18n.h"

#include <windows.h>

#include <string>
#include <vector>

namespace finder {

enum class ConvertTarget {
    ImgPng,
    ImgJpg,
    ImgBmp,
    ImgTiff,
    ImgIco,
    ImgPdf,
    DocHtml,
    ArchZip,
    Arch7z,
    VidMp4,
    VidWebm,
    VidGif,
    AudMp3,
    AudWav,
    AudFlac,
    AudM4a,
};

struct ConvertOption {
    ConvertTarget target;
    std::wstring label;
    WCHAR iconGlyph = L'\uE8AB';
};

bool IsFfmpegAvailable();

std::vector<ConvertOption> GetConvertOptionsForSelection(
    const std::vector<FinderItem>& sel,
    maci18n::UiLang lang);

// Converts selected files without overwriting existing outputs.
// Returns true if at least one output file was created.
bool ConvertFiles(HWND owner,
                  const std::vector<std::wstring>& srcPaths,
                  ConvertTarget target,
                  std::wstring& outFirstCreatedPath);

}  // namespace finder
