#pragma once

// Finder widths that adapt to a narrow window, in DIPs. Pure math: checked by tools/finder_layout_check.cpp.

#include <algorithm>

namespace finderlayout {

inline constexpr float kMinWindowW = 640.0f;  // half of a 1920 px screen at 150 %
inline constexpr float kMinWindowH = 420.0f;

struct Span {
    float left = 0.0f, right = 0.0f;  // empty: hidden
};

struct Toolbar {
    Span refresh, path, view, hidden, dual, preview, search;
};

// The room between the navigation buttons and the card's right edge. The search box shrinks first, then the
// hidden-files, dual-pane, preview and refresh buttons go (still in the background menu or Ctrl+H, F3, Alt+P, F5).
inline Toolbar FitToolbar(float left, float right) {
    constexpr float kBtn = 28.0f, kGap = 6.0f, kView = 88.0f, kMinPath = 140.0f;
    Toolbar t;
    const float searchW = std::clamp(right - left - 438.0f, 104.0f, 176.0f);
    t.search = {right - searchW, right};
    float room = t.search.left - 8.0f - left - kView - 10.0f - kMinPath;
    if (room >= kBtn + 8.0f) {
        t.refresh = {left, left + kBtn};
        left += kBtn + 8.0f;
        room -= kBtn + 8.0f;
    }
    const int buttons = std::clamp(static_cast<int>(room / (kBtn + kGap)), 0, 3);
    float x = t.search.left - 8.0f;
    Span* order[] = {&t.preview, &t.dual, &t.hidden};
    for (int i = 0; i < buttons; i++) {
        *order[i] = {x - kBtn, x};
        x -= kBtn + kGap;
    }
    t.view = {x - kView, x};
    t.path = {left, t.view.left - 10.0f};
    return t;
}

// Details columns: shrink down to a readable width, then drop the least useful ones (width 0) so that the name keeps
// its room. `dropFirst` is the column that goes first (1 or 2), then the other one, then the last.
inline void FitColumns(float avail, const float base[4], float fontScale, int dropFirst, float out[4]) {
    const float readable[4] = {130.0f * fontScale, 112.0f * fontScale, 84.0f * fontScale, 84.0f * fontScale};
    float need[4]{}, needSum = 0.0f, wantSum = 0.0f;
    for (int c = 1; c < 4; c++) {
        out[c] = std::max(48.0f, base[c]);
        need[c] = std::min(out[c], readable[c]);
        needSum += need[c];
        wantSum += out[c];
    }
    for (int c : {dropFirst, 3 - dropFirst, 3}) {
        if (needSum + readable[0] <= avail) break;
        needSum -= need[c];
        wantSum -= out[c];
        out[c] = need[c] = 0.0f;
    }
    const float budget = std::max(needSum, avail - 160.0f * fontScale);
    if (wantSum > budget) {
        const float keep = (budget - needSum) / (wantSum - needSum);
        for (int c = 1; c < 4; c++) out[c] = need[c] + (out[c] - need[c]) * keep;
        wantSum = budget;
    }
    out[0] = std::max(80.0f, avail - wantSum);
}

}  // namespace finderlayout
