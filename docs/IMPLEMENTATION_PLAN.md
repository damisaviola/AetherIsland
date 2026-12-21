# Aether Island - Implementation Plan

Dokumen ini adalah rencana kerja bertahap untuk membangun Aether Island sesuai
spesifikasi proyek. Fokusnya adalah aplikasi native yang benar-benar berfungsi,
bukan mockup UI.

## Working Rules

1. Inspeksi project dan environment sebelum mengubah konfigurasi.
2. Implementasikan satu phase dalam satu waktu.
3. Build dan perbaiki semua compiler/linker error setelah setiap phase.
4. Jangan melanjutkan sebelum phase sebelumnya lulus verifikasi.
5. Jangan membuat API fiktif atau mengklaim fitur yang belum diuji.
6. Prioritaskan solusi native Windows yang paling sederhana dan dapat dirawat.
7. Jangan menambahkan dependency tanpa kebutuhan yang jelas.

## Key Technical Decisions

### Build System

Gunakan Visual Studio solution dan MSBuild. Jangan mengganti ke CMake tanpa
alasan teknis yang kuat. Target awal hanya `x64` dan C++20.

### Windowing

Gunakan Win32 API native. Window island akan borderless, always-on-top, dan
tidak menggunakan title bar. Window tidak boleh mencuri keyboard focus saat
tidak diperlukan.

### Rendering

Gunakan Direct2D untuk shape dan DirectWrite untuk teks. Phase 2 memakai
software-rendered 32-bit DIB yang dipresentasikan melalui `UpdateLayeredWindow`
agar capsule dan shadow dapat memiliki per-pixel alpha. Phase 3 mempertahankan
DIB dan `UpdateLayeredWindow`, tetapi isinya sekarang dilukis oleh
`ID2D1DCRenderTarget` dan DirectWrite. Pendekatan ini menghindari swap chain
tambahan sambil tetap mendukung per-pixel alpha.

### Media

Gunakan Windows SMTC melalui `GlobalSystemMediaTransportControlsSessionManager`.
Spotify Web API dan scraping browser bukan metode utama.

Hasil investigasi Phase 4: documentasi Microsoft mencantumkan capability
`globalMediaControl` untuk aplikasi packaged. Namun build unpackaged yang
dijalankan medium-integrity pada Windows 11 yang diverifikasi dapat memanggil
`RequestAsync()` dan membaca sesi tanpa package identity/MSIX, sehingga Phase 4
tidak menambahkan MSIX. Jika distribusi packaged diperlukan (Phase 8), manifest
paket harus mendeklarasikan capability tersebut. Jangan mencoba mengakali
permission Windows.

### C++/WinRT

Phase 1-4 memakai header dan runtime C++/WinRT dari Windows SDK, serta
`WindowsApp.lib`. Ini cukup untuk memverifikasi WinRT activation dan menghindari
dependency NuGet yang belum diperlukan. Paket NuGet hanya akan ditambahkan jika
phase berikutnya benar-benar membutuhkan tooling atau library tambahan.

## Phase 1 - Project Foundation

**Status: Complete.**

### Scope

- Verifikasi Visual Studio, MSVC, dan Windows SDK.
- Buat solution dan project Win32 x64.
- Konfigurasi C++20, Unicode, `/W4`, dan Windows SDK.
- Siapkan C++/WinRT.
- Buat struktur source dan output directory yang rapi.
- Buat application lifecycle, window manager dasar, dan logger.
- Build Debug dan Release.
- Jalankan smoke test.

### Acceptance Criteria

- `AetherIsland.sln` dapat dibuka di Visual Studio.
- Build Debug x64 dan Release x64 berhasil tanpa compiler/linker error.
- Aplikasi dapat dijalankan dan menampilkan window placeholder.
- Log aplikasi dibuat dan dapat dibaca.
- C++/WinRT projection check berhasil saat runtime.

### Deliverable

Aplikasi Win32 kosong yang buildable dan runnable. Belum ada Dynamic Island.

## Phase 2 - Dynamic Island Window

**Status: Complete.**

### Scope

- Ganti window placeholder dengan borderless window.
- Terapkan rounded capsule shape.
- Always-on-top tanpa mencuri focus.
- Transparent surroundings dan drop shadow.
- Posisi di tengah atas working area monitor.
- Dukungan DPI, multi-monitor selection, dan display changes.
- Idle state dengan ukuran compact.
- Tray icon dengan menu exit agar aplikasi background tetap dapat dihentikan.

### Implementation Notes

- Window memakai `WS_POPUP` dan extended styles `WS_EX_LAYERED`,
  `WS_EX_TOOLWINDOW`, `WS_EX_TOPMOST`, dan `WS_EX_NOACTIVATE`.
- Capsule dan shadow dirender ke surface 32-bit premultiplied alpha dan
  dipresentasikan dengan `UpdateLayeredWindow`.
- `WM_NCHITTEST` membuat area shadow transparan terhadap klik.
- `WM_MOUSEACTIVATE` mengembalikan `MA_NOACTIVATE`.
- Monitor tujuan dipilih dari posisi kursor saat startup.
- Manifest DPI PerMonitorV2 digabungkan melalui `AdditionalManifestFiles`.

### Verification

