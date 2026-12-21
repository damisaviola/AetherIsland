#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <memory>
#include <string>

#include "core/IslandModel.h"
#include "rendering/IslandLayout.h"

namespace aether::rendering
{
    class LayeredSurface;

    class IslandRenderer final
    {
    public:
        IslandRenderer() = default;
        ~IslandRenderer();

        IslandRenderer(const IslandRenderer&) = delete;
        IslandRenderer& operator=(const IslandRenderer&) = delete;
        IslandRenderer(IslandRenderer&&) = delete;
        IslandRenderer& operator=(IslandRenderer&&) = delete;

        bool Initialize();
        void Shutdown();

        bool Render(
            LayeredSurface& surface,
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            core::IslandMode mode,
            UINT dpi,
            const std::shared_ptr<const core::ArtworkImage>& artwork,
            const core::IslandAnimationParams& animation,
            const core::BatteryInfo& battery);

    private:
        template <typename T>
        using ComPtr = Microsoft::WRL::ComPtr<T>;

        bool CreateDeviceResources();
        void ReleaseDeviceResources();
        void EnsureArtworkBitmap(const std::shared_ptr<const core::ArtworkImage>& artwork);
        bool CreateTextFormats();

        HRESULT DrawFrame(
            LayeredSurface& surface,
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            core::IslandMode mode,
            UINT dpi,
            const std::shared_ptr<const core::ArtworkImage>& artwork,
            const core::IslandAnimationParams& animation,
            const core::BatteryInfo& battery);

        void DrawCapsule(
            const IslandLayout& layout,
            float hoverAmount,
            bool callMode,
            bool callMuted);
        void DrawContent(
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            core::IslandMode mode,
            const std::shared_ptr<const core::ArtworkImage>& artwork,
            const core::IslandAnimationParams& animation,
            const core::BatteryInfo& battery);
        void DrawSecondaryBubble(
            const IslandLayout& layout,
            const std::shared_ptr<const core::ArtworkImage>& artwork,
            const core::IslandAnimationParams& animation);
        void DrawArtwork(
            const IslandLayout& layout,
            core::IslandMode mode,
            const std::shared_ptr<const core::ArtworkImage>& image,
            const core::IslandAnimationParams& animation);
        void DrawCallAvatar(
            const IslandLayout& layout,
            core::IslandMode mode,
            const core::IslandAnimationParams& animation);
        void DrawCallCompactTimer(
            const IslandLayout& layout,
            const core::IslandAnimationParams& animation);
        void DrawCallExpandedHeader(
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            const core::IslandAnimationParams& animation);
        void DrawCallSpectralWaveform(
            const RectF& bounds,
            core::IslandMode mode,
            const core::IslandAnimationParams& animation);
        void DrawCallHandsetGlyph(
            D2D1_POINT_2F center,
            float scale,
            float rotationDegrees,
            const D2D1_COLOR_F& color);
        void DrawCallMicGlyph(
            D2D1_POINT_2F center,
            float scale,
            bool muted,
            const D2D1_COLOR_F& color,
            const D2D1_COLOR_F& slashColor,
            const D2D1_COLOR_F& cutoutColor);
        void DrawCallDeafenGlyph(
            D2D1_POINT_2F center,
            float scale,
            bool deafened,
            const D2D1_COLOR_F& color,
            const D2D1_COLOR_F& slashColor,
            const D2D1_COLOR_F& cutoutColor);
        void DrawCallDiscordEmblem(
            D2D1_POINT_2F center,
            float scale,
            const D2D1_COLOR_F& bodyColor,
            const D2D1_COLOR_F& eyeColor);
        void EnsureCapsuleGeometry(const RectF& capsule, float cornerRadius);
        void EnsureRimBrush(
            const RectF& capsule,
            float hoverAmount,
            bool callMode,
            bool callMuted);
        void EnsureGlowBrush(
            D2D1_POINT_2F center,
            float radiusX,
            float radiusY,
            const D2D1_COLOR_F& color,
            float peakAlpha);
        void EnsureSecondaryGlowBrush(
            D2D1_POINT_2F center,
            float radiusX,
            float radiusY,
            const D2D1_COLOR_F& color,
            float peakAlpha);
        void EnsureCallIconGeometries();
        void DrawClock(
            const IslandLayout& layout,
            const core::BatteryInfo& battery,
            const core::IslandAnimationParams& animation);
        void DrawIdleOsd(
            const IslandLayout& layout,
            const core::IslandAnimationParams& animation);
        void DrawIdlePanel(
            const IslandLayout& layout,
            const core::BatteryInfo& battery,
            const core::IslandAnimationParams& animation);
        void DrawToggleIcon(
            int index,
            D2D1_POINT_2F center,
            float radius,
            const D2D1_COLOR_F& color);
        void DrawClockGlyph(
            D2D1_POINT_2F center,
            float radius,
            const SYSTEMTIME& time,
            float phaseSeconds,
            float opacity);
        void DrawWaveform(
            const RectF& bounds,
            bool isPlaying,
            bool animated,
            float phaseSeconds,
            const std::array<float, 5>* levels,
            const D2D1_COLOR_F* activeColor = nullptr);
        void DrawProgress(
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            bool hovered);
        void DrawControls(
            const IslandLayout& layout,
            bool isPlaying,
            float iconOpacity,
            float iconScale,
            bool callMode,
            bool callMuted,
            bool callDeafened,
            core::IslandControl hoveredControl);
        void DrawControlTooltip(
            const IslandLayout& layout,
            core::IslandControl control,
            bool callMuted,
            bool callDeafened);
        void EnsureEndCallBitmap();
        void DrawPlayPauseIcon(D2D1_POINT_2F center, bool isPlaying);
        void DrawSkipIcon(D2D1_POINT_2F center, bool forward);
        void DrawTextLine(
            const std::wstring& text,
            IDWriteTextFormat* format,
            const RectF& bounds,
            const D2D1_COLOR_F& color);

