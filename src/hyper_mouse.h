#pragma once

namespace hypermouse {

// Dedicated lightweight Raw Input cursor motion blur helper (--hypermouse).
// Zero WH_MOUSE_LL, zero D3D/D2D, sleeps in blocking wait at 0.000% idle CPU.
int RunHyperMouseProcess();

// Starts, reloads, or stops the --hypermouse helper according to hypermouse.enabled.
void SyncHyperMouseProcess();

// Signals the --hypermouse helper to exit cleanly.
void StopHyperMouseProcess();

}  // namespace hypermouse
