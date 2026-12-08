#pragma once

#include <windows.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/base.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "core/IslandModel.h"

namespace aether::media
{
    struct MediaSnapshot final
    {
        core::IslandMediaState state;
        std::shared_ptr<const core::ArtworkImage> artwork;
        std::wstring sourceAppId;
        bool hasSession{ false };
        // True only while playback is actively running (Playing, or the
        // transient Changing state during a track switch). Paused/stopped
        // sessions report false so the island returns to idle. Call sessions
        // (voice apps) stay active in any non-closed state.
        bool mediaActive{ false };
        bool isCall{ false };
    };

    // Owns a worker thread that talks to SMTC. SMTC calls and event
    // subscriptions are confined to that thread; the UI only reads published
    // snapshots and is notified with a window message.
    class MediaSessionService final
    {
    public:
        MediaSessionService() = default;
        ~MediaSessionService();

        MediaSessionService(const MediaSessionService&) = delete;
        MediaSessionService& operator=(const MediaSessionService&) = delete;
        MediaSessionService(MediaSessionService&&) = delete;
        MediaSessionService& operator=(MediaSessionService&&) = delete;

        bool Initialize(HWND owner, UINT updateMessage);
        void Shutdown();

        // Queues a full metadata refresh on the worker thread.
        void Refresh();

        // Queues a lightweight playback/timeline refresh on the worker thread.
        void RefreshPlaybackState();

        // Queues transport commands for the worker thread. Commands execute
        // against the session the island is currently displaying; failures
        // are logged and never crash the UI thread.
        void TogglePlayPause();
        void SkipNext();
        void SkipPrevious();
        void StopPlayback();

        // Queues a seek to a 0..1 fraction of the current timeline. The
        // fraction is clamped and converted to an absolute position on the
        // worker thread, where the live timeline is read.
        void SeekTo(float fraction);

        // Clears the coalescing flag after the owning window handles a media
        // notification, so later changes can post another notification.
        void AcknowledgeUpdate() noexcept;

        [[nodiscard]] MediaSnapshot Snapshot() const;

    private:
        using Manager =
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
        using Session =
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
        using PlaybackStatus =
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

        struct WorkerState;

        enum class Command
        {
            TogglePlayPause,
            SkipNext,
            SkipPrevious,
            Seek,
            Stop,
        };

        struct CommandRequest
        {
            Command command;
            float seekFraction{ 0.0f };
        };

        void WorkerMain(std::shared_ptr<WorkerState> state);
        bool AcquireManager();
        [[nodiscard]] Session ChooseSession() const;
        void SubscribeToManager();
        void UnsubscribeFromManager();
        void SubscribeToSession(const Session& session);
        void UnsubscribeFromSession();
        void RefreshOnWorker(bool includeMetadata);
        [[nodiscard]] bool ExecuteCommand(Command command, float seekFraction);
        void LoadMetadata(const Session& session, core::IslandMediaState& state);
        [[nodiscard]] std::shared_ptr<const core::ArtworkImage> FetchArtwork(
            const Session& session);
        void MaybeFetchArtwork(const Session& session, const std::wstring& signature);
        void ApplyTimeline(const Session& session, core::IslandMediaState& state, bool isPlaying);
        void SetPlaybackStatus(PlaybackStatus status);
        void PublishEmptySession();
        void PublishSnapshot();
        void ReportError(std::wstring_view context, const winrt::hresult_error& error);
        void ClearError() noexcept;
        [[nodiscard]] static bool SameSession(
            const Session& left,
            const Session& right) noexcept;
        [[nodiscard]] static bool IsCallSource(std::wstring_view sourceAppId) noexcept;
        [[nodiscard]] static bool ComputeMediaActive(
            PlaybackStatus status,
            std::wstring_view sourceAppId) noexcept;

        std::thread worker_;
        std::shared_ptr<WorkerState> state_;

        mutable std::mutex snapshotMutex_;
        MediaSnapshot publishedSnapshot_{};

        // Worker-thread-only state.
        Manager manager_{ nullptr };
        Session session_{ nullptr };
        winrt::event_token managerCurrentSessionToken_{};
        winrt::event_token managerSessionsToken_{};
        winrt::event_token mediaPropertiesToken_{};
        winrt::event_token playbackInfoToken_{};
        winrt::event_token timelineToken_{};
        MediaSnapshot workerSnapshot_{};
        std::shared_ptr<const core::ArtworkImage> artwork_;
        std::wstring artworkSignature_;
        int artworkAttempts_{ 0 };
        uint64_t nextArtworkId_{ 1 };
        std::wstring lastTrackSignature_;
        HRESULT lastError_{ S_OK };
        int lastPlaybackStatus_{ -1 };
        bool managerSubscribed_{ false };
        bool sessionSubscribed_{ false };
        bool hadSession_{ false };
    };
}
