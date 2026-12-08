# Aether Island

![Release](https://img.shields.io/github/v/release/damisaviola/AetherIsland?style=flat-square)
![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0078D4?style=flat-square)
![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)

**Aether Island** adalah aplikasi Windows native terinspirasi Dynamic Island:
*floating pill* interaktif di atas layar untuk menampilkan dan mengontrol
media yang sedang diputar, langsung dari sesi Windows System Media Transport
Controls (SMTC) — tanpa membuka aplikasi pemutarnya.

## Unduh

| File | Keterangan |
| --- | --- |
| `AetherIsland-v1.0.0-win-x64.zip` | Versi portabel. Ekstrak, jalankan `AetherIsland.exe`. |
| `AetherIsland-v1.0.0-win-x64.msix` | Paket MSIX *unsigned* untuk pengujian. |

Unduhan tersedia di halaman
[Releases](https://github.com/damisaviola/AetherIsland/releases).
Persyaratan: **Windows 11 x64**.

> Paket MSIX pada release ini belum ditandatangani sertifikat publik, sehingga
> hanya dapat dipasang pada mesin yang mempercayai sertifikat signing-nya.
> Untuk penggunaan umum, gunakan file ZIP.

## Fitur Utama

- **Tiga state island** — idle (jam + indikator baterai), compact (artwork +
  bar frekuensi), dan expanded (detail media + kontrol).
- **Media real-time dari SMTC** — judul, artis, album, artwork, timeline, dan
  status playback mengikuti sesi aktif Windows.
- **Kontrol transport** — previous, play/pause, next, serta seek dengan
  klik/drag pada progress bar.
- **Visualisasi audio asli** — bar frekuensi mengikuti spektrum audio via
  WASAPI loopback + FFT.
- **UI panggilan suara** — nama peserta/channel, timer, serta kontrol
  mikrofon/deafen melalui sesi SMTC atau deteksi Discord.
- **Tray menu** — pratinjau Idle/Compact/Expanded, autostart *Start with
  Windows*, dan Exit.
- **Native & ringan** — Win32 + Direct2D/DirectWrite, tanpa fokus keyboard,
  selalu di atas, transparan per-piksel, dan sadar DPI.

## Persyaratan

- Windows 11 x64
- Visual Studio 2026 dengan workload **Desktop development with C++**
- MSVC v145 toolset
- Windows 11 SDK `10.0.26100.0`

## Build

### Visual Studio

1. Buka `AetherIsland.sln`.
2. Pilih konfigurasi `Debug`/`Release`, platform `x64`.
3. Build dengan `Ctrl+Shift+B`, jalankan dengan `F5`.

### Command Line

Dari Developer PowerShell for Visual Studio:

```powershell
msbuild AetherIsland.sln /m /p:Configuration=Release /p:Platform=x64
```

Hasil build: `bin\x64\Release\AetherIsland.exe`

## Penggunaan

Jalankan `AetherIsland.exe`. Island mengikuti sesi media yang aktif:

| Aksi | Hasil |
| --- | --- |
| Klik pill | Beralih compact ↔ expanded |
| Klik/drag progress bar | Seek ke posisi tertentu |
| Klik kanan ikon tray | Menu Idle/Compact/Expanded, autostart, Exit |
| Double-click ikon tray | Keluar dari aplikasi |

Log aplikasi tersimpan di `%LOCALAPPDATA%\AetherIsland\AetherIsland.log`.

## Pengemasan MSIX

```powershell
# Build paket (belum ditandatangani)
.\packaging\build-msix.ps1

# Sertifikat dev + sign + install
.\packaging\build-msix.ps1 -CreateDevCertificate -Install
```

Manifest (`packaging/AppxManifest.xml`) mendeklarasikan capability
`runFullTrust` dan `globalMediaControl` untuk akses SMTC sebagai aplikasi
terpaket. Distribusi publik memerlukan sertifikat tepercaya atau submission
Microsoft Store.

## Arsitektur

```text
src/
├── main.cpp                  # Entry point (wWinMain)
├── core/                     # Lifecycle, model state, konfigurasi
├── media/                    # SMTC, level audio, sesi panggilan suara
├── rendering/                # Direct2D/DirectWrite, layout, surface
├── window/                   # Window Win32, tray, input, message loop
└── utils/                    # Logger & helper
```

Stack teknologi: **C++20 · Win32 API · C++/WinRT · Direct2D/DirectWrite ·
MSBuild/MSVC**. Tidak ada dependensi paket eksternal.

## Keterbatasan

- Kontrol playback bergantung pada dukungan aplikasi sumber melalui SMTC.
- Klik di luar island belum menutup state expanded.
- Island memilih monitor berdasarkan posisi kursor saat startup.
- Deteksi webcam belum tersedia.
- Album pada sumber browser sering kosong — bergantung pada metadata sumber.

## Pemecahan Masalah

| Masalah | Solusi |
| --- | --- |
| Toolset/SDK tidak ditemukan | Pasang workload *Desktop development with C++* dan Windows 11 SDK `10.0.26100.0` via Visual Studio Installer |
| Island selalu idle | Pastikan ada media yang diputar dan menerbitkan sesi SMTC, lalu periksa log |
| `Add-AppxPackage` gagal `0x800B0109` | Impor sertifikat signing ke `LocalMachine\TrustedPeople` dari PowerShell elevated |
| Error Direct2D/DirectWrite | Periksa nilai `HRESULT` di log dan perbarui driver grafis |

## Status

Versi `1.0.0` — seluruh fase pengembangan (1–8) selesai, termasuk validasi
pengemasan MSIX dan performa. Rincian implementasi tersedia di
[`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md).
