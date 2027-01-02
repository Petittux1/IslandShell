#pragma once

#include <windows.h>

#include "hyper_glass.h"
#include "mac_gradient_theme.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ID2D1Bitmap;
struct IWICBitmapSource;

class StandaloneDock {
   public:
    StandaloneDock();
    ~StandaloneDock();

    bool Start();
    void Stop();
    void ReloadSettings();
    void OnDisplayChange();
    void OnStartKeyPressed();
    bool GetIconScreenRectForHwnd(HWND target, RECT* outRect) const;
    HWND Window() const { return m_hwnd; }
    void SetShellMode(bool shellMode) { m_shellMode = shellMode; }
    bool UserQuit() const { return m_userQuit; }  // Quit picked in the Dock menu

   private:
    struct DockPin {
        std::wstring name;
        std::wstring target;
        std::wstring args;
        std::wstring iconPath;
        int iconIndex = 0;
        std::wstring matchExe;
    };

    struct DockItem {
        std::wstring key;
        std::wstring name;
        std::wstring target;
        std::wstring args;
        std::wstring iconPath;
        int iconIndex = 0;
        std::wstring matchExe;
        std::wstring aumid;
        bool isStartButton = false;
        bool isSystemShortcut = false;
        bool isRecycleBin = false;
        bool isPinned = false;
        bool isActive = false;
        std::vector<HWND> windows;
        size_t cycleIndex = 0;
        double bounceStart = -1.0;
        float currentScale = 1.0f;
        float targetScale = 1.0f;
        float centerX = 0.0f;
        float drawSize = 44.0f;
        float slideOffsetX = 0.0f;
    };

    struct Settings {
        int iconSize = 44;
        int baseIconSize = 44;
        int iconGap = 10;
        int bottomGap = 2;
        int cornerRadius = 22;
        bool background = true;
        float backgroundOpacity = 0.50f;
        bool dotIndicator = true;
        bool separator = true;
        float magnification = 1.25f;
        float magnificationRange = 150.0f;
        bool bounceOnLaunch = true;
        bool replaceStartButton = true;
        bool autoHide = true;
        int hideDelayMs = 400;
        int showDurationMs = 260;
        int hideDurationMs = 220;
        bool fullscreenGuard = true;
        bool hideOverBorderlessFullscreen = true;
        bool locked = false;
        bool squircleIcons = true;
        bool macosIconPack = false;
        int iconTheme = 0;  // 0 = Auto, 1 = Dark, 2 = Light
        bool showFinder = true;
        bool showTaskManager = false;
        bool showRecycleBin = false;
        bool showTerminal = false;
        bool showOverMaximized = false;
        int backdropMode = 0;  // 0 = Liquid Glass, 1 = HyperGlass, 2 = UltraGlass
    };

    void LoadSettings();
    void LoadOrImportPins();
    void SavePins();
    bool HealPin(DockPin& pin);
    void RefreshWindows();
    void RebuildItems();
    void ResizeWindowEnvelope();
    void LayoutItemsInWindow();
    void UpdateGeometryAndRender(bool forceResize);
    void RefreshDxgiOutput();
    void VSyncLoop();
    void StartAnimTimer();
    void StopAnimTimer();
    void StepAnimation();
    void Render();
    void RenderTooltip();
    void HideTooltip();
    void ShowWinPreview(int itemIdx);
    void HideWinPreview();
    void PaintWinPreview(HDC targetDc = nullptr);
    void UpdatePreviewThumbOpacities();
    void ActivateDockWindow(HWND target);
    bool IsCursorInPreviewOrBridge() const;

    bool InitDeviceResources();
    void DiscardDeviceResources();
    bool EnsureSwapChain(int width, int height);

    ID2D1Bitmap* GetItemBitmap(const DockItem& item);
    HICON ExtractItemHicon(const DockItem& item, int pxSize, bool* outIsFallback = nullptr);
    ID2D1Bitmap* CreateBitmapFromWicSource(IWICBitmapSource* source);
    ID2D1Bitmap* CreateBitmapFromHicon(HICON hIcon);
    ID2D1Bitmap* CreateBitmapFromHbitmap(HBITMAP hBmp);
    HBITMAP ExtractUwpHbitmap(const std::wstring& aumid, int pxSize);
    std::wstring GetUwpDisplayName(const std::wstring& aumid);

