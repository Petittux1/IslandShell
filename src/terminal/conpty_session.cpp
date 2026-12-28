#include "conpty_session.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sstream>

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif

namespace macterm {
namespace {

using CreatePseudoConsole_t = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, void**);
using ResizePseudoConsole_t = HRESULT(WINAPI*)(void*, COORD);
using ClosePseudoConsole_t = void(WINAPI*)(void*);

struct ConPtyApi {
    CreatePseudoConsole_t create = nullptr;
    ResizePseudoConsole_t resize = nullptr;
    ClosePseudoConsole_t close = nullptr;
    bool loaded = false;
};

const ConPtyApi& GetConPtyApi() {
    static ConPtyApi api = []() {
        ConPtyApi a;
        if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
            a.create = reinterpret_cast<CreatePseudoConsole_t>(GetProcAddress(k32, "CreatePseudoConsole"));
            a.resize = reinterpret_cast<ResizePseudoConsole_t>(GetProcAddress(k32, "ResizePseudoConsole"));
            a.close = reinterpret_cast<ClosePseudoConsole_t>(GetProcAddress(k32, "ClosePseudoConsole"));
            a.loaded = (a.create && a.resize && a.close);
        }
        return a;
    }();
    return api;
}

constexpr uint32_t kDefaultFg = 0xE6E9F0;
constexpr size_t kMaxScrollback = 5000;

constexpr uint32_t kAnsi16[16] = {
    0x1E222A, 0xFF5F56, 0x30D158, 0xFFD60A, 0x0A84FF, 0xBF5AF2, 0x64D2FF, 0xD0D5DE,
    0x636B7A, 0xFF7B72, 0x56E078, 0xFFE352, 0x4CA6FF, 0xD480FF, 0x8BE1FF, 0xFFFFFF,
};

uint32_t ColorFrom256(int n) {
    if (n < 0) n = 0;
    if (n < 16) return kAnsi16[n];
    if (n < 232) {
        int i = n - 16;
        int r = (i / 36) % 6;
        int g = (i / 6) % 6;
        int b = i % 6;
        auto ch = [](int v) -> uint32_t { return v == 0 ? 0u : static_cast<uint32_t>(55 + v * 40); };
        return (ch(r) << 16) | (ch(g) << 8) | ch(b);
    }
    int gray = 8 + (std::min(n, 255) - 232) * 10;
    uint32_t g = static_cast<uint32_t>(std::clamp(gray, 0, 255));
    return (g << 16) | (g << 8) | g;
}

bool IsWideCodepoint(char32_t cp) {
    if (cp < 0x1100) return false;
    return (cp >= 0x1100 && cp <= 0x115F) ||
           (cp >= 0x2E80 && cp <= 0x303E) ||
           (cp >= 0x3041 && cp <= 0x33FF) ||
           (cp >= 0x3400 && cp <= 0x4DBF) ||
           (cp >= 0x4E00 && cp <= 0x9FFF) ||
           (cp >= 0xA960 && cp <= 0xA97C) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE10 && cp <= 0xFE6B) ||
           (cp >= 0xFF01 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x20000 && cp <= 0x3FFFF);
}

TermLine MakeBlankLine(int cols, uint32_t fg = kDefaultFg, uint32_t bg = 0, uint8_t flags = 0) {
    TermLine ln;
    ln.cells.assign(std::max(1, cols), TermCell{U' ', fg, bg, static_cast<uint8_t>(flags & 0x20)});
    return ln;
}

}  // namespace

