# Milestone M5 Report - Rust UI process (ADR-0010)

| Field | Value |
|---|---|
| Milestone | M5 Rust UI process (`ADR-0010`, `SPEC_UI_REWORK`, `ARCHITECTURE 12`) |
| Branch | `v2/M5` (from `v2/M4`) |
| Date | 2026-12-13 |
| Status | Implemented & full `.\tools\ci.ps1` gate passes (`0` failures); awaiting owner visual approval (`M5-05`, `M5-14`, `M5-17`, M5 gallery), `M5-16` sign-off (`D-11`) to delete JUCE UI, and 60-minute soak |

## 1. Tasks and Commits

| Item | Commit | Summary |
|---|---|---|
| M5-01 Token source & workspace | `aefc267` | Single source `ui/dsd-tokens/tokens.toml` generating `Source/UI/DSDTokens.h`, `WebClient/tokens.css`, and `dsd-tokens`; Cargo workspace under `ui/`. |
| ADR-0008 & R-07 amendment | `edafaba` | Recorded 2026-12-13 owner decision allowing TX2 display panel redesign inside `oled_panel` while keeping the rest of `ChannelStrip` 1:1. |
| M5 gate hang & timeout fix | `354f296` | Fixed `ControlProtocolTests` WebSocket shutdown hang and enforced hard per-test timeouts (`runTestWithTimeout`). |
| M5-02 UI spike & D-10 lock | `4851e29`, `12c7375` | Benchmarked `vizia` vs `egui`; locked `D-10` Option A (`vizia 0.5.0`, 30 Hz meter redraw, `<= 10 %` CPU at `2560x1440`, `<= 1` core). |
| M5-03 Local link & SHM | `f588d02` | User-ACL Win32 named pipe (DSDCP v2, 1 MiB local frames, `4031`/`4032`) and lock-free seqlock `TelemetryShm`. |
| M5-04 Supervisor & remote-only | `ee612b6` | `UiSupervisor` with `1/5/30 s` backoff, 3-in-60s remote-only fallback, hot restart, and `G-UI-8` 20-kill stability test. |
| M5-05 1:1 Rust Channel Strip | `bbe62c2` | Extracted `--dump-strip-geometry` to `strip_geometry.toml`, rebuilt 1:1 Skia metal strip + redesigned TX2 display panel inside `oled_panel`, verified `G-UI-4`. |
| M5-17 TopBar, Matrix & TX2 Web | `8cdcfde` | Reworked 3-zone TopBar, global `MIC ON` bar, dark grouped Routing Matrix, idle/30 Hz redraw budgeting, and TX2 WebClient Simple / Detailed / Button Deck views. |
| M5-06 Shell window & TopBar | `45727da` | Dark Win32 title bar, Per-Monitor DPI v2, live TopBar preset recall/modified tracking, and `LocalLink` bridge. |
| M5-07 Channel area & Outputs | `2f29a6a` | Bank selector, whole-strip snapping scroll, compact output strips (`1..M`), and physical device deduplication (`H12`). |
| M5-08 SidePanelHost | `e7c7d86` | Non-modal docked, resizable, detachable side panel host (`H5`, `H8`) with secondary monitor work-area clamping. |
| M5-09 Status bar, Palette & Keys | `25a57fb` | Latency tooltip breakdown, event log OBS chapter & CSV exports (`CF-7`), `Ctrl+K` Command Palette, and full keyboard shortcuts. |
| M5-10 Panels 5.2..5.11 & Session | `a8e7a83`, `272d61a` | Implemented Presets, Loudness (`H7`), Ducking, Remote, Plugins (`H9`/`H11`), Performance (`P1`/`H6`), Audio, Analyzer, Event Log, Recording (`5010 M6-07`), and `--snapshot-panels`. |
| M5-11 Owned plugin editors | `8d72f1a` | Passed UI `ownerHwnd` on `plugin.editor.open`, added third-party `GUI`/`HIDE` button in Plugins panel, auto-closed editors on UI disconnect, added Win32 ownership test. |
| M5-12 Engine tray (`TR-0..TR-6`) | `48152fa` | Engine-owned tray works without UI (`TR-0`), first-minimize hint (`TR-1`), left-click open (`TR-2`), 2 s status tooltip (`TR-3`), broadcast menu (`TR-4`), live exit confirm (`TR-5`), alarm icon variants (`TR-6`). |
| M5-13 First-run, empty, error | `d1da352` | Added 4-step first-run wizard (`-18 dBFS` RMS check, output/virtual select, LUFS target, 4 modes, isolated `DSD_MIXER_PROFILE_DIR`), `"Choose a source"` empty OLED prompt, and actionable `DeviceLost`/`PluginCrash`/`PortInUse` banners. |
| M5-14 Strip selector typeface | `472ac68` | Embedded `Inter-Regular.ttf` for JUCE `sourceSelector` combo box and switched Rust strip source selector to `Inter Regular` (`SSIM >= 0.993`); before/after crops saved under `docs/phases/snapshots/M5-14/`. |
| M5 gate fixes & gallery archive | `d4eb9bb` | Restored `KiB` size wording in `DSDCPSerializer::parseFrame`, updated `v1.2` `tray_menu` baselines for `TR-4`, and generated milestone gallery under `docs/phases/snapshots/M5/`. |

