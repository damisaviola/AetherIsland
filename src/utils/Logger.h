#pragma once

#include <filesystem>
#include <fstream>
#include <mutex>
#include <string_view>

namespace aether::utils
{
    class Logger final
    {
    public:
        static Logger& Instance();

        Logger(const Logger&) = delete;
        Logger& operator=(const Logger&) = delete;
        Logger(Logger&&) = delete;
        Logger& operator=(Logger&&) = delete;

        bool InitializeDefault();
        void Shutdown();

        void Info(std::wstring_view message);
        void Warning(std::wstring_view message);
        void Error(std::wstring_view message);

    private:
        Logger() = default;
        ~Logger();

        void Write(std::wstring_view level, std::wstring_view message);

        std::mutex mutex_;
        std::ofstream stream_;
        std::filesystem::path logPath_;
    };
}
