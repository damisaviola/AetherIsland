# Aether Island

Aether Island adalah aplikasi desktop Windows native yang terinspirasi dari
Apple Dynamic Island. Tujuannya adalah menampilkan *floating pill* interaktif
di bagian atas layar untuk menampilkan dan mengontrol aktivitas musik dari
aplikasi yang mendukung Windows System Media Transport Controls (SMTC).

> **Status saat ini: Fase 8 - Penyelesaian (selesai).**
> Semua fase selesai: island native Win32 dengan SMTC *real-time*, kontrol
> transport, album artwork, animasi, autostart opsional, dan paket MSIX yang
> terverifikasi berjalan (termasuk akses SMTC untuk aplikasi terpaket lewat
> `globalMediaControl`).

## Unduh

Versi terbaru dapat diunduh dari halaman
[Releases](https://github.com/damisaviola/AetherIsland/releases) GitHub:

- **`AetherIsland-v1.0.0-win-x64.zip`** — arsip portabel berisi
  `AetherIsland.exe`. Cukup ekstrak lalu jalankan file tersebut; tidak perlu
  instalasi.
- **`AetherIsland-v1.0.0-win-x64.msix`** — paket MSIX (*unsigned*) untuk
  pengujian. Paket ini hanya dapat dipasang pada mesin yang mempercayai
  sertifikat *code-signing* yang menandatanganinya.

Persyaratan untuk menjalankan versi unduhan: Windows 11 x64.

## Fitur Saat Ini

- Aplikasi native Win32 dengan *entry point* `wWinMain`.
- Konfigurasi C++20 dengan target Windows 11 x64.
- Inisialisasi C++/WinRT dan pemeriksaan proyeksi *runtime*.
- Kapsul island tanpa border di tengah atas *working area* monitor.
- Selalu di atas (*always-on-top*) tanpa title bar dan tanpa muncul di
  taskbar/Alt+Tab.
- Tidak mengambil fokus keyboard saat muncul atau diklik.
- Jendela di sekitarnya transparan dengan alpha per-piksel.
- Direct2D dan DirectWrite untuk kapsul, teks, waveform frekuensi, dan ikon
  vektor.
- State idle, compact, dan expanded dengan data media asli dari SMTC.
- Album artwork asli dari SMTC (300×300 pada Spotify) yang di-*crop*
  aspect-fill dengan sudut membulat; sumber tanpa thumbnail memakai
  placeholder. Pill compact yang sedang memutar hanya menampilkan artwork +
  bar frekuensi yang berkelompok rapi (tanpa judul/artis); menekan pill
  membuka expanded berisi detail judul, artis/channel, dan album bila ada.
- Tombol previous, play/pause, dan next mengirim perintah SMTC nyata
  (`TrySkipPreviousAsync`, `TryTogglePlayPauseAsync`, `TrySkipNextAsync`) ke
  sesi yang sedang ditampilkan; ikon play/pause mengikuti status playback.
- Sesi panggilan suara mengubah island menjadi UI panggilan: nama
  peserta/channel/server, label aplikasi + timer panggilan, dan tombol
  mikrofon, deafen, serta akhiri panggilan dengan ikon *line* modern
  (status muted/deafened tercermin sebagai slash + latar merah). Aplikasi
  yang mempublikasikan sesi SMTC (Zoom/Teams/dll.) dikontrol lewat SMTC;
  Discord yang tidak mempublikasikan sesi voice untuk SMTC dideteksi dari
  sesi capture mikrofon aktifnya, dengan nama server dari judul window dan
  toggle mikrofon/deafen lewat shortcut Discord (Ctrl+Shift+M/D).
- Progress bar dapat di-seek: klik untuk lompat ke posisi itu, atau drag
  (scrub dengan pratinjau waktu) lalu lepas untuk mengirim posisi via
  `TryChangePlaybackPositionAsync` — hanya saat lagu sedang diputar
  (saat paused langsung kembali ke idle).
- Idle state menampilkan jam digital (HH:MM) di kiri dan indikator baterai
  minimalis (persen + ikon baterai) di kanan saat tidak ada sesi media.
  Ikon baterai beranimasi: bolt berdenyut + shimmer saat charging (hijau,
  termasuk plugged-in 100%), *breathing* lembut saat discharging, dan kedip
  merah saat ≤20%; titik dua jam berdenyut tiap detik. Timer 1 detik khusus
  idle memperbaruinya tiap menit atau saat persen/status baterai berubah
  dan berhenti di luar idle. Saat tidak ada yang diputar — termasuk paused —
  island langsung diarahkan ke idle, dan menekan island saat idle tidak
  membuka media apa pun. Ukuran kapsul diperkecil menyerupai pill referensi
  yang ramping: idle dan compact sama-sama 200×32 (pill yang sedang memutar
  tidak membesar dari idle; artwork/thumbnail menyesuaikan di ujung pill),
  expanded 340×168 DIP.
- Klik kapsul untuk berpindah compact/expanded.
- Integrasi Windows System Media Transport Controls (SMTC) melalui worker
  thread terpisah; UI hanya membaca snapshot yang sudah dipublikasikan.
- Sesi media terpilih mengikuti sesi aktif Windows, dengan fallback ke sesi
  yang sedang playing; saat tidak ada yang dimainkan (termasuk paused)
  island kembali ke idle jam+baterai.
- Menu tray menyediakan pratinjau **Idle**, **Compact**, dan **Expanded**.
- Layout responsif mengikuti DPI; diverifikasi pada DPI 96, 120, 144, dan 192.
- Tanpa drop shadow; kapsul digambar pipih dengan border tipis.
- Ukuran island mengikuti DPI monitor.
- Reposisi otomatis saat DPI, resolusi, atau working area berubah.
- Ikon tray dengan menu **Exit Aether Island**.
- Logging UTF-8 ke `%LOCALAPPDATA%\AetherIsland\AetherIsland.log`.
- Struktur source terpisah untuk core, window, rendering, media, dan utilities.

## Stack Teknologi

| Teknologi | Kegunaan |
| --- | --- |
| C++20 | Bahasa implementasi |
| Win32 API | Manajemen window dan message loop |
| C++/WinRT | Akses Windows Runtime |
| Windows SDK | Header/library Win32 dan C++/WinRT |
| Win32 layered window | Presentasi transparan via `UpdateLayeredWindow` |
| Direct2D / DirectWrite | Rendering bentuk, teks, dan ikon vektor |
| DWM API | Efek komposisi window (direncanakan) |
| MSBuild / MSVC | Sistem build dan compiler |
| NuGet | Dicadangkan untuk dependensi yang benar-benar dibutuhkan |

Fase 2-4 memakai proyeksi C++/WinRT yang disertakan Windows SDK,
`WindowsApp.lib`, `d2d1.lib`, dan `dwrite.lib`; belum ada paket NuGet eksternal
yang diperlukan. Ini menjaga build tetap sederhana dan tidak menambah
dependensi jaringan.

## Lingkungan Pengembangan Terverifikasi

Lingkungan yang diperiksa:

- Visual Studio Community 2026 `18.12.1`
- MSVC toolset `14.52.37025` (`v145`)
- Windows SDK `10.0.26100.0`
- Windows 11 x64
- Display scaling 125% (DPI 120) untuk verifikasi visual utama
- Layout dan renderer diuji pada DPI 96, 120, 144, dan 192 melalui simulasi
  skala DPI

Jika memakai Visual Studio atau Windows SDK lain, sesuaikan
`PlatformToolset` dan `WindowsTargetPlatformVersion` di
`AetherIsland.vcxproj`.

## Persyaratan

- Windows 11 x64.
- Visual Studio Community dengan workload **Desktop development with C++**.
- MSVC v145 toolset atau kompatibel.
- Windows 11 SDK `10.0.26100.0`.
- Git opsional untuk version control.

## Cara Build

### Visual Studio

1. Buka `AetherIsland.sln`.
2. Pilih konfigurasi `Debug` dan platform `x64`.
3. Build solution dengan `Ctrl+Shift+B`.
4. Jalankan dengan `F5` atau `Ctrl+F5`.

### Command Line

Jalankan dari Developer PowerShell for Visual Studio:

```powershell
msbuild AetherIsland.sln /m /p:Configuration=Debug /p:Platform=x64
```

Atau gunakan path MSBuild secara langsung:

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" `
  AetherIsland.sln /m /p:Configuration=Debug /p:Platform=x64
```

Output build berada di:

```text
bin\x64\Debug\AetherIsland.exe
```

### Release

```powershell
msbuild AetherIsland.sln /m /p:Configuration=Release /p:Platform=x64
```

Output Release berada di `bin\x64\Release\AetherIsland.exe`.

## Menjalankan Aplikasi

```powershell
.\bin\x64\Debug\AetherIsland.exe
```

Island mengikuti sesi media Windows yang aktif: tanpa sesi media tampil
idle, sesi yang muncul membuat island tampil compact dengan judul dan artis
nyata. Klik kapsul untuk membuka expanded state; klik area body expanded
untuk kembali ke compact. Menu tray menyediakan pratinjau **Idle**,
**Compact**, dan **Expanded**.

Untuk keluar, klik kanan ikon tray **Aether Island** lalu pilih
**Exit Aether Island**, atau double-click ikon tray tersebut. Toggle tray
**Start with Windows** memasang/melepas autostart (`HKCU\...\Run`).

Log aplikasi:

```text
%LOCALAPPDATA%\AetherIsland\AetherIsland.log
```

## Pengemasan (MSIX)

Aplikasi dapat dijalankan langsung sebagai exe unpackaged, atau dipaketkan
sebagai MSIX full-trust. Manifest di `packaging/AppxManifest.xml`
mendeklarasikan capability `runFullTrust` dan `globalMediaControl` (wajib
untuk akses SMTC dari aplikasi terpaket).

```powershell
# Build saja (belum ditandatangani) -> packaging\build\AetherIsland.msix
.\packaging\build-msix.ps1

# Sertifikat dev self-signed + sign + install (butuh kepercayaan sertifikat
# di LocalMachine\TrustedPeople; impor dari shell elevated)
.\packaging\build-msix.ps1 -CreateDevCertificate -Install
```

Paket hasil `build-msix.ps1` terverifikasi dapat diinstall, berjalan dari
`WindowsApps`, dan mengakses SMTC (termasuk artwork dan kontrol transport).
Untuk distribusi publik gunakan sertifikat code-signing tepercaya atau
submission Microsoft Store; sertifikat dev self-signed hanya untuk mesin
sendiri. Uninstall: `Remove-AppxPackage -Package (Get-AppxPackage AetherIsland).PackageFullName`.

## Arsitektur Proyek

```text
AetherIsland/
├── AetherIsland.sln
├── AetherIsland.vcxproj
├── AetherIsland.vcxproj.filters
├── README.md
├── assets/
│   ├── fonts/
│   └── icons/
├── docs/
│   └── IMPLEMENTATION_PLAN.md
├── packaging/
│   ├── AppxManifest.xml
│   └── build-msix.ps1
├── src/
│   ├── main.cpp
│   ├── AetherIsland.manifest
│   ├── core/
│   │   ├── Application.cpp
│   │   ├── Application.h
│   │   ├── AppConfig.h
│   │   ├── IslandModel.cpp
│   │   └── IslandModel.h
│   ├── media/
│   │   ├── AudioLevelService.cpp
│   │   ├── AudioLevelService.h
│   │   ├── MediaSessionService.cpp
│   │   ├── MediaSessionService.h
│   │   ├── VoiceSessionService.cpp
│   │   └── VoiceSessionService.h
│   ├── rendering/
│   │   ├── IslandLayout.cpp
│   │   ├── IslandLayout.h
│   │   ├── IslandRenderer.cpp
│   │   ├── IslandRenderer.h
│   │   ├── LayeredSurface.cpp
│   │   └── LayeredSurface.h
│   ├── window/
│   │   ├── WindowManager.cpp
│   │   └── WindowManager.h
│   └── utils/
│       ├── Logger.cpp
│       └── Logger.h
└── tests/           (direncanakan)
```

Tanggung jawab tiap folder:

- `core`: lifecycle aplikasi, inisialisasi WinRT, model state island, dan
  konfigurasi stabil.
- `window`: registrasi window, perilaku layered window, penempatan monitor,
  input dan hit testing, integrasi tray, dan message loop.
- `rendering`: renderer Direct2D/DirectWrite, layout engine responsif, dan
  layered surface dengan premultiplied alpha.
- `media`: penemuan sesi SMTC, pemetaan metadata, level audio (WASAPI), dan
  deteksi sesi panggilan suara.
- `utils`: diagnostik dan helper yang dapat dipakai ulang.

## Konfigurasi Visual Studio

Project sudah dikonfigurasi dengan:

- Konfigurasi: `Debug` dan `Release`.
- Platform: `x64`.
- Standar bahasa: C++20.
- Character set: Unicode.
- Level warning: `/W4`, SDL checks, dan conformance mode.
- Subsystem: Windows.
- Runtime library default Visual Studio (`/MDd` dan `/MD`).
- Include path C++/WinRT dari Windows SDK.
- `WindowsApp.lib` untuk aktivasi Windows Runtime.
- `Shcore.lib` untuk pembacaan DPI monitor.
- `d2d1.lib` dan `dwrite.lib` untuk Direct2D dan DirectWrite.
- Custom application manifest untuk DPI awareness, dukungan Windows 10/11,
  dan UTF-8 active code page. Manifest digabungkan melalui
  `AdditionalManifestFiles`.
- Output build dipisahkan ke `bin` dan `obj`.

## Detail Perilaku

- Window menggunakan `WS_POPUP`, tanpa title bar dan tanpa border.
- Extended styles: `WS_EX_LAYERED`, `WS_EX_TOOLWINDOW`, `WS_EX_TOPMOST`, dan
  `WS_EX_NOACTIVATE`.
- Island ditampilkan dengan `UpdateLayeredWindow` memakai surface 32-bit
  premultiplied alpha.
- Direct2D menggambar ke surface melalui `ID2D1DCRenderTarget`; DirectWrite
  menangani teks dengan grayscale antialiasing agar tepi transparan tetap
  bersih.
- Island state tidak memakai drop shadow; area di luar kapsul transparan.
- Idle state menampilkan jam+baterai. Compact state menampilkan artwork dan
  bar frekuensi. Expanded state menampilkan artwork lebih besar, bar
  frekuensi, progress bar, waktu, dan tombol transport.
- Klik kapsul berpindah dari compact ke expanded dan expanded kembali ke
  compact; klik saat idle tidak melakukan apa pun. Klik tombol transport
  mengirim perintah ke sesi yang ditampilkan melalui worker SMTC; hasil
  (sukses/ditolak) dan error API dicatat di log tanpa membuat UI crash.
  Bar frekuensi dihitung dari spektrum audio asli (WASAPI loopback + FFT di
  thread capture terpisah) sehingga tingginya mengikuti nada lagu; bila
  capture tidak tersedia, bar kembali ke animasi sintetis.
- Metadata SMTC dipetakan dari sesi terpilih: title, artist, album,
  `PlaybackStatus`, timeline position/duration. Metadata kosong memakai
  fallback `Unknown track`/`Unknown artist`; timeline diekstrapolasi dari
  `LastUpdatedTime` saat playing dan progress di-clamp ke 0-100%.
- Album artwork diambil sekali per track (signature track berubah) dari
  thumbnail SMTC: didecode worker ke BGRA premultiplied (maks 4 juta piksel),
  di-cache sebagai `shared_ptr` immutable, lalu renderer membuat satu
  `ID2D1Bitmap` dan menggambarnya aspect-fill terpotong rounded rect. Bitmap
  lama dilepas saat track berganti atau device Direct2D dibuat ulang.
- Worker SMTC di thread terpisah berlangganan perubahan sesi/properti;
  notifikasi UI digabung (coalesced) menjadi satu window message dan snapshot
  dibaca UI dengan mutex. `GetPlaybackInfo`/`GetTimelineProperties` yang null
  diperlakukan sebagai sesi kosong/invalid, bukan dereference.
- Menu tray memiliki pratinjau **Idle**, **Compact**, dan **Expanded**.
- `WM_NCHITTEST` mengembalikan `HTTRANSPARENT` di luar kapsul sehingga area
  transparan tidak menangkap klik.
- `WM_MOUSEACTIVATE` mengembalikan `MA_NOACTIVATE` agar klik tidak mengambil
  fokus keyboard.
- Frame hanya dirender saat state, DPI, display, atau media berubah — atau
  saat animasi berjalan. Satu timer animasi 16 ms aktif hanya selama transisi
  (mode 300 ms ease-in-out, track-change fade 220 ms, ikon play/pause 180 ms,
  hover 120 ms) dan bar frekuensi ~20 fps saat playing (compact/expanded);
  timer berhenti total saat animasi selesai dan tidak ada bar berjalan.
- Monitor tujuan dipilih dari posisi kursor saat aplikasi dimulai.
- Posisi dan ukuran dihitung ulang pada `WM_DPICHANGED`, `WM_DISPLAYCHANGE`,
  dan perubahan working area.
- Ikon tray dipulihkan otomatis jika Windows Explorer restart.

## Fase Pengembangan

| Fase | Ruang Lingkup | Status |
| --- | --- | --- |
| 1 | Fondasi project dan aplikasi yang dapat di-build | Selesai |
| 2 | Window island borderless always-on-top | Selesai |
| 3 | UI Direct2D/DirectWrite untuk tiap state | Selesai |
| 4 | Integrasi media SMTC | Selesai |
| 5 | Kontrol playback | Selesai |
| 6 | Album artwork | Selesai |
| 7 | Sistem animasi | Selesai |
| 8 | Penyelesaian, pengemasan, dan validasi performa | Selesai |

Setiap fase harus di-build, diuji, dan disetujui sebelum fase berikutnya
dimulai. Rencana lengkap ada di
[`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md).

