#pragma once

#include <windows.h>

#include <string>

namespace finder {

struct DriveCapabilities {
    WCHAR letter = 0;
    std::wstring root;          // "X:\\"
    UINT driveType = DRIVE_UNKNOWN;
    bool isSystemDrive = false;
    bool isNetwork = false;
    bool isOptical = false;
    bool isRemovable = false;
    bool isUsbOrExternal = false;
    bool canEject = false;
    bool canFormat = false;
    bool canRename = false;
    std::wstring volumeLabel;
    std::wstring fileSystem;
};

bool NormalizeDriveRoot(const std::wstring& path, std::wstring& outRoot, WCHAR& outLetter);
DriveCapabilities QueryDriveCapabilities(const std::wstring& driveRoot);

// Synchronous worker-friendly eject. Returns true on success; populates outMessage with localized feedback.
bool EjectDriveSync(const std::wstring& driveRoot, std::wstring& outMessage);

// Launches native Windows Format dialog (SHFormatDrive). Must be called from a worker thread
// (passes nullptr hwnd so Finder stays responsive), with automatic elevated `--format-drive X` fallback
// if SHFormatDrive returns SHFMT_ERROR while non-elevated.
// Returns true if format completed or dialog was canceled cleanly.
bool FormatDriveSync(const std::wstring& driveRoot, std::wstring& outError);

// Shows dark-themed modal dialog to edit the volume label and applies via SetVolumeLabelW
// (with automatic UAC `--rename-drive` fallback on ERROR_ACCESS_DENIED).
bool ShowRenameDriveDialog(HWND owner, const std::wstring& driveRoot, std::wstring& outError);

// CLI subcommands (for UAC elevation helpers invoked by main_finder.cpp):
int RunElevatedFormatDriveCli(const std::wstring& driveArg);
int RunElevatedRenameDriveCli(const std::wstring& driveArg, const std::wstring& newLabel);

}  // namespace finder
