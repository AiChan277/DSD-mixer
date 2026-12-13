# DSD Mixer v2 Architecture

| Field | Value |
|---|---|
| Document ID | DSDM-ARCH-001 |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Scope

This document owns the engine design of v2: threads, queues, the signal graph, the parameter store,
the snapshot mechanism, audio backends, latency and performance targets, persistence. Feature
behaviour lives in the SPEC documents (map: [`README.md`](README.md)).

## 2. Baseline: v1.2 as built

| Part | v1.2 | Keep, change or replace in v2 |
|---|---|---|
| Stack | JUCE 8 (8.0.6), C++20, CMake + Ninja + MSVC, IXWebSocket | Keep |
| Device I/O | WASAPI via JUCE `AudioDeviceManager`; primary device may use Windows Audio, Exclusive or Low Latency; secondary output devices forced to shared mode (`MultiDeviceManager.cpp:515`); `JUCE_ASIO=0` | Extend (section 8, ADR-0004) |
| Drift between devices | `AdaptiveResamplingFifo` per secondary device | Keep |
| DSP parallelism | `DSPScheduler`, worker pool with MMCSS "Pro Audio", Win32 events (C++20 `atomic::wait` lost wake-ups on this toolchain) | Keep; schedule graph nodes instead of channels |
| Channel | `AudioChannel`: source, polarity/mono, gain, HPF 80 Hz, plugin rack, pan, fader, mute, ON/OFF | Becomes a Channel node (section 5) |
| Plugin rack | RCU active list, crossfaded bypass | Keep inside Channel/Bus nodes |
| Routing | 16 channels x 4 stereo outputs, constants `*_LEVEL1` | Replace with the graph |
| Master / submix | `MasterBus`, `BusManager`, `MasterStrip` exist but are not in the signal path | Remove; replaced by graph Bus nodes (task M1-10) |
| Loudness / limiter | `LoudnessMeter` (BS.1770 M/S/I/TP), `TruePeakLimiter` (4x, 1.5 ms look-ahead) | Keep; extend per SPEC_BROADCAST |
| Scenes | 8 slots of `juce::var` applied on the message thread | Replace with section 7 |
| Remote | DSDCP v1 over WebSocket, commands applied via `MessageManager::callAsync` | Replace with section 4 command path |

The known defects of v1.2 are owned by [`COMPATIBILITY.md`](COMPATIBILITY.md).

## 3. Real-time rules

| Id | Rule |
|---|---|
| RT-1 | Audio-thread and DSP-worker code never allocates, frees, locks a mutex, waits on a condition, does I/O, logs, or calls into the message thread. |
| RT-2 | Shared structures are published by pointer swap (RCU): the writer builds a new immutable object off the audio thread, swaps an atomic pointer, and frees the old object only after the audio thread has passed an epoch boundary (`EpochReclaimer`, section 4). |
| RT-3 | Every value change that is audible is ramped: gains linear over the parameter's ramp time; switches (PAD, polarity, mono, HPF on/off, ON/OFF, mute, source change, route on/off) crossfade over 3 ms (2 to 5 ms permitted; 3 ms default for switches). No hard per-sample switching. Click metric: on a 1 kHz -6 dBFS sine at 48 kHz, the maximum absolute sample-to-sample difference across any transition must remain strictly below 1.5x the steady-state maximum. |
| RT-4 | No block-size dependence in results: meters, ramps, delays and ballistics are defined in seconds and produce the same values at 64, 128, 256 and 512 samples (test required). |
| RT-5 | Silence is still written: a muted or empty output keeps feeding its device sink so FIFOs and drift tracking stay stable. |
| RT-6 | Queues into the audio thread are bounded SPSC or MPSC rings with a fixed capacity; overflow is counted and reported, never blocks. |
| RT-7 | Third-party plugins are called only from the audio or DSP worker threads they were prepared on; their editors only from the message thread. |

## 4. Threads and queues