std::wstring FindPowerShell7Path() {
    WCHAR buf[MAX_PATH * 2]{};
    if (SearchPathW(nullptr, L"pwsh.exe", nullptr, ARRAYSIZE(buf), buf, nullptr) > 0) {
        return buf;
    }
    for (PCWSTR cand : {
        L"C:\\Program Files\\PowerShell\\7\\pwsh.exe",
        L"C:\\Program Files\\PowerShell\\7-preview\\pwsh.exe",
    }) {
        if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    return L"";
}

ConPtySession::~ConPtySession() {
    Close();
}

bool ConPtySession::Start(HWND notifyWnd, ShellKind shell, const std::wstring& cwd, int cols, int rows) {
    Close();
    const auto& api = GetConPtyApi();
    if (!api.loaded) return false;

    m_notifyWnd = notifyWnd;
    m_shell = shell;
    cols = std::clamp(cols, 16, 400);
    rows = std::clamp(rows, 4, 200);

    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_cols = cols;
        m_rows = rows;
        m_scrollTop = 0;
        m_scrollBot = rows - 1;
        m_cursorX = 0;
        m_cursorY = 0;
        m_cursorVisible = true;
        m_altScreen = false;
        m_wrapPending = false;
        m_curFg = kDefaultFg;
        m_curBg = 0;
        m_curFlags = 0;
        m_scrollback.clear();
        m_screen.assign(rows, MakeBlankLine(cols));
        m_altBackup.clear();
        m_state = ParseState::Ground;
        m_csiBuf.clear();
        m_oscBuf.clear();
        m_utf8Buf.clear();
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};  // ConPTY duplicates what it needs
    HANDLE inRead = nullptr, inWrite = nullptr;
    HANDLE outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&inRead, &inWrite, &sa, 0) || !CreatePipe(&outRead, &outWrite, &sa, 0)) {
        if (inRead) CloseHandle(inRead);
        if (inWrite) CloseHandle(inWrite);
        if (outRead) CloseHandle(outRead);
        if (outWrite) CloseHandle(outWrite);
        return false;
    }

    COORD size{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
    void* hpc = nullptr;
    HRESULT hr = api.create(size, inRead, outWrite, 0, &hpc);
    CloseHandle(inRead);
    CloseHandle(outWrite);
    if (FAILED(hr) || !hpc) {
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }

    std::wstring cmdLine;
    if (shell == ShellKind::PowerShell7) {
        std::wstring pwsh = FindPowerShell7Path();
        cmdLine = pwsh.empty() ? L"powershell.exe -NoLogo" : (L"\"" + pwsh + L"\" -NoLogo");
    } else if (shell == ShellKind::Cmd) {
        cmdLine = L"cmd.exe";
    } else {
        cmdLine = L"powershell.exe -NoLogo";
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize);
    auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
        !UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   hpc, sizeof(void*), nullptr, nullptr)) {
        api.close(hpc);
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.lpAttributeList = attrList;
    PROCESS_INFORMATION pi{};
    const wchar_t* cwdPtr = (!cwd.empty() && GetFileAttributesW(cwd.c_str()) != INVALID_FILE_ATTRIBUTES)
        ? cwd.c_str() : nullptr;

    std::vector<wchar_t> cmdMut(cmdLine.begin(), cmdLine.end());
    cmdMut.push_back(L'\0');

    BOOL ok = CreateProcessW(nullptr, cmdMut.data(), nullptr, nullptr, FALSE,
                             EXTENDED_STARTUPINFO_PRESENT, nullptr, cwdPtr,
                             &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrList);
    if (!ok) {
        api.close(hpc);
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }
    CloseHandle(pi.hThread);

    m_hpc = hpc;
    m_inWrite = inWrite;
    m_outRead = outRead;
    m_proc = pi.hProcess;
    m_stop.store(false, std::memory_order_release);
    m_alive.store(true, std::memory_order_release);
    m_reader = std::thread([this]() { ReaderLoop(); });
    // ConPTY keeps the output pipe open after the shell exits, so watch the process itself.
    if (!RegisterWaitForSingleObject(&m_procWait, m_proc, [](void* self, BOOLEAN) {
            static_cast<ConPtySession*>(self)->NotifyExited();
        }, this, INFINITE, WT_EXECUTEONLYONCE)) {
        m_procWait = nullptr;
    }
    return true;
}

