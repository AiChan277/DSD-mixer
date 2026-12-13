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
| M0 Housekeeping and quick fixes | waiting for baseline approval (M0-03 unticked pending PR review) | [M0-report.md](phases/M0-report.md) |
| M1 Defect fixes | complete | [M1-report.md](phases/M1-report.md) |
| M2 Engine graph and parameter store | complete | [M2-report.md](phases/M2-report.md) |
| M3 Preset Switcher and network control | complete | [M3-report.md](phases/M3-report.md) |
| M4 Audio backends and latency | M4-01, M4-03, M4-04 complete (`M4-02` blocked on `D-2` ASIO SDK) | [M4-report.md](phases/M4-report.md) |
| M5 Rust UI process (ADR-0010) | not started | |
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
| D-2 | Sign the Steinberg ASIO SDK licence agreement and provide the SDK path? Options: (A) provide SDK path for `JUCE_ASIO=1` and test with owner interface; (B) keep ASIO deferred (`JUCE_ASIO=0`) and use WASAPI Exclusive/`IAudioClient3`. Recommend (A) if pro ASIO interfaces are targeted now, else (B) | ASIO deferred | M4-02 |
| D-3 | Third-party plugins in presets: best effort by default, dual-instance crossfade opt-in per plugin? | yes as stated | nothing |
| D-4 | Default sizes 32 channels, 4 groups, 8 aux, 4 VCA, 8 matrix/outputs? | yes | nothing |
| D-5 | Which of M8 (VBAN, automix, NDI, AES67/NMOS, IS-12/AES70/Ember+)? | VBAN and automix first, the rest deferred | M8 |
| D-6 | VM or test machine and WDK for driver work; EV certificate and Partner Center account for release | none | M9 |
| D-7 | Approve M0-01 cleanup list in `docs/phases/M0-cleanup-list.md` | Approved 2026-12-13 (Option A modified: move 3 reference PNGs to `tools/snapshots/legacy/`, delete 106 files + `docs.zip` + `.github/modernize/`, remove `.claude` worktree and `claude/mixer-console-analysis-541c9b` branch, keep `.claude/` + `.opencode/` + `opencode.jsonc` in `.gitignore`) | resolved |
| D-8 | Small markers on the channel strip (recall-safe, modified) via a new ADR? | no; shown in panels | nothing |
| D-9 | Documentation language | English for normative docs; Indonesian summaries for the owner | nothing |
| D-10 | UI framework after the M5-02 spike: vizia or the egui fallback (`vizia` passed 62 fps, `5120x2880` @ 1315 fps, 2 windows, 1.0/1.5/2.0x + hidden GPU snapshot `SSIM=1.0`; missed `< 5%` CPU at 16.2% 1-win / 22.9-33.2% 2-win, `7.3%` empty. Fallback `eframe/wgpu` ALSO missed `< 5%` at 15.9% 1-win / 19.3% 2-win, `13.8%` empty). See section 4 `D-10 / M5-02` | vizia (blocked for owner confirmation per AGENTS 5 because spike missed `< 5%` CPU) | M5-05 onward (`M5-03`/`M5-04` do not depend on UI toolkit) |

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
| D-2 / M4-02 | Steinberg ASIO SDK is absent from this host (`CMakeLists.txt` sets `JUCE_ASIO=0`). Should owner accept Option A (sign Steinberg ASIO SDK licence, provide local SDK path and ASIO device for live test) or Option B (keep ASIO disabled under ADR-0004 and rely on WASAPI Exclusive, `IAudioClient3`, and M9 DSD Virtual Audio Device)? Recommendation: Option A when owner hardware/SDK is ready, otherwise keep M4-02 deferred per ADR-0004. | M4-02 | [ADR-0004](adr/0004-audio-backends.md) |
| D-10 / M5-02 | Both `vizia 0.5.0` and fallback `eframe 0.38.0 (wgpu)` miss the `< 5%` of one core CPU budget at 60 fps `2560x1440` (`vizia`: 16.22% 1-win / 22.89-33.17% 2-win, 7.30% empty; `eframe`: 15.94% 1-win / 19.30% 2-win, 13.80% empty). Options: (A) Confirm `vizia 0.5.0` and approve either 30 Hz meter redraws (matching JUCE `MainView.cpp:107`, keeping 60 fps interaction) or revising SPEC_UI_REWORK 1.1 CPU budget for animated 60 fps compositing (`< 5%` true static rest vs animated meters budget); (B) Switch to `egui/eframe` (no CPU win over `vizia` and worse offscreen snapshot ergonomics). Recommendation: Option A (keep `vizia 0.5.0`, lower empty CPU, Skia `SSIM >= 0.99` fit for `G-UI-4`, `1315 fps` at `5120x2880`). | M5-02 | [M5-02 Spike Report](phases/M5-02-spike.md) |

## 5. Measurements

Filled from milestone reports (ARCH 9.3 targets).

| Metric | Target | Measured | Milestone |
|---|---|---|---|
| Preset recall p99 at 256 samples | < 10 ms | 5.37 ms (wsRttP99 7.32 ms, n=300 @ 48 kHz) | M3 |
| Preset recall p99 at 128 samples | < 7 ms | 2.73 ms (wsRttP99 4.35 ms, n=300 @ 48 kHz) | M3 |
| DSP load, 32 ch, 128 samples | < 35 % | 6.19 % (mean 0.165 ms, p99 0.349 ms) | M2, M3, M7 |
| Xruns in 60 min at 128 samples | 0 | | M6 |
| Monitoring round trip, 64 samples, ASIO or exclusive | < 6 ms | `10.67 ms` WASAPI Exclusive (`8.00 ms` @ 128 smp CLI) on `Line 1` VAC software driver; ASIO `D-2` blocked | M4 |
| UI input to CommandRing p99 (local link) | < 1 ms | `0.095 ms` (C++ n=400, p50 `0.030 ms`) / `0.117 ms` (Rust -> C++ n=300) | M5 |
| UI frame rate, 32 strips, 2560 px at 200 % | 60 fps | | M5 |
| Dropped blocks while the UI is killed and restarted | 0 | `0` dropped blocks (`14969` rendered @ 48 kHz/128 smp), `0` WS disconnects across 20 UI kills (max 1st-crash recovery `1062.25 ms`) | M5 |
