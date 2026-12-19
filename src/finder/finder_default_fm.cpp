#include "finder_default_fm.h"

#include <shlobj.h>
#include <cwctype>
#include <vector>

namespace finder {
namespace {

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool ReadRegString(HKEY root, const std::wstring& subkey, PCWSTR valueName,
                   std::wstring& outVal, bool& existed) {
    outVal.clear();
    existed = false;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = 0;
    LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &cb);
    if (rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        existed = true;
        if (cb > 0) {
            std::wstring buf(cb / sizeof(wchar_t) + 1, L'\0');
            DWORD cbRead = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
            if (RegQueryValueExW(hKey, valueName, nullptr, &type,
                                 reinterpret_cast<BYTE*>(buf.data()), &cbRead) == ERROR_SUCCESS) {
                size_t nul = buf.find(L'\0');
                if (nul != std::wstring::npos) buf.resize(nul);
                outVal = std::move(buf);
            }
        }
    }
    RegCloseKey(hKey);
    return existed;
}

bool ReadRegDword(HKEY root, const std::wstring& subkey, PCWSTR valueName, DWORD& outVal) {
    outVal = 0;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = sizeof(DWORD);
    LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type,
                               reinterpret_cast<BYTE*>(&outVal), &cb);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS && type == REG_DWORD;
}

bool WriteRegString(HKEY root, const std::wstring& subkey, PCWSTR valueName,
                    const std::wstring& value) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD cb = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    LONG rc = RegSetValueExW(hKey, valueName, 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(value.c_str()), cb);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

bool WriteRegDword(HKEY root, const std::wstring& subkey, PCWSTR valueName, DWORD value) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG rc = RegSetValueExW(hKey, valueName, 0, REG_DWORD,
                             reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS;
}

void DeleteRegKeyIfEmpty(HKEY root, const std::wstring& subkey) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return;
    }
    DWORD numSubkeys = 0;
    DWORD numValues = 0;
    LONG rc = RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSubkeys,
                               nullptr, nullptr, &numValues, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(hKey);
    if (rc == ERROR_SUCCESS && numSubkeys == 0 && numValues == 0) {
        RegDeleteKeyW(root, subkey.c_str());
    }
}

std::wstring CommandSubkey(const DefaultFmRegistryTarget& t) {
    return t.classesPrefix + L"\\Folder\\shell\\open\\command";
}

}  // namespace

bool RegisterDefaultFileManager(const std::wstring& finderExePath,
                                const DefaultFmRegistryTarget& target) {
    if (finderExePath.empty()) return false;
    std::wstring cmdKey = CommandSubkey(target);

    DWORD alreadyReg = 0;
    if (!ReadRegDword(target.root, target.backupSubkey, L"Registered", alreadyReg) ||
        alreadyReg != 1) {
        std::wstring oldDefault, oldDelegate;
        bool hasDefault = false, hasDelegate = false;
        ReadRegString(target.root, cmdKey, nullptr, oldDefault, hasDefault);
        ReadRegString(target.root, cmdKey, L"DelegateExecute", oldDelegate, hasDelegate);

        WriteRegDword(target.root, target.backupSubkey, L"HadDefault", hasDefault ? 1u : 0u);
        if (hasDefault) WriteRegString(target.root, target.backupSubkey, L"OldDefault", oldDefault);

        WriteRegDword(target.root, target.backupSubkey, L"HadDelegate", hasDelegate ? 1u : 0u);
        if (hasDelegate) WriteRegString(target.root, target.backupSubkey, L"OldDelegate", oldDelegate);

        WriteRegDword(target.root, target.backupSubkey, L"Registered", 1u);
    }

    std::wstring cmdVal = L"\"" + finderExePath + L"\" \"%1\"";
    bool ok = WriteRegString(target.root, cmdKey, nullptr, cmdVal) &&
              WriteRegString(target.root, cmdKey, L"DelegateExecute", L"");
    if (ok && target.notifyShell) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

bool UnregisterDefaultFileManager(const DefaultFmRegistryTarget& target) {
    std::wstring cmdKey = CommandSubkey(target);

    DWORD hadDefault = 0;
    DWORD hadDelegate = 0;
    bool hasBackup = ReadRegDword(target.root, target.backupSubkey, L"HadDefault", hadDefault);
    ReadRegDword(target.root, target.backupSubkey, L"HadDelegate", hadDelegate);

    if (hasBackup && (hadDefault || hadDelegate)) {
        std::wstring val;
        bool existed = false;
        HKEY hCmd = nullptr;
        if (RegCreateKeyExW(target.root, cmdKey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                            KEY_SET_VALUE, nullptr, &hCmd, nullptr) == ERROR_SUCCESS) {
            if (hadDefault && ReadRegString(target.root, target.backupSubkey, L"OldDefault", val, existed)) {
                DWORD cb = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
                RegSetValueExW(hCmd, nullptr, 0, REG_SZ,
                               reinterpret_cast<const BYTE*>(val.c_str()), cb);
            } else {
                RegDeleteValueW(hCmd, nullptr);
            }
            if (hadDelegate && ReadRegString(target.root, target.backupSubkey, L"OldDelegate", val, existed)) {
                DWORD cb = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
                RegSetValueExW(hCmd, L"DelegateExecute", 0, REG_SZ,
                               reinterpret_cast<const BYTE*>(val.c_str()), cb);
            } else {
                RegDeleteValueW(hCmd, L"DelegateExecute");
            }
            RegCloseKey(hCmd);
        }
    } else {
        RegDeleteKeyW(target.root, cmdKey.c_str());
        DeleteRegKeyIfEmpty(target.root, target.classesPrefix + L"\\Folder\\shell\\open");
        DeleteRegKeyIfEmpty(target.root, target.classesPrefix + L"\\Folder\\shell");
        DeleteRegKeyIfEmpty(target.root, target.classesPrefix + L"\\Folder");
    }

    RegDeleteKeyW(target.root, target.backupSubkey.c_str());
    if (target.notifyShell) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return true;
}

bool IsDefaultFileManagerRegistered(const DefaultFmRegistryTarget& target) {
    std::wstring cmdVal;
    bool existed = false;
    if (!ReadRegString(target.root, CommandSubkey(target), nullptr, cmdVal, existed) || !existed) {
        return false;
    }
    std::wstring low = ToLowerW(cmdVal);
    return low.find(L"macfinder") != std::wstring::npos;
}

bool ShouldForwardVirtualArgToExplorer(const std::wstring& arg) {
    if (arg.empty()) return false;
    if (arg.rfind(L"::{", 0) == 0) {
        if (_wcsicmp(arg.c_str(), L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}") == 0) return false;  // This PC
        if (_wcsicmp(arg.c_str(), L"::{645FF040-5081-101B-9F08-00AA002F954E}") == 0) return false;  // Recycle Bin
        return true;
    }
    if (arg.size() >= 6 && _wcsnicmp(arg.c_str(), L"shell:", 6) == 0) {
        if (_wcsicmp(arg.c_str(), L"shell:RecycleBinFolder") == 0) return false;
        if (_wcsicmp(arg.c_str(), L"shell:MyComputerFolder") == 0) return false;
        return true;
    }
    return false;
}

}  // namespace finder