- Window tampil tanpa title bar dan tanpa border.
- Window tampil di atas aplikasi lain.
- Foreground window tidak berubah saat island muncul.
- `WM_NCHITTEST` membedakan area capsule dan area transparan.
- Posisi dan ukuran benar pada DPI 96 dan 120.
- Event display change dan work-area change tidak membuat aplikasi crash.
- Tray icon berhasil ditambahkan dan aplikasi dapat keluar dengan bersih.
- Multi-monitor selection sudah diimplementasikan, tetapi belum diuji pada
  lebih dari satu monitor fisik.

## Phase 3 - UI Rendering

**Status: Complete.**

### Scope

- Inisialisasi Direct2D dan DirectWrite.
- Render idle, compact, dan expanded states dengan data dummy.
- Layout responsif dan pemisahan renderer dari window.
- Placeholder artwork yang elegan.
- Hit testing dasar.

### Implementation Notes

- `IslandRenderer` memiliki Direct2D factory, DirectWrite factory,
  `ID2D1DCRenderTarget`, brush, dan text format.
- `IslandLayout` menghitung geometri tiap state dalam device-independent
  pixels; `WindowManager` mengubahnya ke pixel sesuai DPI dan menempatkan
  window.
- `IslandModel` menyimpan mode island dan state media dummy.
- Surface tetap berupa DIB 32-bit premultiplied alpha. Direct2D menggambar ke
  DIB melalui `BindDC`, lalu `UpdateLayeredWindow` mempresentasikannya.
- Teks memakai grayscale antialiasing agar tidak ada warna fringing pada area
  transparan. Ikon transport digambar sebagai geometry vektor.
- Shadow dibuat dari beberapa lapisan rounded rectangle; belum memakai efek
  Gaussian blur Direct2D.
- Hit testing mencakup capsule, tombol previous, play/pause, dan next.
  Play/pause mengubah state dummy; previous/next baru mencatat log karena
  kontrol media nyata adalah scope Phase 5.
- Tray menu menyediakan preview Idle, Compact, dan Expanded.
- Frame dirender saat state, DPI, atau display berubah; tidak ada render loop.
- `D2DERR_RECREATE_TARGET` ditangani dengan melepas dan membuat ulang device
  resources sebelum mencoba frame sekali lagi.
- Transisi state masih instan; animasi adalah scope Phase 7.

### Verification

- Build Debug dan Release x64 berhasil dengan `/W4` dan warnings-as-errors.
- Idle, compact, dan expanded state tampil benar pada DPI 96, 120, 144, dan
  192. DPI 144 dan 192 diuji memakai simulated DPI override sementara; setting
  skala monitor fisik belum diubah selama pengujian.
- Window tetap layered, topmost, tool window, popup, dan no-activate.
- Foreground window tidak berubah saat island muncul atau diklik.
- Hit testing capsule, play/pause, previous, dan next berfungsi.
- Display change dan work-area change tidak membuat aplikasi crash.
- 600 pergantian state compact/expanded: GDI objects tetap 11, USER objects
  tetap 5, process handles tetap 295, dan private memory stabil di sekitar
  36.1 MB setelah warm-up.
- Tidak ditemukan pertumbuhan resource yang berlanjut selama cycling state.
- Integrasi media, artwork nyata, animasi, dan kontrol media nyata belum
  diimplementasikan.

## Phase 4 - Media Integration

**Status: Complete.**

### Scope

- Investigasi package identity dan capability SMTC.
- Integrasikan `GlobalSystemMediaTransportControlsSessionManager`.
- Ambil daftar sesi dan sesi aktif.
- Berlangganan `CurrentSessionChanged`, `MediaPropertiesChanged`, dan
  `PlaybackInfoChanged`.
- Map title, artist, album, status, position, duration, dan artwork.
  (Artwork asli tetap Phase 6; yang dipetakan sekarang teks + timeline.)
- Tangani metadata kosong, sesi hilang, dan error API.

### Implementation Notes

- `media/MediaSessionService` menjalankan semua panggilan SMTC di worker
  thread MTA terpisah. Event handler hanya mengantrekan refresh (coalesced);
  worker memublikasikan snapshot immutable yang dibaca UI thread dengan
  mutex, lalu mengirim satu window message. Flag pending dibersihkan UI saat
  menangani notifikasi, dan sink dinonaktifkan secara atomik saat shutdown
  sehingga callback tidak menyentuh window yang sudah mati.
- Pemilihan sesi: `GetCurrentSession()` bila playing, fallback ke sesi lain
  yang playing, lalu sesi non-closed pertama. Tidak ada sesi berarti snapshot
  kosong; `WindowManager` memetakannya ke Idle, kemunculan sesi saat Idle
  membuka Compact, dan state Expanded pengguna dipertahankan saat track
  berubah.
- Timeline diekstrapolasi dari `LastUpdatedTime` selama playing; posisi dan
  progress di-clamp. Metadata kosong memakai fallback `Unknown track` /
  `Unknown artist`.
- Crash guard: selama stress-test ditemukan `GetTimelineProperties()` /
  `GetPlaybackInfo()` dapat mengembalikan null untuk sesi yang sedang
  ditutup browser (AV `0xc0000005` di `StartTime()`). Semua hasil tersebut
  sekarang null-checked sebelum dipakai, dan pilihan sesi menghindari
  dereference objek null.
- Timer progress 1 Hz hanya aktif saat sesi ada + playing + Expanded.
  Klik transport pada akhir Phase 4 baru mencatat log; sejak Phase 5
  terhubung ke perintah SMTC nyata (lihat bawah).

### Verification

