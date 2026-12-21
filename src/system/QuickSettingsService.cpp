#include "system/QuickSettingsService.h"

#include <objbase.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/base.h>

#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "utils/Logger.h"

namespace
{
    using Radio = winrt::Windows::Devices::Radios::Radio;
    using RadioKind = winrt::Windows::Devices::Radios::RadioKind;
    using RadioState = winrt::Windows::Devices::Radios::RadioState;

    constexpr wchar_t kPersonalizeKey[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

    // While the idle or compact pill is visible the worker re-reads
    // brightness this often (on its own thread) so external FN/slider
    // changes surface quickly without ever touching the UI thread.
    constexpr ULONGLONG kBrightnessPollMs = 300;

    bool ReadDarkTheme()
    {
        DWORD lightTheme = 1;
        DWORD bytes = sizeof(lightTheme);
        const LSTATUS result = ::RegGetValueW(
            HKEY_CURRENT_USER,
            kPersonalizeKey,
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &lightTheme,
            &bytes);
        if (result != ERROR_SUCCESS)
        {
            return false;
        }

        return lightTheme == 0;
    }

    bool WriteDarkTheme(bool dark)
    {
        HKEY key = nullptr;
        const LSTATUS openResult = ::RegOpenKeyExW(
            HKEY_CURRENT_USER,
            kPersonalizeKey,
            0,
            KEY_SET_VALUE,
            &key);
        if (openResult != ERROR_SUCCESS)
        {
            return false;
        }

        const DWORD lightTheme = dark ? 0 : 1;
        ::RegSetValueExW(
            key,
            L"AppsUseLightTheme",
            0,
            REG_DWORD,
            reinterpret_cast<const BYTE*>(&lightTheme),
            sizeof(lightTheme));
        ::RegSetValueExW(
            key,
            L"SystemUsesLightTheme",
            0,
            REG_DWORD,
            reinterpret_cast<const BYTE*>(&lightTheme),
            sizeof(lightTheme));
        ::RegCloseKey(key);

        // Ask running apps (and the shell/taskbar) to re-read the theme.
        // Posted instead of sent so a slow window cannot stall the click.
        ::PostMessageW(
            HWND_BROADCAST,
            WM_SETTINGCHANGE,
            0,
            reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
        return true;
    }

    void LogRadioError(const wchar_t* context, const winrt::hresult_error& error)
    {
        wchar_t code[16]{};
        ::swprintf_s(
            code,
            L"%08X",
            static_cast<unsigned int>(error.code().value));
        aether::utils::Logger::Instance().Warning(
            std::wstring(context) + L"0x" + code);
    }

    std::wstring FormatHResult(HRESULT result)
    {
        wchar_t code[16]{};
        ::swprintf_s(code, L"%08X", static_cast<unsigned int>(result));
        return std::wstring(code);
    }
}

namespace aether::system::detail
{
    struct QuickSettingsImpl
    {
        std::atomic<HWND> notifyWindow{ nullptr };
        UINT notifyMessage{ 0 };
        QuickSettingsState state{};
        unsigned publishedBits{ 0 };
        bool refreshBusy{ false };
        bool toggleBusy{ false };
        bool accessRequested{ false };

        // Windows may enumerate several radios of the same kind (e.g. the
        // physical Wi-Fi adapter plus a Wi-Fi Direct virtual one), so every
        // kind keeps a list and toggles drive all of them together.
        std::vector<Radio> wifiRadios{};
        std::vector<Radio> bluetoothRadios{};
        std::vector<Radio> mobileBroadbandRadios{};
        std::vector<winrt::event_token> wifiTokens{};
        std::vector<winrt::event_token> bluetoothTokens{};
        std::vector<winrt::event_token> mobileBroadbandTokens{};

        // Volume (WASAPI endpoint) plumbing. Brightness WMI lives strictly on
        // the dedicated worker thread so the UI STA thread never blocks on a
        // synchronous DCOM round-trip.
        Microsoft::WRL::ComPtr<IAudioEndpointVolume> volumeEndpoint{};
        Microsoft::WRL::ComPtr<IAudioEndpointVolumeCallback> volumeCallback{};
        bool volumeInitAttempted{ false };
        int lastPublishedVolumePercent{ -1 };
        bool lastPublishedMuted{ false };
        int lastPublishedBrightness{ -999 };

        // Brightness writes run on a dedicated worker thread: WMI calls are
        // synchronous DCOM round-trips (10+ ms) and must not block the UI
        // thread during a drag — and COM forbids outgoing calls from
        // input-synchronous message handlers outright. The UI thread only
        // stores the newest requested value; the worker applies it,
        // throttled, and the next refresh reads the truth back.
        std::thread brightnessWorker{};
        std::mutex brightnessMutex{};
        std::condition_variable brightnessCondVar{};
        int pendingBrightness{ -1 };
        bool pendingBrightnessForce{ false };
        bool brightnessStop{ false };

        // Periodic readback for external brightness changes (FN keys, the
        // Windows slider). Written by the worker, read by the UI thread.
        std::atomic<int> observedBrightness{ -1 };
        std::atomic_bool brightnessEverRead{ false };
        std::atomic_bool brightnessMonitoring{ false };

        [[nodiscard]] static unsigned Pack(const QuickSettingsState& value) noexcept
        {
            unsigned packed = 0;
            if (value.wifiAvailable) packed |= 1u << 0;
            if (value.wifiOn) packed |= 1u << 1;
            if (value.bluetoothAvailable) packed |= 1u << 2;
            if (value.bluetoothOn) packed |= 1u << 3;
            if (value.airplaneAvailable) packed |= 1u << 4;
            if (value.airplaneOn) packed |= 1u << 5;
            if (value.darkTheme) packed |= 1u << 6;
            return packed;
        }

        void PostNotify(QuickSettingsNotify reason) noexcept
        {
            const HWND window = notifyWindow.load(std::memory_order_acquire);
            if (window != nullptr &&
                notifyMessage != 0 &&
                ::IsWindow(window) != FALSE)
            {
                ::PostMessageW(
                    window,
                    notifyMessage,
                    static_cast<WPARAM>(reason),
                    0);
            }
        }

        void PublishIfChanged() noexcept
        {
            const unsigned packed = Pack(state);
            const int volumePercent = state.volumeAvailable
                ? static_cast<int>(std::lround(state.volume * 100.0f))
                : -1;
            const bool changed =
                packed != publishedBits ||
                volumePercent != lastPublishedVolumePercent ||
                state.volumeMuted != lastPublishedMuted ||
                state.brightness != lastPublishedBrightness;
            if (changed)
            {
                publishedBits = packed;
                lastPublishedVolumePercent = volumePercent;
                lastPublishedMuted = state.volumeMuted;
                lastPublishedBrightness = state.brightness;
                PostNotify(QuickSettingsNotify::General);
            }
        }
    };
}

namespace aether::system
{
    namespace
    {
        using Impl = detail::QuickSettingsImpl;

        enum class RadioSlot
        {
            Wifi,
            Bluetooth,
            Airplane
        };

        void SubscribeRadio(
            const std::shared_ptr<Impl>& impl,
            const Radio& radio,
            winrt::event_token& token)
        {
            const std::weak_ptr<Impl> weak = impl;
            token = radio.StateChanged(
                [weak](Radio const&, winrt::Windows::Foundation::IInspectable const&)
                {
                    if (const auto locked = weak.lock())
                    {
                        locked->PostNotify(QuickSettingsNotify::Radio);
                    }
                });
        }

        void RevokeRadio(const Radio& radio, winrt::event_token& token)
        {
            if (radio && token)
            {
                try
                {
                    radio.StateChanged(token);
                }
                catch (...)
                {
                }
                token = {};
            }
        }

        void RevokeAll(
            std::vector<Radio>& radios,
            std::vector<winrt::event_token>& tokens)
        {
            const std::size_t count = std::min(radios.size(), tokens.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                RevokeRadio(radios[index], tokens[index]);
            }
            radios.clear();
            tokens.clear();
        }

        // Posts (never touches COM state) when the system volume changes
        // outside the panel, e.g. via FN keys or the taskbar slider. The
        // callback can arrive on an audio thread, hence only a weak_ptr
        // lock + PostMessage here.
        class VolumeCallback final : public IAudioEndpointVolumeCallback
        {
        public:
            explicit VolumeCallback(std::weak_ptr<Impl> impl)
                : impl_(std::move(impl))
            {
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** output) override
            {
                if (output == nullptr)
                {
                    return E_POINTER;
                }

                if (iid == IID_IUnknown ||
                    iid == __uuidof(IAudioEndpointVolumeCallback))
                {
                    *output = static_cast<IAudioEndpointVolumeCallback*>(this);
                    AddRef();
                    return S_OK;
                }

                *output = nullptr;
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override
            {
                return static_cast<ULONG>(++refCount_);
            }

            ULONG STDMETHODCALLTYPE Release() override
            {
                const ULONG count = static_cast<ULONG>(--refCount_);
                if (count == 0)
                {
                    delete this;
                }
                return count;
            }

            HRESULT STDMETHODCALLTYPE OnNotify(
                AUDIO_VOLUME_NOTIFICATION_DATA*) override
            {
                if (const auto locked = impl_.lock())
                {
                    locked->PostNotify(QuickSettingsNotify::Volume);
                }
                return S_OK;
            }

        private:
            ~VolumeCallback() = default;

            std::weak_ptr<Impl> impl_;
            std::atomic<long> refCount_{ 1 };
        };

        IAudioEndpointVolume* EnsureVolumeEndpoint(const std::shared_ptr<Impl>& impl)
        {
            if (impl->volumeEndpoint)
            {
                return impl->volumeEndpoint.Get();
            }
            if (impl->volumeInitAttempted)
            {
                return nullptr;
            }
            impl->volumeInitAttempted = true;

            Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
            if (FAILED(::CoCreateInstance(
                    __uuidof(MMDeviceEnumerator),
                    nullptr,
                    CLSCTX_INPROC_SERVER,
                    __uuidof(IMMDeviceEnumerator),
                    reinterpret_cast<void**>(enumerator.GetAddressOf()))))
            {
                return nullptr;
            }

            Microsoft::WRL::ComPtr<IMMDevice> device;
            if (FAILED(enumerator->GetDefaultAudioEndpoint(
                    eRender, eMultimedia, device.GetAddressOf())))
            {
                return nullptr;
            }

            void* rawEndpoint = nullptr;
            if (FAILED(device->Activate(
                    __uuidof(IAudioEndpointVolume),
                    CLSCTX_INPROC_SERVER,
                    nullptr,
                    &rawEndpoint)))
            {
                return nullptr;
            }
            impl->volumeEndpoint.Attach(
                static_cast<IAudioEndpointVolume*>(rawEndpoint));

            Microsoft::WRL::ComPtr<IAudioEndpointVolumeCallback> callback =
                new VolumeCallback(impl);
            if (SUCCEEDED(impl->volumeEndpoint->RegisterControlChangeNotify(
                    callback.Get())))
            {
                impl->volumeCallback = callback;
            }

            return impl->volumeEndpoint.Get();
        }

        void ReadVolumeInto(const std::shared_ptr<Impl>& impl, QuickSettingsState& next)
        {
            IAudioEndpointVolume* endpoint = EnsureVolumeEndpoint(impl);
            if (endpoint == nullptr)
            {
                next.volumeAvailable = false;
                return;
            }

            float level = 0.0f;
            BOOL muted = FALSE;
            if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)) &&
                SUCCEEDED(endpoint->GetMute(&muted)))
            {
                next.volume = std::clamp(level, 0.0f, 1.0f);
                next.volumeMuted = muted != FALSE;
                next.volumeAvailable = true;
            }
            else
            {
                next.volumeAvailable = false;
            }
        }

        Microsoft::WRL::ComPtr<IWbemServices> ConnectWbemServices()
        {
            Microsoft::WRL::ComPtr<IWbemLocator> locator;
            if (FAILED(::CoCreateInstance(
                    CLSID_WbemLocator,
                    nullptr,
                    CLSCTX_INPROC_SERVER,
                    IID_IWbemLocator,
                    reinterpret_cast<void**>(locator.GetAddressOf()))))
            {
                return nullptr;
            }

            BSTR namespacePath = ::SysAllocString(L"ROOT\\WMI");
            Microsoft::WRL::ComPtr<IWbemServices> services;
            const HRESULT connectResult = locator->ConnectServer(
                namespacePath,
                nullptr,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                services.GetAddressOf());
            ::SysFreeString(namespacePath);
            if (FAILED(connectResult) || !services)
            {
                aether::utils::Logger::Instance().Warning(
                    L"WMI connect failed. HRESULT=0x" +
                    FormatHResult(connectResult));
                return nullptr;
            }

            ::CoSetProxyBlanket(
                services.Get(),
                RPC_C_AUTHN_WINNT,
                RPC_C_AUTHZ_NONE,
                nullptr,
                RPC_C_AUTHN_LEVEL_CALL,
                RPC_C_IMP_LEVEL_IMPERSONATE,
                nullptr,
                EOAC_NONE);
            return services;
        }

        int QueryBrightness(IWbemServices* services)
        {
            if (services == nullptr)
            {
                return -1;
            }

            BSTR language = ::SysAllocString(L"WQL");
            BSTR query = ::SysAllocString(
                L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
            Microsoft::WRL::ComPtr<IEnumWbemClassObject> enumerator;
            const HRESULT queryResult = services->ExecQuery(
                language,
                query,
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                nullptr,
                enumerator.GetAddressOf());
            ::SysFreeString(language);
            ::SysFreeString(query);
            if (FAILED(queryResult) || !enumerator)
            {
                return -1;
            }

            Microsoft::WRL::ComPtr<IWbemClassObject> instance;
            ULONG returned = 0;
            if (FAILED(enumerator->Next(WBEM_INFINITE, 1, instance.GetAddressOf(), &returned)) ||
                returned == 0)
            {
                return -1;
            }

            VARIANT value{};
            if (FAILED(instance->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)))
            {
                return -1;
            }

            int result = -1;
            if (value.vt == VT_UI1)
            {
                result = value.bVal;
            }
            else if (value.vt == VT_I1)
            {
                result = value.cVal;
            }
            else if (value.vt == VT_I4)
            {
                result = value.lVal;
            }
            ::VariantClear(&value);
            return std::clamp(result, -1, 100);
        }

        // Runs only on the brightness worker thread (its own MTA apartment
        // and WMI connection). Applies one value to the cached monitor
        // instance using parameters spawned from the method's
        // in-signature; failures are logged once per failure streak.
        bool ApplyBrightnessOnWorker(
            IWbemServices* services,
            IWbemClassObject* inSignature,
            const std::wstring& objectPath,
            int percent,
            bool& loggedFailure)
        {
            const auto logOnce = [&loggedFailure](const wchar_t* what, HRESULT result)
            {
                if (!loggedFailure)
                {
                    loggedFailure = true;
                    aether::utils::Logger::Instance().Warning(
                        std::wstring(what) + L" HRESULT=0x" + FormatHResult(result));
                }
            };

            Microsoft::WRL::ComPtr<IWbemClassObject> parameters;
            HRESULT result = inSignature->SpawnInstance(0, parameters.GetAddressOf());
            if (FAILED(result))
            {
                logOnce(L"WMI brightness: SpawnInstance failed.", result);
                return false;
            }

            VARIANT timeout{};
            timeout.vt = VT_I4;
            timeout.lVal = 0;
            result = parameters->Put(L"Timeout", 0, &timeout, 0);
            ::VariantClear(&timeout);
            if (FAILED(result))
            {
                logOnce(L"WMI brightness: Put(Timeout) failed.", result);
                return false;
            }

            VARIANT brightness{};
            brightness.vt = VT_UI1;
            brightness.bVal =
                static_cast<UCHAR>(std::clamp(percent, 0, 100));
            result = parameters->Put(L"Brightness", 0, &brightness, 0);
            ::VariantClear(&brightness);
            if (FAILED(result))
            {
                logOnce(L"WMI brightness: Put(Brightness) failed.", result);
                return false;
            }

            BSTR path = ::SysAllocString(objectPath.c_str());
            BSTR methodName = ::SysAllocString(L"WmiSetBrightness");
            result = services->ExecMethod(
                path,
                methodName,
                0,
                nullptr,
                parameters.Get(),
                nullptr,
                nullptr);
            ::SysFreeString(path);
            ::SysFreeString(methodName);
            if (FAILED(result))
            {
                logOnce(L"WMI brightness set failed.", result);
                return false;
            }
            return true;
        }

        // Worker loop: owns its WMI connection, waits for the newest queued
        // brightness value, applies it (throttled to one hardware write per
        // 40 ms unless forced), and repeats until shutdown. Running here
        // keeps WMI latency off the UI thread and avoids COM's ban on
        // outgoing calls from input-synchronous message handlers.
        void BrightnessWorkerMain(std::shared_ptr<Impl> impl)
        {
            const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool comInitialized = SUCCEEDED(comResult);
            if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
            {
                return;
            }

            Microsoft::WRL::ComPtr<IWbemServices> services = ConnectWbemServices();
            Microsoft::WRL::ComPtr<IWbemClassObject> methodsClass;
            Microsoft::WRL::ComPtr<IWbemClassObject> inSignature;
            std::wstring objectPath;
            if (services)
            {
                BSTR methodsPath = ::SysAllocString(L"WmiMonitorBrightnessMethods");
                const HRESULT getResult = services->GetObject(
                    methodsPath,
                    WBEM_FLAG_RETURN_WBEM_COMPLETE,
                    nullptr,
                    methodsClass.GetAddressOf(),
                    nullptr);
                ::SysFreeString(methodsPath);
                if (FAILED(getResult) || !methodsClass)
                {
                    aether::utils::Logger::Instance().Warning(
                        L"WMI brightness: GetObject(methods class) failed. HRESULT=0x" +
                        FormatHResult(getResult));
                    methodsClass.Reset();
                }
                else
                {
                    // In-parameter definition for WmiSetBrightness: spawning
                    // from the class itself would produce a plain instance
                    // without Timeout/Brightness properties.
                    Microsoft::WRL::ComPtr<IWbemClassObject> outSignature;
                    const HRESULT getMethodResult = methodsClass->GetMethod(
                        L"WmiSetBrightness",
                        0,
                        inSignature.GetAddressOf(),
                        outSignature.GetAddressOf());
                    if (FAILED(getMethodResult) || !inSignature)
                    {
                        aether::utils::Logger::Instance().Warning(
                            L"WMI brightness: GetMethod failed. HRESULT=0x" +
                            FormatHResult(getMethodResult));
                        inSignature.Reset();
                    }
                }
            }

            if (services && methodsClass)
            {
                // Resolve the first monitor instance path once (stable for
                // the session) â€” WmiSetBrightness is an instance method.
                BSTR language = ::SysAllocString(L"WQL");
                BSTR query =
                    ::SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods");
                Microsoft::WRL::ComPtr<IEnumWbemClassObject> enumerator;
                const HRESULT queryResult = services->ExecQuery(
                    language,
                    query,
                    WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                    nullptr,
                    enumerator.GetAddressOf());
                ::SysFreeString(language);
                ::SysFreeString(query);

                Microsoft::WRL::ComPtr<IWbemClassObject> instance;
                ULONG returned = 0;
                if (SUCCEEDED(queryResult) && enumerator &&
                    SUCCEEDED(enumerator->Next(
                        WBEM_INFINITE, 1, instance.GetAddressOf(), &returned)) &&
                    returned > 0)
                {
                    VARIANT pathValue{};
                    if (SUCCEEDED(instance->Get(
                            L"__PATH", 0, &pathValue, nullptr, nullptr)) &&
                        pathValue.vt == VT_BSTR &&
                        pathValue.bstrVal != nullptr)
                    {
                        objectPath = pathValue.bstrVal;
                    }
                    ::VariantClear(&pathValue);
                }

                if (objectPath.empty())
                {
                    aether::utils::Logger::Instance().Warning(
                        L"WMI brightness: no monitor instance path found.");
                }
            }

            ULONGLONG lastApplyTick = 0;
            ULONGLONG lastPollTick = 0;
            bool loggedFailure = false;
            bool wasMonitoring = false;
            int lastObserved = -1;

            // Seed brightness once on the worker so the UI thread never runs
            // a synchronous WMI query at startup or while IdlePanel is open.
            if (services)
            {
                const int initial = QueryBrightness(services.Get());
                if (initial >= 0)
                {
                    impl->observedBrightness.store(
                        initial, std::memory_order_release);
                    impl->brightnessEverRead.store(
                        true, std::memory_order_release);
                    lastObserved = initial;
                    impl->PostNotify(QuickSettingsNotify::General);
                }
            }

            while (true)
            {
                int value = -1;
                bool doPoll = false;
                {
                    std::unique_lock lock(impl->brightnessMutex);

                    if (!impl->brightnessMonitoring.load(std::memory_order_acquire) &&
                        impl->pendingBrightness < 0 &&
                        !impl->brightnessStop)
                    {
                        impl->brightnessCondVar.wait(lock, [&impl]()
                        {
                            return impl->brightnessStop ||
                                impl->pendingBrightness >= 0 ||
                                impl->brightnessMonitoring.load(
                                    std::memory_order_acquire);
                        });
                    }
                    if (impl->brightnessStop)
                    {
                        break;
                    }

                    const bool monitoring =
                        impl->brightnessMonitoring.load(std::memory_order_acquire);
                    if (monitoring != wasMonitoring)
                    {
                        if (monitoring)
                        {
                            // New monitoring period: treat the first read as a
                            // baseline, not as a change to announce.
                            lastObserved = -1;
                            lastPollTick = 0;
                        }
                        wasMonitoring = monitoring;
                    }

                    value = impl->pendingBrightness;
                    if (value >= 0)
                    {
                        const ULONGLONG now = ::GetTickCount64();
                        const bool force = impl->pendingBrightnessForce;
                        if (!force && lastApplyTick != 0 &&
                            now - lastApplyTick < 40)
                        {
                            // Let a drag coalesce: wait out the throttle, then
                            // apply only the newest queued value.
                            impl->brightnessCondVar.wait_for(
                                lock,
                                std::chrono::milliseconds(
                                    40 - (now - lastApplyTick)));
                            if (impl->brightnessStop)
                            {
                                break;
                            }
                            value = impl->pendingBrightness;
                        }

                        if (value >= 0)
                        {
                            impl->pendingBrightness = -1;
                            impl->pendingBrightnessForce = false;
                        }
                    }

                    if (value < 0 && monitoring)
                    {
                        const ULONGLONG now = ::GetTickCount64();
                        if (lastPollTick != 0 &&
                            now - lastPollTick < kBrightnessPollMs)
                        {
                            impl->brightnessCondVar.wait_for(
                                lock,
                                std::chrono::milliseconds(
                                    kBrightnessPollMs -
                                    (now - lastPollTick)));
                            if (impl->brightnessStop)
                            {
                                break;
                            }
                            // A write is more urgent than a readback; let the
                            // next pass apply it first.
                            if (impl->pendingBrightness >= 0 ||
                                !impl->brightnessMonitoring.load(
                                    std::memory_order_acquire))
                            {
                                continue;
                            }
                        }
                        doPoll = true;
                    }
                }

                if (value >= 0)
                {
                    bool applied = false;
                    if (services && inSignature && !objectPath.empty())
                    {
                        applied = ApplyBrightnessOnWorker(
                            services.Get(),
                            inSignature.Get(),
                            objectPath,
                            value,
                            loggedFailure);
                    }
                    lastApplyTick = ::GetTickCount64();
                    if (applied)
                    {
                        loggedFailure = false;
                        impl->observedBrightness.store(
                            value, std::memory_order_release);
                        lastObserved = value;
                    }
                    continue;
                }

                if (doPoll && services)
                {
                    const int observed = QueryBrightness(services.Get());
                    lastPollTick = ::GetTickCount64();
                    if (observed >= 0)
                    {
                        impl->observedBrightness.store(
                            observed, std::memory_order_release);
                        if (lastObserved >= 0 && observed != lastObserved)
                        {
                            impl->PostNotify(QuickSettingsNotify::Brightness);
                        }
                        lastObserved = observed;
                    }
                }
            }

            if (comInitialized)
            {
                ::CoUninitialize();
            }
        }
        winrt::fire_and_forget RefreshAsync(
            std::shared_ptr<Impl> impl)
        {
            if (!impl || impl->refreshBusy)
            {
                co_return;
            }

            impl->refreshBusy = true;
            try
            {
                if (!impl->accessRequested)
                {
                    impl->accessRequested = true;
                    const auto access = co_await Radio::RequestAccessAsync();
                    if (access != winrt::Windows::Devices::Radios::RadioAccessStatus::Allowed)
                    {
                        aether::utils::Logger::Instance().Warning(
                            L"Radios access was not granted; quick toggles may be unavailable.");
                    }
                }

                const auto radios = co_await Radio::GetRadiosAsync();

                QuickSettingsState next = impl->state;
                next.wifiAvailable = false;
                next.wifiOn = false;
                next.bluetoothAvailable = false;
                next.bluetoothOn = false;
                next.airplaneAvailable = false;
                next.airplaneOn = false;

                RevokeAll(impl->wifiRadios, impl->wifiTokens);
                RevokeAll(impl->bluetoothRadios, impl->bluetoothTokens);
                RevokeAll(impl->mobileBroadbandRadios, impl->mobileBroadbandTokens);

                bool mobileBroadbandAvailable = false;
                bool mobileBroadbandOn = false;
                for (const auto& radio : radios)
                {
                    switch (radio.Kind())
                    {
                    case RadioKind::WiFi:
                        next.wifiAvailable = true;
                        next.wifiOn = next.wifiOn || radio.State() == RadioState::On;
                        impl->wifiRadios.push_back(radio);
                        impl->wifiTokens.push_back({});
                        SubscribeRadio(impl, radio, impl->wifiTokens.back());
                        break;

                    case RadioKind::Bluetooth:
                        next.bluetoothAvailable = true;
                        next.bluetoothOn =
                            next.bluetoothOn || radio.State() == RadioState::On;
                        impl->bluetoothRadios.push_back(radio);
                        impl->bluetoothTokens.push_back({});
                        SubscribeRadio(impl, radio, impl->bluetoothTokens.back());
                        break;

                    case RadioKind::MobileBroadband:
                        mobileBroadbandAvailable = true;
                        mobileBroadbandOn =
                            mobileBroadbandOn || radio.State() == RadioState::On;
                        impl->mobileBroadbandRadios.push_back(radio);
                        impl->mobileBroadbandTokens.push_back({});
                        SubscribeRadio(
                            impl, radio, impl->mobileBroadbandTokens.back());
                        break;

                    default:
                        break;
                    }
                }

                // There is no physical airplane-mode radio in the Radios API:
                // airplane mode is the aggregate state where every present
                // radio (Wi-Fi, Bluetooth, mobile broadband) is off. Toggling
                // it drives all of those radios together (see below).
                next.airplaneAvailable =
                    next.wifiAvailable || next.bluetoothAvailable ||
                    mobileBroadbandAvailable;
                next.airplaneOn = next.airplaneAvailable &&
                    !(next.wifiAvailable && next.wifiOn) &&
                    !(next.bluetoothAvailable && next.bluetoothOn) &&
                    !(mobileBroadbandAvailable && mobileBroadbandOn);

                next.darkTheme = ReadDarkTheme();
                ReadVolumeInto(impl, next);
                const int observed =
                    impl->observedBrightness.load(std::memory_order_acquire);
                if (observed >= 0)
                {
                    next.brightness = observed;
                    next.brightnessAvailable = true;
                }
                impl->state = next;
                aether::utils::Logger::Instance().Info(
                    L"Quick settings refreshed: wifi=" +
                    std::wstring(next.wifiAvailable ? (next.wifiOn ? L"on" : L"off") : L"absent") +
                    L", bluetooth=" +
                    std::wstring(next.bluetoothAvailable ? (next.bluetoothOn ? L"on" : L"off") : L"absent") +
                    L", airplane=" +
                    std::wstring(next.airplaneAvailable ? (next.airplaneOn ? L"on" : L"off") : L"absent") +
                    L", dark=" + std::wstring(next.darkTheme ? L"on" : L"off") +
                    L", volume=" +
                    (next.volumeAvailable
                        ? std::to_wstring(
                              static_cast<int>(std::lround(next.volume * 100.0f))) + L"%"
                        : std::wstring(L"absent")) +
                    L", brightness=" +
                    (next.brightnessAvailable
                        ? std::to_wstring(next.brightness) + L"%"
                        : std::wstring(L"absent")) + L".");
            }
            catch (const winrt::hresult_error& error)
            {
                LogRadioError(L"Quick settings refresh failed. HRESULT=", error);
            }
            catch (...)
            {
                aether::utils::Logger::Instance().Warning(
                    L"Quick settings refresh failed with an unknown error.");
            }

            impl->refreshBusy = false;
            impl->PublishIfChanged();
        }

        winrt::fire_and_forget ToggleRadioAsync(
            std::shared_ptr<Impl> impl,
            RadioSlot slot,
            bool turnOn)
        {
            if (!impl || impl->toggleBusy)
            {
                co_return;
            }

            impl->toggleBusy = true;
            try
            {
                // Airplane mode has no radio of its own: drive every present
                // radio together. The other slots drive every radio of their
                // kind (Windows may list a physical and a virtual adapter).
                std::vector<Radio> targets;
                const wchar_t* label = L"radio";
                switch (slot)
                {
                case RadioSlot::Wifi:
                    targets = impl->wifiRadios;
                    label = L"Wi-Fi";
                    break;
                case RadioSlot::Bluetooth:
                    targets = impl->bluetoothRadios;
                    label = L"Bluetooth";
                    break;
                case RadioSlot::Airplane:
                    label = L"Airplane mode";
                    targets = impl->wifiRadios;
                    targets.insert(
                        targets.end(),
                        impl->bluetoothRadios.begin(),
                        impl->bluetoothRadios.end());
                    targets.insert(
                        targets.end(),
                        impl->mobileBroadbandRadios.begin(),
                        impl->mobileBroadbandRadios.end());
                    break;
                }

                if (targets.empty())
                {
                    aether::utils::Logger::Instance().Warning(
                        std::wstring(L"Toggling ") + label +
                        L" skipped: no radio available.");
                }

                for (const Radio& radio : targets)
                {
                    if (!radio)
                    {
                        continue;
                    }

                    const auto status = co_await radio.SetStateAsync(
                        turnOn ? RadioState::On : RadioState::Off);
                    aether::utils::Logger::Instance().Info(
                        std::wstring(L"Toggled ") + label +
                        L" radio to " + (turnOn ? L"On" : L"Off") +
                        L" (status=" +
                        std::to_wstring(static_cast<int>(status)) +
                        L", stateAfter=" +
                        std::to_wstring(static_cast<int>(radio.State())) + L").");
                    if (status != winrt::Windows::Devices::Radios::RadioAccessStatus::Allowed)
                    {
                        aether::utils::Logger::Instance().Warning(
                            std::wstring(L"Toggling ") + label +
                            L" was not allowed by Windows.");
                    }
                }
            }
            catch (const winrt::hresult_error& error)
            {
                LogRadioError(L"Radio toggle failed. HRESULT=", error);
            }
            catch (...)
            {
                aether::utils::Logger::Instance().Warning(
                    L"Radio toggle failed with an unknown error.");
            }

            impl->toggleBusy = false;

            // Read the authoritative result back (airplane mode also flips
            // the Wi-Fi/Bluetooth radios, which only a fresh read shows).
            RefreshAsync(impl);
        }
    }

