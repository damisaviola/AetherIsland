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

    // Captures audio through WASAPI on background threads and publishes
    // smoothed spectrum band levels (0..1) for a reactive waveform. Two
    // independent channels exist:
    //  - Start()          system render loopback (what the speakers play)
    //  - StartMicrophone() default communications capture (our own voice)
    // The microphone channel is started only while a call is active so the
    // app does not sit on the microphone at all times. Both are silently
    // unavailable when no suitable endpoint or format exists; callers fall
    // back to synthesized animation.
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

        // Captures the default communications microphone. Idempotent: safe
        // to call on every call-state update.
        bool StartMicrophone();
        void StopMicrophone();

        [[nodiscard]] AudioLevels Snapshot() const;
        [[nodiscard]] AudioLevels MicrophoneSnapshot() const;

    private:
        struct Channel final
        {
            Channel();

            std::thread thread;
            std::atomic_bool stopping{ false };
            std::atomic_bool running{ false };
            std::array<std::atomic<float>, 5> levels{};
            std::atomic<ULONGLONG> lastUpdateTick{ 0 };
        };

        static bool StartChannel(Channel& channel, bool loopback);
        static void StopChannel(Channel& channel);
        static AudioLevels ReadSnapshot(const Channel& channel) noexcept;
        static void ThreadMain(Channel& channel, bool loopback);

        Channel output_;
        Channel microphone_;
    };
}
