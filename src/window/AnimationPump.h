#pragma once

#include <windows.h>

#include <atomic>
#include <thread>

namespace aether::window
{
    // High-resolution tick source for island animations. The system WM_TIMER
    // is clamped to the ~15.6 ms clock tick and can be delayed behind other
    // messages, which makes short transitions feel sluggish. This pump uses a
    // high-resolution waitable timer on a worker thread and posts a dedicated
    // window message for each frame.
    class AnimationPump final
    {
    public:
        AnimationPump() = default;
        ~AnimationPump();

        AnimationPump(const AnimationPump&) = delete;
        AnimationPump& operator=(const AnimationPump&) = delete;
        AnimationPump(AnimationPump&&) = delete;
        AnimationPump& operator=(AnimationPump&&) = delete;

        bool Start(HWND target, UINT tickMessage);
        void Stop();

        // Arms the periodic timer while animations are needed and disarms it
        // when the island becomes fully idle.
        void SetActive(bool active);

        // Called on the UI thread when a posted frame tick has been processed,
        // so the pump never queues more than one outstanding tick.
        void NotifyTickHandled() noexcept;

    private:
        void ThreadMain();

        HWND target_{ nullptr };
        UINT tickMessage_{ 0 };
        HANDLE timer_{ nullptr };
        HANDLE stopEvent_{ nullptr };
        std::thread thread_;
        std::atomic<bool> stopping_{ false };
        std::atomic<bool> tickPending_{ false };
    };
}
