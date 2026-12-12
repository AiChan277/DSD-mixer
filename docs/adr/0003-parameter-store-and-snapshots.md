# ADR-0003: Central parameter store and compiled snapshots for presets under 10 ms

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

The owner requires preset recall of every setpoint in under 10 ms, triggered over the network. v1.2
scenes parse JSON on the message thread and gains smooth with a 15 ms time constant (COMPATIBILITY
B6, B9, D4), so the requirement cannot be met by tuning.

## Decision

All controllable values live in one parameter store with stable ids (ARCHITECTURE 6). A preset is
compiled off the audio thread into a sorted array of targets and applied by the audio thread at the
start of the next block with linear ramps (ARCHITECTURE 7). Network commands reach the engine without
passing the message thread. The guarantee is p99 < 10 ms at block sizes <= 256 at 48 kHz.

## Consequences

- UI, remote, presets, undo and automation share one write path.
- Third-party plugin state is best effort unless the plugin is marked for dual-instance crossfade
  (owner decision D-3 may change the default).
- The default block size becomes 128 samples.
