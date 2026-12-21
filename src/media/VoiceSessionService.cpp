#include "media/VoiceSessionService.h"

#include <initguid.h>
#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <array>
#include <string_view>
#include <wrl/client.h>

#include "utils/Logger.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    struct VoiceApp final
    {
        std::wstring_view processName;
        std::wstring_view displayName;
    };

    constexpr VoiceApp kVoiceApps[] = {
        { L"discord.exe", L"Discord" },
        { L"discordptb.exe", L"Discord" },
        { L"discordcanary.exe", L"Discord" },
        { L"zoom.exe", L"Zoom" },
        { L"ms-teams.exe", L"Microsoft Teams" },
        { L"teams.exe", L"Microsoft Teams" },
        { L"skype.exe", L"Skype" },
        { L"whatsapp.exe", L"WhatsApp" },
        { L"telegram.exe", L"Telegram" },
        { L"signal.exe", L"Signal" },
        { L"webex.exe", L"Webex" },
    };

    std::wstring Lowercase(std::wstring text)
    {
        for (wchar_t& character : text)
        {
            if (character >= L'A' && character <= L'Z')
            {
                character = static_cast<wchar_t>(character - L'A' + L'a');
            }
        }

        return text;
    }

    std::wstring ProcessImageBasename(DWORD processId)
    {
        const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
        if (process == nullptr)
        {
            return {};
        }

        wchar_t path[1024]{};
        DWORD length = static_cast<DWORD>(std::size(path));
        const bool ok = ::QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
        ::CloseHandle(process);
        if (!ok)
        {
            return {};
        }

        std::wstring fullPath(path, length);
        const std::size_t slash = fullPath.rfind(L'\\');
        return slash == std::wstring::npos ? fullPath : fullPath.substr(slash + 1);
    }

    thread_local std::wstring gTitleTargetProcess;
    thread_local std::wstring gTitleResult;

    BOOL CALLBACK TitleEnumCallback(HWND window, LPARAM)
    {
        DWORD processId = 0;
        ::GetWindowThreadProcessId(window, &processId);
        if (Lowercase(ProcessImageBasename(processId)) != gTitleTargetProcess)
        {
            return TRUE;
        }

        wchar_t buffer[512]{};
        const int length = ::GetWindowTextW(window, buffer, static_cast<int>(std::size(buffer)));
        if (length <= 0)
        {
            return TRUE;
        }

        const std::wstring title(buffer, static_cast<std::size_t>(length));
        // Accept Discord's main window patterns ("#channel | Server - Discord"
        // or "Discord | #channel | Server") rather than bare "Discord".
        if (title.find(L" | ") != std::wstring::npos &&
            (title.rfind(L" - Discord") != std::wstring::npos ||
                title.rfind(L"Discord | ", 0) == 0))
        {
            gTitleResult = title;
            return FALSE;
        }

        return TRUE;
    }

    struct ParsedWindowContext final
    {
        std::wstring title;
        std::wstring subtitle;
    };

    ParsedWindowContext ParseDiscordTitle(const std::wstring& raw)
    {
        ParsedWindowContext ctx;
        if (raw.empty())
        {
            return ctx;
        }

        // Format A: "Discord | #channel | Server"
        if (raw.rfind(L"Discord | ", 0) == 0)
        {
            const std::wstring rest = raw.substr(10);
            const std::size_t pipe = rest.find(L" | ");
            if (pipe != std::wstring::npos)
            {
                ctx.title = rest.substr(0, pipe);
                ctx.subtitle = rest.substr(pipe + 3);
            }
            else
            {
                ctx.title = rest;
            }
            return ctx;
        }

        // Format B: "#channel | Server - Discord" or "@User - Discord"
        std::wstring trimmed = raw;
        const std::size_t suffix = trimmed.rfind(L" - Discord");
        if (suffix != std::wstring::npos)
        {
            trimmed.erase(suffix);
        }

        const std::size_t pipe = trimmed.find(L" | ");
        if (pipe != std::wstring::npos)
        {
            const std::wstring left = trimmed.substr(0, pipe);
            const std::wstring right = trimmed.substr(pipe + 3);
            // Put server or channel cleanly: "#channel" + "Server"
            ctx.title = right.empty() ? left : right;
            ctx.subtitle = right.empty() ? std::wstring{} : left;
        }
        else if (!trimmed.empty() && trimmed != L"Discord")
        {
            ctx.title = trimmed;
        }

        return ctx;
    }

    ParsedWindowContext ReadWindowContext(
        std::wstring_view processName,
        std::wstring_view displayName)
    {
        gTitleTargetProcess = Lowercase(std::wstring(processName));
        gTitleResult.clear();
        ::EnumWindows(&TitleEnumCallback, 0);
        if (gTitleResult.empty())
        {
            return {};
        }

        if (displayName == L"Discord")
        {
            return ParseDiscordTitle(gTitleResult);
        }

        ParsedWindowContext ctx;
        ctx.title = gTitleResult;
        return ctx;
    }

    struct FoundVoice final
    {
        bool found{ false };
        std::wstring key;
        std::wstring displayName;
        std::wstring title;
        std::wstring subtitle;
    };

    FoundVoice ScanCaptureSessions(IMMDeviceEnumerator* enumerator)
    {
        FoundVoice result;
        if (enumerator == nullptr)
        {
            return result;
        }

        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(
                eCapture,
                eMultimedia,
                device.GetAddressOf())))
        {
            return result;
        }

        ComPtr<IAudioSessionManager2> manager;
        if (FAILED(device->Activate(
                __uuidof(IAudioSessionManager2),
                CLSCTX_ALL,
                nullptr,
                reinterpret_cast<void**>(manager.GetAddressOf()))))
        {
            return result;
        }

        ComPtr<IAudioSessionEnumerator> sessions;
        if (FAILED(manager->GetSessionEnumerator(sessions.GetAddressOf())))
        {
            return result;
        }

        int count = 0;
        if (FAILED(sessions->GetCount(&count)))
        {
            return result;
        }

        for (const VoiceApp& app : kVoiceApps)
        {
            for (int i = 0; i < count; ++i)
            {
                ComPtr<IAudioSessionControl> control;
                if (FAILED(sessions->GetSession(i, control.GetAddressOf())) || !control)
                {
                    continue;
                }

                AudioSessionState state = AudioSessionStateExpired;
                if (FAILED(control->GetState(&state)) ||
                    state != AudioSessionStateActive)
                {
                    continue;
                }

                ComPtr<IAudioSessionControl2> control2;
                if (FAILED(control->QueryInterface(
                        __uuidof(IAudioSessionControl2),
                        reinterpret_cast<void**>(control2.GetAddressOf()))) ||
                    !control2)
                {
                    continue;
                }

                DWORD processId = 0;
                if (FAILED(control2->GetProcessId(&processId)) || processId == 0)
                {
                    continue;
                }

                const std::wstring basename = Lowercase(ProcessImageBasename(processId));
                if (basename != app.processName)
                {
                    continue;
                }

                const ParsedWindowContext context =
                    ReadWindowContext(app.processName, app.displayName);
                result.found = true;
                result.key = std::wstring(app.processName);
                result.displayName = app.displayName;
                result.title = context.title;
                result.subtitle = context.subtitle;
                return result;
            }
        }

        return result;
    }
}

