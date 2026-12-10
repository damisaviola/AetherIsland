#include "rendering/IslandLayout.h"

#include "core/AppConfig.h"

namespace aether::rendering
{
    namespace
    {
        RectF MakeRect(float left, float top, float width, float height) noexcept
        {
            return RectF{ left, top, left + width, top + height };
        }
    }

    IslandLayout ComputeIslandLayout(core::IslandMode mode)
    {
        IslandLayout layout;

        switch (mode)
        {
        case core::IslandMode::Idle:
        {
            const float width = static_cast<float>(config::kIdleCapsuleWidth);
            const float height = static_cast<float>(config::kIdleCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = height * 0.5f;
            return layout;
        }

        case core::IslandMode::Compact:
        {
            const float width = static_cast<float>(config::kCompactCapsuleWidth);
            const float height = static_cast<float>(config::kCompactCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = height * 0.5f;

            // Compact intentionally matches the idle pill footprint exactly:
            // playing media must not grow a larger pill than idle. Artwork
            // sits at the rounded left end of the pill with room to spare.
            layout.artwork = MakeRect(4.0f, 4.0f, 24.0f, 24.0f);
            layout.waveform = MakeRect(36.0f, 8.0f, width - 46.0f, 16.0f);

            layout.showArtwork = true;
            layout.showWaveform = true;
            return layout;
        }

        case core::IslandMode::Expanded:
        {
            const float width = static_cast<float>(config::kExpandedCapsuleWidth);
            const float height = static_cast<float>(config::kExpandedCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = static_cast<float>(config::kExpandedCornerRadius);

            layout.artwork = MakeRect(18.0f, 14.0f, 52.0f, 52.0f);
            layout.title = MakeRect(82.0f, 16.0f, width - 100.0f, 20.0f);
            layout.artist = MakeRect(82.0f, 38.0f, width - 100.0f, 15.0f);
            layout.waveform = MakeRect(82.0f, 58.0f, width - 100.0f, 20.0f);

            layout.progressTrack = MakeRect(18.0f, 92.0f, width - 36.0f, 4.0f);
            layout.elapsed = MakeRect(18.0f, 100.0f, 140.0f, 14.0f);
            layout.duration = MakeRect(width - 158.0f, 100.0f, 140.0f, 14.0f);

            constexpr float playCenterX = static_cast<float>(config::kExpandedCapsuleWidth) * 0.5f;
            constexpr float controlsCenterY = 134.0f;
            layout.playPauseButton = MakeRect(playCenterX - 17.0f, controlsCenterY - 17.0f, 34.0f, 34.0f);
            layout.previousButton = MakeRect(playCenterX - 62.0f, controlsCenterY - 15.0f, 30.0f, 30.0f);
            layout.nextButton = MakeRect(playCenterX + 32.0f, controlsCenterY - 15.0f, 30.0f, 30.0f);

            layout.showArtwork = true;
            layout.showText = true;
            layout.showProgress = true;
            layout.showControls = true;
            return layout;
        }

        case core::IslandMode::IdlePanel:
        {
            // Expanded width, taller than Expanded: calendar on the left;
            // time/date/battery, two sliders, and the 2×2 toggle chips in
            // the right column. The existing grow/shrink transition applies
            // unchanged (only the target size differs).
            const float width = static_cast<float>(config::kExpandedCapsuleWidth);
            const float height = static_cast<float>(config::kIdlePanelCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = static_cast<float>(config::kExpandedCornerRadius);

            layout.idlePanelCalendar = MakeRect(18.0f, 12.0f, 172.0f, 176.0f);

            // Symmetric slider rows: identical 24×24 icon boxes on the left,
            // identical tracks on the right, centers 20 DIP apart and each
            // icon box centered exactly on its track.
            layout.volumeIcon = MakeRect(206.0f, 75.0f, 24.0f, 24.0f);
            layout.brightnessIcon = MakeRect(206.0f, 95.0f, 24.0f, 24.0f);
            layout.volumeSlider = MakeRect(238.0f, 85.0f, 84.0f, 4.0f);
            layout.brightnessSlider = MakeRect(238.0f, 105.0f, 84.0f, 4.0f);

            constexpr float chipWidth = 56.0f;
            constexpr float chipHeight = 29.0f;
            constexpr float firstChipX = 206.0f;
            constexpr float firstChipY = 126.0f;
            for (int index = 0; index < 4; ++index)
            {
                const float chipX =
                    firstChipX + static_cast<float>(index % 2) * (chipWidth + 6.0f);
                const float chipY =
                    firstChipY + static_cast<float>(index / 2) * (chipHeight + 6.0f);
                layout.quickToggles[index] =
                    MakeRect(chipX, chipY, chipWidth, chipHeight);
            }

            layout.showIdlePanel = true;
            return layout;
        }
        }

        return layout;
    }
}
