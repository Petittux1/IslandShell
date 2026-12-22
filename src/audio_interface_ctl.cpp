#include "audio_interface_ctl.h"
#include "mac_i18n.h"
#include "windhawk_api.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <mutex>

namespace {

constexpr PCWSTR kLewittApiDllPath =
    L"C:\\Program Files\\LEWITT\\LEWITT USB audio driver\\x64\\LEWITT_USB_audio_driverapi_x64.dll";

constexpr uint8_t kConnect6EntityId = 0x33;
constexpr uint8_t kConnect6Request = 3;
constexpr uint8_t kConnect6SettingsCs = 1;
constexpr uint8_t kConnect6SettingsCn = 0;
constexpr uint32_t kConnect6SettingsLen = 128;
constexpr uint32_t kUsbTimeoutMs = 300;
constexpr float kMinDb = -60.0f;
constexpr float kMaxDb = 0.0f;
constexpr float kStepDb = 1.5f;

using PfnEnumerate = uint32_t(WINAPI*)();
using PfnGetCount = uint32_t(WINAPI*)();
using PfnOpenByIndex = uint32_t(WINAPI*)(uint32_t index, uint32_t* outHandle);
using PfnClose = uint32_t(WINAPI*)(uint32_t handle);
using PfnAcGet = uint32_t(WINAPI*)(uint32_t handle, uint8_t entityID, uint8_t request,
                                   uint8_t controlSelector, uint8_t channelOrMixerIndex,
                                   void* paramBlock, uint32_t paramBlockLen,
                                   uint32_t* bytesTransferred, uint32_t timeoutMs);
using PfnAcSet = uint32_t(WINAPI*)(uint32_t handle, uint8_t entityID, uint8_t request,
                                   uint8_t controlSelector, uint8_t channelOrMixerIndex,
                                   const void* paramBlock, uint32_t paramBlockLen,
                                   uint32_t* bytesTransferred, uint32_t timeoutMs);

bool ContainsNoCase(const std::wstring& hay, PCWSTR needle) {
    if (hay.empty() || !needle || !needle[0]) return false;
    std::wstring low;
    low.reserve(hay.size());
    for (WCHAR ch : hay) low.push_back(static_cast<WCHAR>(towlower(ch)));
    std::wstring nd;
    for (size_t i = 0; needle[i]; i++) nd.push_back(static_cast<WCHAR>(towlower(needle[i])));
    return low.find(nd) != std::wstring::npos;
}

int OutputTargetToSlot(int targetIdx) {
    // Verified Connect6::iface_settings_t out_volumes/out_mutes slots:
    //   0 = Speakers, 1 = Headphone 1, 2 = Headphone 2 (slot 3), 3 = Loopback 1 (slot 4)
    switch (targetIdx) {
        case 0: return 0;
        case 1: return 1;
        case 2: return 3;
        case 3: return 4;
        default: return 0;
    }
}

std::wstring OutputTargetDisplayName(int targetIdx) {
    const maci18n::UiLang lang = maci18n::GetUiLang();
    switch (targetIdx) {
        case 0:
            return maci18n::Pick(lang, L"Speakers", L"Enceintes", L"\u97f3\u7bb1");
        case 1:
            return maci18n::Pick(lang, L"Headphone 1", L"Casque 1", L"\u8033\u673a 1");
        case 2:
            return maci18n::Pick(lang, L"Headphone 2", L"Casque 2", L"\u8033\u673a 2");
        case 3:
            return maci18n::Pick(lang, L"Loopback 1", L"Loopback 1", L"\u5185\u5f55 1");
        default:
            return maci18n::Pick(lang, L"Speakers", L"Enceintes", L"\u97f3\u7bb1");
    }
}

}  // namespace

AudioInterfaceCtl::~AudioInterfaceCtl() {
    Shutdown();
}

void AudioInterfaceCtl::Shutdown() {
    if (m_lewittDll) {
        FreeLibrary(m_lewittDll);
        m_lewittDll = nullptr;
    }
    m_lewittLoadAttempted = false;
    m_fnEnumerate = nullptr;
    m_fnGetCount = nullptr;
    m_fnOpenByIndex = nullptr;
    m_fnClose = nullptr;
    m_fnAcGet = nullptr;
    m_fnAcSet = nullptr;
}

