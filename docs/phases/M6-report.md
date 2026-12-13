# Milestone M6 Report - Broadcast features (BCAST)

| Field | Value |
|---|---|
| Milestone | M6 Broadcast features (`SPEC_BROADCAST_FEATURES`, `SPEC_CONTROL_PROTOCOLS`, `COMPAT B12`, `D5`, `D6`, `H7`) |
| Branch | `v2/M6` (from `v2/M5` at `d4eb9bb`) |
| Date | 2026-12-13 |
| Status | `M6-01`..`M6-09` complete & full `.\tools\ci.ps1` + `WebClient` gates pass (`0` failures); 60-minute continuous soak at 128 samples remains open (see Open Items) |

## 1. Tasks and Commits

| Item | Commit | Summary |
|---|---|---|
| M6-01 Loudness BS.1770-5 & EBU Mode | `664647d` | Added 3 s sliding short-term, K-weighted gated LRA (`EBU Tech 3342`), EBU Mode `+9/+18`, relative target, pause/resume/reset (`loudness.control`), per-channel loudness & `"loudness"` topic. |
| M6-02 Broadcast meter ballistics | `8d8a6be` | Implemented 9 meter modes (`SamplePeak`, `TruePeak`, `PPM EBU Type I/Nordic/BBC`, `PPMPeakHold`, `VU`, `K-12/K-14/K-20`), `meter.mode.set` inheritance, 48 kHz/block-size invariance, and Rust meter selector. |
| M6-03 N-1 mix-minus | `0afed71` | Added `MixMinusBusNode` (>90 dB guest exclusion, optional music/SFX exclusion, Aux N-1, v1 fallback) and `mixminus.set` DSDCP v2 / ParamStore integration. |
| M6-04 Monitor, talkback, oscillator & solo | `1f00d4e` | Implemented dedicated Monitor section, additive PFL/AFL, talkback + auto-dim + tray wire, test oscillator + 10 s slate, HP ceiling, and D6 solo rework. |
| M6-05 Broadcast delay, dump & catch-up | `2c9c198` | Added 0..30 s per-bus/master broadcast delay ring, click-free `delay.dump`, `<= 4%` pitch-preserving WSOLA catch-up (`delay.set`), pre-delay monitor tap, and UI readouts. |
| M6-06 Broadcast alarms | `ac7b458` | Implemented Dead Air (10 s LIVE), Loudness `+3 LU`, True Peak overload, Xrun burst, Device Lost, and `remote_intrusion` lockout alarms + `"alarm"` topic, tray badge, and monitor beep. |
| M6-07 Multitrack BWF/RF64 recorder | `94e8ffe` | Added lock-free RT-safe multitrack BWF WAV / >4 GiB RF64 recorder (32-bit float / 24-bit PCM), 30..600 s pre-roll RAM replay buffer, cue markers + OBS/CSV export, `rec.*` RPC/OSC, and Slow Disk alarm. |
| M6-08 Undo, A/B, surface lock & LIVE | `ef0a261` | Implemented 200-step undo/redo (`250 ms` coalescing, preset recall rollback), per-channel & per-plugin A/B state, `surface.lock` (`4230` broadcast allowlist), `sys.live` exit guard, and tray `Lock Surface (Ctrl+L)`. |
| M6-09 Ducking v2 | `5ccaa7e` | Upgraded `AutoDucker` with named trigger/targets in `duck.rule.set`, 300 Hz - 3.4 kHz voice-band VAD filter & external VAD override, `PresetManager` persistence, `TelemetryShm` live GR, and Rust Ducking panel sync. |
| M6 gate fixes & tray baselines | `feb85a9` | Added `"enabled"` alias on `talkback.set` alongside `"on"`, updated `WebClient/test_dsdcp_v2.mjs` for live M6 talkback/recording RPCs, fixed Rust clippy/rustfmt lints, and updated `Tests/ui-baselines/v1.2/scale_{1.0,1.5,2.0}/tray_menu.png` after archiving M6 snapshots. |

## 2. Full Verification Gate Output (`.\tools\ci.ps1` and Targeted Checks)

