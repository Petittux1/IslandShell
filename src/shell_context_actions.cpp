#include "shell_context_actions.h"
#include "mac_i18n.h"

#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <cstring>
#include <cwctype>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace shellact {
namespace {

class UniquePidl {
public:
    UniquePidl() = default;
    explicit UniquePidl(LPITEMIDLIST p) : m_ptr(p) {}
    ~UniquePidl() { Reset(); }

    UniquePidl(const UniquePidl&) = delete;
    UniquePidl& operator=(const UniquePidl&) = delete;

    UniquePidl(UniquePidl&& other) noexcept : m_ptr(other.m_ptr) {
        other.m_ptr = nullptr;
    }
    UniquePidl& operator=(UniquePidl&& other) noexcept {
        if (this != &other) {
            Reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }

    void Reset(LPITEMIDLIST p = nullptr) {
        if (m_ptr) CoTaskMemFree(m_ptr);
        m_ptr = p;
    }

    LPITEMIDLIST* OutParam() {
        Reset();
        return &m_ptr;
    }

    LPITEMIDLIST Get() const { return m_ptr; }
    bool Valid() const { return m_ptr != nullptr; }

private:
    LPITEMIDLIST m_ptr = nullptr;
};

std::wstring NormalizeFsPath(std::wstring p) {
    for (auto& ch : p) {
        if (ch == L'/') ch = L'\\';
    }
    while (p.size() > 3 && p.back() == L'\\') {
        p.pop_back();
    }
    return p;
}

bool IsRealDirectory(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool EndsWithCaseInsensitive(const std::wstring& s, PCWSTR suffix) {
    size_t slen = wcslen(suffix);
    if (s.size() < slen) return false;
    return _wcsicmp(s.c_str() + (s.size() - slen), suffix) == 0;
}

std::wstring ParentDirOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    if (pos == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, pos);
}

std::wstring BuildUniqueLnkPath(const std::wstring& destDir, const std::wstring& baseName) {
    std::wstring dir = destDir;
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') {
        dir.push_back(L'\\');
    }
    std::wstring cand = dir + baseName + L".lnk";
    if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return cand;
    }
    for (int i = 2; i < 10000; i++) {
        cand = dir + baseName + L" (" + std::to_wstring(i) + L").lnk";
        if (GetFileAttributesW(cand.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return cand;
        }
    }
    return dir + baseName + L".lnk";
}

bool ReadRegStringValue(HKEY root, const std::wstring& subKey, PCWSTR valueName, std::wstring& out) {
    DWORD sizeBytes = 0;
    LSTATUS st = RegGetValueW(
        root,
        subKey.c_str(),
        valueName,
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
        nullptr,
        nullptr,
        &sizeBytes);
    if (st != ERROR_SUCCESS || sizeBytes < sizeof(WCHAR)) return false;

    std::wstring buf(sizeBytes / sizeof(WCHAR), L'\0');
    st = RegGetValueW(
        root,
        subKey.c_str(),
        valueName,
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
        nullptr,
        buf.data(),
        &sizeBytes);
    if (st != ERROR_SUCCESS) return false;

    size_t n = wcsnlen(buf.c_str(), buf.size());
    buf.resize(n);
    while (!buf.empty() && (buf.back() == L' ' || buf.back() == L'\t')) buf.pop_back();
    size_t first = buf.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return false;
    if (first > 0) buf.erase(0, first);
    if (buf.empty()) return false;
    out = std::move(buf);
    return true;
}

bool VerifyInprocServerDllExists(const std::wstring& clsidStr) {
    if (clsidStr.empty()) return false;
    std::wstring dllPath;
    if (!ReadRegStringValue(HKEY_CLASSES_ROOT, L"CLSID\\" + clsidStr + L"\\InprocServer32", nullptr, dllPath)) {
        return false;
    }
    if (dllPath.size() >= 2 && dllPath.front() == L'"' && dllPath.back() == L'"') {
        dllPath = dllPath.substr(1, dllPath.size() - 2);
    }
    if (dllPath.find(L'%') != std::wstring::npos) {
        WCHAR expanded[MAX_PATH * 4]{};
        DWORD len = ExpandEnvironmentStringsW(dllPath.c_str(), expanded, ARRAYSIZE(expanded));
        if (len > 0 && len < ARRAYSIZE(expanded)) {
            dllPath.assign(expanded);
        }
    }
    DWORD attr = GetFileAttributesW(dllPath.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool ResolveXiaomiShareClsid(CLSID& clsidOut, std::wstring* clsidStrOut) {
    std::wstring clsidStr;
    if (!ReadRegStringValue(HKEY_CLASSES_ROOT, L"*\\shell\\MiDropExtMenu", L"ExplorerCommandHandler", clsidStr) &&
        !ReadRegStringValue(HKEY_CLASSES_ROOT, L"Directory\\shell\\MiDropExtMenu", L"ExplorerCommandHandler", clsidStr)) {
        return false;
    }
    if (FAILED(CLSIDFromString(clsidStr.c_str(), &clsidOut))) {
        return false;
    }
    if (!VerifyInprocServerDllExists(clsidStr)) {
        return false;
    }
    if (clsidStrOut) *clsidStrOut = clsidStr;
    return true;
}

bool ResolveDefenderClsid(CLSID& clsidOut, std::wstring* clsidStrOut) {
    std::wstring clsidStr;
    if (!ReadRegStringValue(HKEY_CLASSES_ROOT, L"*\\shellex\\ContextMenuHandlers\\EPP", nullptr, clsidStr) &&
        !ReadRegStringValue(HKEY_CLASSES_ROOT, L"Directory\\shellex\\ContextMenuHandlers\\EPP", nullptr, clsidStr)) {
        clsidStr = L"{09A47860-11B0-4DA5-AFA5-26D86198A780}";
    }
    if (FAILED(CLSIDFromString(clsidStr.c_str(), &clsidOut))) {
        return false;
    }
    if (!VerifyInprocServerDllExists(clsidStr)) {
        return false;
    }
    if (clsidStrOut) *clsidStrOut = clsidStr;
    return true;
}

HGLOBAL BuildHdropGlobal(const std::vector<std::wstring>& paths) {
    std::wstring multi;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        multi += p;
        multi.push_back(L'\0');
    }
    if (multi.empty()) return nullptr;
    multi.push_back(L'\0');

    SIZE_T sz = sizeof(DROPFILES) + multi.size() * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GHND | GMEM_SHARE, sz);
    if (!hg) return nullptr;
    if (auto* df = static_cast<DROPFILES*>(GlobalLock(hg))) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        std::memcpy(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES), multi.data(), multi.size() * sizeof(wchar_t));
        GlobalUnlock(hg);
    } else {
        GlobalFree(hg);
        return nullptr;
    }
    return hg;
}

