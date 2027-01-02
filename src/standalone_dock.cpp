#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <unordered_map>
#include <algorithm>
#include <cmath>

#include "standalone_dock.h"
#include "config_share.h"
#include "hyper_glass.h"
#include "hyper_mouse.h"
#include "mac_glass_menu.h"
#include "mac_gradient_theme.h"
#include "mac_i18n.h"
#include "mac_icon_pack.h"
#include "mac_ui_theme.h"
#include "updater/updater_core.h"
#include "windhawk_shim.h"
#include "window_animator.h"
#include "shared_shell_gpu.h"
#include "island_core.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <commoncontrols.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <psapi.h>
#include <propkey.h>
#include <propsys.h>
#include <wrl/client.h>

#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace {

StandaloneDock* g_dockInstance = nullptr;

constexpr UINT_PTR kHideDelayTimerId = 102;
constexpr UINT_PTR kRefreshDebounceTimerId = 103;
constexpr UINT_PTR kTriggerHidePollId = 104;
constexpr UINT_PTR kPreviewShowTimerId = 105;
constexpr UINT_PTR kPreviewHideTimerId = 106;
constexpr UINT_PTR kFullscreenPollId = 107;
constexpr UINT WM_APP_DOCK_VSYNC = WM_APP + 201;
constexpr UINT WM_APP_DOCK_RELOAD = WM_APP + 202;
constexpr UINT WM_APP_DOCK_CHECK_FS = WM_APP + 203;

bool IsIslandPanelOpen() {
    HWND prev = nullptr;
    while (HWND w = FindWindowExW(nullptr, prev, L"WindhawkMacIslandDockPanel", nullptr)) {
        // The launcher panel is a tool window. The settings window (WS_EX_APPWINDOW)
        // or a minimized panel must not hold the Dock open.
        if (IsWindowVisible(w) && !IsIconic(w) &&
            !(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_APPWINDOW)) {
            RECT r{};
            if (GetWindowRect(w, &r) && (r.right - r.left) > 40 && (r.bottom - r.top) > 40) {
                return true;
            }
        }
        prev = w;
    }
    return false;
}

double QpcSeconds() {
    static double freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart ? 1.0 / static_cast<double>(f.QuadPart) : 0.0;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * freq;
}

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<WCHAR>(towlower(ch));
    }
    return s;
}

std::wstring FileNameFromPath(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring ResolveSiblingExe(PCWSTR exeName) {
    WCHAR mod[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n > 0 && n < ARRAYSIZE(mod)) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            *(slash + 1) = L'\0';
            std::wstring cand = std::wstring(mod) + exeName;
            if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return cand;
            }
        }
    }
    return L"";
}

std::wstring ResolveSiblingMacFinder() {
    return ResolveSiblingExe(L"MacFinder.exe");
}

std::wstring ResolveSiblingActivityMonitor() {
    return ResolveSiblingExe(L"MacActivityMonitor.exe");
}

std::wstring ResolveWindowsExplorerPath() {
    WCHAR winDir[MAX_PATH]{};
    UINT n = GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir));
    if (n > 0 && n < ARRAYSIZE(winDir)) {
        std::wstring p = std::wstring(winDir) + L"\\explorer.exe";
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return p;
        }
    }
    return L"explorer.exe";
}

std::wstring ResolveSystemTaskmgrPath() {
    WCHAR sysDir[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    if (n > 0 && n < ARRAYSIZE(sysDir)) {
        std::wstring p = std::wstring(sysDir) + L"\\Taskmgr.exe";
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return p;
        }
    }
    return L"Taskmgr.exe";
}

std::wstring StripExeExt(const std::wstring& name) {
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) {
        return name.substr(0, name.size() - 4);
    }
    if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".lnk") == 0) {
        return name.substr(0, name.size() - 4);
    }
    return name;
}

bool EndsWithNoCase(const std::wstring& s, PCWSTR suffix) {
    size_t slen = s.size();
    size_t suflen = suffix ? wcslen(suffix) : 0;
    if (suflen == 0 || slen < suflen) return false;
    return _wcsicmp(s.c_str() + slen - suflen, suffix) == 0;
}

bool StartsWithNoCase(const std::wstring& s, std::wstring_view prefix) {
    size_t slen = s.size();
    size_t pfxlen = prefix.size();
    if (pfxlen == 0 || slen < pfxlen) return false;
    return _wcsnicmp(s.c_str(), prefix.data(), pfxlen) == 0;
}

bool FileExistsW(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool HasEmbeddedIcon(const std::wstring& path) {
    if (!FileExistsW(path)) return false;
    if (EndsWithNoCase(path, L".ico")) return true;
    return ExtractIconExW(path.c_str(), -1, nullptr, nullptr, 0) > 0;
}

std::wstring ExpandEnvW(const std::wstring& s) {
    if (s.find(L'%') == std::wstring::npos) return s;
    DWORD needed = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (needed == 0) return s;
    std::wstring out(needed, L'\0');
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), out.data(), needed);
    if (n > 0 && n <= needed) {
        out.resize(n - 1);
        return out;
    }
    return s;
}

std::wstring ParentDir(const std::wstring& path) {
    if (path.empty()) return {};
    size_t end = path.size();
    while (end > 0 && (path[end - 1] == L'\\' || path[end - 1] == L'/')) {
        end--;
    }
    if (end == 0) return {};
    size_t pos = path.find_last_of(L"\\/", end - 1);
    return pos == std::wstring::npos ? std::wstring{} : path.substr(0, pos);
}

std::wstring StripVersionPrefix(std::wstring s) {
    s = ToLower(std::move(s));
    for (PCWSTR pfx : {L"version-", L"release-", L"app-", L"ver-"}) {
        size_t len = wcslen(pfx);
        if (s.size() > len && s.compare(0, len, pfx) == 0) {
            return s.substr(len);
        }
    }
    if (s.size() > 1 && s[0] == L'v' && s[1] >= L'0' && s[1] <= L'9') {
        return s.substr(1);
    }
    return s;
}

bool LooksLikeVersionFolder(const std::wstring& folderName) {
    std::wstring s = StripVersionPrefix(folderName);
    if (s.empty() || s[0] < L'0' || s[0] > L'9') return false;
    bool hasDot = false;
    for (WCHAR ch : s) {
        if (ch == L'.') {
            hasDot = true;
        } else if (!((ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-')) {
            return false;
        }
    }
    return hasDot;
}

std::vector<int> ParseVersionTuple(const std::wstring& folderName) {
    std::wstring s = StripVersionPrefix(folderName);
    std::vector<int> parts;
    int cur = 0;
    bool inNum = false;
    for (WCHAR ch : s) {
        if (ch >= L'0' && ch <= L'9') {
            cur = cur * 10 + (ch - L'0');
            inNum = true;
        } else {
            if (inNum) {
                parts.push_back(cur);
                cur = 0;
                inNum = false;
            }
        }
    }
    if (inNum) parts.push_back(cur);
    return parts;
}

int CompareVersionTuples(const std::vector<int>& a, const std::vector<int>& b) {
    size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        int va = i < a.size() ? a[i] : 0;
        int vb = i < b.size() ? b[i] : 0;
        if (va != vb) return va < vb ? -1 : 1;
    }
    return 0;
}

std::wstring ResolveVersionedExecutable(const std::wstring& missingPath, bool preferGrandparentStub) {
    std::wstring fileName = FileNameFromPath(missingPath);
    std::wstring verDir = ParentDir(missingPath);
    std::wstring verName = FileNameFromPath(verDir);
    std::wstring grandParent = ParentDir(verDir);
    if (fileName.empty() || grandParent.empty() || !LooksLikeVersionFolder(verName)) {
        return {};
    }
    if (preferGrandparentStub) {
        std::wstring stub = grandParent + L"\\" + fileName;
        if (FileExistsW(stub)) {
            return stub;
        }
    }

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((grandParent + L"\\*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::wstring bestPath;
    std::vector<int> bestVer;
    FILETIME bestWriteTime{};
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (!LooksLikeVersionFolder(fd.cFileName)) continue;

        std::wstring cand = grandParent + L"\\" + fd.cFileName + L"\\" + fileName;
        if (!FileExistsW(cand)) continue;

        std::vector<int> ver = ParseVersionTuple(fd.cFileName);
        int cmp = bestPath.empty() ? 1 : CompareVersionTuples(ver, bestVer);
        if (cmp > 0 || (cmp == 0 && CompareFileTime(&fd.ftLastWriteTime, &bestWriteTime) > 0)) {
            bestPath = std::move(cand);
            bestVer = std::move(ver);
            bestWriteTime = fd.ftLastWriteTime;
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return bestPath;
}

std::wstring ExtractProcessStartExe(const std::wstring& args) {
    if (args.empty()) return {};
    std::wstring low = ToLower(args);
    size_t pos = low.find(L"--processstart");
    if (pos == std::wstring::npos) return {};
    size_t i = pos + wcslen(L"--processstart");
    while (i < args.size() && (args[i] == L' ' || args[i] == L'\t' || args[i] == L'=')) {
        i++;
    }
    if (i >= args.size()) return {};
    std::wstring token;
    if (args[i] == L'"') {
        i++;
        size_t endQ = args.find(L'"', i);
        token = (endQ == std::wstring::npos) ? args.substr(i) : args.substr(i, endQ - i);
    } else {
        size_t endS = args.find_first_of(L" \t", i);
        token = (endS == std::wstring::npos) ? args.substr(i) : args.substr(i, endS - i);
    }
    return FileNameFromPath(token);
}

bool IsGenericLauncherExe(const std::wstring& lowerExeName) {
    return lowerExeName == L"update.exe" ||
           lowerExeName == L"ksolaunch.exe" ||
           lowerExeName == L"launcher.exe" ||
           lowerExeName == L"applauncher.exe";
}

std::wstring AppScopeDir(const std::wstring& path) {
    if (path.empty() || StartsWithNoCase(path, L"shell:")) return {};
    std::wstring dir = ParentDir(path);
    if (dir.empty()) return {};
    if (LooksLikeVersionFolder(FileNameFromPath(dir))) {
        std::wstring parent = ParentDir(dir);
        if (!parent.empty()) dir = std::move(parent);
    }
    std::wstring low = ToLower(dir);
    if (low.size() <= 3) return {};
    if (low.back() != L'\\') low.push_back(L'\\');
    if (low == L"c:\\windows\\" || low == L"c:\\windows\\system32\\" ||
        low == L"c:\\program files\\" || low == L"c:\\program files (x86)\\") {
        return {};
    }
    return low;
}

struct ResolvedShortcut {
    std::wstring name;
    std::wstring target;
    std::wstring args;
    std::wstring iconPath;
    int iconIndex = 0;
};

bool FindMatchingShortcut(const std::wstring& matchName,
                          const std::wstring& matchExeOrPath,
                          ResolvedShortcut& out) {
    const std::wstring wantExe = ToLower(FileNameFromPath(matchExeOrPath));
    const std::wstring wantName = ToLower(matchName);
    if (wantExe.empty() && wantName.empty()) return false;

    ComPtr<IShellLinkW> sl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&sl))) || !sl) {
        return false;
    }
    ComPtr<IPersistFile> pf;
    if (FAILED(sl.As(&pf)) || !pf) return false;

    struct SearchRoot {
        std::wstring dir;
        int maxDepth;
    };
    std::vector<SearchRoot> roots;
    auto addKnownRoot = [&](REFKNOWNFOLDERID id, int maxDepth) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
            roots.push_back({p, maxDepth});
            CoTaskMemFree(p);
        }
    };
    addKnownRoot(FOLDERID_Programs, 2);
    addKnownRoot(FOLDERID_CommonPrograms, 2);
    addKnownRoot(FOLDERID_Desktop, 0);
    addKnownRoot(FOLDERID_PublicDesktop, 0);

    int bestScore = 0;
    ResolvedShortcut best;

    auto scanDir = [&](auto&& self, const std::wstring& dir, int depth) -> void {
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (depth > 0) {
                    self(self, full, depth - 1);
                }
                continue;
            }
            if (!EndsWithNoCase(fd.cFileName, L".lnk")) continue;
            if (FAILED(pf->Load(full.c_str(), STGM_READ))) continue;

            WCHAR rawTarget[MAX_PATH * 2]{};
            WCHAR rawArgs[1024]{};
            WCHAR rawIcon[MAX_PATH * 2]{};
            int iconIdx = 0;
            sl->GetPath(rawTarget, ARRAYSIZE(rawTarget), nullptr, SLGP_RAWPATH);
            sl->GetArguments(rawArgs, ARRAYSIZE(rawArgs));
            sl->GetIconLocation(rawIcon, ARRAYSIZE(rawIcon), &iconIdx);

            std::wstring target = ExpandEnvW(rawTarget);
            if (!FileExistsW(target)) continue;
            std::wstring args = rawArgs;
            std::wstring iconPath = ExpandEnvW(rawIcon);
            if (iconPath.empty() || !FileExistsW(iconPath)) {
                iconPath = target;
                iconIdx = 0;
            }

            std::wstring lnkStem = ToLower(StripExeExt(fd.cFileName));
            std::wstring targetExe = ToLower(FileNameFromPath(target));
            std::wstring procStartExe = ToLower(FileNameFromPath(ExtractProcessStartExe(args)));
            std::wstring iconExe = EndsWithNoCase(iconPath, L".exe")
                                       ? ToLower(FileNameFromPath(iconPath))
                                       : std::wstring{};

            int score = 0;
            if (!wantExe.empty()) {
                if (targetExe == wantExe) {
                    const bool inVer = LooksLikeVersionFolder(FileNameFromPath(ParentDir(target)));
                    score = std::max(score, inVer ? 85 : 100);
                }
                if (!procStartExe.empty() && procStartExe == wantExe) {
                    score = std::max(score, 95);
                }
                if (!iconExe.empty() && iconExe == wantExe) {
                    score = std::max(score, 90);
                }
            }
            if (!wantName.empty() && lnkStem == wantName) {
                score = std::max(score, 60);
            }

            if (score > bestScore) {
                bestScore = score;
                best.name = StripExeExt(fd.cFileName);
                best.target = std::move(target);
                best.args = std::move(args);
                best.iconPath = std::move(iconPath);
                best.iconIndex = iconIdx;
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    };

    for (const auto& r : roots) {
        scanDir(scanDir, r.dir, r.maxDepth);
    }
    if (bestScore > 0) {
        out = std::move(best);
        return true;
    }
    return false;
}

std::wstring GetAppDataFolder() {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) {
        dir = std::wstring(p) + L"\\MacIslandDock";
        CoTaskMemFree(p);
    } else {
        WCHAR buf[MAX_PATH]{};
        GetEnvironmentVariableW(L"LOCALAPPDATA", buf, ARRAYSIZE(buf));
        dir = std::wstring(buf[0] ? buf : L".") + L"\\MacIslandDock";
    }
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return dir;
}

std::wstring GetProcessExePath(DWORD pid) {
    if (!pid) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    WCHAR buf[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(buf);
    std::wstring res;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len)) {
        res.assign(buf, len);
    }
    CloseHandle(hProc);
    return res;
}

std::wstring GetWindowAppUserModelId(HWND hwnd) {
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) {
        return {};
    }
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring res;
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        res = pv.pwszVal;
    }
    PropVariantClear(&pv);
    return res;
}

std::wstring GetProcessAumid(DWORD pid) {
    if (!pid) return {};
    using GetAppUserModelIdFn = LONG(WINAPI*)(HANDLE, UINT32*, PWSTR);
    static GetAppUserModelIdFn fnGetAumid = reinterpret_cast<GetAppUserModelIdFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetApplicationUserModelId"));
    if (!fnGetAumid) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    WCHAR buf[256]{};
    UINT32 len = ARRAYSIZE(buf);
    std::wstring res;
    if (fnGetAumid(hProc, &len, buf) == ERROR_SUCCESS && buf[0]) {
        res = buf;
    }
    CloseHandle(hProc);
    return res;
}

std::wstring GetUwpWindowAumid(HWND hwnd, DWORD hostPid) {
    std::wstring aumid = GetWindowAppUserModelId(hwnd);
    if (!aumid.empty()) return aumid;
    aumid = GetProcessAumid(hostPid);
    if (!aumid.empty()) return aumid;

    struct ChildCtx {
        DWORD hostPid;
        std::wstring aumid;
    } ctx{hostPid, {}};
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<ChildCtx*>(lp);
        DWORD childPid = 0;
        GetWindowThreadProcessId(child, &childPid);
        if (childPid != 0 && childPid != c->hostPid) {
            std::wstring res = GetProcessAumid(childPid);
            if (!res.empty()) {
                c->aumid = std::move(res);
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.aumid;
}

std::wstring JsonEscape(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 8);
    for (WCHAR c : s) {
        if (c == L'\\') out += L"\\\\";
        else if (c == L'"') out += L"\\\"";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\r') out += L"\\r";
        else if (c == L'\t') out += L"\\t";
        else out += c;
    }
    return out;
}

bool ParseJsonStringField(const std::wstring& obj, PCWSTR key, std::wstring& out) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t k = obj.find(pat);
    if (k == std::wstring::npos) return false;
    size_t colon = obj.find(L':', k + pat.size());
    if (colon == std::wstring::npos) return false;
    size_t q1 = obj.find(L'"', colon + 1);
    if (q1 == std::wstring::npos) return false;
    out.clear();
    for (size_t i = q1 + 1; i < obj.size(); i++) {
        if (obj[i] == L'\\' && i + 1 < obj.size()) {
            WCHAR nx = obj[++i];
            if (nx == L'n') out += L'\n';
            else if (nx == L'r') out += L'\r';
            else if (nx == L't') out += L'\t';
            else out += nx;
        } else if (obj[i] == L'"') {
            return true;
        } else {
            out += obj[i];
        }
    }
    return false;
}

bool ParseJsonIntField(const std::wstring& obj, PCWSTR key, int& out) {
    std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t k = obj.find(pat);
    if (k == std::wstring::npos) return false;
    size_t colon = obj.find(L':', k + pat.size());
    if (colon == std::wstring::npos) return false;
    out = _wtoi(obj.c_str() + colon + 1);
    return true;
}

bool IsTaskbarWindow(HWND hwnd, DWORD selfPid) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == selfPid || pid == 0) {
        return false;
    }
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) {
        return false;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) {
        return false;
    }
    HWND owner = GetWindow(hwnd, GW_OWNER);
    if (owner && !(ex & WS_EX_APPWINDOW)) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    WCHAR cls[64]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        return false;
    }
    if (GetWindowTextLengthW(hwnd) == 0) {
        return false;
    }
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0) {
        return false;
    }
    return true;
}

}  // namespace

struct StandaloneDock::ComResources {
    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIFactory2> dxgiFactory;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<ID2D1DeviceContext> d2dCtx;
    ComPtr<IDCompositionDevice> dcompDevice;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID2D1Bitmap1> targetBitmap;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1SolidColorBrush> bgBrush;
    ComPtr<ID2D1SolidColorBrush> borderBrush;
    ComPtr<ID2D1SolidColorBrush> dotBrush;
    ComPtr<ID2D1SolidColorBrush> sepBrush;
    ComPtr<ID2D1SolidColorBrush> tileBrush;
    ComPtr<IDWriteTextFormat> tooltipFmt;
    ComPtr<ID2D1DCRenderTarget> tooltipDcRt;
    ComPtr<ID2D1SolidColorBrush> tooltipBgBrush;
    ComPtr<ID2D1SolidColorBrush> tooltipBrdBrush;
    ComPtr<ID2D1SolidColorBrush> tooltipTxtBrush;
    HDC tooltipMemDc = nullptr;
    HBITMAP tooltipBmp = nullptr;
    HGDIOBJ tooltipOldBmp = nullptr;
    int tooltipBmpW = 0;
    int tooltipBmpH = 0;
    float tooltipDpi = 0.0f;
    SRWLOCK dxgiLock = SRWLOCK_INIT;
    ComPtr<IDXGIOutput> dxgiOutput;
    HMONITOR dxgiOutputMonitor = nullptr;
    int swapW = 0;
    int swapH = 0;
    struct CachedIcon {
        ComPtr<ID2D1Bitmap> bmp;
        bool isFallback = false;
        bool hadWindow = false;
    };
    struct PreviewCard {
        HWND hwnd = nullptr;
        std::wstring title;
        bool isIconic = false;
        bool isForeground = false;
        HTHUMBNAIL thumb = nullptr;
        bool hasThumb = false;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F thumbRect{};
        D2D1_RECT_F closeRect{};
    };
    std::vector<PreviewCard> previewCards;
    macui::MacGlassSurface previewSurface;
    ComPtr<IDWriteTextFormat> previewTitleFmt;
    ComPtr<IDWriteTextFormat> previewBadgeFmt;
    ComPtr<IDWriteTextFormat> previewGlyphFmt;
    std::unordered_map<std::wstring, CachedIcon> iconCache;
    std::unordered_map<std::wstring, std::wstring> uwpNameCache;
};

StandaloneDock::StandaloneDock() = default;

StandaloneDock::~StandaloneDock() {
    Stop();
}

bool StandaloneDock::Start() {
    g_dockInstance = this;
    m_gfx = std::make_unique<ComResources>();
    LoadSettings();
    LoadOrImportPins();

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MacIslandDock_Bar";
    RegisterClassExW(&wc);

    WNDCLASSEXW twc{sizeof(twc)};
    twc.lpfnWndProc = TriggerWndProc;
    twc.hInstance = hInst;
    twc.lpszClassName = L"MacIslandDock_Trigger";
    RegisterClassExW(&twc);

    WNDCLASSEXW tipWc{sizeof(tipWc)};
    tipWc.lpfnWndProc = TooltipWndProc;
    tipWc.hInstance = hInst;
    tipWc.lpszClassName = L"MacIslandDock_Tooltip";
    RegisterClassExW(&tipWc);

    WNDCLASSEXW prvWc{sizeof(prvWc)};
    prvWc.lpfnWndProc = PreviewWndProc;
    prvWc.hInstance = hInst;
    prvWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    prvWc.lpszClassName = L"MacIslandDock_WinPreview";
    RegisterClassExW(&prvWc);

    m_monitor = TargetMonitor();
    ApplyMonitorIconSize(m_monitor);
    ApplyMonitorFrameRate(m_monitor);
    m_hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MacIslandDock_Bar", L"", WS_POPUP,
        0, 0, 100, 64, nullptr, nullptr, hInst, this);
    if (!m_hwnd) {
        return false;
    }

    m_tooltipHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        L"MacIslandDock_Tooltip", L"", WS_POPUP,
        0, 0, 120, 28, nullptr, nullptr, hInst, this);

    m_previewHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MacIslandDock_WinPreview", L"", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, hInst, this);
    if (m_previewHwnd) {
        MARGINS m{-1, -1, -1, -1};
        macui::ApplyMacLiquidGlassBackdrop(m_previewHwnd, m, true);
    }

    if (!InitDeviceResources()) {
        return false;
    }

    m_animWakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_vsyncStop.store(false);
    m_framePending.store(false);
    m_vsyncThread = std::thread(&StandaloneDock::VSyncLoop, this);

    m_hookObj = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr,
                                WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    m_hookFg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                               WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    m_hookMin = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr,
                                WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    m_dockVisible = !m_cfg.autoHide;
    m_dockTargetVisible = m_dockVisible;
    m_showT = m_dockVisible ? 1.0f : 0.0f;

    RefreshDxgiOutput();
    RefreshWindows();
    m_dirtyLayout = false;
    UpdateTriggerWindow();
    WhShim_SetDockReloadCallback([]() {
        hypermouse::SyncHyperMouseProcess();
        if (g_dockInstance && g_dockInstance->m_hwnd && IsWindow(g_dockInstance->m_hwnd)) {
            PostMessageW(g_dockInstance->m_hwnd, WM_APP_DOCK_RELOAD, 0, 0);
        }
    });
    ShowWindow(m_hwnd, m_dockVisible ? SW_SHOWNA : SW_HIDE);
    ChangeWindowMessageFilterEx(m_hwnd, macui::GetGradientThemeChangedMessage(), MSGFLT_ALLOW, nullptr);
    UpdateFullscreenPoll();
    return true;
}

void StandaloneDock::Stop() {
    WhShim_SetDockReloadCallback(nullptr);
    if (m_hookObj) { UnhookWinEvent(m_hookObj); m_hookObj = nullptr; }
    if (m_hookFg) { UnhookWinEvent(m_hookFg); m_hookFg = nullptr; }
    if (m_hookMin) { UnhookWinEvent(m_hookMin); m_hookMin = nullptr; }
    StopAnimTimer();
    m_vsyncStop.store(true);
    if (m_animWakeEvent) {
        SetEvent(m_animWakeEvent);
    }
    if (m_vsyncThread.joinable()) {
        m_vsyncThread.join();
    }
    if (m_animWakeEvent) {
        CloseHandle(m_animWakeEvent);
        m_animWakeEvent = nullptr;
    }
    if (m_hwnd) {
        KillTimer(m_hwnd, kHideDelayTimerId);
        KillTimer(m_hwnd, kRefreshDebounceTimerId);
        KillTimer(m_hwnd, kTriggerHidePollId);
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
    }
    HideWinPreview();
    m_hyperGlass.Detach();
    if (m_previewHwnd) { DestroyWindow(m_previewHwnd); m_previewHwnd = nullptr; }
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    for (HWND th : m_triggerHwnds) {
        if (th && IsWindow(th)) DestroyWindow(th);
    }
    m_triggerHwnds.clear();
    if (m_tooltipHwnd) { DestroyWindow(m_tooltipHwnd); m_tooltipHwnd = nullptr; }
    DiscardDeviceResources();
    m_gfx.reset();
    if (g_dockInstance == this) {
        g_dockInstance = nullptr;
    }
}

void StandaloneDock::ReloadSettings() {
    GlobalWindowAnimator().ReloadSettings();
    bool prevSquircle = m_cfg.squircleIcons;
    bool prevPack = m_cfg.macosIconPack;
    int prevIconTheme = m_cfg.iconTheme;
    LoadSettings();
    MergeImportedPins();
    if (m_gfx) {
        m_gfx->iconCache.erase(L"__sys_recyclebin__");
    }
    if ((prevSquircle != m_cfg.squircleIcons ||
         prevPack != m_cfg.macosIconPack ||
         prevIconTheme != m_cfg.iconTheme) && m_gfx) {
        m_gfx->iconCache.clear();
    }
    m_dockTargetVisible = !m_cfg.autoHide || m_mouseInside;
    RebuildItems();
    UpdateTriggerWindow();
    // Resize and lay out before showing the window, so it never appears with
    // the previous monitor's geometry.
    UpdateGeometryAndRender(true);
    if (m_dockTargetVisible && !m_dockVisible) {
        m_showT = 0.0f;
        m_dockVisible = true;
        Render();
        DwmFlush();
        ShowWindow(m_hwnd, SW_SHOWNA);
    }
    StartAnimTimer();
    if (m_cfg.autoHide && m_dockVisible) {
        SetTimer(m_hwnd, kTriggerHidePollId, 180, nullptr);
    }
    UpdateFullscreenPoll();
}

