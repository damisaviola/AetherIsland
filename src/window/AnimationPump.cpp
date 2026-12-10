#include "window/AnimationPump.h"

#include "utils/Logger.h"

namespace
{
    // 8 ms keeps short transitions ahead of a 60 Hz refresh and matches a
    // 120 Hz display, while the island only arms this pump while something
    // is actually animating.
    constexpr LONG kFrameIntervalMs = 8;
}

namespace aether::window
{
    AnimationPump::~AnimationPump()
    {
        Stop();
    }

    bool AnimationPump::Start(HWND target, UINT tickMessage)
    {
        if (thread_.joinable())
        {
            return true;
        }

        target_ = target;
        tickMessage_ = tickMessage;
        stopping_.store(false, std::memory_order_release);

        timer_ = ::CreateWaitableTimerExW(
            nullptr,
            nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_ALL_ACCESS);
        if (timer_ == nullptr)
        {
            // Older systems or unusual timer configurations still get a
            // precise-enough periodic timer rather than no animation at all.
            timer_ = ::CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }

        stopEvent_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (timer_ == nullptr || stopEvent_ == nullptr)
        {
            if (timer_ != nullptr)
            {
                ::CloseHandle(timer_);
                timer_ = nullptr;
            }

            if (stopEvent_ != nullptr)
            {
                ::CloseHandle(stopEvent_);
                stopEvent_ = nullptr;
            }

            return false;
        }

        try
        {
            thread_ = std::thread([this]()
            {
                ThreadMain();
            });
        }
        catch (...)
        {
            ::CloseHandle(timer_);
            timer_ = nullptr;
            ::CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
            return false;
        }

        return true;
    }

    void AnimationPump::Stop()
    {
        stopping_.store(true, std::memory_order_release);
        if (stopEvent_ != nullptr)
        {
            ::SetEvent(stopEvent_);
        }

        if (thread_.joinable())
        {
            thread_.join();
        }

        if (timer_ != nullptr)
        {
            ::CancelWaitableTimer(timer_);
            ::CloseHandle(timer_);
            timer_ = nullptr;
        }

        if (stopEvent_ != nullptr)
        {
            ::CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
    }

    void AnimationPump::SetActive(bool active)
    {
        if (timer_ == nullptr)
        {
            return;
        }

        tickPending_.store(false, std::memory_order_release);
        if (!active)
        {
            ::CancelWaitableTimer(timer_);
            return;
        }

        LARGE_INTEGER dueTime{};
        dueTime.QuadPart = -static_cast<LONGLONG>(kFrameIntervalMs) * 10'000;
        if (::SetWaitableTimer(
                timer_,
                &dueTime,
                kFrameIntervalMs,
                nullptr,
                nullptr,
                FALSE) == FALSE)
        {
            utils::Logger::Instance().Warning(
                L"Failed to arm the high-resolution animation timer.");
        }
    }

    void AnimationPump::NotifyTickHandled() noexcept
    {
        tickPending_.store(false, std::memory_order_release);
    }

    void AnimationPump::ThreadMain()
    {
        HANDLE handles[2]{ stopEvent_, timer_ };
        for (;;)
        {
            const DWORD result = ::WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0)
            {
                break;
            }

            if (result != WAIT_OBJECT_0 + 1)
            {
                break;
            }

            if (stopping_.load(std::memory_order_acquire))
            {
                break;
            }

            // Coalesce: if the UI thread has not consumed the previous tick
            // yet, skip this one instead of flooding the message queue.
            if (tickPending_.exchange(true, std::memory_order_acq_rel))
            {
                continue;
            }

            if (target_ != nullptr && ::IsWindow(target_) != FALSE)
            {
                ::PostMessageW(target_, tickMessage_, 0, 0);
            }
            else
            {
                tickPending_.store(false, std::memory_order_release);
            }
        }
    }
}
