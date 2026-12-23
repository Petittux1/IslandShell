<div align="center">

# IslandShell

**专为 Windows 11 (x64) 打造的轻量级原生 C++23 仿 macOS 桌面 Shell 与暗色液态玻璃系统套件。**
<sub>*原名 Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=%E7%89%88%E6%9C%AC)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=%E4%B8%8B%E8%BD%BD%E9%87%8F)](https://github.com/Petittux1/IslandShell/releases)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![Idle CPU](https://img.shields.io/badge/Idle%20CPU-0.000%25-30D158?style=flat-square)](#与原生-windows-11-的实测对比)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

[English](README.md) · **简体中文** · [Français](README.fr.md)

<br>

<img src="docs/screenshots/desktop_overview.jpg" alt="IslandShell 桌面总览：灵动岛、MacFinder、MacActivityMonitor 与 macOS 程序坞" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="58%">
      <img src="docs/screenshots/island_weather.jpg" alt="灵动岛天气面板" width="100%">
      <br><sub><b>灵动岛 — 天气详情与实时状态</b></sub>
    </td>
    <td align="center" width="42%">
      <img src="docs/screenshots/island_tray.png" alt="灵动岛系统托盘浮窗" width="100%">
      <br><sub><b>系统托盘浮窗 — 拖拽排序与固定</b></sub>
    </td>
  </tr>
</table>

</div>

---

## 项目简介

既可与原生 Windows 共存运行（`--hide-taskbar`），也可完全替代 `explorer.exe` 作为 `Winlogon\Shell`（`--shell`），**运行时无需依赖 Windhawk**。在提供统一暗色**液态玻璃（Liquid Glass）**桌面、定制访达、活动监视器、GPU 窗口动画与全盘秒搜的同时，**内存与句柄占用仅为原生 Windows 11 外壳的约 1/3**。

> **全局多语言实时联动：** 在**灵动岛设置**中切换语言（**简体中文 / English / Français**），灵动岛、程序坞、桌面、启动台、`MacFinder`、`MacActivityMonitor`、音量 HUD 与 `Win+R` 运行框将全部实时同步更新。

**适合谁？** 希望在 Windows 11 上获得仿 macOS 桌面美化、液态玻璃灵动岛、程序坞与更轻量的 `explorer.exe` 资源管理器替代方案的用户——纯原生 **C++23 / Win32 / Direct2D** 实现，拒绝 Electron/WebView2 臃肿占用，运行时无需 Windhawk，随时一键回退原生桌面。

---

## 核心亮点

- **🏝️ 灵动岛与启动台**
  实时媒体、天气、通知、可拖拽系统托盘浮窗、支持**双屏/多屏亮度调节**（笔记本内屏 + DDC/CI 外接显示器）的控制中心、全盘文件搜索，以及支持**加星标收藏**的 Windows 系统设置检索。

- **🚀 独立 macOS 程序坞（Dock）**
  悬浮液态玻璃程序坞，支持可选 **macOS 超椭圆圆角图标**（`SHIL_JUMBO` 256×256）、自动修复更新/UWP 应用图标、**多分辨率屏幕独立图标尺寸**，以及可在灵动岛设置中开关并**自由拖拽排序**的系统图标（访达、活动监视器、回收站）。

- **✨ GPU 窗口动画 *（可选，默认关闭）***
  基于 Direct3D 11 + DirectComposition 的 18 种丝滑动画，并为**打开 / 最小化与还原 / 关闭**提供**各自独立的 `100–800 ms` 时长滑块**：
  - **打开 (6)：** 从程序坞弹出、神灯弹出、弹簧缩放、KDE 3D 滑入、macOS 折叠展开、液态光晕
  - **最小化 / 还原 (5)：** 弹簧缩放、程序坞弹射、48 行高精度 macOS 神灯、KDE 3D 滑出、3D 折纸收起
  - **关闭 (7)：** 粒子消融、灰飞烟灭、玻璃碎裂、复古关机、弹簧淡出、火焰焚毁、KDE 3D 滑出
  - **Alt+Tab 切换：** 轻量 3D 倾斜过渡
  - 搭配可选签名的 15 KB `MacAnimHook.dll`（关闭时**完全不加载**，空闲 `0.000%` CPU）以及持久化 DXBC 着色器缓存（`anim_shaders.bin`）。

- **📁 MacFinder（`MacFinder.exe`）**
  原生 Direct2D 暗色液态玻璃文件管理器：支持**双栏分屏（`F3`）**、多标签页、面包屑与命令地址栏（可直达 `wt`、`cmd`、`code .`、`%appdata%`）、**自动识别可浏览云盘**（OneDrive、Google Drive、WPS 云盘）、**跨进程共享内存映射 `v2` USN 全盘索引**、分片磁盘缩略图缓存 + EXIF/RAW 快速预览、`Ctrl+滚轮` 6 档缩放（列表/网格视图均独立生效）、快速预览侧栏（`Space`）、免性能损耗浏览/解压 ZIP·7-Zip·RAR 与统一 `压缩为 ▸` 子菜单、**「打开方式 → 始终使用此应用」**持久化默认关联、浏览器「在文件夹中显示」自动高亮定位，以及液态玻璃右键菜单（粘贴快捷方式、Defender 扫描、小米互传、设为壁纸）。

- **📊 MacActivityMonitor（`MacActivityMonitor.exe`）**
  原生 Direct2D 暗色液态玻璃任务管理器：虚拟化进程表、实时 60 秒 CPU（总体 + 分核）/ 内存 / 双显卡（DXGI + PDH）/ 磁盘与网络曲线、一键管理开机启动项，并保留一键打开原生 `Taskmgr.exe` 的入口。

- **🎛️ 专业声卡硬件控制与液态玻璃音量 HUD**
  在 `--shell` 模式下原生支持键盘音量滚轮与媒体键，配有平滑非线性曲线的液态玻璃音量弹窗；可选直接映射 USB 声卡 DSP 硬件推子（如 **LEWITT CONNECT 6** — 音箱 / 耳机 1 / 耳机 2 / 内录 1），并在 HUD 与控制中心同时显示 **dB 与百分比**。

- **🖥️ 桌面图标、Alt+Tab 与 Spotlight `Win+R`**
  仿 macOS 桌面图标自由摆放与一键对齐/整理、完整 OLE 拖拽、多分辨率壁纸自动同步、亚克力 `Alt+Tab` 切换器与 Spotlight 风格 `Win+R` 运行框。

---

## 与原生 Windows 11 的实测对比

在 **Windows 11 x64（24 逻辑处理器）** `--shell` 模式下的实时测量结果：

| 指标 | 本项目 | 原生 / 剩余 Win11 UI\* | 对比 |
|---|---:|---:|---|
| **外壳工作集内存**（`MacIslandDock` + 守护进程） | **204.8 MB** | 536.5 MB *（另加 `explorer.exe`）* | **轻 2.6 倍** *（较完整原生约 3–4 倍）* |
| **外壳私有提交内存**（`MacIslandDock` + 守护进程） | **215.0 MB** | 359.3 MB *（另加 `explorer.exe`）* | **低 40%** *（较完整原生低约 3 倍）* |
| **真实空闲 CPU** | **0.000%** | 0.000–0.013% | **零空闲开销** |
| **线程数 / 内核句柄** | **72 / 1,520** | 119 / 4,845 *（另加 `explorer.exe`）* | **句柄少 3.2 倍** |
| **全盘搜索索引**（`1,200,316` 文件，`v2` 内存映射） | 磁盘 **75.68 MB** · 加载 **0.19 ms** · 私有增量 **+0.15 MB** | `SearchIndexer` 常驻服务 | **Dock 与 Finder 共享，15–51 ms 检索** |
| **MacFinder**（`Downloads` 227 项） | **24.8 MiB** 私有 WS · **0.0% CPU** | 133.6 MiB（`explorer.exe`） | **轻 5.4 倍** |
| **MacActivityMonitor**（实时图表） | **30.7 MiB** 私有 WS · **~0.3% CPU** | 79.9 MiB · 6.1% CPU（`Taskmgr.exe`） | **省 61.5% 内存，CPU 低约 20 倍** |

<sub>\*`--shell` 会话下剩余的 Win11 UI 宿主（`SearchHost`、`StartMenuExperienceHost`、`ShellHost`×2、`TextInputHost`）。完整原生 Windows 还需叠加 `explorer.exe`（约 150–300 MB、2,000–3,000 句柄）与 `Widgets`/WebView2（约 100–300 MB）。</sub>

---

## 快速上手

### 1. 下载与解压
前往 [**Releases**](https://github.com/Petittux1/IslandShell/releases) 下载最新的 `IslandShell-v*-win64.zip`，解压至固定目录（例如 `C:\Tools\IslandShell\`）。压缩包内包含：
- `MacIslandDock.exe`、`MacIslandDock_uiaccess.exe`、`MacIslandLauncher.exe`、`MacAnimHook.dll`
- `MacFinder.exe`、`MacActivityMonitor.exe`
- `scripts\`（`install_uiaccess.ps1`、`toggle_shell.ps1`、`reload_shell.ps1`、`toggle_default_finder.ps1`、`debloat.ps1`）

### 2. 安全体验：应用模式（保留 `explorer.exe`）
```powershell
.\MacIslandDock.exe --hide-taskbar
```
或设置随系统自启（不替换桌面外壳）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app
```

### 3. 切换为完整 Shell 模式（替换 `explorer.exe`）
**推荐（UIAccess — 本地自签名证书，支持完整窗口动画挂钩与高权限窗口交互）：**
```powershell
# 1. 在管理员 PowerShell 中运行
.\scripts\install_uiaccess.ps1 -SkipBuild

# 2. 在普通（非管理员）PowerShell 中启动
Start-Process "C:\Program Files\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'
```
*（也可以不使用 UIAccess，直接运行 `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell`，然后注销并重新登录。）*

### 4. 可选：可逆系统精简与默认文件管理器
```powershell
# 预览精简项（只读，无需管理员）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# 应用 / 一键还原（管理员 PowerShell；修改前自动备份完整 JSON）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo

# 将 MacFinder 设为或取消默认文件夹打开程序（当前用户级，完全可逆）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1
```

### 5. 恢复原生 Windows / 紧急救援
- **常规恢复：** 运行 `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock`，然后注销并重新登录。
- **紧急救援：** 按 **`Ctrl + Shift + Esc`** → **文件 → 运行新任务** → 输入 **`explorer.exe`**。此外程序内置看门狗：若 60 秒内连续崩溃 5 次，将自动拉起 `explorer.exe` 并把日志写入 `%LOCALAPPDATA%\MacIslandDock\crash.log`。

---

<details>
<summary><b>⌨️ 快捷键一览</b></summary>

<br>

#### 全局 Shell（`--shell` 模式）
| 快捷键 | 功能 |
|---|---|
| `Win` | 打开灵动岛启动台 |
| `Win + E` | 打开 **MacFinder** |
| `Win + R` | 打开 Spotlight 风格运行框 |
| `Win + D` | 显示 / 隐藏桌面 |
| `Win + I` | 打开 Windows 设置 |
| `Win + Shift + S` | 截图工具 |
| `Win + Space` | 切换输入法 |
| `Ctrl + Shift + Esc` | 打开 **MacActivityMonitor** |
| `Alt + Tab` / `Alt + Shift + Tab` | 液态玻璃应用切换器（`Esc` 取消） |

#### MacFinder（`MacFinder.exe`）
| 快捷键 | 功能 |
|---|---|
| `Ctrl + 滚轮` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | 6 档独立缩放（列表 / 网格各自记忆） |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | 新建 / 关闭 / 切换标签页 |
| `Ctrl + L` 或 `Alt + D` | 编辑地址栏或执行命令（`wt`、`cmd`、`powershell`、`code .`、`%appdata%`） |
| `Ctrl + F` / `Ctrl + Shift + F` | 聚焦搜索 / 全盘 USN 索引搜索（`pc:` 或 `*`） |
| `F3` / `Tab` | 开关双栏分屏 / 切换当前分栏 |
| `Ctrl + H` / `Space` | 显示隐藏文件 / 开关快速预览侧栏 |
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | 重命名（多选批量重命名）/ 回收站 / 永久删除 / 新建文件夹 |
| `Ctrl + Z` / `Ctrl + Y` | 撤销 / 重做文件操作 |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | 复制 / 剪切 / 粘贴文件、PNG 截图或文本 / 全选 |
| `Alt + Left` / `Alt + Right` / `Backspace` | 后退 / 前进 / 返回上级 |

</details>

<details>
<summary><b>🛠️ 从源码构建</b></summary>

<br>

#### 环境要求
1. **Windows 11 (x64)**
2. **Clang 20+（`x86_64-w64-mingw32`）** — 默认使用 Windhawk 自带的 `C:\Program Files\Windhawk\Compiler\bin\clang++.exe`（可通过 `-ClangPath` 或 `$env:CLANG_PATH` 覆盖）。
3. **Python 3.10+** — 用于补丁上游源码及嵌入 `src/app.manifest`。
4. **上游 `mac-island-dock.wh.cpp` (v3.4.1)** *（仅构建 `-Target shell` 或 `all` 时需要）* — 可通过 [Windhawk](https://windhawk.net) 安装，或从 Releases 下载 `upstream-mac-island-dock-v3.4.1-source.zip` 并设置 `$env:MAC_ISLAND_SRC`。`MacFinder` 与 `MacActivityMonitor` 无需上游文件即可独立编译。

```powershell
# 构建全部组件（shell、launcher、MacAnimHook.dll、finder、monitor）
.\build.ps1 -Target all

# 构建 UIAccess 外壳 + 启动器 + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# 单独构建 MacFinder 或 MacActivityMonitor
.\build.ps1 -Target finder
.\build.ps1 -Target monitor

# 将签名后的 UIAccess 版本部署到 C:\Program Files\MacIslandDock\
.\scripts\install_uiaccess.ps1 -SkipBuild

# 非 UIAccess 模式下热替换 *_new.exe
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 致谢与开源协议</b></summary>

<br>

| 组件 | 来源 | 作者 / 项目 | 说明 |
|---|---|---|---|
| **灵动岛与启动台核心** | 基于上游补丁适配 | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali)（[官网](https://island.caliberda.com.br)，v3.4.1，GPL-3.0） | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) 剥离 Windhawk/Explorer 钩子，限制 60 FPS，新增全盘文件与 Windows 设置收藏检索、EN/FR/ZH 实时联动以及独立 Dock 与动画设置页。 |
| **任务栏自动隐藏 XAML** | 上游参考 | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | 上游 `mac-island-dock.wh.cpp` 鸣谢部分。 |
| **系统精简清单与 `Win+R` 解析** | 概念启发 / 适配 | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust)（MIT / Apache-2.0） | [`scripts/debloat.ps1`](scripts/debloat.ps1) 与 [`src/run_dialog.cpp`](src/run_dialog.cpp) 中的 `SplitCommandLikeWinRust`（仓库内不含任何 Rust 代码）。 |
| **Finder 性能与系统技术** | 概念启发 / 适配 | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles)（MIT） | 磁盘缩略图缓存、EXIF/RAW 快速预览、WinRT `NeighboringFilesQuery`、非提权 NTFS USN 索引、并行 `CopyFile2`/`DeleteFileW`、可逆默认文件管理器注册以及地址栏命令/粘贴成文件（均以 C++23 原生实现）。 |
| **`MacFinder`、`MacActivityMonitor`、独立 Dock、Shell 宿主、桌面图标、窗口动画引擎、`MacAnimHook.dll`、声卡 DSP 控制、音量 HUD、Alt+Tab 与液态玻璃主题** | **原创** | 本仓库 | 完全采用 C++23 + Win32 / Direct2D / D3D11 / DirectComposition 编写。 |

</details>

---

## 开源协议

遵循上游 *Mac Island & Dock* 协议，本项目以 **GNU General Public License v3.0 (GPL-3.0)** 发布，详见 [`LICENSE`](LICENSE)。