void StandaloneDock::OnDisplayChange() {
    QUERY_USER_NOTIFICATION_STATE qns = QUNS_ACCEPTS_NOTIFICATIONS;
    const bool qnsFs = SUCCEEDED(SHQueryUserNotificationState(&qns)) &&
                       (qns == QUNS_RUNNING_D3D_FULL_SCREEN || qns == QUNS_PRESENTATION_MODE);
    if (qnsFs || IsFullscreenOnMonitor(m_monitor, true)) {
        HideDockImmediatelyForFullscreen();
        SyncTriggerVisibility();
        return;
    }
    m_monitor = TargetMonitor();
    ApplyMonitorIconSize(m_monitor);
    ApplyMonitorFrameRate(m_monitor);
    RefreshDxgiOutput();
    UpdateTriggerWindow();
    UpdateGeometryAndRender(true);
}

void StandaloneDock::LoadSettings() {
    m_cfg.baseIconSize = std::clamp(WhShim_GetSettingInt(L"dock.iconSize", 44), 24, 64);
    m_cfg.iconSize = m_cfg.baseIconSize;
    ApplyMonitorIconSize(m_monitor);
    ApplyMonitorFrameRate(m_monitor);
    m_cfg.iconGap = std::clamp(WhShim_GetSettingInt(L"dock.iconGap", 10), 0, 32);
    m_cfg.bottomGap = std::clamp(WhShim_GetSettingInt(L"dock.bottomGap", 2), 0, 24);
    m_cfg.cornerRadius = std::clamp(WhShim_GetSettingInt(L"dock.cornerRadius", 22), 0, 32);
    m_cfg.background = WhShim_GetSettingInt(L"dock.background", 1) != 0;
    m_cfg.backgroundOpacity = std::clamp(WhShim_GetSettingInt(L"dock.backgroundOpacity", 50), 0, 100) / 100.0f;
    m_cfg.dotIndicator = WhShim_GetSettingInt(L"dock.dotIndicator", 1) != 0;
    m_cfg.separator = WhShim_GetSettingInt(L"dock.separator", 1) != 0;
    m_cfg.magnification = std::clamp(WhShim_GetSettingInt(L"icons.magnification", 125), 100, 200) / 100.0f;
    m_cfg.magnificationRange = static_cast<float>(std::clamp(WhShim_GetSettingInt(L"icons.magnificationRange", 150), 40, 300));
    m_cfg.bounceOnLaunch = WhShim_GetSettingInt(L"icons.bounceOnLaunch", 1) != 0;
    m_cfg.replaceStartButton = WhShim_GetSettingInt(L"icons.replaceStartButton", 1) != 0;
    m_cfg.autoHide = WhShim_GetSettingInt(L"hiding.autoHide", 1) != 0;
    m_cfg.hideDelayMs = std::clamp(WhShim_GetSettingInt(L"hiding.hideDelay", 400), 0, 5000);
    m_cfg.showDurationMs = std::clamp(WhShim_GetSettingInt(L"hiding.showDuration", 260), 0, 1000);
    m_cfg.hideDurationMs = std::clamp(WhShim_GetSettingInt(L"hiding.hideDuration", 220), 0, 1000);
    m_cfg.fullscreenGuard = WhShim_GetSettingInt(L"hiding.fullscreenGuard", 1) != 0;
    m_cfg.hideOverBorderlessFullscreen = WhShim_GetSettingInt(L"dock.hideOverBorderlessFullscreen", 1) != 0;
    m_cfg.locked = WhShim_GetSettingInt(L"dock.locked", 0) != 0;
    m_cfg.squircleIcons = WhShim_GetSettingInt(L"dock.squircleIcons", 1) != 0;
    m_cfg.macosIconPack = WhShim_GetSettingInt(L"dock.macosIconPack", 0) != 0;
    m_cfg.iconTheme = std::clamp(WhShim_GetSettingInt(L"dock.iconTheme", 0), 0, 2);
    m_cfg.showFinder = WhShim_GetSettingInt(L"dock.showFinder", 1) != 0;
    m_cfg.showTaskManager = WhShim_GetSettingInt(L"dock.showTaskManager", 0) != 0;
    m_cfg.showRecycleBin = WhShim_GetSettingInt(L"dock.showRecycleBin", 0) != 0;
    m_cfg.showTerminal = WhShim_GetSettingInt(L"dock.showTerminal", 0) != 0;
    m_cfg.showOverMaximized = WhShim_GetSettingInt(L"dock.showOverMaximized", 0) != 0;
    m_cfg.backdropMode = std::clamp(WhShim_GetSettingInt(L"dock.backdropMode", 0), 0, 2);
    if (m_cfg.backdropMode >= 1 && m_cfg.background && m_hwnd && m_dockVisible) {
        m_hgTheme = macui::LoadGradientTheme();
        if (m_hyperGlass.Attach(m_hwnd, true)) {
            m_lastHgPillPx = {};
            hyperglass::HyperGlassParams hp{};
            hp.frost = m_hgTheme.hgFrost;
            hp.refraction = m_hgTheme.hgRefraction;
            hp.tint = m_hgTheme.hgTint;
            hp.saturation = m_hgTheme.hgSaturation;
            if (m_cfg.backdropMode == 2) {
                hyperglass::ApplyUltraGlassTuning(hp, m_hgTheme);
            }
            hp.freezeUnfocused = false;
            hp.cornerRadiusPx = static_cast<float>(m_cfg.cornerRadius) * m_dpiScale;
            m_hyperGlass.SetParams(hp);
            m_hyperGlass.SetCare(hyperglass::GlassCare::Front);
            Render();
        }
    } else {
        m_hyperGlass.Detach();
        ScheduleSharedShellGpuTrim(5000);
    }
}

void StandaloneDock::LoadOrImportPins() {
    m_pins.clear();
    std::wstring pinsPath = GetAppDataFolder() + L"\\dock_pins.json";

    HANDLE hFile = CreateFileW(pinsPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD sz = GetFileSize(hFile, nullptr);
        if (sz > 0 && sz < 2 * 1024 * 1024) {
            std::string raw(sz, '\0');
            DWORD read = 0;
            if (ReadFile(hFile, raw.data(), sz, &read, nullptr) && read > 0) {
                int wlen = MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)read, nullptr, 0);
                if (wlen > 0) {
                    std::wstring wjson(wlen, L'\0');
                    MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)read, wjson.data(), wlen);
                    size_t pos = 0;
                    while ((pos = wjson.find(L'{', pos)) != std::wstring::npos) {
                        size_t end = wjson.find(L'}', pos);
                        if (end == std::wstring::npos) break;
                        std::wstring obj = wjson.substr(pos, end - pos + 1);
                        DockPin pin;
                        ParseJsonStringField(obj, L"name", pin.name);
                        ParseJsonStringField(obj, L"target", pin.target);
                        ParseJsonStringField(obj, L"args", pin.args);
                        ParseJsonStringField(obj, L"iconPath", pin.iconPath);
                        ParseJsonIntField(obj, L"iconIndex", pin.iconIndex);
                        ParseJsonStringField(obj, L"matchExe", pin.matchExe);
                        if (!pin.target.empty()) {
                            m_pins.push_back(std::move(pin));
                        }
                        pos = end + 1;
                    }
                }
            }
        }
        CloseHandle(hFile);
        if (!m_pins.empty()) {
            PublishPins();
            bool anyHealed = false;
            for (auto& pin : m_pins) {
                if (HealPin(pin)) {
                    anyHealed = true;
                }
            }
            if (anyHealed) {
                SavePins();
            }
            return;
        }
    }

    // Import Windows User Pinned TaskBar shortcuts once
    PWSTR appData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        std::wstring pinDir = std::wstring(appData) +
            L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar";
        CoTaskMemFree(appData);

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((pinDir + L"\\*.lnk").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            ComPtr<IShellLinkW> sl;
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&sl)))) {
                ComPtr<IPersistFile> pf;
                sl.As(&pf);
                do {
                    std::wstring lnk = pinDir + L"\\" + fd.cFileName;
                    if (pf && SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ))) {
                        WCHAR target[MAX_PATH * 2]{};
                        WCHAR args[1024]{};
                        WCHAR iconLoc[MAX_PATH * 2]{};
                        int iconIdx = 0;
                        sl->GetPath(target, ARRAYSIZE(target), nullptr, SLGP_RAWPATH);
                        sl->GetArguments(args, ARRAYSIZE(args));
                        sl->GetIconLocation(iconLoc, ARRAYSIZE(iconLoc), &iconIdx);
                        if (target[0]) {
                            DockPin pin;
                            pin.name = StripExeExt(fd.cFileName);
                            pin.target = target;
                            pin.args = args;
                            pin.iconPath = iconLoc[0] ? iconLoc : target;
                            pin.iconIndex = iconIdx;
                            m_pins.push_back(std::move(pin));
                        }
                    }
                } while (FindNextFileW(hFind, &fd));
            }
            FindClose(hFind);
        }
    }

    if (m_pins.empty()) {
        DockPin explorerPin;
        explorerPin.name = L"File Explorer";
        explorerPin.target = L"C:\\Windows\\explorer.exe";
        explorerPin.iconPath = L"C:\\Windows\\explorer.exe";
        m_pins.push_back(explorerPin);
    }
    SavePins();
}

void StandaloneDock::PublishPins() {
    std::vector<cfgshare::Pin> shared;
    for (const auto& p : m_pins) {
        if (!p.args.empty()) continue;  // arguments can carry anything: never exported
        std::wstring target = cfgshare::ShareableTarget(p.target);
        if (!target.empty()) shared.push_back({p.name, std::move(target)});
    }
    cfgshare::SetCurrentPins(std::move(shared));
}

// Imported pins are added next to the existing ones; apps missing here are skipped.
void StandaloneDock::MergeImportedPins() {
    bool added = false;
    for (const auto& in : cfgshare::TakeImportedPins()) {
        DockPin pin;
        pin.name = in.name;
        pin.target = in.target;
        if (!in.target.starts_with(L"__sys_") && !in.target.starts_with(L"shell:")) {
            WCHAR full[MAX_PATH * 2]{};
            const DWORD n = ExpandEnvironmentStringsW(in.target.c_str(), full, ARRAYSIZE(full));
            if (!n || n > ARRAYSIZE(full) || !FileExistsW(full)) continue;
            pin.target = full;
            pin.iconPath = full;
        }
        const std::wstring key = ToLower(pin.target);
        if (std::any_of(m_pins.begin(), m_pins.end(), [&](const DockPin& p) { return ToLower(p.target) == key; })) continue;
        m_pins.push_back(std::move(pin));
        added = true;
    }
    if (added) SavePins();
}

void StandaloneDock::SavePins() {
    PublishPins();
    std::wstring pinsPath = GetAppDataFolder() + L"\\dock_pins.json";
    std::wstring wjson = L"[\n";
    for (size_t i = 0; i < m_pins.size(); i++) {
        const auto& p = m_pins[i];
        wjson += L"  {\"name\": \"" + JsonEscape(p.name) +
                 L"\", \"target\": \"" + JsonEscape(p.target) +
                 L"\", \"args\": \"" + JsonEscape(p.args) +
                 L"\", \"iconPath\": \"" + JsonEscape(p.iconPath) +
                 L"\", \"iconIndex\": " + std::to_wstring(p.iconIndex);
        if (!p.matchExe.empty()) {
            wjson += L", \"matchExe\": \"" + JsonEscape(p.matchExe) + L"\"";
        }
        wjson += L"}";
        wjson += (i + 1 < m_pins.size()) ? L",\n" : L"\n";
    }
    wjson += L"]\n";
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wjson.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (utf8Len > 1) {
        std::string utf8(utf8Len - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, wjson.c_str(), -1, utf8.data(), utf8Len - 1, nullptr, nullptr);
        HANDLE hFile = CreateFileW(pinsPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(hFile, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
            CloseHandle(hFile);
        }
    }
}

bool StandaloneDock::HealPin(DockPin& pin) {
    if (StartsWithNoCase(pin.target, L"shell:") || StartsWithNoCase(pin.target, L"__sys_")) {
        return false;
    }
    bool changed = false;
    const std::wstring oldTarget = pin.target;
    const std::wstring oldTargetLow = ToLower(oldTarget);
    const std::wstring oldIconPath = pin.iconPath;

    if (!pin.target.empty() && !FileExistsW(pin.target)) {
        std::wstring healed = ResolveVersionedExecutable(pin.target, true);
        if (!healed.empty()) {
            pin.target = healed;
            if (pin.iconPath.empty() || ToLower(pin.iconPath) == oldTargetLow || !FileExistsW(pin.iconPath)) {
                pin.iconPath = healed;
                pin.iconIndex = 0;
            }
            changed = true;
        } else {
            ResolvedShortcut sc;
            const std::wstring lookup = pin.matchExe.empty() ? pin.target : pin.matchExe;
            if (FindMatchingShortcut(pin.name, lookup, sc) && FileExistsW(sc.target)) {
                const std::wstring oldExe = FileNameFromPath(oldTarget);
                pin.target = sc.target;
                pin.args = sc.args;
                pin.iconPath = sc.iconPath.empty() ? sc.target : sc.iconPath;
                pin.iconIndex = sc.iconIndex;
                if (pin.matchExe.empty()) {
                    const std::wstring newExeLow = ToLower(FileNameFromPath(pin.target));
                    if (EndsWithNoCase(pin.iconPath, L".exe") &&
                        ToLower(FileNameFromPath(pin.iconPath)) != newExeLow) {
                        pin.matchExe = FileNameFromPath(pin.iconPath);
                    } else if (!oldExe.empty() && ToLower(oldExe) != newExeLow) {
                        pin.matchExe = oldExe;
                    }
                }
                changed = true;
            }
        }
    }

    const bool iconMissing = pin.iconPath.empty() || !FileExistsW(pin.iconPath);
    const bool iconlessExe = !iconMissing && EndsWithNoCase(pin.iconPath, L".exe") && !HasEmbeddedIcon(pin.iconPath);
    if (iconMissing || iconlessExe) {
        std::wstring resolvedIcon;
        int resolvedIdx = 0;

        if (iconMissing && !pin.iconPath.empty()) {
            resolvedIcon = ResolveVersionedExecutable(pin.iconPath, true);
        }
        if (resolvedIcon.empty()) {
            ResolvedShortcut sc;
            if (FindMatchingShortcut(pin.name, pin.target, sc) &&
                FileExistsW(sc.iconPath) && HasEmbeddedIcon(sc.iconPath)) {
                resolvedIcon = sc.iconPath;
                resolvedIdx = sc.iconIndex;
                if (EndsWithNoCase(resolvedIcon, L".exe") &&
                    ToLower(FileNameFromPath(resolvedIcon)) != ToLower(FileNameFromPath(pin.target))) {
                    pin.matchExe = FileNameFromPath(resolvedIcon);
                }
            }
        }
        if (resolvedIcon.empty() && !oldIconPath.empty()) {
            std::wstring dir = ParentDir(oldIconPath);
            if (!dir.empty()) {
                std::wstring icoCand = dir + L"\\app.ico";
                if (FileExistsW(icoCand)) {
                    resolvedIcon = std::move(icoCand);
                    resolvedIdx = 0;
                }
            }
        }
        if (resolvedIcon.empty() && FileExistsW(pin.target) && HasEmbeddedIcon(pin.target)) {
            resolvedIcon = pin.target;
            resolvedIdx = 0;
        }
        if (!resolvedIcon.empty() &&
            (ToLower(resolvedIcon) != ToLower(pin.iconPath) || resolvedIdx != pin.iconIndex)) {
            pin.iconPath = std::move(resolvedIcon);
            pin.iconIndex = resolvedIdx;
            changed = true;
        }
    }
    return changed;
}

void StandaloneDock::RefreshWindows() {
    RebuildItems();
    UpdateGeometryAndRender(true);
}

void StandaloneDock::RebuildItems() {
    struct EnumCtx {
        DWORD selfPid;
        struct WinEntry {
            HWND hwnd;
            std::wstring key;
            std::wstring exePath;
            std::wstring aumid;
            std::wstring title;
        };
        std::vector<WinEntry> list;
    } ctx{GetCurrentProcessId(), {}};

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lParam);
        if (!IsTaskbarWindow(hwnd, c->selfPid)) {
            return TRUE;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        std::wstring exe = GetProcessExePath(pid);
        if (exe.empty()) {
            return TRUE;
        }
        std::wstring key = ToLower(exe);
        std::wstring aumid;
        // Handle UWP ApplicationFrameHost by AppUserModelID (window, host process, or hosted child window)
        if (ToLower(FileNameFromPath(exe)) == L"applicationframehost.exe") {
            aumid = GetUwpWindowAumid(hwnd, pid);
            if (!aumid.empty()) {
                key = L"uwp:" + ToLower(aumid);
            }
        }
        WCHAR titleBuf[256]{};
        GetWindowTextW(hwnd, titleBuf, ARRAYSIZE(titleBuf));
        c->list.push_back({hwnd, std::move(key), std::move(exe), std::move(aumid), titleBuf});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Preserve previous smooth animation scales/bounce/slide by key
    struct PrevAnim {
        float scale = 1.0f;
        double bounce = -1.0;
        float slide = 0.0f;
    };
    std::unordered_map<std::wstring, PrevAnim> prevAnim;
    for (const auto& it : m_items) {
        prevAnim[it.key] = {it.currentScale, it.bounceStart, it.slideOffsetX};
    }

    std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
    m_items.clear();

    if (m_cfg.replaceStartButton) {
        DockItem startItem;
        startItem.key = L"__start__";
        startItem.name = maci18n::T(
            L"Apps / Launcher",
            L"Applications / Lanceur",
            L"\u5e94\u7528\u542f\u52a8\u5668");
        startItem.isStartButton = true;
        startItem.isPinned = true;
        if (auto it = prevAnim.find(startItem.key); it != prevAnim.end()) {
            startItem.currentScale = it->second.scale;
            startItem.slideOffsetX = it->second.slide;
        }
        m_items.push_back(std::move(startItem));
    }

    struct PinMatchState {
        std::wstring pinKey;
        std::wstring pinAumid;
        std::wstring pinFile;
        bool isExplorerPin = false;
        bool genericLauncher = false;
        std::wstring explicitMatchFull;
        std::wstring explicitMatch;
        std::wstring procStartMatch;
        std::wstring iconExeMatch;
        std::wstring targetScope;
        std::wstring iconScope;
        std::vector<HWND> matchedWindows;
        std::wstring matchedExePath;
        bool runningAtDifferentPath = false;
    };

    std::vector<PinMatchState> pinStates(m_pins.size());
    for (size_t p = 0; p < m_pins.size(); p++) {
        const auto& pin = m_pins[p];
        auto& st = pinStates[p];
        if (StartsWithNoCase(pin.target, L"shell:AppsFolder\\")) {
            st.pinAumid = pin.target.substr(wcslen(L"shell:AppsFolder\\"));
            st.pinKey = L"uwp:" + ToLower(st.pinAumid);
        } else {
            st.pinKey = ToLower(pin.target);
        }
        st.pinFile = ToLower(FileNameFromPath(pin.target));
        st.isExplorerPin = (st.pinFile == L"explorer.exe");
        st.genericLauncher = IsGenericLauncherExe(st.pinFile);
        st.explicitMatchFull = ToLower(pin.matchExe);
        st.explicitMatch = ToLower(FileNameFromPath(pin.matchExe));
        st.procStartMatch = ToLower(FileNameFromPath(ExtractProcessStartExe(pin.args)));
        st.iconExeMatch = (!pin.iconPath.empty() && EndsWithNoCase(pin.iconPath, L".exe"))
                              ? ToLower(FileNameFromPath(pin.iconPath))
                              : std::wstring{};
        st.targetScope = AppScopeDir(pin.target);
        st.iconScope = AppScopeDir(pin.iconPath);
    }

    std::vector<bool> winMatched(ctx.list.size(), false);
    const maci18n::UiLang uiLang = maci18n::GetUiLang();
    bool hasFinderPin = false;
    bool hasTaskMgrPin = false;
    bool pinHasSysFinder = false;
    bool pinHasSysTaskMgr = false;
    bool pinHasSysRecycleBin = false;
    for (const auto& st : pinStates) {
        if (st.pinKey == L"__sys_finder__") {
            pinHasSysFinder = true;
            continue;
        }
        if (st.pinKey == L"__sys_taskmgr__") {
            pinHasSysTaskMgr = true;
            continue;
        }
        if (st.pinKey == L"__sys_recyclebin__") {
            pinHasSysRecycleBin = true;
            continue;
        }
        if (st.isExplorerPin || st.pinFile == L"macfinder.exe") {
            hasFinderPin = true;
        }
        if (st.pinFile == L"macactivitymonitor.exe") {
            hasTaskMgrPin = true;
        }
    }

    auto pushSystemItem = [&](PCWSTR sysKey) {
        DockItem di;
        di.key = sysKey;
        di.isPinned = true;
        di.isSystemShortcut = true;

        if (wcscmp(sysKey, L"__sys_finder__") == 0) {
            std::wstring exePath = ResolveSiblingMacFinder();
            if (exePath.empty()) return;
            di.name = maci18n::Pick(uiLang, L"Finder", L"Finder", L"\u8bbf\u8fbe");
            di.target = exePath;
            di.matchExe = L"macfinder.exe";
            di.iconPath = ResolveWindowsExplorerPath();
            if (di.iconPath.empty()) di.iconPath = exePath;
            for (size_t i = 0; i < ctx.list.size(); i++) {
                if (winMatched[i]) continue;
                if (ToLower(FileNameFromPath(ctx.list[i].exePath)) == L"macfinder.exe") {
                    di.windows.push_back(ctx.list[i].hwnd);
                    winMatched[i] = true;
                }
            }
            di.isActive = !di.windows.empty();
        } else if (wcscmp(sysKey, L"__sys_taskmgr__") == 0) {
            std::wstring exePath = ResolveSiblingActivityMonitor();
            if (exePath.empty()) return;
            di.name = maci18n::Pick(uiLang, L"Activity Monitor", L"Moniteur d'activit\u00e9", L"\u6d3b\u52a8\u76d1\u89c6\u5668");
            di.target = exePath;
            di.matchExe = L"macactivitymonitor.exe";
            di.iconPath = ResolveSystemTaskmgrPath();
            if (di.iconPath.empty()) di.iconPath = exePath;
            for (size_t i = 0; i < ctx.list.size(); i++) {
                if (winMatched[i]) continue;
                if (ToLower(FileNameFromPath(ctx.list[i].exePath)) == L"macactivitymonitor.exe") {
                    di.windows.push_back(ctx.list[i].hwnd);
                    winMatched[i] = true;
                }
            }
            di.isActive = !di.windows.empty();
        } else if (wcscmp(sysKey, L"__sys_terminal__") == 0) {
            std::wstring exePath = ResolveSiblingExe(L"MacTerminal.exe");
            if (exePath.empty()) return;
            di.name = maci18n::Pick(uiLang, L"Terminal", L"Terminal", L"\u7ec8\u7aef");
            di.target = exePath;
            di.matchExe = L"macterminal.exe";
            di.iconPath = L"C:\\Windows\\System32\\cmd.exe";
            for (size_t i = 0; i < ctx.list.size(); i++) {
                if (winMatched[i]) continue;
                if (ToLower(FileNameFromPath(ctx.list[i].exePath)) == L"macterminal.exe") {
                    di.windows.push_back(ctx.list[i].hwnd);
                    winMatched[i] = true;
                }
            }
            di.isActive = !di.windows.empty();
        } else if (wcscmp(sysKey, L"__sys_recyclebin__") == 0) {
            di.name = maci18n::Pick(uiLang, L"Recycle Bin", L"Corbeille", L"\u56de\u6536\u7ad9");
            di.target = ResolveSiblingMacFinder();
            if (di.target.empty()) di.target = L"explorer.exe";
            di.args = L"shell:RecycleBinFolder";
            di.isRecycleBin = true;
        } else {
            return;
        }

        if (auto it = prevAnim.find(di.key); it != prevAnim.end()) {
            di.currentScale = it->second.scale;
            di.bounceStart = it->second.bounce;
            di.slideOffsetX = it->second.slide;
        }
        m_items.push_back(std::move(di));
    };

    if (m_cfg.showFinder && !hasFinderPin && !pinHasSysFinder) {
        pushSystemItem(L"__sys_finder__");
    }
    if (m_cfg.showTaskManager && !hasTaskMgrPin && !pinHasSysTaskMgr) {
        pushSystemItem(L"__sys_taskmgr__");
    }
    if (m_cfg.showTerminal) {
        pushSystemItem(L"__sys_terminal__");
    }

    // Pass 1: exact key match & directory-scoped match (prevents cross-app stealing)
    for (size_t p = 0; p < m_pins.size(); p++) {
        auto& st = pinStates[p];
        if (StartsWithNoCase(st.pinKey, L"__sys_")) continue;
        for (size_t i = 0; i < ctx.list.size(); i++) {
            if (winMatched[i]) continue;
            std::wstring winFile = ToLower(FileNameFromPath(ctx.list[i].exePath));
            const bool byExact = (ctx.list[i].key == st.pinKey);
            const bool byExplicit = !st.explicitMatch.empty() &&
                                    (ctx.list[i].key == st.explicitMatchFull || winFile == st.explicitMatch);
            const bool byProcStart = !st.procStartMatch.empty() && winFile == st.procStartMatch;
            const bool byIconExe = !st.iconExeMatch.empty() && st.iconExeMatch != st.pinFile &&
                                   winFile == st.iconExeMatch;
            const bool byPinFile = !st.genericLauncher && !st.pinFile.empty() && winFile == st.pinFile;

            const bool inTargetScope = !st.targetScope.empty() &&
                                       StartsWithNoCase(ctx.list[i].exePath, st.targetScope) &&
                                       (byExplicit || byProcStart || byPinFile);
            const bool inIconScope = !st.iconScope.empty() &&
                                     StartsWithNoCase(ctx.list[i].exePath, st.iconScope) &&
                                     (st.iconScope != st.targetScope || byExplicit || byIconExe || byPinFile);

            if (byExact || inTargetScope || inIconScope) {
                st.matchedWindows.push_back(ctx.list[i].hwnd);
                winMatched[i] = true;
                if (st.matchedExePath.empty()) {
                    st.matchedExePath = ctx.list[i].exePath;
                }
            }
        }
    }

    // Pass 2: filename-based fallback match
    for (size_t p = 0; p < m_pins.size(); p++) {
        auto& st = pinStates[p];
        if (StartsWithNoCase(st.pinKey, L"__sys_")) continue;
        for (size_t i = 0; i < ctx.list.size(); i++) {
            if (winMatched[i]) continue;
            std::wstring winFile = ToLower(FileNameFromPath(ctx.list[i].exePath));
            const bool byExplicit = !st.explicitMatch.empty() &&
                                    (ctx.list[i].key == st.explicitMatchFull || winFile == st.explicitMatch);
            const bool byProcStart = !st.procStartMatch.empty() && winFile == st.procStartMatch;
            const bool byIconExe = !st.iconExeMatch.empty() && st.iconExeMatch != st.pinFile &&
                                   winFile == st.iconExeMatch;
            const bool byPinFile = !st.genericLauncher && !st.pinFile.empty() && winFile == st.pinFile;
            const bool byExplorer = st.isExplorerPin && winFile == L"macfinder.exe";

            if (byExplicit || byProcStart || byIconExe || byPinFile || byExplorer) {
                st.matchedWindows.push_back(ctx.list[i].hwnd);
                winMatched[i] = true;
                if (st.matchedExePath.empty()) {
                    st.matchedExePath = ctx.list[i].exePath;
                }
                if (byPinFile && ctx.list[i].key != st.pinKey) {
                    st.runningAtDifferentPath = true;
                }
            }
        }
    }

    bool anyHealed = false;
    for (size_t p = 0; p < m_pins.size(); p++) {
        auto& pin = m_pins[p];
        auto& st = pinStates[p];

        if (st.pinKey == L"__sys_finder__") {
            if (m_cfg.showFinder && !hasFinderPin) pushSystemItem(L"__sys_finder__");
            continue;
        }
        if (st.pinKey == L"__sys_taskmgr__") {
            if (m_cfg.showTaskManager && !hasTaskMgrPin) pushSystemItem(L"__sys_taskmgr__");
            continue;
        }
        if (st.pinKey == L"__sys_recyclebin__") {
            if (m_cfg.showRecycleBin) pushSystemItem(L"__sys_recyclebin__");
            continue;
        }

        if (st.runningAtDifferentPath && !StartsWithNoCase(pin.target, L"shell:") && !FileExistsW(pin.target)) {
            std::wstring oldPinKey = st.pinKey;
            bool healed = HealPin(pin);
            if (!healed && !st.matchedExePath.empty() && FileExistsW(st.matchedExePath)) {
                pin.target = st.matchedExePath;
                if (pin.iconPath.empty() || !FileExistsW(pin.iconPath)) {
                    pin.iconPath = st.matchedExePath;
                    pin.iconIndex = 0;
                }
                healed = true;
            }
            if (healed) {
                anyHealed = true;
                if (m_gfx) {
                    m_gfx->iconCache.erase(oldPinKey);
                    m_gfx->iconCache.erase(ToLower(pin.target));
                }
                st.pinKey = ToLower(pin.target);
            }
        }

        DockItem di;
        di.key = st.pinKey;
        di.name = pin.name;
        di.target = pin.target;
        di.args = pin.args;
        di.iconPath = StartsWithNoCase(pin.target, L"shell:")
                          ? std::wstring{}
                          : (pin.iconPath.empty() ? pin.target : pin.iconPath);
        di.iconIndex = pin.iconIndex;
        di.matchExe = pin.matchExe;
        di.aumid = st.pinAumid;
        di.isPinned = true;
        di.windows = std::move(st.matchedWindows);
        di.isActive = !di.windows.empty();
        if (auto it = prevAnim.find(di.key); it != prevAnim.end()) {
            di.currentScale = it->second.scale;
            di.bounceStart = it->second.bounce;
            di.slideOffsetX = it->second.slide;
        }
        m_items.push_back(std::move(di));
    }
    if (anyHealed) {
        SavePins();
    }
    if (m_cfg.showRecycleBin && !pinHasSysRecycleBin) {
        pushSystemItem(L"__sys_recyclebin__");
    }

    // Group unmatched running windows and preserve custom unpinned order
    std::vector<DockItem> unpinned;
    std::unordered_map<std::wstring, size_t> runningIdx;
    for (size_t i = 0; i < ctx.list.size(); i++) {
        if (winMatched[i]) continue;
        const auto& w = ctx.list[i];
        auto it = runningIdx.find(w.key);
        if (it == runningIdx.end()) {
            DockItem di;
            di.key = w.key;
            if (!w.aumid.empty()) {
                di.aumid = w.aumid;
                di.target = L"shell:AppsFolder\\" + w.aumid;
                di.iconPath.clear();
                std::wstring disp = GetUwpDisplayName(w.aumid);
                di.name = !disp.empty()
                              ? std::move(disp)
                              : (!w.title.empty() ? w.title : StripExeExt(FileNameFromPath(w.exePath)));
            } else {
                di.name = StripExeExt(FileNameFromPath(w.exePath));
                di.target = w.exePath;
                di.iconPath = w.exePath;
            }
            di.isPinned = false;
            di.isActive = true;
            di.windows.push_back(w.hwnd);
            if (auto pa = prevAnim.find(di.key); pa != prevAnim.end()) {
                di.currentScale = pa->second.scale;
                di.bounceStart = pa->second.bounce;
                di.slideOffsetX = pa->second.slide;
            }
            runningIdx[w.key] = unpinned.size();
            unpinned.push_back(std::move(di));
        } else {
            unpinned[it->second].windows.push_back(w.hwnd);
        }
    }

    std::erase_if(m_runningOrder, [&](const std::wstring& k) {
        return runningIdx.find(k) == runningIdx.end();
    });
    for (const auto& di : unpinned) {
        if (std::find(m_runningOrder.begin(), m_runningOrder.end(), di.key) == m_runningOrder.end()) {
            m_runningOrder.push_back(di.key);
        }
    }
    auto orderIndex = [&](const std::wstring& k) -> size_t {
        auto it = std::find(m_runningOrder.begin(), m_runningOrder.end(), k);
        return it != m_runningOrder.end() ? static_cast<size_t>(it - m_runningOrder.begin()) : SIZE_MAX;
    };
    std::stable_sort(unpinned.begin(), unpinned.end(), [&](const DockItem& a, const DockItem& b) {
        return orderIndex(a.key) < orderIndex(b.key);
    });
    for (auto& di : unpinned) {
        m_items.push_back(std::move(di));
    }
    if (m_gfx && m_gfx->iconCache.size() > 96) {
        std::unordered_set<std::wstring> activeKeys;
        activeKeys.reserve(m_items.size() * 2);
        for (const auto& it : m_items) {
            activeKeys.insert(it.key);
        }
        for (auto it = m_gfx->iconCache.begin(); it != m_gfx->iconCache.end(); ) {
            if (activeKeys.find(it->first) == activeKeys.end()) {
                it = m_gfx->iconCache.erase(it);
            } else {
                ++it;
            }
        }
    }
    LayoutItemsInWindow();
}

bool StandaloneDock::InitDeviceResources() {
    if (!m_gfx) return false;
    SharedShellGpuHandles sg;
    if (!AcquireSharedShellGpu(sg)) {
        return false;
    }
    m_gfx->d3dDevice = sg.d3dDevice;
    m_gfx->dxgiDevice = sg.dxgiDevice;
    m_gfx->dxgiFactory = sg.dxgiFactory;
    m_gfx->d2dFactory = sg.d2dFactory;
    m_gfx->d2dDevice = sg.d2dDevice;
    m_gfx->dcompDevice = sg.dcompDevice;
    if (FAILED(m_gfx->d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_gfx->d2dCtx))) return false;
    if (FAILED(m_gfx->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, &m_gfx->dcompTarget))) return false;
    if (FAILED(m_gfx->dcompDevice->CreateVisual(&m_gfx->dcompVisual))) return false;
    if (FAILED(m_gfx->dcompTarget->SetRoot(m_gfx->dcompVisual.Get()))) return false;

    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(m_gfx->dwrite.GetAddressOf()));
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&m_gfx->wic));

    m_gfx->d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.12f, 0.14f, 0.5f), &m_gfx->bgBrush);
    m_gfx->d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f), &m_gfx->borderBrush);
    m_gfx->d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, 0.92f), &m_gfx->dotBrush);
    m_gfx->d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f), &m_gfx->sepBrush);
    m_gfx->d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &m_gfx->tileBrush);
    return true;
}

