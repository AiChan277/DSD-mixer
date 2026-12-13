# Broadcast features specification

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-BCAST |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Scope

The features that make DSD Mixer behave like a broadcast console: buses, loudness, metering,
mix-minus, monitor section, broadcast delay, alarms, recording, undo and surface lock, audio over IP,
ducking. Node types are ARCHITECTURE section 5.

## 2. Bus structure

| Bus | Default count | Feeds |
|---|---|---|
| Group | 4 | Master or Matrix |
| VCA | 4 | control only |
| Aux | 8 | Matrix, Output (monitor mixes, IFB, effects) |
| Master | 1 | Matrix |
| Matrix | 8 | Output |

Typical v2 default session (created by the first-run wizard, SPEC_UI_REWORK 7): Matrix 1 "Stream"
(Master, delay-capable), Matrix 2 "Record" (Master, unlicensed music allowed), Matrix 3 "Monitor"
(Monitor section), Matrix 4 "Guest return" (mix-minus). Sends are pre or post fader, with level and
pan (fixes COMPATIBILITY D2); mute groups: 8, any channel or bus can belong to several.

Send pan law (`[-1.0, +1.0]`): 0 dB center cosine stereo balance (`gainL = (pan <= 0) ? 1.0 : cos(pan * pi / 2)`,
`gainR = (pan >= 0) ? 1.0 : cos(-pan * pi / 2)`), linearly ramped across each block on change so centered
sends remain unity while panned sends steer stereo L/R cleanly without clipping or zipper noise.

## 3. Loudness

### 3.1 Measurement

ITU-R BS.1770-5: K-weighting, 400 ms momentary, 3 s short-term, gated integrated (absolute -70 LUFS,
relative -10 LU), true peak with 4x oversampling. Loudness range per EBU Tech 3342 (2023): 3 s
short-term blocks, absolute gate -70 LUFS, relative gate -20 LU, LRA = 95th minus 10th percentile.
Claim BS.1770-5 in code and README (fixes COMPATIBILITY B12).

### 3.2 Where

Every Master, Matrix and Output bus; any channel on demand (main mic by default).

### 3.3 EBU Mode display (EBU Tech 3341)

M, S, I, LRA, TP max; scales EBU +9 and EBU +18; relative (LU) or absolute (LUFS) readout; start,
pause and reset; integrated value shows a state: running, paused, or gated-out (no programme above
the gate for 10 s), which fixes COMPATIBILITY H7.

### 3.4 Targets

| Target | Integrated | True peak max | Use |
|---|---|---|---|
| Streaming music / YouTube | -14 LUFS | -1 dBTP | default for Singing |
| AES TD1008 music | -16 LUFS | -1 dBTP | Apple Music and similar |
| Speech / podcast | -16 to -18 LUFS | -1 dBTP | Chat, Narrator |
| EBU R128 broadcast | -23 LUFS +/- 0.5 LU (live +/- 1 LU) | -1 dBTP | VOD for broadcasters |
| ATSC A/85 | -24 LKFS | -2 dBTP | US broadcast deliverables |

Each bus has its own target. An alarm fires when short-term loudness stays more than 3 LU above the
target for 10 s or true peak exceeds the maximum.

### 3.5 History and log

10-minute short-term graph per metered bus; a per-session CSV log (`timestamp, bus, M, S, I, LRA,
TPmax`) at 1 Hz in the session folder.

## 4. Channel basics and metering

### 4.1 HPF

Variable 20 to 400 Hz (default 80 Hz), slopes 6, 12, 18, 24 dB/oct (Butterworth 1st through 4th order,
default 12 dB/oct), on/off crossfaded over 3 ms (fixes D7, B4). Exposed in the parameter store as
`ch.<n>.hpf.on` (bool), `ch.<n>.hpf.freq` (20..400 Hz, LogFreq), and `ch.<n>.hpf.slope`
(6, 12, 18, or 24 dB/oct).

### 4.2 Fader and gain

