#include "usn_index.h"

#include <shlobj.h>
#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <deque>
#include <thread>
#include <unordered_set>

namespace usnindex {
namespace {

constexpr uint32_t kIndexMagic = 0x58494E4Du;  // "MNIX"
constexpr uint32_t kIndexVersion = 1u;

#pragma pack(push, 1)
struct IndexFileHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t cursorCount;
    uint32_t dirCount;
    uint32_t entryCount;
    uint32_t namePoolChars;
};
#pragma pack(pop)

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring StripTrailingSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.size() == 2 && iswalpha(p[0]) && p[1] == L':') p.push_back(L'\\');
    return p;
}

std::wstring StripExtendedPrefix(std::wstring p) {
    if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        return L"\\\\" + p.substr(8);
    }
    if (p.rfind(L"\\\\?\\", 0) == 0) {
        return p.substr(4);
    }
    return p;
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& child) {
    if (dir.empty()) return child;
    if (dir.back() == L'\\' || dir.back() == L'/') return dir + child;
    return dir + L"\\" + child;
}

std::vector<std::wstring> SplitWordsLower(const std::wstring& q) {
    std::vector<std::wstring> words;
    size_t i = 0;
    while (i < q.size()) {
        while (i < q.size() && iswspace(q[i])) i++;
        if (i >= q.size()) break;
        size_t j = i;
        while (j < q.size() && !iswspace(q[j])) j++;
        words.push_back(ToLowerW(q.substr(i, j - i)));
        i = j;
    }
    return words;
}

std::wstring StemLower(const std::wstring& lowName, bool isDir) {
    if (isDir) return lowName;
    size_t dot = lowName.rfind(L'.');
    return (dot == std::wstring::npos || dot == 0) ? lowName : lowName.substr(0, dot);
}

int CountPathDepth(const std::wstring& dir) {
    int d = 0;
    for (wchar_t c : dir) {
        if (c == L'\\') d++;
    }
    return d;
}

bool IsNtfsFixedDrive(wchar_t letter) {
    WCHAR root[4] = {letter, L':', L'\\', L'\0'};
    if (GetDriveTypeW(root) != DRIVE_FIXED) return false;
    WCHAR fsName[32]{};
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fsName, ARRAYSIZE(fsName))) {
        return false;
    }
    return _wcsicmp(fsName, L"NTFS") == 0;
}

HANDLE OpenVolumeUnprivileged(wchar_t letter) {
    WCHAR rootPath[4] = {static_cast<wchar_t>(towupper(letter)), L':', L'\\', L'\0'};
    return CreateFileW(
        rootPath,
        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
}

bool ResolveFrnToPath(HANDLE hVol, DWORDLONG frn, std::wstring& outPath) {
    outPath.clear();
    FILE_ID_DESCRIPTOR desc{};
    desc.dwSize = sizeof(desc);
    desc.Type = FileIdType;
    desc.FileId.QuadPart = static_cast<LONGLONG>(frn);

    HANDLE hDir = OpenFileById(hVol, &desc, FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, FILE_FLAG_BACKUP_SEMANTICS);
    if (hDir == INVALID_HANDLE_VALUE) return false;

    WCHAR buf[MAX_PATH * 2]{};
    DWORD n = GetFinalPathNameByHandleW(hDir, buf, ARRAYSIZE(buf), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(hDir);
    if (n == 0 || n >= ARRAYSIZE(buf)) return false;

    outPath = StripTrailingSlash(StripExtendedPrefix(buf));
    return !outPath.empty();
}

std::vector<wchar_t> GetFixedNtfsDrives() {
    std::vector<wchar_t> out;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(mask & (1u << i))) continue;
        wchar_t ch = static_cast<wchar_t>(L'A' + i);
        if (IsNtfsFixedDrive(ch)) out.push_back(ch);
    }
    return out;
}