    QuickSettingsService::QuickSettingsService() = default;

    QuickSettingsService::~QuickSettingsService()
    {
        Shutdown();
    }

    bool QuickSettingsService::Initialize(HWND notifyWindow, UINT notifyMessage)
    {
        impl_ = std::make_shared<Impl>();
        impl_->notifyWindow.store(notifyWindow, std::memory_order_release);
        impl_->notifyMessage = notifyMessage;
        impl_->state.darkTheme = ReadDarkTheme();

        try
        {
            const std::shared_ptr<Impl> impl = impl_;
            impl_->brightnessWorker = std::thread(
                [impl]()
                {
                    BrightnessWorkerMain(impl);
                });
        }
        catch (...)
        {
            aether::utils::Logger::Instance().Warning(
                L"Brightness worker thread could not start; brightness writes will be unavailable.");
        }

        RequestRefresh();
        return true;
    }

    void QuickSettingsService::Shutdown()
    {
        if (!impl_)
        {
            return;
        }

        impl_->notifyWindow.store(nullptr, std::memory_order_release);
        if (impl_->volumeEndpoint && impl_->volumeCallback)
        {
            impl_->volumeEndpoint->UnregisterControlChangeNotify(
                impl_->volumeCallback.Get());
        }
        RevokeAll(impl_->wifiRadios, impl_->wifiTokens);
        RevokeAll(impl_->bluetoothRadios, impl_->bluetoothTokens);
        RevokeAll(impl_->mobileBroadbandRadios, impl_->mobileBroadbandTokens);

        {
            std::lock_guard lock(impl_->brightnessMutex);
            impl_->brightnessStop = true;
            impl_->pendingBrightness = -1;
        }
        impl_->brightnessCondVar.notify_all();
        if (impl_->brightnessWorker.joinable() &&
            impl_->brightnessWorker.get_id() != std::this_thread::get_id())
        {
            impl_->brightnessWorker.join();
        }

        impl_.reset();
    }