- Build Debug dan Release x64 berhasil dengan `/W4` dan warnings-as-errors.
- Probe SMTC standalone (unpackaged) membuktikan `RequestAsync()` berhasil
  tanpa package identity pada Windows 11 yang diverifikasi; capability
  `globalMediaControl` hanya relevan untuk distribusi packaged/MSIX.
- Spotify Desktop: playing, paused, pergantian track (termasuk track-change
  otomatis), sesi ditutup lalu dibuka lagi — judul/artis/album/status/progress
  nyata tampil tanpa crash.
- YouTube di Edge dan Chrome (halaman lokal SMTC + video YouTube asli):
  metadata `Me at the zoo`/`jawed` terbaca, pause/play dari sumber diikuti
  island, iklan YouTube yang menjadi sesi aktif juga ditampilkan apa adanya.
- Tidak ada sesi saat startup → Idle; sesi muncul → Compact; sesi hilang →
  Idle. State Expanded dipertahankan lintas pergantian sesi.
- 40 siklus pause/play cepat (probe SMTC): tidak ada crash, tidak ada
  `ERROR` di log, GDI tetap 11, handles plateau di sekitar 350-380 dan private
  memory stabil sekitar 37-38 MB setelah warm-up.
- Pesan `WM_DPICHANGED`, `WM_DISPLAYCHANGE`, dan perubahan work-area sesudah
  integrasi media tidak membuat aplikasi crash. Exit bersih dengan kode 0.
- Sisa Phase 5 telah selesai (lihat bawah). Sisa Phase 6: artwork asli.

## Phase 5 - Music Controls

**Status: Complete.**

### Scope

- Tombol previous, play/pause, dan next.
- Mapping ke `TrySkipPreviousAsync`, `TryTogglePlayPauseAsync`, dan
  `TrySkipNextAsync`.
- Hit testing dan feedback visual.

### Implementation Notes

- `MediaSessionService::TogglePlayPause/SkipNext/SkipPrevious` mengantrekan
  perintah ke worker thread yang sama dengan pembacaan SMTC, sehingga objek
  sesi tidak disentuh dari UI thread. Worker mengeksekusi perintah terhadap
  sesi yang sedang ditampilkan (`session_` yang dilacak), memvalidasi bahwa
  playback info tidak null dan status bukan Closed sebelum mengirim, lalu
  me-refresh snapshot (metadata penuh setelah skip) agar ikon dan progress
  langsung memperbarui diri.
- Hasil perintah dicatat: sukses, ditolak/tidak didukung sumber, atau error
  WinRT (`ReportError` terdedup per HRESULT). Perintah tanpa sesi aktif
  diabaikan dengan warning; kegagalan API tidak pernah crash.
- Feedback visual: ikon tombol mengikuti `isPlaying` (pause saat playing,
  play saat paused) dan waveform compact kini hijau saat playing serta
  abu-abu saat paused.
- Seek (ditambahkan setelah Phase 8): klik/drag pada progress track saat
  Expanded memulai scrub dengan mouse capture; UI menampilkan preview
  elapsed/progress lokal selama drag dan hanya mengirim satu
  `TryChangePlaybackPositionAsync` saat lepas, dengan posisi absolut
  dihitung dari timeline live di worker thread.
- Jam idle (ditambahkan setelah Phase 8): saat tidak ada sesi media,
  capsule idle menampilkan waktu lokal HH:MM; timer 1 detik khusus idle
  me-render ulang hanya ketika menit berganti. Baterai ditambahkan
  menyusul: persen + ikon baterai minimalis di kanan jam (hijau saat
  charging, merah ≤20%), diperbarui juga saat persen/status berubah; tanpa
  baterai fisik (`BATTERY_FLAG_NO_BATTERY` dari `GetSystemPowerStatus`),
  jam kembali tampil terpusat sendirian. Laptop tetap menampilkan baterai
  meskipun tersambung AC; desktop tanpa baterai tidak pernah menampilkan
  ikon maupun baris baterai. Animasi idle
  menyusul: bolt berdenyut + shimmer bergerak saat charging (termasuk
  plugged-in 100% yang bit charging-nya dilepas Windows), breathing
  lambat saat discharging, kedip merah saat ≤20%, dan titik dua jam
  berdenyut; render dibatasi 20 fps saat charging dan 10 fps saat
  discharging melalui timer animasi yang sama. Ikon jam minimalis
  (lingkaran + jarum jam/menit yang mengikuti waktu lokal) ditambahkan di
  kiri teks HH:MM; ikon + waktu digambar sebagai satu klaster terpusat
  dengan ring yang berdenyut halus, tanpa mengubah ukuran pill idle.
  Jarum digambar kontinu: detik (termasuk milidetik) dilipat ke posisi
  jarum menit dan jam, sehingga keduanya merayap di antara tanda menit/jam
  alih-alih melompat per menit; dial kemudian diperbesar (radius 8 DIP,
  jarum menit 0,80×radius dan jarum jam 0,55×radius) supaya kedua jarum
  terbaca jelas dan tidak menyatu dengan titik tengah di ukuran pill.
