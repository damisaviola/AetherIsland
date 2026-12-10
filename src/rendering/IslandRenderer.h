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

        void DrawCapsule(const IslandLayout& layout, float hoverAmount);
        void DrawContent(
            const IslandLayout& layout,
            const core::IslandMediaState& media,
            core::IslandMode mode,
            const std::shared_ptr<const core::ArtworkImage>& artwork,
            const core::IslandAnimationParams& animation,
            const core::BatteryInfo& battery);
        void DrawArtwork(
            const IslandLayout& layout,
            core::IslandMode mode,
            const std::shared_ptr<const core::ArtworkImage>& image,
            const core::IslandAnimationParams& animation);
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
            const std::array<float, 5>* levels);
        void DrawProgress(const IslandLayout& layout, const core::IslandMediaState& media);
        void DrawControls(
            const IslandLayout& layout,
            bool isPlaying,
            float iconOpacity,
            float iconScale,
            bool callMode,
            bool callMuted,
            bool callDeafened);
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
        ComPtr<IDWriteTextFormat> panelTitleFormat_;
        ComPtr<IDWriteTextFormat> panelClockFormat_;
        ComPtr<IDWriteTextFormat> toggleIconFormat_;
        ComPtr<IDWriteTextFormat> tooltipFormat_;

        ComPtr<IDWriteInlineObject> compactTitleTrimming_;
        ComPtr<IDWriteInlineObject> compactArtistTrimming_;
        ComPtr<IDWriteInlineObject> expandedTitleTrimming_;
        ComPtr<IDWriteInlineObject> expandedArtistTrimming_;

        std::shared_ptr<const core::ArtworkImage> artwork_;
        ComPtr<ID2D1Bitmap> artworkBitmap_;
        ComPtr<ID2D1Bitmap> endCallBitmap_;
        bool endCallIconAttempted_{ false };
    };
}
