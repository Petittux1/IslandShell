#include "mac_icon_pack.h"
#include "mac_gradient_theme.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <mutex>
#include <unordered_map>

using Microsoft::WRL::ComPtr;

namespace macui {
namespace {

std::wstring ToLowerW(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

std::wstring TrimTrailingSlash(std::wstring s) {
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    if (s.size() == 2 && s[1] == L':') s.push_back(L'\\');
    return s;
}

std::wstring ExtractFileNameW(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

std::wstring StripExtensionW(const std::wstring& fileName) {
    size_t dot = fileName.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0) return fileName;
    return fileName.substr(0, dot);
}

std::wstring ExtractExtensionLower(const std::wstring& path) {
    std::wstring fn = ExtractFileNameW(path);
    size_t dot = fn.find_last_of(L'.');
    if (dot == std::wstring::npos) return L"";
    return ToLowerW(fn.substr(dot));
}

bool FileExistsFast(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring GetExeDir() {
    static std::once_flag once;
    static std::wstring dir;
    std::call_once(once, []() {
        WCHAR buf[MAX_PATH * 2]{};
        DWORD len = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
        if (len > 0) {
            std::wstring s(buf, len);
            size_t pos = s.find_last_of(L"\\/");
            if (pos != std::wstring::npos) dir = s.substr(0, pos);
        }
    });
    return dir;
}

struct KnownFolderCache {
    std::unordered_map<std::wstring, std::wstring> pathToKey;
    std::wstring oneDriveLower;
    std::wstring wpsCloudLower;
};

const KnownFolderCache& GetKnownFolderCache() {
    static std::once_flag once;
    static KnownFolderCache cache;
    std::call_once(once, []() {
        auto addFolder = [](const KNOWNFOLDERID& id, const wchar_t* key) {
            PWSTR p = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
                cache.pathToKey[ToLowerW(TrimTrailingSlash(p))] = key;
                CoTaskMemFree(p);
            }
        };
        addFolder(FOLDERID_Desktop, L"folder-desktop");
        addFolder(FOLDERID_Downloads, L"folder-downloads");
        addFolder(FOLDERID_Documents, L"folder-documents");
        addFolder(FOLDERID_Pictures, L"folder-pictures");
        addFolder(FOLDERID_Music, L"folder-music");
        addFolder(FOLDERID_Videos, L"folder-videos");
        addFolder(FOLDERID_PublicDesktop, L"folder-desktop");
        addFolder(FOLDERID_PublicDocuments, L"folder-documents");
        addFolder(FOLDERID_PublicPictures, L"folder-pictures");
        addFolder(FOLDERID_PublicMusic, L"folder-music");
        addFolder(FOLDERID_PublicVideos, L"folder-videos");
        WCHAR envBuf[MAX_PATH * 2]{};
        if (GetEnvironmentVariableW(L"OneDrive", envBuf, ARRAYSIZE(envBuf)) > 0 && envBuf[0]) {
            cache.oneDriveLower = ToLowerW(TrimTrailingSlash(envBuf));
            cache.pathToKey[cache.oneDriveLower] = L"folder-cloud";
        }
        if (GetEnvironmentVariableW(L"OneDriveConsumer", envBuf, ARRAYSIZE(envBuf)) > 0 && envBuf[0]) {
            cache.pathToKey[ToLowerW(TrimTrailingSlash(envBuf))] = L"folder-cloud";
        }
        if (GetEnvironmentVariableW(L"OneDriveCommercial", envBuf, ARRAYSIZE(envBuf)) > 0 && envBuf[0]) {
            cache.pathToKey[ToLowerW(TrimTrailingSlash(envBuf))] = L"folder-cloud";
        }
    });
    return cache;
}

void RgbToHsvF(float r, float g, float b, float& h, float& s, float& v) {
    float maxC = std::max({r, g, b});
    float minC = std::min({r, g, b});
    float d = maxC - minC;
    v = maxC;
    s = (maxC > 0.0001f) ? (d / maxC) : 0.0f;
    if (d < 0.0001f) {
        h = 0.0f;
    } else if (maxC == r) {
        h = 60.0f * std::fmod(((g - b) / d), 6.0f);
    } else if (maxC == g) {
        h = 60.0f * (((b - r) / d) + 2.0f);
    } else {
        h = 60.0f * (((r - g) / d) + 4.0f);
    }
    if (h < 0.0f) h += 360.0f;
}

void HsvToRgbF(float h, float s, float v, float& r, float& g, float& b) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    if (h < 60.0f)      { r = c; g = x; b = 0; }
    else if (h < 120.0f){ r = x; g = c; b = 0; }
    else if (h < 180.0f){ r = 0; g = c; b = x; }
    else if (h < 240.0f){ r = 0; g = x; b = c; }
    else if (h < 300.0f){ r = x; g = 0; b = c; }
    else                { r = c; g = 0; b = x; }
    r += m; g += m; b += m;
}

void ApplyTahoeFolderTint(std::vector<uint8_t>& pbgra, uint32_t accentRgb) {
    float ar = static_cast<float>((accentRgb >> 16) & 0xFF) / 255.0f;
    float ag = static_cast<float>((accentRgb >> 8) & 0xFF) / 255.0f;
    float ab = static_cast<float>(accentRgb & 0xFF) / 255.0f;
    float targetH = 0.0f, targetS = 0.0f, targetV = 0.0f;
    RgbToHsvF(ar, ag, ab, targetH, targetS, targetV);

    // If user picked default macOS blue (~211 deg), skip pixel rewrite.
    if (targetS > 0.3f && std::fabs(targetH - 211.0f) < 6.0f) return;

    const bool monochrome = (targetS < 0.14f);
    for (size_t i = 0; i + 3 < pbgra.size(); i += 4) {
        uint8_t aByte = pbgra[i + 3];
        if (aByte == 0) continue;
        float a = static_cast<float>(aByte) / 255.0f;
        float b = std::clamp(static_cast<float>(pbgra[i + 0]) / (255.0f * a), 0.0f, 1.0f);
        float g = std::clamp(static_cast<float>(pbgra[i + 1]) / (255.0f * a), 0.0f, 1.0f);
        float r = std::clamp(static_cast<float>(pbgra[i + 2]) / (255.0f * a), 0.0f, 1.0f);
        float h = 0.0f, s = 0.0f, v = 0.0f;
        RgbToHsvF(r, g, b, h, s, v);

        // Smoothly tint folder blues/cyans (175..238 deg) while preserving highlights & dark shadows.
        if (h >= 170.0f && h <= 242.0f && s > 0.08f) {
            float hWeight = 1.0f;
            if (h < 185.0f) hWeight = (h - 170.0f) / 15.0f;
            else if (h > 228.0f) hWeight = (242.0f - h) / 14.0f;
            float newH = monochrome ? h : targetH;
            float newS = monochrome
                ? (s * 0.12f)
                : std::clamp(s * (0.65f + 0.50f * targetS), 0.0f, 0.92f);
            float newV = monochrome ? std::clamp(v * 0.88f, 0.0f, 1.0f) : v;
            float nr = r, ng = g, nb = b;
            HsvToRgbF(newH, newS, newV, nr, ng, nb);
            r = r + (nr - r) * hWeight;
            g = g + (ng - g) * hWeight;
            b = b + (nb - b) * hWeight;
            pbgra[i + 0] = static_cast<uint8_t>(std::clamp(b * a * 255.0f + 0.5f, 0.0f, 255.0f));
            pbgra[i + 1] = static_cast<uint8_t>(std::clamp(g * a * 255.0f + 0.5f, 0.0f, 255.0f));
            pbgra[i + 2] = static_cast<uint8_t>(std::clamp(r * a * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    }
}

}  // namespace

IconPackSettings LoadIconPackSettings() {
    GradientTheme t = LoadGradientTheme();
    IconPackSettings s;
    s.finderEnabled = t.macosIconsFinder;
    s.desktopEnabled = t.macosIconsDesktop;
    s.folderAccentTint = t.macosFolderTint;
    s.effectiveAccentRgb = GetEffectiveAccentRgb(t);
    return s;
}

std::wstring GetCustomIconsDir(bool ensureSubdirs) {
    WCHAR appData[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) {
        return L"";
    }
    std::wstring base = std::wstring(appData) + L"\\MacIslandDock";
    std::wstring icons = base + L"\\icons";
    if (ensureSubdirs) {
        CreateDirectoryW(base.c_str(), nullptr);
        CreateDirectoryW(icons.c_str(), nullptr);
        CreateDirectoryW((icons + L"\\places").c_str(), nullptr);
        CreateDirectoryW((icons + L"\\mimetypes").c_str(), nullptr);
        CreateDirectoryW((icons + L"\\apps").c_str(), nullptr);
    }
    return icons;
}

void OpenCustomIconsFolder() {
    std::wstring dir = GetCustomIconsDir(true);
    if (dir.empty()) return;
    std::wstring finder = GetExeDir() + L"\\MacFinder.exe";
    if (FileExistsFast(finder)) {
        std::wstring args = L"\"" + dir + L"\"";
        HINSTANCE r = ShellExecuteW(nullptr, L"open", finder.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) > 32) return;
    }
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring FindPackIconFile(const std::wstring& category, const std::wstring& name) {
    if (name.empty()) return L"";
    // 1 & 2: User custom overrides in %APPDATA%\MacIslandDock\icons
    std::wstring customRoot = GetCustomIconsDir(false);
    if (!customRoot.empty()) {
        for (PCWSTR ext : {L".png", L".ico"}) {
            std::wstring p1 = customRoot + L"\\" + category + L"\\" + name + ext;
            if (FileExistsFast(p1)) return p1;
            std::wstring p2 = customRoot + L"\\" + name + ext;
            if (FileExistsFast(p2)) return p2;
        }
    }
    // 3 & 4: Bundled macOS icon pack alongside exe (installed) or dev tree (..\assets)
    std::wstring exeDir = GetExeDir();
    if (!exeDir.empty()) {
        std::wstring p3 = exeDir + L"\\icons\\macos\\" + category + L"\\" + name + L".png";
        if (FileExistsFast(p3)) return p3;
        std::wstring p4 = exeDir + L"\\..\\assets\\icons\\macos\\" + category + L"\\" + name + L".png";
        if (FileExistsFast(p4)) return p4;
    }
    return L"";
}

std::wstring FindPackIconFileThemed(const std::wstring& category,
                                    const std::wstring& name,
                                    bool darkMode) {
    if (darkMode && category == L"apps" && !name.empty()) {
        std::wstring dark = FindPackIconFile(L"apps-dark", name);
        if (!dark.empty()) return dark;
    }
    return FindPackIconFile(category, name);
}

std::wstring ResolveFolderIconKey(const std::wstring& fullPath) {
    if (fullPath.empty()) return L"folder";
    std::wstring clean = TrimTrailingSlash(fullPath);
    if (clean.size() == 3 && clean[1] == L':' && (clean[2] == L'\\' || clean[2] == L'/')) {
        return L"drive";
    }
    std::wstring low = ToLowerW(clean);
    const auto& cache = GetKnownFolderCache();
    if (auto it = cache.pathToKey.find(low); it != cache.pathToKey.end()) {
        return it->second;
    }
    std::wstring nameLow = ToLowerW(ExtractFileNameW(clean));
    if (nameLow == L"onedrive" || nameLow.find(L"onedrive -") == 0 ||
        nameLow.find(L"wps云盘") != std::wstring::npos || nameLow == L"dropbox" ||
        nameLow == L"icloud drive" || nameLow == L"google drive") {
        return L"folder-cloud";
    }
    if (nameLow == L"dev" || nameLow == L"src" || nameLow == L"code" ||
        nameLow == L"projects" || nameLow == L"github" || nameLow == L"repos") {
        return L"folder-code";
    }
    if (nameLow == L"downloads" || nameLow == L"téléchargements" || nameLow == L"下载") {
        return L"folder-downloads";
    }
    if (nameLow == L"documents" || nameLow == L"文档") {
        return L"folder-documents";
    }
    if (nameLow == L"pictures" || nameLow == L"images" || nameLow == L"screenshots" || nameLow == L"图片") {
        return L"folder-pictures";
    }
    if (nameLow == L"music" || nameLow == L"musique" || nameLow == L"音乐") {
        return L"folder-music";
    }
    if (nameLow == L"videos" || nameLow == L"vidéos" || nameLow == L"视频") {
        return L"folder-videos";
    }
    if (nameLow == L"desktop" || nameLow == L"bureau" || nameLow == L"桌面") {
        return L"folder-desktop";
    }
    return L"folder";
}

std::wstring ResolveFileIconKey(const std::wstring& fileNameOrPath) {
    static const std::unordered_map<std::wstring, const wchar_t*> kExtMap = {
        {L".pdf", L"pdf"},
        {L".txt", L"text"}, {L".log", L"text"}, {L".rtf", L"text"}, {L".ini", L"text"},
        {L".cfg", L"text"}, {L".conf", L"text"}, {L".csv", L"text"},
        {L".md", L"markdown"}, {L".markdown", L"markdown"},
        {L".doc", L"word"}, {L".docx", L"word"}, {L".odt", L"word"},
        {L".xls", L"excel"}, {L".xlsx", L"excel"}, {L".ods", L"excel"},
        {L".ppt", L"powerpoint"}, {L".pptx", L"powerpoint"}, {L".odp", L"powerpoint"},
        {L".zip", L"archive"}, {L".rar", L"archive"}, {L".7z", L"archive"},
        {L".tar", L"archive"}, {L".gz", L"archive"}, {L".xz", L"archive"}, {L".bz2", L"archive"},
        {L".mp3", L"audio"}, {L".wav", L"audio"}, {L".flac", L"audio"}, {L".aac", L"audio"},
        {L".ogg", L"audio"}, {L".m4a", L"audio"}, {L".opus", L"audio"}, {L".wma", L"audio"},
        {L".mp4", L"video"}, {L".mkv", L"video"}, {L".mov", L"video"}, {L".avi", L"video"},
        {L".webm", L"video"}, {L".m4v", L"video"}, {L".wmv", L"video"}, {L".flv", L"video"},
        {L".png", L"image"}, {L".jpg", L"image"}, {L".jpeg", L"image"}, {L".webp", L"image"},
        {L".bmp", L"image"}, {L".gif", L"image"}, {L".tif", L"image"}, {L".tiff", L"image"},
        {L".heic", L"image"}, {L".heif", L"image"}, {L".svg", L"image"}, {L".ico", L"image"},
        {L".json", L"json"}, {L".yaml", L"json"}, {L".yml", L"json"}, {L".toml", L"json"},
        {L".xml", L"xml"},
        {L".html", L"html"}, {L".htm", L"html"},
        {L".css", L"css"}, {L".scss", L"css"},
        {L".py", L"python"}, {L".pyw", L"python"},
        {L".c", L"cpp"}, {L".h", L"cpp"}, {L".cc", L"cpp"}, {L".cpp", L"cpp"},
        {L".hpp", L"cpp"}, {L".cxx", L"cpp"},
        {L".js", L"code"}, {L".mjs", L"code"}, {L".ts", L"code"}, {L".tsx", L"code"},
        {L".jsx", L"code"}, {L".rs", L"code"}, {L".go", L"code"}, {L".java", L"code"},
        {L".cs", L"code"}, {L".sh", L"code"}, {L".ps1", L"code"}, {L".bat", L"code"},
        {L".cmd", L"code"}, {L".sql", L"code"}, {L".lua", L"code"},
        {L".exe", L"exe"}, {L".msi", L"exe"}, {L".dll", L"exe"},
        {L".iso", L"iso"}, {L".img", L"iso"}, {L".dmg", L"iso"},
        {L".ttf", L"font"}, {L".otf", L"font"}, {L".woff", L"font"}, {L".woff2", L"font"},
    };
    std::wstring ext = ExtractExtensionLower(fileNameOrPath);
    if (auto it = kExtMap.find(ext); it != kExtMap.end()) {
        return it->second;
    }
    return L"generic";
}

std::wstring ResolveAppIconKey(const std::wstring& exeNameOrTarget,
                               const std::wstring& displayName) {
    static const std::unordered_map<std::wstring, const wchar_t*> kExeMap = {
        {L"macfinder", L"finder"},
        {L"explorer", L"finder"},
        {L"macactivitymonitor", L"activity-monitor"},
        {L"taskmgr", L"activity-monitor"},
        {L"systemsettings", L"settings"},
        {L"control", L"settings"},
        {L"wt", L"terminal"},
        {L"windowsterminal", L"terminal"},
        {L"cmd", L"terminal"},
        {L"powershell", L"powershell"},
        {L"pwsh", L"powershell"},
        {L"chrome", L"chrome"},
        {L"msedge", L"edge"},
        {L"firefox", L"firefox"},
        {L"brave", L"brave"},
        {L"arc", L"arc"},
        {L"zen", L"zen"},
        {L"code", L"vscode"},
        {L"code - insiders", L"vscode"},
        {L"discord", L"discord"},
        {L"steam", L"steam"},
        {L"steamwebhelper", L"steam"},
        {L"spotify", L"spotify"},
        {L"telegram", L"telegram"},
        {L"wechat", L"wechat"},
        {L"weixin", L"wechat"},
        {L"qq", L"qq"},
        {L"vlc", L"vlc"},
        {L"notion", L"notion"},
        {L"obsidian", L"obsidian"},
        {L"winword", L"word"},
        {L"excel", L"excel"},
        {L"powerpnt", L"powerpoint"},
        {L"photoshop", L"photoshop"},
        {L"adobe premiere pro", L"premiere"},
        {L"afterfx", L"aftereffects"},
        {L"blender", L"blender"},
        {L"obs64", L"obs"},
        {L"qbittorrent", L"qbittorrent"},
        {L"githubdesktop", L"github"},
        {L"notepad", L"notepad"},
        {L"notepad++", L"notepad"},
        {L"calc", L"calculator"},
        {L"calculatorapp", L"calculator"},
        {L"olk", L"mail"},
        {L"outlook", L"mail"},
        {L"slack", L"slack"},
        {L"zoom", L"zoom"},
    };

    std::wstring stem = ToLowerW(StripExtensionW(ExtractFileNameW(exeNameOrTarget)));
    if (auto it = kExeMap.find(stem); it != kExeMap.end()) {
        return it->second;
    }
    if (stem.find(L"ableton") != std::wstring::npos) return L"ableton";
    if (stem.find(L"photoshop") != std::wstring::npos) return L"photoshop";
    if (stem.find(L"premiere") != std::wstring::npos) return L"premiere";
    if (stem.find(L"afterfx") != std::wstring::npos || stem.find(L"after effects") != std::wstring::npos) {
        return L"aftereffects";
    }
    if (!displayName.empty()) {
        std::wstring d = ToLowerW(displayName);
        if (d == L"finder" || d == L"访达") return L"finder";
        if (d == L"activity monitor" || d == L"moniteur d'activité" || d == L"活动监视器") {
            return L"activity-monitor";
        }
        if (d.find(L"ableton") != std::wstring::npos) return L"ableton";
        if (d.find(L"discord") != std::wstring::npos) return L"discord";
        if (d.find(L"steam") != std::wstring::npos) return L"steam";
        if (d.find(L"chrome") != std::wstring::npos) return L"chrome";
        if (d.find(L"firefox") != std::wstring::npos) return L"firefox";
        if (d.find(L"edge") != std::wstring::npos) return L"edge";
        if (d.find(L"telegram") != std::wstring::npos) return L"telegram";
        if (d.find(L"wechat") != std::wstring::npos || d.find(L"微信") != std::wstring::npos) return L"wechat";
        if (d.find(L"visual studio code") != std::wstring::npos || d == L"vs code") return L"vscode";
    }
    return stem;
}

bool LoadIconPackBgra(const std::wstring& filePath,
                      int targetPx,
                      bool applyFolderTint,
                      uint32_t accentRgb,
                      std::vector<uint8_t>& outBgra,
                      int& outW,
                      int& outH) {
    outBgra.clear();
    outW = outH = 0;
    if (filePath.empty() || targetPx <= 0) return false;
    targetPx = std::clamp(targetPx, 16, 256);

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }

    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(filePath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    ComPtr<IWICBitmapSource> src = frame;
    ComPtr<IWICBitmapScaler> scaler;
    if (static_cast<int>(w) != targetPx || static_cast<int>(h) != targetPx) {
        double scale = static_cast<double>(targetPx) / static_cast<double>(std::max(w, h));
        UINT tw = std::max<UINT>(1, static_cast<UINT>(w * scale + 0.5));
        UINT th = std::max<UINT>(1, static_cast<UINT>(h * scale + 0.5));
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant))) {
            src = scaler;
            w = tw;
            h = th;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return false;
    }

    UINT stride = w * 4;
    outBgra.resize(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data()))) {
        outBgra.clear();
        return false;
    }
    if (applyFolderTint) {
        ApplyTahoeFolderTint(outBgra, accentRgb);
    }
    outW = static_cast<int>(w);
    outH = static_cast<int>(h);
    return true;
}

