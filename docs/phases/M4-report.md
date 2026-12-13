# Milestone M4 Report - Audio backends and latency (ADR-0004)

| Field | Value |
|---|---|
| Milestone | M4 Audio backends and latency (ARCH 8, 9.2, 9.3; ADR-0004; COMPAT B11) |
| Branch | `v2/M4` (from `v2/M3` at `a6f43f7`) |
| Date | 2026-12-13 |
| Status | Completed `M4-01`, `M4-03`, `M4-04`; `M4-02` blocked on owner decision `D-2` (Steinberg ASIO SDK) |

## 1. Tasks and Commits

| Item | Commit | Summary |
|---|---|---|
| M4-01 WASAPI Exclusive & `IAudioClient3` secondary bridges | `85851c8` | Added `WasapiBackendMode` (`Shared`, `LowLatency` `IAudioClient3`, `Exclusive`) across `AudioDeviceManager` and `MultiDeviceManager` secondary bridges, preserved `AdaptiveResamplingFifo` drift tracking, added `dsd.source.assign` optional mode/buffer parameters, and verified through live VB-Audio Virtual Cable. |
| M4-02 ASIO SDK block (`D-2`) | `58751dc` | Verified Steinberg ASIO SDK absent on host (`JUCE_ASIO=0`). Recorded Option A/B question and recommendation under `D-2` and Open Questions in [STATUS.md](../STATUS.md) without stubbing ASIO. |
| M4-03 Per-path latency accounting (`B11`) | `d6d55b5` | Implemented `PathLatencyBreakdown` and `ConsoleLatencySummary` covering all 8 `ARCH 9.2` terms (`deviceInput`, `captureFifo`, `block`, `plugin`, `pdc`, `limiterLookAhead`, `outputFifo`, `deviceOutput`), fixed `AudioEngine::getEstimatedOutputLatencyMs()` (`B11`), unified DSDCP v2 `system.info` and `"system"` telemetry (`SPEC_CONTROL_PROTOCOLS 4.6`), and updated `TopBar` tooltip/badge plus `PerformanceMonitorDialog`. |
| M4-04 Round-trip measurement tool | `09bbd12` | Implemented `LoopbackLatencyMeasurer` (LFSR-7 127-sample PRBS cross-correlation) + `--measure-loopback` CLI flag across WASAPI `Shared`, `LowLatency`, `Exclusive`, and ASIO (`D-2` status) at `64`, `128`, `256` samples. |
| M4 snapshots & baseline update | `2c5b49d` | Archived `docs/phases/snapshots/M4/{before,after}/` across `1.0x`/`1.5x`/`2.0x` and updated `performance_monitor.png` baselines (`channel_strip.png` SHA-256 unchanged across all scales per `R-07`). |

