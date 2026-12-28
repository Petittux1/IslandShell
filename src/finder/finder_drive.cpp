#include "finder_drive.h"
#include "../mac_i18n.h"
#include "../mac_ui_theme.h"

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#ifndef SHFMT_ID_DEFAULT
#define SHFMT_ID_DEFAULT 0xFFFF
#endif
#ifndef SHFMT_ERROR
#define SHFMT_ERROR 0xFFFFFFFFUL
#endif
#ifndef SHFMT_CANCEL
#define SHFMT_CANCEL 0xFFFFFFFEUL
#endif
#ifndef SHFMT_NOFORMAT
#define SHFMT_NOFORMAT 0xFFFFFFFDUL
#endif
#ifndef CM_DEVCAP_REMOVABLE
#define CM_DEVCAP_REMOVABLE 0x00000004
#endif
#ifndef CM_DRP_CAPABILITIES
#define CM_DRP_CAPABILITIES 0x00000010
#endif

namespace finder {
namespace {

using Microsoft::WRL::ComPtr;

// Explicit GUID avoids MinGW INITGUID / duplicate-symbol link issues.
constexpr GUID kGuidDevInterfaceDisk = {
    0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};

constexpr int kIdDriveEdit = 2101;
constexpr int kIdDriveOk = 2102;
constexpr int kIdDriveCancel = 2103;

struct ScopedHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) : h(handle) {}
    ~ScopedHandle() {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) CloseHandle(h);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    bool Valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
};

struct ScopedComApt {
    HRESULT hr = E_FAIL;
    explicit ScopedComApt(DWORD flags = COINIT_APARTMENTTHREADED) {
        hr = CoInitializeEx(nullptr, flags);
    }
    ~ScopedComApt() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::wstring QuoteCliArg(const std::wstring& arg) {
    std::wstring out = L"\"";
    size_t bs = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            bs++;
            continue;
        }
        if (c == L'\"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'\"');
            bs = 0;
            continue;
        }
        if (bs > 0) {
            out.append(bs, L'\\');
            bs = 0;
        }
        out.push_back(c);
    }
    if (bs > 0) out.append(bs * 2, L'\\');
    out.push_back(L'\"');
    return out;
}

std::wstring TrimWhitespace(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    return s;
}

std::wstring FormatWin32Error(DWORD err) {
    if (err == 0) return L"";
    LPWSTR buf = nullptr;
    DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring msg;
    if (n > 0 && buf) {
        msg.assign(buf, n);
        LocalFree(buf);
        msg = TrimWhitespace(std::move(msg));
    }
    return msg;
}

bool IsCurrentProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

bool IsSystemDriveLetter(WCHAR letter) {
    WCHAR up = static_cast<WCHAR>(std::towupper(letter));
    WCHAR winDir[MAX_PATH]{};
    if (GetSystemWindowsDirectoryW(winDir, ARRAYSIZE(winDir)) >= 2 && winDir[1] == L':') {
        if (static_cast<WCHAR>(std::towupper(winDir[0])) == up) return true;
    }
    WCHAR sysDrv[16]{};
    if (GetEnvironmentVariableW(L"SystemDrive", sysDrv, ARRAYSIZE(sysDrv)) >= 1 &&
        std::iswalpha(sysDrv[0])) {
        if (static_cast<WCHAR>(std::towupper(sysDrv[0])) == up) return true;
    }
    return false;
}

bool RunElevatedSelfHelper(const std::wstring& params, DWORD& outExitCode, DWORD& outShellErr) {
    outExitCode = 1;
    outShellErr = 0;
    WCHAR selfPath[MAX_PATH * 2]{};
    if (GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath)) == 0) {
        outShellErr = GetLastError();
        return false;
    }
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = selfPath;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        outShellErr = GetLastError();
        return false;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, INFINITE);
        GetExitCodeProcess(sei.hProcess, &outExitCode);
        CloseHandle(sei.hProcess);
        return true;
    }
    outExitCode = 0;
    return true;
}

