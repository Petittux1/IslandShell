#include "finder_tags.h"

#include <shlobj.h>

#include <atomic>
#include <mutex>
#include <unordered_map>

namespace finder {
namespace {

struct TagEntry {
    std::wstring displayPath;
    uint8_t tagId = 0;
};

std::mutex g_tagMu;
bool g_tagLoaded = false;
std::unordered_map<std::wstring, TagEntry> g_tags;
std::atomic<bool> g_tagInitDone{false};
std::atomic<bool> g_hasAnyTags{false};

std::wstring NormalizeKey(const std::wstring& raw) {
    std::wstring s = raw;
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

std::wstring TrimTrailingSlash(const std::wstring& raw) {
    std::wstring s = raw;
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    return s;
}

std::wstring GetTagsFilePath(bool ensureDir) {
    WCHAR localApp[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp))) {
        return L"";
    }
    std::wstring dir = std::wstring(localApp) + L"\\MacIslandDock";
    if (ensureDir) {
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir + L"\\finder_tags.tsv";
}

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void EnsureLoadedLocked() {
    if (g_tagLoaded) return;
    g_tagLoaded = true;
    std::wstring path = GetTagsFilePath(false);
    if (path.empty()) return;

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(hFile);
        return;
    }
    std::string data(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(hFile, data.data(), static_cast<DWORD>(data.size()), &read, nullptr);
    CloseHandle(hFile);
    if (!ok) {
        g_hasAnyTags.store(!g_tags.empty(), std::memory_order_release);
        g_tagInitDone.store(true, std::memory_order_release);
        return;
    }
    data.resize(read);

    size_t pos = 0;
    while (pos < data.size()) {
        size_t eol = data.find('\n', pos);
        if (eol == std::string::npos) eol = data.size();
        size_t len = eol - pos;
        if (len > 0 && data[pos + len - 1] == '\r') len--;
        if (len > 2) {
            std::string line = data.substr(pos, len);
            size_t tab = line.rfind('\t');
            if (tab != std::string::npos && tab > 0 && tab + 1 < line.size()) {
                int id = line[tab + 1] - '0';
                if (id >= 1 && id <= kTagCount) {
                    std::wstring wp = TrimTrailingSlash(Utf8ToWide(line.substr(0, tab)));
                    if (!wp.empty()) {
                        g_tags[NormalizeKey(wp)] = TagEntry{std::move(wp), static_cast<uint8_t>(id)};
                    }
                }
            }
        }
        pos = (eol < data.size()) ? (eol + 1) : data.size();
    }
    g_hasAnyTags.store(!g_tags.empty(), std::memory_order_release);
    g_tagInitDone.store(true, std::memory_order_release);
}

void SaveLocked() {
    std::wstring path = GetTagsFilePath(true);
    if (path.empty()) return;
    std::wstring tmpPath = path + L".tmp";

    std::string out;
    out.reserve(g_tags.size() * 64);
    for (const auto& kv : g_tags) {
        if (kv.second.tagId < 1 || kv.second.tagId > kTagCount) continue;
        out += WideToUtf8(kv.second.displayPath);
        out.push_back('\t');
        out.push_back(static_cast<char>('0' + kv.second.tagId));
        out.push_back('\n');
    }

    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    BOOL ok = out.empty() || WriteFile(hFile, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (ok) {
        MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } else {
        DeleteFileW(tmpPath.c_str());
    }
}

}  // namespace

uint8_t GetFileTag(const std::wstring& fullPath) {
    if (fullPath.empty()) return kTagNone;
    if (g_tagInitDone.load(std::memory_order_acquire) &&
        !g_hasAnyTags.load(std::memory_order_relaxed)) {
        return kTagNone;
    }
    std::lock_guard<std::mutex> lock(g_tagMu);
    EnsureLoadedLocked();
    if (g_tags.empty()) return kTagNone;
    auto it = g_tags.find(NormalizeKey(fullPath));
    return (it != g_tags.end()) ? it->second.tagId : kTagNone;
}

void SetFileTag(const std::wstring& fullPath, uint8_t tagId) {
    if (fullPath.empty()) return;
    std::lock_guard<std::mutex> lock(g_tagMu);
    EnsureLoadedLocked();
    std::wstring key = NormalizeKey(fullPath);
    if (tagId == kTagNone || tagId > kTagCount) {
        if (g_tags.erase(key) > 0) {
            g_hasAnyTags.store(!g_tags.empty(), std::memory_order_release);
            SaveLocked();
        }
    } else {
        g_tags[key] = TagEntry{TrimTrailingSlash(fullPath), tagId};
        g_hasAnyTags.store(true, std::memory_order_release);
        SaveLocked();
    }
}

void SetFilesTag(const std::vector<std::wstring>& paths, uint8_t tagId) {
    if (paths.empty()) return;
    std::lock_guard<std::mutex> lock(g_tagMu);
    EnsureLoadedLocked();
    bool changed = false;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        std::wstring key = NormalizeKey(p);
        if (tagId == kTagNone || tagId > kTagCount) {
            if (g_tags.erase(key) > 0) changed = true;
        } else {
            g_tags[key] = TagEntry{TrimTrailingSlash(p), tagId};
            changed = true;
        }
    }
    if (changed) {
        g_hasAnyTags.store(!g_tags.empty(), std::memory_order_release);
        SaveLocked();
    }
}

void RenameFileTagPath(const std::wstring& oldPath, const std::wstring& newPath) {
    if (oldPath.empty() || newPath.empty()) return;
    std::lock_guard<std::mutex> lock(g_tagMu);
    EnsureLoadedLocked();
    std::wstring oldKey = NormalizeKey(oldPath);
    auto it = g_tags.find(oldKey);
    if (it == g_tags.end()) return;
    uint8_t tagId = it->second.tagId;
    g_tags.erase(it);
    g_tags[NormalizeKey(newPath)] = TagEntry{TrimTrailingSlash(newPath), tagId};
    g_hasAnyTags.store(!g_tags.empty(), std::memory_order_release);
    SaveLocked();
}

uint32_t GetTagColorRgb(uint8_t tagId) {
    switch (tagId) {
        case kTagRed:    return 0xFF453A;
        case kTagOrange: return 0xFF9F0A;
        case kTagYellow: return 0xFFD60A;
        case kTagGreen:  return 0x30D158;
        case kTagBlue:   return 0x0A84FF;
        case kTagPurple: return 0xBF5AF2;
        case kTagGray:   return 0x8E8E93;
        default:         return 0;
    }
}

COLORREF GetTagColorRef(uint8_t tagId) {
    uint32_t rgb = GetTagColorRgb(tagId);
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

PCWSTR GetTagLabel(uint8_t tagId, maci18n::UiLang lang) {
    switch (tagId) {
        case kTagRed:    return maci18n::Pick(lang, L"Red",    L"Rouge",  L"\u7ea2\u8272");
        case kTagOrange: return maci18n::Pick(lang, L"Orange", L"Orange", L"\u6a59\u8272");
        case kTagYellow: return maci18n::Pick(lang, L"Yellow", L"Jaune",  L"\u9ec4\u8272");
        case kTagGreen:  return maci18n::Pick(lang, L"Green",  L"Vert",   L"\u7eff\u8272");
        case kTagBlue:   return maci18n::Pick(lang, L"Blue",   L"Bleu",   L"\u84dd\u8272");
        case kTagPurple: return maci18n::Pick(lang, L"Purple", L"Violet", L"\u7d2b\u8272");
        case kTagGray:   return maci18n::Pick(lang, L"Gray",   L"Gris",   L"\u7070\u8272");
        default:         return maci18n::Pick(lang, L"None",   L"Aucune", L"\u65e0");
    }
}

int ParseTagFilterToken(const std::wstring& tokenLower) {
    if (tokenLower == L"any" || tokenLower == L"all" || tokenLower == L"*" ||
        tokenLower == L"tout" || tokenLower == L"\u5168\u90e8") {
        return -1;
    }
    if (tokenLower == L"red" || tokenLower == L"rouge" ||
        tokenLower == L"\u7ea2" || tokenLower == L"\u7ea2\u8272") return kTagRed;
    if (tokenLower == L"orange" ||
        tokenLower == L"\u6a59" || tokenLower == L"\u6a59\u8272") return kTagOrange;
    if (tokenLower == L"yellow" || tokenLower == L"jaune" ||
        tokenLower == L"\u9ec4" || tokenLower == L"\u9ec4\u8272") return kTagYellow;
    if (tokenLower == L"green" || tokenLower == L"vert" ||
        tokenLower == L"\u7eff" || tokenLower == L"\u7eff\u8272") return kTagGreen;
    if (tokenLower == L"blue" || tokenLower == L"bleu" ||
        tokenLower == L"\u84dd" || tokenLower == L"\u84dd\u8272") return kTagBlue;
    if (tokenLower == L"purple" || tokenLower == L"violet" ||
        tokenLower == L"\u7d2b" || tokenLower == L"\u7d2b\u8272") return kTagPurple;
    if (tokenLower == L"gray" || tokenLower == L"grey" || tokenLower == L"gris" ||
        tokenLower == L"\u7070" || tokenLower == L"\u7070\u8272") return kTagGray;
    return 0;
}

}  // namespace finder
