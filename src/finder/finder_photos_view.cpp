#include "finder_photos_view.h"
#include "finder_tags.h"
#include "../mac_i18n.h"

#include <objbase.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace finder {
namespace {

constexpr PCWSTR kPhotosViewClass = L"MacFinder_PhotosView";
constexpr UINT WM_APP_PV_ASPECT = WM_APP + 21;
constexpr UINT WM_APP_PV_THUMB = WM_APP + 22;
constexpr UINT WM_APP_PV_SCROLL_TICK = WM_APP + 23;
constexpr UINT_PTR kScrubHideTimerId = 2;
constexpr UINT_PTR kThumbRetryTimerId = 43;
constexpr float kScrollDecay = 18.0f;
constexpr int kMaxFallbackThumbRetries = 6;
constexpr size_t kMaxCachedThumbs = 300;
constexpr size_t kMaxThumbCacheBytes = 96ULL * 1024 * 1024;

int QuantizeThumbEdge(int rawPx) {
    if (rawPx <= 256) return 256;
    if (rawPx <= 384) return 384;
    if (rawPx <= 512) return 512;
    return 720;
}

constexpr float kPadX = 14.0f;
constexpr float kGap = 6.0f;
constexpr float kGroupHeaderH = 30.0f;
constexpr float kScrollbarW = 11.0f;

std::wstring LowerExt(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    std::wstring ext = path.substr(dot);
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

bool IsPhotoMediaImageExt(const std::wstring& ext) {
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" ||
           ext == L".bmp" || ext == L".gif" || ext == L".tif" || ext == L".tiff" ||
           ext == L".heic" || ext == L".heif" || ext == L".jfif" || ext == L".ico";
}

bool IsPhotoMediaVideoExt(const std::wstring& ext) {
    return ext == L".mp4" || ext == L".mov" || ext == L".mkv" || ext == L".webm" ||
           ext == L".avi" || ext == L".m4v" || ext == L".wmv";
}

std::wstring FormatMonthYearLabel(uint32_t ym, maci18n::UiLang lang) {
    uint32_t year = ym / 100;
    uint32_t month = ym % 100;
    if (year == 0 || month < 1 || month > 12) {
        return maci18n::Pick(lang, L"Unknown Date", L"Date inconnue", L"\u672a\u77e5\u65e5\u671f");
    }
    if (lang == maci18n::UiLang::Zh) {
        return std::to_wstring(year) + L"\u5e74" + std::to_wstring(month) + L"\u6708";
    }
    static const PCWSTR kEnMonths[12] = {
        L"January", L"February", L"March", L"April", L"May", L"June",
        L"July", L"August", L"September", L"October", L"November", L"December"
    };
    static const PCWSTR kFrMonths[12] = {
        L"Janvier", L"F\u00e9vrier", L"Mars", L"Avril", L"Mai", L"Juin",
        L"Juillet", L"Ao\u00fbt", L"Septembre", L"Octobre", L"Novembre", L"D\u00e9cembre"
    };
    PCWSTR mName = (lang == maci18n::UiLang::Fr) ? kFrMonths[month - 1] : kEnMonths[month - 1];
    return std::wstring(mName) + L" " + std::to_wstring(year);
}

uint32_t ExtractYearMonth(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return 0;
    FILETIME local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return 0;
    return static_cast<uint32_t>(st.wYear) * 100u + static_cast<uint32_t>(st.wMonth);
}

bool DecodeImageThumbWic(IWICImagingFactory* wic, const std::wstring& path,
                         int targetW, std::vector<uint8_t>& outBgra, int& outW, int& outH,
                         bool& outAtFullRes) {
    outBgra.clear();
    outW = outH = 0;
    outAtFullRes = false;
    if (!wic) return false;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    int maxEdge = std::clamp(targetW, 256, 720);
    UINT tw = w, th = h;
    if (static_cast<int>(w) > maxEdge || static_cast<int>(h) > maxEdge) {
        double scale = static_cast<double>(maxEdge) / static_cast<double>(std::max(w, h));
        tw = std::max<UINT>(1, static_cast<UINT>(w * scale + 0.5));
        th = std::max<UINT>(1, static_cast<UINT>(h * scale + 0.5));
    }

    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICBitmapSource> src = frame;
    if ((tw != w || th != h) && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
        SUCCEEDED(scaler->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant))) {
        src = scaler;
    } else {
        tw = w; th = h;
    }
    outAtFullRes = (tw == w && th == h);

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    outW = static_cast<int>(tw);
    outH = static_cast<int>(th);
    UINT stride = tw * 4;
    outBgra.resize(static_cast<size_t>(stride) * th);
    return SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data()));
}

bool DecodeShellThumb(const std::wstring& path, int targetPx, std::vector<uint8_t>& outBgra,
                      int& outW, int& outH, bool& outAtFullRes, bool& outIsFallbackIcon) {
    outBgra.clear();
    outW = outH = 0;
    outAtFullRes = false;
    outIsFallbackIcon = false;
    targetPx = std::clamp(targetPx, 256, 512);
    ComPtr<IShellItemImageFactory> fac;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&fac))) || !fac) return false;
    HBITMAP hb = nullptr;
    SIZE sz{targetPx, targetPx};
    // Avoid calling SIIGBF_THUMBNAILONLY while a writer still holds the file open so we don't
    // poison Windows Shell's thumbnail cache with an unfinished video; show a temporary icon instead.
    if (IsFileCurrentlyBeingWritten(path)) {
        if (FAILED(fac->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hb)) || !hb) {
            if (FAILED(fac->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hb)) || !hb) {
                return false;
            }
        }
        outIsFallbackIcon = true;
    } else if (FAILED(fac->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hb)) || !hb) {
        if (FAILED(fac->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hb)) || !hb) {
            return false;
        }
        outIsFallbackIcon = true;
    }

    BITMAP bm{};
    bool ok = false;
    if (GetObjectW(hb, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        outW = bm.bmWidth;
        outH = bm.bmHeight;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = outW;
        bmi.bmiHeader.biHeight = -outH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        outBgra.resize(static_cast<size_t>(outW) * outH * 4);
        HDC hdc = GetDC(nullptr);
        ok = GetDIBits(hdc, hb, 0, static_cast<UINT>(outH), outBgra.data(), &bmi, DIB_RGB_COLORS) > 0;
        ReleaseDC(nullptr, hdc);
        if (ok) {
            // Force opaque alpha so shell/video thumbnails never render transparent under PBGRA
            for (size_t i = 3; i < outBgra.size(); i += 4) outBgra[i] = 255;
            outAtFullRes = (std::max(outW, outH) < targetPx - 16);
        }
    }
    DeleteObject(hb);
    if (!ok) outBgra.clear();
    return ok;
}

}  // namespace