bool AudioInterfaceCtl::EnsureLewittApiLoaded() {
    if (m_lewittDll) return true;
    if (m_lewittLoadAttempted) return false;
    m_lewittLoadAttempted = true;

    if (GetFileAttributesW(kLewittApiDllPath) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    HMODULE mod = LoadLibraryW(kLewittApiDllPath);
    if (!mod) return false;

    void* fnEnum = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_EnumerateDevices"));
    void* fnCnt = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_GetDeviceCount"));
    void* fnOpen = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_OpenDeviceByIndex"));
    void* fnClose = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_CloseDevice"));
    void* fnGet = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_AudioControlRequestGet"));
    void* fnSet = reinterpret_cast<void*>(GetProcAddress(mod, "TUSBAUDIO_AudioControlRequestSet"));
    if (!fnEnum || !fnCnt || !fnOpen || !fnClose || !fnGet || !fnSet) {
        FreeLibrary(mod);
        return false;
    }
    m_lewittDll = mod;
    m_fnEnumerate = fnEnum;
    m_fnGetCount = fnCnt;
    m_fnOpenByIndex = fnOpen;
    m_fnClose = fnClose;
    m_fnAcGet = fnGet;
    m_fnAcSet = fnSet;
    return true;
}

HwVolumeResult AudioInterfaceCtl::AdjustLewittConnect6(int action, int targetIdx) {
    HwVolumeResult res;
    if (!EnsureLewittApiLoaded()) return res;

    auto fnEnum = reinterpret_cast<PfnEnumerate>(m_fnEnumerate);
    auto fnCnt = reinterpret_cast<PfnGetCount>(m_fnGetCount);
    auto fnOpen = reinterpret_cast<PfnOpenByIndex>(m_fnOpenByIndex);
    auto fnClose = reinterpret_cast<PfnClose>(m_fnClose);
    auto fnGet = reinterpret_cast<PfnAcGet>(m_fnAcGet);
    auto fnSet = reinterpret_cast<PfnAcSet>(m_fnAcSet);

    if (fnEnum() != 0 || fnCnt() == 0) {
        return res;
    }
    uint32_t handle = 0;
    if (fnOpen(0, &handle) != 0 || handle == 0) {
        return res;
    }

    uint8_t buf[kConnect6SettingsLen]{};
    uint32_t xfer = 0;
    uint32_t st = fnGet(handle, kConnect6EntityId, kConnect6Request,
                        kConnect6SettingsCs, kConnect6SettingsCn,
                        buf, kConnect6SettingsLen, &xfer, kUsbTimeoutMs);
    if (st != 0 || xfer < kConnect6SettingsLen) {
        fnClose(handle);
        return res;
    }

    const int slot = OutputTargetToSlot(targetIdx);
    const size_t volOff = static_cast<size_t>(slot) * 2;
    const size_t muteOff = 10 + static_cast<size_t>(slot);

    int16_t rawVol = 0;
    memcpy(&rawVol, buf + volOff, sizeof(rawVol));
    float db = std::clamp(static_cast<float>(rawVol) / 256.0f, kMinDb, kMaxDb);
    uint8_t muted = buf[muteOff] ? 1 : 0;

    if (action == 2) {
        muted = muted ? 0 : 1;
    } else if (action == 0) {
        muted = 0;
        db = std::clamp(db + kStepDb, kMinDb, kMaxDb);
    } else if (action == 1) {
        db = std::clamp(db - kStepDb, kMinDb, kMaxDb);
    }

    const int16_t newRaw = static_cast<int16_t>(std::lround(db * 256.0f));
    memcpy(buf + volOff, &newRaw, sizeof(newRaw));
    buf[muteOff] = muted;

    uint32_t xferSet = 0;
    st = fnSet(handle, kConnect6EntityId, kConnect6Request,
               kConnect6SettingsCs, kConnect6SettingsCn,
               buf, kConnect6SettingsLen, &xferSet, kUsbTimeoutMs);
    fnClose(handle);

    if (st != 0 || xferSet == 0) {
        return res;
    }

    res.handled = true;
    res.hasDb = true;
    res.volumeDb = db;
    res.volumeScalar = std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0f, 1.0f);
    res.muted = (muted != 0);
    res.label = L"CONNECT 6 \u00B7 " + OutputTargetDisplayName(targetIdx);
    return res;
}

