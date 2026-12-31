<div align="center">

# IslandShell

**A lightweight, native C++23 macOS-inspired desktop shell and dark Liquid Glass system suite for Windows 11 (x64).**
<sub>*Formerly Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=Downloads)](https://github.com/Petittux1/IslandShell/releases)
[![GitCode Mirror](https://img.shields.io/badge/China%20Mirror-GitCode-FF4D4F?style=flat-square)](https://gitcode.com/Petittux/IslandShell)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![RAM](https://img.shields.io/badge/WS--60%25_vs_Win11-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![VRAM](https://img.shields.io/badge/VRAM--38%25-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![Handles](https://img.shields.io/badge/Handles--70%25-30D158?style=flat-square)](#benchmarks-vs-stock-windows-11)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Français](README.fr.md)

<br>

<img src="docs/social_preview.png" alt="IslandShell desktop with Dynamic Island, MacFinder, MacActivityMonitor, MacTerminal, and macOS Dock" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/window_animations.gif" alt="GPU Window Animations — Dock open and Thanos Dust close" width="100%">
      <br><sub><b>GPU Window Animations — Open &amp; Thanos Dust</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/live_themes_hyperglass.gif" alt="Live Zen/Arc gradients and HyperGlass synced across Finder, Activity Monitor, and Terminal" width="100%">
      <br><sub><b>Live Gradients &amp; HyperGlass Sync</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/island_and_dock.gif" alt="Dynamic Island weather panel and macOS Dark Dock" width="100%">
      <br><sub><b>Dynamic Island &amp; macOS Dock (Light / Dark Icons)</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/finder_showcase.gif" alt="MacFinder Photos view, Floating Preview Wing, and Liquid Glass menus" width="100%">
      <br><sub><b>MacFinder — Preview Wing &amp; Liquid Glass Menus</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="52%">
      <img src="docs/demos/island_panels.gif" alt="Dynamic Island panels close-up — Pet, Calendar, Live CPU/RAM/VRAM/Network, and Controls" width="100%">
      <br><sub><b>Dynamic Island — Pet, Calendar &amp; Live System Panels</b></sub>
    </td>
    <td align="center" width="48%">
      <img src="docs/screenshots/finder_print.png" alt="MacFinder native Print Preview and Settings dialog" width="100%">
      <br><sub><b>MacFinder — Native Print Preview &amp; Settings</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="48%">
      <img src="docs/screenshots/updater.png" alt="MacUpdater — In-App Updates with GitHub and GitCode China Mirror" width="100%">
      <br><sub><b>MacUpdater — In-App Updates (GitHub &amp; GitCode China Mirror)</b></sub>
    </td>
    <td align="center" width="52%">
      <img src="docs/screenshots/snip_toolbar.jpg" alt="MacSnip recording toolbar with 30/50/60/120 FPS, system audio, and microphone toggle" width="100%">
      <br>
      <img src="docs/screenshots/snip_trimmer.jpg" alt="MacSnip built-in video trimmer with synchronized audio playback" width="100%">
      <br><sub><b>MacSnip — 30/50/60/120 FPS Recorder (System + Mic) &amp; Video Trimmer</b></sub>
    </td>
  </tr>
</table>

</div>

---

## Why This Exists

Run it safely alongside stock Windows (`--hide-taskbar`) or replace `explorer.exe` completely as your `Winlogon\Shell` (`--shell`) — **no Windhawk required at runtime**. You get a unified dark **Liquid Glass / HyperGlass** desktop shell, custom Finder, custom Activity Monitor, ConPTY Terminal, GPU window animations, and instant whole-PC search while using **60% less total RAM (Working Set), 59% less Commit memory, 38% less Dedicated VRAM, and 70% fewer kernel handles** than the stock Windows 11 shell stack — even with Dock HyperGlass, HyperMouse, dual-screen live Islands, Island Pet, Window Animations, and macOS Icons all enabled.

> **Unified UI Languages:** Switching the language inside **Island Settings** live-updates the Island, Dock, Desktop, Launcher, `MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip`, `MacUpdater`, Volume OSD, and `Win+R` dialog across **English**, **French**, and **Simplified Chinese**.

**Who is this for?** Anyone who wants a fast, open-source, native **C++23 / Win32 / Direct2D** Windows 11 customization suite and Explorer replacement — without Electron/WebView2 memory bloat, without keeping Windhawk running in the background, and with full rollback to stock `explorer.exe` at any time.

---

## Highlights

- **🏝️ Dynamic Island & Launcher (`v4.0.0` Core)**
  DirectComposition GPU rendering (`WS_EX_NOREDIRECTIONBITMAP`) for Island pills, placed banner, and all 56 panels up to **180 Hz** (zero Liquid Glass flash, open/close content snapshot, **debounced 5 s GPU VRAM trim** after closing panels). **Per-screen independent animation refresh rate** (`Screen / 144 / 120 / 90 / 60 / 30 FPS`), unified multi-threaded Direct2D GPU pipeline, 1 Hz tick coalescing & 5 s slow-probe throttling, **centered inline Chinese IME bar** in Launcher, **Universal Live Lyrics** (QQ Music Smartbox, NetEase Cloud Music & LRCLIB with Trad/Simp CJK & diacritic matching, 0 idle cost), **per-app volume mixer**, low-CPU **Island Pet** (dedicated lightweight window), weather, notifications, OBS/mic/virtual desktop controls, draggable system tray popover, Control Center with **multi-monitor brightness** (laptop + external DDC/CI displays), whole-PC file & **`MacTerminal` search**, **Run as Administrator** (`Ctrl+Shift+Enter` or shield button) in Launcher search for `MacTerminal`, `MacSnip`, and system tools, and **Windows Settings search** with star-to-favorite.

- **🚀 Standalone macOS Dock**
  Floating Liquid Glass or **HyperGlass real glass Dock** (non-blocking 0 ms async attach + 2-stage 45 s idle GPU/VRAM release — zero idle penalty vs Liquid Glass) with optional **macOS Icon Pack (Light & Dark Mode)** for Dock, Finder, and Desktop (including custom dark-mode icons & `%APPDATA%\MacIslandDock\icons\` overrides), **multi-window indicator dots** (up to 4 dots: white = open, blue = minimized), and a **zero-idle-cost Liquid Glass Hover Window Picker** (`DwmRegisterThumbnail`, localized *Minimized* badge, instant restore/close). Zero-latency reveal/hover, **fullscreen guard & Show-over-maximized** option, self-healing pins for auto-updating & UWP apps, **per-monitor icon sizes** for mixed-DPI setups, freely reorderable built-in system shortcuts (Finder, Activity Monitor, Terminal, Recycle Bin), and **Segoe Fluent Icons** in all Liquid Glass context menus.

- **✨ GPU Window Animations *(Optional, OFF by default)***
  18 Direct3D 11 + DirectComposition effects with **independent `100–800 ms` duration sliders** for Open, Minimize & Restore, and Close:
  - **Open (6):** Pop from Dock, Genie from Dock, Spring Scale, KDE Glide (3D), Sheet Drop (3D), Liquid Bloom *(with flash-free launch cloak timing)*
  - **Minimize / Restore (5):** Spring Scale, Dock Spring, 48-row macOS Genie, KDE Glide (3D), Origami Fold
  - **Close (7):** Disintegration, Thanos Dust, Glass Shatter, Retro TV Off, Spring Fade, Fire Burn, KDE Glide (3D)
  - **Alt+Tab Switch:** subtle 3D tilt-in transition
  - Uses an optional signed 15 KB `MacAnimHook.dll` (strictly **unloaded** when animations are off) and a persistent DXBC shader cache (`anim_shaders.bin`). Its D3D11 shader device is **isolated from Direct2D with 5 s VRAM trim + 45 s full GPU/thread auto-release** (zero idle threads/VRAM and zero icon interference).

- **📁 MacFinder (`MacFinder.exe`)**
  **100% Direct2D virtualized views** with native **60–240 Hz smooth scrolling** and **middle-click auto-scroll**. **Arke/Arc-inspired UI & built-in Settings page** featuring customizable **Zen/Arc multi-stop background gradients**, **custom accent color**, **Opaque / Acrylic / HyperGlass** backdrops (with live sliders, **1-click Windows Transparency diagnostic banner** when `EnableTransparency = 0` / Energy Saver / High Contrast blocks Acrylic & Island Liquid Glass, live `WM_SETTINGCHANGE`/`WM_POWERBROADCAST` refresh, and automatic **Windows 10 / Win11 21H2 Acrylic fallback** via `SetWindowCompositionAttribute` — never invoked on Win11 22H2+), optional **macOS folder/file/desktop icon pack**, **Context Menu toggles** (show/hide optional right-click items such as Xiaomi Share, OFF by default), **Updates card**, and **customizable Window Control Buttons** (macOS Liquid Glass orbs or borderless Windows vector glyphs with radial hover glow + any custom button order). Includes **Drive Context Actions** (both **This PC** and **Sidebar**: safe **Eject** for USB/external/SD/optical/ISO drives with automatic handle release, **Rename drive…** with UAC fallback, and native Windows **Format…** protected on the system drive), **Native Print Preview & Settings Dialog** (`Right-click → Print…` or `Ctrl+P`, live paper preview, driver `Preferences…`, page ranges, copies/collate, paper size, orientation, scale, margins, color/B&W, duplex; native GDI spooling for images, multi-photo jobs, high-res PDFs, and text/code plus Office/shell print verbs), **File Shelf**, **Visual Filter Panel**, **Saved Workspaces**, **Tab drag-to-split**, **Photos View** with progressive HD thumbnail upgrades, **Floating Preview Wing** (animated external side wing, auto-overlay when maximized, **full HyperGlass support**), **Quick Look (`Space`)** with **HyperGlass support** & **PDF page navigation**, **Bulk Rename**, **Undo/Redo**, **Calculate folder size**, **Cloud sync badges**, recursive subfolder search (`ext:`, `size:`, `date:`, `type:`), shared memory-mapped `v2` USN whole-PC search index, **color tags**, **right-click media converter**, **`New ▸` submenu** (folder, text, shortcut, etc.), **paste screenshot/text as file**, **Microsoft Defender scan**, **Dual Pane (`F3`)**, tabs, command address bar (`wt`, `cmd`, `code .`, `%appdata%`), auto-discovered Cloud Drives (OneDrive, Google Drive, WPS Cloud), **ZIP64/7-Zip/RAR archive engine** with single `Compress ▸` submenu, reliable OLE drag-and-drop & `Ctrl+V`, persistent *"Open with → Always use"* defaults, browser *"Show in folder"* highlight, and Fluent-icon Liquid Glass context menus.

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  **100% Direct2D virtualized process list** with 60–240 Hz smooth scrolling and **middle-click auto-scroll**, live 60 s CPU (total + per-core), memory, multi-GPU (DXGI + PDH), disk & network graphs, **Efficiency Mode (EcoQoS)**, **Quiet background** (throttles checked apps only while open), **CPU affinity** & hybrid P/E-core awareness, **Run new task**, 1-click Startup toggle, a fallback button for stock `Taskmgr.exe`, and **live-synced gradients, accent color, Opaque / Acrylic / HyperGlass backdrops, and custom Window Control Buttons** with MacFinder.

- **⌨️ MacTerminal (`MacTerminal.exe`)**
  Native ConPTY GPU terminal (PowerShell, PowerShell 7, CMD) with tabs, split panes, Opaque / Acrylic / HyperGlass backdrops, Launcher search, and menus in English, French and Chinese.

- **✂️ MacSnip (`MacSnip.exe`)**
  Native C++23 screenshot &amp; **30 / 50 / 60 / 120 FPS** GPU H.264 video recorder (WGC + NV12 + continuous WASAPI AAC system audio + **optional microphone toggle &amp; WASAPI input device picker** mixed live into AAC, **0 idle cost**). Supports **Region / Window / Fullscreen** modes, always-accessible crop confirm bar, Finder-synced Liquid Glass toolbar &amp; recording bar (`WDA_EXCLUDEFROMCAPTURE`), built-in **mini video trimmer** (filmstrip, dual handles, live preview, **synchronized WASAPI audio playback**, **Mute (`M`)**, **frame-accurate seek**, Replace / Save As), **`Win+Shift+S`**, **`Print Screen`**, Launcher search, and right-click **`Edit video…`** in MacFinder and Desktop.

- **🧰 IslandShell-Setup & MacUpdater (`IslandShell-Setup.exe` & `MacUpdater.exe`)**
  Unified native C++23 **Windows Acrylic** setup wizard and in-app updater sharing the same install engine (`0%` idle CPU/RAM/GPU cost). **`IslandShell-Setup.exe`** works both **offline** (inside the ZIP) and **online** (~560 KB standalone installer via GitHub or GitCode China mirror) with **Shell Mode *(Recommended)*** / **App Mode** selection, 1-click **Shell ↔ App switching**, Repair, Windows Transparency auto-fix, and Uninstall/Restore. **`MacUpdater.exe`** automatically **preserves your Shell or App mode** across updates, supports **Auto (GitHub → GitCode)**, **GitHub Releases**, and the **GitCode China Mirror** (anonymous, no VPN required), native `bcrypt` **SHA-256 verification**, and optional quiet daily check. Accessible from the **Dock right-click menu**, **Finder Settings → Updates**, and **Launcher search**.

- **🧩 Also included**
  **HyperGlass** real glass backdrop (WGC screenshot-visible exclusion & freeze-when-unfocused across Dock, MacFinder, MacActivityMonitor, MacTerminal), optional **HyperMouse** cursor motion blur (`1.8 MB`, `0.01%` idle CPU, `0.0 MB` VRAM, auto-pauses during drags & fullscreen), **Win+Arrows / Win+M** window snapping (`--shell`), config **Backup & Share**, reversible `scripts/debloat.ps1`, and `scripts/uninstall.ps1`.

- **🎛️ Hardware Audio Interface & Liquid Glass Volume OSD**
  Keyboard volume wheels and media keys work natively in `--shell` mode with a smooth non-linear Liquid Glass HUD. Optional direct USB audio interface DSP control (e.g., **LEWITT CONNECT 6** — Speakers / Headphone 1 / Headphone 2 / Loopback 1) shows **dB + %** in both the OSD and Island Control Center.

- **🖥️ Desktop Icons, Alt+Tab & Spotlight `Win+R`**
  Free macOS-style desktop icon placement + snap/rearrange, optional **macOS desktop icons**, **Fluent Icons** in Desktop context menus, OLE drag-and-drop, automatic Windows wallpaper sync across multi-monitor resolutions, Acrylic `Alt+Tab` switcher, and Spotlight-style `Win+R`.

---

## Benchmarks vs. Stock Windows 11

Measured live and simultaneously on **Windows 11 x64 (`v4.1.1`, 24T Ryzen AI 9 HX 370, 31.1 GB RAM, Radeon 890M 2880×1800 @120Hz + RTX 5060 2560×1440 @180Hz)** with **all features enabled** (Dock **HyperGlass**, HyperMouse, Window Animations, dual 120/180 Hz live Islands + Island Pet + macOS Icons):

| Metric | IslandShell `v4.1.1` *(shell + watchdog + HyperMouse)* | Windows 11 Stock\** *(standby)* | Difference |
|---|---:|---:|---|
| **Total Working Set (`WS`)** | **245.6 MB** *(251.0 MB Liquid Glass)* | 618.3 MB *(696.1 MB incl. `ShellHost`)* | **−60% (−373 MB)** |
| **Commit Memory** | **208.5 MB** *(211.4 MB Liquid Glass)* | 506.3 MB *(563.0 MB incl. `ShellHost`)* | **−59% (−298 MB)** |
| **Private RAM (`PrivWS`)** | **107.5 MB** *(107.0 MB Liquid Glass)* | 139.2 MB | **−23% (−32 MB)** |
| **Dedicated VRAM** | **72.1 MB** *(HyperGlass idle; 99.6 MB Liquid Glass\*\*)* | 116.0 MB *(126.4 MB incl. `ShellHost`)* | **−38% (−44 MB)** |
| **Shared VRAM** | **7.3 MB** | 1.1 – 2.7 MB | +4.6 – 6.2 MB |
| **Threads** | **67** *(66 Liquid Glass)* | 158 *(176 incl. `ShellHost`)* | **−58% (−91 threads)** |
| **Kernel Handles** | **1,891** | 6,228 *(7,045 incl. `ShellHost`)* | **−70% (−4,337 handles)** |
| **GDI Objects** | **130** | 236 | **−45% (−106 objects)** |
| **Idle CPU (24T)** | **0.67–0.85%** shell · **0.00%** watchdog · **0.01–0.04%** HyperMouse | 0.00% *(static taskbar)* | +0.67–0.85% *(live 120/180 Hz widgets + pet)* |
| **HyperMouse Helper** | **1.8 MB** PrivWS · **0.0 MB VRAM** · **1 thread** | — | Zero idle overhead |
| **Whole-PC Search Index** (`v2` mmap) | **76.8 MiB** disk · shared across Dock & Finder | `SearchIndexer` service | Instant local search |
| **MacFinder** (`Downloads`, 257 items, settled) | **42.0 MB** PrivWS · **92.6 MB** WS · **0.00% CPU** · **32.6 MB** VRAM | 192.3 MB WS (`explorer.exe`) | **−52% WS, 0% idle CPU** |
| **MacActivityMonitor** (live graphs) | **44.1 MB** PrivWS · **96.4 MB** WS · **0.08% CPU** · **32.4 MB** VRAM | ~80 MB · ~6% CPU (`Taskmgr.exe`) | **~75× lower idle CPU** |
| **MacTerminal** (ConPTY + PowerShell) | **21.4 MB** PrivWS · **61.9 MB** WS · **0.05% CPU** · **15.4 MB** VRAM | — | Ultra-lightweight native GPU terminal |

<sub>\*Simultaneous Windows 11 Stock total = `explorer.exe` + `StartMenuExperienceHost` + `SearchHost` + `ShellExperienceHost` measured in standby (excludes `ShellHost`, `TextInputHost`, `SearchIndexer`, and `dwm.exe`). \*\*2-stage HyperGlass release (surfaces immediately on hide + D3D11 device after 45 s hidden) and debounced 5 s `IDXGIDevice3::Trim()` cut idle VRAM by **−79%** vs pre-optimization (`346.6 MB` → `72.1 MB`); the 99.6 MB Liquid Glass reading was taken right after opening/closing Settings.</sub>

---

## Quick Start

### Option 1 — 1-Click Installer (`IslandShell-Setup.exe`, Recommended — No Terminal Needed)
1. Download the standalone **`IslandShell-Setup.exe`** *(~560 KB online installer)* from [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) — or from the [**GitCode China Mirror**](https://gitcode.com/Petittux/IslandShell/tree/releases) *(fast access in China without VPN)* — **or** extract `IslandShell-v*-win64.zip` and double-click `IslandShell-Setup.exe` for offline install.
2. Pick **Shell Mode *(Recommended)*** *(replaces `explorer.exe` for lowest RAM/VRAM)* or **App Mode** *(runs alongside Explorer with hidden taskbar)*.
3. Optionally enable **Set MacFinder as default folder opener** and the **Windows Transparency Effects** auto-fix *(shown automatically when disabled)*. In online mode, select **Auto**, **GitHub**, or **GitCode (CN)**.
4. Click **Install IslandShell**. It unblocks files, creates a trusted local certificate, signs & installs **all 10 binaries** + macOS icons to `$env:ProgramFiles\MacIslandDock\`, and configures your selected mode.
5. **Sign out and sign back in** *(or reboot)* when prompted so `explorer.exe` is cleanly replaced.

> **Maintenance built right into `IslandShell-Setup.exe`:** re-run it anytime to **switch between Shell ↔ App mode in 1 click**, **Reinstall / Repair**, or **Uninstall & restore stock Windows**.

### Option 2 — Portable / Try Safely in 10 Seconds *(keeps `explorer.exe`)*
Download `IslandShell-v*-win64.zip` from [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) or [**GitCode**](https://gitcode.com/Petittux/IslandShell/tree/releases), **Right-click → Extract All** into a permanent folder (e.g., `C:\Tools\IslandShell\`), and double-click **`MacIslandDock.exe`** *(or run `.\MacIslandDock.exe --hide-taskbar` to hide the Windows taskbar)*.

**Included in the Release ZIP:**
- **`IslandShell-Setup.exe`** *(native Acrylic installer wizard — Shell Mode recommended or App Mode, offline & online)*
- **`Install-IslandShell.cmd`** & **`Restore-Windows.cmd`** *(classic CLI 1-click install / emergency revert)*
- **`CHANGELOG.md`** *(full history clearly separating **Petittux** additions from **caliberda**'s original foundation)*
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`, `MacTerminal.exe`, `MacSnip.exe`, `MacUpdater.exe`
- `icons\macos\` *(optional macOS Light & Dark icon pack)*
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`, `uninstall.ps1`)

> **Transparency Tip:** If Acrylic or Dynamic Island Liquid Glass looks flat opaque gray on Windows 11, Windows Transparency Effects (`EnableTransparency`) or Energy Saver is turned off (common when *"Adjust for best performance"* is selected). Open **MacFinder → Settings → Glass & Backdrop** and click **Enable now** (1 click, live apply), or toggle *Windows Settings → Personalization → Colors → Transparency effects*.

> **Good to know on first boot in `--shell` mode:**
> - **`Ctrl + Shift + Esc`** opens **MacActivityMonitor** (while `Ctrl + Alt + Del` intentionally keeps stock Windows Task Manager for emergency recovery).
> - Desktop icons start in a fresh layout the first time you switch to `--shell` mode — right-click the Desktop → **Rearrange** or drag them freely; positions are saved automatically.

### Updating IslandShell
- **In-App 1-Click Update (`v4.3.0+`, Recommended):** Open **Check for Updates** from the **Dock right-click menu**, **Finder Settings → Updates**, or **Launcher search**. Choose **Auto**, **GitHub**, or **GitCode (China / no VPN)** and click **Update Now** — `MacUpdater.exe` downloads the archive, verifies SHA-256, and updates cleanly while **preserving your Shell or App mode**, settings, and pins.
- **Manual Update (from `< v4.3.0`):** Download the latest `.zip` or standalone **`IslandShell-Setup.exe`** from [GitHub Releases](https://github.com/Petittux1/IslandShell/releases) or [GitCode](https://gitcode.com/Petittux/IslandShell/tree/releases) and run **Reinstall / Repair** (or `Install-IslandShell.cmd`).

### Revert to Stock Windows / Emergency Recovery
- **Normal revert:** Run **`IslandShell-Setup.exe` → Uninstall** (or double-click **`Restore-Windows.cmd`**) and sign out/back in.
- **Emergency recovery:** Press **`Ctrl + Shift + Esc`** → **File → Run new task** → run **`explorer.exe`**. An automatic watchdog also restarts `explorer.exe` after 5 crashes within 60 seconds and writes diagnostics to `%LOCALAPPDATA%\MacIslandDock\crash.log`.
- **Quit from the Dock menu** in `--shell` mode starts Explorer again for the current session.
- **Uninstall completely** (programs, settings, certificate, startup entry, default folder handler): preview with `.\scripts\uninstall.ps1 -DryRun`, then run `.\scripts\uninstall.ps1` in an Administrator PowerShell and type `UNINSTALL`.

<details>
<summary><b>⚙️ Optional PowerShell Commands (Auto-start, Debloat, CLI Install)</b></summary>

<br>

```powershell
# Auto-start alongside stock Windows (app mode, keeps explorer.exe)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app

# Manual Full Shell install, interactive like Install-IslandShell.cmd (Administrator PowerShell)
# Prompts to reboot at the end (REBOOT IS REQUIRED so explorer.exe is cleanly replaced)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Interactive

# Silent install: never prompts or reboots; skips the optional debloat step
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -NoReboot -SkipUnbloat

# Install and apply / restore the reversible Windows debloat in one go (explicit opt-in, never silent)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Unbloat
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -RestoreUnbloat

# Alternative Full Shell mode without UIAccess (sign out and back in after)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell

# Manual revert to stock Windows (same as Restore-Windows.cmd)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock

# Launch immediately without signing out (non-Admin PowerShell; sign out/reboot still recommended)
Start-Process "$env:ProgramFiles\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'

# Register or restore MacFinder as the default folder handler (per-user)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode register
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode unregister

# Current debloat state (read-only)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Status

# Preview reversible Windows debloat (read-only, no admin required)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Apply / Roll back (Administrator PowerShell; saves full backup JSON first)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

</details>

---

## Settings, Built-in Presets, Backup & Sharing

- **Built-in Presets** (*Island Settings → General → Built-in presets*): switch between **Performance** *(lightweight Liquid Glass pill, Acrylic suite, FX OFF)* and **Creator Profile Petittux** *(Antoine's full HyperGlass + Zen gradient + macOS Dark Icon Pack + GPU window FX + HyperMouse + Flame Pet setup)*. Current settings are automatically backed up before applying either preset.
- **Backup & Share**: *Export* / *Import* keep the Island's own backup. **Share** saves Island + Dock settings, theme and pinned apps to one file you can give to someone else; screens, icon/sound/wallpaper files, personal paths and pins with arguments are left out. *Import* accepts either file; before importing a shared one, the current settings are saved to `%LOCALAPPDATA%\MacIslandDock\before-import-<date>.txt`. **Reset Dock settings** resets every Dock option and nothing else.
- **Full History & Credits:** see [CHANGELOG.md](CHANGELOG.md) *(clearly separating **Petittux** additions from **caliberda**'s original `Mac Island & Dock` foundation)*.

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
| `Win + Arrows` / `Win + M` | Snap active window / Minimize all windows |
| `Win + I` | Open Windows Settings |
| `Win + Shift + S` / `Print Screen` | Open **MacSnip** (Screenshot &amp; 30/50/60/120 FPS Video Recorder) |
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
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | Rename file or drive (Bulk Rename on multi-select) / Recycle / Permanent delete / New folder |
| `Ctrl + P` | Native Print Preview & Settings Dialog (images, multi-photo, PDF, text/code, Office) |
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
4. **Upstream `mac-island-dock.wh.cpp` (v4.0.0)** *(only needed for `-Target shell` or `all`)* — install via [Windhawk](https://windhawk.net) and set `$env:MAC_ISLAND_SRC` if installed in a custom path. `MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip`, and `MacUpdater` compile standalone with zero upstream files.

```powershell
# Build everything (shell, launcher, MacAnimHook.dll, finder, monitor, terminal, snip, updater)
.\build.ps1 -Target all

# Build UIAccess shell + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Build only MacFinder, MacActivityMonitor, MacTerminal, MacSnip, or MacUpdater
.\build.ps1 -Target finder
.\build.ps1 -Target monitor
.\build.ps1 -Target terminal
.\build.ps1 -Target snip
.\build.ps1 -Target updater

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
| **Finder & Glass Techniques** | Inspired / Adapted concepts | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Disk thumbnail cache, EXIF/RAW fast-path, WinRT `NeighboringFilesQuery`, unprivileged NTFS USN index, parallel `CopyFile2`/`DeleteFileW`, reversible default folder toggle, command/paste-as-file UX, plus HyperGlass/HyperMouse/Shelf/Terminal concepts — implemented natively in C++23. |
| **Finder UI & Photos View Design** | Design inspiration | **Koimsurai** — [Arke](https://github.com/Koimsurai/Arke) | Visual inspiration for MacFinder's modernized interior layout, Photos View, and context menu icons. |
| **WhiteSur Icon Theme** | Bundled optional asset | **vinceliuice** — [WhiteSur-icon-theme](https://github.com/vinceliuice/WhiteSur-icon-theme) (GPL-3.0) | Selected `places`, `devices`, `mimetypes`, and `apps` icons rasterized to 256×256 PNG under `assets/icons/macos/`. See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). |
| **mac-icons** | Bundled optional asset | **sameerasw** — [mac-icons](https://github.com/sameerasw/mac-icons) (CC0) | Modern macOS folder icons normalized to 256×256 PNG under `assets/icons/macos/`. |
| **`MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip`, `MacUpdater`, Dock, Shell Host, Desktop Icons, Window Animator, `MacAnimHook.dll`, HyperGlass, HyperMouse, Audio DSP, Volume OSD, Alt+Tab, Liquid Glass Theme** | **Original** | This repository | Written from scratch in C++23 + Win32 / Direct2D / D3D11 / DirectComposition / ConPTY. |

</details>

---

## License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)** in compliance with upstream *Mac Island & Dock*. See [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for details.
