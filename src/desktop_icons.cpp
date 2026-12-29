#include "desktop_icons.h"
#include "mac_glass_menu.h"
#include "mac_gradient_theme.h"
#include "mac_i18n.h"
#include "mac_icon_pack.h"
#include "shell_context_actions.h"
#include "windhawk_shim.h"

#include <commoncontrols.h>
#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <set>

using Microsoft::WRL::ComPtr;

namespace {

#ifndef LVS_EX_TRANSPARENTBKGND
constexpr DWORD kLvExTransparentBkgnd = 0x00400000;
#else
constexpr DWORD kLvExTransparentBkgnd = LVS_EX_TRANSPARENTBKGND;
#endif

#ifndef LVS_EX_TRANSPARENTSHADOWTEXT
constexpr DWORD kLvExTransparentShadowText = 0x00800000;
#else
constexpr DWORD kLvExTransparentShadowText = LVS_EX_TRANSPARENTSHADOWTEXT;
#endif

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

bool EndsWithCaseInsensitive(const std::wstring& s, PCWSTR suffix) {
    size_t slen = wcslen(suffix);
    if (s.size() < slen) return false;
    return _wcsicmp(s.c_str() + (s.size() - slen), suffix) == 0;
}

std::wstring ParentDirOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    return path.substr(0, pos);
}

std::wstring KnownDirPath(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring res;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        res = p;
        CoTaskMemFree(p);
    }
    return res;
}

std::wstring BuildUniquePath(const std::wstring& dir, const std::wstring& base, const std::wstring& ext) {
    std::wstring candidate = dir + L"\\" + base + ext;
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }
    for (int i = 2; i < 1000; i++) {
        candidate = dir + L"\\" + base + L" (" + std::to_wstring(i) + L")" + ext;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }
    return dir + L"\\" + base + ext;
}

bool IsExecutableItem(const DesktopItem& item) {
    if (item.isFolder || item.isRecycleBin) return false;
    return EndsWithCaseInsensitive(item.fullPath, L".exe") ||
           EndsWithCaseInsensitive(item.fullPath, L".lnk") ||
           EndsWithCaseInsensitive(item.fullPath, L".bat") ||
           EndsWithCaseInsensitive(item.fullPath, L".cmd") ||
           EndsWithCaseInsensitive(item.fullPath, L".ps1") ||
           EndsWithCaseInsensitive(item.fullPath, L".msi");
}

std::wstring ResolveShortcutTarget(const std::wstring& lnkPath) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link))) || !link) {
        return L"";
    }
    ComPtr<IPersistFile> pf;
    if (FAILED(link.As(&pf)) || !pf) return L"";
    if (FAILED(pf->Load(lnkPath.c_str(), STGM_READ))) return L"";
    WCHAR target[MAX_PATH * 2]{};
    WIN32_FIND_DATAW fd{};
    if (SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), &fd, SLGP_RAWPATH)) && target[0]) {
        return target;
    }
    return L"";
}

std::wstring NormalizeFSPath(std::wstring p) {
    for (auto& ch : p) {
        if (ch == L'/') ch = L'\\';
    }
    while (p.size() > 3 && p.back() == L'\\') {
        p.pop_back();
    }
    return p;
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

struct UniquePidl {
    PIDLIST_ABSOLUTE ptr = nullptr;
    UniquePidl() = default;
    ~UniquePidl() {
        if (ptr) CoTaskMemFree(ptr);
    }
    UniquePidl(const UniquePidl&) = delete;
    UniquePidl& operator=(const UniquePidl&) = delete;
    UniquePidl(UniquePidl&& other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
    UniquePidl& operator=(UniquePidl&& other) noexcept {
        if (this != &other) {
            if (ptr) CoTaskMemFree(ptr);
            ptr = other.ptr;
            other.ptr = nullptr;
        }
        return *this;
    }
    PIDLIST_ABSOLUTE* OutParam() {
        if (ptr) {
            CoTaskMemFree(ptr);
            ptr = nullptr;
        }
        return &ptr;
    }
    PIDLIST_ABSOLUTE Get() const { return ptr; }
    bool Valid() const { return ptr != nullptr; }
};

class DesktopDropSource final : public IDropSource {
   public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppvObject = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (refs == 0) delete this;
        return refs;
    }
    IFACEMETHODIMP QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        if (escapePressed) return DRAGDROP_S_CANCEL;
        if ((keyState & (MK_LBUTTON | MK_RBUTTON)) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }
    IFACEMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

   private:
    LONG m_ref = 1;
};

class HdropEnumFormatEtc final : public IEnumFORMATETC {
   public:
    explicit HdropEnumFormatEtc(std::vector<FORMATETC> fmts, ULONG index = 0)
        : m_fmts(std::move(fmts)), m_index(index) {}
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
            *ppvObject = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (refs == 0) delete this;
        return refs;
    }
    IFACEMETHODIMP Next(ULONG celt, FORMATETC* rgelt, ULONG* pceltFetched) override {
        if (!rgelt) return E_POINTER;
        ULONG got = 0;
        while (got < celt && m_index < m_fmts.size()) {
            rgelt[got++] = m_fmts[m_index++];
        }
        if (pceltFetched) *pceltFetched = got;
        return (got == celt) ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Skip(ULONG celt) override {
        m_index = std::min<ULONG>(static_cast<ULONG>(m_fmts.size()), m_index + celt);
        return (m_index < m_fmts.size()) ? S_OK : S_FALSE;
    }
    IFACEMETHODIMP Reset() override {
        m_index = 0;
        return S_OK;
    }
    IFACEMETHODIMP Clone(IEnumFORMATETC** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = new HdropEnumFormatEtc(m_fmts, m_index);
        return S_OK;
    }

   private:
    LONG m_ref = 1;
    std::vector<FORMATETC> m_fmts;
    ULONG m_index = 0;
};

class HdropDataObject final : public IDataObject {
   public:
    explicit HdropDataObject(std::vector<std::wstring> paths)
        : m_paths(std::move(paths)),
          m_cfFileNameW(static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILENAMEW))),
          m_cfPreferredEffect(static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT))) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppvObject = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (refs == 0) delete this;
        return refs;
    }
    IFACEMETHODIMP GetData(FORMATETC* pfe, STGMEDIUM* pmed) override {
        if (!pfe || !pmed) return E_POINTER;
        ZeroMemory(pmed, sizeof(*pmed));
        if ((pfe->tymed & TYMED_HGLOBAL) == 0) {
            return DV_E_FORMATETC;
        }
        if (pfe->cfFormat == CF_HDROP) {
            size_t chars = 1;
            for (const auto& p : m_paths) chars += p.size() + 1;
            SIZE_T bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, bytes);
            if (!hg) return E_OUTOFMEMORY;
            auto* df = static_cast<DROPFILES*>(GlobalLock(hg));
            if (!df) {
                GlobalFree(hg);
                return E_OUTOFMEMORY;
            }
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES));
            for (const auto& p : m_paths) {
                wmemcpy(dst, p.c_str(), p.size() + 1);
                dst += p.size() + 1;
            }
            *dst = L'\0';
            GlobalUnlock(hg);
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            pmed->pUnkForRelease = nullptr;
            return S_OK;
        }
        if (m_cfFileNameW && pfe->cfFormat == m_cfFileNameW && !m_paths.empty()) {
            const std::wstring& first = m_paths[0];
            SIZE_T bytes = (first.size() + 1) * sizeof(wchar_t);
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, bytes);
            if (!hg) return E_OUTOFMEMORY;
            if (void* dst = GlobalLock(hg)) {
                memcpy(dst, first.c_str(), bytes);
                GlobalUnlock(hg);
            }
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            return S_OK;
        }
        if (m_cfPreferredEffect && pfe->cfFormat == m_cfPreferredEffect) {
            HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, sizeof(DWORD));
            if (!hg) return E_OUTOFMEMORY;
            if (auto* eff = static_cast<DWORD*>(GlobalLock(hg))) {
                *eff = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
                GlobalUnlock(hg);
            }
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    IFACEMETHODIMP QueryGetData(FORMATETC* pfe) override {
        if (!pfe || (pfe->tymed & TYMED_HGLOBAL) == 0) return DV_E_FORMATETC;
        if (pfe->cfFormat == CF_HDROP) return S_OK;
        if (m_cfFileNameW && pfe->cfFormat == m_cfFileNameW && !m_paths.empty()) return S_OK;
        if (m_cfPreferredEffect && pfe->cfFormat == m_cfPreferredEffect) return S_OK;
        return DV_E_FORMATETC;
    }
    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pfeOut) override {
        if (pfeOut) ZeroMemory(pfeOut, sizeof(*pfeOut));
        return DATA_S_SAMEFORMATETC;
    }
    IFACEMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = nullptr;
        if (dwDirection != DATADIR_GET) return E_NOTIMPL;
        std::vector<FORMATETC> fmts;
        fmts.push_back({CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        if (m_cfFileNameW && !m_paths.empty()) {
            fmts.push_back({m_cfFileNameW, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        }
        if (m_cfPreferredEffect) {
            fmts.push_back({m_cfPreferredEffect, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL});
        }
        *ppenum = new HdropEnumFormatEtc(std::move(fmts));
        return S_OK;
    }
    IFACEMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

   private:
    LONG m_ref = 1;
    std::vector<std::wstring> m_paths;
    CLIPFORMAT m_cfFileNameW = 0;
    CLIPFORMAT m_cfPreferredEffect = 0;
};

bool OpenClipboardRetry(HWND owner) {
    for (int i = 0; i < 8; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(8);
    }
    return false;
}

bool SaveDesktopBitmapAsPng(HBITMAP hBmp, const std::wstring& outPath) {
    if (!hBmp || outPath.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapIgnoreAlpha, &wicBmp)) || !wicBmp) {
        return false;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || !enc) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr)) || !frame) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    UINT w = 0, h = 0;
    wicBmp->GetSize(&w, &h);
    frame->SetSize(w, h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(wicBmp.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(enc->Commit());
}

bool HasCFHdrop(IDataObject* dataObj) {
    if (!dataObj) return false;
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return dataObj->QueryGetData(&fe) == S_OK;
}

std::wstring PeekFirstDropPath(IDataObject* dataObj) {
    if (!dataObj) return L"";
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (FAILED(dataObj->GetData(&fe, &stg))) return L"";
    std::wstring res;
    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
        if (HDROP drop = static_cast<HDROP>(GlobalLock(stg.hGlobal))) {
            if (DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) > 0) {
                UINT len = DragQueryFileW(drop, 0, nullptr, 0);
                if (len > 0) {
                    res.assign(len, L'\0');
                    DragQueryFileW(drop, 0, res.data(), len + 1);
                }
            }
            GlobalUnlock(stg.hGlobal);
        }
    }
    ReleaseStgMedium(&stg);
    return res;
}

constexpr UINT_PTR kDesktopListSubclassId = 0x5103;

LRESULT CALLBACK DesktopListSubclassProc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR uIdSubclass, DWORD_PTR) {
    switch (msg) {
        case WM_NCCALCSIZE: {
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            if (style & (WS_VSCROLL | WS_HSCROLL)) {
                SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~(WS_VSCROLL | WS_HSCROLL));
            }
            break;
        }
        case WM_VSCROLL:
        case WM_HSCROLL:
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, DesktopListSubclassProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

}  // namespace

class DesktopDropTarget final : public IDropTarget {
   public:
    DesktopDropTarget(DesktopIcons* owner, HWND list);
    ~DesktopDropTarget() = default;

    void DetachOwner();

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;
    IFACEMETHODIMP DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    IFACEMETHODIMP DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    IFACEMETHODIMP DragLeave() override;
    IFACEMETHODIMP Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;

   private:
    void ComputeEffect(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect);

    LONG m_ref = 1;
    DesktopIcons* m_owner = nullptr;
    HWND m_list = nullptr;
    ComPtr<IDropTargetHelper> m_dropHelper;
    bool m_canAcceptExternal = false;
    std::wstring m_firstExtPath;
};

DesktopIcons::~DesktopIcons() {
    Detach();
}

std::wstring DesktopIcons::PositionsFilePath() const {
    std::wstring local = KnownDirPath(FOLDERID_LocalAppData);
    if (local.empty()) return L"desktop_icons.tsv";
    std::wstring dir = local + L"\\MacIslandDock";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\desktop_icons.tsv";
}

void DesktopIcons::LoadSavedPositions() {
    m_savedPos.clear();
    std::ifstream in(PositionsFilePath().c_str(), std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        try {
            int x = std::stoi(line.substr(0, t1));
            int y = std::stoi(line.substr(t1 + 1, t2 - t1 - 1));
            std::string utf8Key = line.substr(t2 + 1);
            int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Key.data(), static_cast<int>(utf8Key.size()), nullptr, 0);
            if (wlen > 0) {
                std::wstring key(wlen, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, utf8Key.data(), static_cast<int>(utf8Key.size()), key.data(), wlen);
                m_savedPos[key] = POINT{x, y};
            }
        } catch (...) {
        }
    }
}