bool ShouldSkipFullPath(const std::wstring& lowFull) {
    // Skip ultra-noisy browser/cache/OS servicing subtrees during full crawl.
    static const wchar_t* const kSubstrings[] = {
        L"\\windows\\winsxs",
        L"\\windows\\installer",
        L"\\windows\\servicing",
        L"\\windows\\softwaredistribution",
        L"\\windows\\temp",
        L"\\appdata\\local\\temp",
        L"\\appdata\\local\\packages",
        L"\\appdata\\local\\google\\chrome\\user data",
        L"\\appdata\\local\\microsoft\\edge\\user data",
        L"\\appdata\\local\\macislanddock\\thumbcache",
    };
    for (PCWSTR s : kSubstrings) {
        if (lowFull.find(s) != std::wstring::npos) return true;
    }
    return false;
}

bool IsLowMatch(const wchar_t* hay, size_t hayLen, const std::wstring& needle) {
    if (needle.empty()) return true;
    if (needle.size() > hayLen) return false;
    const wchar_t first = needle[0];
    const size_t limit = hayLen - needle.size();
    for (size_t i = 0; i <= limit; i++) {
        if (hay[i] == first &&
            (needle.size() == 1 || wmemcmp(hay + i, needle.c_str(), needle.size()) == 0)) {
            return true;
        }
    }
    return false;
}

}  // namespace

NameIndex& GlobalIndex() {
    static NameIndex s_instance;
    return s_instance;
}

bool NameIndex::IsNoisyDirName(const std::wstring& lowName) {
    static const wchar_t* const kSkip[] = {
        L"$recycle.bin",
        L"system volume information",
        L"node_modules",
        L".git",
        L".hg",
        L".svn",
        L"__pycache__",
        L".venv",
        L".cache",
        L"recovery",
        L"perflogs",
    };
    for (PCWSTR s : kSkip) {
        if (lowName == s) return true;
    }
    return false;
}

void NameIndex::SetIndexPathOverride(const std::wstring& path) {
    std::unique_lock<std::shared_mutex> lock(m_mu);
    m_pathOverride = path;
}

std::wstring NameIndex::GetIndexFilePath() const {
    {
        std::shared_lock<std::shared_mutex> lock(m_mu);
        if (!m_pathOverride.empty()) return m_pathOverride;
    }
    static std::wstring s_default;
    static std::once_flag s_once;
    std::call_once(s_once, []() {
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) {
            std::wstring dir = std::wstring(local) + L"\\MacIslandDock";
            CreateDirectoryW(dir.c_str(), nullptr);
            s_default = dir + L"\\nameindex.bin";
            CoTaskMemFree(local);
        }
    });
    return s_default;
}

bool NameIndex::IsReady() const {
    return m_ready.load(std::memory_order_acquire);
}

size_t NameIndex::EntryCount() const {
    std::shared_lock<std::shared_mutex> lock(m_mu);
    return m_data.entries.size();
}

size_t NameIndex::DirCount() const {
    std::shared_lock<std::shared_mutex> lock(m_mu);
    return m_data.dirs.size();
}

