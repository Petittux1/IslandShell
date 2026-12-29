#include "updater_core.h"
#include "../mac_i18n.h"
#include "../version.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <map>
#include <vector>

#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 88
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS
#define WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS 2
#endif
#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

namespace macupdater {
namespace {

constexpr PCWSTR kGitHubLatestUrl = L"https://api.github.com/repos/Petittux1/IslandShell/releases/latest";
constexpr PCWSTR kGitCodeLatestJsonUrl = L"https://api.gitcode.com/api/v5/repos/Petittux/IslandShell/contents/latest.json?ref=releases";

std::string Base64Decode(const std::string& in) {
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
    int acc = 0;
    int bits = -8;
    for (unsigned char c : in) {
        if (c == '=' || c == '\0') break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        int d = val(c);
        if (d < 0) return "";
        acc = (acc << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((acc >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring ToUpperHex(const uint8_t* data, size_t len) {
    static constexpr WCHAR kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; i++) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// ---------------------------------------------------------------------------
// Minimal RFC 8259 JSON parser (handles nested objects/arrays & \uXXXX pairs)
// ---------------------------------------------------------------------------
struct JsonVal {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;

    const JsonVal* Get(const char* key) const {
        if (kind != Kind::Object) return nullptr;
        auto it = obj.find(key);
        return (it != obj.end()) ? &it->second : nullptr;
    }
    std::string Str(const char* key) const {
        const JsonVal* v = Get(key);
        return (v && v->kind == Kind::String) ? v->str : "";
    }
    uint64_t U64(const char* key) const {
        const JsonVal* v = Get(key);
        if (!v || v->kind != Kind::Number || v->num < 0.0) return 0;
        return static_cast<uint64_t>(v->num);
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : m_s(src) {}

    bool Parse(JsonVal& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        return true;
    }

private:
    const std::string& m_s;
    size_t m_i = 0;

    void SkipWs() {
        while (m_i < m_s.size()) {
            const char c = m_s[m_i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') m_i++;
            else break;
        }
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool ParseHex4(uint32_t& out) {
        if (m_i + 4 > m_s.size()) return false;
        out = 0;
        for (int k = 0; k < 4; k++) {
            const char c = m_s[m_i++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(10 + c - 'A');
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        if (m_i >= m_s.size() || m_s[m_i] != '"') return false;
        m_i++;
        out.clear();
        while (m_i < m_s.size()) {
            const char c = m_s[m_i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (m_i >= m_s.size()) return false;
                const char esc = m_s[m_i++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!ParseHex4(cp)) return false;
                        if (cp >= 0xD800u && cp <= 0xDBFFu &&
                            m_i + 2 <= m_s.size() && m_s[m_i] == '\\' && m_s[m_i + 1] == 'u') {
                            m_i += 2;
                            uint32_t lo = 0;
                            if (ParseHex4(lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                            }
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseValue(JsonVal& out, int depth) {
        if (depth > 32) return false;
        SkipWs();
        if (m_i >= m_s.size()) return false;
        const char c = m_s[m_i];
        if (c == '{') {
            out.kind = JsonVal::Kind::Object;
            m_i++;
            SkipWs();
            if (m_i < m_s.size() && m_s[m_i] == '}') { m_i++; return true; }
            while (m_i < m_s.size()) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (m_i >= m_s.size() || m_s[m_i] != ':') return false;
                m_i++;
                JsonVal val{};
                if (!ParseValue(val, depth + 1)) return false;
                out.obj[std::move(key)] = std::move(val);
                SkipWs();
                if (m_i < m_s.size() && m_s[m_i] == ',') { m_i++; continue; }
                if (m_i < m_s.size() && m_s[m_i] == '}') { m_i++; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            out.kind = JsonVal::Kind::Array;
            m_i++;
            SkipWs();
            if (m_i < m_s.size() && m_s[m_i] == ']') { m_i++; return true; }
            while (m_i < m_s.size()) {
                JsonVal elem{};
                if (!ParseValue(elem, depth + 1)) return false;
                out.arr.push_back(std::move(elem));
                SkipWs();
                if (m_i < m_s.size() && m_s[m_i] == ',') { m_i++; continue; }
                if (m_i < m_s.size() && m_s[m_i] == ']') { m_i++; return true; }
                return false;
            }
            return false;
        }
        if (c == '"') {
            out.kind = JsonVal::Kind::String;
            return ParseString(out.str);
        }
        if (m_s.compare(m_i, 4, "true") == 0) {
            out.kind = JsonVal::Kind::Bool; out.b = true; m_i += 4; return true;
        }
        if (m_s.compare(m_i, 5, "false") == 0) {
            out.kind = JsonVal::Kind::Bool; out.b = false; m_i += 5; return true;
        }
        if (m_s.compare(m_i, 4, "null") == 0) {
            out.kind = JsonVal::Kind::Null; m_i += 4; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* start = m_s.c_str() + m_i;
            char* end = nullptr;
            out.num = std::strtod(start, &end);
            if (end == start) return false;
            out.kind = JsonVal::Kind::Number;
            m_i = static_cast<size_t>(end - m_s.c_str());
            return true;
        }
        return false;
    }
};

// ---------------------------------------------------------------------------
// WinHTTP helpers
// ---------------------------------------------------------------------------
std::wstring FormatHttpErr(PCWSTR stage, DWORD err) {
    WCHAR buf[128]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"%ls (err %lu)", stage, static_cast<unsigned long>(err));
    return buf;
}

bool HttpOpenAndSend(const std::wstring& url,
                     PCWSTR acceptHeader,
                     int connectTimeoutMs,
                     int receiveTimeoutMs,
                     HINTERNET& outSession,
                     HINTERNET& outConnect,
                     HINTERNET& outReq,
                     DWORD& outStatus,
                     std::wstring& outErr) {
    outSession = outConnect = outReq = nullptr;
    outStatus = 0;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    WCHAR host[256]{};
    WCHAR path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        outErr = L"Invalid URL";
        return false;
    }

    outSession = WinHttpOpen(L"IslandShell-Updater/" ISLANDSHELL_VERSION,
                             WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!outSession) {
        outErr = FormatHttpErr(L"WinHttpOpen failed", GetLastError());
        return false;
    }
    WinHttpSetTimeouts(outSession, 3000, connectTimeoutMs, 4000, receiveTimeoutMs);

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(outSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    outConnect = WinHttpConnect(outSession, host, uc.nPort, 0);
    if (!outConnect) {
        outErr = FormatHttpErr(L"Connection failed", GetLastError());
        WinHttpCloseHandle(outSession);
        outSession = nullptr;
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    outReq = WinHttpOpenRequest(outConnect, L"GET", path[0] ? path : L"/",
                                nullptr, WINHTTP_NO_REFERER,
                                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!outReq) {
        outErr = FormatHttpErr(L"Request failed", GetLastError());
        WinHttpCloseHandle(outConnect);
        WinHttpCloseHandle(outSession);
        outConnect = outSession = nullptr;
        return false;
    }

    if (acceptHeader && acceptHeader[0]) {
        std::wstring hdr = std::wstring(L"Accept: ") + acceptHeader + L"\r\n";
        WinHttpAddRequestHeaders(outReq, hdr.c_str(), static_cast<DWORD>(hdr.size()), WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(outReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(outReq, nullptr)) {
        outErr = FormatHttpErr(L"Network error", GetLastError());
        WinHttpCloseHandle(outReq);
        WinHttpCloseHandle(outConnect);
        WinHttpCloseHandle(outSession);
        outReq = outConnect = outSession = nullptr;
        return false;
    }

    DWORD sz = sizeof(outStatus);
    WinHttpQueryHeaders(outReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        nullptr, &outStatus, &sz, nullptr);
    return true;
}

bool HttpGetString(const std::wstring& url,
                   PCWSTR acceptHeader,
                   int connectTimeoutMs,
                   int receiveTimeoutMs,
                   std::string& outBody,
                   DWORD& outStatus,
                   std::wstring& outErr) {
    outBody.clear();
    HINTERNET hSes = nullptr, hCon = nullptr, hReq = nullptr;
    if (!HttpOpenAndSend(url, acceptHeader, connectTimeoutMs, receiveTimeoutMs,
                         hSes, hCon, hReq, outStatus, outErr)) {
        return false;
    }
    bool ok = true;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        const size_t oldSz = outBody.size();
        if (oldSz + avail > 4 * 1024 * 1024) {
            ok = false;
            outErr = L"Response too large";
            break;
        }
        outBody.resize(oldSz + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hReq, outBody.data() + oldSz, avail, &read)) {
            ok = false;
            outErr = FormatHttpErr(L"Read failed", GetLastError());
            break;
        }
        outBody.resize(oldSz + read);
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hCon);
    WinHttpCloseHandle(hSes);
    return ok;
}

bool HttpDownloadFile(const std::wstring& url,
                      const std::wstring& destPath,
                      uint64_t expectedSize,
                      std::atomic<bool>& cancelFlag,
                      const std::function<void(uint64_t done, uint64_t total)>& onProgress,
                      uint64_t& outBytes,
                      std::wstring& outErr) {
    outBytes = 0;
    HINTERNET hSes = nullptr, hCon = nullptr, hReq = nullptr;
    DWORD status = 0;
    if (!HttpOpenAndSend(url, L"application/octet-stream, */*", 8000, 30000,
                         hSes, hCon, hReq, status, outErr)) {
        return false;
    }
    if (status < 200 || status >= 300) {
        WCHAR buf[96]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"HTTP %lu", static_cast<unsigned long>(status));
        outErr = buf;
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hCon);
        WinHttpCloseHandle(hSes);
        return false;
    }

    uint64_t total = expectedSize;
    {
        WCHAR clBuf[64]{};
        DWORD clSz = sizeof(clBuf);
        if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, clBuf, &clSz, nullptr)) {
            const uint64_t cl = _wcstoui64(clBuf, nullptr, 10);
            if (cl > 0) total = cl;
        }
    }

    HANDLE hf = CreateFileW(destPath.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        outErr = FormatHttpErr(L"Cannot write temp file", GetLastError());
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hCon);
        WinHttpCloseHandle(hSes);
        return false;
    }

    std::vector<uint8_t> buf(65536);
    bool ok = true;
    while (!cancelFlag.load(std::memory_order_acquire)) {
        DWORD read = 0;
        if (!WinHttpReadData(hReq, buf.data(), static_cast<DWORD>(buf.size()), &read)) {
            ok = false;
            outErr = FormatHttpErr(L"Download interrupted", GetLastError());
            break;
        }
        if (read == 0) break;
        DWORD wr = 0;
        if (!WriteFile(hf, buf.data(), read, &wr, nullptr) || wr != read) {
            ok = false;
            outErr = L"Disk write error";
            break;
        }
        outBytes += read;
        if (onProgress) onProgress(outBytes, total);
    }

    CloseHandle(hf);
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hCon);
    WinHttpCloseHandle(hSes);

    if (cancelFlag.load(std::memory_order_acquire)) {
        DeleteFileW(destPath.c_str());
        outErr = L"Cancelled";
        return false;
    }
    if (!ok) {
        DeleteFileW(destPath.c_str());
        return false;
    }
    return outBytes > 4096;
}

std::wstring ParseSha256FromSums(const std::string& text, const std::wstring& zipFileName) {
    const std::string targetUtf8 = WideToUtf8(zipFileName);
    std::string fallback;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = (eol < text.size()) ? (eol + 1) : text.size();
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() < 64) continue;
        bool allHex = true;
        for (size_t k = 0; k < 64; k++) {
            if (!std::isxdigit(static_cast<unsigned char>(line[k]))) { allHex = false; break; }
        }
        if (!allHex) continue;
        std::string hex = line.substr(0, 64);
        for (auto& ch : hex) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (fallback.empty()) fallback = hex;
        if (!targetUtf8.empty() && line.find(targetUtf8) != std::string::npos) {
            return Utf8ToWide(hex);
        }
    }
    return Utf8ToWide(fallback);
}

std::wstring FileNameFromUrl(const std::wstring& url) {
    size_t q = url.find(L'?');
    std::wstring clean = (q == std::wstring::npos) ? url : url.substr(0, q);
    size_t sl = clean.find_last_of(L'/');
    return (sl == std::wstring::npos) ? clean : clean.substr(sl + 1);
}

ReleaseInfo FetchGitHubRelease(int connectTimeoutMs) {
    ReleaseInfo info{};
    info.sourceName = L"GitHub";
    std::string body;
    DWORD status = 0;
    std::wstring err;
    if (!HttpGetString(kGitHubLatestUrl, L"application/vnd.github+json",
                       connectTimeoutMs, 6000, body, status, err)) {
        info.error = L"GitHub: " + err;
        return info;
    }
    if (status != 200) {
        WCHAR buf[64]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"GitHub HTTP %lu", static_cast<unsigned long>(status));
        info.error = buf;
        return info;
    }

    JsonVal root{};
    JsonParser parser(body);
    if (!parser.Parse(root) || root.kind != JsonVal::Kind::Object) {
        info.error = L"GitHub: invalid JSON";
        return info;
    }

    info.tag = Utf8ToWide(root.Str("tag_name"));
    info.version = NormalizeVersionStr(info.tag);
    info.title = Utf8ToWide(root.Str("name"));
    info.notes = Utf8ToWide(root.Str("body"));

    if (const JsonVal* assets = root.Get("assets"); assets && assets->kind == JsonVal::Kind::Array) {
        for (const auto& a : assets->arr) {
            const std::string name = a.Str("name");
            const std::string url = a.Str("browser_download_url");
            if (name.size() > 4 && _stricmp(name.c_str() + name.size() - 4, ".zip") == 0) {
                info.zipUrl = Utf8ToWide(url);
                info.zipSize = a.U64("size");
            } else if (_stricmp(name.c_str(), "SHA256SUMS.txt") == 0) {
                info.sha256Url = Utf8ToWide(url);
            }
        }
    }

    if (info.version.empty() || info.zipUrl.empty()) {
        info.error = L"GitHub: release package missing";
        return info;
    }

    if (!info.sha256Url.empty()) {
        std::string sums;
        DWORD sStatus = 0;
        std::wstring sErr;
        if (HttpGetString(info.sha256Url, L"text/plain", connectTimeoutMs, 6000, sums, sStatus, sErr) &&
            sStatus == 200) {
            info.expectedSha256 = ParseSha256FromSums(sums, FileNameFromUrl(info.zipUrl));
        }
    }

    info.ok = true;
    return info;
}

ReleaseInfo FetchGitCodeRelease(int connectTimeoutMs) {
    ReleaseInfo info{};
    info.sourceName = L"GitCode";
    std::string body;
    DWORD status = 0;
    std::wstring err;
    if (!HttpGetString(kGitCodeLatestJsonUrl, L"application/json, text/plain, */*",
                       connectTimeoutMs, 8000, body, status, err)) {
        info.error = L"GitCode: " + err;
        return info;
    }
    if (status != 200) {
        WCHAR buf[64]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"GitCode HTTP %lu", static_cast<unsigned long>(status));
        info.error = buf;
        return info;
    }

    JsonVal outer{};
    JsonParser parser(body);
    if (!parser.Parse(outer) || outer.kind != JsonVal::Kind::Object) {
        info.error = L"GitCode: invalid JSON";
        return info;
    }

    JsonVal manifest{};
    const JsonVal* root = &outer;
    if (outer.Str("encoding") == "base64" && !outer.Str("content").empty()) {
        std::string decoded = Base64Decode(outer.Str("content"));
        JsonParser mparser(decoded);
        if (!decoded.empty() && mparser.Parse(manifest) && manifest.kind == JsonVal::Kind::Object) {
            root = &manifest;
        } else {
            const std::string dlUrl = outer.Str("download_url");
            std::string rawManifest;
            DWORD mStatus = 0;
            std::wstring mErr;
            if (!dlUrl.empty() &&
                HttpGetString(Utf8ToWide(dlUrl), L"application/json, application/octet-stream, */*",
                              connectTimeoutMs, 8000, rawManifest, mStatus, mErr) &&
                mStatus == 200) {
                JsonParser dlParser(rawManifest);
                if (dlParser.Parse(manifest) && manifest.kind == JsonVal::Kind::Object) {
                    root = &manifest;
                }
            }
        }
    } else if (!outer.Get("tag") && !outer.Get("version")) {
        info.error = L"GitCode: invalid manifest response";
        return info;
    }

    std::string tag = root->Str("tag");
    if (tag.empty()) tag = root->Str("tag_name");
    std::string ver = root->Str("version");
    if (ver.empty()) ver = tag;
    info.tag = Utf8ToWide(tag.empty() ? ("v" + ver) : tag);
    info.version = NormalizeVersionStr(Utf8ToWide(ver));
    info.title = Utf8ToWide(root->Str("name"));
    std::string notes = root->Str("notes");
    if (notes.empty()) notes = root->Str("body");
    info.notes = Utf8ToWide(notes);
    info.zipSize = root->U64("zip_size");

    std::string zipUrl = root->Str("zip_url");
    info.zipUrl = Utf8ToWide(zipUrl);

    std::string sha = root->Str("sha256");
    for (auto& ch : sha) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (sha.size() == 64) {
        info.expectedSha256 = Utf8ToWide(sha);
    }

    if (info.version.empty() || info.zipUrl.empty()) {
        info.error = L"GitCode: manifest incomplete";
        return info;
    }

    info.ok = true;
    return info;
}

void DeleteDirectoryRecursive(const std::wstring& dir) {
    if (dir.empty()) return;
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                DeleteDirectoryRecursive(full);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }
    RemoveDirectoryW(dir.c_str());
}

bool CopyDirectoryRecursive(const std::wstring& src, const std::wstring& dst) {
    CreateDirectoryW(dst.c_str(), nullptr);
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((src + L"\\*").c_str(), &fd);
    if (hf == INVALID_HANDLE_VALUE) return false;
    bool allOk = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring sp = src + L"\\" + fd.cFileName;
        std::wstring dp = dst + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!CopyDirectoryRecursive(sp, dp)) allOk = false;
        } else {
            if (!CopyFileW(sp.c_str(), dp.c_str(), FALSE)) {
                std::wstring oldP = dp + L".old." + std::to_wstring(GetTickCount64());
                MoveFileExW(dp.c_str(), oldP.c_str(), MOVEFILE_REPLACE_EXISTING);
                if (!CopyFileW(sp.c_str(), dp.c_str(), FALSE)) allOk = false;
                DeleteFileW(oldP.c_str());
            }
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    return allOk;
}

bool RunProcessWait(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs, DWORD* outExitCode = nullptr) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.empty() ? nullptr : exe.c_str(), cmd.data(),
                        nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        return false;
    }
    const DWORD wr = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD ec = 1;
    if (wr == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &ec);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (outExitCode) *outExitCode = ec;
    return wr == WAIT_OBJECT_0 && ec == 0;
}

bool IsProcessRunning(PCWSTR exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

std::wstring GetUpdateWorkDir() {
    WCHAR tmp[MAX_PATH * 2]{};
    DWORD n = GetTempPathW(ARRAYSIZE(tmp), tmp);
    std::wstring d(tmp, n);
    if (!d.empty() && d.back() != L'\\' && d.back() != L'/') d.push_back(L'\\');
    return d + L"IslandShell_Update";
}

bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void RelaunchShell(const std::wstring& installDir) {
    std::wstring launcher = installDir + L"\\MacIslandLauncher.exe";
    if (FileExists(launcher)) {
        std::wstring cmd = L"\"" + launcher + L"\" --shell --no-startup";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(launcher.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                           0, nullptr, installDir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return;
        }
    }
    WCHAR winDir[MAX_PATH]{};
    GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir));
    std::wstring exp = std::wstring(winDir) + L"\\explorer.exe";
    ShellExecuteW(nullptr, L"open", exp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace

std::wstring NormalizeVersionStr(const std::wstring& v) {
    std::wstring s = v;
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'v' || s.front() == L'V')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n')) {
        s.pop_back();
    }
    return s;
}

static std::vector<int> ParseVerParts(const std::wstring& v) {
    std::vector<int> parts;
    std::wstring n = NormalizeVersionStr(v);
    size_t i = 0;
    while (i < n.size()) {
        if (!std::iswdigit(n[i])) break;
        int val = 0;
        while (i < n.size() && std::iswdigit(n[i])) {
            val = val * 10 + (n[i] - L'0');
            i++;
        }
        parts.push_back(val);
        if (i < n.size() && n[i] == L'.') i++;
        else break;
    }
    return parts;
}

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    const auto pa = ParseVerParts(a);
    const auto pb = ParseVerParts(b);
    const size_t maxN = std::max(pa.size(), pb.size());
    for (size_t i = 0; i < maxN; i++) {
        const int va = (i < pa.size()) ? pa[i] : 0;
        const int vb = (i < pb.size()) ? pb[i] : 0;
        if (va != vb) return (va < vb) ? -1 : 1;
    }
    return 0;
}

bool IsNewerVersion(const std::wstring& remote, const std::wstring& current) {
    return CompareVersions(remote, current) > 0;
}

bool ComputeFileSha256Hex(const std::wstring& filePath, std::wstring& outHexUpper) {
    outHexUpper.clear();
    HANDLE hf = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    DWORD hashObjLen = 0, dataLen = 0, hashLen = 0;
    bool ok = false;

    if (NT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
        NT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH,
                                     reinterpret_cast<PUCHAR>(&hashObjLen), sizeof(hashObjLen), &dataLen, 0)) &&
        NT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH,
                                     reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &dataLen, 0))) {
        std::vector<uint8_t> hashObj(hashObjLen);
        std::vector<uint8_t> digest(hashLen);
        if (NT_SUCCESS(BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjLen, nullptr, 0, 0))) {
            std::vector<uint8_t> buf(65536);
            bool readOk = true;
            for (;;) {
                DWORD got = 0;
                if (!ReadFile(hf, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
                    readOk = false;
                    break;
                }
                if (got == 0) break;
                if (!NT_SUCCESS(BCryptHashData(hHash, buf.data(), got, 0))) {
                    readOk = false;
                    break;
                }
            }
            if (readOk && NT_SUCCESS(BCryptFinishHash(hHash, digest.data(), hashLen, 0))) {
                outHexUpper = ToUpperHex(digest.data(), digest.size());
                ok = true;
            }
        }
    }

    if (hHash) BCryptDestroyHash(hHash);
    if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    CloseHandle(hf);
    return ok;
}