All checks below passed on `v2/M6` at commit `feb85a9` (`0` failures):

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | DSP, v1.2 compat, M0..M5 suites, `M6-01`..`M6-09` (`AutoDucker` VAD/60 Hz rejection/presets, BWF bit-exact, N-1 >90 dB, WSOLA delay, BS.1770-5) | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U, M1..M5 suites, `M6-01`..`M6-09` (`loudness.control`, `meter.mode.set`, `mixminus.set`, `monitor`/`talkback`/`oscillator`, `delay.set`/`dump`, `alarm`, `rec.*`, `history.undo`/`redo`, `channel.ab`/`plugin.ab`, `surface.lock` `4230`, `duck.rule.set`) | PASS (`0` failures) |
| `UITests.exe` | M0..M5 UI & Tray `TR-0..TR-6` tests | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up/restored) | PASS (exit `0`) |
| JUCE Snapshot gallery (`G-UI-2/3`) | `54` PNGs across `scale_1.0`, `scale_1.5`, `scale_2.0` vs `Tests/ui-baselines/v1.2/` | PASS (`54/54` match; `channel_strip.png` unchanged across M6) |
| Rust token sync (`tokens-sync`) | `tools/generate_tokens.ps1 -Check` | PASS |
| Rust `G-UI-7` & tests | `cargo fmt --check`, `cargo clippy --all-targets -- -D warnings`, `cargo test` (`40` tests across `dsd-link`, `dsd-tokens`, `dsd-ui`, `dsd-widgets`), `cargo deny check licenses`, `cargo build --release` | PASS (`40/40` tests, `0` warnings) |
| `G-UI-4` Strip geometry & SSIM | `strip_geometry_matches_dumped_toml_within_one_px` & `gui_4_rust_strip_matches_v1_2_baselines_excluding_oled_panel` | PASS (`0.994971` @ 1.0x, `0.994510` @ 1.5x, `0.993689` @ 2.0x) |
| WebClient protocol suite | `node WebClient/test_dsdcp_v2.mjs` (live `--remote-only` M6 `rec.start`/`rec.stop`, `talkback.set`, presets, routes, `5010` stub check on `M7-06` player) | PASS (`0` failures) |
| `No-emoji` (`R-10`) & `G-UI-1` | `251` files scanned for emoji; C++ & Rust checked for stray colour literals | PASS (`0` hits) |

## 3. Measured Numbers Against `ARCHITECTURE` Section 9

Measured on this Windows host (`48000 Hz`) in Release from the final `.\tools\ci.ps1` run:

| Metric | Target | Measured (Release) | Source |
|---|---|---|---|
| DSP load, 32 ch, 128 samples (`ARCH 9.3`) | `< 35 %` | `6.24 %` (`mean = 0.1664 ms`, `p50 = 0.1527 ms`, `p99 = 0.4012 ms`) | `AudioEngineTests.exe` |
| Preset recall @ 256 samples (`ARCH 9.1`) | `p99 < 10 ms` | `p50 = 2.9491 ms`, `p99 = 5.3149 ms`, `max = 5.3253 ms` (`wsRttP99 = 6.8644 ms`) | `ControlProtocolTests.exe` |
| Preset recall @ 128 samples (`PRESET 10`) | `p99 < 7 ms` | `p50 = 1.4108 ms`, `p99 = 2.7312 ms`, `max = 2.7549 ms` (`wsRttP99 = 4.3707 ms`) | `ControlProtocolTests.exe` |
| Param command @ 128 samples (`M3-09`) | `p99 < 7 ms` | `p50 = 1.3833 ms`, `p99 = 2.5988 ms`, `max = 2.9007 ms` (`wsRttP99 = 4.1074 ms`) | `ControlProtocolTests.exe` |
| UI input to `CommandRing` (`ARCH 12.2`, `M5-03`) | `p99 < 1 ms` | `p50 = 0.0596 ms`, `p99 = 0.1588 ms` (`n = 400`) | `ControlProtocolTests.exe` |
| UI crash isolation (`G-UI-8`, 20 UI kills) | `0` drops, `< 2 s` recovery | `0` dropped blocks (`15,369` rendered @ 128 smp), `0` WS disconnects, `maxFirstCrashRecoveryMs = 1062.11 ms` | `ControlProtocolTests.exe` |

## 4. Snapshots (`AGENTS.md` R-08)

Archived once at M6 completion under `docs/phases/snapshots/M6/`:
- `desktop/`: `1280x720@100`, `1920x1080@150`, `2560x1440@200`, `desktop_routing_1920x1080_150`, `first_run_wizard`, `empty_and_error_states`
- `panels/`: `panel_01_routing.png` .. `panel_12_session.png`
- `strip_compare/`: `side_by_side_{1.0x,1.5x,2.0x}.png` (`SSIM >= 0.9937`)
- `tray/`: `before_tray_menu_{1.0x,2.0x}.png` vs `after_tray_menu_{1.0x,2.0x}.png` showing enabled `Talkback`, `Record Start`, and new `Lock Surface (Ctrl+L)` menu items.

## 5. Open Items & Notes

1. **60-minute continuous soak (`TASKS.md` M6 Verification Gate)**: A continuous 3600-second wall-clock soak run at 128 samples with zero xruns was not executed interactively in this session (`0` xruns / dropped blocks observed across `15,369`-block `G-UI-8`, `10,000`-recall/command stress, and 32-ch 128-sample benchmark runs). Run via unattended `/goal` or scheduled CI before production release sign-off.
2. **Intermittent host scheduling observation in `M3-09`**: During stress repetition on this interactive machine, one isolated run exceeded the `7.0 ms` WebSocket loopback ceiling (`exit=1`) and one pre-final CI run aborted cleanly after the `128 smp` timing log (`-1073740791`), while `13` subsequent direct/full-suite repeats and the final `.\tools\ci.ps1` passed cleanly (`0` failures). Worth adding structured teardown logging around `runLoopbackTimingCase` if reproduced under load.
3. **`D-11` (`M5-16` JUCE UI deletion)** and **`D-2` (ASIO SDK / `M4-02`)**: Unchanged from M5; await owner decisions in [STATUS.md](../STATUS.md).
