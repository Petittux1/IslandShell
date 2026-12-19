#pragma once

#include "finder_shell.h"

#include <cstdint>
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

// Returns true if WinRAR (Rar.exe or WinRAR.exe) is installed for creating .rar archives.
// Note: browsing and extracting .rar archives works built-in without WinRAR.
bool IsRarCreationAvailable();

struct ArchiveEntry {
    std::wstring innerPath;  // normalized with forward slashes, no leading './' or '/'
    uint64_t sizeBytes = 0;
    bool isDir = false;
};

bool IsBrowsableArchiveExt(const std::wstring& nameOrPath);
bool IsArchiveUri(const std::wstring& path);
std::wstring MakeArchiveUri(const std::wstring& archivePath, const std::wstring& innerDir);
bool ParseArchiveUri(const std::wstring& uri, std::wstring& outArchivePath, std::wstring& outInnerDir);
std::wstring GetParentArchiveUri(const std::wstring& uri);

// Lists all entries in an archive using Windows' built-in bsdtar/libarchive (cached per file+size+mtime).
bool ListArchiveEntries(const std::wstring& archivePath, std::vector<ArchiveEntry>& outEntries);

// Enumerates immediate child folders/files inside an archive virtual directory URI.
bool EnumerateArchiveDirectory(const std::wstring& archiveUri, std::vector<FinderItem>& outItems);

// Extracts one archive member into %TEMP%\MacFinderArchive\<hash>\ and returns the local file path.
bool ExtractArchiveEntryToTemp(const std::wstring& archivePath,
                               const std::wstring& innerPath,
                               std::wstring& outLocalPath);

// Extracts the whole archive into destDir (optionally creating a subfolder named after the archive).
bool ExtractArchiveToFolder(HWND owner,
                            const std::wstring& archivePath,
                            const std::wstring& destDir,
                            bool createSubfolder = true);

// Extracts specific inner paths from an archive into destDir.
bool ExtractArchiveMembers(HWND owner,
                           const std::wstring& archivePath,
                           const std::vector<std::wstring>& innerPaths,
                           const std::wstring& destDir);

// Compresses selected paths into a .zip, .7z, or .tar.zst archive using built-in bsdtar/libarchive.
bool CompressToArchive(HWND owner,
                       const std::vector<std::wstring>& paths,
                       const std::wstring& destDir,
                       ArchiveFormat format,
                       std::wstring* outArchivePath = nullptr);

}  // namespace finder
