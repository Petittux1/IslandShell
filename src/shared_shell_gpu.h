#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>

struct SharedShellGpuHandles {
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dCtx;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice;
    uint32_t generation = 0;
};

// Returns ONE process-wide pure Direct2D D3D11/DXGI/D2D1/DirectComposition device
// shared across the Dock main UI thread (wWinMain) and the Island/Panels UI thread
// (g_islandThread) with D2D1_FACTORY_TYPE_MULTI_THREADED and
// ID3D10Multithread::SetMultithreadProtected(TRUE).
// WindowAnimator uses its own isolated D3D11 device (auto-released after 15s idle)
// so raw D3D11 shader/pipeline state never corrupts Direct2D's cached state.
bool AcquireSharedShellGpu(SharedShellGpuHandles& out);
void ResetSharedShellGpu();
void TrimSharedShellGpu();
void ScheduleSharedShellGpuTrim(DWORD delayMs = 5000);
uint32_t SharedShellGpuGeneration();
