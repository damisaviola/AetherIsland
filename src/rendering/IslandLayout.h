#pragma once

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
        float cornerRadius{};
        bool showArtwork{ false };
        bool showText{ false };
        bool showWaveform{ false };
        bool showProgress{ false };
        bool showControls{ false };
    };

    // All geometry is expressed in device-independent pixels (96 DPI baseline)
    // relative to the capsule origin.
    [[nodiscard]] IslandLayout ComputeIslandLayout(core::IslandMode mode);
}
