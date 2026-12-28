#include "finder_archive.h"
#include "../mac_i18n.h"

#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace finder {
namespace {

// ---------------------------------------------------------------------------
// Basic path & string helpers
// ---------------------------------------------------------------------------

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring GetExtLower(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLowerW(name.substr(dot));
}

bool IsZipPath(const std::wstring& path) {
    return GetExtLower(path) == L".zip";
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

std::wstring ToLongWinPath(const std::wstring& path) {
    if (path.empty()) return path;
    if (path.size() >= 4 && path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.size() < 240) return path;
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        return L"\\\\?\\UNC\\" + path.substr(2);
    }
    if (path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        return L"\\\\?\\" + path;
    }
    return path;
}

std::string WideToUtf8Str(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                  nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s, bool strict) {
    if (s.empty()) return {};
    DWORD flags = strict ? MB_ERR_INVALID_CHARS : 0;
    int len = MultiByteToWideChar(CP_UTF8, flags, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, flags, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring DecodeZipName(const std::string& raw, bool utf8Flag) {
    if (raw.empty()) return {};
    if (utf8Flag) {
        std::wstring w = Utf8ToWide(raw, false);
        if (!w.empty()) return w;
    }
    // Try strict UTF-8 first even without flag 0x0800 (common with macOS/Linux tools).
    {
        std::wstring w = Utf8ToWide(raw, true);
        if (!w.empty()) return w;
    }
    // Fallback to Windows ACP, then OEM codepage.
    for (UINT cp : {CP_ACP, CP_OEMCP}) {
        int len = MultiByteToWideChar(cp, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
        if (len > 0) {
            std::wstring out(len, L'\0');
            MultiByteToWideChar(cp, 0, raw.data(), static_cast<int>(raw.size()), out.data(), len);
            return out;
        }
    }
    return {};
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
    DWORD attr = GetFileAttributesW(ToLongWinPath(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

void EnsureDirRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring longDir = ToLongWinPath(dir);
    DWORD attr = GetFileAttributesW(longDir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return;
    std::wstring p = ParentDirOf(dir);
    if (!p.empty() && p != dir) EnsureDirRecursive(p);
    CreateDirectoryW(longDir.c_str(), nullptr);
}

bool RemoveDirTree(const std::wstring& dir) {
    if (dir.empty()) return false;
    std::wstring longDir = ToLongWinPath(dir);
    DWORD attr = GetFileAttributesW(longDir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        SetFileAttributesW(longDir.c_str(), FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(longDir.c_str()) != FALSE;
    }
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((ToLongWinPath(JoinWinPath(dir, L"*"))).c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring child = JoinWinPath(dir, fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                RemoveDirTree(child);
            } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirectoryW(ToLongWinPath(child).c_str());
            } else {
                SetFileAttributesW(ToLongWinPath(child).c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(ToLongWinPath(child).c_str());
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    return RemoveDirectoryW(longDir.c_str()) != FALSE;
}

bool CopyDirTree(const std::wstring& src, const std::wstring& dst) {
    EnsureDirRecursive(dst);
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(ToLongWinPath(JoinWinPath(src, L"*")).c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        std::wstring s = JoinWinPath(src, fd.cFileName);
        std::wstring d = JoinWinPath(dst, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!CopyDirTree(s, d)) ok = false;
        } else {
            if (!CreateHardLinkW(ToLongWinPath(d).c_str(), ToLongWinPath(s).c_str(), nullptr)) {
                if (!CopyFileW(ToLongWinPath(s).c_str(), ToLongWinPath(d).c_str(), FALSE)) ok = false;
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return ok;
}

bool MoveDirContents(const std::wstring& srcDir, const std::wstring& dstDir) {
    EnsureDirRecursive(dstDir);
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(ToLongWinPath(JoinWinPath(srcDir, L"*")).c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring s = JoinWinPath(srcDir, fd.cFileName);
        std::wstring d = JoinWinPath(dstDir, fd.cFileName);
        if (!MoveFileExW(ToLongWinPath(s).c_str(), ToLongWinPath(d).c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!MoveDirContents(s, d)) ok = false;
            } else {
                ok = false;
            }
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return ok;
}

bool GetUniquePath(const std::wstring& dir, const std::wstring& baseName,
                   const std::wstring& ext, std::wstring& outPath) {
    std::wstring cand = JoinWinPath(dir, baseName + ext);
    if (GetFileAttributesW(ToLongWinPath(cand).c_str()) == INVALID_FILE_ATTRIBUTES) {
        outPath = std::move(cand);
        return true;
    }
    for (int i = 2; i < 1000; i++) {
        cand = JoinWinPath(dir, baseName + L" (" + std::to_wstring(i) + L")" + ext);
        if (GetFileAttributesW(ToLongWinPath(cand).c_str()) == INVALID_FILE_ATTRIBUTES) {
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

// Rejects zip-slip segments ("..", drive letters, empty root traversal).
bool SanitizeArchiveRelPath(const std::wstring& raw, std::wstring& outRelWin) {
    outRelWin.clear();
    std::wstring norm = raw;
    for (auto& c : norm) {
        if (c == L'\\') c = L'/';
    }
    if (norm.size() >= 2 && std::iswalpha(norm[0]) && norm[1] == L':') {
        norm = norm.substr(2);
    }
    std::wstring built;
    size_t pos = 0;
    while (pos <= norm.size()) {
        size_t slash = norm.find(L'/', pos);
        std::wstring seg = (slash == std::wstring::npos) ? norm.substr(pos) : norm.substr(pos, slash - pos);
        if (!seg.empty() && seg != L".") {
            if (seg == L"..") return false;
            // Replace characters illegal on Windows filenames
            for (auto& ch : seg) {
                if (ch < 0x20 || ch == L'<' || ch == L'>' || ch == L':' ||
                    ch == L'"' || ch == L'|' || ch == L'?' || ch == L'*') {
                    ch = L'_';
                }
            }
            while (!seg.empty() && (seg.back() == L' ' || seg.back() == L'.')) seg.pop_back();
            if (!seg.empty()) {
                if (!built.empty()) built.push_back(L'\\');
                built += seg;
            }
        }
        if (slash == std::wstring::npos) break;
        pos = slash + 1;
    }
    if (built.empty()) return false;
    outRelWin = std::move(built);
    return true;
}

void ReportError(HWND owner, PCWSTR title, const std::wstring& msg, std::wstring* outError) {
    if (outError) *outError = msg;
    if (owner) {
        MessageBoxW(owner, msg.c_str(), title, MB_ICONERROR);
    }
}

uint64_t HashWString(const std::wstring& s) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

// ---------------------------------------------------------------------------
// IEEE 802.3 CRC-32
// ---------------------------------------------------------------------------

const std::array<uint32_t, 256>& Crc32Table() {
    static const auto kTable = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    return kTable;
}

uint32_t UpdateCrc32(uint32_t crc, const uint8_t* data, size_t len) {
    const auto& t = Crc32Table();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c = t[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------------------
// DOS date/time <-> FILETIME helpers
// ---------------------------------------------------------------------------

void FileTimeToDos(const FILETIME& ftUtc, uint16_t& outDate, uint16_t& outTime) {
    FILETIME local{};
    if (!FileTimeToLocalFileTime(&ftUtc, &local) ||
        !FileTimeToDosDateTime(&local, &outDate, &outTime)) {
        outDate = (static_cast<uint16_t>(2026 - 1980) << 9) | (1u << 5) | 1u;
        outTime = 0;
    }
}

FILETIME DosToFileTime(uint16_t dosDate, uint16_t dosTime) {
    FILETIME local{}, utc{};
    if (dosDate == 0 && dosTime == 0) return utc;
    if (DosDateTimeToFileTime(dosDate, dosTime, &local)) {
        LocalFileTimeToFileTime(&local, &utc);
    }
    return utc;
}

// ---------------------------------------------------------------------------
// Native File I/O wrappers (64-bit offsets, long paths)
// ---------------------------------------------------------------------------

bool WriteAll(HANDLE h, const void* buf, size_t bytes) {
    const auto* p = static_cast<const uint8_t*>(buf);
    size_t rem = bytes;
    while (rem > 0) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(rem, 64u * 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) return false;
        p += written;
        rem -= written;
    }
    return true;
}

bool ReadExactAt(HANDLE h, uint64_t offset, void* buf, size_t bytes) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) return false;
    auto* p = static_cast<uint8_t*>(buf);
    size_t rem = bytes;
    while (rem > 0) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(rem, 64u * 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(h, p, chunk, &got, nullptr) || got == 0) return false;
        p += got;
        rem -= got;
    }
    return true;
}

bool SeekTo(HANDLE h, uint64_t offset) {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(offset);
    return SetFilePointerEx(h, li, nullptr, FILE_BEGIN) != FALSE;
}

uint64_t GetCurrentPos(HANDLE h) {
    LARGE_INTEGER zero{}, pos{};
    if (!SetFilePointerEx(h, zero, &pos, FILE_CURRENT)) return 0;
    return static_cast<uint64_t>(pos.QuadPart);
}

inline void PutU16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
}
inline void PutU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 16) & 0xFFu));
    v.push_back(static_cast<uint8_t>((x >> 24) & 0xFFu));
}
inline void PutU64(std::vector<uint8_t>& v, uint64_t x) {
    PutU32(v, static_cast<uint32_t>(x & 0xFFFFFFFFu));
    PutU32(v, static_cast<uint32_t>((x >> 32) & 0xFFFFFFFFu));
}

inline uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}
inline uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t ReadU64(const uint8_t* p) {
    return static_cast<uint64_t>(ReadU32(p)) |
           (static_cast<uint64_t>(ReadU32(p + 4)) << 32);
}

// ---------------------------------------------------------------------------
// Native RFC-1951 DEFLATE (Fixed Huffman + LZ77 + Stored fallback)
// ---------------------------------------------------------------------------

constexpr uint16_t kLenBase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
constexpr uint8_t kLenExtra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
constexpr uint16_t kDistBase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
constexpr uint8_t kDistExtra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

class BitWriter {
public:
    explicit BitWriter(std::vector<uint8_t>& out) : m_out(out) {}

    void PutBits(uint32_t value, int nbits) {
        m_buf |= (static_cast<uint64_t>(value) << m_bits);
        m_bits += nbits;
        while (m_bits >= 8) {
            m_out.push_back(static_cast<uint8_t>(m_buf & 0xFFu));
            m_buf >>= 8;
            m_bits -= 8;
        }
    }

    // Huffman codes in RFC-1951 are packed MSB-first into the LSB-first stream.
    void PutBitsRev(uint32_t code, int nbits) {
        uint32_t rev = 0;
        for (int i = 0; i < nbits; i++) {
            rev = (rev << 1) | (code & 1u);
            code >>= 1;
        }
        PutBits(rev, nbits);
    }

    void AlignByte() {
        if (m_bits > 0) {
            m_out.push_back(static_cast<uint8_t>(m_buf & 0xFFu));
            m_buf = 0;
            m_bits = 0;
        }
    }

    struct Checkpoint {
        size_t outSize = 0;
        uint64_t buf = 0;
        int bits = 0;
    };
    Checkpoint Save() const { return {m_out.size(), m_buf, m_bits}; }
    void Restore(const Checkpoint& cp) {
        m_out.resize(cp.outSize);
        m_buf = cp.buf;
        m_bits = cp.bits;
    }
    size_t ByteCount() const { return m_out.size(); }

    void PutBytesAligned(const uint8_t* data, size_t len) {
        AlignByte();
        m_out.insert(m_out.end(), data, data + len);
    }

private:
    std::vector<uint8_t>& m_out;
    uint64_t m_buf = 0;
    int m_bits = 0;
};

void EmitFixedLitLen(BitWriter& bw, uint32_t sym) {
    if (sym <= 143) {
        bw.PutBitsRev(0x30u + sym, 8);
    } else if (sym <= 255) {
        bw.PutBitsRev(0x190u + (sym - 144u), 9);
    } else if (sym <= 279) {
        bw.PutBitsRev(sym - 256u, 7);
    } else {
        bw.PutBitsRev(0xC0u + (sym - 280u), 8);
    }
}

void EmitMatch(BitWriter& bw, int length, int dist) {
    // Length symbol 257..285
    int lIdx = 28;
    if (length < 258) {
        for (int i = 0; i < 28; i++) {
            if (length < kLenBase[i + 1]) {
                lIdx = i;
                break;
            }
        }
    }
    EmitFixedLitLen(bw, 257u + static_cast<uint32_t>(lIdx));
    if (kLenExtra[lIdx] > 0) {
        bw.PutBits(static_cast<uint32_t>(length - kLenBase[lIdx]), kLenExtra[lIdx]);
    }
    // Distance symbol 0..29 (fixed 5-bit code MSB-first)
    int dIdx = 29;
    for (int i = 0; i < 29; i++) {
        if (dist < kDistBase[i + 1]) {
            dIdx = i;
            break;
        }
    }
    bw.PutBitsRev(static_cast<uint32_t>(dIdx), 5);
    if (kDistExtra[dIdx] > 0) {
        bw.PutBits(static_cast<uint32_t>(dist - kDistBase[dIdx]), kDistExtra[dIdx]);
    }
}

bool DeflateBlockFixed(const uint8_t* data, size_t len, bool isFinal, BitWriter& bw) {
    const auto cp = bw.Save();

    bw.PutBits(isFinal ? 1u : 0u, 1);
    bw.PutBits(1u, 2);  // BTYPE = 01 (fixed Huffman)

    constexpr size_t kHashBits = 15;
    constexpr size_t kHashSize = 1u << kHashBits;
    constexpr size_t kWindow = 32768;
    constexpr int kMaxChain = 24;

    std::vector<int> head(kHashSize, -1);
    std::vector<int> prev(len, -1);

    auto hash3 = [&](size_t p) -> uint32_t {
        uint32_t v = (static_cast<uint32_t>(data[p]) << 16) |
                     (static_cast<uint32_t>(data[p + 1]) << 8) |
                     static_cast<uint32_t>(data[p + 2]);
        return ((v * 2654435761u) >> (32 - kHashBits)) & (kHashSize - 1u);
    };

    size_t i = 0;
    while (i < len) {
        int bestLen = 0;
        int bestDist = 0;
        if (i + 3 <= len) {
            uint32_t h = hash3(i);
            int cand = head[h];
            prev[i] = cand;
            head[h] = static_cast<int>(i);

            int chain = 0;
            int maxLen = static_cast<int>(std::min<size_t>(258, len - i));
            while (cand >= 0 && (i - static_cast<size_t>(cand)) <= kWindow && chain < kMaxChain) {
                int dist = static_cast<int>(i - static_cast<size_t>(cand));
                if (data[cand + bestLen] == data[i + bestLen] &&
                    data[cand] == data[i] &&
                    data[cand + 1] == data[i + 1] &&
                    data[cand + 2] == data[i + 2]) {
                    int m = 3;
                    while (m < maxLen && data[cand + m] == data[i + m]) m++;
                    if (m > bestLen) {
                        bestLen = m;
                        bestDist = dist;
                        if (bestLen == maxLen) break;
                    }
                }
                cand = prev[cand];
                chain++;
            }
        }

        if (bestLen >= 3) {
            EmitMatch(bw, bestLen, bestDist);
            size_t end = std::min<size_t>(len - 2, i + static_cast<size_t>(bestLen));
            for (size_t k = i + 1; k < end; k++) {
                uint32_t h = hash3(k);
                prev[k] = head[h];
                head[h] = static_cast<int>(k);
            }
            i += static_cast<size_t>(bestLen);
        } else {
            EmitFixedLitLen(bw, data[i]);
            i++;
        }
    }
    EmitFixedLitLen(bw, 256u);  // end of block

    // Fall back to RFC-1951 stored block if fixed Huffman didn't shrink the block.
    if ((bw.ByteCount() - cp.outSize) >= len + 5 && len <= 65535) {
        bw.Restore(cp);
        bw.PutBits(isFinal ? 1u : 0u, 1);
        bw.PutBits(0u, 2);  // BTYPE = 00 (stored)
        uint16_t blen = static_cast<uint16_t>(len);
        uint16_t nlen = static_cast<uint16_t>(~blen);
        uint8_t hdr[4] = {
            static_cast<uint8_t>(blen & 0xFFu),
            static_cast<uint8_t>((blen >> 8) & 0xFFu),
            static_cast<uint8_t>(nlen & 0xFFu),
            static_cast<uint8_t>((nlen >> 8) & 0xFFu),
        };
        bw.PutBytesAligned(hdr, 4);
        bw.PutBytesAligned(data, len);
    }

    if (isFinal) bw.AlignByte();
    return true;
}

bool DeflateFileToHandle(HANDLE hIn, HANDLE hOut, uint64_t fileSize,
                         uint32_t& outCrc, uint64_t& outCompSize) {
    outCrc = 0;
    outCompSize = 0;
    if (fileSize == 0) {
        return true;  // Caller will use STORE (method 0) for empty files
    }
    // Use 64 KB chunks so stored fallback blocks always fit in uint16_t.
    constexpr size_t kBlockSize = 65535;
    std::vector<uint8_t> inBuf(kBlockSize);
    std::vector<uint8_t> outBuf;
    outBuf.reserve(kBlockSize + 64);
    BitWriter bw(outBuf);

    uint64_t totalRead = 0;
    while (totalRead < fileSize) {
        DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(kBlockSize, fileSize - totalRead));
        DWORD got = 0;
        if (!ReadFile(hIn, inBuf.data(), toRead, &got, nullptr) || got == 0) return false;
        outCrc = UpdateCrc32(outCrc, inBuf.data(), got);
        totalRead += got;
        bool isFinal = (totalRead >= fileSize);
        if (!DeflateBlockFixed(inBuf.data(), got, isFinal, bw)) return false;
        if (!outBuf.empty()) {
            if (!WriteAll(hOut, outBuf.data(), outBuf.size())) return false;
            outCompSize += outBuf.size();
            outBuf.clear();
        }
    }
    return true;
}

bool StoreFileToHandle(HANDLE hIn, HANDLE hOut, uint64_t fileSize, uint32_t& outCrc) {
    outCrc = 0;
    constexpr size_t kChunk = 1024 * 1024;
    std::vector<uint8_t> buf(kChunk);
    uint64_t rem = fileSize;
    while (rem > 0) {
        DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(kChunk, rem));
        DWORD got = 0;
        if (!ReadFile(hIn, buf.data(), toRead, &got, nullptr) || got == 0) return false;
        outCrc = UpdateCrc32(outCrc, buf.data(), got);
        if (!WriteAll(hOut, buf.data(), got)) return false;
        rem -= got;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Native RFC-1951 INFLATE (stored, fixed Huffman, dynamic Huffman)
// ---------------------------------------------------------------------------

struct HuffmanTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool Build(const int* lengths, int numSyms) {
        count.fill(0);
        int maxLen = 0;
        for (int i = 0; i < numSyms; i++) {
            int l = lengths[i];
            if (l < 0 || l > kMaxBits) return false;
            count[l]++;
            if (l > maxLen) maxLen = l;
        }
        if (count[0] == numSyms) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; len++) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;  // oversubscribed
        }
        std::array<int, kMaxBits + 1> offsets{};
        for (int len = 1; len < kMaxBits; len++) {
            offsets[len + 1] = offsets[len] + count[len];
        }
        symbols.assign(numSyms, 0);
        for (int sym = 0; sym < numSyms; sym++) {
            int l = lengths[sym];
            if (l != 0) {
                symbols[offsets[l]++] = sym;
            }
        }
        return true;
    }
};

class InflateStream {
public:
    InflateStream(HANDLE hIn, uint64_t compOffset, uint64_t compSize,
                  HANDLE hOut, uint32_t& crc)
        : m_hIn(hIn), m_nextOff(compOffset), m_remIn(compSize),
          m_hOut(hOut), m_crc(crc) {}

    bool Run() {
        bool isFinal = false;
        while (!isFinal) {
            uint32_t bfinal = 0, btype = 0;
            if (!ReadBits(1, bfinal) || !ReadBits(2, btype)) return false;
            isFinal = (bfinal != 0);
            if (btype == 0) {
                if (!InflateStored()) return false;
            } else if (btype == 1) {
                if (!InflateFixed()) return false;
            } else if (btype == 2) {
                if (!InflateDynamic()) return false;
            } else {
                return false;
            }
        }
        return FlushOut();
    }

private:
    bool Refill() {
        if (m_remIn == 0) return false;
        DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(m_inBuf.size(), m_remIn));
        if (!ReadExactAt(m_hIn, m_nextOff, m_inBuf.data(), toRead)) return false;
        m_nextOff += toRead;
        m_remIn -= toRead;
        m_inPos = 0;
        m_inEnd = toRead;
        return true;
    }

    bool ReadByte(uint8_t& out) {
        if (m_inPos >= m_inEnd) {
            if (!Refill()) return false;
        }
        out = m_inBuf[m_inPos++];
        return true;
    }

    bool ReadBits(int n, uint32_t& out) {
        while (m_bitCnt < n) {
            uint8_t b = 0;
            if (!ReadByte(b)) return false;
            m_bitBuf |= (static_cast<uint64_t>(b) << m_bitCnt);
            m_bitCnt += 8;
        }
        out = static_cast<uint32_t>(m_bitBuf & ((1ull << n) - 1ull));
        m_bitBuf >>= n;
        m_bitCnt -= n;
        return true;
    }

    void AlignByte() {
        int drop = m_bitCnt & 7;
        m_bitBuf >>= drop;
        m_bitCnt -= drop;
    }

    bool DecodeSymbol(const HuffmanTable& ht, int& outSym) {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= HuffmanTable::kMaxBits; len++) {
            uint32_t bit = 0;
            if (!ReadBits(1, bit)) return false;
            code |= static_cast<int>(bit);
            int count = ht.count[len];
            if (code - count < first) {
                int pos = index + (code - first);
                if (pos < 0 || pos >= static_cast<int>(ht.symbols.size())) return false;
                outSym = ht.symbols[pos];
                return true;
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }

    bool EmitByte(uint8_t b) {
        m_win[m_winPos] = b;
        m_winPos = (m_winPos + 1) & 0x7FFFu;
        m_outBuf[m_outPos++] = b;
        if (m_outPos == m_outBuf.size()) {
            return FlushOut();
        }
        return true;
    }

    bool FlushOut() {
        if (m_outPos == 0) return true;
        m_crc = UpdateCrc32(m_crc, m_outBuf.data(), m_outPos);
        if (m_hOut != INVALID_HANDLE_VALUE && !WriteAll(m_hOut, m_outBuf.data(), m_outPos)) return false;
        m_outPos = 0;
        return true;
    }

    bool InflateStored() {
        AlignByte();
        // We may have already buffered whole bytes inside m_bitBuf; read from ReadBits(8).
        uint32_t b0 = 0, b1 = 0, b2 = 0, b3 = 0;
        if (!ReadBits(8, b0) || !ReadBits(8, b1) || !ReadBits(8, b2) || !ReadBits(8, b3)) return false;
        uint16_t len = static_cast<uint16_t>(b0 | (b1 << 8));
        uint16_t nlen = static_cast<uint16_t>(b2 | (b3 << 8));
        if (static_cast<uint16_t>(len ^ nlen) != 0xFFFFu) return false;
        for (uint16_t i = 0; i < len; i++) {
            uint32_t b = 0;
            if (!ReadBits(8, b)) return false;
            if (!EmitByte(static_cast<uint8_t>(b))) return false;
        }
        return true;
    }

    bool InflateCodes(const HuffmanTable& litLen, const HuffmanTable& dist) {
        while (true) {
            int sym = 0;
            if (!DecodeSymbol(litLen, sym)) return false;
            if (sym < 256) {
                if (!EmitByte(static_cast<uint8_t>(sym))) return false;
            } else if (sym == 256) {
                return true;
            } else {
                int lIdx = sym - 257;
                if (lIdx < 0 || lIdx >= 29) return false;
                uint32_t extra = 0;
                if (kLenExtra[lIdx] > 0 && !ReadBits(kLenExtra[lIdx], extra)) return false;
                int length = kLenBase[lIdx] + static_cast<int>(extra);

                int dSym = 0;
                if (!DecodeSymbol(dist, dSym) || dSym < 0 || dSym >= 30) return false;
                uint32_t dExtra = 0;
                if (kDistExtra[dSym] > 0 && !ReadBits(kDistExtra[dSym], dExtra)) return false;
                int distance = kDistBase[dSym] + static_cast<int>(dExtra);
                if (distance <= 0 || distance > 32768) return false;

                for (int k = 0; k < length; k++) {
                    uint8_t b = m_win[(m_winPos - distance) & 0x7FFFu];
                    if (!EmitByte(b)) return false;
                }
            }
        }
    }

    bool InflateFixed() {
        static const HuffmanTable kFixedLit = []() {
            int lens[288]{};
            for (int i = 0; i <= 143; i++) lens[i] = 8;
            for (int i = 144; i <= 255; i++) lens[i] = 9;
            for (int i = 256; i <= 279; i++) lens[i] = 7;
            for (int i = 280; i <= 287; i++) lens[i] = 8;
            HuffmanTable ht;
            ht.Build(lens, 288);
            return ht;
        }();
        static const HuffmanTable kFixedDist = []() {
            int lens[32]{};
            for (int i = 0; i < 32; i++) lens[i] = 5;
            HuffmanTable ht;
            ht.Build(lens, 32);
            return ht;
        }();
        return InflateCodes(kFixedLit, kFixedDist);
    }

    bool InflateDynamic() {
        uint32_t hlitRaw = 0, hdistRaw = 0, hclenRaw = 0;
        if (!ReadBits(5, hlitRaw) || !ReadBits(5, hdistRaw) || !ReadBits(4, hclenRaw)) return false;
        int nlen = static_cast<int>(hlitRaw) + 257;
        int ndist = static_cast<int>(hdistRaw) + 1;
        int ncode = static_cast<int>(hclenRaw) + 4;
        if (nlen > 286 || ndist > 30) return false;

        static constexpr int kOrder[19] = {
            16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
        };
        int codeLens[19]{};
        for (int i = 0; i < ncode; i++) {
            uint32_t v = 0;
            if (!ReadBits(3, v)) return false;
            codeLens[kOrder[i]] = static_cast<int>(v);
        }
        HuffmanTable codeTab;
        if (!codeTab.Build(codeLens, 19)) return false;

        int lengths[320]{};
        int total = nlen + ndist;
        int idx = 0;
        while (idx < total) {
            int sym = 0;
            if (!DecodeSymbol(codeTab, sym)) return false;
            if (sym < 16) {
                lengths[idx++] = sym;
            } else {
                int repeatVal = 0;
                int repeatCnt = 0;
                uint32_t ex = 0;
                if (sym == 16) {
                    if (idx == 0 || !ReadBits(2, ex)) return false;
                    repeatVal = lengths[idx - 1];
                    repeatCnt = 3 + static_cast<int>(ex);
                } else if (sym == 17) {
                    if (!ReadBits(3, ex)) return false;
                    repeatVal = 0;
                    repeatCnt = 3 + static_cast<int>(ex);
                } else {
                    if (!ReadBits(7, ex)) return false;
                    repeatVal = 0;
                    repeatCnt = 11 + static_cast<int>(ex);
                }
                if (idx + repeatCnt > total) return false;
                for (int r = 0; r < repeatCnt; r++) lengths[idx++] = repeatVal;
            }
        }

        HuffmanTable litTab, distTab;
        if (!litTab.Build(lengths, nlen) || !distTab.Build(lengths + nlen, ndist)) return false;
        return InflateCodes(litTab, distTab);
    }

    HANDLE m_hIn;
    uint64_t m_nextOff;
    uint64_t m_remIn;
    HANDLE m_hOut;
    uint32_t& m_crc;

    std::vector<uint8_t> m_inBuf = std::vector<uint8_t>(65536);
    size_t m_inPos = 0;
    size_t m_inEnd = 0;
    uint64_t m_bitBuf = 0;
    int m_bitCnt = 0;

    std::vector<uint8_t> m_win = std::vector<uint8_t>(32768, 0);
    size_t m_winPos = 0;
    std::vector<uint8_t> m_outBuf = std::vector<uint8_t>(65536);
    size_t m_outPos = 0;
};

// ---------------------------------------------------------------------------
// Native ZIP64 Format Engine (Create, List, Extract)
// ---------------------------------------------------------------------------

bool ShouldStoreExt(const std::wstring& path) {
    static const std::unordered_set<std::wstring> kNoCompress = {
        L".mp4", L".mkv", L".mov", L".avi", L".webm", L".m4v", L".wmv", L".flv",
        L".ts", L".mts", L".m2ts", L".mpg", L".mpeg", L".3gp", L".ogv",
        L".jpg", L".jpeg", L".png", L".webp", L".heic", L".heif", L".gif", L".avif",
        L".mp3", L".aac", L".m4a", L".ogg", L".opus", L".flac", L".wma",
        L".zip", L".7z", L".rar", L".gz", L".bz2", L".xz", L".zst", L".tgz", L".tbz2",
        L".docx", L".xlsx", L".pptx", L".odt", L".ods", L".odp", L".pdf",
        L".apk", L".ipa", L".jar", L".whl", L".nupkg", L".cab", L".iso"
    };
    return kNoCompress.count(GetExtLower(path)) > 0;
}

struct ZipSourceItem {
    std::wstring diskPath;
    std::string utf8Inner;  // '/' separated, trailing '/' for dirs
    uint64_t sizeBytes = 0;
    FILETIME mtime{};
    bool isDir = false;
};

void CollectZipSources(const std::wstring& diskPath, const std::wstring& innerRel,
                       std::vector<ZipSourceItem>& out) {
    std::wstring longPath = ToLongWinPath(diskPath);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(longPath.c_str(), GetFileExInfoStandard, &fad)) return;

    std::wstring normInner = NormalizeInnerPath(innerRel);
    if (normInner.empty()) return;

    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        out.push_back({diskPath, WideToUtf8Str(normInner + L"/"), 0, fad.ftLastWriteTime, true});
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return;

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(ToLongWinPath(JoinWinPath(diskPath, L"*")).c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        std::vector<std::wstring> kids;
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            kids.emplace_back(fd.cFileName);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        for (const auto& k : kids) {
            CollectZipSources(JoinWinPath(diskPath, k), normInner + L"/" + k, out);
        }
    } else {
        ULARGE_INTEGER sz{};
        sz.LowPart = fad.nFileSizeLow;
        sz.HighPart = fad.nFileSizeHigh;
        out.push_back({diskPath, WideToUtf8Str(normInner), sz.QuadPart, fad.ftLastWriteTime, false});
    }
}

struct ZipCdRecord {
    std::string utf8Name;
    uint16_t method = 0;
    uint16_t dosTime = 0;
    uint16_t dosDate = 0;
    uint32_t crc32 = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t localOffset = 0;
    uint32_t extAttr = 0;
    bool zip64 = false;
};

bool CreateZipNative(const std::vector<std::wstring>& paths,
                     const std::wstring& zipPath,
                     ArchiveProgressFn progress,
                     std::wstring& outErr) {
    outErr.clear();
    std::vector<ZipSourceItem> items;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        std::wstring base = BaseNameOf(p);
        if (base.empty()) continue;
        CollectZipSources(p, base, items);
    }
    if (items.empty()) {
        outErr = maci18n::T(L"No readable files selected.",
                            L"Aucun fichier lisible s\u00e9lectionn\u00e9.",
                            L"\u672a\u9009\u4e2d\u53ef\u8bfb\u53d6\u7684\u6587\u4ef6\u3002");
        return false;
    }

    std::wstring tmpPath = zipPath + L".tmp";
    HANDLE hOut = CreateFileW(ToLongWinPath(tmpPath).c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        outErr = maci18n::T(L"Could not create ZIP file at destination.",
                            L"Impossible de cr\u00e9er le fichier ZIP \u00e0 la destination.",
                            L"\u65e0\u6cd5\u5728\u76ee\u6807\u4f4d\u7f6e\u521b\u5efa ZIP \u6587\u4ef6\u3002");
        return false;
    }

    std::vector<ZipCdRecord> cd;
    cd.reserve(items.size());
    bool ok = true;
    const size_t total = items.size();

    for (size_t idx = 0; idx < total && ok; idx++) {
        const ZipSourceItem& it = items[idx];
        if (progress) {
            progress(idx + 1, total, BaseNameOf(it.diskPath));
        }
        if (it.utf8Inner.size() > 0xFFFFu) {
            ok = false;
            outErr = maci18n::T(L"A file path inside the archive is too long.",
                                L"Un chemin interne \u00e0 l'archive est trop long.",
                                L"\u538b\u7f29\u5305\u5185\u6587\u4ef6\u8def\u5f84\u8fc7\u957f\u3002");
            break;
        }

        uint16_t dosDate = 0, dosTime = 0;
        FileTimeToDos(it.mtime, dosDate, dosTime);
        uint64_t localOff = GetCurrentPos(hOut);

        bool useZip64 = (!it.isDir && it.sizeBytes >= 0xFFFFFFFFull) || (localOff >= 0xFFFFFFFFull);
        uint16_t verNeeded = useZip64 ? 45u : 20u;
        uint16_t flags = 0x0800u;  // UTF-8 filename bit
        uint16_t method = 0u;      // STORE by default
        uint32_t crc = 0u;
        uint64_t compSize = 0u;
        uint64_t uncompSize = it.isDir ? 0u : it.sizeBytes;

        // Write placeholder Local File Header (always reserve ZIP64 extra slot if size/offset may need it)
        std::vector<uint8_t> lfh;
        lfh.reserve(30 + it.utf8Inner.size() + 20);
        PutU32(lfh, 0x04034B50u);
        PutU16(lfh, verNeeded);
        PutU16(lfh, flags);
        PutU16(lfh, method);
        PutU16(lfh, dosTime);
        PutU16(lfh, dosDate);
        PutU32(lfh, 0u);  // crc placeholder
        PutU32(lfh, useZip64 ? 0xFFFFFFFFu : 0u);
        PutU32(lfh, useZip64 ? 0xFFFFFFFFu : 0u);
        PutU16(lfh, static_cast<uint16_t>(it.utf8Inner.size()));
        PutU16(lfh, useZip64 ? 20u : 0u);
        lfh.insert(lfh.end(), it.utf8Inner.begin(), it.utf8Inner.end());
        if (useZip64) {
            PutU16(lfh, 0x0001u);  // ZIP64 extra header ID
            PutU16(lfh, 16u);      // payload size: uncomp64 + comp64
            PutU64(lfh, 0u);
            PutU64(lfh, 0u);
        }

        if (!WriteAll(hOut, lfh.data(), lfh.size())) {
            ok = false;
            outErr = maci18n::T(L"Disk write failed (check free space).",
                                L"\u00c9chec d'\u00e9criture disque (v\u00e9rifiez l'espace libre).",
                                L"\u78c1\u76d8\u5199\u5165\u5931\u8d25\uff08\u8bf7\u68c0\u67e5\u53ef\u7528\u7a7a\u95f4\uff09\u3002");
            break;
        }

        uint64_t dataStart = GetCurrentPos(hOut);

        if (!it.isDir && it.sizeBytes > 0) {
            HANDLE hIn = CreateFileW(ToLongWinPath(it.diskPath).c_str(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (hIn == INVALID_HANDLE_VALUE) {
                ok = false;
                outErr = maci18n::T(L"Could not open source file: ",
                                    L"Impossible d'ouvrir le fichier source : ",
                                    L"\u65e0\u6cd5\u6253\u5f00\u6e90\u6587\u4ef6\uff1a") + BaseNameOf(it.diskPath);
                break;
            }

            // Re-read actual file size from handle
            LARGE_INTEGER fsz{};
            if (GetFileSizeEx(hIn, &fsz) && fsz.QuadPart >= 0) {
                uncompSize = static_cast<uint64_t>(fsz.QuadPart);
            }

            const bool wantDeflate = !ShouldStoreExt(it.diskPath) && uncompSize <= (256ull * 1024ull * 1024ull);
            bool streamOk = false;
            if (wantDeflate) {
                method = 8u;
                streamOk = DeflateFileToHandle(hIn, hOut, uncompSize, crc, compSize);
                if (streamOk && compSize >= uncompSize) {
                    // Rewind and store raw bytes if DEFLATE did not shrink the file.
                    if (SeekTo(hOut, dataStart) && SetEndOfFile(hOut) && SeekTo(hIn, 0)) {
                        method = 0u;
                        crc = 0u;
                        streamOk = StoreFileToHandle(hIn, hOut, uncompSize, crc);
                        compSize = uncompSize;
                    }
                }
            } else {
                method = 0u;
                streamOk = StoreFileToHandle(hIn, hOut, uncompSize, crc);
                compSize = uncompSize;
            }
            CloseHandle(hIn);

            if (!streamOk) {
                ok = false;
                outErr = maci18n::T(L"Failed while compressing: ",
                                    L"\u00c9chec pendant la compression : ",
                                    L"\u538b\u7f29\u5931\u8d25\uff1a") + BaseNameOf(it.diskPath);
                break;
            }
        }

        uint64_t afterData = GetCurrentPos(hOut);

        // Patch Local File Header
        std::vector<uint8_t> patch;
        patch.reserve(22);
        PutU16(patch, method);
        PutU16(patch, dosTime);
        PutU16(patch, dosDate);
        PutU32(patch, crc);
        PutU32(patch, useZip64 ? 0xFFFFFFFFu : static_cast<uint32_t>(compSize));
        PutU32(patch, useZip64 ? 0xFFFFFFFFu : static_cast<uint32_t>(uncompSize));
        if (!SeekTo(hOut, localOff + 8) || !WriteAll(hOut, patch.data(), patch.size())) {
            ok = false;
            break;
        }
        if (useZip64) {
            std::vector<uint8_t> z64;
            PutU64(z64, uncompSize);
            PutU64(z64, compSize);
            uint64_t extraPayloadOff = localOff + 30 + it.utf8Inner.size() + 4;
            if (!SeekTo(hOut, extraPayloadOff) || !WriteAll(hOut, z64.data(), z64.size())) {
                ok = false;
                break;
            }
        }
        if (!SeekTo(hOut, afterData)) {
            ok = false;
            break;
        }

        ZipCdRecord rec;
        rec.utf8Name = it.utf8Inner;
        rec.method = method;
        rec.dosTime = dosTime;
        rec.dosDate = dosDate;
        rec.crc32 = crc;
        rec.compSize = compSize;
        rec.uncompSize = uncompSize;
        rec.localOffset = localOff;
        rec.extAttr = it.isDir ? 0x10u : 0x20u;
        rec.zip64 = useZip64 || (compSize >= 0xFFFFFFFFull) || (uncompSize >= 0xFFFFFFFFull) || (localOff >= 0xFFFFFFFFull);
        cd.push_back(std::move(rec));
    }

    if (ok) {
        uint64_t cdOffset = GetCurrentPos(hOut);
        std::vector<uint8_t> cdBuf;
        for (const auto& rec : cd) {
            bool needU = rec.uncompSize >= 0xFFFFFFFFull;
            bool needC = rec.compSize >= 0xFFFFFFFFull;
            bool needO = rec.localOffset >= 0xFFFFFFFFull;
            std::vector<uint8_t> extra;
            if (needU || needC || needO) {
                uint16_t plen = static_cast<uint16_t>((needU ? 8 : 0) + (needC ? 8 : 0) + (needO ? 8 : 0));
                PutU16(extra, 0x0001u);
                PutU16(extra, plen);
                if (needU) PutU64(extra, rec.uncompSize);
                if (needC) PutU64(extra, rec.compSize);
                if (needO) PutU64(extra, rec.localOffset);
            }
            uint16_t verNeeded = (!extra.empty() || rec.zip64) ? 45u : 20u;
            uint16_t verMade = (3u << 8) | 0u;  // Wait: use 0 (MS-DOS) so Windows preserves attributes cleanly
            verMade = verNeeded;

            PutU32(cdBuf, 0x02014B50u);
            PutU16(cdBuf, verMade);
            PutU16(cdBuf, verNeeded);
            PutU16(cdBuf, 0x0800u);  // UTF-8
            PutU16(cdBuf, rec.method);
            PutU16(cdBuf, rec.dosTime);
            PutU16(cdBuf, rec.dosDate);
            PutU32(cdBuf, rec.crc32);
            PutU32(cdBuf, needC ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.compSize));
            PutU32(cdBuf, needU ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.uncompSize));
            PutU16(cdBuf, static_cast<uint16_t>(rec.utf8Name.size()));
            PutU16(cdBuf, static_cast<uint16_t>(extra.size()));
            PutU16(cdBuf, 0u);  // comment len
            PutU16(cdBuf, 0u);  // disk start
            PutU16(cdBuf, 0u);  // internal attr
            PutU32(cdBuf, rec.extAttr);
            PutU32(cdBuf, needO ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.localOffset));
            cdBuf.insert(cdBuf.end(), rec.utf8Name.begin(), rec.utf8Name.end());
            cdBuf.insert(cdBuf.end(), extra.begin(), extra.end());
        }

        uint64_t cdSize = cdBuf.size();
        uint64_t totalEntries = cd.size();
        bool needZip64Eocd = (totalEntries >= 0xFFFFu) || (cdSize >= 0xFFFFFFFFull) || (cdOffset >= 0xFFFFFFFFull);

        if (!WriteAll(hOut, cdBuf.data(), cdBuf.size())) {
            ok = false;
        }

        if (ok && needZip64Eocd) {
            uint64_t z64EocdOff = GetCurrentPos(hOut);
            std::vector<uint8_t> z64e;
            PutU32(z64e, 0x06064B50u);
            PutU64(z64e, 44u);  // size of remaining fields
            PutU16(z64e, 45u);
            PutU16(z64e, 45u);
            PutU32(z64e, 0u);
            PutU32(z64e, 0u);
            PutU64(z64e, totalEntries);
            PutU64(z64e, totalEntries);
            PutU64(z64e, cdSize);
            PutU64(z64e, cdOffset);

            // ZIP64 End of Central Directory Locator
            PutU32(z64e, 0x07064B50u);
            PutU32(z64e, 0u);
            PutU64(z64e, z64EocdOff);
            PutU32(z64e, 1u);

            if (!WriteAll(hOut, z64e.data(), z64e.size())) ok = false;
        }

        if (ok) {
            std::vector<uint8_t> eocd;
            PutU32(eocd, 0x06054B50u);
            PutU16(eocd, 0u);
            PutU16(eocd, 0u);
            PutU16(eocd, totalEntries >= 0xFFFFu ? 0xFFFFu : static_cast<uint16_t>(totalEntries));
            PutU16(eocd, totalEntries >= 0xFFFFu ? 0xFFFFu : static_cast<uint16_t>(totalEntries));
            PutU32(eocd, cdSize >= 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(cdSize));
            PutU32(eocd, cdOffset >= 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(cdOffset));
            PutU16(eocd, 0u);
            if (!WriteAll(hOut, eocd.data(), eocd.size())) ok = false;
        }
    }

    CloseHandle(hOut);
    if (!ok) {
        DeleteFileW(ToLongWinPath(tmpPath).c_str());
        if (outErr.empty()) {
            outErr = maci18n::T(L"Could not compress selected items.",
                                L"Impossible de compresser les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                                L"\u65e0\u6cd5\u538b\u7f29\u9009\u4e2d\u9879\u3002");
        }
        return false;
    }

    if (GetFileAttributesW(ToLongWinPath(zipPath).c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(ToLongWinPath(tmpPath).c_str());
        outErr = maci18n::T(L"An archive with that name already exists.",
                            L"Une archive portant ce nom existe d\u00e9j\u00e0.",
                            L"\u5df2\u5b58\u5728\u540c\u540d\u538b\u7f29\u5305\u3002");
        return false;
    }

    if (!MoveFileExW(ToLongWinPath(tmpPath).c_str(), ToLongWinPath(zipPath).c_str(), 0)) {
        DeleteFileW(ToLongWinPath(tmpPath).c_str());
        outErr = maci18n::T(L"Could not finalize ZIP file.",
                            L"Impossible de finaliser le fichier ZIP.",
                            L"\u65e0\u6cd5\u5b8c\u6210 ZIP \u6587\u4ef6\u5199\u5165\u3002");
        return false;
    }
    return true;
}

struct ParsedZipEntry {
    std::wstring innerPath;
    uint16_t flags = 0;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t localOffset = 0;
    FILETIME mtime{};
    bool isDir = false;
};

bool ParseZipCentralDirectory(HANDLE hIn, uint64_t fileSize, std::vector<ParsedZipEntry>& out) {
    out.clear();
    if (fileSize < 22) return false;

    const uint64_t searchLen = std::min<uint64_t>(fileSize, 65557ull);
    const uint64_t searchStart = fileSize - searchLen;
    std::vector<uint8_t> tail(static_cast<size_t>(searchLen));
    if (!ReadExactAt(hIn, searchStart, tail.data(), tail.size())) return false;

    int64_t eocdRel = -1;
    for (int64_t i = static_cast<int64_t>(tail.size()) - 22; i >= 0; i--) {
        if (ReadU32(&tail[i]) == 0x06054B50u) {
            uint16_t commLen = ReadU16(&tail[i + 20]);
            if (static_cast<size_t>(i) + 22 + commLen == tail.size()) {
                eocdRel = i;
                break;
            }
        }
    }
    if (eocdRel < 0) return false;

    const uint8_t* ep = &tail[eocdRel];
    uint64_t totalEntries = ReadU16(ep + 10);
    uint64_t cdSize = ReadU32(ep + 12);
    uint64_t cdOffset = ReadU32(ep + 16);
    uint64_t eocdAbs = searchStart + static_cast<uint64_t>(eocdRel);

    // Check ZIP64 End of Central Directory Locator right before EOCD
    if ((totalEntries == 0xFFFFu || cdSize == 0xFFFFFFFFull || cdOffset == 0xFFFFFFFFull) &&
        eocdAbs >= 20) {
        uint8_t loc[20]{};
        if (ReadExactAt(hIn, eocdAbs - 20, loc, sizeof(loc)) && ReadU32(loc) == 0x07064B50u) {
            uint64_t z64Off = ReadU64(loc + 8);
            uint8_t z64[56]{};
            if (z64Off + 56 <= fileSize && ReadExactAt(hIn, z64Off, z64, sizeof(z64)) &&
                ReadU32(z64) == 0x06064B50u) {
                totalEntries = ReadU64(z64 + 32);
                cdSize = ReadU64(z64 + 40);
                cdOffset = ReadU64(z64 + 48);
            }
        }
    }

    if (cdOffset + cdSize > fileSize || cdSize > 256ull * 1024ull * 1024ull) return false;

    std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
    if (cdSize > 0 && !ReadExactAt(hIn, cdOffset, cd.data(), cd.size())) return false;

    size_t pos = 0;
    out.reserve(static_cast<size_t>(std::min<uint64_t>(totalEntries, 200000u)));
    for (uint64_t idx = 0; idx < totalEntries && pos + 46 <= cd.size(); idx++) {
        const uint8_t* p = &cd[pos];
        if (ReadU32(p) != 0x02014B50u) return false;
        uint16_t flags = ReadU16(p + 8);
        uint16_t method = ReadU16(p + 10);
        uint16_t dosTime = ReadU16(p + 12);
        uint16_t dosDate = ReadU16(p + 14);
        uint32_t crc = ReadU32(p + 16);
        uint64_t compSz = ReadU32(p + 20);
        uint64_t uncompSz = ReadU32(p + 24);
        uint16_t nameLen = ReadU16(p + 28);
        uint16_t extraLen = ReadU16(p + 30);
        uint16_t commLen = ReadU16(p + 32);
        uint32_t extAttr = ReadU32(p + 38);
        uint64_t localOff = ReadU32(p + 42);

        if (pos + 46 + nameLen + extraLen + commLen > cd.size()) return false;
        std::string rawName(reinterpret_cast<const char*>(p + 46), nameLen);

        // Parse ZIP64 extra field if any field is 0xFFFFFFFF
        const uint8_t* ex = p + 46 + nameLen;
        size_t epos = 0;
        while (epos + 4 <= extraLen) {
            uint16_t eid = ReadU16(ex + epos);
            uint16_t esz = ReadU16(ex + epos + 2);
            epos += 4;
            if (epos + esz > extraLen) break;
            if (eid == 0x0001u) {
                size_t zp = epos;
                if (uncompSz == 0xFFFFFFFFull && zp + 8 <= epos + esz) {
                    uncompSz = ReadU64(ex + zp);
                    zp += 8;
                }
                if (compSz == 0xFFFFFFFFull && zp + 8 <= epos + esz) {
                    compSz = ReadU64(ex + zp);
                    zp += 8;
                }
                if (localOff == 0xFFFFFFFFull && zp + 8 <= epos + esz) {
                    localOff = ReadU64(ex + zp);
                    zp += 8;
                }
            }
            epos += esz;
        }

        pos += 46 + nameLen + extraLen + commLen;

        std::wstring wName = DecodeZipName(rawName, (flags & 0x0800u) != 0);
        bool isDir = (!wName.empty() && (wName.back() == L'/' || wName.back() == L'\\')) ||
                     ((extAttr & 0x10u) != 0);
        wName = NormalizeInnerPath(std::move(wName));
        if (wName.empty()) continue;

        ParsedZipEntry ent;
        ent.innerPath = std::move(wName);
        ent.flags = flags;
        ent.method = method;
        ent.crc32 = crc;
        ent.compSize = compSz;
        ent.uncompSize = isDir ? 0 : uncompSz;
        ent.localOffset = localOff;
        ent.mtime = DosToFileTime(dosDate, dosTime);
        ent.isDir = isDir;
        out.push_back(std::move(ent));
    }
    return true;
}

bool ListZipEntriesNative(const std::wstring& archivePath, std::vector<ArchiveEntry>& outEntries) {
    outEntries.clear();
    HANDLE hIn = CreateFileW(ToLongWinPath(archivePath).c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hIn == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hIn, &fsz) || fsz.QuadPart < 22) {
        CloseHandle(hIn);
        return false;
    }
    std::vector<ParsedZipEntry> parsed;
    bool ok = ParseZipCentralDirectory(hIn, static_cast<uint64_t>(fsz.QuadPart), parsed);
    CloseHandle(hIn);
    if (!ok) return false;

    outEntries.reserve(parsed.size());
    for (auto& pe : parsed) {
        outEntries.push_back({std::move(pe.innerPath), pe.uncompSize, pe.mtime, pe.isDir});
    }
    return true;
}

enum class ZipExtractResult {
    Ok,
    NeedFallback,  // encrypted or exotic compression method
    Error,
};

ZipExtractResult ExtractZipNative(const std::wstring& archivePath,
                                  const std::wstring& destDir,
                                  const std::vector<std::wstring>* filterInnerPaths,
                                  ArchiveProgressFn progress,
                                  std::wstring& outErr) {
    outErr.clear();
    HANDLE hIn = CreateFileW(ToLongWinPath(archivePath).c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hIn == INVALID_HANDLE_VALUE) return ZipExtractResult::Error;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hIn, &fsz) || fsz.QuadPart < 22) {
        CloseHandle(hIn);
        return ZipExtractResult::NeedFallback;
    }
    const uint64_t fileSize = static_cast<uint64_t>(fsz.QuadPart);

    std::vector<ParsedZipEntry> all;
    if (!ParseZipCentralDirectory(hIn, fileSize, all)) {
        CloseHandle(hIn);
        return ZipExtractResult::NeedFallback;
    }

    std::vector<std::wstring> filterNorm;
    if (filterInnerPaths && !filterInnerPaths->empty()) {
        for (const auto& f : *filterInnerPaths) {
            std::wstring nf = ToLowerW(NormalizeInnerPath(f));
            if (!nf.empty()) filterNorm.push_back(std::move(nf));
        }
    }

    auto matchesFilter = [&](const std::wstring& inner) -> bool {
        if (filterNorm.empty()) return true;
        std::wstring low = ToLowerW(inner);
        for (const auto& f : filterNorm) {
            if (low == f || (low.size() > f.size() && low.compare(0, f.size(), f) == 0 && low[f.size()] == L'/')) {
                return true;
            }
        }
        return false;
    };

    std::vector<const ParsedZipEntry*> todo;
    for (const auto& e : all) {
        if (!matchesFilter(e.innerPath)) continue;
        if ((e.flags & 0x0001u) != 0 || (e.method != 0 && e.method != 8)) {
            CloseHandle(hIn);
            return ZipExtractResult::NeedFallback;
        }
        todo.push_back(&e);
    }

    const size_t total = todo.size();
    for (size_t idx = 0; idx < total; idx++) {
        const ParsedZipEntry& e = *todo[idx];
        std::wstring relWin;
        if (!SanitizeArchiveRelPath(e.innerPath, relWin)) continue;
        std::wstring outPath = JoinWinPath(destDir, relWin);
        if (progress) {
            progress(idx + 1, total, BaseNameOf(outPath));
        }

        if (e.isDir) {
            EnsureDirRecursive(outPath);
            continue;
        }

        EnsureDirRecursive(ParentDirOf(outPath));
        uint8_t lfh[30]{};
        if (!ReadExactAt(hIn, e.localOffset, lfh, sizeof(lfh)) || ReadU32(lfh) != 0x04034B50u) {
            CloseHandle(hIn);
            return ZipExtractResult::Error;
        }
        uint16_t lnameLen = ReadU16(lfh + 26);
        uint16_t lextraLen = ReadU16(lfh + 28);
        uint64_t dataOff = e.localOffset + 30 + lnameLen + lextraLen;
        if (dataOff + e.compSize > fileSize) {
            CloseHandle(hIn);
            return ZipExtractResult::Error;
        }

        HANDLE hOut = CreateFileW(ToLongWinPath(outPath).c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hOut == INVALID_HANDLE_VALUE) {
            CloseHandle(hIn);
            outErr = maci18n::T(L"Could not write extracted file: ",
                                L"Impossible d'\u00e9crire le fichier extrait : ",
                                L"\u65e0\u6cd5\u5199\u5165\u89e3\u538b\u6587\u4ef6\uff1a") + BaseNameOf(outPath);
            return ZipExtractResult::Error;
        }

        uint32_t crc = 0;
        bool ok = true;
        if (e.method == 0) {
            std::vector<uint8_t> buf(1024 * 1024);
            uint64_t rem = e.compSize;
            uint64_t off = dataOff;
            while (rem > 0) {
                DWORD chunk = static_cast<DWORD>(std::min<uint64_t>(buf.size(), rem));
                if (!ReadExactAt(hIn, off, buf.data(), chunk)) { ok = false; break; }
                crc = UpdateCrc32(crc, buf.data(), chunk);
                if (!WriteAll(hOut, buf.data(), chunk)) { ok = false; break; }
                off += chunk;
                rem -= chunk;
            }
        } else {
            InflateStream inf(hIn, dataOff, e.compSize, hOut, crc);
            ok = inf.Run();
        }

        if (ok && (e.mtime.dwLowDateTime || e.mtime.dwHighDateTime)) {
            SetFileTime(hOut, nullptr, nullptr, &e.mtime);
        }
        CloseHandle(hOut);

        if (!ok || (e.crc32 != 0 && crc != e.crc32)) {
            DeleteFileW(ToLongWinPath(outPath).c_str());
            CloseHandle(hIn);
            outErr = maci18n::T(L"Archive entry is corrupted: ",
                                L"Entr\u00e9e d'archive corrompue : ",
                                L"\u538b\u7f29\u5305\u6587\u4ef6\u5df2\u635f\u574f\uff1a") + BaseNameOf(outPath);
            return ZipExtractResult::Error;
        }
    }

    CloseHandle(hIn);
    return ZipExtractResult::Ok;
}

// ---------------------------------------------------------------------------
// Unicode-safe bsdtar / WinRAR helpers (for .7z, .rar, .tar.*, fallback .zip)
// ---------------------------------------------------------------------------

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

bool CanRoundTripAcp(const std::wstring& s) {
    if (s.empty()) return true;
    BOOL usedDefault = FALSE;
    int mbLen = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                                    s.data(), static_cast<int>(s.size()),
                                    nullptr, 0, nullptr, &usedDefault);
    if (mbLen <= 0 || usedDefault) return false;
    std::string mb(mbLen, '\0');
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                        s.data(), static_cast<int>(s.size()),
                        mb.data(), mbLen, nullptr, &usedDefault);
    if (usedDefault) return false;
    int wLen = MultiByteToWideChar(CP_ACP, 0, mb.data(), mbLen, nullptr, 0);
    if (wLen != static_cast<int>(s.size())) return false;
    std::wstring back(wLen, L'\0');
    MultiByteToWideChar(CP_ACP, 0, mb.data(), mbLen, back.data(), wLen);
    return back == s;
}

