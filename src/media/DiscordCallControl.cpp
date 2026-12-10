#include "media/DiscordCallControl.h"

#include <windows.h>
// objbase.h defines the `interface` macro that the MIDL-generated
// UIAutomation headers rely on; WIN32_LEAN_AND_MEAN otherwise skips it.
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>

#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include <wrl/client.h>

#include "utils/Logger.h"

namespace
{
    using Microsoft::WRL::ComPtr;

    constexpr unsigned kStateValid = 1u << 0;
    constexpr unsigned kStateMuted = 1u << 1;
    constexpr unsigned kStateDeafened = 1u << 2;
    constexpr unsigned kStateConnected = 1u << 3;

    struct PanelState
    {
        bool valid{ false };
        bool connected{ false };
        bool muted{ false };
        bool deafened{ false };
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
        const HANDLE process = ::OpenProcess(
            PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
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

        const std::wstring fullPath(path, length);
        const std::size_t slash = fullPath.rfind(L'\\');
        return slash == std::wstring::npos ? fullPath : fullPath.substr(slash + 1);
    }

    bool IsDiscordProcess(DWORD processId)
    {
        const std::wstring basename = Lowercase(ProcessImageBasename(processId));
        return basename == L"discord.exe" ||
            basename == L"discordptb.exe" ||
            basename == L"discordcanary.exe";
    }

    BOOL CALLBACK CollectDiscordWindows(HWND window, LPARAM parameter)
    {
        auto* windows = reinterpret_cast<std::vector<HWND>*>(parameter);
        if (::IsWindowVisible(window) == FALSE)
        {
            return TRUE;
        }

        DWORD processId = 0;
        ::GetWindowThreadProcessId(window, &processId);
        if (processId == 0 || !IsDiscordProcess(processId))
        {
            return TRUE;
        }

        if (::GetWindowTextLengthW(window) <= 0)
        {
            return TRUE;
        }

        wchar_t className[64]{};
        const int classLength = ::GetClassNameW(
            window, className, static_cast<int>(std::size(className)));
        if (classLength <= 0 ||
            std::wstring_view(className) != L"Chrome_WidgetWin_1")
        {
            return TRUE;
        }

        windows->push_back(window);
        return TRUE;
    }

    ComPtr<IUIAutomationElement> ElementForWindow(
        IUIAutomation* automation,
        HWND window)
    {
        ComPtr<IUIAutomationElement> root;
        if (automation == nullptr ||
            FAILED(automation->ElementFromHandle(window, root.GetAddressOf())) ||
            !root)
        {
            return nullptr;
        }

        return root;
    }

    // Finds a button whose accessible name matches any of the supplied names.
    // Discord renames its toggles when they are on ("Mute" -> "Unmute"), so
    // callers pass both spellings.
    ComPtr<IUIAutomationElement> FindButton(
        IUIAutomation* automation,
        IUIAutomationElement* root,
        std::initializer_list<const wchar_t*> names)
    {
        ComPtr<IUIAutomationCondition> nameCondition;
        for (const wchar_t* name : names)
        {
            VARIANT nameValue;
            ::VariantInit(&nameValue);
            nameValue.vt = VT_BSTR;
            nameValue.bstrVal = ::SysAllocString(name);
            if (nameValue.bstrVal == nullptr)
            {
                return nullptr;
            }

            ComPtr<IUIAutomationCondition> single;
            const HRESULT result = automation->CreatePropertyCondition(
                UIA_NamePropertyId, nameValue, single.GetAddressOf());
            ::VariantClear(&nameValue);
            if (FAILED(result) || !single)
            {
                return nullptr;
            }

            if (!nameCondition)
            {
                nameCondition = single;
                continue;
            }

            ComPtr<IUIAutomationCondition> combined;
            if (FAILED(automation->CreateOrCondition(
                    nameCondition.Get(),
                    single.Get(),
                    combined.GetAddressOf())) ||
                !combined)
            {
                return nullptr;
            }

            nameCondition = combined;
        }

        if (!nameCondition)
        {
            return nullptr;
        }

        VARIANT typeValue;
        ::VariantInit(&typeValue);
        typeValue.vt = VT_I4;
        typeValue.lVal = UIA_ButtonControlTypeId;

        ComPtr<IUIAutomationCondition> typeCondition;
        if (FAILED(automation->CreatePropertyCondition(
                UIA_ControlTypePropertyId,
                typeValue,
                typeCondition.GetAddressOf())) ||
            !typeCondition)
        {
            return nullptr;
        }

        ComPtr<IUIAutomationCondition> buttonCondition;
        if (FAILED(automation->CreateAndCondition(
                nameCondition.Get(),
                typeCondition.Get(),
                buttonCondition.GetAddressOf())) ||
            !buttonCondition)
        {
            return nullptr;
        }

        ComPtr<IUIAutomationElement> button;
        if (FAILED(root->FindFirst(
                TreeScope_Descendants,
                buttonCondition.Get(),
                button.GetAddressOf())) ||
            !button)
        {
            return nullptr;
        }

        return button;
    }

