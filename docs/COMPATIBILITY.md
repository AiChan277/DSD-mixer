# DSD Mixer v1.2 compatibility and known defects

| Field | Value |
|---|---|
| Document ID | DSDM-COMPAT-001 |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Basis | `main` at 7444aca (v1.2.0); hands-on test of a fresh Release build on 2026-12-12 |
| Status | Normative list of defects to fix and formats to keep loading |
| Licence | MIT |

Line numbers refer to 7444aca. Findings marked **(verify)** come from reading code; the fixing task
first writes a failing test that proves them. The fixing task for each item is in [`../TASKS.md`](../TASKS.md).

## 1. Defects found in code

| Id | Defect | Location | Effect | Severity | Task |
|---|---|---|---|---|---|
| B1 | Changing an output device resets `outputSink` (a `unique_ptr`) on the UI thread while the audio thread calls `outputSink->writeBlock` | `Source/Output/OutputBus.cpp:13`, `Source/UI/OutputBayStrip.cpp:196-219` | use-after-free, crash on air **(verify)** | Critical | M1-01 |
| B2 | A muted output stops writing to its secondary device sink | `Source/Output/OutputBus.cpp:81` | FIFO underrun, drift tracker loses lock, latency jump on unmute **(verify)** | High | M1-02 |
| B3 | Remote: plaintext WebSocket bound to `0.0.0.0`, PIN compared with `==`, no lockout, empty PIN means no authentication | `Source/Control/ClientManager.cpp:21-26` | anyone on the LAN can brute-force 10^6 PINs and control the mixer | High | M1-07 |
| B4 | PAD, polarity, mono and HPF on/off switch per sample without a ramp | `Source/Channel/AudioChannel.cpp:140-170` | audible clicks on stream, also during scene recall | High | M1-03 |
| B5 | The input source is taken with `try_lock`; while the UI holds `sourceMutex` the block is silent; `prepare()` allocates inside the lock | `Source/Channel/AudioChannel.cpp:132` | one-block dropouts | Medium | M1-06 |
| B6 | Gain smoothing is exponential with tau 15 ms: about 75 ms to settle and never exact | `Source/DSP/GainProcessor.h:29` | presets under 10 ms impossible; remote faders feel slow | Medium | M1-04 |
| B7 | Gain and fader values at or below -60 dB jump to 0 (discontinuity); no real minus infinity | `Source/DSP/GainProcessor.h:16`, `Source/Audio/AudioTypes.h` | fades drop off at the tail | Medium | M1-05 |
| B8 | Meter "RMS" is computed per block (depends on the buffer size); peak hold decays linearly in amplitude; no standard ballistics | `Source/DSP/MeterProcessor.cpp` | readings differ at 64 and 512 samples; not comparable with any standard meter | Medium | M1-08 |
| B9 | Remote commands run through `MessageManager::callAsync` | `Source/Control/ControlServer.cpp:307` | command latency depends on UI load; tens of ms of jitter | Medium | M3-03 |
| B10 | Session restore matches app-capture sources by name only at load; an app started later never reconnects | `Source/Session/SessionManager.cpp:215-245` | after a reboot Discord or a game opened later is missing from the mix | Medium | M1-09 |
| B11 | Reported latency equals the block size only | `Source/Audio/AudioEngine.cpp` (`getEstimatedOutputLatencyMs`) | ignores device buffers, FIFOs, look-ahead, PDC | Low | M4-03 |
| B12 | Code and README claim ITU-R BS.1770-4; the current edition is BS.1770-5 (2023-11) | `Source/DSP/LoudnessMeter.h:11`, `README.md` | outdated compliance claim | Low | M6-01 |

## 2. Defects found by using the app (2026-12-12)

| Id | Defect | How to reproduce | Cause | Task |
|---|---|---|---|---|
| H1 | "Sine Wave (1 kHz)" source is silent; Pink Noise works | CH 01 source menu, Test Tone Generators, Sine Wave | `Source/UI/ChannelStrip.cpp:281` creates `SineInputSource` without `setEnabled(true)`; default `isEnabled{false}` in `Source/Audio/AudioInputSource.h:129`. The session loader (`SessionManager.cpp:208`) enables it, the menu does not | M0-04 |
| H2 | The mouse wheel over the strips moves faders instead of scrolling; one scroll set CH 07 to -7.4 dB | hover the fader area, scroll | JUCE sliders take wheel events by default | M0-05 |
| H3 | Gain goes past its printed scale: a short drag reaches +22.3 dB on a knob labelled to +20 | drag the GAIN knob up about 40 px | slider range (-60 to +24 dB) differs from the label; drag sensitivity too high | M1-11 |
| H4 | Clipping is invisible on the strip: Stage Meters record "CLIP RECORDED" at stages B, C, D while the strip meter (stage A, raw input) stays green | raise gain to +22 dB, open Stage Meters | strip meter taps before gain | M1-11 |
| H5 | Audio Device, Routing Matrix, Stage Meters and Remote dialogs open with the title bar above the top of the screen when the main window is maximized; only Esc closes them | maximize, open the dialog | dialog position not clamped to the monitor work area | M0-06 |
| H6 | Performance Monitor shows a stale capture path ("Sine Generator" after switching to Pink Noise) | change a source, open Perf Monitor | label not refreshed on source change | M0-07 |
| H7 | Integrated loudness never goes stale: OUT 3 keeps showing -38.0 LUFS after its route is removed, with no indication | route to OUT 3 briefly, remove, open Loudness | integration runs on with no gate state shown | M6-01 |
| H8 | Scenes, Auto-Ducking and Loudness dialogs are modal: faders cannot be moved while they are open | open the dialog, try a fader | modal `DialogWindow` | M5-08 |