## 2. Full Verification Gate Output (`.\tools\ci.ps1`)

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | DSP, v1.2 compat, M0..M3 suites, `M4-01` live virtual cable, `M4-03` offline/8-term/live accounting, `M4-04` multi-backend loopback matrix | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U, M1..M3 suites, `M4-03` DSDCP v2 `system.info` + `"system"` 1 Hz telemetry | PASS (`0` failures) |
| `UITests.exe` | M0..M3 UI suites | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` | PASS (exit `0`) |
| Snapshot gallery (`R-08`) | 54 PNGs across `scale_1.0`, `scale_1.5`, `scale_2.0` vs `Tests/ui-baselines/v1.2/` | PASS (`54/54` match; `channel_strip.png` SHA-256 identical) |
| No-emoji grep gate (`R-10`) | 186 files scanned | PASS (`0` hits) |

## 3. Measured Numbers Against ARCHITECTURE Section 9

Measured on this Windows host (48000 Hz) during the final `.\tools\ci.ps1` run:

### M4-01 Live Secondary Virtual Cable (`VB-Audio Virtual Cable`, 128-smp engine block)

| Bridge Mode | Output Bridge | Input Bridge | Measured Drift (out / in ppm) | Steady Underruns |
|---|---|---|---|---:|
| WASAPI Low Latency (`IAudioClient3`) | `CABLE Input` (`buf=128`, `lat=128`) | `CABLE Output` (`buf=480`, `lat=480`) | `-13.94 / -171.15 ppm` | `0` |
| WASAPI Exclusive | `CABLE Input` (`buf=128`, `lat=256`) | `CABLE Output` (`buf=144`, `lat=288`) | `+24.55 / -33.39 ppm` | `0` |

### M4-03 Latency Accounting vs Loopback Measurement (`ARCH 9.2`)

| Path Case | Reported | Measured | Difference (`<= 1 block = 128 smp` target) |
|---|---:|---:|---:|
| Offline DSP + PDC (`+72`) + Limiter (`+77`) | `305 smp` (`6.35 ms`) | `177 smp` (`3.69 ms`) | `128 smp` (`1.00 block`) |
| Synthetic 8-term (`devIn 128 + capFifo 224 + blk 128 + plug 48 + pdc 72 + lim 77 + outFifo 224 + devOut 128`) | `1029 smp` (`21.44 ms`) | `901 smp` (`+simDev`) | `128 smp` (`1.00 block`) |

### M4-04 Loopback Round-Trip Matrix (`Line 1 (Virtual Audio Cable)`, 48 kHz)

| Backend | Transport | Req Block | Actual Out/In | Reported Engine | Measured Round-Trip | Conf | Notes |
|---|---|---:|---:|---:|---:|---:|---|
| WASAPI Shared | duplex | 64 | 64/64 | `192 smp` (`4.00 ms`) | `2240.0 smp` (`46.67 ms`) | 1.00 | Shared mixer + VAC WDM ring |
| WASAPI Shared | duplex | 128 | 128/128 | `384 smp` (`8.00 ms`) | `2357.0 smp` (`49.10 ms`) | 1.00 | Shared mixer + VAC WDM ring |
| WASAPI Shared | duplex | 256 | 256/256 | `768 smp` (`16.00 ms`) | `2592.0 smp` (`54.00 ms`) | 1.00 | Shared mixer + VAC WDM ring |
| WASAPI Low Latency (`IAudioClient3`) | duplex | 64 | 64/64 | `192 smp` (`4.00 ms`) | `1024.0 smp` (`21.33 ms`) | 0.71 | Shared `IAudioClient3` + VAC WDM ring |
| WASAPI Low Latency (`IAudioClient3`) | duplex | 128 | 128/128 | `384 smp` (`8.00 ms`) | `1216.0 smp` (`25.33 ms`) | 0.71 | Shared `IAudioClient3` + VAC WDM ring |
| WASAPI Low Latency (`IAudioClient3`) | duplex | 256 | 256/256 | `768 smp` (`16.00 ms`) | `1600.0 smp` (`33.33 ms`) | 1.00 | Shared `IAudioClient3` + VAC WDM ring |
| WASAPI Exclusive | duplex | 64 | 64/64 | `320 smp` (`6.67 ms`) | `512.0 smp` (`10.67 ms`) | 0.70 | Software VAC WDM ring adds ~4-6 ms vs `ARCH 9.3` `< 6 ms` hardware target |
| WASAPI Exclusive | duplex | 128 | 128/128 | `640 smp` (`13.33 ms`) | `458.0 smp` (`9.54 ms`) | 1.00 | CLI run measured `384.0 smp` (`8.00 ms`, conf `1.00`) |
| WASAPI Exclusive | duplex | 256 | 256/256 | `1280 smp` (`26.67 ms`) | `660.0 smp` (`13.75 ms`) | 0.92 | Physical loopback hardware needed for sub-6 ms test |
| ASIO | `blocked (D-2)` | 64 / 128 / 256 | - | - | - | - | Steinberg ASIO SDK not linked (`JUCE_ASIO=0`) |

## 4. Open Items

- **`M4-02` (`D-2`)**: Waiting on owner decision (`Option A`: sign Steinberg ASIO SDK licence and supply SDK path/interface for `JUCE_ASIO=1` live test; `Option B`: keep ASIO deferred under `ADR-0004`).
- **Physical `< 6 ms` hardware loopback**: Software virtual cable (`Line 1` / `VB-Audio`) introduces a third-party kernel ring buffer (`4-6 ms` on `Line 1`, `~60-90 ms` on `VB-Audio`) unobservable to WASAPI `GetStreamLatency()`, yielding `10.67 ms` (CI run) / `8.00 ms` (CLI run) vs `< 6 ms` `ARCH 9.3` hardware target; physical audio interface loopback + ASIO `D-2` will verify `< 6 ms` directly once provided.
