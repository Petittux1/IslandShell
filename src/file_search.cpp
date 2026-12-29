#include "windhawk_api.h"
#include "mac_i18n.h"
#include "usn_index.h"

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
    {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &p)) && p) {
            profileDir = p;
            CoTaskMemFree(p);
        }
    }

    // Fast path: unprivileged NTFS USN journal whole-PC name index (0% idle CPU).
    auto& idx = usnindex::GlobalIndex();
    idx.TriggerRefreshIfStale(30000);
    if (idx.IsReady()) {
        auto fastHits = idx.Search(trimmed, L"", cancelGen, expectedGen, maxHits, false);
        if (cancelled()) return 0;
        if (!fastHits.empty()) {
            size_t count = std::min(fastHits.size(), maxHits);
            for (size_t i = 0; i < count; i++) {
                const auto& h = fastHits[i];
                wcsncpy_s(outHits[i].name, h.name.c_str(), _TRUNCATE);
                wcsncpy_s(outHits[i].path, h.fullPath.c_str(), _TRUNCATE);
                std::wstring folderStr = FriendlyFolderDisplay(h.dir, profileDir);
                wcsncpy_s(outHits[i].folder, folderStr.c_str(), _TRUNCATE);
                outHits[i].isDir = h.isDir ? TRUE : FALSE;
            }
            return count;
        }
    }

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