bool QueryDeviceIsUsbOrExternal(WCHAR letter) {
    WCHAR devPath[16]{};
    swprintf_s(devPath, L"\\\\.\\%c:", letter);
    ScopedHandle hDev(CreateFileW(devPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, 0, nullptr));
    if (!hDev.Valid()) return false;

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    BYTE buf[1024]{};
    DWORD returned = 0;
    if (DeviceIoControl(hDev.h, IOCTL_STORAGE_QUERY_PROPERTY,
                        &query, sizeof(query), buf, sizeof(buf), &returned, nullptr) &&
        returned >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
        const auto* desc = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buf);
        if (desc->RemovableMedia) return true;
        switch (desc->BusType) {
            case BusTypeUsb:
            case BusType1394:
            case BusTypeSd:
            case BusTypeMmc:
            case BusTypeFileBackedVirtual:
                return true;
            default:
                break;
        }
    }

    STORAGE_HOTPLUG_INFO hp{};
    returned = 0;
    if (DeviceIoControl(hDev.h, IOCTL_STORAGE_GET_HOTPLUG_INFO,
                        nullptr, 0, &hp, sizeof(hp), &returned, nullptr) &&
        returned >= sizeof(hp)) {
        if (hp.DeviceHotplug || hp.MediaRemovable) return true;
    }
    return false;
}

bool TryIoctlEjectVolume(WCHAR letter, bool isOptical, int lockRetries) {
    WCHAR devPath[16]{};
    swprintf_s(devPath, L"\\\\.\\%c:", letter);
    DWORD access = GENERIC_READ | GENERIC_WRITE;
    ScopedHandle hVol(CreateFileW(devPath, access, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, 0, nullptr));
    if (!hVol.Valid() && isOptical) {
        hVol.h = CreateFileW(devPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (!hVol.Valid()) return false;

    DWORD bytes = 0;
    FlushFileBuffers(hVol.h);
    bool locked = false;
    for (int i = 0; i < lockRetries; i++) {
        if (DeviceIoControl(hVol.h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &bytes, nullptr)) {
            locked = true;
            break;
        }
        Sleep(100);
    }
    bool dismounted = false;
    if (locked) {
        dismounted = DeviceIoControl(hVol.h, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &bytes, nullptr) != FALSE;
    }

    PREVENT_MEDIA_REMOVAL pmr{};
    pmr.PreventMediaRemoval = FALSE;
    DeviceIoControl(hVol.h, IOCTL_STORAGE_MEDIA_REMOVAL, &pmr, sizeof(pmr),
                    nullptr, 0, &bytes, nullptr);

    BOOL ok = DeviceIoControl(hVol.h, IOCTL_STORAGE_EJECT_MEDIA,
                              nullptr, 0, nullptr, 0, &bytes, nullptr);
    if (ok) return true;
    if (dismounted && !isOptical) {
        WCHAR rootPath[4] = {letter, L':', L'\\', L'\0'};
        if (GetVolumeInformationW(rootPath, nullptr, 0, nullptr, nullptr, nullptr, nullptr, 0) == FALSE) {
            return true;
        }
    }
    return false;
}

bool TryShellEjectVerb(const std::wstring& root) {
    ScopedComApt com(COINIT_APARTMENTTHREADED);
    PIDLIST_ABSOLUTE fullPidl = nullptr;
    if (FAILED(SHParseDisplayName(root.c_str(), nullptr, &fullPidl, 0, nullptr)) || !fullPidl) {
        return false;
    }

    ComPtr<IShellFolder> parent;
    PCUITEMID_CHILD child = nullptr;
    HRESULT hr = SHBindToParent(fullPidl, IID_PPV_ARGS(&parent), &child);
    bool invoked = false;
    if (SUCCEEDED(hr) && parent && child) {
        ComPtr<IContextMenu> cm;
        hr = parent->GetUIObjectOf(nullptr, 1, &child, IID_IContextMenu, nullptr,
                                   reinterpret_cast<void**>(cm.GetAddressOf()));
        if (SUCCEEDED(hr) && cm) {
            HMENU hMenu = CreatePopupMenu();
            if (hMenu) {
                if (SUCCEEDED(cm->QueryContextMenu(hMenu, 0, 1, 0x7FFF, CMF_NORMAL))) {
                    CMINVOKECOMMANDINFOEX ici{};
                    ici.cbSize = sizeof(ici);
                    ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_FLAG_NO_UI;
                    ici.lpVerb = "eject";
                    ici.lpVerbW = L"eject";
                    ici.nShow = SW_SHOWNORMAL;
                    invoked = SUCCEEDED(cm->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici)));
                }
                DestroyMenu(hMenu);
            }
        }
    }
    CoTaskMemFree(fullPidl);
    return invoked;
}

