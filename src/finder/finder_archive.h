#pragma once

#include "finder_shell.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace finder {

inline constexpr PCWSTR kArchiveUriPrefix = L"finder-archive://";

enum class ArchiveFormat {
    Zip,
    SevenZip,
    Rar,
    TarZst,
};

using ArchiveProgressFn = std::function<void(size_t done, size_t total, const std::wstring& currentName)>;

// Returns true if WinRAR (Rar.exe or WinRAR.exe) is installed for creating .rar archives.
// Note: browsing and extracting .rar archives works built-in without WinRAR.
bool IsRarCreationAvailable();

struct ArchiveEntry {
    std::wstring innerPath;  // normalized with forward slashes, no leading './' or '/'
    uint64_t sizeBytes = 0;
    FILETIME modifiedTime{};
    bool isDir = false;
};

bool IsBrowsableArchiveExt(const std::wstring& nameOrPath);
bool IsArchiveUri(const std::wstring& path);
std::wstring MakeArchiveUri(const std::wstring& archivePath, const std::wstring& innerDir);
bool ParseArchiveUri(const std::wstring& uri, std::wstring& outArchivePath, std::wstring& outInnerDir);
std::wstring GetParentArchiveUri(const std::wstring& uri);

// Lists all entries in an archive (native ZIP64 reader for .zip, Unicode-safe bsdtar for other formats).
bool ListArchiveEntries(const std::wstring& archivePath, std::vector<ArchiveEntry>& outEntries);

// Enumerates immediate child folders/files inside an archive virtual directory URI.
bool EnumerateArchiveDirectory(const std::wstring& archiveUri, std::vector<FinderItem>& outItems);

// Extracts one archive member into %TEMP%\MacFinderArchive\<hash>\ and returns the local file path.
bool ExtractArchiveEntryToTemp(const std::wstring& archivePath,
                               const std::wstring& innerPath,
                               std::wstring& outLocalPath);

// Extracts the whole archive into destDir (optionally creating a subfolder named after the archive).
// If owner is nullptr, no MessageBoxW is shown and errors are written to *outError.
bool ExtractArchiveToFolder(HWND owner,
                            const std::wstring& archivePath,
                            const std::wstring& destDir,
                            bool createSubfolder = true,
                            ArchiveProgressFn progress = nullptr,
                            std::wstring* outError = nullptr);

// Extracts specific inner paths from an archive into destDir.
// If owner is nullptr, no MessageBoxW is shown and errors are written to *outError.
bool ExtractArchiveMembers(HWND owner,
                           const std::wstring& archivePath,
                           const std::vector<std::wstring>& innerPaths,
                           const std::wstring& destDir,
                           ArchiveProgressFn progress = nullptr,
                           std::wstring* outError = nullptr);

// Compresses selected paths into a .zip (native ZIP64 engine), .7z, .rar, or .tar.zst archive.
// If owner is nullptr, no MessageBoxW is shown and errors are written to *outError.
bool CompressToArchive(HWND owner,
                       const std::vector<std::wstring>& paths,
                       const std::wstring& destDir,
                       ArchiveFormat format,
                       std::wstring* outArchivePath = nullptr,
                       ArchiveProgressFn progress = nullptr,
                       std::wstring* outError = nullptr);

}  // namespace finder
