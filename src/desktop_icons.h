#pragma once

#include "desktop_icon_layout.h"

#include <windows.h>
#include <commctrl.h>
#include <atomic>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

constexpr UINT WM_APP_DESKTOP_REFRESH = WM_APP + 225;

struct IDataObject;
class DesktopDropTarget;

struct DesktopItem {
    std::wstring displayName;
    std::wstring fileName;
    std::wstring fullPath;
    std::wstring hiddenExt;
    bool isFolder = false;
    bool isRecycleBin = false;
};

class DesktopIcons {
    friend class DesktopDropTarget;
   public:
    DesktopIcons() = default;
    ~DesktopIcons();

    DesktopIcons(const DesktopIcons&) = delete;
    DesktopIcons& operator=(const DesktopIcons&) = delete;

    bool Attach(HWND parentWallpaperWnd, float dpiScale);
    void Detach();
    void Resize();
    void Refresh();
    void FocusList();

    bool HandleParentMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* outResult);

   private:
    static constexpr UINT_PTR kRefreshDebounceTimerId = 0x5101;
    static constexpr UINT_PTR kSavePositionsTimerId = 0x5102;

    void CreateFontAndImageList();
    void DestroyFontAndImageList();
    void ComputeWorkMargins(int* left, int* top, int* right, int* bottom) const;
    void ApplyDesktopLimitSetting();
    int RowStepPx() const;
    std::pair<int, int> PixelToCell(POINT pt, int maxCols, int maxRows) const;
    POINT CellToPixel(int col, int row) const;
    int Dpi() const;
    void PlaceItemsOnGrid();
    void LoadSavedPositions();
    void SavePositions() const;
    std::wstring PositionsFilePath() const;
    int ExtractIconIndex(const DesktopItem& item);

    void OpenSelectedItems();
    void OpenItem(const DesktopItem& item);
    void OpenItemAsAdmin(const DesktopItem& item);
    void OpenItemLocation(const DesktopItem& item);
    void OpenItemProperties(const DesktopItem& item);
    void DeleteSelectedItems(bool permanent);
    void BeginRenameSelected();
    void CopySelectedToClipboard(bool cut);
    void PasteFromClipboard();
    void PasteShortcutsFromClipboard();
    bool ClipboardHasFiles() const;
    void CopyPathToClipboard(const std::vector<int>& indices);
    void ShowItemContextMenu(const std::vector<int>& indices, POINT screenPt);
    void ShowRecycleBinMenu(POINT screenPt);
    void ShowBackgroundMenu(POINT screenPt);
    void CreateNewFolder();
    void CreateNewTextFile();
    void ToggleIconsVisible();
    void ToggleSnapToGrid();
    void ResetIconLayout();

    void BeginDrag(int leadIndex, POINT startListClientPt);
    void UpdateDrag();
    void FinishDrag(bool cancel);
    void StartOleOrLocalDrag(int leadIndex, POINT startListClientPt);
    void ApplyInternalDrop(POINT dropListClientPt);
    bool HandleExternalDrop(IDataObject* dataObj, POINT dropScreenPt, DWORD effect);
    void SetDropHighlight(int index);

    void StartWatcher();
    void StopWatcher();

    HWND m_parent = nullptr;
    HWND m_list = nullptr;
    HIMAGELIST m_imageList = nullptr;
    HFONT m_font = nullptr;
    float m_dpiScale = 1.0f;
    int m_iconPx = 44;
    int m_cellW = 88;
    int m_cellH = 92;
    bool m_iconsHidden = false;
    bool m_snapToGrid = false;
    bool m_removeBottomLimit = false;
    int m_iconSpacing = 0;

    std::vector<DesktopItem> m_items;
    std::unordered_map<std::wstring, desktoplayout::SavedPos> m_savedPos;
    std::wstring m_userDesktop;
    std::wstring m_publicDesktop;

    bool m_dragging = false;
    bool m_oleDragActive = false;
    bool m_internalDropHandled = false;
    bool m_contextMenuOpen = false;
    ULONGLONG m_lastRClickTick = 0;
    HIMAGELIST m_dragImage = nullptr;
    POINT m_dragStartClient{};
    int m_dropHighlightIdx = -1;
    std::vector<int> m_dragIndices;
    DesktopDropTarget* m_dropTarget = nullptr;
    bool m_dropTargetRegistered = false;
    DesktopDropTarget* m_parentDropTarget = nullptr;
    bool m_parentDropTargetRegistered = false;

    std::atomic<bool> m_watchStop{false};
    HANDLE m_watchStopEvent = nullptr;
    std::thread m_watchThread;
};
