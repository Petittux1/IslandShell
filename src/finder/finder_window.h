#pragma once

#include "finder_archive.h"
#include "finder_convert.h"
#include "finder_default_fm.h"
#include "finder_fastops.h"
#include "finder_photos_view.h"
#include "finder_quicklook.h"
#include "finder_settings_view.h"
#include "finder_shell.h"
#include "finder_shell_window.h"
#include "finder_tags.h"
#include "finder_thumbs.h"
#include "../mac_gradient_theme.h"
#include "../mac_ui_theme.h"

#include <shellapi.h>

#include <d2d1.h>
#include <dwrite.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace finder {

enum class ViewMode {
    Details,
    Grid,
    Photos,
};

enum class ColSchema {
    None,
    Normal,
    ThisPc,
    RecycleBin,
    Archive,
    Search,
};

struct BreadcrumbSegment {
    std::wstring label;
    std::wstring targetPath;
    D2D1_RECT_F rect{};
};

struct FinderTab {
    std::wstring currentPath;
    std::wstring title;
    std::vector<std::wstring> history;
    int historyIndex = -1;
    std::wstring searchQuery;
    bool globalSearchMode = false;
    int sortColumn = 0;
    bool sortAscending = true;
    ViewMode viewMode = ViewMode::Details;
    bool showHidden = false;

    std::vector<FinderItem> items;
    std::vector<int> visibleIndices;
    D2D1_RECT_F tabRect{};
    D2D1_RECT_F closeRect{};
};

struct AsyncThumbUpdate {
    int paneIdx = 0;
    uint64_t gen = 0;
    int itemIndex = -1;
    int sysIconIndex = -1;
    HBITMAP tileBitmap = nullptr;
};

struct AsyncPreviewResult {
    uint64_t gen = 0;
    std::wstring fullPath;
    std::vector<uint8_t> bgraPixels;
    int pxW = 0;
    int pxH = 0;
    int origW = 0;
    int origH = 0;
};

struct AsyncDirResult {
    int paneIdx = 0;
    uint64_t gen = 0;
    std::wstring loadedPath;
    std::wstring selectName;
    bool resetScroll = true;
    bool updatedDrives = false;
    std::vector<DriveInfo> drives;
    std::vector<FinderItem> items;
};

struct AsyncFolderSizeResult {
    int paneIdx = 0;
    uint64_t dirGen = 0;
    std::wstring folderPath;
    uint64_t totalBytes = 0;
};

struct AsyncSearchResult {
    int paneIdx = 0;
    uint64_t searchGen = 0;
    std::wstring rootPath;
    std::wstring query;
    std::vector<FinderItem> items;
};

struct FinderPane {
    HWND list = nullptr;
    macui::OverlayScrollBar overlaySb;
    std::unique_ptr<PhotosViewControl> photosView;
    std::vector<FinderTab> tabs;
    int activeTab = 0;
    ColSchema colSchema = ColSchema::None;
    int lastSortCol = -1;
    bool lastSortAsc = true;
    bool loading = false;
    int cacheHintFrom = 0;
    int cacheHintTo = 64;
    std::atomic<uint64_t> dirGen{0};
    std::atomic<uint64_t> thumbGen{0};
    std::atomic<uint64_t> searchGen{0};
    DirWatcher watcher;
    std::wstring pendingExternalSelect;
    std::wstring dispTextBuf;  // scratch storage for LVN_GETDISPINFOW

    FinderTab* ActiveTab() {
        if (activeTab >= 0 && activeTab < static_cast<int>(tabs.size())) {
            return &tabs[activeTab];
        }
        return nullptr;
    }
    const FinderTab* ActiveTab() const {
        if (activeTab >= 0 && activeTab < static_cast<int>(tabs.size())) {
            return &tabs[activeTab];
        }
        return nullptr;
    }
};

class MacFinderWindow {
public:
    MacFinderWindow() = default;
    ~MacFinderWindow();

    MacFinderWindow(const MacFinderWindow&) = delete;
    MacFinderWindow& operator=(const MacFinderWindow&) = delete;

    bool Create(const std::wstring& initialPath, const std::wstring& initialSelectName = L"");
    HWND Hwnd() const { return m_hwnd; }
    bool HandleAccelerator(const MSG& msg);

private:
    enum class PreviewMode {
        Auto,
        ForcedOn,
        ForcedOff,
    };

    enum class ChromeHitKind {
        None,
        TrafficClose,
        TrafficMin,
        TrafficMax,
        Tab,
        TabClose,
        NewTab,
        NavBack,
        NavForward,
        NavUp,
        NavRefresh,
        BreadcrumbSegment,
        BreadcrumbArea,
        ViewDetails,
        ViewGrid,
        ViewPhotos,
        ThemePicker,
        ToggleHidden,
        ToggleDualPane,
        TogglePreview,
        SidebarPlace,
        SidebarCloud,
        SidebarDrive,
    };