void NameIndex::AddDirEntries(IndexData& data,
                              std::unordered_map<std::wstring, uint32_t>& dirMap,
                              const std::wstring& dirPath,
                              bool skipNoisy,
                              size_t maxEntries,
                              std::vector<std::wstring>* outSubDirs) {
    if (data.entries.size() >= maxEntries) return;
    std::wstring cleanDir = StripTrailingSlash(dirPath);
    std::wstring lowDir = ToLowerW(cleanDir);
    if (skipNoisy && ShouldSkipFullPath(lowDir)) return;

    std::wstring pattern = JoinPath(cleanDir, L"*");
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                    FindExSearchNameMatch, nullptr,
                                    FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    uint32_t dirIdx = 0;
    auto it = dirMap.find(lowDir);
    if (it != dirMap.end()) {
        dirIdx = it->second;
    } else {
        dirIdx = static_cast<uint32_t>(data.dirs.size());
        data.dirs.push_back(cleanDir);
        data.lowerDirs.push_back(lowDir);
        dirMap.emplace(lowDir, dirIdx);
    }

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (data.entries.size() >= maxEntries) break;

        size_t nameLen = wcslen(fd.cFileName);
        if (nameLen == 0 || nameLen > 0xFFFFu) continue;

        const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool isHidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        const bool isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;

        std::wstring lowName(fd.cFileName, nameLen);
        for (auto& c : lowName) c = static_cast<wchar_t>(std::towlower(c));

        if (isDir && skipNoisy && IsNoisyDirName(lowName)) continue;

        IndexEntry e;
        e.dirIdx = dirIdx;
        e.nameOff = static_cast<uint32_t>(data.namePool.size());
        e.nameLen = static_cast<uint16_t>(nameLen);
        e.flags = static_cast<uint16_t>((isDir ? 1u : 0u) | (isHidden ? 2u : 0u));
        ULARGE_INTEGER sz{};
        sz.LowPart = fd.nFileSizeLow;
        sz.HighPart = fd.nFileSizeHigh;
        e.sizeBytes = isDir ? 0 : sz.QuadPart;
        e.mtime = fd.ftLastWriteTime;

        data.namePool.append(fd.cFileName, nameLen);
        data.lowerNamePool.append(lowName);
        data.entries.push_back(e);

        if (isDir && !isReparse && outSubDirs) {
            outSubDirs->push_back(JoinPath(cleanDir, fd.cFileName));
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
}

void NameIndex::BuildFromRoots(const std::vector<std::wstring>& roots,
                               bool skipNoisySystemDirs,
                               size_t maxEntries) {
    IndexData next;
    std::unordered_map<std::wstring, uint32_t> dirMap;
    std::unordered_set<std::wstring> seenDirs;
    std::deque<std::wstring> queue;

    for (const auto& r : roots) {
        std::wstring clean = StripTrailingSlash(r);
        DWORD attr = GetFileAttributesW(clean.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) continue;
        std::wstring low = ToLowerW(clean);
        if (seenDirs.insert(low).second) {
            queue.push_back(std::move(clean));
        }
    }

    // Record current USN cursors BEFORE crawling so changes during crawl are caught on next sync.
    auto drives = GetFixedNtfsDrives();
    for (wchar_t d : drives) {
        VolumeCursor cur;
        if (QueryVolumeUsnCursor(d, cur)) {
            next.cursors.push_back(cur);
        }
    }

    std::vector<std::wstring> subDirs;
    subDirs.reserve(64);
    while (!queue.empty() && next.entries.size() < maxEntries) {
        std::wstring curDir = std::move(queue.front());
        queue.pop_front();
        subDirs.clear();
        AddDirEntries(next, dirMap, curDir, skipNoisySystemDirs, maxEntries, &subDirs);
        for (auto& sd : subDirs) {
            std::wstring low = ToLowerW(sd);
            if (seenDirs.insert(low).second) {
                queue.push_back(std::move(sd));
            }
        }
    }

    {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_data = std::move(next);
    }
    m_ready.store(true, std::memory_order_release);
    m_lastSyncTickMs.store(GetTickCount64(), std::memory_order_release);
}

bool NameIndex::QueryVolumeUsnCursor(wchar_t driveLetter, VolumeCursor& outCursor, DWORD* outErr) {
    outCursor = {};
    if (outErr) *outErr = 0;
    if (!IsNtfsFixedDrive(driveLetter)) return false;

    HANDLE hVol = OpenVolumeUnprivileged(driveLetter);
    if (hVol == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = GetLastError();
        return false;
    }

    USN_JOURNAL_DATA jd{};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(hVol, FSCTL_QUERY_USN_JOURNAL,
                              nullptr, 0, &jd, sizeof(jd), &bytes, nullptr);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(hVol);

    if (!ok) {
        if (outErr) *outErr = err;
        return false;
    }

    outCursor.letter = static_cast<wchar_t>(towupper(driveLetter));
    outCursor.journalId = jd.UsnJournalID;
    outCursor.nextUsn = jd.NextUsn;
    return true;
}

UsnSyncStats NameIndex::SyncVolumeUsnDelta(wchar_t driveLetter,
                                           const std::wstring& scopePrefix,
                                           bool onlyExistingDirsOrScope) {
    UsnSyncStats stats;
    wchar_t up = static_cast<wchar_t>(towupper(driveLetter));
    if (!IsNtfsFixedDrive(up)) return stats;

    HANDLE hVol = OpenVolumeUnprivileged(up);
    if (hVol == INVALID_HANDLE_VALUE) {
        stats.lastError = GetLastError();
        return stats;
    }
    stats.volumeOpened = true;

    USN_JOURNAL_DATA jd{};
    DWORD bytes = 0;
    if (!DeviceIoControl(hVol, FSCTL_QUERY_USN_JOURNAL,
                         nullptr, 0, &jd, sizeof(jd), &bytes, nullptr)) {
        stats.lastError = GetLastError();
        CloseHandle(hVol);
        return stats;
    }
    stats.queryOk = true;

    VolumeCursor saved{};
    bool hasSaved = false;
    {
        std::shared_lock<std::shared_mutex> lock(m_mu);
        for (const auto& c : m_data.cursors) {
            if (c.letter == up) {
                saved = c;
                hasSaved = true;
                break;
            }
        }
    }

    if (!hasSaved || saved.journalId != jd.UsnJournalID || saved.nextUsn < jd.LowestValidUsn) {
        // Journal changed or wrapped; record current cursor and report failure so caller knows.
        CloseHandle(hVol);
        return stats;
    }

    READ_USN_JOURNAL_DATA ruj{};
    ruj.StartUsn = saved.nextUsn;
    ruj.ReasonMask = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE |
                     USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME |
                     USN_REASON_CLOSE;
    ruj.ReturnOnlyOnClose = FALSE;
    ruj.Timeout = 0;
    ruj.BytesToWaitFor = 0;
    ruj.UsnJournalID = jd.UsnJournalID;

    std::vector<BYTE> buf(64 * 1024);
    std::unordered_set<DWORDLONG> changedParentFrns;
    int64_t latestUsn = saved.nextUsn;

    for (int iter = 0; iter < 512; iter++) {
        bytes = 0;
        BOOL ok = DeviceIoControl(hVol, FSCTL_READ_UNPRIVILEGED_USN_JOURNAL,
                                  &ruj, sizeof(ruj), buf.data(), static_cast<DWORD>(buf.size()),
                                  &bytes, nullptr);
        if (!ok) {
            stats.lastError = GetLastError();
            if (stats.lastError == ERROR_HANDLE_EOF) {
                stats.readOk = true;
            }
            break;
        }
        stats.readOk = true;
        if (bytes < sizeof(USN)) break;

        USN nextStart = *reinterpret_cast<const USN*>(buf.data());
        if (bytes == sizeof(USN)) {
            latestUsn = std::max(latestUsn, static_cast<int64_t>(nextStart));
            break;
        }

        size_t offset = sizeof(USN);
        while (offset + sizeof(USN_RECORD) <= bytes) {
            const auto* rec = reinterpret_cast<const USN_RECORD*>(buf.data() + offset);
            if (rec->RecordLength == 0 || offset + rec->RecordLength > bytes) break;
            if (rec->MajorVersion == 2) {
                stats.recordsSeen++;
                changedParentFrns.insert(rec->ParentFileReferenceNumber);
            }
            offset += rec->RecordLength;
        }

        latestUsn = std::max(latestUsn, static_cast<int64_t>(nextStart));
        if (nextStart >= jd.NextUsn || nextStart <= ruj.StartUsn) break;
        ruj.StartUsn = nextStart;
    }

    if (!stats.readOk) {
        CloseHandle(hVol);
        return stats;
    }

    std::wstring lowScope = ToLowerW(StripTrailingSlash(scopePrefix));
    std::unordered_set<std::wstring> changedDirs;
    for (DWORDLONG frn : changedParentFrns) {
        std::wstring dirPath;
        if (ResolveFrnToPath(hVol, frn, dirPath)) {
            std::wstring lowDir = ToLowerW(dirPath);
            if (!lowScope.empty()) {
                std::wstring scopePfx = (lowScope.back() == L'\\') ? lowScope : (lowScope + L"\\");
                if (lowDir != lowScope && lowDir.rfind(scopePfx, 0) != 0) {
                    continue;
                }
            }
            changedDirs.insert(dirPath);
        }
    }
    CloseHandle(hVol);

    stats.changedDirs = changedDirs.size();

    // Rebuild index cleanly with replaced entries for changed directories only.
    std::unique_lock<std::shared_mutex> lock(m_mu);
    if (!changedDirs.empty()) {
        std::unordered_set<std::wstring> existingLowDirs(m_data.lowerDirs.begin(), m_data.lowerDirs.end());
        std::unordered_set<std::wstring> dirtyLowDirs;
        std::vector<std::wstring> dirsToRescan;

        for (const auto& d : changedDirs) {
            std::wstring low = ToLowerW(d);
            if (onlyExistingDirsOrScope && lowScope.empty() && existingLowDirs.find(low) == existingLowDirs.end()) {
                continue;
            }
            dirtyLowDirs.insert(low);
            if (GetFileAttributesW(d.c_str()) != INVALID_FILE_ATTRIBUTES) {
                dirsToRescan.push_back(d);
            }
        }

        if (!dirtyLowDirs.empty()) {
            IndexData rebuilt;
            rebuilt.cursors = m_data.cursors;
            std::unordered_map<std::wstring, uint32_t> newDirMap;
            rebuilt.dirs.reserve(m_data.dirs.size() + dirsToRescan.size());
            rebuilt.lowerDirs.reserve(m_data.lowerDirs.size() + dirsToRescan.size());
            rebuilt.entries.reserve(m_data.entries.size());
            rebuilt.namePool.reserve(m_data.namePool.size());
            rebuilt.lowerNamePool.reserve(m_data.lowerNamePool.size());

            // Copy all entries from untouched directories.
            for (const auto& e : m_data.entries) {
                if (e.dirIdx >= m_data.lowerDirs.size()) continue;
                const std::wstring& lowD = m_data.lowerDirs[e.dirIdx];
                if (dirtyLowDirs.find(lowD) != dirtyLowDirs.end()) continue;

                uint32_t newDirIdx = 0;
                auto it = newDirMap.find(lowD);
                if (it != newDirMap.end()) {
                    newDirIdx = it->second;
                } else {
                    newDirIdx = static_cast<uint32_t>(rebuilt.dirs.size());
                    rebuilt.dirs.push_back(m_data.dirs[e.dirIdx]);
                    rebuilt.lowerDirs.push_back(lowD);
                    newDirMap.emplace(lowD, newDirIdx);
                }

                IndexEntry ne = e;
                ne.dirIdx = newDirIdx;
                ne.nameOff = static_cast<uint32_t>(rebuilt.namePool.size());
                rebuilt.namePool.append(m_data.namePool, e.nameOff, e.nameLen);
                rebuilt.lowerNamePool.append(m_data.lowerNamePool, e.nameOff, e.nameLen);
                rebuilt.entries.push_back(ne);
            }

            size_t beforeRescan = rebuilt.entries.size();
            for (const auto& d : dirsToRescan) {
                AddDirEntries(rebuilt, newDirMap, d, lowScope.empty(), 2000000, nullptr);
            }
            stats.reindexedEntries = rebuilt.entries.size() - beforeRescan;
            m_data = std::move(rebuilt);
        }
    }

    for (auto& c : m_data.cursors) {
        if (c.letter == up) {
            c.nextUsn = latestUsn;
            break;
        }
    }
    m_lastSyncTickMs.store(GetTickCount64(), std::memory_order_release);
    return stats;
}

bool NameIndex::LoadFromFile(const std::wstring& filePath) {
    if (filePath.empty()) return false;
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    auto readExact = [&](void* dst, DWORD cb) -> bool {
        BYTE* p = static_cast<BYTE*>(dst);
        DWORD total = 0;
        while (total < cb) {
            DWORD got = 0;
            if (!ReadFile(hFile, p + total, cb - total, &got, nullptr) || got == 0) return false;
            total += got;
        }
        return true;
    };

    IndexFileHeader hdr{};
    if (!readExact(&hdr, sizeof(hdr)) || hdr.magic != kIndexMagic || hdr.version != kIndexVersion) {
        CloseHandle(hFile);
        return false;
    }

    IndexData loaded;
    loaded.cursors.resize(hdr.cursorCount);
    if (hdr.cursorCount > 0 &&
        !readExact(loaded.cursors.data(), static_cast<DWORD>(hdr.cursorCount * sizeof(VolumeCursor)))) {
        CloseHandle(hFile);
        return false;
    }

    loaded.dirs.reserve(hdr.dirCount);
    loaded.lowerDirs.reserve(hdr.dirCount);
    for (uint32_t i = 0; i < hdr.dirCount; i++) {
        uint32_t len = 0;
        if (!readExact(&len, sizeof(len)) || len > 32768) {
            CloseHandle(hFile);
            return false;
        }
        std::wstring d(len, L'\0');
        if (len > 0 && !readExact(d.data(), len * sizeof(wchar_t))) {
            CloseHandle(hFile);
            return false;
        }
        loaded.lowerDirs.push_back(ToLowerW(d));
        loaded.dirs.push_back(std::move(d));
    }

    loaded.entries.resize(hdr.entryCount);
    if (hdr.entryCount > 0 &&
        !readExact(loaded.entries.data(), static_cast<DWORD>(hdr.entryCount * sizeof(IndexEntry)))) {
        CloseHandle(hFile);
        return false;
    }

    loaded.namePool.resize(hdr.namePoolChars);
    if (hdr.namePoolChars > 0 &&
        !readExact(loaded.namePool.data(), hdr.namePoolChars * sizeof(wchar_t))) {
        CloseHandle(hFile);
        return false;
    }
    CloseHandle(hFile);

    loaded.lowerNamePool = loaded.namePool;
    for (auto& c : loaded.lowerNamePool) c = static_cast<wchar_t>(std::towlower(c));

    {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_data = std::move(loaded);
    }
    m_ready.store(true, std::memory_order_release);
    return true;
}

bool NameIndex::SaveToFile(const std::wstring& filePath) const {
    if (filePath.empty()) return false;
    size_t slash = filePath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        CreateDirectoryW(filePath.substr(0, slash).c_str(), nullptr);
    }

    std::wstring tmp = filePath + L".tmp." + std::to_wstring(GetCurrentThreadId());
    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    auto writeExact = [&](const void* src, size_t cb) -> bool {
        const BYTE* p = static_cast<const BYTE*>(src);
        size_t total = 0;
        while (total < cb) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(cb - total, 64 * 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(hFile, p + total, chunk, &written, nullptr) || written == 0) return false;
            total += written;
        }
        return true;
    };

    bool ok = false;
    {
        std::shared_lock<std::shared_mutex> lock(m_mu);
        IndexFileHeader hdr{};
        hdr.magic = kIndexMagic;
        hdr.version = kIndexVersion;
        hdr.cursorCount = static_cast<uint32_t>(m_data.cursors.size());
        hdr.dirCount = static_cast<uint32_t>(m_data.dirs.size());
        hdr.entryCount = static_cast<uint32_t>(m_data.entries.size());
        hdr.namePoolChars = static_cast<uint32_t>(m_data.namePool.size());

        ok = writeExact(&hdr, sizeof(hdr));
        if (ok && hdr.cursorCount > 0) {
            ok = writeExact(m_data.cursors.data(), hdr.cursorCount * sizeof(VolumeCursor));
        }
        if (ok) {
            for (const auto& d : m_data.dirs) {
                uint32_t len = static_cast<uint32_t>(d.size());
                if (!writeExact(&len, sizeof(len)) ||
                    (len > 0 && !writeExact(d.data(), len * sizeof(wchar_t)))) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && hdr.entryCount > 0) {
            ok = writeExact(m_data.entries.data(), hdr.entryCount * sizeof(IndexEntry));
        }
        if (ok && hdr.namePoolChars > 0) {
            ok = writeExact(m_data.namePool.data(), hdr.namePoolChars * sizeof(wchar_t));
        }
    }

    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), filePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

