#pragma once

#include "mac_ui_theme.h"

#include <windows.h>
#include <d2d1.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace macui {

// Reusable middle-click auto-scroll controller (supports both click-toggle and hold-drag)
// with a sleek translucent dark glass directional anchor indicator.
struct AutoScrollState {
    bool active = false;
    bool buttonHeld = false;
    bool dragged = false;
    ULONGLONG downTick = 0;
    float originDipX = 0.0f;
    float originDipY = 0.0f;
    float curDipX = 0.0f;
    float curDipY = 0.0f;

    bool Begin(HWND hwnd, float dipX, float dipY, float maxScroll) {
        if (active) {
            Stop(hwnd);
            return false;
        }
        if (maxScroll <= 0.5f) {
            return false;
        }
        active = true;
        buttonHeld = true;
        dragged = false;
        downTick = GetTickCount64();
        originDipX = curDipX = dipX;
        originDipY = curDipY = dipY;
        if (hwnd) {
            SetCapture(hwnd);
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
        }
        return true;
    }

    void UpdateCursor(HWND hwnd, float dpiScale) {
        if (!active || !hwnd) return;
        POINT pt{};
        if (GetCursorPos(&pt)) {
            ScreenToClient(hwnd, &pt);
            curDipX = PxToDip(pt.x, dpiScale);
            curDipY = PxToDip(pt.y, dpiScale);
        }
        if (std::fabs(curDipX - originDipX) > 10.0f || std::fabs(curDipY - originDipY) > 10.0f) {
            dragged = true;
        }
        SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
    }

    // Returns true if auto-scroll stopped on release (dragged or held >= 260 ms).
    bool OnMiddleUp(HWND hwnd) {
        if (!active) return false;
        buttonHeld = false;
        if (dragged || (GetTickCount64() - downTick) >= 260) {
            Stop(hwnd);
            return true;
        }
        return false;
    }

    void Stop(HWND hwnd) {
        if (!active) return;
        active = false;
        buttonHeld = false;
        dragged = false;
        if (hwnd && GetCapture() == hwnd) {
            ReleaseCapture();
        }
    }

    // Returns true if scrollY moved during this step.
    bool Step(HWND hwnd, float dpiScale, float dtSec, float& scrollY, float& targetScrollY, float maxScroll) {
        if (!active) return false;
        UpdateCursor(hwnd, dpiScale);
        const float dy = curDipY - originDipY;
        constexpr float kDead = 12.0f;
        if (std::fabs(dy) <= kDead) {
            return false;
        }
        const float mag = std::fabs(dy) - kDead;
        const float speed = std::min(4200.0f, mag * 4.5f + mag * mag * 0.045f);
        const float dir = (dy > 0.0f) ? 1.0f : -1.0f;
        const float next = std::clamp(scrollY + dir * speed * dtSec, 0.0f, maxScroll);
        const bool changed = std::fabs(next - scrollY) > 0.01f;
        scrollY = targetScrollY = next;
        return changed;
    }

    void DrawIndicator(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, uint32_t accentRgb) const {
        if (!active || !rt || !br) return;
        const float cx = originDipX;
        const float cy = originDipY;
        const float dy = curDipY - originDipY;
        const bool scrollingUp = (dy < -12.0f);
        const bool scrollingDown = (dy > 12.0f);
        const bool scrolling = scrollingUp || scrollingDown;

        // Soft outer shadow
        br->SetColor(D2DColor(0x000000, 0.36f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 1.0f), 14.5f, 14.5f), br);

        // Translucent dark glass circle
        br->SetColor(D2DColor(0x141720, 0.88f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 13.5f, 13.5f), br);

        // Crisp rim border
        br->SetColor(scrolling ? D2DColor(accentRgb, 0.72f) : D2DColor(0xFFFFFF, 0.28f));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 13.5f, 13.5f), br, 1.2f);

        // Center anchor dot
        br->SetColor(scrolling ? D2DColor(accentRgb, 0.95f) : D2DColor(0xFFFFFF, 0.85f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.1f, 2.1f), br);

        // Top chevron (up)
        br->SetColor(scrollingUp ? D2DColor(accentRgb, 0.98f) : D2DColor(0xFFFFFF, 0.38f));
        rt->DrawLine(D2D1::Point2F(cx - 3.5f, cy - 5.5f), D2D1::Point2F(cx, cy - 9.0f), br, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy - 9.0f), D2D1::Point2F(cx + 3.5f, cy - 5.5f), br, 1.6f);

        // Bottom chevron (down)
        br->SetColor(scrollingDown ? D2DColor(accentRgb, 0.98f) : D2DColor(0xFFFFFF, 0.38f));
        rt->DrawLine(D2D1::Point2F(cx - 3.5f, cy + 5.5f), D2D1::Point2F(cx, cy + 9.0f), br, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy + 9.0f), D2D1::Point2F(cx + 3.5f, cy + 5.5f), br, 1.6f);
    }
};

}  // namespace macui
