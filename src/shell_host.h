#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "alt_tab.h"
#include "audio_interface_ctl.h"
#include "desktop_icons.h"
#include "run_dialog.h"
#include "volume_osd.h"

class ShellHost {
   public:
    ShellHost() = default;
    ~ShellHost();

    bool Start(bool shellMode, bool hideStockTaskbar);
    void LaunchStartupAppsAsync();
    void Stop();
    void SetOnStartKey(std::function<void()> cb) { m_onStartKey = std::move(cb); }

   private:
    void HideStockTaskbars();
    void RestoreStockTaskbars();
    void SaveAndResetWorkAreas();
    void RestoreSavedWorkAreas();
    bool StartShellWindows();
    void CreateTrayProxyWindow();
    void UpdateTrayProxyPosition();
    void BroadcastTaskbarCreated();
    void RegisterShellHotkeys();
    void UnregisterShellHotkeys();
    void LaunchStartupAppsOnce();
    void EnsureInputMethodHostAsync();
    void OpenRunDialog();
    void ToggleDesktop();
    void SnapForegroundWindow(int dir);
    void MinimizeAllWindows();
    void CycleKeyboardLayout(bool backwards);
    void AdjustSystemVolume(int action);
    void HandleVolumeAction(int action, int source);
    void RegisterVolumeInput();
    void UnregisterVolumeInput();
    void HandleRawHidInput(HRAWINPUT hRawInput);
    void SyncWallpaperWindows(bool forceRebuild = false);
    void ScheduleDisplayLayoutSync(bool forceRebuild = true);
    uint64_t ComputeMonitorLayoutSignature() const;
    void DestroyWallpaperWindows();
    void ReleaseWallpaperCache();
    bool EnsureWallpaperLoaded();
    void ReloadWallpaperNow(bool force = false);
    void ScheduleWallpaperReload();
    void StartWallpaperWatcher();
    void StopWallpaperWatcher();
    void PaintWallpaper(HWND hwnd, HDC hdc);

    static LRESULT CALLBACK TrayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK WallpaperWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static void CALLBACK StrayWindowProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                         LONG idObject, LONG idChild,
                                         DWORD dwEventThread, DWORD dwmsEventTime);

    struct WallpaperMonitorLayout {
        HMONITOR monitor = nullptr;
        RECT rect{};
        UINT dpi = 96;
        bool primary = false;
    };

    bool m_shellMode = false;
    bool m_hideTaskbar = false;
    bool m_taskbarBroadcastDone = false;
    std::vector<HWND> m_hiddenTaskbars;
    struct SavedWorkArea {
        HMONITOR monitor = nullptr;
        RECT work{};
    };
    std::vector<SavedWorkArea> m_savedWorkAreas;
    std::vector<HWND> m_desktopMinimized;
    std::unordered_map<HWND, int> m_snapStates;  // 0=None,1=L,2=R,3=TL,4=BL,5=TR,6=BR
    AltTabSwitcher m_altTab;
    AudioInterfaceCtl m_audioIfaceCtl;
    MacRunDialog m_runDialog;
    VolumeOsd m_volumeOsd;
    HWND m_realExplorerTrayWnd = nullptr;
    HWND m_trayWnd = nullptr;
    HWND m_trayNotifyWnd = nullptr;
    std::vector<HWND> m_wallpaperWnds;
    std::vector<WallpaperMonitorLayout> m_monitorLayouts;
    HWND m_primaryWallpaperWnd = nullptr;
    DesktopIcons m_desktopIcons;
    std::function<void()> m_onStartKey;
    HHOOK m_kbHook = nullptr;
    HWINEVENTHOOK m_strayHook = nullptr;
    HANDLE m_startupMutex = nullptr;
    std::wstring m_wpLoadedPath;
    HBITMAP m_wpBitmap = nullptr;
    UINT m_wpWidth = 0;
    UINT m_wpHeight = 0;
    FILETIME m_wpLoadedMtime{};
    ULONGLONG m_wpLoadedSize = 0;
    int m_wpStyle = 10;
    int m_wpTile = 0;
    COLORREF m_wpBgColor = RGB(18, 20, 26);
    bool m_wpSolidOnly = false;
    uint64_t m_wpLayoutSig = 0;
    bool m_pendingForceSync = false;
    UINT m_msgWallpaperChanged = 0;
    UINT m_msgDesktopLimit = 0;
    HANDLE m_wpWatchStopEvent = nullptr;
    std::thread m_wpWatchThread;
    UINT m_msgSendTrayIcons = 0;
    UINT m_msgTaskbarCreated = 0;
    UINT m_msgShellHook = 0;
    bool m_shellHookRegistered = false;
    bool m_rawHidRegistered = false;
    HMODULE m_hidModule = nullptr;
    std::unordered_map<HANDLE, std::vector<BYTE>> m_hidPreparsed;
    std::unordered_map<HANDLE, uint8_t> m_hidPrevMask;
    ULONGLONG m_lastVolTick = 0;
    int m_lastVolAction = -1;
    int m_lastVolSource = 0;
    HWND m_lastPromotedGameHwnd = nullptr;
    HWND m_pendingGameHwnd = nullptr;
    int m_pendingGameRetries = 0;
};
