#include "finder_archive.h"
#include "../mac_i18n.h"

#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <list>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace finder {
namespace {

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring GetExtLower(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLowerW(name.substr(dot));
}

std::wstring QuoteArg(const std::wstring& arg) {
    std::wstring out = L"\"";
    size_t bs = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            bs++;
            continue;
        }
        if (c == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
            bs = 0;
            continue;
        }
        out.append(bs, L'\\');
        bs = 0;
        out.push_back(c);
    }
    out.append(bs * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::wstring FindTarExe() {
    WCHAR sysDir[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    if (n > 0 && n < ARRAYSIZE(sysDir)) {
        std::wstring cand = std::wstring(sysDir) + L"\\tar.exe";
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cand;
        }
    }
    return L"tar.exe";
}

std::wstring ParentDirOf(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return L"";
    if (sep == 2 && path.size() > 1 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, sep);
}

std::wstring BaseNameOf(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    size_t sep = clean.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? clean : clean.substr(sep + 1);
}

std::wstring JoinWinPath(const std::wstring& dir, const std::wstring& child) {
    if (dir.empty()) return child;
    if (dir.back() == L'\\' || dir.back() == L'/') return dir + child;
    return dir + L"\\" + child;
}

bool FileExistsW(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ReadAppPathReg(HKEY root, PCWSTR subkey) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return L"";
    WCHAR buf[MAX_PATH * 2]{};
    DWORD cb = sizeof(buf);
    DWORD type = 0;
    std::wstring res;
    if (RegQueryValueExW(hKey, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(buf), &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0]) {
        res = buf;
    }
    RegCloseKey(hKey);
    return res;
}

std::wstring FindRarExe(bool* outIsGuiWinRar = nullptr) {
    if (outIsGuiWinRar) *outIsGuiWinRar = false;

    const PCWSTR kKnownRar[] = {
        L"C:\\Program Files\\WinRAR\\Rar.exe",
        L"C:\\Program Files (x86)\\WinRAR\\Rar.exe",
    };
    for (PCWSTR p : kKnownRar) {
        if (FileExistsW(p)) return p;
    }

    WCHAR found[MAX_PATH * 2]{};
    if (SearchPathW(nullptr, L"Rar.exe", nullptr, ARRAYSIZE(found), found, nullptr) > 0 &&
        FileExistsW(found)) {
        return found;
    }

    constexpr PCWSTR kAppPathKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\WinRAR.exe";
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        std::wstring wr = ReadAppPathReg(root, kAppPathKey);
        if (wr.empty()) continue;
        std::wstring dir = ParentDirOf(wr);
        std::wstring cli = JoinWinPath(dir, L"Rar.exe");
        if (FileExistsW(cli)) return cli;
        if (FileExistsW(wr)) {
            if (outIsGuiWinRar) *outIsGuiWinRar = true;
            return wr;
        }
    }
    return L"";
}

bool RunProcessHidden(const std::wstring& exe, const std::wstring& args, DWORD& outExitCode) {
    std::wstring cmd = QuoteArg(exe) + L" " + args;
    std::vector<WCHAR> mutCmd(cmd.begin(), cmd.end());
    mutCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), mutCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        outExitCode = GetLastError();
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &outExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void EnsureDirRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    std::wstring p = ParentDirOf(dir);
    if (!p.empty() && p != dir) EnsureDirRecursive(p);
    CreateDirectoryW(dir.c_str(), nullptr);
}

bool GetUniquePath(const std::wstring& dir, const std::wstring& baseName,
                   const std::wstring& ext, std::wstring& outPath) {
    std::wstring cand = JoinWinPath(dir, baseName + ext);
    if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
        outPath = std::move(cand);
        return true;
    }
    for (int i = 2; i < 1000; i++) {
        cand = JoinWinPath(dir, baseName + L" (" + std::to_wstring(i) + L")" + ext);
        if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
            outPath = std::move(cand);
            return true;
        }
    }
    return false;
}

std::wstring NormalizeInnerPath(std::wstring p) {
    for (auto& c : p) {
        if (c == L'\\') c = L'/';
    }
    while (p.size() >= 2 && p[0] == L'.' && p[1] == L'/') p.erase(0, 2);
    while (!p.empty() && p.front() == L'/') p.erase(0, 1);
    while (!p.empty() && p.back() == L'/') p.pop_back();
    return p;
}