    struct ChromeHit {
        ChromeHitKind kind = ChromeHitKind::None;
        int index = -1;
        bool operator==(const ChromeHit& o) const {
            return kind == o.kind && index == o.index;
        }
        bool operator!=(const ChromeHit& o) const { return !(*this == o); }
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK AddressEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ListWheelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                                  UINT_PTR uIdSubclass, DWORD_PTR dwRefData);

    LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void CreateChildControls();
    HWND CreatePaneListView(int paneIdx);
    void LayoutChildren();
    void EnsureD2D();
    void DiscardD2D();
    void RenderChrome(HDC targetDc = nullptr);

    void SetActivePane(int paneIdx, bool focusList = false);
    void ToggleDualPane();
    int PaneIndexForList(HWND hList) const;
    FinderPane& ActivePane() { return m_panes[m_activePane]; }
    const FinderPane& ActivePane() const { return m_panes[m_activePane]; }

    void AddTab(const std::wstring& path, bool switchTo = true, int paneIdx = -1,
                const std::wstring& selectName = L"");
    void CloseTab(int index);
    void SwitchToTab(int index, const std::wstring& initialSelectName = L"");
    void SyncShellWindowLocation();
    void RevealExternalItem(const std::wstring& fileName);
    void NavigateCurrent(const std::wstring& path, bool recordHistory = true,
                         const std::wstring& selectName = L"", int paneIdx = -1);
    void NavigateBack();
    void NavigateForward();
    void NavigateUp();
    void RefreshPane(int paneIdx, const std::wstring& preserveOrSelectName = L"",
                     bool refreshDrives = false, bool resetScroll = false);
    void RefreshCurrent(const std::wstring& preserveOrSelectName = L"", bool refreshDrives = false);
    void ApplyCompletedDirLoads();
    void ApplyCompletedFolderSizes();
    void ApplyCompletedSearches();

    void RebuildVisibleItems(int paneIdx = -1);
    void SetupListViewColumns(int paneIdx = -1, bool force = false);
    void AutoFitListColumns(int paneIdx = -1);
    void PopulateListView(int paneIdx = -1, const std::wstring& selectName = L"",
                          bool resetScroll = false, bool centerAndFocus = false);
    void ApplyViewMode(ViewMode mode);
    void AdjustZoom(int wheelDelta);
    void ResetZoom();
    bool SelectItemByName(int paneIdx, const std::wstring& name, bool centerAndFocus = false);

    // Search (local filter + USN whole-PC / recursive)
    void ExecuteSearchQuery(int paneIdx, const std::wstring& rawQuery);

    // Async icons, grid thumbnails & preview panel
    void ApplyDetailsZoom();
    int GetOrAddDetailsIconTile(int sysIconIdx);
    HIMAGELIST PickIconList(int tilePx, HIMAGELIST& fallback) const;
    void EnsureGridImageList();
    int GetOrAddGridIconTile(int sysIconIdx);
    void StartAsyncItemMediaWorker(int paneIdx = -1);
    void ApplyCompletedThumbs();
    bool IsPreviewPaneVisible() const;
    void UpdatePreviewForSelection(bool forceReload = false);
    void ApplyCompletedPreview();
    void ToggleQuickLook();
    void StepSelectionForQuickLook(int delta);
    void ApplyTheme(const macui::GradientTheme& theme);
    void OpenThemePicker();
    void EnsurePhotosView(int paneIdx);
    void EnsureSettingsView();
    void ToggleSettingsPage(bool open);

    void BeginAddressEdit();
    void CommitAddressEdit();
    void CancelAddressEdit();
    void FocusSearchBox();
    void RunAddressBarCommand(const std::wstring& cmdLine, const std::wstring& cwd);

    std::vector<FinderItem> GetSelectedItems(int paneIdx = -1) const;
    std::vector<std::wstring> GetSelectedPaths(int paneIdx = -1) const;
    void OpenSelection();
    void CopySelection(bool cut);
    void PasteIntoCurrent();
    void DeleteSelection(bool permanent);
    void RenameSelection();
    void BulkRenameSelection();
    void CalculateSelectedFolderSizes();
    void CreateFolderAndRename();
    void CreateTextFileAndSelect();
    void ShowSelectionProperties();
    void ShowContextMenuAt(int paneIdx, POINT screenPt);
    void ShowItemMenuAt(int paneIdx, const std::vector<FinderItem>& sel,
                        const std::wstring& currentDir, POINT screenPt);
    void ShowEmptyAreaMenuAt(int paneIdx, POINT screenPt);
    void ExtractArchiveSelection(const std::wstring& archivePath, const std::wstring& destDir);
    void HandleFileDrop(int paneIdx, HDROP hDrop, POINT clientPt, bool fromList);
    void CompressSelection(ArchiveFormat fmt);
    void ComputeGeometry(float winW, float winH);
    ChromeHit HitTestChrome(float dipX, float dipY) const;
    void UpdateCursorForHit(const ChromeHit& hit);

    FinderTab* ActiveTab();
    const FinderTab* ActiveTab() const;