## 2. Full Verification Gate Output (`.\tools\ci.ps1` and Targeted Checks)

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | DSP, v1.2 compat, M0..M4 suites, `M5-07` (`H12` deduplication) | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U, M1..M4 suites, `M5-03` pipe/SHM, `M5-04` supervisor + `G-UI-8`, `M5-11` Win32 editor ownership | PASS (`0` failures) |
| `UITests.exe` | M0..M4 suites, `M5-04` tray supervisor, `M5-12` engine tray `TR-0..TR-6` | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up/restored) | PASS (exit `0`) |
| JUCE Snapshot gallery (`G-UI-2/3`) | `54` PNGs across `scale_1.0`, `scale_1.5`, `scale_2.0` vs `Tests/ui-baselines/v1.2/` | PASS (`54/54` match) |
| Rust token sync (`tokens-sync`) | `tools/generate_tokens.ps1 -Check` | PASS |
| Rust `G-UI-7` & tests | `cargo fmt --check`, `cargo clippy --all-targets -- -D warnings`, `cargo test` (`37` tests across 4 crates), `cargo deny check licenses`, `cargo build --release` | PASS (`37/37` tests, `0` warnings) |
| `G-UI-4` Strip geometry & SSIM | `strip_geometry_matches_dumped_toml_within_one_px` (`<= 1 px`) & `gui_4_rust_strip_matches_v1_2_baselines_excluding_oled_panel` | PASS (`0.994971` @ 1.0x, `0.994510` @ 1.5x, `0.993689` @ 2.0x) |
| `G-UI-5` / `G-UI-6` checks | WCAG 2.2 AA contrast tests + zero-overlap bounds checks across TopBar, StatusBar, Channel area, SidePanelHost, Wizard & Error banners | PASS (`0` overlaps) |
| WebClient protocol suite | `node WebClient/test_dsdcp_v2.mjs` | PASS (`[PASS] WebClient DSDCP v2 integration test passed all checks`) |
| `No-emoji` (`R-10`) & `G-UI-1` | `245` files scanned for emoji; C++ & Rust checked for stray colour literals | PASS (`0` hits) |

## 3. Measured Numbers Against `ARCHITECTURE` Section 9 and `SPEC_UI_REWORK`

Measured on this Windows host (48000 Hz) after the final code edit:

