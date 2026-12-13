# DSD Mixer v2 status

| Field | Value |
|---|---|
| Document ID | DSDM-STATUS |
| Updated | 2026-12-13 |
| Owner | Rachel (AiChan277) |
| Status | Single source of progress (AGENTS R-15) |

## 1. Milestones

| Milestone | State | Report |
|---|---|---|
| M0 Housekeeping and quick fixes | complete (M0-03 approved 2026-12-13) | [M0-report.md](phases/M0-report.md) |
| M1 Defect fixes | complete | [M1-report.md](phases/M1-report.md) |
| M2 Engine graph and parameter store | complete | [M2-report.md](phases/M2-report.md) |
| M3 Preset Switcher and network control | complete | [M3-report.md](phases/M3-report.md) |
| M4 Audio backends and latency | M4-01, M4-03, M4-04 complete (`M4-02` blocked on `D-2` ASIO SDK) | [M4-report.md](phases/M4-report.md) |
| M5 Rust UI process (ADR-0010) | gate green; awaits owner review (`M5-05`, `M5-14`, `M5-17`, M5 gallery), `M5-16` sign-off (`D-11`), and 60-min soak | [M5-report.md](phases/M5-report.md) |
| M6 Broadcast features | not started | |
| M7 Creator features | not started | |
| M8 Facility features | not started; scope waits for D-5 | |
| M9 DSD Virtual Audio Device | not started; approved by the owner 2026-12-12 | |

Decided 2026-12-12: option B of the UI discussion, a headless engine with a separate Rust UI process and a remote-only fallback (ADR-0010).

Baseline: `main` at 7444aca (v1.2.0). Both test suites passed fully at v1.2.0 (2026-11-17); a fresh
Release build from `main` started and rendered snapshots on 2026-12-12. A stale binary from 30 Nov in
`build/` crashed in `--snapshot`; always rebuild before testing.

## 2. Owner decisions

The agent continues with the default until the owner answers, except where the item says "blocks".

| Id | Question | Default | Blocks |
|---|---|---|---|
| D-1 | Licence: keep MIT? JUCE 8.0.6 is AGPLv3 or commercial; which JUCE 8 licence tier covers MIT releases? | keep MIT; no release builds published by the agent until confirmed | publishing releases |
| D-2 | Sign the Steinberg ASIO SDK licence agreement and provide the SDK path? | Skipped 2026-12-13 by owner; keep ASIO deferred (`JUCE_ASIO=0`) and use WASAPI Exclusive/`IAudioClient3` | M4-02 deferred |
| D-3 | Third-party plugins in presets: best effort by default, dual-instance crossfade opt-in per plugin? | yes as stated | nothing |
| D-4 | Default sizes 32 channels, 4 groups, 8 aux, 4 VCA, 8 matrix/outputs? | yes | nothing |
| D-5 | Which of M8 (VBAN, automix, NDI, AES67/NMOS, IS-12/AES70/Ember+)? | VBAN and automix first, the rest deferred | M8 |
| D-6 | VM or test machine and WDK for driver work; EV certificate and Partner Center account for release | none | M9 |
| D-7 | Approve M0-01 cleanup list in `docs/phases/M0-cleanup-list.md` | Approved 2026-12-13 (Option A modified: move 3 reference PNGs to `tools/snapshots/legacy/`, delete 106 files + `docs.zip` + `.github/modernize/`, remove `.claude` worktree and `claude/mixer-console-analysis-541c9b` branch, keep `.claude/` + `.opencode/` + `opencode.jsonc` in `.gitignore`) | resolved |
| D-8 | Small markers on the channel strip (recall-safe, modified) via a new ADR? | no; shown in panels | nothing |
| D-9 | Documentation language | English for normative docs; Indonesian summaries for the owner | nothing |
| D-10 | UI framework after the M5-02 spike: vizia or the egui fallback (`vizia` passed 62 fps, `5120x2880` @ 1315 fps, 2 windows, 1.0/1.5/2.0x + hidden GPU snapshot `SSIM=1.0`; missed `< 5%` CPU due to empty DWM/swapchain cost). Owner decision 2026-12-13: Option A locked; meters at 30 Hz, idle on-demand (~0%), active `<= 10%` of one core at `2560x1440` | **Option A (`vizia 0.5.0`)** decided 2026-12-13; M0 baselines, M1-11, and M5-15 screenshots approved (`M3-10` TopBar rejected -> reworked in `M5-17`) | resolved |
| D-11 | `M5-16` sign-off to delete legacy JUCE `MainWindow`, dialogs, and `--ui=juce` now that v1.2 audit parity checklist is ticked in Rust UI? Options: **A** approve removal in follow-up commit after reviewing M5 snapshots; **B** keep `--ui=juce` fallback until end of M6 | **Option A** recommended (all parity items verified; keeps build & CI single-UI going into M6) | blocks M5-16 deletion |

## 3. Open stubs

Every not-yet-implemented path returns `5010 NotImplemented` naming its owning task (AGENTS R-02):

