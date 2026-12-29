#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace macupdater {

enum class UpdateSource : int {
    Auto = 0,
    GitHub = 1,
    GitCode = 2,
};

struct UpdaterSettings {
    UpdateSource source = UpdateSource::Auto;
    bool autoCheck = true;
    uint64_t lastCheckUtc = 0;  // Unix epoch seconds
    std::wstring skippedVersion;
};

struct ReleaseInfo {
    bool ok = false;
    std::wstring version;         // e.g. L"4.2.1"
    std::wstring tag;             // e.g. L"v4.2.1"
    std::wstring title;
    std::wstring notes;
    std::wstring zipUrl;
    std::wstring sha256Url;
    std::wstring expectedSha256;  // 64 uppercase hex chars
    uint64_t zipSize = 0;
    std::wstring sourceName;      // L"GitHub" or L"GitCode"
    std::wstring error;
};

// Lightweight registry helpers (zero extra link dependencies for Dock/Finder).
inline uint64_t CurrentUtcEpochSeconds() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    constexpr uint64_t kEpochDiff100ns = 116444736000000000ULL;
    return (u.QuadPart > kEpochDiff100ns) ? ((u.QuadPart - kEpochDiff100ns) / 10000000ULL) : 0ULL;
}

inline UpdaterSettings LoadUpdaterSettings() {
    UpdaterSettings s{};
    constexpr PCWSTR kKey = L"Software\\MacIslandDock\\Updater";
    DWORD dw = 0;
    DWORD sz = sizeof(dw);
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"Source", RRF_RT_REG_DWORD, &type, &dw, &sz) == ERROR_SUCCESS &&
        dw <= 2) {
        s.source = static_cast<UpdateSource>(dw);
    }
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"AutoCheck", RRF_RT_REG_DWORD, &type, &dw, &sz) == ERROR_SUCCESS) {
        s.autoCheck = (dw != 0);
    }
    uint64_t qw = 0;
    sz = sizeof(qw);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"LastCheckUtc", RRF_RT_REG_QWORD, &type, &qw, &sz) == ERROR_SUCCESS) {
        s.lastCheckUtc = qw;
    }
    sz = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"SkippedVersion", RRF_RT_REG_SZ, &type, nullptr, &sz) == ERROR_SUCCESS &&
        sz >= sizeof(WCHAR)) {
        std::wstring buf(sz / sizeof(WCHAR), L'\0');
        if (RegGetValueW(HKEY_CURRENT_USER, kKey, L"SkippedVersion", RRF_RT_REG_SZ, &type, buf.data(), &sz) == ERROR_SUCCESS) {
            buf.resize(wcsnlen(buf.c_str(), buf.size()));
            s.skippedVersion = std::move(buf);
        }
    }
    return s;
}

inline void SaveUpdaterSettings(const UpdaterSettings& s) {
    constexpr PCWSTR kKey = L"Software\\MacIslandDock\\Updater";
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
        return;
    }
    DWORD src = static_cast<DWORD>(s.source);
    DWORD ac = s.autoCheck ? 1u : 0u;
    uint64_t lc = s.lastCheckUtc;
    RegSetValueExW(hk, L"Source", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&src), sizeof(src));
    RegSetValueExW(hk, L"AutoCheck", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&ac), sizeof(ac));
    RegSetValueExW(hk, L"LastCheckUtc", 0, REG_QWORD, reinterpret_cast<const BYTE*>(&lc), sizeof(lc));
    const DWORD strBytes = static_cast<DWORD>((s.skippedVersion.size() + 1) * sizeof(WCHAR));
    RegSetValueExW(hk, L"SkippedVersion", 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(s.skippedVersion.c_str()), strBytes);
    RegCloseKey(hk);
}

inline void TouchLastCheckUtcNow() {
    UpdaterSettings s = LoadUpdaterSettings();
    s.lastCheckUtc = CurrentUtcEpochSeconds();
    SaveUpdaterSettings(s);
}

inline bool ShouldRunQuietAutoCheck() {
    const UpdaterSettings s = LoadUpdaterSettings();
    if (!s.autoCheck) return false;
    const uint64_t now = CurrentUtcEpochSeconds();
    if (now < s.lastCheckUtc) return true;
    return (now - s.lastCheckUtc) >= 86400ULL;
}

inline std::wstring ResolveSiblingUpdaterPath() {
    WCHAR mod[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (!n || n >= ARRAYSIZE(mod)) return L"";
    std::wstring dir(mod, n);
    size_t sl = dir.find_last_of(L"\\/");
    if (sl == std::wstring::npos) return L"";
    dir.resize(sl + 1);
    std::wstring cand = dir + L"MacUpdater.exe";
    if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    return L"";
}

inline bool LaunchMacUpdater(PCWSTR args = nullptr) {
    std::wstring exe = ResolveSiblingUpdaterPath();
    if (exe.empty()) return false;
    std::wstring cmd = L"\"" + exe + L"\"";
    if (args && args[0]) {
        cmd.push_back(L' ');
        cmd += args;
    }
    std::wstring workDir = exe.substr(0, exe.find_last_of(L"\\/"));
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        0, nullptr, workDir.c_str(), &si, &pi)) {
        return false;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Version helpers
std::wstring NormalizeVersionStr(const std::wstring& v);
int CompareVersions(const std::wstring& a, const std::wstring& b);
bool IsNewerVersion(const std::wstring& remote, const std::wstring& current);

// Crypto & network helpers (implemented in updater_core.cpp)
bool ComputeFileSha256Hex(const std::wstring& filePath, std::wstring& outHexUpper);
ReleaseInfo CheckLatestRelease(UpdateSource source);

enum class PrepareStage {
    Downloading = 0,
    Verifying = 1,
    Extracting = 2,
};

bool DownloadAndPrepareUpdate(const ReleaseInfo& info,
                              std::atomic<bool>& cancelFlag,
                              std::function<void(PrepareStage stage, float progress, uint64_t doneBytes, uint64_t totalBytes)> onProgress,
                              std::wstring& outPkgDir,
                              std::wstring& outErr);

std::wstring DetectInstallDir();
bool IsProgramFilesInstallDir(const std::wstring& dir);
bool LaunchDetachedApply(const std::wstring& pkgDir, const std::wstring& installDir, bool isPortable, std::wstring& outErr);
int RunDetachedApply(const std::wstring& pkgDir, const std::wstring& installDir, bool isPortable);

}  // namespace macupdater