        bool initialized_{ false };
        ComPtr<ID2D1Factory> d2dFactory_;
        ComPtr<IDWriteFactory> writeFactory_;
        ComPtr<ID2D1StrokeStyle> roundCapStroke_;
        ComPtr<ID2D1DCRenderTarget> renderTarget_;
        ComPtr<ID2D1SolidColorBrush> brush_;

        ComPtr<IDWriteTextFormat> compactTitleFormat_;
        ComPtr<IDWriteTextFormat> compactArtistFormat_;
        ComPtr<IDWriteTextFormat> expandedTitleFormat_;
        ComPtr<IDWriteTextFormat> expandedArtistFormat_;
        ComPtr<IDWriteTextFormat> timeFormat_;
        ComPtr<IDWriteTextFormat> timeTrailingFormat_;
        ComPtr<IDWriteTextFormat> compactGlyphFormat_;
        ComPtr<IDWriteTextFormat> expandedGlyphFormat_;
        ComPtr<IDWriteTextFormat> clockFormat_;
        ComPtr<IDWriteTextFormat> batteryPercentFormat_;
        ComPtr<IDWriteTextFormat> panelTitleFormat_;
        ComPtr<IDWriteTextFormat> panelClockFormat_;
        ComPtr<IDWriteTextFormat> toggleIconFormat_;
        ComPtr<IDWriteTextFormat> panelIconFormat_;
        ComPtr<IDWriteTextFormat> tooltipFormat_;
        ComPtr<IDWriteTextFormat> callTimerFormat_;
        ComPtr<IDWriteTextFormat> callButtonLabelFormat_;
        ComPtr<IDWriteTextFormat> callSubtitleFormat_;
        ComPtr<IDWriteTextFormat> callEyebrowFormat_;

        ComPtr<IDWriteInlineObject> compactTitleTrimming_;
        ComPtr<IDWriteInlineObject> compactArtistTrimming_;
        ComPtr<IDWriteInlineObject> expandedTitleTrimming_;
        ComPtr<IDWriteInlineObject> expandedArtistTrimming_;

        // Cached geometries & gradient brushes so 30-60 fps waveform and call
        // frames allocate zero COM objects on the hot path.
        ComPtr<ID2D1RoundedRectangleGeometry> cachedCapsuleGeometry_;
        RectF cachedCapsuleRect_{};
        float cachedCapsuleRadius_{ -1.0f };

        ComPtr<ID2D1EllipseGeometry> cachedBubbleClipGeometry_;
        RectF cachedBubbleClipRect_{};

        ComPtr<ID2D1LinearGradientBrush> cachedRimBrush_;
        float cachedRimTop_{ -1.0f };
        float cachedRimBottom_{ -1.0f };
        int cachedRimHoverKey_{ -1 };
        int cachedRimTintKey_{ -1 };

        ComPtr<ID2D1RadialGradientBrush> cachedGlowBrush_;
        D2D1_POINT_2F cachedGlowCenter_{};
        float cachedGlowRadiusX_{ -1.0f };
        float cachedGlowRadiusY_{ -1.0f };
        uint32_t cachedGlowKey_{ 0 };

        ComPtr<ID2D1RadialGradientBrush> cachedSecondaryGlowBrush_;
        D2D1_POINT_2F cachedSecondaryGlowCenter_{};
        float cachedSecondaryGlowRadiusX_{ -1.0f };
        float cachedSecondaryGlowRadiusY_{ -1.0f };
        uint32_t cachedSecondaryGlowKey_{ 0 };

        ComPtr<ID2D1LinearGradientBrush> cachedCallAvatarBrush_;
        RectF cachedCallAvatarRect_{};
        int cachedCallAvatarTheme_{ -1 };

        ComPtr<ID2D1PathGeometry> callHandsetGeometry_;
        ComPtr<ID2D1PathGeometry> callMicCradleGeometry_;
        ComPtr<ID2D1PathGeometry> callHeadbandGeometry_;
        ComPtr<ID2D1PathGeometry> callDiscordGlyphGeometry_;
        std::wstring cachedCallPrefix_;
        float cachedCallPrefixWidth_{ 0.0f };
        float cachedCallSeparatorWidth_{ -1.0f };

        struct CalendarCache final
        {
            int year{ 0 };
            int month{ 0 };
            int day{ 0 };
            int firstDay{ 0 };
            int leadDays{ 0 };
            int daysInMonth{ 0 };
            std::wstring monthName;
            std::wstring yearText;
            std::wstring dateLine;
            std::array<std::wstring, 7> weekdayLabels;
        };

        void EnsureCalendarCache(const SYSTEMTIME& now);

        CalendarCache calendarCache_{};

        std::shared_ptr<const core::ArtworkImage> artwork_;
        ComPtr<ID2D1Bitmap> artworkBitmap_;
        D2D1_COLOR_F artworkAccent_{ 0.396f, 0.851f, 0.545f, 1.0f };
        bool hasArtworkAccent_{ false };
        ComPtr<ID2D1Bitmap> endCallBitmap_;
        bool endCallIconAttempted_{ false };
    };
}
