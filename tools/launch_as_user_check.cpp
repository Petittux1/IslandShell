// Launches a suspended, windowless probe the way Quit relaunches Explorer and
// checks its token. The probe is ours and is ended at once; no shell is touched.
//   clang++ -std=c++20 -DUNICODE -D_UNICODE -I src tools/launch_as_user_check.cpp -static -o build/launch_as_user_check.exe
#include "launch_as_user.h"

#include <cstdio>

static void Token(HANDLE process, DWORD* integrity, DWORD* uiAccess) {
    HANDLE token = nullptr;
    OpenProcessToken(process, TOKEN_QUERY, &token);
    BYTE buf[128]{};
    DWORD got = 0;
    GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &got);
    PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf)->Label.Sid;
    *integrity = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    GetTokenInformation(token, TokenUIAccess, uiAccess, sizeof(*uiAccess), &got);
    CloseHandle(token);
}

int main() {
    wchar_t path[MAX_PATH]{};
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\cmd.exe");
    PROCESS_INFORMATION pi{};
    if (!LaunchAsShellUser(path, CREATE_SUSPENDED | CREATE_NO_WINDOW, &pi)) {
        printf("FAIL launch %lu\n", GetLastError());
        return 1;
    }
    DWORD mine = 0, mineUi = 0, theirs = 0, theirsUi = 0;
    Token(GetCurrentProcess(), &mine, &mineUi);
    Token(pi.hProcess, &theirs, &theirsUi);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    printf("caller integrity=0x%lx uiaccess=%lu, probe integrity=0x%lx uiaccess=%lu\n", mine, mineUi, theirs, theirsUi);
    return theirs == SECURITY_MANDATORY_MEDIUM_RID && !theirsUi ? 0 : 1;
}
