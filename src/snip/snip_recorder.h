#pragma once

#include "snip_capture.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace macsnip {

struct AudioInputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

std::vector<AudioInputDevice> EnumAudioInputDevices();

struct RecordingConfig {
    CaptureShape shape = CaptureShape::Region;
    RECT regionScreenRect{};
    HWND targetWindow = nullptr;
    HMONITOR targetMonitor = nullptr;
    int fps = 60;  // 30, 50, 60, or 120
    bool audioEnabled = true;
    bool micEnabled = false;
    std::wstring micDeviceId;
    bool showCursor = true;
    bool forceCpuPath = false;
    std::wstring outputPath;
};

struct RecordingStats {
    bool active = false;
    bool paused = false;
    bool hwAccelerated = false;
    bool audioActive = false;
    bool micActive = false;
    uint64_t elapsedMs = 0;
    uint64_t encodedFrames = 0;
    uint64_t wgcFramesReceived = 0;
    uint64_t writeErrors = 0;
    uint64_t bltErrors = 0;
    uint64_t audioPackets = 0;
    uint32_t bgraHashChanges = 0;
    HRESULT devRemovedHr = S_OK;
    double actualFps = 0.0;
    int outWidth = 0;
    int outHeight = 0;
    std::wstring lastError;
};

class SnipRecorder {
public:
    SnipRecorder();
    ~SnipRecorder();

    SnipRecorder(const SnipRecorder&) = delete;
    SnipRecorder& operator=(const SnipRecorder&) = delete;

    bool Start(const RecordingConfig& cfg, std::wstring& errOut);
    void SetPaused(bool paused);
    bool IsPaused() const { return m_paused.load(std::memory_order_relaxed); }
    bool IsActive() const { return m_active.load(std::memory_order_relaxed); }
    bool Stop(bool discard, RecordingStats* finalStats = nullptr);
    RecordingStats GetStats() const;

private:
    void WorkerMain(RecordingConfig cfg);

    std::atomic<bool> m_stopFlag{false};
    std::atomic<bool> m_discardFlag{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_initDone{false};
    bool m_initOk = false;
    HANDLE m_initEvent = nullptr;
    std::thread m_worker;

    mutable std::mutex m_statsMu;
    RecordingStats m_stats{};
};

}  // namespace macsnip
