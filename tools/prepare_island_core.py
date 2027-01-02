import os
import sys

SRC = (
    sys.argv[1]
    if len(sys.argv) > 1 and sys.argv[1].strip()
    else os.environ.get("MAC_ISLAND_SRC", r"C:\ProgramData\Windhawk\ModsSource\mac-island-dock.wh.cpp")
)
DST = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "island_core_gen.cpp")

if not os.path.isfile(SRC):
    print(
        f"ERROR: Upstream source file not found: {SRC}\n"
        "Install caliberda's 'Mac Island & Dock' (v4.0.0) in Windhawk, or set MAC_ISLAND_SRC "
        "(or pass the path as argv[1]) to mac-island-dock.wh.cpp.",
        file=sys.stderr,
    )
    sys.exit(1)

os.makedirs(os.path.dirname(DST), exist_ok=True)

with open(SRC, "r", encoding="utf-8") as f:
    text = f.read()

def replace_exact(src_text, old, new, label):
    cnt = src_text.count(old)
    assert cnt == 1, f"[{label}] expected 1 occurrence, got {cnt}"
    return src_text.replace(old, new, 1)

# 1. Add WM_APP_TRIGGER_LAUNCHER after WM_APP_BADGES and <commoncontrols.h> for IImageList
text = replace_exact(
    text,
    "#include <commdlg.h>",
    "#include <commdlg.h>\n#include <commoncontrols.h>",
    "Include_CommonControls"
)

text = replace_exact(
    text,
    "constexpr UINT WM_APP_BADGES = WM_APP + 51;",
    "constexpr UINT WM_APP_BADGES = WM_APP + 51;\nconstexpr UINT WM_APP_TRIGGER_LAUNCHER = WM_APP + 210;",
    "WM_APP_TRIGGER_LAUNCHER"
)

# 2. Reduce background polling timers
text = replace_exact(
    text,
    "constexpr UINT kMonitorCheckMs = 250;",
    "constexpr UINT kMonitorCheckMs = 1000;",
    "kMonitorCheckMs"
)
text = replace_exact(
    text,
    "constexpr UINT kPlaceRecheckMs = 400;",
    "constexpr UINT kPlaceRecheckMs = 1000;",
    "kPlaceRecheckMs"
)

# 3. Respect chosen frame rate per monitor: Screen (limit == 0) runs at full native monitor refresh rate
text = replace_exact(
    text,
    "void WaitForAnimationFrame(FrameTimer& timer) {\r\n"
    "    if (!timer.handle) {",
    "void WaitForAnimationFrame(FrameTimer& timer, double targetHzOverride = 0.0) {\r\n"
    "    if (!timer.handle) {",
    "WaitForAnimationFrame_Sig_CRLF"
) if "\r\n" in text else replace_exact(
    text,
    "void WaitForAnimationFrame(FrameTimer& timer) {\n"
    "    if (!timer.handle) {",
    "void WaitForAnimationFrame(FrameTimer& timer, double targetHzOverride = 0.0) {\n"
    "    if (!timer.handle) {",
    "WaitForAnimationFrame_Sig_LF"
)

text = replace_exact(
    text,
    "    const double now = NowSeconds();\r\n"
    "    if (now - timer.rateReadAt > 5) {\r\n"
    "        timer.rateReadAt = now;\r\n"
    "        DWM_TIMING_INFO timing{sizeof(timing)};\r\n"
    "        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&\r\n"
    "            timing.rateRefresh.uiDenominator &&\r\n"
    "            timing.rateRefresh.uiNumerator) {\r\n"
    "            timer.rate = (double)timing.rateRefresh.uiNumerator /\r\n"
    "                         timing.rateRefresh.uiDenominator;\r\n"
    "        }\r\n"
    "    }\r\n"
    "    const int limit = g_frameRateLimit.load(std::memory_order_relaxed);\r\n"
    "    const double interval =\r\n"
    "        1.0 / (limit ? std::min((double)limit, timer.rate) : timer.rate);",
    "    const double now = NowSeconds();\r\n"
    "    double effectiveLimit = 60.0;\r\n"
    "    if (targetHzOverride > 0.0) {\r\n"
    "        effectiveLimit = std::max(15.0, targetHzOverride);\r\n"
    "    } else {\r\n"
    "        if (now - timer.rateReadAt > 5) {\r\n"
    "            timer.rateReadAt = now;\r\n"
    "            DWM_TIMING_INFO timing{sizeof(timing)};\r\n"
    "            if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&\r\n"
    "                timing.rateRefresh.uiDenominator &&\r\n"
    "                timing.rateRefresh.uiNumerator) {\r\n"
    "                timer.rate = (double)timing.rateRefresh.uiNumerator /\r\n"
    "                             timing.rateRefresh.uiDenominator;\r\n"
    "            }\r\n"
    "        }\r\n"
    "        const int limit = g_frameRateLimit.load(std::memory_order_relaxed);\r\n"
    "        effectiveLimit = limit > 0 ? std::min((double)limit, timer.rate) : timer.rate;\r\n"
    "    }\r\n"
    "    const double interval = 1.0 / std::max(15.0, effectiveLimit);",
    "WaitForAnimationFrame_FPSCap_CRLF"
) if "\r\n" in text else replace_exact(
    text,
    "    const double now = NowSeconds();\n"
    "    if (now - timer.rateReadAt > 5) {\n"
    "        timer.rateReadAt = now;\n"
    "        DWM_TIMING_INFO timing{sizeof(timing)};\n"
    "        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&\n"
    "            timing.rateRefresh.uiDenominator &&\n"
    "            timing.rateRefresh.uiNumerator) {\n"
    "            timer.rate = (double)timing.rateRefresh.uiNumerator /\n"
    "                         timing.rateRefresh.uiDenominator;\n"
    "        }\n"
    "    }\n"
    "    const int limit = g_frameRateLimit.load(std::memory_order_relaxed);\n"
    "    const double interval =\n"
    "        1.0 / (limit ? std::min((double)limit, timer.rate) : timer.rate);",
    "    const double now = NowSeconds();\n"
    "    double effectiveLimit = 60.0;\n"
    "    if (targetHzOverride > 0.0) {\n"
    "        effectiveLimit = std::max(15.0, targetHzOverride);\n"
    "    } else {\n"
    "        if (now - timer.rateReadAt > 5) {\n"
    "            timer.rateReadAt = now;\n"
    "            DWM_TIMING_INFO timing{sizeof(timing)};\n"
    "            if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&\n"
    "                timing.rateRefresh.uiDenominator &&\n"
    "                timing.rateRefresh.uiNumerator) {\n"
    "                timer.rate = (double)timing.rateRefresh.uiNumerator /\n"
    "                             timing.rateRefresh.uiDenominator;\n"
    "            }\n"
    "        }\n"
    "        const int limit = g_frameRateLimit.load(std::memory_order_relaxed);\n"
    "        effectiveLimit = limit > 0 ? std::min((double)limit, timer.rate) : timer.rate;\n"
    "    }\n"
    "    const double interval = 1.0 / std::max(15.0, effectiveLimit);",
    "WaitForAnimationFrame_FPSCap_LF"
)

# 4. Suppress Windhawk taskbar symbols warning inside standalone mode
text = replace_exact(
    text,
    "void Island::CheckTaskbarNotices() {\n",
    "void Island::CheckTaskbarNotices() {\n    return;\n",
    "CheckTaskbarNotices_LF"
) if "\r\n" not in text else replace_exact(
    text,
    "void Island::CheckTaskbarNotices() {\r\n",
    "void Island::CheckTaskbarNotices() {\r\n    return;\r\n",
    "CheckTaskbarNotices_CRLF"
)

# 5. Handle WM_APP_TRIGGER_LAUNCHER in Island::WndProc
nl = "\r\n" if "\r\n" in text else "\n"

# 4b. Avoid 0.8s continuous 60 FPS morphing animation on every 1s usageCpu/RAM/GPU tick
old_usage_anim = (
    f"        m_usageFrom[i] = shown;{nl}"
    f"        m_usageTo[i] = values[i];{nl}"
    f"        m_usageChangedAt[i] = shown < 0 || values[i] < 0 ? 0 : now;{nl}"
    f"    }}{nl}"
    f"    if (changed) {{{nl}"
    f"        StartAnimating();{nl}"
    f"        Render();{nl}"
    f"    }}"
)
new_usage_anim = (
    f"        m_usageFrom[i] = values[i];{nl}"
    f"        m_usageTo[i] = values[i];{nl}"
    f"        m_usageChangedAt[i] = 0;{nl}"
    f"    }}{nl}"
    f"    if (changed) {{{nl}"
    f"        Render();{nl}"
    f"    }}"
)
text = replace_exact(text, old_usage_anim, new_usage_anim, "OnUsage_NoContinuousAnim")

text = replace_exact(
    text,
    f"        case WM_APP_BADGES: {{{nl}",
    f"        case WM_APP_TRIGGER_LAUNCHER: {{{nl}"
    f"            if (m_minimized) {{{nl}"
    f"                SetMinimized(false);{nl}"
    f"            }}{nl}"
    f"            HideGearBubble();{nl}"
    f"            TogglePanel(m_launcherPanel, IslandItem::Launcher);{nl}"
    f"            return 0;{nl}"
    f"        }}{nl}{nl}"
    f"        case WM_APP_BADGES: {{{nl}",
    "WM_APP_TRIGGER_LAUNCHER_handler"
)

# 6. Force IsExplorerProcess() to return false & route taskbar/tray IPC to our own Shell_TrayWnd
old_is_exp = (
    f"bool IsExplorerProcess() {{{nl}"
    f"    WCHAR path[MAX_PATH];{nl}"
    f"    const DWORD length = GetModuleFileName(nullptr, path, ARRAYSIZE(path));{nl}"
    f"    if (!length || length == ARRAYSIZE(path)) {{{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    PCWSTR name = wcsrchr(path, L'\\\\');{nl}"
    f"    return _wcsicmp(name ? name + 1 : path, L\"explorer.exe\") == 0;{nl}"
    f"}}"
)
text = replace_exact(text, old_is_exp, f"bool IsExplorerProcess() {{{nl}    return false;{nl}}}", "IsExplorerProcess")

old_find_tb = (
    f"HWND FindTaskbarWnd() {{{nl}"
    f"    return FindWindow(L\"Shell_TrayWnd\", nullptr);{nl}"
    f"}}"
)
new_find_tb = (
    f"HWND FindTaskbarWnd() {{{nl}"
    f"    if (HWND own = OwnTaskbarWnd()) return own;{nl}"
    f"    return FindWindow(L\"Shell_TrayWnd\", nullptr);{nl}"
    f"}}"
)
text = replace_exact(text, old_find_tb, new_find_tb, "FindTaskbarWnd_PreferOwn")

text = replace_exact(
    text,
    f"    if (changed && !g_trayIconsSendPending.exchange(true)) {{{nl}"
    f"        if (HWND taskbar = FindWindow(L\"Shell_TrayWnd\", nullptr)) {{",
    f"    if (changed && !g_trayIconsSendPending.exchange(true)) {{{nl}"
    f"        if (HWND taskbar = OwnTaskbarWnd()) {{",
    "OnTrayNotify_UseOwnTaskbarWnd"
)

text = replace_exact(
    text,
    "    SendIpc(island, OwnTaskbarWnd(), kIpcTrayIcons,",
    "    HWND fromTray = OwnTaskbarWnd(); if (!fromTray) fromTray = FindTaskbarWnd(); SendIpc(island, fromTray, kIpcTrayIcons,",
    "SendTrayIcons_FallbackSender"
)

# 6b. Add File Explorer, Power actions (Sign out / Restart / Shutdown), and Run as Admin to Island App Launcher
old_start_launcher = (
    f"bool StartLauncherApp(const LauncherApp& app) {{{nl}"
    f"    const std::wstring target = L\"shell:AppsFolder\\\\\" + app.id;{nl}"
    f"    static const bool elevated = ProcessElevated(GetCurrentProcessId());{nl}"
    f"    if (elevated) {{{nl}"
    f"        return ShellExecuteAsUser(target);{nl}"
    f"    }}{nl}"
    f"    UserCommand command;{nl}"
    f"    command.target = target;{nl}"
    f"    return RunUserCommand(command);{nl}"
    f"}}"
)
new_start_launcher = (
    f"struct LauncherNormalArgs {{{nl}"
    f"    std::wstring file;{nl}"
    f"    std::wstring appsTarget;{nl}"
    f"}};{nl}{nl}"
    f"DWORD WINAPI RunNormalThreadProc(LPVOID param) {{{nl}"
    f"    std::unique_ptr<LauncherNormalArgs> a(static_cast<LauncherNormalArgs*>(param));{nl}"
    f"    if (!a) return 0;{nl}"
    f"    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);{nl}"
    f"    static const bool elevated = ProcessElevated(GetCurrentProcessId());{nl}"
    f"    bool ok = false;{nl}"
    f"    if (elevated) {{{nl}"
    f"        ok = ShellExecuteAsUser(a->appsTarget);{nl}"
    f"    }}{nl}"
    f"    if (!ok && !a->file.empty()) {{{nl}"
    f"        SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"        sei.fMask = SEE_MASK_HMONITOR;{nl}"
    f"        sei.hMonitor = MonitorFromPoint(POINT{{0, 0}}, MONITOR_DEFAULTTOPRIMARY);{nl}"
    f"        sei.lpVerb = L\"open\";{nl}"
    f"        sei.lpFile = a->file.c_str();{nl}"
    f"        sei.nShow = SW_SHOWNORMAL;{nl}"
    f"        ok = ShellExecuteExW(&sei) != FALSE;{nl}"
    f"    }}{nl}"
    f"    if (!ok && !a->appsTarget.empty()) {{{nl}"
    f"        SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"        sei.fMask = SEE_MASK_HMONITOR;{nl}"
    f"        sei.hMonitor = MonitorFromPoint(POINT{{0, 0}}, MONITOR_DEFAULTTOPRIMARY);{nl}"
    f"        sei.lpVerb = L\"open\";{nl}"
    f"        sei.lpFile = a->appsTarget.c_str();{nl}"
    f"        sei.nShow = SW_SHOWNORMAL;{nl}"
    f"        ShellExecuteExW(&sei);{nl}"
    f"    }}{nl}"
    f"    if (SUCCEEDED(com)) CoUninitialize();{nl}"
    f"    return 0;{nl}"
    f"}}{nl}{nl}"
    f"bool StartLauncherApp(const LauncherApp& app) {{{nl}"
    f"    auto* args = new LauncherNormalArgs{{app.file, L\"shell:AppsFolder\\\\\" + app.id}};{nl}"
    f"    HANDLE th = CreateThread(nullptr, 0, RunNormalThreadProc, args, 0, nullptr);{nl}"
    f"    if (!th) {{ delete args; return false; }}{nl}"
    f"    CloseHandle(th);{nl}"
    f"    return true;{nl}"
    f"}}"
) + nl + nl + (
    f"DWORD WINAPI RunAsAdminThreadProc(LPVOID param) {{{nl}"
    f"    std::unique_ptr<std::wstring> target(static_cast<std::wstring*>(param));{nl}"
    f"    if (!target || target->empty()) return 0;{nl}"
    f"    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);{nl}"
    f"    SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"    sei.lpVerb = L\"runas\";{nl}"
    f"    sei.lpFile = target->c_str();{nl}"
    f"    sei.nShow = SW_SHOWNORMAL;{nl}"
    f"    ShellExecuteExW(&sei);{nl}"
    f"    if (SUCCEEDED(com)) CoUninitialize();{nl}"
    f"    return 0;{nl}"
    f"}}"
    f"{nl}{nl}"
    f"bool StartLauncherAppAsAdmin(const LauncherApp& app) {{{nl}"
    f"    std::wstring target = !app.file.empty() ? app.file : (L\"shell:AppsFolder\\\\\" + app.id);{nl}"
    f"    if (target.empty()) return false;{nl}"
    f"    auto* copy = new std::wstring(std::move(target));{nl}"
    f"    HANDLE th = CreateThread(nullptr, 0, RunAsAdminThreadProc, copy, 0, nullptr);{nl}"
    f"    if (!th) {{ delete copy; return false; }}{nl}"
    f"    CloseHandle(th);{nl}"
    f"    return true;{nl}"
    f"}}"
    f"{nl}{nl}"
    f"void LauncherOpenExplorer() {{{nl}"
    f"    WCHAR mod[MAX_PATH]{{}};{nl}"
    f"    if (GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod)) > 0) {{{nl}"
    f"        if (WCHAR* slash = wcsrchr(mod, L'\\\\')) {{{nl}"
    f"            *(slash + 1) = L'\\0';{nl}"
    f"            std::wstring cand = std::wstring(mod) + L\"MacFinder.exe\";{nl}"
    f"            if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {{{nl}"
    f"                STARTUPINFOW si{{sizeof(si)}};{nl}"
    f"                PROCESS_INFORMATION pi{{}};{nl}"
    f"                if (CreateProcessW(cand.c_str(), nullptr, nullptr, nullptr, FALSE,{nl}"
    f"                                   CREATE_DEFAULT_ERROR_MODE, nullptr, mod, &si, &pi)) {{{nl}"
    f"                    CloseHandle(pi.hProcess);{nl}"
    f"                    CloseHandle(pi.hThread);{nl}"
    f"                    return;{nl}"
    f"                }}{nl}"
    f"                ShellExecuteW(nullptr, L\"open\", cand.c_str(), nullptr, mod, SW_SHOWNORMAL);{nl}"
    f"                return;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    ShellExecuteW(nullptr, L\"open\", L\"explorer.exe\", nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"}}"
    f"{nl}{nl}"
    f"void LauncherOpenSettings() {{{nl}"
    f"    ShellExecuteW(nullptr, L\"open\", L\"ms-settings:\", nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"}}"
    f"{nl}{nl}"
    f"void LauncherPowerAction(int kind) {{{nl}"
    f"    if (kind == 0) {{{nl}"
    f"        ExitWindowsEx(EWX_LOGOFF, 0);{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (kind == 3) {{{nl}"
    f"        if (HMODULE pm = LoadLibraryW(L\"powrprof.dll\")) {{{nl}"
    f"            using SetSuspendState_t = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);{nl}"
    f"            auto fn = reinterpret_cast<SetSuspendState_t>(GetProcAddress(pm, \"SetSuspendState\"));{nl}"
    f"            if (fn) fn(FALSE, FALSE, FALSE);{nl}"
    f"            FreeLibrary(pm);{nl}"
    f"        }}{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    WCHAR cmd[64];{nl}"
    f"    wcscpy_s(cmd, kind == 1 ? L\"shutdown.exe /r /t 0\" : L\"shutdown.exe /s /t 0\");{nl}"
    f"    STARTUPINFOW si{{sizeof(si)}};{nl}"
    f"    PROCESS_INFORMATION pi{{}};{nl}"
    f"    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {{{nl}"
    f"        CloseHandle(pi.hProcess);{nl}"
    f"        CloseHandle(pi.hThread);{nl}"
    f"    }}{nl}"
    f"}}"
)
text = replace_exact(text, old_start_launcher, new_start_launcher, "Launcher_AdminAndPowerHelpers")

text = replace_exact(
    text,
    f"    bool OnMouseUp(POINT pt) override {{{nl}"
    f"        const Hit hit = HitTest(pt);{nl}"
    f"        if (hit.entry < 0) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        const LauncherApp app = Entry(hit.entry);{nl}"
    f"        if (hit.part == Part::Star) {{{nl}"
    f"            ToggleFavorite(app.id);{nl}"
    f"        }} else if (hit.part == Part::Folder) {{{nl}"
    f"            // (Its program shown selected in Explorer.){nl}"
    f"            if (ShowFileInExplorer(app.file)) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"        }} else {{{nl}"
    f"            Open(hit.entry);{nl}"
    f"        }}{nl}"
    f"        return true;{nl}"
    f"    }}",
    f"    bool OnMouseUp(POINT pt) override {{{nl}"
    f"        const Hit hit = HitTest(pt);{nl}"
    f"        if (hit.part == Part::Explorer) {{{nl}"
    f"            Close();{nl}"
    f"            LauncherOpenExplorer();{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (hit.part == Part::Settings) {{{nl}"
    f"            Close();{nl}"
    f"            LauncherOpenSettings();{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (hit.part == Part::Logoff || hit.part == Part::Restart || hit.part == Part::Shutdown || hit.part == Part::Sleep) {{{nl}"
    f"            const int kind = hit.part == Part::Logoff ? 0 : (hit.part == Part::Restart ? 1 : (hit.part == Part::Sleep ? 3 : 2));{nl}"
    f"            Close();{nl}"
    f"            LauncherPowerAction(kind);{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (hit.entry < 0 || hit.entry >= (int)m_entries.size()) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        const DisplayEntry& ent = m_entries[hit.entry];{nl}"
    f"        if (ent.kind == EntryKind::FavSetting || ent.kind == EntryKind::SearchSetting) {{{nl}"
    f"            const auto& vec = (ent.kind == EntryKind::FavSetting) ? m_favSettings : m_settingResults;{nl}"
    f"            if (ent.index < vec.size()) {{{nl}"
    f"                if (hit.part == Part::Star) {{{nl}"
    f"                    ToggleFavorite(SettingFavoriteId(vec[ent.index]));{nl}"
    f"                }} else if (hit.part == Part::Admin && IsSettingAdminCapable(vec[ent.index])) {{{nl}"
    f"                    OpenAsAdmin(hit.entry);{nl}"
    f"                }} else {{{nl}"
    f"                    Open(hit.entry);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind == EntryKind::File) {{{nl}"
    f"            if (ent.index < m_fileResults.size()) {{{nl}"
    f"                if (hit.part == Part::Folder) {{{nl}"
    f"                    if (ShowFileInExplorer(m_fileResults[ent.index].path)) {{{nl}"
    f"                        Close();{nl}"
    f"                    }}{nl}"
    f"                }} else {{{nl}"
    f"                    Open(hit.entry);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        const LauncherApp app = AppOrProject(ent.index);{nl}"
    f"        if (hit.part == Part::Star && app.project.empty()) {{{nl}"
    f"            ToggleFavorite(app.id);{nl}"
    f"        }} else if (hit.part == Part::Folder) {{{nl}"
    f"            if (ShowFileInExplorer(app.file)) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"        }} else if (hit.part == Part::Admin && app.project.empty()) {{{nl}"
    f"            OpenAsAdmin(hit.entry);{nl}"
    f"        }} else {{{nl}"
    f"            Open(hit.entry);{nl}"
    f"        }}{nl}"
    f"        return true;{nl}"
    f"    }}",
    "Launcher_OnMouseUp"
)

old_onkey_end = (
    f"        const std::wstring before = m_query;{nl}"
    f"        const bool taken = EditTextKey(m_query, m_queryEdit, key);{nl}"
    f"        if (taken && m_query != before) {{{nl}"
    f"            Filter(false);{nl}"
    f"        }}{nl}"
    f"        return taken;{nl}"
    f"    }}{nl}"
    f"    bool OnChar(WCHAR c) override {{{nl}"
    f"        if (c == L'\\r' || c == 0x0A) {{{nl}"
    f"            Open(m_selected);{nl}"
    f"            return true;{nl}"
    f"        }}"
)
new_onkey_end = (
    f"        if (key == VK_RETURN && (GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_SHIFT) < 0)) {{{nl}"
    f"            OpenAsAdmin(m_selected);{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        const std::wstring before = m_query;{nl}"
    f"        const bool taken = EditTextKey(m_query, m_queryEdit, key);{nl}"
    f"        if (taken && m_query != before) {{{nl}"
    f"            Filter(false);{nl}"
    f"        }}{nl}"
    f"        return taken;{nl}"
    f"    }}{nl}"
    f"    bool OnChar(WCHAR c) override {{{nl}"
    f"        if (c == L'\\r' || c == 0x0A) {{{nl}"
    f"            if ((GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_SHIFT) < 0)) {{{nl}"
    f"                OpenAsAdmin(m_selected);{nl}"
    f"            }} else {{{nl}"
    f"                Open(m_selected);{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}"
)
text = replace_exact(text, old_onkey_end, new_onkey_end, "Launcher_CtrlShiftEnterAdmin")

old_part_row = (
    f"    enum class Part {{ None, Row, Star, Folder }};{nl}"
    f"    struct Hit {{{nl}"
    f"        Part part = Part::None;{nl}"
    f"        int entry = -1;{nl}"
    f"        bool operator==(const Hit&) const = default;{nl}"
    f"    }};{nl}"
    f"    struct Row {{{nl}"
    f"        // Its place in m_shown.{nl}"
    f"        int entry;{nl}"
    f"        D2D1_RECT_F rect;{nl}"
    f"        D2D1_RECT_F star;{nl}"
    f"        D2D1_RECT_F folder;{nl}"
    f"    }};"
)
new_part_row = (
    f"    enum class Part {{ None, Row, Star, Folder, Admin, Explorer, Settings, Sleep, Logoff, Restart, Shutdown }};{nl}"
    f"    struct Hit {{{nl}"
    f"        Part part = Part::None;{nl}"
    f"        int entry = -1;{nl}"
    f"        bool operator==(const Hit&) const = default;{nl}"
    f"    }};{nl}"
    f"    struct Row {{{nl}"
    f"        // Its place in m_shown.{nl}"
    f"        int entry;{nl}"
    f"        D2D1_RECT_F rect;{nl}"
    f"        D2D1_RECT_F star;{nl}"
    f"        D2D1_RECT_F folder;{nl}"
    f"        D2D1_RECT_F admin;{nl}"
    f"    }};"
)
text = replace_exact(text, old_part_row, new_part_row, "Launcher_PartAndRow")

# Launcher_OpenAsAdmin, Launcher_LayoutAndHitTest, Launcher_FooterFields, and Launcher_DrawFooter
# are applied in single-pass v4.0.0 patches below alongside settings/file search & recent projects.

# 6b2. Filter manual/document shortcuts out of Launcher Apps list & add on-demand file search
text = replace_exact(
    text,
    f"constexpr UINT WM_APP_LAUNCHER_LIST = WM_APP + 120;",
    f"constexpr UINT WM_APP_LAUNCHER_LIST = WM_APP + 120;{nl}"
    f"constexpr UINT WM_APP_LAUNCHER_FILES = WM_APP + 121;{nl}"
    f"constexpr UINT_PTR kLauncherFileSearchTimerId = 41;",
    "Launcher_FileSearchMessages"
)

text = replace_exact(
    text,
    f"DWORD WINAPI LauncherListThreadProc(LPVOID parameter) {{",
    f"int LauncherUiLangCode() {{{nl}"
    f"    const TextLanguage lang = IslandTextLanguage();{nl}"
    f"    if (lang == TextLanguage::French) return 1;{nl}"
    f"    if (lang == TextLanguage::Chinese || lang == TextLanguage::TraditionalChinese) return 2;{nl}"
    f"    return 0;{nl}"
    f"}}{nl}{nl}"
    f"PCWSTR LauncherLangPick(PCWSTR en, PCWSTR fr, PCWSTR zh) {{{nl}"
    f"    const int code = LauncherUiLangCode();{nl}"
    f"    return code == 1 ? fr : (code == 2 ? zh : en);{nl}"
    f"}}{nl}{nl}"
    f"struct LauncherSettingLaunch {{{nl}"
    f"    std::wstring target;{nl}"
    f"    std::wstring args;{nl}"
    f"    bool asAdmin = false;{nl}"
    f"}};{nl}{nl}"
    f"bool IsSettingAdminCapable(const WH_SETTING_SEARCH_HIT& hit) {{{nl}"
    f"    if (!hit.target[0]) return false;{nl}"
    f"    PCWSTR ext = PathFindExtensionW(hit.target);{nl}"
    f"    if (!ext || !ext[0]) return false;{nl}"
    f"    return _wcsicmp(ext, L\".exe\") == 0 || _wcsicmp(ext, L\".msc\") == 0;{nl}"
    f"}}{nl}{nl}"
    f"DWORD WINAPI OpenLauncherSettingThreadProc(LPVOID param) {{{nl}"
    f"    std::unique_ptr<LauncherSettingLaunch> item(static_cast<LauncherSettingLaunch*>(param));{nl}"
    f"    if (!item || item->target.empty()) return 0;{nl}"
    f"    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);{nl}"
    f"    SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"    sei.fMask = SEE_MASK_HMONITOR;{nl}"
    f"    sei.hMonitor = MonitorFromPoint(POINT{{0, 0}}, MONITOR_DEFAULTTOPRIMARY);{nl}"
    f"    sei.lpVerb = item->asAdmin ? L\"runas\" : L\"open\";{nl}"
    f"    sei.lpFile = item->target.c_str();{nl}"
    f"    sei.lpParameters = item->args.empty() ? nullptr : item->args.c_str();{nl}"
    f"    sei.nShow = SW_SHOWNORMAL;{nl}"
    f"    ShellExecuteExW(&sei);{nl}"
    f"    if (SUCCEEDED(com)) CoUninitialize();{nl}"
    f"    return 0;{nl}"
    f"}}{nl}{nl}"
    f"bool OpenLauncherSetting(const WH_SETTING_SEARCH_HIT& hit, bool asAdmin = false) {{{nl}"
    f"    if (!hit.target[0]) return false;{nl}"
    f"    auto* item = new LauncherSettingLaunch{{hit.target, hit.args, asAdmin}};{nl}"
    f"    HANDLE th = CreateThread(nullptr, 0, OpenLauncherSettingThreadProc, item, 0, nullptr);{nl}"
    f"    if (!th) {{ delete item; return false; }}{nl}"
    f"    CloseHandle(th);{nl}"
    f"    return true;{nl}"
    f"}}{nl}{nl}"
    f"bool IsLauncherDocumentFile(const std::wstring& path) {{{nl}"
    f"    if (path.empty()) return false;{nl}"
    f"    PCWSTR ext = PathFindExtensionW(path.c_str());{nl}"
    f"    if (!ext || !ext[0]) return false;{nl}"
    f"    for (PCWSTR docExt : {{L\".pdf\", L\".chm\", L\".hlp\", L\".htm\", L\".html\",{nl}"
    f"                          L\".txt\", L\".rtf\", L\".md\", L\".doc\", L\".docx\"}}) {{{nl}"
    f"        if (_wcsicmp(ext, docExt) == 0) return true;{nl}"
    f"    }}{nl}"
    f"    return false;{nl}"
    f"}}{nl}{nl}"
    f"struct LauncherFileJob {{{nl}"
    f"    HWND panel;{nl}"
    f"    LONG gen;{nl}"
    f"    std::wstring query;{nl}"
    f"    std::shared_ptr<volatile LONG> cancelGen;{nl}"
    f"    std::vector<WH_FILE_SEARCH_HIT> hits;{nl}"
    f"}};{nl}{nl}"
    f"DWORD WINAPI LauncherFileSearchThreadProc(LPVOID param) {{{nl}"
    f"    std::unique_ptr<LauncherFileJob> job(static_cast<LauncherFileJob*>(param));{nl}"
    f"    if (!job) return 0;{nl}"
    f"    std::vector<WH_FILE_SEARCH_HIT> buf(20);{nl}"
    f"    size_t n = WhShim_SearchFiles({nl}"
    f"        job->query.c_str(), job->cancelGen.get(), job->gen, buf.data(), buf.size());{nl}"
    f"    buf.resize(n);{nl}"
    f"    job->hits = std::move(buf);{nl}"
    f"    if (job->panel && IsWindow(job->panel) &&{nl}"
    f"        PostMessage(job->panel, WM_APP_LAUNCHER_FILES, 0, (LPARAM)job.get())) {{{nl}"
    f"        job.release();{nl}"
    f"    }}{nl}"
    f"    return 0;{nl}"
    f"}}{nl}{nl}"
    f"DWORD WINAPI OpenLauncherFileThreadProc(LPVOID param) {{{nl}"
    f"    std::unique_ptr<std::wstring> path(static_cast<std::wstring*>(param));{nl}"
    f"    if (!path || path->empty()) return 0;{nl}"
    f"    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);{nl}"
    f"    const DWORD attr = GetFileAttributesW(path->c_str());{nl}"
    f"    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {{{nl}"
    f"        if (LaunchSiblingMacFinder(L\"\\\"\" + *path + L\"\\\"\")) {{{nl}"
    f"            if (SUCCEEDED(com)) CoUninitialize();{nl}"
    f"            return 0;{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"    sei.fMask = SEE_MASK_HMONITOR;{nl}"
    f"    sei.hMonitor = MonitorFromPoint(POINT{{0, 0}}, MONITOR_DEFAULTTOPRIMARY);{nl}"
    f"    sei.lpVerb = L\"open\";{nl}"
    f"    sei.lpFile = path->c_str();{nl}"
    f"    sei.nShow = SW_SHOWNORMAL;{nl}"
    f"    ShellExecuteExW(&sei);{nl}"
    f"    if (SUCCEEDED(com)) CoUninitialize();{nl}"
    f"    return 0;{nl}"
    f"}}{nl}{nl}"
    f"bool OpenLauncherFilePath(const std::wstring& path) {{{nl}"
    f"    if (path.empty()) return false;{nl}"
    f"    auto* copy = new std::wstring(path);{nl}"
    f"    HANDLE th = CreateThread(nullptr, 0, OpenLauncherFileThreadProc, copy, 0, nullptr);{nl}"
    f"    if (!th) {{ delete copy; return false; }}{nl}"
    f"    CloseHandle(th);{nl}"
    f"    return true;{nl}"
    f"}}{nl}{nl}"
    f"DWORD WINAPI LauncherListThreadProc(LPVOID parameter) {{",
    "Launcher_DocHelperAndFileThread"
)

text = replace_exact(
    text,
    f"                if (!app.name.empty() && !app.id.empty()) {{{nl}"
    f"                    job->apps.push_back(std::move(app));{nl}"
    f"                }}",
    f"                if (!app.name.empty() && !app.id.empty() &&{nl}"
    f"                    !IsLauncherDocumentFile(app.file) && !IsLauncherDocumentFile(app.id)) {{{nl}"
    f"                    job->apps.push_back(std::move(app));{nl}"
    f"                }}",
    "Launcher_SkipDocumentApps"
)

# Fallback: if FOLDERID_AppsFolder returned 0 apps (e.g. fresh --shell boot
# before explorer.exe initialized AppsFolder), scan Start Menu .lnk shortcuts,
# and never cache an empty m_readAt scan.
text = replace_exact(
    text,
    f"    std::stable_sort(job->apps.begin(), job->apps.end(),{nl}"
    f"                     [](const LauncherApp& a, const LauncherApp& b) {{{nl}"
    f"                         return LauncherNameBefore(a.name, b.name);{nl}"
    f"                     }});",
    f"    if (job->readApps && job->apps.empty() && !*job->stop) {{{nl}"
    f"        constexpr GUID kLnkCommonPrograms = {{{nl}"
    f"            0x0139D44E, 0x6AFE, 0x49F2, {{0x86, 0x90, 0x3D, 0xAF, 0xCA, 0xE6, 0xFF, 0xB8}}}};{nl}"
    f"        constexpr GUID kLnkUserPrograms = {{{nl}"
    f"            0xA77F5D77, 0x2E2B, 0x44C3, {{0xA6, 0xA2, 0xAB, 0xA6, 0x01, 0x05, 0x4A, 0x51}}}};{nl}"
    f"        std::vector<std::wstring> seenNames;{nl}"
    f"        auto skipStem = [](const std::wstring& lower) {{{nl}"
    f"            static constexpr PCWSTR kSkip[] = {{{nl}"
    f"                L\"uninstall\", L\"d\\u00e9sinstaller\", L\"desinstaller\", L\"readme\",{nl}"
    f"                L\"lisez-moi\", L\"help\", L\"aide\", L\"documentation\", L\"website\", L\"license\"{nl}"
    f"            }};{nl}"
    f"            for (PCWSTR w : kSkip) {{{nl}"
    f"                if (lower.find(w) != std::wstring::npos) return true;{nl}"
    f"            }}{nl}"
    f"            return false;{nl}"
    f"        }};{nl}"
    f"        auto scanDir = [&](auto& self, const std::wstring& dir, int depth) -> void {{{nl}"
    f"            if (depth > 4 || *job->stop) return;{nl}"
    f"            WIN32_FIND_DATAW fd{{}};{nl}"
    f"            HANDLE hFind = FindFirstFileW((dir + L\"\\\\*\").c_str(), &fd);{nl}"
    f"            if (hFind == INVALID_HANDLE_VALUE) return;{nl}"
    f"            do {{{nl}"
    f"                if (*job->stop) break;{nl}"
    f"                if (wcscmp(fd.cFileName, L\".\") == 0 || wcscmp(fd.cFileName, L\"..\") == 0) continue;{nl}"
    f"                std::wstring full = dir + L\"\\\\\" + fd.cFileName;{nl}"
    f"                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {{{nl}"
    f"                    self(self, full, depth + 1);{nl}"
    f"                    continue;{nl}"
    f"                }}{nl}"
    f"                std::wstring name = fd.cFileName;{nl}"
    f"                if (name.size() <= 4) continue;{nl}"
    f"                std::wstring ext = name.substr(name.size() - 4);{nl}"
    f"                for (auto& ch : ext) ch = (WCHAR)towlower(ch);{nl}"
    f"                if (ext != L\".lnk\") continue;{nl}"
    f"                std::wstring stem = name.substr(0, name.size() - 4);{nl}"
    f"                std::wstring lower = stem;{nl}"
    f"                for (auto& ch : lower) ch = (WCHAR)towlower(ch);{nl}"
    f"                if (stem.empty() || skipStem(lower)) continue;{nl}"
    f"                if (std::find(seenNames.begin(), seenNames.end(), lower) != seenNames.end()) continue;{nl}"
    f"                seenNames.push_back(std::move(lower));{nl}"
    f"                LauncherApp app;{nl}"
    f"                app.name = std::move(stem);{nl}"
    f"                app.id = full;{nl}"
    f"                app.file = std::move(full);{nl}"
    f"                job->apps.push_back(std::move(app));{nl}"
    f"            }} while (FindNextFileW(hFind, &fd));{nl}"
    f"            FindClose(hFind);{nl}"
    f"        }};{nl}"
    f"        for (const GUID& known : {{kLnkCommonPrograms, kLnkUserPrograms}}) {{{nl}"
    f"            PWSTR path = nullptr;{nl}"
    f"            if (SUCCEEDED(SHGetKnownFolderPath(known, 0, nullptr, &path)) && path) {{{nl}"
    f"                std::wstring rootDir(path);{nl}"
    f"                CoTaskMemFree(path);{nl}"
    f"                scanDir(scanDir, rootDir, 0);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    std::stable_sort(job->apps.begin(), job->apps.end(),{nl}"
    f"                     [](const LauncherApp& a, const LauncherApp& b) {{{nl}"
    f"                         return LauncherNameBefore(a.name, b.name);{nl}"
    f"                     }});",
    "Launcher_StartMenuLnkFallback"
)

text = replace_exact(
    text,
    f"        if (job->readApps) {{{nl}"
    f"            m_readAt = now;{nl}"
    f"            m_apps = std::move(job->apps);{nl}"
    f"        }}",
    f"        if (job->readApps) {{{nl}"
    f"            if (!job->apps.empty()) m_readAt = now;{nl}"
    f"            m_apps = std::move(job->apps);{nl}"
    f"        }}",
    "Launcher_DoNotCacheEmptyApps"
)

text = replace_exact(
    text,
    f"    void Prepare(float scale) override {{{nl}"
    f"        Wic();{nl}"
    f"        if (scale != m_iconScale) {{{nl}"
    f"            m_iconScale = scale;{nl}"
    f"            m_icons.ForgetBitmaps();{nl}"
    f"        }}{nl}"
    f"        PrepareFormats(scale);{nl}"
    f"        Layout();{nl}"
    f"    }}{nl}{nl}"
    f"    void OnOpen() override {{{nl}"
    f"        m_icons.ForgetBitmaps();{nl}"
    f"        m_icons.ForgetFailed();{nl}"
    f"        m_query.clear();{nl}"
    f"        m_queryEdit.Reset();{nl}"
    f"        m_hover = {{}};{nl}"
    f"        m_favorites = ParseLauncherFavorites(GetWholeStringValue({nl}"
    f"            UserValueName(kLauncherFavoritesName).c_str(), 4096));{nl}"
    f"        g_lastTyped = NowSeconds();{nl}"
    f"        if (!g_settings.islandLauncherRecent) {{{nl}"
    f"            m_projects.clear();{nl}"
    f"            m_projectsAt = 0;{nl}"
    f"        }}{nl}"
    f"        ReadList();{nl}"
    f"        Filter(false);{nl}"
    f"    }}",
    f"    void Prepare(float scale) override {{{nl}"
    f"        Wic();{nl}"
    f"        if (scale != m_iconScale) {{{nl}"
    f"            m_iconScale = scale;{nl}"
    f"            m_icons.ForgetBitmaps();{nl}"
    f"            m_fileTypeIcons.clear();{nl}"
    f"        }}{nl}"
    f"        PrepareFormats(scale);{nl}"
    f"        Layout();{nl}"
    f"    }}{nl}{nl}"
    f"    void OnOpen() override {{{nl}"
    f"        m_icons.ForgetBitmaps();{nl}"
    f"        m_icons.ForgetFailed();{nl}"
    f"        m_fileTypeIcons.clear();{nl}"
    f"        m_favSettings.clear();{nl}"
    f"        m_settingResults.clear();{nl}"
    f"        m_fileResults.clear();{nl}"
    f"        m_entries.clear();{nl}"
    f"        m_fileSearching = false;{nl}"
    f"        InterlockedIncrement(m_fileSearchGen.get());{nl}"
    f"        m_query.clear();{nl}"
    f"        m_queryEdit.Reset();{nl}"
    f"        m_hover = {{}};{nl}"
    f"        m_favorites = ParseLauncherFavorites(GetWholeStringValue({nl}"
    f"            UserValueName(kLauncherFavoritesName).c_str(), 4096));{nl}"
    f"        g_lastTyped = NowSeconds();{nl}"
    f"        if (!g_settings.islandLauncherRecent) {{{nl}"
    f"            m_projects.clear();{nl}"
    f"            m_projectsAt = 0;{nl}"
    f"        }}{nl}"
    f"        ReadList();{nl}"
    f"        Filter(false);{nl}"
    f"    }}{nl}{nl}"
    f"    void OnClose() override {{{nl}"
    f"        if (m_hwnd) KillTimer(m_hwnd, kLauncherFileSearchTimerId);{nl}"
    f"        InterlockedIncrement(m_fileSearchGen.get());{nl}"
    f"        m_favSettings.clear();{nl}"
    f"        m_settingResults.clear();{nl}"
    f"        m_fileResults.clear();{nl}"
    f"        m_entries.clear();{nl}"
    f"        m_fileSearching = false;{nl}"
    f"        m_fileTypeIcons.clear();{nl}"
    f"    }}",
    "Launcher_PrepareAndOpenClose"
)

text = replace_exact(
    text,
    f"                                     : (int)m_shown.size() - 1);",
    f"                                     : (int)TotalShown() - 1);",
    "Launcher_OnKeyEndFiles"
)

text = replace_exact(
    text,
    f"    bool AnimateContents(double dt) override {{{nl}"
    f"        const bool scrolling = m_scroll.Animate(dt);{nl}"
    f"        return AnimateTyping(true, scrolling);{nl}"
    f"    }}{nl}"
    f"    // The list read (the first time, it comes in), and an icon made.{nl}"
    f"    bool OnAppMessage(UINT msg, WPARAM, LPARAM lParam) override {{{nl}"
    f"        if (msg == WM_APP_FILE_THUMBNAIL) {{{nl}"
    f"            m_icons.Take(lParam);{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (msg != WM_APP_LAUNCHER_LIST) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}",
    f"    bool OnTimer(UINT_PTR id) override {{{nl}"
    f"        if (id != kLauncherFileSearchTimerId) return false;{nl}"
    f"        if (m_hwnd) KillTimer(m_hwnd, kLauncherFileSearchTimerId);{nl}"
    f"        const size_t a = m_query.find_first_not_of(L' ');{nl}"
    f"        if (a == std::wstring::npos) return false;{nl}"
    f"        const size_t b = m_query.find_last_not_of(L' ');{nl}"
    f"        std::wstring q = m_query.substr(a, b - a + 1);{nl}"
    f"        if (q.size() < 2) {{{nl}"
    f"            m_fileResults.clear();{nl}"
    f"            m_fileSearching = false;{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        const LONG gen = InterlockedCompareExchange(m_fileSearchGen.get(), 0, 0);{nl}"
    f"        auto* job = new LauncherFileJob{{m_hwnd, gen, std::move(q), m_fileSearchGen, {{}}}};{nl}"
    f"        HANDLE th = CreateThread(nullptr, 0, LauncherFileSearchThreadProc, job, 0, nullptr);{nl}"
    f"        if (!th) {{{nl}"
    f"            delete job;{nl}"
    f"            m_fileSearching = false;{nl}"
    f"        }} else {{{nl}"
    f"            CloseHandle(th);{nl}"
    f"        }}{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    bool AnimateContents(double dt) override {{{nl}"
    f"        const bool scrolling = m_scroll.Animate(dt);{nl}"
    f"        return AnimateTyping(true, scrolling);{nl}"
    f"    }}{nl}"
    f"    // The list read (the first time, it comes in), and an icon made.{nl}"
    f"    bool OnAppMessage(UINT msg, WPARAM, LPARAM lParam) override {{{nl}"
    f"        if (msg == WM_APP_FILE_THUMBNAIL) {{{nl}"
    f"            m_icons.Take(lParam);{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (msg == WM_APP_LAUNCHER_FILES) {{{nl}"
    f"            std::unique_ptr<LauncherFileJob> job((LauncherFileJob*)lParam);{nl}"
    f"            const LONG curGen = InterlockedCompareExchange(m_fileSearchGen.get(), 0, 0);{nl}"
    f"            if (job && job->gen == curGen) {{{nl}"
    f"                m_fileSearching = false;{nl}"
    f"                m_fileResults = std::move(job->hits);{nl}"
    f"                RebuildEntries();{nl}"
    f"                m_selected = std::clamp(m_selected, 0, std::max(0, (int)TotalShown() - 1));{nl}"
    f"                Layout();{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        if (msg != WM_APP_LAUNCHER_LIST) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}",
    "Launcher_OnTimerAndFilesMsg"
)

text = replace_exact(
    text,
    f"        m_icons.Stop();{nl}"
    f"        m_apps.clear();{nl}"
    f"        m_shown.clear();{nl}"
    f"        m_rows.clear();{nl}"
    f"        m_headers.clear();{nl}"
    f"        m_favoritesShown = 0;{nl}"
    f"        m_readAt = 0;{nl}"
    f"        m_projects.clear();{nl}"
    f"        m_projectsShown = 0;{nl}"
    f"        m_projectsAt = 0;{nl}"
    f"    }}{nl}{nl}"
    f"    // The rows for what's typed (`keepPlace`: a star clicked, the list stays{nl}"
    f"    // where it is; otherwise back to its top, the first one chosen).{nl}"
    f"    void Filter(bool keepPlace) {{{nl}"
    f"        m_shown ={nl}"
    f"            LauncherResults(m_apps, m_favorites, m_query, &m_favoritesShown);{nl}"
    f"        // (The recent projects, after the apps in m_projects: first of the{nl}"
    f"        // list with nothing typed, last of it when what's typed is in their{nl}"
    f"        // name.){nl}"
    f"        m_projectsShown = 0;{nl}"
    f"        if (g_settings.islandLauncherRecent) {{{nl}"
    f"            std::vector<size_t> projects;{nl}"
    f"            for (size_t i = 0; i < m_projects.size(); i++) {{{nl}"
    f"                if (!Typed() || MatchesSearch(m_projects[i].name, m_query)) {{{nl}"
    f"                    projects.push_back(m_apps.size() + i);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (Typed()) {{{nl}"
    f"                m_shown.insert(m_shown.end(), projects.begin(),{nl}"
    f"                               projects.end());{nl}"
    f"            }} else {{{nl}"
    f"                m_projectsShown = projects.size();{nl}"
    f"                m_shown.insert(m_shown.begin(), projects.begin(),{nl}"
    f"                               projects.end());{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        if (!keepPlace) {{{nl}"
    f"            m_selected = 0;{nl}"
    f"            m_hover = {{}};{nl}"
    f"            m_scroll.Reset();{nl}"
    f"        }}{nl}"
    f"        m_selected ={nl}"
    f"            std::clamp(m_selected, 0, std::max(0, (int)m_shown.size() - 1));{nl}"
    f"        Layout();{nl}"
    f"    }}",
    f"        if (m_hwnd) KillTimer(m_hwnd, kLauncherFileSearchTimerId);{nl}"
    f"        InterlockedIncrement(m_fileSearchGen.get());{nl}"
    f"        while (m_hwnd && PeekMessage(&msg, m_hwnd, WM_APP_LAUNCHER_FILES,{nl}"
    f"                                     WM_APP_LAUNCHER_FILES, PM_REMOVE)) {{{nl}"
    f"            delete (LauncherFileJob*)msg.lParam;{nl}"
    f"        }}{nl}"
    f"        m_icons.Stop();{nl}"
    f"        m_fileTypeIcons.clear();{nl}"
    f"        m_apps.clear();{nl}"
    f"        m_shown.clear();{nl}"
    f"        m_favSettings.clear();{nl}"
    f"        m_settingResults.clear();{nl}"
    f"        m_fileResults.clear();{nl}"
    f"        m_entries.clear();{nl}"
    f"        m_fileSearching = false;{nl}"
    f"        m_rows.clear();{nl}"
    f"        m_headers.clear();{nl}"
    f"        m_favoritesShown = 0;{nl}"
    f"        m_readAt = 0;{nl}"
    f"        m_projects.clear();{nl}"
    f"        m_projectsShown = 0;{nl}"
    f"        m_projectsAt = 0;{nl}"
    f"    }}{nl}{nl}"
    f"    // The rows for what's typed (`keepPlace`: a star clicked, the list stays{nl}"
    f"    // where it is; otherwise back to its top, the first one chosen).{nl}"
    f"    void Filter(bool keepPlace) {{{nl}"
    f"        m_shown ={nl}"
    f"            LauncherResults(m_apps, m_favorites, m_query, &m_favoritesShown);{nl}"
    f"        m_projectsShown = 0;{nl}"
    f"        if (g_settings.islandLauncherRecent) {{{nl}"
    f"            std::vector<size_t> projects;{nl}"
    f"            for (size_t i = 0; i < m_projects.size(); i++) {{{nl}"
    f"                if (!Typed() || MatchesSearch(m_projects[i].name, m_query)) {{{nl}"
    f"                    projects.push_back(m_apps.size() + i);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (Typed()) {{{nl}"
    f"                m_shown.insert(m_shown.end(), projects.begin(),{nl}"
    f"                               projects.end());{nl}"
    f"            }} else {{{nl}"
    f"                m_projectsShown = projects.size();{nl}"
    f"                m_shown.insert(m_shown.begin(), projects.begin(),{nl}"
    f"                               projects.end());{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        RebuildFavSettings();{nl}"
    f"        if (!Typed()) {{{nl}"
    f"            m_settingResults.clear();{nl}"
    f"        }} else if (!keepPlace) {{{nl}"
    f"            WH_SETTING_SEARCH_HIT sBuf[6]{{}};{nl}"
    f"            const size_t sn = WhShim_SearchSettings(m_query.c_str(), LauncherUiLangCode(), sBuf, 6);{nl}"
    f"            m_settingResults.assign(sBuf, sBuf + sn);{nl}"
    f"        }}{nl}"
    f"        if (!keepPlace) {{{nl}"
    f"            m_selected = 0;{nl}"
    f"            m_hover = {{}};{nl}"
    f"            m_scroll.Reset();{nl}"
    f"            InterlockedIncrement(m_fileSearchGen.get());{nl}"
    f"            const size_t first = m_query.find_first_not_of(L' ');{nl}"
    f"            const size_t last = (first == std::wstring::npos) ? 0 : m_query.find_last_not_of(L' ');{nl}"
    f"            const size_t qLen = (first == std::wstring::npos) ? 0 : (last - first + 1);{nl}"
    f"            if (qLen < 2) {{{nl}"
    f"                if (m_hwnd) KillTimer(m_hwnd, kLauncherFileSearchTimerId);{nl}"
    f"                m_fileResults.clear();{nl}"
    f"                m_fileSearching = false;{nl}"
    f"            }} else {{{nl}"
    f"                m_fileSearching = true;{nl}"
    f"                if (m_hwnd) SetTimer(m_hwnd, kLauncherFileSearchTimerId, 85, nullptr);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        RebuildEntries();{nl}"
    f"        m_selected ={nl}"
    f"            std::clamp(m_selected, 0, std::max(0, (int)TotalShown() - 1));{nl}"
    f"        Layout();{nl}"
    f"    }}",
    "Launcher_ForgetAndFilterFiles"
)

text = replace_exact(
    text,
    f"    void Open(int entry) {{{nl}"
    f"        if (entry < 0 || entry >= (int)m_shown.size()) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (StartLauncherEntry(Entry(entry))) {{{nl}"
    f"            Close();{nl}"
    f"        }} else {{{nl}"
    f"            IslandLog(L\"An app of the launcher couldn't start\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}{nl}"
    f"    // Another row chosen (within the list) and brought into view (the{nl}"
    f"    // first one with its section's name over it).{nl}"
    f"    void Select(int entry) {{{nl}"
    f"        m_selected = std::clamp(entry, 0, (int)m_shown.size() - 1);",
    f"    void Open(int entry) {{{nl}"
    f"        if (entry < 0 || entry >= (int)m_entries.size()) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        const DisplayEntry& ent = m_entries[entry];{nl}"
    f"        if (ent.kind == EntryKind::FavSetting) {{{nl}"
    f"            if (ent.index < m_favSettings.size() && OpenLauncherSetting(m_favSettings[ent.index])) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind == EntryKind::SearchSetting) {{{nl}"
    f"            if (ent.index < m_settingResults.size() && OpenLauncherSetting(m_settingResults[ent.index])) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind == EntryKind::File) {{{nl}"
    f"            if (ent.index < m_fileResults.size() && OpenLauncherFilePath(m_fileResults[ent.index].path)) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (StartLauncherEntry(AppOrProject(ent.index))) {{{nl}"
    f"            Close();{nl}"
    f"        }} else {{{nl}"
    f"            IslandLog(L\"An app of the launcher couldn't start\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    void OpenAsAdmin(int entry) {{{nl}"
    f"        if (entry < 0 || entry >= (int)m_entries.size()) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        const DisplayEntry& ent = m_entries[entry];{nl}"
    f"        if (ent.kind == EntryKind::FavSetting) {{{nl}"
    f"            if (ent.index < m_favSettings.size() &&{nl}"
    f"                OpenLauncherSetting(m_favSettings[ent.index], IsSettingAdminCapable(m_favSettings[ent.index]))) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind == EntryKind::SearchSetting) {{{nl}"
    f"            if (ent.index < m_settingResults.size() &&{nl}"
    f"                OpenLauncherSetting(m_settingResults[ent.index], IsSettingAdminCapable(m_settingResults[ent.index]))) {{{nl}"
    f"                Close();{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind != EntryKind::App || !AppOrProject(ent.index).project.empty()) {{{nl}"
    f"            Open(entry);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (StartLauncherAppAsAdmin(AppOrProject(ent.index))) {{{nl}"
    f"            Close();{nl}"
    f"        }}{nl}"
    f"    }}{nl}{nl}"
    f"    // Another row chosen (within the list) and brought into view (the{nl}"
    f"    // first one with its section's name over it).{nl}"
    f"    void Select(int entry) {{{nl}"
    f"        m_selected = std::clamp(entry, 0, std::max(0, (int)TotalShown() - 1));",
    "Launcher_OpenAndSelectFiles"
)

text = replace_exact(
    text,
    f"        for (size_t i = 0; i < m_shown.size(); i++) {{{nl}"
    f"            // (With nothing typed: the recent projects' name over theirs,{nl}"
    f"            // if any, the favorites' over theirs, if any, then \"All apps\".){nl}"
    f"            const int section ={nl}"
    f"                typed                                          ? -1{nl}"
    f"                : m_projectsShown > 0 && i == 0                ? 2{nl}"
    f"                : m_favoritesShown > 0 && i == m_projectsShown ? 1{nl}"
    f"                : i == m_projectsShown + m_favoritesShown      ? 0{nl}"
    f"                                                               : -1;{nl}"
    f"            if (section >= 0) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding,{nl}"
    f"                                      listY + header}},{nl}"
    f"                                     section}});{nl}"
    f"                listY += header;{nl}"
    f"            }}{nl}"
    f"            const D2D1_RECT_F rect{{padding, listY, width - padding,{nl}"
    f"                                   listY + rowHeight}};{nl}"
    f"            const float middle = listY + rowHeight / 2;{nl}"
    f"            const float right = rect.right - std::round(6 * s);{nl}"
    f"            const D2D1_RECT_F star{{right - button, middle - button / 2, right,{nl}"
    f"                                   middle + button / 2}};{nl}"
    f"            const float gap = std::round(2 * s);{nl}"
    f"            const D2D1_RECT_F folder{{star.left - gap - button, star.top,{nl}"
    f"                                     star.left - gap, star.bottom}};{nl}"
    f"            m_rows.push_back({{(int)i, rect, star, folder}});{nl}"
    f"            listY += rowHeight;{nl}"
    f"        }}{nl}"
    f"        // (As tall whatever is typed, so the panel doesn't jump while{nl}"
    f"        // typing; up to the room the screen has.){nl}"
    f"        const float room ={nl}"
    f"            std::max(std::round(160 * s),{nl}"
    f"                     std::min(std::round(440 * s),{nl}"
    f"                              ListMaxHeight() - y - padding));{nl}"
    f"        m_listViewport = {{0, y, width, y + room}};{nl}"
    f"        m_scroll.SetSizes(room, listY);{nl}"
    f"        m_size = {{(LONG)width,{nl}"
    f"                  (LONG)std::ceil(m_listViewport.bottom + padding)}};{nl}"
    f"    }}{nl}{nl}"
    f"    Hit HitTest(POINT pt) const {{{nl}"
    f"        POINT inList;{nl}"
    f"        if (!ListPoint(pt, &inList)) {{{nl}"
    f"            return {{}};{nl}"
    f"        }}{nl}"
    f"        for (const auto& row : m_rows) {{{nl}"
    f"            if (!PointInRect(inList, row.rect)) {{{nl}"
    f"                continue;{nl}"
    f"            }}{nl}"
    f"            // (A project has no star: it isn't kept as a favorite.){nl}"
    f"            if (Entry(row.entry).project.empty() &&{nl}"
    f"                PointInRect(inList, row.star)) {{{nl}"
    f"                return {{Part::Star, row.entry}};{nl}"
    f"            }}{nl}"
    f"            if (!Entry(row.entry).file.empty() &&{nl}"
    f"                PointInRect(inList, row.folder)) {{{nl}"
    f"                return {{Part::Folder, row.entry}};{nl}"
    f"            }}{nl}"
    f"            return {{Part::Row, row.entry}};{nl}"
    f"        }}{nl}"
    f"        return {{}};{nl}"
    f"    }}",
    f"        int entryIdx = 0;{nl}"
    f"        auto pushAppRow = [&](size_t appIdx) {{{nl}"
    f"            const LauncherApp& app = AppOrProject(appIdx);{nl}"
    f"            const D2D1_RECT_F rect{{padding, listY, width - padding, listY + rowHeight}};{nl}"
    f"            const float middle = listY + rowHeight / 2;{nl}"
    f"            const float right = rect.right - std::round(6 * s);{nl}"
    f"            const D2D1_RECT_F star{{right - button, middle - button / 2, right, middle + button / 2}};{nl}"
    f"            const float gap = std::round(2 * s);{nl}"
    f"            const D2D1_RECT_F folder{{star.left - gap - button, star.top, star.left - gap, star.bottom}};{nl}"
    f"            const float adminRight = (!app.file.empty() ? folder.left : star.left) - gap;{nl}"
    f"            const D2D1_RECT_F admin{{adminRight - button, star.top, adminRight, star.bottom}};{nl}"
    f"            m_rows.push_back({{entryIdx++, rect, star, folder, admin}});{nl}"
    f"            listY += rowHeight;{nl}"
    f"        }};{nl}"
    f"        auto pushSettingRow = [&]() {{{nl}"
    f"            const D2D1_RECT_F rect{{padding, listY, width - padding, listY + rowHeight}};{nl}"
    f"            const float middle = listY + rowHeight / 2;{nl}"
    f"            const float right = rect.right - std::round(6 * s);{nl}"
    f"            const D2D1_RECT_F star{{right - button, middle - button / 2, right, middle + button / 2}};{nl}"
    f"            const float gap = std::round(2 * s);{nl}"
    f"            const D2D1_RECT_F admin{{star.left - gap - button, star.top, star.left - gap, star.bottom}};{nl}"
    f"            m_rows.push_back({{entryIdx++, rect, star, {{}}, admin}});{nl}"
    f"            listY += rowHeight;{nl}"
    f"        }};{nl}"
    f"        if (!typed) {{{nl}"
    f"            if (m_projectsShown > 0) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                     HeaderKind::RecentProjects}});{nl}"
    f"                listY += header;{nl}"
    f"                for (size_t i = 0; i < m_projectsShown && i < m_shown.size(); i++) {{{nl}"
    f"                    pushAppRow(m_shown[i]);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (m_favoritesShown > 0 || !m_favSettings.empty()) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                     HeaderKind::Favorites}});{nl}"
    f"                listY += header;{nl}"
    f"                for (size_t i = m_projectsShown; i < m_projectsShown + m_favoritesShown && i < m_shown.size(); i++) {{{nl}"
    f"                    pushAppRow(m_shown[i]);{nl}"
    f"                }}{nl}"
    f"                for (size_t si = 0; si < m_favSettings.size(); si++) {{{nl}"
    f"                    pushSettingRow();{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (m_shown.size() > m_projectsShown + m_favoritesShown) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                     HeaderKind::AllApps}});{nl}"
    f"                listY += header;{nl}"
    f"                for (size_t i = m_projectsShown + m_favoritesShown; i < m_shown.size(); i++) {{{nl}"
    f"                    pushAppRow(m_shown[i]);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"        }} else {{{nl}"
    f"            if (!m_shown.empty()) {{{nl}"
    f"                if (!m_settingResults.empty() || !m_fileResults.empty()) {{{nl}"
    f"                    m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                         HeaderKind::Apps}});{nl}"
    f"                    listY += header;{nl}"
    f"                }}{nl}"
    f"                for (size_t i = 0; i < m_shown.size(); i++) {{{nl}"
    f"                    pushAppRow(m_shown[i]);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (!m_settingResults.empty()) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                     HeaderKind::Settings}});{nl}"
    f"                listY += header;{nl}"
    f"                for (size_t si = 0; si < m_settingResults.size(); si++) {{{nl}"
    f"                    pushSettingRow();{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (!m_fileResults.empty()) {{{nl}"
    f"                m_headers.push_back({{{{padding, listY, width - padding, listY + header}},{nl}"
    f"                                     HeaderKind::Files}});{nl}"
    f"                listY += header;{nl}"
    f"                for (size_t fi = 0; fi < m_fileResults.size(); fi++) {{{nl}"
    f"                    const D2D1_RECT_F rect{{padding, listY, width - padding, listY + rowHeight}};{nl}"
    f"                    const float middle = listY + rowHeight / 2;{nl}"
    f"                    const float right = rect.right - std::round(6 * s);{nl}"
    f"                    const D2D1_RECT_F folder{{right - button, middle - button / 2, right, middle + button / 2}};{nl}"
    f"                    m_rows.push_back({{entryIdx++, rect, {{}}, folder, {{}}}});{nl}"
    f"                    listY += rowHeight;{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        const float footerH = std::round(40 * s);{nl}"
    f"        const float room ={nl}"
    f"            std::max(std::round(160 * s),{nl}"
    f"                     std::min(std::round(440 * s),{nl}"
    f"                              ListMaxHeight() - y - padding - footerH));{nl}"
    f"        m_listViewport = {{0, y, width, y + room}};{nl}"
    f"        m_scroll.SetSizes(room, listY);{nl}"
    f"        m_footerTop = m_listViewport.bottom + std::round(6 * s);{nl}"
    f"        const float btnSq = std::round(28 * s);{nl}"
    f"        const float btnTop = m_footerTop + std::round(6 * s);{nl}"
    f"        const float fgap = std::round(4 * s);{nl}"
    f"        m_btnExplorer = {{padding, btnTop, padding + std::round(82 * s), btnTop + btnSq}};{nl}"
    f"        m_btnSettings = {{m_btnExplorer.right + fgap, btnTop, m_btnExplorer.right + fgap + btnSq, btnTop + btnSq}};{nl}"
    f"        m_btnShutdown = {{width - padding - btnSq, btnTop, width - padding, btnTop + btnSq}};{nl}"
    f"        m_btnRestart = {{m_btnShutdown.left - fgap - btnSq, btnTop, m_btnShutdown.left - fgap, btnTop + btnSq}};{nl}"
    f"        m_btnLogoff = {{m_btnRestart.left - fgap - btnSq, btnTop, m_btnRestart.left - fgap, btnTop + btnSq}};{nl}"
    f"        m_btnSleep = {{m_btnLogoff.left - fgap - btnSq, btnTop, m_btnLogoff.left - fgap, btnTop + btnSq}};{nl}"
    f"        m_size = {{(LONG)width,{nl}"
    f"                  (LONG)std::ceil(m_footerTop + footerH)}};{nl}"
    f"    }}{nl}{nl}"
    f"    Hit HitTest(POINT pt) const {{{nl}"
    f"        if (PointInRect(pt, m_btnExplorer)) return {{Part::Explorer, -1}};{nl}"
    f"        if (PointInRect(pt, m_btnSettings)) return {{Part::Settings, -1}};{nl}"
    f"        if (PointInRect(pt, m_btnSleep)) return {{Part::Sleep, -1}};{nl}"
    f"        if (PointInRect(pt, m_btnLogoff)) return {{Part::Logoff, -1}};{nl}"
    f"        if (PointInRect(pt, m_btnRestart)) return {{Part::Restart, -1}};{nl}"
    f"        if (PointInRect(pt, m_btnShutdown)) return {{Part::Shutdown, -1}};{nl}"
    f"        POINT inList;{nl}"
    f"        if (!ListPoint(pt, &inList)) {{{nl}"
    f"            return {{}};{nl}"
    f"        }}{nl}"
    f"        for (const auto& row : m_rows) {{{nl}"
    f"            if (!PointInRect(inList, row.rect)) {{{nl}"
    f"                continue;{nl}"
    f"            }}{nl}"
    f"            if (row.entry < 0 || row.entry >= (int)m_entries.size()) {{{nl}"
    f"                continue;{nl}"
    f"            }}{nl}"
    f"            const DisplayEntry& ent = m_entries[row.entry];{nl}"
    f"            if (ent.kind == EntryKind::FavSetting || ent.kind == EntryKind::SearchSetting) {{{nl}"
    f"                const auto& vec = (ent.kind == EntryKind::FavSetting) ? m_favSettings : m_settingResults;{nl}"
    f"                if (PointInRect(inList, row.star)) {{{nl}"
    f"                    return {{Part::Star, row.entry}};{nl}"
    f"                }}{nl}"
    f"                if (ent.index < vec.size() && IsSettingAdminCapable(vec[ent.index]) && PointInRect(inList, row.admin)) {{{nl}"
    f"                    return {{Part::Admin, row.entry}};{nl}"
    f"                }}{nl}"
    f"                return {{Part::Row, row.entry}};{nl}"
    f"            }}{nl}"
    f"            if (ent.kind == EntryKind::File) {{{nl}"
    f"                if (PointInRect(inList, row.folder)) {{{nl}"
    f"                    return {{Part::Folder, row.entry}};{nl}"
    f"                }}{nl}"
    f"                return {{Part::Row, row.entry}};{nl}"
    f"            }}{nl}"
    f"            const LauncherApp& app = AppOrProject(ent.index);{nl}"
    f"            if (app.project.empty() && PointInRect(inList, row.star)) {{{nl}"
    f"                return {{Part::Star, row.entry}};{nl}"
    f"            }}{nl}"
    f"            if (!app.file.empty() && PointInRect(inList, row.folder)) {{{nl}"
    f"                return {{Part::Folder, row.entry}};{nl}"
    f"            }}{nl}"
    f"            if (app.project.empty() && PointInRect(inList, row.admin)) {{{nl}"
    f"                return {{Part::Admin, row.entry}};{nl}"
    f"            }}{nl}"
    f"            return {{Part::Row, row.entry}};{nl}"
    f"        }}{nl}"
    f"        return {{}};{nl}"
    f"    }}",
    "Launcher_LayoutAndHitTest"
)

text = replace_exact(
    text,
    f"    // The sections' names over their rows (0 all the apps, 1 the favorites,{nl}"
    f"    // 2 the recent projects).{nl}"
    f"    std::vector<std::pair<D2D1_RECT_F, int>> m_headers;{nl}}};",
    f"    const LauncherApp& AppOrProject(size_t idx) const {{{nl}"
    f"        return idx < m_apps.size() ? m_apps[idx] : m_projects[idx - m_apps.size()];{nl}"
    f"    }}{nl}"
    f"    enum class EntryKind {{ App, FavSetting, SearchSetting, File }};{nl}"
    f"    struct DisplayEntry {{{nl}"
    f"        EntryKind kind = EntryKind::App;{nl}"
    f"        size_t index = 0;{nl}"
    f"    }};{nl}"
    f"    static std::wstring SettingFavoriteId(const WH_SETTING_SEARCH_HIT& hit) {{{nl}"
    f"        std::wstring id = L\"setting:\";{nl}"
    f"        id += hit.target;{nl}"
    f"        if (hit.args[0]) {{{nl}"
    f"            id.push_back(L'|');{nl}"
    f"            id += hit.args;{nl}"
    f"        }}{nl}"
    f"        return id;{nl}"
    f"    }}{nl}"
    f"    void RebuildFavSettings() {{{nl}"
    f"        m_favSettings.clear();{nl}"
    f"        const int langCode = LauncherUiLangCode();{nl}"
    f"        for (const auto& fav : m_favorites) {{{nl}"
    f"            if (fav.size() > 8 && fav.compare(0, 8, L\"setting:\") == 0) {{{nl}"
    f"                WH_SETTING_SEARCH_HIT hit{{}};{nl}"
    f"                if (WhShim_FindSettingByKey(fav.c_str() + 8, langCode, &hit)) {{{nl}"
    f"                    m_favSettings.push_back(hit);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    void RebuildEntries() {{{nl}"
    f"        m_entries.clear();{nl}"
    f"        if (!Typed()) {{{nl}"
    f"            for (size_t i = 0; i < m_projectsShown && i < m_shown.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::App, m_shown[i]}});{nl}"
    f"            }}{nl}"
    f"            for (size_t i = m_projectsShown; i < m_projectsShown + m_favoritesShown && i < m_shown.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::App, m_shown[i]}});{nl}"
    f"            }}{nl}"
    f"            for (size_t i = 0; i < m_favSettings.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::FavSetting, i}});{nl}"
    f"            }}{nl}"
    f"            for (size_t i = m_projectsShown + m_favoritesShown; i < m_shown.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::App, m_shown[i]}});{nl}"
    f"            }}{nl}"
    f"        }} else {{{nl}"
    f"            for (size_t i = 0; i < m_shown.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::App, m_shown[i]}});{nl}"
    f"            }}{nl}"
    f"            for (size_t i = 0; i < m_settingResults.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::SearchSetting, i}});{nl}"
    f"            }}{nl}"
    f"            for (size_t i = 0; i < m_fileResults.size(); i++) {{{nl}"
    f"                m_entries.push_back({{EntryKind::File, i}});{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    size_t TotalShown() const {{ return m_entries.size(); }}{nl}"
    f"    enum class HeaderKind {{ RecentProjects, Favorites, AllApps, Apps, Settings, Files }};{nl}"
    f"    std::vector<WH_SETTING_SEARCH_HIT> m_favSettings;{nl}"
    f"    std::vector<WH_SETTING_SEARCH_HIT> m_settingResults;{nl}"
    f"    std::vector<WH_FILE_SEARCH_HIT> m_fileResults;{nl}"
    f"    std::vector<DisplayEntry> m_entries;{nl}"
    f"    std::shared_ptr<volatile LONG> m_fileSearchGen = std::make_shared<volatile LONG>(0);{nl}"
    f"    bool m_fileSearching = false;{nl}"
    f"    std::unordered_map<std::wstring, winrt::com_ptr<ID2D1Bitmap>> m_fileTypeIcons;{nl}"
    f"    std::vector<std::pair<D2D1_RECT_F, HeaderKind>> m_headers;{nl}"
    f"    float m_footerTop = 0;{nl}"
    f"    D2D1_RECT_F m_btnExplorer{{}}, m_btnSettings{{}}, m_btnSleep{{}}, m_btnLogoff{{}}, m_btnRestart{{}}, m_btnShutdown{{}};{nl}"
    f"}};",
    "Launcher_Members"
)

text = replace_exact(
    text,
    f"    DrawTextBox(target, brush, m_searchBox, m_query, m_queryEdit,{nl}"
    f"                Tr(L\"Search apps\", L\"Buscar apps\"), true);{nl}"
    f"    BeginScrollArea(target, m_listViewport, m_scroll);{nl}"
    f"    // Only the rows in view (their icons asked for as they show).{nl}"
    f"    const float top = m_scroll.Offset();{nl}"
    f"    const float bottom = top + (m_listViewport.bottom - m_listViewport.top);{nl}"
    f"    for (const auto& [rect, section] : m_headers) {{{nl}"
    f"        if (rect.bottom < top || rect.top > bottom) {{{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        PCWSTR text = section == 2   ? Tr(L\"Recent projects\", L\"Projetos recentes\"){nl}"
    f"                      : section == 1 ? Tr(L\"Favorites\", L\"Favoritos\"){nl}"
    f"                                     : Tr(L\"All apps\", L\"Todos os apps\");{nl}"
    f"        brush->SetColor(Fg(0.5f));{nl}"
    f"        target->DrawText(text, (UINT32)wcslen(text), m_smallFormat.get(),{nl}"
    f"                         {{rect.left + std::round(6 * s),{nl}"
    f"                          rect.top + std::round(10 * s), rect.right,{nl}"
    f"                          rect.bottom}},{nl}"
    f"                         brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    }}{nl}"
    f"    if (m_shown.empty()) {{{nl}"
    f"        PCWSTR text = m_thread && m_apps.empty(){nl}"
    f"                          ? Tr(L\"Loading...\", L\"Carregando...\"){nl}"
    f"                          : Tr(L\"No apps found\", L\"Nenhum app encontrado\");{nl}"
    f"        brush->SetColor(Fg(0.45f));{nl}"
    f"        DrawAlignedText(target, brush, m_smallFormat.get(),{nl}"
    f"                        DWRITE_TEXT_ALIGNMENT_CENTER, text,{nl}"
    f"                        {{0, std::round(24 * s),{nl}"
    f"                         m_listViewport.right - m_listViewport.left,{nl}"
    f"                         std::round(60 * s)}},{nl}"
    f"                        D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    }}{nl}"
    f"    const float iconSize = std::round(24 * s);{nl}"
    f"    for (const auto& row : m_rows) {{{nl}"
    f"        if (row.rect.bottom < top || row.rect.top > bottom) {{{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        const LauncherApp& app = Entry(row.entry);{nl}"
    f"        const bool hover = m_hover.entry == row.entry;{nl}"
    f"        const float lit = Hover(row.rect, row.entry == m_selected);{nl}"
    f"        if (lit > 0.01f) {{{nl}"
    f"            const float radius = std::round(10 * s);{nl}"
    f"            brush->SetColor(Fg(0.09f * lit));{nl}"
    f"            GlassFill(target, {{row.rect, radius, radius}}, brush);{nl}"
    f"        }}{nl}"
    f"        // Its icon (the launcher's glyph until it comes, or without one).{nl}"
    f"        const float middle = (row.rect.top + row.rect.bottom) / 2;{nl}"
    f"        const float left = row.rect.left + std::round(8 * s);{nl}"
    f"        const D2D1_RECT_F icon{{left, middle - iconSize / 2, left + iconSize,{nl}"
    f"                               middle + iconSize / 2}};{nl}"
    f"        if (ID2D1Bitmap* bitmap ={nl}"
    f"                app.remote ? nullptr{nl}"
    f"                           : m_icons.Get(target, Wic(), m_hwnd,{nl}"
    f"                                         app.project.empty() ? app.id{nl}"
    f"                                                             : app.editor,{nl}"
    f"                                         (int)iconSize)) {{{nl}"
    f"            DrawBitmapSmooth(target, bitmap, icon);{nl}"
    f"        }} else {{{nl}"
    f"            brush->SetColor(Fg(0.35f));{nl}"
    f"            DrawGlyph(target, &kGlyphLauncher, 1, m_bigIconFormat.get(), icon,{nl}"
    f"                      brush);{nl}"
    f"        }}{nl}"
    f"        const bool favorite = IsFavorite(app.id);{nl}"
    f"        const bool folder = hover && !app.file.empty();{nl}"
    f"        // (A project's editor named at its right, while the folder button{nl}"
    f"        // isn't there.){nl}"
    f"        const bool editorShown = !app.project.empty() && !folder;{nl}"
    f"        const float textRight ={nl}"
    f"            (folder              ? row.folder.left{nl}"
    f"             : hover || favorite ? row.star.left{nl}"
    f"                                 : row.rect.right - std::round(4 * s)) -{nl}"
    f"            std::round(4 * s) - (editorShown ? std::round(84 * s) : 0.0f);{nl}"
    f"        brush->SetColor(Fg(0.95f));{nl}"
    f"        target->DrawText(app.name.c_str(), (UINT32)app.name.size(),{nl}"
    f"                         m_textFormat.get(),{nl}"
    f"                         {{icon.right + std::round(10 * s),{nl}"
    f"                          middle - std::round(9 * s), textRight,{nl}"
    f"                          middle + std::round(10 * s)}},{nl}"
    f"                         brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"        if (editorShown) {{{nl}"
    f"            brush->SetColor(Fg(0.45f));{nl}"
    f"            DrawAlignedText(target, brush, m_smallFormat.get(),{nl}"
    f"                            DWRITE_TEXT_ALIGNMENT_TRAILING, app.editorName,{nl}"
    f"                            {{textRight + std::round(8 * s),{nl}"
    f"                             middle - std::round(8 * s),{nl}"
    f"                             row.rect.right - std::round(10 * s),{nl}"
    f"                             middle + std::round(9 * s)}},{nl}"
    f"                            D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"        }}{nl}"
    f"        // Its star (lit in the accent color while it's a favorite), and a{nl}"
    f"        // shortcut's folder button.{nl}"
    f"        if ((hover || favorite) && app.project.empty()) {{{nl}"
    f"            const WCHAR star = favorite ? (WCHAR)0xE735 : (WCHAR)0xE734;{nl}"
    f"            brush->SetColor(favorite ? Accent(0.95f){nl}"
    f"                            : hover && m_hover.part == Part::Star{nl}"
    f"                                ? Fg(0.95f){nl}"
    f"                                : Fg(0.5f));{nl}"
    f"            DrawGlyph(target, &star, 1, m_iconFormat.get(), row.star, brush);{nl}"
    f"        }}{nl}"
    f"        if (folder) {{{nl}"
    f"            DrawIconButton(target, brush, row.folder, kGlyphFolderOpen,{nl}"
    f"                           m_hover.part == Part::Folder);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    EndScrollArea(target);{nl}"
    f"    DrawScrollBar(target, brush, m_listViewport, m_scroll);{nl}"
    f"}}",
    f"    PCWSTR searchHint = LauncherLangPick({nl}"
    f"        L\"Search apps, settings & files\",{nl}"
    f"        L\"Rechercher apps, param\\u00e8tres et fichiers\",{nl}"
    f"        L\"\\u641c\\u7d22\\u5e94\\u7528\\u3001\\u8bbe\\u7f6e\\u548c\\u6587\\u4ef6\");{nl}"
    f"    DrawTextBox(target, brush, m_searchBox, m_query, m_queryEdit,{nl}"
    f"                searchHint, true);{nl}"
    f"    BeginScrollArea(target, m_listViewport, m_scroll);{nl}"
    f"    // Only the rows in view (their icons asked for as they show).{nl}"
    f"    const float top = m_scroll.Offset();{nl}"
    f"    const float bottom = top + (m_listViewport.bottom - m_listViewport.top);{nl}"
    f"    for (const auto& [rect, kind] : m_headers) {{{nl}"
    f"        if (rect.bottom < top || rect.top > bottom) {{{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        PCWSTR text = L\"\";{nl}"
    f"        switch (kind) {{{nl}"
    f"            case HeaderKind::RecentProjects: text = LauncherLangPick(L\"Recent projects\", L\"Projets r\\u00e9cents\", L\"\\u6700\\u8fd1\\u9879\\u76ee\"); break;{nl}"
    f"            case HeaderKind::Favorites:      text = Tr(L\"Favorites\", L\"Favoritos\"); break;{nl}"
    f"            case HeaderKind::AllApps:        text = Tr(L\"All apps\", L\"Todos os apps\"); break;{nl}"
    f"            case HeaderKind::Apps:           text = LauncherLangPick(L\"Apps\", L\"Applications\", L\"\\u5e94\\u7528\"); break;{nl}"
    f"            case HeaderKind::Settings:       text = LauncherLangPick(L\"Settings & tools\", L\"Param\\u00e8tres et outils\", L\"\\u7cfb\\u7edf\\u8bbe\\u7f6e\\u4e0e\\u5de5\\u5177\"); break;{nl}"
    f"            case HeaderKind::Files:          text = LauncherLangPick(L\"Files\", L\"Fichiers\", L\"\\u6587\\u4ef6\"); break;{nl}"
    f"        }}{nl}"
    f"        brush->SetColor(Fg(0.5f));{nl}"
    f"        target->DrawText(text, (UINT32)wcslen(text), m_smallFormat.get(),{nl}"
    f"                         {{rect.left + std::round(6 * s),{nl}"
    f"                          rect.top + std::round(10 * s), rect.right,{nl}"
    f"                          rect.bottom}},{nl}"
    f"                         brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    }}{nl}"
    f"    if (m_entries.empty()) {{{nl}"
    f"        PCWSTR text = (m_thread && m_apps.empty()) || m_fileSearching{nl}"
    f"                          ? LauncherLangPick(L\"Searching...\", L\"Recherche...\", L\"\\u6b63\\u5728\\u641c\\u7d22...\"){nl}"
    f"                          : LauncherLangPick(L\"No results\", L\"Aucun r\\u00e9sultat\", L\"\\u672a\\u627e\\u5230\\u7ed3\\u679c\");{nl}"
    f"        brush->SetColor(Fg(0.45f));{nl}"
    f"        DrawAlignedText(target, brush, m_smallFormat.get(),{nl}"
    f"                        DWRITE_TEXT_ALIGNMENT_CENTER, text,{nl}"
    f"                        {{0, std::round(24 * s),{nl}"
    f"                         m_listViewport.right - m_listViewport.left,{nl}"
    f"                         std::round(60 * s)}},{nl}"
    f"                        D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    }}{nl}"
    f"    const float iconSize = std::round(24 * s);{nl}"
    f"    for (const auto& row : m_rows) {{{nl}"
    f"        if (row.rect.bottom < top || row.rect.top > bottom) {{{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        if (row.entry < 0 || row.entry >= (int)m_entries.size()) {{{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        const bool hover = m_hover.entry == row.entry;{nl}"
    f"        const float lit = Hover(row.rect, row.entry == m_selected);{nl}"
    f"        if (lit > 0.01f) {{{nl}"
    f"            const float radius = std::round(10 * s);{nl}"
    f"            brush->SetColor(Fg(0.09f * lit));{nl}"
    f"            GlassFill(target, {{row.rect, radius, radius}}, brush);{nl}"
    f"        }}{nl}"
    f"        const float middle = (row.rect.top + row.rect.bottom) / 2;{nl}"
    f"        const float left = row.rect.left + std::round(8 * s);{nl}"
    f"        const D2D1_RECT_F icon{{left, middle - iconSize / 2, left + iconSize,{nl}"
    f"                               middle + iconSize / 2}};{nl}"
    f"        const DisplayEntry& ent = m_entries[row.entry];{nl}"
    f"        if (ent.kind == EntryKind::FavSetting || ent.kind == EntryKind::SearchSetting) {{{nl}"
    f"            const auto& vec = (ent.kind == EntryKind::FavSetting) ? m_favSettings : m_settingResults;{nl}"
    f"            if (ent.index >= vec.size()) continue;{nl}"
    f"            const WH_SETTING_SEARCH_HIT& shit = vec[ent.index];{nl}"
    f"            const float rIco = std::round(6 * s);{nl}"
    f"            brush->SetColor(Accent(0.18f));{nl}"
    f"            GlassFill(target, {{icon, rIco, rIco}}, brush);{nl}"
    f"            const WCHAR sg = shit.glyph ? shit.glyph : (WCHAR)0xE713;{nl}"
    f"            brush->SetColor(Accent(0.95f));{nl}"
    f"            DrawGlyph(target, &sg, 1, m_iconFormat.get(), icon, brush);{nl}"
    f"            const bool favorite = IsFavorite(SettingFavoriteId(shit));{nl}"
    f"            const bool canAdmin = IsSettingAdminCapable(shit);{nl}"
    f"            const float rightLimit = ((hover && canAdmin) ? row.admin.left : ((hover || favorite) ? row.star.left : row.rect.right - std::round(4 * s))) - std::round(4 * s);{nl}"
    f"            float titleRight = rightLimit;{nl}"
    f"            if (shit.subtitle[0]) {{{nl}"
    f"                const float subW = std::round(108 * s);{nl}"
    f"                if (rightLimit - (icon.right + std::round(10 * s)) > subW + std::round(80 * s)) {{{nl}"
    f"                    titleRight = rightLimit - subW - std::round(6 * s);{nl}"
    f"                    brush->SetColor(Fg(0.42f));{nl}"
    f"                    DrawAlignedText(target, brush, m_smallFormat.get(), DWRITE_TEXT_ALIGNMENT_TRAILING,{nl}"
    f"                                    shit.subtitle, {{titleRight + std::round(6 * s), middle - std::round(8 * s), rightLimit, middle + std::round(9 * s)}},{nl}"
    f"                                    D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            brush->SetColor(Fg(0.95f));{nl}"
    f"            target->DrawText(shit.title, (UINT32)wcslen(shit.title), m_textFormat.get(),{nl}"
    f"                             {{icon.right + std::round(10 * s), middle - std::round(9 * s), titleRight, middle + std::round(10 * s)}},{nl}"
    f"                             brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"            if (hover || favorite) {{{nl}"
    f"                const WCHAR star = favorite ? (WCHAR)0xE735 : (WCHAR)0xE734;{nl}"
    f"                brush->SetColor(favorite ? Accent(0.95f){nl}"
    f"                                : hover && m_hover.part == Part::Star{nl}"
    f"                                    ? Fg(0.95f){nl}"
    f"                                    : Fg(0.5f));{nl}"
    f"                DrawGlyph(target, &star, 1, m_iconFormat.get(), row.star, brush);{nl}"
    f"            }}{nl}"
    f"            if (hover && canAdmin) {{{nl}"
    f"                DrawIconButton(target, brush, row.admin, (WCHAR)0xEA18,{nl}"
    f"                               m_hover.part == Part::Admin);{nl}"
    f"            }}{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        if (ent.kind == EntryKind::File) {{{nl}"
    f"            if (ent.index >= m_fileResults.size()) continue;{nl}"
    f"            const WH_FILE_SEARCH_HIT& fhit = m_fileResults[ent.index];{nl}"
    f"            std::wstring extKey = L\"\\\\\";{nl}"
    f"            if (!fhit.isDir) {{{nl}"
    f"                PCWSTR ext = PathFindExtensionW(fhit.name);{nl}"
    f"                if (ext && ext[0]) {{{nl}"
    f"                    extKey = ext;{nl}"
    f"                    for (auto& ch : extKey) ch = static_cast<WCHAR>(towlower(ch));{nl}"
    f"                }} else {{{nl}"
    f"                    extKey = L\".\";{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            auto itIcon = m_fileTypeIcons.find(extKey);{nl}"
    f"            if (itIcon == m_fileTypeIcons.end()) {{{nl}"
    f"                itIcon = m_fileTypeIcons.emplace(extKey, FileTypeIconHiRes(target, Wic(), extKey)).first;{nl}"
    f"            }}{nl}"
    f"            if (itIcon->second) {{{nl}"
    f"                DrawBitmapSmooth(target, itIcon->second.get(), icon);{nl}"
    f"            }} else {{{nl}"
    f"                const WCHAR fg = fhit.isDir ? kGlyphFolderOpen : (WCHAR)0xE8A5;{nl}"
    f"                brush->SetColor(Fg(0.55f));{nl}"
    f"                DrawGlyph(target, &fg, 1, m_bigIconFormat.get(), icon, brush);{nl}"
    f"            }}{nl}"
    f"            const float rightLimit = (hover ? row.folder.left : row.rect.right - std::round(6 * s)) - std::round(4 * s);{nl}"
    f"            float nameRight = rightLimit;{nl}"
    f"            if (fhit.folder[0]) {{{nl}"
    f"                const float folderW = std::round(88 * s);{nl}"
    f"                if (rightLimit - (icon.right + std::round(10 * s)) > folderW + std::round(80 * s)) {{{nl}"
    f"                    nameRight = rightLimit - folderW - std::round(6 * s);{nl}"
    f"                    brush->SetColor(Fg(0.42f));{nl}"
    f"                    DrawAlignedText(target, brush, m_smallFormat.get(), DWRITE_TEXT_ALIGNMENT_TRAILING,{nl}"
    f"                                    fhit.folder, {{nameRight + std::round(6 * s), middle - std::round(8 * s), rightLimit, middle + std::round(9 * s)}},{nl}"
    f"                                    D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            brush->SetColor(Fg(0.95f));{nl}"
    f"            target->DrawText(fhit.name, (UINT32)wcslen(fhit.name), m_textFormat.get(),{nl}"
    f"                             {{icon.right + std::round(10 * s), middle - std::round(9 * s), nameRight, middle + std::round(10 * s)}},{nl}"
    f"                             brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"            if (hover) {{{nl}"
    f"                DrawIconButton(target, brush, row.folder, kGlyphFolderOpen, m_hover.part == Part::Folder);{nl}"
    f"            }}{nl}"
    f"            continue;{nl}"
    f"        }}{nl}"
    f"        const LauncherApp& app = AppOrProject(ent.index);{nl}"
    f"        const int iconFetchPx = std::max(128, (int)std::round(iconSize * 4.0f));{nl}"
    f"        if (ID2D1Bitmap* bitmap ={nl}"
    f"                app.remote ? nullptr{nl}"
    f"                           : m_icons.Get(target, Wic(), m_hwnd,{nl}"
    f"                                         app.project.empty() ? app.id : app.editor,{nl}"
    f"                                         iconFetchPx)) {{{nl}"
    f"            DrawBitmapSmooth(target, bitmap, icon);{nl}"
    f"        }} else {{{nl}"
    f"            brush->SetColor(Fg(0.35f));{nl}"
    f"            DrawGlyph(target, &kGlyphLauncher, 1, m_bigIconFormat.get(), icon,{nl}"
    f"                      brush);{nl}"
    f"        }}{nl}"
    f"        const bool isProject = !app.project.empty();{nl}"
    f"        const bool favorite = !isProject && IsFavorite(app.id);{nl}"
    f"        const bool folder = hover && !app.file.empty();{nl}"
    f"        const bool editorShown = isProject && !folder;{nl}"
    f"        const float textRight = isProject{nl}"
    f"            ? ((folder ? row.folder.left : row.rect.right - std::round(4 * s)) - std::round(4 * s) - (editorShown ? std::round(84 * s) : 0.0f)){nl}"
    f"            : ((hover ? row.admin.left : (favorite ? row.star.left : row.rect.right - std::round(4 * s))) - std::round(4 * s));{nl}"
    f"        brush->SetColor(Fg(0.95f));{nl}"
    f"        target->DrawText(app.name.c_str(), (UINT32)app.name.size(),{nl}"
    f"                         m_textFormat.get(),{nl}"
    f"                         {{icon.right + std::round(10 * s),{nl}"
    f"                          middle - std::round(9 * s), textRight,{nl}"
    f"                          middle + std::round(10 * s)}},{nl}"
    f"                         brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"        if (editorShown) {{{nl}"
    f"            brush->SetColor(Fg(0.45f));{nl}"
    f"            DrawAlignedText(target, brush, m_smallFormat.get(),{nl}"
    f"                            DWRITE_TEXT_ALIGNMENT_TRAILING, app.editorName,{nl}"
    f"                            {{textRight + std::round(8 * s),{nl}"
    f"                             middle - std::round(8 * s),{nl}"
    f"                             row.rect.right - std::round(10 * s),{nl}"
    f"                             middle + std::round(9 * s)}},{nl}"
    f"                            D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"        }}{nl}"
    f"        if ((hover || favorite) && !isProject) {{{nl}"
    f"            const WCHAR star = favorite ? (WCHAR)0xE735 : (WCHAR)0xE734;{nl}"
    f"            brush->SetColor(favorite ? Accent(0.95f){nl}"
    f"                            : hover && m_hover.part == Part::Star{nl}"
    f"                                ? Fg(0.95f){nl}"
    f"                                : Fg(0.5f));{nl}"
    f"            DrawGlyph(target, &star, 1, m_iconFormat.get(), row.star, brush);{nl}"
    f"        }}{nl}"
    f"        if (folder) {{{nl}"
    f"            DrawIconButton(target, brush, row.folder, kGlyphFolderOpen,{nl}"
    f"                           m_hover.part == Part::Folder);{nl}"
    f"        }}{nl}"
    f"        if (hover && !isProject) {{{nl}"
    f"            DrawIconButton(target, brush, row.admin, (WCHAR)0xEA18,{nl}"
    f"                           m_hover.part == Part::Admin);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    EndScrollArea(target);{nl}"
    f"    DrawScrollBar(target, brush, m_listViewport, m_scroll);{nl}"
    f"    // Footer: File Explorer on left, Sign Out / Restart / Shutdown on right{nl}"
    f"    const float pad = std::round(12 * s);{nl}"
    f"    const float fw = std::round(kLauncherWidth * s);{nl}"
    f"    brush->SetColor(Fg(0.10f));{nl}"
    f"    target->FillRectangle({{pad, m_footerTop, fw - pad, m_footerTop + 1.0f}}, brush);{nl}"
    f"    const bool expHot = m_hover.part == Part::Explorer;{nl}"
    f"    brush->SetColor(Fg(expHot ? 0.14f : 0.07f));{nl}"
    f"    const float rBtn = std::round(8 * s);{nl}"
    f"    GlassFill(target, {{m_btnExplorer, rBtn, rBtn}}, brush);{nl}"
    f"    const float icoW = std::round(24 * s);{nl}"
    f"    brush->SetColor(Fg(expHot ? 0.96f : 0.78f));{nl}"
    f"    DrawGlyph(target, &kGlyphFolderOpen, 1, m_iconFormat.get(),{nl}"
    f"              {{m_btnExplorer.left + std::round(4 * s), m_btnExplorer.top, m_btnExplorer.left + std::round(4 * s) + icoW, m_btnExplorer.bottom}}, brush);{nl}"
    f"    const int uiLangCode = LauncherUiLangCode();{nl}"
    f"    PCWSTR filesLabel = LauncherLangPick(L\"Files\", L\"Fichiers\", L\"\\u6587\\u4ef6\");{nl}"
    f"    DrawAlignedText(target, brush, m_smallFormat.get(), DWRITE_TEXT_ALIGNMENT_LEADING,{nl}"
    f"                    filesLabel,{{m_btnExplorer.left + std::round(28 * s), m_btnExplorer.top, m_btnExplorer.right - std::round(4 * s), m_btnExplorer.bottom}},{nl}"
    f"                    D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    PCWSTR hint = m_hover.part == Part::Settings ? LauncherLangPick(L\"Settings\", L\"Param\\u00e8tres\", L\"\\u8bbe\\u7f6e\"){nl}"
    f"                : m_hover.part == Part::Sleep    ? LauncherLangPick(L\"Sleep\", L\"Veille\", L\"\\u7761\\u7720\"){nl}"
    f"                : m_hover.part == Part::Logoff   ? LauncherLangPick(L\"Sign out\", L\"D\\u00e9connexion\", L\"\\u6ce8\\u9500\"){nl}"
    f"                : m_hover.part == Part::Restart  ? LauncherLangPick(L\"Restart\", L\"Red\\u00e9marrer\", L\"\\u91cd\\u542f\"){nl}"
    f"                : m_hover.part == Part::Shutdown ? LauncherLangPick(L\"Shut down\", L\"\\u00c9teindre\", L\"\\u5173\\u673a\"){nl}"
    f"                : m_hover.part == Part::Admin    ? LauncherLangPick(L\"Admin\", L\"Admin\", L\"\\u7ba1\\u7406\\u5458\"){nl}"
    f"                                                 : nullptr;{nl}"
    f"    (void)uiLangCode;{nl}"
    f"    if (hint) {{{nl}"
    f"        brush->SetColor(Fg(0.55f));{nl}"
    f"        DrawAlignedText(target, brush, m_smallFormat.get(), DWRITE_TEXT_ALIGNMENT_CENTER, hint,{nl}"
    f"                        {{m_btnSettings.right + std::round(4 * s), m_btnExplorer.top, m_btnSleep.left - std::round(4 * s), m_btnExplorer.bottom}},{nl}"
    f"                        D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"    }}{nl}"
    f"    DrawIconButton(target, brush, m_btnSettings, (WCHAR)0xE713, m_hover.part == Part::Settings);{nl}"
    f"    DrawIconButton(target, brush, m_btnSleep, (WCHAR)0xE708, m_hover.part == Part::Sleep);{nl}"
    f"    DrawIconButton(target, brush, m_btnLogoff, (WCHAR)0xE8AC, m_hover.part == Part::Logoff);{nl}"
    f"    DrawIconButton(target, brush, m_btnRestart, (WCHAR)0xE777, m_hover.part == Part::Restart);{nl}"
    f"    const bool shutHot = m_hover.part == Part::Shutdown;{nl}"
    f"    if (shutHot) {{{nl}"
    f"        brush->SetColor(D2D1::ColorF(0.92f, 0.28f, 0.28f, 0.24f));{nl}"
    f"        GlassFill(target, {{m_btnShutdown, rBtn, rBtn}}, brush);{nl}"
    f"    }}{nl}"
    f"    brush->SetColor(shutHot ? D2D1::ColorF(0.98f, 0.40f, 0.40f, 0.98f) : Fg(0.75f));{nl}"
    f"    DrawGlyph(target, &kGlyphPower, 1, m_iconFormat.get(), m_btnShutdown, brush);{nl}"
    f"}}",
    "Launcher_DrawAll"
)

# 6b3. Normalize premultiplied alpha on Launcher bitmaps, add hi-res file type icons, and route folder opens to MacFinder.exe
text = replace_exact(
    text,
    f"HBITMAP LoadAppIconBitmap(HWND hWnd, std::wstring appId, int size) {{",
    f"std::wstring ResolveSiblingMacFinderPath() {{{nl}"
    f"    WCHAR mod[MAX_PATH]{{}};{nl}"
    f"    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));{nl}"
    f"    if (n > 0 && n < ARRAYSIZE(mod)) {{{nl}"
    f"        if (WCHAR* slash = wcsrchr(mod, L'\\\\')) {{{nl}"
    f"            *(slash + 1) = L'\\0';{nl}"
    f"            std::wstring cand = std::wstring(mod) + L\"MacFinder.exe\";{nl}"
    f"            if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {{{nl}"
    f"                return cand;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    return {{}};{nl}"
    f"}}{nl}{nl}"
    f"bool LaunchSiblingMacFinder(const std::wstring& args) {{{nl}"
    f"    std::wstring finder = ResolveSiblingMacFinderPath();{nl}"
    f"    if (finder.empty()) return false;{nl}"
    f"    SHELLEXECUTEINFOW sei{{sizeof(sei)}};{nl}"
    f"    sei.fMask = SEE_MASK_HMONITOR;{nl}"
    f"    sei.hMonitor = MonitorFromPoint(POINT{{0, 0}}, MONITOR_DEFAULTTOPRIMARY);{nl}"
    f"    sei.lpVerb = L\"open\";{nl}"
    f"    sei.lpFile = finder.c_str();{nl}"
    f"    sei.lpParameters = args.empty() ? nullptr : args.c_str();{nl}"
    f"    sei.nShow = SW_SHOWNORMAL;{nl}"
    f"    return ShellExecuteExW(&sei) != FALSE;{nl}"
    f"}}{nl}{nl}"
    f"HBITMAP NormalizePremultipliedHbitmap(HBITMAP hBmp, bool* outHasAlpha = nullptr) {{{nl}"
    f"    if (outHasAlpha) *outHasAlpha = false;{nl}"
    f"    if (!hBmp) return nullptr;{nl}"
    f"    BITMAP bm{{}};{nl}"
    f"    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight == 0 || bm.bmBitsPixel != 32) {{{nl}"
    f"        return hBmp;{nl}"
    f"    }}{nl}"
    f"    const int w = bm.bmWidth;{nl}"
    f"    const int h = std::abs(bm.bmHeight);{nl}"
    f"    HBITMAP outBmp = hBmp;{nl}"
    f"    uint8_t* pixels = static_cast<uint8_t*>(bm.bmBits);{nl}"
    f"    if (!pixels) {{{nl}"
    f"        BITMAPINFO hdr = TopDownInfo(w, h);{nl}"
    f"        void* bits = nullptr;{nl}"
    f"        HDC hdc = GetDC(nullptr);{nl}"
    f"        HBITMAP dib = CreateDIBSection(hdc, &hdr, DIB_RGB_COLORS, &bits, nullptr, 0);{nl}"
    f"        if (dib && bits && GetDIBits(hdc, hBmp, 0, h, bits, &hdr, DIB_RGB_COLORS) == h) {{{nl}"
    f"            DeleteObject(hBmp);{nl}"
    f"            outBmp = dib;{nl}"
    f"            pixels = static_cast<uint8_t*>(bits);{nl}"
    f"        }} else {{{nl}"
    f"            if (dib) DeleteObject(dib);{nl}"
    f"            ReleaseDC(nullptr, hdc);{nl}"
    f"            return hBmp;{nl}"
    f"        }}{nl}"
    f"        ReleaseDC(nullptr, hdc);{nl}"
    f"    }}{nl}"
    f"    const size_t count = static_cast<size_t>(w) * h * 4;{nl}"
    f"    bool hasAlpha = false;{nl}"
    f"    bool hasStraight = false;{nl}"
    f"    for (size_t i = 0; i < count; i += 4) {{{nl}"
    f"        const uint8_t b = pixels[i + 0], g = pixels[i + 1], r = pixels[i + 2], a = pixels[i + 3];{nl}"
    f"        if (a > 0) hasAlpha = true;{nl}"
    f"        if (b > a || g > a || r > a) hasStraight = true;{nl}"
    f"    }}{nl}"
    f"    if (outHasAlpha) *outHasAlpha = hasAlpha;{nl}"
    f"    if (hasAlpha && hasStraight) {{{nl}"
    f"        for (size_t i = 0; i < count; i += 4) {{{nl}"
    f"            const uint8_t a = pixels[i + 3];{nl}"
    f"            if (a == 0) {{{nl}"
    f"                pixels[i + 0] = pixels[i + 1] = pixels[i + 2] = 0;{nl}"
    f"            }} else if (a < 255) {{{nl}"
    f"                pixels[i + 0] = static_cast<uint8_t>((pixels[i + 0] * a + 127) / 255);{nl}"
    f"                pixels[i + 1] = static_cast<uint8_t>((pixels[i + 1] * a + 127) / 255);{nl}"
    f"                pixels[i + 2] = static_cast<uint8_t>((pixels[i + 2] * a + 127) / 255);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    return outBmp;{nl}"
    f"}}{nl}{nl}"
    f"HBITMAP LoadAppIconBitmap(HWND hWnd, std::wstring appId, int size) {{",
    "Launcher_PremultAndMacFinderHelpers"
)

text = replace_exact(
    text,
    f"    if (factory &&{nl}"
    f"        FAILED(factory->GetImage({{size, size}},{nl}"
    f"                                 SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,{nl}"
    f"                                 &bitmap))) {{{nl}"
    f"        bitmap = nullptr;{nl}"
    f"    }}",
    f"    if (factory) {{{nl}"
    f"        if (FAILED(factory->GetImage({{size, size}},{nl}"
    f"                                     SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,{nl}"
    f"                                     &bitmap))) {{{nl}"
    f"            bitmap = nullptr;{nl}"
    f"        }} else if (bitmap) {{{nl}"
    f"            bitmap = NormalizePremultipliedHbitmap(bitmap);{nl}"
    f"        }}{nl}"
    f"    }}",
    "LoadAppIconBitmap_Normalize"
)

text = replace_exact(
    text,
    f"            if (queue.appIcons) {{{nl}"
    f"                // (An app's icon has its own transparency.){nl}"
    f"                made->bitmap = LauncherIconBitmap(job.first, job.second);{nl}"
    f"                made->alpha = true;{nl}"
    f"            }} else {{",
    f"            if (queue.appIcons) {{{nl}"
    f"                // (An app's icon has its own transparency.){nl}"
    f"                made->bitmap = LauncherIconBitmap(job.first, job.second);{nl}"
    f"                if (made->bitmap) {{{nl}"
    f"                    bool hasAlpha = false;{nl}"
    f"                    made->bitmap = NormalizePremultipliedHbitmap(made->bitmap, &hasAlpha);{nl}"
    f"                    made->alpha = hasAlpha;{nl}"
    f"                }} else {{{nl}"
    f"                    made->alpha = true;{nl}"
    f"                }}{nl}"
    f"            }} else {{",
    "ThumbnailThreadProc_NormalizeAppIcons"
)

text = replace_exact(
    text,
    f"    return bitmap;{nl}"
    f"}}{nl}{nl}"
    f"// A type's key in the icon caches (see FileTypeIcon):",
    f"    return bitmap;{nl}"
    f"}}{nl}{nl}"
    f"winrt::com_ptr<ID2D1Bitmap> FileTypeIconHiRes(ID2D1RenderTarget* target,{nl}"
    f"                                              IWICImagingFactory* wic,{nl}"
    f"                                              const std::wstring& type) {{{nl}"
    f"    SHFILEINFO info{{}};{nl}"
    f"    const std::wstring name = type == L\"\\\\\" ? L\"folder\" : L\"file\" + type;{nl}"
    f"    const DWORD attr = type == L\"\\\\\" ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;{nl}"
    f"    if (wic && SHGetFileInfo(name.c_str(), attr, &info, sizeof(info),{nl}"
    f"                             SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)) {{{nl}"
    f"        winrt::com_ptr<IImageList> il;{nl}"
    f"        if (SUCCEEDED(SHGetImageList(0x2 /*SHIL_EXTRALARGE*/, IID_PPV_ARGS(il.put()))) && il) {{{nl}"
    f"            HICON hIcon = nullptr;{nl}"
    f"            if (SUCCEEDED(il->GetIcon(info.iIcon, ILD_TRANSPARENT, &hIcon)) && hIcon) {{{nl}"
    f"                auto bmp = BitmapFromIcon(target, wic, hIcon);{nl}"
    f"                DestroyIcon(hIcon);{nl}"
    f"                if (bmp) return bmp;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    return FileTypeIcon(target, wic, type, true);{nl}"
    f"}}{nl}{nl}"
    f"// A type's key in the icon caches (see FileTypeIcon):",
    "Launcher_FileTypeIconHiRes"
)

text = replace_exact(
    text,
    f"void OpenPath(const std::wstring& path) {{{nl}",
    f"void OpenPath(const std::wstring& path) {{{nl}"
    f"    if (_wcsicmp(path.c_str(), L\"shell:RecycleBinFolder\") == 0 ||{nl}"
    f"        _wcsicmp(path.c_str(), L\"::{{20D04FE0-3AEA-1069-A2D8-08002B30309D}}\") == 0) {{{nl}"
    f"        if (LaunchSiblingMacFinder(path)) return;{nl}"
    f"    }} else {{{nl}"
    f"        const DWORD attr = GetFileAttributesW(path.c_str());{nl}"
    f"        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {{{nl}"
    f"            if (LaunchSiblingMacFinder(L\"\\\"\" + path + L\"\\\"\")) return;{nl}"
    f"        }}{nl}"
    f"    }}{nl}",
    "OpenPath_PreferMacFinder"
)

text = replace_exact(
    text,
    f"bool ShowFileInExplorer(const std::wstring& file) {{{nl}"
    f"    WCHAR windows[MAX_PATH];{nl}"
    f"    if (file.empty() || !GetWindowsDirectory(windows, ARRAYSIZE(windows))) {{{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    UserCommand command;{nl}"
    f"    command.target = std::wstring(windows) + L\"\\\\explorer.exe\";{nl}"
    f"    command.arguments = L\"/select,\\\"\" + file + L\"\\\"\";{nl}"
    f"    return RunUserCommand(command);{nl}"
    f"}}",
    f"bool ShowFileInExplorer(const std::wstring& file) {{{nl}"
    f"    if (file.empty()) return false;{nl}"
    f"    if (LaunchSiblingMacFinder(L\"/select,\\\"\" + file + L\"\\\"\")) {{{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    WCHAR windows[MAX_PATH];{nl}"
    f"    if (!GetWindowsDirectory(windows, ARRAYSIZE(windows))) {{{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    UserCommand command;{nl}"
    f"    command.target = std::wstring(windows) + L\"\\\\explorer.exe\";{nl}"
    f"    command.arguments = L\"/select,\\\"\" + file + L\"\\\"\";{nl}"
    f"    return RunUserCommand(command);{nl}"
    f"}}",
    "ShowFileInExplorer_PreferMacFinder"
)

text = replace_exact(
    text,
    f"            case kOpen:{nl}"
    f"                Close();{nl}"
    f"                ShellExecute(nullptr, L\"open\", L\"shell:RecycleBinFolder\",{nl}"
    f"                             nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"                return false;",
    f"            case kOpen:{nl}"
    f"                Close();{nl}"
    f"                if (!LaunchSiblingMacFinder(L\"shell:RecycleBinFolder\")) {{{nl}"
    f"                    ShellExecute(nullptr, L\"open\", L\"shell:RecycleBinFolder\",{nl}"
    f"                                 nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"                }}{nl}"
    f"                return false;",
    "IslandRecycleBin_PreferMacFinder"
)

text = replace_exact(
    text,
    f"            if (attributes != INVALID_FILE_ATTRIBUTES &&{nl}"
    f"                (attributes & FILE_ATTRIBUTE_DIRECTORY)) {{{nl}"
    f"                ShellExecute(nullptr, L\"explore\", g_iconFolder.c_str(),{nl}"
    f"                             nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"            }}",
    f"            if (attributes != INVALID_FILE_ATTRIBUTES &&{nl}"
    f"                (attributes & FILE_ATTRIBUTE_DIRECTORY)) {{{nl}"
    f"                if (!LaunchSiblingMacFinder(L\"\\\"\" + g_iconFolder + L\"\\\"\")) {{{nl}"
    f"                    ShellExecute(nullptr, L\"explore\", g_iconFolder.c_str(),{nl}"
    f"                                 nullptr, nullptr, SW_SHOWNORMAL);{nl}"
    f"                }}{nl}"
    f"            }}",
    "IslandIconFolder_PreferMacFinder"
)

# 6c. Replace Windhawk Dock placeholder page with full Standalone Dock settings UI
old_part_tail = (
    f"        DropBar,         // ...its scroll bar.{nl}"
    f"        ReasonTip,       // The bubble of why an option is dimmed (its entry).{nl}"
    f"    }};"
)
new_part_tail = (
    f"        DropBar,         // ...its scroll bar.{nl}"
    f"        ReasonTip,       // The bubble of why an option is dimmed (its entry).{nl}"
    f"        DockToggle,{nl}"
    f"        DockSlider,{nl}"
    f"        DockReset,{nl}"
    f"        AnimSlider,{nl}"
    f"        AnimReset,{nl}"
    f"    }};"
)
text = replace_exact(text, old_part_tail, new_part_tail, "Dock_PartEnum")

old_size_row_decl = (
    f"    D2D1_RECT_F m_sizeRow[kIslandSliderCount]{{}},{nl}"
    f"        m_sizeSlider[kIslandSliderCount]{{}}, m_sizeReset[kIslandSliderCount]{{}};"
)
new_size_row_decl = (
    f"    static constexpr int kDockToggleCount = 24;{nl}"
    f"    static constexpr int kDockSliderCount = 18;{nl}"
    f"    static constexpr int kAnimSliderCount = 3;{nl}"
    f"    static constexpr int kDragDockSlider = -500;{nl}"
    f"    static constexpr int kDragAnimSlider = -600;{nl}"
    f"    static constexpr int kPageAudioOutputCycle = 9001;{nl}"
    f"    static constexpr int kPageAnimOpenCycle = 9002;{nl}"
    f"    static constexpr int kPageAnimMinCycle = 9003;{nl}"
    f"    static constexpr int kPageAnimCloseCycle = 9004;{nl}"
    f"    static constexpr int kPageDockIconThemeCycle = 9005;{nl}"
    f"    static constexpr int kPageDockBackdropCycle = 9006;{nl}"
    f"    static constexpr int kPageAltTabBackdropCycle = 9007;{nl}"
    f"    static constexpr int kAnimScreenMax = 8;{nl}"
    f"    static constexpr int kAnimScreenValueBase = 210;{nl}"
    f"    static constexpr int kPageAnimScreenFpsBase = 9100;{nl}"
    f"    struct DockToggleSpec {{{nl}"
    f"        PCWSTR key;{nl}"
    f"        int defVal;{nl}"
    f"        WCHAR glyph;{nl}"
    f"        PCWSTR en;{nl}"
    f"        PCWSTR zh;{nl}"
    f"        PCWSTR fr;{nl}"
    f"        PCWSTR descEn;{nl}"
    f"        PCWSTR descZh;{nl}"
    f"        PCWSTR descFr;{nl}"
    f"    }};{nl}"
    f"    struct DockSliderSpec {{{nl}"
    f"        PCWSTR key;{nl}"
    f"        int min;{nl}"
    f"        int max;{nl}"
    f"        int usual;{nl}"
    f"        int step;{nl}"
    f"        PCWSTR unit;{nl}"
    f"        WCHAR glyph;{nl}"
    f"        PCWSTR en;{nl}"
    f"        PCWSTR zh;{nl}"
    f"        PCWSTR fr;{nl}"
    f"        PCWSTR descEn;{nl}"
    f"        PCWSTR descZh;{nl}"
    f"        PCWSTR descFr;{nl}"
    f"    }};{nl}"
    f"    static inline PCWSTR StandaloneDockText(PCWSTR en, PCWSTR zh, PCWSTR fr) {{{nl}"
    f"        const TextLanguage lang = IslandTextLanguage();{nl}"
    f"        if (lang == TextLanguage::Chinese || lang == TextLanguage::TraditionalChinese) return zh;{nl}"
    f"        if (lang == TextLanguage::French) return fr;{nl}"
    f"        return en;{nl}"
    f"    }}{nl}"
    f"    static constexpr DockToggleSpec kDockToggles[kDockToggleCount] = {{{nl}"
    f"        {{L\"hiding.autoHide\", 1, 0xE7B3, L\"Auto-hide Dock\", L\"\\u81ea\\u52a8\\u9690\\u85cf\\u7a0b\\u5e8f\\u575e\", L\"Masquer automatiquement le Dock\",{nl}"
    f"         L\"Slide the Dock off-screen when not hovered\", L\"\\u9f20\\u6807\\u79bb\\u5f00\\u540e\\u81ea\\u52a8\\u9690\\u85cf\\u7a0b\\u5e8f\\u575e\", L\"Masque le Dock quand le curseur s'\\u00e9loigne\"}},{nl}"
    f"        {{L\"hiding.fullscreenGuard\", 1, 0xE740, L\"Stay hidden in fullscreen\", L\"\\u5168\\u5c4f\\u65f6\\u4fdd\\u6301\\u9690\\u85cf\", L\"Rester masqu\\u00e9 en plein \\u00e9cran\",{nl}"
    f"         L\"Keep the Dock hidden while a fullscreen app is active\", L\"\\u5168\\u5c4f\\u5e94\\u7528\\u8fd0\\u884c\\u65f6\\u4e0d\\u5f39\\u51fa\\u7a0b\\u5e8f\\u575e\", L\"Emp\\u00eache l'apparition du Dock en plein \\u00e9cran\"}},{nl}"
    f"        {{L\"dock.locked\", 0, 0xE72E, L\"Lock Dock order\", L\"\\u9501\\u5b9a\\u7a0b\\u5e8f\\u575e\\u987a\\u5e8f\", L\"Verrouiller l'ordre du Dock\",{nl}"
    f"         L\"Prevent dragging icons to reorder or pin them\", L\"\\u7981\\u6b62\\u62d6\\u62fd\\u8c03\\u6574\\u56fe\\u6807\\u987a\\u5e8f\", L\"Emp\\u00eache de r\\u00e9organiser les ic\\u00f4nes par glisser-d\\u00e9poser\"}},{nl}"
    f"        {{L\"dock.squircleIcons\", 1, 0xF0E2, L\"macOS Squircle Icons\", L\"macOS \\u5706\\u89d2\\u56fe\\u6807\", L\"Ic\\u00f4nes Squircle macOS\",{nl}"
    f"         L\"Wrap round or irregular icons into uniform macOS squircle tiles\", L\"\\u5c06\\u5706\\u5f62\\u6216\\u4e0d\\u89c4\\u5219\\u56fe\\u6807\\u7edf\\u4e00\\u4e3a macOS \\u8d85\\u692d\\u5706\\u8d34\\u7247\", L\"Uniformise les ic\\u00f4nes dans des tuiles squircle macOS\"}},{nl}"
    f"        {{L\"dock.macosIconPack\", 0, 0xE8B9, L\"macOS Icon Pack (Dock)\", L\"macOS \\u56fe\\u6807\\u5305\\uff08\\u7a0b\\u5e8f\\u575e\\uff09\", L\"Pack d'ic\\u00f4nes macOS (Dock)\",{nl}"
    f"         L\"Use macOS Tahoe/Sequoia icons for Finder, Activity Monitor, Trash and supported Dock apps\", L\"\\u4e3a\\u8bbf\\u8fbe\\u3001\\u6d3b\\u52a8\\u76d1\\u89c6\\u5668\\u3001\\u5e9f\\u7eb8\\u7bd3\\u53ca\\u5e38\\u7528\\u5e94\\u7528\\u542f\\u7528 macOS \\u56fe\\u6807\", L\"Utilise les ic\\u00f4nes macOS pour Finder, Moniteur, Corbeille et les apps reconnues\"}},{nl}"
    f"        {{L\"dock.background\", 1, 0xE790, L\"Show background pill\", L\"\\u663e\\u793a\\u80cc\\u666f\\u80f6\\u56ca\", L\"Afficher le fond du Dock\",{nl}"
    f"         L\"Draw the translucent dark capsule behind Dock icons\", L\"\\u5728\\u56fe\\u6807\\u540e\\u65b9\\u7ed8\\u5236\\u534a\\u900f\\u660e\\u6df1\\u8272\\u80f6\\u56ca\\u80cc\\u666f\", L\"Affiche la capsule translucide derri\\u00e8re les ic\\u00f4nes\"}},{nl}"
    f"        {{L\"dock.dotIndicator\", 1, 0xE915, L\"Active app indicator dot\", L\"\\u8fd0\\u884c\\u6307\\u793a\\u70b9\", L\"Point d'application active\",{nl}"
    f"         L\"Show a dot underneath running apps\", L\"\\u5728\\u6b63\\u5728\\u8fd0\\u884c\\u7684\\u5e94\\u7528\\u4e0b\\u65b9\\u663e\\u793a\\u6307\\u793a\\u70b9\", L\"Affiche un point sous les applications ouvertes\"}},{nl}"
    f"        {{L\"dock.separator\", 1, 0xE76F, L\"Pinned & running separator\", L\"\\u56fa\\u5b9a\\u4e0e\\u5e94\\u7528\\u5206\\u9694\\u7ebf\", L\"S\\u00e9parateur \\u00e9pingl\\u00e9es / ouvertes\",{nl}"
    f"         L\"Draw a vertical divider between pinned and unpinned running apps\", L\"\\u5728\\u5df2\\u56fa\\u5b9a\\u4e0e\\u4e34\\u65f6\\u8fd0\\u884c\\u5e94\\u7528\\u4e4b\\u95f4\\u663e\\u793a\\u5206\\u9694\\u7ebf\", L\"Ajoute un s\\u00e9parateur entre apps \\u00e9pingl\\u00e9es et ouvertes\"}},{nl}"
    f"        {{L\"icons.bounceOnLaunch\", 1, 0xEC4A, L\"Bounce icon on launch\", L\"\\u542f\\u52a8\\u65f6\\u56fe\\u6807\\u5f39\\u8df3\", L\"Rebond de l'ic\\u00f4ne au lancement\",{nl}"
    f"         L\"Animate a brief bounce when launching an app from the Dock\", L\"\\u4ece\\u7a0b\\u5e8f\\u575e\\u542f\\u52a8\\u5e94\\u7528\\u65f6\\u64ad\\u653e\\u5f39\\u8df3\\u52a8\\u753b\", L\"Fait rebondir bri\\u00e8vement l'ic\\u00f4ne au lancement\"}},{nl}"
    f"        {{L\"icons.replaceStartButton\", 1, 0xE71D, L\"Show Launchpad button\", L\"\\u663e\\u793a\\u542f\\u52a8\\u53f0\\u6309\\u94ae\", L\"Afficher le bouton Launchpad\",{nl}"
    f"         L\"Include the 9-dot Launchpad launcher icon on the left of the Dock\", L\"\\u5728\\u7a0b\\u5e8f\\u575e\\u5de6\\u4fa7\\u663e\\u793a\\u4e5d\\u5bab\\u683c\\u542f\\u52a8\\u53f0\\u56fe\\u6807\", L\"Affiche l'ic\\u00f4ne Launchpad \\u00e0 gauche du Dock\"}},{nl}"
    f"        {{L\"dock.showFinder\", 1, 0xE8B7, L\"Finder shortcut\", L\"\\u8bbf\\u8fbe\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Raccourci Finder\",{nl}"
    f"         L\"Show the built-in MacFinder shortcut in the Dock\", L\"\\u5728\\u7a0b\\u5e8f\\u575e\\u4e2d\\u663e\\u793a\\u5185\\u7f6e MacFinder \\u5feb\\u6377\\u65b9\\u5f0f\", L\"Afficher le raccourci int\\u00e9gr\\u00e9 vers MacFinder dans le Dock\"}},{nl}"
    f"        {{L\"dock.showTaskManager\", 0, 0xE9D9, L\"Activity Monitor shortcut\", L\"\\u6d3b\\u52a8\\u76d1\\u89c6\\u5668\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Raccourci Moniteur d'activit\\u00e9\",{nl}"
    f"         L\"Show the custom Task Manager (MacActivityMonitor) shortcut in the Dock\", L\"\\u5728\\u7a0b\\u5e8f\\u575e\\u4e2d\\u663e\\u793a\\u81ea\\u5b9a\\u4e49\\u4efb\\u52a1\\u7ba1\\u7406\\u5668\\uff08MacActivityMonitor\\uff09\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Afficher le raccourci vers le gestionnaire des t\\u00e2ches custom dans le Dock\"}},{nl}"
    f"        {{L\"dock.showRecycleBin\", 0, 0xE74D, L\"Recycle Bin shortcut\", L\"\\u56de\\u6536\\u7ad9\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Raccourci Corbeille\",{nl}"
    f"         L\"Show the Recycle Bin shortcut at the end of the Dock\", L\"\\u5728\\u7a0b\\u5e8f\\u575e\\u672b\\u5c3e\\u663e\\u793a\\u56de\\u6536\\u7ad9\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Afficher le raccourci vers la Corbeille \\u00e0 la fin du Dock\"}},{nl}"
    f"        {{L\"audio.hwInterfaceControl\", 0, 0xE7F5, L\"Hardware audio interface volume\", L\"\\u58f0\\u5361\\u786c\\u4ef6\\u97f3\\u91cf\\u63a7\\u5236\", L\"Contr\\u00f4le mat\\u00e9riel carte son\",{nl}"
    f"         L\"Route keyboard volume wheel to your USB audio interface DSP (e.g. LEWITT CONNECT 6)\", L\"\\u5c06\\u952e\\u76d8\\u97f3\\u91cf\\u6eda\\u8f6e\\u6620\\u5c04\\u5230 USB \\u58f0\\u5361 DSP \\u786c\\u4ef6\\u8f93\\u51fa\\uff08\\u5982 LEWITT CONNECT 6\\uff09\", L\"Pilote directement le fader DSP de votre carte son USB (ex. LEWITT CONNECT 6) avec la molette du clavier\"}},{nl}"
    f"        {{L\"anim.windowAnimations\", 0, 0xE945, L\"Window animations\", L\"\\u7a97\\u53e3\\u52a8\\u753b\", L\"Animations de fen\\u00eatres\",{nl}"
    f"         L\"Smooth GPU-composited open, close, minimize, restore and switch animations (0% idle CPU)\", L\"\\u542f\\u7528\\u4f4e\\u5f00\\u9500 GPU \\u7a97\\u53e3\\u6253\\u5f00\\u3001\\u5173\\u95ed\\u3001\\u6700\\u5c0f\\u5316\\u3001\\u8fd8\\u539f\\u4e0e\\u5207\\u6362\\u52a8\\u753b\\uff08\\u7a7a\\u95f2 0% CPU\\uff09\", L\"Animations GPU fluides d'ouverture, fermeture, r\\u00e9duction, restauration et bascule (0% CPU au repos)\"}},{nl}"
    f"        {{L\"anim.switchAnim\", 1, 0xE8AB, L\"Alt+Tab switch animation\", L\"Alt+Tab \\u5207\\u6362\\u52a8\\u753b\", L\"Animation de bascule Alt+Tab\",{nl}"
    f"         L\"Play a subtle smooth transition when switching windows with Alt+Tab\", L\"\\u4f7f\\u7528 Alt+Tab \\u5207\\u6362\\u7a97\\u53e3\\u65f6\\u64ad\\u653e\\u8f7b\\u76c8\\u7684\\u8fc7\\u6e21\\u52a8\\u753b\", L\"Joue une transition fluide lors du changement de fen\\u00eatre avec Alt+Tab\"}},{nl}"
    f"        {{L\"dock.hideOverBorderlessFullscreen\", 1, 0xE740, L\"Hide Dock over borderless games\", L\"\\u65e0\\u8fb9\\u6846\\u5168\\u5c4f\\u6e38\\u620f\\u65f6\\u9690\\u85cf Dock\", L\"Masquer le Dock sur jeux plein \\u00e9cran sans bordure\",{nl}"
    f"         L\"Keep Dock hidden over borderless fullscreen games and videos\", L\"\\u5728\\u65e0\\u8fb9\\u6846\\u5168\\u5c4f\\u6e38\\u620f\\u6216\\u89c6\\u9891\\u4e0a\\u4fdd\\u6301\\u9690\\u85cf\", L\"Garde le Dock masqu\\u00e9 sur les jeux et vid\\u00e9os sans bordure\"}},{nl}"
    f"        {{L\"dock.showTerminal\", 0, 0xE756, L\"Terminal shortcut\", L\"\\u7ec8\\u7aef\\u5feb\\u6377\\u65b9\\u5f0f\", L\"Raccourci Terminal\",{nl}"
    f"         L\"Show the built-in MacTerminal shortcut in the Dock\", L\"\\u5728\\u7a0b\\u5e8f\\u575e\\u4e2d\\u663e\\u793a MacTerminal \\u5feb\\u6377\\u65b9\\u5f0f\", L\"Afficher le raccourci vers MacTerminal dans le Dock\"}},{nl}"
    f"        {{L\"shell.winSnap\", 1, 0xE8A9, L\"Window snap (Win+Arrows / Win+M)\", L\"\\u7a97\\u53e3\\u8d34\\u9760 (Win+\\u65b9\\u5411\\u952e / Win+M)\", L\"Ancrage fen\\u00eatres (Win+Fl\\u00e8ches / Win+M)\",{nl}"
    f"         L\"Snap foreground windows to halves/quarters with Win+Arrows or minimize all with Win+M\", L\"\\u4f7f\\u7528 Win+\\u65b9\\u5411\\u952e\\u534a\\u5c4f/\\u56db\\u5206\\u5c4f\\u8d34\\u9760\\uff0cWin+M \\u5168\\u90e8\\u6700\\u5c0f\\u5316\", L\"Ancre les fen\\u00eatres en moiti\\u00e9/quart avec Win+Fl\\u00e8ches et r\\u00e9duit tout avec Win+M\"}},{nl}"
    f"        {{L\"alttab.slidingGlass\", 1, 0xE8AB, L\"Alt+Tab sliding glass card\", L\"Alt+Tab \\u6ed1\\u52a8\\u73bb\\u7483\\u9009\\u4e2d\\u6846\", L\"Carte en verre glissante Alt+Tab\",{nl}"
    f"         L\"Spring-animate the active selection highlight in Alt+Tab\", L\"\\u5728 Alt+Tab \\u4e2d\\u5e73\\u6ed1\\u6ed1\\u52a8\\u9009\\u4e2d\\u73bb\\u7483\\u5361\\u7247\", L\"Anime le surlignage en verre glissant dans Alt+Tab\"}},{nl}"
    f"        {{L\"hypermouse.enabled\", 0, 0xE8B0, L\"HyperMouse cursor motion blur\", L\"HyperMouse \\u9f20\\u6807\\u8fd0\\u52a8\\u6a21\\u7cca\", L\"HyperMouse (flou de mouvement du curseur)\",{nl}"
    f"         L\"Optional Raw Input cursor trail helper (0.000% idle CPU, off by default)\", L\"\\u53ef\\u9009 Raw Input \\u9f20\\u6807\\u62d6\\u5f71 (\\u7a7a\\u95f2 0% CPU\\uff0c\\u9ed8\\u8ba4\\u5173\\u95ed)\", L\"Tra\\u00een\\u00e9e fluide du curseur via Raw Input (0% CPU au repos, d\\u00e9sactiv\\u00e9 par d\\u00e9faut)\"}},{nl}"
    f"        {{L\"dock.showOverMaximized\", 0, 0xE923, L\"Show Dock over maximized windows\", L\"\\u6700\\u5927\\u5316\\u7a97\\u53e3\\u4e0a\\u663e\\u793a\\u7a0b\\u5e8f\\u575e\", L\"Afficher le Dock sur les fen\\u00eatres agrandies\",{nl}"
    f"         L\"Keep the Dock reachable over maximized windows (matters in Shell mode)\", L\"\\u6700\\u5927\\u5316\\u7a97\\u53e3\\u4e0a\\u4ecd\\u53ef\\u5524\\u51fa\\u7a0b\\u5e8f\\u575e\\uff08Shell \\u6a21\\u5f0f\\u4e0b\\u751f\\u6548\\uff09\", L\"Garde le Dock accessible sur les fen\\u00eatres agrandies (utile en mode Shell)\"}},{nl}"
    f"        {{L\"theme.hgFreeze\", 1, 0xE769, L\"Freeze HyperGlass when unfocused\", L\"\\u5931\\u53bb\\u7126\\u70b9\\u65f6\\u51bb\\u7ed3 HyperGlass\", L\"Figer HyperGlass hors focus\",{nl}"
    f"         L\"Stop capturing behind unfocused windows (0% GPU)\", L\"\\u672a\\u805a\\u7126\\u65f6\\u505c\\u6b62\\u6355\\u83b7\\u80cc\\u666f\\uff080% GPU\\uff09\", L\"Arr\\u00eate la capture quand la fen\\u00eatre est inactive (0% GPU)\"}},{nl}"
    f"        {{L\"desktop.removeBottomLimit\", 0, 0xE7B1, L\"Remove desktop limit\", L\"\\u79fb\\u9664\\u684c\\u9762\\u9650\\u5236\", L\"Retirer la limite du bureau\",{nl}"
    f"         L\"Let desktop icons use the full screen height (top and bottom), with a small edge margin\", L\"\\u5141\\u8bb8\\u684c\\u9762\\u56fe\\u6807\\u4f7f\\u7528\\u6574\\u4e2a\\u5c4f\\u5e55\\u9ad8\\u5ea6\\uff08\\u4e0a\\u4e0b\\u4fdd\\u7559\\u5c0f\\u8fb9\\u8ddd\\uff09\", L\"Autorise les ic\\u00f4nes du bureau sur toute la hauteur (petite marge en haut et en bas)\"}},{nl}"
    f"    }};{nl}"
    f"    static inline PCWSTR AnimOpenLabel(int idx) {{{nl}"
    f"        switch (idx) {{{nl}"
    f"            case 0: return StandaloneDockText(L\"Off\", L\"\\u5173\\u95ed\", L\"D\\u00e9sactiv\\u00e9\");{nl}"
    f"            case 1: return StandaloneDockText(L\"Pop from Dock\", L\"\\u4ece\\u7a0b\\u5e8f\\u575e\\u5f39\\u51fa\", L\"Depuis le Dock\");{nl}"
    f"            case 2: return StandaloneDockText(L\"Genie from Dock\", L\"\\u795e\\u706f\\u5f39\\u51fa\", L\"G\\u00e9nie du Dock\");{nl}"
    f"            case 3: return StandaloneDockText(L\"Spring Scale\", L\"\\u5f39\\u7c27\\u7f29\\u653e\", L\"Ressort & Fondu\");{nl}"
    f"            case 4: return StandaloneDockText(L\"KDE Glide (3D)\", L\"KDE 3D \\u6ed1\\u5165\", L\"Gliss\\u00e9 3D (KDE)\");{nl}"
    f"            case 5: return StandaloneDockText(L\"Sheet Drop (3D)\", L\"macOS \\u6298\\u53e0\\u5c55\\u5f00\", L\"Volet 3D (macOS)\");{nl}"
    f"            case 6: return StandaloneDockText(L\"Liquid Bloom\", L\"\\u6db2\\u6001\\u5149\\u6655\", L\"Onde liquide\");{nl}"
    f"            default: return StandaloneDockText(L\"Pop from Dock\", L\"\\u4ece\\u7a0b\\u5e8f\\u575e\\u5f39\\u51fa\", L\"Depuis le Dock\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    static inline PCWSTR AnimMinLabel(int idx) {{{nl}"
    f"        switch (idx) {{{nl}"
    f"            case 0: return StandaloneDockText(L\"Off\", L\"\\u5173\\u95ed\", L\"D\\u00e9sactiv\\u00e9\");{nl}"
    f"            case 1: return StandaloneDockText(L\"Spring Scale\", L\"\\u5f39\\u7c27\\u7f29\\u653e\", L\"Ressort & Fondu\");{nl}"
    f"            case 2: return StandaloneDockText(L\"Dock Spring\", L\"\\u7a0b\\u5e8f\\u575e\\u5f39\\u5c04\", L\"Ressort Dock\");{nl}"
    f"            case 3: return StandaloneDockText(L\"Genie (Lamp)\", L\"\\u795e\\u706f\\u6548\\u679c\", L\"G\\u00e9nie (Lampe)\");{nl}"
    f"            case 4: return StandaloneDockText(L\"KDE Glide (3D)\", L\"KDE 3D \\u6ed1\\u51fa\", L\"Gliss\\u00e9 3D (KDE)\");{nl}"
    f"            case 5: return StandaloneDockText(L\"Origami Fold\", L\"3D \\u6298\\u7eb8\\u6536\\u8d77\", L\"Pliage Origami\");{nl}"
    f"            default: return StandaloneDockText(L\"Genie (Lamp)\", L\"\\u795e\\u706f\\u6548\\u679c\", L\"G\\u00e9nie (Lampe)\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    static inline PCWSTR AnimCloseLabel(int idx) {{{nl}"
    f"        switch (idx) {{{nl}"
    f"            case 0: return StandaloneDockText(L\"Off\", L\"\\u5173\\u95ed\", L\"D\\u00e9sactiv\\u00e9\");{nl}"
    f"            case 1: return StandaloneDockText(L\"Disintegration\", L\"\\u7c92\\u5b50\\u6d88\\u878d\", L\"D\\u00e9sint\\u00e9gration\");{nl}"
    f"            case 2: return StandaloneDockText(L\"Thanos Dust\", L\"\\u7070\\u98de\\u70df\\u706d\", L\"Poussi\\u00e8re\");{nl}"
    f"            case 3: return StandaloneDockText(L\"Glass Shatter\", L\"\\u73bb\\u7483\\u788e\\u88c2\", L\"\\u00c9clats de verre\");{nl}"
    f"            case 4: return StandaloneDockText(L\"Retro TV Off\", L\"\\u590d\\u53e4\\u5173\\u673a\", L\"TV r\\u00e9tro\");{nl}"
    f"            case 5: return StandaloneDockText(L\"Spring Fade\", L\"\\u5f39\\u7c27\\u6de1\\u51fa\", L\"Ressort & Fondu\");{nl}"
    f"            case 6: return StandaloneDockText(L\"Fire Burn\", L\"\\u706b\\u7130\\u711a\\u6bc1\", L\"Flammes (KDE)\");{nl}"
    f"            case 7: return StandaloneDockText(L\"KDE Glide (3D)\", L\"KDE 3D \\u6ed1\\u51fa\", L\"Gliss\\u00e9 3D (KDE)\");{nl}"
    f"            default: return StandaloneDockText(L\"Disintegration\", L\"\\u7c92\\u5b50\\u6d88\\u878d\", L\"D\\u00e9sint\\u00e9gration\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    static constexpr DockSliderSpec kAnimSliders[kAnimSliderCount] = {{{nl}"
    f"        {{L\"anim.openDurationMs\", 100, 800, 260, 20, L\" ms\", 0xE916, L\"Open animation duration\", L\"\\u6253\\u5f00\\u52a8\\u753b\\u65f6\\u957f\", L\"Dur\\u00e9e d'ouverture\",{nl}"
    f"         L\"Duration for window open & launch animations\", L\"\\u7a97\\u53e3\\u6253\\u5f00\\u4e0e\\u4ece\\u7a0b\\u5e8f\\u575e\\u542f\\u52a8\\u52a8\\u753b\\u7684\\u6301\\u7eed\\u65f6\\u95f4\", L\"Dur\\u00e9e des animations d'ouverture et de lancement\"}},{nl}"
    f"        {{L\"anim.minDurationMs\", 100, 800, 260, 20, L\" ms\", 0xE916, L\"Minimize & restore duration\", L\"\\u6700\\u5c0f\\u5316\\u4e0e\\u8fd8\\u539f\\u65f6\\u957f\", L\"Dur\\u00e9e de r\\u00e9duction / restauration\",{nl}"
    f"         L\"Duration for window minimize and restore animations\", L\"\\u7a97\\u53e3\\u6700\\u5c0f\\u5316\\u4e0e\\u8fd8\\u539f\\u52a8\\u753b\\u7684\\u6301\\u7eed\\u65f6\\u95f4\", L\"Dur\\u00e9e des animations de r\\u00e9duction et de restauration\"}},{nl}"
    f"        {{L\"anim.closeDurationMs\", 100, 800, 260, 20, L\" ms\", 0xE916, L\"Close animation duration\", L\"\\u5173\\u95ed\\u52a8\\u753b\\u65f6\\u957f\", L\"Dur\\u00e9e de fermeture\",{nl}"
    f"         L\"Duration for window close animations\", L\"\\u7a97\\u53e3\\u5173\\u95ed\\u7279\\u6548\\u52a8\\u753b\\u7684\\u6301\\u7eed\\u65f6\\u95f4\", L\"Dur\\u00e9e des animations de fermeture\"}},{nl}"
    f"    }};{nl}"
    f"    static inline int GetAnimSliderValue(int idx) {{{nl}"
    f"        if (idx < 0 || idx >= kAnimSliderCount) return 260;{nl}"
    f"        const auto& sl = kAnimSliders[idx];{nl}"
    f"        int legacyMs = 260;{nl}"
    f"        switch (WhShim_GetSettingInt(L\"anim.speed\", 1)) {{{nl}"
    f"            case 0: legacyMs = 180; break;{nl}"
    f"            case 2: legacyMs = 350; break;{nl}"
    f"            case 3: legacyMs = 440; break;{nl}"
    f"            default: legacyMs = 260; break;{nl}"
    f"        }}{nl}"
    f"        return std::clamp(WhShim_GetSettingInt(sl.key, legacyMs), sl.min, sl.max);{nl}"
    f"    }}{nl}"
    f"    static inline PCWSTR DockIconThemeLabel(int idx) {{{nl}"
    f"        switch (idx) {{{nl}"
    f"            case 1: return StandaloneDockText(L\"Dark\", L\"\\u6df1\\u8272\", L\"Sombre\");{nl}"
    f"            case 2: return StandaloneDockText(L\"Light\", L\"\\u6d45\\u8272\", L\"Clair\");{nl}"
    f"            default: return StandaloneDockText(L\"Auto\", L\"\\u81ea\\u52a8\", L\"Auto\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    static inline PCWSTR AudioOutputLabel(int idx) {{{nl}"
    f"        switch (idx) {{{nl}"
    f"            case 0: return StandaloneDockText(L\"Speakers\", L\"\\u97f3\\u7bb1\", L\"Enceintes\");{nl}"
    f"            case 1: return StandaloneDockText(L\"Headphone 1\", L\"\\u8033\\u673a 1\", L\"Casque 1\");{nl}"
    f"            case 2: return StandaloneDockText(L\"Headphone 2\", L\"\\u8033\\u673a 2\", L\"Casque 2\");{nl}"
    f"            case 3: return StandaloneDockText(L\"Loopback 1\", L\"\\u5185\\u5f55 1\", L\"Loopback 1\");{nl}"
    f"            default: return StandaloneDockText(L\"Speakers\", L\"\\u97f3\\u7bb1\", L\"Enceintes\");{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    static constexpr DockSliderSpec kDockSliders[kDockSliderCount] = {{{nl}"
    f"        {{L\"dock.iconSize\", 24, 64, 44, 2, L\" px\", 0xE740, L\"Icon size\", L\"\\u56fe\\u6807\\u5927\\u5c0f\", L\"Taille des ic\\u00f4nes\",{nl}"
    f"         L\"Base icon size before hover magnification\", L\"\\u672a\\u653e\\u5927\\u65f6\\u7684\\u57fa\\u7840\\u56fe\\u6807\\u5c3a\\u5bf8\", L\"Taille de base des ic\\u00f4nes au repos\"}},{nl}"
    f"        {{L\"dock.iconGap\", 0, 32, 10, 1, L\" px\", 0xE9A6, L\"Icon spacing\", L\"\\u56fe\\u6807\\u95f4\\u8ddd\", L\"Espacement des ic\\u00f4nes\",{nl}"
    f"         L\"Horizontal gap between Dock icons\", L\"\\u7a0b\\u5e8f\\u575e\\u56fe\\u6807\\u4e4b\\u95f4\\u7684\\u6c34\\u5e73\\u95f4\\u8ddd\", L\"Espace horizontal entre les ic\\u00f4nes\"}},{nl}"
    f"        {{L\"dock.bottomGap\", 0, 24, 2, 1, L\" px\", 0xE74B, L\"Bottom margin\", L\"\\u5e95\\u90e8\\u8fb9\\u8ddd\", L\"Marge inf\\u00e9rieure\",{nl}"
    f"         L\"Distance from the bottom edge of the screen\", L\"\\u7a0b\\u5e8f\\u575e\\u8ddd\\u79bb\\u5c4f\\u5e55\\u5e95\\u90e8\\u7684\\u8fb9\\u8ddd\", L\"Distance depuis le bas de l'\\u00e9cran\"}},{nl}"
    f"        {{L\"dock.cornerRadius\", 0, 32, 22, 1, L\" px\", 0xE71A, L\"Corner radius\", L\"\\u5706\\u89d2\\u534a\\u5f84\", L\"Rayon des coins\",{nl}"
    f"         L\"Roundness of the Dock background pill\", L\"\\u7a0b\\u5e8f\\u575e\\u80cc\\u666f\\u80f6\\u56ca\\u7684\\u5706\\u89d2\\u5927\\u5c0f\", L\"Arrondi de la capsule de fond du Dock\"}},{nl}"
    f"        {{L\"dock.backgroundOpacity\", 0, 100, 50, 5, L\"%\", 0xE790, L\"Background opacity\", L\"\\u80cc\\u666f\\u4e0d\\u900f\\u660e\\u5ea6\", L\"Opacit\\u00e9 du fond\",{nl}"
    f"         L\"Transparency of the Dock capsule\", L\"\\u7a0b\\u5e8f\\u575e\\u80cc\\u666f\\u80f6\\u56ca\\u7684\\u4e0d\\u900f\\u660e\\u5ea6\", L\"Opacit\\u00e9 de la barre du Dock\"}},{nl}"
    f"        {{L\"icons.magnification\", 100, 200, 125, 5, L\"%\", 0xE8A3, L\"Hover magnification\", L\"\\u60ac\\u505c\\u653e\\u5927\\u500d\\u7387\", L\"Agrandissement au survol\",{nl}"
    f"         L\"Maximum zoom scale when hovering an icon (100% disables zoom)\", L\"\\u9f20\\u6807\\u60ac\\u505c\\u65f6\\u56fe\\u6807\\u7684\\u6700\\u5927\\u653e\\u5927\\u6bd4\\u4f8b\\uff08100% \\u4e3a\\u5173\\u95ed\\uff09\", L\"Facteur de zoom au survol (100% = d\\u00e9sactiv\\u00e9)\"}},{nl}"
    f"        {{L\"icons.magnificationRange\", 40, 300, 150, 10, L\" px\", 0xE7C9, L\"Magnification range\", L\"\\u653e\\u5927\\u4f5c\\u7528\\u8303\\u56f4\", L\"Port\\u00e9e d'agrandissement\",{nl}"
    f"         L\"How wide the magnification wave spreads to neighboring icons\", L\"\\u653e\\u5927\\u6ce2\\u5f62\\u5f71\\u54cd\\u76f8\\u90bb\\u56fe\\u6807\\u7684\\u8303\\u56f4\\u5bbd\\u5ea6\", L\"Largeur d'effet de l'agrandissement sur les ic\\u00f4nes voisines\"}},{nl}"
    f"        {{L\"hiding.hideDelay\", 0, 2000, 400, 50, L\" ms\", 0xE916, L\"Auto-hide delay\", L\"\\u81ea\\u52a8\\u9690\\u85cf\\u5ef6\\u8fdf\", L\"D\\u00e9lai de masquage\",{nl}"
    f"         L\"Wait time after the cursor leaves before hiding the Dock\", L\"\\u9f20\\u6807\\u79bb\\u5f00\\u540e\\u5ef6\\u8fdf\\u591a\\u4e45\\u5f00\\u59cb\\u9690\\u85cf\", L\"Temps d'attente avant de masquer le Dock\"}},{nl}"
    f"        {{L\"hiding.showDuration\", 0, 1000, 260, 20, L\" ms\", 0xEC4A, L\"Show animation duration\", L\"\\u663e\\u793a\\u52a8\\u753b\\u65f6\\u957f\", L\"Dur\\u00e9e d'apparition\",{nl}"
    f"         L\"Slide-in animation duration when showing the Dock\", L\"\\u7a0b\\u5e8f\\u575e\\u5f39\\u51fa\\u52a8\\u753b\\u7684\\u6301\\u7eed\\u65f6\\u95f4\", L\"Dur\\u00e9e de l'animation d'apparition du Dock\"}},{nl}"
    f"        {{L\"hiding.hideDuration\", 0, 1000, 220, 20, L\" ms\", 0xEC4A, L\"Hide animation duration\", L\"\\u9690\\u85cf\\u52a8\\u753b\\u65f6\\u957f\", L\"Dur\\u00e9e de masquage\",{nl}"
    f"         L\"Slide-out animation duration when hiding the Dock\", L\"\\u7a0b\\u5e8f\\u575e\\u6536\\u8d77\\u52a8\\u753b\\u7684\\u6301\\u7eed\\u65f6\\u95f4\", L\"Dur\\u00e9e de l'animation de masquage du Dock\"}},{nl}"
    f"        {{L\"hypermouse.opacity\", 15, 90, 45, 5, L\"%\", 0xE8B0, L\"HyperMouse trail opacity\", L\"HyperMouse \\u62d6\\u5f71\\u4e0d\\u900f\\u660e\\u5ea6\", L\"Opacit\\u00e9 de la tra\\u00een\\u00e9e HyperMouse\",{nl}"
    f"         L\"Maximum opacity of the cursor motion blur trail\", L\"\\u9f20\\u6807\\u8fd0\\u52a8\\u6a21\\u7cca\\u62d6\\u5f71\\u6700\\u5927\\u4e0d\\u900f\\u660e\\u5ea6\", L\"Opacit\\u00e9 maximale de la tra\\u00een\\u00e9e du curseur\"}},{nl}"
    f"        {{L\"hypermouse.lengthMs\", 15, 80, 35, 5, L\" ms\", 0xE916, L\"HyperMouse trail length\", L\"HyperMouse \\u62d6\\u5f71\\u65f6\\u957f\", L\"Dur\\u00e9e de la tra\\u00een\\u00e9e HyperMouse\",{nl}"
    f"         L\"Temporal shutter length of the motion blur trail\", L\"\\u6a21\\u7cca\\u62d6\\u5f71\\u65f6\\u95f4\\u7a97\\u53e3\", L\"Dur\\u00e9e de r\\u00e9manence du flou de mouvement\"}},{nl}"
    f"        {{L\"hypermouse.speedCmS\", 10, 120, 35, 5, L\" cm/s\", 0xEC4A, L\"HyperMouse speed threshold\", L\"HyperMouse \\u89e6\\u53d1\\u901f\\u5ea6\\u9608\\u503c\", L\"Seuil de vitesse HyperMouse\",{nl}"
    f"         L\"Minimum physical cursor speed required to activate the trail\", L\"\\u89e6\\u53d1\\u62d6\\u5f71\\u6240\\u9700\\u7684\\u6700\\u5c0f\\u7269\\u7406\\u79fb\\u52a8\\u901f\\u5ea6\", L\"Vitesse minimale du curseur pour activer le flou\"}},{nl}"
    f"        {{L\"theme.hgFrost\", 0, 100, 65, 5, L\"%\", 0xE790, L\"HyperGlass frost\", L\"HyperGlass \\u78e8\\u7802\", L\"Givre HyperGlass\",{nl}"
    f"         L\"Blur of the HyperGlass backdrop\", L\"HyperGlass \\u80cc\\u666f\\u6a21\\u7cca\\u7a0b\\u5ea6\", L\"Flou du fond HyperGlass\"}},{nl}"
    f"        {{L\"theme.hgRefraction\", 0, 100, 45, 5, L\"%\", 0xE790, L\"HyperGlass refraction\", L\"HyperGlass \\u6298\\u5c04\", L\"R\\u00e9fraction HyperGlass\",{nl}"
    f"         L\"Bending of light at the edges\", L\"\\u8fb9\\u7f18\\u5149\\u7ebf\\u6298\\u5c04\\u5f3a\\u5ea6\", L\"D\\u00e9viation de la lumi\\u00e8re sur les bords\"}},{nl}"
    f"        {{L\"theme.hgTint\", 0, 100, 35, 5, L\"%\", 0xE790, L\"HyperGlass tint\", L\"HyperGlass \\u7740\\u8272\", L\"Teinte HyperGlass\",{nl}"
    f"         L\"Color tint of the glass\", L\"\\u73bb\\u7483\\u7740\\u8272\\u5f3a\\u5ea6\", L\"Intensit\\u00e9 de la teinte du verre\"}},{nl}"
    f"        {{L\"theme.hgSaturation\", 50, 180, 118, 5, L\"%\", 0xE790, L\"HyperGlass saturation\", L\"HyperGlass \\u9971\\u548c\\u5ea6\", L\"Saturation HyperGlass\",{nl}"
    f"         L\"Color saturation behind the glass\", L\"\\u73bb\\u7483\\u540e\\u65b9\\u7684\\u8272\\u5f69\\u9971\\u548c\\u5ea6\", L\"Saturation des couleurs derri\\u00e8re le verre\"}},{nl}"
    f"        {{L\"desktop.iconSpacing\", -24, 40, 0, 2, L\" px\", 0xE8CB, L\"Desktop icon spacing\", L\"\\u684c\\u9762\\u56fe\\u6807\\u95f4\\u8ddd\", L\"Espacement des ic\\u00f4nes du bureau\",{nl}"
    f"         L\"Reduce or increase the vertical spacing between desktop icons\", L\"\\u8c03\\u6574\\u684c\\u9762\\u56fe\\u6807\\u4e4b\\u95f4\\u7684\\u5782\\u76f4\\u95f4\\u8ddd\", L\"R\\u00e9duit ou augmente l'\\u00e9cart vertical entre les ic\\u00f4nes du bureau\"}},{nl}"
    f"    }};{nl}"
    f"    static inline bool GetDockToggleValue(int idx) {{{nl}"
    f"        if (idx < 0 || idx >= kDockToggleCount) return false;{nl}"
    f"        return WhShim_GetSettingInt(kDockToggles[idx].key, kDockToggles[idx].defVal) != 0;{nl}"
    f"    }}{nl}"
    f"    static inline int GetDockSliderValue(int idx) {{{nl}"
    f"        if (idx < 0 || idx >= kDockSliderCount) return 0;{nl}"
    f"        const auto& sl = kDockSliders[idx];{nl}"
    f"        return std::clamp(WhShim_GetSettingInt(sl.key, sl.usual), sl.min, sl.max);{nl}"
    f"    }}{nl}"
    f"    static inline bool IsDockKey(PCWSTR k) {{{nl}"
    f"        return !wcsncmp(k, L\"dock.\", 5) || !wcsncmp(k, L\"hiding.\", 7) || !wcsncmp(k, L\"icons.\", 6) || !wcsncmp(k, L\"desktop.\", 8);{nl}"
    f"    }}{nl}"
    f"    static inline void ResetAllDockSettings() {{{nl}"
    f"        for (const auto& t : kDockToggles) if (IsDockKey(t.key)) WhShim_SetSettingInt(t.key, t.defVal);{nl}"
    f"        for (const auto& sl : kDockSliders) WhShim_SetSettingInt(sl.key, sl.usual);{nl}"
    f"        WhShim_SetSettingInt(L\"dock.iconTheme\", 0);{nl}"
    f"        WhShim_SetSettingInt(L\"dock.backdropMode\", 0);{nl}"
    f"        WhShim_NotifyDockSettingsChanged();{nl}"
    f"    }}{nl}"
    f"    void SetDockSliderAt(int si, POINT pt, bool keep);{nl}"
    f"    void SetAnimSliderAt(int si, POINT pt, bool keep);{nl}"
    f"    D2D1_RECT_F m_sizeRow[kIslandSliderCount]{{}},{nl}"
    f"        m_sizeSlider[kIslandSliderCount]{{}}, m_sizeReset[kIslandSliderCount]{{}},{nl}"
    f"        m_dockSliderRow[kDockSliderCount]{{}}, m_dockSlider[kDockSliderCount]{{}},{nl}"
    f"        m_dockReset[kDockSliderCount]{{}};{nl}"
    f"    D2D1_RECT_F m_animSliderRow[kAnimSliderCount]{{}}, m_animSlider[kAnimSliderCount]{{}},{nl}"
    f"        m_animReset[kAnimSliderCount]{{}};"
)
text = replace_exact(text, old_size_row_decl, new_size_row_decl, "Dock_ClassMembers")

old_dock_height = (
    f"        case SettingKind::Dock:{nl}"
    f"            return beside(std::round(150 * s), 44);"
)
new_dock_height = (
    f"        case SettingKind::Dock:{nl}"
    f"            if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"                return beside(std::round(52 * s), 34);{nl}"
    f"            }}{nl}"
    f"            if ((entry.value >= 100 && entry.value < 100 + kDockSliderCount) ||{nl}"
    f"                (entry.value >= 300 && entry.value < 300 + kAnimSliderCount)) {{{nl}"
    f"                return SettingNameHeight(entry, width) + std::round(40 * s);{nl}"
    f"            }}{nl}"
    f"            return beside(std::round(156 * s), 44);"
)
text = replace_exact(text, old_dock_height, new_dock_height, "Dock_SettingHeight")

old_dock_name = (
    f"        case SettingKind::Dock:{nl}"
    f"            return Tr(L\"The dock is set up in Windhawk\",{nl}"
    f"                      L\"A dock é configurada no Windhawk\");"
)
new_dock_name = (
    f"        case SettingKind::Dock: {{{nl}"
    f"            if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"                const auto& t = kDockToggles[entry.value];{nl}"
    f"                return StandaloneDockText(t.en, t.zh, t.fr);{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"                const int si = entry.value - 100;{nl}"
    f"                const auto& sl = kDockSliders[si];{nl}"
    f"                std::wstring name = StandaloneDockText(sl.en, sl.zh, sl.fr);{nl}"
    f"                name += L\" \\u00B7 \" + std::to_wstring(GetDockSliderValue(si)) + sl.unit;{nl}"
    f"                return name;{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 202) {{{nl}"
    f"                return StandaloneDockText(L\"Open & launch effect\",{nl}"
    f"                                          L\"\\u6253\\u5f00\\u4e0e\\u542f\\u52a8\\u52a8\\u753b\",{nl}"
    f"                                          L\"Effet d'ouverture\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 203) {{{nl}"
    f"                return StandaloneDockText(L\"Minimize & restore effect\",{nl}"
    f"                                          L\"\\u6700\\u5c0f\\u5316\\u4e0e\\u8fd8\\u539f\\u52a8\\u753b\",{nl}"
    f"                                          L\"R\\u00e9duction & restauration\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 204) {{{nl}"
    f"                return StandaloneDockText(L\"Close window effect\",{nl}"
    f"                                          L\"\\u5173\\u95ed\\u7a97\\u53e3\\u7279\\u6548\",{nl}"
    f"                                          L\"Effet de fermeture\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"                const int si = entry.value - 300;{nl}"
    f"                const auto& sl = kAnimSliders[si];{nl}"
    f"                std::wstring name = StandaloneDockText(sl.en, sl.zh, sl.fr);{nl}"
    f"                name += L\" \\u00B7 \" + std::to_wstring(GetAnimSliderValue(si)) + sl.unit;{nl}"
    f"                return name;{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 205) {{{nl}"
    f"                return StandaloneDockText(L\"Dock icon theme\",{nl}"
    f"                                          L\"\\u7a0b\\u5e8f\\u575e\\u56fe\\u6807\\u4e3b\\u9898\",{nl}"
    f"                                          L\"Th\\u00e8me d'ic\\u00f4nes du Dock\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 206) {{{nl}"
    f"                return StandaloneDockText(L\"Dock backdrop\",{nl}"
    f"                                          L\"\\u7a0b\\u5e8f\\u575e\\u80cc\\u666f\\u6750\\u8d28\",{nl}"
    f"                                          L\"Mat\\u00e9riau de fond du Dock\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 207) {{{nl}"
    f"                return StandaloneDockText(L\"Alt+Tab backdrop\",{nl}"
    f"                                          L\"Alt+Tab \\u80cc\\u666f\\u6750\\u8d28\",{nl}"
    f"                                          L\"Mat\\u00e9riau de fond Alt+Tab\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 201) {{{nl}"
    f"                return StandaloneDockText(L\"Audio interface output\",{nl}"
    f"                                          L\"\\u58f0\\u5361\\u63a7\\u5236\\u8f93\\u51fa\\u901a\\u9053\",{nl}"
    f"                                          L\"Sortie carte son contr\\u00f4l\\u00e9e\");{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= kAnimScreenValueBase && entry.value < kAnimScreenValueBase + kAnimScreenMax) {{{nl}"
    f"                const int ai = entry.value - kAnimScreenValueBase;{nl}"
    f"                EnsureAnimScreens();{nl}"
    f"                if (ai >= 0 && ai < g_animScreenCount) {{{nl}"
    f"                    return StandaloneDockText(AnimScreens().en[ai], AnimScreens().zh[ai], AnimScreens().fr[ai]);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            return StandaloneDockText(L\"Reset Dock settings\",{nl}"
    f"                                      L\"\\u91cd\\u7f6e\\u7a0b\\u5e8f\\u575e\\u8bbe\\u7f6e\",{nl}"
    f"                                      L\"R\\u00e9initialiser les param\\u00e8tres du Dock\");{nl}"
    f"        }}"
)
text = replace_exact(text, old_dock_name, new_dock_name, "Dock_SettingName")

old_dock_desc = (
    f"    for (const auto& description : kDescriptions) {{{nl}"
    f"        if (description.kind == entry.kind && description.value == entry.value) {{"
)
new_dock_desc = (
    f"    if (entry.kind == SettingKind::Dock) {{{nl}"
    f"        if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"            const auto& t = kDockToggles[entry.value];{nl}"
    f"            return StandaloneDockText(t.descEn, t.descZh, t.descFr);{nl}"
    f"        }}{nl}"
    f"        if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"            const auto& sl = kDockSliders[entry.value - 100];{nl}"
    f"            return StandaloneDockText(sl.descEn, sl.descZh, sl.descFr);{nl}"
    f"        }}{nl}"
    f"        if (entry.value == 202) {{{nl}"
    f"            return StandaloneDockText({nl}"
    f"                L\"Click to cycle: Off, Pop from Dock, Genie, Spring Scale, KDE Glide (3D), Sheet Drop (3D), or Liquid Bloom\",{nl}"
    f"                L\"\\u70b9\\u51fb\\u5207\\u6362\\uff1a\\u5173\\u95ed / \\u4ece\\u7a0b\\u5e8f\\u575e\\u5f39\\u51fa / \\u795e\\u706f / \\u5f39\\u7c27\\u7f29\\u653e / KDE 3D \\u6ed1\\u5165 / \\u6298\\u53e0\\u5c55\\u5f00 / \\u6db2\\u6001\\u5149\\u6655\",{nl}"
    f"                L\"Cliquez pour choisir : D\\u00e9sactiv\\u00e9, Depuis le Dock, G\\u00e9nie, Ressort, Gliss\\u00e9 3D (KDE), Volet 3D ou Onde liquide\");{nl}"
    f"        }}{nl}"
    f"        if (entry.value == 203) {{{nl}"
    f"            return StandaloneDockText({nl}"
    f"                L\"Click to cycle: Off, Spring Scale, Dock Spring, Genie (Lamp), KDE Glide (3D), or Origami Fold\",{nl}"
    f"                L\"\\u70b9\\u51fb\\u5207\\u6362\\uff1a\\u5173\\u95ed / \\u5f39\\u7c27\\u7f29\\u653e / \\u7a0b\\u5e8f\\u575e\\u5f39\\u5c04 / \\u795e\\u706f / KDE 3D \\u6ed1\\u51fa / 3D \\u6298\\u7eb8\\u6536\\u8d77\",{nl}"
    f"                L\"Cliquez pour choisir : D\\u00e9sactiv\\u00e9, Ressort, Ressort Dock, G\\u00e9nie, Gliss\\u00e9 3D (KDE) ou Pliage Origami\");{nl}"
    f"        }}{nl}"
    f"        if (entry.value == 204) {{{nl}"
    f"            return StandaloneDockText({nl}"
    f"                L\"Click to cycle: Off, Disintegration, Thanos Dust, Glass Shatter, Retro TV Off, Spring Fade, Fire Burn, or KDE Glide (3D)\",{nl}"
    f"                L\"\\u70b9\\u51fb\\u5207\\u6362\\uff1a\\u5173\\u95ed / \\u7c92\\u5b50\\u6d88\\u878d / \\u7070\\u98de\\u70df\\u706d / \\u73bb\\u7483\\u788e\\u88c2 / \\u590d\\u53e4\\u5173\\u673a / \\u5f39\\u7c27\\u6de1\\u51fa / \\u706b\\u7130\\u711a\\u6bc1 / KDE 3D \\u6ed1\\u51fa\",{nl}"
    f"                L\"Cliquez pour choisir : D\\u00e9sactiv\\u00e9, D\\u00e9sint\\u00e9gration, Poussi\\u00e8re, \\u00c9clats, TV r\\u00e9tro, Ressort, Flammes ou Gliss\\u00e9 3D\");{nl}"
    f"        }}{nl}"
    f"        if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"            const auto& sl = kAnimSliders[entry.value - 300];{nl}"
    f"            return StandaloneDockText(sl.descEn, sl.descZh, sl.descFr);{nl}"
    f"        }}{nl}"
    f"        if (entry.value == 205) {{{nl}"
    f"            return StandaloneDockText({nl}"
    f"                L\"Click to cycle: Auto (adaptive), Dark (macOS Dark Mode squircles & white-tile extraction), or Light\",{nl}"
    f"                L\"\\u70b9\\u51fb\\u5207\\u6362\\uff1a\\u81ea\\u52a8 / \\u6df1\\u8272\\uff08macOS \\u6df1\\u8272\\u56fe\\u6807\\u5305\\u4e0e\\u767d\\u5e95\\u81ea\\u52a8\\u8f6c\\u6697\\uff09 / \\u6d45\\u8272\",{nl}"
    f"                L\"Cliquez pour choisir : Auto, Sombre (ic\\u00f4nes macOS sombres + conversion auto des fonds blancs) ou Clair\");{nl}"
    f"        }}{nl}"
    f"        if (entry.value == 201) {{{nl}"
    f"            return StandaloneDockText({nl}"
    f"                L\"Click to cycle which CONNECT 6 hardware output responds to keyboard volume keys\",{nl}"
    f"                L\"\\u70b9\\u51fb\\u5207\\u6362\\u952e\\u76d8\\u97f3\\u91cf\\u952e\\u63a7\\u5236\\u7684 CONNECT 6 \\u786c\\u4ef6\\u8f93\\u51fa\\u901a\\u9053\",{nl}"
    f"                L\"Cliquez pour choisir la sortie CONNECT 6 pilot\\u00e9e par le clavier\");{nl}"
    f"        }}{nl}"
    f"        if (entry.value >= kAnimScreenValueBase && entry.value < kAnimScreenValueBase + kAnimScreenMax) {{{nl}"
    f"            const int ai = entry.value - kAnimScreenValueBase;{nl}"
    f"            EnsureAnimScreens();{nl}"
    f"            if (ai >= 0 && ai < g_animScreenCount) {{{nl}"
    f"                return StandaloneDockText(AnimScreens().descEn[ai], AnimScreens().descZh[ai], AnimScreens().descFr[ai]);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        return StandaloneDockText({nl}"
    f"            L\"Restore all standalone Dock sizes, hiding and appearance options to defaults\",{nl}"
    f"            L\"\\u5c06\\u72ec\\u7acb\\u7a0b\\u5e8f\\u575e\\u7684\\u5c3a\\u5bf8\\u3001\\u9690\\u85cf\\u4e0e\\u5916\\u89c2\\u9009\\u9879\\u5168\\u90e8\\u6062\\u590d\\u4e3a\\u9ed8\\u8ba4\\u503c\",{nl}"
    f"            L\"Restaure toutes les options du Dock aux valeurs par d\\u00e9faut\");{nl}"
    f"    }}{nl}"
    f"    for (const auto& description : kDescriptions) {{{nl}"
    f"        if (description.kind == entry.kind && description.value == entry.value) {{"
)
text = replace_exact(text, old_dock_desc, new_dock_desc, "Dock_SettingDescription")

old_dock_search = (
    f"        case SettingKind::Dock:{nl}"
    f"            text += L\" Dock Windhawk taskbar barra de tarefas\";{nl}"
    f"            break;"
)
new_dock_search = (
    f"        case SettingKind::Dock:{nl}"
    f"            if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"                const auto& t = kDockToggles[entry.value];{nl}"
    f"                text += L\" Dock taskbar \";{nl}"
    f"                text += t.en; text += L\" \"; text += t.zh; text += L\" \"; text += t.fr;{nl}"
    f"                text += L\" \"; text += t.descEn; text += L\" \"; text += t.descZh; text += L\" \"; text += t.descFr;{nl}"
    f"            }} else if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"                const auto& sl = kDockSliders[entry.value - 100];{nl}"
    f"                text += L\" Dock taskbar \";{nl}"
    f"                text += sl.en; text += L\" \"; text += sl.zh; text += L\" \"; text += sl.fr;{nl}"
    f"                text += L\" \"; text += sl.descEn; text += L\" \"; text += sl.descZh; text += L\" \"; text += sl.descFr;{nl}"
    f"            }} else if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"                const auto& sl = kAnimSliders[entry.value - 300];{nl}"
    f"                text += L\" window animation duration speed ms open minimize restore close \\u7a97\\u53e3 \\u52a8\\u753b \\u65f6\\u957f \\u901f\\u5ea6 dur\\u00e9e vitesse \";{nl}"
    f"                text += sl.en; text += L\" \"; text += sl.zh; text += L\" \"; text += sl.fr;{nl}"
    f"                text += L\" \"; text += sl.descEn; text += L\" \"; text += sl.descZh; text += L\" \"; text += sl.descFr;{nl}"
    f"            }} else if (entry.value >= 202 && entry.value <= 204) {{{nl}"
    f"                text += L\" window animation genie magic lamp pop dock zoom spring scale fade kde glide 3d sheet drop liquid bloom origami fold fire burn disintegration thanos dust shatter tv speed duration \\u7a97\\u53e3 \\u52a8\\u753b \\u795e\\u706f \\u6d88\\u878d \\u7070\\u98de\\u70df\\u706d \\u788e\\u88c2 \\u706b\\u7130 \\u6298\\u7eb8 \\u5f39\\u7c27 \\u5149\\u6655 animation fen\\u00eatre g\\u00e9nie d\\u00e9sint\\u00e9gration poussi\\u00e8re \\u00e9clats flammes origami ressort\";{nl}"
    f"            }} else if (entry.value >= kAnimScreenValueBase && entry.value < kAnimScreenValueBase + kAnimScreenMax) {{{nl}"
    f"                const int ai = entry.value - kAnimScreenValueBase;{nl}"
    f"                EnsureAnimScreens();{nl}"
    f"                text += L\" refresh rate fps hz screen monitor \\u5237\\u65b0\\u7387 \\u5e27\\u7387 \\u5c4f\\u5e55 fr\\u00e9quence \\u00e9cran \";{nl}"
    f"                if (ai >= 0 && ai < g_animScreenCount) {{{nl}"
    f"                    text += AnimScreens().en[ai]; text += L\" \"; text += AnimScreens().zh[ai]; text += L\" \"; text += AnimScreens().fr[ai];{nl}"
    f"                }}{nl}"
    f"            }} else if (entry.value == 205) {{{nl}"
    f"                text += L\" Dock icon theme dark light auto squircle macos \\u56fe\\u6807 \\u4e3b\\u9898 \\u6df1\\u8272 \\u6d45\\u8272 ic\\u00f4nes th\\u00e8me sombre clair\";{nl}"
    f"            }} else if (entry.value == 201) {{{nl}"
    f"                text += L\" audio interface LEWITT CONNECT 6 volume output speakers headphones \\u58f0\\u5361 \\u97f3\\u7bb1 \\u8033\\u673a carte son enceintes casque\";{nl}"
    f"            }} else {{{nl}"
    f"                text += L\" Dock reset default \\u6062\\u590d\\u9ed8\\u8ba4\\u8bbe\\u7f6e \\u91cd\\u7f6e r\\u00e9initialiser\";{nl}"
    f"            }}{nl}"
    f"            break;"
)
text = replace_exact(text, old_dock_search, new_dock_search, "Dock_SettingText")

old_dock_spec = f"            {{(int)SettingKind::Dock, 0, kSectionDock}},"
new_dock_spec = (
    f"            {{(int)SettingKind::Dock, 0, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 1, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 2, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 3, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 4, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 205, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 5, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 6, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 7, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 8, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 9, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 10, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 11, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 16, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 21, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 17, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 206, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 113, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 114, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 115, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 116, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 22, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 23, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 117, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 100, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 101, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 102, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 103, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 104, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 105, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 106, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 107, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 108, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 109, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 200, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 12, kSectionDock}},{nl}"
    f"            {{(int)SettingKind::Dock, 201, kSectionSystem}},{nl}"
    f"            {{(int)SettingKind::Dock, 13, kSectionSystem}},{nl}"
    f"            {{(int)SettingKind::Dock, 14, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 202, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 300, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 203, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 301, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 204, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 302, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 15, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 18, kSectionSystem}},{nl}"
    f"            {{(int)SettingKind::Dock, 207, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 19, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 20, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 110, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 111, kSectionAnimations}},{nl}"
    f"            {{(int)SettingKind::Dock, 112, kSectionAnimations}},"
)
text = replace_exact(text, old_dock_spec, new_dock_spec, "Dock_kSpecs")

old_place_under = (
    f"    const bool under = entry.kind == SettingKind::Size ||{nl}"
    f"                       (entry.kind == SettingKind::Choice &&"
)
new_place_under = (
    f"    const bool under = entry.kind == SettingKind::Size ||{nl}"
    f"                       (entry.kind == SettingKind::Dock && ((entry.value >= 100 && entry.value < 100 + kDockSliderCount) || (entry.value >= 300 && entry.value < 300 + kAnimSliderCount))) ||{nl}"
    f"                       (entry.kind == SettingKind::Choice &&"
)
text = replace_exact(text, old_place_under, new_place_under, "Dock_PlaceUnder")

old_place_dock = (
    f"        case SettingKind::Dock:{nl}"
    f"        case SettingKind::Logs: {{{nl}"
    f"            // Its buttons at the right (not on the logs' text).{nl}"
    f"            if (entry.kind == SettingKind::Logs && entry.value == 1) {{{nl}"
    f"                break;{nl}"
    f"            }}"
)
new_place_dock = (
    f"        case SettingKind::Dock: {{{nl}"
    f"            if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"                const int si = entry.value - 100;{nl}"
    f"                m_dockSliderRow[si] = rect;{nl}"
    f"                const float reset = std::round(28 * s);{nl}"
    f"                const float middle = (controlTop + controlBottom) / 2;{nl}"
    f"                m_dockReset[si] = {{rect.right - std::round(2 * s) - reset,{nl}"
    f"                                   middle - reset / 2,{nl}"
    f"                                   rect.right - std::round(2 * s),{nl}"
    f"                                   middle + reset / 2}};{nl}"
    f"                m_dockSlider[si] = {{rect.left + reset + std::round(12 * s), controlTop,{nl}"
    f"                                    m_dockReset[si].left - std::round(10 * s),{nl}"
    f"                                    controlBottom}};{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"                const int si = entry.value - 300;{nl}"
    f"                m_animSliderRow[si] = rect;{nl}"
    f"                const float reset = std::round(28 * s);{nl}"
    f"                const float middle = (controlTop + controlBottom) / 2;{nl}"
    f"                m_animReset[si] = {{rect.right - std::round(2 * s) - reset,{nl}"
    f"                                   middle - reset / 2,{nl}"
    f"                                   rect.right - std::round(2 * s),{nl}"
    f"                                   middle + reset / 2}};{nl}"
    f"                m_animSlider[si] = {{rect.left + reset + std::round(12 * s), controlTop,{nl}"
    f"                                    m_animReset[si].left - std::round(10 * s),{nl}"
    f"                                    controlBottom}};{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 202 && entry.value <= 204) {{{nl}"
    f"                const float button = std::round(30 * s);{nl}"
    f"                const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"                const float right = rect.right - std::round(2 * s);{nl}"
    f"                const float buttonWidth = std::round(164 * s);{nl}"
    f"                const int btnId = (entry.value == 202) ? kPageAnimOpenCycle{nl}"
    f"                                : (entry.value == 203) ? kPageAnimMinCycle{nl}"
    f"                                                       : kPageAnimCloseCycle;{nl}"
    f"                m_pageButtons.push_back({{btnId,{nl}"
    f"                                         {{right - buttonWidth,{nl}"
    f"                                          middle - button / 2, right,{nl}"
    f"                                          middle + button / 2}}}});{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= kAnimScreenValueBase && entry.value < kAnimScreenValueBase + kAnimScreenMax) {{{nl}"
    f"                const int ai = entry.value - kAnimScreenValueBase;{nl}"
    f"                const float button = std::round(30 * s);{nl}"
    f"                const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"                const float right = rect.right - std::round(2 * s);{nl}"
    f"                const float buttonWidth = std::round(164 * s);{nl}"
    f"                m_pageButtons.push_back({{kPageAnimScreenFpsBase + ai,{nl}"
    f"                                         {{right - buttonWidth,{nl}"
    f"                                          middle - button / 2, right,{nl}"
    f"                                          middle + button / 2}}}});{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 205) {{{nl}"
    f"                const float button = std::round(30 * s);{nl}"
    f"                const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"                const float right = rect.right - std::round(2 * s);{nl}"
    f"                const float buttonWidth = std::round(148 * s);{nl}"
    f"                m_pageButtons.push_back({{kPageDockIconThemeCycle,{nl}"
    f"                                         {{right - buttonWidth,{nl}"
    f"                                          middle - button / 2, right,{nl}"
    f"                                          middle + button / 2}}}});{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 206 || entry.value == 207) {{{nl}"
    f"                const float button = std::round(30 * s);{nl}"
    f"                const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"                const float right = rect.right - std::round(2 * s);{nl}"
    f"                const float buttonWidth = std::round(148 * s);{nl}"
    f"                m_pageButtons.push_back({{entry.value == 206 ? kPageDockBackdropCycle : kPageAltTabBackdropCycle,{nl}"
    f"                                         {{right - buttonWidth,{nl}"
    f"                                          middle - button / 2, right,{nl}"
    f"                                          middle + button / 2}}}});{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value == 201) {{{nl}"
    f"                const float button = std::round(30 * s);{nl}"
    f"                const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"                const float right = rect.right - std::round(2 * s);{nl}"
    f"                const float buttonWidth = std::round(148 * s);{nl}"
    f"                m_pageButtons.push_back({{kPageAudioOutputCycle,{nl}"
    f"                                         {{right - buttonWidth,{nl}"
    f"                                          middle - button / 2, right,{nl}"
    f"                                          middle + button / 2}}}});{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value != 200) {{{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            const float button = std::round(30 * s);{nl}"
    f"            const float middle = (rect.top + rect.bottom) / 2;{nl}"
    f"            const float right = rect.right - std::round(2 * s);{nl}"
    f"            const float buttonWidth = std::round(148 * s);{nl}"
    f"            m_pageButtons.push_back({{(int)kPageWindhawk,{nl}"
    f"                                     {{right - buttonWidth,{nl}"
    f"                                      middle - button / 2, right,{nl}"
    f"                                      middle + button / 2}}}});{nl}"
    f"            break;{nl}"
    f"        }}{nl}"
    f"        case SettingKind::Logs: {{{nl}"
    f"            // Its buttons at the right (not on the logs' text).{nl}"
    f"            if (entry.value == 1) {{{nl}"
    f"                break;{nl}"
    f"            }}"
)
text = replace_exact(text, old_place_dock, new_place_dock, "Dock_PlaceSettingParts")

old_hit_dock = (
    f"                case SettingKind::Dock:{nl}"
    f"                case SettingKind::Logs:{nl}"
    f"                    for (const auto& [id, rect] : m_pageButtons) {{"
)
new_hit_dock = (
    f"                case SettingKind::Dock:{nl}"
    f"                    if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"                        return {{Part::DockToggle, entry.value}};{nl}"
    f"                    }}{nl}"
    f"                    if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"                        const int si = entry.value - 100;{nl}"
    f"                        if (PointInRect(list, m_dockReset[si])) {{{nl}"
    f"                            return {{Part::DockReset, si}};{nl}"
    f"                        }}{nl}"
    f"                        if (PointInRect(list, m_dockSlider[si])) {{{nl}"
    f"                            return {{Part::DockSlider, si}};{nl}"
    f"                        }}{nl}"
    f"                        break;{nl}"
    f"                    }}{nl}"
    f"                    if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"                        const int si = entry.value - 300;{nl}"
    f"                        if (PointInRect(list, m_animReset[si])) {{{nl}"
    f"                            return {{Part::AnimReset, si}};{nl}"
    f"                        }}{nl}"
    f"                        if (PointInRect(list, m_animSlider[si])) {{{nl}"
    f"                            return {{Part::AnimSlider, si}};{nl}"
    f"                        }}{nl}"
    f"                        break;{nl}"
    f"                    }}{nl}"
    f"                    for (const auto& [id, rect] : m_pageButtons) {{{nl}"
    f"                        if ((id == kPageWindhawk || id == kPageAudioOutputCycle || id == kPageDockIconThemeCycle || id == kPageDockBackdropCycle || id == kPageAltTabBackdropCycle || id == kPageAnimOpenCycle || id == kPageAnimMinCycle || id == kPageAnimCloseCycle || (id >= kPageAnimScreenFpsBase && id < kPageAnimScreenFpsBase + kAnimScreenMax)) && PointInRect(list, rect)) {{{nl}"
    f"                            return {{Part::PageButton, id}};{nl}"
    f"                        }}{nl}"
    f"                    }}{nl}"
    f"                    break;{nl}"
    f"                case SettingKind::Logs:{nl}"
    f"                    for (const auto& [id, rect] : m_pageButtons) {{"
)
text = replace_exact(text, old_hit_dock, new_hit_dock, "Dock_HitTest")

old_set_island_size_at = (
    f"void ControlPanel::SetIslandSizeAt(int slider, POINT pt, bool keep) {{{nl}"
    f"    pt = ToSettingsList(pt);{nl}"
    f"    int value = 0;{nl}"
    f"    if (SliderValueAt(m_sizeSlider[slider], slider, pt.x, &value)) {{{nl}"
    f"        SetIslandSlider(slider, value, keep);{nl}"
    f"    }}{nl}"
    f"}}"
)
new_set_island_size_at = old_set_island_size_at + (
    f"{nl}{nl}"
    f"void ControlPanel::SetDockSliderAt(int si, POINT pt, bool keep) {{{nl}"
    f"    if (si < 0 || si >= kDockSliderCount) return;{nl}"
    f"    pt = ToSettingsList(pt);{nl}"
    f"    const auto& info = kDockSliders[si];{nl}"
    f"    const D2D1_RECT_F& track = m_dockSlider[si];{nl}"
    f"    const float inset = std::round(10 * m_scale);{nl}"
    f"    const float left = track.left + inset;{nl}"
    f"    const float right = track.right - inset;{nl}"
    f"    if (right <= left) return;{nl}"
    f"    const float fraction = std::clamp((pt.x - left) / (right - left), 0.0f, 1.0f);{nl}"
    f"    const int steps = (info.max - info.min) / info.step;{nl}"
    f"    const int value = info.min + (int)std::lround(fraction * steps) * info.step;{nl}"
    f"    WhShim_SetSettingInt(info.key, value);{nl}"
    f"    WhShim_NotifyDockSettingsChanged();{nl}"
    f"    StartIslandAnimation();{nl}"
    f"    (void)keep;{nl}"
    f"}}{nl}{nl}"
    f"void ControlPanel::SetAnimSliderAt(int si, POINT pt, bool keep) {{{nl}"
    f"    if (si < 0 || si >= kAnimSliderCount) return;{nl}"
    f"    pt = ToSettingsList(pt);{nl}"
    f"    const auto& info = kAnimSliders[si];{nl}"
    f"    const D2D1_RECT_F& track = m_animSlider[si];{nl}"
    f"    const float inset = std::round(10 * m_scale);{nl}"
    f"    const float left = track.left + inset;{nl}"
    f"    const float right = track.right - inset;{nl}"
    f"    if (right <= left) return;{nl}"
    f"    const float fraction = std::clamp((pt.x - left) / (right - left), 0.0f, 1.0f);{nl}"
    f"    const int steps = (info.max - info.min) / info.step;{nl}"
    f"    const int value = info.min + (int)std::lround(fraction * steps) * info.step;{nl}"
    f"    WhShim_SetSettingInt(info.key, value);{nl}"
    f"    WhShim_NotifyDockSettingsChanged();{nl}"
    f"    StartIslandAnimation();{nl}"
    f"    (void)keep;{nl}"
    f"}}"
)
text = replace_exact(text, old_set_island_size_at, new_set_island_size_at, "Dock_SetDockSliderAt")

old_draw_dock = (
    f"        case SettingKind::Dock:{nl}"
    f"        case SettingKind::About:{nl}"
    f"        case SettingKind::Logs: {{{nl}"
    f"            const D2D1_RECT_F& row = entry.rect;"
)
new_draw_dock = (
    f"        case SettingKind::Dock: {{{nl}"
    f"            const D2D1_RECT_F& row = entry.rect;{nl}"
    f"            if (entry.value >= 0 && entry.value < kDockToggleCount) {{{nl}"
    f"                const int ti = entry.value;{nl}"
    f"                const auto& dt = kDockToggles[ti];{nl}"
    f"                const bool hover = m_hover.part == Part::DockToggle && m_hover.index == ti;{nl}"
    f"                DrawLitBack(target, brush, CardOf(row),{nl}"
    f"                            std::round((m_windowed ? 6 : 10) * s),{nl}"
    f"                            Hover(row, hover));{nl}"
    f"                const float toggleWidth = std::round(36 * s);{nl}"
    f"                const float toggleHeight = std::round(20 * s);{nl}"
    f"                const D2D1_RECT_F toggle{{{nl}"
    f"                    row.right - std::round(8 * s) - toggleWidth,{nl}"
    f"                    std::round((row.top + row.bottom - toggleHeight) / 2),{nl}"
    f"                    row.right - std::round(8 * s),{nl}"
    f"                    std::round((row.top + row.bottom - toggleHeight) / 2) + toggleHeight}};{nl}"
    f"                label(row, dt.glyph, toggle.left, Fg(0.95f));{nl}"
    f"                DrawToggle(target, brush, toggle,{nl}"
    f"                           KnobFor(8000 + ti, GetDockToggleValue(ti)));{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 100 && entry.value < 100 + kDockSliderCount) {{{nl}"
    f"                const int si = entry.value - 100;{nl}"
    f"                const auto& info = kDockSliders[si];{nl}"
    f"                const int val = GetDockSliderValue(si);{nl}"
    f"                label(m_dockSliderRow[si], info.glyph, m_dockSliderRow[si].right, Fg(0.95f));{nl}"
    f"                DrawSliderTrack({nl}"
    f"                    target, brush, m_dockSlider[si], info.min, info.max, info.usual, val,{nl}"
    f"                    (m_dragging && m_dragIndex == kDragDockSlider - si) ||{nl}"
    f"                        (m_hover.part == Part::DockSlider && m_hover.index == si));{nl}"
    f"                DrawRestoreButton(target, brush, m_dockReset[si],{nl}"
    f"                                  m_hover.part == Part::DockReset && m_hover.index == si,{nl}"
    f"                                  val == info.usual, 1);{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            if (entry.value >= 300 && entry.value < 300 + kAnimSliderCount) {{{nl}"
    f"                const int si = entry.value - 300;{nl}"
    f"                const auto& info = kAnimSliders[si];{nl}"
    f"                const int val = GetAnimSliderValue(si);{nl}"
    f"                label(m_animSliderRow[si], info.glyph, m_animSliderRow[si].right, Fg(0.95f));{nl}"
    f"                DrawSliderTrack({nl}"
    f"                    target, brush, m_animSlider[si], info.min, info.max, info.usual, val,{nl}"
    f"                    (m_dragging && m_dragIndex == kDragAnimSlider - si) ||{nl}"
    f"                        (m_hover.part == Part::AnimSlider && m_hover.index == si));{nl}"
    f"                DrawRestoreButton(target, brush, m_animReset[si],{nl}"
    f"                                  m_hover.part == Part::AnimReset && m_hover.index == si,{nl}"
    f"                                  val == info.usual, 1);{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"            float right = row.right;{nl}"
    f"            for (const auto& [id, rect] : m_pageButtons) {{{nl}"
    f"                if (rect.top >= row.top && rect.bottom <= row.bottom) {{{nl}"
    f"                    right = std::min(right, rect.left);{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            label(row, (WCHAR)((entry.value >= kAnimScreenValueBase && entry.value < kAnimScreenValueBase + kAnimScreenMax) ? 0xE7F4 : (entry.value == 205) ? 0xE793 : (entry.value == 201) ? 0xE7F5 : ((entry.value >= 202 && entry.value <= 204) ? 0xE945 : 0xE777)), right, Fg(0.95f));{nl}"
    f"            for (const auto& [id, rect] : m_pageButtons) {{{nl}"
    f"                if (rect.top < row.top || rect.bottom > row.bottom) continue;{nl}"
    f"                const float radius = (rect.bottom - rect.top) / 2;{nl}"
    f"                const float lit = Hover(rect, m_hover.part == Part::PageButton && m_hover.index == id);{nl}"
    f"                brush->SetColor(Fg(0.08f + 0.06f * lit));{nl}"
    f"                GlassFill(target, {{rect, radius, radius}}, brush);{nl}"
    f"                std::wstring screenFpsLabel;{nl}"
    f"                PCWSTR name = nullptr;{nl}"
    f"                if (id >= kPageAnimScreenFpsBase && id < kPageAnimScreenFpsBase + kAnimScreenMax) {{{nl}"
    f"                    screenFpsLabel = AnimScreenFpsLabel(id - kPageAnimScreenFpsBase);{nl}"
    f"                    name = screenFpsLabel.c_str();{nl}"
    f"                }} else {{{nl}"
    f"                    name = (id == kPageDockIconThemeCycle){nl}"
    f"                               ? DockIconThemeLabel(std::clamp(WhShim_GetSettingInt(L\"dock.iconTheme\", 0), 0, 2)){nl}"
    f"                           : (id == kPageDockBackdropCycle){nl}"
    f"                               ? (WhShim_GetSettingInt(L\"dock.backdropMode\", 0) == 2 ? L\"UltraGlass\" : (WhShim_GetSettingInt(L\"dock.backdropMode\", 0) == 1 ? L\"HyperGlass\" : L\"Liquid Glass\")){nl}"
    f"                           : (id == kPageAltTabBackdropCycle){nl}"
    f"                               ? (WhShim_GetSettingInt(L\"alttab.backdropMode\", 0) == 2 ? L\"UltraGlass\" : (WhShim_GetSettingInt(L\"alttab.backdropMode\", 0) == 1 ? L\"HyperGlass\" : L\"Acrylic\")){nl}"
    f"                           : (id == kPageAudioOutputCycle){nl}"
    f"                               ? AudioOutputLabel(std::clamp(WhShim_GetSettingInt(L\"audio.hwOutputTarget\", 0), 0, 3)){nl}"
    f"                           : (id == kPageAnimOpenCycle){nl}"
    f"                               ? AnimOpenLabel(std::clamp(WhShim_GetSettingInt(L\"anim.openStyle\", 1), 0, 6)){nl}"
    f"                           : (id == kPageAnimMinCycle){nl}"
    f"                               ? AnimMinLabel(std::clamp(WhShim_GetSettingInt(L\"anim.minStyle\", 3), 0, 5)){nl}"
    f"                           : (id == kPageAnimCloseCycle){nl}"
    f"                               ? AnimCloseLabel(std::clamp(WhShim_GetSettingInt(L\"anim.closeStyle\", 1), 0, 7)){nl}"
    f"                               : StandaloneDockText(L\"Restore defaults\",{nl}"
    f"                                                    L\"\\u6062\\u590d\\u9ed8\\u8ba4\\u8bbe\\u7f6e\",{nl}"
    f"                                                    L\"R\\u00e9initialiser\");{nl}"
    f"                }}{nl}"
    f"                brush->SetColor(Fg(0.95f));{nl}"
    f"                target->DrawText(name, (UINT32)wcslen(name), m_linkFormat.get(), rect, brush);{nl}"
    f"            }}{nl}"
    f"            break;{nl}"
    f"        }}{nl}"
    f"        case SettingKind::About:{nl}"
    f"        case SettingKind::Logs: {{{nl}"
    f"            const D2D1_RECT_F& row = entry.rect;"
)
text = replace_exact(text, old_draw_dock, new_draw_dock, "Dock_DrawSetting")

old_drag_move = (
    f"        if (m_dragIndex <= kDragAppSlider) {{{nl}"
    f"            const int code = kDragAppSlider - m_dragIndex;{nl}"
    f"            SetAppSliderAt(code / 2, code % 2, pt, false);{nl}"
    f"        }} else if (m_dragIndex <= kDragIslandSize) {{"
)
new_drag_move = (
    f"        if (m_dragIndex <= kDragAnimSlider) {{{nl}"
    f"            SetAnimSliderAt(kDragAnimSlider - m_dragIndex, pt, false);{nl}"
    f"        }} else if (m_dragIndex <= kDragDockSlider) {{{nl}"
    f"            SetDockSliderAt(kDragDockSlider - m_dragIndex, pt, false);{nl}"
    f"        }} else if (m_dragIndex <= kDragAppSlider) {{{nl}"
    f"            const int code = kDragAppSlider - m_dragIndex;{nl}"
    f"            SetAppSliderAt(code / 2, code % 2, pt, false);{nl}"
    f"        }} else if (m_dragIndex <= kDragIslandSize) {{"
)
text = replace_exact(text, old_drag_move, new_drag_move, "Dock_DragMove")

old_drag_down = (
    f"    if (hit.part == Part::SizeSlider) {{{nl}"
    f"        m_dragging = true;{nl}"
    f"        m_dragIndex = kDragIslandSize - hit.index;{nl}"
    f"        SetCapture(m_hwnd);{nl}"
    f"        SetIslandSizeAt(hit.index, pt, false);{nl}"
    f"        return true;{nl}"
    f"    }}"
)
new_drag_down = old_drag_down + (
    f"{nl}    if (hit.part == Part::AnimSlider) {{{nl}"
    f"        m_dragging = true;{nl}"
    f"        m_dragIndex = kDragAnimSlider - hit.index;{nl}"
    f"        SetCapture(m_hwnd);{nl}"
    f"        SetAnimSliderAt(hit.index, pt, false);{nl}"
    f"        return true;{nl}"
    f"    }}"
    f"{nl}    if (hit.part == Part::DockSlider) {{{nl}"
    f"        m_dragging = true;{nl}"
    f"        m_dragIndex = kDragDockSlider - hit.index;{nl}"
    f"        SetCapture(m_hwnd);{nl}"
    f"        SetDockSliderAt(hit.index, pt, false);{nl}"
    f"        return true;{nl}"
    f"    }}"
)
text = replace_exact(text, old_drag_down, new_drag_down, "Dock_DragDown")

old_drag_up = (
    f"        if (m_dragIndex <= kDragAppSlider) {{{nl}"
    f"            const int code = kDragAppSlider - m_dragIndex;{nl}"
    f"            SetAppSliderAt(code / 2, code % 2, pt, true);{nl}"
    f"        }} else if (m_dragIndex <= kDragIslandSize) {{{nl}"
    f"            SetIslandSizeAt(kDragIslandSize - m_dragIndex, pt, true);{nl}"
    f"        }}"
)
new_drag_up = (
    f"        if (m_dragIndex <= kDragAnimSlider) {{{nl}"
    f"            SetAnimSliderAt(kDragAnimSlider - m_dragIndex, pt, true);{nl}"
    f"        }} else if (m_dragIndex <= kDragDockSlider) {{{nl}"
    f"            SetDockSliderAt(kDragDockSlider - m_dragIndex, pt, true);{nl}"
    f"        }} else if (m_dragIndex <= kDragAppSlider) {{{nl}"
    f"            const int code = kDragAppSlider - m_dragIndex;{nl}"
    f"            SetAppSliderAt(code / 2, code % 2, pt, true);{nl}"
    f"        }} else if (m_dragIndex <= kDragIslandSize) {{{nl}"
    f"            SetIslandSizeAt(kDragIslandSize - m_dragIndex, pt, true);{nl}"
    f"        }}"
)
text = replace_exact(text, old_drag_up, new_drag_up, "Dock_DragUp")

old_click_windhawk = (
    f"        case Part::PageButton:{nl}"
    f"            if (hit.index == kPageWindhawk) {{{nl}"
    f"                OpenWindhawk();{nl}"
    f"            }} else if (hit.index == kPageCopyLogs) {{"
)
new_click_windhawk = (
    f"        case Part::DockToggle: {{{nl}"
    f"            const int ti = hit.index;{nl}"
    f"            if (ti >= 0 && ti < kDockToggleCount) {{{nl}"
    f"                WhShim_SetSettingInt(kDockToggles[ti].key, GetDockToggleValue(ti) ? 0 : 1);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        case Part::AnimReset: {{{nl}"
    f"            const int si = hit.index;{nl}"
    f"            if (si >= 0 && si < kAnimSliderCount) {{{nl}"
    f"                WhShim_SetSettingInt(kAnimSliders[si].key, kAnimSliders[si].usual);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        case Part::DockReset: {{{nl}"
    f"            const int si = hit.index;{nl}"
    f"            if (si >= 0 && si < kDockSliderCount) {{{nl}"
    f"                WhShim_SetSettingInt(kDockSliders[si].key, kDockSliders[si].usual);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }}{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        case Part::PageButton:{nl}"
    f"            if (hit.index == kPageWindhawk) {{{nl}"
    f"                ResetAllDockSettings();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageDockIconThemeCycle) {{{nl}"
    f"                int cur = std::clamp(WhShim_GetSettingInt(L\"dock.iconTheme\", 0), 0, 2);{nl}"
    f"                WhShim_SetSettingInt(L\"dock.iconTheme\", (cur + 1) % 3);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageDockBackdropCycle) {{{nl}"
    f"                int cur = (std::clamp(WhShim_GetSettingInt(L\"dock.backdropMode\", 0), 0, 2) + 1) % 3;{nl}"
    f"                WhShim_SetSettingInt(L\"dock.backdropMode\", cur);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageAltTabBackdropCycle) {{{nl}"
    f"                int cur = (std::clamp(WhShim_GetSettingInt(L\"alttab.backdropMode\", 0), 0, 2) + 1) % 3;{nl}"
    f"                WhShim_SetSettingInt(L\"alttab.backdropMode\", cur);{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageAudioOutputCycle) {{{nl}"
    f"                int cur = std::clamp(WhShim_GetSettingInt(L\"audio.hwOutputTarget\", 0), 0, 3);{nl}"
    f"                WhShim_SetSettingInt(L\"audio.hwOutputTarget\", (cur + 1) % 4);{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageAnimOpenCycle) {{{nl}"
    f"                int cur = std::clamp(WhShim_GetSettingInt(L\"anim.openStyle\", 1), 0, 6);{nl}"
    f"                WhShim_SetSettingInt(L\"anim.openStyle\", (cur + 1) % 7);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageAnimMinCycle) {{{nl}"
    f"                int cur = std::clamp(WhShim_GetSettingInt(L\"anim.minStyle\", 3), 0, 5);{nl}"
    f"                WhShim_SetSettingInt(L\"anim.minStyle\", (cur + 1) % 6);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageAnimCloseCycle) {{{nl}"
    f"                int cur = std::clamp(WhShim_GetSettingInt(L\"anim.closeStyle\", 1), 0, 7);{nl}"
    f"                WhShim_SetSettingInt(L\"anim.closeStyle\", (cur + 1) % 8);{nl}"
    f"                WhShim_NotifyDockSettingsChanged();{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index >= kPageAnimScreenFpsBase && hit.index < kPageAnimScreenFpsBase + kAnimScreenMax) {{{nl}"
    f"                CycleAnimScreenFps(hit.index - kPageAnimScreenFpsBase);{nl}"
    f"                StartIslandAnimation();{nl}"
    f"            }} else if (hit.index == kPageCopyLogs) {{"
)
text = replace_exact(text, old_click_windhawk, new_click_windhawk, "Dock_ClickActions")

# 6c2. Per-screen Dock icon size: one slider per connected display
# (setting key dock.iconSize.<DISPLAYn>, 0 = use the shared dock.iconSize).
def _dock_text(s):
    return s.replace("\r\n", "\n").replace("\n", nl)

_dock_helpers = r'''    static inline int g_dockScreenCount = -1;
    static constexpr int kDockScreenMax = 8;
    struct DockScreenStore {
        WCHAR keys[kDockScreenMax][64]{};
        WCHAR en[kDockScreenMax][128]{};
        WCHAR zh[kDockScreenMax][128]{};
        WCHAR fr[kDockScreenMax][128]{};
        WCHAR descEn[kDockScreenMax][256]{};
        WCHAR descZh[kDockScreenMax][256]{};
        WCHAR descFr[kDockScreenMax][256]{};
    };
    struct DockScreenMon { int num; int w; int h; std::wstring id; };
    static inline void EnsureDockSliders() {
        if (g_dockScreenCount >= 0) return;
        g_dockScreenCount = 0;
        std::vector<DockScreenMon> mons;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* list = reinterpret_cast<std::vector<DockScreenMon>*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(mon, &mi)) return TRUE;
            std::wstring dev = mi.szDevice;
            size_t slash = dev.find_last_of(L"\\/");
            std::wstring id = slash == std::wstring::npos ? dev : dev.substr(slash + 1);
            int num = (int)list->size() + 1;
            if (id.size() > 7 && id.compare(0, 7, L"DISPLAY") == 0) {
                int parsed = 0;
                for (const WCHAR* p = id.c_str() + 7; *p >= L'0' && *p <= L'9'; p++) {
                    parsed = parsed * 10 + (*p - L'0');
                }
                if (parsed > 0) num = parsed;
            }
            list->push_back({num, (int)(mi.rcMonitor.right - mi.rcMonitor.left),
                             (int)(mi.rcMonitor.bottom - mi.rcMonitor.top), id});
            return TRUE;
        }, reinterpret_cast<LPARAM>(&mons));
        std::sort(mons.begin(), mons.end(), [](const DockScreenMon& a, const DockScreenMon& b) {
            return a.num < b.num;
        });
        static DockScreenStore store{};
        const int count = std::min<int>((int)mons.size(), kDockScreenMax);
        for (int i = 0; i < count; i++) {
            const auto& m = mons[i];
            wsprintfW(store.keys[i], L"dock.iconSize.%s", m.id.c_str());
            wsprintfW(store.en[i], L"Screen %d icon size (%dx%d)", m.num, m.w, m.h);
            wsprintfW(store.zh[i], L"\u5c4f\u5e55 %d \u56fe\u6807\u5927\u5c0f (%dx%d)", m.num, m.w, m.h);
            wsprintfW(store.fr[i], L"Taille \u00e9cran %d (%dx%d)", m.num, m.w, m.h);
            wsprintfW(store.descEn[i], L"Base icon size on screen %d (%dx%d).", m.num, m.w, m.h);
            wsprintfW(store.descZh[i], L"\u5c4f\u5e55 %d (%dx%d) \u4e0a\u7684\u57fa\u7840\u56fe\u6807\u5927\u5c0f\u3002", m.num, m.w, m.h);
            wsprintfW(store.descFr[i], L"Taille de base des ic\u00f4nes sur l'\u00e9cran %d (%dx%d).", m.num, m.w, m.h);
            auto& spec = kDockSliders[kDockSliderCount + i];
            spec.key = store.keys[i];
            spec.min = 24; spec.max = 64; spec.usual = 44; spec.step = 2;
            spec.unit = L" px"; spec.glyph = 0xE7F4;
            spec.en = store.en[i]; spec.zh = store.zh[i]; spec.fr = store.fr[i];
            spec.descEn = store.descEn[i]; spec.descZh = store.descZh[i]; spec.descFr = store.descFr[i];
        }
        g_dockScreenCount = count;
    }
    static inline int DockSliderCount() {
        EnsureDockSliders();
        return kDockSliderCount + g_dockScreenCount;
    }
    static inline int g_animScreenCount = -1;
    struct AnimScreenStore {
        WCHAR keys[kAnimScreenMax][64]{};
        int nativeHz[kAnimScreenMax]{};
        WCHAR en[kAnimScreenMax][128]{};
        WCHAR zh[kAnimScreenMax][128]{};
        WCHAR fr[kAnimScreenMax][128]{};
        WCHAR descEn[kAnimScreenMax][256]{};
        WCHAR descZh[kAnimScreenMax][256]{};
        WCHAR descFr[kAnimScreenMax][256]{};
    };
    static inline AnimScreenStore& AnimScreens() {
        static AnimScreenStore store{};
        return store;
    }
    struct AnimScreenMon { int num; int w; int h; int hz; std::wstring id; };
    static inline void EnsureAnimScreens() {
        if (g_animScreenCount >= 0) return;
        g_animScreenCount = 0;
        std::vector<AnimScreenMon> mons;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* list = reinterpret_cast<std::vector<AnimScreenMon>*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(mon, &mi)) return TRUE;
            std::wstring dev = mi.szDevice;
            size_t slash = dev.find_last_of(L"\\/");
            std::wstring id = slash == std::wstring::npos ? dev : dev.substr(slash + 1);
            int num = (int)list->size() + 1;
            if (id.size() > 7 && id.compare(0, 7, L"DISPLAY") == 0) {
                int parsed = 0;
                for (const WCHAR* p = id.c_str() + 7; *p >= L'0' && *p <= L'9'; p++) {
                    parsed = parsed * 10 + (*p - L'0');
                }
                if (parsed > 0) num = parsed;
            }
            int hz = 60;
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmDisplayFrequency >= 15 && dm.dmDisplayFrequency <= 480) {
                hz = (int)dm.dmDisplayFrequency;
            }
            list->push_back({num, (int)(mi.rcMonitor.right - mi.rcMonitor.left),
                             (int)(mi.rcMonitor.bottom - mi.rcMonitor.top), hz, id});
            return TRUE;
        }, reinterpret_cast<LPARAM>(&mons));
        std::sort(mons.begin(), mons.end(), [](const AnimScreenMon& a, const AnimScreenMon& b) {
            return a.num < b.num;
        });
        AnimScreenStore& store = AnimScreens();
        const int count = std::min<int>((int)mons.size(), kAnimScreenMax);
        for (int i = 0; i < count; i++) {
            const auto& m = mons[i];
            wsprintfW(store.keys[i], L"anim.frameRateHz.%s", m.id.c_str());
            store.nativeHz[i] = m.hz;
            wsprintfW(store.en[i], L"Screen %d refresh rate (%dx%d \u00B7 %dHz)", m.num, m.w, m.h, m.hz);
            wsprintfW(store.zh[i], L"\u5c4f\u5e55 %d \u52a8\u753b\u5237\u65b0\u7387 (%dx%d \u00B7 %dHz)", m.num, m.w, m.h, m.hz);
            wsprintfW(store.fr[i], L"Fr\u00e9quence \u00e9cran %d (%dx%d \u00B7 %dHz)", m.num, m.w, m.h, m.hz);
            wsprintfW(store.descEn[i], L"Click to cycle Island, Dock, Window Animations & Volume OSD refresh rate on screen %d: Default, Screen (%dHz), 144, 120, 90, 60 or 30 FPS.", m.num, m.hz);
            wsprintfW(store.descZh[i], L"\u70b9\u51fb\u5207\u6362\u5c4f\u5e55 %d \u4e0a\u7684\u52a8\u753b\u5237\u65b0\u7387\uff08\u7075\u52a8\u5c9b / Dock / \u7a97\u53e3\u52a8\u753b / \u97f3\u91cf\u5f39\u7a97\uff09\uff1a\u8ddf\u968f\u9ed8\u8ba4 / \u5c4f\u5e55 (%dHz) / 144 / 120 / 90 / 60 / 30 FPS\u3002", m.num, m.hz);
            wsprintfW(store.descFr[i], L"Cliquez pour choisir la fr\u00e9quence des animations sur l'\u00e9cran %d (Island, Dock, Fen\u00eatres & Volume) : D\u00e9faut, \u00c9cran (%dHz), 144, 120, 90, 60 ou 30 FPS.", m.num, m.hz);
        }
        g_animScreenCount = count;
    }
    static inline std::wstring AnimScreenFpsLabel(int idx) {
        EnsureAnimScreens();
        if (idx < 0 || idx >= g_animScreenCount) return L"Default";
        AnimScreenStore& store = AnimScreens();
        const int val = WhShim_GetSettingInt(store.keys[idx], -1);
        if (val == 0) {
            WCHAR buf[64]{};
            wsprintfW(buf, L"%s (%dHz)", StandaloneDockText(L"Screen", L"\u5c4f\u5e55", L"\u00c9cran"), store.nativeHz[idx]);
            return buf;
        }
        if (val >= 15 && val <= 480) {
            return std::to_wstring(val) + L" FPS";
        }
        return StandaloneDockText(L"Default", L"\u8ddf\u968f\u9ed8\u8ba4", L"D\u00e9faut");
    }
    static inline void CycleAnimScreenFps(int idx) {
        EnsureAnimScreens();
        if (idx < 0 || idx >= g_animScreenCount) return;
        static constexpr int kCycle[] = {-1, 0, 144, 120, 90, 60, 30};
        AnimScreenStore& store = AnimScreens();
        const int cur = WhShim_GetSettingInt(store.keys[idx], -1);
        int pos = 0;
        for (int i = 0; i < (int)std::size(kCycle); i++) {
            if (kCycle[i] == cur) {
                pos = i;
                break;
            }
        }
        const int nextVal = kCycle[(pos + 1) % (int)std::size(kCycle)];
        WhShim_SetSettingInt(store.keys[idx], nextVal);
        WhShim_NotifyDockSettingsChanged();
    }
'''
text = replace_exact(
    text,
    "    static constexpr int kDockSliderCount = 18;",
    "    static constexpr int kDockSliderCount = 18;" + nl +
    "    static constexpr int kDockSliderMaxCount = 26;",
    "Dock_SliderMaxCount"
)
text = replace_exact(
    text,
    "        m_dockSliderRow[kDockSliderCount]{}, m_dockSlider[kDockSliderCount]{}," + nl +
    "        m_dockReset[kDockSliderCount]{};",
    "        m_dockSliderRow[kDockSliderMaxCount]{}, m_dockSlider[kDockSliderMaxCount]{}," + nl +
    "        m_dockReset[kDockSliderMaxCount]{};",
    "Dock_SliderArrays"
)
text = replace_exact(
    text,
    "    static constexpr DockSliderSpec kDockSliders[kDockSliderCount] = {",
    "    static inline DockSliderSpec kDockSliders[kDockSliderMaxCount] = {",
    "Dock_SlidersMutable"
)
text = replace_exact(
    text,
    "    static inline bool GetDockToggleValue(int idx) {",
    _dock_text(_dock_helpers) + "    static inline bool GetDockToggleValue(int idx) {",
    "Dock_EnsureSliders"
)
text = replace_exact(
    text,
    "        if (idx < 0 || idx >= kDockSliderCount) return 0;" + nl +
    "        const auto& sl = kDockSliders[idx];" + nl +
    "        return std::clamp(WhShim_GetSettingInt(sl.key, sl.usual), sl.min, sl.max);",
    "        if (idx < 0 || idx >= DockSliderCount()) return 0;" + nl +
    "        const auto& sl = kDockSliders[idx];" + nl +
    "        int v = WhShim_GetSettingInt(sl.key, idx >= kDockSliderCount ? 0 : sl.usual);" + nl +
    "        if (idx >= kDockSliderCount && (v < sl.min || v > sl.max)) {" + nl +
    "            v = WhShim_GetSettingInt(L\"dock.iconSize\", 44);" + nl +
    "        }" + nl +
    "        return std::clamp(v, sl.min, sl.max);",
    "Dock_GetSliderBounds"
)
text = replace_exact(
    text,
    "        for (const auto& sl : kDockSliders) WhShim_SetSettingInt(sl.key, sl.usual);",
    "        EnsureDockSliders();" + nl +
    "        for (int si = 0; si < DockSliderCount(); si++) if (IsDockKey(kDockSliders[si].key)) WhShim_SetSettingInt(kDockSliders[si].key, si < kDockSliderCount ? kDockSliders[si].usual : 0);",  # per screen: 0 = Auto
    "Dock_ResetAllSliders"
)
text = replace_exact(
    text,
    "                WhShim_SetSettingInt(kDockSliders[si].key, kDockSliders[si].usual);",
    "                WhShim_SetSettingInt(kDockSliders[si].key, si < kDockSliderCount ? kDockSliders[si].usual : 0);",
    "Dock_ResetOneSlider"
)
text = replace_exact(
    text,
    "m_hover.part == Part::DockReset && m_hover.index == si," + nl +
    "                                  val == info.usual, 1);",
    "m_hover.part == Part::DockReset && m_hover.index == si," + nl +
    "                                  si < kDockSliderCount ? val == info.usual : WhShim_GetSettingInt(info.key, 0) == 0, 1);",
    "Dock_ResetButtonAuto"
)
text = replace_exact(
    text,
    "                name += L\" \\u00B7 \" + std::to_wstring(GetDockSliderValue(si)) + sl.unit;",
    "                const int sliderVal = GetDockSliderValue(si);" + nl +
    "                if (si >= kDockSliderCount && sliderVal == 0) {" + nl +
    "                    name += L\" \\u00B7 \" + std::wstring(StandaloneDockText(L\"Auto\", L\"\\u81ea\\u52a8\", L\"Auto\"));" + nl +
    "                } else {" + nl +
    "                    name += L\" \\u00B7 \" + std::to_wstring(sliderVal) + sl.unit;" + nl +
    "                }",
    "Dock_SliderNameAuto"
)
text = replace_exact(
    text,
    "    if (si < 0 || si >= kDockSliderCount) return;",
    "    if (si < 0 || si >= DockSliderCount()) return;",
    "Dock_SetSliderAtBounds"
)
text = replace_exact(
    text,
    "            if (si >= 0 && si < kDockSliderCount) {",
    "            if (si >= 0 && si < DockSliderCount()) {",
    "Dock_ResetClickBounds"
)
text = replace_exact(
    text,
    "        for (const auto& spec : kSpecs) {" + nl +
    "            m_settings.push_back(" + nl +
    "                {(SettingKind)spec.kind, spec.value, spec.section});" + nl +
    "        }",
    "        EnsureDockSliders();" + nl +
    "        EnsureAnimScreens();" + nl +
    "        for (const auto& spec : kSpecs) {" + nl +
    "            if ((SettingKind)spec.kind == SettingKind::Dock &&" + nl +
    "                spec.value == 200) {" + nl +
    "                for (int di = 0; di < g_dockScreenCount; di++) {" + nl +
    "                    m_settings.push_back({SettingKind::Dock," + nl +
    "                                          100 + kDockSliderCount + di," + nl +
    "                                          kSectionDock});" + nl +
    "                }" + nl +
    "            }" + nl +
    "            if ((SettingKind)spec.kind == SettingKind::Dock &&" + nl +
    "                spec.value == 100) {" + nl +
    "                continue;" + nl +
    "            }" + nl +
    "            m_settings.push_back(" + nl +
    "                {(SettingKind)spec.kind, spec.value, spec.section});" + nl +
    "            if ((SettingKind)spec.kind == SettingKind::Choice &&" + nl +
    "                spec.value == kChoiceFrameRate) {" + nl +
    "                for (int ai = 0; ai < g_animScreenCount; ai++) {" + nl +
    "                    m_settings.push_back({SettingKind::Dock," + nl +
    "                                          kAnimScreenValueBase + ai," + nl +
    "                                          kSectionAnimations});" + nl +
    "                }" + nl +
    "            }" + nl +
    "        }",
    "Dock_InsertScreenSpecs"
)
_old_range = "entry.value >= 100 && entry.value < 100 + kDockSliderCount"
assert _old_range in text, "Dock slider range checks not found"
text = text.replace(_old_range, "entry.value >= 100 && entry.value < 100 + DockSliderCount()")

# 6d. Broadcast language changes immediately to StandaloneDock, DesktopIcons, MacFinder, MacActivityMonitor
old_set_lang = (
    f"    g_textLanguage = choice;{nl}"
    f"    Wh_SetIntValue(L\"islandLanguage\", choice);{nl}"
    f"    RestartIslandSoon();"
)
new_set_lang = (
    f"    g_textLanguage = choice;{nl}"
    f"    Wh_SetIntValue(L\"islandLanguage\", choice);{nl}"
    f"    WhShim_BroadcastLanguageChanged();{nl}"
    f"    RestartIslandSoon();"
)
text = replace_exact(text, old_set_lang, new_set_lang, "SetTextLanguage_Broadcast")

# 6e. Yield Island & TrayListPanel topmost Z-order when opening a tray app context menu
#     (MacIslandDock.exe runs with uiAccess="true" / ZBID_UIACCESS, which otherwise stays
#     composited above normal apps' #32768 / WS_EX_TOPMOST tray menus in ZBID_DESKTOP.)
text = replace_exact(
    text,
    f"    void FollowOwner();{nl}",
    f"    void FollowOwner();{nl}"
    f"    void DemoteNotTopmost();{nl}"
    f"    void RestoreTopmost();{nl}",
    "GlassLayer_YieldDecl"
)

text = replace_exact(
    text,
    f"void GlassLayer::FollowOwner() {{{nl}"
    f"    if (m_visible && m_hwnd && m_owner &&{nl}"
    f"        GetWindow(m_owner, GW_HWNDNEXT) != m_hwnd) {{{nl}"
    f"        SetWindowPos(m_hwnd, m_owner, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"    }}{nl}"
    f"}}",
    f"void GlassLayer::FollowOwner() {{{nl}"
    f"    if (m_visible && m_hwnd && m_owner &&{nl}"
    f"        GetWindow(m_owner, GW_HWNDNEXT) != m_hwnd) {{{nl}"
    f"        SetWindowPos(m_hwnd, m_owner, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"    }}{nl}"
    f"}}{nl}{nl}"
    f"void GlassLayer::DemoteNotTopmost() {{{nl}"
    f"    if (m_visible && m_hwnd) {{{nl}"
    f"        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"        FollowOwner();{nl}"
    f"    }}{nl}"
    f"}}{nl}{nl}"
    f"void GlassLayer::RestoreTopmost() {{{nl}"
    f"    if (m_visible && m_hwnd) {{{nl}"
    f"        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"        FollowOwner();{nl}"
    f"    }}{nl}"
    f"}}",
    "GlassLayer_YieldImpl"
)

text = replace_exact(
    text,
    f"    int m_raiseTicks = 0;{nl}",
    f"    int m_raiseTicks = 0;{nl}"
    f"    static constexpr UINT_PTR kTrayMenuYieldTimerId = 99;{nl}"
    f"    bool m_yieldedForTrayMenu = false;{nl}"
    f"    double m_trayMenuYieldStart = 0.0;{nl}"
    f"    double m_trayMenuYieldUntil = 0.0;{nl}"
    f"    DWORD m_trayMenuTargetPid = 0;{nl}"
    f"    void YieldForTrayMenu(DWORD targetPid) {{{nl}"
    f"        m_yieldedForTrayMenu = true;{nl}"
    f"        m_trayMenuYieldStart = NowSeconds();{nl}"
    f"        m_trayMenuYieldUntil = m_trayMenuYieldStart + 30.0;{nl}"
    f"        m_trayMenuTargetPid = targetPid;{nl}"
    f"        if (m_hwnd) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            if (m_glassStrip && IsWindowVisible(m_glassStrip)) {{{nl}"
    f"                SetWindowPos(m_glassStrip, HWND_NOTOPMOST, 0, 0, 0, 0,{nl}"
    f"                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"                SetWindowPos(m_glassStrip, m_hwnd, 0, 0, 0, 0,{nl}"
    f"                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            }}{nl}"
    f"            m_liquid.DemoteNotTopmost();{nl}"
    f"            SetTimer(m_hwnd, kTrayMenuYieldTimerId, 120, nullptr);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    bool IsTrayMenuLikelyActive() const {{{nl}"
    f"        HWND menuWnd = FindWindowW(L\"#32768\", nullptr);{nl}"
    f"        if (menuWnd && IsWindowVisible(menuWnd)) return true;{nl}"
    f"        GUITHREADINFO gti{{sizeof(gti)}};{nl}"
    f"        if (GetGUIThreadInfo(0, &gti) && (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE))) return true;{nl}"
    f"        HWND fg = GetForegroundWindow();{nl}"
    f"        if (fg) {{{nl}"
    f"            DWORD fgPid = 0;{nl}"
    f"            GetWindowThreadProcessId(fg, &fgPid);{nl}"
    f"            if (fgPid != 0 && fgPid != GetCurrentProcessId()) {{{nl}"
    f"                LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);{nl}"
    f"                LONG_PTR exStyle = GetWindowLongPtrW(fg, GWL_EXSTYLE);{nl}"
    f"                RECT pr{{}};{nl}"
    f"                GetWindowRect(fg, &pr);{nl}"
    f"                const bool smallPopup ={nl}"
    f"                    (pr.right - pr.left) * 2 < (m_monitor.right - m_monitor.left) &&{nl}"
    f"                    (pr.bottom - pr.top) * 2 < (m_monitor.bottom - m_monitor.top);{nl}"
    f"                if (m_trayMenuTargetPid != 0 && fgPid == m_trayMenuTargetPid &&{nl}"
    f"                    (smallPopup || (style & WS_CAPTION) != WS_CAPTION || (exStyle & WS_EX_TOPMOST) != 0)) {{{nl}"
    f"                    return true;{nl}"
    f"                }}{nl}"
    f"                if ((exStyle & WS_EX_TOPMOST) != 0 && smallPopup && (style & WS_CAPTION) != WS_CAPTION) {{{nl}"
    f"                    return true;{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    void RestoreFromTrayMenu() {{{nl}"
    f"        if (!m_yieldedForTrayMenu) return;{nl}"
    f"        m_yieldedForTrayMenu = false;{nl}"
    f"        m_trayMenuTargetPid = 0;{nl}"
    f"        if (m_hwnd) {{{nl}"
    f"            KillTimer(m_hwnd, kTrayMenuYieldTimerId);{nl}"
    f"            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            if (m_glassStrip && IsWindowVisible(m_glassStrip)) {{{nl}"
    f"                SetWindowPos(m_glassStrip, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"                SetWindowPos(m_glassStrip, m_hwnd, 0, 0, 0, 0,{nl}"
    f"                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            }}{nl}"
    f"            m_liquid.RestoreTopmost();{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    void CheckTrayMenuYield() {{{nl}"
    f"        if (!m_yieldedForTrayMenu) {{{nl}"
    f"            if (m_hwnd) KillTimer(m_hwnd, kTrayMenuYieldTimerId);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        const double now = NowSeconds();{nl}"
    f"        if (now - m_trayMenuYieldStart < 0.45) return;{nl}"
    f"        if (now >= m_trayMenuYieldUntil || !IsTrayMenuLikelyActive()) {{{nl}"
    f"            RestoreFromTrayMenu();{nl}"
    f"        }}{nl}"
    f"    }}{nl}",
    "Island_TrayMenuYieldState"
)

text = replace_exact(
    text,
    f"        case WM_LBUTTONDOWN:{nl}"
    f"        case WM_LBUTTONDBLCLK:{nl}"
    f"        case WM_RBUTTONDOWN:{nl}"
    f"            SendToTrayIcon(key, msg);{nl}"
    f"            break;",
    f"        case WM_LBUTTONDOWN:{nl}"
    f"        case WM_LBUTTONDBLCLK:{nl}"
    f"            SendToTrayIcon(key, msg);{nl}"
    f"            break;{nl}"
    f"        case WM_RBUTTONDOWN:{nl}"
    f"            AllowSetForegroundWindow(icon && icon->processId ? icon->processId : ASFW_ANY);{nl}"
    f"            YieldForTrayMenu(icon ? icon->processId : 0);{nl}"
    f"            SendToTrayIcon(key, msg);{nl}"
    f"            break;",
    "ClickTrayIcon_RButtonDownYield"
)

text = replace_exact(
    text,
    f"        case WM_RBUTTONUP:{nl}"
    f"            SendToTrayIcon(key, WM_RBUTTONUP);",
    f"        case WM_RBUTTONUP:{nl}"
    f"            AllowSetForegroundWindow(icon && icon->processId ? icon->processId : ASFW_ANY);{nl}"
    f"            YieldForTrayMenu(icon ? icon->processId : 0);{nl}"
    f"            SendToTrayIcon(key, WM_RBUTTONUP);",
    "ClickTrayIcon_RButtonUpYield"
)

text = replace_exact(
    text,
    f"    void KeepOpenForMenu() {{{nl}"
    f"        m_menuButtons = MouseButtonsHeld();{nl}"
    f"        // (Not closed when it stops being the active window.){nl}"
    f"        m_dialogShown = true;{nl}"
    f"        SetTimer(m_hwnd, kMenuTimerId, kMenuCheckMs, nullptr);{nl}"
    f"    }}",
    f"    void KeepOpenForMenu() {{{nl}"
    f"        m_menuButtons = MouseButtonsHeld();{nl}"
    f"        // (Not closed when it stops being the active window.){nl}"
    f"        m_dialogShown = true;{nl}"
    f"        if (m_hwnd) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            m_liquid.DemoteNotTopmost();{nl}"
    f"        }}{nl}"
    f"        SetTimer(m_hwnd, kMenuTimerId, kMenuCheckMs, nullptr);{nl}"
    f"    }}",
    "TrayListPanel_KeepOpenDemote"
)

text = replace_exact(
    text,
    f"    // (From the press: some apps take the focus for their menu then.){nl}"
    f"    if (msg == WM_RBUTTONDOWN) {{{nl}"
    f"        KeepOpenForMenu();{nl}"
    f"    }}{nl}"
    f"    Pass(key, msg);{nl}"
    f"    return false;",
    f"    // (From the press: some apps take the focus for their menu then.){nl}"
    f"    if (msg == WM_RBUTTONDOWN) {{{nl}"
    f"        KeepOpenForMenu();{nl}"
    f"    }}{nl}"
    f"    Pass(key, msg);{nl}"
    f"    if (msg == WM_RBUTTONUP) {{{nl}"
    f"        StopMenuWatch();{nl}"
    f"        Close();{nl}"
    f"        if (m_hwnd) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"            m_liquid.DemoteNotTopmost();{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    return false;",
    "TrayListPanel_CloseAndDemoteOnRButtonUp"
)

text = replace_exact(
    text,
    f"    if (m_visible && m_hwnd &&{nl}"
    f"        (g_settings.islandOverFullscreen || TimeUpOverFullscreen() ||{nl}"
    f"         m_fullscreenPeek)) {{{nl}"
    f"        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"    }}",
    f"    if (m_visible && m_hwnd &&{nl}"
    f"        (g_settings.islandOverFullscreen || TimeUpOverFullscreen() ||{nl}"
    f"         m_fullscreenPeek) &&{nl}"
    f"        !m_yieldedForTrayMenu && !front.flyout) {{{nl}"
    f"        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"    }}",
    "Island_OnForegroundChanged_RespectTrayMenu"
)

text = replace_exact(
    text,
    f"        if (lostTop || IsCovered()) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);",
    f"        if (!m_yieldedForTrayMenu && (lostTop || IsCovered())) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);",
    "Island_Tick_RespectTrayMenu"
)

text = replace_exact(
    text,
    f"            if (wParam == kTrayCloseTimerId) {{",
    f"            if (wParam == kTrayMenuYieldTimerId) {{{nl}"
    f"                CheckTrayMenuYield();{nl}"
    f"                return 0;{nl}"
    f"            }}{nl}"
    f"            if (wParam == kTrayCloseTimerId) {{",
    "Island_HandleMessage_TrayMenuYieldTimer"
)

text = replace_exact(
    text,
    f"        case WM_LBUTTONDOWN: {{{nl}"
    f"            if (PressBannerReply({{(short)LOWORD(lParam),",
    f"        case WM_LBUTTONDOWN: {{{nl}"
    f"            if (m_yieldedForTrayMenu) {{{nl}"
    f"                RestoreFromTrayMenu();{nl}"
    f"            }}{nl}"
    f"            if (PressBannerReply({{(short)LOWORD(lParam),",
    "Island_HandleMessage_RestoreOnClick"
)

# 6f. Software gamma ramp brightness fallback for external monitors without DDC/CI
#     (e.g. monitors returning 0xC0262582 from GetMonitorBrightness while supporting
#     GetDeviceGammaRamp / SetDeviceGammaRamp).
text = replace_exact(
    text,
    f"int PhysicalBrightness(const PHYSICAL_MONITOR& one,{nl}"
    f"                       HMONITOR monitor,{nl}"
    f"                       HMONITOR& builtIn,{nl}"
    f"                       bool* hdr = nullptr) {{",
    f"static SRWLOCK g_softBrightnessLock = SRWLOCK_INIT;{nl}"
    f"static std::unordered_map<std::wstring, int> g_softBrightnessLevels;{nl}{nl}"
    f"int ReadSoftBrightness(HMONITOR monitor) {{{nl}"
    f"    if (!monitor) return -1;{nl}"
    f"    MONITORINFOEXW mi{{}};{nl}"
    f"    mi.cbSize = sizeof(mi);{nl}"
    f"    if (!GetMonitorInfoW(monitor, &mi) || !mi.szDevice[0]) return -1;{nl}"
    f"    std::wstring dev(mi.szDevice);{nl}"
    f"    AcquireSRWLockShared(&g_softBrightnessLock);{nl}"
    f"    auto it = g_softBrightnessLevels.find(dev);{nl}"
    f"    if (it != g_softBrightnessLevels.end()) {{{nl}"
    f"        int cached = it->second;{nl}"
    f"        ReleaseSRWLockShared(&g_softBrightnessLock);{nl}"
    f"        return cached;{nl}"
    f"    }}{nl}"
    f"    ReleaseSRWLockShared(&g_softBrightnessLock);{nl}"
    f"    HDC dc = CreateDCW(L\"DISPLAY\", mi.szDevice, nullptr, nullptr);{nl}"
    f"    if (!dc) return -1;{nl}"
    f"    WORD ramp[3][256]{{}};{nl}"
    f"    bool ok = GetDeviceGammaRamp(dc, ramp) != FALSE;{nl}"
    f"    DeleteDC(dc);{nl}"
    f"    if (!ok) return -1;{nl}"
    f"    int level = std::clamp((int)std::lround(((ramp[0][255] / 65535.0) - 0.20) / 0.80 * 100.0), 0, 100);{nl}"
    f"    AcquireSRWLockExclusive(&g_softBrightnessLock);{nl}"
    f"    g_softBrightnessLevels[dev] = level;{nl}"
    f"    ReleaseSRWLockExclusive(&g_softBrightnessLock);{nl}"
    f"    return level;{nl}"
    f"}}{nl}{nl}"
    f"bool WriteSoftBrightness(HMONITOR monitor, int level) {{{nl}"
    f"    if (!monitor) return false;{nl}"
    f"    level = std::clamp(level, 0, 100);{nl}"
    f"    MONITORINFOEXW mi{{}};{nl}"
    f"    mi.cbSize = sizeof(mi);{nl}"
    f"    if (!GetMonitorInfoW(monitor, &mi) || !mi.szDevice[0]) return false;{nl}"
    f"    HDC dc = CreateDCW(L\"DISPLAY\", mi.szDevice, nullptr, nullptr);{nl}"
    f"    if (!dc) return false;{nl}"
    f"    const double scale = 0.20 + 0.80 * (level / 100.0);{nl}"
    f"    WORD ramp[3][256]{{}};{nl}"
    f"    for (int i = 0; i < 256; i++) {{{nl}"
    f"        WORD v = (WORD)std::clamp((int)std::lround(i * 257.0 * scale), 0, 65535);{nl}"
    f"        ramp[0][i] = v;{nl}"
    f"        ramp[1][i] = v;{nl}"
    f"        ramp[2][i] = v;{nl}"
    f"    }}{nl}"
    f"    bool ok = SetDeviceGammaRamp(dc, ramp) != FALSE;{nl}"
    f"    DeleteDC(dc);{nl}"
    f"    if (ok) {{{nl}"
    f"        AcquireSRWLockExclusive(&g_softBrightnessLock);{nl}"
    f"        g_softBrightnessLevels[mi.szDevice] = level;{nl}"
    f"        ReleaseSRWLockExclusive(&g_softBrightnessLock);{nl}"
    f"    }}{nl}"
    f"    return ok;{nl}"
    f"}}{nl}{nl}"
    f"int PhysicalBrightness(const PHYSICAL_MONITOR& one,{nl}"
    f"                       HMONITOR monitor,{nl}"
    f"                       HMONITOR& builtIn,{nl}"
    f"                       bool* hdr = nullptr) {{",
    "SoftBrightness_Helpers"
)

text = replace_exact(
    text,
    f"    if (builtIn && monitor == builtIn) {{{nl}"
    f"        builtIn = nullptr;{nl}"
    f"        return ReadBuiltInBrightness();{nl}"
    f"    }}{nl}"
    f"    return -1;",
    f"    if (builtIn && monitor == builtIn) {{{nl}"
    f"        builtIn = nullptr;{nl}"
    f"        return ReadBuiltInBrightness();{nl}"
    f"    }}{nl}"
    f"    return ReadSoftBrightness(monitor);",
    "PhysicalBrightness_SoftFallback"
)

text = replace_exact(
    text,
    f"                if (builtIn && monitor == builtIn) {{{nl}"
    f"                    builtIn = nullptr;{nl}"
    f"                    answered = WriteBuiltInBrightness(level) && answered;{nl}"
    f"                }} else {{{nl}"
    f"                    answered = false;{nl}"
    f"                }}",
    f"                if (builtIn && monitor == builtIn) {{{nl}"
    f"                    builtIn = nullptr;{nl}"
    f"                    answered = WriteBuiltInBrightness(level) && answered;{nl}"
    f"                }} else {{{nl}"
    f"                    answered = WriteSoftBrightness(monitor, level) && answered;{nl}"
    f"                }}",
    "WriteBrightness_SoftFallback"
)

# 6g. Route Island Control Center Sound card slider & mute to hardware audio interface when enabled
text = replace_exact(
    text,
    f"constexpr UINT WM_APP_TRIGGER_LAUNCHER = WM_APP + 210;",
    f"constexpr UINT WM_APP_TRIGGER_LAUNCHER = WM_APP + 210;{nl}"
    f"extern bool StandaloneHwAudioGet(PCWSTR defaultEndpointName, float* outScalar, float* outDb, bool* outMuted, WCHAR* outLabel, int labelCap);{nl}"
    f"extern bool StandaloneHwAudioSet(PCWSTR defaultEndpointName, float scalar, bool muted, float* outDb);{nl}"
    f"extern bool StandaloneHwAudioToggleMute(PCWSTR defaultEndpointName, float* outScalar, float* outDb, bool* outMuted);",
    "HwAudio_Externs"
)

text = replace_exact(
    text,
    f"    bool m_hasVolume = false;{nl}"
    f"    std::wstring m_device;",
    f"    bool m_hasVolume = false;{nl}"
    f"    bool m_hwAudioActive = false;{nl}"
    f"    float m_hwAudioDb = 0.0f;{nl}"
    f"    std::wstring m_hwAudioLabel;{nl}"
    f"    std::wstring m_device;",
    "HwAudio_Members"
)

text = replace_exact(
    text,
    f"        m_hasVolume = SUCCEEDED(volume->GetMasterVolumeLevelScalar(&m_volume)) &&{nl}"
    f"                      SUCCEEDED(volume->GetMute(&muted));{nl}"
    f"        m_muted = muted;{nl}"
    f"    }}",
    f"        m_hasVolume = SUCCEEDED(volume->GetMasterVolumeLevelScalar(&m_volume)) &&{nl}"
    f"                      SUCCEEDED(volume->GetMute(&muted));{nl}"
    f"        m_muted = muted;{nl}"
    f"    }}{nl}"
    f"    m_hwAudioActive = false;{nl}"
    f"    m_hwAudioLabel.clear();{nl}"
    f"    if (!m_device.empty()) {{{nl}"
    f"        float hwVol = 0.0f, hwDb = 0.0f;{nl}"
    f"        bool hwMuted = false;{nl}"
    f"        WCHAR hwLbl[128]{{}};{nl}"
    f"        if (StandaloneHwAudioGet(m_device.c_str(), &hwVol, &hwDb, &hwMuted, hwLbl, ARRAYSIZE(hwLbl))) {{{nl}"
    f"            m_hasVolume = true;{nl}"
    f"            m_volume = hwVol;{nl}"
    f"            m_muted = hwMuted;{nl}"
    f"            m_hwAudioActive = true;{nl}"
    f"            m_hwAudioDb = hwDb;{nl}"
    f"            m_hwAudioLabel = hwLbl;{nl}"
    f"        }}{nl}"
    f"    }}",
    "HwAudio_Update"
)

text = replace_exact(
    text,
    f"        const std::wstring percent ={nl}"
    f"            m_hasVolume ? (m_muted ? std::wstring(Tr(L\"Muted\", L\"Mudo\")){nl}"
    f"                                   : std::to_wstring((int)std::lround({nl}"
    f"                                         m_volume * 100)) +{nl}"
    f"                                         L\"%\"){nl}"
    f"                        : L\"\";",
    f"        std::wstring percent;{nl}"
    f"        if (m_hasVolume) {{{nl}"
    f"            if (m_muted) {{{nl}"
    f"                percent = Tr(L\"Muted\", L\"Mudo\");{nl}"
    f"            }} else if (m_hwAudioActive) {{{nl}"
    f"                WCHAR dbBuf[48]{{}};{nl}"
    f"                float dbShown = std::fabs(m_hwAudioDb) < 0.05f ? 0.0f : m_hwAudioDb;{nl}"
    f"                swprintf_s(dbBuf, L\"%.1f dB \\u00B7 %d%%\", dbShown, (int)std::lround(m_volume * 100));{nl}"
    f"                percent = dbBuf;{nl}"
    f"            }} else {{{nl}"
    f"                percent = std::to_wstring((int)std::lround(m_volume * 100)) + L\"%\";{nl}"
    f"            }}{nl}"
    f"        }}",
    "HwAudio_DrawPercent"
)

text = replace_exact(
    text,
    f"        const std::wstring device = m_device.empty(){nl}"
    f"                                        ? std::wstring(Tr(L\"Output\", L\"Saída\")){nl}"
    f"                                        : m_device;",
    f"        const std::wstring device = (m_hwAudioActive && !m_hwAudioLabel.empty()){nl}"
    f"                                        ? m_hwAudioLabel{nl}"
    f"                                        : (m_device.empty(){nl}"
    f"                                               ? std::wstring(Tr(L\"Output\", L\"Saída\")){nl}"
    f"                                               : m_device);",
    "HwAudio_DrawDevice"
)

text = replace_exact(
    text,
    f"    if (auto volume = g_island->GetVolume(nullptr)) {{{nl}"
    f"        volume->SetMasterVolumeLevelScalar(level, nullptr);{nl}"
    f"        volume->SetMute(level <= 0.001f, nullptr);{nl}"
    f"    }}{nl}"
    f"    m_volume = level;{nl}"
    f"    m_muted = level <= 0.001f;{nl}"
    f"    g_island->OnVolumeChanged();",
    f"    if (!mixer && m_hwAudioActive && !m_device.empty()) {{{nl}"
    f"        float newDb = m_hwAudioDb;{nl}"
    f"        StandaloneHwAudioSet(m_device.c_str(), level, level <= 0.001f, &newDb);{nl}"
    f"        m_hwAudioDb = newDb;{nl}"
    f"        m_volume = level;{nl}"
    f"        m_muted = level <= 0.001f;{nl}"
    f"        g_island->OnVolumeChanged();{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (auto volume = g_island->GetVolume(nullptr)) {{{nl}"
    f"        volume->SetMasterVolumeLevelScalar(level, nullptr);{nl}"
    f"        volume->SetMute(level <= 0.001f, nullptr);{nl}"
    f"    }}{nl}"
    f"    m_volume = level;{nl}"
    f"    m_muted = level <= 0.001f;{nl}"
    f"    g_island->OnVolumeChanged();",
    "HwAudio_SetVolumeAt"
)

text = replace_exact(
    text,
    f"    if (auto volume = g_island->GetVolume(nullptr)) {{{nl}"
    f"        const float level = std::clamp(m_volume + step, 0.0f, 1.0f);{nl}"
    f"        volume->SetMasterVolumeLevelScalar(level, nullptr);{nl}"
    f"        // (At 0 muted, as the slider does.){nl}"
    f"        volume->SetMute(level <= 0.001f, nullptr);{nl}"
    f"        m_volume = level;{nl}"
    f"        m_muted = level <= 0.001f;{nl}"
    f"        g_island->OnVolumeChanged();{nl}"
    f"    }}",
    f"    if (m_hwAudioActive && !m_device.empty()) {{{nl}"
    f"        const float level = std::clamp(m_volume + step, 0.0f, 1.0f);{nl}"
    f"        float newDb = m_hwAudioDb;{nl}"
    f"        StandaloneHwAudioSet(m_device.c_str(), level, level <= 0.001f, &newDb);{nl}"
    f"        m_hwAudioDb = newDb;{nl}"
    f"        m_volume = level;{nl}"
    f"        m_muted = level <= 0.001f;{nl}"
    f"        g_island->OnVolumeChanged();{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    if (auto volume = g_island->GetVolume(nullptr)) {{{nl}"
    f"        const float level = std::clamp(m_volume + step, 0.0f, 1.0f);{nl}"
    f"        volume->SetMasterVolumeLevelScalar(level, nullptr);{nl}"
    f"        // (At 0 muted, as the slider does.){nl}"
    f"        volume->SetMute(level <= 0.001f, nullptr);{nl}"
    f"        m_volume = level;{nl}"
    f"        m_muted = level <= 0.001f;{nl}"
    f"        g_island->OnVolumeChanged();{nl}"
    f"    }}",
    "HwAudio_OnWheel"
)

text = replace_exact(
    text,
    f"        case Part::VolumeIcon:{nl}"
    f"            if (auto volume = g_island ? g_island->GetVolume(nullptr) : nullptr) {{{nl}"
    f"                volume->SetMute(!m_muted, nullptr);{nl}"
    f"                m_muted = !m_muted;{nl}"
    f"                g_island->OnVolumeChanged();{nl}"
    f"            }}{nl}"
    f"            return true;",
    f"        case Part::VolumeIcon:{nl}"
    f"            if (m_hwAudioActive && m_view != View::Mixer && !m_device.empty()) {{{nl}"
    f"                float newVol = m_volume, newDb = m_hwAudioDb;{nl}"
    f"                bool newMuted = !m_muted;{nl}"
    f"                if (StandaloneHwAudioToggleMute(m_device.c_str(), &newVol, &newDb, &newMuted)) {{{nl}"
    f"                    m_volume = newVol;{nl}"
    f"                    m_hwAudioDb = newDb;{nl}"
    f"                    m_muted = newMuted;{nl}"
    f"                    if (g_island) g_island->OnVolumeChanged();{nl}"
    f"                }}{nl}"
    f"                return true;{nl}"
    f"            }}{nl}"
    f"            if (auto volume = g_island ? g_island->GetVolume(nullptr) : nullptr) {{{nl}"
    f"                volume->SetMute(!m_muted, nullptr);{nl}"
    f"                m_muted = !m_muted;{nl}"
    f"                g_island->OnVolumeChanged();{nl}"
    f"            }}{nl}"
    f"            return true;",
    "HwAudio_MuteClick"
)

# 7. Strip Windhawk launcher / Wh_ModInit..Wh_ModUninit at bottom and expose Standalone API
marker = f"bool g_isToolModProcessLauncher;{nl}"
idx = text.find(marker)
assert idx != -1, "Could not find Windhawk tool-mod launcher block"

standalone_tail = f"""
// ============================================================================
// Standalone Entrypoints (replaces Windhawk launcher/hooks)
// ============================================================================
HANDLE g_toolModProcessMutex = nullptr;

bool StandaloneIslandInit() {{
    g_isExplorer = false;
    g_module = GetModuleHandleW(nullptr);
    const BOOL ok = WhTool_ModInit();
    g_keepLog = true;
    return ok != FALSE;
}}

void StandaloneIslandUninit() {{
    WhTool_ModUninit();
}}

void StandaloneIslandReloadSettings() {{
    WhTool_ModSettingsChanged();
}}

HWND StandaloneIslandGetMainHwnd() {{
    return g_islandWnd.load();
}}

void StandaloneIslandTriggerLauncher() {{
    HWND hwnd = g_islandWnd.load();
    if (hwnd && IsWindow(hwnd)) {{
        PostMessageW(hwnd, WM_APP_TRIGGER_LAUNCHER, 0, 0);
    }}
}}

void StandaloneIslandHandleTrayCopyData(const COPYDATASTRUCT* cds) {{
    if (!cds) return;
    OnTrayNotify(cds);
}}

void StandaloneIslandSendTrayIcons() {{
    g_trayIconsSendPending = false;
    HWND island = g_islandWnd.load();
    if (island && IsWindow(island)) {{
        PostMessageW(island, WM_APP_TRAY, 0, 0);
    }}
}}

bool StandaloneIslandHandleTaskbarIpc(HWND sender,
                                      const COPYDATASTRUCT* cds,
                                      LRESULT* outResult,
                                      bool* outShouldBroadcastTaskbarCreated) {{
    if (outResult) *outResult = 0;
    if (outShouldBroadcastTaskbarCreated) *outShouldBroadcastTaskbarCreated = false;
    if (!cds || !(IsIpcSender(sender, kIslandClassName) || IsIpcSender(sender, kNotifierClassName))) {{
        return false;
    }}
    switch (cds->dwData) {{
        case kIpcHello:
            g_settings.islandTray = Wh_GetIntValue(L"islandTray", 1) != 0;
            g_settings.showIsland = true;
            TakeBackTrayIcons();
            if (HWND island = g_islandWnd.load(); island && IsWindow(island)) {{
                PostMessageW(island, WM_APP_TRAY, 0, 0);
            }}
            if (outShouldBroadcastTaskbarCreated) {{
                *outShouldBroadcastTaskbarCreated = !g_trayIconsRequested.exchange(true);
            }}
            if (outResult) *outResult = TRUE;
            return true;
        case kIpcTrayPlaces:
            ReceiveTrayPlaces(cds);
            if (outResult) *outResult = TRUE;
            return true;
        case kIpcTrayClick:
            PostTrayClick(cds);
            if (outResult) *outResult = TRUE;
            return true;
        case kIpcNotifiedApps:
        case kIpcProgressWanted:
            if (outResult) *outResult = TRUE;
            return true;
    }}
    return false;
}}

LRESULT StandaloneIslandHandleTrayRect(const COPYDATASTRUCT* cds,
                                       bool underMouse,
                                       bool meanwhile) {{
    if (!cds) return 0;
    return meanwhile ? TrayIconRectMeanwhile(cds) : OnTrayIconRectRequest(cds, underMouse);
}}

void StandaloneIslandKeepTrayIcons() {{
    KeepTrayIcons();
}}

void StandaloneIslandTakeBackTrayIcons() {{
    TakeBackTrayIcons();
}}

int StandaloneIslandGetTrayIconCount() {{
    AcquireSRWLockShared(&g_trayIconsLock);
    int n = static_cast<int>(g_trayIcons.size());
    ReleaseSRWLockShared(&g_trayIconsLock);
    return n;
}}
"""

# Unified animation refresh rate choices (Screen / 144 / 120 / 90 / 60 / 30 FPS)
text = replace_exact(
    text,
    "constexpr int kFrameRates[] = {0, 90, 60, 30};",
    "constexpr int kFrameRates[] = {0, 144, 120, 90, 60, 30};" + nl +
    "inline int FrameRateIndexFromHz(int hz) {" + nl +
    "    if (hz == 0) return 0;" + nl +
    "    if (hz == 144) return 1;" + nl +
    "    if (hz == 120) return 2;" + nl +
    "    if (hz == 90) return 3;" + nl +
    "    if (hz == 30) return 5;" + nl +
    "    return 4; // default 60 FPS" + nl +
    "}",
    "FrameRate_Array"
)
text = replace_exact(
    text,
    "return 1 + choice.on + choice.level * 2 + choice.rate * 8 +" + nl +
    "           choice.speed * 32;",
    "return 1 + choice.on + choice.level * 2 + std::clamp(choice.rate, 0, 3) * 8 +" + nl +
    "           choice.speed * 32;",
    "FrameRate_EncodeSafe"
)
text = replace_exact(
    text,
    "    choice.rate = std::clamp(choice.rate, 0, 3);",
    "    choice.rate = std::clamp(choice.rate, 0, (int)std::size(kFrameRates) - 1);",
    "FrameRate_ApplyClamp"
)
text = replace_exact(
    text,
    "    ApplyAnimationChoice(DecodeAnimations(island));",
    "    AnimationChoice decoded = DecodeAnimations(island);" + nl +
    "    decoded.rate = FrameRateIndexFromHz(WhShim_GetSettingInt(L\"anim.frameRateHz\", 60));" + nl +
    "    ApplyAnimationChoice(decoded);",
    "FrameRate_LoadFromShim"
)
text = replace_exact(
    text,
    "    if (keep) {" + nl +
    "        StoreProfileInt(L\"animationsIsland\"," + nl +
    "                        EncodeAnimations(g_animationChoice));" + nl +
    "    }",
    "    if (keep) {" + nl +
    "        StoreProfileInt(L\"animationsIsland\"," + nl +
    "                        EncodeAnimations(g_animationChoice));" + nl +
    "        WhShim_SetSettingInt(L\"anim.frameRateHz\", kFrameRates[g_animationChoice.rate]);" + nl +
    "        WhShim_NotifyDockSettingsChanged();" + nl +
    "    }",
    "FrameRate_SaveAndNotify"
)
text = replace_exact(
    text,
    "        case kChoiceFrameRate:" + nl +
    "        case kChoiceDateOrder:",
    "        case kChoiceFrameRate:" + nl +
    "            return (int)std::size(kFrameRates);" + nl +
    "        case kChoiceDateOrder:",
    "FrameRate_ChoiceCount"
)
text = replace_exact(
    text,
    "        {SettingKind::Choice, kChoiceFrameRate," + nl +
    "         L\"Smoothness of the animations, matching the screen or a fixed rate\"," + nl +
    "         L\"Fluidez das animações, igual à tela ou em uma taxa fixa\"},",
    "        {SettingKind::Choice, kChoiceFrameRate," + nl +
    "         L\"Default refresh rate for all animations (Island, Dock, Window Animations & Volume OSD); can be overridden per screen below\"," + nl +
    "         L\"Taxa de atualização padrão de todas as animações (Ilha, Dock, Janelas e Volume); pode ser ajustada por tela abaixo\"},",
    "FrameRate_Description"
)

# Per-monitor Island frame pacing
text = replace_exact(
    text,
    "    bool Animating() const { return m_animating; }",
    "    bool Animating() const { return m_animating; }" + nl +
    "    double EffectiveFrameRate() const {" + nl +
    "        return WhShim_GetMonitorEffectiveHz(CurrentMonitor());" + nl +
    "    }" + nl +
    "    bool IsFrameDue(double now, double effectiveHz) const {" + nl +
    "        if (m_freshStart) return true;" + nl +
    "        const double minInterval = 1.0 / std::max(15.0, effectiveHz);" + nl +
    "        const double tol = std::min(0.0015, minInterval * 0.25);" + nl +
    "        return (now - m_lastFrame) >= (minInterval - tol);" + nl +
    "    }",
    "Island_PerMonitorFpsMethods"
)
text = replace_exact(
    text,
    "    const int limit = g_frameRateLimit.load(std::memory_order_relaxed);" + nl +
    "    const double longest =" + nl +
    "        m_freshStart ? 0.008 : std::max(0.025, limit ? 1.5 / limit : 0.0);",
    "    const double effHz = EffectiveFrameRate();" + nl +
    "    const double longest =" + nl +
    "        m_freshStart ? 0.008 : std::max(0.025, 1.5 / std::max(15.0, effHz));",
    "Island_AnimationFrame_PerMonitor"
)
text = replace_exact(
    text,
    "void RunIslandFrames();",
    "double RunIslandFrames();",
    "RunIslandFrames_Decl_PerMonitor"
)
text = replace_exact(
    text,
    "void RunIslandFrames() {" + nl +
    "    for (Island* island : std::vector<Island*>(g_islands)) {" + nl +
    "        if (island->Animating()) {" + nl +
    "            IslandScope scope(island);" + nl +
    "            island->AnimationFrame();" + nl +
    "        }" + nl +
    "    }" + nl +
    "}",
    "double RunIslandFrames() {" + nl +
    "    const double now = NowSeconds();" + nl +
    "    double maxHz = 0.0;" + nl +
    "    for (Island* island : std::vector<Island*>(g_islands)) {" + nl +
    "        if (!island->Animating()) {" + nl +
    "            continue;" + nl +
    "        }" + nl +
    "        const double effHz = island->EffectiveFrameRate();" + nl +
    "        if (effHz > maxHz) {" + nl +
    "            maxHz = effHz;" + nl +
    "        }" + nl +
    "        if (!island->IsFrameDue(now, effHz)) {" + nl +
    "            continue;" + nl +
    "        }" + nl +
    "        IslandScope scope(island);" + nl +
    "        island->AnimationFrame();" + nl +
    "    }" + nl +
    "    return maxHz;" + nl +
    "}",
    "RunIslandFrames_PerMonitor"
)
text = replace_exact(
    text,
    "                    RunIslandFrames();" + nl +
    "                    WaitForAnimationFrame(frames);",
    "                    const double activeHz = RunIslandFrames();" + nl +
    "                    WaitForAnimationFrame(frames, activeHz);",
    "IslandThreadProc_PerMonitorWait"
)
text = replace_exact(
    text,
    "        ClipSlideStep(hWnd, nullptr);" + nl +
    "        if (t >= 1) {" + nl +
    "            break;" + nl +
    "        }" + nl +
    "        WaitForAnimationFrame(frames);",
    "        ClipSlideStep(hWnd, nullptr);" + nl +
    "        if (t >= 1) {" + nl +
    "            break;" + nl +
    "        }" + nl +
    "        WaitForAnimationFrame(frames, WhShim_GetMonitorEffectiveHz(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST)));",
    "SlideTaskbar_PerMonitorWait"
)
text = replace_exact(
    text,
    "                whole = true;" + nl +
    "                continue;" + nl +
    "            }" + nl +
    "            WaitForAnimationFrame(timer);",
    "                whole = true;" + nl +
    "                continue;" + nl +
    "            }" + nl +
    "            WaitForAnimationFrame(timer, WhShim_GetMonitorEffectiveHz(MonitorFromRect(&change->monitor, MONITOR_DEFAULTTONEAREST)));",
    "WallpaperTransition_PerMonitorWait"
)

# --- Standalone DesktopEmptyAt compatibility (islandDesktopClick in standalone shell mode) ---
text = replace_exact(
    text,
    f"    if (isClass(list, L\"Progman\") || isClass(list, L\"WorkerW\")) {{{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    if (isClass(list, L\"SHELLDLL_DefView\")) {{{nl}"
    f"        const HWND parent = GetParent(list);{nl}"
    f"        return isClass(parent, L\"Progman\") || isClass(parent, L\"WorkerW\");{nl}"
    f"    }}{nl}"
    f"    const HWND view = list ? GetParent(list) : nullptr;{nl}"
    f"    const HWND top = view ? GetParent(view) : nullptr;{nl}"
    f"    if (!isClass(list, L\"SysListView32\") ||{nl}"
    f"        !isClass(view, L\"SHELLDLL_DefView\") ||{nl}"
    f"        !(isClass(top, L\"Progman\") || isClass(top, L\"WorkerW\"))) {{{nl}"
    f"        return false;{nl}"
    f"    }}",
    f"    if (isClass(list, L\"Progman\") || isClass(list, L\"WorkerW\") ||{nl}"
    f"        isClass(list, L\"MacIslandDock_Wallpaper\")) {{{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    if (isClass(list, L\"SHELLDLL_DefView\")) {{{nl}"
    f"        const HWND parent = GetParent(list);{nl}"
    f"        return isClass(parent, L\"Progman\") || isClass(parent, L\"WorkerW\");{nl}"
    f"    }}{nl}"
    f"    const HWND view = list ? GetParent(list) : nullptr;{nl}"
    f"    const HWND top = view ? GetParent(view) : nullptr;{nl}"
    f"    const bool standaloneList ={nl}"
    f"        isClass(list, L\"SysListView32\") && isClass(view, L\"MacIslandDock_Wallpaper\");{nl}"
    f"    if (!standaloneList &&{nl}"
    f"        (!isClass(list, L\"SysListView32\") ||{nl}"
    f"         !isClass(view, L\"SHELLDLL_DefView\") ||{nl}"
    f"         !(isClass(top, L\"Progman\") || isClass(top, L\"WorkerW\")))) {{{nl}"
    f"        return false;{nl}"
    f"    }}",
    "DesktopEmptyAt_StandaloneWallpaper"
)

# --- Island Panel Chinese IME Support (inline composition + anchored candidate window) ---
text = replace_exact(
    text,
    f"        float caretX = textRect.left;{nl}"
    f"        float caretTop = textRect.top;{nl}"
    f"        float caretHeight = line;{nl}"
    f"        if (text.empty()) {{{nl}"
    f"            brush->SetColor(Fg(0.4f));{nl}"
    f"            target->DrawText(hint, (UINT32)wcslen(hint), format,{nl}"
    f"                             {{textRect.left, textRect.top, textRect.right,{nl}"
    f"                              textRect.top + line}},{nl}"
    f"                             brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"            edit.layout = nullptr;{nl}"
    f"            edit.origin = {{textRect.left, textRect.top}};{nl}"
    f"        }} else {{{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);{nl}"
    f"            }}{nl}"
    f"            const EditCaret caret = DrawEditText({nl}"
    f"                target, brush, m_dwrite, format, text, edit, textRect,{nl}"
    f"                oneLine ? line : textRect.bottom - textRect.top, line);{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);{nl}"
    f"            }}{nl}"
    f"            caretX = caret.x;{nl}"
    f"            caretTop = caret.top;{nl}"
    f"            caretHeight = caret.height;{nl}"
    f"        }}{nl}"
    f"        // The caret, where the box shows it.",
    f"        float caretX = textRect.left;{nl}"
    f"        float caretTop = textRect.top;{nl}"
    f"        float caretHeight = line;{nl}"
    f"        if (focused && !m_imeCompStr.empty()) {{{nl}"
    f"            const size_t insertPos = edit.Selecting(){nl}"
    f"                                         ? edit.SelectionStart(){nl}"
    f"                                         : std::min(edit.caret, text.size());{nl}"
    f"            const size_t selEnd = edit.Selecting(){nl}"
    f"                                      ? edit.SelectionEnd(){nl}"
    f"                                      : insertPos;{nl}"
    f"            const std::wstring displayText ={nl}"
    f"                text.substr(0, insertPos) + m_imeCompStr + text.substr(selEnd);{nl}"
    f"            TextEdit tempEdit = edit;{nl}"
    f"            tempEdit.caret = insertPos + std::min(m_imeCompCursor, m_imeCompStr.size());{nl}"
    f"            tempEdit.anchor = std::wstring::npos;{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);{nl}"
    f"            }}{nl}"
    f"            const EditCaret caret = DrawEditText({nl}"
    f"                target, brush, m_dwrite, format, displayText, tempEdit, textRect,{nl}"
    f"                oneLine ? line : textRect.bottom - textRect.top, line);{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);{nl}"
    f"            }}{nl}"
    f"            if (tempEdit.layout) {{{nl}"
    f"                UINT32 hitCount = 0;{nl}"
    f"                tempEdit.layout->HitTestTextRange({nl}"
    f"                    (UINT32)insertPos, (UINT32)m_imeCompStr.size(),{nl}"
    f"                    tempEdit.origin.x, tempEdit.origin.y, nullptr, 0, &hitCount);{nl}"
    f"                if (hitCount > 0) {{{nl}"
    f"                    std::vector<DWRITE_HIT_TEST_METRICS> hits(hitCount);{nl}"
    f"                    if (SUCCEEDED(tempEdit.layout->HitTestTextRange({nl}"
    f"                            (UINT32)insertPos, (UINT32)m_imeCompStr.size(),{nl}"
    f"                            tempEdit.origin.x, tempEdit.origin.y,{nl}"
    f"                            hits.data(), hitCount, &hitCount))) {{{nl}"
    f"                        target->PushAxisAlignedClip(textRect, D2D1_ANTIALIAS_MODE_ALIASED);{nl}"
    f"                        brush->SetColor(Accent(0.85f));{nl}"
    f"                        const float thick = std::max(1.0f, 1.4f * s);{nl}"
    f"                        for (UINT32 i = 0; i < hitCount; i++) {{{nl}"
    f"                            const float uy = hits[i].top + hits[i].height - thick * 0.5f;{nl}"
    f"                            target->FillRectangle({nl}"
    f"                                {{hits[i].left, uy - thick * 0.5f,{nl}"
    f"                                 hits[i].left + std::max(hits[i].width, 2.0f),{nl}"
    f"                                 uy + thick * 0.5f}},{nl}"
    f"                                brush);{nl}"
    f"                        }}{nl}"
    f"                        target->PopAxisAlignedClip();{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            edit.origin = tempEdit.origin;{nl}"
    f"            caretX = caret.x;{nl}"
    f"            caretTop = caret.top;{nl}"
    f"            caretHeight = caret.height;{nl}"
    f"        }} else if (text.empty()) {{{nl}"
    f"            brush->SetColor(Fg(0.4f));{nl}"
    f"            target->DrawText(hint, (UINT32)wcslen(hint), format,{nl}"
    f"                             {{textRect.left, textRect.top, textRect.right,{nl}"
    f"                              textRect.top + line}},{nl}"
    f"                             brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);{nl}"
    f"            edit.layout = nullptr;{nl}"
    f"            edit.origin = {{textRect.left, textRect.top}};{nl}"
    f"        }} else {{{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);{nl}"
    f"            }}{nl}"
    f"            const EditCaret caret = DrawEditText({nl}"
    f"                target, brush, m_dwrite, format, text, edit, textRect,{nl}"
    f"                oneLine ? line : textRect.bottom - textRect.top, line);{nl}"
    f"            if (oneLine) {{{nl}"
    f"                format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);{nl}"
    f"            }}{nl}"
    f"            caretX = caret.x;{nl}"
    f"            caretTop = caret.top;{nl}"
    f"            caretHeight = caret.height;{nl}"
    f"        }}{nl}"
    f"        if (focused) {{{nl}"
    f"            D2D1_MATRIX_3X2_F xf{{}};{nl}"
    f"            target->GetTransform(&xf);{nl}"
    f"            m_imeAnchorValid = true;{nl}"
    f"            m_imeCaret = {{(LONG)std::lround(caretX * xf._11 + xf._31),{nl}"
    f"                          (LONG)std::lround(caretTop * xf._22 + xf._32)}};{nl}"
    f"            m_imeBox = {{(LONG)std::lround(box.left * xf._11 + xf._31),{nl}"
    f"                        (LONG)std::lround(box.top * xf._22 + xf._32),{nl}"
    f"                        (LONG)std::lround(box.right * xf._11 + xf._31),{nl}"
    f"                        (LONG)std::lround(box.bottom * xf._22 + xf._32)}};{nl}"
    f"            m_imeLineH = std::max(12, (int)std::lround(caretHeight * xf._22));{nl}"
    f"        }}{nl}"
    f"        // The caret, where the box shows it.",
    "Panel_DrawEditBox_IME"
)

text = replace_exact(
    text,
    f"    D2D1_RECT_F m_source{{}};{nl}"
    f"    POINT m_contentOffset{{}};",
    f"    D2D1_RECT_F m_source{{}};{nl}"
    f"    POINT m_contentOffset{{}};{nl}"
    f"    bool m_imeAnchorValid = false;{nl}"
    f"    POINT m_imeCaret{{}};{nl}"
    f"    RECT m_imeBox{{}};{nl}"
    f"    int m_imeLineH = 18;{nl}"
    f"    POINT m_lastImeCaret{{-1, -1}};{nl}"
    f"    RECT m_lastImeBox{{}};{nl}"
    f"    int m_lastImeLineH = 0;{nl}"
    f"    bool m_imeCaretCreated = false;{nl}"
    f"    int m_imeCaretH = 0;{nl}"
    f"    std::wstring m_imeCompStr;{nl}"
    f"    size_t m_imeCompCursor = 0;{nl}"
    f"    void UpdateImePosition(HWND hWnd, bool force = false) {{{nl}"
    f"        if (!hWnd || !m_imeAnchorValid) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        POINT anchorPt = m_imeCaret;{nl}"
    f"        POINT candPt = {{m_imeCaret.x,{nl}"
    f"                        m_imeBox.bottom + (LONG)std::round(4 * m_scale)}};{nl}"
    f"        RECT excludeRc = m_imeBox;{nl}"
    f"        if (!m_windowed) {{{nl}"
    f"            const LONG panelLeft = m_contentOffset.x;{nl}"
    f"            const LONG panelTop = m_contentOffset.y;{nl}"
    f"            const LONG panelRight = m_contentOffset.x + m_size.cx;{nl}"
    f"            const LONG panelBottom = m_contentOffset.y + (LONG)ShownHeight();{nl}"
    f"            const LONG gap = (LONG)std::round(8 * m_scale);{nl}"
    f"            const LONG estCandW = (LONG)std::round(576 * m_scale);{nl}"
    f"            LONG ax = panelLeft + (m_size.cx - estCandW) / 2;{nl}"
    f"            LONG ay = panelBottom + gap;{nl}"
    f"            RECT wr{{}};{nl}"
    f"            GetWindowRect(hWnd, &wr);{nl}"
    f"            bool placedBelow = true;{nl}"
    f"            if (wr.top + ay + (LONG)std::round(64 * m_scale) > m_workRect.bottom) {{{nl}"
    f"                placedBelow = false;{nl}"
    f"                if (wr.left + panelLeft - (LONG)std::round(400 * m_scale) >= m_workRect.left) {{{nl}"
    f"                    ax = panelLeft - (LONG)std::round(400 * m_scale);{nl}"
    f"                    ay = m_imeBox.top;{nl}"
    f"                }} else {{{nl}"
    f"                    ax = panelRight + gap;{nl}"
    f"                    ay = m_imeBox.top;{nl}"
    f"                }}{nl}"
    f"            }} else {{{nl}"
    f"                const LONG minAx = (m_workRect.left + 8) - wr.left;{nl}"
    f"                const LONG maxAx = (m_workRect.right - estCandW - 8) - wr.left;{nl}"
    f"                ax = (minAx <= maxAx) ? std::clamp(ax, minAx, maxAx) : minAx;{nl}"
    f"            }}{nl}"
    f"            if (wr.left + ax < m_workRect.left + 8) {{{nl}"
    f"                ax = (m_workRect.left + 8) - wr.left;{nl}"
    f"            }}{nl}"
    f"            anchorPt = {{ax, ay}};{nl}"
    f"            candPt = {{ax, ay}};{nl}"
    f"            excludeRc = placedBelow{nl}"
    f"                            ? RECT{{std::min(panelLeft, ax), panelTop,{nl}"
    f"                                   std::max(panelRight, ax + estCandW), panelBottom}}{nl}"
    f"                            : RECT{{panelLeft, panelTop, panelRight, panelBottom}};{nl}"
    f"        }}{nl}"
    f"        if (!force &&{nl}"
    f"            anchorPt.x == m_lastImeCaret.x &&{nl}"
    f"            anchorPt.y == m_lastImeCaret.y &&{nl}"
    f"            EqualRect(&excludeRc, &m_lastImeBox) &&{nl}"
    f"            m_imeLineH == m_lastImeLineH) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        m_lastImeCaret = anchorPt;{nl}"
    f"        m_lastImeBox = excludeRc;{nl}"
    f"        m_lastImeLineH = m_imeLineH;{nl}"
    f"        if (HIMC himc = ImmGetContext(hWnd)) {{{nl}"
    f"            COMPOSITIONFORM cf{{}};{nl}"
    f"            cf.dwStyle = CFS_POINT;{nl}"
    f"            cf.ptCurrentPos = anchorPt;{nl}"
    f"            ImmSetCompositionWindow(himc, &cf);{nl}"
    f"            CANDIDATEFORM cand{{}};{nl}"
    f"            cand.dwIndex = 0;{nl}"
    f"            cand.dwStyle = CFS_EXCLUDE;{nl}"
    f"            cand.ptCurrentPos = candPt;{nl}"
    f"            cand.rcArea = excludeRc;{nl}"
    f"            ImmSetCandidateWindow(himc, &cand);{nl}"
    f"            LOGFONTW lf{{}};{nl}"
    f"            lf.lfHeight = -std::max(12, m_imeLineH);{nl}"
    f"            lf.lfCharSet = DEFAULT_CHARSET;{nl}"
    f"            wcscpy_s(lf.lfFaceName, L\"Segoe UI Variable Text\");{nl}"
    f"            ImmSetCompositionFontW(himc, &lf);{nl}"
    f"            ImmReleaseContext(hWnd, himc);{nl}"
    f"        }}{nl}"
    f"        if (GetFocus() == hWnd) {{{nl}"
    f"            const int ch = std::max(12, m_imeLineH);{nl}"
    f"            if (!m_imeCaretCreated || m_imeCaretH != ch) {{{nl}"
    f"                CreateCaret(hWnd, nullptr, 1, ch);{nl}"
    f"                m_imeCaretCreated = true;{nl}"
    f"                m_imeCaretH = ch;{nl}"
    f"            }}{nl}"
    f"            SetCaretPos(anchorPt.x, anchorPt.y);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    void CancelImeComposition(HWND hWnd) {{{nl}"
    f"        m_imeCompStr.clear();{nl}"
    f"        m_imeCompCursor = 0;{nl}"
    f"        m_imeAnchorValid = false;{nl}"
    f"        m_lastImeCaret = {{-1, -1}};{nl}"
    f"        if (hWnd) {{{nl}"
    f"            if (HIMC himc = ImmGetContext(hWnd)) {{{nl}"
    f"                ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);{nl}"
    f"                ImmReleaseContext(hWnd, himc);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        if (m_imeCaretCreated) {{{nl}"
    f"            DestroyCaret();{nl}"
    f"            m_imeCaretCreated = false;{nl}"
    f"            m_imeCaretH = 0;{nl}"
    f"        }}{nl}"
    f"    }}",
    "Panel_ImeMembers"
)

text = replace_exact(
    text,
    f"    m_scrollSpots.clear();{nl}"
    f"    m_scrollBars.clear();{nl}"
    f"    if (contents > 0.01f && clip) {{{nl}"
    f"        target->PushLayer({nl}"
    f"            D2D1::LayerParameters(D2D1::InfiniteRect(), clip,{nl}"
    f"                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                  D2D1::IdentityMatrix(), contents),{nl}"
    f"            nullptr);{nl}"
    f"        const float slid = (m_direction == Direction::Up     ? 1.0f{nl}"
    f"                            : m_direction == Direction::Down ? -1.0f{nl}"
    f"                                                             : 0.0f) *{nl}"
    f"                           (1 - progress) * 10 * m_scale;{nl}"
    f"        target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"            contentLeft, contentTop - scrolled + slid));{nl}"
    f"        Draw(target, brush.get());",
    f"    m_scrollSpots.clear();{nl}"
    f"    m_scrollBars.clear();{nl}"
    f"    m_imeAnchorValid = false;{nl}"
    f"    if (contents > 0.01f && clip) {{{nl}"
    f"        target->PushLayer({nl}"
    f"            D2D1::LayerParameters(D2D1::InfiniteRect(), clip,{nl}"
    f"                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                  D2D1::IdentityMatrix(), contents),{nl}"
    f"            nullptr);{nl}"
    f"        const float slid = (m_direction == Direction::Up     ? 1.0f{nl}"
    f"                            : m_direction == Direction::Down ? -1.0f{nl}"
    f"                                                             : 0.0f) *{nl}"
    f"                           (1 - progress) * 10 * m_scale;{nl}"
    f"        target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"            contentLeft, contentTop - scrolled + slid));{nl}"
    f"        Draw(target, brush.get());",
    "Panel_Render_ResetImeAnchor"
)

text = replace_exact(
    text,
    f"    m_canvas.End(m_hwnd, windowPosition, m_placing ? 0.0f : 1.0f);{nl}"
    f"    if (liquid) {{",
    f"    m_canvas.End(m_hwnd, windowPosition, m_placing ? 0.0f : 1.0f);{nl}"
    f"    if (m_imeAnchorValid && !m_placing) {{{nl}"
    f"        UpdateImePosition(m_hwnd);{nl}"
    f"    }}{nl}"
    f"    if (liquid) {{",
    "Panel_Render_SyncImeAnchor"
)

text = replace_exact(
    text,
    f"        m_scrollSpots.clear();{nl}"
    f"        m_scrollBars.clear();{nl}"
    f"        target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"            (float)m_contentOffset.x, (float)m_contentOffset.y));{nl}"
    f"        // (Clipped under the title bar: a list scrolled up goes under it.){nl}"
    f"        target->PushAxisAlignedClip({nl}"
    f"            {{-(float)m_contentOffset.x, 0,{nl}"
    f"             (float)(client.right - m_contentOffset.x),{nl}"
    f"             (float)(client.bottom - m_contentOffset.y)}},{nl}"
    f"            D2D1_ANTIALIAS_MODE_ALIASED);{nl}"
    f"        Draw(target, brush.get());",
    f"        m_scrollSpots.clear();{nl}"
    f"        m_scrollBars.clear();{nl}"
    f"        m_imeAnchorValid = false;{nl}"
    f"        target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"            (float)m_contentOffset.x, (float)m_contentOffset.y));{nl}"
    f"        // (Clipped under the title bar: a list scrolled up goes under it.){nl}"
    f"        target->PushAxisAlignedClip({nl}"
    f"            {{-(float)m_contentOffset.x, 0,{nl}"
    f"             (float)(client.right - m_contentOffset.x),{nl}"
    f"             (float)(client.bottom - m_contentOffset.y)}},{nl}"
    f"            D2D1_ANTIALIAS_MODE_ALIASED);{nl}"
    f"        Draw(target, brush.get());",
    "Panel_RenderWindowed_ResetImeAnchor"
)

text = replace_exact(
    text,
    f"    const HRESULT hr = target->EndDraw();{nl}"
    f"    // (Lost to the smooth way of making pictures smaller",
    f"    const HRESULT hr = target->EndDraw();{nl}"
    f"    if (m_imeAnchorValid) {{{nl}"
    f"        UpdateImePosition(m_hwnd);{nl}"
    f"    }}{nl}"
    f"    // (Lost to the smooth way of making pictures smaller",
    "Panel_RenderWindowed_SyncImeAnchor"
)

text = replace_exact(
    text,
    f"void Panel::Close() {{{nl}"
    f"    // (A window of its own: hidden at once, kept for the next time.){nl}"
    f"    if (m_windowed) {{{nl}"
    f"        if (m_target > 0) {{{nl}"
    f"            m_target = m_open = m_openX = 0;{nl}"
    f"            OnClose();{nl}"
    f"            ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        if (GetCapture() == m_hwnd) {{{nl}"
    f"            ReleaseCapture();{nl}"
    f"        }}{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (m_target > 0) {{{nl}"
    f"        m_target = 0;{nl}"
    f"        OnClose();",
    f"void Panel::Close() {{{nl}"
    f"    // (A window of its own: hidden at once, kept for the next time.){nl}"
    f"    if (m_windowed) {{{nl}"
    f"        if (m_target > 0) {{{nl}"
    f"            CancelImeComposition(m_hwnd);{nl}"
    f"            m_target = m_open = m_openX = 0;{nl}"
    f"            OnClose();{nl}"
    f"            ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        if (GetCapture() == m_hwnd) {{{nl}"
    f"            ReleaseCapture();{nl}"
    f"        }}{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (m_target > 0) {{{nl}"
    f"        CancelImeComposition(m_hwnd);{nl}"
    f"        m_target = 0;{nl}"
    f"        OnClose();",
    "Panel_Close_CancelIme"
)

text = replace_exact(
    text,
    f"        case WM_CHAR:{nl}"
    f"            g_lastTyped = NowSeconds();{nl}"
    f"            redraw = OnChar((WCHAR)wParam);{nl}"
    f"            break;",
    f"        case WM_SETFOCUS:{nl}"
    f"            if (m_imeAnchorValid) {{{nl}"
    f"                UpdateImePosition(hWnd, true);{nl}"
    f"            }}{nl}"
    f"            return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"{nl}"
    f"        case WM_KILLFOCUS:{nl}"
    f"            m_imeCompStr.clear();{nl}"
    f"            m_imeCompCursor = 0;{nl}"
    f"            if (m_imeCaretCreated) {{{nl}"
    f"                DestroyCaret();{nl}"
    f"                m_imeCaretCreated = false;{nl}"
    f"                m_imeCaretH = 0;{nl}"
    f"            }}{nl}"
    f"            return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"{nl}"
    f"        case WM_IME_SETCONTEXT:{nl}"
    f"            lParam &= ~ISC_SHOWUICOMPOSITIONWINDOW;{nl}"
    f"            UpdateImePosition(hWnd, true);{nl}"
    f"            return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"{nl}"
    f"        case WM_IME_STARTCOMPOSITION:{nl}"
    f"            m_imeCompStr.clear();{nl}"
    f"            m_imeCompCursor = 0;{nl}"
    f"            UpdateImePosition(hWnd, true);{nl}"
    f"            return 0;{nl}"
    f"{nl}"
    f"        case WM_IME_COMPOSITION: {{{nl}"
    f"            UpdateImePosition(hWnd, true);{nl}"
    f"            HIMC himc = ImmGetContext(hWnd);{nl}"
    f"            if (lParam == 0) {{{nl}"
    f"                m_imeCompStr.clear();{nl}"
    f"                m_imeCompCursor = 0;{nl}"
    f"                redraw = true;{nl}"
    f"            }} else if (himc) {{{nl}"
    f"                if (lParam & GCS_RESULTSTR) {{{nl}"
    f"                    m_imeCompStr.clear();{nl}"
    f"                    m_imeCompCursor = 0;{nl}"
    f"                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);{nl}"
    f"                    if (bytes > 0) {{{nl}"
    f"                        std::wstring committed(bytes / sizeof(WCHAR), L'\\0');{nl}"
    f"                        ImmGetCompositionStringW(himc, GCS_RESULTSTR, committed.data(), bytes);{nl}"
    f"                        g_lastTyped = NowSeconds();{nl}"
    f"                        for (WCHAR ch : committed) {{{nl}"
    f"                            if (ch != L'\\0') {{{nl}"
    f"                                OnChar(ch);{nl}"
    f"                            }}{nl}"
    f"                        }}{nl}"
    f"                        redraw = true;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"                if (lParam & GCS_COMPSTR) {{{nl}"
    f"                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);{nl}"
    f"                    if (bytes > 0) {{{nl}"
    f"                        m_imeCompStr.assign(bytes / sizeof(WCHAR), L'\\0');{nl}"
    f"                        ImmGetCompositionStringW(himc, GCS_COMPSTR, m_imeCompStr.data(), bytes);{nl}"
    f"                    }} else {{{nl}"
    f"                        m_imeCompStr.clear();{nl}"
    f"                    }}{nl}"
    f"                    const LONG cur = ImmGetCompositionStringW(himc, GCS_CURSORPOS, nullptr, 0);{nl}"
    f"                    m_imeCompCursor = cur >= 0 ? (size_t)cur : m_imeCompStr.size();{nl}"
    f"                    g_lastTyped = NowSeconds();{nl}"
    f"                    redraw = true;{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"            if (himc) {{{nl}"
    f"                ImmReleaseContext(hWnd, himc);{nl}"
    f"            }}{nl}"
    f"            break;{nl}"
    f"        }}{nl}"
    f"{nl}"
    f"        case WM_IME_ENDCOMPOSITION:{nl}"
    f"            m_imeCompStr.clear();{nl}"
    f"            m_imeCompCursor = 0;{nl}"
    f"            redraw = true;{nl}"
    f"            break;{nl}"
    f"{nl}"
    f"        case WM_IME_NOTIFY:{nl}"
    f"            if (wParam == IMN_OPENCANDIDATE || wParam == IMN_CHANGECANDIDATE ||{nl}"
    f"                wParam == IMN_SETOPENSTATUS || wParam == IMN_SETCONVERSIONMODE) {{{nl}"
    f"                UpdateImePosition(hWnd, true);{nl}"
    f"            }}{nl}"
    f"            return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"{nl}"
    f"        case WM_CHAR:{nl}"
    f"            g_lastTyped = NowSeconds();{nl}"
    f"            redraw = OnChar((WCHAR)wParam);{nl}"
    f"            break;",
    "Panel_HandleMessage_IME"
)

# --- Performance & Flash Fixes for v4.0.0 ---
# 1A. Share CompositionEffectBrush on singleton GlassComposition (fixes +22 AMD threads/panel burst)
text = replace_exact(
    text,
    f"struct GlassComposition {{{nl}"
    f"    winrt::Windows::System::DispatcherQueueController queue{{nullptr}};{nl}"
    f"    winrt::Windows::UI::Composition::Compositor compositor{{nullptr}};{nl}"
    f"    winrt::Windows::UI::Composition::CompositionBackdropBrush backdrop{{nullptr}};{nl}"
    f"    winrt::com_ptr<ID2D1Factory> factory;{nl}"
    f"}};",
    f"struct GlassComposition {{{nl}"
    f"    winrt::Windows::System::DispatcherQueueController queue{{nullptr}};{nl}"
    f"    winrt::Windows::UI::Composition::Compositor compositor{{nullptr}};{nl}"
    f"    winrt::Windows::UI::Composition::CompositionBackdropBrush backdrop{{nullptr}};{nl}"
    f"    winrt::Windows::UI::Composition::CompositionEffectBrush effect{{nullptr}};{nl}"
    f"    float effectBlur = -1;{nl}"
    f"    bool effectTranslucent = false;{nl}"
    f"    bool effectLight = false;{nl}"
    f"    bool effectFailed = false;{nl}"
    f"    winrt::com_ptr<ID2D1Factory> factory;{nl}"
    f"}};",
    "GlassComposition_SharedEffect_Struct"
)

text = replace_exact(
    text,
    f"    if ((blur <= 0 && !translucent && !light) || m_effectFailed) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    try {{{nl}"
    f"        if (!m_effect || m_effectTranslucent != translucent ||{nl}"
    f"            m_effectLight != light) {{",
    f"    if ((blur <= 0 && !translucent && !light) || parts.effectFailed) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    try {{{nl}"
    f"        if (!parts.effect || parts.effectTranslucent != translucent ||{nl}"
    f"            parts.effectLight != light) {{",
    "GlassComposition_SharedEffect_Check"
)

text = replace_exact(
    text,
    f"            m_effect = factory.CreateBrush();{nl}"
    f"            m_effect.SetSourceParameter(L\"backdrop\", parts.backdrop);{nl}"
    f"            m_effectTranslucent = translucent;{nl}"
    f"            m_effectLight = light;{nl}"
    f"            m_effectBlur = -1;{nl}"
    f"        }}{nl}"
    f"        if (blur != m_effectBlur) {{{nl}"
    f"            m_effect.Properties().InsertScalar(L\"Blur.BlurAmount\", blur);{nl}"
    f"            m_effectBlur = blur;{nl}"
    f"        }}{nl}"
    f"        return m_effect;{nl}"
    f"    }} catch (winrt::hresult_error const& e) {{{nl}"
    f"        IslandLog(L\"Liquid Glass: the blur's effect failed: %08X\",{nl}"
    f"               (unsigned)e.code());{nl}"
    f"        m_effect = nullptr;{nl}"
    f"        m_effectFailed = true;{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}",
    f"            parts.effect = factory.CreateBrush();{nl}"
    f"            parts.effect.SetSourceParameter(L\"backdrop\", parts.backdrop);{nl}"
    f"            parts.effectTranslucent = translucent;{nl}"
    f"            parts.effectLight = light;{nl}"
    f"            parts.effectBlur = -1;{nl}"
    f"        }}{nl}"
    f"        if (blur != parts.effectBlur) {{{nl}"
    f"            parts.effect.Properties().InsertScalar(L\"Blur.BlurAmount\", blur);{nl}"
    f"            parts.effectBlur = blur;{nl}"
    f"        }}{nl}"
    f"        return parts.effect;{nl}"
    f"    }} catch (winrt::hresult_error const& e) {{{nl}"
    f"        IslandLog(L\"Liquid Glass: the blur's effect failed: %08X\",{nl}"
    f"               (unsigned)e.code());{nl}"
    f"        parts.effect = nullptr;{nl}"
    f"        parts.effectFailed = true;{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}",
    "GlassComposition_SharedEffect_Body"
)

# 1B. Zero-allocation geometry/clip caching + single container clip + unchanged fast-path
text = replace_exact(
    text,
    f"        // The blur it shows (see Backdrop).{nl}"
    f"        winrt::Windows::UI::Composition::CompositionBrush backdropBrush{{{nl}"
    f"            nullptr}};{nl}"
    f"        GlassShape made;{nl}"
    f"        bool hasShape = false;",
    f"        // Cached clip/geometry objects (zero COM allocations per spring frame).{nl}"
    f"        winrt::Windows::UI::Composition::ContainerVisual bodyContainer{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry fillGeom{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry edgeGeom{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry bandGeom{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::CompositionGeometricClip fillClip{{nullptr}};{nl}"
    f"        bool fillIsPath = false;{nl}"
    f"        // The blur it shows (see Backdrop).{nl}"
    f"        winrt::Windows::UI::Composition::CompositionBrush backdropBrush{{{nl}"
    f"            nullptr}};{nl}"
    f"        GlassShape made;{nl}"
    f"        bool hasShape = false;",
    "GlassLayer_CachedFields"
)

text = replace_exact(
    text,
    f"    // (Made again when the light is turned on or off; never on the plain{nl}"
    f"    // frosted glass.){nl}"
    f"    if (m_light != (g_settings.islandGlassLight && !plain)) {{{nl}"
    f"        ResetLook();{nl}"
    f"        m_light = g_settings.islandGlassLight && !plain;{nl}"
    f"    }}{nl}"
    f"    if (m_light) {{{nl}"
    f"        if (const UINT dpi = GetDpiForWindow(owner)) {{{nl}"
    f"            m_scale = dpi / 96.0f;{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    m_owner = owner;{nl}"
    f"    const bool moved = !m_visible || position.x != m_position.x ||{nl}"
    f"                       position.y != m_position.y || size.cx != m_size.cx ||{nl}"
    f"                       size.cy != m_size.cy;{nl}"
    f"    m_position = position;{nl}"
    f"    m_size = size;",
    f"    const bool wantLight = g_settings.islandGlassLight && !plain;{nl}"
    f"    const bool moved = !m_visible || position.x != m_position.x ||{nl}"
    f"                       position.y != m_position.y || size.cx != m_size.cx ||{nl}"
    f"                       size.cy != m_size.cy;{nl}"
    f"    if (m_visible && m_generation == g_glassGeneration && !moved &&{nl}"
    f"        m_light == wantLight && m_blurred.size() == shapes.size()) {{{nl}"
    f"        const auto backdrop = Backdrop(*parts);{nl}"
    f"        bool sameAll = true;{nl}"
    f"        for (size_t i = 0; i < shapes.size(); i++) {{{nl}"
    f"            if (!m_blurred[i].hasShape ||{nl}"
    f"                !SameGlassShape(shapes[i], m_blurred[i].made) ||{nl}"
    f"                m_blurred[i].backdropBrush != backdrop) {{{nl}"
    f"                sameAll = false;{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        if (sameAll) {{{nl}"
    f"            if (GetWindow(owner, GW_HWNDNEXT) != m_hwnd) {{{nl}"
    f"                Place(owner, position, size, false);{nl}"
    f"            }}{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    // (Made again when the light is turned on or off; never on the plain{nl}"
    f"    // frosted glass.){nl}"
    f"    if (m_light != wantLight) {{{nl}"
    f"        ResetLook();{nl}"
    f"        m_light = wantLight;{nl}"
    f"    }}{nl}"
    f"    if (m_light) {{{nl}"
    f"        if (const UINT dpi = GetDpiForWindow(owner)) {{{nl}"
    f"            m_scale = dpi / 96.0f;{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    m_owner = owner;{nl}"
    f"    m_position = position;{nl}"
    f"    m_size = size;",
    "GlassLayer_ShowBlurred_FastPath"
)

text = replace_exact(
    text,
    f"        v.container = compositor.CreateContainerVisual();{nl}"
    f"        v.backdrop = compositor.CreateSpriteVisual();",
    f"        v.container = compositor.CreateContainerVisual();{nl}"
    f"        v.bodyContainer = compositor.CreateContainerVisual();{nl}"
    f"        v.backdrop = compositor.CreateSpriteVisual();",
    "GlassLayer_CreateBodyContainer"
)

text = replace_exact(
    text,
    f"        std::vector<Composition::Visual> visuals{{{nl}"
    f"            v.backdrop.as<Composition::Visual>(),{nl}"
    f"            v.tint.as<Composition::Visual>(),{nl}"
    f"            v.sheen.as<Composition::Visual>()}};{nl}"
    f"        if (m_light) {{{nl}"
    f"            // Light bouncing back along the bottom, a little cool.{nl}"
    f"            v.bounceBrush = compositor.CreateLinearGradientBrush();{nl}"
    f"            v.bounceBrush.MappingMode({nl}"
    f"                Composition::CompositionMappingMode::Absolute);{nl}"
    f"            addStop(v.bounceBrush, 0, 0, 217, 224, 255);{nl}"
    f"            addStop(v.bounceBrush, 1, 0x17, 217, 224, 255);{nl}"
    f"            v.bounce = compositor.CreateSpriteVisual();{nl}"
    f"            v.bounce.Brush(v.bounceBrush);{nl}"
    f"            // The glass's thickness: a faint bright band inside its edge.{nl}"
    f"            v.bandShape = compositor.CreateSpriteShape();{nl}"
    f"            v.bandShape.StrokeBrush(compositor.CreateColorBrush({nl}"
    f"                winrt::Windows::UI::Color{{0x17, 255, 255, 255}}));{nl}"
    f"            v.band = compositor.CreateShapeVisual();{nl}"
    f"            v.band.Shapes().Append(v.bandShape);{nl}"
    f"            // The soft edge of small glass (the island's, a chip's): light{nl}"
    f"            // at the top and bottom, darker in between.{nl}"
    f"            struct SoftStop {{{nl}"
    f"                float offset;{nl}"
    f"                int alpha;{nl}"
    f"                int gray;{nl}"
    f"            }};{nl}"
    f"            static constexpr SoftStop kSoft[] = {{{nl}"
    f"                {{0.0f, 0x70, 212}}, {{0.1f, 0x4F, 64}},  {{0.25f, 0x61, 64}},{nl}"
    f"                {{0.5f, 0x70, 33}},  {{0.75f, 0x8F, 64}}, {{0.9f, 0x8F, 64}},{nl}"
    f"                {{1.0f, 0x70, 194}}}};{nl}"
    f"            v.softRimBrush = compositor.CreateLinearGradientBrush();{nl}"
    f"            v.softRimBrush.MappingMode({nl}"
    f"                Composition::CompositionMappingMode::Absolute);{nl}"
    f"            for (const SoftStop& stop : kSoft) {{{nl}"
    f"                addStop(v.softRimBrush, stop.offset, stop.alpha, stop.gray,{nl}"
    f"                        stop.gray, stop.gray);{nl}"
    f"            }}{nl}"
    f"            visuals.push_back(v.bounce.as<Composition::Visual>());{nl}"
    f"            visuals.push_back(v.band.as<Composition::Visual>());{nl}"
    f"        }}{nl}"
    f"        visuals.push_back(v.rim.as<Composition::Visual>());{nl}"
    f"        for (const Composition::Visual& visual : visuals) {{{nl}"
    f"            v.container.Children().InsertAtTop(visual);{nl}"
    f"        }}{nl}"
    f"        m_root.Children().InsertAtTop(v.container);{nl}"
    f"    }}{nl}"
    f"    for (const Composition::SpriteVisual& sprite :{nl}"
    f"         {{v.backdrop, v.tint, v.sheen}}) {{{nl}"
    f"        sprite.Size(whole);{nl}"
    f"    }}",
    f"        v.bodyContainer.Children().InsertAtTop(v.backdrop);{nl}"
    f"        v.bodyContainer.Children().InsertAtTop(v.tint);{nl}"
    f"        v.bodyContainer.Children().InsertAtTop(v.sheen);{nl}"
    f"        v.container.Children().InsertAtTop(v.bodyContainer);{nl}"
    f"        if (m_light) {{{nl}"
    f"            // Light bouncing back along the bottom, a little cool.{nl}"
    f"            v.bounceBrush = compositor.CreateLinearGradientBrush();{nl}"
    f"            v.bounceBrush.MappingMode({nl}"
    f"                Composition::CompositionMappingMode::Absolute);{nl}"
    f"            addStop(v.bounceBrush, 0, 0, 217, 224, 255);{nl}"
    f"            addStop(v.bounceBrush, 1, 0x17, 217, 224, 255);{nl}"
    f"            v.bounce = compositor.CreateSpriteVisual();{nl}"
    f"            v.bounce.Brush(v.bounceBrush);{nl}"
    f"            v.bodyContainer.Children().InsertAtTop(v.bounce);{nl}"
    f"            // The glass's thickness: a faint bright band inside its edge.{nl}"
    f"            v.bandShape = compositor.CreateSpriteShape();{nl}"
    f"            v.bandShape.StrokeBrush(compositor.CreateColorBrush({nl}"
    f"                winrt::Windows::UI::Color{{0x17, 255, 255, 255}}));{nl}"
    f"            v.band = compositor.CreateShapeVisual();{nl}"
    f"            v.band.Shapes().Append(v.bandShape);{nl}"
    f"            // The soft edge of small glass (the island's, a chip's): light{nl}"
    f"            // at the top and bottom, darker in between.{nl}"
    f"            struct SoftStop {{{nl}"
    f"                float offset;{nl}"
    f"                int alpha;{nl}"
    f"                int gray;{nl}"
    f"            }};{nl}"
    f"            static constexpr SoftStop kSoft[] = {{{nl}"
    f"                {{0.0f, 0x70, 212}}, {{0.1f, 0x4F, 64}},  {{0.25f, 0x61, 64}},{nl}"
    f"                {{0.5f, 0x70, 33}},  {{0.75f, 0x8F, 64}}, {{0.9f, 0x8F, 64}},{nl}"
    f"                {{1.0f, 0x70, 194}}}};{nl}"
    f"            v.softRimBrush = compositor.CreateLinearGradientBrush();{nl}"
    f"            v.softRimBrush.MappingMode({nl}"
    f"                Composition::CompositionMappingMode::Absolute);{nl}"
    f"            for (const SoftStop& stop : kSoft) {{{nl}"
    f"                addStop(v.softRimBrush, stop.offset, stop.alpha, stop.gray,{nl}"
    f"                        stop.gray, stop.gray);{nl}"
    f"            }}{nl}"
    f"            v.container.Children().InsertAtTop(v.band);{nl}"
    f"        }}{nl}"
    f"        v.container.Children().InsertAtTop(v.rim);{nl}"
    f"        m_root.Children().InsertAtTop(v.container);{nl}"
    f"    }}{nl}"
    f"    v.bodyContainer.Size(whole);{nl}"
    f"    for (const Composition::SpriteVisual& sprite :{nl}"
    f"         {{v.backdrop, v.tint, v.sheen}}) {{{nl}"
    f"        sprite.Size(whole);{nl}"
    f"    }}",
    "GlassLayer_SingleClipContainer"
)

text = replace_exact(
    text,
    f"    // Its place changed: cut again.{nl}"
    f"    const D2D1_RECT_F& rect = shape.rect;{nl}"
    f"    Composition::CompositionGeometry fill{{nullptr}};{nl}"
    f"    Composition::CompositionGeometry edge{{nullptr}};{nl}"
    f"    if (shape.shoulder >= 0) {{{nl}"
    f"        const auto body ={nl}"
    f"            NotchGeometry(parts.factory.get(), rect, shape.radius,{nl}"
    f"                          shape.shoulder, shape.edgeLeft, shape.edgeRight, true);{nl}"
    f"        const auto outline = NotchGeometry(parts.factory.get(), rect,{nl}"
    f"                                           shape.radius, shape.shoulder,{nl}"
    f"                                           shape.edgeLeft, shape.edgeRight,{nl}"
    f"                                           false);{nl}"
    f"        if (!body || !outline) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        fill = compositor.CreatePathGeometry({nl}"
    f"            Composition::CompositionPath(winrt::make<GlassPath>(body.get())));{nl}"
    f"        edge = compositor.CreatePathGeometry({nl}"
    f"            Composition::CompositionPath(winrt::make<GlassPath>(outline.get())));{nl}"
    f"    }} else {{{nl}"
    f"        auto rounded = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"        rounded.Offset({{rect.left, rect.top}});{nl}"
    f"        rounded.Size({{std::max(0.0f, rect.right - rect.left),{nl}"
    f"                      std::max(0.0f, rect.bottom - rect.top)}});{nl}"
    f"        const float radius = std::max(0.0f, shape.radius);{nl}"
    f"        rounded.CornerRadius({{radius, radius}});{nl}"
    f"        fill = rounded;{nl}"
    f"        const float inset = std::max(0.0f, shape.radius - 0.5f);{nl}"
    f"        auto line = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"        line.Offset({{rect.left + 0.5f, rect.top + 0.5f}});{nl}"
    f"        line.Size({{std::max(0.0f, rect.right - rect.left - 1),{nl}"
    f"                   std::max(0.0f, rect.bottom - rect.top - 1)}});{nl}"
    f"        line.CornerRadius({{inset, inset}});{nl}"
    f"        edge = line;{nl}"
    f"    }}{nl}"
    f"    for (const Composition::SpriteVisual& sprite :{nl}"
    f"         {{v.backdrop, v.tint, v.sheen}}) {{{nl}"
    f"        sprite.Clip(compositor.CreateGeometricClip(fill));{nl}"
    f"    }}{nl}"
    f"    v.rimShape.Geometry(edge);{nl}"
    f"    if (m_light) {{{nl}"
    f"        const float s = m_scale;{nl}"
    f"        const float width = rect.right - rect.left;{nl}"
    f"        const float height = rect.bottom - rect.top;{nl}"
    f"        v.bounce.Clip(compositor.CreateGeometricClip(fill));",
    f"    // Its place changed: update cached geometries in-place (rounded rect) or rebuild notch path.{nl}"
    f"    const D2D1_RECT_F& rect = shape.rect;{nl}"
    f"    if (shape.shoulder >= 0) {{{nl}"
    f"        const auto body ={nl}"
    f"            NotchGeometry(parts.factory.get(), rect, shape.radius,{nl}"
    f"                          shape.shoulder, shape.edgeLeft, shape.edgeRight, true);{nl}"
    f"        const auto outline = NotchGeometry(parts.factory.get(), rect,{nl}"
    f"                                           shape.radius, shape.shoulder,{nl}"
    f"                                           shape.edgeLeft, shape.edgeRight,{nl}"
    f"                                           false);{nl}"
    f"        if (!body || !outline) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        auto fill = compositor.CreatePathGeometry({nl}"
    f"            Composition::CompositionPath(winrt::make<GlassPath>(body.get())));{nl}"
    f"        auto edge = compositor.CreatePathGeometry({nl}"
    f"            Composition::CompositionPath(winrt::make<GlassPath>(outline.get())));{nl}"
    f"        v.bodyContainer.Clip(compositor.CreateGeometricClip(fill));{nl}"
    f"        v.rimShape.Geometry(edge);{nl}"
    f"        v.fillIsPath = true;{nl}"
    f"    }} else {{{nl}"
    f"        if (!v.fillGeom || !v.edgeGeom || !v.fillClip || v.fillIsPath) {{{nl}"
    f"            v.fillGeom = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"            v.edgeGeom = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"            v.fillClip = compositor.CreateGeometricClip(v.fillGeom);{nl}"
    f"            v.bodyContainer.Clip(v.fillClip);{nl}"
    f"            v.rimShape.Geometry(v.edgeGeom);{nl}"
    f"            v.fillIsPath = false;{nl}"
    f"        }}{nl}"
    f"        const float radius = std::max(0.0f, shape.radius);{nl}"
    f"        v.fillGeom.Offset({{rect.left, rect.top}});{nl}"
    f"        v.fillGeom.Size({{std::max(0.0f, rect.right - rect.left),{nl}"
    f"                         std::max(0.0f, rect.bottom - rect.top)}});{nl}"
    f"        v.fillGeom.CornerRadius({{radius, radius}});{nl}"
    f"        const float inset = std::max(0.0f, shape.radius - 0.5f);{nl}"
    f"        v.edgeGeom.Offset({{rect.left + 0.5f, rect.top + 0.5f}});{nl}"
    f"        v.edgeGeom.Size({{std::max(0.0f, rect.right - rect.left - 1),{nl}"
    f"                         std::max(0.0f, rect.bottom - rect.top - 1)}});{nl}"
    f"        v.edgeGeom.CornerRadius({{inset, inset}});{nl}"
    f"    }}{nl}"
    f"    if (m_light) {{{nl}"
    f"        const float s = m_scale;{nl}"
    f"        const float width = rect.right - rect.left;{nl}"
    f"        const float height = rect.bottom - rect.top;",
    "GlassLayer_ReuseGeometryAndSingleClip"
)

text = replace_exact(
    text,
    f"                auto line = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"                line.Offset({{rect.left + in, rect.top + in}});{nl}"
    f"                line.Size({{width - in * 2, height - in * 2}});{nl}"
    f"                const float r = std::max(0.0f, shape.radius - in);{nl}"
    f"                line.CornerRadius({{r, r}});{nl}"
    f"                v.bandShape.Geometry(line);{nl}"
    f"                v.bandShape.StrokeThickness(bandWidth);",
    f"                if (!v.bandGeom) {{{nl}"
    f"                    v.bandGeom = compositor.CreateRoundedRectangleGeometry();{nl}"
    f"                    v.bandShape.Geometry(v.bandGeom);{nl}"
    f"                }}{nl}"
    f"                v.bandGeom.Offset({{rect.left + in, rect.top + in}});{nl}"
    f"                v.bandGeom.Size({{width - in * 2, height - in * 2}});{nl}"
    f"                const float r = std::max(0.0f, shape.radius - in);{nl}"
    f"                v.bandGeom.CornerRadius({{r, r}});{nl}"
    f"                v.bandShape.StrokeThickness(bandWidth);",
    "GlassLayer_ReuseBandGeom"
)

# 1C + 1D. Lazy Panel::m_canvas + Fix Panel Frame-1 Solid-Black-to-Glass Flash
text = replace_exact(
    text,
    f"bool Panel::Create(ID2D1Factory* factory, IDWriteFactory* dwrite) {{{nl}"
    f"    m_dwrite = dwrite;{nl}"
    f"    // Takes the focus when open, so clicking anywhere else closes it.{nl}"
    f"    m_hwnd = CreateWindowEx(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,{nl}"
    f"                            kPanelClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr,{nl}"
    f"                            nullptr, g_module, nullptr);{nl}"
    f"    if (!m_hwnd) {{{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    SetWindowLongPtr(m_hwnd, GWLP_USERDATA, (LONG_PTR)this);{nl}"
    f"    m_owner = g_island;{nl}"
    f"    return m_canvas.Create(factory);{nl}"
    f"}}",
    f"bool Panel::Create(ID2D1Factory* factory, IDWriteFactory* dwrite) {{{nl}"
    f"    m_factory = factory;{nl}"
    f"    m_dwrite = dwrite;{nl}"
    f"    // Takes the focus when open, so clicking anywhere else closes it.{nl}"
    f"    m_hwnd = CreateWindowEx(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,{nl}"
    f"                            kPanelClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr,{nl}"
    f"                            nullptr, g_module, nullptr);{nl}"
    f"    if (!m_hwnd) {{{nl}"
    f"        return false;{nl}"
    f"    }}{nl}"
    f"    SetWindowLongPtr(m_hwnd, GWLP_USERDATA, (LONG_PTR)this);{nl}"
    f"    m_owner = g_island;{nl}"
    f"    // Lazy ID2D1DCRenderTarget creation in EnsureCanvas() saves 50+ GPU targets at startup.{nl}"
    f"    return true;{nl}"
    f"}}",
    "Panel_LazyCanvas_Create"
)

text = replace_exact(
    text,
    f"    void RenderWindowed();{nl}",
    f"    bool EnsureCanvas() {{ return m_canvas.target != nullptr || (m_factory && m_canvas.Create(m_factory)); }}{nl}"
    f"    void RenderWindowed();{nl}",
    "Panel_LazyCanvas_Helper"
)

text = replace_exact(
    text,
    f"    // (At the scale it opens at: maybe less than the island's.){nl}"
    f"    Prepare(m_scale);{nl}"
    f"    OnOpen();",
    f"    if (!EnsureCanvas()) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    // (At the scale it opens at: maybe less than the island's.){nl}"
    f"    Prepare(m_scale);{nl}"
    f"    OnOpen();",
    "Panel_LazyCanvas_Open"
)

text = replace_exact(
    text,
    f"    if (!g_panelOpenQuiet) {{{nl}"
    f"        SetForegroundWindow(m_hwnd);{nl}"
    f"    }}{nl}"
    f"    if (m_underIsland) {{{nl}"
    f"        SetWindowPos(m_hwnd, ZOrderPlace(), 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"        m_placing = false;{nl}"
    f"        Render();{nl}"
    f"    }}",
    f"    if (!g_panelOpenQuiet) {{{nl}"
    f"        SetForegroundWindow(m_hwnd);{nl}"
    f"    }}{nl}"
    f"    if (m_underIsland) {{{nl}"
    f"        SetWindowPos(m_hwnd, ZOrderPlace(), 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);{nl}"
    f"        m_placing = false;{nl}"
    f"        Render();{nl}"
    f"    }} else {{{nl}"
    f"        m_liquid.FollowOwner();{nl}"
    f"    }}",
    "Panel_NoOpenFlash_FollowOwner"
)

text = replace_exact(
    text,
    f"    m_scale = scale;{nl}"
    f"    Prepare(scale);{nl}"
    f"    if (!m_canvas.Begin(m_size)) {{{nl}"
    f"        return;{nl}"
    f"    }}",
    f"    m_scale = scale;{nl}"
    f"    if (!EnsureCanvas()) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    Prepare(scale);{nl}"
    f"    if (!m_canvas.Begin(m_size)) {{{nl}"
    f"        return;{nl}"
    f"    }}",
    "Panel_LazyCanvas_WarmUp"
)

text = replace_exact(
    text,
    f"    if (!m_canvas.Begin(windowSize)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"{nl}"
    f"    auto local = [&](const D2D1_RECT_F& r) {{{nl}"
    f"        return D2D1_RECT_F{{r.left - windowPosition.x, r.top - windowPosition.y,{nl}"
    f"                           r.right - windowPosition.x,{nl}"
    f"                           r.bottom - windowPosition.y}};{nl}"
    f"    }};{nl}"
    f"    const D2D1_RECT_F from = local(m_source);{nl}"
    f"    const D2D1_RECT_F to = local(panel);{nl}"
    f"{nl}"
    f"    const float tx = (float)std::clamp(m_openX, -0.05, 1.08);{nl}"
    f"    const float ty = (float)std::clamp(m_open, -0.05, 1.08);{nl}"
    f"    auto lerp = [](float a, float b, float t) {{ return a + (b - a) * t; }};{nl}"
    f"    const D2D1_RECT_F shape{{lerp(from.left, to.left, tx),{nl}"
    f"                            lerp(from.top, to.top, ty),{nl}"
    f"                            lerp(from.right, to.right, tx),{nl}"
    f"                            lerp(from.bottom, to.bottom, ty)}};{nl}"
    f"    // How far down it has stretched, which leads the contents.{nl}"
    f"    const float progress = std::clamp(ty, 0.0f, 1.0f);{nl}"
    f"    const float fromRadius = (from.bottom - from.top) / 2 * PanelCornerShare();{nl}"
    f"    const float toRadius ={nl}"
    f"        (m_fromPill ? kIslandPanelRadius : kPanelRadius) * m_scale *{nl}"
    f"        PanelCornerShare();{nl}"
    f"    const float radius = std::clamp({nl}"
    f"        fromRadius + (toRadius - fromRadius) * progress, 0.0f,{nl}"
    f"        std::max(0.0f, std::min(shape.right - shape.left,{nl}"
    f"                                shape.bottom - shape.top) /{nl}"
    f"                           2));{nl}"
    f"{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    // Over the Liquid Glass (once it shows), only taking the mouse: the{nl}"
    f"    // glass has the color and the bright edge.{nl}"
    f"    // (Or over the frosted glass, islandPanelFrosted: the same layer.){nl}"
    f"    const bool liquid = LiquidGlassOn() || PanelFrostedOn();{nl}"
    f"    const bool overLiquid = liquid && m_liquid.Shown();",
    f"    auto local = [&](const D2D1_RECT_F& r) {{{nl}"
    f"        return D2D1_RECT_F{{r.left - windowPosition.x, r.top - windowPosition.y,{nl}"
    f"                           r.right - windowPosition.x,{nl}"
    f"                           r.bottom - windowPosition.y}};{nl}"
    f"    }};{nl}"
    f"    const D2D1_RECT_F from = local(m_source);{nl}"
    f"    const D2D1_RECT_F to = local(panel);{nl}"
    f"{nl}"
    f"    const float tx = (float)std::clamp(m_openX, -0.05, 1.08);{nl}"
    f"    const float ty = (float)std::clamp(m_open, -0.05, 1.08);{nl}"
    f"    auto lerp = [](float a, float b, float t) {{ return a + (b - a) * t; }};{nl}"
    f"    const D2D1_RECT_F shape{{lerp(from.left, to.left, tx),{nl}"
    f"                            lerp(from.top, to.top, ty),{nl}"
    f"                            lerp(from.right, to.right, tx),{nl}"
    f"                            lerp(from.bottom, to.bottom, ty)}};{nl}"
    f"    // How far down it has stretched, which leads the contents.{nl}"
    f"    const float progress = std::clamp(ty, 0.0f, 1.0f);{nl}"
    f"    const float fromRadius = (from.bottom - from.top) / 2 * PanelCornerShare();{nl}"
    f"    const float toRadius ={nl}"
    f"        (m_fromPill ? kIslandPanelRadius : kPanelRadius) * m_scale *{nl}"
    f"        PanelCornerShare();{nl}"
    f"    const float radius = std::clamp({nl}"
    f"        fromRadius + (toRadius - fromRadius) * progress, 0.0f,{nl}"
    f"        std::max(0.0f, std::min(shape.right - shape.left,{nl}"
    f"                                shape.bottom - shape.top) /{nl}"
    f"                           2));{nl}"
    f"{nl}"
    f"    // Sync glass layer BEFORE painting so Frame 1 never flashes solid opaque Bg(1),{nl}"
    f"    // and clip/fade it outside the Island pill so two translucent glass layers never double-stack.{nl}"
    f"    D2D1_RECT_F glassRect = shape;{nl}"
    f"    if (m_underIsland) {{{nl}"
    f"        if (m_direction == Direction::Down) glassRect.top = std::max(shape.top, from.bottom);{nl}"
    f"        else if (m_direction == Direction::Up) glassRect.bottom = std::min(shape.bottom, from.top);{nl}"
    f"        else if (m_direction == Direction::Right) glassRect.left = std::max(shape.left, from.right);{nl}"
    f"        else if (m_direction == Direction::Left) glassRect.right = std::min(shape.right, from.left);{nl}"
    f"    }}{nl}"
    f"    const float glassW = std::max(0.0f, glassRect.right - glassRect.left);{nl}"
    f"    const float glassH = std::max(0.0f, glassRect.bottom - glassRect.top);{nl}"
    f"    float glassAlpha = 1.0f;{nl}"
    f"    if (m_underIsland) {{{nl}"
    f"        const float emerged = sideways ? glassW : glassH;{nl}"
    f"        const float tFade = std::clamp(emerged / std::max(1.0f, 22.0f * m_scale), 0.0f, 1.0f);{nl}"
    f"        glassAlpha = (glassW > 0.5f && glassH > 0.5f) ? (tFade * tFade * (3.0f - 2.0f * tFade)) : 0.0f;{nl}"
    f"    }} else {{{nl}"
    f"        const float tFade = std::clamp(progress / 0.18f, 0.0f, 1.0f);{nl}"
    f"        glassAlpha = tFade * tFade * (3.0f - 2.0f * tFade);{nl}"
    f"    }}{nl}"
    f"    const bool liquid = LiquidGlassOn() || PanelFrostedOn();{nl}"
    f"    if (liquid) {{{nl}"
    f"        GlassShape glass;{nl}"
    f"        if (glassAlpha > 0.001f) {{{nl}"
    f"            glass.rect = glassRect;{nl}"
    f"            glass.radius = std::min(radius, std::max(0.0f, std::min(glassW, glassH) * 0.5f));{nl}"
    f"            glass.opacity = m_placing ? 0.0f : glassAlpha;{nl}"
    f"        }} else {{{nl}"
    f"            glass.rect = shape;{nl}"
    f"            glass.radius = radius;{nl}"
    f"            glass.opacity = 0.0f;{nl}"
    f"        }}{nl}"
    f"        const bool frosted = !LiquidGlassOn();{nl}"
    f"        glass.tint = frosted ? Bg(kPanelFrostedTint){nl}"
    f"                             : Bg(GlassTint(LiquidPanelTint()));{nl}"
    f"        m_liquid.plain = frosted;{nl}"
    f"        m_liquid.Show(m_hwnd, windowPosition, windowSize, {{glass}});{nl}"
    f"    }} else {{{nl}"
    f"        m_liquid.Hide();{nl}"
    f"    }}{nl}"
    f"{nl}"
    f"    if (!EnsureCanvas() || !m_canvas.Begin(windowSize)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    const bool overLiquid = liquid && m_liquid.Shown();",
    "Panel_NoOpenFlash_SyncGlassFirst"
)

text = replace_exact(
    text,
    f"    brush.copy_from(m_canvas.SolidBrush({nl}"
    f"        overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"    target->FillRoundedRectangle({{shape, radius, radius}}, brush.get());",
    f"    brush.copy_from(m_canvas.SolidBrush({nl}"
    f"        overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"    if (!overLiquid) {{{nl}"
    f"        target->FillRoundedRectangle({{shape, radius, radius}}, brush.get());{nl}"
    f"    }} else if (glassAlpha > 0.001f) {{{nl}"
    f"        const float hr = std::min(radius, std::max(0.0f, std::min(glassW, glassH) * 0.5f));{nl}"
    f"        target->FillRoundedRectangle({{glassRect, hr, hr}}, brush.get());{nl}"
    f"    }}",
    "Panel_NoOpenFlash_HitFillOutsidePill"
)

text = replace_exact(
    text,
    f"    m_canvas.End(m_hwnd, windowPosition, m_placing ? 0.0f : 1.0f);{nl}"
    f"    if (m_imeAnchorValid && !m_placing) {{{nl}"
    f"        UpdateImePosition(m_hwnd);{nl}"
    f"    }}{nl}"
    f"    if (liquid) {{{nl}"
    f"        GlassShape glass;{nl}"
    f"        glass.rect = shape;{nl}"
    f"        glass.radius = radius;{nl}"
    f"        const bool frosted = !LiquidGlassOn();{nl}"
    f"        glass.tint = frosted ? Bg(kPanelFrostedTint){nl}"
    f"                             : Bg(GlassTint(LiquidPanelTint()));{nl}"
    f"        glass.opacity = m_placing ? 0.0f : 1.0f;{nl}"
    f"        m_liquid.plain = frosted;{nl}"
    f"        m_liquid.Show(m_hwnd, windowPosition, windowSize, {{glass}});{nl}"
    f"        // (Gone: drawn again with its own background, as the island.){nl}"
    f"        if (overLiquid && !m_liquid.Shown()) {{{nl}"
    f"            Render();{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"    }} else {{{nl}"
    f"        m_liquid.Hide();{nl}"
    f"    }}",
    f"    m_canvas.End(m_hwnd, windowPosition, m_placing ? 0.0f : 1.0f);{nl}"
    f"    if (m_imeAnchorValid && !m_placing) {{{nl}"
    f"        UpdateImePosition(m_hwnd);{nl}"
    f"    }}",
    "Panel_NoOpenFlash_DropSecondGlassShow"
)

# 1E. Skip redrawing offscreen (m_away) islands & cap ambient-only marquee/visualizer FPS to 30-45 Hz
text = replace_exact(
    text,
    f"    double EffectiveFrameRate() const {{{nl}"
    f"        return WhShim_GetMonitorEffectiveHz(CurrentMonitor());{nl}"
    f"    }}",
    f"    double EffectiveFrameRate() const {{{nl}"
    f"        const double hz = WhShim_GetMonitorEffectiveHz(CurrentMonitor());{nl}"
    f"        if (m_ambientOnly) {{{nl}"
    f"            const double cap = (m_vizRunning && !m_mediaMarquee && !m_bannerMarquee) ? 30.0 : 45.0;{nl}"
    f"            return std::min(hz, cap);{nl}"
    f"        }}{nl}"
    f"        return hz;{nl}"
    f"    }}",
    "Island_EffectiveFrameRate_AmbientCap"
)

text = replace_exact(
    text,
    f"    bool m_animating = false;",
    f"    bool m_animating = false;{nl}"
    f"    bool m_ambientOnly = false;{nl}"
    f"    bool m_drawnAway = false;",
    "Island_AmbientAndAwayFlags"
)

text = replace_exact(
    text,
    f"void Island::StartAnimating() {{{nl}"
    f"    if (!m_animating) {{{nl}"
    f"        m_animating = true;{nl}"
    f"        m_lastFrame = NowSeconds();{nl}"
    f"        m_freshStart = true;{nl}"
    f"    }}{nl}"
    f"}}",
    f"void Island::StartAnimating() {{{nl}"
    f"    m_ambientOnly = false;{nl}"
    f"    if (!m_animating) {{{nl}"
    f"        m_animating = true;{nl}"
    f"        m_lastFrame = NowSeconds();{nl}"
    f"        m_freshStart = true;{nl}"
    f"    }}{nl}"
    f"}}",
    "Island_StartAnimating_WakeFullHz"
)

text = replace_exact(
    text,
    f"void Island::Render(bool force) {{{nl}"
    f"    if (!m_hwnd) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    Layout();",
    f"void Island::Render(bool force) {{{nl}"
    f"    if (!m_hwnd) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (m_away && !force && m_drawnAway) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    Layout();",
    "Island_Render_SkipAway"
)

text = replace_exact(
    text,
    f"    // (Not minimized or hidden; the charge and a paused download on their{nl}"
    f"    // own slower timer, see UpdateFillTimer.){nl}"
    f"    if (m_fillMoving && m_fillDownload && m_fillState != kProgressPaused &&{nl}"
    f"        m_fillAmount > 0.01 && !m_minimized && !m_away) {{{nl}"
    f"        apps = true;{nl}"
    f"    }}",
    f"    bool ambientAnim = false;{nl}"
    f"    // (Not minimized or hidden; the charge and a paused download on their{nl}"
    f"    // own slower timer, see UpdateFillTimer.){nl}"
    f"    if (m_fillMoving && m_fillDownload && m_fillState != kProgressPaused &&{nl}"
    f"        m_fillAmount > 0.01 && !m_minimized && !m_away) {{{nl}"
    f"        ambientAnim = true;{nl}"
    f"    }}",
    "Island_AnimationFrame_FillAmbient"
)

text = replace_exact(
    text,
    f"    // The visualizer's bars, while they're on the pill.{nl}"
    f"    if (m_vizRunning) {{{nl}"
    f"        StepVisualizer(dt);{nl}"
    f"        apps = true;{nl}"
    f"    }}",
    f"    // The visualizer's bars, while they're on the pill (skip when fully hidden offscreen).{nl}"
    f"    if (m_vizRunning && !(m_away && !m_visible && m_appear <= 0.001)) {{{nl}"
    f"        StepVisualizer(dt);{nl}"
    f"        ambientAnim = true;{nl}"
    f"    }}",
    "Island_AnimationFrame_VizAmbient"
)

text = replace_exact(
    text,
    f"    // Started while drawing (another title measured, another cover decoded,{nl}"
    f"    // a title scrolling).{nl}"
    f"    if (m_mediaSwap > 0 || m_mediaCoverSwap > 0 || m_mediaMarquee ||{nl}"
    f"        m_bannerMarquee ||{nl}"
    f"        std::fabs(m_mediaTitleWidthShown - m_mediaTitleWidth) > 0.01) {{{nl}"
    f"        apps = true;{nl}"
    f"    }}{nl}"
    f"    bool panels = false;{nl}"
    f"    // The last panel closed: the notifications that came meanwhile show.{nl}"
    f"    const bool panelOpen = AnyPanelOpen();{nl}"
    f"    if (m_panelWasOpen && !panelOpen && !m_bannerWanted &&{nl}"
    f"        !m_waitingToasts.empty()) {{{nl}"
    f"        SetTimer(m_hwnd, kBannerNextTimerId, kBannerNextMs, nullptr);{nl}"
    f"    }}{nl}"
    f"    m_panelWasOpen = panelOpen;{nl}"
    f"    for (Panel* panel : Panels()) {{{nl}"
    f"        panels = panel->Animate(dt) || panels;{nl}"
    f"    }}{nl}"
    f"    panels = m_settingsWindow.Animate(dt) || panels;{nl}"
    f"    m_animating = expanding || panels || apps;",
    f"    // Started while drawing (another title measured, another cover decoded,{nl}"
    f"    // a title scrolling).{nl}"
    f"    if (m_mediaSwap > 0 || m_mediaCoverSwap > 0 ||{nl}"
    f"        std::fabs(m_mediaTitleWidthShown - m_mediaTitleWidth) > 0.01) {{{nl}"
    f"        apps = true;{nl}"
    f"    }}{nl}"
    f"    if (!m_away && (m_mediaMarquee || m_bannerMarquee)) {{{nl}"
    f"        ambientAnim = true;{nl}"
    f"    }}{nl}"
    f"    bool panels = false;{nl}"
    f"    // The last panel closed: the notifications that came meanwhile show.{nl}"
    f"    const bool panelOpen = AnyPanelOpen();{nl}"
    f"    if (m_panelWasOpen && !panelOpen && !m_bannerWanted &&{nl}"
    f"        !m_waitingToasts.empty()) {{{nl}"
    f"        SetTimer(m_hwnd, kBannerNextTimerId, kBannerNextMs, nullptr);{nl}"
    f"    }}{nl}"
    f"    m_panelWasOpen = panelOpen;{nl}"
    f"    for (Panel* panel : Panels()) {{{nl}"
    f"        panels = panel->Animate(dt) || panels;{nl}"
    f"    }}{nl}"
    f"    panels = m_settingsWindow.Animate(dt) || panels;{nl}"
    f"    const bool hiddenIdle = m_away && !m_visible && m_appear <= 0.001 && !panelOpen;{nl}"
    f"    const bool interactive = expanding || panels || apps;{nl}"
    f"    m_animating = hiddenIdle ? interactive : (interactive || ambientAnim);{nl}"
    f"    m_ambientOnly = !hiddenIdle && !interactive && ambientAnim;",
    "Island_AnimationFrame_AmbientCap"
)

text = replace_exact(
    text,
    f"    if (!m_canvas.End(m_hwnd, m_away ? POINT{{-32000, -32000}} : m_position,{nl}"
    f"                      m_away ? 0.0f{nl}"
    f"                      : m_bar ? (float)std::clamp(m_appear, 0.0, 1.0){nl}"
    f"                              : AppearFade())) {{{nl}"
    f"        m_drawnKey.clear();{nl}"
    f"        if (smoothBefore && g_plainScaling) {{{nl}"
    f"            Render(true);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"    }}",
    f"    if (!m_canvas.End(m_hwnd, m_away ? POINT{{-32000, -32000}} : m_position,{nl}"
    f"                      m_away ? 0.0f{nl}"
    f"                      : m_bar ? (float)std::clamp(m_appear, 0.0, 1.0){nl}"
    f"                              : AppearFade())) {{{nl}"
    f"        m_drawnKey.clear();{nl}"
    f"        m_drawnAway = false;{nl}"
    f"        if (smoothBefore && g_plainScaling) {{{nl}"
    f"            Render(true);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"    }} else {{{nl}"
    f"        m_drawnAway = m_away;{nl}"
    f"    }}",
    "Island_Render_SetDrawnAway"
)

text = replace_exact(
    text,
    f"    Layout();{nl}"
    f"    SetAppBarPosition();{nl}"
    f"    m_drawnKey.clear();",
    f"    Layout();{nl}"
    f"    SetAppBarPosition();{nl}"
    f"    m_drawnKey.clear();{nl}"
    f"    m_drawnAway = false;",
    "Island_ClearDrawnAwayOnRelayout"
)

# ==============================================================================
# Option A + Option B: Shared GPU DirectComposition pipeline for popup Panels,
# open/close spring content snapshot, tight PushLayer bounds, cached LayerFor,
# and monitor-Hz unlocked windowed Settings panel.
# ==============================================================================

# A/B-1. Include DXGI 1.2, D3D11, and DirectComposition headers
text = replace_exact(
    text,
    f"#include <dxgi.h>",
    f"#include <dxgi.h>{nl}#include <dxgi1_2.h>{nl}#include <d3d11.h>{nl}#include <dcomp.h>",
    "Include_PanelGpuHeaders"
)

# A/B-2. Shared GPU singleton (ONE D3D11/D2D1/DComp device for all popup panels)
shared_gpu_code = (
    f"struct SharedPanelGpu {{{nl}"
    f"    winrt::com_ptr<ID3D11Device> d3dDevice;{nl}"
    f"    winrt::com_ptr<IDXGIDevice> dxgiDevice;{nl}"
    f"    winrt::com_ptr<IDXGIFactory2> dxgiFactory;{nl}"
    f"    winrt::com_ptr<ID2D1Factory1> d2dFactory;{nl}"
    f"    winrt::com_ptr<ID2D1Device> d2dDevice;{nl}"
    f"    winrt::com_ptr<ID2D1DeviceContext> d2dCtx;{nl}"
    f"    winrt::com_ptr<IDCompositionDevice> dcompDevice;{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> solidBrush;{nl}"
    f"    ID2D1SolidColorBrush* SolidBrush(D2D1_COLOR_F c) {{{nl}"
    f"        if (!d2dCtx) return nullptr;{nl}"
    f"        if (!solidBrush) {{{nl}"
    f"            if (FAILED(d2dCtx->CreateSolidColorBrush(c, solidBrush.put()))) return nullptr;{nl}"
    f"        }} else {{{nl}"
    f"            solidBrush->SetColor(c);{nl}"
    f"        }}{nl}"
    f"        return solidBrush.get();{nl}"
    f"    }}{nl}"
    f"}};{nl}"
    f"[[clang::no_destroy]] std::optional<SharedPanelGpu> g_panelGpu;{nl}"
    f"bool g_panelGpuFailed = false;{nl}"
    f"unsigned g_panelGpuGen = 1;{nl}{nl}"
    f"SharedPanelGpu* PanelGpuDevice() {{{nl}"
    f"    if (g_panelGpuFailed) return nullptr;{nl}"
    f"    if (g_panelGpu) return &*g_panelGpu;{nl}"
    f"    SharedPanelGpu g;{nl}"
    f"    const D3D_FEATURE_LEVEL levels[] = {{{nl}"
    f"        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,{nl}"
    f"        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0{nl}"
    f"    }};{nl}"
    f"    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;{nl}"
    f"    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;{nl}"
    f"    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,{nl}"
    f"                                 levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,{nl}"
    f"                                 g.d3dDevice.put(), &fl, nullptr))) {{{nl}"
    f"        g_panelGpuFailed = true;{nl}"
    f"        IslandLog(L\"PanelGPU: hardware D3D11 device unavailable, falling back to CPU canvas\");{nl}"
    f"        return nullptr;{nl}"
    f"    }}{nl}"
    f"    if (FAILED(g.d3dDevice->QueryInterface(__uuidof(IDXGIDevice), g.dxgiDevice.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<IDXGIAdapter> adapter;{nl}"
    f"    if (FAILED(g.dxgiDevice->GetAdapter(adapter.put())) ||{nl}"
    f"        FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), g.dxgiFactory.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    D2D1_FACTORY_OPTIONS fopts{{}};{nl}"
    f"    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),{nl}"
    f"                                 &fopts, g.d2dFactory.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    if (FAILED(g.d2dFactory->CreateDevice(g.dxgiDevice.get(), g.d2dDevice.put())) ||{nl}"
    f"        FAILED(g.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, g.d2dCtx.put()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    g.d2dCtx->SetDpi(96.0f, 96.0f);{nl}"
    f"    g.d2dCtx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);{nl}"
    f"    if (FAILED(DCompositionCreateDevice(g.dxgiDevice.get(), __uuidof(IDCompositionDevice),{nl}"
    f"                                        g.dcompDevice.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    g_panelGpu.emplace(std::move(g));{nl}"
    f"    return &*g_panelGpu;{nl}"
    f"}}{nl}{nl}"
    f"void ReleasePanelGpu() {{{nl}"
    f"    if (g_panelGpu) {{{nl}"
    f"        if (g_panelGpu->d2dCtx) {{{nl}"
    f"            g_panelGpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"            ForgetPetPaint(g_panelGpu->d2dCtx.get());{nl}"
    f"        }}{nl}"
    f"        g_panelGpu->solidBrush = nullptr;{nl}"
    f"        g_panelGpu.reset();{nl}"
    f"    }}{nl}"
    f"    g_panelGpuFailed = false;{nl}"
    f"    g_panelGpuGen++;{nl}"
    f"}}{nl}{nl}"
    f"struct GlassComposition {{"
)
text = replace_exact(text, f"struct GlassComposition {{", shared_gpu_code, "SharedPanelGpu_Define")

text = replace_exact(
    text,
    f"void ReleaseGlass() {{{nl}"
    f"    // (The cards' light: the targets it keeps go with the island's windows.){nl}"
    f"    g_glassCardTargets.reset();",
    f"void ReleaseGlass() {{{nl}"
    f"    // (The cards' light: the targets it keeps go with the island's windows.){nl}"
    f"    g_glassCardTargets.reset();{nl}"
    f"    ReleasePanelGpu();",
    "ReleaseGlass_AlsoReleasePanelGpu"
)

# A/B-3. Panel class declaration: DrawingTarget, EnsureCanvas, GPU & snapshot members
text = replace_exact(
    text,
    f"    ID2D1RenderTarget* DrawingTarget() const {{{nl}"
    f"        return m_windowed ? (ID2D1RenderTarget*)m_windowTarget.get(){nl}"
    f"                          : m_canvas.target.get();{nl}"
    f"    }}",
    f"    ID2D1RenderTarget* DrawingTarget() const {{{nl}"
    f"        if (m_windowed) return (ID2D1RenderTarget*)m_windowTarget.get();{nl}"
    f"        if (m_useGpu) {{{nl}"
    f"            if (auto* gpu = PanelGpuDevice()) return gpu->d2dCtx.get();{nl}"
    f"        }}{nl}"
    f"        return m_canvas.target.get();{nl}"
    f"    }}",
    "Panel_DrawingTarget_Gpu"
)

text = replace_exact(
    text,
    f"    bool EnsureCanvas() {{ return m_canvas.target != nullptr || (m_factory && m_canvas.Create(m_factory)); }}",
    f"    bool m_useGpu = false;{nl}"
    f"    unsigned m_gpuGen = 0;{nl}"
    f"    winrt::com_ptr<IDCompositionTarget> m_gpuDcompTarget;{nl}"
    f"    winrt::com_ptr<IDCompositionVisual> m_gpuVisual;{nl}"
    f"    winrt::com_ptr<IDXGISwapChain1> m_gpuSwapChain;{nl}"
    f"    winrt::com_ptr<ID2D1Bitmap1> m_gpuTargetBitmap;{nl}"
    f"    int m_gpuSwapW = 0;{nl}"
    f"    int m_gpuSwapH = 0;{nl}"
    f"    POINT m_gpuPlacedPos{{}};{nl}"
    f"    SIZE m_gpuPlacedSize{{}};{nl}"
    f"    bool m_gpuPlaced = false;{nl}"
    f"    D2D1_RECT_F m_gpuHitRect{{}};{nl}"
    f"    winrt::com_ptr<ID2D1Bitmap1> m_panelSnap;{nl}"
    f"    SIZE m_snapSize{{}};{nl}"
    f"    float m_snapScrolled = 0.0f;{nl}"
    f"    unsigned m_snapRequest = 0;{nl}"
    f"    bool m_snapValid = false;{nl}"
    f"    bool m_lastContentsAnimated = false;{nl}"
    f"    bool EnsureGpuSurface(SIZE windowSize);{nl}"
    f"    void ReleaseGpuSurface(bool destroyTarget = false);{nl}"
    f"    bool EnsureCanvas() {{{nl}"
    f"        if (m_useGpu) return PanelGpuDevice() != nullptr;{nl}"
    f"        return m_canvas.target != nullptr || (m_factory && m_canvas.Create(m_factory));{nl}"
    f"    }}",
    "Panel_GpuAndSnapshotMembers"
)

# A/B-4. Panel::Create uses WS_EX_NOREDIRECTIONBITMAP when shared GPU device is ready
text = replace_exact(
    text,
    f"    // Takes the focus when open, so clicking anywhere else closes it.{nl}"
    f"    m_hwnd = CreateWindowEx(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,{nl}"
    f"                            kPanelClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr,{nl}"
    f"                            nullptr, g_module, nullptr);",
    f"    // Takes the focus when open, so clicking anywhere else closes it.{nl}"
    f"    m_useGpu = (PanelGpuDevice() != nullptr);{nl}"
    f"    m_gpuGen = g_panelGpuGen;{nl}"
    f"    const DWORD exStyle = (m_useGpu ? WS_EX_NOREDIRECTIONBITMAP : WS_EX_LAYERED) |{nl}"
    f"                          WS_EX_TOPMOST | WS_EX_TOOLWINDOW;{nl}"
    f"    m_hwnd = CreateWindowEx(exStyle, kPanelClassName, L\"\", WS_POPUP, 0, 0, 0, 0,{nl}"
    f"                            nullptr, nullptr, g_module, nullptr);",
    "Panel_Create_Gpu"
)

# A/B-5. Panel::Destroy releases GPU surfaces & cached layers cleanly
text = replace_exact(
    text,
    f"    ForgetPetPaint(m_windowTarget.get());{nl}"
    f"    ForgetPetPaint(m_canvas.target.get());{nl}"
    f"    m_viceNeon = {{}};{nl}"
    f"    m_windowTarget = nullptr;{nl}"
    f"    m_windowBrush = nullptr;{nl}"
    f"    m_liquid.Destroy();{nl}"
    f"    if (m_hwnd) {{",
    f"    ForgetPetPaint(m_windowTarget.get());{nl}"
    f"    if (m_canvas.target) ForgetPetPaint(m_canvas.target.get());{nl}"
    f"    m_viceNeon = {{}};{nl}"
    f"    m_windowTarget = nullptr;{nl}"
    f"    m_windowBrush = nullptr;{nl}"
    f"    m_windowLayers.clear();{nl}"
    f"    m_shapeClip = nullptr;{nl}"
    f"    ReleaseGpuSurface(true);{nl}"
    f"    m_liquid.Destroy();{nl}"
    f"    if (m_hwnd) {{",
    "Panel_Destroy_Gpu"
)

# A/B-6. Implement Panel::EnsureGpuSurface & Panel::ReleaseGpuSurface right after Panel::Destroy
gpu_surface_impl = (
    f"    m_canvas.Destroy();{nl}"
    f"}}{nl}{nl}"
    f"bool Panel::EnsureGpuSurface(SIZE windowSize) {{{nl}"
    f"    SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"    if (!gpu || !m_hwnd) return false;{nl}"
    f"    if (m_gpuGen != g_panelGpuGen) {{{nl}"
    f"        m_gpuTargetBitmap = nullptr;{nl}"
    f"        m_gpuSwapChain = nullptr;{nl}"
    f"        m_gpuVisual = nullptr;{nl}"
    f"        m_gpuDcompTarget = nullptr;{nl}"
    f"        m_windowLayers.clear();{nl}"
    f"        m_shapeClip = nullptr;{nl}"
    f"        m_panelSnap = nullptr;{nl}"
    f"        m_snapValid = false;{nl}"
    f"        m_gpuSwapW = m_gpuSwapH = 0;{nl}"
    f"        m_gpuPlaced = false;{nl}"
    f"        m_gpuGen = g_panelGpuGen;{nl}"
    f"    }}{nl}"
    f"    if (!m_gpuDcompTarget) {{{nl}"
    f"        if (FAILED(gpu->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, m_gpuDcompTarget.put()))) return false;{nl}"
    f"        if (FAILED(gpu->dcompDevice->CreateVisual(m_gpuVisual.put()))) return false;{nl}"
    f"        if (FAILED(m_gpuDcompTarget->SetRoot(m_gpuVisual.get()))) return false;{nl}"
    f"    }}{nl}"
    f"    const int w = std::max(1, (int)windowSize.cx);{nl}"
    f"    const int h = std::max(1, (int)windowSize.cy);{nl}"
    f"    const int needW = std::max(64, (w + 63) & ~63);{nl}"
    f"    const int needH = std::max(64, (h + 63) & ~63);{nl}"
    f"    const LONGLONG needArea = std::max<LONGLONG>((LONGLONG)needW * needH, 64LL * 64LL);{nl}"
    f"    const bool needResize = !m_gpuSwapChain || w > m_gpuSwapW || h > m_gpuSwapH ||{nl}"
    f"                            (LONGLONG)m_gpuSwapW * m_gpuSwapH > needArea * 4;{nl}"
    f"    if (needResize) {{{nl}"
    f"        gpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"        m_gpuTargetBitmap = nullptr;{nl}"
    f"        auto makeSwap = [&]() -> bool {{{nl}"
    f"            DXGI_SWAP_CHAIN_DESC1 desc{{}};{nl}"
    f"            desc.Width = (UINT)needW;{nl}"
    f"            desc.Height = (UINT)needH;{nl}"
    f"            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;{nl}"
    f"            desc.SampleDesc.Count = 1;{nl}"
    f"            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;{nl}"
    f"            desc.BufferCount = 2;{nl}"
    f"            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;{nl}"
    f"            desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;{nl}"
    f"            if (FAILED(gpu->dxgiFactory->CreateSwapChainForComposition({nl}"
    f"                    gpu->dxgiDevice.get(), &desc, nullptr, m_gpuSwapChain.put()))) {{{nl}"
    f"                return false;{nl}"
    f"            }}{nl}"
    f"            return SUCCEEDED(m_gpuVisual->SetContent(m_gpuSwapChain.get()));{nl}"
    f"        }};{nl}"
    f"        if (!m_gpuSwapChain) {{{nl}"
    f"            if (!makeSwap()) return false;{nl}"
    f"        }} else if (FAILED(m_gpuSwapChain->ResizeBuffers(2, (UINT)needW, (UINT)needH,{nl}"
    f"                                                        DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {{{nl}"
    f"            m_gpuSwapChain = nullptr;{nl}"
    f"            if (!makeSwap()) return false;{nl}"
    f"        }}{nl}"
    f"        winrt::com_ptr<IDXGISurface> surface;{nl}"
    f"        if (FAILED(m_gpuSwapChain->GetBuffer(0, __uuidof(IDXGISurface), surface.put_void()))) return false;{nl}"
    f"        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1({nl}"
    f"            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,{nl}"
    f"            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),{nl}"
    f"            96.0f, 96.0f);{nl}"
    f"        if (FAILED(gpu->d2dCtx->CreateBitmapFromDxgiSurface(surface.get(), &bp, m_gpuTargetBitmap.put()))) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        m_gpuSwapW = needW;{nl}"
    f"        m_gpuSwapH = needH;{nl}"
    f"    }}{nl}"
    f"    m_gpuVisual->SetClip(D2D1::RectF(0.0f, 0.0f, (float)w, (float)h));{nl}"
    f"    return m_gpuTargetBitmap != nullptr;{nl}"
    f"}}{nl}{nl}"
    f"void Panel::ReleaseGpuSurface(bool destroyTarget) {{{nl}"
    f"    const bool hadSurface = (m_gpuSwapChain != nullptr || m_gpuTargetBitmap != nullptr || m_panelSnap != nullptr);{nl}"
    f"    if (g_panelGpu && g_panelGpu->d2dCtx) {{{nl}"
    f"        g_panelGpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"    }}{nl}"
    f"    m_gpuTargetBitmap = nullptr;{nl}"
    f"    m_gpuSwapChain = nullptr;{nl}"
    f"    m_gpuSwapW = m_gpuSwapH = 0;{nl}"
    f"    m_gpuPlaced = false;{nl}"
    f"    m_panelSnap = nullptr;{nl}"
    f"    m_snapValid = false;{nl}"
    f"    if (m_gpuVisual) m_gpuVisual->SetContent(nullptr);{nl}"
    f"    if (destroyTarget) {{{nl}"
    f"        if (m_gpuDcompTarget) m_gpuDcompTarget->SetRoot(nullptr);{nl}"
    f"        m_gpuVisual = nullptr;{nl}"
    f"        m_gpuDcompTarget = nullptr;{nl}"
    f"    }}{nl}"
    f"    if (g_panelGpu && g_panelGpu->dcompDevice) {{{nl}"
    f"        g_panelGpu->dcompDevice->Commit();{nl}"
    f"    }}{nl}"
    f"    if (hadSurface) ScheduleSharedShellGpuTrim(5000);{nl}"
    f"}}"
)
text = replace_exact(
    text,
    f"    m_canvas.Destroy();{nl}}}",
    gpu_surface_impl,
    "Panel_EnsureAndReleaseGpuSurface"
)

# A/B-7. Panel::Open / Rescale / Reformat reset snapshot state
text = replace_exact(
    text,
    f"    if (!EnsureCanvas()) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    // (At the scale it opens at: maybe less than the island's.){nl}"
    f"    Prepare(m_scale);",
    f"    if (!EnsureCanvas()) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    m_snapValid = false;{nl}"
    f"    m_panelSnap = nullptr;{nl}"
    f"    m_gpuPlaced = false;{nl}"
    f"    m_lastContentsAnimated = false;{nl}"
    f"    // (At the scale it opens at: maybe less than the island's.){nl}"
    f"    Prepare(m_scale);",
    "Panel_Open_ResetSnapAndPlaced"
)

text = replace_exact(
    text,
    f"    m_scale = scale;{nl}"
    f"    // (The springs take it to its new size, see Render.){nl}"
    f"    Prepare(scale);",
    f"    m_scale = scale;{nl}"
    f"    m_snapValid = false;{nl}"
    f"    // (The springs take it to its new size, see Render.){nl}"
    f"    Prepare(scale);",
    "Panel_Rescale_InvalidateSnap"
)

text = replace_exact(
    text,
    f"void Panel::Reformat() {{{nl}"
    f"    if (!m_hwnd || m_target <= 0) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    Prepare(m_scale);",
    f"void Panel::Reformat() {{{nl}"
    f"    if (!m_hwnd || m_target <= 0) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    m_snapValid = false;{nl}"
    f"    Prepare(m_scale);",
    "Panel_Reformat_InvalidateSnap"
)

# A/B-8. Subclasses referencing m_canvas.target directly -> DrawingTarget()
text = replace_exact(
    text,
    f"        if (row == kRowWasted) {{{nl}"
    f"            winrt::com_ptr<ID2D1Factory> factory;{nl}"
    f"            if (m_canvas.target) {{{nl}"
    f"                m_canvas.target->GetFactory(factory.put());{nl}"
    f"            }}",
    f"        if (row == kRowWasted) {{{nl}"
    f"            winrt::com_ptr<ID2D1Factory> factory;{nl}"
    f"            if (ID2D1RenderTarget* dt = DrawingTarget()) {{{nl}"
    f"                dt->GetFactory(factory.put());{nl}"
    f"            }}",
    "PowerPanel_UseDrawingTarget"
)

text = replace_exact(
    text,
    f"        if (Wic() && m_canvas.target &&{nl}"
    f"            (bitmap = BitmapFromHBitmap(m_canvas.target.get(), Wic(),",
    f"        if (ID2D1RenderTarget* dt = DrawingTarget(); Wic() && dt &&{nl}"
    f"            (bitmap = BitmapFromHBitmap(dt, Wic(),",
    "WallpaperPanel_UseDrawingTarget"
)

text = replace_exact(
    text,
    f"void MediaPanel::PrepareAssets() {{{nl}"
    f"    auto* target = m_canvas.target.get();",
    f"void MediaPanel::PrepareAssets() {{{nl}"
    f"    auto* target = DrawingTarget();",
    "MediaPanel_UseDrawingTarget"
)

# A/B-9. Panel::WarmUp uses temporary offscreen GPU bitmap when m_useGpu
text = replace_exact(
    text,
    f"    Prepare(scale);{nl}"
    f"    if (!m_canvas.Begin(m_size)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    if (SUCCEEDED(target->CreateSolidColorBrush(Bg(1), brush.put()))) {{{nl}"
    f"        Draw(target, brush.get());{nl}"
    f"    }}{nl}"
    f"    // (Never shown: the window stays as it is.){nl}"
    f"    m_canvas.Finish();",
    f"    Prepare(scale);{nl}"
    f"    if (m_useGpu) {{{nl}"
    f"        SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"        if (!gpu) return;{nl}"
    f"        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1({nl}"
    f"            D2D1_BITMAP_OPTIONS_TARGET,{nl}"
    f"            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),{nl}"
    f"            96.0f, 96.0f);{nl}"
    f"        winrt::com_ptr<ID2D1Bitmap1> tmp;{nl}"
    f"        const D2D1_SIZE_U sz{{(UINT32)std::max(1L, m_size.cx), (UINT32)std::max(1L, m_size.cy)}};{nl}"
    f"        if (SUCCEEDED(gpu->d2dCtx->CreateBitmap(sz, nullptr, 0, &bp, tmp.put()))) {{{nl}"
    f"            gpu->d2dCtx->SetTarget(tmp.get());{nl}"
    f"            gpu->d2dCtx->BeginDraw();{nl}"
    f"            gpu->d2dCtx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"            gpu->d2dCtx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"            if (ID2D1SolidColorBrush* br = gpu->SolidBrush(Bg(1))) {{{nl}"
    f"                Draw(gpu->d2dCtx.get(), br);{nl}"
    f"            }}{nl}"
    f"            gpu->d2dCtx->EndDraw();{nl}"
    f"            gpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"        }}{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (!m_canvas.Begin(m_size)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    if (SUCCEEDED(target->CreateSolidColorBrush(Bg(1), brush.put()))) {{{nl}"
    f"        Draw(target, brush.get());{nl}"
    f"    }}{nl}"
    f"    // (Never shown: the window stays as it is.){nl}"
    f"    m_canvas.Finish();",
    "Panel_WarmUp_Gpu"
)

# A/B-10. Option A: Unlock windowed Settings panel to monitor Hz & release GPU swapchain on close
text = replace_exact(
    text,
    f"            if (!WindowFrameDue(now, m_lastIdleFrame,{nl}"
    f"                                idle ? m_idleFrameSeconds{nl}"
    f"                                     : kWindowFrameSeconds)) {{",
    f"            const double monHz = std::max(30.0, WhShim_GetMonitorEffectiveHz(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST)));{nl}"
    f"            if (!WindowFrameDue(now, m_lastIdleFrame,{nl}"
    f"                                idle ? m_idleFrameSeconds{nl}"
    f"                                     : (0.85 / monHz))) {{",
    "Panel_Animate_UnlockWindowedHz"
)

text = replace_exact(
    text,
    f"        if (IsWindowVisible(m_hwnd)) {{{nl}"
    f"            ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        m_liquid.Hide();{nl}"
    f"        return false;",
    f"        if (IsWindowVisible(m_hwnd)) {{{nl}"
    f"            ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        m_liquid.Hide();{nl}"
    f"        if (m_useGpu && m_gpuSwapChain) ReleaseGpuSurface();{nl}"
    f"        return false;",
    "Panel_Animate_ReleaseGpuWhenClosedEarly"
)

text = replace_exact(
    text,
    f"        const bool contents = AnimateContents(dt) || hoverFading ||{nl}"
    f"                              pulsing || scrolled || g_themeChanging;",
    f"        const bool subAnim = AnimateContents(dt);{nl}"
    f"        m_lastContentsAnimated = subAnim || hoverFading || scrolled || g_themeChanging;{nl}"
    f"        const bool contents = subAnim || hoverFading ||{nl}"
    f"                              pulsing || scrolled || g_themeChanging;",
    "Panel_Animate_TrackSubAnim"
)

text = replace_exact(
    text,
    f"    if (!moving && m_open <= 0 && m_openX <= 0) {{{nl}"
    f"        ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        m_liquid.Hide();{nl}"
    f"        if (m_fromPill) {{",
    f"    if (!moving && m_open <= 0 && m_openX <= 0) {{{nl}"
    f"        ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"        m_liquid.Hide();{nl}"
    f"        if (m_useGpu && m_gpuSwapChain) ReleaseGpuSurface();{nl}"
    f"        if (m_fromPill) {{",
    "Panel_Animate_ReleaseGpuOnCloseDone"
)

# A/B-11. Option A + Option B in Panel::Render() (GPU DirectComposition + open/close snapshot + tight PushLayer)
old_render_paint = (
    f"    if (!EnsureCanvas() || !m_canvas.Begin(windowSize)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    const bool overLiquid = liquid && m_liquid.Shown();{nl}"
    f"    brush.copy_from(m_canvas.SolidBrush({nl}"
    f"        overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"    if (!overLiquid) {{{nl}"
    f"        target->FillRoundedRectangle({{shape, radius, radius}}, brush.get());{nl}"
    f"    }} else if (glassAlpha > 0.001f) {{{nl}"
    f"        const float hr = std::min(radius, std::max(0.0f, std::min(glassW, glassH) * 0.5f));{nl}"
    f"        target->FillRoundedRectangle({{glassRect, hr, hr}}, brush.get());{nl}"
    f"    }}{nl}"
    f"    if (!overLiquid) {{{nl}"
    f"        // Its edge (half a pixel in).{nl}"
    f"        brush->SetColor({nl}"
    f"            Fg(0.10f * EdgeAmount() *{nl}"
    f"               (m_fromPill ? 1.0f : std::clamp(progress * 2, 0.0f, 1.0f))));{nl}"
    f"        const float edgeRadius = std::max(0.0f, radius - 0.5f);{nl}"
    f"        DrawInsetEdge(target, shape, edgeRadius, brush.get());{nl}"
    f"    }}{nl}"
    f"{nl}"
    f"    // Clipped to the rounded shape (kept while it stays the same).{nl}"
    f"    ID2D1Geometry* clip = KeptRoundedShape(m_shapeClip, m_shapeClipRect,{nl}"
    f"                                           target, {{shape, radius, radius}});{nl}"
    f"{nl}"
    f"    // The panel's contents (laid out at m_size), centered in the shape as{nl}"
    f"    // it changes size, fading in and sliding down into place.{nl}"
    f"    const float contents ={nl}"
    f"        std::clamp((progress - kPanelContentsFrom) / (1 - kPanelContentsFrom),{nl}"
    f"                   0.0f, 1.0f) *{nl}"
    f"        (0.25f + 0.75f * (float)std::clamp(m_contentsIn, 0.0, 1.0));{nl}"
    f"    const float contentLeft ={nl}"
    f"        std::round((to.left + to.right) / 2 - m_size.cx / 2.0f);{nl}"
    f"    const float contentTop = to.top;{nl}"
    f"    m_panelScroll.SetSizes((float)ShownHeight(), (float)m_size.cy);{nl}"
    f"    const float scrolled = std::round(m_panelScroll.Offset());{nl}"
    f"    m_contentOffset = {{(LONG)contentLeft, (LONG)(contentTop - scrolled)}};{nl}"
    f"    // (Found again while drawing, see ScrollsHere.){nl}"
    f"    m_scrollSpots.clear();{nl}"
    f"    m_scrollBars.clear();{nl}"
    f"    m_imeAnchorValid = false;{nl}"
    f"    if (contents > 0.01f && clip) {{{nl}"
    f"        target->PushLayer({nl}"
    f"            D2D1::LayerParameters(D2D1::InfiniteRect(), clip,{nl}"
    f"                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                  D2D1::IdentityMatrix(), contents),{nl}"
    f"            nullptr);"
)

new_render_paint = (
    f"    const bool overLiquid = liquid && m_liquid.Shown();{nl}"
    f"    if (m_useGpu) {{{nl}"
    f"        SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"        if (!gpu || !EnsureGpuSurface(windowSize)) return;{nl}"
    f"        m_gpuHitRect = (overLiquid && glassAlpha > 0.001f) ? glassRect : shape;{nl}"
    f"        ID2D1DeviceContext* ctx = gpu->d2dCtx.get();{nl}"
    f"        const bool moved = !m_gpuPlaced ||{nl}"
    f"                           m_gpuPlacedPos.x != windowPosition.x ||{nl}"
    f"                           m_gpuPlacedPos.y != windowPosition.y ||{nl}"
    f"                           m_gpuPlacedSize.cx != windowSize.cx ||{nl}"
    f"                           m_gpuPlacedSize.cy != windowSize.cy;{nl}"
    f"        if (moved) {{{nl}"
    f"            SetWindowPos(m_hwnd, ZOrderPlace(), windowPosition.x, windowPosition.y,{nl}"
    f"                         windowSize.cx, windowSize.cy,{nl}"
    f"                         SWP_NOACTIVATE | (m_gpuPlaced ? SWP_NOZORDER : 0));{nl}"
    f"            m_gpuPlaced = true;{nl}"
    f"            m_gpuPlacedPos = windowPosition;{nl}"
    f"            m_gpuPlacedSize = windowSize;{nl}"
    f"            if (liquid) m_liquid.FollowOwner();{nl}"
    f"        }}{nl}"
    f"        if (m_placing) {{{nl}"
    f"            ctx->SetTarget(m_gpuTargetBitmap.get());{nl}"
    f"            ctx->BeginDraw();{nl}"
    f"            ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"            ctx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"            ctx->EndDraw();{nl}"
    f"            ctx->SetTarget(nullptr);{nl}"
    f"            m_gpuSwapChain->Present(0, 0);{nl}"
    f"            gpu->dcompDevice->Commit();{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        const float contents ={nl}"
    f"            std::clamp((progress - kPanelContentsFrom) / (1 - kPanelContentsFrom),{nl}"
    f"                       0.0f, 1.0f) *{nl}"
    f"            (0.25f + 0.75f * (float)std::clamp(m_contentsIn, 0.0, 1.0));{nl}"
    f"        const float contentLeft ={nl}"
    f"            std::round((to.left + to.right) / 2 - m_size.cx / 2.0f);{nl}"
    f"        const float contentTop = to.top;{nl}"
    f"        m_panelScroll.SetSizes((float)ShownHeight(), (float)m_size.cy);{nl}"
    f"        const float scrolled = std::round(m_panelScroll.Offset());{nl}"
    f"        m_contentOffset = {{(LONG)contentLeft, (LONG)(contentTop - scrolled)}};{nl}"
    f"        const float slid = (m_direction == Direction::Up     ? 1.0f{nl}"
    f"                            : m_direction == Direction::Down ? -1.0f{nl}"
    f"                                                             : 0.0f) *{nl}"
    f"                           (1 - progress) * 10 * m_scale;{nl}"
    f"        const bool closing = (m_target == 0);{nl}"
    f"        const bool opening = (m_target > 0 && (progress < 0.995f || tx < 0.995f));{nl}"
    f"        const SIZE snapWant{{std::max(1L, m_size.cx), std::max(1L, ShownHeight())}};{nl}"
    f"        const bool wantSnap = (closing || opening) && contents > 0.01f &&{nl}"
    f"                              snapWant.cx <= 2048 && snapWant.cy <= 2048;{nl}"
    f"        if (!wantSnap) {{{nl}"
    f"            m_panelSnap = nullptr;{nl}"
    f"            m_snapValid = false;{nl}"
    f"        }} else {{{nl}"
    f"            const bool canReuse = m_snapValid && m_panelSnap &&{nl}"
    f"                                  m_snapSize.cx == snapWant.cx && m_snapSize.cy == snapWant.cy &&{nl}"
    f"                                  (closing || (m_snapScrolled == scrolled &&{nl}"
    f"                                               m_snapRequest == m_drawnRequest &&{nl}"
    f"                                               !m_lastContentsAnimated && !g_themeChanging));{nl}"
    f"            if (!canReuse) {{{nl}"
    f"                if (!m_panelSnap || m_snapSize.cx != snapWant.cx || m_snapSize.cy != snapWant.cy) {{{nl}"
    f"                    m_panelSnap = nullptr;{nl}"
    f"                    const D2D1_BITMAP_PROPERTIES1 sbp = D2D1::BitmapProperties1({nl}"
    f"                        D2D1_BITMAP_OPTIONS_TARGET,{nl}"
    f"                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),{nl}"
    f"                        96.0f, 96.0f);{nl}"
    f"                    ctx->CreateBitmap({{(UINT32)snapWant.cx, (UINT32)snapWant.cy}}, nullptr, 0, &sbp, m_panelSnap.put());{nl}"
    f"                }}{nl}"
    f"                if (m_panelSnap) {{{nl}"
    f"                    m_scrollSpots.clear();{nl}"
    f"                    m_scrollBars.clear();{nl}"
    f"                    m_imeAnchorValid = false;{nl}"
    f"                    ctx->SetTarget(m_panelSnap.get());{nl}"
    f"                    ctx->BeginDraw();{nl}"
    f"                    ctx->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -scrolled));{nl}"
    f"                    ctx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"                    if (ID2D1SolidColorBrush* sbr = gpu->SolidBrush(Bg(1))) {{{nl}"
    f"                        Draw(ctx, sbr);{nl}"
    f"                        if (m_panelScroll.Max() > 0) {{{nl}"
    f"                            ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"                            DrawScrollBar(ctx, sbr, {{0, 0, (float)m_size.cx, (float)ShownHeight()}}, m_panelScroll);{nl}"
    f"                        }}{nl}"
    f"                    }}{nl}"
    f"                    ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"                    const HRESULT shr = ctx->EndDraw();{nl}"
    f"                    ctx->SetTarget(nullptr);{nl}"
    f"                    if (SUCCEEDED(shr)) {{{nl}"
    f"                        m_snapValid = true;{nl}"
    f"                        m_snapSize = snapWant;{nl}"
    f"                        m_snapScrolled = scrolled;{nl}"
    f"                        m_snapRequest = m_drawnRequest;{nl}"
    f"                    }} else {{{nl}"
    f"                        m_snapValid = false;{nl}"
    f"                        m_panelSnap = nullptr;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        ctx->SetTarget(m_gpuTargetBitmap.get());{nl}"
    f"        ctx->BeginDraw();{nl}"
    f"        ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"        ctx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"        ID2D1SolidColorBrush* br = gpu->SolidBrush(Bg(1));{nl}"
    f"        if (!overLiquid && br) {{{nl}"
    f"            ctx->FillRoundedRectangle({{shape, radius, radius}}, br);{nl}"
    f"            br->SetColor(Fg(0.10f * EdgeAmount() *{nl}"
    f"                            (m_fromPill ? 1.0f : std::clamp(progress * 2, 0.0f, 1.0f))));{nl}"
    f"            const float edgeRadius = std::max(0.0f, radius - 0.5f);{nl}"
    f"            DrawInsetEdge(ctx, shape, edgeRadius, br);{nl}"
    f"        }}{nl}"
    f"        ID2D1Geometry* gclip = KeptRoundedShape(m_shapeClip, m_shapeClipRect, ctx, {{shape, radius, radius}});{nl}"
    f"        if (contents > 0.01f && gclip && br) {{{nl}"
    f"            if (wantSnap && m_snapValid && m_panelSnap) {{{nl}"
    f"                ctx->PushLayer({nl}"
    f"                    D2D1::LayerParameters(shape, gclip,{nl}"
    f"                                          D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                          D2D1::IdentityMatrix(), contents),{nl}"
    f"                    nullptr);{nl}"
    f"                ctx->DrawBitmap(m_panelSnap.get(),{nl}"
    f"                                D2D1::RectF(contentLeft, contentTop + slid,{nl}"
    f"                                            contentLeft + (float)m_snapSize.cx,{nl}"
    f"                                            contentTop + slid + (float)m_snapSize.cy),{nl}"
    f"                                1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);{nl}"
    f"                ctx->PopLayer();{nl}"
    f"            }} else {{{nl}"
    f"                m_scrollSpots.clear();{nl}"
    f"                m_scrollBars.clear();{nl}"
    f"                m_imeAnchorValid = false;{nl}"
    f"                ctx->PushLayer({nl}"
    f"                    D2D1::LayerParameters(shape, gclip,{nl}"
    f"                                          D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                          D2D1::IdentityMatrix(), contents),{nl}"
    f"                    nullptr);{nl}"
    f"                ctx->SetTransform(D2D1::Matrix3x2F::Translation(contentLeft, contentTop - scrolled + slid));{nl}"
    f"                Draw(ctx, br);{nl}"
    f"                if (m_panelScroll.Max() > 0) {{{nl}"
    f"                    ctx->SetTransform(D2D1::Matrix3x2F::Translation(contentLeft, contentTop + slid));{nl}"
    f"                    DrawScrollBar(ctx, br, {{0, 0, (float)m_size.cx, (float)ShownHeight()}}, m_panelScroll);{nl}"
    f"                }}{nl}"
    f"                ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"                ctx->PopLayer();{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        DrawViceNeon(ctx, m_viceNeon, shape, radius, nullptr,{nl}"
    f"                     m_direction == Direction::Up      ? ViceSide::Top{nl}"
    f"                     : m_direction == Direction::Right ? ViceSide::Right{nl}"
    f"                     : m_direction == Direction::Left  ? ViceSide::Left{nl}"
    f"                                                       : ViceSide::Bottom,{nl}"
    f"                     m_scale,{nl}"
    f"                     ViceAmount() * (m_fromPill ? 1.0f : std::clamp(progress * 2, 0.0f, 1.0f)));{nl}"
    f"        const HRESULT hr = ctx->EndDraw();{nl}"
    f"        ctx->SetTarget(nullptr);{nl}"
    f"        const HRESULT phr = SUCCEEDED(hr) ? m_gpuSwapChain->Present(0, 0) : hr;{nl}"
    f"        if (SUCCEEDED(phr)) gpu->dcompDevice->Commit();{nl}"
    f"        if (m_imeAnchorValid && !m_placing) UpdateImePosition(m_hwnd);{nl}"
    f"        if (PlainScalingAfter(hr)) {{{nl}"
    f"            Render();{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (hr == (HRESULT)D2DERR_RECREATE_TARGET ||{nl}"
    f"            phr == DXGI_ERROR_DEVICE_REMOVED ||{nl}"
    f"            phr == DXGI_ERROR_DEVICE_RESET) {{{nl}"
    f"            ReleaseGpuSurface(true);{nl}"
    f"            ReleasePanelGpu();{nl}"
    f"            OnDrawingDeviceLost();{nl}"
    f"        }}{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"{nl}"
    f"    if (!EnsureCanvas() || !m_canvas.Begin(windowSize)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    brush.copy_from(m_canvas.SolidBrush({nl}"
    f"        overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"    if (!overLiquid) {{{nl}"
    f"        target->FillRoundedRectangle({{shape, radius, radius}}, brush.get());{nl}"
    f"    }} else if (glassAlpha > 0.001f) {{{nl}"
    f"        const float hr = std::min(radius, std::max(0.0f, std::min(glassW, glassH) * 0.5f));{nl}"
    f"        target->FillRoundedRectangle({{glassRect, hr, hr}}, brush.get());{nl}"
    f"    }}{nl}"
    f"    if (!overLiquid) {{{nl}"
    f"        // Its edge (half a pixel in).{nl}"
    f"        brush->SetColor({nl}"
    f"            Fg(0.10f * EdgeAmount() *{nl}"
    f"               (m_fromPill ? 1.0f : std::clamp(progress * 2, 0.0f, 1.0f))));{nl}"
    f"        const float edgeRadius = std::max(0.0f, radius - 0.5f);{nl}"
    f"        DrawInsetEdge(target, shape, edgeRadius, brush.get());{nl}"
    f"    }}{nl}"
    f"{nl}"
    f"    // Clipped to the rounded shape (kept while it stays the same).{nl}"
    f"    ID2D1Geometry* clip = KeptRoundedShape(m_shapeClip, m_shapeClipRect,{nl}"
    f"                                           target, {{shape, radius, radius}});{nl}"
    f"{nl}"
    f"    // The panel's contents (laid out at m_size), centered in the shape as{nl}"
    f"    // it changes size, fading in and sliding down into place.{nl}"
    f"    const float contents ={nl}"
    f"        std::clamp((progress - kPanelContentsFrom) / (1 - kPanelContentsFrom),{nl}"
    f"                   0.0f, 1.0f) *{nl}"
    f"        (0.25f + 0.75f * (float)std::clamp(m_contentsIn, 0.0, 1.0));{nl}"
    f"    const float contentLeft ={nl}"
    f"        std::round((to.left + to.right) / 2 - m_size.cx / 2.0f);{nl}"
    f"    const float contentTop = to.top;{nl}"
    f"    m_panelScroll.SetSizes((float)ShownHeight(), (float)m_size.cy);{nl}"
    f"    const float scrolled = std::round(m_panelScroll.Offset());{nl}"
    f"    m_contentOffset = {{(LONG)contentLeft, (LONG)(contentTop - scrolled)}};{nl}"
    f"    // (Found again while drawing, see ScrollsHere.){nl}"
    f"    m_scrollSpots.clear();{nl}"
    f"    m_scrollBars.clear();{nl}"
    f"    m_imeAnchorValid = false;{nl}"
    f"    if (contents > 0.01f && clip) {{{nl}"
    f"        target->PushLayer({nl}"
    f"            D2D1::LayerParameters(shape, clip,{nl}"
    f"                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,{nl}"
    f"                                  D2D1::IdentityMatrix(), contents),{nl}"
    f"            nullptr);"
)
text = replace_exact(text, old_render_paint, new_render_paint, "Panel_Render_GpuAndSnapshot")

# A/B-12. GPU click-through bounce margins in WM_NCHITTEST + outside-click close + LayerFor cache
text = replace_exact(
    text,
    f"    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN ||{nl}"
    f"        msg == WM_MBUTTONDOWN) {{{nl}"
    f"        m_presses++;{nl}"
    f"    }}",
    f"    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN ||{nl}"
    f"        msg == WM_MBUTTONDOWN) {{{nl}"
    f"        if (!m_windowed && m_useGpu && !StaysWhenDeactivated() &&{nl}"
    f"            (inWindow.x < m_gpuHitRect.left || inWindow.x > m_gpuHitRect.right ||{nl}"
    f"             inWindow.y < m_gpuHitRect.top || inWindow.y > m_gpuHitRect.bottom)) {{{nl}"
    f"            Close();{nl}"
    f"            return 0;{nl}"
    f"        }}{nl}"
    f"        m_presses++;{nl}"
    f"    }}",
    "Panel_HandleMessage_GpuOutsideClickClose"
)

text = replace_exact(
    text,
    f"        case WM_NCHITTEST:{nl}"
    f"            if (!m_windowed) {{{nl}"
    f"                return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"            }}",
    f"        case WM_NCHITTEST:{nl}"
    f"            if (!m_windowed) {{{nl}"
    f"                if (m_useGpu) {{{nl}"
    f"                    POINT at{{(short)LOWORD(lParam), (short)HIWORD(lParam)}};{nl}"
    f"                    ScreenToClient(hWnd, &at);{nl}"
    f"                    if (at.x < m_gpuHitRect.left || at.x > m_gpuHitRect.right ||{nl}"
    f"                        at.y < m_gpuHitRect.top || at.y > m_gpuHitRect.bottom) {{{nl}"
    f"                        return HTTRANSPARENT;{nl}"
    f"                    }}{nl}"
    f"                    return HTCLIENT;{nl}"
    f"                }}{nl}"
    f"                return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"            }}",
    "Panel_HandleMessage_GpuHitTest"
)

text = replace_exact(
    text,
    f"winrt::com_ptr<ID2D1Layer> Panel::LayerFor(ID2D1RenderTarget* target,{nl}"
    f"                                           UINT_PTR key) {{{nl}"
    f"    if (m_windowed) {{{nl}"
    f"        for (const auto& [kept, held] : m_windowLayers) {{{nl}"
    f"            if (kept == key) {{{nl}"
    f"                return held;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<ID2D1Layer> layer;{nl}"
    f"    target->CreateLayer(nullptr, layer.put());{nl}"
    f"    if (m_windowed && layer) {{{nl}"
    f"        m_windowLayers.emplace_back(key, layer);{nl}"
    f"    }}",
    f"winrt::com_ptr<ID2D1Layer> Panel::LayerFor(ID2D1RenderTarget* target,{nl}"
    f"                                           UINT_PTR key) {{{nl}"
    f"    if (m_windowed || m_useGpu) {{{nl}"
    f"        for (const auto& [kept, held] : m_windowLayers) {{{nl}"
    f"            if (kept == key) {{{nl}"
    f"                return held;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<ID2D1Layer> layer;{nl}"
    f"    target->CreateLayer(nullptr, layer.put());{nl}"
    f"    if ((m_windowed || m_useGpu) && layer) {{{nl}"
    f"        m_windowLayers.emplace_back(key, layer);{nl}"
    f"    }}",
    "Panel_LayerFor_CacheOnGpu"
)

text = replace_exact(
    text,
    f"    if (redraw && m_open > 0) {{{nl}"
    f"        if (DeferInputDraw()) {{",
    f"    if (redraw && m_open > 0) {{{nl}"
    f"        m_snapValid = false;{nl}"
    f"        if (DeferInputDraw()) {{",
    "Panel_HandleMessage_InvalidateSnapOnRedraw"
)

# ==============================================================================
# Opt3 Pillar 1: Unified process-wide GPU device (shared_shell_gpu.h) +
# software D2D on GDI DIB CreateDCRenderTarget canvases.
# ==============================================================================
text = replace_exact(
    text,
    f"#include <dcomp.h>",
    f"#include <dcomp.h>{nl}#include \"shared_shell_gpu.h\"",
    "Opt3_IncludeSharedShellGpu"
)

text = replace_exact(
    text,
    f"    const D3D_FEATURE_LEVEL levels[] = {{{nl}"
    f"        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,{nl}"
    f"        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0{nl}"
    f"    }};{nl}"
    f"    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;{nl}"
    f"    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;{nl}"
    f"    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,{nl}"
    f"                                 levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,{nl}"
    f"                                 g.d3dDevice.put(), &fl, nullptr))) {{{nl}"
    f"        g_panelGpuFailed = true;{nl}"
    f"        IslandLog(L\"PanelGPU: hardware D3D11 device unavailable, falling back to CPU canvas\");{nl}"
    f"        return nullptr;{nl}"
    f"    }}{nl}"
    f"    if (FAILED(g.d3dDevice->QueryInterface(__uuidof(IDXGIDevice), g.dxgiDevice.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<IDXGIAdapter> adapter;{nl}"
    f"    if (FAILED(g.dxgiDevice->GetAdapter(adapter.put())) ||{nl}"
    f"        FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), g.dxgiFactory.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    D2D1_FACTORY_OPTIONS fopts{{}};{nl}"
    f"    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),{nl}"
    f"                                 &fopts, g.d2dFactory.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    if (FAILED(g.d2dFactory->CreateDevice(g.dxgiDevice.get(), g.d2dDevice.put())) ||{nl}"
    f"        FAILED(g.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, g.d2dCtx.put()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    g.d2dCtx->SetDpi(96.0f, 96.0f);{nl}"
    f"    g.d2dCtx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);{nl}"
    f"    if (FAILED(DCompositionCreateDevice(g.dxgiDevice.get(), __uuidof(IDCompositionDevice),{nl}"
    f"                                        g.dcompDevice.put_void()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}",
    f"    SharedShellGpuHandles sg;{nl}"
    f"    if (!AcquireSharedShellGpu(sg)) {{{nl}"
    f"        g_panelGpuFailed = true;{nl}"
    f"        IslandLog(L\"PanelGPU: shared D3D11 device unavailable, falling back to CPU canvas\");{nl}"
    f"        return nullptr;{nl}"
    f"    }}{nl}"
    f"    g.d3dDevice.copy_from(sg.d3dDevice.Get());{nl}"
    f"    g.dxgiDevice.copy_from(sg.dxgiDevice.Get());{nl}"
    f"    g.dxgiFactory.copy_from(sg.dxgiFactory.Get());{nl}"
    f"    g.d2dFactory.copy_from(sg.d2dFactory.Get());{nl}"
    f"    g.d2dDevice.copy_from(sg.d2dDevice.Get());{nl}"
    f"    g.dcompDevice.copy_from(sg.dcompDevice.Get());{nl}"
    f"    if (FAILED(g.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, g.d2dCtx.put()))) {{{nl}"
    f"        g_panelGpuFailed = true; return nullptr;{nl}"
    f"    }}{nl}"
    f"    g.d2dCtx->SetDpi(96.0f, 96.0f);{nl}"
    f"    g.d2dCtx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);",
    "Opt3_PanelGpuUseSharedShellGpu"
)

text = replace_exact(
    text,
    f"            ReleaseGpuSurface(true);{nl}"
    f"            ReleasePanelGpu();{nl}"
    f"            OnDrawingDeviceLost();",
    f"            ReleaseGpuSurface(true);{nl}"
    f"            ReleasePanelGpu();{nl}"
    f"            ResetSharedShellGpu();{nl}"
    f"            OnDrawingDeviceLost();",
    "Opt3_PanelGpuDeviceLostResetShared"
)

text = replace_exact(
    text,
    f"    bool Create(ID2D1Factory* factory) {{{nl}"
    f"        const D2D1_RENDER_TARGET_PROPERTIES properties ={nl}"
    f"            D2D1::RenderTargetProperties({nl}"
    f"                D2D1_RENDER_TARGET_TYPE_DEFAULT,",
    f"    bool Create(ID2D1Factory* factory) {{{nl}"
    f"        const D2D1_RENDER_TARGET_PROPERTIES properties ={nl}"
    f"            D2D1::RenderTargetProperties({nl}"
    f"                D2D1_RENDER_TARGET_TYPE_SOFTWARE,",
    "Opt3_LayeredCanvasSoftwareD2D"
)

# Also switch auxiliary GDI DIB CreateDCRenderTarget helpers to SOFTWARE
text = text.replace(
    f"D2D1_RENDER_TARGET_TYPE_DEFAULT,{nl}"
    f"                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,{nl}"
    f"                                  D2D1_ALPHA_MODE_PREMULTIPLIED),",
    f"D2D1_RENDER_TARGET_TYPE_SOFTWARE,{nl}"
    f"                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,{nl}"
    f"                                  D2D1_ALPHA_MODE_PREMULTIPLIED),",
)
text = text.replace(
    f"D2D1_RENDER_TARGET_TYPE_DEFAULT,{nl}"
    f"        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,{nl}"
    f"                          D2D1_ALPHA_MODE_PREMULTIPLIED),",
    f"D2D1_RENDER_TARGET_TYPE_SOFTWARE,{nl}"
    f"        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,{nl}"
    f"                          D2D1_ALPHA_MODE_PREMULTIPLIED),",
)

# ==============================================================================
# Opt3 Pillar 2: Coalesce NetSpeed into Island::Tick, skip redundant Relayout,
# throttle slow probes to 5s, and pre-reserve Island::Render key buffer.
# ==============================================================================
text = replace_exact(
    text,
    f"    // (The first look only counts: the speed comes with the next.){nl}"
    f"    OnNetSpeedTimer();{nl}"
    f"    SetTimer(m_hwnd, kNetSpeedTimerId, kNetSpeedMs, nullptr);",
    f"    // Coalesced into Island::Tick() (no separate 1s timer waking the UI thread){nl}"
    f"    OnNetSpeedTimer();",
    "Opt3_CoalesceNetSpeedWatch"
)

text = replace_exact(
    text,
    f"    if (down != g_netSpeed.down || up != g_netSpeed.up) {{{nl}"
    f"        ForEachIsland([](Island& island) {{{nl}"
    f"            if (g_settings.islandNetSpeed) {{{nl}"
    f"                island.Relayout();{nl}"
    f"            }}{nl}"
    f"        }});{nl}"
    f"    }}",
    f"    if (down != g_netSpeed.down || up != g_netSpeed.up) {{{nl}"
    f"        const bool sizeChanged = (down.size() != g_netSpeed.down.size() || up.size() != g_netSpeed.up.size());{nl}"
    f"        ForEachIsland([sizeChanged](Island& island) {{{nl}"
    f"            if (g_settings.islandNetSpeed) {{{nl}"
    f"                if (sizeChanged) island.Relayout();{nl}"
    f"                else island.Render();{nl}"
    f"            }}{nl}"
    f"        }});{nl}"
    f"    }}",
    "Opt3_NetSpeedSkipRedundantRelayout"
)

text = replace_exact(
    text,
    f"    // (The line's time to fade, see islandLineFade: the frames start it.){nl}"
    f"    if (m_lineFade > 0 && LineFadeDue(NowSeconds())) {{{nl}"
    f"        StartAnimating();{nl}"
    f"    }}{nl}"
    f"    // Windows' \"Do not disturb\" follows the island's own notifications (the{nl}"
    f"    // notification watch may become ready after the island).{nl}"
    f"    UpdateWindowsQuiet(true);{nl}"
    f"    // (Any app's sound brings the visualizer.){nl}"
    f"    CheckAudioPlaying();{nl}"
    f"    // (VLC 3 tells no media controls: its window's title, if chosen.){nl}"
    f"    PollVlcTitle();{nl}"
    f"    // (The battery's charge, now and then.){nl}"
    f"    UpdateFill();{nl}"
    f"    // The taskbar moved to another edge (hiding itself, it doesn't change{nl}"
    f"    // the screen's work area): the pill's room is another.{nl}"
    f"    if (const UINT edge = TaskbarEdge(); edge != m_taskbarEdge) {{{nl}"
    f"        m_taskbarEdge = edge;{nl}"
    f"        Relayout();{nl}"
    f"    }}{nl}"
    f"    ReadBrightnessSoon();{nl}"
    f"    // A display message can be missed: the monitors are looked at here too{nl}"
    f"    // (one plugged in or out, moved, or another resolution), and the{nl}"
    f"    // taskbars told.{nl}"
    f"    if (m_main) {{{nl}"
    f"        const auto monitors = ListMonitors();{nl}"
    f"        const bool changed ={nl}"
    f"            !m_displayMonitors.empty() &&{nl}"
    f"            (monitors.size() != m_displayMonitors.size() ||{nl}"
    f"             !std::equal(monitors.begin(), monitors.end(),{nl}"
    f"                         m_displayMonitors.begin(),{nl}"
    f"                         [](const MonitorEntry& a, const MonitorEntry& b) {{{nl}"
    f"                             return a.device == b.device &&{nl}"
    f"                                    a.handle == b.handle &&{nl}"
    f"                                    EqualRect(&a.rect, &b.rect);{nl}"
    f"                         }}));{nl}"
    f"        m_displayMonitors = monitors;{nl}"
    f"        if (changed) {{{nl}"
    f"            PostMessage(FindTaskbarWnd(), DisplayChangedMessage(), 0, 0);{nl}"
    f"            if (g_settings.islandAllMonitors || m_notchCount > 0) {{{nl}"
    f"                RestartIslandSoon();{nl}"
    f"                return;{nl}"
    f"            }}{nl}"
    f"            m_control.ReloadControls();{nl}"
    f"            Relayout();{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    // On the monitor it should be on (another one chosen, unplugged...).{nl}"
    f"    CheckMonitor();{nl}"
    f"    CheckShown();{nl}"
    f"    CheckFocusedApp();{nl}"
    f"    // (Also hidden over a full-screen app: an alarm rings, a timer ends.){nl}"
    f"    CheckTimer();{nl}"
    f"    if (m_main) {{{nl}"
    f"        CheckMagnifierStarted();{nl}"
    f"        // (Not taken yet: Explorer starting again.){nl}"
    f"        TellExplorerProgress();{nl}"
    f"    }}",
    f"    const bool slowTick = ((m_slowTick++ % 5) == 0);{nl}"
    f"    // (The line's time to fade, see islandLineFade: the frames start it.){nl}"
    f"    if (m_lineFade > 0 && LineFadeDue(NowSeconds())) {{{nl}"
    f"        StartAnimating();{nl}"
    f"    }}{nl}"
    f"    if (m_main && m_netSpeedWatched) {{{nl}"
    f"        OnNetSpeedTimer();{nl}"
    f"    }}{nl}"
    f"    if (slowTick) {{{nl}"
    f"        UpdateWindowsQuiet(true);{nl}"
    f"    }}{nl}"
    f"    // (Any app's sound brings the visualizer.){nl}"
    f"    CheckAudioPlaying();{nl}"
    f"    // (VLC 3 tells no media controls: its window's title, if chosen.){nl}"
    f"    PollVlcTitle();{nl}"
    f"    // (The battery's charge, now and then.){nl}"
    f"    UpdateFill();{nl}"
    f"    if (slowTick) {{{nl}"
    f"        if (const UINT edge = TaskbarEdge(); edge != m_taskbarEdge) {{{nl}"
    f"            m_taskbarEdge = edge;{nl}"
    f"            Relayout();{nl}"
    f"        }}{nl}"
    f"        ReadBrightnessSoon();{nl}"
    f"        if (m_main) {{{nl}"
    f"            const auto monitors = ListMonitors();{nl}"
    f"            const bool changed ={nl}"
    f"                !m_displayMonitors.empty() &&{nl}"
    f"                (monitors.size() != m_displayMonitors.size() ||{nl}"
    f"                 !std::equal(monitors.begin(), monitors.end(),{nl}"
    f"                             m_displayMonitors.begin(),{nl}"
    f"                             [](const MonitorEntry& a, const MonitorEntry& b) {{{nl}"
    f"                                 return a.device == b.device &&{nl}"
    f"                                        a.handle == b.handle &&{nl}"
    f"                                        EqualRect(&a.rect, &b.rect);{nl}"
    f"                             }}));{nl}"
    f"            m_displayMonitors = monitors;{nl}"
    f"            if (changed) {{{nl}"
    f"                PostMessage(FindTaskbarWnd(), DisplayChangedMessage(), 0, 0);{nl}"
    f"                if (g_settings.islandAllMonitors || m_notchCount > 0) {{{nl}"
    f"                    RestartIslandSoon();{nl}"
    f"                    return;{nl}"
    f"                }}{nl}"
    f"                m_control.ReloadControls();{nl}"
    f"                Relayout();{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    // On the monitor it should be on (another one chosen, unplugged...).{nl}"
    f"    CheckMonitor();{nl}"
    f"    CheckShown();{nl}"
    f"    CheckFocusedApp();{nl}"
    f"    // (Also hidden over a full-screen app: an alarm rings, a timer ends.){nl}"
    f"    CheckTimer();{nl}"
    f"    if (m_main) {{{nl}"
    f"        if (slowTick) CheckMagnifierStarted();{nl}"
    f"        // (Not taken yet: Explorer starting again.){nl}"
    f"        TellExplorerProgress();{nl}"
    f"    }}",
    "Opt3_IslandTickCoalesceAndThrottle"
)

text = replace_exact(
    text,
    f"    // Everything drawn, as a key: nothing to do if it didn't change.{nl}"
    f"    std::wstring key ={nl}"
    f"        std::to_wstring(m_size.cx) + L\"|\" + std::to_wstring(m_position.x) +",
    f"    // Everything drawn, as a key: nothing to do if it didn't change.{nl}"
    f"    std::wstring key;{nl}"
    f"    key.reserve(640);{nl}"
    f"    key += std::to_wstring(m_size.cx) + L\"|\" + std::to_wstring(m_position.x) +",
    "Opt3_IslandRenderKeyReserve"
)

# ==============================================================================
# Opt3 Pillar 3: DirectComposition GPU rendering for Island pills & placed banner
# ==============================================================================
text = replace_exact(
    text,
    f"    LayeredCanvas m_canvas;{nl}"
    f"    winrt::com_ptr<IDWriteTextFormat> m_iconFormat;",
    f"    LayeredCanvas m_canvas;{nl}"
    f"    unsigned m_slowTick = 0;{nl}"
    f"    bool m_useGpu = false;{nl}"
    f"    unsigned m_gpuGen = 0;{nl}"
    f"    winrt::com_ptr<IDCompositionTarget> m_gpuDcompTarget;{nl}"
    f"    winrt::com_ptr<IDCompositionVisual> m_gpuVisual;{nl}"
    f"    winrt::com_ptr<IDXGISwapChain1> m_gpuSwapChain;{nl}"
    f"    winrt::com_ptr<ID2D1Bitmap1> m_gpuTargetBitmap;{nl}"
    f"    int m_gpuSwapW = 0;{nl}"
    f"    int m_gpuSwapH = 0;{nl}"
    f"    POINT m_gpuPlacedPos{{}};{nl}"
    f"    SIZE m_gpuPlacedSize{{}};{nl}"
    f"    bool m_gpuPlaced = false;{nl}"
    f"    bool m_gpuVisible = false;{nl}"
    f"    winrt::com_ptr<IDCompositionTarget> m_bannerGpuDcompTarget;{nl}"
    f"    winrt::com_ptr<IDCompositionVisual> m_bannerGpuVisual;{nl}"
    f"    winrt::com_ptr<IDXGISwapChain1> m_bannerGpuSwapChain;{nl}"
    f"    winrt::com_ptr<ID2D1Bitmap1> m_bannerGpuBitmap;{nl}"
    f"    int m_bannerGpuW = 0;{nl}"
    f"    int m_bannerGpuH = 0;{nl}"
    f"    POINT m_bannerGpuPos{{}};{nl}"
    f"    SIZE m_bannerGpuSize{{}};{nl}"
    f"    bool m_bannerGpuPlaced = false;{nl}"
    f"    ID2D1RenderTarget* IslandTarget() const {{{nl}"
    f"        if (m_useGpu) {{{nl}"
    f"            if (auto* gpu = PanelGpuDevice()) return gpu->d2dCtx.get();{nl}"
    f"        }}{nl}"
    f"        return m_canvas.target.get();{nl}"
    f"    }}{nl}"
    f"    bool EnsureIslandGpuSurface(SIZE size) {{{nl}"
    f"        SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"        if (!gpu || !m_hwnd) return false;{nl}"
    f"        if (m_gpuGen != g_panelGpuGen) {{{nl}"
    f"            m_gpuTargetBitmap = nullptr;{nl}"
    f"            m_gpuSwapChain = nullptr;{nl}"
    f"            m_gpuVisual = nullptr;{nl}"
    f"            m_gpuDcompTarget = nullptr;{nl}"
    f"            m_gpuSwapW = m_gpuSwapH = 0;{nl}"
    f"            m_gpuPlaced = false;{nl}"
    f"            m_appBitmaps.clear();{nl}"
    f"            m_trayBitmaps.clear();{nl}"
    f"            m_mediaCover = nullptr;{nl}"
    f"            m_mediaCoverBefore = nullptr;{nl}"
    f"            m_bannerImage = nullptr;{nl}"
    f"            m_bannerImagePath.clear();{nl}"
    f"            m_fillGlow = nullptr;{nl}"
    f"            m_pillFadeShape = nullptr;{nl}"
    f"            m_viceNeon = {{}};{nl}"
    f"            m_gpuGen = g_panelGpuGen;{nl}"
    f"        }}{nl}"
    f"        if (!m_gpuDcompTarget) {{{nl}"
    f"            if (FAILED(gpu->dcompDevice->CreateTargetForHwnd(m_hwnd, TRUE, m_gpuDcompTarget.put()))) return false;{nl}"
    f"            if (FAILED(gpu->dcompDevice->CreateVisual(m_gpuVisual.put()))) return false;{nl}"
    f"            if (FAILED(m_gpuDcompTarget->SetRoot(m_gpuVisual.get()))) return false;{nl}"
    f"        }}{nl}"
    f"        const int w = std::max(1, (int)size.cx);{nl}"
    f"        const int h = std::max(1, (int)size.cy);{nl}"
    f"        const int needW = std::max(64, (w + 63) & ~63);{nl}"
    f"        const int needH = std::max(32, (h + 31) & ~31);{nl}"
    f"        if (m_gpuSwapChain && needW <= m_gpuSwapW && needH <= m_gpuSwapH &&{nl}"
    f"            !(m_gpuSwapW > needW * 2 && m_gpuSwapW > 256) &&{nl}"
    f"            !(m_gpuSwapH > needH * 2 && m_gpuSwapH > 128) &&{nl}"
    f"            m_gpuTargetBitmap) {{{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        m_gpuTargetBitmap = nullptr;{nl}"
    f"        if (!m_gpuSwapChain) {{{nl}"
    f"            DXGI_SWAP_CHAIN_DESC1 sd{{}};{nl}"
    f"            sd.Width = (UINT)needW;{nl}"
    f"            sd.Height = (UINT)needH;{nl}"
    f"            sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;{nl}"
    f"            sd.SampleDesc.Count = 1;{nl}"
    f"            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;{nl}"
    f"            sd.BufferCount = 2;{nl}"
    f"            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;{nl}"
    f"            sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;{nl}"
    f"            if (FAILED(gpu->dxgiFactory->CreateSwapChainForComposition({nl}"
    f"                    gpu->d3dDevice.get(), &sd, nullptr, m_gpuSwapChain.put()))) {{{nl}"
    f"                return false;{nl}"
    f"            }}{nl}"
    f"            m_gpuVisual->SetContent(m_gpuSwapChain.get());{nl}"
    f"        }} else {{{nl}"
    f"            if (FAILED(m_gpuSwapChain->ResizeBuffers(2, (UINT)needW, (UINT)needH,{nl}"
    f"                                                     DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {{{nl}"
    f"                m_gpuSwapChain = nullptr;{nl}"
    f"                return false;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        winrt::com_ptr<IDXGISurface> surface;{nl}"
    f"        if (FAILED(m_gpuSwapChain->GetBuffer(0, __uuidof(IDXGISurface), surface.put_void()))) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1({nl}"
    f"            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,{nl}"
    f"            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),{nl}"
    f"            96.0f, 96.0f);{nl}"
    f"        if (FAILED(gpu->d2dCtx->CreateBitmapFromDxgiSurface(surface.get(), &bp, m_gpuTargetBitmap.put()))) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        m_gpuSwapW = needW;{nl}"
    f"        m_gpuSwapH = needH;{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    void ReleaseIslandGpuSurface(bool destroyTarget = false) {{{nl}"
    f"        if (g_panelGpu && g_panelGpu->d2dCtx) {{{nl}"
    f"            g_panelGpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"        }}{nl}"
    f"        m_gpuTargetBitmap = nullptr;{nl}"
    f"        m_gpuSwapChain = nullptr;{nl}"
    f"        m_gpuSwapW = m_gpuSwapH = 0;{nl}"
    f"        m_gpuPlaced = false;{nl}"
    f"        m_gpuVisible = false;{nl}"
    f"        if (m_gpuVisual) m_gpuVisual->SetContent(nullptr);{nl}"
    f"        if (destroyTarget) {{{nl}"
    f"            if (m_gpuDcompTarget) m_gpuDcompTarget->SetRoot(nullptr);{nl}"
    f"            m_gpuVisual = nullptr;{nl}"
    f"            m_gpuDcompTarget = nullptr;{nl}"
    f"        }}{nl}"
    f"        if (g_panelGpu && g_panelGpu->dcompDevice) {{{nl}"
    f"            g_panelGpu->dcompDevice->Commit();{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    bool EnsureBannerGpuSurface(SIZE size) {{{nl}"
    f"        SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"        if (!gpu || !m_bannerWnd) return false;{nl}"
    f"        if (!m_bannerGpuDcompTarget) {{{nl}"
    f"            if (FAILED(gpu->dcompDevice->CreateTargetForHwnd(m_bannerWnd, TRUE, m_bannerGpuDcompTarget.put()))) return false;{nl}"
    f"            if (FAILED(gpu->dcompDevice->CreateVisual(m_bannerGpuVisual.put()))) return false;{nl}"
    f"            if (FAILED(m_bannerGpuDcompTarget->SetRoot(m_bannerGpuVisual.get()))) return false;{nl}"
    f"        }}{nl}"
    f"        const int w = std::max(1, (int)size.cx);{nl}"
    f"        const int h = std::max(1, (int)size.cy);{nl}"
    f"        const int needW = std::max(64, (w + 63) & ~63);{nl}"
    f"        const int needH = std::max(32, (h + 31) & ~31);{nl}"
    f"        if (m_bannerGpuSwapChain && needW <= m_bannerGpuW && needH <= m_bannerGpuH && m_bannerGpuBitmap) {{{nl}"
    f"            return true;{nl}"
    f"        }}{nl}"
    f"        m_bannerGpuBitmap = nullptr;{nl}"
    f"        if (!m_bannerGpuSwapChain) {{{nl}"
    f"            DXGI_SWAP_CHAIN_DESC1 sd{{}};{nl}"
    f"            sd.Width = (UINT)needW;{nl}"
    f"            sd.Height = (UINT)needH;{nl}"
    f"            sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;{nl}"
    f"            sd.SampleDesc.Count = 1;{nl}"
    f"            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;{nl}"
    f"            sd.BufferCount = 2;{nl}"
    f"            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;{nl}"
    f"            sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;{nl}"
    f"            if (FAILED(gpu->dxgiFactory->CreateSwapChainForComposition({nl}"
    f"                    gpu->d3dDevice.get(), &sd, nullptr, m_bannerGpuSwapChain.put()))) {{{nl}"
    f"                return false;{nl}"
    f"            }}{nl}"
    f"            m_bannerGpuVisual->SetContent(m_bannerGpuSwapChain.get());{nl}"
    f"        }} else {{{nl}"
    f"            if (FAILED(m_bannerGpuSwapChain->ResizeBuffers(2, (UINT)needW, (UINT)needH,{nl}"
    f"                                                           DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {{{nl}"
    f"                m_bannerGpuSwapChain = nullptr;{nl}"
    f"                return false;{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        winrt::com_ptr<IDXGISurface> surface;{nl}"
    f"        if (FAILED(m_bannerGpuSwapChain->GetBuffer(0, __uuidof(IDXGISurface), surface.put_void()))) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1({nl}"
    f"            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,{nl}"
    f"            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),{nl}"
    f"            96.0f, 96.0f);{nl}"
    f"        if (FAILED(gpu->d2dCtx->CreateBitmapFromDxgiSurface(surface.get(), &bp, m_bannerGpuBitmap.put()))) {{{nl}"
    f"            return false;{nl}"
    f"        }}{nl}"
    f"        m_bannerGpuW = needW;{nl}"
    f"        m_bannerGpuH = needH;{nl}"
    f"        return true;{nl}"
    f"    }}{nl}"
    f"    void ReleaseBannerGpuSurface(bool destroyTarget = false) {{{nl}"
    f"        if (g_panelGpu && g_panelGpu->d2dCtx) {{{nl}"
    f"            g_panelGpu->d2dCtx->SetTarget(nullptr);{nl}"
    f"        }}{nl}"
    f"        m_bannerGpuBitmap = nullptr;{nl}"
    f"        m_bannerGpuSwapChain = nullptr;{nl}"
    f"        m_bannerGpuW = m_bannerGpuH = 0;{nl}"
    f"        m_bannerGpuPlaced = false;{nl}"
    f"        if (m_bannerGpuVisual) m_bannerGpuVisual->SetContent(nullptr);{nl}"
    f"        if (destroyTarget) {{{nl}"
    f"            if (m_bannerGpuDcompTarget) m_bannerGpuDcompTarget->SetRoot(nullptr);{nl}"
    f"            m_bannerGpuVisual = nullptr;{nl}"
    f"            m_bannerGpuDcompTarget = nullptr;{nl}"
    f"        }}{nl}"
    f"        if (g_panelGpu && g_panelGpu->dcompDevice) {{{nl}"
    f"            g_panelGpu->dcompDevice->Commit();{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<IDWriteTextFormat> m_iconFormat;",
    "Opt3_IslandGpuMembersAndHelpers"
)

text = replace_exact(
    text,
    f"    m_hwnd = CreateWindowEx({nl}"
    f"        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,{nl}"
    f"        kIslandClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_module,{nl}"
    f"        nullptr);",
    f"    m_useGpu = (PanelGpuDevice() != nullptr);{nl}"
    f"    m_gpuGen = g_panelGpuGen;{nl}"
    f"    m_hwnd = CreateWindowEx({nl}"
    f"        (m_useGpu ? WS_EX_NOREDIRECTIONBITMAP : WS_EX_LAYERED) | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,{nl}"
    f"        kIslandClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_module,{nl}"
    f"        nullptr);",
    "Opt3_IslandCreateWindowExStyle"
)

text = replace_exact(
    text,
    f"    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,{nl}"
    f"                                 m_d2d.put())) ||{nl}"
    f"        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,{nl}"
    f"                                   __uuidof(IDWriteFactory),{nl}"
    f"                                   (IUnknown**)m_dwrite.put())) ||{nl}"
    f"        !m_canvas.Create(m_d2d.get())) {{{nl}"
    f"        IslandLog(L\"Direct2D/DirectWrite failed\");{nl}"
    f"        return false;{nl}"
    f"    }}",
    f"    if (m_useGpu) {{{nl}"
    f"        m_d2d.copy_from(PanelGpuDevice()->d2dFactory.get());{nl}"
    f"    }}{nl}"
    f"    if ((!m_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,{nl}"
    f"                                            m_d2d.put()))) ||{nl}"
    f"        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,{nl}"
    f"                                   __uuidof(IDWriteFactory),{nl}"
    f"                                   (IUnknown**)m_dwrite.put())) ||{nl}"
    f"        (!m_useGpu && !m_canvas.Create(m_d2d.get()))) {{{nl}"
    f"        IslandLog(L\"Direct2D/DirectWrite failed\");{nl}"
    f"        return false;{nl}"
    f"    }}",
    "Opt3_IslandCreateShareD2DFactory"
)

text = replace_exact(
    text,
    f"    m_bannerLiquid.Destroy();{nl}"
    f"    StopCareWatch();",
    f"    ReleaseIslandGpuSurface(true);{nl}"
    f"    ReleaseBannerGpuSurface(true);{nl}"
    f"    m_bannerLiquid.Destroy();{nl}"
    f"    StopCareWatch();",
    "Opt3_IslandDestroyReleaseGpu"
)

# Route Island bitmap/target lookups through IslandTarget()
text = replace_exact(
    text,
    f"    if (m_mediaShown.thumbnail.empty() || !m_wic || !m_canvas.target) {{{nl}"
    f"        return nullptr;{nl}"
    f"    }}",
    f"    ID2D1RenderTarget* mediaRt = IslandTarget();{nl}"
    f"    if (m_mediaShown.thumbnail.empty() || !m_wic || !mediaRt) {{{nl}"
    f"        return nullptr;{nl}"
    f"    }}",
    "Opt3_MediaThumbCheckTarget"
)
text = replace_exact(
    text,
    f"        m_canvas.target->CreateBitmapFromWicBitmap(converter.get(), nullptr,{nl}"
    f"                                                   m_mediaCover.put());",
    f"        mediaRt->CreateBitmapFromWicBitmap(converter.get(), nullptr,{nl}"
    f"                                           m_mediaCover.put());",
    "Opt3_MediaThumbCreateBitmap"
)
text = replace_exact(
    text,
    f"ID2D1Bitmap* Island::GetBannerImage() {{{nl}"
    f"    if (m_banner.image.empty() || !m_wic || !m_canvas.target) {{{nl}"
    f"        return nullptr;{nl}"
    f"    }}",
    f"ID2D1Bitmap* Island::GetBannerImage() {{{nl}"
    f"    ID2D1RenderTarget* banRt = IslandTarget();{nl}"
    f"    if (m_banner.image.empty() || !m_wic || !banRt) {{{nl}"
    f"        return nullptr;{nl}"
    f"    }}",
    "Opt3_BannerImgCheckTarget"
)
text = replace_exact(
    text,
    f"        m_bannerImage ={nl}"
    f"            WicToD2DBitmap(m_canvas.target.get(), m_wic.get(), frame.get());",
    f"        m_bannerImage ={nl}"
    f"            WicToD2DBitmap(banRt, m_wic.get(), frame.get());",
    "Opt3_BannerImgCreateBitmap"
)
text = replace_exact(
    text,
    f"    return KeptAppIconFor(m_appBitmaps, m_canvas.target.get(), m_wic.get(),",
    f"    return KeptAppIconFor(m_appBitmaps, IslandTarget(), m_wic.get(),",
    "Opt3_GetAppBitmapTarget"
)
text = replace_exact(
    text,
    f"    return TrayIconBitmap(m_trayBitmaps, m_canvas.target.get(), m_wic.get(),",
    f"    return TrayIconBitmap(m_trayBitmaps, IslandTarget(), m_wic.get(),",
    "Opt3_GetTrayBitmapTarget"
)
text = replace_exact(
    text,
    f"    // (Its icon read now, not while drawing a frame.){nl}"
    f"    if (m_canvas.target) {{{nl}"
    f"        GetAppBitmap(m_focusKey);{nl}"
    f"    }}",
    f"    // (Its icon read now, not while drawing a frame.){nl}"
    f"    if (IslandTarget()) {{{nl}"
    f"        GetAppBitmap(m_focusKey);{nl}"
    f"    }}",
    "Opt3_OnFocusChangedTarget"
)
text = replace_exact(
    text,
    f"        const bool own = target == m_canvas.target.get();",
    f"        const bool own = target == IslandTarget();",
    "Opt3_FillGlowOwnTarget"
)

# Lazy-create m_canvas only when Pet floating layered window is actually used
text = replace_exact(
    text,
    f"    if (!m_canvas.Begin({{box.right - box.left, box.bottom - box.top}}, 2)) {{",
    f"    if (!m_canvas.target && m_d2d) m_canvas.Create(m_d2d.get());{nl}"
    f"    if (!m_canvas.Begin({{box.right - box.left, box.bottom - box.top}}, 2)) {{",
    "Opt3_PetWindowLazyCanvas"
)

# DirectComposition GPU path for Island::RenderPlacedBanner()
text = replace_exact(
    text,
    f"    if (!BannerPlaced() || m_bannerAmount <= 0.01 || m_away) {{{nl}"
    f"        if (m_bannerWnd && IsWindowVisible(m_bannerWnd)) {{{nl}"
    f"            ShowWindow(m_bannerWnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        m_bannerLiquid.Hide();{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (!m_bannerWnd) {{{nl}"
    f"        m_bannerWnd = CreateWindowEx({nl}"
    f"            WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,{nl}"
    f"            kBannerClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,{nl}"
    f"            g_module, nullptr);{nl}"
    f"        if (!m_bannerWnd) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        SetWindowLongPtr(m_bannerWnd, GWLP_USERDATA, (LONG_PTR)this);{nl}"
    f"    }}{nl}"
    f"    const D2D1_RECT_F rect = BannerRect();{nl}"
    f"    // (A pixel around it for its antialiased edge.){nl}"
    f"    const POINT at{{m_position.x + (LONG)std::floor(rect.left) - 1,{nl}"
    f"                   m_position.y + (LONG)std::floor(rect.top) - 1}};{nl}"
    f"    const SIZE size{{{nl}"
    f"        (LONG)std::ceil(rect.right) - (LONG)std::floor(rect.left) + 2,{nl}"
    f"        (LONG)std::ceil(rect.bottom) - (LONG)std::floor(rect.top) + 2}};{nl}"
    f"    if (!m_canvas.Begin(size, 1)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    m_bannerWndAt = at;{nl}"
    f"    ID2D1RenderTarget* target = m_canvas.target.get();{nl}"
    f"    target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"        (float)(m_position.x - at.x), (float)(m_position.y - at.y)));{nl}"
    f"    // Over the Liquid Glass (once it shows), as the banner out of the{nl}"
    f"    // pill over the island's (#8873): only taking the mouse, the glass has{nl}"
    f"    // the color and the bright edge.{nl}"
    f"    const bool liquid = LiquidGlassOn();{nl}"
    f"    const bool overLiquid = liquid && m_bannerLiquid.Shown();{nl}"
    f"    const float radius = std::min({nl}"
    f"        BannerRadius(),{nl}"
    f"        std::min(rect.bottom - rect.top, rect.right - rect.left) / 2);{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    brush.copy_from(m_canvas.SolidBrush({nl}"
    f"        overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"    if (brush) {{{nl}"
    f"        target->FillRoundedRectangle({{rect, radius, radius}}, brush.get());{nl}"
    f"        if (!overLiquid) {{{nl}"
    f"            brush->SetColor(Fg(0.10f * EdgeAmount()));{nl}"
    f"            DrawInsetEdge(target, rect, radius, brush.get());{nl}"
    f"        }}{nl}"
    f"        // (On the banner's own canvas: not the island's area for its{nl}"
    f"        // flow-only frames, see m_neonArea.){nl}"
    f"        const RECT neonKept = m_neonArea;{nl}"
    f"        DrawViceEdge(target, rect, radius, nullptr, ViceAmount());{nl}"
    f"        m_neonArea = neonKept;{nl}"
    f"        const float contents ={nl}"
    f"            (float)std::clamp((m_bannerAmount - 0.45) / 0.55, 0.0, 1.0) *{nl}"
    f"            (1 - (float)std::clamp(m_bannerSwap, 0.0, 1.0));{nl}"
    f"        if (contents > 0.01f) {{{nl}"
    f"            DrawBannerContents(target, brush.get(), contents);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    const float fade ={nl}"
    f"        std::clamp((float)m_bannerAmount * 2, 0.0f, 1.0f) * AppearFade();{nl}"
    f"    if (m_canvas.End(m_bannerWnd, at, fade) && !IsWindowVisible(m_bannerWnd)) {{{nl}"
    f"        SetWindowPos(m_bannerWnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);{nl}"
    f"    }}",
    f"    if (!BannerPlaced() || m_bannerAmount <= 0.01 || m_away) {{{nl}"
    f"        if (m_bannerWnd && IsWindowVisible(m_bannerWnd)) {{{nl}"
    f"            ShowWindow(m_bannerWnd, SW_HIDE);{nl}"
    f"        }}{nl}"
    f"        if (m_useGpu) ReleaseBannerGpuSurface(false);{nl}"
    f"        m_bannerLiquid.Hide();{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    if (!m_bannerWnd) {{{nl}"
    f"        m_bannerWnd = CreateWindowEx({nl}"
    f"            (m_useGpu ? WS_EX_NOREDIRECTIONBITMAP : WS_EX_LAYERED) | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,{nl}"
    f"            kBannerClassName, L\"\", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,{nl}"
    f"            g_module, nullptr);{nl}"
    f"        if (!m_bannerWnd) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        SetWindowLongPtr(m_bannerWnd, GWLP_USERDATA, (LONG_PTR)this);{nl}"
    f"    }}{nl}"
    f"    const D2D1_RECT_F rect = BannerRect();{nl}"
    f"    // (A pixel around it for its antialiased edge.){nl}"
    f"    const POINT at{{m_position.x + (LONG)std::floor(rect.left) - 1,{nl}"
    f"                   m_position.y + (LONG)std::floor(rect.top) - 1}};{nl}"
    f"    const SIZE size{{{nl}"
    f"        (LONG)std::ceil(rect.right) - (LONG)std::floor(rect.left) + 2,{nl}"
    f"        (LONG)std::ceil(rect.bottom) - (LONG)std::floor(rect.top) + 2}};{nl}"
    f"    m_bannerWndAt = at;{nl}"
    f"    const bool liquid = LiquidGlassOn();{nl}"
    f"    const bool overLiquid = liquid && m_bannerLiquid.Shown();{nl}"
    f"    const float radius = std::min({nl}"
    f"        BannerRadius(),{nl}"
    f"        std::min(rect.bottom - rect.top, rect.right - rect.left) / 2);{nl}"
    f"    const float fade ={nl}"
    f"        std::clamp((float)m_bannerAmount * 2, 0.0f, 1.0f) * AppearFade();{nl}"
    f"    if (m_useGpu) {{{nl}"
    f"        SharedPanelGpu* gpu = PanelGpuDevice();{nl}"
    f"        if (!gpu || !EnsureBannerGpuSurface(size)) return;{nl}"
    f"        const bool needPlace = !m_bannerGpuPlaced || !IsWindowVisible(m_bannerWnd) ||{nl}"
    f"                               m_bannerGpuPos.x != at.x || m_bannerGpuPos.y != at.y ||{nl}"
    f"                               m_bannerGpuSize.cx != size.cx || m_bannerGpuSize.cy != size.cy;{nl}"
    f"        if (needPlace) {{{nl}"
    f"            SetWindowPos(m_bannerWnd, HWND_TOPMOST, at.x, at.y, size.cx, size.cy,{nl}"
    f"                         SWP_NOACTIVATE | SWP_SHOWWINDOW);{nl}"
    f"            m_bannerGpuPos = at;{nl}"
    f"            m_bannerGpuSize = size;{nl}"
    f"            m_bannerGpuPlaced = true;{nl}"
    f"        }}{nl}"
    f"        auto* ctx = gpu->d2dCtx.get();{nl}"
    f"        ctx->SetTarget(m_bannerGpuBitmap.get());{nl}"
    f"        ctx->BeginDraw();{nl}"
    f"        ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"        ctx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"        const bool pushedFade = (fade < 0.995f);{nl}"
    f"        if (pushedFade) {{{nl}"
    f"            ctx->PushLayer(D2D1::LayerParameters(D2D1::RectF(0, 0, (float)size.cx, (float)size.cy), nullptr, D2D1_ANTIALIAS_MODE_ALIASED, D2D1::IdentityMatrix(), fade), nullptr);{nl}"
    f"        }}{nl}"
    f"        ctx->SetTransform(D2D1::Matrix3x2F::Translation((float)(m_position.x - at.x), (float)(m_position.y - at.y)));{nl}"
    f"        if (ID2D1SolidColorBrush* br = gpu->SolidBrush(overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1))) {{{nl}"
    f"            ctx->FillRoundedRectangle({{rect, radius, radius}}, br);{nl}"
    f"            if (!overLiquid) {{{nl}"
    f"                br->SetColor(Fg(0.10f * EdgeAmount()));{nl}"
    f"                DrawInsetEdge(ctx, rect, radius, br);{nl}"
    f"            }}{nl}"
    f"            const RECT neonKept = m_neonArea;{nl}"
    f"            DrawViceEdge(ctx, rect, radius, nullptr, ViceAmount());{nl}"
    f"            m_neonArea = neonKept;{nl}"
    f"            const float contents ={nl}"
    f"                (float)std::clamp((m_bannerAmount - 0.45) / 0.55, 0.0, 1.0) *{nl}"
    f"                (1 - (float)std::clamp(m_bannerSwap, 0.0, 1.0));{nl}"
    f"            if (contents > 0.01f) {{{nl}"
    f"                DrawBannerContents(ctx, br, contents);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        ctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"        if (pushedFade) ctx->PopLayer();{nl}"
    f"        const HRESULT bhr = ctx->EndDraw();{nl}"
    f"        ctx->SetTarget(nullptr);{nl}"
    f"        if (SUCCEEDED(bhr)) {{{nl}"
    f"            const HRESULT phr = m_bannerGpuSwapChain->Present(0, 0);{nl}"
    f"            if (SUCCEEDED(phr)) gpu->dcompDevice->Commit();{nl}"
    f"        }} else if (bhr == (HRESULT)D2DERR_RECREATE_TARGET) {{{nl}"
    f"            ReleaseBannerGpuSurface(true);{nl}"
    f"        }}{nl}"
    f"    }} else {{{nl}"
    f"        if (!m_canvas.Begin(size, 1)) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        ID2D1RenderTarget* target = m_canvas.target.get();{nl}"
    f"        target->SetTransform(D2D1::Matrix3x2F::Translation({nl}"
    f"            (float)(m_position.x - at.x), (float)(m_position.y - at.y)));{nl}"
    f"        winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"        brush.copy_from(m_canvas.SolidBrush({nl}"
    f"            overLiquid ? D2D1::ColorF(0, 0, 0, 1.0f / 255) : Bg(1)));{nl}"
    f"        if (brush) {{{nl}"
    f"            target->FillRoundedRectangle({{rect, radius, radius}}, brush.get());{nl}"
    f"            if (!overLiquid) {{{nl}"
    f"                brush->SetColor(Fg(0.10f * EdgeAmount()));{nl}"
    f"                DrawInsetEdge(target, rect, radius, brush.get());{nl}"
    f"            }}{nl}"
    f"            const RECT neonKept = m_neonArea;{nl}"
    f"            DrawViceEdge(target, rect, radius, nullptr, ViceAmount());{nl}"
    f"            m_neonArea = neonKept;{nl}"
    f"            const float contents ={nl}"
    f"                (float)std::clamp((m_bannerAmount - 0.45) / 0.55, 0.0, 1.0) *{nl}"
    f"                (1 - (float)std::clamp(m_bannerSwap, 0.0, 1.0));{nl}"
    f"            if (contents > 0.01f) {{{nl}"
    f"                DrawBannerContents(target, brush.get(), contents);{nl}"
    f"            }}{nl}"
    f"        }}{nl}"
    f"        if (m_canvas.End(m_bannerWnd, at, fade) && !IsWindowVisible(m_bannerWnd)) {{{nl}"
    f"            SetWindowPos(m_bannerWnd, HWND_TOPMOST, 0, 0, 0, 0,{nl}"
    f"                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);{nl}"
    f"        }}{nl}"
    f"    }}",
    "Opt3_IslandPlacedBannerGpu"
)

# DirectComposition GPU path for Island::Render(bool force)
text = replace_exact(
    text,
    f"    if (!m_canvas.Begin(m_size, 0, partial ? &changed : nullptr)) {{{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    m_drawnKey = key;{nl}"
    f"    m_drawnPet = petKey;{nl}"
    f"    m_drawnFlow = flowKey;{nl}"
    f"    // (Her picture alone redraws only where she is: the neon stays drawn.){nl}"
    f"    if (!petOnly) {{{nl}"
    f"        m_viceDrawn = false;{nl}"
    f"    }}{nl}"
    f"    const RECT petBefore = m_petArea;{nl}"
    f"    const int petKindsBefore = m_petKinds;{nl}"
    f"    const RECT neonBefore = m_neonArea;{nl}"
    f"    m_petArea = {{}};{nl}"
    f"    m_petKinds = 0;{nl}"
    f"    m_neonArea = {{}};{nl}"
    f"    // (A title scrolling says so as it's drawn; kept while nothing's drawn,{nl}"
    f"    // in its pauses.){nl}"
    f"    m_mediaMarquee = false;{nl}"
    f"    m_bannerMarquee = false;{nl}"
    f"    auto* target = m_canvas.target.get();{nl}"
    f"    const float scale = m_scale;{nl}"
    f"    const float iconScale = IconScale();{nl}{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    // Opaque (only the glass theme lets what's behind show, by its own{nl}"
    f"    // opacity).{nl}"
    f"    brush.copy_from(m_canvas.SolidBrush(Bg(1)));",
    f"    const float islandOpacity = m_away ? 0.0f : (m_bar ? (float)std::clamp(m_appear, 0.0, 1.0) : AppearFade());{nl}"
    f"    ID2D1RenderTarget* target = nullptr;{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    SharedPanelGpu* islandGpu = nullptr;{nl}"
    f"    bool gpuFadePushed = false;{nl}"
    f"    if (m_useGpu) {{{nl}"
    f"        if (m_away || islandOpacity <= 0.001f) {{{nl}"
    f"            if (m_gpuVisible && m_hwnd) {{{nl}"
    f"                ShowWindow(m_hwnd, SW_HIDE);{nl}"
    f"                m_gpuVisible = false;{nl}"
    f"            }}{nl}"
    f"            m_drawnKey = key;{nl}"
    f"            m_drawnPet = petKey;{nl}"
    f"            m_drawnFlow = flowKey;{nl}"
    f"            m_drawnAway = m_away;{nl}"
    f"            m_liquid.Hide();{nl}"
    f"            RenderPlacedBanner();{nl}"
    f"            RenderPetWindow();{nl}"
    f"            RenderLyricsWindow();{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        islandGpu = PanelGpuDevice();{nl}"
    f"        if (!islandGpu || !EnsureIslandGpuSurface(m_size)) return;{nl}"
    f"        const bool needPlace = !m_gpuVisible || !m_gpuPlaced ||{nl}"
    f"                               m_gpuPlacedPos.x != m_position.x || m_gpuPlacedPos.y != m_position.y ||{nl}"
    f"                               m_gpuPlacedSize.cx != m_size.cx || m_gpuPlacedSize.cy != m_size.cy;{nl}"
    f"        if (needPlace) {{{nl}"
    f"            SetWindowPos(m_hwnd, HWND_TOPMOST, m_position.x, m_position.y, m_size.cx, m_size.cy,{nl}"
    f"                         SWP_NOACTIVATE | (m_gpuVisible ? 0 : SWP_SHOWWINDOW));{nl}"
    f"            m_gpuPlacedPos = m_position;{nl}"
    f"            m_gpuPlacedSize = m_size;{nl}"
    f"            m_gpuPlaced = true;{nl}"
    f"            m_gpuVisible = true;{nl}"
    f"        }}{nl}"
    f"        auto* gctx = islandGpu->d2dCtx.get();{nl}"
    f"        gctx->SetTarget(m_gpuTargetBitmap.get());{nl}"
    f"        gctx->BeginDraw();{nl}"
    f"        gctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"        gctx->Clear(D2D1::ColorF(0, 0, 0, 0));{nl}"
    f"        if (islandOpacity < 0.995f) {{{nl}"
    f"            gctx->PushLayer(D2D1::LayerParameters(D2D1::RectF(0, 0, (float)m_size.cx, (float)m_size.cy), nullptr, D2D1_ANTIALIAS_MODE_ALIASED, D2D1::IdentityMatrix(), islandOpacity), nullptr);{nl}"
    f"            gpuFadePushed = true;{nl}"
    f"        }}{nl}"
    f"        target = gctx;{nl}"
    f"        brush.copy_from(islandGpu->SolidBrush(Bg(1)));{nl}"
    f"    }} else {{{nl}"
    f"        if (!m_canvas.Begin(m_size, 0, partial ? &changed : nullptr)) {{{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        target = m_canvas.target.get();{nl}"
    f"        brush.copy_from(m_canvas.SolidBrush(Bg(1)));{nl}"
    f"    }}{nl}"
    f"    m_drawnKey = key;{nl}"
    f"    m_drawnPet = petKey;{nl}"
    f"    m_drawnFlow = flowKey;{nl}"
    f"    // (Her picture alone redraws only where she is: the neon stays drawn.){nl}"
    f"    if (!petOnly || m_useGpu) {{{nl}"
    f"        m_viceDrawn = false;{nl}"
    f"    }}{nl}"
    f"    const RECT petBefore = m_petArea;{nl}"
    f"    const int petKindsBefore = m_petKinds;{nl}"
    f"    const RECT neonBefore = m_neonArea;{nl}"
    f"    m_petArea = {{}};{nl}"
    f"    m_petKinds = 0;{nl}"
    f"    m_neonArea = {{}};{nl}"
    f"    // (A title scrolling says so as it's drawn; kept while nothing's drawn,{nl}"
    f"    // in its pauses.){nl}"
    f"    m_mediaMarquee = false;{nl}"
    f"    m_bannerMarquee = false;{nl}"
    f"    const float scale = m_scale;{nl}"
    f"    const float iconScale = IconScale();",
    "Opt3_IslandRenderGpuBegin"
)

text = replace_exact(
    text,
    f"    if (m_canvas.Partial() &&{nl}"
    f"        (!PetFrameInside(petBefore, petKindsBefore, m_petArea, m_petKinds) ||{nl}"
    f"         !PetFrameInside(neonBefore, 0, m_neonArea, 0))) {{{nl}"
    f"        m_canvas.Finish();{nl}"
    f"        Render(true);{nl}"
    f"        return;{nl}"
    f"    }}{nl}{nl}"
    f"    // Off the screen while away (over a full-screen app). Not drawn: tried{nl}"
    f"    // again next time, even with nothing changed; at once when it failed for{nl}"
    f"    // the smooth way of making pictures smaller, off from now on (#6638).{nl}"
    f"    const bool smoothBefore = !g_plainScaling;{nl}"
    f"    if (!m_canvas.End(m_hwnd, m_away ? POINT{{-32000, -32000}} : m_position,{nl}"
    f"                      m_away ? 0.0f{nl}"
    f"                      : m_bar ? (float)std::clamp(m_appear, 0.0, 1.0){nl}"
    f"                              : AppearFade())) {{{nl}"
    f"        m_drawnKey.clear();{nl}"
    f"        m_drawnAway = false;{nl}"
    f"        if (smoothBefore && g_plainScaling) {{{nl}"
    f"            Render(true);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"    }} else {{{nl}"
    f"        m_drawnAway = m_away;{nl}"
    f"    }}",
    f"    const bool smoothBefore = !g_plainScaling;{nl}"
    f"    if (m_useGpu) {{{nl}"
    f"        auto* gctx = islandGpu->d2dCtx.get();{nl}"
    f"        gctx->SetTransform(D2D1::Matrix3x2F::Identity());{nl}"
    f"        if (gpuFadePushed) gctx->PopLayer();{nl}"
    f"        const HRESULT ghr = gctx->EndDraw();{nl}"
    f"        gctx->SetTarget(nullptr);{nl}"
    f"        const HRESULT phr = SUCCEEDED(ghr) ? m_gpuSwapChain->Present(0, 0) : ghr;{nl}"
    f"        if (SUCCEEDED(phr)) islandGpu->dcompDevice->Commit();{nl}"
    f"        UpdateGpuHitRegion();{nl}"
    f"        if (PlainScalingAfter(ghr)) {{{nl}"
    f"            m_drawnKey.clear();{nl}"
    f"            Render(true);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (ghr == (HRESULT)D2DERR_RECREATE_TARGET ||{nl}"
    f"            phr == DXGI_ERROR_DEVICE_REMOVED ||{nl}"
    f"            phr == DXGI_ERROR_DEVICE_RESET) {{{nl}"
    f"            ReleaseIslandGpuSurface(true);{nl}"
    f"            ReleasePanelGpu();{nl}"
    f"            ResetSharedShellGpu();{nl}"
    f"            OnDrawingDeviceLost();{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        m_drawnAway = m_away;{nl}"
    f"    }} else {{{nl}"
    f"        if (m_canvas.Partial() &&{nl}"
    f"            (!PetFrameInside(petBefore, petKindsBefore, m_petArea, m_petKinds) ||{nl}"
    f"             !PetFrameInside(neonBefore, 0, m_neonArea, 0))) {{{nl}"
    f"            m_canvas.Finish();{nl}"
    f"            Render(true);{nl}"
    f"            return;{nl}"
    f"        }}{nl}"
    f"        if (!m_canvas.End(m_hwnd, m_away ? POINT{{-32000, -32000}} : m_position,{nl}"
    f"                          m_away ? 0.0f{nl}"
    f"                          : m_bar ? (float)std::clamp(m_appear, 0.0, 1.0){nl}"
    f"                                  : AppearFade())) {{{nl}"
    f"            m_drawnKey.clear();{nl}"
    f"            m_drawnAway = false;{nl}"
    f"            if (smoothBefore && g_plainScaling) {{{nl}"
    f"                Render(true);{nl}"
    f"                return;{nl}"
    f"            }}{nl}"
    f"        }} else {{{nl}"
    f"            m_drawnAway = m_away;{nl}"
    f"        }}{nl}"
    f"    }}",
    "Opt3_IslandRenderGpuEnd"
)

# Hit-test pass-through for WS_EX_NOREDIRECTIONBITMAP Island window
text = replace_exact(
    text,
    f"        case WM_MOUSEACTIVATE:{nl}"
    f"            return m_bannerTyping ? MA_ACTIVATE : MA_NOACTIVATE;",
    f"        case WM_NCHITTEST: {{{nl}"
    f"            if (!m_useGpu) return DefWindowProc(hWnd, msg, wParam, lParam);{nl}"
    f"            if (m_away || g_clickThrough) return HTTRANSPARENT;{nl}"
    f"            POINT at{{(short)LOWORD(lParam), (short)HIWORD(lParam)}};{nl}"
    f"            ScreenToClient(hWnd, &at);{nl}"
    f"            auto inR = [&](const D2D1_RECT_F& r, float pad) {{{nl}"
    f"                return at.x >= r.left - pad && at.x <= r.right + pad &&{nl}"
    f"                       at.y >= r.top - pad && at.y <= r.bottom + pad;{nl}"
    f"            }};{nl}"
    f"            const bool collapsed = (!m_bar && m_minimized) || (m_bar && m_barHidden);{nl}"
    f"            const D2D1_RECT_F activePill = (m_gpuPillHitRect.right > m_gpuPillHitRect.left){nl}"
    f"                                               ? m_gpuPillHitRect{nl}"
    f"                                               : (collapsed ? D2D1_RECT_F{{}} : m_pill);{nl}"
    f"            if (activePill.right > activePill.left && inR(activePill, 2.0f)) return HTCLIENT;{nl}"
    f"            if (m_gpuEdgeHitRect.right > m_gpuEdgeHitRect.left && inR(m_gpuEdgeHitRect, 0.0f)) return HTCLIENT;{nl}"
    f"            if (!m_bar && m_gearText.empty() && GearAmount(NowSeconds()) > 0.01f && inR(GearBubbleRect(), 2.0f)) return HTCLIENT;{nl}"
    f"            if (m_bannerAmount > 0.01 && !BannerPlaced() && inR(BannerRect(), 2.0f)) return HTCLIENT;{nl}"
    f"            for (const auto& gs : m_liquidShapes) {{{nl}"
    f"                if (gs.opacity > 0.01f && inR(gs.rect, 1.0f)) return HTCLIENT;{nl}"
    f"            }}{nl}"
    f"            if (!IsRectEmpty(&m_petArea) && PtInRect(&m_petArea, at)) return HTCLIENT;{nl}"
    f"            return HTTRANSPARENT;{nl}"
    f"        }}{nl}{nl}"
    f"        case WM_MOUSEACTIVATE:{nl}"
    f"            return m_bannerTyping ? MA_ACTIVATE : MA_NOACTIVATE;",
    "Opt3_IslandGpuHitTest"
)

idx = text.find(marker)
assert idx != -1, "Could not find Windhawk tool-mod launcher block"
text = text[:idx] + standalone_tail

# Phase 1: Cap TrayIconBitmap cache to prevent unbounded GPU bitmap accumulation
text = replace_exact(
    text,
    f"    cache.push_back({{icon.key, icon.serial, bitmap}});{nl}"
    f"    return bitmap.get();",
    f"    cache.push_back({{icon.key, icon.serial, bitmap}});{nl}"
    f"    while (cache.size() > 64) cache.erase(cache.begin());{nl}"
    f"    return bitmap.get();",
    "P1_CapTrayBitmapCache"
)

# 6c-bis. Export / import of the Island + Dock settings in one file.
_share_code = r'''
// The Island + Dock file (see config_share.h): the island's own lines follow.
PCWSTR ShareText(PCWSTR en, PCWSTR zh, PCWSTR fr) {
    const TextLanguage lang = IslandTextLanguage();
    return (lang == TextLanguage::Chinese || lang == TextLanguage::TraditionalChinese) ? zh : (lang == TextLanguage::French ? fr : en);
}

// This PC's own (screens, files): never exported, never taken from a file.
constexpr PCWSTR kLocalShareKeys[] = {
    L"islandIconFolder", L"islandIconFiles", L"islandWallpaperEnginePick",
    L"islandPetSoundList", L"monitorPlaces", L"islandMonitor"};

std::wstring SharedConfigText() {
    IslandScope scope(MainIsland());
    SaveActiveProfile();
    std::wstring island;
    for (const auto& line : SplitTextLines(WithoutPcPaths(CaptureProfile()))) {
        const bool local = std::any_of(std::begin(kLocalShareKeys), std::end(kLocalShareKeys), [&](PCWSTR k) {
            return line.starts_with(std::wstring(L"s") + k + L"=");
        });
        if (!local && !line.empty()) {
            island += line + L"\n";
        }
    }
    return std::wstring(cfgshare::kHeader) + L"\n" + cfgshare::Serialize(cfgshare::Capture()) + island;
}

// The tray and app-position lists: the export leaves personal entries out, so
// this PC's entries the file doesn't name stay. False: no room for both, keep ours.
bool MergeLocalEntries(const std::wstring& name, std::wstring& value) {
    const bool anchors = name == L"trayAnchors";
    const bool places = name.starts_with(L"appPlaces");
    if (!anchors && !places && name != L"trayPinned" && name != L"trayOrder") {
        return true;
    }
    size_t room = 0;
    for (const auto& kept : kProfileTexts) {
        if (name == kept.name) {
            room = kept.room;
        }
    }
    // What names an entry: the icon, or the app at the line's end.
    auto key = [&](const std::wstring& line) {
        const size_t tab = anchors ? line.find(L'\t') : places ? line.rfind(L'\t') : std::wstring::npos;
        return tab == std::wstring::npos ? line : line.substr(tab + 1);
    };
    std::unordered_set<std::wstring> named;
    std::wstring merged;
    auto add = [&](const std::wstring& line) {
        merged += (merged.empty() ? L"" : L"\n") + line;
    };
    for (const auto& line : SplitTextLines(value)) {
        named.insert(key(line));
        add(line);
    }
    for (const auto& line : SplitTextLines(GetWholeStringValue(name.c_str(), room))) {
        if (!named.count(key(line))) {
            add(line);
        }
    }
    value = std::move(merged);
    return value.size() < room;
}

std::wstring ImportSharedConfig(std::wstring text) {
    if (!text.empty() && text[0] == 0xFEFF) {
        text.erase(0, 1);
    }
    cfgshare::Config config;
    if (!cfgshare::Parse(text, config)) {
        return ShareText(L"Invalid settings file: nothing changed", L"\u8bbe\u7f6e\u6587\u4ef6\u65e0\u6548\uff1a\u672a\u505a\u4efb\u4f55\u66f4\u6539",
                         L"Fichier de r\u00e9glages invalide : rien n'a chang\u00e9");
    }
    IslandScope scope(MainIsland());
    SaveActiveProfile();
    // The current settings first, in the same format.
    WCHAR backup[MAX_PATH] = L"";
    ExpandEnvironmentStrings(L"%LOCALAPPDATA%\\MacIslandDock\\before-import-", backup, ARRAYSIZE(backup));
    SYSTEMTIME now{};
    GetLocalTime(&now);
    swprintf_s(backup + wcslen(backup), ARRAYSIZE(backup) - wcslen(backup), L"%04u%02u%02u-%02u%02u%02u-%03u.txt",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    const std::wstring current = std::wstring(cfgshare::kHeader) + L"\n" +
                                 cfgshare::Serialize(cfgshare::Capture()) + CaptureProfile();
    const std::string bytes = "\xEF\xBB\xBF" + EncodeUtf8(current);
    if (!SaveWhole(backup, bytes.data(), bytes.size())) {
        return ShareText(L"Couldn't back up the current settings: nothing changed",
                         L"\u65e0\u6cd5\u5907\u4efd\u5f53\u524d\u8bbe\u7f6e\uff1a\u672a\u505a\u4efb\u4f55\u66f4\u6539",
                         L"Sauvegarde impossible : rien n'a chang\u00e9");
    }
    std::unordered_map<std::wstring, int> knownNumbers, numbers;
    std::unordered_map<std::wstring, std::wstring> knownTexts, texts;
    ParseProfileLines(CaptureProfile().c_str(), &knownNumbers, &knownTexts);
    ParseProfileLines(config.island.c_str(), &numbers, &texts);
    int leftOut = config.skipped;
    leftOut += (int)std::erase_if(numbers, [&](const auto& v) { return !knownNumbers.count(v.first); });
    leftOut += (int)std::erase_if(texts, [&](const auto& v) {
        if (!knownTexts.count(v.first)) {
            return true;
        }
        for (PCWSTR k : kLocalShareKeys) {
            if (v.first == k) {
                return true;
            }
        }
        for (const auto& kept : kProfileTexts) {
            if (v.first == kept.name) {
                return v.second.size() >= kept.room;
            }
        }
        return true;
    });
    // The options' own ranges (sliders and colors are clamped as applied).
    for (const auto& info : kIslandPrefs) {
        if (!info.key) {
            continue;
        }
        if (const auto it = numbers.find(info.key); it != numbers.end()) {
            const PrefField& field = kPrefFields[(int)info.pref];
            int& v = it->second;
            if (field.number) {
                v = field.max == kPrefColor ? v & 0xFFFFFF : std::clamp(v, field.min, field.max);
            } else if (info.pref == IslandPref::Bar) {
                v = std::clamp(v, 0, 2);
            } else if (info.pref == IslandPref::Theme) {
                v = std::clamp(v, 0, (int)ThemeId::Count - 1);
            } else {
                v = v != 0;
            }
        }
    }
    for (auto it = texts.begin(); it != texts.end();) {
        it = MergeLocalEntries(it->first, it->second) ? std::next(it) : texts.erase(it);
    }
    if (ApplyProfileSettings(numbers, texts)) {
        ForEachIsland(&Island::OnProfileApplied);
        SaveActiveProfileSoon();
    }
    cfgshare::Apply(config);  // after: the island's animation rate yields to the file's
    std::wstring said = ShareText(L"\u2713 Imported", L"\u2713 \u5df2\u5bfc\u5165", L"\u2713 Import\u00e9");
    if (leftOut) {
        said += L" \u00B7 " + std::to_wstring(leftOut) + L" " +
                ShareText(L"entries left out", L"\u9879\u5df2\u8df3\u8fc7", L"\u00e9l\u00e9ments ignor\u00e9s");
    }
    return said;
}

'''.replace("\n", nl)

def _share_sub(old, new, label):
    global text
    text = replace_exact(text, old.replace("\n", nl), new.replace("\n", nl), label)

# ProfileFileText's path removal, shared with the export.
_a = text.index("    constexpr WCHAR kSoundsLine[] = L\"sislandPetSoundList=\";")
_b = text.index("    return std::wstring(kProfileFileMark) + L\"\\nname=\"", _a)
_loop = text[_a:_b]
text = text[:_a] + "    const std::wstring body = WithoutPcPaths(all);" + nl + text[_b:]
_share_sub("std::wstring ProfileFileText(int id) {\n    const auto it",
           "std::wstring WithoutPcPaths(const std::wstring& all) {\n" + _loop.replace(nl, "\n") +
           "    return body;\n}\n\nstd::wstring ProfileFileText(int id) {\n    const auto it",
           "Share_WithoutPcPaths")
_share_sub("std::wstring ImportProfileFile(std::wstring text);",
           "std::wstring ImportProfileFile(std::wstring text);\nstd::wstring SharedConfigText();\nstd::wstring ImportSharedConfig(std::wstring text);\nPCWSTR ShareText(PCWSTR en, PCWSTR zh, PCWSTR fr);",
           "Share_Decls")
_share_sub("// A profile applied with Wallpaper Engine's wallpapers on: the one it kept\n",
           _share_code.replace(nl, "\n") + "// A profile applied with Wallpaper Engine's wallpapers on: the one it kept\n",
           "Share_Code")
_share_sub("return HasBackupBeforeRestore() ? 4 : 3;", "return HasBackupBeforeRestore() ? 5 : 4;", "Share_Count")
_share_sub(": index == 3 ? Tr(L\"Undo the last restore\",",
           ": index == 3 ? ShareText(L\"Share\", L\"\\u5206\\u4eab\", L\"Partager\")\n                   : index == 4 ? Tr(L\"Undo the last restore\",",
           "Share_Label")
_share_sub("} else if (id == kChoiceBackup && index == 3) {", "} else if (id == kChoiceBackup && index == 4) {", "Share_Undo")
_share_sub("StartBackupDialog(index == 0);", "StartBackupDialog(index == 0 || index == 3, index == 3);", "Share_Click")
_share_sub("void StartBackupDialog(bool save);", "void StartBackupDialog(bool save, bool share = false);", "Share_DialogDecl")
_share_sub("void ControlPanel::StartBackupDialog(bool save) {", "void ControlPanel::StartBackupDialog(bool save, bool share) {", "Share_Dialog")
_share_sub("        text = CaptureBackup();\n    }\n    auto* job = new BackupJob{m_hwnd, save, std::move(text)};\n",
           "        text = share ? SharedConfigText() : CaptureBackup();\n    }\n    auto* job = new BackupJob{m_hwnd, save, std::move(text)};\n    job->share = share;\n",
           "Share_Job")
_share_sub("    bool profile = false;\n};\n\nDWORD WINAPI BackupThreadProc",
           "    bool profile = false;\n    bool share = false;  // the Island + Dock file (SharedConfigText)\n};\n\nDWORD WINAPI BackupThreadProc",
           "Share_JobField")
_share_sub("        } else if (job->save) {\n            m_backupStatus =\n",
           "        } else if (job->share) {\n            m_backupStatus = job->done ? ShareText(\n"
           "                L\"\\u2713 Saved (left out: screens, icon/sound/wallpaper files, personal paths, pins with arguments)\",\n"
           "                L\"\\u2713 \\u5df2\\u4fdd\\u5b58\\uff08\\u4e0d\\u542b\\uff1a\\u5c4f\\u5e55\\u3001\\u56fe\\u6807/\\u58f0\\u97f3/\\u58c1\\u7eb8\\u6587\\u4ef6\\u3001\\u4e2a\\u4eba\\u8def\\u5f84\\u3001\\u5e26\\u53c2\\u6570\\u7684\\u56fa\\u5b9a\\u9879\\uff09\",\n"
           "                L\"\\u2713 Enregistr\\u00e9 (sans : \\u00e9crans, fichiers d'ic\\u00f4nes/sons/fonds, chemins personnels, \\u00e9pingles avec arguments)\") : L\"\";\n"
           "        } else if (job->save) {\n            m_backupStatus =\n",
           "Share_Saved")
_share_sub("        } else if (job->done) {\n            // Put back (as the main island's settings), the island starts\n",
           "        } else if (job->done && cfgshare::IsShared(job->text)) {\n            m_backupStatus = ImportSharedConfig(job->text);\n"
           "        } else if (job->done) {\n            // Put back (as the main island's settings), the island starts\n",
           "Share_Import")
# A GPU frame redraws the whole island (~5 ms, 30/s per monitor while the pet moves): she gets the
# small window she already has when she leaves the pill, so only it is drawn for her pictures.
_share_sub("    return (g_settings.islandPetLeak || g_settings.islandPetSize > 100) &&\n           !AnyPanelOpen()",
           "    return (m_useGpu || g_settings.islandPetLeak || g_settings.islandPetSize > 100) &&\n           !AnyPanelOpen()",
           "PetWindow_Gpu")
_share_sub("    const double now = NowSeconds();\n    DrawPetFaisca(target, m_petPillCenter, m_petPillSize, m_petPill, now,\n                  m_petMood, PetStyleNow(m_petPillOpacity));\n",
           "    const double now = NowSeconds();\n    // (Kept in the pill unless she may leave it, as when the pill draws her.)\n"
           "    const bool inPill = !g_settings.islandPetLeak && g_settings.islandPetSize <= 100;\n"
           "    if (inPill) target->PushAxisAlignedClip(m_pill, D2D1_ANTIALIAS_MODE_ALIASED);\n"
           "    DrawPetFaisca(target, m_petPillCenter, m_petPillSize, m_petPill, now,\n                  m_petMood, PetStyleNow(m_petPillOpacity));\n"
           "    if (inPill) target->PopAxisAlignedClip();\n",
           "PetWindow_Clip")
# Her light in the pill (islandPetGlow) moves with every picture too: drawn in her window, inside the
# pill's shape. (A notch keeps it in the island: its shape is a geometry made for that frame.)
_share_sub("    bool m_petWindowLast = false;\n",
           "    bool m_petWindowLast = false;\n    D2D1_ROUNDED_RECT m_petGlowIn{};  // the pill, for her light in her window\n"
           "    float m_petGlowAmount = 0;        // 0: none there\n",
           "PetGlow_Members")
_share_sub("    m_petKinds = 0;\n    m_neonArea = {};\n",
           "    m_petKinds = 0;\n    m_petGlowAmount = 0;\n    m_neonArea = {};\n", "PetGlow_Reset")
_share_sub("        !PetPillShown()) {\n        return;\n    }\n    for (const IslandSlot& slot : m_slots) {\n        if (slot.item != IslandItem::Pet || slot.alpha < 0.01f) {",
           "        !PetPillShown()) {\n        return;\n    }\n    if (m_useGpu && !shape && PetWindowWanted()) {\n"
           "        m_petGlowIn = {rect, radius, radius};\n        m_petGlowAmount = amount;\n        return;\n    }\n"
           "    for (const IslandSlot& slot : m_slots) {\n        if (slot.item != IslandItem::Pet || slot.alpha < 0.01f) {",
           "PetGlow_Defer")
_share_sub("    RECT box{};\n    if (!IntersectRect(&box, &around, &m_monitor)) {\n        hide();",
           "    RECT wanted = around;\n    if (m_petGlowAmount > 0) {\n        // (As far as her waves go, see DrawPetWash, inside the pill.)\n"
           "        const float reachMost = std::ceil(m_petPillSize * 4.2f);\n"
           "        RECT glow{(LONG)std::floor(middle.x - reachMost), (LONG)std::floor(middle.y - reachMost),\n"
           "                  (LONG)std::ceil(middle.x + reachMost), (LONG)std::ceil(middle.y + reachMost)};\n"
           "        const RECT pill = TransformedBox(m_petPillTurn, m_petGlowIn.rect);\n"
           "        if (IntersectRect(&glow, &glow, &pill)) {\n"
           "            OffsetRect(&glow, m_position.x, m_position.y);\n"
           "            UnionRect(&wanted, &wanted, &glow);\n        }\n    }\n"
           "    RECT box{};\n    if (!IntersectRect(&box, &wanted, &m_monitor)) {\n        hide();",
           "PetGlow_Box")
_share_sub("    if (inPill) target->PushAxisAlignedClip(m_pill,",
           "    if (m_petGlowAmount > 0) {\n        DrawPetWash(target, m_petPill, m_petPillCenter, m_petPillSize, now,\n"
           "                    PetStyleNow(m_petPillOpacity), m_petGlowIn, nullptr, m_petGlowAmount);\n    }\n"
           "    if (inPill) target->PushAxisAlignedClip(m_pill,",
           "PetGlow_Draw")
_share_sub(
    "bool IsFullscreenAppOn(HMONITOR monitor) {\n"
    "    // Exclusive full screen (Direct3D) and presentations, as reported by\n"
    "    // Windows.\n"
    "    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;\n"
    "    if (NotificationState(&state) && IsExclusiveState(state)) {\n"
    "        return true;\n"
    "    }\n"
    "    // \"Busy\": Windows sees a full-screen app (not only Direct3D ones).\n"
    "    const bool busy = state == QUNS_BUSY;\n"
    "\n"
    "    MONITORINFO info{sizeof(info)};\n"
    "    if (!GetMonitorInfo(monitor, &info)) {\n"
    "        return false;\n"
    "    }\n"
    "    HWND foreground = GetForegroundWindow();\n",
    "bool IsFullscreenGameWindow(HWND hWnd) {\n"
    "    if (!hWnd || !IsWindowVisible(hWnd) || IsIconic(hWnd)) {\n"
    "        return false;\n"
    "    }\n"
    "    WCHAR cls[64]{};\n"
    "    if (!GetClassNameW(hWnd, cls, ARRAYSIZE(cls))) {\n"
    "        return false;\n"
    "    }\n"
    "    return _wcsicmp(cls, L\"RiotWindowClass\") == 0;\n"
    "}\n"
    "\n"
    "bool IsFullscreenAppOn(HMONITOR monitor) {\n"
    "    // Exclusive full screen (Direct3D) and presentations, as reported by\n"
    "    // Windows.\n"
    "    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;\n"
    "    if (NotificationState(&state) && IsExclusiveState(state)) {\n"
    "        return true;\n"
    "    }\n"
    "    // \"Busy\": Windows sees a full-screen app (not only Direct3D ones).\n"
    "    const bool busy = state == QUNS_BUSY;\n"
    "\n"
    "    MONITORINFO info{sizeof(info)};\n"
    "    if (!GetMonitorInfo(monitor, &info)) {\n"
    "        return false;\n"
    "    }\n"
    "    HWND foreground = GetForegroundWindow();\n"
    "    HWND fgRoot = GetAncestor(foreground, GA_ROOT);\n"
    "    if (IsFullscreenGameWindow(fgRoot)) {\n"
    "        if (MonitorFromWindow(fgRoot, MONITOR_DEFAULTTONEAREST) == monitor) {\n"
    "            return true;\n"
    "        }\n"
    "        RECT fgRc{};\n"
    "        if (GetWindowRect(fgRoot, &fgRc) &&\n"
    "            (fgRc.right - fgRc.left) <= 64 && (fgRc.bottom - fgRc.top) <= 64 &&\n"
    "            monitor == MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY)) {\n"
    "            return true;\n"
    "        }\n"
    "    }\n",
    "IsFullscreenAppOn_RiotGame",
)
_share_sub(
    "        ForEachIsland([&](Island& island) {\n"
    "            island.OnForegroundChanged(front);\n"
    "            island.CheckBannerClick(true);\n"
    "        });\n",
    "        ForEachIsland([&](Island& island) {\n"
    "            island.OnForegroundChanged(front);\n"
    "            island.CheckShown();\n"
    "            island.CheckBannerClick(true);\n"
    "        });\n",
    "IslandForegroundProc_CheckShown",
)
_share_sub(
    "    if (m_visible && m_hwnd &&\n"
    "        (g_settings.islandOverFullscreen || TimeUpOverFullscreen() ||\n"
    "         m_fullscreenPeek) &&\n"
    "        !m_yieldedForTrayMenu && !front.flyout) {\n",
    "    if (m_visible && m_hwnd &&\n"
    "        (g_settings.islandOverFullscreen || TimeUpOverFullscreen() ||\n"
    "         m_fullscreenPeek) &&\n"
    "        !m_yieldedForTrayMenu && !front.flyout &&\n"
    "        !IsFullscreenGameWindow(foreground) && !IsExclusiveFullscreen()) {\n",
    "Island_OnForegroundChanged_NoTopmostOverGame",
)
_share_sub(
    "            // Shown once, still fully transparent; never hidden again.\n"
    "            if (!m_shownOnce) {\n"
    "                m_shownOnce = true;\n"
    "                ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);\n"
    "            }\n"
    "            // The notices that waited for it (see ShowToasts).\n"
    "            if (!m_bannerWanted && !m_waitingToasts.empty()) {\n"
    "                SetTimer(m_hwnd, kBannerNextTimerId, kBannerNextMs, nullptr);\n"
    "            }\n"
    "        } else {\n"
    "            CloseAllPanels();\n"
    "            EndTakeover();\n"
    "        }\n"
    "        StartAnimating();\n",
    "            // Shown once, still fully transparent; re-shown after fullscreen hide.\n"
    "            if (!m_shownOnce) {\n"
    "                m_shownOnce = true;\n"
    "                ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);\n"
    "            } else if (!m_useGpu && m_hwnd && !IsWindowVisible(m_hwnd)) {\n"
    "                ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);\n"
    "            }\n"
    "            // The notices that waited for it (see ShowToasts).\n"
    "            if (!m_bannerWanted && !m_waitingToasts.empty()) {\n"
    "                SetTimer(m_hwnd, kBannerNextTimerId, kBannerNextMs, nullptr);\n"
    "            }\n"
    "        } else {\n"
    "            CloseAllPanels();\n"
    "            EndTakeover();\n"
    "            if (fullscreen) {\n"
    "                m_away = true;\n"
    "                m_appear = 0;\n"
    "                m_appearVelocity = 0;\n"
    "                if (m_hwnd && IsWindowVisible(m_hwnd)) {\n"
    "                    ShowWindow(m_hwnd, SW_HIDE);\n"
    "                    m_gpuVisible = false;\n"
    "                }\n"
    "                m_liquid.Hide();\n"
    "                if (m_glassStrip && IsWindowVisible(m_glassStrip)) {\n"
    "                    ShowWindow(m_glassStrip, SW_HIDE);\n"
    "                }\n"
    "                Render(true);\n"
    "                UpdateNotchGone();\n"
    "                return;\n"
    "            }\n"
    "        }\n"
    "        StartAnimating();\n",
    "Island_CheckShown_InstantFullscreenHide",
)
_share_sub(
    "        case WM_DISPLAYCHANGE:\n            if (m_main) {\n                g_displayChanges++;\n            }\n",
    "        case WM_DISPLAYCHANGE:\n            if (IsExclusiveFullscreen() || IsFullscreenAppOn(CurrentMonitor())) {\n                CheckShown();\n                break;\n            }\n            if (m_main) {\n                g_displayChanges++;\n            }\n",
    "DisplayChange_ExclusiveFullscreen",
)
# === IslandShell v4.4.0: Universal QQ/NetEase Lyrics, Built-in Presets, Separated Changelog & Credits ===

# 1. LyricsRequest + SongLyrics source tracking + player-aware QQ Music / NetEase / LRCLIB lookup
_share_sub(
    "    // Not looked for (see LyricsSkipFor): why, or kLyricsSkipNone.\n"
    "    int skip = 0;\n"
    "};",
    "    // Not looked for (see LyricsSkipFor): why, or kLyricsSkipNone.\n"
    "    int skip = 0;\n"
    "    // Provider that supplied these lyrics (lyricsprov::LyricSource).\n"
    "    int source = 0;\n"
    "};",
    "Lyrics_SourceField",
)
_share_sub(
    "struct LyricsRequest {\n"
    "    HWND notify;\n"
    "    std::wstring key;\n"
    "    std::wstring title;\n"
    "    std::wstring artist;\n"
    "    double duration;\n"
    "};",
    "struct LyricsRequest {\n"
    "    HWND notify;\n"
    "    std::wstring key;\n"
    "    std::wstring title;\n"
    "    std::wstring artist;\n"
    "    double duration;\n"
    "    std::wstring appId;\n"
    "};",
    "Lyrics_RequestAppId",
)
_share_sub(
    "    auto* request = new LyricsRequest{m_hwnd, key, media.title,\n"
    "                                      LyricsArtist(media.artist),\n"
    "                                      media.duration};",
    "    auto* request = new LyricsRequest{m_hwnd, key, media.title,\n"
    "                                      LyricsArtist(media.artist),\n"
    "                                      media.duration, media.appId};",
    "Lyrics_PassAppId",
)
_share_sub(
    "std::wstring LyricsBareTitle(std::wstring_view title) {\n"
    "    size_t cut = title.size();\n"
    "    for (PCWSTR mark : {L\" - \", L\" (\", L\" [\", L\" feat.\"}) {\n"
    "        const size_t at = title.find(mark);\n"
    "        if (at != std::wstring_view::npos && at > 0) {\n"
    "            cut = std::min(cut, at);\n"
    "        }\n"
    "    }\n"
    "    return LyricsFolded(title.substr(0, cut));\n"
    "}",
    "std::wstring LyricsBareTitle(std::wstring_view title) {\n"
    "    return lyricsprov::CleanBareTitle(title);\n"
    "}",
    "Lyrics_BareTitleCJK",
)
_share_sub(
    "    const bool sameArtist = false;",
    "    const bool sameArtist = false;",
    "Noop_Skip",
) if False else None
_share_sub(
    "        sameArtist = !part.empty() &&\n"
    "                     (part == found ||\n"
    "                      (std::min(part.size(), found.size()) >= 3 &&\n"
    "                       (found.find(part) != std::wstring::npos ||\n"
    "                        part.find(found) != std::wstring::npos)));",
    "        const size_t minSub = (lyricsprov::HasCjkChar(part) || lyricsprov::HasCjkChar(found)) ? 2 : 3;\n"
    "        sameArtist = !part.empty() &&\n"
    "                     (part == found ||\n"
    "                      (std::min(part.size(), found.size()) >= minSub &&\n"
    "                       (found.find(part) != std::wstring::npos ||\n"
    "                        part.find(found) != std::wstring::npos)));",
    "Lyrics_CjkArtistMatch",
)
_share_sub(
    "    const std::wstring query = L\"artist_name=\" + UrlEncode(request->artist) +\n"
    "                               L\"&track_name=\" + UrlEncode(request->title);\n"
    "    Json song;\n"
    "    if (request->duration > 0 &&\n"
    "        HttpsGetJson(L\"https://lrclib.net/api/get?\" + query + L\"&duration=\" +\n"
    "                         std::to_wstring(std::lround(request->duration)),\n"
    "                     &song, &g_lyricsStop, &g_lyricsCancel)) {\n"
    "        take(song);\n"
    "    }\n"
    "    // Not found that way (another length, a live version): the closest\n"
    "    // match, one with times first. (Its answer not had: not reached, unless\n"
    "    // the first one found them.)\n"
    "    Json results;\n"
    "    if (!lyrics.found && !g_lyricsStop) {\n"
    "        if (HttpsGetJson(L\"https://lrclib.net/api/search?\" + query, &results,\n"
    "                         &g_lyricsStop, &g_lyricsCancel)) {\n"
    "            pick(results);\n"
    "        } else {\n"
    "            lyrics.failed = true;\n"
    "            lyrics.failedAt = NowSeconds();\n"
    "        }\n"
    "    }\n"
    "    // Still not found: a looser search (the bare title and the first\n"
    "    // artist), its results matched the same way (#6612).\n"
    "    if (!lyrics.found && !lyrics.failed && !g_lyricsStop) {\n"
    "        Json loose;\n"
    "        if (HttpsGetJson(L\"https://lrclib.net/api/search?q=\" +\n"
    "                             UrlEncode(LyricsLooseQuery(request->title,\n"
    "                                                        request->artist)),\n"
    "                         &loose, &g_lyricsStop, &g_lyricsCancel)) {\n"
    "            pick(loose);\n"
    "        } else {\n"
    "            lyrics.failed = true;\n"
    "            lyrics.failedAt = NowSeconds();\n"
    "        }\n"
    "    }",
    "    auto applyRawLrc = [&](const lyricsprov::ProviderResult& pr) {\n"
    "        if (!pr.found) return false;\n"
    "        lyrics.instrumental = pr.instrumental;\n"
    "        lyrics.source = (int)pr.source;\n"
    "        if (!pr.lrc.empty()) {\n"
    "            lyrics.lines = ParseLrc(pr.lrc);\n"
    "            lyrics.synced = !lyrics.lines.empty();\n"
    "            if (lyrics.synced) {\n"
    "                const double off = lyricsprov::ExtractLrcOffsetSec(pr.lrc);\n"
    "                if (off != 0.0) {\n"
    "                    for (auto& ln : lyrics.lines) {\n"
    "                        if (ln.at >= 0) ln.at = std::max(0.0, ln.at + off);\n"
    "                    }\n"
    "                }\n"
    "            } else {\n"
    "                size_t start = 0;\n"
    "                while (start < pr.lrc.size()) {\n"
    "                    size_t end = pr.lrc.find(L'\\n', start);\n"
    "                    if (end == std::wstring::npos) end = pr.lrc.size();\n"
    "                    std::wstring words = pr.lrc.substr(start, end - start);\n"
    "                    if (!words.empty() && words.back() == L'\\r') words.pop_back();\n"
    "                    words.resize(std::min(words.size(), kLyricsMaxLineLength));\n"
    "                    if (lyrics.lines.size() < kLyricsMaxLines) {\n"
    "                        lyrics.lines.push_back({-1, words});\n"
    "                    }\n"
    "                    start = end + 1;\n"
    "                }\n"
    "            }\n"
    "        }\n"
    "        lyrics.found = !lyrics.lines.empty() || lyrics.instrumental;\n"
    "        return lyrics.found;\n"
    "    };\n"
    "    lyricsprov::RawCancel rawCancel{&g_lyricsCancel.lock, &g_lyricsCancel.canceled, &g_lyricsCancel.request};\n"
    "    bool anyReached = false;\n"
    "    auto tryQQ = [&]() {\n"
    "        if (lyrics.found || g_lyricsStop) return;\n"
    "        auto pr = lyricsprov::FetchQQMusicLyrics(request->title, request->artist, request->duration, &g_lyricsStop, &rawCancel);\n"
    "        if (pr.reached) anyReached = true;\n"
    "        applyRawLrc(pr);\n"
    "    };\n"
    "    auto tryNetEase = [&]() {\n"
    "        if (lyrics.found || g_lyricsStop) return;\n"
    "        auto pr = lyricsprov::FetchNetEaseLyrics(request->title, request->artist, request->duration, &g_lyricsStop, &rawCancel);\n"
    "        if (pr.reached) anyReached = true;\n"
    "        applyRawLrc(pr);\n"
    "    };\n"
    "    auto tryLrclib = [&]() {\n"
    "        if (lyrics.found || g_lyricsStop) return;\n"
    "        const std::wstring query = L\"artist_name=\" + UrlEncode(request->artist) +\n"
    "                                   L\"&track_name=\" + UrlEncode(request->title);\n"
    "        Json song;\n"
    "        if (request->duration > 0 &&\n"
    "            HttpsGetJson(L\"https://lrclib.net/api/get?\" + query + L\"&duration=\" +\n"
    "                             std::to_wstring(std::lround(request->duration)),\n"
    "                         &song, &g_lyricsStop, &g_lyricsCancel)) {\n"
    "            anyReached = true;\n"
    "            if (take(song)) { lyrics.source = (int)lyricsprov::LyricSource::Lrclib; }\n"
    "        }\n"
    "        Json results;\n"
    "        if (!lyrics.found && !g_lyricsStop) {\n"
    "            if (HttpsGetJson(L\"https://lrclib.net/api/search?\" + query, &results,\n"
    "                             &g_lyricsStop, &g_lyricsCancel)) {\n"
    "                anyReached = true;\n"
    "                pick(results);\n"
    "                if (lyrics.found) { lyrics.source = (int)lyricsprov::LyricSource::Lrclib; }\n"
    "            }\n"
    "        }\n"
    "        if (!lyrics.found && !g_lyricsStop) {\n"
    "            Json loose;\n"
    "            if (HttpsGetJson(L\"https://lrclib.net/api/search?q=\" +\n"
    "                                 UrlEncode(LyricsLooseQuery(request->title,\n"
    "                                                            request->artist)),\n"
    "                             &loose, &g_lyricsStop, &g_lyricsCancel)) {\n"
    "                anyReached = true;\n"
    "                pick(loose);\n"
    "                if (lyrics.found) { lyrics.source = (int)lyricsprov::LyricSource::Lrclib; }\n"
    "            }\n"
    "        }\n"
    "    };\n"
    "    std::wstring appLow = request->appId;\n"
    "    if (!appLow.empty()) CharLowerBuffW(appLow.data(), (DWORD)appLow.size());\n"
    "    if (appLow.find(L\"qqmusic\") != std::wstring::npos) {\n"
    "        tryQQ();\n"
    "        tryNetEase();\n"
    "        tryLrclib();\n"
    "    } else if (appLow.find(L\"cloudmusic\") != std::wstring::npos) {\n"
    "        tryNetEase();\n"
    "        tryQQ();\n"
    "        tryLrclib();\n"
    "    } else {\n"
    "        tryLrclib();\n"
    "        tryNetEase();\n"
    "        tryQQ();\n"
    "    }\n"
    "    if (!lyrics.found && !anyReached && !g_lyricsStop) {\n"
    "        lyrics.failed = true;\n"
    "        lyrics.failedAt = NowSeconds();\n"
    "    }",
    "Lyrics_MultiProvider",
)
_share_sub(
    "        PCWSTR credit = Tr(L\"Lyrics from lrclib.net\", L\"Letra do lrclib.net\");",
    "        PCWSTR credit = m_lyrics.source == (int)lyricsprov::LyricSource::QQMusic\n"
    "                            ? ShareText(L\"Lyrics from QQ Music\", L\"\\u6b4c\\u8bcd\\u6765\\u81ea QQ \\u97f3\\u4e50\", L\"Paroles via QQ Music\")\n"
    "                      : m_lyrics.source == (int)lyricsprov::LyricSource::NetEase\n"
    "                            ? ShareText(L\"Lyrics from NetEase Cloud Music\", L\"\\u6b4c\\u8bcd\\u6765\\u81ea\\u7f51\\u6613\\u4e91\\u97f3\\u4e50\", L\"Paroles via NetEase Cloud Music\")\n"
    "                            : Tr(L\"Lyrics from lrclib.net\", L\"Letra do lrclib.net\");",
    "Lyrics_Credit",
)

# 2. Built-in full-suite presets (Performance & Creator Preset Petittux) in Island Settings
_share_sub("    kChoiceBackup,\n", "    kChoiceBackup,\n    kChoiceBuiltinPresets,\n", "Presets_Enum")
_share_sub(
    "        case kChoiceBackup:\n"
    "            // (Export, import, reset, and undoing the last restore while\n"
    "            // there is a copy of what it overwrote.)\n"
    "            return HasBackupBeforeRestore() ? 5 : 4;",
    "        case kChoiceBuiltinPresets:\n"
    "            return 2;\n"
    "        case kChoiceBackup:\n"
    "            // (Export, import, reset, and undoing the last restore while\n"
    "            // there is a copy of what it overwrote.)\n"
    "            return HasBackupBeforeRestore() ? 5 : 4;",
    "Presets_Count",
)
_share_sub(
    "        case kChoiceBackup:\n"
    "            return index == 0   ? Tr(L\"Export\", L\"Exportar\")",
    "        case kChoiceBuiltinPresets:\n"
    "            return index == 0 ? ShareText(L\"Performance\", L\"\\u6027\\u80fd\\u4f18\\u5148\", L\"Performance\")\n"
    "                              : ShareText(L\"Creator Profile Petittux\",\n"
    "                                          L\"\\u4f5c\\u8005\\u540c\\u6b3e\\u914d\\u7f6e (\\u5b89\\u6258\\u4e07) - Petittux\",\n"
    "                                          L\"Profil du cr\\u00e9ateur Petittux\");\n"
    "        case kChoiceBackup:\n"
    "            return index == 0   ? Tr(L\"Export\", L\"Exportar\")",
    "Presets_Option",
)
_share_sub(
    "        case kChoiceBackup:\n"
    "        case kChoiceColors:\n"
    "        case kChoiceTranslate:\n"
    "            return -1;",
    "        case kChoiceBuiltinPresets:\n"
    "        case kChoiceBackup:\n"
    "        case kChoiceColors:\n"
    "        case kChoiceTranslate:\n"
    "            return -1;",
    "Presets_NoSel",
)
_share_sub(
    "        case kChoiceBackup:\n"
    "        case kChoiceColors:\n"
    "        case kChoiceTranslate:\n"
    "        case kChoiceLineClick:",
    "        case kChoiceBuiltinPresets:\n"
    "        case kChoiceBackup:\n"
    "        case kChoiceColors:\n"
    "        case kChoiceTranslate:\n"
    "        case kChoiceLineClick:",
    "Presets_Disabled",
)
_share_sub(
    "        case kChoiceVizAppPick:\n"
    "        case kChoiceBackup:",
    "        case kChoiceVizAppPick:\n"
    "        case kChoiceBuiltinPresets:\n"
    "        case kChoiceBackup:",
    "Presets_InlineButtons",
)
_share_sub(
    "    {kChoiceBackup, nullptr, nullptr,",
    "    {kChoiceBuiltinPresets, nullptr, nullptr,\n"
    "     L\" Preset Performance Creator Petittux Antoine theme setup \\u9884\\u8bbe \\u6027\\u80fd \\u4f5c\\u8005 \\u5b89\\u6258\\u4e07\"},\n"
    "    {kChoiceBackup, nullptr, nullptr,",
    "Presets_ChoiceWords",
)
_share_sub(
    "                : id == kChoiceBackup\n"
    "                    ? (m_backupStatus.empty()",
    "                : id == kChoiceBuiltinPresets\n"
    "                    ? ShareText(L\"Built-in presets (Island + Dock + Theme + FX)\",\n"
    "                                L\"\\u5185\\u7f6e\\u9884\\u8bbe\\u914d\\u7f6e\\uff08\\u7075\\u52a8\\u5c9b + Dock + \\u4e3b\\u9898 + \\u52a8\\u6548\\uff09\",\n"
    "                                L\"Pr\\u00e9r\\u00e9glages int\\u00e9gr\\u00e9s (Island + Dock + Th\\u00e8me + FX)\")\n"
    "                : id == kChoiceBackup\n"
    "                    ? (m_backupStatus.empty()",
    "Presets_RowLabel",
)
_share_sub(
    "    if (!m_windowed) {\n"
    "        return {};\n"
    "    }\n",
    "    if (!m_windowed) {\n"
    "        return {};\n"
    "    }\n"
    "    if (entry.kind == SettingKind::Choice && entry.value == kChoiceBuiltinPresets) {\n"
    "        return whole\n"
    "            ? ShareText(L\"Applies a full Island, Dock, Finder theme, HyperGlass, animation and HyperMouse setup (auto-backs up your current settings first)\",\n"
    "                        L\"\\u4e00\\u952e\\u5e94\\u7528\\u5b8c\\u6574\\u7684\\u7075\\u52a8\\u5c9b\\u3001Dock\\u3001Finder \\u4e3b\\u9898\\u3001HyperGlass\\u3001\\u52a8\\u6548\\u4e0e HyperMouse \\u914d\\u7f6e\\uff08\\u5e94\\u7528\\u524d\\u4f1a\\u81ea\\u52a8\\u5907\\u4efd\\u5f53\\u524d\\u8bbe\\u7f6e\\uff09\",\n"
    "                        L\"Applique une configuration compl\\u00e8te (Island, Dock, th\\u00e8me Finder, HyperGlass, animations et HyperMouse) avec sauvegarde automatique pr\\u00e9alable\")\n"
    "            : ShareText(L\"Apply Performance or Creator Profile Petittux\",\n"
    "                        L\"\\u5e94\\u7528\\u6027\\u80fd\\u4f18\\u5148\\u6216\\u4f5c\\u8005\\u540c\\u6b3e\\u914d\\u7f6e (\\u5b89\\u6258\\u4e07) - Petittux\",\n"
    "                        L\"Appliquer Performance ou Profil du cr\\u00e9ateur Petittux\");\n"
    "    }\n",
    "Presets_DescAndHint_Localized",
)
_share_sub(
    "            {(int)SettingKind::Choice, kChoiceBackup, kSectionBackup},",
    "            {(int)SettingKind::Choice, kChoiceBuiltinPresets, kSectionBackup},\n"
    "            {(int)SettingKind::Choice, kChoiceBackup, kSectionBackup},",
    "Presets_Spec",
)
_share_sub(
    "                                    : id == kChoiceBackup       ? 0xE8F1",
    "                                    : id == kChoiceBuiltinPresets ? 0xE71D\n"
    "                                    : id == kChoiceBackup       ? 0xE8F1",
    "Presets_Glyph",
)
_share_sub(
    "    if (id == kChoiceBackup && index == 2) {",
    "    if (id == kChoiceBuiltinPresets) {\n"
    "        const wchar_t* payload = (index == 0) ? presets::kPresetPerformance : presets::kPresetCreatorPetittux;\n"
    "        m_backupStatus = ImportSharedConfig(payload);\n"
    "        Layout();\n"
    "        return;\n"
    "    }\n"
    "    if (id == kChoiceBackup && index == 2) {",
    "Presets_Click",
)

# 3. Separated Changelog (IslandShell v4.4.0 by Petittux above caliberda's 4.0.0) & About credit row
_notes_en = (
    "#IslandShell additions by Petittux (Antoine)\\n"
    "Standalone C++23 desktop suite forked from caliberda's Mac Island & Dock 4.0.0 (no Windhawk needed at runtime).\\n"
    "#v4.5.0\\n"
    "Under-island notification bubbles: fixed DComp canvas (single 22 DIP corner), HyperGlass/Acrylic synced with Finder, hover-only close & single-app mute, and inline Quick Reply with IME.\\n"
    "WeChat notifications: reliable tray-blink detection (4 s startup grace, 2.5 s reset, instant foreground re-arm), read-only UIA message preview when open, tray balloons, all-app Notification Center & per-app ON/OFF switches.\\n"
    "HyperGlass resize flash fix (in-place ResizeBuffers) and MacSnip capture toast Trash delete + macOS/Windows Close button.\\n"
    "#v4.4.0\\n"
    "IslandShell-Setup.exe: native Liquid Glass installer with Shell Mode (Recommended) and App Mode, offline & online (GitHub / GitCode CN) install, mode switch and uninstall.\\n"
    "{Profiles}Built-in full-suite presets: Performance and Creator Profile Petittux with auto-backup before apply.\\n"
    "Universal Lyrics: player-aware QQ Music and NetEase Cloud Music support plus CJK matching (0 idle CPU/RAM cost).\\n"
    "Separated Changelog: full IslandShell history by Petittux kept distinct from caliberda's original foundation.\\n"
    "#Major additions since v1.0\\n"
    "MacFinder, MacActivityMonitor, MacTerminal (ConPTY GPU) and MacSnip (30/50/60/120 FPS + mic mixer + video trimmer).\\n"
    "MacUpdater with anonymous GitCode China mirror & SHA-256 verification.\\n"
    "Shared HyperGlass WGC engine, 18 GPU Window Animations, HyperMouse, Liquid Glass Alt+Tab, Volume OSD + USB DSP, macOS Icon Pack, fullscreen gaming fixes, -60% RAM & -38% VRAM vs stock Windows 11.\\n"
)
_notes_zh = (
    "#\\u7531 Petittux (\\u5b89\\u6258\\u4e07) \\u6253\\u9020\\u7684 IslandShell \\u66f4\\u65b0\\n"
    "\\u57fa\\u4e8e caliberda \\u7684 Mac Island & Dock 4.0.0 \\u6784\\u5efa\\u7684\\u72ec\\u7acb C++23 \\u684c\\u9762\\u5957\\u4ef6\\uff08\\u8fd0\\u884c\\u65f6\\u65e0\\u9700 Windhawk\\uff09\\u3002\\n"
    "#v4.5.0\\n"
    "\\u7075\\u52a8\\u5c9b\\u4e0b\\u65b9\\u901a\\u77e5\\u6c14\\u6ce1\\uff1a\\u56fa\\u5b9a DComp \\u753b\\u5e03\\uff08\\u5355\\u4e00 22 DIP \\u5706\\u89d2\\uff09\\u3001\\u8ddf\\u968f Finder \\u7684 HyperGlass/\\u4e9a\\u514b\\u529b\\u80cc\\u666f\\u3001\\u60ac\\u505c\\u5173\\u95ed\\u4e0e\\u5355\\u5e94\\u7528\\u9759\\u97f3\\u3001\\u5185\\u5d4c\\u5feb\\u6377\\u56de\\u590d\\uff08\\u652f\\u6301\\u4e2d\\u6587\\u8f93\\u5165\\u6cd5\\uff09\\u3002\\n"
    "\\u5fae\\u4fe1\\u901a\\u77e5\\u4f18\\u5316\\uff1a\\u542f\\u52a8 4 \\u79d2\\u9632\\u8bef\\u89e6\\u30012.5 \\u79d2\\u590d\\u4f4d\\u4e0e\\u524d\\u53f0\\u77ac\\u65f6\\u91cd\\u7f6e\\u3001\\u53ea\\u8bfb UIA \\u6d88\\u606f\\u9884\\u89c8\\u3001\\u6258\\u76d8\\u6c14\\u6ce1\\u63a5\\u5165\\u3001\\u901a\\u77e5\\u4e2d\\u5fc3\\u5168\\u5e94\\u7528\\u6c47\\u603b\\u53ca\\u6309\\u5e94\\u7528\\u5f00\\u5173\\u3002\\n"
    "\\u4fee\\u590d HyperGlass \\u7f29\\u653e\\u95ea\\u70c1\\uff08\\u539f\\u5730 ResizeBuffers\\uff09\\uff1b\\u4fee\\u590d MacSnip \\u622a\\u56fe\\u5f39\\u7a97\\u56de\\u6536\\u7ad9\\u56fe\\u6807\\u5e76\\u65b0\\u589e\\u5220\\u9664\\u4e0e\\u4e3b\\u9898\\u5173\\u95ed\\u6309\\u94ae\\u3002\\n"
    "#v4.4.0\\n"
    "IslandShell-Setup.exe \\u539f\\u751f\\u5b89\\u88c5\\u5411\\u5bfc\\uff1a\\u652f\\u6301 Shell \\u6a21\\u5f0f\\uff08\\u63a8\\u8350\\uff09\\u4e0e App \\u6a21\\u5f0f\\u3001\\u79bb\\u7ebf/\\u5728\\u7ebf\\uff08GitHub / GitCode \\u56fd\\u5185\\u955c\\u50cf\\uff09\\u5b89\\u88c5\\u3001\\u4e00\\u952e\\u5207\\u6362\\u6a21\\u5f0f\\u53ca\\u5378\\u8f7d\\u3002\\n"
    "{Profiles}\\u5185\\u7f6e\\u5b8c\\u6574\\u9884\\u8bbe\\uff1a\\u6027\\u80fd\\u4f18\\u5148 \\u4e0e \\u4f5c\\u8005\\u540c\\u6b3e\\u914d\\u7f6e (\\u5b89\\u6258\\u4e07) - Petittux\\uff08\\u5e94\\u7528\\u524d\\u81ea\\u52a8\\u5907\\u4efd\\uff09\\u3002\\n"
    "\\u5168\\u66f2\\u5e93\\u6b4c\\u8bcd\\u652f\\u6301\\uff1a\\u6309\\u64ad\\u653e\\u5668\\u667a\\u80fd\\u67e5\\u8be2 QQ \\u97f3\\u4e50\\u3001\\u7f51\\u6613\\u4e91\\u97f3\\u4e50\\u4e0e LRCLIB\\uff08\\u4e2d\\u6587\\u5339\\u914d\\u4f18\\u5316\\uff0c\\u96f6\\u989d\\u5916\\u5f00\\u9500\\uff09\\u3002\\n"
    "\\u72ec\\u7acb\\u66f4\\u65b0\\u65e5\\u5fd7\\uff1a\\u6e05\\u6670\\u533a\\u5206 Petittux \\u65b0\\u589e\\u5185\\u5bb9\\u4e0e caliberda \\u539f\\u4f5c\\u3002\\n"
    "#\\u81ea v1.0 \\u8d77\\u7684\\u6838\\u5fc3\\u65b0\\u589e\\n"
    "MacFinder\\u3001MacActivityMonitor\\u3001MacTerminal (ConPTY GPU) \\u4e0e MacSnip (30/50/60/120 FPS \\u5f55\\u5c4f + \\u9ea6\\u514b\\u98ce + \\u526a\\u8f91)\\u3002\\n"
    "MacUpdater \\u539f\\u751f\\u66f4\\u65b0\\u5668\\uff08GitHub + GitCode \\u56fd\\u5185\\u514d VPN + SHA-256 \\u6821\\u9a8c\\uff09\\u3002\\n"
    "\\u5171\\u4eab HyperGlass \\u5f15\\u64ce\\u300118 \\u79cd GPU \\u7a97\\u53e3\\u52a8\\u6548\\u3001HyperMouse\\u3001\\u6db2\\u6001\\u73bb\\u7483 Alt+Tab\\u3001\\u97f3\\u91cf OSD + USB DSP\\u3001macOS \\u56fe\\u6807\\u5305\\u3001\\u5168\\u5c4f\\u6e38\\u620f\\u4f18\\u5316\\u3002\\n"
)
_notes_fr = (
    "#Ajouts IslandShell par Petittux (Antoine)\\n"
    "Suite de bureau native C++23 bas\\u00e9e sur Mac Island & Dock 4.0.0 de caliberda (sans Windhawk requis).\\n"
    "#v4.5.0\\n"
    "Bulles de notification sous l'Island : canevas DComp fixe (rayon unique 22 DIP), fond HyperGlass/Acrylic synchronis\\u00e9 avec Finder, fermeture et mute par appli au survol, et r\\u00e9ponse rapide inline (IME).\\n"
    "Notifications WeChat : d\\u00e9tection fiable via clignotement tray (gr\\u00e2ce 4 s, reset 2,5 s, r\\u00e9armement premier plan), aper\\u00e7u UIA en lecture seule quand ouvert, bulles tray, centre unifi\\u00e9 et interrupteurs ON/OFF par appli.\\n"
    "Correctif flash au redimensionnement HyperGlass (ResizeBuffers en place) et toast MacSnip (ic\\u00f4ne corbeille + suppression + fermeture macOS/Windows).\\n"
    "#v4.4.0\\n"
    "IslandShell-Setup.exe : installateur Liquid Glass natif avec Mode Shell (Recommand\\u00e9) et Mode App, hors-ligne et en ligne (GitHub / GitCode CN), changement de mode et d\\u00e9sinstallation.\\n"
    "{Profiles}Pr\\u00e9r\\u00e9glages int\\u00e9gr\\u00e9s complets : Performance et Profil Cr\\u00e9ateur (Petittux) avec sauvegarde automatique.\\n"
    "Paroles universelles : support natif QQ Music et NetEase Cloud Music + matching CJK (0 co\\u00fbt au repos).\\n"
    "Changelog s\\u00e9par\\u00e9 : historique IslandShell (Petittux) clairement distingu\\u00e9 du socle original de caliberda.\\n"
    "#Ajouts majeurs depuis la v1.0\\n"
    "MacFinder, MacActivityMonitor, MacTerminal (ConPTY GPU) et MacSnip (30/50/60/120 FPS + micro + \\u00e9diteur vid\\u00e9o).\\n"
    "MacUpdater avec miroir GitCode Chine et v\\u00e9rification SHA-256.\\n"
    "Moteur HyperGlass WGC partag\\u00e9, 18 animations GPU, HyperMouse, Alt+Tab Liquid Glass, Volume OSD + DSP USB, pack d'ic\\u00f4nes macOS, correctifs jeux plein \\u00e9cran, -60% RAM & -38% VRAM vs Windows 11.\\n"
)
_rn_entry = (
    "    {L\"" + "4.5.0" + "\",\n"
    "     {\n"
    "         L\"" + _notes_en + "\",\n"
    "         nullptr,\n"
    "         L\"" + _notes_zh + "\",\n"
    "         nullptr, nullptr, nullptr, nullptr, nullptr,\n"
    "         L\"" + _notes_fr + "\",\n"
    "         nullptr, nullptr, nullptr, nullptr, nullptr,\n"
    "         L\"" + _notes_zh + "\"}},\n"
)
_share_sub(
    "const ReleaseNotes kReleaseNotes[] = {\n",
    "const ReleaseNotes kReleaseNotes[] = {\n" + _rn_entry,
    "Changelog_PrependIslandShell",
)
_share_sub(
    "            {(int)SettingKind::WhatsNew, 0, kSectionWhatsNew},\n"
    "            {(int)SettingKind::WhatsNew, 1, kSectionWhatsNew},\n"
    "            {(int)SettingKind::WhatsNew, 2, kSectionWhatsNew},",
    "            {(int)SettingKind::WhatsNew, 0, kSectionWhatsNew},\n"
    "            {(int)SettingKind::WhatsNew, 1, kSectionWhatsNew},\n"
    "            {(int)SettingKind::WhatsNew, 2, kSectionWhatsNew},\n"
    "            {(int)SettingKind::WhatsNew, 3, kSectionWhatsNew},",
    "Changelog_SpecCard",
)
_share_sub(
    "        static_assert(kReleaseNotesCount == 2,",
    "        static_assert(kReleaseNotesCount == 3,",
    "Changelog_StaticAssert",
)
_share_sub(
    "            const std::wstring version = kReleaseNotes[entry.value].version;\n"
    "            return L\"Mac Island & Dock \" + version +",
    "            const std::wstring version = kReleaseNotes[entry.value].version;\n"
    "            const std::wstring label = (entry.value == 0)\n"
    "                ? (L\"IslandShell \" + version + ShareText(L\" by Petittux (Antoine)\", L\" \\u7531 Petittux (\\u5b89\\u6258\\u4e07) \\u5f00\\u53d1\", L\" par Petittux (Antoine)\"))\n"
    "                : (L\"Mac Island & Dock \" + version + Tr(L\" by caliberda\", L\" por caliberda\"));\n"
    "            return label +",
    "Changelog_CardTitle",
)
_share_sub(
    "            {(int)SettingKind::About, 0, kSectionAbout},\n",
    "            {(int)SettingKind::About, 5, kSectionAbout},\n"
    "            {(int)SettingKind::About, 0, kSectionAbout},\n",
    "About_PetittuxSpec",
)
_share_sub(
    "        case SettingKind::About:\n"
    "            switch (entry.value) {\n"
    "                case 0:",
    "        case SettingKind::About:\n"
    "            switch (entry.value) {\n"
    "                case 5:\n"
    "                    return std::wstring(L\"IslandShell v\" ISLANDSHELL_VERSION) +\n"
    "                           ShareText(L\" by Petittux (Antoine) \\u00b7 GitHub\",\n"
    "                                     L\" \\u4f5c\\u8005 Petittux (\\u5b89\\u6258\\u4e07) \\u00b7 GitHub\",\n"
    "                                     L\" par Petittux (Antoine) \\u00b7 GitHub\");\n"
    "                case 0:",
    "About_PetittuxLabel",
)
_share_sub(
    "            static constexpr WCHAR kAboutGlyphs[] = {L' ', 0xE774, 0xEBE8,\n"
    "                                                     L' ', 0xE909};\n"
    "            const WCHAR glyph =\n"
    "                entry.kind == SettingKind::Dock    ? (WCHAR)0xE7C4\n"
    "                : entry.kind == SettingKind::Logs ? (WCHAR)0xE9F9\n"
    "                                                  : kAboutGlyphs[std::clamp(\n"
    "                                                        entry.value, 0, 4)];",
    "            static constexpr WCHAR kAboutGlyphs[] = {L' ', 0xE774, 0xEBE8,\n"
    "                                                     L' ', 0xE909, 0xE774};\n"
    "            const WCHAR glyph =\n"
    "                entry.kind == SettingKind::Dock    ? (WCHAR)0xE7C4\n"
    "                : entry.kind == SettingKind::Logs ? (WCHAR)0xE9F9\n"
    "                                                  : kAboutGlyphs[std::clamp(\n"
    "                                                        entry.value, 0, 5)];",
    "About_PetittuxGlyph",
)
_share_sub(
    "                    L\"https://island.caliberda.com.br\"};",
    "                    L\"https://island.caliberda.com.br\",\n"
    "                    L\"https://github.com/Petittux1\"};",
    "About_PetittuxLink",
)

# ---------------------------------------------------------------------------
# Notification Reliability, 4-Channel Ingestion, Under-Island Bubble & Reply,
# and Per-App ON/OFF Switch
# ---------------------------------------------------------------------------

_share_sub(
    "constexpr size_t kNotifyRulesKept = 30;",
    "constexpr size_t kNotifyRulesKept = 50;",
    "NotifyRules_Cap50",
)

_share_sub(
    "std::vector<NotifyRule>& NotifyRules() {\n"
    "    if (!g_notifyRulesRead) {\n"
    "        g_notifyRulesRead = true;\n"
    "        g_notifyRules = NotifyRulesFromText(\n"
    "            GetUserStringValue(L\"notifyRules\", kLyricsAppsRoom));\n"
    "    }\n"
    "    return g_notifyRules;\n"
    "}",
    "inline std::wstring NormNotifyToken(const std::wstring& raw) {\n"
    "    std::wstring low = raw;\n"
    "    for (auto& ch : low) { if (ch >= L'A' && ch <= L'Z') ch = (WCHAR)(ch - L'A' + L'a'); }\n"
    "    if (low.find(L\"weixin\") != std::wstring::npos || low.find(L\"wechat\") != std::wstring::npos) return L\"wechat\";\n"
    "    if (low == L\"qq\" || low.find(L\"qq.exe\") != std::wstring::npos || low.find(L\"qqnt\") != std::wstring::npos) return L\"qq\";\n"
    "    if (low.find(L\"discord\") != std::wstring::npos) return L\"discord\";\n"
    "    if (low.find(L\"telegram\") != std::wstring::npos) return L\"telegram\";\n"
    "    if (low.find(L\"whatsapp\") != std::wstring::npos) return L\"whatsapp\";\n"
    "    if (low.find(L\"wxwork\") != std::wstring::npos) return L\"wxwork\";\n"
    "    if (low.find(L\"dingtalk\") != std::wstring::npos) return L\"dingtalk\";\n"
    "    if (low.find(L\"kook\") != std::wstring::npos) return L\"kook\";\n"
    "    PCWSTR base = PathFindFileNameW(low.c_str());\n"
    "    return base ? std::wstring(base) : low;\n"
    "}\n\n"
    "inline void SeedCommonChatNotifyApps() {\n"
    "    auto hasToken = [&](const std::wstring& tok) {\n"
    "        for (const auto& r : g_notifyRules) {\n"
    "            if (NormNotifyToken(r.appId) == tok) return true;\n"
    "        }\n"
    "        return false;\n"
    "    };\n"
    "    auto tryAdd = [&](const std::wstring& tok, const std::wstring& appId) {\n"
    "        if (g_notifyRules.size() >= kNotifyRulesKept || hasToken(tok)) return;\n"
    "        NotifyRule r; r.appId = appId; r.mode = kNotifyUsual;\n"
    "        g_notifyRules.push_back(std::move(r));\n"
    "    };\n"
    "    auto fileExists = [](PCWSTR p) { return p && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; };\n"
    "    if (fileExists(L\"C:\\\\Program Files\\\\Tencent\\\\Weixin\\\\Weixin.exe\")) {\n"
    "        tryAdd(L\"wechat\", L\"C:\\\\Program Files\\\\Tencent\\\\Weixin\\\\Weixin.exe\");\n"
    "    } else if (fileExists(L\"C:\\\\Program Files\\\\Tencent\\\\WeChat\\\\WeChat.exe\")) {\n"
    "        tryAdd(L\"wechat\", L\"C:\\\\Program Files\\\\Tencent\\\\WeChat\\\\WeChat.exe\");\n"
    "    }\n"
    "    if (fileExists(L\"C:\\\\Program Files\\\\Tencent\\\\QQNT\\\\QQ.exe\")) {\n"
    "        tryAdd(L\"qq\", L\"QQ\");\n"
    "    }\n"
    "    WCHAR localApp[MAX_PATH]{}; GetEnvironmentVariableW(L\"LOCALAPPDATA\", localApp, ARRAYSIZE(localApp));\n"
    "    if (localApp[0] && fileExists((std::wstring(localApp) + L\"\\\\Discord\").c_str())) {\n"
    "        tryAdd(L\"discord\", L\"com.squirrel.Discord.Discord\");\n"
    "    }\n"
    "    WCHAR roamApp[MAX_PATH]{}; GetEnvironmentVariableW(L\"APPDATA\", roamApp, ARRAYSIZE(roamApp));\n"
    "    if (roamApp[0] && fileExists((std::wstring(roamApp) + L\"\\\\Telegram Desktop\\\\Telegram.exe\").c_str())) {\n"
    "        tryAdd(L\"telegram\", std::wstring(roamApp) + L\"\\\\Telegram Desktop\\\\Telegram.exe\");\n"
    "    }\n"
    "    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);\n"
    "    if (snap != INVALID_HANDLE_VALUE) {\n"
    "        PROCESSENTRY32W pe{sizeof(pe)};\n"
    "        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {\n"
    "            if (_wcsicmp(pe.szExeFile, L\"Weixin.exe\") == 0 || _wcsicmp(pe.szExeFile, L\"WeChat.exe\") == 0) {\n"
    "                tryAdd(L\"wechat\", pe.szExeFile);\n"
    "            } else if (_wcsicmp(pe.szExeFile, L\"QQ.exe\") == 0) {\n"
    "                tryAdd(L\"qq\", L\"QQ\");\n"
    "            } else if (_wcsicmp(pe.szExeFile, L\"Discord.exe\") == 0) {\n"
    "                tryAdd(L\"discord\", L\"com.squirrel.Discord.Discord\");\n"
    "            } else if (_wcsicmp(pe.szExeFile, L\"Telegram.exe\") == 0) {\n"
    "                tryAdd(L\"telegram\", L\"TelegramMessengerLLP.TelegramDesktop_t4vj0pshhgkwm!Telegram.TelegramDesktop.Store\");\n"
    "            } else if (_wcsicmp(pe.szExeFile, L\"WhatsApp.exe\") == 0) {\n"
    "                tryAdd(L\"whatsapp\", L\"5319275A.WhatsAppDesktop_cv1g1gvanyjgm!App\");\n"
    "            }\n"
    "        }\n"
    "        CloseHandle(snap);\n"
    "    }\n"
    "}\n\n"
    "std::vector<NotifyRule>& NotifyRules() {\n"
    "    if (!g_notifyRulesRead) {\n"
    "        g_notifyRulesRead = true;\n"
    "        g_notifyRules = NotifyRulesFromText(\n"
    "            GetUserStringValue(L\"notifyRules\", kLyricsAppsRoom));\n"
    "        SeedCommonChatNotifyApps();\n"
    "    }\n"
    "    return g_notifyRules;\n"
    "}",
    "NotifyRules_SeedChatApps",
)

# Per-app dedupe helper + filetime helper + bubble host pointer
_share_sub(
    "std::vector<IslandToast> g_islandToasts;\n",
    "std::vector<IslandToast> g_islandToasts;\n"
    "SRWLOCK g_recentNotifLock = SRWLOCK_INIT;\n"
    "std::vector<std::pair<std::wstring, double>> g_recentNotifAt;\n"
    "std::unique_ptr<island_bubble::NotifyBubbleHost> g_underIslandBubble;\n"
    "std::function<void()> g_destroyBubbleGlass;\n\n"
    "inline long long CurrentFileTimeNow() {\n"
    "    FILETIME ft{};\n"
    "    GetSystemTimeAsFileTime(&ft);\n"
    "    return (long long)(((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime);\n"
    "}\n\n"
    "inline std::wstring NotifDedupeKey(const std::wstring& raw) {\n"
    "    std::wstring low = raw;\n"
    "    for (auto& ch : low) { if (ch >= L'A' && ch <= L'Z') ch = (WCHAR)(ch - L'A' + L'a'); }\n"
    "    if (low.find(L\"weixin\") != std::wstring::npos || low.find(L\"wechat\") != std::wstring::npos) return L\"wechat\";\n"
    "    if (low == L\"qq\" || low.find(L\"qq.exe\") != std::wstring::npos || low.find(L\"qqnt\") != std::wstring::npos) return L\"qq\";\n"
    "    if (low.find(L\"discord\") != std::wstring::npos) return L\"discord\";\n"
    "    if (low.find(L\"telegram\") != std::wstring::npos) return L\"telegram\";\n"
    "    if (low.find(L\"whatsapp\") != std::wstring::npos) return L\"whatsapp\";\n"
    "    if (low.find(L\"wxwork\") != std::wstring::npos) return L\"wxwork\";\n"
    "    if (low.find(L\"dingtalk\") != std::wstring::npos) return L\"dingtalk\";\n"
    "    if (low.find(L\"kook\") != std::wstring::npos) return L\"kook\";\n"
    "    PCWSTR base = PathFindFileNameW(low.c_str());\n"
    "    return base ? std::wstring(base) : low;\n"
    "}\n\n"
    "inline void NoteRecentAppNotification(const std::wstring& appId) {\n"
    "    if (appId.empty()) return;\n"
    "    const std::wstring key = NotifDedupeKey(appId);\n"
    "    const double now = NowSeconds();\n"
    "    AcquireSRWLockExclusive(&g_recentNotifLock);\n"
    "    bool found = false;\n"
    "    for (auto& kv : g_recentNotifAt) {\n"
    "        if (kv.first == key) { kv.second = now; found = true; break; }\n"
    "    }\n"
    "    if (!found) {\n"
    "        if (g_recentNotifAt.size() > 64) g_recentNotifAt.erase(g_recentNotifAt.begin());\n"
    "        g_recentNotifAt.push_back({key, now});\n"
    "    }\n"
    "    ReleaseSRWLockExclusive(&g_recentNotifLock);\n"
    "}\n\n"
    "inline bool WasRecentlyNotified(const std::wstring& appId, double windowSec = 4.0) {\n"
    "    if (appId.empty()) return false;\n"
    "    const std::wstring key = NotifDedupeKey(appId);\n"
    "    const double now = NowSeconds();\n"
    "    bool hit = false;\n"
    "    AcquireSRWLockShared(&g_recentNotifLock);\n"
    "    for (const auto& kv : g_recentNotifAt) {\n"
    "        if (kv.first == key && (now - kv.second) < windowSec) { hit = true; break; }\n"
    "    }\n"
    "    ReleaseSRWLockShared(&g_recentNotifLock);\n"
    "    return hit;\n"
    "}\n",
    "Notif_DedupeHelpers",
)

_share_sub(
    "constexpr UINT WM_APP_TOASTS_CHANGED = WM_APP + 56;",
    "constexpr UINT WM_APP_TOASTS_CHANGED = WM_APP + 56;\n\n"
    "void EmitTrayBalloonToast(const std::wstring& program, const std::wstring& title, const std::wstring& body) {\n"
    "    if (program.empty() || WasRecentlyNotified(program, 3.0)) return;\n"
    "    extern std::atomic<HWND> g_islandWnd;\n"
    "    extern std::wstring AppDisplayName(const std::wstring&);\n"
    "    extern long long NowStamp();\n"
    "    HWND island = g_islandWnd.load();\n"
    "    if (!island || !IsWindow(island)) return;\n"
    "    IslandToast bt;\n"
    "    bt.appId = program;\n"
    "    bt.id = -NowStamp();\n"
    "    bt.arrival = CurrentFileTimeNow();\n"
    "    bt.title = !title.empty() ? title : AppDisplayName(program);\n"
    "    bt.text = body;\n"
    "    bt.fullText = body;\n"
    "    QueueIslandToast(std::move(bt));\n"
    "    PostMessage(island, WM_APP_TOAST, 0, 0);\n"
    "}\n",
    "EmitTrayBalloonToast_AfterDecl",
)

# Channel 1: ToastThreadProc adds zero-CPU FindFirstChangeNotificationW watcher & faster retry
_share_sub(
    "    const HANDLE events[] = {g_toastStopEvent, g_toastChangedEvent};\n"
    "    while (WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE,\n"
    "                                  INFINITE) == WAIT_OBJECT_0 + 1) {\n"
    "        // Written right after the state changes, or a little later (some\n"
    "        // apps' notifications, like WhatsApp's, land after a moment):\n"
    "        // looked for a few times, until one is there.\n"
    "        std::vector<std::wstring> apps;\n"
    "        std::vector<IslandToast> toasts;\n"
    "        bool stopping = false;\n"
    "        for (DWORD wait : {150, 350, 700, 1500}) {",
    "    WCHAR notifDir[MAX_PATH]{};\n"
    "    HANDLE dirWatch = INVALID_HANDLE_VALUE;\n"
    "    if (ExpandEnvironmentStringsW(L\"%LOCALAPPDATA%\\\\Microsoft\\\\Windows\\\\Notifications\", notifDir, ARRAYSIZE(notifDir))) {\n"
    "        dirWatch = FindFirstChangeNotificationW(notifDir, FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);\n"
    "    }\n"
    "    HANDLE events[3] = {g_toastStopEvent, g_toastChangedEvent, dirWatch};\n"
    "    const DWORD eventCount = (dirWatch != INVALID_HANDLE_VALUE) ? 3u : 2u;\n"
    "    for (;;) {\n"
    "        const DWORD wr = WaitForMultipleObjects(eventCount, events, FALSE, INFINITE);\n"
    "        if (wr == WAIT_OBJECT_0) break;\n"
    "        if (wr != WAIT_OBJECT_0 + 1 && wr != WAIT_OBJECT_0 + 2) break;\n"
    "        if (wr == WAIT_OBJECT_0 + 2 && dirWatch != INVALID_HANDLE_VALUE) {\n"
    "            FindNextChangeNotification(dirWatch);\n"
    "        }\n"
    "        std::vector<std::wstring> apps;\n"
    "        std::vector<IslandToast> toasts;\n"
    "        bool stopping = false;\n"
    "        for (DWORD wait : {40, 160, 400, 900}) {",
    "ToastThreadProc_DirWatcher",
)

_share_sub(
    "    if (notifier) {\n"
    "        DestroyWindow(notifier);\n"
    "    }\n"
    "    UnregisterClass(kNotifierClassName, g_module);",
    "    if (dirWatch != INVALID_HANDLE_VALUE) {\n"
    "        FindCloseChangeNotification(dirWatch);\n"
    "    }\n"
    "    if (notifier) {\n"
    "        DestroyWindow(notifier);\n"
    "    }\n"
    "    UnregisterClass(kNotifierClassName, g_module);",
    "ToastThreadProc_CloseDirWatcher",
)

# Channel 2: Win32 tray balloons (NIF_INFO) in OnTrayNotify
_share_sub(
    "    bool changed = false;\n"
    "    HWND askAgain = nullptr;",
    "    bool changed = false;\n"
    "    HWND askAgain = nullptr;\n"
    "    bool hasBalloon = false;\n"
    "    std::wstring balloonProgram, balloonTitle, balloonBody;",
    "OnTrayNotify_BalloonVars",
)

_share_sub(
    "            if ((nid.uFlags & NIF_STATE) && (nid.dwStateMask & NIS_HIDDEN)) {\n"
    "                it->hidden = (nid.dwState & NIS_HIDDEN) != 0;\n"
    "            }\n"
    "            changed = true;",
    "            if ((nid.uFlags & NIF_STATE) && (nid.dwStateMask & NIS_HIDDEN)) {\n"
    "                it->hidden = (nid.dwState & NIS_HIDDEN) != 0;\n"
    "            }\n"
    "            if ((nid.uFlags & NIF_INFO) &&\n"
    "                copyData->cbData >= offsetof(TrayNotifyData, nid) +\n"
    "                                        offsetof(NotifyIconData32, dwInfoFlags)) {\n"
    "                nid.szInfo[ARRAYSIZE(nid.szInfo) - 1] = L'\\0';\n"
    "                nid.szInfoTitle[ARRAYSIZE(nid.szInfoTitle) - 1] = L'\\0';\n"
    "                if (nid.szInfo[0] || nid.szInfoTitle[0]) {\n"
    "                    hasBalloon = true;\n"
    "                    balloonProgram = it->key.substr(0, it->key.find(L'|'));\n"
    "                    balloonTitle = nid.szInfoTitle;\n"
    "                    balloonBody = nid.szInfo;\n"
    "                }\n"
    "            }\n"
    "            changed = true;",
    "OnTrayNotify_CaptureBalloon",
)

_share_sub(
    "    ReleaseSRWLockExclusive(&g_trayIconsLock);\n"
    "    if (askAgain) {\n"
    "        static const UINT taskbarCreated =\n"
    "            RegisterWindowMessage(L\"TaskbarCreated\");\n"
    "        PostMessage(askAgain, taskbarCreated, 0, 0);\n"
    "    }",
    "    ReleaseSRWLockExclusive(&g_trayIconsLock);\n"
    "    if (hasBalloon && !balloonProgram.empty()) {\n"
    "        extern void EmitTrayBalloonToast(const std::wstring&, const std::wstring&, const std::wstring&);\n"
    "        EmitTrayBalloonToast(balloonProgram, balloonTitle, balloonBody);\n"
    "    }\n"
    "    if (askAgain) {\n"
    "        static const UINT taskbarCreated =\n"
    "            RegisterWindowMessage(L\"TaskbarCreated\");\n"
    "        PostMessage(askAgain, taskbarCreated, 0, 0);\n"
    "    }",
    "OnTrayNotify_EmitBalloon",
)

# Channel 3: Upgrade Island::CheckTrayBlinks for WeChat/Weixin/WXWork/DingTalk + fallback chat apps
_share_sub(
    "void Island::CheckTrayBlinks() {\n"
    "    static constexpr PCWSTR kBlinkingApps[] = {L\"WeChat.exe\", L\"Weixin.exe\",\n"
    "                                               L\"WXWork.exe\", L\"DingTalk.exe\"};\n"
    "    const double now = NowSeconds();\n"
    "    std::vector<std::wstring> started;\n"
    "    AcquireSRWLockShared(&g_trayIconsLock);\n"
    "    for (const auto& icon : g_trayIcons) {\n"
    "        const std::wstring program = icon.key.substr(0, icon.key.find(L'|'));\n"
    "        PCWSTR file = PathFindFileName(program.c_str());\n"
    "        if (std::none_of(std::begin(kBlinkingApps), std::end(kBlinkingApps),\n"
    "                         [&](PCWSTR name) {\n"
    "                             return _wcsicmp(name, file) == 0;\n"
    "                         })) {\n"
    "            continue;\n"
    "        }\n"
    "        auto it = std::find_if(\n"
    "            m_trayBlinks.begin(), m_trayBlinks.end(),\n"
    "            [&](const TrayBlink& blink) { return blink.key == icon.key; });\n"
    "        if (it == m_trayBlinks.end()) {\n"
    "            m_trayBlinks.push_back(\n"
    "                {icon.key, icon.serial, icon.hidden, now, 0, false});\n"
    "            continue;\n"
    "        }\n"
    "        if (it->serial == icon.serial && it->hidden == icon.hidden) {\n"
    "            continue;\n"
    "        }\n"
    "        it->serial = icon.serial;\n"
    "        it->hidden = icon.hidden;\n"
    "        if (now - it->last > 2.0) {\n"
    "            it->changes = 0;\n"
    "            it->blinking = false;\n"
    "        }\n"
    "        it->last = now;\n"
    "        if (++it->changes >= 4 && !it->blinking) {\n"
    "            it->blinking = true;\n"
    "            started.push_back(program);\n"
    "        }\n"
    "    }\n"
    "    ReleaseSRWLockShared(&g_trayIconsLock);\n"
    "    // (Icons gone: forgotten.)\n"
    "    std::erase_if(m_trayBlinks, [](const TrayBlink& blink) {\n"
    "        AcquireSRWLockShared(&g_trayIconsLock);\n"
    "        const bool present = std::any_of(\n"
    "            g_trayIcons.begin(), g_trayIcons.end(),\n"
    "            [&](const TrayIcon& icon) { return icon.key == blink.key; });\n"
    "        ReleaseSRWLockShared(&g_trayIconsLock);\n"
    "        return !present;\n"
    "    });\n"
    "    for (const auto& program : started) {\n"
    "        IslandToast toast;\n"
    "        toast.appId = program;\n"
    "        ForEachIsland([&](Island& island) { island.AddUnread(toast); });\n"
    "    }\n"
    "}",
    "void Island::CheckTrayBlinks() {\n"
    "    static constexpr PCWSTR kBlinkingApps[] = {L\"WeChat.exe\", L\"Weixin.exe\",\n"
    "                                               L\"WXWork.exe\", L\"DingTalk.exe\"};\n"
    "    struct BlinkTrigger {\n"
    "        std::wstring program;\n"
    "        std::wstring tip;\n"
    "        bool onlyIfChanged;\n"
    "    };\n"
    "    const double now = NowSeconds();\n"
    "    static const double s_blinkReadyAt = now + 4.0;\n"
    "    std::vector<BlinkTrigger> started;\n"
    "    AcquireSRWLockShared(&g_trayIconsLock);\n"
    "    for (const auto& icon : g_trayIcons) {\n"
    "        const std::wstring program = icon.key.substr(0, icon.key.find(L'|'));\n"
    "        PCWSTR file = PathFindFileName(program.c_str());\n"
    "        if (std::none_of(std::begin(kBlinkingApps), std::end(kBlinkingApps),\n"
    "                         [&](PCWSTR name) {\n"
    "                             return _wcsicmp(name, file) == 0;\n"
    "                         })) {\n"
    "            continue;\n"
    "        }\n"
    "        auto it = std::find_if(\n"
    "            m_trayBlinks.begin(), m_trayBlinks.end(),\n"
    "            [&](const TrayBlink& blink) { return blink.key == icon.key; });\n"
    "        if (it == m_trayBlinks.end()) {\n"
    "            m_trayBlinks.push_back(\n"
    "                {icon.key, icon.serial, icon.hidden, now, 0, false, 0.0});\n"
    "            continue;\n"
    "        }\n"
    "        if (it->serial == icon.serial && it->hidden == icon.hidden) {\n"
    "            if (it->blinking && (now - it->last > 2.5)) {\n"
    "                it->blinking = false;\n"
    "                it->changes = 0;\n"
    "            }\n"
    "            continue;\n"
    "        }\n"
    "        it->serial = icon.serial;\n"
    "        it->hidden = icon.hidden;\n"
    "        if (now - it->last > 2.5) {\n"
    "            it->changes = 0;\n"
    "            it->blinking = false;\n"
    "        }\n"
    "        it->last = now;\n"
    "        if (now >= s_blinkReadyAt) {\n"
    "            if (++it->changes >= 3 && !it->blinking) {\n"
    "                it->blinking = true;\n"
    "                it->lastEmit = now;\n"
    "                started.push_back({program, icon.tip, false});\n"
    "            } else if (it->blinking && (now - it->lastEmit >= 5.0) &&\n"
    "                       NormNotifyToken(program) == L\"wechat\") {\n"
    "                it->lastEmit = now;\n"
    "                started.push_back({program, icon.tip, true});\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    ReleaseSRWLockShared(&g_trayIconsLock);\n"
    "    std::erase_if(m_trayBlinks, [](const TrayBlink& blink) {\n"
    "        AcquireSRWLockShared(&g_trayIconsLock);\n"
    "        const bool present = std::any_of(\n"
    "            g_trayIcons.begin(), g_trayIcons.end(),\n"
    "            [&](const TrayIcon& icon) { return icon.key == blink.key; });\n"
    "        ReleaseSRWLockShared(&g_trayIconsLock);\n"
    "        return !present;\n"
    "    });\n"
    "    for (const auto& trig : started) {\n"
    "        const std::wstring& program = trig.program;\n"
    "        const std::wstring& tip = trig.tip;\n"
    "        if (!trig.onlyIfChanged && WasRecentlyNotified(program, 2.5)) continue;\n"
    "        const std::wstring tok = NormNotifyToken(program);\n"
    "        std::wstring dispName = (tok == L\"wechat\")\n"
    "            ? std::wstring(ShareText(L\"WeChat\", L\"\\u5fae\\u4fe1\", L\"WeChat\"))\n"
    "            : (tok == L\"qq\") ? std::wstring(L\"QQ\")\n"
    "            : AppDisplayName(program);\n"
    "        std::wstring fallbackBody = tip;\n"
    "        if (fallbackBody.empty() || _wcsicmp(fallbackBody.c_str(), dispName.c_str()) == 0 ||\n"
    "            _wcsicmp(fallbackBody.c_str(), L\"WeChat\") == 0 || _wcsicmp(fallbackBody.c_str(), L\"Weixin\") == 0 ||\n"
    "            fallbackBody == L\"\\u5fae\\u4fe1\") {\n"
    "            fallbackBody = ShareText(L\"New message\", L\"\\u6536\\u5230\\u65b0\\u6d88\\u606f\", L\"Nouveau message\");\n"
    "        }\n"
    "        if (tok == L\"wechat\") {\n"
    "            static SRWLOCK s_wcLastLock = SRWLOCK_INIT;\n"
    "            static std::wstring s_wcLastSender;\n"
    "            static std::wstring s_wcLastMsg;\n"
    "            const bool onlyIfChanged = trig.onlyIfChanged;\n"
    "            // Read real sender/message preview via read-only UIAutomation on a background thread (0% idle CPU, 0 UI blocking).\n"
    "            std::thread([program, dispName, fallbackBody, onlyIfChanged]() {\n"
    "                const auto preview = wechat_uia::ReadLatestUnread(program);\n"
    "                const bool hasPreview = preview.ok && (!preview.sender.empty() || !preview.message.empty());\n"
    "                if (onlyIfChanged) {\n"
    "                    if (!hasPreview) return;\n"
    "                    AcquireSRWLockShared(&s_wcLastLock);\n"
    "                    const bool same = (preview.sender == s_wcLastSender && preview.message == s_wcLastMsg);\n"
    "                    ReleaseSRWLockShared(&s_wcLastLock);\n"
    "                    if (same) return;\n"
    "                }\n"
    "                if (hasPreview) {\n"
    "                    AcquireSRWLockExclusive(&s_wcLastLock);\n"
    "                    s_wcLastSender = preview.sender;\n"
    "                    s_wcLastMsg = preview.message;\n"
    "                    ReleaseSRWLockExclusive(&s_wcLastLock);\n"
    "                }\n"
    "                if (!onlyIfChanged && WasRecentlyNotified(program, 2.5)) return;\n"
    "                HWND island = g_islandWnd.load();\n"
    "                if (!island || !IsWindow(island)) return;\n"
    "                IslandToast toast;\n"
    "                toast.appId = program;\n"
    "                toast.id = -NowStamp();\n"
    "                toast.arrival = CurrentFileTimeNow();\n"
    "                if (preview.ok && !preview.message.empty()) {\n"
    "                    toast.title = !preview.sender.empty() ? preview.sender : dispName;\n"
    "                    toast.text = preview.message;\n"
    "                    toast.fullText = preview.message;\n"
    "                } else if (preview.ok && !preview.sender.empty()) {\n"
    "                    toast.title = preview.sender;\n"
    "                    toast.text = fallbackBody;\n"
    "                    toast.fullText = fallbackBody;\n"
    "                } else {\n"
    "                    toast.title = dispName;\n"
    "                    toast.text = fallbackBody;\n"
    "                    toast.fullText = fallbackBody;\n"
    "                }\n"
    "                QueueIslandToast(std::move(toast));\n"
    "                PostMessage(island, WM_APP_TOAST, 0, 0);\n"
    "            }).detach();\n"
    "            continue;\n"
    "        }\n"
    "        HWND island = g_islandWnd.load();\n"
    "        if (!island || !IsWindow(island)) continue;\n"
    "        IslandToast toast;\n"
    "        toast.appId = program;\n"
    "        toast.id = -NowStamp();\n"
    "        toast.arrival = CurrentFileTimeNow();\n"
    "        toast.title = dispName;\n"
    "        toast.text = fallbackBody;\n"
    "        toast.fullText = fallbackBody;\n"
    "        QueueIslandToast(std::move(toast));\n"
    "        PostMessage(island, WM_APP_TOAST, 0, 0);\n"
    "    }\n"
    "}",
    "CheckTrayBlinks_EmitBubble",
)

# Route app notifications through NotifyBubbleHost directly under the Island
_share_sub(
    "    if (toasts.empty() && m_waitingToasts.empty()) {\n"
    "        return;\n"
    "    }",
    "    if (m_main && g_bannerEnabled && !BannerPlaced() && m_visible && !IsExclusiveFullscreen() &&\n"
    "        !((m_minimized || m_barHidden) && !g_bannerWhenMinimized) && !m_notifications.IsOpen()) {\n"
    "        static GlassLayer s_bubbleGlass;\n"
    "        if (!g_underIslandBubble) {\n"
    "            g_destroyBubbleGlass = [] { s_bubbleGlass.Destroy(); };\n"
    "            g_underIslandBubble = std::make_unique<island_bubble::NotifyBubbleHost>();\n"
    "            island_bubble::BubbleCallbacks bcb;\n"
    "            bcb.queryAnchor = [](RECT& outPill, HMONITOR& outMon, bool& outBottom) -> bool {\n"
    "                Island* main = MainIsland();\n"
    "                if (!main) return false;\n"
    "                outPill = {main->m_position.x + (LONG)main->m_pill.left,\n"
    "                           main->m_position.y + (LONG)main->m_pill.top,\n"
    "                           main->m_position.x + (LONG)main->m_pill.right,\n"
    "                           main->m_position.y + (LONG)main->m_pill.bottom};\n"
    "                outMon = main->m_monitorHandle;\n"
    "                outBottom = main->AtBottom();\n"
    "                return true;\n"
    "            };\n"
    "            bcb.onOpen = [](const island_bubble::BubbleNotification& n) {\n"
    "                ToastReply rep;\n"
    "                rep.launch = n.launchArgs;\n"
    "                rep.launchType = n.launchType;\n"
    "                rep.arguments = n.replyArguments;\n"
    "                rep.activationType = n.replyActivationType;\n"
    "                OpenNotification(n.appId, rep);\n"
    "            };\n"
    "            bcb.onNativeReply = [](const island_bubble::BubbleNotification& n, const std::wstring& txt) -> bool {\n"
    "                return ActivateToast(n.appId, n.replyArguments, n.replyActivationType, n.replyInputId, txt);\n"
    "            };\n"
    "            bcb.onMuteApp = [](const std::wstring& appId) {\n"
    "                if (appId.empty()) return;\n"
    "                const std::wstring key = NotificationAppKey(appId);\n"
    "                NoteNotifyApp(key);\n"
    "                for (auto& r : NotifyRules()) {\n"
    "                    if (_wcsicmp(r.appId.c_str(), appId.c_str()) == 0 ||\n"
    "                        (!key.empty() && _wcsicmp(r.appId.c_str(), key.c_str()) == 0)) {\n"
    "                        r.mode = kNotifyHidden;\n"
    "                    }\n"
    "                }\n"
    "                SaveNotifyRules();\n"
    "                if (Island* main = MainIsland()) {\n"
    "                    if (main->m_notifications.IsOpen()) main->m_notifications.Refresh();\n"
    "                }\n"
    "            };\n"
    "            bcb.onUpdateGlass = [](HWND owner, POINT winPos, SIZE winSize,\n"
    "                                   D2D1_RECT_F cardRectPx, float radiusPx,\n"
    "                                   float opacity, bool show) {\n"
    "                if (!show || !owner || opacity <= 0.01f) {\n"
    "                    s_bubbleGlass.Hide();\n"
    "                    return;\n"
    "                }\n"
    "                GlassShape shape;\n"
    "                shape.rect = cardRectPx;\n"
    "                shape.radius = radiusPx;\n"
    "                shape.tint = Bg(GlassTint(LiquidTint()));\n"
    "                shape.opacity = opacity;\n"
    "                s_bubbleGlass.Show(owner, winPos, winSize, {shape});\n"
    "            };\n"
    "            g_underIslandBubble->SetCallbacks(std::move(bcb));\n"
    "        }\n"
    "        auto resolveHighResIcon = [](const std::wstring& appId, const std::wstring& tok) -> HICON {\n"
    "            // 1. Prefer high-res 48x48 EXE icon via SHGetImageList(SHIL_EXTRALARGE) / ExtractIconExW\n"
    "            if (!appId.empty() && appId.find(L'.') != std::wstring::npos &&\n"
    "                GetFileAttributesW(appId.c_str()) != INVALID_FILE_ATTRIBUTES) {\n"
    "                SHFILEINFOW sfi{};\n"
    "                if (SHGetFileInfoW(appId.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {\n"
    "                    IImageList* il = nullptr;\n"
    "                    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&il))) && il) {\n"
    "                        HICON hi = nullptr;\n"
    "                        il->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hi);\n"
    "                        il->Release();\n"
    "                        if (hi) return hi;\n"
    "                    }\n"
    "                }\n"
    "                HICON largeIc = nullptr;\n"
    "                ExtractIconExW(appId.c_str(), 0, &largeIc, nullptr, 1);\n"
    "                if (largeIc) return largeIc;\n"
    "            }\n"
    "            // 2. Packaged / Start Menu AppsFolder icon via IShellItemImageFactory (48x48)\n"
    "            if (!appId.empty()) {\n"
    "                winrt::com_ptr<IShellItemImageFactory> factory;\n"
    "                if (SUCCEEDED(SHCreateItemInKnownFolder(kFOLDERID_AppsFolder, 0,\n"
    "                                                        appId.c_str(),\n"
    "                                                        IID_PPV_ARGS(factory.put()))) && factory) {\n"
    "                    HBITMAP hbm = nullptr;\n"
    "                    if (SUCCEEDED(factory->GetImage({48, 48}, SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT, &hbm)) && hbm) {\n"
    "                        BITMAP bm{};\n"
    "                        HBITMAP mask = nullptr;\n"
    "                        HICON hi = nullptr;\n"
    "                        if (GetObjectW(hbm, sizeof(bm), &bm)) {\n"
    "                            mask = CreateBitmap(bm.bmWidth, bm.bmHeight, 1, 1, nullptr);\n"
    "                            ICONINFO ii{TRUE, 0, 0, mask, hbm};\n"
    "                            hi = CreateIconIndirect(&ii);\n"
    "                        }\n"
    "                        if (mask) DeleteObject(mask);\n"
    "                        DeleteObject(hbm);\n"
    "                        if (hi) return hi;\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            // 3. Fallback: resolve running exe path from tray icon and grab its 48x48 exe icon\n"
    "            std::wstring trayExe;\n"
    "            HICON trayCopy = nullptr;\n"
    "            AcquireSRWLockShared(&g_trayIconsLock);\n"
    "            for (const auto& ti : g_trayIcons) {\n"
    "                const std::wstring prog = ti.key.substr(0, ti.key.find(L'|'));\n"
    "                if (NormNotifyToken(prog) == tok) {\n"
    "                    trayExe = prog;\n"
    "                    if (ti.icon && ti.icon->icon) trayCopy = CopyIcon(ti.icon->icon);\n"
    "                    break;\n"
    "                }\n"
    "            }\n"
    "            ReleaseSRWLockShared(&g_trayIconsLock);\n"
    "            if (!trayExe.empty() && GetFileAttributesW(trayExe.c_str()) != INVALID_FILE_ATTRIBUTES) {\n"
    "                SHFILEINFOW sfi{};\n"
    "                if (SHGetFileInfoW(trayExe.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {\n"
    "                    IImageList* il = nullptr;\n"
    "                    if (SUCCEEDED(SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&il))) && il) {\n"
    "                        HICON hi = nullptr;\n"
    "                        il->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hi);\n"
    "                        il->Release();\n"
    "                        if (hi) { if (trayCopy) DestroyIcon(trayCopy); return hi; }\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            return trayCopy;\n"
    "        };\n"
    "        for (auto it = toasts.begin(); it != toasts.end();) {\n"
    "            if (!it->appId.empty() && !it->sticky && !it->glyph && !it->card && !it->urgent) {\n"
    "                NoteRecentAppNotification(it->appId);\n"
    "                island_bubble::BubbleNotification bn;\n"
    "                bn.id = it->id;\n"
    "                bn.appId = it->appId;\n"
    "                const std::wstring tok = NormNotifyToken(it->appId);\n"
    "                bn.appName = (tok == L\"wechat\")\n"
    "                    ? std::wstring(ShareText(L\"WeChat\", L\"\\u5fae\\u4fe1\", L\"WeChat\"))\n"
    "                    : (tok == L\"qq\") ? std::wstring(L\"QQ\")\n"
    "                    : AppDisplayName(it->appId);\n"
    "                const bool showContent = g_showNotificationContent.load();\n"
    "                bn.title = showContent ? it->title : bn.appName;\n"
    "                bn.text = showContent ? it->text : std::wstring(ShareText(L\"New notification\", L\"\\u65b0\\u901a\\u77e5\", L\"Nouvelle notification\"));\n"
    "                bn.fullText = showContent ? it->fullText : std::wstring();\n"
    "                if (showContent) {\n"
    "                    bn.iconImagePath = it->image;\n"
    "                    bn.iconCircle = it->imageCircle;\n"
    "                    bn.iconImageData = it->imageData;\n"
    "                }\n"
    "                bn.canNativeReply = it->reply.CanReply();\n"
    "                bn.replyPlaceholder = it->reply.placeholder;\n"
    "                bn.replyInputId = it->reply.inputId;\n"
    "                bn.replyArguments = it->reply.arguments;\n"
    "                bn.replyActivationType = it->reply.activationType;\n"
    "                bn.launchArgs = it->reply.launch;\n"
    "                bn.launchType = it->reply.launchType;\n"
    "                bn.isChatApp = island_bubble::IsKnownChatApp(it->appId);\n"
    "                bn.durationMs = it->shownMs ? it->shownMs : BannerShownMs();\n"
    "                HICON hi = resolveHighResIcon(it->appId, tok);\n"
    "                bn.appHicon = hi;\n"
    "                g_underIslandBubble->Push(std::move(bn));\n"
    "                if (hi) DestroyIcon(hi);\n"
    "                it = toasts.erase(it);\n"
    "            } else {\n"
    "                ++it;\n"
    "            }\n"
    "        }\n"
    "    }\n"
    "    if (toasts.empty() && m_waitingToasts.empty()) {\n"
    "        return;\n"
    "    }",
    "ShowToasts_RouteToUnderIslandBubble",
)

# Dismiss bubble when global bannerEnabled is toggled OFF
_share_sub(
    "        case IslandPref::Banner:\n"
    "            g_settings.islandBanner = on;\n"
    "            g_bannerEnabled = on;\n"
    "            break;",
    "        case IslandPref::Banner:\n"
    "            g_settings.islandBanner = on;\n"
    "            g_bannerEnabled = on;\n"
    "            if (!on && g_underIslandBubble) g_underIslandBubble->Dismiss();\n"
    "            break;",
    "BannerPref_DismissBubble",
)

# Faísca's notification sound replaces the Windows toast sound
_share_sub(
    "        if (m_main && newest && (!g_islandQuiet || newest->priority) &&\n"
    "            m_visible && !m_urgentRinging) {\n"
    "            PlayToastSound(newest->appId, newest->sound);\n"
    "        }",
    "        if (m_main && newest && (!g_islandQuiet || newest->priority) &&\n"
    "            m_visible && !m_urgentRinging) {\n"
    "            bool petWillPlay = false;\n"
    "            if (m_petTimerOn && !m_petAsleep && PetReactionOn(kPetReactNotify) &&\n"
    "                g_petSoundsOn.load(std::memory_order_relaxed)) {\n"
    "                AcquireSRWLockShared(&g_petSoundSetupLock);\n"
    "                petWillPlay = g_petSoundSetup.list[(int)PetSound::Notify].on;\n"
    "                ReleaseSRWLockShared(&g_petSoundSetupLock);\n"
    "            }\n"
    "            if (!petWillPlay ||\n"
    "                PetSay(PetSound::Notify) != PetSoundOutcome::Played) {\n"
    "                PlayToastSound(newest->appId, newest->sound);\n"
    "            }\n"
    "        }",
    "ToastSound_PetReplacesWindows",
)

# Destroy bubble cleanly when main Island destroys
_share_sub(
    "        StopTrayPlacesSender();\n"
    "        UpdateWindowsQuiet(false);\n"
    "        g_islandWnd = nullptr;",
    "        if (g_underIslandBubble) { g_underIslandBubble->Shutdown(); g_underIslandBubble.reset(); }\n"
    "        if (g_destroyBubbleGlass) { g_destroyBubbleGlass(); g_destroyBubbleGlass = nullptr; }\n"
    "        StopTrayPlacesSender();\n"
    "        UpdateWindowsQuiet(false);\n"
    "        g_islandWnd = nullptr;",
    "IslandDestroy_ShutdownBubble",
)

# Per-app ON/OFF toggle switch on every NotifyRuleCard
_share_sub(
    "    struct NotifyRuleCard {\n"
    "        D2D1_RECT_F card{};\n"
    "        D2D1_RECT_F mode{};\n"
    "        D2D1_RECT_F priority{};\n"
    "        D2D1_RECT_F hide{};\n"
    "    };",
    "    struct NotifyRuleCard {\n"
    "        D2D1_RECT_F card{};\n"
    "        D2D1_RECT_F toggle{};\n"
    "        D2D1_RECT_F mode{};\n"
    "        D2D1_RECT_F priority{};\n"
    "        D2D1_RECT_F hide{};\n"
    "    };",
    "NotifyRuleCard_AddToggleRect",
)

_share_sub(
    "        NotifyMode,\n"
    "        NotifyPriority,\n"
    "        NotifyHide,",
    "        NotifyToggle,\n"
    "        NotifyMode,\n"
    "        NotifyPriority,\n"
    "        NotifyHide,",
    "ControlPanelPart_AddNotifyToggle",
)

_share_sub(
    "                NotifyRuleCard parts;\n"
    "                parts.card = {left, cardTop, right, cardTop + card};\n"
    "                const float lineTop = cardTop + std::round(32 * s);",
    "                NotifyRuleCard parts;\n"
    "                parts.card = {left, cardTop, right, cardTop + card};\n"
    "                parts.toggle = {right - inset - std::round(34 * s),\n"
    "                                cardTop + std::round(8 * s),\n"
    "                                right - inset,\n"
    "                                cardTop + std::round(26 * s)};\n"
    "                const float lineTop = cardTop + std::round(32 * s);",
    "NotifyRuleCard_LayoutToggle",
)

_share_sub(
    "                case SettingKind::NotifyRules:\n"
    "                    for (size_t i = 0; i < m_ruleCards.size(); i++) {\n"
    "                        if (PointInRect(list, m_ruleCards[i].mode)) {",
    "                case SettingKind::NotifyRules:\n"
    "                    for (size_t i = 0; i < m_ruleCards.size(); i++) {\n"
    "                        if (PointInRect(list, m_ruleCards[i].toggle)) {\n"
    "                            return {Part::NotifyToggle, (int)i};\n"
    "                        }\n"
    "                        if (PointInRect(list, m_ruleCards[i].mode)) {",
    "NotifyRuleCard_HitTestToggle",
)

_share_sub(
    "                const bool here =\n"
    "                    (m_hover.part == Part::NotifyMode ||\n"
    "                     m_hover.part == Part::NotifyPriority ||\n"
    "                     m_hover.part == Part::NotifyHide) &&\n"
    "                    m_hover.index == (int)i;",
    "                const bool here =\n"
    "                    (m_hover.part == Part::NotifyToggle ||\n"
    "                     m_hover.part == Part::NotifyMode ||\n"
    "                     m_hover.part == Part::NotifyPriority ||\n"
    "                     m_hover.part == Part::NotifyHide) &&\n"
    "                    m_hover.index == (int)i;",
    "NotifyRuleCard_HoverToggle",
)

_share_sub(
    "                brush->SetColor(Fg(0.95f));\n"
    "                DrawMarquee(target, brush, AppDisplayName(rule.appId),\n"
    "                            m_subtitleFormat.get(),\n"
    "                            {icon.right + inset, icon.top,\n"
    "                             shown.right - inset, icon.bottom},\n"
    "                            false);",
    "                const D2D1_RECT_F appToggle = lift(parts.toggle);\n"
    "                const bool appEnabled = (rule.mode != kNotifyHidden);\n"
    "                const float appOn = Hover(HoverKey(4269, id), appEnabled, appEnabled ? 1.0f : 0.0f);\n"
    "                brush->SetColor(Fg(appEnabled ? 0.95f : 0.45f));\n"
    "                DrawMarquee(target, brush, AppDisplayName(rule.appId),\n"
    "                            m_subtitleFormat.get(),\n"
    "                            {icon.right + inset, icon.top,\n"
    "                             appToggle.left - inset, icon.bottom},\n"
    "                            false);\n"
    "                DrawToggle(target, brush, appToggle, appOn);",
    "NotifyRuleCard_DrawToggle",
)

_share_sub(
    "        case Part::NotifyMode:\n"
    "        case Part::NotifyPriority:\n"
    "        case Part::NotifyHide: {\n"
    "            auto& rules = NotifyRules();",
    "        case Part::NotifyToggle:\n"
    "        case Part::NotifyMode:\n"
    "        case Part::NotifyPriority:\n"
    "        case Part::NotifyHide: {\n"
    "            auto& rules = NotifyRules();\n"
    "            if (hit.part == Part::NotifyToggle && hit.index >= 0 &&\n"
    "                hit.index < (int)rules.size()) {\n"
    "                NotifyRule& rule = rules[hit.index];\n"
    "                rule.mode = (rule.mode == kNotifyHidden) ? kNotifyUsual : kNotifyHidden;\n"
    "                SaveNotifyRules();\n"
    "                Render();\n"
    "                return true;\n"
    "            }",
    "NotifyRuleCard_ClickToggle",
)

# Remove noisy HSHELL_FLASH spam; add WeChat friendly name + all-app Notification Center tab merge
_share_sub(
    "    if (appId == L\"vlc.exe\") {\n"
    "        return L\"VLC\";\n"
    "    }",
    "    if (appId == L\"vlc.exe\") {\n"
    "        return L\"VLC\";\n"
    "    }\n"
    "    {\n"
    "        PCWSTR base = PathFindFileNameW(appId.c_str());\n"
    "        if (base && (_wcsicmp(base, L\"weixin.exe\") == 0 || _wcsicmp(base, L\"wechat.exe\") == 0)) {\n"
    "            return ShareText(L\"WeChat\", L\"\\u5fae\\u4fe1\", L\"WeChat\");\n"
    "        }\n"
    "    }",
    "AppDisplayName_WeChatFriendly",
)

_share_sub(
    "        if (toast.arrival <= m_clearedUntil ||\n"
    "            std::find(m_dismissed.begin(), m_dismissed.end(), toast.id) !=\n"
    "                m_dismissed.end() ||\n"
    "            std::none_of(apps.begin(), apps.end(), [&](const std::wstring& id) {\n"
    "                return _wcsicmp(id.c_str(), toast.appId.c_str()) == 0;\n"
    "            })) {\n"
    "            continue;\n"
    "        }",
    "        if (toast.arrival <= m_clearedUntil ||\n"
    "            std::find(m_dismissed.begin(), m_dismissed.end(), toast.id) !=\n"
    "                m_dismissed.end()) {\n"
    "            continue;\n"
    "        }",
    "NotificationPanel_KeptCounts_AllApps",
)

_share_sub(
    "    AcquireSRWLockExclusive(&g_keptToastsLock);\n"
    "    std::erase_if(g_keptToasts, [&](const KeptToast& kept) {\n"
    "        return countOf(kept.toast.appId) < 0 && now - kept.since > 10;\n"
    "    });\n"
    "    for (auto it = g_keptToasts.rbegin(); it != g_keptToasts.rend(); ++it) {\n"
    "        const IslandToast& toast = it->toast;\n"
    "        const int count = countOf(toast.appId);\n"
    "        auto sameApp = [&](const Notification& n) {\n"
    "            return _wcsicmp(n.appId.c_str(), toast.appId.c_str()) == 0;\n"
    "        };\n"
    "        if (count < 0 || toast.arrival <= m_clearedUntil ||\n"
    "            std::find(m_dismissed.begin(), m_dismissed.end(), toast.id) !=\n"
    "                m_dismissed.end() ||\n"
    "            std::any_of(m_notifications.begin(), m_notifications.end(),\n"
    "                        [&](const Notification& n) {\n"
    "                            return n.id == toast.id;\n"
    "                        }) ||\n"
    "            (count > 0 &&\n"
    "             std::count_if(m_notifications.begin(), m_notifications.end(),\n"
    "                           sameApp) >= count)) {\n"
    "            continue;\n"
    "        }",
    "    AcquireSRWLockExclusive(&g_keptToastsLock);\n"
    "    std::erase_if(g_keptToasts, [&](const KeptToast& kept) {\n"
    "        return now - kept.since > 86400.0;\n"
    "    });\n"
    "    for (auto it = g_keptToasts.rbegin(); it != g_keptToasts.rend(); ++it) {\n"
    "        const IslandToast& toast = it->toast;\n"
    "        if (toast.arrival <= m_clearedUntil ||\n"
    "            std::find(m_dismissed.begin(), m_dismissed.end(), toast.id) !=\n"
    "                m_dismissed.end() ||\n"
    "            std::any_of(m_notifications.begin(), m_notifications.end(),\n"
    "                        [&](const Notification& n) {\n"
    "                            return n.id == toast.id ||\n"
    "                                   (_wcsicmp(n.appId.c_str(), toast.appId.c_str()) == 0 &&\n"
    "                                    n.title == toast.title && n.text == toast.text &&\n"
    "                                    std::llabs(n.arrival - toast.arrival) < 50000000LL);\n"
    "                        })) {\n"
    "            continue;\n"
    "        }",
    "NotificationPanel_MergeKeptToasts_AllApps",
)

# Add lastEmit to TrayBlink for periodic WeChat re-checks while icon remains blinking
_share_sub(
    "    struct TrayBlink {\n"
    "        std::wstring key;\n"
    "        UINT serial;\n"
    "        bool hidden;\n"
    "        double last;\n"
    "        int changes;\n"
    "        bool blinking;\n"
    "    };",
    "    struct TrayBlink {\n"
    "        std::wstring key;\n"
    "        UINT serial;\n"
    "        bool hidden;\n"
    "        double last;\n"
    "        int changes;\n"
    "        bool blinking;\n"
    "        double lastEmit;\n"
    "    };",
    "TrayBlink_AddLastEmit",
)

# Immediately re-arm tray blink detection when the user switches to that app
_share_sub(
    "    // (Taken first: reading them takes them off every island's list.)\n"
    "    std::vector<std::wstring> seen;",
    "    for (auto& blink : m_trayBlinks) {\n"
    "        const std::wstring prog = blink.key.substr(0, blink.key.find(L'|'));\n"
    "        if (!prog.empty() && WindowMatchesApp(foreground, prog)) {\n"
    "            blink.blinking = false;\n"
    "            blink.changes = 0;\n"
    "        }\n"
    "    }\n"
    "    // (Taken first: reading them takes them off every island's list.)\n"
    "    std::vector<std::wstring> seen;",
    "OnForegroundChanged_ResetTrayBlinks",
)

# Record synthetic toasts (tray blink / balloon) into g_keptToasts on UI thread AFTER ApplyNotifyRules
_share_sub(
    "    // (The rules per app, for every island.)\n"
    "    ApplyNotifyRules(&toasts);\n"
    "    if (m_main) {",
    "    // (The rules per app, for every island.)\n"
    "    ApplyNotifyRules(&toasts);\n"
    "    if (m_main) {\n"
    "        constexpr size_t kMaxKeptToasts = 100;\n"
    "        bool anySynthetic = false;\n"
    "        for (const auto& toast : toasts) {\n"
    "            if (toast.id < 0 && !toast.appId.empty()) { anySynthetic = true; break; }\n"
    "        }\n"
    "        if (anySynthetic) {\n"
    "            AcquireSRWLockExclusive(&g_keptToastsLock);\n"
    "            for (const auto& toast : toasts) {\n"
    "                if (toast.id < 0 && !toast.appId.empty()) {\n"
    "                    g_keptToasts.push_back({toast, NowSeconds()});\n"
    "                }\n"
    "            }\n"
    "            if (g_keptToasts.size() > kMaxKeptToasts) {\n"
    "                g_keptToasts.erase(g_keptToasts.begin(), g_keptToasts.end() - kMaxKeptToasts);\n"
    "            }\n"
    "            ReleaseSRWLockExclusive(&g_keptToastsLock);\n"
    "        }\n"
    "    }\n"
    "    if (m_main) {",
    "ShowBanner_KeepSyntheticToasts",
)

# Collapsed Island click-through: track the actual rendered pill/line rect (not the expanded m_pill)
# and keep auto-hide wake strip to a 2 px screen-edge sliver so browser tabs below stay clickable.
text = replace_exact(
    text,
    f"    // The expanded pill's rect, in the window.{nl}"
    f"    D2D1_RECT_F m_pill{{}};",
    f"    // The expanded pill's rect, in the window.{nl}"
    f"    D2D1_RECT_F m_pill{{}};{nl}"
    f"    D2D1_RECT_F m_gpuPillHitRect{{}};{nl}"
    f"    D2D1_RECT_F m_gpuEdgeHitRect{{}};{nl}"
    f"    std::vector<RECT> m_gpuRgnRects;{nl}"
    f"    SIZE m_gpuRgnSize{{}};{nl}"
    f"    void UpdateGpuHitRegion();",
    "Island_GpuPillHitRectMembers"
)

text = replace_exact(
    text,
    f"void Island::Render(bool force) {{",
    f"void Island::UpdateGpuHitRegion() {{{nl}"
    f"    if (!m_useGpu || !m_hwnd) return;{nl}"
    f"    std::vector<RECT> rects;{nl}"
    f"    auto addR = [&](const D2D1_RECT_F& r, int pad) {{{nl}"
    f"        if (r.right <= r.left || r.bottom <= r.top) return;{nl}"
    f"        RECT rc{{{nl}"
    f"            std::clamp((LONG)std::floor(r.left) - pad, 0L, m_size.cx),{nl}"
    f"            std::clamp((LONG)std::floor(r.top) - pad, 0L, m_size.cy),{nl}"
    f"            std::clamp((LONG)std::ceil(r.right) + pad, 0L, m_size.cx),{nl}"
    f"            std::clamp((LONG)std::ceil(r.bottom) + pad, 0L, m_size.cy),{nl}"
    f"        }};{nl}"
    f"        if (rc.right > rc.left && rc.bottom > rc.top) rects.push_back(rc);{nl}"
    f"    }};{nl}"
    f"    if (!m_away && !g_clickThrough) {{{nl}"
    f"        const bool collapsed = (!m_bar && m_minimized) || (m_bar && m_barHidden);{nl}"
    f"        const D2D1_RECT_F activePill = (m_gpuPillHitRect.right > m_gpuPillHitRect.left){nl}"
    f"                                           ? m_gpuPillHitRect{nl}"
    f"                                           : (collapsed ? D2D1_RECT_F{{}} : m_pill);{nl}"
    f"        addR(activePill, collapsed ? 2 : 6);{nl}"
    f"        addR(m_gpuEdgeHitRect, 0);{nl}"
    f"        if (!m_bar && m_gearText.empty() && GearAmount(NowSeconds()) > 0.01f) {{{nl}"
    f"            addR(GearBubbleRect(), 4);{nl}"
    f"        }}{nl}"
    f"        if (m_bannerAmount > 0.01 && !BannerPlaced()) {{{nl}"
    f"            addR(BannerRect(), 6);{nl}"
    f"        }}{nl}"
    f"        for (const auto& gs : m_liquidShapes) {{{nl}"
    f"            if (gs.opacity > 0.01f) addR(gs.rect, 4);{nl}"
    f"        }}{nl}"
    f"        if (!IsRectEmpty(&m_petArea)) {{{nl}"
    f"            RECT pr{{{nl}"
    f"                std::clamp(m_petArea.left - 4, 0L, m_size.cx),{nl}"
    f"                std::clamp(m_petArea.top - 4, 0L, m_size.cy),{nl}"
    f"                std::clamp(m_petArea.right + 4, 0L, m_size.cx),{nl}"
    f"                std::clamp(m_petArea.bottom + 4, 0L, m_size.cy),{nl}"
    f"            }};{nl}"
    f"            if (pr.right > pr.left && pr.bottom > pr.top) rects.push_back(pr);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    bool same = (m_gpuRgnSize.cx == m_size.cx && m_gpuRgnSize.cy == m_size.cy &&{nl}"
    f"                 rects.size() == m_gpuRgnRects.size());{nl}"
    f"    if (same) {{{nl}"
    f"        for (size_t i = 0; i < rects.size(); ++i) {{{nl}"
    f"            if (!EqualRect(&rects[i], &m_gpuRgnRects[i])) {{ same = false; break; }}{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    if (same) return;{nl}"
    f"    HRGN rgn = CreateRectRgn(0, 0, 0, 0);{nl}"
    f"    if (!rgn) return;{nl}"
    f"    for (const RECT& rc : rects) {{{nl}"
    f"        HRGN part = CreateRectRgn(rc.left, rc.top, rc.right, rc.bottom);{nl}"
    f"        if (part) {{{nl}"
    f"            CombineRgn(rgn, rgn, part, RGN_OR);{nl}"
    f"            DeleteObject(part);{nl}"
    f"        }}{nl}"
    f"    }}{nl}"
    f"    if (!SetWindowRgn(m_hwnd, rgn, FALSE)) {{{nl}"
    f"        DeleteObject(rgn);{nl}"
    f"        return;{nl}"
    f"    }}{nl}"
    f"    m_gpuRgnRects = std::move(rects);{nl}"
    f"    m_gpuRgnSize = m_size;{nl}"
    f"}}{nl}{nl}"
    f"void Island::Render(bool force) {{",
    "Island_UpdateGpuHitRegion_Def"
)

text = replace_exact(
    text,
    f"    m_liquidShapes.clear();",
    f"    m_liquidShapes.clear();{nl}"
    f"    m_gpuPillHitRect = {{}};{nl}"
    f"    m_gpuEdgeHitRect = {{}};",
    "Island_ResetGpuPillHitRects"
)

text = replace_exact(
    text,
    f"    target->FillRectangle({nl}"
    f"        EdgeLineRect(length, (kLineHeight + kLineHoverGrowth + extra) * scale),{nl}"
    f"        brush);",
    f"    if (m_autoHidden) {{{nl}"
    f"        m_gpuEdgeHitRect = EdgeLineRect(length, 2.0f * scale);{nl}"
    f"    }}{nl}"
    f"    target->FillRectangle({nl}"
    f"        EdgeLineRect(length, (kLineHeight + kLineHoverGrowth + extra) * scale),{nl}"
    f"        brush);",
    "Island_FillEdgeStrip_GpuEdgeHitRect"
)

text = replace_exact(
    text,
    f"            const float k = std::min(std::max(clock, barLine), 1.0f);{nl}"
    f"            const float gray = std::clamp(barLine, 0.0f, 1.0f);",
    f"            m_gpuPillHitRect = rect;{nl}"
    f"            const float k = std::min(std::max(clock, barLine), 1.0f);{nl}"
    f"            const float gray = std::clamp(barLine, 0.0f, 1.0f);",
    "Island_BarCollapsed_GpuPillHitRect"
)

text = replace_exact(
    text,
    f"            if (liquid) {{{nl}"
    f"                addLiquid(m_pill, 0, (float)std::clamp(m_appear, 0.0, 1.0));{nl}"
    f"            }}{nl}"
    f"            target->FillRectangle(m_pill, brush.get());",
    f"            m_gpuPillHitRect = m_pill;{nl}"
    f"            if (liquid) {{{nl}"
    f"                addLiquid(m_pill, 0, (float)std::clamp(m_appear, 0.0, 1.0));{nl}"
    f"            }}{nl}"
    f"            target->FillRectangle(m_pill, brush.get());",
    "Island_BarExpanded_GpuPillHitRect"
)

text = replace_exact(
    text,
    f"        // Round ends, whichever way it stands (a notch: its curves' size).{nl}"
    f"        const float pillRadius =",
    f"        m_gpuPillHitRect = rect;{nl}"
    f"        // Round ends, whichever way it stands (a notch: its curves' size).{nl}"
    f"        const float pillRadius =",
    "Island_Pill_GpuPillHitRect"
)

text = replace_exact(
    text,
    f"    if (!m_bar && m_minimized) {{{nl}"
    f"        return LineOpens() ? IslandItem::Line : IslandItem::None;{nl}"
    f"    }}{nl}"
    f"    // (The Bar hidden: its small pill with the time, like the line.){nl}"
    f"    if (m_bar && m_barHidden) {{{nl}"
    f"        return IslandItem::Line;{nl}"
    f"    }}",
    f"    auto inHitR = [&](const D2D1_RECT_F& r, float pad) {{{nl}"
    f"        return r.right > r.left &&{nl}"
    f"               pt.x >= r.left - pad && pt.x <= r.right + pad &&{nl}"
    f"               pt.y >= r.top - pad && pt.y <= r.bottom + pad;{nl}"
    f"    }};{nl}"
    f"    if (!m_bar && m_minimized) {{{nl}"
    f"        if (!inHitR(m_gpuPillHitRect, 2.0f) && !inHitR(m_gpuEdgeHitRect, 0.0f)) {{{nl}"
    f"            return IslandItem::None;{nl}"
    f"        }}{nl}"
    f"        return LineOpens() ? IslandItem::Line : IslandItem::None;{nl}"
    f"    }}{nl}"
    f"    // (The Bar hidden: its small pill with the time, like the line.){nl}"
    f"    if (m_bar && m_barHidden) {{{nl}"
    f"        if (!inHitR(m_gpuPillHitRect, 2.0f) && !inHitR(m_gpuEdgeHitRect, 0.0f)) {{{nl}"
    f"            return IslandItem::None;{nl}"
    f"        }}{nl}"
    f"        return IslandItem::Line;{nl}"
    f"    }}",
    "Island_HitTest_CollapsedBounds"
)

text = replace_exact(
    text,
    f"    const bool onIsland ={nl}"
    f"        item != IslandItem::None ||{nl}"
    f"        PointInRect({{(short)LOWORD(lParam), (short)HIWORD(lParam)}}, m_pill);",
    f"    const bool collapsedNow = (!m_bar && m_minimized) || (m_bar && m_barHidden);{nl}"
    f"    const D2D1_RECT_F activePillRect = (m_gpuPillHitRect.right > m_gpuPillHitRect.left){nl}"
    f"                                           ? m_gpuPillHitRect{nl}"
    f"                                           : (collapsedNow ? D2D1_RECT_F{{}} : m_pill);{nl}"
    f"    const bool onIsland ={nl}"
    f"        item != IslandItem::None ||{nl}"
    f"        (activePillRect.right > activePillRect.left &&{nl}"
    f"         PointInRect({{(short)LOWORD(lParam), (short)HIWORD(lParam)}}, activePillRect));",
    "Island_OnMouseButton_CollapsedBounds"
)

# SortFolderItems already breaks ties by name (a total order), so in-place std::sort
# replaces std::stable_sort's heap temporary buffer. The temporary-buffer instantiation
# triggers an OOM in clang 20 -O2 and bad memmove under -O0 on this generated TU.
text = replace_exact(
    text,
    "    std::stable_sort(\n        items.begin(), items.end(),\n",
    "    std::sort(\n        items.begin(), items.end(),\n",
    "SortFolderItems_InPlaceSort"
)

# --- Island UltraGlass (native Composition, 0% extra CPU/GPU/VRAM) ---
text = replace_exact(
    text,
    f"    bool islandLiquidGlass;{nl}",
    f"    bool islandLiquidGlass;{nl}"
    f"    bool islandUltraGlass;{nl}",
    "IslandSettings_UltraGlass"
)

text = replace_exact(
    text,
    f"float ViceAmount() {{{nl}"
    f"    return std::clamp(g_theme.vice, 0.0f, 1.0f);{nl}"
    f"}}",
    f"float ViceAmount() {{{nl}"
    f"    if (g_settings.islandUltraGlass) return 0.0f;{nl}"
    f"    return std::clamp(g_theme.vice, 0.0f, 1.0f);{nl}"
    f"}}",
    "ViceAmount_UltraGlassBypass"
)

text = replace_exact(
    text,
    f"    bool effectLight = false;{nl}"
    f"    bool effectFailed = false;",
    f"    bool effectLight = false;{nl}"
    f"    bool effectUltra = false;{nl}"
    f"    float effectSat = 0.0f;{nl}"
    f"    bool effectFailed = false;",
    "GlassComposition_UltraFields"
)

text = replace_exact(
    text,
    f"bool LiquidGlassOn() {{{nl}"
    f"    return g_settings.islandLiquidGlass && !g_energySaver &&{nl}"
    f"           g_transparencyEffects && !g_glassCompositionFailed;{nl}"
    f"}}{nl}{nl}"
    f"// The frosted glass on the panels and menus too (islandPanelFrosted, #7703):{nl}"
    f"// with the frosted glass on and the Glass off, each panel's glass layer{nl}"
    f"// shows Windows' plain blur in its shape (see GlassLayer::plain), under the{nl}"
    f"// island's color like the frosted bar's. Not with the energy saver.{nl}"
    f"constexpr float kPanelFrostedTint = 0.62f;{nl}"
    f"bool PanelFrostedOn() {{{nl}"
    f"    return g_settings.islandPanelFrosted &&{nl}"
    f"           !g_settings.islandLiquidGlass && !g_energySaver &&{nl}"
    f"           g_transparencyEffects && !g_glassCompositionFailed;{nl}"
    f"}}",
    f"macui::GradientTheme g_islandUgTheme{{}};{nl}"
    f"uint32_t g_islandUgGen = 1;{nl}"
    f"bool g_islandUgLoaded = false;{nl}{nl}"
    f"const macui::GradientTheme& GetIslandUgTheme() {{{nl}"
    f"    if (!g_islandUgLoaded) {{{nl}"
    f"        g_islandUgTheme = macui::LoadGradientTheme();{nl}"
    f"        g_islandUgLoaded = true;{nl}"
    f"    }}{nl}"
    f"    return g_islandUgTheme;{nl}"
    f"}}{nl}{nl}"
    f"void ReloadIslandUgTheme() {{{nl}"
    f"    g_islandUgTheme = macui::LoadGradientTheme();{nl}"
    f"    g_islandUgLoaded = true;{nl}"
    f"    g_islandUgGen++;{nl}"
    f"}}{nl}{nl}"
    f"bool IslandUltraGlassOn() {{{nl}"
    f"    return g_settings.islandUltraGlass && !g_energySaver &&{nl}"
    f"           g_transparencyEffects && !g_glassCompositionFailed;{nl}"
    f"}}{nl}{nl}"
    f"bool LiquidGlassOn() {{{nl}"
    f"    return (g_settings.islandLiquidGlass || g_settings.islandUltraGlass) &&{nl}"
    f"           !g_energySaver && g_transparencyEffects &&{nl}"
    f"           !g_glassCompositionFailed;{nl}"
    f"}}{nl}{nl}"
    f"// The frosted glass on the panels and menus too (islandPanelFrosted, #7703):{nl}"
    f"// with the frosted glass on and the Glass off, each panel's glass layer{nl}"
    f"// shows Windows' plain blur in its shape (see GlassLayer::plain), under the{nl}"
    f"// island's color like the frosted bar's. Not with the energy saver.{nl}"
    f"constexpr float kPanelFrostedTint = 0.62f;{nl}"
    f"bool PanelFrostedOn() {{{nl}"
    f"    return g_settings.islandPanelFrosted &&{nl}"
    f"           !g_settings.islandLiquidGlass && !g_settings.islandUltraGlass &&{nl}"
    f"           !g_energySaver && g_transparencyEffects &&{nl}"
    f"           !g_glassCompositionFailed;{nl}"
    f"}}",
    "IslandUltraGlass_Helpers"
)

text = replace_exact(
    text,
    f"        winrt::Windows::UI::Composition::SpriteVisual backdrop{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::SpriteVisual tint{{nullptr}};",
    f"        winrt::Windows::UI::Composition::SpriteVisual backdrop{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::SpriteVisual ugVisual{{nullptr}};{nl}"
    f"        winrt::Windows::UI::Composition::CompositionLinearGradientBrush ugBrush{{nullptr}};{nl}"
    f"        uint32_t ugGen = 0;{nl}"
    f"        bool ugActive = false;{nl}"
    f"        winrt::Windows::UI::Composition::SpriteVisual tint{{nullptr}};",
    "GlassLayer_UgFields"
)

text = replace_exact(
    text,
    f"        for (size_t i = 0; i < shapes.size(); i++) {{{nl}"
    f"            if (!m_blurred[i].hasShape ||{nl}"
    f"                !SameGlassShape(shapes[i], m_blurred[i].made) ||{nl}"
    f"                m_blurred[i].backdropBrush != backdrop) {{{nl}"
    f"                sameAll = false;{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"        }}",
    f"        const bool wantUg = IslandUltraGlassOn() && !plain;{nl}"
    f"        for (size_t i = 0; i < shapes.size(); i++) {{{nl}"
    f"            if (!m_blurred[i].hasShape ||{nl}"
    f"                !SameGlassShape(shapes[i], m_blurred[i].made) ||{nl}"
    f"                m_blurred[i].backdropBrush != backdrop ||{nl}"
    f"                m_blurred[i].ugActive != wantUg ||{nl}"
    f"                (wantUg && m_blurred[i].ugGen != g_islandUgGen)) {{{nl}"
    f"                sameAll = false;{nl}"
    f"                break;{nl}"
    f"            }}{nl}"
    f"        }}",
    "GlassLayer_ShowBlurred_UgCheck"
)

text = replace_exact(
    text,
    f"    const float blur = kGlassBlurMost * g_settings.islandGlassBlur / 100.0f;{nl}"
    f"    const bool translucent = g_settings.islandGlassTranslucent;{nl}"
    f"    const bool light = g_settings.islandGlassLight;{nl}"
    f"    // (The plain frosted glass: Windows' blur as it is.){nl}"
    f"    if (plain) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    if ((blur <= 0 && !translucent && !light) || parts.effectFailed) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    try {{{nl}"
    f"        if (!parts.effect || parts.effectTranslucent != translucent ||{nl}"
    f"            parts.effectLight != light) {{{nl}"
    f"            // Blurred further (its amount changes on the brush), then, when{nl}"
    f"            // translucent or with the light, livelier: a saturation's matrix{nl}"
    f"            // (Rec. 709 luma).{nl}"
    f"            auto blurred = winrt::make_self<GlassEffect>();{nl}"
    f"            blurred->Name(L\"Blur\");{nl}"
    f"            blurred->input ={nl}"
    f"                Composition::CompositionEffectSourceParameter(L\"backdrop\");{nl}"
    f"            winrt::Windows::Graphics::Effects::IGraphicsEffect top ={nl}"
    f"                blurred{nl}"
    f"                    .as<winrt::Windows::Graphics::Effects::IGraphicsEffect>();{nl}"
    f"            if (translucent || light) {{{nl}"
    f"                auto lively = winrt::make_self<GlassEffect>();{nl}"
    f"                lively->Name(L\"Lively\");{nl}"
    f"                lively->blurs = false;{nl}"
    f"                const float s = translucent ? kGlassTranslucentSaturation{nl}"
    f"                                            : kGlassLightSaturation;{nl}"
    f"                const float gain = translucent ? 1.0f : kGlassLightGain;{nl}"
    f"                const float luma[3] = {{0.2126f * (1 - s), 0.7152f * (1 - s),{nl}"
    f"                                       0.0722f * (1 - s)}};{nl}"
    f"                for (int row = 0; row < 3; row++) {{{nl}"
    f"                    for (int column = 0; column < 3; column++) {{{nl}"
    f"                        lively->matrix[row * 4 + column] ={nl}"
    f"                            (luma[row] + (row == column ? s : 0)) * gain;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"                if (!translucent) {{{nl}"
    f"                    for (int column = 0; column < 3; column++) {{{nl}"
    f"                        lively->matrix[16 + column] = kGlassLightBias;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"                lively->input = blurred.as<{nl}"
    f"                    winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();{nl}"
    f"                top = lively.as<{nl}"
    f"                    winrt::Windows::Graphics::Effects::IGraphicsEffect>();{nl}"
    f"            }}{nl}"
    f"            const auto factory = parts.compositor.CreateEffectFactory({nl}"
    f"                top, winrt::single_threaded_vector<winrt::hstring>({nl}"
    f"                         {{L\"Blur.BlurAmount\"}}));{nl}"
    f"            parts.effect = factory.CreateBrush();{nl}"
    f"            parts.effect.SetSourceParameter(L\"backdrop\", parts.backdrop);{nl}"
    f"            parts.effectTranslucent = translucent;{nl}"
    f"            parts.effectLight = light;{nl}"
    f"            parts.effectBlur = -1;{nl}"
    f"        }}",
    f"    const bool ultra = IslandUltraGlassOn() && !plain;{nl}"
    f"    const bool translucent = !ultra && g_settings.islandGlassTranslucent;{nl}"
    f"    const bool light = g_settings.islandGlassLight;{nl}"
    f"    const float blur = ultra{nl}"
    f"        ? (kGlassBlurMost * std::clamp(GetIslandUgTheme().ugFrost, 0.0f, 1.0f)){nl}"
    f"        : (kGlassBlurMost * g_settings.islandGlassBlur / 100.0f);{nl}"
    f"    const float ugSat = ultra{nl}"
    f"        ? std::clamp(GetIslandUgTheme().ugSaturation * 1.10f, 0.5f, 1.8f){nl}"
    f"        : 0.0f;{nl}"
    f"    // (The plain frosted glass: Windows' blur as it is.){nl}"
    f"    if (plain) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    if ((!ultra && blur <= 0 && !translucent && !light) || parts.effectFailed) {{{nl}"
    f"        return parts.backdrop;{nl}"
    f"    }}{nl}"
    f"    try {{{nl}"
    f"        if (!parts.effect || parts.effectUltra != ultra ||{nl}"
    f"            parts.effectTranslucent != translucent ||{nl}"
    f"            parts.effectLight != light ||{nl}"
    f"            (ultra && std::fabs(parts.effectSat - ugSat) > 0.01f)) {{{nl}"
    f"            // Blurred further (its amount changes on the brush), then, when{nl}"
    f"            // ultra, translucent or with the light, livelier: a saturation's matrix{nl}"
    f"            // (Rec. 709 luma).{nl}"
    f"            auto blurred = winrt::make_self<GlassEffect>();{nl}"
    f"            blurred->Name(L\"Blur\");{nl}"
    f"            blurred->input ={nl}"
    f"                Composition::CompositionEffectSourceParameter(L\"backdrop\");{nl}"
    f"            winrt::Windows::Graphics::Effects::IGraphicsEffect top ={nl}"
    f"                blurred{nl}"
    f"                    .as<winrt::Windows::Graphics::Effects::IGraphicsEffect>();{nl}"
    f"            if (ultra || translucent || light) {{{nl}"
    f"                auto lively = winrt::make_self<GlassEffect>();{nl}"
    f"                lively->Name(L\"Lively\");{nl}"
    f"                lively->blurs = false;{nl}"
    f"                const float s = ultra ? ugSat{nl}"
    f"                                      : (translucent ? kGlassTranslucentSaturation{nl}"
    f"                                                     : kGlassLightSaturation);{nl}"
    f"                const float gain = (ultra ? (light ? kGlassLightGain : 1.0f){nl}"
    f"                                          : (translucent ? 1.0f : kGlassLightGain));{nl}"
    f"                const float luma[3] = {{0.2126f * (1 - s), 0.7152f * (1 - s),{nl}"
    f"                                       0.0722f * (1 - s)}};{nl}"
    f"                for (int row = 0; row < 3; row++) {{{nl}"
    f"                    for (int column = 0; column < 3; column++) {{{nl}"
    f"                        lively->matrix[row * 4 + column] ={nl}"
    f"                            (luma[row] + (row == column ? s : 0)) * gain;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"                if (light && !translucent) {{{nl}"
    f"                    for (int column = 0; column < 3; column++) {{{nl}"
    f"                        lively->matrix[16 + column] = kGlassLightBias;{nl}"
    f"                    }}{nl}"
    f"                }}{nl}"
    f"                lively->input = blurred.as<{nl}"
    f"                    winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();{nl}"
    f"                top = lively.as<{nl}"
    f"                    winrt::Windows::Graphics::Effects::IGraphicsEffect>();{nl}"
    f"            }}{nl}"
    f"            const auto factory = parts.compositor.CreateEffectFactory({nl}"
    f"                top, winrt::single_threaded_vector<winrt::hstring>({nl}"
    f"                         {{L\"Blur.BlurAmount\"}}));{nl}"
    f"            parts.effect = factory.CreateBrush();{nl}"
    f"            parts.effect.SetSourceParameter(L\"backdrop\", parts.backdrop);{nl}"
    f"            parts.effectUltra = ultra;{nl}"
    f"            parts.effectSat = ugSat;{nl}"
    f"            parts.effectTranslucent = translucent;{nl}"
    f"            parts.effectLight = light;{nl}"
    f"            parts.effectBlur = -1;{nl}"
    f"        }}",
    "GlassLayer_Backdrop_UltraGlass"
)

text = replace_exact(
    text,
    f"        v.backdrop = compositor.CreateSpriteVisual();{nl}"
    f"        v.tintBrush = compositor.CreateColorBrush();",
    f"        v.backdrop = compositor.CreateSpriteVisual();{nl}"
    f"        v.ugBrush = compositor.CreateLinearGradientBrush();{nl}"
    f"        v.ugBrush.MappingMode(Composition::CompositionMappingMode::Absolute);{nl}"
    f"        v.ugVisual = compositor.CreateSpriteVisual();{nl}"
    f"        v.ugVisual.Brush(v.ugBrush);{nl}"
    f"        v.ugVisual.Opacity(0.0f);{nl}"
    f"        v.tintBrush = compositor.CreateColorBrush();",
    "GlassLayer_CreateUgVisual"
)

text = replace_exact(
    text,
    f"        v.bodyContainer.Children().InsertAtTop(v.backdrop);{nl}"
    f"        v.bodyContainer.Children().InsertAtTop(v.tint);",
    f"        v.bodyContainer.Children().InsertAtTop(v.backdrop);{nl}"
    f"        v.bodyContainer.Children().InsertAtTop(v.ugVisual);{nl}"
    f"        v.bodyContainer.Children().InsertAtTop(v.tint);",
    "GlassLayer_InsertUgVisual"
)

text = replace_exact(
    text,
    f"    for (const Composition::SpriteVisual& sprite :{nl}"
    f"         {{v.backdrop, v.tint, v.sheen}}) {{{nl}"
    f"        sprite.Size(whole);{nl}"
    f"    }}{nl}"
    f"    v.rim.Size(whole);{nl}"
    f"    if (m_light) {{{nl}"
    f"        v.bounce.Size(whole);{nl}"
    f"        v.band.Size(whole);{nl}"
    f"    }}{nl}"
    f"    v.container.Opacity(std::clamp(shape.opacity, 0.0f, 1.0f));{nl}"
    f"    v.rim.Opacity(EdgeAmount());{nl}"
    f"    if (const Composition::CompositionBrush backdrop = Backdrop(parts);{nl}"
    f"        backdrop != v.backdropBrush) {{{nl}"
    f"        v.backdrop.Brush(backdrop);{nl}"
    f"        v.backdropBrush = backdrop;{nl}"
    f"    }}{nl}"
    f"    v.tintBrush.Color(color(shape.tint));{nl}"
    f"    if (v.hasShape && SameGlassShape(shape, v.made)) {{{nl}"
    f"        return;{nl}"
    f"    }}",
    f"    for (const Composition::SpriteVisual& sprite :{nl}"
    f"         {{v.backdrop, v.ugVisual, v.tint, v.sheen}}) {{{nl}"
    f"        sprite.Size(whole);{nl}"
    f"    }}{nl}"
    f"    v.rim.Size(whole);{nl}"
    f"    if (m_light) {{{nl}"
    f"        v.bounce.Size(whole);{nl}"
    f"        v.band.Size(whole);{nl}"
    f"    }}{nl}"
    f"    v.container.Opacity(std::clamp(shape.opacity, 0.0f, 1.0f));{nl}"
    f"    v.rim.Opacity(EdgeAmount());{nl}"
    f"    if (const Composition::CompositionBrush backdrop = Backdrop(parts);{nl}"
    f"        backdrop != v.backdropBrush) {{{nl}"
    f"        v.backdrop.Brush(backdrop);{nl}"
    f"        v.backdropBrush = backdrop;{nl}"
    f"    }}{nl}"
    f"    const bool ugOn = IslandUltraGlassOn() && !plain;{nl}"
    f"    const bool sameGeom = v.hasShape && SameGlassShape(shape, v.made);{nl}"
    f"    if (ugOn) {{{nl}"
    f"        const auto& ug = GetIslandUgTheme();{nl}"
    f"        const bool ugUpdated = !v.ugActive || v.ugGen != g_islandUgGen;{nl}"
    f"        if (ugUpdated) {{{nl}"
    f"            v.ugBrush.ColorStops().Clear();{nl}"
    f"            const uint8_t ga = (uint8_t)std::lround(std::clamp((0.30f + 0.50f * ug.intensity) * ug.UltraScrimScale(), 0.05f, 0.90f) * 255.0f);{nl}"
    f"            auto pushStop = [&](float off, uint32_t rgb) {{{nl}"
    f"                v.ugBrush.ColorStops().Append(compositor.CreateColorGradientStop({nl}"
    f"                    off, winrt::Windows::UI::Color{{ga, (uint8_t)((rgb >> 16) & 0xFF), (uint8_t)((rgb >> 8) & 0xFF), (uint8_t)(rgb & 0xFF)}}));{nl}"
    f"            }};{nl}"
    f"            const int cnt = std::clamp(ug.colorCount, 1, 3);{nl}"
    f"            if (cnt == 1) {{{nl}"
    f"                pushStop(0.0f, ug.colors[0]);{nl}"
    f"                pushStop(1.0f, ug.colors[0]);{nl}"
    f"            }} else if (cnt == 2) {{{nl}"
    f"                pushStop(0.0f, ug.colors[0]);{nl}"
    f"                pushStop(1.0f, ug.colors[1]);{nl}"
    f"            }} else {{{nl}"
    f"                pushStop(0.0f, ug.colors[0]);{nl}"
    f"                pushStop(0.5f, ug.colors[1]);{nl}"
    f"                pushStop(1.0f, ug.colors[2]);{nl}"
    f"            }}{nl}"
    f"            v.ugGen = g_islandUgGen;{nl}"
    f"        }}{nl}"
    f"        if (ugUpdated || !sameGeom) {{{nl}"
    f"            const float cx = (shape.rect.left + shape.rect.right) * 0.5f;{nl}"
    f"            const float cy = (shape.rect.top + shape.rect.bottom) * 0.5f;{nl}"
    f"            const float hw = std::max(1.0f, (shape.rect.right - shape.rect.left) * 0.5f);{nl}"
    f"            const float hh = std::max(1.0f, (shape.rect.bottom - shape.rect.top) * 0.5f);{nl}"
    f"            const float rad = ug.angleDeg * (3.14159265358979323846f / 180.0f);{nl}"
    f"            const float dx = std::cos(rad);{nl}"
    f"            const float dy = std::sin(rad);{nl}"
    f"            const float span = std::fabs(dx) * hw + std::fabs(dy) * hh;{nl}"
    f"            v.ugBrush.StartPoint({{cx - dx * span, cy - dy * span}});{nl}"
    f"            v.ugBrush.EndPoint({{cx + dx * span, cy + dy * span}});{nl}"
    f"        }}{nl}"
    f"        v.ugVisual.Opacity(1.0f);{nl}"
    f"        v.ugActive = true;{nl}"
    f"        const uint8_t sa = (uint8_t)std::lround(std::clamp((0.14f + 0.38f * ug.ugTint) * (0.40f + 0.60f * ug.UltraScrimScale()), 0.08f, 0.62f) * 255.0f);{nl}"
    f"        v.tintBrush.Color(winrt::Windows::UI::Color{{sa, 0x0B, 0x0D, 0x13}});{nl}"
    f"    }} else {{{nl}"
    f"        if (v.ugActive) {{{nl}"
    f"            v.ugVisual.Opacity(0.0f);{nl}"
    f"            v.ugActive = false;{nl}"
    f"        }}{nl}"
    f"        v.tintBrush.Color(color(shape.tint));{nl}"
    f"    }}{nl}"
    f"    if (sameGeom) {{{nl}"
    f"        return;{nl}"
    f"    }}",
    "GlassLayer_UpdateBlurredShape_UltraGlass"
)

text = replace_exact(
    text,
    f"    // Its title bar (and Mica) dark or light like the island's colors.{nl}"
    f"    const D2D1_COLOR_F back = Bg(1);{nl}"
    f"    const int dark = back.r * 0.3f + back.g * 0.59f + back.b * 0.11f < 0.5f;{nl}"
    f"    if (dark != m_windowDark) {{{nl}"
    f"        m_windowDark = dark;{nl}"
    f"        const BOOL on = dark;{nl}"
    f"        DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &on,{nl}"
    f"                              sizeof(on));{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    brush.copy_from(KeptBrush(m_windowBrush, target, Bg(m_mica ? 0.55f : 1)));{nl}"
    f"    if (brush) {{{nl}"
    f"        target->FillRectangle({nl}"
    f"            {{0, 0, (float)client.right, (float)client.bottom}}, brush.get());",
    f"    // Its title bar (and Mica) dark or light like the island's colors.{nl}"
    f"    const bool ugWindow = IslandUltraGlassOn();{nl}"
    f"    const D2D1_COLOR_F back = Bg(1);{nl}"
    f"    const int dark = ugWindow ? 1 : (back.r * 0.3f + back.g * 0.59f + back.b * 0.11f < 0.5f);{nl}"
    f"    if (dark != m_windowDark) {{{nl}"
    f"        m_windowDark = dark;{nl}"
    f"        const BOOL on = dark;{nl}"
    f"        DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &on,{nl}"
    f"                              sizeof(on));{nl}"
    f"    }}{nl}"
    f"    winrt::com_ptr<ID2D1SolidColorBrush> brush;{nl}"
    f"    brush.copy_from(KeptBrush(m_windowBrush, target, Bg(m_mica ? 0.55f : 1)));{nl}"
    f"    if (brush) {{{nl}"
    f"        if (ugWindow) {{{nl}"
    f"            const D2D1_RECT_F fullRc{{0, 0, (float)client.right, (float)client.bottom}};{nl}"
    f"            macui::FillThemeGradientBackdrop(target, fullRc, fullRc, GetIslandUgTheme(), 1.0f, m_mica);{nl}"
    f"        }} else {{{nl}"
    f"            target->FillRectangle({nl}"
    f"                {{0, 0, (float)client.right, (float)client.bottom}}, brush.get());{nl}"
    f"        }}",
    "Panel_RenderWindowed_UltraGlass"
)

text = replace_exact(
    text,
    f"    // Faísca's place on the hidden island (islandPetLineShift,{nl}"
    f"    // kSliderPetLineShift).{nl}"
    f"    PetLineShift,{nl}"
    f"}};",
    f"    // Faísca's place on the hidden island (islandPetLineShift,{nl}"
    f"    // kSliderPetLineShift).{nl}"
    f"    PetLineShift,{nl}"
    f"    // UltraGlass synced with global theme_gradient.ini.{nl}"
    f"    UltraGlass,{nl}"
    f"}};",
    "IslandPref_UltraGlass"
)

text = replace_exact(
    text,
    f"    {{IslandPref::PetLineShift, L\"islandPetLineShift\", 0xE74B,{nl}"
    f"     L\"Her height on the hidden island\", L\"Altura dela na ilha escondida\"}},{nl}"
    f"}};",
    f"    {{IslandPref::PetLineShift, L\"islandPetLineShift\", 0xE74B,{nl}"
    f"     L\"Her height on the hidden island\", L\"Altura dela na ilha escondida\"}},{nl}"
    f"    {{IslandPref::UltraGlass, L\"islandUltraGlass\", 0xE790,{nl}"
    f"     L\"UltraGlass (uses global theme gradient, frost, tint & transparency)\",{nl}"
    f"     L\"UltraGlass (usa gradiente, desfoque, cor e transparência globais)\"}},{nl}"
    f"}};",
    "kIslandPrefs_UltraGlass"
)

text = replace_exact(
    text,
    f"    {{IslandPref::PetLineShift, &IslandSettings::islandPetLineShift,{nl}"
    f"     kPetLineShiftDefault, kPetLineShiftMax, kPetLineShiftMin}},{nl}"
    f"}};",
    f"    {{IslandPref::PetLineShift, &IslandSettings::islandPetLineShift,{nl}"
    f"     kPetLineShiftDefault, kPetLineShiftMax, kPetLineShiftMin}},{nl}"
    f"    {{IslandPref::UltraGlass, &IslandSettings::islandUltraGlass, 0}},{nl}"
    f"}};",
    "kPrefFields_UltraGlass"
)

text = replace_exact(
    text,
    f"            {{(int)SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"             kSectionGlass}},",
    f"            {{(int)SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"             kSectionGlass}},{nl}"
    f"            {{(int)SettingKind::Pref, (int)IslandPref::UltraGlass,{nl}"
    f"             kSectionGlass}},",
    "kSectionGlass_UltraGlass"
)

text = replace_exact(
    text,
    f"                {{IslandPref::LiquidGlass,{nl}"
    f"                 L\"Blurred glass with a bright edge\",{nl}"
    f"                 L\"Vidro desfocado com borda de luz\"}},",
    f"                {{IslandPref::LiquidGlass,{nl}"
    f"                 L\"Blurred glass with a bright edge\",{nl}"
    f"                 L\"Vidro desfocado com borda de luz\"}},{nl}"
    f"                {{IslandPref::UltraGlass,{nl}"
    f"                 L\"UltraGlass\",{nl}"
    f"                 L\"UltraGlass\"}},",
    "kShortNames_UltraGlass"
)

text = replace_exact(
    text,
    f"        {{SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"         L\"See-through blurred pill with a bright edge, needs Windows \"{nl}"
    f"         L\"transparency\",{nl}"
    f"         L\"Pílula transparente e desfocada com borda de luz, precisa da \"{nl}"
    f"         L\"transparência do Windows\"}},",
    f"        {{SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"         L\"See-through blurred pill with a bright edge, needs Windows \"{nl}"
    f"         L\"transparency\",{nl}"
    f"         L\"Pílula transparente e desfocada com borda de luz, precisa da \"{nl}"
    f"         L\"transparência do Windows\"}},{nl}"
    f"        {{SettingKind::Pref, (int)IslandPref::UltraGlass,{nl}"
    f"         L\"Synced UltraGlass gradient & optics on the island and panels \"{nl}"
    f"         L\"(overrides blur, tint & frosted)\",{nl}"
    f"         L\"UltraGlass sincronizado na ilha e painéis \"{nl}"
    f"         L\"(substitui desfoque, cor e fosco)\"}},",
    "kSettingTips_UltraGlass"
)

text = replace_exact(
    text,
    f"        {{SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"         L\"Needs Windows' transparency effects on\",{nl}"
    f"         L\"Precisa da transparência do Windows ligada\"}},",
    f"        {{SettingKind::Pref, (int)IslandPref::LiquidGlass,{nl}"
    f"         L\"Needs Windows' transparency effects on\",{nl}"
    f"         L\"Precisa da transparência do Windows ligada\"}},{nl}"
    f"        {{SettingKind::Pref, (int)IslandPref::UltraGlass,{nl}"
    f"         L\"Global UltraGlass theme; overrides blur & frosted\",{nl}"
    f"         L\"Tema UltraGlass global; substitui desfoque e fosco\"}},",
    "kSettingNotes_UltraGlass"
)

# Conflict-free disabling rules (non-destructive!)
text = replace_exact(
    text,
    f"        case kChoiceNotchGlass:{nl}"
    f"            // (The strip is kept only while the notches don't hide as{nl}"
    f"            // their line.){nl}"
    f"            return g_settings.islandBar || !g_settings.islandReserve ||{nl}"
    f"                   NotchCountWanted() == 0 || g_settings.islandAutoHide ||{nl}"
    f"                   !g_transparencyEffects || g_settings.islandLiquidGlass;",
    f"        case kChoiceNotchGlass:{nl}"
    f"            // (The strip is kept only while the notches don't hide as{nl}"
    f"            // their line.){nl}"
    f"            return g_settings.islandBar || !g_settings.islandReserve ||{nl}"
    f"                   NotchCountWanted() == 0 || g_settings.islandAutoHide ||{nl}"
    f"                   !g_transparencyEffects || g_settings.islandLiquidGlass ||{nl}"
    f"                   g_settings.islandUltraGlass;",
    "ChoiceDisabled_NotchGlass_Ug"
)

text = replace_exact(
    text,
    f"               (slider == 16 && !g_settings.islandLiquidGlass) ||",
    f"               (slider == 16 && (!g_settings.islandLiquidGlass || g_settings.islandUltraGlass)) ||",
    "SliderDisabled_16_Ug"
)

text = replace_exact(
    text,
    f"               (need >= 0 && !GetIslandPref((IslandPref)need)) ||",
    f"               (need >= 0 && !GetIslandPref((IslandPref)need) &&{nl}"
    f"                !(pref == IslandPref::GlassLight && g_settings.islandUltraGlass)) ||{nl}"
    f"               (pref == IslandPref::GlassTranslucent && g_settings.islandUltraGlass) ||",
    "PrefDisabled_Need_Ug"
)

text = replace_exact(
    text,
    f"               (pref == IslandPref::Frosted &&{nl}"
    f"                (!g_transparencyEffects || g_settings.islandLiquidGlass)) ||{nl}"
    f"               (pref == IslandPref::PanelFrosted &&{nl}"
    f"                (!g_transparencyEffects || g_settings.islandLiquidGlass)) ||",
    f"               (pref == IslandPref::Frosted &&{nl}"
    f"                (!g_transparencyEffects || g_settings.islandLiquidGlass || g_settings.islandUltraGlass)) ||{nl}"
    f"               (pref == IslandPref::PanelFrosted &&{nl}"
    f"                (!g_transparencyEffects || g_settings.islandLiquidGlass || g_settings.islandUltraGlass)) ||",
    "PrefDisabled_Frosted_Ug"
)

text = replace_exact(
    text,
    f"        case IslandPref::PanelFrosted:{nl}"
    f"            return g_settings.islandLiquidGlass{nl}"
    f"                       ? Tr(L\"The Glass blurs them already\",{nl}"
    f"                            L\"O Vidro já os desfoca\")",
    f"        case IslandPref::PanelFrosted:{nl}"
    f"            return (g_settings.islandLiquidGlass || g_settings.islandUltraGlass){nl}"
    f"                       ? Tr(L\"The Glass blurs them already\",{nl}"
    f"                            L\"O Vidro já os desfoca\")",
    "DisabledReason_PanelFrosted_Ug"
)

text = replace_exact(
    text,
    f"bool Island::BarClearOption() const {{{nl}"
    f"    return m_bar && g_settings.islandBarClear && !g_settings.islandLiquidGlass;{nl}"
    f"}}",
    f"bool Island::BarClearOption() const {{{nl}"
    f"    return m_bar && g_settings.islandBarClear && !g_settings.islandLiquidGlass && !g_settings.islandUltraGlass;{nl}"
    f"}}",
    "BarClearOption_Ug"
)

text = replace_exact(
    text,
    f"    const bool wanted = (m_notch < 0 ? g_settings.islandFrosted : notchGlass) &&{nl}"
    f"                        !g_settings.islandLiquidGlass &&{nl}"
    f"                        g_transparencyEffects && !m_away;",
    f"    const bool wanted = (m_notch < 0 ? g_settings.islandFrosted : notchGlass) &&{nl}"
    f"                        !g_settings.islandLiquidGlass && !g_settings.islandUltraGlass &&{nl}"
    f"                        g_transparencyEffects && !m_away;",
    "UpdateGlass_Ug"
)

text = replace_exact(
    text,
    f"    for (UINT message :{nl}"
    f"         {{(UINT)WM_COPYDATA, WM_APP_PROGRESS, WM_APP_APPBAR, taskbarCreated}}) {{{nl}"
    f"        if (message) {{{nl}"
    f"            ChangeWindowMessageFilterEx(hwnd, message, MSGFLT_ALLOW, nullptr);{nl}"
    f"        }}{nl}"
    f"    }}",
    f"    const UINT gradChanged = macui::GetGradientThemeChangedMessage();{nl}"
    f"    for (UINT message :{nl}"
    f"         {{(UINT)WM_COPYDATA, WM_APP_PROGRESS, WM_APP_APPBAR, taskbarCreated, gradChanged}}) {{{nl}"
    f"        if (message) {{{nl}"
    f"            ChangeWindowMessageFilterEx(hwnd, message, MSGFLT_ALLOW, nullptr);{nl}"
    f"        }}{nl}"
    f"    }}",
    "AllowExplorerMessages_GradChanged"
)

text = replace_exact(
    text,
    f"    if (msg == WM_APP_SHORTCUT && wParam == 3) {{",
    f"    if (msg == macui::GetGradientThemeChangedMessage()) {{{nl}"
    f"        ReloadIslandUgTheme();{nl}"
    f"        if (IslandUltraGlassOn()) {{{nl}"
    f"            ForEachIsland(&Island::RenewGlass);{nl}"
    f"        }}{nl}"
    f"        return 0;{nl}"
    f"    }}{nl}"
    f"    if (msg == WM_APP_SHORTCUT && wParam == 3) {{",
    "Island_HandleMessage_GradChanged"
)

text = replace_exact(
    text,
    f"bool FrostedNeedsOnlyTransparency() {{{nl}"
    f"    return !g_transparencyEffects && !g_settings.islandLiquidGlass &&",
    f"bool FrostedNeedsOnlyTransparency() {{{nl}"
    f"    return !g_transparencyEffects && !g_settings.islandLiquidGlass && !g_settings.islandUltraGlass &&",
    "FrostedNeedsOnlyTransparency_Ug"
)

text = replace_exact(
    text,
    f"        case kChoiceBarInnerCorners:{nl}"
    f"            return !g_settings.islandBar || LiquidGlassOn() ||{nl}"
    f"                   (g_settings.islandBarClear &&{nl}"
    f"                    !g_settings.islandLiquidGlass &&",
    f"        case kChoiceBarInnerCorners:{nl}"
    f"            return !g_settings.islandBar || LiquidGlassOn() ||{nl}"
    f"                   (g_settings.islandBarClear &&{nl}"
    f"                    !g_settings.islandLiquidGlass && !g_settings.islandUltraGlass &&",
    "ChoiceDisabled_BarInnerCorners_Ug"
)

text = replace_exact(
    text,
    f"                       : g_settings.islandLiquidGlass{nl}"
    f"                           ? offWhile(IslandPref::LiquidGlass)",
    f"                       : (g_settings.islandLiquidGlass || g_settings.islandUltraGlass){nl}"
    f"                           ? offWhile(g_settings.islandUltraGlass ? IslandPref::UltraGlass : IslandPref::LiquidGlass)",
    "DisabledReason_NotchGlass_Ug"
)

assert text.count('L"Mac Island & Dock " WH_MOD_VERSION') == 3, "version strings"
text = text.replace('L"Mac Island & Dock " WH_MOD_VERSION', 'L"Mac Island & Dock " ISLANDSHELL_VERSION')
text = (
    '#include "mac_gradient_theme.h"' + nl +
    '#include "builtin_presets.h"' + nl +
    '#include "config_share.h"' + nl +
    '#include "island_notify_bubble.h"' + nl +
    '#include "wechat_uia_reader.h"' + nl +
    '#include "lyrics_providers.h"' + nl +
    '#include "version.h"' + nl +
    '#include <unordered_set>' + nl + text
)

with open(DST, "w", encoding="utf-8") as f:
    f.write(text)

print(f"Generated {DST} ({len(text)} chars)")
