#pragma once

#include "conpty_session.h"
#include "../hyper_glass.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <memory>
#include <string>
#include <vector>

namespace macterm {

struct TerminalSettings {
    ShellKind defaultShell = ShellKind::PowerShell5;
    int fontSize = 13;     // 11..20
    int cursorStyle = 0;   // 0=Bar, 1=Block, 2=Underline
};

class MacTerminalWindow {
public:
    MacTerminalWindow() = default;
    ~MacTerminalWindow();

    MacTerminalWindow(const MacTerminalWindow&) = delete;
    MacTerminalWindow& operator=(const MacTerminalWindow&) = delete;

    bool Create(const std::wstring& initialCwd, ShellKind initialShell, bool useExplicitShell);
    HWND Hwnd() const { return m_hwnd; }

private:
    struct Pane {
        std::unique_ptr<ConPtySession> session;
        TermSnapshot snap;
        int scrollOffset = 0;  // lines above bottom
        D2D1_RECT_F rect{};
        bool hasSel = false;
        int selStartLine = 0, selStartCol = 0;
        int selEndLine = 0, selEndCol = 0;
    };

    struct Tab {
        std::wstring title;
        std::vector<std::unique_ptr<Pane>> panes;  // 1..4 panes
        int activePane = 0;
        bool splitVertical = false;  // false = side-by-side, true = stacked
        D2D1_RECT_F tabRect{};
        D2D1_RECT_F closeRect{};
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp);

    void LoadSettings();
    void SaveSettings() const;
    void ApplyTheme(const macui::GradientTheme& th);
    void EnsureD2D();
    void DiscardD2D();
    void RebuildFonts();
    void ComputeLayout(float winW, float winH);
    void ResizeAllPtys();
    void Render(HDC targetDc = nullptr);

    void AddTab(ShellKind shell, const std::wstring& cwd);
    void CloseTab(int idx);
    void SplitActivePane(bool vertical);
    void CloseActivePane();
    Pane* ActivePane();
    Tab* ActiveTab();

    void CopySelection();
    void PasteClipboard();
    void ShowSettingsMenu();
    void ShowShellPickerMenu(POINT screenPt);
    std::wstring ExtractSelectedText(const Pane& p) const;
    bool HitTestCell(const Pane& p, float dipX, float dipY, int& outLine, int& outCol) const;

    HWND m_hwnd = nullptr;
    float m_dpiScale = 1.0f;
    HMONITOR m_paintMonitor = nullptr;
    bool m_active = true;
    bool m_cursorBlinkOn = true;
    bool m_trackingMouse = false;
    bool m_selecting = false;
    float m_tlHoverAnim = 0.0f;
    float m_tlHoverTarget = 0.0f;
    float m_winBtnHover[3]{};

    TerminalSettings m_settings;
    macui::GradientTheme m_theme;
    hyperglass::HyperGlassHost m_hyperGlass;
    bool m_lastAcrylic = true;
    int m_lastBackdropMode = -1;

    std::wstring m_defaultCwd;
    std::vector<Tab> m_tabs;
    int m_activeTab = 0;

    float m_cellW = 8.0f;
    float m_cellH = 18.0f;
    D2D1_RECT_F m_newTabRect{};
    D2D1_RECT_F m_gearRect{};
    int m_hoverKind = 0;  // 0 none, 1 close, 2 min, 3 max, 4 newTab, 5 gear, 6 tab, 7 tabClose
    int m_hoverIdx = -1;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontMono;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontUi;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph;
    macui::MacGlassSurface m_surface;
};

}  // namespace macterm
