#include "window/WindowManager.h"

#include <windows.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

#include "core/AppConfig.h"
#include "utils/Logger.h"
#include "window/AnimationPump.h"

namespace
{
    constexpr UINT kTrayIconId = 1;
    constexpr UINT kTrayCallbackMessage = WM_APP + 1;
    constexpr UINT kMediaUpdatedMessage = WM_APP + 2;
    constexpr UINT kAnimationTickMessage = WM_APP + 3;
    constexpr UINT kDiscordStateMessage = WM_APP + 4;
    constexpr UINT kQuickSettingsMessage = WM_APP + 5;
    constexpr UINT_PTR kProgressTimerId = 1;
    constexpr UINT_PTR kClockTimerId = 3;
    constexpr UINT_PTR kDiscordStateTimerId = 4;
    constexpr UINT kClockTimerIntervalMs = 1000;
    constexpr UINT kDiscordStateIntervalMs = 1000;
    constexpr UINT kDiscordIdleIntervalMs = 3000;
    constexpr ULONGLONG kModeTransitionMs = 200;
    constexpr ULONGLONG kModeFirstFrameLeadMs = 8;
    constexpr ULONGLONG kTrackTransitionMs = 150;
    constexpr ULONGLONG kIconTransitionMs = 130;
    constexpr ULONGLONG kHoverTransitionMs = 80;
    constexpr ULONGLONG kWaveformFrameMs = 33;
    // Mini OSD timings: fade in fast so a volume key feels immediate, hold
    // briefly after the last change, then crossfade back to the clock.
    constexpr ULONGLONG kIdleOsdFadeInMs = 90;
    constexpr ULONGLONG kIdleOsdHoldMs = 1300;
    constexpr ULONGLONG kIdleOsdFadeOutMs = 160;
    constexpr ULONGLONG kIdleOsdFrameMs = 16;
    constexpr UINT kTrayExitCommand = 1;
    constexpr UINT kPreviewIdleCommand = 2;
    constexpr UINT kPreviewCompactCommand = 3;
    constexpr UINT kPreviewExpandedCommand = 4;
    constexpr UINT kAutostartCommand = 5;
    constexpr wchar_t kAutostartRegistryPath[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t kAutostartValueName[] = L"AetherIsland";

    int ScaleForDpi(int value, UINT dpi) noexcept
    {
        return ::MulDiv(value, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
    }

    RECT ToClientRect(const aether::rendering::RectF& rect, UINT dpi, int marginPx)
    {
        const auto scale = [dpi](float value)
        {
            return ::MulDiv(
                static_cast<int>(std::lround(value)),
                static_cast<int>(dpi),
                USER_DEFAULT_SCREEN_DPI);
        };

        return RECT{
            marginPx + scale(rect.left),
            marginPx + scale(rect.top),
            marginPx + scale(rect.right),
            marginPx + scale(rect.bottom)
        };
    }

    void LogLastError(std::wstring_view context)
    {
        const DWORD error = ::GetLastError();
        aether::utils::Logger::Instance().Error(
            std::wstring(context.data(), context.size()) +
            L" GetLastError=" +
            std::to_wstring(error));
    }

    int CurrentClockMinute()
    {
        SYSTEMTIME localTime{};
        ::GetLocalTime(&localTime);
        return static_cast<int>(localTime.wHour) * 60 +
            static_cast<int>(localTime.wMinute);
    }

    std::wstring FriendlyCallName(std::wstring_view sourceAppId)
    {
        std::wstring lowered(sourceAppId);
        for (wchar_t& character : lowered)
        {
            if (character >= L'A' && character <= L'Z')
            {
                character = static_cast<wchar_t>(character - L'A' + L'a');
            }
        }

        const auto contains = [&lowered](std::wstring_view pattern)
        {
            return lowered.find(pattern) != std::wstring::npos;
        };

        if (contains(L"discord")) return L"Discord";
        if (contains(L"zoom")) return L"Zoom";
        if (contains(L"teams")) return L"Microsoft Teams";
        if (contains(L"skype")) return L"Skype";
        if (contains(L"whatsapp")) return L"WhatsApp";
        if (contains(L"telegram")) return L"Telegram";
        if (contains(L"signal")) return L"Signal";
        if (contains(L"webex")) return L"Webex";
        return std::wstring(sourceAppId);
    }

    aether::core::BatteryInfo QueryBatteryInfo()
    {
        SYSTEM_POWER_STATUS status{};
        if (::GetSystemPowerStatus(&status) == FALSE)
        {
            return {};
        }

        aether::core::BatteryInfo info;
        info.present = (status.BatteryFlag & BATTERY_FLAG_NO_BATTERY) == 0;
        if (info.present)
        {
            info.percent = status.BatteryLifePercent == 255
                ? -1
                : static_cast<int>(status.BatteryLifePercent);
            // At 100% on AC Windows clears the charging flag while still
            // plugged in; treat that as charging for the animated icon.
            info.charging = status.ACLineStatus == 1 &&
                ((status.BatteryFlag & BATTERY_FLAG_CHARGING) != 0 ||
                    info.percent >= 100);
            if (!info.charging &&
                status.ACLineStatus != 1 &&
                status.BatteryLifeTime != 0xFFFFFFFF &&
                status.BatteryLifeTime > 0)
            {
                info.estimatedMinutes =
                    static_cast<int>(status.BatteryLifeTime / 60);
            }
        }

        return info;
    }

    std::wstring FormatTicks(int64_t ticks)
    {
        const int64_t totalSeconds = ticks > 0 ? ticks / 10'000'000 : 0;
        const int64_t hours = totalSeconds / 3600;
        const int64_t minutes = (totalSeconds / 60) % 60;
        const int64_t seconds = totalSeconds % 60;

        wchar_t buffer[32]{};
        if (hours > 0)
        {
            ::swprintf_s(
                buffer,
                L"%lld:%02lld:%02lld",
                static_cast<long long>(hours),
                static_cast<long long>(minutes),
                static_cast<long long>(seconds));
        }
        else
        {
            ::swprintf_s(
                buffer,
                L"%lld:%02lld",
                static_cast<long long>(minutes),
                static_cast<long long>(seconds));
        }

        return buffer;
    }

    bool IsAutostartEnabled()
    {
        wchar_t buffer[4096]{};
        DWORD type = 0;
        DWORD bytes = sizeof(buffer);
        const LONG result = ::RegGetValueW(
            HKEY_CURRENT_USER,
            kAutostartRegistryPath,
            kAutostartValueName,
            RRF_RT_REG_SZ,
            &type,
            buffer,
            &bytes);
        return result == ERROR_SUCCESS && type == REG_SZ;
    }

    bool SetAutostartEnabled(bool enabled)
    {
        HKEY key = nullptr;
        const LONG openResult = ::RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kAutostartRegistryPath,
            0,
            nullptr,
            0,
            KEY_SET_VALUE,
            nullptr,
            &key,
            nullptr);
        if (openResult != ERROR_SUCCESS)
        {
            ::SetLastError(static_cast<DWORD>(openResult));
            return false;
        }

        LONG result = ERROR_SUCCESS;
        if (enabled)
        {
            std::wstring exePath(32768, L'\0');
            const DWORD length = ::GetModuleFileNameW(nullptr, exePath.data(), 32768);
            if (length == 0 || length >= 32768)
            {
                ::RegCloseKey(key);
                LogLastError(L"GetModuleFileNameW failed while enabling autostart.");
                return false;
            }

            exePath.resize(length);
            const std::wstring quoted = L"\"" + exePath + L"\"";
            result = ::RegSetValueExW(
                key,
                kAutostartValueName,
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(quoted.c_str()),
                static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
        }
        else
        {
            result = ::RegDeleteValueW(key, kAutostartValueName);
            if (result == ERROR_FILE_NOT_FOUND)
            {
                result = ERROR_SUCCESS;
            }
        }

        ::RegCloseKey(key);
        if (result != ERROR_SUCCESS)
        {
            ::SetLastError(static_cast<DWORD>(result));
        }

        return result == ERROR_SUCCESS;
    }

    float Clamp01(float value) noexcept
    {
        return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    }

    float EaseOutCubic(float value) noexcept
    {
        const float t = Clamp01(value);
        const float inverse = 1.0f - t;
        return 1.0f - inverse * inverse * inverse;
    }

    float EaseOutBack(float value) noexcept
    {
        const float t = Clamp01(value);
        constexpr float strength = 1.2f;
        const float shifted = t - 1.0f;
        return 1.0f + (strength + 1.0f) * shifted * shifted * shifted +
            strength * shifted * shifted;
    }

    float Lerp(float from, float to, float amount) noexcept
    {
        return from + (to - from) * amount;
    }

    aether::rendering::RectF LerpRect(
        const aether::rendering::RectF& from,
        const aether::rendering::RectF& to,
        float amount) noexcept
    {
        return aether::rendering::RectF{
            Lerp(from.left, to.left, amount),
            Lerp(from.top, to.top, amount),
            Lerp(from.right, to.right, amount),
            Lerp(from.bottom, to.bottom, amount)
        };
    }

    aether::rendering::IslandLayout LerpLayout(
        const aether::rendering::IslandLayout& from,
        const aether::rendering::IslandLayout& to,
        float amount)
    {
        aether::rendering::IslandLayout result = to;
        result.capsule = LerpRect(from.capsule, to.capsule, amount);
        result.cornerRadius = Lerp(from.cornerRadius, to.cornerRadius, amount);

        // Elements present in only one layout cannot interpolate from a zero
        // rect: they keep the source rect while fading out (first part) or
        // appear at the target rect in the second part of the transition.
        const auto blend = [amount](
            const aether::rendering::RectF& fromRect,
            const aether::rendering::RectF& toRect,
            bool fromShow,
            bool toShow,
            bool& show) -> aether::rendering::RectF
        {
            if (fromShow && toShow)
            {
                show = true;
                return LerpRect(fromRect, toRect, amount);
            }

            if (fromShow)
            {
                show = amount < 0.45f;
                return fromRect;
            }

            if (toShow)
            {
                show = amount >= 0.55f;
                return toRect;
            }

            show = false;
            return toRect;
        };

        result.artwork = blend(from.artwork, to.artwork, from.showArtwork, to.showArtwork, result.showArtwork);
        result.title = blend(from.title, to.title, from.showText, to.showText, result.showText);
        result.artist = blend(from.artist, to.artist, from.showText, to.showText, result.showText);
        result.waveform = blend(from.waveform, to.waveform, from.showWaveform, to.showWaveform, result.showWaveform);
        result.progressTrack = blend(from.progressTrack, to.progressTrack, from.showProgress, to.showProgress, result.showProgress);
        result.elapsed = blend(from.elapsed, to.elapsed, from.showProgress, to.showProgress, result.showProgress);
        result.duration = blend(from.duration, to.duration, from.showProgress, to.showProgress, result.showProgress);
        result.previousButton = blend(from.previousButton, to.previousButton, from.showControls, to.showControls, result.showControls);
        result.playPauseButton = blend(from.playPauseButton, to.playPauseButton, from.showControls, to.showControls, result.showControls);
        result.nextButton = blend(from.nextButton, to.nextButton, from.showControls, to.showControls, result.showControls);
        result.idlePanelCalendar = blend(from.idlePanelCalendar, to.idlePanelCalendar, from.showIdlePanel, to.showIdlePanel, result.showIdlePanel);
        result.volumeSlider = blend(from.volumeSlider, to.volumeSlider, from.showIdlePanel, to.showIdlePanel, result.showIdlePanel);
        result.brightnessSlider = blend(from.brightnessSlider, to.brightnessSlider, from.showIdlePanel, to.showIdlePanel, result.showIdlePanel);
        result.volumeIcon = blend(from.volumeIcon, to.volumeIcon, from.showIdlePanel, to.showIdlePanel, result.showIdlePanel);
        result.brightnessIcon = blend(from.brightnessIcon, to.brightnessIcon, from.showIdlePanel, to.showIdlePanel, result.showIdlePanel);
        for (int index = 0; index < 4; ++index)
        {
            result.quickToggles[index] = blend(
                from.quickToggles[index],
                to.quickToggles[index],
                from.showIdlePanel,
                to.showIdlePanel,
                result.showIdlePanel);
        }
        return result;
    }
}

namespace aether::window
{
    WindowManager::~WindowManager()
    {
        StopClockTimer();
        StopAnimationTimer();
        animationPump_.Stop();
        StopProgressTimer();
        voiceService_.Stop();
        audioLevels_.Stop();
        quickSettings_.Shutdown();
        mediaService_.Shutdown();
        RemoveTrayIcon();

        if (hwnd_ != nullptr && ::IsWindow(hwnd_) != FALSE)
        {
            ::DestroyWindow(hwnd_);
        }
    }

    bool WindowManager::Create(HINSTANCE instance)
    {
        instance_ = instance;

        if (!renderer_.Initialize())
        {
            utils::Logger::Instance().Error(L"Failed to initialize the Direct2D renderer.");
            return false;
        }

        taskbarCreatedMessage_ = ::RegisterWindowMessageW(L"TaskbarCreated");
        targetMonitor_ = SelectTargetMonitor();

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = &WindowManager::StaticWindowProc;
        windowClass.hInstance = instance_;
        windowClass.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground = nullptr;
        windowClass.lpszClassName = config::kWindowClassName;

        if (::RegisterClassExW(&windowClass) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            LogLastError(L"RegisterClassExW failed.");
            return false;
        }

        constexpr DWORD windowStyle = WS_POPUP;
        constexpr DWORD extendedStyle =
            WS_EX_LAYERED |
            WS_EX_TOOLWINDOW |
            WS_EX_TOPMOST |
            WS_EX_NOACTIVATE;

        hwnd_ = ::CreateWindowExW(
            extendedStyle,
            config::kWindowClassName,
            config::kApplicationName,
            windowStyle,
            0,
            0,
            1,
            1,
            nullptr,
            nullptr,
            instance_,
            this);

        if (hwnd_ == nullptr)
        {
            LogLastError(L"CreateWindowExW failed.");
            return false;
        }

        if (!animationPump_.Start(hwnd_, kAnimationTickMessage))
        {
            utils::Logger::Instance().Error(
                L"Failed to start the high-resolution animation timer.");
        }

        discordCallControl_.SetNotifyWindow(hwnd_, kDiscordStateMessage);

        if (!quickSettings_.Initialize(hwnd_, kQuickSettingsMessage))
        {
            utils::Logger::Instance().Warning(
                L"Quick settings integration is unavailable; the idle panel toggles may not respond.");
        }

        if (!mediaService_.Initialize(hwnd_, kMediaUpdatedMessage))
        {
            utils::Logger::Instance().Warning(
                L"Windows media session integration is unavailable. The island will stay idle until it becomes available.");
        }

        if (!audioLevels_.Start())
        {
            utils::Logger::Instance().Warning(
                L"Reactive waveform capture could not start; animated bars will be used instead.");
        }

        if (!voiceService_.Start(hwnd_, kMediaUpdatedMessage))
        {
            utils::Logger::Instance().Warning(
                L"Voice-call detection could not start; call sessions rely on SMTC only.");
        }

        ApplyMediaSnapshot();

        if (!UpdateIsland())
        {
            utils::Logger::Instance().Error(L"Failed to render the island surface.");
            return false;
        }

        UpdateProgressTimer();
        UpdateClockTimer();
        UpdateCallStateTimer();

        ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        ::SetWindowPos(
            hwnd_,
            HWND_TOPMOST,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

        AddTrayIcon();

        if (IsAutostartEnabled())
        {
            utils::Logger::Instance().Info(
                L"Autostart with Windows is enabled for this installation.");
        }

        return true;
    }

    int WindowManager::RunMessageLoop()
    {
        MSG message{};
        while (true)
        {
            const BOOL result = ::GetMessageW(&message, nullptr, 0, 0);
            if (result == -1)
            {
                LogLastError(L"GetMessageW failed.");
                return 1;
            }

            if (result == 0)
            {
                break;
            }

            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }

        return static_cast<int>(message.wParam);
    }

    LRESULT CALLBACK WindowManager::StaticWindowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        if (message == WM_NCCREATE)
        {
            const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            auto* self = static_cast<WindowManager*>(createStruct->lpCreateParams);
            if (self != nullptr)
            {
                self->hwnd_ = window;
                ::SetWindowLongPtrW(
                    window,
                    GWLP_USERDATA,
                    reinterpret_cast<LONG_PTR>(self));
            }
        }

        auto* self = reinterpret_cast<WindowManager*>(
            ::GetWindowLongPtrW(window, GWLP_USERDATA));

        if (self != nullptr)
        {
            return self->HandleMessage(window, message, wParam, lParam);
        }

        return ::DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT WindowManager::HandleMessage(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        if (taskbarCreatedMessage_ != 0 && message == taskbarCreatedMessage_)
        {
            trayIconAdded_ = false;
            AddTrayIcon();
            return 0;
        }

        switch (message)
        {
        case WM_CLOSE:
            ::DestroyWindow(window);
            return 0;

        case WM_DESTROY:
            StopClockTimer();
            StopAnimationTimer();
            animationPump_.Stop();
            StopProgressTimer();
            StopCallStateTimer();
            voiceService_.Stop();
            audioLevels_.Stop();
            quickSettings_.Shutdown();
            mediaService_.Shutdown();
            RemoveTrayIcon();
            ::PostQuitMessage(0);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            ::ValidateRect(window, nullptr);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT)
            {
                ::SetCursor(::LoadCursorW(
                    nullptr,
                    scrubbing_ ? IDC_SIZEWE : IDC_HAND));
                return TRUE;
            }
            return ::DefWindowProcW(window, message, wParam, lParam);

        case WM_NCHITTEST:
        {
            POINT point{
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam)
            };

            ::ScreenToClient(window, &point);
            return ::PtInRect(&capsuleRect_, point) != FALSE
                ? HTCLIENT
                : HTTRANSPARENT;
        }

        case WM_LBUTTONDOWN:
        {
            POINT clientPoint{
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam)
            };

            if (mode_ == core::IslandMode::Expanded &&
                !modeTransitionActive_ &&
                !isCallSession_ &&
                hasMediaSession_ &&
                media_.durationTicks > 0 &&
                IsPointInProgressTrack(clientPoint))
            {
                scrubbing_ = true;
                scrubFraction_ = FractionFromPoint(clientPoint);
                ::SetCapture(window);
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island while scrubbing.");
                }
            }

            if (mode_ == core::IslandMode::IdlePanel &&
                !modeTransitionActive_ &&
                ::PtInRect(&capsuleRect_, clientPoint) != FALSE)
            {
                // Clicking the speaker icon toggles mute; clicking or
                // pressing on a track starts a captured drag.
                if (::PtInRect(&volumeIconRect_, clientPoint) != FALSE)
                {
                    if (quickSettings_.ToggleMute() && !UpdateIsland())
                    {
                        utils::Logger::Instance().Error(
                            L"Failed to update the idle panel after mute toggle.");
                    }
                    return 0;
                }

                RECT volumeHit = volumeSliderRect_;
                ::InflateRect(&volumeHit, 4, 10);
                RECT brightnessHit = brightnessSliderRect_;
                ::InflateRect(&brightnessHit, 4, 10);

                if (::PtInRect(&volumeHit, clientPoint) != FALSE)
                {
                    draggingVolume_ = true;
                    dragVolumePercent_ = -1;
                    hoveredSlider_ = 0;
                    ::SetCapture(window);
                    ApplySliderDrag(clientPoint, true);
                    return 0;
                }

                if (::PtInRect(&brightnessHit, clientPoint) != FALSE)
                {
                    draggingBrightness_ = true;
                    dragBrightnessPercent_ = -1;
                    hoveredSlider_ = 1;
                    ::SetCapture(window);
                    ApplySliderDrag(clientPoint, false);
                    return 0;
                }
            }
            return 0;
        }

        case WM_LBUTTONUP:
        {
            POINT clientPoint{
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam)
            };

            if (scrubbing_)
            {
                scrubFraction_ = FractionFromPoint(clientPoint);
                scrubbing_ = false;
                ::ReleaseCapture();
                mediaService_.SeekTo(scrubFraction_);
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after scrubbing.");
                }
                return 0;
            }

