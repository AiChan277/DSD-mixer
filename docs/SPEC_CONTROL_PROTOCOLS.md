# Control protocols specification

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-CTRL |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Scope

How DSD Mixer is controlled from outside: DSDCP v2 (the native protocol, WebSocket), OSC, OBS,
VTube Studio, Bitfocus Companion / Stream Deck, MIDI, and the facility protocols of the optional
milestone M8. The engine side of command delivery (network thread straight to `CommandRing`) is
ARCHITECTURE section 4.

## 2. Principles

| Id | Rule |
|---|---|
| CP-1 | Every protocol maps onto the same parameter store ids (section 3) and the same preset commands; no protocol has private behaviour. |
| CP-2 | Commands are parsed and validated on the protocol's network thread and enqueued directly to the engine; never through the message thread (fixes COMPATIBILITY B9). |
| CP-3 | Every command carries or is given a sequence number and a source tag; acknowledgements quote both. |
| CP-4 | Every server is off by default except DSDCP on the interface chosen in setup; each server shows its state in the status bar and the tray tooltip. |
| CP-5 | All parsers are fuzzed (task M3-08) and reject oversize or over-nested messages (DSDCP 64 KiB and JSON nesting depth > 64; OSC / SLIP 8 KiB and bundle depth > 8). |

## 3. Parameter id grammar

```
id        = scope "." index "." path
scope     = "ch" | "grp" | "aux" | "vca" | "master" | "mtx" | "out" | "mon" | "sys"
index     = 1-based integer (omitted for master, mon, sys)
path      = name *("." name)
examples  : ch.3.fader   ch.3.hpf.freq   ch.3.eq.band2.gain   aux.2.send.ch.7.level
            aux.2.send.ch.7.pre   out.3.limiter.ceiling   master.loudness.target   mon.level
            ch.1.plugin.2.param.<pluginParamIndex>
```

Values on the wire use engineering units (dB, Hz, ms, percent, bool, enum string); the store
converts. Faders accept `-inf` as the string `"-inf"` in JSON and as the float `-inf` in OSC.

## 4. DSDCP v2 (WebSocket)

### 4.1 Coexistence with v1

The server accepts v1 and v2 on the same port. The client's `hello` selects the version
(`"version": 1` or `2`). v1 methods (`Source/Control/DSDCPTypes.h`) keep working and are translated
to v2 internally. v1 is removed only by an owner decision.

### 4.2 Transport and security

| Id | Rule |
|---|---|
| SEC-1 | Default port 9100. Listens on the interface chosen in the Remote panel (default: the first private IPv4 LAN interface), never on `0.0.0.0` unless the user chooses "all interfaces". |
| SEC-2 | `wss://` with a self-signed certificate generated on first start and stored in `%APPDATA%\DSDMixer\tls\` (never in the repository). Plain `ws://` remains selectable for the bundled web client on localhost. |
| SEC-3 | Pairing: the Remote panel shows a QR code holding `wss://host:port`, the certificate SHA-256 fingerprint and a one-time pairing code. A paired client receives a device token (256-bit random) and uses it afterwards. |
| SEC-4 | PIN fallback: 6 to 12 digits, random default, never empty, never all-same or sequential. Compared in constant time. |
| SEC-5 | Lockout: after 5 failed attempts from one address, wait 1, 2, 4, ... seconds up to 15 minutes per further attempt; failed attempts are logged and shown in the Remote panel. |
| SEC-6 | Roles: `control` (everything), `operator` (presets, mutes, faders; no routing, no devices, no server settings), `view` (telemetry only). Assigned per paired device. |
| SEC-7 | Rate limit: 500 commands per second per client; telemetry subscriptions capped at 30 Hz. |

### 4.3 Envelope

```json
{ "type": "command", "seq": 1842, "method": "param.set",
  "params": { "id": "ch.3.fader", "value": -6.0, "rampMs": 5 } }
```