bool TryPnpEjectDisk(WCHAR letter, bool& outVetoed, std::wstring& outVetoName) {
    outVetoed = false;
    outVetoName.clear();

    STORAGE_DEVICE_NUMBER volDevNum{};
    {
        WCHAR volPath[16]{};
        swprintf_s(volPath, L"\\\\.\\%c:", letter);
        ScopedHandle hVol(CreateFileW(volPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, 0, nullptr));
        if (!hVol.Valid()) return false;

        DWORD bytes = 0;
        if (!DeviceIoControl(hVol.h, IOCTL_STORAGE_GET_DEVICE_NUMBER,
                             nullptr, 0, &volDevNum, sizeof(volDevNum), &bytes, nullptr)) {
            return false;
        }
    }  // Close hVol BEFORE SetupDi / CM_Request_Device_EjectW so we never self-veto!

    HDEVINFO devInfo = SetupDiGetClassDevsW(&kGuidDevInterfaceDisk, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return false;

    DEVINST matchedDevInst = 0;
    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kGuidDevInterfaceDisk, idx, &ifData); idx++) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &needed, nullptr);
        if (needed == 0) continue;
        std::vector<BYTE> detailBuf(needed);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, needed, nullptr, &devData)) {
            continue;
        }
        ScopedHandle hDisk(CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, OPEN_EXISTING, 0, nullptr));
        if (!hDisk.Valid()) continue;
        STORAGE_DEVICE_NUMBER diskDevNum{};
        DWORD diskBytes = 0;
        if (DeviceIoControl(hDisk.h, IOCTL_STORAGE_GET_DEVICE_NUMBER,
                            nullptr, 0, &diskDevNum, sizeof(diskDevNum), &diskBytes, nullptr)) {
            if (diskDevNum.DeviceType == volDevNum.DeviceType &&
                diskDevNum.DeviceNumber == volDevNum.DeviceNumber) {
                matchedDevInst = devData.DevInst;
                break;
            }
        }
    }
    SetupDiDestroyDeviceInfoList(devInfo);
    if (matchedDevInst == 0) return false;

    // Walk up up to 4 hops to locate the removable USB/parent devnode.
    DEVINST target = 0;
    DEVINST cur = matchedDevInst;
    bool foundRemovable = false;
    for (int hop = 0; hop < 4; hop++) {
        DWORD caps = 0;
        ULONG capSz = sizeof(caps);
        if (CM_Get_DevNode_Registry_PropertyW(cur, CM_DRP_CAPABILITIES, nullptr,
                                              &caps, &capSz, 0) == CR_SUCCESS &&
            (caps & CM_DEVCAP_REMOVABLE) != 0) {
            target = cur;
            foundRemovable = true;
            break;
        }
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == 0) break;
        cur = parent;
    }
    if (!foundRemovable || target == 0) return false;

    for (int attempt = 0; attempt < 3; attempt++) {
        PNP_VETO_TYPE vetoType = PNP_VetoTypeUnknown;
        WCHAR vetoName[MAX_PATH]{};
        CONFIGRET cr = CM_Request_Device_EjectW(target, &vetoType, vetoName, ARRAYSIZE(vetoName), 0);
        if (cr == CR_SUCCESS && vetoType == PNP_VetoTypeUnknown) {
            return true;
        }
        if (cr == CR_REMOVE_VETOED || vetoType != PNP_VetoTypeUnknown) {
            outVetoed = true;
            outVetoName = vetoName;
            if (attempt < 2) {
                Sleep(250);
                continue;
            }
            return false;
        }
        break;
    }
    return false;
}

struct RenameDriveDlgState {
    HWND hDlg = nullptr;
    HWND hEdit = nullptr;
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH editBrush = nullptr;
    bool accepted = false;
    bool done = false;
    std::wstring label;
};

