#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <psapi.h>
#include <winternl.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <dxgi1_4.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include "perf_sampler.h"
#include "../mac_i18n.h"

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <cwctype>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace monitor {
namespace {

using NtQuerySystemInfo_t = NTSTATUS(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSysProcessInfo = 5;
constexpr ULONG kSysProcessorPerfInfo = 8;

template <size_t N>
void PushHistory(std::array<float, N>& hist, float val) {
    for (size_t i = 0; i + 1 < N; i++) {
        hist[i] = hist[i + 1];
    }
    hist[N - 1] = val;
}

uint64_t LuidKey(const LUID& l) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(l.HighPart)) << 32) |
           static_cast<uint32_t>(l.LowPart);
}

std::wstring ShortenGpuName(const std::wstring& full) {
    std::wstring s = full;
    auto eraseSub = [&](PCWSTR sub) {
        size_t pos = s.find(sub);
        if (pos != std::wstring::npos) s.erase(pos, wcslen(sub));
    };
    eraseSub(L"NVIDIA GeForce ");
    eraseSub(L"NVIDIA ");
    eraseSub(L"AMD ");
    eraseSub(L"(TM)");
    eraseSub(L" Graphics");
    eraseSub(L" Laptop GPU");
    while (!s.empty() && s.back() == L' ') s.pop_back();
    return s.empty() ? full : s;
}

void ReadCpuRegistryInfo(std::wstring& nameOut, uint32_t& mhzOut) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        nameOut = L"CPU";
        mhzOut = 0;
        return;
    }
    WCHAR buf[256]{};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, L"ProcessorNameString", nullptr, &type,
                         reinterpret_cast<BYTE*>(buf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        nameOut = buf;
        while (!nameOut.empty() && nameOut.back() == L' ') nameOut.pop_back();
    } else {
        nameOut = L"CPU";
    }
    DWORD mhz = 0;
    DWORD mhzSz = sizeof(mhz);
    if (RegQueryValueExW(hKey, L"~MHz", nullptr, &type,
                         reinterpret_cast<BYTE*>(&mhz), &mhzSz) == ERROR_SUCCESS) {
        mhzOut = mhz;
    }
    RegCloseKey(hKey);
}

bool ParseGpuEngineInstance(const WCHAR* inst, uint32_t& pidOut, LUID& luidOut, std::wstring& engTypeOut) {
    if (!inst) return false;
    const WCHAR* pPid = wcsstr(inst, L"pid_");
    const WCHAR* pLuid = wcsstr(inst, L"luid_0x");
    const WCHAR* pEng = wcsstr(inst, L"engtype_");
    if (!pPid || !pLuid || !pEng) return false;

    pidOut = wcstoul(pPid + 4, nullptr, 10);

    WCHAR* next = nullptr;
    unsigned long high = wcstoul(pLuid + 7, &next, 16);
    if (!next || wcsncmp(next, L"_0x", 3) != 0) return false;
    unsigned long low = wcstoul(next + 3, nullptr, 16);
    luidOut.HighPart = static_cast<LONG>(high);
    luidOut.LowPart = static_cast<DWORD>(low);

    pEng += 8;
    const WCHAR* endEng = pEng;
    while (*endEng && *endEng != L'_' && *endEng != L' ') endEng++;
    engTypeOut.assign(pEng, endEng);
    return true;
}

struct CachedProcStatic {
    LONGLONG createTime = 0;
    std::wstring exePath;
    int iconIndex = -1;
    DWORD priorityClass = NORMAL_PRIORITY_CLASS;
    bool efficiencyMode = false;
};

#ifndef PROCESS_POWER_THROTTLING_CURRENT_VERSION
#define PROCESS_POWER_THROTTLING_CURRENT_VERSION 1
#endif
#ifndef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
#define PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1
#endif

struct LocalPowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};

std::wstring ToLowerCopy(std::wstring s) {
    for (auto& c : s) c = static_cast<WCHAR>(std::towlower(c));
    return s;
}

std::wstring GetMonitorConfigDir(bool ensureDir) {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return L"";
    }
    std::wstring dir = std::wstring(appData) + L"\\MacIslandDock";
    CoTaskMemFree(appData);
    if (ensureDir) CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool QueryProcessPowerMeta(uint32_t pid, DWORD& outPrio, bool& outEco) {
    outPrio = NORMAL_PRIORITY_CLASS;
    outEco = false;
    if (pid <= 4) return false;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return false;
    DWORD pc = GetPriorityClass(hp);
    if (pc != 0) outPrio = pc;
    LocalPowerThrottlingState pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (GetProcessInformation(hp, ProcessPowerThrottling, &pts, sizeof(pts))) {
        outEco = (pts.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
    }
    if (!outEco && pc == IDLE_PRIORITY_CLASS) {
        // IDLE without execution-speed flag is not strictly EcoQoS, keep exact flag
    }
    CloseHandle(hp);
    return true;
}

void DetectHybridCpuCoreClasses(uint32_t logicalCores, std::vector<uint8_t>& outClasses, bool& outHybrid) {
    outClasses.assign(logicalCores, 0);
    outHybrid = false;
    using GetSysCpuSet_t = BOOL(WINAPI*)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto fn = k32 ? reinterpret_cast<GetSysCpuSet_t>(GetProcAddress(k32, "GetSystemCpuSetInformation")) : nullptr;
    if (!fn) return;
    ULONG needed = 0;
    fn(nullptr, 0, &needed, nullptr, 0);
    if (needed == 0) return;
    std::vector<BYTE> buf(needed);
    if (!fn(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()), needed, &needed, nullptr, 0)) {
        return;
    }
    std::vector<BYTE> effByCore(logicalCores, 0);
    std::set<BYTE> distinctEff;
    ULONG offset = 0;
    while (offset < needed) {
        const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buf.data() + offset);
        if (info->Size == 0) break;
        if (info->Type == CpuSetInformation) {
            uint32_t lpIdx = info->CpuSet.LogicalProcessorIndex;
            if (lpIdx < logicalCores) {
                effByCore[lpIdx] = info->CpuSet.EfficiencyClass;
                distinctEff.insert(info->CpuSet.EfficiencyClass);
            }
        }
        offset += info->Size;
    }
    if (distinctEff.size() <= 1) return;
    outHybrid = true;
    std::vector<BYTE> sorted(distinctEff.begin(), distinctEff.end());
    // Higher EfficiencyClass = faster P-Core; lower = E-Core / LP-E Core
    const BYTE maxEff = sorted.back();
    const BYTE minEff = sorted.front();
    for (uint32_t c = 0; c < logicalCores; c++) {
        if (effByCore[c] == maxEff) outClasses[c] = 1;       // P-Core
        else if (distinctEff.size() >= 3 && effByCore[c] == minEff) outClasses[c] = 3; // LP-E Core
        else outClasses[c] = 2;                              // E-Core
    }
}