Responses: `{ "type": "response", "seq": 1842, "ok": true, "appliedAtSample": 912384, "latencyMs": 4.1 }`
or `{ "type": "error", "seq": 1842, "code": 4001, "message": "..." }`. Error codes keep the v1 table
and add 4040 `NotFound`, 4090 `Conflict`, 4290 `LockedOut`, 4230 `SurfaceLocked`, 5010 `NotImplemented` (naming the owning task for deferred M6/M7 paths).

### 4.4 Methods

| Method | Params | Notes |
|---|---|---|
| `param.set` | `id`, `value`, optional `rampMs` | any store parameter allowed by the role |
| `param.setMany` | `items` (list of `{id, value}`), optional `rampMs` | applied atomically in one block |
| `param.get` | `id` or glob (`ch.3.*`) | returns matching key/value map in `result.values` |
| `param.safe` | `id` (`<param>` or `ch.N`), `safe` | recall-safe (SPEC_PRESET 5) |
| `preset.list` | | `result.presets` with ids, names, scope, active, modified |
| `preset.recall` | `id` or `name`, optional `transitionMs` | acknowledgement carries `recallMs`, `budgetExceeded` |
| `preset.store` | `id` or `name`, optional `scope`, `fadeMs`, `globalLibrary` | role `control` |
| `preset.delete` | `id` | role `control` (`4090` if built-in mode) |
| `source.list`, `source.assign` | `ch` (1-based), `source` descriptor | sources: device pair (`device`), app (`app` / exe name), generator (`sine`/`noise`), `none`; `player` -> `5010` (`M7-06`), `virtual` -> `5010` (`M9-01`) |
| `plugin.list`, `plugin.bypass`, `plugin.param` | `ch` (1-based), `slot` (1-based), `index`, `bypassed`/`value` | |
| `route.set` | `from` (`ch.N` or N), `to` (`out.M` or M), optional `enabled`, `level`, `pre`, `pan` | replaces v1 `route.*` |
| `loudness.reset`, `loudness.target`, `loudness.control` | `bus` (`out.M`, `master`, `mtx.M`, `ch.N`), `target` (LUFS), `action` (`start`\|`pause`\|`reset`), optional `scale` (`plus9`\|`plus18`) & `relative` (`bool`) | resets, sets target, or controls EBU Mode gate/pause/scale (`SPEC_BROADCAST 3`); `"loudness"` events include `lraLu` and `gateState` |
| `limiter.set` | `bus` (`out.M`, `master`, `mtx.M`), optional `enabled`, `ceiling`, `release` | updates bus true-peak limiter |
| `meter.mode.set` | optional `target` (`global`\|`ch.N`\|`out.M`\|`master`\|`grp.G`\|`aux.A`\|`mtx.X`\|`mon`), `mode` (`sample_peak`\|`true_peak`\|`ppm_ebu`\|`ppm_nordic`\|`ppm_bbc`\|`vu`\|`k_12`\|`k_14`\|`k_20`\|`inherit`), optional `vuRefDbfs` (`-24..-12`) | sets global or per-bus meter ballistics and VU reference level (`SPEC_BROADCAST 4.3`) |
| `mixminus.set` | `ch` (`1..N` or `ch.N`), optional `guest`, `music`, `excludeMusic`, `sourceBus` (`master`\|`aux.A`\|`grp.G`), `output` (`none`\|`out.M`\|`1..8`), `level`, `mute`, `talkback` | configures per-channel Mix-Minus (N-1) return (`SPEC_BROADCAST 5`) |
| `duck.rule.set` | `rule` (1..4) and fields of SPEC_BROADCAST 12 (`enabled`, `trigger` [idx \| `"ch.N"` \| channel name], `useVad` / `triggerMode` [`"vad"` \| `"level"`], `targetMask`/`targets` [1-based ints, `"ch.N"`, or channel names], `thresholdDb`, `depthDb`, `attackMs`, `holdMs`, `releaseMs`) | updates auto-ducker rule cleanly via atomic `SnapshotEngine` batch; telemetry exposes per-target `gainReductionDb` in `system`/`system.info` `"ducking"` array and `TelemetryShm` |
| `rec.start`, `rec.stop`, `rec.marker` | `rec.start`: optional `path`, `format` (`float32`\|`pcm24`), `tracks`, `replayEnabled`, `replaySeconds` (`30..600`), `saveReplay`; `rec.marker`: optional `label`, `source` | SPEC_BROADCAST 9 (multitrack BWF/RF64 recorder & RAM replay buffer; emits `"rec"` event with file/csv/markers) |
| `delay.dump`, `delay.set` | bus (`stream` / `mtx.1`..`mtx.8`), seconds (`0..30`), dumpSeconds (`0.5..30`) | SPEC_BROADCAST 7 (broadcast delay configuration & click-free dump; returns `{ bus, targetSec, currentSec, dumpSec, catchingUp }`) |
| `talkback.set` | `on` (`bool`), optional `destination` (`guests`\|`all`\|`guest.N`\|`aux.M`\|`record`\|`none`), `latch`, `levelDb`, `micCh` | sets talkback routing, auto-dims Monitor by `mon.dim_db` (`SPEC_BROADCAST 6`) |
| `monitor.set` | optional `source` (`master`\|`mtx.M`\|`aux.M`\|`ext`), `levelDb`, `dim`, `dimDb`, `mute`, `mono`, `phaseCheck`, `pflLevelDb`, `pflDim`, `limiterEnabled`, `limiterCeilingDb`, `sipAllowed` | configures Broadcast Monitor section & D6 SIP guard (`SPEC_BROADCAST 6`) |
| `oscillator.set` | `mode` (`off`\|`sine`\|`pink`\|`slate`), optional `freqHz`, `levelDb` (`-18` dBFS default), `dest` (`monitor`\|`master`\|`all`), `slate` (`bool`) | configures 1 kHz sine, pink noise, or 10 s slate to record outputs (`SPEC_BROADCAST 6`) |
| `surface.lock` | `locked` (`bool`) | SPEC_BROADCAST 10 (enables/clears Surface Lock; when locked, blocked writes fail with `4230 SurfaceLocked` outside the presets/mute/talkback/delay.dump/unlock/read-only allowlist) |
| `history.undo`, `history.redo` | (none) | SPEC_BROADCAST 10 (steps 200-entry gesture-grouped Undo/Redo stack covering param writes and preset recalls; returns `{ applied, label, canUndo, canRedo, undoCount, redoCount }`) |
| `channel.ab` | `ch` (`1..N` or `ch.N`), optional `bank` (`a`\|`b`\|`toggle`) | SPEC_BROADCAST 10 (switches per-channel processing A/B bank; returns `{ ch, bank }`) |
| `plugin.ab` | `ch` (`1..N` or `ch.N`), `slot` (`1..M`), optional `bank` (`a`\|`b`\|`toggle`) | SPEC_BROADCAST 10 (switches per-plugin A/B state bank; returns `{ ch, slot, bank }`) |
| `sync.request` | | full state |
| `system.info` | | version, sample rate, block, latency per path (ARCHITECTURE 9.2) |