    QuickSettingsState QuickSettingsService::State() const noexcept
    {
        return impl_ ? impl_->state : QuickSettingsState{};
    }

    void QuickSettingsService::RequestRefresh()
    {
        if (impl_)
        {
            // Runs synchronously until the first await, then resumes on this
            // thread's apartment when enumeration finishes.
            RefreshAsync(impl_);
        }
    }

    void QuickSettingsService::ApplyLiveChanges()
    {
        if (!impl_)
        {
            return;
        }

        QuickSettingsState next = impl_->state;
        next.darkTheme = ReadDarkTheme();
        ReadVolumeInto(impl_, next);
        const int observed =
            impl_->observedBrightness.load(std::memory_order_acquire);
        if (observed >= 0)
        {
            next.brightness = observed;
            next.brightnessAvailable = true;
        }
        impl_->state = next;
        // No publish here: the caller reads State() immediately, and posting
        // a message from inside a message handler could ping-pong. Full
        // refreshes still publish through PublishIfChanged().
    }

    void QuickSettingsService::SetBrightnessMonitoring(bool enabled)
    {
        if (!impl_)
        {
            return;
        }

        // Never poll on machines whose panel does not expose a brightness
        // value; the worker's initial read decides availability.
        const bool available =
            impl_->state.brightnessAvailable ||
            impl_->brightnessEverRead.load(std::memory_order_acquire);
        const bool effective = enabled && available;
        if (impl_->brightnessMonitoring.exchange(
                effective, std::memory_order_acq_rel) == effective)
        {
            return;
        }

        impl_->brightnessCondVar.notify_all();
    }