| Path | Returns | Owning task |
|---|---|---|
| DSDCP v2 `rec.start` / `rec.stop` / `rec.marker` | `5010 NotImplemented` (owning task: M6-07) | M6-07 |
| DSDCP v2 `delay.dump` / `delay.set` | `5010 NotImplemented` (owning task: M6-05) | M6-05 |
| DSDCP v2 `talkback.set` | `5010 NotImplemented` (owning task: M6-04) | M6-04 |
| DSDCP v2 `surface.lock` | `5010 NotImplemented` (owning task: M6-08) | M6-08 |
| DSDCP v2 `source.assign` (`kind: "player"`) | `5010 NotImplemented` (owning task: M7-06) | M7-06 |
| DSDCP v2 `source.assign` (`kind: "virtual"`) | `5010 NotImplemented` (owning task: M9-01) | M9-01 |
| Engine tray `BRB`, `Talkback`, `Record Start` items | Disabled menu items `(M7-13)`, `(M6-04)`, `(M6-07)` until owning tasks wire actions | M6-04, M6-07, M7-13 |

## 4. Open questions

| Id | Question | Raised by | Spec |
|---|---|---|---|
| D-2 / M4-02 | Deferred 2026-12-13 by owner: ASIO SDK skipped for now; WASAPI Exclusive is the low-latency path until hardware/SDK is supplied. | M4-02 | [ADR-0004](adr/0004-audio-backends.md) |
| OPEN-Q-1 | Aux (`aux.1..8`) and Group (`grp.1..4`) per-channel sends-on-fader crosspoints: `ParamStore` / `RoutingEngine` currently register per-channel send levels only for Output buses (`out.<O>.send.ch.<C>.level`). Until per-channel Aux/Group send params exist in `ParamStore`, the mix selector exposes `MAIN` and `OUT 1..M` and marks `Aux`/`Groups` sends disabled without faking (R-02). | M5-17 | [SPEC_UI_REWORK](SPEC_UI_REWORK.md#42-channel-area-and-surrounding-mix-controls-stream-mixer-study-54) |
| OPEN-Q-2 | Global `ON AIR` vs `MIC LIVE`: defined in `SPEC_UI_REWORK` 4.1 as any `MainMic` channel (or Channel 1 fallback) unmuted, `on == true`, and `fader > -59.0 dB`; external stream-active (`LIVE`) coupling awaits OBS integration (`M7-08`) and Broadcast `LIVE` state (`M6-08`). | M5-17 | [SPEC_UI_REWORK](SPEC_UI_REWORK.md#41-top-bar-and-global-live-alert-bar-m5-17-rework-three-zones-aligned-to-strip-grid) |
| OPEN-Q-3 | Preset parameter diff preview before recall: `CommandDispatcher::doPresetList` returns metadata/scope/`fadeMs` without the compiled entry diff list; add a `preset.inspect` / diff payload or keep full per-param diff preview marked `OPEN-Q` until added cleanly. | M5-17 | [SPEC_UI_REWORK](SPEC_UI_REWORK.md#41-top-bar-and-global-live-alert-bar-m5-17-rework-three-zones-aligned-to-strip-grid) |
| OPEN-Q-4 | `48V Phantom` preamp control (no hardware/API control in engine today), calibrated ITU/IEC PPM Broadcast meter ballistics (`M6-02`), and global engine multi-step Undo (`M6-08`). Each is shown explicitly as disabled/scoped (`M6-02`/`M6-08`/`OPEN-Q`) rather than faked (R-02). | M5-17 | [SPEC_UI_REWORK](SPEC_UI_REWORK.md#10-web-client-wireless-mode-dhd-tx2-language) |

## 5. Measurements

Filled from milestone reports (ARCH 9.3 targets).

| Metric | Target | Measured | Milestone |
|---|---|---|---|
| Preset recall p99 at 256 samples | < 10 ms | 5.37 ms (wsRttP99 7.32 ms, n=300 @ 48 kHz) | M3 |
| Preset recall p99 at 128 samples | < 7 ms | 2.73 ms (wsRttP99 4.35 ms, n=300 @ 48 kHz) | M3 |
| DSP load, 32 ch, 128 samples | < 35 % | 5.77 % (mean 0.1538 ms, p50 0.1306 ms, p99 0.4497 ms) | M2, M3, M5 |
| Xruns in 60 min at 128 samples | 0 | | M6 |
| Monitoring round trip, 64 samples, ASIO or exclusive | < 6 ms | `10.67 ms` WASAPI Exclusive (`8.00 ms` @ 128 smp CLI) on `Line 1` VAC software driver; ASIO `D-2` blocked | M4 |
| UI input to CommandRing p99 (local link) | < 1 ms | `0.3312 ms` (C++ n=400, p50 `0.0586 ms`) / `0.117 ms` (Rust -> C++ n=300) | M5 |
| UI frame rate, 32 strips, 2560 px at 200 % | 60 fps | `30.70 fps` live 30 Hz meter mode (`ui_thread_cpu_pct = 9.59 % <= 10 %` 1 core); uncapped GPU `996.4 fps` (`5120x2880`) | M5 |
| Dropped blocks while the UI is killed and restarted | 0 | `0` dropped blocks (`15127` rendered @ 48 kHz/128 smp), `0` WS disconnects across 20 UI kills (max 1st-crash recovery `1078.06 ms`) | M5 |
