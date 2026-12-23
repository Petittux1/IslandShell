#include "usn_index.h"

#include <shlobj.h>
#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <deque>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace usnindex {
namespace {

constexpr uint32_t kIndexMagic = 0x58494E4Du;  // "MNIX"
constexpr uint32_t kIndexVersionV1 = 1u;
constexpr uint32_t kIndexVersionV2 = 2u;

#pragma pack(push, 1)
struct IndexFileHeaderV1 {
    uint32_t magic;
    uint32_t version;
    uint32_t cursorCount;
    uint32_t dirCount;
    uint32_t entryCount;
    uint32_t namePoolChars;
};

struct IndexFileHeaderV2 {
    uint32_t magic;
    uint32_t version;
    uint32_t cursorCount;
    uint32_t dirCount;
    uint32_t entryCount;
    uint32_t reserved0;
    uint64_t cursorsOffset;
    uint64_t dirsOffset;
    uint64_t entriesOffset;
    uint64_t dirPoolOffset;
    uint64_t dirPoolBytes;
    uint64_t namePoolOffset;
    uint64_t namePoolBytes;
};
#pragma pack(pop)

static_assert(sizeof(IndexFileHeaderV2) == 80, "IndexFileHeaderV2 must be 80 bytes");

inline uint64_t AlignUp8(uint64_t v) {
    return (v + 7ull) & ~7ull;
}

inline unsigned char AsciiLower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

inline wchar_t CharLowerOneW(wchar_t c) {
    if (c < 0x80) return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
    return static_cast<wchar_t>(reinterpret_cast<uintptr_t>(CharLowerW(reinterpret_cast<LPWSTR>(static_cast<uintptr_t>(c)))));
}

inline wchar_t CharUpperOneW(wchar_t c) {
    if (c < 0x80) return (c >= L'a' && c <= L'z') ? static_cast<wchar_t>(c - (L'a' - L'A')) : c;
    return static_cast<wchar_t>(reinterpret_cast<uintptr_t>(CharUpperW(reinterpret_cast<LPWSTR>(static_cast<uintptr_t>(c)))));
}

std::wstring ToLowerW(std::wstring s) {
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

std::string WideToUtf8(const wchar_t* s, size_t len) {
    if (!s || len == 0) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(len), out.data(), need, nullptr, nullptr);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    return WideToUtf8(s.data(), s.size());
}

std::wstring Utf8ToWide(const char* s, size_t len) {
    if (!s || len == 0) return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), out.data(), need);
    return out;
}

int Utf8ToWideStack(const char* s, size_t len, wchar_t* buf, int cap) {
    if (!s || len == 0 || cap <= 0) return 0;
    return MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), buf, cap);
}

