# Mac Island & Dock Standalone

A lightweight, native **C++23 + Win32 / Direct2D** standalone macOS-inspired desktop shell and dark **Liquid Glass** system suite for **Windows 11 (x64)**.

It wraps and adapts the Dynamic Island & Launcher engine from **caliberda's** *Mac Island & Dock* into a standalone executable (`MacIslandDock.exe`) that does **not** require Windhawk at runtime and can either run alongside stock Windows (`--hide-taskbar`) or replace `explorer.exe` completely as your `Winlogon\Shell` (`--shell`) — paired with custom Direct2D replacements for File Explorer (`MacFinder.exe`) and Task Manager (`MacActivityMonitor.exe`).

> [!NOTE]
> **Unified Multilingual UI (EN / FR / ZH):** All components (`MacIslandDock.exe`, Dock, Desktop, Launcher, `MacFinder.exe`, `MacActivityMonitor.exe`, and `Win+R` Run Dialog) follow the language selected in Island Settings (**English**, **French**, **Simplified Chinese**) and refresh live on change.

---

## Benchmarks vs. Stock Windows 11 (Measured Live)

| Component | This Project | Stock Windows 11 | Difference |
|---|---|---|---|
| **Full Shell Stack** (`--shell` idle) | **186.1 MiB** Private WS / **471.6 MiB** Commit | **309.8 MiB** Private WS / **845.7 MiB** Commit | **-40% RAM, -44% Commit** |
| **File Explorer** (`Downloads`, 227 items) | **24.8 MiB** Private WS / **72.3 MiB** Commit / **0.0% CPU** (`MacFinder.exe`) | **133.6 MiB** Private WS / **230.1 MiB** Commit (`explorer.exe`) | **5.4x lighter (-81.5% RAM)** |
| **Task / Resource Monitor** (live) | **30.7 MiB** Private WS / **77.3 MiB** Commit / **0.3% CPU** (`MacActivityMonitor.exe`) | **79.9 MiB** Private WS / **141.7 MiB** Commit / **6.1% CPU** (`Taskmgr.exe`) | **-61.5% RAM, ~20x lower CPU** |

*(Measurements taken on Windows 11 x64 during live `--shell` session vs. default `explorer.exe` + `ShellHost` / `Taskmgr.exe`.)*

---

## What Is Original vs. Adapted from Upstream Projects

This repository cleanly separates **adapted upstream components** from **original code written specifically for this project**:

