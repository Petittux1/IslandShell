#pragma once

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <string>
#include <vector>

namespace finder {

struct FinderPrefs {
    bool shelfEnabled = true;
    bool workspacesEnabled = true;
    bool cloudBadgesEnabled = true;
    bool ctxShowXiaomiShare = false;
    bool quickPathsFavoritesEnabled = true;
    bool recentFilesEnabled = true;
};

struct SavedWorkspace {
    std::wstring name;
    bool dualPane = false;
    std::vector<std::wstring> pane0Tabs;
    std::vector<std::wstring> pane1Tabs;
};

inline std::wstring GetFinderConfigDir(bool ensureDir) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return L"";
    }
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline FinderPrefs LoadFinderPrefs() {
    FinderPrefs p;
    std::wstring dir = GetFinderConfigDir(false);
    if (dir.empty()) return p;
    std::wstring ini = dir + L"\\finder_prefs.ini";
    p.shelfEnabled = GetPrivateProfileIntW(L"Finder", L"shelfEnabled", 1, ini.c_str()) != 0;
    p.workspacesEnabled = GetPrivateProfileIntW(L"Finder", L"workspacesEnabled", 1, ini.c_str()) != 0;
    p.cloudBadgesEnabled = GetPrivateProfileIntW(L"Finder", L"cloudBadgesEnabled", 1, ini.c_str()) != 0;
    p.ctxShowXiaomiShare = GetPrivateProfileIntW(L"ContextMenu", L"xiaomiShare", 0, ini.c_str()) != 0;
    p.quickPathsFavoritesEnabled = GetPrivateProfileIntW(L"Finder", L"quickPathsFavoritesEnabled", 1, ini.c_str()) != 0;
    p.recentFilesEnabled = GetPrivateProfileIntW(L"Finder", L"recentFilesEnabled", 1, ini.c_str()) != 0;
    return p;
}

inline void SaveFinderPrefs(const FinderPrefs& p) {
    std::wstring dir = GetFinderConfigDir(true);
    if (dir.empty()) return;
    std::wstring ini = dir + L"\\finder_prefs.ini";
    WritePrivateProfileStringW(L"Finder", L"shelfEnabled", p.shelfEnabled ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Finder", L"workspacesEnabled", p.workspacesEnabled ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Finder", L"cloudBadgesEnabled", p.cloudBadgesEnabled ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"ContextMenu", L"xiaomiShare", p.ctxShowXiaomiShare ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Finder", L"quickPathsFavoritesEnabled", p.quickPathsFavoritesEnabled ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Finder", L"recentFilesEnabled", p.recentFilesEnabled ? L"1" : L"0", ini.c_str());
}

inline std::vector<std::wstring> LoadPathList(const wchar_t* fileName) {
    std::vector<std::wstring> out;
    std::wstring dir = GetFinderConfigDir(false);
    if (dir.empty()) return out;
    std::wstring path = dir + L"\\" + fileName;
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return out;
    DWORD sz = GetFileSize(hf, nullptr);
    if (sz > 0 && sz < 512 * 1024) {
        std::string raw(sz, '\0');
        DWORD got = 0;
        if (ReadFile(hf, raw.data(), sz, &got, nullptr) && got > 0) {
            int wl = MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(got), nullptr, 0);
            if (wl > 0) {
                std::wstring text(wl, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(got), text.data(), wl);
                size_t pos = 0;
                while (pos < text.size()) {
                    size_t eol = text.find(L'\n', pos);
                    if (eol == std::wstring::npos) eol = text.size();
                    std::wstring line = text.substr(pos, eol - pos);
                    while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
                    if (!line.empty() && GetFileAttributesW(line.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        bool dup = false;
                        for (const auto& ex : out) {
                            if (_wcsicmp(ex.c_str(), line.c_str()) == 0) { dup = true; break; }
                        }
                        if (!dup) out.push_back(std::move(line));
                    }
                    pos = (eol < text.size()) ? (eol + 1) : text.size();
                }
            }
        }
    }
    CloseHandle(hf);
    return out;
}