| Thread | Owns | Talks to the engine through |
|---|---|---|
| Message (UI) | JUCE components, dialogs, panels, file I/O, plugin editors | `ParamStore` writes (section 6), `GraphCompiler` publish, `SnapshotQueue` |
| Audio callback (primary device) | block clock, executes the compiled plan, applies queued commands at block start | reads `ParamStore`, `CommandRing`, current `ExecutionPlan` pointer |
| DSP workers (MMCSS "Pro Audio") | parallel node execution inside one block | per-block job list from the plan; Win32 events |
| Secondary device threads | write/read `AdaptiveResamplingFifo` per device | FIFO only |
| App capture threads | per-process loopback capture (`WindowAudioCapture`) | lock-free FIFO per source |
| Network (one per protocol server) | WebSocket (DSDCP), OSC UDP/TCP, OBS / VTS clients | parse and validate, then `CommandRing` (never the message thread) |
| Telemetry | meters, loudness, timing histograms to UI and remote at a fixed rate | `MeterBlock` triple buffers written by the audio thread |
| Recorder | disk writes for SPEC_BROADCAST recording | lock-free ring from the audio thread |

Queue types:

| Queue | Producer -> consumer | Payload |
|---|---|---|
| `CommandRing` | network and message threads -> audio thread (MPSC, capacity 4096) | `{seq, source, paramId, value, rampMs}` or `{seq, snapshotPtr}` |
| `SnapshotQueue` | message/network -> audio (part of `CommandRing`) | pointer to a compiled snapshot (section 7) |
| `EventRing` | audio -> telemetry (SPSC) | applied-command acknowledgements with sample timestamps, xruns, alarms |
| `EpochReclaimer` | audio publishes epoch; message thread frees retired objects | retired plans, snapshots, sinks, sources |

## 5. Signal graph

### 5.1 Node types

| Node | Inputs | Function |
|---|---|---|
| Source | device input pair, app capture, file player, generator, virtual device endpoint | produces a stereo (or N-channel) block |
| Channel | one Source | polarity, mono, trim/gain, HPF (variable, SPEC_BROADCAST 4.1), insert rack, delay (0-500 ms), pan/balance, fader, mute, ON/OFF; pre- and post-fader taps |
| Group | Channel/Aux outputs | summing bus with rack, fader, mute; feeds Master or Matrix |
| VCA | none (control only) | scales member faders in the parameter domain, no audio |
| Aux | sends (pre/post, with pan) from Channels/Groups | monitor mixes, IFB, effects returns |
| MixMinus | Master minus one or more named sources | guest returns (SPEC_BROADCAST 5) |
| Master | Groups and direct Channel routes | programme bus with rack, limiter, loudness |
| Matrix | any bus | final output mixes (stream, record, monitor) |
| Monitor | PFL/AFL bus, chosen source, talkback | the monitor section (SPEC_BROADCAST 6) |
| Output | any bus | device sink, recorder, virtual device, network audio |

Default sizes (configurable in the session, owner decision D-4 in STATUS): 32 channels, 4 groups,
8 aux, 4 VCA, 1 master, 8 matrix/outputs. v1.2 sessions map onto 16 channels and 4 outputs
(COMPATIBILITY section 5).

### 5.2 Compilation

`GraphCompiler` runs on the message thread. It validates the graph (no cycles, every node reachable,
channel counts match), orders nodes topologically, groups independent nodes into parallel stages for
the DSP workers, computes plugin delay compensation per path, and emits an immutable
`ExecutionPlan`. The plan is published with RT-2. Structural changes (adding a bus, changing a
source type) therefore never stall audio; value changes never recompile.

### 5.3 Channel processing order

```
Source -> [crossfade on source change] -> polarity -> mono sum -> trim/gain -> HPF
       -> insert rack (built-in vocal chain, VST3) -> delay -> pre-fader tap (PFL, pre sends)
       -> fader (VCA applied) -> mute/ON-OFF (ramped) -> pan -> post-fader tap (AFL, post sends, routes)
```

Meters tap at: raw input, post-gain, post-rack, post-fader (the four v1 stages A to D, plus bus meters).

## 6. Parameter store

