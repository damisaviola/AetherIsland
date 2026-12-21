# Aether Island

![Release](https://img.shields.io/github/v/release/damisaviola/AetherIsland?style=flat-square)
![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0078D4?style=flat-square)
![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)

**Aether Island** is a native Windows application inspired by Dynamic Island:
an interactive floating pill at the top of the screen for viewing and
controlling the media currently playing, directly from Windows System Media
Transport Controls (SMTC) sessions — without opening the player app.

## Download

| File | Description |
| --- | --- |
| `AetherIsland-v1.3.0-win-x64.exe` | Standalone portable build. Run `AetherIsland.exe`. |
| `AetherIsland-v1.3.0-win-x64.zip` | Portable build with README. Extract it and run `AetherIsland.exe`. |
| `AetherIsland-v1.3.0-win-x64.msix` | Unsigned MSIX package, for testing only. |

Downloads are available on the
[Releases](https://github.com/damisaviola/AetherIsland/releases) page.
Requires **Windows 11 x64**.

> The MSIX in this release is not signed with a public certificate, so it can
> only be installed on machines that trust its signing certificate. For
> general use, download the ZIP instead.

## Key Features

- **Three island states** — idle (clock glyph + time, plus a battery readout
  on devices that have a battery), compact (artwork + frequency bars), and
  expanded (media details + controls).
- **Idle panel** — clicking the idle pill opens a detail panel at the
  expanded size: a mini calendar of the current month (locale-aware first
  weekday, today highlighted), the time and date, battery percent with
  charging state or estimated runtime left on devices with a battery (hidden
  on desktops without one), and four quick-toggle chips —
  Wi-Fi, Bluetooth, Airplane mode, and Dark theme. Radio states are read
  back from Windows after every toggle (and refreshed on external changes
  via radio events), so the chips always show the real state; unavailable
  radios render dimmed. All radio work is asynchronous and the settled
  panel runs no animation loop, keeping it instant and featherweight.
  Between the battery row and the chips sit two icon sliders — master
  volume (WASAPI; click the speaker icon to mute) and display brightness
  (WMI) — with thin tracks, green fill, and a white thumb that grows on
  hover/drag. Dragging updates the fill instantly while hardware writes
  are quantized (volume) or throttled on a worker thread (brightness), so
  motion stays smooth
  with no input lag; releasing a slider reads the authoritative value
  back from the system.
- **Inline mini OSD** — when volume, mute, or brightness changes while the
  island is idle or showing the compact media pill, the pill crossfades to
  a full-pill fill (edge-to-edge level bar with automatic dark/light
  contrast inversion on the icon and percentage), then fades back after a
  short hold. Volume and mute ride the WASAPI change callback; brightness
  is polled by the existing WMI worker every 300 ms *only while the idle or
  compact pill is visible*, so FN keys and the Windows slider sync without
  touching the UI thread. On devices with a battery, plugging or unplugging
  the charger uses the same full-pill OSD — plugging in surges a green
  charging fill left-to-right up to the current battery level with a soft
  shimmer (*Charging* + percentage), while unplugging drains the green
  overlay right-to-left to reveal the remaining battery level (*On battery*
  + percentage, red at ≤20%) — triggered instantly by the Windows
  power-status broadcast (with the idle timer as a fallback). While a song
  is playing in compact mode, artwork and equalizer fade out underneath the
  OSD and back in afterward; fades and sweeps run on high-resolution timing
  with smooth easing at ~60 fps, and the hidden compact content is skipped
  so the animation stays light.
- **Real-time SMTC media** — title, artist, album, artwork, timeline, and
  playback status follow the active Windows session.
- **Transport controls** — previous, play/pause, next, plus seek by clicking
  or dragging the progress bar.
- **Real audio visualization** — frequency bars driven by the actual audio
  spectrum via WASAPI loopback + FFT. During voice calls the bars switch to
  the default communications microphone, so they react to your own voice
  (like Discord's in-call meter) and stay flat/grey while muted.
- **Apple Split Dynamic Island (multi-activity)** — when a voice call
  (Discord, Zoom, Teams, etc.) and music playback run at the same time,
  the island splits into a centered main pill plus a detached circular
  satellite bubble on the right showing the second activity (album artwork
  or pulsing call orb). Clicking the bubble switches focus and morphs
  smoothly between Call controls and Music controls in one click; right-
  clicking the pill opens Control Center (`IdlePanel`) at any time while
  keeping the live call or song in the floating satellite bubble.
- **Apple-style Voice Call UI** — redesigned compact call pill (glowing
  green call badge, live indicator dot, tabular call timer, and 6-bar
  spectral equalizer) and expanded call card (glossy Discord Blurple orb
  with dual speaking ripples, 3-bar signal strength + status eyebrow,
  server + channel metadata, recessed 7-bar spectral equalizer pill, and
  three symmetrical Apple-glass action pills for Mute, Deafen, and End
  Call with SF-Symbols-style cutout icons). For Discord voice calls, all
  three controls act directly on Discord's voice-panel buttons via a
  persistent UI Automation worker thread (no synthetic keyboard shortcuts),
  reading back authoritative mute/deafen/connected state.
- **Smooth, featherweight animations** — transitions and waveform physics
  run on microsecond `QueryPerformanceCounter` timing driven by an 8 ms
  high-resolution waitable timer, cached Direct2D geometries/brushes
  (eliminating per-frame allocations and settled offscreen layers), zero-
  allocation FFT buffers, and automatic idle redraw skipping during silent
  stretches of a call.
- **Tray menu** — Idle/Compact/Expanded previews, *Start with Windows*
  autostart toggle, and Exit.
- **Native and lightweight** — Win32 + Direct2D/DirectWrite, never steals
  keyboard focus, always on top, per-pixel transparent, DPI-aware.

## Requirements

- Windows 11 x64
- Visual Studio 2026 with the **Desktop development with C++** workload
- MSVC v145 toolset
- Windows 11 SDK `10.0.26100.0`

## Build

### Visual Studio

1. Open `AetherIsland.sln`.
2. Select the `Debug`/`Release` configuration and the `x64` platform.
3. Build with `Ctrl+Shift+B`, run with `F5`.

### Command Line

From a Developer PowerShell for Visual Studio:

```powershell
msbuild AetherIsland.sln /m /p:Configuration=Release /p:Platform=x64
```

Output: `bin\x64\Release\AetherIsland.exe`

## Usage

Run `AetherIsland.exe`. The island follows the active media session:

| Action | Result |
| --- | --- |
| Click the pill | Toggle compact ↔ expanded (or open Control Center from idle) |
| Click the satellite bubble | Switch focus & expand the secondary activity (Call ↔ Music) |
| Right-click the pill | Toggle Control Center (`IdlePanel`) anytime |
| Click/drag the progress bar | Seek to a position |
| Right-click the tray icon | Idle/Compact/Expanded/Control Center menu, autostart, Exit |
| Double-click the tray icon | Quit the application |

Application logs are written to `%LOCALAPPDATA%\AetherIsland\AetherIsland.log`.

## MSIX Packaging

```powershell
# Build the package (unsigned)
.\packaging\build-msix.ps1

# Dev certificate + sign + install
.\packaging\build-msix.ps1 -CreateDevCertificate -Install
```

The manifest (`packaging/AppxManifest.xml`) declares the `runFullTrust` and
`globalMediaControl` capabilities for SMTC access as a packaged app. Public
distribution requires a trusted certificate or Microsoft Store submission.

## Architecture

```text
src/
├── main.cpp                  # Entry point (wWinMain)
├── core/                     # Lifecycle, state model, configuration
├── media/                    # SMTC, audio levels, voice call sessions
├── rendering/                # Direct2D/DirectWrite, layout, surface
├── window/                   # Win32 window, tray, input, message loop
└── utils/                    # Logger & helpers
```

Tech stack: **C++20 · Win32 API · C++/WinRT · Direct2D/DirectWrite ·
MSBuild/MSVC**. No external package dependencies.

## Limitations

- Playback controls depend on SMTC support in the source app.
- Clicking outside the island does not yet close the expanded state.
- The island selects its monitor from the cursor position at startup.
- Webcam detection is not available yet.
- Album metadata from browser sources is often empty — it depends on the
  source.

## Troubleshooting

| Problem | Solution |
| --- | --- |
| Toolset/SDK not found | Install the *Desktop development with C++* workload and Windows 11 SDK `10.0.26100.0` via Visual Studio Installer |
| Island always idle | Make sure media is playing and publishing an SMTC session, then check the log |
| `Add-AppxPackage` fails with `0x800B0109` | Import the signing certificate into `LocalMachine\TrustedPeople` from an elevated PowerShell |
| Direct2D/DirectWrite errors | Check the `HRESULT` values in the log and update your graphics driver |

## Status

Version `1.3.0` — all development phases (1–8) are complete, including MSIX
packaging and performance validation. Implementation details are available
in [`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md).