            if (draggingVolume_ || draggingBrightness_)
            {
                const bool volume = draggingVolume_;
                ApplySliderDrag(clientPoint, volume);
                draggingVolume_ = false;
                draggingBrightness_ = false;
                ::ReleaseCapture();

                // Apply the final brightness immediately and read both
                // sliders back from the system (authoritative sync).
                if (!volume)
                {
                    quickSettings_.SetBrightness(
                        quickSettings_.State().brightness, true);
                }
                quickSettings_.RequestRefresh();
                return 0;
            }

            HandleIslandClick(clientPoint);
            return 0;
        }

        case WM_MOUSEMOVE:
        {
            POINT clientPoint{
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam)
            };

            if (scrubbing_)
            {
                scrubFraction_ = FractionFromPoint(clientPoint);
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island while scrubbing.");
                }
                return 0;
            }

            if (draggingVolume_)
            {
                ApplySliderDrag(clientPoint, true);
                return 0;
            }

            if (draggingBrightness_)
            {
                ApplySliderDrag(clientPoint, false);
                return 0;
            }

            const bool inside = ::PtInRect(&capsuleRect_, clientPoint) != FALSE;

            core::IslandControl nextControl = core::IslandControl::None;
            if (inside && mode_ == core::IslandMode::Expanded)
            {
                if (isCallSession_)
                {
                    if (::PtInRect(&previousButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::Microphone;
                    }
                    else if (::PtInRect(&playPauseButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::Deafen;
                    }
                    else if (::PtInRect(&nextButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::Hangup;
                    }
                }
                else
                {
                    if (::PtInRect(&previousButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::Previous;
                    }
                    else if (::PtInRect(&playPauseButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::PlayPause;
                    }
                    else if (::PtInRect(&nextButtonRect_, clientPoint) != FALSE)
                    {
                        nextControl = core::IslandControl::Next;
                    }
                }
            }

            if (nextControl != hoveredControl_)
            {
                hoveredControl_ = nextControl;
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after a hover change.");
                }
            }

            if (mode_ == core::IslandMode::IdlePanel)
            {
                const int nextToggle = inside ? QuickToggleIndexAt(clientPoint) : -1;

                int nextSlider = -1;
                if (inside)
                {
                    RECT volumeHit = volumeSliderRect_;
                    ::InflateRect(&volumeHit, 4, 10);
                    RECT brightnessHit = brightnessSliderRect_;
                    ::InflateRect(&brightnessHit, 4, 10);
                    if (::PtInRect(&volumeIconRect_, clientPoint) != FALSE ||
                        ::PtInRect(&volumeHit, clientPoint) != FALSE)
                    {
                        nextSlider = 0;
                    }
                    else if (::PtInRect(&brightnessHit, clientPoint) != FALSE)
                    {
                        nextSlider = 1;
                    }
                }

                if (nextToggle != hoveredToggle_ || nextSlider != hoveredSlider_)
                {
                    hoveredToggle_ = nextToggle;
                    hoveredSlider_ = nextSlider;
                    if (!UpdateIsland())
                    {
                        utils::Logger::Instance().Error(
                            L"Failed to update the idle panel after a hover change.");
                    }
                }
            }

            if (inside && !hovered_)
            {
                hovered_ = true;
                TRACKMOUSEEVENT tracking{};
                tracking.cbSize = sizeof(tracking);
                tracking.dwFlags = TME_LEAVE;
                tracking.hwndTrack = window;
                ::TrackMouseEvent(&tracking);
                UpdateAnimationTimer();
            }
            else if (!inside && hovered_)
            {
                hovered_ = false;
                UpdateAnimationTimer();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            hovered_ = false;
            if (hoveredToggle_ != -1 || hoveredSlider_ != -1)
            {
                hoveredToggle_ = -1;
                hoveredSlider_ = -1;
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the idle panel after clearing hover.");
                }
            }
            if (hoveredControl_ != core::IslandControl::None)
            {
                hoveredControl_ = core::IslandControl::None;
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after clearing hover.");
                }
            }
            UpdateAnimationTimer();
            return 0;

        case WM_CAPTURECHANGED:
            if (draggingVolume_ || draggingBrightness_)
            {
                const bool volume = draggingVolume_;
                draggingVolume_ = false;
                draggingBrightness_ = false;
                if (!volume)
                {
                    quickSettings_.SetBrightness(
                        quickSettings_.State().brightness, true);
                }
                quickSettings_.RequestRefresh();
                return 0;
            }

            if (scrubbing_)
            {
                scrubbing_ = false;
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after losing scrub capture.");
                }
                return 0;
            }
            return ::DefWindowProcW(window, message, wParam, lParam);

        case WM_DPICHANGED:
            if (!UpdateIsland())
            {
                utils::Logger::Instance().Error(L"Failed to update the island after a DPI change.");
            }
            return 0;

        case WM_DISPLAYCHANGE:
            if (!UpdateIsland())
            {
                utils::Logger::Instance().Error(L"Failed to update the island after a display change.");
            }
            return 0;

        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETWORKAREA && !UpdateIsland())
            {
                utils::Logger::Instance().Error(L"Failed to update the island after a work-area change.");
            }
            if (mode_ == core::IslandMode::IdlePanel)
            {
                // Theme changes (ours or the system's) must reflect at once.
                quickSettings_.RequestRefresh();
            }
            return 0;

        case WM_COMMAND:
            HandleTrayCommand(static_cast<UINT>(LOWORD(wParam)));
            return 0;

        case WM_TIMER:
            if (wParam == kProgressTimerId)
            {
                mediaService_.RefreshPlaybackState();
                return 0;
            }

            if (wParam == kClockTimerId)
            {
                lastClockMinute_ = CurrentClockMinute();
                if (mode_ == core::IslandMode::IdlePanel)
                {
                    // Brightness has no change event we can subscribe to, so
                    // while the panel is open re-read the system state once
                    // a second (radios await asynchronously; the volume and
                    // brightness reads are quick local calls). External
                    // changes (FN keys, Windows slider) then sync into the
                    // panel within a second instead of going stale.
                    quickSettings_.RequestRefresh();
                }
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the idle clock.");
                }
                UpdateClockTimer();
                return 0;
            }

            if (wParam == kDiscordStateTimerId)
            {
                // UI Automation runs on the controller's worker thread; the
                // result comes back through kDiscordStateMessage.
                discordCallControl_.RequestRefresh();
                return 0;
            }
            return ::DefWindowProcW(window, message, wParam, lParam);

        case kAnimationTickMessage:
            OnAnimationTimer();
            return 0;

        case kDiscordStateMessage:
        {
            const media::DiscordVoiceState state = discordCallControl_.State();
            if (!state.valid)
            {
                return 0;
            }

            bool changed = false;
            if (state.connected)
            {
                discordDisconnectMisses_ = 0;
                if (!uiaDiscordCall_)
                {
                    uiaDiscordCall_ = true;
                    uiaDiscordCallSinceTick_ = ::GetTickCount64();
                    changed = true;
                    utils::Logger::Instance().Info(
                        L"Discord voice call detected through UI Automation.");
                }

                if (isCallSession_ &&
                    currentVoice_.appDisplayName == L"Discord")
                {
                    // Deafening forces the microphone off in Discord; treat
                    // that as muted even if its Mute button updates a beat
                    // later.
                    const bool muted = state.muted || state.deafened;
                    if (callMicMuted_ != muted ||
                        callDeafened_ != state.deafened)
                    {
                        callMicMuted_ = muted;
                        callDeafened_ = state.deafened;
                        changed = true;
                    }
                }
            }
            else if (uiaDiscordCall_)
            {
                // Chromium briefly rebuilds the voice panel on some updates;
                // require two consecutive misses before dropping the call.
                if (++discordDisconnectMisses_ >= 2)
                {
                    uiaDiscordCall_ = false;
                    discordDisconnectMisses_ = 0;
                    changed = true;
                    utils::Logger::Instance().Info(
                        L"Discord voice call ended (detected through UI "
                        L"Automation).");
                }
            }

            if (changed)
            {
                ApplyMediaSnapshot();
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after a Discord state "
                        L"change.");
                }

                UpdateProgressTimer();
                UpdateClockTimer();
                UpdateCallStateTimer();
            }
            return 0;
        }

        case kQuickSettingsMessage:
            HandleQuickSettingsChange(wParam);
            return 0;

        case kMediaUpdatedMessage:
            HandleMediaUpdate();
            return 0;

        case kTrayCallbackMessage:
            switch (LOWORD(lParam))
            {
            case WM_RBUTTONUP:
            case WM_CONTEXTMENU:
                ShowTrayMenu();
                break;

            case WM_LBUTTONDBLCLK:
                ::DestroyWindow(window);
                break;

            default:
                break;
            }
            return 0;

        case WM_NCDESTROY:
        {
            const LRESULT result = ::DefWindowProcW(window, message, wParam, lParam);
            ::SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            hwnd_ = nullptr;
            return result;
        }

        default:
            return ::DefWindowProcW(window, message, wParam, lParam);
        }
    }

    bool WindowManager::UpdateIsland()
    {
        const HMONITOR monitor = SelectTargetMonitor();
        if (monitor == nullptr)
        {
            return false;
        }

        // Brightness has no change event. Poll it on the brightness worker
        // only while the idle pill can actually show the OSD; everywhere
        // else the worker stays parked.
        quickSettings_.SetBrightnessMonitoring(
            mode_ == core::IslandMode::Idle && !modeTransitionActive_);

        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (::GetMonitorInfoW(monitor, &monitorInfo) == FALSE)
        {
            LogLastError(L"GetMonitorInfoW failed.");
            return false;
        }

        layout_ = CurrentLayout(::GetTickCount64());

        const UINT dpi = DpiForMonitor(monitor);
        const int capsuleWidthPx = ScaleForDpi(
            static_cast<int>(std::lround(layout_.capsule.Width())),
            dpi);
        const int capsuleHeightPx = ScaleForDpi(
            static_cast<int>(std::lround(layout_.capsule.Height())),
            dpi);
        const int surfaceMarginPx = ScaleForDpi(config::kSurfaceMargin, dpi);
        const int surfaceWidth = capsuleWidthPx + surfaceMarginPx * 2;
        const int surfaceHeight = capsuleHeightPx + surfaceMarginPx * 2;

        if (!surface_.Resize(surfaceWidth, surfaceHeight))
        {
            utils::Logger::Instance().Error(L"Failed to resize the layered surface.");
            return false;
        }

        battery_ = QueryBatteryInfo();

        rendering::IslandLayout renderLayout = layout_;
        if (isCallSession_ && mode_ == core::IslandMode::Expanded)
        {
            // Calls have no meaningful progress timeline; hide the track.
            renderLayout.showProgress = false;
        }

        core::IslandMediaState displayMedia = media_;
        if (scrubbing_ && media_.durationTicks > 0)
        {
            displayMedia.progress = scrubFraction_;
            displayMedia.elapsedTicks = static_cast<int64_t>(
                static_cast<double>(scrubFraction_) *
                static_cast<double>(media_.durationTicks));
            displayMedia.elapsed = FormatTicks(displayMedia.elapsedTicks);
        }

        if (isCallSession_ && mode_ == core::IslandMode::Expanded)
        {
            if (syntheticCall_)
            {
                displayMedia.title = currentVoice_.title.empty()
                    ? currentVoice_.appDisplayName + L" Voice"
                    : currentVoice_.title;
                displayMedia.artist = currentVoice_.appDisplayName + L" • Voice";
                if (currentVoice_.sinceTick != 0)
                {
                    const int64_t elapsedTicks = static_cast<int64_t>(
                        (::GetTickCount64() - currentVoice_.sinceTick) * 10000ULL);
                    displayMedia.artist += L" • " + FormatTicks(elapsedTicks);
                }
            }
            else
            {
                displayMedia.artist = FriendlyCallName(sourceAppId_) + L" • Voice";
                if (media_.elapsedTicks > 0)
                {
                    displayMedia.artist += L" • " + media_.elapsed;
                }
            }
        }

        if (syntheticCall_)
        {
            displayMedia.isPlaying = true;
        }

        if (!renderer_.Render(
                surface_,
                renderLayout,
                displayMedia,
                mode_,
                dpi,
                artwork_,
                CurrentAnimationParams(::GetTickCount64()),
                battery_))
        {
            utils::Logger::Instance().Error(L"Failed to render the island.");
            return false;
        }

        const RECT& workArea = monitorInfo.rcWork;
        const int workWidth = workArea.right - workArea.left;
        const int islandX = workArea.left + (workWidth - capsuleWidthPx) / 2;
        const int islandY = workArea.top + ScaleForDpi(config::kTopOffset, dpi);
        const int surfaceX = islandX - surfaceMarginPx;
        const int surfaceY = islandY - surfaceMarginPx;

        if (!surface_.Present(hwnd_, surfaceX, surfaceY, surfaceWidth, surfaceHeight))
        {
            LogLastError(L"UpdateLayeredWindow failed.");
            return false;
        }

        capsuleRect_ = RECT{
            surfaceMarginPx,
            surfaceMarginPx,
            surfaceMarginPx + capsuleWidthPx,
            surfaceMarginPx + capsuleHeightPx
        };

        SetRectEmpty(&previousButtonRect_);
        SetRectEmpty(&playPauseButtonRect_);
        SetRectEmpty(&nextButtonRect_);
        SetRectEmpty(&progressTrackRect_);
        for (RECT& toggleRect : quickToggleRects_)
        {
            SetRectEmpty(&toggleRect);
        }
        SetRectEmpty(&volumeSliderRect_);
        SetRectEmpty(&brightnessSliderRect_);
        SetRectEmpty(&volumeIconRect_);

        if (mode_ == core::IslandMode::Expanded)
        {
            previousButtonRect_ = ToClientRect(layout_.previousButton, dpi, surfaceMarginPx);
            playPauseButtonRect_ = ToClientRect(layout_.playPauseButton, dpi, surfaceMarginPx);
            nextButtonRect_ = ToClientRect(layout_.nextButton, dpi, surfaceMarginPx);
        }

        if (mode_ == core::IslandMode::IdlePanel)
        {
            for (int index = 0; index < 4; ++index)
            {
                quickToggleRects_[index] =
                    ToClientRect(layout_.quickToggles[index], dpi, surfaceMarginPx);
            }
            volumeSliderRect_ =
                ToClientRect(layout_.volumeSlider, dpi, surfaceMarginPx);
            brightnessSliderRect_ =
                ToClientRect(layout_.brightnessSlider, dpi, surfaceMarginPx);
            volumeIconRect_ =
                ToClientRect(layout_.volumeIcon, dpi, surfaceMarginPx);
        }

        if (renderLayout.showProgress)
        {
            progressTrackRect_ = ToClientRect(renderLayout.progressTrack, dpi, surfaceMarginPx);
        }

        targetMonitor_ = monitor;

        const std::wstring signature =
            std::to_wstring(static_cast<int>(mode_)) + L"|" +
            std::to_wstring(dpi) + L"|" +
            std::to_wstring(islandX) + L"," +
            std::to_wstring(islandY) + L"|" +
            std::to_wstring(capsuleWidthPx) + L"x" +
            std::to_wstring(capsuleHeightPx);

        if (signature != lastLayoutLog_ && !modeTransitionActive_)
        {
            lastLayoutLog_ = signature;
            utils::Logger::Instance().Info(
                L"Island state " + std::wstring(core::ToString(mode_)) + L" positioned at " +
                std::to_wstring(islandX) + L"," +
                std::to_wstring(islandY) + L" with size " +
                std::to_wstring(capsuleWidthPx) + L"x" +
                std::to_wstring(capsuleHeightPx) + L" at DPI " +
                std::to_wstring(dpi) + L".");
        }

        return true;
    }

    void WindowManager::SetMode(core::IslandMode mode)
    {
        if (mode_ == mode && !modeTransitionActive_)
        {
            UpdateProgressTimer();
            UpdateAnimationTimer();
            UpdateClockTimer();
            return;
        }

        BeginModeTransition(mode);
        if (!UpdateIsland())
        {
            utils::Logger::Instance().Error(
                L"Failed to update the island after changing its state.");
        }

        UpdateProgressTimer();
        UpdateClockTimer();
    }

    void WindowManager::BeginModeTransition(core::IslandMode target)
    {
        const ULONGLONG now = ::GetTickCount64();
        if (mode_ == target && !modeTransitionActive_)
        {
            UpdateAnimationTimer();
            return;
        }

        transitionFrom_ = CurrentLayout(now);
        transitionTo_ = rendering::ComputeIslandLayout(target);
        mode_ = target;
        if (target != core::IslandMode::Idle)
        {
            ResetIdleOsd();
        }
        if (target != core::IslandMode::Expanded)
        {
            hoveredControl_ = core::IslandControl::None;
        }
        if (target != core::IslandMode::IdlePanel)
        {
            hoveredToggle_ = -1;
            hoveredSlider_ = -1;
            draggingVolume_ = false;
            draggingBrightness_ = false;
        }
        else
        {
            // Fresh toggle states for the first panel frame; the readback
            // posts kQuickSettingsMessage if anything changed meanwhile.
            quickSettings_.RequestRefresh();
        }
        modeTransitionStart_ = now - kModeFirstFrameLeadMs;
        modeTransitionActive_ = true;
        UpdateAnimationTimer();
    }

    rendering::IslandLayout WindowManager::CurrentLayout(ULONGLONG now) const
    {
        if (!modeTransitionActive_)
        {
            return rendering::ComputeIslandLayout(mode_);
        }

        const ULONGLONG elapsed = now - modeTransitionStart_;
        if (elapsed >= kModeTransitionMs)
        {
            return transitionTo_;
        }

        const float progress = EaseOutCubic(
            static_cast<float>(elapsed) / static_cast<float>(kModeTransitionMs));
        return LerpLayout(transitionFrom_, transitionTo_, progress);
    }

    core::IslandAnimationParams WindowManager::CurrentAnimationParams(ULONGLONG now) const
    {
        core::IslandAnimationParams params;
        params.hoverAmount = hoverAmount_;
        params.idlePhaseSeconds = static_cast<float>(now) / 1000.0f;

        if (idleOsdKind_ != core::IdleOsdKind::None)
        {
            const ULONGLONG sinceShown = now - idleOsdShownAt_;
            const ULONGLONG sinceChange = now - idleOsdLastChange_;
            float alpha = 1.0f;
            if (sinceShown < kIdleOsdFadeInMs)
            {
                alpha = EaseOutCubic(
                    static_cast<float>(sinceShown) /
                    static_cast<float>(kIdleOsdFadeInMs));
            }
            else if (sinceChange >= kIdleOsdHoldMs)
            {
                const ULONGLONG fadeElapsed = sinceChange - kIdleOsdHoldMs;
                alpha = 1.0f - EaseOutCubic(std::min(
                    1.0f,
                    static_cast<float>(fadeElapsed) /
                        static_cast<float>(kIdleOsdFadeOutMs)));
            }

            params.idleOsdKind = idleOsdKind_;
            params.idleOsdAlpha = std::clamp(alpha, 0.0f, 1.0f);
            params.idleOsdValue = idleOsdValue_;
            params.idleOsdPercent = idleOsdPercent_;
        }
        params.callMode = isCallSession_;
        params.callMuted = callMicMuted_;
        params.callDeafened = callDeafened_;
        params.hoveredControl = hoveredControl_;
        params.idlePanelHoveredToggle = hoveredToggle_;
        params.idlePanelHoveredSlider = hoveredSlider_;
        {
            const system::QuickSettingsState quick = quickSettings_.State();
            params.wifiAvailable = quick.wifiAvailable;
            params.wifiOn = quick.wifiOn;
            params.bluetoothAvailable = quick.bluetoothAvailable;
            params.bluetoothOn = quick.bluetoothOn;
            params.airplaneAvailable = quick.airplaneAvailable;
            params.airplaneOn = quick.airplaneOn;
            params.darkTheme = quick.darkTheme;
            params.volume = quick.volume;
            params.volumeAvailable = quick.volumeAvailable;
            params.volumeMuted = quick.volumeMuted;
            params.brightness = quick.brightness;
            params.brightnessAvailable = quick.brightnessAvailable;
        }

        if (modeTransitionActive_)
        {
            const ULONGLONG elapsed = now - modeTransitionStart_;
            if (elapsed < kModeTransitionMs)
            {
                const float eased = EaseOutCubic(
                    static_cast<float>(elapsed) / static_cast<float>(kModeTransitionMs));
                // Start mostly visible so the first frame already responds;
                // a slow opacity ramp reads as input lag.
                params.contentOpacity = 0.6f + 0.4f * eased;
            }
        }

        if (trackTransitionActive_)
        {
            const ULONGLONG elapsed = now - trackTransitionStart_;
            if (elapsed < kTrackTransitionMs)
            {
                const float eased = EaseOutCubic(
                    static_cast<float>(elapsed) / static_cast<float>(kTrackTransitionMs));
                params.contentOpacity *= eased;
                params.contentOffsetY = 6.0f * (1.0f - eased);
            }
        }

        if (iconTransitionActive_)
        {
            const ULONGLONG elapsed = now - iconTransitionStart_;
            if (elapsed < kIconTransitionMs)
            {
                const float progress =
                    static_cast<float>(elapsed) / static_cast<float>(kIconTransitionMs);
                params.playPauseIconOpacity = EaseOutCubic(progress);
                params.playPauseIconScale = 0.72f + 0.28f * EaseOutBack(progress);
            }
        }

        if (WaveformAnimationNeeded())
        {
            // In a call the equalizer follows our own microphone instead of
            // the speakers, so it reacts when we speak — exactly like the
            // in-call voice indicator in Discord. Muted/deafened stays flat
            // rather than pretending there is input.
            const bool microphoneWaveform = isCallSession_;
            const bool silentCall = microphoneWaveform && callMicMuted_;
            if (!silentCall)
            {
                const media::AudioLevels levels = microphoneWaveform
                    ? audioLevels_.MicrophoneSnapshot()
                    : audioLevels_.Snapshot();
                if (levels.valid)
                {
                    params.waveformReal = true;
                    params.waveformLevels = levels.values;
                }
                else if (!microphoneWaveform)
                {
                    params.waveformAnimated = true;
                    params.waveformPhaseSeconds =
                        static_cast<float>(now) / 1000.0f;
                }
            }
        }

        return params;
    }

    bool WindowManager::WaveformAnimationNeeded() const
    {
        // A muted call has no microphone input to animate; skip the frame
        // pump until the user unmutes (state changes still render once).
        const bool mutedCallWaveform = isCallSession_ && callMicMuted_;
        return ((hasMediaSession_ && media_.isPlaying) || syntheticCall_) &&
            (mode_ == core::IslandMode::Compact ||
                mode_ == core::IslandMode::Expanded) &&
            !modeTransitionActive_ &&
            !mutedCallWaveform;
    }

    bool WindowManager::IdleAnimationNeeded() const
    {
        return mode_ == core::IslandMode::Idle &&
            !modeTransitionActive_ &&
            battery_.present;
    }

    bool WindowManager::IsAnimationNeeded() const
    {
        const float hoverTarget = hovered_ ? 1.0f : 0.0f;
        return modeTransitionActive_ ||
            trackTransitionActive_ ||
            iconTransitionActive_ ||
            WaveformAnimationNeeded() ||
            IdleAnimationNeeded() ||
            idleOsdKind_ != core::IdleOsdKind::None ||
            std::abs(hoverAmount_ - hoverTarget) > 0.001f;
    }

    void WindowManager::UpdateAnimationTimer()
    {
        if (hwnd_ == nullptr || ::IsWindow(hwnd_) == FALSE)
        {
            return;
        }

        const bool needed = IsAnimationNeeded();
        if (needed == animationTimerActive_)
        {
            return;
        }

        animationTimerActive_ = needed;
        animationPump_.SetActive(needed);
        if (needed)
        {
            lastAnimationTick_ = ::GetTickCount64();
        }
    }

    void WindowManager::StopAnimationTimer()
    {
        animationPump_.SetActive(false);
        animationTimerActive_ = false;
    }

    void WindowManager::OnAnimationTimer()
    {
        animationPump_.NotifyTickHandled();

        const ULONGLONG now = ::GetTickCount64();
        ULONGLONG elapsed = lastAnimationTick_ == 0 ? 16 : now - lastAnimationTick_;
        lastAnimationTick_ = now;
        if (elapsed > 50)
        {
            elapsed = 50;
        }

        bool needsRender = false;

        if (modeTransitionActive_)
        {
            needsRender = true;
            if (now - modeTransitionStart_ >= kModeTransitionMs)
            {
                modeTransitionActive_ = false;
            }
        }

        if (trackTransitionActive_)
        {
            needsRender = true;
            if (now - trackTransitionStart_ >= kTrackTransitionMs)
            {
                trackTransitionActive_ = false;
            }
        }

        if (iconTransitionActive_)
        {
            needsRender = true;
            if (now - iconTransitionStart_ >= kIconTransitionMs)
            {
                iconTransitionActive_ = false;
            }
        }

        const float hoverTarget = hovered_ ? 1.0f : 0.0f;
        const float hoverStep =
            static_cast<float>(elapsed) / static_cast<float>(kHoverTransitionMs);
        const float previousHover = hoverAmount_;
        if (hoverAmount_ < hoverTarget)
        {
            hoverAmount_ = std::min(hoverTarget, hoverAmount_ + hoverStep);
        }
        else if (hoverAmount_ > hoverTarget)
        {
            hoverAmount_ = std::max(hoverTarget, hoverAmount_ - hoverStep);
        }

        if (hoverAmount_ != previousHover)
        {
            needsRender = true;
        }

        if (WaveformAnimationNeeded() &&
            now - lastWaveformRender_ >= kWaveformFrameMs)
        {
            needsRender = true;
        }

        if (IdleAnimationNeeded())
        {
            const ULONGLONG intervalMs = battery_.charging ? 50 : 100;
            if (now - lastIdleRender_ >= intervalMs)
            {
                needsRender = true;
                lastIdleRender_ = now;
            }
        }

        if (idleOsdKind_ != core::IdleOsdKind::None)
        {
            const ULONGLONG sinceChange = now - idleOsdLastChange_;
            if (sinceChange >= kIdleOsdHoldMs + kIdleOsdFadeOutMs)
            {
                // Fully faded out: the clock is back, stop animating.
                ResetIdleOsd();
                needsRender = true;
                lastOsdRender_ = 0;
            }
            else
            {
                // Time-based smoothing so the bar glides between discrete
                // system steps regardless of the tick rate.
                const float blend = std::min(
                    1.0f,
                    static_cast<float>(elapsed) / 70.0f);
                idleOsdValue_ += (idleOsdTarget_ - idleOsdValue_) * blend;
                if (std::abs(idleOsdTarget_ - idleOsdValue_) < 0.002f)
                {
                    idleOsdValue_ = idleOsdTarget_;
                }

                if (now - lastOsdRender_ >= kIdleOsdFrameMs)
                {
                    needsRender = true;
                    lastOsdRender_ = now;
                }
            }
        }

        if (needsRender && !UpdateIsland())
        {
            utils::Logger::Instance().Error(
                L"Failed to update the island during animation.");
        }

        if (needsRender && WaveformAnimationNeeded())
        {
            lastWaveformRender_ = now;
        }

        UpdateAnimationTimer();
        UpdateClockTimer();
    }

    void WindowManager::HandleIslandClick(POINT clientPoint)
    {
        if (::PtInRect(&capsuleRect_, clientPoint) == FALSE)
        {
            return;
        }

        if (mode_ == core::IslandMode::Idle)
        {
            // Clicking the idle pill opens its detail panel (calendar,
            // battery estimate, quick toggles). Media still only appears
            // on its own while something is actually playing.
            SetMode(core::IslandMode::IdlePanel);
            return;
        }

        if (mode_ == core::IslandMode::IdlePanel)
        {
            const int toggle = QuickToggleIndexAt(clientPoint);
            if (toggle >= 0)
            {
                HandleQuickToggleClick(toggle);
                return;
            }

            // Clicking panel chrome closes it back to the idle pill.
            SetMode(core::IslandMode::Idle);
            return;
        }

        if (mode_ == core::IslandMode::Compact)
        {
            SetMode(core::IslandMode::Expanded);
            return;
        }

        if (IsPointInProgressTrack(clientPoint))
        {
            // Seeking is handled by the button-down/up scrub gesture; a plain
            // click release here must not collapse the island.
            return;
        }

        if (::PtInRect(&playPauseButtonRect_, clientPoint) != FALSE)
        {
            if (syntheticCall_)
            {
                if (currentVoice_.appDisplayName == L"Discord")
                {
                    if (discordCallControl_.RequestToggleDeafen())
                    {
                        utils::Logger::Instance().Info(
                            L"Deafen control clicked. Asking UI Automation to "
                            L"toggle Discord's Deafen button.");
                    }
                    else
                    {
                        utils::Logger::Instance().Warning(
                            L"Discord deafen request ignored because a previous "
                            L"request is still running.");
                    }
                }
                else
                {
                    utils::Logger::Instance().Warning(
                        L"Deafen is not supported for this detected voice session.");
                }
            }
            else if (isCallSession_)
            {
                utils::Logger::Instance().Warning(
                    L"Deafen is not supported for SMTC call sessions.");
            }
            else
            {
                utils::Logger::Instance().Info(
                    L"Play/pause control clicked. Requesting toggle from the media session.");
                mediaService_.TogglePlayPause();
            }
            return;
        }

        if (::PtInRect(&previousButtonRect_, clientPoint) != FALSE)
        {
            if (syntheticCall_)
            {
                if (currentVoice_.appDisplayName == L"Discord")
                {
                    if (discordCallControl_.RequestToggleMute())
                    {
                        utils::Logger::Instance().Info(
                            L"Microphone control clicked. Asking UI Automation "
                            L"to toggle Discord's Mute button.");
                    }
                    else
                    {
                        utils::Logger::Instance().Warning(
                            L"Discord microphone request ignored because a "
                            L"previous request is still running.");
                    }
                }
                else
                {
                    utils::Logger::Instance().Warning(
                        L"Microphone toggle is not supported for this detected voice session.");
                }
            }
            else if (isCallSession_)
            {
                utils::Logger::Instance().Info(
                    L"Microphone control clicked. Requesting toggle from the call session.");
                mediaService_.TogglePlayPause();
                callMicMuted_ = !callMicMuted_;
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the island after microphone toggle.");
                }
            }
            else
            {
                utils::Logger::Instance().Info(
                    L"Previous control clicked. Requesting previous track from the media session.");
                mediaService_.SkipPrevious();
            }
            return;
        }

        if (::PtInRect(&nextButtonRect_, clientPoint) != FALSE)
        {
            if (syntheticCall_)
            {
                if (currentVoice_.appDisplayName == L"Discord")
                {
                    if (discordCallControl_.RequestEndCall())
                    {
                        utils::Logger::Instance().Info(
                            L"End-call control clicked. Asking UI Automation to "
                            L"press Discord's Disconnect button.");
                    }
                    else
                    {
                        utils::Logger::Instance().Warning(
                            L"Discord end-call request ignored because a "
                            L"previous request is still running.");
                    }
                }
                else
                {
                    utils::Logger::Instance().Warning(
                        L"Ending this detected voice call is not supported.");
                }
            }
            else if (isCallSession_)
            {
                utils::Logger::Instance().Info(
                    L"End-call control clicked. Requesting stop from the call session.");
                mediaService_.StopPlayback();
            }
            else
            {
                utils::Logger::Instance().Info(
                    L"Next control clicked. Requesting next track from the media session.");
                mediaService_.SkipNext();
            }
            return;
        }

        SetMode(core::IslandMode::Compact);
    }

    int WindowManager::QuickToggleIndexAt(POINT clientPoint) const noexcept
    {
        for (int index = 0; index < 4; ++index)
        {
            if (::PtInRect(&quickToggleRects_[index], clientPoint) != FALSE)
            {
                return index;
            }
        }

        return -1;
    }

    void WindowManager::HandleQuickToggleClick(int index)
    {
        bool accepted = false;
        const wchar_t* action = L"";
        switch (index)
        {
        case 0:
            accepted = quickSettings_.ToggleWifi();
            action = L"Wi-Fi toggle requested.";
            break;
        case 1:
            accepted = quickSettings_.ToggleBluetooth();
            action = L"Bluetooth toggle requested.";
            break;
        case 2:
            accepted = quickSettings_.ToggleAirplane();
            action = L"Airplane mode toggle requested.";
            break;
        default:
            accepted = quickSettings_.ToggleDarkTheme();
            action = L"Dark theme toggle requested.";
            break;
        }

        utils::Logger::Instance().Info(
            accepted
                ? std::wstring(action)
                : L"Quick toggle ignored (radio unavailable or busy).");

        // Dark theme applies synchronously, so refresh the panel at once;
        // radios follow asynchronously through kQuickSettingsMessage.
        if (accepted && index == 3 && !UpdateIsland())
        {
            utils::Logger::Instance().Error(
                L"Failed to update the idle panel after the theme toggle.");
        }
    }

    float WindowManager::SliderFractionForPoint(
        POINT clientPoint, const RECT& trackRect) const noexcept
    {
        const float width = static_cast<float>(trackRect.right - trackRect.left);
        if (width <= 0.0f)
        {
            return 0.0f;
        }

        const float fraction =
            static_cast<float>(clientPoint.x - trackRect.left) / width;
        return std::clamp(fraction, 0.0f, 1.0f);
    }

    void WindowManager::ApplySliderDrag(POINT clientPoint, bool volume)
    {
        // Quantized to whole percents: the visual fill is already smooth at
        // that resolution, and hardware writes stay bounded during a drag.
        const int percent = static_cast<int>(std::lround(
            SliderFractionForPoint(
                clientPoint,
                volume ? volumeSliderRect_ : brightnessSliderRect_) *
            100.0f));

        if (volume)
        {
            if (percent != dragVolumePercent_)
            {
                const bool firstApply = dragVolumePercent_ == -1;
                dragVolumePercent_ = percent;
                const bool applied =
                    quickSettings_.SetVolume(static_cast<float>(percent) / 100.0f);
                if (firstApply)
                {
                    utils::Logger::Instance().Info(
                        L"Volume drag started at " +
                        std::to_wstring(percent) + L"% (applied=" +
                        std::wstring(applied ? L"1" : L"0") + L").");
                }
            }
        }
        else if (percent != dragBrightnessPercent_)
        {
            const bool firstApply = dragBrightnessPercent_ == -1;
            dragBrightnessPercent_ = percent;
            const bool applied = quickSettings_.SetBrightness(percent, false);
            if (firstApply)
            {
                utils::Logger::Instance().Info(
                    L"Brightness drag started at " +
                    std::to_wstring(percent) + L"% (applied=" +
                    std::wstring(applied ? L"1" : L"0") + L").");
            }
        }

        if (!UpdateIsland())
        {
            utils::Logger::Instance().Error(L"Failed to update the idle panel slider.");
        }
    }

    bool WindowManager::IsPointInProgressTrack(POINT clientPoint) const
    {
        if (progressTrackRect_.right <= progressTrackRect_.left)
        {
            return false;
        }

        // Generous vertical tolerance: the track itself is only a few pixels
        // tall, so grabbing near it should still start a scrub.
        RECT inflated = progressTrackRect_;
        inflated.top -= 8;
        inflated.bottom += 8;
        return ::PtInRect(&inflated, clientPoint) != FALSE;
    }

    float WindowManager::FractionFromPoint(POINT clientPoint) const
    {
        const float width = static_cast<float>(
            progressTrackRect_.right - progressTrackRect_.left);
        if (width <= 0.0f)
        {
            return 0.0f;
        }

        const float fraction =
            static_cast<float>(clientPoint.x - progressTrackRect_.left) / width;
        return std::clamp(fraction, 0.0f, 1.0f);
    }

    void WindowManager::HandleMediaUpdate()
    {
        mediaService_.AcknowledgeUpdate();

        if (ApplyMediaSnapshot() && !UpdateIsland())
        {
            utils::Logger::Instance().Error(
                L"Failed to update the island after a media change.");
        }

        UpdateProgressTimer();
        UpdateClockTimer();
        UpdateCallStateTimer();
    }

    void WindowManager::HandleQuickSettingsChange(WPARAM reason)
    {
        const auto notify =
            static_cast<system::QuickSettingsNotify>(reason);

        // Radios are the only settings that need a full (asynchronous)
        // re-enumeration; volume and brightness are updated synchronously
        // from the event/worker so the OSD appears without extra latency.
        if (notify == system::QuickSettingsNotify::Radio)
        {
            quickSettings_.RequestRefresh();
        }
        else
        {
            quickSettings_.ApplyLiveChanges();
        }

        const system::QuickSettingsState state = quickSettings_.State();
        bool osdChanged = false;

        if (!quickSettingsBaselineReady_)
        {
            // The initial refresh populates defaults; it must not flash an
            // OSD on startup.
            lastQuickSettings_ = state;
            if (notify == system::QuickSettingsNotify::General)
            {
                quickSettingsBaselineReady_ = true;
            }
        }
        else
        {
            const int beforeVolumePercent = lastQuickSettings_.volumeAvailable
                ? static_cast<int>(std::lround(lastQuickSettings_.volume * 100.0f))
                : -1;
            const int volumePercent = state.volumeAvailable
                ? static_cast<int>(std::lround(state.volume * 100.0f))
                : -1;

            const bool volumeChanged = state.volumeAvailable &&
                volumePercent != beforeVolumePercent;
            const bool muteChanged = state.volumeAvailable &&
                state.volumeMuted != lastQuickSettings_.volumeMuted;
            const bool brightnessChanged = state.brightnessAvailable &&
                state.brightness != lastQuickSettings_.brightness;

            if (mode_ == core::IslandMode::Idle && !modeTransitionActive_)
            {
                if (muteChanged && state.volumeMuted)
                {
                    ShowIdleOsd(
                        core::IdleOsdKind::Muted,
                        state.volume,
                        volumePercent);
                    osdChanged = true;
                }
                else if (volumeChanged || (muteChanged && !state.volumeMuted))
                {
                    ShowIdleOsd(
                        core::IdleOsdKind::Volume,
                        state.volume,
                        volumePercent);
                    osdChanged = true;
                }
                else if (brightnessChanged)
                {
                    ShowIdleOsd(
                        core::IdleOsdKind::Brightness,
                        static_cast<float>(state.brightness) / 100.0f,
                        state.brightness);
                    osdChanged = true;
                }
            }

            lastQuickSettings_ = state;
        }

        if (mode_ == core::IslandMode::Idle)
        {
            // This is also where the first full refresh makes brightness
            // availability known, which lets the worker start polling.
            quickSettings_.SetBrightnessMonitoring(!modeTransitionActive_);
            if (osdChanged && !UpdateIsland())
            {
                utils::Logger::Instance().Error(
                    L"Failed to draw the idle volume/brightness OSD.");
            }
            UpdateAnimationTimer();
        }
        else if (mode_ == core::IslandMode::IdlePanel && !UpdateIsland())
        {
            utils::Logger::Instance().Error(
                L"Failed to refresh the idle panel after a quick-settings change.");
        }
    }

    void WindowManager::ShowIdleOsd(
        core::IdleOsdKind kind,
        float value,
        int percent)
    {
        if (mode_ != core::IslandMode::Idle || modeTransitionActive_)
        {
            return;
        }

        const ULONGLONG now = ::GetTickCount64();
        const bool wasVisible = idleOsdKind_ != core::IdleOsdKind::None;
        const bool kindChanged = idleOsdKind_ != kind;
        idleOsdKind_ = kind;
        idleOsdTarget_ = std::clamp(value, 0.0f, 1.0f);
        idleOsdPercent_ = std::clamp(percent, 0, 100);
        if (!wasVisible || kindChanged)
        {
            // First appearance (or a different metric) starts at the true
            // value; only repeated changes of the same metric animate.
            idleOsdValue_ = idleOsdTarget_;
            idleOsdShownAt_ = now;
            lastOsdRender_ = 0;
        }
        else
        {
            // If the OSD was fading out, bring it fully back instantly.
            idleOsdShownAt_ = now - kIdleOsdFadeInMs;
        }
        idleOsdLastChange_ = now;
    }

    void WindowManager::ResetIdleOsd()
    {
        idleOsdKind_ = core::IdleOsdKind::None;
        idleOsdValue_ = 0.0f;
        idleOsdTarget_ = 0.0f;
        idleOsdPercent_ = 0;
        idleOsdShownAt_ = 0;
        idleOsdLastChange_ = 0;
    }

    bool WindowManager::ApplyMediaSnapshot()
    {
        const ULONGLONG now = ::GetTickCount64();
        const media::MediaSnapshot snapshot = mediaService_.Snapshot();
        const media::VoiceCallInfo detectedVoice = voiceService_.Snapshot();
        if (detectedVoice.active)
        {
            currentVoice_ = detectedVoice;
        }
        else if (uiaDiscordCall_)
        {
            // Discord's accessibility tree reports the live voice connection
            // even when no audio is flowing, so the island can stay on the call
            // UI through silent stretches.
            if (!currentVoice_.active ||
                currentVoice_.appDisplayName != L"Discord")
            {
                currentVoice_.active = true;
                currentVoice_.appDisplayName = L"Discord";
                currentVoice_.title.clear();
                currentVoice_.sinceTick = uiaDiscordCallSinceTick_;
            }
        }
        else
        {
            currentVoice_ = detectedVoice;
        }

        syntheticCall_ = currentVoice_.active;
        const bool mediaChanged = !(media_ == snapshot.state);
        const bool sessionChanged = hasMediaSession_ != snapshot.hasSession;
        const bool artworkChanged =
            ((artwork_ == nullptr) != (snapshot.artwork == nullptr)) ||
            (artwork_ != nullptr && snapshot.artwork != nullptr &&
                artwork_->id != snapshot.artwork->id);
        const bool trackChanged = hasMediaSession_ && snapshot.hasSession &&
            (media_.title != snapshot.state.title ||
                media_.artist != snapshot.state.artist ||
                media_.album != snapshot.state.album ||
                sourceAppId_ != snapshot.sourceAppId);
        const bool playingChanged = hasMediaSession_ && snapshot.hasSession &&
            media_.isPlaying != snapshot.state.isPlaying;

        const bool mediaActive = snapshot.mediaActive || syntheticCall_;

        media_ = snapshot.state;
        artwork_ = snapshot.artwork;
        sourceAppId_ = snapshot.sourceAppId;
        hasMediaSession_ = snapshot.hasSession;
        const bool wasCallSession = isCallSession_;
        isCallSession_ = (snapshot.hasSession && snapshot.isCall) || syntheticCall_;
        const bool callSessionChanged = wasCallSession != isCallSession_;
        if (callSessionChanged)
        {
            // Capture the microphone only while a call is live: it feeds
            // the call equalizer, and stopping it afterwards keeps Aether
            // Island out of the system's microphone-in-use list.
            if (isCallSession_)
            {
                if (!audioLevels_.StartMicrophone())
                {
                    utils::Logger::Instance().Warning(
                        L"Microphone capture could not start; the call "
                        L"equalizer will stay flat.");
                }
            }
            else
            {
                audioLevels_.StopMicrophone();
            }

            // Button meanings change between media and call layouts; drop any
            // stale hover label so it cannot name the wrong action.
            hoveredControl_ = core::IslandControl::None;

            if (isCallSession_)
            {
                // Seed mute/deafen from Discord's last UI Automation read so
                // the first call frame already matches the client instead of
                // waiting for the next polling refresh.
                const media::DiscordVoiceState discordState =
                    discordCallControl_.State();
                if (discordState.valid &&
                    discordState.connected &&
                    currentVoice_.appDisplayName == L"Discord")
                {
                    callMicMuted_ =
                        discordState.muted || discordState.deafened;
                    callDeafened_ = discordState.deafened;
                }
            }
        }
        if (!isCallSession_)
        {
            callMicMuted_ = false;
            callDeafened_ = false;
        }

        core::IslandMode nextMode = mode_;
        if (!mediaActive)
        {
            // Nothing is actively playing (no session, paused, or stopped):
            // the island returns to the idle clock. An open idle panel is
            // the exception — it stays until the user closes it or media
            // starts playing.
            nextMode = mode_ == core::IslandMode::IdlePanel
                ? core::IslandMode::IdlePanel
                : core::IslandMode::Idle;
        }
        else if (mode_ == core::IslandMode::Idle ||
            mode_ == core::IslandMode::IdlePanel)
        {
            nextMode = core::IslandMode::Compact;
        }

        const bool modeChanged = nextMode != mode_;
        if (modeChanged)
        {
            BeginModeTransition(nextMode);
        }
        else
        {
            if (trackChanged && mode_ != core::IslandMode::IdlePanel)
            {
                trackTransitionActive_ = true;
                trackTransitionStart_ = now;
                UpdateAnimationTimer();
            }

            if (playingChanged && mode_ != core::IslandMode::IdlePanel)
            {
                iconTransitionActive_ = true;
                iconTransitionStart_ = now;
                UpdateAnimationTimer();
            }
        }

        return mediaChanged || sessionChanged || modeChanged || artworkChanged ||
            trackChanged || playingChanged || callSessionChanged;
    }

    void WindowManager::UpdateProgressTimer()
    {
        if (hwnd_ == nullptr || ::IsWindow(hwnd_) == FALSE)
        {
            return;
        }

        const bool needed =
            ((hasMediaSession_ && media_.isPlaying) || syntheticCall_) &&
            mode_ == core::IslandMode::Expanded;

        if (needed == progressTimerActive_)
        {
            return;
        }

        if (needed)
        {
            if (::SetTimer(hwnd_, kProgressTimerId, 1000, nullptr) == 0)
            {
                LogLastError(L"SetTimer failed for the progress timer.");
                return;
            }

            progressTimerActive_ = true;
            utils::Logger::Instance().Info(L"Progress timer started.");
        }
        else
        {
            ::KillTimer(hwnd_, kProgressTimerId);
            progressTimerActive_ = false;
            utils::Logger::Instance().Info(L"Progress timer stopped.");
        }
    }

    void WindowManager::StopProgressTimer()
    {
        if (progressTimerActive_ && hwnd_ != nullptr)
        {
            ::KillTimer(hwnd_, kProgressTimerId);
        }

        progressTimerActive_ = false;
    }

    void WindowManager::UpdateClockTimer()
    {
        if (hwnd_ == nullptr || ::IsWindow(hwnd_) == FALSE)
        {
            return;
        }

        const bool needed =
            (mode_ == core::IslandMode::Idle ||
                mode_ == core::IslandMode::IdlePanel) &&
            !modeTransitionActive_;

        if (needed == clockTimerActive_)
        {
            return;
        }

        if (needed)
        {
            if (::SetTimer(hwnd_, kClockTimerId, kClockTimerIntervalMs, nullptr) == 0)
            {
                LogLastError(L"SetTimer failed for the idle clock timer.");
                return;
            }

            clockTimerActive_ = true;
            lastClockMinute_ = CurrentClockMinute();
        }
        else
        {
            ::KillTimer(hwnd_, kClockTimerId);
            clockTimerActive_ = false;
        }
    }

    void WindowManager::StopClockTimer()
    {
        if (clockTimerActive_ && hwnd_ != nullptr)
        {
            ::KillTimer(hwnd_, kClockTimerId);
        }

        clockTimerActive_ = false;
    }

    void WindowManager::UpdateCallStateTimer()
    {
        if (hwnd_ == nullptr || ::IsWindow(hwnd_) == FALSE)
        {
            return;
        }

        const bool callActive =
            syntheticCall_ && currentVoice_.appDisplayName == L"Discord";
        const UINT interval = callActive
            ? kDiscordStateIntervalMs
            : kDiscordIdleIntervalMs;

        if (callStateTimerActive_ && callStateIntervalMs_ == interval)
        {
            return;
        }

        if (callStateTimerActive_)
        {
            ::KillTimer(hwnd_, kDiscordStateTimerId);
            callStateTimerActive_ = false;
        }

        if (::SetTimer(
                hwnd_,
                kDiscordStateTimerId,
                interval,
                nullptr) == 0)
        {
            LogLastError(L"SetTimer failed for the Discord state timer.");
            return;
        }

        callStateTimerActive_ = true;
        callStateIntervalMs_ = interval;

        // Read Discord's authoritative call state right away instead of
        // waiting for the first polling tick. This also discovers a silent
        // call that produces no audio session to detect.
        discordCallControl_.RequestRefresh();
    }

    void WindowManager::StopCallStateTimer()
    {
        if (callStateTimerActive_ && hwnd_ != nullptr)
        {
            ::KillTimer(hwnd_, kDiscordStateTimerId);
        }

        callStateTimerActive_ = false;
        callStateIntervalMs_ = 0;
    }

    HMONITOR WindowManager::SelectTargetMonitor() const
    {
        if (targetMonitor_ != nullptr)
        {
            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            if (::GetMonitorInfoW(targetMonitor_, &monitorInfo) != FALSE)
            {
                return targetMonitor_;
            }
        }

        POINT cursor{};
        if (::GetCursorPos(&cursor) != FALSE)
        {
            const HMONITOR monitor = ::MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
            if (monitor != nullptr)
            {
                return monitor;
            }
        }

        return ::MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY);
    }

    UINT WindowManager::DpiForMonitor(HMONITOR monitor) noexcept
    {
        UINT dpiX = USER_DEFAULT_SCREEN_DPI;
        UINT dpiY = USER_DEFAULT_SCREEN_DPI;

        if (monitor != nullptr &&
            ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY) == S_OK)
        {
            return dpiX == 0 ? USER_DEFAULT_SCREEN_DPI : dpiX;
        }

        const UINT systemDpi = ::GetDpiForSystem();
        return systemDpi == 0 ? USER_DEFAULT_SCREEN_DPI : systemDpi;
    }

    void WindowManager::AddTrayIcon()
    {
        if (trayIconAdded_ || hwnd_ == nullptr)
        {
            return;
        }

        NOTIFYICONDATAW iconData{};
        iconData.cbSize = sizeof(iconData);
        iconData.hWnd = hwnd_;
        iconData.uID = kTrayIconId;
        iconData.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        iconData.uCallbackMessage = kTrayCallbackMessage;
        iconData.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
        ::wcsncpy_s(iconData.szTip, config::kTrayTooltip, _TRUNCATE);

        if (::Shell_NotifyIconW(NIM_ADD, &iconData) == FALSE)
        {
            LogLastError(L"Shell_NotifyIconW(NIM_ADD) failed.");
            return;
        }

        trayIconAdded_ = true;
        utils::Logger::Instance().Info(L"Tray icon added.");
    }

    void WindowManager::RemoveTrayIcon()
    {
        if (!trayIconAdded_ || hwnd_ == nullptr)
        {
            return;
        }

        NOTIFYICONDATAW iconData{};
        iconData.cbSize = sizeof(iconData);
        iconData.hWnd = hwnd_;
        iconData.uID = kTrayIconId;

        ::Shell_NotifyIconW(NIM_DELETE, &iconData);
        trayIconAdded_ = false;
    }

    void WindowManager::ShowTrayMenu()
    {
        if (hwnd_ == nullptr)
        {
            return;
        }

        POINT cursor{};
        if (::GetCursorPos(&cursor) == FALSE)
        {
            LogLastError(L"GetCursorPos failed.");
            return;
        }

        const HMENU menu = ::CreatePopupMenu();
        if (menu == nullptr)
        {
            LogLastError(L"CreatePopupMenu failed.");
            return;
        }

        ::AppendMenuW(
            menu,
            MF_STRING | static_cast<UINT>(mode_ == core::IslandMode::Idle ? MF_CHECKED : 0U),
            kPreviewIdleCommand,
            L"Preview: Idle");
        ::AppendMenuW(
            menu,
            MF_STRING | static_cast<UINT>(mode_ == core::IslandMode::Compact ? MF_CHECKED : 0U),
            kPreviewCompactCommand,
            L"Preview: Compact");
        ::AppendMenuW(
            menu,
            MF_STRING | static_cast<UINT>(mode_ == core::IslandMode::Expanded ? MF_CHECKED : 0U),
            kPreviewExpandedCommand,
            L"Preview: Expanded");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(
            menu,
            MF_STRING | static_cast<UINT>(IsAutostartEnabled() ? MF_CHECKED : 0U),
            kAutostartCommand,
            L"Start with Windows");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(menu, MF_STRING, kTrayExitCommand, L"Exit Aether Island");

        const HWND previousForeground = ::GetForegroundWindow();
        if (::SetForegroundWindow(hwnd_) == FALSE)
        {
            utils::Logger::Instance().Warning(
                L"SetForegroundWindow failed before opening the tray menu.");
        }

        const UINT command = ::TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_WORKAREA,
            cursor.x,
            cursor.y,
            0,
            hwnd_,
            nullptr);

        ::DestroyMenu(menu);
        ::PostMessageW(hwnd_, WM_NULL, 0, 0);

        if (previousForeground != nullptr && ::IsWindow(previousForeground) != FALSE)
        {
            ::SetForegroundWindow(previousForeground);
        }

        HandleTrayCommand(command);
    }

    void WindowManager::HandleTrayCommand(UINT command)
    {
        switch (command)
        {
        case kTrayExitCommand:
            ::DestroyWindow(hwnd_);
            break;

        case kPreviewIdleCommand:
            SetMode(core::IslandMode::Idle);
            break;

        case kPreviewCompactCommand:
            SetMode(core::IslandMode::Compact);
            break;

        case kPreviewExpandedCommand:
            SetMode(core::IslandMode::Expanded);
            break;

        case kAutostartCommand:
        {
            const bool enabled = !IsAutostartEnabled();
            if (SetAutostartEnabled(enabled))
            {
                utils::Logger::Instance().Info(enabled
                    ? L"Autostart with Windows enabled."
                    : L"Autostart with Windows disabled.");
            }
            else
            {
                LogLastError(L"Updating the autostart registry entry failed.");
            }
            break;
        }

        default:
            break;
        }
    }
}
