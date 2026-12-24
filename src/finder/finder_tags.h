#pragma once

#include "../mac_i18n.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace finder {

inline constexpr uint8_t kTagNone = 0;
inline constexpr uint8_t kTagRed = 1;
inline constexpr uint8_t kTagOrange = 2;
inline constexpr uint8_t kTagYellow = 3;
inline constexpr uint8_t kTagGreen = 4;
inline constexpr uint8_t kTagBlue = 5;
inline constexpr uint8_t kTagPurple = 6;
inline constexpr uint8_t kTagGray = 7;
inline constexpr uint8_t kTagCount = 7;

uint8_t GetFileTag(const std::wstring& fullPath);
void SetFileTag(const std::wstring& fullPath, uint8_t tagId);
void SetFilesTag(const std::vector<std::wstring>& paths, uint8_t tagId);
void RenameFileTagPath(const std::wstring& oldPath, const std::wstring& newPath);

uint32_t GetTagColorRgb(uint8_t tagId);
COLORREF GetTagColorRef(uint8_t tagId);
PCWSTR GetTagLabel(uint8_t tagId, maci18n::UiLang lang);

// Parses a tag filter token (lowercase). Returns:
//   -1 for any tagged file ("any", "all", "*", "tout", "全部")
//   1..7 for matching color tag name (EN/FR/ZH)
//    0 if unrecognized
int ParseTagFilterToken(const std::wstring& tokenLower);

}  // namespace finder
