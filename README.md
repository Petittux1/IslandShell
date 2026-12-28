<div align="center">

# IslandShell

**A lightweight, native C++23 macOS-inspired desktop shell and dark Liquid Glass system suite for Windows 11 (x64).**
<sub>*Formerly Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=Downloads)](https://github.com/Petittux1/IslandShell/releases)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![RAM](https://img.shields.io/badge/RAM--59%25_vs_Win11-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![Dock Idle](https://img.shields.io/badge/Dock_Idle-0.013%25_CPU-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Français](README.fr.md)

<br>

<img src="docs/social_preview.png" alt="IslandShell desktop with Dynamic Island, MacFinder, MacActivityMonitor, and macOS Dock" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="58%">
      <img src="docs/screenshots/island_weather.jpg" alt="Dynamic Island Weather Panel" width="100%">
      <br><sub><b>Dynamic Island — Weather & Live Stats</b></sub>
    </td>
    <td align="center" width="42%">
      <img src="docs/screenshots/island_tray.png" alt="Dynamic Island System Tray Popover" width="100%">
      <br><sub><b>System Tray Popover — Drag & Pin Icons</b></sub>
    </td>
  </tr>
</table>

</div>

---

## Why This Exists

Run it safely alongside stock Windows (`--hide-taskbar`) or replace `explorer.exe` completely as your `Winlogon\Shell` (`--shell`) — **no Windhawk required at runtime**. You get a unified dark **Liquid Glass** desktop shell, custom Finder, custom Activity Monitor, GPU window animations, and instant whole-PC search while using **59% less private RAM and 73% fewer handles** than the stock Windows 11 shell stack.

> **Unified UI Languages:** Switching the language inside **Island Settings** live-updates the Island, Dock, Desktop, Launcher, `MacFinder`, `MacActivityMonitor`, `MacTerminal`, Volume OSD, and `Win+R` dialog across **English**, **French**, and **Simplified Chinese**.

**Who is this for?** Anyone who wants a fast, open-source, native **C++23 / Win32 / Direct2D** Windows 11 customization suite and Explorer replacement — without Electron/WebView2 memory bloat, without keeping Windhawk running in the background, and with full rollback to stock `explorer.exe` at any time.

---

## Highlights

- **🏝️ Dynamic Island & Launcher (`v4.0.0` Core)**
  DirectComposition GPU rendering (`WS_EX_NOREDIRECTIONBITMAP`) for Island pills, placed banner, and all 56 panels up to **180 Hz** (zero Liquid Glass flash, open/close content snapshot). **Per-screen independent animation refresh rate** (`Screen / 144 / 120 / 90 / 60 / 30 FPS`), unified multi-threaded Direct2D GPU pipeline, 1 Hz tick coalescing & 5 s slow-probe throttling, **centered inline Chinese IME bar** in Launcher, live media, weather, notifications, draggable system tray popover, Control Center with **multi-monitor brightness** (laptop + external DDC/CI displays), whole-PC file search, and **Windows Settings search** with star-to-favorite.

- **🚀 Standalone macOS Dock**
  Floating Liquid Glass Dock with optional **macOS Icon Pack (Light & Dark Mode)** for Dock, Finder, and Desktop (including custom dark-mode icons & `%APPDATA%\MacIslandDock\icons\` overrides), **multi-window indicator dots** (up to 4 dots: white = open, blue = minimized), and a **zero-idle-cost Liquid Glass Hover Window Picker** (`DwmRegisterThumbnail`, localized *Minimized* badge, instant restore/close). Zero-latency reveal/hover, self-healing pins for auto-updating & UWP apps, **per-monitor icon sizes** for mixed-DPI setups, freely reorderable built-in system shortcuts (Finder, Activity Monitor, Recycle Bin), and **Segoe Fluent Icons** in all Liquid Glass context menus.

- **✨ GPU Window Animations *(Optional, OFF by default)***
  18 Direct3D 11 + DirectComposition effects with **independent `100–800 ms` duration sliders** for Open, Minimize & Restore, and Close:
  - **Open (6):** Pop from Dock, Genie from Dock, Spring Scale, KDE Glide (3D), Sheet Drop (3D), Liquid Bloom *(with flash-free launch cloak timing)*
  - **Minimize / Restore (5):** Spring Scale, Dock Spring, 48-row macOS Genie, KDE Glide (3D), Origami Fold
  - **Close (7):** Disintegration, Thanos Dust, Glass Shatter, Retro TV Off, Spring Fade, Fire Burn, KDE Glide (3D)
  - **Alt+Tab Switch:** subtle 3D tilt-in transition
  - Uses an optional signed 15 KB `MacAnimHook.dll` (strictly **unloaded** when animations are off) and a persistent DXBC shader cache (`anim_shaders.bin`). Its D3D11 shader device is **isolated from Direct2D and auto-releases after 15 s idle** (zero idle threads/VRAM and zero icon interference).

- **📁 MacFinder (`MacFinder.exe`)**
  **100% Direct2D virtualized views** with native **60–240 Hz smooth scrolling** and **middle-click auto-scroll**. **Arke/Arc-inspired UI & built-in Settings page** featuring customizable **Zen/Arc multi-stop background gradients**, **custom accent color**, **customizable Acrylic transparency (0–100%)**, optional **macOS folder/file/desktop icon pack**, and **customizable Window Control Buttons** (macOS Liquid Glass orbs or borderless Windows vector glyphs with radial hover glow + any custom button order). Includes **Photos View** with progressive HD thumbnail upgrades, **Floating Preview Wing** (animated external side wing, auto-overlay when maximized), **Quick Look (`Space`)**, **native PDF preview**, recursive subfolder search & advanced filters (`ext:`, `size:`, `date:`, `type:`), shared memory-mapped `v2` USN whole-PC search index, **color tags**, **right-click media converter**, **`New ▸` submenu** (folder, text, shortcut, etc.), **Dual Pane (`F3`)**, tabs, command address bar (`wt`, `cmd`, `code .`, `%appdata%`), auto-discovered Cloud Drives (OneDrive, Google Drive, WPS Cloud), **ZIP64/7-Zip/RAR archive engine** with single `Compress ▸` submenu, reliable OLE drag-and-drop & `Ctrl+V`, persistent *"Open with → Always use"* defaults, browser *"Show in folder"* highlight, and Fluent-icon Liquid Glass context menus.

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  **100% Direct2D virtualized process list** with 60–240 Hz smooth scrolling and **middle-click auto-scroll**, live 60 s CPU (total + per-core), memory, multi-GPU (DXGI + PDH), disk & network graphs, 1-click Startup toggle, a fallback button for stock `Taskmgr.exe`, and **live-synced gradients, accent color, Acrylic transparency, and custom Window Control Buttons** with MacFinder.

- **⌨️ MacTerminal (`MacTerminal.exe`)**
  Native ConPTY terminal (PowerShell, PowerShell 7, CMD) with tabs, split panes, Opaque / Acrylic / HyperGlass backdrops, menus in English, French and Chinese.

- **🧩 Also included**
  **HyperGlass** backdrop (Dock, MacFinder, MacActivityMonitor, MacTerminal; sliders in MacFinder settings, the Island's Dock settings and the Terminal gear menu), optional **HyperMouse** cursor motion blur, **Win+Arrows / Win+M** window snapping (`--shell`), MacFinder **Shelf** and tab **Workspaces**, and Activity Monitor **Quiet background** (throttles the apps you tick, only while Activity Monitor is open).

- **🎛️ Hardware Audio Interface & Liquid Glass Volume OSD**
  Keyboard volume wheels and media keys work natively in `--shell` mode with a smooth non-linear Liquid Glass HUD. Optional direct USB audio interface DSP control (e.g., **LEWITT CONNECT 6** — Speakers / Headphone 1 / Headphone 2 / Loopback 1) shows **dB + %** in both the OSD and Island Control Center.

- **🖥️ Desktop Icons, Alt+Tab & Spotlight `Win+R`**
  Free macOS-style desktop icon placement + snap/rearrange, optional **macOS desktop icons**, **Fluent Icons** in Desktop context menus, OLE drag-and-drop, automatic Windows wallpaper sync across multi-monitor resolutions, Acrylic `Alt+Tab` switcher, and Spotlight-style `Win+R`.

---

## Benchmarks vs. Stock Windows 11

Measured live and simultaneously on **Windows 11 x64 (`v3.10.0`, 24T Ryzen AI 9 HX 370, 31.1 GB RAM, Radeon 890M 2880×1800 @120Hz + RTX 5060 2560×1440 @180Hz)**:

| Metric | IslandShell `v3.10.0` *(idle + watchdog)* | Windows 11 Stock\** *(standby)* | Difference |
|---|---:|---:|---|
| **Private RAM (`PrivWS`)** | **86.2 MB** | 209.4 MB | **−59% (−123 MB)** |
| **Total Working Set (`WS`)** | **200.3 MB** | 662.8 MB | **−70% (−463 MB)** |
| **Commit Memory** | **173.4 MB** | 466.5 MB | **−63% (−293 MB)** |
| **Threads** *(after 15 s idle release)* | **49 – 52** | 117 | **−56% (−66 threads)** |
| **Kernel Handles** | **1,481** | 5,582 | **−73% (−4,100 handles)** |
| **GDI Objects** | **116** | 248 | **−53% (−132 objects)** |
| **Dedicated VRAM** | **61.4 MB** | 98.0 MB | **−37% (−36.6 MB)** |
| **Shared VRAM** | **5.6 MB** | 1.3 MB | +4.3 MB |
| **Idle CPU (24T)** | **0.013%** Dock main thread · **0.43%** total *(2 live 120/180 Hz Islands)* | 0.00% *(static taskbar)* | +0.43% *(live widgets)* |
| **Whole-PC Search Index** (`1,200,316` files, `v2` mmap) | **75.68 MB** disk · **0.19 ms** load · **+0.15 MB** private | `SearchIndexer` service | **Shared Dock & Finder, 15–51 ms** |
| **MacFinder** (`Downloads`, 227 items) | **24.8 MiB** Private WS · **0.0% CPU** | 133.6 MiB (`explorer.exe`) | **5.4× lighter** |
| **MacActivityMonitor** (live graphs) | **30.7 MiB** Private WS · **~0.3% CPU** | 79.9 MiB · 6.1% CPU (`Taskmgr.exe`) | **−61.5% RAM, ~20× less CPU** |

<sub>\*Simultaneous Windows 11 Stock total = `explorer.exe` + `StartMenuExperienceHost` + `SearchHost` + `ShellExperienceHost` measured in standby (excludes shared `TextInputHost`, `SearchIndexer`, and `dwm.exe`).</sub>

---

## Quick Start

### 1. Download & Extract
Grab the latest `IslandShell-v*-win64.zip` from [**Releases**](https://github.com/Petittux1/IslandShell/releases), **right-click → Extract All** into a permanent folder (e.g., `C:\Tools\IslandShell\`). Included contents:
- **`Install-IslandShell.cmd`** & **`Restore-Windows.cmd`** *(1-click install / revert)*
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`, `MacTerminal.exe`
- `icons\macos\` *(optional macOS Light & Dark icon pack)*
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`, `uninstall.ps1`)

### 2. Choose Your Mode

#### Option A — Try safely in 10 seconds *(keeps `explorer.exe`)*
Double-click **`MacIslandDock.exe`** from the extracted folder (or run `.\MacIslandDock.exe --hide-taskbar` to hide the Windows taskbar).

#### Option B — Full Shell Mode *(Recommended, replaces `explorer.exe` — no terminal needed)*
1. Double-click **`Install-IslandShell.cmd`** and accept the Administrator prompt.
   *(Automatically unblocks downloaded files, creates a trusted local certificate, signs & installs **all 6 binaries** + macOS icons to `$env:ProgramFiles\MacIslandDock\`, sets `Winlogon\Shell`, and optionally sets MacFinder as default.)*
2. **Sign out and sign back in** *(or reboot)* when prompted so `explorer.exe` is cleanly replaced.

> **Good to know on first boot in `--shell` mode:**
> - **`Ctrl + Shift + Esc`** opens **MacActivityMonitor** (while `Ctrl + Alt + Del` intentionally keeps stock Windows Task Manager for emergency recovery).
> - Desktop icons start in a fresh layout the first time you switch to `--shell` mode — right-click the Desktop → **Rearrange** or drag them freely; positions are saved automatically.

### 3. Revert to Stock Windows / Emergency Recovery
- **Normal revert:** Double-click **`Restore-Windows.cmd`** and sign out/back in.
- **Emergency recovery:** Press **`Ctrl + Shift + Esc`** → **File → Run new task** → run **`explorer.exe`**. An automatic watchdog also restarts `explorer.exe` after 5 crashes within 60 seconds and writes diagnostics to `%LOCALAPPDATA%\MacIslandDock\crash.log`.
- **Quit from the Dock menu** in `--shell` mode starts Explorer again for the current session.
- **Uninstall completely** (programs, settings, certificate, startup entry, default folder handler): preview with `.\scripts\uninstall.ps1 -DryRun`, then run `.\scripts\uninstall.ps1` in an Administrator PowerShell and type `UNINSTALL`.

<details>
<summary><b>⚙️ Optional PowerShell Commands (Auto-start, Debloat, CLI Install)</b></summary>

<br>

```powershell
# Auto-start alongside stock Windows (app mode, keeps explorer.exe)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app

# Manual Full Shell install (same as Install-IslandShell.cmd, Administrator PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild

# Alternative Full Shell mode without UIAccess (sign out and back in after)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell

# Manual revert to stock Windows (same as Restore-Windows.cmd)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock

# Launch immediately without signing out (non-Admin PowerShell; sign out/reboot still recommended)
Start-Process "$env:ProgramFiles\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'

# Register or restore MacFinder as the default folder handler (per-user)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode register
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode unregister

# Preview reversible Windows debloat (read-only, no admin required)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Apply / Roll back (Administrator PowerShell; saves full backup JSON first)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

</details>

---

## Settings, Backup & Sharing

In the Island's settings, **Backup**: *Export* / *Import* keep the Island's own backup. **Share** saves Island + Dock settings, theme and pinned apps to one file you can give to someone else; screens, icon/sound/wallpaper files, personal paths and pins with arguments are left out. *Import* accepts either file; before importing a shared one, the current settings are saved to `%LOCALAPPDATA%\MacIslandDock\before-import-<date>.txt`. **Reset Dock settings** resets every Dock option and nothing else.

---

<details>
<summary><b>⌨️ Keyboard Shortcuts</b></summary>

<br>

#### Global Shell (`--shell` mode)
| Shortcut | Action |
|---|---|
| `Win` | Open Dynamic Island Launcher |
| `Win + E` | Open **MacFinder** |
| `Win + R` | Open Spotlight-style Run Dialog |
| `Win + D` | Toggle Desktop |
| `Win + I` | Open Windows Settings |
| `Win + Shift + S` | Open Snipping Tool |
| `Win + Space` | Switch input language |
| `Ctrl + Shift + Esc` | Open **MacActivityMonitor** |
| `Alt + Tab` / `Alt + Shift + Tab` | Liquid Glass Application Switcher (`Esc` cancels) |

#### MacFinder & MacActivityMonitor
| Shortcut | Action |
|---|---|
| `Middle-click` | Smooth auto-scroll (both MacFinder & MacActivityMonitor) |
| `Ctrl + Wheel` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | 6-level zoom within active Details, Grid, or Photos View |
| `Space` | Quick Look / Quick Preview (images, video, text, native PDF) |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | New tab / Close tab / Switch tab |
| `Ctrl + L` or `Alt + D` | Edit path or run command (`wt`, `cmd`, `powershell`, `code .`, `%appdata%`) |
| `Ctrl + F` / `Ctrl + Shift + F` | Recursive search (`ext:`, `size:`, `date:`, `type:`) / Whole-PC USN search (`pc:` or `*`) |
| `F3` / `Tab` | Toggle Dual Pane / Switch active pane |
| `Ctrl + H` | Toggle hidden files |
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | Rename (Bulk Rename on multi-select) / Recycle / Permanent delete / New folder |
| `Ctrl + Z` / `Ctrl + Y` | Undo / Redo file operations |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | Copy / Cut / Paste files, PNG screenshot, or TXT / Select all |
| `Alt + Left` / `Alt + Right` / `Backspace` | Back / Forward / Up |

*(Theme gradients, accent color, Acrylic transparency, macOS icon pack, Photos View defaults, and Window Control Buttons are configured directly inside MacFinder's built-in **Settings** page and live-sync with MacActivityMonitor.)*

</details>

<details>
<summary><b>🛠️ Building from Source</b></summary>

<br>

#### Prerequisites
1. **Windows 11 (x64)**
2. **Clang 20+ (`x86_64-w64-mingw32`)** — defaults to Windhawk's bundled `C:\Program Files\Windhawk\Compiler\bin\clang++.exe` (override with `-ClangPath` or `$env:CLANG_PATH`).
3. **Python 3.10+** — patches upstream core and embeds `src/app.manifest`.
4. **Upstream `mac-island-dock.wh.cpp` (v4.0.0)** *(only needed for `-Target shell` or `all`)* — install via [Windhawk](https://windhawk.net) and set `$env:MAC_ISLAND_SRC` if installed in a custom path. `MacFinder`, `MacActivityMonitor` and `MacTerminal` compile standalone with zero upstream files.

```powershell
# Build everything (shell, launcher, MacAnimHook.dll, finder, monitor, terminal)
.\build.ps1 -Target all

# Build UIAccess shell + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Build only MacFinder, MacActivityMonitor or MacTerminal
.\build.ps1 -Target finder
.\build.ps1 -Target monitor
.\build.ps1 -Target terminal

# Install signed UIAccess build to $env:ProgramFiles\MacIslandDock\
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild

# Hot-swap updated *_new.exe binaries (non-UIAccess mode)
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 Original vs. Adapted Components & Credits</b></summary>

<br>

| Component | Origin | Author / Source | Notes |
|---|---|---|---|
| **Dynamic Island & Launcher Core** | Adapted (build-time patch) | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali) ([site](https://island.caliberda.com.br), v4.0.0, GPL-3.0) | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) strips Windhawk/Explorer hooks, adds DirectComposition 180 Hz GPU panels & pills, unifies the Direct2D GPU pipeline, adds PC file & Windows Settings search with favorites, unifies EN/FR/ZH live switching, and embeds native Dock & Animation settings. |
| **Taskbar Auto-Hide XAML** | Upstream reference | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | Credited in upstream `mac-island-dock.wh.cpp`. |
| **Debloat List & `Win+R` Parsing** | Inspired / Adapted concepts | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust) (MIT / Apache-2.0) | [`scripts/debloat.ps1`](scripts/debloat.ps1) and `SplitCommandLikeWinRust` in [`src/run_dialog.cpp`](src/run_dialog.cpp). No Rust code included. |
| **Finder Performance Techniques** | Inspired / Adapted concepts | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Disk thumbnail cache, EXIF/RAW fast-path, WinRT `NeighboringFilesQuery`, unprivileged NTFS USN index, parallel `CopyFile2`/`DeleteFileW`, reversible default folder toggle, and command/paste-as-file UX — implemented natively in C++23. |
| **Finder UI & Photos View Design** | Design inspiration | **Koimsurai** — [Arke](https://github.com/Koimsurai/Arke) | Visual inspiration for MacFinder's modernized interior layout, Photos View, and context menu icons. |
| **WhiteSur Icon Theme** | Bundled optional asset | **vinceliuice** — [WhiteSur-icon-theme](https://github.com/vinceliuice/WhiteSur-icon-theme) (GPL-3.0) | Selected `places`, `devices`, `mimetypes`, and `apps` icons rasterized to 256×256 PNG under `assets/icons/macos/`. See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). |
| **mac-icons** | Bundled optional asset | **sameerasw** — [mac-icons](https://github.com/sameerasw/mac-icons) (CC0) | Modern macOS folder icons normalized to 256×256 PNG under `assets/icons/macos/`. |
| **`MacFinder`, `MacActivityMonitor`, Dock, Shell Host, Desktop Icons, Window Animator, `MacAnimHook.dll`, Audio DSP, Volume OSD, Alt+Tab, Liquid Glass Theme** | **Original** | This repository | Written from scratch in C++23 + Win32 / Direct2D / D3D11 / DirectComposition. |

</details>

---

## License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)** in compliance with upstream *Mac Island & Dock*. See [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for details.
