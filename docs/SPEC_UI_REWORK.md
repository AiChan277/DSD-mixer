# UI rework specification

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-UI |
| Version | 1.1 (Rust UI process, ADR-0010) |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Scope and evidence

The UI around the channel strip is rebuilt; the channel strip is not. Evidence of the current state
(screenshots at 100 % and 200 % scaling, offscreen snapshots, the hands-on test of every window and
the tray) is in [`proposals/DSD-MIXER-V2-UI-AUDIT.md`](proposals/DSD-MIXER-V2-UI-AUDIT.md) and
`proposals/ui-audit/`. That audit is the "before"; this spec is the "after".

### 1.1 Implementation target (ADR-0010)

The new UI is a separate Rust process, `dsd-mixer-ui.exe`, built with vizia in the cargo workspace
`ui/` (crates: `dsd-ui` the application, `dsd-link` pipe client and telemetry reader, `dsd-widgets`
custom-drawn console widgets, `dsd-tokens` the design tokens). It talks to the engine only through
the local link (ARCHITECTURE 12, SPEC_CONTROL_PROTOCOLS 4.7). vizia is kept behind `dsd-widgets` so a
switch to the fallback egui touches only that crate and `dsd-ui` views. The JUCE UI stays the shipping
UI until the Rust UI passes the M5 exit gate; fixes before then (M0, M1) go into the JUCE UI and are
carried over.

Performance: idle windows with silent meters redraw on demand only (target ~0 % CPU; no continuous 60 fps repaint of an unchanged frame). Meters redraw at 30 Hz (matching JUCE `MainView`), while pointer drag, hover and panel animations run at 60 fps. Active CPU budget at 2560x1440 with 32 animated meters is <= 10 % of one core measured with `--spike-bench` (5 % was unreachable on Windows hybrid-GPU DWM swapchains even for empty windows as measured in M5-02; input to command stays < 1 ms p99, ARCHITECTURE 12.2).

## 2. The frozen channel strip

`Source/UI/ChannelStrip.*`, and its re-implementation in `ui/dsd-widgets` (ADR-0008 amendment), keeps
its layout, controls, sizes and look (AGENTS R-07). Allowed, each by
its own task with before/after snapshots: the source selector uses the shell typeface (it currently
falls back to JUCE's default font), the gain knob range matches its printed scale (SPEC_BROADCAST
4.2), the existing clip indication lights for a clip at any stage (SPEC_BROADCAST 4.3), the mouse
wheel no longer moves faders or knobs unless Ctrl is held (COMPATIBILITY H2). A recall-safe or
"modified" marker on the strip needs an ADR the owner approves.

Re-implementing the strip in Rust: geometry (position and size of every control, label and meter) is
extracted from the JUCE code into `ui/dsd-widgets/strip_geometry.toml` by a dump mode of the JUCE app
(`--dump-strip-geometry`), and the Rust strip reads the same table 1:1. Knob, fader-cap and button
images are reused from `Source/UI` resources; fonts, colours, labels and meter look stay identical to
the JUCE strip. **Scope rule (addendum 2026-12-13)**: the core UI (channel strip geometry, controls, fonts, meter, knob, and fader) does not change. Only the surrounding UI changes, plus **display panel exception (ADR-0008 amendment 2026-12-13)**: ONLY the interior (look and content) of the dark rounded "display panel" directly below the input source selector (keeping its outer position and size) may be redesigned — for example showing the source name with a live underline when active and `GAIN`/`EQ`/`DYN` chips lit only when active. The source dropdown above it, GAIN label/box/knob (`-20/+20` scale), and all controls below stay 1:1. Before/after snapshots of the redesigned display panel are included in the M5 PR.

## 3. Tokens

All colours, sizes and fonts come from one token source, `ui/dsd-tokens/tokens.toml`, which generates
`Source/UI/DSDTokens.h` for the JUCE side and the `dsd-tokens` crate for the Rust side. No colour literal
outside the generated files
(CI gate G-UI-1, SPEC section 8). Two surfaces exist:

