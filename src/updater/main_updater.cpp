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
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr PCWSTR kUpdaterClass = L"MacIslandDock_Updater";
constexpr UINT WM_APP_CHECK_DONE = WM_APP + 501;
constexpr UINT WM_APP_PREP_PROGRESS = WM_APP + 502;
constexpr UINT WM_APP_PREP_DONE = WM_APP + 503;

constexpr int kBtnClose = 1;
constexpr int kBtnSrcAuto = 10;
constexpr int kBtnSrcGitHub = 11;
constexpr int kBtnSrcGitCode = 12;
constexpr int kBtnAutoCheck = 15;
constexpr int kBtnCheckAgain = 20;
constexpr int kBtnSkip = 21;
constexpr int kBtnPrimary = 22;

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

std::wstring FormatMb(uint64_t bytes) {
    WCHAR buf[48]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buf;
}

void WriteTestLog(const std::wstring& logPath, const std::string& line) {
    if (!logPath.empty()) {
        HANDLE hf = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            WriteFile(hf, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
            WriteFile(hf, "\n", 1, &wr, nullptr);
            CloseHandle(hf);
        }
    }
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
        WriteFile(out, "\n", 1, &wr, nullptr);
    }
}

std::string WideToUtf8Simple(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

int RunCliTests(int argc, LPWSTR* argv) {
    std::wstring logPath;
    std::wstring srcStr = L"auto";
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--log") == 0 && i + 1 < argc) logPath = argv[++i];
        else if (wcscmp(argv[i], L"--source") == 0 && i + 1 < argc) srcStr = argv[++i];
    }
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--test-sha256") == 0 && i + 1 < argc) {
            std::wstring hex;
            if (!macupdater::ComputeFileSha256Hex(argv[i + 1], hex)) {
                WriteTestLog(logPath, "ERR sha256_failed");
                return 10;
            }
            WriteTestLog(logPath, "OK sha256 " + WideToUtf8Simple(hex));
            return 0;
        }
        if (wcscmp(argv[i], L"--test-check") == 0) {
            macupdater::UpdateSource src = macupdater::UpdateSource::Auto;
            if (_wcsicmp(srcStr.c_str(), L"github") == 0) src = macupdater::UpdateSource::GitHub;
            else if (_wcsicmp(srcStr.c_str(), L"gitcode") == 0) src = macupdater::UpdateSource::GitCode;
            const auto info = macupdater::CheckLatestRelease(src);
            if (!info.ok) {
                WriteTestLog(logPath, "ERR update_check " + WideToUtf8Simple(info.error));
                return 20;
            }
            const bool newer = macupdater::IsNewerVersion(info.version, ISLANDSHELL_VERSION);
            char buf[1024]{};
            std::snprintf(buf, sizeof(buf),
                          "OK update_check current=%s remote=%s newer=%d source=%s sha256_len=%zu size=%llu zip_url=%s",
                          WideToUtf8Simple(ISLANDSHELL_VERSION).c_str(),
                          WideToUtf8Simple(info.version).c_str(),
                          newer ? 1 : 0,
                          WideToUtf8Simple(info.sourceName).c_str(),
                          info.expectedSha256.size(),
                          static_cast<unsigned long long>(info.zipSize),
                          WideToUtf8Simple(info.zipUrl).c_str());
            WriteTestLog(logPath, buf);
            return 0;
        }
    }
    return -1;
}

class UpdaterWindow {
public:
    explicit UpdaterWindow(HINSTANCE hInst, const macupdater::ReleaseInfo* preloaded = nullptr)
        : m_hInst(hInst) {
        m_settings = macupdater::LoadUpdaterSettings();
        m_theme = macui::LoadGradientTheme();
        m_themeMsg = macui::GetGradientThemeChangedMessage();
        m_langMsg = maci18n::GetLangChangedMessage();
        m_surface.preferSoftware = true;
        if (preloaded && preloaded->ok) {
            m_info = *preloaded;
            m_state = macupdater::IsNewerVersion(m_info.version, ISLANDSHELL_VERSION)
                          ? State::UpdateAvailable
                          : State::UpToDate;
        }
    }

    ~UpdaterWindow() {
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
        wc.lpszClassName = kUpdaterClass;
        RegisterClassExW(&wc);

        POINT cur{};
        GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
        m_dpiScale = GetDpiScaleForMonitor(mon);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);

