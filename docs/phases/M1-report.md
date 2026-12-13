# Milestone M1 Report - Defect fixes

| Field | Value |
|---|---|
| Milestone | M1 Defect fixes |
| Branch | `v2/M1` (from `v2/M0` at `3c0c8db`) |
| Date | 2026-12-13 |
| Status | Complete; full CI gate and ASan builds pass |

## 1. Completed Tasks

All eleven tasks `M1-01` through `M1-11` in [TASKS.md](../../TASKS.md) are complete and checked off after passing their Accept checks and full `.\tools\ci.ps1` verification:

| Task | Commit | Summary |
|---|---|---|
| M1-01 Sink RCU and EpochReclaimer | `b0d84ab` | Replaced `OutputBus` sink mutex/lock path with lock-free atomic snapshot publishing and `EpochReclaimer` deferred reclamation; stress-tested across `1200` concurrent sink swaps (`201` `writeBlock` calls, `0` invalid accesses, `0` leaks). |
| M1-02 Muted output buffer safety | `46b3273` | Separated `OutputBus::muteRamp` (`3 ms`) and kept muted outputs writing zeros to their capture/playback FIFOs so sink FIFOs never starve; verified over `10 s` mute (`0` underruns, `maxFillErr = 0 frames`). |
| M1-03 Click-free switches | `e5d6939` | Added `Source/DSP/LinearSwitchRamp.h` (`3 ms` / `144` samples at `48 kHz`) across PAD, polarity, forceMono, HPF wet/dry, channel mute, and ON/OFF; added `RT-3` click metric to [ARCHITECTURE.md](../ARCHITECTURE.md) (`< 1.5x` steady-state max diff on 1 kHz `-6 dBFS` sine); verified across `7` switch paths x `20` random phases (`worst ratio = 1.01011x < 1.5x`). |
| M1-04 Linear gain ramps | `967af32` | Replaced 15 ms exponential smoother in `GainProcessor` with sample-accurate `5 ms` linear ramps (`240` samples at `48 kHz`, optional override including `0 ms` snap); verified exact arrival across `64`, `128`, `256`, and `512` sample blocks. |
| M1-05 Taper table and -inf tail | `6b04656` | Extracted the 10 printed fader scale marks (`+12` to `-60 dB`) into `Source/DSP/FaderTaper.h` with continuous piecewise dB interpolation and amplitude taper down to `0.0f` (`-inf`) at the bottom stop; matched `FaderComponent` pixels within `< 0.01 px` with `0` layout changes (`R-07`). |
| M1-06 RCU source swap | `98092dd` | Replaced `AudioChannel::sourceMutex` + `try_lock` with lock-free RCU atomic `activeSource`, `EpochReclaimer` reader guard, off-RT `prepare()`, and `3 ms` swap boundary crossfade; stress-tested across `1100` concurrent swaps (`0` silent blocks, `0` audio-thread prepares, `0` leaks). |
| M1-07 Remote auth hardening | `77668b1` | Generated non-weak 6-digit random PINs on launch (deterministic `"482915"` in `--snapshot`), added constant-time PIN compare, rejected empty/weak PINs, added exponential per-address lockout (`1..900 s` after 5 failures, `ErrorCode::LockedOut = 4290`), bounded failed-attempt audit log in `ControlServerDialog`, and bound LAN listener to specific private IPv4 interface instead of `0.0.0.0`. Updated `control_server.png` and `dialog_clamped_maximized.png` baselines (`docs/phases/snapshots/M1-07/`). |
| M1-08 Meter integration | `80d327c` | Implemented double-precision time-based IEC `60268-18` sample peak ballistics (instant attack, `20 dB / 1.7 s` log decay, `2.0 s` peak hold, `300 ms` RMS time constant, `250 ms` clip warmup); verified identical readings within `+/- 0.05 dB` across `64`, `128`, `256`, and `512` sample blocks for sine tone (`peak=-12.0047`, `rms=-15.0164`, `hold=-12 dBFS`) and pink noise (`peak=-13.0529`, `rms=-22.8505`, `hold=-12.1408 dBFS`). |
| M1-09 App capture rebind | `0b56506` | Normalized executable names, persisted `pendingAppCaptureExe` across session load when target app is absent, and throttled background Toolhelp32 polling (`500 ms`) to automatically rebind when the process launches or restarts; verified with `dsd_dummy_capture_app` (`Tests/TestDummyProcess.cpp`). |
| M1-10 Remove dead buses | `185fd7a` | Deleted unused `MasterBus`, `BusManager`, `AudioBus`, and `MasterStrip` while keeping per-output true-peak limiter and BS.1770 loudness meter intact; verified bit-identical render against the captured pre-removal v1.2 session reference (`maxDiff = 0 < 1e-6`, `M=-14.3576 LUFS`). |
| M1-11 Gain range and clip visibility | `811378f` | Narrowed `MIN_GAIN_DB..MAX_GAIN_DB` to `[-20, +20]` dB matching the knob scale (H3), clamped out-of-range v1.2 session/scene `gainDb` on migration with log warnings, reduced `DSDKnob` drag sensitivity (`0.0035` / `0.001` Shift), and surfaced Stage A..D clip state on the channel strip `topMeter` rightmost red clip LED and OLED `IN dBFS` readout while preserving frozen idle pixels (`R-07`). Captured before/after snapshots in `docs/phases/snapshots/M1-11/`. |