PhotosViewControl::~PhotosViewControl() {
    m_gen.fetch_add(1, std::memory_order_release);
    StopScrollTimer();
    m_scrollPacer.Shutdown();
    DiscardD2D();
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kThumbRetryTimerId);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool PhotosViewControl::Create(HWND parent, const PhotosViewCallbacks& cb) {
    m_parent = parent;
    m_cb = cb;
    m_dpiScale = macui::GetWindowDpiScale(parent);
    m_theme = macui::LoadGradientTheme();
    QueryPerformanceFrequency(&m_qpcFreq);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPhotosViewClass;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    m_hwnd = CreateWindowExW(
        0, kPhotosViewClass, L"",
        WS_CHILD | WS_TABSTOP | WS_CLIPCHILDREN,
        0, 0, 100, 100,
        parent, nullptr, hInst, this);
    if (!m_hwnd) return false;
    macui::InstallResizeBorderPassThrough(m_hwnd, parent);
    return true;
}

void PhotosViewControl::SetBounds(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    SetWindowPos(m_hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    float dipW = macui::PxToDip(w, m_dpiScale);
    if (std::fabs(dipW - m_lastLayoutW) > 1.0f) {
        RebuildLayout(dipW);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void PhotosViewControl::SetVisible(bool visible) {
    if (!m_hwnd) return;
    if (!visible) {
        m_autoScroll.Stop(m_hwnd);
        StopScrollTimer();
    }
    ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
    if (visible) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void PhotosViewControl::SetTheme(const macui::GradientTheme& theme) {
    m_theme = theme;
    Invalidate();
}

void PhotosViewControl::SetDpiScale(float dpiScale) {
    m_dpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
    DiscardD2D();
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RebuildLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void PhotosViewControl::AdjustColumns(int wheelDelta) {
    if (wheelDelta > 0) m_cols = std::max(2, m_cols - 1);
    else if (wheelDelta < 0) m_cols = std::min(8, m_cols + 1);
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RebuildLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void PhotosViewControl::Invalidate() {
    if (m_hwnd && IsWindow(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void PhotosViewControl::SetItems(const std::vector<FinderItem>& allItems,
                                 const std::vector<int>& visibleIndices,
                                 bool resetScroll) {
    m_gen.fetch_add(1, std::memory_order_acq_rel);
    m_folders.clear();
    m_tiles.clear();
    m_groups.clear();
    m_selectedTiles.clear();
    m_hoverTile = -1;
    m_hoverFolder = -1;
    m_anchorTile = -1;
    m_focusTile = -1;
    {
        std::lock_guard<std::mutex> lock(m_thumbMu);
        m_inFlightThumbs.clear();
        m_pendingThumbs.clear();
        m_failCount.clear();
        if (resetScroll) m_fallbackRetries.clear();
    }
    if (resetScroll && m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kThumbRetryTimerId);
    }

    for (int idx : visibleIndices) {
        if (idx < 0 || idx >= static_cast<int>(allItems.size())) continue;
        const auto& it = allItems[idx];
        if (it.isDir) {
            m_folders.push_back({it, {}});
            continue;
        }
        std::wstring ext = LowerExt(it.fullPath);
        bool isImg = IsPhotoMediaImageExt(ext);
        bool isVid = IsPhotoMediaVideoExt(ext);
        if (!isImg && !isVid) continue;

        PhotoTile tile;
        tile.item = it;
        tile.isVideo = isVid;
        tile.yearMonth = ExtractYearMonth(it.modifiedTime);
        auto ac = m_aspectCache.find(it.fullPath);
        if (ac != m_aspectCache.end() && ac->second.first > 0 && ac->second.second > 0) {
            tile.origW = ac->second.first;
            tile.origH = ac->second.second;
            tile.aspect = std::clamp(static_cast<float>(tile.origW) / static_cast<float>(tile.origH), 0.55f, 2.2f);
        } else {
            tile.aspect = isVid ? 1.777f : 1.333f;
        }
        m_tiles.push_back(std::move(tile));
    }

    // Sort newest first for Arke-style chronological masonry
    std::sort(m_tiles.begin(), m_tiles.end(), [](const PhotoTile& a, const PhotoTile& b) {
        if (a.yearMonth != b.yearMonth) return a.yearMonth > b.yearMonth;
        ULARGE_INTEGER ua{a.item.modifiedTime.dwLowDateTime, a.item.modifiedTime.dwHighDateTime};
        ULARGE_INTEGER ub{b.item.modifiedTime.dwLowDateTime, b.item.modifiedTime.dwHighDateTime};
        if (ua.QuadPart != ub.QuadPart) return ua.QuadPart > ub.QuadPart;
        return _wcsicmp(a.item.name.c_str(), b.item.name.c_str()) < 0;
    });

    if (resetScroll) {
        m_autoScroll.Stop(m_hwnd);
        StopScrollTimer();
        m_scrollY = 0.0f;
        m_targetScrollY = 0.0f;
    }

    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RebuildLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    QueueAspectProbe();
}

void PhotosViewControl::RebuildLayout(float viewW) {
    m_lastLayoutW = viewW;
    m_groups.clear();

    const float usableW = std::max(120.0f, viewW - kPadX * 2.0f - kScrollbarW);
    float curY = 12.0f;

    // 1. Subfolder quick-nav pills
    if (!m_folders.empty()) {
        float fx = kPadX;
        const float pillH = 26.0f;
        for (auto& fp : m_folders) {
            float pillW = std::clamp(34.0f + static_cast<float>(fp.item.name.size()) * 7.2f, 74.0f, 190.0f);
            if (fx + pillW > kPadX + usableW && fx > kPadX) {
                fx = kPadX;
                curY += pillH + 6.0f;
            }
            fp.rect = D2D1::RectF(fx, curY, fx + pillW, curY + pillH);
            fx += pillW + 6.0f;
        }
        curY += pillH + 14.0f;
    }

    // 2. Group tiles by yearMonth
    const maci18n::UiLang lang = maci18n::GetUiLang();
    for (int i = 0; i < static_cast<int>(m_tiles.size()); i++) {
        uint32_t ym = m_tiles[i].yearMonth;
        if (m_groups.empty() || m_groups.back().yearMonth != ym) {
            MonthGroup g;
            g.yearMonth = ym;
            g.label = FormatMonthYearLabel(ym, lang);
            m_groups.push_back(std::move(g));
        }
        m_groups.back().tileIndices.push_back(i);
    }

    // 3. Masonry layout inside each Month/Year group
    const int cols = std::clamp(m_cols, 2, 8);
    const float colW = std::max(60.0f, (usableW - kGap * (cols - 1)) / cols);
    std::vector<float> colY(static_cast<size_t>(cols), 0.0f);

    for (auto& g : m_groups) {
        g.headerY = curY;
        curY += kGroupHeaderH;
        std::fill(colY.begin(), colY.end(), curY);
        for (int tileIdx : g.tileIndices) {
            auto& t = m_tiles[tileIdx];
            int bestCol = 0;
            for (int c = 1; c < cols; c++) {
                if (colY[c] < colY[bestCol]) bestCol = c;
            }
            float x = kPadX + bestCol * (colW + kGap);
            float y = colY[bestCol];
            float h = std::max(56.0f, colW / std::clamp(t.aspect, 0.55f, 2.2f));
            t.rect = D2D1::RectF(x, y, x + colW, y + h);
            colY[bestCol] = y + h + kGap;
        }
        float maxColY = curY;
        for (float cy : colY) maxColY = std::max(maxColY, cy);
        curY = maxColY + 14.0f;
    }

    m_contentH = curY + 12.0f;
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
        float maxScroll = std::max(0.0f, m_contentH - vh);
        m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);
        m_targetScrollY = std::clamp(m_targetScrollY, 0.0f, maxScroll);
    }
}

void PhotosViewControl::QueueAspectProbe() {
    std::vector<std::wstring> need;
    for (const auto& t : m_tiles) {
        if (!t.isVideo && m_aspectCache.find(t.item.fullPath) == m_aspectCache.end()) {
            need.push_back(t.item.fullPath);
        }
    }
    if (need.empty()) return;

    uint64_t myGen = m_gen.load(std::memory_order_acquire);
    HWND notify = m_hwnd;
    std::thread([this, myGen, notify, need = std::move(need)]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        if (wic) {
            std::vector<AspectUpdate> batch;
            batch.reserve(24);
            for (const auto& path : need) {
                if (m_gen.load(std::memory_order_acquire) != myGen) break;
                ComPtr<IWICBitmapDecoder> dec;
                if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                              WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
                    ComPtr<IWICBitmapFrameDecode> fr;
                    UINT w = 0, h = 0;
                    if (SUCCEEDED(dec->GetFrame(0, &fr)) && fr && SUCCEEDED(fr->GetSize(&w, &h)) && w > 0 && h > 0) {
                        batch.push_back({myGen, path, static_cast<int>(w), static_cast<int>(h)});
                    }
                }
                if (batch.size() >= 24) {
                    {
                        std::lock_guard<std::mutex> lock(m_aspectMu);
                        m_pendingAspects.insert(m_pendingAspects.end(), batch.begin(), batch.end());
                    }
                    batch.clear();
                    if (IsWindow(notify)) PostMessageW(notify, WM_APP_PV_ASPECT, 0, 0);
                }
            }
            if (!batch.empty() && m_gen.load(std::memory_order_acquire) == myGen) {
                {
                    std::lock_guard<std::mutex> lock(m_aspectMu);
                    m_pendingAspects.insert(m_pendingAspects.end(), batch.begin(), batch.end());
                }
                if (IsWindow(notify)) PostMessageW(notify, WM_APP_PV_ASPECT, 0, 0);
            }
        }
        CoUninitialize();
    }).detach();
}

void PhotosViewControl::ApplyAspectUpdates() {
    std::vector<AspectUpdate> batch;
    {
        std::lock_guard<std::mutex> lock(m_aspectMu);
        batch.swap(m_pendingAspects);
    }
    if (batch.empty()) return;
    uint64_t curGen = m_gen.load(std::memory_order_acquire);
    bool changed = false;
    for (const auto& u : batch) {
        if (u.gen != curGen) continue;
        m_aspectCache[u.path] = {u.origW, u.origH};
        for (auto& t : m_tiles) {
            if (t.item.fullPath == u.path) {
                t.origW = u.origW;
                t.origH = u.origH;
                t.aspect = std::clamp(static_cast<float>(u.origW) / static_cast<float>(u.origH), 0.55f, 2.2f);
                changed = true;
                break;
            }
        }
    }
    if (changed && m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RebuildLayout(macui::PxToDip(rc.right - rc.left, m_dpiScale));
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void PhotosViewControl::QueueViewportThumbs(float viewW, float viewH) {
    if (m_tiles.empty()) return;
    struct Want { std::wstring path; bool isVideo; int pxW; uint64_t sizeBytes; uint64_t mtime; };
    std::vector<Want> wants;
    const float topBound = m_scrollY - 500.0f;
    const float botBound = m_scrollY + viewH + 800.0f;

    uint64_t myGen = m_gen.load(std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(m_thumbMu);
        for (const auto& t : m_tiles) {
            if (t.rect.bottom < topBound || t.rect.top > botBound) continue;
            int rawPx = macui::DipToPx(
                std::max(t.rect.right - t.rect.left, t.rect.bottom - t.rect.top), m_dpiScale);
            int wantEdge = QuantizeThumbEdge(rawPx);
            const uint64_t curSize = t.item.sizeBytes;
            const uint64_t curMtime = (static_cast<uint64_t>(t.item.modifiedTime.dwHighDateTime) << 32) |
                                      static_cast<uint64_t>(t.item.modifiedTime.dwLowDateTime);
            if (auto cit = m_thumbCache.find(t.item.fullPath); cit != m_thumbCache.end()) {
                const bool sameVersion = (cit->second.sizeBytes == curSize && cit->second.mtime == curMtime);
                if (sameVersion) {
                    if (!cit->second.isFallbackIcon &&
                        (cit->second.targetEdge >= wantEdge || cit->second.atFullRes)) {
                        continue;
                    }
                    if (cit->second.isFallbackIcon) {
                        auto rit = m_fallbackRetries.find(t.item.fullPath);
                        if (rit != m_fallbackRetries.end() && rit->second >= kMaxFallbackThumbRetries) {
                            continue;
                        }
                    }
                } else {
                    // File size or mtime changed (e.g. finished recording): allow fresh retries.
                    m_fallbackRetries.erase(t.item.fullPath);
                    m_failCount.erase(t.item.fullPath);
                }
            }
            if (m_inFlightThumbs.find(t.item.fullPath) != m_inFlightThumbs.end()) continue;
            if (auto fit = m_failCount.find(t.item.fullPath); fit != m_failCount.end() && fit->second >= 2) continue;
            m_inFlightThumbs[t.item.fullPath] = myGen;
            wants.push_back({t.item.fullPath, t.isVideo, wantEdge, curSize, curMtime});
            if (wants.size() >= 28) break;
        }
    }
    if (wants.empty()) return;

    HWND notify = m_hwnd;
    std::thread([this, myGen, notify, wants = std::move(wants)]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        for (const auto& w : wants) {
            if (m_gen.load(std::memory_order_acquire) != myGen) break;
            ThumbResult res;
            res.gen = myGen;
            res.path = w.path;
            res.targetEdge = w.pxW;
            res.sizeBytes = w.sizeBytes;
            res.mtime = w.mtime;
            // Re-stat the file so freshly finalized videos get their latest size/mtime.
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            if (GetFileAttributesExW(w.path.c_str(), GetFileExInfoStandard, &fad)) {
                res.sizeBytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                res.mtime = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                            fad.ftLastWriteTime.dwLowDateTime;
            }
            bool ok = false;
            bool atFullRes = false;
            bool isFallbackIcon = false;
            if (!w.isVideo) {
                ok = DecodeImageThumbWic(wic.Get(), w.path, w.pxW, res.bgra, res.pxW, res.pxH, atFullRes);
            }
            if (!ok) {
                ok = DecodeShellThumb(w.path, w.pxW, res.bgra, res.pxW, res.pxH, atFullRes, isFallbackIcon);
            }
            res.atFullRes = atFullRes;
            res.isFallbackIcon = isFallbackIcon;
            if (ok && m_gen.load(std::memory_order_acquire) == myGen) {
                {
                    std::lock_guard<std::mutex> lock(m_thumbMu);
                    m_pendingThumbs.push_back(std::move(res));
                }
                if (IsWindow(notify)) PostMessageW(notify, WM_APP_PV_THUMB, 0, 0);
            } else {
                std::lock_guard<std::mutex> lock(m_thumbMu);
                if (auto it = m_inFlightThumbs.find(w.path); it != m_inFlightThumbs.end() && it->second == myGen) {
                    m_inFlightThumbs.erase(it);
                }
                if (m_gen.load(std::memory_order_acquire) == myGen) {
                    m_failCount[w.path]++;
                }
            }
        }
        CoUninitialize();
    }).detach();
}

void PhotosViewControl::EvictLruIfNeeded() {
    while ((m_thumbCache.size() > kMaxCachedThumbs ||
            (m_thumbCacheBytes > kMaxThumbCacheBytes && m_thumbCache.size() > 40)) &&
           !m_lruList.empty()) {
        const std::wstring& oldest = m_lruList.back();
        if (auto it = m_thumbCache.find(oldest); it != m_thumbCache.end()) {
            const size_t bytes = it->second.bgra.size();
            m_thumbCacheBytes = (m_thumbCacheBytes >= bytes) ? (m_thumbCacheBytes - bytes) : 0;
            m_thumbCache.erase(it);
        }
        m_lruList.pop_back();
    }
}

void PhotosViewControl::ApplyThumbUpdates() {
    std::vector<ThumbResult> batch;
    {
        std::lock_guard<std::mutex> lock(m_thumbMu);
        batch.swap(m_pendingThumbs);
    }
    if (batch.empty()) return;

    uint64_t curGen = m_gen.load(std::memory_order_acquire);
    int nextRetryMs = 0;
    for (auto& res : batch) {
        if (res.gen != curGen || res.bgra.empty() || res.pxW <= 0 || res.pxH <= 0) {
            std::lock_guard<std::mutex> lock(m_thumbMu);
            if (auto fit = m_inFlightThumbs.find(res.path); fit != m_inFlightThumbs.end() && fit->second == res.gen) {
                m_inFlightThumbs.erase(fit);
            }
            continue;
        }
        auto it = m_thumbCache.find(res.path);
        if (it != m_thumbCache.end()) {
            const bool versionChanged = (it->second.sizeBytes != res.sizeBytes || it->second.mtime != res.mtime);
            const bool upgradedFromIcon = (it->second.isFallbackIcon && !res.isFallbackIcon);
            const bool keepOld = (res.isFallbackIcon && !it->second.isFallbackIcon && !versionChanged);
            if (!keepOld && (versionChanged || upgradedFromIcon || res.targetEdge >= it->second.targetEdge)) {
                const size_t oldBytes = it->second.bgra.size();
                m_thumbCacheBytes = (m_thumbCacheBytes >= oldBytes) ? (m_thumbCacheBytes - oldBytes) : 0;
                m_lruList.erase(it->second.lruIt);
                m_lruList.push_front(res.path);
                it->second.bgra = std::move(res.bgra);
                it->second.bmp.Reset();
                it->second.pxW = res.pxW;
                it->second.pxH = res.pxH;
                it->second.targetEdge = res.targetEdge;
                it->second.sizeBytes = res.sizeBytes;
                it->second.mtime = res.mtime;
                it->second.atFullRes = res.atFullRes;
                it->second.isFallbackIcon = res.isFallbackIcon;
                it->second.lruIt = m_lruList.begin();
                m_thumbCacheBytes += it->second.bgra.size();
            }
        } else {
            m_lruList.push_front(res.path);
            CachedThumb ct;
            ct.bgra = std::move(res.bgra);
            ct.pxW = res.pxW;
            ct.pxH = res.pxH;
            ct.targetEdge = res.targetEdge;
            ct.sizeBytes = res.sizeBytes;
            ct.mtime = res.mtime;
            ct.atFullRes = res.atFullRes;
            ct.isFallbackIcon = res.isFallbackIcon;
            ct.lruIt = m_lruList.begin();
            m_thumbCacheBytes += ct.bgra.size();
            m_thumbCache[res.path] = std::move(ct);
        }
        std::lock_guard<std::mutex> lock(m_thumbMu);
        if (auto fit = m_inFlightThumbs.find(res.path); fit != m_inFlightThumbs.end() && fit->second == res.gen) {
            m_inFlightThumbs.erase(fit);
        }
        m_failCount.erase(res.path);
        if (res.isFallbackIcon) {
            int retries = ++m_fallbackRetries[res.path];
            if (retries <= kMaxFallbackThumbRetries) {
                int delay = (retries <= 2) ? 1000 : ((retries <= 4) ? 2500 : 5000);
                nextRetryMs = (nextRetryMs == 0) ? delay : std::min(nextRetryMs, delay);
            }
        } else {
            m_fallbackRetries.erase(res.path);
        }
    }
    if (nextRetryMs > 0 && m_hwnd && IsWindow(m_hwnd)) {
        SetTimer(m_hwnd, kThumbRetryTimerId, static_cast<UINT>(nextRetryMs), nullptr);
    }
    EvictLruIfNeeded();
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void PhotosViewControl::EnsureD2D() {
    if (!m_d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
    if (!m_dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    if (m_dw && !m_fontHdr) {
        auto mk = [&](float sz, DWRITE_FONT_WEIGHT w, PCWSTR fam, ComPtr<IDWriteTextFormat>& out) {
            m_dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, sz, L"", &out);
            if (out) {
                out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        };
        mk(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, macui::kFontUi, m_fontHdr);
        mk(11.5f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontLabel);
        mk(10.5f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontUi, m_fontSmall);
        mk(12.0f, DWRITE_FONT_WEIGHT_NORMAL, macui::kFontIcon, m_fontGlyph);
        if (m_fontGlyph) m_fontGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void PhotosViewControl::DiscardD2D() {
    m_lastRtGen = 0;
    for (auto& kv : m_thumbCache) {
        kv.second.bmp.Reset();
    }
    m_brush.Reset();
    m_surface.Release();
}

std::wstring PhotosViewControl::ActiveDateLabelAtScroll(float scrollY) const {
    if (m_groups.empty()) return L"";
    const MonthGroup* cur = &m_groups.front();
    for (const auto& g : m_groups) {
        if (g.headerY <= scrollY + 60.0f) cur = &g;
        else break;
    }
    return cur->label;
}

void PhotosViewControl::Paint(HDC targetDc) {
    EnsureD2D();
    if (!m_d2d || !m_dw) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int pxW = std::max(1, static_cast<int>(rc.right - rc.left));
    int pxH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    float viewW = macui::PxToDip(pxW, m_dpiScale);
    float viewH = macui::PxToDip(pxH, m_dpiScale);

    if (std::fabs(viewW - m_lastLayoutW) > 1.0f) RebuildLayout(viewW);
    QueueViewportThumbs(viewW, viewH);

    ID2D1DCRenderTarget* rt = m_surface.Begin(m_d2d.Get(), pxW, pxH, m_dpiScale, false);
    if (!rt) return;

    const uint64_t rtGen = m_surface.RenderTargetGen();
    if (rtGen != m_lastRtGen) {
        // Render target was created or recreated (DPI change / device lost):
        // drop stale GPU bitmaps; CPU bgra pixels stay cached for instant re-upload.
        for (auto& kv : m_thumbCache) {
            kv.second.bmp.Reset();
        }
        m_brush.Reset();
        m_lastRtGen = rtGen;
    }

    if (!m_brush) {
        rt->CreateSolidColorBrush(macui::kCanvasD2D(), &m_brush);
    }
    ComPtr<ID2D1SolidColorBrush> br = m_brush;
    if (br) {
        // Background harmonized with theme canvas
        COLORREF cRef = macui::GetThemeCanvasColorRef(m_theme);
        const float bgAlpha = (m_theme.backdropMode == 3) ? 0.62f * m_theme.UltraScrimScale() : ((m_theme.backdropMode == 2) ? 0.20f : 1.0f);
        rt->Clear(D2D1::ColorF(GetRValue(cRef) / 255.0f, GetGValue(cRef) / 255.0f, GetBValue(cRef) / 255.0f, bgAlpha));

        const D2D1_COLOR_F accent = macui::GetThemeAccentD2D(m_theme);

        // 1. Subfolder quick-nav pills
        for (int i = 0; i < static_cast<int>(m_folders.size()); i++) {
            const auto& fp = m_folders[i];
            D2D1_RECT_F r = D2D1::RectF(fp.rect.left, fp.rect.top - m_scrollY, fp.rect.right, fp.rect.bottom - m_scrollY);
            if (r.bottom < 0 || r.top > viewH) continue;
            bool hov = (i == m_hoverFolder);
            macui::DrawLiquidGlassPill(rt, br.Get(), r, 7.0f, false, hov, macui::GetEffectiveAccentRgb(m_theme));
            br->SetColor(accent);
            WCHAR fg = L'\uE8B7';
            rt->DrawTextW(&fg, 1, m_fontGlyph.Get(), D2D1::RectF(r.left + 6.0f, r.top, r.left + 26.0f, r.bottom), br.Get());
            br->SetColor(macui::D2DColor(0xECEFF5, 0.96f));
            rt->DrawTextW(fp.item.name.c_str(), static_cast<UINT32>(fp.item.name.size()), m_fontLabel.Get(),
                          D2D1::RectF(r.left + 27.0f, r.top, r.right - 8.0f, r.bottom), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // 2. Month/Year group headers
        for (const auto& g : m_groups) {
            float hy = g.headerY - m_scrollY;
            if (hy + kGroupHeaderH >= 0 && hy <= viewH) {
                br->SetColor(macui::D2DColor(0xF5F6F8, 0.94f));
                std::wstring hdr = g.label + L"   \u00b7   " + std::to_wstring(g.tileIndices.size());
                rt->DrawTextW(hdr.c_str(), static_cast<UINT32>(hdr.size()), m_fontHdr.Get(),
                              D2D1::RectF(kPadX, hy, viewW - 24.0f, hy + kGroupHeaderH), br.Get());
            }
        }

        // 3. Masonry photo tiles
        for (int i = 0; i < static_cast<int>(m_tiles.size()); i++) {
            const auto& t = m_tiles[i];
            D2D1_RECT_F dr = D2D1::RectF(t.rect.left, t.rect.top - m_scrollY, t.rect.right, t.rect.bottom - m_scrollY);
            if (dr.bottom < -4.0f || dr.top > viewH + 4.0f) continue;

            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(dr, 6.0f, 6.0f);
            bool sel = (m_selectedTiles.find(i) != m_selectedTiles.end());
            bool hov = (i == m_hoverTile);

            auto cit = m_thumbCache.find(t.item.fullPath);
            auto ensureBmp = [&](CachedThumb& entry) {
                if (!entry.bmp && !entry.bgra.empty()) {
                    D2D1_BITMAP_PROPERTIES bp{};
                    bp.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                    bp.dpiX = 96.0f;
                    bp.dpiY = 96.0f;
                    rt->CreateBitmap(
                        D2D1::SizeU(static_cast<UINT32>(entry.pxW), static_cast<UINT32>(entry.pxH)),
                        entry.bgra.data(), static_cast<UINT32>(entry.pxW * 4), bp, &entry.bmp);
                }
            };
            if (cit != m_thumbCache.end()) ensureBmp(cit->second);
            if (cit != m_thumbCache.end() && cit->second.bmp) {
                // Touch LRU
                m_lruList.splice(m_lruList.begin(), m_lruList, cit->second.lruIt);
                cit->second.lruIt = m_lruList.begin();

                // Aspect-fill crop via bitmap brush inside rounded rect
                float tw = dr.right - dr.left;
                float th = dr.bottom - dr.top;
                float bw = static_cast<float>(cit->second.pxW);
                float bh = static_cast<float>(cit->second.pxH);
                float scale = std::max(tw / bw, th / bh);
                float ox = dr.left + (tw - bw * scale) * 0.5f;
                float oy = dr.top + (th - bh * scale) * 0.5f;
                ComPtr<ID2D1BitmapBrush> bb;
                HRESULT bhr = rt->CreateBitmapBrush(cit->second.bmp.Get(), &bb);
                if (FAILED(bhr) || !bb) {
                    cit->second.bmp.Reset();
                    ensureBmp(cit->second);
                    if (cit->second.bmp) {
                        bb.Reset();
                        bhr = rt->CreateBitmapBrush(cit->second.bmp.Get(), &bb);
                    }
                }
                if (SUCCEEDED(bhr) && bb) {
                    bb->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(ox, oy));
                    rt->FillRoundedRectangle(rr, bb.Get());
                } else if (cit->second.bmp) {
                    float srcW = std::min(bw, tw / scale);
                    float srcH = std::min(bh, th / scale);
                    float sx0 = (bw - srcW) * 0.5f;
                    float sy0 = (bh - srcH) * 0.5f;
                    rt->DrawBitmap(cit->second.bmp.Get(), dr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                                   D2D1::RectF(sx0, sy0, sx0 + srcW, sy0 + srcH));
                } else {
                    br->SetColor(macui::D2DColor(0x1F222C, 0.90f));
                    rt->FillRoundedRectangle(rr, br.Get());
                }
            } else {
                br->SetColor(macui::D2DColor(0x1F222C, 0.90f));
                rt->FillRoundedRectangle(rr, br.Get());
            }

            // Video badge
            if (t.isVideo) {
                D2D1_ROUNDED_RECT badge = D2D1::RoundedRect(D2D1::RectF(dr.left + 6.0f, dr.bottom - 24.0f, dr.left + 26.0f, dr.bottom - 6.0f), 4.0f, 4.0f);
                br->SetColor(macui::D2DColor(0x000000, 0.62f));
                rt->FillRoundedRectangle(badge, br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.96f));
                WCHAR pg = L'\uE768';
                rt->DrawTextW(&pg, 1, m_fontGlyph.Get(), badge.rect, br.Get());
            }

            // Hover scrim + filename + dimensions
            if (hov) {
                D2D1_RECT_F scrim = D2D1::RectF(dr.left, dr.bottom - 34.0f, dr.right, dr.bottom);
                br->SetColor(macui::D2DColor(0x000000, 0.62f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(scrim, 6.0f, 6.0f), br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.96f));
                rt->DrawTextW(t.item.name.c_str(), static_cast<UINT32>(t.item.name.size()), m_fontSmall.Get(),
                              D2D1::RectF(dr.left + 8.0f, dr.bottom - 28.0f, dr.right - 8.0f, dr.bottom - 14.0f),
                              br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                if (t.origW > 0 && t.origH > 0) {
                    std::wstring dim = std::to_wstring(t.origW) + L"\u00d7" + std::to_wstring(t.origH);
                    br->SetColor(macui::D2DColor(0xC5CCD9, 0.92f));
                    rt->DrawTextW(dim.c_str(), static_cast<UINT32>(dim.size()), m_fontSmall.Get(),
                                  D2D1::RectF(dr.left + 8.0f, dr.bottom - 16.0f, dr.right - 8.0f, dr.bottom - 3.0f),
                                  br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }

            // Color tag dot (top-right)
            if (uint8_t tag = GetFileTag(t.item.fullPath); tag != 0) {
                uint32_t rgb = GetTagColorRgb(tag);
                float tx = dr.right - 11.0f;
                float ty = dr.top + 11.0f;
                br->SetColor(macui::D2DColor(0x0D0F14, 0.85f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, ty), 6.2f, 6.2f), br.Get());
                br->SetColor(macui::D2DColor(rgb, 1.0f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, ty), 4.6f, 4.6f), br.Get());
            }

            // Selection border & check pill
            if (sel) {
                br->SetColor(accent);
                rt->DrawRoundedRectangle(rr, br.Get(), 2.6f);
                D2D1_ELLIPSE chk = D2D1::Ellipse(D2D1::Point2F(dr.left + 13.0f, dr.top + 13.0f), 8.5f, 8.5f);
                br->SetColor(accent);
                rt->FillEllipse(chk, br.Get());
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.98f));
                rt->DrawLine(D2D1::Point2F(dr.left + 9.2f, dr.top + 13.2f), D2D1::Point2F(dr.left + 12.0f, dr.top + 16.0f), br.Get(), 1.8f);
                rt->DrawLine(D2D1::Point2F(dr.left + 12.0f, dr.top + 16.0f), D2D1::Point2F(dr.left + 17.0f, dr.top + 10.2f), br.Get(), 1.8f);
            } else if (hov) {
                br->SetColor(macui::D2DColor(0xFFFFFF, 0.35f));
                rt->DrawRoundedRectangle(rr, br.Get(), 1.0f);
            }
        }

        // Empty state
        if (m_tiles.empty() && m_folders.empty()) {
            br->SetColor(macui::D2DColor(0x8E96A8, 0.85f));
            m_fontLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            PCWSTR msg = maci18n::T(L"No photos or videos in this folder",
                                    L"Aucune photo ou vid\u00e9o dans ce dossier",
                                    L"\u6b64\u6587\u4ef6\u5939\u4e2d\u6ca1\u6709\u7167\u7247\u6216\u89c6\u9891");
            rt->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), m_fontLabel.Get(),
                          D2D1::RectF(0, 0, viewW, viewH), br.Get());
            m_fontLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // 4. Right scrollbar + Arke-style floating date scrubber pill
        if (m_contentH > viewH + 2.0f) {
            float maxScroll = m_contentH - viewH;
            float thumbH = std::clamp((viewH / m_contentH) * viewH, 32.0f, viewH - 20.0f);
            float thumbY = (m_scrollY / maxScroll) * (viewH - thumbH);
            float trackX = viewW - kScrollbarW + 3.0f;
            D2D1_ROUNDED_RECT thumbRr = D2D1::RoundedRect(
                D2D1::RectF(trackX, thumbY + 2.0f, trackX + (m_hoverScrollbar || m_draggingScrollbar ? 6.0f : 4.5f), thumbY + thumbH - 2.0f),
                3.0f, 3.0f);
            br->SetColor(macui::D2DColor(0xFFFFFF, (m_hoverScrollbar || m_draggingScrollbar || m_scrollingActive) ? 0.50f : 0.22f));
            rt->FillRoundedRectangle(thumbRr, br.Get());

            if (m_scrollingActive || m_draggingScrollbar || m_hoverScrollbar) {
                std::wstring dateLbl = ActiveDateLabelAtScroll(m_scrollY);
                if (!dateLbl.empty()) {
                    float pillW = std::clamp(22.0f + dateLbl.size() * 6.8f, 76.0f, 130.0f);
                    float py = std::clamp(thumbY + thumbH * 0.5f - 12.0f, 8.0f, viewH - 32.0f);
                    D2D1_RECT_F pr = D2D1::RectF(viewW - kScrollbarW - pillW - 6.0f, py, viewW - kScrollbarW - 6.0f, py + 24.0f);
                    D2D1_ROUNDED_RECT prr = D2D1::RoundedRect(pr, 12.0f, 12.0f);
                    br->SetColor(macui::D2DColor(0x10131A, 0.88f));
                    rt->FillRoundedRectangle(prr, br.Get());
                    br->SetColor(macui::D2DColor(0xFFFFFF, 0.20f));
                    rt->DrawRoundedRectangle(prr, br.Get(), 1.0f);
                    br->SetColor(macui::D2DColor(0xF5F6F8, 0.96f));
                    m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    rt->DrawTextW(dateLbl.c_str(), static_cast<UINT32>(dateLbl.size()), m_fontSmall.Get(), pr, br.Get());
                    m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }
        }
        m_autoScroll.DrawIndicator(rt, br.Get(), macui::GetEffectiveAccentRgb(m_theme));
    }

    bool ok = false;
    if (targetDc) {
        ok = m_surface.EndAndBlit(targetDc);
    } else {
        HDC hdc = GetDC(m_hwnd);
        ok = m_surface.EndAndBlit(hdc);
        ReleaseDC(m_hwnd, hdc);
    }
    if (!ok) {
        DiscardD2D();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void PhotosViewControl::StartScrollTimer() {
    m_scrollingActive = true;
    SetTimer(m_hwnd, kScrubHideTimerId, 950, nullptr);
    if (m_hwnd && !m_scrollTimerRunning) {
        if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
        QueryPerformanceCounter(&m_lastScrollQpc);
        m_scrollTimerRunning = true;
        m_scrollPacer.Start(m_hwnd, WM_APP_PV_SCROLL_TICK);
    }
}

void PhotosViewControl::StopScrollTimer() {
    if (m_scrollTimerRunning) {
        m_scrollTimerRunning = false;
        m_scrollPacer.Stop();
    }
}

int PhotosViewControl::HitTestTile(float dipX, float dipY) const {
    float vy = dipY + m_scrollY;
    for (int i = 0; i < static_cast<int>(m_tiles.size()); i++) {
        const auto& r = m_tiles[i].rect;
        if (dipX >= r.left && dipX <= r.right && vy >= r.top && vy <= r.bottom) return i;
    }
    return -1;
}

int PhotosViewControl::HitTestFolder(float dipX, float dipY) const {
    float vy = dipY + m_scrollY;
    for (int i = 0; i < static_cast<int>(m_folders.size()); i++) {
        const auto& r = m_folders[i].rect;
        if (dipX >= r.left && dipX <= r.right && vy >= r.top && vy <= r.bottom) return i;
    }
    return -1;
}

std::vector<FinderItem> PhotosViewControl::GetSelectedItems() const {
    std::vector<FinderItem> out;
    out.reserve(m_selectedTiles.size());
    for (int idx : m_selectedTiles) {
        if (idx >= 0 && idx < static_cast<int>(m_tiles.size())) out.push_back(m_tiles[idx].item);
    }
    return out;
}

std::vector<std::wstring> PhotosViewControl::GetSelectedPaths() const {
    std::vector<std::wstring> out;
    for (int idx : m_selectedTiles) {
        if (idx >= 0 && idx < static_cast<int>(m_tiles.size())) out.push_back(m_tiles[idx].item.fullPath);
    }
    return out;
}

void PhotosViewControl::SelectAll() {
    m_selectedTiles.clear();
    for (int i = 0; i < static_cast<int>(m_tiles.size()); i++) m_selectedTiles.insert(i);
    if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
    Invalidate();
}

bool PhotosViewControl::StepSelection(int delta, FinderItem& outItem) {
    if (m_tiles.empty()) return false;
    int cur = (m_focusTile >= 0) ? m_focusTile : (m_selectedTiles.empty() ? 0 : *m_selectedTiles.begin());
    int next = std::clamp(cur + delta, 0, static_cast<int>(m_tiles.size()) - 1);
    m_selectedTiles.clear();
    m_selectedTiles.insert(next);
    m_focusTile = next;
    m_anchorTile = next;
    outItem = m_tiles[next].item;
    if (m_hwnd) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
        if (m_tiles[next].rect.top < m_scrollY) m_targetScrollY = m_scrollY = std::max(0.0f, m_tiles[next].rect.top - 24.0f);
        else if (m_tiles[next].rect.bottom > m_scrollY + vh) m_targetScrollY = m_scrollY = std::max(0.0f, m_tiles[next].rect.bottom - vh + 24.0f);
        Invalidate();
    }
    if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
    return true;
}

LRESULT CALLBACK PhotosViewControl::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<PhotosViewControl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<PhotosViewControl*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->m_hwnd = hwnd;
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->OnMessage(msg, wParam, lParam);
}

LRESULT PhotosViewControl::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            m_autoScroll.Stop(m_hwnd);
            StopScrollTimer();
            m_scrollPacer.Shutdown();
            return 0;
        case WM_SIZE: {
            float vw = macui::PxToDip(LOWORD(lParam), m_dpiScale);
            if (vw > 1.0f) RebuildLayout(vw);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            Paint(hdc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
            }
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if ((GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0) {
                AdjustColumns(delta);
                return 0;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            float maxScroll = std::max(0.0f, m_contentH - vh);
            const bool wasRunning = m_scrollTimerRunning;
            m_targetScrollY = std::clamp(m_targetScrollY - (delta / 120.0f) * 96.0f, 0.0f, maxScroll);
            StartScrollTimer();
            if (!wasRunning) {
                float initDt = 1.0f / static_cast<float>(macui::GetMonitorRefreshHz(m_hwnd));
                float alpha = 1.0f - std::exp(-kScrollDecay * initDt);
                m_scrollY = std::clamp(m_scrollY + (m_targetScrollY - m_scrollY) * alpha, 0.0f, maxScroll);
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            float maxScroll = std::max(0.0f, m_contentH - vh);
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            if (m_autoScroll.Begin(m_hwnd, dx, dy, maxScroll)) {
                m_scrollingActive = true;
                StartScrollTimer();
                Paint();
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            if (m_autoScroll.OnMiddleUp(m_hwnd)) {
                StopScrollTimer();
                SetTimer(m_hwnd, kScrubHideTimerId, 700, nullptr);
                Paint();
            }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            break;
        }
        case WM_KILLFOCUS: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
            }
            break;
        }
        case WM_CAPTURECHANGED: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            break;
        }
        case WM_APP_PV_SCROLL_TICK: {
            if (!m_scrollTimerRunning) {
                m_scrollPacer.AckTick();
                return 0;
            }
            if (m_qpcFreq.QuadPart <= 0) QueryPerformanceFrequency(&m_qpcFreq);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            float dtSec = (m_lastScrollQpc.QuadPart > 0 && m_qpcFreq.QuadPart > 0)
                ? static_cast<float>(now.QuadPart - m_lastScrollQpc.QuadPart) / static_cast<float>(m_qpcFreq.QuadPart)
                : (1.0f / 60.0f);
            m_lastScrollQpc = now;
            dtSec = std::clamp(dtSec, 0.001f, 0.050f);

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            float maxScroll = std::max(0.0f, m_contentH - vh);
            if (m_autoScroll.active) {
                if (m_autoScroll.Step(m_hwnd, m_dpiScale, dtSec, m_scrollY, m_targetScrollY, maxScroll)) {
                    m_scrollingActive = true;
                    SetTimer(m_hwnd, kScrubHideTimerId, 950, nullptr);
                }
                Paint();
                m_scrollPacer.AckTick();
                return 0;
            }
            float diff = m_targetScrollY - m_scrollY;
            if (std::fabs(diff) <= 0.35f) {
                m_scrollY = m_targetScrollY;
                StopScrollTimer();
            } else {
                float alpha = 1.0f - std::exp(-kScrollDecay * dtSec);
                m_scrollY += diff * alpha;
            }
            m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);
            Paint();
            m_scrollPacer.AckTick();
            return 0;
        }
        case WM_TIMER:
            if (wParam == kScrubHideTimerId) {
                KillTimer(m_hwnd, kScrubHideTimerId);
                if (!m_draggingScrollbar) {
                    m_scrollingActive = false;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            } else if (wParam == kThumbRetryTimerId) {
                KillTimer(m_hwnd, kThumbRetryTimerId);
                // Refresh size/mtime of any tile still displaying a fallback icon so
                // QueueViewportThumbs picks up freshly finalized video thumbnails cleanly.
                bool anyPending = false;
                for (auto& t : m_tiles) {
                    auto cit = m_thumbCache.find(t.item.fullPath);
                    if (cit == m_thumbCache.end() || !cit->second.isFallbackIcon) continue;
                    WIN32_FILE_ATTRIBUTE_DATA fad{};
                    if (GetFileAttributesExW(t.item.fullPath.c_str(), GetFileExInfoStandard, &fad)) {
                        t.item.sizeBytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                        t.item.modifiedTime = fad.ftLastWriteTime;
                    }
                    anyPending = true;
                }
                if (anyPending) InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            if (m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(rc.right - rc.left, m_dpiScale);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            if (m_contentH > vh + 2.0f && dx >= vw - kScrollbarW - 4.0f) {
                m_draggingScrollbar = true;
                m_scrollingActive = true;
                StopScrollTimer();
                SetCapture(m_hwnd);
                POINT livePt{};
                GetCursorPos(&livePt);
                ScreenToClient(m_hwnd, &livePt);
                float liveDy = macui::PxToDip(livePt.y, m_dpiScale);
                float ratio = std::clamp(liveDy / std::max(1.0f, vh), 0.0f, 1.0f);
                m_scrollY = m_targetScrollY = ratio * (m_contentH - vh);
                Paint();
                return 0;
            }
            int fIdx = HitTestFolder(dx, dy);
            if (fIdx >= 0) {
                if (m_cb.onOpenItem) m_cb.onOpenItem(m_folders[fIdx].item);
                return 0;
            }
            int tIdx = HitTestTile(dx, dy);
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            m_dragCandidate = false;
            m_dragCollapseOnUp = false;
            m_dragTileIdx = -1;
            if (tIdx >= 0) {
                if (shift && m_anchorTile >= 0) {
                    if (!ctrl) m_selectedTiles.clear();
                    int a = std::min(m_anchorTile, tIdx);
                    int b = std::max(m_anchorTile, tIdx);
                    for (int k = a; k <= b; k++) m_selectedTiles.insert(k);
                } else if (ctrl) {
                    if (m_selectedTiles.count(tIdx)) m_selectedTiles.erase(tIdx);
                    else m_selectedTiles.insert(tIdx);
                    m_anchorTile = tIdx;
                } else if (m_selectedTiles.count(tIdx) && m_selectedTiles.size() > 1) {
                    // Keep multi-selection intact in case the user starts dragging all selected items.
                    m_dragCollapseOnUp = true;
                } else {
                    m_selectedTiles.clear();
                    m_selectedTiles.insert(tIdx);
                    m_anchorTile = tIdx;
                }
                m_focusTile = tIdx;
                m_dragCandidate = true;
                m_dragTileIdx = tIdx;
                m_dragDownPx = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            } else if (!ctrl && !shift) {
                m_selectedTiles.clear();
            }
            if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP:
            if (m_draggingScrollbar) {
                m_draggingScrollbar = false;
                ReleaseCapture();
                SetTimer(m_hwnd, kScrubHideTimerId, 700, nullptr);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (m_dragCollapseOnUp && m_dragTileIdx >= 0) {
                m_selectedTiles.clear();
                m_selectedTiles.insert(m_dragTileIdx);
                m_anchorTile = m_focusTile = m_dragTileIdx;
                if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            m_dragCandidate = false;
            m_dragCollapseOnUp = false;
            m_dragTileIdx = -1;
            return 0;
        case WM_LBUTTONDBLCLK: {
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int tIdx = HitTestTile(dx, dy);
            if (tIdx >= 0 && m_cb.onOpenItem) m_cb.onOpenItem(m_tiles[tIdx].item);
            return 0;
        }
        case WM_RBUTTONUP: {
            SetFocus(m_hwnd);
            if (m_cb.onFocusAcquired) m_cb.onFocusAcquired();
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            int tIdx = HitTestTile(dx, dy);
            bool onItem = (tIdx >= 0);
            if (onItem && m_selectedTiles.find(tIdx) == m_selectedTiles.end()) {
                m_selectedTiles.clear();
                m_selectedTiles.insert(tIdx);
                m_focusTile = m_anchorTile = tIdx;
                if (m_cb.onSelectionChanged) m_cb.onSelectionChanged();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            POINT sp{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(m_hwnd, &sp);
            if (m_cb.onContextMenu) m_cb.onContextMenu(sp, onItem);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (m_autoScroll.active) {
                m_autoScroll.UpdateCursor(m_hwnd, m_dpiScale);
                return 0;
            }
            float dx = macui::PxToDip(GET_X_LPARAM(lParam), m_dpiScale);
            float dy = macui::PxToDip(GET_Y_LPARAM(lParam), m_dpiScale);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            float vw = macui::PxToDip(rc.right - rc.left, m_dpiScale);
            float vh = macui::PxToDip(rc.bottom - rc.top, m_dpiScale);
            if (m_draggingScrollbar && m_contentH > vh) {
                StopScrollTimer();
                POINT livePt{};
                GetCursorPos(&livePt);
                ScreenToClient(m_hwnd, &livePt);
                float liveDy = macui::PxToDip(livePt.y, m_dpiScale);
                float ratio = std::clamp(liveDy / std::max(1.0f, vh), 0.0f, 1.0f);
                m_scrollY = m_targetScrollY = ratio * (m_contentH - vh);
                Paint();
                return 0;
            }
            if (m_dragCandidate && (wParam & MK_LBUTTON) != 0) {
                int cx = std::abs(GET_X_LPARAM(lParam) - m_dragDownPx.x);
                int cy = std::abs(GET_Y_LPARAM(lParam) - m_dragDownPx.y);
                if (cx >= GetSystemMetrics(SM_CXDRAG) || cy >= GetSystemMetrics(SM_CYDRAG)) {
                    m_dragCandidate = false;
                    m_dragCollapseOnUp = false;
                    m_dragTileIdx = -1;
                    if (GetCapture() == m_hwnd) ReleaseCapture();
                    if (m_cb.onBeginDrag) m_cb.onBeginDrag();
                    return 0;
                }
            }
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            bool hScroll = (m_contentH > vh + 2.0f && dx >= vw - kScrollbarW - 6.0f);
            int hf = HitTestFolder(dx, dy);
            int ht = (hf >= 0) ? -1 : HitTestTile(dx, dy);
            if (hScroll != m_hoverScrollbar || hf != m_hoverFolder || ht != m_hoverTile) {
                m_hoverScrollbar = hScroll;
                m_hoverFolder = hf;
                m_hoverTile = ht;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverTile != -1 || m_hoverFolder != -1 || m_hoverScrollbar) {
                m_hoverTile = -1;
                m_hoverFolder = -1;
                m_hoverScrollbar = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE && m_autoScroll.active) {
                m_autoScroll.Stop(m_hwnd);
                StopScrollTimer();
                Paint();
                return 0;
            }
            if (wParam == VK_SPACE) {
                if (m_cb.onRequestQuickLook) m_cb.onRequestQuickLook();
                return 0;
            }
            if (wParam == VK_RETURN && !m_selectedTiles.empty()) {
                int idx = *m_selectedTiles.begin();
                if (idx >= 0 && idx < static_cast<int>(m_tiles.size()) && m_cb.onOpenItem) {
                    m_cb.onOpenItem(m_tiles[idx].item);
                }
                return 0;
            }
            if (wParam == VK_LEFT || wParam == VK_UP) {
                FinderItem unused;
                StepSelection(wParam == VK_LEFT ? -1 : -m_cols, unused);
                return 0;
            }
            if (wParam == VK_RIGHT || wParam == VK_DOWN) {
                FinderItem unused;
                StepSelection(wParam == VK_RIGHT ? 1 : m_cols, unused);
                return 0;
            }
            break;
        }
        case WM_APP_PV_ASPECT:
            ApplyAspectUpdates();
            return 0;
        case WM_APP_PV_THUMB:
            ApplyThumbUpdates();
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace finder