## Keterbatasan yang Diketahui

- Kontrol transport bergantung pada dukungan sumbernya: sumber yang menolak
  perintah dicatat di log sebagai `rejected or unsupported`. Setelah sumber
  yang sedang ditampilkan di-pause saat sumber lain playing, Windows dapat
  menjadikan sumber lain sebagai sesi aktif dan island mengikutinya.
- Transisi mode memakai interpolasi layout ease-in-out 300 ms; elemen yang
  hanya ada di satu state muncul/hilang di paruh kedua/pertama transisi.
- Album artwork diambil dari thumbnail SMTC bila sumber menyediakannya
  (mis. Spotify dan YouTube di Chrome/Edge — thumbnail browser datang
  asinkron sehingga fetch di-retry terbatas sampai muncul). Sumber tanpa
  thumbnail memakai placeholder. Artwork terlalu besar (>4 juta piksel)
  dilewati.
- Progress diperbarui 1 Hz hanya saat expanded+playing; saat paused island
  langsung ke idle. Progress bar tetap meloncat per detik; bar frekuensi
  mengikuti audio asli ~20 fps saat playing (compact/expanded).
- Klik di luar island belum menutup expanded state.
- DPI 96, 120, 144, dan 192 diuji melalui simulasi skala DPI; pergantian
  setting skala monitor fisik belum diuji.