void StandaloneDock::RefreshDxgiOutput() {
    if (!m_gfx || !m_gfx->dxgiDevice) return;
    HMONITOR mon = m_monitor ? m_monitor : TargetMonitor();
    if (m_gfx->dxgiOutput && m_gfx->dxgiOutputMonitor == mon) return;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIOutput> matched;
    if (SUCCEEDED(m_gfx->dxgiDevice->GetAdapter(&adapter)) && adapter) {
        for (UINT i = 0; ; i++) {
            ComPtr<IDXGIOutput> out;
            if (adapter->EnumOutputs(i, &out) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (out && SUCCEEDED(out->GetDesc(&od)) && od.Monitor == mon) {
                matched = std::move(out);
                break;
            }
        }
    }
    AcquireSRWLockExclusive(&m_gfx->dxgiLock);
    m_gfx->dxgiOutput = std::move(matched);
    m_gfx->dxgiOutputMonitor = mon;
    ReleaseSRWLockExclusive(&m_gfx->dxgiLock);
}

void StandaloneDock::VSyncLoop() {
    double lastPostSec = 0.0;
    while (!m_vsyncStop.load(std::memory_order_relaxed)) {
        if (!m_animating.load(std::memory_order_acquire)) {
            lastPostSec = 0.0;
        }
        WaitForSingleObject(m_animWakeEvent, INFINITE);
        if (m_vsyncStop.load(std::memory_order_relaxed)) break;
        if (!m_animating.load(std::memory_order_acquire)) {
            lastPostSec = 0.0;
            continue;
        }

        ComPtr<IDXGIOutput> out;
        if (m_gfx) {
            AcquireSRWLockShared(&m_gfx->dxgiLock);
            out = m_gfx->dxgiOutput;
            ReleaseSRWLockShared(&m_gfx->dxgiLock);
        }

        HRESULT hr = E_FAIL;
        if (out) {
            hr = out->WaitForVBlank();
        }
        if (FAILED(hr)) {
            hr = DwmFlush();
        }
        if (FAILED(hr)) {
            Sleep(5);
        }

        if (m_vsyncStop.load(std::memory_order_relaxed)) break;
        if (m_animating.load(std::memory_order_acquire) && m_hwnd) {
            const int fps = m_targetFps.load(std::memory_order_acquire);
            const double now = QpcSeconds();
            if (fps > 0 && lastPostSec > 0.0) {
                const double minInterval = 1.0 / static_cast<double>(fps);
                const double tol = std::min(0.0015, minInterval * 0.25);
                if ((now - lastPostSec) < (minInterval - tol)) {
                    continue;
                }
            }
            lastPostSec = now;
            if (!m_framePending.exchange(true, std::memory_order_acq_rel)) {
                PostMessageW(m_hwnd, WM_APP_DOCK_VSYNC, 0, 0);
            }
        }
    }
}

void StandaloneDock::DiscardDeviceResources() {
    if (!m_gfx) return;
    HideWinPreview();
    m_gfx->previewTitleFmt.Reset();
    m_gfx->previewBadgeFmt.Reset();
    m_gfx->previewGlyphFmt.Reset();
    AcquireSRWLockExclusive(&m_gfx->dxgiLock);
    m_gfx->dxgiOutput.Reset();
    m_gfx->dxgiOutputMonitor = nullptr;
    ReleaseSRWLockExclusive(&m_gfx->dxgiLock);
    if (m_gfx->tooltipMemDc) {
        if (m_gfx->tooltipOldBmp) {
            SelectObject(m_gfx->tooltipMemDc, m_gfx->tooltipOldBmp);
            m_gfx->tooltipOldBmp = nullptr;
        }
        DeleteDC(m_gfx->tooltipMemDc);
        m_gfx->tooltipMemDc = nullptr;
    }
    if (m_gfx->tooltipBmp) {
        DeleteObject(m_gfx->tooltipBmp);
        m_gfx->tooltipBmp = nullptr;
    }
    m_gfx->tooltipBmpW = 0;
    m_gfx->tooltipBmpH = 0;
    m_gfx->tooltipDpi = 0.0f;
    m_gfx->tooltipTxtBrush.Reset();
    m_gfx->tooltipBrdBrush.Reset();
    m_gfx->tooltipBgBrush.Reset();
    m_gfx->tooltipDcRt.Reset();
    m_gfx->tooltipFmt.Reset();
    m_gfx->bgBrush.Reset();
    m_gfx->borderBrush.Reset();
    m_gfx->dotBrush.Reset();
    m_gfx->sepBrush.Reset();
    m_gfx->tileBrush.Reset();
    m_gfx->iconCache.clear();
    m_gfx->uwpNameCache.clear();
    m_gfx->targetBitmap.Reset();
    m_gfx->swapChain.Reset();
    m_gfx->dcompVisual.Reset();
    m_gfx->dcompTarget.Reset();
    m_gfx->dcompDevice.Reset();
    m_gfx->d2dCtx.Reset();
    m_gfx->d2dDevice.Reset();
    m_gfx->d2dFactory.Reset();
    m_gfx->dxgiFactory.Reset();
    m_gfx->dxgiDevice.Reset();
    m_gfx->d3dDevice.Reset();
    m_gfx->swapW = 0;
    m_gfx->swapH = 0;
}

bool StandaloneDock::EnsureSwapChain(int width, int height) {
    if (!m_gfx || !m_gfx->d2dCtx) return false;
    width = std::max(width, 16);
    height = std::max(height, 16);
    if (m_gfx->swapChain && m_gfx->swapW == width && m_gfx->swapH == height) {
        return true;
    }

    m_gfx->d2dCtx->SetTarget(nullptr);
    m_gfx->targetBitmap.Reset();

    if (!m_gfx->swapChain) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(m_gfx->dxgiFactory->CreateSwapChainForComposition(
                m_gfx->dxgiDevice.Get(), &desc, nullptr, &m_gfx->swapChain))) {
            return false;
        }
        m_gfx->dcompVisual->SetContent(m_gfx->swapChain.Get());
    } else {
        if (FAILED(m_gfx->swapChain->ResizeBuffers(2, static_cast<UINT>(width), static_cast<UINT>(height),
                                                   DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {
            // Recreate the swap chain instead of leaving the Dock blank.
            m_gfx->swapChain.Reset();
            m_gfx->targetBitmap.Reset();
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = static_cast<UINT>(width);
            desc.Height = static_cast<UINT>(height);
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 2;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
            if (FAILED(m_gfx->dxgiFactory->CreateSwapChainForComposition(
                    m_gfx->dxgiDevice.Get(), &desc, nullptr, &m_gfx->swapChain))) {
                return false;
            }
            m_gfx->dcompVisual->SetContent(m_gfx->swapChain.Get());
        }
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(m_gfx->swapChain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * m_dpiScale, 96.0f * m_dpiScale);
    if (FAILED(m_gfx->d2dCtx->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &m_gfx->targetBitmap))) {
        return false;
    }
    m_gfx->swapW = width;
    m_gfx->swapH = height;
    return true;
}

HICON StandaloneDock::ExtractItemHicon(const DockItem& item, int pxSize, bool* outIsFallback) {
    if (outIsFallback) *outIsFallback = false;
    int reqPx = m_cfg.squircleIcons ? 256 : pxSize;
    if (item.isRecycleBin) {
        SHQUERYRBINFO rbInfo{sizeof(rbInfo)};
        bool hasItems = SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbInfo)) && rbInfo.i64NumItems > 0;
        SHSTOCKICONID siid = hasItems ? SIID_RECYCLERFULL : SIID_RECYCLER;
        SHSTOCKICONINFO sii{sizeof(sii)};
        if (SUCCEEDED(SHGetStockIconInfo(siid, SHGSI_SYSICONINDEX, &sii))) {
            HICON hIcon = nullptr;
            ComPtr<IImageList> sysIl;
            if (SUCCEEDED(SHGetImageList(0x4 /*SHIL_JUMBO*/, IID_PPV_ARGS(&sysIl))) && sysIl) {
                if (SUCCEEDED(sysIl->GetIcon(sii.iSysImageIndex, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                    return hIcon;
                }
            }
            ComPtr<IImageList> extraIl;
            if (SUCCEEDED(SHGetImageList(0x2 /*SHIL_EXTRALARGE*/, IID_PPV_ARGS(&extraIl))) && extraIl) {
                if (SUCCEEDED(extraIl->GetIcon(sii.iSysImageIndex, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                    return hIcon;
                }
            }
        }
        WCHAR sysDir[MAX_PATH]{};
        UINT sysLen = GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
        if (sysLen > 0 && sysLen < ARRAYSIZE(sysDir)) {
            std::wstring imageres = std::wstring(sysDir) + L"\\imageres.dll";
            HICON hIcon = nullptr;
            UINT id = 0;
            const int resId = hasItems ? -54 : -55;
            if (PrivateExtractIconsW(imageres.c_str(), resId, reqPx, reqPx,
                                     &hIcon, &id, 1, LR_LOADFROMFILE) > 0 && hIcon) {
                return hIcon;
            }
        }
        SHSTOCKICONINFO siiIcon{sizeof(siiIcon)};
        if (SUCCEEDED(SHGetStockIconInfo(siid, SHGSI_ICON | SHGSI_LARGEICON, &siiIcon)) && siiIcon.hIcon) {
            return siiIcon.hIcon;
        }
        if (outIsFallback) *outIsFallback = true;
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto extractFromPath = [&](const std::wstring& path, int iconIdx) -> HICON {
        if (!FileExistsW(path)) return nullptr;
        if (EndsWithNoCase(path, L".exe") && !HasEmbeddedIcon(path)) return nullptr;
        HICON hIcon = nullptr;
        UINT id = 0;
        if (PrivateExtractIconsW(path.c_str(), iconIdx, reqPx, reqPx,
                                 &hIcon, &id, 1, LR_LOADFROMFILE) > 0 && hIcon) {
            return hIcon;
        }
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
            ComPtr<IImageList> sysIl;
            if (SUCCEEDED(SHGetImageList(0x4 /*SHIL_JUMBO*/, IID_PPV_ARGS(&sysIl))) && sysIl) {
                if (SUCCEEDED(sysIl->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                    return hIcon;
                }
            }
            ComPtr<IImageList> extraIl;
            if (SUCCEEDED(SHGetImageList(0x2 /*SHIL_EXTRALARGE*/, IID_PPV_ARGS(&extraIl))) && extraIl) {
                if (SUCCEEDED(extraIl->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {
                    return hIcon;
                }
            }
        }
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            return sfi.hIcon;
        }
        return nullptr;
    };

    if (HICON h = extractFromPath(item.iconPath, item.iconIndex)) {
        return h;
    }
    if (!item.target.empty() && ToLower(item.target) != ToLower(item.iconPath)) {
        if (HICON h = extractFromPath(item.target, 0)) {
            return h;
        }
    }
    auto queryIcon = [](HWND w, WPARAM kind) -> HICON {
        DWORD_PTR res = 0;
        if (SendMessageTimeoutW(w, WM_GETICON, kind, 0,
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res)) {
            return reinterpret_cast<HICON>(res);
        }
        return nullptr;
    };
    for (HWND w : item.windows) {
        HICON h = queryIcon(w, ICON_BIG);
        if (!h) h = reinterpret_cast<HICON>(GetClassLongPtrW(w, GCLP_HICON));
        if (!h) h = queryIcon(w, ICON_SMALL2);
        if (h) return CopyIcon(h);
    }
    const std::wstring targetFile = ToLower(FileNameFromPath(item.target));
    if (targetFile == L"macfinder.exe") {
        if (HICON h = extractFromPath(ResolveWindowsExplorerPath(), 0)) {
            return h;
        }
    } else if (targetFile == L"macactivitymonitor.exe") {
        if (HICON h = extractFromPath(ResolveSystemTaskmgrPath(), 0)) {
            return h;
        }
    }
    if (outIsFallback) *outIsFallback = true;
    return LoadIconW(nullptr, IDI_APPLICATION);
}

ID2D1Bitmap* StandaloneDock::CreateBitmapFromHicon(HICON hIcon) {
    if (!hIcon || !m_gfx || !m_gfx->wic || !m_gfx->d2dCtx) return nullptr;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(m_gfx->wic->CreateBitmapFromHICON(hIcon, &wicBmp))) return nullptr;
    return CreateBitmapFromWicSource(wicBmp.Get());
}

ID2D1Bitmap* StandaloneDock::CreateBitmapFromHbitmap(HBITMAP hBmp) {
    if (!hBmp || !m_gfx || !m_gfx->wic || !m_gfx->d2dCtx) return nullptr;
    WICBitmapAlphaChannelOption alphaOpt = WICBitmapIgnoreAlpha;
    BITMAP bm{};
    if (GetObjectW(hBmp, sizeof(bm), &bm) && bm.bmBitsPixel == 32) {
        if (bm.bmBits) {
            const BYTE* px = static_cast<const BYTE*>(bm.bmBits);
            const size_t total = static_cast<size_t>(std::abs(bm.bmHeight)) * bm.bmWidth;
            for (size_t i = 0; i < total; i++) {
                if (px[i * 4 + 3] != 0) {
                    alphaOpt = WICBitmapUsePremultipliedAlpha;
                    break;
                }
            }
        } else {
            // HBITMAP from IShellItemImageFactory may be DDB without bmBits; inspect pixels via GetDIBits
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = bm.bmWidth;
            bmi.bmiHeader.biHeight = -std::abs(bm.bmHeight);
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            std::vector<BYTE> px(static_cast<size_t>(bm.bmWidth) * std::abs(bm.bmHeight) * 4);
            HDC hdc = GetDC(nullptr);
            int got = GetDIBits(hdc, hBmp, 0, static_cast<UINT>(std::abs(bm.bmHeight)),
                                px.data(), &bmi, DIB_RGB_COLORS);
            ReleaseDC(nullptr, hdc);
            if (got > 0) {
                const size_t total = static_cast<size_t>(bm.bmWidth) * std::abs(bm.bmHeight);
                for (size_t i = 0; i < total; i++) {
                    if (px[i * 4 + 3] != 0) {
                        alphaOpt = WICBitmapUsePremultipliedAlpha;
                        break;
                    }
                }
            }
        }
    }
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(m_gfx->wic->CreateBitmapFromHBITMAP(hBmp, nullptr, alphaOpt, &wicBmp))) return nullptr;
    return CreateBitmapFromWicSource(wicBmp.Get());
}

std::wstring StandaloneDock::GetUwpDisplayName(const std::wstring& aumid) {
    if (aumid.empty()) return {};
    std::wstring low = ToLower(aumid);
    if (m_gfx) {
        auto it = m_gfx->uwpNameCache.find(low);
        if (it != m_gfx->uwpNameCache.end()) return it->second;
    }
    auto queryName = [](const std::wstring& id) -> std::wstring {
        ComPtr<IShellItem> si;
        if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id.c_str(),
                                             IID_PPV_ARGS(&si))) || !si) {
            return {};
        }
        PWSTR name = nullptr;
        std::wstring out;
        if (SUCCEEDED(si->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
            out = name;
            CoTaskMemFree(name);
        }
        return out;
    };
    std::wstring res = queryName(aumid);
    if (res.empty()) {
        size_t bang = aumid.find(L'!');
        if (bang != std::wstring::npos) {
            std::wstring pkgApp = aumid.substr(0, bang) + L"!App";
            if (_wcsicmp(pkgApp.c_str(), aumid.c_str()) != 0) {
                res = queryName(pkgApp);
            }
        }
    }
    if (m_gfx && !res.empty()) {
        m_gfx->uwpNameCache[low] = res;
    }
    return res;
}

HBITMAP StandaloneDock::ExtractUwpHbitmap(const std::wstring& aumid, int pxSize) {
    if (aumid.empty()) return nullptr;
    auto queryBmp = [&](const std::wstring& id) -> HBITMAP {
        ComPtr<IShellItemImageFactory> factory;
        if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id.c_str(),
                                             IID_PPV_ARGS(&factory))) || !factory) {
            return nullptr;
        }
        HBITMAP hBmp = nullptr;
        if (FAILED(factory->GetImage(SIZE{pxSize, pxSize},
                                     SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hBmp))) {
            return nullptr;
        }
        return hBmp;
    };
    if (HBITMAP h = queryBmp(aumid)) return h;
    size_t bang = aumid.find(L'!');
    if (bang != std::wstring::npos) {
        std::wstring pkgApp = aumid.substr(0, bang) + L"!App";
        if (_wcsicmp(pkgApp.c_str(), aumid.c_str()) != 0) {
            if (HBITMAP h = queryBmp(pkgApp)) return h;
        }
    }
    return nullptr;
}

