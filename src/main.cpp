#include <windows.h>

#include "core/Application.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    aether::core::Application application;
    return application.Run(instance);
}
