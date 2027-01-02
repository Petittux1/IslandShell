#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct AnimHookSharedState;

enum class OpenAnimStyle : int {
    Off = 0,
    PopFromDock = 1,
    GenieFromDock = 2,
    SpringScale = 3,
    KdeGlide3D = 4,
    SheetDrop3D = 5,
    LiquidBloom = 6,
};

enum class MinAnimStyle : int {
    Off = 0,
    SpringScale = 1,
    DockSpring = 2,
    Genie = 3,
    KdeGlide3D = 4,
    OrigamiFold = 5,
};

enum class CloseAnimStyle : int {
    Off = 0,
    Disintegration = 1,
    ThanosDust = 2,
    GlassShatter = 3,
    RetroTvOff = 4,
    SpringFade = 5,
    FireBurn = 6,
    KdeGlide3D = 7,
};

class WindowAnimator {
   public:
    WindowAnimator() = default;
    ~WindowAnimator();

    WindowAnimator(const WindowAnimator&) = delete;
    WindowAnimator& operator=(const WindowAnimator&) = delete;

    void Start(bool shellMode);
    void Stop();
    void ReloadSettings();

    // Provides the screen-space rect of the Dock icon representing hwnd.
    void SetDockIconProvider(std::function<bool(HWND, RECT*)> fn);

    // Explicit triggers for zero-latency, race-free transitions.
    void NotifyDockMinimize(HWND hWnd);
    void NotifyDockRestore(HWND hWnd);
    void NotifySwitch(HWND hWnd);
    void NotifyClose(HWND hWnd);
    void CaptureCloseCandidateAsync(HWND hWnd);

   private:
    struct Snapshot {
        HWND hwnd = nullptr;
        RECT rect{};
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bgra;
        ULONGLONG capturedTick = 0;
    };

    struct HiddenWindowState {
        LONG_PTR origEx = 0;
        bool wasLayered = false;
        COLORREF origKey = 0;
        BYTE origAlpha = 255;
        DWORD origFlags = 0;
    };

    struct CloseReadySignal;

    void InstallHooks();
    void RemoveHooks();
    void HookThreadMain();
    void StartCwpHookOnThread();
    void StopCwpHookOnThread();
    void UpdateSharedHookFlags();
    void OnHookOpen(HWND hWnd);
    LRESULT OnHookClosePrep(HWND hWnd);
    void SweepStalePreHidden();
    void SuppressSystemAnimations(bool suppress);
    bool HideWindowForAnim(HWND hWnd);
    void RestoreWindowAfterAnim(HWND hWnd);
    void RestoreAllHiddenWindows();
    bool EnsureStillCloaked(HWND hWnd);
    void SchedulePendingUncloak(HWND hWnd);
    void ProcessPendingUncloaks();
    void UncloakOrphanedWindows();
    bool WasOriginallyLayered(HWND hWnd) const;

    bool IsEligibleWindow(HWND hWnd, bool allowIconic = false) const;
    bool GetTargetIconRect(HWND hWnd, const RECT& winRect, RECT* outRect,
                           bool allowCursorTrayFallback = false) const;
    int OpenDurationMs() const;
    int MinDurationMs() const;
    int CloseDurationMs() const;
    int TargetFps() const;
    int EffectiveFpsForMonitor(HMONITOR mon) const;
    OpenAnimStyle CurrentOpenStyle() const;
    MinAnimStyle CurrentMinStyle() const;
    CloseAnimStyle CurrentCloseStyle() const;

    bool TryBeginAnim(HWND hWnd);
    void EndAnim(HWND hWnd);
    void PrewarmGpuAsync();
    void ReleaseGpuIfIdle();

    bool CaptureWindowBgra(HWND hWnd, Snapshot& outSnap, bool allowFallbackBitBlt);
    bool CaptureScreenRectBgra(HWND hWnd, const RECT& extRc, Snapshot& outSnap);
    bool CaptureCompositedGlass(HWND hWnd, const RECT& extRc, Snapshot& outSnap);
    void StoreCloseSnapshot(Snapshot&& snap);
    bool TakeCloseSnapshot(HWND hWnd, Snapshot& outSnap, bool requireFreshIfNoLiveRect);
    bool PeekCloseSnapshot(HWND hWnd, Snapshot& outSnap);
    void ClearCloseSnapshots();