void ConPtySession::Close() {
    m_stop.store(true, std::memory_order_release);
    // Blocks until a running exit callback is done.
    if (m_procWait) { UnregisterWaitEx(m_procWait, INVALID_HANDLE_VALUE); m_procWait = nullptr; }
    if (m_inWrite) { CloseHandle(m_inWrite); m_inWrite = nullptr; }
    if (m_hpc) {
        GetConPtyApi().close(m_hpc);
        m_hpc = nullptr;
    }
    // Closing the pseudoconsole breaks the pipe, which ends the reader's ReadFile.
    // Only close our read end after the join, or the reader would use a dead handle.
    if (m_reader.joinable()) m_reader.join();
    if (m_outRead) { CloseHandle(m_outRead); m_outRead = nullptr; }
    if (m_proc) {
        TerminateProcess(m_proc, 0);
        WaitForSingleObject(m_proc, 300);
        CloseHandle(m_proc);
        m_proc = nullptr;
    }
    m_alive.store(false, std::memory_order_release);
}

void ConPtySession::WriteUtf8(std::string_view utf8) {
    if (!m_inWrite || utf8.empty()) return;
    DWORD wr = 0;
    WriteFile(m_inWrite, utf8.data(), static_cast<DWORD>(utf8.size()), &wr, nullptr);
}

void ConPtySession::WriteWide(const std::wstring& text) {
    if (text.empty()) return;
    int len = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return;
    std::string utf8(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), len, nullptr, nullptr);
    WriteUtf8(utf8);
}

void ConPtySession::Resize(int cols, int rows) {
    cols = std::clamp(cols, 16, 400);
    rows = std::clamp(rows, 4, 200);
    {
        std::lock_guard<std::mutex> lock(m_mu);
        if (cols == m_cols && rows == m_rows) return;
        m_cols = cols;
        m_rows = rows;
        m_scrollTop = 0;
        m_scrollBot = rows - 1;
        while (static_cast<int>(m_screen.size()) < rows) {
            m_screen.push_back(MakeBlankLine(cols));
        }
        if (static_cast<int>(m_screen.size()) > rows) {
            int drop = static_cast<int>(m_screen.size()) - rows;
            if (!m_altScreen) {
                for (int i = 0; i < drop; i++) {
                    m_scrollback.push_back(std::move(m_screen[i]));
                }
                while (m_scrollback.size() > kMaxScrollback) m_scrollback.erase(m_scrollback.begin());
            }
            m_screen.erase(m_screen.begin(), m_screen.begin() + drop);
            m_cursorY = std::max(0, m_cursorY - drop);
        }
        for (auto& ln : m_screen) {
            if (static_cast<int>(ln.cells.size()) < cols) {
                ln.cells.resize(cols, TermCell{U' ', kDefaultFg, 0, 0});
            }
        }
        m_cursorX = std::clamp(m_cursorX, 0, cols - 1);
        m_cursorY = std::clamp(m_cursorY, 0, rows - 1);
    }
    if (m_hpc) {
        COORD sz{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
        GetConPtyApi().resize(m_hpc, sz);
    }
    NotifyDirty();
}

void ConPtySession::CopySnapshot(TermSnapshot& out, int maxScrollbackView) {
    std::lock_guard<std::mutex> lock(m_mu);
    m_dirtyPosted.store(false, std::memory_order_release);
    out.cols = m_cols;
    out.rows = m_rows;
    out.cursorX = m_cursorX;
    out.cursorY = m_cursorY;
    out.cursorVisible = m_cursorVisible;
    out.bracketedPaste = m_bracketedPaste.load(std::memory_order_acquire);
    out.altScreen = m_altScreen;

    int sbTake = m_altScreen ? 0 : std::min<int>(static_cast<int>(m_scrollback.size()), maxScrollbackView);
    out.scrollbackCount = sbTake;
    out.lines.clear();
    out.lines.reserve(sbTake + m_screen.size());
    if (sbTake > 0) {
        out.lines.insert(out.lines.end(), m_scrollback.end() - sbTake, m_scrollback.end());
    }
    out.lines.insert(out.lines.end(), m_screen.begin(), m_screen.end());
}

std::wstring ConPtySession::Title() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_title;
}