struct PrevProcDynamic {
    LONGLONG kernelUserTime = 0;
    ULONGLONG ioBytes = 0;
    bool seenThisTick = false;
};

struct PrevCoreTimes {
    LONGLONG idle = 0;
    LONGLONG total = 0;
};

struct DxgAdapterInfo {
    GpuAdapterSnapshot info;
    ComPtr<IDXGIAdapter3> adapter3;
};

std::wstring ResolveSiblingExe(PCWSTR name) {
    WCHAR mod[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n == 0 || n >= ARRAYSIZE(mod)) return L"";
    if (WCHAR* slash = wcsrchr(mod, L'\\')) {
        *(slash + 1) = L'\0';
        std::wstring cand = std::wstring(mod) + name;
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cand;
        }
    }
    return L"";
}

bool IsStartupApprovedDisabled(HKEY root, PCWSTR approvedSubkey, DWORD samFlags, PCWSTR valueName) {
    if (!valueName || !valueName[0]) return false;
    std::wstring path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";
    path += approvedSubkey;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ | samFlags, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    BYTE buf[64]{};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    bool disabled = false;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, buf, &sz) == ERROR_SUCCESS &&
        type == REG_BINARY && sz >= 1 && (buf[0] & 1) != 0) {
        disabled = true;
    }
    RegCloseKey(hKey);
    return disabled;
}

std::wstring ExtractExeFromCommand(const std::wstring& cmd) {
    if (cmd.empty()) return L"";
    WCHAR exp[2048]{};
    ExpandEnvironmentStringsW(cmd.c_str(), exp, ARRAYSIZE(exp));
    std::wstring s = exp;
    size_t a = s.find_first_not_of(L" \t");
    if (a == std::wstring::npos) return L"";
    s = s.substr(a);
    if (s[0] == L'"') {
        size_t q2 = s.find(L'"', 1);
        if (q2 != std::wstring::npos) return s.substr(1, q2 - 1);
    }
    std::wstring low = s;
    for (auto& c : low) c = static_cast<WCHAR>(std::towlower(c));
    for (PCWSTR ext : {L".exe ", L".bat ", L".cmd ", L".lnk "}) {
        size_t p = low.find(ext);
        if (p != std::wstring::npos) {
            return s.substr(0, p + wcslen(ext) - 1);
        }
    }
    size_t sp = s.find(L' ');
    return sp != std::wstring::npos ? s.substr(0, sp) : s;
}

void EnumStartupRegistryKey(HKEY root, PCWSTR runSubkey, PCWSTR approvedSubkey, DWORD samFlags,
                            PCWSTR scopeLabel, std::vector<StartupItem>& out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, runSubkey, 0, KEY_READ | samFlags, &hKey) != ERROR_SUCCESS) {
        return;
    }
    DWORD count = 0, maxName = 0, maxData = 0;
    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                         &count, &maxName, &maxData, nullptr, nullptr) == ERROR_SUCCESS) {
        std::vector<WCHAR> name(maxName + 2);
        std::vector<BYTE> data(maxData + 4);
        for (DWORD i = 0; i < count; i++) {
            DWORD nl = static_cast<DWORD>(name.size());
            DWORD dl = static_cast<DWORD>(data.size());
            DWORD type = 0;
            if (RegEnumValueW(hKey, i, name.data(), &nl, nullptr, &type, data.data(), &dl) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ) && dl >= sizeof(WCHAR)) {
                StartupItem item;
                item.name = name.data();
                item.command = reinterpret_cast<PCWSTR>(data.data());
                item.exePath = ExtractExeFromCommand(item.command);
                item.scopeLabel = scopeLabel;
                item.enabled = !IsStartupApprovedDisabled(root, approvedSubkey, samFlags, item.name.c_str());
                item.isRegistry = true;
                item.regRoot = root;
                item.runSubkey = runSubkey;
                item.approvedSubkey = approvedSubkey;
                item.samFlags = samFlags;
                out.push_back(std::move(item));
            }
        }
    }
    RegCloseKey(hKey);
}

void EnumStartupDir(REFKNOWNFOLDERID folderId, HKEY approvedRoot, PCWSTR scopeLabel,
                    std::vector<StartupItem>& out) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &p)) || !p) return;
    std::wstring dir = p;
    CoTaskMemFree(p);

    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (_wcsicmp(fd.cFileName, L"desktop.ini") == 0) continue;

        StartupItem item;
        item.name = fd.cFileName;
        item.folderFilePath = dir + L"\\" + fd.cFileName;
        item.command = item.folderFilePath;
        item.exePath = item.folderFilePath;
        item.scopeLabel = scopeLabel;
        item.enabled = !IsStartupApprovedDisabled(approvedRoot, L"StartupFolder", 0, fd.cFileName);
        item.isRegistry = false;
        item.regRoot = approvedRoot;
        item.approvedSubkey = L"StartupFolder";
        out.push_back(std::move(item));
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

}  // namespace

PerfSampler::PerfSampler() = default;

PerfSampler::~PerfSampler() {
    Stop();
}

void PerfSampler::Start(HWND notifyWnd) {
    Stop();
    LoadQuietSettings();
    m_notifyWnd = notifyWnd;
    m_stop.store(false, std::memory_order_release);
    m_thread = std::thread([this]() { WorkerLoop(); });
}

void PerfSampler::Stop() {
    m_stop.store(true, std::memory_order_release);
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
    RestoreAllQuietPids();
}

void PerfSampler::SetMinimized(bool minimized) {
    m_minimized.store(minimized, std::memory_order_release);
}

