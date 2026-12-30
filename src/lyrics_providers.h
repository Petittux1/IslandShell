#pragma once

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lyricsprov {

enum class LyricSource : int {
    None = 0,
    Lrclib = 1,
    QQMusic = 2,
    NetEase = 3,
};

struct ProviderResult {
    bool reached = false;       // true if HTTP answered (even if song not found)
    bool found = false;
    bool instrumental = false;
    LyricSource source = LyricSource::None;
    std::wstring lrc;           // raw LRC text (HTML entities decoded)
};

// Lightweight cancel handle compatible with Island Core's HttpsCancel layout
// when invoked from standalone tools; inside island_core we pass callbacks.
struct RawCancel {
    SRWLOCK* lock = nullptr;
    bool* canceled = nullptr;
    HINTERNET* activeReq = nullptr;
};

inline std::string ToUtf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

inline std::wstring FromUtf8(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), n);
    return out;
}

inline std::wstring UrlEncodeW(std::wstring_view text) {
    const std::string utf8 = ToUtf8(text);
    std::wstring out;
    out.reserve(utf8.size() * 2);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            wchar_t hex[4]{};
            swprintf_s(hex, L"%%%02X", c);
            out += hex;
        }
    }
    return out;
}

inline std::string JsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

inline std::string Base64DecodeStr(std::string_view in) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve((in.size() * 3) / 4);
    int acc = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=' || c == '\0') break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        int d = val(c);
        if (d < 0) return {};
        acc = (acc << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

inline std::wstring DecodeHtmlEntities(std::wstring_view in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        if (in[i] == L'&') {
            const size_t semi = in.find(L';', i + 1);
            if (semi != std::wstring_view::npos && semi - i <= 10) {
                const std::wstring_view ent = in.substr(i + 1, semi - i - 1);
                if (ent == L"apos" || ent == L"#39" || ent == L"#039") {
                    out.push_back(L'\''); i = semi + 1; continue;
                }
                if (ent == L"quot" || ent == L"#34") {
                    out.push_back(L'"'); i = semi + 1; continue;
                }
                if (ent == L"amp" || ent == L"#38") {
                    out.push_back(L'&'); i = semi + 1; continue;
                }
                if (ent == L"lt" || ent == L"#60") {
                    out.push_back(L'<'); i = semi + 1; continue;
                }
                if (ent == L"gt" || ent == L"#62") {
                    out.push_back(L'>'); i = semi + 1; continue;
                }
                if (ent == L"nbsp" || ent == L"#160") {
                    out.push_back(L' '); i = semi + 1; continue;
                }
                if (ent.size() >= 2 && ent[0] == L'#') {
                    unsigned long cp = 0;
                    bool ok = true;
                    if (ent[1] == L'x' || ent[1] == L'X') {
                        for (size_t k = 2; k < ent.size(); k++) {
                            wchar_t ch = ent[k];
                            cp <<= 4;
                            if (ch >= L'0' && ch <= L'9') cp |= static_cast<unsigned long>(ch - L'0');
                            else if (ch >= L'a' && ch <= L'f') cp |= static_cast<unsigned long>(10 + ch - L'a');
                            else if (ch >= L'A' && ch <= L'F') cp |= static_cast<unsigned long>(10 + ch - L'A');
                            else { ok = false; break; }
                        }
                    } else {
                        for (size_t k = 1; k < ent.size(); k++) {
                            wchar_t ch = ent[k];
                            if (ch >= L'0' && ch <= L'9') cp = cp * 10 + static_cast<unsigned long>(ch - L'0');
                            else { ok = false; break; }
                        }
                    }
                    if (ok && cp > 0 && cp <= 0xFFFFul) {
                        out.push_back(static_cast<wchar_t>(cp));
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out.push_back(in[i++]);
    }
    return out;
}

inline double ExtractLrcOffsetSec(std::wstring_view lrc) {
    size_t pos = 0;
    while (pos < lrc.size()) {
        size_t eol = lrc.find(L'\n', pos);
        if (eol == std::wstring_view::npos) eol = lrc.size();
        std::wstring_view line = lrc.substr(pos, eol - pos);
        if (line.size() > 9 &&
            line[0] == L'[' &&
            _wcsnicmp(std::wstring(line.substr(1, 7)).c_str(), L"offset:", 7) == 0) {
            const size_t close = line.find(L']', 8);
            if (close != std::wstring_view::npos) {
                const std::wstring val(line.substr(8, close - 8));
                wchar_t* end = nullptr;
                const long ms = std::wcstol(val.c_str(), &end, 10);
                if (end != val.c_str() && std::labs(ms) <= 60000L) {
                    return static_cast<double>(ms) / 1000.0;
                }
            }
        }
        pos = (eol < lrc.size()) ? (eol + 1) : lrc.size();
    }
    return 0.0;
}

inline bool HasCjkChar(std::wstring_view s) {
    for (wchar_t c : s) {
        if (c >= 0x2E80) return true;
    }
    return false;
}

inline std::wstring NormalizeFolded(std::wstring_view s) {
    if (s.empty()) return {};
    // 1. Traditional -> Simplified Chinese (e.g. 米津玄師 -> 米津玄师)
    std::wstring simp(s);
    const int simpLen = LCMapStringEx(
        LOCALE_NAME_INVARIANT, LCMAP_SIMPLIFIED_CHINESE,
        s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr, 0);
    if (simpLen > 0) {
        simp.assign(static_cast<size_t>(simpLen), L'\0');
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_SIMPLIFIED_CHINESE,
                          s.data(), static_cast<int>(s.size()),
                          simp.data(), simpLen, nullptr, nullptr, 0) <= 0) {
            simp.assign(s);
        }
    }
    // 2. Decompose Latin diacritics (e.g. ROSÉ -> ROSE, Dernière -> Derniere)
    std::wstring decomp(simp);
    const int foldLen = FoldStringW(MAP_COMPOSITE, simp.data(),
                                    static_cast<int>(simp.size()), nullptr, 0);
    if (foldLen > 0) {
        decomp.assign(static_cast<size_t>(foldLen), L'\0');
        if (FoldStringW(MAP_COMPOSITE, simp.data(),
                        static_cast<int>(simp.size()), decomp.data(), foldLen) <= 0) {
            decomp = std::move(simp);
        }
    }
    std::wstring out;
    out.reserve(decomp.size());
    for (wchar_t c : decomp) {
        // Strip combining diacritical marks
        if (c >= 0x0300 && c <= 0x036F) continue;
        if (c >= L'A' && c <= L'Z') {
            out.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
        } else if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c >= 0xC0) {
            // Keep CJK / kana / hangul / accented Latin, strip ASCII/fullwidth punctuation & spaces
            if (c == 0x3000 || (c >= 0x3001 && c <= 0x303F) ||
                (c >= 0xFF00 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20) ||
                (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65) ||
                c == 0x00B7 || c == 0x2014 || c == 0x2022) {
                continue;
            }
            out.push_back(c);
        }
    }
    return out;
}

inline std::wstring CleanQueryTitle(std::wstring_view title) {
    size_t cut = title.size();
    for (PCWSTR mark : {L" - ", L" (", L" [", L" feat.", L" ft.",
                        L"\uFF08", L"\u3010", L" \u2014 ", L" \u2022 "}) {
        const size_t at = title.find(mark);
        if (at != std::wstring_view::npos && at > 0) {
            cut = std::min(cut, at);
        }
    }
    std::wstring_view trimmed = title.substr(0, cut);
    while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.remove_suffix(1);
    if (trimmed.empty()) {
        trimmed = title;
        while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.remove_prefix(1);
        while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.remove_suffix(1);
    }
    return std::wstring(trimmed);
}

inline std::wstring FirstArtistQuery(std::wstring_view artist) {
    std::wstring s(artist);
    for (PCWSTR albumSep : {L" \u2014 ", L" \u2022 "}) {
        if (const size_t at = s.find(albumSep); at != std::wstring::npos) {
            s.resize(at);
        }
    }
    constexpr std::wstring_view kTopic = L" - Topic";
    if (s.size() > kTopic.size() && s.substr(s.size() - kTopic.size()) == kTopic) {
        s.resize(s.size() - kTopic.size());
    }
    size_t cut = s.size();
    for (PCWSTR sep : {L"/", L",", L";", L"\u3001", L"\uFF0C", L"\uFF1B",
                       L" feat. ", L" feat ", L" ft. ", L" & "}) {
        const size_t at = s.find(sep);
        if (at != std::wstring::npos && at > 0) {
            cut = std::min(cut, at);
        }
    }
    std::wstring_view trimmed(s.data(), cut);
    while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.remove_suffix(1);
    return std::wstring(trimmed);
}

inline std::wstring CleanBareTitle(std::wstring_view title) {
    size_t cut = title.size();
    for (PCWSTR mark : {L" - ", L" (", L" [", L" feat.", L" ft.",
                        L"\uFF08", L"\u3010", L"\u300A", L" \u2014 ", L" \u2022 "}) {
        const size_t at = title.find(mark);
        if (at != std::wstring_view::npos && at > 0) {
            cut = std::min(cut, at);
        }
    }
    // Trim leading spaces
    std::wstring_view trimmed = title.substr(0, cut);
    while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.remove_suffix(1);
    return NormalizeFolded(trimmed);
}

inline std::vector<std::wstring> SplitArtists(std::wstring_view artist) {
    std::wstring s(artist);
    // Strip album suffixes from Apple Music / YouTube Music
    for (PCWSTR albumSep : {L" \u2014 ", L" \u2022 "}) {
        if (const size_t at = s.find(albumSep); at != std::wstring::npos) {
            s.resize(at);
        }
    }
    constexpr std::wstring_view kTopic = L" - Topic";
    if (s.size() > kTopic.size() && s.substr(s.size() - kTopic.size()) == kTopic) {
        s.resize(s.size() - kTopic.size());
    }
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    for (PCWSTR sep : {L" feat. ", L" feat ", L" ft. ", L" & ", L" x ",
                       L" and ", L",", L";", L"/", L"\u3001", L"\uFF0C", L"\uFF1B"}) {
        const size_t sl = wcslen(sep);
        size_t pos = 0;
        while ((pos = s.find(sep, pos)) != std::wstring::npos) {
            s.replace(pos, sl, L"\n");
            pos += 1;
        }
    }
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(L'\n', start);
        if (end == std::wstring::npos) end = s.size();
        std::wstring f = NormalizeFolded(std::wstring_view(s).substr(start, end - start));
        if (!f.empty()) parts.push_back(std::move(f));
        if (end == s.size()) break;
        start = end + 1;
    }
    return parts;
}

