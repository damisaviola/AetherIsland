# AETHER ISLAND --- AGENTIC AI DEVELOPMENT PROMPT

## 1. Project Identity

-   **Project Name:** Aether Island
-   **Application Type:** Native Windows Desktop Application
-   **Primary Language:** C++20
-   **Target OS:** Windows 11
-   **IDE:** Microsoft Visual Studio Community
-   **Architecture:** Native Win32 + Windows Runtime (C++/WinRT)

Aether Island adalah aplikasi Windows desktop yang terinspirasi dari
Apple Dynamic Island pada iPhone.

Aplikasi ini menampilkan floating pill interaktif di bagian tengah atas
layar Windows untuk menampilkan aktivitas musik dari Spotify, YouTube
melalui browser, dan aplikasi musik lain yang mendukung Windows System
Media Transport Controls (SMTC).

Aplikasi harus memiliki tampilan premium, minimalis, modern, elegan, dan
konsisten dengan desain Apple Dynamic Island.

------------------------------------------------------------------------

## 2. Main Objective

Bangun aplikasi Aether Island dengan kemampuan:

1.  Menampilkan floating Dynamic Island di Windows.
2.  Mendeteksi sesi musik yang sedang aktif.
3.  Mengambil judul lagu dan nama artis.
4.  Mengambil album artwork.
5.  Menampilkan status playback.
6.  Menyediakan kontrol musik.
7.  Memiliki animasi transisi compact dan expanded.
8.  Berjalan di background tanpa mengganggu aktivitas pengguna.
9.  Menggunakan sumber daya komputer secara efisien.

Prioritaskan aplikasi yang benar-benar berfungsi, bukan hanya UI mockup.

------------------------------------------------------------------------

## 3. Technology Stack

Gunakan teknologi berikut:

  Technology     Purpose
  -------------- ---------------------------------------
  C++20          Main programming language
  Win32 API      Window management
  C++/WinRT      Access Windows Runtime APIs
  Windows SMTC   Media session integration
  Direct2D       UI rendering
  DirectWrite    Text rendering
  DWM API        Window composition and visual effects
  Windows SDK    Windows API dependencies
  NuGet          Dependency management
  MSVC           C++ compiler

### Important Restrictions

-   Jangan menggunakan Electron.
-   Jangan menggunakan WebView sebagai UI utama.
-   Jangan menggunakan Qt.
-   Jangan menggunakan Python.
-   Jangan menggunakan framework UI berbasis browser.
-   Jangan membuat aplikasi menggunakan JavaScript sebagai frontend.
-   Gunakan native Windows technologies.
-   Hindari library berbayar.
-   Prioritaskan dependency gratis dan open-source jika diperlukan.

Gunakan C++/WinRT untuk integrasi Windows Runtime.

Jangan mengasumsikan semua API Windows Runtime dapat digunakan tanpa
package identity atau capability. Investigasi persyaratan package
identity, manifest, dan `globalMediaControl` sebelum mengimplementasikan
integrasi media.

------------------------------------------------------------------------

## 4. UI/UX Design Direction

Referensi desain utama adalah Apple Dynamic Island pada iPhone.

### Visual Characteristics

-   Pure black pill.
-   Rounded capsule shape.
-   Minimalist interface.
-   Smooth expansion and contraction.
-   Dark interface.
-   Subtle animations.
-   Premium typography.
-   Clean spacing.
-   Consistent alignment.
-   No unnecessary visual elements.

### Color Palette

  Element               Color
  --------------------- -------------
  Island background     `#000000`
  Primary text          `#FFFFFF`
  Secondary text        `#A1A1AA`
  Accent green          `#65D98B`
  Progress background   `#33343A`
  Window background     Transparent

### Typography

Gunakan Segoe UI Variable atau Segoe UI sebagai default.

Hindari penggunaan terlalu banyak jenis font.

### Window Characteristics

-   Borderless window.
-   Always-on-top.
-   Transparent surroundings.
-   Rounded capsule shape.
-   No standard Windows title bar.
-   No unnecessary window borders.
-   Correct positioning relative to monitor working area.
-   Support multi-monitor configurations.
-   Handle display resolution changes.

Island harus tetap berada di atas aplikasi lain tanpa mengambil fokus
keyboard ketika tidak diperlukan.

Jangan menutupi area penting seperti webcam atau taskbar secara tidak
sengaja.

------------------------------------------------------------------------

## 5. Application States

Buat tiga kondisi utama.

### State A: Idle

Ketika tidak ada musik yang diputar:

-   Tampilkan pill kecil berwarna hitam.
-   Ukuran minimal dan compact.
-   Tidak menampilkan informasi lagu.
-   Tetap tersedia di bagian tengah atas layar.