### 4.5 Events and subscriptions

`subscribe` with topics: `param` (changes, coalesced at 60 Hz), `meter` (per bus and channel, up to
30 Hz), `loudness`, `preset`, `alarm`, `rec`, `system`. Each event carries the source tag of the
change so a client can ignore its own echoes.

- `alarm` event payload (`M6-06`): `{ active, activeAlarms: ["dead_air" | "overload" | "loudness" | "device_lost" | "xrun_burst" | "remote_intrusion" | "disk_slow"], transitions: [{ kind, active, message, timestampMs }], beepEnabled }`. `system` events and `system.info` responses also include `activeAlarms` and `alarmLog`.
- `rec` event payload (`M6-07`): `{ recording, replayEnabled, replaySeconds, replayBufferedFrames, diskSlowAlarm, format, framesWritten, ringOverruns, isRf64, wavPath, csvPath, markerCount, lastMarker }`.

### 4.6 System telemetry

`system` events every second and `system.info` responses include: sample rate, block size, DSP load, xrun count, latency per path (`latency`), recall and command latency histograms (`recallHistogram`, `commandHistogram`, each carrying `count`, `p50Ms`, `p99Ms`, `maxMs`, `upperEdgesMs` in milliseconds, and `buckets` counts since start), connected clients, and server states.