HwVolumeResult AudioInterfaceCtl::GetLewittConnect6(int targetIdx) {
    HwVolumeResult res;
    if (!EnsureLewittApiLoaded()) return res;

    auto fnEnum = reinterpret_cast<PfnEnumerate>(m_fnEnumerate);
    auto fnCnt = reinterpret_cast<PfnGetCount>(m_fnGetCount);
    auto fnOpen = reinterpret_cast<PfnOpenByIndex>(m_fnOpenByIndex);
    auto fnClose = reinterpret_cast<PfnClose>(m_fnClose);
    auto fnGet = reinterpret_cast<PfnAcGet>(m_fnAcGet);

    if (fnEnum() != 0 || fnCnt() == 0) {
        return res;
    }
    uint32_t handle = 0;
    if (fnOpen(0, &handle) != 0 || handle == 0) {
        return res;
    }

    uint8_t buf[kConnect6SettingsLen]{};
    uint32_t xfer = 0;
    uint32_t st = fnGet(handle, kConnect6EntityId, kConnect6Request,
                        kConnect6SettingsCs, kConnect6SettingsCn,
                        buf, kConnect6SettingsLen, &xfer, kUsbTimeoutMs);
    fnClose(handle);
    if (st != 0 || xfer < kConnect6SettingsLen) {
        return res;
    }

    const int slot = OutputTargetToSlot(targetIdx);
    const size_t volOff = static_cast<size_t>(slot) * 2;
    const size_t muteOff = 10 + static_cast<size_t>(slot);

    int16_t rawVol = 0;
    memcpy(&rawVol, buf + volOff, sizeof(rawVol));
    const float db = std::clamp(static_cast<float>(rawVol) / 256.0f, kMinDb, kMaxDb);
    const bool muted = buf[muteOff] != 0;

    res.handled = true;
    res.hasDb = true;
    res.volumeDb = db;
    res.volumeScalar = std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0f, 1.0f);
    res.muted = muted;
    res.label = L"CONNECT 6 \u00B7 " + OutputTargetDisplayName(targetIdx);
    return res;
}

HwVolumeResult AudioInterfaceCtl::SetLewittConnect6(int targetIdx, float scalar, bool muted) {
    HwVolumeResult res;
    if (!EnsureLewittApiLoaded()) return res;

    auto fnEnum = reinterpret_cast<PfnEnumerate>(m_fnEnumerate);
    auto fnCnt = reinterpret_cast<PfnGetCount>(m_fnGetCount);
    auto fnOpen = reinterpret_cast<PfnOpenByIndex>(m_fnOpenByIndex);
    auto fnClose = reinterpret_cast<PfnClose>(m_fnClose);
    auto fnGet = reinterpret_cast<PfnAcGet>(m_fnAcGet);
    auto fnSet = reinterpret_cast<PfnAcSet>(m_fnAcSet);

    if (fnEnum() != 0 || fnCnt() == 0) {
        return res;
    }
    uint32_t handle = 0;
    if (fnOpen(0, &handle) != 0 || handle == 0) {
        return res;
    }

    uint8_t buf[kConnect6SettingsLen]{};
    uint32_t xfer = 0;
    uint32_t st = fnGet(handle, kConnect6EntityId, kConnect6Request,
                        kConnect6SettingsCs, kConnect6SettingsCn,
                        buf, kConnect6SettingsLen, &xfer, kUsbTimeoutMs);
    if (st != 0 || xfer < kConnect6SettingsLen) {
        fnClose(handle);
        return res;
    }

    const int slot = OutputTargetToSlot(targetIdx);
    const size_t volOff = static_cast<size_t>(slot) * 2;
    const size_t muteOff = 10 + static_cast<size_t>(slot);

    const float clampedScalar = std::clamp(scalar, 0.0f, 1.0f);
    const float db = std::clamp(kMinDb + clampedScalar * (kMaxDb - kMinDb), kMinDb, kMaxDb);
    const int16_t newRaw = static_cast<int16_t>(std::lround(db * 256.0f));
    memcpy(buf + volOff, &newRaw, sizeof(newRaw));
    buf[muteOff] = muted ? 1 : 0;

    uint32_t xferSet = 0;
    st = fnSet(handle, kConnect6EntityId, kConnect6Request,
               kConnect6SettingsCs, kConnect6SettingsCn,
               buf, kConnect6SettingsLen, &xferSet, kUsbTimeoutMs);
    fnClose(handle);

    if (st != 0 || xferSet == 0) {
        return res;
    }

    res.handled = true;
    res.hasDb = true;
    res.volumeDb = db;
    res.volumeScalar = clampedScalar;
    res.muted = muted;
    res.label = L"CONNECT 6 \u00B7 " + OutputTargetDisplayName(targetIdx);
    return res;
}