### State B: Compact Music Player

Ketika musik diputar:

-   Tampilkan album artwork.
-   Tampilkan judul lagu.
-   Tampilkan nama artis.
-   Tampilkan animasi waveform sederhana.
-   Ukuran pill melebar secara otomatis.

Contoh layout:

`[ Album Artwork ] [ Song Title / Artist ] [ Waveform ]`

### State C: Expanded Music Player

Ketika pengguna mengklik pill:

-   Tampilkan album artwork lebih besar.
-   Tampilkan judul lagu dan artis.
-   Tampilkan progress bar.
-   Tampilkan current playback time.
-   Tampilkan total duration.
-   Tampilkan tombol previous.
-   Tampilkan tombol play/pause.
-   Tampilkan tombol next.

Gunakan animasi smooth ketika berpindah antar-state.

Klik di luar Island dapat menutup expanded mode jika perilaku tersebut
tidak mengganggu interaksi pengguna.

------------------------------------------------------------------------

## 6. Media Integration

Gunakan Windows System Media Transport Controls (SMTC).

API utama:

`GlobalSystemMediaTransportControlsSessionManager`

Implementasikan integrasi menggunakan:

-   `RequestAsync()`
-   `GetSessions()`
-   `GetCurrentSession()`
-   `TryGetMediaPropertiesAsync()`
-   `GetPlaybackInfo()`
-   `TryTogglePlayPauseAsync()`
-   `TrySkipNextAsync()`
-   `TrySkipPreviousAsync()`

Gunakan event:

-   `CurrentSessionChanged`
-   `MediaPropertiesChanged`
-   `PlaybackInfoChanged`

### Supported Applications

Prioritaskan:

1.  Spotify Desktop.
2.  YouTube di Google Chrome.
3.  YouTube di Microsoft Edge.
4.  Browser dan aplikasi musik lain yang mendukung SMTC.

### Media Metadata

Ambil informasi:

-   Song title.
-   Artist.
-   Album title jika tersedia.
-   Album artwork.
-   Playback status.
-   Playback position.
-   Track duration jika tersedia.

### Media Session Management

-   Deteksi perubahan sesi media.
-   Deteksi ketika lagu berganti.
-   Deteksi ketika musik dijeda.
-   Deteksi ketika musik dilanjutkan.
-   Tangani sesi media yang hilang.
-   Tangani metadata yang kosong.
-   Tangani kegagalan akses API.

Jangan membuat integrasi Spotify Web API sebagai metode utama.

Jangan menggunakan scraping YouTube.

Prioritaskan SMTC agar aplikasi dapat bekerja dengan berbagai sumber
musik yang menerbitkan sesi media ke Windows.

Jangan mengklaim kompatibilitas universal. Verifikasi dukungan setiap
sumber media melalui pengujian.

### Permissions and Packaging

Investigasi kebutuhan package identity dan manifest Windows untuk
mengakses media session.

Jika `globalMediaControl` diperlukan:

-   Buat konfigurasi MSIX yang sesuai.
-   Tambahkan capability yang diperlukan.
-   Jelaskan proses packaging.
-   Pastikan aplikasi tetap dapat dikembangkan dan di-debug melalui
    Visual Studio Community.
-   Jangan mencoba mengakali permission Windows.

------------------------------------------------------------------------

## 7. Album Artwork

Album artwork merupakan bagian penting dari desain.

Ketentuan:

-   Gunakan artwork yang disediakan metadata SMTC.
-   Konversi artwork menjadi format yang bisa digunakan renderer.
-   Pertahankan aspect ratio.
-   Gunakan rounded corners.
-   Tangani artwork yang tidak tersedia.
-   Gunakan placeholder yang elegan ketika artwork kosong.
-   Hindari kebocoran memory ketika artwork berubah.

Jangan mengunduh artwork dari sumber eksternal jika SMTC sudah
menyediakan artwork.

------------------------------------------------------------------------

## 8. Animation System

Buat sistem animasi terpisah.

Animasi yang diperlukan:

1.  Island appearance.
2.  Island expansion.
3.  Island contraction.
4.  Album artwork transition.
5.  Track change transition.
6.  Waveform animation.
7.  Hover interaction.
8.  Play/pause state transition.

Gunakan interpolasi seperti ease-in-out.

Hindari animasi yang terlalu cepat atau berlebihan.

Gunakan timer atau mekanisme rendering yang efisien.

Jangan membuat infinite rendering loop ketika tidak ada perubahan
visual.

------------------------------------------------------------------------

## 9. Project Architecture

Gunakan struktur modular.

