// Offline check of desktop_icon_layout.h: changing the scale and coming back gives the same desktop, and icons that had
// to move aside never cover another one.
//   clang++ -std=c++23 -target x86_64-w64-mingw32 -static -DUNICODE -D_UNICODE
//     tools/desktop_icon_scale_check.cpp -o build/desktop_icon_scale_check.exe -luser32
#include "../src/desktop_icon_layout.h"

#include <cstdio>
#include <sstream>

using namespace desktoplayout;

static int bad = 0;
static void Expect(bool ok, const char* what) {
    if (!ok) { bad++; std::printf("FAIL %s\n", what); }
}

// The list on a 2560 x 1440 screen, with DesktopIcons' margins and cells.
static Grid At(int dpi, bool fullHeight = false) {
    const float s = dpi / 96.0f;
    auto px = [s](float d) { return static_cast<int>(std::lround(d * s)); };
    return MakeGrid(2560 - 2 * px(8), 1440 - px(fullHeight ? 12 : 56) - px(12), px(88), px(92), s, fullHeight);
}
static bool Same(const std::vector<POINT>& a, const std::vector<POINT>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](POINT p, POINT q) { return p.x == q.x && p.y == q.y; });
}
static bool Stacked(const Grid& g, const std::vector<POINT>& v, double part) {
    for (size_t i = 0; i < v.size(); i++)
        for (size_t j = 0; j < i; j++)
            if (std::abs(v[i].x - v[j].x) < g.cellW * part && std::abs(v[i].y - v[j].y) < g.cellH * part) return true;
    return false;
}

int main() {
    const Grid g96 = At(96), g144 = At(144);

    // Every cell of a full 100 % desktop, saved as v4.3.6 did; far more than 150 % has room for.
    std::vector<SavedPos> full, few;
    for (int c = 0; c < g96.cols; c++)
        for (int r = 0; r < g96.rows; r++) full.push_back({g96.Cell(c, r), 96});
    // One clamped icon (x 1700 -> 2550) listed before the unclamped one it would land on, and bottom-row ones.
    few = {{{2300, 700}, 96}, {{MulDiv(g144.maxX, 96, 144) - 4, 700}, 96}, {{1700, 300}, 96},
           {{6, 1200}, 96}, {{6, 1108}, 96}, {{94, 1200}, 96}, {{1200, 1250}, 96}};

    for (bool snap : {false, true}) {
        for (const auto* icons : {&few, &full}) {
            const auto before = PlaceIcons(g96, *icons, 96, snap);
            if (!snap) {
                for (size_t i = 0; i < icons->size(); i++)
                    Expect(before[i].x == (*icons)[i].pt.x && before[i].y == (*icons)[i].pt.y, "kept as saved");
            }
            for (int dpi : {120, 144, 168, 192}) {
                const auto away = PlaceIcons(At(dpi), *icons, dpi, snap);
                Expect(!Stacked(At(dpi), away, icons == &few ? 0.49 : 0.12), "no icon covers another");
                Expect(Same(before, PlaceIcons(g96, *icons, 96, snap)), "round trip");
            }
        }
    }

    // The unclamped icon stays put, the clamped one gives way, whatever their order.
    const auto at144 = PlaceIcons(g144, few, 144, false);
    Expect(std::abs(at144[1].x - g144.maxX) <= 8 && at144[1].y == 1050, "unclamped icon first");

    // At 150 % the user moves one icon and a new file appears: back at 100 % only these two differ.
    auto edited = few;
    edited[0] = {{600, 600}, 144};
    edited.push_back({});
    const auto moved = PlaceIcons(g144, edited, 144, false);
    edited.back() = {moved.back(), 144, true};
    const auto back = PlaceIcons(g96, edited, 96, false), orig = PlaceIcons(g96, few, 96, false);
    Expect(back[0].x == 400 && back[0].y == 400, "user move follows the scale");
    Expect(std::equal(orig.begin() + 1, orig.end(), back.begin() + 1, [](POINT p, POINT q) { return p.x == q.x && p.y == q.y; }),
           "the others come back");
    Expect(!Stacked(g96, back, 0.49), "new icon covers none");
    const auto again = PlaceIcons(g144, edited, 144, false);
    Expect(Same(moved, again), "150 % restored too");

    // Restarts: a v4.3.6 file (no scale) read at 100 %, then started at 150 % and at 100 % again.
    std::stringstream v436("6\t4\t::recycle_bin::\r\n1700\t300\tc:\\a.txt\n6\t1200\tc:\\b.txt\nbroken\n");
    SavedList list = ReadSaved(v436, 96);
    Expect(list.size() == 3 && list[1].second.dpi == 96 && list[1].second.pt.x == 1700, "v4.3.6 file");
    list.push_back({"c:\\new.txt", {{144, 142}, 144, true}});
    for (int dpi : {144, 96, 192}) {
        std::stringstream file;
        WriteSaved(file, list);
        SavedList read = ReadSaved(file, dpi);
        Expect(read.size() == list.size(), "file size");
        for (const auto& [key, s] : list) {
            Expect(std::any_of(read.begin(), read.end(), [&](const auto& r) {
                return r.first == key && r.second.pt.x == s.pt.x && r.second.pt.y == s.pt.y &&
                       r.second.dpi == s.dpi && r.second.isAuto == s.isAuto;
            }), "restart keeps the saved position");
        }
        list = read;
    }

    // Full-height mode (desktop.removeBottomLimit): same round trips, one more bottom row available.
    const Grid f96 = At(96, true);
    Expect(f96.rows > g96.rows && f96.maxY > g96.maxY, "full height adds a row");
    std::vector<SavedPos> fullHeightIcons;
    for (int c = 0; c < f96.cols; c++)
        for (int r = 0; r < f96.rows; r++) fullHeightIcons.push_back({f96.Cell(c, r), 96});
    const auto fhBefore = PlaceIcons(f96, fullHeightIcons, 96, false);
    for (int dpi : {120, 144, 168, 192}) {
        const Grid fd = At(dpi, true);
        const auto away = PlaceIcons(fd, fullHeightIcons, dpi, false);
        Expect(!Stacked(fd, away, 0.12), "full height: no icon covers another");
        Expect(Same(fhBefore, PlaceIcons(f96, fullHeightIcons, 96, false)), "full height: round trip");
    }

    // Desktop icon spacing slider: tighter/wider base cells give more/fewer rows, still spread full height.
    auto fullWithCell = [](int cellH) { return MakeGrid(2560 - 16, 1440, 88, cellH, 1.0f, true); };
    const Grid tight = fullWithCell(76), normal = fullWithCell(92), wide = fullWithCell(112);
    Expect(tight.rows > normal.rows && normal.rows > wide.rows, "spacing changes row count");
    Expect(tight.cellH < normal.cellH && normal.cellH < wide.cellH, "spacing changes row step");

    std::printf(bad ? "%d problems\n" : "OK\n", bad);
    return bad != 0;
}