- Island belum bisa dipindahkan antar-monitor saat runtime; monitor dipilih
  saat startup berdasarkan posisi kursor.
- Ikon tray masih memakai ikon sistem sementara (`IDI_APPLICATION`) sampai
  aset ikon aplikasi tersedia.
- Deteksi webcam/kamera belum tersedia. Posisi vertikal dapat disesuaikan
  melalui `kTopOffset` di `src/core/AppConfig.h`.
- Build unpackaged dapat mengakses SMTC tanpa package identity pada Windows 11
  yang diverifikasi; paket MSIX juga terverifikasi jalan dengan capability
  `globalMediaControl` + `runFullTrust` (lihat Pengemasan).
- Album dari sumber browser (Chrome/Edge/YouTube) sering kosong dan iklan
  YouTube dapat menjadi sesi aktif; itu perilaku metadata sumbernya.
- Autostart tersedia via toggle tray **Start with Windows** (registri
  `HKCU\...\Run`). Paket MSIX yang dibuat skrip lokal bersifat dev-signed;
  distribusi publik tetap memerlukan sertifikat tepercaya atau submission
  Microsoft Store.
- Pengukuran resource final (Release): GDI stabil 11, handles plateau
  ±370-390, private memory ±41 MB selama stress berulang; CPU compact+playing
  ±2% satu core, paused/settled mendekati 0% di luar interaksi.