void DesktopIcons::SavePositions() const {
    if (!m_list || m_items.empty()) return;
    std::unordered_map<std::wstring, POINT> merged = m_savedPos;
    for (size_t i = 0; i < m_items.size(); i++) {
        POINT pt{};
        if (ListView_GetItemPosition(m_list, static_cast<int>(i), &pt)) {
            std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
            merged[key] = pt;
        }
    }

    std::ofstream out(PositionsFilePath().c_str(), std::ios::binary | std::ios::trunc);
    if (!out) return;
    for (const auto& [k, pt] : merged) {
        int ulen = WideCharToMultiByte(CP_UTF8, 0, k.data(), static_cast<int>(k.size()), nullptr, 0, nullptr, nullptr);
        if (ulen <= 0) continue;
        std::string utf8(ulen, '\0');
        WideCharToMultiByte(CP_UTF8, 0, k.data(), static_cast<int>(k.size()), utf8.data(), ulen, nullptr, nullptr);
        out << pt.x << '\t' << pt.y << '\t' << utf8 << '\n';
    }
}

void DesktopIcons::ComputeWorkMargins(int* left, int* top, int* right, int* bottom) const {
    *left = static_cast<int>(std::lround(8.0f * m_dpiScale));
    *top = static_cast<int>(std::lround(56.0f * m_dpiScale));
    *right = static_cast<int>(std::lround(8.0f * m_dpiScale));
    *bottom = static_cast<int>(std::lround(12.0f * m_dpiScale));
}

std::pair<int, int> DesktopIcons::PixelToCell(POINT pt, int maxCols, int maxRows) const {
    int padX = static_cast<int>(std::lround(6.0f * m_dpiScale));
    int padY = static_cast<int>(std::lround(4.0f * m_dpiScale));
    int col = static_cast<int>(std::lround(static_cast<double>(pt.x - padX) / m_cellW));
    int row = static_cast<int>(std::lround(static_cast<double>(pt.y - padY) / m_cellH));
    col = std::clamp(col, 0, std::max(0, maxCols - 1));
    row = std::clamp(row, 0, std::max(0, maxRows - 1));
    return {col, row};
}

POINT DesktopIcons::CellToPixel(int col, int row) const {
    int padX = static_cast<int>(std::lround(6.0f * m_dpiScale));
    int padY = static_cast<int>(std::lround(4.0f * m_dpiScale));
    return POINT{col * m_cellW + padX, row * m_cellH + padY};
}

void DesktopIcons::CreateFontAndImageList() {
    DestroyFontAndImageList();
    m_iconPx = std::clamp(static_cast<int>(std::lround(44.0f * m_dpiScale)), 24, 128);
    m_cellW = static_cast<int>(std::lround(88.0f * m_dpiScale));
    m_cellH = static_cast<int>(std::lround(92.0f * m_dpiScale));

    m_imageList = ImageList_Create(m_iconPx, m_iconPx, ILC_COLOR32 | ILC_MASK, 64, 32);
    int fontPx = -static_cast<int>(std::lround(12.0f * m_dpiScale));
    m_font = CreateFontW(
        fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void DesktopIcons::DestroyFontAndImageList() {
    if (m_list) {
        ListView_SetImageList(m_list, nullptr, LVSIL_NORMAL);
    }
    if (m_imageList) {
        ImageList_Destroy(m_imageList);
        m_imageList = nullptr;
    }
    if (m_font) {
        DeleteObject(m_font);
        m_font = nullptr;
    }
}

bool DesktopIcons::Attach(HWND parentWallpaperWnd, float dpiScale) {
    Detach();
    if (!parentWallpaperWnd || !IsWindow(parentWallpaperWnd)) return false;

    m_parent = parentWallpaperWnd;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_userDesktop = KnownDirPath(FOLDERID_Desktop);
    m_publicDesktop = KnownDirPath(FOLDERID_PublicDesktop);
    m_iconsHidden = (WhShim_GetSettingInt(L"desktop.hideIcons", 0) != 0);
    m_snapToGrid = (WhShim_GetSettingInt(L"desktop.snapToGrid", 0) != 0);

    LoadSavedPositions();
    CreateFontAndImageList();

    RECT rc{};
    GetClientRect(m_parent, &rc);
    int ml = 0, mt = 0, mr = 0, mb = 0;
    ComputeWorkMargins(&ml, &mt, &mr, &mb);
    int w = std::max(100, static_cast<int>(rc.right - rc.left) - ml - mr);
    int h = std::max(100, static_cast<int>(rc.bottom - rc.top) - mt - mb);

    DWORD style = WS_CHILD | WS_CLIPSIBLINGS | LVS_ICON | LVS_ALIGNLEFT | LVS_EDITLABELS | LVS_NOSCROLL;
    m_list = CreateWindowExW(
        0, WC_LISTVIEWW, L"", style,
        ml, mt, w, h,
        m_parent, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(101)),
        GetModuleHandleW(nullptr), nullptr);
    if (!m_list) {
        DestroyFontAndImageList();
        m_parent = nullptr;
        return false;
    }

    constexpr DWORD kExStyle = LVS_EX_DOUBLEBUFFER | kLvExTransparentBkgnd | kLvExTransparentShadowText;
    ListView_SetExtendedListViewStyleEx(m_list, kExStyle, kExStyle);
    SetWindowTheme(m_list, L"Explorer", nullptr);
    SendMessageW(m_list, WM_UPDATEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    ListView_SetBkColor(m_list, CLR_NONE);
    ListView_SetTextBkColor(m_list, CLR_NONE);
    ListView_SetTextColor(m_list, RGB(255, 255, 255));
    if (m_font) {
        SendMessageW(m_list, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
    }
    if (m_imageList) {
        ListView_SetImageList(m_list, m_imageList, LVSIL_NORMAL);
    }
    ListView_SetIconSpacing(m_list, m_cellW, m_cellH);
    SetWindowSubclass(m_list, DesktopListSubclassProc, kDesktopListSubclassId, 0);
    ShowScrollBar(m_list, SB_BOTH, FALSE);

    // Allow Medium-integrity apps to drop files onto the UIAccess desktop.
    constexpr UINT kWmCopyGlobalData = 0x0049;
    for (HWND hw : {m_parent, m_list}) {
        ChangeWindowMessageFilterEx(hw, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(hw, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(hw, kWmCopyGlobalData, MSGFLT_ALLOW, nullptr);
    }

    DragAcceptFiles(m_parent, FALSE);
    m_dropTarget = new DesktopDropTarget(this, m_list);
    if (SUCCEEDED(RegisterDragDrop(m_list, m_dropTarget))) {
        m_dropTargetRegistered = true;
    } else {
        m_dropTarget->DetachOwner();
        m_dropTarget->Release();
        m_dropTarget = nullptr;
        m_dropTargetRegistered = false;
    }

    m_parentDropTarget = new DesktopDropTarget(this, m_list);
    if (SUCCEEDED(RegisterDragDrop(m_parent, m_parentDropTarget))) {
        m_parentDropTargetRegistered = true;
    } else {
        m_parentDropTarget->DetachOwner();
        m_parentDropTarget->Release();
        m_parentDropTarget = nullptr;
        m_parentDropTargetRegistered = false;
    }

    if (!m_dropTargetRegistered && !m_parentDropTargetRegistered) {
        DragAcceptFiles(m_parent, TRUE);
        DragAcceptFiles(m_list, TRUE);
    }

    Refresh();
    if (!m_iconsHidden) {
        ShowWindow(m_list, SW_SHOWNA);
    }
    StartWatcher();
    return true;
}

void DesktopIcons::Detach() {
    SetDropHighlight(-1);
    if (m_dragging) {
        FinishDrag(true);
    }
    StopWatcher();
    if (m_parent) {
        KillTimer(m_parent, kRefreshDebounceTimerId);
        KillTimer(m_parent, kSavePositionsTimerId);
    }
    if (m_dropTarget) {
        m_dropTarget->DetachOwner();
    }
    if (m_dropTargetRegistered && m_list) {
        RevokeDragDrop(m_list);
        m_dropTargetRegistered = false;
    }
    if (m_dropTarget) {
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }
    if (m_parentDropTarget) {
        m_parentDropTarget->DetachOwner();
    }
    if (m_parentDropTargetRegistered && m_parent) {
        RevokeDragDrop(m_parent);
        m_parentDropTargetRegistered = false;
    }
    if (m_parentDropTarget) {
        m_parentDropTarget->Release();
        m_parentDropTarget = nullptr;
    }
    if (m_list) {
        SavePositions();
        RemoveWindowSubclass(m_list, DesktopListSubclassProc, kDesktopListSubclassId);
        DestroyWindow(m_list);
        m_list = nullptr;
    }
    DestroyFontAndImageList();
    m_items.clear();
    m_parent = nullptr;
}

void DesktopIcons::Resize() {
    if (!m_parent || !m_list) return;
    RECT rc{};
    GetClientRect(m_parent, &rc);
    int ml = 0, mt = 0, mr = 0, mb = 0;
    ComputeWorkMargins(&ml, &mt, &mr, &mb);
    int w = std::max(100, static_cast<int>(rc.right - rc.left) - ml - mr);
    int h = std::max(100, static_cast<int>(rc.bottom - rc.top) - mt - mb);
    SetWindowPos(m_list, nullptr, ml, mt, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    PlaceItemsOnGrid();
}

int DesktopIcons::ExtractIconIndex(const DesktopItem& item) {
    if (!m_imageList) return -1;

    static macui::IconPackSettings s_packCfg{};
    s_packCfg = macui::LoadIconPackSettings();
    if (s_packCfg.desktopEnabled) {
        std::wstring packPath;
        bool tintFolder = false;
        if (item.isRecycleBin) {
            SHQUERYRBINFO rbInfo{sizeof(rbInfo)};
            bool hasItems = SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbInfo)) && rbInfo.i64NumItems > 0;
            packPath = macui::FindPackIconFile(L"places", hasItems ? L"trash-full" : L"trash-empty");
        } else if (item.isFolder) {
            std::wstring key = macui::ResolveFolderIconKey(item.fullPath);
            packPath = macui::FindPackIconFile(L"places", key);
            tintFolder = s_packCfg.folderAccentTint && key.rfind(L"folder", 0) == 0;
        } else if (EndsWithCaseInsensitive(item.fileName, L".lnk") ||
                   EndsWithCaseInsensitive(item.fileName, L".url") ||
                   EndsWithCaseInsensitive(item.fileName, L".exe")) {
            std::wstring targetHint = item.fileName;
            if (EndsWithCaseInsensitive(item.fileName, L".lnk")) {
                ComPtr<IShellLinkW> sl;
                ComPtr<IPersistFile> pf;
                if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_PPV_ARGS(&sl))) &&
                    SUCCEEDED(sl.As(&pf)) &&
                    SUCCEEDED(pf->Load(item.fullPath.c_str(), STGM_READ))) {
                    WCHAR tgt[MAX_PATH]{};
                    if (SUCCEEDED(sl->GetPath(tgt, ARRAYSIZE(tgt), nullptr, SLGP_RAWPATH)) && tgt[0]) {
                        targetHint = tgt;
                    }
                }
            }
            std::wstring appKey = macui::ResolveAppIconKey(targetHint, item.displayName);
            if (!appKey.empty()) {
                packPath = macui::FindPackIconFile(L"apps", appKey);
            }
        } else {
            std::wstring key = macui::ResolveFileIconKey(item.fullPath);
            packPath = macui::FindPackIconFile(L"mimetypes", key);
        }

        if (!packPath.empty()) {
            std::vector<uint8_t> bgra;
            int bw = 0, bh = 0;
            if (macui::LoadIconPackBgra(packPath, m_iconPx, tintFolder,
                                        s_packCfg.effectiveAccentRgb, bgra, bw, bh)) {
                if (HICON hPack = macui::CreateHiconFromPbgra(bgra.data(), bw, bh)) {
                    int idx = ImageList_AddIcon(m_imageList, hPack);
                    DestroyIcon(hPack);
                    if (idx >= 0) return idx;
                }
            }
        }
    }

    HICON hIcon = nullptr;
    SHFILEINFOW sfi{};
    PIDLIST_ABSOLUTE pidl = nullptr;

    if (item.isRecycleBin) {
        if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &pidl)) && pidl) {
            if (SHGetFileInfoW(reinterpret_cast<LPCWSTR>(pidl), 0, &sfi, sizeof(sfi),
                               SHGFI_PIDL | SHGFI_SYSICONINDEX)) {
                int shil = (m_iconPx >= 64) ? 0x4 /*SHIL_JUMBO*/ : 0x2 /*SHIL_EXTRALARGE*/;
                ComPtr<IImageList> sysIl;
                if (SUCCEEDED(SHGetImageList(shil, IID_PPV_ARGS(&sysIl))) && sysIl) {
                    sysIl->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon);
                }
            }
            if (!hIcon && SHGetFileInfoW(reinterpret_cast<LPCWSTR>(pidl), 0, &sfi, sizeof(sfi),
                                         SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON)) {
                hIcon = sfi.hIcon;
            }
            CoTaskMemFree(pidl);
        }
    } else {
        DWORD attr = item.isFolder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        if (SHGetFileInfoW(item.fullPath.c_str(), attr, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
            int shil = (m_iconPx >= 64) ? 0x4 /*SHIL_JUMBO*/ : 0x2 /*SHIL_EXTRALARGE*/;
            ComPtr<IImageList> sysIl;
            if (SUCCEEDED(SHGetImageList(shil, IID_PPV_ARGS(&sysIl))) && sysIl) {
                sysIl->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hIcon);
            }
        }
        if (!hIcon && SHGetFileInfoW(item.fullPath.c_str(), attr, &sfi, sizeof(sfi),
                                     SHGFI_ICON | SHGFI_LARGEICON)) {
            hIcon = sfi.hIcon;
        }
    }

    if (!hIcon) {
        hIcon = LoadIconW(nullptr, item.isFolder ? IDI_WINLOGO : IDI_APPLICATION);
    }
    int idx = ImageList_AddIcon(m_imageList, hIcon);
    DestroyIcon(hIcon);
    return idx;
}

