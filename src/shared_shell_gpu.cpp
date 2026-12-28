#include "shared_shell_gpu.h"

#include <d3d10.h>
#include <dxgi1_3.h>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace {

std::mutex g_gpuMutex;
SharedShellGpuHandles g_gpu;
uint32_t g_nextGen = 1;
PTP_TIMER g_trimTimer = nullptr;

VOID CALLBACK SharedShellGpuTrimTimerCb(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) {
    TrimSharedShellGpu();
}

void ReleaseLocked() {
    g_gpu.dcompDevice.Reset();
    g_gpu.d2dDevice.Reset();
    g_gpu.d2dFactory.Reset();
    g_gpu.dxgiFactory.Reset();
    g_gpu.dxgiDevice.Reset();
    g_gpu.d3dCtx.Reset();
    g_gpu.d3dDevice.Reset();
    g_gpu.generation = 0;
}

bool EnsureLocked() {
    if (g_gpu.d3dDevice) {
        if (SUCCEEDED(g_gpu.d3dDevice->GetDeviceRemovedReason())) {
            return true;
        }
        ReleaseLocked();
    }

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &g_gpu.d3dDevice, &fl, &g_gpu.d3dCtx);
    if (FAILED(hr) || !g_gpu.d3dDevice || !g_gpu.d3dCtx) {
        ReleaseLocked();
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &g_gpu.d3dDevice, &fl, &g_gpu.d3dCtx);
        if (FAILED(hr) || !g_gpu.d3dDevice || !g_gpu.d3dCtx) {
            ReleaseLocked();
            return false;
        }
    }

    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(g_gpu.d3dDevice.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }

    if (FAILED(g_gpu.d3dDevice.As(&g_gpu.dxgiDevice)) || !g_gpu.dxgiDevice) {
        ReleaseLocked();
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(g_gpu.dxgiDevice->GetAdapter(&adapter)) || !adapter ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&g_gpu.dxgiFactory))) || !g_gpu.dxgiFactory) {
        ReleaseLocked();
        return false;
    }

    D2D1_FACTORY_OPTIONS fopts{};
    if (FAILED(D2D1CreateFactory(
            D2D1_FACTORY_TYPE_MULTI_THREADED,
            __uuidof(ID2D1Factory1),
            &fopts,
            reinterpret_cast<void**>(g_gpu.d2dFactory.GetAddressOf()))) ||
        !g_gpu.d2dFactory) {
        ReleaseLocked();
        return false;
    }

    if (FAILED(g_gpu.d2dFactory->CreateDevice(g_gpu.dxgiDevice.Get(), &g_gpu.d2dDevice)) ||
        !g_gpu.d2dDevice) {
        ReleaseLocked();
        return false;
    }

    if (FAILED(DCompositionCreateDevice(
            g_gpu.dxgiDevice.Get(),
            IID_PPV_ARGS(&g_gpu.dcompDevice))) ||
        !g_gpu.dcompDevice) {
        ReleaseLocked();
        return false;
    }

    g_gpu.generation = g_nextGen++;
    if (g_nextGen == 0) g_nextGen = 1;
    return true;
}

}  // namespace

bool AcquireSharedShellGpu(SharedShellGpuHandles& out) {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    if (!EnsureLocked()) {
        out = {};
        return false;
    }
    out = g_gpu;
    return true;
}

void ResetSharedShellGpu() {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    if (g_trimTimer) {
        SetThreadpoolTimer(g_trimTimer, nullptr, 0, 0);
    }
    ReleaseLocked();
}

void TrimSharedShellGpu() {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    if (!g_gpu.dxgiDevice) return;
    ComPtr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(g_gpu.dxgiDevice.As(&dxgi3)) && dxgi3) {
        dxgi3->Trim();
    }
}

void ScheduleSharedShellGpuTrim(DWORD delayMs) {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    if (!g_gpu.dxgiDevice) return;
    if (!g_trimTimer) {
        g_trimTimer = CreateThreadpoolTimer(SharedShellGpuTrimTimerCb, nullptr, nullptr);
        if (!g_trimTimer) return;
    }
    ULARGE_INTEGER due{};
    due.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(delayMs) * 10000LL);
    FILETIME ft{};
    ft.dwLowDateTime = due.LowPart;
    ft.dwHighDateTime = due.HighPart;
    SetThreadpoolTimer(g_trimTimer, &ft, 0, 250);
}

uint32_t SharedShellGpuGeneration() {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    return g_gpu.generation;
}
