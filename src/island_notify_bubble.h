#pragma once

#include <d2d1.h>
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace island_bubble {

struct BubbleNotification {
    long long id = 0;
    std::wstring appId;
    std::wstring appName;
    std::wstring title;
    std::wstring text;
    std::wstring fullText;
    std::wstring iconImagePath;
    bool iconCircle = false;
    std::vector<BYTE> iconImageData;
    HICON appHicon = nullptr;  // Optional; caller retains ownership (duplicated on Push)
    bool canNativeReply = false;
    std::wstring replyPlaceholder;
    std::wstring replyInputId;
    std::wstring replyArguments;
    std::wstring replyActivationType;
    std::wstring launchArgs;
    std::wstring launchType;
    bool isChatApp = false;
    UINT durationMs = 5500;
};

struct BubbleCallbacks {
    std::function<void(const BubbleNotification&)> onOpen;
    std::function<bool(const BubbleNotification&, const std::wstring& replyText)> onNativeReply;
    std::function<void(const std::wstring& appId)> onMuteApp;
    std::function<bool(RECT& islandPillScreenRect, HMONITOR& mon, bool& atBottom)> queryAnchor;
    std::function<void(HWND owner, POINT winPos, SIZE winSize,
                       D2D1_RECT_F cardRectPx, float radiusPx,
                       float opacity, bool show)> onUpdateGlass;
};

bool IsKnownChatApp(const std::wstring& appId);

class NotifyBubbleHost {
public:
    NotifyBubbleHost();
    ~NotifyBubbleHost();

    NotifyBubbleHost(const NotifyBubbleHost&) = delete;
    NotifyBubbleHost& operator=(const NotifyBubbleHost&) = delete;

    void SetCallbacks(BubbleCallbacks cb);
    void Push(BubbleNotification notif);
    void Dismiss();
    void Shutdown();
    bool IsVisible() const;
    bool IsTyping() const;

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

}  // namespace island_bubble