std::wstring DecodeTarBytes(const std::string& bytes) {
    if (bytes.empty()) return L"";
    // Prefer strict UTF-8; fall back to OEM/ACP when bsdtar prints native Windows codepage bytes.
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                   bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    if (wlen <= 0) {
        cp = CP_ACP;
        wlen = MultiByteToWideChar(cp, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    }
    if (wlen <= 0) {
        cp = CP_OEMCP;
        wlen = MultiByteToWideChar(cp, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    }
    if (wlen <= 0) return L"";
    std::wstring out(wlen, L'\0');
    MultiByteToWideChar(cp, 0, bytes.data(), static_cast<int>(bytes.size()), out.data(), wlen);
    return out;
}

bool RunTarCaptureStdout(const std::wstring& args, std::string& outStdout, DWORD& outExitCode) {
    outStdout.clear();
    outExitCode = 1;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNulErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, nullptr);

    std::wstring exe = FindTarExe();
    std::wstring cmd = QuoteArg(exe) + L" " + args;
    std::vector<WCHAR> mutCmd(cmd.begin(), cmd.end());
    mutCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = (hNulErr != INVALID_HANDLE_VALUE) ? hNulErr : hWrite;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    BOOL started = CreateProcessW(exe.c_str(), mutCmd.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (hNulErr != INVALID_HANDLE_VALUE) CloseHandle(hNulErr);

    if (!started) {
        outExitCode = GetLastError();
        CloseHandle(hRead);
        return false;
    }

    char buf[8192];
    DWORD got = 0;
    while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
        outStdout.append(buf, got);
        if (outStdout.size() > 64 * 1024 * 1024) break;
    }
    CloseHandle(hRead);

    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &outExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool RunTarHidden(const std::wstring& args, DWORD& outExitCode) {
    std::wstring exe = FindTarExe();
    std::wstring cmd = QuoteArg(exe) + L" " + args;
    std::vector<WCHAR> mutCmd(cmd.begin(), cmd.end());
    mutCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), mutCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        outExitCode = GetLastError();
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &outExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool ParseBsdtarVerboseLine(const std::wstring& line, ArchiveEntry& outEntry) {
    if (line.empty()) return false;
    // Example bsdtar -tvf output:
    // -rw-rw-rw-  0 0      0          13 Dec 20 04:52 sub/world.txt
    // drwxrwxrwx  0 0      0           0 12月 20 04:52 sub/
    size_t i = 0;
    const size_t n = line.size();

    auto nextToken = [&](size_t& start, size_t& end) -> bool {
        while (i < n && (line[i] == L' ' || line[i] == L'\t')) i++;
        if (i >= n) return false;
        start = i;
        while (i < n && line[i] != L' ' && line[i] != L'\t') i++;
        end = i;
        return true;
    };

    size_t ts = 0, te = 0;
    // 0: mode
    if (!nextToken(ts, te)) return false;
    wchar_t mode0 = line[ts];
    bool isDir = (mode0 == L'd');
    bool isLink = (mode0 == L'l');

    // 1: links, 2: uid, 3: gid
    for (int k = 0; k < 3; k++) {
        if (!nextToken(ts, te)) return false;
    }
    // 4: sizeBytes
    if (!nextToken(ts, te)) return false;
    uint64_t sz = _wcstoui64(line.substr(ts, te - ts).c_str(), nullptr, 10);

    // 5..7: date/time (3 tokens: month, day, HH:MM or YYYY)
    for (int k = 0; k < 3; k++) {
        if (!nextToken(ts, te)) return false;
    }

    // Remaining text after single separating space is the path (preserving spaces!)
    while (i < n && (line[i] == L' ' || line[i] == L'\t')) i++;
    if (i >= n) return false;
    std::wstring path = line.substr(i);
    if (isLink) {
        size_t arrow = path.find(L" -> ");
        if (arrow != std::wstring::npos) path = path.substr(0, arrow);
    }
    if (!path.empty() && (path.back() == L'/' || path.back() == L'\\')) {
        isDir = true;
    }
    path = NormalizeInnerPath(std::move(path));
    if (path.empty()) return false;

    outEntry.innerPath = std::move(path);
    outEntry.sizeBytes = isDir ? 0 : sz;
    outEntry.isDir = isDir;
    return true;
}

uint64_t HashWString(const std::wstring& s) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

struct CachedArchive {
    std::wstring key;
    uint64_t fileSize = 0;
    uint64_t mtime = 0;
    std::vector<ArchiveEntry> entries;
};

std::mutex g_archCacheMu;
std::list<CachedArchive> g_archCache;

std::wstring LookupExtLabel(const std::wstring& name, bool isDir, int& outIcon) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (isDir) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                           SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
            outIcon = sfi.iIcon;
        }
        return maci18n::Pick(lang, L"Folder", L"Dossier", L"\u6587\u4ef6\u5939");
    }
    std::wstring ext = GetExtLower(name);
    std::wstring sample = L"file" + ext;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(sample.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
        outIcon = sfi.iIcon;
        if (sfi.szTypeName[0]) return sfi.szTypeName;
    }
    return maci18n::Pick(lang, L"File", L"Fichier", L"\u6587\u4ef6");
}

}  // namespace

