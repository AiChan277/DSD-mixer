# DSD Mixer documentation map

| Field | Value |
|---|---|
| Document ID | DSDM-DOC-000 |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative for where each fact lives |
| Licence | MIT (same as the code) |

DSD Mixer v2 turns the v1.2 streamer mixer into a broadcast-grade console for VTubers and VSingers:
an engine graph with atomic snapshot recall under 10 ms, network control (DSDCP v2, OSC, OBS,
VTube Studio, Companion), broadcast tools (loudness, mix-minus, monitor section, delay, recording),
a creator vocal chain, a rebuilt UI in a separate Rust process around the unchanged channel strip, and DSD's own virtual
audio device.

## 1. One owner per topic

Every fact lives in exactly one document (AGENTS R-15). Others link to it.

| Topic | Owner |
|---|---|
| Rules for agents, definition of done, commands | [`../AGENTS.md`](../AGENTS.md) |
| Plan, task order, Accept checks, milestone gates | [`../TASKS.md`](../TASKS.md) |
| Progress, open stubs, owner decisions, open questions | [`STATUS.md`](STATUS.md) |
| How Antigravity works on this repo; the message to paste | [`AGENT_BRIEF_ANTIGRAVITY.md`](AGENT_BRIEF_ANTIGRAVITY.md) |
| Threads, queues, graph, parameter store, real-time rules, latency budgets, performance targets | [`ARCHITECTURE.md`](ARCHITECTURE.md) |
| Process model: headless engine, Rust UI process, local link, supervision, remote-only mode | [`ARCHITECTURE.md`](ARCHITECTURE.md) section 12 |
| Known v1.2 defects with file and line, file-format compatibility | [`COMPATIBILITY.md`](COMPATIBILITY.md) |
| Presets and snapshots, recall-safe, scope, the four built-in modes, recall timing | [`SPEC_PRESET_SWITCHER.md`](SPEC_PRESET_SWITCHER.md) |
| DSDCP v2, OSC, security, OBS / VTube Studio / Companion / MIDI wire contracts, facility protocols | [`SPEC_CONTROL_PROTOCOLS.md`](SPEC_CONTROL_PROTOCOLS.md) |
| Loudness, meters, buses, mix-minus, monitor section, talkback, delay, alarms, recording, undo | [`SPEC_BROADCAST_FEATURES.md`](SPEC_BROADCAST_FEATURES.md) |
| Vocal chain, singing effects, voice changer, player, pads, per-channel delay, integrations behaviour | [`SPEC_CREATOR_FEATURES.md`](SPEC_CREATOR_FEATURES.md) |
| UI shell (Rust, vizia), panels, tray, tokens, anti-slop criteria, snapshot gate | [`SPEC_UI_REWORK.md`](SPEC_UI_REWORK.md) |
| DSD virtual audio device (driver) | [`SPEC_VIRTUAL_DEVICE.md`](SPEC_VIRTUAL_DEVICE.md) |
| Decisions that must not be undone without a new ADR | [`adr/`](adr/) |
| Standards and sources, with links | [`REFERENCES.md`](REFERENCES.md), [`reference/MANIFEST.toml`](reference/MANIFEST.toml) |
| Allowed third-party code and licences | [`dependencies_allowlist.toml`](dependencies_allowlist.toml) |
| Milestone reports and snapshot evidence | [`phases/`](phases/) |

## 2. Precedence when documents disagree

1. ADRs (newest wins).
2. ARCHITECTURE.
3. The SPEC that owns the topic.
4. TASKS (a task never overrides a spec; fix the spec first).
5. Everything else, including the v1 documents below and the proposals.

## 3. Older documents

| Document | Status |
|---|---|
| [`DSD_SIGNAL_FLOW.md`](DSD_SIGNAL_FLOW.md) | Describes v1.2 as built. Background only; v2 signal flow is ARCHITECTURE section 5. |
| [`DSD_AUDIO_UI_ARCHITECTURE.md`](DSD_AUDIO_UI_ARCHITECTURE.md) | v1 audit. Superseded by COMPATIBILITY and ARCHITECTURE. |
| [`DSD_VST3_ARCHITECTURE.md`](DSD_VST3_ARCHITECTURE.md) | Still valid for the plugin rack (RCU list, crossfaded bypass) until M2 moves racks into graph nodes. |
| [`DSD_UI_DESIGN_SYSTEM.md`](DSD_UI_DESIGN_SYSTEM.md) | v1 tokens. Superseded by SPEC_UI_REWORK section 3 from M5. |
| [`DSD_TEST_PLAN.md`](DSD_TEST_PLAN.md) | v1 test report. Background only. |
| [`proposals/DSD-MIXER-V2-PROPOSAL.md`](proposals/DSD-MIXER-V2-PROPOSAL.md) | Approved proposal (Indonesian) that this set implements. Not normative. |
| [`proposals/DSD-MIXER-V2-UI-AUDIT.md`](proposals/DSD-MIXER-V2-UI-AUDIT.md) | UI audit and hands-on test (Indonesian) with screenshots in `proposals/ui-audit/`. Not normative. |