class HdropDataObject final : public IDataObject {
public:
    explicit HdropDataObject(std::vector<std::wstring> paths) : m_paths(std::move(paths)) {}
    ~HdropDataObject() = default;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return m_ref.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP GetData(FORMATETC* pfe, STGMEDIUM* pmed) override {
        if (!pfe || !pmed) return E_INVALIDARG;
        if (pfe->cfFormat == CF_HDROP && pfe->dwAspect == DVASPECT_CONTENT &&
            (pfe->tymed & TYMED_HGLOBAL) != 0) {
            HGLOBAL hg = BuildHdropGlobal(m_paths);
            if (!hg) return E_OUTOFMEMORY;
            pmed->tymed = TYMED_HGLOBAL;
            pmed->hGlobal = hg;
            pmed->pUnkForRelease = nullptr;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    STDMETHODIMP QueryGetData(FORMATETC* pfe) override {
        if (!pfe) return E_INVALIDARG;
        if (pfe->cfFormat == CF_HDROP && pfe->dwAspect == DVASPECT_CONTENT &&
            (pfe->tymed & TYMED_HGLOBAL) != 0) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pfeOut) override {
        if (!pfeOut) return E_INVALIDARG;
        pfeOut->ptd = nullptr;
        return E_NOTIMPL;
    }

    STDMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }

    STDMETHODIMP EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppEnum) override {
        if (!ppEnum) return E_INVALIDARG;
        *ppEnum = nullptr;
        if (dwDirection != DATADIR_GET) return E_NOTIMPL;
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return SHCreateStdEnumFmtEtc(1, &fe, ppEnum);
    }

    STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    std::atomic<ULONG> m_ref{1};
    std::vector<std::wstring> m_paths;
};

ComPtr<IDataObject> BuildDataObjectForPaths(const std::vector<std::wstring>& paths) {
    std::vector<std::wstring> clean;
    clean.reserve(paths.size());
    std::wstring commonParent;
    bool sameParent = true;

    for (const auto& raw : paths) {
        std::wstring p = NormalizeFsPath(raw);
        if (p.empty()) continue;
        // Drive roots (e.g. "C:\") don't share a real filesystem parent directory cleanly;
        // let them fall back cleanly if needed.
        std::wstring pdir = NormalizeFsPath(ParentDirOf(p));
        if (pdir.empty() || _wcsicmp(p.c_str(), pdir.c_str()) == 0) {
            sameParent = false;
        } else if (commonParent.empty()) {
            commonParent = pdir;
        } else if (_wcsicmp(commonParent.c_str(), pdir.c_str()) != 0) {
            sameParent = false;
        }
        clean.push_back(std::move(p));
    }
    if (clean.empty()) return nullptr;

    ComPtr<IDataObject> dataObject;
    if (sameParent && !commonParent.empty()) {
        UniquePidl parentPidl;
        if (SUCCEEDED(SHParseDisplayName(commonParent.c_str(), nullptr, parentPidl.OutParam(), 0, nullptr)) &&
            parentPidl.Valid()) {
            std::vector<UniquePidl> ownedAbs;
            std::vector<PCUITEMID_CHILD> childPidls;
            for (const auto& p : clean) {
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
                SHCreateDataObject(
                    parentPidl.Get(),
                    static_cast<UINT>(childPidls.size()),
                    childPidls.data(),
                    nullptr,
                    IID_PPV_ARGS(&dataObject));
            }
        }
    }

    if (!dataObject) {
        dataObject.Attach(new HdropDataObject(std::move(clean)));
    }
    return dataObject;
}

bool IsClipboardCutEffect() {
    UINT fmtEffect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (!fmtEffect) return false;
    if (HANDLE hEff = GetClipboardData(fmtEffect)) {
        if (const auto* eff = static_cast<const DWORD*>(GlobalLock(hEff))) {
            DWORD val = *eff;
            GlobalUnlock(hEff);
            return (val & DROPEFFECT_MOVE) != 0 && (val & DROPEFFECT_COPY) == 0;
        }
    }
    return false;
}

// Defender's CShellExtension::QueryContextMenu queries IUnknown_GetWindow on its
// site and bails out with 0 items on background threads where GetActiveWindow() is null.
class HwndSite final : public IOleWindow {
public:
    explicit HwndSite(HWND hwnd) : m_hwnd(hwnd) {}
    ~HwndSite() = default;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IOleWindow)) {
            *ppv = static_cast<IOleWindow*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return m_ref.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP GetWindow(HWND* phwnd) override {
        if (!phwnd) return E_POINTER;
        *phwnd = m_hwnd;
        return m_hwnd ? S_OK : E_FAIL;
    }

    STDMETHODIMP ContextSensitiveHelp(BOOL) override {
        return E_NOTIMPL;
    }

private:
    std::atomic<ULONG> m_ref{1};
    HWND m_hwnd = nullptr;
};

