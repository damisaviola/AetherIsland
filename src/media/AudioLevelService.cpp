#include "media/AudioLevelService.h"

#include <initguid.h>
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <deque>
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

    void AnalyzeBlock(
        const float* samples,
        int sampleRate,
        float (&levels)[5])
    {
        constexpr float kBandLow[5] = { 20.0f, 120.0f, 300.0f, 800.0f, 2500.0f };
        constexpr float kBandHigh[5] = { 120.0f, 300.0f, 800.0f, 2500.0f, 8000.0f };

        std::vector<std::complex<float>> spectrum(kBlockSamples);
        for (int i = 0; i < kBlockSamples; ++i)
        {
            const float window = 0.5f -
                0.5f * std::cos(2.0f * kPi * static_cast<float>(i) /
                    static_cast<float>(kBlockSamples - 1));
            spectrum[i] = samples[i] * window;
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
    AudioLevelService::AudioLevelService()
    {
        for (auto& level : levels_)
        {
            level.store(0.0f, std::memory_order_relaxed);
        }
    }

    AudioLevelService::~AudioLevelService()
    {
        Stop();
    }

    bool AudioLevelService::Start()
    {
        if (thread_.joinable())
        {
            return true;
        }

        stopping_.store(false, std::memory_order_release);
        try
        {
            thread_ = std::thread([this]()
            {
                ThreadMain();
            });
        }
        catch (...)
        {
            return false;
        }

        return true;
    }

    void AudioLevelService::Stop()
    {
        stopping_.store(true, std::memory_order_release);
        if (thread_.joinable())
        {
            thread_.join();
        }
        running_.store(false, std::memory_order_release);
    }

    AudioLevels AudioLevelService::Snapshot() const
    {
        AudioLevels result;
        const ULONGLONG lastUpdate = lastUpdateTick_.load(std::memory_order_acquire);
        if (lastUpdate == 0 || ::GetTickCount64() - lastUpdate > 1500)
        {
            return result;
        }

        result.valid = true;
        for (std::size_t i = 0; i < levels_.size(); ++i)
        {
            result.values[i] = levels_[i].load(std::memory_order_relaxed);
        }

        return result;
    }

    void AudioLevelService::ThreadMain()
    {
        const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comResult);
        if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
        {
            LogFailure(L"Audio loopback COM initialization failed.", comResult);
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
            LogFailure(L"Audio loopback enumerator creation failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        ComPtr<IMMDevice> device;
        result = enumerator->GetDefaultAudioEndpoint(
            eRender,
            eMultimedia,
            device.GetAddressOf());
        if (FAILED(result))
        {
            LogFailure(L"Audio loopback endpoint lookup failed.", result);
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
            LogFailure(L"Audio loopback client activation failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        WAVEFORMATEX* mixFormat = nullptr;
        result = client->GetMixFormat(&mixFormat);
        if (FAILED(result) || mixFormat == nullptr)
        {
            LogFailure(L"Audio loopback format lookup failed.", result);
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
                L"Audio loopback format is not supported by the reactive waveform.");
            if (comInitialized) ::CoUninitialize();
            return;
        }

        const int channels = mixFormat->nChannels;
        const int sampleRate = static_cast<int>(mixFormat->nSamplesPerSec);
        const int blockAlign = mixFormat->nBlockAlign;

        result = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK,
            10000000,
            0,
            mixFormat,
            nullptr);
        if (FAILED(result))
        {
            LogFailure(L"Audio loopback initialization failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        ComPtr<IAudioCaptureClient> captureClient;
        result = client->GetService(
            __uuidof(IAudioCaptureClient),
            reinterpret_cast<void**>(captureClient.GetAddressOf()));
        if (FAILED(result))
        {
            LogFailure(L"Audio loopback capture service lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        UINT32 bufferFrames = 0;
        result = client->GetBufferSize(&bufferFrames);
        if (FAILED(result) || bufferFrames == 0)
        {
            LogFailure(L"Audio loopback buffer size lookup failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        result = client->Start();
        if (FAILED(result))
        {
            LogFailure(L"Audio loopback start failed.", result);
            if (comInitialized) ::CoUninitialize();
            return;
        }

        running_.store(true, std::memory_order_release);
        utils::Logger::Instance().Info(
            L"Audio loopback capture started for the reactive waveform (" +
            std::to_wstring(sampleRate) + L" Hz, " +
            std::to_wstring(channels) + L" channels, float=" +
            std::to_wstring(isFloat ? 1 : 0) + L").");

        std::deque<float> accumulator;
        float smoothed[5]{};
        bool loggedFirstPacket = false;

        while (!stopping_.load(std::memory_order_acquire))
        {
            UINT32 padding = 0;
            result = client->GetCurrentPadding(&padding);
            if (FAILED(result))
            {
                LogFailure(L"Audio loopback padding read failed.", result);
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
            if (!loggedFirstPacket)
            {
                loggedFirstPacket = true;
                wchar_t buffer[24]{};
                ::swprintf_s(buffer, L"0x%08X", static_cast<unsigned int>(result));
                utils::Logger::Instance().Info(
                    L"Audio loopback first poll: result=" + std::wstring(buffer) +
                    L" frames=" + std::to_wstring(frames) +
                    L" flags=" + std::to_wstring(flags) + L".");
            }

            if (result == AUDCLNT_S_BUFFER_EMPTY)
            {
                ::Sleep(10);
                continue;
            }

            if (FAILED(result))
            {
                LogFailure(L"Audio loopback buffer read failed.", result);
                break;
            }

            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            if (!loggedFirstPacket && frames > 0)
            {
                loggedFirstPacket = true;
                float maxAbs = 0.0f;
                if (data != nullptr && !silent)
                {
                    for (UINT32 frame = 0; frame < frames; ++frame)
                    {
                        const BYTE* frameData = data + frame * static_cast<UINT32>(blockAlign);
                        if (isFloat)
                        {
                            const auto* samples = reinterpret_cast<const float*>(frameData);
                            for (int channel = 0; channel < channels; ++channel)
                            {
                                maxAbs = std::max(maxAbs, std::abs(samples[channel]));
                            }
                        }
                        else
                        {
                            const auto* samples = reinterpret_cast<const int16_t*>(frameData);
                            for (int channel = 0; channel < channels; ++channel)
                            {
                                maxAbs = std::max(
                                    maxAbs,
                                    std::abs(static_cast<float>(samples[channel]) / 32768.0f));
                            }
                        }
                    }
                }

                wchar_t buffer[64]{};
                ::swprintf_s(buffer, L"%.6f", maxAbs);
                utils::Logger::Instance().Info(
                    L"Audio loopback first packet: frames=" +
                    std::to_wstring(frames) + L" silent=" +
                    std::to_wstring(silent ? 1 : 0) + L" maxAbs=" + buffer + L".");
            }
            if (data != nullptr && !silent)
            {
                for (UINT32 frame = 0; frame < frames; ++frame)
                {
                    const BYTE* frameData = data + frame * static_cast<UINT32>(blockAlign);
                    float mono = 0.0f;
                    if (isFloat)
                    {
                        const auto* samples = reinterpret_cast<const float*>(frameData);
                        for (int channel = 0; channel < channels; ++channel)
                        {
                            mono += samples[channel];
                        }
                    }
                    else
                    {
                        const auto* samples = reinterpret_cast<const int16_t*>(frameData);
                        for (int channel = 0; channel < channels; ++channel)
                        {
                            mono += static_cast<float>(samples[channel]) / 32768.0f;
                        }
                    }

                    accumulator.push_back(mono / static_cast<float>(channels));
                }
            }
            else
            {
                for (UINT32 frame = 0; frame < frames; ++frame)
                {
                    accumulator.push_back(0.0f);
                }
            }

            captureClient->ReleaseBuffer(frames);

            while (accumulator.size() >= static_cast<std::size_t>(kBlockSamples))
            {
                float block[kBlockSamples];
                for (int i = 0; i < kBlockSamples; ++i)
                {
                    block[i] = accumulator.front();
                    accumulator.pop_front();
                }

                AnalyzeBlock(block, sampleRate, smoothed);
                for (std::size_t i = 0; i < levels_.size(); ++i)
                {
                    levels_[i].store(smoothed[i], std::memory_order_relaxed);
                }
                lastUpdateTick_.store(::GetTickCount64(), std::memory_order_release);
            }
        }

        client->Stop();
        running_.store(false, std::memory_order_release);
        if (comInitialized)
        {
            ::CoUninitialize();
        }
    }
}
