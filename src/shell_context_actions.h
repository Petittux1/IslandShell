#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace shellact {

bool CanPasteShortcutFromClipboard(HWND owner);
bool CreateShortcutsInDirectory(const std::vector<std::wstring>& srcPaths, const std::wstring& destDir);
bool PasteShortcutsFromClipboard(HWND owner, const std::wstring& destDir);

bool IsContextMenuXiaomiShareEnabled();
bool IsXiaomiShareAvailable();
bool InvokeXiaomiShareAsync(const std::vector<std::wstring>& paths);

bool IsMicrosoftDefenderScanAvailable();
bool InvokeMicrosoftDefenderScanAsync(const std::vector<std::wstring>& paths);

UINT GetWallpaperChangedMessage();
bool IsWallpaperImageFile(const std::wstring& path);
bool SetDesktopWallpaper(const std::wstring& imagePath);
bool SetDesktopWallpaperAsync(const std::wstring& imagePath);

bool IsTrimmableVideoFile(const std::wstring& path);
bool LaunchVideoEditorForPath(const std::wstring& path);

bool ResolveXiaomiShareClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut = nullptr);
bool ResolveDefenderClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut = nullptr);
bool QueryDefenderMenuTextForTest(const std::wstring& path, std::wstring& outText);

}  // namespace shellact