- Fader range minus infinity to +12 dB. The taper keeps the positions of the strip's printed scale
  (+12, +5, 0, -5, -10, -15, -20, -30, -40, -60; AGENTS R-07), so existing sessions and the drawing
  stay valid. Between marks the value is interpolated in dB; below the -60 mark it continues in
  amplitude down to minus infinity at the end stop (no jump, fixes B7). The taper table is extracted
  from `ChannelStrip` in task M1-05 and becomes a unit-tested constant.
- Trim/gain range -20 to +20 dB, matching the printed knob scale (fixes H3). The v1 range -60 to
  +24 dB is migrated by clamping, with a warning in the migration log if a session exceeded it.
- Ramps: linear, default 5 ms for user moves, preset transition time for recalls (fixes B6).

### 4.3 Meters

Selectable per meter bridge (one global choice plus per-bus override):

| Mode | Standard | Ballistics |
|---|---|---|
| Sample peak (default) | IEC 60268-18 style | instant attack, 20 dB / 1.7 s fall (IEC 60268-18 decay), peak hold 2 s |
| True peak | BS.1770-5 annex | as sample peak, 4x oversampled |
| PPM EBU / Type IIa | IEC 60268-10, EBU Tech 3205 | 10 ms integration, 24 dB / 2.8 s fall |
| PPM Nordic / Type I | IEC 60268-10 | 5 ms integration, 20 dB / 1.7 s fall |
| PPM BBC / Type IIa | IEC 60268-10 | scale 1 to 7 |
| VU | IEC 60268-17 | 300 ms rise and fall, 0 VU = -18 dBFS (adjustable) |
| K-meter | K-12, K-14, K-20 | 600 ms RMS with peak overlay |

All ballistics are defined in time, not per block (fixes B8; ARCHITECTURE RT-4). The strip meter of
v1 keeps its look (AGENTS R-07) but follows the selected ballistics; a clip anywhere in the channel
(stages A to D) lights the strip's existing clip indication (fixes H4, task M1-11).

Engine parameters control the global selection (`sys.meter.mode`: `0`..`8` for `sample_peak`,
`true_peak`, `ppm_ebu`, `ppm_nordic`, `ppm_bbc`, `vu`, `k_12`, `k_14`, `k_20`, plus `sys.meter.vu_ref`
in `[-24, -12]` dBFS defaulting to `-18.0`) and per-channel / per-bus overrides (`ch.<N>.meter.mode`,
`out.<M>.meter.mode`, `master.meter.mode`, `grp.<G>.meter.mode`, `aux.<A>.meter.mode`,
`mtx.<X>.meter.mode`, `mon.meter.mode`; `-1` inherits global).

## 5. Mix-minus (N-1)

- Any channel can be marked "Guest" (Discord call, phone, co-host). The engine creates a MixMinus node
  per guest: Master (or a chosen bus) minus that guest's own signal, optionally minus music
  (licence-safe return).
- Guest returns go to an Output chosen per guest (for example the virtual device endpoint "DSD Chat",
  SPEC_VIRTUAL_DEVICE).
- Talkback can be sent to one or all guest returns (section 6).
- Test: a guest's own signal is absent from its return by more than 90 dB.
- Engine parameters: `ch.<N>.guest`, `ch.<N>.music`, `ch.<N>.mix_minus.exclude_music`,
  `ch.<N>.mix_minus.source_kind` (`0` = Master, `1` = Aux, `2` = Group),
  `ch.<N>.mix_minus.source_index`, `ch.<N>.mix_minus.output` (`-1` = none, `0..7` = `out.1..8`),
  `ch.<N>.mix_minus.level`, `ch.<N>.mix_minus.mute`, `ch.<N>.mix_minus.talkback` (also configurable
  via DSDCP v2 `mixminus.set`).

## 6. Monitor section