| Rule | Detail |
|---|---|
| P-1 | Every controllable value has a stable string id and a dense integer index: `ch.3.fader`, `ch.3.eq.band2.gain`, `aux.2.send.ch.7.level`, `out.1.limiter.ceiling`. The id grammar is in SPEC_CONTROL_PROTOCOLS section 3. |
| P-2 | Each parameter has: type (float, bool, enum, int), range, default, unit, taper (for faders: SPEC_BROADCAST 4.2), ramp time default, recall class (`mix`, `processing`, `routing`, `system`; used by recall scope). |
| P-3 | Values live in a flat array of atomics; the audio thread reads them at block start and ramps toward them. Writers are the message thread (UI), the command ring (network), the snapshot engine and automation. |
| P-4 | Every write carries a source tag and sequence number; listeners (UI, remote clients, undo) are notified from the telemetry thread, coalesced at 60 Hz. |
| P-5 | Built-in processors expose all their parameters in the store. Third-party plugin parameters are mirrored on demand (when a snapshot or a remote client refers to them). |

## 7. Snapshot engine (mechanism)

Policy (what a preset contains, recall-safe, built-in modes) is owned by
[`SPEC_PRESET_SWITCHER.md`](SPEC_PRESET_SWITCHER.md). The mechanism is:

1. **Compile** (message or network thread): a preset becomes a `CompiledSnapshot`: a sorted array of
   `{paramIndex, targetValue, rampSamples}` after applying the global and per-channel recall-safe
   masks and the scope; routing changes become a prebuilt `ExecutionPlan` delta if the topology
   changes, otherwise plain parameter writes.
2. **Enqueue**: push the pointer and a sequence number into `CommandRing`. Duplicate sequence numbers
   from the same client are dropped.
3. **Apply** (audio thread, at the start of the next block): write all targets in one pass, start
   ramps (linear, default 3 ms, range 0 to 10 ms), swap the plan pointer if needed, post an
   acknowledgement with the sample position of the first changed sample to `EventRing`.
4. **Third-party plugin state** that cannot change within the budget: dual-instance crossfade if the
   plugin is marked for it, otherwise best effort and reported in the acknowledgement (owner decision
   D-3 in STATUS).
5. **Measure**: recall time = (first changed output sample time) - (network receive timestamp),
   using QPC on both sides and the device clock position; histogram in telemetry.

## 8. Audio backends and clocks

| Backend | v2 | Notes |
|---|---|---|
| WASAPI shared | yes | default; `IAudioClient3` low-latency period (`Windows Audio (Low Latency Mode)`) supported for primary and secondary bridges where driver supports it |
| WASAPI exclusive | yes, primary and secondary | per device choice (`Windows Audio (Exclusive Mode)`); secondary bridges negotiate matching sample rate + preferred buffer period with optional Shared fallback |
| ASIO | yes, primary only | ADR-0004: Steinberg ASIO SDK under its proprietary licence, never the GPL option |
| DSD Virtual Device | yes | SPEC_VIRTUAL_DEVICE; clocked by the engine |

The primary device clocks the engine. Secondary devices and app captures go through
`AdaptiveResamplingFifo` (unchanged across shared, `IAudioClient3` low-latency, and exclusive modes).
The engine reports its full latency per path (section 9.2).

## 9. Latency and performance

### 9.1 Preset recall budget (48 kHz, 256 samples = 5.33 ms)

| Stage | Budget |
|---|---|
| LAN delivery (UDP/OSC or WebSocket) | < 1 ms |
| Parse and validate on the network thread | < 0.2 ms |
| Wait for the next block start (worst case) | <= 5.33 ms |
| Ramp (default) | 3 ms |
| **Total worst case** | **< 9.6 ms** |

The 10 ms guarantee holds only for block sizes <= 256 at 48 kHz (<= 5.33 ms). The UI warns when the
block size or a ramp time makes the guarantee impossible.

### 9.2 Latency accounting