ID2D1Bitmap* StandaloneDock::CreateBitmapFromWicSource(IWICBitmapSource* source) {
    if (!source || !m_gfx || !m_gfx->wic || !m_gfx->d2dCtx) return nullptr;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(m_gfx->wic->CreateFormatConverter(&conv))) return nullptr;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    if (!m_cfg.squircleIcons) {
        ComPtr<ID2D1Bitmap> bmp;
        if (FAILED(m_gfx->d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) {
            return nullptr;
        }
        return bmp.Detach();
    }

    UINT srcW = 0, srcH = 0;
    if (FAILED(conv->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) {
        return nullptr;
    }
    std::vector<uint8_t> src(static_cast<size_t>(srcW) * srcH * 4);
    if (FAILED(conv->CopyPixels(nullptr, srcW * 4, static_cast<UINT>(src.size()), src.data()))) {
        ComPtr<ID2D1Bitmap> bmp;
        if (FAILED(m_gfx->d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) {
            return nullptr;
        }
        return bmp.Detach();
    }

    // 1. Locate tight bounding box of non-transparent pixels
    int minX = static_cast<int>(srcW), minY = static_cast<int>(srcH);
    int maxX = -1, maxY = -1;
    double sumR = 0.0, sumG = 0.0, sumB = 0.0;
    int opaqueCount = 0;
    for (UINT y = 0; y < srcH; y++) {
        const uint8_t* row = src.data() + static_cast<size_t>(y) * srcW * 4;
        for (UINT x = 0; x < srcW; x++) {
            const uint8_t* px = row + x * 4;
            uint8_t a = px[3];
            if (a >= 20) {
                minX = std::min(minX, static_cast<int>(x));
                minY = std::min(minY, static_cast<int>(y));
                maxX = std::max(maxX, static_cast<int>(x));
                maxY = std::max(maxY, static_cast<int>(y));
            }
            if (a >= 40) {
                float fa = a / 255.0f;
                sumB += (px[0] / 255.0f) / fa;
                sumG += (px[1] / 255.0f) / fa;
                sumR += (px[2] / 255.0f) / fa;
                opaqueCount++;
            }
        }
    }
    if (maxX < minX || maxY < minY) {
        ComPtr<ID2D1Bitmap> bmp;
        if (FAILED(m_gfx->d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp))) {
            return nullptr;
        }
        return bmp.Detach();
    }

    const int bw = maxX - minX + 1;
    const int bh = maxY - minY + 1;
    const float ar = static_cast<float>(bw) / static_cast<float>(bh);

    auto cornerAvgAlpha = [&](float ux, float uy) -> float {
        int cx = std::clamp(minX + static_cast<int>(std::lround(ux * (bw - 1))), 0, static_cast<int>(srcW) - 1);
        int cy = std::clamp(minY + static_cast<int>(std::lround(uy * (bh - 1))), 0, static_cast<int>(srcH) - 1);
        int sum = 0, cnt = 0;
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                int sx = std::clamp(cx + dx, 0, static_cast<int>(srcW) - 1);
                int sy = std::clamp(cy + dy, 0, static_cast<int>(srcH) - 1);
                sum += src[(static_cast<size_t>(sy) * srcW + sx) * 4 + 3];
                cnt++;
            }
        }
        return cnt ? static_cast<float>(sum) / cnt : 0.0f;
    };

    const bool alreadySquircle =
        (ar >= 0.85f && ar <= 1.18f) &&
        cornerAvgAlpha(0.13f, 0.13f) >= 160.0f &&
        cornerAvgAlpha(0.87f, 0.13f) >= 160.0f &&
        cornerAvgAlpha(0.13f, 0.87f) >= 160.0f &&
        cornerAvgAlpha(0.87f, 0.87f) >= 160.0f;

    auto sampleSrcBilinear = [&](float fx, float fy, float& outB, float& outG, float& outR, float& outA) {
        if (fx < -0.5f || fy < -0.5f || fx > srcW - 0.5f || fy > srcH - 0.5f) {
            outB = outG = outR = outA = 0.0f;
            return;
        }
        fx = std::clamp(fx, 0.0f, static_cast<float>(srcW - 1));
        fy = std::clamp(fy, 0.0f, static_cast<float>(srcH - 1));
        int x0 = static_cast<int>(std::floor(fx));
        int y0 = static_cast<int>(std::floor(fy));
        int x1 = std::min(x0 + 1, static_cast<int>(srcW - 1));
        int y1 = std::min(y0 + 1, static_cast<int>(srcH - 1));
        float tx = fx - x0;
        float ty = fy - y0;

        auto p00 = &src[(static_cast<size_t>(y0) * srcW + x0) * 4];
        auto p10 = &src[(static_cast<size_t>(y0) * srcW + x1) * 4];
        auto p01 = &src[(static_cast<size_t>(y1) * srcW + x0) * 4];
        auto p11 = &src[(static_cast<size_t>(y1) * srcW + x1) * 4];

        float w00 = (1.0f - tx) * (1.0f - ty);
        float w10 = tx * (1.0f - ty);
        float w01 = (1.0f - tx) * ty;
        float w11 = tx * ty;

        outB = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) / 255.0f;
        outG = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) / 255.0f;
        outR = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) / 255.0f;
        outA = (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) / 255.0f;
    };

    auto sampleSrcBicubic = [&](float fx, float fy, float& outB, float& outG, float& outR, float& outA) {
        if (fx < -0.5f || fy < -0.5f || fx > srcW - 0.5f || fy > srcH - 0.5f) {
            outB = outG = outR = outA = 0.0f;
            return;
        }
        fx = std::clamp(fx, 0.0f, static_cast<float>(srcW - 1));
        fy = std::clamp(fy, 0.0f, static_cast<float>(srcH - 1));
        int x1 = static_cast<int>(std::floor(fx));
        int y1 = static_cast<int>(std::floor(fy));
        float tx = fx - x1;
        float ty = fy - y1;

        auto catmullWeights = [](float t, float w[4]) {
            float t2 = t * t;
            float t3 = t2 * t;
            w[0] = 0.5f * (-t + 2.0f * t2 - t3);
            w[1] = 0.5f * (2.0f - 5.0f * t2 + 3.0f * t3);
            w[2] = 0.5f * (t + 4.0f * t2 - 3.0f * t3);
            w[3] = 0.5f * (-t2 + t3);
        };
        float wx[4], wy[4];
        catmullWeights(tx, wx);
        catmullWeights(ty, wy);

        float accB = 0.0f, accG = 0.0f, accR = 0.0f, accA = 0.0f;
        for (int j = 0; j < 4; j++) {
            int sy = std::clamp(y1 + j - 1, 0, static_cast<int>(srcH - 1));
            const uint8_t* row = src.data() + static_cast<size_t>(sy) * srcW * 4;
            float rb = 0.0f, rg = 0.0f, rr = 0.0f, ra = 0.0f;
            for (int i = 0; i < 4; i++) {
                int sx = std::clamp(x1 + i - 1, 0, static_cast<int>(srcW - 1));
                const uint8_t* p = row + sx * 4;
                float w = wx[i];
                rb += p[0] * w;
                rg += p[1] * w;
                rr += p[2] * w;
                ra += p[3] * w;
            }
            float wj = wy[j];
            accB += rb * wj;
            accG += rg * wj;
            accR += rr * wj;
            accA += ra * wj;
        }
        outA = std::clamp(accA / 255.0f, 0.0f, 1.0f);
        outB = std::clamp(accB / 255.0f, 0.0f, outA);
        outG = std::clamp(accG / 255.0f, 0.0f, outA);
        outR = std::clamp(accR / 255.0f, 0.0f, outA);
    };

    auto sampleSrcFiltered = [&](float fx, float fy, float scaleX, float scaleY,
                                 float& outB, float& outG, float& outR, float& outA) {
        if (scaleX > 1.25f || scaleY > 1.25f) {
            float accB = 0.0f, accG = 0.0f, accR = 0.0f, accA = 0.0f;
            float rx = scaleX * 0.34f;
            float ry = scaleY * 0.34f;
            for (int sy = -1; sy <= 1; sy++) {
                for (int sx = -1; sx <= 1; sx++) {
                    float sb, sg, sr, sa;
                    sampleSrcBilinear(fx + sx * rx, fy + sy * ry, sb, sg, sr, sa);
                    accB += sb;
                    accG += sg;
                    accR += sr;
                    accA += sa;
                }
            }
            constexpr float inv9 = 1.0f / 9.0f;
            outB = accB * inv9;
            outG = accG * inv9;
            outR = accR * inv9;
            outA = accA * inv9;
        } else if (scaleX < 0.90f || scaleY < 0.90f) {
            sampleSrcBicubic(fx, fy, outB, outG, outR, outA);
        } else {
            sampleSrcBilinear(fx, fy, outB, outG, outR, outA);
        }
    };

    constexpr int kOutSz = 256;
    constexpr float kCenter = 127.5f;
    constexpr float kHalf = 118.0f;   // 236x236 squircle inside 256x256 (exact 118/128 proportion)
    constexpr float kExp = 4.6f;      // macOS continuous squircle curve

    float avgR = 0.2f, avgG = 0.25f, avgB = 0.35f, avgLum = 0.5f;
    if (opaqueCount > 0) {
        avgR = static_cast<float>(sumR / opaqueCount);
        avgG = static_cast<float>(sumG / opaqueCount);
        avgB = static_cast<float>(sumB / opaqueCount);
        avgLum = 0.2126f * avgR + 0.7152f * avgG + 0.0722f * avgB;
    }
    const bool useLightTile = !alreadySquircle &&
                              ((m_cfg.iconTheme == 2) ? true
                               : (m_cfg.iconTheme == 1) ? false
                               : (avgLum < 0.28f));

    // In Dark mode, detect already-squircle icons sitting on a bright neutral white tile
    // (e.g. light-only Windows app icons) so we can cleanly extract & re-matte them onto obsidian glass.
    bool darkConvertWhiteSquircle = false;
    if (alreadySquircle && m_cfg.iconTheme == 1) {
        int whiteCorners = 0;
        const float coords[4][2] = {{0.16f, 0.16f}, {0.84f, 0.16f}, {0.16f, 0.84f}, {0.84f, 0.84f}};
        for (const auto& c : coords) {
            int cx = std::clamp(minX + static_cast<int>(std::lround(c[0] * (bw - 1))), 0, static_cast<int>(srcW) - 1);
            int cy = std::clamp(minY + static_cast<int>(std::lround(c[1] * (bh - 1))), 0, static_cast<int>(srcH) - 1);
            double sr = 0, sg = 0, sb = 0, sa = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int sx = std::clamp(cx + dx, 0, static_cast<int>(srcW) - 1);
                    int sy = std::clamp(cy + dy, 0, static_cast<int>(srcH) - 1);
                    const uint8_t* p = &src[(static_cast<size_t>(sy) * srcW + sx) * 4];
                    float fa = p[3] / 255.0f;
                    if (fa > 0.5f) {
                        sb += (p[0] / 255.0f) / fa;
                        sg += (p[1] / 255.0f) / fa;
                        sr += (p[2] / 255.0f) / fa;
                        sa += 1.0;
                    }
                }
            }
            if (sa > 0.0) {
                float r = static_cast<float>(sr / sa);
                float g = static_cast<float>(sg / sa);
                float b = static_cast<float>(sb / sa);
                float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                float mx = std::max({r, g, b}), mn = std::min({r, g, b});
                float sat = (mx > 1e-4f) ? (mx - mn) / mx : 0.0f;
                if (lum > 0.84f && sat < 0.16f) whiteCorners++;
            }
        }
        darkConvertWhiteSquircle = (whiteCorners >= 3);
    }

    // Inner foreground rect for non-squircle icons (~72% of squircle)
    float innerMax = kHalf * 2.0f * 0.72f;
    float fgW = (bw >= bh) ? innerMax : innerMax * ar;
    float fgH = (bh >= bw) ? innerMax : innerMax / std::max(0.15f, ar);
    float fgLeft = kCenter - fgW * 0.5f;
    float fgTop = kCenter - fgH * 0.5f;

    const float sqScaleX = static_cast<float>(bw - 1) / (kHalf * 2.0f);
    const float sqScaleY = static_cast<float>(bh - 1) / (kHalf * 2.0f);
    const float fgScaleX = static_cast<float>(bw - 1) / std::max(1.0f, fgW);
    const float fgScaleY = static_cast<float>(bh - 1) / std::max(1.0f, fgH);

    // Optional prepass: neighbor-guided closed-form white-tile extraction + blurred shadow for dark mode
    std::vector<float> extFg;      // premultiplied RGBA [kOutSz * kOutSz * 4]
    std::vector<float> shadowAlpha; // 2-pass blurred alpha [kOutSz * kOutSz]
    float extFgAvgLum = 0.5f;
    if (darkConvertWhiteSquircle) {
        const size_t nPx = static_cast<size_t>(kOutSz) * kOutSz;
        std::vector<float> resamp(nPx * 4, 0.0f);
        std::vector<float> sqDist(nPx, 0.0f);
        double wrSum = 0.0, wgSum = 0.0, wbSum = 0.0;
        int wCnt = 0;

        for (int y = 0; y < kOutSz; y++) {
            float ny = std::fabs((y - kCenter) / kHalf);
            for (int x = 0; x < kOutSz; x++) {
                float nx = std::fabs((x - kCenter) / kHalf);
                float d = std::pow(std::pow(nx, kExp) + std::pow(ny, kExp), 1.0f / kExp);
                float u = (x - (kCenter - kHalf)) / (kHalf * 2.0f);
                float v = (y - (kCenter - kHalf)) / (kHalf * 2.0f);
                float sb = 0, sg = 0, sr = 0, sa = 0;
                if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
                    sampleSrcFiltered(minX + u * (bw - 1), minY + v * (bh - 1),
                                      sqScaleX, sqScaleY, sb, sg, sr, sa);
                }
                size_t idx = static_cast<size_t>(y) * kOutSz + x;
                resamp[idx * 4 + 0] = sr;
                resamp[idx * 4 + 1] = sg;
                resamp[idx * 4 + 2] = sb;
                resamp[idx * 4 + 3] = sa;
                sqDist[idx] = d;
                if (d >= 0.72f && d <= 0.96f && sa > 0.85f) {
                    float ur = std::clamp(sr / sa, 0.0f, 1.0f);
                    float ug = std::clamp(sg / sa, 0.0f, 1.0f);
                    float ub = std::clamp(sb / sa, 0.0f, 1.0f);
                    float lum = 0.2126f * ur + 0.7152f * ug + 0.0722f * ub;
                    float mx = std::max({ur, ug, ub}), mn = std::min({ur, ug, ub});
                    float sat = (mx > 1e-4f) ? (mx - mn) / mx : 0.0f;
                    if (lum > 0.84f && sat < 0.14f) {
                        wrSum += ur;
                        wgSum += ug;
                        wbSum += ub;
                        wCnt++;
                    }
                }
            }
        }

        const float wR = (wCnt > 0) ? static_cast<float>(wrSum / wCnt) : 0.98f;
        const float wG = (wCnt > 0) ? static_cast<float>(wgSum / wCnt) : 0.98f;
        const float wB = (wCnt > 0) ? static_cast<float>(wbSum / wCnt) : 0.98f;

        auto distToWhite = [&](float r, float g, float b) -> float {
            float dr = r - wR, dg = g - wG, db = b - wB;
            return std::sqrt(dr * dr + dg * dg + db * db);
        };
        auto rgbSat = [](float r, float g, float b) -> float {
            float mx = std::max({r, g, b}), mn = std::min({r, g, b});
            return (mx > 1e-4f) ? (mx - mn) / mx : 0.0f;
        };

        std::vector<uint8_t> bgMask(nPx, 0);
        std::vector<int> bfs;
        bfs.reserve(nPx / 2);

        for (size_t idx = 0; idx < nPx; idx++) {
            float sr = resamp[idx * 4 + 0];
            float sg = resamp[idx * 4 + 1];
            float sb = resamp[idx * 4 + 2];
            float sa = resamp[idx * 4 + 3];
            float ur = (sa > 0.02f) ? std::clamp(sr / sa, 0.0f, 1.0f) : 0.0f;
            float ug = (sa > 0.02f) ? std::clamp(sg / sa, 0.0f, 1.0f) : 0.0f;
            float ub = (sa > 0.02f) ? std::clamp(sb / sa, 0.0f, 1.0f) : 0.0f;
            if (sa < 0.15f || (sqDist[idx] >= 0.88f && distToWhite(ur, ug, ub) < 0.12f && rgbSat(ur, ug, ub) < 0.12f)) {
                bgMask[idx] = 1;
                bfs.push_back(static_cast<int>(idx));
            }
        }

        size_t head = 0;
        while (head < bfs.size()) {
            int cur = bfs[head++];
            int cx = cur % kOutSz;
            int cy = cur / kOutSz;
            const int dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (const auto& dir : dirs) {
                int nx = cx + dir[0];
                int ny = cy + dir[1];
                if (nx < 0 || nx >= kOutSz || ny < 0 || ny >= kOutSz) continue;
                size_t nidx = static_cast<size_t>(ny) * kOutSz + nx;
                if (bgMask[nidx]) continue;
                float sr = resamp[nidx * 4 + 0];
                float sg = resamp[nidx * 4 + 1];
                float sb = resamp[nidx * 4 + 2];
                float sa = resamp[nidx * 4 + 3];
                float ur = (sa > 0.02f) ? std::clamp(sr / sa, 0.0f, 1.0f) : 0.0f;
                float ug = (sa > 0.02f) ? std::clamp(sg / sa, 0.0f, 1.0f) : 0.0f;
                float ub = (sa > 0.02f) ? std::clamp(sb / sa, 0.0f, 1.0f) : 0.0f;
                if (sa < 0.15f || (distToWhite(ur, ug, ub) < 0.11f && rgbSat(ur, ug, ub) < 0.12f)) {
                    bgMask[nidx] = 1;
                    bfs.push_back(static_cast<int>(nidx));
                }
            }
        }

        // Compute BFS distance (0=bg, 1..4=transition matte ring, 5=interior)
        std::vector<uint8_t> dist(nPx, 5);
        for (size_t i = 0; i < nPx; i++) {
            if (bgMask[i]) dist[i] = 0;
        }
        for (uint8_t step = 1; step <= 4; step++) {
            std::vector<size_t> mark;
            for (int y = 0; y < kOutSz; y++) {
                for (int x = 0; x < kOutSz; x++) {
                    size_t idx = static_cast<size_t>(y) * kOutSz + x;
                    if (dist[idx] != 5) continue;
                    if ((x > 0 && dist[idx - 1] == step - 1) ||
                        (x + 1 < kOutSz && dist[idx + 1] == step - 1) ||
                        (y > 0 && dist[idx - kOutSz] == step - 1) ||
                        (y + 1 < kOutSz && dist[idx + kOutSz] == step - 1)) {
                        mark.push_back(idx);
                    }
                }
            }
            for (size_t idx : mark) dist[idx] = step;
        }

        // Flag bg pixels 4-adjacent to dist==1 for smooth faint outer AA edge recovery
        std::vector<uint8_t> outerFeath(nPx, 0);
        for (int y = 0; y < kOutSz; y++) {
            for (int x = 0; x < kOutSz; x++) {
                size_t idx = static_cast<size_t>(y) * kOutSz + x;
                if (dist[idx] != 0) continue;
                float sa = resamp[idx * 4 + 3];
                if (sa <= 0.2f) continue;
                float ur = std::clamp(resamp[idx * 4 + 0] / sa, 0.0f, 1.0f);
                float ug = std::clamp(resamp[idx * 4 + 1] / sa, 0.0f, 1.0f);
                float ub = std::clamp(resamp[idx * 4 + 2] / sa, 0.0f, 1.0f);
                if (distToWhite(ur, ug, ub) <= 0.025f) continue;
                if ((x > 0 && dist[idx - 1] == 1) ||
                    (x + 1 < kOutSz && dist[idx + 1] == 1) ||
                    (y > 0 && dist[idx - kOutSz] == 1) ||
                    (y + 1 < kOutSz && dist[idx + kOutSz] == 1)) {
                    outerFeath[idx] = 1;
                }
            }
        }

        auto sampleInteriorColor = [&](int cx, int cy, float& fR, float& fG, float& fB) -> bool {
            for (uint8_t minD : {uint8_t(4), uint8_t(3)}) {
                float sr = 0.0f, sg = 0.0f, sb = 0.0f, sw = 0.0f;
                int y0 = std::max(0, cy - 4), y1 = std::min(kOutSz - 1, cy + 4);
                int x0 = std::max(0, cx - 4), x1 = std::min(kOutSz - 1, cx + 4);
                for (int ny = y0; ny <= y1; ny++) {
                    int dy = ny - cy;
                    int dy2 = dy * dy;
                    size_t row = static_cast<size_t>(ny) * kOutSz;
                    for (int nx = x0; nx <= x1; nx++) {
                        size_t nidx = row + nx;
                        if (dist[nidx] >= minD) {
                            float na = resamp[nidx * 4 + 3];
                            if (na >= 0.70f) {
                                float nr = std::clamp(resamp[nidx * 4 + 0] / na, 0.0f, 1.0f);
                                float ng = std::clamp(resamp[nidx * 4 + 1] / na, 0.0f, 1.0f);
                                float nb = std::clamp(resamp[nidx * 4 + 2] / na, 0.0f, 1.0f);
                                float lum = 0.2126f * nr + 0.7152f * ng + 0.0722f * nb;
                                if (lum < 0.88f || rgbSat(nr, ng, nb) > 0.18f) {
                                    int dx = nx - cx;
                                    float w = 1.0f / (1.0f + dx * dx + dy2);
                                    sr += nr * w;
                                    sg += ng * w;
                                    sb += nb * w;
                                    sw += w;
                                }
                            }
                        }
                    }
                }
                if (sw > 0.0f) {
                    fR = sr / sw;
                    fG = sg / sw;
                    fB = sb / sw;
                    return true;
                }
            }
            return false;
        };

        // Neighbor-guided closed-form white-matte unblending
        extFg.assign(nPx * 4, 0.0f);
        double fLumSum = 0.0;
        int fLumCnt = 0;
        for (int y = 0; y < kOutSz; y++) {
            for (int x = 0; x < kOutSz; x++) {
                size_t i = static_cast<size_t>(y) * kOutSz + x;
                if (dist[i] == 0 && !outerFeath[i]) continue;
                float sr = resamp[i * 4 + 0];
                float sg = resamp[i * 4 + 1];
                float sb = resamp[i * 4 + 2];
                float sa = resamp[i * 4 + 3];
                if (sa < 0.02f) continue;
                float ur = std::clamp(sr / sa, 0.0f, 1.0f);
                float ug = std::clamp(sg / sa, 0.0f, 1.0f);
                float ub = std::clamp(sb / sa, 0.0f, 1.0f);
                float na = sa;
                if (dist[i] <= 4 || outerFeath[i]) {
                    float fR = 0.0f, fG = 0.0f, fB = 0.0f;
                    if (sampleInteriorColor(x, y, fR, fG, fB)) {
                        float dr = fR - wR, dg = fG - wG, db = fB - wB;
                        float denom = dr * dr + dg * dg + db * db;
                        if (denom > 0.004f) {
                            float ea = std::clamp(((ur - wR) * dr + (ug - wG) * dg + (ub - wB) * db) / denom, 0.0f, 1.0f);
                            if (ea > 0.02f) {
                                float invR = std::clamp((ur - wR * (1.0f - ea)) / ea, 0.0f, 1.0f);
                                float invG = std::clamp((ug - wG * (1.0f - ea)) / ea, 0.0f, 1.0f);
                                float invB = std::clamp((ub - wB * (1.0f - ea)) / ea, 0.0f, 1.0f);
                                float trust = std::clamp((ea - 0.15f) / 0.45f, 0.0f, 1.0f);
                                ur = invR * trust + fR * (1.0f - trust);
                                ug = invG * trust + fG * (1.0f - trust);
                                ub = invB * trust + fB * (1.0f - trust);
                            } else {
                                ur = fR; ug = fG; ub = fB;
                            }
                            na = ea * sa;
                        }
                    } else {
                        float md = std::max({wR - ur, wG - ug, wB - ub, 0.0f});
                        float ea = std::clamp(md / 0.65f, 0.0f, 1.0f);
                        na = ea * sa;
                    }
                }
                if (na > 0.2f) {
                    fLumSum += (0.2126 * ur + 0.7152 * ug + 0.0722 * ub);
                    fLumCnt++;
                }
                extFg[i * 4 + 0] = ur * na;
                extFg[i * 4 + 1] = ug * na;
                extFg[i * 4 + 2] = ub * na;
                extFg[i * 4 + 3] = na;
            }
        }
        if (fLumCnt > 0) {
            extFgAvgLum = static_cast<float>(fLumSum / fLumCnt);
        }
        // Safety guard: if extraction removed almost nothing or almost everything, keep original
        if (fLumCnt < 320 || fLumCnt > kOutSz * kOutSz * 84 / 100) {
            darkConvertWhiteSquircle = false;
            extFg.clear();
        } else {
            // Smooth 2-pass separable box blur (radius 4) of foreground alpha for soft drop shadow
            constexpr int kBlurR = 4;
            shadowAlpha.resize(nPx);
            std::vector<float> tmp(nPx);
            for (size_t i = 0; i < nPx; i++) shadowAlpha[i] = extFg[i * 4 + 3];
            for (int pass = 0; pass < 2; pass++) {
                // Horizontal
                for (int y = 0; y < kOutSz; y++) {
                    const size_t row = static_cast<size_t>(y) * kOutSz;
                    float sum = 0.0f;
                    for (int k = -kBlurR; k <= kBlurR; k++) {
                        sum += shadowAlpha[row + std::clamp(k, 0, kOutSz - 1)];
                    }
                    for (int x = 0; x < kOutSz; x++) {
                        tmp[row + x] = sum / (2 * kBlurR + 1);
                        int rem = std::clamp(x - kBlurR, 0, kOutSz - 1);
                        int add = std::clamp(x + kBlurR + 1, 0, kOutSz - 1);
                        sum += shadowAlpha[row + add] - shadowAlpha[row + rem];
                    }
                }
                // Vertical
                for (int x = 0; x < kOutSz; x++) {
                    float sum = 0.0f;
                    for (int k = -kBlurR; k <= kBlurR; k++) {
                        sum += tmp[static_cast<size_t>(std::clamp(k, 0, kOutSz - 1)) * kOutSz + x];
                    }
                    for (int y = 0; y < kOutSz; y++) {
                        shadowAlpha[static_cast<size_t>(y) * kOutSz + x] = sum / (2 * kBlurR + 1);
                        int rem = std::clamp(y - kBlurR, 0, kOutSz - 1);
                        int add = std::clamp(y + kBlurR + 1, 0, kOutSz - 1);
                        sum += tmp[static_cast<size_t>(add) * kOutSz + x] -
                               tmp[static_cast<size_t>(rem) * kOutSz + x];
                    }
                }
            }
        }
    }

    std::vector<uint8_t> dst(static_cast<size_t>(kOutSz) * kOutSz * 4, 0);

    for (int y = 0; y < kOutSz; y++) {
        float ny = std::fabs((y - kCenter) / kHalf);
        float gradT = std::clamp((y - (kCenter - kHalf)) / (kHalf * 2.0f), 0.0f, 1.0f);
        uint8_t* drow = dst.data() + static_cast<size_t>(y) * kOutSz * 4;

        for (int x = 0; x < kOutSz; x++) {
            float nx = std::fabs((x - kCenter) / kHalf);
            float d = std::pow(std::pow(nx, kExp) + std::pow(ny, kExp), 1.0f / kExp);
            // True Euclidean pixel distance to squircle boundary (smooth corner & edge AA)
            float gx = (nx > 1e-5f) ? std::pow(nx, kExp - 1.0f) : 0.0f;
            float gy = (ny > 1e-5f) ? std::pow(ny, kExp - 1.0f) : 0.0f;
            float dPow = (d > 1e-5f) ? std::pow(d, kExp - 1.0f) : 1.0f;
            float gradLen = std::max(1.0f, std::sqrt(gx * gx + gy * gy) / dPow);
            float sdfPx = (1.0f - d) * kHalf / gradLen;
            float maskA = std::clamp(sdfPx + 0.5f, 0.0f, 1.0f);
            if (maskA <= 0.001f) continue;

            float rimBand = (sdfPx > 0.0f && sdfPx < 3.6f)
                                ? std::sin(3.14159265f * sdfPx / 3.6f)
                                : 0.0f;

            float outR = 0.0f, outG = 0.0f, outB = 0.0f, outA = 0.0f;

            if (darkConvertWhiteSquircle) {
                // Apple Dark Mode obsidian-graphite squircle (#2D303A -> #16181F)
                float bgR = (0x2D / 255.0f) * (1.0f - gradT) + (0x16 / 255.0f) * gradT;
                float bgG = (0x30 / 255.0f) * (1.0f - gradT) + (0x18 / 255.0f) * gradT;
                float bgB = (0x3A / 255.0f) * (1.0f - gradT) + (0x1F / 255.0f) * gradT;
                if (extFgAvgLum < 0.30f) {
                    float dx = (x - kCenter) / kHalf;
                    float dy = (y - kCenter) / kHalf;
                    float glow = 0.09f * std::exp(-(dx * dx + dy * dy) * 3.0f);
                    bgR += glow; bgG += glow; bgB += glow * 1.08f;
                }
                float rimA = rimBand * (0.20f * (1.0f - gradT) + 0.06f);
                bgR = bgR * (1.0f - rimA) + rimA;
                bgG = bgG * (1.0f - rimA) + rimA;
                bgB = bgB * (1.0f - rimA) + rimA;
                if (y >= 4 && !shadowAlpha.empty()) {
                    size_t sidx = static_cast<size_t>(y - 4) * kOutSz + x;
                    float sDim = 1.0f - 0.36f * shadowAlpha[sidx];
                    bgR *= sDim; bgG *= sDim; bgB *= sDim;
                }
                size_t idx = static_cast<size_t>(y) * kOutSz + x;
                float fgR = extFg[idx * 4 + 0];
                float fgG = extFg[idx * 4 + 1];
                float fgB = extFg[idx * 4 + 2];
                float fgA = extFg[idx * 4 + 3];
                outR = (fgR + bgR * (1.0f - fgA)) * maskA;
                outG = (fgG + bgG * (1.0f - fgA)) * maskA;
                outB = (fgB + bgB * (1.0f - fgA)) * maskA;
                outA = maskA;
            } else if (alreadySquircle) {
                float u = (x - (kCenter - kHalf)) / (kHalf * 2.0f);
                float v = (y - (kCenter - kHalf)) / (kHalf * 2.0f);
                float fx = minX + u * (bw - 1);
                float fy = minY + v * (bh - 1);
                sampleSrcFiltered(fx, fy, sqScaleX, sqScaleY, outB, outG, outR, outA);

                float specAlpha = rimBand * (0.14f * (1.0f - gradT) + 0.04f);
                outR = outR * (1.0f - specAlpha) + specAlpha;
                outG = outG * (1.0f - specAlpha) + specAlpha;
                outB = outB * (1.0f - specAlpha) + specAlpha;
                outA = std::max(outA, specAlpha);

                outR *= maskA;
                outG *= maskA;
                outB *= maskA;
                outA *= maskA;
            } else {
                // Squircle tile backdrop (unpremultiplied base then premultiplied by maskA)
                float bgR, bgG, bgB;
                if (useLightTile) {
                    bgR = 0.95f * (1.0f - gradT) + 0.86f * gradT;
                    bgG = 0.96f * (1.0f - gradT) + 0.89f * gradT;
                    bgB = 0.98f * (1.0f - gradT) + 0.93f * gradT;
                } else {
                    float baseTopR = 0x2D / 255.0f, baseTopG = 0x30 / 255.0f, baseTopB = 0x3A / 255.0f;  // #2D303A
                    float baseBotR = 0x16 / 255.0f, baseBotG = 0x18 / 255.0f, baseBotB = 0x1F / 255.0f;  // #16181F
                    float baseR = baseTopR * (1.0f - gradT) + baseBotR * gradT;
                    float baseG = baseTopG * (1.0f - gradT) + baseBotG * gradT;
                    float baseB = baseTopB * (1.0f - gradT) + baseBotB * gradT;
                    bgR = baseR * 0.86f + avgR * 0.14f;
                    bgG = baseG * 0.86f + avgG * 0.14f;
                    bgB = baseB * 0.86f + avgB * 0.14f;
                    if (m_cfg.iconTheme == 1 && avgLum < 0.30f) {
                        float dx = (x - kCenter) / kHalf;
                        float dy = (y - kCenter) / kHalf;
                        float glow = 0.09f * std::exp(-(dx * dx + dy * dy) * 3.0f);
                        bgR += glow; bgG += glow; bgB += glow * 1.08f;
                    }
                }

                // Subtle 1px inner specular glass rim
                float rimA = rimBand * (useLightTile ? (0.45f * (1.0f - gradT) + 0.10f)
                                                     : (0.18f * (1.0f - gradT) + 0.06f));
                bgR = bgR * (1.0f - rimA) + rimA;
                bgG = bgG * (1.0f - rimA) + rimA;
                bgB = bgB * (1.0f - rimA) + rimA;

                // Subtle 4px downward shadow from foreground icon
                float shU = (x - fgLeft) / fgW;
                float shV = ((y - 4.0f) - fgTop) / fgH;
                if (shU >= 0.0f && shU <= 1.0f && shV >= 0.0f && shV <= 1.0f) {
                    float sB, sG, sR, sA;
                    sampleSrcFiltered(minX + shU * (bw - 1), minY + shV * (bh - 1),
                                      fgScaleX, fgScaleY, sB, sG, sR, sA);
                    float shDim = 1.0f - 0.24f * sA;
                    bgR *= shDim;
                    bgG *= shDim;
                    bgB *= shDim;
                }

                // Foreground icon composited in premultiplied space over opaque tile
                float fgB = 0.0f, fgG = 0.0f, fgR = 0.0f, fgA = 0.0f;
                float u = (x - fgLeft) / fgW;
                float v = (y - fgTop) / fgH;
                if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
                    sampleSrcFiltered(minX + u * (bw - 1), minY + v * (bh - 1),
                                      fgScaleX, fgScaleY, fgB, fgG, fgR, fgA);
                }

                outR = (fgR + bgR * (1.0f - fgA)) * maskA;
                outG = (fgG + bgG * (1.0f - fgA)) * maskA;
                outB = (fgB + bgB * (1.0f - fgA)) * maskA;
                outA = maskA;
            }

            drow[x * 4 + 0] = static_cast<uint8_t>(std::clamp(outB * 255.0f, 0.0f, 255.0f));
            drow[x * 4 + 1] = static_cast<uint8_t>(std::clamp(outG * 255.0f, 0.0f, 255.0f));
            drow[x * 4 + 2] = static_cast<uint8_t>(std::clamp(outR * 255.0f, 0.0f, 255.0f));
            drow[x * 4 + 3] = static_cast<uint8_t>(std::clamp(outA * 255.0f, 0.0f, 255.0f));
        }
    }

    ComPtr<ID2D1Bitmap> bmp;
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(m_gfx->d2dCtx->CreateBitmap(D2D1::SizeU(kOutSz, kOutSz), dst.data(), kOutSz * 4, &bp, &bmp))) {
        return nullptr;
    }
    return bmp.Detach();
}