void PerfSampler::LoadQuietSettings() {
    std::wstring dir = GetMonitorConfigDir(false);
    bool enabled = false;
    if (!dir.empty()) {
        std::wstring ini = dir + L"\\monitor_settings.ini";
        enabled = GetPrivateProfileIntW(L"Monitor", L"quietBackground", 0, ini.c_str()) != 0;
    }
    m_quietEnabled.store(enabled, std::memory_order_release);

    std::lock_guard<std::mutex> lock(m_quietMu);
    m_quietNames.clear();
    if (!dir.empty()) {
        std::wstring path = dir + L"\\quiet_apps.txt";
        HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD sz = GetFileSize(hf, nullptr);
            if (sz > 0 && sz < 128 * 1024) {
                std::string raw(sz, '\0');
                DWORD got = 0;
                if (ReadFile(hf, raw.data(), sz, &got, nullptr) && got > 0) {
                    int wl = MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(got), nullptr, 0);
                    if (wl > 0) {
                        std::wstring text(wl, L'\0');
                        MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(got), text.data(), wl);
                        size_t pos = 0;
                        while (pos < text.size()) {
                            size_t eol = text.find(L'\n', pos);
                            if (eol == std::wstring::npos) eol = text.size();
                            std::wstring line = text.substr(pos, eol - pos);
                            while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) line.pop_back();
                            size_t start = line.find_first_not_of(L" \t");
                            if (start != std::wstring::npos) {
                                line = ToLowerCopy(line.substr(start));
                                if (!line.empty() && line[0] != L'#') m_quietNames.push_back(std::move(line));
                            }
                            pos = (eol < text.size()) ? (eol + 1) : text.size();
                        }
                    }
                }
            }
            CloseHandle(hf);
            return;
        }
    }
    // Seed sensible defaults when quiet_apps.txt does not exist yet
    for (PCWSTR def : {
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"discord.exe",
        L"slack.exe", L"teams.exe", L"ms-teams.exe", L"spotify.exe",
        L"code.exe", L"steamwebhelper.exe", L"epicgameslauncher.exe",
        L"wechat.exe", L"qq.exe"
    }) {
        m_quietNames.emplace_back(def);
    }
}

void PerfSampler::SaveQuietEnabled(bool enabled) {
    std::wstring dir = GetMonitorConfigDir(true);
    if (dir.empty()) return;
    std::wstring ini = dir + L"\\monitor_settings.ini";
    WritePrivateProfileStringW(L"Monitor", L"quietBackground", enabled ? L"1" : L"0", ini.c_str());
}

void PerfSampler::SaveQuietListLocked() const {
    std::wstring dir = GetMonitorConfigDir(true);
    if (dir.empty()) return;
    std::wstring path = dir + L"\\quiet_apps.txt";
    std::string out;
    for (const auto& name : m_quietNames) {
        int ul = WideCharToMultiByte(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()), nullptr, 0, nullptr, nullptr);
        if (ul > 0) {
            std::string u(ul, '\0');
            WideCharToMultiByte(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()), u.data(), ul, nullptr, nullptr);
            out += u + "\r\n";
        }
    }
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hf, out.data(), static_cast<DWORD>(out.size()), &wr, nullptr);
        CloseHandle(hf);
    }
}

void PerfSampler::RestoreAllQuietPids() {
    std::vector<uint32_t> pids;
    {
        std::lock_guard<std::mutex> lock(m_quietMu);
        pids.swap(m_quietAppliedPids);
    }
    for (uint32_t pid : pids) {
        SetProcessEfficiencyMode(pid, false, nullptr);
    }
}

void PerfSampler::SetQuietBackgroundEnabled(bool enabled) {
    m_quietEnabled.store(enabled, std::memory_order_release);
    SaveQuietEnabled(enabled);
    if (!enabled) {
        RestoreAllQuietPids();
    }
    RequestImmediateRefresh();
}

bool PerfSampler::IsProcessQuietListed(const std::wstring& exeName) const {
    std::wstring low = ToLowerCopy(exeName);
    std::lock_guard<std::mutex> lock(m_quietMu);
    return std::find(m_quietNames.begin(), m_quietNames.end(), low) != m_quietNames.end();
}

bool PerfSampler::ToggleProcessQuietListed(const std::wstring& exeName) {
    std::wstring low = ToLowerCopy(exeName);
    if (low.empty()) return false;
    bool nowListed = false;
    {
        std::lock_guard<std::mutex> lock(m_quietMu);
        auto it = std::find(m_quietNames.begin(), m_quietNames.end(), low);
        if (it != m_quietNames.end()) {
            m_quietNames.erase(it);
            nowListed = false;
        } else {
            m_quietNames.push_back(low);
            nowListed = true;
        }
        SaveQuietListLocked();
    }
    RequestImmediateRefresh();
    return nowListed;
}

void PerfSampler::RequestImmediateRefresh() {
    m_forceMetaRefresh.store(true, std::memory_order_release);
    m_cv.notify_all();
}

std::shared_ptr<const SystemSnapshot> PerfSampler::Latest() const {
    std::lock_guard<std::mutex> lock(m_snapMu);
    return m_latest;
}

void PerfSampler::WorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto ntQuerySysInfo = ntdll
        ? reinterpret_cast<NtQuerySystemInfo_t>(GetProcAddress(ntdll, "NtQuerySystemInformation"))
        : nullptr;

    std::wstring cpuName;
    uint32_t cpuBaseMhz = 0;
    ReadCpuRegistryInfo(cpuName, cpuBaseMhz);
