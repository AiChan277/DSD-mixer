# DSDM-PROP-003 — Audit UI/UX, Fitur Tambahan dan Jalur Rebuild UI

| Field | Value |
|---|---|
| Document ID | DSDM-PROP-003 |
| Versi | 0.2 (draf usulan, ditambah uji langsung semua window dan mode tray) |
| Tanggal | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Basis | `main` @ 7444aca, build Release baru dari `main` |
| Melengkapi | [DSDM-PROP-002](DSD-MIXER-V2-PROPOSAL.md) (disetujui Rachel 2026-12-12, termasuk P4-8) |
| Bukti | folder [`ui-audit/`](ui-audit/) |

---

## 1. Cara pengambilan snapshot

| Sumber | Isi | File |
|---|---|---|
| Live, monitor 2 (2560×1600 fisik, skala 200 %, area logis 1280×800), window maximized, diambil langsung dari window (PrintWindow) | tampilan utama apa adanya di monitor kedua | [`live_main_monitor2.png`](ui-audit/live_main_monitor2.png), [`live_topbar_overlap.png`](ui-audit/live_topbar_overlap.png) |
| Offscreen, `DSD Mixer.exe --snapshot=offscreen` | main view, channel strip, Routing Matrix, Performance Monitor, Remote, Scenes, Auto-Ducking, Loudness | [`offscreen/`](ui-audit/offscreen/) |
| Uji langsung, monitor utama 1920×1080 (skala ±132 %) | semua window satu per satu, kontrol strip, plugin rack, routing, scene, ducking, loudness, save/load, output bay, mode tray; detail di bagian 7 | bagian 7 |
| Kode | menu kanan tray (tidak bisa diklik kanan dengan akses saya) | `Source/UI/DSDSystemTray.cpp` |

Catatan proses:

- **Binary lama di `build/` (30 Nov) crash di `ntdll` saat `--snapshot`, dan `--quit-after=6` tidak keluar dalam 40 detik.**
  Build ulang dari `main` berjalan normal. Artinya binary di `build/` sempat tidak sesuai dengan `main`.
  Usul: M0 menambah langkah CI "build bersih lalu smoke test" sebelum rilis.