bool IsBrowsableArchiveExt(const std::wstring& nameOrPath) {
    std::wstring ext = GetExtLower(nameOrPath);
    return ext == L".zip" || ext == L".7z" || ext == L".rar" ||
           ext == L".tar" || ext == L".gz" || ext == L".tgz" ||
           ext == L".xz" || ext == L".txz" || ext == L".bz2" ||
           ext == L".tbz2" || ext == L".zst" || ext == L".tzst" ||
           ext == L".iso" || ext == L".cab";
}

bool IsArchiveUri(const std::wstring& path) {
    return _wcsnicmp(path.c_str(), kArchiveUriPrefix, wcslen(kArchiveUriPrefix)) == 0;
}

std::wstring MakeArchiveUri(const std::wstring& archivePath, const std::wstring& innerDir) {
    std::wstring normInner = NormalizeInnerPath(innerDir);
    return std::wstring(kArchiveUriPrefix) + archivePath + L"|" + normInner;
}

bool ParseArchiveUri(const std::wstring& uri, std::wstring& outArchivePath, std::wstring& outInnerDir) {
    outArchivePath.clear();
    outInnerDir.clear();
    if (!IsArchiveUri(uri)) return false;
    std::wstring rest = uri.substr(wcslen(kArchiveUriPrefix));
    size_t bar = rest.find(L'|');
    if (bar == std::wstring::npos) {
        outArchivePath = rest;
        return !outArchivePath.empty();
    }
    outArchivePath = rest.substr(0, bar);
    outInnerDir = NormalizeInnerPath(rest.substr(bar + 1));
    return !outArchivePath.empty();
}

std::wstring GetParentArchiveUri(const std::wstring& uri) {
    std::wstring archPath, inner;
    if (!ParseArchiveUri(uri, archPath, inner)) return kPathThisPc;
    if (inner.empty()) {
        std::wstring parent = ParentDirOf(archPath);
        return parent.empty() ? std::wstring(kPathThisPc) : parent;
    }
    size_t slash = inner.find_last_of(L'/');
    if (slash == std::wstring::npos) {
        return MakeArchiveUri(archPath, L"");
    }
    return MakeArchiveUri(archPath, inner.substr(0, slash));
}

