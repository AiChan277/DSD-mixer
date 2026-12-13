# Milestone M2 Report - Engine graph and parameter store

| Field | Value |
|---|---|
| Milestone | M2 Engine graph and parameter store (ADR-0002, ADR-0003) |
| Branch | `v2/M2` (from `v2/M1` at `da24523`) |
| Date | 2026-12-13 |
| Status | Complete; full CI gate and ASan builds pass |

## 1. Completed Tasks

All eight tasks `M2-01` through `M2-08` in [TASKS.md](../../TASKS.md) are complete and checked off after passing their Accept checks and full `.\tools\ci.ps1` verification:

| Task | Commit | Summary |
|---|---|---|
| M2-01 Graph core | `a2263b8` | Added `Source/Graph/{GraphTypes.h, ExecutionPlan.h, GraphCompiler.h, GraphCompiler.cpp}`, split `AudioChannel::processBlock` into `acquireSourceStage` + `processChannelStage`, added parallel ASAP worker stage scheduling, RCU plan swaps with `EpochReclaimer`, and path PDC compilation. Verified `v1_2_session.dsd` renders identically (`maxDiff = 0 < 1e-6`) and passed `1100` concurrent RCU graph swaps (`0` dropouts, `0` leaks). |
| M2-02 Parameter store | `f52015d` | Added `Source/Params/{ParamTypes.h, ParamId.cpp, ParamStore.h, ParamStore.cpp, EngineParamRegistry.h, EngineParamRegistry.cpp}` with canonical CTRL 3 ID parser (`ch`, `grp`, `aux`, `vca`, `master`, `mtx`, `out`, `mon`, `sys`), preallocated flat `std::array<AtomicSlot, 8192>`, write source tags, sequences, dirty bitset listeners, PFL/DM exclusive linking, built-in Gate/EQ/Comp bindings, on-demand plugin parameter slots, and UI / CommandDispatcher routing. |
| M2-03 Aux sends with pan | `e1db4cb` | Specified 0 dB-center cosine stereo balance pan law in [SPEC_BROADCAST_FEATURES.md](../SPEC_BROADCAST_FEATURES.md) section 2 and implemented stereo per-block ramped sends in `RoutingEngine`; verified `route.pan` over DSDCP drives live audio L/R with zipper-free sweeps. |
| M2-04 Group, VCA, Aux, Master, Matrix, Monitor nodes | `53ed206` | Added `Source/Graph/MixerBusBank.{h,cpp}` and wired `AudioEngine::initializeV2Defaults()` (`32 ch`, `4 grp`, `8 aux`, `4 VCA`, `1 master`, `8 matrix`, `1 monitor`, `8 out`). Verified per-node DSP, dB VCA scaling without mutating nominal member faders, VCA mute, PRE/POST Aux sends, Master limiter, independent Matrix mixes, Monitor source/dim/mono/phase/mute/additive PFL, and 2-hop graph PDC (`Ch0(50)->Grp0(100)->Master` vs `Ch1(20)->Master` => `pdc[1]=130`). |
| M2-05 Variable HPF | `782f541` | Updated [SPEC_BROADCAST_FEATURES.md](../SPEC_BROADCAST_FEATURES.md) 4.1 (`20..400 Hz`, slopes `6, 12, 18, 24 dB/oct` Butterworth), upgraded `BiquadFilter` for 1st-4th order cascaded sections, registered `ch.<n>.hpf.{on,freq,slope}`, and persisted in `SessionManager`. Verified all `4 slopes x 5 frequencies (20..400 Hz)` within `max error = 0.00593126 dB < 0.1 dB`. |
| M2-06 Session schema 2 and migration | `fef5213` | Added `Source/Session/SessionMigrator.{h,cpp}`, upgraded `SessionManager` to write `"schema": 2` with full v2 extended buses + crosspoint sends (`graphMode: v2` / `v1_compat`), and migrated v1.2 `.dsd`, `scenes.json` (preserving `scenes.v1.json` backup), and `.dsdroute` fixtures (`Tests/fixtures/v1_2_scenes.json`, `Tests/fixtures/v1_2_routing.dsdroute`). |
| M2-07 Per-channel delay | `ce27b1e` | Generalized `CompensationDelay` for dynamic power-of-two capacity (`0..500 ms` across `48..192 kHz`), documented `ch.<n>.delay` post-PFL placement in [SPEC_CREATOR_FEATURES.md](../SPEC_CREATOR_FEATURES.md) section 7, wired `AudioChannel::setDelayMs/setDelaySamples` + `ParamStore` + schema 2, and verified sample-exact `0, 1, 480, 24000` sample offsets with click-free live transitions (`worst ratio = 1.00001x < 1.5x`). |
| M2-08 Autosave and crash restore | `61981b5` | Added `Source/Session/AutosaveManager.{h,cpp}` with atomic temp+rename writes, `active.sentinel`, `recovery_pending.dsd` staging, 30 s periodic autosave, and startup recovery prompt (`Restore` / `Discard`) in `DSDApplication`; verified end-to-end with real `DSD Mixer.exe` `TerminateProcess` kill and relaunch restore. |

