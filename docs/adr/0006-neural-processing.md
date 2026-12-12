# ADR-0006: Neural processing through ONNX Runtime with licence-checked models

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

Noise suppression and voice activity detection are core for VTubers (SPEC_CREATOR 2). DeepFilterNet
(MIT or Apache-2.0) and RNNoise (BSD-3-Clause) qualify; many separation models do not.

## Decision

Neural models run through ONNX Runtime (MIT) on the CPU, on DSP worker threads, with fixed buffers
allocated at prepare time. A model is admitted only when both its code and its weights allow
commercial redistribution; the allowlist records both licences. Weights larger than 20 MB are
downloaded on first use with a pinned SHA-256 instead of being committed.

## Consequences

- DeepFilterNet 3 is the default suppressor, RNNoise the fallback.
- Vocal removal in the player ships only if a qualifying model exists.
- Model latency is reported to plugin delay compensation.
