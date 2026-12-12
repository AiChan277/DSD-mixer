# DSDM-PROP-002 — Audit dan Usulan Rework DSD Mixer v2

| Field | Value |
|---|---|
| Document ID | DSDM-PROP-002 |
| Versi | 0.1 (draf usulan, belum normatif) |
| Tanggal | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Basis kode | `main` @ 7444aca (v1.2.0) |
| Status | Disetujui Rachel 2026-12-12, termasuk P4-8 (virtual audio device). Audit UI, fitur tambahan dan jalur rebuild UI ada di [DSDM-PROP-003](DSD-MIXER-V2-UI-AUDIT.md). Isi dokumen ini akan dipecah ke dokumen normatif bergaya DSD Umbra (bagian 8). |

---

## 0. Ringkasan

DSD Mixer v1.2 sudah punya fondasi yang jauh di atas rata-rata software mixer untuk streamer:
scheduler multi-core dengan MMCSS "Pro Audio", plugin rack yang lock-free (RCU + crossfade bypass),
FIFO resampling adaptif untuk drift antar-device, loudness BS.1770 dengan gating yang benar, true-peak
limiter 4x oversampling, dan ±700 CHECK di dua test suite. Ini bukan "AI slop" di level engine.

Tapi untuk target "terlalu capable untuk VTuber/VSinger" (broadcast-grade), ada tiga kelompok masalah:

1. **Bug dan risiko nyata** (bagian 2.1): race condition yang bisa crash di ganti output device,
   output bermute yang membuat FIFO device kelaparan, kontrol yang klik saat di-toggle, meter yang
   tidak mengikuti standar balistik mana pun, dan remote control yang plaintext tanpa proteksi brute-force.
2. **Desain yang kurang pas** (bagian 2.2): Master bus dan submix bus ada di kode tapi tidak pernah
   dipakai di signal path, `sendPan` disimpan tapi tidak diproses, preset/scene diterapkan lewat parse
   JSON di message thread, latensi yang dilaporkan hanya ukuran blok.
3. **Yang hilang** (bagian 2.3): ASIO dimatikan dan hanya WASAPI shared mode (fatal untuk monitoring
   penyanyi), tidak ada mix-minus / talkback / broadcast delay, tidak ada integrasi OBS / VTube Studio,
   tidak ada recording multitrack, tidak ada standar kontrol jaringan (OSC, AES70, NMOS IS-12).

Usulan dibagi lima tingkat: **P0** perbaikan wajib, **P1** rebuild engine v2 (graph + snapshot atomik,
syarat untuk preset < 10 ms), **P2** fitur broadcast, **P3** fitur khusus VTuber/VSinger,
**P4** fitur "overkill" level fasilitas broadcast IP.

---

## 1. Metode

Yang dibaca: seluruh `Source/` (Audio, Channel, Routing, Output, Bus, Master, DSP, Plugin, Scheduler,
Control, Session, UI), `Tests/`, `WebClient/`, `CMakeLists.txt`, README dan 5 dokumen di `docs/`.
Yang dicari di web: standar loudness (ITU-R BS.1770-5, EBU R128 + Tech 3341/3342/3343, AES TD1008),
standar kontrol jaringan (AES70/OCA, Ember+, AMWA NMOS IS-12/MS-05, OSC), praktik konsol broadcast
(Calrec, Lawo, Fairlight: snapshot isolate, mix-minus/IFB), audio Windows latensi rendah
(IAudioClient3), noise suppression (DeepFilterNet, RNNoise), ekosistem streamer (obs-websocket 5,
VTube Studio API, Bitfocus Companion, RØDECaster Pro II, Wave Link, GoXLR).

Belum dilakukan: build dan menjalankan test, pengukuran latensi nyata, profiling. Temuan yang ditandai
**(verifikasi)** adalah hasil membaca kode dan perlu dibuktikan dengan test sebelum diperbaiki.

---

## 2. Temuan audit

### 2.1 Bug dan risiko (urut dari yang paling berat)

