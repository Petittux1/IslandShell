#include "config_share.h"

#include "mac_gradient_theme.h"
#include "windhawk_shim.h"

#include <algorithm>
#include <cwchar>
#include <mutex>

namespace cfgshare {
namespace {

struct Key {
    const wchar_t* name;
    int def, min, max;
};

// Per-screen and hardware keys (dock.iconSize.DISPLAYn, audio.*) stay local.
constexpr Key kKeys[] = {
    {L"hiding.autoHide", 1, 0, 1},          {L"hiding.fullscreenGuard", 1, 0, 1},
    {L"hiding.hideDelay", 400, 0, 5000},    {L"hiding.showDuration", 260, 0, 1000},
    {L"hiding.hideDuration", 220, 0, 1000}, {L"dock.locked", 0, 0, 1},
    {L"dock.squircleIcons", 1, 0, 1},       {L"dock.macosIconPack", 0, 0, 1},
    {L"dock.background", 1, 0, 1},          {L"dock.dotIndicator", 1, 0, 1},
    {L"dock.separator", 1, 0, 1},           {L"dock.showFinder", 1, 0, 1},
    {L"dock.showTaskManager", 0, 0, 1},     {L"dock.showRecycleBin", 0, 0, 1},
    {L"dock.showTerminal", 0, 0, 1},        {L"dock.showOverMaximized", 0, 0, 1},
    {L"dock.hideOverBorderlessFullscreen", 1, 0, 1},
    {L"dock.iconSize", 44, 24, 64},         {L"dock.iconGap", 10, 0, 32},
    {L"dock.bottomGap", 2, 0, 24},          {L"dock.cornerRadius", 22, 0, 32},
    {L"dock.backgroundOpacity", 50, 0, 100}, {L"dock.iconTheme", 0, 0, 2},
    {L"dock.backdropMode", 0, 0, 1},        {L"icons.bounceOnLaunch", 1, 0, 1},
    {L"icons.replaceStartButton", 1, 0, 1}, {L"icons.magnification", 125, 100, 200},
    {L"icons.magnificationRange", 150, 40, 300},
    {L"anim.windowAnimations", 0, 0, 1},    {L"anim.switchAnim", 1, 0, 1},
    {L"anim.openStyle", 1, 0, 6},           {L"anim.minStyle", 3, 0, 5},
    {L"anim.closeStyle", 1, 0, 7},          {L"anim.speed", 1, 0, 3},
    {L"anim.openDurationMs", 260, 100, 800}, {L"anim.minDurationMs", 260, 100, 800},
    {L"anim.closeDurationMs", 260, 100, 800}, {L"anim.frameRateHz", 60, 0, 480},
    {L"shell.winSnap", 1, 0, 1},            {L"alttab.slidingGlass", 1, 0, 1},
    {L"alttab.backdropMode", 0, 0, 1},      {L"hypermouse.enabled", 0, 0, 1},
    {L"hypermouse.opacity", 45, 15, 90},    {L"hypermouse.lengthMs", 35, 15, 80},
    {L"hypermouse.speedCmS", 35, 10, 120},
};

constexpr const wchar_t* kRoots[] = {L"%LOCALAPPDATA%", L"%APPDATA%", L"%ProgramFiles(x86)%",
                                     L"%ProgramFiles%", L"%SystemRoot%"};

std::mutex g_pinMu;
std::vector<Pin> g_current, g_imported;

bool Plain(const std::wstring& s, size_t max) {
    return !s.empty() && s.size() <= max &&
           std::none_of(s.begin(), s.end(), [](wchar_t c) { return c < 0x20; });
}

std::wstring Env(const wchar_t* var) {
    wchar_t buf[512]{};
    const DWORD n = GetEnvironmentVariableW(var, buf, ARRAYSIZE(buf));
    return n && n < ARRAYSIZE(buf) ? std::wstring(buf, n) : std::wstring();
}

std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

}  // namespace

bool ValidPinTarget(const std::wstring& t) {
    if (!Plain(t, 400)) return false;
    if (t == L"__sys_finder__" || t == L"__sys_taskmgr__" || t == L"__sys_recyclebin__") return true;
    constexpr wchar_t kApps[] = L"shell:AppsFolder\\";
    if (t.starts_with(kApps)) {
        const std::wstring id = t.substr(wcslen(kApps));
        return !id.empty() && std::all_of(id.begin(), id.end(), [](wchar_t c) {
            return iswalnum(c) || wcschr(L"._!-", c);
        });
    }
    if (t.size() < 4 || _wcsicmp(t.c_str() + t.size() - 4, L".exe") != 0) return false;
    for (const wchar_t* root : kRoots) {
        const size_t n = wcslen(root);
        if (t.size() > n && t.compare(0, n, root) == 0 && t[n] == L'\\') {
            const std::wstring rest = t.substr(n);
            return rest.find(L"..") == std::wstring::npos &&
                   rest.find_first_of(L"%:\"<>|?*/") == std::wstring::npos;
        }
    }
    return false;
}

std::wstring ShareableTarget(const std::wstring& target) {
    std::wstring out = target;
    for (const wchar_t* root : kRoots) {
        const std::wstring dir = Env(std::wstring(root + 1, wcslen(root) - 2).c_str());
        if (!dir.empty() && target.size() > dir.size() && target[dir.size()] == L'\\' &&
            _wcsnicmp(target.c_str(), dir.c_str(), dir.size()) == 0) {
            out = root + target.substr(dir.size());
            break;
        }
    }
    const std::wstring user = Lower(Env(L"USERNAME"));
    if (!user.empty() && Lower(out).find(L"\\" + user) != std::wstring::npos) return L"";
    return ValidPinTarget(out) ? out : L"";
}

bool IsShared(const std::wstring& text) {
    return text.starts_with(kHeader);
}

bool Parse(const std::wstring& text, Config& out) {
    if (!IsShared(text) || text.size() > kMaxChars || text.find(L'\0') != std::wstring::npos) return false;
    Config c;
    size_t pos = text.find(L'\n');
    while (pos != std::wstring::npos && pos + 1 < text.size()) {
        const size_t start = pos + 1;
        pos = text.find(L'\n', start);
        std::wstring line = text.substr(start, pos == std::wstring::npos ? pos : pos - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty()) continue;
        const wchar_t kind = line[0];
        const std::wstring rest = line.substr(1);
        if (kind == L'P') {
            const size_t tab = rest.find(L'\t');
            if (tab == std::wstring::npos) return false;
            Pin pin{rest.substr(0, tab), rest.substr(tab + 1)};
            if (Plain(pin.name, 80) && pin.name.find_first_of(L"{}") == std::wstring::npos && ValidPinTarget(pin.target) && c.pins.size() < 64) {
                c.pins.push_back(std::move(pin));
            } else {
                c.skipped++;
            }
            continue;
        }
        const size_t eq = rest.find(L'=');
        if (eq == std::wstring::npos || eq == 0) return false;
        const std::wstring key = rest.substr(0, eq), value = rest.substr(eq + 1);
        if (kind == L'D') {
            const Key* known = nullptr;
            for (const Key& k : kKeys) {
                if (key == k.name) known = &k;
            }
            if (!known) { c.skipped++; continue; }
            wchar_t* end = nullptr;
            const long n = wcstol(value.c_str(), &end, 10);
            if (value.empty() || *end || n < known->min || n > known->max) return false;
            c.dock.emplace_back(key, static_cast<int>(n));
        } else if (kind == L'T') {
            // Numbers, hex colors and lists of them; the theme parser clamps.
            for (wchar_t ch : key + value) {
                if (ch > 127 || !(iswalnum(ch) || wcschr(L".,-", ch))) return false;
            }
            for (wchar_t ch : key + L"=" + value + L"\n") c.theme += static_cast<char>(ch);
        } else if (kind == L'i' || kind == L's') {
            c.island += line + L"\n";
        } else {
            return false;
        }
    }
    if (c.dock.empty() && c.theme.empty() && c.pins.empty() && c.island.empty()) return false;
    out = std::move(c);
    return true;
}

std::wstring Serialize(const Config& c) {
    std::wstring out;
    for (const auto& [key, value] : c.dock) out += L"D" + key + L"=" + std::to_wstring(value) + L"\n";
    for (size_t at = 0; at < c.theme.size();) {
        size_t end = c.theme.find('\n', at);
        if (end == std::string::npos) end = c.theme.size();
        out += L"T" + std::wstring(c.theme.begin() + at, c.theme.begin() + end) + L"\n";
        at = end + 1;
    }
    for (const Pin& pin : c.pins) out += L"P" + pin.name + L"\t" + pin.target + L"\n";
    return out + c.island;
}

Config Capture() {
    Config c;
    for (const Key& k : kKeys) {
        c.dock.emplace_back(k.name, std::clamp(WhShim_GetSettingInt(k.name, k.def), k.min, k.max));
    }
    c.theme = macui::SerializeGradientTheme(macui::LoadGradientTheme());
    std::lock_guard<std::mutex> lock(g_pinMu);
    c.pins = g_current;
    return c;
}

void Apply(const Config& c) {
    for (const auto& [key, value] : c.dock) WhShim_SetSettingInt(key.c_str(), value);
    if (!c.theme.empty()) macui::SaveAndBroadcastGradientTheme(macui::ParseGradientTheme(c.theme));
    {
        std::lock_guard<std::mutex> lock(g_pinMu);
        g_imported = c.pins;
    }
    WhShim_NotifyDockSettingsChanged();
}

void SetCurrentPins(std::vector<Pin> pins) {
    std::lock_guard<std::mutex> lock(g_pinMu);
    g_current = std::move(pins);
}

std::vector<Pin> TakeImportedPins() {
    std::lock_guard<std::mutex> lock(g_pinMu);
    return std::move(g_imported);
}

}  // namespace cfgshare
