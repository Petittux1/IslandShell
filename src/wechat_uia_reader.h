#pragma once

#include <string>

namespace wechat_uia {

struct UnreadPreview {
    std::wstring sender;   // Contact or group display name
    std::wstring message;  // Latest message text preview
    bool ok = false;       // true if real sender/message was read from UIA
};

// Pure read-only Windows UI Automation probe (call on a background worker thread).
// Zero DLL injection, zero memory reading, zero polling.
// Reads the topmost unread (or newly changed) chat session from Weixin.exe / WeChat.exe.
UnreadPreview ReadLatestUnread(const std::wstring& programPath);

}  // namespace wechat_uia
