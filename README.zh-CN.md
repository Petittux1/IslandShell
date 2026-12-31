<div align="center">

# IslandShell

**专为 Windows 11 (x64) 打造的轻量级原生 C++23 仿 macOS 桌面 Shell 与暗色液态玻璃系统套件。**
<sub>*原名 Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=%E7%89%88%E6%9C%AC)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=%E4%B8%8B%E8%BD%BD%E9%87%8F)](https://github.com/Petittux1/IslandShell/releases)
[![GitCode Mirror](https://img.shields.io/badge/%E5%9B%BD%E5%86%85%E9%95%9C%E5%83%8F-GitCode-FF4D4F?style=flat-square)](https://gitcode.com/Petittux/IslandShell)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![RAM](https://img.shields.io/badge/WS--60%25_vs_Win11-30D158?style=flat-square)](#与原生-windows-11-的实测对比)
[![VRAM](https://img.shields.io/badge/VRAM--38%25-30D158?style=flat-square)](#与原生-windows-11-的实测对比)
[![Handles](https://img.shields.io/badge/Handles--70%25-30D158?style=flat-square)](#与原生-windows-11-的实测对比)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

[English](README.md) · **简体中文** · [Français](README.fr.md)

<br>

<img src="docs/social_preview_zh.png" alt="IslandShell 桌面总览：灵动岛、MacFinder、MacActivityMonitor、MacTerminal 与 macOS 程序坞" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/window_animations.gif" alt="GPU 窗口动画 — 程序坞弹出与响指消散" width="100%">
      <br><sub><b>GPU 窗口动画 — 弹出与响指消散</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/live_themes_hyperglass.gif" alt="实时背景渐变与 HyperGlass 同步联动访达、监视器与终端" width="100%">
      <br><sub><b>实时渐变与 HyperGlass 多应用同步</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/island_and_dock.gif" alt="灵动岛天气面板与 macOS 暗色图标程序坞" width="100%">
      <br><sub><b>灵动岛与 macOS 程序坞（浅色/深色图标）</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/finder_showcase.gif" alt="MacFinder 照片视图、悬浮预览翼与液态玻璃菜单" width="100%">
      <br><sub><b>MacFinder — 悬浮预览翼与液态玻璃菜单</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="52%">
      <img src="docs/demos/island_panels.gif" alt="灵动岛面板特写：桌宠、日历、CPU/内存/显存/网络监控与快捷控制" width="100%">
      <br><sub><b>灵动岛 — 桌宠、日历与实时硬件监控面板</b></sub>
    </td>
    <td align="center" width="48%">
      <img src="docs/screenshots/finder_print.png" alt="MacFinder 原生打印预览与设置对话框" width="100%">
      <br><sub><b>MacFinder — 原生打印预览与设置</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="48%">
      <img src="docs/screenshots/updater.png" alt="MacUpdater — 应用内更新（支持 GitHub 与 GitCode 国内镜像）" width="100%">
      <br><sub><b>MacUpdater — 应用内更新（GitHub 与 GitCode 国内镜像）</b></sub>
    </td>
    <td align="center" width="52%">
      <img src="docs/screenshots/snip_toolbar.jpg" alt="MacSnip 录屏工具条：30/50/60/120 FPS、系统声音与麦克风开关" width="100%">
      <br>
      <img src="docs/screenshots/snip_trimmer.jpg" alt="MacSnip 内置视频剪辑器，支持音画同步回放" width="100%">
      <br><sub><b>MacSnip — 30/50/60/120 FPS 录屏（系统+麦克风）与视频剪辑器</b></sub>
    </td>
  </tr>
</table>

</div>

---

## 项目简介

既可与原生 Windows 共存运行（`--hide-taskbar`），也可完全替代 `explorer.exe` 作为 `Winlogon\Shell`（`--shell`），**运行时无需依赖 Windhawk**。在提供统一暗色**液态玻璃 / HyperGlass** 桌面、定制访达、活动监视器、ConPTY 终端、GPU 窗口动画与全盘秒搜的同时，即便同时开启程序坞 HyperGlass、HyperMouse、双屏实时灵动岛、桌宠、窗口动画与 macOS 图标包，**总工作集内存（WS）仍降低 60%、提交内存降低 59%、独立显存降低 38%、内核句柄减少 70%**。

> **全局多语言实时联动：** 在**灵动岛设置**中切换语言（**简体中文 / English / Français**），灵动岛、程序坞、桌面、启动台、`MacFinder`、`MacActivityMonitor`、`MacTerminal`、`MacSnip`、`MacUpdater`、音量 HUD 与 `Win+R` 运行框将全部实时同步更新。

**适合谁？** 希望在 Windows 11 上获得仿 macOS 桌面美化、液态玻璃灵动岛、程序坞与更轻量的 `explorer.exe` 资源管理器替代方案的用户——纯原生 **C++23 / Win32 / Direct2D** 实现，拒绝 Electron/WebView2 臃肿占用，运行时无需 Windhawk，随时一键回退原生桌面。

---

## 核心亮点

- **🏝️ 灵动岛与启动台（`v4.0.0` 核心）**
  灵动岛胶囊、置顶横幅及全部 56 个面板升级为 **DirectComposition GPU 渲染**（`WS_EX_NOREDIRECTIONBITMAP`，最高 **180 Hz**，零液态玻璃闪烁、开闭内容快照、面板关闭后 **5 秒防抖显存回收**）；**双屏独立动画帧率**（屏幕 / 144 / 120 / 90 / 60 / 30 FPS）；统一多线程 Direct2D GPU 管线、1 Hz 定时器合并与 5 秒低频探测节流；启动台**中文 IME 候选栏居中显示**；**全曲库实时歌词**（QQ 音乐 Smartbox、网易云音乐与 LRCLIB 智能路由，繁简转换与重音匹配，空闲零开销）、**分应用音量混音**、低占用独立窗口**灵动岛桌宠**、天气、通知、OBS / 麦克风 / 虚拟桌面控制、可拖拽系统托盘浮窗、支持**双屏/多屏亮度调节**（内屏 + DDC/CI 外接显示器）的控制中心、全盘文件与 **`MacTerminal` 搜索**、启动台**以管理员身份运行**（`Ctrl+Shift+Enter` 或盾牌按钮，支持 `MacTerminal`、`MacSnip` 与系统工具），以及支持**加星标收藏**的 Windows 系统设置检索。

- **🚀 独立 macOS 程序坞（Dock）**
  悬浮液态玻璃或 **HyperGlass 真实玻璃程序坞**（0 ms 异步非阻塞挂载 + 隐藏 45 秒后两阶段释放 GPU/显存，空闲占用与液态玻璃持平），可选 **macOS 图标包（浅色与深色模式）**，同步覆盖 Dock、Finder 与桌面（内置自定义深色图标，并支持 `%APPDATA%\MacIslandDock\icons\` 覆盖）；**多窗口指示点**（最多 4 点：白 = 打开，蓝 = 最小化）与**空闲零开销的液态玻璃悬停窗口选择器**（`DwmRegisterThumbnail`、本地化「已最小化」徽章、一键还原/关闭）；零延迟呼出与悬停、**全屏防遮挡与最大化窗口之上呼出**、自动修复更新/UWP 应用图标、**多分辨率屏幕独立图标尺寸**、自由拖拽排序系统图标（访达、活动监视器、终端、回收站），所有液态玻璃右键菜单配备 **Segoe Fluent 图标**。

- **✨ GPU 窗口动画 *（可选，默认关闭）***
  基于 Direct3D 11 + DirectComposition 的 18 种丝滑动画，并为**打开 / 最小化与还原 / 关闭**提供**各自独立的 `100–800 ms` 时长滑块**：
  - **打开 (6)：** 从程序坞弹出、神灯弹出、弹簧缩放、KDE 3D 滑入、macOS 折叠展开、液态光晕 *（无闪烁启动遮罩时机）*
  - **最小化 / 还原 (5)：** 弹簧缩放、程序坞弹射、48 行高精度 macOS 神灯、KDE 3D 滑出、3D 折纸收起
  - **关闭 (7)：** 粒子消融、灰飞烟灭、玻璃碎裂、复古关机、弹簧淡出、火焰焚毁、KDE 3D 滑出
  - **Alt+Tab 切换：** 轻量 3D 倾斜过渡
  - 搭配可选签名的 15 KB `MacAnimHook.dll`（关闭时**完全不加载**）以及持久化 DXBC 着色器缓存（`anim_shaders.bin`）。其 D3D11 着色器设备**与 Direct2D 完全隔离，并在空闲 5 秒时回收显存、45 秒后完全释放 GPU 与线程**（空闲零线程、零显存、零图标干扰）。

- **📁 MacFinder（`MacFinder.exe`）**
  **100% Direct2D 虚拟化视图**，原生 **60–240 Hz 丝滑滚动**并支持**鼠标中键自动滚屏**。**仿 Arke/Arc 现代界面与内置设置页**：可自定义 **Zen/Arc 多色渐变背景**、**强调色**、**不透明 / 亚克力 / HyperGlass** 背景（实时滑块、当 `EnableTransparency = 0` / 节能模式 / 高对比度阻断亚克力与灵动岛玻璃时显示**一键开启 Windows 透明效果诊断横幅**、监听 `WM_SETTINGCHANGE`/`WM_POWERBROADCAST` 实时刷新，并为 **Windows 10 / Win11 21H2** 自动回退 `SetWindowCompositionAttribute` 亚克力 — Win11 22H2+ 永不触发）、可选 **macOS 文件夹/文件/桌面图标包**、**右键菜单项开关**（可按需显示/隐藏小米互传等可选项，默认关闭）、**更新卡片**，以及**可自定义窗口控制按钮**（macOS 液态玻璃圆点或无边框 Windows 矢量图标 + 径向柔光悬停效果，支持任意顺序排列）。新增**磁盘右键菜单**（**此电脑**与**左侧边栏**均支持：安全**弹出** U 盘/外置硬盘/SD 卡/光驱/ISO 并自动释放句柄、**重命名驱动器…** `F2` 支持 UAC 提权、原生 Windows **格式化…** 系统盘保护）、**原生打印预览与设置对话框**（`右键 → 打印…` 或 `Ctrl+P`，实时纸张预览、驱动**首选项…**、页码范围、份数与逐份打印、纸张大小、方向、缩放、页边距、彩色/黑白、双面打印；原生 GDI 打印图片/多选照片/高清 PDF/文本代码，以及 Office/关联文档）、**暂存架（Shelf）**、**可视化筛选面板**、**标签工作区**、**标签拖拽分屏**、**照片视图（Photos View）**（渐进式高清缩略图升级）、**外挂悬浮预览侧翼**（最大化时自动转为覆盖模式，**完整支持 HyperGlass**）、**Quick Look（`Space`）**（支持 **HyperGlass** 与 **PDF 翻页**）、**批量重命名**、**撤销/重做**、**计算文件夹大小**、**云盘同步角标**、递归子文件夹搜索（`ext:`、`size:`、`date:`、`type:`）、跨进程共享内存映射 `v2` USN 全盘索引、**彩色标签**、**右键媒体转换器**、**「新建 ▸」子菜单**（文件夹、文本、快捷方式等）、**粘贴截图/文本为文件**、**Microsoft Defender 扫描**、**双栏分屏（`F3`）**、多标签页、命令地址栏（`wt`、`cmd`、`code .`、`%appdata%`）、自动识别云盘（OneDrive、Google Drive、WPS 云盘）、**ZIP64/7-Zip/RAR 压缩引擎**与统一 `压缩为 ▸` 子菜单、可靠的 OLE 拖拽与 `Ctrl+V`、**「打开方式 → 始终使用」**默认关联、浏览器「在文件夹中显示」高亮定位，以及 Fluent 图标液态玻璃右键菜单。

- **📊 MacActivityMonitor（`MacActivityMonitor.exe`）**
  **100% Direct2D 虚拟化进程表**，支持 60–240 Hz 滚动与**中键自动滚屏**，实时 60 秒 CPU（总体 + 分核）/ 内存 / 双显卡（DXGI + PDH）/ 磁盘与网络曲线、**效率模式（EcoQoS）**、**静默后台**（仅在活动监视器打开时对勾选应用降频）、**CPU 相关性**与大小核识别、**运行新任务**、一键管理开机启动项、原生 `Taskmgr.exe` 回退入口，并与 MacFinder **实时同步渐变背景、强调色、不透明 / 亚克力 / HyperGlass 背景及窗口控制按钮**。

- **⌨️ MacTerminal（`MacTerminal.exe`）**
  原生 ConPTY GPU 终端（PowerShell、PowerShell 7、CMD），支持标签页、分屏、不透明 / 亚克力 / HyperGlass 背景、启动台搜索，菜单支持中、英、法文。

- **✂️ MacSnip（`MacSnip.exe`）**
  原生 C++23 截图与 **30 / 50 / 60 / 120 FPS** GPU H.264 录屏工具（WGC + NV12 + 连续 WASAPI AAC 系统音频 + **可选麦克风开关与 WASAPI 输入设备选择器**实时混音为 AAC，**空闲零占用**）。支持**区域 / 窗口 / 全屏**三种模式、永不遮挡的确认条、与访达主题同步的液态玻璃工具栏与录制条（`WDA_EXCLUDEFROMCAPTURE`）、内置**迷你视频剪辑器**（缩略图胶片条、首尾裁剪手柄、实时预览、**WASAPI 音画同步回放**、**静音（`M`）**、**帧级精准定位**、替换原文件/另存为）、**`Win+Shift+S`**、**`Print Screen`**、启动台搜索，以及访达与桌面右键 **`编辑视频…`**。

- **🧰 IslandShell-Setup 与 MacUpdater（`IslandShell-Setup.exe` & `MacUpdater.exe`）**
  原生 C++23 **统一亚克力（Acrylic）**安装向导与应用内更新器，共享核心安装引擎（**空闲 0% CPU/内存/显存占用**）。**`IslandShell-Setup.exe`** 同时支持**离线**（解压后的压缩包内）与**在线**（~560 KB 独立安装程序，支持 GitHub 或 GitCode 国内免 VPN 镜像）安装，内置 **Shell 模式（推荐）** / **App 模式**选择、**一键切换 Shell ↔ App**、修复重装、Windows 透明效果一键开启与卸载还原。**`MacUpdater.exe`** 升级时**自动保留当前 Shell 或 App 模式**，支持 **自动（GitHub → GitCode）**、**GitHub Releases** 与 **GitCode 国内镜像**、原生 `bcrypt` **SHA-256 校验**与每日静默检查。可从**程序坞右键菜单**、**访达设置 → 更新**及**启动台搜索**打开。

- **🧩 其他功能**
  **HyperGlass** 真实玻璃背景（支持 WGC 截图可见排除与失焦冻结，覆盖程序坞、MacFinder、MacActivityMonitor、MacTerminal）、可选的 **HyperMouse** 鼠标运动模糊（`1.8 MB`，空闲 `0.01%` CPU，`0.0 MB` VRAM，拖拽与全屏自动暂停）、**Win+方向键 / Win+M** 窗口贴靠（`--shell`）、配置**备份与分享**、可逆精简脚本 `scripts/debloat.ps1`，以及 `scripts/uninstall.ps1` 卸载脚本。

- **🎛️ 专业声卡硬件控制与液态玻璃音量 HUD**
  在 `--shell` 模式下原生支持键盘音量滚轮与媒体键，配有平滑非线性曲线的液态玻璃音量弹窗；可选直接映射 USB 声卡 DSP 硬件推子（如 **LEWITT CONNECT 6** — 音箱 / 耳机 1 / 耳机 2 / 内录 1），并在 HUD 与控制中心同时显示 **dB 与百分比**。

- **🖥️ 桌面图标、Alt+Tab 与 Spotlight `Win+R`**
  仿 macOS 桌面图标自由摆放与一键对齐/整理、可选 **macOS 桌面图标**、桌面右键菜单配备 **Fluent 图标**、完整 OLE 拖拽、多分辨率壁纸自动同步、亚克力 `Alt+Tab` 切换器与 Spotlight 风格 `Win+R` 运行框。

---

## 与原生 Windows 11 的实测对比

在 **Windows 11 x64（`v4.1.1`，24 线程 Ryzen AI 9 HX 370，31.1 GB 内存，Radeon 890M 2880×1800 @120Hz + RTX 5060 2560×1440 @180Hz）** 上**全功能开启**（程序坞 **HyperGlass**、HyperMouse、窗口动画、双屏 120/180 Hz 实时灵动岛 + 桌宠 + macOS 图标包）同步实测：

| 指标 | IslandShell `v4.1.1` *（Shell + 守护 + HyperMouse）* | 原生 Windows 11\** *（待机状态）* | 对比 |
|---|---:|---:|---|
| **总工作集（`WS`）** | **245.6 MB** *（液态玻璃 251.0 MB）* | 618.3 MB *（含 `ShellHost` 为 696.1 MB）* | **−60%（省 373 MB）** |
| **提交内存（`Commit`）** | **208.5 MB** *（液态玻璃 211.4 MB）* | 506.3 MB *（含 `ShellHost` 为 563.0 MB）* | **−59%（省 298 MB）** |
| **私有工作集（`PrivWS`）** | **107.5 MB** *（液态玻璃 107.0 MB）* | 139.2 MB | **−23%（省 32 MB）** |
| **独立显存（Dedicated VRAM）** | **72.1 MB** *（HyperGlass 空闲；液态玻璃 99.6 MB\*\*）* | 116.0 MB *（含 `ShellHost` 为 126.4 MB）* | **−38%（省 44 MB）** |
| **共享显存（Shared VRAM）** | **7.3 MB** | 1.1 – 2.7 MB | +4.6 – 6.2 MB |
| **线程数** | **67** *（液态玻璃 66）* | 158 *（含 `ShellHost` 为 176）* | **−58%（少 91 线程）** |
| **内核句柄** | **1,891** | 6,228 *（含 `ShellHost` 为 7,045）* | **−70%（少 4,337 句柄）** |
| **GDI 对象** | **130** | 236 | **−45%（少 106 对象）** |
| **空闲 CPU（24T）** | Shell **0.67–0.85%** · 守护 **0.00%** · HyperMouse **0.01–0.04%** | 0.00% *（静态任务栏）* | +0.67–0.85% *（双屏 120/180 Hz 组件与桌宠）* |
| **HyperMouse 辅助进程** | **1.8 MB** PrivWS · **0.0 MB VRAM** · **1 线程** | — | 空闲零开销 |
| **全盘搜索索引**（`v2` mmap） | 磁盘 **76.8 MiB** · Dock 与 Finder 共享 | `SearchIndexer` 服务 | 本地秒搜 |
| **MacFinder**（`Downloads` 257 项，稳定后） | **42.0 MB** PrivWS · **92.6 MB** WS · **0.00% CPU** · **32.6 MB** VRAM | 192.3 MB WS（`explorer.exe`） | **WS 省 52%，空闲 0% CPU** |
| **MacActivityMonitor**（实时图表） | **44.1 MB** PrivWS · **96.4 MB** WS · **0.08% CPU** · **32.4 MB** VRAM | ~80 MB · ~6% CPU（`Taskmgr.exe`） | **空闲 CPU 低约 75 倍** |
| **MacTerminal**（ConPTY + PowerShell） | **21.4 MB** PrivWS · **61.9 MB** WS · **0.05% CPU** · **15.4 MB** VRAM | — | 超轻量原生 GPU 终端 |

<sub>\*原生 Windows 11 合计 = 同步测量的 `explorer.exe` + `StartMenuExperienceHost` + `SearchHost` + `ShellExperienceHost`（不含 `ShellHost`、`TextInputHost`、`SearchIndexer` 与 `dwm.exe`）。\*\*HyperGlass 两阶段释放（隐藏即释放表面 + 45 秒后释放 D3D11 设备）及 5 秒防抖 `IDXGIDevice3::Trim()` 将空闲显存较优化前降低 **−79%**（`346.6 MB` → `72.1 MB`）；液态玻璃的 99.6 MB 为刚开关设置面板后测得。</sub>

---

## 快速上手

### 方式一 — 一键图形安装向导（`IslandShell-Setup.exe`，推荐 —— 无需敲命令）
1. 前往 [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) — 或 [**GitCode 国内镜像**](https://gitcode.com/Petittux/IslandShell/tree/releases) *（国内免 VPN 高速下载）* — 下载独立版 **`IslandShell-Setup.exe`** *（~560 KB 在线安装器）*；也可下载并解压 `IslandShell-v*-win64.zip` 后直接双击其中的 `IslandShell-Setup.exe` 进行离线安装。
2. 选择 **Shell 模式（推荐）** *（替代 `explorer.exe`，内存/显存占用最低）* 或 **App 模式** *（与原生资源管理器并行并隐藏任务栏）*。
3. 可按需勾选**将 MacFinder 设为默认文件管理器**与**开启 Windows 透明效果** *（检测到关闭时自动显示）*；在线安装时可选择 **自动 / GitHub / GitCode 国内** 源。
4. 点击**安装 IslandShell**，向导会自动解除下载锁定、创建本地受信任证书、签名并安装**全部 10 个程序文件**及 macOS 图标包至 `$env:ProgramFiles\MacIslandDock\`。
5. 按提示**注销并重新登录** *（或重启）*，以便彻底替换 `explorer.exe`。

> **`IslandShell-Setup.exe` 内置维护：** 随时重新运行即可**一键切换 Shell ↔ App 模式**、**修复/重新安装**或**卸载并恢复原生 Windows**。

### 方式二 — 便携免安装 / 10 秒安全体验 *（保留 `explorer.exe`）*
从 [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) 或 [**GitCode**](https://gitcode.com/Petittux/IslandShell/tree/releases) 下载 `IslandShell-v*-win64.zip`，**右键 → 全部解压缩**到固定目录（例如 `C:\Tools\IslandShell\`），双击 **`MacIslandDock.exe`** *（或运行 `.\MacIslandDock.exe --hide-taskbar` 隐藏原生任务栏）*。

**发布包内含文件：**
- **`IslandShell-Setup.exe`** *（原生亚克力安装向导 —— 推荐 Shell 模式或 App 模式，支持离线/在线）*
- **`Install-IslandShell.cmd`** 与 **`Restore-Windows.cmd`** *（命令行一键安装 / 紧急一键还原）*
- **`CHANGELOG.md`** *（清晰区分 **Petittux（安托万）** 新增内容与 **caliberda** 原作基础）*
- `MacIslandDock.exe`、`MacIslandDock_uiaccess.exe`、`MacIslandLauncher.exe`、`MacAnimHook.dll`
- `MacFinder.exe`、`MacActivityMonitor.exe`、`MacTerminal.exe`、`MacSnip.exe`、`MacUpdater.exe`
- `icons\macos\` *（可选 macOS 浅色与深色图标包）*
- `scripts\`（`install_uiaccess.ps1`、`toggle_shell.ps1`、`reload_shell.ps1`、`toggle_default_finder.ps1`、`debloat.ps1`、`uninstall.ps1`）

> **透明效果提示：** 如果 Windows 11 上亚克力或灵动岛液态玻璃显示为不透明灰色，通常是 Windows 透明效果（`EnableTransparency`）或节能模式被关闭所致（开启「调整为最佳性能」时会触发）。请打开 **MacFinder → 设置 → 玻璃与背景** 点击**「立即开启」**（一键实时生效），或在 *Windows 设置 → 个性化 → 颜色 → 透明效果* 中打开。

> **首次进入 `--shell` 模式提示：**
> - **`Ctrl + Shift + Esc`** 会打开 **MacActivityMonitor**（而 `Ctrl + Alt + Del` 会刻意保留原生任务管理器用于紧急救援）。
> - 首次切换至 `--shell` 模式时，桌面图标将使用全新布局——右键桌面 → **重新排列** 或自由拖动即可，位置会自动保存。

### 更新 IslandShell
- **应用内一键更新（`v4.3.0+`，推荐）：** 从**程序坞右键菜单**、**访达设置 → 更新**或**启动台搜索**打开 **检查更新**。选择 **自动**、**GitHub** 或 **GitCode 国内** 并点击**「立即更新」**——`MacUpdater.exe` 会自动下载、校验 SHA-256 并平滑替换，**自动保留当前 Shell/App 模式**、所有设置与固定图标。
- **手动更新（从 `< v4.3.0` 升级）：** 从 [GitHub Releases](https://github.com/Petittux1/IslandShell/releases) 或 [GitCode](https://gitcode.com/Petittux/IslandShell/tree/releases) 下载最新 `.zip` 或 **`IslandShell-Setup.exe`** 运行**重新安装**（或双击 `Install-IslandShell.cmd`）。

### 恢复原生 Windows / 紧急救援
- **常规恢复：** 运行 **`IslandShell-Setup.exe` → 卸载并恢复**（或双击 **`Restore-Windows.cmd`**），然后注销并重新登录。
- **紧急救援：** 按 **`Ctrl + Shift + Esc`** → **文件 → 运行新任务** → 输入 **`explorer.exe`**。此外内置看门狗：若 60 秒内连续崩溃 5 次，将自动拉起 `explorer.exe` 并把日志写入 `%LOCALAPPDATA%\MacIslandDock\crash.log`。
- 在 `--shell` 模式下**从程序坞菜单退出**，会为当前会话重新启动 Explorer。
- **完全卸载**（程序、设置、证书、开机启动项、默认文件夹处理程序）：先用 `.\scripts\uninstall.ps1 -DryRun` 预览，再在管理员 PowerShell 中运行 `.\scripts\uninstall.ps1` 并输入 `UNINSTALL`。

<details>
<summary><b>⚙️ 可选 PowerShell 命令（自启、精简、CLI 安装）</b></summary>

<br>

```powershell
# 随系统自启（应用模式，保留 explorer.exe）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app

# 手动安装完整 Shell，交互模式（与 Install-IslandShell.cmd 相同，管理员 PowerShell）
# 结束时询问是否重启（必须重新启动，以便干净地替换 explorer.exe）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Interactive

# 静默安装：不询问、不重启；跳过可选的系统精简步骤
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -NoReboot -SkipUnbloat

# 安装并一键应用 / 还原可逆 Windows 精简（显式选择，绝不静默执行）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Unbloat
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -RestoreUnbloat

# 无 UIAccess 替代方案（执行后需注销并重新登录）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell

# 手动恢复原生 Windows（与 Restore-Windows.cmd 相同）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock

# 不注销直接启动（普通非管理员 PowerShell；仍建议注销/重启）
Start-Process "$env:ProgramFiles\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'

# 将 MacFinder 设为或取消默认文件夹打开程序（当前用户级，完全可逆）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode register
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode unregister

# 查看当前精简状态（只读）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Status

# 预览可逆系统精简（只读，无需管理员）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# 应用 / 一键还原（管理员 PowerShell；修改前自动备份完整 JSON）
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

</details>

---

## 设置、内置预设、备份与分享

- **内置完整预设**（*灵动岛设置 → 常规 → 内置预设配置*）：一键切换 **性能优先** *（轻量液态玻璃胶囊、亚克力套件、关闭动效）* 与 **作者同款配置 (安托万) - Petittux** *（完整 HyperGlass + 蓝紫渐变 + macOS 深色图标包 + GPU 窗口动效 + HyperMouse + 火焰桌宠）*。应用前会自动备份当前设置。
- **备份与分享**：*导出* / *导入* 保存灵动岛自身的备份。**分享** 将灵动岛与程序坞设置、主题和固定应用保存为一个可发给他人的文件；屏幕、图标/声音/壁纸文件、个人路径及带参数的固定项不包含在内。*导入* 两种文件均可；导入分享文件前，当前设置会保存到 `%LOCALAPPDATA%\MacIslandDock\before-import-<date>.txt`。**重置程序坞设置** 会重置全部程序坞选项，且仅限程序坞。
- **完整更新日志与致谢：** 见 [CHANGELOG.md](CHANGELOG.md) *（清晰区分 **Petittux（安托万）** 新增内容与 **caliberda** 的 **Mac Island & Dock** 原作基础）*。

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
| `Win + 方向键` / `Win + M` | 贴靠当前窗口 / 全部最小化 |
| `Win + I` | 打开 Windows 设置 |
| `Win + Shift + S` / `Print Screen` | 打开 **MacSnip**（截图与 30/50/60/120 FPS 录屏） |
| `Win + Space` | 切换输入法 |
| `Ctrl + Shift + Esc` | 打开 **MacActivityMonitor** |
| `Alt + Tab` / `Alt + Shift + Tab` | 液态玻璃应用切换器（`Esc` 取消） |

#### MacFinder 与 MacActivityMonitor
| 快捷键 | 功能 |
|---|---|
| `鼠标中键` | 平滑自动滚屏（MacFinder 与 MacActivityMonitor 均支持） |
| `Ctrl + 滚轮` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | 6 档独立缩放（列表 / 网格 / 照片视图） |
| `Space` | Quick Look / 快速预览（图片、视频、文本、原生 PDF） |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | 新建 / 关闭 / 切换标签页 |
| `Ctrl + L` 或 `Alt + D` | 编辑地址栏或执行命令（`wt`、`cmd`、`powershell`、`code .`、`%appdata%`） |
| `Ctrl + F` / `Ctrl + Shift + F` | 递归搜索（`ext:`、`size:`、`date:`、`type:`）/ 全盘 USN 搜索（`pc:` 或 `*`） |
| `F3` / `Tab` | 开关双栏分屏 / 切换当前分栏 |
| `Ctrl + H` | 显示 / 隐藏隐藏文件 |
| `F2` / `Del` / `Shift + Del` / `Ctrl + Shift + N` | 重命名文件或驱动器（多选批量重命名）/ 回收站 / 永久删除 / 新建文件夹 |
| `Ctrl + P` | 原生打印预览与设置对话框（图片、多选照片、PDF、文本/代码、Office） |
| `Ctrl + Z` / `Ctrl + Y` | 撤销 / 重做文件操作 |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | 复制 / 剪切 / 粘贴文件、PNG 截图或文本 / 全选 |
| `Alt + Left` / `Alt + Right` / `Backspace` | 后退 / 前进 / 返回上级 |

*（背景渐变、强调色、亚克力透明度、macOS 图标包、照片视图及窗口控制按钮均可在 MacFinder 内置的**设置**页中直接调整，并与 MacActivityMonitor 实时同步。）*

</details>

<details>
<summary><b>🛠️ 从源码构建</b></summary>

<br>

#### 环境要求
1. **Windows 11 (x64)**
2. **Clang 20+（`x86_64-w64-mingw32`）** — 默认使用 Windhawk 自带的 `C:\Program Files\Windhawk\Compiler\bin\clang++.exe`（可通过 `-ClangPath` 或 `$env:CLANG_PATH` 覆盖）。
3. **Python 3.10+** — 用于补丁上游源码及嵌入 `src/app.manifest`。
4. **上游 `mac-island-dock.wh.cpp` (v4.0.0)** *（仅构建 `-Target shell` 或 `all` 时需要）* — 可通过 [Windhawk](https://windhawk.net) 安装（如在自定义路径请设置 `$env:MAC_ISLAND_SRC`）。`MacFinder`、`MacActivityMonitor`、`MacTerminal`、`MacSnip` 与 `MacUpdater` 无需任何外部文件即可独立编译。

```powershell
# 编译全部组件（shell、launcher、MacAnimHook.dll、finder、monitor、terminal、snip、updater）
.\build.ps1 -Target all

# 构建 UIAccess 外壳 + 启动器 + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# 仅单独编译 MacFinder、MacActivityMonitor、MacTerminal、MacSnip 或 MacUpdater
.\build.ps1 -Target finder
.\build.ps1 -Target monitor
.\build.ps1 -Target terminal
.\build.ps1 -Target snip
.\build.ps1 -Target updater

# 将签名后的 UIAccess 版本部署到 $env:ProgramFiles\MacIslandDock\
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild

# 非 UIAccess 模式下热替换 *_new.exe
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 致谢与开源协议</b></summary>

<br>

| 组件 | 来源 | 作者 / 项目 | 说明 |
|---|---|---|---|
| **灵动岛与启动台核心** | 基于上游补丁适配 | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali)（[官网](https://island.caliberda.com.br)，v4.0.0，GPL-3.0） | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) 剥离 Windhawk/Explorer 钩子，新增 DirectComposition 180 Hz GPU 面板与胶囊、统一 Direct2D GPU 管线、全盘文件与系统设置收藏检索、EN/FR/ZH 实时联动以及独立 Dock 与动画设置页。 |
| **任务栏自动隐藏 XAML** | 上游参考 | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | 上游 `mac-island-dock.wh.cpp` 鸣谢部分。 |
| **系统精简清单与 `Win+R` 解析** | 概念启发 / 适配 | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust)（MIT / Apache-2.0） | [`scripts/debloat.ps1`](scripts/debloat.ps1) 与 [`src/run_dialog.cpp`](src/run_dialog.cpp) 中的 `SplitCommandLikeWinRust`（仓库内不含任何 Rust 代码）。 |
| **Finder 性能与玻璃技术** | 概念启发 / 适配 | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles)（MIT） | 磁盘缩略图缓存、EXIF/RAW 快速预览、WinRT `NeighboringFilesQuery`、非提权 NTFS USN 索引、并行 `CopyFile2`/`DeleteFileW`、可逆默认文件管理器注册、地址栏命令/粘贴成文件，以及 HyperGlass/HyperMouse/暂存架/终端概念（均以 C++23 原生实现）。 |
| **Finder 界面与照片视图设计** | 设计灵感 | **Koimsurai** — [Arke](https://github.com/Koimsurai/Arke) | MacFinder 现代内部布局、照片视图与右键菜单图标的视觉灵感来源。 |
| **WhiteSur Icon Theme** | 可选内置资源 | **vinceliuice** — [WhiteSur-icon-theme](https://github.com/vinceliuice/WhiteSur-icon-theme)（GPL-3.0） | 精选 `places`、`devices`、`mimetypes` 与 `apps` 图标栅格化为 256×256 PNG（`assets/icons/macos/`），详见 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。 |
| **mac-icons** | 可选内置资源 | **sameerasw** — [mac-icons](https://github.com/sameerasw/mac-icons)（CC0） | 现代 macOS 文件夹图标规范化为 256×256 PNG（`assets/icons/macos/`）。 |
| **`MacFinder`、`MacActivityMonitor`、`MacTerminal`、`MacSnip`、`MacUpdater`、独立 Dock、Shell 宿主、桌面图标、窗口动画引擎、`MacAnimHook.dll`、HyperGlass、HyperMouse、声卡 DSP 控制、音量 HUD、Alt+Tab 与液态玻璃主题** | **原创** | 本仓库 | 完全采用 C++23 + Win32 / Direct2D / D3D11 / DirectComposition / ConPTY 编写。 |

</details>

---

## 开源协议

遵循上游 *Mac Island & Dock* 协议，本项目以 **GNU General Public License v3.0 (GPL-3.0)** 发布，详见 [`LICENSE`](LICENSE) 与 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。