bool ListArchiveEntries(const std::wstring& archivePath, std::vector<ArchiveEntry>& outEntries) {
    outEntries.clear();
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(archivePath.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    ULARGE_INTEGER sz{}, mt{};
    sz.LowPart = fad.nFileSizeLow;
    sz.HighPart = fad.nFileSizeHigh;
    mt.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    mt.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    std::wstring cacheKey = ToLowerW(archivePath);

    {
        std::lock_guard<std::mutex> lock(g_archCacheMu);
        for (auto it = g_archCache.begin(); it != g_archCache.end(); ++it) {
            if (it->key == cacheKey && it->fileSize == sz.QuadPart && it->mtime == mt.QuadPart) {
                outEntries = it->entries;
                g_archCache.splice(g_archCache.begin(), g_archCache, it);
                return true;
            }
        }
    }

    std::string rawOut;
    DWORD exitCode = 1;
    std::wstring args = L"-tvf " + QuoteArg(archivePath);
    if (!RunTarCaptureStdout(args, rawOut, exitCode) || exitCode != 0) {
        return false;
    }

    std::wstring wideOut = DecodeTarBytes(rawOut);
    size_t pos = 0;
    while (pos < wideOut.size()) {
        size_t eol = wideOut.find(L'\n', pos);
        std::wstring line = (eol == std::wstring::npos)
            ? wideOut.substr(pos)
            : wideOut.substr(pos, eol - pos);
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        ArchiveEntry ent;
        if (ParseBsdtarVerboseLine(line, ent)) {
            outEntries.push_back(std::move(ent));
        }
        if (eol == std::wstring::npos) break;
        pos = eol + 1;
    }

    // Fallback to plain -tf if verbose listing failed to parse any entries.
    if (outEntries.empty() && !rawOut.empty()) {
        std::string plainOut;
        DWORD plainExit = 1;
        if (RunTarCaptureStdout(L"-tf " + QuoteArg(archivePath), plainOut, plainExit) && plainExit == 0) {
            std::wstring wp = DecodeTarBytes(plainOut);
            size_t p = 0;
            while (p < wp.size()) {
                size_t eol = wp.find(L'\n', p);
                std::wstring line = (eol == std::wstring::npos) ? wp.substr(p) : wp.substr(p, eol - p);
                while (!line.empty() && line.back() == L'\r') line.pop_back();
                bool isDir = !line.empty() && (line.back() == L'/' || line.back() == L'\\');
                line = NormalizeInnerPath(std::move(line));
                if (!line.empty()) outEntries.push_back({std::move(line), 0, isDir});
                if (eol == std::wstring::npos) break;
                p = eol + 1;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_archCacheMu);
        g_archCache.push_front({cacheKey, sz.QuadPart, mt.QuadPart, outEntries});
        while (g_archCache.size() > 8) g_archCache.pop_back();
    }
    return true;
}

bool EnumerateArchiveDirectory(const std::wstring& archiveUri, std::vector<FinderItem>& outItems) {
    outItems.clear();
    std::wstring archPath, innerDir;
    if (!ParseArchiveUri(archiveUri, archPath, innerDir)) return false;

    std::vector<ArchiveEntry> all;
    if (!ListArchiveEntries(archPath, all)) return false;

    const std::wstring prefix = innerDir.empty() ? L"" : (innerDir + L"/");
    std::unordered_map<std::wstring, FinderItem> children;

    for (const auto& e : all) {
        if (!prefix.empty() && e.innerPath.rfind(prefix, 0) != 0) continue;
        std::wstring rem = e.innerPath.substr(prefix.size());
        if (rem.empty()) continue;

        size_t slash = rem.find(L'/');
        std::wstring childName;
        bool childIsDir = false;
        uint64_t childSize = 0;

        if (slash != std::wstring::npos) {
            childName = rem.substr(0, slash);
            childIsDir = true;
        } else {
            childName = rem;
            childIsDir = e.isDir;
            childSize = e.sizeBytes;
        }
        if (childName.empty()) continue;

        std::wstring key = ToLowerW(childName);
        auto it = children.find(key);
        if (it == children.end()) {
            FinderItem item;
            item.name = childName;
            item.isDir = childIsDir;
            item.isArchiveEntry = true;
            item.sizeBytes = childIsDir ? 0 : childSize;
            item.fullPath = MakeArchiveUri(archPath, prefix + childName);
            int iconIdx = -1;
            item.typeLabel = LookupExtLabel(childName, childIsDir, iconIdx);
            item.iconIndex = iconIdx;
            children.emplace(std::move(key), std::move(item));
        } else if (childIsDir && !it->second.isDir) {
            it->second.isDir = true;
            it->second.sizeBytes = 0;
        }
    }

    outItems.reserve(children.size());
    for (auto& kv : children) {
        outItems.push_back(std::move(kv.second));
    }
    return true;
}

bool ExtractArchiveEntryToTemp(const std::wstring& archivePath,
                               const std::wstring& innerPath,
                               std::wstring& outLocalPath) {
    outLocalPath.clear();
    std::wstring normInner = NormalizeInnerPath(innerPath);
    if (archivePath.empty() || normInner.empty()) return false;

    WCHAR tempRoot[MAX_PATH]{};
    if (!GetTempPathW(ARRAYSIZE(tempRoot), tempRoot)) return false;

    uint64_t h = HashWString(ToLowerW(archivePath) + L"|" + normInner);
    WCHAR sub[32]{};
    swprintf_s(sub, L"%016llx", static_cast<unsigned long long>(h));
    std::wstring outDir = std::wstring(tempRoot) + L"MacFinderArchive\\" + sub;
    EnsureDirRecursive(outDir);

    std::wstring args = L"-xf " + QuoteArg(archivePath) + L" -C " + QuoteArg(outDir) +
                        L" " + QuoteArg(normInner);
    DWORD exitCode = 1;
    if (!RunTarHidden(args, exitCode) || exitCode != 0) {
        return false;
    }

    std::wstring winRel = normInner;
    for (auto& c : winRel) {
        if (c == L'/') c = L'\\';
    }
    std::wstring candidate = JoinWinPath(outDir, winRel);
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    outLocalPath = std::move(candidate);
    return true;
}

bool ExtractArchiveToFolder(HWND owner,
                            const std::wstring& archivePath,
                            const std::wstring& destDir,
                            bool createSubfolder) {
    if (archivePath.empty() || !IsRealDirectoryPath(destDir) ||
        GetFileAttributesW(archivePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    std::wstring outDir = NormalizeDirectoryPath(destDir);
    bool createdDir = false;
    if (createSubfolder) {
        std::wstring fname = BaseNameOf(archivePath);
        size_t dot = fname.find_last_of(L'.');
        std::wstring stem = (dot != std::wstring::npos && dot > 0) ? fname.substr(0, dot) : (fname + L"_extracted");
        // Strip double extension like .tar.zst / .tar.gz / .tar.xz
        std::wstring stemLow = ToLowerW(stem);
        if (stemLow.size() > 4 && stemLow.substr(stemLow.size() - 4) == L".tar") {
            stem.resize(stem.size() - 4);
        }
        if (!GetUniquePath(outDir, stem, L"", outDir) || !CreateDirectoryW(outDir.c_str(), nullptr)) {
            return false;
        }
        createdDir = true;
    }

    std::wstring args = L"-xf " + QuoteArg(archivePath) + L" -C " + QuoteArg(outDir);
    DWORD exitCode = 1;
    bool started = RunTarHidden(args, exitCode);
    if (!started || exitCode != 0) {
        if (createdDir) RemoveDirectoryW(outDir.c_str());
        if (owner) {
            MessageBoxW(owner,
                        maci18n::T(L"Could not extract archive.",
                                   L"Impossible d'extraire l'archive.",
                                   L"\u65e0\u6cd5\u89e3\u538b\u8be5\u538b\u7f29\u5305\u3002"),
                        L"Archive", MB_ICONERROR);
        }
        return false;
    }
    return true;
}

bool ExtractArchiveMembers(HWND owner,
                           const std::wstring& archivePath,
                           const std::vector<std::wstring>& innerPaths,
                           const std::wstring& destDir) {
    if (archivePath.empty() || innerPaths.empty() || !IsRealDirectoryPath(destDir)) return false;
    std::wstring args = L"-xf " + QuoteArg(archivePath) + L" -C " + QuoteArg(NormalizeDirectoryPath(destDir));
    for (const auto& ip : innerPaths) {
        std::wstring n = NormalizeInnerPath(ip);
        if (!n.empty()) args += L" " + QuoteArg(n);
    }
    DWORD exitCode = 1;
    bool started = RunTarHidden(args, exitCode);
    if (!started || exitCode != 0) {
        if (owner) {
            MessageBoxW(owner,
                        maci18n::T(L"Could not extract selected archive items.",
                                   L"Impossible d'extraire les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                                   L"\u65e0\u6cd5\u89e3\u538b\u9009\u4e2d\u7684\u538b\u7f29\u5305\u9879\u76ee\u3002"),
                        L"Archive", MB_ICONERROR);
        }
        return false;
    }
    return true;
}

bool IsRarCreationAvailable() {
    return !FindRarExe().empty();
}

bool CompressToArchive(HWND owner,
                       const std::vector<std::wstring>& paths,
                       const std::wstring& destDir,
                       ArchiveFormat format,
                       std::wstring* outArchivePath) {
    if (outArchivePath) outArchivePath->clear();
    if (paths.empty() || !IsRealDirectoryPath(destDir)) return false;

    std::wstring dir = NormalizeDirectoryPath(destDir);
    std::wstring baseName = (paths.size() == 1) ? BaseNameOf(paths[0]) : BaseNameOf(dir);
    if (baseName.empty()) baseName = L"Archive";

    PCWSTR ext = L".zip";
    PCWSTR label = L"ZIP";
    if (format == ArchiveFormat::SevenZip) {
        ext = L".7z";
        label = L"7-Zip";
    } else if (format == ArchiveFormat::Rar) {
        ext = L".rar";
        label = L"RAR";
    } else if (format == ArchiveFormat::TarZst) {
        ext = L".tar.zst";
        label = L"TAR.ZST";
    }

    if (format == ArchiveFormat::Rar) {
        bool isGuiWinRar = false;
        std::wstring rarExe = FindRarExe(&isGuiWinRar);
        if (rarExe.empty()) {
            if (owner) {
                MessageBoxW(owner,
                            maci18n::T(
                                L"Creating .rar archives requires WinRAR (Rar.exe). Extracting and browsing .rar files already work built-in.",
                                L"La cr\u00e9ation d'archives .rar n\u00e9cessite WinRAR (Rar.exe). La lecture et l'extraction .rar fonctionnent d\u00e9j\u00e0 nativement.",
                                L"\u521b\u5efa .rar \u538b\u7f29\u5305\u9700\u8981\u5b89\u88c5 WinRAR (Rar.exe)\u3002\u6d4f\u89c8\u548c\u89e3\u538b .rar \u5df2\u539f\u751f\u652f\u6301\u3002"),
                            L"RAR", MB_ICONINFORMATION);
            }
            return false;
        }

        std::wstring archPath;
        if (!GetUniquePath(dir, baseName, ext, archPath)) return false;

        std::wstring args = isGuiWinRar
            ? (L"a -ep1 -r -ibck " + QuoteArg(archPath))
            : (L"a -ep1 -r -idq " + QuoteArg(archPath));
        size_t added = 0;
        for (const auto& p : paths) {
            if (p.empty() || GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            args += L" " + QuoteArg(p);
            added++;
        }
        if (added == 0) return false;

        DWORD exitCode = 1;
        if (!RunProcessHidden(rarExe, args, exitCode) || exitCode != 0) {
            DeleteFileW(archPath.c_str());
            if (owner) {
                MessageBoxW(owner,
                            maci18n::T(L"Could not create RAR archive.",
                                       L"Impossible de cr\u00e9er l'archive RAR.",
                                       L"\u65e0\u6cd5\u521b\u5efa RAR \u538b\u7f29\u5305\u3002"),
                            L"RAR", MB_ICONERROR);
            }
            return false;
        }
        if (outArchivePath) *outArchivePath = archPath;
        return true;
    }

    std::wstring archPath;
    if (!GetUniquePath(dir, baseName, ext, archPath)) {
        if (owner) {
            MessageBoxW(owner,
                        maci18n::T(L"Could not create archive file.",
                                   L"Impossible de cr\u00e9er l'archive.",
                                   L"\u65e0\u6cd5\u521b\u5efa\u538b\u7f29\u5305\u6587\u4ef6\u3002"),
                        label, MB_ICONERROR);
        }
        return false;
    }

    std::wstring args = L"-a -cf " + QuoteArg(archPath);
    size_t added = 0;
    for (const auto& p : paths) {
        if (p.empty() || GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring parent = ParentDirOf(p);
        std::wstring name = BaseNameOf(p);
        if (parent.empty() || name.empty()) continue;
        if (name[0] == L'-') name = L"./" + name;
        args += L" -C " + QuoteArg(parent) + L" " + QuoteArg(name);
        added++;
    }
    if (added == 0) return false;

    DWORD exitCode = 1;
    bool started = RunTarHidden(args, exitCode);
    if (!started || exitCode != 0) {
        DeleteFileW(archPath.c_str());
        if (owner) {
            MessageBoxW(owner,
                        maci18n::T(L"Could not compress selected items.",
                                   L"Impossible de compresser les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                                   L"\u65e0\u6cd5\u538b\u7f29\u9009\u4e2d\u9879\u3002"),
                        label, MB_ICONERROR);
        }
        return false;
    }
    if (outArchivePath) *outArchivePath = archPath;
    return true;
}

}  // namespace finder