    // Discord renders its UI inside a Chromium surface, which publishes an
    // accessibility tree (including the voice panel buttons) once a UI
    // Automation client connects.
    bool InvokeDisconnectOnWindow(IUIAutomation* automation, HWND window)
    {
        const ComPtr<IUIAutomationElement> root =
            ElementForWindow(automation, window);
        if (!root)
        {
            return false;
        }

        const ComPtr<IUIAutomationElement> button =
            FindButton(automation, root.Get(), { L"Disconnect" });
        if (!button)
        {
            return false;
        }

        ComPtr<IUIAutomationInvokePattern> invoke;
        if (FAILED(button->GetCurrentPatternAs(
                UIA_InvokePatternId,
                __uuidof(IUIAutomationInvokePattern),
                reinterpret_cast<void**>(invoke.GetAddressOf()))) ||
            !invoke)
        {
            return false;
        }

        return SUCCEEDED(invoke->Invoke());
    }

    bool ReadToggleState(IUIAutomationElement* element, bool& on)
    {
        if (element == nullptr)
        {
            return false;
        }

        ComPtr<IUIAutomationTogglePattern> toggle;
        if (FAILED(element->GetCurrentPatternAs(
                UIA_TogglePatternId,
                __uuidof(IUIAutomationTogglePattern),
                reinterpret_cast<void**>(toggle.GetAddressOf()))) ||
            !toggle)
        {
            return false;
        }

        ToggleState value = ToggleState_Off;
        if (FAILED(toggle->get_CurrentToggleState(&value)))
        {
            return false;
        }

        on = value == ToggleState_On;
        return true;
    }

    std::wstring ElementName(IUIAutomationElement* element)
    {
        if (element == nullptr)
        {
            return {};
        }

        BSTR name = nullptr;
        if (FAILED(element->get_CurrentName(&name)) || name == nullptr)
        {
            return {};
        }

        std::wstring result(name);
        ::SysFreeString(name);
        return result;
    }

    struct PanelButtons
    {
        ComPtr<IUIAutomationElement> disconnect;
        ComPtr<IUIAutomationElement> mute;
        ComPtr<IUIAutomationElement> deafen;
    };