bool RunDefenderExtension(
    const CLSID& clsid,
    const std::vector<std::wstring>& cleanPaths,
    bool invoke,
    std::wstring* menuTextOut) {
    if (menuTextOut) menuTextOut->clear();
    bool ok = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(hrInit);
    {
        ComPtr<IDataObject> dataObj = BuildDataObjectForPaths(cleanPaths);
        if (dataObj) {
            ComPtr<IShellExtInit> extInit;
            if (SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&extInit))) && extInit) {
                if (SUCCEEDED(extInit->Initialize(nullptr, dataObj.Get(), nullptr))) {
                    ComPtr<IObjectWithSite> siteHolder;
                    if (SUCCEEDED(extInit.As(&siteHolder)) && siteHolder) {
                        ComPtr<HwndSite> site;
                        site.Attach(new HwndSite(GetDesktopWindow()));
                        siteHolder->SetSite(site.Get());
                    }

                    ComPtr<IContextMenu> ctxMenu;
                    if (SUCCEEDED(extInit.As(&ctxMenu)) && ctxMenu) {
                        if (HMENU hMenu = CreatePopupMenu()) {
                            HRESULT hrQ = ctxMenu->QueryContextMenu(hMenu, 0, 1, 100, CMF_NORMAL);
                            UINT verbOffset = 0;
                            bool foundItem = false;
                            if (SUCCEEDED(hrQ) && HRESULT_CODE(hrQ) > 0) {
                                int count = GetMenuItemCount(hMenu);
                                for (int i = 0; i < count; i++) {
                                    MENUITEMINFOW mii{};
                                    mii.cbSize = sizeof(mii);
                                    mii.fMask = MIIM_ID | MIIM_FTYPE;
                                    if (GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) {
                                        if ((mii.fType & MFT_SEPARATOR) == 0 && mii.wID >= 1 && mii.wID <= 100) {
                                            verbOffset = mii.wID - 1;
                                            foundItem = true;
                                            if (menuTextOut) {
                                                WCHAR buf[256]{};
                                                if (GetMenuStringW(hMenu, static_cast<UINT>(i),
                                                                   buf, ARRAYSIZE(buf), MF_BYPOSITION) > 0) {
                                                    *menuTextOut = buf;
                                                }
                                            }
                                            break;
                                        }
                                    }
                                }
                            }

                            if (invoke) {
                                CMINVOKECOMMANDINFOEX ici{};
                                ici.cbSize = sizeof(ici);
                                ici.fMask = CMIC_MASK_UNICODE;
                                ici.lpVerb = MAKEINTRESOURCEA(verbOffset);
                                ici.lpVerbW = MAKEINTRESOURCEW(verbOffset);
                                ici.nShow = SW_SHOWNORMAL;
                                ok = SUCCEEDED(ctxMenu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici)));
                            } else {
                                ok = foundItem && (!menuTextOut || !menuTextOut->empty());
                            }
                            DestroyMenu(hMenu);
                        }
                    }

                    if (siteHolder) {
                        siteHolder->SetSite(nullptr);
                    }
                }
            }
        }
    }
    if (needUninit) CoUninitialize();
    return ok;
}

}  // namespace

bool CanPasteShortcutFromClipboard(HWND owner) {
    if (!IsClipboardFormatAvailable(CF_HDROP)) {
        return false;
    }
    if (!OpenClipboard(owner)) {
        return true;
    }
    bool cutOnly = IsClipboardCutEffect();
    CloseClipboard();
    return !cutOnly;
}