void NameIndex::RunBackgroundUpdate() {
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    std::wstring indexPath = GetIndexFilePath();
    bool loaded = false;
    if (!m_ready.load(std::memory_order_acquire)) {
        loaded = LoadFromFile(indexPath);
    } else {
        loaded = true;
    }

    if (loaded) {
        bool anyNeedFull = false;
        auto drives = GetFixedNtfsDrives();
        for (wchar_t d : drives) {
            UsnSyncStats s = SyncVolumeUsnDelta(d);
            if (s.queryOk && !s.readOk) {
                anyNeedFull = true;
            }
        }
        if (!anyNeedFull) {
            SaveToFile(indexPath);
            m_syncing.store(false, std::memory_order_release);
            return;
        }
    }

    // Build initial index from user profile + all fixed drives.
    std::vector<std::wstring> roots;
    PWSTR prof = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &prof)) && prof) {
        roots.emplace_back(prof);
        CoTaskMemFree(prof);
    }
    for (wchar_t d : GetFixedNtfsDrives()) {
        WCHAR root[4] = {d, L':', L'\\', L'\0'};
        roots.emplace_back(root);
    }

    BuildFromRoots(roots, true, 1200000);
    SaveToFile(indexPath);
    m_syncing.store(false, std::memory_order_release);
}

