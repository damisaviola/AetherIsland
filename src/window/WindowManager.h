#pragma once

#include <windows.h>

#include <memory>
#include <string>

#include "core/IslandModel.h"
#include "media/AudioLevelService.h"
#include "media/MediaSessionService.h"
#include "media/VoiceSessionService.h"
#include "rendering/IslandLayout.h"
#include "rendering/IslandRenderer.h"
#include "rendering/LayeredSurface.h"

namespace aether::window
{
    class WindowManager final
    {
    public:
        WindowManager() = default;
        ~WindowManager();

        WindowManager(const WindowManager&) = delete;
        WindowManager& operator=(const WindowManager&) = delete;
        WindowManager(WindowManager&&) = delete;
        WindowManager& operator=(WindowManager&&) = delete;

        bool Create(HINSTANCE instance);
        int RunMessageLoop();

        [[nodiscard]] HWND Handle() const noexcept
        {
            return hwnd_;
        }

    private:
        static LRESULT CALLBACK StaticWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
        LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

        bool UpdateIsland();
        void SetMode(core::IslandMode mode);
        void BeginModeTransition(core::IslandMode target);
        [[nodiscard]] rendering::IslandLayout CurrentLayout(ULONGLONG now) const;
        [[nodiscard]] core::IslandAnimationParams CurrentAnimationParams(ULONGLONG now) const;
        [[nodiscard]] bool WaveformAnimationNeeded() const;
        [[nodiscard]] bool IsAnimationNeeded() const;
        void UpdateAnimationTimer();
        void StopAnimationTimer();
        void OnAnimationTimer();
        void HandleIslandClick(POINT clientPoint);
        [[nodiscard]] bool IsPointInProgressTrack(POINT clientPoint) const;
        [[nodiscard]] float FractionFromPoint(POINT clientPoint) const;
        void HandleMediaUpdate();
        bool ApplyMediaSnapshot();
        void UpdateProgressTimer();
        void StopProgressTimer();
        void UpdateClockTimer();
        void StopClockTimer();
        [[nodiscard]] bool IdleAnimationNeeded() const;
        HMONITOR SelectTargetMonitor() const;
        static UINT DpiForMonitor(HMONITOR monitor) noexcept;

        void AddTrayIcon();
        void RemoveTrayIcon();
        void ShowTrayMenu();
        void HandleTrayCommand(UINT command);

        HINSTANCE instance_{ nullptr };
        HWND hwnd_{ nullptr };
        HMONITOR targetMonitor_{ nullptr };
        UINT taskbarCreatedMessage_{ 0 };
        bool trayIconAdded_{ false };
        core::IslandMode mode_{ core::IslandMode::Idle };
        core::IslandMediaState media_{};
        std::shared_ptr<const core::ArtworkImage> artwork_;
        media::MediaSessionService mediaService_;
        media::AudioLevelService audioLevels_;
        media::VoiceSessionService voiceService_;
        media::VoiceCallInfo currentVoice_{};
        bool syntheticCall_{ false };
        rendering::IslandLayout layout_{};
        RECT capsuleRect_{};
        RECT previousButtonRect_{};
        RECT playPauseButtonRect_{};
        RECT nextButtonRect_{};
        RECT progressTrackRect_{};
        std::wstring lastLayoutLog_;
        std::wstring sourceAppId_;
        bool hasMediaSession_{ false };
        bool progressTimerActive_{ false };
        bool clockTimerActive_{ false };
        int lastClockMinute_{ -1 };
        core::BatteryInfo battery_{};
        bool scrubbing_{ false };
        float scrubFraction_{ 0.0f };
        bool isCallSession_{ false };
        bool callMicMuted_{ false };
        bool callDeafened_{ false };
        bool modeTransitionActive_{ false };
        bool trackTransitionActive_{ false };
        bool iconTransitionActive_{ false };
        bool animationTimerActive_{ false };
        bool hovered_{ false };
        float hoverAmount_{ 0.0f };
        ULONGLONG modeTransitionStart_{ 0 };
        ULONGLONG trackTransitionStart_{ 0 };
        ULONGLONG iconTransitionStart_{ 0 };
        ULONGLONG lastAnimationTick_{ 0 };
        ULONGLONG lastWaveformRender_{ 0 };
        ULONGLONG lastIdleRender_{ 0 };
        rendering::IslandLayout transitionFrom_{};
        rendering::IslandLayout transitionTo_{};
        rendering::LayeredSurface surface_;
        rendering::IslandRenderer renderer_;
    };
}