std::wstring CreateAsciiStageDir() {
    WCHAR tempRoot[MAX_PATH]{};
    if (!GetTempPathW(ARRAYSIZE(tempRoot), tempRoot)) return {};
    static std::atomic<uint64_t> s_seq{1};
    WCHAR sub[64]{};
    swprintf_s(sub, L"MacFinderArchTmp\\%llu_%lu",
               static_cast<unsigned long long>(s_seq.fetch_add(1)),
               static_cast<unsigned long>(GetCurrentProcessId()));
    std::wstring dir = JoinWinPath(tempRoot, sub);
    EnsureDirRecursive(dir);
    return dir;
}

std::wstring TryShortPathAcp(const std::wstring& path) {
    WCHAR buf[MAX_PATH * 2]{};
    DWORD n = GetShortPathNameW(path.c_str(), buf, ARRAYSIZE(buf));
    if (n > 0 && n < ARRAYSIZE(buf)) {
        std::wstring sp(buf, n);
        if (CanRoundTripAcp(sp)) return sp;
    }
    return {};
}

// Ensures bsdtar can open `srcPath` even when its path contains non-ACP chars (ç, ô, emoji, etc.).
bool StageReadablePathForTar(const std::wstring& srcPath, const std::wstring& stageDir,
                             const std::wstring& tag, std::wstring& outTarPath) {
    if (CanRoundTripAcp(srcPath)) {
        outTarPath = srcPath;
        return true;
    }
    if (std::wstring sp = TryShortPathAcp(srcPath); !sp.empty()) {
        outTarPath = std::move(sp);
        return true;
    }
    if (stageDir.empty()) return false;
    DWORD attr = GetFileAttributesW(ToLongWinPath(srcPath).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;

    std::wstring ext = (attr & FILE_ATTRIBUTE_DIRECTORY) ? L"" : GetExtLower(srcPath);
    if (!CanRoundTripAcp(ext)) ext = L".bin";
    std::wstring dst = JoinWinPath(stageDir, tag + ext);
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        if (!CopyDirTree(srcPath, dst)) return false;
    } else {
        if (!CreateHardLinkW(ToLongWinPath(dst).c_str(), ToLongWinPath(srcPath).c_str(), nullptr)) {
            if (!CopyFileW(ToLongWinPath(srcPath).c_str(), ToLongWinPath(dst).c_str(), FALSE)) return false;
        }
    }
    outTarPath = std::move(dst);
    return true;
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

std::wstring DecodeTarBytes(const std::string& bytes) {
    if (bytes.empty()) return L"";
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
    return RunProcessHidden(FindTarExe(), args, outExitCode);
}

bool ParseBsdtarVerboseLine(const std::wstring& line, ArchiveEntry& outEntry) {
    if (line.empty()) return false;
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
    if (!nextToken(ts, te)) return false;
    wchar_t mode0 = line[ts];
    bool isDir = (mode0 == L'd');
    bool isLink = (mode0 == L'l');

    for (int k = 0; k < 3; k++) {
        if (!nextToken(ts, te)) return false;
    }
    if (!nextToken(ts, te)) return false;
    uint64_t sz = _wcstoui64(line.substr(ts, te - ts).c_str(), nullptr, 10);

    for (int k = 0; k < 3; k++) {
        if (!nextToken(ts, te)) return false;
    }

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
    outEntry.modifiedTime = {};
    outEntry.isDir = isDir;
    return true;
}

struct CachedArchive {
    std::wstring key;
    uint64_t fileSize = 0;
    uint64_t mtime = 0;
    std::vector<ArchiveEntry> entries;
};

std::mutex g_archCacheMu;
std::list<CachedArchive> g_archCache;

std::wstring SanitizeExtForShellIcon(const std::wstring& ext) {
    if (ext.empty() || ext[0] != L'.' || ext.size() > 24) return {};
    for (size_t i = 1; i < ext.size(); i++) {
        wchar_t c = ext[i];
        if (c < 0x20 || c == L'<' || c == L'>' || c == L':' || c == L'"' ||
            c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*') {
            return {};
        }
    }
    return ext;
}

std::wstring LookupExtLabel(const std::wstring& name, bool isDir, int& outIcon) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    outIcon = -1;
    if (isDir) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                           SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES) &&
            sfi.iIcon >= 0) {
            outIcon = sfi.iIcon;
        }
        return maci18n::Pick(lang, L"Folder", L"Dossier", L"\u6587\u4ef6\u5939");
    }
    std::wstring ext = SanitizeExtForShellIcon(GetExtLower(name));
    std::wstring sample = L"file" + ext;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(sample.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
        if (sfi.iIcon >= 0) outIcon = sfi.iIcon;
        if (sfi.szTypeName[0]) return sfi.szTypeName;
    }
    if (outIcon < 0) {
        SHFILEINFOW fb{};
        if (SHGetFileInfoW(L"file.bin", FILE_ATTRIBUTE_NORMAL, &fb, sizeof(fb),
                           SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES) &&
            fb.iIcon >= 0) {
            outIcon = fb.iIcon;
        }
    }
    return maci18n::Pick(lang, L"File", L"Fichier", L"\u6587\u4ef6");
}

