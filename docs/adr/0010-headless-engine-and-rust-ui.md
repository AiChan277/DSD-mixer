# ADR-0010: Headless engine process and a separate Rust (vizia) UI process

| Field | Value |
|---|---|
| Status | Accepted by the owner on 2026-12-12 (option B, vizia to be tried) |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |
| Amends | ADR-0001 (UI no longer JUCE), ADR-0008 (how the frozen strip is verified) |

## Context

The owner wants the UI rebuilt in Rust while keeping low latency and the channel strip. Three options
were weighed: Rust UI in the engine process, Rust UI as a separate process, everything in Rust. The
owner chose the separate process because it is more reliable on air: if the UI crashes or is being
fixed, the audio engine and the remote control stay online, and the mixer can run in a remote-only
mode.

Audio latency does not depend on the UI language: the UI is not on the audio path (ARCHITECTURE 3, 4),
and network presets bypass the UI entirely.

## Decision

1. **Two processes.**
   - `DSD Mixer.exe`, the engine: C++ and JUCE 8 without the JUCE main window. It owns audio devices,
     the graph, plugins and their editor windows, sessions, autosave, every protocol server (DSDCP,
     OSC, OBS, VTube Studio), the tray icon, and the UI supervisor.
   - `dsd-mixer-ui.exe`, the UI: Rust with vizia. It is a client of the engine and holds no audio state.
2. **Local link.** DSDCP v2 over a named pipe that only the current Windows user can open. Meters and
   telemetry go through a shared-memory region written by the engine's telemetry thread (seqlock
   frames). Specified in ARCHITECTURE 12 and SPEC_CONTROL_PROTOCOLS 4.7.
3. **Supervision.** The engine starts the UI, watches it, and restarts it after a crash with back-off.
   After 3 crashes in 60 s it stays in remote-only mode and says so in the tray (ARCHITECTURE 12.4).
4. **Remote-only mode** is a first-class mode: `DSD Mixer.exe --remote-only`, or a tray action. The
   engine keeps running with the web client and other remotes; the tray offers "Open UI".
5. **UI framework**: vizia (MIT, 0.4.x, Skia rendering, winit, AccessKit). It is pre-1.0, so the
   version is pinned and the UI code keeps vizia behind a thin widget layer. **Fallback: egui** (MIT or
   Apache-2.0) if the M5-02 spike fails its criteria: custom-drawn strip at 60 fps with 40 meters,
   offscreen or hidden-window snapshots, DPI scaling, multiple windows.
6. **The JUCE UI stays** until the Rust UI reaches parity (milestone M5 exit gate); then it is removed.
   Fixes in M0 and M1 still go into the JUCE UI because it is the shipping UI until then.

## Consequences

- The UI can be updated and restarted without stopping audio ("hot UI restart").
- Plugin editor windows (VST3) are opened by the engine on request from the UI, as top-level windows
  positioned next to the UI window. Built-in processor editors are drawn by the UI from parameters.
- The channel strip is re-implemented in vizia with the same image assets and geometry. Pixel identity
  with JUCE is not achievable (different text rasterizers); ADR-0008 now requires layout identity plus
  a visual similarity threshold (SPEC_UI_REWORK 8, G-UI-4).
- The build adds a cargo workspace (`ui/`) driven by `tools/ci.ps1`; cargo fmt, clippy and tests become
  gates.
- The JUCE licence question (STATUS D-1) remains, because the engine still uses JUCE for devices and
  plugin hosting.
- Two executables ship together; the engine refuses a UI of another protocol version and shows that in
  the tray.

## Alternatives rejected

- Rust UI in the engine process through `cxx` (option A): a UI crash would stop audio.
- Rewriting the engine in Rust (option C): no mature VST3 host in Rust; discards the tested engine.