void DesktopIcons::PlaceItemsOnGrid() {
    if (!m_list || m_items.empty()) return;
    RECT rc{};
    GetClientRect(m_list, &rc);
    int listW = std::max(m_cellW, static_cast<int>(rc.right - rc.left));
    int listH = std::max(m_cellH, static_cast<int>(rc.bottom - rc.top));

    int padX = static_cast<int>(std::lround(6.0f * m_dpiScale));
    int padY = static_cast<int>(std::lround(4.0f * m_dpiScale));
    int extraRight = static_cast<int>(std::lround(8.0f * m_dpiScale));
    int extraBottom = static_cast<int>(std::lround(16.0f * m_dpiScale));
    int usableW = std::max(m_cellW, listW - padX - extraRight);
    int usableH = std::max(m_cellH, listH - padY - extraBottom);
    int maxCols = std::max(1, usableW / m_cellW);
    int rowsPerCol = std::max(1, usableH / m_cellH);
    int maxX = std::max(padX, listW - m_cellW - extraRight);
    int maxY = std::max(padY, listH - m_cellH - extraBottom);

    std::vector<POINT> finalPos(m_items.size(), POINT{-1, -1});

    if (!m_snapToGrid) {
        std::vector<POINT> placed;
        placed.reserve(m_items.size());
        for (size_t i = 0; i < m_items.size(); i++) {
            std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
            auto it = m_savedPos.find(key);
            if (it != m_savedPos.end()) {
                POINT p{std::clamp<int>(it->second.x, padX, maxX),
                        std::clamp<int>(it->second.y, padY, maxY)};
                finalPos[i] = p;
                placed.push_back(p);
            }
        }

        auto overlapsPlaced = [&](POINT cand) {
            int minDx = (m_cellW * 7) / 10;
            int minDy = (m_cellH * 7) / 10;
            for (const POINT& p : placed) {
                if (std::abs(cand.x - p.x) < minDx && std::abs(cand.y - p.y) < minDy) {
                    return true;
                }
            }
            return false;
        };

        int col = 0, row = 0;
        for (size_t i = 0; i < m_items.size(); i++) {
            if (finalPos[i].x >= 0) continue;
            POINT cand = CellToPixel(col, row);
            while (overlapsPlaced(cand)) {
                row++;
                if (row >= rowsPerCol) {
                    row = 0;
                    col++;
                }
                cand = CellToPixel(col, row);
            }
            cand.x = std::clamp<int>(cand.x, padX, maxX);
            cand.y = std::clamp<int>(cand.y, padY, maxY);
            finalPos[i] = cand;
            placed.push_back(cand);
        }
    } else {
        std::set<std::pair<int, int>> occupied;
        for (size_t i = 0; i < m_items.size(); i++) {
            std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
            auto it = m_savedPos.find(key);
            if (it != m_savedPos.end()) {
                auto cell = PixelToCell(it->second, maxCols, rowsPerCol);
                if (occupied.find(cell) == occupied.end()) {
                    occupied.insert(cell);
                    finalPos[i] = CellToPixel(cell.first, cell.second);
                }
            }
        }

        int col = 0, row = 0;
        for (size_t i = 0; i < m_items.size(); i++) {
            if (finalPos[i].x >= 0) continue;
            while (occupied.find({col, row}) != occupied.end()) {
                row++;
                if (row >= rowsPerCol) {
                    row = 0;
                    col++;
                }
            }
            occupied.insert({col, row});
            POINT p = CellToPixel(col, row);
            p.x = std::clamp<int>(p.x, padX, maxX);
            p.y = std::clamp<int>(p.y, padY, maxY);
            finalPos[i] = p;
        }
    }

    for (size_t i = 0; i < m_items.size(); i++) {
        ListView_SetItemPosition32(m_list, static_cast<int>(i), finalPos[i].x, finalPos[i].y);
        std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
        m_savedPos[key] = finalPos[i];
    }
    ShowScrollBar(m_list, SB_BOTH, FALSE);
}

void DesktopIcons::Refresh() {
    if (!m_list) return;

    if (!m_items.empty() && ListView_GetItemCount(m_list) == static_cast<int>(m_items.size())) {
        for (size_t i = 0; i < m_items.size(); i++) {
            POINT pt{};
            if (ListView_GetItemPosition(m_list, static_cast<int>(i), &pt)) {
                std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
                m_savedPos[key] = pt;
            }
        }
    }

    std::vector<DesktopItem> nextItems;
    DesktopItem bin;
    const wchar_t* binName = maci18n::T(L"Recycle Bin", L"Corbeille", L"\u56de\u6536\u7ad9");
    bin.displayName = binName;
    bin.fileName = binName;
    bin.isRecycleBin = true;
    bin.isFolder = true;
    nextItems.push_back(std::move(bin));

    auto scanDir = [&](const std::wstring& dir) {
        if (dir.empty()) return;
        std::wstring pattern = dir + L"\\*";
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (_wcsicmp(fd.cFileName, L"desktop.ini") == 0) continue;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;

            DesktopItem it;
            it.fileName = fd.cFileName;
            it.fullPath = dir + L"\\" + fd.cFileName;
            it.isFolder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (!it.isFolder && EndsWithCaseInsensitive(it.fileName, L".lnk")) {
                it.hiddenExt = it.fileName.substr(it.fileName.size() - 4);
                it.displayName = it.fileName.substr(0, it.fileName.size() - 4);
            } else if (!it.isFolder && EndsWithCaseInsensitive(it.fileName, L".url")) {
                it.hiddenExt = it.fileName.substr(it.fileName.size() - 4);
                it.displayName = it.fileName.substr(0, it.fileName.size() - 4);
            } else {
                it.displayName = it.fileName;
            }
            nextItems.push_back(std::move(it));
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    };

    scanDir(m_userDesktop);
    if (!m_publicDesktop.empty() && _wcsicmp(m_publicDesktop.c_str(), m_userDesktop.c_str()) != 0) {
        scanDir(m_publicDesktop);
    }

    if (nextItems.size() > 1) {
        std::sort(nextItems.begin() + 1, nextItems.end(), [](const DesktopItem& a, const DesktopItem& b) {
            if (a.isFolder != b.isFolder) return a.isFolder > b.isFolder;
            return _wcsicmp(a.displayName.c_str(), b.displayName.c_str()) < 0;
        });
    }

    SendMessageW(m_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(m_list);
    if (m_imageList) {
        ImageList_RemoveAll(m_imageList);
    }

    m_items = std::move(nextItems);
    for (size_t i = 0; i < m_items.size(); i++) {
        int imgIdx = ExtractIconIndex(m_items[i]);
        LVITEMW lvi{};
        lvi.mask = LVIF_TEXT | LVIF_IMAGE;
        lvi.iItem = static_cast<int>(i);
        lvi.pszText = const_cast<LPWSTR>(m_items[i].displayName.c_str());
        lvi.iImage = imgIdx;
        ListView_InsertItem(m_list, &lvi);
    }

    PlaceItemsOnGrid();
    SendMessageW(m_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_list, nullptr, TRUE);
}

std::wstring ResolveSiblingExePath(PCWSTR exeName) {
    WCHAR mod[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n > 0 && n < ARRAYSIZE(mod)) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            *(slash + 1) = L'\0';
            std::wstring cand = std::wstring(mod) + exeName;
            if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return cand;
            }
        }
    }
    return L"";
}

void LaunchFinderOrExplorer(HWND, PCWSTR args) {
    std::wstring finder = ResolveSiblingExePath(L"MacFinder.exe");
    std::wstring file = finder.empty() ? L"explorer.exe" : finder;
    std::wstring params = args ? args : L"";
    std::thread([file, params]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"open";
        sei.lpFile = file.c_str();
        sei.lpParameters = params.empty() ? nullptr : params.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void DesktopIcons::OpenItem(const DesktopItem& item) {
    AllowSetForegroundWindow(ASFW_ANY);
    if (item.isRecycleBin) {
        LaunchFinderOrExplorer(m_parent, L"shell:RecycleBinFolder");
        return;
    }
    if (item.isFolder) {
        std::wstring quoted = L"\"" + item.fullPath + L"\"";
        LaunchFinderOrExplorer(m_parent, quoted.c_str());
        return;
    }
    std::wstring path = item.fullPath;
    if (path.empty()) return;
    std::thread([path]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool isShortcut = EndsWithCaseInsensitive(path, L".lnk") ||
                                EndsWithCaseInsensitive(path, L".url");
        std::wstring dir = isShortcut ? std::wstring() : ParentDirOf(path);
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"open";
        sei.lpFile = path.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void DesktopIcons::OpenItemAsAdmin(const DesktopItem& item) {
    if (item.isRecycleBin || item.isFolder) return;
    std::wstring path = item.fullPath;
    if (path.empty()) return;
    std::thread([path]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool isShortcut = EndsWithCaseInsensitive(path, L".lnk") ||
                                EndsWithCaseInsensitive(path, L".url");
        std::wstring dir = isShortcut ? std::wstring() : ParentDirOf(path);
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_HMONITOR;
        sei.hMonitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        sei.lpVerb = L"runas";
        sei.lpFile = path.c_str();
        sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void DesktopIcons::OpenItemLocation(const DesktopItem& item) {
    if (item.isRecycleBin) return;
    std::wstring target = item.fullPath;
    if (EndsWithCaseInsensitive(item.fullPath, L".lnk")) {
        std::wstring resolved = ResolveShortcutTarget(item.fullPath);
        if (!resolved.empty() && GetFileAttributesW(resolved.c_str()) != INVALID_FILE_ATTRIBUTES) {
            target = resolved;
        }
    }
    std::wstring args = L"/select,\"" + target + L"\"";
    LaunchFinderOrExplorer(m_parent, args.c_str());
}

void DesktopIcons::OpenItemProperties(const DesktopItem& item) {
    if (item.isRecycleBin) return;
    std::wstring path = item.fullPath;
    std::thread([path]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        SHELLEXECUTEINFOW sei{sizeof(sei)};
        sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC;
        sei.lpVerb = L"properties";
        sei.lpFile = path.c_str();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);
        CoUninitialize();
    }).detach();
}

void DesktopIcons::OpenSelectedItems() {
    if (!m_list) return;
    int idx = -1;
    while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
        if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
            OpenItem(m_items[idx]);
        }
    }
}

void DesktopIcons::DeleteSelectedItems(bool permanent) {
    if (!m_list) return;
    std::vector<std::wstring> paths;
    int idx = -1;
    while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
        if (idx >= 0 && idx < static_cast<int>(m_items.size()) && !m_items[idx].isRecycleBin) {
            paths.push_back(m_items[idx].fullPath);
        }
    }
    if (paths.empty()) return;

    std::wstring multi;
    for (const auto& p : paths) {
        multi += p;
        multi.push_back(L'\0');
    }
    multi.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = nullptr;
    op.wFunc = FO_DELETE;
    op.pFrom = multi.c_str();
    op.fFlags = permanent ? 0 : FOF_ALLOWUNDO;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        Refresh();
    }
}

void DesktopIcons::BeginRenameSelected() {
    if (!m_list) return;
    int idx = ListView_GetNextItem(m_list, -1, LVNI_SELECTED);
    if (idx >= 0 && idx < static_cast<int>(m_items.size()) && !m_items[idx].isRecycleBin) {
        SetFocus(m_list);
        ListView_EditLabel(m_list, idx);
    }
}

