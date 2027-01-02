#pragma once

#include <windows.h>
#include <cstdint>

constexpr PCWSTR kAnimHookMapName = L"Local\\MacIslandDock_AnimHookState";
constexpr uint32_t kAnimHookMagic = 0x4D414831u;  // 'MAH1'
constexpr PCWSTR kAnimHookCloakMsg = L"MacIslandDock_AnimCloak";
constexpr PCWSTR kAnimHookUncloakMsg = L"MacIslandDock_AnimUncloak";
// Open animation of a glass window (HyperGlass underlay / Acrylic): the dock asks the app to
// uncloak for one composited screen capture (wParam = phase 0..3, see HandleGlassExposeMessage).
constexpr PCWSTR kAnimHookGlassExposeMsg = L"MacIslandDock_AnimGlassExpose";

// Posted async from target app after synchronous in-process DWMWA_CLOAK = TRUE.
constexpr UINT WM_MACANIM_HOOK_OPEN = WM_APP + 310;
// Sent via SendMessageTimeoutW before SWP_HIDEWINDOW / WM_DESTROY removes the real window.
constexpr UINT WM_MACANIM_HOOK_CLOSE_PREP = WM_APP + 311;

struct AnimHookSharedState {
    uint32_t magic;
    uint32_t hostPid;
    uint64_t hostHwnd;
    volatile LONG active;
    volatile LONG openEnabled;
    volatile LONG closeEnabled;
    volatile LONG minEnabled;
    volatile LONG activeOpenAnims;
};
