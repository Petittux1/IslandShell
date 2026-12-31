#include "finder_shell.h"
#include "finder_archive.h"
#include "finder_neighbors.h"
#include "finder_thumbs.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <ole2.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <unordered_map>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PROPERTYKEY kPkeySize = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 12};
constexpr PROPERTYKEY kPkeyDateModified = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 14};

std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring GetExtensionLower(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLower(name.substr(dot));
}

std::wstring KnownFolderPath(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring res;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        res = p;
        CoTaskMemFree(p);
    }
    return res;
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& child) {
    if (dir.empty()) return child;
    if (dir.back() == L'\\' || dir.back() == L'/') {
        return dir + child;
    }
    return dir + L"\\" + child;
}

bool NeedsPerFileIcon(const std::wstring& extLower) {
    return extLower == L".exe" || extLower == L".lnk" || extLower == L".ico" ||
           extLower == L".url" || extLower == L".scr" || extLower == L".msc";
}

struct ExtTypeCacheEntry {
    int iconIndex = -1;
    std::wstring typeLabel;
};

ExtTypeCacheEntry LookupCachedExtensionMeta(const std::wstring& extLower) {
    static std::unordered_map<std::wstring, ExtTypeCacheEntry> s_cache;
    auto it = s_cache.find(extLower);
    if (it != s_cache.end()) {
        ExtTypeCacheEntry hit = it->second;
        if (hit.typeLabel.empty()) {
            hit.typeLabel = maci18n::T(L"File", L"Fichier", L"\u6587\u4ef6");
        }
        return hit;
    }
    ExtTypeCacheEntry entry;
    std::wstring sample = L"file" + extLower;
    SHFILEINFOW sfi{};
    DWORD_PTR ok = SHGetFileInfoW(
        sample.c_str(),
        FILE_ATTRIBUTE_NORMAL,
        &sfi,
        sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
    if (ok) {
        entry.iconIndex = sfi.iIcon;
        entry.typeLabel = sfi.szTypeName;
    }
    if (s_cache.size() < 512) {
        s_cache.emplace(extLower, entry);
    }
    if (entry.typeLabel.empty()) {
        entry.typeLabel = maci18n::T(L"File", L"Fichier", L"\u6587\u4ef6");
    }
    return entry;
}

std::wstring BuildDoubleNullList(const std::vector<std::wstring>& paths) {
    std::wstring buf;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        buf.append(p);
        buf.push_back(L'\0');
    }
    buf.push_back(L'\0');
    return buf;
}

bool GetUniquePathInDir(const std::wstring& dir, const std::wstring& baseName,
                        const std::wstring& ext, std::wstring& outPath) {
    std::wstring cand = JoinPath(dir, baseName + ext);
    if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
        outPath = std::move(cand);
        return true;
    }
    for (int i = 2; i < 1000; i++) {
        cand = JoinPath(dir, baseName + L" (" + std::to_wstring(i) + L")" + ext);
        if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
            outPath = std::move(cand);
            return true;
        }
    }
    return false;
}

bool IsDriveRootPath(const std::wstring& p) {
    return p.size() == 3 && iswalpha(p[0]) && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/');
}

HBITMAP DecodeImageViaWic(const std::wstring& path, int maxDim) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) return nullptr;

    UINT dstW = srcW, dstH = srcH;
    if (maxDim > 0 && (srcW > static_cast<UINT>(maxDim) || srcH > static_cast<UINT>(maxDim))) {
        double scale = static_cast<double>(maxDim) / static_cast<double>(std::max(srcW, srcH));
        dstW = std::max<UINT>(1, static_cast<UINT>(srcW * scale + 0.5));
        dstH = std::max<UINT>(1, static_cast<UINT>(srcH * scale + 0.5));
    }

    ComPtr<IWICBitmapSource> source = frame;
    if (dstW != srcW || dstH != srcH) {
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            source = scaler;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
    if (FAILED(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(dstW);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(dstH);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return nullptr;
    }

    UINT stride = dstW * 4;
    if (FAILED(conv->CopyPixels(nullptr, stride, stride * dstH, static_cast<BYTE*>(bits)))) {
        DeleteObject(hBmp);
        return nullptr;
    }
    return hBmp;
}

}  // namespace

bool IsVirtualThisPc(const std::wstring& path) {
    return _wcsicmp(path.c_str(), kPathThisPc) == 0;
}

bool IsVirtualRecycleBin(const std::wstring& path) {
    return _wcsicmp(path.c_str(), kPathRecycleBin) == 0;
}

bool IsRealDirectoryPath(const std::wstring& path) {
    if (path.empty() || IsVirtualThisPc(path) || IsVirtualRecycleBin(path) || IsArchiveUri(path)) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsImageExt(const std::wstring& nameOrPath) {
    if (IsRawImageExt(nameOrPath)) return true;
    std::wstring ext = GetExtensionLower(nameOrPath);
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".webp" ||
           ext == L".bmp" || ext == L".gif" || ext == L".tif" || ext == L".tiff" ||
           ext == L".heic" || ext == L".avif" || ext == L".ico" || ext == L".jfif";
}

bool IsPreviewableMediaExt(const std::wstring& nameOrPath) {
    if (IsImageExt(nameOrPath)) return true;
    std::wstring ext = GetExtensionLower(nameOrPath);
    return ext == L".mp4" || ext == L".mkv" || ext == L".mov" || ext == L".avi" ||
           ext == L".webm" || ext == L".wmv" || ext == L".m4v" || ext == L".pdf";
}

std::wstring NormalizeDirectoryPath(const std::wstring& path) {
    if (path.empty()) return kPathThisPc;
    if (IsVirtualThisPc(path)) return kPathThisPc;
    if (IsVirtualRecycleBin(path)) return kPathRecycleBin;

    std::wstring clean = path;
    for (auto& c : clean) {
        if (c == L'/') c = L'\\';
    }
    if (clean.size() == 2 && iswalpha(clean[0]) && clean[1] == L':') {
        clean.push_back(L'\\');
    }
    while (clean.size() > 3 && clean.back() == L'\\') {
        clean.pop_back();
    }
    return clean;
}

std::wstring ResolveNavigationPath(const std::wstring& raw) {
    auto trimWs = [](std::wstring& str) {
        constexpr PCWSTR kWs = L" \t\r\n";
        size_t first = str.find_first_not_of(kWs);
        if (first == std::wstring::npos) {
            str.clear();
            return;
        }
        size_t last = str.find_last_not_of(kWs);
        str = str.substr(first, last - first + 1);
    };

    std::wstring s = raw;
    trimWs(s);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
        trimWs(s);
    }
    if (s.empty()) return L"";
    if (IsVirtualThisPc(s) || IsVirtualRecycleBin(s) || IsArchiveUri(s)) return s;

    if (s.find(L'%') != std::wstring::npos) {
        DWORD needed = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
        if (needed > 0) {
            std::wstring exp(needed, L'\0');
            DWORD written = ExpandEnvironmentStringsW(s.c_str(), exp.data(), needed);
            if (written > 0 && written <= needed) {
                exp.resize(written - 1);
                s = std::move(exp);
            }
        }
    }

    if (s == L"~" || (s.size() >= 2 && s[0] == L'~' && (s[1] == L'\\' || s[1] == L'/'))) {
        std::wstring home = KnownFolderPath(FOLDERID_Profile);
        if (!home.empty()) {
            s = home + s.substr(1);
        }
    }

    if (s.size() >= 6 && _wcsnicmp(s.c_str(), L"shell:", 6) == 0) {
        if (_wcsicmp(s.c_str(), L"shell:RecycleBinFolder") == 0) {
            return kPathRecycleBin;
        }
        if (_wcsicmp(s.c_str(), L"shell:MyComputerFolder") == 0) {
            return kPathThisPc;
        }
        UniquePidl pidl;
        if (SUCCEEDED(SHParseDisplayName(s.c_str(), nullptr, pidl.OutParam(), 0, nullptr)) && pidl.Valid()) {
            WCHAR buf[MAX_PATH * 2]{};
            if (SHGetPathFromIDListW(pidl.Get(), buf) && buf[0]) {
                s = buf;
            }
        }
    }

    return NormalizeDirectoryPath(s);
}

std::wstring GetParentNavigationPath(const std::wstring& path) {
    if (IsVirtualThisPc(path)) return kPathThisPc;
    if (IsVirtualRecycleBin(path)) return kPathThisPc;
    if (IsArchiveUri(path)) return GetParentArchiveUri(path);
    std::wstring norm = NormalizeDirectoryPath(path);
    if (IsDriveRootPath(norm)) {
        return kPathThisPc;
    }
    if (norm.size() > 2 && norm[0] == L'\\' && norm[1] == L'\\') {
        size_t sep = norm.find_last_of(L'\\');
        if (sep == std::wstring::npos || sep <= 2) return kPathThisPc;
        std::wstring parent = norm.substr(0, sep);
        if (parent.find(L'\\', 2) == std::wstring::npos) return kPathThisPc;
        return parent;
    }
    size_t pos = norm.find_last_of(L'\\');
    if (pos == std::wstring::npos) return kPathThisPc;
    if (pos == 2 && norm[1] == L':') {
        return norm.substr(0, 3);
    }
    return norm.substr(0, pos);
}

bool IsExecutableExt(const std::wstring& nameOrPath) {
    std::wstring ext = GetExtensionLower(nameOrPath);
    return ext == L".exe" || ext == L".lnk" || ext == L".bat" ||
           ext == L".cmd" || ext == L".ps1" || ext == L".msi";
}

bool IsArchiveExt(const std::wstring& nameOrPath) {
    return IsBrowsableArchiveExt(nameOrPath);
}

std::vector<SidebarPlace> GetSidebarPlaces() {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::vector<SidebarPlace> places;
    places.push_back({maci18n::Pick(lang, L"This PC", L"Ce PC", L"\u6b64\u7535\u8111"), kPathThisPc, L'\uE770'});

    auto addKnown = [&](PCWSTR label, REFKNOWNFOLDERID id, WCHAR glyph) {
        std::wstring p = KnownFolderPath(id);
        if (!p.empty()) {
            places.push_back({label, std::move(p), glyph});
        }
    };
    addKnown(maci18n::Pick(lang, L"Desktop", L"Bureau", L"\u684c\u9762"), FOLDERID_Desktop, L'\uE8FC');
    addKnown(maci18n::Pick(lang, L"Downloads", L"T\u00e9l\u00e9chargements", L"\u4e0b\u8f7d"), FOLDERID_Downloads, L'\uE896');
    addKnown(maci18n::Pick(lang, L"Documents", L"Documents", L"\u6587\u6863"), FOLDERID_Documents, L'\uE8A5');
    addKnown(maci18n::Pick(lang, L"Pictures", L"Images", L"\u56fe\u7247"), FOLDERID_Pictures, L'\uEB9F');
    addKnown(maci18n::Pick(lang, L"Music", L"Musique", L"\u97f3\u4e50"), FOLDERID_Music, L'\uEC4F');
    addKnown(maci18n::Pick(lang, L"Videos", L"Vid\u00e9os", L"\u89c6\u9891"), FOLDERID_Videos, L'\uE714');
    places.push_back({maci18n::Pick(lang, L"Recycle Bin", L"Corbeille", L"\u56de\u6536\u7ad9"), kPathRecycleBin, L'\uE74D'});
    return places;
}