    void SpawnGpuRectAnim(HWND hWnd, int kind, const RECT& targetRect, int durationMs,
                          Snapshot* preCaptured = nullptr, bool minimizeAfterBegin = false);
    void SpawnGenieAnim(HWND hWnd, bool minimize, const RECT& iconRect, int durationMs,
                        Snapshot* preCaptured = nullptr, bool isOpenLaunch = false,
                        bool minimizeAfterBegin = false);
    void SpawnFoldAnim(HWND hWnd, bool minimize, const RECT& iconRect, int durationMs,
                       Snapshot* preCaptured = nullptr, bool minimizeAfterBegin = false);
    void SpawnCloseGpuAnim(Snapshot&& snap, CloseAnimStyle style, int durationMs,
                           std::shared_ptr<CloseReadySignal> ready = nullptr);

    static LRESULT CALLBACK IpcWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild,
                                      DWORD dwEventThread, DWORD dwmsEventTime);

    std::atomic<bool> m_started{false};
    std::atomic<bool> m_shellMode{false};
    std::atomic<bool> m_enabled{false};
    std::atomic<int> m_openStyle{static_cast<int>(OpenAnimStyle::PopFromDock)};
    std::atomic<int> m_minStyle{static_cast<int>(MinAnimStyle::Genie)};
    std::atomic<int> m_closeStyle{static_cast<int>(CloseAnimStyle::Disintegration)};
    std::atomic<bool> m_switchAnim{true};
    std::atomic<int> m_openDurationMs{260};
    std::atomic<int> m_minDurationMs{260};
    std::atomic<int> m_closeDurationMs{260};
    std::atomic<int> m_targetFps{60};
    std::atomic<int> m_activeThreads{0};

    HWINEVENTHOOK m_hookObj = nullptr;
    HWINEVENTHOOK m_hookSys = nullptr;
    std::thread m_hookThread;
    std::atomic<DWORD> m_hookThreadId{0};
    std::atomic<bool> m_hookRunning{false};
    UINT_PTR m_watchdogTimerId = 0;

    // Optional signed WH_CALLWNDPROC helper DLL (ONLY loaded when m_enabled == true)
    HANDLE m_hookMap = nullptr;
    AnimHookSharedState* m_hookState = nullptr;
    HMODULE m_hookDll = nullptr;
    std::atomic<HHOOK> m_cwpHook{nullptr};
    HWND m_ipcHwnd = nullptr;
    UINT m_msgCloak = 0;
    UINT m_msgUncloak = 0;

    std::mutex m_cloakedMutex;
    std::unordered_set<HWND> m_hookCloakedHwnds;
    std::unordered_map<HWND, ULONGLONG> m_pendingUncloaks;
    UINT_PTR m_uncloakTimerId = 0;

    std::mutex m_recentCloseMutex;
    std::unordered_map<HWND, ULONGLONG> m_recentHookCloses;

    mutable std::mutex m_dockCbMutex;
    std::function<bool(HWND, RECT*)> m_dockIconProvider;

    std::mutex m_activeMutex;
    std::unordered_set<HWND> m_activeHwnds;

    std::mutex m_preHideMutex;
    std::unordered_map<HWND, ULONGLONG> m_preHiddenCreate;

    mutable std::mutex m_hiddenMutex;
    std::unordered_map<HWND, HiddenWindowState> m_hiddenWindows;

    std::mutex m_closeMutex;
    std::deque<Snapshot> m_closeCacheList;
    std::atomic<bool> m_capturingClose{false};

    std::mutex m_seenMutex;
    std::unordered_set<HWND> m_seenOpenHwnds;

    bool m_savedSysAnim = false;
    int m_origMinAnimate = 1;
};

WindowAnimator& GlobalWindowAnimator();
bool ForceActivateWindow(HWND target);