| # | Temuan | Lokasi | Dampak | Berat |
|---|---|---|---|---|
| B1 | Ganti output device mereset `outputSink` (unique_ptr) dari UI thread tanpa sinkronisasi, sementara audio thread memanggil `outputSink->writeBlock` | [OutputBus.cpp:13](../../Source/Output/OutputBus.cpp), [OutputBayStrip.cpp:196-219](../../Source/UI/OutputBayStrip.cpp) | use-after-free, crash saat siaran **(verifikasi)** | Kritis |
| B2 | Output yang di-MUTE berhenti menulis ke sink device sekunder | [OutputBus.cpp:81](../../Source/Output/OutputBus.cpp) | FIFO device kosong → underrun, resampler kehilangan acuan drift, latensi meloncat saat unmute **(verifikasi)** | Tinggi |
| B3 | Remote control: WebSocket plaintext, bind `0.0.0.0`, PIN 6 digit dibandingkan dengan `==` (tidak constant-time), tidak ada lockout percobaan, PIN kosong = tanpa auth | [ClientManager.cpp:21-26](../../Source/Control/ClientManager.cpp) | siapa pun di LAN/Wi-Fi publik (event, kafe) bisa brute-force 10⁶ PIN dan mengendalikan mixer | Tinggi |
| B4 | PAD, polarity, mono, HPF on/off di-switch keras per sampel tanpa ramp | [AudioChannel.cpp:140-170](../../Source/Channel/AudioChannel.cpp) | klik terdengar di stream setiap tombol ditekan, termasuk saat preset recall | Tinggi |
| B5 | Sumber input diambil dengan `try_lock`; kalau UI sedang memegang `sourceMutex` (ganti sumber / prepare), blok audio dibuat senyap | [AudioChannel.cpp:132](../../Source/Channel/AudioChannel.cpp) | dropout satu blok; `prepare()` di dalam lock juga mengalokasi | Sedang |
| B6 | Smoothing gain eksponensial τ = 15 ms; target baru tercapai ±75 ms dan tidak pernah tepat | [GainProcessor.h:29](../../Source/DSP/GainProcessor.h) | preset < 10 ms mustahil; fader remote terasa "lembek" | Sedang |
| B7 | Fader/gain dipotong di −60 dB → langsung 0 (diskontinu); fader tidak punya −∞ yang sebenarnya | [GainProcessor.h:16](../../Source/DSP/GainProcessor.h), [AudioTypes.h](../../Source/Audio/AudioTypes.h) | fade-out terdengar "jatuh" di ekor; tidak sesuai konvensi konsol (−∞ s/d +10) | Sedang |
| B8 | Meter: "RMS" dihitung per blok (bergantung buffer size), peak-hold turun linear di domain amplitudo, tidak ada balistik standar | [MeterProcessor.cpp](../../Source/DSP/MeterProcessor.cpp) | angka meter berbeda di 64 vs 512 sampel; tidak bisa dibandingkan dengan meter mana pun (PPM/VU/sample peak IEC) | Sedang |
| B9 | Perintah remote dieksekusi lewat `MessageManager::callAsync` | [ControlServer.cpp:307](../../Source/Control/ControlServer.cpp) | latensi perintah bergantung pada beban UI (repaint, dialog modal); jitter puluhan ms | Sedang |
| B10 | Restore session mencocokkan app capture hanya berdasarkan nama saat load; kalau app belum jalan, channel jadi kosong dan tidak pernah tersambung lagi | [SessionManager.cpp:215-245](../../Source/Session/SessionManager.cpp) | setelah reboot, Discord/browser/game yang dibuka belakangan tidak masuk mix | Sedang |
| B11 | Latensi yang dilaporkan = ukuran blok saja | [AudioEngine.cpp `getEstimatedOutputLatencyMs`](../../Source/Audio/AudioEngine.cpp) | tidak memasukkan buffer device, FIFO capture, limiter look-ahead, PDC | Rendah |
| B12 | README dan kode mengklaim BS.1770-4; versi berlaku BS.1770-5 (Nov 2023) | [LoudnessMeter.h:11](../../Source/DSP/LoudnessMeter.h) | klaim kepatuhan usang (algoritma stereo sama, cukup verifikasi + ganti klaim) | Rendah |

### 2.2 Desain yang kurang pas

