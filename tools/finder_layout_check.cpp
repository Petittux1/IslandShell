// Offline check of finder_layout.h: nothing overlaps in the Finder toolbar and columns, at every pixel width from the
// minimum window up to 2560 px, at 100 to 200 %, single and dual pane.
//   clang++ -std=c++23 -target x86_64-w64-mingw32 -static tools/finder_layout_check.cpp -o build/finder_layout_check.exe
#include "../src/finder/finder_layout.h"
#include <cstdio>

using namespace finderlayout;

int main() {
    int bad = 0, widths = 0;
    auto expect = [&](bool ok, const char* what, float winW, float scale) {
        if (!ok && ++bad < 20) std::printf("%s at %.1f DIP, %.0f%%\n", what, winW, scale * 100);
    };
    const float base[4] = {320, 152, 146, 102};
    for (float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (int px = static_cast<int>(kMinWindowW * scale); px <= 2560; px++, widths++) {
            const float winW = px / scale;
            const float navRight = 204 + 12 + 62 + 28, left = navRight + 4;  // see MacFinderWindow::ComputeGeometry
            const Toolbar t = FitToolbar(left, winW - 20);
            float edge = navRight;
            for (const Span& s : {t.refresh, t.path, t.view, t.hidden, t.dual, t.preview, t.search}) {
                if (s.right <= s.left) continue;
                expect(s.left >= edge + 3.9f, "toolbar overlap", winW, scale);
                edge = s.right;
            }
            expect(edge <= winW - 19.9f, "toolbar past the edge", winW, scale);
            expect(t.path.right - t.path.left >= 100, "address too narrow", winW, scale);
            expect(t.search.right - t.search.left >= 104, "search too narrow", winW, scale);
            const float content = winW - 204 - 12 - 20;
            for (float listW : {content, (content - 3) / 2}) {
                for (float font : {10.5f / 12, 1.0f, 22 / 12.0f}) {
                    for (int drop : {1, 2}) {
                        float w[4];
                        const float avail = listW - 14;
                        FitColumns(avail, base, font, drop, w);
                        expect(w[0] + w[1] + w[2] + w[3] <= avail + 0.1f, "columns past the edge", winW, scale);
                        expect(w[0] >= std::min(avail, 129.9f * font), "name too narrow", winW, scale);
                        expect(w[3] == 0 || w[3] >= std::min(base[3], 83.9f * font), "last column cut", winW, scale);
                        expect(w[1] == 0 || w[1] >= std::min(base[1], 111.9f * font), "date column cut", winW, scale);
                    }
                }
            }
        }
    }
    for (float winW : {640.0f, 700.0f, 760.0f, 800.0f, 853.0f, 1080.0f}) {
        const Toolbar t = FitToolbar(310, winW - 20);
        float w[4], d[4];
        FitColumns(winW - 250, base, 1, 2, w);
        FitColumns((winW - 239) / 2 - 14, base, 1, 2, d);
        std::printf("%4.0f: refresh %d path %.0f hidden %d dual %d preview %d search %.0f | columns %.0f %.0f %.0f %.0f | dual pane %.0f %.0f %.0f %.0f\n",
                    winW, t.refresh.right > 0, t.path.right - t.path.left, t.hidden.right > 0, t.dual.right > 0, t.preview.right > 0,
                    t.search.right - t.search.left, w[0], w[1], w[2], w[3], d[0], d[1], d[2], d[3]);
    }
    std::printf("%d widths, %d problems\n", widths, bad);
    return bad != 0;
}
