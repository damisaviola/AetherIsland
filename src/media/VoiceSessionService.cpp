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
        // Only accept the main Discord window pattern
        // ("#channel | Server - Discord"); subsidiary windows titled just
        // "Discord" would otherwise win the race and yield no server name.
        if (title.find(L" | ") != std::wstring::npos &&
            title.rfind(L" - Discord") != std::wstring::npos)
        {
            gTitleResult = title;
            return FALSE;
        }

        return TRUE;
    }

    std::wstring ReadServerTitle(std::wstring_view processName, std::wstring_view displayName)
    {
        gTitleTargetProcess = Lowercase(std::wstring(processName));
        gTitleResult.clear();
        ::EnumWindows(&TitleEnumCallback, 0);
        if (gTitleResult.empty())
        {
            return {};
        }

        // Discord window titles look like "#channel | Server - Discord".
        const std::size_t pipe = gTitleResult.find(L" | ");
        const std::size_t suffix = gTitleResult.rfind(L" - ");
        if (pipe != std::wstring::npos && suffix != std::wstring::npos && suffix > pipe + 3)
        {
            return gTitleResult.substr(pipe + 3, suffix - (pipe + 3));
        }

        if (displayName == L"Discord")
        {
            return {};
        }

        return gTitleResult;
    }

    struct FoundVoice final
    {
        bool found{ false };
        std::wstring key;
        std::wstring displayName;
        std::wstring title;
    };

    FoundVoice ScanCaptureSessions()
    {
        FoundVoice result;

        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(::CoCreateInstance(
                __uuidof(MMDeviceEnumerator),
                nullptr,
                CLSCTX_ALL,
                __uuidof(IMMDeviceEnumerator),
                reinterpret_cast<void**>(enumerator.GetAddressOf()))))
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

                result.found = true;
                result.key = std::wstring(app.processName);
                result.displayName = app.displayName;
                result.title = ReadServerTitle(app.processName, app.displayName);
                return result;
            }
        }

        return result;
    }
}

namespace aether::media
{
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

        std::wstring activeKey;
        while (!stopping_)
        {
            const FoundVoice found = ScanCaptureSessions();
            const std::wstring foundKey = found.found ? found.key : std::wstring{};

            if (foundKey != activeKey)
            {
                {
                    std::lock_guard<std::mutex> lock(snapshotMutex_);
                    published_.active = found.found;
                    published_.appDisplayName = found.displayName;
                    published_.title = found.title;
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
