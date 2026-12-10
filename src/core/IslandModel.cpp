#include "core/IslandModel.h"

namespace aether::core
{
    const wchar_t* ToString(IslandMode mode) noexcept
    {
        switch (mode)
        {
        case IslandMode::Idle:
            return L"Idle";
        case IslandMode::Compact:
            return L"Compact";
        case IslandMode::Expanded:
            return L"Expanded";
        case IslandMode::IdlePanel:
            return L"IdlePanel";
        }

        return L"Unknown";
    }
}