#ifndef ALL_GROUPS
#define ALL_GROUPS 0xFFFF
#endif
    const uint32_t logicalCores = std::max<uint32_t>(1, GetActiveProcessorCount(ALL_GROUPS));

    // Enumerate hardware GPU adapters via DXGI
    std::vector<DxgAdapterInfo> dxgAdapters;
    {
        ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory) {
            ComPtr<IDXGIAdapter1> ad1;
            for (UINT i = 0; factory->EnumAdapters1(i, &ad1) != DXGI_ERROR_NOT_FOUND; i++, ad1.Reset()) {
                DXGI_ADAPTER_DESC1 desc{};
                if (FAILED(ad1->GetDesc1(&desc))) continue;
                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

                DxgAdapterInfo entry;
                entry.info.name = desc.Description;
                entry.info.shortName = ShortenGpuName(entry.info.name);
                entry.info.luid = desc.AdapterLuid;
                entry.info.vramTotalBytes = desc.DedicatedVideoMemory;
                entry.info.sharedTotalBytes = desc.SharedSystemMemory;
                ad1.As(&entry.adapter3);
                dxgAdapters.push_back(std::move(entry));
            }
        }
    }

    // Persistent PDH query for Disk and GPU Engine utilization
    PDH_HQUERY pdhQuery = nullptr;
    PDH_HCOUNTER hDiskRead = nullptr;
    PDH_HCOUNTER hDiskWrite = nullptr;
    PDH_HCOUNTER hDiskTime = nullptr;
    PDH_HCOUNTER hGpuEngine = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &pdhQuery) == ERROR_SUCCESS && pdhQuery) {
        PdhAddEnglishCounterW(pdhQuery, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec", 0, &hDiskRead);
        PdhAddEnglishCounterW(pdhQuery, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec", 0, &hDiskWrite);
        PdhAddEnglishCounterW(pdhQuery, L"\\PhysicalDisk(_Total)\\% Disk Time", 0, &hDiskTime);
        PdhAddEnglishCounterW(pdhQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &hGpuEngine);
        PdhCollectQueryData(pdhQuery);
    }

    // Persistent history & delta state across ticks
    SystemSnapshot persistent{};
    persistent.cpuName = cpuName;
    persistent.logicalCores = logicalCores;
    persistent.baseMhz = cpuBaseMhz;
    persistent.corePercents.assign(logicalCores, 0.0f);
    DetectHybridCpuCoreClasses(logicalCores, persistent.coreClasses, persistent.isHybridCpu);
    for (const auto& ga : dxgAdapters) {
        persistent.gpus.push_back(ga.info);
    }

    uint32_t tickCounter = 0;

    std::vector<PrevCoreTimes> prevCores(logicalCores);
    bool hasPrevCores = false;
    std::unordered_map<uint32_t, PrevProcDynamic> prevProcs;
    std::unordered_map<uint32_t, CachedProcStatic> staticCache;
    std::vector<BYTE> sysProcBuf(256 * 1024);
    std::vector<BYTE> pdhArrayBuf;

    uint64_t prevNetIn = 0;
    uint64_t prevNetOut = 0;
    bool hasPrevNet = false;

    auto prevWall = std::chrono::steady_clock::now();
    bool firstTick = true;

    while (!m_stop.load(std::memory_order_acquire)) {
        auto nowWall = std::chrono::steady_clock::now();
        double elapsedSec = std::chrono::duration<double>(nowWall - prevWall).count();
        if (elapsedSec < 0.05) elapsedSec = 1.0;
        prevWall = nowWall;

        // 1. CPU per-core & total via NtQuerySystemInformation(8)
        if (ntQuerySysInfo) {
            std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> coreInfo(logicalCores);
            ULONG retLen = 0;
            NTSTATUS st = ntQuerySysInfo(
                kSysProcessorPerfInfo, coreInfo.data(),
                static_cast<ULONG>(coreInfo.size() * sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION)),
                &retLen);
            if (NT_SUCCESS(st)) {
                double sumPct = 0.0;
                uint32_t actual = std::min<uint32_t>(
                    logicalCores, static_cast<uint32_t>(retLen / sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION)));
                for (uint32_t c = 0; c < actual; c++) {
                    LONGLONG idle = coreInfo[c].IdleTime.QuadPart;
                    LONGLONG total = coreInfo[c].KernelTime.QuadPart + coreInfo[c].UserTime.QuadPart;
                    double pct = 0.0;
                    if (hasPrevCores) {
                        LONGLONG dTotal = total - prevCores[c].total;
                        LONGLONG dIdle = idle - prevCores[c].idle;
                        if (dTotal > 0) {
                            pct = std::clamp(100.0 * static_cast<double>(dTotal - dIdle) / static_cast<double>(dTotal),
                                             0.0, 100.0);
                        }
                    }
                    prevCores[c].idle = idle;
                    prevCores[c].total = total;
                    persistent.corePercents[c] = static_cast<float>(pct);
                    sumPct += pct;
                }
                if (actual > 0) {
                    persistent.cpuTotalPercent = hasPrevCores ? (sumPct / actual) : 0.0;
                    hasPrevCores = true;
                }
            }
        }
        PushHistory(persistent.cpuHistory, static_cast<float>(persistent.cpuTotalPercent));

        // 2. Memory & global system counters via GetPerformanceInfo
        PERFORMANCE_INFORMATION pi{sizeof(pi)};
        if (GetPerformanceInfo(&pi, sizeof(pi))) {
            const uint64_t pageSz = pi.PageSize ? static_cast<uint64_t>(pi.PageSize) : 4096ULL;
            persistent.ramTotalBytes = static_cast<uint64_t>(pi.PhysicalTotal) * pageSz;
            persistent.ramAvailBytes = static_cast<uint64_t>(pi.PhysicalAvailable) * pageSz;
            persistent.ramUsedBytes = (persistent.ramTotalBytes > persistent.ramAvailBytes)
                ? (persistent.ramTotalBytes - persistent.ramAvailBytes) : 0;
            persistent.ramCommitBytes = static_cast<uint64_t>(pi.CommitTotal) * pageSz;
            persistent.ramCommitLimitBytes = static_cast<uint64_t>(pi.CommitLimit) * pageSz;
            persistent.ramCachedBytes = static_cast<uint64_t>(pi.SystemCache) * pageSz;
            persistent.ramPagedPoolBytes = static_cast<uint64_t>(pi.KernelPaged) * pageSz;
            persistent.ramNonPagedPoolBytes = static_cast<uint64_t>(pi.KernelNonpaged) * pageSz;
            persistent.ramPercent = persistent.ramTotalBytes > 0
                ? (100.0 * static_cast<double>(persistent.ramUsedBytes) / static_cast<double>(persistent.ramTotalBytes))
                : 0.0;
            persistent.processCount = pi.ProcessCount;
            persistent.threadCount = pi.ThreadCount;
            persistent.handleCount = pi.HandleCount;
        }
        persistent.uptimeSeconds = GetTickCount64() / 1000ULL;
        PushHistory(persistent.ramHistory, static_cast<float>(persistent.ramPercent));

        // 3. PDH Disk + GPU Engine telemetry
        std::unordered_map<uint32_t, std::unordered_map<uint64_t, std::unordered_map<std::wstring, double>>> pidGpuEngines;
        std::unordered_map<uint64_t, std::unordered_map<std::wstring, double>> adapterGpuEngines;

        if (pdhQuery && PdhCollectQueryData(pdhQuery) == ERROR_SUCCESS) {
            PDH_FMT_COUNTERVALUE cv{};
            if (hDiskRead && PdhGetFormattedCounterValue(hDiskRead, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS &&
                (cv.CStatus == PDH_CSTATUS_VALID_DATA || cv.CStatus == PDH_CSTATUS_NEW_DATA)) {
                persistent.diskReadBps = std::max(0.0, cv.doubleValue);
            }
            if (hDiskWrite && PdhGetFormattedCounterValue(hDiskWrite, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS &&
                (cv.CStatus == PDH_CSTATUS_VALID_DATA || cv.CStatus == PDH_CSTATUS_NEW_DATA)) {
                persistent.diskWriteBps = std::max(0.0, cv.doubleValue);
            }
            if (hDiskTime && PdhGetFormattedCounterValue(hDiskTime, PDH_FMT_DOUBLE, nullptr, &cv) == ERROR_SUCCESS &&
                (cv.CStatus == PDH_CSTATUS_VALID_DATA || cv.CStatus == PDH_CSTATUS_NEW_DATA)) {
                persistent.diskActivePercent = std::clamp(cv.doubleValue, 0.0, 100.0);
            }

            if (hGpuEngine) {
                DWORD bufSz = static_cast<DWORD>(pdhArrayBuf.size());
                DWORD itemCount = 0;
                PDH_STATUS st = PdhGetFormattedCounterArrayW(
                    hGpuEngine, PDH_FMT_DOUBLE, &bufSz, &itemCount,
                    pdhArrayBuf.empty() ? nullptr : reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(pdhArrayBuf.data()));
                if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bufSz > 0) {
                    pdhArrayBuf.resize(bufSz);
                    st = PdhGetFormattedCounterArrayW(
                        hGpuEngine, PDH_FMT_DOUBLE, &bufSz, &itemCount,
                        reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(pdhArrayBuf.data()));
                }
                if (st == ERROR_SUCCESS && itemCount > 0) {
                    const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(pdhArrayBuf.data());
                    for (DWORD i = 0; i < itemCount; i++) {
                        if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA &&
                            items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA) {
                            continue;
                        }
                        double val = items[i].FmtValue.doubleValue;
                        if (val <= 0.001) continue;
                        uint32_t pid = 0;
                        LUID luid{};
                        std::wstring engType;
                        if (ParseGpuEngineInstance(items[i].szName, pid, luid, engType)) {
                            uint64_t lk = LuidKey(luid);
                            adapterGpuEngines[lk][engType] += val;
                            pidGpuEngines[pid][lk][engType] += val;
                        }
                    }
                }
            }
        }
        PushHistory(persistent.diskHistory, static_cast<float>(persistent.diskActivePercent));
        PushHistory(persistent.diskReadHistory, static_cast<float>(persistent.diskReadBps / (1024.0 * 1024.0)));
        PushHistory(persistent.diskWriteHistory, static_cast<float>(persistent.diskWriteBps / (1024.0 * 1024.0)));

        // Update GPU adapter utilization + live VRAM via DXGI1_4
        for (size_t gi = 0; gi < dxgAdapters.size() && gi < persistent.gpus.size(); gi++) {
            auto& dst = persistent.gpus[gi];
            const uint64_t lk = LuidKey(dst.luid);
            double u3d = 0.0, uCopy = 0.0, uVid = 0.0, uMax = 0.0;
            if (auto it = adapterGpuEngines.find(lk); it != adapterGpuEngines.end()) {
                for (const auto& [etype, val] : it->second) {
                    double clamped = std::clamp(val, 0.0, 100.0);
                    uMax = std::max(uMax, clamped);
                    if (_wcsicmp(etype.c_str(), L"3D") == 0) u3d = std::max(u3d, clamped);
                    else if (_wcsicmp(etype.c_str(), L"Copy") == 0) uCopy = std::max(uCopy, clamped);
                    else if (_wcsnicmp(etype.c_str(), L"Video", 5) == 0) uVid = std::max(uVid, clamped);
                }
            }
            dst.utilTotal = uMax;
            dst.util3D = u3d;
            dst.utilCopy = uCopy;
            dst.utilVideo = uVid;
            if (dxgAdapters[gi].adapter3) {
                DXGI_QUERY_VIDEO_MEMORY_INFO loc{}, nonLoc{};
                if (SUCCEEDED(dxgAdapters[gi].adapter3->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &loc))) {
                    dst.vramUsedBytes = loc.CurrentUsage;
                }
                if (SUCCEEDED(dxgAdapters[gi].adapter3->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLoc))) {
                    dst.sharedUsedBytes = nonLoc.CurrentUsage;
                }
            }
            PushHistory(dst.history, static_cast<float>(dst.utilTotal));
        }

        // 4. Network via GetIfTable2
        {
            PMIB_IF_TABLE2 ifTable = nullptr;
            if (GetIfTable2(&ifTable) == NO_ERROR && ifTable) {
                uint64_t sumIn = 0, sumOut = 0;
                uint64_t bestSpeed = 0;
                std::wstring bestName;
                for (ULONG i = 0; i < ifTable->NumEntries; i++) {
                    const auto& row = ifTable->Table[i];
                    if (row.OperStatus != IfOperStatusUp) continue;
                    if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
                    if (!row.InterfaceAndOperStatusFlags.HardwareInterface ||
                        row.InterfaceAndOperStatusFlags.FilterInterface) {
                        continue;
                    }
                    sumIn += row.InOctets;
                    sumOut += row.OutOctets;
                    if (row.TransmitLinkSpeed > bestSpeed) {
                        bestSpeed = row.TransmitLinkSpeed;
                        bestName = row.Description;
                    }
                }
                FreeMibTable(ifTable);
                if (hasPrevNet && sumIn >= prevNetIn && sumOut >= prevNetOut) {
                    persistent.netRecvBps = static_cast<double>(sumIn - prevNetIn) / elapsedSec;
                    persistent.netSendBps = static_cast<double>(sumOut - prevNetOut) / elapsedSec;
                }
                prevNetIn = sumIn;
                prevNetOut = sumOut;
                hasPrevNet = true;
                if (!bestName.empty()) {
                    persistent.netAdapterName = std::move(bestName);
                    persistent.netLinkMbps = bestSpeed / 1000000ULL;
                }
            }
        }
        PushHistory(persistent.netRecvHistory, static_cast<float>(persistent.netRecvBps * 8.0 / 1000000.0));
        PushHistory(persistent.netSendHistory, static_cast<float>(persistent.netSendBps * 8.0 / 1000000.0));

        // 5. Process list via NtQuerySystemInformation(5)
        const bool refreshMetaThisTick = firstTick || m_forceMetaRefresh.exchange(false, std::memory_order_acq_rel) || ((tickCounter % 2) == 0);
        tickCounter++;
        const bool quietOn = m_quietEnabled.load(std::memory_order_acquire);
        DWORD fgPid = 0;
        if (quietOn) {
            HWND fg = GetForegroundWindow();
            if (fg) GetWindowThreadProcessId(fg, &fgPid);
        }
        std::unordered_set<std::wstring> quietSet;
        std::unordered_set<uint32_t> quietAppliedSet;
        {
            std::lock_guard<std::mutex> ql(m_quietMu);
            quietSet.insert(m_quietNames.begin(), m_quietNames.end());
            quietAppliedSet.insert(m_quietAppliedPids.begin(), m_quietAppliedPids.end());
        }
        std::unordered_set<uint32_t> livePids;
        persistent.processes.clear();
        if (ntQuerySysInfo) {
            ULONG need = 0;
            NTSTATUS st = ERROR_SUCCESS;
            for (int attempt = 0; attempt < 4; attempt++) {
                st = ntQuerySysInfo(kSysProcessInfo, sysProcBuf.data(),
                                    static_cast<ULONG>(sysProcBuf.size()), &need);
                if (st == static_cast<NTSTATUS>(0xC0000004L)) {  // STATUS_INFO_LENGTH_MISMATCH
                    sysProcBuf.resize(std::max<size_t>(sysProcBuf.size() * 2, need + 65536));
                } else {
                    break;
                }
            }
            if (NT_SUCCESS(st)) {
                for (auto& kv : prevProcs) kv.second.seenThisTick = false;

                const double wallNs100 = elapsedSec * 10000000.0 * static_cast<double>(logicalCores);
                size_t offset = 0;
                while (true) {
                    const auto* spi = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(sysProcBuf.data() + offset);
                    const uint32_t pid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(spi->UniqueProcessId));

                    ProcessRow row;
                    row.pid = pid;
                    row.parentPid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(spi->InheritedFromUniqueProcessId));
                    if (pid == 0) {
                        row.name = maci18n::T(
                            L"System Idle Process",
                            L"Processus inactif du syst\u00e8me",
                            L"\u7cfb\u7edf\u7a7a\u95f2\u8fdb\u7a0b");
                    } else if (spi->ImageName.Buffer && spi->ImageName.Length > 0) {
                        row.name.assign(spi->ImageName.Buffer, spi->ImageName.Length / sizeof(WCHAR));
                    } else {
                        row.name = L"System";
                    }

                    // On Windows Vista+ x64, SYSTEM_PROCESS_INFORMATION::Reserved[0] is WorkingSetPrivateSize
                    uint64_t wsPriv = (spi->Reserved[0].QuadPart > 0)
                        ? static_cast<uint64_t>(spi->Reserved[0].QuadPart)
                        : static_cast<uint64_t>(spi->VirtualMemoryCounters.WorkingSetSize);
                    row.workingSetPrivateBytes = wsPriv;
                    row.threadCount = spi->NumberOfThreads;
                    row.handleCount = spi->HandleCount;

                    const LONGLONG ku = spi->KernelTime.QuadPart + spi->UserTime.QuadPart;
                    const ULONGLONG io = static_cast<ULONGLONG>(spi->IoCounters.ReadTransferCount) +
                                         static_cast<ULONGLONG>(spi->IoCounters.WriteTransferCount);

                    auto prevIt = prevProcs.find(pid);
                    if (prevIt != prevProcs.end() && wallNs100 > 0.0 && pid != 0) {
                        LONGLONG dKu = ku - prevIt->second.kernelUserTime;
                        if (dKu > 0) {
                            row.cpuPercent = std::clamp(100.0 * static_cast<double>(dKu) / wallNs100, 0.0, 100.0);
                        }
                        if (io >= prevIt->second.ioBytes) {
                            row.diskBytesPerSec = static_cast<double>(io - prevIt->second.ioBytes) / elapsedSec;
                        }
                    }
                    prevProcs[pid] = PrevProcDynamic{ku, io, true};

                    if (auto pIt = pidGpuEngines.find(pid); pIt != pidGpuEngines.end()) {
                        double maxPidGpu = 0.0;
                        for (const auto& [lk, engMap] : pIt->second) {
                            for (const auto& [etype, v] : engMap) {
                                maxPidGpu = std::max(maxPidGpu, std::clamp(v, 0.0, 100.0));
                            }
                        }
                        row.gpuPercent = maxPidGpu;
                    }

                    // Cache executable path + system icon index per (pid, createTime)
                    if (pid > 4) {
                        livePids.insert(pid);
                        auto& cached = staticCache[pid];
                        bool isNewProc = (cached.createTime != spi->CreateTime.QuadPart);
                        if (isNewProc) {
                            cached.createTime = spi->CreateTime.QuadPart;
                            cached.exePath.clear();
                            cached.iconIndex = -1;
                            cached.priorityClass = NORMAL_PRIORITY_CLASS;
                            cached.efficiencyMode = false;
                            if (HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                                WCHAR pathBuf[MAX_PATH * 2]{};
                                DWORD pathLen = ARRAYSIZE(pathBuf);
                                if (QueryFullProcessImageNameW(hp, 0, pathBuf, &pathLen) && pathLen > 0) {
                                    cached.exePath.assign(pathBuf, pathLen);
                                    SHFILEINFOW sfi{};
                                    if (SHGetFileInfoW(cached.exePath.c_str(), FILE_ATTRIBUTE_NORMAL,
                                                       &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
                                        cached.iconIndex = sfi.iIcon;
                                    }
                                }
                                DWORD pc = GetPriorityClass(hp);
                                if (pc != 0) cached.priorityClass = pc;
                                LocalPowerThrottlingState pts{};
                                pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
                                if (GetProcessInformation(hp, ProcessPowerThrottling, &pts, sizeof(pts))) {
                                    cached.efficiencyMode = (pts.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
                                }
                                CloseHandle(hp);
                            }
                        } else if (refreshMetaThisTick) {
                            QueryProcessPowerMeta(pid, cached.priorityClass, cached.efficiencyMode);
                        }
                        row.exePath = cached.exePath;
                        row.iconIndex = cached.iconIndex;
                        row.priorityClass = cached.priorityClass;
                        row.efficiencyMode = cached.efficiencyMode;
                        std::wstring lowName = ToLowerCopy(row.name);
                        row.isQuietListed = (quietSet.count(lowName) > 0);
                        if ((!row.isQuietListed || !quietOn) && quietAppliedSet.count(pid)) {  // unticked or off: give it back
                            if (SetProcessEfficiencyMode(pid, false, nullptr)) {
                                quietAppliedSet.erase(pid);
                                cached.efficiencyMode = false;
                                cached.priorityClass = NORMAL_PRIORITY_CLASS;
                                row.efficiencyMode = false;
                                row.priorityClass = NORMAL_PRIORITY_CLASS;
                            }
                        }
                        if (quietOn && row.isQuietListed) {
                            if (pid == fgPid) {
                                if (quietAppliedSet.count(pid)) {
                                    if (SetProcessEfficiencyMode(pid, false, nullptr)) {
                                        quietAppliedSet.erase(pid);
                                        cached.efficiencyMode = false;
                                        cached.priorityClass = NORMAL_PRIORITY_CLASS;
                                        row.efficiencyMode = false;
                                        row.priorityClass = NORMAL_PRIORITY_CLASS;
                                    }
                                }
                            } else {
                                if (!quietAppliedSet.count(pid)) {
                                    if (SetProcessEfficiencyMode(pid, true, nullptr)) {
                                        quietAppliedSet.insert(pid);
                                        cached.efficiencyMode = true;
                                        cached.priorityClass = IDLE_PRIORITY_CLASS;
                                        row.efficiencyMode = true;
                                        row.priorityClass = IDLE_PRIORITY_CLASS;
                                    }
                                }
                            }
                        }
                    }
                    if (row.iconIndex < 0) {
                        static int s_defaultExeIcon = -1;
                        if (s_defaultExeIcon < 0) {
                            SHFILEINFOW sfi{};
                            if (SHGetFileInfoW(L"app.exe", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                                               SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {
                                s_defaultExeIcon = sfi.iIcon;
                            }
                        }
                        row.iconIndex = s_defaultExeIcon;
                    }

                    persistent.processes.push_back(std::move(row));
                    if (spi->NextEntryOffset == 0) break;
                    offset += spi->NextEntryOffset;
                }

                // Prune dead PIDs from delta, static, and quiet-applied caches
                for (auto it = prevProcs.begin(); it != prevProcs.end();) {
                    if (!it->second.seenThisTick) {
                        staticCache.erase(it->first);
                        it = prevProcs.erase(it);
                    } else {
                        ++it;
                    }
                }
                for (auto it = quietAppliedSet.begin(); it != quietAppliedSet.end();) {
                    if (!livePids.count(*it)) it = quietAppliedSet.erase(it);
                    else ++it;
                }
                {
                    std::lock_guard<std::mutex> ql(m_quietMu);
                    m_quietAppliedPids.assign(quietAppliedSet.begin(), quietAppliedSet.end());
                }
                persistent.quietActiveCount = static_cast<uint32_t>(quietAppliedSet.size());
            }
        }

        auto published = std::make_shared<SystemSnapshot>(persistent);
        {
            std::lock_guard<std::mutex> lock(m_snapMu);
            m_latest = std::move(published);
        }
        if (m_notifyWnd && IsWindow(m_notifyWnd)) {
            PostMessageW(m_notifyWnd, WM_APP_SNAPSHOT_READY, 0, 0);
        }

        // First tick just warms delta baselines -> wait only 350ms for second tick so graphs appear right away
        int waitMs = firstTick ? 350 : (m_minimized.load(std::memory_order_acquire) ? 2500 : 1000);
        firstTick = false;
        std::unique_lock<std::mutex> lk(m_cvMu);
        m_cv.wait_for(lk, std::chrono::milliseconds(waitMs),
                      [this]() { return m_stop.load(std::memory_order_acquire); });
    }

    if (pdhQuery) PdhCloseQuery(pdhQuery);
    CoUninitialize();
}