| # | Temuan | Kenapa kurang pas | Arah perbaikan |
|---|---|---|---|
| D1 | `MasterBus`, `BusManager` (4 submix) dan `MasterStrip` ada di kode, di-`prepare`, tapi tidak pernah ada di signal path; `MainView` tidak memakai `MasterStrip` | kode mati yang menyesatkan; tidak ada group/VCA/submix padahal itu dasar konsol | dibangun ulang sebagai node di graph (P1) atau dihapus |
| D2 | `RouteMatrixCell::sendPan` disimpan, diserialisasi, punya perintah `RoutePan` di DSDCP, tapi `RoutingEngine` tidak memakainya | perintah protokol yang tidak melakukan apa-apa | implement atau hapus dari protokol |
| D3 | Routing hanya 16 channel → 4 bus stereo, konstanta `*_LEVEL1` di-hardcode di loop routing | tidak bisa aux/IFB per tamu, tidak bisa mix-minus | graph dengan bus bertipe (P1) |
| D4 | Scene = 8 slot, diterapkan dengan parse `juce::var` di message thread satu parameter per satu; parameter plugin tidak ikut (hanya bypass); tidak ada recall-safe, tidak ada waktu transisi | tidak memenuhi preset < 10 ms; Singing vs Chat justru beda di EQ/comp | snapshot terkompilasi + swap atomik di audio thread (P1-3) |
| D5 | PFL menggantikan seluruh isi bus monitor; tidak ada AFL, PFL level/dim, talkback | konsol broadcast punya PFL/AFL terpisah dengan dim dan talkback | sistem monitor (P2-4) |
| D6 | Solo = "solo in place" global yang memotong semua route program | di broadcast, SIP pada program adalah bahaya (memotong siaran); yang dipakai PFL/AFL | solo diarahkan ke monitor saja, SIP opsional dengan kunci |
| D7 | HPF tetap 80 Hz / 12 dB per oktaf | konsol menyediakan frekuensi variabel | HPF variabel 20-400 Hz, 12/18/24 dB |
| D8 | Built-in EQ: 1 shelf rendah, 2 mid, 1 shelf tinggi, tanpa dynamic EQ / de-esser; compressor tanpa sidechain/lookahead | cukup untuk dasar, kurang untuk vokal nyanyi | prosesor vokal lengkap (P3-1) |
| D9 | UI memakai 181 warna hardcode di `UI/*.cpp` walau ada `DSD_UI_DESIGN_SYSTEM.md` | token desain tidak menjadi satu-satunya sumber | token di `DSDLookAndFeel`, linter grep di CI |
| D10 | Akar repo lokal penuh artefak debug (±150 PNG crop, `hs_err_pid*.log`, `*.obj`) walau di-ignore git | menyulitkan agent dan reviewer | pindah ke `tools/snapshots/` atau hapus |

### 2.3 Yang hilang (gap terhadap standar dan kebutuhan)