void DesktopIcons::CopySelectedToClipboard(bool cut) {
    if (!m_list) return;
    std::wstring multi;
    int idx = -1;
    while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
        if (idx >= 0 && idx < static_cast<int>(m_items.size()) && !m_items[idx].isRecycleBin) {
            multi += m_items[idx].fullPath;
            multi.push_back(L'\0');
        }
    }
    if (multi.empty()) return;
    multi.push_back(L'\0');

    SIZE_T dropSz = sizeof(DROPFILES) + multi.size() * sizeof(wchar_t);
    HGLOBAL hDrop = GlobalAlloc(GHND, dropSz);
    if (!hDrop) return;
    if (auto* df = static_cast<DROPFILES*>(GlobalLock(hDrop))) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), multi.data(), multi.size() * sizeof(wchar_t));
        GlobalUnlock(hDrop);
    }

    HGLOBAL hEff = GlobalAlloc(GHND, sizeof(DWORD));
    if (hEff) {
        if (auto* eff = static_cast<DWORD*>(GlobalLock(hEff))) {
            *eff = cut ? 2 /*DROPEFFECT_MOVE*/ : 1 /*DROPEFFECT_COPY*/;
            GlobalUnlock(hEff);
        }
    }

    if (OpenClipboardRetry(m_parent)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_HDROP, hDrop)) {
            GlobalFree(hDrop);
        }
        UINT cfEff = RegisterClipboardFormatW(L"Preferred DropEffect");
        if (cfEff && hEff) {
            if (!SetClipboardData(cfEff, hEff)) {
                GlobalFree(hEff);
            }
        } else if (hEff) {
            GlobalFree(hEff);
        }
        CloseClipboard();
    } else {
        GlobalFree(hDrop);
        if (hEff) GlobalFree(hEff);
    }
}

void DesktopIcons::FocusList() {
    if (m_list && IsWindow(m_list)) {
        SetFocus(m_list);
    }
}

bool DesktopIcons::ClipboardHasFiles() const {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

void DesktopIcons::PasteFromClipboard() {
    if (m_userDesktop.empty()) return;

    if (ClipboardHasFiles()) {
        std::wstring multi;
        bool isCut = false;

        if (!OpenClipboardRetry(m_parent)) return;
        if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
            HDROP drop = static_cast<HDROP>(hDrop);
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; i++) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring p(len, L'\0');
                    DragQueryFileW(drop, i, p.data(), len + 1);
                    multi += p;
                    multi.push_back(L'\0');
                }
            }
        }
        UINT cfEff = RegisterClipboardFormatW(L"Preferred DropEffect");
        if (cfEff) {
            if (HANDLE hEff = GetClipboardData(cfEff)) {
                if (auto* eff = static_cast<const DWORD*>(GlobalLock(hEff))) {
                    isCut = ((*eff & DROPEFFECT_MOVE) != 0);
                    GlobalUnlock(hEff);
                }
            }
        }
        CloseClipboard();

        if (multi.empty()) return;
        multi.push_back(L'\0');
        std::wstring dst = m_userDesktop + L'\0' + L'\0';

        SHFILEOPSTRUCTW op{};
        op.hwnd = nullptr;
        op.wFunc = isCut ? FO_MOVE : FO_COPY;
        op.pFrom = multi.c_str();
        op.pTo = dst.c_str();
        op.fFlags = FOF_RENAMEONCOLLISION;
        if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
            if (isCut && OpenClipboardRetry(m_parent)) {
                EmptyClipboard();
                CloseClipboard();
            }
            Refresh();
        }
        return;
    }

    // Paste clipboard image or text directly onto the desktop.
    if (!OpenClipboardRetry(m_parent)) return;
    const maci18n::UiLang lang = maci18n::GetUiLang();

    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        HBITMAP hClip = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        HBITMAP hCopy = hClip ? static_cast<HBITMAP>(CopyImage(hClip, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION)) : nullptr;
        CloseClipboard();
        if (!hCopy) return;
        PCWSTR base = maci18n::Pick(lang, L"Pasted Image", L"Image coll\u00e9e", L"\u7c98\u8d34\u7684\u56fe\u7247");
        std::wstring target = BuildUniquePath(m_userDesktop, base, L".png");
        bool ok = SaveDesktopBitmapAsPng(hCopy, target);
        DeleteObject(hCopy);
        if (ok) Refresh();
        return;
    }

    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hTxt = GetClipboardData(CF_UNICODETEXT);
        std::wstring text;
        if (hTxt) {
            if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hTxt))) {
                text = ptr;
                GlobalUnlock(hTxt);
            }
        }
        CloseClipboard();
        if (text.empty()) return;
        int u8Len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                        nullptr, 0, nullptr, nullptr);
        if (u8Len <= 0) return;
        std::string utf8(u8Len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            utf8.data(), u8Len, nullptr, nullptr);
        PCWSTR base = maci18n::Pick(lang, L"Pasted Text", L"Texte coll\u00e9", L"\u7c98\u8d34\u7684\u6587\u672c");
        std::wstring target = BuildUniquePath(m_userDesktop, base, L".txt");
        HANDLE hFile = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            CloseHandle(hFile);
            Refresh();
        }
        return;
    }
    CloseClipboard();
}

void DesktopIcons::PasteShortcutsFromClipboard() {
    if (m_userDesktop.empty()) return;
    if (shellact::PasteShortcutsFromClipboard(m_parent, m_userDesktop)) {
        Refresh();
    }
}

void DesktopIcons::CopyPathToClipboard(const std::vector<int>& indices) {
    std::wstring text;
    for (int idx : indices) {
        if (idx < 0 || idx >= static_cast<int>(m_items.size()) || m_items[idx].isRecycleBin) continue;
        if (!text.empty()) text += L"\r\n";
        text += L"\"" + m_items[idx].fullPath + L"\"";
    }
    if (text.empty()) return;

    SIZE_T sz = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!hMem) return;
    if (void* ptr = GlobalLock(hMem)) {
        memcpy(ptr, text.c_str(), sz);
        GlobalUnlock(hMem);
    }
    if (OpenClipboardRetry(m_parent)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
            GlobalFree(hMem);
        }
        CloseClipboard();
    } else {
        GlobalFree(hMem);
    }
}

void DesktopIcons::ShowRecycleBinMenu(POINT screenPt) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    auto makeIconItem = [](int id, PCWSTR label, WCHAR glyph,
                           PCWSTR shortcut = L"", bool enabled = true,
                           bool checked = false, bool isDefault = false,
                           bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDefault = isDefault;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };
    std::vector<macui::GlassMenuItem> items;
    items.push_back(makeIconItem(1, maci18n::Pick(
        lang, L"Open Recycle Bin", L"Ouvrir la Corbeille", L"\u6253\u5f00\u56de\u6536\u7ad9"),
        L'\uE8E5', L"", true, false, true, false));
    items.push_back(makeIconItem(2, maci18n::Pick(
        lang, L"Empty Recycle Bin", L"Vider la Corbeille", L"\u6e05\u7a7a\u56de\u6536\u7ad9"),
        L'\uE74D', L"", true, false, false, true));

    int cmd = macui::ShowMacGlassMenu(m_parent, screenPt, items);
    if (cmd == 1) {
        LaunchFinderOrExplorer(m_parent, L"shell:RecycleBinFolder");
    } else if (cmd == 2) {
        HWND parent = m_parent;
        std::thread([parent]() {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            SHEmptyRecycleBinW(nullptr, nullptr, 0);
            if (parent && IsWindow(parent)) {
                PostMessageW(parent, WM_APP_DESKTOP_REFRESH, 0, 0);
            }
            CoUninitialize();
        }).detach();
    }
}

void DesktopIcons::ShowItemContextMenu(const std::vector<int>& indices, POINT screenPt) {
    if (indices.empty()) return;
    if (indices[0] < 0 || indices[0] >= static_cast<int>(m_items.size())) return;
    if (indices.size() == 1 && m_items[indices[0]].isRecycleBin) {
        ShowRecycleBinMenu(screenPt);
        return;
    }

    enum Cmd {
        kCmdOpen = 1,
        kCmdAdmin = 2,
        kCmdOpenLocation = 3,
        kCmdCut = 4,
        kCmdCopy = 5,
        kCmdCopyPath = 6,
        kCmdRename = 7,
        kCmdDelete = 8,
        kCmdProperties = 9,
        kCmdXiaomiShare = 10,
        kCmdDefenderScan = 11,
        kCmdSetWallpaper = 12,
        kCmdEditVideo = 13,
    };

    bool single = (indices.size() == 1);
    // Copy, not a reference: m_items can be reloaded by the folder watcher while
    // the (modal) menu is open, which used to leave a dangling reference.
    const DesktopItem lead = m_items[indices[0]];
    std::vector<std::wstring> selectedPaths;
    selectedPaths.reserve(indices.size());
    for (int idx : indices) {
        if (idx >= 0 && idx < static_cast<int>(m_items.size()) &&
            !m_items[idx].isRecycleBin && !m_items[idx].fullPath.empty()) {
            selectedPaths.push_back(m_items[idx].fullPath);
        }
    }

    auto makeIconItem = [](int id, PCWSTR label, WCHAR glyph,
                           PCWSTR shortcut = L"", bool enabled = true,
                           bool checked = false, bool isDefault = false,
                           bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDefault = isDefault;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };

    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::vector<macui::GlassMenuItem> items;
    items.push_back(makeIconItem(kCmdOpen, maci18n::Pick(
        lang, L"Open", L"Ouvrir", L"\u6253\u5f00"), L'\uE8E5', L"", true, false, true, false));
    if (single && IsExecutableItem(lead)) {
        items.push_back(makeIconItem(kCmdAdmin, maci18n::Pick(
            lang,
            L"Run as administrator",
            L"Ex\u00e9cuter en tant qu'administrateur",
            L"\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c"), L'\uE83D'));
    }
    if (single && !lead.isRecycleBin) {
        items.push_back(makeIconItem(kCmdOpenLocation, maci18n::Pick(
            lang,
            L"Open file location",
            L"Ouvrir l'emplacement du fichier",
            L"\u6253\u5f00\u6587\u4ef6\u4f4d\u7f6e"), L'\uED25'));
        if (!lead.isFolder && shellact::IsTrimmableVideoFile(lead.fullPath)) {
            items.push_back(makeIconItem(kCmdEditVideo, maci18n::Pick(
                lang,
                L"Edit video\u2026",
                L"\u00c9diter la vid\u00e9o\u2026",
                L"\u7f16\u8f91\u89c6\u9891\u2026"), L'\uE714'));
        }
        if (!lead.isFolder && shellact::IsWallpaperImageFile(lead.fullPath)) {
            items.push_back(makeIconItem(kCmdSetWallpaper, maci18n::Pick(
                lang,
                L"Set as desktop background",
                L"D\u00e9finir en tant qu'arri\u00e8re-plan du Bureau",
                L"\u8bbe\u7f6e\u4e3a\u684c\u9762\u80cc\u666f"), L'\uEB9F'));
        }
    }
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(kCmdCut, maci18n::Pick(lang, L"Cut", L"Couper", L"\u526a\u5207"), L'\uE8C6', L"Ctrl+X"));
    items.push_back(makeIconItem(kCmdCopy, maci18n::Pick(lang, L"Copy", L"Copier", L"\u590d\u5236"), L'\uE8C8', L"Ctrl+C"));
    items.push_back(makeIconItem(kCmdCopyPath, maci18n::Pick(
        lang, L"Copy as path", L"Copier en tant que chemin", L"\u590d\u5236\u6587\u4ef6\u8def\u5f84"), L'\uE71B'));
    const bool hasXiaomi = !selectedPaths.empty() && shellact::IsContextMenuXiaomiShareEnabled() && shellact::IsXiaomiShareAvailable();
    const bool hasDefender = !selectedPaths.empty() && shellact::IsMicrosoftDefenderScanAvailable();
    if (hasXiaomi || hasDefender) {
        items.push_back({0, L"", L"", true});
        if (hasXiaomi) {
            items.push_back(makeIconItem(kCmdXiaomiShare, maci18n::Pick(
                lang,
                L"Send with Xiaomi Share",
                L"Envoyer avec Xiaomi Share",
                L"\u4f7f\u7528\u5c0f\u7c73\u4e92\u4f20\u53d1\u9001"), L'\uE72D'));
        }
        if (hasDefender) {
            items.push_back(makeIconItem(kCmdDefenderScan, maci18n::Pick(
                lang,
                L"Scan with Microsoft Defender\u2026",
                L"Analyser avec Microsoft Defender\u2026",
                L"\u4f7f\u7528 Microsoft Defender \u626b\u63cf\u2026"), L'\uEA18'));
        }
    }
    items.push_back({0, L"", L"", true});
    if (single && !lead.isRecycleBin) {
        items.push_back(makeIconItem(kCmdRename, maci18n::Pick(
            lang, L"Rename", L"Renommer", L"\u91cd\u547d\u540d"), L'\uE8AC', L"F2"));
    }
    items.push_back(makeIconItem(kCmdDelete,
                     maci18n::Pick(lang, L"Delete", L"Supprimer", L"\u5220\u9664"),
                     L'\uE74D',
                     maci18n::Pick(lang, L"Del", L"Suppr", L"Del"),
                     true, false, false, true));
    if (single && !lead.isRecycleBin) {
        items.push_back({0, L"", L"", true});
        items.push_back(makeIconItem(kCmdProperties, maci18n::Pick(
            lang, L"Properties", L"Propri\u00e9t\u00e9s", L"\u5c5e\u6027"), L'\uE946'));
    }

    int cmd = macui::ShowMacGlassMenu(m_parent, screenPt, items);

    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    switch (cmd) {
        case kCmdOpen:
            OpenSelectedItems();
            break;
        case kCmdAdmin:
            if (single) OpenItemAsAdmin(lead);
            break;
        case kCmdOpenLocation:
            if (single) OpenItemLocation(lead);
            break;
        case kCmdSetWallpaper:
            if (single && !lead.fullPath.empty()) shellact::SetDesktopWallpaperAsync(lead.fullPath);
            break;
        case kCmdEditVideo:
            if (single && !lead.fullPath.empty()) shellact::LaunchVideoEditorForPath(lead.fullPath);
            break;
        case kCmdCut:
            CopySelectedToClipboard(true);
            break;
        case kCmdCopy:
            CopySelectedToClipboard(false);
            break;
        case kCmdCopyPath:
            CopyPathToClipboard(indices);
            break;
        case kCmdXiaomiShare:
            if (!selectedPaths.empty()) shellact::InvokeXiaomiShareAsync(selectedPaths);
            break;
        case kCmdDefenderScan:
            if (!selectedPaths.empty()) shellact::InvokeMicrosoftDefenderScanAsync(selectedPaths);
            break;
        case kCmdRename:
            BeginRenameSelected();
            break;
        case kCmdDelete:
            DeleteSelectedItems(shift);
            break;
        case kCmdProperties:
            if (single) OpenItemProperties(lead);
            break;
    }
}

