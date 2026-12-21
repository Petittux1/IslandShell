#include "finder_shell_window.h"

#include <oleauto.h>
#include <shlwapi.h>

#include <cstring>

namespace finder {
namespace {

std::wstring BaseNameOf(const std::wstring& path) {
    std::wstring clean = path;
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) {
        clean.pop_back();
    }
    size_t sep = clean.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return clean;
    return clean.substr(sep + 1);
}

bool IsRealDirForShellWindows(const std::wstring& path) {
    if (path.empty()) return false;
    if (path.rfind(L"finder://", 0) == 0 || path.rfind(L"archive://", 0) == 0) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool MakePidlVariant(const std::wstring& folderPath, VARIANT& outVar) {
    VariantInit(&outVar);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(folderPath.c_str());
    if (!pidl) return false;

    bool ok = false;
    UINT cb = ILGetSize(pidl);
    if (cb > 0) {
        SAFEARRAY* psa = SafeArrayCreateVector(VT_UI1, 0, cb);
        if (psa) {
            void* raw = nullptr;
            if (SUCCEEDED(SafeArrayAccessData(psa, &raw)) && raw) {
                std::memcpy(raw, pidl, cb);
                SafeArrayUnaccessData(psa);
                outVar.vt = VT_ARRAY | VT_UI1;
                outVar.parray = psa;
                ok = true;
            } else {
                SafeArrayDestroy(psa);
            }
        }
    }
    ILFree(pidl);
    return ok;
}

}  // namespace

// ============================================================================
// FinderShellViewStub
// ============================================================================

FinderShellViewStub::FinderShellViewStub(FinderShellWindowHost* host) : m_host(host) {}

void FinderShellViewStub::DetachHost() {
    m_host = nullptr;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_IOleWindow) ||
        IsEqualIID(riid, IID_IShellView)) {
        *ppv = static_cast<IShellView*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE FinderShellViewStub::AddRef() {
    return static_cast<ULONG>(m_ref.fetch_add(1, std::memory_order_relaxed) + 1);
}

ULONG STDMETHODCALLTYPE FinderShellViewStub::Release() {
    LONG count = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return static_cast<ULONG>(count);
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::GetWindow(HWND* phwnd) {
    if (!phwnd) return E_POINTER;
    *phwnd = m_host ? m_host->GetHwnd() : nullptr;
    return (*phwnd != nullptr) ? S_OK : E_FAIL;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::ContextSensitiveHelp(BOOL) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::TranslateAccelerator(MSG*) {
    return S_FALSE;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::EnableModeless(BOOL) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::UIActivate(UINT) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::Refresh() {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::CreateViewWindow(IShellView*, LPCFOLDERSETTINGS,
                                                                IShellBrowser*, RECT*, HWND*) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::DestroyViewWindow() {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::GetCurrentInfo(LPFOLDERSETTINGS pfs) {
    if (!pfs) return E_POINTER;
    pfs->ViewMode = FVM_DETAILS;
    pfs->fFlags = 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::AddPropertySheetPages(DWORD, LPFNSVADDPROPSHEETPAGE,
                                                                     LPARAM) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::SaveViewState() {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::SelectItem(PCUITEMID_CHILD pidlItem, SVSIF uFlags) {
    if (!m_host || !pidlItem) return S_OK;
    if ((uFlags & (SVSI_SELECT | SVSI_FOCUSED | SVSI_ENSUREVISIBLE)) == 0) return S_OK;

    std::wstring fileName;
    const std::wstring& folderPath = m_host->CurrentFolderPath();
    if (!folderPath.empty()) {
        PIDLIST_ABSOLUTE folderPidl = ILCreateFromPathW(folderPath.c_str());
        if (folderPidl) {
            IShellFolder* psf = nullptr;
            if (SUCCEEDED(SHBindToObject(nullptr, folderPidl, nullptr, IID_IShellFolder,
                                         reinterpret_cast<void**>(&psf))) &&
                psf) {
                STRRET strret{};
                if (SUCCEEDED(psf->GetDisplayNameOf(pidlItem, SHGDN_INFOLDER | SHGDN_FORPARSING,
                                                    &strret))) {
                    WCHAR buf[MAX_PATH * 2]{};
                    if (SUCCEEDED(StrRetToBufW(&strret, pidlItem, buf, ARRAYSIZE(buf))) && buf[0]) {
                        fileName = buf;
                    }
                }
                psf->Release();
            }
            ILFree(folderPidl);
        }
    }

    if (fileName.empty()) {
        WCHAR buf[MAX_PATH * 2]{};
        if (SHGetPathFromIDListW(reinterpret_cast<PCIDLIST_ABSOLUTE>(pidlItem), buf) && buf[0]) {
            fileName = buf;
        }
    }

    if (!fileName.empty()) {
        fileName = BaseNameOf(fileName);
        if (!fileName.empty()) {
            m_host->NotifySelectItem(fileName);
        }
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellViewStub::GetItemObject(UINT, REFIID, void** ppv) {
    if (ppv) *ppv = nullptr;
    return E_NOINTERFACE;
}

// ============================================================================
// FinderShellWindowHost
// ============================================================================

FinderShellWindowHost::FinderShellWindowHost() : m_view(new FinderShellViewStub(this)) {}

FinderShellWindowHost::~FinderShellWindowHost() {
    Detach();
    if (m_view) {
        m_view->DetachHost();
        m_view->Release();
        m_view = nullptr;
    }
}

bool FinderShellWindowHost::Attach(HWND hwnd, std::function<void(const std::wstring&)> onSelectFile) {
    if (!hwnd) return false;
    m_hwnd = hwnd;
    m_onSelectFile = std::move(onSelectFile);
    return true;
}

bool FinderShellWindowHost::RegisterWithLocation(const VARIANT& vLoc) {
    if (!m_hwnd) return false;

    if (!m_shellWindows) {
        HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                      IID_IShellWindows,
                                      reinterpret_cast<void**>(&m_shellWindows));
        if (FAILED(hr) || !m_shellWindows) {
            m_shellWindows = nullptr;
            return false;
        }
    }

    VARIANT vEmpty;
    VariantInit(&vEmpty);
    VARIANT vLocCopy = vLoc;
    DWORD tid = GetWindowThreadProcessId(m_hwnd, nullptr);
    LONG pending = 0;
    m_shellWindows->RegisterPending(static_cast<LONG>(tid), &vLocCopy, &vEmpty,
                                    SWC_BROWSER, &pending);

    LONG cookie = 0;
    HRESULT hr = m_shellWindows->Register(
        static_cast<IDispatch*>(static_cast<IWebBrowserApp*>(this)),
        static_cast<LONG>(reinterpret_cast<LONG_PTR>(m_hwnd)),
        SWC_BROWSER, &cookie);
    if (FAILED(hr)) {
        if (pending != 0) {
            m_shellWindows->Revoke(pending);
        }
        return false;
    }
    if (pending != 0 && pending != cookie) {
        m_shellWindows->Revoke(pending);
    }

    m_cookie = cookie;
    hr = m_shellWindows->OnNavigate(m_cookie, &vLocCopy);
    if (FAILED(hr)) {
        RevokeRegistration();
        return false;
    }
    return true;
}

void FinderShellWindowHost::RevokeRegistration() {
    if (m_shellWindows && m_cookie != 0) {
        m_shellWindows->Revoke(m_cookie);
        m_cookie = 0;
    }
    if (m_shellWindows) {
        m_shellWindows->Release();
        m_shellWindows = nullptr;
    }
}

void FinderShellWindowHost::NotifyNavigated(const std::wstring& folderPath) {
    m_currentFolderPath = folderPath;
    if (!m_hwnd) return;
    if (!IsRealDirForShellWindows(folderPath)) {
        RevokeRegistration();
        return;
    }

    VARIANT vLoc;
    if (!MakePidlVariant(folderPath, vLoc)) return;

    if (!m_shellWindows || m_cookie == 0) {
        RegisterWithLocation(vLoc);
    } else {
        HRESULT hr = m_shellWindows->OnNavigate(m_cookie, &vLoc);
        if (FAILED(hr)) {
            RevokeRegistration();
            RegisterWithLocation(vLoc);
        }
    }
    VariantClear(&vLoc);
}

void FinderShellWindowHost::Detach() {
    m_onSelectFile = nullptr;
    m_hwnd = nullptr;
    if (m_view) {
        m_view->DetachHost();
    }
    RevokeRegistration();
    CoDisconnectObject(static_cast<IUnknown*>(static_cast<IWebBrowserApp*>(this)), 0);
}

void FinderShellWindowHost::NotifySelectItem(const std::wstring& fileName) {
    if (m_onSelectFile) {
        auto cb = m_onSelectFile;
        cb(fileName);
    }
}

HRESULT FinderShellWindowHost::ReturnSelfDispatch(IDispatch** ppDisp) {
    if (!ppDisp) return E_POINTER;
    *ppDisp = static_cast<IDispatch*>(static_cast<IWebBrowserApp*>(this));
    AddRef();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_IDispatch) ||
        IsEqualIID(riid, IID_IWebBrowser) ||
        IsEqualIID(riid, IID_IWebBrowserApp)) {
        *ppv = static_cast<IWebBrowserApp*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IServiceProvider)) {
        *ppv = static_cast<IServiceProvider*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IOleWindow) || IsEqualIID(riid, IID_IShellBrowser)) {
        *ppv = static_cast<IShellBrowser*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE FinderShellWindowHost::AddRef() {
    return static_cast<ULONG>(m_ref.fetch_add(1, std::memory_order_relaxed) + 1);
}

ULONG STDMETHODCALLTYPE FinderShellWindowHost::Release() {
    LONG count = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return static_cast<ULONG>(count);
}

// IDispatch
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetTypeInfoCount(UINT* pctinfo) {
    if (!pctinfo) return E_POINTER;
    *pctinfo = 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetTypeInfo(UINT, LCID, ITypeInfo** ppTInfo) {
    if (ppTInfo) *ppTInfo = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID,
                                                               DISPID*) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*,
                                                        VARIANT*, EXCEPINFO*, UINT*) {
    return E_NOTIMPL;
}

// IWebBrowser
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GoBack() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GoForward() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GoHome() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GoSearch() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Navigate(BSTR, VARIANT*, VARIANT*, VARIANT*,
                                                          VARIANT*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Refresh() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Refresh2(VARIANT*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Stop() { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Application(IDispatch** ppDisp) {
    return ReturnSelfDispatch(ppDisp);
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Parent(IDispatch** ppDisp) {
    return ReturnSelfDispatch(ppDisp);
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Container(IDispatch** ppDisp) {
    return ReturnSelfDispatch(ppDisp);
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Document(IDispatch** ppDisp) {
    return ReturnSelfDispatch(ppDisp);
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_TopLevelContainer(VARIANT_BOOL* pBool) {
    if (!pBool) return E_POINTER;
    *pBool = VARIANT_TRUE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Type(BSTR* Type) {
    if (Type) *Type = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Left(LONG* pl) {
    if (!pl) return E_POINTER;
    RECT r{};
    if (!m_hwnd || !GetWindowRect(m_hwnd, &r)) return E_FAIL;
    *pl = r.left;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_Left(LONG) { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Top(LONG* pl) {
    if (!pl) return E_POINTER;
    RECT r{};
    if (!m_hwnd || !GetWindowRect(m_hwnd, &r)) return E_FAIL;
    *pl = r.top;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_Top(LONG) { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Width(LONG* pl) {
    if (!pl) return E_POINTER;
    RECT r{};
    if (!m_hwnd || !GetWindowRect(m_hwnd, &r)) return E_FAIL;
    *pl = r.right - r.left;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_Width(LONG) { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Height(LONG* pl) {
    if (!pl) return E_POINTER;
    RECT r{};
    if (!m_hwnd || !GetWindowRect(m_hwnd, &r)) return E_FAIL;
    *pl = r.bottom - r.top;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_Height(LONG) { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_LocationName(BSTR* LocationName) {
    if (!LocationName) return E_POINTER;
    std::wstring name = BaseNameOf(m_currentFolderPath);
    *LocationName = SysAllocString(name.c_str());
    return *LocationName ? S_OK : E_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_LocationURL(BSTR* LocationURL) {
    if (!LocationURL) return E_POINTER;
    *LocationURL = nullptr;
    if (!IsRealDirForShellWindows(m_currentFolderPath)) return E_FAIL;

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(m_currentFolderPath.c_str());
    if (!pidl) return E_FAIL;

    PWSTR url = nullptr;
    HRESULT hr = SHGetNameFromIDList(pidl, SIGDN_URL, &url);
    ILFree(pidl);
    if (SUCCEEDED(hr) && url) {
        *LocationURL = SysAllocString(url);
        CoTaskMemFree(url);
        return *LocationURL ? S_OK : E_OUTOFMEMORY;
    }
    return FAILED(hr) ? hr : E_FAIL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Busy(VARIANT_BOOL* pBool) {
    if (!pBool) return E_POINTER;
    *pBool = VARIANT_FALSE;
    return S_OK;
}

// IWebBrowserApp
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::Quit() { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::ClientToWindow(int*, int*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::PutProperty(BSTR, VARIANT) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetProperty(BSTR, VARIANT*) { return E_NOTIMPL; }

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Name(BSTR* Name) {
    if (!Name) return E_POINTER;
    *Name = SysAllocString(L"MacFinder");
    return *Name ? S_OK : E_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_HWND(SHANDLE_PTR* pHWND) {
    if (!pHWND) return E_POINTER;
    if (!m_hwnd) {
        *pHWND = 0;
        return E_FAIL;
    }
    *pHWND = reinterpret_cast<SHANDLE_PTR>(m_hwnd);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_FullName(BSTR* FullName) {
    if (FullName) *FullName = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Path(BSTR* Path) {
    if (Path) *Path = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_Visible(VARIANT_BOOL* pBool) {
    if (!pBool) return E_POINTER;
    *pBool = (m_hwnd && IsWindowVisible(m_hwnd)) ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_Visible(VARIANT_BOOL) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_StatusBar(VARIANT_BOOL*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_StatusBar(VARIANT_BOOL) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_StatusText(BSTR* s) {
    if (s) *s = nullptr;
    return E_NOTIMPL;
}
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_StatusText(BSTR) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_ToolBar(int*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_ToolBar(int) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_MenuBar(VARIANT_BOOL*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_MenuBar(VARIANT_BOOL) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::get_FullScreen(VARIANT_BOOL*) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::put_FullScreen(VARIANT_BOOL) { return E_NOTIMPL; }

// IServiceProvider
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::QueryService(REFGUID, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (m_view && SUCCEEDED(m_view->QueryInterface(riid, ppv))) {
        return S_OK;
    }
    return QueryInterface(riid, ppv);
}

// IOleWindow
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetWindow(HWND* phwnd) {
    if (!phwnd) return E_POINTER;
    *phwnd = m_hwnd;
    return m_hwnd ? S_OK : E_FAIL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::ContextSensitiveHelp(BOOL) {
    return E_NOTIMPL;
}

// IShellBrowser
HRESULT STDMETHODCALLTYPE FinderShellWindowHost::InsertMenusSB(HMENU, LPOLEMENUGROUPWIDTHS) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::SetMenuSB(HMENU, HOLEMENU, HWND) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::RemoveMenusSB(HMENU) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::SetStatusTextSB(LPCWSTR) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::EnableModelessSB(BOOL) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::TranslateAcceleratorSB(MSG*, WORD) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::BrowseObject(PCUIDLIST_RELATIVE, UINT) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetViewStateStream(DWORD, IStream** ppStrm) {
    if (ppStrm) *ppStrm = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::GetControlWindow(UINT, HWND* phwnd) {
    if (phwnd) *phwnd = nullptr;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::SendControlMsg(UINT, UINT, WPARAM, LPARAM,
                                                                LRESULT*) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::QueryActiveShellView(IShellView** ppshv) {
    if (!ppshv) return E_POINTER;
    *ppshv = nullptr;
    if (!m_view) return E_FAIL;
    return m_view->QueryInterface(IID_IShellView, reinterpret_cast<void**>(ppshv));
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::OnViewWindowActive(IShellView*) {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE FinderShellWindowHost::SetToolbarItems(LPTBBUTTONSB, UINT, UINT) {
    return E_NOTIMPL;
}

}  // namespace finder
