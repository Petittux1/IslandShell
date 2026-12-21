#pragma once

#include <windows.h>
#include <exdisp.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <atomic>
#include <functional>
#include <string>

namespace finder {

class FinderShellWindowHost;

class FinderShellViewStub final : public IShellView {
public:
    explicit FinderShellViewStub(FinderShellWindowHost* host);

    void DetachHost();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IOleWindow
    HRESULT STDMETHODCALLTYPE GetWindow(HWND* phwnd) override;
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL fEnterMode) override;

    // IShellView
    HRESULT STDMETHODCALLTYPE TranslateAccelerator(MSG* pmsg) override;
    HRESULT STDMETHODCALLTYPE EnableModeless(BOOL fEnable) override;
    HRESULT STDMETHODCALLTYPE UIActivate(UINT uState) override;
    HRESULT STDMETHODCALLTYPE Refresh() override;
    HRESULT STDMETHODCALLTYPE CreateViewWindow(IShellView* psvPrevious, LPCFOLDERSETTINGS pfs,
                                               IShellBrowser* psb, RECT* prcView,
                                               HWND* phWnd) override;
    HRESULT STDMETHODCALLTYPE DestroyViewWindow() override;
    HRESULT STDMETHODCALLTYPE GetCurrentInfo(LPFOLDERSETTINGS pfs) override;
    HRESULT STDMETHODCALLTYPE AddPropertySheetPages(DWORD dwReserved, LPFNSVADDPROPSHEETPAGE pfn,
                                                    LPARAM lparam) override;
    HRESULT STDMETHODCALLTYPE SaveViewState() override;
    HRESULT STDMETHODCALLTYPE SelectItem(PCUITEMID_CHILD pidlItem, SVSIF uFlags) override;
    HRESULT STDMETHODCALLTYPE GetItemObject(UINT uItem, REFIID riid, void** ppv) override;

private:
    ~FinderShellViewStub() = default;

    std::atomic<LONG> m_ref{1};
    FinderShellWindowHost* m_host = nullptr;
};