inline bool MatchTrack(std::wstring_view candTitle,
                       std::wstring_view candArtists,
                       double candDurSec,
                       std::wstring_view reqTitle,
                       std::wstring_view reqArtist,
                       double reqDurSec) {
    const std::wstring rtFull = NormalizeFolded(reqTitle);
    const std::wstring rtBare = CleanBareTitle(reqTitle);
    const std::wstring ctFull = NormalizeFolded(candTitle);
    const std::wstring ctBare = CleanBareTitle(candTitle);
    if (rtFull.empty() || ctFull.empty()) return false;

    bool titleOk = (ctFull == rtFull) || (!rtBare.empty() && !ctBare.empty() && ctBare == rtBare);
    if (!titleOk && !rtBare.empty() && !ctBare.empty()) {
        // Bilingual titles (e.g. "雨未至 Yu Wei Zhi" vs "雨未至")
        const std::wstring& sh = (rtBare.size() <= ctBare.size()) ? rtBare : ctBare;
        const std::wstring& lg = (rtBare.size() <= ctBare.size()) ? ctBare : rtBare;
        const size_t minSub = HasCjkChar(sh) ? 2 : 4;
        if (sh.size() >= minSub && lg.find(sh) != std::wstring::npos) {
            // Require duration closeness when both durations are known to avoid wrong songs
            if (reqDurSec <= 0.0 || candDurSec <= 0.0 || std::fabs(candDurSec - reqDurSec) <= 8.0) {
                titleOk = true;
            }
        }
    }
    if (!titleOk) return false;

    const auto reqParts = SplitArtists(reqArtist);
    const auto candParts = SplitArtists(candArtists);
    bool artistOk = false;
    const std::wstring raFull = NormalizeFolded(reqArtist);
    const std::wstring caFull = NormalizeFolded(candArtists);
    if (!raFull.empty() && raFull == caFull) {
        artistOk = true;
    }
    for (const auto& rp : reqParts) {
        if (artistOk) break;
        for (const auto& cp : candParts) {
            if (rp == cp) { artistOk = true; break; }
            const size_t minLen = std::min(rp.size(), cp.size());
            const size_t reqMin = (HasCjkChar(rp) || HasCjkChar(cp)) ? 2 : 3;
            if (minLen >= reqMin &&
                (cp.find(rp) != std::wstring::npos || rp.find(cp) != std::wstring::npos)) {
                artistOk = true;
                break;
            }
        }
    }
    // Cross-script alias fallback (e.g. English vs Chinese artist name) when bare title & duration match tightly
    if (!artistOk && !rtBare.empty() && ctBare == rtBare &&
        rtBare.size() >= (HasCjkChar(rtBare) ? 2 : 4) &&
        reqDurSec > 0.0 && candDurSec > 0.0 && std::fabs(candDurSec - reqDurSec) <= 3.0) {
        artistOk = true;
    }
    if (!artistOk) return false;

    const bool durOk = (reqDurSec <= 0.0 || candDurSec <= 0.0 ||
                        std::fabs(candDurSec - reqDurSec) <= 12.0);
    return durOk;
}