bool CreateShortcutsInDirectory(const std::vector<std::wstring>& srcPaths, const std::wstring& destDir) {
    std::wstring cleanDest = NormalizeFsPath(destDir);
    if (!IsRealDirectory(cleanDest) || srcPaths.empty()) {
        return false;
    }

    const maci18n::UiLang lang = maci18n::GetUiLang();
    const PCWSTR suffix = maci18n::Pick(
        lang,
        L" - Shortcut",
        L" - Raccourci",
        L" - \u5feb\u6377\u65b9\u5f0f");

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(hrInit);

    int createdCount = 0;
    {
        for (const auto& rawSrc : srcPaths) {
            std::wstring src = NormalizeFsPath(rawSrc);
            if (src.empty()) continue;

            DWORD attr = GetFileAttributesW(src.c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) continue;
            const bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool isLnk = !isDir && EndsWithCaseInsensitive(src, L".lnk");

            std::wstring baseName;
            if (src.size() == 3 && src[1] == L':' && src[2] == L'\\') {
                baseName = src.substr(0, 1);
            } else {
                size_t sep = src.find_last_of(L"\\/");
                baseName = (sep == std::wstring::npos) ? src : src.substr(sep + 1);
                if (isLnk && baseName.size() > 4) {
                    baseName.resize(baseName.size() - 4);
                }
            }
            if (baseName.empty()) baseName = L"Shortcut";

            std::wstring outLnkPath = BuildUniqueLnkPath(cleanDest, baseName + suffix);

            ComPtr<IShellLinkW> link;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&link))) || !link) {
                continue;
            }
            if (FAILED(link->SetPath(src.c_str()))) {
                continue;
            }
            if (!isLnk) {
                std::wstring workDir = isDir ? src : ParentDirOf(src);
                if (!workDir.empty()) {
                    link->SetWorkingDirectory(workDir.c_str());
                }
            }

            ComPtr<IPersistFile> pf;
            if (SUCCEEDED(link.As(&pf)) && pf) {
                if (SUCCEEDED(pf->Save(outLnkPath.c_str(), TRUE))) {
                    createdCount++;
                }
            }
        }
    }

    if (needUninit) {
        CoUninitialize();
    }
    return createdCount > 0;
}

bool PasteShortcutsFromClipboard(HWND owner, const std::wstring& destDir) {
    if (!IsRealDirectory(NormalizeFsPath(destDir)) || !IsClipboardFormatAvailable(CF_HDROP)) {
        return false;
    }
    if (!OpenClipboard(owner)) {
        return false;
    }

    bool cutOnly = IsClipboardCutEffect();
    std::vector<std::wstring> paths;
    if (!cutOnly) {
        if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
            HDROP drop = static_cast<HDROP>(hDrop);
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            paths.reserve(count);
            for (UINT i = 0; i < count; i++) {
                UINT len = DragQueryFileW(drop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring p(len, L'\0');
                    if (DragQueryFileW(drop, i, p.data(), len + 1) == len) {
                        paths.push_back(std::move(p));
                    }
                }
            }
        }
    }
    CloseClipboard();

    if (cutOnly || paths.empty()) return false;
    return CreateShortcutsInDirectory(paths, destDir);
}

bool IsContextMenuXiaomiShareEnabled() {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) || !appData) {
        return false;
    }
    std::wstring ini = std::wstring(appData) + L"\\MacIslandDock\\finder_prefs.ini";
    CoTaskMemFree(appData);
    return GetPrivateProfileIntW(L"ContextMenu", L"xiaomiShare", 0, ini.c_str()) != 0;
}

bool IsXiaomiShareAvailable() {
    CLSID clsid{};
    return ResolveXiaomiShareClsid(clsid, nullptr);
}

bool InvokeXiaomiShareAsync(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;
    CLSID clsid{};
    if (!ResolveXiaomiShareClsid(clsid, nullptr)) return false;

    std::vector<std::wstring> cleanPaths;
    cleanPaths.reserve(paths.size());
    for (const auto& p : paths) {
        std::wstring n = NormalizeFsPath(p);
        if (!n.empty()) cleanPaths.push_back(std::move(n));
    }
    if (cleanPaths.empty()) return false;

    std::thread([clsid, cleanPaths = std::move(cleanPaths)]() {
        HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool needUninit = SUCCEEDED(hrInit);
        {
            std::vector<LPITEMIDLIST> pidls;
            pidls.reserve(cleanPaths.size());
            for (const auto& p : cleanPaths) {
                LPITEMIDLIST pidl = nullptr;
                if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
                    pidls.push_back(pidl);
                }
            }

            if (!pidls.empty()) {
                ComPtr<IShellItemArray> sia;
                HRESULT hrSia = SHCreateShellItemArrayFromIDLists(
                    static_cast<UINT>(pidls.size()),
                    const_cast<LPCITEMIDLIST*>(pidls.data()),
                    &sia);
                for (LPITEMIDLIST p : pidls) {
                    CoTaskMemFree(p);
                }
                pidls.clear();

                if (SUCCEEDED(hrSia) && sia) {
                    ComPtr<IExplorerCommand> expCmd;
                    if (SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
                                                   IID_PPV_ARGS(&expCmd))) && expCmd) {
                        EXPCMDSTATE state = ECS_ENABLED;
                        expCmd->GetState(sia.Get(), TRUE, &state);
                        PWSTR title = nullptr;
                        if (SUCCEEDED(expCmd->GetTitle(sia.Get(), &title)) && title) {
                            CoTaskMemFree(title);
                        }
                        expCmd->Invoke(sia.Get(), nullptr);
                    }
                }
            }
        }
        if (needUninit) CoUninitialize();
    }).detach();
    return true;
}