| Function | Behaviour |
|---|---|
| Source select | Master, any Matrix, any Aux, external input |
| PFL | pre-fader listen of selected channels; adds to the monitor (does not replace it); PFL level separate |
| AFL | after-fader listen, same rules |
| Dim | -20 dB (adjustable) on the monitor; automatic while talkback is on |
| Mono check, phase check | sum to mono; invert one side |
| Talkback | a chosen mic to a chosen destination (guest returns, aux, record bus); latching or momentary; dims the monitor |
| Oscillator | 1 kHz sine at -18 dBFS (adjustable), pink noise, 10 s slate (talkback mic to all record outputs) |
| Solo | v1 global solo-in-place is replaced by PFL; SIP remains available only behind a setup option and never in a live state (fixes D6) |
| Headphone protection | a limiter at -6 dBFS on headphone outputs (adjustable) |

Monitor, Talkback, Oscillator, and Solo parameters: `ch.<N>.afl`, `mon.source_kind` (`0..3`: Master, Matrix, Aux, External), `mon.ext_input`, `mon.pfl_dim`, `mon.limiter.enabled`, `mon.limiter.ceiling`, `mon.limiter.release`, `sys.solo.sip_allowed`, `sys.live`, `sys.talkback.{on,momentary,mic_ch,level,to_guests,guest_ch,to_aux_mask,to_record}`, `sys.osc.{mode,freq,level,dest}`. Also controllable via `talkback.set`, `monitor.set`, `oscillator.set`, and `channel.afl`.

## 7. Broadcast delay