Per ARCHITECTURE section 9.2, the `latency` object reports both in samples and ms for the active headline path plus an array `paths` of active signal paths:
- `deviceInputSamples` / `deviceInputMs`: primary or secondary capture device buffer/stream latency
- `captureFifoSamples` / `captureFifoMs`: secondary-device adaptive FIFO or app-capture ring fill
- `dspBlockSamples` / `dspBlockMs`: engine processing block size
- `pluginLatencySamples` / `pluginLatencyMs`: channel insert plugin chain latency
- `pluginPdcSamples` / `pluginPdcMs`: applied plugin delay compensation
- `limiterLookAheadSamples` / `limiterLookAheadMs`: bus/output true-peak limiter look-ahead
- `outputFifoSamples` / `outputFifoMs`: secondary-device output FIFO fill
- `deviceOutputSamples` / `deviceOutputMs`: primary or secondary output device latency
- `userDelaySamples` / `userDelayMs`: per-channel lip-sync delay when non-zero
- `outputEstimatedMs`: total estimated path latency in ms (representative worst-case active path, fixing v1.2 B11)
- `totalInputToOutputSamples` / `totalInputToOutputMs`: sum of the path stages above
- `paths`: array of per-path objects (`channel`, `output`, `totalSamples`, `totalMs`, and the per-stage sample counts)

### 4.7 Local UI link (ADR-0010)

The Rust UI process speaks DSDCP v2 over the named pipe of ARCHITECTURE 12.2, with the same envelope
and methods as WebSocket clients, plus:

| Method | Request Params | Response Result (`ok: true, result: ...`) | Purpose |
|---|---|---|---|
| `hello` | `protocol: "DSDCP"`, `version: 2`, `client: { name, type, buildId? }` | `welcome` followed immediately by `sync` | Handshake and initial full state dump |
| `ui.layout.get` | (none) | `{ "layout": <object> }` | Read strip order, bank, panel layout stored in the session |
| `ui.layout.set` | `{ "layout": <object> }` | `{ "layout": <object> }` | Persist UI layout in the engine session |
| `plugin.editor.open` | `{ "ch": <1..N>, "slot": <1..M>, "ownerHwnd"?: <uint64>, "bounds"?: { "x", "y", "width", "height" } }` | `{ "opened": true, ... }` | Open a third-party plugin editor owned by the UI window (ARCHITECTURE 12.5); returns `4004` for built-in processors |
| `plugin.editor.close` | `{ "ch": <1..N>, "slot": <1..M> }` | `{ "closed": true }` | Close the plugin slot editor window |
| `engine.quit` | (none) | `{ "quitting": true }` | Save and shut down both processes |
| `telemetry.map` | (none) | `{ "name": "Local\\DSDMixer-telemetry-<sessionId>", "version": 1, "sizeBytes": <int>, "channelSlots": 32, "busSlots": 22, "outputSlots": 8, "loudnessSlots": 10 }` | Named section and format version (`DSD_TELEMETRY_SHM_VERSION`) for shared-memory metering |

Pipe framing: 4-byte little-endian unsigned length (`1 <= len <= 1048576`, maximum message 1 MiB),
then the UTF-8 JSON message; zero-length or oversized frames fail with error `4003` and close the
offending connection. Role `admin` is implied (the Win32 pipe DACL admits only the current user SID).
Error code `4031` `"UI already connected"` refuses a second concurrent client without disturbing the
active UI session; `4032` `"protocol version mismatch"` refuses any `hello` whose protocol is not
`"DSDCP"` or whose major version is not `2`. Meter data never travels over the pipe; the `meter`
topic of 4.5 is for network clients only.

## 5. OSC

