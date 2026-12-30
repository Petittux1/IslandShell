#include "wechat_uia_reader.h"

#include <windows.h>
#include <oleauto.h>
#include <shlwapi.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace wechat_uia {
namespace {

constexpr GUID kCLSID_CUIAutomation8 = {
    0xe22ad333, 0xb25f, 0x460c, {0x83, 0xd0, 0x05, 0x81, 0x10, 0x73, 0x95, 0xc9}};
constexpr GUID kCLSID_CUIAutomation = {
    0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};
constexpr GUID kIID_IUIAutomation = {
    0x30cbe57d, 0xd9d0, 0x452a, {0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee}};
constexpr GUID kIID_IUIAutomation2 = {
    0x34723aff, 0x0c9d, 0x49d0, {0x98, 0x96, 0x7a, 0xb5, 0x2d, 0xf8, 0xcd, 0x8a}};

constexpr LONG kControlTypeList = 50008;      // UIA_ListControlTypeId
constexpr LONG kControlTypeListItem = 50007;  // UIA_ListItemControlTypeId
constexpr LONG kControlTypeText = 50020;      // UIA_TextControlTypeId
constexpr PROPERTYID kPropControlType = 30003;  // UIA_ControlTypePropertyId
constexpr LPARAM kUiaRootObjectId = -25;

struct SessionRow {
    std::wstring sender;
    std::wstring preview;
    bool hasUnread = false;
};

struct SnapshotEntry {
    std::wstring sender;
    std::wstring preview;
};

SRWLOCK g_snapLock = SRWLOCK_INIT;
std::vector<SnapshotEntry> g_prevSnapshot;

struct ComGuard {
    bool init = false;
    ComGuard() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        init = (hr == S_OK || hr == S_FALSE);
    }
    ~ComGuard() {
        if (init) CoUninitialize();
    }
};

std::wstring Trim(std::wstring s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<WCHAR>(ch - L'A' + L'a');
    }
    return s;
}

std::wstring BstrToWstr(BSTR b) {
    if (!b) return {};
    return std::wstring(b, SysStringLen(b));
}

bool ContainsAny(const std::wstring& hay, std::initializer_list<PCWSTR> needles) {
    for (PCWSTR n : needles) {
        if (hay.find(n) != std::wstring::npos) return true;
    }
    return false;
}

bool IsNoiseRow(const std::wstring& text) {
    if (text.empty()) return true;
    return ContainsAny(text, {
        L"\u6298\u53e0\u7684\u7fa4\u804a",     // 折叠的群聊
        L"\u6298\u53e0\u7f6e\u9876\u804a\u5929", // 折叠置顶聊天
        L"\u670d\u52a1\u53f7",                 // 服务号
        L"\u8ba2\u9605\u53f7",                 // 订阅号
        L"\u817e\u8baf\u65b0\u95fb",           // 腾讯新闻
    });
}

bool LooksLikeTimestamp(const std::wstring& s) {
    const std::wstring t = Trim(s);
    if (t.empty()) return false;
    // HH:MM
    if (t.size() == 5 && t[2] == L':' &&
        iswdigit(t[0]) && iswdigit(t[1]) && iswdigit(t[3]) && iswdigit(t[4])) {
        return true;
    }
    // MM/DD or YYYY/MM/DD or YY/MM/DD
    if (t.find(L'/') != std::wstring::npos && t.size() <= 10) {
        bool allDate = true;
        for (WCHAR c : t) {
            if (!iswdigit(c) && c != L'/') { allDate = false; break; }
        }
        if (allDate) return true;
    }
    if (t == L"\u6628\u5929" || t == L"\u524d\u5929" || t == L"Yesterday") return true;
    if (t.rfind(L"\u661f\u671f", 0) == 0 && t.size() <= 4) return true;
    return false;
}

bool IsUnreadMarkerLine(const std::wstring& s) {
    const std::wstring low = ToLower(Trim(s));
    if (low.empty()) return false;
    if (ContainsAny(low, {L"\u6761\u672a\u8bfb", L"\u6761\u65b0\u6d88\u606f", L"unread", L"\u65b0\u6d88\u606f"})) {
        return true;
    }
    // Pure bracketed badge like "[2]" or "[3条]"
    if (low.size() >= 3 && low.front() == L'[' && low.back() == L']') {
        if (ContainsAny(low, {L"\u6761", L"msg"})) return true;
        bool allDig = true;
        for (size_t i = 1; i + 1 < low.size(); ++i) {
            if (!iswdigit(low[i])) { allDig = false; break; }
        }
        if (allDig) return true;
    }
    return false;
}

