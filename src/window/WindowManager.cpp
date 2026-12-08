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

namespace
{
    constexpr UINT kTrayIconId = 1;
    constexpr UINT kTrayCallbackMessage = WM_APP + 1;
    constexpr UINT kMediaUpdatedMessage = WM_APP + 2;
    constexpr UINT_PTR kProgressTimerId = 1;
    constexpr UINT_PTR kAnimationTimerId = 2;
    constexpr UINT_PTR kClockTimerId = 3;
    constexpr UINT kClockTimerIntervalMs = 1000;
    constexpr UINT kAnimationTimerIntervalMs = 16;
    constexpr ULONGLONG kModeTransitionMs = 300;
    constexpr ULONGLONG kTrackTransitionMs = 220;
    constexpr ULONGLONG kIconTransitionMs = 180;
    constexpr ULONGLONG kHoverTransitionMs = 120;
    constexpr ULONGLONG kWaveformFrameMs = 50;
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

    void SendDiscordMuteShortcut()
    {
        INPUT inputs[6]{};
        const auto key = [&inputs](std::size_t index, WORD virtualKey, bool keyUp) {
            inputs[index].type = INPUT_KEYBOARD;
            inputs[index].ki.wVk = virtualKey;
            inputs[index].ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
        };

        key(0, VK_CONTROL, false);
        key(1, VK_SHIFT, false);
        key(2, 'M', false);
        key(3, 'M', true);
        key(4, VK_SHIFT, true);
        key(5, VK_CONTROL, true);
        ::SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT));
    }

    void SendDiscordDeafenShortcut()
    {
        INPUT inputs[6]{};
        const auto key = [&inputs](std::size_t index, WORD virtualKey, bool keyUp) {
            inputs[index].type = INPUT_KEYBOARD;
            inputs[index].ki.wVk = virtualKey;
            inputs[index].ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
        };

        key(0, VK_CONTROL, false);
        key(1, VK_SHIFT, false);
        key(2, 'D', false);
        key(3, 'D', true);
        key(4, VK_SHIFT, true);
        key(5, VK_CONTROL, true);
        ::SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT));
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

    float EaseInOutCubic(float value) noexcept
    {
        const float t = Clamp01(value);
        if (t < 0.5f)
        {
            return 4.0f * t * t * t;
        }

        const float shifted = -2.0f * t + 2.0f;
        return 1.0f - (shifted * shifted * shifted) / 2.0f;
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
        return result;
    }
}