inline bool HttpRequestRaw(PCWSTR method,
                           const std::wstring& url,
                           const std::wstring& extraHeaders,
                           std::string_view postBodyUtf8,
                           std::vector<BYTE>* outBytes,
                           size_t maxSize,
                           DWORD timeoutMs,
                           const std::atomic<bool>* stop,
                           RawCancel* cancel,
                           DWORD* outStatus = nullptr) {
    if (outStatus) *outStatus = 0;
    if (stop && *stop) return false;

    URL_COMPONENTS parts{sizeof(parts)};
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || !parts.lpszHostName) {
        return false;
    }
    const bool isHttps = (parts.nScheme == INTERNET_SCHEME_HTTPS);
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = parts.lpszUrlPath
        ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength + parts.dwExtraInfoLength)
        : std::wstring(L"/");

    HINTERNET session = WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET conn = session ? WinHttpConnect(session, host.c_str(), parts.nPort, 0) : nullptr;
    HINTERNET req = conn
        ? WinHttpOpenRequest(conn, method, path.c_str(), nullptr,
                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             isHttps ? WINHTTP_FLAG_SECURE : 0)
        : nullptr;
    if (!req) {
        if (conn) WinHttpCloseHandle(conn);
        if (session) WinHttpCloseHandle(session);
        return false;
    }

    if (cancel && cancel->lock && cancel->canceled && cancel->activeReq) {
        AcquireSRWLockExclusive(cancel->lock);
        if (*cancel->canceled) {
            WinHttpCloseHandle(req);
            req = nullptr;
        } else {
            *cancel->activeReq = req;
        }
        ReleaseSRWLockExclusive(cancel->lock);
    }

    bool ok = false;
    if (req) {
        WinHttpSetTimeouts(req, 1500, 1800, 1800, static_cast<int>(timeoutMs));
        LPVOID bodyPtr = postBodyUtf8.empty() ? WINHTTP_NO_REQUEST_DATA
                                              : const_cast<char*>(postBodyUtf8.data());
        const DWORD bodyLen = static_cast<DWORD>(postBodyUtf8.size());
        LPCWSTR hdrPtr = extraHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extraHeaders.c_str();
        const DWORD hdrLen = extraHeaders.empty() ? 0 : static_cast<DWORD>(extraHeaders.size());

        DWORD status = 0;
        DWORD statusSz = sizeof(status);
        if (WinHttpSendRequest(req, hdrPtr, hdrLen, bodyPtr, bodyLen, bodyLen, 0) &&
            WinHttpReceiveResponse(req, nullptr) &&
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz,
                                WINHTTP_NO_HEADER_INDEX)) {
            if (outStatus) *outStatus = status;
            if (status == 200) {
                outBytes->clear();
                BYTE buf[16 * 1024];
                for (;;) {
                    DWORD read = 0;
                    if ((stop && *stop) || !WinHttpReadData(req, buf, sizeof(buf), &read)) {
                        outBytes->clear();
                        break;
                    }
                    if (read == 0) { ok = true; break; }
                    if (outBytes->size() + read > maxSize) {
                        outBytes->clear();
                        break;
                    }
                    outBytes->insert(outBytes->end(), buf, buf + read);
                }
            }
        }
    }

    if (cancel && cancel->lock && cancel->activeReq) {
        AcquireSRWLockExclusive(cancel->lock);
        HINTERNET closing = *cancel->activeReq;
        *cancel->activeReq = nullptr;
        ReleaseSRWLockExclusive(cancel->lock);
        if (closing) WinHttpCloseHandle(closing);
        else if (req) WinHttpCloseHandle(req);
    } else if (req) {
        WinHttpCloseHandle(req);
    }
    if (conn) WinHttpCloseHandle(conn);
    if (session) WinHttpCloseHandle(session);
    return ok;
}