ReleaseInfo CheckLatestRelease(UpdateSource source) {
    if (source == UpdateSource::GitHub) {
        return FetchGitHubRelease(6000);
    }
    if (source == UpdateSource::GitCode) {
        return FetchGitCodeRelease(7000);
    }
    // Auto: try GitHub with a crisp 3.5 s timeout, seamlessly fall back to GitCode (China mirror).
    ReleaseInfo gh = FetchGitHubRelease(3500);
    if (gh.ok) return gh;
    ReleaseInfo gc = FetchGitCodeRelease(7000);
    if (gc.ok) return gc;
    ReleaseInfo fail{};
    fail.error = gh.error + L" | " + gc.error;
    return fail;
}

bool DownloadAndPrepareUpdate(
    const ReleaseInfo& info,
    std::atomic<bool>& cancelFlag,
    std::function<void(PrepareStage, float, uint64_t, uint64_t)> onProgress,
    std::wstring& outPkgDir,
    std::wstring& outErr) {
    outPkgDir.clear();
    if (!info.ok || info.zipUrl.empty()) {
        outErr = L"Missing release download URL.";
        return false;
    }

    const std::wstring workDir = GetUpdateWorkDir();
    DeleteDirectoryRecursive(workDir);
    CreateDirectoryW(workDir.c_str(), nullptr);

    const std::wstring zipPath = workDir + L"\\update.zip";
    const std::wstring pkgDir = workDir + L"\\pkg";
    CreateDirectoryW(pkgDir.c_str(), nullptr);

    if (onProgress) onProgress(PrepareStage::Downloading, 0.0f, 0, info.zipSize);
    uint64_t gotBytes = 0;
    if (!HttpDownloadFile(
            info.zipUrl, zipPath, info.zipSize, cancelFlag,
            [&](uint64_t done, uint64_t total) {
                if (onProgress) {
                    const float p = (total > 0) ? std::clamp(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f) : 0.0f;
                    onProgress(PrepareStage::Downloading, p, done, total);
                }
            },
            gotBytes, outErr)) {
        DeleteDirectoryRecursive(workDir);
        return false;
    }

    if (onProgress) onProgress(PrepareStage::Verifying, 1.0f, gotBytes, gotBytes);
    if (!info.expectedSha256.empty()) {
        std::wstring actualHex;
        if (!ComputeFileSha256Hex(zipPath, actualHex)) {
            outErr = L"SHA-256 verification failed to read file.";
            DeleteDirectoryRecursive(workDir);
            return false;
        }
        if (!EqualsIgnoreCase(actualHex, info.expectedSha256)) {
            outErr = L"SHA-256 mismatch! Download may be corrupted.";
            DeleteDirectoryRecursive(workDir);
            return false;
        }
    }

    if (onProgress) onProgress(PrepareStage::Extracting, 1.0f, gotBytes, gotBytes);
    WCHAR sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
    std::wstring tarExe = std::wstring(sysDir) + L"\\tar.exe";
    bool extracted = false;
    if (FileExists(tarExe)) {
        extracted = RunProcessWait(tarExe, L"-xf \"" + zipPath + L"\" -C \"" + pkgDir + L"\"", 60000);
    }
    if (!extracted) {
        std::wstring psExe = std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        extracted = RunProcessWait(
            psExe,
            L"-NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                zipPath + L"' -DestinationPath '" + pkgDir + L"' -Force\"",
            90000);
    }
    if (!extracted) {
        outErr = L"Failed to extract update archive.";
        DeleteDirectoryRecursive(workDir);
        return false;
    }

    if (!FileExists(pkgDir + L"\\MacIslandDock_uiaccess.exe") &&
        !FileExists(pkgDir + L"\\MacIslandDock.exe")) {
        outErr = L"Update package is missing IslandShell binaries.";
        DeleteDirectoryRecursive(workDir);
        return false;
    }

    outPkgDir = pkgDir;
    return true;
}