``` text
AetherIsland/
│
├── AetherIsland.sln
│
├── src/
│   ├── main.cpp
│   │
│   ├── core/
│   │   ├── Application.cpp
│   │   ├── Application.h
│   │   └── AppConfig.h
│   │
│   ├── window/
│   │   ├── IslandWindow.cpp
│   │   ├── IslandWindow.h
│   │   ├── WindowManager.cpp
│   │   └── WindowManager.h
│   │
│   ├── media/
│   │   ├── MediaSessionService.cpp
│   │   ├── MediaSessionService.h
│   │   ├── MediaMetadata.cpp
│   │   └── MediaMetadata.h
│   │
│   ├── rendering/
│   │   ├── IslandRenderer.cpp
│   │   ├── IslandRenderer.h
│   │   ├── AnimationController.cpp
│   │   └── AnimationController.h
│   │
│   ├── controls/
│   │   ├── MusicControls.cpp
│   │   └── MusicControls.h
│   │
│   └── utils/
│       ├── Logger.cpp
│       └── Logger.h
│
├── assets/
│   ├── icons/
│   └── fonts/
│
├── tests/
│
└── README.md
```

Sesuaikan struktur jika diperlukan, tetapi pertahankan pemisahan
tanggung jawab.

Jangan menempatkan seluruh implementasi dalam satu file `main.cpp`.

------------------------------------------------------------------------

## 10. Development Phases

Kerjakan proyek secara bertahap.

**JANGAN mengimplementasikan semua fitur sekaligus.**

### Phase 1 --- Project Foundation

-   Periksa lingkungan development.
-   Pastikan Visual Studio dan MSVC tersedia.
-   Buat project Win32 C++.
-   Konfigurasikan C++20.
-   Konfigurasikan Windows SDK.
-   Siapkan C++/WinRT.
-   Buat struktur folder.
-   Pastikan project dapat di-build.

Deliverable: aplikasi Windows kosong yang dapat dijalankan.

### Phase 2 --- Dynamic Island Window

-   Buat borderless window.
-   Buat capsule-shaped window.
-   Atur posisi di tengah atas.
-   Implementasikan always-on-top.
-   Implementasikan transparansi.
-   Pastikan tidak mengambil fokus secara tidak sengaja.

Deliverable: Dynamic Island hitam yang tampil di desktop.

### Phase 3 --- UI Rendering

-   Implementasikan Direct2D.
-   Implementasikan DirectWrite.
-   Buat idle state.
-   Buat compact state.
-   Buat expanded state.
-   Buat responsive layout.

Deliverable: Dynamic Island dengan UI yang berfungsi menggunakan data
dummy.

### Phase 4 --- Media Integration

-   Integrasikan Windows SMTC.
-   Ambil daftar sesi media.
-   Deteksi sesi aktif.
-   Ambil metadata musik.
-   Implementasikan event listener.
-   Tangani perubahan lagu dan status playback.

Deliverable: Dynamic Island dapat membaca informasi musik dari aplikasi
yang kompatibel.

### Phase 5 --- Music Controls

Implementasikan:

-   Play/pause.
-   Next track.
-   Previous track.

Deliverable: pengguna dapat mengontrol musik dari Aether Island.

### Phase 6 --- Album Artwork

-   Ambil artwork dari SMTC.
-   Konversi artwork.
-   Render artwork.
-   Implementasikan placeholder.
-   Optimalkan resource management.

Deliverable: album artwork tampil dengan benar.

### Phase 7 --- Animation

Implementasikan semua transisi dan animasi yang telah direncanakan.

Deliverable: pengalaman interaktif yang halus.

### Phase 8 --- Finalization

-   Perbaiki memory management.
-   Perbaiki error handling.
-   Optimalkan CPU dan RAM.
-   Implementasikan autostart secara opsional.
-   Buat dokumentasi.
-   Buat konfigurasi Release.
-   Uji packaging dan distribusi.

Deliverable: Aether Island versi pertama yang siap digunakan.

------------------------------------------------------------------------

## 11. Coding Standards

Ikuti standar berikut:

-   Gunakan modern C++.
-   Gunakan RAII.
-   Hindari raw pointer jika tidak diperlukan.
-   Hindari memory leak.
-   Pisahkan header dan implementation.
-   Gunakan `std::wstring` untuk string Unicode.
-   Gunakan smart pointer untuk resource management jika sesuai.
-   Gunakan error handling yang jelas.
-   Hindari blocking operation pada UI thread.
-   Gunakan asynchronous API secara benar.
-   Jangan menggunakan hardcoded screen resolution.
-   Jangan mengabaikan compiler warnings.
-   Hindari dependency yang tidak diperlukan.