HwVolumeResult AudioInterfaceCtl::GetCurrent(const std::wstring& defaultEndpointName) {
    HwVolumeResult res;
    if (WhShim_GetSettingInt(L"audio.hwInterfaceControl", 0) == 0) {
        return res;
    }
    if (!ContainsNoCase(defaultEndpointName, L"CONNECT 6")) {
        return res;
    }
    const int targetIdx = std::clamp(WhShim_GetSettingInt(L"audio.hwOutputTarget", 0), 0, 3);
    return GetLewittConnect6(targetIdx);
}

HwVolumeResult AudioInterfaceCtl::SetScalar(const std::wstring& defaultEndpointName,
                                            float scalar, bool muted) {
    HwVolumeResult res;
    if (WhShim_GetSettingInt(L"audio.hwInterfaceControl", 0) == 0) {
        return res;
    }
    if (!ContainsNoCase(defaultEndpointName, L"CONNECT 6")) {
        return res;
    }
    const int targetIdx = std::clamp(WhShim_GetSettingInt(L"audio.hwOutputTarget", 0), 0, 3);
    return SetLewittConnect6(targetIdx, scalar, muted);
}

HwVolumeResult AudioInterfaceCtl::Adjust(int action, const std::wstring& defaultEndpointName) {
    HwVolumeResult res;
    if (action < 0 || action > 2) return res;
    if (WhShim_GetSettingInt(L"audio.hwInterfaceControl", 0) == 0) {
        return res;
    }

    // Only intercept when CONNECT 6 is the active Windows default output,
    // so switching to AirPods / laptop speakers falls back seamlessly to CoreAudio.
    if (!ContainsNoCase(defaultEndpointName, L"CONNECT 6")) {
        return res;
    }

    const int targetIdx = std::clamp(WhShim_GetSettingInt(L"audio.hwOutputTarget", 0), 0, 3);
    return AdjustLewittConnect6(action, targetIdx);
}

namespace {
std::mutex g_hwAudioMutex;
AudioInterfaceCtl g_sharedHwAudioCtl;
}  // namespace

bool StandaloneHwAudioGet(PCWSTR defaultEndpointName, float* outScalar, float* outDb,
                          bool* outMuted, WCHAR* outLabel, int labelCap) {
    if (!defaultEndpointName) return false;
    std::lock_guard<std::mutex> lock(g_hwAudioMutex);
    HwVolumeResult r = g_sharedHwAudioCtl.GetCurrent(defaultEndpointName);
    if (!r.handled) return false;
    if (outScalar) *outScalar = r.volumeScalar;
    if (outDb) *outDb = r.volumeDb;
    if (outMuted) *outMuted = r.muted;
    if (outLabel && labelCap > 0) {
        wcsncpy_s(outLabel, static_cast<size_t>(labelCap), r.label.c_str(), _TRUNCATE);
    }
    return true;
}

bool StandaloneHwAudioSet(PCWSTR defaultEndpointName, float scalar, bool muted, float* outDb) {
    if (!defaultEndpointName) return false;
    std::lock_guard<std::mutex> lock(g_hwAudioMutex);
    HwVolumeResult r = g_sharedHwAudioCtl.SetScalar(defaultEndpointName, scalar, muted);
    if (!r.handled) return false;
    if (outDb) *outDb = r.volumeDb;
    return true;
}

bool StandaloneHwAudioToggleMute(PCWSTR defaultEndpointName, float* outScalar,
                                 float* outDb, bool* outMuted) {
    if (!defaultEndpointName) return false;
    std::lock_guard<std::mutex> lock(g_hwAudioMutex);
    HwVolumeResult r = g_sharedHwAudioCtl.Adjust(2, defaultEndpointName);
    if (!r.handled) return false;
    if (outScalar) *outScalar = r.volumeScalar;
    if (outDb) *outDb = r.volumeDb;
    if (outMuted) *outMuted = r.muted;
    return true;
}
