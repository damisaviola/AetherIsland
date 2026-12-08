#include "utils/Logger.h"

#include <windows.h>

#include <array>
#include <cstdio>
#include <string>

#include "core/AppConfig.h"

namespace
{
    std::string ToUtf8(std::wstring_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int requiredSize = ::WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0,
            nullptr,
            nullptr);

        if (requiredSize <= 0)
        {
            return {};
        }

        std::string result(static_cast<std::size_t>(requiredSize), '\0');
        ::WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            requiredSize,
            nullptr,
            nullptr);

        return result;
    }

    std::wstring CurrentTimestamp()
    {
        SYSTEMTIME localTime{};
        ::GetLocalTime(&localTime);

        std::array<wchar_t, 32> buffer{};
        ::swprintf_s(
            buffer.data(),
            buffer.size(),
            L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
            localTime.wYear,
            localTime.wMonth,
            localTime.wDay,
            localTime.wHour,
            localTime.wMinute,
            localTime.wSecond,
            localTime.wMilliseconds);

        return std::wstring(buffer.data());
    }

    std::filesystem::path DefaultLogDirectory()
    {
        std::array<wchar_t, 32767> localAppData{};
        const DWORD length = ::GetEnvironmentVariableW(
            L"LOCALAPPDATA",
            localAppData.data(),
            static_cast<DWORD>(localAppData.size()));

        if (length > 0 && length < localAppData.size())
        {
            return std::filesystem::path(localAppData.data()) / aether::config::kLogDirectoryName;
        }

        std::error_code errorCode;
        const auto temporaryDirectory = std::filesystem::temp_directory_path(errorCode);
        if (!errorCode)
        {
            return temporaryDirectory / aether::config::kLogDirectoryName;
        }

        return std::filesystem::current_path(errorCode) / aether::config::kLogDirectoryName;
    }
}

namespace aether::utils
{
    Logger& Logger::Instance()
    {
        static Logger instance;
        return instance;
    }

    Logger::~Logger()
    {
        Shutdown();
    }

    bool Logger::InitializeDefault()
    {
        std::scoped_lock lock(mutex_);

        if (stream_.is_open())
        {
            stream_.close();
        }

        std::error_code errorCode;
        const auto logDirectory = DefaultLogDirectory();
        std::filesystem::create_directories(logDirectory, errorCode);

        if (errorCode)
        {
            ::OutputDebugStringW(L"[Aether Island] Failed to create the log directory.\n");
            return false;
        }

        logPath_ = logDirectory / aether::config::kLogFileName;
        stream_.open(logPath_, std::ios::out | std::ios::app | std::ios::binary);

        if (!stream_.is_open())
        {
            ::OutputDebugStringW(L"[Aether Island] Failed to open the log file.\n");
            return false;
        }

        return true;
    }

    void Logger::Shutdown()
    {
        std::scoped_lock lock(mutex_);

        if (stream_.is_open())
        {
            stream_.flush();
            stream_.close();
        }
    }

    void Logger::Info(std::wstring_view message)
    {
        Write(L"INFO", message);
    }

    void Logger::Warning(std::wstring_view message)
    {
        Write(L"WARN", message);
    }

    void Logger::Error(std::wstring_view message)
    {
        Write(L"ERROR", message);
    }

    void Logger::Write(std::wstring_view level, std::wstring_view message)
    {
        std::scoped_lock lock(mutex_);

        std::wstring line = CurrentTimestamp();
        line.append(L" [");
        line.append(level.data(), level.size());
        line.append(L"] ");
        line.append(message.data(), message.size());
        line.append(L"\r\n");

        ::OutputDebugStringW(line.c_str());

        if (stream_.is_open())
        {
            stream_ << ToUtf8(line);
            stream_.flush();
        }
    }
}