void ConPtySession::NotifyDirty() {
    if (!m_notifyWnd || !IsWindow(m_notifyWnd)) return;
    if (!m_dirtyPosted.exchange(true, std::memory_order_acq_rel)) {
        PostMessageW(m_notifyWnd, WM_APP_TERM_DIRTY, 0, 0);
    }
}

void ConPtySession::ReaderLoop() {
    char buf[8192];
    // No m_stop check here: on Close() the reader must keep draining until the pipe
    // breaks, because ClosePseudoConsole can block while conhost still has output pending.
    for (;;) {
        HANDLE h = m_outRead;
        if (!h) break;
        DWORD got = 0;
        if (!ReadFile(h, buf, sizeof(buf), &got, nullptr) || got == 0) {
            break;
        }
        FeedBytes(buf, got);
        NotifyDirty();
    }
    NotifyExited();
}

void ConPtySession::NotifyExited() {
    m_alive.store(false, std::memory_order_release);
    if (m_notifyWnd && IsWindow(m_notifyWnd) && !m_stop.load(std::memory_order_acquire)) {
        PostMessageW(m_notifyWnd, WM_APP_TERM_EXITED, reinterpret_cast<WPARAM>(this), 0);
    }
}

void ConPtySession::FeedBytes(const char* data, size_t len) {
    std::lock_guard<std::mutex> lock(m_mu);
    for (size_t i = 0; i < len; i++) {
        uint8_t b = static_cast<uint8_t>(data[i]);
        if (m_state == ParseState::Osc) {
            if (b == 0x07) {
                // BEL ends OSC
                if (m_oscBuf.size() > 2 && (m_oscBuf[0] == '0' || m_oscBuf[0] == '2') && m_oscBuf[1] == ';') {
                    std::string t = m_oscBuf.substr(2);
                    int wl = MultiByteToWideChar(CP_UTF8, 0, t.data(), static_cast<int>(t.size()), nullptr, 0);
                    if (wl > 0) {
                        m_title.resize(wl);
                        MultiByteToWideChar(CP_UTF8, 0, t.data(), static_cast<int>(t.size()), m_title.data(), wl);
                        if (m_notifyWnd && IsWindow(m_notifyWnd)) PostMessageW(m_notifyWnd, WM_APP_TERM_TITLE, 0, 0);
                    }
                }
                m_oscBuf.clear();
                m_state = ParseState::Ground;
            } else if (b == 0x1B) {
                m_state = ParseState::OscEsc;
            } else if (m_oscBuf.size() < 512) {
                m_oscBuf.push_back(static_cast<char>(b));
            }
            continue;
        }
        if (m_state == ParseState::OscEsc) {
            if (b == '\\') {
                if (m_oscBuf.size() > 2 && (m_oscBuf[0] == '0' || m_oscBuf[0] == '2') && m_oscBuf[1] == ';') {
                    std::string t = m_oscBuf.substr(2);
                    int wl = MultiByteToWideChar(CP_UTF8, 0, t.data(), static_cast<int>(t.size()), nullptr, 0);
                    if (wl > 0) {
                        m_title.resize(wl);
                        MultiByteToWideChar(CP_UTF8, 0, t.data(), static_cast<int>(t.size()), m_title.data(), wl);
                        if (m_notifyWnd && IsWindow(m_notifyWnd)) PostMessageW(m_notifyWnd, WM_APP_TERM_TITLE, 0, 0);
                    }
                }
                m_oscBuf.clear();
                m_state = ParseState::Ground;
            } else {
                m_state = ParseState::Osc;
            }
            continue;
        }
        if (m_state == ParseState::Esc) {
            if (b == '[') { m_csiBuf.clear(); m_state = ParseState::Csi; }
            else if (b == ']') { m_oscBuf.clear(); m_state = ParseState::Osc; }
            else if (b == '7') { m_savedX = m_cursorX; m_savedY = m_cursorY; m_state = ParseState::Ground; }
            else if (b == '8') { m_cursorX = std::clamp(m_savedX, 0, m_cols - 1); m_cursorY = std::clamp(m_savedY, 0, m_rows - 1); m_state = ParseState::Ground; }
            else if (b == 'M') {
                if (m_cursorY == m_scrollTop) ScrollDown(m_scrollTop, m_scrollBot, 1);
                else m_cursorY = std::max(0, m_cursorY - 1);
                m_state = ParseState::Ground;
            } else if (b == '(' || b == ')' || b == '*' || b == '+') {
                // Skip charset designator byte cleanly on next char
                m_state = ParseState::Ground;
            } else {
                m_state = ParseState::Ground;
            }
            continue;
        }
        if (m_state == ParseState::Csi) {
            if (b >= 0x40 && b <= 0x7E) {
                ProcessCsi(static_cast<char>(b));
                m_csiBuf.clear();
                m_state = ParseState::Ground;
            } else if (m_csiBuf.size() < 128) {
                m_csiBuf.push_back(static_cast<char>(b));
            }
            continue;
        }

        // Ground state
        if (b == 0x1B) { m_state = ParseState::Esc; continue; }
        if (b < 0x20 || b == 0x7F) {
            m_utf8Buf.clear();
            FeedCodepoint(b);
            continue;
        }
        if (b < 0x80) {
            m_utf8Buf.clear();
            FeedCodepoint(b);
            continue;
        }
        // UTF-8 multibyte decoder
        m_utf8Buf.push_back(static_cast<char>(b));
        uint8_t lead = static_cast<uint8_t>(m_utf8Buf[0]);
        size_t need = (lead >= 0xF0) ? 4 : ((lead >= 0xE0) ? 3 : ((lead >= 0xC0) ? 2 : 1));
        if (need == 1) {
            m_utf8Buf.clear();
            continue;
        }
        if (m_utf8Buf.size() >= need) {
            char32_t cp = 0;
            if (need == 2) cp = ((lead & 0x1Fu) << 6) | (static_cast<uint8_t>(m_utf8Buf[1]) & 0x3Fu);
            else if (need == 3) cp = ((lead & 0x0Fu) << 12) | ((static_cast<uint8_t>(m_utf8Buf[1]) & 0x3Fu) << 6) | (static_cast<uint8_t>(m_utf8Buf[2]) & 0x3Fu);
            else cp = ((lead & 0x07u) << 18) | ((static_cast<uint8_t>(m_utf8Buf[1]) & 0x3Fu) << 12) | ((static_cast<uint8_t>(m_utf8Buf[2]) & 0x3Fu) << 6) | (static_cast<uint8_t>(m_utf8Buf[3]) & 0x3Fu);
            m_utf8Buf.clear();
            FeedCodepoint(cp);
        }
    }
}

