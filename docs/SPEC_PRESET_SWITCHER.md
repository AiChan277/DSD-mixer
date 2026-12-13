# Preset Switcher specification

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-PRESET |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Requirement (from the owner)

1. A preset button / switcher with the modes **Singing, Chat, Narrator, Radio**.
2. Recall restores **fader positions and every setpoint**.
3. **Every change completes in under 10 ms.**
4. Presets can be **triggered over the network**.
5. The UI around it is professional and clean; the **channel strip layout stays exactly as it is**.

The mechanism (compile, enqueue, apply, measure) is owned by ARCHITECTURE section 7; the latency
budget by ARCHITECTURE section 9.1. This document owns what a preset is and how it behaves.

## 2. Terms

| Term | Meaning |
|---|---|
| Preset | A named, stored set of parameter values plus optional routing topology. v1.2 "scenes" become presets. |
| Mode | One of the four built-in presets (section 6). Modes are ordinary presets that ship with the app and can be edited and reset to factory. |
| Recall | Applying a preset. |
| Scope | Which recall classes a preset applies (section 4). |
| Recall-safe | A parameter or channel excluded from all recalls (section 5). |
| Transition | Ramp time used by a recall; per preset, 0 to 10 ms, default 3 ms. |

## 3. Content of a preset

A preset stores every parameter of the parameter store (ARCHITECTURE section 6) in the classes it
covers, including: channel trim/gain, fader, mute, ON/OFF, pan, polarity, mono, PAD, HPF on and
frequency, delay, insert bypass states, all built-in processor parameters, send levels, pre/post and
pans, route enables and gains, group/VCA/aux/master/matrix levels and mutes, limiter settings,
loudness target, ducking rules, monitor section settings. Optional: input source assignments
(off by default; changing a source re-opens capture and cannot meet 10 ms, so the UI marks it).

Third-party plugin state: stored as the plugin's state chunk. On recall, the default is best effort
(state is set at block start; the time is reported). A plugin may be marked "instant" in the rack:
the engine then keeps a second instance and crossfades over the transition (doubles CPU and memory
for that plugin). Owner decision D-3 in STATUS may change the default.

