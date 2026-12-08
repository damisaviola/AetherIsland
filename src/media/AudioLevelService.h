#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <thread>

namespace aether::media
{
    struct AudioLevels final
    {
        std::array<float, 5> values{};
        bool valid{ false };
    };

    // Captures system audio through WASAPI loopback on a background thread
    // and publishes smoothed spectrum band levels (0..1) for a reactive
    // waveform. Silently unavailable when no suitable render endpoint or
    // format exists; callers fall back to synthesized animation.
    class AudioLevelService final
    {
    public:
        AudioLevelService();
        ~AudioLevelService();

        AudioLevelService(const AudioLevelService&) = delete;
        AudioLevelService& operator=(const AudioLevelService&) = delete;
        AudioLevelService(AudioLevelService&&) = delete;
        AudioLevelService& operator=(AudioLevelService&&) = delete;

        bool Start();
        void Stop();

        [[nodiscard]] AudioLevels Snapshot() const;

    private:
        void ThreadMain();

        std::thread thread_;
        std::atomic_bool stopping_{ false };
        std::atomic_bool running_{ false };
        std::array<std::atomic<float>, 5> levels_{};
        std::atomic<ULONGLONG> lastUpdateTick_{ 0 };
    };
}
