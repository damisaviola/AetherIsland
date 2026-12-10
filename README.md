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
| `AetherIsland-v1.2.0-win-x64.exe` | Standalone portable build. Run `AetherIsland.exe`. |
| `AetherIsland-v1.2.0-win-x64.zip` | Portable build with README. Extract it and run `AetherIsland.exe`. |
| `AetherIsland-v1.2.0-win-x64.msix` | Unsigned MSIX package, for testing only. |

Downloads are available on the
[Releases](https://github.com/damisaviola/AetherIsland/releases) page.
Requires **Windows 11 x64**.

> The MSIX in this release is not signed with a public certificate, so it can
> only be installed on machines that trust its signing certificate. For
> general use, download the ZIP instead.

## Key Features

- **Three island states** — idle (clock glyph + time + battery), compact
  (artwork + frequency bars), and expanded (media details + controls).
- **Idle panel** — clicking the idle pill opens a detail panel at the
  expanded size: a mini calendar of the current month (locale-aware first
  weekday, today highlighted), the time and date, battery percent with
  charging state or estimated runtime left, and four quick-toggle chips —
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
  island is idle, the pill crossfades from the clock to a transient
  icon + track + percentage readout, then fades back after a short hold.
  Volume and mute ride the WASAPI change callback; brightness is polled by
  the existing WMI worker every 300 ms *only while idle*, so FN keys and the
  Windows slider sync without touching the UI thread. Fades, a tiny scale,
  and smoothed bar motion run on the normal animation pump, which parks
  itself again once the OSD is gone.
- **Real-time SMTC media** — title, artist, album, artwork, timeline, and
  playback status follow the active Windows session.
- **Transport controls** — previous, play/pause, next, plus seek by clicking
  or dragging the progress bar.
- **Real audio visualization** — frequency bars driven by the actual audio
  spectrum via WASAPI loopback + FFT. During voice calls the bars switch to
  the default communications microphone, so they react to your own voice
  (like Discord's in-call meter) and stay flat/grey while muted.
- **Voice call UI** — participant/channel name, call timer, microphone and
  deafen controls via SMTC sessions or Discord detection, plus an end-call
  button drawn from `assets/icons/end-call-icon.png`. For Discord voice
  calls, all three call controls act on the client's own voice-panel buttons
  through UI Automation (end call presses *Disconnect*; mute/deafen toggle
  the *Mute* / *Deafen* buttons in place — no synthetic keyboard shortcuts,
  so no stray terminal windows). The island reads Discord's real
  mute/deafen state back (on toggle and on a ~1 s poll while in a call,
  ~3 s otherwise) and syncs its icons to it; the presence of the *Disconnect*
  button also detects a voice connection directly, so even a silent call
  (no audio flowing) shows the call UI.
- **Hover tooltips** — hovering any expanded control shows a small label
  naming the action (Previous, Play/Pause, Next, Mute/Unmute,
  Deafen/Undeafen, End call).
- **Instant animations** — state transitions are driven by a dedicated
  8 ms high-resolution waitable timer (instead of the ~15.6 ms system
  `WM_TIMER` tick), start moving on the same click that triggers them, and
  reuse a grow-only layered surface, so expanding, collapsing, and hover
  feedback feel immediate.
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
| Click the pill | Toggle compact ↔ expanded |
| Click/drag the progress bar | Seek to a position |
| Right-click the tray icon | Idle/Compact/Expanded menu, autostart, Exit |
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

Version `1.2.0` — all development phases (1–8) are complete, including MSIX
packaging and performance validation. Implementation details are available
in [`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md).
