#include "windhawk_api.h"

#include <shlobj.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

std::wstring TrimW(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return {};
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::wstring ToLowerW(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<WCHAR>(towlower(ch));
    }
    return s;
}

std::vector<std::wstring> SplitWords(const std::wstring& q) {
    std::vector<std::wstring> words;
    size_t i = 0;
    while (i < q.size()) {
        while (i < q.size() && iswspace(q[i])) i++;
        if (i >= q.size()) break;
        size_t j = i;
        while (j < q.size() && !iswspace(q[j])) j++;
        words.push_back(q.substr(i, j - i));
        i = j;
    }
    return words;
}

bool ContainsLinguistic(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return true;
    return FindNLSStringEx(
               LOCALE_NAME_USER_DEFAULT,
               LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
               hay.c_str(), static_cast<int>(hay.size()),
               needle.c_str(), static_cast<int>(needle.size()),
               nullptr, nullptr, nullptr, 0) >= 0;
}

bool StartsWithLinguistic(const std::wstring& hay, const std::wstring& prefix) {
    if (prefix.empty()) return true;
    return FindNLSStringEx(
               LOCALE_NAME_USER_DEFAULT,
               FIND_STARTSWITH | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
               hay.c_str(), static_cast<int>(hay.size()),
               prefix.c_str(), static_cast<int>(prefix.size()),
               nullptr, nullptr, nullptr, 0) >= 0;
}

bool EqualsLinguistic(const std::wstring& a, const std::wstring& b) {
    return CompareStringEx(
               LOCALE_NAME_USER_DEFAULT,
               LINGUISTIC_IGNORECASE | NORM_IGNORENONSPACE,
               a.c_str(), static_cast<int>(a.size()),
               b.c_str(), static_cast<int>(b.size()),
               nullptr, nullptr, 0) == CSTR_EQUAL;
}

std::wstring StemOfName(const std::wstring& name, bool isDir) {
    if (isDir) return name;
    size_t dot = name.rfind(L'.');
    return (dot == std::wstring::npos || dot == 0) ? name : name.substr(0, dot);
}

bool IsNoisyDirName(const std::wstring& lowName) {
    static const wchar_t* const kSkip[] = {
        L"appdata",
        L"node_modules",
        L".git",
        L".hg",
        L".svn",
        L"__pycache__",
        L".venv",
        L"venv",
        L".cache",
        L"cache",
        L"temp",
        L"tmp",
        L"$recycle.bin",
        L"system volume information",
        L"windows",
        L"programdata",
        L"program files",
        L"program files (x86)",
        L".vscode",
        L".idea",
        L"obj",
        L"dist",
        L"target",
    };
    for (PCWSTR s : kSkip) {
        if (lowName == s) return true;
    }
    return false;
}

std::wstring StripTrailingSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) {
        p.pop_back();
    }
    if (p.size() == 2 && p[1] == L':') {
        p.push_back(L'\\');
    }
    return p;
}

std::wstring FriendlyFolderDisplay(const std::wstring& dir, const std::wstring& profileDir) {
    std::wstring clean = dir;
    while (clean.size() > 3 && clean.back() == L'\\') clean.pop_back();
    if (!profileDir.empty()) {
        std::wstring pfx = profileDir;
        while (pfx.size() > 3 && pfx.back() == L'\\') pfx.pop_back();
        if (_wcsicmp(clean.c_str(), pfx.c_str()) == 0) {
            size_t slash = pfx.find_last_of(L'\\');
            return slash != std::wstring::npos ? pfx.substr(slash + 1) : L"~";
        }
        if (clean.size() > pfx.size() + 1 &&
            _wcsnicmp(clean.c_str(), pfx.c_str(), pfx.size()) == 0 &&
            clean[pfx.size()] == L'\\') {
            clean = clean.substr(pfx.size() + 1);
        }
    }
    // Keep at most the last 2 components for compact display
    size_t last = clean.find_last_of(L'\\');
    if (last != std::wstring::npos && last > 0) {
        size_t prev = clean.find_last_of(L'\\', last - 1);
        if (prev != std::wstring::npos) {
            return clean.substr(prev + 1);
        }
    }
    return clean;
}

struct SearchNode {
    std::wstring dir;
    int depth;
    int maxDepth;
};

struct RawHit {
    std::wstring name;
    std::wstring path;
    std::wstring dir;
    bool isDir;
    int score;
    int depth;
    FILETIME mtime;
};

}  // namespace