Additionally, during the M2 Verification Gate ASan subprocess check, AddressSanitizer detected a pre-existing teardown order heap-use-after-free in `DSDApplication::shutdown()` (`mainWindow` / `~MainView` accessed `ControlServer::getStateObserver()` after `controlServer.reset()`). Teardown order was corrected to destroy `systemTray` and `mainWindow` before `controlServer`, `MultiDeviceManager`, `deviceManager`, and `audioEngine`.

## 2. Verification Gate Summary

### 2.1 Full Release Gate (`.\tools\ci.ps1`)

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | All v1.2, M0, M1, and M2-01..M2-08 unit/integration tests + 32-ch V2 benchmark | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U + M1-07 auth + M2-02 `ParamStore` mappings + M2-03 `route.pan` | PASS (`0` failures) |
| `UITests.exe` | M0-03..M0-08 + M1-05 + M1-11 + M2-02 `MainView` writes through `ParamStore` | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up and restored) | PASS (exit `0`) |
| Snapshot gallery | `54 PNGs` across `scale_1.0`, `scale_1.5`, `scale_2.0` against `Tests/ui-baselines/v1.2/` | PASS (`54/54` match) |
| No-emoji grep gate | `171` source, test, tool, fixture, and doc files scanned | PASS (`0` violations) |
| Rust UI & G-UI-1 gates | Active starting M5-01 | SKIP (expected) |

### 2.2 AddressSanitizer Build (`build\asan`)

Built and executed with MSVC `/fsanitize=address` (`build\asan`):

| Binary | Result |
|---|---|
| `build\asan\AudioEngineTests.exe` (incl. ASan subprocess `DSD Mixer.exe` kill/restore) | PASS (exit `0`, zero ASan findings; 32-ch instrumented benchmark `25.0363%`) |
| `build\asan\ControlProtocolTests.exe` | PASS (exit `0`, zero ASan findings) |
| `build\asan\UITests.exe` | PASS (exit `0`, zero ASan findings) |

## 3. Measured Numbers Against ARCHITECTURE Section 9

| Metric | Target | M2 Measured Value (Release) | Notes |
|---|---|---|---|
| DSP load, 32 ch, 128 samples (`ARCH 9.3`) | `< 35 %` (`<= 0.933 ms` mean of `2.667 ms` deadline) | `5.31 %` (`mean = 0.1417 ms`, `p50 = 0.1384 ms`, `p99 = 0.3394 ms`) | Full v2 graph (`32 ch`, 4 vocal chains Gate+EQ+Comp, 4 HPFs, 8 aux sends, 4 grp, 4 VCA, Master limiter+loudness, 8 mtx, monitor, 8 out) over `1000` blocks @ `48 kHz` |
| Variable HPF response accuracy (`BCAST 4.1`) | Within `0.1 dB` of Butterworth at 4 slopes x 5 freqs | `max error = 0.00593 dB` (`< 0.1 dB`) | `6, 12, 18, 24 dB/oct` across `20, 40, 80, 200, 400 Hz` |
| Delay sample accuracy & transition click (`CREATOR 7`, `RT-3`) | Exact sample `0, 1, 480, 24000`; `< 1.5x` steady step | Exact sample match; `worst ratio = 1.00001x` (`< 1.5x`) | 3 ms fade-out/switch/fade-in preserving un-delayed PFL |
| v1.2 fixture render through graph (`M2-01`) | `< 1e-6` sample diff | `maxDiff = 0` | `1100` concurrent RCU graph plan swaps with `0` dropouts |

## 4. Open Items

- `M0-03` baseline approval and `M1-11` visual change approval remain open on their earlier PRs.
- Owner decisions `D-2` (ASIO SDK before `M4-02`) and `D-6` (VM/WDK/EV signing before `M9`) remain deferred until their milestones.
- Proceeding directly into `M3 Preset Switcher and network control` on branch `v2/M3` per owner instructions.