namespace {

bool IsExcludedCloudText(const std::wstring& s) {
    if (s.empty()) return false;
    std::wstring low = ToLower(s);
    return low.find(L"baidu") != std::wstring::npos ||
           low.find(L"baidunetdisk") != std::wstring::npos ||
           low.find(L"\u767e\u5ea6") != std::wstring::npos ||
           low.find(L"quark") != std::wstring::npos ||
           low.find(L"\u5938\u514b") != std::wstring::npos;
}

std::wstring ExpandEnvW(const std::wstring& input) {
    if (input.empty() || input.find(L'%') == std::wstring::npos) return input;
    DWORD needed = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
    if (needed == 0 || needed > 32768) return input;
    std::wstring out(needed, L'\0');
    DWORD written = ExpandEnvironmentStringsW(input.c_str(), out.data(), needed);
    if (written == 0) return input;
    if (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

std::wstring ResolveIndirectOrRaw(const std::wstring& raw) {
    if (raw.empty()) return {};
    if (raw[0] == L'@') {
        WCHAR buf[512]{};
        if (SUCCEEDED(SHLoadIndirectString(raw.c_str(), buf, ARRAYSIZE(buf), nullptr)) && buf[0]) {
            return buf;
        }
    }
    return raw;
}

std::wstring LeafNameOfPath(const std::wstring& path) {
    std::wstring p = path;
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

std::wstring RegReadStringValue(HKEY hKey, PCWSTR valueName) {
    DWORD type = 0;
    DWORD cb = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &cb) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || cb < sizeof(WCHAR)) {
        return {};
    }
    std::wstring val(cb / sizeof(WCHAR), L'\0');
    if (RegQueryValueExW(hKey, valueName, nullptr, &type,
                         reinterpret_cast<LPBYTE>(val.data()), &cb) != ERROR_SUCCESS) {
        return {};
    }
    while (!val.empty() && val.back() == L'\0') val.pop_back();
    return (type == REG_EXPAND_SZ) ? ExpandEnvW(val) : val;
}

std::wstring CurrentUserSidString() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return {};
    }
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
    std::wstring result;
    if (needed > 0) {
        std::vector<BYTE> buf(needed);
        if (GetTokenInformation(hToken, TokenUser, buf.data(), needed, &needed)) {
            auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
            LPWSTR sidStr = nullptr;
            if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
                result = sidStr;
                LocalFree(sidStr);
            }
        }
    }
    CloseHandle(hToken);
    return result;
}

}  // namespace

std::vector<SidebarPlace> GetCloudSidebarPlaces() {
    std::vector<SidebarPlace> result;
    std::vector<std::wstring> seenNorm;

    auto addNormSeen = [&](const std::wstring& p) {
        if (p.empty()) return;
        std::wstring norm = ToLower(NormalizeDirectoryPath(p));
        if (!norm.empty()) seenNorm.push_back(std::move(norm));
    };
    // Avoid duplicating standard Favorites folders.
    for (const KNOWNFOLDERID* kf : {
             &FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents,
             &FOLDERID_Pictures, &FOLDERID_Music, &FOLDERID_Videos}) {
        addNormSeen(KnownFolderPath(*kf));
    }

    auto tryAdd = [&](const std::wstring& keyHint, const std::wstring& rawLabel,
                      const std::wstring& rawPath) {
        std::wstring path = ExpandEnvW(rawPath);
        while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) {
            path.pop_back();
        }
        if (path.empty() || !IsRealDirectoryPath(path)) return;

        std::wstring label = ResolveIndirectOrRaw(rawLabel);
        if (label.empty()) label = LeafNameOfPath(path);
        if (label.empty()) return;

        if (IsExcludedCloudText(keyHint) || IsExcludedCloudText(label) || IsExcludedCloudText(path)) {
            return;
        }

        std::wstring norm = ToLower(NormalizeDirectoryPath(path));
        if (norm.empty()) return;
        if (std::find(seenNorm.begin(), seenNorm.end(), norm) != seenNorm.end()) {
            return;
        }
        seenNorm.push_back(std::move(norm));
        result.push_back({std::move(label), std::move(path), L'\uE753'});
    };

    // 1. Official Windows Cloud Files API (SyncRootManager)
    const std::wstring userSid = CurrentUserSidString();
    if (!userSid.empty()) {
        HKEY hSrm = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SyncRootManager",
                          0, KEY_READ, &hSrm) == ERROR_SUCCESS) {
            WCHAR subName[512]{};
            for (DWORD idx = 0;; idx++) {
                DWORD subLen = ARRAYSIZE(subName);
                if (RegEnumKeyExW(hSrm, idx, subName, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                    break;
                }
                HKEY hEntry = nullptr;
                if (RegOpenKeyExW(hSrm, subName, 0, KEY_READ, &hEntry) != ERROR_SUCCESS) {
                    continue;
                }
                std::wstring disp = RegReadStringValue(hEntry, L"DisplayNameResource");
                HKEY hRoots = nullptr;
                if (RegOpenKeyExW(hEntry, L"UserSyncRoots", 0, KEY_READ, &hRoots) == ERROR_SUCCESS) {
                    std::wstring syncPath = RegReadStringValue(hRoots, userSid.c_str());
                    if (!syncPath.empty()) {
                        tryAdd(subName, disp, syncPath);
                    }
                    RegCloseKey(hRoots);
                }
                RegCloseKey(hEntry);
            }
            RegCloseKey(hSrm);
        }
    }

    // 2. HKCU Explorer Desktop\NameSpace entries backed by a real TargetFolderPath
    {
        HKEY hNs = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Desktop\\NameSpace",
                          0, KEY_READ, &hNs) == ERROR_SUCCESS) {
            WCHAR clsid[128]{};
            for (DWORD idx = 0;; idx++) {
                DWORD len = ARRAYSIZE(clsid);
                if (RegEnumKeyExW(hNs, idx, clsid, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
                    break;
                }
                std::wstring nsDef;
                {
                    HKEY hSub = nullptr;
                    if (RegOpenKeyExW(hNs, clsid, 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
                        nsDef = RegReadStringValue(hSub, nullptr);
                        RegCloseKey(hSub);
                    }
                }
                std::wstring clsKeyPath = std::wstring(L"Software\\Classes\\CLSID\\") + clsid;
                HKEY hCls = nullptr;
                if (RegOpenKeyExW(HKEY_CURRENT_USER, clsKeyPath.c_str(), 0, KEY_READ, &hCls) != ERROR_SUCCESS) {
                    continue;
                }
                DWORD pinned = 1;
                DWORD pCb = sizeof(pinned);
                DWORD pType = 0;
                if (RegQueryValueExW(hCls, L"System.IsPinnedToNameSpaceTree", nullptr, &pType,
                                     reinterpret_cast<LPBYTE>(&pinned), &pCb) == ERROR_SUCCESS &&
                    pType == REG_DWORD && pinned == 0) {
                    RegCloseKey(hCls);
                    continue;
                }
                std::wstring targetPath;
                {
                    HKEY hBag = nullptr;
                    if (RegOpenKeyExW(hCls, L"Instance\\InitPropertyBag", 0, KEY_READ, &hBag) == ERROR_SUCCESS) {
                        targetPath = RegReadStringValue(hBag, L"TargetFolderPath");
                        RegCloseKey(hBag);
                    }
                }
                if (!targetPath.empty()) {
                    std::wstring label = RegReadStringValue(hCls, L"LocalizedString");
                    if (label.empty()) label = RegReadStringValue(hCls, nullptr);
                    if (label.empty()) label = nsDef;
                    tryAdd(clsid, label, targetPath);
                }
                RegCloseKey(hCls);
            }
            RegCloseKey(hNs);
        }
    }

    // 3. OneDrive environment variables fallback
    for (PCWSTR envName : {L"OneDriveCommercial", L"OneDriveConsumer", L"OneDrive"}) {
        WCHAR envBuf[MAX_PATH * 2]{};
        DWORD n = GetEnvironmentVariableW(envName, envBuf, ARRAYSIZE(envBuf));
        if (n > 0 && n < ARRAYSIZE(envBuf)) {
            std::wstring p(envBuf, n);
            std::wstring leaf = LeafNameOfPath(p);
            tryAdd(envName, leaf.empty() ? std::wstring(L"OneDrive") : leaf, p);
        }
    }

    std::sort(result.begin(), result.end(), [](const SidebarPlace& a, const SidebarPlace& b) {
        const bool aOd = ToLower(a.label).find(L"onedrive") != std::wstring::npos;
        const bool bOd = ToLower(b.label).find(L"onedrive") != std::wstring::npos;
        if (aOd != bOd) return aOd;
        return _wcsicmp(a.label.c_str(), b.label.c_str()) < 0;
    });
    return result;
}

std::vector<std::wstring> GetRecentFilePaths(int maxCount) {
    std::vector<std::wstring> out;
    std::wstring recentDir = KnownFolderPath(FOLDERID_Recent);
    if (recentDir.empty() || maxCount <= 0) return out;

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((recentDir + L"\\*.lnk").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return out;
    std::vector<std::pair<FILETIME, std::wstring>> found;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring lnk = recentDir + L"\\" + fd.cFileName;
        ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link) continue;
        ComPtr<IPersistFile> pf;
        if (FAILED(link.As(&pf)) || !pf || FAILED(pf->Load(lnk.c_str(), STGM_READ))) continue;
        WCHAR target[MAX_PATH * 2]{};
        if (FAILED(link->GetPath(target, static_cast<int>(std::size(target)), nullptr, 0)) || target[0] == 0) continue;
        DWORD attr = GetFileAttributesW(target);
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) continue;
        FILETIME ft = fd.ftLastWriteTime;
        found.push_back({ft, target});
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return CompareFileTime(&a.first, &b.first) > 0;
    });
    for (const auto& entry : found) {
        std::wstring norm = ToLower(NormalizeDirectoryPath(entry.second));
        bool dup = false;
        for (const auto& ex : out) {
            if (ToLower(NormalizeDirectoryPath(ex)) == norm) { dup = true; break; }
        }
        if (!dup) out.push_back(entry.second);
        if (static_cast<int>(out.size()) >= maxCount) break;
    }
    return out;
}

bool EnumerateDirectory(const std::wstring& path, bool showHidden, std::vector<FinderItem>& out) {
    out.clear();
    std::wstring dir = NormalizeDirectoryPath(path);
    std::wstring query = JoinPath(dir, L"*");

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(
        query.c_str(),
        FindExInfoBasic,
        &fd,
        FindExSearchNameMatch,
        nullptr,
        FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return false;
    }

    static int s_genericDirIcon = -1;
    if (s_genericDirIcon < 0) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                           SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
            s_genericDirIcon = sfi.iIcon;
        }
    }

    const maci18n::UiLang lang = maci18n::GetUiLang();
    PCWSTR folderLabel = maci18n::Pick(lang, L"Folder", L"Dossier", L"\u6587\u4ef6\u5939");
    // Pure zero-disk-seek fast pass: NO per-file SHGetFileInfo without SHGFI_USEFILEATTRIBUTES!
    out.reserve(256);
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        const bool isHidden = (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        if (!showHidden && isHidden) {
            continue;
        }

        FinderItem item;
        item.name = fd.cFileName;
        item.fullPath = JoinPath(dir, fd.cFileName);
        item.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        item.isHidden = isHidden;
        item.modifiedTime = fd.ftLastWriteTime;
        // Zero-I/O cloud sync badge detection from NTFS/Cloud Files attributes
        const DWORD attrs = fd.dwFileAttributes;
        if (attrs & (0x00400000u | 0x00040000u | FILE_ATTRIBUTE_OFFLINE)) {
            item.cloudState = CloudSyncState::CloudOnly;
        } else if (attrs & (0x00080000u | 0x00100000u)) {
            item.cloudState = CloudSyncState::Synced;
        }

        if (item.isDir) {
            item.sizeBytes = 0;
            item.typeLabel = folderLabel;
            item.iconIndex = s_genericDirIcon;
            item.needsAsyncIcon = (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
        } else {
            ULARGE_INTEGER sz{};
            sz.LowPart = fd.nFileSizeLow;
            sz.HighPart = fd.nFileSizeHigh;
            item.sizeBytes = sz.QuadPart;

            std::wstring extLower = GetExtensionLower(item.name);
            auto meta = LookupCachedExtensionMeta(extLower);
            item.iconIndex = meta.iconIndex;
            item.typeLabel = meta.typeLabel;
            item.isPreviewable = IsPreviewableMediaExt(item.name);
            item.needsAsyncIcon = NeedsPerFileIcon(extLower) || item.isPreviewable;
        }

        out.push_back(std::move(item));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    return true;
}

bool EnumerateThisPc(std::vector<FinderItem>& itemsOut, std::vector<DriveInfo>& drivesOut) {
    itemsOut.clear();
    drivesOut.clear();

    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if ((mask & (1u << i)) == 0) continue;
        WCHAR root[4] = {static_cast<WCHAR>(L'A' + i), L':', L'\\', L'\0'};
        UINT dtype = GetDriveTypeW(root);
        if (dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) continue;

        WCHAR volName[MAX_PATH]{};
        GetVolumeInformationW(root, volName, ARRAYSIZE(volName), nullptr, nullptr, nullptr, nullptr, 0);

        SHFILEINFOW sfi{};
        SHGetFileInfoW(root, FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                       SHGFI_SYSICONINDEX | SHGFI_DISPLAYNAME | SHGFI_TYPENAME);

        ULARGE_INTEGER avail{}, total{}, freeB{};
        GetDiskFreeSpaceExW(root, &avail, &total, &freeB);

        const maci18n::UiLang lang = maci18n::GetUiLang();
        WCHAR letterStr[8]{};
        swprintf_s(letterStr, L"(%c:)", static_cast<WCHAR>(L'A' + i));
        std::wstring disp = sfi.szDisplayName[0]
            ? std::wstring(sfi.szDisplayName)
            : (volName[0] ? (std::wstring(volName) + L" " + letterStr)
                          : (std::wstring(maci18n::Pick(lang, L"Local Disk ", L"Disque local ", L"\u672c\u5730\u78c1\u76d8 ")) + letterStr));

        std::wstring typeLabel;
        switch (dtype) {
            case DRIVE_REMOVABLE: typeLabel = maci18n::Pick(lang, L"Removable Disk", L"Disque amovible", L"\u53ef\u79fb\u52a8\u78c1\u76d8"); break;
            case DRIVE_FIXED:     typeLabel = maci18n::Pick(lang, L"Local Disk", L"Disque local", L"\u672c\u5730\u78c1\u76d8"); break;
            case DRIVE_REMOTE:    typeLabel = maci18n::Pick(lang, L"Network Drive", L"Lecteur r\u00e9seau", L"\u7f51\u7edc\u9a71\u52a8\u5668"); break;
            case DRIVE_CDROM:     typeLabel = maci18n::Pick(lang, L"CD/DVD Drive", L"Lecteur optique", L"\u5149\u9a71"); break;
            case DRIVE_RAMDISK:   typeLabel = maci18n::Pick(lang, L"RAM Disk", L"Disque RAM", L"RAM \u78c1\u76d8"); break;
            default:              typeLabel = sfi.szTypeName[0] ? sfi.szTypeName : maci18n::Pick(lang, L"Drive", L"Lecteur", L"\u9a71\u52a8\u5668"); break;
        }

        DriveInfo di;
        di.root = root;
        di.displayName = disp;
        di.typeLabel = typeLabel;
        di.totalBytes = total.QuadPart;
        di.freeBytes = avail.QuadPart;
        di.iconIndex = sfi.iIcon;
        drivesOut.push_back(di);

        FinderItem item;
        item.name = disp;
        item.fullPath = root;
        item.typeLabel = typeLabel;
        item.sizeBytes = total.QuadPart;
        item.freeBytes = avail.QuadPart;
        if (total.QuadPart > 0) {
            item.extraColumn = macui::FormatBytesZh(avail.QuadPart) +
                               maci18n::Pick(lang, L" free / ", L" libres / ", L" \u53ef\u7528 / \u5171 ") +
                               macui::FormatBytesZh(total.QuadPart);
        }
        item.isDir = true;
        item.isDrive = true;
        item.iconIndex = sfi.iIcon;
        itemsOut.push_back(std::move(item));
    }
    return true;
}