- Panel idle (setelah Phase 8): klik pill idle membuka mode `IdlePanel`
  seukuran Expanded — kalender mini bulan berjalan (hari pertama dari
  locale pengguna, hari ini di-highlight), jam/tanggal, persen baterai +
  status charging atau estimasi sisa waktu (`BatteryLifeTime`, hanya bila
  perangkat punya baterai), dan empat
  chip toggle cepat: Wi-Fi, Bluetooth, Airplane, Dark theme.
  `QuickSettingsService` (`src/system/`) menjalankan enumerasi dan toggle
  radio WinRT sebagai coroutine `fire_and_forget` di STA thread UI (tidak
  pernah memblokir input/animasi), subscribe `RadioStateChanged` per radio,
  dan selalu membaca state otoritatif kembali setelah toggle — airplane
  mode adalah state gabungan (semua radio Wi-Fi/Bluetooth/mobile-broadband
  mati) karena API Radios tidak memiliki radio pesawat fisik. Dark
  theme memakai registry `Themes\Personalize` + broadcast
  `WM_SETTINGCHANGE`. Panel yang sudah tenang tidak menjalankan animation
  pump (hanya redraw timer jam 1 dtk seperti pill idle), dan transisi
  pembuka/penutup memakai jalur 200 ms yang sama dengan mode lain. Ikon
  chip diambil dari library glyph font Windows (Segoe Fluent Icons,
  fallback Segoe MDL2 Assets: Wi-Fi U+E701, Bluetooth U+E702, Airplane
  U+E709, Moon U+E708 — kode diverifikasi terhadap font yang terpasang),
  bukan gambar vektor manual, supaya bentuknya persis seperti di Quick
  Settings Windows. Label teks chip kemudian dihapus atas permintaan
  pengguna (ikon-saja, terpusat, sedikit diperbesar).
- Slider volume & brightness (setelah Phase 8): panel dipertinggi ke
  200 DIP agar dua slider ikon (speaker U+E767, matahari U+E706) muat di
  kolom kanan di atas chip. Volume memakai WASAPI
  `IAudioEndpointVolume` (+ callback perubahan eksternal); brightness
  memakai WMI `root\WMI` (`WmiMonitorBrightness` untuk baca,
  `WmiMonitorBrightnessMethods.WmiSetBrightness` untuk tulis — bahasa
  query yang benar adalah `"WQL"`). Drag mouse meng-kuantisasi nilai ke
  persen bulat dan brightness di-throttle 40 ms per tulis hardware
  (final di-apply saat lepas), sehingga fill mengikuti pointer tanpa lag
  sementara panggilan sistem yang mahal dibatasi. Klik ikon speaker
  men-toggle mute. Perbaikan penting: toggle Airplane semula mengirim
  daya radio yang terbalik (mengirim On saat seharusnya Off) dan hanya
  men-driver satu radio Wi-Fi — kini logika dibalik dengan benar dan
  semua radio (termasuk Wi-Fi virtual) di-driver bersamaan. Kedua ikon
  slider memakai kotak 24×24 yang identik dan terpusat persis pada
  treknya (digambar dengan metode glyph-terpusat yang sama seperti chip)
  sehingga baris volume/brightness simetris dan rapi di kolom kanan.
  Tulis brightness berjalan di worker thread MTA terpisah (antrean nilai
  terbaru, throttle 40 ms di worker): panggilan WMI sinkron dari handler
  input ditolak COM (`RPC_E_CANTCALLOUT_ININPUTSYNCCALL`) dan akan
  menyendat UI thread. `WmiSetBrightness` harus dipanggil pada instance
  monitor (path dari `__PATH`) dengan parameter dari in-signature metode
  (`Timeout` VT_I4, `Brightness` VT_UI1) — panggilan pada path kelas atau
  spawn dari objek kelas biasa selalu gagal. Selama panel terbuka, state
  dibaca ulang tiap detik oleh timer jam sehingga perubahan brightness
  eksternal (FN/Wi-Fi slider Windows) ikut tersinkron ke slider.
- Mini OSD idle & compact (setelah Phase 8): perubahan volume, mute, atau
  brightness saat island dalam mode Idle maupun Compact memunculkan OSD
  full-pill yang mengisi seluruh tinggi dan bentuk kapsul sesuai persentase
  — ikon speaker/sun (U+E767/U+E706, mute memakai U+E74F dengan isian
  abu-abu redup) + persen — dengan *dual-pass clip inversion* agar teks dan
  ikon otomatis gelap di atas isian terang dan terang di atas sisi hitam,
  lalu crossfade kembali ke jam atau media compact setelah ~1,3 dtk tanpa
  perubahan. Volume/mute memakai callback WASAPI yang sudah ada sehingga
  tampil seketika; brightness tidak punya event, jadi worker WMI yang sama
  melakukan polling baca tiap 300 ms hanya selama pill Idle atau Compact
  terlihat (`SetBrightnessMonitoring`) dan hanya memposting notifikasi saat
  nilai berubah (wParam alasan `QuickSettingsNotify`), sehingga tidak ada
  WMI di UI thread. Nilai dibulatkan ke persen dan dianimasikan halus
  (frame 16 ms) hanya selama fade/hold; setelah OSD hilang animation pump
  berhenti lagi (di mode Idle). Panel dan chip radio tetap memakai alur
  refresh penuh seperti sebelumnya.