namespace aether::window
{
    WindowManager::~WindowManager()
    {
        StopClockTimer();
        StopAnimationTimer();
        StopProgressTimer();
        voiceService_.Stop();
        audioLevels_.Stop();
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
            StopProgressTimer();
            voiceService_.Stop();
            audioLevels_.Stop();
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

            const bool inside = ::PtInRect(&capsuleRect_, clientPoint) != FALSE;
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
            UpdateAnimationTimer();
            return 0;

        case WM_CAPTURECHANGED:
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

            if (wParam == kAnimationTimerId)
            {
                OnAnimationTimer();
                return 0;
            }

            if (wParam == kClockTimerId)
            {
                lastClockMinute_ = CurrentClockMinute();
                if (!UpdateIsland())
                {
                    utils::Logger::Instance().Error(
                        L"Failed to update the idle clock.");
                }
                UpdateClockTimer();
                return 0;
            }
            return ::DefWindowProcW(window, message, wParam, lParam);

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

        if (!surface_.Present(hwnd_, surfaceX, surfaceY))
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

        if (mode_ == core::IslandMode::Expanded)
        {
            previousButtonRect_ = ToClientRect(layout_.previousButton, dpi, surfaceMarginPx);
            playPauseButtonRect_ = ToClientRect(layout_.playPauseButton, dpi, surfaceMarginPx);
            nextButtonRect_ = ToClientRect(layout_.nextButton, dpi, surfaceMarginPx);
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
        modeTransitionStart_ = now;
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

        const float progress = EaseInOutCubic(
            static_cast<float>(elapsed) / static_cast<float>(kModeTransitionMs));
        return LerpLayout(transitionFrom_, transitionTo_, progress);
    }

    core::IslandAnimationParams WindowManager::CurrentAnimationParams(ULONGLONG now) const
    {
        core::IslandAnimationParams params;
        params.hoverAmount = hoverAmount_;
        params.idlePhaseSeconds = static_cast<float>(now) / 1000.0f;
        params.callMode = isCallSession_;
        params.callMuted = callMicMuted_;
        params.callDeafened = callDeafened_;

        if (modeTransitionActive_)
        {
            const ULONGLONG elapsed = now - modeTransitionStart_;
            if (elapsed < kModeTransitionMs)
            {
                const float eased = EaseInOutCubic(
                    static_cast<float>(elapsed) / static_cast<float>(kModeTransitionMs));
                params.contentOpacity = 0.35f + 0.65f * eased;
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
            const media::AudioLevels levels = audioLevels_.Snapshot();
            if (levels.valid)
            {
                params.waveformReal = true;
                params.waveformLevels = levels.values;
            }
            else
            {
                params.waveformAnimated = true;
                params.waveformPhaseSeconds = static_cast<float>(now) / 1000.0f;
            }
        }

        return params;
    }

    bool WindowManager::WaveformAnimationNeeded() const
    {
        return ((hasMediaSession_ && media_.isPlaying) || syntheticCall_) &&
            (mode_ == core::IslandMode::Compact ||
                mode_ == core::IslandMode::Expanded) &&
            !modeTransitionActive_;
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

        if (needed)
        {
            if (::SetTimer(hwnd_, kAnimationTimerId, kAnimationTimerIntervalMs, nullptr) == 0)
            {
                LogLastError(L"SetTimer failed for the animation timer.");
                return;
            }

            animationTimerActive_ = true;
            lastAnimationTick_ = ::GetTickCount64();
        }
        else
        {
            ::KillTimer(hwnd_, kAnimationTimerId);
            animationTimerActive_ = false;
        }
    }

    void WindowManager::StopAnimationTimer()
    {
        if (animationTimerActive_ && hwnd_ != nullptr)
        {
            ::KillTimer(hwnd_, kAnimationTimerId);
        }

        animationTimerActive_ = false;
    }

    void WindowManager::OnAnimationTimer()
    {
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
            // Pressing the idle island never opens media by itself; media
            // appears only while something is actually playing.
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
                    SendDiscordDeafenShortcut();
                    callDeafened_ = !callDeafened_;
                    if (callDeafened_)
                    {
                        // Deafening also silences the microphone in Discord.
                        callMicMuted_ = true;
                    }

                    utils::Logger::Instance().Info(
                        L"Deafen shortcut sent to Discord (Ctrl+Shift+D).");
                    if (!UpdateIsland())
                    {
                        utils::Logger::Instance().Error(
                            L"Failed to update the island after deafen toggle.");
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
                    SendDiscordMuteShortcut();
                    callMicMuted_ = !callMicMuted_;
                    utils::Logger::Instance().Info(
                        L"Microphone shortcut sent to Discord (Ctrl+Shift+M).");
                    if (!UpdateIsland())
                    {
                        utils::Logger::Instance().Error(
                            L"Failed to update the island after microphone toggle.");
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
                utils::Logger::Instance().Warning(
                    L"Ending the detected voice call from the island is not supported.");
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
    }

    bool WindowManager::ApplyMediaSnapshot()
    {
        const ULONGLONG now = ::GetTickCount64();
        const media::MediaSnapshot snapshot = mediaService_.Snapshot();
        currentVoice_ = voiceService_.Snapshot();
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
        isCallSession_ = (snapshot.hasSession && snapshot.isCall) || syntheticCall_;
        if (!isCallSession_)
        {
            callMicMuted_ = false;
            callDeafened_ = false;
        }

        core::IslandMode nextMode = mode_;
        if (!mediaActive)
        {
            // Nothing is actively playing (no session, paused, or stopped):
            // the island returns to the idle clock.
            nextMode = core::IslandMode::Idle;
        }
        else if (mode_ == core::IslandMode::Idle)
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
            if (trackChanged)
            {
                trackTransitionActive_ = true;
                trackTransitionStart_ = now;
                UpdateAnimationTimer();
            }

            if (playingChanged)
            {
                iconTransitionActive_ = true;
                iconTransitionStart_ = now;
                UpdateAnimationTimer();
            }
        }

        return mediaChanged || sessionChanged || modeChanged || artworkChanged ||
            trackChanged || playingChanged;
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
            mode_ == core::IslandMode::Idle && !modeTransitionActive_;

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