| Metric | Target | Measured (Release) | Source |
|---|---|---|---|
| DSP load, 32 ch, 128 samples (`ARCH 9.3`) | `< 35 %` | `5.77 %` (`mean = 0.1538 ms`, `p50 = 0.1306 ms`, `p99 = 0.4497 ms`) | `AudioEngineTests.exe` |
| Preset recall @ 256 samples (`ARCH 9.1`) | `p99 < 10 ms` | `p50 = 2.8584 ms`, `p99 = 5.3895 ms` (`wsRttP99 = 7.0271 ms`) | `ControlProtocolTests.exe` |
| Preset recall @ 128 samples (`PRESET 10`) | `p99 < 7 ms` | `p50 = 1.3348 ms`, `p99 = 2.7174 ms` (`wsRttP99 = 4.7529 ms`) | `ControlProtocolTests.exe` |
| UI input to `CommandRing` (`ARCH 12.2`, `M5-03`) | `p99 < 1 ms` | `p50 = 0.0586 ms`, `p99 = 0.3312 ms` (C++ `n=400`) | `ControlProtocolTests.exe` |
| 30 Hz live UI CPU @ `2560x1440` (`UI 1.1`) | `<= 10 %` of 1 core | `ui_thread_cpu_pct = 9.59 %` (`live_fps = 30.70`, `draw_p50 = 177.9 us`, `draw_p99 = 898.7 us`; uncapped `5120x2880` GPU `996.4 fps`) | `dsd-mixer-ui.exe --spike-bench` |
| UI crash isolation (`G-UI-8`, 20 UI kills) | `0` drops, `< 2 s` recovery | `0` dropped blocks (`15,127` rendered @ 128 smp), `0` WS disconnects, `maxFirstCrashRecoveryMs = 1078.06 ms` | `ControlProtocolTests.exe` |

Note on `G-UI-8` timing observation: during an earlier gate invocation immediately after binary rebuild, one single block out of 15,368 hit `peakMs = 6.6242 ms` (`deadlineMissCount = 1` vs `2.667 ms` budget) while spawning 20 child processes concurrently; the clean final `.\tools\ci.ps1` run passed with `0` misses.

## 4. Anti-Slop Review Checklist (`SPEC_UI_REWORK` Section 9, `M5-10` Accept)

| Criterion | Verification Summary |
|---|---|
| No decorative gradients, glows, glassmorphism, or drop shadows in shell | Verified across `topbar.rs`, `shell_view.rs`, `side_panel.rs`, `panels_detail.rs`, `routing_matrix.rs`, `strip_output.rs`: flat token fills (`BG_BASE`, `BG_PANEL`, `BG_RAISED`) with `1 px` `LINE` dividers. |
| No emoji or pictographs anywhere | `.\tools\ci.ps1` `grep-no-emoji` scanned `245` files with `0` hits; text/status use ASCII labels and geometric shapes only. |
| One accent colour (`#FF9100`); every other colour means a state | `G-UI-1` passed with `0` literals; `#FF9100` (`ACCENT`) is used strictly for selection/active preset/action triggers, with semantic `STATE_OK`, `STATE_WARN`, `STATE_ALARM`, `STATE_INFO`, `STATE_LIVE`. |
| Plain user wording; no marketing copy or third-party brands | Remote panel header uses `5.5 Remote control` with generic labels (`Browser Mobile`, `Tablet Desk`) — no `"Samsung Galaxy A9"` or promotional phrasing. |
| Developer internals hidden behind toggle | Performance panel defaults to calm User view (DSP load, xruns, active capture sources `H6`, per-path latency) and gates raw worker utilization behind `DEVELOPER VIEW ACTIVE`. |
| Numbers right-aligned in mono face with units | All LUFS, dB, dBFS, dBTP, ms, Hz, and % readouts use embedded `JetBrains Mono` right-aligned with explicit units. |
| Disabled / unimplemented controls clearly shown | Disabled states render muted (`TEXT_DISABLED`); `5.11 Recording` and unsupported WebClient actions render explicit `NotImplemented` owner task tags (`M6-07`, `M6-04`, `M7-13`, `OPEN-Q-4`, `R-02`). |

## 5. `M5-16` Parity Checklist vs v1.2 UI Audit (`docs/proposals/DSD-MIXER-V2-UI-AUDIT.md`)

All v1.2 windows and actions are implemented and verified in `dsd-mixer-ui` + engine tray, ready for owner sign-off (`D-11`) before removing the JUCE `MainWindow`/dialogs/`--ui=juce`:

