#pragma once

#include <windows.h>

namespace aether::core
{
    class Application final
    {
    public:
        Application() = default;
        ~Application() = default;

        Application(const Application&) = delete;
        Application& operator=(const Application&) = delete;
        Application(Application&&) = delete;
        Application& operator=(Application&&) = delete;

        int Run(HINSTANCE instance);
    };
}