- OSD charger (ditambahkan setelahnya): perangkat dengan baterai
  menampilkan OSD full-pill saat charger dicabut/dicolok — `ACLineStatus`
  dibandingkan dengan baseline lewat `BatteryInfo.pluggedIn`. Perubahan
  datang seketika dari `WM_POWERBROADCAST` (`PBT_APMPOWERSTATUSCHANGE`)
  dengan timer idle 1 dtk sebagai fallback. Saat dicolok (*Charging*):
  isian hijau `#65D98B` meluncur kiri → kanan dari `0%` ke persen baterai
  (420 ms ease-out cubic) diikuti shimmer lembut, dengan ikon petir U+E945
  + label "Charging" + persen. Saat dicabut (*On battery*): overlay hijau
  menyurut kanan → kiri (460 ms) menyingkap isian level baterai putih (atau
  merah `#F87171` bila ≤20%), dengan ikon baterai U+E83F + label "On
  battery" + persen (`--%` bila tidak diketahui). Keduanya memakai inversi
  kontras otomatis yang sama dengan volume/brightness. OSD juga tampil di
  mode Compact saat lagu diputar: artwork + equalizer memudar keluar
  memakai satu layer opacity dan digambar ulang di bawah OSD saat fade-out,
  lalu dilewati total ketika OSD sudah menutup penuh supaya frame tetap
  ringan. Perubahan saat Expanded/panel aktif hanya memperbarui baseline
  tanpa memunculkan OSD, dan desktop tanpa baterai tidak pernah
  menampilkannya. Animasi OSD memakai timestamp mikrodetik
  `QueryPerformanceCounter` dengan easing smoothstep (fade-in 140 ms, hold
  1,3 dtk, fade-out 220 ms) dan pacing 60 fps berbasis waktu, sehingga
  alpha tidak terkuantisasi oleh resolusi kasar `GetTickCount64`; jadwal
  waveform 33 ms dilewati selama OSD Compact aktif agar frame tidak dobel.
- Redesign media minimalis (setelah Phase 8): judul/artis tidak lagi
  ditampilkan pada pill compact; compact hanya artwork + bar frekuensi
  yang berkelompok rapi di tengah (tidak menyebar ke tepi). Menekan pill
  membuka expanded dengan detail judul, artis/channel, dan album bila
  ada, plus bar frekuensi, progress, dan kontrol. Bar
  digerakkan level spektrum asli dari capture loopback WASAPI (endpoint
  multimedia default) + FFT 2048 di thread `AudioLevelService`, dengan
  fallback animasi sintetis bila capture tidak tersedia. Saat panggilan
  suara aktif, bar yang sama menggunakan endpoint capture komunikasi
  default (mikrofon yang dipakai Discord) sehingga bergerak sesuai suara
  kita sendiri; capture mikrofon hanya hidup selama panggilan dan berhenti
  saat panggilan selesai. Saat mute/deafen, bar dibekukan dan diwarnai abu
  agar tidak memberi kesan ada input. Drop shadow
  dihapus seluruhnya (rendering maupun konstanta), menyisakan border tipis.
  Status selain Playing (termasuk Paused) langsung diarahkan ke Idle, dan
  klik pada pill idle tidak membuka media — media hanya muncul saat
  benar-benar sedang diputar. Bar frekuensi kemudian dihapus dari detail
  expanded (tetap ada di compact), dan sesi aplikasi voice terdeteksi dari
  sourceAppId untuk menampilkan UI panggilan (nama, timer, mic/hangup).
  Discord terbukti tidak mempublikasikan sesi GSMTC untuk voice (0 sesi
  SMTC saat user join), sehingga deteksi panggilan ditambah lewat
  `VoiceSessionService`: polling sesi audio capture WASAPI per-proses
  (Discord/Zoom/Teams/dll. dengan sesi capture aktif) + nama server dari
  judul window Discord. Tombol akhiri panggilan untuk panggilan Discord yang terdeteksi lewat
  mikrofon kini benar-benar memutus panggilan: `DiscordCallControl`
  mencari window utama Discord, meminta UI Automation membaca pohon
  aksesibilitas Chromium, menemukan tombol **Disconnect** di panel suara,
  lalu memanggil `IUIAutomationInvokePattern::Invoke`. Pencarian dan
  pemanggilan berjalan di worker thread singkat supaya UI island tidak
  pernah tertahan oleh panggilan lintas-proses. Mute dan deafen kemudian
  dipindah dari shortcut keyboard sintetis (`SendInput` Ctrl+Shift+M/D —
  yang justru membuka terminal ke aplikasi foreground) ke tombol panel
  suara Discord sendiri lewat `IUIAutomationTogglePattern` pada tombol
  **Mute**/**Unmute** dan **Deafen**/**Undeafen**; state yang dibaca balik
  dari tombol tersebut menjadi satu-satunya sumber kebenaran ikon island
  (dipolling ~1 dtk saat panggilan aktif, ~3 dtk saat idle). Kehadiran
  tombol **Disconnect** dipakai sebagai sinyal langsung "terhubung ke
  voice channel", sehingga panggilan yang senyap (tidak ada sesi audio)
  tetap terdeteksi lewat UI Automation, dan panggilan dinyatakan berakhir
  setelah dua refresh berturut-turut tanpa tombol tersebut. Untuk sesi panggilan yang
  memang mempublikasikan SMTC, tombol yang sama tetap memakai
  `StopPlayback`. Ikon akhiri panggilan memakai aset desain
  `assets/icons/end-call-icon.png` (PNG 512x512) yang di-embed sebagai
  RCDATA di executable lalu didekode lewat WIC menjadi bitmap Direct2D,
  sehingga tampilannya identik dengan aset tanpa bergantung pada file
  eksternal saat runtime. Selain itu, hover pada kontrol expanded kini
  menampilkan chip tooltip kecil di atas tombol (Previous, Play / Pause,
  Next, Mute/Unmute, Deafen/Undeafen, End call); posisi tombol dideteksi
  di `WindowManager` dan dikirim ke renderer lewat
  `IslandAnimationParams::hoveredControl`.

