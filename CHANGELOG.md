# Changelog

All notable changes to **IslandShell** are documented in this file.

This project maintains a clear separation between:
1. **IslandShell** — standalone architecture, shell replacement host, native C++23 companion apps, HyperGlass, GPU window animations, updater, setup wizard, and optimizations by **Antoine (`Petittux`)** — [github.com/Petittux1](https://github.com/Petittux1).
2. **Original Foundation: Mac Island & Dock** — the original Dynamic Island & Dock Windhawk mod (`v4.0.0`) created by **caliberda** (`@cesar.kali`) — [caliberda.com.br](https://caliberda.com.br) · [island.caliberda.com.br](https://island.caliberda.com.br).

---

## Part 1 — IslandShell by Antoine (`Petittux`)

### v4.5.4 — Full-Suite UltraGlass (Island, Dock, Alt+Tab & Context Menus), 8 DIP Glass Corners & Native Shell Icon Fix
- **Island & Panels UltraGlass**:
  - New native Windows 11 Composition **`UltraGlass`** toggle in *Island Settings → Appearance → Glass* (165 Hz, **0% extra CPU/GPU/VRAM**, no WGC) covering the pill, notches, bar, dropdown panels, banners, notification bubbles, and popped-out windowed panels (`Panel::RenderWindowed`).
  - Non-destructive conflict suppression: enabling UltraGlass activates `GlassLayer` automatically, keeps `GlassLight` optics active, and overrides/grays out `islandGlassBlur`, `GlassTranslucent`, `Frosted`, `PanelFrosted`, `NotchGlass`, `BarClear`, and `ViceAmount()` without modifying saved settings. Syncs live via `GetGradientThemeChangedMessage()`.
- **Dock & Alt+Tab UltraGlass + First-Open Fix**:
  - Added `UltraGlass` mode to Dock (`Liquid Glass` → `HyperGlass` → `UltraGlass`) and Alt+Tab (`Acrylic` → `HyperGlass` → `UltraGlass`).
  - Fixed the first Alt+Tab opening transparent without glass/colors (`Attach` + `Prewarm` before `CollectWindows`, `RevealNow`, and `HyperGlassHost::ReadyMessage()` handling in `AltTabSwitcher::WndProc`).
- **Context Menu (`MacGlassMenu`) HyperGlass & UltraGlass**:
  - Native 0 ms Acrylic + D2D rendering for Opaque, Acrylic, HyperGlass, and UltraGlass across the whole suite (including `MacSnip`), with a new `Auto / Opaque / Acrylic / HyperGlass / UltraGlass` selector in *Finder Settings → Context Menu* (`menuBackdropMode` in `theme_gradient.ini`).
- **HyperGlass / UltraGlass 8 DIP Corner Alignment**:
  - Matched `cornerRadiusPx` to Windows 11 `DWMWCP_ROUND` (`8.0f * dpiScale`, `0.0f` when maximized) across Finder, Monitor, Terminal, Alt+Tab, Preview Wing, and Quick Look to eliminate corner border gaps.
- **Desktop & Finder Native `SHIL_JUMBO` Tiny-Icon Fix**:
  - Replaced the clipped `IImageList::Draw` probe with native `HICON` pixel inspection (`ReadHiconNativeBgra` / `IsTopLeftIconStubHicon`) and clean bilinear resizing (`ExtractHiconBgraResized` / `ResizeHiconClean`) so legacy 48×48/32×32 icons inside 256×256 `SHIL_JUMBO` frames render full-size and crisp.

### v4.5.3 — UltraGlass, Composited Glass Open Animation, Collapsed Island Click-Through & App Mode Full Work Area
- **UltraGlass & Theme Switching**:
  - New **UltraGlass** backdrop mode (`backdropMode = 3`) with GPU shader blending (`PSSourceGen`) and fully independent settings (`ugTransparency`, `ugFrost`, `ugRefraction`, `ugTint`, `ugSaturation`) that no longer affect Acrylic or HyperGlass.
  - Fixed Finder Settings slider layout (no overlapping controls, smooth dragging on all sliders, no accidental switch to Acrylic) and Terminal UltraGlass settings submenu.
  - Clean theme switching across MacFinder, Activity Monitor, Terminal, Preview Wing, Quick Look, and Notification Bubbles (detaches HyperGlass before switching to Acrylic/Opaque; flicker-free `HyperGlass ↔ UltraGlass` toggle).
- **Composited Glass Open Animation & WGC Exclusion**:
  - Eliminated black cards and pre-animation window-edge/shadow flashes when opening HyperGlass/UltraGlass/Acrylic windows (`CaptureCompositedGlass` with DPI-scaled shadow cover, `DWMWA_TRANSITIONS_FORCEDISABLED`, double `DwmFlush()`, and WGC per-session window exclusion + `WDA_EXCLUDEFROMCAPTURE` on animation ghosts so screenshots/OBS still see Finder).
- **Collapsed Island Click-Through (`SetWindowRgn`)**:
  - Fixed collapsed Island (`m_minimized` / `m_barHidden`) swallowing left and right clicks across browser tabs and the desktop by maintaining a cached cross-process Win32 `SetWindowRgn` matching only the active visible shape (0% steady-state overhead).
- **App Mode Full Work Area & Desktop Polish**:
  - App Mode (`--hide-taskbar`) now resets monitor work areas (`SPI_SETWORKAREA`) after hiding Windows taskbars so maximized windows fill the entire screen, and safely restores them on exit.
  - Added Desktop vertical icon spacing slider (`desktop.iconSpacing`, `-24..+40 px`) and touch `WM_CONTEXTMENU` debounce on the Shell Mode desktop.

### v4.5.0 — Under-Island Notification Bubbles, Quick Reply, WeChat Support, HyperGlass Flash Fix & MacSnip Toast
- **Under-Island Notification Bubbles (`NotifyBubbleHost`)**:
  - Fixed DirectComposition canvas (`376×148 DIP`, `WS_EX_NOREDIRECTIONBITMAP`) with a single crisp `22 DIP` rounded corner (no double-border artifact) and automatic HyperGlass / Acrylic backdrop synced to MacFinder's theme.
  - Discreet hover-only thin `×` close button and single-app mute bell-slash (`0xE7ED`) button.
  - Inline **Quick Reply** (`Reply` / `Répondre` / `回复`) expanding cleanly inside the fixed canvas with Chinese IME support, French accents, and foreground-verified dispatch.
  - High-resolution `48×48` shell icon loading for crisp app icons.
- **Expanded Notification Support & Per-App Controls**:
  - **WeChat (`Weixin.exe` / `WeChat.exe`)**: reliable tray-blink notifications with 4 s startup grace (no fake startup toast), 2.5 s blink-pause reset, instant foreground re-arm, periodic 5 s read-only UIAutomation preview re-check when still blinking, and first-read `rows[0]` fallback when the WeChat window is accessible.
  - **Win32 Tray Balloons (`NIF_INFO`)** and faster `wpndatabase.db` change watcher (`FindFirstChangeNotificationW` with `{40, 160, 400, 900}` ms retries).
  - **Island Notification Center**: merges all apps (WeChat, tray balloons, etc.) for up to 24 h without relying on Explorer's badge list.
  - **Thread-safe `NotifyRules`**: cap raised to `50`, direct ON/OFF toggle pill (`Part::NotifyToggle`) on every app rule card, and synthetic toast recording deferred onto the UI thread after `ApplyNotifyRules`.
- **HyperGlass Resize Flash Fix (`src/hyper_glass.cpp`)**: eliminated flash when resizing MacFinder and expanding notification bubbles via in-place `IDXGISwapChain::ResizeBuffers` and atomic `visualNeedsBind` inside `RenderPass()`.
- **MacSnip Capture Toast (`src/snip/snip_ui.h`, `src/snip/snip_ui.cpp`)**: fixed missing Trash glyph using `Segoe Fluent Icons`, added direct Trash delete (`DeleteFileW`), and added theme-aware macOS/Windows Close button.

### v4.4.0 — Native Acrylic Setup Wizard, Built-in Presets & Universal Chinese/Global Lyrics
- **Added `IslandShell-Setup.exe`**: native C++23 Direct2D **Acrylic** installer wizard sharing its core engine (`src/updater/install_engine.cpp`) and unified dark Acrylic style (`src/updater/updater_ui_style.h`, `MacGlassSurface`) with `MacUpdater.exe`.
  - Choose between **Shell Mode *(Recommended)*** (replaces `explorer.exe`) and **App Mode** (runs alongside Windows Explorer with taskbar hidden).
  - Works both **offline** (inside the extracted Release ZIP) and **online** (standalone ~560 KB web installer downloading via GitHub or GitCode China mirror with SHA-256 verification).
  - Built-in maintenance actions: **1-click Shell ↔ App mode switching**, Repair/Reinstall, Enable Windows Transparency Effects when disabled, optional MacFinder default folder handler, and Uninstall/Restore.
- **Mode-preserving & unified Acrylic `MacUpdater.exe`**: updates automatically detect and preserve whether you installed in **Shell Mode** or **App Mode**, with matching Windows Acrylic transparency even when global HyperGlass is active.
- **Built-in Full-Suite Presets** (*Island Settings → General → Built-in presets* — 2 profiles, full EN / ZH / FR localization):
  - **Performance** (`Performance` / `性能优先`): lightweight Liquid Glass pill, Dock without WGC, Acrylic Finder/Suite, Pet/HyperMouse/GPU window FX OFF.
  - **Creator Profile Petittux** (`Profil du créateur Petittux` / `作者同款配置 (安托万) - Petittux`): sanitized snapshot of Antoine's full setup (HyperGlass Suite, blue/violet Zen gradient, macOS Dark Icon Pack, GPU window animations, HyperMouse, Flame Pet `宇`, full Island widgets).
  - Auto-backs up current settings before applying any preset. Direct `Petittux · GitHub` link kept cleanly in *About*.
- **Universal Lyrics (QQ Music Smartbox, NetEase Cloud Music & LRCLIB)**:
  - Player-aware routing inside the existing one-shot background thread (**0 idle CPU/RAM/timer cost**):
    - `QQMusic.exe` → QQ Music Smartbox (`c.y.qq.com/splcloud/fcgi-bin/smartbox_new.fcg`, avoiding `musicu.fcg` anonymous `code: 2001` rate-limiting) + `musicu.fcg` fallback → NetEase → LRCLIB.
    - `cloudmusic.exe` → NetEase (`music.163.com`) → QQ Music → LRCLIB.
    - Other players → LRCLIB → NetEase → QQ Music.
  - Win32 Traditional → Simplified Chinese (`LCMapStringEx`) & Latin diacritic (`FoldStringW`) folding, multi-artist query cleanup, multi-candidate matching (skipping instrumental placeholders when vocal lyrics exist), HTML entity decoding, `[offset:ms]` LRC shift support, and source attribution.
- **Fixed GPU Island Right-Click Gear Bubble**: added `GearBubbleRect()` to `WM_NCHITTEST` for the DirectComposition Island window so the gear button is clickable directly from the Desktop.
- **Separated Changelog & Credits**: added this `CHANGELOG.md` plus a dedicated **IslandShell v4.4.0 — by Petittux** card in-app (*What's New* and *About*) while keeping all of `caliberda`'s original `Mac Island & Dock` cards and links intact.

### v4.3.x — Cross-PC Transparency, Updater & Gaming Fixes
- **v4.3.7**: Eliminated Finder toolbar overlap, preserved desktop icon layout across DPI/scale changes, Quick Look & DPI polish.
- **v4.3.6**: Repainted layered edit controls so the MacFinder search bar stays crisp under HyperGlass.
- **v4.3.5**: Automatically hide Band-12 overlays and pause HyperGlass WGC over exclusive fullscreen games; fixed League of Legends Alt-Tab return.
- **v4.3.4**: Paused HyperMouse automatically over borderless fullscreen games; fixed LoL launch focus race.
- **v4.3.3**: Fixed foreground & Alt-Tab activation for League of Legends and fullscreen games.
- **v4.3.2**: Prevented desktop ListView scrollbars & label clipping on 1080p and dual-mode displays.
- **v4.3.1**: Fixed Dock 99% CPU freeze on icon-less apps and MacSnip trimmer header styling.
- **v4.3.0**: Cross-PC transparency diagnostic banner (`EnableTransparency = 0`, Energy Saver, High Contrast), live `WM_SETTINGCHANGE`/`WM_POWERBROADCAST` refresh, and automatic Windows 10 / Win11 21H2 Acrylic fallback.

### v4.2.x — MacUpdater & MacSnip Upgrades
- **v4.2.1**: Anonymous GitCode China mirror (`api.gitcode.com` + blobs CDN) for VPN-free updates in mainland China.
- **v4.2.0**: Native **`MacUpdater.exe`** (0% idle cost, Auto GitHub → GitCode, `bcrypt` SHA-256 verification, detached self-apply). **MacSnip** microphone toggle & live WASAPI input device mixer into AAC. Launcher **Run as Administrator** (`Ctrl+Shift+Enter` / shield) for `MacTerminal`, `MacSnip`, and system tools. Finder **Context Menu toggles** (Xiaomi Share OFF by default).

### v4.1.x — MacSnip, Print/Drive Tools & VRAM Optimization
- **v4.1.2**: Native **`MacSnip.exe`** screenshot & **30 / 50 / 60 / 120 FPS** GPU H.264 recorder (WGC + NV12 + WASAPI AAC), built-in **video trimmer** locked to WASAPI audio master clock, HyperGlass support in Preview Wing & Quick Look, `Win+Shift+S` and `Print Screen` shortcuts, Finder/Desktop `Edit video…` menu.
- **v4.1.1**: **-79% Dock HyperGlass VRAM** optimization (0 ms async attach + 2-stage 45 s idle GPU/VRAM release).
- **v4.1.0**: MacFinder **Drive Context Actions** (safe Eject, Rename, Format) and **Native Print Preview & Settings Dialog**.

### v4.0.0 — IslandShell Rebrand & Performance Milestones
- Reached **-60% RAM (Working Set)**, **-59% Commit**, **-38% Dedicated VRAM**, and **-70% Kernel Handles** vs stock Windows 11 shell stack with all features active.

### v3.x — Suite Expansion & Unified Glass Engine
- **v3.11.0**: Config export/import/share (`config_share`), uninstaller, HDR/multi-monitor HyperGlass fixes, smoother Alt+Tab.
- **Phase 6**: **`MacTerminal.exe`** — native ConPTY GPU terminal with tabs, split panes, and glass backdrops.
- **Phase 5**: **`HyperMouse`** — zero-idle Raw Input cursor motion blur helper.
- **Phase 4**: Shared **HyperGlass** WGC optical refraction engine + Liquid Glass **Alt+Tab** sliding glass.
- **Phase 3**: MacFinder File Shelf, Visual Filter Panel, PDF Quick Look pagination, Tab drag-to-split, Workspaces, Cloud badges.
- **Phase 2**: Activity Monitor EcoQoS / Quiet background / hybrid P+E core CPU awareness, `Win+Arrows` / `Win+M` snapping, borderless fullscreen Dock guard.
- **Phase 1**: VRAM/memory leak fixes, idle working-set trim, file operation safety.
- **v3.10.0**: 1-click `Install-IslandShell.cmd` / `Restore-Windows.cmd` wrappers, Authenticode signing & unblock pipeline.
- **v3.0.0**: Rebrand to **IslandShell**, 180 Hz GPU DirectComposition Island panels, 18 GPU Window Animations (`MacAnimHook.dll`), Zen/Arc gradients & accent themes, macOS Icon Pack (Light & Dark), per-screen refresh rates, memory-mapped `v2` USN whole-PC search, Photos View, Preview Wing, Quick Look, Tags, Media Converter, ZIP64/7z/RAR engine, customizable window control buttons, middle-click auto-scroll, inline Chinese IME in Launcher, trilingual UI (EN / FR / 简体中文).

### v2.x — Native Companions & Hardware Controls
- **v2.9.0**: Keyboard volume wheel & media keys in `--shell` mode, Liquid Glass Volume OSD, optional **LEWITT CONNECT 6** USB DSP control (`dB + %`).
- **v2.4.0–v2.8.1**: Launcher whole-PC search, self-healing & UWP Dock icons, Desktop OLE drag-and-drop, Dock drag-reorder & squircle icons, multi-monitor primary fixes.
- **v2.1.0–v2.3.0**: Dark Liquid Glass menus & Alt+Tab, Finder Zip/drag-and-drop/row zoom, `%env%` / `shell:` navigation, Activity Monitor New Task.

### v1.0 — Standalone Shell Host Origin
- Extracted **Mac Island & Dock** into a standalone C++23 executable requiring **no Windhawk at runtime**.
- Added **`ShellHost`** (`Winlogon\Shell` replacement), native desktop icons (`SysListView32` + `IContextMenu`), watchdog auto-restart, macOS `Win+R` dialog, reversible `debloat.ps1`, initial **`MacFinder.exe`**, and **`MacActivityMonitor.exe`**.

---

## Part 2 — Original Foundation: Mac Island & Dock by `caliberda`

All credit for the original Dynamic Island, Dock concept, core UI/UX, widgets, and upstream `v4.0.0` Windhawk mod belongs to **caliberda** (`@cesar.kali`):
- **Website:** [caliberda.com.br](https://caliberda.com.br)
- **Mod Site:** [island.caliberda.com.br](https://island.caliberda.com.br)
- **Windhawk Mod:** [windhawk.net/mods/mac-island-dock](https://windhawk.net/mods/mac-island-dock)
- **Instagram:** `@cesar.kali`

Key upstream `v4.0.0` foundation features preserved in IslandShell:
- Dynamic Island pill, Fixed/Notch styles, 56 panels (calendar with lunar dates, weather, media & word-by-word lyrics, visualizer styles, notifications & app rules, Bluetooth battery, OBS Studio control, Wallpaper Engine integration, timers/alarms/Pomodoro, focus & tasks, notes, control center, system tray popover).
- Faísca / Island Pet (Orb & Flame shapes, moods, games, thoughts, sound reactions).
- Profiles (add/rename/duplicate/import/export, auto-switch rules), backup/restore with undo, and upstream localization framework.