        const int ww = ScalePx(540.0f, m_dpiScale);
        const int wh = ScalePx(390.0f, m_dpiScale);
        const int wx = (mi.rcWork.left + mi.rcWork.right - ww) / 2;
        const int wy = (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;

        m_hwnd = CreateWindowExW(
            WS_EX_APPWINDOW, kUpdaterClass,
            maci18n::T(L"IslandShell Updater",
                       L"Mise \u00e0 jour IslandShell",
                       L"IslandShell \u66f4\u65b0"),
            WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
            wx, wy, ww, wh, nullptr, nullptr, m_hInst, this);
        if (!m_hwnd) return 2;

        updaterui::ApplyAcrylicDialogBackdrop(m_hwnd, false);
        ShowWindow(m_hwnd, SW_SHOW);
        UpdateWindow(m_hwnd);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(m_hwnd);

        if (m_state == State::Checking) {
            StartCheck();
        } else {
            RequestRender();
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    enum class State { Checking, UpToDate, UpdateAvailable, Downloading, Verifying, Extracting, Error };
    struct BtnHit { int id; D2D1_RECT_F rc; };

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
        mk(m_fmtTitle, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtHead, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 16.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtUi, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtUiBold, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        mk(m_fmtSmall, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        mk(m_fmtNotes, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        if (m_fmtNotes) m_fmtNotes->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        mk(m_fmtIcon, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 13.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        return true;
    }

    void StartCheck() {
        if (m_worker.joinable()) m_worker.join();
        m_cancelFlag.store(false, std::memory_order_release);
        m_state = State::Checking;
        m_errorMsg.clear();
        const macupdater::UpdateSource src = m_settings.source;
        HWND hwnd = m_hwnd;
        m_worker = std::thread([this, src, hwnd]() {
            macupdater::ReleaseInfo info = macupdater::CheckLatestRelease(src);
            macupdater::TouchLastCheckUtcNow();
            {
                std::lock_guard<std::mutex> lock(m_mu);
                m_pendingInfo = std::move(info);
            }
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_CHECK_DONE, 0, 0);
        });
        RequestRender();
    }

    void StartDownloadAndApply() {
        if (m_worker.joinable()) m_worker.join();
        m_cancelFlag.store(false, std::memory_order_release);
        m_state = State::Downloading;
        m_progress = 0.0f;
        m_doneBytes = 0;
        m_totalBytes = m_info.zipSize;
        const macupdater::ReleaseInfo info = m_info;
        HWND hwnd = m_hwnd;
        m_worker = std::thread([this, info, hwnd]() {
            std::wstring pkgDir, err;
            const bool ok = macupdater::DownloadAndPrepareUpdate(
                info, m_cancelFlag,
                [this, hwnd](macupdater::PrepareStage st, float p, uint64_t done, uint64_t total) {
                    {
                        std::lock_guard<std::mutex> lock(m_mu);
                        m_prepStage = st;
                        m_progress = p;
                        m_doneBytes = done;
                        m_totalBytes = total;
                    }
                    if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_PREP_PROGRESS, 0, 0);
                },
                pkgDir, err);
            {
                std::lock_guard<std::mutex> lock(m_mu);
                m_prepOk = ok;
                m_prepPkgDir = std::move(pkgDir);
                m_prepErr = std::move(err);
            }
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_APP_PREP_DONE, 0, 0);
        });
        RequestRender();
    }

    void RequestRender() {
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Paint(HDC dstDc) {
        if (!m_hwnd || !m_d2d || !dstDc) return;
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        const int pxW = std::max(1L, cr.right - cr.left);
        const int pxH = std::max(1L, cr.bottom - cr.top);
        const float w = ToDip(pxW, m_dpiScale);
        const float h = ToDip(pxH, m_dpiScale);

        ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale, true);
        if (!rt) return;

        updaterui::DrawAcrylicDialogBackdrop(rt, w, h, m_theme);

        ComPtr<ID2D1SolidColorBrush> textBr, mutedBr, cardBr, pillBr, hoverBr, accentBr, borderBr, pillBorderBr, divBr, greenBr, redBr, closeHoverBr;
        rt->CreateSolidColorBrush(macui::kTextPrimaryD2D(), &textBr);
        rt->CreateSolidColorBrush(macui::kTextSecondaryD2D(), &mutedBr);
        rt->CreateSolidColorBrush(updaterui::kCardFill(), &cardBr);
        rt->CreateSolidColorBrush(updaterui::kPillFill(), &pillBr);
        rt->CreateSolidColorBrush(updaterui::kPillHover(), &hoverBr);
        rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, 1.0f), &accentBr);
        rt->CreateSolidColorBrush(updaterui::kCardBorder(), &borderBr);
        rt->CreateSolidColorBrush(updaterui::kPillBorder(), &pillBorderBr);
        rt->CreateSolidColorBrush(updaterui::kDivider(), &divBr);
        rt->CreateSolidColorBrush(macui::kMemGreenD2D(), &greenBr);
        rt->CreateSolidColorBrush(macui::kDangerRedD2D(), &redBr);
        rt->CreateSolidColorBrush(updaterui::kCloseHover(), &closeHoverBr);

        m_btns.clear();

        // Header (44 DIP)
        const std::wstring title = maci18n::T(L"IslandShell Updater",
                                              L"Mise \u00e0 jour IslandShell",
                                              L"IslandShell \u66f4\u65b0");
        rt->DrawText(title.c_str(), static_cast<UINT32>(title.size()), m_fmtTitle.Get(),
                     D2D1::RectF(20.0f, 0, 260.0f, 44.0f), textBr.Get());

        const std::wstring curVer = L"v" ISLANDSHELL_VERSION;
        D2D1_RECT_F verPill{226.0f, 11.0f, 290.0f, 33.0f};
        rt->FillRoundedRectangle(D2D1::RoundedRect(verPill, 7.0f, 7.0f), pillBr.Get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(verPill, 7.0f, 7.0f), pillBorderBr.Get(), 1.0f);
        rt->DrawText(curVer.c_str(), static_cast<UINT32>(curVer.size()), m_fmtUiBold.Get(), verPill, mutedBr.Get());

        D2D1_RECT_F closeRc{w - 42.0f, 8.0f, w - 14.0f, 36.0f};
        m_btns.push_back({kBtnClose, closeRc});
        const bool closeHot = (m_hoverBtn == kBtnClose);
        if (closeHot) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(closeRc, 6.0f, 6.0f), closeHoverBr.Get());
        }
        WCHAR xg = 0xE711;
        rt->DrawText(&xg, 1, m_fmtIcon.Get(), closeRc, closeHot ? textBr.Get() : mutedBr.Get());

        rt->DrawLine(D2D1::Point2F(20.0f, 44.0f), D2D1::Point2F(w - 20.0f, 44.0f), divBr.Get(), 1.0f);

        // Source & auto-check bar
        const float stripY = 52.0f;
        const float segH = 28.0f;
        auto drawPill = [&](int id, const D2D1_RECT_F& rc, PCWSTR lbl, bool active, bool accentFill = false, bool disabled = false) {
            if (!disabled) m_btns.push_back({id, rc});
            const bool hot = (!disabled && m_hoverBtn == id);
            ComPtr<ID2D1SolidColorBrush> br;
            if (active && accentFill) {
                rt->CreateSolidColorBrush(macui::GetThemeAccentD2D(m_theme, hot ? 0.96f : 0.85f), &br);
            } else if (disabled) {
                rt->CreateSolidColorBrush(updaterui::kPillDisabled(), &br);
            } else if (active) {
                rt->CreateSolidColorBrush(updaterui::kPillActive(), &br);
            } else if (hot) {
                rt->CreateSolidColorBrush(updaterui::kPillHover(), &br);
            } else {
                rt->CreateSolidColorBrush(updaterui::kPillFill(), &br);
            }
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 8.0f, 8.0f);
            rt->FillRoundedRectangle(rr, br.Get());
            if (!(active && accentFill)) {
                rt->DrawRoundedRectangle(rr, pillBorderBr.Get(), 1.0f);
            }
            rt->DrawText(lbl, static_cast<UINT32>(wcslen(lbl)), active ? m_fmtUiBold.Get() : m_fmtUi.Get(),
                         rc, disabled ? mutedBr.Get() : textBr.Get());
        };

        const bool busy = (m_state == State::Downloading || m_state == State::Verifying || m_state == State::Extracting);
        drawPill(kBtnSrcAuto, D2D1::RectF(20.0f, stripY, 90.0f, stripY + segH),
                 maci18n::T(L"Auto", L"Auto", L"\u81ea\u52a8"),
                 m_settings.source == macupdater::UpdateSource::Auto, true, busy);
        drawPill(kBtnSrcGitHub, D2D1::RectF(96.0f, stripY, 174.0f, stripY + segH),
                 L"GitHub", m_settings.source == macupdater::UpdateSource::GitHub, true, busy);
        drawPill(kBtnSrcGitCode, D2D1::RectF(180.0f, stripY, 286.0f, stripY + segH),
                 maci18n::T(L"GitCode (CN)", L"GitCode (CN)", L"GitCode \u56fd\u5185"),
                 m_settings.source == macupdater::UpdateSource::GitCode, true, busy);

        drawPill(kBtnAutoCheck, D2D1::RectF(w - 150.0f, stripY, w - 20.0f, stripY + segH),
                 m_settings.autoCheck
                     ? maci18n::T(L"\u2713 Daily check", L"\u2713 V\u00e9rif. / jour", L"\u2713 \u6bcf\u65e5\u68c0\u67e5")
                     : maci18n::T(L"Daily check off", L"V\u00e9rif. manuelle", L"\u624b\u52a8\u68c0\u67e5"),
                 m_settings.autoCheck, false, false);

        // Main status card
        D2D1_RECT_F card{20.0f, 92.0f, w - 20.0f, h - 66.0f};
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), cardBr.Get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), borderBr.Get(), 1.0f);

        std::wstring headTxt, subTxt;
        ID2D1SolidColorBrush* headColor = textBr.Get();
        switch (m_state) {
            case State::Checking:
                headTxt = maci18n::T(L"Checking for updates\u2026",
                                     L"Recherche de mises \u00e0 jour\u2026",
                                     L"\u6b63\u5728\u68c0\u67e5\u66f4\u65b0\u2026");
                subTxt = maci18n::T(L"Contacting GitHub / GitCode mirror\u2026",
                                    L"Connexion \u00e0 GitHub / miroir GitCode\u2026",
                                    L"\u6b63\u5728\u8fde\u63a5 GitHub / GitCode \u955c\u50cf\u2026");
                break;
            case State::UpToDate:
                headTxt = maci18n::T(L"You're up to date!",
                                     L"Vous \u00eates \u00e0 jour !",
                                     L"\u5df2\u662f\u6700\u65b0\u7248\u672c");
                headColor = greenBr.Get();
                subTxt = m_info.sourceName + L"  \u00B7  v" + m_info.version;
                break;
            case State::UpdateAvailable:
                headTxt = maci18n::T(L"Update available: v",
                                     L"Mise \u00e0 jour disponible : v",
                                     L"\u53d1\u73b0\u65b0\u7248\u672c\uff1av") + m_info.version;
                subTxt = m_info.sourceName + L"  \u00B7  " + FormatMb(m_info.zipSize);
                break;
            case State::Downloading:
                headTxt = maci18n::T(L"Downloading v", L"T\u00e9l\u00e9chargement v", L"\u6b63\u5728\u4e0b\u8f7d v") + m_info.version + L"\u2026";
                subTxt = FormatMb(m_doneBytes) + L" / " + FormatMb(m_totalBytes > 0 ? m_totalBytes : m_doneBytes);
                break;
            case State::Verifying:
                headTxt = maci18n::T(L"Verifying SHA-256 signature\u2026",
                                     L"V\u00e9rification SHA-256\u2026",
                                     L"\u6b63\u5728\u6821\u9a8c SHA-256\u2026");
                subTxt = m_info.sourceName;
                break;
            case State::Extracting:
                headTxt = maci18n::T(L"Extracting update package\u2026",
                                     L"Extraction de la mise \u00e0 jour\u2026",
                                     L"\u6b63\u5728\u89e3\u538b\u66f4\u65b0\u5305\u2026");
                subTxt = maci18n::T(L"Applying will start momentarily.",
                                    L"L'installation va d\u00e9marrer.",
                                    L"\u5373\u5c06\u5f00\u59cb\u5b89\u88c5\u3002");
                break;
            case State::Error:
                headTxt = maci18n::T(L"Update failed", L"\u00c9chec de la mise \u00e0 jour", L"\u66f4\u65b0\u5931\u8d25");
                headColor = redBr.Get();
                subTxt = m_errorMsg;
                break;
        }

        rt->DrawText(headTxt.c_str(), static_cast<UINT32>(headTxt.size()), m_fmtHead.Get(),
                     D2D1::RectF(card.left + 16.0f, card.top + 12.0f, card.right - 16.0f, card.top + 42.0f),
                     headColor);
        rt->DrawText(subTxt.c_str(), static_cast<UINT32>(subTxt.size()), m_fmtSmall.Get(),
                     D2D1::RectF(card.left + 16.0f, card.top + 42.0f, card.right - 16.0f, card.top + 64.0f),
                     mutedBr.Get());

        if (!m_info.notes.empty() && (m_state == State::UpdateAvailable || m_state == State::UpToDate)) {
            rt->DrawText(m_info.notes.c_str(), static_cast<UINT32>(m_info.notes.size()), m_fmtNotes.Get(),
                         D2D1::RectF(card.left + 16.0f, card.top + 70.0f, card.right - 16.0f, card.bottom - 14.0f),
                         mutedBr.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (busy) {
            D2D1_RECT_F pbBg{card.left + 16.0f, card.top + 96.0f, card.right - 16.0f, card.top + 106.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbBg, 5.0f, 5.0f), hoverBr.Get());
            D2D1_RECT_F pbFg{pbBg.left, pbBg.top, pbBg.left + (pbBg.right - pbBg.left) * std::clamp(m_progress, 0.0f, 1.0f), pbBg.bottom};
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbFg, 5.0f, 5.0f), accentBr.Get());
        }

        // Footer buttons
        const float by = h - 48.0f;
        const float bh = 32.0f;
        drawPill(kBtnCheckAgain, D2D1::RectF(20.0f, by, 136.0f, by + bh),
                 maci18n::T(L"Check Again", L"Rev\u00e9rifier", L"\u91cd\u65b0\u68c0\u67e5"),
                 false, false, busy || m_state == State::Checking);

        if (m_state == State::UpdateAvailable) {
            drawPill(kBtnSkip, D2D1::RectF(w - 266.0f, by, w - 164.0f, by + bh),
                     maci18n::T(L"Skip", L"Ignorer", L"\u8df3\u8fc7"), false, false, false);
            drawPill(kBtnPrimary, D2D1::RectF(w - 154.0f, by, w - 20.0f, by + bh),
                     maci18n::T(L"Update Now", L"Mettre \u00e0 jour", L"\u7acb\u5373\u66f4\u65b0"),
                     true, true, false);
        } else if (m_state == State::Downloading) {
            drawPill(kBtnPrimary, D2D1::RectF(w - 134.0f, by, w - 20.0f, by + bh),
                     maci18n::T(L"Cancel", L"Annuler", L"\u53d6\u6d88"), false, false, false);
        }

        m_surface.EndAndBlit(dstDc);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        UpdaterWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<UpdaterWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->m_hwnd = hwnd;
        } else {
            self = reinterpret_cast<UpdaterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (macui::HandleOpenAnimUncloakMessage(hwnd, msg, wp)) {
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
                return DefWindowProcW(hwnd, msg, wp, static_cast<LPARAM>(-1));
            case WM_NCPAINT:
                return 0;
            case WM_SETTINGCHANGE:
            case WM_POWERBROADCAST: {
                const bool isSettingRefresh = (msg == WM_SETTINGCHANGE) &&
                    (lp == 0 ||
                     _wcsicmp(reinterpret_cast<PCWSTR>(lp), L"ImmersiveColorSet") == 0 ||
                     wp == SPI_SETHIGHCONTRAST);
                const bool isPowerRefresh = (msg == WM_POWERBROADCAST) && (wp == PBT_APMPOWERSTATUSCHANGE);
                if (isSettingRefresh || isPowerRefresh) {
                    updaterui::ApplyAcrylicDialogBackdrop(hwnd, true);
                    self->RequestRender();
                }
                break;
            }
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                self->Paint(hdc);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_DPICHANGED: {
                self->m_dpiScale = HIWORD(wp) / 96.0f;
                const auto* prc = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                self->RequestRender();
                return 0;
            }
            case WM_APP_CHECK_DONE: {
                if (self->m_worker.joinable()) self->m_worker.join();
                std::lock_guard<std::mutex> lock(self->m_mu);
                self->m_info = self->m_pendingInfo;
                if (!self->m_info.ok) {
                    self->m_state = State::Error;
                    self->m_errorMsg = self->m_info.error;
                } else if (macupdater::IsNewerVersion(self->m_info.version, ISLANDSHELL_VERSION)) {
                    self->m_state = State::UpdateAvailable;
                } else {
                    self->m_state = State::UpToDate;
                }
                self->RequestRender();
                return 0;
            }
            case WM_APP_PREP_PROGRESS: {
                std::lock_guard<std::mutex> lock(self->m_mu);
                if (self->m_prepStage == macupdater::PrepareStage::Downloading) self->m_state = State::Downloading;
                else if (self->m_prepStage == macupdater::PrepareStage::Verifying) self->m_state = State::Verifying;
                else self->m_state = State::Extracting;
                self->RequestRender();
                return 0;
            }
            case WM_APP_PREP_DONE: {
                if (self->m_worker.joinable()) self->m_worker.join();
                bool ok = false;
                std::wstring pkgDir, err;
                {
                    std::lock_guard<std::mutex> lock(self->m_mu);
                    ok = self->m_prepOk;
                    pkgDir = self->m_prepPkgDir;
                    err = self->m_prepErr;
                }
                if (!ok) {
                    self->m_state = State::Error;
                    self->m_errorMsg = err;
                    self->RequestRender();
                    return 0;
                }
                const std::wstring installDir = macupdater::DetectInstallDir();
                const bool isPortable = !macupdater::IsProgramFilesInstallDir(installDir);
                std::wstring launchErr;
                if (!macupdater::LaunchDetachedApply(pkgDir, installDir, isPortable, launchErr)) {
                    self->m_state = State::Error;
                    self->m_errorMsg = launchErr;
                    self->RequestRender();
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;
            }
            case WM_NCHITTEST: {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(hwnd, &pt);
                RECT cr{};
                GetClientRect(hwnd, &cr);
                if (ToDip(pt.y, self->m_dpiScale) < 44.0f &&
                    ToDip(pt.x, self->m_dpiScale) < ToDip(cr.right - cr.left, self->m_dpiScale) - 48.0f) {
                    return HTCAPTION;
                }
                return HTCLIENT;
            }
            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                const float dx = ToDip(GET_X_LPARAM(lp), self->m_dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->m_dpiScale);
                int hot = 0;
                for (const auto& b : self->m_btns) {
                    if (PtInRectF(b.rc, dx, dy)) { hot = b.id; break; }
                }
                if (hot != self->m_hoverBtn) {
                    self->m_hoverBtn = hot;
                    self->RequestRender();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->m_hoverBtn != 0) {
                    self->m_hoverBtn = 0;
                    self->RequestRender();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                const float dx = ToDip(GET_X_LPARAM(lp), self->m_dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->m_dpiScale);
                for (const auto& b : self->m_btns) {
                    if (!PtInRectF(b.rc, dx, dy)) continue;
                    switch (b.id) {
                        case kBtnClose:
                            self->m_cancelFlag.store(true, std::memory_order_release);
                            DestroyWindow(hwnd);
                            break;
                        case kBtnSrcAuto:
                            self->m_settings.source = macupdater::UpdateSource::Auto;
                            macupdater::SaveUpdaterSettings(self->m_settings);
                            self->StartCheck();
                            break;
                        case kBtnSrcGitHub:
                            self->m_settings.source = macupdater::UpdateSource::GitHub;
                            macupdater::SaveUpdaterSettings(self->m_settings);
                            self->StartCheck();
                            break;
                        case kBtnSrcGitCode:
                            self->m_settings.source = macupdater::UpdateSource::GitCode;
                            macupdater::SaveUpdaterSettings(self->m_settings);
                            self->StartCheck();
                            break;
                        case kBtnAutoCheck:
                            self->m_settings.autoCheck = !self->m_settings.autoCheck;
                            macupdater::SaveUpdaterSettings(self->m_settings);
                            self->RequestRender();
                            break;
                        case kBtnCheckAgain:
                            self->StartCheck();
                            break;
                        case kBtnSkip:
                            self->m_settings.skippedVersion = self->m_info.version;
                            macupdater::SaveUpdaterSettings(self->m_settings);
                            DestroyWindow(hwnd);
                            break;
                        case kBtnPrimary:
                            if (self->m_state == State::UpdateAvailable) {
                                self->StartDownloadAndApply();
                            } else if (self->m_state == State::Downloading) {
                                self->m_cancelFlag.store(true, std::memory_order_release);
                            }
                            break;
                    }
                    return 0;
                }
                return 0;
            }
            case WM_KEYDOWN:
                if (wp == VK_ESCAPE) DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                self->m_cancelFlag.store(true, std::memory_order_release);
                self->m_surface.Release();
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    macupdater::UpdaterSettings m_settings{};
    macui::GradientTheme m_theme{};
    UINT m_themeMsg = 0;
    UINT m_langMsg = 0;
    float m_dpiScale = 1.0f;

    State m_state = State::Checking;
    macupdater::ReleaseInfo m_info{};
    std::wstring m_errorMsg;
    float m_progress = 0.0f;
    uint64_t m_doneBytes = 0;
    uint64_t m_totalBytes = 0;

    std::mutex m_mu;
    macupdater::ReleaseInfo m_pendingInfo{};
    macupdater::PrepareStage m_prepStage = macupdater::PrepareStage::Downloading;
    bool m_prepOk = false;
    std::wstring m_prepPkgDir;
    std::wstring m_prepErr;
    std::atomic<bool> m_cancelFlag{false};
    std::thread m_worker;

    std::vector<BtnHit> m_btns;
    int m_hoverBtn = 0;

    ComPtr<ID2D1Factory> m_d2d;
    ComPtr<IDWriteFactory> m_dwrite;
    ComPtr<IDWriteTextFormat> m_fmtTitle;
    ComPtr<IDWriteTextFormat> m_fmtHead;
    ComPtr<IDWriteTextFormat> m_fmtUi;
    ComPtr<IDWriteTextFormat> m_fmtUiBold;
    ComPtr<IDWriteTextFormat> m_fmtSmall;
    ComPtr<IDWriteTextFormat> m_fmtNotes;
    ComPtr<IDWriteTextFormat> m_fmtIcon;
    macui::MacGlassSurface m_surface;
};

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    macui::EnableMacDarkModeForApp();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool quietMode = false;
    if (argv && argc > 1) {
        const int testRc = RunCliTests(argc, argv);
        if (testRc >= 0) {
            LocalFree(argv);
            OleUninitialize();
            return testRc;
        }
        for (int i = 1; i < argc; i++) {
            if (wcscmp(argv[i], L"--apply") == 0 && i + 2 < argc) {
                const std::wstring pkgDir = argv[i + 1];
                const std::wstring installDir = argv[i + 2];
                bool isPortable = false;
                for (int j = 1; j < argc; j++) {
                    if (wcscmp(argv[j], L"--portable") == 0) isPortable = true;
                }
                LocalFree(argv);
                const int rc = macupdater::RunDetachedApply(pkgDir, installDir, isPortable);
                OleUninitialize();
                return rc;
            }
            if (wcscmp(argv[i], L"--check-quiet") == 0) {
                quietMode = true;
            }
        }
        LocalFree(argv);
    } else if (argv) {
        LocalFree(argv);
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\MacIslandDock_MacUpdater_SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        OleUninitialize();
        return 0;
    }

    macupdater::ReleaseInfo preloaded{};
    const macupdater::ReleaseInfo* prePtr = nullptr;
    if (quietMode) {
        if (!macupdater::ShouldRunQuietAutoCheck()) {
            if (mutex) CloseHandle(mutex);
            OleUninitialize();
            return 0;
        }
        const auto settings = macupdater::LoadUpdaterSettings();
        preloaded = macupdater::CheckLatestRelease(settings.source);
        macupdater::TouchLastCheckUtcNow();
        if (!preloaded.ok ||
            !macupdater::IsNewerVersion(preloaded.version, ISLANDSHELL_VERSION) ||
            (!settings.skippedVersion.empty() &&
             macupdater::CompareVersions(preloaded.version, settings.skippedVersion) == 0)) {
            if (mutex) CloseHandle(mutex);
            OleUninitialize();
            return 0;
        }
        prePtr = &preloaded;
    }

    int exitCode = 0;
    {
        UpdaterWindow wnd(hInst, prePtr);
        exitCode = wnd.Run();
    }

    if (mutex) CloseHandle(mutex);
    OleUninitialize();
    return exitCode;
}