inline void SavePathList(const wchar_t* fileName, const std::vector<std::wstring>& paths) {
    std::wstring dir = GetFinderConfigDir(true);
    if (dir.empty()) return;
    std::wstring path = dir + L"\\" + fileName;
    std::string out;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        int ul = WideCharToMultiByte(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), nullptr, 0, nullptr, nullptr);
        if (ul > 0) {
            std::string u(ul, '\0');
            WideCharToMultiByte(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), u.data(), ul, nullptr, nullptr);
            out += u + "\r\n";
        }
    }
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hf, out.data(), static_cast<DWORD>(out.size()), &wr, nullptr);
        CloseHandle(hf);
    }
}

inline std::vector<std::wstring> LoadShelfPaths() { return LoadPathList(L"shelf.txt"); }
inline void SaveShelfPaths(const std::vector<std::wstring>& paths) { SavePathList(L"shelf.txt", paths); }
inline std::vector<std::wstring> LoadQuickPaths() { return LoadPathList(L"quick_paths.txt"); }
inline void SaveQuickPaths(const std::vector<std::wstring>& paths) { SavePathList(L"quick_paths.txt", paths); }
inline std::vector<std::wstring> LoadRecentExclusions() { return LoadPathList(L"recent_excluded.txt"); }
inline void SaveRecentExclusions(const std::vector<std::wstring>& paths) { SavePathList(L"recent_excluded.txt", paths); }

inline std::vector<std::wstring> SplitPipe(const std::wstring& s) {
    std::vector<std::wstring> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t bar = s.find(L'|', pos);
        if (bar == std::wstring::npos) bar = s.size();
        std::wstring part = s.substr(pos, bar - pos);
        if (!part.empty()) out.push_back(std::move(part));
        if (bar == s.size()) break;
        pos = bar + 1;
    }
    return out;
}

inline std::wstring JoinPipe(const std::vector<std::wstring>& v) {
    std::wstring out;
    for (size_t i = 0; i < v.size(); i++) {
        if (i > 0) out.push_back(L'|');
        out += v[i];
    }
    return out;
}

inline std::vector<SavedWorkspace> LoadWorkspaces() {
    std::vector<SavedWorkspace> out;
    std::wstring dir = GetFinderConfigDir(false);
    if (dir.empty()) return out;
    std::wstring ini = dir + L"\\workspaces.ini";
    int count = GetPrivateProfileIntW(L"Meta", L"count", 0, ini.c_str());
    count = std::clamp(count, 0, 24);
    WCHAR buf[4096]{};
    for (int i = 0; i < count; i++) {
        std::wstring sec = L"WS_" + std::to_wstring(i);
        SavedWorkspace ws;
        GetPrivateProfileStringW(sec.c_str(), L"name", L"", buf, ARRAYSIZE(buf), ini.c_str());
        ws.name = buf;
        ws.dualPane = GetPrivateProfileIntW(sec.c_str(), L"dual", 0, ini.c_str()) != 0;
        GetPrivateProfileStringW(sec.c_str(), L"p0", L"", buf, ARRAYSIZE(buf), ini.c_str());
        ws.pane0Tabs = SplitPipe(buf);
        GetPrivateProfileStringW(sec.c_str(), L"p1", L"", buf, ARRAYSIZE(buf), ini.c_str());
        ws.pane1Tabs = SplitPipe(buf);
        if (!ws.name.empty() && !ws.pane0Tabs.empty()) {
            out.push_back(std::move(ws));
        }
    }
    return out;
}

inline void SaveWorkspaces(const std::vector<SavedWorkspace>& list) {
    std::wstring dir = GetFinderConfigDir(true);
    if (dir.empty()) return;
    std::wstring ini = dir + L"\\workspaces.ini";
    WritePrivateProfileStringW(L"Meta", L"count", std::to_wstring(list.size()).c_str(), ini.c_str());
    for (size_t i = 0; i < list.size(); i++) {
        std::wstring sec = L"WS_" + std::to_wstring(i);
        WritePrivateProfileStringW(sec.c_str(), L"name", list[i].name.c_str(), ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"dual", list[i].dualPane ? L"1" : L"0", ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"p0", JoinPipe(list[i].pane0Tabs).c_str(), ini.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"p1", JoinPipe(list[i].pane1Tabs).c_str(), ini.c_str());
    }
}

}  // namespace finder
