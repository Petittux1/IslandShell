#pragma once

#include <windows.h>
#include <string>

namespace finder {

struct DefaultFmRegistryTarget {
    HKEY root = HKEY_CURRENT_USER;
    std::wstring classesPrefix = L"Software\\Classes";
    std::wstring backupSubkey = L"Software\\MacIslandDock\\DefaultFmBackup";
    bool notifyShell = true;
};

// Registers MacFinder as the per-user default folder handler under
// <classesPrefix>\Folder\shell\open\command with DelegateExecute = "".
// Backs up any pre-existing values so UnregisterDefaultFileManager restores cleanly.
bool RegisterDefaultFileManager(const std::wstring& finderExePath,
                                const DefaultFmRegistryTarget& target = {});

// Restores any backed-up Folder\shell\open\command values or removes the key we created.
bool UnregisterDefaultFileManager(const DefaultFmRegistryTarget& target = {});

// Returns true if <classesPrefix>\Folder\shell\open\command currently points to MacFinder.
bool IsDefaultFileManagerRegistered(const DefaultFmRegistryTarget& target = {});

// Returns true if the shell/CLSID launch arg should be forwarded to stock explorer.exe.
bool ShouldForwardVirtualArgToExplorer(const std::wstring& arg);

}  // namespace finder