bool IsMicrosoftDefenderScanAvailable() {
    CLSID clsid{};
    return ResolveDefenderClsid(clsid, nullptr);
}

bool InvokeMicrosoftDefenderScanAsync(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;
    CLSID clsid{};
    if (!ResolveDefenderClsid(clsid, nullptr)) return false;

    std::vector<std::wstring> cleanPaths;
    cleanPaths.reserve(paths.size());
    for (const auto& p : paths) {
        std::wstring n = NormalizeFsPath(p);
        if (!n.empty()) cleanPaths.push_back(std::move(n));
    }
    if (cleanPaths.empty()) return false;

    std::thread([clsid, cleanPaths = std::move(cleanPaths)]() {
        RunDefenderExtension(clsid, cleanPaths, true, nullptr);
    }).detach();
    return true;
}

bool ResolveXiaomiShareClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut) {
    return ResolveXiaomiShareClsid(clsidOut, clsidStrOut);
}

bool ResolveDefenderClsidForTest(CLSID& clsidOut, std::wstring* clsidStrOut) {
    return ResolveDefenderClsid(clsidOut, clsidStrOut);
}

bool QueryDefenderMenuTextForTest(const std::wstring& path, std::wstring& outText) {
    CLSID clsid{};
    if (!ResolveDefenderClsid(clsid, nullptr)) return false;
    std::wstring n = NormalizeFsPath(path);
    if (n.empty()) return false;
    return RunDefenderExtension(clsid, {std::move(n)}, false, &outText);
}

UINT GetWallpaperChangedMessage() {
    static const UINT msg = RegisterWindowMessageW(L"MacIslandDock_WallpaperChanged");
    return msg;
}

bool IsWallpaperImageFile(const std::wstring& path) {
    if (path.empty()) return false;
    size_t dot = path.find_last_of(L'.');
    size_t sep = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) {
        return false;
    }
    static constexpr PCWSTR kExts[] = {
        L".jpg", L".jpeg", L".png", L".bmp", L".webp",
        L".gif", L".tif", L".tiff", L".jfif", L".heic",
        L".heif", L".avif", L".dib"
    };
    const wchar_t* ext = path.c_str() + dot;
    for (PCWSTR e : kExts) {
        if (_wcsicmp(ext, e) == 0) return true;
    }
    return false;
}

namespace {

bool TranscodeImageToWallpaperPng(const std::wstring& srcPath, std::wstring& outPngPath) {
    PWSTR localApp = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) || !localApp) {
        return false;
    }
    std::wstring dir = std::wstring(localApp) + L"\\MacIslandDock";
    CoTaskMemFree(localApp);
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring dstPath = dir + L"\\wallpaper.png";

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateDecoderFromFilename(srcPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec)) || !dec ||
        FAILED(dec->GetFrame(0, &frame)) || !frame ||
        FAILED(wic->CreateFormatConverter(&conv)) || !conv) {
        return false;
    }
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeMedianCut))) {
        return false;
    }

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        return false;
    }

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> encFrame;
    if (FAILED(wic->CreateStream(&stream)) || !stream ||
        FAILED(stream->InitializeFromFilename(dstPath.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || !enc ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&encFrame, nullptr)) || !encFrame ||
        FAILED(encFrame->Initialize(nullptr)) ||
        FAILED(encFrame->SetSize(w, h))) {
        return false;
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (FAILED(encFrame->SetPixelFormat(&fmt)) ||
        FAILED(encFrame->WriteSource(conv.Get(), nullptr)) ||
        FAILED(encFrame->Commit()) ||
        FAILED(enc->Commit())) {
        return false;
    }

    outPngPath = std::move(dstPath);
    return true;
}