Preserves the four built-in modes (`mode.singing`, `mode.chat`, `mode.narrator`, `mode.radio`) in the
global library (`%APPDATA%\DSDMixer\presets\<id>.json`), generated on first start. Session-scoped
presets, channel roles (`main_mic`, `music`, `guest`, `game`), active preset metadata, and
recall-safe flags live in the Schema 2 `.dsd` session under `presets`, `channelRoles`,
`recallSafe`, and `activePresetId`. On first startup when `%APPDATA%\DSDMixer\scenes.json` exists
and `scenes.v1.json` does not, all used slots are migrated via `SessionMigrator` into individual
presets in `%APPDATA%\DSDMixer\presets\` after backing up `scenes.v1.json`.

## 4. Scope

Each preset has a scope: a set of recall classes `mix`, `processing`, `routing`, `system` and an
optional channel subset. Defaults per mode are in section 6. Parameters outside the scope keep their
current value.

## 5. Recall-safe

- Per channel: a "safe" flag excludes the whole channel.
- Per parameter: any parameter can be marked safe from the panel (and from remote).
- Global safes: monitor level, headphone level and talkback are safe by default (a preset must not
  blast the headphones).
- Safe state is shown in the Presets panel and, after ADR approval, by a small marker on the strip
  (AGENTS R-07; until then, only in the panel).

## 6. Built-in modes

Values are starting points tuned for a single vocalist on CH 1 (MIC 01) with music on the "Music"
channel and the stream bus on OUT 3. The engine applies them to whatever channels carry the roles
"Main mic", "Music", "Guest", "Game" (roles are assigned per session; a role without a channel is
skipped).

| Parameter | Singing | Chat | Narrator | Radio |
|---|---|---|---|---|
| Main mic HPF | 80 Hz, 12 dB/oct | 100 Hz, 18 dB/oct | 70 Hz, 12 dB/oct | 120 Hz, 18 dB/oct |
| Noise suppression | off (artefacts on sustained notes) | on, strength 60 % | on, strength 40 % | on, strength 70 % |
| De-esser | 6 dB max, 6.5 kHz | 4 dB max, 6 kHz | 5 dB max, 6 kHz | 6 dB max, 5.5 kHz |
| Compressor | 3:1, attack 10 ms, release 120 ms, about 4 dB GR | 4:1, attack 5 ms, release 80 ms, about 6 dB GR | 2.5:1, attack 15 ms, release 150 ms, about 3 dB GR | 6:1, attack 2 ms, release 60 ms, about 8 dB GR |
| EQ | presence +2 dB at 4 kHz, air +2 dB at 12 kHz | -2 dB at 300 Hz, +1.5 dB at 3 kHz | +1.5 dB at 120 Hz, -1.5 dB at 400 Hz | +3 dB at 150 Hz, +3 dB at 3.5 kHz, -3 dB at 600 Hz |
| Reverb send | -14 dB plate | off | -24 dB room | off |
| Main mic fader | 0 dB | 0 dB | 0 dB | +2 dB |
| Music fader | -6 dB | -18 dB | -24 dB | -10 dB |
| Ducking (music under main mic) | off | on, depth -12 dB | on, depth -15 dB | on, depth -10 dB, fast release |
| Stream bus loudness target | -14 LUFS | -16 LUFS | -18 LUFS | -16 LUFS |
| Stream limiter ceiling | -1.0 dBTP | -1.0 dBTP | -1.0 dBTP | -1.0 dBTP |
| Scope | mix, processing | mix, processing | mix, processing | mix, processing, routing |
| Transition | 3 ms | 3 ms | 3 ms | 3 ms |

Loudness targets follow SPEC_BROADCAST section 3.4. Values are adjusted by ear in task M7-10 and the
final values recorded here.

## 7. Recall behaviour

| Id | Rule |
|---|---|
| PR-1 | A recall applies in one block: every parameter in scope starts its ramp at the same sample. |
| PR-2 | Ramps are linear in the parameter's own domain (dB for gains with the fader taper, Hz log-scaled for frequencies, linear for others); switches crossfade (ARCHITECTURE RT-3). |
| PR-3 | Recall time from network receipt to the first changed output sample: p99 < 10 ms at 48 kHz with block size <= 256 (ARCHITECTURE 9.1). The acknowledgement reports the measured time. |
| PR-4 | Each recall carries a sequence number; a repeated sequence number from the same client is ignored. Two different recalls in the same block: the later wins. |
| PR-5 | If the block size or a transition makes PR-3 impossible, recall still happens and the UI and the acknowledgement carry `budget_exceeded: true`. |
| PR-6 | Recall of a preset with a topology change swaps the execution plan in the same block; unchanged nodes keep their state (filters, delays, plugin tails). |
| PR-7 | After a recall, the "active preset" is that preset; any later change marks it "modified" (dot after the name) until it is stored or another preset is recalled. |
| PR-8 | Undo (SPEC_BROADCAST 10) can revert a recall as one step. |

## 8. Triggers

| Source | Trigger | Owner of the wire format |
|---|---|---|
| Top-bar preset bar | click, or keys `Ctrl+1` to `Ctrl+9` | SPEC_UI_REWORK 4.1 |
| Tray menu | Presets submenu | SPEC_UI_REWORK 6 |
| DSDCP v2 | `preset.recall` by id or name | SPEC_CONTROL_PROTOCOLS 4.4 |
| OSC | `/dsd/preset/recall i` and `/dsd/preset/recall/name s` | SPEC_CONTROL_PROTOCOLS 5 |
| OBS scene change | mapping table OBS scene -> preset | SPEC_CONTROL_PROTOCOLS 6 |
| VTube Studio hotkey | mapping table VTS hotkey -> preset | SPEC_CONTROL_PROTOCOLS 7 |
| Companion / Stream Deck | module actions | SPEC_CONTROL_PROTOCOLS 8 |
| MIDI | program change or note mapping | SPEC_CONTROL_PROTOCOLS 8.3 |

## 9. UI

Owned by SPEC_UI_REWORK sections 4.1 (preset bar) and 5.2 (Presets panel). Minimum: four large mode
buttons plus user presets in the top bar, the active preset highlighted, a "modified" marker, the last
measured recall time on hover, store and overwrite with confirmation.

## 10. Tests

| Test | Pass criterion |
|---|---|
| Recall completeness | after recall, every in-scope parameter equals the preset value after the ramp; every out-of-scope and safe parameter unchanged |
| Ramp correctness | the first changed sample is in the first block after enqueue; ramp ends exactly at the configured sample count |
| Click-free | recall between Singing and Radio on a 1 kHz tone shows no derivative spike above the click threshold of M1-03 |
| Timing | headless loopback client sends 10 000 recalls at random times: p99 < 10 ms at 256 samples, p99 < 7 ms at 128 samples |
| Migration | a v1.2 `scenes.json` with 8 slots yields 8 presets with the same values |
| Duplicate trigger | the same sequence number twice applies once |