class FinderShellWindowHost final : public IWebBrowserApp,
                                    public IServiceProvider,
                                    public IShellBrowser {
public:
    FinderShellWindowHost();

    bool Attach(HWND hwnd, std::function<void(const std::wstring&)> onSelectFile);
    void NotifyNavigated(const std::wstring& folderPath);
    void Detach();

    HWND GetHwnd() const { return m_hwnd; }
    const std::wstring& CurrentFolderPath() const { return m_currentFolderPath; }
    void NotifySelectItem(const std::wstring& fileName);

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDispatch
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* pctinfo) override;
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT iTInfo, LCID lcid, ITypeInfo** ppTInfo) override;
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID riid, LPOLESTR* rgszNames, UINT cNames,
                                            LCID lcid, DISPID* rgDispId) override;
    HRESULT STDMETHODCALLTYPE Invoke(DISPID dispIdMember, REFIID riid, LCID lcid, WORD wFlags,
                                     DISPPARAMS* pDispParams, VARIANT* pVarResult,
                                     EXCEPINFO* pExcepInfo, UINT* puArgErr) override;

    // IWebBrowser
    HRESULT STDMETHODCALLTYPE GoBack() override;
    HRESULT STDMETHODCALLTYPE GoForward() override;
    HRESULT STDMETHODCALLTYPE GoHome() override;
    HRESULT STDMETHODCALLTYPE GoSearch() override;
    HRESULT STDMETHODCALLTYPE Navigate(BSTR URL, VARIANT* Flags, VARIANT* TargetFrameName,
                                       VARIANT* PostData, VARIANT* Headers) override;
    HRESULT STDMETHODCALLTYPE Refresh() override;
    HRESULT STDMETHODCALLTYPE Refresh2(VARIANT* Level) override;
    HRESULT STDMETHODCALLTYPE Stop() override;
    HRESULT STDMETHODCALLTYPE get_Application(IDispatch** ppDisp) override;
    HRESULT STDMETHODCALLTYPE get_Parent(IDispatch** ppDisp) override;
    HRESULT STDMETHODCALLTYPE get_Container(IDispatch** ppDisp) override;
    HRESULT STDMETHODCALLTYPE get_Document(IDispatch** ppDisp) override;
    HRESULT STDMETHODCALLTYPE get_TopLevelContainer(VARIANT_BOOL* pBool) override;
    HRESULT STDMETHODCALLTYPE get_Type(BSTR* Type) override;
    HRESULT STDMETHODCALLTYPE get_Left(LONG* pl) override;
    HRESULT STDMETHODCALLTYPE put_Left(LONG Left) override;
    HRESULT STDMETHODCALLTYPE get_Top(LONG* pl) override;
    HRESULT STDMETHODCALLTYPE put_Top(LONG Top) override;
    HRESULT STDMETHODCALLTYPE get_Width(LONG* pl) override;
    HRESULT STDMETHODCALLTYPE put_Width(LONG Width) override;
    HRESULT STDMETHODCALLTYPE get_Height(LONG* pl) override;
    HRESULT STDMETHODCALLTYPE put_Height(LONG Height) override;
    HRESULT STDMETHODCALLTYPE get_LocationName(BSTR* LocationName) override;
    HRESULT STDMETHODCALLTYPE get_LocationURL(BSTR* LocationURL) override;
    HRESULT STDMETHODCALLTYPE get_Busy(VARIANT_BOOL* pBool) override;

    // IWebBrowserApp
    HRESULT STDMETHODCALLTYPE Quit() override;
    HRESULT STDMETHODCALLTYPE ClientToWindow(int* pcx, int* pcy) override;
    HRESULT STDMETHODCALLTYPE PutProperty(BSTR Property, VARIANT vtValue) override;
    HRESULT STDMETHODCALLTYPE GetProperty(BSTR Property, VARIANT* pvtValue) override;
    HRESULT STDMETHODCALLTYPE get_Name(BSTR* Name) override;
    HRESULT STDMETHODCALLTYPE get_HWND(SHANDLE_PTR* pHWND) override;
    HRESULT STDMETHODCALLTYPE get_FullName(BSTR* FullName) override;
    HRESULT STDMETHODCALLTYPE get_Path(BSTR* Path) override;
    HRESULT STDMETHODCALLTYPE get_Visible(VARIANT_BOOL* pBool) override;
    HRESULT STDMETHODCALLTYPE put_Visible(VARIANT_BOOL Value) override;
    HRESULT STDMETHODCALLTYPE get_StatusBar(VARIANT_BOOL* pBool) override;
    HRESULT STDMETHODCALLTYPE put_StatusBar(VARIANT_BOOL Value) override;
    HRESULT STDMETHODCALLTYPE get_StatusText(BSTR* StatusText) override;
    HRESULT STDMETHODCALLTYPE put_StatusText(BSTR StatusText) override;
    HRESULT STDMETHODCALLTYPE get_ToolBar(int* Value) override;
    HRESULT STDMETHODCALLTYPE put_ToolBar(int Value) override;
    HRESULT STDMETHODCALLTYPE get_MenuBar(VARIANT_BOOL* Value) override;
    HRESULT STDMETHODCALLTYPE put_MenuBar(VARIANT_BOOL Value) override;
    HRESULT STDMETHODCALLTYPE get_FullScreen(VARIANT_BOOL* pbFullScreen) override;
    HRESULT STDMETHODCALLTYPE put_FullScreen(VARIANT_BOOL bFullScreen) override;

    // IServiceProvider
    HRESULT STDMETHODCALLTYPE QueryService(REFGUID guidService, REFIID riid, void** ppv) override;

    // IOleWindow
    HRESULT STDMETHODCALLTYPE GetWindow(HWND* phwnd) override;
    HRESULT STDMETHODCALLTYPE ContextSensitiveHelp(BOOL fEnterMode) override;

    // IShellBrowser
    HRESULT STDMETHODCALLTYPE InsertMenusSB(HMENU hmenuShared,
                                            LPOLEMENUGROUPWIDTHS lpMenuWidths) override;
    HRESULT STDMETHODCALLTYPE SetMenuSB(HMENU hmenuShared, HOLEMENU holemenuRes,
                                        HWND hwndActiveObject) override;
    HRESULT STDMETHODCALLTYPE RemoveMenusSB(HMENU hmenuShared) override;
    HRESULT STDMETHODCALLTYPE SetStatusTextSB(LPCWSTR pszStatusText) override;
    HRESULT STDMETHODCALLTYPE EnableModelessSB(BOOL fEnable) override;
    HRESULT STDMETHODCALLTYPE TranslateAcceleratorSB(MSG* pmsg, WORD wID) override;
    HRESULT STDMETHODCALLTYPE BrowseObject(PCUIDLIST_RELATIVE pidl, UINT wFlags) override;
    HRESULT STDMETHODCALLTYPE GetViewStateStream(DWORD grfMode, IStream** ppStrm) override;
    HRESULT STDMETHODCALLTYPE GetControlWindow(UINT id, HWND* phwnd) override;
    HRESULT STDMETHODCALLTYPE SendControlMsg(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam,
                                             LRESULT* pret) override;
    HRESULT STDMETHODCALLTYPE QueryActiveShellView(IShellView** ppshv) override;
    HRESULT STDMETHODCALLTYPE OnViewWindowActive(IShellView* pshv) override;
    HRESULT STDMETHODCALLTYPE SetToolbarItems(LPTBBUTTONSB lpButtons, UINT nButtons,
                                              UINT uFlags) override;

private:
    ~FinderShellWindowHost();

    bool RegisterWithLocation(const VARIANT& vLoc);
    void RevokeRegistration();
    HRESULT ReturnSelfDispatch(IDispatch** ppDisp);

    std::atomic<LONG> m_ref{1};
    HWND m_hwnd = nullptr;
    LONG m_cookie = 0;
    std::wstring m_currentFolderPath;
    std::function<void(const std::wstring&)> m_onSelectFile;
    IShellWindows* m_shellWindows = nullptr;
    FinderShellViewStub* m_view = nullptr;
};

}  // namespace finder
