<div align="center">

# IslandShell

**A lightweight, native C++23 macOS-inspired desktop shell and dark Liquid Glass system suite for Windows 11 (x64).**
<sub>*Formerly Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=Downloads)](https://github.com/Petittux1/IslandShell/releases)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![Idle CPU](https://img.shields.io/badge/Idle%20CPU-0.000%25-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Français](README.fr.md)

<br>

<img src="docs/screenshots/desktop_overview.jpg" alt="IslandShell desktop with Dynamic Island, MacFinder, MacActivityMonitor, and macOS Dock" width="100%">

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

Run it safely alongside stock Windows (`--hide-taskbar`) or replace `explorer.exe` completely as your `Winlogon\Shell` (`--shell`) — **no Windhawk required at runtime**. You get a unified dark **Liquid Glass** desktop shell, custom Finder, custom Activity Monitor, GPU window animations, and instant whole-PC search while using **~3× less RAM and handles** than the stock Windows 11 shell stack.

> **Unified UI Languages:** Switching the language inside **Island Settings** live-updates the Island, Dock, Desktop, Launcher, `MacFinder`, `MacActivityMonitor`, Volume OSD, and `Win+R` dialog across **English**, **French**, and **Simplified Chinese**.

**Who is this for?** Anyone who wants a fast, open-source, native **C++23 / Win32 / Direct2D** Windows 11 customization suite and Explorer replacement — without Electron/WebView2 memory bloat, without keeping Windhawk running in the background, and with full rollback to stock `explorer.exe` at any time.

---

## Highlights

- **🏝️ Dynamic Island & Launcher**
  Live media, weather, notifications, draggable system tray popover, Control Center with **multi-monitor brightness** (laptop + external DDC/CI displays), whole-PC file search, and **Windows Settings search** with star-to-favorite.

- **🚀 Standalone macOS Dock**
  Floating Liquid Glass Dock with optional **macOS Squircle Icons** (`SHIL_JUMBO` 256×256 superellipse), self-healing pins for auto-updating & UWP apps, **per-monitor icon sizes** for mixed-DPI setups, and **freely reorderable built-in system shortcuts** (Finder, Activity Monitor, Recycle Bin) toggled in Island Settings.

- **✨ GPU Window Animations *(Optional, OFF by default)***
  18 Direct3D 11 + DirectComposition effects with **independent `100–800 ms` duration sliders** for Open, Minimize & Restore, and Close:
  - **Open (6):** Pop from Dock, Genie from Dock, Spring Scale, KDE Glide (3D), Sheet Drop (3D), Liquid Bloom
  - **Minimize / Restore (5):** Spring Scale, Dock Spring, 48-row macOS Genie, KDE Glide (3D), Origami Fold
  - **Close (7):** Disintegration, Thanos Dust, Glass Shatter, Retro TV Off, Spring Fade, Fire Burn, KDE Glide (3D)
  - **Alt+Tab Switch:** subtle 3D tilt-in transition
  - Uses an optional signed 15 KB `MacAnimHook.dll` (strictly **unloaded** when animations are off, `0.000%` idle CPU) and a persistent DXBC shader cache (`anim_shaders.bin`).

- **📁 MacFinder (`MacFinder.exe`)**
  Native Direct2D dark Liquid Glass file manager featuring **Dual Pane (`F3`)**, tabs, breadcrumb & command address bar (`wt`, `cmd`, `code .`, `%appdata%`), **auto-discovered Cloud Drives** (OneDrive, Google Drive, WPS Cloud), **shared memory-mapped `v2` USN search index**, persistent disk thumbnail cache with EXIF/RAW fast-path, `Ctrl+Wheel` 6-step zoom (in both Details & Grid views), Quick Preview (`Space`), ZIP/7-Zip/RAR browsing & single `Compress ▸` submenu, persistent *"Open with → Always use"* default apps, browser *"Show in folder"* highlight, and dark Liquid Glass context menus (Paste shortcut, Defender scan, Xiaomi Share, Set as wallpaper).

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  Native Direct2D dark Liquid Glass Task Manager with a virtualized process table, live 60 s CPU (total + per-core), memory, multi-GPU (DXGI + PDH), disk & network graphs, 1-click Startup toggle, and a fallback button for stock `Taskmgr.exe`.

- **🎛️ Hardware Audio Interface & Liquid Glass Volume OSD**
  Keyboard volume wheels and media keys work natively in `--shell` mode with a smooth non-linear Liquid Glass HUD. Optional direct USB audio interface DSP control (e.g., **LEWITT CONNECT 6** — Speakers / Headphone 1 / Headphone 2 / Loopback 1) shows **dB + %** in both the OSD and Island Control Center.

- **🖥️ Desktop Icons, Alt+Tab & Spotlight `Win+R`**
  Free macOS-style desktop icon placement + snap/rearrange, OLE drag-and-drop, automatic Windows wallpaper sync across multi-monitor resolutions, Acrylic `Alt+Tab` switcher, and Spotlight-style `Win+R`.

---

## Benchmarks vs. Stock Windows 11

Measured live on **Windows 11 x64 (24 logical CPUs)** in `--shell` mode:

| Metric | This Project | Stock / Remaining Win11 UI\* | Result |
|---|---:|---:|---|
| **Shell Working Set** (`MacIslandDock` + supervisor) | **204.8 MB** | 536.5 MB *(+ `explorer.exe`)* | **2.6× lighter** *(~3–4× vs. full stock)* |
| **Shell Private RAM** (`MacIslandDock` + supervisor) | **215.0 MB** | 359.3 MB *(+ `explorer.exe`)* | **-40% vs. remaining hosts** *(~3× vs. full stock)* |
| **True Idle CPU** | **0.000%** | 0.000–0.013% | **Zero idle overhead** |
| **Threads / Kernel Handles** | **72 / 1,520** | 119 / 4,845 *(+ `explorer.exe`)* | **3.2× fewer handles** |
| **Whole-PC Search Index** (`1,200,316` files, `v2` mmap) | **75.68 MB** disk · **0.19 ms** load · **+0.15 MB** Private | `SearchIndexer` service | **Shared across Dock & Finder, 15–51 ms search** |
| **MacFinder** (`Downloads`, 227 items) | **24.8 MiB** Private WS · **0.0% CPU** | 133.6 MiB (`explorer.exe`) | **5.4× lighter** |
| **MacActivityMonitor** (live graphs) | **30.7 MiB** Private WS · **~0.3% CPU** | 79.9 MiB · 6.1% CPU (`Taskmgr.exe`) | **-61.5% RAM, ~20× less CPU** |

<sub>\*Remaining Win11 UI hosts measured during `--shell` session (`SearchHost`, `StartMenuExperienceHost`, `ShellHost`×2, `TextInputHost`). Full stock Windows adds `explorer.exe` (~150–300 MB, ~2,000–3,000 handles) and `Widgets`/WebView2 (~100–300 MB).</sub>

---

## Quick Start

### 1. Download & Extract
Grab the latest `IslandShell-v*-win64.zip` from [**Releases**](https://github.com/Petittux1/IslandShell/releases) and extract it to a permanent folder (e.g., `C:\Tools\IslandShell\`). Included files:
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`)

### 2. Try Safely in App Mode (keeps `explorer.exe`)
```powershell
.\MacIslandDock.exe --hide-taskbar
```
Or enable auto-start alongside stock Windows:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app
```

### 3. Switch to Full Shell Mode (replaces `explorer.exe`)
**Recommended (UIAccess — signed local cert, enables full window animation hooks & elevated window interaction):**
```powershell
# 1. In an Administrator PowerShell
.\scripts\install_uiaccess.ps1 -SkipBuild

# 2. In a normal (non-elevated) PowerShell
Start-Process "C:\Program Files\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'
```
*(Or use standard shell registration without UIAccess: `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell`, then sign out and back in.)*

### 4. Optional: Reversible Windows Debloat & Default Finder
```powershell
# Preview changes (read-only, no admin required)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Apply / Roll back (Administrator PowerShell; saves full backup JSON first)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo

# Register or restore MacFinder as the default folder handler (per-user)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1
```

### 5. Revert to Stock Windows / Emergency Recovery
- **Normal revert:** `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock`, then sign out and back in.
- **Emergency recovery:** Press **`Ctrl + Shift + Esc`** → **File → Run new task** → run **`explorer.exe`**. An automatic watchdog also restarts `explorer.exe` after 5 crashes within 60 seconds and writes diagnostics to `%LOCALAPPDATA%\MacIslandDock\crash.log`.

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

#### MacFinder (`MacFinder.exe`)
| Shortcut | Action |
|---|---|
| `Ctrl + Wheel` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | 6-level zoom within active Details or Grid view |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | New tab / Close tab / Switch tab |
| `Ctrl + L` or `Alt + D` | Edit path or run command (`wt`, `cmd`, `powershell`, `code .`, `%appdata%`) |
| `Ctrl + F` / `Ctrl + Shift + F` | Focus search / Whole-PC USN index search (`pc:` or `*`) |
| `F3` / `Tab` | Toggle Dual Pane / Switch active pane |
| `Ctrl + H` / `Space` | Toggle hidden files / Quick Preview pane |
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | Rename (Bulk Rename on multi-select) / Recycle / Permanent delete / New folder |
| `Ctrl + Z` / `Ctrl + Y` | Undo / Redo file operations |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | Copy / Cut / Paste files, PNG screenshot, or TXT / Select all |
| `Alt + Left` / `Alt + Right` / `Backspace` | Back / Forward / Up |

</details>

<details>
<summary><b>🛠️ Building from Source</b></summary>

<br>

#### Prerequisites
1. **Windows 11 (x64)**
2. **Clang 20+ (`x86_64-w64-mingw32`)** — defaults to Windhawk's bundled `C:\Program Files\Windhawk\Compiler\bin\clang++.exe` (override with `-ClangPath` or `$env:CLANG_PATH`).
3. **Python 3.10+** — patches upstream core and embeds `src/app.manifest`.
4. **Upstream `mac-island-dock.wh.cpp` (v3.4.1)** *(only needed for `-Target shell` or `all`)* — install via [Windhawk](https://windhawk.net) or extract from `upstream-mac-island-dock-v3.4.1-source.zip` on Releases and set `$env:MAC_ISLAND_SRC`. `MacFinder` and `MacActivityMonitor` compile standalone with zero upstream files.

```powershell
# Build everything (shell, launcher, MacAnimHook.dll, finder, monitor)
.\build.ps1 -Target all

# Build UIAccess shell + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Build only MacFinder or MacActivityMonitor
.\build.ps1 -Target finder
.\build.ps1 -Target monitor

# Install signed UIAccess build to C:\Program Files\MacIslandDock\
.\scripts\install_uiaccess.ps1 -SkipBuild

# Hot-swap updated *_new.exe binaries (non-UIAccess mode)
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 Original vs. Adapted Components & Credits</b></summary>

<br>

| Component | Origin | Author / Source | Notes |
|---|---|---|---|
| **Dynamic Island & Launcher Core** | Adapted (build-time patch) | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali) ([site](https://island.caliberda.com.br), v3.4.1, GPL-3.0) | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) strips Windhawk/Explorer hooks, caps animations at 60 FPS, adds PC file & Windows Settings search with favorites, unifies EN/FR/ZH live switching, and embeds native Dock & Animation settings. |
| **Taskbar Auto-Hide XAML** | Upstream reference | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | Credited in upstream `mac-island-dock.wh.cpp`. |
| **Debloat List & `Win+R` Parsing** | Inspired / Adapted concepts | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust) (MIT / Apache-2.0) | [`scripts/debloat.ps1`](scripts/debloat.ps1) and `SplitCommandLikeWinRust` in [`src/run_dialog.cpp`](src/run_dialog.cpp). No Rust code included. |
| **Finder Performance Techniques** | Inspired / Adapted concepts | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Disk thumbnail cache, EXIF/RAW fast-path, WinRT `NeighboringFilesQuery`, unprivileged NTFS USN index, parallel `CopyFile2`/`DeleteFileW`, reversible default folder toggle, and command/paste-as-file UX — implemented natively in C++23. |
| **`MacFinder`, `MacActivityMonitor`, Dock, Shell Host, Desktop Icons, Window Animator, `MacAnimHook.dll`, Audio DSP, Volume OSD, Alt+Tab, Liquid Glass Theme** | **Original** | This repository | Written from scratch in C++23 + Win32 / Direct2D / D3D11 / DirectComposition. |

</details>

---

## License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)** in compliance with upstream *Mac Island & Dock*. See [`LICENSE`](LICENSE) for details.