bool EnumerateRecycleBin(std::vector<FinderItem>& out) {
    out.clear();
    UniquePidl binPidl;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, binPidl.OutParam())) ||
        !binPidl.Valid()) {
        return false;
    }

    ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop)) || !desktop) return false;

    ComPtr<IShellFolder> binFolder;
    if (FAILED(desktop->BindToObject(binPidl.Get(), nullptr, IID_PPV_ARGS(&binFolder))) || !binFolder) {
        return false;
    }

    ComPtr<IShellFolder2> binFolder2;
    binFolder.As(&binFolder2);

    ComPtr<IEnumIDList> enumerator;
    HRESULT hr = binFolder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN,
                                        &enumerator);
    if (FAILED(hr) || !enumerator) return false;

    int genericIcon = -1;
    {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L"file", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                           SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
            genericIcon = sfi.iIcon;
        }
    }

    LPITEMIDLIST rawChild = nullptr;
    ULONG fetched = 0;
    while (enumerator->Next(1, &rawChild, &fetched) == S_OK && fetched == 1) {
        UniquePidl child(rawChild);
        FinderItem item;
        item.isRecycleItem = true;
        item.recyclePidl = child;

        STRRET sr{};
        if (SUCCEEDED(binFolder->GetDisplayNameOf(child.Get(), SHGDN_NORMAL, &sr))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(StrRetToStrW(&sr, child.Get(), &p)) && p) {
                item.name = p;
                CoTaskMemFree(p);
            }
        }
        if (SUCCEEDED(binFolder->GetDisplayNameOf(child.Get(), SHGDN_FORPARSING, &sr))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(StrRetToStrW(&sr, child.Get(), &p)) && p) {
                item.fullPath = p;
                CoTaskMemFree(p);
            }
        }

        SFGAOF attrs = SFGAO_FOLDER;
        LPCITEMIDLIST pidlArr[1] = {child.Get()};
        if (SUCCEEDED(binFolder->GetAttributesOf(1, pidlArr, &attrs))) {
            item.isDir = (attrs & SFGAO_FOLDER) != 0;
        }

        if (binFolder2) {
            SHELLDETAILS sd{};
            if (SUCCEEDED(binFolder2->GetDetailsOf(child.Get(), 1, &sd))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(StrRetToStrW(&sd.str, child.Get(), &p)) && p) {
                    item.extraColumn = p;
                    CoTaskMemFree(p);
                }
            }
            VARIANT v{};
            VariantInit(&v);
            if (SUCCEEDED(binFolder2->GetDetailsEx(child.Get(), &kPkeySize, &v))) {
                if (V_VT(&v) == VT_UI8) item.sizeBytes = V_UI8(&v);
                else if (V_VT(&v) == VT_UI4) item.sizeBytes = V_UI4(&v);
                else if (V_VT(&v) == VT_I8 && V_I8(&v) > 0) item.sizeBytes = static_cast<uint64_t>(V_I8(&v));
                VariantClear(&v);
            }
            VariantInit(&v);
            if (SUCCEEDED(binFolder2->GetDetailsEx(child.Get(), &kPkeyDateModified, &v))) {
                if (V_VT(&v) == VT_DATE) {
                    SYSTEMTIME st{};
                    FILETIME ftLocal{};
                    if (VariantTimeToSystemTime(V_DATE(&v), &st) &&
                        SystemTimeToFileTime(&st, &ftLocal)) {
                        LocalFileTimeToFileTime(&ftLocal, &item.modifiedTime);
                    }
                }
                VariantClear(&v);
            }
        }

        item.typeLabel = item.isDir
            ? maci18n::T(L"Folder", L"Dossier", L"\u6587\u4ef6\u5939")
            : maci18n::T(L"Deleted item", L"\u00c9l\u00e9ment supprim\u00e9", L"\u5df2\u5220\u9664\u9879\u76ee");
        item.iconIndex = genericIcon;
        if (!item.name.empty()) {
            SHFILEINFOW sfi{};
            DWORD fileAttr = item.isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            if (SHGetFileInfoW(item.name.c_str(), fileAttr, &sfi, sizeof(sfi),
                               SHGFI_SYSICONINDEX | SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
                item.iconIndex = sfi.iIcon;
                if (sfi.szTypeName[0]) item.typeLabel = sfi.szTypeName;
            }
        }

        out.push_back(std::move(item));
    }
    return true;
}

int FetchExactSystemIconIndex(const std::wstring& fullPath, bool isDir) {
    if (fullPath.empty()) return -1;
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(fullPath.c_str(),
                       isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
                       &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
        return sfi.iIcon;
    }
    return -1;
}

bool IsFileCurrentlyBeingWritten(const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    // Omit FILE_SHARE_WRITE so Windows reports ERROR_SHARING_VIOLATION if another
    // process still holds a write handle (e.g. a recorder finalizing a video).
    HANDLE h = CreateFileW(fullPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION;
    }
    CloseHandle(h);
    return false;
}

HBITMAP LoadShellThumbnailHBitmap(const std::wstring& fullPath, int targetPx) {
    if (fullPath.empty() || targetPx <= 0) return nullptr;
    if (IsFileCurrentlyBeingWritten(fullPath)) return nullptr;

    ComPtr<IShellItem> shellItem;
    if (SUCCEEDED(SHCreateItemFromParsingName(fullPath.c_str(), nullptr, IID_PPV_ARGS(&shellItem))) &&
        shellItem) {
        ComPtr<IShellItemImageFactory> imgFactory;
        if (SUCCEEDED(shellItem.As(&imgFactory)) && imgFactory) {
            HBITMAP hBmp = nullptr;
            SIZE sz{targetPx, targetPx};
            if (SUCCEEDED(imgFactory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hBmp)) &&
                hBmp) {
                return hBmp;
            }
            if (IsImageExt(fullPath)) {
                if (SUCCEEDED(imgFactory->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hBmp)) &&
                    hBmp) {
                    return hBmp;
                }
            }
        }
    }

    if (IsImageExt(fullPath)) {
        return DecodeImageViaWic(fullPath, targetPx);
    }
    return nullptr;
}

bool QueryImageDimensions(const std::wstring& fullPath, int& widthOut, int& heightOut) {
    widthOut = 0;
    heightOut = 0;
    if (!IsImageExt(fullPath)) return false;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(fullPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;
    UINT w = 0, h = 0;
    if (SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0) {
        widthOut = static_cast<int>(w);
        heightOut = static_cast<int>(h);
        return true;
    }
    return false;
}

std::vector<uint8_t> ExtractBgraPixels(HBITMAP hBmp, int& wOut, int& hOut) {
    wOut = 0;
    hOut = 0;
    if (!hBmp) return {};
    BITMAP bm{};
    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight == 0) {
        return {};
    }
    const int w = bm.bmWidth;
    const int h = std::abs(bm.bmHeight);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    HDC hdc = GetDC(nullptr);
    int scan = GetDIBits(hdc, hBmp, 0, static_cast<UINT>(h), pixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (scan == 0) return {};

    // Fix XRGB thumbnails whose alpha byte was left at 0 by shell handlers
    bool anyAlphaNonZero = false;
    for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) {
            anyAlphaNonZero = true;
            break;
        }
    }
    if (!anyAlphaNonZero) {
        for (size_t i = 3; i < pixels.size(); i += 4) {
            pixels[i] = 255;
        }
    } else {
        // Ensure premultiplied/saturated RGB never exceeds alpha if straight vs premul ambiguous
        for (size_t i = 0; i < pixels.size(); i += 4) {
            uint8_t a = pixels[i + 3];
            uint8_t mx = std::max({pixels[i], pixels[i + 1], pixels[i + 2]});
            if (mx > a) {
                pixels[i] = static_cast<uint8_t>((static_cast<unsigned>(pixels[i]) * a) / 255);
                pixels[i + 1] = static_cast<uint8_t>((static_cast<unsigned>(pixels[i + 1]) * a) / 255);
                pixels[i + 2] = static_cast<uint8_t>((static_cast<unsigned>(pixels[i + 2]) * a) / 255);
            }
        }
    }

    wOut = w;
    hOut = h;
    return pixels;
}