std::string AsciiLowerUtf8(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(AsciiLower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool HasNonAsciiBytes(const char* s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (static_cast<unsigned char>(s[i]) >= 0x80u) return true;
    }
    return false;
}

bool HasCasedNonAsciiW(const std::wstring& s) {
    for (wchar_t c : s) {
        if (c >= 0x80 && CharUpperOneW(c) != CharLowerOneW(c)) return true;
    }
    return false;
}

struct QueryWord {
    std::string utf8Low;
    std::wstring wideLow;
    bool hasCasedNonAscii = false;
};

QueryWord MakeQueryWord(const std::wstring& rawLow) {
    QueryWord qw;
    qw.wideLow = rawLow;
    qw.hasCasedNonAscii = HasCasedNonAsciiW(rawLow);
    qw.utf8Low = AsciiLowerUtf8(WideToUtf8(rawLow));
    return qw;
}

bool WideContainsLower(const wchar_t* hay, size_t hayLen, const std::wstring& needleLow) {
    if (needleLow.empty()) return true;
    if (needleLow.size() > hayLen) return false;
    const wchar_t first = needleLow[0];
    const size_t limit = hayLen - needleLow.size();
    for (size_t i = 0; i <= limit; i++) {
        if (hay[i] == first &&
            (needleLow.size() == 1 || wmemcmp(hay + i, needleLow.c_str(), needleLow.size()) == 0)) {
            return true;
        }
    }
    return false;
}

bool Utf8ContainsFastAsciiCI(const char* hay, size_t hayLen, const char* needleLow, size_t needleLen) {
    if (needleLen == 0) return true;
    if (needleLen > hayLen) return false;
    const unsigned char first = static_cast<unsigned char>(needleLow[0]);
    const size_t limit = hayLen - needleLen;
    for (size_t i = 0; i <= limit; i++) {
        if (AsciiLower(static_cast<unsigned char>(hay[i])) == first) {
            bool match = true;
            for (size_t j = 1; j < needleLen; j++) {
                if (AsciiLower(static_cast<unsigned char>(hay[i + j])) !=
                    static_cast<unsigned char>(needleLow[j])) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
    }
    return false;
}

bool Utf8ContainsCI(const char* hay, size_t hayLen, const QueryWord& qw) {
    if (!qw.hasCasedNonAscii) {
        return Utf8ContainsFastAsciiCI(hay, hayLen, qw.utf8Low.data(), qw.utf8Low.size());
    }
    if (!HasNonAsciiBytes(hay, hayLen)) return false;

    wchar_t stackBuf[512];
    if (hayLen <= 512) {
        int wn = Utf8ToWideStack(hay, hayLen, stackBuf, 512);
        if (wn <= 0) return false;
        CharLowerBuffW(stackBuf, static_cast<DWORD>(wn));
        return WideContainsLower(stackBuf, static_cast<size_t>(wn), qw.wideLow);
    }
    std::wstring w = ToLowerW(Utf8ToWide(hay, hayLen));
    return WideContainsLower(w.data(), w.size(), qw.wideLow);
}

bool Utf8EqualsCI(const char* hay, size_t hayLen, const QueryWord& qw) {
    if (!qw.hasCasedNonAscii) {
        if (hayLen != qw.utf8Low.size()) return false;
        for (size_t i = 0; i < hayLen; i++) {
            if (AsciiLower(static_cast<unsigned char>(hay[i])) !=
                static_cast<unsigned char>(qw.utf8Low[i])) {
                return false;
            }
        }
        return true;
    }
    if (!HasNonAsciiBytes(hay, hayLen)) return false;
    std::wstring w = ToLowerW(Utf8ToWide(hay, hayLen));
    return w == qw.wideLow;
}

bool Utf8StartsWithCI(const char* hay, size_t hayLen, const QueryWord& qw) {
    if (!qw.hasCasedNonAscii) {
        if (hayLen < qw.utf8Low.size()) return false;
        for (size_t i = 0; i < qw.utf8Low.size(); i++) {
            if (AsciiLower(static_cast<unsigned char>(hay[i])) !=
                static_cast<unsigned char>(qw.utf8Low[i])) {
                return false;
            }
        }
        return true;
    }
    if (!HasNonAsciiBytes(hay, hayLen)) return false;
    wchar_t stackBuf[512];
    if (hayLen <= 512) {
        int wn = Utf8ToWideStack(hay, hayLen, stackBuf, 512);
        if (wn <= 0 || static_cast<size_t>(wn) < qw.wideLow.size()) return false;
        CharLowerBuffW(stackBuf, static_cast<DWORD>(wn));
        for (size_t k = 0; k < qw.wideLow.size(); k++) {
            if (stackBuf[k] != qw.wideLow[k]) return false;
        }
        return true;
    }
    std::wstring w = ToLowerW(Utf8ToWide(hay, hayLen));
    return w.rfind(qw.wideLow, 0) == 0;
}

bool Utf8DirMatchesScope(const char* dir, size_t dirLen,
                         const QueryWord& scopeNoSlash,
                         const QueryWord& scopeWithSlash) {
    return Utf8EqualsCI(dir, dirLen, scopeNoSlash) || Utf8StartsWithCI(dir, dirLen, scopeWithSlash);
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

std::wstring DirOfPath(const std::wstring& p) {
    size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? L"" : p.substr(0, slash);
}

std::wstring BaseNameOfPath(const std::wstring& p) {
    size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? p : p.substr(slash + 1);
}

std::vector<QueryWord> SplitQueryWords(const std::wstring& q) {
    std::vector<QueryWord> words;
    size_t i = 0;
    while (i < q.size()) {
        while (i < q.size() && iswspace(q[i])) i++;
        if (i >= q.size()) break;
        size_t j = i;
        while (j < q.size() && !iswspace(q[j])) j++;
        words.push_back(MakeQueryWord(ToLowerW(q.substr(i, j - i))));
        i = j;
    }
    return words;
}

std::wstring StemLower(const std::wstring& lowName, bool isDir) {
    if (isDir) return lowName;
    size_t dot = lowName.rfind(L'.');
    return (dot == std::wstring::npos || dot == 0) ? lowName : lowName.substr(0, dot);
}

uint16_t CountPathDepthUtf8(const char* dir, size_t len) {
    uint16_t d = 0;
    for (size_t i = 0; i < len; i++) {
        if (dir[i] == '\\' && d < 0xFFFFu) d++;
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

bool CursorsEqual(const std::vector<VolumeCursor>& a, const VolumeCursor* b, uint32_t bCount) {
    if (a.size() != bCount) return false;
    if (bCount == 0) return true;
    return std::memcmp(a.data(), b, bCount * sizeof(VolumeCursor)) == 0;
}

bool WriteExact(HANDLE hFile, const void* src, size_t cb) {
    const uint8_t* p = static_cast<const uint8_t*>(src);
    size_t total = 0;
    while (total < cb) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(cb - total, 64 * 1024 * 1024));
        DWORD written = 0;
        if (!WriteFile(hFile, p + total, chunk, &written, nullptr) || written == 0) return false;
        total += written;
    }
    return true;
}

bool WritePadZeros(HANDLE hFile, size_t padBytes) {
    if (padBytes == 0) return true;
    uint8_t zeros[16]{};
    while (padBytes > 0) {
        size_t n = std::min<size_t>(padBytes, sizeof(zeros));
        if (!WriteExact(hFile, zeros, n)) return false;
        padBytes -= n;
    }
    return true;
}

bool ReadExact(HANDLE hFile, void* dst, DWORD cb) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    DWORD total = 0;
    while (total < cb) {
        DWORD got = 0;
        if (!ReadFile(hFile, p + total, cb - total, &got, nullptr) || got == 0) return false;
        total += got;
    }
    return true;
}

struct DirSpanPod {
    uint32_t off;
    uint16_t len;
    uint16_t depth;
};

struct EntryPod {
    uint32_t dirIdx;
    uint32_t nameOff;
    uint16_t nameLen;
    uint16_t flags;
    uint32_t pad;
    uint64_t sizeBytes;
    FILETIME mtime;
};

static_assert(sizeof(DirSpanPod) == 8, "DirSpanPod size mismatch");
static_assert(sizeof(EntryPod) == 32, "EntryPod size mismatch");

struct BuilderData {
    std::vector<VolumeCursor> cursors;
    std::vector<DirSpanPod> dirs;
    std::vector<EntryPod> entries;
    std::string dirPool;
    std::string namePool;

    void ClearAndShrink() {
        std::vector<VolumeCursor>().swap(cursors);
        std::vector<DirSpanPod>().swap(dirs);
        std::vector<EntryPod>().swap(entries);
        std::string().swap(dirPool);
        std::string().swap(namePool);
    }
};

uint32_t AddDirUtf8(BuilderData& b,
                    std::unordered_map<std::string, uint32_t>& dirMap,
                    const std::string& utf8Dir,
                    const std::string& asciiLowDir,
                    bool* outAdded = nullptr) {
    auto it = dirMap.find(asciiLowDir);
    if (it != dirMap.end()) {
        if (outAdded) *outAdded = false;
        return it->second;
    }
    if (utf8Dir.size() > 0xFFFFu || b.dirPool.size() > 0xFFFFFFFFull) {
        if (outAdded) *outAdded = false;
        return UINT32_MAX;
    }
    uint32_t idx = static_cast<uint32_t>(b.dirs.size());
    DirSpanPod sp{};
    sp.off = static_cast<uint32_t>(b.dirPool.size());
    sp.len = static_cast<uint16_t>(utf8Dir.size());
    sp.depth = CountPathDepthUtf8(utf8Dir.data(), utf8Dir.size());
    b.dirPool.append(utf8Dir);
    b.dirs.push_back(sp);
    dirMap.emplace(asciiLowDir, idx);
    if (outAdded) *outAdded = true;
    return idx;
}

void AddDirEntriesBuilder(BuilderData& b,
                          std::unordered_map<std::string, uint32_t>& dirMap,
                          const std::wstring& dirPath,
                          bool skipNoisy,
                          size_t maxEntries,
                          std::vector<std::wstring>* outSubDirs) {
    if (b.entries.size() >= maxEntries) return;
    std::wstring cleanDir = StripTrailingSlash(dirPath);
    std::wstring lowDir = ToLowerW(cleanDir);
    if (skipNoisy && ShouldSkipFullPath(lowDir)) return;

    std::wstring pattern = JoinPath(cleanDir, L"*");
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                    FindExSearchNameMatch, nullptr,
                                    FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return;

    std::string utf8Dir = WideToUtf8(cleanDir);
    std::string lowDirUtf8 = AsciiLowerUtf8(WideToUtf8(lowDir));
    uint32_t dirIdx = AddDirUtf8(b, dirMap, utf8Dir, lowDirUtf8);
    if (dirIdx == UINT32_MAX) {
        FindClose(hFind);
        return;
    }

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (b.entries.size() >= maxEntries) break;

        size_t wlen = wcslen(fd.cFileName);
        if (wlen == 0 || wlen > 0xFFFFu) continue;

        const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool isHidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        const bool isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;

        if (isDir && skipNoisy) {
            std::wstring lowName(fd.cFileName, wlen);
            for (auto& c : lowName) c = static_cast<wchar_t>(std::towlower(c));
            if (lowName == L"$recycle.bin" || lowName == L"system volume information" ||
                lowName == L"node_modules" || lowName == L".git" || lowName == L".hg" ||
                lowName == L".svn" || lowName == L"__pycache__" || lowName == L".venv" ||
                lowName == L".cache" || lowName == L"recovery" || lowName == L"perflogs") {
                continue;
            }
        }

        std::string utf8Name = WideToUtf8(fd.cFileName, wlen);
        if (utf8Name.empty() || utf8Name.size() > 0xFFFFu) continue;
        if (b.namePool.size() + utf8Name.size() > 0xFFFFFFFFull) break;

        EntryPod e{};
        e.dirIdx = dirIdx;
        e.nameOff = static_cast<uint32_t>(b.namePool.size());
        e.nameLen = static_cast<uint16_t>(utf8Name.size());
        e.flags = static_cast<uint16_t>((isDir ? 1u : 0u) | (isHidden ? 2u : 0u));
        e.pad = 0;
        ULARGE_INTEGER sz{};
        sz.LowPart = fd.nFileSizeLow;
        sz.HighPart = fd.nFileSizeHigh;
        e.sizeBytes = isDir ? 0 : sz.QuadPart;
        e.mtime = fd.ftLastWriteTime;

        b.namePool.append(utf8Name);
        b.entries.push_back(e);

        if (isDir && !isReparse && outSubDirs) {
            outSubDirs->push_back(JoinPath(cleanDir, fd.cFileName));
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
}

std::vector<uint8_t> SerializeBuilderToV2Bytes(const BuilderData& b) {
    IndexFileHeaderV2 hdr{};
    hdr.magic = kIndexMagic;
    hdr.version = kIndexVersionV2;
    hdr.cursorCount = static_cast<uint32_t>(b.cursors.size());
    hdr.dirCount = static_cast<uint32_t>(b.dirs.size());
    hdr.entryCount = static_cast<uint32_t>(b.entries.size());
    hdr.reserved0 = 0;

    uint64_t off = AlignUp8(sizeof(IndexFileHeaderV2));
    hdr.cursorsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.cursorCount) * sizeof(VolumeCursor));
    hdr.dirsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.dirCount) * sizeof(DirSpanPod));
    hdr.entriesOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.entryCount) * sizeof(EntryPod));
    hdr.dirPoolOffset = off;
    hdr.dirPoolBytes = b.dirPool.size();
    off = AlignUp8(off + hdr.dirPoolBytes);
    hdr.namePoolOffset = off;
    hdr.namePoolBytes = b.namePool.size();
    const uint64_t totalSize = AlignUp8(off + hdr.namePoolBytes);

    std::vector<uint8_t> buf(static_cast<size_t>(totalSize), 0);
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    if (hdr.cursorCount > 0) {
        std::memcpy(buf.data() + hdr.cursorsOffset, b.cursors.data(),
                    static_cast<size_t>(hdr.cursorCount) * sizeof(VolumeCursor));
    }
    if (hdr.dirCount > 0) {
        std::memcpy(buf.data() + hdr.dirsOffset, b.dirs.data(),
                    static_cast<size_t>(hdr.dirCount) * sizeof(DirSpanPod));
    }
    if (hdr.entryCount > 0) {
        std::memcpy(buf.data() + hdr.entriesOffset, b.entries.data(),
                    static_cast<size_t>(hdr.entryCount) * sizeof(EntryPod));
    }
    if (hdr.dirPoolBytes > 0) {
        std::memcpy(buf.data() + hdr.dirPoolOffset, b.dirPool.data(),
                    static_cast<size_t>(hdr.dirPoolBytes));
    }
    if (hdr.namePoolBytes > 0) {
        std::memcpy(buf.data() + hdr.namePoolOffset, b.namePool.data(),
                    static_cast<size_t>(hdr.namePoolBytes));
    }
    return buf;
}