size_t WhShim_SearchFiles(PCWSTR query,
                          const volatile LONG* cancelGen,
                          LONG expectedGen,
                          WH_FILE_SEARCH_HIT* outHits,
                          size_t maxHits) {
    if (!query || !outHits || maxHits == 0) return 0;

    std::wstring trimmed = TrimW(query);
    if (trimmed.size() < 2) return 0;
    std::vector<std::wstring> words = SplitWords(trimmed);
    if (words.empty()) return 0;

    auto cancelled = [&]() -> bool {
        return cancelGen && InterlockedCompareExchange(const_cast<volatile LONG*>(cancelGen), 0, 0) != expectedGen;
    };

    std::wstring profileDir;
    std::deque<SearchNode> queue;
    std::unordered_set<std::wstring> seenDirs;

    auto addRoot = [&](const std::wstring& raw, int maxDepth) {
        if (raw.empty()) return;
        std::wstring p = StripTrailingSlash(raw);
        DWORD attr = GetFileAttributesW(p.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return;
        std::wstring key = ToLowerW(p);
        if (!seenDirs.insert(key).second) return;
        queue.push_back({std::move(p), 0, maxDepth});
    };

    auto addKnown = [&](REFKNOWNFOLDERID id, int maxDepth, bool saveAsProfile = false) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
            if (saveAsProfile) profileDir = p;
            addRoot(p, maxDepth);
            CoTaskMemFree(p);
        }
    };

    addKnown(FOLDERID_Desktop, 4);
    addKnown(FOLDERID_Downloads, 4);
    addKnown(FOLDERID_Documents, 4);
    addKnown(FOLDERID_Pictures, 4);
    addKnown(FOLDERID_Music, 4);
    addKnown(FOLDERID_Videos, 4);

    WCHAR oneDrive[MAX_PATH]{};
    DWORD odLen = GetEnvironmentVariableW(L"OneDrive", oneDrive, ARRAYSIZE(oneDrive));
    if (odLen > 0 && odLen < ARRAYSIZE(oneDrive)) {
        addRoot(oneDrive, 4);
    }

    addKnown(FOLDERID_Profile, 1, true);

    // Additional non-system fixed drives (shallow depth to stay fast)
    WCHAR winDir[MAX_PATH]{};
    WCHAR sysDrive = 0;
    if (GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir)) >= 2 && winDir[1] == L':') {
        sysDrive = static_cast<WCHAR>(towupper(winDir[0]));
    }
    DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; d++) {
        if (!(drives & (1u << d))) continue;
        WCHAR letter = static_cast<WCHAR>(L'A' + d);
        if (letter == sysDrive) continue;
        WCHAR root[4] = {letter, L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) == DRIVE_FIXED) {
            addRoot(root, 2);
        }
    }

    const ULONGLONG startMs = GetTickCount64();
    constexpr ULONGLONG kTimeBudgetMs = 180;
    constexpr size_t kMaxVisited = 15000;
    constexpr size_t kMaxRawHits = 80;
    const bool queryHasDot = trimmed.find(L'.') != std::wstring::npos;

    std::vector<RawHit> hits;
    size_t visited = 0;

    while (!queue.empty()) {
        if (cancelled() || visited >= kMaxVisited || hits.size() >= kMaxRawHits) break;
        if ((GetTickCount64() - startMs) >= kTimeBudgetMs) break;

        SearchNode cur = std::move(queue.front());
        queue.pop_front();

        std::wstring pattern = cur.dir;
        if (!pattern.empty() && pattern.back() != L'\\') pattern.push_back(L'\\');
        pattern.push_back(L'*');

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &fd,
            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind == INVALID_HANDLE_VALUE) continue;

        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if ((visited++ & 31u) == 0u) {
                if (cancelled() || (GetTickCount64() - startMs) >= kTimeBudgetMs) break;
            }
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) continue;

            const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (isDir && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;

            std::wstring fname(fd.cFileName);
            std::wstring lowName = ToLowerW(fname);
            if (isDir && IsNoisyDirName(lowName)) continue;

            std::wstring fullPath = cur.dir;
            if (!fullPath.empty() && fullPath.back() != L'\\') fullPath.push_back(L'\\');
            fullPath += fname;

            bool allMatch = true;
            for (const auto& w : words) {
                if (!ContainsLinguistic(fname, w)) {
                    allMatch = false;
                    break;
                }
            }
            if (allMatch) {
                int score = 60;
                std::wstring stem = StemOfName(fname, isDir);
                if (EqualsLinguistic(stem, trimmed) || EqualsLinguistic(fname, trimmed)) {
                    score += 40;
                }
                if (StartsWithLinguistic(fname, trimmed) || StartsWithLinguistic(fname, words[0])) {
                    score += 20;
                }
                if (!isDir && queryHasDot) {
                    score += 8;
                }
                if (cur.depth <= 1) {
                    score += 12;
                }
                hits.push_back({
                    fname, fullPath, cur.dir, isDir, score, cur.depth, fd.ftLastWriteTime
                });
                if (hits.size() >= kMaxRawHits) break;
            }

            if (isDir && cur.depth < cur.maxDepth) {
                std::wstring lowFull = ToLowerW(fullPath);
                if (seenDirs.insert(lowFull).second) {
                    queue.push_back({std::move(fullPath), cur.depth + 1, cur.maxDepth});
                }
            }
        } while (FindNextFileW(hFind, &fd));

        FindClose(hFind);
    }

    if (cancelled() || hits.empty()) return 0;

    std::sort(hits.begin(), hits.end(), [](const RawHit& a, const RawHit& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.depth != b.depth) return a.depth < b.depth;
        LONG ft = CompareFileTime(&a.mtime, &b.mtime);
        if (ft != 0) return ft > 0;
        return a.name < b.name;
    });

    size_t count = std::min(hits.size(), maxHits);
    for (size_t i = 0; i < count; i++) {
        const auto& h = hits[i];
        wcsncpy_s(outHits[i].name, h.name.c_str(), _TRUNCATE);
        wcsncpy_s(outHits[i].path, h.path.c_str(), _TRUNCATE);
        std::wstring folderStr = FriendlyFolderDisplay(h.dir, profileDir);
        wcsncpy_s(outHits[i].folder, folderStr.c_str(), _TRUNCATE);
        outHits[i].isDir = h.isDir ? TRUE : FALSE;
    }
    return count;
}