void DesktopIcons::CreateNewFolder() {
    if (m_userDesktop.empty()) return;
    std::wstring path = BuildUniquePath(
        m_userDesktop,
        maci18n::T(L"New folder", L"Nouveau dossier", L"\u65b0\u5efa\u6587\u4ef6\u5939"),
        L"");
    if (CreateDirectoryW(path.c_str(), nullptr)) {
        Refresh();
        std::wstring lower = ToLower(path);
        for (size_t i = 0; i < m_items.size(); i++) {
            if (ToLower(m_items[i].fullPath) == lower) {
                SetFocus(m_list);
                ListView_SetItemState(m_list, static_cast<int>(i), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EditLabel(m_list, static_cast<int>(i));
                break;
            }
        }
    }
}

void DesktopIcons::CreateNewTextFile() {
    if (m_userDesktop.empty()) return;
    std::wstring path = BuildUniquePath(
        m_userDesktop,
        maci18n::T(L"New Text Document", L"Nouveau document texte", L"\u65b0\u5efa\u6587\u672c\u6587\u6863"),
        L".txt");
    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        CloseHandle(hf);
        Refresh();
        std::wstring lower = ToLower(path);
        for (size_t i = 0; i < m_items.size(); i++) {
            if (ToLower(m_items[i].fullPath) == lower) {
                SetFocus(m_list);
                ListView_SetItemState(m_list, static_cast<int>(i), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EditLabel(m_list, static_cast<int>(i));
                break;
            }
        }
    }
}

void DesktopIcons::ToggleIconsVisible() {
    m_iconsHidden = !m_iconsHidden;
    WhShim_SetSettingInt(L"desktop.hideIcons", m_iconsHidden ? 1 : 0);
    if (m_list) {
        ShowWindow(m_list, m_iconsHidden ? SW_HIDE : SW_SHOWNA);
    }
}

void DesktopIcons::ToggleSnapToGrid() {
    m_snapToGrid = !m_snapToGrid;
    WhShim_SetSettingInt(L"desktop.snapToGrid", m_snapToGrid ? 1 : 0);
    if (m_snapToGrid) {
        if (m_list && !m_items.empty() &&
            ListView_GetItemCount(m_list) == static_cast<int>(m_items.size())) {
            for (size_t i = 0; i < m_items.size(); i++) {
                POINT pt{};
                if (ListView_GetItemPosition(m_list, static_cast<int>(i), &pt)) {
                    std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
                    m_savedPos[key] = pt;
                }
            }
        }
        PlaceItemsOnGrid();
        SavePositions();
        if (m_list) {
            RedrawWindow(m_list, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        }
    }
}

void DesktopIcons::ResetIconLayout() {
    m_savedPos.clear();
    DeleteFileW(PositionsFilePath().c_str());
    PlaceItemsOnGrid();
    SavePositions();
    if (m_list) {
        RedrawWindow(m_list, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }
}

void DesktopIcons::ShowBackgroundMenu(POINT screenPt) {
    enum Cmd {
        kCmdRefresh = 1,
        kCmdPaste = 2,
        kCmdPasteShortcut = 11,
        kCmdNewFolder = 3,
        kCmdNewText = 4,
        kCmdToggleIcons = 5,
        kCmdToggleSnap = 10,
        kCmdResetGrid = 6,
        kCmdOpenDesktopFolder = 7,
        kCmdDisplaySettings = 8,
        kCmdPersonalize = 9,
    };

    auto makeIconItem = [](int id, PCWSTR label, WCHAR glyph,
                           PCWSTR shortcut = L"", bool enabled = true,
                           bool checked = false, bool isDefault = false,
                           bool isDanger = false) {
        macui::GlassMenuItem it{};
        it.id = id;
        it.label = label;
        it.shortcut = shortcut;
        it.enabled = enabled;
        it.checked = checked;
        it.isDefault = isDefault;
        it.isDanger = isDanger;
        it.iconGlyph = glyph;
        return it;
    };

    const maci18n::UiLang lang = maci18n::GetUiLang();
    std::vector<macui::GlassMenuItem> items;
    items.push_back(makeIconItem(kCmdRefresh, maci18n::Pick(lang, L"Refresh", L"Actualiser", L"\u5237\u65b0"), L'\uE72C', L"F5"));
    items.push_back(makeIconItem(kCmdPaste, maci18n::Pick(lang, L"Paste", L"Coller", L"\u7c98\u8d34"), L'\uE77F', L"Ctrl+V", ClipboardHasFiles()));
    items.push_back(makeIconItem(kCmdPasteShortcut, maci18n::Pick(
        lang, L"Paste shortcut", L"Coller le raccourci", L"\u7c98\u8d34\u5feb\u6377\u65b9\u5f0f"),
        L'\uE71B', L"", shellact::CanPasteShortcutFromClipboard(m_parent)));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(kCmdNewFolder, maci18n::Pick(lang, L"New folder", L"Nouveau dossier", L"\u65b0\u5efa\u6587\u4ef6\u5939"), L'\uE8F4'));
    items.push_back(makeIconItem(kCmdNewText, maci18n::Pick(lang, L"New text document", L"Nouveau document texte", L"\u65b0\u5efa\u6587\u672c\u6587\u6863"), L'\uE8A5'));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(kCmdToggleIcons, maci18n::Pick(
        lang, L"Show desktop icons", L"Afficher les ic\u00f4nes du bureau", L"\u663e\u793a\u684c\u9762\u56fe\u6807"), L'\uE890', L"", true, !m_iconsHidden));
    items.push_back(makeIconItem(kCmdToggleSnap, maci18n::Pick(
        lang, L"Align icons to grid", L"Aligner sur la grille", L"\u5c06\u56fe\u6807\u4e0e\u7f51\u683c\u5bf9\u9f50"), L'\uF0E2', L"", true, m_snapToGrid));
    items.push_back(makeIconItem(kCmdResetGrid, maci18n::Pick(
        lang, L"Auto arrange icons", L"R\u00e9organiser les ic\u00f4nes automatiquement", L"\u81ea\u52a8\u6392\u5217\u684c\u9762\u56fe\u6807"), L'\uE8CB'));
    items.push_back({0, L"", L"", true});
    items.push_back(makeIconItem(kCmdOpenDesktopFolder, maci18n::Pick(
        lang, L"Open Desktop folder", L"Ouvrir le dossier Bureau", L"\u6253\u5f00\u684c\u9762\u6587\u4ef6\u5939"), L'\uE8B7'));
    items.push_back(makeIconItem(kCmdDisplaySettings, maci18n::Pick(
        lang, L"Display settings", L"Param\u00e8tres d'affichage", L"\u663e\u793a\u8bbe\u7f6e"), L'\uE7F4'));
    items.push_back(makeIconItem(kCmdPersonalize, maci18n::Pick(
        lang, L"Personalize", L"Personnaliser", L"\u4e2a\u6027\u5316"), L'\uE790'));

    int cmd = macui::ShowMacGlassMenu(m_parent, screenPt, items);

    switch (cmd) {
        case kCmdRefresh:
            Refresh();
            break;
        case kCmdPaste:
            PasteFromClipboard();
            break;
        case kCmdPasteShortcut:
            PasteShortcutsFromClipboard();
            break;
        case kCmdNewFolder:
            CreateNewFolder();
            break;
        case kCmdNewText:
            CreateNewTextFile();
            break;
        case kCmdToggleIcons:
            ToggleIconsVisible();
            break;
        case kCmdToggleSnap:
            ToggleSnapToGrid();
            break;
        case kCmdResetGrid:
            ResetIconLayout();
            break;
        case kCmdOpenDesktopFolder:
            if (!m_userDesktop.empty()) {
                LaunchFinderOrExplorer(m_parent, m_userDesktop.c_str());
            }
            break;
        case kCmdDisplaySettings:
            std::thread([]() {
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
                CoUninitialize();
            }).detach();
            break;
        case kCmdPersonalize:
            std::thread([]() {
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                ShellExecuteW(nullptr, L"open", L"ms-settings:personalization-background", nullptr, nullptr, SW_SHOWNORMAL);
                CoUninitialize();
            }).detach();
            break;
    }
}

void DesktopIcons::BeginDrag(int leadIndex, POINT startListClientPt) {
    if (!m_list || !m_parent || m_dragging) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) return;
    if (leadIndex < 0 || leadIndex >= static_cast<int>(m_items.size())) return;

    m_dragIndices.clear();
    int idx = -1;
    while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
        m_dragIndices.push_back(idx);
    }
    if (std::find(m_dragIndices.begin(), m_dragIndices.end(), leadIndex) == m_dragIndices.end()) {
        m_dragIndices.push_back(leadIndex);
    }
    if (m_dragIndices.empty()) return;

    POINT origin{};
    m_dragImage = ListView_CreateDragImage(m_list, leadIndex, &origin);
    if (m_dragImage) {
        int hx = std::clamp(static_cast<int>(startListClientPt.x - origin.x), 0, m_cellW);
        int hy = std::clamp(static_cast<int>(startListClientPt.y - origin.y), 0, m_cellH);
        ImageList_BeginDrag(m_dragImage, 0, hx, hy);
        ImageList_DragEnter(m_list, startListClientPt.x, startListClientPt.y);
    }

    m_dragStartClient = startListClientPt;
    m_dragging = true;
    SetCapture(m_parent);
}

void DesktopIcons::UpdateDrag() {
    if (!m_dragging || !m_list) return;
    POINT spt{};
    if (!GetCursorPos(&spt)) return;
    ScreenToClient(m_list, &spt);
    if (m_dragImage) {
        ImageList_DragMove(spt.x, spt.y);
    }
}

void DesktopIcons::SetDropHighlight(int index) {
    if (!m_list || index == m_dropHighlightIdx) return;
    if (m_dropHighlightIdx >= 0) {
        ListView_SetItemState(m_list, m_dropHighlightIdx, 0, LVIS_DROPHILITED);
    }
    m_dropHighlightIdx = index;
    if (m_dropHighlightIdx >= 0) {
        ListView_SetItemState(m_list, m_dropHighlightIdx, LVIS_DROPHILITED, LVIS_DROPHILITED);
    }
}

void DesktopIcons::FinishDrag(bool cancel) {
    if (!m_dragging) return;
    m_dragging = false;

    if (m_dragImage) {
        ImageList_DragLeave(m_list);
        ImageList_EndDrag();
        ImageList_Destroy(m_dragImage);
        m_dragImage = nullptr;
    }
    if (GetCapture() == m_parent) {
        ReleaseCapture();
    }

    if (cancel || !m_list || m_dragIndices.empty()) {
        m_dragIndices.clear();
        return;
    }

    POINT dropScreen{};
    GetCursorPos(&dropScreen);
    POINT dropPt = dropScreen;
    ScreenToClient(m_list, &dropPt);
    ApplyInternalDrop(dropPt);
}

