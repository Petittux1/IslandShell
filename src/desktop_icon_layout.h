#pragma once

// Where the desktop icons go, from their saved positions. Pure math: checked by tools/desktop_icon_scale_check.cpp.

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <istream>
#include <map>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace desktoplayout {

// A position in pixels at the scale it was chosen at. It is never rewritten by a placement, so going back to that
// scale gives back exactly the same layout.
struct SavedPos {
    POINT pt{};
    int dpi = 0;         // 0: no saved position
    bool isAuto = false;  // placed by us, never moved by the user: gives way to the others
};

inline POINT Rescale(const SavedPos& s, int dpi) {
    if (s.dpi <= 0 || s.dpi == dpi) return s.pt;
    return POINT{MulDiv(s.pt.x, dpi, s.dpi), MulDiv(s.pt.y, dpi, s.dpi)};
}

using SavedList = std::vector<std::pair<std::string, SavedPos>>;  // UTF-8 path, position

// desktop_icons.tsv: "x <tab> y <tab> path" lines. A "dpi <tab> n" or "auto <tab> n" line gives the scale of those after
// it; files up to v4.3.6 have none (taken at the current scale), and v4.3.6 skips these lines.
inline SavedList ReadSaved(std::istream& in, int currentDpi) {
    SavedList out;
    int dpi = currentDpi;
    bool isAuto = false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const std::string head = line.substr(0, t1);
        if (head == "dpi" || head == "auto") {
            isAuto = head == "auto";
            dpi = std::atoi(line.c_str() + t1 + 1);
            if (dpi <= 0) dpi = currentDpi;
            continue;
        }
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        try {
            const POINT pt{std::stoi(head), std::stoi(line.substr(t1 + 1, t2 - t1 - 1))};
            out.emplace_back(line.substr(t2 + 1), SavedPos{pt, dpi, isAuto});
        } catch (...) {
        }
    }
    return out;
}

inline void WriteSaved(std::ostream& out, const SavedList& list) {
    std::map<std::pair<bool, int>, std::string> sections;
    for (const auto& [key, s] : list) {
        sections[{s.isAuto, s.dpi}] += std::to_string(s.pt.x) + '\t' + std::to_string(s.pt.y) + '\t' + key + '\n';
    }
    for (const auto& [head, lines] : sections) {
        out << (head.first ? "auto\t" : "dpi\t") << head.second << '\n' << lines;
    }
}

struct Grid {
    int cellW = 1, cellH = 1, padX = 0, padY = 0, maxX = 0, maxY = 0, cols = 1, rows = 1;

    POINT Clamp(POINT p) const {
        return POINT{std::clamp<LONG>(p.x, padX, maxX), std::clamp<LONG>(p.y, padY, maxY)};
    }
    POINT Cell(int col, int row) const { return Clamp(POINT{padX + col * cellW, padY + row * cellH}); }
};

inline Grid MakeGrid(int listW, int listH, int cellW, int cellH, float scale, bool fullHeight = false) {
    auto px = [scale](float dip) { return static_cast<int>(std::lround(dip * scale)); };
    Grid g;
    g.cellW = cellW;
    g.cellH = cellH;
    g.padX = px(6.0f);
    g.padY = px(4.0f);
    const int bottomReserve = px(fullHeight ? 0.0f : 16.0f);
    listW = std::max(cellW, listW);
    listH = std::max(cellH, listH);
    g.cols = std::max(1, std::max(cellW, listW - g.padX - px(8.0f)) / cellW);
    g.rows = std::max(1, std::max(cellH, listH - g.padY - bottomReserve) / cellH);
    if (fullHeight && g.rows > 0) {
        // Spread the rows over the full usable height so the last row sits at the bottom.
        const int usable = listH - g.padY - bottomReserve;
        const int step = (usable + g.rows - 1) / g.rows;
        if (step > g.cellH) g.cellH = step;
    }
    g.maxX = std::max(g.padX, listW - cellW - px(8.0f));
    g.maxY = std::max(g.padY, listH - g.cellH - bottomReserve);
    return g;
}

// Icons that keep the place the user gave them go first; then those pushed back from outside the screen (fewer cells
// at a larger scale); then those we placed ourselves. The last two never land on another icon while there is room.
inline std::vector<POINT> PlaceIcons(const Grid& g, const std::vector<SavedPos>& saved, int dpi, bool snap) {
    std::vector<POINT> out(saved.size()), placed;
    std::vector<char> done(saved.size(), 0);
    placed.reserve(saved.size());

    auto overlaps = [&](POINT c) {
        const int dx = snap ? g.cellW / 2 : g.cellW * 7 / 10;
        const int dy = snap ? g.cellH / 2 : g.cellH * 7 / 10;
        return std::any_of(placed.begin(), placed.end(), [&](POINT p) {
            return std::abs(c.x - p.x) < dx && std::abs(c.y - p.y) < dy;
        });
    };
    auto put = [&](size_t i, POINT p) {
        out[i] = p;
        done[i] = 1;
        placed.push_back(p);
    };

    for (int pass = 0; pass < 3; pass++) {
        for (size_t i = 0; i < saved.size(); i++) {
            if (done[i] || saved[i].dpi <= 0) continue;
            const POINT want = Rescale(saved[i], dpi);
            POINT p = g.Clamp(want);
            bool pushed = p.x != want.x || p.y != want.y;
            if (snap) {
                const int col = static_cast<int>(std::lround(static_cast<double>(want.x - g.padX) / g.cellW));
                const int row = static_cast<int>(std::lround(static_cast<double>(want.y - g.padY) / g.cellH));
                const int c = std::clamp(col, 0, g.cols - 1), r = std::clamp(row, 0, g.rows - 1);
                pushed = c != col || r != row;
                p = g.Cell(c, r);
            }
            if ((saved[i].isAuto ? 2 : pushed ? 1 : 0) != pass) continue;
            if ((pass > 0 || snap) && overlaps(p)) continue;
            put(i, p);
        }
    }

    int next = 0;
    for (size_t i = 0; i < saved.size(); i++) {
        if (done[i]) continue;
        while (next < g.cols * g.rows && overlaps(g.Cell(next / g.rows, next % g.rows))) next++;
        if (next < g.cols * g.rows) {
            put(i, g.Cell(next / g.rows, next % g.rows));
            continue;
        }
        // No free cell left: the spot farthest from the others, so that no icon is hidden under another.
        POINT best = g.Cell(0, 0);
        double bestGap = -1.0;
        for (int x = g.padX; x <= g.maxX; x += std::max(1, g.cellW / 4)) {
            for (int y = g.padY; y <= g.maxY; y += std::max(1, g.cellH / 4)) {
                double gap = 1e9;
                for (POINT p : placed) {
                    gap = std::min(gap, std::max(std::abs(x - p.x) / static_cast<double>(g.cellW),
                                                 std::abs(y - p.y) / static_cast<double>(g.cellH)));
                }
                if (gap > bestGap) {
                    bestGap = gap;
                    best = POINT{x, y};
                }
            }
        }
        put(i, best);
    }
    return out;
}

}  // namespace desktoplayout
