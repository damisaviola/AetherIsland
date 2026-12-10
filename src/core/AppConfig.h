#pragma once

namespace aether::config
{
    inline constexpr wchar_t kApplicationName[] = L"Aether Island";
    inline constexpr wchar_t kWindowClassName[] = L"AetherIsland.MainWindow";
    inline constexpr wchar_t kLogDirectoryName[] = L"AetherIsland";
    inline constexpr wchar_t kLogFileName[] = L"AetherIsland.log";
    inline constexpr wchar_t kTrayTooltip[] = L"Aether Island - right-click to exit";

    // Island geometry in device-independent pixels (96 DPI baseline).
    inline constexpr int kIdleCapsuleWidth = 200;
    inline constexpr int kIdleCapsuleHeight = 32;
    inline constexpr int kCompactCapsuleWidth = 200;
    inline constexpr int kCompactCapsuleHeight = 32;
    inline constexpr int kExpandedCapsuleWidth = 340;
    inline constexpr int kExpandedCapsuleHeight = 168;
    // The idle panel shares the expanded width but is taller to fit the
    // calendar plus volume/brightness sliders without crowding.
    inline constexpr int kIdlePanelCapsuleHeight = 200;
    inline constexpr int kExpandedCornerRadius = 26;
    inline constexpr int kTopOffset = 10;

    // Transparent padding around the capsule inside the layered surface.
    // The island intentionally has no drop shadow.
    inline constexpr int kSurfaceMargin = 12;
}