ID2D1Bitmap* StandaloneDock::GetItemBitmap(const DockItem& item) {
    if (!m_gfx) return nullptr;
    const bool hasWindows = !item.windows.empty();
    auto it = m_gfx->iconCache.find(item.key);
    if (it != m_gfx->iconCache.end()) {
        if (!it->second.isFallback || !hasWindows || it->second.hadWindow) {
            return it->second.bmp.Get();
        }
    }
    int px = static_cast<int>(std::ceil(m_cfg.iconSize * m_cfg.magnification * m_dpiScale));
    px = std::clamp(px, 48, 128);
    int reqPx = m_cfg.squircleIcons ? 256 : px;
    bool isFallback = false;
    ComPtr<ID2D1Bitmap> bmp;

    if (m_cfg.macosIconPack) {
        std::wstring packPath;
        if (item.isRecycleBin) {
            SHQUERYRBINFO rbInfo{sizeof(rbInfo)};
            bool hasItems = SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbInfo)) && rbInfo.i64NumItems > 0;
            packPath = macui::FindPackIconFile(L"places", hasItems ? L"trash-full" : L"trash-empty");
        } else {
            std::wstring hint = !item.matchExe.empty() ? item.matchExe : item.target;
            std::wstring key = macui::ResolveAppIconKey(hint, item.name);
            if (!key.empty()) {
                packPath = macui::FindPackIconFileThemed(L"apps", key, m_cfg.iconTheme == 1);
            }
        }
        if (!packPath.empty()) {
            std::vector<uint8_t> bgra;
            int bw = 0, bh = 0;
            if (macui::LoadIconPackBgra(packPath, 256, false, 0, bgra, bw, bh)) {
                m_gfx->d2dCtx->CreateBitmap(
                    D2D1::SizeU(static_cast<UINT32>(bw), static_cast<UINT32>(bh)),
                    bgra.data(), static_cast<UINT32>(bw * 4),
                    D2D1::BitmapProperties(D2D1::PixelFormat(
                        DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                    &bmp);
            }
        }
    }

    if (!bmp && !item.aumid.empty()) {
        if (HBITMAP hBmp = ExtractUwpHbitmap(item.aumid, reqPx)) {
            bmp.Attach(CreateBitmapFromHbitmap(hBmp));
            DeleteObject(hBmp);
        }
    }
    if (!bmp) {
        HICON hIcon = ExtractItemHicon(item, px, &isFallback);
        if (hIcon) {
            bmp.Attach(CreateBitmapFromHicon(hIcon));
            DestroyIcon(hIcon);
        }
    }
    if (bmp) {
        m_gfx->iconCache[item.key] = {bmp, isFallback, hasWindows};
    }
    return bmp.Get();
}

HMONITOR StandaloneDock::TargetMonitor() const {
    POINT pt{};
    if (GetCursorPos(&pt)) {
        if (HMONITOR m = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)) {
            return m;
        }
    }
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void StandaloneDock::ApplyMonitorIconSize(HMONITOR mon) {
    int size = m_cfg.baseIconSize;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi) && mi.szDevice[0]) {
        std::wstring dev = mi.szDevice;
        size_t slash = dev.find_last_of(L"\\/");
        std::wstring id = slash == std::wstring::npos ? dev : dev.substr(slash + 1);
        if (!id.empty()) {
            std::wstring key = L"dock.iconSize." + id;
            int perScreen = WhShim_GetSettingInt(key.c_str(), 0);
            if (perScreen >= 24 && perScreen <= 64) {
                size = perScreen;
            }
        }
    }
    if (size != m_cfg.iconSize) {
        m_cfg.iconSize = size;
        // Keep the bitmap cache: icons are drawn scaled to iconSize, so
        // switching screens does not need to re-extract every icon.
    }
}

void StandaloneDock::ApplyMonitorFrameRate(HMONITOR mon) {
    HMONITOR target = mon ? mon : TargetMonitor();
    const int fps = WhShim_GetMonitorAnimFps(target);
    m_targetFps.store((fps == 0 || (fps >= 15 && fps <= 480)) ? fps : 60,
                      std::memory_order_release);
}

bool StandaloneDock::IsFullscreenOnMonitor(HMONITOR mon, bool ignoreMaximized) const {
    if ((!m_cfg.fullscreenGuard && !m_cfg.hideOverBorderlessFullscreen && !m_shellMode) || !mon) return false;
    if (IsIslandPanelOpen()) return false;

    HWND fg = GetForegroundWindow();
    if (fg) {
        WCHAR fgCls[64]{};
        if (GetClassNameW(fg, fgCls, ARRAYSIZE(fgCls))) {
            if (wcsncmp(fgCls, L"MacIslandDock_", 14) == 0 ||
                wcsncmp(fgCls, L"WindhawkMacIslandDock", 21) == 0) {
                return false;
            }
            if (IsWindowVisible(fg) && !IsIconic(fg) &&
                _wcsicmp(fgCls, L"RiotWindowClass") == 0) {
                if (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == mon) {
                    return true;
                }
                RECT fgRc{};
                if (GetWindowRect(fg, &fgRc) &&
                    (fgRc.right - fgRc.left) <= 64 && (fgRc.bottom - fgRc.top) <= 64 &&
                    mon == MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY)) {
                    return true;
                }
            }
        }
    }

    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return false;

    QUERY_USER_NOTIFICATION_STATE qns = QUNS_ACCEPTS_NOTIFICATIONS;
    const bool haveQns = SUCCEEDED(SHQueryUserNotificationState(&qns));
    const bool windowsBusy = haveQns && qns == QUNS_BUSY;
    if (m_cfg.fullscreenGuard && haveQns &&
        (qns == QUNS_RUNNING_D3D_FULL_SCREEN || qns == QUNS_PRESENTATION_MODE) &&
        fg && MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == mon) {
        return true;
    }

    auto isFullscreenCandidate = [&](HWND w) -> bool {
        if (!w || !IsWindowVisible(w) || IsIconic(w) || w == m_hwnd || w == m_tooltipHwnd) {
            return false;
        }
        for (HWND th : m_triggerHwnds) {
            if (w == th) return false;
        }
        WCHAR cls[64]{};
        GetClassNameW(w, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
            wcsncmp(cls, L"MacIslandDock_", 14) == 0 ||
            wcsncmp(cls, L"WindhawkMacIslandDock", 21) == 0) {
            return false;
        }
        if (MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != mon) return false;
        RECT wr{};
        if (!GetWindowRect(w, &wr)) return false;
        const LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE);
        const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
        const bool isBorderless = !hasCaption || (style & WS_POPUP) != 0;
        const int tol = isBorderless ? 2 : 0;
        const bool coversMonitor =
            wr.left <= mi.rcMonitor.left + tol && wr.top <= mi.rcMonitor.top + tol &&
            wr.right >= mi.rcMonitor.right - tol && wr.bottom >= mi.rcMonitor.bottom - tol;
        if (!coversMonitor) return false;
        if (windowsBusy && w == fg &&
            !(hasCaption && IsZoomed(w) && !EqualRect(&wr, &mi.rcMonitor))) {
            return true;
        }
        // Without a taskbar (Shell mode) a maximized window covers the whole monitor.
        if (IsZoomed(w) && (hasCaption || (style & WS_THICKFRAME))) {
            if (m_cfg.showOverMaximized || ignoreMaximized) return false;
            if (m_shellMode) return true;
        }
        if (isBorderless && !m_cfg.hideOverBorderlessFullscreen) return false;
        if (!isBorderless && !m_cfg.fullscreenGuard) return false;
        // Normal zoomed app with caption should not trigger borderless game guard
        if (hasCaption && IsZoomed(w)) {
            const bool coversStrictly =
                wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
                wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
            if (!coversStrictly) return false;
        }
        return true;
    };

    if (isFullscreenCandidate(fg)) return true;
    POINT mid{(mi.rcMonitor.left + mi.rcMonitor.right) / 2,
              (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2};
    HWND midWnd = WindowFromPoint(mid);
    if (midWnd) {
        midWnd = GetAncestor(midWnd, GA_ROOT);
        if (isFullscreenCandidate(midWnd)) return true;
    }
    return false;
}

void StandaloneDock::UpdateTriggerWindow() {
    for (HWND th : m_triggerHwnds) {
        if (th && IsWindow(th)) DestroyWindow(th);
    }
    m_triggerHwnds.clear();
    if (!m_cfg.autoHide) return;

    struct TrigCtx {
        HINSTANCE hInst;
        StandaloneDock* self;
        std::vector<HWND>* out;
    } ctx{GetModuleHandleW(nullptr), this, &m_triggerHwnds};

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hMon, HDC, LPRECT rc, LPARAM lp) -> BOOL {
            if (!rc) return TRUE;
            auto* c = reinterpret_cast<TrigCtx*>(lp);
            UINT dx = 96, dy = 96;
            if (FAILED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dx, &dy))) {
                dx = 96;
            }
            int trigH = std::max(2, static_cast<int>(std::round(2.0f * (dx / 96.0f))));
            int w = rc->right - rc->left;
            if (w <= 0) return TRUE;
            HWND th = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                L"MacIslandDock_Trigger", L"", WS_POPUP,
                rc->left, rc->bottom - trigH, w, trigH,
                nullptr, nullptr, c->hInst, c->self);
            if (th) {
                SetLayeredWindowAttributes(th, 0, 1, LWA_ALPHA);
                const bool hideInit = c->self->IsFullscreenOnMonitor(hMon, true);
                SetWindowPos(th, HWND_TOPMOST, rc->left, rc->bottom - trigH, w, trigH,
                             SWP_NOACTIVATE | (hideInit ? 0 : SWP_SHOWWINDOW));
                c->out->push_back(th);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
}

bool StandaloneDock::GetIconScreenRectForHwnd(HWND target, RECT* outRect) const {
    if (!target || !outRect || !m_hwnd) return false;
    std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
    if (m_items.empty()) return false;
    int matchIdx = -1;
    for (size_t i = 0; i < m_items.size(); i++) {
        for (HWND w : m_items[i].windows) {
            if (w == target) {
                matchIdx = static_cast<int>(i);
                break;
            }
        }
        if (matchIdx >= 0) break;
    }
    if (matchIdx < 0) {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        const std::wstring exeName = ToLower(FileNameFromPath(GetProcessExePath(pid)));
        if (!exeName.empty()) {
            for (size_t i = 0; i < m_items.size(); i++) {
                const auto& item = m_items[i];
                if (item.isStartButton || item.isRecycleBin) continue;
                if (exeName == L"macfinder.exe" &&
                    (item.key == L"__sys_finder__" ||
                     ToLower(FileNameFromPath(item.target)) == L"explorer.exe" ||
                     ToLower(item.matchExe) == L"macfinder.exe")) {
                    matchIdx = static_cast<int>(i);
                    break;
                }
                if (exeName == L"macactivitymonitor.exe" &&
                    (item.key == L"__sys_taskmgr__" ||
                     ToLower(item.matchExe) == L"macactivitymonitor.exe")) {
                    matchIdx = static_cast<int>(i);
                    break;
                }
                const std::wstring itemExe = ToLower(FileNameFromPath(item.target));
                const std::wstring itemMatch = ToLower(item.matchExe);
                if ((!itemExe.empty() && itemExe == exeName) ||
                    (!itemMatch.empty() && itemMatch == exeName)) {
                    matchIdx = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    if (matchIdx < 0) return false;
    const auto& item = m_items[matchIdx];
    HMONITOR winMon = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    if (item.centerX > 1.0f && m_winWidth > 0 && (!winMon || winMon == m_monitor)) {
        const float sz = item.drawSize > 1.0f ? item.drawSize : static_cast<float>(m_cfg.iconSize);
        const float dipCx = item.centerX + item.slideOffsetX;
        const float dipCy = (m_pillTop + m_pillBottom) * 0.5f;
        const int pxL = m_winX + static_cast<int>(std::lround((dipCx - sz * 0.5f) * m_dpiScale));
        const int pxT = m_winY + static_cast<int>(std::lround((dipCy - sz * 0.5f) * m_dpiScale));
        const int pxR = m_winX + static_cast<int>(std::lround((dipCx + sz * 0.5f) * m_dpiScale));
        const int pxB = m_winY + static_cast<int>(std::lround((dipCy + sz * 0.5f) * m_dpiScale));
        *outRect = {pxL, pxT, pxR, pxB};
        return (pxR > pxL && pxB > pxT);
    }

    // Cross-monitor or pre-layout fallback: compute exact unscaled centered Dock icon slot on winMon
    MONITORINFO mi{sizeof(mi)};
    if (!winMon || !GetMonitorInfoW(winMon, &mi)) return false;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(winMon, MDT_EFFECTIVE_DPI, &dx, &dy)) || dx == 0) {
        dx = 96;
    }
    const float monScale = static_cast<float>(dx) / 96.0f;
    const float padX = 12.0f;
    const float padY = 8.0f;
    const float sepWidth = 14.0f;
    const float iconSz = static_cast<float>(m_cfg.iconSize);

    bool hasPinned = false, hasUnpinned = false;
    for (const auto& it : m_items) {
        if (it.isPinned) hasPinned = true; else hasUnpinned = true;
    }
    const bool drawSep = m_cfg.separator && hasPinned && hasUnpinned;

    float contentW = padX * 2.0f;
    float matchCenterOffset = padX + iconSz * 0.5f;
    bool placedSep = false;
    for (size_t i = 0; i < m_items.size(); i++) {
        if (drawSep && !placedSep && !m_items[i].isPinned) {
            contentW += sepWidth;
            placedSep = true;
        }
        if (static_cast<int>(i) == matchIdx) {
            matchCenterOffset = contentW - padX + iconSz * 0.5f;
        }
        contentW += iconSz;
        if (i + 1 < m_items.size()) {
            contentW += m_cfg.iconGap;
        }
    }
    const float pillW = std::max(80.0f, contentW);
    const float pillH = iconSz + padY * 2.0f + 4.0f;
    const float monCenterX = (mi.rcMonitor.left + mi.rcMonitor.right) * 0.5f;
    const float cxPx = monCenterX + (matchCenterOffset - pillW * 0.5f) * monScale;
    const float cyPx = mi.rcMonitor.bottom - (m_cfg.bottomGap + pillH * 0.5f) * monScale;
    const float halfPx = iconSz * 0.5f * monScale;
    const int pxL = static_cast<int>(std::lround(cxPx - halfPx));
    const int pxT = static_cast<int>(std::lround(cyPx - halfPx));
    const int pxR = static_cast<int>(std::lround(cxPx + halfPx));
    const int pxB = static_cast<int>(std::lround(cyPx + halfPx));
    *outRect = {pxL, pxT, pxR, pxB};
    return (pxR > pxL && pxB > pxT);
}

void StandaloneDock::OnStartKeyPressed() {
    if (!m_hwnd) return;
    if (IsIslandPanelOpen()) {
        // Launcher is currently open and about to toggle closed
        m_startSummonUntil = 0.0;
        if (m_cfg.autoHide && !m_mouseInside && !m_menuOpen && !m_dragging) {
            KillTimer(m_hwnd, kHideDelayTimerId);
            KillTimer(m_hwnd, kTriggerHidePollId);
            m_dockTargetVisible = false;
            StartAnimTimer();
        }
        return;
    }
    // Launcher is about to open: force-show Dock over fullscreen games and hold while panel stays open
    m_startSummonUntil = QpcSeconds() + 1.2;
    ShowDock(true);
}

void StandaloneDock::ShowDock(bool bypassFullscreen) {
    HMONITOR prevMon = m_monitor;
    HMONITOR targetMon = TargetMonitor();
    if (!bypassFullscreen && IsFullscreenOnMonitor(targetMon)) {
        return;
    }
    KillTimer(m_hwnd, kHideDelayTimerId);
    const bool monitorChanged = targetMon != prevMon;
    m_monitor = targetMon;
    if (monitorChanged) {
        ApplyMonitorIconSize(m_monitor);
        ApplyMonitorFrameRate(m_monitor);
    }
    RefreshDxgiOutput();

    const bool wasVisible = m_dockVisible;
    const bool freshShow = !wasVisible || monitorChanged;
    if (monitorChanged && wasVisible) {
        // Never move a live window from one monitor to another: hide it at
        // once, then slide it in cleanly on the new monitor.
        m_dockVisible = false;
        m_dockTargetVisible = false;
        m_showT = 0.0f;
        HideTooltip();
        HideWinPreview();
        ShowWindow(m_hwnd, SW_HIDE);
    }
    if (freshShow) {
        if (m_dirtyLayout) {
            RebuildItems();
            m_dirtyLayout = false;
        }
        m_showT = 0.04f;
        m_mouseInside = false;
        m_hoverIdx = -1;
        m_mouseX = -10000.0f;
        m_dockTargetVisible = true;
        m_dockVisible = true;
        // Size and place the window while it is hidden, seed hover state for
        // frame 1, render directly to DirectComposition, and show immediately
        // without blocking on DwmFlush().
        ResizeWindowEnvelope();
        POINT curPt{};
        if (GetCursorPos(&curPt)) {
            int localX = curPt.x - m_winX;
            int localY = curPt.y - m_winY;
            float dipX = localX / m_dpiScale;
            if (dipX >= m_pillLeft - 14.0f && dipX <= m_pillRight + 14.0f) {
                m_mouseX = dipX;
                m_hoverIdx = HitTestItem(localX, std::clamp(localY, 0, std::max(0, m_winHeight - 4)));
            }
        }
        Render();
        ShowWindow(m_hwnd, SW_SHOWNA);
        if (m_cfg.backdropMode >= 1 && m_cfg.background) {
            m_hgTheme = macui::LoadGradientTheme();
            if (m_hyperGlass.Attach(m_hwnd, true)) {
                m_lastHgPillPx = {};
                m_hyperGlass.SetCare(hyperglass::GlassCare::Front);
                m_hyperGlass.UpdateBounds();
            }
        }
    } else {
        m_dockTargetVisible = true;
        if (m_dirtyLayout) {
            RebuildItems();
            m_dirtyLayout = false;
            ResizeWindowEnvelope();
        }
    }
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    StartAnimTimer();
    if (m_cfg.autoHide) {
        SetTimer(m_hwnd, kTriggerHidePollId, 180, nullptr);
    }
}

void StandaloneDock::SyncTriggerVisibility() {
    for (HWND th : m_triggerHwnds) {
        if (!th || !IsWindow(th)) continue;
        HMONITOR trigMon = MonitorFromWindow(th, MONITOR_DEFAULTTONEAREST);
        const bool fs = IsFullscreenOnMonitor(trigMon, true);
        if (fs && IsWindowVisible(th)) {
            ShowWindow(th, SW_HIDE);
        } else if (!fs && !IsWindowVisible(th) && m_cfg.autoHide) {
            ShowWindow(th, SW_SHOWNA);
        }
    }
}

void StandaloneDock::HideDockImmediatelyForFullscreen() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kTriggerHidePollId);
        KillTimer(m_hwnd, kHideDelayTimerId);
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
    }
    m_dockVisible = false;
    m_dockTargetVisible = false;
    m_showT = 0.0f;
    m_mouseInside = false;
    m_hoverIdx = -1;
    m_mouseX = -10000.0f;
    m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    HideTooltip();
    HideWinPreview();
    ScheduleSharedShellGpuTrim(5000);
}

// Keep Band-12 triggers, Dock, Tooltip, and HyperGlass WGC off fullscreen monitors.
void StandaloneDock::PollFullscreen() {
    SyncTriggerVisibility();
    if (m_dragging || m_menuOpen || !m_hwnd) return;
    const bool fsNow = (QpcSeconds() >= m_startSummonUntil) &&
                       IsFullscreenOnMonitor(m_monitor, !m_shellMode);
    if (m_cfg.autoHide) {
        if (fsNow) {
            if (m_dockVisible || m_dockTargetVisible || IsWindowVisible(m_hwnd)) {
                HideDockImmediatelyForFullscreen();
            } else {
                m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
            }
        }
        return;
    }
    if (fsNow) {
        if (m_dockVisible || m_dockTargetVisible || IsWindowVisible(m_hwnd)) {
            HideDockImmediatelyForFullscreen();
        }
    } else if (!m_dockVisible) {
        ShowDock(true);
    }
}

void StandaloneDock::UpdateFullscreenPoll() {
    if (!m_hwnd) return;
    SetTimer(m_hwnd, kFullscreenPollId, 500, nullptr);
}

void StandaloneDock::ScheduleHide() {
    if (!m_cfg.autoHide || m_menuOpen || m_dragging) return;
    SetTimer(m_hwnd, kHideDelayTimerId, static_cast<UINT>(m_cfg.hideDelayMs), nullptr);
}

void StandaloneDock::StartAnimTimer() {
    if (m_hwnd) {
        if (!m_animating.exchange(true, std::memory_order_acq_rel)) {
            m_lastTick = QpcSeconds();
            if (m_animWakeEvent) {
                SetEvent(m_animWakeEvent);
            }
        }
    }
}

void StandaloneDock::StopAnimTimer() {
    m_animating.store(false, std::memory_order_release);
    if (m_animWakeEvent) {
        ResetEvent(m_animWakeEvent);
    }
    m_framePending.store(false, std::memory_order_release);
}

