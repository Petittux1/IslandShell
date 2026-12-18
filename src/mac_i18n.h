#pragma once

#include <windows.h>
#include <cwchar>

namespace maci18n {

enum class UiLang : int {
    En = 0,
    Fr = 1,
    Zh = 2,
};

inline UiLang ResolveLangFromIslandChoice(int choice, LANGID sysLangId) {
    if (choice == 9) return UiLang::Fr;
    if (choice == 3 || choice == 15) return UiLang::Zh;
    if (choice == 1) return UiLang::En;
    if (choice == 0) {
        const WORD primary = PRIMARYLANGID(sysLangId);
        if (primary == LANG_FRENCH) return UiLang::Fr;
        if (primary == LANG_CHINESE) return UiLang::Zh;
        return UiLang::En;
    }
    return UiLang::En;
}

inline int ReadIslandLanguageChoice() {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\MacIslandDock\\LocalStorage",
                     L"islandLanguage",
                     RRF_RT_REG_DWORD | RRF_RT_REG_SZ,
                     &type, &val, &sz) == ERROR_SUCCESS) {
        if (type == REG_DWORD) {
            return static_cast<int>(val);
        }
    }
    WCHAR buf[32]{};
    DWORD bsz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\MacIslandDock\\LocalStorage",
                     L"islandLanguage",
                     RRF_RT_REG_SZ,
                     nullptr, buf, &bsz) == ERROR_SUCCESS && buf[0]) {
        return _wtoi(buf);
    }
    return 0;
}

inline UiLang GetUiLang() {
    return ResolveLangFromIslandChoice(ReadIslandLanguageChoice(), GetUserDefaultUILanguage());
}

inline PCWSTR Pick(UiLang lang, PCWSTR en, PCWSTR fr, PCWSTR zh) {
    switch (lang) {
        case UiLang::Fr: return fr ? fr : en;
        case UiLang::Zh: return zh ? zh : en;
        case UiLang::En:
        default:
            return en;
    }
}

inline PCWSTR T(PCWSTR en, PCWSTR fr, PCWSTR zh) {
    return Pick(GetUiLang(), en, fr, zh);
}

inline UINT GetLangChangedMessage() {
    static const UINT msg = RegisterWindowMessageW(L"MacIslandDock_LanguageChanged");
    return msg;
}

}  // namespace maci18n