| Surface | Use | Values |
|---|---|---|
| Console metal (frozen) | the channel strips and output strips as they look today | kept from `DSDLookAndFeel` (`0xffC5C8CE`, `0xffB8BBC2`, `0xffD0D2D6`, bevel `0xff9DA0A8`) |
| Shell (dark) | top bar, status bar, side panels, dialogs, popups, tray menu, web client | below |

Shell tokens:

| Token | Value | Use |
|---|---|---|
| `bg.base` | `#121417` | window background behind panels |
| `bg.panel` | `#1A1D21` | panels, top bar, status bar |
| `bg.raised` | `#22262B` | rows, cards, inputs |
| `line` | `#2E343D` | 1 px dividers |
| `text.primary` | `#E2E8F0` | text, contrast >= 12:1 on `bg.panel` |
| `text.secondary` | `#94A3B8` | labels, units, contrast >= 6:1 |
| `text.disabled` | `#64748B` | disabled only |
| `accent` | `#FF9100` | the one brand accent (matches the strip's lit amber); selection, active preset |
| `text.on_accent` | `#121417` | dark text over `accent`, `state.ok`, and `state.yellow` fills (>= 7.4:1 contrast) |
| `state.ok` | `#10B981` | signal present, connected, healthy lamp |
| `state.warn` | `#F59E0B` | warnings, budget exceeded |
| `state.alarm` | `#EF4444` | mute engaged, clip, alarms, underline/lamp on dark surfaces |
| `state.live` | `#B91C1C` | solid red background for global `MIC ON` alert bar, `ON AIR`, and live `ON` key (`text.primary` >= 5.3:1) |
| `state.live_bright` | `#EF4444` | high-visibility red underline/lamp/border on dark surfaces |
| `state.info` | `#3B82F6` | monitor, PFL/AFL indicator on dark surfaces |
| `state.select` | `#1D4ED8` | solid selection key background (`text.primary` >= 5.3:1) |
| `state.yellow` | `#EAB308` | short state underline bar and warn fill (`text.on_accent` on fill) |
| `state.rec` | `#EF4444` | recording indicator dot and label |
| `surface.key` | `#2B313B` | console key background on dark panels |
| `surface.crosshair` | `#2A241C` | soft accent highlight for active row/column crosshair in dark routing matrix |

Type: one sans (Inter, OFL) for all shell text, one mono (JetBrains Mono, OFL) for numbers that
change (dB, LUFS, ms); both embedded as binary data (allowlist). Sizes 11, 12, 14, 16, 20 px at
100 % scaling. Spacing on a 4 px grid. Corner radius 3 px. No gradients, glows or drop shadows in the
shell; elevation is shown by `bg` steps and `line`.

## 4. Shell

### 4.1 Top bar and global live alert bar (M5-17 rework, three zones aligned to strip grid)

An optional full-width **global alert bar** (`state.live` fill, suppressed when no mic is live) sits directly above the top bar displaying `MIC ON` on the left and Monitor (`MON`) / Headphone (`HP`) live or `off` state labels on the right.

Directly below, the TopBar lays out three strict zones on the 4 px token grid aligned with the channel strip pitch (resolving P1..P8 of the 2026-12-13 review):

| Zone | Content |
|---|---|
| Left (Show control) | Plain non-button `DSD Mixer` mark (or subtle menu/about label, P8); **preset keys** `SINGING`, `CHAT`, `NARRATOR`, `RADIO` plus user modes rendered as equal-width uppercase keys in the strip typeface (`fixes P1, P2`). Active preset = lit key (`accent` fill + `text.on_accent` + bottom active bar + modified dot when dirty), never a different shape (`fixes P3`). Followed by `PRESET LIST` key (`fixes P5`), showing scope, transition time, and parameter change preview before recall (`OPEN-Q-3` until full diff endpoint exists over DSDCP v2). |
| Centre (Live state & monitor) | Global live indicator (`ON AIR` / `MIC LIVE` lit in `state.live`) and large `HH:MM:SS` mono clock (with second-tick dots/beat in desktop shell), active Monitor mix label (`MON ...`, from stream/personal monitor clarity), and an amber/red **Echo Risk** pill whenever an unmuted `MainMic` channel routes to a monitored output (`fixes P7`). Rule: **Mic Live** = a channel with `MainMic` role (or Channel 1 fallback if roles are unset) that is unmuted (`!mute`), output enabled (`on`), and open (`fader > -59.0 dB`). (`OPEN-Q-2`: external OBS live status couples here in M7-08.) |
| Right (System & navigation) | Right-aligned labelled mono readouts (`RATE 48 kHz`, `BUFFER 128 smp`, `LATENCY ... ms`, `DSP ... %` with a mini load bar) plus one small circular `DEVICE` status lamp (`state.ok` lamp only when healthy, `state.warn` on threshold crossed, `state.alarm` on xrun/device loss — never a green-on-green box or orange healthy text, `fixes P3, P6`). Followed by uniform secondary navigation keys: `DEVICE`, `ROUTING`, `REMOTE <n>`, `SESSION` (`SAVE .DSD` / `LOAD .DSD` live inside `SESSION`, `fixes P4`), and `MORE` overflow. |

At 1280 logical px width nothing overlaps (`G-UI-6`): low-priority secondary keys collapse into `MORE` in a fixed right-to-left order. Surrounding console pages (routing, device, remote, session, preset list, EQ/DYN editors) adopt the same DHD-inspired visual language: dark shell panels (`bg.panel`), slate key grids (`surface.key`), uppercase section headings with a thin coloured state rule, and colour used strictly for state. No DHD logos, product names, or copied graphics are included.

### 4.2 Channel area and surrounding mix controls (stream-mixer study 5.4)

Bank selector (`Ch 1-8`, `Ch 9-16`, `Ch 17-24`, `Ch 25-32`, `Groups`, `VCAs`, `Aux`, `Matrix`, `Outputs`, `Master/Mon`) and scrolling that snaps to strip edges; no strip is ever drawn cut in half at rest. Horizontal scroll by wheel only over the scrollbar or with Shift.

Outside the frozen channel strip, surrounding controls adopt verified principles from streaming/broadcast mixer studies (`docs/phases/M5-17-owner-brief-2026-12-13.md` section 5.4, principles only, no third-party brands/icons):

- **Mix selector / Sends-on-fader**: A selector bar in the bus/master surrounding area switches what channel faders edit: `MAIN` (`ch.<N>.fader`), followed by each output mix (`OUT 1..M` mapped to real engine sends `out.<O>.send.ch.<N>.level`). Per-channel sends to `Aux` (`aux.1..8`) and `Group` (`grp.1..4`) buses are marked `OPEN-Q-1` (controls disabled with tooltip until exposed in `ParamStore`; never faked per R-02).
- **Monitor vs Stream clarity**: TopBar and Monitor panels display which mix is monitored (`mon.source_kind` / `mon.source_index`, `out.<O>.monitor`) and raise an Echo Risk warning when an unmuted live microphone is routed back into an active operator monitor bus (`out.<O>.send.ch.<C>.enabled` or `ch.<C>.dm`).
- **Meter mode switch**: A `PEAK` / `BROADCAST (M6-02)` switch lives in the surrounding UI. Strip meters keep their frozen geometry and look; engine ITU/IEC PPM ballistics are owned by `M6-02` (`OPEN-Q-4`: until M6-02 lands, the client toggle switches Peak vs RMS/Hold display cleanly without faking broadcast PPM ballistics).
- **Assign by drag**: In Detailed / Routing views, dragging a source item onto a channel header or routing cell runs `source.assign` or `route.set` with a 1-step client undo revert (`OPEN-Q-4`: engine-wide multi-step Undo belongs to `M6-08`).

### 4.3 Output section

Output strips keep their console-metal look; labels say what each output is (no "MASTER BUS" on a
plain output); the full device name, sample rate and FIFO state are in the tooltip; the same physical
device is listed once in device menus (fixes UI audit H12); meters gain the dB scale and the meter
mode of SPEC_BROADCAST 4.3; limiter gain reduction shown next to each output meter.

### 4.4 Status bar

Sample rate, block size, backend, latency per path on hover, remote server state (port, TLS, clients),
OBS and VTS connection, event log ticker; click opens the event log panel.

### 4.5 Keyboard

Command palette (`Ctrl+K`) listing every action; shortcuts: `Ctrl+S` save, `Ctrl+O` open, `Ctrl+Z` /
`Ctrl+Y` undo/redo, `Ctrl+1..9` presets, `Ctrl+L` surface lock, `F2` rename the selected channel,
`Space` talkback (momentary, only when the setting allows). Full keyboard focus order in panels, visible
focus ring (2 px `accent`).

## 5. Panels (replace modal dialogs)

One side panel host on the right, tabbed, resizable, detachable into its own window (for a second
monitor). Panels never block the mixer (fixes COMPATIBILITY H8). Dialogs are clamped to the monitor
work area (fixes H5).

| Id | Panel | Must have |
|---|---|---|
| 5.1 | Routing | Dark-token grouped matrix (section 5.3 target): **Matrix presets header** with chooser, prev/next steps, rename, `+ Add Preset` (backed by routing-scoped `PresetManager` presets and `.dsdroute` v1.2 import per R-13, recalled via atomic `< 10 ms` batch off the message thread). **Grouped axes with counts**: `SOURCES (N)` rows on left, rotated vertical `DESTINATIONS (M)` headers across top, `Expand All` / `Collapse All`, collapsible folder trees whose collapsed rows summarize child state. **Vector crosspoints**: checkmark = routed, filled dot = partially routed collapsed group, blank = unrouted; click toggles route or opens cell `level`/`PRE`/`pan` editor; drag source to channel/matrix cell to assign. **Focus crosshair**: hovered/selected cell lights full row and column (`surface.crosshair`) and fills cell (`accent`). **Destination header warnings**: vector `[!]` warning badge (`state.warn`/`state.alarm`) when output device is offline/unavailable, muted with live sends, or monitor receives live `MainMic` (echo risk). Search/filter and modified indicator. |
| 5.2 | Presets | large buttons per preset, active and modified state, store with overwrite confirmation, scope and transition per preset, recall-safe per channel and parameter, OBS and VTS mapping tables, last 20 recall times |
| 5.3 | Loudness | EBU Mode per bus (bars against target, LRA, TP max, state running/paused/gated), 10-minute history, target per bus, reset, log |
| 5.4 | Ducking | targets by channel name, trigger by level or voice activity, live gain reduction per target, empty rules collapsed |
| 5.5 | Remote | interface choice, QR pairing, TLS state and fingerprint, paired devices with roles, failed attempts log; text names no specific phone model |
| 5.6 | Plugins | per channel rack with dedicated editors for built-in processors (EQ curve, GR meters), instruments filtered out of the effect menu (shown under "Instruments" only if enabled), remove with undo, A/B |
| 5.7 | Performance | user view (DSD load, xruns, latency per path, recall histogram) and a developer view behind a toggle (workers, policy, raw timings); labels refresh on every source change (fixes H6); PDC moves to Audio settings |
| 5.8 | Audio | backend (WASAPI shared, exclusive, ASIO, DSD Virtual Device), device per role, block size with the 10 ms recall warning, measured latency, secondary devices with drift and FIFO state |
| 5.9 | Analyzer | RTA, correlation, goniometer on a chosen bus |
| 5.10 | Event log | timestamped events, filter, export |
| 5.11 | Recording | tracks, formats, replay buffer, markers |

## 6. Tray

| Id | Rule |
|---|---|
| TR-1 | First time the window is closed to the tray, a Windows notification says DSD Mixer keeps running and how to exit. |
| TR-0 | The tray icon belongs to the engine process, so it stays while the UI process is closed, restarting or crashed. Its menu adds: Open UI / Restart UI, and a remote-only mode indicator (ARCHITECTURE 12.4). |
| TR-2 | Single left click opens or focuses the window (Windows convention); double click does the same. |
| TR-3 | Tooltip shows state: active preset, LIVE/REC, remote clients, DSP load (updated every 2 s). |
| TR-4 | Right-click menu: Open; Presets submenu (four modes and user presets, active ticked); Mute main mic; BRB; Talkback; Record start/stop; Remote server start/stop with state; Minimize to tray on close; Exit. |
| TR-5 | Exit while LIVE, recording, or with remote clients connected asks for confirmation. |
| TR-6 | The tray icon reflects alarm state (normal, warning, alarm) with three icon variants, no animation. |

## 7. First run and states

- First-run wizard: pick the main mic, check its level (target -18 dBFS RMS speaking), pick the
  stream output or the DSD virtual device, pick a platform loudness target, create the four modes.
- Empty states say what to do ("Choose a source" instead of 16 strips of "None" with no hint).
- Error states for device lost, plugin crash, port in use, each with the action to fix.
- Windows title bar follows the dark shell (`DWMWA_USE_IMMERSIVE_DARK_MODE`); per-monitor DPI v2.
- Default block size 128 samples (ARCHITECTURE 9.3).

## 8. Snapshot gate

| Gate | Rule |
|---|---|
| G-UI-1 | No colour literal (`Colour(0x`, `Colours::` in C++; `Color::rgb`, `rgb(`, hex colour strings in Rust) outside the generated token files and the frozen strip files; checked by `tools/ci.ps1`. |
| G-UI-2 | `--snapshot=<folder>` (JUCE UI) and `dsd-mixer-ui --snapshot=<folder> --state=<fixture.json>` (Rust UI, rendered from a recorded state dump without an engine) render: main view, every panel, the tray menu, the Audio panel, the plugin editors, the first-run wizard, at 100 %, 150 % and 200 % scaling and at 1280, 1920 and 2560 logical px widths. In JUCE `--snapshot` mode, audio I/O uses a fixed deterministic device state (`Reference Audio`, `Reference Input (Ch 1-2)`, `Reference Output (Ch 1-2)`, `48000 Hz`, `128` samples) so rendered baselines never depend on the host Windows default audio device. |
| G-UI-3 | Snapshots are compared with approved baselines in `Tests/ui-baselines/`; a difference needs new baselines approved by the owner in the milestone review. |
| G-UI-4 | JUCE UI: the channel strip crop is pixel-identical to its baseline except in tasks allowed by section 2. Rust UI: geometry dump equal to `strip_geometry.toml` within 1 logical px across the entire strip, and SSIM >= 0.99 per strip crop against the JUCE baseline (masking out ONLY the display panel rectangle per the 2026-12-13 ADR-0008 amendment). |
| G-UI-7 | Rust UI: `cargo fmt --check`, `cargo clippy -- -D warnings`, `cargo test`, `cargo deny check licenses` pass. |
| G-UI-8 | Process model: killing `dsd-mixer-ui.exe` during a render drops no audio block, keeps network remotes connected, and the UI is back within 2 s (ARCHITECTURE 12.4). |
| G-UI-5 | Automated contrast check: text tokens against their backgrounds >= 4.5:1 (WCAG 2.2 AA). |
| G-UI-6 | Automated overlap check: no two text bounds intersect at any size of G-UI-2. |

## 9. Anti-slop criteria (checked in review)

No decorative gradients, glows, glassmorphism or drop shadows in the shell. No emoji or pictographs.
One accent colour; every other colour means a state. Text says what a thing is, not marketing
("Remote control", not "Control Surface - Server & Pairing for Samsung Galaxy A9"). No developer
jargon in the user view ("[MEASURED: Win32 GetProcessTimes()]" belongs in the developer view). Numbers
right-aligned in the mono face with units. Disabled controls look disabled.

## 10. Web client (Wireless mode, DHD TX2 language)

Remote control over DSDCP v2 (`wss://` or `ws://` with QR/one-time-code/PIN/256-bit `deviceToken` pairing, `SPEC_CONTROL_PROTOCOLS` 4.2) styled strictly from `WebClient/tokens.css` (generated from `tokens.toml`). No third-party logos, names, or screenshots; `>= 44 px` touch targets across phone (`390x844`) and tablet (`1024x768`).

- **Default Simple view** (Standard/Simple console language):
  - Global full-width `MIC ON` alert bar at top when a mic is live, with `MON` / `HP` status at right.
  - Equal-width uppercase lit preset keys (`SINGING`, `CHAT`, `NARRATOR`, `RADIO`) + `PRESET LIST`.
  - Channel strip columns: slate source-name key with live red underline when live, fader track with `+12..-inf` dB scale, stereo meter (`20 Hz`), `PFL` cue key, `GAIN`/`EQ`/`DYN` chips lit only when active, and bottom `ON` key (`state.live` fill when unmuted/active, `surface.key` when muted/off).
  - Right-hand broadcast block: `ON AIR` / `MIC LIVE` block, `HH:MM:SS` mono clock with second indicator, mix selector (`MAIN`, `OUT 1..M` sends-on-fader), Echo Risk badge, meter mode switch (`PEAK` / `RMS-HOLD`), and tall stereo `PGM / MASTER` meter with dB scale.
- **Detailed mode option** (persisted in `localStorage` and `?mode=detailed`):
  - Adds right-hand page tabs `CHANNEL`, `SOURCES`, `EQ / DYN`, `BUS`, `ROUTING`.
  - **CHANNEL / SOURCES**: per-channel input controls (`gain` `-20..+20 dB`, `pan`, `phase`, `mono`, `hpf.on/freq/slope`, `pad`, `delay`), `source.list`/`source.assign` selector with drag-to-channel assignment, and explicit disabled `48V PHANTOM (OPEN-Q-4)` (`5010` / unsupported by engine — never faked per R-02).
  - **EQ / DYN overlay**: dark overlay with interactive rotary vector ring readouts (`value inside ring`) and per-stage controls backed live by `ch.<N>.{gate,eq,comp}.*` in `ParamStore`.
  - **BUS**: full banked bus faders & mutes (`Groups`, `VCAs`, `Aux`, `Matrix`, `Outputs`, `Master/Monitor`).
  - **ROUTING**: the dark-token grouped Routing Matrix of section 5.1 (presets, `SOURCES (N)`/`DESTINATIONS (M)` with counts & collapse/expand folders, check/dot/empty crosspoints, crosshair, destination warnings, cell level/PRE/pan editor).
- **Button Deck** (Producer view): uppercase section headings with thin coloured rules (`SHOW MODES`, `MIX / CHANNELS`, `BROADCAST`), equal-size slate grid keys, short coloured bottom state bars (`state.ok`, `state.yellow`, `state.info`, `state.live_bright`), active group outline, and `>= 44 px` touch targets.
- Unsupported actions (`BRB (M7-13)`, `TALKBACK (M6-04)`, `REC (M6-07)`, `48V PHANTOM`) return or report explicit owning-task `OPEN-Q` / `5010 NotImplemented` status cleanly (`R-02`).

Snapshots at tablet (`1024x768`) and phone (`390x844`) for Simple, Detailed, and Button Deck views live under `docs/phases/snapshots/M5-17/`.
