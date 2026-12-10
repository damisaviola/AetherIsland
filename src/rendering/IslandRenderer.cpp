#include "rendering/IslandRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <d2d1helper.h>
#include <objbase.h>
#include <wincodec.h>

#include "core/AppConfig.h"
#include "rendering/LayeredSurface.h"
#include "rendering/ResourceIds.h"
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

    std::wstring LocaleText(LCTYPE type)
    {
        wchar_t buffer[64]{};
        const int length = ::GetLocaleInfoEx(
            LOCALE_NAME_USER_DEFAULT, type, buffer, static_cast<int>(std::size(buffer)));
        if (length <= 1)
        {
            return {};
        }

        return std::wstring(buffer, static_cast<std::size_t>(length - 1));
    }

    std::wstring MonthName(int month)
    {
        const std::wstring localized =
            LocaleText(static_cast<LCTYPE>(LOCALE_SMONTHNAME1 + (month - 1)));
        if (!localized.empty())
        {
            return localized;
        }

        constexpr const wchar_t* names[] = {
            L"January", L"February", L"March", L"April", L"May", L"June",
            L"July", L"August", L"September", L"October", L"November", L"December"
        };
        return names[month - 1];
    }

    std::wstring AbbreviatedMonthName(int month)
    {
        const std::wstring localized =
            LocaleText(static_cast<LCTYPE>(LOCALE_SABBREVMONTHNAME1 + (month - 1)));
        if (!localized.empty())
        {
            return localized;
        }

        constexpr const wchar_t* names[] = {
            L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
            L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"
        };
        return names[month - 1];
    }

    // Weekday name for a Sunday-based day of week (0 = Sunday).
    std::wstring AbbreviatedDayName(int dayOfWeek)
    {
        const std::wstring localized =
            LocaleText(static_cast<LCTYPE>(LOCALE_SABBREVDAYNAME1 + dayOfWeek));
        if (!localized.empty())
        {
            return localized;
        }

        constexpr const wchar_t* names[] = {
            L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"
        };
        return names[dayOfWeek];
    }

    // The user's first weekday of the week, converted to Sunday-based
    // numbering (0 = Sunday) to match SYSTEMTIME::wDayOfWeek.
    int FirstDayOfWeekSundayBased()
    {
        wchar_t buffer[8]{};
        const int length = ::GetLocaleInfoEx(
            LOCALE_NAME_USER_DEFAULT,
            LOCALE_IFIRSTDAYOFWEEK,
            buffer,
            static_cast<int>(std::size(buffer)));
        if (length <= 1)
        {
            return 0;
        }

        // Locale value: 0 = Monday .. 6 = Sunday.
        const int value = std::clamp(buffer[0] - L'0', 0, 6);
        return (value + 1) % 7;
    }

    bool IsLeapYear(int year) noexcept
    {
        return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    }

    int DaysInMonth(int year, int month) noexcept
    {
        constexpr int days[] = {
            31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
        };
        return month == 2 && IsLeapYear(year) ? 29 : days[month - 1];
    }

    int DayOfWeekFor(int year, int month, int day)
    {
        SYSTEMTIME dayTime{};
        dayTime.wYear = static_cast<WORD>(year);
        dayTime.wMonth = static_cast<WORD>(month);
        dayTime.wDay = static_cast<WORD>(day);

        FILETIME fileTime{};
        if (::SystemTimeToFileTime(&dayTime, &fileTime) == FALSE ||
            ::FileTimeToSystemTime(&fileTime, &dayTime) == FALSE)
        {
            return 0;
        }

        return static_cast<int>(dayTime.wDayOfWeek);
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
        panelTitleFormat_.Reset();
        panelClockFormat_.Reset();
        toggleIconFormat_.Reset();
        tooltipFormat_.Reset();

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
        endCallBitmap_.Reset();
        endCallIconAttempted_ = false;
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

        // Toggle icons come from the Windows icon-font libraries (the same
        // glyphs Quick Settings itself uses): Segoe Fluent Icons on
        // Windows 11, with Segoe MDL2 Assets as the fallback elsewhere.
        // Both families carry these codepoints: Wi-Fi U+E701,
        // Bluetooth U+E702, Moon U+E708, Airplane U+E709.
        const wchar_t* toggleIconFamily = L"Segoe MDL2 Assets";
        {
            ComPtr<IDWriteFontCollection> systemFonts;
            UINT32 familyIndex = 0;
            BOOL familyExists = FALSE;
            if (SUCCEEDED(writeFactory_->GetSystemFontCollection(
                    systemFonts.ReleaseAndGetAddressOf())) &&
                systemFonts &&
                SUCCEEDED(systemFonts->FindFamilyName(
                    L"Segoe Fluent Icons", &familyIndex, &familyExists)) &&
                familyExists)
            {
                toggleIconFamily = L"Segoe Fluent Icons";
            }
        }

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
                   nullptr) &&
               createFormat(
                   panelTitleFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   15.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   nullptr) &&
               createFormat(
                   panelClockFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   26.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   nullptr) &&
               createFormat(
                   toggleIconFormat_,
                   toggleIconFamily,
                   DWRITE_FONT_WEIGHT_NORMAL,
                   18.0f,
                   DWRITE_TEXT_ALIGNMENT_CENTER,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   tooltipFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   9.5f,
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
            if (animation.idleOsdKind != core::IdleOsdKind::None &&
                animation.idleOsdAlpha > 0.001f)
            {
                DrawIdleOsd(layout, animation);
            }
        }
        else if (mode == core::IslandMode::IdlePanel && layout.showIdlePanel)
        {
            DrawIdlePanel(layout, battery, animation);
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
            // Muted calls still show the static bars, but greyed out so the
            // equalizer never implies live microphone input.
            const bool waveformActive = media.isPlaying &&
                !(animation.callMode && animation.callMuted);
            DrawWaveform(
                layout.waveform,
                waveformActive,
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

            if (mode == core::IslandMode::Expanded &&
                animation.hoveredControl != core::IslandControl::None)
            {
                DrawControlTooltip(
                    layout,
                    animation.hoveredControl,
                    animation.callMuted,
                    animation.callDeafened);
            }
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

        // The clock crossfades out under the mini OSD; skip it entirely once
        // fully transparent so the OSD frame stays cheap.
        const float opacity = std::clamp(1.0f - animation.idleOsdAlpha, 0.0f, 1.0f);
        if (opacity <= 0.001f)
        {
            return;
        }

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
        const float clockCenterY = top + height * 0.5f;

        // --- Clock glyph + time (segmented so the colon can blink softly) ---
        // Sized up so both hands stay readable at pill scale; a smaller dial
        // made the hour hand collapse into the center dot.
        constexpr float iconRadius = 8.0f;
        constexpr float iconDiameter = iconRadius * 2.0f;
        constexpr float iconGap = 5.5f;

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
                // Treat the glyph and the time as a single centered cluster
                // so the idle pill reads as one balanced unit.
                const float clusterWidth = iconDiameter + iconGap + totalWidth;
                const float clusterLeft =
                    zone.left + ((zone.right - zone.left) - clusterWidth) * 0.5f;
                const float iconCenterX = clusterLeft + iconRadius;

                DrawClockGlyph(
                    D2D1::Point2F(iconCenterX, clockCenterY),
                    iconRadius,
                    localTime,
                    phase,
                    opacity);

                float segmentX = clusterLeft + iconDiameter + iconGap;

                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * opacity));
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
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * blink * opacity));
                renderTarget_->DrawText(
                    L":",
                    1,
                    clockFormat_.Get(),
                    D2D1::RectF(segmentX, top, segmentX + colonWidth, top + height),
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
                segmentX += colonWidth;

                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * opacity));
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
            DrawClockGlyph(
                D2D1::Point2F(zone.left + iconRadius + 1.0f, clockCenterY),
                iconRadius,
                localTime,
                phase,
                opacity);

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * opacity));
            renderTarget_->DrawText(
                buffer,
                5,
                clockFormat_.Get(),
                D2D1::RectF(
                    zone.left + iconDiameter + iconGap,
                    top,
                    zone.right,
                    top + height),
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
            (battery.charging || lowBattery ? 0.95f : 0.85f) * opacity));
        renderTarget_->DrawText(
            percentBuffer,
            static_cast<UINT32>(wcslen(percentBuffer)),
            timeTrailingFormat_.Get(),
            percentRect,
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);

        // Battery outline and nub.
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.45f * opacity));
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
                accentAlpha * opacity));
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
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.22f * opacity));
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
                                ? D2D1::ColorF(0x0B0B0E, 0.85f * boltPulse * opacity)
                                : D2D1::ColorF(0x65D98B, 0.95f * boltPulse * opacity));
                            renderTarget_->FillGeometry(boltGeometry.Get(), brush_.Get());
                        }
                    }
                }
            }
        }
    }

    void IslandRenderer::DrawClockGlyph(
        D2D1_POINT_2F center,
        float radius,
        const SYSTEMTIME& time,
        float phaseSeconds,
        float opacity)
    {
        // Soft breathing on the ring keeps the idle pill feeling alive.
        const float ringAlpha = 0.78f + 0.12f * (0.5f + 0.5f * std::sin(phaseSeconds * 1.6f));

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, ringAlpha * opacity));
        renderTarget_->DrawEllipse(
            D2D1::Ellipse(center, radius, radius),
            brush_.Get(),
            1.35f);

        // Hands follow the real local time (12-hour dial, 0 at the top,
        // clockwise), which makes the glyph feel functional rather than
        // purely decorative. Seconds are folded into both hands so they
        // creep continuously instead of jumping once per minute: the minute
        // hand sits between minute marks, and the hour hand between hours.
        constexpr float kPiLocal = 3.14159265358979323846f;
        constexpr float kTau = kPiLocal * 2.0f;
        const float seconds =
            static_cast<float>(time.wSecond) +
            static_cast<float>(time.wMilliseconds) / 1000.0f;
        const float minutePosition =
            static_cast<float>(time.wMinute) + seconds / 60.0f;
        const float hourPosition =
            static_cast<float>(time.wHour % 12) + minutePosition / 60.0f;
        const float minuteAngle =
            (minutePosition / 60.0f) * kTau - kPiLocal * 0.5f;
        const float hourAngle =
            (hourPosition / 12.0f) * kTau - kPiLocal * 0.5f;

        // Conventional analog proportions, lengthened so both hands clear
        // the center dot and read at a glance even at this size.
        const float minuteLength = radius * 0.80f;
        const float hourLength = radius * 0.55f;

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f * opacity));
        renderTarget_->DrawLine(
            center,
            D2D1::Point2F(
                center.x + std::cos(hourAngle) * hourLength,
                center.y + std::sin(hourAngle) * hourLength),
            brush_.Get(),
            1.45f);
        renderTarget_->DrawLine(
            center,
            D2D1::Point2F(
                center.x + std::cos(minuteAngle) * minuteLength,
                center.y + std::sin(minuteAngle) * minuteLength),
            brush_.Get(),
            1.15f);
        renderTarget_->FillEllipse(
            D2D1::Ellipse(center, 0.85f, 0.85f),
            brush_.Get());
    }

    void IslandRenderer::DrawIdleOsd(
        const IslandLayout& layout,
        const core::IslandAnimationParams& animation)
    {
        const float alpha = std::clamp(animation.idleOsdAlpha, 0.0f, 1.0f);
        if (animation.idleOsdKind == core::IdleOsdKind::None || alpha <= 0.001f)
        {
            return;
        }

        const float left = layout.capsule.left + 13.0f;
        const float right = layout.capsule.right - 13.0f;
        const float top = layout.capsule.top;
        const float height = layout.capsule.Height();
        const float centerY = top + height * 0.5f;

        // A very small scale-up as it fades in keeps the transition lively
        // without moving the capsule itself. Compose with (and restore) the
        // existing DPI/margin transform instead of replacing it.
        const D2D1_POINT_2F pivot = Center(layout.capsule);
        const float scale = 0.94f + 0.06f * alpha;
        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale, pivot) *
            previousTransform);

        const bool muted = animation.idleOsdKind == core::IdleOsdKind::Muted;
        wchar_t glyph = 0xE767; // Volume speaker.
        if (muted)
        {
            glyph = 0xE74F; // Speaker with slash.
        }
        else if (animation.idleOsdKind == core::IdleOsdKind::Brightness)
        {
            glyph = 0xE706; // Sun.
        }

        const wchar_t glyphText[2]{ glyph, L'\0' };
        brush_->SetColor(D2D1::ColorF(
            0xFFFFFF,
            (muted ? 0.72f : 0.95f) * alpha));
        renderTarget_->DrawText(
            glyphText,
            1,
            toggleIconFormat_.Get(),
            D2D1::RectF(left, top, left + 22.0f, top + height),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);

        wchar_t percentText[8]{};
        ::swprintf_s(
            percentText,
            L"%d%%",
            std::clamp(animation.idleOsdPercent, 0, 100));

        constexpr float percentWidth = 38.0f;
        brush_->SetColor(D2D1::ColorF(
            0xFFFFFF,
            (muted ? 0.62f : 0.92f) * alpha));
        renderTarget_->DrawText(
            percentText,
            static_cast<UINT32>(std::wcslen(percentText)),
            clockFormat_.Get(),
            D2D1::RectF(right - percentWidth, top, right, top + height),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);

        // --- Volume/brightness track --------------------------------------
        const float trackLeft = left + 26.0f;
        const float trackRight = right - percentWidth - 9.0f;
        constexpr float trackHeight = 4.0f;
        const float trackTop = centerY - trackHeight * 0.5f;
        const float trackRadius = trackHeight * 0.5f;

        const D2D1_RECT_F trackRect =
            D2D1::RectF(trackLeft, trackTop, trackRight, trackTop + trackHeight);
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.16f * alpha));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(trackRect, trackRadius, trackRadius),
            brush_.Get());

        const float fraction = std::clamp(animation.idleOsdValue, 0.0f, 1.0f);
        const float fillRight =
            trackLeft + (trackRight - trackLeft) * fraction;
        if (fillRight - trackLeft > 0.5f)
        {
            const D2D1_RECT_F fillRect =
                D2D1::RectF(trackLeft, trackTop, fillRight, trackTop + trackHeight);
            brush_->SetColor(D2D1::ColorF(
                0xFFFFFF,
                (muted ? 0.38f : 0.92f) * alpha));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    fillRect,
                    std::min(trackRadius, (fillRight - trackLeft) * 0.5f),
                    std::min(trackRadius, (fillRight - trackLeft) * 0.5f)),
                brush_.Get());
        }

        renderTarget_->SetTransform(previousTransform);
    }

    void IslandRenderer::DrawIdlePanel(
        const IslandLayout& layout,
        const core::BatteryInfo& battery,
        const core::IslandAnimationParams& animation)
    {
        SYSTEMTIME now{};
        ::GetLocalTime(&now);
        const int year = static_cast<int>(now.wYear);
        const int month = static_cast<int>(now.wMonth);
        const int today = static_cast<int>(now.wDay);

        // --- Calendar (left) -------------------------------------------------
        const RectF& calendar = layout.idlePanelCalendar;
        const float cellWidth = calendar.Width() / 7.0f;

        wchar_t header[48]{};
        ::swprintf_s(
            header,
            L"%s %d",
            MonthName(month).c_str(),
            year);
        DrawTextLine(
            header,
            panelTitleFormat_.Get(),
            RectF{ calendar.left, calendar.top, calendar.right, calendar.top + 17.0f },
            D2D1::ColorF(0xFFFFFF, 0.96f));

        const int firstDay = FirstDayOfWeekSundayBased();
        const float weekdayTop = calendar.top + 22.0f;
        for (int column = 0; column < 7; ++column)
        {
            const int dayOfWeek = (firstDay + column) % 7;
            DrawTextLine(
                AbbreviatedDayName(dayOfWeek),
                tooltipFormat_.Get(),
                RectF{
                    calendar.left + static_cast<float>(column) * cellWidth,
                    weekdayTop,
                    calendar.left + static_cast<float>(column + 1) * cellWidth,
                    weekdayTop + 12.0f },
                D2D1::ColorF(0xA1A1AA, 0.85f));
        }

        const float gridTop = weekdayTop + 15.0f;
        const float cellHeight =
            (calendar.bottom - gridTop) / 6.0f;
        const int leadDays =
            (DayOfWeekFor(year, month, 1) - firstDay + 7) % 7;
        const int daysInMonth = DaysInMonth(year, month);

        for (int day = 1; day <= daysInMonth; ++day)
        {
            const int cell = leadDays + day - 1;
            const int column = cell % 7;
            const int row = cell / 7;
            const RectF cellRect{
                calendar.left + static_cast<float>(column) * cellWidth,
                gridTop + static_cast<float>(row) * cellHeight,
                calendar.left + static_cast<float>(column + 1) * cellWidth,
                gridTop + static_cast<float>(row + 1) * cellHeight
            };

            wchar_t dayText[4]{};
            ::swprintf_s(dayText, L"%d", day);

            const bool isToday = day == today;
            if (isToday)
            {
                const D2D1_POINT_2F center = Center(cellRect);
                brush_->SetColor(D2D1::ColorF(0xFFFFFF));
                renderTarget_->FillEllipse(
                    D2D1::Ellipse(
                        center,
                        std::min(cellWidth, cellHeight) * 0.40f,
                        std::min(cellWidth, cellHeight) * 0.40f),
                    brush_.Get());
            }

            DrawTextLine(
                dayText,
                tooltipFormat_.Get(),
                cellRect,
                isToday
                    ? D2D1::ColorF(0x0B0B0E)
                    : D2D1::ColorF(0xE4E4E7, 0.88f));
        }

        // --- Time, date, battery (right column) ------------------------------
        constexpr float columnX = 206.0f;
        constexpr float columnWidth = 116.0f;

        wchar_t timeText[8]{};
        ::swprintf_s(
            timeText,
            L"%02u:%02u",
            static_cast<unsigned int>(now.wHour),
            static_cast<unsigned int>(now.wMinute));
        DrawTextLine(
            timeText,
            panelClockFormat_.Get(),
            RectF{ columnX, 10.0f, columnX + columnWidth, 38.0f },
            D2D1::ColorF(0xFFFFFF, 0.97f));

        const std::wstring dateLine =
            AbbreviatedDayName(static_cast<int>(now.wDayOfWeek)) + L", " +
            AbbreviatedMonthName(month) + L" " + std::to_wstring(today);
        DrawTextLine(
            dateLine,
            timeFormat_.Get(),
            RectF{ columnX, 40.0f, columnX + columnWidth, 54.0f },
            D2D1::ColorF(0xA1A1AA));

        if (battery.present)
        {
            constexpr float batteryWidth = 24.0f;
            constexpr float batteryHeight = 12.0f;
            const D2D1_RECT_F batteryBody = D2D1::RectF(
                columnX, 58.0f, columnX + batteryWidth, 58.0f + batteryHeight);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.5f));
            renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(batteryBody, 3.0f, 3.0f),
                brush_.Get(),
                1.0f);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.5f));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        columnX + batteryWidth + 1.5f,
                        58.0f + batteryHeight * 0.5f - 2.5f,
                        columnX + batteryWidth + 3.5f,
                        58.0f + batteryHeight * 0.5f + 2.5f),
                    1.0f,
                    1.0f),
                brush_.Get());

            const float percent = battery.percent >= 0
                ? static_cast<float>(battery.percent) / 100.0f
                : 0.0f;
            if (percent > 0.0f)
            {
                const float fillWidth = (batteryWidth - 4.0f) * std::min(percent, 1.0f);
                brush_->SetColor(
                    battery.charging
                        ? D2D1::ColorF(0x65D98B)
                        : D2D1::ColorF(0xE4E4E7, 0.9f));
                renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(
                            columnX + 2.0f,
                            60.0f,
                            columnX + 2.0f + std::max(fillWidth, 2.0f),
                            68.0f),
                        1.5f,
                        1.5f),
                    brush_.Get());
            }

            std::wstring batteryLine;
            if (battery.percent >= 0)
            {
                batteryLine = std::to_wstring(battery.percent) + L"%";
            }
            else
            {
                batteryLine = L"--%";
            }

            if (battery.charging)
            {
                batteryLine += L" • Charging";
            }
            else if (battery.estimatedMinutes >= 0)
            {
                const int hours = battery.estimatedMinutes / 60;
                const int minutes = battery.estimatedMinutes % 60;
                wchar_t estimate[32]{};
                ::swprintf_s(estimate, L" • ~%dh %02dm left", hours, minutes);
                batteryLine += estimate;
            }

            DrawTextLine(
                batteryLine,
                timeFormat_.Get(),
                RectF{ columnX + 31.0f, 57.0f, columnX + columnWidth, 71.0f },
                D2D1::ColorF(0xFFFFFF, 0.9f));
        }

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.10f));
        renderTarget_->DrawLine(
            D2D1::Point2F(columnX, 76.0f),
            D2D1::Point2F(columnX + columnWidth, 76.0f),
            brush_.Get(),
            1.0f);

        // --- Volume & brightness sliders -------------------------------------
        // Thin tracks with a white thumb, green fill (the island accent),
        // and small library glyph icons — no text, matching the chips. The
        // fill follows the cached state instantly during a drag; hardware
        // writes are throttled inside the service.
        const auto drawSliderRow = [this](
            const RectF& trackRect,
            float fraction,
            bool available,
            bool grayFill,
            bool emphasized)
        {
            brush_->SetColor(available
                ? D2D1::ColorF(0x2A2A30)
                : D2D1::ColorF(0x1A1A20));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(ToRect(trackRect), 2.0f, 2.0f),
                brush_.Get());

            const float clamped = std::clamp(fraction, 0.0f, 1.0f);
            if (clamped > 0.0f)
            {
                D2D1_RECT_F fill = ToRect(trackRect);
                fill.right = fill.left + trackRect.Width() * clamped;
                brush_->SetColor(!available || grayFill
                    ? D2D1::ColorF(0x4B4B54)
                    : D2D1::ColorF(0x65D98B));
                renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(fill, 2.0f, 2.0f),
                    brush_.Get());
            }

            brush_->SetColor(available
                ? D2D1::ColorF(0xFFFFFF)
                : D2D1::ColorF(0x55555E));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(
                    D2D1::Point2F(
                        trackRect.left + trackRect.Width() * clamped,
                        (trackRect.top + trackRect.bottom) * 0.5f),
                    emphasized ? 6.5f : 5.5f,
                    emphasized ? 6.5f : 5.5f),
                brush_.Get());
        };

        const float volumeFraction = animation.volumeAvailable
            ? std::clamp(animation.volume, 0.0f, 1.0f)
            : 0.0f;
        const float brightnessFraction = animation.brightnessAvailable &&
                animation.brightness >= 0
            ? static_cast<float>(animation.brightness) / 100.0f
            : 0.0f;

        // Both slider icons use identical 24×24 boxes centered on their
        // tracks and the same centered-glyph drawing as the toggle chips,
        // so speaker and sun sit at exactly the same optical position.
        const auto drawSliderIcon = [this](
            wchar_t glyph,
            const RectF& box,
            const D2D1_COLOR_F& color)
        {
            const wchar_t text[2]{ glyph, L'\0' };
            const D2D1_POINT_2F center = Center(box);
            brush_->SetColor(color);
            renderTarget_->DrawText(
                text,
                1,
                toggleIconFormat_.Get(),
                D2D1::RectF(
                    center.x - 24.0f,
                    center.y - 12.0f,
                    center.x + 24.0f,
                    center.y + 12.0f),
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        };

        const D2D1_COLOR_F volumeIconColor = !animation.volumeAvailable
            ? D2D1::ColorF(0xA1A1AA, 0.30f)
            : (animation.volumeMuted
                ? D2D1::ColorF(0xF87171, 0.95f)
                : D2D1::ColorF(0xFFFFFF, 0.90f));
        drawSliderIcon(L'\xE767', layout.volumeIcon, volumeIconColor);

        const D2D1_COLOR_F brightnessIconColor = animation.brightnessAvailable
            ? D2D1::ColorF(0xFFFFFF, 0.90f)
            : D2D1::ColorF(0xA1A1AA, 0.30f);
        drawSliderIcon(L'\xE706', layout.brightnessIcon, brightnessIconColor);

        drawSliderRow(
            layout.volumeSlider,
            volumeFraction,
            animation.volumeAvailable,
            animation.volumeMuted,
            animation.idlePanelHoveredSlider == 0);
        drawSliderRow(
            layout.brightnessSlider,
            brightnessFraction,
            animation.brightnessAvailable,
            false,
            animation.idlePanelHoveredSlider == 1);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.10f));
        renderTarget_->DrawLine(
            D2D1::Point2F(columnX, 122.0f),
            D2D1::Point2F(columnX + columnWidth, 122.0f),
            brush_.Get(),
            1.0f);

        // --- Quick toggles (2 × 2 icon-only chips) ---------------------------
        const bool available[] = {
            animation.wifiAvailable,
            animation.bluetoothAvailable,
            animation.airplaneAvailable,
            true
        };
        const bool switchedOn[] = {
            animation.wifiOn,
            animation.bluetoothOn,
            animation.airplaneOn,
            animation.darkTheme
        };

        for (int index = 0; index < 4; ++index)
        {
            const RectF& chip = layout.quickToggles[index];
            const D2D1_RECT_F chipRect = ToRect(chip);
            const D2D1_ROUNDED_RECT chipShape =
                D2D1::RoundedRect(chipRect, 10.0f, 10.0f);

            D2D1_COLOR_F background;
            D2D1_COLOR_F iconColor;
            if (!available[index])
            {
                background = D2D1::ColorF(0x111116);
                iconColor = D2D1::ColorF(0xA1A1AA, 0.30f);
            }
            else if (switchedOn[index])
            {
                background = D2D1::ColorF(0x1D3B2A);
                iconColor = D2D1::ColorF(0x65D98B, 0.97f);
            }
            else
            {
                background = D2D1::ColorF(0x17171C);
                iconColor = D2D1::ColorF(0xD4D4D8, 0.85f);
            }

            brush_->SetColor(background);
            renderTarget_->FillRoundedRectangle(chipShape, brush_.Get());

            if (animation.idlePanelHoveredToggle == index && available[index])
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.28f));
                renderTarget_->DrawRoundedRectangle(chipShape, brush_.Get(), 1.0f);
            }

            // Icon-only chips (no text labels): the glyph is centered in
            // the chip and sized up to carry the whole control on its own.
            DrawToggleIcon(
                index,
                D2D1::Point2F(
                    (chip.left + chip.right) * 0.5f,
                    (chip.top + chip.bottom) * 0.5f),
                8.5f,
                iconColor);
        }
    }

    void IslandRenderer::DrawToggleIcon(
        int index,
        D2D1_POINT_2F center,
        float radius,
        const D2D1_COLOR_F& color)
    {
        // Glyphs from the Windows icon-font libraries, verified against
        // the installed fonts on this machine: Wi-Fi U+E701, Bluetooth
        // U+E702, Moon U+E708, Airplane U+E709. Drawing the library
        // glyphs keeps the shapes exactly as Windows itself renders
        // them (e.g. in Quick Settings) instead of hand-approximations.
        wchar_t glyph = L'\xE708';
        switch (index)
        {
        case 0:
            glyph = L'\xE701';
            break;
        case 1:
            glyph = L'\xE702';
            break;
        case 2:
            glyph = L'\xE709';
            break;
        default:
            glyph = L'\xE708';
            break;
        }

        const wchar_t text[2]{ glyph, L'\0' };
        brush_->SetColor(color);
        renderTarget_->DrawText(
            text,
            1,
            toggleIconFormat_.Get(),
            D2D1::RectF(
                center.x - radius * 2.4f,
                center.y - radius * 1.5f,
                center.x + radius * 2.4f,
                center.y + radius * 1.5f),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);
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

            // End-call button: draw the design PNG from assets/icons directly
            // (embedded as RCDATA) so the glyph matches the supplied asset.
            EnsureEndCallBitmap();

            const D2D1_RECT_F hangupRect = ToRect(layout.nextButton);
            if (endCallBitmap_ != nullptr)
            {
                renderTarget_->DrawBitmap(
                    endCallBitmap_.Get(),
                    &hangupRect,
                    1.0f,
                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            else
            {
                // Fallback keeps the control visible if the resource cannot
                // be decoded for any reason.
                const D2D1_POINT_2F hangupCenter = Center(layout.nextButton);
                const float hangupRadius =
                    std::min(layout.nextButton.Width(), layout.nextButton.Height()) * 0.5f;
                brush_->SetColor(D2D1::ColorF(0xDC2626));
                renderTarget_->FillEllipse(
                    D2D1::Ellipse(hangupCenter, hangupRadius, hangupRadius),
                    brush_.Get());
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

    void IslandRenderer::DrawControlTooltip(
        const IslandLayout& layout,
        core::IslandControl control,
        bool callMuted,
        bool callDeafened)
    {
        const wchar_t* label = L"";
        const RectF* anchor = nullptr;

        switch (control)
        {
        case core::IslandControl::Previous:
            label = L"Previous";
            anchor = &layout.previousButton;
            break;
        case core::IslandControl::PlayPause:
            label = L"Play / Pause";
            anchor = &layout.playPauseButton;
            break;
        case core::IslandControl::Next:
            label = L"Next";
            anchor = &layout.nextButton;
            break;
        case core::IslandControl::Microphone:
            label = callMuted ? L"Unmute" : L"Mute";
            anchor = &layout.previousButton;
            break;
        case core::IslandControl::Deafen:
            label = callDeafened ? L"Undeafen" : L"Deafen";
            anchor = &layout.playPauseButton;
            break;
        case core::IslandControl::Hangup:
            label = L"End call";
            anchor = &layout.nextButton;
            break;
        case core::IslandControl::None:
            return;
        }

        if (anchor == nullptr || tooltipFormat_ == nullptr)
        {
            return;
        }

        const UINT32 length = static_cast<UINT32>(wcslen(label));

        ComPtr<IDWriteTextLayout> textLayout;
        if (FAILED(writeFactory_->CreateTextLayout(
                label,
                length,
                tooltipFormat_.Get(),
                240.0f,
                40.0f,
                textLayout.ReleaseAndGetAddressOf())))
        {
            return;
        }

        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(textLayout->GetMetrics(&metrics)))
        {
            return;
        }

        constexpr float paddingX = 7.5f;
        constexpr float chipHeight = 17.0f;
        const float chipWidth = metrics.widthIncludingTrailingWhitespace + paddingX * 2.0f;
        const float centerX = (anchor->left + anchor->right) * 0.5f;

        float chipLeft = centerX - chipWidth * 0.5f;
        const float minLeft = layout.capsule.left + 6.0f;
        const float maxLeft = layout.capsule.right - chipWidth - 6.0f;
        if (maxLeft >= minLeft)
        {
            chipLeft = std::clamp(chipLeft, minLeft, maxLeft);
        }

        // Float the chip just above the hovered button so it never covers the
        // control itself.
        const float chipBottom = anchor->top - 3.0f;
        const float chipTop = chipBottom - chipHeight;

        const D2D1_ROUNDED_RECT chip = D2D1::RoundedRect(
            D2D1::RectF(chipLeft, chipTop, chipLeft + chipWidth, chipBottom),
            chipHeight * 0.5f,
            chipHeight * 0.5f);

        brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.94f));
        renderTarget_->FillRoundedRectangle(chip, brush_.Get());
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.16f));
        renderTarget_->DrawRoundedRectangle(chip, brush_.Get(), 1.0f);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f));
        renderTarget_->DrawText(
            label,
            length,
            tooltipFormat_.Get(),
            D2D1::RectF(chipLeft, chipTop, chipLeft + chipWidth, chipBottom),
            brush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    void IslandRenderer::EnsureEndCallBitmap()
    {
        if (endCallBitmap_ != nullptr || endCallIconAttempted_)
        {
            return;
        }

        endCallIconAttempted_ = true;

        const HRSRC resource = ::FindResourceW(
            nullptr,
            MAKEINTRESOURCEW(IDR_END_CALL_ICON),
            RT_RCDATA);
        if (resource == nullptr)
        {
            utils::Logger::Instance().Warning(
                L"End-call icon resource is missing; using the fallback glyph.");
            return;
        }

        const HGLOBAL loaded = ::LoadResource(nullptr, resource);
        const void* data = loaded != nullptr ? ::LockResource(loaded) : nullptr;
        const DWORD size = ::SizeofResource(nullptr, resource);
        if (data == nullptr || size == 0)
        {
            utils::Logger::Instance().Warning(
                L"Loading the end-call icon resource failed.");
            return;
        }

        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT result = ::CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(wicFactory.GetAddressOf()));
        if (FAILED(result))
        {
            utils::Logger::Instance().Warning(
                L"Creating the WIC imaging factory failed.");
            return;
        }

        ComPtr<IStream> stream;
        result = ::CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf());
        if (FAILED(result))
        {
            return;
        }

        ULONG written = 0;
        result = stream->Write(data, size, &written);
        if (FAILED(result) || written != size)
        {
            return;
        }

        LARGE_INTEGER origin{};
        stream->Seek(origin, STREAM_SEEK_SET, nullptr);

        ComPtr<IWICBitmapDecoder> decoder;
        result = wicFactory->CreateDecoderFromStream(
            stream.Get(),
            nullptr,
            WICDecodeMetadataCacheOnLoad,
            decoder.GetAddressOf());
        if (FAILED(result))
        {
            return;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        result = decoder->GetFrame(0, frame.GetAddressOf());
        if (FAILED(result))
        {
            return;
        }

        ComPtr<IWICFormatConverter> converter;
        result = wicFactory->CreateFormatConverter(converter.GetAddressOf());
        if (FAILED(result))
        {
            return;
        }

        result = converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
        if (FAILED(result))
        {
            return;
        }

        UINT width = 0;
        UINT height = 0;
        result = converter->GetSize(&width, &height);
        if (FAILED(result) || width == 0 || height == 0)
        {
            return;
        }

        const UINT stride = width * 4;
        std::vector<BYTE> pixels(static_cast<std::size_t>(stride) * height);
        result = converter->CopyPixels(
            nullptr,
            stride,
            static_cast<UINT>(pixels.size()),
            pixels.data());
        if (FAILED(result))
        {
            return;
        }

        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM,
                D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);

        result = renderTarget_->CreateBitmap(
            D2D1::SizeU(width, height),
            pixels.data(),
            stride,
            &properties,
            endCallBitmap_.ReleaseAndGetAddressOf());
        if (FAILED(result))
        {
            utils::Logger::Instance().Warning(
                L"Creating the end-call icon bitmap failed.");
        }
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
