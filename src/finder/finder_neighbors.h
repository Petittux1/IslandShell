#pragma once

#include <string>

namespace finder {

// Returns true if the file's default 'open' ProgID is a modern UWP/AppX Photos or
// Media Player app that supports WinRT NeighboringFilesQuery Previous/Next browsing.
bool ShouldUseNeighborsLauncher(const std::wstring& filePath);

// Launches a media file with NeighboringFilesQuery on a detached MTA thread so
// Windows Photos / Media Player enables Previous/Next arrows across the folder.
// Returns true if the async launch was scheduled (falls back internally to
// ShellExecuteExW if WinRT fails), or false if caller should open normally.
bool TryOpenMediaWithNeighbors(const std::wstring& filePath);

}  // namespace finder
