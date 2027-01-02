#include "island_notify_bubble.h"
#include "hyper_glass.h"
#include "mac_gradient_theme.h"
#include "mac_i18n.h"
#include "mac_ui_theme.h"
#include "shared_shell_gpu.h"

#include <d2d1_1.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <imm.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace island_bubble {
namespace {

constexpr PCWSTR kBubbleClassName = L"MacIslandDock_NotifyBubble";

constexpr UINT_PTR kTimerAnim = 1;
constexpr UINT_PTR kTimerHide = 2;
constexpr UINT_PTR kTimerCaret = 3;
constexpr UINT_PTR kTimerFlash = 4;

// Fixed DComp canvas so drop-in and Reply expansion do 0 HWND/swapchain resizes (zero flash!).
constexpr float kWidthDip = 376.0f;
constexpr float kCanvasHeightDip = 148.0f;
constexpr float kBaseHeightDip = 82.0f;
constexpr float kExpandedHeightDip = 130.0f;
constexpr float kCornerRadiusDip = 22.0f;
constexpr float kGapFromPillDip = 10.0f;
constexpr float kSlideOffsetDip = 14.0f;
constexpr float kWorkMarginDip = 12.0f;
constexpr float kTopPadDip = 4.0f;

constexpr int kHitCard = 1;
constexpr int kHitReplyBtn = 2;
constexpr int kHitMuteBtn = 3;
constexpr int kHitCloseBtn = 4;
constexpr int kHitInput = 5;
constexpr int kHitSendBtn = 6;
constexpr int kHitNextBadge = 7;

constexpr WCHAR kGlyphSend = 0xE724;
constexpr WCHAR kGlyphMuteBell = 0xE7ED;
constexpr WCHAR kGlyphReply = 0xE97A;
constexpr WCHAR kGlyphBell = 0xEA8F;

inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline int ScalePx(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

inline float ToDip(int px, float scale) {
    return static_cast<float>(px) / std::max(0.5f, scale);
}

std::wstring ToLowerCopy(std::wstring s) {
    for (auto& ch : s) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<WCHAR>(ch - L'A' + L'a');
    }
    return s;
}

float GetDpiScaleForMonitor(HMONITOR mon) {
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return static_cast<float>(dx) / 96.0f;
    }
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return static_cast<float>(std::max(96, dpi)) / 96.0f;
}

bool StepSpring(double& pos, double& vel, double target, double freq, double damping, double dt) {
    const double disp = pos - target;
    const double force = -freq * freq * disp - 2.0 * damping * freq * vel;
    vel += force * dt;
    pos += vel * dt;
    if (std::fabs(pos - target) < 0.001 && std::fabs(vel) < 0.005) {
        pos = target;
        vel = 0.0;
        return false;
    }
    return true;
}