Reported per path, in samples and ms: device input latency + capture FIFO + block + plugin latency +
PDC + limiter look-ahead + output FIFO (secondary devices) + device output latency. Shown in the top
bar and sent to remote clients (SPEC_CONTROL_PROTOCOLS section 4.6).

### 9.3 Targets (measured on the owner's laptop, 48 kHz)

| Metric | Target |
|---|---|
| Preset recall, network to first changed sample | p99 < 10 ms at 256 samples |
| Remote fader command to audio | p99 < 10 ms at 256 samples |
| DSP load, 32 channels with built-in vocal chain on 4, 8 aux, at 128 samples | < 35 % of block time on the DSP workers |
| Xruns in a 60-minute soak at 128 samples | 0 |
| Default block size | 128 samples (v1.2 inherits the Windows default of 480) |
| Monitoring round trip, ASIO or exclusive, 64 samples | < 6 ms measured with loopback (`LoopbackLatencyMeasurer`, CLI `--measure-loopback`) |
| UI frame time on the main view | < 16 ms at 60 Hz |
| Cold start to audio | < 2 s without plugin scan |

Round-trip verification (`--measure-loopback` / `LoopbackLatencyMeasurer`) sweeps WASAPI Shared,
WASAPI Low Latency (`IAudioClient3`), WASAPI Exclusive, and ASIO (when compiled with Steinberg ASIO
SDK) at 64, 128, and 256 samples, routing a short zero-mean PRBS correlation burst through full-duplex
callback or bridged virtual-cable loopback (`M4-04`).

## 10. Persistence