HBITMAP ComposeThumbnailTile(HBITMAP srcBmp, int tileSize) {
    if (!srcBmp || tileSize <= 0) return nullptr;
    int srcW = 0, srcH = 0;
    std::vector<uint8_t> src = ExtractBgraPixels(srcBmp, srcW, srcH);
    if (src.empty() || srcW <= 0 || srcH <= 0) return nullptr;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = tileSize;
    bmi.bmiHeader.biHeight = -tileSize;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* dstBits = nullptr;
    HBITMAP dstBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &dstBits, nullptr, 0);
    if (!dstBmp || !dstBits) {
        if (dstBmp) DeleteObject(dstBmp);
        return nullptr;
    }

    auto* dst = static_cast<uint32_t*>(dstBits);
    const uint32_t bgPx = 0xFF1B1D24;
    const uint32_t borderPx = 0xFF2D313C;

    const int pad = std::max(4, tileSize / 16);
    const int avail = std::max(8, tileSize - pad * 2);
    double scale = std::min(static_cast<double>(avail) / srcW, static_cast<double>(avail) / srcH);
    int drawW = std::max(1, static_cast<int>(srcW * scale + 0.5));
    int drawH = std::max(1, static_cast<int>(srcH * scale + 0.5));
    int offX = (tileSize - drawW) / 2;
    int offY = (tileSize - drawH) / 2;

    for (int y = 0; y < tileSize; y++) {
        for (int x = 0; x < tileSize; x++) {
            bool onFrame = (x == offX - 1 || x == offX + drawW) && (y >= offY - 1 && y <= offY + drawH);
            bool onFrameH = (y == offY - 1 || y == offY + drawH) && (x >= offX - 1 && x <= offX + drawW);
            dst[y * tileSize + x] = (onFrame || onFrameH) ? borderPx : bgPx;
        }
    }

    for (int dy = 0; dy < drawH; dy++) {
        float sy = (drawH > 1) ? (static_cast<float>(dy) * (srcH - 1) / (drawH - 1)) : 0.0f;
        int y0 = static_cast<int>(sy);
        int y1 = std::min(y0 + 1, srcH - 1);
        float fy = sy - y0;

        for (int dx = 0; dx < drawW; dx++) {
            float sx = (drawW > 1) ? (static_cast<float>(dx) * (srcW - 1) / (drawW - 1)) : 0.0f;
            int x0 = static_cast<int>(sx);
            int x1 = std::min(x0 + 1, srcW - 1);
            float fx = sx - x0;

            auto sampleChan = [&](int ch) -> float {
                float p00 = src[(y0 * srcW + x0) * 4 + ch];
                float p10 = src[(y0 * srcW + x1) * 4 + ch];
                float p01 = src[(y1 * srcW + x0) * 4 + ch];
                float p11 = src[(y1 * srcW + x1) * 4 + ch];
                float top = p00 + (p10 - p00) * fx;
                float bot = p01 + (p11 - p01) * fx;
                return top + (bot - top) * fy;
            };

            float sa = sampleChan(3) / 255.0f;
            float invA = 1.0f - sa;
            uint32_t outB = std::clamp<int>(static_cast<int>(sampleChan(0) + 0x24 * invA + 0.5f), 0, 255);
            uint32_t outG = std::clamp<int>(static_cast<int>(sampleChan(1) + 0x1D * invA + 0.5f), 0, 255);
            uint32_t outR = std::clamp<int>(static_cast<int>(sampleChan(2) + 0x1B * invA + 0.5f), 0, 255);
            dst[(offY + dy) * tileSize + (offX + dx)] = 0xFF000000u | (outR << 16) | (outG << 8) | outB;
        }
    }

    return dstBmp;
}

namespace {

// Copies one image out of a system image list into top-down BGRA pixels.
bool ReadImageListIconBgra(HIMAGELIST il, int sysIconIdx, int& wOut, int& hOut,
                           std::vector<uint8_t>& out) {
    wOut = 0;
    hOut = 0;
    out.clear();
    if (!il || sysIconIdx < 0) return false;

    IMAGEINFO info{};
    if (!ImageList_GetImageInfo(il, sysIconIdx, &info) || !info.hbmImage) return false;
    const int left = info.rcImage.left;
    const int top = info.rcImage.top;
    const int w = info.rcImage.right - left;
    const int h = info.rcImage.bottom - top;
    if (w <= 0 || h <= 0) return false;

    int stripW = 0;
    int stripH = 0;
    std::vector<uint8_t> strip = ExtractBgraPixels(info.hbmImage, stripW, stripH);
    if (strip.empty() || stripW < left + w || stripH < top + h) return false;

    out.assign(static_cast<size_t>(w) * h * 4, 0);
    for (int y = 0; y < h; y++) {
        std::memcpy(out.data() + static_cast<size_t>(y) * w * 4,
                    strip.data() + (static_cast<size_t>(y + top) * stripW + left) * 4,
                    static_cast<size_t>(w) * 4);
    }

    bool anyVisible = false;
    for (size_t i = 3; i < out.size(); i += 4) {
        if (out[i] != 0) {
            anyVisible = true;
            break;
        }
    }
    if (!anyVisible) return false;

    wOut = w;
    hOut = h;
    return true;
}

}  // namespace

// Scales one shell icon into a tile with a bilinear filter and alpha blend.
// The image list is picked by the caller: small tiles use the 48px list and
// large tiles use the 256px list, so the icon fills the tile at every zoom step.
HBITMAP ComposeIconTile(HIMAGELIST sysIcons, HIMAGELIST fallbackIcons, int sysIconIdx,
                        int tileSize) {
    if (tileSize <= 0 || sysIconIdx < 0) return nullptr;

    int srcW = 0;
    int srcH = 0;
    std::vector<uint8_t> src;
    if (!ReadImageListIconBgra(sysIcons, sysIconIdx, srcW, srcH, src) &&
        !ReadImageListIconBgra(fallbackIcons, sysIconIdx, srcW, srcH, src)) {
        return nullptr;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = tileSize;
    bmi.bmiHeader.biHeight = -tileSize;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        if (hBmp) DeleteObject(hBmp);
        return nullptr;
    }

    auto* dst = static_cast<uint32_t*>(bits);
    // Same colour as the list view canvas, so the tile blends with the row.
    const uint32_t bgR = 20, bgG = 21, bgB = 26;
    const uint32_t bgPx = 0xFF000000u | (bgR << 16) | (bgG << 8) | bgB;
    for (int i = 0; i < tileSize * tileSize; i++) dst[i] = bgPx;

    const int pad = std::max(1, tileSize / 16);
    const int avail = std::max(4, tileSize - pad * 2);
    const double scale = std::min(static_cast<double>(avail) / srcW,
                                  static_cast<double>(avail) / srcH);
    const int drawW = std::max<int>(1, static_cast<int>(srcW * scale + 0.5));
    const int drawH = std::max<int>(1, static_cast<int>(srcH * scale + 0.5));
    const int offX = (tileSize - drawW) / 2;
    const int offY = (tileSize - drawH) / 2;

    for (int dy = 0; dy < drawH; dy++) {
        const float sy = (drawH > 1) ? (static_cast<float>(dy) * (srcH - 1) / (drawH - 1)) : 0.0f;
        const int y0 = static_cast<int>(sy);
        const int y1 = std::min(y0 + 1, srcH - 1);
        const float fy = sy - y0;

        for (int dx = 0; dx < drawW; dx++) {
            const float sx = (drawW > 1) ? (static_cast<float>(dx) * (srcW - 1) / (drawW - 1)) : 0.0f;
            const int x0 = static_cast<int>(sx);
            const int x1 = std::min(x0 + 1, srcW - 1);
            const float fx = sx - x0;

            auto sampleChan = [&](int ch) -> float {
                float p00 = src[(static_cast<size_t>(y0) * srcW + x0) * 4 + ch];
                float p10 = src[(static_cast<size_t>(y0) * srcW + x1) * 4 + ch];
                float p01 = src[(static_cast<size_t>(y1) * srcW + x0) * 4 + ch];
                float p11 = src[(static_cast<size_t>(y1) * srcW + x1) * 4 + ch];
                float topRow = p00 + (p10 - p00) * fx;
                float botRow = p01 + (p11 - p01) * fx;
                return topRow + (botRow - topRow) * fy;
            };

            const float a = sampleChan(3);
            const float invA = 1.0f - a / 255.0f;
            const uint32_t outB = static_cast<uint32_t>(std::clamp<int>(
                static_cast<int>(sampleChan(0) + bgB * invA + 0.5f), 0, 255));
            const uint32_t outG = static_cast<uint32_t>(std::clamp<int>(
                static_cast<int>(sampleChan(1) + bgG * invA + 0.5f), 0, 255));
            const uint32_t outR = static_cast<uint32_t>(std::clamp<int>(
                static_cast<int>(sampleChan(2) + bgR * invA + 0.5f), 0, 255));
            dst[(offY + dy) * tileSize + (offX + dx)] = 0xFF000000u | (outR << 16) | (outG << 8) | outB;
        }
    }

    return hBmp;
}

namespace {
struct CtxMenuHostState {
    IContextMenu2* cm2 = nullptr;
    IContextMenu3* cm3 = nullptr;
};

LRESULT CALLBACK CtxMenuHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<CtxMenuHostState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (st) {
        if (st->cm3 && (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM ||
                        msg == WM_MEASUREITEM || msg == WM_MENUCHAR)) {
            LRESULT res = 0;
            if (SUCCEEDED(st->cm3->HandleMenuMsg2(msg, wParam, lParam, &res))) {
                return (msg == WM_MENUCHAR) ? res : (msg == WM_INITMENUPOPUP ? 0 : TRUE);
            }
        } else if (st->cm2 && (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM ||
                               msg == WM_MEASUREITEM)) {
            if (SUCCEEDED(st->cm2->HandleMenuMsg(msg, wParam, lParam))) {
                return (msg == WM_INITMENUPOPUP ? 0 : TRUE);
            }
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND CreateEphemeralCtxHost(HWND owner, CtxMenuHostState* state) {
    static const PCWSTR kCls = L"MacFinder_CtxHost";
    static bool s_registered = false;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!s_registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = CtxMenuHostWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_registered = true;
    }
    return CreateWindowExW(
        WS_EX_TOOLWINDOW, kCls, L"", WS_POPUP,
        0, 0, 1, 1, owner, nullptr, hInst, state);
}
}  // namespace

bool ShowNativeShellContextMenu(
    HWND owner,
    const std::wstring& currentDir,
    const std::vector<FinderItem>& selectedItems,
    POINT screenPt,
    bool* commandInvokedOut,
    bool* renameRequestedOut,
    bool* compressRequestedOut) {
    if (commandInvokedOut) *commandInvokedOut = false;
    if (renameRequestedOut) *renameRequestedOut = false;
    if (compressRequestedOut) *compressRequestedOut = false;
    if (!owner || selectedItems.empty()) return false;

    ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop)) || !desktop) return false;

    ComPtr<IShellFolder> parentFolder;
    std::vector<UniquePidl> ownedAbsPidls;
    std::vector<LPCITEMIDLIST> childPidls;

    if (IsVirtualRecycleBin(currentDir)) {
        UniquePidl binPidl;
        if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, binPidl.OutParam())) ||
            !binPidl.Valid()) {
            return false;
        }
        if (FAILED(desktop->BindToObject(binPidl.Get(), nullptr, IID_PPV_ARGS(&parentFolder))) ||
            !parentFolder) {
            return false;
        }
        for (const auto& item : selectedItems) {
            if (item.recyclePidl.Valid()) {
                childPidls.push_back(item.recyclePidl.Get());
            }
        }
    } else {
        for (const auto& item : selectedItems) {
            if (item.fullPath.empty()) continue;
            UniquePidl abs;
            if (FAILED(SHParseDisplayName(item.fullPath.c_str(), nullptr, abs.OutParam(), 0, nullptr)) ||
                !abs.Valid()) {
                continue;
            }
            PCUITEMID_CHILD relChild = nullptr;
            if (!parentFolder) {
                if (FAILED(SHBindToParent(abs.Get(), IID_PPV_ARGS(&parentFolder), &relChild)) ||
                    !parentFolder || !relChild) {
                    continue;
                }
            } else {
                relChild = ILFindLastID(abs.Get());
                if (!relChild) continue;
            }
            childPidls.push_back(relChild);
            ownedAbsPidls.push_back(std::move(abs));
        }
    }

    if (!parentFolder || childPidls.empty()) return false;

    ComPtr<IContextMenu> cm;
    if (FAILED(parentFolder->GetUIObjectOf(
            owner, static_cast<UINT>(childPidls.size()), childPidls.data(),
            IID_IContextMenu, nullptr, reinterpret_cast<void**>(cm.GetAddressOf()))) ||
        !cm) {
        return false;
    }

    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return false;

    // App-owned entry above the native shell verbs. Its id is outside 1..0x7FFF
    // so the native InvokeCommand path never sees it.
    constexpr UINT kCmdCompressZip = 0x9001;
    AppendMenuW(hMenu, MF_STRING, kCmdCompressZip,
                maci18n::T(L"Compress to ZIP file", L"Compresser au format ZIP", L"\u538b\u7f29\u4e3a ZIP \u6587\u4ef6"));
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    UINT nativeStart = 2;

    UINT flags = CMF_NORMAL | CMF_EXPLORE;
    if (selectedItems.size() == 1 && IsRealDirectoryPath(currentDir)) {
        flags |= CMF_CANRENAME;
    }
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
        flags |= CMF_EXTENDEDVERBS;
    }
    if (FAILED(cm->QueryContextMenu(hMenu, nativeStart, 1, 0x7FFF, flags))) {
        DestroyMenu(hMenu);
        return false;
    }

    ComPtr<IContextMenu2> cm2;
    ComPtr<IContextMenu3> cm3;
    cm.As(&cm2);
    cm.As(&cm3);

    CtxMenuHostState hostState{cm2.Get(), cm3.Get()};
    HWND ctxHost = CreateEphemeralCtxHost(owner, &hostState);
    HWND menuTarget = ctxHost ? ctxHost : owner;

    SetForegroundWindow(menuTarget);
    UINT cmd = TrackPopupMenuEx(
        hMenu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
        screenPt.x,
        screenPt.y,
        menuTarget,
        nullptr);

    hostState.cm2 = nullptr;
    hostState.cm3 = nullptr;

    if (cmd == kCmdCompressZip) {
        if (compressRequestedOut) *compressRequestedOut = true;
    } else if (cmd >= 1 && cmd <= 0x7FFF) {
        WCHAR verbW[128]{};
        CHAR verbA[128]{};
        bool isRename = false;
        if (SUCCEEDED(cm->GetCommandString(cmd - 1, GCS_VERBW, nullptr,
                                         reinterpret_cast<LPSTR>(verbW), ARRAYSIZE(verbW))) &&
            _wcsicmp(verbW, L"rename") == 0) {
            isRename = true;
        } else if (SUCCEEDED(cm->GetCommandString(cmd - 1, GCS_VERBA, nullptr,
                                                  verbA, ARRAYSIZE(verbA))) &&
                   _stricmp(verbA, "rename") == 0) {
            isRename = true;
        }

        if (isRename && renameRequestedOut) {
            *renameRequestedOut = true;
        } else {
            if (commandInvokedOut) *commandInvokedOut = true;
            std::string ansiDir;
            if (IsRealDirectoryPath(currentDir)) {
                int n = WideCharToMultiByte(CP_ACP, 0, currentDir.c_str(), -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    ansiDir.resize(static_cast<size_t>(n));
                    WideCharToMultiByte(CP_ACP, 0, currentDir.c_str(), -1, ansiDir.data(), n, nullptr, nullptr);
                }
            }

            CMINVOKECOMMANDINFOEX ici{};
            ici.cbSize = sizeof(ici);
            ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | CMIC_MASK_ASYNCOK;
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) ici.fMask |= CMIC_MASK_CONTROL_DOWN;
            if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) ici.fMask |= CMIC_MASK_SHIFT_DOWN;
            ici.hwnd = owner;
            ici.lpVerb = MAKEINTRESOURCEA(cmd - 1);
            ici.lpVerbW = MAKEINTRESOURCEW(cmd - 1);
            ici.nShow = SW_SHOWNORMAL;
            ici.ptInvoke = screenPt;
            if (!ansiDir.empty()) ici.lpDirectory = ansiDir.c_str();
            if (IsRealDirectoryPath(currentDir)) ici.lpDirectoryW = currentDir.c_str();
            cm->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici));
        }
    }

    if (ctxHost) DestroyWindow(ctxHost);
    DestroyMenu(hMenu);
    return true;
}