HICON CreateHiconFromPbgra(const uint8_t* pbgra, int w, int h) {
    if (!pbgra || w <= 0 || h <= 0) return nullptr;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = w;
    bi.bV5Height = -h;  // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi),
                                        DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!colorBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        return nullptr;
    }

    // Un-premultiply into straight ARGB for maximum compatibility with Win32 ImageList.
    uint8_t* dst = static_cast<uint8_t*>(bits);
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    for (size_t i = 0; i < total; i += 4) {
        uint8_t a = pbgra[i + 3];
        if (a == 0) {
            dst[i + 0] = dst[i + 1] = dst[i + 2] = dst[i + 3] = 0;
        } else if (a == 255) {
            dst[i + 0] = pbgra[i + 0];
            dst[i + 1] = pbgra[i + 1];
            dst[i + 2] = pbgra[i + 2];
            dst[i + 3] = 255;
        } else {
            float inv = 255.0f / static_cast<float>(a);
            dst[i + 0] = static_cast<uint8_t>(std::min(255.0f, pbgra[i + 0] * inv + 0.5f));
            dst[i + 1] = static_cast<uint8_t>(std::min(255.0f, pbgra[i + 1] * inv + 0.5f));
            dst[i + 2] = static_cast<uint8_t>(std::min(255.0f, pbgra[i + 2] * inv + 0.5f));
            dst[i + 3] = a;
        }
    }

    // Build a proper 1bpp monochrome AND mask (bit=1 where alpha==0, bit=0 where opaque)
    const int maskStride = ((w + 15) / 16) * 2;
    std::vector<uint8_t> maskBits(static_cast<size_t>(maskStride) * h, 0);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t a = pbgra[(static_cast<size_t>(y) * w + x) * 4 + 3];
            if (a == 0) {
                maskBits[static_cast<size_t>(y) * maskStride + (x >> 3)] |=
                    static_cast<uint8_t>(0x80u >> (x & 7));
            }
        }
    }
    HBITMAP maskBmp = CreateBitmap(w, h, 1, 1, maskBits.data());
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON hIcon = CreateIconIndirect(&ii);
    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(colorBmp);
    return hIcon;
}

}  // namespace macui