### Verification

- Build Debug dan Release x64 bersih dengan `/W4` dan warnings-as-errors.
- Spotify Desktop via klik island: play/pause bolak-balik terverifikasi probe
  SMTC standalone; next berpindah ke track berikutnya (`Take Us Back` →
  `Woods`) dan previous kembali, dengan log `Media control ... succeeded`.
- YouTube di Edge via klik island: toggle pause berhasil; Windows kemudian
  menjadikan Spotify (yang sedang playing) sebagai sesi aktif sehingga klik
  berikutnya mengontrol Spotify — perilaku island mengikuti sesi aktif
  Windows, sesuai semantik SMTC.
- Halaman SMTC lokal di Chrome: toggle pause dan play via island berhasil;
  next (handler tidak mengubah track) diterima tanpa crash.
- 10 klik toggle cepat berturut-turut: tidak ada crash, tidak ada `ERROR` di
  log, GDI tetap 11, handles dan private memory stabil.
- Setelah sumber browser uji ditutup, island fallback ke sesi Spotify dan
  kontrol tetap berfungsi; exit bersih dengan kode 0.

## Phase 6 - Album Artwork

**Status: Complete.**

### Scope

- Ambil artwork dari SMTC.
- Decode ke format yang didukung Direct2D.
- Pertahankan aspect ratio dan rounded corners.
- Placeholder untuk artwork kosong.
- Cache dan cleanup saat track berubah.

### Implementation Notes

- Worker SMTC membaca `MediaProperties.Thumbnail()` hanya saat signature
  track (source|title|artist|album) berubah, membuka stream secara
  cross-process, dan mendecode dengan `BitmapDecoder` +
  `GetSoftwareBitmapAsync(Bgra8, Premultiplied)`. Hasilnya disalin rapat per
  baris (stride asli dihormati) ke `core::ArtworkImage` (BGRA premultiplied)
  dengan batas 4 juta piksel; thumbnail null/oversize/gagal decode
  menghasilkan artwork kosong tanpa spam log berulang.
- Artwork dipublikasikan sebagai `shared_ptr<const ArtworkImage>` immutable
  ber-`id` monoton di dalam `MediaSnapshot`. `WindowManager` meneruskan
  shared_ptr itu ke renderer dan menandai perubahan via perbandingan id.
- Renderer meng-cache tepat satu `ID2D1Bitmap` (dibuat dari pixel BGRA
  premultiplied); bitmap dilepas saat track berganti dan saat
  `ReleaseDeviceResources` (device-loss recreate). Penggambaran memakai
  center-crop aspect-fill yang di-clip rounded rectangle via layer geometric
  mask, lalu border tipis di atasnya. Tanpa artwork, placeholder gradien +
  glyph ♪ seperti sebelumnya tampil.
- Cache service hanya menyimpan artwork track terakhir; pergantian
  sesi/track me-reset cache sehingga artwork sumber lama tidak pernah bocor
  ke track berikutnya.
- Browser (YouTube di Chrome/Edge) mengisi thumbnail SMTC secara asinkron
  setelah metadata pertama; fetch yang gagal/null di-retry pada refresh
  berikutnya (maks 12 percobaan per track, di jalur full maupun ringan)
  sampai thumbnail tersedia.

### Verification

- Build Debug dan Release x64 bersih dengan `/W4` dan warnings-as-errors.
- Spotify: log `Album artwork loaded (Spotify.exe): 300x300`; cover asli
  tampil di compact dan expanded (screenshot terverifikasi), aspect-fill
  dengan sudut membulat.
- 8 kali klik next: artwork berganti benar di tiap track (log loaded per
  track), GDI tetap 11, handles 366→374, private memory 39.9→40.0 MB —
  tidak ada pertumbuhan berlanjut.
- Sumber tanpa thumbnail (halaman SMTC lokal di Chrome, YouTube di Edge):
  placeholder ♪ tampil; artwork Spotify sebelumnya ter-clear saat berpindah
  sesi, dan kembali tampil setelah browser uji ditutup (fallback sesi).
- Smoke test binary Release final: artwork termuat untuk track baru hasil
  next, 0 `ERROR` di log, exit bersih kode 0. Helper capture frame sementara
  yang dipakai untuk screenshot sudah dihapus dari source set.

## Phase 7 - Animation

**Status: Complete.**

### Scope

- Appearance, expansion, contraction, hover, track change, artwork transition,
  waveform, dan play/pause transition.
- Ease-in-out interpolation.
- Timer/render scheduling yang efisien.
- Berhenti render saat tidak ada perubahan visual.

### Implementation Notes

