#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace macsnip {

struct VideoMeta {
    int width = 0;
    int height = 0;
    uint32_t fpsNum = 60;
    uint32_t fpsDen = 1;
    int64_t duration100ns = 0;
    bool hasAudio = false;
};

bool ProbeMp4Meta(const std::wstring& path, VideoMeta& out);

bool TrimMp4Native(const std::wstring& inPath,
                   const std::wstring& outPath,
                   int64_t start100ns,
                   int64_t end100ns,
                   std::function<void(float)> onProgress,
                   std::wstring& errOut);

// Extracts the first visible preview frame using the exact trimmer preview decoder path.
bool ReadFirstPreviewFramePng(const std::wstring& videoPath,
                              const std::wstring& outPngPath,
                              int& outW,
                              int& outH);

// Automated test helper matching VideoTrimmerWindow's MF lifetime and seek/play sequence.
bool TestTrimmerPlaybackSequence(const std::wstring& videoPath, std::string& reportOut);

// Automated test helper verifying trimmer MF audio decode + WASAPI render init silently.
bool TestTrimmerAudioPlaybackInit(const std::wstring& videoPath, std::string& reportOut);

// Opens the Finder-themed modal mini video trimmer for cutting the start & end of an MP4.
void ShowVideoTrimmerModal(HINSTANCE hInst, const std::wstring& videoPath);

}  // namespace macsnip