bool TestNativeShellContextMenu(const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    if (GetFileAttributesW(fullPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    UniquePidl abs;
    return SUCCEEDED(SHParseDisplayName(fullPath.c_str(), nullptr, abs.OutParam(), 0, nullptr)) &&
           abs.Valid();
}

bool InvokeRecycleBinVerb(HWND owner, const std::vector<FinderItem>& items, PCSTR verb) {
    if (items.empty() || !verb || !verb[0]) return false;
    ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop)) || !desktop) return false;

    UniquePidl binPidl;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, binPidl.OutParam())) ||
        !binPidl.Valid()) {
        return false;
    }
    ComPtr<IShellFolder> binFolder;
    if (FAILED(desktop->BindToObject(binPidl.Get(), nullptr, IID_PPV_ARGS(&binFolder))) ||
        !binFolder) {
        return false;
    }

    std::vector<LPCITEMIDLIST> childPidls;
    for (const auto& item : items) {
        if (item.recyclePidl.Valid()) {
            childPidls.push_back(item.recyclePidl.Get());
        }
    }
    if (childPidls.empty()) return false;

    ComPtr<IContextMenu> cm;
    if (FAILED(binFolder->GetUIObjectOf(
            owner, static_cast<UINT>(childPidls.size()), childPidls.data(),
            IID_IContextMenu, nullptr, reinterpret_cast<void**>(cm.GetAddressOf()))) ||
        !cm) {
        return false;
    }

    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return false;
    HRESULT hr = cm->QueryContextMenu(hMenu, 0, 1, 0x7FFF, CMF_NORMAL);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        CMINVOKECOMMANDINFOEX ici{};
        ici.cbSize = sizeof(ici);
        ici.fMask = CMIC_MASK_UNICODE;
        ici.hwnd = owner;
        ici.lpVerb = verb;
        std::wstring verbW(verb, verb + strlen(verb));
        ici.lpVerbW = verbW.c_str();
        ici.nShow = SW_SHOWNORMAL;
        ok = SUCCEEDED(cm->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici)));
    }
    DestroyMenu(hMenu);
    return ok;
}

bool OpenItemDefault(HWND owner, const FinderItem& item) {
    if (item.isRecycleItem) {
        if (item.fullPath.empty()) return false;
        return InvokeRecycleBinVerb(owner, {item}, "properties");
    }
    if (item.fullPath.empty()) return false;
    if (item.isArchiveEntry && !item.isDir) {
        std::wstring archPath, innerPath;
        if (ParseArchiveUri(item.fullPath, archPath, innerPath)) {
            std::thread([archPath, innerPath]() {
                std::wstring localPath;
                if (ExtractArchiveEntryToTemp(archPath, innerPath, localPath) && !localPath.empty()) {
                    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                    SHELLEXECUTEINFOW sei{sizeof(sei)};
                    sei.fMask = SEE_MASK_HMONITOR;
                    sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
                    sei.lpVerb = L"open";
                    sei.lpFile = localPath.c_str();
                    sei.nShow = SW_SHOWNORMAL;
                    ShellExecuteExW(&sei);
                    CoUninitialize();
                }
            }).detach();
            return true;
        }
        return false;
    }
    std::wstring path = item.fullPath;
    if (!item.isDir && TryOpenMediaWithNeighbors(path)) {
        return true;
    }
    std::thread([path]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring ext = GetExtensionLower(path);
        const bool isShortcut = (ext == L".lnk" || ext == L".url");
        std::wstring dir;
        if (!isShortcut) {
            size_t sep = path.find_last_of(L"\\/");
            if (sep != std::wstring::npos) {
                dir = (sep == 2 && path[1] == L':') ? path.substr(0, 3) : path.substr(0, sep);
            }
        }
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"open";
        sei.lpFile = path.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
    return true;
}

bool OpenItemAsAdmin(const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    std::thread([fullPath]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring ext = GetExtensionLower(fullPath);
        const bool isShortcut = (ext == L".lnk" || ext == L".url");
        std::wstring dir;
        if (!isShortcut) {
            size_t sep = fullPath.find_last_of(L"\\/");
            if (sep != std::wstring::npos) {
                dir = (sep == 2 && fullPath[1] == L':') ? fullPath.substr(0, 3) : fullPath.substr(0, sep);
            }
        }
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"runas";
        sei.lpFile = fullPath.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
    return true;
}

bool OpenWithDialog(const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    std::thread([fullPath]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        AllowSetForegroundWindow(ASFW_ANY);

        static constexpr CLSID kClsidExecuteUnknown = {
            0xe44e9428, 0xbdbc, 0x4987, {0xa0, 0x99, 0x40, 0xdc, 0x8f, 0xd2, 0x55, 0xe7}
        };

        HRESULT hr = E_FAIL;
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(fullPath.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            item) {
            ComPtr<IShellItemArray> itemArray;
            if (SUCCEEDED(SHCreateShellItemArrayFromShellItem(item.Get(),
                                                              IID_PPV_ARGS(&itemArray))) &&
                itemArray) {
                ComPtr<IExecuteCommand> execCmd;
                if (SUCCEEDED(CoCreateInstance(kClsidExecuteUnknown, nullptr, CLSCTX_LOCAL_SERVER,
                                               IID_PPV_ARGS(&execCmd))) &&
                    execCmd) {
                    ComPtr<IInitializeCommand> initCmd;
                    if (SUCCEEDED(execCmd.As(&initCmd)) && initCmd) {
                        hr = initCmd->Initialize(L"OpenWithSetDefaultOn", nullptr);
                    }
                    ComPtr<IObjectWithSelection> objSel;
                    if (SUCCEEDED(hr) && SUCCEEDED(execCmd.As(&objSel)) && objSel) {
                        hr = objSel->SetSelection(itemArray.Get());
                    } else if (SUCCEEDED(hr)) {
                        hr = E_NOINTERFACE;
                    }
                    if (SUCCEEDED(hr)) {
                        execCmd->SetShowWindow(SW_SHOWNORMAL);
                        execCmd->SetNoShowUI(FALSE);
                        CoAllowSetForegroundWindow(execCmd.Get(), nullptr);
                        hr = execCmd->Execute();
                    }
                }
            }
        }

        if (FAILED(hr)) {
            OPENASINFO info{};
            info.pcszFile = fullPath.c_str();
            info.pcszClass = nullptr;
            info.oaifInFlags = static_cast<OPEN_AS_INFO_FLAGS>(
                OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT | OAIF_EXEC);
            SHOpenWithDialog(nullptr, &info);
        }

        CoUninitialize();
    }).detach();
    return true;
}

void ShowInStockExplorerSelect(const std::wstring& fullPath) {
    if (fullPath.empty()) return;
    std::thread([fullPath]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring args = L"/select,\"" + fullPath + L"\"";
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"open";
        sei.lpFile = L"explorer.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

bool OpenClipboardWithRetry(HWND owner) {
    for (int i = 0; i < 8; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(8);
    }
    return false;
}

bool CopyPathsAsTextToClipboard(HWND owner, const std::vector<std::wstring>& paths) {
    std::wstring text;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (!text.empty()) text += L"\r\n";
        text += L"\"" + p + L"\"";
    }
    if (text.empty()) return false;
    SIZE_T sz = (text.size() + 1) * sizeof(WCHAR);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!hMem) return false;
    if (void* ptr = GlobalLock(hMem)) {
        memcpy(ptr, text.c_str(), sz);
        GlobalUnlock(hMem);
    }
    if (!OpenClipboardWithRetry(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

bool ShowItemProperties(HWND, const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    std::thread([fullPath]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC;
        sei.lpVerb = L"properties";
        sei.lpFile = fullPath.c_str();
        sei.nShow = SW_SHOW;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
    return true;
}

bool SetClipboardFiles(HWND owner, const std::vector<std::wstring>& paths, bool isCut) {
    std::wstring list = BuildDoubleNullList(paths);
    if (list.size() <= 1) return false;

    const SIZE_T dropSize = sizeof(DROPFILES) + list.size() * sizeof(WCHAR);
    HGLOBAL hDrop = GlobalAlloc(GHND | GMEM_SHARE, dropSize);
    if (!hDrop) return false;
    auto* df = static_cast<DROPFILES*>(GlobalLock(hDrop));
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), list.data(), list.size() * sizeof(WCHAR));
    GlobalUnlock(hDrop);

    HGLOBAL hEffect = GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
    if (!hEffect) {
        GlobalFree(hDrop);
        return false;
    }
    auto* eff = static_cast<DWORD*>(GlobalLock(hEffect));
    *eff = isCut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(hEffect);

    if (!OpenClipboardWithRetry(owner)) {
        GlobalFree(hDrop);
        GlobalFree(hEffect);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, hDrop)) GlobalFree(hDrop);
    UINT fmtEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (!SetClipboardData(fmtEffect, hEffect)) GlobalFree(hEffect);
    CloseClipboard();
    return true;
}

bool HasClipboardFiles() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

bool HasPasteableClipboardContent() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE ||
           IsClipboardFormatAvailable(CF_DIB) != FALSE ||
           IsClipboardFormatAvailable(CF_BITMAP) != FALSE ||
           IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
}

namespace {

bool SaveHBitmapAsPng(HBITMAP hBmp, const std::wstring& outPath) {
    if (!hBmp || outPath.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapIgnoreAlpha, &wicBmp)) || !wicBmp) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE))) return false;

    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || !enc) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr)) || !frame) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;

    UINT w = 0, h = 0;
    wicBmp->GetSize(&w, &h);
    frame->SetSize(w, h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(wicBmp.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(enc->Commit())) return false;
    return true;
}

}  // namespace