std::vector<StartupItem> EnumerateStartupItems() {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::vector<StartupItem> out;
    PCWSTR runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    EnumStartupRegistryKey(HKEY_CURRENT_USER, runKey, L"Run", 0,
                           maci18n::Pick(lang, L"Current User (HKCU)", L"Utilisateur actuel (HKCU)", L"\u5f53\u524d\u7528\u6237 (HKCU)"), out);
    EnumStartupRegistryKey(HKEY_LOCAL_MACHINE, runKey, L"Run", KEY_WOW64_64KEY,
                           maci18n::Pick(lang, L"All Users (HKLM)", L"Tous les utilisateurs (HKLM)", L"\u6240\u6709\u7528\u6237 (HKLM)"), out);
    EnumStartupRegistryKey(HKEY_LOCAL_MACHINE, runKey, L"Run32", KEY_WOW64_32KEY,
                           maci18n::Pick(lang, L"All Users 32-bit", L"Tous les utilisateurs 32 bits", L"\u6240\u6709\u7528\u6237 32\u4f4d"), out);
    EnumStartupDir(FOLDERID_Startup, HKEY_CURRENT_USER,
                   maci18n::Pick(lang, L"User Startup Folder", L"Dossier D\u00e9marrage utilisateur", L"\u7528\u6237\u542f\u52a8\u6587\u4ef6\u5939"), out);
    EnumStartupDir(FOLDERID_CommonStartup, HKEY_LOCAL_MACHINE,
                   maci18n::Pick(lang, L"Common Startup Folder", L"Dossier D\u00e9marrage commun", L"\u516c\u5171\u542f\u52a8\u6587\u4ef6\u5939"), out);
    return out;
}