namespace aether::media
{
    void ReadDiscordContext(std::wstring& outTitle, std::wstring& outSubtitle)
    {
        for (const std::wstring_view proc :
            { std::wstring_view(L"discord.exe"),
              std::wstring_view(L"discordptb.exe"),
              std::wstring_view(L"discordcanary.exe") })
        {
            const ParsedWindowContext context = ReadWindowContext(proc, L"Discord");
            if (!context.title.empty() || !context.subtitle.empty())
            {
                outTitle = context.title;
                outSubtitle = context.subtitle;
                return;
            }
        }
    }

    VoiceSessionService::~VoiceSessionService()
    {
        Stop();
    }

    bool VoiceSessionService::Start(HWND owner, UINT updateMessage)
    {
        if (thread_.joinable())
        {
            return true;
        }

        owner_ = owner;
        updateMessage_ = updateMessage;
        stopping_ = false;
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

    void VoiceSessionService::Stop()
    {
        stopping_ = true;
        if (thread_.joinable())
        {
            thread_.join();
        }
    }

    VoiceCallInfo VoiceSessionService::Snapshot() const
    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        return published_;
    }

    void VoiceSessionService::ThreadMain()
    {
        const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comResult);
        if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
        {
            return;
        }

        ComPtr<IMMDeviceEnumerator> enumerator;
        ::CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator),
            reinterpret_cast<void**>(enumerator.GetAddressOf()));

        std::wstring activeKey;
        while (!stopping_)
        {
            const FoundVoice found = ScanCaptureSessions(enumerator.Get());
            const std::wstring foundKey = found.found ? found.key : std::wstring{};

            if (foundKey != activeKey)
            {
                {
                    std::lock_guard<std::mutex> lock(snapshotMutex_);
                    published_.active = found.found;
                    published_.appDisplayName = found.displayName;
                    published_.title = found.title;
                    published_.subtitle = found.subtitle;
                    published_.sinceTick = found.found ? ::GetTickCount64() : 0;
                }

                activeKey = foundKey;
                utils::Logger::Instance().Info(found.found
                    ? (L"Voice call detected (" + found.displayName + L").")
                    : L"Voice call ended.");

                if (owner_ != nullptr && ::IsWindow(owner_) != FALSE)
                {
                    ::PostMessageW(owner_, updateMessage_, 0, 0);
                }
            }

            for (int i = 0; i < 10 && !stopping_; ++i)
            {
                ::Sleep(100);
            }
        }

        if (comInitialized)
        {
            ::CoUninitialize();
        }
    }
}