bool PasteClipboardAsFile(HWND owner, const std::wstring& destDir, std::wstring& outCreatedPath) {
    outCreatedPath.clear();
    if (!IsRealDirectoryPath(destDir)) return false;
    const std::wstring dir = NormalizeDirectoryPath(destDir);
    if (!OpenClipboardWithRetry(owner)) return false;

    const maci18n::UiLang lang = maci18n::GetUiLang();

    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        HBITMAP hClip = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        HBITMAP hCopy = hClip ? static_cast<HBITMAP>(CopyImage(hClip, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION)) : nullptr;
        CloseClipboard();
        if (!hCopy) return false;

        std::wstring target;
        PCWSTR base = maci18n::Pick(lang, L"Pasted Image", L"Image coll\u00e9e", L"\u7c98\u8d34\u7684\u56fe\u7247");
        bool ok = GetUniquePathInDir(dir, base, L".png", target) && SaveHBitmapAsPng(hCopy, target);
        DeleteObject(hCopy);
        if (ok) {
            outCreatedPath = std::move(target);
            return true;
        }
        return false;
    }

    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hTxt = GetClipboardData(CF_UNICODETEXT);
        std::wstring text;
        if (hTxt) {
            if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hTxt))) {
                text = ptr;
                GlobalUnlock(hTxt);
            }
        }
        CloseClipboard();
        if (text.empty()) return false;

        int u8Len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                        nullptr, 0, nullptr, nullptr);
        if (u8Len <= 0) return false;
        std::string utf8(u8Len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            utf8.data(), u8Len, nullptr, nullptr);

        std::wstring target;
        PCWSTR base = maci18n::Pick(lang, L"Pasted Text", L"Texte coll\u00e9", L"\u7c98\u8d34\u7684\u6587\u672c");
        if (!GetUniquePathInDir(dir, base, L".txt", target)) return false;

        HANDLE hFile = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        BOOL ok = WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) &&
                  written == static_cast<DWORD>(utf8.size());
        CloseHandle(hFile);
        if (!ok) {
            DeleteFileW(target.c_str());
            return false;
        }
        outCreatedPath = std::move(target);
        return true;
    }

    CloseClipboard();
    return false;
}

bool PasteClipboardFiles(HWND owner, const std::wstring& destDir) {
    if (!IsRealDirectoryPath(destDir)) return false;
    if (!OpenClipboardWithRetry(owner)) return false;

    std::vector<std::wstring> paths;
    bool isCut = false;
    if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
        auto* df = reinterpret_cast<HDROP>(hDrop);
        UINT count = DragQueryFileW(df, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; i++) {
            UINT len = DragQueryFileW(df, i, nullptr, 0);
            if (len > 0) {
                std::wstring p(len, L'\0');
                DragQueryFileW(df, i, p.data(), len + 1);
                paths.push_back(std::move(p));
            }
        }
    }
    UINT fmtEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HANDLE hEff = GetClipboardData(fmtEffect)) {
        if (const auto* eff = static_cast<const DWORD*>(GlobalLock(hEff))) {
            isCut = ((*eff & DROPEFFECT_MOVE) != 0);
            GlobalUnlock(hEff);
        }
    }
    CloseClipboard();

    if (paths.empty()) return false;
    bool ok = CopyFilesToFolder(owner, paths, destDir, isCut);
    if (ok && isCut && OpenClipboard(owner)) {
        EmptyClipboard();
        CloseClipboard();
    }
    return ok;
}

bool CopyFilesToFolder(HWND owner, const std::vector<std::wstring>& srcPaths, const std::wstring& destDir, bool move) {
    if (srcPaths.empty() || !IsRealDirectoryPath(destDir)) return false;
    std::wstring from = BuildDoubleNullList(srcPaths);
    std::wstring to = NormalizeDirectoryPath(destDir);
    to.push_back(L'\0');
    to.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = move ? FO_MOVE : FO_COPY;
    op.pFrom = from.c_str();
    op.pTo = to.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool DeleteFiles(HWND owner, const std::vector<std::wstring>& paths, bool permanent) {
    if (paths.empty()) return false;
    std::wstring from = BuildDoubleNullList(paths);
    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = permanent ? 0 : (FOF_ALLOWUNDO | FOF_SILENT | FOF_NOCONFIRMATION);
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool RenameFileOrFolder(HWND owner, const std::wstring& fullPath, const std::wstring& newName) {
    if (fullPath.empty() || newName.empty()) return false;
    if (newName.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return false;

    size_t sep = fullPath.find_last_of(L'\\');
    if (sep == std::wstring::npos) return false;
    std::wstring dest = fullPath.substr(0, sep + 1) + newName;
    if (_wcsicmp(dest.c_str(), fullPath.c_str()) == 0) return false;

    std::wstring from = fullPath;
    from.push_back(L'\0');
    from.push_back(L'\0');
    std::wstring to = dest;
    to.push_back(L'\0');
    to.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_RENAME;
    op.pFrom = from.c_str();
    op.pTo = to.c_str();
    op.fFlags = FOF_ALLOWUNDO;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool EmptyRecycleBin(HWND owner) {
    HRESULT hr = SHEmptyRecycleBinW(owner, nullptr, 0);
    return SUCCEEDED(hr);
}

namespace {

std::wstring ParentDirOfPath(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return L"";
    if (sep == 2 && path.size() > 1 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, sep);
}

std::wstring QuoteArgument(const std::wstring& arg) {
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            backslashes++;
            continue;
        }
        if (c == L'\"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'\"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, L'\\');
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'\"');
    return out;
}

std::wstring FindTarExe() {
    WCHAR sysDir[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    if (n > 0 && n < ARRAYSIZE(sysDir)) {
        std::wstring candidate = std::wstring(sysDir) + L"\\tar.exe";
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }
    return L"tar.exe";
}

bool RunHiddenProcess(const std::wstring& exe, const std::wstring& args, DWORD& exitCode) {
    std::wstring cmdLine = QuoteArgument(exe) + L" " + args;
    std::vector<WCHAR> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        exitCode = GetLastError();
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

class FinderDropSource final : public IDropSource {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppvObject = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (refs == 0) delete this;
        return refs;
    }
    IFACEMETHODIMP QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        if (escapePressed) return DRAGDROP_S_CANCEL;
        if ((keyState & (MK_LBUTTON | MK_RBUTTON)) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }
    IFACEMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    LONG m_ref = 1;
};

class FinderFileEnumFormatEtc final : public IEnumFORMATETC {
public:
    explicit FinderFileEnumFormatEtc(std::vector<FORMATETC> fmts, ULONG idx = 0)
        : m_fmts(std::move(fmts)), m_idx(idx) {}
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
            *ppv = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (r == 0) delete this;
        return r;
    }
    IFACEMETHODIMP Next(ULONG celt, FORMATETC* rgelt, ULONG* fetched) override {
        if (!rgelt) return E_POINTER;
        ULONG got = 0;
        while (got < celt && m_idx < m_fmts.size()) {
            rgelt[got++] = m_fmts[m_idx++];
        }
        if (fetched) *fetched = got;
        return (got == celt) ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Skip(ULONG celt) override {
        m_idx = std::min<ULONG>(static_cast<ULONG>(m_fmts.size()), m_idx + celt);
        return (m_idx < m_fmts.size()) ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() override { m_idx = 0; return S_OK; }
    IFACEMETHODIMP Clone(IEnumFORMATETC** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = new FinderFileEnumFormatEtc(m_fmts, m_idx);
        return S_OK;
    }
private:
    LONG m_ref = 1;
    std::vector<FORMATETC> m_fmts;
    ULONG m_idx = 0;
};

class FinderFileDataObject final : public IDataObject {
public:
    explicit FinderFileDataObject(std::vector<std::wstring> paths)
        : m_paths(std::move(paths)),
          m_cfFileNameW(static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILENAMEW))),
          m_cfPreferredEffect(static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT))) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (r == 0) delete this;
        return r;
    }
    IFACEMETHODIMP GetData(FORMATETC* pfe, STGMEDIUM* pmed) override {
        if (!pfe || !pmed) return E_POINTER;
        ZeroMemory(pmed, sizeof(*pmed));
        if ((pfe->tymed & TYMED_HGLOBAL) == 0) return DV_E_FORMATETC;
        if (pfe->cfFormat == CF_HDROP) {
            std::wstring list = BuildDoubleNullList(m_paths);
            SIZE_T bytes = sizeof(DROPFILES) + list.size() * sizeof(WCHAR);
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, bytes);
            if (!hg) return E_OUTOFMEMORY;
            auto* df = static_cast<DROPFILES*>(GlobalLock(hg));
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), list.data(), list.size() * sizeof(WCHAR));
            GlobalUnlock(hg);
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            return S_OK;
        }
        if (m_cfFileNameW && pfe->cfFormat == m_cfFileNameW && !m_paths.empty()) {
            const std::wstring& first = m_paths[0];
            SIZE_T bytes = (first.size() + 1) * sizeof(WCHAR);
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, bytes);
            if (!hg) return E_OUTOFMEMORY;
            void* dst = GlobalLock(hg);
            memcpy(dst, first.c_str(), bytes);
            GlobalUnlock(hg);
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            return S_OK;
        }
        if (m_cfPreferredEffect && pfe->cfFormat == m_cfPreferredEffect) {
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
            if (!hg) return E_OUTOFMEMORY;
            auto* eff = static_cast<DWORD*>(GlobalLock(hg));
            *eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
            GlobalUnlock(hg);
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    IFACEMETHODIMP QueryGetData(FORMATETC* pfe) override {
        if (!pfe || (pfe->tymed & TYMED_HGLOBAL) == 0) return DV_E_FORMATETC;
        if (pfe->cfFormat == CF_HDROP) return S_OK;
        if (m_cfFileNameW && pfe->cfFormat == m_cfFileNameW && !m_paths.empty()) return S_OK;
        if (m_cfPreferredEffect && pfe->cfFormat == m_cfPreferredEffect) return S_OK;
        return DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pfeOut) override {
        if (pfeOut) ZeroMemory(pfeOut, sizeof(*pfeOut));
        return DATA_S_SAMEFORMATETC;
    }
    IFACEMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP EnumFormatEtc(DWORD dir, IEnumFORMATETC** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = nullptr;
        if (dir != DATADIR_GET) return E_NOTIMPL;
        std::vector<FORMATETC> fmts;
        fmts.push_back({CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        if (m_cfFileNameW && !m_paths.empty()) {
            fmts.push_back({m_cfFileNameW, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        }
        if (m_cfPreferredEffect) {
            fmts.push_back({m_cfPreferredEffect, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        }
        *ppenum = new FinderFileEnumFormatEtc(std::move(fmts));
        return S_OK;
    }
    IFACEMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    LONG m_ref = 1;
    std::vector<std::wstring> m_paths;
    CLIPFORMAT m_cfFileNameW = 0;
    CLIPFORMAT m_cfPreferredEffect = 0;
};

}  // namespace

bool CompressToZip(HWND owner, const std::vector<std::wstring>& paths, const std::wstring& destDir) {
    return CompressToArchive(owner, paths, destDir, ArchiveFormat::Zip, nullptr, nullptr, nullptr);
}

bool ExtractArchiveHere(HWND owner, const std::wstring& archivePath, const std::wstring& destDir) {
    return ExtractArchiveToFolder(owner, archivePath, destDir, true, nullptr, nullptr);
}

bool StartFileDragAndDrop(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;

    std::vector<std::wstring> existing;
    std::vector<UniquePidl> ownedAbs;
    std::vector<PCIDLIST_ABSOLUTE> absList;
    std::wstring commonParent;
    bool sameParent = true;

    for (const auto& p : paths) {
        if (p.empty() || GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        existing.push_back(p);
        std::wstring par = ParentDirOfPath(p);
        if (commonParent.empty()) commonParent = par;
        else if (_wcsicmp(commonParent.c_str(), par.c_str()) != 0) sameParent = false;

        UniquePidl abs;
        if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, abs.OutParam(), 0, nullptr)) && abs.Valid()) {
            absList.push_back(abs.Get());
            ownedAbs.push_back(std::move(abs));
        }
    }
    if (existing.empty()) return false;

    ComPtr<IDataObject> dataObject;

    // 1) Explorer-grade IDataObject from IShellItemArray (supports multi-folder search results!)
    if (!absList.empty()) {
        ComPtr<IShellItemArray> sia;
        if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(absList.size()),
                                                        absList.data(), &sia)) && sia) {
            sia->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&dataObject));
        }
    }

    // 2) Fallback: classic SHCreateDataObject when all items share one parent folder.
    if (!dataObject && sameParent && !commonParent.empty()) {
        UniquePidl parentPidl;
        if (SUCCEEDED(SHParseDisplayName(commonParent.c_str(), nullptr, parentPidl.OutParam(), 0, nullptr)) &&
            parentPidl.Valid()) {
            std::vector<PCUITEMID_CHILD> childPidls;
            for (const auto& abs : ownedAbs) {
                if (PCUITEMID_CHILD child = ILFindLastID(abs.Get())) {
                    childPidls.push_back(child);
                }
            }
            if (!childPidls.empty()) {
                SHCreateDataObject(parentPidl.Get(), static_cast<UINT>(childPidls.size()),
                                   childPidls.data(), nullptr, IID_PPV_ARGS(&dataObject));
            }
        }
    }

    // 3) Final fallback: direct CF_HDROP + FileNameW + Preferred DropEffect data object.
    if (!dataObject) {
        dataObject.Attach(new FinderFileDataObject(existing));
    }

    // Attach native Shell drag ghost + drop description badges when available.
    ComPtr<IDragSourceHelper> dragHelper;
    if (SUCCEEDED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dragHelper))) && dragHelper) {
        ComPtr<IDragSourceHelper2> dragHelper2;
        if (SUCCEEDED(dragHelper.As(&dragHelper2)) && dragHelper2) {
            dragHelper2->SetFlags(DSH_ALLOWDROPDESCRIPTIONTEXT);
        }
        HWND origin = GetFocus();
        if (!origin || (owner && origin != owner && !IsChild(owner, origin))) origin = owner;
        if (origin) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(origin, &pt);
            dragHelper->InitializeFromWindow(origin, &pt, dataObject.Get());
        }
    }

    ComPtr<FinderDropSource> dropSource(new FinderDropSource());
    DWORD effect = DROPEFFECT_NONE;
    HRESULT hr = DoDragDrop(dataObject.Get(), dropSource.Get(),
                            DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    return SUCCEEDED(hr) && effect != DROPEFFECT_NONE;
}

