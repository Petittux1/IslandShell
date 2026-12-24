#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>

class VolumeOsd {
   public:
    VolumeOsd() = default;
    ~VolumeOsd();

    VolumeOsd(const VolumeOsd&) = delete;
    VolumeOsd& operator=(const VolumeOsd&) = delete;

    void Show(float volumeScalar, bool muted, const std::wstring& deviceName,
              bool hasDb = false, float volumeDb = 0.0f);
    void Shutdown();

   private:
    enum class Phase {
        Hidden,
        Showing,
        Holding,
        Hiding,
    };

    bool EnsureWindow();
    bool EnsureRenderResources(int pxW, int pxH);
    void ReleaseSurface();
    void ReleaseResources();
    void UpdatePositionAndSize();
    void StartAnimTimer();
    void StopAnimTimer();
    void RestartHideTimer();
    void OnAnimTick();
    void Render();
    void DrawSpeakerIcon(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* brush,
                         float cx, float cy, float size, int waveCount,
                         bool slashed, float baseAlpha);

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static double QpcSeconds();

    HWND m_hwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    HDC m_memDc = nullptr;
    HBITMAP m_dib = nullptr;
    HBITMAP m_oldBmp = nullptr;
    int m_surfW = 0;
    int m_surfH = 0;
    int m_posX = 0;
    int m_posY = 0;
    float m_dpiScale = 1.0f;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwriteFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_rt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtPct;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> m_ellipsis;

    Phase m_phase = Phase::Hidden;
    bool m_animRunning = false;
    UINT m_animIntervalMs = 16;
    bool m_muted = false;
    bool m_hasDb = false;
    float m_targetVol = 0.0f;
    float m_displayVol = 0.0f;
    float m_targetDb = 0.0f;
    float m_displayDb = 0.0f;
    float m_opacity = 0.0f;
    float m_offsetY = 0.0f;
    float m_phaseStartOpacity = 0.0f;
    float m_phaseStartOffsetY = 0.0f;
    double m_phaseStartTime = 0.0;
    double m_lastTickTime = 0.0;
    std::wstring m_deviceName;
};
