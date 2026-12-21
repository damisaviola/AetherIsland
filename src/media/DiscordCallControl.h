#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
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
    // and toggles the "Mute" / "Deafen" buttons in place. All UI Automation
    // work runs on a single persistent background worker thread with cached
    // COM/UIA objects so periodic refreshes never spawn threads or stall the
    // island's UI thread.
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

        // Stops the persistent worker cleanly before window destruction.
        void Stop();

        // User actions take priority over coalesced background refreshes.
        bool RequestEndCall();
        bool RequestToggleMute();
        bool RequestToggleDeafen();
        bool RequestRefresh();

        // Last state read from Discord; valid stays false until a read works.
        [[nodiscard]] DiscordVoiceState State() const noexcept;

    private:
        enum class Command
        {
            None,
            EndCall,
            ToggleMute,
            ToggleDeafen,
            Refresh
        };

        void EnsureWorkerStarted();
        bool Request(Command command);
        void WorkerMain();
        void PublishState(
            bool valid,
            bool connected,
            bool muted,
            bool deafened) noexcept;
        void PostNotification() noexcept;

        std::atomic<HWND> notifyWindow_{ nullptr };
        std::atomic<UINT> notifyMessage_{ 0 };

        std::mutex mutex_;
        std::condition_variable condition_;
        std::thread worker_;
        Command pendingAction_{ Command::None };
        bool refreshRequested_{ false };
        bool stopping_{ false };
        std::atomic<unsigned> state_{ 0 };
    };
}
