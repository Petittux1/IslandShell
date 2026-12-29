#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace macsnip {

enum class CaptureMode : int {
    Screenshot = 0,
    Video = 1,
};

enum class CaptureShape : int {
    Region = 0,
    Window = 1,
    Fullscreen = 2,
};

struct SnipSettings {
    CaptureMode mode = CaptureMode::Screenshot;
    CaptureShape shape = CaptureShape::Region;
    int fps = 60;  // strictly one of {30, 50, 60, 120}
    bool audioEnabled = true;
    bool micEnabled = false;
    std::wstring micDeviceId;  // empty = system default microphone
    bool showCursor = true;
};

struct CapturedBitmap {
    int originX = 0;
    int originY = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;  // top-down 32bpp BGRA, opaque alpha
};

struct WindowTargetInfo {
    HWND hwnd = nullptr;
    RECT bounds{};
    std::wstring title;
};

int NormalizeSnipFps(int fps);
SnipSettings LoadSnipSettings();
void SaveSnipSettings(const SnipSettings& s);

bool CaptureVirtualScreen(CapturedBitmap& out);
bool CropBitmap(const CapturedBitmap& full, const RECT& screenRect, CapturedBitmap& out);
bool SaveBitmapAsPng(const CapturedBitmap& bmp, const std::wstring& path);
bool CopyBitmapToClipboard(HWND owner, const CapturedBitmap& bmp);
bool CopyFilePathToClipboard(HWND owner, const std::wstring& path);

std::wstring MakeDefaultScreenshotPath();
std::wstring MakeDefaultVideoPath();
std::wstring FormatTimestampMmSs(uint64_t ms);
std::wstring FormatFileSizeLabel(uint64_t bytes);

std::vector<WindowTargetInfo> EnumCaptureWindows(const std::vector<HWND>& excludeHwnds);
void OpenInMacFinder(const std::wstring& filePath);
void LaunchDefaultViewer(const std::wstring& filePath);

}  // namespace macsnip