namespace {

struct SettingEntry {
    PCWSTR enTitle;
    PCWSTR frTitle;
    PCWSTR zhTitle;
    bool isTool;
    PCWSTR target;
    PCWSTR args;
    WCHAR glyph;
    PCWSTR keywords;
};

constexpr SettingEntry kSettingsCatalog[] = {
    // --- Built-in apps (bare sibling exe targets resolve next to our exe) ---
    {L"MacTerminal", L"MacTerminal (Terminal)", L"MacTerminal \u7ec8\u7aef", true,
     L"MacTerminal.exe", L"", 0xE756,
     L"terminal shell console \u7ec8\u7aef"},
    {L"MacSnip", L"MacSnip (Capture d'\u00e9cran)", L"MacSnip \u622a\u56fe\u5f55\u5c4f", true,
     L"MacSnip.exe", L"", 0xE722,
     L"snip snipping screenshot screen capture record video 30fps 50fps 60fps 120fps capture ecran video enregistrer outil capture \u622a\u56fe \u5f55\u5c4f \u5c4f\u5e55\u5f55\u5236"},
    {L"Check for Updates", L"V\u00e9rifier les mises \u00e0 jour", L"\u68c0\u67e5\u66f4\u65b0 (MacUpdater)", true,
     L"MacUpdater.exe", L"", 0xE895,
     L"update updater upgrade version github gitcode mise a jour maj \u66f4\u65b0 \u5347\u7ea7 \u68c0\u67e5\u66f4\u65b0"},

    // --- Mouse & Input Devices ---
    {L"Mouse settings", L"Param\u00e8tres de la souris", L"\u9f20\u6807\u8bbe\u7f6e", false,
     L"ms-settings:mousetouchpad", L"", 0xE962,
     L"mouse souris \u9f20\u6807 \u6307\u9488 \u6eda\u8f6e pointer cursor wheel speed scroll sensitivity dpi"},
    {L"Touchpad settings", L"Param\u00e8tres du pav\u00e9 tactile", L"\u89e6\u63a7\u677f\u8bbe\u7f6e", false,
     L"ms-settings:devices-touchpad", L"", 0xEFA5,
     L"touchpad trackpad pave tactile \u89e6\u63a7\u677f gesture"},
    {L"Keyboard & Typing settings", L"Clavier et saisie", L"\u952e\u76d8\u4e0e\u8f93\u5165\u8bbe\u7f6e", false,
     L"ms-settings:typing", L"", 0xE765,
     L"keyboard typing spell clavier saisie \u952e\u76d8 \u8f93\u5165 \u62fc\u5199"},
    {L"Pen & Windows Ink", L"Stylet et Windows Ink", L"\u7b14\u548c Windows Ink", false,
     L"ms-settings:pen", L"", 0xEDC6,
     L"pen stylus ink stylet \u89e6\u63a7\u7b14 \u624b\u5199"},
    {L"Bluetooth & devices", L"Bluetooth et appareils", L"\u84dd\u7259\u548c\u5176\u4ed6\u8bbe\u5907", false,
     L"ms-settings:bluetooth", L"", 0xE702,
     L"bluetooth devices peripheriques appareils \u84dd\u7259 \u8bbe\u5907 pair audio headphones"},
    {L"Printers & scanners", L"Imprimantes et scanners", L"\u6253\u5370\u673a\u548c\u626b\u63cf\u4eea", false,
     L"ms-settings:printers", L"", 0xE749,
     L"printer scanner imprimante \u6253\u5370\u673a \u626b\u63cf\u4eea"},
    {L"USB settings", L"Param\u00e8tres USB", L"USB \u8bbe\u7f6e", false,
     L"ms-settings:usb", L"", 0xE88E,
     L"usb drive port \u95ea\u5b58 U\u76d8"},
    {L"Cameras", L"Cam\u00e9ras", L"\u6444\u50cf\u5934\u8bbe\u7f6e", false,
     L"ms-settings:camera", L"", 0xE722,
     L"camera webcam \u6444\u50cf\u5934 \u76f8\u673a"},
    {L"AutoPlay", L"Ex\u00e9cution automatique", L"\u81ea\u52a8\u64ad\u653e", false,
     L"ms-settings:autoplay", L"", 0xE768,
     L"autoplay execution automatique \u81ea\u52a8\u64ad\u653e media usb"},

    // --- System, Display & Audio ---
    {L"Windows Settings", L"Param\u00e8tres Windows", L"Windows \u7cfb\u7edf\u8bbe\u7f6e", false,
     L"ms-settings:", L"", 0xE713,
     L"settings preferences parametres reglages \u8bbe\u7f6e \u7cfb\u7edf\u8bbe\u7f6e control"},
    {L"System settings", L"Param\u00e8tres syst\u00e8me", L"\u7cfb\u7edf\u4e3b\u9875", false,
     L"ms-settings:system", L"", 0xE770,
     L"systeme system \u7cfb\u7edf"},
    {L"Display settings", L"Param\u00e8tres d'affichage", L"\u663e\u793a\u8bbe\u7f6e", false,
     L"ms-settings:display", L"", 0xE7F4,
     L"display monitor screen resolution refresh hdr scale brightness ecran affichage \u663e\u793a \u5c4f\u5e55 \u663e\u793a\u5668 \u5206\u8fa8\u7387 \u5237\u65b0\u7387 \u7f29\u653e \u4eae\u5ea6"},
    {L"Night light", L"\u00c9clairage nocturne", L"\u591c\u95f4\u6a21\u5f0f", false,
     L"ms-settings:nightlight", L"", 0xE708,
     L"night light blue filter nocturne \u591c\u95f4\u6a21\u5f0f \u62a4\u773c"},
    {L"Graphics & GPU settings", L"Param\u00e8tres graphiques (GPU)", L"\u663e\u793a\u5361\u4e0e\u56fe\u5f62\u8bbe\u7f6e", false,
     L"ms-settings:display-advancedgraphics", L"", 0xF211,
     L"graphics gpu nvidia amd intel graphiques \u663e\u5361 \u56fe\u5f62\u6027\u80fd"},
    {L"Sound settings", L"Param\u00e8tres de son", L"\u58f0\u97f3\u8bbe\u7f6e", false,
     L"ms-settings:sound", L"", 0xE767,
     L"sound audio speaker mic headphone volume son \u58f0\u97f3 \u97f3\u9891 \u626c\u58f0\u5668 \u9ea6\u514b\u98ce \u97f3\u91cf"},
    {L"Volume mixer", L"M\u00e9langeur de volume", L"\u97f3\u91cf\u5408\u6210\u5668", false,
     L"ms-settings:apps-volume", L"", 0xE995,
     L"volume mixer melangeur \u97f3\u91cf\u5408\u6210\u5668 app audio"},
    {L"Notifications & actions", L"Notifications et actions", L"\u901a\u77e5\u548c\u64cd\u4f5c", false,
     L"ms-settings:notifications", L"", 0xEA8F,
     L"notification banner \u901a\u77e5 \u6a2a\u5e45"},
    {L"Focus / Do not disturb", L"Concentration / Ne pas d\u00e9ranger", L"\u4e13\u6ce8\u52a9\u624b / \u52ff\u6270", false,
     L"ms-settings:quiethours", L"", 0xE708,
     L"focus assist quiet hours do not disturb concentration \u4e13\u6ce8 \u52ff\u6270"},
    {L"Power & battery", L"Alimentation et batterie", L"\u7535\u6e90\u548c\u7535\u6c60", false,
     L"ms-settings:powersleep", L"", 0xE83F,
     L"power battery sleep hibernate energie alimentation batterie veille \u7535\u6e90 \u7535\u6c60 \u7761\u7720 \u7eed\u822a"},
    {L"Storage settings", L"Stockage", L"\u5b58\u50a8\u8bbe\u7f6e", false,
     L"ms-settings:storagesense", L"", 0xEDA2,
     L"storage disk space cleanup stockage disque \u5b58\u50a8 \u78c1\u76d8\u7a7a\u95f4"},
    {L"Multitasking", L"Multit\u00e2che", L"\u591a\u4efb\u52a1\u5904\u7406", false,
     L"ms-settings:multitasking", L"", 0xE7C4,
     L"multitasking snap windows alt tab multitache \u591a\u4efb\u52a1 \u5206\u5c4f"},
    {L"Clipboard settings", L"Presse-papiers", L"\u526a\u8d34\u677f\u8bbe\u7f6e", false,
     L"ms-settings:clipboard", L"", 0xE77F,
     L"clipboard history presse-papiers \u526a\u8d34\u677f"},
    {L"Remote Desktop", L"Bureau \u00e0 distance", L"\u8fdc\u7a0b\u684c\u9762", false,
     L"ms-settings:remotedesktop", L"", 0xE8AF,
     L"remote desktop rdp bureau a distance \u8fdc\u7a0b\u684c\u9762"},
    {L"About this PC", L"\u00c0 propos du syst\u00e8me", L"\u5173\u4e8e\u672c\u673a", false,
     L"ms-settings:about", L"", 0xE946,
     L"about specs version pc ram cpu a propos \u5173\u4e8e \u7cfb\u7edf\u4fe1\u606f \u914d\u7f6e"},

    // --- Network & Internet ---
    {L"Network & internet", L"R\u00e9seau et Internet", L"\u7f51\u7edc\u548c Internet", false,
     L"ms-settings:network-status", L"", 0xE968,
     L"network internet reseau \u7f51\u7edc status"},
    {L"Wi-Fi settings", L"Param\u00e8tres Wi-Fi", L"WLAN / Wi-Fi \u8bbe\u7f6e", false,
     L"ms-settings:network-wifi", L"", 0xE701,
     L"wifi wi-fi wlan wireless sans fil \u65e0\u7ebf\u7f51\u7edc"},
    {L"Ethernet settings", L"Param\u00e8tres Ethernet", L"\u4ee5\u592a\u7f51\u8bbe\u7f6e", false,
     L"ms-settings:network-ethernet", L"", 0xE839,
     L"ethernet lan wired cable filaire \u4ee5\u592a\u7f51 \u6709\u7ebf\u7f51\u7edc"},
    {L"VPN settings", L"Param\u00e8tres VPN", L"VPN \u8bbe\u7f6e", false,
     L"ms-settings:network-vpn", L"", 0xE705,
     L"vpn tunnel \u865a\u62df\u4e13\u7f51"},
    {L"Proxy settings", L"Param\u00e8tres proxy", L"\u4ee3\u7406\u670d\u52a1\u5668\u8bbe\u7f6e", false,
     L"ms-settings:network-proxy", L"", 0xE774,
     L"proxy pac \u4ee3\u7406 \u7aef\u53e3"},
    {L"Mobile hotspot", L"Point d'acc\u00e8s sans fil mobile", L"\u79fb\u52a8\u70ed\u70b9", false,
     L"ms-settings:network-mobilehotspot", L"", 0xE704,
     L"hotspot partage connexion \u70ed\u70b9"},
    {L"Airplane mode", L"Mode Avion", L"\u98de\u884c\u6a21\u5f0f", false,
     L"ms-settings:network-airplanemode", L"", 0xE709,
     L"airplane avion \u98de\u884c\u6a21\u5f0f"},
    {L"Network Connections (Adapters)", L"Connexions r\u00e9seau (Cartes)", L"\u7f51\u7edc\u8fde\u63a5 (\u9002\u914d\u5668)", true,
     L"control.exe", L"ncpa.cpl", 0xE839,
     L"ncpa.cpl adapter network connections cartes reseau ip dns \u7f51\u5361 \u7f51\u7edc\u8fde\u63a5"},

    // --- Personalization ---
    {L"Personalization", L"Personnalisation", L"\u4e2a\u6027\u5316", false,
     L"ms-settings:personalization", L"", 0xE771,
     L"personalization appearance personnaliser \u4e2a\u6027\u5316 \u5916\u89c2"},
    {L"Background & Wallpaper", L"Arri\u00e8re-plan / Fond d'\u00e9cran", L"\u80cc\u666f\u4e0e\u58c1\u7eb8", false,
     L"ms-settings:personalization-background", L"", 0xEB9F,
     L"wallpaper background fond d'ecran arriere-plan \u58c1\u7eb8 \u80cc\u666f"},
    {L"Colors & Dark mode", L"Couleurs et mode sombre", L"\u989c\u8272\u4e0e\u6df1\u8272\u6a21\u5f0f", false,
     L"ms-settings:colors", L"", 0xE790,
     L"color dark light theme accent couleur sombre clair \u989c\u8272 \u6df1\u8272 \u6d45\u8272"},
    {L"Themes", L"Th\u00e8mes", L"\u4e3b\u9898", false,
     L"ms-settings:themes", L"", 0xE771,
     L"themes \u4e3b\u9898"},
    {L"Lock screen", L"\u00c9cran de verrouillage", L"\u9501\u5c4f\u754c\u9762", false,
     L"ms-settings:lockscreen", L"", 0xE72E,
     L"lock screen verrouillage \u9501\u5c4f"},
    {L"Fonts", L"Polices", L"\u5b57\u4f53", false,
     L"ms-settings:fonts", L"", 0xE8D2,
     L"fonts polices \u5b57\u4f53"},
    {L"Start settings", L"Menu D\u00e9marrer", L"\u5f00\u59cb\u83dc\u5355\u8bbe\u7f6e", false,
     L"ms-settings:personalization-start", L"", 0xE71D,
     L"start demarrer \u5f00\u59cb\u83dc\u5355"},
    {L"Taskbar settings", L"Barre des t\u00e2ches", L"\u4efb\u52a1\u680f\u8bbe\u7f6e", false,
     L"ms-settings:taskbar", L"", 0xE75E,
     L"taskbar barre des taches \u4efb\u52a1\u680f"},

    // --- Apps ---
    {L"Installed apps", L"Applications install\u00e9es", L"\u5df2\u5b89\u88c5\u7684\u5e94\u7528", false,
     L"ms-settings:appsfeatures", L"", 0xE71D,
     L"apps uninstall installer desinstaller \u5e94\u7528 \u5378\u8f7d \u7a0b\u5e8f"},
    {L"Default apps", L"Applications par d\u00e9faut", L"\u9ed8\u8ba4\u5e94\u7528", false,
     L"ms-settings:defaultapps", L"", 0xE8F1,
     L"default apps browser par defaut navigateur \u9ed8\u8ba4\u5e94\u7528 \u6d4f\u89c8\u5668"},
    {L"Startup apps", L"Applications au d\u00e9marrage", L"\u5f00\u673a\u542f\u52a8\u5e94\u7528", false,
     L"ms-settings:startupapps", L"", 0xE7B5,
     L"startup autostart demarrage \u5f00\u673a \u542f\u52a8\u9879"},
    {L"Optional features", L"Fonctionnalit\u00e9s facultatives", L"\u53ef\u9009\u529f\u80fd", false,
     L"ms-settings:optionalfeatures", L"", 0xE74C,
     L"optional features \u53ef\u9009\u529f\u80fd wsl hyper-v"},
    {L"Programs & Features (Classic)", L"Programmes et fonctionnalit\u00e9s", L"\u7a0b\u5e8f\u548c\u529f\u80fd", true,
     L"control.exe", L"appwiz.cpl", 0xE71D,
     L"appwiz.cpl uninstall programs \u5378\u8f7d\u7a0b\u5e8f"},

    // --- Accounts ---
    {L"Accounts & Your info", L"Comptes et informations", L"\u8d26\u6237\u4e0e\u7528\u6237\u4fe1\u606f", false,
     L"ms-settings:yourinfo", L"", 0xE77B,
     L"account user profile compte utilisateur \u8d26\u6237 \u7528\u6237"},
    {L"Sign-in options & PIN", L"Options de connexion (PIN / Hello)", L"\u767b\u5f55\u9009\u9879 (PIN / \u5bc6\u7801)", false,
     L"ms-settings:signinoptions", L"", 0xE8D7,
     L"password pin fingerprint hello signin mot de passe connexion \u5bc6\u7801 \u6307\u7eb9 \u767b\u5f55"},
    {L"Other users", L"Autres utilisateurs", L"\u5176\u4ed6\u7528\u6237", false,
     L"ms-settings:otherusers", L"", 0xE716,
     L"family users utilisateurs \u5176\u4ed6\u7528\u6237"},
    {L"Work or school account", L"Compte professionnel ou scolaire", L"\u8fde\u63a5\u5de5\u4f5c\u6216\u5b66\u6821\u8d26\u6237", false,
     L"ms-settings:workplace", L"", 0xE821,
     L"work school entra azure domain \u5de5\u4f5c \u5b66\u6821"},

    // --- Time & Language ---
    {L"Date & time", L"Date et heure", L"\u65e5\u671f\u548c\u65f6\u95f4", false,
     L"ms-settings:dateandtime", L"", 0xE916,
     L"date time timezone clock heure fuseau horloge \u65e5\u671f \u65f6\u95f4 \u65f6\u533a"},
    {L"Language & region", L"Langue et r\u00e9gion", L"\u8bed\u8a00\u548c\u533a\u57df", false,
     L"ms-settings:regionlanguage", L"", 0xE774,
     L"language region ime keyboard input langue clavier \u8bed\u8a00 \u533a\u57df \u8f93\u5165\u6cd5"},
    {L"Regional format", L"Format r\u00e9gional", L"\u533a\u57df\u683c\u5f0f", false,
     L"ms-settings:regionformatting", L"", 0xE774,
     L"region country format pays \u5730\u533a"},
    {L"Speech recognition", L"Voix", L"\u8bed\u97f3", false,
     L"ms-settings:speech", L"", 0xE720,
     L"speech voice voix \u8bed\u97f3"},

    // --- Gaming ---
    {L"Game Mode", L"Mode Jeu", L"\u6e38\u620f\u6a21\u5f0f", false,
     L"ms-settings:gaming-gamemode", L"", 0xE7FC,
     L"game mode gaming jeu \u6e38\u620f\u6a21\u5f0f"},
    {L"Xbox Game Bar", L"Game Bar", L"Game Bar", false,
     L"ms-settings:gaming-gamebar", L"", 0xE7FC,
     L"xbox game bar \u6e38\u620f\u680f"},
    {L"Gaming captures", L"Captures de jeu", L"\u6e38\u620f\u6444\u50cf\u4e0e\u622a\u56fe", false,
     L"ms-settings:gaming-gamedvr", L"", 0xE714,
     L"capture record dvr enregistrement \u5f55\u5c4f \u622a\u56fe"},

    // --- Accessibility ---
    {L"Accessibility", L"Accessibilit\u00e9", L"\u8f85\u52a9\u529f\u80fd", false,
     L"ms-settings:easeofaccess", L"", 0xE776,
     L"accessibility ease of access accessibilite \u8f85\u52a9\u529f\u80fd"},
    {L"Text size & Visual effects", L"Taille du texte et effets visuels", L"\u6587\u672c\u5927\u5c0f\u4e0e\u89c6\u89c9\u6548\u679c", false,
     L"ms-settings:easeofaccess-display", L"", 0xE8E9,
     L"text size font transparency animation effets visuels \u6587\u672c\u5927\u5c0f \u900f\u660e\u6548\u679c"},
    {L"Magnifier", L"Loupe", L"\u653e\u5927\u955c", false,
     L"ms-settings:easeofaccess-magnifier", L"", 0xE8A3,
     L"magnifier zoom loupe \u653e\u5927\u955c"},
    {L"Color filters", L"Filtres de couleur", L"\u989c\u8272\u6ee4\u955c", false,
     L"ms-settings:easeofaccess-colorfilter", L"", 0xE790,
     L"color filter daltonien \u989c\u8272\u6ee4\u955c \u8272\u76f2"},

    // --- Update, Security & Privacy ---
    {L"Windows Update", L"Windows Update (Mises \u00e0 jour)", L"Windows \u66f4\u65b0", false,
     L"ms-settings:windowsupdate", L"", 0xE777,
     L"update mise a jour mises a jour maj patch \u66f4\u65b0 \u7cfb\u7edf\u66f4\u65b0"},
    {L"Windows Security (Defender)", L"S\u00e9curit\u00e9 Windows (Defender)", L"Windows \u5b89\u5168\u4e2d\u5fc3", false,
     L"windowsdefender:", L"", 0xE83D,
     L"security defender antivirus firewall securite \u5b89\u5168 \u6740\u6bd2 \u9632\u75c5\u6bd2"},
    {L"Windows Defender Firewall", L"Pare-feu Windows Defender", L"Windows Defender \u9632\u706b\u5899", true,
     L"wf.msc", L"", 0xE83D,
     L"wf.msc firewall pare-feu parefeu \u9632\u706b\u5899"},
    {L"Recovery & Reset PC", L"R\u00e9cup\u00e9ration et r\u00e9initialisation", L"\u6062\u590d\u4e0e\u91cd\u7f6e\u6b64\u7535\u8111", false,
     L"ms-settings:recovery", L"", 0xE777,
     L"recovery reset bios uefi recuperation reinitialiser \u6062\u590d \u91cd\u7f6e"},
    {L"Windows Backup", L"Sauvegarde Windows", L"Windows \u5907\u4efd", false,
     L"ms-settings:backup", L"", 0xE7B8,
     L"backup sauvegarde \u5907\u4efd"},
    {L"Privacy & security", L"Confidentialit\u00e9 et s\u00e9curit\u00e9", L"\u9690\u79c1\u548c\u5b89\u5168\u6027", false,
     L"ms-settings:privacy", L"", 0xE72E,
     L"privacy permission confidentialite \u9690\u79c1 \u6743\u9650"},
    {L"Microphone privacy", L"Confidentialit\u00e9 du microphone", L"\u9ea6\u514b\u98ce\u6743\u9650", false,
     L"ms-settings:privacy-microphone", L"", 0xE720,
     L"microphone privacy permission micro \u9ea6\u514b\u98ce \u6743\u9650"},
    {L"Camera privacy", L"Confidentialit\u00e9 de la cam\u00e9ra", L"\u76f8\u673a\u6743\u9650", false,
     L"ms-settings:privacy-webcam", L"", 0xE722,
     L"camera webcam privacy \u76f8\u673a \u6444\u50cf\u5934 \u6743\u9650"},
    {L"Location privacy", L"Confidentialit\u00e9 de la localisation", L"\u4f4d\u7f6e\u6743\u9650", false,
     L"ms-settings:privacy-location", L"", 0xE707,
     L"location gps localisation \u4f4d\u7f6e \u5b9a\u4f4d"},
    {L"For developers", L"Espace d\u00e9veloppeurs", L"\u5f00\u53d1\u8005\u9009\u9879", false,
     L"ms-settings:developers", L"", 0xE943,
     L"developer dev mode sudo developpeur \u5f00\u53d1\u8005\u6a21\u5f0f"},
    {L"Activation & License", L"Activation Windows", L"\u6fc0\u6d3b\u4e0e\u8bb8\u53ef\u8bc1", false,
     L"ms-settings:activation", L"", 0xE8D7,
     L"activation license key licence cle \u6fc0\u6d3b \u5bc6\u94a5"},
    {L"Troubleshoot", L"R\u00e9solution des probl\u00e8mes", L"\u7591\u96be\u89e3\u7b54", false,
     L"ms-settings:troubleshoot", L"", 0xE90F,
     L"troubleshoot fix diag depannage \u7591\u96be\u89e3\u7b54"},

    // --- Windows Services & System Admin Tools ---
    {L"Windows Services", L"Services Windows", L"Windows \u670d\u52a1", true,
     L"services.msc", L"", 0xE90F,
     L"services.msc service services daemon windows service \u670d\u52a1 \u7cfb\u7edf\u670d\u52a1 \u540e\u53f0\u670d\u52a1"},
    {L"Device Manager", L"Gestionnaire de p\u00e9riph\u00e9riques", L"\u8bbe\u5907\u7ba1\u7406\u5668", true,
     L"devmgmt.msc", L"", 0xE770,
     L"devmgmt.msc device manager driver peripherique pilote \u8bbe\u5907\u7ba1\u7406\u5668 \u9a71\u52a8"},
    {L"Disk Management", L"Gestion des disques", L"\u78c1\u76d8\u7ba1\u7406", true,
     L"diskmgmt.msc", L"", 0xEDA2,
     L"diskmgmt.msc partition volume drive disk disque \u78c1\u76d8\u7ba1\u7406 \u5206\u533a"},
    {L"Event Viewer", L"Observateur d'\u00e9v\u00e9nements", L"\u4e8b\u4ef6\u67e5\u770b\u5668", true,
     L"eventvwr.msc", L"", 0xE7BA,
     L"eventvwr.msc event log crash evenement journal \u4e8b\u4ef6\u67e5\u770b\u5668 \u65e5\u5fd7"},
    {L"Task Scheduler", L"Planificateur de t\u00e2ches", L"\u4efb\u52a1\u8ba1\u5212\u7a0b\u5e8f", true,
     L"taskschd.msc", L"", 0xE916,
     L"taskschd.msc schedule cron tache planificateur \u4efb\u52a1\u8ba1\u5212\u7a0b\u5e8f \u5b9a\u65f6\u4efb\u52a1"},
    {L"Computer Management", L"Gestion de l'ordinateur", L"\u8ba1\u7b97\u673a\u7ba1\u7406", true,
     L"compmgmt.msc", L"", 0xE770,
     L"compmgmt.msc computer management ordinateur \u8ba1\u7b97\u673a\u7ba1\u7406"},
    {L"Group Policy Editor", L"\u00c9diteur de strat\u00e9gie de groupe", L"\u672c\u5730\u7ec4\u7b56\u7565\u7f16\u8f91\u5668", true,
     L"gpedit.msc", L"", 0xE72E,
     L"gpedit.msc group policy strategie groupe \u7ec4\u7b56\u7565"},
    {L"Registry Editor", L"\u00c9diteur du Registre", L"\u6ce8\u518c\u8868\u7f16\u8f91\u5668", true,
     L"regedit.exe", L"", 0xE713,
     L"regedit registry registre \u6ce8\u518c\u8868"},
    {L"System Configuration", L"Configuration du syst\u00e8me", L"\u7cfb\u7edf\u914d\u7f6e", true,
     L"msconfig.exe", L"", 0xE713,
     L"msconfig boot startup config demarrage \u7cfb\u7edf\u914d\u7f6e \u5f15\u5bfc"},
    {L"System Information", L"Informations syst\u00e8me", L"\u7cfb\u7edf\u4fe1\u606f", true,
     L"msinfo32.exe", L"", 0xE946,
     L"msinfo32 system info bios hardware materiel \u7cfb\u7edf\u4fe1\u606f \u786c\u4ef6"},
    {L"Resource Monitor", L"Moniteur de ressources", L"\u8d44\u6e90\u76d1\u89c6\u5668", true,
     L"resmon.exe", L"", 0xE9D9,
     L"resmon resource monitor cpu network disk ressources \u8d44\u6e90\u76d1\u89c6\u5668"},
    {L"Performance Monitor", L"Moniteur de performances", L"\u6027\u80fd\u76d1\u89c6\u5668", true,
     L"perfmon.msc", L"", 0xE9D9,
     L"perfmon performance counters \u6027\u80fd\u76d1\u89c6\u5668"},
    {L"DirectX Diagnostic (dxdiag)", L"Outil de diagnostic DirectX", L"DirectX \u8bca\u65ad\u5de5\u5177", true,
     L"dxdiag.exe", L"", 0xE7FC,
     L"dxdiag directx gpu display sound diagnostic \u8bca\u65ad"},
    {L"Environment Variables", L"Variables d'environnement", L"\u73af\u5883\u53d8\u91cf", true,
     L"rundll32.exe", L"sysdm.cpl,EditEnvironmentVariables", 0xE943,
     L"env path environment variables environnement \u73af\u5883\u53d8\u91cf \u7cfb\u7edf\u53d8\u91cf"},
    {L"Control Panel", L"Panneau de configuration", L"\u63a7\u5236\u9762\u677f", true,
     L"control.exe", L"", 0xE713,
     L"control panel panneau de configuration \u63a7\u5236\u9762\u677f"},
    {L"Mouse Properties (Classic)", L"Propri\u00e9t\u00e9s de la souris (Classique)", L"\u9f20\u6807\u5c5e\u6027 (\u7ecf\u5178)", true,
     L"control.exe", L"main.cpl", 0xE962,
     L"main.cpl mouse pointer acceleration souris pointeur \u9f20\u6807\u5c5e\u6027 \u79fb\u52a8\u901f\u5ea6"},
    {L"Sound Control Panel (Classic)", L"Son (Panneau classique)", L"\u58f0\u97f3\u63a7\u5236\u9762\u677f (\u7ecf\u5178)", true,
     L"control.exe", L"mmsys.cpl", 0xE767,
     L"mmsys.cpl audio playback recording son lecture enregistrement \u58f0\u97f3\u9762\u677f \u64ad\u653e \u5f55\u5236"},
    {L"Power Options (Classic)", L"Options d'alimentation (Classique)", L"\u7535\u6e90\u9009\u9879 (\u7ecf\u5178)", true,
     L"control.exe", L"powercfg.cpl", 0xE83F,
     L"powercfg.cpl power plan alimentation mode performance \u7535\u6e90\u8ba1\u5212"},
    {L"Credential Manager", L"Gestionnaire d'identification", L"\u51ed\u636e\u7ba1\u7406\u5668", true,
     L"control.exe", L"/name Microsoft.CredentialManager", 0xE8D7,
     L"credential manager passwords identifiants \u51ed\u636e\u7ba1\u7406\u5668"},
    {L"Disk Cleanup", L"Nettoyage de disque", L"\u78c1\u76d8\u6e05\u7406", true,
     L"cleanmgr.exe", L"", 0xE74D,
     L"cleanmgr disk cleanup nettoyage disque \u78c1\u76d8\u6e05\u7406"},
};

bool HasNonAscii(const std::wstring& s) {
    for (WCHAR ch : s) {
        if (ch >= 0x80) return true;
    }
    return false;
}

PCWSTR PickEntryTitle(const SettingEntry& e, maci18n::UiLang lang) {
    switch (lang) {
        case maci18n::UiLang::Fr: return e.frTitle;
        case maci18n::UiLang::Zh: return e.zhTitle;
        case maci18n::UiLang::En:
        default:
            return e.enTitle;
    }
}

struct RankedSetting {
    size_t idx;
    int score;
};

maci18n::UiLang UiLangFromInt(int uiLang) {
    if (uiLang == static_cast<int>(maci18n::UiLang::Fr)) return maci18n::UiLang::Fr;
    if (uiLang == static_cast<int>(maci18n::UiLang::Zh)) return maci18n::UiLang::Zh;
    return maci18n::UiLang::En;
}

void FillSettingHit(const SettingEntry& e, maci18n::UiLang lang, WH_SETTING_SEARCH_HIT& out) {
    PCWSTR title = PickEntryTitle(e, lang);
    PCWSTR subtitle = e.isTool
        ? maci18n::Pick(lang, L"System Tool", L"Outil syst\u00e8me", L"\u7cfb\u7edf\u5de5\u5177")
        : maci18n::Pick(lang, L"Windows Settings", L"Param\u00e8tres Windows", L"Windows \u8bbe\u7f6e");
    wcsncpy_s(out.title, title, _TRUNCATE);
    wcsncpy_s(out.subtitle, subtitle, _TRUNCATE);
    wcsncpy_s(out.target, e.target, _TRUNCATE);
    if (wcscmp(e.target, L"MacTerminal.exe") == 0 || wcscmp(e.target, L"MacSnip.exe") == 0 ||
        wcscmp(e.target, L"MacUpdater.exe") == 0) {
        WCHAR mod[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
        WCHAR* slash = (n && n < ARRAYSIZE(mod)) ? wcsrchr(mod, L'\\') : nullptr;
        if (slash) {
            slash[1] = L'\0';
            const std::wstring full = std::wstring(mod) + e.target;
            wcsncpy_s(out.target, full.c_str(), _TRUNCATE);
        }
    }
    wcsncpy_s(out.args, e.args ? e.args : L"", _TRUNCATE);
    out.glyph = e.glyph;
}

}  // namespace

size_t WhShim_SearchSettings(PCWSTR query,
                             int uiLang,
                             WH_SETTING_SEARCH_HIT* outHits,
                             size_t maxHits) {
    if (!query || !outHits || maxHits == 0) return 0;

    std::wstring trimmed = TrimW(query);
    if (trimmed.empty()) return 0;
    if (trimmed.size() < 2 && !HasNonAscii(trimmed)) return 0;

    std::vector<std::wstring> words = SplitWords(trimmed);
    if (words.empty()) return 0;

    const maci18n::UiLang lang = UiLangFromInt(uiLang);

    const bool queryHasCpl = ContainsLinguistic(trimmed, L".cpl");
    std::vector<RankedSetting> matches;

    for (size_t i = 0; i < ARRAYSIZE(kSettingsCatalog); i++) {
        const auto& e = kSettingsCatalog[i];
        std::wstring localTitle = PickEntryTitle(e, lang);

        std::wstring hay;
        hay.reserve(256);
        hay += e.enTitle;
        hay.push_back(L' ');
        hay += e.frTitle;
        hay.push_back(L' ');
        hay += e.zhTitle;
        hay.push_back(L' ');
        hay += e.keywords;
        hay.push_back(L' ');
        hay += e.target;
        if (e.args && e.args[0]) {
            hay.push_back(L' ');
            hay += e.args;
        }

        bool allMatch = true;
        for (const auto& w : words) {
            if (!ContainsLinguistic(hay, w)) {
                allMatch = false;
                break;
            }
        }
        if (!allMatch) continue;

        int score = 100;
        if (EqualsLinguistic(localTitle, trimmed) ||
            EqualsLinguistic(e.enTitle, trimmed) ||
            EqualsLinguistic(e.frTitle, trimmed) ||
            EqualsLinguistic(e.zhTitle, trimmed)) {
            score += 1000;
        } else if (StartsWithLinguistic(localTitle, trimmed)) {
            score += 600;
        } else if (StartsWithLinguistic(e.enTitle, trimmed) ||
                   StartsWithLinguistic(e.frTitle, trimmed) ||
                   StartsWithLinguistic(e.zhTitle, trimmed)) {
            score += 450;
        } else if (ContainsLinguistic(localTitle, trimmed)) {
            score += 300;
        } else if (ContainsLinguistic(e.enTitle, trimmed) ||
                   ContainsLinguistic(e.frTitle, trimmed) ||
                   ContainsLinguistic(e.zhTitle, trimmed)) {
            score += 200;
        }

        bool allWordsInLocalTitle = true;
        for (const auto& w : words) {
            if (ContainsLinguistic(localTitle, w) ||
                ContainsLinguistic(e.enTitle, w) ||
                ContainsLinguistic(e.frTitle, w) ||
                ContainsLinguistic(e.zhTitle, w)) {
                score += 20;
            } else {
                allWordsInLocalTitle = false;
            }
        }
        if (allWordsInLocalTitle && ContainsLinguistic(localTitle, words[0])) {
            score += 120;
        }
        if (StartsWithLinguistic(e.target, trimmed)) {
            score += 80;
        }
        if (!queryHasCpl && wcsncmp(e.target, L"ms-settings:", 12) == 0) {
            score += 15;
        }

        matches.push_back({i, score});
    }

    if (matches.empty()) return 0;

    std::sort(matches.begin(), matches.end(), [&](const RankedSetting& a, const RankedSetting& b) {
        if (a.score != b.score) return a.score > b.score;
        return wcscmp(PickEntryTitle(kSettingsCatalog[a.idx], lang),
                      PickEntryTitle(kSettingsCatalog[b.idx], lang)) < 0;
    });

    size_t count = std::min(matches.size(), maxHits);
    for (size_t i = 0; i < count; i++) {
        FillSettingHit(kSettingsCatalog[matches[i].idx], lang, outHits[i]);
    }
    return count;
}

BOOL WhShim_FindSettingByKey(PCWSTR settingKey,
                             int uiLang,
                             WH_SETTING_SEARCH_HIT* outHit) {
    if (!settingKey || !settingKey[0] || !outHit) return FALSE;
    const std::wstring key(settingKey);
    const size_t sep = key.find(L'|');
    std::wstring wantTarget = (sep == std::wstring::npos) ? key : key.substr(0, sep);
    // Favorites store the resolved path; the catalog holds the bare name.
    if (wantTarget.ends_with(L"\\MacTerminal.exe")) wantTarget = L"MacTerminal.exe";
    else if (wantTarget.ends_with(L"\\MacSnip.exe")) wantTarget = L"MacSnip.exe";
    const std::wstring wantArgs = (sep == std::wstring::npos) ? std::wstring() : key.substr(sep + 1);
    const maci18n::UiLang lang = UiLangFromInt(uiLang);

    for (size_t i = 0; i < ARRAYSIZE(kSettingsCatalog); i++) {
        const auto& e = kSettingsCatalog[i];
        PCWSTR eArgs = e.args ? e.args : L"";
        if (_wcsicmp(e.target, wantTarget.c_str()) == 0 &&
            _wcsicmp(eArgs, wantArgs.c_str()) == 0) {
            FillSettingHit(e, lang, *outHit);
            return TRUE;
        }
    }
    return FALSE;
}