    HMONITOR TargetMonitor() const;
    void ApplyMonitorIconSize(HMONITOR mon);
    void ApplyMonitorFrameRate(HMONITOR mon);
    bool IsFullscreenOnMonitor(HMONITOR mon, bool ignoreMaximized = false) const;
    void SyncTriggerVisibility();
    void HideDockImmediatelyForFullscreen();
    void PollFullscreen();
    void UpdateFullscreenPoll();
    void PublishPins();
    void MergeImportedPins();
    void UpdateTriggerWindow();
    void ShowDock(bool bypassFullscreen = false);
    void ScheduleHide();

    void OnMouseMove(int x, int y);
    void OnMouseLeave();
    void OnLButtonDown(int x, int y);
    void OnLButtonUp(int x, int y);
    void CancelDrag(bool restoreLayout);
    void UpdateDragPosition(int x);
    void CommitDragOrder();
    void OnClick(int x, int y, bool middleButton);
    void OnRightClick(int x, int y);
    int HitTestItem(int x, int y) const;
    void LaunchTarget(const std::wstring& target, const std::wstring& args, int itemIdx, bool asAdmin = false);

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TriggerWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TooltipWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PreviewWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild,
                                      DWORD dwEventThread, DWORD dwmsEventTime);

    HWND m_hwnd = nullptr;
    hyperglass::HyperGlassHost m_hyperGlass;
    macui::GradientTheme m_hgTheme{};
    D2D1_RECT_F m_lastHgPillPx{};
    std::vector<HWND> m_triggerHwnds;
    HWND m_tooltipHwnd = nullptr;
    HWND m_previewHwnd = nullptr;
    bool m_previewVisible = false;
    bool m_previewMouseInside = false;
    bool m_previewTracking = false;
    std::wstring m_previewKey;
    int m_previewPendingIdx = -1;
    int m_previewHoverCard = -1;
    int m_previewHoverClose = -1;
    RECT m_previewRectPx{};
    RECT m_previewBridgeRectPx{};
    HMONITOR m_monitor = nullptr;
    float m_dpiScale = 1.0f;

    Settings m_cfg{};
    std::vector<DockPin> m_pins;
    std::vector<std::wstring> m_runningOrder;
    std::vector<DockItem> m_items;

    // Animation & hover state
    std::atomic<bool> m_animating{false};
    std::atomic<int> m_targetFps{60};
    std::atomic<bool> m_vsyncStop{false};
    std::atomic<bool> m_framePending{false};
    std::thread m_vsyncThread;
    HANDLE m_animWakeEvent = nullptr;
    bool m_dirtyLayout = true;
    bool m_dockVisible = true;
    bool m_dockTargetVisible = true;
    bool m_mouseInside = false;
    bool m_trackingMouse = false;
    bool m_menuOpen = false;
    bool m_shellMode = false;
    bool m_userQuit = false;
    int m_hoverIdx = -1;
    int m_tooltipIdx = -1;
    float m_mouseX = -10000.0f;
    float m_showT = 1.0f;
    double m_lastTick = 0.0;
    double m_startSummonUntil = 0.0;
    int m_winWidth = 0;
    int m_winHeight = 0;
    int m_winX = 0;
    int m_winY = 0;
    int m_baseWidth = 0;
    int m_baseHeight = 0;
    float m_pillLeft = 0.0f;
    float m_pillTop = 0.0f;
    float m_pillRight = 0.0f;
    float m_pillBottom = 0.0f;

    // Drag-and-drop reordering state
    bool m_lbuttonDown = false;
    bool m_dragging = false;
    int m_dragItemIdx = -1;
    std::wstring m_dragKey;
    bool m_dragWasPinned = false;
    int m_dragPressX = 0;
    int m_dragPressY = 0;
    float m_dragCursorDipX = 0.0f;
    float m_dragGrabOffsetX = 0.0f;

    // WinEvent hooks
    HWINEVENTHOOK m_hookObj = nullptr;
    HWINEVENTHOOK m_hookFg = nullptr;
    HWINEVENTHOOK m_hookMin = nullptr;

    // Direct3D / DXGI / Direct2D / DirectComposition / DWrite / WIC
    mutable std::mutex m_itemsMutex;
    struct ComResources;
    std::unique_ptr<ComResources> m_gfx;
};