struct ScopedComInit {
    bool initialized = false;
    ScopedComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        initialized = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInit() {
        if (initialized) CoUninitialize();
    }
};

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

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
    if (!GetFileAttributesExW(ToLongWinPath(archivePath).c_str(), GetFileExInfoStandard, &fad)) {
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

    bool ok = false;
    if (IsZipPath(archivePath)) {
        ok = ListZipEntriesNative(archivePath, outEntries);
    }

    if (!ok) {
        std::wstring stageDir;
        std::wstring tarArch = archivePath;
        if (!CanRoundTripAcp(archivePath)) {
            stageDir = CreateAsciiStageDir();
            if (!StageReadablePathForTar(archivePath, stageDir, L"arch", tarArch)) {
                if (!stageDir.empty()) RemoveDirTree(stageDir);
                return false;
            }
        }

        std::string rawOut;
        DWORD exitCode = 1;
        std::wstring args = L"-tvf " + QuoteArg(tarArch);
        if (RunTarCaptureStdout(args, rawOut, exitCode) && exitCode == 0) {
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
            if (outEntries.empty() && !rawOut.empty()) {
                std::string plainOut;
                DWORD plainExit = 1;
                if (RunTarCaptureStdout(L"-tf " + QuoteArg(tarArch), plainOut, plainExit) && plainExit == 0) {
                    std::wstring wp = DecodeTarBytes(plainOut);
                    size_t p = 0;
                    while (p < wp.size()) {
                        size_t eol = wp.find(L'\n', p);
                        std::wstring line = (eol == std::wstring::npos) ? wp.substr(p) : wp.substr(p, eol - p);
                        while (!line.empty() && line.back() == L'\r') line.pop_back();
                        bool isDir = !line.empty() && (line.back() == L'/' || line.back() == L'\\');
                        line = NormalizeInnerPath(std::move(line));
                        if (!line.empty()) outEntries.push_back({std::move(line), 0, {}, isDir});
                        if (eol == std::wstring::npos) break;
                        p = eol + 1;
                    }
                }
            }
            ok = true;
        }
        if (!stageDir.empty()) RemoveDirTree(stageDir);
    }

    if (!ok) return false;

    {
        std::lock_guard<std::mutex> lock(g_archCacheMu);
        g_archCache.push_front({cacheKey, sz.QuadPart, mt.QuadPart, outEntries});
        while (g_archCache.size() > 8) g_archCache.pop_back();
    }
    return true;
}