bool NeedsWallpaperTranscode(const std::wstring& path) {
    return EndsWithCaseInsensitive(path, L".webp") ||
           EndsWithCaseInsensitive(path, L".heic") ||
           EndsWithCaseInsensitive(path, L".heif") ||
           EndsWithCaseInsensitive(path, L".avif");
}

}  // namespace

bool SetDesktopWallpaper(const std::wstring& imagePath) {
    if (imagePath.empty()) return false;
    WCHAR fullBuf[MAX_PATH * 4]{};
    DWORD n = GetFullPathNameW(imagePath.c_str(), ARRAYSIZE(fullBuf), fullBuf, nullptr);
    std::wstring absPath = (n > 0 && n < ARRAYSIZE(fullBuf)) ? std::wstring(fullBuf) : NormalizeFsPath(imagePath);

    DWORD attr = GetFileAttributesW(absPath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(hrInit);
    bool applied = false;
    {
        std::wstring applyPath = absPath;
        if (NeedsWallpaperTranscode(absPath)) {
            std::wstring pngPath;
            if (TranscodeImageToWallpaperPng(absPath, pngPath)) {
                applyPath = std::move(pngPath);
            }
        }

        if (SystemParametersInfoW(
                SPI_SETDESKWALLPAPER, 0, const_cast<LPWSTR>(applyPath.c_str()),
                SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE) {
            applied = true;
        } else if (applyPath == absPath) {
            std::wstring pngPath;
            if (TranscodeImageToWallpaperPng(absPath, pngPath) &&
                SystemParametersInfoW(
                    SPI_SETDESKWALLPAPER, 0, const_cast<LPWSTR>(pngPath.c_str()),
                    SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE) {
                applied = true;
            }
        }
    }
    if (needUninit) CoUninitialize();

    if (applied) {
        PostMessageW(HWND_BROADCAST, GetWallpaperChangedMessage(), 0, 0);
    }
    return applied;
}

bool SetDesktopWallpaperAsync(const std::wstring& imagePath) {
    if (imagePath.empty()) return false;
    DWORD attr = GetFileAttributesW(imagePath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    std::wstring copy = imagePath;
    std::thread([copy = std::move(copy)]() {
        SetDesktopWallpaper(copy);
    }).detach();
    return true;
}

bool IsTrimmableVideoFile(const std::wstring& path) {
    if (path.empty()) return false;
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        return false;
    }
    const std::wstring ext = path.substr(dot);
    static constexpr PCWSTR kExts[] = {L".mp4", L".m4v", L".mov", L".wmv", L".avi"};
    for (PCWSTR e : kExts) {
        if (_wcsicmp(ext.c_str(), e) == 0) return true;
    }
    return false;
}

bool LaunchVideoEditorForPath(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring snipExe;
    WCHAR mod[MAX_PATH * 2]{};
    const DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (n > 0 && n < ARRAYSIZE(mod)) {
        if (WCHAR* slash = wcsrchr(mod, L'\\')) {
            slash[1] = L'\0';
            std::wstring candidate = std::wstring(mod) + L"MacSnip.exe";
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                snipExe = std::move(candidate);
            }
        }
    }
    if (snipExe.empty()) {
        WCHAR pf[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"ProgramFiles", pf, ARRAYSIZE(pf)) > 0) {
            std::wstring candidate = std::wstring(pf) + L"\\MacIslandDock\\MacSnip.exe";
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                snipExe = std::move(candidate);
            }
        }
    }
    if (snipExe.empty()) return false;

    std::wstring cmdLine = L"\"" + snipExe + L"\" --trim \"" + path + L"\"";
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(snipExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                       0, nullptr, nullptr, &si, &pi)) {
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }

    const std::wstring args = L"--trim \"" + path + L"\"";
    HINSTANCE hi = ShellExecuteW(nullptr, L"open", snipExe.c_str(), args.c_str(),
                                 nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(hi) > 32;
}

}  // namespace shellact
