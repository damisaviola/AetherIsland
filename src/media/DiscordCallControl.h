#pragma once

#include <windows.h>

#include <atomic>
#include <thread>

namespace aether::media
{
    // Authoritative voice state read from Discord's own voice panel, so the
    // island never guesses what the client is doing. `connected` tells whether
    // the client is in a voice channel (its panel is present).
    struct DiscordVoiceState
    {
        bool valid{ false };
        bool connected{ false };
        bool muted{ false };
        bool deafened{ false };
    };

    // Controls a Discord voice call through the accessibility tree that the
    // desktop client publishes: ends the call through the "Disconnect" button
    // and toggles the "Mute" / "Deafen" buttons in place. UI Automation calls
    // are cross-process and can block, so all work runs on a short-lived
    // worker thread and never stalls the island's UI thread.
    class DiscordCallControl final
    {
    public:
        DiscordCallControl() = default;
        ~DiscordCallControl();

        DiscordCallControl(const DiscordCallControl&) = delete;
        DiscordCallControl& operator=(const DiscordCallControl&) = delete;
        DiscordCallControl(DiscordCallControl&&) = delete;
        DiscordCallControl& operator=(DiscordCallControl&&) = delete;

        // The worker posts `message` after a command or refresh finishes and
        // the newest state is available through State().
        void SetNotifyWindow(HWND window, UINT message) noexcept;

        // Each returns false when another request is still running.
        bool RequestEndCall();
        bool RequestToggleMute();
        bool RequestToggleDeafen();
        bool RequestRefresh();

        // Last state read from Discord; valid stays false until a read works.
        [[nodiscard]] DiscordVoiceState State() const noexcept;

    private:
        enum class Command
        {
            EndCall,
            ToggleMute,
            ToggleDeafen,
            Refresh
        };

        bool Request(Command command);
        void RunRequest(Command command);
        void PublishState(
            bool valid,
            bool connected,
            bool muted,
            bool deafened) noexcept;
        void PostNotification() noexcept;

        HWND notifyWindow_{ nullptr };
        UINT notifyMessage_{ 0 };
        std::thread worker_;
        std::atomic<bool> busy_{ false };
        std::atomic<unsigned> state_{ 0 };
    };
}