LRESULT CALLBACK RenameDriveDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<RenameDriveDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<RenameDriveDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND: {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, st->bgBrush);
            return 1;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(235, 238, 245));
            SetBkColor(hdc, macui::kCanvasColorRef);
            return reinterpret_cast<LRESULT>(st->bgBrush);
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(245, 247, 252));
            SetBkColor(hdc, macui::kSurfaceColorRef);
            return reinterpret_cast<LRESULT>(st->editBrush);
        }
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == kIdDriveOk || id == IDOK) {
                WCHAR buf[128]{};
                if (st->hEdit) GetWindowTextW(st->hEdit, buf, ARRAYSIZE(buf));
                st->label = TrimWhitespace(buf);
                st->accepted = true;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdDriveCancel || id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->accepted = false;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

bool NormalizeDriveRoot(const std::wstring& path, std::wstring& outRoot, WCHAR& outLetter) {
    outRoot.clear();
    outLetter = 0;
    if (path.size() < 2 || !std::iswalpha(path[0]) || path[1] != L':') return false;
    if (path.size() > 3) return false;
    if (path.size() == 3 && path[2] != L'\\' && path[2] != L'/') return false;
    outLetter = static_cast<WCHAR>(std::towupper(path[0]));
    outRoot.push_back(outLetter);
    outRoot += L":\\";
    return true;
}

DriveCapabilities QueryDriveCapabilities(const std::wstring& driveRoot) {
    DriveCapabilities caps;
    if (!NormalizeDriveRoot(driveRoot, caps.root, caps.letter)) return caps;

    caps.driveType = GetDriveTypeW(caps.root.c_str());
    caps.isSystemDrive = IsSystemDriveLetter(caps.letter);
    caps.isNetwork = (caps.driveType == DRIVE_REMOTE);
    caps.isOptical = (caps.driveType == DRIVE_CDROM);
    caps.isRemovable = (caps.driveType == DRIVE_REMOVABLE);

    WCHAR volName[MAX_PATH]{};
    WCHAR fsName[64]{};
    DWORD volFlags = 0;
    BOOL okVolInfo = GetVolumeInformationW(caps.root.c_str(), volName, ARRAYSIZE(volName),
                                           nullptr, nullptr, &volFlags,
                                           fsName, ARRAYSIZE(fsName));
    if (okVolInfo) {
        caps.volumeLabel = volName;
        caps.fileSystem = fsName;
    }

    if (!caps.isNetwork && !caps.isOptical) {
        caps.isUsbOrExternal = QueryDeviceIsUsbOrExternal(caps.letter);
    }

    caps.canEject = !caps.isSystemDrive && !caps.isNetwork &&
                    (caps.isRemovable || caps.isOptical || caps.isUsbOrExternal);
    caps.canFormat = !caps.isSystemDrive && !caps.isNetwork && !caps.isOptical &&
                     (caps.driveType == DRIVE_FIXED ||
                      caps.driveType == DRIVE_REMOVABLE ||
                      caps.driveType == DRIVE_RAMDISK);
    caps.canRename = !caps.isNetwork && !caps.isOptical &&
                     okVolInfo && ((volFlags & FILE_READ_ONLY_VOLUME) == 0);
    return caps;
}

bool EjectDriveSync(const std::wstring& driveRoot, std::wstring& outMessage) {
    outMessage.clear();
    const maci18n::UiLang lang = maci18n::GetUiLang();
    DriveCapabilities caps = QueryDriveCapabilities(driveRoot);
    if (caps.root.empty() || !caps.canEject) {
        outMessage = maci18n::Pick(lang,
                                   L"This drive cannot be ejected.",
                                   L"Ce lecteur ne peut pas \u00eatre \u00e9ject\u00e9.",
                                   L"\u6b64\u9a71\u52a8\u5668\u65e0\u6cd5\u5f39\u51fa\u3002");
        return false;
    }

    // Give just-canceled dir/thumbnail workers a moment to release handles.
    Sleep(120);

    if (caps.isOptical) {
        bool ok = TryIoctlEjectVolume(caps.letter, true, 3);
        if (!ok) ok = TryShellEjectVerb(caps.root);
        if (ok) {
            SHChangeNotify(SHCNE_DRIVEREMOVED, SHCNF_PATHW, caps.root.c_str(), nullptr);
            outMessage = std::wstring(maci18n::Pick(lang, L"Ejected ", L"\u00c9ject\u00e9 : ", L"\u5df2\u5f39\u51fa ")) + caps.root;
            return true;
        }
        outMessage = std::wstring(maci18n::Pick(lang, L"Could not eject ", L"Impossible d'\u00e9jecter ", L"\u65e0\u6cd5\u5f39\u51fa ")) + caps.root;
        return false;
    }

    bool vetoed = false;
    std::wstring vetoName;
    if (TryPnpEjectDisk(caps.letter, vetoed, vetoName)) {
        SHChangeNotify(SHCNE_DRIVEREMOVED, SHCNF_PATHW, caps.root.c_str(), nullptr);
        outMessage = std::wstring(maci18n::Pick(lang, L"Safely ejected ", L"\u00c9ject\u00e9 en toute s\u00e9curit\u00e9 : ", L"\u5df2\u5b89\u5168\u5f39\u51fa ")) + caps.root;
        return true;
    }

    // Fallback for card readers, virtual disks, or transient PnP vetoes (mirrors Windows Explorer).
    bool ok = TryIoctlEjectVolume(caps.letter, false, 5);
    if (!ok) ok = TryShellEjectVerb(caps.root);
    if (ok) {
        SHChangeNotify(SHCNE_DRIVEREMOVED, SHCNF_PATHW, caps.root.c_str(), nullptr);
        outMessage = std::wstring(maci18n::Pick(lang, L"Ejected ", L"\u00c9ject\u00e9 : ", L"\u5df2\u5f39\u51fa ")) + caps.root;
        return true;
    }

    outMessage = std::wstring(maci18n::Pick(lang, L"Could not eject ", L"Impossible d'\u00e9jecter ", L"\u65e0\u6cd5\u5f39\u51fa ")) +
                 caps.root;
    if (vetoed) {
        if (!vetoName.empty()) {
            outMessage += std::wstring(maci18n::Pick(lang, L" \u2014 in use by ", L" \u2014 utilis\u00e9 par ", L" \u2014 \u6b63\u88ab\u5360\u7528\uff1a")) + vetoName;
        } else {
            outMessage += maci18n::Pick(lang, L" \u2014 device is in use.", L" \u2014 le p\u00e9riph\u00e9rique est utilis\u00e9.", L" \u2014 \u8bbe\u5907\u6b63\u5728\u4f7f\u7528\u4e2d\u3002");
        }
    }
    return false;
}

bool FormatDriveSync(const std::wstring& driveRoot, std::wstring& outError) {
    outError.clear();
    const maci18n::UiLang lang = maci18n::GetUiLang();
    DriveCapabilities caps = QueryDriveCapabilities(driveRoot);
    if (caps.root.empty() || !caps.canFormat || caps.isSystemDrive) {
        outError = maci18n::Pick(lang,
                                 L"This drive cannot be formatted.",
                                 L"Ce lecteur ne peut pas \u00eatre format\u00e9.",
                                 L"\u6b64\u9a71\u52a8\u5668\u65e0\u6cd5\u683c\u5f0f\u5316\u3002");
        return false;
    }

    ScopedComApt com(COINIT_APARTMENTTHREADED);
    const UINT driveIdx = static_cast<UINT>(caps.letter - L'A');
    DWORD res = SHFormatDrive(nullptr, driveIdx, SHFMT_ID_DEFAULT, 0);
    if (res == SHFMT_CANCEL) {
        return true;
    }
    if ((res == SHFMT_ERROR || res == SHFMT_NOFORMAT) && !IsCurrentProcessElevated()) {
        std::wstring params = L"--format-drive ";
        params.push_back(caps.letter);
        DWORD exitCode = 1;
        DWORD shellErr = 0;
        if (!RunElevatedSelfHelper(params, exitCode, shellErr)) {
            if (shellErr == ERROR_CANCELLED) return false;
            outError = FormatWin32Error(shellErr);
            return false;
        }
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, caps.root.c_str(), nullptr);
        if (exitCode != 0 && exitCode != 2) {
            outError = maci18n::Pick(lang,
                                     L"Format did not complete.",
                                     L"Le formatage ne s'est pas termin\u00e9.",
                                     L"\u683c\u5f0f\u5316\u672a\u5b8c\u6210\u3002");
            return false;
        }
        return true;
    }
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, caps.root.c_str(), nullptr);
    if (res == SHFMT_ERROR || res == SHFMT_NOFORMAT) {
        outError = maci18n::Pick(lang,
                                 L"Windows could not format this drive.",
                                 L"Windows n'a pas pu formater ce lecteur.",
                                 L"Windows \u65e0\u6cd5\u683c\u5f0f\u5316\u6b64\u9a71\u52a8\u5668\u3002");
        return false;
    }
    return true;
}