- Animasi dijadwalkan oleh `AnimationPump`: waitable timer resolusi tinggi
  (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`, fallback timer biasa) di worker
  thread yang mem-post pesan frame tiap 8 ms, aktif hanya selama ada
  transisi/waveform/hover dan berhenti (`CancelWaitableTimer`) saat settled.
  Tick `WM_TIMER` lama (~15,6 ms, mudah tertunda antrean pesan) tidak lagi
  dipakai untuk animasi.
- Layered surface tumbuh-monoton: DIB dan memori DC dipakai ulang lintas
  transisi, dan `UpdateLayeredWindow` hanya mem-present sub-rect yang
  dibutuhkan, sehingga tidak ada alokasi per frame.
- Transisi mode 200 ms ease-out cubic menginterpolasi seluruh layout
  (capsule terpusat-atas tetap anchor, elemen bersama-sama di-lerp). Frame
  pertama sengaja diberi lead 8 ms supaya klik langsung terlihat bergerak
  tanpa menunggu tick pertama; konten difade 0.6→1. Elemen yang hanya ada di
  satu state tidak di-lerp dari rect nol: elemen sumber hilang di paruh
  pertama, elemen tujuan muncul di rect target pada paruh kedua.
- Track change: konten baru fade+naik 6→0 px selama 150 ms (ease-out cubic,
  termasuk artwork). Play/pause: ikon fade+scale ease-out-back 130 ms dengan
  ring tombol yang menyala sesaat. Hover (TrackMouseEvent/leave): alpha
  border capsule naik 0.05→0.20 dalam 80 ms.
- Waveform: tinggi bar dimodulasi dari level audio asli (fallback sinus dari
  phase waktu) hanya saat compact+playing dan di-render ~30 fps (throttle
  33 ms); paused/idle statis tanpa timer. Parameter per-frame dibundel di
  `core::IslandAnimationParams` dan dikonsumsi renderer.
- Bug ditemukan saat pengujian: `D2D1_LAYER_PARAMETERS{}` zero-initialize
  membuat mask transform nol (bukan identity) sehingga konten tak terlihat;
  diperbaiki memakai helper `D2D1::LayerParameters` dengan opacity.

### Verification

- Build Debug dan Release x64 bersih dengan `/W4` dan warnings-as-errors.
- Responsivitas (Release, diukur lewat `GetWindowRect` dari proses lain):
  perintah expand yang diproses sinkron sudah mengubah jendela 280×70 →
  300×90 sebelum handler kembali (frame pertama langsung bergerak), lalu
  mencapai 455×240 dalam ±170 ms. Collapse 455×240 → 435×220 seketika dan
  settled 281×70 (surface) dalam ±155 ms. Tiga siklus expand/collapse
  berturut-turut tanpa `WARN`/`ERROR`, animasi idle dan expanded tetap
  tergambar benar.
- Waveform: dua frame berjarak ±0,6 s menunjukkan tinggi bar berbeda saat
  playing; settled paused statis. Ikon play/pause: frame tengah terlihat
  meredup/skala dibanding settled. Track change: frame ±70 ms setelah track
  baru terlihat konten meredup lalu terang penuh.
- CPU (Release, tanpa capture): compact+playing waveform ±2,2% satu core
  pada jendela bersih 5 s (60 fps awalnya 12,7% sebelum throttle 20 fps);
  paused/settled mendekati 0% di luar interaksi. Handles stabil (374) selama
  pengukuran; pengukuran sempat terpolusi klik fisik pengguna pada island
  yang terlihat berputar di log.
- Smoke test binary Release final: expand, toggle, collapse berfungsi,
  0 `ERROR` di log, exit bersih kode 0.

## Phase 8 - Finalization

**Status: Complete.**

### Scope

- Audit memory, resource lifecycle, dan error handling.
- Optimasi CPU/RAM berdasarkan pengukuran nyata.
- Autostart opsional.
- Release configuration dan dokumentasi final.
- Uji packaging dan distribusi.
- Perbarui README dan troubleshooting.

### Implementation Notes

- Audit lifecycle: semua timer dibunuh di `WM_DESTROY`/destructor, worker
  SMTC di-join saat shutdown sebelum loop keluar, langganan sesi dilepas saat
  sesi berganti/berakhir, tray icon seimbang tambah/hapus, surface DIB dan
  bitmap artwork dilepas pada recreate/resize, logger singleton aman untuk
  worker. Jalur gagal `Create()` membersihkan diri via destructor
  `WindowManager`.
- Autostart: toggle tray **Start with Windows** menulis/menghapus nilai
  `AetherIsland` di `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`
  (path exe ter-quote dari `GetModuleFileNameW`); status dibaca untuk
  centang menu dan dicatat di log startup. Handler perintah tray diekstrak
  ke `HandleTrayCommand` yang dipakai menu maupun `WM_COMMAND`.
- Packaging: `packaging/AppxManifest.xml` (full-trust, `runFullTrust` +
  `globalMediaControl`, logo digenerate skrip) dan
  `packaging/build-msix.ps1` (stage → `makeappx pack` → opsional dev-cert
  self-signed `CN=AetherIsland`, signtool sign, install). Artefak build
  (termasuk `.pfx`) tidak disimpan di repo.
- Optimasi berbasis pengukuran: satu-satunya biaya kontinu adalah waveform
  compact+playing; throttle 50 ms (Phase 7) menurunkannya dari 12,7% ke
  ±2,2% satu core. Tidak ada refactor render tambahan yang diperlukan —
  handles/memori terbukti plateau.

### Verification

- Build Debug dan Release x64 bersih dengan `/W4` dan warnings-as-errors.
- Stress Release: siklus expand/collapse, next×5, previous×3, toggle×4,
  preview tray via `WM_COMMAND`, pesan DPI/work-area, dan churn sesi Chrome
  (buka/tutup ×2): GDI tetap 11, USER 9→10, handles 366→391 (plateau
  warm-up), private ±41 MB, working set ±61 MB. Error RPC `0x800706BA`
  saat browser mati di tengah refresh tertangani (terlog, tanpa crash);
  fallback sesi/recovery berfungsi.
- Autostart: `WM_COMMAND` toggle menulis path exe Release ke registri Run
  dan menghapusnya pada toggle kedua (terverifikasi baca registri eksternal).
- Packaging: MSIX ter-build (`makeappx` sukses), ter-sign sertifikat dev,
  terinstall setelah root dipercaya di `LocalMachine\TrustedPeople`
  (elevasi UAC; import CurrentUser saja gagal `0x800B0109` — skrip kini
  mencobanya dengan jujur), aplikasi packaged jalan dari `WindowsApps`,
  SMTC + artwork + kontrol transport terbukti bekerja sebagai packaged app,
  lalu di-uninstall dan sertifikat dev dibersihkan dari semua store.
- Smoke test multi-konfigurasi: DPI/work-area messages dan siklus monitor
  logic dari phase sebelumnya tetap lolos; penggantian skala fisik/
  multi-monitor fisik tidak tersedia di mesin ini (keterbatasan tercatat).
- Discord end-call: tombol **Disconnect** di panel suara Discord ditemukan
  lewat UI Automation dan dipastikan mendukung `IUIAutomationInvokePattern`
  (uji non-destruktif saat panggilan aktif: tombol terdeteksi *invokable*,
  panggilan tidak diputus). Pemanggilan `Invoke` berjalan di worker thread
  `DiscordCallControl`, sehingga UI island tidak pernah terblokir.
- Discord mute/deafen (live, panggilan aktif): klik mic/deafen di island
  men-toggle tombol **Mute**/**Deafen** Discord lewat
  `IUIAutomationTogglePattern` (probe UIA mengonfirmasi toggle state
  berubah On/Off di kedua tombol, dan ikon island menjadi merah mengikuti
  state yang dibaca balik); perubahan mute/deafen langsung di Discord juga
  tersinkron ke island lewat polling. Tidak ada jendela terminal/PowerShell
  yang terbuka — tidak ada lagi `SendInput` di jalur ini. Saat Discord tidak
  terhubung ke voice channel, island tetap Idle (tidak ada deteksi palsu)
  dan log bersih dari WARN/ERROR.
- Equalizer panggilan (live): `AudioLevelService` kini punya kanal mikrofon
  terpisah (endpoint capture komunikasi default). Kanal ini dinyalakan
  hanya saat sesi panggilan terdeteksi dan dimatikan saat panggilan
  berakhir (tidak ada indikator mikrofon aktif saat idle). Bar frekuensi
  pada detail Discord memakai level mikrofon, jadi bergerak saat kita
  berbicara, bukan mengikuti audio keluar; mute/deafen membekukan bar dan
  mewarnainya abu. Build Debug/Release bersih dengan `/W4` dan
  warnings-as-errors; log start capture tercatat benar.
- Panel idle (live): klik pill idle membuka panel 425×210 — kalender
  Desember 2026 terbukti benar (1 Des = Selasa, hari pertama locale
  Senin; tanggal 8 ter-highlight), baterai 100% • Charging terbaca,
  status Wi-Fi ON terbaca akurat dari sistem, dan toggle Dark theme
  terbukti bolak-balik mengikuti registry `AppsUseLightTheme` (chip
  berubah hijau/gray sesuai state). Radio Bluetooth pada mesin uji tidak
  tersedia dan chip-nya benar tampil redup "unavailable" (klik diabaikan
  dengan log) — jalur toggle radio yang sama dipakai Wi-Fi/Airplane.
  Log bersih dari WARN/ERROR selama pengujian.
- Dokumentasi final: README diperbarui (status, fitur autostart, seksi
  Packaging + troubleshooting `0x800B0109`), rencana ini ditandai selesai.

## Dependency Plan

Dependency awal:

- Windows SDK (Win32, C++/WinRT, Direct2D, DirectWrite, DWM).
- MSVC dan MSBuild.
- Windows App Runtime tidak diperlukan pada Phase 1-8.

Dependency yang sudah diputuskan:

- MSIX packaging memakai skrip lokal (`packaging/build-msix.ps1`) + Windows SDK
  (`makeappx`/`signtool`); build unpackaged tidak membutuhkannya. Paket lokal
  bersifat dev-signed; distribusi publik butuh sertifikat tepercaya/Store.
- Library tambahan hanya jika ada kebutuhan yang tidak dapat dipenuhi API native.

## Risk Register

| Risk | Impact | Mitigation |
| --- | --- | --- |
| SMTC membutuhkan package identity/capability | Media integration tertunda | Terbukti build unpackaged dapat mengakses SMTC pada Windows 11 terverifikasi; jalur packaged terverifikasi terinstall & jalan dengan `globalMediaControl` (Phase 8) |
| Perbedaan dukungan metadata antar aplikasi | UI tidak konsisten | Uji per sumber; tampilkan fallback yang jelas |
| Rendering terus-menerus saat idle | CPU/battery boros | Event-driven invalidation dan berhenti render saat statis |
| Direct2D device/resource loss | Frame gagal dirender | Tangani `D2DERR_RECREATE_TARGET`; release dan recreate device resources |
| DPI dan multi-monitor | Layout salah | Per-monitor V2, recompute geometry pada `WM_DPICHANGED` |
| Webcam di area atas | Island menutupi kamera | Offset vertikal dapat dikonfigurasi; evaluasi deteksi kamera sebelum final |
| Artwork lifecycle | Memory leak | RAII, cache terbatas, cleanup saat track berubah |
