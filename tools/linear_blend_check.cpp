// Offline check of macui::CompensateLinearBlend: DWM's HDR blend of the converted pixel must look like
// plain SDR blending over dark glass. No window is opened.
//   clang++ -std=c++23 -target x86_64-w64-mingw32 -static -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00
//     -DNTDDI_VERSION=0x0A000008 tools/linear_blend_check.cpp -o build/linear_blend_check.exe
//     -ld2d1 -ldwrite -ldwmapi -luxtheme -lgdi32 -luser32 -lcomctl32 -lole32 -luuid
#include "../src/mac_ui_theme.h"

static float Lin(float x) { return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); }
static float Enc(float x) { return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f; }

int main() {
    const float bg = 48 / 255.0f;
    const uint32_t colors[] = {0xFFFFFF, 0x95099F, 0x536FA0, 0x12098A, 0xBF5AF2, 0x1E1F28};
    float worst = 0;
    for (uint32_t rgb : colors) {
        for (int a : {18, 36, 51, 77, 128, 217, 254}) {
            uint32_t px = static_cast<uint32_t>(a) << 24;
            for (int i = 0; i < 3; i++) px |= static_cast<uint32_t>(std::lround(((rgb >> (8 * i)) & 255) * a / 255.0f)) << (8 * i);
            const uint32_t out = macui::CompensateLinearBlend(px);
            const float oa = (out >> 24) / 255.0f;
            float c[3];
            for (int i = 0; i < 3; i++) c[i] = Lin(std::min(1.0f, ((out >> (8 * i)) & 255) / 255.0f / oa));
            const float f = 0.114f * c[0] + 0.587f * c[1] + 0.299f * c[2];
            const float da = oa + oa * (1 - oa) * ((0.1371f * f - 0.1609f) * oa - 1.7387f * f + 0.9138f);
            for (int i = 0; i < 3; i++) {
                const float sdr = ((px >> (8 * i)) & 255) / 255.0f + (1 - a / 255.0f) * bg;
                worst = std::max(worst, std::fabs(Enc(da * c[i] + (1 - da) * Lin(bg)) - sdr) * 255);
            }
        }
    }
    uint32_t edge[] = {0x00000000, 0xFF123456};
    macui::CompensateLinearBlend(edge, 2);
    const bool ok = worst <= 5 && edge[0] == 0 && edge[1] == 0xFF123456;
    std::printf("worst error %.1f/255 %s\n", worst, ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}