std::wstring CreateNewFolder(const std::wstring& dir) {
    if (!IsRealDirectoryPath(dir)) return L"";
    std::wstring target;
    if (!GetUniquePathInDir(dir, maci18n::T(L"New folder", L"Nouveau dossier", L"\u65b0\u5efa\u6587\u4ef6\u5939"), L"", target)) return L"";
    if (!CreateDirectoryW(target.c_str(), nullptr)) return L"";
    size_t pos = target.find_last_of(L'\\');
    return pos != std::wstring::npos ? target.substr(pos + 1) : target;
}

std::wstring CreateNewTextFile(const std::wstring& dir) {
    if (!IsRealDirectoryPath(dir)) return L"";
    std::wstring target;
    if (!GetUniquePathInDir(dir, maci18n::T(L"New Text Document", L"Nouveau document texte", L"\u65b0\u5efa\u6587\u672c\u6587\u6863"), L".txt", target)) return L"";
    HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    CloseHandle(h);
    size_t pos = target.find_last_of(L'\\');
    return pos != std::wstring::npos ? target.substr(pos + 1) : target;
}

namespace {

std::wstring ResolveShellNewLabel(HKEY hShellNew, const std::wstring& progId, const std::wstring& ext) {
    WCHAR raw[256]{};
    DWORD sz = sizeof(raw);
    if (hShellNew && RegGetValueW(hShellNew, nullptr, L"MenuText", RRF_RT_REG_SZ, nullptr, raw, &sz) == ERROR_SUCCESS && raw[0]) {
        WCHAR expanded[256]{};
        if (raw[0] == L'@' && SUCCEEDED(SHLoadIndirectString(raw, expanded, ARRAYSIZE(expanded), nullptr)) && expanded[0]) {
            return expanded;
        }
        return raw;
    }
    if (!progId.empty()) {
        sz = sizeof(raw);
        raw[0] = L'\0';
        if (RegGetValueW(HKEY_CLASSES_ROOT, progId.c_str(), L"FriendlyTypeName", RRF_RT_REG_SZ, nullptr, raw, &sz) == ERROR_SUCCESS && raw[0]) {
            WCHAR expanded[256]{};
            if (raw[0] == L'@' && SUCCEEDED(SHLoadIndirectString(raw, expanded, ARRAYSIZE(expanded), nullptr)) && expanded[0]) {
                return expanded;
            }
            return raw;
        }
        sz = sizeof(raw);
        raw[0] = L'\0';
        if (RegGetValueW(HKEY_CLASSES_ROOT, progId.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, raw, &sz) == ERROR_SUCCESS && raw[0]) {
            return raw;
        }
    }
    std::wstring upper = ext;
    for (auto& c : upper) c = static_cast<wchar_t>(std::towupper(c));
    return upper + L" File";
}

std::wstring ResolveTemplateFile(const std::wstring& fileNameVal) {
    if (fileNameVal.empty()) return L"";
    if (GetFileAttributesW(fileNameVal.c_str()) != INVALID_FILE_ATTRIBUTES) return fileNameVal;
    WCHAR winDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir))) {
        std::wstring cand = std::wstring(winDir) + L"\\ShellNew\\" + fileNameVal;
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    std::wstring tplDir = KnownFolderPath(FOLDERID_Templates);
    if (!tplDir.empty()) {
        std::wstring cand = tplDir + L"\\" + fileNameVal;
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    return L"";
}

}  // namespace

const std::vector<ShellNewEntry>& GetShellNewEntries() {
    static std::vector<ShellNewEntry> s_entries;
    static maci18n::UiLang s_cachedLang = static_cast<maci18n::UiLang>(-1);
    const maci18n::UiLang lang = maci18n::GetUiLang();
    if (!s_entries.empty() && s_cachedLang == lang) return s_entries;

    s_entries.clear();
    s_cachedLang = lang;

    // Built-in Text Document (.txt) & Compressed (zipped) Folder (.zip)
    ShellNewEntry txtEntry;
    txtEntry.ext = L".txt";
    txtEntry.label = maci18n::Pick(lang, L"Text Document (.txt)", L"Document texte (.txt)", L"\u6587\u672c\u6587\u6863 (.txt)");
    s_entries.push_back(std::move(txtEntry));

    ShellNewEntry zipEntry;
    zipEntry.ext = L".zip";
    zipEntry.label = maci18n::Pick(lang, L"Compressed (zipped) Folder (.zip)", L"Archive ZIP (.zip)", L"\u538b\u7f29 (zipped) \u6587\u4ef6\u5939 (.zip)");
    zipEntry.isZip = true;
    s_entries.push_back(std::move(zipEntry));

    static const PCWSTR kCuratedExts[] = {
        L".docx", L".xlsx", L".pptx", L".rtf", L".bmp",
        L".odt", L".ods", L".odp", L".md", L".pub", L".psd"
    };
    std::unordered_set<std::wstring> seenExts = {L".txt", L".zip", L".lnk"};

    for (PCWSTR extRaw : kCuratedExts) {
        std::wstring ext = extRaw;
        if (seenExts.count(ext)) continue;

        WCHAR progIdBuf[128]{};
        DWORD progSz = sizeof(progIdBuf);
        RegGetValueW(HKEY_CLASSES_ROOT, ext.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, progIdBuf, &progSz);
        std::wstring progId = progIdBuf;

        std::wstring snSub = ext + L"\\ShellNew";
        HKEY hSn = nullptr;
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, snSub.c_str(), 0, KEY_READ, &hSn) != ERROR_SUCCESS) {
            if (!progId.empty()) {
                snSub = ext + L"\\" + progId + L"\\ShellNew";
                RegOpenKeyExW(HKEY_CLASSES_ROOT, snSub.c_str(), 0, KEY_READ, &hSn);
            }
        }
        if (!hSn) continue;

        ShellNewEntry entry;
        entry.ext = ext;
        bool valid = false;

        DWORD type = 0;
        DWORD sz = 0;
        if (RegQueryValueExW(hSn, L"FileName", nullptr, &type, nullptr, &sz) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ) && sz > 0) {
            std::wstring fn(sz / sizeof(WCHAR), L'\0');
            if (RegQueryValueExW(hSn, L"FileName", nullptr, nullptr, reinterpret_cast<BYTE*>(fn.data()), &sz) == ERROR_SUCCESS) {
                while (!fn.empty() && fn.back() == L'\0') fn.pop_back();
                WCHAR exp[MAX_PATH * 2]{};
                if (ExpandEnvironmentStringsW(fn.c_str(), exp, ARRAYSIZE(exp)) > 0) fn = exp;
                std::wstring resolved = ResolveTemplateFile(fn);
                if (!resolved.empty()) {
                    entry.templatePath = std::move(resolved);
                    valid = true;
                }
            }
        }
        if (!valid && RegQueryValueExW(hSn, L"Data", nullptr, &type, nullptr, &sz) == ERROR_SUCCESS &&
            type == REG_BINARY && sz > 0 && sz <= 65536) {
            entry.data.resize(sz);
            if (RegQueryValueExW(hSn, L"Data", nullptr, nullptr, entry.data.data(), &sz) == ERROR_SUCCESS) {
                valid = true;
            }
        }
        if (!valid && RegQueryValueExW(hSn, L"NullFile", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            valid = true;
        }

        if (valid) {
            std::wstring lbl = ResolveShellNewLabel(hSn, progId, ext);
            if (lbl.find(ext) == std::wstring::npos) lbl += L" (" + ext + L")";
            entry.label = std::move(lbl);
            seenExts.insert(ext);
            s_entries.push_back(std::move(entry));
        }
        RegCloseKey(hSn);
    }
    return s_entries;
}

std::wstring CreateNewFromShellNew(const std::wstring& dir, const ShellNewEntry& entry) {
    if (!IsRealDirectoryPath(dir)) return L"";
    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::wstring base = (entry.ext == L".txt")
        ? std::wstring(maci18n::Pick(lang, L"New Text Document", L"Nouveau document texte", L"\u65b0\u5efa\u6587\u672c\u6587\u6863"))
        : (entry.isZip
            ? std::wstring(maci18n::Pick(lang, L"New Compressed Folder", L"Nouvelle archive ZIP", L"\u65b0\u5efa\u538b\u7f29\u6587\u4ef6\u5939"))
            : std::wstring(maci18n::Pick(lang, L"New ", L"Nouveau ", L"\u65b0\u5efa ")) + entry.label);
    // Strip trailing " (.ext)" suffix and forbidden filename characters from base name.
    size_t paren = base.rfind(L" (");
    if (paren != std::wstring::npos && base.back() == L')') base = base.substr(0, paren);
    for (auto& c : base) {
        if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    }
    while (!base.empty() && (base.back() == L' ' || base.back() == L'.')) base.pop_back();
    if (base.empty()) base = L"New File";

    std::wstring target;
    if (!GetUniquePathInDir(dir, base, entry.ext, target)) return L"";

    if (entry.isZip) {
        static const uint8_t kEmptyZip[22] = {
            0x50, 0x4B, 0x05, 0x06,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        };
        HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return L"";
        DWORD written = 0;
        WriteFile(h, kEmptyZip, sizeof(kEmptyZip), &written, nullptr);
        CloseHandle(h);
    } else if (!entry.templatePath.empty() && GetFileAttributesW(entry.templatePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!CopyFileW(entry.templatePath.c_str(), target.c_str(), TRUE)) return L"";
    } else {
        HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return L"";
        if (!entry.data.empty()) {
            DWORD written = 0;
            WriteFile(h, entry.data.data(), static_cast<DWORD>(entry.data.size()), &written, nullptr);
        }
        CloseHandle(h);
    }

    size_t pos = target.find_last_of(L"\\/");
    return pos != std::wstring::npos ? target.substr(pos + 1) : target;
}

