// HyperGlass leak check: repeats WGC session restarts (frozen re-render) and Attach/Detach
// cycles on a small window and prints the process handle / GDI / USER counts.
// Build (after build.ps1 -Target monitor, which produces build\monitor_objs\hyper_glass.o):
//   & 'C:\Program Files\Windhawk\Compiler\bin\clang++.exe' -x c++ -std=c++23 -O2 -target x86_64-w64-mingw32
//     -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -Isrc -c tools\hg_leak_check.cpp -o build\hg_leak_check.o
//   & '...clang++.exe' -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc build\hg_leak_check.o
//     build\monitor_objs\hyper_glass.o -o build\hg_leak_check.exe -municode -lole32 -loleaut32
//     -lruntimeobject -lshell32 -ldwmapi -lgdi32 -ld3d11 -ldxgi -ldcomp -luuid -luser32
// Run: build\hg_leak_check.exe [cycles]   
// Known: Windows itself keeps one ALPC port per GraphicsCaptureSession.StartCapture (~1 handle/session,
// 2 sessions per cycle here), so exit code 1 only means growth above 2.5 handles/cycle.
#include <windows.h>
#include <cstdio>
#include <cstdlib>

#include "hyper_glass.h"

static void Pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    MSG m;
    while (GetTickCount64() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(10);
    }
}

static DWORD Handles() {
    DWORD n = 0;
    GetProcessHandleCount(GetCurrentProcess(), &n);
    return n;
}

static void Print(const char* tag, int i) {
    std::printf("%-8s %3d handles=%lu gdi=%lu user=%lu\n", tag, i, Handles(),
                GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS),
                GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const int cycles = argc > 1 ? _wtoi(argv[1]) : 40;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"HgLeakCheck";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE,
                                40, 40, 320, 200, nullptr, nullptr, wc.hInstance, nullptr);
    Pump(300);

    hyperglass::HyperGlassHost hg;
    hyperglass::HyperGlassParams p{};
    // Warm-up: first attach loads DLLs / activation factories (one-time handles).
    if (!hg.Attach(hwnd, false)) { std::puts("Attach failed"); return 2; }
    hg.SetCare(hyperglass::GlassCare::Frozen);
    Pump(800);
    hg.Detach();
    Pump(300);

    hg.Attach(hwnd, false);
    hg.SetCare(hyperglass::GlassCare::Frozen);
    Pump(1500);
    const DWORD h0 = Handles();
    Print("start", 0);
    for (int i = 1; i <= cycles; i++) {  // each SetParams in Frozen restarts + releases a WGC session
        p.frost = (i & 1) ? 0.6f : 0.7f;
        hg.SetParams(p);
        Pump(350);
        if (i % 10 == 0) Print("session", i);
    }
    const DWORD h1 = Handles();
    for (int i = 1; i <= cycles; i++) {  // full Attach/Detach (theme switch) cycles
        hg.Detach();
        hg.Attach(hwnd, false);
        hg.SetCare(hyperglass::GlassCare::Frozen);
        Pump(1200);  // device creation is asynchronous
        if (i % 10 == 0) Print("attach", i);
    }
    const DWORD h2 = Handles();
    std::printf("RESULT session-restarts: %+ld handles / %d, attach-detach: %+ld handles / %d\n",
                static_cast<long>(h1) - static_cast<long>(h0), cycles,
                static_cast<long>(h2) - static_cast<long>(h1), cycles);
    DestroyWindow(hwnd);
    return (static_cast<long>(h2) - static_cast<long>(h0) > cycles * 5 / 2) ? 1 : 0;
}
