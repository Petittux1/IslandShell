#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace shellact {

bool CanPasteShortcutFromClipboard(HWND owner);
bool CreateShortcutsInDirectory(const std::vector<std::wstring>& srcPaths, const std::wstring& destDir);
bool PasteShortcutsFromClipboard(HWND owner, const std::wstring& destDir);

bool IsXiaomiShareAvailable();
bool InvokeXiaomiShareAsync(const std::vector<std::wstring>& paths);

bool IsMicrosoftDefenderScanAvailable();
bool InvokeMicrosoftDefenderScanAsync(const std::vector<std::wstring>& paths);

bool ResolveXiaomiShareClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut = nullptr);
bool ResolveDefenderClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut = nullptr);
bool QueryDefenderMenuTextForTest(const std::wstring& path, std::wstring& outText);

}  // namespace shellact
