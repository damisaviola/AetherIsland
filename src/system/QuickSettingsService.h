#pragma once

#include <windows.h>

#include <memory>

namespace aether::system
{
    // Snapshot of the quick-toggle states shown in the idle panel. Radio
    // states are read back from Windows after every change, so the panel
    // never displays a state the system has not adopted yet.
    struct QuickSettingsState
    {
        bool wifiAvailable{ false };
        bool wifiOn{ false };
        bool bluetoothAvailable{ false };
        bool bluetoothOn{ false };
        bool airplaneAvailable{ false };
        bool airplaneOn{ false };
        bool darkTheme{ false };
        // Master volume (0..1 scalar) and display brightness (0..100).
        // Brightness stays -1 until a successful read; the available flags
        // tell the panel whether each slider is functional on this machine.
        float volume{ 0.0f };
        bool volumeAvailable{ false };
        bool volumeMuted{ false };
        int brightness{ -1 };
        bool brightnessAvailable{ false };
    };

    namespace detail
    {
        struct QuickSettingsImpl;
    }

    // Reason carried in the notify message's wParam so the window can react
    // without always paying for a full radio re-enumeration.
    enum class QuickSettingsNotify : WPARAM
    {
        General = 0,
        Volume = 1,
        Brightness = 2,
        Radio = 3
    };

    // Owns the Wi-Fi / Bluetooth / Airplane radios (WinRT) and the Windows
    // light/dark theme preference (registry). All radio enumeration and
    // toggling runs as fire-and-forget coroutines resumed on the caller's
    // STA UI thread, so a slow radio call never blocks island input or
    // animation. RadioStateChanged events and completed operations post
    // the registered window message when the published state changes.
    class QuickSettingsService final
    {
    public:
        QuickSettingsService();
        ~QuickSettingsService();

        QuickSettingsService(const QuickSettingsService&) = delete;
        QuickSettingsService& operator=(const QuickSettingsService&) = delete;
        QuickSettingsService(QuickSettingsService&&) = delete;
        QuickSettingsService& operator=(QuickSettingsService&&) = delete;

        // Starts listening. Returns false when the radios API is entirely
        // unavailable; the panel then still offers the theme toggle.
        bool Initialize(HWND notifyWindow, UINT notifyMessage);

        // Revokes radio events and drops the notify target. Safe to call
        // more than once, and safe while an async operation is in flight
        // (operations hold their own reference to the implementation).
        void Shutdown();

        [[nodiscard]] QuickSettingsState State() const noexcept;

        // Fire-and-forget refresh of every radio + the theme preference.
        void RequestRefresh();

        // Cheap synchronous refresh of the two values that lack a reliable
        // notification (volume has a callback, brightness is polled by the
        // worker). Never touches the radios, so it can run on every notify.
        void ApplyLiveChanges();

        // Enables/disables the worker's periodic brightness readback. The
        // island turns this on only while the idle or compact pill is
        // visible, keeping WMI polling out of the way everywhere else.
        void SetBrightnessMonitoring(bool enabled);

        // Each toggle returns false when the radio is unavailable or an
        // operation is already in flight. The theme toggle is synchronous
        // (two small registry writes) and reports success directly.
        bool ToggleWifi();
        bool ToggleBluetooth();
        bool ToggleAirplane();
        bool ToggleDarkTheme();

        // Master volume through WASAPI. SetVolume applies immediately (the
        // endpoint call is a fast local IPC) and only updates the cached
        // state — callers render from it right away, so dragging feels
        // lag-free. Returns false when no endpoint is available.
        bool SetVolume(float value);
        bool ToggleMute();

        // Display brightness through WMI (internal panels and DDC/CI
        // monitors). Non-forced calls are throttled to one hardware write
        // per 40 ms so a drag stays smooth; call with force=true on release
        // to apply the final value immediately.
        bool SetBrightness(int percent, bool force = false);

    private:
        std::shared_ptr<detail::QuickSettingsImpl> impl_;
    };
}