bool SetStartupItemEnabled(const StartupItem& item, bool enable, DWORD* lastErrOut) {
    if (lastErrOut) *lastErrOut = ERROR_SUCCESS;
    std::wstring path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";
    path += item.approvedSubkey;
    HKEY hKey = nullptr;
    LONG rc = RegCreateKeyExW(item.regRoot, path.c_str(), 0, nullptr, 0,
                              KEY_WRITE | item.samFlags, nullptr, &hKey, nullptr);
    if (rc != ERROR_SUCCESS) {
        if (lastErrOut) *lastErrOut = static_cast<DWORD>(rc);
        return false;
    }
    BYTE buf[12]{};
    buf[0] = enable ? 0x02 : 0x03;
    rc = RegSetValueExW(hKey, item.name.c_str(), 0, REG_BINARY, buf, sizeof(buf));
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS) {
        if (lastErrOut) *lastErrOut = static_cast<DWORD>(rc);
        return false;
    }
    return true;
}

bool TerminateProcessByPid(uint32_t pid, DWORD* errOut) {
    if (errOut) *errOut = ERROR_SUCCESS;
    if (pid <= 4) {
        if (errOut) *errOut = ERROR_ACCESS_DENIED;
        return false;
    }
    HANDLE hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!hProc) {
        if (errOut) *errOut = GetLastError();
        return false;
    }
    BOOL ok = TerminateProcess(hProc, 1);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(hProc);
    if (errOut) *errOut = err;
    return ok != FALSE;
}

