#pragma once

#include <windows.h>

#include <string>
#include <vector>

// Dock, theme and pin settings as text lines, for the Island's export / import.
// An imported file is untrusted: known keys only, checked ranges, pins without
// arguments that point at installed programs. Nothing is run by importing.
//   D<key>=<number>   T<theme key>=<value>   P<name>\t<target>
// i/s lines are the island's own (checked by the island).
namespace cfgshare {

constexpr wchar_t kHeader[] = L"IslandShell shared settings 1";
constexpr size_t kMaxChars = 256 * 1024;

struct Pin {
    std::wstring name, target;  // target with %VAR% forms
};

struct Config {
    std::vector<std::pair<std::wstring, int>> dock;
    std::string theme;  // theme_gradient.ini lines
    std::vector<Pin> pins;
    std::wstring island;  // "i..."/"s..." lines, passed through
    int skipped = 0;      // unknown keys or unusable pins left out
};

bool IsShared(const std::wstring& text);
// False (and `out` untouched) if the text isn't a well-formed shared file.
bool Parse(const std::wstring& text, Config& out);
std::wstring Serialize(const Config& config);  // without the header

// The pin's target as written to a file, or empty if it stays private.
std::wstring ShareableTarget(const std::wstring& target);
bool ValidPinTarget(const std::wstring& target);

// This PC's dock and theme settings and pins.
Config Capture();
// Writes them (live: the theme is broadcast, the dock reloads).
void Apply(const Config& config);

// The dock's pins, kept here for Capture; imported ones wait for the dock.
void SetCurrentPins(std::vector<Pin> pins);
std::vector<Pin> TakeImportedPins();

}  // namespace cfgshare
