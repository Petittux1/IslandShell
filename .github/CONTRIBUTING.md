# Contributing to IslandShell

Thanks for your interest in improving **IslandShell**! Contributions of bug fixes, performance optimizations, translations (**EN / 中文 / FR**), and well-scoped features are welcome.

## Design Priorities
- **Zero idle overhead:** Keep background CPU at `0.000%` and avoid unnecessary polling timers.
- **Native & lightweight:** Pure C++23 + Win32 / Direct2D / D3D11 / DirectComposition (no Electron / WebView2 bloat).
- **Safe defaults:** Optional hooks/features (like `MacAnimHook.dll`) stay disabled and unloaded unless explicitly enabled.
- **Trilingual UI:** User-visible strings should support **English**, **French**, and **Simplified Chinese**.

## Quick Build Check
```powershell
# Standalone components (no upstream Windhawk file needed)
.\build.ps1 -Target finder
.\build.ps1 -Target monitor

# Full suite (requires upstream mac-island-dock.wh.cpp v3.4.1 via Windhawk or $env:MAC_ISLAND_SRC)
.\build.ps1 -Target all
```

## Pull Request Checklist
- Build passes cleanly for all affected targets (`build.ps1`).
- No unrelated refactoring or leftover debug files.
- No personal paths, usernames, tokens, or local configs committed.
- Brief note describing what changed and how you verified it.

## License
By contributing, you agree that your contributions will be licensed under the **GNU General Public License v3.0 (GPL-3.0)**.
