#include "rendering/IslandRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>

#include <d2d1helper.h>

#include "core/AppConfig.h"
#include "rendering/LayeredSurface.h"
#include "utils/Logger.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    std::wstring HResultCode(HRESULT result)
    {
        wchar_t buffer[16]{};
        ::swprintf_s(buffer, L"0x%08X", static_cast<unsigned int>(result));
        return buffer;
    }

    void LogResult(std::wstring_view context, HRESULT result)
    {
        aether::utils::Logger::Instance().Error(
            std::wstring(context.data(), context.size()) +
            L" HRESULT=" +
            HResultCode(result));
    }

    bool Succeeded(HRESULT result, std::wstring_view context)
    {
        if (FAILED(result))
        {
            LogResult(context, result);
            return false;
        }

        return true;
    }

    D2D1_RECT_F ToRect(const aether::rendering::RectF& rect) noexcept
    {
        return D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
    }

    D2D1_POINT_2F Center(const aether::rendering::RectF& rect) noexcept
    {
        return D2D1::Point2F(
            (rect.left + rect.right) * 0.5f,
            (rect.top + rect.bottom) * 0.5f);
    }
}

namespace aether::rendering
{
    IslandRenderer::~IslandRenderer()
    {
        Shutdown();
    }

    bool IslandRenderer::Initialize()
    {
        if (initialized_)
        {
            return true;
        }

        if (d2dFactory_ == nullptr)
        {
            const HRESULT result = ::D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                d2dFactory_.ReleaseAndGetAddressOf());
            if (!Succeeded(result, L"D2D1CreateFactory failed."))
            {
                return false;
            }
        }

        if (writeFactory_ == nullptr)
        {
            ComPtr<IUnknown> factoryUnknown;
            HRESULT result = ::DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                factoryUnknown.GetAddressOf());
            if (!Succeeded(result, L"DWriteCreateFactory failed."))
            {
                return false;
            }

