#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace macterm {

inline constexpr UINT WM_APP_TERM_DIRTY = WM_APP + 510;
inline constexpr UINT WM_APP_TERM_TITLE = WM_APP + 511;
inline constexpr UINT WM_APP_TERM_EXITED = WM_APP + 512;
inline constexpr UINT WM_APP_TERM_PASTE = WM_APP + 513;  // wp = session, lp = new std::wstring

enum class ShellKind {
    PowerShell5 = 0,
    PowerShell7 = 1,
    Cmd = 2,
};

struct TermCell {
    char32_t ch = U' ';
    uint32_t fg = 0xE6E9F0;
    uint32_t bg = 0;         // 0 = transparent default
    uint8_t flags = 0;       // bit0=bold, bit1=dim, bit2=italic, bit3=underline, bit4=inverse, bit5=hasBg, bit6=wideLead, bit7=wideTrail
};

struct TermLine {
    std::vector<TermCell> cells;
};

struct TermSnapshot {
    int cols = 80;
    int rows = 24;
    int cursorX = 0;
    int cursorY = 0;
    bool cursorVisible = true;
    bool bracketedPaste = false;
    bool altScreen = false;
    int scrollbackCount = 0;
    std::vector<TermLine> lines;  // scrollback + visible rows
};

// Native Windows ConPTY session with VT100/ANSI/256-color/TrueColor/CJK wide-char parser.
class ConPtySession {
public:
    ConPtySession() = default;
    ~ConPtySession();

    ConPtySession(const ConPtySession&) = delete;
    ConPtySession& operator=(const ConPtySession&) = delete;

    bool Start(HWND notifyWnd, ShellKind shell, const std::wstring& cwd, int cols, int rows);
    void Close();
    bool IsAlive() const { return m_alive.load(std::memory_order_acquire); }
    ShellKind Shell() const { return m_shell; }

    void WriteUtf8(std::string_view utf8);
    void WriteWide(const std::wstring& text);
    void Resize(int cols, int rows);

    void CopySnapshot(TermSnapshot& out, int maxScrollbackView = 5000);
    std::wstring Title() const;
    bool BracketedPaste() const { return m_bracketedPaste.load(std::memory_order_acquire); }

private:
    void ReaderLoop();
    void FeedBytes(const char* data, size_t len);
    void FeedCodepoint(char32_t cp);
    void ProcessCsi(char finalCh);
    void ProcessSgr();
    void PutChar(char32_t cp);
    void LineFeed();
    void ScrollUp(int top, int bot, int lines);
    void ScrollDown(int top, int bot, int lines);
    void EraseInDisplay(int mode);
    void EraseInLine(int mode);
    void NotifyDirty();
    void NotifyExited();

    HANDLE m_procWait = nullptr;
    HWND m_notifyWnd = nullptr;
    ShellKind m_shell = ShellKind::PowerShell5;
    void* m_hpc = nullptr;
    HANDLE m_inWrite = nullptr;
    HANDLE m_outRead = nullptr;
    HANDLE m_proc = nullptr;
    std::thread m_reader;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_alive{false};
    std::atomic<bool> m_dirtyPosted{false};
    std::atomic<bool> m_bracketedPaste{false};

    mutable std::mutex m_mu;
    int m_cols = 80;
    int m_rows = 24;
    int m_cursorX = 0;
    int m_cursorY = 0;
    int m_savedX = 0;
    int m_savedY = 0;
    int m_scrollTop = 0;
    int m_scrollBot = 23;
    bool m_cursorVisible = true;
    bool m_altScreen = false;
    bool m_wrapPending = false;

    uint32_t m_curFg = 0xE6E9F0;
    uint32_t m_curBg = 0;
    uint8_t m_curFlags = 0;

    std::vector<TermLine> m_scrollback;
    std::vector<TermLine> m_screen;
    std::vector<TermLine> m_altBackup;
    int m_altSaveX = 0;
    int m_altSaveY = 0;
    std::wstring m_title;

    // UTF-8 & VT parser state
    enum class ParseState { Ground, Esc, Csi, Osc, OscEsc };
    ParseState m_state = ParseState::Ground;
    std::string m_csiBuf;
    std::string m_oscBuf;
    std::string m_utf8Buf;
};

std::wstring FindPowerShell7Path();

// Newlines become Enter (a raw CRLF leaves PowerShell at ">>"); ESC is dropped so a
// clipboard cannot close bracketed paste and run commands.
inline std::wstring SanitizePaste(std::wstring_view in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == L'\x1b' || (in[i] == L'\n' && i > 0 && in[i - 1] == L'\r')) continue;
        out += in[i] == L'\n' ? L'\r' : in[i];
    }
    return out;
}

}  // namespace macterm