bool ShowRenameDriveDialog(HWND owner, const std::wstring& driveRoot, std::wstring& outError) {
    outError.clear();
    const maci18n::UiLang lang = maci18n::GetUiLang();
    DriveCapabilities caps = QueryDriveCapabilities(driveRoot);
    if (caps.root.empty() || !caps.canRename) {
        outError = maci18n::Pick(lang,
                                 L"This drive cannot be renamed.",
                                 L"Ce lecteur ne peut pas \u00eatre renomm\u00e9.",
                                 L"\u6b64\u9a71\u52a8\u5668\u65e0\u6cd5\u91cd\u547d\u540d\u3002");
        return false;
    }

    static bool s_reg = false;
    constexpr PCWSTR kCls = L"MacFinder_RenameDriveDlg";
    if (!s_reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = RenameDriveDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    UINT dpi = owner ? GetDpiForWindow(owner) : 96;
    if (dpi == 0) dpi = 96;
    auto S = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };

    RenameDriveDlgState st;
    st.bgBrush = CreateSolidBrush(macui::kCanvasColorRef);
    st.editBrush = CreateSolidBrush(macui::kSurfaceColorRef);
    st.font = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);
    st.fontBold = CreateFontW(-S(14), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, macui::kFontUi);

    const int clientW = S(420);
    const int clientH = S(162);
    RECT adj{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&adj, style, FALSE, WS_EX_DLGMODALFRAME, dpi);
    const int winW = adj.right - adj.left;
    const int winH = adj.bottom - adj.top;

    int px = CW_USEDEFAULT;
    int py = CW_USEDEFAULT;
    RECT pr{};
    if (owner && GetWindowRect(owner, &pr)) {
        px = pr.left + ((pr.right - pr.left) - winW) / 2;
        py = pr.top + ((pr.bottom - pr.top) - winH) / 2;
    } else {
        px = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
        py = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;
    }

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls,
        maci18n::Pick(lang, L"Rename Drive", L"Renommer le disque", L"\u91cd\u547d\u540d\u9a71\u52a8\u5668"),
        style, px, py, winW, winH,
        owner, nullptr, GetModuleHandleW(nullptr), &st);
    st.hDlg = hDlg;

    if (hDlg) {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hDlg, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(hDlg, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

        auto mk = [&](PCWSTR cls, PCWSTR txt, DWORD stFlags, int x, int y, int w, int h, int id, HFONT f) {
            HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | stFlags,
                                     S(x), S(y), S(w), S(h), hDlg,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     GetModuleHandleW(nullptr), nullptr);
            if (c && f) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
            return c;
        };

        std::wstring hdr = caps.root;
        if (!caps.fileSystem.empty()) hdr += L"  \u00b7  " + caps.fileSystem;
        mk(L"STATIC", hdr.c_str(), 0, 20, 16, 380, 22, 0, st.fontBold);

        st.hEdit = mk(L"EDIT", caps.volumeLabel.c_str(),
                      WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 20, 46, 380, 28, kIdDriveEdit, st.font);
        const bool isFat = (_wcsicmp(caps.fileSystem.c_str(), L"FAT") == 0 ||
                            _wcsicmp(caps.fileSystem.c_str(), L"FAT32") == 0);
        SendMessageW(st.hEdit, EM_SETLIMITTEXT, isFat ? 11 : 32, 0);
        SetWindowTheme(st.hEdit, L"DarkMode_CFD", nullptr);

        PCWSTR hint = maci18n::Pick(
            lang,
            L"Leave empty to use the default system name.",
            L"Laissez vide pour utiliser le nom par d\u00e9faut.",
            L"\u7559\u7a7a\u5219\u4f7f\u7528\u7cfb\u7edf\u9ed8\u8ba4\u540d\u79f0\u3002");
        mk(L"STATIC", hint, 0, 20, 82, 380, 20, 0, st.font);

        HWND btnOk = mk(L"BUTTON", maci18n::Pick(lang, L"OK", L"OK", L"\u786e\u5b9a"),
                        WS_TABSTOP | BS_DEFPUSHBUTTON, 220, 114, 86, 30, kIdDriveOk, st.font);
        HWND btnCancel = mk(L"BUTTON", maci18n::Pick(lang, L"Cancel", L"Annuler", L"\u53d6\u6d88"),
                            WS_TABSTOP | BS_PUSHBUTTON, 314, 114, 86, 30, kIdDriveCancel, st.font);
        SetWindowTheme(btnOk, L"DarkMode_Explorer", nullptr);
        SetWindowTheme(btnCancel, L"DarkMode_Explorer", nullptr);

        if (owner) EnableWindow(owner, FALSE);
        ShowWindow(hDlg, SW_SHOW);
        SetFocus(st.hEdit);
        SendMessageW(st.hEdit, EM_SETSEL, 0, -1);

        MSG msg{};
        while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
                st.accepted = false;
                st.done = true;
                DestroyWindow(hDlg);
                break;
            }
            if (!IsDialogMessageW(hDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (owner) {
            EnableWindow(owner, TRUE);
            SetForegroundWindow(owner);
        }
    }

    if (st.font) DeleteObject(st.font);
    if (st.fontBold) DeleteObject(st.fontBold);
    if (st.bgBrush) DeleteObject(st.bgBrush);
    if (st.editBrush) DeleteObject(st.editBrush);

    if (!st.accepted) return false;
    if (st.label == caps.volumeLabel) return true;

    BOOL ok = SetVolumeLabelW(caps.root.c_str(), st.label.empty() ? nullptr : st.label.c_str());
    if (!ok) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED && !IsCurrentProcessElevated()) {
            std::wstring params = L"--rename-drive ";
            params.push_back(caps.letter);
            if (!st.label.empty()) {
                params.push_back(L' ');
                params += QuoteCliArg(st.label);
            }
            DWORD exitCode = 1;
            DWORD shellErr = 0;
            if (!RunElevatedSelfHelper(params, exitCode, shellErr)) {
                if (shellErr == ERROR_CANCELLED) return false;
                outError = FormatWin32Error(shellErr);
                return false;
            }
            if (exitCode != 0) {
                outError = FormatWin32Error(exitCode);
                if (outError.empty()) {
                    outError = maci18n::Pick(lang,
                                             L"Could not rename this drive.",
                                             L"Impossible de renommer ce lecteur.",
                                             L"\u65e0\u6cd5\u91cd\u547d\u540d\u6b64\u9a71\u52a8\u5668\u3002");
                }
                return false;
            }
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, caps.root.c_str(), nullptr);
            SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, caps.root.c_str(), nullptr);
            return true;
        }
        outError = FormatWin32Error(err);
        if (outError.empty()) {
            outError = maci18n::Pick(lang,
                                     L"Could not rename this drive.",
                                     L"Impossible de renommer ce lecteur.",
                                     L"\u65e0\u6cd5\u91cd\u547d\u540d\u6b64\u9a71\u52a8\u5668\u3002");
        }
        return false;
    }

    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, caps.root.c_str(), nullptr);
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, caps.root.c_str(), nullptr);
    return true;
}