    HWND m_hwnd = nullptr;
    HWND m_addressEdit = nullptr;
    HWND m_searchEdit = nullptr;
    HFONT m_editFont = nullptr;
    HFONT m_listFont = nullptr;
    HFONT m_headerFont = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HBRUSH m_canvasBrush = nullptr;
    WNDPROC m_origAddrProc = nullptr;
    WNDPROC m_origSearchProc = nullptr;

    FinderPane m_panes[2];
    bool m_dualPane = false;
    int m_activePane = 0;

    IImageList* m_sysSmallIcons = nullptr;
    IImageList* m_sysLargeIcons = nullptr;
    IImageList* m_sysJumboIcons = nullptr;
    HIMAGELIST m_detailsImageList = nullptr;
    int m_detailsIconPx = 0;
    int m_detailsZoomIdx = 0;
    std::unordered_map<int, int> m_detailsIconMap;
    HIMAGELIST m_gridImageList = nullptr;
    int m_gridTilePx = 0;
    int m_gridZoomIdx = 2;
    int m_wheelAccum = 0;
    std::unordered_map<int, int> m_gridPlaceholderMap;

    float m_dpiScale = 1.0f;
    bool m_active = true;
    bool m_addressEditing = false;
    bool m_suppressSearchChange = false;
    bool m_trackingMouse = false;
    bool m_inContextMenu = false;
    bool m_inDragOut = false;
    bool m_pendingDirRefresh = false;
    ChromeHit m_hoverHit{};
    float m_tlHoverAnim = 0.0f;
    float m_tlHoverTarget = 0.0f;

    std::vector<SidebarPlace> m_places;
    std::vector<SidebarPlace> m_cloudPlaces;
    std::vector<DriveInfo> m_drives;
    std::vector<D2D1_RECT_F> m_placeRects;
    std::vector<D2D1_RECT_F> m_cloudRects;
    std::vector<D2D1_RECT_F> m_driveRects;
    std::vector<BreadcrumbSegment> m_breadcrumbs;

    D2D1_RECT_F m_newTabRect{};
    D2D1_RECT_F m_navGroupRect{};
    D2D1_RECT_F m_backRect{};
    D2D1_RECT_F m_fwdRect{};
    D2D1_RECT_F m_upRect{};
    D2D1_RECT_F m_refreshRect{};
    D2D1_RECT_F m_pathBarRect{};
    D2D1_RECT_F m_viewDetailsRect{};
    D2D1_RECT_F m_viewGridRect{};
    D2D1_RECT_F m_viewPhotosRect{};
    D2D1_RECT_F m_themeBtnRect{};
    D2D1_RECT_F m_hiddenRect{};
    D2D1_RECT_F m_dualPaneBtnRect{};
    D2D1_RECT_F m_previewBtnRect{};
    D2D1_RECT_F m_searchRect{};

    // Right preview pane state
    PreviewMode m_previewMode = PreviewMode::Auto;
    std::wstring m_previewPath;
    FinderItem m_previewItemMeta{};
    std::vector<uint8_t> m_previewPixels;
    int m_previewPxW = 0;
    int m_previewPxH = 0;
    int m_previewOrigW = 0;
    int m_previewOrigH = 0;
    bool m_previewLoading = false;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_previewBitmap;

    // Undo / Redo manager
    UndoManager m_undoStack;

    // Quick Look popup (Space)
    std::unique_ptr<QuickLookWindow> m_quickLook;

    // Shared Zen/Arc-style gradient & custom accent theme
    macui::GradientTheme m_theme;
    bool m_settingsOpen = false;
    std::unique_ptr<FinderSettingsView> m_settingsView;

    // IShellWindows / IShellBrowser / IShellView bridge for SHOpenFolderAndSelectItems
    FinderShellWindowHost* m_shellWindowHost = nullptr;

    // Async background generation queues
    std::atomic<uint64_t> m_previewGen{0};
    std::atomic<uint64_t> m_folderSizeGen{0};
    std::mutex m_thumbMu;
    std::vector<AsyncThumbUpdate> m_pendingThumbs;
    std::mutex m_previewMu;
    AsyncPreviewResult m_pendingPreview;
    std::mutex m_dirMu;
    std::vector<AsyncDirResult> m_pendingDirs;
    std::mutex m_folderSizeMu;
    std::vector<AsyncFolderSizeResult> m_pendingFolderSizes;
    std::mutex m_searchMu;
    std::vector<AsyncSearchResult> m_pendingSearches;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    macui::MacGlassSurface m_glassSurface;
    macui::MacGlassSurface m_backdropCache;
    int m_bgCacheW = 0;
    int m_bgCacheH = 0;
    float m_bgCacheDpi = 0.0f;
    bool m_bgCacheValid = false;
    bool m_lastAcrylicEnabled = true;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwFactory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontUi12;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontUi12Semi;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontUi11;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph11;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fontGlyph14;
};

}  // namespace finder
