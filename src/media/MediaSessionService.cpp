#include "media/MediaSessionService.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>

#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <string>
#include <system_error>

#include "utils/Logger.h"

namespace
{
    std::wstring FormatTicks(int64_t ticks)
    {
        const int64_t totalSeconds = ticks > 0 ? ticks / 10'000'000 : 0;
        const int64_t hours = totalSeconds / 3600;
        const int64_t minutes = (totalSeconds / 60) % 60;
        const int64_t seconds = totalSeconds % 60;

        wchar_t buffer[32]{};
        if (hours > 0)
        {
            ::swprintf_s(
                buffer,
                L"%lld:%02lld:%02lld",
                static_cast<long long>(hours),
                static_cast<long long>(minutes),
                static_cast<long long>(seconds));
        }
        else
        {
            ::swprintf_s(
                buffer,
                L"%lld:%02lld",
                static_cast<long long>(minutes),
                static_cast<long long>(seconds));
        }

        return buffer;
    }

    const wchar_t* PlaybackStatusName(
        winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus status) noexcept
    {
        using Status =
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

        switch (status)
        {
        case Status::Closed:
            return L"Closed";
        case Status::Opened:
            return L"Opened";
        case Status::Changing:
            return L"Changing";
        case Status::Stopped:
            return L"Stopped";
        case Status::Playing:
            return L"Playing";
        case Status::Paused:
            return L"Paused";
        }

        return L"Unknown";
    }
}

namespace aether::media
{
    struct MediaSessionService::WorkerState final
    {
        std::mutex mutex;
        std::condition_variable condition;
        bool stopping{ false };
        bool refreshRequested{ false };
        bool metadataRequested{ false };
        std::deque<CommandRequest> commands;
        std::atomic<HWND> window{ nullptr };
        std::atomic_bool uiPending{ false };
        UINT message{ 0 };

        void Request(bool includeMetadata) noexcept
        {
            {
                std::lock_guard<std::mutex> lock(mutex);
                refreshRequested = true;
                metadataRequested = metadataRequested || includeMetadata;
            }

            condition.notify_one();
        }

        void RequestCommand(Command command, float seekFraction = 0.0f)
        {
            {
                std::lock_guard<std::mutex> lock(mutex);
                commands.push_back(CommandRequest{ command, seekFraction });
            }

            condition.notify_one();
        }

        void Notify() noexcept
        {
            const HWND target = window.load(std::memory_order_acquire);
            if (target == nullptr)
            {
                return;
            }

            bool expected = false;
            if (!uiPending.compare_exchange_strong(
                    expected,
                    true,
                    std::memory_order_acq_rel,
                    std::memory_order_relaxed))
            {
                return;
            }

            if (::PostMessageW(target, message, 0, 0) == FALSE)
            {
                uiPending.store(false, std::memory_order_release);
            }
        }

        void Disable() noexcept
        {
            window.store(nullptr, std::memory_order_release);
        }
    };

    MediaSessionService::~MediaSessionService()
    {
        Shutdown();
    }

    bool MediaSessionService::Initialize(HWND owner, UINT updateMessage)
    {
        Shutdown();

        state_ = std::make_shared<WorkerState>();
        state_->message = updateMessage;
        state_->window.store(owner, std::memory_order_release);

        try
        {
            worker_ = std::thread([this, state = state_]()
            {
                WorkerMain(state);
            });
        }
        catch (const std::system_error&)
        {
            utils::Logger::Instance().Error(
                L"Failed to start the SMTC worker thread.");
            state_->Disable();
            state_.reset();
            return false;
        }

        return true;
    }

    void MediaSessionService::Shutdown()
    {
        if (state_)
        {
            state_->Disable();

            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->stopping = true;
            }

            state_->condition.notify_all();
        }

        if (worker_.joinable())
        {
            worker_.join();
        }

        state_.reset();

        {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            publishedSnapshot_ = {};
        }