// ---------------------------------------------------------------------------
// Minimal scoped JSON reader for QQ Music & NetEase API responses
// ---------------------------------------------------------------------------
struct JVal {
    enum class Kind { Null, Bool, Num, Str, Arr, Obj };
    Kind kind = Kind::Null;
    bool b = false;
    double n = 0.0;
    std::wstring s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::wstring, JVal>> obj;

    const JVal* Get(PCWSTR k) const {
        if (kind != Kind::Obj) return nullptr;
        for (const auto& [key, val] : obj) {
            if (key == k) return &val;
        }
        return nullptr;
    }
    std::wstring Str(PCWSTR k) const {
        const JVal* v = Get(k);
        return (v && v->kind == Kind::Str) ? v->s : std::wstring();
    }
    double Num(PCWSTR k) const {
        const JVal* v = Get(k);
        return (v && v->kind == Kind::Num) ? v->n : 0.0;
    }
    bool Bool(PCWSTR k) const {
        const JVal* v = Get(k);
        return (v && v->kind == Kind::Bool) ? v->b : false;
    }
};

class JReader {
public:
    explicit JReader(std::wstring_view src) : m_s(src) {}
    bool Read(JVal& out) { Skip(); return Parse(out, 0); }

private:
    std::wstring_view m_s;
    size_t m_i = 0;