- Dukungan SMTC terverifikasi pada Spotify Desktop, Chrome, dan Edge
  (termasuk YouTube); sumber lain bergantung pada metadata yang mereka
  publikasikan ke SMTC.

## Pemecahan Masalah

### `AetherIsland.vcxproj` gagal menemukan toolset

Pastikan workload **Desktop development with C++** dan MSVC v145 terpasang.
Jika memakai Visual Studio 2022, ubah `PlatformToolset` menjadi `v143` dan
sesuaikan Windows SDK.

### Windows SDK tidak ditemukan

Buka Visual Studio Installer, pilih **Modify**, lalu pasang Windows 11 SDK
`10.0.26100.0`. Alternatifnya, ubah `WindowsTargetPlatformVersion` ke versi SDK
yang tersedia.

### Island tidak terlihat

Periksa log di `%LOCALAPPDATA%\AetherIsland\AetherIsland.log`. Pastikan proses
tidak diblokir antivirus atau kebijakan sistem. Pada wallpaper gelap, island
hitam mungkin menyatu dengan latar karena memang tanpa drop shadow; border
tipisnya membantu membedakan tepi kapsul.

### Log menampilkan error Direct2D atau DirectWrite

Renderer membuat Direct2D/DirectWrite factory dan DC render target saat
startup. Nilai `HRESULT` pada log menunjukkan tahap yang gagal. Perbarui driver
grafis dan pastikan Windows tidak memblokir akses grafis. Jika renderer gagal
dibuat, aplikasi keluar dengan kode 1; tidak ada fallback UI berbasis GDI.