std::wstring ReadClipboardText() {
    std::wstring out;
    if (!OpenClipboard(nullptr)) return out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            out = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

bool WriteClipboardText(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    if (void* dst = GlobalLock(mem)) {
        memcpy(dst, text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    } else {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

void SendKeyComboCtrlV() {
    INPUT in[4]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_CONTROL;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = 'V';
    in[2].type = INPUT_KEYBOARD;
    in[2].ki.wVk = 'V';
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD;
    in[3].ki.wVk = VK_CONTROL;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

void SendKeyEnter() {
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_RETURN;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = VK_RETURN;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

std::wstring GetProcessBaseNameForHwnd(HWND hwnd) {
    if (!hwnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    WCHAR path[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(path);
    std::wstring name;
    if (QueryFullProcessImageNameW(proc, 0, path, &len) && len > 0) {
        PCWSTR base = PathFindFileNameW(path);
        name = ToLowerCopy(base ? base : path);
    }
    CloseHandle(proc);
    return name;
}

std::vector<std::wstring> ExpectedExesForAppId(const std::wstring& appId) {
    const std::wstring low = ToLowerCopy(appId);
    if (low.find(L"weixin") != std::wstring::npos || low.find(L"wechat") != std::wstring::npos) {
        return {L"weixin.exe", L"wechat.exe"};
    }
    if (low == L"qq" || low.find(L"qq.exe") != std::wstring::npos || low.find(L"qqnt") != std::wstring::npos) {
        return {L"qq.exe"};
    }
    if (low.find(L"discord") != std::wstring::npos) {
        return {L"discord.exe"};
    }
    if (low.find(L"telegram") != std::wstring::npos) {
        return {L"telegram.exe"};
    }
    if (low.find(L"whatsapp") != std::wstring::npos) {
        return {L"whatsapp.exe", L"whatsappdesktop.exe"};
    }
    if (low.find(L"wxwork") != std::wstring::npos) {
        return {L"wxwork.exe"};
    }
    if (low.find(L"dingtalk") != std::wstring::npos) {
        return {L"dingtalk.exe"};
    }
    if (low.find(L"kook") != std::wstring::npos) {
        return {L"kook.exe"};
    }
    if (low.find(L"teams") != std::wstring::npos) {
        return {L"ms-teams.exe", L"teams.exe"};
    }
    if (low.find(L"slack") != std::wstring::npos) {
        return {L"slack.exe"};
    }
    if (low.find(L"signal") != std::wstring::npos) {
        return {L"signal.exe"};
    }
    if (low.find(L"line") != std::wstring::npos) {
        return {L"line.exe"};
    }
    PCWSTR base = PathFindFileNameW(low.c_str());
    if (base && wcsstr(base, L".exe")) {
        return {base};
    }
    return {};
}

bool MatchesExpectedExe(const std::wstring& exeName, const std::vector<std::wstring>& expected) {
    if (exeName.empty() || expected.empty()) return false;
    for (const auto& e : expected) {
        if (exeName == e) return true;
    }
    return false;
}

bool IsSafeProtocolUri(const std::wstring& uri) {
    const size_t colon = uri.find(L':');
    if (colon == std::wstring::npos || colon < 2) return false;
    if (_wcsnicmp(uri.c_str(), L"file:", 5) == 0) return false;
    for (size_t i = 0; i < colon; ++i) {
        const WCHAR c = uri[i];
        if (!(iswalnum(c) || c == L'+' || c == L'-' || c == L'.')) return false;
    }
    return true;
}

void DispatchChatAppReplyAsync(BubbleNotification notif,
                               std::wstring replyText,
                               std::function<void(const BubbleNotification&)> onOpen) {
    std::thread([notif = std::move(notif), replyText = std::move(replyText), onOpen = std::move(onOpen)]() mutable {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const std::vector<std::wstring> expected = ExpectedExesForAppId(notif.appId);
        const std::wstring savedClip = ReadClipboardText();

        AllowSetForegroundWindow(ASFW_ANY);
        if (!notif.launchArgs.empty() && notif.launchType == L"protocol" &&
            IsSafeProtocolUri(notif.launchArgs)) {
            ShellExecuteW(nullptr, L"open", notif.launchArgs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (onOpen) {
            onOpen(notif);
        }

        // Strict safety guard: ONLY paste + Enter if GetForegroundWindow() belongs to the target chat exe.
        bool matched = false;
        const ULONGLONG deadline = GetTickCount64() + 1000ULL;
        while (GetTickCount64() < deadline) {
            const HWND fg = GetForegroundWindow();
            if (fg && MatchesExpectedExe(GetProcessBaseNameForHwnd(fg), expected)) {
                matched = true;
                break;
            }
            Sleep(30);
        }

        if (matched) {
            Sleep(140);
            if (MatchesExpectedExe(GetProcessBaseNameForHwnd(GetForegroundWindow()), expected)) {
                if (WriteClipboardText(replyText)) {
                    SendKeyComboCtrlV();
                    Sleep(70);
                    SendKeyEnter();
                    Sleep(350);
                    if (!savedClip.empty()) {
                        WriteClipboardText(savedClip);
                    }
                }
            }
        } else {
            WriteClipboardText(replyText);
        }

        if (SUCCEEDED(comHr)) {
            CoUninitialize();
        }
    }).detach();
}

}  // namespace

bool IsKnownChatApp(const std::wstring& appId) {
    if (appId.empty()) return false;
    const std::wstring low = ToLowerCopy(appId);
    static constexpr PCWSTR kChatTokens[] = {
        L"weixin", L"wechat", L"wxwork", L"dingtalk",
        L"discord", L"telegram", L"whatsapp", L"kook",
        L"ms-teams", L"teams", L"slack", L"signal",
        L"line.exe", L"\\line",
    };
    if (low == L"qq" || low.find(L"\\qq.exe") != std::wstring::npos ||
        low.find(L"qq.exe") != std::wstring::npos || low.find(L"qqnt") != std::wstring::npos) {
        return true;
    }
    for (PCWSTR tok : kChatTokens) {
        if (low.find(tok) != std::wstring::npos) return true;
    }
    return false;
}

struct NotifyBubbleHost::Impl {
    BubbleCallbacks cb;
    HWND hwnd = nullptr;
    UINT themeMsg = 0;
    UINT langMsg = 0;
    UINT hgReadyMsg = 0;
    bool classRegistered = false;

    macui::GradientTheme theme{};
    hyperglass::HyperGlassHost hyperGlass;
    int appliedBackdropMode = -1;
    D2D1_RECT_F lastHgClipPx{};

    // DirectComposition + D2D1 DeviceContext pipeline (single crisp SDF corner, zero DWMWCP_ROUND double-border!)
    SharedShellGpuHandles gpu{};
    uint32_t gpuGen = 0;
    ComPtr<ID2D1DeviceContext> d2dCtx;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID2D1Bitmap1> targetBmp;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual> dcompVisual;
    int surfW = 0;
    int surfH = 0;

    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;

    ComPtr<IDWriteTextFormat> fmtApp;
    ComPtr<IDWriteTextFormat> fmtTitle;
    ComPtr<IDWriteTextFormat> fmtBody;
    ComPtr<IDWriteTextFormat> fmtBtn;
    ComPtr<IDWriteTextFormat> fmtInput;
    ComPtr<IDWriteTextFormat> fmtIcon;
    ComPtr<IDWriteTextFormat> fmtIconSmall;

    ComPtr<ID2D1Bitmap> bmpAvatar;
    ComPtr<ID2D1Bitmap> bmpAppIcon;
    bool bmpDirty = true;

    bool hasCurrent = false;
    BubbleNotification current{};
    std::deque<BubbleNotification> queue;

    float dpiScale = 1.0f;
    bool atBottom = false;
    RECT anchorPill{};
    HMONITOR anchorMon = nullptr;
    POINT winPos{};
    SIZE winSize{};

    double animProgress = 0.0;
    double animVel = 0.0;
    double replyExpand = 0.0;
    double replyVel = 0.0;
    double hoverAlpha = 0.0;
    double hoverVel = 0.0;
    bool hiding = false;
    bool visible = false;
    bool animTimerOn = false;
    ULONGLONG lastTickMs = 0;

    bool hovered = false;
    int hoverHit = 0;
    bool typing = false;
    bool caretOn = true;
    std::wstring inputText;
    std::wstring imeComp;
    size_t caretPos = 0;
    size_t selAnchor = 0;
    float inputScrollX = 0.0f;

    std::wstring statusFlash;
    bool statusPositive = true;

    D2D1_RECT_F rcCard{};
    D2D1_RECT_F rcReplyBtn{};
    D2D1_RECT_F rcMuteBtn{};
    D2D1_RECT_F rcCloseBtn{};
    D2D1_RECT_F rcInput{};
    D2D1_RECT_F rcSendBtn{};
    D2D1_RECT_F rcNextBadge{};

    ~Impl() {
        Shutdown();
    }

    static void DestroyIconCopy(HICON& ic) {
        if (ic) {
            DestroyIcon(ic);
            ic = nullptr;
        }
    }

    void ClearNotifIcon(BubbleNotification& n) {
        DestroyIconCopy(n.appHicon);
    }

    void ReleaseGpuSurface() {
        bmpAvatar.Reset();
        bmpAppIcon.Reset();
        bmpDirty = true;
        if (d2dCtx) d2dCtx->SetTarget(nullptr);
        targetBmp.Reset();
        if (dcompVisual) dcompVisual->SetContent(nullptr);
        if (gpu.dcompDevice) gpu.dcompDevice->Commit();
        dcompVisual.Reset();
        dcompTarget.Reset();
        swapChain.Reset();
        d2dCtx.Reset();
        surfW = surfH = 0;
    }

    bool EnsureFactories() {
        if (!dwrite) {
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())))) {
                return false;
            }
        }
        if (!wic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(&wic));
        }
        auto makeFmt = [&](ComPtr<IDWriteTextFormat>& out, PCWSTR fam, DWRITE_FONT_WEIGHT wt,
                           float sz, DWRITE_TEXT_ALIGNMENT ha,
                           DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_NO_WRAP) {
            if (out) return;
            dwrite->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, sz, L"", &out);
            if (out) {
                out->SetTextAlignment(ha);
                out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                out->SetWordWrapping(wrap);
            }
        };
        makeFmt(fmtApp, macui::kFontUi, DWRITE_FONT_WEIGHT_MEDIUM, 11.0f, DWRITE_TEXT_ALIGNMENT_LEADING);
        makeFmt(fmtTitle, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        makeFmt(fmtBody, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.0f, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_WORD_WRAPPING_WRAP);
        if (fmtBody) {
            fmtBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> el;
            if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmtBody.Get(), &el))) {
                fmtBody->SetTrimming(&tr, el.Get());
            }
        }
        makeFmt(fmtBtn, macui::kFontUi, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        makeFmt(fmtInput, macui::kFontUi, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, DWRITE_TEXT_ALIGNMENT_LEADING);
        makeFmt(fmtIcon, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 14.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        makeFmt(fmtIconSmall, macui::kFontIcon, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (fmtTitle) {
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> el;
            if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmtTitle.Get(), &el))) {
                fmtTitle->SetTrimming(&tr, el.Get());
            }
        }
        return dwrite != nullptr;
    }

    bool EnsureWindow() {
        if (hwnd) return true;
        if (!EnsureFactories()) return false;
        themeMsg = macui::GetGradientThemeChangedMessage();
        langMsg = maci18n::GetLangChangedMessage();
        hgReadyMsg = hyperglass::HyperGlassHost::ReadyMessage();

        HINSTANCE hInst = GetModuleHandleW(nullptr);
        if (!classRegistered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = WndProc;
            wc.hInstance = hInst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kBubbleClassName;
            wc.hbrBackground = nullptr;
            RegisterClassExW(&wc);
            classRegistered = true;
        }
        hwnd = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kBubbleClassName, L"",
            WS_POPUP,
            0, 0, 376, 148,
            nullptr, nullptr, hInst, this);
        if (!hwnd) return false;
        theme = macui::LoadGradientTheme();
        appliedBackdropMode = -1;
        return true;
    }

    bool EnsureDcompSurface(int wPx, int hPx) {
        if (!hwnd || wPx <= 4 || hPx <= 4) return false;
        if (!AcquireSharedShellGpu(gpu)) return false;
        if (gpuGen != gpu.generation) {
            ReleaseGpuSurface();
            gpuGen = gpu.generation;
        }
        if (d2dCtx && swapChain && targetBmp && dcompTarget && dcompVisual &&
            surfW == wPx && surfH == hPx) {
            return true;
        }

        ReleaseGpuSurface();

        if (FAILED(gpu.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx)) || !d2dCtx) {
            return false;
        }
        DXGI_SWAP_CHAIN_DESC1 scd{};
        scd.Width = static_cast<UINT>(wPx);
        scd.Height = static_cast<UINT>(hPx);
        scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.SampleDesc.Count = 1;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount = 2;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(gpu.dxgiFactory->CreateSwapChainForComposition(gpu.d3dDevice.Get(), &scd, nullptr, &swapChain)) ||
            !swapChain) {
            ReleaseGpuSurface();
            return false;
        }
        ComPtr<IDXGISurface> dxgiSurf;
        if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&dxgiSurf))) || !dxgiSurf) {
            ReleaseGpuSurface();
            return false;
        }
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f * dpiScale, 96.0f * dpiScale);
        if (FAILED(d2dCtx->CreateBitmapFromDxgiSurface(dxgiSurf.Get(), &bp, &targetBmp)) || !targetBmp) {
            ReleaseGpuSurface();
            return false;
        }
        if (FAILED(gpu.dcompDevice->CreateTargetForHwnd(hwnd, TRUE, &dcompTarget)) ||
            FAILED(gpu.dcompDevice->CreateVisual(&dcompVisual)) ||
            FAILED(dcompVisual->SetContent(swapChain.Get())) ||
            FAILED(dcompTarget->SetRoot(dcompVisual.Get()))) {
            ReleaseGpuSurface();
            return false;
        }
        gpu.dcompDevice->Commit();
        surfW = wPx;
        surfH = hPx;
        return true;
    }

    void ApplyBackdrop(bool forceRefresh = false) {
        if (!hwnd) return;
        const int mode = theme.transparencyEnabled ? theme.backdropMode : 0;
        const bool modeChanged = (mode != appliedBackdropMode);
        if (!forceRefresh && !modeChanged) return;
        appliedBackdropMode = mode;

        if (mode >= 2) {
            if (cb.onUpdateGlass) cb.onUpdateGlass(hwnd, winPos, winSize, {}, 0, 0, false);
            if (!hyperGlass.IsAttached()) {
                hyperGlass.Attach(hwnd, true);
            }
            lastHgClipPx = {};
            hyperGlass.SetCare(visible ? hyperglass::GlassCare::Front : hyperglass::GlassCare::Hidden);
        } else {
            if (hyperGlass.IsAttached()) {
                hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
                hyperGlass.Detach();
            }
        }
    }

    void SyncGlassUnderlay(const D2D1_RECT_F& cardDip, float alpha) {
        const int mode = theme.transparencyEnabled ? theme.backdropMode : 0;
        const D2D1_RECT_F cardPx{
            cardDip.left * dpiScale,
            cardDip.top * dpiScale,
            cardDip.right * dpiScale,
            cardDip.bottom * dpiScale,
        };
        const float radPx = kCornerRadiusDip * dpiScale;

        if (mode >= 2 && hyperGlass.IsAttached()) {
            if (std::fabs(cardPx.left - lastHgClipPx.left) > 0.5f ||
                std::fabs(cardPx.top - lastHgClipPx.top) > 0.5f ||
                std::fabs(cardPx.right - lastHgClipPx.right) > 0.5f ||
                std::fabs(cardPx.bottom - lastHgClipPx.bottom) > 0.5f) {
                lastHgClipPx = cardPx;
                hyperglass::HyperGlassParams hp{};
                hp.frost = theme.hgFrost;
                hp.refraction = theme.hgRefraction;
                hp.tint = theme.hgTint;
                hp.saturation = theme.hgSaturation;
                if (theme.backdropMode == 3) {
                    hyperglass::ApplyUltraGlassTuning(hp, theme);
                }
                const DWORD c = macui::GetThemeCanvasColorRef(theme);
                hp.tintRgb = ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
                hp.cornerRadiusPx = radPx;
                hp.freezeUnfocused = false;
                hp.useClipRect = true;
                hp.clipRectPx = cardPx;
                hyperGlass.SetParams(hp);
            }
        } else if (mode == 1 && cb.onUpdateGlass) {
            cb.onUpdateGlass(hwnd, winPos, winSize, cardPx, radPx, alpha, visible && alpha > 0.01f);
        } else if (cb.onUpdateGlass) {
            cb.onUpdateGlass(hwnd, winPos, winSize, {}, 0, 0, false);
        }
    }

    void ReleaseNotificationBitmaps() {
        bmpAvatar.Reset();
        bmpAppIcon.Reset();
        bmpDirty = true;
    }

    ComPtr<ID2D1Bitmap> LoadBitmapFromWicDecoder(IWICBitmapDecoder* dec) {
        if (!dec || !wic || !d2dCtx) return nullptr;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
        if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0,
                                    WICBitmapPaletteTypeCustom))) {
            return nullptr;
        }
        ComPtr<ID2D1Bitmap> bmp;
        d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp);
        return bmp;
    }

    ComPtr<ID2D1Bitmap> LoadBitmapFromHicon(HICON hicon) {
        if (!hicon || !wic || !d2dCtx) return nullptr;
        ComPtr<IWICBitmap> wicBmp;
        if (FAILED(wic->CreateBitmapFromHICON(hicon, &wicBmp)) || !wicBmp) return nullptr;
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
        if (FAILED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0,
                                    WICBitmapPaletteTypeCustom))) {
            return nullptr;
        }
        ComPtr<ID2D1Bitmap> bmp;
        d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp);
        return bmp;
    }

    void EnsureCurrentBitmaps() {
        if (!bmpDirty || !hasCurrent || !d2dCtx) return;
        bmpDirty = false;
        bmpAvatar.Reset();
        bmpAppIcon.Reset();

        if (wic && !current.iconImageData.empty()) {
            ComPtr<IWICStream> stream;
            if (SUCCEEDED(wic->CreateStream(&stream)) && stream &&
                SUCCEEDED(stream->InitializeFromMemory(
                    const_cast<BYTE*>(current.iconImageData.data()),
                    static_cast<DWORD>(current.iconImageData.size())))) {
                ComPtr<IWICBitmapDecoder> dec;
                if (SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr,
                                                           WICDecodeMetadataCacheOnLoad, &dec))) {
                    bmpAvatar = LoadBitmapFromWicDecoder(dec.Get());
                }
            }
        } else if (wic && !current.iconImagePath.empty()) {
            ComPtr<IWICBitmapDecoder> dec;
            if (SUCCEEDED(wic->CreateDecoderFromFilename(current.iconImagePath.c_str(), nullptr,
                                                         GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                                         &dec))) {
                bmpAvatar = LoadBitmapFromWicDecoder(dec.Get());
            }
        }
        if (current.appHicon) {
            bmpAppIcon = LoadBitmapFromHicon(current.appHicon);
        }
    }

    void RefreshAnchor() {
        RECT pill{};
        HMONITOR mon = nullptr;
        bool bottom = false;
        if (cb.queryAnchor && cb.queryAnchor(pill, mon, bottom)) {
            anchorPill = pill;
            anchorMon = mon ? mon : MonitorFromRect(&pill, MONITOR_DEFAULTTOPRIMARY);
            atBottom = bottom;
        } else {
            POINT pt{};
            GetCursorPos(&pt);
            anchorMon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(anchorMon, &mi);
            const int mid = (mi.rcWork.left + mi.rcWork.right) / 2;
            anchorPill = {mid - 120, mi.rcWork.top + 8, mid + 120, mi.rcWork.top + 44};
            atBottom = false;
        }
        dpiScale = GetDpiScaleForMonitor(anchorMon);
    }

    float CurrentCardHeightDip() const {
        const float ex = static_cast<float>(std::clamp(replyExpand, 0.0, 1.03));
        return kBaseHeightDip + (kExpandedHeightDip - kBaseHeightDip) * std::max(0.0f, ex);
    }

    D2D1_RECT_F ComputeCardRectDip() const {
        const float ch = CurrentCardHeightDip();
        const float slide = kSlideOffsetDip * (1.0f - static_cast<float>(animProgress)) * (atBottom ? 1.0f : -1.0f);
        const float top = atBottom
            ? (kCanvasHeightDip - kTopPadDip - ch + slide)
            : (kTopPadDip + slide);
        return D2D1::RectF(0.0f, top, kWidthDip, top + ch);
    }

    void PositionWindow() {
        if (!hwnd) return;
        MONITORINFO mi{sizeof(mi)};
        if (!anchorMon) anchorMon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        GetMonitorInfoW(anchorMon, &mi);

        const int wPx = ScalePx(kWidthDip, dpiScale);
        const int hPx = ScalePx(kCanvasHeightDip, dpiScale);
        const int gapPx = ScalePx(kGapFromPillDip - kTopPadDip, dpiScale);
        const int marginPx = ScalePx(kWorkMarginDip, dpiScale);

        const int pillMidX = (anchorPill.left + anchorPill.right) / 2;
        int x = pillMidX - wPx / 2;
        x = std::clamp(x, static_cast<int>(mi.rcWork.left) + marginPx,
                       std::max(static_cast<int>(mi.rcWork.left) + marginPx,
                                static_cast<int>(mi.rcWork.right) - marginPx - wPx));

        int y = atBottom
            ? (anchorPill.top - gapPx - hPx)
            : (anchorPill.bottom + gapPx);

        const bool changed = (x != winPos.x || y != winPos.y || wPx != winSize.cx || hPx != winSize.cy);
        winPos = {x, y};
        winSize = {wPx, hPx};
        if (changed || !IsWindowVisible(hwnd)) {
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, wPx, hPx,
                         SWP_NOACTIVATE | (visible ? SWP_SHOWWINDOW : 0));
            if (hyperGlass.IsAttached()) {
                hyperGlass.UpdateBounds();
            }
        }
    }

    void StartAnimTimer() {
        if (!hwnd || animTimerOn) return;
        lastTickMs = GetTickCount64();
        SetTimer(hwnd, kTimerAnim, 16, nullptr);
        animTimerOn = true;
    }

    void StopAnimTimer() {
        if (hwnd && animTimerOn) {
            KillTimer(hwnd, kTimerAnim);
        }
        animTimerOn = false;
    }

    void ArmHideTimer() {
        if (!hwnd) return;
        KillTimer(hwnd, kTimerHide);
        if (!typing && !hovered && !hiding) {
            SetTimer(hwnd, kTimerHide, current.durationMs ? current.durationMs : 5500u, nullptr);
        }
    }

    void StartNextOrHide() {
        StopTypingInternal(false);
        ReleaseNotificationBitmaps();
        ClearNotifIcon(current);

        if (!queue.empty()) {
            current = std::move(queue.front());
            queue.pop_front();
            hasCurrent = true;
            hiding = false;
            statusFlash.clear();
            animProgress = 0.0;
            animVel = 0.0;
            replyExpand = 0.0;
            replyVel = 0.0;
            hoverAlpha = hovered ? 1.0 : 0.0;
            hoverVel = 0.0;
            theme = macui::LoadGradientTheme();
            RefreshAnchor();
            ApplyBackdrop(false);
            PositionWindow();
            StartAnimTimer();
            ArmHideTimer();
            Render();
            return;
        }

        hasCurrent = false;
        hiding = false;
        visible = false;
        hovered = false;
        hoverHit = 0;
        hoverAlpha = 0.0;
        hoverVel = 0.0;
        statusFlash.clear();
        StopAnimTimer();
        if (cb.onUpdateGlass) cb.onUpdateGlass(hwnd, winPos, winSize, {}, 0, 0, false);
        if (hwnd) {
            KillTimer(hwnd, kTimerHide);
            KillTimer(hwnd, kTimerCaret);
            KillTimer(hwnd, kTimerFlash);
            ShowWindow(hwnd, SW_HIDE);
        }
        if (hyperGlass.IsAttached()) {
            hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
        }
    }

    void BeginHide() {
        if (!visible || hiding) return;
        StopTypingInternal(false);
        hiding = true;
        if (hwnd) KillTimer(hwnd, kTimerHide);
        StartAnimTimer();
    }

    void Push(BubbleNotification notif) {
        if (notif.appHicon) {
            notif.appHicon = CopyIcon(notif.appHicon);
        }
        notif.isChatApp = notif.isChatApp || IsKnownChatApp(notif.appId);
        if (!EnsureWindow()) {
            ClearNotifIcon(notif);
            return;
        }

        if (hasCurrent && !hiding &&
            _wcsicmp(current.appId.c_str(), notif.appId.c_str()) == 0 &&
            current.title == notif.title) {
            ClearNotifIcon(current);
            current = std::move(notif);
            ReleaseNotificationBitmaps();
            animVel += 1.6;
            StartAnimTimer();
            ArmHideTimer();
            Render();
            return;
        }

        if (hasCurrent && visible) {
            constexpr size_t kMaxQueue = 12;
            for (auto& q : queue) {
                if (_wcsicmp(q.appId.c_str(), notif.appId.c_str()) == 0 &&
                    q.title == notif.title) {
                    ClearNotifIcon(q);
                    q = std::move(notif);
                    Render();
                    return;
                }
            }
            if (queue.size() >= kMaxQueue) {
                ClearNotifIcon(queue.front());
                queue.pop_front();
            }
            queue.push_back(std::move(notif));
            Render();
            return;
        }

        current = std::move(notif);
        hasCurrent = true;
        hiding = false;
        visible = true;
        hovered = false;
        hoverHit = 0;
        hoverAlpha = 0.0;
        hoverVel = 0.0;
        statusFlash.clear();
        ReleaseNotificationBitmaps();
        animProgress = 0.0;
        animVel = 0.0;
        replyExpand = 0.0;
        replyVel = 0.0;

        theme = macui::LoadGradientTheme();
        RefreshAnchor();
        ApplyBackdrop(true);
        PositionWindow();
        if (hyperGlass.IsAttached()) {
            hyperGlass.SetCare(hyperglass::GlassCare::Front);
            hyperGlass.RenderNow();
        }
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        StartAnimTimer();
        ArmHideTimer();
        Render();
    }

    void StartTyping() {
        if (!hasCurrent || !(current.canNativeReply || current.isChatApp) || typing) return;
        typing = true;
        hiding = false;
        inputText.clear();
        imeComp.clear();
        caretPos = 0;
        selAnchor = 0;
        inputScrollX = 0.0f;
        caretOn = true;
        statusFlash.clear();
        if (hwnd) {
            KillTimer(hwnd, kTimerHide);
            SetTimer(hwnd, kTimerCaret, 520, nullptr);
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        StartAnimTimer();
        Render();
    }

    void StopTypingInternal(bool collapse) {
        if (!typing) return;
        typing = false;
        imeComp.clear();
        if (hwnd) {
            KillTimer(hwnd, kTimerCaret);
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
        }
        if (collapse) {
            StartAnimTimer();
            ArmHideTimer();
        }
    }

    void DeleteSelection() {
        if (selAnchor == caretPos) return;
        const size_t a = std::min(selAnchor, caretPos);
        const size_t b = std::max(selAnchor, caretPos);
        inputText.erase(a, b - a);
        caretPos = selAnchor = a;
    }

    void InsertTextAtCaret(const std::wstring& s) {
        if (s.empty()) return;
        DeleteSelection();
        constexpr size_t kMaxLen = 1000;
        if (inputText.size() >= kMaxLen) return;
        std::wstring clean;
        clean.reserve(s.size());
        for (WCHAR ch : s) {
            if (ch == L'\r' || ch == L'\n') clean.push_back(L' ');
            else if (ch >= 0x20) clean.push_back(ch);
        }
        if (clean.empty()) return;
        if (inputText.size() + clean.size() > kMaxLen) {
            clean.resize(kMaxLen - inputText.size());
        }
        inputText.insert(caretPos, clean);
        caretPos += clean.size();
        selAnchor = caretPos;
        caretOn = true;
    }

    void UpdateImePosition() {
        if (!hwnd || !typing) return;
        HIMC himc = ImmGetContext(hwnd);
        if (!himc) return;
        const float caretX = ComputeCaretDipX();
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos.x = ScalePx(caretX, dpiScale);
        cf.ptCurrentPos.y = ScalePx(rcInput.top + 6.0f, dpiScale);
        ImmSetCompositionWindow(himc, &cf);
        ImmReleaseContext(hwnd, himc);
    }

    void SubmitReply() {
        if (!hasCurrent) return;
        size_t s = 0, e = inputText.size();
        while (s < e && iswspace(inputText[s])) ++s;
        while (e > s && iswspace(inputText[e - 1])) --e;
        const std::wstring msg = inputText.substr(s, e - s);
        if (msg.empty()) return;

        const BubbleNotification notifCopy = current;
        if (notifCopy.canNativeReply && cb.onNativeReply) {
            const bool dispatched = cb.onNativeReply(notifCopy, msg);
            statusFlash = dispatched
                ? maci18n::T(L"Sent", L"Envoy\u00e9", L"\u5df2\u53d1\u9001")
                : maci18n::T(L"Copied", L"Copi\u00e9", L"\u5df2\u590d\u5236");
            statusPositive = dispatched;
            if (!dispatched) WriteClipboardText(msg);
        } else if (notifCopy.isChatApp) {
            DispatchChatAppReplyAsync(notifCopy, msg, cb.onOpen);
            statusFlash = maci18n::T(L"Sending...", L"Envoi...", L"\u6b63\u5728\u53d1\u9001...");
            statusPositive = true;
        }

        inputText.clear();
        caretPos = selAnchor = 0;
        StopTypingInternal(true);
        Render();
        SetTimer(hwnd, kTimerFlash, 750, nullptr);
    }

    float MeasureTextWidth(const std::wstring& txt, IDWriteTextFormat* fmt) {
        if (txt.empty() || !dwrite || !fmt) return 0.0f;
        ComPtr<IDWriteTextLayout> tl;
        if (FAILED(dwrite->CreateTextLayout(txt.c_str(), static_cast<UINT32>(txt.size()),
                                            fmt, 4000.0f, 36.0f, &tl)) || !tl) {
            return 0.0f;
        }
        DWRITE_TEXT_METRICS tm{};
        if (FAILED(tl->GetMetrics(&tm))) return 0.0f;
        return tm.widthIncludingTrailingWhitespace;
    }

    float ComputeCaretDipX() {
        const float textLeft = rcInput.left + 12.0f;
        const float avail = std::max(20.0f, (rcInput.right - 12.0f) - textLeft);
        const std::wstring before = inputText.substr(0, caretPos) + imeComp;
        const float w = MeasureTextWidth(before, fmtInput.Get());
        if (w - inputScrollX > avail - 4.0f) {
            inputScrollX = std::max(0.0f, w - (avail - 8.0f));
        } else if (w < inputScrollX + 4.0f) {
            inputScrollX = std::max(0.0f, w - 8.0f);
        }
        return textLeft + (w - inputScrollX);
    }

    int HitTest(float dx, float dy) const {
        if (!PtInRectF(rcCard, dx, dy)) return 0;
        if (typing || replyExpand > 0.5) {
            if (PtInRectF(rcSendBtn, dx, dy)) return kHitSendBtn;
            if (PtInRectF(rcInput, dx, dy)) return kHitInput;
        }
        if (hoverAlpha > 0.2 && PtInRectF(rcCloseBtn, dx, dy)) return kHitCloseBtn;
        if (hoverAlpha > 0.2 && PtInRectF(rcMuteBtn, dx, dy)) return kHitMuteBtn;
        if ((current.canNativeReply || current.isChatApp) && !typing && PtInRectF(rcReplyBtn, dx, dy)) {
            return kHitReplyBtn;
        }
        if (!queue.empty() && PtInRectF(rcNextBadge, dx, dy)) return kHitNextBadge;
        return kHitCard;
    }

    void Render() {
        if (!hwnd || !hasCurrent) return;
        const int wPx = ScalePx(kWidthDip, dpiScale);
        const int hPx = ScalePx(kCanvasHeightDip, dpiScale);
        if (!EnsureDcompSurface(wPx, hPx)) return;
        EnsureCurrentBitmaps();

        rcCard = ComputeCardRectDip();
        const float alpha = static_cast<float>(std::clamp(animProgress, 0.0, 1.0));
        const float hovA = static_cast<float>(std::clamp(hoverAlpha, 0.0, 1.0));
        const int mode = theme.transparencyEnabled ? theme.backdropMode : 0;
        const bool isHg = (mode >= 2 && hyperGlass.IsAttached());
        const bool isAcrylic = (mode == 1);

        SyncGlassUnderlay(rcCard, alpha);

        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rcCard, kCornerRadiusDip, kCornerRadiusDip);
        d2dCtx->SetDpi(96.0f * dpiScale, 96.0f * dpiScale);
        d2dCtx->SetTarget(targetBmp.Get());
        d2dCtx->BeginDraw();
        d2dCtx->SetTransform(D2D1::Matrix3x2F::Identity());
        d2dCtx->Clear(D2D1::ColorF(0, 0, 0, 0));

        // Backdrop tint glaze synced to Finder theme, clipped strictly to single 22 DIP SDF rounded rect!
        ComPtr<ID2D1RoundedRectangleGeometry> clip;
        if (SUCCEEDED(gpu.d2dFactory->CreateRoundedRectangleGeometry(rr, &clip)) && clip) {
            d2dCtx->PushLayer(D2D1::LayerParameters(rcCard, clip.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                    D2D1::IdentityMatrix(), alpha), nullptr);
            if (isHg) {
                macui::GradientTheme glaze = theme;
                glaze.backdropMode = (theme.backdropMode == 3) ? 3 : 2;
                const float glazeAlpha = hyperGlass.IsReady() ? 0.36f : 0.72f;
                macui::FillThemeGradientBackdrop(d2dCtx.Get(), rcCard, rcCard, glaze, glazeAlpha, true);
            } else if (isAcrylic) {
                macui::GradientTheme acrylic = theme;
                acrylic.backdropMode = 1;
                macui::FillThemeGradientBackdrop(d2dCtx.Get(), rcCard, rcCard, acrylic, 0.68f, true);
            } else {
                ComPtr<ID2D1SolidColorBrush> bgBr;
                d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.12f, 0.15f, 0.96f), &bgBr);
                if (bgBr) d2dCtx->FillRoundedRectangle(rr, bgBr.Get());
            }
            d2dCtx->PopLayer();
        }

        // Single crisp specular glass rim (matches exact 22 DIP corner radius!)
        ComPtr<ID2D1SolidColorBrush> borderBr, textBr, mutedBr, dimBr, accentBr, surfaceBr, hoverBr, greenBr;
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (isHg ? 0.22f : 0.16f) * alpha), &borderBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha), &textBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.76f * alpha), &mutedBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.52f * alpha), &dimBr);
        d2dCtx->CreateSolidColorBrush(macui::GetThemeAccentD2D(theme, alpha), &accentBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f * alpha), &surfaceBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), &hoverBr);
        d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.24f, 0.85f, 0.48f, alpha), &greenBr);

        if (borderBr) {
            d2dCtx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(rcCard.left + 0.5f, rcCard.top + 0.5f,
                                              rcCard.right - 0.5f, rcCard.bottom - 0.5f),
                                  kCornerRadiusDip - 0.5f, kCornerRadiusDip - 0.5f),
                borderBr.Get(), 1.0f);
        }

        // Avatar / High-res App Icon on left (40x40 DIP)
        const float iconSz = 40.0f;
        const float iconX = rcCard.left + 14.0f;
        const float iconY = rcCard.top + (kBaseHeightDip - iconSz) * 0.5f;
        const D2D1_RECT_F iconRc = D2D1::RectF(iconX, iconY, iconX + iconSz, iconY + iconSz);
        if (bmpAvatar) {
            const float rClip = current.iconCircle ? (iconSz * 0.5f) : 10.0f;
            ComPtr<ID2D1RoundedRectangleGeometry> imgClip;
            if (SUCCEEDED(gpu.d2dFactory->CreateRoundedRectangleGeometry(
                    D2D1::RoundedRect(iconRc, rClip, rClip), &imgClip))) {
                d2dCtx->PushLayer(D2D1::LayerParameters(iconRc, imgClip.Get(),
                                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                        D2D1::IdentityMatrix(), alpha), nullptr);
                const D2D1_SIZE_F bs = bmpAvatar->GetSize();
                const float sc = std::max(iconSz / std::max(1.0f, bs.width), iconSz / std::max(1.0f, bs.height));
                const float dw = bs.width * sc, dh = bs.height * sc;
                const float dx = iconX + (iconSz - dw) * 0.5f, dy = iconY + (iconSz - dh) * 0.5f;
                d2dCtx->DrawBitmap(bmpAvatar.Get(), D2D1::RectF(dx, dy, dx + dw, dy + dh),
                                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                d2dCtx->PopLayer();
            }
            if (bmpAppIcon) {
                const D2D1_RECT_F badgeRc = D2D1::RectF(iconRc.right - 14.0f, iconRc.bottom - 14.0f,
                                                        iconRc.right + 2.0f, iconRc.bottom + 2.0f);
                d2dCtx->DrawBitmap(bmpAppIcon.Get(), badgeRc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        } else if (bmpAppIcon) {
            d2dCtx->DrawBitmap(bmpAppIcon.Get(), iconRc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            if (surfaceBr) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(iconRc, 12.0f, 12.0f), surfaceBr.Get());
            if (fmtIcon && accentBr) {
                d2dCtx->DrawText(&kGlyphBell, 1, fmtIcon.Get(), iconRc, accentBr.Get());
            }
        }

        // Top-right controls:
        // - Close: discreet thin X, INVISIBLE when not hovered, fades in smoothly on hover
        // - Mute single app (bell-slash): INVISIBLE when not hovered, fades in smoothly beside X
        // - Reply pill: cleanly to the left (no redundant ^ minimize button!)
        const float textLeft = iconRc.right + 12.0f;
        const float ctrlTop = rcCard.top + 10.0f;
        rcCloseBtn = D2D1::RectF(rcCard.right - 28.0f, ctrlTop, rcCard.right - 8.0f, ctrlTop + 20.0f);
        rcMuteBtn = D2D1::RectF(rcCloseBtn.left - 22.0f, ctrlTop, rcCloseBtn.left - 2.0f, ctrlTop + 20.0f);

        float ctrlLeft = (hovA > 0.05f ? rcMuteBtn.left : rcCard.right - 10.0f) - 6.0f;

        rcReplyBtn = D2D1::RectF(0, 0, 0, 0);
        const bool canReply = (current.canNativeReply || current.isChatApp) && !typing;
        if (canReply && statusFlash.empty()) {
            const std::wstring replyLbl = maci18n::T(L"Reply", L"R\u00e9pondre", L"\u56de\u590d");
            const float btnW = std::clamp(MeasureTextWidth(replyLbl, fmtBtn.Get()) + 28.0f, 58.0f, 92.0f);
            rcReplyBtn = D2D1::RectF(ctrlLeft - btnW, ctrlTop, ctrlLeft, ctrlTop + 20.0f);
            ctrlLeft = rcReplyBtn.left - 8.0f;

            const bool hot = (hoverHit == kHitReplyBtn);
            ComPtr<ID2D1SolidColorBrush> rpBg;
            d2dCtx->CreateSolidColorBrush(hot ? macui::GetThemeAccentD2D(theme, 0.88f * alpha)
                                              : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha), &rpBg);
            if (rpBg) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(rcReplyBtn, 10.0f, 10.0f), rpBg.Get());
            if (fmtIconSmall && textBr) {
                d2dCtx->DrawText(&kGlyphReply, 1, fmtIconSmall.Get(),
                                 D2D1::RectF(rcReplyBtn.left + 6.0f, rcReplyBtn.top, rcReplyBtn.left + 21.0f, rcReplyBtn.bottom),
                                 textBr.Get());
            }
            if (fmtBtn && textBr) {
                d2dCtx->DrawText(replyLbl.c_str(), static_cast<UINT32>(replyLbl.size()), fmtBtn.Get(),
                                 D2D1::RectF(rcReplyBtn.left + 18.0f, rcReplyBtn.top, rcReplyBtn.right - 4.0f, rcReplyBtn.bottom),
                                 textBr.Get());
            }
        }

        // Queue badge (+N)
        rcNextBadge = D2D1::RectF(0, 0, 0, 0);
        if (!queue.empty()) {
            const std::wstring qTxt = L"+" + std::to_wstring(queue.size());
            rcNextBadge = D2D1::RectF(ctrlLeft - 24.0f, ctrlTop + 2.0f, ctrlLeft, ctrlTop + 18.0f);
            ctrlLeft = rcNextBadge.left - 6.0f;
            if (surfaceBr) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(rcNextBadge, 8.0f, 8.0f), surfaceBr.Get());
            if (fmtBtn && mutedBr) {
                d2dCtx->DrawText(qTxt.c_str(), static_cast<UINT32>(qTxt.size()), fmtBtn.Get(), rcNextBadge, mutedBr.Get());
            }
        }

        // Discreet hover-only Mute (single app) & thin × Close
        if (hovA > 0.01f) {
            const float muteLit = (hoverHit == kHitMuteBtn) ? 1.0f : 0.0f;
            if (muteLit > 0.0f) {
                ComPtr<ID2D1SolidColorBrush> mBg;
                d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha * hovA), &mBg);
                if (mBg) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(rcMuteBtn, 6.0f, 6.0f), mBg.Get());
            }
            if (fmtIconSmall) {
                ComPtr<ID2D1SolidColorBrush> mIco;
                d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.48f + 0.36f * muteLit) * alpha * hovA), &mIco);
                if (mIco) d2dCtx->DrawText(&kGlyphMuteBell, 1, fmtIconSmall.Get(), rcMuteBtn, mIco.Get());
            }

            const float closeLit = (hoverHit == kHitCloseBtn) ? 1.0f : 0.0f;
            if (closeLit > 0.0f) {
                ComPtr<ID2D1SolidColorBrush> cBg;
                d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha * hovA), &cBg);
                if (cBg) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(rcCloseBtn, 6.0f, 6.0f), cBg.Get());
            }
            ComPtr<ID2D1SolidColorBrush> xBr;
            d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.48f + 0.37f * closeLit) * alpha * hovA), &xBr);
            if (xBr) {
                const float cx = (rcCloseBtn.left + rcCloseBtn.right) * 0.5f;
                const float cy = (rcCloseBtn.top + rcCloseBtn.bottom) * 0.5f;
                const float d = 3.8f;
                d2dCtx->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), xBr.Get(), 1.15f);
                d2dCtx->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx - d, cy + d), xBr.Get(), 1.15f);
            }
        }

        // App name (subtle top header line; avoid duplicating "微信 / 微信" in tray-hidden fallback!)
        std::wstring headerStr;
        if (!statusFlash.empty()) {
            headerStr = statusFlash;
        } else {
            const std::wstring appLbl = current.appName.empty() ? current.appId : current.appName;
            if (!current.title.empty() && _wcsicmp(current.title.c_str(), appLbl.c_str()) == 0) {
                headerStr = maci18n::T(L"now", L"\u00e0 l'instant", L"\u521a\u521a");
            } else {
                headerStr = appLbl;
            }
        }
        if (fmtApp) {
            d2dCtx->DrawText(headerStr.c_str(), static_cast<UINT32>(headerStr.size()), fmtApp.Get(),
                             D2D1::RectF(textLeft, ctrlTop, std::max(textLeft + 20.0f, ctrlLeft), ctrlTop + 18.0f),
                             !statusFlash.empty() ? (statusPositive ? greenBr.Get() : mutedBr.Get()) : dimBr.Get());
        }

        // Full notification content (ALWAYS visible, including while typing a reply!)
        const float bodyRight = rcCard.right - 14.0f;
        if (fmtTitle && textBr) {
            d2dCtx->DrawText(current.title.c_str(), static_cast<UINT32>(current.title.size()), fmtTitle.Get(),
                             D2D1::RectF(textLeft, rcCard.top + 28.0f, bodyRight, rcCard.top + 47.0f), textBr.Get());
        }
        const std::wstring& bodyStr = !current.fullText.empty() ? current.fullText : current.text;
        if (fmtBody && mutedBr && !bodyStr.empty()) {
            d2dCtx->DrawText(bodyStr.c_str(), static_cast<UINT32>(bodyStr.size()), fmtBody.Get(),
                             D2D1::RectF(textLeft, rcCard.top + 47.0f, bodyRight, rcCard.top + kBaseHeightDip - 4.0f),
                             mutedBr.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Expanded inline reply bar (smoothly revealed as replyExpand goes 0 -> 1 inside fixed canvas!)
        const float repAlpha = static_cast<float>(std::clamp((replyExpand - 0.15) / 0.85, 0.0, 1.0)) * alpha;
        if (repAlpha > 0.02f) {
            const float rowY = rcCard.top + kBaseHeightDip + 2.0f;
            const float rowH = 34.0f;
            rcSendBtn = D2D1::RectF(rcCard.right - 14.0f - rowH, rowY, rcCard.right - 14.0f, rowY + rowH);
            rcInput = D2D1::RectF(rcCard.left + 14.0f, rowY, rcSendBtn.left - 8.0f, rowY + rowH);

            ComPtr<ID2D1SolidColorBrush> inpBg, inpRim, inpText, phBr, sendBg;
            d2dCtx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f * repAlpha), &inpBg);
            d2dCtx->CreateSolidColorBrush(typing ? macui::GetThemeAccentD2D(theme, 0.85f * repAlpha)
                                                 : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * repAlpha), &inpRim);
            d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * repAlpha), &inpText);
            d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.45f * repAlpha), &phBr);

            if (inpBg) d2dCtx->FillRoundedRectangle(D2D1::RoundedRect(rcInput, 17.0f, 17.0f), inpBg.Get());
            if (inpRim) d2dCtx->DrawRoundedRectangle(D2D1::RoundedRect(rcInput, 17.0f, 17.0f), inpRim.Get(), typing ? 1.4f : 1.0f);

            const D2D1_RECT_F txtClip = D2D1::RectF(rcInput.left + 12.0f, rcInput.top + 2.0f,
                                                    rcInput.right - 12.0f, rcInput.bottom - 2.0f);
            d2dCtx->PushAxisAlignedClip(txtClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

            const std::wstring displayTxt = inputText.substr(0, caretPos) + imeComp + inputText.substr(caretPos);
            if (displayTxt.empty()) {
                const std::wstring ph = !current.replyPlaceholder.empty()
                    ? current.replyPlaceholder
                    : std::wstring(maci18n::T(L"Write a reply...",
                                              L"\u00c9crire une r\u00e9ponse...",
                                              L"\u8f93\u5165\u56de\u590d\u5185\u5bb9..."));
                if (fmtInput && phBr) {
                    d2dCtx->DrawText(ph.c_str(), static_cast<UINT32>(ph.size()), fmtInput.Get(), txtClip, phBr.Get());
                }
            } else if (fmtInput && inpText) {
                const float caretX = ComputeCaretDipX();
                if (selAnchor != caretPos && imeComp.empty()) {
                    const size_t a = std::min(selAnchor, caretPos);
                    const size_t b = std::max(selAnchor, caretPos);
                    const float x0 = txtClip.left - inputScrollX + MeasureTextWidth(inputText.substr(0, a), fmtInput.Get());
                    const float x1 = txtClip.left - inputScrollX + MeasureTextWidth(inputText.substr(0, b), fmtInput.Get());
                    ComPtr<ID2D1SolidColorBrush> selBr;
                    d2dCtx->CreateSolidColorBrush(macui::GetThemeAccentD2D(theme, 0.38f * repAlpha), &selBr);
                    if (selBr) d2dCtx->FillRectangle(D2D1::RectF(x0, rcInput.top + 7.0f, x1, rcInput.bottom - 7.0f), selBr.Get());
                }
                d2dCtx->DrawText(displayTxt.c_str(), static_cast<UINT32>(displayTxt.size()), fmtInput.Get(),
                                 D2D1::RectF(txtClip.left - inputScrollX, txtClip.top, 4000.0f, txtClip.bottom),
                                 inpText.Get());
                if (!imeComp.empty()) {
                    const float x0 = txtClip.left - inputScrollX + MeasureTextWidth(inputText.substr(0, caretPos), fmtInput.Get());
                    const float x1 = x0 + MeasureTextWidth(imeComp, fmtInput.Get());
                    d2dCtx->DrawLine(D2D1::Point2F(x0, rcInput.bottom - 8.0f),
                                     D2D1::Point2F(x1, rcInput.bottom - 8.0f), inpText.Get(), 1.2f);
                }
                if (typing && caretOn) {
                    d2dCtx->FillRectangle(D2D1::RectF(caretX, rcInput.top + 8.0f, caretX + 1.5f, rcInput.bottom - 8.0f),
                                          inpText.Get());
                }
            }
            if (displayTxt.empty() && typing && caretOn && inpText) {
                d2dCtx->FillRectangle(D2D1::RectF(txtClip.left, rcInput.top + 8.0f, txtClip.left + 1.5f, rcInput.bottom - 8.0f),
                                      inpText.Get());
            }
            d2dCtx->PopAxisAlignedClip();

            const bool canSend = !inputText.empty();
            const bool sendHot = (hoverHit == kHitSendBtn && canSend);
            d2dCtx->CreateSolidColorBrush(canSend
                                              ? macui::GetThemeAccentD2D(theme, (sendHot ? 1.0f : 0.88f) * repAlpha)
                                              : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * repAlpha),
                                          &sendBg);
            const D2D1_POINT_2F sc{(rcSendBtn.left + rcSendBtn.right) * 0.5f, (rcSendBtn.top + rcSendBtn.bottom) * 0.5f};
            if (sendBg) d2dCtx->FillEllipse(D2D1::Ellipse(sc, rowH * 0.5f, rowH * 0.5f), sendBg.Get());
            if (fmtIcon && inpText) {
                ComPtr<ID2D1SolidColorBrush> icoBr;
                d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (canSend ? 1.0f : 0.45f) * repAlpha), &icoBr);
                d2dCtx->DrawText(&kGlyphSend, 1, fmtIcon.Get(), rcSendBtn, icoBr ? icoBr.Get() : inpText.Get());
            }
        } else {
            rcInput = rcSendBtn = D2D1::RectF(0, 0, 0, 0);
        }

        const HRESULT hr = d2dCtx->EndDraw();
        d2dCtx->SetTarget(nullptr);
        if (SUCCEEDED(hr)) {
            if (SUCCEEDED(swapChain->Present(0, 0))) {
                gpu.dcompDevice->Commit();
            }
        } else if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
            ReleaseGpuSurface();
        }
    }

    void OnTimer(UINT_PTR id) {
        if (id == kTimerAnim) {
            const ULONGLONG now = GetTickCount64();
            double dt = (lastTickMs > 0) ? static_cast<double>(now - lastTickMs) / 1000.0 : 0.016;
            lastTickMs = now;
            dt = std::clamp(dt, 0.004, 0.05);

            const double targetAnim = hiding ? 0.0 : 1.0;
            const double targetReply = typing ? 1.0 : 0.0;
            const double targetHover = (hovered || typing) ? 1.0 : 0.0;
            const bool aBusy = StepSpring(animProgress, animVel, targetAnim, 20.0, hiding ? 1.0 : 0.78, dt);
            const bool rBusy = StepSpring(replyExpand, replyVel, targetReply, 22.0, 0.85, dt);
            const bool hBusy = StepSpring(hoverAlpha, hoverVel, targetHover, 26.0, 1.0, dt);

            if (hiding && animProgress <= 0.01) {
                StartNextOrHide();
                return;
            }
            Render();
            if (!aBusy && !rBusy && !hBusy) {
                StopAnimTimer();
            }
            return;
        }
        if (id == kTimerHide) {
            KillTimer(hwnd, kTimerHide);
            BeginHide();
            return;
        }
        if (id == kTimerCaret) {
            if (typing) {
                caretOn = !caretOn;
                Render();
            }
            return;
        }
        if (id == kTimerFlash) {
            KillTimer(hwnd, kTimerFlash);
            statusFlash.clear();
            BeginHide();
            return;
        }
    }

    void Shutdown() {
        StopAnimTimer();
        StopTypingInternal(false);
        ClearNotifIcon(current);
        for (auto& q : queue) ClearNotifIcon(q);
        queue.clear();
        hasCurrent = false;
        visible = false;
        if (cb.onUpdateGlass && hwnd) cb.onUpdateGlass(hwnd, winPos, winSize, {}, 0, 0, false);
        if (hyperGlass.IsAttached()) {
            hyperGlass.SetCare(hyperglass::GlassCare::Hidden);
            hyperGlass.Detach();
        }
        ReleaseGpuSurface();
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(h, msg, wp, lp);

        if (msg == self->themeMsg || msg == self->langMsg) {
            self->theme = macui::LoadGradientTheme();
            self->lastHgClipPx = {};
            if (self->visible) {
                self->ApplyBackdrop(true);
                self->Render();
            }
            return 0;
        }
        if (msg == self->hgReadyMsg) {
            if (self->visible) self->Render();
            return 0;
        }

        switch (msg) {
            case WM_NCHITTEST: {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(h, &pt);
                const float dx = ToDip(pt.x, self->dpiScale);
                const float dy = ToDip(pt.y, self->dpiScale);
                return PtInRectF(self->rcCard, dx, dy) ? HTCLIENT : HTTRANSPARENT;
            }
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(h, &ps);
                self->Render();
                EndPaint(h, &ps);
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_MOUSEACTIVATE:
                return self->typing ? MA_ACTIVATE : MA_NOACTIVATE;
            case WM_ACTIVATE:
                if (LOWORD(wp) == WA_INACTIVE && self->typing) {
                    self->StopTypingInternal(true);
                    self->Render();
                }
                return 0;
            case WM_TIMER:
                self->OnTimer(wp);
                return 0;
            case WM_MOUSEMOVE: {
                const bool wasHov = self->hovered;
                self->hovered = true;
                if (!wasHov) {
                    KillTimer(h, kTimerHide);
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                    TrackMouseEvent(&tme);
                    self->StartAnimTimer();
                }
                const float dx = ToDip(GET_X_LPARAM(lp), self->dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->dpiScale);
                const int hit = self->HitTest(dx, dy);
                if (hit != self->hoverHit || !wasHov) {
                    self->hoverHit = hit;
                    self->Render();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                self->hovered = false;
                self->hoverHit = 0;
                self->StartAnimTimer();
                self->ArmHideTimer();
                self->Render();
                return 0;
            case WM_SETCURSOR: {
                if (self->hoverHit == kHitInput) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
                if (self->hoverHit == kHitReplyBtn || self->hoverHit == kHitCloseBtn ||
                    self->hoverHit == kHitMuteBtn || self->hoverHit == kHitSendBtn ||
                    self->hoverHit == kHitNextBadge) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                return DefWindowProcW(h, msg, wp, lp);
            }
            case WM_LBUTTONDOWN: {
                const float dx = ToDip(GET_X_LPARAM(lp), self->dpiScale);
                const float dy = ToDip(GET_Y_LPARAM(lp), self->dpiScale);
                const int hit = self->HitTest(dx, dy);
                if (hit == kHitCloseBtn) {
                    self->BeginHide();
                } else if (hit == kHitMuteBtn) {
                    const std::wstring app = self->current.appId;
                    if (self->cb.onMuteApp && !app.empty()) {
                        self->cb.onMuteApp(app);
                    }
                    self->BeginHide();
                } else if (hit == kHitReplyBtn) {
                    self->StartTyping();
                } else if (hit == kHitSendBtn) {
                    self->SubmitReply();
                } else if (hit == kHitNextBadge) {
                    self->StartNextOrHide();
                } else if (hit == kHitInput) {
                    if (!self->typing) self->StartTyping();
                    self->caretOn = true;
                    self->Render();
                } else if (hit == kHitCard && !self->typing) {
                    const BubbleNotification copy = self->current;
                    if (self->cb.onOpen) self->cb.onOpen(copy);
                    self->BeginHide();
                }
                return 0;
            }
            case WM_IME_STARTCOMPOSITION:
                self->UpdateImePosition();
                return DefWindowProcW(h, msg, wp, lp);
            case WM_IME_COMPOSITION: {
                if (!self->typing) return DefWindowProcW(h, msg, wp, lp);
                HIMC himc = ImmGetContext(h);
                if (!himc) return 0;
                if (lp & GCS_RESULTSTR) {
                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring res(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(himc, GCS_RESULTSTR, res.data(), static_cast<DWORD>(bytes));
                        self->imeComp.clear();
                        self->InsertTextAtCaret(res);
                    }
                }
                if (lp & GCS_COMPSTR) {
                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring comp(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(himc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                        self->imeComp = std::move(comp);
                    } else {
                        self->imeComp.clear();
                    }
                }
                ImmReleaseContext(h, himc);
                self->UpdateImePosition();
                self->Render();
                return 0;
            }
            case WM_IME_ENDCOMPOSITION:
                self->imeComp.clear();
                self->Render();
                return DefWindowProcW(h, msg, wp, lp);
            case WM_KEYDOWN: {
                if (!self->typing) return DefWindowProcW(h, msg, wp, lp);
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                switch (wp) {
                    case VK_ESCAPE:
                        self->StopTypingInternal(true);
                        self->Render();
                        return 0;
                    case VK_LEFT:
                        if (self->caretPos > 0) --self->caretPos;
                        if (!shift) self->selAnchor = self->caretPos;
                        self->caretOn = true;
                        self->Render();
                        return 0;
                    case VK_RIGHT:
                        if (self->caretPos < self->inputText.size()) ++self->caretPos;
                        if (!shift) self->selAnchor = self->caretPos;
                        self->caretOn = true;
                        self->Render();
                        return 0;
                    case VK_HOME:
                        self->caretPos = 0;
                        if (!shift) self->selAnchor = 0;
                        self->caretOn = true;
                        self->Render();
                        return 0;
                    case VK_END:
                        self->caretPos = self->inputText.size();
                        if (!shift) self->selAnchor = self->caretPos;
                        self->caretOn = true;
                        self->Render();
                        return 0;
                    case VK_DELETE:
                        if (self->selAnchor != self->caretPos) {
                            self->DeleteSelection();
                        } else if (self->caretPos < self->inputText.size()) {
                            self->inputText.erase(self->caretPos, 1);
                        }
                        self->caretOn = true;
                        self->Render();
                        return 0;
                    case 'A':
                        if (ctrl) {
                            self->selAnchor = 0;
                            self->caretPos = self->inputText.size();
                            self->Render();
                            return 0;
                        }
                        break;
                    case 'C':
                        if (ctrl && self->selAnchor != self->caretPos) {
                            const size_t a = std::min(self->selAnchor, self->caretPos);
                            const size_t b = std::max(self->selAnchor, self->caretPos);
                            WriteClipboardText(self->inputText.substr(a, b - a));
                            return 0;
                        }
                        break;
                    case 'V':
                        if (ctrl) {
                            self->InsertTextAtCaret(ReadClipboardText());
                            self->Render();
                            return 0;
                        }
                        break;
                }
                return DefWindowProcW(h, msg, wp, lp);
            }
            case WM_CHAR: {
                if (!self->typing) return 0;
                const WCHAR ch = static_cast<WCHAR>(wp);
                if (ch == L'\r') {
                    self->SubmitReply();
                    return 0;
                }
                if (ch == 0x1B) {
                    self->StopTypingInternal(true);
                    self->Render();
                    return 0;
                }
                if (ch == L'\b') {
                    if (self->selAnchor != self->caretPos) {
                        self->DeleteSelection();
                    } else if (self->caretPos > 0) {
                        self->inputText.erase(self->caretPos - 1, 1);
                        --self->caretPos;
                        self->selAnchor = self->caretPos;
                    }
                    self->caretOn = true;
                    self->Render();
                    return 0;
                }
                if (ch >= 0x20 && self->imeComp.empty()) {
                    self->InsertTextAtCaret(std::wstring(1, ch));
                    self->Render();
                }
                return 0;
            }
            default:
                return DefWindowProcW(h, msg, wp, lp);
        }
    }
};

NotifyBubbleHost::NotifyBubbleHost() : m_impl(new Impl()) {}
NotifyBubbleHost::~NotifyBubbleHost() { delete m_impl; }
void NotifyBubbleHost::SetCallbacks(BubbleCallbacks cb) { m_impl->cb = std::move(cb); }
void NotifyBubbleHost::Push(BubbleNotification notif) { m_impl->Push(std::move(notif)); }
void NotifyBubbleHost::Dismiss() { m_impl->BeginHide(); }
void NotifyBubbleHost::Shutdown() { m_impl->Shutdown(); }
bool NotifyBubbleHost::IsVisible() const { return m_impl->visible; }
bool NotifyBubbleHost::IsTyping() const { return m_impl->typing; }

}  // namespace island_bubble
