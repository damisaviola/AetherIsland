#include "media/AudioLevelService.h"

#include <initguid.h>
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <wrl/client.h>

#include "utils/Logger.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    constexpr int kBlockSamples = 2048;
    constexpr float kPi = 3.14159265358979323846f;

    void LogFailure(std::wstring_view context, HRESULT result)
    {
        wchar_t buffer[16]{};
        ::swprintf_s(
            buffer,
            L"0x%08X",
            static_cast<unsigned int>(result));
        aether::utils::Logger::Instance().Warning(
            std::wstring(context) + L" HRESULT=" + buffer);
    }

    void RunFft(std::vector<std::complex<float>>& data)
    {
        const std::size_t count = data.size();
        for (std::size_t i = 1, j = 0; i < count; ++i)
        {
            std::size_t bit = count >> 1;
            for (; (j & bit) != 0; bit >>= 1)
            {
                j ^= bit;
            }

            j ^= bit;
            if (i < j)
            {
                std::swap(data[i], data[j]);
            }
        }

        for (std::size_t length = 2; length <= count; length <<= 1)
        {
            const float angle = -2.0f * kPi / static_cast<float>(length);
            const std::complex<float> step(
                std::cos(angle),
                std::sin(angle));

            for (std::size_t i = 0; i < count; i += length)
            {
                std::complex<float> factor(1.0f, 0.0f);
                for (std::size_t j = 0; j < length / 2; ++j)
                {
                    const std::complex<float> even = data[i + j];
                    const std::complex<float> odd = data[i + j + length / 2] * factor;
                    data[i + j] = even + odd;
                    data[i + j + length / 2] = even - odd;
                    factor *= step;
                }
            }
        }
    }

    const std::array<float, kBlockSamples>& HannWindow()
    {
        static const std::array<float, kBlockSamples> window = []()
        {
            std::array<float, kBlockSamples> table{};
            for (int i = 0; i < kBlockSamples; ++i)
            {
                table[i] = 0.5f -
                    0.5f * std::cos(2.0f * kPi * static_cast<float>(i) /
                        static_cast<float>(kBlockSamples - 1));
            }
            return table;
        }();
        return window;
    }

    void AnalyzeBlock(
        const float* samples,
        int sampleRate,
        std::vector<std::complex<float>>& spectrum,
        float (&levels)[5])
    {
        constexpr float kBandLow[5] = { 20.0f, 120.0f, 300.0f, 800.0f, 2500.0f };
        constexpr float kBandHigh[5] = { 120.0f, 300.0f, 800.0f, 2500.0f, 8000.0f };

        const auto& window = HannWindow();
        for (int i = 0; i < kBlockSamples; ++i)
        {
            spectrum[i] = std::complex<float>(samples[i] * window[i], 0.0f);
        }

        RunFft(spectrum);

        const float binWidth =
            static_cast<float>(sampleRate) / static_cast<float>(kBlockSamples);

        for (int band = 0; band < 5; ++band)
        {
            int lowBin = static_cast<int>(kBandLow[band] / binWidth);
            int highBin = static_cast<int>(kBandHigh[band] / binWidth);
            lowBin = std::clamp(lowBin, 1, kBlockSamples / 2 - 1);
            highBin = std::clamp(highBin, lowBin + 1, kBlockSamples / 2 - 1);

            float peakMagnitude = 0.0f;
            for (int bin = lowBin; bin < highBin; ++bin)
            {
                peakMagnitude = std::max(peakMagnitude, std::abs(spectrum[bin]));
            }

            const float amplitude = peakMagnitude / (static_cast<float>(kBlockSamples) / 4.0f);
            const float decibels = 20.0f * std::log10(amplitude + 1e-5f);
            const float target = std::clamp((decibels + 45.0f) / 45.0f, 0.0f, 1.0f);

            float& smoothed = levels[band];
            smoothed = target > smoothed
                ? smoothed + (target - smoothed) * 0.6f
                : smoothed + (target - smoothed) * 0.08f;
        }
    }
}

namespace aether::media
{
    AudioLevelService::Channel::Channel()
    {
        for (auto& level : levels)
        {
            level.store(0.0f, std::memory_order_relaxed);
        }
    }

    AudioLevelService::AudioLevelService() = default;

    AudioLevelService::~AudioLevelService()
    {
        Stop();
    }

    bool AudioLevelService::Start()
    {
        return StartChannel(output_, true);
    }

    void AudioLevelService::Stop()
    {
        StopChannel(microphone_);
        StopChannel(output_);
    }

    bool AudioLevelService::StartMicrophone()
    {
        return StartChannel(microphone_, false);
    }