    // Resolves the whole voice panel in a single tree walk. Discord's panel
    // always has Mute/Deafen buttons while logged in, but the Disconnect
    // button only exists while connected to a voice channel, which makes it a
    // reliable "is in a call" signal even when the call is silent.
    PanelButtons FindPanelButtons(
        IUIAutomation* automation,
        IUIAutomationElement* root)
    {
        PanelButtons buttons;
        if (automation == nullptr || root == nullptr)
        {
            return buttons;
        }

        ComPtr<IUIAutomationCondition> nameCondition;
        for (const wchar_t* name :
            { L"Disconnect", L"Mute", L"Unmute", L"Deafen", L"Undeafen" })
        {
            VARIANT nameValue;
            ::VariantInit(&nameValue);
            nameValue.vt = VT_BSTR;
            nameValue.bstrVal = ::SysAllocString(name);
            if (nameValue.bstrVal == nullptr)
            {
                return buttons;
            }

            ComPtr<IUIAutomationCondition> single;
            const HRESULT result = automation->CreatePropertyCondition(
                UIA_NamePropertyId, nameValue, single.GetAddressOf());
            ::VariantClear(&nameValue);
            if (FAILED(result) || !single)
            {
                return buttons;
            }

            if (!nameCondition)
            {
                nameCondition = single;
                continue;
            }

            ComPtr<IUIAutomationCondition> combined;
            if (FAILED(automation->CreateOrCondition(
                    nameCondition.Get(),
                    single.Get(),
                    combined.GetAddressOf())) ||
                !combined)
            {
                return buttons;
            }

            nameCondition = combined;
        }

        VARIANT typeValue;
        ::VariantInit(&typeValue);
        typeValue.vt = VT_I4;
        typeValue.lVal = UIA_ButtonControlTypeId;

        ComPtr<IUIAutomationCondition> typeCondition;
        if (!nameCondition ||
            FAILED(automation->CreatePropertyCondition(
                UIA_ControlTypePropertyId,
                typeValue,
                typeCondition.GetAddressOf())) ||
            !typeCondition)
        {
            return buttons;
        }

        ComPtr<IUIAutomationCondition> buttonCondition;
        if (FAILED(automation->CreateAndCondition(
                nameCondition.Get(),
                typeCondition.Get(),
                buttonCondition.GetAddressOf())) ||
            !buttonCondition)
        {
            return buttons;
        }

        ComPtr<IUIAutomationElementArray> elements;
        if (FAILED(root->FindAll(
                TreeScope_Descendants,
                buttonCondition.Get(),
                elements.GetAddressOf())) ||
            !elements)
        {
            return buttons;
        }

        int length = 0;
        if (FAILED(elements->get_Length(&length)))
        {
            return buttons;
        }

        for (int index = 0; index < length; ++index)
        {
            ComPtr<IUIAutomationElement> element;
            if (FAILED(elements->GetElement(index, element.GetAddressOf())) ||
                !element)
            {
                continue;
            }

            const std::wstring name = ElementName(element.Get());
            if (name == L"Disconnect")
            {
                buttons.disconnect = element;
            }
            else if (name == L"Mute" || name == L"Unmute")
            {
                buttons.mute = element;
            }
            else if (name == L"Deafen" || name == L"Undeafen")
            {
                buttons.deafen = element;
            }
        }

        return buttons;
    }

    bool ReadPanelStateOnWindow(
        IUIAutomation* automation,
        HWND window,
        PanelState& state)
    {
        const ComPtr<IUIAutomationElement> root =
            ElementForWindow(automation, window);
        if (!root)
        {
            return false;
        }

        const PanelButtons buttons = FindPanelButtons(automation, root.Get());
        if (!buttons.disconnect && !buttons.mute && !buttons.deafen)
        {
            return false;
        }

        bool muteOn = false;
        bool deafenOn = false;
        const bool muteRead = ReadToggleState(buttons.mute.Get(), muteOn);
        const bool deafenRead = ReadToggleState(buttons.deafen.Get(), deafenOn);

        state.valid = true;
        state.connected = buttons.disconnect != nullptr;
        state.muted = muteRead && muteOn;
        state.deafened = deafenRead && deafenOn;
        return true;
    }

