#include "finder_neighbors.h"
#include "finder_shell.h"

#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <cwctype>
#include <string>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Search.h>
#include <winrt/Windows.System.h>

namespace finder {
namespace {

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring GetExtLower(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLowerW(path.substr(dot));
}

bool IsNeighborableMediaExt(const std::wstring& path) {
    std::wstring ext = GetExtLower(path);
    if (ext == L".pdf" || ext == L".ico") return false;
    return IsPreviewableMediaExt(path);
}

std::wstring ParentDirOf(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return L"";
    if (sep == 2 && path.size() > 1 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, sep);
}

void ShellOpenFallback(const std::wstring& path) {
    std::wstring dir = ParentDirOf(path);
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_HMONITOR;
    sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    sei.lpVerb = L"open";
    sei.lpFile = path.c_str();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

}  // namespace

bool ShouldUseNeighborsLauncher(const std::wstring& filePath) {
    if (filePath.empty() || !IsNeighborableMediaExt(filePath)) return false;
    std::wstring ext = GetExtLower(filePath);
    if (ext.empty()) return false;

    WCHAR progId[256]{};
    DWORD len = ARRAYSIZE(progId);
    HRESULT hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_PROGID, ext.c_str(),
                                   L"open", progId, &len);
    if (FAILED(hr) || !progId[0]) return false;

    std::wstring id(progId);
    std::wstring idLow = ToLowerW(id);
    return idLow.rfind(L"appx", 0) == 0 ||
           idLow.find(L"photos") != std::wstring::npos ||
           idLow.find(L"mediaplayer") != std::wstring::npos ||
           idLow.find(L"zunevideo") != std::wstring::npos ||
           idLow.find(L"zunemusic") != std::wstring::npos;
}

bool TryOpenMediaWithNeighbors(const std::wstring& filePath) {
    if (!ShouldUseNeighborsLauncher(filePath)) return false;
    std::wstring path = filePath;
    std::wstring parent = ParentDirOf(path);
    if (parent.empty()) return false;

    std::thread([path, parent]() {
        bool launched = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto file = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(path).get();
            auto folder = winrt::Windows::Storage::StorageFolder::GetFolderFromPathAsync(parent).get();
            auto query = folder.CreateFileQuery();

            winrt::Windows::System::LauncherOptions options;
            options.NeighboringFilesQuery(query);
            launched = winrt::Windows::System::Launcher::LaunchFileAsync(file, options).get();
            winrt::uninit_apartment();
        } catch (...) {
            launched = false;
        }
        if (!launched) {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            ShellOpenFallback(path);
            CoUninitialize();
        }
    }).detach();
    return true;
}

}  // namespace finder