std::wstring StripLeadingUnreadBadge(std::wstring s) {
    s = Trim(s);
    // Strip leading "[N条]" or "[N]"
    while (!s.empty() && s.front() == L'[') {
        const size_t close = s.find(L']');
        if (close == std::wstring::npos || close > 8) break;
        const std::wstring inside = s.substr(1, close - 1);
        const bool isBadge =
            inside.find(L"\u6761") != std::wstring::npos ||
            std::all_of(inside.begin(), inside.end(), [](WCHAR c) { return iswdigit(c) || c == L'+'; });
        if (!isBadge) break;
        s = Trim(s.substr(close + 1));
    }
    return s;
}

bool IsMutedMarker(const std::wstring& s) {
    const std::wstring t = Trim(s);
    return t == L"\u6d88\u606f\u514d\u6253\u6270" || t == L"Muted" || t == L"Do not disturb";
}

bool ParseSessionText(const std::vector<std::wstring>& rawParts, SessionRow& out) {
    std::vector<std::wstring> parts;
    parts.reserve(rawParts.size());
    bool unread = false;

    for (const auto& raw : rawParts) {
        size_t pos = 0;
        while (pos <= raw.size()) {
            size_t nl = raw.find(L'\n', pos);
            if (nl == std::wstring::npos) nl = raw.size();
            std::wstring line = Trim(raw.substr(pos, nl - pos));
            pos = nl + 1;
            if (line.empty()) continue;
            if (IsUnreadMarkerLine(line)) {
                unread = true;
                continue;
            }
            if (IsMutedMarker(line)) continue;
            if (LooksLikeTimestamp(line)) continue;
            // Some Qt layouts embed unread count right before message preview
            if (line.find(L"\u6761\u672a\u8bfb") != std::wstring::npos ||
                line.find(L"\u6761\u65b0\u6d88\u606f") != std::wstring::npos) {
                unread = true;
            }
            std::wstring cleaned = StripLeadingUnreadBadge(line);
            if (cleaned.size() != line.size()) {
                unread = true;
            }
            if (!cleaned.empty()) {
                parts.push_back(std::move(cleaned));
            }
        }
    }

    if (parts.empty()) return false;
    // Strip trailing pure numeric unread count pill if present
    while (parts.size() >= 2 && parts.back().size() <= 4 &&
           std::all_of(parts.back().begin(), parts.back().end(), iswdigit)) {
        unread = true;
        parts.pop_back();
    }
    if (parts.empty()) return false;

    out.sender = parts[0];
    if (IsNoiseRow(out.sender)) return false;

    if (parts.size() >= 2) {
        std::wstring msg;
        for (size_t i = 1; i < parts.size(); ++i) {
            if (!msg.empty()) msg += L" ";
            msg += parts[i];
        }
        out.preview = Trim(msg);
    }
    // Single-line combined format like "Alice 你好"
    if (out.preview.empty()) {
        const size_t sp = out.sender.find(L' ');
        if (sp != std::wstring::npos && sp > 0 && sp + 1 < out.sender.size()) {
            out.preview = Trim(out.sender.substr(sp + 1));
            out.sender = Trim(out.sender.substr(0, sp));
        }
    }
    if (IsNoiseRow(out.preview)) out.preview.clear();
    out.hasUnread = unread;
    return !out.sender.empty();
}

struct WindowCandidate {
    HWND hwnd = nullptr;
    int score = -1;
    RECT rc{};
};

struct EnumCtx {
    std::vector<WindowCandidate> candidates;
};

bool IsWeChatProcess(DWORD pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    WCHAR path[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(path);
    bool match = false;
    if (QueryFullProcessImageNameW(h, 0, path, &len) && len > 0) {
        PCWSTR base = PathFindFileNameW(path);
        if (base && (_wcsicmp(base, L"Weixin.exe") == 0 || _wcsicmp(base, L"WeChat.exe") == 0)) {
            match = true;
        }
    }
    CloseHandle(h);
    return match;
}

BOOL CALLBACK EnumWeChatWindowsProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!IsWeChatProcess(pid)) return TRUE;

    WCHAR cls[128]{};
    WCHAR title[128]{};
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));

    RECT rc{};
    GetWindowRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const bool visible = IsWindowVisible(hwnd) != FALSE;
    const bool iconic = IsIconic(hwnd) != FALSE;

    const bool isMainClass =
        wcsstr(cls, L"WeChatMainWndForPC") != nullptr ||
        wcsstr(cls, L"mmui::") != nullptr ||
        wcsstr(cls, L"Qt51514QWindowIcon") != nullptr;
    const bool isMainTitle =
        _wcsicmp(title, L"WeChat") == 0 ||
        _wcsicmp(title, L"Weixin") == 0 ||
        wcscmp(title, L"\u5fae\u4fe1") == 0;

    if (!isMainClass && !isMainTitle) return TRUE;
    if (!iconic && (w < 160 || h < 120)) return TRUE;

    int score = 0;
    if (w >= 400 && h >= 300) score += 50;
    if (visible) score += 30;
    if (iconic) score += 20;
    if (wcsstr(cls, L"WeChatMainWndForPC") || wcsstr(cls, L"mmui::")) score += 20;
    if (_wcsicmp(title, L"WeChat") == 0 || wcscmp(title, L"\u5fae\u4fe1") == 0) score += 10;

    ctx->candidates.push_back({hwnd, score, rc});
    return TRUE;
}