void ConPtySession::FeedCodepoint(char32_t cp) {
    switch (cp) {
        case U'\r': m_cursorX = 0; m_wrapPending = false; break;
        case U'\n':
        case U'\v':
        case U'\f': LineFeed(); break;
        case U'\b':
            m_wrapPending = false;
            if (m_cursorX > 0) m_cursorX--;
            break;
        case U'\t':
            m_wrapPending = false;
            m_cursorX = std::min(m_cols - 1, ((m_cursorX / 8) + 1) * 8);
            break;
        case U'\a': break;
        default:
            if (cp >= 0x20 && cp != 0x7F) PutChar(cp);
            break;
    }
}

void ConPtySession::PutChar(char32_t cp) {
    const int width = IsWideCodepoint(cp) ? 2 : 1;
    if (m_wrapPending || m_cursorX + width > m_cols) {
        m_cursorX = 0;
        m_wrapPending = false;
        LineFeed();
    }
    if (m_cursorY < 0 || m_cursorY >= static_cast<int>(m_screen.size())) return;
    auto& row = m_screen[m_cursorY].cells;
    if (static_cast<int>(row.size()) < m_cols) row.resize(m_cols);
    TermCell cell{cp, m_curFg, m_curBg, static_cast<uint8_t>(m_curFlags & 0x3F)};
    if (width == 2 && m_cursorX + 1 < m_cols) {
        cell.flags |= 0x40;
        row[m_cursorX] = cell;
        TermCell trail{U' ', m_curFg, m_curBg, static_cast<uint8_t>((m_curFlags & 0x3F) | 0x80)};
        row[m_cursorX + 1] = trail;
    } else {
        row[m_cursorX] = cell;
    }
    m_cursorX += width;
    if (m_cursorX >= m_cols) {
        m_cursorX = m_cols - 1;
        m_wrapPending = true;
    }
}

