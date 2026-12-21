#pragma once

#include <windows.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "core/IslandModel.h"
#include "media/AudioLevelService.h"
#include "media/DiscordCallControl.h"
#include "media/MediaSessionService.h"
#include "media/VoiceSessionService.h"
#include "rendering/IslandLayout.h"
#include "rendering/IslandRenderer.h"
#include "rendering/LayeredSurface.h"
#include "system/QuickSettingsService.h"
#include "window/AnimationPump.h"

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
        [[nodiscard]] rendering::IslandLayout CurrentLayout(uint64_t nowUs) const;
        [[nodiscard]] core::IslandAnimationParams CurrentAnimationParams(uint64_t nowUs) const;
        [[nodiscard]] bool WaveformAnimationNeeded() const;
        [[nodiscard]] bool IsAnimationNeeded() const;
        void UpdateAnimationTimer();
        void StopAnimationTimer();
        void OnAnimationTimer();
        void UpdateBrightnessMonitoring();
        void InvalidateMonitorCache() noexcept;
        bool EnsureMonitorCache();
        void HandleIslandClick(POINT clientPoint);
        void SwitchToSecondaryActivity();
        [[nodiscard]] bool ShowingCall() const noexcept;
        [[nodiscard]] bool ShowingMusic() const noexcept;
        [[nodiscard]] core::SecondaryBubbleKind ActiveSecondaryBubbleKind() const noexcept;
        void HandleQuickToggleClick(int index);
        [[nodiscard]] int QuickToggleIndexAt(POINT clientPoint) const noexcept;
        [[nodiscard]] float SliderFractionForPoint(
            POINT clientPoint, const RECT& trackRect) const noexcept;
        void ApplySliderDrag(POINT clientPoint, bool volume);
        [[nodiscard]] bool IsPointInProgressTrack(POINT clientPoint) const;
        [[nodiscard]] float FractionFromPoint(POINT clientPoint) const;
        void HandleMediaUpdate();
        bool ApplyMediaSnapshot();
        void HandleQuickSettingsChange(WPARAM reason);
        void ShowIdleOsd(core::IdleOsdKind kind, float value, int percent);
        void ResetIdleOsd();
        // Re-reads the power status and shows the charger OSD when the AC
        // plug state changed while the idle pill is visible. Returns true
        // when an OSD was started.
        bool RefreshBattery();
        void UpdateProgressTimer();
        void StopProgressTimer();
        void UpdateClockTimer();
        void StopClockTimer();
        void UpdateCallStateTimer();
        void StopCallStateTimer();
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
        RECT cachedWorkArea_{};
        UINT cachedDpi_{ USER_DEFAULT_SCREEN_DPI };
        bool monitorCacheValid_{ false };
        UINT taskbarCreatedMessage_{ 0 };
        bool trayIconAdded_{ false };
        core::IslandMode mode_{ core::IslandMode::Idle };
        core::IslandMediaState media_{};
        std::shared_ptr<const core::ArtworkImage> artwork_;
        media::MediaSessionService mediaService_;
        media::AudioLevelService audioLevels_;
        media::VoiceSessionService voiceService_;
        media::VoiceCallInfo currentVoice_{};
        media::DiscordCallControl discordCallControl_;
        system::QuickSettingsService quickSettings_;
        AnimationPump animationPump_;
        bool syntheticCall_{ false };
        rendering::IslandLayout layout_{};
        RECT capsuleRect_{};
        RECT secondaryBubbleRect_{};
        RECT previousButtonRect_{};
        RECT playPauseButtonRect_{};
        RECT nextButtonRect_{};
        RECT progressTrackRect_{};
        std::array<RECT, 4> quickToggleRects_{};
        RECT volumeSliderRect_{};
        RECT brightnessSliderRect_{};
        RECT volumeIconRect_{};
        std::wstring lastLayoutLog_;
        std::wstring sourceAppId_;
        bool hasMediaSession_{ false };
        bool progressTimerActive_{ false };
        bool clockTimerActive_{ false };
        bool callStateTimerActive_{ false };
        UINT callStateIntervalMs_{ 0 };
        bool uiaDiscordCall_{ false };
        ULONGLONG uiaDiscordCallSinceTick_{ 0 };
        int discordDisconnectMisses_{ 0 };
        int lastClockMinute_{ -1 };
        core::BatteryInfo battery_{};
        bool batteryBaselineReady_{ false };
        bool scrubbing_{ false };
        float scrubFraction_{ 0.0f };
        bool isCallSession_{ false };
        bool hasMusic_{ false };
        core::IslandActivity primaryActivity_{ core::IslandActivity::None };
        core::SecondaryBubbleKind transitionBubbleKind_{ core::SecondaryBubbleKind::None };
        bool callMicMuted_{ false };
        bool callDeafened_{ false };
        bool modeTransitionActive_{ false };
        bool trackTransitionActive_{ false };
        bool iconTransitionActive_{ false };
        bool animationTimerActive_{ false };
        bool hovered_{ false };
        bool hoveredSecondaryBubble_{ false };
        core::IslandControl hoveredControl_{ core::IslandControl::None };
        bool hoveredProgress_{ false };
        int hoveredToggle_{ -1 };
        int hoveredSlider_{ -1 };
        bool draggingVolume_{ false };
        bool draggingBrightness_{ false };
        int dragVolumePercent_{ -1 };
        int dragBrightnessPercent_{ -1 };
        float hoverAmount_{ 0.0f };
        std::array<float, 5> smoothedWaveformLevels_{};
        bool waveformHasLiveSignal_{ false };
        float callSpeakingLevel_{ 0.0f };
        uint64_t modeTransitionStartUs_{ 0 };
        uint64_t trackTransitionStartUs_{ 0 };
        uint64_t iconTransitionStartUs_{ 0 };
        uint64_t lastAnimationTickUs_{ 0 };
        uint64_t lastWaveformRenderUs_{ 0 };
        ULONGLONG lastIdleRender_{ 0 };
        // Transient mini OSD: kind/value/target plus high-resolution
        // timestamps (microseconds from QueryPerformanceCounter) driving the
        // crossfade and auto-dismiss so the fade stays smooth across 8 ms
        // animation-pump ticks.
        core::IdleOsdKind idleOsdKind_{ core::IdleOsdKind::None };
        float idleOsdValue_{ 0.0f };
        float idleOsdTarget_{ 0.0f };
        int idleOsdPercent_{ 0 };
        uint64_t idleOsdShownAtUs_{ 0 };
        uint64_t idleOsdLastChangeUs_{ 0 };
        uint64_t lastOsdRenderUs_{ 0 };
        // Baseline for deciding whether a quick-settings notification is a
        // real change (and which OSD to show).
        system::QuickSettingsState lastQuickSettings_{};
        bool quickSettingsBaselineReady_{ false };
        rendering::IslandLayout transitionFrom_{};
        rendering::IslandLayout transitionTo_{};
        rendering::LayeredSurface surface_;
        rendering::IslandRenderer renderer_;
    };
}