        manager_ = nullptr;
        session_ = nullptr;
        managerSubscribed_ = false;
        sessionSubscribed_ = false;
        hadSession_ = false;
        lastPlaybackStatus_ = -1;
        lastError_ = S_OK;
        lastTrackSignature_.clear();
        artwork_.reset();
        artworkSignature_.clear();
        artworkAttempts_ = 0;
        workerSnapshot_ = {};
    }

    void MediaSessionService::Refresh()
    {
        if (state_)
        {
            state_->Request(true);
        }
    }

    void MediaSessionService::RefreshPlaybackState()
    {
        if (state_)
        {
            state_->Request(false);
        }
    }

    void MediaSessionService::TogglePlayPause()
    {
        if (state_)
        {
            state_->RequestCommand(Command::TogglePlayPause);
        }
    }

    void MediaSessionService::SkipNext()
    {
        if (state_)
        {
            state_->RequestCommand(Command::SkipNext);
        }
    }

    void MediaSessionService::SkipPrevious()
    {
        if (state_)
        {
            state_->RequestCommand(Command::SkipPrevious);
        }
    }

    void MediaSessionService::SeekTo(float fraction)
    {
        if (state_)
        {
            const float clamped = std::clamp(fraction, 0.0f, 1.0f);
            state_->RequestCommand(Command::Seek, clamped);
        }
    }

    void MediaSessionService::StopPlayback()
    {
        if (state_)
        {
            state_->RequestCommand(Command::Stop);
        }
    }

    void MediaSessionService::AcknowledgeUpdate() noexcept
    {
        if (state_)
        {
            state_->uiPending.store(false, std::memory_order_release);
        }
    }

    MediaSnapshot MediaSessionService::Snapshot() const
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        return publishedSnapshot_;
    }

    void MediaSessionService::WorkerMain(std::shared_ptr<WorkerState> state)
    {
        try
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Initializing the SMTC worker apartment failed.", error);
            state->Disable();
            return;
        }

        bool managerReady = AcquireManager();
        if (managerReady)
        {
            try
            {
                SubscribeToManager();
            }
            catch (const winrt::hresult_error& error)
            {
                ReportError(L"Subscribing to SMTC manager events failed.", error);
            }

            RefreshOnWorker(true);
            PublishSnapshot();
        }

        try
        {
            while (true)
            {
                bool includeMetadata = true;
                std::deque<CommandRequest> pendingCommands;
                {
                    std::unique_lock<std::mutex> lock(state->mutex);
                    state->condition.wait(lock, [&state]()
                    {
                        return state->stopping || state->refreshRequested ||
                            !state->commands.empty();
                    });

                    if (state->stopping)
                    {
                        break;
                    }

                    includeMetadata = state->metadataRequested;
                    state->refreshRequested = false;
                    state->metadataRequested = false;
                    pendingCommands.swap(state->commands);
                }

                if (!managerReady)
                {
                    managerReady = AcquireManager();
                    if (managerReady)
                    {
                        try
                        {
                            SubscribeToManager();
                        }
                        catch (const winrt::hresult_error& error)
                        {
                            ReportError(L"Subscribing to SMTC manager events failed.", error);
                        }

                        includeMetadata = true;
                    }
                }

                if (managerReady)
                {
                    for (const CommandRequest& request : pendingCommands)
                    {
                        if (ExecuteCommand(request.command, request.seekFraction))
                        {
                            includeMetadata = true;
                        }
                    }

                    RefreshOnWorker(includeMetadata);
                    PublishSnapshot();
                }
                else if (!pendingCommands.empty())
                {
                    utils::Logger::Instance().Warning(
                        L"Media control dropped because the SMTC manager is unavailable.");
                }
            }
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"The SMTC worker stopped after a Windows Runtime error.", error);
        }
        catch (...)
        {
            utils::Logger::Instance().Error(
                L"The SMTC worker stopped after a non-WinRT exception.");
        }

        UnsubscribeFromSession();
        UnsubscribeFromManager();
        manager_ = nullptr;
        session_ = nullptr;
        state->Disable();
        winrt::uninit_apartment();
    }

    bool MediaSessionService::AcquireManager()
    {
        if (manager_)
        {
            return true;
        }

        try
        {
            manager_ = Manager::RequestAsync().get();
            ClearError();
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Requesting the SMTC session manager failed.", error);
        }

        if (!manager_)
        {
            utils::Logger::Instance().Error(
                L"SMTC is unavailable. Media integration will stay idle.");
            return false;
        }

        return true;
    }

    void MediaSessionService::RefreshOnWorker(bool includeMetadata)
    {
        if (!manager_)
        {
            return;
        }

        if (!includeMetadata)
        {
            if (!session_ || !workerSnapshot_.hasSession)
            {
                RefreshOnWorker(true);
                return;
            }

            try
            {
                const auto playbackInfo = session_.GetPlaybackInfo();
                if (!playbackInfo)
                {
                    RefreshOnWorker(true);
                    return;
                }

                const PlaybackStatus status = playbackInfo.PlaybackStatus();
                SetPlaybackStatus(status);

                if (status == PlaybackStatus::Closed)
                {
                    RefreshOnWorker(true);
                    return;
                }

                workerSnapshot_.state.isPlaying = status == PlaybackStatus::Playing;
                workerSnapshot_.mediaActive =
                    ComputeMediaActive(status, workerSnapshot_.sourceAppId);
                ApplyTimeline(session_, workerSnapshot_.state, workerSnapshot_.state.isPlaying);

                if (!artwork_)
                {
                    const std::wstring signature =
                        workerSnapshot_.sourceAppId + L"|" +
                        workerSnapshot_.state.title + L"|" +
                        workerSnapshot_.state.artist + L"|" +
                        workerSnapshot_.state.album;
                    MaybeFetchArtwork(session_, signature);
                    workerSnapshot_.artwork = artwork_;
                }

                ClearError();
            }
            catch (const winrt::hresult_error& error)
            {
                ReportError(L"Refreshing playback state failed.", error);
                RefreshOnWorker(true);
            }

            return;
        }

        try
        {
            const Session selected = ChooseSession();
            if (!selected)
            {
                UnsubscribeFromSession();
                PublishEmptySession();
                return;
            }

            const bool sessionChanged =
                !sessionSubscribed_ ||
                !session_ ||
                !SameSession(session_, selected);

            if (sessionChanged)
            {
                UnsubscribeFromSession();
                session_ = selected;
                SubscribeToSession(session_);
                workerSnapshot_.state = {};
                workerSnapshot_.sourceAppId = session_.SourceAppUserModelId().c_str();
                workerSnapshot_.isCall = IsCallSource(workerSnapshot_.sourceAppId);
                artwork_.reset();
                artworkSignature_.clear();
                artworkAttempts_ = 0;
                lastTrackSignature_.clear();
                hadSession_ = false;
            }

            PlaybackStatus status = PlaybackStatus::Closed;
            try
            {
                const auto playbackInfo = session_.GetPlaybackInfo();
                if (!playbackInfo)
                {
                    UnsubscribeFromSession();
                    PublishEmptySession();
                    return;
                }

                status = playbackInfo.PlaybackStatus();
                ClearError();
            }
            catch (const winrt::hresult_error& error)
            {
                ReportError(L"Reading playback information failed.", error);
                UnsubscribeFromSession();
                PublishEmptySession();
                return;
            }

            SetPlaybackStatus(status);
            if (status == PlaybackStatus::Closed)
            {
                UnsubscribeFromSession();
                PublishEmptySession();
                return;
            }

            core::IslandMediaState state = workerSnapshot_.state;
            state.isPlaying = status == PlaybackStatus::Playing;
            LoadMetadata(session_, state);
            ApplyTimeline(session_, state, state.isPlaying);

            workerSnapshot_.state = std::move(state);
            workerSnapshot_.hasSession = true;
            workerSnapshot_.mediaActive =
                ComputeMediaActive(status, workerSnapshot_.sourceAppId);


            const std::wstring signature =
                workerSnapshot_.sourceAppId + L"|" +
                workerSnapshot_.state.title + L"|" +
                workerSnapshot_.state.artist + L"|" +
                workerSnapshot_.state.album;

            MaybeFetchArtwork(session_, signature);

            workerSnapshot_.artwork = artwork_;

            if (signature != lastTrackSignature_)
            {
                lastTrackSignature_ = signature;
                utils::Logger::Instance().Info(
                    L"Media track: " + workerSnapshot_.state.title +
                    L" - " + workerSnapshot_.state.artist +
                    L" (" + workerSnapshot_.state.album + L") from " +
                    workerSnapshot_.sourceAppId + L".");
            }

            hadSession_ = true;
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Refreshing the media session failed.", error);
        }
        catch (...)
        {
            utils::Logger::Instance().Error(
                L"Refreshing the media session failed with a non-WinRT exception.");
        }
    }

    bool MediaSessionService::ExecuteCommand(Command command, float seekFraction)
    {
        if (!session_ || !workerSnapshot_.hasSession)
        {
            RefreshOnWorker(true);
        }

        Session target = session_;
        if (target)
        {
            bool usable = false;
            try
            {
                const auto playbackInfo = target.GetPlaybackInfo();
                usable = playbackInfo &&
                    playbackInfo.PlaybackStatus() != PlaybackStatus::Closed;
            }
            catch (const winrt::hresult_error&)
            {
                usable = false;
            }

            if (!usable)
            {
                RefreshOnWorker(true);
                target = session_;
            }
        }

        if (!target)
        {
            utils::Logger::Instance().Warning(
                L"Media control ignored because no active media session is available.");
            return false;
        }

        const wchar_t* actionName = L"Unknown";
        const bool metadataNeeded =
            command == Command::SkipNext || command == Command::SkipPrevious;

        try
        {
            bool result = false;
            switch (command)
            {
            case Command::TogglePlayPause:
                actionName = L"TogglePlayPause";
                result = target.TryTogglePlayPauseAsync().get();
                break;
            case Command::SkipNext:
                actionName = L"SkipNext";
                result = target.TrySkipNextAsync().get();
                break;
            case Command::SkipPrevious:
                actionName = L"SkipPrevious";
                result = target.TrySkipPreviousAsync().get();
                break;
            case Command::Stop:
                actionName = L"Stop";
                result = target.TryStopAsync().get();
                break;
            case Command::Seek:
            {
                actionName = L"Seek";
                const auto timeline = target.GetTimelineProperties();
                if (!timeline)
                {
                    utils::Logger::Instance().Warning(
                        L"Seek ignored because timeline properties are unavailable.");
                    return false;
                }

                const int64_t startTicks = timeline.StartTime().count();
                const int64_t durationTicks = timeline.EndTime().count() - startTicks;
                if (durationTicks <= 0)
                {
                    utils::Logger::Instance().Warning(
                        L"Seek ignored because the media has no known duration.");
                    return false;
                }

                const double fraction = std::clamp(static_cast<double>(seekFraction), 0.0, 1.0);
                const int64_t positionTicks = startTicks +
                    static_cast<int64_t>(fraction * static_cast<double>(durationTicks));
                result = target.TryChangePlaybackPositionAsync(positionTicks).get();

                utils::Logger::Instance().Info(
                    L"Seek target: " +
                    FormatTicks(positionTicks - startTicks) + L".");
                break;
            }
            }

            utils::Logger::Instance().Info(
                std::wstring(L"Media control ") + actionName +
                L" sent to " + workerSnapshot_.sourceAppId + L": " +
                (result ? L"succeeded" : L"rejected or unsupported") + L".");
            return metadataNeeded && result;
        }
        catch (const winrt::hresult_error& error)
        {
            const std::wstring context =
                std::wstring(L"Sending media control ") + actionName + L" failed.";
            ReportError(context, error);
            return false;
        }
        catch (...)
        {
            utils::Logger::Instance().Error(
                L"Sending a media control failed with a non-WinRT exception.");
            return false;
        }
    }

    MediaSessionService::Session MediaSessionService::ChooseSession() const
    {
        Session current = manager_.GetCurrentSession();
        PlaybackStatus currentStatus = PlaybackStatus::Closed;
        bool currentAvailable = false;

        if (current)
        {
            try
            {
                const auto playbackInfo = current.GetPlaybackInfo();
                if (playbackInfo)
                {
                    currentStatus = playbackInfo.PlaybackStatus();
                    currentAvailable = currentStatus != PlaybackStatus::Closed;
                }
            }
            catch (const winrt::hresult_error&)
            {
                currentAvailable = false;
            }
        }

        if (currentAvailable && currentStatus == PlaybackStatus::Playing)
        {
            return current;
        }

        const auto sessions = manager_.GetSessions();
        if (!sessions)
        {
            return nullptr;
        }

        for (const auto& candidate : sessions)
        {
            try
            {
                const auto playbackInfo = candidate.GetPlaybackInfo();
                if (playbackInfo &&
                    playbackInfo.PlaybackStatus() == PlaybackStatus::Playing)
                {
                    return candidate;
                }
            }
            catch (const winrt::hresult_error&)
            {
                // Ignore sessions that disappear while enumerating.
            }
        }

        if (currentAvailable)
        {
            return current;
        }

        for (const auto& candidate : sessions)
        {
            try
            {
                const auto playbackInfo = candidate.GetPlaybackInfo();
                if (playbackInfo &&
                    playbackInfo.PlaybackStatus() != PlaybackStatus::Closed)
                {
                    return candidate;
                }
            }
            catch (const winrt::hresult_error&)
            {
                // Ignore sessions that disappear while enumerating.
            }
        }

        return nullptr;
    }

    void MediaSessionService::SubscribeToManager()
    {
        const auto state = state_;
        managerCurrentSessionToken_ = manager_.CurrentSessionChanged(
            [state](auto const&, auto const&)
            {
                if (state)
                {
                    state->Request(true);
                }
            });

        managerSessionsToken_ = manager_.SessionsChanged(
            [state](auto const&, auto const&)
            {
                if (state)
                {
                    state->Request(true);
                }
            });

        managerSubscribed_ = true;
    }

    void MediaSessionService::UnsubscribeFromManager()
    {
        if (!managerSubscribed_ || !manager_)
        {
            return;
        }

        manager_.CurrentSessionChanged(managerCurrentSessionToken_);
        manager_.SessionsChanged(managerSessionsToken_);
        managerCurrentSessionToken_ = {};
        managerSessionsToken_ = {};
        managerSubscribed_ = false;
    }

    void MediaSessionService::SubscribeToSession(const Session& session)
    {
        const auto state = state_;
        sessionSubscribed_ = true;

        mediaPropertiesToken_ = session.MediaPropertiesChanged(
            [state](auto const&, auto const&)
            {
                if (state)
                {
                    state->Request(true);
                }
            });

        playbackInfoToken_ = session.PlaybackInfoChanged(
            [state](auto const&, auto const&)
            {
                if (state)
                {
                    state->Request(false);
                }
            });

        timelineToken_ = session.TimelinePropertiesChanged(
            [state](auto const&, auto const&)
            {
                if (state)
                {
                    state->Request(false);
                }
            });
    }

    void MediaSessionService::UnsubscribeFromSession()
    {
        if (sessionSubscribed_ && session_)
        {
            session_.MediaPropertiesChanged(mediaPropertiesToken_);
            session_.PlaybackInfoChanged(playbackInfoToken_);
            session_.TimelinePropertiesChanged(timelineToken_);
        }

        session_ = nullptr;
        sessionSubscribed_ = false;
        mediaPropertiesToken_ = {};
        playbackInfoToken_ = {};
        timelineToken_ = {};
    }

    void MediaSessionService::LoadMetadata(
        const Session& session,
        core::IslandMediaState& state)
    {
        try
        {
            const auto properties = session.TryGetMediaPropertiesAsync().get();
            if (!properties)
            {
                state.title.clear();
                state.artist.clear();
                state.album.clear();
            }
            else
            {
                state.title = properties.Title().c_str();
                state.artist = properties.Artist().c_str();
                state.album = properties.AlbumTitle().c_str();
            }
            ClearError();
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Reading media properties failed.", error);
        }

        if (state.title.empty())
        {
            state.title = L"Unknown track";
        }

        if (state.artist.empty())
        {
            state.artist = L"Unknown artist";
        }
    }

    void MediaSessionService::MaybeFetchArtwork(
        const Session& session,
        const std::wstring& signature)
    {
        // A different track (or source) invalidates the previous cover even
        // though the SMTC session object is the same. Without this reset the
        // first successful image would stick to the pill for every following
        // track in that session, because the old artwork is non-null and the
        // fetch below would keep returning early.
        if (signature != artworkSignature_)
        {
            artwork_.reset();
            artworkSignature_ = signature;
            artworkAttempts_ = 0;
        }

        if (artwork_)
        {
            return;
        }

        // Some sources (notably web browsers playing YouTube) populate the
        // SMTC thumbnail asynchronously after the first metadata event, so
        // a single attempt at track start can miss ready artwork. Retry on
        // later refreshes, bounded so sources without artwork do not cause
        // repeated stream work forever.
        constexpr int kMaxArtworkAttempts = 12;
        if (artworkAttempts_ >= kMaxArtworkAttempts)
        {
            return;
        }

        ++artworkAttempts_;
        artwork_ = FetchArtwork(session);
    }

    std::shared_ptr<const core::ArtworkImage> MediaSessionService::FetchArtwork(
        const Session& session)
    {
        using BitmapAlphaMode = winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
        using BitmapBufferAccessMode = winrt::Windows::Graphics::Imaging::BitmapBufferAccessMode;
        using BitmapDecoder = winrt::Windows::Graphics::Imaging::BitmapDecoder;
        using BitmapPixelFormat = winrt::Windows::Graphics::Imaging::BitmapPixelFormat;

        constexpr uint64_t kMaxPixels = 4'000'000;

        try
        {
            const auto properties = session.TryGetMediaPropertiesAsync().get();
            if (!properties)
            {
                return nullptr;
            }

            const auto thumbnail = properties.Thumbnail();
            if (!thumbnail)
            {
                return nullptr;
            }

            const auto stream = thumbnail.OpenReadAsync().get();
            if (!stream)
            {
                return nullptr;
            }

            const auto decoder = BitmapDecoder::CreateAsync(stream).get();
            if (!decoder)
            {
                return nullptr;
            }

            const uint32_t width = decoder.PixelWidth();
            const uint32_t height = decoder.PixelHeight();
            const uint64_t pixelCount =
                static_cast<uint64_t>(width) * static_cast<uint64_t>(height);

            if (width == 0 || height == 0 || pixelCount > kMaxPixels)
            {
                utils::Logger::Instance().Warning(
                    L"Album artwork skipped because it is empty or too large: " +
                    std::to_wstring(width) + L"x" + std::to_wstring(height) + L".");
                return nullptr;
            }

            const auto bitmap = decoder.GetSoftwareBitmapAsync(
                BitmapPixelFormat::Bgra8,
                BitmapAlphaMode::Premultiplied).get();
            if (!bitmap)
            {
                return nullptr;
            }

            const auto buffer = bitmap.LockBuffer(BitmapBufferAccessMode::Read);
            const auto reference = buffer.CreateReference();
            const auto plane = buffer.GetPlaneDescription(0);
            const auto rowBytes = static_cast<uint32_t>(width * 4);

            if (plane.Stride < static_cast<int32_t>(rowBytes) ||
                plane.Height < static_cast<int32_t>(height))
            {
                return nullptr;
            }

            const auto* data = static_cast<const uint8_t*>(reference.data());
            if (data == nullptr)
            {
                return nullptr;
            }

            auto image = std::make_shared<core::ArtworkImage>();
            image->id = nextArtworkId_++;
            image->width = width;
            image->height = height;
            image->pixels.resize(static_cast<std::size_t>(rowBytes) * height);

            for (uint32_t row = 0; row < height; ++row)
            {
                std::memcpy(
                    image->pixels.data() + static_cast<std::size_t>(row) * rowBytes,
                    data + plane.StartIndex + static_cast<std::size_t>(row) * plane.Stride,
                    rowBytes);
            }

            utils::Logger::Instance().Info(
                L"Album artwork loaded (" + workerSnapshot_.sourceAppId + L"): " +
                std::to_wstring(width) + L"x" + std::to_wstring(height) + L".");
            return image;
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Reading album artwork failed.", error);
            return nullptr;
        }
        catch (...)
        {
            utils::Logger::Instance().Error(
                L"Reading album artwork failed with a non-WinRT exception.");
            return nullptr;
        }
    }

    void MediaSessionService::ApplyTimeline(
        const Session& session,
        core::IslandMediaState& state,
        bool isPlaying)
    {
        try
        {
            const auto timeline = session.GetTimelineProperties();
            if (!timeline)
            {
                state.elapsed = L"0:00";
                state.duration = L"0:00";
                state.progress = 0.0f;
                state.elapsedTicks = 0;
                state.durationTicks = 0;
                return;
            }

            const int64_t startTicks = timeline.StartTime().count();
            const int64_t endTicks = timeline.EndTime().count();
            int64_t positionTicks = timeline.Position().count();

            if (isPlaying)
            {
                const int64_t updatedTicks =
                    timeline.LastUpdatedTime().time_since_epoch().count();
                const int64_t nowTicks =
                    winrt::clock::now().time_since_epoch().count();

                if (updatedTicks > 0 && nowTicks > updatedTicks)
                {
                    positionTicks += nowTicks - updatedTicks;
                }
            }

            const int64_t durationTicks = std::max<int64_t>(0, endTicks - startTicks);
            const int64_t elapsedTicks = durationTicks > 0
                ? std::clamp<int64_t>(positionTicks - startTicks, 0, durationTicks)
                : 0;

            state.elapsed = FormatTicks(elapsedTicks);
            state.duration = FormatTicks(durationTicks);
            state.elapsedTicks = elapsedTicks;
            state.durationTicks = durationTicks;
            state.progress = durationTicks > 0
                ? static_cast<float>(
                    static_cast<double>(elapsedTicks) /
                    static_cast<double>(durationTicks))
                : 0.0f;
            ClearError();
        }
        catch (const winrt::hresult_error& error)
        {
            ReportError(L"Reading timeline properties failed.", error);
            state.elapsed = L"0:00";
            state.duration = L"0:00";
            state.progress = 0.0f;
            state.elapsedTicks = 0;
            state.durationTicks = 0;
        }
    }

    void MediaSessionService::SetPlaybackStatus(PlaybackStatus status)
    {
        const int value = static_cast<int>(status);
        if (value == lastPlaybackStatus_)
        {
            return;
        }

        lastPlaybackStatus_ = value;

        std::wstring message = L"Playback status: ";
        message.append(PlaybackStatusName(status));

        if (!workerSnapshot_.sourceAppId.empty())
        {
            message.append(L" (");
            message.append(workerSnapshot_.sourceAppId);
            message.append(L")");
        }

        message.append(L".");
        utils::Logger::Instance().Info(message);
    }

    void MediaSessionService::PublishEmptySession()
    {
        if (hadSession_ || workerSnapshot_.hasSession)
        {
            utils::Logger::Instance().Info(
                L"No active media session. The island will return to idle.");
        }

        workerSnapshot_ = {};
        artwork_.reset();
        artworkSignature_.clear();
        artworkAttempts_ = 0;
        lastTrackSignature_.clear();
        lastPlaybackStatus_ = -1;
        hadSession_ = false;
    }

    void MediaSessionService::PublishSnapshot()
    {
        {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            publishedSnapshot_ = workerSnapshot_;
        }

        if (state_)
        {
            state_->Notify();
        }
    }

    void MediaSessionService::ReportError(
        std::wstring_view context,
        const winrt::hresult_error& error)
    {
        const HRESULT code = static_cast<HRESULT>(error.code().value);
        if (code == lastError_)
        {
            return;
        }

        lastError_ = code;

        wchar_t codeText[16]{};
        ::swprintf_s(
            codeText,
            L"0x%08X",
            static_cast<unsigned int>(code));

        utils::Logger::Instance().Error(
            std::wstring(context.data(), context.size()) +
            L" HRESULT=" + codeText +
            L" " + error.message().c_str());
    }

    void MediaSessionService::ClearError() noexcept
    {
        lastError_ = S_OK;
    }

    bool MediaSessionService::SameSession(
        const Session& left,
        const Session& right) noexcept
    {
        if (!left || !right)
        {
            return !left && !right;
        }

        return winrt::get_abi(left) == winrt::get_abi(right);
    }

    bool MediaSessionService::IsCallSource(std::wstring_view sourceAppId) noexcept
    {
        std::wstring lowered(sourceAppId);
        for (wchar_t& character : lowered)
        {
            if (character >= L'A' && character <= L'Z')
            {
                character = static_cast<wchar_t>(character - L'A' + L'a');
            }
        }

        constexpr std::wstring_view kCallPatterns[] = {
            L"discord",
            L"zoom",
            L"teams",
            L"skype",
            L"whatsapp",
            L"telegram",
            L"signal",
            L"webex",
            L"gotomeeting",
            L"ringcentral",
        };

        for (const std::wstring_view pattern : kCallPatterns)
        {
            if (lowered.find(pattern) != std::wstring::npos)
            {
                return true;
            }
        }

        return false;
    }

    bool MediaSessionService::ComputeMediaActive(
        PlaybackStatus status,
        std::wstring_view sourceAppId) noexcept
    {
        if (IsCallSource(sourceAppId))
        {
            return status != PlaybackStatus::Closed &&
                status != PlaybackStatus::Stopped;
        }

        return status == PlaybackStatus::Playing ||
            status == PlaybackStatus::Changing;
    }
}
