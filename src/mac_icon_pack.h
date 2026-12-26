#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace macui {

struct IconPackSettings {
    bool finderEnabled = false;
    bool desktopEnabled = false;
    bool folderAccentTint = false;
    uint32_t effectiveAccentRgb = 0x0A84FF;
};

// Reads icon pack settings from theme_gradient.ini (works in both Finder and Shell without extra deps).
IconPackSettings LoadIconPackSettings();

// Returns %APPDATA%\MacIslandDock\icons (creates category subfolders if ensureSubdirs is true).
std::wstring GetCustomIconsDir(bool ensureSubdirs = false);

// Creates custom icon subfolders and opens %APPDATA%\MacIslandDock\icons in MacFinder / Explorer.
void OpenCustomIconsFolder();

// Finds the best icon file for (category, name) in priority order:
//   1. %APPDATA%\MacIslandDock\icons\<category>\<name>.{png,ico}
//   2. %APPDATA%\MacIslandDock\icons\<name>.{png,ico}
//   3. <exeDir>\icons\macos\<category>\<name>.png
//   4. <exeDir>\..\assets\icons\macos\<category>\<name>.png
std::wstring FindPackIconFile(const std::wstring& category, const std::wstring& name);

// Variant that checks apps-dark overrides/bundled pack first when darkMode is true.
std::wstring FindPackIconFileThemed(const std::wstring& category,
                                    const std::wstring& name,
                                    bool darkMode);

// O(1) smart key resolvers
std::wstring ResolveFolderIconKey(const std::wstring& fullPath);
std::wstring ResolveFileIconKey(const std::wstring& fileNameOrPath);
std::wstring ResolveAppIconKey(const std::wstring& exeNameOrTarget,
                               const std::wstring& displayName = L"");

// Decodes a PNG/ICO icon via WIC into 32-bit premultiplied BGRA (sized to targetPx x targetPx).
// If applyFolderTint is true, shifts blue/cyan folder hues to match accentRgb (macOS Tahoe style).
bool LoadIconPackBgra(const std::wstring& filePath,
                      int targetPx,
                      bool applyFolderTint,
                      uint32_t accentRgb,
                      std::vector<uint8_t>& outBgra,
                      int& outW,
                      int& outH);

// Builds a 32-bit ARGB HICON from premultiplied BGRA pixels (caller must DestroyIcon).
HICON CreateHiconFromPbgra(const uint8_t* pbgra, int w, int h);

}  // namespace macui