bool EnumerateArchiveDirectory(const std::wstring& archiveUri, std::vector<FinderItem>& outItems) {
    ScopedComInit com;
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
        FILETIME childMtime{};

        if (slash != std::wstring::npos) {
            childName = rem.substr(0, slash);
            childIsDir = true;
        } else {
            childName = rem;
            childIsDir = e.isDir;
            childSize = e.sizeBytes;
            childMtime = e.modifiedTime;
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
            item.modifiedTime = childMtime;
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

    std::wstring relWin;
    if (!SanitizeArchiveRelPath(normInner, relWin)) return false;

    if (IsZipPath(archivePath)) {
        std::vector<std::wstring> one{normInner};
        std::wstring err;
        if (ExtractZipNative(archivePath, outDir, &one, nullptr, err) == ZipExtractResult::Ok) {
            std::wstring candidate = JoinWinPath(outDir, relWin);
            if (GetFileAttributesW(ToLongWinPath(candidate).c_str()) != INVALID_FILE_ATTRIBUTES) {
                outLocalPath = std::move(candidate);
                return true;
            }
        }
    }

    std::wstring stageDir;
    std::wstring tarArch = archivePath;
    std::wstring tarOut = outDir;
    bool stagedOut = false;
    if (!CanRoundTripAcp(archivePath) || !CanRoundTripAcp(outDir)) {
        stageDir = CreateAsciiStageDir();
        if (!StageReadablePathForTar(archivePath, stageDir, L"arch", tarArch)) {
            if (!stageDir.empty()) RemoveDirTree(stageDir);
            return false;
        }
        if (!CanRoundTripAcp(outDir)) {
            tarOut = JoinWinPath(stageDir, L"out");
            EnsureDirRecursive(tarOut);
            stagedOut = true;
        }
    }

    std::wstring args = L"-xf " + QuoteArg(tarArch) + L" -C " + QuoteArg(tarOut) +
                        L" " + QuoteArg(normInner);
    DWORD exitCode = 1;
    bool ok = RunTarHidden(args, exitCode) && exitCode == 0;
    if (ok && stagedOut) MoveDirContents(tarOut, outDir);
    if (!stageDir.empty()) RemoveDirTree(stageDir);
    if (!ok) return false;

    std::wstring candidate = JoinWinPath(outDir, relWin);
    if (GetFileAttributesW(ToLongWinPath(candidate).c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    outLocalPath = std::move(candidate);
    return true;
}

bool ExtractArchiveToFolder(HWND owner,
                            const std::wstring& archivePath,
                            const std::wstring& destDir,
                            bool createSubfolder,
                            ArchiveProgressFn progress,
                            std::wstring* outError) {
    if (outError) outError->clear();
    if (archivePath.empty() || !IsRealDirectoryPath(destDir) ||
        GetFileAttributesW(ToLongWinPath(archivePath).c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    std::wstring outDir = NormalizeDirectoryPath(destDir);
    bool createdDir = false;
    if (createSubfolder) {
        std::wstring fname = BaseNameOf(archivePath);
        size_t dot = fname.find_last_of(L'.');
        std::wstring stem = (dot != std::wstring::npos && dot > 0) ? fname.substr(0, dot) : (fname + L"_extracted");
        std::wstring stemLow = ToLowerW(stem);
        if (stemLow.size() > 4 && stemLow.substr(stemLow.size() - 4) == L".tar") {
            stem.resize(stem.size() - 4);
        }
        if (!GetUniquePath(outDir, stem, L"", outDir) || !CreateDirectoryW(ToLongWinPath(outDir).c_str(), nullptr)) {
            ReportError(owner, L"Archive",
                        maci18n::T(L"Could not create extraction folder.",
                                   L"Impossible de cr\u00e9er le dossier d'extraction.",
                                   L"\u65e0\u6cd5\u521b\u5efa\u89e3\u538b\u6587\u4ef6\u5939\u3002"),
                        outError);
            return false;
        }
        createdDir = true;
    }

    if (IsZipPath(archivePath)) {
        std::wstring err;
        ZipExtractResult zr = ExtractZipNative(archivePath, outDir, nullptr, progress, err);
        if (zr == ZipExtractResult::Ok) return true;
        if (zr == ZipExtractResult::Error) {
            if (createdDir) RemoveDirTree(outDir);
            if (err.empty()) {
                err = maci18n::T(L"Could not extract archive.",
                                 L"Impossible d'extraire l'archive.",
                                 L"\u65e0\u6cd5\u89e3\u538b\u8be5\u538b\u7f29\u5305\u3002");
            }
            ReportError(owner, L"Archive", err, outError);
            return false;
        }
        // NeedFallback: drop through to Unicode-safe bsdtar
    }

    if (progress) progress(0, 0, BaseNameOf(archivePath));

    std::wstring stageDir;
    std::wstring tarArch = archivePath;
    std::wstring tarOut = outDir;
    bool stagedOut = false;
    if (!CanRoundTripAcp(archivePath) || !CanRoundTripAcp(outDir)) {
        stageDir = CreateAsciiStageDir();
        if (!StageReadablePathForTar(archivePath, stageDir, L"arch", tarArch)) {
            if (!stageDir.empty()) RemoveDirTree(stageDir);
            if (createdDir) RemoveDirTree(outDir);
            ReportError(owner, L"Archive",
                        maci18n::T(L"Could not access archive path.",
                                   L"Impossible d'acc\u00e9der au chemin de l'archive.",
                                   L"\u65e0\u6cd5\u8bbf\u95ee\u538b\u7f29\u5305\u8def\u5f84\u3002"),
                        outError);
            return false;
        }
        if (!CanRoundTripAcp(outDir)) {
            tarOut = JoinWinPath(stageDir, L"out");
            EnsureDirRecursive(tarOut);
            stagedOut = true;
        }
    }

    std::wstring args = L"-xf " + QuoteArg(tarArch) + L" -C " + QuoteArg(tarOut);
    DWORD exitCode = 1;
    bool ok = RunTarHidden(args, exitCode) && exitCode == 0;
    if (ok && stagedOut) ok = MoveDirContents(tarOut, outDir);
    if (!stageDir.empty()) RemoveDirTree(stageDir);

    if (!ok) {
        if (createdDir) RemoveDirTree(outDir);
        ReportError(owner, L"Archive",
                    maci18n::T(L"Could not extract archive.",
                               L"Impossible d'extraire l'archive.",
                               L"\u65e0\u6cd5\u89e3\u538b\u8be5\u538b\u7f29\u5305\u3002"),
                    outError);
        return false;
    }
    return true;
}

bool ExtractArchiveMembers(HWND owner,
                           const std::wstring& archivePath,
                           const std::vector<std::wstring>& innerPaths,
                           const std::wstring& destDir,
                           ArchiveProgressFn progress,
                           std::wstring* outError) {
    if (outError) outError->clear();
    if (archivePath.empty() || innerPaths.empty() || !IsRealDirectoryPath(destDir)) return false;

    std::wstring outDir = NormalizeDirectoryPath(destDir);
    if (IsZipPath(archivePath)) {
        std::wstring err;
        ZipExtractResult zr = ExtractZipNative(archivePath, outDir, &innerPaths, progress, err);
        if (zr == ZipExtractResult::Ok) return true;
        if (zr == ZipExtractResult::Error) {
            if (err.empty()) {
                err = maci18n::T(L"Could not extract selected archive items.",
                                 L"Impossible d'extraire les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                                 L"\u65e0\u6cd5\u89e3\u538b\u9009\u4e2d\u7684\u538b\u7f29\u5305\u9879\u76ee\u3002");
            }
            ReportError(owner, L"Archive", err, outError);
            return false;
        }
    }

    if (progress) progress(0, 0, BaseNameOf(archivePath));

    std::wstring stageDir;
    std::wstring tarArch = archivePath;
    std::wstring tarOut = outDir;
    bool stagedOut = false;
    if (!CanRoundTripAcp(archivePath) || !CanRoundTripAcp(outDir)) {
        stageDir = CreateAsciiStageDir();
        if (!StageReadablePathForTar(archivePath, stageDir, L"arch", tarArch)) {
            if (!stageDir.empty()) RemoveDirTree(stageDir);
            return false;
        }
        if (!CanRoundTripAcp(outDir)) {
            tarOut = JoinWinPath(stageDir, L"out");
            EnsureDirRecursive(tarOut);
            stagedOut = true;
        }
    }

    std::wstring args = L"-xf " + QuoteArg(tarArch) + L" -C " + QuoteArg(tarOut);
    for (const auto& ip : innerPaths) {
        std::wstring n = NormalizeInnerPath(ip);
        if (!n.empty()) args += L" " + QuoteArg(n);
    }
    DWORD exitCode = 1;
    bool ok = RunTarHidden(args, exitCode) && exitCode == 0;
    if (ok && stagedOut) ok = MoveDirContents(tarOut, outDir);
    if (!stageDir.empty()) RemoveDirTree(stageDir);

    if (!ok) {
        ReportError(owner, L"Archive",
                    maci18n::T(L"Could not extract selected archive items.",
                               L"Impossible d'extraire les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                               L"\u65e0\u6cd5\u89e3\u538b\u9009\u4e2d\u7684\u538b\u7f29\u5305\u9879\u76ee\u3002"),
                    outError);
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
                       std::wstring* outArchivePath,
                       ArchiveProgressFn progress,
                       std::wstring* outError) {
    if (outArchivePath) outArchivePath->clear();
    if (outError) outError->clear();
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

    if (format == ArchiveFormat::Zip) {
        std::wstring archPath;
        if (!GetUniquePath(dir, baseName, ext, archPath)) {
            ReportError(owner, label,
                        maci18n::T(L"Could not create archive file.",
                                   L"Impossible de cr\u00e9er l'archive.",
                                   L"\u65e0\u6cd5\u521b\u5efa\u538b\u7f29\u5305\u6587\u4ef6\u3002"),
                        outError);
            return false;
        }
        std::wstring err;
        if (!CreateZipNative(paths, archPath, std::move(progress), err)) {
            ReportError(owner, label, err, outError);
            return false;
        }
        if (outArchivePath) *outArchivePath = archPath;
        return true;
    }

    if (format == ArchiveFormat::Rar) {
        bool isGuiWinRar = false;
        std::wstring rarExe = FindRarExe(&isGuiWinRar);
        if (rarExe.empty()) {
            std::wstring msg = maci18n::T(
                L"Creating .rar archives requires WinRAR (Rar.exe). Extracting and browsing .rar files already work built-in.",
                L"La cr\u00e9ation d'archives .rar n\u00e9cessite WinRAR (Rar.exe). La lecture et l'extraction .rar fonctionnent d\u00e9j\u00e0 nativement.",
                L"\u521b\u5efa .rar \u538b\u7f29\u5305\u9700\u8981\u5b89\u88c5 WinRAR (Rar.exe)\u3002\u6d4f\u89c8\u548c\u89e3\u538b .rar \u5df2\u539f\u751f\u652f\u6301\u3002");
            if (outError) *outError = msg;
            if (owner) MessageBoxW(owner, msg.c_str(), L"RAR", MB_ICONINFORMATION);
            return false;
        }

        std::wstring archPath;
        if (!GetUniquePath(dir, baseName, ext, archPath)) return false;
        const bool existedBefore = (GetFileAttributesW(ToLongWinPath(archPath).c_str()) != INVALID_FILE_ATTRIBUTES);

        std::wstring args = isGuiWinRar
            ? (L"a -ep1 -r -ibck " + QuoteArg(archPath))
            : (L"a -ep1 -r -idq " + QuoteArg(archPath));
        size_t added = 0;
        for (const auto& p : paths) {
            if (p.empty() || GetFileAttributesW(ToLongWinPath(p).c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            args += L" " + QuoteArg(p);
            added++;
        }
        if (added == 0) return false;

        if (progress) progress(0, added, BaseNameOf(archPath));
        DWORD exitCode = 1;
        if (!RunProcessHidden(rarExe, args, exitCode) || exitCode != 0) {
            if (!existedBefore) DeleteFileW(ToLongWinPath(archPath).c_str());
            ReportError(owner, L"RAR",
                        maci18n::T(L"Could not create RAR archive.",
                                   L"Impossible de cr\u00e9er l'archive RAR.",
                                   L"\u65e0\u6cd5\u521b\u5efa RAR \u538b\u7f29\u5305\u3002"),
                        outError);
            return false;
        }
        if (outArchivePath) *outArchivePath = archPath;
        return true;
    }

    // .7z / .tar.zst via Unicode-safe bsdtar wrapper
    std::wstring archPath;
    if (!GetUniquePath(dir, baseName, ext, archPath)) {
        ReportError(owner, label,
                    maci18n::T(L"Could not create archive file.",
                               L"Impossible de cr\u00e9er l'archive.",
                               L"\u65e0\u6cd5\u521b\u5efa\u538b\u7f29\u5305\u6587\u4ef6\u3002"),
                    outError);
        return false;
    }

    bool needStage = !CanRoundTripAcp(archPath);
    for (const auto& p : paths) {
        if (!p.empty() && !CanRoundTripAcp(p)) {
            needStage = true;
            break;
        }
    }

    std::wstring stageDir;
    std::wstring tarOut = archPath;
    bool stagedOut = false;
    if (needStage) {
        stageDir = CreateAsciiStageDir();
        if (!CanRoundTripAcp(archPath)) {
            tarOut = JoinWinPath(stageDir, std::wstring(L"out") + ext);
            stagedOut = true;
        }
    }

    std::wstring args = L"-a -cf " + QuoteArg(tarOut);
    size_t added = 0;
    for (size_t i = 0; i < paths.size(); i++) {
        const auto& p = paths[i];
        if (p.empty() || GetFileAttributesW(ToLongWinPath(p).c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring parent = ParentDirOf(p);
        std::wstring name = BaseNameOf(p);
        if (parent.empty() || name.empty()) continue;

        if (!CanRoundTripAcp(p)) {
            std::wstring stagedItem;
            WCHAR tag[32]{};
            swprintf_s(tag, L"item_%zu", i);
            if (!StageReadablePathForTar(p, stageDir, tag, stagedItem)) continue;
            parent = ParentDirOf(stagedItem);
            name = BaseNameOf(stagedItem);
        }
        if (name[0] == L'-') name = L"./" + name;
        args += L" -C " + QuoteArg(parent) + L" " + QuoteArg(name);
        added++;
    }
    if (added == 0) {
        if (!stageDir.empty()) RemoveDirTree(stageDir);
        return false;
    }

    if (progress) progress(0, added, BaseNameOf(archPath));
    const bool existedBefore = (GetFileAttributesW(ToLongWinPath(archPath).c_str()) != INVALID_FILE_ATTRIBUTES);
    DWORD exitCode = 1;
    bool ok = RunTarHidden(args, exitCode) && exitCode == 0;
    if (ok && stagedOut) {
        ok = (!existedBefore &&
              MoveFileExW(ToLongWinPath(tarOut).c_str(), ToLongWinPath(archPath).c_str(),
                          MOVEFILE_COPY_ALLOWED) != FALSE);
    }
    if (!stageDir.empty()) RemoveDirTree(stageDir);

    if (!ok) {
        if (!existedBefore) DeleteFileW(ToLongWinPath(archPath).c_str());
        ReportError(owner, label,
                    maci18n::T(L"Could not compress selected items.",
                               L"Impossible de compresser les \u00e9l\u00e9ments s\u00e9lectionn\u00e9s.",
                               L"\u65e0\u6cd5\u538b\u7f29\u9009\u4e2d\u9879\u3002"),
                    outError);
        return false;
    }
    if (outArchivePath) *outArchivePath = archPath;
    return true;
}

}  // namespace finder