Perhatikan lifecycle resource Win32 seperti `HWND`, `HDC`, `HBITMAP`,
dan COM/WinRT objects.

------------------------------------------------------------------------

## 12. Performance Requirements

Aether Island harus ringan.

Target desain:

-   Idle CPU usage serendah mungkin.
-   Tidak melakukan polling agresif.
-   Gunakan event-driven media updates.
-   Tidak melakukan rendering terus-menerus ketika tampilan statis.
-   Hindari memory leak.
-   Hindari UI freeze.
-   Jangan mengunduh data yang tidak dibutuhkan.
-   Cache artwork jika sesuai.

Jangan mengklaim angka penggunaan CPU atau RAM sebelum dilakukan
pengukuran nyata.

------------------------------------------------------------------------

## 13. Testing Requirements

Uji menggunakan:

1.  Spotify Desktop.
2.  YouTube di Chrome.
3.  YouTube di Edge.
4.  Tidak ada musik.
5.  Musik sedang diputar.
6.  Musik dijeda.
7.  Lagu berganti.
8.  Aplikasi musik ditutup.
9.  Sesi media tidak tersedia.
10. Monitor dengan resolusi berbeda.

Pastikan aplikasi tidak crash ketika media session berubah atau hilang.

Jika fitur tidak didukung oleh sumber media tertentu, tampilkan status
yang sesuai.

------------------------------------------------------------------------

## 14. Agentic Development Rules

Kamu bertindak sebagai senior Windows C++ developer dan software
architect.

Ikuti aturan kerja berikut:

1.  Periksa seluruh isi project sebelum melakukan perubahan.
2.  Jangan langsung menimpa file yang sudah ada.
3.  Jangan menghapus konfigurasi project tanpa alasan.
4.  Jangan membuat asumsi bahwa semua dependency sudah terpasang.
5.  Verifikasi API menggunakan dokumentasi Microsoft resmi.
6.  Jangan membuat API atau method fiktif.
7.  Implementasikan satu phase pada satu waktu.
8.  Setelah setiap phase, lakukan build dan periksa error.
9.  Perbaiki compiler error dan linker error sebelum melanjutkan.
10. Jangan melanjutkan jika tahap sebelumnya belum berhasil.
11. Jelaskan file yang dibuat dan diubah.
12. Dokumentasikan konfigurasi Visual Studio yang diperlukan.
13. Jika membutuhkan instalasi tambahan, jelaskan langkah instalasinya.
14. Jangan mengubah source code secara masif hanya untuk memperbaiki
    satu error.
15. Jangan mengklaim fitur berhasil jika belum diuji.

Jika terdapat keputusan teknis yang belum jelas, jelaskan alternatif dan
pilih pendekatan paling sederhana yang sesuai dengan tujuan proyek.

### Build and Debugging

Gunakan konfigurasi:

-   Configuration: Debug.
-   Platform: x64.
-   Language Standard: C++20.

Prioritaskan build menggunakan Visual Studio/MSBuild agar project tetap
kompatibel dengan Visual Studio Community.

Jangan mengganti project menjadi CMake tanpa alasan teknis yang kuat.

------------------------------------------------------------------------

## 15. Documentation

Buat `README.md` yang berisi:

-   Project overview.
-   Features.
-   Technology stack.
-   Requirements.
-   Installation.
-   Visual Studio configuration.
-   Build instructions.
-   Run instructions.
-   Project architecture.
-   Known limitations.
-   Troubleshooting.

Tambahkan dokumentasi setiap kali ada perubahan konfigurasi penting.

------------------------------------------------------------------------

## 16. Initial Task --- Start Now

Jangan langsung membuat seluruh aplikasi.

Mulai dengan:

1.  Inspect project directory.
2.  Identifikasi versi Visual Studio, MSVC, dan Windows SDK yang
    tersedia jika dapat diperiksa.
3.  Periksa apakah project sudah ada.
4.  Buat implementation plan.
5.  Identifikasi dependency yang benar-benar diperlukan.
6.  Buat struktur project.
7.  Implementasikan Phase 1.
8.  Build dan periksa hasilnya.
9.  Laporkan hasil pekerjaan.

Setelah Phase 1 selesai, berhenti dan tunggu persetujuan pengguna
sebelum melanjutkan ke Phase 2.

### Expected Final Behavior

Aether Island harus terasa seperti fitur native Windows yang
terinspirasi dari Dynamic Island iPhone.

Fokus pada kualitas desain, responsivitas, performa, stabilitas, dan
integrasi media Windows.

Jangan mengorbankan kualitas implementasi demi menyelesaikan semua fitur
dengan cepat.
