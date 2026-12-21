#pragma once

#include <array>

#include "core/IslandModel.h"

namespace aether::rendering
{
    struct RectF
    {
        float left{};
        float top{};
        float right{};
        float bottom{};

        [[nodiscard]] float Width() const noexcept
        {
            return right - left;
        }

        [[nodiscard]] float Height() const noexcept
        {
            return bottom - top;
        }
    };

    struct IslandLayout
    {
        RectF capsule{};
        RectF artwork{};
        RectF title{};
        RectF artist{};
        RectF waveform{};
        RectF progressTrack{};
        RectF elapsed{};
        RectF duration{};
        RectF previousButton{};
        RectF playPauseButton{};
        RectF nextButton{};
        // Idle-panel geometry: calendar region on the left, and the four
        // quick-toggle chips (Wi-Fi, Bluetooth, Airplane, Dark theme).
        RectF idlePanelCalendar{};
        std::array<RectF, 4> quickToggles{};
        // Volume/brightness slider tracks and their icon boxes (the volume
        // icon box is also the mute click target).
        RectF volumeSlider{};
        RectF brightnessSlider{};
        RectF volumeIcon{};
        RectF brightnessIcon{};
        // Detached circular satellite bubble for a second concurrent activity
        // (Apple Split Dynamic Island). Positioned to the right of `capsule`.
        RectF secondaryBubble{};
        float cornerRadius{};
        bool showArtwork{ false };
        bool showText{ false };
        bool showWaveform{ false };
        bool showProgress{ false };
        bool showControls{ false };
        bool showIdlePanel{ false };
        bool showSecondaryBubble{ false };

        [[nodiscard]] float TotalWidth() const noexcept
        {
            return showSecondaryBubble && secondaryBubble.right > capsule.right
                ? secondaryBubble.right - capsule.left
                : capsule.Width();
        }
    };

    // All geometry is expressed in device-independent pixels (96 DPI baseline)
    // relative to the capsule origin.
    [[nodiscard]] IslandLayout ComputeIslandLayout(
        core::IslandMode mode,
        bool callMode = false,
        bool hasSecondaryBubble = false);
}
