#pragma once

#include "snip_capture.h"
#include "snip_recorder.h"
#include "../mac_gradient_theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace macsnip {

UINT GetSnipActivateMessage();

class SnipController {
public:
    explicit SnipController(HINSTANCE hInst);
    ~SnipController();

    SnipController(const SnipController&) = delete;
    SnipController& operator=(const SnipController&) = delete;

    // Captures the virtual screen, opens the selection overlay & toolbar, and runs the message loop.
    int Run();

private:
    enum class Phase : int {
        Selecting = 0,
        ConfirmVideo = 1,
        Recording = 2,
        Toast = 3,
    };

    enum class DragKind : int {
        None = 0,
        NewRect = 1,
        MoveRect = 2,
        ResizeN = 3,
        ResizeS = 4,
        ResizeW = 5,
        ResizeE = 6,
        ResizeNW = 7,
        ResizeNE = 8,
        ResizeSW = 9,
        ResizeSE = 10,
    };

    struct ButtonHit {
        int id = 0;
        D2D1_RECT_F rc{};
    };

    struct MonitorInfoEntry {
        HMONITOR hmon = nullptr;
        RECT bounds{};
        float dpiScale = 1.0f;
    };

    // Core setup & lifecycle
    bool EnsureFactories();
    void RegisterWindowClasses();
    void RefreshMonitors();
    MonitorInfoEntry MonitorForPoint(POINT pt) const;
    void ReloadTheme();
    void ApplyThemeToWindow(HWND hwnd, bool isGlass);
    void QuitCleanly(int code = 0);

    // Window creation / destruction
    bool CreateOverlayWindow();
    bool CreateToolbarWindow();
    void PositionToolbar(bool keepCustomPos = false);
    void CloseSelectionWindows();
    bool CreateRecordingWindows(const RECT& cropRect, HMONITOR mon);
    void UpdateRecordingFrame(const RECT& cropRect, bool paused);
    void CloseRecordingWindows();
    bool ShowToastWindow(bool isVideo, const std::wstring& filePath,
                         int width, int height, uint64_t durationMs, int fps,
                         bool hwAccel, const CapturedBitmap* previewBmp);
    void CloseToastWindow();

    // Actions
    void SetMode(CaptureMode mode);
    void SetShape(CaptureShape shape);
    void SetFps(int fps);
    void ToggleAudio();
    void ToggleMic();
    void ShowMicDeviceMenu();
    void ToggleCursor();
    void HandleCaptureSelection(const RECT& screenRect, HWND winHwnd, HMONITOR mon);
    void CommitScreenshot(const RECT& screenRect);
    void BeginVideoRecording();
    void StopVideoRecording(bool discard);
    void TogglePauseRecording();
    void OnActivateMessage();
    void DoToastSaveAs();

    // Rendering
    bool EnsureRenderTarget(HWND hwnd, Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget>& rt,
                            bool premultipliedAlpha);
    void RenderOverlay();
    void RenderToolbar();
    void RenderRecBar();
    void RenderToast();

    // Hit-testing helpers
    int HitTestOverlayConfirmBar(float x, float y) const;
    DragKind HitTestSelectionHandles(POINT screenPt) const;
    const WindowTargetInfo* FindWindowAt(POINT screenPt) const;
    const MonitorInfoEntry* FindMonitorAt(POINT screenPt) const;
    int HitTestButtons(const std::vector<ButtonHit>& btns, float x, float y) const;
    void ComputeConfirmBarLayout(const RECT& selScreen, D2D1_RECT_F& outBar,
                                 D2D1_RECT_F& outStartBtn, D2D1_RECT_F& outCancelBtn) const;
    HCURSOR CursorForDrag(DragKind kind) const;

    // Window procs
    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ToolbarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK RecBarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ToastWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HINSTANCE m_hInst = nullptr;
    Phase m_phase = Phase::Selecting;
    SnipSettings m_settings{};
    macui::GradientTheme m_theme{};
    UINT m_themeMsg = 0;
    UINT m_activateMsg = 0;
    UINT m_langMsg = 0;

    // Virtual screen snapshot
    CapturedBitmap m_snapshot{};
    std::vector<MonitorInfoEntry> m_monitors;
    std::vector<WindowTargetInfo> m_windows;
    HMONITOR m_activeMonitor = nullptr;
    float m_uiDpiScale = 1.0f;

    // Selection state (all in virtual-screen coordinates)
    RECT m_selRect{};
    HWND m_selWindow = nullptr;
    HMONITOR m_selMonitor = nullptr;
    RECT m_hoverRect{};
    HWND m_hoverWindow = nullptr;
    std::wstring m_hoverTitle;
    HMONITOR m_hoverMonitor = nullptr;
    bool m_hasHover = false;

    DragKind m_dragKind = DragKind::None;
    POINT m_dragStart{};
    RECT m_dragOrigRect{};
    int m_overlayHoverBtn = 0;

    // Toolbar state
    HWND m_overlayHwnd = nullptr;
    HWND m_toolbarHwnd = nullptr;
    std::vector<ButtonHit> m_toolbarBtns;
    int m_toolbarHoverBtn = 0;
    bool m_toolbarDragging = false;
    POINT m_toolbarDragOff{};
    bool m_toolbarCustomPos = false;
    POINT m_toolbarPos{};

    // Recording state
    SnipRecorder m_recorder;
    std::wstring m_activeVideoPath;
    CaptureShape m_recShape = CaptureShape::Region;
    RECT m_recCropRect{};
    HMONITOR m_recMonitor = nullptr;
    HWND m_recFrameHwnd = nullptr;
    HWND m_recBarHwnd = nullptr;
    std::vector<ButtonHit> m_recBarBtns;
    int m_recBarHoverBtn = 0;
    bool m_recBarDragging = false;
    POINT m_recBarDragOff{};
    bool m_recPulseOn = true;

    // Toast state
    HWND m_toastHwnd = nullptr;
    std::vector<ButtonHit> m_toastBtns;
    int m_toastHoverBtn = 0;
    bool m_toastHovered = false;
    int m_toastTicksLeft = 0;
    bool m_toastIsVideo = false;
    std::wstring m_toastFilePath;
    std::wstring m_toastSubtitle;
    std::wstring m_toastTitle;
    CapturedBitmap m_toastPreview{};
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_toastD2dThumb;
    std::wstring m_toastCopiedFlash;
    int m_toastCopiedTicks = 0;

    // Direct2D / DirectWrite shared resources
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtUi;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtUiBold;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtMono;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtIcon;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtIconSmall;

    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_overlayRt;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_overlayBmp;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_toolbarRt;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_recBarRt;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_toastRt;
};

}  // namespace macsnip
