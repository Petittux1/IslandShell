#pragma once

#include <windows.h>
#include <tlhelp32.h>

// Starts `path` as a child of this session's sihost.exe, so it gets the user's
// normal token, not ours (the UIAccess build runs at High integrity).
// False if there is no sihost to borrow it from: never falls back to our token.
inline bool LaunchAsShellUser(const wchar_t* path, DWORD flags, PROCESS_INFORMATION* pi) {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    HANDLE parent = nullptr;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snap, &entry); ok && !parent; ok = Process32NextW(snap, &entry)) {
        DWORD theirs = 0;
        if (_wcsicmp(entry.szExeFile, L"sihost.exe") == 0 &&
            ProcessIdToSessionId(entry.th32ProcessID, &theirs) && theirs == session) {
            parent = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, entry.th32ProcessID);
        }
    }
    CloseHandle(snap);
    if (!parent) return false;

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, size));
    bool started = false;
    if (si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size)) {
        started = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                            &parent, sizeof(parent), nullptr, nullptr) &&
                  CreateProcessW(path, nullptr, nullptr, nullptr, FALSE, flags | EXTENDED_STARTUPINFO_PRESENT,
                                 nullptr, nullptr, &si.StartupInfo, pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    HeapFree(GetProcessHeap(), 0, si.lpAttributeList);
    CloseHandle(parent);
    return started;
}