    bool QuickSettingsService::ToggleWifi()
    {
        if (!impl_ || !impl_->state.wifiAvailable || impl_->toggleBusy)
        {
            return false;
        }

        ToggleRadioAsync(impl_, RadioSlot::Wifi, !impl_->state.wifiOn);
        return true;
    }

    bool QuickSettingsService::ToggleBluetooth()
    {
        if (!impl_ || !impl_->state.bluetoothAvailable || impl_->toggleBusy)
        {
            return false;
        }

        ToggleRadioAsync(impl_, RadioSlot::Bluetooth, !impl_->state.bluetoothOn);
        return true;
    }

    bool QuickSettingsService::ToggleAirplane()
    {
        if (!impl_ || !impl_->state.airplaneAvailable || impl_->toggleBusy)
        {
            return false;
        }

        aether::utils::Logger::Instance().Info(
            L"Airplane toggle: cached wifiOn=" +
            std::wstring(impl_->state.wifiOn ? L"1" : L"0") +
            L", airplaneOn=" +
            std::wstring(impl_->state.airplaneOn ? L"1" : L"0") + L".");
        // ToggleRadioAsync takes the desired *radio power*: airplane mode on
        // means every radio off, and vice versa — so the value to apply is
        // the current airplane state itself, not its negation.
        ToggleRadioAsync(impl_, RadioSlot::Airplane, impl_->state.airplaneOn);
        return true;
    }

