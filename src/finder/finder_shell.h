#pragma once

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace finder {

inline constexpr PCWSTR kPathThisPc = L"finder://thispc";
inline constexpr PCWSTR kPathRecycleBin = L"finder://recyclebin";
inline constexpr UINT WM_APP_DIR_CHANGED = WM_APP + 310;

class UniquePidl {
public:
    UniquePidl() = default;
    explicit UniquePidl(LPITEMIDLIST p) : m_ptr(p) {}
    ~UniquePidl() { Reset(); }

    UniquePidl(const UniquePidl& other) {
        if (other.m_ptr) m_ptr = ILClone(other.m_ptr);
    }
    UniquePidl& operator=(const UniquePidl& other) {
        if (this != &other) {
            Reset();
            if (other.m_ptr) m_ptr = ILClone(other.m_ptr);
        }
        return *this;
    }
    UniquePidl(UniquePidl&& other) noexcept : m_ptr(other.m_ptr) {
        other.m_ptr = nullptr;
    }
    UniquePidl& operator=(UniquePidl&& other) noexcept {
        if (this != &other) {
            Reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }

    void Reset(LPITEMIDLIST p = nullptr) {
        if (m_ptr) {
            CoTaskMemFree(m_ptr);
        }
        m_ptr = p;
    }

    LPITEMIDLIST* OutParam() {
        Reset();
        return &m_ptr;
    }

    LPITEMIDLIST Get() const { return m_ptr; }
    bool Valid() const { return m_ptr != nullptr; }

private:
    LPITEMIDLIST m_ptr = nullptr;
};

enum class CloudSyncState : uint8_t {
    None = 0,
    CloudOnly = 1,
    Synced = 2,
};

struct FinderItem {
    std::wstring name;
    std::wstring fullPath;
    std::wstring typeLabel;
    std::wstring extraColumn;
    uint64_t sizeBytes = 0;
    uint64_t freeBytes = 0;
    FILETIME modifiedTime{};
    bool isDir = false;
    bool isHidden = false;
    bool isDrive = false;
    bool isRecycleItem = false;
    bool isArchiveEntry = false;
    bool isSearchResult = false;
    bool folderSizeComputed = false;
    bool isPreviewable = false;
    bool needsAsyncIcon = false;
    CloudSyncState cloudState = CloudSyncState::None;
    int iconIndex = -1;
    int gridImageIndex = -1;
    UniquePidl recyclePidl;
};

struct DriveInfo {
    std::wstring root;
    std::wstring displayName;
    std::wstring typeLabel;
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
    int iconIndex = -1;
};

struct SidebarPlace {
    std::wstring label;
    std::wstring targetPath;
    WCHAR iconGlyph = L'\uE8B7';
};

bool IsVirtualThisPc(const std::wstring& path);
bool IsVirtualRecycleBin(const std::wstring& path);
bool IsRealDirectoryPath(const std::wstring& path);
bool IsPreviewableMediaExt(const std::wstring& nameOrPath);
bool IsImageExt(const std::wstring& nameOrPath);
bool IsExecutableExt(const std::wstring& nameOrPath);
bool IsArchiveExt(const std::wstring& nameOrPath);

std::vector<SidebarPlace> GetSidebarPlaces();
std::vector<SidebarPlace> GetCloudSidebarPlaces();
std::vector<std::wstring> GetRecentFilePaths(int maxCount = 6);
std::wstring GetParentNavigationPath(const std::wstring& path);
std::wstring NormalizeDirectoryPath(const std::wstring& path);
std::wstring ResolveNavigationPath(const std::wstring& raw);

bool EnumerateDirectory(const std::wstring& path, bool showHidden, std::vector<FinderItem>& out);
bool EnumerateThisPc(std::vector<FinderItem>& itemsOut, std::vector<DriveInfo>& drivesOut);
bool EnumerateRecycleBin(std::vector<FinderItem>& out);

// Thumbnail & preview helpers (call from worker thread with COM initialized)
bool IsFileCurrentlyBeingWritten(const std::wstring& fullPath);
int FetchExactSystemIconIndex(const std::wstring& fullPath, bool isDir);
HBITMAP LoadShellThumbnailHBitmap(const std::wstring& fullPath, int targetPx);
bool QueryImageDimensions(const std::wstring& fullPath, int& widthOut, int& heightOut);
HBITMAP ComposeThumbnailTile(HBITMAP srcBmp, int tileSize);
HBITMAP ComposeIconTile(HIMAGELIST sysIcons, HIMAGELIST fallbackIcons, int sysIconIdx, int tileSize);
std::vector<uint8_t> ExtractBgraPixels(HBITMAP hBmp, int& wOut, int& hOut);

bool ShowNativeShellContextMenu(
    HWND owner,
    const std::wstring& currentDir,
    const std::vector<FinderItem>& selectedItems,
    POINT screenPt,
    bool* commandInvokedOut = nullptr,
    bool* renameRequestedOut = nullptr,
    bool* compressRequestedOut = nullptr);

bool TestNativeShellContextMenu(const std::wstring& fullPath);

bool OpenItemDefault(HWND owner, const FinderItem& item);
bool OpenItemAsAdmin(const std::wstring& fullPath);
bool OpenWithDialog(const std::wstring& fullPath);
void ShowInStockExplorerSelect(const std::wstring& fullPath);
bool ShowItemProperties(HWND owner, const std::wstring& fullPath);
bool CopyPathsAsTextToClipboard(HWND owner, const std::vector<std::wstring>& paths);
bool ExtractArchiveHere(HWND owner, const std::wstring& archivePath, const std::wstring& destDir);
bool InvokeRecycleBinVerb(HWND owner, const std::vector<FinderItem>& items, PCSTR verb);

bool SetClipboardFiles(HWND owner, const std::vector<std::wstring>& paths, bool isCut);
bool HasClipboardFiles();
bool HasPasteableClipboardContent();
bool PasteClipboardFiles(HWND owner, const std::wstring& destDir);
bool PasteClipboardAsFile(HWND owner, const std::wstring& destDir, std::wstring& outCreatedPath);
bool DeleteFiles(HWND owner, const std::vector<std::wstring>& paths, bool permanent);
bool RenameFileOrFolder(HWND owner, const std::wstring& fullPath, const std::wstring& newName);
bool CopyFilesToFolder(HWND owner, const std::vector<std::wstring>& srcPaths, const std::wstring& destDir, bool move);
bool CompressToZip(HWND owner, const std::vector<std::wstring>& paths, const std::wstring& destDir);
bool StartFileDragAndDrop(HWND owner, const std::vector<std::wstring>& paths);
bool EmptyRecycleBin(HWND owner);

std::wstring CreateNewFolder(const std::wstring& dir);
std::wstring CreateNewTextFile(const std::wstring& dir);

struct ShellNewEntry {
    std::wstring ext;
    std::wstring label;
    std::wstring templatePath;
    std::vector<uint8_t> data;
    bool isZip = false;
};

const std::vector<ShellNewEntry>& GetShellNewEntries();
std::wstring CreateNewFromShellNew(const std::wstring& dir, const ShellNewEntry& entry);
std::wstring CreateNewShortcutDialog(HWND owner, const std::wstring& dir);

void OpenPathInTerminal(const std::wstring& dir);
void OpenInStockExplorer(const std::wstring& dir);

class DirWatcher {
public:
    DirWatcher() = default;
    ~DirWatcher();

    DirWatcher(const DirWatcher&) = delete;
    DirWatcher& operator=(const DirWatcher&) = delete;

    void Watch(HWND notifyWnd, const std::wstring& dirPath);
    void Stop();

private:
    std::wstring m_watchedDir;
    HWND m_notifyWnd = nullptr;
    HANDLE m_stopEvent = nullptr;
    std::thread m_thread;
};

}  // namespace finder