| # | Yang hilang | Kenapa penting untuk VTuber/VSinger | Referensi |
|---|---|---|---|
| G1 | **ASIO dimatikan** (`JUCE_ASIO=0`). Device utama bisa memilih WASAPI Exclusive / Low Latency lewat dialog JUCE (dikoreksi dari uji langsung, lihat PROP-003 §7), tetapi device sekunder dipaksa shared | penyanyi butuh monitoring < 10 ms round-trip; WASAPI shared biasanya 20-30 ms | [CMakeLists.txt:158](../../CMakeLists.txt), [MultiDeviceManager.cpp:515](../../Source/Audio/MultiDeviceManager.cpp), Microsoft IAudioClient3 |
| G2 | Tidak ada loudness range (LRA), logging loudness, EBU Mode (Tech 3341), loudness per channel | laporan loudness per stream, cek konsistensi vokal vs musik | EBU Tech 3341/3342 (2023) |
| G3 | Tidak ada mix-minus / N-1 untuk tamu (Discord collab) | tamu collab mendengar dirinya sendiri = echo | praktik konsol broadcast (IFB/mix-minus) |
| G4 | Tidak ada talkback, oscillator/tone generator, slate | standar konsol | |
| G5 | Tidak ada broadcast delay (profanity dump) | aman dari kata kasar/doxxing tidak sengaja | praktik radio siaran langsung |
| G6 | Tidak ada perekaman (multitrack, ISO per channel, replay buffer) | VSinger butuh rekaman stem untuk cover/edit | |
| G7 | Tidak ada delay per channel (sinkronisasi audio ke avatar/video) | tracking VTube Studio + capture kamera menambah latensi video 50-150 ms; audio harus ditunda agar lip-sync | |
| G8 | Tidak ada noise suppression AI, de-esser, de-plosive, pitch correction, harmonizer, voice changer | inti kebutuhan VTuber/VSinger | DeepFilterNet (MIT/Apache-2.0), RNNoise |
| G9 | Tidak ada integrasi OBS (obs-websocket 5), VTube Studio API, Bitfocus Companion / Stream Deck, MIDI controller | otomasi: ganti scene OBS → preset mixer; suara → ekspresi avatar | obs-websocket 5 protocol, VTS Public API (ws://localhost:8001) |
| G10 | Tidak ada standar kontrol jaringan terbuka: OSC, AES70/OCA, NMOS IS-12, Ember+ | Companion/TouchOSC bicara OSC; fasilitas broadcast bicara Ember+/IS-12 | OSC 1.0, AES70-2024, AMWA IS-12/MS-05 |
| G11 | Tidak ada audio over IP (AES67 / SMPTE ST 2110-30, NDI audio, VBAN) | dual-PC streaming (PC game + PC stream) tanpa kabel | AES67, ST 2110-30 |
| G12 | Tidak ada perintah remote untuk scene, plugin, sumber, loudness, limiter, ducking | WebClient hanya bisa sebagian kecil fungsi | DSDCP v1 |
| G13 | Tidak ada undo/redo, A/B compare, lock surface (anti salah klik saat live) | standar konsol digital | |
| G14 | Tidak ada watchdog "silence detect" / dead-air alarm | standar playout radio | |

---

## 3. Status kepatuhan terhadap standar

| Standar | Status sekarang | Target v2 |
|---|---|---|
| ITU-R BS.1770-5 (2023) loudness + true peak | Diterapkan (klaim -4), stereo | Klaim -5, tambah multichannel bila bus > 2 ch, test vektor EBU Tech 3341/3342 |
| EBU R128 v5 + Tech 3341 (meter "EBU Mode") | Sebagian: M, S, I, TP | Tambah LRA (Tech 3342), skala EBU +9/+18, reset/pause/log |
| EBU Tech 3343 (praktik produksi) | Tidak | Dipakai sebagai acuan target −23 LUFS untuk VOD |
| AES TD1008 (streaming) | Target −16/−14 ada di pilihan | Preset target per platform: −14 (YouTube/Spotify), −16 (Apple/AES music), −17/−18 (speech) |
| IEC 60268-10 / -18, EBU Tech 3205 (PPM), IEC 60268-17 (VU) | Tidak; balistik buatan sendiri | Pilihan mode meter: sample peak, PPM EBU/Nordic/BBC, VU, K-meter |
| AES17 (pengukuran) | Tidak | Test generator + loopback test di CI |
| OSC 1.0 | Tidak | Server UDP + TCP (SLIP) |
| RFC 6455 WebSocket + TLS | WebSocket tanpa TLS | `wss://`, sertifikat self-signed + pairing |
| AES70-2024 (OCA) | Tidak | Opsional P4 |
| AMWA NMOS IS-04/IS-05/IS-12, MS-05 | Tidak | Opsional P4 |
| Ember+ (Lawo, open) | Tidak | Opsional P4 |
| AES67 / SMPTE ST 2110-30 | Tidak | Opsional P4 |
| WCAG 2.2 (kontras, fokus keyboard) untuk UI | Tidak dicek | Kontras AA, navigasi keyboard penuh |

---

## 4. Usulan

### P0 — Perbaikan wajib sebelum fitur baru

| ID | Isi | Accept |
|---|---|---|
| P0-1 | Sink output di-swap secara atomik (RCU seperti `PluginRack`), lama dibebaskan setelah audio thread keluar | stress test: 1000x ganti device saat audio jalan, tanpa crash, ASan/`/fsanitize=address` bersih |
| P0-2 | Output bermute tetap menulis silence ke sink | test: mute 10 detik → underrun = 0, latensi sink tetap |
| P0-3 | Semua switch (PAD, polarity, mono, HPF, ON/OFF) di-crossfade 2-5 ms | test: toggle pada sinus 1 kHz, puncak turunan < ambang klik |
| P0-4 | Smoothing gain linear dengan waktu tetap (default 5 ms, dapat diatur 0-50 ms), selesai tepat | test: target tercapai tepat di sampel ke-N |
| P0-5 | Fader −∞ s/d +10 dB dengan kurva taper konsol; −60 dB bukan lagi lantai | test taper + serialisasi lama tetap terbaca |
| P0-6 | Ganti sumber tanpa `try_lock` (swap pointer RCU) | test: ganti sumber 1000x, tidak ada blok senyap pada channel lain |
| P0-7 | Remote: lockout eksponensial setelah 5 PIN salah, compare constant-time, PIN kosong dilarang, bind default ke LAN interface terpilih, opsi `wss://` | test protokol untuk lockout dan TLS |
| P0-8 | Meter memakai integrasi tetap (bukan per blok) dan balistik dari standar | test: hasil sama di buffer 64/128/512 |
| P0-9 | App capture rebind otomatis saat proses dengan nama exe yang sama muncul | test dengan proses dummy |
| P0-10 | Hapus atau implement `sendPan`, `MasterBus`, `BusManager` (keputusan di P1) | tidak ada kode mati di signal path |

### P1 — Engine v2 (rebuild inti)

Ini syarat untuk preset < 10 ms dan untuk semua fitur di atasnya.

| ID | Isi |
|---|---|
| P1-1 | **Signal graph bertipe**: node Input, Channel, Group/Submix, Aux, Mix-minus, Master, Matrix, Output. Konfigurasi dikompilasi di message thread menjadi "execution plan" immutable lalu di-swap atomik ke audio thread. Jumlah channel/bus jadi parameter, bukan konstanta `LEVEL1`. |
| P1-2 | **Parameter store terpusat**: semua parameter (termasuk parameter plugin built-in) punya ID stabil (`ch.3.eq.mid1.gain`), nilai atomik, ramp per parameter. Satu-satunya jalan UI, remote, scene, otomasi untuk mengubah nilai. |
| P1-3 | **Snapshot/preset engine**: preset dikompilasi jadi array `{paramId, nilai}` di luar audio thread; recall = push pointer ke antrean lock-free SPSC; audio thread menerapkannya di awal blok berikutnya dengan ramp linear yang bisa diatur (0-10 ms, default 5 ms). Recall-safe per channel/per parameter, scope (pilih bagian yang ikut), crossfade untuk plugin pihak ketiga yang tidak bisa diubah cepat (dua instans, crossfade). |
| P1-4 | **Jalur perintah real-time**: perintah jaringan diparse di thread jaringan, divalidasi, lalu masuk antrean lock-free langsung ke engine; message thread hanya menerima notifikasi untuk UI. |
| P1-5 | **Audio backend**: aktifkan ASIO (cek lisensi SDK), WASAPI exclusive, WASAPI shared low-latency via `IAudioClient3`; pemilih backend di dialog Audio Device. |
| P1-6 | **Latency accounting**: laporan latensi end-to-end per jalur (device in + blok + plugin + PDC + limiter + device out + FIFO sekunder), ditampilkan dan dikirim lewat remote. |
| P1-7 | **Pengukuran waktu recall**: timestamp di thread jaringan → timestamp sampel pertama yang berubah di audio thread; histogram p50/p99 di Performance Monitor. Target: p99 < 10 ms pada 48 kHz / 256 sampel. |

Anggaran waktu preset (48 kHz, buffer 256 = 5,33 ms):

| Tahap | Anggaran |
|---|---|
| Jaringan LAN (UDP/OSC atau WebSocket) | < 1 ms |
| Parse + validasi di thread jaringan | < 0,2 ms |
| Tunggu awal blok berikutnya (terburuk) | ≤ 5,33 ms |
| Ramp parameter (default) | 3 ms (dapat 0-10 ms; nilai > sisa anggaran melanggar target, UI memberi peringatan) |
| **Total terburuk** | **< 9,6 ms** |

Catatan: pada buffer 512 sampel (10,7 ms) target < 10 ms tidak bisa dijamin; spesifikasi akan menyatakan batas buffer maksimum (≤ 256 pada 48 kHz).

### P2 — Fitur broadcast

| ID | Fitur |
|---|---|
| P2-1 | Loudness lengkap: M/S/I/LRA/TP per bus dan per channel, EBU Mode, histori grafik, log CSV per sesi, preset target per platform, alarm melewati target |
| P2-2 | Mode meter standar: sample peak, PPM (EBU Tech 3205 / Nordic / BBC), VU (IEC 60268-17), K-12/14/20 |
| P2-3 | Mix-minus / N-1 otomatis untuk setiap tamu (Discord, telepon, co-host) |
| P2-4 | Sistem monitor: PFL dan AFL terpisah, PFL dim, mono check, talkback (mic talkback ke bus pilihan, dim otomatis), oscillator 1 kHz / pink noise / slate |
| P2-5 | Broadcast delay 0-30 detik pada bus stream dengan tombol DUMP dan "catch-up" tanpa terdengar |
| P2-6 | Group/VCA, submix, aux send pre/post dengan pan, mute group |
| P2-7 | Silence detect / dead-air alarm, overload alarm, device lost alarm, dikirim ke remote |
| P2-8 | Perekaman: multitrack WAV/BWF per channel + mix, replay buffer, marker dari remote |
| P2-9 | Undo/redo, A/B compare, surface lock, safe mode saat live |
| P2-10 | Protokol: OSC (UDP+TCP), DSDCP v2 (scene, plugin param, sumber, loudness, recording), WebSocket TLS |

### P3 — Khusus VTuber dan VSinger

| ID | Fitur |
|---|---|
| P3-1 | **Rantai vokal built-in**: noise suppression AI (DeepFilterNet, MIT/Apache-2.0, atau RNNoise; latensi dilaporkan ke PDC), gate, de-plosive, de-esser, EQ 6 band + dynamic EQ, compressor dengan sidechain dan lookahead, limiter vokal |
| P3-2 | **Efek nyanyi**: reverb (plate/hall), delay tempo-sync, pitch correction (kunci dan skala, kecepatan), harmonizer 1-2 suara, doubler |
| P3-3 | **Voice changer** untuk karakter: formant shift, pitch shift, robot/radio, dengan latensi < 20 ms |
| P3-4 | **Backing track / karaoke player**: putar file, ganti kunci (pitch shift) dan tempo, vocal remover opsional, click track hanya ke monitor |
| P3-5 | **Sound pad / sampler** 16 slot, bisa dipicu dari remote, OSC, MIDI, Stream Deck |
| P3-6 | **Delay per channel** 0-500 ms untuk sinkronisasi audio dengan avatar/video |
| P3-7 | **OBS**: klien obs-websocket 5 (scene OBS berganti → preset mixer, status live/recording, marker) |
| P3-8 | **VTube Studio**: level vokal → parameter mulut/ekspresi lewat Public API; hotkey VTS ↔ preset mixer |
| P3-9 | **Stream-safe music**: bus musik berlisensi vs tidak berlisensi, otomatis dimute di bus VOD/rekaman |
| P3-10 | **Preset Switcher** (permintaan awal): Singing, Chat, Narrator, Radio + slot pengguna, tombol besar di top bar, trigger via jaringan/OSC/MIDI/Stream Deck/OBS |
| P3-11 | Plugin Stream Deck dan modul Bitfocus Companion resmi |
| P3-12 | Penerjemahan kontrol MIDI (MIDI learn, Mackie Control/HUI untuk controller fader) |

### P4 — "Overkill" level fasilitas broadcast

| ID | Fitur | Catatan |
|---|---|---|
| P4-1 | AES67 / SMPTE ST 2110-30 send/receive (PTPv2) | dual-PC tanpa kabel audio; kompleks (PTP di Windows) |
| P4-2 | VBAN dan NDI audio | interop dengan Voicemeeter dan ekosistem NDI |
| P4-3 | AMWA NMOS IS-04/IS-05/IS-12 + MS-05 | mixer muncul di sistem kontrol fasilitas |
| P4-4 | Ember+ provider | kontrol dari Lawo VSM dan sistem broadcast lain |
| P4-5 | AES70 device | alternatif atau pelengkap IS-12 |
| P4-6 | Bus multichannel (5.1/7.1.4) + loudness BS.1770-5 multichannel | untuk konser VR / spatial |
| P4-7 | Automix (gain-sharing, gaya Dugan) untuk podcast multi-tamu | |
| P4-8 | Virtual audio device sendiri (driver kernel) | **disetujui Rachel 2026-12-12**; dijadwalkan sebagai M9, spesifikasi di `docs/SPEC_VIRTUAL_DEVICE.md` |
| P4-9 | Redundansi: hot-standby engine kedua, failover output | |

---

## 5. Preset Switcher (permintaan awal) dalam rencana ini

Spesifikasi Rachel yang akan dijamin:

1. **Recall**: semua parameter di parameter store (P1-2) yang tidak ditandai recall-safe ikut berubah,
   termasuk fader, gain, pan, switch, routing, send, parameter plugin built-in, limiter, ducking.
2. **< 10 ms**: diukur dari paket jaringan diterima sampai sampel audio pertama di output berubah,
   p99 di 48 kHz / 256 sampel (P1-3, P1-4, P1-7). Plugin pihak ketiga: crossfade dua instans,
   ditandai "best effort" jika state-nya tidak bisa diubah secepat itu.
3. **Trigger jaringan**: DSDCP v2 (`scene.recall`), OSC `/dsd/scene/recall <n>` dan
   `/dsd/scene/recall/name <s>`, OBS scene → preset, Companion/Stream Deck. Setiap perintah punya
   nomor urut agar trigger ganda tidak diterapkan dua kali.
4. **UI**: strip channel tetap sama persis; preset bar baru di top bar.

Kompatibilitas: scene v1.2 (`scenes.json`, `.dsd`) tetap terbaca dan dimigrasi otomatis.

---

## 6. Rework UI/UX (di luar channel strip)

Prinsip anti "AI slop" yang bisa dicek: tidak ada gradien dekoratif, tidak ada emoji, tidak ada
glow/bayangan tanpa fungsi, warna hanya dari token, satu typeface + satu mono untuk angka, grid 4 px,
setiap warna punya makna status (sudah ada di `DSD_UI_DESIGN_SYSTEM.md`), kontras teks ≥ 4.5:1.

| Area | Rework |
|---|---|
| Top bar | Preset bar (tombol besar + nama + indikator recall), status engine (sample rate, buffer, latensi end-to-end, DSP load, xrun), status LIVE/REC/OBS, loudness bus stream ringkas |
| Output bay / master | Meter dengan mode standar, LRA, limiter GR, monitor section (PFL/AFL/dim/talkback) |
| Dialog Tools | Disatukan jadi panel samping dengan tab (Scenes/Presets, Loudness, Ducking, Delay, Recording) alih-alih banyak dialog modal |
| Routing Matrix | Tampilan bus bertipe, mix-minus otomatis, filter, pencarian |
| Plugin rack | Editor built-in yang konsisten, A/B, preset per plugin |
| Remote dialog | QR pairing, daftar klien, TLS, log percobaan gagal |
| Web client | Preset grid, fader semua bus, meter loudness, mode "Stream Deck" |
| Umum | Command palette, shortcut keyboard, surface lock, undo/redo, tema satu (gelap) dengan token |

Setiap perubahan UI wajib punya snapshot sebelum/sesudah lewat `--snapshot=<folder>` yang sudah ada.

---

## 7. Roadmap (usulan)

| Milestone | Isi | Gate |
|---|---|---|
| M0 | Housekeeping: rapikan repo, CI script, baseline test hijau, dokumen v2 | semua test lama hijau |
| M1 | P0-1 s/d P0-10 | test baru untuk setiap bug, ASan bersih |
| M2 | P1-1, P1-2 (graph + parameter store), migrasi session | semua test lama + golden render identik |
| M3 | P1-3, P1-4, P1-7 Preset Switcher + DSDCP v2 + OSC | p99 recall < 10 ms terukur |
| M4 | P1-5, P1-6 backend ASIO/exclusive + latency accounting | round-trip terukur dengan loopback |
| M5 | Rework UI/UX + web client | snapshot review Rachel |
| M6 | P2 broadcast | test per fitur |
| M7 | P3 VTuber/VSinger | test per fitur + uji dengar |
| M8 | P4 (dipilih Rachel) | per fitur |

---

## 8. Dokumen yang akan dibuat (gaya DSD Umbra, tanpa PDF showcase)

| File | Isi |
|---|---|
| `AGENTS.md` | aturan agent (satu task per commit, gate hijau, tanpa fake implementation, tanpa emoji) |
| `docs/README.md` | peta dokumen: satu pemilik per topik, urutan prioritas |
| `docs/ARCHITECTURE.md` | engine v2: thread, antrean, graph, parameter store, aturan real-time, anggaran latensi |
| `docs/SPEC_PRESET_SWITCHER.md` | preset/snapshot, recall-safe, scope, anggaran < 10 ms, preset bawaan |
| `docs/SPEC_CONTROL_PROTOCOLS.md` | DSDCP v2, OSC, keamanan, nomor urut; P4: IS-12/Ember+/AES70 |
| `docs/SPEC_BROADCAST_FEATURES.md` | loudness, meter, mix-minus, monitor, talkback, delay, recording |
| `docs/SPEC_CREATOR_FEATURES.md` | rantai vokal, efek nyanyi, voice changer, OBS, VTube Studio, pad, karaoke |
| `docs/SPEC_UI_REWORK.md` | layar yang dirombak, kriteria anti-slop, snapshot wajib |
| `docs/adr/0001-...` dst. | keputusan: graph engine, snapshot atomik, backend audio, protokol, noise suppression |
| `docs/REFERENCES.md` + `docs/reference/MANIFEST.toml` | daftar standar dan sumber dengan link; PDF tidak di-commit |
| `docs/COMPATIBILITY.md` | isi bagian 2 dokumen ini, lengkap dengan file:baris |
| `docs/STATUS.md`, `TASKS.md` | progres dan task dengan pemeriksaan Accept |
| `docs/AGENT_BRIEF_ANTIGRAVITY.md` | cara kerja AG + pesan siap-tempel |

Lima dokumen lama (`DSD_*.md`) dipertahankan; yang tumpang-tindih ditandai "digantikan oleh" dan
ditautkan dari peta dokumen.

---

## 9. Keputusan yang perlu Rachel ambil

1. **Seberapa jauh P4?** Usul saya: M0-M7 wajib; dari P4 ambil P4-2 (VBAN/NDI) dan P4-7 (automix)
   dulu, AES67/NMOS/Ember+ ditunda sampai ada kebutuhan dual-PC atau fasilitas.
2. **Lisensi**: README menyatakan MIT. DSD Umbra memakai lisensi source-available No-AI. Apakah v2
   tetap MIT? Ini memengaruhi pilihan library (ASIO SDK, DeepFilterNet aman di MIT).
3. **Plugin pihak ketiga di preset**: crossfade dua instans (memori 2x) atau "best effort" saja.
4. **Jumlah channel/bus v2**: usul default 32 channel, 8 aux, 4 group, 8 output, dapat diatur.
5. **Bahasa dokumen**: Inggris seperti Umbra (usul saya), ringkasan Indonesia di brief AG.

---

## 10. Sumber

- ITU-R BS.1770-5 (2023-11): https://www.itu.int/rec/R-REC-BS.1770-5-202311-I
- EBU R128 v5.0: https://tech-qual.ebu.ch/files/live/sites/tech/files/shared/r/r128v5_0.pdf
- EBU Tech 3341: https://tech.ebu.ch/docs/tech/tech3341.pdf
- EBU Tech 3342 (2023): https://tech.ebu.ch/docs/tech/tech3342.pdf
- EBU Tech 3343: https://tech.ebu.ch/docs/tech/tech3343.pdf
- AES TD1008 (ringkasan): https://productionadvice.co.uk/td1008/ dan https://docs.telosalliance.com/docs/understanding-loudness-for-streaming-audio
- AES70 di broadcast: https://www.tvbeurope.com/audio/taking-control-aes70-set-for-further-broadcast-success
- Ember+ dan NMOS: https://www.radioworld.com/tech-and-gear/tech-tips/using-nmos-and-ember-to-control-ip-codecs
- AMWA IS-12: https://specs.amwa.tv/is-12/ dan MS-05-01: https://specs.amwa.tv/ms-05-01/
- Konsol broadcast (mix-minus, IFB, snapshot): https://www.thebroadcastbridge.com/content/entry/18724/broadcast-audio-system-design-part-2-the-mixing-console , https://www.sportsvideo.org/2016/07/07/tech-focus-audio-consoles-part-2-products-round-up/
- Fairlight Snap ISO: https://documents.blackmagicdesign.com/nz/UserManuals/FairlightLiveAudioPanel_GettingStarted.pdf
- IAudioClient3: https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient3-initializesharedaudiostream
- obs-websocket 5 protocol: https://github.com/obsproject/obs-websocket/blob/release/5.0.0/docs/generated/protocol.md
- VTube Studio API: https://github.com/DenchiSoft/VTubeStudio
- Bitfocus Companion X32 / generic OSC: https://github.com/bitfocus/companion-module-behringer-x32
- DeepFilterNet: https://arxiv.org/pdf/2305.08227
- Elgato Wave / GoXLR (pasar): https://www.elgato.com/explorer/products/wave/goxlr-vs-wave-xlr-pro-what-you-need-to-know/
