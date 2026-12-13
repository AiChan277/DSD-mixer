# Milestone M0 Report - Housekeeping and quick fixes

| Field | Value |
|---|---|
| Milestone | M0 Housekeeping and quick fixes |
| Branch | `v2/M0` (from `main` at `5785e12`) |
| Date | 2026-12-13 |
| Status | Ready for owner baseline approval (`M0-03` remains unchecked in `TASKS.md` until baselines are approved in the PR review; [STATUS.md](../STATUS.md)) |

## 1. Completed Tasks

Tasks `M0-01`, `M0-02`, and `M0-04` through `M0-08` in [TASKS.md](../../TASKS.md) are complete and checked off after passing their Accept checks and full CI; `M0-03` remains unchecked pending owner approval of the regenerated baselines in PR review:

| Task | Commit | Summary |
|---|---|---|
| M0-01 Repository hygiene | `14a5542`, `d9d048b` | Cataloged untracked/ignored root entries in [M0-cleanup-list.md](M0-cleanup-list.md); applied owner decision D-7 (moved 3 reference PNGs to `tools/snapshots/legacy/`, deleted 106 scratch/log/obj/duplicate files, `docs.zip`, and `.github/modernize/`, removed `.claude` worktree and branch, kept `.claude/`, `.opencode/`, and `opencode.jsonc` in `.gitignore`). |
| M0-02 CI script | `c898050` | Added [ci.ps1](../../tools/ci.ps1) with `-Quick` and `-UpdateBaselines` flags, `%APPDATA%\DSDMixer` backup/restore, Release build, all test executables, smoke run, snapshot comparison, and no-emoji check. |
| M0-03 Snapshot gallery (pending baseline approval) | `1c57eed`, `7e013d8` | Extended `--snapshot` in `Source/Application/DSDApplication.cpp` and `Source/UI/SnapshotGallery.cpp`; added deterministic in-memory `Reference Audio` device (`48000 Hz`, `128 smp`, `Reference Input/Output (Ch 1-2)`) and `SoftwareImageType` CPU rendering documented in [SPEC_UI_REWORK.md](../SPEC_UI_REWORK.md) section 8; regenerated 54 PNG baselines (`Tests/ui-baselines/v1.2/`) and saved before/after snapshots in `docs/phases/snapshots/M0-03/`. |
| M0-04 Sine source silent | `26940b0`, `88a047a` | Enabled `SineInputSource` on selection in `ChannelStrip::onDeviceSelected()` and updated `MultiDeviceManager::createInputSourceFor("Sine Wave (1 kHz)")` to `1000.0f` Hz; verified `1000` Hz frequency and `-12.0412 dBFS` peak in `AudioEngineTests` and `UITests`. |
| M0-05 Mouse wheel moves faders | `03f47a0` | Restricted `FaderComponent` and `DSDKnob` mouse wheel adjustments to Ctrl+wheel; scrolled channel viewport horizontally only on Shift+wheel or over the horizontal scrollbar. |
| M0-06 Dialogs off screen | `5b075d2` | Added `Source/UI/WindowBounds.h` to center and clamp dialog outer bounds (including native title bar frame) inside the anchor monitor work area at all DPI scales; saved snapshots under `docs/phases/snapshots/M0-06/`. |
| M0-07 Stale capture label | `7d2e9ad` | Added `PerformanceMonitorDialog::refreshCapturePathDiagnostics()` so capture-path, delivery, FIFO cushion, and drift labels reflect active channel sources across `None`, `Sine`, `Pink Noise`, `Direct Hardware`, `Windows Device Input`, and `Windows Process Loopback`; saved before/after snapshots under `docs/phases/snapshots/M0-07/`. |
| M0-08 Default block size | `7429136`, `207c21f` | Added `AudioDeviceManager::selectPreferredDefaultBufferSize()` (128 samples if supported, else smallest supported >= 128) while keeping existing saved `audioDeviceSetup` XML in `AppSettings`, documented in `ARCHITECTURE.md` sections 9.3/10 and `COMPATIBILITY.md` section 5; updated baselines and saved before/after snapshots under `docs/phases/snapshots/M0-08/`. |

## 2. CI Gate Summary (`.\tools\ci.ps1`)

Verified with full Release build and runtime gates (no `-Quick` skip):