void StandaloneDock::StepAnimation() {
    double now = QpcSeconds();
    float dt = static_cast<float>(std::clamp(now - m_lastTick, 0.0005, 0.05));
    m_lastTick = now;

    bool stillMoving = false;

    float targetShow = m_dockTargetVisible ? 1.0f : 0.0f;
    if (std::fabs(m_showT - targetShow) > 0.002f) {
        float dur = std::max(0.05f, (m_dockTargetVisible ? m_cfg.showDurationMs : m_cfg.hideDurationMs) / 1000.0f);
        float step = dt / dur;
        m_showT = m_dockTargetVisible ? std::min(1.0f, m_showT + step) : std::max(0.0f, m_showT - step);
        stillMoving = true;
    } else {
        m_showT = targetShow;
        if (!m_dockTargetVisible && m_dockVisible) {
            m_dockVisible = false;
            KillTimer(m_hwnd, kTriggerHidePollId);
            m_hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
            ShowWindow(m_hwnd, SW_HIDE);
            ScheduleSharedShellGpuTrim(5000);
            HideTooltip();
            HideWinPreview();
        }
    }

    // Frame-rate independent exponential smoothing for 180 Hz+ displays
    const float alpha = 1.0f - std::exp(-24.0f * dt);
    const float slideDecay = std::exp(-20.0f * dt);
    for (size_t i = 0; i < m_items.size(); i++) {
        auto& item = m_items[i];
        float targetScale = 1.0f;
        if (m_dragging) {
            if (static_cast<int>(i) == m_dragItemIdx) {
                targetScale = std::max(1.12f, m_cfg.magnification * 0.92f);
            }
        } else if (m_hoverIdx >= 0 && m_cfg.magnification > 1.01f && item.centerX > 0.0f) {
            float dist = std::fabs(m_mouseX - item.centerX);
            float range = m_cfg.magnificationRange;
            if (dist < range) {
                float u = 0.5f * (1.0f + std::cos(3.14159265f * dist / range));
                targetScale = 1.0f + (m_cfg.magnification - 1.0f) * u;
            }
        }
        item.targetScale = targetScale;
        float diff = item.targetScale - item.currentScale;
        if (std::fabs(diff) > 0.0015f) {
            item.currentScale += diff * alpha;
            stillMoving = true;
        } else {
            item.currentScale = item.targetScale;
        }
        if (std::fabs(item.slideOffsetX) > 0.25f) {
            item.slideOffsetX *= slideDecay;
            stillMoving = true;
        } else {
            item.slideOffsetX = 0.0f;
        }
        if (item.bounceStart >= 0.0) {
            if (now - item.bounceStart < 0.75) {
                stillMoving = true;
            } else {
                item.bounceStart = -1.0;
            }
        }
    }

    LayoutItemsInWindow();
    Render();
    if (!stillMoving) {
        StopAnimTimer();
    }
}

void StandaloneDock::ResizeWindowEnvelope() {
    if (!m_hwnd) return;
    HMONITOR mon = m_monitor ? m_monitor : TargetMonitor();
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;

    UINT dpi = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dy)) || dpi == 0) {
        dpi = GetDpiForWindow(m_hwnd);
    }
    const float oldScale = m_dpiScale;
    m_dpiScale = dpi ? dpi / 96.0f : 1.0f;
    // Without squircles, icons are extracted at the exact pixel size: get sharp ones when it grows.
    if (m_gfx && m_dpiScale > oldScale && !m_cfg.squircleIcons) m_gfx->iconCache.clear();

    const float padX = 12.0f;
    const float padY = 8.0f;
    const float sepWidth = 14.0f;
    const float maxScale = std::max(1.0f, m_cfg.magnification);
    const float extraHeadroom = m_cfg.iconSize * (maxScale - 1.0f) + 20.0f;

    bool hasUnpinned = false, hasPinned = false;
    for (const auto& it : m_items) {
        if (it.isPinned) hasPinned = true; else hasUnpinned = true;
    }
    bool drawSep = m_cfg.separator && hasPinned && hasUnpinned;

    // Worst-case horizontal envelope with magnification so we never ResizeBuffers during hover
    float unscaledW = padX * 2.0f + (drawSep ? sepWidth : 0.0f);
    for (size_t i = 0; i < m_items.size(); i++) {
        unscaledW += m_cfg.iconSize;
        if (i + 1 < m_items.size()) unscaledW += m_cfg.iconGap;
    }
    float extraMagW = std::max(0.0f, m_cfg.iconSize * (maxScale - 1.0f)) * 3.5f;
    float pillH = m_cfg.iconSize + padY * 2.0f + 4.0f;
    float marginSide = 36.0f;

    int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    float dipW = std::min(unscaledW + extraMagW + marginSide * 2.0f, monW / m_dpiScale);
    float dipH = std::ceil(pillH + extraHeadroom + m_cfg.bottomGap + 6.0f);

    int pxW = std::min(monW, static_cast<int>(std::ceil(dipW * m_dpiScale)));
    int pxH = static_cast<int>(std::ceil(dipH * m_dpiScale));
    int x = mi.rcMonitor.left + (monW - pxW) / 2;
    int y = mi.rcMonitor.bottom - pxH;

    if (pxW != m_winWidth || pxH != m_winHeight || x != m_winX || y != m_winY) {
        m_winWidth = pxW;
        m_winHeight = pxH;
        m_winX = x;
        m_winY = y;
        SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE);
    }
    EnsureSwapChain(m_winWidth, m_winHeight);
    LayoutItemsInWindow();
}

void StandaloneDock::LayoutItemsInWindow() {
    if (!m_hwnd || m_winWidth <= 0) return;

    const float padX = 12.0f;
    const float padY = 8.0f;
    const float sepWidth = 14.0f;

    bool hasUnpinned = false, hasPinned = false;
    for (const auto& it : m_items) {
        if (it.isPinned) hasPinned = true; else hasUnpinned = true;
    }
    bool drawSep = m_cfg.separator && hasPinned && hasUnpinned;

    float contentW = padX * 2.0f;
    bool placedSep = false;
    for (size_t i = 0; i < m_items.size(); i++) {
        if (drawSep && !placedSep && !m_items[i].isPinned) {
            contentW += sepWidth;
            placedSep = true;
        }
        float sz = m_cfg.iconSize * m_items[i].currentScale;
        m_items[i].drawSize = sz;
        contentW += sz;
        if (i + 1 < m_items.size()) {
            contentW += m_cfg.iconGap;
        }
    }

    float pillW = std::max(80.0f, contentW);
    float pillH = m_cfg.iconSize + padY * 2.0f + 4.0f;
    m_baseWidth = static_cast<int>(std::round(pillW));
    m_baseHeight = static_cast<int>(std::round(pillH));

    float dipW = m_winWidth / m_dpiScale;
    float dipH = m_winHeight / m_dpiScale;
    m_pillLeft = (dipW - m_baseWidth) * 0.5f;
    m_pillRight = m_pillLeft + m_baseWidth;
    m_pillBottom = dipH - m_cfg.bottomGap;
    m_pillTop = m_pillBottom - m_baseHeight;

    float curX = m_pillLeft + padX;
    placedSep = false;
    for (size_t i = 0; i < m_items.size(); i++) {
        if (drawSep && !placedSep && !m_items[i].isPinned) {
            curX += sepWidth;
            placedSep = true;
        }
        float sz = m_items[i].drawSize;
        m_items[i].centerX = curX + sz * 0.5f;
        curX += sz + m_cfg.iconGap;
    }
}

void StandaloneDock::UpdateGeometryAndRender(bool forceResize) {
    if (!m_hwnd) return;
    if (forceResize || m_winWidth <= 0) {
        ResizeWindowEnvelope();
    } else {
        LayoutItemsInWindow();
    }
    Render();
}

void StandaloneDock::Render() {
    if (!m_dockVisible || !m_gfx || m_winWidth <= 0 || m_winHeight <= 0) return;
    if (!EnsureSwapChain(m_winWidth, m_winHeight)) return;

    auto* ctx = m_gfx->d2dCtx.Get();
    ctx->SetTarget(m_gfx->targetBitmap.Get());
    ctx->SetDpi(96.0f * m_dpiScale, 96.0f * m_dpiScale);
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(0, 0, 0, 0));

    float dipW = m_winWidth / m_dpiScale;
    float dipH = m_winHeight / m_dpiScale;

    // Snappy ease-out cubic for auto-hide slide (3x initial slope, no dead zone)
    float invShow = 1.0f - std::clamp(m_showT, 0.0f, 1.0f);
    float eased = 1.0f - invShow * invShow * invShow;
    float slideOffsetY = (1.0f - eased) * (m_baseHeight + m_cfg.bottomGap + 12.0f);

    float pillLeft = (dipW - m_baseWidth) * 0.5f;
    float pillBottom = dipH - m_cfg.bottomGap + slideOffsetY;
    float pillTop = pillBottom - m_baseHeight;
    float pillRight = pillLeft + m_baseWidth;

    if (m_cfg.background && eased > 0.01f) {
        float cr = std::min(static_cast<float>(m_cfg.cornerRadius), m_baseHeight * 0.5f);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(pillLeft, pillTop, pillRight, pillBottom), cr, cr);

        const bool usingHg = (m_cfg.backdropMode >= 1 && m_hyperGlass.IsAttached());
        if (usingHg) {
            D2D1_RECT_F pillPx{
                pillLeft * m_dpiScale,
                pillTop * m_dpiScale,
                pillRight * m_dpiScale,
                pillBottom * m_dpiScale,
            };
            if (std::fabs(pillPx.left - m_lastHgPillPx.left) > 0.5f ||
                std::fabs(pillPx.top - m_lastHgPillPx.top) > 0.5f ||
                std::fabs(pillPx.right - m_lastHgPillPx.right) > 0.5f ||
                std::fabs(pillPx.bottom - m_lastHgPillPx.bottom) > 0.5f) {
                m_lastHgPillPx = pillPx;
                hyperglass::HyperGlassParams hp{};
                hp.frost = m_hgTheme.hgFrost;
                hp.refraction = m_hgTheme.hgRefraction;
                hp.tint = m_hgTheme.hgTint;
                hp.saturation = m_hgTheme.hgSaturation;
                if (m_cfg.backdropMode == 2) {
                    hyperglass::ApplyUltraGlassTuning(hp, m_hgTheme);
                }
                hp.freezeUnfocused = false;
                hp.cornerRadiusPx = cr * m_dpiScale;
                hp.useClipRect = true;
                hp.clipRectPx = pillPx;
                m_hyperGlass.SetParams(hp);
            }
        }

        if (m_gfx->bgBrush) {
            const bool hgReady = usingHg && m_hyperGlass.IsReady();
            const float bgAlpha = hgReady
                ? ((m_cfg.backdropMode == 2 ? (0.14f * m_hgTheme.UltraScrimScale()) : 0.10f) * eased)
                : (m_cfg.backgroundOpacity * eased);
            m_gfx->bgBrush->SetColor(D2D1::ColorF(0.11f, 0.12f, 0.14f, bgAlpha));
            ctx->FillRoundedRectangle(rr, m_gfx->bgBrush.Get());
        }
        if (m_gfx->borderBrush) {
            m_gfx->borderBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * eased));
            ctx->DrawRoundedRectangle(rr, m_gfx->borderBrush.Get(), 1.0f);
        }
    }

    // Separator & icons
    bool hasPinned = false, hasUnpinned = false;
    for (const auto& it : m_items) {
        if (it.isPinned) hasPinned = true; else hasUnpinned = true;
    }
    bool drawSep = m_cfg.separator && hasPinned && hasUnpinned;
    bool sepDrawn = false;

    double now = QpcSeconds();
    if (m_gfx->dotBrush) m_gfx->dotBrush->SetColor(D2D1::ColorF(0.95f, 0.96f, 0.98f, 0.92f * eased));
    if (m_gfx->sepBrush) m_gfx->sepBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f * eased));

    auto drawItem = [&](size_t idx, bool isDraggedOverlay) {
        const auto& item = m_items[idx];
        float bounceOffset = 0.0f;
        if (item.bounceStart >= 0.0) {
            double bt = now - item.bounceStart;
            if (bt >= 0.0 && bt < 0.75) {
                bounceOffset = -14.0f * static_cast<float>(std::fabs(std::sin(bt * 3.14159265 / 0.375)) * (1.0 - bt / 0.75));
            }
        }

        float sz = item.drawSize;
        float cxItem = item.centerX + item.slideOffsetX;
        float liftY = 0.0f;
        if (isDraggedOverlay) {
            float minCx = pillLeft + 12.0f + sz * 0.5f;
            float maxCx = pillRight - 12.0f - sz * 0.5f;
            if (minCx > maxCx) minCx = maxCx = (pillLeft + pillRight) * 0.5f;
            cxItem = std::clamp(m_dragCursorDipX + m_dragGrabOffsetX, minCx, maxCx);
            liftY = -6.0f;
        }

        float iconLeft = cxItem - sz * 0.5f;
        float iconBottom = pillBottom - 10.0f + bounceOffset + liftY;
        float iconTop = iconBottom - sz;
        D2D1_RECT_F iconRect = D2D1::RectF(iconLeft, iconTop, iconLeft + sz, iconBottom);

        if (isDraggedOverlay) {
            D2D1_ROUNDED_RECT hiRr = D2D1::RoundedRect(
                D2D1::RectF(iconLeft - 4.0f, iconTop - 4.0f, iconLeft + sz + 4.0f, iconBottom + 4.0f),
                10.0f, 10.0f);
            if (m_gfx->bgBrush) {
                m_gfx->bgBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * eased));
                ctx->FillRoundedRectangle(hiRr, m_gfx->bgBrush.Get());
            }
            if (m_gfx->borderBrush) {
                m_gfx->borderBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f * eased));
                ctx->DrawRoundedRectangle(hiRr, m_gfx->borderBrush.Get(), 1.0f);
            }
        }

        if (item.isStartButton) {
            // Draw crisp macOS-style 9-dot Launchpad / Start icon
            if (m_cfg.squircleIcons) {
                float pad = sz * 0.04f;
                D2D1_ROUNDED_RECT sq = D2D1::RoundedRect(
                    D2D1::RectF(iconRect.left + pad, iconRect.top + pad,
                                iconRect.right - pad, iconRect.bottom - pad),
                    sz * 0.225f, sz * 0.225f);
                if (m_gfx->bgBrush) {
                    m_gfx->bgBrush->SetColor(D2D1::ColorF(0.145f, 0.165f, 0.212f, eased));
                    ctx->FillRoundedRectangle(sq, m_gfx->bgBrush.Get());
                }
                if (m_gfx->borderBrush) {
                    m_gfx->borderBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * eased));
                    ctx->DrawRoundedRectangle(sq, m_gfx->borderBrush.Get(), 1.0f);
                }
            }
            float dotScale = m_cfg.squircleIcons ? 0.86f : 1.0f;
            float cx = (iconRect.left + iconRect.right) * 0.5f;
            float cy = (iconRect.top + iconRect.bottom) * 0.5f;
            float tile = sz * 0.16f * dotScale;
            float step = sz * 0.25f * dotScale;
            const D2D1_COLOR_F colors[3][3] = {
                {D2D1::ColorF(0.35f, 0.78f, 1.0f, eased), D2D1::ColorF(0.45f, 0.65f, 1.0f, eased), D2D1::ColorF(0.70f, 0.50f, 1.0f, eased)},
                {D2D1::ColorF(0.30f, 0.88f, 0.72f, eased), D2D1::ColorF(0.98f, 0.84f, 0.35f, eased), D2D1::ColorF(1.0f, 0.48f, 0.52f, eased)},
                {D2D1::ColorF(0.55f, 0.90f, 0.45f, eased), D2D1::ColorF(1.0f, 0.68f, 0.28f, eased), D2D1::ColorF(0.95f, 0.38f, 0.75f, eased)},
            };
            if (m_gfx->tileBrush) {
                for (int r = -1; r <= 1; r++) {
                    for (int c = -1; c <= 1; c++) {
                        m_gfx->tileBrush->SetColor(colors[r + 1][c + 1]);
                        float tx = cx + c * step - tile * 0.5f;
                        float ty = cy + r * step - tile * 0.5f;
                        ctx->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tile, ty + tile),
                                              tile * 0.32f, tile * 0.32f),
                            m_gfx->tileBrush.Get());
                    }
                }
            }
        } else if (ID2D1Bitmap* bmp = GetItemBitmap(item)) {
            ctx->DrawBitmap(bmp, iconRect, eased, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }

        if (m_cfg.dotIndicator && item.isActive && m_gfx->dotBrush && !isDraggedOverlay) {
            const int totalWin = static_cast<int>(item.windows.size());
            const int dotCount = std::clamp(totalWin, 1, 4);
            const float dotY = pillBottom - 4.5f;
            if (dotCount <= 1) {
                const bool isMin = (totalWin >= 1 && IsWindow(item.windows[0]) && IsIconic(item.windows[0]) != FALSE);
                m_gfx->dotBrush->SetColor(isMin
                    ? D2D1::ColorF(0.62f, 0.80f, 1.0f, 0.84f * eased)
                    : D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.94f * eased));
                ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cxItem, dotY), 2.1f, 2.1f), m_gfx->dotBrush.Get());
            } else {
                const float spacing = 6.2f;
                const float startX = cxItem - (dotCount - 1) * (spacing * 0.5f);
                for (int d = 0; d < dotCount; d++) {
                    const bool isMin = (d < totalWin && IsWindow(item.windows[d]) && IsIconic(item.windows[d]) != FALSE);
                    m_gfx->dotBrush->SetColor(isMin
                        ? D2D1::ColorF(0.62f, 0.80f, 1.0f, 0.82f * eased)
                        : D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.94f * eased));
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(startX + d * spacing, dotY), 1.95f, 1.95f), m_gfx->dotBrush.Get());
                }
            }
        }
    };

    for (size_t i = 0; i < m_items.size(); i++) {
        const auto& item = m_items[i];
        if (drawSep && !sepDrawn && !item.isPinned && m_gfx->sepBrush) {
            float sx = item.centerX - item.drawSize * 0.5f - 7.0f;
            ctx->DrawLine(D2D1::Point2F(sx, pillTop + 10.0f),
                          D2D1::Point2F(sx, pillBottom - 10.0f), m_gfx->sepBrush.Get(), 1.0f);
            sepDrawn = true;
        }
        if (m_dragging && static_cast<int>(i) == m_dragItemIdx) {
            continue;
        }
        drawItem(i, false);
    }
    if (m_dragging && m_dragItemIdx >= 0 && m_dragItemIdx < static_cast<int>(m_items.size())) {
        drawItem(static_cast<size_t>(m_dragItemIdx), true);
    }

    HRESULT hr = ctx->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
        ResetSharedShellGpu();
        InitDeviceResources();
        return;
    }
    if (SUCCEEDED(hr)) {
        m_gfx->swapChain->Present(0, 0);
        m_gfx->dcompDevice->Commit();
    }
}

void StandaloneDock::RenderTooltip() {
    if (!m_tooltipHwnd || m_hoverIdx < 0 || m_hoverIdx >= static_cast<int>(m_items.size()) || !m_dockVisible) {
        HideTooltip();
        return;
    }
    if (m_tooltipIdx == m_hoverIdx && IsWindowVisible(m_tooltipHwnd)) {
        return;
    }
    m_tooltipIdx = m_hoverIdx;
    const auto& item = m_items[m_hoverIdx];
    std::wstring label = item.name;
    if (label.empty()) {
        HideTooltip();
        return;
    }

    if (!m_gfx || !m_gfx->dwrite) return;
    if (!m_gfx->tooltipFmt) {
        m_gfx->dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        12.5f, L"", &m_gfx->tooltipFmt);
        if (!m_gfx->tooltipFmt) return;
        m_gfx->tooltipFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_gfx->tooltipFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    ComPtr<IDWriteTextLayout> layout;
    m_gfx->dwrite->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()),
                                    m_gfx->tooltipFmt.Get(), 300.0f, 30.0f, &layout);
    DWRITE_TEXT_METRICS tm{};
    if (layout) layout->GetMetrics(&tm);

    int dipW = std::clamp(static_cast<int>(std::ceil(tm.width + 22.0f)), 48, 280);
    int dipH = 26;
    int pxW = static_cast<int>(std::ceil(dipW * m_dpiScale));
    int pxH = static_cast<int>(std::ceil(dipH * m_dpiScale));

    if (!m_gfx->tooltipMemDc) {
        HDC screen = GetDC(nullptr);
        m_gfx->tooltipMemDc = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!m_gfx->tooltipMemDc) return;
    }

    const int64_t needArea = static_cast<int64_t>(pxW) * pxH;
    const int64_t haveArea = static_cast<int64_t>(m_gfx->tooltipBmpW) * m_gfx->tooltipBmpH;
    const bool needAlloc = !m_gfx->tooltipBmp || pxW > m_gfx->tooltipBmpW || pxH > m_gfx->tooltipBmpH ||
                           (haveArea > needArea * 4 && haveArea > 128 * 128);
    if (needAlloc) {
        if (m_gfx->tooltipOldBmp) {
            SelectObject(m_gfx->tooltipMemDc, m_gfx->tooltipOldBmp);
            m_gfx->tooltipOldBmp = nullptr;
        }
        if (m_gfx->tooltipBmp) {
            DeleteObject(m_gfx->tooltipBmp);
            m_gfx->tooltipBmp = nullptr;
        }
        const int allocW = std::max(pxW, 128);
        const int allocH = std::max(pxH, 64);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = allocW;
        bmi.bmiHeader.biHeight = -allocH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC screen = GetDC(nullptr);
        m_gfx->tooltipBmp = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (!m_gfx->tooltipBmp) {
            m_gfx->tooltipBmpW = 0;
            m_gfx->tooltipBmpH = 0;
            return;
        }
        m_gfx->tooltipOldBmp = SelectObject(m_gfx->tooltipMemDc, m_gfx->tooltipBmp);
        m_gfx->tooltipBmpW = allocW;
        m_gfx->tooltipBmpH = allocH;
    }

    if (!m_gfx->tooltipDcRt || m_gfx->tooltipDpi != m_dpiScale) {
        m_gfx->tooltipTxtBrush.Reset();
        m_gfx->tooltipBrdBrush.Reset();
        m_gfx->tooltipBgBrush.Reset();
        m_gfx->tooltipDcRt.Reset();
        D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f * m_dpiScale, 96.0f * m_dpiScale);
        if (FAILED(m_gfx->d2dFactory->CreateDCRenderTarget(&rtp, &m_gfx->tooltipDcRt)) || !m_gfx->tooltipDcRt) {
            m_gfx->tooltipDpi = 0.0f;
            return;
        }
        m_gfx->tooltipDcRt->CreateSolidColorBrush(D2D1::ColorF(0.12f, 0.13f, 0.15f, 0.88f), &m_gfx->tooltipBgBrush);
        m_gfx->tooltipDcRt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.16f), &m_gfx->tooltipBrdBrush);
        m_gfx->tooltipDcRt->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.97f, 0.99f, 1.0f), &m_gfx->tooltipTxtBrush);
        m_gfx->tooltipDpi = m_dpiScale;
    }

    RECT rc{0, 0, pxW, pxH};
    if (SUCCEEDED(m_gfx->tooltipDcRt->BindDC(m_gfx->tooltipMemDc, &rc))) {
        m_gfx->tooltipDcRt->BeginDraw();
        m_gfx->tooltipDcRt->Clear(D2D1::ColorF(0, 0, 0, 0));
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(0.5f, 0.5f, dipW - 0.5f, dipH - 0.5f), 8.0f, 8.0f);
        if (m_gfx->tooltipBgBrush) m_gfx->tooltipDcRt->FillRoundedRectangle(rr, m_gfx->tooltipBgBrush.Get());
        if (m_gfx->tooltipBrdBrush) m_gfx->tooltipDcRt->DrawRoundedRectangle(rr, m_gfx->tooltipBrdBrush.Get(), 1.0f);
        if (m_gfx->tooltipTxtBrush) {
            m_gfx->tooltipDcRt->DrawText(label.c_str(), static_cast<UINT32>(label.size()),
                                         m_gfx->tooltipFmt.Get(),
                                         D2D1::RectF(4, 0, dipW - 4.0f, (float)dipH),
                                         m_gfx->tooltipTxtBrush.Get());
        }
        HRESULT endHr = m_gfx->tooltipDcRt->EndDraw();
        if (endHr == D2DERR_RECREATE_TARGET) {
            m_gfx->tooltipTxtBrush.Reset();
            m_gfx->tooltipBrdBrush.Reset();
            m_gfx->tooltipBgBrush.Reset();
            m_gfx->tooltipDcRt.Reset();
            m_gfx->tooltipDpi = 0.0f;
            return;
        }
        int cx = m_winX + static_cast<int>(std::round(item.centerX * m_dpiScale));
        int tx = cx - pxW / 2;
        int pillTopPx = m_winY + m_winHeight - static_cast<int>(std::round((m_baseHeight + m_cfg.bottomGap) * m_dpiScale));
        int iconTopPx = pillTopPx - static_cast<int>(std::round((item.drawSize - m_cfg.iconSize) * m_dpiScale));
        int ty = iconTopPx - pxH - static_cast<int>(std::round(8.0f * m_dpiScale));
        POINT dst{tx, ty};
        SIZE sz{pxW, pxH};
        POINT src{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(m_tooltipHwnd, nullptr, &dst, &sz, m_gfx->tooltipMemDc, &src, 0, &bf, ULW_ALPHA);
        ShowWindow(m_tooltipHwnd, SW_SHOWNA);
        SetWindowPos(m_tooltipHwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void StandaloneDock::HideTooltip() {
    m_tooltipIdx = -1;
    if (m_tooltipHwnd && IsWindowVisible(m_tooltipHwnd)) {
        ShowWindow(m_tooltipHwnd, SW_HIDE);
    }
}

bool StandaloneDock::IsCursorInPreviewOrBridge() const {
    if (!m_previewVisible) return false;
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    return PtInRect(&m_previewRectPx, pt) || PtInRect(&m_previewBridgeRectPx, pt);
}

void StandaloneDock::ActivateDockWindow(HWND target) {
    if (!target || !IsWindow(target)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
    if (IsIconic(target)) {
        GlobalWindowAnimator().NotifyDockRestore(target);
        return;
    }
    ForceActivateWindow(target);
}

void StandaloneDock::HideWinPreview() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kPreviewShowTimerId);
        KillTimer(m_hwnd, kPreviewHideTimerId);
    }
    if (m_gfx) {
        for (auto& c : m_gfx->previewCards) {
            if (c.thumb) {
                DwmUnregisterThumbnail(c.thumb);
                c.thumb = nullptr;
            }
        }
        m_gfx->previewCards.clear();
        m_gfx->previewSurface.Release();
    }
    if (m_previewHwnd && IsWindowVisible(m_previewHwnd)) {
        ShowWindow(m_previewHwnd, SW_HIDE);
    }
    m_previewVisible = false;
    m_previewMouseInside = false;
    m_previewTracking = false;
    m_previewKey.clear();
    m_previewPendingIdx = -1;
    m_previewHoverCard = -1;
    m_previewHoverClose = -1;
    SetRectEmpty(&m_previewRectPx);
    SetRectEmpty(&m_previewBridgeRectPx);
}

