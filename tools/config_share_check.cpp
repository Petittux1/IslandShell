// Round-trip + malformed-file check for config_share. Stubs stand in for the
// settings store and theme file: the real settings are never touched.
//   clang++ -std=c++20 -DUNICODE -D_UNICODE -I src tools/config_share_check.cpp src/config_share.cpp -static -o build/config_share_check.exe
#include "builtin_presets.h"
#include "config_share.h"
#include "mac_gradient_theme.h"
#include "windhawk_shim.h"

#include <cstdio>
#include <map>

static std::map<std::wstring, int> g_store;
int WhShim_GetSettingInt(PCWSTR n, int fallback) { return g_store.count(n) ? g_store[n] : fallback; }
bool WhShim_SetSettingInt(PCWSTR n, int v) { g_store[n] = v; return true; }
void WhShim_NotifyDockSettingsChanged() {}
namespace macui {
static std::string g_theme = "hgFrost=0.6500\nbackdropMode=2\n";
GradientTheme LoadGradientTheme() { return {}; }
std::string SerializeGradientTheme(const GradientTheme&) { return g_theme; }
GradientTheme ParseGradientTheme(const std::string& s) { g_theme = s; return {}; }
void SaveAndBroadcastGradientTheme(const GradientTheme&) {}
}  // namespace macui

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_failed++; } } while (0)

int main() {
    using namespace cfgshare;
    SetCurrentPins({{L"Notepad", L"%SystemRoot%\\notepad.exe"}});
    g_store[L"dock.iconSize"] = 50;
    const std::wstring file = std::wstring(kHeader) + L"\n" + Serialize(Capture()) + L"iislandBar=1\nsislandPetName=Bob\n";

    Config c;
    CHECK(Parse(file, c));
    CHECK(c.pins.size() == 1 && c.skipped == 0);
    CHECK(c.island == L"iislandBar=1\nsislandPetName=Bob\n");
    g_store.clear();
    Apply(c);
    CHECK(g_store[L"dock.iconSize"] == 50);
    CHECK(TakeImportedPins().size() == 1);

    const std::wstring head = std::wstring(kHeader) + L"\n";
    const std::wstring bad[] = {
        L"", L"garbage", head, head + L"Ddock.iconSize=9999\n", head + L"Ddock.iconSize=44x\n",
        head + L"Ddock.iconSize\n", head + L"X=1\n", head + L"ThgFrost=\"a b\"\n",
        head + L"Ddock.locked=1\n" + std::wstring(kMaxChars, L'a'), head + std::wstring(1, L'\0')};
    for (const auto& text : bad) {
        Config out;
        out.skipped = 77;
        CHECK(!Parse(text, out) && out.skipped == 77);
    }

    // Unknown keys and dangerous pins are dropped, not applied.
    CHECK(Parse(head + L"Dshell.evil=1\nPa\tC:\\evil.exe\nPb\t\\\\host\\share\\x.exe\nPc\t%ProgramFiles%\\..\\x.exe\n"
                       L"Pd\t%SystemRoot%\\x.bat\nPe\tshell:AppsFolder\\a b\nDdock.locked=1\n", c));
    CHECK(c.pins.empty() && c.skipped == 6 && c.dock.size() == 1);

    // Export never carries the user's name.
    wchar_t user[256]{};
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    wchar_t local[512]{};
    GetEnvironmentVariableW(L"LOCALAPPDATA", local, 512);
    CHECK(ShareableTarget(std::wstring(local) + L"\\App\\a.exe") == L"%LOCALAPPDATA%\\App\\a.exe");
    CHECK(ShareableTarget(std::wstring(L"D:\\") + user + L"\\a.exe").empty());

    // Built-in full-suite presets must parse cleanly with zero skipped entries.
    Config perfCfg;
    CHECK(Parse(presets::kPresetPerformance, perfCfg));
    CHECK(perfCfg.skipped == 0 && !perfCfg.dock.empty() && !perfCfg.theme.empty() && !perfCfg.island.empty());
    Config creatorCfg;
    CHECK(Parse(presets::kPresetCreatorPetittux, creatorCfg));
    CHECK(creatorCfg.skipped == 0 && !creatorCfg.dock.empty() && !creatorCfg.theme.empty() && !creatorCfg.island.empty());

    printf(g_failed ? "%d failed\n" : "config_share: all checks passed\n", g_failed);
    return g_failed != 0;
}