## 2. Verification Gate Summary

### 2.1 Full Release Gate (`.\tools\ci.ps1`)

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | All v1.2 DSP/routing/capture/session tests + M1-01..M1-11 tests | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U + M1-07 auth/lockout/bind isolation + M1-11 `[-20, +20]` gain validation | PASS (`0` failures) |
| `UITests.exe` | M0-03..M0-08 + M1-05 printed scale align + M1-11 gain drag sensitivity & stage B/C/D clip LED pixels | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up and restored) | PASS (exit `0`) |
| Snapshot gallery | `54 PNGs` across `scale_1.0`, `scale_1.5`, `scale_2.0` against `Tests/ui-baselines/v1.2/` | PASS (`54/54` match) |
| No-emoji grep gate | `153` source, test, tool, and doc files scanned | PASS (`0` violations) |
| Rust UI & G-UI-1 gates | Active starting M5-01 | SKIP (expected) |

### 2.2 AddressSanitizer Build (`build\asan`)

Built and executed with MSVC `/fsanitize=address` (`build\asan`):

| Binary | Result |
|---|---|
| `build\asan\AudioEngineTests.exe` | PASS (exit `0`, zero ASan findings) |
| `build\asan\ControlProtocolTests.exe` | PASS (exit `0`, zero ASan findings) |
| `build\asan\UITests.exe` | PASS (exit `0`, zero ASan findings) |

## 3. Measured Numbers Against ARCHITECTURE Section 9

| Metric | Target | M1 Measured Value | Notes |
|---|---|---|---|
| Switch click ratio (PAD, PH, MONO, HPF, ON/OFF, Mute) | `< 1.5x` steady-state max diff on 1 kHz `-6 dBFS` sine (`RT-3`) | `1.01011x` worst across all 7 switch paths x 20 random phases (`ON` and `OFF`) | 3 ms linear crossfade (`144` samples at `48 kHz`) |
| Gain ramp settling error | Exact target at sample `N` (`240` samples = `5 ms` @ `48 kHz`) | Exact `0` error at `N = 240` across `64 / 128 / 256 / 512` sample blocks | Linear sample-accurate `GainProcessor` |
| Meter block-size invariance | `+/- 0.05 dB` across `64 / 128 / 256 / 512` samples | Within `+/- 0.05 dB` (`peak=-12.0047 dBFS` tone; `-13.0529 dBFS` pink noise) | Time-based IEC `60268-18` constants |
| RCU sink/source swap dropouts & leaks | `0` silent blocks, `0` leaks (`RT-1`) | `1200` sink swaps & `1100` source swaps -> `0` silent blocks, `0` leaks | `EpochReclaimer` deferred reclamation |
| Dead bus removal regression | `< 1e-6` sample diff vs pre-removal v1.2 render | `maxDiff = 0.0` (`< 1e-6`), `M = -14.3576 LUFS` | Golden reference `Tests/fixtures/v1_2_session_ref.f32` |
| Preset recall latency / 32-ch DSP load / UI fps | `< 10 ms` / `< 35 %` / `60 fps` | Scheduled for M2, M3, and M5 | Current telemetry harness: `1.7184 ms` DSP (`17.184%` under ASan) |

## 4. Snapshot Evidence

- [M1-07 snapshots](snapshots/M1-07/): `before_control_server.png`, `after_control_server.png`, `before_dialog_clamped_maximized.png`, and `after_dialog_clamped_maximized.png` across `scale_1.0`, `scale_1.5`, and `scale_2.0`, showing the hardened auth PIN UI, interface binding selector, and failed-attempt audit log; `Tests/ui-baselines/v1.2/` updated accordingly.
- [M1-11 snapshots](snapshots/M1-11/): `before_channel_strip.png`, `after_channel_strip.png`, `before_main_view_1280x720.png`, and `after_main_view_1280x720.png` across `scale_1.0`, `scale_1.5`, and `scale_2.0`, confirming the channel strip layout remains unchanged at idle (`R-07`) while `M1-11` fixes trim bounds (`-20..+20` dB), drag sensitivity, and Stage A..D clip visibility in code and pixel tests.

## 5. Open Items

- `M0-03` baseline approval in `TASKS.md` awaits PR review from M0 (`v2/M0`).
- `M1-11` visual change approval (`H3`/`H4`): strip geometry unchanged at rest; continuing autonomously into `M2 Engine graph and parameter store` per owner instructions (`D-2` ASIO SDK and `D-6` VM/WDK/signing remain deferred to M4-02 and M9).