- [x] Main console shell + dark Win32 titlebar + Per-Monitor DPI v2 (`T1`, `T3`, `T5`, `U0-3`, `M5-06`, `M5-17`)
- [x] TopBar 3-zone layout with built-in/user presets, active/modified dot, `PRESET LIST`, status (`T4`, `T6`, `T7`, `U1-1`, `M5-06`, `M5-17`)
- [x] Snapping whole-strip channel viewport + bank tabs (`Ch 1-8..Ch 25-32`, `Groups`, `VCAs`, `Aux`, `Matrix`, `Outputs`, `Master/Mon`) (`C1`, `C2`, `M5-07`)
- [x] 1:1 frozen Channel Strip + TX2 display panel (`oled_panel`), `Inter Regular` source selector, `"Choose a source"` empty hint (`C3`, `C4`, `M5-05`, `M5-13`, `M5-14`)
- [x] Output bay + deduplicated device selector (`H12`), tooltips (`O2`), contrast (`O3`), LUFS/limiter readouts (`O4`), `MON` colour semantics (`O6`), Monitor/Master controls (`M5-07`)
- [x] Docked, resizable, detachable non-modal `SidePanelHost` (`H5`, `H8`, `D3`, `M5-08`) replacing modal v1.2 dialogs:
  - `5.1` Routing Matrix (`R1..R5`, `M5-17`)
  - `5.2` Presets / Scenes (`N1..N3`, overwrite confirm, `M5-10`)
  - `5.3` Loudness (`L1..L3`, `H7` gated-out state, `M5-10`)
  - `5.4` Auto-Ducking (`A1..A4`, named targets, GR meter, collapsed empty rules, `M5-10`)
  - `5.5` Remote Control (`S1..S5`, QR pairing, TLS fingerprint, roles, fail log, `M5-10`)
  - `5.6` Plugin Rack & EQ/Dynamics (`H9`, `H10`, `H11`, `D2`, `M5-10`, Win32 owned 3rd-party editor `M5-11`)
  - `5.7` Performance Monitor (`P1..P5`, live `H6` capture sources, Dev toggle, `M5-10`)
  - `5.8` Audio Device setup (`D1`, `T2` 128 smp default, `D-2` ASIO note, PDC control, `M5-10`)
  - `5.9` Analyzer & Stage inspection (`R4`, `M5-10`)
  - `5.10` Event Log + OBS Chapters & CSV export (`R13`, `CF-7`, `M5-09`)
  - `5.11` Recording (`M6-07` explicit `5010` stub, `M5-10`) and Session Save/Open (`Ctrl+S`/`Ctrl+O`, `H18`, `M5-10`)
- [x] Command Palette (`Ctrl+K`) and full keyboard shortcut map (`T8`, `H17`, `U1-5`, `M5-09`)
- [x] Engine tray icon & menu operating independently of UI (`TR-0..TR-6`, `M5-12`)
- [x] First-run 4-step wizard (`R6`) + actionable error banners (`M5-13`)
- [x] WebClient wireless mode (`Simple`, `Detailed`, `Button Deck` @ phone/tablet, `M5-15`, `M5-17`)
- [ ] **Owner sign-off (`D-11`)** to delete JUCE `MainWindow`, dialogs, `--ui=juce`, and legacy JUCE snapshot gates

## 6. Open Items Requiring Owner Review

1. **Snapshot visual approvals (`M5-05`, `M5-14`, `M5-17`, M5 gallery)**:
   - Strip display panel redesign (`M5-05`): `docs/phases/snapshots/M5-05/` & `docs/phases/snapshots/M5/strip_compare/`
   - Source selector `Inter Regular` crops (`M5-14`): `docs/phases/snapshots/M5-14/`
   - Reworked TopBar, TX2 Routing Matrix & WebClient views (`M5-17`): `docs/phases/snapshots/M5-17/`
   - Milestone M5 gallery (`desktop`, `panels`, `strip_compare`, `tray`): `docs/phases/snapshots/M5/`
2. **Owner decision `D-11` (`M5-16` JUCE UI retirement)**: approve removing legacy JUCE `MainWindow`, dialogs, `--ui=juce`, and JUCE `Invoke-SnapshotGate` baselines in favor of Rust-only UI CI gates (`TASKS.md` M5-16).
3. **60-minute continuous soak (`M5 Verification Gate`)**: continuous 3600 s run at 128 samples with periodic 5-minute UI kills remains to be executed (rapid 20-kill `G-UI-8` soak passed with `0` dropped blocks and `< 1.08 s` recovery).