void StandaloneDock::UpdatePreviewThumbOpacities() {
    if (!m_gfx || !m_previewVisible) return;
    for (size_t i = 0; i < m_gfx->previewCards.size(); i++) {
        auto& c = m_gfx->previewCards[i];
        if (!c.thumb || !c.hasThumb) continue;
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_OPACITY;
        const bool isHov = (static_cast<int>(i) == m_previewHoverCard);
        props.opacity = isHov ? 255 : (c.isIconic ? 215 : 238);
        DwmUpdateThumbnailProperties(c.thumb, &props);
    }
}

void StandaloneDock::ShowWinPreview(int itemIdx) {
    if (!m_previewHwnd || !m_gfx || !m_dockVisible) return;
    std::wstring appKey;
    std::wstring appName;
    std::vector<HWND> validWins;
    float iconCenterDip = 0.0f;
    float iconDrawSize = static_cast<float>(m_cfg.iconSize);
    {
        std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
        if (itemIdx < 0 || itemIdx >= static_cast<int>(m_items.size())) {
            HideWinPreview();
            return;
        }
        const auto& item = m_items[itemIdx];
        if (item.windows.size() < 2) {
            HideWinPreview();
            return;
        }
        appKey = item.key;
        appName = item.name;
        iconCenterDip = item.centerX + item.slideOffsetX;
        iconDrawSize = item.drawSize > 1.0f ? item.drawSize : static_cast<float>(m_cfg.iconSize);
        for (HWND w : item.windows) {
            if (w && IsWindow(w) && IsWindowVisible(w)) {
                validWins.push_back(w);
                if (validWins.size() >= 6) break;
            }
        }
    }
    if (validWins.size() < 2) {
        HideWinPreview();
        return;
    }

    HideTooltip();
    KillTimer(m_hwnd, kPreviewShowTimerId);
    KillTimer(m_hwnd, kPreviewHideTimerId);
    m_previewPendingIdx = -1;

    for (auto& c : m_gfx->previewCards) {
        if (c.thumb) {
            DwmUnregisterThumbnail(c.thumb);
            c.thumb = nullptr;
        }
    }
    m_gfx->previewCards.clear();

    HWND fg = GetForegroundWindow();
    for (HWND w : validWins) {
        ComResources::PreviewCard card;
        card.hwnd = w;
        WCHAR buf[256]{};
        GetWindowTextW(w, buf, ARRAYSIZE(buf));
        card.title = buf[0] ? std::wstring(buf) : appName;
        card.isIconic = (IsIconic(w) != FALSE);
        card.isForeground = (w == fg && !card.isIconic);
        m_gfx->previewCards.push_back(std::move(card));
    }

    HMONITOR mon = m_monitor ? m_monitor : TargetMonitor();
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        HideWinPreview();
        return;
    }

    const int n = static_cast<int>(m_gfx->previewCards.size());
    const float pad = 10.0f;
    const float gap = 8.0f;
    const float hdrH = 28.0f;
    const float maxDipW = std::max(320.0f, (mi.rcWork.right - mi.rcWork.left) / m_dpiScale - 32.0f);
    const float cardW = std::clamp((maxDipW - pad * 2.0f - gap * (n - 1)) / n, 148.0f, 208.0f);
    const float thumbH = std::round(cardW * 0.56f);
    const float cardH = hdrH + thumbH + 10.0f;
    const float dipW = pad * 2.0f + n * cardW + (n - 1) * gap;
    const float dipH = pad * 2.0f + cardH;

    const int pxW = std::max(1, static_cast<int>(std::ceil(dipW * m_dpiScale)));
    const int pxH = std::max(1, static_cast<int>(std::ceil(dipH * m_dpiScale)));
    const int marginPx = static_cast<int>(std::round(12.0f * m_dpiScale));
    const int cxPx = m_winX + static_cast<int>(std::lround(iconCenterDip * m_dpiScale));
    const int pxX = std::clamp(cxPx - pxW / 2,
                               static_cast<int>(mi.rcWork.left) + marginPx,
                               std::max(static_cast<int>(mi.rcWork.left) + marginPx,
                                        static_cast<int>(mi.rcWork.right) - marginPx - pxW));
    const int pillTopPx = m_winY + m_winHeight - static_cast<int>(std::round((m_baseHeight + m_cfg.bottomGap) * m_dpiScale));
    const int iconTopPx = pillTopPx - static_cast<int>(std::round(std::max(0.0f, iconDrawSize - m_cfg.iconSize) * m_dpiScale));
    const int pxY = std::max(static_cast<int>(mi.rcWork.top) + marginPx,
                             iconTopPx - pxH - static_cast<int>(std::round(10.0f * m_dpiScale)));

    m_previewRectPx = {pxX, pxY, pxX + pxW, pxY + pxH};
    const int bridgeHalfW = std::max(static_cast<int>(std::round((iconDrawSize * 0.5f + 20.0f) * m_dpiScale)), 48);
    m_previewBridgeRectPx = {
        std::min(pxX, cxPx - bridgeHalfW),
        std::min(pxY + pxH - 2, iconTopPx),
        std::max(pxX + pxW, cxPx + bridgeHalfW),
        m_winY + m_winHeight
    };

    float curX = pad;
    for (int i = 0; i < n; i++) {
        auto& c = m_gfx->previewCards[i];
        c.cardRect = D2D1::RectF(curX, pad, curX + cardW, pad + cardH);
        c.thumbRect = D2D1::RectF(curX + 8.0f, pad + hdrH, curX + cardW - 8.0f, pad + cardH - 8.0f);
        c.closeRect = D2D1::RectF(curX + cardW - 24.0f, pad + 5.0f, curX + cardW - 6.0f, pad + 23.0f);
        curX += cardW + gap;
    }

    m_previewKey = std::move(appKey);
    m_previewHoverCard = -1;
    m_previewHoverClose = -1;
    m_previewVisible = true;

    MARGINS m{-1, -1, -1, -1};
    macui::ApplyMacLiquidGlassBackdrop(m_previewHwnd, m, true);
    SetWindowPos(m_previewHwnd, HWND_TOPMOST, pxX, pxY, pxW, pxH, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    for (auto& c : m_gfx->previewCards) {
        HTHUMBNAIL th = nullptr;
        if (SUCCEEDED(DwmRegisterThumbnail(m_previewHwnd, c.hwnd, &th)) && th) {
            c.thumb = th;
            SIZE srcSz{};
            if (SUCCEEDED(DwmQueryThumbnailSourceSize(th, &srcSz)) && srcSz.cx > 0 && srcSz.cy > 0) {
                const float dstL = (c.thumbRect.left + 2.0f) * m_dpiScale;
                const float dstT = (c.thumbRect.top + 2.0f) * m_dpiScale;
                const float dstW = std::max(8.0f, (c.thumbRect.right - c.thumbRect.left - 4.0f) * m_dpiScale);
                const float dstH = std::max(8.0f, (c.thumbRect.bottom - c.thumbRect.top - 4.0f) * m_dpiScale);
                const float scale = std::min(dstW / static_cast<float>(srcSz.cx), dstH / static_cast<float>(srcSz.cy));
                const float drawW = std::max(1.0f, srcSz.cx * scale);
                const float drawH = std::max(1.0f, srcSz.cy * scale);
                const int rx = static_cast<int>(std::lround(dstL + (dstW - drawW) * 0.5f));
                const int ry = static_cast<int>(std::lround(dstT + (dstH - drawH) * 0.5f));
                DWM_THUMBNAIL_PROPERTIES props{};
                props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
                props.rcDestination = {rx, ry, rx + static_cast<int>(std::lround(drawW)), ry + static_cast<int>(std::lround(drawH))};
                props.opacity = c.isIconic ? 215 : 238;
                props.fVisible = TRUE;
                props.fSourceClientAreaOnly = FALSE;
                if (SUCCEEDED(DwmUpdateThumbnailProperties(th, &props))) {
                    c.hasThumb = true;
                }
            }
            if (!c.hasThumb) {
                DwmUnregisterThumbnail(th);
                c.thumb = nullptr;
            }
        }
    }

    PaintWinPreview();
}

void StandaloneDock::PaintWinPreview(HDC targetDc) {
    if (!m_previewHwnd || !m_previewVisible || !m_gfx || !m_gfx->d2dFactory) return;
    RECT rc{};
    GetClientRect(m_previewHwnd, &rc);
    const int pxW = std::max(1, static_cast<int>(rc.right - rc.left));
    const int pxH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    const float dipW = macui::PxToDip(pxW, m_dpiScale);
    const float dipH = macui::PxToDip(pxH, m_dpiScale);

    if (m_gfx->dwrite) {
        if (!m_gfx->previewTitleFmt) {
            m_gfx->dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                            12.0f, L"", &m_gfx->previewTitleFmt);
            if (m_gfx->previewTitleFmt) {
                m_gfx->previewTitleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                m_gfx->previewTitleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                ComPtr<IDWriteInlineObject> sign;
                if (SUCCEEDED(m_gfx->dwrite->CreateEllipsisTrimmingSign(m_gfx->previewTitleFmt.Get(), &sign))) {
                    m_gfx->previewTitleFmt->SetTrimming(&trim, sign.Get());
                }
            }
        }
        if (!m_gfx->previewBadgeFmt) {
            m_gfx->dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                            10.0f, L"", &m_gfx->previewBadgeFmt);
            if (m_gfx->previewBadgeFmt) {
                m_gfx->previewBadgeFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                m_gfx->previewBadgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_gfx->previewBadgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (!m_gfx->previewGlyphFmt) {
            m_gfx->dwrite->CreateTextFormat(macui::kFontIcon, nullptr, DWRITE_FONT_WEIGHT_REGULAR,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                            26.0f, L"", &m_gfx->previewGlyphFmt);
            if (m_gfx->previewGlyphFmt) {
                m_gfx->previewGlyphFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_gfx->previewGlyphFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    ID2D1DCRenderTarget* rt = m_gfx->previewSurface.Begin(m_gfx->d2dFactory.Get(), pxW, pxH, m_dpiScale, true);
    if (!rt) return;

    ComPtr<ID2D1SolidColorBrush> br;
    if (SUCCEEDED(rt->CreateSolidColorBrush(macui::D2DColor(0x0C0E14, 0.64f), &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, dipW, dipH), br.Get());

        const maci18n::UiLang lang = maci18n::GetUiLang();
        PCWSTR minBadgeTxt = maci18n::Pick(lang, L"Minimized", L"R\u00e9duit", L"\u5df2\u6700\u5c0f\u5316");
        const float minBadgeW = (lang == maci18n::UiLang::En) ? 58.0f : ((lang == maci18n::UiLang::Fr) ? 44.0f : 48.0f);

        for (size_t i = 0; i < m_gfx->previewCards.size(); i++) {
            const auto& c = m_gfx->previewCards[i];
            const bool isHov = (static_cast<int>(i) == m_previewHoverCard);
            const bool isCloseHov = (static_cast<int>(i) == m_previewHoverClose);

            D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(c.cardRect, 10.0f, 10.0f);
            br->SetColor(macui::D2DColor(0xFFFFFF, isHov ? 0.11f : 0.045f));
            rt->FillRoundedRectangle(crr, br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, isHov ? 0.26f : 0.09f));
            rt->DrawRoundedRectangle(crr, br.Get(), isHov ? 1.2f : 1.0f);

            // Header status dot
            const float hdrCy = c.cardRect.top + 14.0f;
            const float dotCx = c.cardRect.left + 12.0f;
            if (c.isIconic) {
                br->SetColor(macui::D2DColor(0x64B5FF, 0.96f));
            } else if (c.isForeground) {
                br->SetColor(macui::D2DColor(0x30D158, 0.96f));
            } else {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.50f));
            }
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, hdrCy), 2.8f, 2.8f), br.Get());

            // Optional minimized pill badge right before close button
            float titleRight = c.closeRect.left - 4.0f;
            if (c.isIconic && m_gfx->previewBadgeFmt) {
                D2D1_RECT_F badgeR = D2D1::RectF(titleRight - minBadgeW, hdrCy - 8.0f, titleRight, hdrCy + 8.0f);
                D2D1_ROUNDED_RECT brr = D2D1::RoundedRect(badgeR, 4.5f, 4.5f);
                br->SetColor(macui::D2DColor(0x64B5FF, 0.16f));
                rt->FillRoundedRectangle(brr, br.Get());
                br->SetColor(macui::D2DColor(0x9ED0FF, 0.98f));
                rt->DrawTextW(minBadgeTxt, static_cast<UINT32>(wcslen(minBadgeTxt)), m_gfx->previewBadgeFmt.Get(), badgeR, br.Get());
                titleRight = badgeR.left - 6.0f;
            }

            // Window title
            if (m_gfx->previewTitleFmt && titleRight > dotCx + 16.0f) {
                D2D1_RECT_F tr = D2D1::RectF(dotCx + 8.0f, c.cardRect.top + 2.0f, titleRight, c.cardRect.top + 26.0f);
                br->SetColor(macui::D2DColor(0xF5F6F8, isHov ? 1.0f : 0.88f));
                rt->DrawTextW(c.title.c_str(), static_cast<UINT32>(c.title.size()), m_gfx->previewTitleFmt.Get(), tr, br.Get());
            }

            // Close button (×)
            if (isHov || isCloseHov) {
                const float ccx = (c.closeRect.left + c.closeRect.right) * 0.5f;
                const float ccy = (c.closeRect.top + c.closeRect.bottom) * 0.5f;
                if (isCloseHov) {
                    br->SetColor(macui::D2DColor(0xFF453A, 0.85f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), 8.2f, 8.2f), br.Get());
                    br->SetColor(macui::D2DColor(0xFFFFFF, 1.0f));
                } else {
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.55f));
                }
                rt->DrawLine(D2D1::Point2F(ccx - 3.3f, ccy - 3.3f), D2D1::Point2F(ccx + 3.3f, ccy + 3.3f), br.Get(), 1.25f);
                rt->DrawLine(D2D1::Point2F(ccx + 3.3f, ccy - 3.3f), D2D1::Point2F(ccx - 3.3f, ccy + 3.3f), br.Get(), 1.25f);
            }

            // Inset thumbnail well (DWM composites the live GPU thumbnail right over this well)
            D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(c.thumbRect, 7.0f, 7.0f);
            br->SetColor(macui::D2DColor(0x08090C, 0.48f));
            rt->FillRoundedRectangle(trr, br.Get());
            br->SetColor(macui::D2DColor(0xFFFFFF, 0.07f));
            rt->DrawRoundedRectangle(trr, br.Get(), 1.0f);

            if (!c.hasThumb && m_gfx->previewGlyphFmt) {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.28f));
                rt->DrawTextW(L"\uE737", 1, m_gfx->previewGlyphFmt.Get(), c.thumbRect, br.Get());
            }
        }
    }

    if (targetDc) {
        m_gfx->previewSurface.EndAndBlit(targetDc);
    } else {
        HDC dc = GetDC(m_previewHwnd);
        if (dc) {
            m_gfx->previewSurface.EndAndBlit(dc);
            ReleaseDC(m_previewHwnd, dc);
        } else {
            m_gfx->previewSurface.EndOnly();
        }
    }
}

