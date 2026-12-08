#include "core/Application.h"

#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/base.h>

#include <array>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>

#include "core/AppConfig.h"
#include "utils/Logger.h"
#include "window/WindowManager.h"

namespace
{
    std::wstring FromUtf8(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int requiredSize = ::MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0);

        if (requiredSize <= 0)
        {
            return {};
        }

        std::wstring result(static_cast<std::size_t>(requiredSize), L'\0');
        ::MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            requiredSize);

        return result;
    }

    std::wstring DescribeHResult(const winrt::hresult_error& error)
    {
        std::array<wchar_t, 16> code{};
        ::swprintf_s(code.data(), code.size(), L"0x%08X", static_cast<unsigned int>(error.code().value));

        std::wstring description(error.message().c_str());
        description.append(L" (");
        description.append(code.data());
        description.append(L")");
        return description;
    }
}

namespace aether::core
{
    int Application::Run(HINSTANCE instance)
    {
        auto& logger = utils::Logger::Instance();
        logger.InitializeDefault();
        logger.Info(L"Aether Island starting.");

        try
        {
            winrt::init_apartment(winrt::apartment_type::single_threaded);
        }
        catch (const winrt::hresult_error& error)
        {
            logger.Error(L"Failed to initialize the Windows Runtime apartment: " + DescribeHResult(error));
            return 1;
        }

        struct ApartmentGuard final
        {
            ~ApartmentGuard()
            {
                winrt::uninit_apartment();
            }
        } apartmentGuard;

        try
        {
            // A lightweight projection check verifies that C++/WinRT and its
            // runtime activation path are available before media work begins.
            const winrt::Windows::Foundation::Uri probe{ L"https://aether-island.local/" };
            logger.Info(
                L"C++/WinRT projection check passed: " +
                std::wstring(probe.AbsoluteUri().c_str()));

            window::WindowManager windowManager;
            if (!windowManager.Create(instance))
            {
                logger.Error(L"Failed to create the island window.");
                return 1;
            }

            logger.Info(L"Island window created. Entering the message loop.");
            const int exitCode = windowManager.RunMessageLoop();
            logger.Info(L"Message loop exited with code " + std::to_wstring(exitCode) + L".");
            return exitCode;
        }
        catch (const winrt::hresult_error& error)
        {
            logger.Error(L"Windows Runtime failure: " + DescribeHResult(error));
        }
        catch (const std::exception& error)
        {
            logger.Error(std::wstring(L"Unhandled exception: ") + FromUtf8(error.what()));
        }
        catch (...)
        {
            logger.Error(L"Unhandled non-standard exception.");
        }

        return 1;
    }
}