bool WritePointerFileAtomic(const std::wstring& basePath, const std::wstring& genPath) {
    std::wstring ptrPath = basePath + L".v2ptr";
    std::wstring ptrTmp = ptrPath + L".tmp." + std::to_wstring(GetCurrentThreadId());
    std::string targetUtf8 = WideToUtf8(BaseNameOfPath(genPath));
    HANDLE h = CreateFileW(ptrTmp.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = WriteExact(h, targetUtf8.data(), targetUtf8.size());
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(ptrTmp.c_str());
        return false;
    }
    if (!MoveFileExW(ptrTmp.c_str(), ptrPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(ptrTmp.c_str());
        return false;
    }
    return true;
}

std::wstring MakeV2GenPath(const std::wstring& basePath) {
    static std::atomic<uint32_t> s_seq{0};
    uint32_t seq = s_seq.fetch_add(1, std::memory_order_relaxed);
    return basePath + L".v2." +
           std::to_wstring(GetTickCount64()) + L"_" +
           std::to_wstring(GetCurrentProcessId()) + L"_" +
           std::to_wstring(GetCurrentThreadId()) + L"_" +
           std::to_wstring(seq);
}

bool WriteBuilderToV2File(const BuilderData& b,
                          const std::wstring& basePath,
                          std::wstring& outGenPath) {
    outGenPath.clear();
    if (basePath.empty()) return false;
    std::wstring dir = DirOfPath(basePath);
    if (!dir.empty()) CreateDirectoryW(dir.c_str(), nullptr);

    IndexFileHeaderV2 hdr{};
    hdr.magic = kIndexMagic;
    hdr.version = kIndexVersionV2;
    hdr.cursorCount = static_cast<uint32_t>(b.cursors.size());
    hdr.dirCount = static_cast<uint32_t>(b.dirs.size());
    hdr.entryCount = static_cast<uint32_t>(b.entries.size());
    hdr.reserved0 = 0;

    uint64_t off = AlignUp8(sizeof(IndexFileHeaderV2));
    hdr.cursorsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.cursorCount) * sizeof(VolumeCursor));
    hdr.dirsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.dirCount) * sizeof(DirSpanPod));
    hdr.entriesOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.entryCount) * sizeof(EntryPod));
    hdr.dirPoolOffset = off;
    hdr.dirPoolBytes = b.dirPool.size();
    off = AlignUp8(off + hdr.dirPoolBytes);
    hdr.namePoolOffset = off;
    hdr.namePoolBytes = b.namePool.size();
    const uint64_t totalSize = AlignUp8(off + hdr.namePoolBytes);

    std::wstring genPath = MakeV2GenPath(basePath);
    std::wstring genTmp = genPath + L".tmp";

    HANDLE hFile = CreateFileW(genTmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    bool ok = WriteExact(hFile, &hdr, sizeof(hdr));
    uint64_t curPos = sizeof(hdr);
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.cursorsOffset - curPos));
        curPos = hdr.cursorsOffset;
    }
    if (ok && hdr.cursorCount > 0) {
        size_t cb = static_cast<size_t>(hdr.cursorCount) * sizeof(VolumeCursor);
        ok = WriteExact(hFile, b.cursors.data(), cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.dirsOffset - curPos));
        curPos = hdr.dirsOffset;
    }
    if (ok && hdr.dirCount > 0) {
        size_t cb = static_cast<size_t>(hdr.dirCount) * sizeof(DirSpanPod);
        ok = WriteExact(hFile, b.dirs.data(), cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.entriesOffset - curPos));
        curPos = hdr.entriesOffset;
    }
    if (ok && hdr.entryCount > 0) {
        size_t cb = static_cast<size_t>(hdr.entryCount) * sizeof(EntryPod);
        ok = WriteExact(hFile, b.entries.data(), cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.dirPoolOffset - curPos));
        curPos = hdr.dirPoolOffset;
    }
    if (ok && hdr.dirPoolBytes > 0) {
        ok = WriteExact(hFile, b.dirPool.data(), static_cast<size_t>(hdr.dirPoolBytes));
        curPos += hdr.dirPoolBytes;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.namePoolOffset - curPos));
        curPos = hdr.namePoolOffset;
    }
    if (ok && hdr.namePoolBytes > 0) {
        ok = WriteExact(hFile, b.namePool.data(), static_cast<size_t>(hdr.namePoolBytes));
        curPos += hdr.namePoolBytes;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(totalSize - curPos));
    }

    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(genTmp.c_str());
        return false;
    }
    if (!MoveFileExW(genTmp.c_str(), genPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(genTmp.c_str());
        return false;
    }
    if (!WritePointerFileAtomic(basePath, genPath)) {
        DeleteFileW(genPath.c_str());
        return false;
    }
    outGenPath = std::move(genPath);
    return true;
}

