#include "install_engine.h"
#include "updater_core.h"
#include "updater_ui_style.h"
#include "../mac_gradient_theme.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"
#include "../version.h"

#include <d2d1.h>
#include <dwrite.h>
#include <objbase.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr PCWSTR kSetupClass = L"MacIslandDock_Setup";
constexpr UINT WM_SETUP_PROGRESS = WM_APP + 601;
constexpr UINT WM_SETUP_DONE = WM_APP + 602;

constexpr int kBtnClose = 1;
constexpr int kCardShell = 10;
constexpr int kCardApp = 11;
constexpr int kChkFinder = 12;
constexpr int kChkTransparency = 13;
constexpr int kBtnSrcAuto = 14;
constexpr int kBtnSrcGitHub = 15;
constexpr int kBtnSrcGitCode = 16;
constexpr int kBtnPrimary = 20;
constexpr int kBtnSwitchMode = 21;
constexpr int kBtnUninstall = 22;
constexpr int kBtnSignOut = 23;
constexpr int kBtnStartNow = 24;
constexpr int kBtnDoneClose = 25;

inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline int ScalePx(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

inline float ToDip(int px, float scale) {
    return static_cast<float>(px) / std::max(0.5f, scale);
}

float GetDpiScaleForMonitor(HMONITOR mon) {
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return static_cast<float>(dx) / 96.0f;
    }
    return 1.0f;
}

void WriteStdoutUtf8(const std::string& line) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
        WriteFile(out, "\n", 1, &wr, nullptr);
        return;
    }
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

int RunTestDetect() {
    const bool installed = macinstall::IsInstalledInProgramFiles();
    const auto mode = macinstall::DetectCurrentInstallMode();
    const bool trOff = macinstall::IsWindowsTransparencyDisabled();
    const std::wstring exeDir = macinstall::GetExeDirectory();
    const bool hasLocal = macinstall::HasLocalPackageBinaries(exeDir);
    const char* modeStr = (mode == macinstall::InstallMode::Shell) ? "shell"
                        : (mode == macinstall::InstallMode::App)   ? "app"
                                                                   : "none";
    char buf[512]{};
    std::snprintf(buf, sizeof(buf),
                  "OK setup_detect version=4.4.0 installed=%d mode=%s transparency_off=%d local_pkg=%d",
                  installed ? 1 : 0, modeStr, trOff ? 1 : 0, hasLocal ? 1 : 0);
    WriteStdoutUtf8(buf);
    return 0;
}

struct SetupResult {
    bool ok = false;
    bool wasUninstall = false;
    macinstall::InstallMode mode = macinstall::InstallMode::Shell;
    std::wstring message;
};

class SetupWindow {
public:
    explicit SetupWindow(HINSTANCE hInst) : m_hInst(hInst) {
        m_theme = macui::LoadGradientTheme();
        m_themeMsg = macui::GetGradientThemeChangedMessage();
        m_langMsg = maci18n::GetLangChangedMessage();
        m_surface.preferSoftware = true;
        m_updSettings = macupdater::LoadUpdaterSettings();
        m_installed = macinstall::IsInstalledInProgramFiles();
        m_currentMode = macinstall::DetectCurrentInstallMode();
        m_selectedMode = (m_currentMode == macinstall::InstallMode::App)
                             ? macinstall::InstallMode::App
                             : macinstall::InstallMode::Shell;
        m_transparencyOff = macinstall::IsWindowsTransparencyDisabled();
        m_chkTransparency = m_transparencyOff;
        m_exeDir = macinstall::GetExeDirectory();
        m_hasLocal = macinstall::HasLocalPackageBinaries(m_exeDir);
    }

    ~SetupWindow() {
        m_cancelFlag.store(true, std::memory_order_release);
        if (m_worker.joinable()) m_worker.join();
    }

    int Run() {
        if (!InitFactories()) return 1;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = m_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSetupClass;
        RegisterClassExW(&wc);

        POINT cur{};
        GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
        m_dpiScale = GetDpiScaleForMonitor(mon);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);