void ConPtySession::LineFeed() {
    m_wrapPending = false;
    if (m_cursorY == m_scrollBot) {
        ScrollUp(m_scrollTop, m_scrollBot, 1);
    } else if (m_cursorY + 1 < m_rows) {
        m_cursorY++;
    }
}

void ConPtySession::ScrollUp(int top, int bot, int lines) {
    top = std::clamp(top, 0, m_rows - 1);
    bot = std::clamp(bot, top, m_rows - 1);
    lines = std::clamp(lines, 1, bot - top + 1);
    for (int i = 0; i < lines; i++) {
        if (!m_altScreen && top == 0) {
            m_scrollback.push_back(std::move(m_screen[top]));
            while (m_scrollback.size() > kMaxScrollback) m_scrollback.erase(m_scrollback.begin());
        }
        m_screen.erase(m_screen.begin() + top);
        m_screen.insert(m_screen.begin() + bot, MakeBlankLine(m_cols, m_curFg, m_curBg, m_curFlags));
    }
}

void ConPtySession::ScrollDown(int top, int bot, int lines) {
    top = std::clamp(top, 0, m_rows - 1);
    bot = std::clamp(bot, top, m_rows - 1);
    lines = std::clamp(lines, 1, bot - top + 1);
    for (int i = 0; i < lines; i++) {
        m_screen.erase(m_screen.begin() + bot);
        m_screen.insert(m_screen.begin() + top, MakeBlankLine(m_cols, m_curFg, m_curBg, m_curFlags));
    }
}

void ConPtySession::EraseInDisplay(int mode) {
    if (mode == 2 || mode == 3) {
        for (int r = 0; r < m_rows; r++) m_screen[r] = MakeBlankLine(m_cols, m_curFg, m_curBg, m_curFlags);
        if (mode == 3 && !m_altScreen) m_scrollback.clear();
    } else if (mode == 0) {
        EraseInLine(0);
        for (int r = m_cursorY + 1; r < m_rows; r++) m_screen[r] = MakeBlankLine(m_cols, m_curFg, m_curBg, m_curFlags);
    } else if (mode == 1) {
        for (int r = 0; r < m_cursorY; r++) m_screen[r] = MakeBlankLine(m_cols, m_curFg, m_curBg, m_curFlags);
        EraseInLine(1);
    }
}

void ConPtySession::EraseInLine(int mode) {
    if (m_cursorY < 0 || m_cursorY >= m_rows) return;
    auto& row = m_screen[m_cursorY].cells;
    if (static_cast<int>(row.size()) < m_cols) row.resize(m_cols);
    TermCell blank{U' ', m_curFg, m_curBg, static_cast<uint8_t>(m_curFlags & 0x20)};
    if (mode == 0) {
        for (int c = m_cursorX; c < m_cols; c++) row[c] = blank;
    } else if (mode == 1) {
        for (int c = 0; c <= m_cursorX && c < m_cols; c++) row[c] = blank;
    } else if (mode == 2) {
        for (int c = 0; c < m_cols; c++) row[c] = blank;
    }
}