- On any Matrix (default: Matrix 1 / Stream), 0 to 30 s (`mtx.<M>.delay.target_sec`), set before going live.
- DUMP (`delay.dump`, default 7 s via `mtx.<M>.delay.dump_sec` in `[0.5, 30.0]`) removes the last N seconds from the delayed output using a click-free crossfade.
- Catch-up: after a dump the delay rebuilds by pitch-preserving WSOLA time-stretching up to 4 % until the configured delay (`target_sec`) is reached again; `mtx.<M>.delay.current_sec` and `catchingUp` are exposed via telemetry (`system` event + `delay.set`/`delay.dump` replies), and the UI shows current versus target delay.
- Delay is excluded from the Monitor path (`MonitorBusNode` reads each Matrix's pre-delay tap) so the user hears themself live.

## 8. Alarms

| Alarm | Condition (configurable) |
|---|---|
| Dead air | stream bus below -50 dBFS for 10 s while LIVE |
| Overload | true peak above the bus maximum, or clip in any channel stage |
| Loudness | section 3.4 rule |
| Device lost | any assigned device disappears; the engine keeps running on the remaining ones |
| Xrun burst | more than 3 xruns in 10 s |
| Remote intrusion | lockout triggered (SPEC_CONTROL_PROTOCOLS SEC-5) |

Alarms appear in the status bar, the tray, the remote `alarm` topic and the event log; optional
sound on the monitor only (`sys.alarm.beep_enabled`). Configurable thresholds: `sys.alarm.dead_air_db` (`-50 dBFS`), `sys.alarm.dead_air_sec` (`10 s`), `sys.alarm.loudness_over_lu` (`3 LU`), `sys.alarm.loudness_over_sec` (`10 s`), `sys.alarm.overload_dbtp` (`-1 dBTP`), `sys.alarm.xrun_count` (`3`, firing on `> 3`), and `sys.alarm.xrun_window_sec` (`10 s`).

## 9. Recording

- Multitrack WAV/BWF (RF64 above 4 GB), 24-bit PCM (`pcm24`) or 32-bit IEEE float (`float32`): any channels (`ch.<N>.post_gain` or `ch.<N>.post_fader`, per track) plus chosen buses (`master`, `grp.<G>`, `aux.<A>`, `mtx.<M>`, `out.<M>`). `float32` output is bit-identical to the engine float buffers.
- Replay buffer: last 30 s to 10 min (`30..600 s`) held continuously in RAM, saved on command (`rec.start` with `saveReplay: true` or `rec.stop` / UI Save Replay).
- Markers from UI, remote (`rec.marker`), OSC (`/dsd/rec/marker`), OBS; written to the BWF `cue ` + `LIST/adtl/labl` chunks and to a companion `<recording>_markers.csv`.
- Disk writes on the dedicated recorder thread (`ARCHITECTURE 4`) from a lock-free SPSC ring; a disk too slow asserts the `disk_slow` alarm (`AlarmMonitor`), never an audio dropout.

## 10. Undo, A/B, surface lock, live safety

- Undo/redo of every parameter change and preset recall (`history.undo`, `history.redo`), up to 200 steps, grouped by gesture (`250 ms` coalesce window on continuous fader/knob edits). Undoing a preset recall restores all non-recall-safe target values atomically via `SnapshotEngine` and restores previous active preset metadata.
- A/B per plugin (`plugin.ab`) and per channel processing (`channel.ab` / `ch.<N>.ab`), storing two independent banks (A and B) of processing parameters (HPF, pad, phase, mono, lip-sync delay, input gain, and channel insert states); first switch clones active state to the inactive bank cleanly.
- Surface lock (`surface.lock`, `sys.surface.locked`): blocks UI and remote writes with error `4230 SurfaceLocked` except the broadcast allowlist: preset recall/list (`preset.recall`, `preset.list`), channel/output mutes (`channel.mute`, `output.mute`, `param.set`/`param.setMany` targeting `*.mute`), talkback (`talkback.set`, `sys.talkback.on`), delay dump (`delay.dump`), unlock (`surface.lock`, `sys.surface.locked`), and read-only queries (`sync.request`, `system.info`, `param.get`, `source.list`, `plugin.list`). Accessible via desktop `Ctrl+L` shortcut and system tray menu.
- LIVE state (`sys.live`, driven by OBS stream/record or manual toggle): prompts for confirmation in both tray/legacy exit and Rust desktop UI before Quit/Exit, structural routing/preset deletions, or audio device changes while LIVE.

## 11. Audio over IP (milestone M8, owner picks)

| Protocol | Use |
|---|---|
| VBAN | interop with Voicemeeter on another PC |
| NDI audio | pair with NDI video setups |
| AES67 / SMPTE ST 2110-30 with PTPv2 | dual-PC streaming without cables; needs a PTP-capable network |

## 12. Ducking

v1 auto-ducking (4 rules, trigger channel, targets, threshold, depth, attack, hold, release) becomes
graph-native with these additions:
- Targets (`targets`) and trigger (`trigger`) can be specified by channel name (matched case-insensitively across active channel names) in addition to 1-based channel indices or `ch.<N>` descriptors.
- Triggers support Voice-Activity Detection (`sys.duck.<R>.use_vad`, `useVad` / `triggerMode: "vad"`): consumes external noise-suppression VAD state on the trigger channel (`AudioChannel::setExternalVadActive`) when active, or an embedded real-time 300 Hz–3.4 kHz Butterworth voice-band envelope detector (lock-free, preallocated per `ARCHITECTURE 3`) when no NS plugin VAD override is present.
- Since the strip layout is frozen (`AGENTS R-07`), the Ducking panel (`SidePanelId::Ducking`) displays live per-target gain reduction (`dB`) fed via `TelemetryShmWriter::channels[c].gainReductionDb` and `system` / `system.info` `"ducking"` telemetry.
- All `sys.duck.<R>.*` parameters (`enabled`, `trigger`, `use_vad`, `target_mask`, `threshold`, `depth`, `attack`, `hold`, `release`) carry `RecallClass::Processing` and are saved/recalled inside presets.

## 13. Tests

Each section has unit tests against its numbers: BS.1770-5 and EBU Tech 3341/3342 test vectors,
taper table, meter ballistics at four block sizes, mix-minus rejection, delay dump and catch-up
timing, recorder sample-exactness against the engine output, alarm timing, undo of a recall.