namespace {

struct ShortcutDlgState {
    HWND hDlg = nullptr;
    HWND hTarget = nullptr;
    HWND hName = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH editBrush = nullptr;
    bool accepted = false;
    bool done = false;
    std::wstring target;
    std::wstring name;
};

constexpr int kScTargetId = 2001;
constexpr int kScBrowseId = 2002;
constexpr int kScNameId = 2003;
constexpr int kScOkId = IDOK;
constexpr int kScCancelId = IDCANCEL;

LRESULT CALLBACK ShortcutDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ShortcutDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = reinterpret_cast<ShortcutDlgState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            return TRUE;
        }
        case WM_CTLCOLORDLG:
            return reinterpret_cast<LRESULT>(st && st->bgBrush ? st->bgBrush : GetStockObject(BLACK_BRUSH));
        case WM_CTLCOLORSTATIC:
            if (st && st->bgBrush) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(230, 232, 238));
                SetBkColor(hdc, macui::kCanvasColorRef);
                return reinterpret_cast<LRESULT>(st->bgBrush);
            }
            break;
        case WM_CTLCOLOREDIT:
            if (st && st->editBrush) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(240, 242, 246));
                SetBkColor(hdc, macui::kSurfaceColorRef);
                return reinterpret_cast<LRESULT>(st->editBrush);
            }
            break;
        case WM_COMMAND:
            if (!st) break;
            if (LOWORD(wParam) == kScBrowseId) {
                WCHAR fileBuf[MAX_PATH * 2]{};
                OPENFILENAMEW ofn{sizeof(ofn)};
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"All Files (*.*)\0*.*\0Programs (*.exe;*.bat;*.cmd;*.ps1)\0*.exe;*.bat;*.cmd;*.ps1\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = ARRAYSIZE(fileBuf);
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
                if (GetOpenFileNameW(&ofn) && fileBuf[0]) {
                    SetWindowTextW(st->hTarget, fileBuf);
                    WCHAR nameBuf[256]{};
                    GetWindowTextW(st->hName, nameBuf, ARRAYSIZE(nameBuf));
                    if (!nameBuf[0]) {
                        std::wstring bn = fileBuf;
                        size_t sep = bn.find_last_of(L"\\/");
                        if (sep != std::wstring::npos) bn = bn.substr(sep + 1);
                        size_t dot = bn.find_last_of(L'.');
                        if (dot != std::wstring::npos && dot > 0) bn = bn.substr(0, dot);
                        SetWindowTextW(st->hName, bn.c_str());
                    }
                }
                return 0;
            }
            if (LOWORD(wParam) == kScOkId) {
                WCHAR tBuf[MAX_PATH * 2]{};
                WCHAR nBuf[256]{};
                GetWindowTextW(st->hTarget, tBuf, ARRAYSIZE(tBuf));
                GetWindowTextW(st->hName, nBuf, ARRAYSIZE(nBuf));
                st->target = tBuf;
                st->name = nBuf;
                while (!st->target.empty() && (st->target.front() == L' ' || st->target.front() == L'\"')) st->target.erase(st->target.begin());
                while (!st->target.empty() && (st->target.back() == L' ' || st->target.back() == L'\"')) st->target.pop_back();
                if (!st->target.empty()) {
                    st->accepted = true;
                    st->done = true;
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            if (LOWORD(wParam) == kScCancelId) {
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (st) st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

std::wstring CreateNewShortcutDialog(HWND owner, const std::wstring& dir) {
    if (!IsRealDirectoryPath(dir)) return L"";
    const maci18n::UiLang lang = maci18n::GetUiLang();

    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = ShortcutDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"MacFinder_NewShortcutDlg";
        RegisterClassExW(&wc);
        s_reg = true;
    }

    ShortcutDlgState st;
    st.bgBrush = CreateSolidBrush(macui::kCanvasColorRef);
    st.editBrush = CreateSolidBrush(macui::kSurfaceColorRef);

    const int dlgW = 460;
    const int dlgH = 200;
    RECT parentRc{};
    if (owner && GetWindowRect(owner, &parentRc)) {
        parentRc.left += ((parentRc.right - parentRc.left) - dlgW) / 2;
        parentRc.top += ((parentRc.bottom - parentRc.top) - dlgH) / 2;
    } else {
        parentRc.left = (GetSystemMetrics(SM_CXSCREEN) - dlgW) / 2;
        parentRc.top = (GetSystemMetrics(SM_CYSCREEN) - dlgH) / 2;
    }

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"MacFinder_NewShortcutDlg",
        maci18n::Pick(lang, L"Create Shortcut", L"Cr\u00e9er un raccourci", L"\u521b\u5efa\u5feb\u6377\u65b9\u5f0f"),
        WS_POPUP | WS_CAPTION | WS_SYSMENU,
        parentRc.left, parentRc.top, dlgW, dlgH,
        owner, nullptr, GetModuleHandleW(nullptr), &st);
    st.hDlg = hDlg;
    if (hDlg) {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hDlg, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

        HFONT font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        auto mk = [&](PCWSTR cls, PCWSTR txt, DWORD style, int x, int y, int w, int h, int id) {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                                     x, y, w, h, hDlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
            if (c && font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return c;
        };

        mk(L"STATIC", maci18n::Pick(lang, L"Target path or URL:", L"Emplacement ou URL :", L"\u76ee\u6807\u8def\u5f84\u6216\u7f51\u5740\uff1a"),
           0, 18, 16, 410, 20, 0);
        st.hTarget = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 18, 40, 326, 26, kScTargetId);
        mk(L"BUTTON", maci18n::Pick(lang, L"Browse...", L"Parcourir...", L"\u6d4f\u89c8..."),
           WS_TABSTOP | BS_PUSHBUTTON, 352, 39, 86, 28, kScBrowseId);

        mk(L"STATIC", maci18n::Pick(lang, L"Shortcut name (optional):", L"Nom du raccourci (optionnel) :", L"\u5feb\u6377\u65b9\u5f0f\u540d\u79f0\uff08\u53ef\u9009\uff09\uff1a"),
           0, 18, 78, 410, 20, 0);
        st.hName = mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 18, 100, 420, 26, kScNameId);

        mk(L"BUTTON", maci18n::Pick(lang, L"Create", L"Cr\u00e9er", L"\u521b\u5efa"),
           WS_TABSTOP | BS_DEFPUSHBUTTON, 254, 138, 88, 28, kScOkId);
        mk(L"BUTTON", maci18n::Pick(lang, L"Cancel", L"Annuler", L"\u53d6\u6d88"),
           WS_TABSTOP | BS_PUSHBUTTON, 350, 138, 88, 28, kScCancelId);

        if (owner) EnableWindow(owner, FALSE);
        ShowWindow(hDlg, SW_SHOW);
        SetFocus(st.hTarget);

        MSG msg{};
        while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(hDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (owner) {
            EnableWindow(owner, TRUE);
            SetForegroundWindow(owner);
        }
        if (font) DeleteObject(font);
    }

    if (st.bgBrush) DeleteObject(st.bgBrush);
    if (st.editBrush) DeleteObject(st.editBrush);
    if (!st.accepted || st.target.empty()) return L"";

    const bool isUrl = (_wcsnicmp(st.target.c_str(), L"http://", 7) == 0 ||
                        _wcsnicmp(st.target.c_str(), L"https://", 8) == 0);
    std::wstring baseName = st.name;
    while (!baseName.empty() && baseName.front() == L' ') baseName.erase(baseName.begin());
    while (!baseName.empty() && baseName.back() == L' ') baseName.pop_back();
    if (baseName.empty()) {
        if (isUrl) {
            baseName = maci18n::Pick(lang, L"New Shortcut", L"Nouveau raccourci", L"\u65b0\u5efa\u5feb\u6377\u65b9\u5f0f");
        } else {
            size_t sep = st.target.find_last_of(L"\\/");
            baseName = (sep == std::wstring::npos) ? st.target : st.target.substr(sep + 1);
            size_t dot = baseName.find_last_of(L'.');
            if (dot != std::wstring::npos && dot > 0) baseName = baseName.substr(0, dot);
        }
    }
    for (auto& c : baseName) {
        if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    }
    if (baseName.empty()) baseName = L"Shortcut";

    std::wstring targetPath;
    if (!GetUniquePathInDir(dir, baseName, isUrl ? L".url" : L".lnk", targetPath)) return L"";

    if (isUrl) {
        std::wstring ini = L"[InternetShortcut]\r\nURL=" + st.target + L"\r\n";
        int utf8Len = WideCharToMultiByte(CP_UTF8, 0, ini.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (utf8Len <= 1) return L"";
        std::string utf8(static_cast<size_t>(utf8Len - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, ini.c_str(), -1, utf8.data(), utf8Len - 1, nullptr, nullptr);
        HANDLE h = CreateFileW(targetPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return L"";
        DWORD written = 0;
        WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        CloseHandle(h);
    } else {
        ComPtr<IShellLinkW> link;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link) {
            return L"";
        }
        link->SetPath(st.target.c_str());
        size_t sep = st.target.find_last_of(L"\\/");
        if (sep != std::wstring::npos && sep > 0) {
            link->SetWorkingDirectory(st.target.substr(0, sep).c_str());
        }
        ComPtr<IPersistFile> pf;
        if (FAILED(link.As(&pf)) || !pf || FAILED(pf->Save(targetPath.c_str(), TRUE))) {
            return L"";
        }
    }

    size_t pos = targetPath.find_last_of(L"\\/");
    return pos != std::wstring::npos ? targetPath.substr(pos + 1) : targetPath;
}

void OpenPathInTerminal(const std::wstring& dir) {
    std::wstring target = IsRealDirectoryPath(dir) ? dir : KnownFolderPath(FOLDERID_UserProfiles);
    WCHAR mod[MAX_PATH * 2]{};
    if (GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod)) > 0) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            *(slash + 1) = L'\0';
            std::wstring macTerm = std::wstring(mod) + L"MacTerminal.exe";
            if (GetFileAttributesW(macTerm.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring args = L"--cwd \"" + target + L"\"";
                ShellExecuteW(nullptr, L"open", macTerm.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
                return;
            }
        }
    }
    std::wstring wtArgs = L"-d \"" + target + L"\"";
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.lpVerb = L"open";
    sei.lpFile = L"wt.exe";
    sei.lpParameters = wtArgs.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        std::wstring psArgs = L"-NoExit -Command \"Set-Location -LiteralPath '" + target + L"'\"";
        sei.lpFile = L"powershell.exe";
        sei.lpParameters = psArgs.c_str();
        ShellExecuteExW(&sei);
    }
}

void OpenInStockExplorer(const std::wstring& dir) {
    std::wstring arg = IsVirtualRecycleBin(dir)
        ? L"shell:RecycleBinFolder"
        : (IsVirtualThisPc(dir) ? L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}" : dir);
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

DirWatcher::~DirWatcher() {
    Stop();
}

void DirWatcher::Stop() {
    if (m_stopEvent) {
        SetEvent(m_stopEvent);
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
    m_watchedDir.clear();
    m_notifyWnd = nullptr;
}

void DirWatcher::Watch(HWND notifyWnd, const std::wstring& dirPath) {
    if (!notifyWnd) return;
    if (!IsRealDirectoryPath(dirPath)) {
        Stop();
        return;
    }
    if (m_notifyWnd == notifyWnd && _wcsicmp(m_watchedDir.c_str(), dirPath.c_str()) == 0 &&
        m_thread.joinable()) {
        return;
    }
    Stop();

    m_notifyWnd = notifyWnd;
    m_watchedDir = dirPath;
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_stopEvent) return;

    HANDLE stopEv = m_stopEvent;
    std::wstring dir = m_watchedDir;
    m_thread = std::thread([notifyWnd, dir, stopEv]() {
        HANDLE hDir = CreateFileW(
            dir.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (hDir == INVALID_HANDLE_VALUE) return;

        HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ioEvent) {
            CloseHandle(hDir);
            return;
        }

        BYTE buffer[4096];
        const DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                             FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
        HANDLE waits[2] = {stopEv, ioEvent};

        while (true) {
            OVERLAPPED ov{};
            ov.hEvent = ioEvent;
            ResetEvent(ioEvent);
            DWORD bytes = 0;
            BOOL ok = ReadDirectoryChangesW(hDir, buffer, sizeof(buffer), FALSE, filter, &bytes, &ov, nullptr);
            if (!ok && GetLastError() != ERROR_IO_PENDING) break;

            DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0) {
                CancelIoEx(hDir, &ov);
                break;
            }
            if (w == WAIT_OBJECT_0 + 1) {
                DWORD transferred = 0;
                if (GetOverlappedResult(hDir, &ov, &transferred, FALSE) && transferred > 0) {
                    PostMessageW(notifyWnd, WM_APP_DIR_CHANGED, 0, 0);
                }
                if (WaitForSingleObject(stopEv, 120) == WAIT_OBJECT_0) {
                    break;
                }
            } else {
                break;
            }
        }
        CloseHandle(ioEvent);
        CloseHandle(hDir);
    });
}

}  // namespace finder