void ConPtySession::ProcessCsi(char finalCh) {
    bool isPrivate = (!m_csiBuf.empty() && m_csiBuf[0] == '?');
    std::string paramStr = isPrivate ? m_csiBuf.substr(1) : m_csiBuf;
    std::vector<int> params;
    size_t pos = 0;
    while (pos <= paramStr.size()) {
        size_t semi = paramStr.find(';', pos);
        if (semi == std::string::npos) semi = paramStr.size();
        std::string tok = paramStr.substr(pos, semi - pos);
        params.push_back(tok.empty() ? 0 : std::atoi(tok.c_str()));
        if (semi == paramStr.size()) break;
        pos = semi + 1;
    }
    auto arg = [&](size_t idx, int def) {
        if (idx >= params.size() || params[idx] <= 0) return def;
        return params[idx];
    };

    if (isPrivate) {
        for (int p : params) {
            if (p == 25) m_cursorVisible = (finalCh == 'h');
            else if (p == 2004) m_bracketedPaste.store(finalCh == 'h', std::memory_order_release);
            else if (p == 1049 || p == 47 || p == 1047) {
                if (finalCh == 'h' && !m_altScreen) {
                    m_altBackup = m_screen;
                    m_altSaveX = m_cursorX;
                    m_altSaveY = m_cursorY;
                    m_altScreen = true;
                    m_screen.assign(m_rows, MakeBlankLine(m_cols));
                    m_cursorX = m_cursorY = 0;
                } else if (finalCh == 'l' && m_altScreen) {
                    m_screen = std::move(m_altBackup);
                    m_screen.resize(m_rows, MakeBlankLine(m_cols));
                    m_cursorX = std::clamp(m_altSaveX, 0, m_cols - 1);
                    m_cursorY = std::clamp(m_altSaveY, 0, m_rows - 1);
                    m_altScreen = false;
                }
            }
        }
        return;
    }

    switch (finalCh) {
        case 'A': m_cursorY = std::max(0, m_cursorY - arg(0, 1)); m_wrapPending = false; break;
        case 'B': m_cursorY = std::min(m_rows - 1, m_cursorY + arg(0, 1)); m_wrapPending = false; break;
        case 'C': m_cursorX = std::min(m_cols - 1, m_cursorX + arg(0, 1)); m_wrapPending = false; break;
        case 'D': m_cursorX = std::max(0, m_cursorX - arg(0, 1)); m_wrapPending = false; break;
        case 'E': m_cursorY = std::min(m_rows - 1, m_cursorY + arg(0, 1)); m_cursorX = 0; m_wrapPending = false; break;
        case 'F': m_cursorY = std::max(0, m_cursorY - arg(0, 1)); m_cursorX = 0; m_wrapPending = false; break;
        case 'G': m_cursorX = std::clamp(arg(0, 1) - 1, 0, m_cols - 1); m_wrapPending = false; break;
        case 'H':
        case 'f':
            m_cursorY = std::clamp(arg(0, 1) - 1, 0, m_rows - 1);
            m_cursorX = std::clamp(arg(1, 1) - 1, 0, m_cols - 1);
            m_wrapPending = false;
            break;
        case 'J': EraseInDisplay(params.empty() ? 0 : params[0]); break;
        case 'K': EraseInLine(params.empty() ? 0 : params[0]); break;
        case 'L': ScrollDown(m_cursorY, m_scrollBot, arg(0, 1)); break;
        case 'M': ScrollUp(m_cursorY, m_scrollBot, arg(0, 1)); break;
        case 'S': ScrollUp(m_scrollTop, m_scrollBot, arg(0, 1)); break;
        case 'T': ScrollDown(m_scrollTop, m_scrollBot, arg(0, 1)); break;
        case 'P': {
            int n = arg(0, 1);
            auto& row = m_screen[m_cursorY].cells;
            for (int c = m_cursorX; c < m_cols; c++) {
                row[c] = (c + n < m_cols) ? row[c + n] : TermCell{U' ', m_curFg, m_curBg, static_cast<uint8_t>(m_curFlags & 0x20)};
            }
            break;
        }
        case '@': {
            int n = arg(0, 1);
            auto& row = m_screen[m_cursorY].cells;
            for (int c = m_cols - 1; c >= m_cursorX; c--) {
                row[c] = (c - n >= m_cursorX) ? row[c - n] : TermCell{U' ', m_curFg, m_curBg, static_cast<uint8_t>(m_curFlags & 0x20)};
            }
            break;
        }
        case 'X': {
            int n = arg(0, 1);
            auto& row = m_screen[m_cursorY].cells;
            for (int c = m_cursorX; c < m_cols && c < m_cursorX + n; c++) {
                row[c] = TermCell{U' ', m_curFg, m_curBg, static_cast<uint8_t>(m_curFlags & 0x20)};
            }
            break;
        }
        case 'r':
            m_scrollTop = std::clamp(arg(0, 1) - 1, 0, m_rows - 1);
            m_scrollBot = std::clamp(arg(1, m_rows) - 1, m_scrollTop, m_rows - 1);
            m_cursorX = m_cursorY = 0;
            break;
        case 's': m_savedX = m_cursorX; m_savedY = m_cursorY; break;
        case 'u': m_cursorX = std::clamp(m_savedX, 0, m_cols - 1); m_cursorY = std::clamp(m_savedY, 0, m_rows - 1); break;
        case 'm': ProcessSgr(); break;
    }
}