    void AudioLevelService::StopMicrophone()
    {
        StopChannel(microphone_);
    }

    AudioLevels AudioLevelService::Snapshot() const
    {
        return ReadSnapshot(output_);
    }

    AudioLevels AudioLevelService::MicrophoneSnapshot() const
    {
        return ReadSnapshot(microphone_);
    }

    bool AudioLevelService::StartChannel(Channel& channel, bool loopback)
    {
        if (channel.thread.joinable())
        {
            return true;
        }

        channel.stopping.store(false, std::memory_order_release);
        try
        {
            channel.thread = std::thread([&channel, loopback]()
            {
                ThreadMain(channel, loopback);
            });
        }
        catch (...)
        {
            return false;
        }

        return true;
    }

    void AudioLevelService::StopChannel(Channel& channel)
    {
        channel.stopping.store(true, std::memory_order_release);
        if (channel.thread.joinable())
        {
            channel.thread.join();
        }
        channel.running.store(false, std::memory_order_release);
    }

    AudioLevels AudioLevelService::ReadSnapshot(const Channel& channel) noexcept
    {
        AudioLevels result;
        const ULONGLONG lastUpdate =
            channel.lastUpdateTick.load(std::memory_order_acquire);
        if (lastUpdate == 0 || ::GetTickCount64() - lastUpdate > 1500)
        {
            return result;
        }

        result.valid = true;
        for (std::size_t i = 0; i < channel.levels.size(); ++i)
        {
            result.values[i] =
                channel.levels[i].load(std::memory_order_relaxed);
        }

        return result;
    }