void NameIndex::EnsureStartedAsync() {
    bool expected = false;
    if (!m_started.compare_exchange_strong(expected, true)) return;
    bool syncExp = false;
    if (!m_syncing.compare_exchange_strong(syncExp, true)) return;

    std::thread([this]() {
        RunBackgroundUpdate();
    }).detach();
}

void NameIndex::TriggerRefreshIfStale(uint64_t minIntervalMs) {
    if (!m_ready.load(std::memory_order_acquire)) {
        EnsureStartedAsync();
        return;
    }
    uint64_t now = GetTickCount64();
    uint64_t last = m_lastSyncTickMs.load(std::memory_order_acquire);
    if (now - last < minIntervalMs) return;

    bool expected = false;
    if (!m_syncing.compare_exchange_strong(expected, true)) return;

    std::thread([this]() {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        bool changed = false;
        for (wchar_t d : GetFixedNtfsDrives()) {
            UsnSyncStats s = SyncVolumeUsnDelta(d);
            if (s.changedDirs > 0) changed = true;
        }
        if (changed) {
            SaveToFile(GetIndexFilePath());
        }
        m_syncing.store(false, std::memory_order_release);
    }).detach();
}

std::vector<SearchHit> NameIndex::Search(const std::wstring& query,
                                         const std::wstring& scopePrefix,
                                         const volatile LONG* cancelGen,
                                         LONG expectedGen,
                                         size_t maxHits,
                                         bool includeHidden) const {
    std::vector<SearchHit> out;
    if (maxHits == 0) return out;
    std::vector<std::wstring> words = SplitWordsLower(query);
    if (words.empty()) return out;

    const std::wstring trimmedLow = ToLowerW(query);
    const bool hasDot = query.find(L'.') != std::wstring::npos;
    std::wstring lowScope = ToLowerW(StripTrailingSlash(scopePrefix));
    if (!lowScope.empty() && lowScope.back() != L'\\') lowScope.push_back(L'\\');
    std::wstring lowScopeNoSlash = lowScope.empty() ? L"" : StripTrailingSlash(lowScope);

    std::shared_lock<std::shared_mutex> lock(m_mu);
    if (m_data.entries.empty()) return out;

    std::vector<uint8_t> dirAllowed;
    if (!lowScope.empty()) {
        dirAllowed.assign(m_data.lowerDirs.size(), 0);
        for (size_t i = 0; i < m_data.lowerDirs.size(); i++) {
            const auto& ld = m_data.lowerDirs[i];
            if (ld == lowScopeNoSlash || ld.rfind(lowScope, 0) == 0) {
                dirAllowed[i] = 1;
            }
        }
    }

    const wchar_t* lowPool = m_data.lowerNamePool.c_str();
    const wchar_t* origPool = m_data.namePool.c_str();
    const size_t capRaw = std::max<size_t>(maxHits * 4, 256);

    struct Candidate {
        size_t entryIdx;
        int score;
        int depth;
    };
    std::vector<Candidate> cands;
    cands.reserve(std::min<size_t>(capRaw, 512));

    const size_t total = m_data.entries.size();
    for (size_t i = 0; i < total; i++) {
        if ((i & 4095u) == 0u && cancelGen &&
            InterlockedCompareExchange(const_cast<volatile LONG*>(cancelGen), 0, 0) != expectedGen) {
            return {};
        }

        const auto& e = m_data.entries[i];
        if (!includeHidden && (e.flags & 2u)) continue;
        if (!dirAllowed.empty() && (e.dirIdx >= dirAllowed.size() || !dirAllowed[e.dirIdx])) continue;

        const wchar_t* lowName = lowPool + e.nameOff;
        bool ok = true;
        for (const auto& w : words) {
            if (!IsLowMatch(lowName, e.nameLen, w)) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;

        std::wstring_view lv(lowName, e.nameLen);
        bool isDir = (e.flags & 1u) != 0;
        int score = 60;
        if (lv == trimmedLow || StemLower(std::wstring(lv), isDir) == trimmedLow) score += 40;
        if (lv.rfind(words[0], 0) == 0) score += 20;
        if (!isDir && hasDot) score += 8;
        int depth = CountPathDepth(m_data.dirs[e.dirIdx]);
        if (depth <= 4) score += (5 - depth) * 3;

        cands.push_back({i, score, depth});
        if (cands.size() >= capRaw * 2 && score >= 100) {
            // Keep running even for exact matches, bounded below.
        }
        if (cands.size() >= 4096) break;
    }

    if (cands.empty()) return out;

    auto cmp = [&](const Candidate& a, const Candidate& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.depth != b.depth) return a.depth < b.depth;
        const auto& ea = m_data.entries[a.entryIdx];
        const auto& eb = m_data.entries[b.entryIdx];
        LONG ft = CompareFileTime(&ea.mtime, &eb.mtime);
        if (ft != 0) return ft > 0;
        return a.entryIdx < b.entryIdx;
    };

    size_t keep = std::min(cands.size(), maxHits);
    std::partial_sort(cands.begin(), cands.begin() + keep, cands.end(), cmp);
    cands.resize(keep);

    out.reserve(keep);
    for (const auto& c : cands) {
        const auto& e = m_data.entries[c.entryIdx];
        SearchHit hit;
        hit.name.assign(origPool + e.nameOff, e.nameLen);
        hit.dir = m_data.dirs[e.dirIdx];
        hit.fullPath = JoinPath(hit.dir, hit.name);
        hit.sizeBytes = e.sizeBytes;
        hit.mtime = e.mtime;
        hit.isDir = (e.flags & 1u) != 0;
        hit.score = c.score;
        out.push_back(std::move(hit));
    }
    return out;
}

}  // namespace usnindex