bool TerminateProcessTree(uint32_t rootPid, const std::vector<ProcessRow>& rows, DWORD* errOut) {
    std::vector<uint32_t> stack{rootPid};
    std::set<uint32_t> targets;
    while (!stack.empty()) {
        uint32_t cur = stack.back();
        stack.pop_back();
        if (!targets.insert(cur).second) continue;
        for (const auto& r : rows) {
            if (r.parentPid == cur && r.pid != 0) {
                stack.push_back(r.pid);
            }
        }
    }
    bool allOk = true;
    DWORD lastErr = ERROR_SUCCESS;
    for (uint32_t pid : targets) {
        DWORD e = ERROR_SUCCESS;
        if (!TerminateProcessByPid(pid, &e)) {
            allOk = false;
            lastErr = e;
        }
    }
    if (errOut) *errOut = lastErr;
    return allOk;
}

bool SetProcessEfficiencyMode(uint32_t pid, bool enable, DWORD* errOut) {
    if (errOut) *errOut = ERROR_SUCCESS;
    if (pid <= 4) {
        if (errOut) *errOut = ERROR_ACCESS_DENIED;
        return false;
    }
    HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!hProc) {
        if (errOut) *errOut = GetLastError();
        return false;
    }
    LocalPowerThrottlingState pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pts.StateMask = enable ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    BOOL ok1 = SetProcessInformation(hProc, ProcessPowerThrottling, &pts, sizeof(pts));
    BOOL ok2 = SetPriorityClass(hProc, enable ? IDLE_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    DWORD err = (ok1 || ok2) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(hProc);
    if (errOut) *errOut = err;
    return (ok1 || ok2) != FALSE;
}

