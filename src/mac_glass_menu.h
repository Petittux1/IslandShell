#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace macui {

struct GlassMenuItem {
    int id = 0;
    std::wstring label;
    std::wstring shortcut;
    bool isSeparator = false;
    bool enabled = true;
    bool checked = false;
    bool isDefault = false;
    bool isDanger = false;
    std::vector<GlassMenuItem> children;
    WCHAR iconGlyph = 0;       // Optional Segoe Fluent Icons / MDL2 glyph rendered in the left gutter
    uint32_t dotColorRgb = 0;  // Optional 0xRRGGBB color dot (non-zero draws a crisp filled circle in gutter)
};

// Updates the hover highlight accent color used by glass popup menus (0xRRGGBB).
void SetGlassMenuAccentColor(uint32_t rgb);

// Shows a dark Liquid Glass popup menu synchronously at screenPt.
// Returns the chosen item's id (> 0), or 0 if dismissed without selection.
int ShowMacGlassMenu(HWND owner, POINT screenPt, const std::vector<GlassMenuItem>& items);

}  // namespace macui