ComPtr<IUIAutomationCondition> MakeControlTypeCond(IUIAutomation* uia, LONG controlType) {
    VARIANT v{};
    v.vt = VT_I4;
    v.lVal = controlType;
    ComPtr<IUIAutomationCondition> cond;
    uia->CreatePropertyCondition(kPropControlType, v, &cond);
    return cond;
}

void AppendChildTexts(IUIAutomation* uia, IUIAutomationElement* item, std::vector<std::wstring>& out) {
    auto textCond = MakeControlTypeCond(uia, kControlTypeText);
    if (!textCond) return;
    ComPtr<IUIAutomationElementArray> texts;
    if (FAILED(item->FindAll(TreeScope_Descendants, textCond.Get(), &texts)) || !texts) return;
    int count = 0;
    texts->get_Length(&count);
    const int limit = std::min(count, 6);
    for (int i = 0; i < limit; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (SUCCEEDED(texts->GetElement(i, &el)) && el) {
            BSTR b = nullptr;
            if (SUCCEEDED(el->get_CurrentName(&b)) && b) {
                std::wstring t = Trim(BstrToWstr(b));
                SysFreeString(b);
                if (!t.empty()) out.push_back(std::move(t));
            }
        }
    }
}

std::vector<SessionRow> ReadSessionRows(IUIAutomation* uia, HWND hwnd, const RECT& winRc) {
    std::vector<SessionRow> rows;
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(hwnd, &root)) || !root) return rows;

    auto listCond = MakeControlTypeCond(uia, kControlTypeList);
    auto itemCond = MakeControlTypeCond(uia, kControlTypeListItem);
    if (!listCond || !itemCond) return rows;

    ComPtr<IUIAutomationElementArray> items;
    // 1. Prefer the explicit Chats/会话 list control
    ComPtr<IUIAutomationElementArray> lists;
    if (SUCCEEDED(root->FindAll(TreeScope_Descendants, listCond.Get(), &lists)) && lists) {
        int listCount = 0;
        lists->get_Length(&listCount);
        for (int i = 0; i < std::min(listCount, 12); ++i) {
            ComPtr<IUIAutomationElement> listEl;
            if (FAILED(lists->GetElement(i, &listEl)) || !listEl) continue;
            BSTR nameB = nullptr, clsB = nullptr;
            listEl->get_CurrentName(&nameB);
            listEl->get_CurrentClassName(&clsB);
            const std::wstring name = ToLower(BstrToWstr(nameB));
            const std::wstring cls = BstrToWstr(clsB);
            if (nameB) SysFreeString(nameB);
            if (clsB) SysFreeString(clsB);
            if (ContainsAny(name, {L"\u4f1a\u8bdd", L"chats", L"chat", L"session"}) ||
                cls.find(L"ChatSession") != std::wstring::npos) {
                listEl->FindAll(TreeScope_Children, itemCond.Get(), &items);
                if (items) {
                    int n = 0;
                    items->get_Length(&n);
                    if (n > 0) break;
                    items.Reset();
                }
            }
        }
    }

    // 2. Fallback: scan descendant ListItems in left session pane
    bool filterPane = false;
    if (!items) {
        if (FAILED(root->FindAll(TreeScope_Descendants, itemCond.Get(), &items)) || !items) {
            return rows;
        }
        filterPane = true;
    }

    int itemCount = 0;
    items->get_Length(&itemCount);
    const int scanMax = std::min(itemCount, filterPane ? 40 : 20);
    for (int i = 0; i < scanMax && rows.size() < 20; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(items->GetElement(i, &el)) || !el) continue;

        if (filterPane) {
            BSTR clsB = nullptr;
            el->get_CurrentClassName(&clsB);
            const std::wstring cls = BstrToWstr(clsB);
            if (clsB) SysFreeString(clsB);
            const bool isChatCell = (cls.find(L"ChatSession") != std::wstring::npos);
            if (!isChatCell) {
                RECT itemRc{};
                if (SUCCEEDED(el->get_CurrentBoundingRectangle(&itemRc)) &&
                    (itemRc.right > itemRc.left)) {
                    if (itemRc.left > winRc.left + 420) continue;
                }
            }
        }

        std::vector<std::wstring> rawParts;
        BSTR nameB = nullptr;
        if (SUCCEEDED(el->get_CurrentName(&nameB)) && nameB) {
            std::wstring n = Trim(BstrToWstr(nameB));
            SysFreeString(nameB);
            if (!n.empty()) rawParts.push_back(std::move(n));
        }
        if (rawParts.empty() || rawParts[0].find(L'\n') == std::wstring::npos) {
            AppendChildTexts(uia, el.Get(), rawParts);
        }

        SessionRow row;
        if (ParseSessionText(rawParts, row)) {
            rows.push_back(std::move(row));
        }
    }

    return rows;
}

}  // namespace