bool SetProcessPriorityByPid(uint32_t pid, DWORD priorityClass, DWORD* errOut) {
    if (errOut) *errOut = ERROR_SUCCESS;
    if (pid <= 4) {
        if (errOut) *errOut = ERROR_ACCESS_DENIED;
        return false;
    }
    HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!hProc) {
        if (errOut) *errOut = GetLastError();
        return false;
    }
    BOOL ok = SetPriorityClass(hProc, priorityClass);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(hProc);
    if (errOut) *errOut = err;
    return ok != FALSE;
}

bool GetProcessAffinityByPid(uint32_t pid, DWORD_PTR& procMaskOut, DWORD_PTR& sysMaskOut) {
    procMaskOut = 0;
    sysMaskOut = 0;
    if (pid <= 4) return false;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    BOOL ok = GetProcessAffinityMask(hProc, &procMaskOut, &sysMaskOut);
    CloseHandle(hProc);
    return ok != FALSE;
}

bool SetProcessAffinityByPid(uint32_t pid, DWORD_PTR mask, DWORD* errOut) {
    if (errOut) *errOut = ERROR_SUCCESS;
    if (pid <= 4 || mask == 0) {
        if (errOut) *errOut = ERROR_INVALID_PARAMETER;
        return false;
    }
    HANDLE hProc = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid);
    if (!hProc) {
        if (errOut) *errOut = GetLastError();
        return false;
    }
    BOOL ok = SetProcessAffinityMask(hProc, mask);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(hProc);
    if (errOut) *errOut = err;
    return ok != FALSE;
}

bool RestartProcessAsAdmin(const std::wstring& exePath) {
    if (exePath.empty()) return false;
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.lpVerb = L"runas";
    sei.lpFile = exePath.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

void OpenProcessFileLocation(const std::wstring& exePath) {
    if (exePath.empty()) return;
    std::wstring finder = ResolveSiblingExe(L"MacFinder.exe");
    std::wstring args = L"/select,\"" + exePath + L"\"";
    if (!finder.empty()) {
        ShellExecuteW(nullptr, L"open", finder.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void ShowFilePropertiesDialog(HWND owner, const std::wstring& exePath) {
    if (exePath.empty()) return;
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = owner;
    sei.lpVerb = L"properties";
    sei.lpFile = exePath.c_str();
    sei.nShow = SW_SHOW;
    ShellExecuteExW(&sei);
}

}  // namespace monitor