    bool TogglePanelButtonOnWindow(
        IUIAutomation* automation,
        HWND window,
        bool deafenButton,
        PanelState& state,
        std::wstring& buttonName)
    {
        const ComPtr<IUIAutomationElement> root =
            ElementForWindow(automation, window);
        if (!root)
        {
            return false;
        }

        const PanelButtons buttons = FindPanelButtons(automation, root.Get());
        IUIAutomationElement* target =
            deafenButton ? buttons.deafen.Get() : buttons.mute.Get();
        if (target == nullptr)
        {
            return false;
        }

        buttonName = ElementName(target);

        ComPtr<IUIAutomationTogglePattern> toggle;
        if (FAILED(target->GetCurrentPatternAs(
                UIA_TogglePatternId,
                __uuidof(IUIAutomationTogglePattern),
                reinterpret_cast<void**>(toggle.GetAddressOf()))) ||
            !toggle)
        {
            return false;
        }

        bool before = false;
        const bool hadBefore = ReadToggleState(target, before);
        if (FAILED(toggle->Toggle()))
        {
            return false;
        }

        // Discord re-renders the audio buttons when their state changes, which
        // invalidates previously obtained elements. Re-resolve them for each
        // poll; the walk is still cheap compared to the old panel lookup.
        for (int attempt = 0; attempt < 10; ++attempt)
        {
            ::Sleep(40);

            PanelState current{};
            if (!ReadPanelStateOnWindow(automation, window, current))
            {
                continue;
            }

            const bool targetState =
                deafenButton ? current.deafened : current.muted;
            if (!hadBefore || targetState != before)
            {
                state = current;
                return true;
            }
        }

        return false;
    }
}

namespace aether::media
{
    DiscordCallControl::~DiscordCallControl()
    {
        if (worker_.joinable())
        {
            worker_.join();
        }
    }

    void DiscordCallControl::SetNotifyWindow(HWND window, UINT message) noexcept
    {
        notifyWindow_ = window;
        notifyMessage_ = message;
    }

    bool DiscordCallControl::RequestEndCall()
    {
        return Request(Command::EndCall);
    }

    bool DiscordCallControl::RequestToggleMute()
    {
        return Request(Command::ToggleMute);
    }

    bool DiscordCallControl::RequestToggleDeafen()
    {
        return Request(Command::ToggleDeafen);
    }

    bool DiscordCallControl::RequestRefresh()
    {
        return Request(Command::Refresh);
    }

    DiscordVoiceState DiscordCallControl::State() const noexcept
    {
        const unsigned packed = state_.load(std::memory_order_acquire);

        DiscordVoiceState state;
        state.valid = (packed & kStateValid) != 0;
        state.connected = (packed & kStateConnected) != 0;
        state.muted = (packed & kStateMuted) != 0;
        state.deafened = (packed & kStateDeafened) != 0;
        return state;
    }

    bool DiscordCallControl::Request(Command command)
    {
        bool expected = false;
        if (!busy_.compare_exchange_strong(expected, true))
        {
            return false;
        }

        if (worker_.joinable())
        {
            worker_.join();
        }

        try
        {
            worker_ = std::thread([this, command]()
            {
                RunRequest(command);
                busy_.store(false, std::memory_order_release);
            });
        }
        catch (...)
        {
            busy_.store(false, std::memory_order_release);
            return false;
        }

        return true;
    }

    void DiscordCallControl::RunRequest(Command command)
    {
        const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comResult);
        if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
        {
            return;
        }

        bool performed = false;
        PanelState panel{};
        std::wstring toggledButton;

