# Creator features specification (VTuber / VSinger)

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-CREATOR |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative |
| Licence | MIT |

## 1. Scope

Processing and tools specific to VTubers and VSingers. All processors are built-in graph insert
processors whose parameters live in the parameter store (ARCHITECTURE 6), so presets, remote and
undo cover them. Libraries must be on the allowlist (`dependencies_allowlist.toml`); GPL code is
never used (ADR-0007).

## 2. Vocal chain (insert, in this order, each stage bypassable)

| Stage | Behaviour | Latency |
|---|---|---|
| Noise suppression | DeepFilterNet 3 through ONNX Runtime (ADR-0006), strength 0 to 100 %, attenuation limit; RNNoise as a lightweight fallback on weak CPUs; exposes a voice-activity flag (used by ducking and VTube Studio) | reported to PDC (about 20 ms DeepFilterNet, 10 ms RNNoise) |
| Gate / expander | threshold, range, attack, hold, release, sidechain HPF | 0 |
| De-plosive | dynamic low-band reduction below 150 Hz on transient detection | 0 |
| De-esser | split-band, frequency 3 to 12 kHz, max reduction, listen mode | 0 |
| EQ | 6 bands (low cut, low shelf, 3 peaking, high shelf) plus dynamic mode per band (threshold, ratio) | 0 |
| Compressor | ratio, threshold, knee, attack, release, auto make-up, external sidechain, look-ahead 0 to 5 ms | look-ahead to PDC |
| Vocal limiter | ceiling, release | 1 ms |

The editor is a dedicated panel with the EQ curve and gain-reduction meters (replaces the generic
JUCE parameter list, SPEC_UI_REWORK 5.6).

## 3. Singing effects

| Effect | Behaviour |
|---|---|
| Reverb | plate, hall, room; pre-delay, decay, damping, width; on an aux by default |
| Delay | tempo-synced (BPM set by hand, tap, or from the player), ping-pong, filter |
| Pitch correction | pitch tracker (YIN family, own implementation), key and scale, correction speed 0 to 400 ms, humanize; latency <= 10 ms |
| Harmonizer | 1 or 2 voices, intervals in scale degrees, level and pan per voice |
| Doubler | 2 to 4 voices, detune and delay spread |

## 4. Voice changer

Formant shift (+/- 12 semitones equivalent), pitch shift (+/- 12 semitones), presets (robot,
radio, telephone, monster, chibi); total latency < 20 ms; toggle by preset, remote, VTS hotkey.
Time/pitch processing uses Signalsmith Stretch (MIT) or an own PSOLA; never Rubber Band (GPL).

## 5. Backing track / karaoke player

- A Source type "Player": WAV, FLAC, MP3, OGG; playlist; cue points.
- Key change (+/- 6 semitones) and tempo (70 to 130 %) without the other changing.
- Click track and cue audio routed to the Monitor only, never to Stream.
- Vocal removal: optional, only with a model whose code and weights allow commercial redistribution
  (ADR-0006); off if none qualifies.

## 6. Sound pads

16 pads per bank, 4 banks; one-shot, loop, hold; per pad gain and output bus; triggered from UI,
remote, OSC, MIDI, Companion; choke groups; files stay outside the session but are referenced
relatively.

## 7. Per-channel delay

0 to 500 ms per channel (`ch.<n>.delay`, sample-accurate integer sample target `round(ms * sampleRate / 1000)`,
3 ms fade-out/jump/fade-in when changed live so changes never click), for lip-sync of voice with avatar
tracking and camera latency. Applied after the pre-fader listen (PFL) tap so monitor/PFL stays live
without delayed speech feedback, while post-fader feeds to groups, auxes, master and outputs carry the
delay. A calibration helper plays a click and lets the user line it up with the avatar's mouth in OBS preview.

## 8. Stream-safe music

Each Source can be marked "licensed" or "unlicensed". Unlicensed sources are automatically excluded
from buses marked "VOD/Record safe" (default: Record matrix and any recording track of a bus) and
kept in Stream (live) if the user chooses. The Routing panel shows the exclusion.

## 9. Integration behaviour

Wire contracts are SPEC_CONTROL_PROTOCOLS 6 to 8. Behaviour:

| Integration | Behaviour |
|---|---|
| OBS | scene -> preset mapping table; LIVE/REC indicators; optional auto-start recording and broadcast delay |
| VTube Studio | voice level, voice active, pitch to custom parameters; hotkeys -> presets and voice changer |
| Companion / Stream Deck | default page layout shipped with the module: 4 modes, mute mic, cough, BRB, talkback, record, marker, dump |

## 10. Creator conveniences

| Id | Feature | Behaviour |
|---|---|---|
| CF-1 | Cough key | hold to mute the main mic on all programme buses; mic stays in the monitor; key, Companion, MIDI |
| CF-2 | BRB mode | one action: all mics muted on programme buses, music up to a set level, optional BRB preset; monitor unchanged |
| CF-3 | Auto level for app sources | slow AGC per app source (Discord, browser, game) to a target short-term loudness, max gain 12 dB |
| CF-4 | Analyzer | RTA (1/3 and 1/6 octave), phase correlation, goniometer on any bus (panel, SPEC_UI_REWORK 5) |
| CF-5 | Headphone section | correction EQ (import AutoEQ parametric text), crossfeed, the safety limiter of SPEC_BROADCAST 6 |
| CF-6 | Smart ducking | music ducks only when the main mic's VAD says the user speaks (SPEC_BROADCAST 12) |
| CF-7 | Event log | presets, mutes, alarms, remote clients with timestamps; exported as OBS chapter markers and CSV |

## 11. Tests

Unit tests per processor against reference responses (EQ curves within 0.1 dB, compressor static
curve, de-esser band detection, pitch tracker accuracy within 10 cents on synthetic vowels, delay
sample accuracy); CPU budget per processor measured at 128 samples; listening checks recorded in
the milestone report with audio files kept outside the repository.