int StandaloneDock::HitTestItem(int x, int y) const {
    float dipX = x / m_dpiScale;
    float dipY = y / m_dpiScale;
    float dipH = m_winHeight / m_dpiScale;
    float pillBottom = dipH - m_cfg.bottomGap;
    float pillTop = pillBottom - m_baseHeight - 28.0f;
    if (dipY < pillTop || dipY > pillBottom) return -1;

    float bestDist = 1e9f;
    int best = -1;
    for (size_t i = 0; i < m_items.size(); i++) {
        float half = m_items[i].drawSize * 0.5f + m_cfg.iconGap * 0.5f;
        float d = std::fabs(dipX - m_items[i].centerX);
        if (d <= half && d < bestDist) {
            bestDist = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

void StandaloneDock::OnMouseMove(int x, int y) {
    if (!m_trackingMouse) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
        TrackMouseEvent(&tme);
        m_trackingMouse = true;
    }
    m_mouseInside = true;
    KillTimer(m_hwnd, kHideDelayTimerId);
    if (m_cfg.autoHide) {
        SetTimer(m_hwnd, kTriggerHidePollId, 180, nullptr);
    }

    if (m_lbuttonDown) {
        if (!m_dragging) {
            int thresh = std::max(5, static_cast<int>(std::round(6.0f * m_dpiScale)));
            if (std::abs(x - m_dragPressX) >= thresh || std::abs(y - m_dragPressY) >= thresh) {
                m_dragging = true;
                m_hoverIdx = -1;
                HideTooltip();
            }
        }
        if (m_dragging) {
            UpdateDragPosition(x);
            StartAnimTimer();
            Render();
            return;
        }
    }

    m_mouseX = x / m_dpiScale;
    m_hoverIdx = HitTestItem(x, y);
    StartAnimTimer();
    if (m_hoverIdx >= 0 && m_hoverIdx < static_cast<int>(m_items.size()) &&
        m_items[m_hoverIdx].windows.size() >= 2 && !m_dragging) {
        HideTooltip();
        KillTimer(m_hwnd, kPreviewHideTimerId);
        if (m_previewVisible && m_previewKey == m_items[m_hoverIdx].key) {
            // Keep open
        } else if (m_previewVisible) {
            ShowWinPreview(m_hoverIdx);
        } else if (m_previewPendingIdx != m_hoverIdx) {
            m_previewPendingIdx = m_hoverIdx;
            SetTimer(m_hwnd, kPreviewShowTimerId, 160, nullptr);
        }
    } else {
        KillTimer(m_hwnd, kPreviewShowTimerId);
        m_previewPendingIdx = -1;
        if (m_previewVisible && !m_previewMouseInside) {
            SetTimer(m_hwnd, kPreviewHideTimerId, 200, nullptr);
        }
        if (m_hoverIdx >= 0) {
            RenderTooltip();
        } else {
            HideTooltip();
        }
    }
}

void StandaloneDock::OnMouseLeave() {
    m_trackingMouse = false;
    if (m_dragging) {
        return;
    }
    m_mouseInside = false;
    m_hoverIdx = -1;
    m_mouseX = -10000.0f;
    HideTooltip();
    KillTimer(m_hwnd, kPreviewShowTimerId);
    m_previewPendingIdx = -1;
    StartAnimTimer();
    if (m_previewVisible) {
        SetTimer(m_hwnd, kPreviewHideTimerId, 240, nullptr);
        return;
    }
    if (!IsIslandPanelOpen() && QpcSeconds() >= m_startSummonUntil) {
        ScheduleHide();
    } else if (m_cfg.autoHide) {
        SetTimer(m_hwnd, kTriggerHidePollId, 180, nullptr);
    }
}

void StandaloneDock::OnLButtonDown(int x, int y) {
    HideWinPreview();
    m_lbuttonDown = false;
    m_dragging = false;
    m_dragItemIdx = -1;
    m_dragKey.clear();

    if (m_cfg.locked) return;
    int idx = HitTestItem(x, y);
    if (idx < 0 || idx >= static_cast<int>(m_items.size()) ||
        m_items[idx].isStartButton) {
        return;
    }

    m_lbuttonDown = true;
    m_dragging = false;
    m_dragItemIdx = idx;
    m_dragKey = m_items[idx].key;
    m_dragWasPinned = m_items[idx].isPinned;
    m_dragPressX = x;
    m_dragPressY = y;
    m_dragCursorDipX = x / m_dpiScale;
    m_dragGrabOffsetX = (m_items[idx].centerX + m_items[idx].slideOffsetX) - m_dragCursorDipX;
    SetCapture(m_hwnd);
}

void StandaloneDock::UpdateDragPosition(int x) {
    if (m_dragItemIdx < 0 || m_dragItemIdx >= static_cast<int>(m_items.size())) return;

    m_dragCursorDipX = x / m_dpiScale;
    float dragCenterX = m_dragCursorDipX + m_dragGrabOffsetX;

    int firstPinIdx = 0;
    while (firstPinIdx < static_cast<int>(m_items.size()) &&
           m_items[firstPinIdx].isStartButton) {
        firstPinIdx++;
    }
    int pinnedCount = 0;
    for (int i = firstPinIdx; i < static_cast<int>(m_items.size()); i++) {
        if (m_items[i].isPinned) pinnedCount++;
    }
    int lastPinIdx = firstPinIdx + pinnedCount - 1;

    auto relayoutPreservingNeighbors = [&]() {
        std::vector<float> oldVisualX(m_items.size());
        for (size_t i = 0; i < m_items.size(); i++) {
            oldVisualX[i] = m_items[i].centerX + m_items[i].slideOffsetX;
        }
        return oldVisualX;
    };
    auto applySlideDeltas = [&](const std::vector<float>& oldVisualX) {
        LayoutItemsInWindow();
        for (size_t i = 0; i < m_items.size(); i++) {
            if (static_cast<int>(i) == m_dragItemIdx) {
                m_items[i].slideOffsetX = 0.0f;
            } else {
                m_items[i].slideOffsetX = oldVisualX[i] - m_items[i].centerX;
            }
        }
    };

    // Allow dragging an unpinned running app left past the separator to pin it (and back right to unpin before drop)
    if (!m_dragWasPinned) {
        if (!m_items[m_dragItemIdx].isPinned && pinnedCount > 0) {
            float sepBoundary = m_items[lastPinIdx].centerX + m_items[lastPinIdx].drawSize * 0.5f + 4.0f;
            if (dragCenterX < sepBoundary) {
                auto oldX = relayoutPreservingNeighbors();
                int dst = lastPinIdx + 1;
                if (m_dragItemIdx > dst) {
                    std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
                    DockItem moved = std::move(m_items[m_dragItemIdx]);
                    float movedOld = oldX[m_dragItemIdx];
                    m_items.erase(m_items.begin() + m_dragItemIdx);
                    oldX.erase(oldX.begin() + m_dragItemIdx);
                    moved.isPinned = true;
                    m_items.insert(m_items.begin() + dst, std::move(moved));
                    oldX.insert(oldX.begin() + dst, movedOld);
                    m_dragItemIdx = dst;
                } else {
                    m_items[m_dragItemIdx].isPinned = true;
                }
                applySlideDeltas(oldX);
            }
        } else if (m_items[m_dragItemIdx].isPinned && pinnedCount > 0) {
            bool hasUnpinnedRight = (lastPinIdx + 1 < static_cast<int>(m_items.size()));
            if (m_dragItemIdx == lastPinIdx &&
                (dragCenterX > m_items[lastPinIdx].centerX + m_cfg.iconSize * 0.75f ||
                 (hasUnpinnedRight && dragCenterX > m_items[lastPinIdx + 1].centerX))) {
                auto oldX = relayoutPreservingNeighbors();
                m_items[m_dragItemIdx].isPinned = false;
                applySlideDeltas(oldX);
            }
        }
    }

    int secStart = firstPinIdx;
    int secEnd = static_cast<int>(m_items.size()) - 1;
    if (m_items[m_dragItemIdx].isPinned) {
        secStart = firstPinIdx;
        secEnd = firstPinIdx - 1;
        for (int i = firstPinIdx; i < static_cast<int>(m_items.size()); i++) {
            if (m_items[i].isPinned) secEnd = i;
        }
    } else {
        secStart = static_cast<int>(m_items.size());
        for (int i = firstPinIdx; i < static_cast<int>(m_items.size()); i++) {
            if (!m_items[i].isPinned) {
                secStart = i;
                break;
            }
        }
        secEnd = static_cast<int>(m_items.size()) - 1;
    }

    while (m_dragItemIdx > secStart && dragCenterX < m_items[m_dragItemIdx - 1].centerX) {
        auto oldX = relayoutPreservingNeighbors();
        {
            std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
            std::swap(m_items[m_dragItemIdx], m_items[m_dragItemIdx - 1]);
        }
        std::swap(oldX[m_dragItemIdx], oldX[m_dragItemIdx - 1]);
        m_dragItemIdx--;
        applySlideDeltas(oldX);
    }
    while (m_dragItemIdx < secEnd && dragCenterX > m_items[m_dragItemIdx + 1].centerX) {
        auto oldX = relayoutPreservingNeighbors();
        {
            std::lock_guard<std::mutex> itemsLock(m_itemsMutex);
            std::swap(m_items[m_dragItemIdx], m_items[m_dragItemIdx + 1]);
        }
        std::swap(oldX[m_dragItemIdx], oldX[m_dragItemIdx + 1]);
        m_dragItemIdx++;
        applySlideDeltas(oldX);
    }
}

void StandaloneDock::CommitDragOrder() {
    if (m_dragItemIdx < 0 || m_dragItemIdx >= static_cast<int>(m_items.size())) return;

    const float sz = m_items[m_dragItemIdx].drawSize;
    float minCx = m_pillLeft + 12.0f + sz * 0.5f;
    float maxCx = m_pillRight - 12.0f - sz * 0.5f;
    if (minCx > maxCx) minCx = maxCx = (m_pillLeft + m_pillRight) * 0.5f;
    const float droppedVisualX = std::clamp(m_dragCursorDipX + m_dragGrabOffsetX, minCx, maxCx);
    const std::wstring droppedKey = m_items[m_dragItemIdx].key;

    std::vector<DockPin> newPins;
    std::vector<std::wstring> newRunning;
    for (const auto& item : m_items) {
        if (item.isStartButton) continue;
        if (item.isPinned) {
            DockPin pin;
            if (item.isSystemShortcut) {
                pin.name = item.name;
                pin.target = item.key;
                pin.matchExe = item.matchExe;
            } else {
                pin.name = item.name;
                pin.target = item.target;
                pin.args = item.args;
                pin.iconPath = item.iconPath;
                pin.iconIndex = item.iconIndex;
                pin.matchExe = item.matchExe;
            }
            newPins.push_back(std::move(pin));
        } else {
            newRunning.push_back(item.key);
        }
    }

    m_pins = std::move(newPins);
    m_runningOrder = std::move(newRunning);
    SavePins();

    if (m_dirtyLayout) {
        RebuildItems();
        m_dirtyLayout = false;
    }
    ResizeWindowEnvelope();
    for (auto& item : m_items) {
        if (!item.isStartButton && item.key == droppedKey) {
            item.slideOffsetX = droppedVisualX - item.centerX;
            break;
        }
    }
}

void StandaloneDock::OnLButtonUp(int x, int y) {
    bool wasDragging = m_dragging;
    m_lbuttonDown = false;
    m_dragging = false;
    if (GetCapture() == m_hwnd) {
        ReleaseCapture();
    }

    if (wasDragging) {
        CommitDragOrder();
        m_dragItemIdx = -1;
        m_dragKey.clear();
        m_hoverIdx = HitTestItem(x, y);
        StartAnimTimer();
        Render();
        return;
    }

    m_dragItemIdx = -1;
    m_dragKey.clear();
    OnClick(x, y, false);
}

void StandaloneDock::CancelDrag(bool restoreLayout) {
    bool wasActive = m_lbuttonDown || m_dragging;
    m_lbuttonDown = false;
    m_dragging = false;
    m_dragItemIdx = -1;
    m_dragKey.clear();
    if (GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
    if (wasActive && restoreLayout) {
        m_dirtyLayout = false;
        RebuildItems();
        UpdateGeometryAndRender(true);
        StartAnimTimer();
    }
}

void StandaloneDock::LaunchTarget(const std::wstring& target, const std::wstring& args, int itemIdx, bool asAdmin) {
    if (target.empty()) return;
    AllowSetForegroundWindow(ASFW_ANY);
    if (m_cfg.bounceOnLaunch && itemIdx >= 0 && itemIdx < static_cast<int>(m_items.size())) {
        m_items[itemIdx].bounceStart = QpcSeconds();
        StartAnimTimer();
    }
    std::wstring effectiveTarget = target;
    std::wstring effectiveArgs = args;
    const bool isExplorerStub = (!asAdmin && effectiveArgs.empty() &&
                                 ToLower(FileNameFromPath(effectiveTarget)) == L"explorer.exe");
    bool healedNow = false;
    if (isExplorerStub) {
        std::wstring finder = ResolveSiblingMacFinder();
        if (!finder.empty()) effectiveTarget = std::move(finder);
    } else if (!FileExistsW(effectiveTarget) && itemIdx >= 0 &&
               itemIdx < static_cast<int>(m_items.size()) && m_items[itemIdx].isPinned) {
        const std::wstring oldKey = m_items[itemIdx].key;
        for (auto& pin : m_pins) {
            if (ToLower(pin.target) == oldKey) {
                if (HealPin(pin) && FileExistsW(pin.target)) {
                    effectiveTarget = pin.target;
                    effectiveArgs = pin.args;
                    healedNow = true;
                    SavePins();
                    if (m_gfx) {
                        m_gfx->iconCache.erase(oldKey);
                        m_gfx->iconCache.erase(ToLower(pin.target));
                    }
                }
                break;
            }
        }
    }
    // Launch off the UI thread so clicking a Dock icon never stalls the message loop
    // or delays the WindowAnimator open animation. Prefer CreateProcessW for local
    // .exe targets to avoid Zone.Identifier security prompts.
    std::thread([file = effectiveTarget, params = effectiveArgs, asAdmin]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (!asAdmin && file.size() >= 4) {
            std::wstring ext = ToLower(file.substr(file.size() - 4));
            DWORD attr = GetFileAttributesW(file.c_str());
            if (ext == L".exe" && attr != INVALID_FILE_ATTRIBUTES &&
                (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                std::wstring cmd = L"\"" + file + L"\"";
                if (!params.empty()) {
                    cmd += L" ";
                    cmd += params;
                }
                std::wstring dir;
                size_t slash = file.find_last_of(L"\\/");
                if (slash != std::wstring::npos) dir = file.substr(0, slash + 1);
                STARTUPINFOW si{sizeof(si)};
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(file.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_DEFAULT_ERROR_MODE, nullptr,
                                   dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                    CoUninitialize();
                    return;
                }
            }
        }
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = asAdmin ? L"runas" : L"open";
        sei.lpFile = file.c_str();
        sei.lpParameters = params.empty() ? nullptr : params.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
    if (healedNow) {
        RebuildItems();
        UpdateGeometryAndRender(true);
    }
}

void StandaloneDock::OnClick(int x, int y, bool middleButton) {
    int idx = HitTestItem(x, y);
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) return;
    auto& item = m_items[idx];
    if (item.isStartButton) {
        StandaloneIslandTriggerLauncher();
        return;
    }
    m_startSummonUntil = 0.0;
    if (middleButton || item.windows.empty()) {
        HideWinPreview();
        LaunchTarget(item.target, item.args, idx);
        return;
    }
    if (item.windows.size() == 1) {
        HideWinPreview();
        HWND target = item.windows[0];
        RECT trc{};
        const bool tiny = GetWindowRect(target, &trc) &&
                          (trc.right - trc.left) <= 16 && (trc.bottom - trc.top) <= 16;
        if (GetForegroundWindow() == target && !IsIconic(target) && !tiny) {
            GlobalWindowAnimator().NotifyDockMinimize(target);
        } else {
            ActivateDockWindow(target);
        }
        return;
    }
    if (!m_previewVisible || m_previewKey != item.key) {
        ShowWinPreview(idx);
        return;
    }
    HideWinPreview();
    item.cycleIndex = (item.cycleIndex + 1) % item.windows.size();
    ActivateDockWindow(item.windows[item.cycleIndex]);
}

void StandaloneDock::OnRightClick(int x, int y) {
    HideWinPreview();
    int idx = HitTestItem(x, y);

    enum Cmd {
        kCmdLaunch = 1,
        kCmdLaunchAdmin = 7,
        kCmdTogglePin = 2,
        kCmdCloseAll = 3,
        kCmdAutoHide = 4,
        kCmdLockDock = 8,
        kCmdSquircleIcons = 9,
        kCmdEmptyRecycleBin = 10,
        kCmdHideSystemShortcut = 11,
        kCmdCheckUpdates = 12,
        kCmdReload = 5,
        kCmdQuit = 6
    };

    auto makeIconItem = [](int id, const std::wstring& label, WCHAR glyph,
                           PCWSTR shortcut = L"", bool enabled = true,
                           bool checked = false, bool isDefault = false,
                           bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDefault = isDefault;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };

    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::vector<macui::GlassMenuItem> items;
    if (idx >= 0 && idx < static_cast<int>(m_items.size()) && !m_items[idx].isStartButton) {
        const auto& item = m_items[idx];
        items.push_back(makeIconItem(kCmdLaunch, item.name, item.isRecycleBin ? L'\uE8E5' : L'\uE8A7',
                                     L"", true, false, true, false));
        if (item.isRecycleBin) {
            items.push_back(makeIconItem(kCmdEmptyRecycleBin, maci18n::Pick(
                lang,
                L"Empty Recycle Bin",
                L"Vider la corbeille",
                L"\u6e05\u7a7a\u56de\u6536\u7ad9"), L'\uE74D', L"", true, false, false, true));
            items.push_back(makeIconItem(kCmdHideSystemShortcut, maci18n::Pick(
                lang,
                L"Remove from Dock",
                L"Retirer du Dock",
                L"\u4ece\u7a0b\u5e8f\u575e\u79fb\u9664"), L'\uE738'));
        } else if (item.isSystemShortcut) {
            items.push_back(makeIconItem(kCmdLaunchAdmin, maci18n::Pick(
                lang,
                L"Run as administrator",
                L"Ex\u00e9cuter en tant qu'administrateur",
                L"\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c"), L'\uE83D'));
            if (!item.windows.empty()) {
                items.push_back(makeIconItem(kCmdCloseAll, maci18n::Pick(
                    lang,
                    L"Close window",
                    L"Fermer la fen\u00eatre",
                    L"\u5173\u95ed\u7a97\u53e3"), L'\uE8BB', L"", true, false, false, true));
            }
            items.push_back(makeIconItem(kCmdHideSystemShortcut, maci18n::Pick(
                lang,
                L"Remove from Dock",
                L"Retirer du Dock",
                L"\u4ece\u7a0b\u5e8f\u575e\u79fb\u9664"), L'\uE738'));
        } else {
            items.push_back(makeIconItem(kCmdLaunchAdmin, maci18n::Pick(
                lang,
                L"Run as administrator",
                L"Ex\u00e9cuter en tant qu'administrateur",
                L"\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c"), L'\uE83D'));
            items.push_back(makeIconItem(kCmdTogglePin, item.isPinned
                ? maci18n::Pick(lang, L"Unpin from Dock", L"D\u00e9tacher du Dock", L"\u4ece\u7a0b\u5e8f\u575e\u53d6\u6d88\u56fa\u5b9a")
                : maci18n::Pick(lang, L"Pin to Dock", L"\u00c9pingler au Dock", L"\u56fa\u5b9a\u5230\u7a0b\u5e8f\u575e"),
                item.isPinned ? L'\uE77A' : L'\uE718'));
            if (!item.windows.empty()) {
                items.push_back(makeIconItem(kCmdCloseAll, maci18n::Pick(
                    lang,
                    L"Close window",
                    L"Fermer la fen\u00eatre",
                    L"\u5173\u95ed\u7a97\u53e3"), L'\uE8BB', L"", true, false, false, true));
            }
        }
        items.push_back({0, L"", L"", true});
    }
    items.push_back(makeIconItem(kCmdAutoHide, maci18n::Pick(
        lang,
        L"Auto-hide Dock",
        L"Masquer automatiquement le Dock",
        L"\u81ea\u52a8\u9690\u85cf\u7a0b\u5e8f\u575e"), L'\uED1A', L"", true, m_cfg.autoHide));
    items.push_back(makeIconItem(kCmdLockDock, maci18n::Pick(
        lang,
        L"Lock Dock",
        L"Verrouiller le Dock",
        L"\u9501\u5b9a\u7a0b\u5e8f\u575e"), L'\uE72E', L"", true, m_cfg.locked));
    items.push_back(makeIconItem(kCmdSquircleIcons, maci18n::Pick(
        lang,
        L"macOS Squircle Icons",
        L"Ic\u00f4nes Squircle macOS",
        L"macOS \u5706\u89d2\u56fe\u6807"), L'\uE80A', L"", true, m_cfg.squircleIcons));
    items.push_back(makeIconItem(kCmdCheckUpdates, maci18n::Pick(
        lang,
        L"Check for updates\u2026",
        L"V\u00e9rifier les mises \u00e0 jour\u2026",
        L"\u68c0\u67e5\u66f4\u65b0\u2026"), L'\uE895'));
    items.push_back(makeIconItem(kCmdReload, maci18n::Pick(
        lang,
        L"Reload settings",
        L"Recharger les param\u00e8tres",
        L"\u91cd\u65b0\u52a0\u8f7d\u8bbe\u7f6e"), L'\uE72C'));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(kCmdQuit, maci18n::Pick(
        lang,
        L"Quit MacIslandDock",
        L"Quitter MacIslandDock",
        L"\u9000\u51fa MacIslandDock"), L'\uE7E8', L"", true, false, false, true));

    POINT pt{x, y};
    ClientToScreen(m_hwnd, &pt);
    m_menuOpen = true;
    int cmd = macui::ShowMacGlassMenu(m_hwnd, pt, items);
    m_menuOpen = false;

    switch (cmd) {
        case kCmdLaunch:
            if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                LaunchTarget(m_items[idx].target, m_items[idx].args, idx, false);
            }
            break;
        case kCmdLaunchAdmin:
            if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                LaunchTarget(m_items[idx].target, m_items[idx].args, idx, true);
            }
            break;
        case kCmdTogglePin:
            if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                const auto& item = m_items[idx];
                if (item.isPinned) {
                    std::erase_if(m_pins, [&](const DockPin& p) {
                        if (ToLower(p.target) == item.key) return true;
                        if (!item.aumid.empty() && StartsWithNoCase(p.target, L"shell:AppsFolder\\")) {
                            return ToLower(p.target.substr(wcslen(L"shell:AppsFolder\\"))) == ToLower(item.aumid);
                        }
                        return false;
                    });
                } else {
                    DockPin p;
                    p.name = item.name;
                    p.target = item.target;
                    p.args = item.args;
                    p.iconPath = item.iconPath;
                    p.iconIndex = item.iconIndex;

                    if (!StartsWithNoCase(item.target, L"shell:")) {
                        ResolvedShortcut sc;
                        if (FindMatchingShortcut(item.name, item.target, sc) && FileExistsW(sc.target)) {
                            const std::wstring itemExe = FileNameFromPath(item.target);
                            if (ToLower(FileNameFromPath(sc.target)) != ToLower(itemExe)) {
                                p.matchExe = itemExe;
                            }
                            if (!sc.name.empty()) p.name = sc.name;
                            p.target = sc.target;
                            p.args = sc.args;
                            p.iconPath = sc.iconPath.empty() ? sc.target : sc.iconPath;
                            p.iconIndex = sc.iconIndex;
                        } else if (LooksLikeVersionFolder(FileNameFromPath(ParentDir(item.target)))) {
                            std::wstring stub = ParentDir(ParentDir(item.target)) + L"\\" + FileNameFromPath(item.target);
                            if (FileExistsW(stub)) {
                                p.target = stub;
                                p.iconPath = stub;
                                p.iconIndex = 0;
                            }
                        }
                    } else {
                        p.iconPath.clear();
                    }

                    if (m_gfx) {
                        m_gfx->iconCache.erase(item.key);
                        m_gfx->iconCache.erase(ToLower(p.target));
                    }
                    m_pins.push_back(std::move(p));
                }
                SavePins();
                RebuildItems();
                UpdateGeometryAndRender(true);
            }
            break;
        case kCmdCloseAll:
            if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                for (HWND w : m_items[idx].windows) {
                    GlobalWindowAnimator().NotifyClose(w);
                    PostMessageW(w, WM_CLOSE, 0, 0);
                }
            }
            break;
        case kCmdAutoHide:
            m_cfg.autoHide = !m_cfg.autoHide;
            WhShim_SetSettingInt(L"hiding.autoHide", m_cfg.autoHide ? 1 : 0);
            ReloadSettings();
            break;
        case kCmdLockDock:
            m_cfg.locked = !m_cfg.locked;
            WhShim_SetSettingInt(L"dock.locked", m_cfg.locked ? 1 : 0);
            if (m_cfg.locked && (m_dragging || m_lbuttonDown)) {
                CancelDrag(true);
            }
            break;
        case kCmdSquircleIcons:
            m_cfg.squircleIcons = !m_cfg.squircleIcons;
            WhShim_SetSettingInt(L"dock.squircleIcons", m_cfg.squircleIcons ? 1 : 0);
            if (m_gfx) m_gfx->iconCache.clear();
            StartAnimTimer();
            UpdateGeometryAndRender(false);
            break;
        case kCmdEmptyRecycleBin: {
            HWND hwnd = m_hwnd;
            std::thread([hwnd]() {
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                SHEmptyRecycleBinW(nullptr, nullptr, 0);
                if (hwnd && IsWindow(hwnd)) {
                    PostMessageW(hwnd, WM_APP_DOCK_RELOAD, 0, 0);
                }
                CoUninitialize();
            }).detach();
            break;
        }
        case kCmdHideSystemShortcut:
            if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                const auto& key = m_items[idx].key;
                if (key == L"__sys_finder__") {
                    WhShim_SetSettingInt(L"dock.showFinder", 0);
                } else if (key == L"__sys_taskmgr__") {
                    WhShim_SetSettingInt(L"dock.showTaskManager", 0);
                } else if (key == L"__sys_terminal__") {
                    WhShim_SetSettingInt(L"dock.showTerminal", 0);
                } else if (key == L"__sys_recyclebin__") {
                    WhShim_SetSettingInt(L"dock.showRecycleBin", 0);
                }
                ReloadSettings();
            }
            break;
        case kCmdCheckUpdates:
            macupdater::LaunchMacUpdater();
            break;
        case kCmdReload:
            StandaloneIslandReloadSettings();
            ReloadSettings();
            break;
        case kCmdQuit:
            m_userQuit = true;
            if (HANDLE hStop = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\MacIslandDock_StopSupervisor")) {
                SetEvent(hStop);
                CloseHandle(hStop);
            }
            PostQuitMessage(0);
            break;
    }
    if (m_cfg.autoHide) {
        // The cursor moved over the menu, not over the Dock: let the poll
        // timer check the real cursor position and schedule the hide.
        SetTimer(m_hwnd, kTriggerHidePollId, 180, nullptr);
    }
}

void CALLBACK StandaloneDock::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                           LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_dockInstance || !g_dockInstance->m_hwnd) return;
    if (event == EVENT_SYSTEM_FOREGROUND) {
        PostMessageW(g_dockInstance->m_hwnd, WM_APP_DOCK_CHECK_FS, 0, 0);
    }
    bool relevant = (event == EVENT_SYSTEM_FOREGROUND ||
                     event == EVENT_SYSTEM_MINIMIZESTART ||
                     event == EVENT_SYSTEM_MINIMIZEEND) ||
                    (idObject == OBJID_WINDOW && idChild == CHILDID_SELF &&
                     hwnd && GetAncestor(hwnd, GA_ROOT) == hwnd);
    if (!relevant) return;
    // Overlays/tooltips (e.g. HyperMouse) never become Dock items (IsTaskbarWindow
    // rejects them) but show/hide constantly. A destroyed window has no readable
    // style, so DESTROY of real windows still passes.
    if (event >= EVENT_OBJECT_CREATE && event <= EVENT_OBJECT_HIDE && IsWindow(hwnd)) {
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) || ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW))) return;
    }
    SetTimer(g_dockInstance->m_hwnd, kRefreshDebounceTimerId, 120, nullptr);
}

LRESULT CALLBACK StandaloneDock::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<StandaloneDock*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<StandaloneDock*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (!self) return DefWindowProcW(hWnd, msg, wParam, lParam);

    if (msg == macui::GetGradientThemeChangedMessage()) {
        PostMessageW(hWnd, WM_APP_DOCK_RELOAD, 0, 0);
        return 0;
    }
    if (msg == hyperglass::HyperGlassHost::ReadyMessage()) {
        if (self->m_dockVisible) self->Render();
        return 0;
    }

    switch (msg) {
        case WM_NCHITTEST: {
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hWnd, &pt);
            float dipX = pt.x / self->m_dpiScale;
            float dipY = pt.y / self->m_dpiScale;
            if (!self->m_dockVisible ||
                dipX < self->m_pillLeft - 14.0f || dipX > self->m_pillRight + 14.0f ||
                dipY < self->m_pillTop - 28.0f || dipY > self->m_pillBottom + self->m_cfg.bottomGap + 4.0f) {
                return HTTRANSPARENT;
            }
            return HTCLIENT;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DPICHANGED:
            // Our own SetWindowPos onto another monitor already updated m_dpiScale; only a live scale change differs.
            if (HIWORD(wParam) / 96.0f != self->m_dpiScale) self->OnDisplayChange();
            return 0;
        case WM_APP_DOCK_VSYNC:
            self->m_framePending.store(false, std::memory_order_release);
            if (self->m_animating.load(std::memory_order_acquire)) {
                self->StepAnimation();
            }
            return 0;
        case WM_APP_DOCK_RELOAD:
            self->ReloadSettings();
            return 0;
        case WM_APP_DOCK_CHECK_FS:
            self->PollFullscreen();
            return 0;
        case WM_MOUSEMOVE:
            self->OnMouseMove(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;
        case WM_MOUSELEAVE:
            self->OnMouseLeave();
            return 0;
        case WM_LBUTTONDOWN:
            self->OnLButtonDown(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;
        case WM_LBUTTONUP:
            self->OnLButtonUp(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;
        case WM_CAPTURECHANGED:
            if ((self->m_lbuttonDown || self->m_dragging) && reinterpret_cast<HWND>(lParam) != hWnd) {
                self->CancelDrag(true);
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && (self->m_lbuttonDown || self->m_dragging)) {
                self->CancelDrag(true);
                return 0;
            }
            break;
        case WM_MBUTTONUP:
            self->OnClick(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), true);
            return 0;
        case WM_RBUTTONUP:
            if (self->m_dragging || self->m_lbuttonDown) {
                self->CancelDrag(true);
                return 0;
            }
            self->OnRightClick(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;
        case WM_TIMER:
            if (wParam == kFullscreenPollId) {
                self->PollFullscreen();
                return 0;
            }
            if (wParam == kHideDelayTimerId) {
                KillTimer(hWnd, kHideDelayTimerId);
                if (IsIslandPanelOpen() || QpcSeconds() < self->m_startSummonUntil ||
                    (self->m_previewVisible && (self->m_previewMouseInside || self->IsCursorInPreviewOrBridge()))) {
                    if (self->m_cfg.autoHide) {
                        SetTimer(hWnd, kTriggerHidePollId, 180, nullptr);
                    }
                    return 0;
                }
                if (!self->m_mouseInside && !self->m_menuOpen && !self->m_dragging && self->m_cfg.autoHide) {
                    self->m_dockTargetVisible = false;
                    self->StartAnimTimer();
                }
                return 0;
            }
            if (wParam == kPreviewShowTimerId) {
                KillTimer(hWnd, kPreviewShowTimerId);
                const int idx = self->m_previewPendingIdx;
                self->m_previewPendingIdx = -1;
                if (self->m_dockVisible && !self->m_dragging && !self->m_menuOpen &&
                    self->m_hoverIdx == idx && idx >= 0 &&
                    idx < static_cast<int>(self->m_items.size()) &&
                    self->m_items[idx].windows.size() >= 2) {
                    self->ShowWinPreview(idx);
                }
                return 0;
            }
            if (wParam == kPreviewHideTimerId) {
                KillTimer(hWnd, kPreviewHideTimerId);
                if (self->m_previewVisible && !self->m_previewMouseInside && !self->IsCursorInPreviewOrBridge()) {
                    self->HideWinPreview();
                    if (!self->m_mouseInside) {
                        self->ScheduleHide();
                    }
                }
                return 0;
            }
            if (wParam == kRefreshDebounceTimerId) {
                KillTimer(hWnd, kRefreshDebounceTimerId);
                if (self->m_dragging) {
                    self->m_dirtyLayout = true;
                    return 0;
                }
                if (!self->m_dockVisible) {
                    self->RebuildItems();
                    self->m_dirtyLayout = true;
                    return 0;
                }
                self->RebuildItems();
                self->UpdateGeometryAndRender(true);
                self->m_dirtyLayout = false;
                return 0;
            }
            if (wParam == kTriggerHidePollId) {
                if (self->m_dragging) {
                    return 0;
                }
                POINT pt{};
                if (GetCursorPos(&pt) && self->m_dockVisible) {
                    bool heldOpen = IsIslandPanelOpen() || QpcSeconds() < self->m_startSummonUntil ||
                                    (self->m_previewVisible && (self->m_previewMouseInside || self->IsCursorInPreviewOrBridge()));
                    RECT activeRc{
                        self->m_winX + static_cast<int>(std::floor((self->m_pillLeft - 16.0f) * self->m_dpiScale)),
                        self->m_winY + static_cast<int>(std::floor((self->m_pillTop - 32.0f) * self->m_dpiScale)),
                        self->m_winX + static_cast<int>(std::ceil((self->m_pillRight + 16.0f) * self->m_dpiScale)),
                        self->m_winY + self->m_winHeight
                    };
                    if (!PtInRect(&activeRc, pt) && !self->m_menuOpen && !self->m_dragging) {
                        self->m_mouseInside = false;
                        self->m_hoverIdx = -1;
                        self->m_mouseX = -10000.0f;
                        self->HideTooltip();
                        self->StartAnimTimer();
                        if (!heldOpen) {
                            KillTimer(hWnd, kTriggerHidePollId);
                            self->ScheduleHide();
                        }
                    }
                } else {
                    KillTimer(hWnd, kTriggerHidePollId);
                }
                return 0;
            }
            break;
        case WM_DISPLAYCHANGE:
            self->OnDisplayChange();
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK StandaloneDock::TriggerWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<StandaloneDock*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<StandaloneDock*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    if (self && msg == WM_DPICHANGED) {
        return 0;
    }
    if (self && msg == WM_MOUSEMOVE) {
        self->ShowDock();
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK StandaloneDock::TooltipWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK StandaloneDock::PreviewWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    StandaloneDock* self = g_dockInstance;
    if (!self || !self->m_gfx) return DefWindowProcW(hWnd, msg, wParam, lParam);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hWnd, &ps);
            self->PaintWinPreview(hdc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->m_previewTracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hWnd, 0};
                TrackMouseEvent(&tme);
                self->m_previewTracking = true;
            }
            self->m_previewMouseInside = true;
            KillTimer(self->m_hwnd, kPreviewHideTimerId);
            KillTimer(self->m_hwnd, kHideDelayTimerId);

            const float dipX = macui::PxToDip(static_cast<int>(static_cast<short>(LOWORD(lParam))), self->m_dpiScale);
            const float dipY = macui::PxToDip(static_cast<int>(static_cast<short>(HIWORD(lParam))), self->m_dpiScale);
            int hovCard = -1;
            int hovClose = -1;
            for (int i = 0; i < static_cast<int>(self->m_gfx->previewCards.size()); i++) {
                const auto& c = self->m_gfx->previewCards[i];
                if (dipX >= c.cardRect.left && dipX <= c.cardRect.right &&
                    dipY >= c.cardRect.top && dipY <= c.cardRect.bottom) {
                    hovCard = i;
                    if (dipX >= c.closeRect.left && dipX <= c.closeRect.right &&
                        dipY >= c.closeRect.top && dipY <= c.closeRect.bottom) {
                        hovClose = i;
                    }
                    break;
                }
            }
            SetCursor(LoadCursorW(nullptr, hovCard >= 0 ? IDC_HAND : IDC_ARROW));
            if (hovCard != self->m_previewHoverCard || hovClose != self->m_previewHoverClose) {
                self->m_previewHoverCard = hovCard;
                self->m_previewHoverClose = hovClose;
                self->PaintWinPreview();
                self->UpdatePreviewThumbOpacities();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_previewTracking = false;
            self->m_previewMouseInside = false;
            if (self->m_previewHoverCard != -1 || self->m_previewHoverClose != -1) {
                self->m_previewHoverCard = -1;
                self->m_previewHoverClose = -1;
                self->PaintWinPreview();
                self->UpdatePreviewThumbOpacities();
            }
            SetTimer(self->m_hwnd, kPreviewHideTimerId, 220, nullptr);
            return 0;
        case WM_LBUTTONUP: {
            const float dipX = macui::PxToDip(static_cast<int>(static_cast<short>(LOWORD(lParam))), self->m_dpiScale);
            const float dipY = macui::PxToDip(static_cast<int>(static_cast<short>(HIWORD(lParam))), self->m_dpiScale);
            for (const auto& c : self->m_gfx->previewCards) {
                if (dipX >= c.closeRect.left && dipX <= c.closeRect.right &&
                    dipY >= c.closeRect.top && dipY <= c.closeRect.bottom) {
                    HWND target = c.hwnd;
                    self->HideWinPreview();
                    if (target && IsWindow(target)) {
                        PostMessageW(target, WM_CLOSE, 0, 0);
                    }
                    SetTimer(self->m_hwnd, kRefreshDebounceTimerId, 200, nullptr);
                    return 0;
                }
                if (dipX >= c.cardRect.left && dipX <= c.cardRect.right &&
                    dipY >= c.cardRect.top && dipY <= c.cardRect.bottom) {
                    HWND target = c.hwnd;
                    self->HideWinPreview();
                    self->ActivateDockWindow(target);
                    if (self->m_cfg.autoHide && !self->m_mouseInside) {
                        self->ScheduleHide();
                    }
                    return 0;
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                self->HideWinPreview();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