| File | v2 format | Migration |
|---|---|---|
| Session `.dsd` | JSON, `"schema": 2`, graph + parameter values + presets | v1.2 sessions load through `SessionMigrator` (COMPATIBILITY section 5) |
| `%APPDATA%\DSDMixer\scenes.json` | becomes presets inside the session plus a global preset library | migrated on first start; the original kept as `scenes.v1.json` |
| `%APPDATA%\DSDMixer\RoutingPresets\*.dsdroute` | imported as routing-only presets | kept read-only |
| `%APPDATA%\DSDMixer\DSDMixer.settings` | JUCE XML properties (`startRemoteServerAuto`, `remoteServerPort`, `minimizeToTray`, `captureLatencyMode`, explicit `audioDeviceSetup` XML) | read as-is (COMPATIBILITY section 5); explicit `audioDeviceSetup` is persisted when changed in Audio Device Setup or on clean exit; when `audioDeviceSetup` is absent (fresh install or v1.2 settings without it), device setup is not locked in settings and defaults to 128 samples if supported else the smallest supported size >= 128 (section 9.3) |
| Autosave | `%APPDATA%\DSDMixer\autosave\` every 30 s and on exit | restore offered after a crash |

## 11. Test strategy

| Layer | How |
|---|---|
| DSP math | unit tests against reference values (BS.1770 / EBU Tech 3341 and 3342 vectors, filter responses, taper tables) |
| Real-time behaviour | offline engine render: feed known signals through a plan, compare output buffers (clicks, ramp endpoints, block-size independence) |
| Concurrency | stress tests (1000 device, source and plan swaps while rendering) under `/fsanitize=address` |
| Protocols | `ControlProtocolTests` extended per protocol, plus fuzzing of parsers |
| Timing | recall and command latency histograms from a headless run with a loopback client |
| UI | `--snapshot` gallery (JUCE UI) and `dsd-mixer-ui --snapshot` (Rust UI) compared against approved baselines (SPEC_UI_REWORK section 8); `cargo test` for UI logic |
| Process model | kill and restart the UI process during a render: zero dropped blocks, remotes stay connected (section 12) |
| Live audio | `DSD_LIVE_DEVICE_TEST=1 AudioEngineTests.exe` through a virtual cable |

## 12. Process model: headless engine and UI client (ADR-0010)

### 12.1 Processes

| Process | Language | Owns | Must never |
|---|---|---|---|
| `DSD Mixer.exe` (engine) | C++20, JUCE 8 | audio devices, graph, parameter store, plugins and their editor windows, sessions, autosave, DSDCP/OSC/OBS/VTS, tray icon, UI supervisor, local link server | depend on the UI being alive |
| `dsd-mixer-ui.exe` (UI) | Rust, vizia | windows, layout, drawing, input; a mirror of parameters for display | hold audio state, write files other than its own UI settings, talk to devices |

The engine is fully usable without the UI: the web client and every remote protocol keep working.

### 12.2 Local link

- **Control**: DSDCP v2 messages (SPEC_CONTROL_PROTOCOLS 4.7) over the named pipe
  `\\.\pipe\dsdmixer-<user SID>-ui`, created with a security descriptor that admits only the current
  user. No PIN: the pipe ACL is the authentication. One UI connection at a time; a second one is
  refused with code 4031.
- **Meters and telemetry**: a shared-memory section `Local\DSDMixer-telemetry-<session id>`, read-only
  for the UI. The engine's telemetry thread (never the audio thread) writes frames at 60 Hz: header with
  a format version and a sequence counter, then fixed slots per channel and bus (peak, RMS or
  ballistic value, gain reduction, clip flags), loudness values and system telemetry. Writers use a
  seqlock (odd sequence while writing); the UI retries a torn read. Slot layout is defined in one header
  shared by both sides through a generated Rust binding, versioned with the protocol.
- **Latency of the link**: UI input to `CommandRing` < 1 ms p99 on the same machine; UI never sits on
  the audio path, so audio latency (section 9) does not change with the UI.

### 12.3 Startup and shutdown

1. The engine starts (normally from the autostart entry or the shortcut), loads the session, opens
   devices and servers, then launches `dsd-mixer-ui.exe` from its own folder unless started with
   `--remote-only` or the "Start UI" setting is off.
2. The UI connects, sends `hello` with its protocol version, receives a full state dump, then
   subscribes to changes.
3. Closing the UI window hides it to the tray (same behaviour as v1.2 TR-1); "Quit" in the tray or UI
   asks the engine to shut down, which saves and closes both processes.

### 12.4 Supervision and remote-only mode

- The engine watches the UI process handle. On an unexpected exit it writes a crash entry, restarts
  the UI after 1 s, then 5 s, then 30 s. After 3 crashes in 60 s it stops restarting and enters
  remote-only mode.
- Remote-only mode: tray icon shows the state, tray menu offers "Open UI" and the web client address;
  the event log records why. Audio, presets and all remote protocols continue unchanged.
- `DSD Mixer.exe --remote-only` starts directly in that mode: starts the engine, DSDCP server, OSC
  server (loopback by default per CTRL CP-4), and system tray without creating the main window; the
  tray "Open UI" action opens the window lazily on demand. Automation / test launches may combine
  `--remote-only` with `--port=<N>`, `--osc-port=<N>`, `--bind=<ip>`, `--pin=<pin>`,
  `--local-pipe=<name>`, `--telemetry-shm=<name>`, `--ui-exe=<path>`, and `--ui-args=<args>`.
  `--ui=juce` keeps the legacy JUCE window until M5 removes it; while `dsd-mixer-ui.exe` is not yet
  bundled beside `DSD Mixer.exe` in a dev build, normal launches fall back to the legacy JUCE window
  and `UiSupervisor` enters standby until `dsd-mixer-ui.exe` is present or `--ui-exe` is set.
- A UI of a different protocol major version is refused; the tray says "UI version mismatch".
- Hot UI restart: replacing `dsd-mixer-ui.exe` and choosing "Restart UI" in the tray reloads it without
  touching audio. `dsd-mixer-ui.exe` accepts `--pipe=<name>` (else canonical SID pipe), `--bad-version=<N>`,
  and `--headless-link` (IPC + shared-memory connection without opening a window, used by G-UI-8 tests).

### 12.5 Plugin editor windows

Third-party plugin editors stay in the engine process. The UI requests `plugin.editor.open` with its
window handle and screen rectangle; the engine opens the editor as a top-level window owned by the UI
window (Win32 owner, so it stays above it and minimizes with it). Built-in processors have no JUCE
editor; the UI draws them from parameters.
