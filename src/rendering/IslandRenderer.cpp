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

    // Samples a coarse grid of pixels from a decoded BGRA premultiplied cover
    // to extract a bright, vibrant accent color suitable for pure-black UI
    // (waveform tint and subtle ambient glow behind artwork). Runs once per
    // track change (~144 pixel reads).
    bool ExtractArtworkAccent(
        const aether::core::ArtworkImage& image,
        D2D1_COLOR_F& outColor) noexcept
    {
        if (image.width == 0 || image.height == 0 ||
            image.pixels.size() < static_cast<std::size_t>(image.width) * image.height * 4)
        {
            return false;
        }

        constexpr int kGrid = 12;
        double sumR = 0.0;
        double sumG = 0.0;
        double sumB = 0.0;
        double totalWeight = 0.0;

        for (int gy = 0; gy < kGrid; ++gy)
        {
            const uint32_t y = static_cast<uint32_t>(
                (0.10 + 0.80 * (static_cast<double>(gy) + 0.5) / kGrid) *
                static_cast<double>(image.height));
            const uint32_t clampedY = std::min(y, image.height - 1);

            for (int gx = 0; gx < kGrid; ++gx)
            {
                const uint32_t x = static_cast<uint32_t>(
                    (0.10 + 0.80 * (static_cast<double>(gx) + 0.5) / kGrid) *
                    static_cast<double>(image.width));
                const uint32_t clampedX = std::min(x, image.width - 1);

                const std::size_t idx =
                    (static_cast<std::size_t>(clampedY) * image.width + clampedX) * 4;
                const float a = static_cast<float>(image.pixels[idx + 3]) / 255.0f;
                if (a < 0.5f)
                {
                    continue;
                }

                const float b = std::clamp(
                    (static_cast<float>(image.pixels[idx + 0]) / 255.0f) / a, 0.0f, 1.0f);
                const float g = std::clamp(
                    (static_cast<float>(image.pixels[idx + 1]) / 255.0f) / a, 0.0f, 1.0f);
                const float r = std::clamp(
                    (static_cast<float>(image.pixels[idx + 2]) / 255.0f) / a, 0.0f, 1.0f);

                const float maxC = std::max({ r, g, b });
                const float minC = std::min({ r, g, b });
                const float delta = maxC - minC;
                const float sat = maxC > 0.001f ? delta / maxC : 0.0f;
                if (sat < 0.14f || maxC < 0.14f)
                {
                    continue;
                }

                const double weight =
                    static_cast<double>(sat * sat) * (0.25 + 0.75 * static_cast<double>(maxC));
                sumR += static_cast<double>(r) * weight;
                sumG += static_cast<double>(g) * weight;
                sumB += static_cast<double>(b) * weight;
                totalWeight += weight;
            }
        }

        if (totalWeight < 0.05)
        {
            return false;
        }

        float r = static_cast<float>(sumR / totalWeight);
        float g = static_cast<float>(sumG / totalWeight);
        float b = static_cast<float>(sumB / totalWeight);

        // Convert to HSV, lift brightness/saturation for legibility on pure
        // OLED black, and convert back.
        const float maxC = std::max({ r, g, b });
        const float minC = std::min({ r, g, b });
        const float delta = maxC - minC;

        float hue = 0.0f;
        if (delta > 0.0001f)
        {
            if (maxC == r)
            {
                hue = std::fmod((g - b) / delta, 6.0f);
            }
            else if (maxC == g)
            {
                hue = (b - r) / delta + 2.0f;
            }
            else
            {
                hue = (r - g) / delta + 4.0f;
            }
            hue *= 60.0f;
            if (hue < 0.0f)
            {
                hue += 360.0f;
            }
        }

        const float sat = std::clamp(maxC > 0.001f ? delta / maxC : 0.0f, 0.48f, 0.84f);
        const float val = std::clamp(maxC, 0.80f, 0.96f);

        const float c = val * sat;
        const float x = c * (1.0f - std::abs(std::fmod(hue / 60.0f, 2.0f) - 1.0f));
        const float m = val - c;
        float outR = 0.0f;
        float outG = 0.0f;
        float outB = 0.0f;
        if (hue < 60.0f) { outR = c; outG = x; }
        else if (hue < 120.0f) { outR = x; outG = c; }
        else if (hue < 180.0f) { outG = c; outB = x; }
        else if (hue < 240.0f) { outG = x; outB = c; }
        else if (hue < 300.0f) { outR = x; outB = c; }
        else { outR = c; outB = x; }

        outColor = D2D1::ColorF(outR + m, outG + m, outB + m, 1.0f);
        return true;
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

        if (roundCapStroke_ == nullptr)
        {
            const D2D1_STROKE_STYLE_PROPERTIES strokeProps =
                D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_CAP_STYLE_ROUND,
                    D2D1_LINE_JOIN_ROUND);
            const HRESULT result = d2dFactory_->CreateStrokeStyle(
                strokeProps,
                nullptr,
                0,
                roundCapStroke_.ReleaseAndGetAddressOf());
            if (!Succeeded(result, L"ID2D1Factory::CreateStrokeStyle failed."))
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
        batteryPercentFormat_.Reset();
        panelTitleFormat_.Reset();
        panelClockFormat_.Reset();
        toggleIconFormat_.Reset();
        panelIconFormat_.Reset();
        tooltipFormat_.Reset();
        callTimerFormat_.Reset();
        callButtonLabelFormat_.Reset();
        callSubtitleFormat_.Reset();
        callEyebrowFormat_.Reset();

        cachedCapsuleGeometry_.Reset();
        cachedBubbleClipGeometry_.Reset();
        callHandsetGeometry_.Reset();
        callMicCradleGeometry_.Reset();
        callHeadbandGeometry_.Reset();
        callDiscordGlyphGeometry_.Reset();
        roundCapStroke_.Reset();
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
        cachedRimBrush_.Reset();
        cachedRimTop_ = -1.0f;
        cachedRimBottom_ = -1.0f;
        cachedRimHoverKey_ = -1;
        cachedRimTintKey_ = -1;
        cachedGlowBrush_.Reset();
        cachedGlowRadiusX_ = -1.0f;
        cachedGlowRadiusY_ = -1.0f;
        cachedGlowKey_ = 0;
        cachedSecondaryGlowBrush_.Reset();
        cachedSecondaryGlowRadiusX_ = -1.0f;
        cachedSecondaryGlowRadiusY_ = -1.0f;
        cachedSecondaryGlowKey_ = 0;
        cachedCallAvatarBrush_.Reset();
        cachedCallAvatarTheme_ = -1;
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
            hasArtworkAccent_ = false;
            return;
        }

        if (artwork_ == artwork && artworkBitmap_ != nullptr)
        {
            return;
        }

        artwork_ = artwork;
        artworkBitmap_.Reset();
        hasArtworkAccent_ = ExtractArtworkAccent(*artwork, artworkAccent_);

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
                   15.5f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   &expandedTitleTrimming_) &&
               createFormat(
                   expandedArtistFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_NORMAL,
                   12.5f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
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
                   batteryPercentFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_BOLD,
                   10.5f,
                   DWRITE_TEXT_ALIGNMENT_CENTER,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   panelTitleFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   13.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   nullptr) &&
               createFormat(
                   panelClockFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   24.0f,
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
                   panelIconFormat_,
                   toggleIconFamily,
                   DWRITE_FONT_WEIGHT_NORMAL,
                   14.0f,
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
                   nullptr) &&
               createFormat(
                   callTimerFormat_,
                   L"Segoe UI Variable Display",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   12.5f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   callButtonLabelFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   12.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   callSubtitleFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_MEDIUM,
                   11.5f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                   nullptr) &&
               createFormat(
                   callEyebrowFormat_,
                   L"Segoe UI Variable Text",
                   DWRITE_FONT_WEIGHT_BOLD,
                   9.0f,
                   DWRITE_TEXT_ALIGNMENT_LEADING,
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

        DrawCapsule(layout, animation.hoverAmount, animation.callMode, animation.callMuted);
        DrawContent(layout, media, mode, artwork, animation, battery);
        if (layout.showSecondaryBubble &&
            animation.secondaryBubbleKind != core::SecondaryBubbleKind::None &&
            animation.secondaryBubbleOpacity > 0.001f)
        {
            DrawSecondaryBubble(layout, artwork, animation);
        }

        return renderTarget_->EndDraw();
    }

    void IslandRenderer::EnsureCapsuleGeometry(const RectF& capsule, float cornerRadius)
    {
        if (cachedCapsuleGeometry_ != nullptr &&
            cachedCapsuleRect_.left == capsule.left &&
            cachedCapsuleRect_.top == capsule.top &&
            cachedCapsuleRect_.right == capsule.right &&
            cachedCapsuleRect_.bottom == capsule.bottom &&
            cachedCapsuleRadius_ == cornerRadius)
        {
            return;
        }

        cachedCapsuleGeometry_.Reset();
        const HRESULT result = d2dFactory_->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(ToRect(capsule), cornerRadius, cornerRadius),
            cachedCapsuleGeometry_.ReleaseAndGetAddressOf());
        if (SUCCEEDED(result))
        {
            cachedCapsuleRect_ = capsule;
            cachedCapsuleRadius_ = cornerRadius;
        }
        else
        {
            cachedCapsuleRadius_ = -1.0f;
            LogResult(L"Creating the capsule clip geometry failed.", result);
        }
    }

    void IslandRenderer::EnsureRimBrush(
        const RectF& capsule,
        float hoverAmount,
        bool callMode,
        bool callMuted)
    {
        const int hoverKey = static_cast<int>(std::lround(std::clamp(hoverAmount, 0.0f, 1.0f) * 64.0f));
        const int tintKey = callMode ? (callMuted ? 2 : 1) : 0;

        if (cachedRimBrush_ != nullptr &&
            cachedRimTop_ == capsule.top &&
            cachedRimBottom_ == capsule.bottom &&
            cachedRimHoverKey_ == hoverKey &&
            cachedRimTintKey_ == tintKey)
        {
            return;
        }

        cachedRimBrush_.Reset();
        const float hover = static_cast<float>(hoverKey) / 64.0f;
        D2D1_COLOR_F topColor = D2D1::ColorF(0xFFFFFF, 0.16f + 0.16f * hover);
        if (tintKey == 1)
        {
            topColor = D2D1::ColorF(0x30D158, 0.24f + 0.18f * hover);
        }
        else if (tintKey == 2)
        {
            topColor = D2D1::ColorF(0xFF453A, 0.24f + 0.18f * hover);
        }

        const D2D1_GRADIENT_STOP stops[3] = {
            { 0.0f, topColor },
            { 0.45f, D2D1::ColorF(0xFFFFFF, 0.06f + 0.10f * hover) },
            { 1.0f, D2D1::ColorF(0xFFFFFF, 0.04f + 0.08f * hover) }
        };

        ComPtr<ID2D1GradientStopCollection> stopCollection;
        if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                stops,
                3,
                D2D1_GAMMA_2_2,
                D2D1_EXTEND_MODE_CLAMP,
                stopCollection.ReleaseAndGetAddressOf())))
        {
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
            props.startPoint = D2D1::Point2F(capsule.left, capsule.top);
            props.endPoint = D2D1::Point2F(capsule.left, capsule.bottom);
            if (SUCCEEDED(renderTarget_->CreateLinearGradientBrush(
                    props,
                    stopCollection.Get(),
                    cachedRimBrush_.ReleaseAndGetAddressOf())))
            {
                cachedRimTop_ = capsule.top;
                cachedRimBottom_ = capsule.bottom;
                cachedRimHoverKey_ = hoverKey;
                cachedRimTintKey_ = tintKey;
            }
        }
    }

    void IslandRenderer::EnsureGlowBrush(
        D2D1_POINT_2F center,
        float radiusX,
        float radiusY,
        const D2D1_COLOR_F& color,
        float peakAlpha)
    {
        const uint32_t r = static_cast<uint32_t>(std::clamp(color.r, 0.0f, 1.0f) * 255.0f);
        const uint32_t g = static_cast<uint32_t>(std::clamp(color.g, 0.0f, 1.0f) * 255.0f);
        const uint32_t b = static_cast<uint32_t>(std::clamp(color.b, 0.0f, 1.0f) * 255.0f);
        // Quantize alpha to 64 steps so subtle speaking-pulse transitions stay
        // smooth while avoiding unnecessary COM brush churn.
        const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(peakAlpha, 0.0f, 1.0f) * 64.0f));
        const uint32_t key = (r << 24) | (g << 16) | (b << 8) | a;

        if (cachedGlowBrush_ != nullptr &&
            cachedGlowCenter_.x == center.x &&
            cachedGlowCenter_.y == center.y &&
            cachedGlowRadiusX_ == radiusX &&
            cachedGlowRadiusY_ == radiusY &&
            cachedGlowKey_ == key)
        {
            return;
        }

        cachedGlowBrush_.Reset();
        const float alpha = static_cast<float>(a) / 64.0f;
        const D2D1_GRADIENT_STOP glowStops[3] = {
            { 0.0f, D2D1::ColorF(color.r, color.g, color.b, alpha) },
            { 0.55f, D2D1::ColorF(color.r, color.g, color.b, alpha * 0.28f) },
            { 1.0f, D2D1::ColorF(color.r, color.g, color.b, 0.0f) }
        };

        ComPtr<ID2D1GradientStopCollection> glowCollection;
        if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                glowStops,
                3,
                D2D1_GAMMA_2_2,
                D2D1_EXTEND_MODE_CLAMP,
                glowCollection.ReleaseAndGetAddressOf())))
        {
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES glowProps{};
            glowProps.center = center;
            glowProps.radiusX = radiusX;
            glowProps.radiusY = radiusY;
            if (SUCCEEDED(renderTarget_->CreateRadialGradientBrush(
                    glowProps,
                    glowCollection.Get(),
                    cachedGlowBrush_.ReleaseAndGetAddressOf())))
            {
                cachedGlowCenter_ = center;
                cachedGlowRadiusX_ = radiusX;
                cachedGlowRadiusY_ = radiusY;
                cachedGlowKey_ = key;
            }
        }
    }

    void IslandRenderer::EnsureSecondaryGlowBrush(
        D2D1_POINT_2F center,
        float radiusX,
        float radiusY,
        const D2D1_COLOR_F& color,
        float peakAlpha)
    {
        const uint32_t r = static_cast<uint32_t>(std::clamp(color.r, 0.0f, 1.0f) * 255.0f);
        const uint32_t g = static_cast<uint32_t>(std::clamp(color.g, 0.0f, 1.0f) * 255.0f);
        const uint32_t b = static_cast<uint32_t>(std::clamp(color.b, 0.0f, 1.0f) * 255.0f);
        const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(peakAlpha, 0.0f, 1.0f) * 64.0f));
        const uint32_t key = (r << 24) | (g << 16) | (b << 8) | a;

        if (cachedSecondaryGlowBrush_ != nullptr &&
            cachedSecondaryGlowCenter_.x == center.x &&
            cachedSecondaryGlowCenter_.y == center.y &&
            cachedSecondaryGlowRadiusX_ == radiusX &&
            cachedSecondaryGlowRadiusY_ == radiusY &&
            cachedSecondaryGlowKey_ == key)
        {
            return;
        }

        cachedSecondaryGlowBrush_.Reset();
        const float alpha = static_cast<float>(a) / 64.0f;
        const D2D1_GRADIENT_STOP glowStops[3] = {
            { 0.0f, D2D1::ColorF(color.r, color.g, color.b, alpha) },
            { 0.55f, D2D1::ColorF(color.r, color.g, color.b, alpha * 0.28f) },
            { 1.0f, D2D1::ColorF(color.r, color.g, color.b, 0.0f) }
        };

        ComPtr<ID2D1GradientStopCollection> glowCollection;
        if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                glowStops,
                3,
                D2D1_GAMMA_2_2,
                D2D1_EXTEND_MODE_CLAMP,
                glowCollection.ReleaseAndGetAddressOf())))
        {
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES glowProps{};
            glowProps.center = center;
            glowProps.radiusX = radiusX;
            glowProps.radiusY = radiusY;
            if (SUCCEEDED(renderTarget_->CreateRadialGradientBrush(
                    glowProps,
                    glowCollection.Get(),
                    cachedSecondaryGlowBrush_.ReleaseAndGetAddressOf())))
            {
                cachedSecondaryGlowCenter_ = center;
                cachedSecondaryGlowRadiusX_ = radiusX;
                cachedSecondaryGlowRadiusY_ = radiusY;
                cachedSecondaryGlowKey_ = key;
            }
        }
    }

    void IslandRenderer::EnsureCallIconGeometries()
    {
        if (d2dFactory_ == nullptr)
        {
            return;
        }

        // 1) Authentic chunky Apple SF Symbols `phone.down.fill` handset
        //    normalized around origin (~17 × 7.6 DIP).
        if (callHandsetGeometry_ == nullptr)
        {
            ComPtr<ID2D1PathGeometry> geometry;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(geometry.ReleaseAndGetAddressOf())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(geometry->Open(sink.GetAddressOf())))
                {
                    sink->BeginFigure(D2D1::Point2F(-8.5f, 1.4f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-8.7f, -2.6f),
                        D2D1::Point2F(-4.4f, -4.1f),
                        D2D1::Point2F(0.0f, -4.1f)));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(4.4f, -4.1f),
                        D2D1::Point2F(8.7f, -2.6f),
                        D2D1::Point2F(8.5f, 1.4f)));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(8.4f, 2.9f),
                        D2D1::Point2F(7.2f, 3.6f),
                        D2D1::Point2F(5.6f, 3.3f)));
                    sink->AddLine(D2D1::Point2F(3.7f, 2.9f));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(2.9f, 2.7f),
                        D2D1::Point2F(2.7f, 1.9f),
                        D2D1::Point2F(2.7f, 1.0f)));
                    sink->AddLine(D2D1::Point2F(2.7f, 0.2f));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(1.8f, -0.45f),
                        D2D1::Point2F(-1.8f, -0.45f),
                        D2D1::Point2F(-2.7f, 0.2f)));
                    sink->AddLine(D2D1::Point2F(-2.7f, 1.0f));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-2.7f, 1.9f),
                        D2D1::Point2F(-2.9f, 2.7f),
                        D2D1::Point2F(-3.7f, 2.9f)));
                    sink->AddLine(D2D1::Point2F(-5.6f, 3.3f));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-7.2f, 3.6f),
                        D2D1::Point2F(-8.4f, 2.9f),
                        D2D1::Point2F(-8.5f, 1.4f)));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

                    if (SUCCEEDED(sink->Close()))
                    {
                        callHandsetGeometry_ = std::move(geometry);
                    }
                }
            }
        }

        // 2) Exact Bezier U-cradle arc for SF Symbols `mic.fill` (no clip hack).
        if (callMicCradleGeometry_ == nullptr)
        {
            ComPtr<ID2D1PathGeometry> geometry;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(geometry.ReleaseAndGetAddressOf())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(geometry->Open(sink.GetAddressOf())))
                {
                    sink->BeginFigure(D2D1::Point2F(-5.1f, -1.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-5.1f, 2.3f),
                        D2D1::Point2F(-2.8f, 4.1f),
                        D2D1::Point2F(0.0f, 4.1f)));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(2.8f, 4.1f),
                        D2D1::Point2F(5.1f, 2.3f),
                        D2D1::Point2F(5.1f, -1.2f)));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);

                    if (SUCCEEDED(sink->Close()))
                    {
                        callMicCradleGeometry_ = std::move(geometry);
                    }
                }
            }
        }

        // 3) Exact Bezier over-ear headband arch for Apple `headphones` symbol.
        if (callHeadbandGeometry_ == nullptr)
        {
            ComPtr<ID2D1PathGeometry> geometry;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(geometry.ReleaseAndGetAddressOf())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(geometry->Open(sink.GetAddressOf())))
                {
                    sink->BeginFigure(D2D1::Point2F(-6.1f, 1.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-6.3f, -3.9f),
                        D2D1::Point2F(-3.6f, -6.2f),
                        D2D1::Point2F(0.0f, -6.2f)));
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(3.6f, -6.2f),
                        D2D1::Point2F(6.3f, -3.9f),
                        D2D1::Point2F(6.1f, 1.2f)));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);

                    if (SUCCEEDED(sink->Close()))
                    {
                        callHeadbandGeometry_ = std::move(geometry);
                    }
                }
            }
        }

        // 4) Stylized sleek Discord visor emblem normalized around origin
        //    (~19 × 14.5 DIP) for the glossy Discord call orb.
        if (callDiscordGlyphGeometry_ == nullptr)
        {
            ComPtr<ID2D1PathGeometry> geometry;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(geometry.ReleaseAndGetAddressOf())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(geometry->Open(sink.GetAddressOf())))
                {
                    sink->BeginFigure(D2D1::Point2F(-3.6f, -6.1f), D2D1_FIGURE_BEGIN_FILLED);
                    // Top gentle bridge
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-1.4f, -5.5f),
                        D2D1::Point2F(1.4f, -5.5f),
                        D2D1::Point2F(3.6f, -6.1f)));
                    // Top-right ear / shoulder
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(5.5f, -6.4f),
                        D2D1::Point2F(7.4f, -5.6f),
                        D2D1::Point2F(8.3f, -3.5f)));
                    // Right cheek curve
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(9.5f, -0.6f),
                        D2D1::Point2F(9.7f, 2.7f),
                        D2D1::Point2F(8.7f, 5.1f)));
                    // Bottom-right corner
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(7.6f, 6.2f),
                        D2D1::Point2F(5.8f, 6.7f),
                        D2D1::Point2F(4.4f, 6.4f)));
                    // Bottom-right inner notch
                    sink->AddLine(D2D1::Point2F(3.3f, 4.9f));
                    // Bottom subtle bridge
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(1.2f, 5.4f),
                        D2D1::Point2F(-1.2f, 5.4f),
                        D2D1::Point2F(-3.3f, 4.9f)));
                    // Bottom-left inner notch
                    sink->AddLine(D2D1::Point2F(-4.4f, 6.4f));
                    // Bottom-left corner
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-5.8f, 6.7f),
                        D2D1::Point2F(-7.6f, 6.2f),
                        D2D1::Point2F(-8.7f, 5.1f)));
                    // Left cheek curve
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-9.7f, 2.7f),
                        D2D1::Point2F(-9.5f, -0.6f),
                        D2D1::Point2F(-8.3f, -3.5f)));
                    // Top-left ear / shoulder
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(-7.4f, -5.6f),
                        D2D1::Point2F(-5.5f, -6.4f),
                        D2D1::Point2F(-3.6f, -6.1f)));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

                    if (SUCCEEDED(sink->Close()))
                    {
                        callDiscordGlyphGeometry_ = std::move(geometry);
                    }
                }
            }
        }
    }

    void IslandRenderer::DrawCapsule(
        const IslandLayout& layout,
        float hoverAmount,
        bool callMode,
        bool callMuted)
    {
        const D2D1_ROUNDED_RECT capsule = D2D1::RoundedRect(
            ToRect(layout.capsule),
            layout.cornerRadius,
            layout.cornerRadius);

        brush_->SetColor(D2D1::ColorF(0x000000));
        renderTarget_->FillRoundedRectangle(capsule, brush_.Get());

        // Subtle vertical specular rim: slightly crisper along the top edge
        // so the pure-black pill reads like polished Apple glass rather than
        // a flat cutout. Cached so steady-state frames allocate nothing.
        EnsureRimBrush(layout.capsule, hoverAmount, callMode, callMuted);
        if (cachedRimBrush_ != nullptr)
        {
            renderTarget_->DrawRoundedRectangle(capsule, cachedRimBrush_.Get(), 1.0f);
        }
        else
        {
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.07f + 0.15f * hoverAmount));
            renderTarget_->DrawRoundedRectangle(capsule, brush_.Get(), 1.0f);
        }
    }

    void IslandRenderer::DrawContent(
        const IslandLayout& layout,
        const core::IslandMediaState& media,
        core::IslandMode mode,
        const std::shared_ptr<const core::ArtworkImage>& artwork,
        const core::IslandAnimationParams& animation,
        const core::BatteryInfo& battery)
    {
        const bool osdActive =
            (mode == core::IslandMode::Idle ||
                mode == core::IslandMode::Compact) &&
            animation.idleOsdKind != core::IdleOsdKind::None &&
            animation.idleOsdAlpha > 0.001f;

        // Avoid pushing an offscreen Direct2D layer on settled frames: on a
        // GDI DC render target PushLayer allocates and composites a software
        // mask every frame. Normal settled content stays strictly inside the
        // capsule; we only push the clip/opacity layer during transitions,
        // vertical slide offsets, or full-bleed inline OSD bars.
        const bool needsCapsuleLayer =
            animation.contentOpacity < 0.999f ||
            animation.contentOffsetY != 0.0f ||
            osdActive;

        if (needsCapsuleLayer)
        {
            EnsureCapsuleGeometry(layout.capsule, layout.cornerRadius);
            if (cachedCapsuleGeometry_ == nullptr)
            {
                return;
            }

            const D2D1_LAYER_PARAMETERS layerParameters = D2D1::LayerParameters(
                D2D1::InfiniteRect(),
                cachedCapsuleGeometry_.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(),
                animation.contentOpacity,
                nullptr);
            renderTarget_->PushLayer(layerParameters, nullptr);
        }

        D2D1_MATRIX_3X2_F previousTransform{};
        const bool offsetApplied = animation.contentOffsetY != 0.0f;
        if (offsetApplied)
        {
            renderTarget_->GetTransform(&previousTransform);
            renderTarget_->SetTransform(
                D2D1::Matrix3x2F::Translation(0.0f, animation.contentOffsetY) *
                previousTransform);
        }

        // In compact mode the inline OSD crossfades over the artwork and
        // equalizer; fade them with one cheap layer instead of re-rendering
        // them at full opacity underneath. Once fully covered they are
        // skipped entirely so OSD frames stay light while music plays.
        const bool compactOsd = mode == core::IslandMode::Compact &&
            animation.idleOsdKind != core::IdleOsdKind::None;
        const float compactOpacity = compactOsd
            ? std::clamp(1.0f - animation.idleOsdAlpha, 0.0f, 1.0f)
            : 1.0f;
        const auto pushCompactFade = [this, compactOpacity]()
        {
            renderTarget_->PushLayer(
                D2D1::LayerParameters(
                    D2D1::InfiniteRect(),
                    nullptr,
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::Matrix3x2F::Identity(),
                    compactOpacity,
                    nullptr),
                nullptr);
        };

        // Subtle ambient color wash inside Expanded mode drawn directly via
        // FillRoundedRectangle (self-clipped to the capsule with zero extra
        // PushLayer). Calls get a living Apple Call Green glow (shifting soft
        // crimson when muted); music uses the cover-art accent color.
        if (mode == core::IslandMode::Expanded)
        {
            const D2D1_ROUNDED_RECT capsuleShape = D2D1::RoundedRect(
                ToRect(layout.capsule),
                layout.cornerRadius,
                layout.cornerRadius);

            if (animation.callMode)
            {
                // Dual-tone ambient wash: subtle Discord Blurple (or emerald)
                // behind the left orb + living iOS green voice energy glow
                // behind the right equalizer pill (shifting crimson on mute).
                const bool isDiscord = animation.callAppName == L"Discord";
                const D2D1_POINT_2F artCenter = Center(layout.artwork);
                const D2D1_COLOR_F orbGlowColor = isDiscord
                    ? D2D1::ColorF(0x5865F2)
                    : D2D1::ColorF(0x30D158);
                EnsureGlowBrush(
                    D2D1::Point2F(artCenter.x + 8.0f, artCenter.y + 4.0f),
                    138.0f,
                    78.0f,
                    orbGlowColor,
                    isDiscord ? 0.20f : 0.16f);
                if (cachedGlowBrush_ != nullptr)
                {
                    renderTarget_->FillRoundedRectangle(
                        capsuleShape,
                        cachedGlowBrush_.Get());
                }

                const D2D1_POINT_2F waveCenter = Center(layout.waveform);
                const D2D1_COLOR_F rightGlowColor = animation.callMuted
                    ? D2D1::ColorF(0xFF453A)
                    : D2D1::ColorF(0x30D158);
                const float rightAlpha = animation.callMuted
                    ? 0.14f
                    : (0.12f + 0.12f * std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f));
                EnsureSecondaryGlowBrush(
                    D2D1::Point2F(waveCenter.x - 4.0f, waveCenter.y + 4.0f),
                    126.0f,
                    76.0f,
                    rightGlowColor,
                    rightAlpha);
                if (cachedSecondaryGlowBrush_ != nullptr)
                {
                    renderTarget_->FillRoundedRectangle(
                        capsuleShape,
                        cachedSecondaryGlowBrush_.Get());
                }
            }
            else if (hasArtworkAccent_)
            {
                const D2D1_POINT_2F artCenter = Center(layout.artwork);
                EnsureGlowBrush(
                    D2D1::Point2F(artCenter.x + 16.0f, artCenter.y + 4.0f),
                    145.0f,
                    92.0f,
                    artworkAccent_,
                    0.22f);
                if (cachedGlowBrush_ != nullptr)
                {
                    renderTarget_->FillRoundedRectangle(
                        capsuleShape,
                        cachedGlowBrush_.Get());
                }
            }
        }

        if (layout.showArtwork && compactOpacity > 0.001f)
        {
            const bool fade = compactOpacity < 0.999f;
            if (fade)
            {
                pushCompactFade();
            }
            if (animation.callMode)
            {
                DrawCallAvatar(layout, mode, animation);
                if (mode == core::IslandMode::Compact)
                {
                    DrawCallCompactTimer(layout, animation);
                }
            }
            else
            {
                DrawArtwork(layout, mode, artwork, animation);
            }
            if (fade)
            {
                renderTarget_->PopLayer();
            }
        }

        if (mode == core::IslandMode::Idle)
        {
            DrawClock(layout, battery, animation);
        }
        else if (mode == core::IslandMode::IdlePanel && layout.showIdlePanel)
        {
            DrawIdlePanel(layout, battery, animation);
        }

        if (layout.showText)
        {
            if (mode == core::IslandMode::Expanded)
            {
                if (animation.callMode)
                {
                    DrawCallExpandedHeader(layout, media, animation);
                }
                else
                {
                    DrawTextLine(media.title, expandedTitleFormat_.Get(), layout.title, D2D1::ColorF(0xFFFFFF));
                    const std::wstring artistLine = media.album.empty()
                        ? media.artist
                        : media.artist + L" • " + media.album;
                    DrawTextLine(artistLine, expandedArtistFormat_.Get(), layout.artist, D2D1::ColorF(0xA1A1AA));
                }
            }
            else
            {
                DrawTextLine(media.title, compactTitleFormat_.Get(), layout.title, D2D1::ColorF(0xFFFFFF));
                DrawTextLine(media.artist, compactArtistFormat_.Get(), layout.artist, D2D1::ColorF(0xA1A1AA));
            }
        }

        if (layout.showWaveform && compactOpacity > 0.001f)
        {
            const bool fade = compactOpacity < 0.999f;
            if (fade)
            {
                pushCompactFade();
            }
            if (animation.callMode)
            {
                DrawCallSpectralWaveform(layout.waveform, mode, animation);
            }
            else
            {
                const D2D1_COLOR_F* waveformAccent = hasArtworkAccent_
                    ? &artworkAccent_
                    : nullptr;
                DrawWaveform(
                    layout.waveform,
                    media.isPlaying,
                    animation.waveformAnimated,
                    animation.waveformPhaseSeconds,
                    animation.waveformReal ? &animation.waveformLevels : nullptr,
                    waveformAccent);
            }
            if (fade)
            {
                renderTarget_->PopLayer();
            }
        }

        if (layout.showProgress)
        {
            DrawProgress(layout, media, animation.progressHovered);
        }

        if (layout.showControls)
        {
            if (mode == core::IslandMode::Expanded && animation.callMode)
            {
                // Subtle Apple glass hairline separating call info from controls.
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.075f));
                renderTarget_->DrawLine(
                    D2D1::Point2F(layout.capsule.left + 16.0f, 75.5f),
                    D2D1::Point2F(layout.capsule.right - 16.0f, 75.5f),
                    brush_.Get(),
                    1.0f);
            }

            DrawControls(
                layout,
                media.isPlaying,
                animation.playPauseIconOpacity,
                animation.playPauseIconScale,
                animation.callMode,
                animation.callMuted,
                animation.callDeafened,
                animation.hoveredControl);

            if (mode == core::IslandMode::Expanded &&
                !animation.callMode &&
                animation.hoveredControl != core::IslandControl::None)
            {
                DrawControlTooltip(
                    layout,
                    animation.hoveredControl,
                    animation.callMuted,
                    animation.callDeafened);
            }
        }

        if (osdActive)
        {
            DrawIdleOsd(layout, animation);
        }

        if (offsetApplied)
        {
            renderTarget_->SetTransform(previousTransform);
        }

        if (needsCapsuleLayer)
        {
            renderTarget_->PopLayer();
        }
    }

    void IslandRenderer::DrawSecondaryBubble(
        const IslandLayout& layout,
        const std::shared_ptr<const core::ArtworkImage>& artwork,
        const core::IslandAnimationParams& animation)
    {
        const RectF& bubble = layout.secondaryBubble;
        if (bubble.Width() < 8.0f || bubble.Height() < 8.0f)
        {
            return;
        }

        const float opacity = std::clamp(animation.secondaryBubbleOpacity, 0.0f, 1.0f);
        const D2D1_POINT_2F center = Center(bubble);
        const float outerRadius = std::min(bubble.Width(), bubble.Height()) * 0.5f;
        const bool hovered = animation.secondaryBubbleHovered;

        // Pure OLED black Apple satellite circle matching the main island.
        brush_->SetColor(D2D1::ColorF(0x000000, opacity));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(center, outerRadius, outerRadius),
            brush_.Get());

        if (animation.secondaryBubbleKind == core::SecondaryBubbleKind::Music)
        {
            // Rim subtly tinted by album art accent (brightens cleanly on hover).
            const D2D1_COLOR_F rimColor = hasArtworkAccent_
                ? D2D1::ColorF(
                    artworkAccent_.r,
                    artworkAccent_.g,
                    artworkAccent_.b,
                    (hovered ? 0.62f : 0.30f) * opacity)
                : D2D1::ColorF(0xFFFFFF, (hovered ? 0.36f : 0.16f) * opacity);
            brush_->SetColor(rimColor);
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, outerRadius - 0.5f, outerRadius - 0.5f),
                brush_.Get(),
                hovered ? 1.25f : 1.0f);

            const float inset = outerRadius >= 18.0f ? 4.5f : 3.5f;
            const RectF artRect{
                bubble.left + inset,
                bubble.top + inset,
                bubble.right - inset,
                bubble.bottom - inset
            };
            const float artRadius = std::max(2.0f, outerRadius - inset);

            if (artwork && artworkBitmap_ != nullptr)
            {
                if (cachedBubbleClipGeometry_ == nullptr ||
                    cachedBubbleClipRect_.left != artRect.left ||
                    cachedBubbleClipRect_.top != artRect.top ||
                    cachedBubbleClipRect_.right != artRect.right ||
                    cachedBubbleClipRect_.bottom != artRect.bottom)
                {
                    cachedBubbleClipGeometry_.Reset();
                    if (SUCCEEDED(d2dFactory_->CreateEllipseGeometry(
                            D2D1::Ellipse(center, artRadius, artRadius),
                            cachedBubbleClipGeometry_.ReleaseAndGetAddressOf())))
                    {
                        cachedBubbleClipRect_ = artRect;
                    }
                }

                if (cachedBubbleClipGeometry_ != nullptr)
                {
                    const D2D1_RECT_F dest = ToRect(artRect);
                    const D2D1_SIZE_F bitmapSize = artworkBitmap_->GetSize();
                    float srcLeft = 0.0f;
                    float srcTop = 0.0f;
                    float srcW = bitmapSize.width;
                    float srcH = bitmapSize.height;
                    if (srcW > srcH)
                    {
                        srcW = srcH;
                        srcLeft = (bitmapSize.width - srcW) * 0.5f;
                    }
                    else
                    {
                        srcH = srcW;
                        srcTop = (bitmapSize.height - srcH) * 0.5f;
                    }
                    const D2D1_RECT_F srcRect =
                        D2D1::RectF(srcLeft, srcTop, srcLeft + srcW, srcTop + srcH);

                    renderTarget_->PushLayer(
                        D2D1::LayerParameters(
                            dest,
                            cachedBubbleClipGeometry_.Get(),
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                            D2D1::Matrix3x2F::Identity(),
                            opacity,
                            nullptr),
                        nullptr);
                    renderTarget_->DrawBitmap(
                        artworkBitmap_.Get(),
                        &dest,
                        1.0f,
                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                        &srcRect);
                    renderTarget_->PopLayer();
                }
            }
            else
            {
                brush_->SetColor(D2D1::ColorF(0x1E1E26, opacity));
                renderTarget_->FillEllipse(
                    D2D1::Ellipse(center, artRadius, artRadius),
                    brush_.Get());
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.72f * opacity));
                renderTarget_->DrawText(
                    L"\u266A",
                    1,
                    compactGlyphFormat_.Get(),
                    ToRect(artRect),
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
            }

            if (hovered)
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.14f * opacity));
                renderTarget_->FillEllipse(
                    D2D1::Ellipse(center, artRadius, artRadius),
                    brush_.Get());
            }

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.14f * opacity));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, artRadius, artRadius),
                brush_.Get(),
                0.85f);
            return;
        }

        if (animation.secondaryBubbleKind == core::SecondaryBubbleKind::Call)
        {
            const bool mutedOrDeafened = animation.callMuted || animation.callDeafened;
            const float speaking = mutedOrDeafened
                ? 0.0f
                : std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f);
            const D2D1_COLOR_F accent = mutedOrDeafened
                ? D2D1::ColorF(0xFF453A)
                : D2D1::ColorF(0x30D158);

            // Outer specular rim glows gently with call status + speaking energy.
            brush_->SetColor(D2D1::ColorF(
                accent.r,
                accent.g,
                accent.b,
                (hovered ? 0.65f : (0.32f + 0.34f * speaking)) * opacity));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, outerRadius - 0.5f, outerRadius - 0.5f),
                brush_.Get(),
                hovered ? 1.3f : 1.0f);

            const float orbRadius = std::max(4.0f, outerRadius - (outerRadius >= 18.0f ? 4.5f : 3.8f));
            brush_->SetColor(D2D1::ColorF(
                accent.r,
                accent.g,
                accent.b,
                (hovered ? 0.34f : (0.22f + 0.14f * speaking)) * opacity));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(center, orbRadius, orbRadius),
                brush_.Get());

            const float iconScale = outerRadius >= 18.0f ? 0.92f : 0.74f;
            const D2D1_COLOR_F cutout = D2D1::ColorF(0x1C0E10, opacity);
            if (animation.callDeafened)
            {
                DrawCallDeafenGlyph(
                    center,
                    iconScale,
                    true,
                    D2D1::ColorF(0xFF6961, 0.98f * opacity),
                    D2D1::ColorF(0xFF453A, 0.98f * opacity),
                    cutout);
            }
            else if (animation.callMuted)
            {
                DrawCallMicGlyph(
                    center,
                    iconScale,
                    true,
                    D2D1::ColorF(0xFF6961, 0.98f * opacity),
                    D2D1::ColorF(0xFF453A, 0.98f * opacity),
                    cutout);
            }
            else
            {
                DrawCallHandsetGlyph(
                    D2D1::Point2F(center.x + 0.3f, center.y + 0.3f),
                    iconScale * 0.96f,
                    135.0f,
                    D2D1::ColorF(0x30D158, 0.98f * opacity));
            }
        }
    }

    void IslandRenderer::DrawCallHandsetGlyph(
        D2D1_POINT_2F center,
        float scale,
        float rotationDegrees,
        const D2D1_COLOR_F& color)
    {
        EnsureCallIconGeometries();
        if (callHandsetGeometry_ == nullptr)
        {
            return;
        }

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Rotation(rotationDegrees) *
            D2D1::Matrix3x2F::Translation(center.x, center.y) *
            previousTransform);

        brush_->SetColor(color);
        renderTarget_->FillGeometry(callHandsetGeometry_.Get(), brush_.Get());

        renderTarget_->SetTransform(previousTransform);
    }

    void IslandRenderer::DrawCallMicGlyph(
        D2D1_POINT_2F center,
        float scale,
        bool muted,
        const D2D1_COLOR_F& color,
        const D2D1_COLOR_F& slashColor,
        const D2D1_COLOR_F& cutoutColor)
    {
        EnsureCallIconGeometries();

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(center.x, center.y) *
            previousTransform);

        brush_->SetColor(color);
        // Apple SF Symbols `mic.fill`: bold filled rounded capsule head.
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(-2.85f, -7.4f, 2.85f, 1.3f),
                2.85f,
                2.85f),
            brush_.Get());

        // Exact Bezier U-cradle arc (zero PushAxisAlignedClip overhead).
        if (callMicCradleGeometry_ != nullptr)
        {
            renderTarget_->DrawGeometry(
                callMicCradleGeometry_.Get(),
                brush_.Get(),
                1.65f,
                roundCapStroke_.Get());
        }

        // Stem + pill base stand.
        renderTarget_->DrawLine(
            D2D1::Point2F(0.0f, 4.1f),
            D2D1::Point2F(0.0f, 6.7f),
            brush_.Get(),
            1.65f,
            roundCapStroke_.Get());
        renderTarget_->DrawLine(
            D2D1::Point2F(-3.1f, 6.9f),
            D2D1::Point2F(3.1f, 6.9f),
            brush_.Get(),
            1.65f,
            roundCapStroke_.Get());

        if (muted)
        {
            // SF Symbols `mic.slash.fill` negative-space cutout + crisp slash.
            brush_->SetColor(cutoutColor);
            renderTarget_->DrawLine(
                D2D1::Point2F(-6.7f, -5.5f),
                D2D1::Point2F(5.5f, 6.7f),
                brush_.Get(),
                3.1f,
                roundCapStroke_.Get());

            brush_->SetColor(slashColor);
            renderTarget_->DrawLine(
                D2D1::Point2F(-6.1f, -6.3f),
                D2D1::Point2F(6.3f, 6.1f),
                brush_.Get(),
                1.95f,
                roundCapStroke_.Get());
        }

        renderTarget_->SetTransform(previousTransform);
    }

    void IslandRenderer::DrawCallDeafenGlyph(
        D2D1_POINT_2F center,
        float scale,
        bool deafened,
        const D2D1_COLOR_F& color,
        const D2D1_COLOR_F& slashColor,
        const D2D1_COLOR_F& cutoutColor)
    {
        EnsureCallIconGeometries();

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(center.x, center.y) *
            previousTransform);

        brush_->SetColor(color);
        // Exact Bezier over-ear headband arch (zero PushAxisAlignedClip).
        if (callHeadbandGeometry_ != nullptr)
        {
            renderTarget_->DrawGeometry(
                callHeadbandGeometry_.Get(),
                brush_.Get(),
                1.75f,
                roundCapStroke_.Get());
        }

        // Apple AirPods-Max / SF Symbols `headphones` contoured ear cushions.
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(-7.3f, 0.0f, -3.7f, 6.1f),
                1.85f,
                1.85f),
            brush_.Get());
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(3.7f, 0.0f, 7.3f, 6.1f),
                1.85f,
                1.85f),
            brush_.Get());

        if (deafened)
        {
            // SF Symbols negative-space cutout + bold diagonal slash.
            brush_->SetColor(cutoutColor);
            renderTarget_->DrawLine(
                D2D1::Point2F(-6.9f, -5.5f),
                D2D1::Point2F(5.5f, 6.9f),
                brush_.Get(),
                3.1f,
                roundCapStroke_.Get());

            brush_->SetColor(slashColor);
            renderTarget_->DrawLine(
                D2D1::Point2F(-6.2f, -6.3f),
                D2D1::Point2F(6.3f, 6.2f),
                brush_.Get(),
                1.95f,
                roundCapStroke_.Get());
        }

        renderTarget_->SetTransform(previousTransform);
    }

    void IslandRenderer::DrawCallDiscordEmblem(
        D2D1_POINT_2F center,
        float scale,
        const D2D1_COLOR_F& bodyColor,
        const D2D1_COLOR_F& eyeColor)
    {
        EnsureCallIconGeometries();
        if (callDiscordGlyphGeometry_ == nullptr)
        {
            return;
        }

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(center.x, center.y) *
            previousTransform);

        brush_->SetColor(bodyColor);
        renderTarget_->FillGeometry(callDiscordGlyphGeometry_.Get(), brush_.Get());

        // Expressive rounded eyes inside the visor.
        brush_->SetColor(eyeColor);
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(-3.4f, 0.5f), 1.65f, 1.95f),
            brush_.Get());
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(3.4f, 0.5f), 1.65f, 1.95f),
            brush_.Get());

        renderTarget_->SetTransform(previousTransform);
    }

    void IslandRenderer::DrawCallAvatar(
        const IslandLayout& layout,
        core::IslandMode mode,
        const core::IslandAnimationParams& animation)
    {
        const D2D1_POINT_2F center = Center(layout.artwork);
        const float radius =
            std::min(layout.artwork.Width(), layout.artwork.Height()) * 0.5f;

        if (mode == core::IslandMode::Compact)
        {
            // Compact Apple Dynamic Island call badge: glowing translucent
            // green orb with crisp Apple active handset (or crimson slashed
            // mic / deafened headphones when muted/deafened).
            const D2D1_COLOR_F accent = (animation.callMuted || animation.callDeafened)
                ? D2D1::ColorF(0xFF453A)
                : D2D1::ColorF(0x30D158);
            const float speakingBoost = animation.callMuted
                ? 0.0f
                : std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f);

            if (speakingBoost > 0.08f)
            {
                brush_->SetColor(D2D1::ColorF(0x30D158, 0.18f + 0.30f * speakingBoost));
                renderTarget_->DrawEllipse(
                    D2D1::Ellipse(center, radius + 1.1f + 1.2f * speakingBoost, radius + 1.1f + 1.2f * speakingBoost),
                    brush_.Get(),
                    1.1f);
            }

            brush_->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.22f + 0.14f * speakingBoost));
            renderTarget_->FillEllipse(D2D1::Ellipse(center, radius, radius), brush_.Get());

            brush_->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, 0.42f + 0.34f * speakingBoost));
            renderTarget_->DrawEllipse(D2D1::Ellipse(center, radius, radius), brush_.Get(), 1.0f);

            const D2D1_COLOR_F badgeBg = D2D1::ColorF(0x1C0E10, 0.95f);
            if (animation.callDeafened)
            {
                DrawCallDeafenGlyph(
                    center,
                    0.74f,
                    true,
                    D2D1::ColorF(0xFF6961, 0.98f),
                    D2D1::ColorF(0xFF453A, 0.98f),
                    badgeBg);
            }
            else if (animation.callMuted)
            {
                DrawCallMicGlyph(
                    center,
                    0.76f,
                    true,
                    D2D1::ColorF(0xFF6961, 0.98f),
                    D2D1::ColorF(0xFF453A, 0.98f),
                    badgeBg);
            }
            else
            {
                DrawCallHandsetGlyph(
                    D2D1::Point2F(center.x + 0.3f, center.y + 0.3f),
                    0.68f,
                    135.0f,
                    D2D1::ColorF(0x30D158, 0.98f));
            }
            return;
        }

        // Expanded Apple Call Orb: dual concentric reactive speaking ripples +
        // glossy gradient disc + crisp Discord emblem (or handset) + live dot.
        const float speaking = animation.callMuted
            ? 0.0f
            : std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f);
        if (speaking > 0.05f)
        {
            const float innerRing = radius + 1.6f + 2.0f * speaking;
            brush_->SetColor(D2D1::ColorF(0x30D158, 0.26f + 0.56f * speaking));
            renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, innerRing, innerRing),
                brush_.Get(),
                1.7f);

            if (speaking > 0.25f)
            {
                const float outerRing = radius + 3.8f + 3.6f * speaking;
                brush_->SetColor(D2D1::ColorF(0x30D158, 0.16f * speaking));
                renderTarget_->DrawEllipse(
                    D2D1::Ellipse(center, outerRing, outerRing),
                    brush_.Get(),
                    1.1f);
            }
        }

        const int theme = animation.callAppName == L"Discord" ? 1 : 0;
        if (cachedCallAvatarBrush_ == nullptr ||
            cachedCallAvatarTheme_ != theme ||
            cachedCallAvatarRect_.left != layout.artwork.left ||
            cachedCallAvatarRect_.top != layout.artwork.top ||
            cachedCallAvatarRect_.right != layout.artwork.right ||
            cachedCallAvatarRect_.bottom != layout.artwork.bottom)
        {
            cachedCallAvatarBrush_.Reset();
            const D2D1_GRADIENT_STOP discordStops[3] = {
                { 0.0f, D2D1::ColorF(0x7B87FF) },
                { 0.52f, D2D1::ColorF(0x5865F2) },
                { 1.0f, D2D1::ColorF(0x3B43B0) }
            };
            const D2D1_GRADIENT_STOP genericStops[3] = {
                { 0.0f, D2D1::ColorF(0x3AE374) },
                { 0.55f, D2D1::ColorF(0x28BD5A) },
                { 1.0f, D2D1::ColorF(0x19833D) }
            };

            ComPtr<ID2D1GradientStopCollection> stopCollection;
            if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                    theme == 1 ? discordStops : genericStops,
                    3,
                    D2D1_GAMMA_2_2,
                    D2D1_EXTEND_MODE_CLAMP,
                    stopCollection.ReleaseAndGetAddressOf())))
            {
                D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
                props.startPoint = D2D1::Point2F(layout.artwork.left, layout.artwork.top);
                props.endPoint = D2D1::Point2F(layout.artwork.right, layout.artwork.bottom);
                if (SUCCEEDED(renderTarget_->CreateLinearGradientBrush(
                        props,
                        stopCollection.Get(),
                        cachedCallAvatarBrush_.ReleaseAndGetAddressOf())))
                {
                    cachedCallAvatarRect_ = layout.artwork;
                    cachedCallAvatarTheme_ = theme;
                }
            }
        }

        if (cachedCallAvatarBrush_ != nullptr)
        {
            renderTarget_->FillEllipse(
                D2D1::Ellipse(center, radius, radius),
                cachedCallAvatarBrush_.Get());
        }
        else
        {
            brush_->SetColor(theme == 1 ? D2D1::ColorF(0x5865F2) : D2D1::ColorF(0x30D158));
            renderTarget_->FillEllipse(D2D1::Ellipse(center, radius, radius), brush_.Get());
        }

        // Subtle iOS glass top specular sheen inside the orb.
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.16f));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(
                D2D1::Point2F(center.x, center.y - radius * 0.44f),
                radius * 0.62f,
                radius * 0.34f),
            brush_.Get());

        // Crisp inner glass bezel.
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.24f));
        renderTarget_->DrawEllipse(
            D2D1::Ellipse(center, radius - 0.5f, radius - 0.5f),
            brush_.Get(),
            1.0f);

        if (theme == 1)
        {
            // Signature stylized Discord visor emblem inside the Blurple orb.
            DrawCallDiscordEmblem(
                D2D1::Point2F(center.x, center.y + 0.5f),
                1.24f,
                D2D1::ColorF(0xFFFFFF, 0.97f),
                D2D1::ColorF(0x4E5AE6, 0.98f));
        }
        else
        {
            // Clean Apple active handset inside the emerald voice orb.
            DrawCallHandsetGlyph(
                D2D1::Point2F(center.x + 0.5f, center.y + 0.5f),
                1.18f,
                135.0f,
                D2D1::ColorF(0xFFFFFF, 0.98f));
        }

        // Live call status dot at bottom-right with dark OLED cutout ring.
        const D2D1_POINT_2F dotCenter = D2D1::Point2F(
            center.x + radius * 0.72f,
            center.y + radius * 0.72f);
        brush_->SetColor(D2D1::ColorF(0x000000));
        renderTarget_->FillEllipse(D2D1::Ellipse(dotCenter, 6.2f, 6.2f), brush_.Get());
        const D2D1_COLOR_F dotColor = (animation.callMuted || animation.callDeafened)
            ? D2D1::ColorF(0xFF453A, 0.98f)
            : D2D1::ColorF(0x30D158, 0.98f);
        brush_->SetColor(dotColor);
        renderTarget_->FillEllipse(D2D1::Ellipse(dotCenter, 4.2f, 4.2f), brush_.Get());
        // Tiny glossy inner highlight on the status dot.
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.45f));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(dotCenter.x - 1.0f, dotCenter.y - 1.0f), 1.1f, 1.1f),
            brush_.Get());
    }

    void IslandRenderer::DrawCallCompactTimer(
        const IslandLayout& layout,
        const core::IslandAnimationParams& animation)
    {
        const bool mutedOrDeafened = animation.callMuted || animation.callDeafened;
        const float centerY = (layout.elapsed.top + layout.elapsed.bottom) * 0.5f;

        // Subtle live indicator dot right before the compact timer.
        const float dotX = layout.elapsed.left + 3.0f;
        const float pulse = mutedOrDeafened
            ? 0.92f
            : (0.70f + 0.30f * std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f));
        brush_->SetColor(mutedOrDeafened
            ? D2D1::ColorF(0xFF453A, pulse)
            : D2D1::ColorF(0x30D158, pulse));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(dotX, centerY + 0.2f), 2.3f, 2.3f),
            brush_.Get());

        const std::wstring& label = !animation.callDuration.empty()
            ? animation.callDuration
            : (mutedOrDeafened ? L"Muted" : L"0:00");

        const D2D1_COLOR_F color = mutedOrDeafened
            ? D2D1::ColorF(0xFF6961, 0.96f)
            : D2D1::ColorF(0x30D158, 0.96f);

        const RectF timerRect{
            layout.elapsed.left + 9.5f,
            layout.elapsed.top,
            layout.elapsed.right,
            layout.elapsed.bottom
        };
        DrawTextLine(label, callTimerFormat_.Get(), timerRect, color);
    }

    void IslandRenderer::DrawCallExpandedHeader(
        const IslandLayout& layout,
        const core::IslandMediaState& media,
        const core::IslandAnimationParams& animation)
    {
        const bool mutedOrDeafened = animation.callMuted || animation.callDeafened;

        // --- 1) Eyebrow row: 3-bar Discord/Apple signal strength + status ---
        const float eyebrowLeft = layout.title.left;
        const float eyebrowBottom = layout.title.top - 2.0f;
        const D2D1_COLOR_F statusColor = mutedOrDeafened
            ? D2D1::ColorF(0xFF6961, 0.96f)
            : D2D1::ColorF(0x30D158, 0.96f);

        // 3 crisp ascending voice-connection signal bars.
        constexpr float barHeights[3] = { 3.5f, 5.8f, 8.2f };
        brush_->SetColor(statusColor);
        for (int i = 0; i < 3; ++i)
        {
            const float bx = eyebrowLeft + static_cast<float>(i) * 3.4f;
            const float bh = barHeights[i];
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(bx, eyebrowBottom - bh, bx + 2.1f, eyebrowBottom),
                    1.0f,
                    1.0f),
                brush_.Get());
        }

        const std::wstring eyebrowText = animation.callDeafened
            ? L"DEAFENED"
            : (animation.callMuted ? L"MIC MUTED" : L"VOICE CONNECTED");
        DrawTextLine(
            eyebrowText,
            callEyebrowFormat_.Get(),
            RectF{
                eyebrowLeft + 13.5f,
                eyebrowBottom - 10.5f,
                layout.title.right,
                eyebrowBottom + 1.5f
            },
            statusColor);

        // --- 2) Main Title (Server / Channel name) --------------------------
        DrawTextLine(
            media.title,
            expandedTitleFormat_.Get(),
            layout.title,
            D2D1::ColorF(0xFFFFFF, 0.98f));

        // --- 3) Subtitle: Channel/App name • Live Green Tabular Timer -------
        if (callSubtitleFormat_ == nullptr)
        {
            return;
        }

        const std::wstring prefix = !animation.callSubtitle.empty()
            ? animation.callSubtitle
            : (animation.callAppName.empty() ? L"Voice Call" : animation.callAppName);
        const std::wstring separator = L"  •  ";
        const std::wstring& duration = animation.callDuration;

        const auto measure = [this](const std::wstring& text) -> float
        {
            if (text.empty())
            {
                return 0.0f;
            }
            ComPtr<IDWriteTextLayout> textLayout;
            if (FAILED(writeFactory_->CreateTextLayout(
                    text.c_str(),
                    static_cast<UINT32>(text.size()),
                    callSubtitleFormat_.Get(),
                    220.0f,
                    30.0f,
                    textLayout.ReleaseAndGetAddressOf())))
            {
                return 0.0f;
            }
            DWRITE_TEXT_METRICS metrics{};
            return SUCCEEDED(textLayout->GetMetrics(&metrics))
                ? metrics.widthIncludingTrailingWhitespace
                : 0.0f;
        };

        if (cachedCallPrefix_ != prefix)
        {
            cachedCallPrefix_ = prefix;
            cachedCallPrefixWidth_ = measure(prefix);
        }
        if (cachedCallSeparatorWidth_ < 0.0f)
        {
            cachedCallSeparatorWidth_ = measure(separator);
        }

        float cursorX = layout.artist.left;
        const float top = layout.artist.top;
        const float bottom = layout.artist.bottom;
        const float right = layout.artist.right;

        // Reserve room for the live timer so long channel names never push it
        // out of sight.
        const float maxPrefixWidth = std::max(28.0f, (right - cursorX) - 52.0f);
        const float drawnPrefixWidth = std::min(cachedCallPrefixWidth_, maxPrefixWidth);
        DrawTextLine(
            prefix,
            callSubtitleFormat_.Get(),
            RectF{ cursorX, top, std::min(right, cursorX + drawnPrefixWidth + 2.0f), bottom },
            D2D1::ColorF(0xA1A1AA, 0.92f));
        cursorX += drawnPrefixWidth;

        if (!duration.empty() && cursorX < right - 12.0f)
        {
            DrawTextLine(
                separator,
                callSubtitleFormat_.Get(),
                RectF{ cursorX, top, std::min(right, cursorX + cachedCallSeparatorWidth_ + 2.0f), bottom },
                D2D1::ColorF(0x71717A, 0.85f));
            cursorX += cachedCallSeparatorWidth_;

            const D2D1_COLOR_F timerColor = mutedOrDeafened
                ? D2D1::ColorF(0xFF6961, 0.92f)
                : D2D1::ColorF(0x30D158, 0.96f);
            DrawTextLine(
                duration,
                callSubtitleFormat_.Get(),
                RectF{ cursorX, top, right, bottom },
                timerColor);
        }
    }

    void IslandRenderer::DrawCallSpectralWaveform(
        const RectF& bounds,
        core::IslandMode mode,
        const core::IslandAnimationParams& animation)
    {
        const bool expanded = mode == core::IslandMode::Expanded;
        const bool muted = animation.callMuted || animation.callDeafened;
        const float speaking = muted
            ? 0.0f
            : std::clamp(animation.callSpeakingLevel, 0.0f, 1.0f);

        RectF inner = bounds;
        if (expanded)
        {
            // Recessed Apple dark-glass visualizer pill framing the 7-bar
            // spectral voice meter on the right side of the call header.
            const float pillRadius = bounds.Height() * 0.5f;
            const D2D1_ROUNDED_RECT pillShape =
                D2D1::RoundedRect(ToRect(bounds), pillRadius, pillRadius);
            brush_->SetColor(muted
                ? D2D1::ColorF(0xFF453A, 0.08f)
                : D2D1::ColorF(0xFFFFFF, 0.065f + 0.035f * speaking));
            renderTarget_->FillRoundedRectangle(pillShape, brush_.Get());

            brush_->SetColor(muted
                ? D2D1::ColorF(0xFF453A, 0.22f)
                : D2D1::ColorF(0x30D158, 0.16f + 0.26f * speaking));
            renderTarget_->DrawRoundedRectangle(pillShape, brush_.Get(), 1.0f);

            inner = RectF{
                bounds.left + 12.0f,
                bounds.top + 6.0f,
                bounds.right - 12.0f,
                bounds.bottom - 6.0f
            };
        }

        // Apple Dynamic Island multi-tone spectral voice palette (green ->
        // emerald -> Apple cyan -> mint -> green) across 6 (compact) or 7
        // (expanded) tight pill bars.
        constexpr int kMaxBars = 7;
        const int barCount = expanded ? 7 : 6;
        constexpr UINT32 kSpectralColors[kMaxBars] = {
            0x30D158,
            0x34D399,
            0x5AC8FA,
            0x64D2FF,
            0x34D399,
            0x32D74B,
            0x30D158
        };
        constexpr float kRestHeights[kMaxBars] = {
            0.22f, 0.34f, 0.44f, 0.52f, 0.40f, 0.30f, 0.22f
        };

        // Symmetrically map the 5 real FFT bands onto 6 or 7 visual bars with
        // center emphasis (classic Apple Dynamic Island call waveform).
        std::array<float, kMaxBars> barValues{};
        if (!muted && animation.waveformReal)
        {
            const auto& b = animation.waveformLevels;
            if (expanded)
            {
                barValues = {
                    b[0] * 0.68f,
                    b[1] * 0.92f,
                    b[2],
                    std::max(b[2], b[3]) * 1.06f,
                    b[3],
                    b[4] * 0.92f,
                    b[1] * 0.62f
                };
            }
            else
            {
                barValues = {
                    b[0] * 0.72f,
                    b[1],
                    std::max(b[2], b[1] * 0.85f),
                    b[3] * 1.04f,
                    b[4] * 0.94f,
                    b[2] * 0.66f,
                    0.0f
                };
            }
        }
        else
        {
            for (int i = 0; i < barCount; ++i)
            {
                barValues[i] = muted ? 0.14f : kRestHeights[i] * 0.45f;
            }
        }

        const float barWidth = expanded ? 4.0f : 3.2f;
        const float gap = expanded ? 4.2f : 3.2f;
        const float totalWidth =
            static_cast<float>(barCount) * barWidth +
            static_cast<float>(barCount - 1) * gap;
        const float startX = inner.left + (inner.Width() - totalWidth) * 0.5f;
        const float centerY = (inner.top + inner.bottom) * 0.5f;
        const float maxHeight = std::max(4.0f, inner.Height());

        for (int index = 0; index < barCount; ++index)
        {
            const float level = std::clamp(barValues[index], 0.12f, 1.0f);
            const float barHeight = std::max(barWidth, maxHeight * level);
            const float left = startX + static_cast<float>(index) * (barWidth + gap);
            const D2D1_RECT_F bar = D2D1::RectF(
                left,
                centerY - barHeight * 0.5f,
                left + barWidth,
                centerY + barHeight * 0.5f);

            if (muted)
            {
                brush_->SetColor(D2D1::ColorF(0x71717A, 0.55f));
            }
            else
            {
                const float alpha = 0.78f + 0.22f * level;
                brush_->SetColor(D2D1::ColorF(kSpectralColors[index], alpha));
            }

            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(bar, barWidth * 0.5f, barWidth * 0.5f),
                brush_.Get());
        }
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
        const float centerY = top + height * 0.5f;

        // Apple-style Dynamic Island idle layout:
        //  - Left wing: concentric dark-glass Apple Watch mini-clock anchored
        //    at the exact center of the pill's left rounded cap + crisp HH:MM.
        //  - Center: clean OLED black negative space (like iPhone's sensor
        //    cutout) when battery is present.
        //  - Right wing: iOS 18 pill battery with bold percentage inside and
        //    a subtle pulsing green bolt alongside when charging.
        constexpr float iconRadius = 10.5f;
        constexpr float iconDiameter = iconRadius * 2.0f;
        constexpr float iconGap = 6.5f;

        const auto measureSegment = [this](const wchar_t* text, UINT32 length) -> float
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
        const float hoursWidth = measureSegment(hours, 2);
        const float colonWidth = measureSegment(L":", 1);
        const float minutesWidth = measureSegment(minutes, 2);
        const float totalWidth = hoursWidth + colonWidth + minutesWidth;

        float iconCenterX = left + height * 0.5f;
        float textStartX = iconCenterX + iconRadius + iconGap;
        if (!battery.present && totalWidth > 0.0f)
        {
            const float clusterWidth = iconDiameter + iconGap + totalWidth;
            const float clusterLeft = left + (width - clusterWidth) * 0.5f;
            iconCenterX = clusterLeft + iconRadius;
            textStartX = clusterLeft + iconDiameter + iconGap;
        }

        DrawClockGlyph(
            D2D1::Point2F(iconCenterX, centerY),
            iconRadius,
            localTime,
            phase,
            opacity);

        if (totalWidth > 0.0f)
        {
            float segmentX = textStartX;

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * opacity));
            renderTarget_->DrawText(
                hours,
                2,
                clockFormat_.Get(),
                D2D1::RectF(segmentX, top, segmentX + hoursWidth, top + height),
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
            segmentX += hoursWidth;

            // Gentle, refined colon breath rather than a harsh blink.
            const float blink =
                0.45f + 0.55f * (0.5f + 0.5f * std::cos(phase * 6.283185307f));
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * blink * opacity));
            renderTarget_->DrawText(
                L":",
                1,
                clockFormat_.Get(),
                D2D1::RectF(segmentX, top, segmentX + colonWidth, top + height),
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
            segmentX += colonWidth;

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * opacity));
            renderTarget_->DrawText(
                minutes,
                2,
                clockFormat_.Get(),
                D2D1::RectF(segmentX, top, segmentX + minutesWidth, top + height),
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        else
        {
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * opacity));
            renderTarget_->DrawText(
                buffer,
                5,
                clockFormat_.Get(),
                D2D1::RectF(textStartX, top, textStartX + 46.0f, top + height),
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        }

        if (!battery.present)
        {
            return;
        }

        // --- iOS-style pill battery with bold percentage inside --------------
        wchar_t percentBuffer[8]{};
        if (battery.percent >= 0)
        {
            ::swprintf_s(percentBuffer, L"%d", battery.percent);
        }
        else
        {
            ::wcscpy_s(percentBuffer, L"--");
        }
        const UINT32 percentLength =
            static_cast<UINT32>(std::wcslen(percentBuffer));

        constexpr float bodyWidth = 34.0f;
        constexpr float bodyHeight = 17.0f;
        constexpr float bodyRadius = 5.5f;
        constexpr float nubWidth = 2.0f;
        constexpr float nubHeight = 6.0f;
        constexpr float nubGap = 1.5f;

        const float nubRight = left + width - 11.5f;
        const float bodyRight = nubRight - nubWidth - nubGap;
        const float bodyLeft = bodyRight - bodyWidth;
        const float bodyTop = centerY - bodyHeight * 0.5f;
        const float bodyBottom = bodyTop + bodyHeight;
        const D2D1_RECT_F bodyRect =
            D2D1::RectF(bodyLeft, bodyTop, bodyRight, bodyBottom);
        const D2D1_ROUNDED_RECT bodyShape =
            D2D1::RoundedRect(bodyRect, bodyRadius, bodyRadius);

        const bool lowBattery = battery.percent >= 0 && battery.percent <= 20;
        const float fillFraction = battery.percent > 0
            ? std::clamp(static_cast<float>(battery.percent) / 100.0f, 0.0f, 1.0f)
            : 0.0f;
        const float fillRight = bodyLeft + bodyWidth * fillFraction;

        // Translucent dark-glass battery shell (borderless like iOS 18).
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.22f * opacity));
        renderTarget_->FillRoundedRectangle(bodyShape, brush_.Get());

        // Right terminal nub; lights up when full, subtly muted otherwise.
        const bool fullBattery = battery.percent >= 100;
        if (fullBattery && battery.charging)
        {
            brush_->SetColor(D2D1::ColorF(0x65D98B, 0.90f * opacity));
        }
        else
        {
            brush_->SetColor(D2D1::ColorF(
                0xFFFFFF,
                (fullBattery ? 0.88f : 0.34f) * opacity));
        }
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(
                    bodyRight + nubGap,
                    centerY - nubHeight * 0.5f,
                    nubRight,
                    centerY + nubHeight * 0.5f),
                1.0f,
                1.0f),
            brush_.Get());

        // Proportional fill clipped to the rounded battery pill.
        if (fillFraction > 0.0f)
        {
            ComPtr<ID2D1RoundedRectangleGeometry> batteryClip;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                    bodyShape,
                    batteryClip.ReleaseAndGetAddressOf())))
            {
                renderTarget_->PushLayer(
                    D2D1::LayerParameters(bodyRect, batteryClip.Get()),
                    nullptr);

                D2D1_COLOR_F fillColor = D2D1::ColorF(0xFFFFFF, 0.94f * opacity);
                if (battery.charging)
                {
                    const float pulse = 0.88f + 0.10f * std::sin(phase * 3.2f);
                    fillColor = D2D1::ColorF(0x65D98B, pulse * opacity);
                }
                else if (lowBattery)
                {
                    const float pulse =
                        0.72f + 0.24f * (0.5f + 0.5f * std::sin(phase * 4.5f));
                    fillColor = D2D1::ColorF(0xFF453A, pulse * opacity);
                }

                brush_->SetColor(fillColor);
                renderTarget_->FillRectangle(
                    D2D1::RectF(bodyLeft, bodyTop, fillRight, bodyBottom),
                    brush_.Get());

                if (battery.charging && fillRight - bodyLeft > 4.0f)
                {
                    // Soft shimmer band gliding across the green charge bar.
                    const float sweep = phase * 0.55f - std::floor(phase * 0.55f);
                    constexpr float bandWidth = 14.0f;
                    const float bandLeft = bodyLeft - bandWidth +
                        sweep * ((fillRight - bodyLeft) + bandWidth * 2.0f);
                    const float bandRight = bandLeft + bandWidth;

                    const D2D1_GRADIENT_STOP stops[3] = {
                        { 0.0f, D2D1::ColorF(0xFFFFFF, 0.0f) },
                        { 0.5f, D2D1::ColorF(0xFFFFFF, 0.30f * opacity) },
                        { 1.0f, D2D1::ColorF(0xFFFFFF, 0.0f) }
                    };
                    ComPtr<ID2D1GradientStopCollection> stopCollection;
                    if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                            stops,
                            3,
                            D2D1_GAMMA_2_2,
                            D2D1_EXTEND_MODE_CLAMP,
                            stopCollection.ReleaseAndGetAddressOf())))
                    {
                        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
                        props.startPoint = D2D1::Point2F(bandLeft, bodyTop);
                        props.endPoint = D2D1::Point2F(bandRight, bodyTop);
                        ComPtr<ID2D1LinearGradientBrush> shimmerBrush;
                        if (SUCCEEDED(renderTarget_->CreateLinearGradientBrush(
                                props,
                                stopCollection.Get(),
                                shimmerBrush.ReleaseAndGetAddressOf())))
                        {
                            renderTarget_->PushAxisAlignedClip(
                                D2D1::RectF(bodyLeft, bodyTop, fillRight, bodyBottom),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                            renderTarget_->FillRectangle(
                                D2D1::RectF(bandLeft, bodyTop, bandRight, bodyBottom),
                                shimmerBrush.Get());
                            renderTarget_->PopAxisAlignedClip();
                        }
                    }
                }

                renderTarget_->PopLayer();
            }
        }

        // Bold percentage centered inside the battery pill with automatic
        // light/dark contrast inversion across the fill edge (white on red
        // for low battery, matching iOS).
        const D2D1_RECT_F textRect = D2D1::RectF(
            bodyLeft, bodyTop - 0.5f, bodyRight, bodyBottom - 0.5f);
        if (lowBattery)
        {
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.96f * opacity));
            renderTarget_->DrawText(
                percentBuffer,
                percentLength,
                batteryPercentFormat_.Get(),
                textRect,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        else
        {
            if (fillRight < bodyRight - 0.5f)
            {
                renderTarget_->PushAxisAlignedClip(
                    D2D1::RectF(fillRight, bodyTop, bodyRight, bodyBottom),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * opacity));
                renderTarget_->DrawText(
                    percentBuffer,
                    percentLength,
                    batteryPercentFormat_.Get(),
                    textRect,
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
                renderTarget_->PopAxisAlignedClip();
            }

            if (fillRight > bodyLeft + 0.5f)
            {
                renderTarget_->PushAxisAlignedClip(
                    D2D1::RectF(bodyLeft, bodyTop, fillRight, bodyBottom),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.95f * opacity));
                renderTarget_->DrawText(
                    percentBuffer,
                    percentLength,
                    batteryPercentFormat_.Get(),
                    textRect,
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
                renderTarget_->PopAxisAlignedClip();
            }
        }

        // Crisp pulsing green lightning bolt beside the battery while charging.
        if (battery.charging)
        {
            const float boltCenterX = bodyLeft - 8.5f;
            const float boltPulse =
                0.76f + 0.24f * (0.5f + 0.5f * std::sin(phase * 3.6f));
            const float boltScale = 0.94f + 0.08f * std::sin(phase * 3.6f);
            const D2D1_POINT_2F boltPoints[] = {
                { boltCenterX + 1.5f, centerY - 5.2f },
                { boltCenterX - 3.0f, centerY + 0.5f },
                { boltCenterX - 0.3f, centerY + 0.5f },
                { boltCenterX - 1.5f, centerY + 5.2f },
                { boltCenterX + 3.0f, centerY - 0.5f },
                { boltCenterX + 0.3f, centerY - 0.5f },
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
                            boltCenterX + (boltPoints[0].x - boltCenterX) * boltScale,
                            centerY + (boltPoints[0].y - centerY) * boltScale),
                        D2D1_FIGURE_BEGIN_FILLED);
                    for (int i = 1; i < 6; ++i)
                    {
                        sink->AddLine(D2D1::Point2F(
                            boltCenterX + (boltPoints[i].x - boltCenterX) * boltScale,
                            centerY + (boltPoints[i].y - centerY) * boltScale));
                    }

                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close()))
                    {
                        brush_->SetColor(D2D1::ColorF(0x65D98B, boltPulse * opacity));
                        renderTarget_->FillGeometry(boltGeometry.Get(), brush_.Get());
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
        // Apple Watch mini-complication dial: dark tinted circular disc,
        // hairline bezel, 4 cardinal ticks, rounded-cap white hour/minute
        // hands, and a sweeping iOS-Clock orange second hand + pin.
        brush_->SetColor(D2D1::ColorF(0x16161B, 0.96f * opacity));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(center, radius, radius),
            brush_.Get());

        const float ringAlpha =
            0.13f + 0.05f * (0.5f + 0.5f * std::sin(phaseSeconds * 1.4f));
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, ringAlpha * opacity));
        renderTarget_->DrawEllipse(
            D2D1::Ellipse(center, radius, radius),
            brush_.Get(),
            0.9f);

        constexpr float kPiLocal = 3.14159265358979323846f;
        constexpr float kTau = kPiLocal * 2.0f;

        // Four subtle cardinal markers (12, 3, 6, 9).
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.34f * opacity));
        const float tickInner = radius - 2.3f;
        const float tickOuter = radius - 0.9f;
        for (int index = 0; index < 4; ++index)
        {
            const float angle = static_cast<float>(index) * (kPiLocal * 0.5f);
            const float cosA = std::cos(angle);
            const float sinA = std::sin(angle);
            renderTarget_->DrawLine(
                D2D1::Point2F(center.x + cosA * tickInner, center.y + sinA * tickInner),
                D2D1::Point2F(center.x + cosA * tickOuter, center.y + sinA * tickOuter),
                brush_.Get(),
                0.95f,
                roundCapStroke_.Get());
        }

        const float seconds =
            static_cast<float>(time.wSecond) +
            static_cast<float>(time.wMilliseconds) / 1000.0f;
        const float minutePosition =
            static_cast<float>(time.wMinute) + seconds / 60.0f;
        const float hourPosition =
            static_cast<float>(time.wHour % 12) + minutePosition / 60.0f;

        const float secondAngle = (seconds / 60.0f) * kTau - kPiLocal * 0.5f;
        const float minuteAngle = (minutePosition / 60.0f) * kTau - kPiLocal * 0.5f;
        const float hourAngle = (hourPosition / 12.0f) * kTau - kPiLocal * 0.5f;

        const float hourLength = radius * 0.44f;
        const float minuteLength = radius * 0.68f;
        const float secondLength = radius * 0.72f;
        const float secondTail = radius * 0.16f;

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f * opacity));
        renderTarget_->DrawLine(
            center,
            D2D1::Point2F(
                center.x + std::cos(hourAngle) * hourLength,
                center.y + std::sin(hourAngle) * hourLength),
            brush_.Get(),
            1.65f,
            roundCapStroke_.Get());
        renderTarget_->DrawLine(
            center,
            D2D1::Point2F(
                center.x + std::cos(minuteAngle) * minuteLength,
                center.y + std::sin(minuteAngle) * minuteLength),
            brush_.Get(),
            1.25f,
            roundCapStroke_.Get());

        // Sweeping iOS Clock orange second hand + center jewel.
        brush_->SetColor(D2D1::ColorF(0xFF9F0A, 0.92f * opacity));
        renderTarget_->DrawLine(
            D2D1::Point2F(
                center.x - std::cos(secondAngle) * secondTail,
                center.y - std::sin(secondAngle) * secondTail),
            D2D1::Point2F(
                center.x + std::cos(secondAngle) * secondLength,
                center.y + std::sin(secondAngle) * secondLength),
            brush_.Get(),
            0.75f,
            roundCapStroke_.Get());
        renderTarget_->FillEllipse(
            D2D1::Ellipse(center, 1.15f, 1.15f),
            brush_.Get());
        brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.95f * opacity));
        renderTarget_->FillEllipse(
            D2D1::Ellipse(center, 0.45f, 0.45f),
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

        const float capsuleLeft = layout.capsule.left;
        const float capsuleRight = layout.capsule.right;
        const float capsuleWidth = layout.capsule.Width();
        const float left = capsuleLeft + 13.0f;
        const float right = capsuleRight - 13.0f;
        const float top = layout.capsule.top;
        const float height = layout.capsule.Height();

        const bool muted = animation.idleOsdKind == core::IdleOsdKind::Muted;
        const bool brightness = animation.idleOsdKind == core::IdleOsdKind::Brightness;
        const bool charging = animation.idleOsdKind == core::IdleOsdKind::Charging;
        const bool onBattery = animation.idleOsdKind == core::IdleOsdKind::OnBattery;

        const auto easeOutCubic = [](float value) noexcept
        {
            const float t = std::clamp(value, 0.0f, 1.0f);
            const float inverse = 1.0f - t;
            return 1.0f - inverse * inverse * inverse;
        };

        const float elapsed = std::max(0.0f, animation.idleOsdElapsedSeconds);
        const float baseFraction = std::clamp(animation.idleOsdValue, 0.0f, 1.0f);
        // Plug-in surges the green charging fill left-to-right up to the
        // battery percentage; volume, muted, brightness, and on-battery map
        // directly to their live level.
        const float fillFraction = charging
            ? baseFraction * easeOutCubic(elapsed / 0.42f)
            : baseFraction;
        const float fillRight = capsuleLeft + capsuleWidth * fillFraction;

        // Full-pill edge-to-edge fill (DrawContent's rounded capsule clip
        // shapes both ends cleanly).
        if (fillRight > capsuleLeft + 0.5f)
        {
            const bool lowBattery =
                onBattery &&
                animation.idleOsdPercent >= 0 &&
                animation.idleOsdPercent <= 20;
            D2D1_COLOR_F fillColor = D2D1::ColorF(0xFFFFFF, 0.94f * alpha);
            if (muted)
            {
                fillColor = D2D1::ColorF(0xFFFFFF, 0.18f * alpha);
            }
            else if (charging)
            {
                fillColor = D2D1::ColorF(0x65D98B, 0.94f * alpha);
            }
            else if (lowBattery)
            {
                fillColor = D2D1::ColorF(0xF87171, 0.94f * alpha);
            }

            brush_->SetColor(fillColor);
            renderTarget_->FillRectangle(
                D2D1::RectF(capsuleLeft, top, fillRight, top + height),
                brush_.Get());

            if (charging && elapsed > 0.22f && fillRight - capsuleLeft > 8.0f)
            {
                // Soft energy shimmer gliding across the green charging fill.
                const float sweep =
                    std::fmod((elapsed - 0.22f) / 0.85f, 1.0f);
                constexpr float bandWidth = 44.0f;
                const float bandLeft = capsuleLeft - bandWidth +
                    sweep * ((fillRight - capsuleLeft) + bandWidth * 2.0f);
                const float bandRight = bandLeft + bandWidth;

                const D2D1_GRADIENT_STOP stops[3] = {
                    { 0.0f, D2D1::ColorF(0xFFFFFF, 0.0f) },
                    { 0.5f, D2D1::ColorF(0xFFFFFF, 0.30f * alpha) },
                    { 1.0f, D2D1::ColorF(0xFFFFFF, 0.0f) }
                };
                ComPtr<ID2D1GradientStopCollection> stopCollection;
                if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
                        stops,
                        3,
                        D2D1_GAMMA_2_2,
                        D2D1_EXTEND_MODE_CLAMP,
                        stopCollection.ReleaseAndGetAddressOf())))
                {
                    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
                    props.startPoint = D2D1::Point2F(bandLeft, top);
                    props.endPoint = D2D1::Point2F(bandRight, top);
                    ComPtr<ID2D1LinearGradientBrush> shimmerBrush;
                    if (SUCCEEDED(renderTarget_->CreateLinearGradientBrush(
                            props,
                            stopCollection.Get(),
                            shimmerBrush.ReleaseAndGetAddressOf())))
                    {
                        renderTarget_->PushAxisAlignedClip(
                            D2D1::RectF(capsuleLeft, top, fillRight, top + height),
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                        renderTarget_->FillRectangle(
                            D2D1::RectF(bandLeft, top, bandRight, top + height),
                            shimmerBrush.Get());
                        renderTarget_->PopAxisAlignedClip();
                    }
                }
            }
            else if (onBattery && elapsed < 0.46f)
            {
                // Plug-out drains the charging green overlay right-to-left,
                // revealing the neutral white (or low-battery red) battery
                // level underneath so the unplug motion is unmistakable at
                // every charge level (including 100%).
                const float remaining = 1.0f - easeOutCubic(elapsed / 0.46f);
                const float greenRight =
                    capsuleLeft + (fillRight - capsuleLeft) * remaining;
                if (greenRight > capsuleLeft + 0.5f)
                {
                    brush_->SetColor(D2D1::ColorF(0x65D98B, 0.94f * alpha));
                    renderTarget_->FillRectangle(
                        D2D1::RectF(capsuleLeft, top, greenRight, top + height),
                        brush_.Get());
                }
            }
        }

        wchar_t glyph = 0xE767; // Volume speaker.
        if (muted)
        {
            glyph = 0xE74F; // Speaker with slash.
        }
        else if (brightness)
        {
            glyph = 0xE706; // Sun.
        }
        else if (charging)
        {
            glyph = 0xE945; // Lightning bolt.
        }
        else if (onBattery)
        {
            glyph = 0xE83F; // Battery.
        }

        const wchar_t glyphText[2]{ glyph, L'\0' };

        wchar_t percentText[8]{};
        if (animation.idleOsdPercent < 0)
        {
            ::wcscpy_s(percentText, L"--%");
        }
        else
        {
            ::swprintf_s(
                percentText,
                L"%d%%",
                std::clamp(animation.idleOsdPercent, 0, 100));
        }

        constexpr float percentWidth = 38.0f;
        const UINT32 percentLength =
            static_cast<UINT32>(std::wcslen(percentText));
        const D2D1_RECT_F glyphRect =
            D2D1::RectF(left, top, left + 22.0f, top + height);
        const D2D1_RECT_F percentRect =
            D2D1::RectF(right - percentWidth, top, right, top + height);
        const D2D1_RECT_F labelRect = D2D1::RectF(
            left + 26.0f,
            top,
            right - percentWidth - 9.0f,
            top + height);

        const wchar_t* centerLabel = nullptr;
        if (charging)
        {
            centerLabel = L"Charging";
        }
        else if (onBattery)
        {
            centerLabel = L"On battery";
        }
        const UINT32 labelLength = centerLabel != nullptr
            ? static_cast<UINT32>(std::wcslen(centerLabel))
            : 0;

        if (muted)
        {
            brush_->SetColor(D2D1::ColorF(0xF87171, 0.95f * alpha));
            renderTarget_->DrawText(
                glyphText,
                1,
                toggleIconFormat_.Get(),
                glyphRect,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.72f * alpha));
            renderTarget_->DrawText(
                percentText,
                percentLength,
                clockFormat_.Get(),
                percentRect,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
            return;
        }

        const auto drawForeground =
            [&](const D2D1_COLOR_F& glyphColor, const D2D1_COLOR_F& textColor)
        {
            brush_->SetColor(glyphColor);
            renderTarget_->DrawText(
                glyphText,
                1,
                toggleIconFormat_.Get(),
                glyphRect,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);

            brush_->SetColor(textColor);
            if (centerLabel != nullptr)
            {
                renderTarget_->DrawText(
                    centerLabel,
                    labelLength,
                    clockFormat_.Get(),
                    labelRect,
                    brush_.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_NONE);
            }

            renderTarget_->DrawText(
                percentText,
                percentLength,
                clockFormat_.Get(),
                percentRect,
                brush_.Get(),
                D2D1_DRAW_TEXT_OPTIONS_NONE);
        };

        // Dual-pass clipped inversion: light ink over the unfilled black side,
        // dark ink over the bright filled side, so icon, label, and percentage
        // stay sharp even as the fill edge sweeps right across them.
        if (fillRight < capsuleRight - 0.5f)
        {
            renderTarget_->PushAxisAlignedClip(
                D2D1::RectF(fillRight, top, capsuleRight, top + height),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const D2D1_COLOR_F unfilledGlyph = charging
                ? D2D1::ColorF(0x65D98B, 0.98f * alpha)
                : D2D1::ColorF(0xFFFFFF, 0.95f * alpha);
            drawForeground(unfilledGlyph, D2D1::ColorF(0xFFFFFF, 0.92f * alpha));
            renderTarget_->PopAxisAlignedClip();
        }

        if (fillRight > capsuleLeft + 0.5f)
        {
            renderTarget_->PushAxisAlignedClip(
                D2D1::RectF(capsuleLeft, top, fillRight, top + height),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            drawForeground(
                D2D1::ColorF(0x0B0B0E, 0.95f * alpha),
                D2D1::ColorF(0x0B0B0E, 0.92f * alpha));
            renderTarget_->PopAxisAlignedClip();
        }
    }

    void IslandRenderer::EnsureCalendarCache(const SYSTEMTIME& now)
    {
        const int year = static_cast<int>(now.wYear);
        const int month = static_cast<int>(now.wMonth);
        const int day = static_cast<int>(now.wDay);

        if (calendarCache_.year == year &&
            calendarCache_.month == month &&
            calendarCache_.day == day)
        {
            return;
        }

        calendarCache_.year = year;
        calendarCache_.month = month;
        calendarCache_.day = day;
        calendarCache_.firstDay = FirstDayOfWeekSundayBased();
        calendarCache_.leadDays =
            (DayOfWeekFor(year, month, 1) - calendarCache_.firstDay + 7) % 7;
        calendarCache_.daysInMonth = DaysInMonth(year, month);
        calendarCache_.monthName = MonthName(month);
        calendarCache_.yearText = std::to_wstring(year);
        calendarCache_.dateLine =
            AbbreviatedDayName(static_cast<int>(now.wDayOfWeek)) + L", " +
            AbbreviatedMonthName(month) + L" " + std::to_wstring(day);

        for (int column = 0; column < 7; ++column)
        {
            const int dayOfWeek = (calendarCache_.firstDay + column) % 7;
            std::wstring name = AbbreviatedDayName(dayOfWeek);
            if (!name.empty())
            {
                wchar_t initial = name[0];
                if (initial >= L'a' && initial <= L'z')
                {
                    initial = static_cast<wchar_t>(initial - L'a' + L'A');
                }
                calendarCache_.weekdayLabels[column] = std::wstring(1, initial);
            }
            else
            {
                calendarCache_.weekdayLabels[column].clear();
            }
        }
    }

    void IslandRenderer::DrawIdlePanel(
        const IslandLayout& layout,
        const core::BatteryInfo& battery,
        const core::IslandAnimationParams& animation)
    {
        SYSTEMTIME now{};
        ::GetLocalTime(&now);
        EnsureCalendarCache(now);

        const int today = calendarCache_.day;

        // --- Calendar widget card (left, concentric with capsule) ------------
        const RectF& calendar = layout.idlePanelCalendar;
        const D2D1_ROUNDED_RECT calendarCard =
            D2D1::RoundedRect(ToRect(calendar), 14.0f, 14.0f);
        brush_->SetColor(D2D1::ColorF(0x101014));
        renderTarget_->FillRoundedRectangle(calendarCard, brush_.Get());
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.07f));
        renderTarget_->DrawRoundedRectangle(calendarCard, brush_.Get(), 1.0f);

        const float calLeft = calendar.left + 10.0f;
        const float calRight = calendar.right - 10.0f;
        const float calTop = calendar.top + 9.0f;
        const float calWidth = calRight - calLeft;
        const float cellWidth = calWidth / 7.0f;

        // Month (left, crisp white) + Year (right, muted) — iOS Calendar style.
        DrawTextLine(
            calendarCache_.monthName,
            panelTitleFormat_.Get(),
            RectF{ calLeft, calTop, calRight - 34.0f, calTop + 17.0f },
            D2D1::ColorF(0xFFFFFF, 0.96f));
        DrawTextLine(
            calendarCache_.yearText,
            timeTrailingFormat_.Get(),
            RectF{ calRight - 36.0f, calTop + 2.0f, calRight, calTop + 17.0f },
            D2D1::ColorF(0x71717A, 0.92f));

        // Single-letter uppercase weekday row.
        const float weekdayTop = calTop + 21.0f;
        for (int column = 0; column < 7; ++column)
        {
            const int dayOfWeek = (calendarCache_.firstDay + column) % 7;
            const bool isWeekend = dayOfWeek == 0 || dayOfWeek == 6;
            DrawTextLine(
                calendarCache_.weekdayLabels[column],
                tooltipFormat_.Get(),
                RectF{
                    calLeft + static_cast<float>(column) * cellWidth,
                    weekdayTop,
                    calLeft + static_cast<float>(column + 1) * cellWidth,
                    weekdayTop + 12.0f },
                isWeekend
                    ? D2D1::ColorF(0x71717A, 0.72f)
                    : D2D1::ColorF(0xA1A1AA, 0.85f));
        }

        const float gridTop = weekdayTop + 15.0f;
        const float gridBottom = calendar.bottom - 8.0f;
        const float cellHeight = (gridBottom - gridTop) / 6.0f;
        const float todayRadius = std::min(cellWidth, cellHeight) * 0.43f;

        for (int day = 1; day <= calendarCache_.daysInMonth; ++day)
        {
            const int cell = calendarCache_.leadDays + day - 1;
            const int column = cell % 7;
            const int row = cell / 7;
            const int dayOfWeek = (calendarCache_.firstDay + column) % 7;
            const bool isWeekend = dayOfWeek == 0 || dayOfWeek == 6;
            const RectF cellRect{
                calLeft + static_cast<float>(column) * cellWidth,
                gridTop + static_cast<float>(row) * cellHeight,
                calLeft + static_cast<float>(column + 1) * cellWidth,
                gridTop + static_cast<float>(row + 1) * cellHeight
            };

            wchar_t dayText[4]{};
            ::swprintf_s(dayText, L"%d", day);

            const bool isToday = day == today;
            if (isToday)
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.96f));
                renderTarget_->FillEllipse(
                    D2D1::Ellipse(Center(cellRect), todayRadius, todayRadius),
                    brush_.Get());
            }

            DrawTextLine(
                dayText,
                isToday ? batteryPercentFormat_.Get() : tooltipFormat_.Get(),
                cellRect,
                isToday
                    ? D2D1::ColorF(0x0B0B0E)
                    : (isWeekend
                        ? D2D1::ColorF(0xA1A1AA, 0.68f)
                        : D2D1::ColorF(0xE4E4E7, 0.92f)));
        }

        // --- Right Control Center column (clock, battery, sliders, toggles) --
        constexpr float columnX = 188.0f;
        constexpr float columnWidth = 138.0f;
        constexpr float columnRight = columnX + columnWidth;

        wchar_t timeText[8]{};
        ::swprintf_s(
            timeText,
            L"%02u:%02u",
            static_cast<unsigned int>(now.wHour),
            static_cast<unsigned int>(now.wMinute));
        DrawTextLine(
            timeText,
            panelClockFormat_.Get(),
            RectF{ columnX, 11.0f, columnX + 82.0f, 38.0f },
            D2D1::ColorF(0xFFFFFF, 0.97f));

        // Mini iOS 18 pill battery aligned cleanly to the top-right header.
        if (battery.present)
        {
            wchar_t pctText[8]{};
            if (battery.percent >= 0)
            {
                ::swprintf_s(pctText, L"%d", battery.percent);
            }
            else
            {
                ::wcscpy_s(pctText, L"--");
            }
            const UINT32 pctLen = static_cast<UINT32>(std::wcslen(pctText));

            constexpr float batW = 30.0f;
            constexpr float batH = 15.0f;
            constexpr float batR = 4.5f;
            constexpr float nubW = 2.0f;
            constexpr float nubH = 5.0f;
            constexpr float nubGap = 1.5f;

            const float nubRight = columnRight;
            const float batRight = nubRight - nubW - nubGap;
            const float batLeft = batRight - batW;
            const float batCenterY = 25.0f;
            const float batTop = batCenterY - batH * 0.5f;
            const float batBottom = batTop + batH;
            const D2D1_RECT_F batRect =
                D2D1::RectF(batLeft, batTop, batRight, batBottom);
            const D2D1_ROUNDED_RECT batShape =
                D2D1::RoundedRect(batRect, batR, batR);

            const bool lowBat = battery.percent >= 0 && battery.percent <= 20;
            const float batFrac = battery.percent > 0
                ? std::clamp(static_cast<float>(battery.percent) / 100.0f, 0.0f, 1.0f)
                : 0.0f;
            const float batFillRight = batLeft + batW * batFrac;

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.22f));
            renderTarget_->FillRoundedRectangle(batShape, brush_.Get());

            const bool fullBat = battery.percent >= 100;
            brush_->SetColor(fullBat && battery.charging
                ? D2D1::ColorF(0x65D98B, 0.90f)
                : D2D1::ColorF(0xFFFFFF, fullBat ? 0.88f : 0.34f));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(
                        batRight + nubGap,
                        batCenterY - nubH * 0.5f,
                        nubRight,
                        batCenterY + nubH * 0.5f),
                    1.0f,
                    1.0f),
                brush_.Get());

            if (batFrac > 0.0f)
            {
                ComPtr<ID2D1RoundedRectangleGeometry> batClip;
                if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                        batShape, batClip.ReleaseAndGetAddressOf())))
                {
                    renderTarget_->PushLayer(
                        D2D1::LayerParameters(batRect, batClip.Get()),
                        nullptr);
                    brush_->SetColor(battery.charging
                        ? D2D1::ColorF(0x65D98B, 0.94f)
                        : (lowBat
                            ? D2D1::ColorF(0xFF453A, 0.94f)
                            : D2D1::ColorF(0xFFFFFF, 0.94f)));
                    renderTarget_->FillRectangle(
                        D2D1::RectF(batLeft, batTop, batFillRight, batBottom),
                        brush_.Get());
                    renderTarget_->PopLayer();
                }
            }

            const D2D1_RECT_F pctRect =
                D2D1::RectF(batLeft, batTop - 0.5f, batRight, batBottom - 0.5f);
            if (lowBat)
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.96f));
                renderTarget_->DrawText(
                    pctText, pctLen, batteryPercentFormat_.Get(), pctRect,
                    brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
            else
            {
                if (batFillRight < batRight - 0.5f)
                {
                    renderTarget_->PushAxisAlignedClip(
                        D2D1::RectF(batFillRight, batTop, batRight, batBottom),
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f));
                    renderTarget_->DrawText(
                        pctText, pctLen, batteryPercentFormat_.Get(), pctRect,
                        brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                    renderTarget_->PopAxisAlignedClip();
                }
                if (batFillRight > batLeft + 0.5f)
                {
                    renderTarget_->PushAxisAlignedClip(
                        D2D1::RectF(batLeft, batTop, batFillRight, batBottom),
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.95f));
                    renderTarget_->DrawText(
                        pctText, pctLen, batteryPercentFormat_.Get(), pctRect,
                        brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                    renderTarget_->PopAxisAlignedClip();
                }
            }
        }

        // Subtitle row: compact date (left) + charging/runtime status (right).
        DrawTextLine(
            calendarCache_.dateLine,
            timeFormat_.Get(),
            RectF{ columnX, 40.0f, columnX + 82.0f, 54.0f },
            D2D1::ColorF(0xA1A1AA, 0.92f));

        if (battery.present)
        {
            if (battery.charging)
            {
                DrawTextLine(
                    L"Charging",
                    timeTrailingFormat_.Get(),
                    RectF{ columnX + 76.0f, 40.0f, columnRight, 54.0f },
                    D2D1::ColorF(0x65D98B, 0.95f));
            }
            else if (battery.estimatedMinutes >= 0)
            {
                const int hours = battery.estimatedMinutes / 60;
                const int minutes = battery.estimatedMinutes % 60;
                wchar_t estimate[24]{};
                ::swprintf_s(estimate, L"%dh %02dm", hours, minutes);
                DrawTextLine(
                    estimate,
                    timeTrailingFormat_.Get(),
                    RectF{ columnX + 80.0f, 40.0f, columnRight, 54.0f },
                    D2D1::ColorF(0xA1A1AA, 0.85f));
            }
        }

        // --- Apple Control Center full-pill sliders --------------------------
        const auto drawPillSlider = [this](
            const RectF& pillRect,
            wchar_t glyph,
            float fraction,
            int percentValue,
            bool available,
            bool muted,
            bool hovered)
        {
            const D2D1_RECT_F rect = ToRect(pillRect);
            const float radius = pillRect.Height() * 0.5f;
            const D2D1_ROUNDED_RECT shape =
                D2D1::RoundedRect(rect, radius, radius);

            brush_->SetColor(!available
                ? D2D1::ColorF(0x131318)
                : (hovered ? D2D1::ColorF(0x23232B) : D2D1::ColorF(0x1B1B21)));
            renderTarget_->FillRoundedRectangle(shape, brush_.Get());

            const float clamped = available
                ? std::clamp(fraction, 0.0f, 1.0f)
                : 0.0f;
            const float fillRight = rect.left + pillRect.Width() * clamped;

            if (available && fillRight > rect.left + 0.5f)
            {
                ComPtr<ID2D1RoundedRectangleGeometry> sliderClip;
                if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(
                        shape, sliderClip.ReleaseAndGetAddressOf())))
                {
                    renderTarget_->PushLayer(
                        D2D1::LayerParameters(rect, sliderClip.Get()),
                        nullptr);
                    brush_->SetColor(muted
                        ? D2D1::ColorF(0xFFFFFF, 0.16f)
                        : D2D1::ColorF(0xFFFFFF, 0.94f));
                    renderTarget_->FillRectangle(
                        D2D1::RectF(rect.left, rect.top, fillRight, rect.bottom),
                        brush_.Get());
                    renderTarget_->PopLayer();
                }
            }

            if (hovered && available)
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.22f));
                renderTarget_->DrawRoundedRectangle(shape, brush_.Get(), 1.0f);
            }
            else
            {
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.06f));
                renderTarget_->DrawRoundedRectangle(shape, brush_.Get(), 1.0f);
            }

            const wchar_t glyphText[2]{ glyph, L'\0' };
            const D2D1_RECT_F iconRect =
                D2D1::RectF(rect.left + 4.0f, rect.top, rect.left + 28.0f, rect.bottom);

            wchar_t pctText[8]{};
            if (available && percentValue >= 0)
            {
                ::swprintf_s(pctText, L"%d%%", std::clamp(percentValue, 0, 100));
            }
            const UINT32 pctLen = static_cast<UINT32>(std::wcslen(pctText));
            const D2D1_RECT_F pctRect =
                D2D1::RectF(rect.right - 34.0f, rect.top, rect.right - 8.0f, rect.bottom);

            if (!available || muted)
            {
                brush_->SetColor(!available
                    ? D2D1::ColorF(0xA1A1AA, 0.28f)
                    : D2D1::ColorF(0xFF453A, 0.95f));
                renderTarget_->DrawText(
                    glyphText, 1, panelIconFormat_.Get(), iconRect,
                    brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);

                if (pctLen > 0)
                {
                    brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.65f));
                    renderTarget_->DrawText(
                        pctText, pctLen, tooltipFormat_.Get(), pctRect,
                        brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                }
                return;
            }

            // Dual-pass clip inversion so the icon and percentage read clearly
            // over both the dark glass track and the crisp white fill.
            if (fillRight < rect.right - 0.5f)
            {
                renderTarget_->PushAxisAlignedClip(
                    D2D1::RectF(fillRight, rect.top, rect.right, rect.bottom),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.92f));
                renderTarget_->DrawText(
                    glyphText, 1, panelIconFormat_.Get(), iconRect,
                    brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                if (pctLen > 0)
                {
                    brush_->SetColor(D2D1::ColorF(0xA1A1AA, 0.90f));
                    renderTarget_->DrawText(
                        pctText, pctLen, tooltipFormat_.Get(), pctRect,
                        brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                }
                renderTarget_->PopAxisAlignedClip();
            }

            if (fillRight > rect.left + 0.5f)
            {
                renderTarget_->PushAxisAlignedClip(
                    D2D1::RectF(rect.left, rect.top, fillRight, rect.bottom),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.94f));
                renderTarget_->DrawText(
                    glyphText, 1, panelIconFormat_.Get(), iconRect,
                    brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                if (pctLen > 0)
                {
                    brush_->SetColor(D2D1::ColorF(0x0B0B0E, 0.85f));
                    renderTarget_->DrawText(
                        pctText, pctLen, tooltipFormat_.Get(), pctRect,
                        brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                }
                renderTarget_->PopAxisAlignedClip();
            }
        };

        const float volumeFraction = animation.volumeAvailable
            ? std::clamp(animation.volume, 0.0f, 1.0f)
            : 0.0f;
        const int volumePercent = animation.volumeAvailable
            ? static_cast<int>(std::lround(volumeFraction * 100.0f))
            : -1;
        const float brightnessFraction = animation.brightnessAvailable &&
                animation.brightness >= 0
            ? static_cast<float>(animation.brightness) / 100.0f
            : 0.0f;

        drawPillSlider(
            layout.volumeSlider,
            animation.volumeMuted ? L'\xE74F' : L'\xE767',
            volumeFraction,
            volumePercent,
            animation.volumeAvailable,
            animation.volumeMuted,
            animation.idlePanelHoveredSlider == 0);

        drawPillSlider(
            layout.brightnessSlider,
            L'\xE706',
            brightnessFraction,
            animation.brightness,
            animation.brightnessAvailable,
            false,
            animation.idlePanelHoveredSlider == 1);

        // --- Quick toggles (2 × 2 Apple Control Center capsule tiles) --------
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
        // Signature Apple Control Center accents: Blue (Wi-Fi/Bluetooth),
        // Orange (Airplane), Indigo (Dark theme).
        const UINT32 activeColors[] = {
            0x0A84FF,
            0x0A84FF,
            0xFF9F0A,
            0x5E5CE6
        };

        for (int index = 0; index < 4; ++index)
        {
            const RectF& chip = layout.quickToggles[index];
            const D2D1_RECT_F chipRect = ToRect(chip);
            const float chipRadius = chip.Height() * 0.5f;
            const D2D1_ROUNDED_RECT chipShape =
                D2D1::RoundedRect(chipRect, chipRadius, chipRadius);
            const bool hovered =
                animation.idlePanelHoveredToggle == index && available[index];

            D2D1_COLOR_F background;
            D2D1_COLOR_F iconColor;
            if (!available[index])
            {
                background = D2D1::ColorF(0x111116);
                iconColor = D2D1::ColorF(0xA1A1AA, 0.26f);
            }
            else if (switchedOn[index])
            {
                background = D2D1::ColorF(activeColors[index], hovered ? 1.0f : 0.92f);
                iconColor = D2D1::ColorF(0xFFFFFF, 0.98f);
            }
            else
            {
                background = hovered
                    ? D2D1::ColorF(0x25252E)
                    : D2D1::ColorF(0x1B1B21);
                iconColor = D2D1::ColorF(0xE4E4E7, 0.90f);
            }

            brush_->SetColor(background);
            renderTarget_->FillRoundedRectangle(chipShape, brush_.Get());

            brush_->SetColor(D2D1::ColorF(
                0xFFFFFF,
                hovered ? 0.26f : (switchedOn[index] && available[index] ? 0.14f : 0.06f)));
            renderTarget_->DrawRoundedRectangle(chipShape, brush_.Get(), 1.0f);

            DrawToggleIcon(
                index,
                D2D1::Point2F(
                    (chip.left + chip.right) * 0.5f,
                    (chip.top + chip.bottom) * 0.5f),
                7.5f,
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
        // U+E702, Moon U+E708, Airplane U+E709.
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
            panelIconFormat_.Get(),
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
        const std::array<float, 5>* levels,
        const D2D1_COLOR_F* activeColor)
    {
        constexpr float heights[] = { 0.35f, 0.72f, 0.50f, 0.92f, 0.62f };
        constexpr int barCount = static_cast<int>(std::size(heights));

        // Keep the bars grouped neatly in the center instead of spreading
        // them across the full width, which looks sparse on wide areas.
        // Tight spacing: bars sit almost touching, like a compact equalizer.
        const float barWidth = std::clamp(bounds.Width() * 0.095f, 3.0f, 4.5f);
        const float gap = barWidth * 0.48f;
        const float totalWidth =
            static_cast<float>(barCount) * barWidth +
            static_cast<float>(barCount - 1) * gap;
        const float startX = bounds.left + (bounds.Width() - totalWidth) * 0.5f;
        const float centerY = (bounds.top + bounds.bottom) * 0.5f;

        if (isPlaying)
        {
            const D2D1_COLOR_F tint = activeColor != nullptr
                ? D2D1::ColorF(activeColor->r, activeColor->g, activeColor->b, 0.94f)
                : D2D1::ColorF(0x65D98B, 0.92f);
            brush_->SetColor(tint);
        }
        else
        {
            brush_->SetColor(D2D1::ColorF(0x71717A, 0.85f));
        }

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
        const core::IslandMediaState& media,
        bool hovered)
    {
        const float centerY =
            (layout.progressTrack.top + layout.progressTrack.bottom) * 0.5f;
        const float trackHeight = hovered ? 6.5f : layout.progressTrack.Height();
        const float radius = trackHeight * 0.5f;
        const D2D1_RECT_F track = D2D1::RectF(
            layout.progressTrack.left,
            centerY - radius,
            layout.progressTrack.right,
            centerY + radius);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, hovered ? 0.22f : 0.16f));
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(track, radius, radius),
            brush_.Get());

        const float progress = std::clamp(media.progress, 0.0f, 1.0f);
        const float fillRight = track.left + (track.right - track.left) * progress;
        if (progress > 0.0f)
        {
            D2D1_RECT_F fill = track;
            fill.right = std::max(fillRight, track.left + radius * 2.0f);
            fill.right = std::min(fill.right, track.right);

            brush_->SetColor(D2D1::ColorF(0xFFFFFF, hovered ? 0.96f : 0.88f));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(fill, radius, radius),
                brush_.Get());
        }

        if (hovered)
        {
            const float thumbX = std::clamp(fillRight, track.left + 4.5f, track.right - 4.5f);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.98f));
            renderTarget_->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(thumbX, centerY), 5.0f, 5.0f),
                brush_.Get());
        }

        const D2D1_COLOR_F timeColor = hovered
            ? D2D1::ColorF(0xE4E4E7, 0.95f)
            : D2D1::ColorF(0xA1A1AA, 0.90f);
        DrawTextLine(media.elapsed, timeFormat_.Get(), layout.elapsed, timeColor);
        DrawTextLine(media.duration, timeTrailingFormat_.Get(), layout.duration, timeColor);
    }

    void IslandRenderer::DrawControls(
        const IslandLayout& layout,
        bool isPlaying,
        float iconOpacity,
        float iconScale,
        bool callMode,
        bool callMuted,
        bool callDeafened,
        core::IslandControl hoveredControl)
    {
        if (callMode)
        {
            // Apple Dynamic Island CallKit action pills: three symmetrical
            // full-capsule controls (Mute, Deafen, End) with translucent
            // dark glass when off, crisp white active pill with SF-Symbols
            // cutout slash when toggled on, and signature iOS crimson for End.
            const auto drawCallPill = [this](
                const RectF& rect,
                const D2D1_COLOR_F& bgColor,
                const D2D1_COLOR_F& borderColor)
            {
                const float radius = rect.Height() * 0.5f;
                const D2D1_ROUNDED_RECT shape =
                    D2D1::RoundedRect(ToRect(rect), radius, radius);
                brush_->SetColor(bgColor);
                renderTarget_->FillRoundedRectangle(shape, brush_.Get());
                brush_->SetColor(borderColor);
                renderTarget_->DrawRoundedRectangle(shape, brush_.Get(), 1.0f);
            };

            // 1) Mute / Muted pill
            {
                const RectF& pill = layout.previousButton;
                const bool hovered = hoveredControl == core::IslandControl::Microphone;
                const D2D1_COLOR_F bg = callMuted
                    ? D2D1::ColorF(0xFFFFFF, hovered ? 1.0f : 0.95f)
                    : D2D1::ColorF(0xFFFFFF, hovered ? 0.21f : 0.12f);
                const D2D1_COLOR_F border = callMuted
                    ? D2D1::ColorF(0xFFFFFF, 0.36f)
                    : D2D1::ColorF(0xFFFFFF, hovered ? 0.24f : 0.11f);
                drawCallPill(pill, bg, border);

                const D2D1_COLOR_F fg = callMuted
                    ? D2D1::ColorF(0x0B0B0E, 0.96f)
                    : D2D1::ColorF(0xFFFFFF, 0.95f);
                const D2D1_COLOR_F cutout = callMuted
                    ? D2D1::ColorF(0xFFFFFF, 1.0f)
                    : D2D1::ColorF(0x1E1E24, 1.0f);
                const float centerY = (pill.top + pill.bottom) * 0.5f;
                DrawCallMicGlyph(
                    D2D1::Point2F(pill.left + 27.0f, centerY),
                    1.02f,
                    callMuted,
                    fg,
                    D2D1::ColorF(0xFF3B30, 0.98f),
                    cutout);
                DrawTextLine(
                    callMuted ? L"Muted" : L"Mute",
                    callButtonLabelFormat_.Get(),
                    RectF{ pill.left + 42.0f, pill.top, pill.right - 8.0f, pill.bottom },
                    fg);
            }

            // 2) Deafen / Deafened pill
            {
                const RectF& pill = layout.playPauseButton;
                const bool hovered = hoveredControl == core::IslandControl::Deafen;
                const D2D1_COLOR_F bg = callDeafened
                    ? D2D1::ColorF(0xFFFFFF, hovered ? 1.0f : 0.95f)
                    : D2D1::ColorF(0xFFFFFF, hovered ? 0.21f : 0.12f);
                const D2D1_COLOR_F border = callDeafened
                    ? D2D1::ColorF(0xFFFFFF, 0.36f)
                    : D2D1::ColorF(0xFFFFFF, hovered ? 0.24f : 0.11f);
                drawCallPill(pill, bg, border);

                const D2D1_COLOR_F fg = callDeafened
                    ? D2D1::ColorF(0x0B0B0E, 0.96f)
                    : D2D1::ColorF(0xFFFFFF, 0.95f);
                const D2D1_COLOR_F cutout = callDeafened
                    ? D2D1::ColorF(0xFFFFFF, 1.0f)
                    : D2D1::ColorF(0x1E1E24, 1.0f);
                const float centerY = (pill.top + pill.bottom) * 0.5f;
                DrawCallDeafenGlyph(
                    D2D1::Point2F(pill.left + 22.0f, centerY),
                    1.0f,
                    callDeafened,
                    fg,
                    D2D1::ColorF(0xFF3B30, 0.98f),
                    cutout);
                DrawTextLine(
                    callDeafened ? L"Deafened" : L"Deafen",
                    callButtonLabelFormat_.Get(),
                    RectF{ pill.left + 36.0f, pill.top, pill.right - 6.0f, pill.bottom },
                    fg);
            }

            // 3) End Call pill (signature Apple iOS crimson #FF3B30)
            {
                const RectF& pill = layout.nextButton;
                const bool hovered = hoveredControl == core::IslandControl::Hangup;
                const D2D1_COLOR_F bg = hovered
                    ? D2D1::ColorF(0xFF453A, 1.0f)
                    : D2D1::ColorF(0xFF3B30, 0.96f);
                const D2D1_COLOR_F border =
                    D2D1::ColorF(0xFFFFFF, hovered ? 0.28f : 0.16f);
                drawCallPill(pill, bg, border);

                const float centerY = (pill.top + pill.bottom) * 0.5f;
                DrawCallHandsetGlyph(
                    D2D1::Point2F(pill.left + 35.0f, centerY + 0.5f),
                    1.02f,
                    0.0f,
                    D2D1::ColorF(0xFFFFFF, 0.99f));
                DrawTextLine(
                    L"End",
                    callButtonLabelFormat_.Get(),
                    RectF{ pill.left + 52.0f, pill.top, pill.right - 8.0f, pill.bottom },
                    D2D1::ColorF(0xFFFFFF, 0.99f));
            }

            return;
        }

        const D2D1_POINT_2F prevCenter = Center(layout.previousButton);
        const float skipRadius =
            std::min(layout.previousButton.Width(), layout.previousButton.Height()) * 0.48f;
        const bool prevHovered = hoveredControl == core::IslandControl::Previous;
        if (prevHovered)
        {
            const D2D1_ELLIPSE prevCircle = D2D1::Ellipse(prevCenter, skipRadius, skipRadius);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.12f));
            renderTarget_->FillEllipse(prevCircle, brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.14f));
            renderTarget_->DrawEllipse(prevCircle, brush_.Get(), 1.0f);
        }

        const D2D1_POINT_2F nextCenter = Center(layout.nextButton);
        const bool nextHovered = hoveredControl == core::IslandControl::Next;
        if (nextHovered)
        {
            const D2D1_ELLIPSE nextCircle = D2D1::Ellipse(nextCenter, skipRadius, skipRadius);
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.12f));
            renderTarget_->FillEllipse(nextCircle, brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xFFFFFF, 0.14f));
            renderTarget_->DrawEllipse(nextCircle, brush_.Get(), 1.0f);
        }

        // Primary Apple Music circular Play/Pause button: crisp white disc
        // with bold dark glyph inside.
        const D2D1_POINT_2F playCenter = Center(layout.playPauseButton);
        const bool playHovered = hoveredControl == core::IslandControl::PlayPause;
        const float playRadius =
            std::min(layout.playPauseButton.Width(), layout.playPauseButton.Height()) *
            (playHovered ? 0.50f : 0.48f);
        const D2D1_ELLIPSE playCircle = D2D1::Ellipse(playCenter, playRadius, playRadius);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, playHovered ? 1.0f : 0.94f));
        renderTarget_->FillEllipse(playCircle, brush_.Get());

        D2D1_MATRIX_3X2_F previousTransform{};
        renderTarget_->GetTransform(&previousTransform);
        renderTarget_->SetTransform(
            D2D1::Matrix3x2F::Translation(-playCenter.x, -playCenter.y) *
            D2D1::Matrix3x2F::Scale(iconScale, iconScale) *
            D2D1::Matrix3x2F::Translation(playCenter.x, playCenter.y) *
            previousTransform);

        brush_->SetColor(D2D1::ColorF(0x0B0B0E, iconOpacity));
        DrawPlayPauseIcon(playCenter, isPlaying);

        renderTarget_->SetTransform(previousTransform);

        brush_->SetColor(D2D1::ColorF(0xFFFFFF, prevHovered ? 0.98f : 0.86f));
        DrawSkipIcon(prevCenter, false);
        brush_->SetColor(D2D1::ColorF(0xFFFFFF, nextHovered ? 0.98f : 0.86f));
        DrawSkipIcon(nextCenter, true);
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
                center.x - 6.0f,
                center.y - 7.5f,
                center.x - 1.8f,
                center.y + 7.5f);
            const D2D1_RECT_F rightBar = D2D1::RectF(
                center.x + 1.8f,
                center.y - 7.5f,
                center.x + 6.0f,
                center.y + 7.5f);

            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(leftBar, 1.8f, 1.8f),
                brush_.Get());
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rightBar, 1.8f, 1.8f),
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

        // Slightly shifted right so the triangle sits optically centered in
        // the circular Play button.
        sink->BeginFigure(
            D2D1::Point2F(center.x - 4.5f, center.y - 7.5f),
            D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(center.x - 4.5f, center.y + 7.5f));
        sink->AddLine(D2D1::Point2F(center.x + 8.0f, center.y));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);

        if (SUCCEEDED(sink->Close()))
        {
            renderTarget_->FillGeometry(geometry.Get(), brush_.Get());
        }
    }

    void IslandRenderer::DrawSkipIcon(D2D1_POINT_2F center, bool forward)
    {
        // Authentic Apple Music double-triangle skip glyph (backward.fill /
        // forward.fill).
        const float direction = forward ? 1.0f : -1.0f;

        const auto drawTriangle = [this, center, direction](float backOffset, float tipOffset)
        {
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
                D2D1::Point2F(center.x + backOffset * direction, center.y - 6.2f),
                D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(center.x + backOffset * direction, center.y + 6.2f));
            sink->AddLine(D2D1::Point2F(center.x + tipOffset * direction, center.y));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);

            if (SUCCEEDED(sink->Close()))
            {
                renderTarget_->FillGeometry(geometry.Get(), brush_.Get());
            }
        };

        drawTriangle(-9.0f, 0.4f);
        drawTriangle(-0.6f, 8.8f);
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
