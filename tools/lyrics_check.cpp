#include "../src/lyrics_providers.h"

#include <cstdio>
#include <string>

static void PrintUtf8(const std::wstring& w) {
    const std::string u = lyricsprov::ToUtf8(w);
    std::fwrite(u.data(), 1, u.size(), stdout);
}

int main() {
    SetConsoleOutputCP(CP_UTF8);
    struct Case {
        const wchar_t* title;
        const wchar_t* artist;
        double dur;
        const wchar_t* app;
        bool expectFound;
        lyricsprov::LyricSource expectSrc;
    };
    const Case cases[] = {
        {L"\u96E8\u672A\u81F3 Yu Wei Zhi", L"\u4E07\u4E07 Antoine", 125.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u9633\u5149\u660E\u6717\u7684\u4E00\u5929", L"\u9EC4\u4E4B\u4EEAKyra Zilver/Vansdaddy", 156.2, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u6674\u5929", L"\u5468\u6770\u4F26", 269.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u591C\u66F2", L"\u5468\u6770\u4F26", 226.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u6F14\u5458", L"\u859B\u4E4B\u8C26", 261.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"Lemon", L"\u7C73\u6D25\u7384\u5E08", 256.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u6253\u4E0A\u82B1\u706B", L"DAOKO/\u7C73\u6D25\u7384\u5E08", 289.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"APT.", L"ROS\u00C9/Bruno Mars", 170.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"Derni\u00E8re danse", L"Indila", 213.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"Blinding Lights", L"The Weeknd", 200.0, L"QQMusic.exe", true, lyricsprov::LyricSource::QQMusic},
        {L"\u5B64\u52C7\u8005", L"\u9648\u5955\u8FC5", 256.0, L"cloudmusic.exe", true, lyricsprov::LyricSource::NetEase},
        {L"XYZZY_Nonexistent_Track_99999", L"Nobody_99999", 200.0, L"cloudmusic.exe", false, lyricsprov::LyricSource::None},
    };

    int fails = 0;
    for (const auto& c : cases) {
        std::wstring app = c.app;
        CharLowerBuffW(app.data(), static_cast<DWORD>(app.size()));
        lyricsprov::ProviderResult r{};
        if (app.find(L"qqmusic") != std::wstring::npos) {
            r = lyricsprov::FetchQQMusicLyrics(c.title, c.artist, c.dur);
            if (!r.found) r = lyricsprov::FetchNetEaseLyrics(c.title, c.artist, c.dur);
        } else {
            r = lyricsprov::FetchNetEaseLyrics(c.title, c.artist, c.dur);
            if (!r.found) r = lyricsprov::FetchQQMusicLyrics(c.title, c.artist, c.dur);
        }
        const bool ok = (r.found == c.expectFound) && (!c.expectFound || r.source == c.expectSrc);
        std::printf("[%s] ", ok ? "PASS" : "FAIL");
        PrintUtf8(c.title);
        std::printf(" (%s) -> reached=%d found=%d src=%d lrc_len=%zu\n",
                    lyricsprov::ToUtf8(c.app).c_str(), r.reached ? 1 : 0, r.found ? 1 : 0,
                    static_cast<int>(r.source), r.lrc.size());
        if (!ok) fails++;
    }
    return fails == 0 ? 0 : 1;
}