The UX findings of the same test (plugin menu mixing instruments, generic built-in editors, duplicated
device names, missing shortcuts, tray behaviour) are requirements in
[`SPEC_UI_REWORK.md`](SPEC_UI_REWORK.md); the evidence is in
[`proposals/DSD-MIXER-V2-UI-AUDIT.md`](proposals/DSD-MIXER-V2-UI-AUDIT.md) section 7.

## 3. Design issues

| Id | Issue | Direction | Task |
|---|---|---|---|
| D1 | `MasterBus`, `BusManager` (4 submixes) and `MasterStrip` are prepared but never in the signal path; `MainView` does not use `MasterStrip` | remove; replaced by graph nodes | M1-10 |
| D2 | `RouteMatrixCell::sendPan` is stored, serialized and has a DSDCP command (`route.pan`) but `RoutingEngine` ignores it | implement in the graph (aux sends with pan) | M2-03 |
| D3 | Routing is fixed at 16 channels to 4 stereo outputs with `*_LEVEL1` constants | typed graph | M2-01 |
| D4 | Scenes: 8 slots parsed from `juce::var` on the message thread one parameter at a time; plugin parameters not included; no recall-safe, no transition time | snapshot engine | M3-01 |
| D5 | PFL replaces the whole monitor bus; no AFL, PFL dim or talkback | monitor section | M6-04 |
| D6 | Solo is a global solo-in-place that cuts programme routes | solo goes to monitor only; SIP optional behind a lock | M6-04 |
| D7 | HPF fixed at 80 Hz, 12 dB/oct | variable 20-400 Hz, 12/18/24 dB/oct | M2-05 |
| D8 | Built-in EQ: 1 low shelf, 2 mids, 1 high shelf; no dynamic EQ or de-esser; compressor without sidechain or look-ahead | creator vocal chain | M7-01 |
| D9 | 181 hard-coded colours in `Source/UI/*.cpp` although `DSD_UI_DESIGN_SYSTEM.md` exists | tokens only, CI grep gate | M5-01 |
| D10 | The local repository root holds about 150 debug PNG crops, `hs_err_pid*.log`, `replay_pid*.log`, `*.obj` (ignored or untracked) | move to `tools/snapshots/` or delete, after the owner confirms | M0-01 |

## 4. Gaps against the v2 goal

Each gap is a feature owned by a spec; this table only links them.

| Id | Gap | Owner |
|---|---|---|
| G1 | No ASIO; secondary devices shared-mode only | ARCHITECTURE 8, ADR-0004 |
| G2 | No LRA, loudness log, EBU Mode, per-channel loudness | SPEC_BROADCAST 3 |
| G3 | No mix-minus | SPEC_BROADCAST 5 |
| G4 | No talkback, oscillator, slate | SPEC_BROADCAST 6 |
| G5 | No broadcast delay | SPEC_BROADCAST 7 |
| G6 | No recording | SPEC_BROADCAST 9 |
| G7 | No per-channel delay for lip-sync | SPEC_CREATOR 7 |
| G8 | No noise suppression, de-esser, pitch correction, harmonizer, voice changer | SPEC_CREATOR 2 to 4 |
| G9 | No OBS, VTube Studio, Companion / Stream Deck, MIDI | SPEC_CONTROL_PROTOCOLS 6 to 8, SPEC_CREATOR 9 |
| G10 | No OSC, AES70, NMOS IS-12, Ember+ | SPEC_CONTROL_PROTOCOLS 5, 9 |
| G11 | No audio over IP | SPEC_BROADCAST 11 |
| G12 | Remote cannot control scenes, plugins, sources, loudness, limiter, ducking | SPEC_CONTROL_PROTOCOLS 4 |
| G13 | No undo, A/B, surface lock | SPEC_BROADCAST 10 |
| G14 | No dead-air or device-lost alarm | SPEC_BROADCAST 8 |

## 5. Formats that must keep loading

| Format | Written by v1.2 | v2 rule |
|---|---|---|
| Session `.dsd` | `SessionManager` (channels, outputs, routing matrix, plugin states, app capture names) | loads through `SessionMigrator`: 16 channels and 4 outputs become graph nodes with identical routing, levels and plugin state; test fixture `Tests/fixtures/v1_2_session.dsd` must render the same output (within 1e-6 after ramps settle) |
| `scenes.json` | `SceneManager` (8 slots) | migrated to presets on first start; original kept as `scenes.v1.json` |
| `RoutingPresets/*.dsdroute` | Routing Matrix preset files | imported as routing-only presets |
| DSDCP v1 | WebSocket JSON, methods in `Source/Control/DSDCPTypes.h` | still accepted on the same port next to v2 (SPEC_CONTROL_PROTOCOLS 4.1) until the owner retires it |
| Settings | `AppSettings` properties (`remoteServerPort`, `minimizeToTray`, `captureLatencyMode`) in `%APPDATA%\DSDMixer\DSDMixer.settings` | read as is; explicit `audioDeviceSetup` XML persistence and fresh-install block-size selection follow ARCHITECTURE sections 9.3 and 10 (missing setup selects 128 samples or smallest supported `>= 128`; existing `audioDeviceSetup` is kept verbatim); a PIN that fails the v2 rules forces a new PIN at start |