    void AudioLevelService::ThreadMain(Channel& channel, bool loopback)
    {
        const std::wstring source = loopback
            ? L"Audio loopback"
            : L"Microphone";

        const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comResult);
        if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
        {
            LogFailure(source + L" COM initialization failed.", comResult);
            return;
        }

        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT result = ::CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator),
            reinterpret_cast<void**>(enumerator.GetAddressOf()));
        if (FAILED(result))
        {
            LogFailure(source + L" enumerator creation failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        // Loopback listens to the speakers; the microphone channel listens
        // to the default *communications* capture device, which is what
        // Discord uses for voice.
        ComPtr<IMMDevice> device;
        result = enumerator->GetDefaultAudioEndpoint(
            loopback ? eRender : eCapture,
            loopback ? eMultimedia : eCommunications,
            device.GetAddressOf());
        if (FAILED(result))
        {
            LogFailure(source + L" endpoint lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        ComPtr<IAudioClient> client;
        result = device->Activate(
            __uuidof(IAudioClient),
            CLSCTX_ALL,
            nullptr,
            reinterpret_cast<void**>(client.GetAddressOf()));
        if (FAILED(result))
        {
            LogFailure(source + L" client activation failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        WAVEFORMATEX* mixFormat = nullptr;
        result = client->GetMixFormat(&mixFormat);
        if (FAILED(result) || mixFormat == nullptr)
        {
            LogFailure(source + L" format lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        struct FormatGuard final
        {
            WAVEFORMATEX* format{ nullptr };
            ~FormatGuard()
            {
                if (format != nullptr)
                {
                    ::CoTaskMemFree(format);
                }
            }
        } formatGuard{ mixFormat };

        bool isFloat = false;
        bool isPcm = false;
        if (mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        {
            isFloat = true;
        }
        else if (mixFormat->wFormatTag == WAVE_FORMAT_PCM)
        {
            isPcm = true;
        }
        else if (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
            mixFormat->cbSize >=
                sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
        {
            static constexpr GUID kFloatSubFormat{
                0x00000003, 0x0000, 0x0010,
                { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }
            };
            static constexpr GUID kPcmSubFormat{
                0x00000001, 0x0000, 0x0010,
                { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 }
            };
            const auto* extensible =
                reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mixFormat);
            isFloat = std::memcmp(
                &extensible->SubFormat, &kFloatSubFormat, sizeof(GUID)) == 0;
            isPcm = std::memcmp(&extensible->SubFormat, &kPcmSubFormat, sizeof(GUID)) == 0;
        }

        if ((!isFloat && !isPcm) || mixFormat->nChannels == 0 ||
            mixFormat->nSamplesPerSec == 0 || mixFormat->nBlockAlign == 0)
        {
            utils::Logger::Instance().Warning(
                source + L" format is not supported by the reactive waveform.");
            if (comInitialized) ::CoUninitialize();
            return;
        }

        const int channels = mixFormat->nChannels;
        const int sampleRate = static_cast<int>(mixFormat->nSamplesPerSec);
        const int blockAlign = mixFormat->nBlockAlign;

        result = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0,
            10000000,
            0,
            mixFormat,
            nullptr);
        if (FAILED(result))
        {
            LogFailure(source + L" initialization failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        ComPtr<IAudioCaptureClient> captureClient;
        result = client->GetService(
            __uuidof(IAudioCaptureClient),
            reinterpret_cast<void**>(captureClient.GetAddressOf()));
        if (FAILED(result))
        {
            LogFailure(source + L" capture service lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        UINT32 bufferFrames = 0;
        result = client->GetBufferSize(&bufferFrames);
        if (FAILED(result) || bufferFrames == 0)
        {
            LogFailure(source + L" buffer size lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        result = client->Start();
        if (FAILED(result))
        {
            LogFailure(source + L" start failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        channel.running.store(true, std::memory_order_release);
        utils::Logger::Instance().Info(
            source + L" capture started for the reactive waveform (" +
            std::to_wstring(sampleRate) + L" Hz, " +
            std::to_wstring(channels) + L" channels, float=" +
            std::to_wstring(isFloat ? 1 : 0) + L").");

        std::vector<float> accumulator;
        accumulator.reserve(static_cast<std::size_t>(kBlockSamples) * 4);
        std::size_t readOffset = 0;
        std::vector<std::complex<float>> spectrum(kBlockSamples);
        float smoothed[5]{};

        while (!channel.stopping.load(std::memory_order_acquire))
        {
            UINT32 padding = 0;
            result = client->GetCurrentPadding(&padding);
            if (FAILED(result))
            {
                LogFailure(source + L" padding read failed.", result);
                break;
            }

            if (padding >= bufferFrames)
            {
                ::Sleep(10);
                continue;
            }

            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            UINT64 devicePosition = 0;
            UINT64 qpcPosition = 0;
            result = captureClient->GetBuffer(
                &data, &frames, &flags, &devicePosition, &qpcPosition);

            if (result == AUDCLNT_S_BUFFER_EMPTY)
            {
                ::Sleep(10);
                continue;
            }

            if (FAILED(result))
            {
                LogFailure(source + L" buffer read failed.", result);
                break;
            }

            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            const float invChannels = 1.0f / static_cast<float>(channels);
            if (data != nullptr && !silent)
            {
                for (UINT32 frame = 0; frame < frames; ++frame)
                {
                    const BYTE* frameData =
                        data + frame * static_cast<UINT32>(blockAlign);
                    float mono = 0.0f;
                    if (isFloat)
                    {
                        const auto* samples =
                            reinterpret_cast<const float*>(frameData);
                        for (int channelIndex = 0;
                            channelIndex < channels;
                            ++channelIndex)
                        {
                            mono += samples[channelIndex];
                        }
                    }
                    else
                    {
                        const auto* samples =
                            reinterpret_cast<const int16_t*>(frameData);
                        for (int channelIndex = 0;
                            channelIndex < channels;
                            ++channelIndex)
                        {
                            mono += static_cast<float>(
                                samples[channelIndex]) / 32768.0f;
                        }
                    }

                    accumulator.push_back(mono * invChannels);
                }
            }
            else
            {
                accumulator.insert(accumulator.end(), frames, 0.0f);
            }

            captureClient->ReleaseBuffer(frames);

            while (accumulator.size() - readOffset >= static_cast<std::size_t>(kBlockSamples))
            {
                AnalyzeBlock(
                    accumulator.data() + readOffset,
                    sampleRate,
                    spectrum,
                    smoothed);
                readOffset += static_cast<std::size_t>(kBlockSamples);

                for (std::size_t i = 0; i < channel.levels.size(); ++i)
                {
                    channel.levels[i].store(
                        smoothed[i], std::memory_order_relaxed);
                }
                channel.lastUpdateTick.store(
                    ::GetTickCount64(), std::memory_order_release);
            }

            if (readOffset > 0)
            {
                const std::size_t remaining = accumulator.size() - readOffset;
                if (remaining == 0)
                {
                    accumulator.clear();
                    readOffset = 0;
                }
                else if (readOffset >= static_cast<std::size_t>(kBlockSamples) * 2)
                {
                    std::memmove(
                        accumulator.data(),
                        accumulator.data() + readOffset,
                        remaining * sizeof(float));
                    accumulator.resize(remaining);
                    readOffset = 0;
                }
            }
        }

        client->Stop();
        channel.running.store(false, std::memory_order_release);
        if (comInitialized)
        {
            ::CoUninitialize();
        }
    }
}