        ComPtr<IUIAutomation> automation;
        if (SUCCEEDED(::CoCreateInstance(
                __uuidof(CUIAutomation),
                nullptr,
                CLSCTX_INPROC_SERVER,
                __uuidof(IUIAutomation),
                reinterpret_cast<void**>(automation.GetAddressOf()))) &&
            automation)
        {
            std::vector<HWND> windows;
            ::EnumWindows(
                &CollectDiscordWindows,
                reinterpret_cast<LPARAM>(&windows));

            if (command == Command::Refresh)
            {
                bool anyRead = false;
                PanelState fallback{};
                for (HWND window : windows)
                {
                    PanelState current{};
                    if (!ReadPanelStateOnWindow(
                            automation.Get(), window, current))
                    {
                        continue;
                    }

                    anyRead = true;
                    fallback = current;
                    if (current.connected)
                    {
                        panel = current;
                        performed = true;
                        break;
                    }
                }

                if (!performed && anyRead)
                {
                    // Discord is running but not connected to a voice channel.
                    panel = fallback;
                    performed = true;
                }
                else if (!performed && windows.empty())
                {
                    // No Discord window at all: clear any call state the
                    // island synthesized from an earlier session.
                    panel.valid = true;
                    panel.connected = false;
                    performed = true;
                }
            }
            else
            {
                for (HWND window : windows)
                {
                    switch (command)
                    {
                    case Command::EndCall:
                        performed = InvokeDisconnectOnWindow(
                            automation.Get(), window);
                        break;

                    case Command::ToggleMute:
                        performed = TogglePanelButtonOnWindow(
                            automation.Get(), window, false, panel, toggledButton);
                        break;

                    case Command::ToggleDeafen:
                        performed = TogglePanelButtonOnWindow(
                            automation.Get(), window, true, panel, toggledButton);
                        break;

                    case Command::Refresh:
                        break;
                    }

                    if (performed)
                    {
                        break;
                    }
                }
            }
        }

        if (comInitialized)
        {
            ::CoUninitialize();
        }

        switch (command)
        {
        case Command::EndCall:
            if (performed)
            {
                utils::Logger::Instance().Info(
                    L"Discord end-call request invoked the Disconnect button.");
            }
            else
            {
                utils::Logger::Instance().Warning(
                    L"Discord end-call request could not find an invokable "
                    L"Disconnect button.");
            }
            break;

        case Command::ToggleMute:
            if (performed && panel.valid)
            {
                utils::Logger::Instance().Info(
                    L"Discord microphone toggled through UI Automation via '" +
                    toggledButton + L"' (muted=" +
                    std::wstring(panel.muted ? L"1" : L"0") + L", deafened=" +
                    std::wstring(panel.deafened ? L"1" : L"0") + L").");
                PublishState(true, panel.connected, panel.muted, panel.deafened);
            }
            else
            {
                utils::Logger::Instance().Warning(
                    L"Discord microphone toggle could not find the Mute button.");
            }
            break;

        case Command::ToggleDeafen:
            if (performed && panel.valid)
            {
                utils::Logger::Instance().Info(
                    L"Discord deafen toggled through UI Automation via '" +
                    toggledButton + L"' (muted=" +
                    std::wstring(panel.muted ? L"1" : L"0") + L", deafened=" +
                    std::wstring(panel.deafened ? L"1" : L"0") + L").");
                PublishState(true, panel.connected, panel.muted, panel.deafened);
            }
            else
            {
                utils::Logger::Instance().Warning(
                    L"Discord deafen toggle could not find the Deafen button.");
            }
            break;

        case Command::Refresh:
            if (performed && panel.valid)
            {
                PublishState(
                    true, panel.connected, panel.muted, panel.deafened);
            }
            break;
        }
    }

    void DiscordCallControl::PublishState(
        bool valid,
        bool connected,
        bool muted,
        bool deafened) noexcept
    {
        unsigned packed = 0;
        if (valid)
        {
            packed |= kStateValid;
        }
        if (connected)
        {
            packed |= kStateConnected;
        }
        if (muted)
        {
            packed |= kStateMuted;
        }
        if (deafened)
        {
            packed |= kStateDeafened;
        }

        state_.store(packed, std::memory_order_release);

        // Post on every publish, even when the packed state is unchanged:
        // the UI handler counts consecutive "not connected" refreshes before
        // dropping a call (Discord briefly rebuilds its panel at times), and
        // that count can only advance if repeated refreshes keep arriving.
        // The handler itself ignores unchanged mute/deafen values, so this
        // does not cause spurious redraws.
        PostNotification();
    }

    void DiscordCallControl::PostNotification() noexcept
    {
        if (notifyWindow_ != nullptr &&
            notifyMessage_ != 0 &&
            ::IsWindow(notifyWindow_) != FALSE)
        {
            ::PostMessageW(notifyWindow_, notifyMessage_, 0, 0);
        }
    }
}