        const float baseH = (m_hasLocal && !m_transparencyOff) ? 452.0f : 492.0f;
        const int ww = ScalePx(590.0f, m_dpiScale);
        const int wh = ScalePx(baseH, m_dpiScale);
        const int wx = (mi.rcWork.left + mi.rcWork.right - ww) / 2;
        const int wy = (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;

        m_hwnd = CreateWindowExW(
            WS_EX_APPWINDOW, kSetupClass,
            maci18n::T(L"IslandShell Setup",
                       L"Installation d'IslandShell",
                       L"IslandShell \u5b89\u88c5\u5411\u5bfc"),
            WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
            wx, wy, ww, wh, nullptr, nullptr, m_hInst, this);
        if (!m_hwnd) return 2;

        updaterui::ApplyAcrylicDialogBackdrop(m_hwnd, false);
        ShowWindow(m_hwnd, SW_SHOW);
        UpdateWindow(m_hwnd);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(m_hwnd);
        RequestRender();

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    enum class Page { Options, Working, Done, Error };
    struct Hit { int id; D2D1_RECT_F rc; };

    bool InitFactories() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf()))) return false;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) return false;
        auto mk = [&](ComPtr<IDWriteTextFormat>& f, PCWSTR fam, DWRITE_FONT_WEIGHT wt,
                      float sz, DWRITE_TEXT_ALIGNMENT ha, DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_NO_WRAP) {
            m_dwrite->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, sz, L"", &f);
            if (f) {
                f->SetTextAlignment(ha);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(wrap);
            }
        };
        mk(m_fmtTitle, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 15.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtHead, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 16.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtCardTitle, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtCardBody, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        if (m_fmtCardBody) m_fmtCardBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        mk(m_fmtUi, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtUiBold, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtSmall, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtBadge, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtIcon, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 13.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        return true;
    }

    void RequestRender() {
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void SetStatus(const std::wstring& msg, float progress) {
        m_statusText = msg;
        m_progress = std::clamp(progress, 0.0f, 1.0f);
        RequestRender();
    }

    void StartInstall() {
        if (m_worker.joinable()) m_worker.join();
        m_cancelFlag.store(false, std::memory_order_release);
        m_page = Page::Working;
        m_progress = 0.05f;
        m_statusText = m_hasLocal
            ? maci18n::T(L"Installing local IslandShell package...",
                         L"Installation du paquet local IslandShell...",
                         L"\u6b63\u5728\u5b89\u88c5\u672c\u5730 IslandShell \u5b89\u88c5\u5305...")
            : maci18n::T(L"Checking latest release...",
                         L"V\u00e9rification de la derni\u00e8re version...",
                         L"\u6b63\u5728\u68c0\u67e5\u6700\u65b0\u7248\u672c...");
        RequestRender();

        const bool hasLocal = m_hasLocal;
        const std::wstring exeDir = m_exeDir;
        const auto mode = m_selectedMode;
        const bool regFinder = m_chkFinder;
        const bool enTrans = m_chkTransparency;
        const auto src = m_updSettings.source;
        HWND hwnd = m_hwnd;

        m_worker = std::thread([this, hwnd, hasLocal, exeDir, mode, regFinder, enTrans, src]() {
            auto postProg = [hwnd](const std::wstring& txt, float p) {
                auto* payload = new std::pair<std::wstring, float>(txt, p);
                if (!PostMessageW(hwnd, WM_SETUP_PROGRESS, 0, reinterpret_cast<LPARAM>(payload))) {
                    delete payload;
                }
            };

            auto* res = new SetupResult();
            res->mode = mode;
            std::wstring pkgDir = exeDir;

            if (!hasLocal) {
                postProg(maci18n::T(L"Checking latest release...",
                                    L"V\u00e9rification de la derni\u00e8re version...",
                                    L"\u6b63\u5728\u68c0\u67e5\u6700\u65b0\u7248\u672c..."), 0.08f);
                macupdater::ReleaseInfo info = macupdater::CheckLatestRelease(src);
                if (!info.ok) {
                    res->message = info.error;
                    PostMessageW(hwnd, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(res));
                    return;
                }
                std::wstring err;
                if (!macupdater::DownloadAndPrepareUpdate(
                        info, m_cancelFlag,
                        [&](macupdater::PrepareStage stage, float p, uint64_t, uint64_t) {
                            if (stage == macupdater::PrepareStage::Downloading) {
                                postProg(maci18n::T(L"Downloading IslandShell...",
                                                    L"T\u00e9l\u00e9chargement d'IslandShell...",
                                                    L"\u6b63\u5728\u4e0b\u8f7d IslandShell..."), 0.12f + p * 0.58f);
                            } else if (stage == macupdater::PrepareStage::Verifying) {
                                postProg(maci18n::T(L"Verifying SHA-256 checksum...",
                                                    L"V\u00e9rification SHA-256...",
                                                    L"\u6b63\u5728\u6821\u9a8c SHA-256..."), 0.74f);
                            } else {
                                postProg(maci18n::T(L"Extracting package...",
                                                    L"Extraction du paquet...",
                                                    L"\u6b63\u5728\u89e3\u538b\u5b89\u88c5\u5305..."), 0.80f);
                            }
                        },
                        pkgDir, err)) {
                    res->message = err;
                    PostMessageW(hwnd, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(res));
                    return;
                }
            }

            postProg(maci18n::T(L"Signing & installing to Program Files...",
                                L"Signature et installation dans Program Files...",
                                L"\u6b63\u5728\u7b7e\u540d\u5e76\u5b89\u88c5\u5230 Program Files..."), 0.88f);
            std::wstring err;
            if (!macinstall::RunInstallFromPackage(pkgDir, mode, regFinder, enTrans, err)) {
                res->message = err;
                PostMessageW(hwnd, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(res));
                return;
            }
            res->ok = true;
            res->message = (mode == macinstall::InstallMode::Shell)
                ? maci18n::T(L"IslandShell installed in Shell Mode (recommended).",
                             L"IslandShell install\u00e9 en mode Shell (recommand\u00e9).",
                             L"IslandShell \u5df2\u4ee5 Shell \u6a21\u5f0f\u5b89\u88c5\uff08\u63a8\u8350\uff09")
                : maci18n::T(L"IslandShell installed in App Mode.",
                             L"IslandShell install\u00e9 en mode App.",
                             L"IslandShell \u5df2\u4ee5 App \u6a21\u5f0f\u5b89\u88c5");
            PostMessageW(hwnd, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(res));
        });
    }

    void StartUninstall() {
        if (m_worker.joinable()) m_worker.join();
        m_page = Page::Working;
        m_progress = 0.5f;
        m_statusText = maci18n::T(L"Restoring Windows & uninstalling...",
                                  L"Restauration de Windows et d\u00e9sinstallation...",
                                  L"\u6b63\u5728\u6062\u590d Windows \u5e76\u5378\u8f7d...");
        RequestRender();
        const std::wstring exeDir = m_exeDir;
        HWND hwnd = m_hwnd;
        m_worker = std::thread([hwnd, exeDir]() {
            auto* res = new SetupResult();
            res->wasUninstall = true;
            std::wstring err;
            res->ok = macinstall::RunUninstall(exeDir, err);
            res->message = res->ok
                ? maci18n::T(L"IslandShell uninstalled. Stock Windows Explorer restored.",
                             L"IslandShell d\u00e9sinstall\u00e9. Windows Explorer restaur\u00e9.",
                             L"IslandShell \u5df2\u5378\u8f7d\uff0c\u5df2\u6062\u590d\u539f\u7248 Windows \u8d44\u6e90\u7ba1\u7406\u5668")
                : err;
            PostMessageW(hwnd, WM_SETUP_DONE, 0, reinterpret_cast<LPARAM>(res));
        });
    }

    void DrawButton(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br,
                    int id, const D2D1_RECT_F& r, PCWSTR text, bool primary, bool danger = false) {
        m_hits.push_back({id, r});
        const bool hov = (m_hoverId == id);
        D2D1_ROUNDED_RECT rr{r, 8.0f, 8.0f};
        if (primary) {
            br->SetColor(macui::GetThemeAccentD2D(m_theme, hov ? 0.96f : 0.85f));
            rt->FillRoundedRectangle(rr, br);
        } else if (danger) {
            br->SetColor(updaterui::kDangerFill(hov));
            rt->FillRoundedRectangle(rr, br);
            br->SetColor(updaterui::kDangerBorder());
            rt->DrawRoundedRectangle(rr, br, 1.0f);
        } else {
            br->SetColor(hov ? updaterui::kPillHover() : updaterui::kPillFill());
            rt->FillRoundedRectangle(rr, br);
            br->SetColor(updaterui::kPillBorder());
            rt->DrawRoundedRectangle(rr, br, 1.0f);
        }
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        rt->DrawTextW(text, static_cast<UINT32>(wcslen(text)),
                      primary ? m_fmtUiBold.Get() : m_fmtUi.Get(), r, br);
    }

    void DrawModeCard(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br,
                      int id, const D2D1_RECT_F& r, bool selected, bool recommended,
                      PCWSTR title, PCWSTR body) {
        m_hits.push_back({id, r});
        const bool hov = (m_hoverId == id);
        D2D1_ROUNDED_RECT rr{r, 12.0f, 12.0f};
        D2D1_COLOR_F acc = macui::GetThemeAccentD2D(m_theme, 1.0f);

        br->SetColor(selected ? D2D1::ColorF(acc.r, acc.g, acc.b, 0.18f)
                              : (hov ? updaterui::kCardHover() : updaterui::kCardFill()));
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(selected ? D2D1::ColorF(acc.r, acc.g, acc.b, 0.80f)
                              : updaterui::kCardBorder());
        rt->DrawRoundedRectangle(rr, br, selected ? 1.5f : 1.0f);

        // Radio circle
        const D2D1_POINT_2F c{r.left + 22.0f, r.top + 25.0f};
        br->SetColor(selected ? acc : D2D1::ColorF(1, 1, 1, 0.35f));
        rt->DrawEllipse(D2D1::Ellipse(c, 8.0f, 8.0f), br, 1.5f);
        if (selected) {
            rt->FillEllipse(D2D1::Ellipse(c, 4.2f, 4.2f), br);
        }

        // Title
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.96f));
        D2D1_RECT_F tr{r.left + 40.0f, r.top + 12.0f, r.right - (recommended ? 116.0f : 16.0f), r.top + 38.0f};
        rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_fmtCardTitle.Get(), tr, br);

        if (recommended) {
            D2D1_RECT_F badgeRc{r.right - 110.0f, r.top + 14.0f, r.right - 14.0f, r.top + 35.0f};
            br->SetColor(D2D1::ColorF(0.19f, 0.82f, 0.35f, 0.22f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 6.0f, 6.0f), br);
            br->SetColor(D2D1::ColorF(0.30f, 0.88f, 0.45f, 0.96f));
            PCWSTR lbl = maci18n::T(L"Recommended", L"Recommand\u00e9", L"\u63a8\u8350");
            rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_fmtBadge.Get(), badgeRc, br);
        }

        br->SetColor(D2D1::ColorF(1, 1, 1, 0.72f));
        D2D1_RECT_F dr{r.left + 40.0f, r.top + 42.0f, r.right - 18.0f, r.bottom - 10.0f};
        rt->DrawTextW(body, static_cast<UINT32>(wcslen(body)), m_fmtCardBody.Get(), dr, br);
    }

    void DrawCheckbox(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br,
                      int id, float x, float y, float w, bool checked, PCWSTR label) {
        D2D1_RECT_F hit{x, y, x + w, y + 26.0f};
        m_hits.push_back({id, hit});
        D2D1_RECT_F box{x, y + 4.0f, x + 18.0f, y + 22.0f};
        if (checked) {
            br->SetColor(macui::GetThemeAccentD2D(m_theme, 0.92f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5.0f, 5.0f), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.98f));
            PCWSTR chk = L"\u2713";
            rt->DrawTextW(chk, 1, m_fmtUiBold.Get(), box, br);
        } else {
            br->SetColor(updaterui::kPillFill());
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5.0f, 5.0f), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.28f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 5.0f, 5.0f), br, 1.0f);
        }
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.88f));
        D2D1_RECT_F lr{x + 28.0f, y, x + w, y + 26.0f};
        rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_fmtSmall.Get(), lr, br);
    }

    void Paint(HDC dstDc) {
        if (!m_hwnd || !m_d2d || !dstDc) return;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int pxW = std::max(1L, rc.right - rc.left);
        const int pxH = std::max(1L, rc.bottom - rc.top);
        const float w = ToDip(pxW, m_dpiScale);
        const float h = ToDip(pxH, m_dpiScale);
        m_hits.clear();

        ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale, true);
        if (!rt) return;

        ComPtr<ID2D1SolidColorBrush> br;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &br)) || !br) {
            m_surface.EndAndBlit(dstDc);
            return;
        }

        updaterui::DrawAcrylicDialogBackdrop(rt, w, h, m_theme);

        // Header bar
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.96f));
        PCWSTR hdr = maci18n::T(L"IslandShell Setup  \u00b7  v" ISLANDSHELL_VERSION,
                                L"Installation IslandShell  \u00b7  v" ISLANDSHELL_VERSION,
                                L"IslandShell \u5b89\u88c5\u5411\u5bfc  \u00b7  v" ISLANDSHELL_VERSION);
        rt->DrawTextW(hdr, static_cast<UINT32>(wcslen(hdr)), m_fmtTitle.Get(),
                      D2D1::RectF(24.0f, 12.0f, w - 70.0f, 44.0f), br.Get());

        // Close button
        D2D1_RECT_F closeRc{w - 46.0f, 12.0f, w - 16.0f, 40.0f};
        m_hits.push_back({kBtnClose, closeRc});
        if (m_hoverId == kBtnClose) {
            br->SetColor(updaterui::kCloseHover());
            rt->FillRoundedRectangle(D2D1::RoundedRect(closeRc, 6.0f, 6.0f), br.Get());
        }
        br->SetColor(D2D1::ColorF(1, 1, 1, m_hoverId == kBtnClose ? 0.98f : 0.80f));
        PCWSTR xIcon = L"\uE8BB";
        rt->DrawTextW(xIcon, 1, m_fmtIcon.Get(), closeRc, br.Get());

        // Divider
        br->SetColor(updaterui::kDivider());
        rt->DrawLine(D2D1::Point2F(20.0f, 50.0f), D2D1::Point2F(w - 20.0f, 50.0f), br.Get(), 1.0f);

        if (m_page == Page::Options) {
            // Status line
            std::wstring status = m_installed
                ? (m_currentMode == macinstall::InstallMode::App
                       ? maci18n::T(L"Status: Installed in App Mode",
                                    L"Statut : Install\u00e9 en mode App",
                                    L"\u72b6\u6001\uff1a\u5df2\u5b89\u88c5\uff08App \u6a21\u5f0f\uff09")
                       : maci18n::T(L"Status: Installed in Shell Mode",
                                    L"Statut : Install\u00e9 en mode Shell",
                                    L"\u72b6\u6001\uff1a\u5df2\u5b89\u88c5\uff08Shell \u6a21\u5f0f\uff09"))
                : (m_hasLocal
                       ? maci18n::T(L"Package detected locally (offline install ready)",
                                    L"Paquet local d\u00e9tect\u00e9 (installation hors-ligne pr\u00eate)",
                                    L"\u5df2\u68c0\u6d4b\u5230\u672c\u5730\u5b89\u88c5\u5305\uff08\u53ef\u79bb\u7ebf\u5b89\u88c5\uff09")
                       : maci18n::T(L"Online installer: downloads latest verified release",
                                    L"Installateur en ligne : t\u00e9l\u00e9charge la derni\u00e8re version v\u00e9rifi\u00e9e",
                                    L"\u5728\u7ebf\u5b89\u88c5\uff1a\u5c06\u4e0b\u8f7d\u5e76\u6821\u9a8c\u6700\u65b0\u7248\u672c"));
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.72f));
            rt->DrawTextW(status.c_str(), static_cast<UINT32>(status.size()), m_fmtSmall.Get(),
                          D2D1::RectF(24.0f, 60.0f, w - 24.0f, 82.0f), br.Get());

            // Two mode cards
            DrawModeCard(
                rt, br.Get(),
                kCardShell, D2D1::RectF(24.0f, 92.0f, w - 24.0f, 186.0f),
                m_selectedMode == macinstall::InstallMode::Shell, true,
                maci18n::T(L"Shell Mode", L"Mode Shell", L"Shell \u6a21\u5f0f"),
                maci18n::T(L"Replaces explorer.exe as your Windows shell. Lowest RAM/VRAM footprint (-60% WS, -38% VRAM). Safe 1-click rollback anytime.",
                           L"Remplace explorer.exe comme shell Windows. Empreinte RAM/VRAM minimale (-60% WS, -38% VRAM). Retour arri\u00e8re en 1 clic.",
                           L"\u66ff\u4ee3 explorer.exe \u4f5c\u4e3a Windows \u684c\u9762\u5916\u58f3\uff0c\u5185\u5b58/\u663e\u5b58\u5360\u7528\u6700\u4f4e\uff08-60% WS\uff0c-38% VRAM\uff09\uff0c\u968f\u65f6\u4e00\u952e\u6062\u590d\u3002"));

            DrawModeCard(
                rt, br.Get(),
                kCardApp, D2D1::RectF(24.0f, 198.0f, w - 24.0f, 286.0f),
                m_selectedMode == macinstall::InstallMode::App, false,
                maci18n::T(L"App Mode", L"Mode App", L"App \u6a21\u5f0f"),
                maci18n::T(L"Runs alongside stock Windows Explorer and hides the taskbar. Does not modify Winlogon\\Shell.",
                           L"Fonctionne aux c\u00f4t\u00e9s de Windows Explorer en masquant la barre des t\u00e2ches. Ne modifie pas Winlogon\\Shell.",
                           L"\u4e0e\u539f\u7248 Windows \u8d44\u6e90\u7ba1\u7406\u5668\u5e76\u884c\u8fd0\u884c\u5e76\u9690\u85cf\u4efb\u52a1\u680f\uff0c\u4e0d\u4fee\u6539 Winlogon\\Shell\u3002"));

            float y = 302.0f;
            DrawCheckbox(rt, br.Get(), kChkFinder, 26.0f, y, w - 52.0f, m_chkFinder,
                         maci18n::T(L"Set MacFinder as default folder opener",
                                    L"D\u00e9finir MacFinder comme explorateur par d\u00e9faut",
                                    L"\u5c06 MacFinder \u8bbe\u4e3a\u9ed8\u8ba4\u6587\u4ef6\u7ba1\u7406\u5668"));
            y += 30.0f;

            if (m_transparencyOff) {
                DrawCheckbox(rt, br.Get(), kChkTransparency, 26.0f, y, w - 52.0f, m_chkTransparency,
                             maci18n::T(L"Enable Windows Transparency Effects (fixes opaque gray glass)",
                                        L"Activer la transparence Windows (corrige le verre gris opaque)",
                                        L"\u5f00\u542f Windows \u900f\u660e\u6548\u679c\uff08\u4fee\u590d\u73bb\u7483\u53d8\u7070\u95ee\u9898\uff09"));
                y += 32.0f;
            }

            if (!m_hasLocal) {
                PCWSTR srcLbl = maci18n::T(L"Download source:", L"Source :", L"\u4e0b\u8f7d\u6e90\uff1a");
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.70f));
                rt->DrawTextW(srcLbl, static_cast<UINT32>(wcslen(srcLbl)), m_fmtSmall.Get(),
                              D2D1::RectF(26.0f, y, 145.0f, y + 28.0f), br.Get());
                DrawButton(rt, br.Get(), kBtnSrcAuto, D2D1::RectF(146.0f, y, 250.0f, y + 28.0f),
                           maci18n::T(L"Auto", L"Auto", L"\u81ea\u52a8"),
                           m_updSettings.source == macupdater::UpdateSource::Auto);
                DrawButton(rt, br.Get(), kBtnSrcGitHub, D2D1::RectF(260.0f, y, 364.0f, y + 28.0f),
                           L"GitHub", m_updSettings.source == macupdater::UpdateSource::GitHub);
                DrawButton(rt, br.Get(), kBtnSrcGitCode, D2D1::RectF(374.0f, y, 504.0f, y + 28.0f),
                           L"GitCode (CN)", m_updSettings.source == macupdater::UpdateSource::GitCode);
            }

            // Bottom action bar
            const float by = h - 58.0f;
            if (m_installed) {
                DrawButton(rt, br.Get(), kBtnUninstall, D2D1::RectF(24.0f, by, 184.0f, by + 36.0f),
                           maci18n::T(L"Uninstall", L"D\u00e9sinstaller", L"\u5378\u8f7d\u5e76\u6062\u590d"),
                           false, true);
                const PCWSTR swLbl = (m_selectedMode != m_currentMode)
                    ? maci18n::T(L"Switch Mode Only", L"Changer de mode", L"\u4ec5\u5207\u6362\u6a21\u5f0f")
                    : maci18n::T(L"Switch Mode", L"Changer de mode", L"\u5207\u6362\u6a21\u5f0f");
                DrawButton(rt, br.Get(), kBtnSwitchMode, D2D1::RectF(196.0f, by, 356.0f, by + 36.0f), swLbl, false);
            }
            DrawButton(rt, br.Get(), kBtnPrimary, D2D1::RectF(w - 208.0f, by, w - 24.0f, by + 36.0f),
                       m_installed
                           ? maci18n::T(L"Reinstall / Repair", L"R\u00e9installer", L"\u91cd\u65b0\u5b89\u88c5")
                           : maci18n::T(L"Install IslandShell", L"Installer IslandShell", L"\u5b89\u88c5 IslandShell"),
                       true);
        } else if (m_page == Page::Working) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.94f));
            rt->DrawTextW(m_statusText.c_str(), static_cast<UINT32>(m_statusText.size()),
                          m_fmtHead.Get(), D2D1::RectF(32.0f, 160.0f, w - 32.0f, 200.0f), br.Get());
            D2D1_RECT_F track{32.0f, 218.0f, w - 32.0f, 228.0f};
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.14f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(track, 5.0f, 5.0f), br.Get());
            D2D1_RECT_F fill{track.left, track.top, track.left + (track.right - track.left) * m_progress, track.bottom};
            br->SetColor(macui::GetThemeAccentD2D(m_theme, 0.95f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 5.0f, 5.0f), br.Get());
        } else if (m_page == Page::Done || m_page == Page::Error) {
            const bool isErr = (m_page == Page::Error);
            br->SetColor(isErr ? D2D1::ColorF(0.98f, 0.46f, 0.46f, 0.98f)
                               : D2D1::ColorF(0.32f, 0.90f, 0.48f, 0.98f));
            PCWSTR head = isErr
                ? maci18n::T(L"Action failed", L"\u00c9chec de l'op\u00e9ration", L"\u64cd\u4f5c\u5931\u8d25")
                : maci18n::T(L"Done!", L"Termin\u00e9 !", L"\u5b8c\u6210\uff01");
            rt->DrawTextW(head, static_cast<UINT32>(wcslen(head)), m_fmtHead.Get(),
                          D2D1::RectF(32.0f, 128.0f, w - 32.0f, 166.0f), br.Get());
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.85f));
            rt->DrawTextW(m_resultMsg.c_str(), static_cast<UINT32>(m_resultMsg.size()),
                          m_fmtCardBody.Get(), D2D1::RectF(32.0f, 174.0f, w - 32.0f, 260.0f), br.Get());

            const float by = h - 58.0f;
            if (!isErr && !m_wasUninstall) {
                DrawButton(rt, br.Get(), kBtnSignOut, D2D1::RectF(24.0f, by, 214.0f, by + 36.0f),
                           maci18n::T(L"Sign Out (Recommended)", L"Fermer la session", L"\u6ce8\u9500\u5e76\u91cd\u65b0\u767b\u5f55"),
                           true);
                DrawButton(rt, br.Get(), kBtnStartNow, D2D1::RectF(228.0f, by, 388.0f, by + 36.0f),
                           maci18n::T(L"Start Now", L"D\u00e9marrer maintenant", L"\u7acb\u5373\u542f\u52a8"),
                           false);
            }
            DrawButton(rt, br.Get(), kBtnDoneClose, D2D1::RectF(w - 144.0f, by, w - 24.0f, by + 36.0f),
                       maci18n::T(L"Close", L"Fermer", L"\u5173\u95ed"), isErr || m_wasUninstall);
        }

        m_surface.EndAndBlit(dstDc);
    }

    void OnClick(int id) {
        switch (id) {
            case kBtnClose:
            case kBtnDoneClose:
                PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                break;
            case kCardShell:
                m_selectedMode = macinstall::InstallMode::Shell;
                RequestRender();
                break;
            case kCardApp:
                m_selectedMode = macinstall::InstallMode::App;
                RequestRender();
                break;
            case kChkFinder:
                m_chkFinder = !m_chkFinder;
                RequestRender();
                break;
            case kChkTransparency:
                m_chkTransparency = !m_chkTransparency;
                RequestRender();
                break;
            case kBtnSrcAuto:
                m_updSettings.source = macupdater::UpdateSource::Auto;
                macupdater::SaveUpdaterSettings(m_updSettings);
                RequestRender();
                break;
            case kBtnSrcGitHub:
                m_updSettings.source = macupdater::UpdateSource::GitHub;
                macupdater::SaveUpdaterSettings(m_updSettings);
                RequestRender();
                break;
            case kBtnSrcGitCode:
                m_updSettings.source = macupdater::UpdateSource::GitCode;
                macupdater::SaveUpdaterSettings(m_updSettings);
                RequestRender();
                break;
            case kBtnPrimary:
                StartInstall();
                break;
            case kBtnSwitchMode: {
                std::wstring err;
                const auto target = (m_selectedMode != m_currentMode)
                    ? m_selectedMode
                    : (m_currentMode == macinstall::InstallMode::Shell
                           ? macinstall::InstallMode::App
                           : macinstall::InstallMode::Shell);
                if (macinstall::SwitchInstallMode(target, err)) {
                    m_currentMode = target;
                    m_selectedMode = target;
                    m_wasUninstall = false;
                    m_resultMsg = (target == macinstall::InstallMode::Shell)
                        ? maci18n::T(L"Switched to Shell Mode. Sign out to replace explorer.exe.",
                                     L"Mode Shell activ\u00e9. Fermez la session pour remplacer explorer.exe.",
                                     L"\u5df2\u5207\u6362\u4e3a Shell \u6a21\u5f0f\uff0c\u6ce8\u9500\u540e\u751f\u6548\u3002")
                        : maci18n::T(L"Switched to App Mode. Winlogon\\Shell restored.",
                                     L"Mode App activ\u00e9. Winlogon\\Shell restaur\u00e9.",
                                     L"\u5df2\u5207\u6362\u4e3a App \u6a21\u5f0f\uff0c\u5df2\u6062\u590d Winlogon\\Shell\u3002");
                    m_page = Page::Done;
                } else {
                    m_resultMsg = err;
                    m_page = Page::Error;
                }
                RequestRender();
                break;
            }
            case kBtnUninstall:
                StartUninstall();
                break;
            case kBtnSignOut:
                ShellExecuteW(nullptr, L"open", L"logoff.exe", nullptr, nullptr, SW_HIDE);
                PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                break;
            case kBtnStartNow: {
                std::wstring err;
                macinstall::LaunchInstalledMode(macinstall::GetProgramFilesInstallDir(), m_selectedMode, err);
                PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                break;
            }
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        SetupWindow* self = reinterpret_cast<SetupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = reinterpret_cast<SetupWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->m_hwnd = hwnd;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        if (macui::HandleOpenAnimUncloakMessage(hwnd, msg, wParam)) {
            self->RequestRender();
            return 0;
        }
        if (msg == self->m_themeMsg || msg == self->m_langMsg) {
            self->m_theme = macui::LoadGradientTheme();
            updaterui::ApplyAcrylicDialogBackdrop(hwnd, true);
            self->RequestRender();
            return 0;
        }

        switch (msg) {
            case WM_NCCALCSIZE:
                return 0;
            case WM_NCACTIVATE:
                return DefWindowProcW(hwnd, msg, wParam, static_cast<LPARAM>(-1));
            case WM_NCPAINT:
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_SETTINGCHANGE:
            case WM_POWERBROADCAST: {
                const bool isSettingRefresh = (msg == WM_SETTINGCHANGE) &&
                    (lParam == 0 ||
                     _wcsicmp(reinterpret_cast<PCWSTR>(lParam), L"ImmersiveColorSet") == 0 ||
                     wParam == SPI_SETHIGHCONTRAST);
                const bool isPowerRefresh = (msg == WM_POWERBROADCAST) && (wParam == PBT_APMPOWERSTATUSCHANGE);
                if (isSettingRefresh || isPowerRefresh) {
                    updaterui::ApplyAcrylicDialogBackdrop(hwnd, true);
                    self->RequestRender();
                }
                break;
            }
            case WM_DPICHANGED: {
                self->m_dpiScale = HIWORD(wParam) / 96.0f;
                const auto* prc = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(hwnd, nullptr, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                self->RequestRender();
                return 0;
            }
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                self->Paint(hdc);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_NCHITTEST: {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                const float x = ToDip(pt.x, self->m_dpiScale);
                const float y = ToDip(pt.y, self->m_dpiScale);
                if (y < 50.0f) {
                    for (const auto& h : self->m_hits) {
                        if (h.id == kBtnClose && PtInRectF(h.rc, x, y)) return HTCLIENT;
                    }
                    return HTCAPTION;
                }
                return HTCLIENT;
            }
            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                const float x = ToDip(GET_X_LPARAM(lParam), self->m_dpiScale);
                const float y = ToDip(GET_Y_LPARAM(lParam), self->m_dpiScale);
                int nid = 0;
                for (const auto& h : self->m_hits) {
                    if (PtInRectF(h.rc, x, y)) { nid = h.id; break; }
                }
                if (nid != self->m_hoverId) {
                    self->m_hoverId = nid;
                    self->RequestRender();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->m_hoverId != 0) {
                    self->m_hoverId = 0;
                    self->RequestRender();
                }
                return 0;
            case WM_LBUTTONUP: {
                const float x = ToDip(GET_X_LPARAM(lParam), self->m_dpiScale);
                const float y = ToDip(GET_Y_LPARAM(lParam), self->m_dpiScale);
                for (const auto& h : self->m_hits) {
                    if (PtInRectF(h.rc, x, y)) {
                        self->OnClick(h.id);
                        break;
                    }
                }
                return 0;
            }
            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
                return 0;
            case WM_SETUP_PROGRESS: {
                auto* payload = reinterpret_cast<std::pair<std::wstring, float>*>(lParam);
                if (payload) {
                    self->SetStatus(payload->first, payload->second);
                    delete payload;
                }
                return 0;
            }
            case WM_SETUP_DONE: {
                auto* res = reinterpret_cast<SetupResult*>(lParam);
                if (res) {
                    self->m_wasUninstall = res->wasUninstall;
                    self->m_resultMsg = res->message;
                    self->m_page = res->ok ? Page::Done : Page::Error;
                    if (res->ok && !res->wasUninstall) {
                        self->m_installed = true;
                        self->m_currentMode = res->mode;
                    }
                    delete res;
                    self->RequestRender();
                }
                return 0;
            }
            case WM_DESTROY:
                self->m_cancelFlag.store(true, std::memory_order_release);
                self->m_surface.Release();
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    float m_dpiScale = 1.0f;
    macui::GradientTheme m_theme{};
    UINT m_themeMsg = 0;
    UINT m_langMsg = 0;
    macupdater::UpdaterSettings m_updSettings{};
    bool m_installed = false;
    bool m_hasLocal = false;
    bool m_transparencyOff = false;
    bool m_chkFinder = true;
    bool m_chkTransparency = false;
    bool m_wasUninstall = false;
    macinstall::InstallMode m_currentMode = macinstall::InstallMode::None;
    macinstall::InstallMode m_selectedMode = macinstall::InstallMode::Shell;
    std::wstring m_exeDir;
    Page m_page = Page::Options;
    float m_progress = 0.0f;
    std::wstring m_statusText;
    std::wstring m_resultMsg;
    int m_hoverId = 0;
    std::vector<Hit> m_hits;
    std::atomic<bool> m_cancelFlag{false};
    std::thread m_worker;

    ComPtr<ID2D1Factory> m_d2d;
    ComPtr<IDWriteFactory> m_dwrite;
    macui::MacGlassSurface m_surface;
    ComPtr<IDWriteTextFormat> m_fmtTitle, m_fmtHead, m_fmtCardTitle, m_fmtCardBody;
    ComPtr<IDWriteTextFormat> m_fmtUi, m_fmtUiBold, m_fmtSmall, m_fmtBadge, m_fmtIcon;
};

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    macui::EnableMacDarkModeForApp();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (wcscmp(argv[i], L"--test-detect") == 0) {
                LocalFree(argv);
                int rc = RunTestDetect();
                CoUninitialize();
                return rc;
            }
        }
        LocalFree(argv);
    }

    SetupWindow win(hInst);
    int rc = win.Run();
    CoUninitialize();
    return rc;
}