    void Skip() {
        while (m_i < m_s.size() && (m_s[m_i] == L' ' || m_s[m_i] == L'\t' || m_s[m_i] == L'\r' || m_s[m_i] == L'\n')) {
            m_i++;
        }
    }
    bool Hex4(uint32_t& out) {
        if (m_i + 4 > m_s.size()) return false;
        out = 0;
        for (int k = 0; k < 4; k++) {
            wchar_t c = m_s[m_i++];
            out <<= 4;
            if (c >= L'0' && c <= L'9') out |= static_cast<uint32_t>(c - L'0');
            else if (c >= L'a' && c <= L'f') out |= static_cast<uint32_t>(10 + c - L'a');
            else if (c >= L'A' && c <= L'F') out |= static_cast<uint32_t>(10 + c - L'A');
            else return false;
        }
        return true;
    }
    bool ParseStr(std::wstring& out) {
        if (m_i >= m_s.size() || m_s[m_i] != L'"') return false;
        m_i++;
        out.clear();
        while (m_i < m_s.size()) {
            wchar_t c = m_s[m_i++];
            if (c == L'"') return true;
            if (c == L'\\') {
                if (m_i >= m_s.size()) return false;
                wchar_t e = m_s[m_i++];
                switch (e) {
                    case L'"': out.push_back(L'"'); break;
                    case L'\\': out.push_back(L'\\'); break;
                    case L'/': out.push_back(L'/'); break;
                    case L'b': out.push_back(L'\b'); break;
                    case L'f': out.push_back(L'\f'); break;
                    case L'n': out.push_back(L'\n'); break;
                    case L'r': out.push_back(L'\r'); break;
                    case L't': out.push_back(L'\t'); break;
                    case L'u': {
                        uint32_t cp = 0;
                        if (!Hex4(cp)) return false;
                        out.push_back(static_cast<wchar_t>(cp));
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool Parse(JVal& out, int depth) {
        if (depth > 28) return false;
        Skip();
        if (m_i >= m_s.size()) return false;
        wchar_t c = m_s[m_i];
        if (c == L'{') {
            out.kind = JVal::Kind::Obj; m_i++; Skip();
            if (m_i < m_s.size() && m_s[m_i] == L'}') { m_i++; return true; }
            while (m_i < m_s.size()) {
                Skip();
                std::wstring k;
                if (!ParseStr(k)) return false;
                Skip();
                if (m_i >= m_s.size() || m_s[m_i] != L':') return false;
                m_i++;
                JVal v{};
                if (!Parse(v, depth + 1)) return false;
                out.obj.emplace_back(std::move(k), std::move(v));
                Skip();
                if (m_i < m_s.size() && m_s[m_i] == L',') { m_i++; continue; }
                if (m_i < m_s.size() && m_s[m_i] == L'}') { m_i++; return true; }
                return false;
            }
            return false;
        }
        if (c == L'[') {
            out.kind = JVal::Kind::Arr; m_i++; Skip();
            if (m_i < m_s.size() && m_s[m_i] == L']') { m_i++; return true; }
            while (m_i < m_s.size()) {
                JVal v{};
                if (!Parse(v, depth + 1)) return false;
                out.arr.push_back(std::move(v));
                Skip();
                if (m_i < m_s.size() && m_s[m_i] == L',') { m_i++; continue; }
                if (m_i < m_s.size() && m_s[m_i] == L']') { m_i++; return true; }
                return false;
            }
            return false;
        }
        if (c == L'"') { out.kind = JVal::Kind::Str; return ParseStr(out.s); }
        if (m_s.substr(m_i, 4) == L"true") { out.kind = JVal::Kind::Bool; out.b = true; m_i += 4; return true; }
        if (m_s.substr(m_i, 5) == L"false") { out.kind = JVal::Kind::Bool; out.b = false; m_i += 5; return true; }
        if (m_s.substr(m_i, 4) == L"null") { out.kind = JVal::Kind::Null; m_i += 4; return true; }
        if (c == L'-' || (c >= L'0' && c <= L'9')) {
            std::wstring numBuf(m_s.substr(m_i, std::min<size_t>(32, m_s.size() - m_i)));
            wchar_t* end = nullptr;
            out.n = std::wcstod(numBuf.c_str(), &end);
            if (end == numBuf.c_str()) return false;
            out.kind = JVal::Kind::Num;
            m_i += static_cast<size_t>(end - numBuf.c_str());
            return true;
        }
        return false;
    }
};

inline bool LooksLikeLrc(std::wstring_view s) {
    return s.find(L'[') != std::wstring_view::npos && s.find(L']') != std::wstring_view::npos;
}

inline bool IsQQInstrumentalPlaceholder(std::wstring_view lrc) {
    return lrc.find(L"\u6b64\u6b4c\u66f2\u4e3a\u6ca1\u6709\u586b\u8bcd\u7684\u7eaf\u97f3\u4e50") !=
           std::wstring_view::npos;
}

inline std::wstring FetchQQLyricByMid(const std::wstring& mid,
                                      const std::atomic<bool>* stop,
                                      RawCancel* cancel) {
    if (mid.empty() || (stop && *stop)) return {};
    const std::wstring lyrUrl =
        L"https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" +
        UrlEncodeW(mid) + L"&format=json&nobase64=1";
    std::vector<BYTE> raw;
    DWORD status = 0;
    if (!HttpRequestRaw(L"GET", lyrUrl, L"Referer: https://y.qq.com/\r\n",
                        {}, &raw, 512 * 1024, 2500, stop, cancel, &status)) {
        return {};
    }
    JVal lyrJson{};
    if (!JReader(FromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()))).Read(lyrJson)) {
        return {};
    }
    std::wstring lrc = lyrJson.Str(L"lyric");
    if (!lrc.empty() && !LooksLikeLrc(lrc)) {
        const std::string dec = Base64DecodeStr(ToUtf8(lrc));
        if (!dec.empty()) lrc = FromUtf8(dec);
    }
    return DecodeHtmlEntities(lrc);
}

inline ProviderResult FetchQQMusicLyrics(const std::wstring& title,
                                         const std::wstring& artist,
                                         double durationSec,
                                         const std::atomic<bool>* stop = nullptr,
                                         RawCancel* cancel = nullptr) {
    ProviderResult res{};
    res.source = LyricSource::QQMusic;

    std::vector<std::wstring> triedMids;
    std::wstring fallbackInstLrc;
    auto tryMid = [&](const std::wstring& mid) -> bool {
        if (mid.empty() || triedMids.size() >= 3 || (stop && *stop)) return false;
        for (const auto& t : triedMids) {
            if (t == mid) return false;
        }
        triedMids.push_back(mid);
        std::wstring lrc = FetchQQLyricByMid(mid, stop, cancel);
        if (lrc.empty()) return false;
        if (IsQQInstrumentalPlaceholder(lrc)) {
            if (fallbackInstLrc.empty()) fallbackInstLrc = std::move(lrc);
            return false;
        }
        res.lrc = std::move(lrc);
        res.found = true;
        return true;
    };

    const std::wstring cleanTitle = CleanQueryTitle(title);
    const std::wstring firstArtist = FirstArtistQuery(artist);
    std::wstring q1 = cleanTitle;
    if (!firstArtist.empty()) q1 += (q1.empty() ? L"" : L" ") + firstArtist;

    // Stage 1 (Primary): QQ Smartbox (fast, ~1 KB JSON, no anonymous rate-limit 2001)
    auto searchSmartbox = [&](const std::wstring& query) -> bool {
        if (query.empty() || (stop && *stop)) return false;
        const std::wstring url =
            L"https://c.y.qq.com/splcloud/fcgi-bin/smartbox_new.fcg?key=" +
            UrlEncodeW(query) + L"&format=json";
        std::vector<BYTE> raw;
        DWORD status = 0;
        if (!HttpRequestRaw(L"GET", url, L"Referer: https://y.qq.com/\r\n",
                            {}, &raw, 256 * 1024, 2500, stop, cancel, &status)) {
            return false;
        }
        JVal root{};
        if (!JReader(FromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()))).Read(root)) {
            return false;
        }
        if (static_cast<int>(std::llround(root.Num(L"code"))) != 0) return false;
        res.reached = true;
        const JVal* data = root.Get(L"data");
        const JVal* songObj = data ? data->Get(L"song") : nullptr;
        const JVal* items = songObj ? songObj->Get(L"itemlist") : nullptr;
        if (!items || items->kind != JVal::Kind::Arr) return false;
        for (const auto& item : items->arr) {
            if (tryMid(MatchTrack(item.Str(L"name"), item.Str(L"singer"), 0.0,
                                  title, artist, durationSec)
                           ? item.Str(L"mid")
                           : std::wstring())) {
                return true;
            }
            if (triedMids.size() >= 3) break;
        }
        return false;
    };

    if (!searchSmartbox(q1) && !res.found && cleanTitle != q1 && !(stop && *stop)) {
        searchSmartbox(cleanTitle);
    }

    // Stage 2 (Fallback): musicu.fcg desktop search (only marks reached when req.code == 0)
    if (!res.found && triedMids.size() < 3 && !(stop && *stop)) {
        const std::string qUtf8 = JsonEscape(ToUtf8(q1.empty() ? (title + L" " + artist) : q1));
        const std::string body =
            "{\"comm\":{\"ct\":\"19\",\"cv\":\"1859\",\"uin\":\"0\"},"
            "\"req\":{\"method\":\"DoSearchForQQMusicDesktop\","
            "\"module\":\"music.search.SearchCgiService\","
            "\"param\":{\"grp\":1,\"num_per_page\":8,\"page_num\":1,\"query\":\"" +
            qUtf8 + "\",\"search_type\":0}}}";
        std::vector<BYTE> raw;
        DWORD status = 0;
        if (HttpRequestRaw(L"POST", L"https://u.y.qq.com/cgi-bin/musicu.fcg",
                           L"Content-Type: application/json\r\nReferer: https://y.qq.com/\r\n",
                           body, &raw, 512 * 1024, 2500, stop, cancel, &status)) {
            JVal root{};
            if (JReader(FromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()))).Read(root)) {
                const JVal* req = root.Get(L"req");
                if (req && static_cast<int>(std::llround(req->Num(L"code"))) == 0) {
                    res.reached = true;
                    const JVal* data = req->Get(L"data");
                    const JVal* b = data ? data->Get(L"body") : nullptr;
                    const JVal* songObj = b ? b->Get(L"song") : nullptr;
                    const JVal* list = songObj ? songObj->Get(L"list") : nullptr;
                    if (list && list->kind == JVal::Kind::Arr) {
                        auto checkMusicuItem = [&](const JVal& item) -> bool {
                            const std::wstring sTitle = item.Str(L"name");
                            const double sDur = item.Num(L"interval");
                            std::wstring sArtists;
                            if (const JVal* singers = item.Get(L"singer"); singers && singers->kind == JVal::Kind::Arr) {
                                for (const auto& sg : singers->arr) {
                                    if (!sArtists.empty()) sArtists += L",";
                                    sArtists += sg.Str(L"name");
                                }
                            }
                            if (MatchTrack(sTitle, sArtists, sDur, title, artist, durationSec)) {
                                return tryMid(item.Str(L"mid"));
                            }
                            return false;
                        };
                        for (const auto& item : list->arr) {
                            if (checkMusicuItem(item)) break;
                            if (triedMids.size() >= 3) break;
                            if (const JVal* grp = item.Get(L"grp"); grp && grp->kind == JVal::Kind::Arr) {
                                for (const auto& gItem : grp->arr) {
                                    if (checkMusicuItem(gItem)) break;
                                    if (triedMids.size() >= 3) break;
                                }
                                if (res.found || triedMids.size() >= 3) break;
                            }
                        }
                    }
                }
            }
        }
    }

    if (!res.found && !fallbackInstLrc.empty()) {
        res.lrc = std::move(fallbackInstLrc);
        res.instrumental = true;
        res.found = true;
    }
    return res;
}