- Alat screenshot desktop tidak bisa menangkap atau mengklik window DSD Mixer di monitor 2 (hasilnya tertutup
  warna rata #1E1E1E). Karena itu window diambil langsung lewat API Windows, dan menu serta dialog yang perlu
  diklik diaudit dari kode. Usul: perluas `--snapshot` agar mencakup semua panel, di beberapa DPI dan lebar
  (bagian 5, U0-6), supaya audit UI berikutnya tidak bergantung pada klik.

---

## 2. Temuan per layar

Label: **[BUG]** salah secara fungsi atau visual, **[UX]** membingungkan atau lambat dipakai, **[SLOP]** terlihat
generik, tidak konsisten, atau dekoratif tanpa fungsi. Kolom "Strip?" menandai temuan yang menyentuh channel
strip. Layout strip dibekukan, jadi temuan itu hanya diusulkan sebagai perbaikan render (font, warna, DPI)
yang tidak mengubah tata letak dan kontrol, dan tetap menunggu persetujuan Rachel.

### 2.1 Shell dan top bar ([`live_topbar_overlap.png`](ui-audit/live_topbar_overlap.png))

| # | Temuan | Jenis | Strip? |
|---|---|---|---|
| T1 | Pada lebar logis 1280 px, label "48000 Hz" digambar menimpa tombol TOOLS ("48000 HzTOOLS"). Layout top bar memakai posisi tetap, bukan layout yang menyusut atau mengalir. | BUG | tidak |
| T2 | **Buffer default 480 sampel (10,00 ms)**. Dengan nilai bawaan ini, target preset < 10 ms dan monitoring penyanyi sudah gagal sejak awal. | BUG | tidak |
| T3 | Title bar Windows tetap putih, sementara aplikasinya gelap. Belum memakai `DWMWA_USE_IMMERSIVE_DARK_MODE`. | SLOP | tidak |
| T4 | Sepuluh tombol top bar memakai bobot visual yang sama ("tombol timbul" bevel abu-abu). Tidak ada hierarki: SAVE dan LOAD sama menonjolnya dengan ROUTING MATRIX. | UX | tidak |
| T5 | "DSD MIXER \| LEVEL 1" memakan ruang tanpa fungsi. "Level 1" adalah istilah internal. | UX | tidak |
| T6 | Status "AUDIO OK" dan "DSP: 1.8 %" adalah teks kecil. Tidak ada status LIVE/REC, xrun, latensi end-to-end, loudness stream, atau preset aktif. | UX | tidak |
| T7 | Tombol REMOTE menampilkan jumlah klien, tetapi tidak menunjukkan status keamanan (PIN atau TLS). | UX | tidak |
| T8 | Tidak ada menu atau shortcut keyboard. Semua aksi lewat tombol, dan TOOLS hanya berisi 3 item. | UX | tidak |

### 2.2 Area channel ([`live_main_monitor2.png`](ui-audit/live_main_monitor2.png))

| # | Temuan | Jenis | Strip? |
|---|---|---|---|
| C1 | Di monitor 1280 logis hanya 6,5 strip yang terlihat. Strip ke-7 terpotong di tengah karena scroll tidak berhenti di batas strip. | UX | tidak (viewport) |
| C2 | Scrollbar horizontal berupa garis biru tipis tanpa label bank. Tidak ada cara cepat lompat ke CH 9-16 (bank 1-8 / 9-16, atau pilih berdasarkan nama). | UX | tidak (viewport) |
| C3 | Pemilih sumber ("None ▾") memakai font default JUCE yang lebih besar dan tipis, tidak sama dengan typeface strip lainnya. | SLOP | ya, render saja |
| C4 | Sumber kosong ditampilkan "None" tanpa petunjuk. Untuk pengguna baru, 16 strip "None" tidak memberi arah. | UX | ya, teks saja |
| C5 | Skala fader memadatkan −40 dan −60 di ujung bawah. Lantai −60 dB (lihat PROP-002 B7). | BUG | ya, engine + label skala |
| C6 | Tidak ada indikator recall-safe dan tidak ada tanda channel yang berubah sejak preset terakhir. | UX | ya, perlu indikator baru (keputusan Rachel) |

### 2.3 Output bay

| # | Temuan | Jenis |
|---|---|---|
| O1 | Label "MASTER BUS" pada OUT 3/4 menyesatkan karena tidak ada master bus di signal path (PROP-002 D1). | BUG |
| O2 | Nama device dipotong ("Default ...") tanpa tooltip nama lengkap atau status (sample rate, drift, underrun). | UX |
| O3 | Label L/R di atas meter abu-abu muda di atas abu-abu, kontras sekitar 1,3:1. Tidak terbaca. | BUG (aksesibilitas) |
| O4 | Meter output tidak punya skala dB, tidak ada indikator limiter GR, dan tidak ada loudness. Angka loudness tersembunyi di dialog terpisah. | UX |
| O5 | Bay memakan ±35 % lebar layar di 1280 px untuk 4 output yang jarang disentuh, sementara strip channel berebut ruang. | UX |
| O6 | MON berwarna oranye sama dengan ON di strip, padahal artinya berbeda (tujuan monitor vs channel aktif). | UX |

### 2.4 Routing Matrix ([`routing_matrix_snapshot.png`](ui-audit/offscreen/routing_matrix_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| R1 | Tema putih terang, berbeda total dengan main view abu-abu dan Plugin Rack gelap. Tiga tema dalam satu aplikasi. | SLOP |
| R2 | Kolom OUT 2-4 terlihat seperti disabled (checkbox abu-abu pudar) padahal aktif. | BUG |
| R3 | Crosspoint berupa checkbox. Tidak menampilkan send level, PRE/POST, atau pan di sel. Semua hanya bisa dilihat lewat inspector di bawah. | UX |
| R4 | Fader inspector mungil tanpa skala. Field "0.0 dB" dan "0 dB" berdampingan tanpa keterangan. | UX |
| R5 | Preset routing (dropdown + Save, New, Rename, Delete + 3 tombol preset) adalah sistem preset kedua yang terpisah dari Scenes. | UX |

### 2.5 Performance Monitor ([`performance_monitor_snapshot.png`](ui-audit/offscreen/performance_monitor_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| P1 | Isinya teks debug ("[MEASURED: Win32 GetProcessTimes()]", "Policy: Fast Attack (>=4 blocks >60%)"). Informasi untuk developer tampil apa adanya ke pengguna. | SLOP |
| P2 | Hijau, biru dan merah dipakai sebagai warna judul, bukan sebagai status. | SLOP |
| P3 | Delapan bar worker menampilkan 0 % tapi memakan setengah tinggi dialog. | UX |
| P4 | "Estimated Path Latency ~10.16 ms" adalah angka yang salah karena tidak mencakup device dan FIFO (PROP-002 B11). | BUG |
| P5 | Saklar Plugin Delay Compensation (pengaturan audio) terselip di dialog diagnostik. | UX |

### 2.6 Remote ([`control_server_snapshot.png`](ui-audit/offscreen/control_server_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| S1 | Teks menyebut "Samsung Galaxy A9" sebagai satu-satunya perangkat. Klien sebenarnya web/PWA apa pun. | UX |
| S2 | PIN default "123456" ditampilkan besar. Dari sisi keamanan ini nilai bawaan yang buruk (PROP-002 B3). | BUG |
| S3 | Daftar endpoint memuat semua adapter (termasuk adapter virtual 192.168.76.x dan 192.168.188.x) tanpa nama adapter. | UX |
| S4 | Tidak ada QR code untuk pairing, tidak ada log percobaan gagal, tidak ada pilihan TLS. | UX |
| S5 | Gaya "terminal hijau di atas hitam" untuk daftar URL adalah dekorasi. | SLOP |

### 2.7 Scenes ([`scenes_snapshot.png`](ui-audit/offscreen/scenes_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| N1 | Delapan baris "Scene n / empty" dengan tiga tombol masing-masing. Tidak ada scene aktif, tidak ada waktu simpan, tidak ada recall-safe, tidak ada konfirmasi overwrite. | UX |
| N2 | Recall hanya lewat dialog modal. Saat siaran, pengguna harus membuka TOOLS → Scenes → RECALL (3 klik). | UX |
| N3 | Tombol RECALL dan CLEAR yang disabled masih bergaya bevel penuh, sehingga hampir sama dengan yang aktif. | SLOP |

### 2.8 Auto-Ducking ([`auto_duck_snapshot.png`](ui-audit/offscreen/auto_duck_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| A1 | Target dipilih dengan 16 tombol bernomor tanpa nama channel. Pengguna harus mengingat bahwa 6 = Spotify. | UX |
| A2 | Tidak ada meter trigger atau gain reduction, jadi threshold diatur tanpa umpan balik. | UX |
| A3 | Empat rule selalu tampil penuh walau kosong. | UX |
| A4 | Slider sistem (biru Windows) bercampur dengan kontrol bergaya konsol. | SLOP |

### 2.9 Loudness ([`loudness_snapshot.png`](ui-audit/offscreen/loudness_snapshot.png))

| # | Temuan | Jenis |
|---|---|---|
| L1 | Hanya angka. Tidak ada bar M/S terhadap target, grafik histori, LRA, atau alarm. | UX |
| L2 | Target dipilih global, padahal bus stream dan bus rekaman butuh target berbeda. | UX |
| L3 | Checkbox "True-peak limiter" + slider + "limiter off" ditulis tiga kali per kolom. Status limiter seharusnya terlihat di output bay. | UX |

### 2.10 Dialog yang diaudit dari kode

| # | Temuan | Jenis |
|---|---|---|
| D1 | Audio Device memakai `juce::AudioDeviceSelectorComponent` bawaan: tampilan generik JUCE, tanpa rekomendasi buffer. Koreksi dari uji langsung: device utama **sudah bisa** memilih Windows Audio Exclusive dan Low Latency; yang tidak ada adalah ASIO, dan device sekunder dipaksa shared (`MultiDeviceManager.cpp:515`). | SLOP |
| D2 | Plugin Rack bertema gelap (`0xff2A2D35`) dengan tombol hijau tua dan merah tua yang diwarnai manual, berbeda dari dialog lain. | SLOP |
| D3 | Semua alat dibuka sebagai `DialogWindow` modal terpisah. Banyak jendela kecil di atas mixer saat siaran. | UX |
| D4 | Jumlah warna hardcode per file: Remote 34, LookAndFeel 21, TopBar 21, Routing 19, Plugin Rack 17, OutputBayStrip 14. Token desain tidak dipakai secara konsisten. | SLOP |

---

## 3. Akar masalah

1. **Tidak ada sistem layout.** Setiap komponen menghitung posisinya sendiri dengan angka tetap, sehingga DPI dan lebar layar mematahkannya (T1, C1).
2. **Tidak ada satu sumber token.** Warna dan font ditulis di tiap file, sehingga muncul tiga tema (R1, D2, D4).
3. **Model "satu fitur = satu dialog modal".** Fitur siaran (scene, loudness, ducking) jauh dari tangan saat live (N2, D3).
4. **Status sistem tidak punya tempat.** Latensi, keamanan, recording, loudness dan preset tersebar atau tidak ada (T6, O4, P4).

---

## 4. Fitur tambahan yang saya rekomendasikan

Fitur ini melengkapi P0-P4 di PROP-002. Kode "R" bisa dipakai sebagai ID task.

| ID | Fitur | Alasan |
|---|---|---|
| R1 | **Cough / talk key** per mic (tombol tahan untuk mute sementara, tanpa klik) | standar konsol radio, paling sering dipakai saat live |
| R2 | **BRB / Safe mode** satu tombol: semua mic mute di semua bus stream, musik jeda naik, monitor tetap | aman saat istirahat |
| R3 | **Auto level matching** sumber aplikasi: Discord, YouTube dan game dinormalisasi ke target LUFS per channel (AGC lambat) | volume tamu dan video tidak naik-turun |
| R4 | **Analyzer**: RTA/spektrum, meter korelasi fase, goniometer pada bus mana pun | standar meja broadcast; membantu EQ vokal |
| R5 | **Headphone section**: EQ koreksi headphone, crossfeed, limiter keamanan telinga | penyanyi memakai headphone berjam-jam |
| R6 | **First-run wizard**: pilih mic, uji level (target −18 dBFS RMS), pilih target loudness platform, buat 4 preset awal | menggantikan 16 strip "None" yang membingungkan |
| R7 | **Autosave + crash recovery**: snapshot sesi tiap 30 detik, pulihkan setelah crash | ada crash reporter tapi tidak ada pemulihan |
| R8 | **Show/sesi dengan histori versi** dan diff sebelum load | mencegah load sesi yang salah saat live |
| R9 | **Diagnostic bundle**: satu tombol untuk mengekspor log, crash, konfigurasi device dan histogram timing | dukungan pengguna |
| R10 | **Lokalisasi** Inggris, Indonesia, Jepang | audiens VTuber |
| R11 | **Update otomatis bertanda tangan** (kanal stabil dan beta) | binary portable saat ini tidak punya jalur update |
| R12 | **Mode Stream Deck / Companion siap pakai**: profil tombol bawaan untuk preset, cough, BRB, marker | onboarding hardware |
| R13 | **Event log siaran**: preset recall, mute, alarm, dan klien remote, dengan timestamp, diekspor ke marker OBS | review setelah siaran |
| R14 | **Mic "chat mode" ducking cerdas**: ducking musik hanya saat pengguna bicara, bukan saat tamu bicara (sidechain berbasis VAD) | lebih alami dari ducking berbasis level |

### 4.1 P4-8 Virtual Audio Device (disetujui Rachel) — catatan teknis awal

| Aspek | Usulan |
|---|---|
| Bentuk | Driver WaveRT berbasis sampel Microsoft SysVAD, beberapa endpoint: "DSD Stream", "DSD Chat", "DSD Music", "DSD Game" (render) dan "DSD Mix Out" (capture) |
| Jalur data | ring buffer di shared memory driver ↔ DSD Mixer, clock dikendalikan oleh engine (tanpa resampling di jalur utama) |
| Routing per aplikasi | arahkan Discord dan game ke endpoint DSD. API "app volume and device preferences" milik Windows tidak terdokumentasi, jadi harus ada fallback manual. |
| Penandatanganan | perlu sertifikat EV dan Microsoft attestation signing lewat Partner Center untuk rilis. Selama pengembangan memakai test signing mode. |
| Risiko | bug driver = BSOD. Harus ada test HLK minimal, verifier (Driver Verifier), dan uninstaller bersih. |
| Milestone | dipisah menjadi M9 tersendiri, setelah engine v2 stabil (driver bergantung pada clock engine v2) |

---

## 5. Jalur rebuild UI

Prinsip: strip channel tetap sama (layout dan kontrol). Yang dibangun ulang adalah shell di sekitarnya.

### U0 — Fondasi (tanpa perubahan visual besar)

| ID | Isi | Gate |
|---|---|---|
| U0-1 | `DSDTokens.h`: warna semantik, ukuran, radius dan typeface. Semua `Colour(0x…)` di `UI/*.cpp` diganti token. | grep CI: 0 literal warna di luar file token |
| U0-2 | Typeface tertanam: satu sans (mis. Inter, OFL) + satu mono untuk angka (mis. JetBrains Mono, OFL). Pemilih sumber memakai font yang sama (C3). | snapshot |
| U0-3 | Per-monitor DPI v2 + title bar gelap (T3) | snapshot di 100/150/200 % |
| U0-4 | Layout berbasis FlexBox/Grid di top bar dan panel, tanpa koordinat tetap (T1) | snapshot di lebar logis 1280, 1920, 2560 tanpa tumpang tindih |
| U0-5 | Buffer default 128 sampel dengan peringatan bila > 256 (T2) | test default |
| U0-6 | `--snapshot` diperluas: semua panel, menu, dialog device, plugin rack, dan kombinasi DPI × lebar; hasil dibandingkan dengan baseline (golden) | CI menghasilkan galeri snapshot |

### U1 — Shell baru

```
┌──────────────────────────────────────────────────────────────────────────────┐
│ [DSD] │ PRESETS: [SINGING][CHAT][NARRATOR][RADIO][+]  │ LIVE ● REC ● │ −16.2 LUFS │ 3.1 ms │ ⚙ │
├──────────────────────────────────────────────────────────────┬───────────────┤
│  BANK [1-8][9-16][APPS]                                      │ SIDE PANEL    │
│  ┌──────┬──────┬──────┬──────┬──────┬──────┬──────┬──────┐   │ (tab)         │
│  │strip │strip │strip │strip │strip │strip │strip │strip │   │ Routing       │
│  │ (tetap sama seperti sekarang)                        │   │ Presets       │
│  │      │      │      │      │      │      │      │      │   │ Loudness      │
│  └──────┴──────┴──────┴──────┴──────┴──────┴──────┴──────┘   │ Ducking       │
│                                                              │ Remote        │
├──────────────────────────────────────────────────────────────┤ Plugins       │
│ OUTPUT/MASTER: OUT1..OUT4 ringkas + meter standar + GR + LUFS │ Performance   │
├──────────────────────────────────────────────────────────────┴───────────────┤
│ status: 48 kHz · 128 smp · xrun 0 · remote 2 (PIN, TLS) · OBS terhubung · log │
└──────────────────────────────────────────────────────────────────────────────┘
```

| ID | Isi | Menjawab |
|---|---|---|
| U1-1 | Top bar 3 zona: identitas + preset bar, status siaran (LIVE/REC/OBS/loudness/latensi), pengaturan | T4-T7, N2 |
| U1-2 | Pemilih bank dan scroll yang berhenti di batas strip | C1, C2 |
| U1-3 | Side panel bertab yang bisa dilepas ke jendela sendiri (untuk monitor 2), menggantikan dialog modal | D3 |
| U1-4 | Status bar bawah dengan event log | T6, R13 |
| U1-5 | Command palette (Ctrl+K) + shortcut keyboard untuk semua aksi | T8 |

### U2 — Output dan master

Output bay diringkas: meter dengan mode standar dan skala dB, GR limiter, LUFS short-term per bus, monitor
section (PFL/AFL/dim/talkback). Label "MASTER BUS" diganti peran yang sebenarnya, dan device lengkap
ditampilkan di tooltip beserta statusnya. Menjawab O1-O6.

### U3 — Panel per fitur

| Panel | Rework |
|---|---|
| Routing | grid gelap mengikuti token; sel menampilkan level, PRE/POST dan pan; mix-minus otomatis; satu sistem preset dengan Presets (R1-R5) |
| Presets | grid tombol besar, preset aktif, recall-safe per channel, scope, waktu transisi, konfirmasi overwrite (N1-N3) |
| Loudness | bar M/S terhadap target, grafik 10 menit, LRA, target per bus, alarm (L1-L3) |
| Ducking | target berdasarkan nama channel, meter trigger dan GR, rule kosong diciutkan (A1-A4) |
| Remote | QR pairing, nama adapter, status PIN/TLS, log gagal; teks "Samsung A9" dihapus (S1-S5) |
| Performance | tampilan pengguna (DSP load, xrun, latensi end-to-end) + mode developer terpisah untuk detail worker; PDC pindah ke pengaturan audio (P1-P5) |
| Audio Device | dialog sendiri: backend, buffer dengan rekomendasi, latensi terukur, device sekunder dan drift (D1) |
| Plugin Rack | mengikuti token, editor built-in yang konsisten, A/B (D2) |

### U4 — Web client dan Stream Deck

Paritas dengan desktop: preset grid, fader semua bus, loudness, cough/BRB; mode tablet dan mode
"Stream Deck" (grid tombol besar).

### U5 — Pemolesan

First-run wizard (R6), empty state yang memberi arah (C4), error state (device hilang, plugin crash),
kontras teks ≥ 4.5:1 dan fokus keyboard terlihat (WCAG 2.2 AA), tanpa animasi dekoratif (hanya transisi
status ≤ 150 ms).

### Gate untuk setiap langkah U

1. Galeri snapshot dibuat dari U0-6, dengan sebelum dan sesudah di 100/150/200 % dan lebar 1280/1920/2560.
2. Snapshot channel strip identik piksel dengan baseline, kecuali perbaikan render yang disetujui Rachel.
3. Lolos grep token dan cek kontras otomatis.
4. Review Rachel sebelum lanjut ke langkah U berikutnya.

### Penempatan di roadmap PROP-002

| Milestone | Isi UI |
|---|---|
| M0 | U0-6 (galeri snapshot) dan smoke test build bersih |
| M1 | U0-1 s/d U0-5 |
| M3 | U1-1 (preset bar) bersama Preset Switcher |
| M5 | U1-2 s/d U1-5, U2, U3 |
| M6-M7 | U4, U5 |
| M9 | P4-8 virtual audio device (bagian 4.1) |

---

## 6. Keputusan yang perlu Rachel ambil

1. **Render strip (C3, C5, C6):** boleh memperbaiki font pemilih sumber, label skala fader, dan menambah
   indikator kecil recall-safe atau "berubah" tanpa mengubah layout? Usul saya: boleh, dengan snapshot
   sebelum dan sesudah.
2. **Typeface:** Inter + JetBrains Mono (keduanya OFL), atau ada font identitas DSD?
3. **Side panel vs jendela terpisah:** usul saya side panel yang bisa dilepas ke monitor 2.
4. **Fitur R1-R14:** mana yang masuk M6/M7? Usul saya R1, R2, R6, R7 wajib; sisanya menyusul.


---

## 7. Uji langsung semua window dan mode tray

Dijalankan 2026-12-12 dari build Release `main`, di monitor utama (monitor 2 tidak bisa dilihat oleh alat
screenshot). Pengaturan `%APPDATA%\DSDMixer` dicadangkan sebelum uji dan dikembalikan sesudahnya; OUT 1 dan
OUT 2 di-mute selama uji supaya sinyal tes tidak keluar ke speaker.

### 7.1 Bug yang ditemukan saat pemakaian

| # | Bug | Cara mereproduksi | Penyebab |
|---|---|---|---|
| H1 | **"Sine Wave (1 kHz)" diam total.** Meter tetap −∞. Pink Noise bekerja normal. | Pilih sumber CH 01 → Test Tone Generators → Sine Wave | `ChannelStrip.cpp:281` membuat `SineInputSource` tanpa `setEnabled(true)`; default `isEnabled{false}` (`AudioInputSource.h:129`). Jalur load sesi (`SessionManager.cpp:208`) memanggilnya, menu strip tidak. |
| H2 | **Roda mouse di atas strip mengubah fader**, bukan menggulir. Satu gulir tidak sengaja menurunkan CH 07 ke −7,4 dB. | Arahkan mouse ke area fader, scroll | slider JUCE menerima wheel secara default. Saat live ini berbahaya. |
| H3 | **Gain bisa melewati skala.** Satu drag pendek ke atas melompat ke +22,3 dB, padahal skala knob +20. | Drag knob GAIN CH 01 ke atas ±40 px | rentang slider lebih besar dari label, sensitivitas drag terlalu tinggi |
| H4 | **Clip tidak terlihat di strip.** Dengan gain +22 dB, Stage Meters mencatat "CLIP RECORDED" di tahap B, C dan D, tetapi meter strip (tahap A, input mentah) tetap hijau −18 dBFS. | Naikkan gain, buka Stage Meters | meter strip mengukur sebelum gain |
| H5 | **Dialog Audio Device, Routing Matrix, Stage Meters dan Remote terbuka dengan title bar di luar layar** (di atas tepi atas). Tombol tutup dan drag tidak terjangkau; hanya bisa ditutup dengan Esc. | Window utama maximized, buka dialog | posisi dialog dihitung relatif ke atas window tanpa dibatasi area kerja layar |
| H6 | **Performance Monitor menampilkan sumber basi**: "Capture Path: Direct Hardware / Sine Generator" saat CH 01 sudah Pink Noise. | Ganti sumber, buka Perf Monitor | label tidak diperbarui saat sumber berganti |
| H7 | **Loudness Integrated tidak pernah basi.** OUT 3 tetap menampilkan −38,0 LUFS setelah route dilepas; M dan S kosong, I tetap ada tanpa tanda "berhenti" atau "lama". | Route ke OUT 3 sebentar, lepas, buka Loudness | integrasi berjalan terus tanpa reset otomatis atau status gate |
| H8 | **Scenes, Auto-Ducking, Loudness modal.** Mixer tidak bisa disentuh selama dialog terbuka, jadi threshold ducking tidak bisa diatur sambil mengubah fader, dan scene tidak bisa disimpan setelah mengubah mix tanpa tutup-buka dialog. | Buka dialog, coba geser fader | `DialogWindow` modal |

### 7.2 Yang bekerja dengan benar

| Fitur | Hasil |
|---|---|
| Pemilih sumber | daftar lengkap: input hardware, 20+ aplikasi (capture per proses), device Windows, generator tes |
| PFL | sinyal muncul di OUT 2 Headphones (−15,2 dBFS) |
| DM dan PFL | saling eksklusif dengan benar |
| Double-click | reset gain dan fader ke 0 dB; double-click nama channel membuka edit nama |
| Plugin rack | menu built-in (Gate, EQ, Compressor) dan VST3 hasil scan; tambah, buka editor, hapus berjalan |
| Routing Matrix | klik sel menyambung route dan level OUT 3 langsung naik; PRE/POST dan Disconnect bekerja |
| Scenes | Store memberi timestamp; Recall mengembalikan fader dan mute |
| Auto-Ducking | rule CH 01 → CH 2 berubah dari "idle 0.0 dB" ke "DUCKING −12.0 dB" saat sinyal melewati threshold |
| Save / Load | dialog file Windows native, filter `*.dsd` |
| Tray | close (X) menyembunyikan window dan tombol taskbar; ikon tetap di tray; double-click mengembalikan window dalam keadaan maximized; audio tetap jalan selama tersembunyi |

### 7.3 Temuan UX dari pemakaian

| # | Temuan |
|---|---|
| H9 | Menu Add Plugin mencampur instrumen (Dexed, BBC Symphony Orchestra, Surge) dengan efek. Instrumen tidak berguna di channel mixer dan seharusnya disaring atau dipisah. |
| H10 | Editor DSD EQ built-in adalah daftar parameter generik JUCE (kotak angka, tema terang, perlu scroll), tanpa kurva EQ. Gate dan Compressor sama. |
| H11 | Hapus plugin (×) langsung, tanpa konfirmasi atau undo. |
| H12 | Daftar output menampilkan device fisik yang sama dua kali: "Default Master Out [Clean Direct]" dan "Headphones (4- HD USB Audio Device)", tanpa keterangan bahwa itu device yang sama. |
| H13 | Preset Routing ("1-to-1 Direct Split") tetap tertulis setelah matrix diubah; tidak ada tanda "diubah". |
| H14 | Tag PRE di sel routing sangat kecil, mudah terlewat. |
| H15 | Ducking tidak terlihat di strip target. CH 02 tidak menunjukkan sedang di-duck −12 dB. |
| H16 | Performance Monitor menjaga 6 dari 8 worker aktif pada beban DSP 2,3 %. |
| H17 | Tidak ada shortcut keyboard sama sekali (Ctrl+S tidak menyimpan). |
| H18 | Tidak ada nama sesi aktif di mana pun; dialog Save mulai di Documents dengan nama kosong. |
| H19 | Di ukuran default (1360×720) hanya 7,5 strip terlihat, fader menjadi pendek, output bay ±35 % lebar. Scroll ke kanan juga berhenti di tengah strip (CH 05 terpotong di kiri). |

### 7.4 Mode tray

| # | Temuan |
|---|---|
| T-1 | Saat pertama kali close, tidak ada notifikasi bahwa aplikasi masih berjalan di tray. Pengguna bisa mengira sudah keluar, padahal audio dan server remote tetap aktif. |
| T-2 | Ikon tray tersembunyi di overflow Windows secara default; tidak ada ajakan untuk menyematkannya. |
| T-3 | Tooltip statis ("DSD Mixer - Digital Audio Mixing Engine"). Seharusnya menunjukkan status: preset aktif, LIVE/REC, klien remote, DSP. |
| T-4 | Klik kiri sekali tidak melakukan apa pun; hanya double-click yang membuka. Kebiasaan Windows: satu klik membuka. |
| T-5 | Menu kanan (dari kode `DSDSystemTray.cpp`): Open/Hide, status server remote, Start/Stop Remote, toggle "Minimize to Tray on Close", Exit. Tidak ada aksi siaran: ganti preset, mute semua mic, cough/BRB, atau pilih device. Menu ini tidak bisa saya klik kanan karena akses taskbar saya hanya klik kiri. |
| T-6 | "Exit DSD Mixer" langsung keluar tanpa konfirmasi, walau sedang live atau ada klien remote terhubung. |

### 7.5 Dampak ke rencana

- **H1, H2, H5 dan H8 masuk M0** (perbaikan cepat). H1 satu baris. H2: matikan wheel pada fader, atau minta
  Ctrl+wheel. H5: batasi posisi dialog ke area kerja layar. H8 hilang sendiri saat dialog menjadi side panel (U1-3).
- **H3, H4 menyentuh strip.** Usul: batas gain mengikuti skala dan meter strip post-gain atau indikator clip
  terpisah, tanpa mengubah layout. Perlu persetujuan Rachel.
- **Tray (T-1 s/d T-6) menjadi U1-6 baru:** menu tray dengan preset, mute mic, BRB, status di tooltip,
  satu klik membuka, notifikasi pertama kali, konfirmasi Exit saat live.
- **Koreksi PROP-002 G1:** device utama sudah bisa WASAPI Exclusive dan Low Latency lewat dialog JUCE. Yang
  belum ada adalah ASIO dan mode selain shared untuk device sekunder.