void DesktopIcons::ApplyInternalDrop(POINT dropPt) {
    if (!m_list || m_dragIndices.empty()) {
        m_dragIndices.clear();
        return;
    }

    // Drop onto Recycle Bin or a Folder icon
    LVHITTESTINFO ht{};
    ht.pt = dropPt;
    int targetIdx = ListView_HitTest(m_list, &ht);
    if (targetIdx >= 0 && targetIdx < static_cast<int>(m_items.size()) &&
        std::find(m_dragIndices.begin(), m_dragIndices.end(), targetIdx) == m_dragIndices.end()) {
        const DesktopItem& target = m_items[targetIdx];
        if (target.isRecycleBin) {
            std::wstring multi;
            for (int i : m_dragIndices) {
                if (i >= 0 && i < static_cast<int>(m_items.size()) && !m_items[i].isRecycleBin) {
                    multi += m_items[i].fullPath;
                    multi.push_back(L'\0');
                }
            }
            m_dragIndices.clear();
            if (!multi.empty()) {
                multi.push_back(L'\0');
                SHFILEOPSTRUCTW op{};
                op.hwnd = nullptr;
                op.wFunc = FO_DELETE;
                op.pFrom = multi.c_str();
                op.fFlags = (GetKeyState(VK_SHIFT) & 0x8000) ? 0 : FOF_ALLOWUNDO;
                if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
                    Refresh();
                }
            }
            return;
        }
        if (target.isFolder) {
            std::wstring multi;
            for (int i : m_dragIndices) {
                if (i >= 0 && i < static_cast<int>(m_items.size()) && !m_items[i].isRecycleBin) {
                    multi += m_items[i].fullPath;
                    multi.push_back(L'\0');
                }
            }
            if (!multi.empty()) {
                multi.push_back(L'\0');
                std::wstring dst = target.fullPath + L'\0' + L'\0';
                SHFILEOPSTRUCTW op{};
                op.hwnd = nullptr;
                op.wFunc = FO_MOVE;
                op.pFrom = multi.c_str();
                op.pTo = dst.c_str();
                op.fFlags = FOF_RENAMEONCOLLISION;
                m_dragIndices.clear();
                if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
                    Refresh();
                }
                return;
            }
        }
    }

    RECT rc{};
    GetClientRect(m_list, &rc);
    int listW = std::max(m_cellW, static_cast<int>(rc.right - rc.left));
    int listH = std::max(m_cellH, static_cast<int>(rc.bottom - rc.top));
    int padX = static_cast<int>(std::lround(6.0f * m_dpiScale));
    int padY = static_cast<int>(std::lround(4.0f * m_dpiScale));
    int extraRight = static_cast<int>(std::lround(8.0f * m_dpiScale));
    int extraBottom = static_cast<int>(std::lround(16.0f * m_dpiScale));
    int maxX = std::max(padX, listW - m_cellW - extraRight);
    int maxY = std::max(padY, listH - m_cellH - extraBottom);

    int dx = dropPt.x - m_dragStartClient.x;
    int dy = dropPt.y - m_dragStartClient.y;

    if (!m_snapToGrid) {
        for (int i : m_dragIndices) {
            if (i < 0 || i >= static_cast<int>(m_items.size())) continue;
            POINT orig{};
            if (!ListView_GetItemPosition(m_list, i, &orig)) continue;
            int nx = std::clamp<int>(orig.x + dx, padX, maxX);
            int ny = std::clamp<int>(orig.y + dy, padY, maxY);
            ListView_SetItemPosition32(m_list, i, nx, ny);
            std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
            m_savedPos[key] = POINT{nx, ny};
        }
    } else {
        int usableW = std::max(m_cellW, listW - padX - extraRight);
        int usableH = std::max(m_cellH, listH - padY - extraBottom);
        int maxCols = std::max(1, usableW / m_cellW);
        int maxRows = std::max(1, usableH / m_cellH);

        std::set<int> dragSet(m_dragIndices.begin(), m_dragIndices.end());
        std::set<std::pair<int, int>> occupied;
        for (size_t i = 0; i < m_items.size(); i++) {
            if (dragSet.count(static_cast<int>(i))) continue;
            POINT pt{};
            if (ListView_GetItemPosition(m_list, static_cast<int>(i), &pt)) {
                occupied.insert(PixelToCell(pt, maxCols, maxRows));
            }
        }

        for (int i : m_dragIndices) {
            if (i < 0 || i >= static_cast<int>(m_items.size())) continue;
            POINT orig{};
            if (!ListView_GetItemPosition(m_list, i, &orig)) continue;
            auto wanted = PixelToCell(POINT{orig.x + dx, orig.y + dy}, maxCols, maxRows);

            std::pair<int, int> chosen = wanted;
            if (occupied.count(chosen)) {
                bool found = false;
                int maxRadius = std::max(maxCols, maxRows);
                for (int r = 1; r <= maxRadius && !found; r++) {
                    int bestDist = 1'000'000;
                    for (int dc = -r; dc <= r; dc++) {
                        for (int dr = -r; dr <= r; dr++) {
                            int nc = wanted.first + dc;
                            int nr = wanted.second + dr;
                            if (nc < 0 || nr < 0 || nc >= maxCols || nr >= maxRows) continue;
                            if (!occupied.count({nc, nr})) {
                                int dist2 = dc * dc + dr * dr;
                                if (dist2 < bestDist) {
                                    bestDist = dist2;
                                    chosen = {nc, nr};
                                    found = true;
                                }
                            }
                        }
                    }
                }
            }
            occupied.insert(chosen);
            POINT destPx = CellToPixel(chosen.first, chosen.second);
            destPx.x = std::clamp<int>(destPx.x, padX, maxX);
            destPx.y = std::clamp<int>(destPx.y, padY, maxY);
            ListView_SetItemPosition32(m_list, i, destPx.x, destPx.y);
            std::wstring key = m_items[i].isRecycleBin ? L"::recycle_bin::" : ToLower(m_items[i].fullPath);
            m_savedPos[key] = destPx;
        }
    }

    m_dragIndices.clear();
    SavePositions();
    InvalidateRect(m_list, nullptr, TRUE);
}

void DesktopIcons::StartOleOrLocalDrag(int leadIndex, POINT startListClientPt) {
    if (!m_list || !m_parent || m_dragging || m_oleDragActive) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) return;
    if (leadIndex < 0 || leadIndex >= static_cast<int>(m_items.size())) return;

    m_dragIndices.clear();
    int idx = -1;
    while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
        m_dragIndices.push_back(idx);
    }
    if (std::find(m_dragIndices.begin(), m_dragIndices.end(), leadIndex) == m_dragIndices.end()) {
        m_dragIndices.push_back(leadIndex);
    }
    if (m_dragIndices.empty()) return;
    m_dragStartClient = startListClientPt;

    std::wstring commonParentDir;
    bool sameParentDir = true;
    std::vector<std::wstring> allPaths;
    for (int i : m_dragIndices) {
        if (i < 0 || i >= static_cast<int>(m_items.size()) || m_items[i].isRecycleBin) continue;
        if (m_items[i].fullPath.empty()) continue;
        allPaths.push_back(m_items[i].fullPath);
        std::wstring pdir = NormalizeFSPath(ParentDirOf(m_items[i].fullPath));
        if (pdir.empty()) {
            sameParentDir = false;
        } else if (commonParentDir.empty()) {
            commonParentDir = pdir;
        } else if (_wcsicmp(pdir.c_str(), commonParentDir.c_str()) != 0) {
            sameParentDir = false;
        }
    }

    // Virtual-only items (e.g. Recycle Bin alone): use local drag.
    if (allPaths.empty()) {
        BeginDrag(leadIndex, startListClientPt);
        return;
    }

    ComPtr<IDataObject> dataObject;
    {
        std::vector<UniquePidl> ownedAbsAll;
        std::vector<PCIDLIST_ABSOLUTE> absList;
        for (const auto& p : allPaths) {
            UniquePidl abs;
            if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, abs.OutParam(), 0, nullptr)) && abs.Valid()) {
                absList.push_back(abs.Get());
                ownedAbsAll.push_back(std::move(abs));
            }
        }
        if (!absList.empty()) {
            ComPtr<IShellItemArray> sia;
            if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(absList.size()),
                                                            absList.data(), &sia)) && sia) {
                sia->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&dataObject));
            }
        }
    }
    if (!dataObject && sameParentDir && !commonParentDir.empty()) {
        UniquePidl parentPidl;
        if (SUCCEEDED(SHParseDisplayName(commonParentDir.c_str(), nullptr, parentPidl.OutParam(), 0, nullptr)) &&
            parentPidl.Valid()) {
            std::vector<UniquePidl> ownedAbs;
            std::vector<PCUITEMID_CHILD> childPidls;
            for (const auto& p : allPaths) {
                UniquePidl abs;
                if (FAILED(SHParseDisplayName(p.c_str(), nullptr, abs.OutParam(), 0, nullptr)) || !abs.Valid()) {
                    continue;
                }
                PCUITEMID_CHILD child = ILFindLastID(abs.Get());
                if (!child) continue;
                childPidls.push_back(child);
                ownedAbs.push_back(std::move(abs));
            }
            if (!childPidls.empty()) {
                SHCreateDataObject(parentPidl.Get(), static_cast<UINT>(childPidls.size()),
                                   childPidls.data(), nullptr, IID_PPV_ARGS(&dataObject));
            }
        }
    }
    if (!dataObject) {
        dataObject.Attach(new HdropDataObject(allPaths));
    }

    ComPtr<IDragSourceHelper> dragSrcHelper;
    if (SUCCEEDED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dragSrcHelper))) && dragSrcHelper) {
        ComPtr<IDragSourceHelper2> dragSrcHelper2;
        if (SUCCEEDED(dragSrcHelper.As(&dragSrcHelper2)) && dragSrcHelper2) {
            dragSrcHelper2->SetFlags(DSH_ALLOWDROPDESCRIPTIONTEXT);
        }
        POINT dragOrigin = startListClientPt;
        dragSrcHelper->InitializeFromWindow(m_list, &dragOrigin, dataObject.Get());
    }

    if (GetCapture() == m_list || GetCapture() == m_parent) {
        ReleaseCapture();
    }

    ComPtr<DesktopDropSource> dropSource(new DesktopDropSource());
    DWORD effect = DROPEFFECT_NONE;
    m_oleDragActive = true;
    m_internalDropHandled = false;
    HRESULT hr = DoDragDrop(dataObject.Get(), dropSource.Get(),
                            DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    m_oleDragActive = false;
    SetDropHighlight(-1);
    m_dragIndices.clear();

    if (!m_internalDropHandled && SUCCEEDED(hr) && effect != DROPEFFECT_NONE) {
        Refresh();
    }
}