int RunElevatedFormatDriveCli(const std::wstring& driveArg) {
    if (driveArg.empty() || !std::iswalpha(driveArg[0])) return 1;
    std::wstring root;
    WCHAR letter = 0;
    std::wstring candidate = driveArg.size() == 1 ? (driveArg + L":\\") : driveArg;
    if (!NormalizeDriveRoot(candidate, root, letter)) return 1;
    DriveCapabilities caps = QueryDriveCapabilities(root);
    if (!caps.canFormat || caps.isSystemDrive) return 1;

    ScopedComApt com(COINIT_APARTMENTTHREADED);
    DWORD res = SHFormatDrive(nullptr, static_cast<UINT>(letter - L'A'), SHFMT_ID_DEFAULT, 0);
    if (res == SHFMT_CANCEL) return 2;
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, root.c_str(), nullptr);
    return (res == SHFMT_ERROR || res == SHFMT_NOFORMAT) ? 1 : 0;
}

int RunElevatedRenameDriveCli(const std::wstring& driveArg, const std::wstring& newLabel) {
    if (driveArg.empty() || !std::iswalpha(driveArg[0])) return 1;
    std::wstring root;
    WCHAR letter = 0;
    std::wstring candidate = driveArg.size() == 1 ? (driveArg + L":\\") : driveArg;
    if (!NormalizeDriveRoot(candidate, root, letter)) return 1;
    std::wstring trimmed = TrimWhitespace(newLabel);
    if (!SetVolumeLabelW(root.c_str(), trimmed.empty() ? nullptr : trimmed.c_str())) {
        return static_cast<int>(GetLastError());
    }
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, root.c_str(), nullptr);
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, root.c_str(), nullptr);
    return 0;
}

}  // namespace finder