bool ValidateV2Buffer(const uint8_t* base, size_t fileSize, IndexFileHeaderV2& outHdr) {
    if (!base || fileSize < sizeof(IndexFileHeaderV2)) return false;
    std::memcpy(&outHdr, base, sizeof(IndexFileHeaderV2));
    if (outHdr.magic != kIndexMagic || outHdr.version != kIndexVersionV2) return false;

    auto checkRange = [&](uint64_t off, uint64_t bytes) -> bool {
        if (off > fileSize) return false;
        if (bytes > fileSize - off) return false;
        return true;
    };

    if (!checkRange(outHdr.cursorsOffset, static_cast<uint64_t>(outHdr.cursorCount) * sizeof(VolumeCursor))) return false;
    if (!checkRange(outHdr.dirsOffset, static_cast<uint64_t>(outHdr.dirCount) * sizeof(DirSpanPod))) return false;
    if (!checkRange(outHdr.entriesOffset, static_cast<uint64_t>(outHdr.entryCount) * sizeof(EntryPod))) return false;
    if (!checkRange(outHdr.dirPoolOffset, outHdr.dirPoolBytes)) return false;
    if (!checkRange(outHdr.namePoolOffset, outHdr.namePoolBytes)) return false;
    return true;
}

bool ReadLegacyV1IntoBuilder(HANDLE hFile, const IndexFileHeaderV1& hdr, BuilderData& out) {
    out = {};
    out.cursors.resize(hdr.cursorCount);
    if (hdr.cursorCount > 0 &&
        !ReadExact(hFile, out.cursors.data(), static_cast<DWORD>(hdr.cursorCount * sizeof(VolumeCursor)))) {
        return false;
    }

    out.dirs.reserve(hdr.dirCount);
    for (uint32_t i = 0; i < hdr.dirCount; i++) {
        uint32_t len = 0;
        if (!ReadExact(hFile, &len, sizeof(len)) || len > 32768) return false;
        std::wstring d(len, L'\0');
        if (len > 0 && !ReadExact(hFile, d.data(), len * sizeof(wchar_t))) return false;
        std::string u = WideToUtf8(d);
        if (u.size() > 0xFFFFu || out.dirPool.size() > 0xFFFFFFFFull) return false;
        DirSpanPod sp{};
        sp.off = static_cast<uint32_t>(out.dirPool.size());
        sp.len = static_cast<uint16_t>(u.size());
        sp.depth = CountPathDepthUtf8(u.data(), u.size());
        out.dirPool.append(u);
        out.dirs.push_back(sp);
    }

    std::vector<IndexEntry> v1Entries(hdr.entryCount);
    if (hdr.entryCount > 0 &&
        !ReadExact(hFile, v1Entries.data(), static_cast<DWORD>(hdr.entryCount * sizeof(IndexEntry)))) {
        return false;
    }

    std::wstring wNamePool(hdr.namePoolChars, L'\0');
    if (hdr.namePoolChars > 0 &&
        !ReadExact(hFile, wNamePool.data(), hdr.namePoolChars * sizeof(wchar_t))) {
        return false;
    }

    out.entries.reserve(hdr.entryCount);
    out.namePool.reserve(hdr.namePoolChars);  // ASCII-dominated estimate
    for (const auto& e : v1Entries) {
        if (e.dirIdx >= out.dirs.size()) continue;
        if (static_cast<uint64_t>(e.nameOff) + e.nameLen > wNamePool.size()) continue;
        std::string uName = WideToUtf8(wNamePool.data() + e.nameOff, e.nameLen);
        if (uName.empty() || uName.size() > 0xFFFFu) continue;
        if (out.namePool.size() + uName.size() > 0xFFFFFFFFull) break;
        EntryPod ne{};
        ne.dirIdx = e.dirIdx;
        ne.nameOff = static_cast<uint32_t>(out.namePool.size());
        ne.nameLen = static_cast<uint16_t>(uName.size());
        ne.flags = e.flags;
        ne.pad = 0;
        ne.sizeBytes = e.sizeBytes;
        ne.mtime = e.mtime;
        out.namePool.append(uName);
        out.entries.push_back(ne);
    }
    return true;
}

}  // namespace

NameIndex::MappedView::~MappedView() {
    if (base && hMap) {
        UnmapViewOfFile(base);
    }
    if (hMap) {
        CloseHandle(hMap);
    }
    if (hFile != INVALID_HANDLE_VALUE) {
        CloseHandle(hFile);
    }
}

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

std::shared_ptr<const NameIndex::MappedView> NameIndex::GetViewSnapshot(std::vector<VolumeCursor>* outCursors) const {
    std::shared_lock<std::shared_mutex> lock(m_mu);
    if (outCursors) *outCursors = m_cursors;
    return m_view;
}

bool NameIndex::IsReady() const {
    return m_ready.load(std::memory_order_acquire);
}

size_t NameIndex::EntryCount() const {
    auto v = GetViewSnapshot();
    return v ? v->entryCount : 0;
}

size_t NameIndex::DirCount() const {
    auto v = GetViewSnapshot();
    return v ? v->dirCount : 0;
}