bool DesktopIcons::HandleExternalDrop(IDataObject* dataObj, POINT dropScreenPt, DWORD effect) {
    if (!dataObj || !m_list) return false;
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (FAILED(dataObj->GetData(&fe, &stg))) return false;

    std::vector<std::wstring> paths;
    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
        if (HDROP drop = static_cast<HDROP>(GlobalLock(stg.hGlobal))) {
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; i++) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring p(len, L'\0');
                    DragQueryFileW(drop, i, p.data(), len + 1);
                    paths.push_back(std::move(p));
                }
            }
            GlobalUnlock(stg.hGlobal);
        }
    }
    ReleaseStgMedium(&stg);
    if (paths.empty()) return false;

    POINT dropPt = dropScreenPt;
    ScreenToClient(m_list, &dropPt);
    LVHITTESTINFO ht{};
    ht.pt = dropPt;
    int targetIdx = ListView_HitTest(m_list, &ht);

    if (targetIdx >= 0 && targetIdx < static_cast<int>(m_items.size())) {
        const DesktopItem& target = m_items[targetIdx];
        if (target.isRecycleBin) {
            std::wstring multi;
            for (const auto& p : paths) {
                multi += p;
                multi.push_back(L'\0');
            }
            multi.push_back(L'\0');
            SHFILEOPSTRUCTW op{};
            op.hwnd = nullptr;
            op.wFunc = FO_DELETE;
            op.pFrom = multi.c_str();
            op.fFlags = (GetKeyState(VK_SHIFT) & 0x8000) ? 0 : FOF_ALLOWUNDO;
            if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
                Refresh();
                return true;
            }
            return false;
        }
        if (target.isFolder) {
            std::wstring targetNorm = NormalizeFSPath(target.fullPath);
            std::wstring multi;
            for (const auto& p : paths) {
                std::wstring srcNorm = NormalizeFSPath(p);
                if (srcNorm.empty() || _wcsicmp(srcNorm.c_str(), targetNorm.c_str()) == 0) continue;
                std::wstring prefix = srcNorm;
                if (prefix.back() != L'\\') prefix.push_back(L'\\');
                if (_wcsicmp(targetNorm.substr(0, prefix.size()).c_str(), prefix.c_str()) == 0) continue;
                multi += p;
                multi.push_back(L'\0');
            }
            if (multi.empty()) return false;
            multi.push_back(L'\0');
            std::wstring dst = target.fullPath + L'\0' + L'\0';
            SHFILEOPSTRUCTW op{};
            op.hwnd = nullptr;
            op.wFunc = (effect & DROPEFFECT_MOVE) ? FO_MOVE : FO_COPY;
            op.pFrom = multi.c_str();
            op.pTo = dst.c_str();
            op.fFlags = FOF_RENAMEONCOLLISION;
            if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
                Refresh();
                return true;
            }
            return false;
        }
    }

    if (m_userDesktop.empty()) return false;
    const bool wantMove = (effect & DROPEFFECT_MOVE) != 0;
    const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const std::wstring desktopNorm = NormalizeFSPath(m_userDesktop);
    const std::wstring publicNorm = NormalizeFSPath(m_publicDesktop);

    std::vector<std::wstring> filtered;
    for (const auto& p : paths) {
        std::wstring parentNorm = NormalizeFSPath(ParentDirOf(p));
        const bool alreadyOnDesktop =
            (!desktopNorm.empty() && _wcsicmp(parentNorm.c_str(), desktopNorm.c_str()) == 0) ||
            (!publicNorm.empty() && _wcsicmp(parentNorm.c_str(), publicNorm.c_str()) == 0);
        if (alreadyOnDesktop && (!ctrlDown || m_oleDragActive)) {
            continue;
        }
        filtered.push_back(p);
    }
    if (filtered.empty()) return false;

    std::wstring multi;
    for (const auto& p : filtered) {
        multi += p;
        multi.push_back(L'\0');
    }
    multi.push_back(L'\0');

    RECT rc{};
    GetClientRect(m_list, &rc);
    int listW = std::max(m_cellW, static_cast<int>(rc.right - rc.left));
    int listH = std::max(m_cellH, static_cast<int>(rc.bottom - rc.top));
    int padX = static_cast<int>(std::lround(6.0f * m_dpiScale));
    int padY = static_cast<int>(std::lround(4.0f * m_dpiScale));
    int extraRight = static_cast<int>(std::lround(8.0f * m_dpiScale));
    int extraBottom = static_cast<int>(std::lround(16.0f * m_dpiScale));
    int maxX = std::max(padX, listW - m_cellW - extraRight);
    int maxY = std::max(padY, listH - m_cellH - extraBottom);

    int cascade = 0;
    for (const auto& p : filtered) {
        std::wstring fname = FileNameOf(p);
        if (!fname.empty()) {
            std::wstring destKey = ToLower(m_userDesktop + L"\\" + fname);
            int nx = std::clamp<int>(dropPt.x - m_cellW / 2 + cascade * 20, padX, maxX);
            int ny = std::clamp<int>(dropPt.y - m_cellH / 2 + cascade * 20, padY, maxY);
            m_savedPos[destKey] = POINT{nx, ny};
            cascade++;
        }
    }
    SavePositions();

    std::wstring dst = m_userDesktop + L'\0' + L'\0';
    SHFILEOPSTRUCTW op{};
    op.hwnd = nullptr;
    op.wFunc = wantMove ? FO_MOVE : FO_COPY;
    op.pFrom = multi.c_str();
    op.pTo = dst.c_str();
    op.fFlags = FOF_RENAMEONCOLLISION;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        Refresh();
        return true;
    }
    return false;
}

DesktopDropTarget::DesktopDropTarget(DesktopIcons* owner, HWND list)
    : m_owner(owner), m_list(list) {
    CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&m_dropHelper));
}

void DesktopDropTarget::DetachOwner() {
    m_owner = nullptr;
    m_list = nullptr;
}

IFACEMETHODIMP DesktopDropTarget::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropTarget) {
        *ppvObject = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) DesktopDropTarget::AddRef() {
    return static_cast<ULONG>(InterlockedIncrement(&m_ref));
}

IFACEMETHODIMP_(ULONG) DesktopDropTarget::Release() {
    ULONG refs = static_cast<ULONG>(InterlockedDecrement(&m_ref));
    if (refs == 0) delete this;
    return refs;
}

void DesktopDropTarget::ComputeEffect(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    if (!pdwEffect) return;
    if (!m_owner || !m_list) {
        *pdwEffect = DROPEFFECT_NONE;
        return;
    }

    POINT clientPt{pt.x, pt.y};
    ScreenToClient(m_list, &clientPt);
    LVHITTESTINFO ht{};
    ht.pt = clientPt;
    int hit = ListView_HitTest(m_list, &ht);

    bool overRecycle = false;
    bool overFolder = false;
    std::wstring folderPath;
    if (hit >= 0 && hit < static_cast<int>(m_owner->m_items.size())) {
        const DesktopItem& target = m_owner->m_items[hit];
        bool selfDragged = m_owner->m_oleDragActive &&
            (std::find(m_owner->m_dragIndices.begin(), m_owner->m_dragIndices.end(), hit) !=
             m_owner->m_dragIndices.end());
        if (!selfDragged) {
            overRecycle = target.isRecycleBin;
            overFolder = !target.isRecycleBin && target.isFolder;
            if (overFolder) folderPath = target.fullPath;
        }
    }

    if (m_owner->m_oleDragActive) {
        m_owner->SetDropHighlight((overRecycle || overFolder) ? hit : -1);
        DWORD allowed = *pdwEffect;
        *pdwEffect = (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE : (allowed & DROPEFFECT_COPY);
        return;
    }

    if (!m_canAcceptExternal) {
        m_owner->SetDropHighlight(-1);
        *pdwEffect = DROPEFFECT_NONE;
        return;
    }

    m_owner->SetDropHighlight((overRecycle || overFolder) ? hit : -1);
    DWORD allowed = *pdwEffect;
    DWORD wanted = DROPEFFECT_COPY;
    if (overRecycle) {
        wanted = DROPEFFECT_MOVE;
    } else if (grfKeyState & MK_CONTROL) {
        wanted = DROPEFFECT_COPY;
    } else if (grfKeyState & MK_SHIFT) {
        wanted = DROPEFFECT_MOVE;
    } else {
        const std::wstring& dst = overFolder ? folderPath : m_owner->m_userDesktop;
        if (m_firstExtPath.size() >= 2 && m_firstExtPath[1] == L':' &&
            dst.size() >= 2 && dst[1] == L':' &&
            std::towupper(m_firstExtPath[0]) == std::towupper(dst[0])) {
            wanted = DROPEFFECT_MOVE;
        } else {
            wanted = DROPEFFECT_COPY;
        }
    }

    if ((allowed & wanted) != 0) {
        *pdwEffect = wanted;
    } else if ((allowed & DROPEFFECT_COPY) != 0) {
        *pdwEffect = DROPEFFECT_COPY;
    } else if ((allowed & DROPEFFECT_MOVE) != 0) {
        *pdwEffect = DROPEFFECT_MOVE;
    } else {
        *pdwEffect = DROPEFFECT_NONE;
    }
}

IFACEMETHODIMP DesktopDropTarget::DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    m_canAcceptExternal = HasCFHdrop(pDataObj);
    m_firstExtPath = (!m_owner || m_owner->m_oleDragActive || !m_canAcceptExternal)
        ? std::wstring()
        : PeekFirstDropPath(pDataObj);
    ComputeEffect(pDataObj, grfKeyState, pt, pdwEffect);
    if (m_dropHelper && m_list) {
        POINT spt{pt.x, pt.y};
        m_dropHelper->DragEnter(m_list, pDataObj, &spt, pdwEffect ? *pdwEffect : DROPEFFECT_NONE);
    }
    return S_OK;
}

IFACEMETHODIMP DesktopDropTarget::DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    ComputeEffect(nullptr, grfKeyState, pt, pdwEffect);
    if (m_dropHelper) {
        POINT spt{pt.x, pt.y};
        m_dropHelper->DragOver(&spt, pdwEffect ? *pdwEffect : DROPEFFECT_NONE);
    }
    return S_OK;
}

IFACEMETHODIMP DesktopDropTarget::DragLeave() {
    if (m_owner) {
        m_owner->SetDropHighlight(-1);
    }
    if (m_dropHelper) {
        m_dropHelper->DragLeave();
    }
    m_canAcceptExternal = false;
    m_firstExtPath.clear();
    return S_OK;
}

IFACEMETHODIMP DesktopDropTarget::Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) {
    ComputeEffect(pDataObj, grfKeyState, pt, pdwEffect);
    POINT spt{pt.x, pt.y};
    if (m_dropHelper) {
        m_dropHelper->Drop(pDataObj, &spt, pdwEffect ? *pdwEffect : DROPEFFECT_NONE);
    }
    if (m_owner) {
        m_owner->SetDropHighlight(-1);
        if (m_owner->m_oleDragActive && m_list) {
            POINT clientPt = spt;
            ScreenToClient(m_list, &clientPt);
            m_owner->ApplyInternalDrop(clientPt);
            m_owner->m_internalDropHandled = true;
            if (pdwEffect) *pdwEffect = DROPEFFECT_NONE;
            m_canAcceptExternal = false;
            m_firstExtPath.clear();
            return S_OK;
        }
        if (m_canAcceptExternal && pdwEffect && *pdwEffect != DROPEFFECT_NONE) {
            if (!m_owner->HandleExternalDrop(pDataObj, spt, *pdwEffect)) {
                *pdwEffect = DROPEFFECT_NONE;
            }
        } else if (pdwEffect) {
            *pdwEffect = DROPEFFECT_NONE;
        }
    }
    m_canAcceptExternal = false;
    m_firstExtPath.clear();
    return S_OK;
}