| Component | Origin | Author / Source | Notes |
|---|---|---|---|
| **Dynamic Island, Notch Panels & App Launcher Core** | **Adapted** (patched at build time) | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali) ([website](https://island.caliberda.com.br), v3.4.1, **GPL-3.0**) | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) patches upstream `mac-island-dock.wh.cpp` to strip Windhawk/Explorer hook dependencies, cap animation frame rate at 60 FPS, avoid idle tick morph animations, fix non-admin Launcher app launches without `explorer.exe`, filter manual PDFs out of Apps, add on-demand PC file search (`src/file_search.cpp`), add multilingual Windows Settings & admin tools search (EN/FR/ZH, 0% idle CPU), normalize 128px/48px premultiplied Launcher icons, route folder/location opens to `MacFinder.exe`, synchronize UI language changes live, and expose native Standalone Dock settings inside Island Settings. |
| **Taskbar Auto-Hide XAML Foundations** | **Upstream reference** | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | Credited in `mac-island-dock.wh.cpp` for Windhawk and the taskbar auto-hide XAML code included in upstream's source. |
| **Reversible Debloat List & `Win+R` Command Parsing** | **Inspired by / Adapted concepts** | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust) (**MIT / Apache-2.0**) | [`scripts/debloat.ps1`](scripts/debloat.ps1) adapts WinRust's telemetry/consumer-feature service and policy set with full JSON backup & `-Undo` rollback; `SplitCommandLikeWinRust` in [`src/run_dialog.cpp`](src/run_dialog.cpp) adapts WinRust's `Win+R` path/argument splitting logic. **No Rust code is included** — everything in this repo is C++23 and PowerShell. |
| **Finder Performance & Win32 File-Manager Techniques** | **Inspired by / Adapted concepts** | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (**MIT**) | Adapted concepts implemented cleanly in C++23: persistent sharded disk thumbnail cache + embedded JPEG/RAW EXIF/MPF fast-path (`src/finder/finder_thumbs.*`), WinRT `NeighboringFilesQuery` for Windows Photos / Media Player prev/next navigation (`src/finder/finder_neighbors.*`), unprivileged NTFS USN journal (`FSCTL_READ_UNPRIVILEGED_USN_JOURNAL`) whole-PC name index (`src/usn_index.*`), parallel `CopyFile2` / junction-safe `DeleteFileW` (`src/finder/finder_fastops.*`), reversible per-user default folder registration (`src/finder/finder_default_fm.*`), and address-bar commands / paste-as-file UX. **No Rust code is included.** |
| **`MacFinder.exe`** (`src/finder/*`) | **Original** | This repository | Native C++23 Direct2D dark Liquid Glass file manager: virtualized `LVS_OWNERDATA` ListView + async directory loading, **Dual Pane (`F3`)**, multi-tabs, breadcrumb & editable address bar (also runs commands like `wt`, `cmd`, `powershell`, `code .`), persistent disk thumbnail cache + embedded EXIF/RAW fast-path, WinRT prev/next media navigation, **Ctrl+Mouse Wheel** 6-level zoom, Quick Preview side pane (`Space`), unprivileged USN whole-PC search (`pc:` / `Ctrl+Shift+F` / `*`), parallel `CopyFile2` & permanent delete, Undo/Redo (`Ctrl+Z`/`Ctrl+Y`), Bulk Rename dialog (`F2` on multi-select), on-demand folder size, paste screenshot/text as file, reversible per-user default file manager toggle (`scripts/toggle_default_finder.ps1`), zero-overhead RAR/7-Zip/ZIP browsing & extraction via built-in Windows `bsdtar`/`libarchive` with a single `Compress ▸` submenu (`ZIP`, `7-Zip`, and `RAR` when WinRAR is installed), and dark Liquid Glass context menus (Paste shortcut, isolated Microsoft Defender scan, auto-detected Xiaomi Share, Set as desktop background). |
| **`MacActivityMonitor.exe`** (`src/monitor/*`) | **Original** | This repository | Native C++23 Direct2D dark Liquid Glass task & resource monitor: virtual `LVS_OWNERDATA` process table (CPU, private RAM, GPU, disk, threads; end task/tree/run as admin/open location), live 60s CPU (total + per-core), memory, and multi-GPU (DXGI + PDH) graphs, 1-click Startup apps toggle, and a fallback button to open stock `Taskmgr.exe`. |
| **Standalone Shell Host & Watchdog** (`src/shell_host.*`, `src/main.cpp`) | **Original** | This repository | Full `Winlogon\Shell` host: owns `Shell_TrayWnd` / tray IPC anchored on the true primary monitor (for full-screen multi-monitor detection), spawns startup entries & desktop wallpaper, manages global hotkeys (`Win`, `Win+E`, `Win+R`, `Ctrl+Shift+Esc`, `Alt+Tab`, etc.), includes `MacIslandLauncher.exe` + `install_uiaccess.ps1` for UIAccess startup, and runs an auto-restarting crash supervisor with automatic `explorer.exe` fallback after repeated crashes. |
| **Standalone macOS Dock** (`src/standalone_dock.*`) | **Original** | This repository | Floating macOS-style Glass Dock with drag-and-drop icon reordering & `Lock Dock` toggle, optional **macOS Squircle Icons** (`SHIL_JUMBO` 256×256 superellipse SDF), self-healing pins across auto-updating/wrapper apps, live UWP (`ApplicationFrameHost`) icons & display names via `AppsFolder`, 2-pass directory-scoped window grouping, File Explorer pinning routed to `MacFinder.exe`, per-monitor Dock icon size (different sizes for different screen resolutions) in Island Settings, and configurable built-in system shortcuts (Finder, Activity Monitor / custom Task Manager, and Recycle Bin with empty action). |
| **Native Desktop Icons** (`src/desktop_icons.*`) | **Original** | This repository | Borderless desktop icon host on the wallpaper using ComCtl32 v6 `SysListView32` with free macOS-style placement, optional `Aligner sur la grille` / `Réorganiser` layout actions, full OLE drag-and-drop (repositioning + external drops into Explorer/MacFinder/Dock/apps), async `.lnk` launches preserving shortcut working directories, and dark Liquid Glass context menus with Paste shortcut, isolated Microsoft Defender scan, auto-detected Xiaomi Share, and Set as desktop background. |
| **macOS Alt+Tab Switcher & Spotlight `Win+R`** (`src/alt_tab.*`, `src/run_dialog.*`) | **Original** | This repository | Dark Win11 Acrylic Liquid Glass `Alt+Tab` task switcher overlay and Spotlight-style `Win+R` run prompt with history/autocompletion. |
| **Liquid Glass Design System & Windhawk Shim** (`src/mac_ui_theme.h`, `src/mac_glass_menu.*`, `src/windhawk_*`) | **Original** | This repository | Shared Win11 Acrylic (`DWMWA_SYSTEMBACKDROP_TYPE`) + 32-bit premultiplied Direct2D `Liquid Glass` drawing helpers, custom dark Liquid Glass popup menus, vector traffic lights, dark header subclassing, and an in-process Windhawk API compatibility shim. |

---

## Quick Setup (Prebuilt Release — Recommended)

### 1. Download and Extract
1. Go to the [Releases](https://github.com/Petittux1/mac-island-dock-standalone/releases) page and download `MacIslandDock-Standalone-v2.8.0-win64.zip`.
2. Extract it to a permanent folder (for example `C:\Tools\MacIslandDock\`). You should have:
   - `MacIslandDock.exe`
   - `MacIslandLauncher.exe`
   - `MacFinder.exe`
   - `MacActivityMonitor.exe`
   - `scripts\toggle_shell.ps1`
   - `scripts\reload_shell.ps1`
   - `scripts\debloat.ps1`
   - `scripts\install_uiaccess.ps1`
   - `scripts\toggle_default_finder.ps1`

### 2. Try Safely in App Mode First (Keeps Stock Explorer)
You can launch it immediately without changing any registry keys:
```powershell
.\MacIslandDock.exe --hide-taskbar
```
Or configure auto-start alongside stock Windows (`explorer.exe` stays your shell):
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app
```

### 3. Switch to Full Shell Mode (Replaces `explorer.exe`)
Once you verified everything works nicely on your setup:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell
```
Then **sign out and sign back in** (or reboot). Windows will boot straight into `MacIslandDock.exe --shell` without launching `explorer.exe`.

### 4. Optional Reversible Windows Debloat
Based on WinRust's curated service/policy list, `debloat.ps1` saves a full JSON backup to `%ProgramData%\MacIslandDock\debloat-backup.json` before modifying anything:
```powershell
# Preview changes (read-only, safe without admin)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Apply debloat (run in an elevated Administrator PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply

# Restore every service and registry value back to exact original state (Admin PowerShell)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

### 5. Revert to Stock Windows / Emergency Recovery
- **Normal revert:**
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock
  ```
  Then sign out and sign back in (or reboot).
- **Emergency recovery** (if the shell ever fails to start):
  Press **`Ctrl + Shift + Esc`** -> open Windows Task Manager (`Taskmgr.exe`) -> **File -> Run new task** -> enter **`explorer.exe`** (or run `toggle_shell.ps1 -Mode stock`).
  In addition, `MacIslandDock.exe` includes an automatic watchdog: if the shell crashes 5 times within 60 seconds, it automatically launches `explorer.exe` and logs diagnostics to `%LOCALAPPDATA%\MacIslandDock\crash.log`.

---

## Keyboard Shortcuts

### Global Shell (`--shell` mode)
| Shortcut | Action |
|---|---|
| `Win` | Open Dynamic Island Launcher |
| `Win + E` | Open **MacFinder** (`MacFinder.exe`) |
| `Win + R` | Open macOS-style Run Dialog |
| `Win + D` | Toggle Desktop |
| `Win + I` | Open Windows Settings |
| `Win + Shift + S` | Open Snipping Tool |
| `Win + Space` | Switch input language |
| `Ctrl + Shift + Esc` | Open **MacActivityMonitor** (`MacActivityMonitor.exe`) |
| `Alt + Tab` / `Alt + Shift + Tab` | macOS-style Application Switcher (`Esc` cancels) |

### MacFinder (`MacFinder.exe`)
| Shortcut | Action |
|---|---|
| `Ctrl + Mouse Wheel` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | Zoom icons/rows/grid (6 steps within active Details or Grid view) |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | New tab / Close tab / Switch tab |
| `Ctrl + L` or `Alt + D` | Edit address bar path (or run `wt`, `cmd`, `powershell`, `code .` in current folder) |
| `Ctrl + F` / `Ctrl + Shift + F` | Focus search box / Whole-PC USN index search (`pc:` prefix or `*` recursive) |
| `F3` / `Tab` | Toggle Dual Pane split view / Switch active pane |
| `Ctrl + H` | Toggle hidden files |
| `Space` | Toggle Quick Preview side pane |
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | Rename (Bulk Rename on multi-select) / Recycle / Parallel permanent delete / New folder |
| `Ctrl + Z` / `Ctrl + Y` | Undo / Redo rename, bulk rename, move, copy, or create |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | Copy / Cut / Paste files, screenshot PNG, or text TXT / Select all |
| `Alt + Left` / `Alt + Right` / `Backspace` | Back / Forward / Up |

---

## Building from Source

### Prerequisites
1. **Windows 11 (x64)**
2. **Clang 20+ (MinGW-w64 `x86_64-w64-mingw32` target)** — by default `build.ps1` uses Windhawk's bundled compiler at `C:\Program Files\Windhawk\Compiler\bin\clang++.exe` (override with `-ClangPath` or `$env:CLANG_PATH`).
3. **Python 3.10+** (used to patch upstream core and embed `src/app.manifest`).
4. **Upstream `mac-island-dock.wh.cpp` (v3.4.1)** *(only required when building `MacIslandDock.exe` / `-Target shell` or `all`)*:
   - Either install **Mac Island & Dock** v3.4.1 via [Windhawk](https://windhawk.net) (present at `C:\ProgramData\Windhawk\ModsSource\mac-island-dock.wh.cpp`), **or**
   - Download `upstream-mac-island-dock-v3.4.1-source.zip` from the Releases page, extract `mac-island-dock.wh.cpp`, and set `$env:MAC_ISLAND_SRC` (or pass `-ModSource`).
   - `MacFinder.exe` and `MacActivityMonitor.exe` compile purely from this repository with **no** upstream mod file required!

### Build Commands
```powershell
# Build everything (MacIslandDock.exe, MacFinder.exe, MacActivityMonitor.exe)
.\build.ps1 -Target all

# Build only MacFinder or MacActivityMonitor
.\build.ps1 -Target finder
.\build.ps1 -Target monitor

# Hot-swap updated *_new.exe binaries and restart --shell cleanly
.\scripts\reload_shell.ps1
```
All outputs are written to `build\`.

---

## Credits & License

- **caliberda** ([GitHub](https://github.com/cesarkali) · [island.caliberda.com.br](https://island.caliberda.com.br)) — Creator of **Mac Island & Dock** (GPL-3.0), whose Dynamic Island UI and Launcher form the core of `MacIslandDock.exe`.
- **m417z** ([Windhawk](https://windhawk.net) · [GitHub](https://github.com/m417z)) — Creator of Windhawk and author of the taskbar auto-hide XAML logic credited in *Mac Island & Dock*.
- **Lemxy** ([WinRust](https://github.com/Lemxy/WinRust)) — Creator of **WinRust** (MIT / Apache-2.0), inspiration for the lightweight Windows shell replacement design, reversible debloat list, and `Win+R` command parser.
- **gelenmedya** ([rustyfiles](https://github.com/gelenmedya/rustyfiles)) — Creator of **rustyfiles** (MIT), inspiration for the adapted Win32 file-manager optimizations and UX techniques (persistent disk thumbnail cache, embedded JPEG/RAW EXIF/MPF previews, WinRT `NeighboringFilesQuery` media navigation, unprivileged NTFS USN journal index, parallel `CopyFile2` / `DeleteFileW`, reversible per-user default folder registration, address-bar commands, and paste-as-file).

This project is distributed under the **GNU General Public License v3.0 (GPL-3.0)** in compliance with upstream *Mac Island & Dock*. See [`LICENSE`](LICENSE) for the full license text.