std::wstring DetectInstallDir() {
    WCHAR mod[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, mod, ARRAYSIZE(mod));
    if (!n || n >= ARRAYSIZE(mod)) return L"";
    std::wstring p(mod, n);
    size_t sl = p.find_last_of(L"\\/");
    return (sl == std::wstring::npos) ? p : p.substr(0, sl);
}

bool IsProgramFilesInstallDir(const std::wstring& dir) {
    PWSTR pf = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)) || !pf) return false;
    std::wstring pfStr(pf);
    CoTaskMemFree(pf);
    if (dir.size() < pfStr.size()) return false;
    return _wcsnicmp(dir.c_str(), pfStr.c_str(), pfStr.size()) == 0;
}

bool LaunchDetachedApply(const std::wstring& pkgDir,
                         const std::wstring& installDir,
                         bool isPortable,
                         std::wstring& outErr) {
    WCHAR selfPath[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
    if (!n || n >= ARRAYSIZE(selfPath)) {
        outErr = L"Cannot locate updater executable.";
        return false;
    }
    const std::wstring workDir = GetUpdateWorkDir();
    CreateDirectoryW(workDir.c_str(), nullptr);
    const std::wstring applyExe = workDir + L"\\updater_apply.exe";
    if (!CopyFileW(selfPath, applyExe.c_str(), FALSE)) {
        outErr = L"Cannot stage updater helper in TEMP.";
        return false;
    }
    std::wstring cmd = L"\"" + applyExe + L"\" --apply \"" + pkgDir + L"\" \"" + installDir + L"\"";
    if (isPortable) cmd += L" --portable";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(applyExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        0, nullptr, workDir.c_str(), &si, &pi)) {
        outErr = FormatHttpErr(L"Failed to launch updater apply process", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int RunDetachedApply(const std::wstring& pkgDir,
                     const std::wstring& installDir,
                     bool isPortable) {
    Sleep(350);  // Allow main UI window to exit cleanly first
    const std::wstring workDir = GetUpdateWorkDir();
    int rc = 0;

    if (isPortable) {
        std::wstring dockExe = installDir + L"\\MacIslandDock.exe";
        if (FileExists(dockExe)) {
            RunProcessWait(dockExe, L"--quit", 6000);
            for (int i = 0; i < 16 && IsProcessRunning(L"MacIslandDock.exe"); i++) {
                Sleep(250);
            }
        }
        if (!CopyDirectoryRecursive(pkgDir, installDir)) {
            rc = 1;
        }
        if (FileExists(dockExe)) {
            std::wstring cmd = L"\"" + dockExe + L"\"";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(dockExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                               0, nullptr, installDir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    } else {
        std::wstring psScript = pkgDir + L"\\scripts\\install_uiaccess.ps1";
        if (!FileExists(psScript)) {
            psScript = pkgDir + L"\\install_uiaccess.ps1";
        }
        if (!FileExists(psScript)) {
            MessageBoxW(nullptr, maci18n::T(
                L"Update package is missing install_uiaccess.ps1.",
                L"Le script install_uiaccess.ps1 est manquant dans le paquet.",
                L"\u66f4\u65b0\u5305\u7f3a\u5c11 install_uiaccess.ps1\u3002"),
                L"IslandShell Updater", MB_ICONERROR | MB_OK);
            rc = 2;
        } else {
            WCHAR sysDir[MAX_PATH]{};
            GetSystemDirectoryW(sysDir, ARRAYSIZE(sysDir));
            std::wstring psExe = std::wstring(sysDir) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
            std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + psScript + L"\" -SkipBuild";

            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            sei.lpFile = psExe.c_str();
            sei.lpParameters = params.c_str();
            sei.lpDirectory = pkgDir.c_str();
            sei.nShow = SW_HIDE;
            if (!ShellExecuteExW(&sei) || !sei.hProcess) {
                rc = 3;
                MessageBoxW(nullptr, maci18n::T(
                    L"Update cancelled or Administrator permission denied.",
                    L"Mise \u00e0 jour annul\u00e9e ou autorisation administrateur refus\u00e9e.",
                    L"\u66f4\u65b0\u5df2\u53d6\u6d88\u6216\u672a\u83b7\u5f97\u7ba1\u7406\u5458\u6743\u9650\u3002"),
                    L"IslandShell Updater", MB_ICONWARNING | MB_OK);
            } else {
                WaitForSingleObject(sei.hProcess, 180000);
                DWORD ec = 1;
                GetExitCodeProcess(sei.hProcess, &ec);
                CloseHandle(sei.hProcess);
                rc = static_cast<int>(ec);
                if (rc != 0) {
                    WCHAR msg[256]{};
                    std::swprintf(msg, ARRAYSIZE(msg),
                                  maci18n::T(
                                      L"Installer failed (exit code %d).",
                                      L"\u00c9chec de l'installateur (code %d).",
                                      L"\u5b89\u88c5\u811a\u672c\u5931\u8d25\uff08\u9000\u51fa\u7801 %d\uff09\u3002"),
                                  rc);
                    MessageBoxW(nullptr, msg, L"IslandShell Updater", MB_ICONERROR | MB_OK);
                }
            }
            // Safety net: always relaunch at normal non-elevated Medium IL if succeeded OR shell is down
            if (rc == 0 || !IsProcessRunning(L"MacIslandDock.exe")) {
                RelaunchShell(installDir);
            }
        }
    }

    // Cleanup extracted package and zip; defer deleting self exe until reboot
    DeleteFileW((workDir + L"\\update.zip").c_str());
    DeleteDirectoryRecursive(pkgDir);
    WCHAR selfPath[MAX_PATH * 2]{};
    if (GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath)) > 0) {
        MoveFileExW(selfPath, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    return rc;
}

}  // namespace macupdater