std::shared_ptr<NameIndex::MappedView> NameIndex::MapV2File(const std::wstring& v2Path) {
    if (v2Path.empty()) return nullptr;
    HANDLE hFile = CreateFileW(v2Path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return nullptr;

    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart < static_cast<LONGLONG>(sizeof(IndexFileHeaderV2))) {
        CloseHandle(hFile);
        return nullptr;
    }
    const size_t fileSize = static_cast<size_t>(li.QuadPart);

    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMap) {
        CloseHandle(hFile);
        return nullptr;
    }

    const uint8_t* base = static_cast<const uint8_t*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
    if (!base) {
        CloseHandle(hMap);
        CloseHandle(hFile);
        return nullptr;
    }

    IndexFileHeaderV2 hdr{};
    if (!ValidateV2Buffer(base, fileSize, hdr)) {
        UnmapViewOfFile(base);
        CloseHandle(hMap);
        CloseHandle(hFile);
        return nullptr;
    }

    auto view = std::make_shared<MappedView>();
    view->hFile = hFile;
    view->hMap = hMap;
    view->base = base;
    view->fileSize = fileSize;
    view->filePath = v2Path;
    view->cursors = reinterpret_cast<const VolumeCursor*>(base + hdr.cursorsOffset);
    view->cursorCount = hdr.cursorCount;
    view->dirs = reinterpret_cast<const MappedDirSpan*>(base + hdr.dirsOffset);
    view->dirCount = hdr.dirCount;
    view->entries = reinterpret_cast<const MappedEntry*>(base + hdr.entriesOffset);
    view->entryCount = hdr.entryCount;
    view->dirPool = reinterpret_cast<const char*>(base + hdr.dirPoolOffset);
    view->dirPoolBytes = hdr.dirPoolBytes;
    view->namePool = reinterpret_cast<const char*>(base + hdr.namePoolOffset);
    view->namePoolBytes = hdr.namePoolBytes;
    return view;
}

bool NameIndex::ReadPointerFile(const std::wstring& basePath, std::wstring& outTargetPath) {
    outTargetPath.clear();
    std::wstring ptrPath = basePath + L".v2ptr";
    HANDLE h = CreateFileW(ptrPath.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[512]{};
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(h);
    if (!ok || got == 0) return false;
    std::string s(buf, got);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    if (s.empty()) return false;
    std::wstring name = Utf8ToWide(s.data(), s.size());
    if (name.empty() || name.find_first_of(L"\\/") != std::wstring::npos) return false;
    std::wstring dir = DirOfPath(basePath);
    outTargetPath = dir.empty() ? name : (dir + L"\\" + name);
    return true;
}

void NameIndex::CleanupStaleIndexFiles(const std::wstring& basePath, const std::wstring& keepPath) {
    if (basePath.empty()) return;
    std::wstring dir = DirOfPath(basePath);
    std::wstring baseName = BaseNameOfPath(basePath);
    if (dir.empty() || baseName.empty()) return;

    std::wstring pattern = dir + L"\\" + baseName + L"*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    const std::wstring lowBase = ToLowerW(baseName);
    const std::wstring lowTmpPfx = lowBase + L".tmp.";
    const std::wstring lowPtrTmpPfx = lowBase + L".v2ptr.tmp.";
    const std::wstring lowV2Pfx = lowBase + L".v2.";
    const std::wstring lowKeep = ToLowerW(keepPath);

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring fname(fd.cFileName);
        std::wstring lowName = ToLowerW(fname);
        std::wstring full = dir + L"\\" + fname;
        if (!lowKeep.empty() && ToLowerW(full) == lowKeep) continue;

        bool shouldDelete = false;
        if (lowName.rfind(lowTmpPfx, 0) == 0 || lowName.rfind(lowPtrTmpPfx, 0) == 0) {
            shouldDelete = true;
        } else if (lowName.rfind(lowV2Pfx, 0) == 0) {
            shouldDelete = true;
        } else if (!lowKeep.empty() && lowName == lowBase && lowKeep != ToLowerW(basePath)) {
            // Remove legacy v1 file once v2 generation file is active.
            shouldDelete = true;
        }

        if (shouldDelete) {
            DeleteFileW(full.c_str());
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

bool NameIndex::TryRefreshFromPointer(const std::wstring& basePath) {
    std::wstring target;
    if (!ReadPointerFile(basePath, target)) return false;
    {
        std::shared_lock<std::shared_mutex> lock(m_mu);
        if (!m_mappedPath.empty() && _wcsicmp(m_mappedPath.c_str(), target.c_str()) == 0) {
            return true;
        }
    }
    auto mapped = MapV2File(target);
    if (!mapped) return false;
    {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_view = mapped;
        m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
        m_mappedPath = target;
    }
    m_ready.store(true, std::memory_order_release);
    return true;
}

bool NameIndex::SaveViewToV2(const std::shared_ptr<const MappedView>& view,
                             const std::vector<VolumeCursor>& cursors,
                             const std::wstring& basePath) const {
    if (!view || basePath.empty()) return false;
    std::wstring dir = DirOfPath(basePath);
    if (!dir.empty()) CreateDirectoryW(dir.c_str(), nullptr);

    IndexFileHeaderV2 hdr{};
    hdr.magic = kIndexMagic;
    hdr.version = kIndexVersionV2;
    hdr.cursorCount = static_cast<uint32_t>(cursors.size());
    hdr.dirCount = view->dirCount;
    hdr.entryCount = view->entryCount;
    hdr.reserved0 = 0;

    uint64_t off = AlignUp8(sizeof(IndexFileHeaderV2));
    hdr.cursorsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.cursorCount) * sizeof(VolumeCursor));
    hdr.dirsOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.dirCount) * sizeof(MappedDirSpan));
    hdr.entriesOffset = off;
    off = AlignUp8(off + static_cast<uint64_t>(hdr.entryCount) * sizeof(MappedEntry));
    hdr.dirPoolOffset = off;
    hdr.dirPoolBytes = view->dirPoolBytes;
    off = AlignUp8(off + hdr.dirPoolBytes);
    hdr.namePoolOffset = off;
    hdr.namePoolBytes = view->namePoolBytes;
    const uint64_t totalSize = AlignUp8(off + hdr.namePoolBytes);

    std::wstring genPath = MakeV2GenPath(basePath);
    std::wstring genTmp = genPath + L".tmp";

    HANDLE hFile = CreateFileW(genTmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    bool ok = WriteExact(hFile, &hdr, sizeof(hdr));
    uint64_t curPos = sizeof(hdr);
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.cursorsOffset - curPos));
        curPos = hdr.cursorsOffset;
    }
    if (ok && hdr.cursorCount > 0) {
        size_t cb = static_cast<size_t>(hdr.cursorCount) * sizeof(VolumeCursor);
        ok = WriteExact(hFile, cursors.data(), cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.dirsOffset - curPos));
        curPos = hdr.dirsOffset;
    }
    if (ok && hdr.dirCount > 0) {
        size_t cb = static_cast<size_t>(hdr.dirCount) * sizeof(MappedDirSpan);
        ok = WriteExact(hFile, view->dirs, cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.entriesOffset - curPos));
        curPos = hdr.entriesOffset;
    }
    if (ok && hdr.entryCount > 0) {
        size_t cb = static_cast<size_t>(hdr.entryCount) * sizeof(MappedEntry);
        ok = WriteExact(hFile, view->entries, cb);
        curPos += cb;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.dirPoolOffset - curPos));
        curPos = hdr.dirPoolOffset;
    }
    if (ok && hdr.dirPoolBytes > 0) {
        ok = WriteExact(hFile, view->dirPool, static_cast<size_t>(hdr.dirPoolBytes));
        curPos += hdr.dirPoolBytes;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(hdr.namePoolOffset - curPos));
        curPos = hdr.namePoolOffset;
    }
    if (ok && hdr.namePoolBytes > 0) {
        ok = WriteExact(hFile, view->namePool, static_cast<size_t>(hdr.namePoolBytes));
        curPos += hdr.namePoolBytes;
    }
    if (ok) {
        ok = WritePadZeros(hFile, static_cast<size_t>(totalSize - curPos));
    }

    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(genTmp.c_str());
        return false;
    }
    if (!MoveFileExW(genTmp.c_str(), genPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(genTmp.c_str());
        return false;
    }
    if (!WritePointerFileAtomic(basePath, genPath)) {
        DeleteFileW(genPath.c_str());
        return false;
    }

    auto mapped = MapV2File(genPath);
    if (mapped) {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_view = mapped;
        m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
        m_mappedPath = genPath;
    }
    CleanupStaleIndexFiles(basePath, genPath);
    return true;
}