bool DesktopIcons::HandleParentMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* outResult) {
    if (!m_parent || hWnd != m_parent) return false;

    if ((msg == WM_MOUSEACTIVATE || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) &&
        !IsWindowEnabled(m_parent)) {
        EnableWindow(m_parent, TRUE);
    }

    if (m_dragging) {
        switch (msg) {
            case WM_MOUSEMOVE:
                UpdateDrag();
                if (outResult) *outResult = 0;
                return true;
            case WM_LBUTTONUP:
                FinishDrag(false);
                if (outResult) *outResult = 0;
                return true;
            case WM_RBUTTONDOWN:
            case WM_CAPTURECHANGED:
            case WM_CANCELMODE:
                FinishDrag(true);
                if (outResult) *outResult = 0;
                return true;
            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    FinishDrag(true);
                    if (outResult) *outResult = 0;
                    return true;
                }
                break;
        }
    }

    switch (msg) {
        case WM_APP_DESKTOP_REFRESH:
            SetTimer(m_parent, kRefreshDebounceTimerId, 250, nullptr);
            if (outResult) *outResult = 0;
            return true;

        case WM_KEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_RETURN) {
                OpenSelectedItems();
            } else if (wParam == VK_F2) {
                BeginRenameSelected();
            } else if (wParam == VK_DELETE) {
                DeleteSelectedItems(shift);
            } else if (wParam == VK_F5) {
                Refresh();
            } else if (ctrl && wParam == 'A' && m_list) {
                ListView_SetItemState(m_list, -1, LVIS_SELECTED, LVIS_SELECTED);
            } else if (ctrl && wParam == 'C') {
                CopySelectedToClipboard(false);
            } else if (ctrl && wParam == 'X') {
                CopySelectedToClipboard(true);
            } else if (ctrl && wParam == 'V') {
                PasteFromClipboard();
            } else {
                return false;
            }
            if (outResult) *outResult = 0;
            return true;
        }

        case WM_TIMER:
            if (wParam == kRefreshDebounceTimerId) {
                KillTimer(m_parent, kRefreshDebounceTimerId);
                Refresh();
                if (outResult) *outResult = 0;
                return true;
            }
            if (wParam == kSavePositionsTimerId) {
                KillTimer(m_parent, kSavePositionsTimerId);
                SavePositions();
                if (outResult) *outResult = 0;
                return true;
            }
            return false;

        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            if (m_oleDragActive || m_dragging) {
                if (hDrop) DragFinish(hDrop);
                if (outResult) *outResult = 0;
                return true;
            }
            if (!m_userDesktop.empty() && hDrop) {
                const std::wstring desktopNorm = NormalizeFSPath(m_userDesktop);
                const std::wstring publicNorm = NormalizeFSPath(m_publicDesktop);
                UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                std::wstring multi;
                for (UINT i = 0; i < count; i++) {
                    UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    if (len > 0) {
                        std::wstring p(len, L'\0');
                        DragQueryFileW(hDrop, i, p.data(), len + 1);
                        std::wstring pdir = NormalizeFSPath(ParentDirOf(p));
                        const bool alreadyOnDesktop =
                            (!desktopNorm.empty() && _wcsicmp(pdir.c_str(), desktopNorm.c_str()) == 0) ||
                            (!publicNorm.empty() && _wcsicmp(pdir.c_str(), publicNorm.c_str()) == 0);
                        if (alreadyOnDesktop) {
                            continue;
                        }
                        multi += p;
                        multi.push_back(L'\0');
                    }
                }
                if (!multi.empty()) {
                    multi.push_back(L'\0');
                    std::wstring dst = m_userDesktop + L'\0' + L'\0';
                    SHFILEOPSTRUCTW op{};
                    op.hwnd = nullptr;
                    op.wFunc = FO_COPY;
                    op.pFrom = multi.c_str();
                    op.pTo = dst.c_str();
                    op.fFlags = FOF_RENAMEONCOLLISION;
                    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
                        Refresh();
                    }
                }
            }
            if (hDrop) DragFinish(hDrop);
            if (outResult) *outResult = 0;
            return true;
        }

        case WM_CONTEXTMENU: {
            HWND srcWnd = reinterpret_cast<HWND>(wParam);
            if (m_contextMenuOpen) {
                if (outResult) *outResult = 0;
                return true;
            }
            if (srcWnd == m_list) {
                if (lParam != static_cast<LPARAM>(-1)) {
                    // Mouse right-click already handled by NM_RCLICK; suppress bubbled WM_CONTEXTMENU.
                    if (outResult) *outResult = 0;
                    return true;
                }
                std::vector<int> sel;
                int idx = -1;
                while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
                    sel.push_back(idx);
                }
                POINT pt{};
                if (!sel.empty() && ListView_GetItemPosition(m_list, sel[0], &pt)) {
                    pt.x += m_cellW / 2;
                    pt.y += m_cellH / 2;
                    ClientToScreen(m_list, &pt);
                } else {
                    GetCursorPos(&pt);
                }
                m_contextMenuOpen = true;
                if (!sel.empty()) {
                    ShowItemContextMenu(sel, pt);
                } else {
                    ShowBackgroundMenu(pt);
                }
                m_contextMenuOpen = false;
                m_lastRClickTick = GetTickCount64();
                if (outResult) *outResult = 0;
                return true;
            }
            if ((GetTickCount64() - m_lastRClickTick) < 350) {
                if (outResult) *outResult = 0;
                return true;
            }
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            if (pt.x == -1 && pt.y == -1) {
                GetCursorPos(&pt);
            }
            m_contextMenuOpen = true;
            ShowBackgroundMenu(pt);
            m_contextMenuOpen = false;
            m_lastRClickTick = GetTickCount64();
            if (outResult) *outResult = 0;
            return true;
        }

        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lParam);
            if (!nm || nm->hwndFrom != m_list) return false;

            switch (nm->code) {
                case NM_CLICK: {
                    SetActiveWindow(m_parent);
                    SetFocus(m_list);
                    AllowSetForegroundWindow(ASFW_ANY);
                    auto* act = reinterpret_cast<NMITEMACTIVATE*>(lParam);
                    if (!act || act->iItem < 0) {
                        ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                        SendMessageW(m_list, WM_UPDATEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
                        InvalidateRect(m_list, nullptr, FALSE);
                    }
                    if (outResult) *outResult = 0;
                    return true;
                }

                case LVN_ITEMCHANGED: {
                    auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                    if (nmlv && (nmlv->uChanged & LVIF_STATE) &&
                        (nmlv->uOldState & LVIS_SELECTED) && !(nmlv->uNewState & LVIS_SELECTED) &&
                        ListView_GetSelectedCount(m_list) == 0) {
                        ListView_SetItemState(m_list, -1, 0, LVIS_FOCUSED);
                        InvalidateRect(m_list, nullptr, FALSE);
                    }
                    return false;
                }

                case NM_KILLFOCUS: {
                    if (!m_contextMenuOpen && !m_oleDragActive && !m_dragging && !ListView_GetEditControl(m_list)) {
                        ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                        InvalidateRect(m_list, nullptr, FALSE);
                    }
                    return false;
                }

                case NM_DBLCLK: {
                    auto* act = reinterpret_cast<NMITEMACTIVATE*>(lParam);
                    if (act && act->iItem >= 0 && act->iItem < static_cast<int>(m_items.size())) {
                        int selCount = ListView_GetSelectedCount(m_list);
                        if (selCount > 1 &&
                            (ListView_GetItemState(m_list, act->iItem, LVIS_SELECTED) & LVIS_SELECTED)) {
                            OpenSelectedItems();
                        } else {
                            OpenItem(m_items[act->iItem]);
                        }
                    }
                    ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                    if (outResult) *outResult = 0;
                    return true;
                }

                case LVN_BEGINDRAG: {
                    auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                    StartOleOrLocalDrag(nmlv->iItem, nmlv->ptAction);
                    if (outResult) *outResult = 0;
                    return true;
                }

                case NM_RELEASEDCAPTURE:
                    SetTimer(m_parent, kSavePositionsTimerId, 300, nullptr);
                    return false;

                case NM_RCLICK: {
                    SetActiveWindow(m_parent);
                    SetFocus(m_list);
                    AllowSetForegroundWindow(ASFW_ANY);
                    if (m_contextMenuOpen) {
                        if (outResult) *outResult = 1;
                        return true;
                    }
                    POINT pt{};
                    GetCursorPos(&pt);
                    POINT clientPt = pt;
                    ScreenToClient(m_list, &clientPt);
                    LVHITTESTINFO ht{};
                    ht.pt = clientPt;
                    int hit = ListView_HitTest(m_list, &ht);
                    std::vector<int> sel;
                    if (hit >= 0) {
                        if (!(ListView_GetItemState(m_list, hit, LVIS_SELECTED) & LVIS_SELECTED)) {
                            ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                            ListView_SetItemState(m_list, hit, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                        }
                        int idx = -1;
                        while ((idx = ListView_GetNextItem(m_list, idx, LVNI_SELECTED)) != -1) {
                            sel.push_back(idx);
                        }
                    } else {
                        ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                    }
                    m_contextMenuOpen = true;
                    if (!sel.empty()) {
                        ShowItemContextMenu(sel, pt);
                    } else {
                        ShowBackgroundMenu(pt);
                    }
                    m_contextMenuOpen = false;
                    m_lastRClickTick = GetTickCount64();
                    if (outResult) *outResult = 1;
                    return true;
                }

                case LVN_KEYDOWN: {
                    auto* kd = reinterpret_cast<NMLVKEYDOWN*>(lParam);
                    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    if (kd->wVKey == VK_ESCAPE && m_dragging) {
                        FinishDrag(true);
                    } else if (kd->wVKey == VK_RETURN) {
                        OpenSelectedItems();
                    } else if (kd->wVKey == VK_F2) {
                        BeginRenameSelected();
                    } else if (kd->wVKey == VK_DELETE) {
                        DeleteSelectedItems(shift);
                    } else if (kd->wVKey == VK_F5) {
                        Refresh();
                    } else if (ctrl && kd->wVKey == 'A') {
                        ListView_SetItemState(m_list, -1, LVIS_SELECTED, LVIS_SELECTED);
                    } else if (ctrl && kd->wVKey == 'C') {
                        CopySelectedToClipboard(false);
                    } else if (ctrl && kd->wVKey == 'X') {
                        CopySelectedToClipboard(true);
                    } else if (ctrl && kd->wVKey == 'V') {
                        PasteFromClipboard();
                    }
                    if (outResult) *outResult = 0;
                    return true;
                }

                case LVN_ENDLABELEDITW: {
                    auto* di = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                    if (!di || !di->item.pszText || !di->item.pszText[0]) {
                        if (outResult) *outResult = FALSE;
                        return true;
                    }
                    int idx = di->item.iItem;
                    if (idx < 0 || idx >= static_cast<int>(m_items.size()) || m_items[idx].isRecycleBin) {
                        if (outResult) *outResult = FALSE;
                        return true;
                    }
                    DesktopItem& item = m_items[idx];
                    std::wstring newDisplay = di->item.pszText;
                    if (newDisplay == item.displayName) {
                        if (outResult) *outResult = FALSE;
                        return true;
                    }
                    std::wstring newFile = newDisplay + item.hiddenExt;
                    std::wstring newPath = ParentDirOf(item.fullPath) + L"\\" + newFile;
                    if (MoveFileW(item.fullPath.c_str(), newPath.c_str())) {
                        std::wstring oldKey = ToLower(item.fullPath);
                        if (auto it = m_savedPos.find(oldKey); it != m_savedPos.end()) {
                            POINT pt = it->second;
                            m_savedPos.erase(it);
                            m_savedPos[ToLower(newPath)] = pt;
                        }
                        item.fullPath = newPath;
                        item.fileName = newFile;
                        item.displayName = newDisplay;
                        SavePositions();
                        if (outResult) *outResult = TRUE;
                    } else {
                        if (outResult) *outResult = FALSE;
                    }
                    return true;
                }
            }
            return false;
        }
    }
    return false;
}

void DesktopIcons::StartWatcher() {
    StopWatcher();
    m_watchStop.store(false, std::memory_order_release);
    m_watchStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_watchStopEvent) return;

    std::wstring uDir = m_userDesktop;
    std::wstring pDir = m_publicDesktop;
    HWND parent = m_parent;
    HANDLE stopEvt = m_watchStopEvent;

    m_watchThread = std::thread([this, uDir, pDir, parent, stopEvt]() {
        struct WatchSlot {
            HANDLE dir = INVALID_HANDLE_VALUE;
            HANDLE evt = nullptr;
            OVERLAPPED ov{};
            alignas(DWORD) BYTE buf[8192]{};
            bool pending = false;
        };

        std::vector<WatchSlot> slots(2);
        auto openSlot = [](WatchSlot& s, const std::wstring& path) {
            if (path.empty()) return false;
            s.dir = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
            if (s.dir == INVALID_HANDLE_VALUE) return false;
            s.evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!s.evt) {
                CloseHandle(s.dir);
                s.dir = INVALID_HANDLE_VALUE;
                return false;
            }
            s.ov.hEvent = s.evt;
            return true;
        };

        auto armSlot = [](WatchSlot& s) {
            if (s.dir == INVALID_HANDLE_VALUE) return;
            ResetEvent(s.evt);
            DWORD bytes = 0;
            BOOL ok = ReadDirectoryChangesW(
                s.dir, s.buf, sizeof(s.buf), FALSE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES,
                &bytes, &s.ov, nullptr);
            s.pending = (ok || GetLastError() == ERROR_IO_PENDING);
        };

        openSlot(slots[0], uDir);
        if (!pDir.empty() && _wcsicmp(pDir.c_str(), uDir.c_str()) != 0) {
            openSlot(slots[1], pDir);
        }
        for (auto& s : slots) armSlot(s);

        std::vector<HANDLE> waitHandles{stopEvt};
        std::vector<size_t> slotIdx;
        for (size_t i = 0; i < slots.size(); i++) {
            if (slots[i].pending && slots[i].evt) {
                waitHandles.push_back(slots[i].evt);
                slotIdx.push_back(i);
            }
        }

        while (!m_watchStop.load(std::memory_order_acquire) && waitHandles.size() > 1) {
            DWORD w = WaitForMultipleObjects(static_cast<DWORD>(waitHandles.size()), waitHandles.data(), FALSE, INFINITE);
            if (w == WAIT_OBJECT_0 || m_watchStop.load(std::memory_order_acquire)) break;
            if (w > WAIT_OBJECT_0 && w < WAIT_OBJECT_0 + waitHandles.size()) {
                size_t si = slotIdx[w - WAIT_OBJECT_0 - 1];
                DWORD transferred = 0;
                GetOverlappedResult(slots[si].dir, &slots[si].ov, &transferred, FALSE);
                armSlot(slots[si]);
                if (parent && IsWindow(parent)) {
                    PostMessageW(parent, WM_APP_DESKTOP_REFRESH, 0, 0);
                }
            }
        }

        for (auto& s : slots) {
            if (s.dir != INVALID_HANDLE_VALUE) {
                CancelIoEx(s.dir, &s.ov);
                CloseHandle(s.dir);
            }
            if (s.evt) CloseHandle(s.evt);
        }
    });
}

void DesktopIcons::StopWatcher() {
    m_watchStop.store(true, std::memory_order_release);
    if (m_watchStopEvent) {
        SetEvent(m_watchStopEvent);
    }
    if (m_watchThread.joinable()) {
        m_watchThread.join();
    }
    if (m_watchStopEvent) {
        CloseHandle(m_watchStopEvent);
        m_watchStopEvent = nullptr;
    }
}
