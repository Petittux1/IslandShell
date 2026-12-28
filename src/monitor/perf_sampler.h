#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace monitor {

inline constexpr int kHistoryLen = 60;
inline constexpr UINT WM_APP_SNAPSHOT_READY = WM_APP + 410;

struct ProcessRow {
    uint32_t pid = 0;
    uint32_t parentPid = 0;
    std::wstring name;
    std::wstring exePath;
    double cpuPercent = 0.0;
    uint64_t workingSetPrivateBytes = 0;
    double gpuPercent = 0.0;
    double diskBytesPerSec = 0.0;
    uint32_t threadCount = 0;
    uint32_t handleCount = 0;
    int iconIndex = -1;
    bool isSuspended = false;
    DWORD priorityClass = NORMAL_PRIORITY_CLASS;
    bool efficiencyMode = false;
    bool isQuietListed = false;
};

struct GpuAdapterSnapshot {
    std::wstring name;
    std::wstring shortName;
    LUID luid{};
    double utilTotal = 0.0;
    double util3D = 0.0;
    double utilCopy = 0.0;
    double utilVideo = 0.0;
    uint64_t vramUsedBytes = 0;
    uint64_t vramTotalBytes = 0;
    uint64_t sharedUsedBytes = 0;
    uint64_t sharedTotalBytes = 0;
    std::array<float, kHistoryLen> history{};
};

struct SystemSnapshot {
    // CPU
    std::wstring cpuName;
    uint32_t logicalCores = 0;
    uint32_t baseMhz = 0;
    double cpuTotalPercent = 0.0;
    std::vector<float> corePercents;
    std::vector<uint8_t> coreClasses;  // 0=uniform, 1=P-Core, 2=E-Core, 3=LP-E Core
    bool isHybridCpu = false;
    uint32_t quietActiveCount = 0;
    std::array<float, kHistoryLen> cpuHistory{};
    uint32_t processCount = 0;
    uint32_t threadCount = 0;
    uint32_t handleCount = 0;
    uint64_t uptimeSeconds = 0;

    // Memory
    uint64_t ramTotalBytes = 0;
    uint64_t ramUsedBytes = 0;
    uint64_t ramAvailBytes = 0;
    uint64_t ramCommitBytes = 0;
    uint64_t ramCommitLimitBytes = 0;
    uint64_t ramCachedBytes = 0;
    uint64_t ramPagedPoolBytes = 0;
    uint64_t ramNonPagedPoolBytes = 0;
    double ramPercent = 0.0;
    std::array<float, kHistoryLen> ramHistory{};

    // GPUs
    std::vector<GpuAdapterSnapshot> gpus;

    // Disk
    double diskActivePercent = 0.0;
    double diskReadBps = 0.0;
    double diskWriteBps = 0.0;
    std::array<float, kHistoryLen> diskHistory{};
    std::array<float, kHistoryLen> diskReadHistory{};
    std::array<float, kHistoryLen> diskWriteHistory{};

    // Network
    std::wstring netAdapterName;
    uint64_t netLinkMbps = 0;
    double netRecvBps = 0.0;
    double netSendBps = 0.0;
    std::array<float, kHistoryLen> netRecvHistory{};
    std::array<float, kHistoryLen> netSendHistory{};

    // Processes
    std::vector<ProcessRow> processes;
};

struct StartupItem {
    std::wstring name;
    std::wstring command;
    std::wstring exePath;
    std::wstring scopeLabel;  // e.g. HKCU / HKLM / 启动文件夹
    bool enabled = true;

    bool isRegistry = true;
    HKEY regRoot = nullptr;
    std::wstring runSubkey;
    std::wstring approvedSubkey;
    DWORD samFlags = 0;
    std::wstring folderFilePath;
};

class PerfSampler {
public:
    PerfSampler();
    ~PerfSampler();

    PerfSampler(const PerfSampler&) = delete;
    PerfSampler& operator=(const PerfSampler&) = delete;

    void Start(HWND notifyWnd);
    void Stop();
    void SetMinimized(bool minimized);

    void SetQuietBackgroundEnabled(bool enabled);
    bool IsQuietBackgroundEnabled() const { return m_quietEnabled.load(std::memory_order_acquire); }
    bool IsProcessQuietListed(const std::wstring& exeName) const;
    bool ToggleProcessQuietListed(const std::wstring& exeName);
    void RequestImmediateRefresh();

    std::shared_ptr<const SystemSnapshot> Latest() const;

private:
    void WorkerLoop();
    void LoadQuietSettings();
    void SaveQuietEnabled(bool enabled);
    void SaveQuietListLocked() const;
    void RestoreAllQuietPids();

    HWND m_notifyWnd = nullptr;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_minimized{false};
    std::atomic<bool> m_quietEnabled{false};
    std::atomic<bool> m_forceMetaRefresh{true};
    mutable std::mutex m_quietMu;
    std::vector<std::wstring> m_quietNames;       // lowercase exe names
    std::vector<uint32_t> m_quietAppliedPids;     // PIDs currently throttled by Quiet mode
    std::mutex m_cvMu;
    std::condition_variable m_cv;
    std::thread m_thread;

    mutable std::mutex m_snapMu;
    std::shared_ptr<const SystemSnapshot> m_latest;
};

std::vector<StartupItem> EnumerateStartupItems();
bool SetStartupItemEnabled(const StartupItem& item, bool enable, DWORD* lastErrOut = nullptr);

bool TerminateProcessByPid(uint32_t pid, DWORD* errOut = nullptr);
bool TerminateProcessTree(uint32_t rootPid, const std::vector<ProcessRow>& rows, DWORD* errOut = nullptr);
bool SetProcessEfficiencyMode(uint32_t pid, bool enable, DWORD* errOut = nullptr);
bool SetProcessPriorityByPid(uint32_t pid, DWORD priorityClass, DWORD* errOut = nullptr);
bool GetProcessAffinityByPid(uint32_t pid, DWORD_PTR& procMaskOut, DWORD_PTR& sysMaskOut);
bool SetProcessAffinityByPid(uint32_t pid, DWORD_PTR mask, DWORD* errOut = nullptr);
bool RestartProcessAsAdmin(const std::wstring& exePath);
void OpenProcessFileLocation(const std::wstring& exePath);
void ShowFilePropertiesDialog(HWND owner, const std::wstring& exePath);

}  // namespace monitor