void ConPtySession::ProcessSgr() {
    std::vector<int> p;
    size_t pos = 0;
    while (pos <= m_csiBuf.size()) {
        size_t semi = m_csiBuf.find(';', pos);
        if (semi == std::string::npos) semi = m_csiBuf.size();
        std::string tok = m_csiBuf.substr(pos, semi - pos);
        p.push_back(tok.empty() ? 0 : std::atoi(tok.c_str()));
        if (semi == m_csiBuf.size()) break;
        pos = semi + 1;
    }
    if (p.empty()) p.push_back(0);
    for (size_t i = 0; i < p.size(); i++) {
        int code = p[i];
        if (code == 0) { m_curFg = kDefaultFg; m_curBg = 0; m_curFlags = 0; }
        else if (code == 1) m_curFlags |= 0x01;
        else if (code == 2) m_curFlags |= 0x02;
        else if (code == 3) m_curFlags |= 0x04;
        else if (code == 4) m_curFlags |= 0x08;
        else if (code == 7) m_curFlags |= 0x10;
        else if (code == 22) m_curFlags &= static_cast<uint8_t>(~0x03);
        else if (code == 23) m_curFlags &= static_cast<uint8_t>(~0x04);
        else if (code == 24) m_curFlags &= static_cast<uint8_t>(~0x08);
        else if (code == 27) m_curFlags &= static_cast<uint8_t>(~0x10);
        else if (code >= 30 && code <= 37) m_curFg = kAnsi16[code - 30];
        else if (code == 39) m_curFg = kDefaultFg;
        else if (code >= 40 && code <= 47) { m_curBg = kAnsi16[code - 40]; m_curFlags |= 0x20; }
        else if (code == 49) { m_curBg = 0; m_curFlags &= static_cast<uint8_t>(~0x20); }
        else if (code >= 90 && code <= 97) m_curFg = kAnsi16[code - 90 + 8];
        else if (code >= 100 && code <= 107) { m_curBg = kAnsi16[code - 100 + 8]; m_curFlags |= 0x20; }
        else if (code == 38 && i + 2 < p.size() && p[i + 1] == 5) { m_curFg = ColorFrom256(p[i + 2]); i += 2; }
        else if (code == 48 && i + 2 < p.size() && p[i + 1] == 5) { m_curBg = ColorFrom256(p[i + 2]); m_curFlags |= 0x20; i += 2; }
        else if (code == 38 && i + 4 < p.size() && p[i + 1] == 2) {
            m_curFg = (std::clamp(p[i + 2], 0, 255) << 16) | (std::clamp(p[i + 3], 0, 255) << 8) | std::clamp(p[i + 4], 0, 255);
            i += 4;
        } else if (code == 48 && i + 4 < p.size() && p[i + 1] == 2) {
            m_curBg = (std::clamp(p[i + 2], 0, 255) << 16) | (std::clamp(p[i + 3], 0, 255) << 8) | std::clamp(p[i + 4], 0, 255);
            m_curFlags |= 0x20;
            i += 4;
        }
    }
}

}  // namespace macterm