inline ProviderResult FetchNetEaseLyrics(const std::wstring& title,
                                         const std::wstring& artist,
                                         double durationSec,
                                         const std::atomic<bool>* stop = nullptr,
                                         RawCancel* cancel = nullptr) {
    ProviderResult res{};
    res.source = LyricSource::NetEase;

    std::vector<int64_t> triedIds;
    bool sawInstrumental = false;
    auto trySongId = [&](int64_t id) -> bool {
        if (id <= 0 || triedIds.size() >= 3 || (stop && *stop)) return false;
        for (int64_t t : triedIds) {
            if (t == id) return false;
        }
        triedIds.push_back(id);
        const std::wstring lyrUrl =
            L"https://music.163.com/api/song/lyric?id=" + std::to_wstring(id) + L"&lv=1&tv=-1";
        std::vector<BYTE> raw;
        DWORD status = 0;
        if (!HttpRequestRaw(L"GET", lyrUrl, L"Referer: https://music.163.com/\r\n",
                            {}, &raw, 512 * 1024, 2500, stop, cancel, &status)) {
            return false;
        }
        JVal lyrJson{};
        if (!JReader(FromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()))).Read(lyrJson)) {
            return false;
        }
        if (lyrJson.Bool(L"nolyric")) {
            sawInstrumental = true;
            return false;
        }
        const JVal* lrcObj = lyrJson.Get(L"lrc");
        std::wstring lrc = lrcObj ? lrcObj->Str(L"lyric") : std::wstring();
        lrc = DecodeHtmlEntities(lrc);
        if (!lrc.empty()) {
            res.lrc = std::move(lrc);
            res.found = true;
            return true;
        }
        return false;
    };

    const std::wstring cleanTitle = CleanQueryTitle(title);
    const std::wstring firstArtist = FirstArtistQuery(artist);
    std::wstring q1 = cleanTitle;
    if (!firstArtist.empty()) q1 += (q1.empty() ? L"" : L" ") + firstArtist;

    auto searchNetEase = [&](const std::wstring& query) -> bool {
        if (query.empty() || (stop && *stop)) return false;
        const std::wstring searchUrl =
            L"https://music.163.com/api/search/get/web?s=" +
            UrlEncodeW(query) + L"&type=1&limit=8";
        std::vector<BYTE> raw;
        DWORD status = 0;
        if (!HttpRequestRaw(L"GET", searchUrl, L"Referer: https://music.163.com/\r\n",
                            {}, &raw, 512 * 1024, 2500, stop, cancel, &status)) {
            return false;
        }
        JVal root{};
        if (!JReader(FromUtf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()))).Read(root)) {
            return false;
        }
        if (static_cast<int>(std::llround(root.Num(L"code"))) != 200) return false;
        res.reached = true;
        const JVal* result = root.Get(L"result");
        const JVal* songs = result ? result->Get(L"songs") : nullptr;
        if (!songs || songs->kind != JVal::Kind::Arr) return false;
        for (const auto& item : songs->arr) {
            const std::wstring sTitle = item.Str(L"name");
            const double sDur = item.Num(L"duration") / 1000.0;
            std::wstring sArtists;
            if (const JVal* arts = item.Get(L"artists"); arts && arts->kind == JVal::Kind::Arr) {
                for (const auto& ar : arts->arr) {
                    if (!sArtists.empty()) sArtists += L",";
                    sArtists += ar.Str(L"name");
                }
            }
            if (MatchTrack(sTitle, sArtists, sDur, title, artist, durationSec)) {
                if (trySongId(static_cast<int64_t>(std::llround(item.Num(L"id"))))) {
                    return true;
                }
                if (triedIds.size() >= 3) break;
            }
        }
        return false;
    };

    if (!searchNetEase(q1) && !res.found && cleanTitle != q1 && triedIds.size() < 3 && !(stop && *stop)) {
        searchNetEase(cleanTitle);
    }

    if (!res.found && sawInstrumental) {
        res.instrumental = true;
        res.found = true;
    }
    return res;
}

}  // namespace lyricsprov
