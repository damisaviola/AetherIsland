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
        Expanded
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
        int percent{ -1 };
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
        // Real audio spectrum levels (0..1 per band) from loopback capture;
        // used instead of the synthesized animation when available.
        std::array<float, 5> waveformLevels{};
        bool waveformReal{ false };
        bool callMode{ false };
        bool callMuted{ false };
        bool callDeafened{ false };
    };
}
