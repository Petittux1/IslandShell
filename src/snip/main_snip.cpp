#include "snip_capture.h"
#include "snip_recorder.h"
#include "snip_trimmer.h"
#include "snip_ui.h"
#include "../mac_ui_theme.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cstdio>
#include <string>

namespace {

void WriteTestLog(const std::wstring& logPath, const std::string& line) {
    if (!logPath.empty()) {
        HANDLE hf = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            WriteFile(hf, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
            WriteFile(hf, "\n", 1, &wr, nullptr);
            CloseHandle(hf);
        }
    }
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
        WriteFile(out, "\n", 1, &wr, nullptr);
    }
}

uint64_t FileBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
    ULARGE_INTEGER u{};
    u.LowPart = fad.nFileSizeLow;
    u.HighPart = fad.nFileSizeHigh;
    return u.QuadPart;
}

int RunCliTest(int argc, LPWSTR* argv) {
    std::wstring logPath;
    bool testPause = false;
    bool noAudio = false;
    bool enableMic = false;
    bool forceCpu = false;
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--log") == 0 && i + 1 < argc) {
            logPath = argv[++i];
        } else if (wcscmp(argv[i], L"--test-pause") == 0) {
            testPause = true;
        } else if (wcscmp(argv[i], L"--no-audio") == 0) {
            noAudio = true;
        } else if (wcscmp(argv[i], L"--mic") == 0) {
            enableMic = true;
        } else if (wcscmp(argv[i], L"--cpu") == 0) {
            forceCpu = true;
        }
    }

    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--list-mics") == 0) {
            const auto mics = macsnip::EnumAudioInputDevices();
            std::string rep = "OK mics count=" + std::to_string(mics.size());
            for (const auto& d : mics) {
                char n8[256]{};
                WideCharToMultiByte(CP_UTF8, 0, d.name.c_str(), -1, n8, sizeof(n8) - 1, nullptr, nullptr);
                rep += d.isDefault ? " [DEFAULT:" : " [";
                rep += n8;
                rep += "]";
            }
            WriteTestLog(logPath, rep);
            return 0;
        }
        if (wcscmp(argv[i], L"--test-screenshot") == 0 && i + 1 < argc) {
            const std::wstring path = argv[i + 1];
            macsnip::CapturedBitmap bmp{};
            if (!macsnip::CaptureVirtualScreen(bmp)) {
                WriteTestLog(logPath, "ERR capture_failed");
                return 10;
            }
            if (!macsnip::SaveBitmapAsPng(bmp, path)) {
                WriteTestLog(logPath, "ERR save_png_failed");
                return 11;
            }
            const uint64_t bytes = FileBytes(path);
            char buf[256]{};
            std::snprintf(buf, sizeof(buf), "OK screenshot %dx%d %llu bytes",
                          bmp.width, bmp.height, static_cast<unsigned long long>(bytes));
            WriteTestLog(logPath, buf);
            return (bytes > 100) ? 0 : 12;
        }
        if (wcscmp(argv[i], L"--test-record") == 0 && i + 3 < argc) {
            const int fps = macsnip::NormalizeSnipFps(_wtoi(argv[i + 1]));
            const int durMs = std::max(300, _wtoi(argv[i + 2]));
            const std::wstring path = argv[i + 3];

            POINT zero{0, 0};
            HMONITOR mon = MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(mon, &mi);
            const int mw = mi.rcMonitor.right - mi.rcMonitor.left;
            const int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
            const int rw = std::min(1280, mw);
            const int rh = std::min(720, mh);
            const int rx = mi.rcMonitor.left + (mw - rw) / 2;
            const int ry = mi.rcMonitor.top + (mh - rh) / 2;

            macsnip::RecordingConfig cfg{};
            cfg.shape = macsnip::CaptureShape::Region;
            cfg.regionScreenRect = {rx, ry, rx + rw, ry + rh};
            cfg.targetMonitor = mon;
            cfg.fps = fps;
            cfg.audioEnabled = !noAudio;
            cfg.micEnabled = enableMic;
            cfg.showCursor = true;
            cfg.forceCpuPath = forceCpu;
            cfg.outputPath = path;

            macsnip::SnipRecorder rec;
            std::wstring err;
            if (!rec.Start(cfg, err)) {
                char e8[256]{};
                WideCharToMultiByte(CP_UTF8, 0, err.c_str(), -1, e8, sizeof(e8) - 1, nullptr, nullptr);
                WriteTestLog(logPath, std::string("ERR start_failed: ") + e8);
                return 20;
            }
            if (testPause) {
                Sleep(static_cast<DWORD>(durMs / 2));
                rec.SetPaused(true);
                Sleep(250);
                rec.SetPaused(false);
                Sleep(static_cast<DWORD>(durMs - durMs / 2));
            } else {
                Sleep(static_cast<DWORD>(durMs));
            }
            macsnip::RecordingStats st{};
            rec.Stop(false, &st);
            const uint64_t bytes = FileBytes(path);
            const double effFps = (st.elapsedMs > 0)
                                      ? (static_cast<double>(st.encodedFrames) * 1000.0 /
                                         static_cast<double>(st.elapsedMs))
                                      : 0.0;
            char buf[512]{};
            std::snprintf(buf, sizeof(buf),
                          "OK record target=%dfps actual=%.1ffps frames=%llu wgc=%llu bgraChg=%u bltErr=%llu wrErr=%llu audPkt=%llu devRem=0x%08X elapsed=%llums size=%dx%d hw=%d audio=%d mic=%d bytes=%llu",
                          fps, effFps,
                          static_cast<unsigned long long>(st.encodedFrames),
                          static_cast<unsigned long long>(st.wgcFramesReceived),
                          st.bgraHashChanges,
                          static_cast<unsigned long long>(st.bltErrors),
                          static_cast<unsigned long long>(st.writeErrors),
                          static_cast<unsigned long long>(st.audioPackets),
                          static_cast<unsigned>(st.devRemovedHr),
                          static_cast<unsigned long long>(st.elapsedMs),
                          st.outWidth, st.outHeight,
                          st.hwAccelerated ? 1 : 0,
                          st.audioActive ? 1 : 0,
                          st.micActive ? 1 : 0,
                          static_cast<unsigned long long>(bytes));
            WriteTestLog(logPath, buf);
            return (bytes > 4096 && st.encodedFrames > 0) ? 0 : 21;
        }
        if (wcscmp(argv[i], L"--test-preview") == 0 && i + 2 < argc) {
            int pw = 0, ph = 0;
            if (!macsnip::ReadFirstPreviewFramePng(argv[i + 1], argv[i + 2], pw, ph)) {
                WriteTestLog(logPath, "ERR preview_failed");
                return 40;
            }
            const uint64_t bytes = FileBytes(argv[i + 2]);
            char buf[256]{};
            std::snprintf(buf, sizeof(buf), "OK preview %dx%d %llu bytes", pw, ph,
                          static_cast<unsigned long long>(bytes));
            WriteTestLog(logPath, buf);
            return (bytes > 100 && pw > 0 && ph > 0) ? 0 : 41;
        }
        if (wcscmp(argv[i], L"--test-trim-play") == 0 && i + 1 < argc) {
            std::string rep;
            const bool ok = macsnip::TestTrimmerPlaybackSequence(argv[i + 1], rep);
            WriteTestLog(logPath, rep);
            return ok ? 0 : 45;
        }
        if (wcscmp(argv[i], L"--test-trim-audio") == 0 && i + 1 < argc) {
            std::string rep;
            const bool ok = macsnip::TestTrimmerAudioPlaybackInit(argv[i + 1], rep);
            WriteTestLog(logPath, rep);
            return ok ? 0 : 46;
        }
        if (wcscmp(argv[i], L"--test-trim") == 0 && i + 4 < argc) {
            const std::wstring inPath = argv[i + 1];
            const int64_t startMs = _wtoi64(argv[i + 2]);
            const int64_t endMs = _wtoi64(argv[i + 3]);
            const std::wstring outPath = argv[i + 4];
            std::wstring err;
            if (!macsnip::TrimMp4Native(inPath, outPath, startMs * 10000LL, endMs * 10000LL, nullptr, err)) {
                char e8[256]{};
                WideCharToMultiByte(CP_UTF8, 0, err.c_str(), -1, e8, sizeof(e8) - 1, nullptr, nullptr);
                WriteTestLog(logPath, std::string("ERR trim_failed: ") + e8);
                return 30;
            }
            const uint64_t bytes = FileBytes(outPath);
            macsnip::VideoMeta meta{};
            macsnip::ProbeMp4Meta(outPath, meta);
            char buf[256]{};
            std::snprintf(buf, sizeof(buf), "OK trim bytes=%llu dur=%.2fs size=%dx%d audio=%d",
                          static_cast<unsigned long long>(bytes),
                          static_cast<double>(meta.duration100ns) / 10000000.0,
                          meta.width, meta.height, meta.hasAudio ? 1 : 0);
            WriteTestLog(logPath, buf);
            return (bytes > 4096) ? 0 : 31;
        }
    }
    return -1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    macui::EnableMacDarkModeForApp();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring trimLaunchPath;
    if (argv && argc > 1) {
        const int rc = RunCliTest(argc, argv);
        if (rc >= 0) {
            LocalFree(argv);
            OleUninitialize();
            return rc;
        }
        for (int i = 1; i + 1 < argc; i++) {
            if (wcscmp(argv[i], L"--trim") == 0 && argv[i + 1][0]) {
                trimLaunchPath = argv[i + 1];
                break;
            }
        }
        LocalFree(argv);
    } else if (argv) {
        LocalFree(argv);
    }

    if (!trimLaunchPath.empty()) {
        macsnip::ShowVideoTrimmerModal(hInst, trimLaunchPath);
        OleUninitialize();
        return 0;
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\MacIslandDock_MacSnip_SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        PostMessageW(HWND_BROADCAST, macsnip::GetSnipActivateMessage(), 0, 0);
        CloseHandle(mutex);
        OleUninitialize();
        return 0;
    }

    int exitCode = 0;
    {
        macsnip::SnipController app(hInst);
        exitCode = app.Run();
    }

    if (mutex) CloseHandle(mutex);
    OleUninitialize();
    return exitCode;
}