| Gate | Command / Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build --target all` | PASS |
| Audio engine suite | `build\AudioEngineTests.exe` (gain, pan, routing, multicore scheduler, PDC, drift FIFO, Gate/EQ/Comp, ducker, limiter, BS.1770 loudness, telemetry, loopback capture, session save/load, M0-08 block size selection/preservation) | PASS (`0` failures) |
| Control protocol suite | `build\ControlProtocolTests.exe` (DSDCP stages A..U, serializer, dispatcher, WebSocket & USB loopback transport) | PASS (`0` failures) |
| UI suite | `build\UITests.exe` (M0-03 deterministic snapshot state, M0-04 Sine generator `-12.0412 dBFS`, M0-05 Ctrl wheel / viewport scroll, M0-06 maximized work-area clamping at 1.0/2.0, M0-07 capture label refresh `Sine -> Pink Noise -> Direct Hardware -> None`, M0-08 WASAPI default block size & `AppSettings` preservation) | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up & restored; also verified with fresh empty `%APPDATA%`) | PASS (exit `0`) |
| Snapshot gallery | 54 baseline PNGs across `scale_1.0`, `scale_1.5`, `scale_2.0` in `Tests/ui-baselines/v1.2/` | PASS (54/54 pixel-exact match) |
| Grep no-emoji gate | Scanned `Source`, `Tests`, `tools`, `ui`, `docs`, root specs (155 files) | PASS (`0` violations) |
| Rust UI & G-UI-1 gates | Pending M5-01 (`ui/Cargo.toml` / token source) | SKIP (expected) |

## 3. Measured Numbers Against ARCHITECTURE Section 9

No preset switcher or channel-count scaling changes occurred in M0 (scheduled for M2/M3). M0 measurements establishing the baseline:

| Metric | ARCH 9.3 Target | M0 Measured Value | Notes |
|---|---|---|---|
| Default block size (new install) | 128 samples | 128 smp when supported (`DirectSound`: 128 smp); `144 smp` (`3.00 ms`) on host default WASAPI output (`Headphones (4- HD USB Audio Device)`) | Host WASAPI shared-mode minimum period on Headphones is 144 frames (`[144..2048]`); `selectPreferredDefaultBufferSize` picks 144 (smallest supported >= 128) instead of v1.2's 480 smp (`10.00 ms`), keeping block time within `<= 256 smp`. Saved setups (`256`, `6912` smp tested) are preserved verbatim. |
| Baseline DSP load telemetry (test harness) | < 35 % at 32 ch, 128 smp (M2/M7 target) | `1.86%` current / `2.215%` peak in `AudioEngineTests` performance telemetry test (`0.186 ms` DSP time) | Baseline reference before M2 32-channel expansion. |
| Adaptive FIFO drift tracking (48k->48k, +300 ppm) | Held latency, 0 underruns | Mean correction `+306.72 ppm`, max fill error `22.68` frames, `0` underruns | Measured in `AudioEngineTests`. |
| True-peak limiter ceiling (-1 dBTP) | True peak <= target ceiling | `-1.24334 dBTP` (GR `-4.92171 dB`) | Measured in `AudioEngineTests`. |
| BS.1770 loudness meter (-20 LUFS ref) | Exact calibration | `-19.95 LUFS` integrated, `-20.00 dBTP` true peak at 48 kHz and 44.1 kHz | Measured in `AudioEngineTests`. |

## 4. Snapshot Gallery & Evidence

- Full v1.2 gallery baselines (`54 PNGs` = 18 views x 3 DPI scales: `scale_1.0`, `scale_1.5`, `scale_2.0`): `Tests/ui-baselines/v1.2/`
  - Includes `channel_strip.png`, `main_view_1280x720.png`, `main_view_1920x1080.png`, `main_view_2560x1440.png`, `audio_device.png`, `routing_matrix.png`, `performance_monitor.png`, `stage_meters.png`, `scenes.png`, `auto_duck.png`, `loudness.png`, `plugin_rack_empty.png`, `control_server.png`, `tools_menu.png`, `tray_menu.png`, and `dialog_clamped_maximized.png`.
- Per-task snapshot pairs (AGENTS R-08):
  - `docs/phases/snapshots/M0-03/`: before/after pairs showing the switch to deterministic `Reference Audio` (`128 smp (2.67 ms)` / `Reference Output (Ch 1-2)`) and `SoftwareImageType` CPU rasterization across all three scales.
  - `docs/phases/snapshots/M0-06/`: `dialog_clamped_maximized.png` (`scale_1.0`, `1.5`, `2.0`) showing native title bar and outer frame inside the maximized monitor work area.
  - `docs/phases/snapshots/M0-07/`: `before_performance_monitor.png` and `after_performance_monitor.png` across all three scales.
  - `docs/phases/snapshots/M0-08/`: before/after pairs across all three scales for the five views displaying block size (`audio_device.png`, `main_view_1280x720.png`, `main_view_1920x1080.png`, `main_view_2560x1440.png`, `dialog_clamped_maximized.png`).

## 5. Open Items & Owner Review Needed

1. **M0 Verification Gate - Baseline Approval**: `M0-03` is intentionally unchecked in `TASKS.md` until you approve the 54 baseline PNGs in `Tests/ui-baselines/v1.2/` in the PR review.
2. **Owner Note on M0-08 Default Output Device**: On this machine's currently selected Windows default output (`Headphones (4- HD USB Audio Device)`), Windows WASAPI shared mode reports `[144, 160, ..., 480]` supported frame counts (minimum `144`), so `128` is unavailable in WASAPI shared mode and M0-08 selects `144` (`3.00 ms`). On any output device supporting `128` (verified with `DirectSound` and unit cases in `AudioEngineTests`), fresh installs open at `128` samples.
3. **Open Decisions for Later Milestones**: As tracked in [STATUS.md](../STATUS.md) (D-2 ASIO SDK before M4-02, D-6 VM/WDK/EV signing before M9). Proceeding autonomously from `v2/M1` through M9 per owner instruction once the M0 PR is updated.
