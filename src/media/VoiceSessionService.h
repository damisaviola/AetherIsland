#pragma once

#include <windows.h>

#include <mutex>
#include <string>
#include <thread>

namespace aether::media
{
    struct VoiceCallInfo final
    {
        bool active{ false };
        std::wstring appDisplayName;
        std::wstring title;
        std::wstring subtitle;
        ULONGLONG sinceTick{ 0 };
    };

    // Reads the current Discord main window title (channel + server) so even
    // silent UIA-detected calls display rich channel/server context.
    void ReadDiscordContext(std::wstring& outTitle, std::wstring& outSubtitle);

    // Detects voice-call activity by polling WASAPI capture audio sessions:
    // known voice applications hold an active capture (microphone) session
    // while connected to a call. This works for applications such as
    // Discord that do not publish an SMTC session for voice. Changes are
    // announced to the owning window with a posted message.
    class VoiceSessionService final
    {
    public:
        VoiceSessionService() = default;
        ~VoiceSessionService();

        VoiceSessionService(const VoiceSessionService&) = delete;
        VoiceSessionService& operator=(const VoiceSessionService&) = delete;
        VoiceSessionService(VoiceSessionService&&) = delete;
        VoiceSessionService& operator=(VoiceSessionService&&) = delete;

        bool Start(HWND owner, UINT updateMessage);
        void Stop();

        [[nodiscard]] VoiceCallInfo Snapshot() const;

    private:
        void ThreadMain();

        std::thread thread_;
        bool stopping_{ false };
        HWND owner_{ nullptr };
        UINT updateMessage_{ 0 };

        mutable std::mutex snapshotMutex_;
        VoiceCallInfo published_{};
    };
}