UnreadPreview ReadLatestUnread(const std::wstring& /*programPath*/) {
    UnreadPreview result;
    ComGuard com;

    EnumCtx ctx;
    EnumWindows(EnumWeChatWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.candidates.empty()) return result;

    std::sort(ctx.candidates.begin(), ctx.candidates.end(),
              [](const WindowCandidate& a, const WindowCandidate& b) {
                  return a.score > b.score;
              });

    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(kCLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                kIID_IUIAutomation, reinterpret_cast<void**>(uia.GetAddressOf())))) {
        CoCreateInstance(kCLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                         kIID_IUIAutomation, reinterpret_cast<void**>(uia.GetAddressOf()));
    }
    if (!uia) return result;

    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia->QueryInterface(kIID_IUIAutomation2,
                                      reinterpret_cast<void**>(uia2.GetAddressOf()))) && uia2) {
        uia2->put_ConnectionTimeout(600);
        uia2->put_TransactionTimeout(800);
    }

    std::vector<SessionRow> rows;
    const size_t maxTry = std::min<size_t>(ctx.candidates.size(), 3);
    for (size_t i = 0; i < maxTry; ++i) {
        const auto& cand = ctx.candidates[i];
        DWORD_PTR msgRes = 0;
        SendMessageTimeoutW(cand.hwnd, WM_GETOBJECT, 0, static_cast<LPARAM>(kUiaRootObjectId),
                            SMTO_ABORTIFHUNG, 150, &msgRes);
        rows = ReadSessionRows(uia.Get(), cand.hwnd, cand.rc);
        if (!rows.empty()) break;
    }
    if (rows.empty()) return result;

    std::vector<SnapshotEntry> prev;
    AcquireSRWLockShared(&g_snapLock);
    prev = g_prevSnapshot;
    ReleaseSRWLockShared(&g_snapLock);

    auto changedSincePrev = [&](const SessionRow& r) -> bool {
        if (prev.empty()) return false;
        for (const auto& p : prev) {
            if (p.sender == r.sender) return p.preview != r.preview;
        }
        return true;  // Brand new session at top of list
    };

    const SessionRow* picked = nullptr;
    // Priority 1: unread row whose preview changed
    for (const auto& r : rows) {
        if (r.hasUnread && changedSincePrev(r)) { picked = &r; break; }
    }
    // Priority 1b: first unread row overall
    if (!picked) {
        for (const auto& r : rows) {
            if (r.hasUnread) { picked = &r; break; }
        }
    }
    // Priority 2: any row whose preview changed since last snapshot
    if (!picked) {
        for (const auto& r : rows) {
            if (changedSincePrev(r)) { picked = &r; break; }
        }
    }
    // Priority 3: first read after startup when WeChat doesn't expose an explicit
    // unread badge string in the ListItem Name — WeChat sorts the latest active
    // conversation to the top of the session list.
    if (!picked && prev.empty() && !rows.empty()) {
        picked = &rows[0];
    }

    std::vector<SnapshotEntry> next;
    next.reserve(rows.size());
    for (const auto& r : rows) {
        next.push_back({r.sender, r.preview});
    }
    AcquireSRWLockExclusive(&g_snapLock);
    g_prevSnapshot = std::move(next);
    ReleaseSRWLockExclusive(&g_snapLock);

    if (picked) {
        result.sender = picked->sender;
        result.message = picked->preview;
        result.ok = (!result.sender.empty() || !result.message.empty());
    }
    return result;
}

}  // namespace wechat_uia
