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

    IslandLayout ComputeIslandLayout(
        core::IslandMode mode,
        bool callMode,
        bool hasSecondaryBubble)
    {
        IslandLayout layout;

        const auto attachBubble = [&layout, hasSecondaryBubble](bool expandedStyle)
        {
            if (!hasSecondaryBubble)
            {
                return;
            }

            const float gap = static_cast<float>(
                expandedStyle ? config::kExpandedBubbleGap : config::kCompactBubbleGap);
            const float size = static_cast<float>(
                expandedStyle ? config::kExpandedBubbleSize : config::kCompactBubbleSize);
            const float top = expandedStyle ? 14.0f : 0.0f;
            layout.secondaryBubble = MakeRect(
                layout.capsule.right + gap,
                top,
                size,
                size);
            layout.showSecondaryBubble = true;
        };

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
            const float height = static_cast<float>(config::kCompactCapsuleHeight);
            if (callMode)
            {
                // Apple Dynamic Island compact call pill: glowing call badge +
                // pulsing live indicator & tabular timer on the left wing,
                // OLED negative space in the center, and multi-bar spectral
                // voice equalizer on the right wing.
                const float width = static_cast<float>(config::kCallCompactCapsuleWidth);
                layout.capsule = MakeRect(0.0f, 0.0f, width, height);
                layout.cornerRadius = height * 0.5f;

                layout.artwork = MakeRect(5.0f, 5.0f, 22.0f, 22.0f);
                layout.elapsed = MakeRect(32.0f, 0.0f, 88.0f, height);
                layout.waveform = MakeRect(width - 54.0f, 8.0f, 44.0f, 16.0f);

                layout.showArtwork = true;
                layout.showWaveform = true;
                attachBubble(false);
                return layout;
            }

            const float width = static_cast<float>(config::kCompactCapsuleWidth);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = height * 0.5f;

            // Compact intentionally matches the idle pill footprint exactly:
            // playing media must not grow a larger pill than idle. Artwork
            // sits at the rounded left end of the pill with room to spare.
            layout.artwork = MakeRect(4.0f, 4.0f, 24.0f, 24.0f);
            layout.waveform = MakeRect(36.0f, 8.0f, width - 46.0f, 16.0f);

            layout.showArtwork = true;
            layout.showWaveform = true;
            attachBubble(false);
            return layout;
        }

        case core::IslandMode::Expanded:
        {
            if (callMode)
            {
                // Apple Dynamic Island Expanded Call Card: 356×138 DIP capsule
                // with glossy Discord/Call orb + speaking rings, signal-bar
                // status eyebrow, server/channel & live green timer, recessed
                // 7-bar spectral voice pill on the right, and three symmetrical
                // Apple-glass action pills (Mute, Deafen, End) at the bottom.
                const float width = static_cast<float>(config::kCallExpandedCapsuleWidth);
                const float height = static_cast<float>(config::kCallExpandedCapsuleHeight);
                layout.capsule = MakeRect(0.0f, 0.0f, width, height);
                layout.cornerRadius = static_cast<float>(config::kCallExpandedCornerRadius);

                layout.artwork = MakeRect(16.0f, 16.0f, 46.0f, 46.0f);
                // Eyebrow status sits at y = 14..26; title & subtitle below it.
                layout.title = MakeRect(72.0f, 26.0f, width - 174.0f, 21.0f);
                layout.artist = MakeRect(72.0f, 47.0f, width - 174.0f, 17.0f);
                // Recessed right-side voice equalizer pill container.
                layout.waveform = MakeRect(width - 96.0f, 22.0f, 80.0f, 34.0f);

                constexpr float buttonTop = 85.0f;
                constexpr float buttonHeight = 38.0f;
                constexpr float buttonWidth = 104.0f;
                constexpr float buttonGap = 6.0f;
                constexpr float firstLeft = 16.0f;
                layout.previousButton = MakeRect(
                    firstLeft, buttonTop, buttonWidth, buttonHeight);
                layout.playPauseButton = MakeRect(
                    firstLeft + buttonWidth + buttonGap,
                    buttonTop,
                    buttonWidth,
                    buttonHeight);
                layout.nextButton = MakeRect(
                    firstLeft + (buttonWidth + buttonGap) * 2.0f,
                    buttonTop,
                    buttonWidth,
                    buttonHeight);

                layout.showArtwork = true;
                layout.showText = true;
                layout.showWaveform = true;
                layout.showProgress = false;
                layout.showControls = true;
                attachBubble(true);
                return layout;
            }

            // Authentic Apple Dynamic Island Expanded Now Playing layout:
            //  - Top-left concentric album art (58×58), vertically balanced
            //    title/artist in the middle, live mini equalizer top-right.
            //  - Inline timeline scrubber: [elapsed] [===-----] [duration].
            //  - Centered Apple Music transport controls below.
            const float width = static_cast<float>(config::kExpandedCapsuleWidth);
            const float height = static_cast<float>(config::kExpandedCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = static_cast<float>(config::kExpandedCornerRadius);

            layout.artwork = MakeRect(16.0f, 16.0f, 58.0f, 58.0f);
            layout.title = MakeRect(86.0f, 25.0f, width - 144.0f, 22.0f);
            layout.artist = MakeRect(86.0f, 49.0f, width - 144.0f, 16.0f);
            layout.waveform = MakeRect(width - 48.0f, 34.0f, 32.0f, 22.0f);

            layout.elapsed = MakeRect(16.0f, 89.0f, 44.0f, 14.0f);
            layout.progressTrack = MakeRect(64.0f, 94.0f, width - 128.0f, 4.5f);
            layout.duration = MakeRect(width - 60.0f, 89.0f, 44.0f, 14.0f);

            constexpr float playCenterX = static_cast<float>(config::kExpandedCapsuleWidth) * 0.5f;
            constexpr float controlsCenterY = 136.0f;
            layout.playPauseButton = MakeRect(playCenterX - 20.0f, controlsCenterY - 20.0f, 40.0f, 40.0f);
            layout.previousButton = MakeRect(playCenterX - 76.0f, controlsCenterY - 18.0f, 36.0f, 36.0f);
            layout.nextButton = MakeRect(playCenterX + 40.0f, controlsCenterY - 18.0f, 36.0f, 36.0f);

            layout.showArtwork = true;
            layout.showText = true;
            layout.showWaveform = true;
            layout.showProgress = true;
            layout.showControls = true;
            attachBubble(true);
            return layout;
        }

        case core::IslandMode::IdlePanel:
        {
            // Apple Control Center style idle panel: concentric calendar card
            // on the left; clock/date/battery header, two full-pill sliders,
            // and 2×2 capsule quick toggles in the right column — all aligned
            // to a uniform 14 DIP outer margin (14..186 vertically).
            const float width = static_cast<float>(config::kExpandedCapsuleWidth);
            const float height = static_cast<float>(config::kIdlePanelCapsuleHeight);
            layout.capsule = MakeRect(0.0f, 0.0f, width, height);
            layout.cornerRadius = static_cast<float>(config::kExpandedCornerRadius);

            layout.idlePanelCalendar = MakeRect(14.0f, 14.0f, 162.0f, 172.0f);

            // Full-pill Control Center sliders (26 DIP tall, icons embedded
            // inside the left cap; the volume icon cap also toggles mute).
            layout.volumeSlider = MakeRect(188.0f, 62.0f, 138.0f, 26.0f);
            layout.volumeIcon = MakeRect(188.0f, 62.0f, 28.0f, 26.0f);
            layout.brightnessSlider = MakeRect(188.0f, 94.0f, 138.0f, 26.0f);
            layout.brightnessIcon = MakeRect(188.0f, 94.0f, 28.0f, 26.0f);

            constexpr float chipWidth = 66.0f;
            constexpr float chipHeight = 26.0f;
            constexpr float firstChipX = 188.0f;
            constexpr float firstChipY = 128.0f;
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
            attachBubble(true);
            return layout;
        }
        }

        return layout;
    }
}