            result = factoryUnknown.As(&writeFactory_);
            if (!Succeeded(result, L"Querying IDWriteFactory failed."))
            {
                return false;
            }
        }

        if (!CreateTextFormats())
        {
            return false;
        }

        initialized_ = true;
        return true;
    }

    void IslandRenderer::Shutdown()
    {
        ReleaseDeviceResources();

        compactTitleTrimming_.Reset();
        compactArtistTrimming_.Reset();
        expandedTitleTrimming_.Reset();
        expandedArtistTrimming_.Reset();

        compactTitleFormat_.Reset();
        compactArtistFormat_.Reset();
        expandedTitleFormat_.Reset();
        expandedArtistFormat_.Reset();
        timeFormat_.Reset();
        timeTrailingFormat_.Reset();
        compactGlyphFormat_.Reset();
        expandedGlyphFormat_.Reset();
        clockFormat_.Reset();

        writeFactory_.Reset();
        d2dFactory_.Reset();
        initialized_ = false;
    }

    bool IslandRenderer::CreateDeviceResources()
    {
        if (renderTarget_ != nullptr && brush_ != nullptr)
        {
            return true;
        }

        if (d2dFactory_ == nullptr)
        {
            return false;
        }

        const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM,
                D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);

        HRESULT result = d2dFactory_->CreateDCRenderTarget(
            &properties,
            renderTarget_.ReleaseAndGetAddressOf());
        if (!Succeeded(result, L"ID2D1Factory::CreateDCRenderTarget failed."))
        {
            return false;
        }

        renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        renderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        result = renderTarget_->CreateSolidColorBrush(
            D2D1::ColorF(0xFFFFFF),
            brush_.ReleaseAndGetAddressOf());
        if (!Succeeded(result, L"Creating the Direct2D brush failed."))
        {
            ReleaseDeviceResources();
            return false;
        }

        return true;
    }

    void IslandRenderer::ReleaseDeviceResources()
    {
        artworkBitmap_.Reset();
        brush_.Reset();
        renderTarget_.Reset();
    }

    void IslandRenderer::EnsureArtworkBitmap(
        const std::shared_ptr<const core::ArtworkImage>& artwork)
    {
        if (!artwork)
        {
            artwork_.reset();
            artworkBitmap_.Reset();
            return;
        }

        if (artwork_ == artwork && artworkBitmap_ != nullptr)
        {
            return;
        }

        artwork_ = artwork;
        artworkBitmap_.Reset();

        const std::size_t stride = static_cast<std::size_t>(artwork->width) * 4;
        const std::size_t required = stride * artwork->height;
        if (artwork->width == 0 || artwork->height == 0 ||
            artwork->pixels.size() < required)
        {
            utils::Logger::Instance().Error(
                L"Album artwork data is incomplete and will not be drawn.");
            return;
        }

        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM,
                D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);

        const HRESULT result = renderTarget_->CreateBitmap(
            D2D1::SizeU(artwork->width, artwork->height),
            artwork->pixels.data(),
            static_cast<UINT32>(stride),
            &properties,
            artworkBitmap_.ReleaseAndGetAddressOf());
        if (!Succeeded(result, L"Creating the album artwork bitmap failed."))
        {
            artworkBitmap_.Reset();
        }
    }

    bool IslandRenderer::CreateTextFormats()
    {
        const auto createFormat = [this](
            ComPtr<IDWriteTextFormat>& format,
            const wchar_t* family,
            DWRITE_FONT_WEIGHT weight,
            float size,
            DWRITE_TEXT_ALIGNMENT alignment,
            DWRITE_PARAGRAPH_ALIGNMENT paragraphAlignment,
            ComPtr<IDWriteInlineObject>* trimmingSign) -> bool
        {
            HRESULT result = writeFactory_->CreateTextFormat(
                family,
                nullptr,
                weight,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                size,
                L"en-us",
                format.ReleaseAndGetAddressOf());
            if (!Succeeded(result, L"IDWriteFactory::CreateTextFormat failed."))
            {
                return false;
            }

            result = format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (!Succeeded(result, L"IDWriteTextFormat::SetWordWrapping failed."))
            {
                return false;
            }

            result = format->SetTextAlignment(alignment);
            if (!Succeeded(result, L"IDWriteTextFormat::SetTextAlignment failed."))
            {
                return false;
            }

            result = format->SetParagraphAlignment(paragraphAlignment);
            if (!Succeeded(result, L"IDWriteTextFormat::SetParagraphAlignment failed."))
            {
                return false;
            }

            if (trimmingSign != nullptr)
            {
                DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                result = writeFactory_->CreateEllipsisTrimmingSign(
                    format.Get(),
                    trimmingSign->ReleaseAndGetAddressOf());
                if (!Succeeded(result, L"CreateEllipsisTrimmingSign failed."))
                {
                    return false;
                }

                result = format->SetTrimming(&trimming, trimmingSign->Get());
                if (!Succeeded(result, L"IDWriteTextFormat::SetTrimming failed."))
                {
                    return false;
                }
            }

            return true;
        };

        return createFormat(
                   compactTitleFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   13.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   &compactTitleTrimming_) &&
               createFormat(
                   compactArtistFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   10.5f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   &compactArtistTrimming_) &&
               createFormat(
                   expandedTitleFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   17.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   &expandedTitleTrimming_) &&
               createFormat(
                   expandedArtistFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   13.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   &expandedArtistTrimming_) &&
               createFormat(
                   timeFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   11.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   nullptr) &&
               createFormat(
                   timeTrailingFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   11.0f,
                   DWRITE_TEXT_ALIGNMENT_TRAILING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   nullptr) &&
               createFormat(
                   compactGlyphFormat_,
                   L"Segoe UI Symbol",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   20.0f,
                   DWRITE_TEXT_ALIGNMENT_CENTER,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   expandedGlyphFormat_,
                   L"Segoe UI Symbol",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   30.0f,
                   DWRITE_TEXT_ALIGNMENT_CENTER,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   clockFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   14.0f,
                   DWRITE_TEXT_ALIGNMENT_CENTER,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr);
    }

    bool IslandRenderer::Render(
        LayeredSurface& surface,
        const IslandLayout& layout,
        const core::IslandMediaState& media,
        core::IslandMode mode,
        UINT dpi,
        const std::shared_ptr<const core::ArtworkImage>& artwork,
        const core::IslandAnimationParams& animation,
        const core::BatteryInfo& battery)
    {
        if (!Initialize())
        {
            return false;
        }

        if (!CreateDeviceResources())
        {
            return false;
        }

        for (int attempt = 0; attempt < 2; ++attempt)
        {
            EnsureArtworkBitmap(artwork);
            const HRESULT result = DrawFrame(surface, layout, media, mode, dpi, artwork, animation, battery);
            if (result == D2DERR_RECREATE_TARGET)
            {
                ReleaseDeviceResources();
                if (!CreateDeviceResources())
                {
                    return false;
                }
                continue;
            }

            if (FAILED(result))
            {
                LogResult(L"Direct2D frame rendering failed.", result);
                return false;
            }

            return true;
        }

        utils::Logger::Instance().Error(
            L"Direct2D frame rendering failed after recreating device resources.");
        return false;
    }

    HRESULT IslandRenderer::DrawFrame(
        LayeredSurface& surface,
        const IslandLayout& layout,
        const core::IslandMediaState& media,
        core::IslandMode mode,
        UINT dpi,
        const std::shared_ptr<const core::ArtworkImage>& artwork,
        const core::IslandAnimationParams& animation,
        const core::BatteryInfo& battery)
    {
        const int marginPx = ::MulDiv(
            config::kSurfaceMargin,
            static_cast<int>(dpi),
            USER_DEFAULT_SCREEN_DPI);

        RECT surfaceBounds{ 0, 0, surface.Width(), surface.Height() };
        HRESULT result = renderTarget_->BindDC(surface.MemoryDc(), &surfaceBounds);
        if (FAILED(result))
        {
            return result;
        }

        renderTarget_->BeginDraw();

        const float scale =
            static_cast<float>(dpi) / static_cast<float>(USER_DEFAULT_SCREEN_DPI);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(
                static_cast<float>(marginPx),
                static_cast<float>(marginPx)));

        renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

        DrawCapsule(layout, animation.hoverAmount);
        DrawContent(layout, media, mode, artwork, animation, battery);

        return renderTarget_->EndDraw();
    }

    void IslandRenderer::DrawCapsule(const IslandLayout& layout, float hoverAmount)
    {
        const D2D1_ROUNDED_RECT capsule = D2D1::RoundedRect(
            ToRect(layout.capsule),
            layout.cornerRadius,
            layout.cornerRadius);

        brush_->SetColor(D2D1::ColorF(0x000000));
        renderTarget_->FillRoundedRectangle(capsule, brush_.Get());

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.05f + 0.15f * hoverAmount));
        renderTarget_->DrawRoundedRectangle(capsule, brush_.Get(), 1.0f);
    }

    void IslandRenderer::DrawContent(
        const IslandLayout& layout,
        const core::IslandMediaState& media,
        core::IslandMode mode,
        const std::shared_ptr<const core::ArtworkImage>& artwork,
        const core::IslandAnimationParams& animation,
        const core::BatteryInfo& battery)
    {
        ComPtr<ID2D1RoundedRectangleGeometry> clipGeometry;
        const HRESULT result = d2dFactory_->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(
                ToRect(layout.capsule),
                layout.cornerRadius,
                layout.cornerRadius),
            clipGeometry.ReleaseAndGetAddressOf());
        if (FAILED(result))
        {
            LogResult(L"Creating the capsule clip geometry failed.", result);
            return;
        }

        const D2D1_LAYER_PARAMETERS layerParameters = D2D1::LayerParameters(
            D2D1::InfiniteRect(),
            clipGeometry.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::Matrix3x2F::Identity(),
            animation.contentOpacity,
            nullptr);
        renderTarget_->PushLayer(layerParameters, nullptr);

        D2D1_MATRIX_3X2_F previousTransform{};
        const bool offsetApplied = animation.contentOffsetY != 0.0f;
        if (offsetApplied)
        {
            renderTarget_->GetTransform(&previousTransform);
            renderTarget_->SetTransform(
                D2D1::Matrix3x2F::Translation(0.0f, animation.contentOffsetY) *
                previousTransform);
        }

        if (layout.showArtwork)
        {
            DrawArtwork(layout, mode, artwork, animation);
        }

        if (mode == core::IslandMode::Idle)
        {
            DrawClock(layout, battery, animation);
        }

        if (layout.showText)
        {
            if (mode == core::IslandMode::Expanded)
            {
                DrawTextLine(media.title, expandedTitleFormat_.Get(), layout.title, D2D1::ColorF(0xFFFFFF));

                const std::wstring artistLine = media.album.empty()
                    ? media.artist
                    : media.artist + L" • " + media.album;
                DrawTextLine(artistLine, expandedArtistFormat_.Get(), layout.artist, D2D1::ColorF(0xA1A1AA));
            }
            else
            {
                DrawTextLine(media.title, compactTitleFormat_.Get(), layout.title, D2D1::ColorF(0xFFFFFF));
                DrawTextLine(media.artist, compactArtistFormat_.Get(), layout.artist, D2D1::ColorF(0xA1A1AA));
            }
        }

        if (layout.showWaveform)
        {
            DrawWaveform(
                layout.waveform,
                media.isPlaying,
                animation.waveformAnimated,
                animation.waveformPhaseSeconds,
                animation.waveformReal ? &animation.waveformLevels : nullptr);
        }

        if (layout.showProgress)
        {
            DrawProgress(layout, media);
        }

        if (layout.showControls)
        {
            DrawControls(
                layout,
                media.isPlaying,
                animation.playPauseIconOpacity,
                animation.playPauseIconScale,
                animation.callMode,
                animation.callMuted,
                animation.callDeafened);
        }

        if (offsetApplied)
        {
            renderTarget_->SetTransform(previousTransform);
        }

        renderTarget_->PopLayer();
    }

    void IslandRenderer::DrawArtwork(
        const IslandLayout& layout,
        core::IslandMode mode,
        const std::shared_ptr<const core::ArtworkImage>& image,
        const core::IslandAnimationParams& animation)
    {
        // In compact mode the artwork is a circle concentric with the pill's
        // rounded tip, so its distance to the pill edge stays equal all
        // around the curve instead of the corners crowding the tip.
        const float radius = mode == core::IslandMode::Compact
            ? layout.artwork.Width() * 0.5f
            : layout.artwork.Width() * 0.24f;
        const D2D1_ROUNDED_RECT artwork = D2D1::RoundedRect(
            ToRect(layout.artwork),
            radius,
            radius);

        if (image && artworkBitmap_ != nullptr)
        {
            ComPtr<ID2D1RoundedRectangleGeometry> clipGeometry;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                    artwork, clipGeometry.ReleaseAndGetAddressOf())))
            {
                const D2D1_RECT_F destination = ToRect(layout.artwork);
                const D2D1_SIZE_F bitmapSize = artworkBitmap_->GetSize();

                float sourceLeft = 0.0f;
                float sourceTop = 0.0f;
                float sourceWidth = bitmapSize.width;
                float sourceHeight = bitmapSize.height;

                const float sourceAspect = bitmapSize.width / bitmapSize.height;
                const float destinationAspect =
                    layout.artwork.Width() / layout.artwork.Height();

                if (sourceAspect > destinationAspect)
                {
                    sourceWidth = bitmapSize.height * destinationAspect;
                    sourceLeft = (bitmapSize.width - sourceWidth) * 0.5f;
                }
                else
                {
                    sourceHeight = bitmapSize.width / destinationAspect;
                    sourceTop = (bitmapSize.height - sourceHeight) * 0.5f;
                }

                const D2D1_RECT_F sourceRect = D2D1::RectF(
                    sourceLeft,
                    sourceTop,
                    sourceLeft + sourceWidth,
                    sourceTop + sourceHeight);

                renderTarget_->PushLayer(
                    D2D1::LayerParameters(destination, clipGeometry.Get()),
                    nullptr);
                renderTarget_->DrawBitmap(
                    artworkBitmap_.Get(),
                    &destination,
                    1.0f,
                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                    &sourceRect);
                renderTarget_->PopLayer();

                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.08f));
                renderTarget_->DrawRoundedRectangle(artwork, brush_.Get(), 1.0f);
                return;
            }
        }

        bool gradientDrawn = false;

        ComPtr<ID2D1GradientStopCollection> stops;
        const D2D1_GRADIENT_STOP stopData[2] = {
            { 0.0f, D2D1::ColorF(0x2B2B31) },
            { 1.0f, D2D1::ColorF(0x121214) }
        };

        HRESULT result = renderTarget_->CreateGradientStopCollection(
            stopData,
            2,
            D2D1_GAMMA_2_2,
            D2D1_EXTEND_MODE_CLAMP,
            stops.ReleaseAndGetAddressOf());
        if (SUCCEEDED(result))
        {
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES properties{};
            properties.startPoint = D2D1::Point2F(
                layout.artwork.left,
                layout.artwork.top);
            properties.endPoint = D2D1::Point2F(
                layout.artwork.right,
                layout.artwork.bottom);

            ComPtr<ID2D1LinearGradientBrush> gradient;
            result = renderTarget_->CreateLinearGradientBrush(
                properties,
                stops.Get(),
                gradient.ReleaseAndGetAddressOf());
            if (SUCCEEDED(result))
            {
                renderTarget_->FillRoundedRectangle(artwork, gradient.Get());
                gradientDrawn = true;
            }
        }

        if (!gradientDrawn)
        {
            brush_->SetColor(D2D1::ColorF(0x24242A));
            renderTarget_->FillRoundedRectangle(artwork, brush_.Get());
        }

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.08f));
        renderTarget_->DrawRoundedRectangle(artwork, brush_.Get(), 1.0f);

        if (animation.callMode)
        {
            // Generic caller avatar: head + shoulders silhouette.
            const float centerX = (layout.artwork.left + layout.artwork.right) * 0.5f;
            const float centerY = (layout.artwork.top + layout.artwork.bottom) * 0.5f;
            const float artWidth = layout.artwork.Width();
            const float artHeight = layout.artwork.Height();

            renderTarget_->PushAxisAlignedClip(
                ToRect(layout.artwork),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.55f));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(
                    D2D1::Point2F(centerX, centerY - artHeight * 0.14f),
                    artWidth * 0.17f,
                    artWidth * 0.17f),
                brush_.Get());
            renderTarget_->FillEllipse(
                D2D1::Ellipse(
                    D2D1::Point2F(centerX, centerY + artHeight * 0.32f),
                    artWidth * 0.34f,
                    artHeight * 0.24f),
                brush_.Get());
            renderTarget_->PopAxisAlignedClip();
            return;
        }

        IDWriteTextFormat* glyphFormat =
            mode == core::IslandMode::Expanded
                ? expandedGlyphFormat_.Get()
                : compactGlyphFormat_.Get();

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.32f));
        renderTarget_->DrawText(
            L"\u266A",
            1,
            glyphFormat,
            ToRect(layout.artwork),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    void IslandRenderer::DrawClock(
        const IslandLayout& layout,
        const core::BatteryInfo& battery,
        const core::IslandAnimationParams& animation)
    {
        SYSTEMTIME localTime{};
        ::GetLocalTime(&localTime);

        wchar_t buffer[16]{};
        ::swprintf_s(
            buffer,
            L"%02u:%02u",
            static_cast<unsigned int>(localTime.wHour),
            static_cast<unsigned int>(localTime.wMinute));

        const float left = layout.capsule.left;
        const float top = layout.capsule.top;
        const float width = layout.capsule.Width();
        const float height = layout.capsule.Height();
        const float phase = animation.idlePhaseSeconds;

        // --- Time (segmented so the colon can blink softly) ---
        const D2D1_RECT_F zone = battery.present
            ? D2D1::RectF(left + 2.0f, top, left + 78.0f, top + height)
            : D2D1::RectF(left, top, left + width, top + height);

        bool drewSegmented = false;
        ComPtr<IDWriteTextLayout> fullLayout;
        if (SUCCEEDED(writeFactory_->CreateTextLayout(
                buffer,
                5,
                clockFormat_.Get(),
                zone.right - zone.left,
                height,
                fullLayout.ReleaseAndGetAddressOf())))
        {
            const auto measure = [this](const wchar_t* text, UINT32 length) -> float
            {
                ComPtr<IDWriteTextLayout> segment;
                if (FAILED(writeFactory_->CreateTextLayout(
                        text,
                        length,
                        clockFormat_.Get(),
                        200.0f,
                        100.0f,
                        segment.ReleaseAndGetAddressOf())))
                {
                    return 0.0f;
                }

                DWRITE_TEXT_METRICS metrics{};
                if (FAILED(segment->GetMetrics(&metrics)))
                {
                    return 0.0f;
                }

                return metrics.widthIncludingTrailingWhitespace;
            };

            wchar_t hours[3]{ buffer[0], buffer[1], L'\0' };
            wchar_t minutes[3]{ buffer[3], buffer[4], L'\0' };
            const float hoursWidth = measure(hours, 2);
            const float colonWidth = measure(L":", 1);
            const float minutesWidth = measure(minutes, 2);
            const float totalWidth = hoursWidth + colonWidth + minutesWidth;

            if (totalWidth > 0.0f)
            {
                float segmentX = zone.left + ((zone.right - zone.left) - totalWidth) * 0.5f;

                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f));
                renderTarget_->DrawText(
                    hours,
                    2,
                    clockFormat_.Get(),
                    D2D1::RectF(segmentX, top, segmentX + hoursWidth, top + height),
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
                segmentX += hoursWidth;

                const float blink =
                    0.35f + 0.65f * (0.5f + 0.5f * std::cos(phase * 6.283185307f));
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * blink));
                renderTarget_->DrawText(
                    L":",
                    1,
                    clockFormat_.Get(),
                    D2D1::RectF(segmentX, top, segmentX + colonWidth, top + height),
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
                segmentX += colonWidth;

                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f));
                renderTarget_->DrawText(
                    minutes,
                    2,
                    clockFormat_.Get(),
                    D2D1::RectF(segmentX, top, segmentX + minutesWidth, top + height),
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);

                drewSegmented = true;
            }
        }

        if (!drewSegmented)
        {
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f));
            renderTarget_->DrawText(
                buffer,
                5,
                clockFormat_.Get(),
                zone,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        }

        if (!battery.present)
        {
            return;
        }

        // --- Battery percentage + animated icon ---
        wchar_t percentBuffer[8]{};
        if (battery.percent >= 0)
        {
            ::swprintf_s(percentBuffer, L"%d%%", battery.percent);
        }
        else
        {
            ::swprintf_s(percentBuffer, L"--%%");
        }

        constexpr float iconBodyWidth = 20.0f;
        constexpr float iconBodyHeight = 11.0f;
        constexpr float iconNubWidth = 3.0f;
        const float iconRight = left + width - 12.0f;
        const float bodyRight = iconRight - iconNubWidth - 1.0f;
        const float bodyLeft = bodyRight - iconBodyWidth;
        const float bodyTop = top + (height - iconBodyHeight) / 2.0f;
        const float centerY = top + height * 0.5f;

        const bool lowBattery = battery.percent >= 0 && battery.percent <= 20;
        const D2D1_COLOR_F accentColor = battery.charging
            ? D2D1::ColorF(0x65D98B)
            : (lowBattery ? D2D1::ColorF(0xF87171) : D2D1::ColorF(0xFFFFFF));

        float accentAlpha = 0.9f;
        if (battery.charging)
        {
            accentAlpha = 0.82f + 0.18f * std::sin(phase * 4.0f);
        }
        else if (lowBattery)
        {
            accentAlpha = 0.55f + 0.40f * (0.5f + 0.5f * std::sin(phase * 4.5f));
        }
        else
        {
            accentAlpha = 0.86f + 0.10f * std::sin(phase * 1.6f);
        }

        const D2D1_RECT_F percentRect = D2D1::RectF(
            bodyLeft - 39.0f,
            top + (height - 14.0f) / 2.0f,
            bodyLeft - 5.0f,
            top + (height + 14.0f) / 2.0f);
        brush_->SetColor(D2D1::ColorF(
            accentColor.r,
            accentColor.g,
            accentColor.b,
            battery.charging || lowBattery ? 0.95f : 0.85f));
        renderTarget_->DrawText(
            percentBuffer,
            static_cast<UINT32>(wcslen(percentBuffer)),
            timeTrailingFormat_.Get(),
            percentRect,
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);

        // Battery outline and nub.
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.45f));
        renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(bodyLeft, bodyTop, bodyRight, bodyTop + iconBodyHeight),
                3.0f,
                3.0f),
            brush_.Get(),
            1.0f);
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(
                    bodyRight + 1.0f,
                    top + (height - 5.0f) / 2.0f,
                    iconRight,
                    top + (height + 5.0f) / 2.0f),
                1.5f,
                1.5f),
            brush_.Get());

        if (battery.percent > 0)
        {
            float fillWidth =
                (iconBodyWidth - 4.0f) * static_cast<float>(battery.percent) / 100.0f;
            fillWidth = std::max(fillWidth, 2.0f);

            const float fillLeft = bodyLeft + 2.0f;
            const float fillRight = fillLeft + fillWidth;
            const D2D1_RECT_F fillRect = D2D1::RectF(
                fillLeft,
                bodyTop + 2.0f,
                fillRight,
                bodyTop + iconBodyHeight - 2.0f);

            brush_->SetColor(D2D1::ColorF(
                accentColor.r,
                accentColor.g,
                accentColor.b,
                accentAlpha));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(fillRect, 2.0f, 2.0f),
                brush_.Get());

            if (battery.charging)
            {
                // Shimmer band sweeping across the filled portion.
                const float sweep = phase * 0.55f - std::floor(phase * 0.55f);
                const float bandWidth = 5.0f;
                const float bandX = fillLeft - bandWidth +
                    sweep * (fillWidth + bandWidth * 2.0f);

                renderTarget_->PushAxisAlignedClip(
                    fillRect,
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.22f));
                renderTarget_->FillRectangle(
                    D2D1::RectF(bandX, fillRect.top, bandX + bandWidth, fillRect.bottom),
                    brush_.Get());
                renderTarget_->PopAxisAlignedClip();

                // Pulsing lightning bolt centered in the battery body.
                const float centerX = (bodyLeft + bodyRight) * 0.5f;
                const float boltPulse = 0.72f + 0.28f * (0.5f + 0.5f * std::sin(phase * 4.0f));
                const float boltScale = 0.9f + 0.12f * std::sin(phase * 4.0f);
                const D2D1_POINT_2F boltPoints[] = {
                    { centerX + 1.4f, centerY - 4.2f },
                    { centerX - 2.4f, centerY + 0.4f },
                    { centerX - 0.3f, centerY + 0.4f },
                    { centerX - 1.4f, centerY + 4.2f },
                    { centerX + 2.4f, centerY - 0.4f },
                    { centerX + 0.3f, centerY - 0.4f },
                };

                ComPtr<ID2D1PathGeometry> boltGeometry;
                if (SUCCEEDED(d2dFactory_->CreatePathGeometry(
                        boltGeometry.ReleaseAndGetAddressOf())))
                {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(boltGeometry->Open(sink.GetAddressOf())))
                    {
                        sink->BeginFigure(
                            D2D1::Point2F(
                                centerX + (boltPoints[0].x - centerX) * boltScale,
                                centerY + (boltPoints[0].y - centerY) * boltScale),
                            D2D1_FIGURE_BEGIN_FILLED);
                        for (int i = 1; i < 6; ++i)
                        {
                            sink->AddLine(D2D1::Point2F(
                                centerX + (boltPoints[i].x - centerX) * boltScale,
                                centerY + (boltPoints[i].y - centerY) * boltScale));
                        }

                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        if (SUCCEEDED(sink->Close()))
                        {
                            const bool boltOnFill = fillWidth > iconBodyWidth * 0.5f;
                            brush_->SetColor(boltOnFill
                                ? D2D1::ColorF(0x0B0B0E, 0.85f * boltPulse)
                                : D2D1::ColorF(0x65D98B, 0.95f * boltPulse));
                            renderTarget_->FillGeometry(boltGeometry.Get(), brush_.Get());
                        }
                    }
                }
            }
        }
    }

    void IslandRenderer::DrawWaveform(
        const RectF& bounds,
        bool isPlaying,
        bool animated,
        float phaseSeconds,
        const std::array<float, 5>* levels)
    {
        constexpr float heights[] = { 0.35f, 0.72f, 0.50f, 0.92f, 0.62f };
        constexpr int barCount = static_cast<int>(std::size(heights));

        // Keep the bars grouped neatly in the center instead of spreading
        // them across the full width, which looks sparse on wide areas.
        // Tight spacing: bars sit almost touching, like a compact equalizer.
        const float barWidth = std::clamp(bounds.Width() * 0.032f, 3.5f, 5.5f);
        const float gap = barWidth * 0.45f;
        const float totalWidth =
            static_cast<float>(barCount) * barWidth +
            static_cast<float>(barCount - 1) * gap;
        const float startX = bounds.left + (bounds.Width() - totalWidth) * 0.5f;
        const float centerY = (bounds.top + bounds.bottom) * 0.5f;

        brush_->SetColor(isPlaying
            ? D2D1::ColorF(0x65D98B, 0.92f)
            : D2D1::ColorF(0x71717A, 0.92f));

        for (int index = 0; index < barCount; ++index)
        {
            float heightScale = heights[index];
            if (levels != nullptr)
            {
                heightScale = std::clamp((*levels)[index], 0.05f, 1.0f);
            }
            else if (animated)
            {
                heightScale = std::clamp(
                    heightScale * (0.72f + 0.28f * std::sin(
                        phaseSeconds * 4.4f + static_cast<float>(index) * 1.9f)),
                    0.08f,
                    1.0f);
            }

            const float barHeight = std::max(3.0f, bounds.Height() * heightScale);
            const float left = startX + static_cast<float>(index) * (barWidth + gap);
            const D2D1_RECT_F bar = D2D1::RectF(
                left,
                centerY - barHeight * 0.5f,
                left + barWidth,
                centerY + barHeight * 0.5f);

            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(bar, barWidth * 0.5f, barWidth * 0.5f),
                brush_.Get());
        }
    }

    void IslandRenderer::DrawProgress(
        const IslandLayout& layout,
        const core::IslandMediaState& media)
    {
        const D2D1_RECT_F track = ToRect(layout.progressTrack);
        const float radius = (track.bottom - track.top) * 0.5f;

        brush_->SetColor(D2D1::ColorF(0x33343A));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(track, radius, radius),
            brush_.Get());

        const float progress = std::clamp(media.progress, 0.0f, 1.0f);
        if (progress > 0.0f)
        {
            D2D1_RECT_F fill = track;
            fill.right = track.left + (track.right - track.left) * progress;
            if (fill.right - fill.left < radius * 2.0f)
            {
                fill.right = fill.left + radius * 2.0f;
            }

            brush_->SetColor(D2D1::ColorF(0x65D98B));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(fill, radius, radius),
                brush_.Get());
        }

        DrawTextLine(
            media.elapsed,
            timeFormat_.Get(),
            layout.elapsed,
            D2D1::ColorF(0xA1A1AA));
        DrawTextLine(
            media.duration,
            timeTrailingFormat_.Get(),
            layout.duration,
            D2D1::ColorF(0xA1A1AA));
    }

    void IslandRenderer::DrawControls(
        const IslandLayout& layout,
        bool isPlaying,
        float iconOpacity,
        float iconScale,
        bool callMode,
        bool callMuted,
        bool callDeafened)
    {
        if (callMode)
        {
            // Voice-call controls: microphone (previous slot), deafen
            // (play/pause slot), and a red hang-up button (next slot).
            const D2D1_POINT_2F micCenter = Center(layout.previousButton);
            const float micRadius =
                std::min(layout.previousButton.Width(), layout.previousButton.Height()) * 0.47f;

            brush_->SetColor(callMuted
                ? D2D1::ColorF(0x7F1D1D)
                : D2D1::ColorF(0x27272A));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(micCenter, micRadius, micRadius),
                brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.10f));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(micCenter, micRadius, micRadius),
                brush_.Get(),
                1.0f);

            // Microphone holder: lower arc only (clip keeps the ellipse from
            // drawing a full circle around the capsule body).
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.9f));
            renderTarget_->PushAxisAlignedClip(
                D2D1::RectF(
                    micCenter.x - 9.0f,
                    micCenter.y - 1.0f,
                    micCenter.x + 9.0f,
                    micCenter.y + 9.0f),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(
                    D2D1::Point2F(micCenter.x, micCenter.y - 1.0f),
                    7.5f,
                    6.8f),
                brush_.Get(),
                1.6f);
            renderTarget_->PopAxisAlignedClip();
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        micCenter.x - 3.5f,
                        micCenter.y - 9.0f,
                        micCenter.x + 3.5f,
                        micCenter.y + 2.0f),
                    3.5f,
                    3.5f),
                brush_.Get());
            renderTarget_->FillRectangle(
                D2D1::RectF(
                    micCenter.x - 0.8f,
                    micCenter.y + 4.0f,
                    micCenter.x + 0.8f,
                    micCenter.y + 7.0f),
                brush_.Get());
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        micCenter.x - 5.5f,
                        micCenter.y + 7.0f,
                        micCenter.x + 5.5f,
                        micCenter.y + 8.6f),
                    0.8f,
                    0.8f),
                brush_.Get());

            if (callMuted)
            {
                brush_->SetColor(D2D1::ColorF(0xF87171, 0.95f));
                renderTarget_->DrawLine(
                    D2D1::Point2F(micCenter.x - 7.5f, micCenter.y - 8.5f),
                    D2D1::Point2F(micCenter.x + 7.5f, micCenter.y + 8.5f),
                    brush_.Get(),
                    2.0f);
            }

            // Deafen button: headphones arc with ear cups (slashed when on).
            const D2D1_POINT_2F deafenCenter = Center(layout.playPauseButton);
            const float deafenRadius =
                std::min(layout.playPauseButton.Width(), layout.playPauseButton.Height()) * 0.47f;

            brush_->SetColor(callDeafened
                ? D2D1::ColorF(0x7F1D1D)
                : D2D1::ColorF(0x27272A));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(deafenCenter, deafenRadius, deafenRadius),
                brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.10f));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(deafenCenter, deafenRadius, deafenRadius),
                brush_.Get(),
                1.0f);

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.9f));
            renderTarget_->PushAxisAlignedClip(
                D2D1::RectF(
                    deafenCenter.x - 9.0f,
                    deafenCenter.y - 9.0f,
                    deafenCenter.x + 9.0f,
                    deafenCenter.y + 1.0f),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(
                    D2D1::Point2F(deafenCenter.x, deafenCenter.y + 1.0f),
                    8.0f,
                    7.5f),
                brush_.Get(),
                1.8f);
            renderTarget_->PopAxisAlignedClip();
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        deafenCenter.x - 10.0f,
                        deafenCenter.y - 0.5f,
                        deafenCenter.x - 5.2f,
                        deafenCenter.y + 6.8f),
                    2.2f,
                    2.2f),
                brush_.Get());
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        deafenCenter.x + 5.2f,
                        deafenCenter.y - 0.5f,
                        deafenCenter.x + 10.0f,
                        deafenCenter.y + 6.8f),
                    2.2f,
                    2.2f),
                brush_.Get());

            if (callDeafened)
            {
                brush_->SetColor(D2D1::ColorF(0xF87171, 0.95f));
                renderTarget_->DrawLine(
                    D2D1::Point2F(deafenCenter.x - 7.5f, deafenCenter.y - 8.5f),
                    D2D1::Point2F(deafenCenter.x + 7.5f, deafenCenter.y + 8.5f),
                    brush_.Get(),
                    2.0f);
            }

            const D2D1_POINT_2F hangupCenter = Center(layout.nextButton);
            const float hangupRadius =
                std::min(layout.nextButton.Width(), layout.nextButton.Height()) * 0.5f;

            brush_->SetColor(D2D1::ColorF(0xDC2626));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(hangupCenter, hangupRadius, hangupRadius),
                brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.18f));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(hangupCenter, hangupRadius, hangupRadius),
                brush_.Get(),
                1.0f);

            // Handset-down glyph: a smooth crescent sampled from two arcs
            // (outer and inner), giving a clean frown-shaped handset.
            ComPtr<ID2D1PathGeometry> handsetGeometry;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(
                    handsetGeometry.ReleaseAndGetAddressOf())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(handsetGeometry->Open(sink.GetAddressOf())))
                {
                    constexpr float kPiLocal = 3.14159265358979323846f;
                    const auto arcPoint = [&hangupCenter](float t, float radiusY) {
                        const float angle = kPiLocal * (1.0f - t);
                        return D2D1::Point2F(
                            hangupCenter.x + 8.5f * std::cos(angle),
                            hangupCenter.y + 1.5f - radiusY * std::sin(angle));
                    };

                    sink->BeginFigure(arcPoint(0.0f, 6.0f), D2D1_FIGURE_BEGIN_FILLED);
                    for (int i = 1; i <= 10; ++i)
                    {
                        sink->AddLine(arcPoint(static_cast<float>(i) / 10.0f, 6.0f));
                    }

                    for (int i = 9; i >= 0; --i)
                    {
                        sink->AddLine(arcPoint(static_cast<float>(i) / 10.0f, 1.6f));
                    }

                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close()))
                    {
                        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f));
                        renderTarget_->FillGeometry(handsetGeometry.Get(), brush_.Get());
                    }
                }
            }

            return;
        }

        const D2D1_POINT_2F playCenter = Center(layout.playPauseButton);
        const float playRadius =
            std::min(layout.playPauseButton.Width(), layout.playPauseButton.Height()) * 0.45f;
        const D2D1_ELLIPSE playCircle = D2D1::Ellipse(playCenter, playRadius, playRadius);

        brush_->SetColor(D2D1::ColorF(0x1C1C20));
        renderTarget_->FillEllipse(playCircle, brush_.Get());

        brush_->SetColor(D2D1::ColorF(
            0xFFFFFF,
            0.08f + 0.12f * (1.0f - iconOpacity)));
        renderTarget_->DrawEllipse(playCircle, brush_.Get(), 1.0f);

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Translation(-playCenter.x, -playCenter.y) *
            D2D1::Matrix3x2F::Scale(iconScale, iconScale) *
            D2D1::Matrix3x2F::Translation(playCenter.x, playCenter.y) *
            previousTransform);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, iconOpacity));
        DrawPlayPauseIcon(playCenter, isPlaying);

        renderTarget_->SetTransform(previousTransform);

        brush_->SetColor(D2D1::ColorF(0xE7E7EA, 0.9f));
        DrawSkipIcon(Center(layout.previousButton), false);
        DrawSkipIcon(Center(layout.nextButton), true);
    }

    void IslandRenderer::DrawPlayPauseIcon(D2D1_POINT_2F center, bool isPlaying)
    {
        if (isPlaying)
        {
            const D2D1_RECT_F leftBar = D2D1::RectF(
                center.x - 7.0f,
                center.y - 8.0f,
                center.x - 3.0f,
                center.y + 8.0f);
            const D2D1_RECT_F rightBar = D2D1::RectF(
                center.x + 3.0f,
                center.y - 8.0f,
                center.x + 7.0f,
                center.y + 8.0f);

            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(leftBar, 1.5f, 1.5f),
                brush_.Get());
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rightBar, 1.5f, 1.5f),
                brush_.Get());
            return;
        }

        ComPtr<ID2D1PathGeometry> geometry;
        if (FAILED(d2dFactory_->CreatePathGeometry(geometry.GetAddressOf())))
        {
            return;
        }

        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geometry->Open(sink.GetAddressOf())))
        {
            return;
        }

        sink->BeginFigure(
            D2D1::Point2F(center.x - 5.0f, center.y - 8.0f),
            D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(center.x - 5.0f, center.y + 8.0f));
        sink->AddLine(D2D1::Point2F(center.x + 8.0f, center.y));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);

        if (SUCCEEDED(sink->Close()))
        {
            renderTarget_->FillGeometry(geometry.Get(), brush_.Get());
        }
    }

    void IslandRenderer::DrawSkipIcon(D2D1_POINT_2F center, bool forward)
    {
        const float direction = forward ? 1.0f : -1.0f;

        ComPtr<ID2D1PathGeometry> geometry;
        if (FAILED(d2dFactory_->CreatePathGeometry(geometry.GetAddressOf())))
        {
            return;
        }

        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geometry->Open(sink.GetAddressOf())))
        {
            return;
        }

        sink->BeginFigure(
            D2D1::Point2F(
                center.x - 2.0f * direction,
                center.y - 7.0f),
            D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(
            center.x - 2.0f * direction,
            center.y + 7.0f));
        sink->AddLine(D2D1::Point2F(
            center.x + 8.0f * direction,
            center.y));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);

        if (SUCCEEDED(sink->Close()))
        {
            renderTarget_->FillGeometry(geometry.Get(), brush_.Get());
        }

        const float barNear = center.x + 9.0f * direction;
        const float barFar = center.x + 12.0f * direction;
        const D2D1_RECT_F bar = D2D1::RectF(
            std::min(barNear, barFar),
            center.y - 7.0f,
            std::max(barNear, barFar),
            center.y + 7.0f);

        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(bar, 1.2f, 1.2f),
            brush_.Get());
    }

    void IslandRenderer::DrawTextLine(
        const std::wstring& text,
        IDWriteTextFormat* format,
        const RectF& bounds,
        const D2D1_COLOR_F& color)
    {
        if (text.empty() || format == nullptr)
        {
            return;
        }

        brush_->SetColor(color);
        renderTarget_->DrawText(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            format,
            ToRect(bounds),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}