void NameIndex::BuildFromRoots(const std::vector<std::wstring>& roots,
                               bool skipNoisySystemDirs,
                               size_t maxEntries) {
    BuilderData b;
    std::unordered_map<std::string, uint32_t> dirMap;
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

    for (wchar_t d : GetFixedNtfsDrives()) {
        VolumeCursor cur;
        if (QueryVolumeUsnCursor(d, cur)) {
            b.cursors.push_back(cur);
        }
    }

    std::vector<std::wstring> subDirs;
    subDirs.reserve(64);
    while (!queue.empty() && b.entries.size() < maxEntries) {
        std::wstring curDir = std::move(queue.front());
        queue.pop_front();
        subDirs.clear();
        AddDirEntriesBuilder(b, dirMap, curDir, skipNoisySystemDirs, maxEntries, &subDirs);
        for (auto& sd : subDirs) {
            std::wstring low = ToLowerW(sd);
            if (seenDirs.insert(low).second) {
                queue.push_back(std::move(sd));
            }
        }
    }

    std::vector<uint8_t> bytes = SerializeBuilderToV2Bytes(b);
    std::vector<VolumeCursor> cursorsCopy = b.cursors;
    b.ClearAndShrink();
    dirMap.clear();
    seenDirs.clear();

    IndexFileHeaderV2 hdr{};
    if (ValidateV2Buffer(bytes.data(), bytes.size(), hdr)) {
        auto view = std::make_shared<MappedView>();
        view->ownedBytes = std::move(bytes);
        view->base = view->ownedBytes.data();
        view->fileSize = view->ownedBytes.size();
        view->cursors = reinterpret_cast<const VolumeCursor*>(view->base + hdr.cursorsOffset);
        view->cursorCount = hdr.cursorCount;
        view->dirs = reinterpret_cast<const MappedDirSpan*>(view->base + hdr.dirsOffset);
        view->dirCount = hdr.dirCount;
        view->entries = reinterpret_cast<const MappedEntry*>(view->base + hdr.entriesOffset);
        view->entryCount = hdr.entryCount;
        view->dirPool = reinterpret_cast<const char*>(view->base + hdr.dirPoolOffset);
        view->dirPoolBytes = hdr.dirPoolBytes;
        view->namePool = reinterpret_cast<const char*>(view->base + hdr.namePoolOffset);
        view->namePoolBytes = hdr.namePoolBytes;

        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_view = std::move(view);
        m_cursors = std::move(cursorsCopy);
        m_mappedPath.clear();
    }

    HeapCompact(GetProcessHeap(), 0);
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

    std::vector<VolumeCursor> curCursors;
    auto view = GetViewSnapshot(&curCursors);
    VolumeCursor saved{};
    bool hasSaved = false;
    for (const auto& c : curCursors) {
        if (c.letter == up) {
            saved = c;
            hasSaved = true;
            break;
        }
    }

    if (!view || !hasSaved || saved.journalId != jd.UsnJournalID || saved.nextUsn < jd.LowestValidUsn) {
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

    std::unordered_set<std::string> dirtyLowDirs;
    std::vector<std::wstring> dirsToRescan;
    if (!changedDirs.empty()) {
        std::unordered_set<std::string> existingLowDirs;
        existingLowDirs.reserve(view->dirCount);
        for (uint32_t i = 0; i < view->dirCount; i++) {
            const auto& ds = view->dirs[i];
            if (static_cast<uint64_t>(ds.off) + ds.len <= view->dirPoolBytes) {
                std::string ld(view->dirPool + ds.off, ds.len);
                existingLowDirs.insert(AsciiLowerUtf8(ld));
            }
        }
        for (const auto& d : changedDirs) {
            std::string ld = AsciiLowerUtf8(WideToUtf8(ToLowerW(d)));
            if (onlyExistingDirsOrScope && lowScope.empty() &&
                existingLowDirs.find(ld) == existingLowDirs.end()) {
                continue;
            }
            dirtyLowDirs.insert(std::move(ld));
            if (GetFileAttributesW(d.c_str()) != INVALID_FILE_ATTRIBUTES) {
                dirsToRescan.push_back(d);
            }
        }
    }

    stats.changedDirs = dirtyLowDirs.size();

    if (!dirtyLowDirs.empty()) {
        BuilderData rebuilt;
        rebuilt.cursors = curCursors;
        for (auto& c : rebuilt.cursors) {
            if (c.letter == up) {
                c.nextUsn = latestUsn;
                break;
            }
        }

        std::unordered_map<std::string, uint32_t> newDirMap;
        rebuilt.dirs.reserve(view->dirCount + dirsToRescan.size());
        rebuilt.entries.reserve(view->entryCount);
        rebuilt.dirPool.reserve(static_cast<size_t>(view->dirPoolBytes) + 1024);
        rebuilt.namePool.reserve(static_cast<size_t>(view->namePoolBytes) + 4096);

        std::vector<uint32_t> dirRemap(view->dirCount, UINT32_MAX);
        for (uint32_t i = 0; i < view->dirCount; i++) {
            const auto& ds = view->dirs[i];
            if (static_cast<uint64_t>(ds.off) + ds.len > view->dirPoolBytes) continue;
            std::string dStr(view->dirPool + ds.off, ds.len);
            std::string ld = AsciiLowerUtf8(dStr);
            if (dirtyLowDirs.find(ld) != dirtyLowDirs.end()) continue;
            uint32_t newIdx = AddDirUtf8(rebuilt, newDirMap, dStr, ld);
            dirRemap[i] = newIdx;
        }

        for (uint32_t i = 0; i < view->entryCount; i++) {
            const auto& e = view->entries[i];
            if (e.dirIdx >= view->dirCount) continue;
            uint32_t mappedDir = dirRemap[e.dirIdx];
            if (mappedDir == UINT32_MAX) continue;
            if (static_cast<uint64_t>(e.nameOff) + e.nameLen > view->namePoolBytes) continue;

            EntryPod ne{};
            ne.dirIdx = mappedDir;
            ne.nameOff = static_cast<uint32_t>(rebuilt.namePool.size());
            ne.nameLen = e.nameLen;
            ne.flags = e.flags;
            ne.pad = 0;
            ne.sizeBytes = e.sizeBytes;
            ne.mtime = e.mtime;
            rebuilt.namePool.append(view->namePool + e.nameOff, e.nameLen);
            rebuilt.entries.push_back(ne);
        }

        size_t beforeRescan = rebuilt.entries.size();
        for (const auto& d : dirsToRescan) {
            AddDirEntriesBuilder(rebuilt, newDirMap, d, lowScope.empty(), 2000000, nullptr);
        }
        stats.reindexedEntries = rebuilt.entries.size() - beforeRescan;

        std::wstring indexPath = GetIndexFilePath();
        std::wstring savedPath;
        if (!indexPath.empty() && WriteBuilderToV2File(rebuilt, indexPath, savedPath)) {
            rebuilt.ClearAndShrink();
            auto mapped = MapV2File(savedPath);
            if (mapped) {
                std::unique_lock<std::shared_mutex> lock(m_mu);
                m_view = mapped;
                m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
                m_mappedPath = savedPath;
            }
            CleanupStaleIndexFiles(indexPath, savedPath);
        } else {
            std::vector<uint8_t> bytes = SerializeBuilderToV2Bytes(rebuilt);
            std::vector<VolumeCursor> nextCursors = rebuilt.cursors;
            rebuilt.ClearAndShrink();
            IndexFileHeaderV2 hdr{};
            if (ValidateV2Buffer(bytes.data(), bytes.size(), hdr)) {
                auto newView = std::make_shared<MappedView>();
                newView->ownedBytes = std::move(bytes);
                newView->base = newView->ownedBytes.data();
                newView->fileSize = newView->ownedBytes.size();
                newView->cursors = reinterpret_cast<const VolumeCursor*>(newView->base + hdr.cursorsOffset);
                newView->cursorCount = hdr.cursorCount;
                newView->dirs = reinterpret_cast<const MappedDirSpan*>(newView->base + hdr.dirsOffset);
                newView->dirCount = hdr.dirCount;
                newView->entries = reinterpret_cast<const MappedEntry*>(newView->base + hdr.entriesOffset);
                newView->entryCount = hdr.entryCount;
                newView->dirPool = reinterpret_cast<const char*>(newView->base + hdr.dirPoolOffset);
                newView->dirPoolBytes = hdr.dirPoolBytes;
                newView->namePool = reinterpret_cast<const char*>(newView->base + hdr.namePoolOffset);
                newView->namePoolBytes = hdr.namePoolBytes;

                std::unique_lock<std::shared_mutex> lock(m_mu);
                m_view = std::move(newView);
                m_cursors = std::move(nextCursors);
                m_mappedPath.clear();
            }
        }
        HeapCompact(GetProcessHeap(), 0);
    } else {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        for (auto& c : m_cursors) {
            if (c.letter == up) {
                c.nextUsn = latestUsn;
                break;
            }
        }
    }

    m_lastSyncTickMs.store(GetTickCount64(), std::memory_order_release);
    return stats;
}

bool NameIndex::LoadFromFile(const std::wstring& filePath) {
    if (filePath.empty()) return false;

    // 1. Check .v2ptr pointing to the active versioned mmap file
    std::wstring ptrTarget;
    if (ReadPointerFile(filePath, ptrTarget)) {
        auto mapped = MapV2File(ptrTarget);
        if (mapped) {
            {
                std::unique_lock<std::shared_mutex> lock(m_mu);
                m_view = mapped;
                m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
                m_mappedPath = ptrTarget;
            }
            CleanupStaleIndexFiles(filePath, ptrTarget);
            m_ready.store(true, std::memory_order_release);
            return true;
        }
    }

    // 2. Check if filePath itself is v2 or legacy v1
    HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    uint32_t headerPeek[2]{};
    if (!ReadExact(hFile, headerPeek, sizeof(headerPeek)) || headerPeek[0] != kIndexMagic) {
        CloseHandle(hFile);
        return false;
    }

    if (headerPeek[1] == kIndexVersionV2) {
        CloseHandle(hFile);
        auto mapped = MapV2File(filePath);
        if (!mapped) return false;
        {
            std::unique_lock<std::shared_mutex> lock(m_mu);
            m_view = mapped;
            m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
            m_mappedPath = filePath;
        }
        m_ready.store(true, std::memory_order_release);
        return true;
    }

    if (headerPeek[1] != kIndexVersionV1) {
        CloseHandle(hFile);
        return false;
    }

    // Legacy v1 migration -> v2 flat mmap file
    SetFilePointer(hFile, 0, nullptr, FILE_BEGIN);
    IndexFileHeaderV1 v1hdr{};
    if (!ReadExact(hFile, &v1hdr, sizeof(v1hdr))) {
        CloseHandle(hFile);
        return false;
    }
    BuilderData b;
    bool ok = ReadLegacyV1IntoBuilder(hFile, v1hdr, b);
    CloseHandle(hFile);
    if (!ok) return false;

    std::wstring genPath;
    if (WriteBuilderToV2File(b, filePath, genPath)) {
        b.ClearAndShrink();
        auto mapped = MapV2File(genPath);
        if (mapped) {
            {
                std::unique_lock<std::shared_mutex> lock(m_mu);
                m_view = mapped;
                m_cursors.assign(mapped->cursors, mapped->cursors + mapped->cursorCount);
                m_mappedPath = genPath;
            }
            CleanupStaleIndexFiles(filePath, genPath);
            HeapCompact(GetProcessHeap(), 0);
            m_ready.store(true, std::memory_order_release);
            return true;
        }
    }

    // Fallback: keep v2 in-memory owned buffer if disk write failed
    std::vector<uint8_t> bytes = SerializeBuilderToV2Bytes(b);
    std::vector<VolumeCursor> cursorsCopy = b.cursors;
    b.ClearAndShrink();
    IndexFileHeaderV2 hdr{};
    if (!ValidateV2Buffer(bytes.data(), bytes.size(), hdr)) return false;

    auto view = std::make_shared<MappedView>();
    view->ownedBytes = std::move(bytes);
    view->base = view->ownedBytes.data();
    view->fileSize = view->ownedBytes.size();
    view->cursors = reinterpret_cast<const VolumeCursor*>(view->base + hdr.cursorsOffset);
    view->cursorCount = hdr.cursorCount;
    view->dirs = reinterpret_cast<const MappedDirSpan*>(view->base + hdr.dirsOffset);
    view->dirCount = hdr.dirCount;
    view->entries = reinterpret_cast<const MappedEntry*>(view->base + hdr.entriesOffset);
    view->entryCount = hdr.entryCount;
    view->dirPool = reinterpret_cast<const char*>(view->base + hdr.dirPoolOffset);
    view->dirPoolBytes = hdr.dirPoolBytes;
    view->namePool = reinterpret_cast<const char*>(view->base + hdr.namePoolOffset);
    view->namePoolBytes = hdr.namePoolBytes;

    {
        std::unique_lock<std::shared_mutex> lock(m_mu);
        m_view = std::move(view);
        m_cursors = std::move(cursorsCopy);
        m_mappedPath.clear();
    }
    HeapCompact(GetProcessHeap(), 0);
    m_ready.store(true, std::memory_order_release);
    return true;
}

bool NameIndex::SaveToFile(const std::wstring& filePath) const {
    if (filePath.empty()) return false;
    std::shared_ptr<const MappedView> view;
    std::vector<VolumeCursor> cursors;
    std::wstring mappedPath;
    {
        std::shared_lock<std::shared_mutex> lock(m_mu);
        view = m_view;
        cursors = m_cursors;
        mappedPath = m_mappedPath;
    }
    if (!view) return false;

    // If already mapped to active v2 generation under filePath and cursors match, skip rewrite.
    if (view->hMap && !mappedPath.empty()) {
        std::wstring expectedDir = ToLowerW(DirOfPath(filePath));
        std::wstring mappedDir = ToLowerW(DirOfPath(mappedPath));
        if (expectedDir == mappedDir && CursorsEqual(cursors, view->cursors, view->cursorCount)) {
            return true;
        }
    }

    bool ok = SaveViewToV2(view, cursors, filePath);
    if (ok) {
        HeapCompact(GetProcessHeap(), 0);
    }
    return ok;
}

void NameIndex::RunBackgroundUpdate() {
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    std::wstring indexPath = GetIndexFilePath();
    CleanupStaleIndexFiles(indexPath, m_mappedPath);

    bool loaded = false;
    if (!m_ready.load(std::memory_order_acquire)) {
        loaded = LoadFromFile(indexPath);
    } else {
        loaded = true;
    }

    if (loaded) {
        bool anyNeedFull = false;
        for (wchar_t d : GetFixedNtfsDrives()) {
            UsnSyncStats s = SyncVolumeUsnDelta(d);
            if (s.queryOk && !s.readOk) {
                anyNeedFull = true;
            }
        }
        // Only persist when full rebuild is needed; SyncVolumeUsnDelta already wrote v2 if dirs changed.
        if (!anyNeedFull) {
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
        // Adopt any fresher v2 file published by the sibling process first (0 ms, shared RAM).
        std::wstring indexPath = GetIndexFilePath();
        TryRefreshFromPointer(indexPath);

        for (wchar_t d : GetFixedNtfsDrives()) {
            SyncVolumeUsnDelta(d);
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
    std::vector<QueryWord> words = SplitQueryWords(query);
    if (words.empty()) return out;

    const std::wstring trimmedLow = ToLowerW(query);
    const bool hasDot = query.find(L'.') != std::wstring::npos;
    std::wstring lowScope = ToLowerW(StripTrailingSlash(scopePrefix));
    if (!lowScope.empty() && lowScope.back() != L'\\') lowScope.push_back(L'\\');
    std::wstring lowScopeNoSlash = lowScope.empty() ? L"" : StripTrailingSlash(lowScope);

    auto view = GetViewSnapshot();
    if (!view || view->entryCount == 0) return out;

    std::vector<uint8_t> dirAllowed;
    if (!lowScope.empty()) {
        QueryWord qNoSlash = MakeQueryWord(lowScopeNoSlash);
        QueryWord qWithSlash = MakeQueryWord(lowScope);
        dirAllowed.assign(view->dirCount, 0);
        for (uint32_t i = 0; i < view->dirCount; i++) {
            const auto& ds = view->dirs[i];
            if (static_cast<uint64_t>(ds.off) + ds.len > view->dirPoolBytes) continue;
            if (Utf8DirMatchesScope(view->dirPool + ds.off, ds.len, qNoSlash, qWithSlash)) {
                dirAllowed[i] = 1;
            }
        }
    }

    const size_t capRaw = std::max<size_t>(maxHits * 4, 256);

    struct Candidate {
        uint32_t entryIdx;
        int score;
        int depth;
    };
    std::vector<Candidate> cands;
    cands.reserve(std::min<size_t>(capRaw, 512));

    const uint32_t total = view->entryCount;
    for (uint32_t i = 0; i < total; i++) {
        if ((i & 4095u) == 0u && cancelGen &&
            InterlockedCompareExchange(const_cast<volatile LONG*>(cancelGen), 0, 0) != expectedGen) {
            return {};
        }

        const auto& e = view->entries[i];
        if (!includeHidden && (e.flags & 2u)) continue;
        if (e.dirIdx >= view->dirCount) continue;
        if (!dirAllowed.empty() && !dirAllowed[e.dirIdx]) continue;
        if (static_cast<uint64_t>(e.nameOff) + e.nameLen > view->namePoolBytes) continue;

        const char* namePtr = view->namePool + e.nameOff;
        const size_t nameLen = e.nameLen;
        bool ok = true;
        for (const auto& w : words) {
            if (!Utf8ContainsCI(namePtr, nameLen, w)) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;

        bool isDir = (e.flags & 1u) != 0;
        int score = 60;
        std::wstring wLowName = ToLowerW(Utf8ToWide(namePtr, nameLen));
        if (wLowName == trimmedLow || StemLower(wLowName, isDir) == trimmedLow) score += 40;
        if (Utf8StartsWithCI(namePtr, nameLen, words[0])) score += 20;
        if (!isDir && hasDot) score += 8;
        int depth = view->dirs[e.dirIdx].depth;
        if (depth <= 4) score += (5 - depth) * 3;

        cands.push_back({i, score, depth});
        if (cands.size() >= 4096) break;
    }

    if (cands.empty()) return out;

    auto cmp = [&](const Candidate& a, const Candidate& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.depth != b.depth) return a.depth < b.depth;
        const auto& ea = view->entries[a.entryIdx];
        const auto& eb = view->entries[b.entryIdx];
        LONG ft = CompareFileTime(&ea.mtime, &eb.mtime);
        if (ft != 0) return ft > 0;
        return a.entryIdx < b.entryIdx;
    };

    size_t keep = std::min(cands.size(), maxHits);
    std::partial_sort(cands.begin(), cands.begin() + keep, cands.end(), cmp);
    cands.resize(keep);

    out.reserve(keep);
    for (const auto& c : cands) {
        const auto& e = view->entries[c.entryIdx];
        const auto& ds = view->dirs[e.dirIdx];
        SearchHit hit;
        hit.name = Utf8ToWide(view->namePool + e.nameOff, e.nameLen);
        if (static_cast<uint64_t>(ds.off) + ds.len <= view->dirPoolBytes) {
            hit.dir = Utf8ToWide(view->dirPool + ds.off, ds.len);
        }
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
