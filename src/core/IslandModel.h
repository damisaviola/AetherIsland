#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace aether::core
{
    enum class IslandMode
    {
        Idle,
        Compact,
        Expanded,
        // Clicking the idle pill opens this detail panel (calendar, battery
        // estimate, quick toggles) at the expanded size. It is a peer of
        // Idle, not of Expanded: it only exists while nothing is playing.
        IdlePanel
    };

    enum class IslandActivity
    {
        None,
        Music,
        Call
    };

    // Content shown in the detached circular satellite bubble when two
    // activities coexist (Apple Split Dynamic Island).
    enum class SecondaryBubbleKind
    {
        None,
        Music,
        Call
    };

    // Expanded-state control currently under the pointer. Used to render the
    // hover tooltip that names the button ("Mute", "End call", ...).
    enum class IslandControl
    {
        None,
        Previous,
        PlayPause,
        Next,
        Microphone,
        Deafen,
        Hangup
    };

    // Transient content shown inside the idle pill when a system value
    // changes (volume/brightness/mute, charger plugged/unplugged), then
    // crossfaded back to the clock.
    enum class IdleOsdKind
    {
        None,
        Volume,
        Brightness,
        Muted,
        Charging,
        OnBattery
    };

    struct IslandMediaState
    {
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        std::wstring elapsed;
        std::wstring duration;
        float progress{ 0.0f };
        bool isPlaying{ false };

        [[nodiscard]] bool operator==(const IslandMediaState&) const noexcept = default;

        // Raw timeline positions in 100 ns ticks (same units as
        // GlobalSystemMediaTransportControlsSessionTimelineProperties).
        int64_t elapsedTicks{ 0 };
        int64_t durationTicks{ 0 };
    };

    // Decoded album artwork in BGRA premultiplied format with tightly packed
    // rows (stride == width * 4). The id increases for every newly fetched
    // image so renderers can detect when their cached bitmap is stale.
    struct ArtworkImage final
    {
        uint64_t id{ 0 };
        uint32_t width{ 0 };
        uint32_t height{ 0 };
        std::vector<uint8_t> pixels;
    };

    [[nodiscard]] const wchar_t* ToString(IslandMode mode) noexcept;

    // Battery state for the idle clock pill. percent is -1 when unknown.
    struct BatteryInfo final
    {
        bool present{ false };
        bool charging{ false };
        // True while the machine is running from AC power, independent of
        // whether the battery is actively charging (full or charge-limited).
        bool pluggedIn{ false };
        int percent{ -1 };
        // Minutes of runtime left while discharging; -1 when Windows does
        // not report an estimate.
        int estimatedMinutes{ -1 };
    };

    // Per-frame animation state consumed by the renderer. Defaults describe a
    // settled frame with no transition running.
    struct IslandAnimationParams final
    {
        float contentOpacity{ 1.0f };
        float contentOffsetY{ 0.0f };
        float playPauseIconOpacity{ 1.0f };
        float playPauseIconScale{ 1.0f };
        float hoverAmount{ 0.0f };
        float waveformPhaseSeconds{ 0.0f };
        bool waveformAnimated{ false };
        float idlePhaseSeconds{ 0.0f };
        // Mini OSD inside the idle/compact pill: alpha crossfades against the
        // underlying content, osdValue animates the full-pill fill, osdPercent
        // is the immediate readout, and osdElapsedSeconds drives plug-in/out
        // sweep and shimmer animations.
        IdleOsdKind idleOsdKind{ IdleOsdKind::None };
        float idleOsdAlpha{ 0.0f };
        float idleOsdValue{ 0.0f };
        float idleOsdElapsedSeconds{ 0.0f };
        int idleOsdPercent{ 0 };
        // Real audio spectrum levels (0..1 per band) from loopback capture;
        // used instead of the synthesized animation when available.
        std::array<float, 5> waveformLevels{};
        bool waveformReal{ false };
        bool callMode{ false };
        bool callMuted{ false };
        bool callDeafened{ false };
        float callSpeakingLevel{ 0.0f };
        std::wstring callAppName;
        std::wstring callSubtitle;
        std::wstring callDuration;
        // Split Dynamic Island satellite bubble state (coexisting second
        // activity so Call, Music, and Control Center never collide).
        SecondaryBubbleKind secondaryBubbleKind{ SecondaryBubbleKind::None };
        bool secondaryBubbleHovered{ false };
        float secondaryBubbleOpacity{ 1.0f };
        IslandControl hoveredControl{ IslandControl::None };
        bool progressHovered{ false };
        // Idle-panel quick toggles (Wi-Fi, Bluetooth, Airplane, Dark theme).
        // hoveredToggle is 0..3, or -1 when the pointer is not over a chip.
        int idlePanelHoveredToggle{ -1 };
        // 0 = volume slider, 1 = brightness slider, -1 = neither.
        int idlePanelHoveredSlider{ -1 };
        bool wifiAvailable{ false };
        bool wifiOn{ false };
        bool bluetoothAvailable{ false };
        bool bluetoothOn{ false };
        bool airplaneAvailable{ false };
        bool airplaneOn{ false };
        bool darkTheme{ false };
        // Idle-panel sliders. Values are only meaningful when the matching
        // available flag is set; brightness is -1 when unknown.
        float volume{ 0.0f };
        bool volumeAvailable{ false };
        bool volumeMuted{ false };
        int brightness{ -1 };
        bool brightnessAvailable{ false };
    };
}
