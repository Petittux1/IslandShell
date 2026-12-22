#pragma once

#include <windows.h>
#include <string>

struct HwVolumeResult {
    bool handled = false;
    float volumeScalar = 0.0f;
    float volumeDb = 0.0f;
    bool hasDb = false;
    bool muted = false;
    std::wstring label;
};

class AudioInterfaceCtl {
   public:
    AudioInterfaceCtl() = default;
    ~AudioInterfaceCtl();

    AudioInterfaceCtl(const AudioInterfaceCtl&) = delete;
    AudioInterfaceCtl& operator=(const AudioInterfaceCtl&) = delete;

    // action: 0 = Volume Up, 1 = Volume Down, 2 = Toggle Mute
    HwVolumeResult Adjust(int action, const std::wstring& defaultEndpointName);
    HwVolumeResult GetCurrent(const std::wstring& defaultEndpointName);
    HwVolumeResult SetScalar(const std::wstring& defaultEndpointName, float scalar, bool muted);
    void Shutdown();

   private:
    bool EnsureLewittApiLoaded();
    HwVolumeResult AdjustLewittConnect6(int action, int targetIdx);
    HwVolumeResult GetLewittConnect6(int targetIdx);
    HwVolumeResult SetLewittConnect6(int targetIdx, float scalar, bool muted);

    HMODULE m_lewittDll = nullptr;
    bool m_lewittLoadAttempted = false;
    void* m_fnEnumerate = nullptr;
    void* m_fnGetCount = nullptr;
    void* m_fnOpenByIndex = nullptr;
    void* m_fnClose = nullptr;
    void* m_fnAcGet = nullptr;
    void* m_fnAcSet = nullptr;
};

// Lightweight helpers used by Island Control Center's Sound card
bool StandaloneHwAudioGet(PCWSTR defaultEndpointName, float* outScalar, float* outDb,
                          bool* outMuted, WCHAR* outLabel, int labelCap);
bool StandaloneHwAudioSet(PCWSTR defaultEndpointName, float scalar, bool muted, float* outDb);
bool StandaloneHwAudioToggleMute(PCWSTR defaultEndpointName, float* outScalar,
                                 float* outDb, bool* outMuted);