### Island selalu idle / media tidak berubah

Pastikan ada aplikasi yang memutar media dan menerbitkan sesi SMTC (mis. Spotify
Desktop atau tab browser yang sedang dimainkan), lalu periksa log: baris
`Media track:` dan `Playback status:` menunjukkan sesi yang dibaca. Jika log
berisi `SMTC is unavailable`, integrasi media gagal dibuat dan island tetap
idle. Album kosong pada sumber browser adalah hal yang umum.

### Tidak bisa keluar dari aplikasi

Klik kanan ikon tray **Aether Island** lalu pilih **Exit Aether Island**, atau
double-click ikon tray tersebut. Jika ikon tray tidak muncul, periksa pesan
error `Shell_NotifyIconW` di log dan pastikan Windows Explorer berjalan normal.

### Include C++/WinRT tidak ditemukan

Pastikan Windows SDK terpasang lengkap, termasuk folder
`Include\<version>\cppwinrt`. Project menambahkan path tersebut secara eksplisit
melalui `AdditionalIncludeDirectories`.

### `Add-AppxPackage` gagal 0x800B0109 (sertifikat tidak dipercaya)

Deployment MSIX memerlukan root sertifikat signing di
**LocalMachine\TrustedPeople**. Dari PowerShell elevated:

```powershell
Import-Certificate -FilePath packaging\build\AetherIsland-dev.cer `
  -CertStoreLocation Cert:\LocalMachine\TrustedPeople
Add-AppxPackage -Path packaging\build\AetherIsland.msix
```

### Manifest DPI tidak diterapkan

Project menggabungkan `src\AetherIsland.manifest` melalui
`AdditionalManifestFiles`. Setelah mengubah manifest, lakukan rebuild bersih
agar manifest baru tertanam di executable.