| Item | Rule |
|---|---|
| Transport | UDP (default port 9000) and TCP with SLIP framing (port 9001); OSC 1.0 types `i f s T F N` plus `d` |
| Binding | localhost by default; LAN only with an allowlist of client IPs (OSC has no authentication) |
| Addresses | `/dsd/<id with "." replaced by "/">` sets a parameter: `/dsd/ch/3/fader f -6.0`; `/dsd/preset/recall i 2`; `/dsd/preset/recall/name s "Singing"`; `/dsd/rec/start`; `/dsd/rec/marker s "chorus"`; `/dsd/talkback i 1` |
| Feedback | optional: send changed values to the last client or a configured host/port; meter feedback at 10 Hz on `/dsd/meter/<bus>` |
| Compatibility | TouchOSC and Companion's generic OSC module work without custom code |

## 6. OBS (obs-websocket 5)

DSD Mixer is a client of obs-websocket 5 (default `ws://localhost:4455`, SHA-256 challenge
authentication, password stored with Windows DPAPI).

| Direction | Behaviour |
|---|---|
| OBS -> DSD | `CurrentProgramSceneChanged`: look up the mapping table and recall the mapped preset. `StreamStateChanged`, `RecordStateChanged`: drive the LIVE and REC indicators and optional actions (start DSD recording with OBS recording; enable broadcast delay when live). |
| DSD -> OBS | Optional: recording markers via `CreateRecordChapter` where the OBS version supports it; switch OBS scene when a DSD preset is recalled (off by default to avoid loops; loops are prevented by the source tag). |
| Failure | connection loss is shown in the status bar; reconnect with back-off; never blocks audio. |

## 7. VTube Studio (Public API)

DSD Mixer is a VTS plugin (default `ws://localhost:8001`), authenticates with
`AuthenticationTokenRequest` / `AuthenticationRequest`, and stores the token with DPAPI.

| Direction | Behaviour |
|---|---|
| DSD -> VTS | Creates custom input parameters (`ParameterCreationRequest`): `DSDVoiceLevel`, `DSDVoiceActive`, `DSDPitch` (from the pitch tracker of SPEC_CREATOR 3), and sends them with `InjectParameterDataRequest` at up to 60 Hz from the main mic. |
| VTS -> DSD | Subscribes to `HotkeyTriggeredEvent`; mapped hotkeys recall presets or toggle effects (voice changer on with an expression). |

## 8. Companion, Stream Deck, MIDI

### 8.1 Bitfocus Companion

A Companion module `companion-module-dsd-mixer` (separate repository, MIT) speaking DSDCP v2:
actions (preset recall, mute, fader set and nudge, talkback, record, marker, dump, surface lock),
feedbacks (active preset, mute state, LIVE/REC, alarm), variables (loudness, active preset, recall ms).

### 8.2 Stream Deck

Through Companion (recommended) or a native Elgato plugin that wraps the same DSDCP v2 actions
(milestone M7, optional per owner).

### 8.3 MIDI

MIDI learn on any parameter (CC, note, pitch bend for faders), program change -> preset, Mackie
Control / HUI emulation for 8-fader controllers with banking. Feedback (motor faders, LEDs) when the
controller supports it.

## 9. Facility protocols (milestone M8, owner picks)

| Protocol | Role | Notes |
|---|---|---|
| AMWA NMOS IS-04/IS-05 | registration and connection of AES67 streams | needed only with SPEC_BROADCAST 11 AES67 |
| AMWA NMOS IS-12 + MS-05-02 | device control over WebSocket JSON | maps onto the parameter store |
| Ember+ | provider for Lawo VSM and similar | tree mirrors the id grammar |
| AES70 (OCA) | device model | alternative to IS-12; pick one |

## 10. Tests

| Test | Pass criterion |
|---|---|
| v1 compatibility | the existing `ControlProtocolTests` pass unchanged against the v2 server |
| Security | empty PIN rejected; lockout timing as SEC-5; constant-time compare (no early exit); TLS handshake with pinned fingerprint |
| Command latency | headless loopback client: `param.set` and `preset.recall` p99 < 10 ms at 256 samples |
| OSC | every address in section 5 round-trips; malformed packets rejected |
| OBS / VTS | protocol mocks (local WebSocket servers) replay recorded message sequences; mapping triggers the right preset |
| Fuzz | 1 million random messages per parser, no crash, no hang |
