# ADR-0004: Audio backends: ASIO, WASAPI exclusive, IAudioClient3

| Field | Value |
|---|---|
| Status | Accepted; ASIO part waits for owner decision D-2 |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

Singers need monitoring round trips under 10 ms. v1.2 builds with `JUCE_ASIO=0` and forces secondary
devices to shared mode (COMPATIBILITY G1). The primary device already offers JUCE's WASAPI Exclusive
and Low Latency types.

## Decision

- WASAPI shared with IAudioClient3 low-latency periods, WASAPI exclusive for primary and secondary
  devices: implemented in M4.
- ASIO for the primary device: enabled with the Steinberg ASIO SDK under Steinberg's proprietary
  licence agreement, which the owner signs. The GPLv3 licence option of the SDK is never used, because
  the product is MIT (ADR-0007). The SDK files are not committed if the agreement forbids it; the
  build fetches them from a path set by the owner.

## Consequences

- Until the owner signs, the ASIO task stays blocked in STATUS and the rest of M4 proceeds.
- Latency accounting (ARCHITECTURE 9.2) covers every backend.