    bool QuickSettingsService::ToggleDarkTheme()
    {
        if (!impl_)
        {
            return false;
        }

        const bool newDark = !impl_->state.darkTheme;
        if (!WriteDarkTheme(newDark))
        {
            return false;
        }

        impl_->state.darkTheme = ReadDarkTheme();
        impl_->PublishIfChanged();
        return true;
    }

    bool QuickSettingsService::SetVolume(float value)
    {
        if (!impl_)
        {
            return false;
        }

        IAudioEndpointVolume* endpoint = EnsureVolumeEndpoint(impl_);
        if (endpoint == nullptr)
        {
            return false;
        }

        const float clamped = std::clamp(value, 0.0f, 1.0f);
        if (FAILED(endpoint->SetMasterVolumeLevelScalar(clamped, nullptr)))
        {
            return false;
        }

        // No publish here: slider drags render directly from State(), and
        // the endpoint callback posts a notify if the change echoes back.
        impl_->state.volume = clamped;
        impl_->state.volumeAvailable = true;
        return true;
    }

    bool QuickSettingsService::ToggleMute()
    {
        if (!impl_)
        {
            return false;
        }

        IAudioEndpointVolume* endpoint = EnsureVolumeEndpoint(impl_);
        if (endpoint == nullptr)
        {
            return false;
        }

        BOOL muted = FALSE;
        if (FAILED(endpoint->GetMute(&muted)))
        {
            return false;
        }

        if (FAILED(endpoint->SetMute(muted == FALSE ? TRUE : FALSE, nullptr)))
        {
            return false;
        }

        impl_->state.volumeMuted = muted == FALSE;
        impl_->state.volumeAvailable = true;
        impl_->PublishIfChanged();
        return true;
    }

    bool QuickSettingsService::SetBrightness(int percent, bool force)
    {
        if (!impl_)
        {
            return false;
        }

        const int clamped = std::clamp(percent, 0, 100);
        impl_->state.brightness = clamped;

        // Queue for the worker thread and return immediately: the rendered
        // slider already shows the new value, and the worker applies it to
        // hardware (throttled unless forced) without blocking input.
        {
            std::lock_guard lock(impl_->brightnessMutex);
            impl_->pendingBrightness = clamped;
            impl_->pendingBrightnessForce =
                impl_->pendingBrightnessForce || force;
        }
        impl_->brightnessCondVar.notify_one();
        return true;
    }
}
