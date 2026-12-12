# ADR-0002: Engine as a compiled signal graph published by pointer swap

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

v1.2 routes 16 channels to 4 outputs with hard-coded constants; master and submix classes exist but
are unused (COMPATIBILITY D1, D3). Mix-minus, aux, groups and VCA need a general structure.

## Decision

The mixer is a graph of typed nodes (ARCHITECTURE 5). The message thread compiles it into an
immutable `ExecutionPlan` (topological order, parallel stages, PDC) and publishes it with an atomic
pointer swap; retired plans are freed by an epoch reclaimer. The audio thread never sees a partially
built graph.

## Consequences

- Structural edits never stall audio; value edits never recompile.
- `MasterBus`, `BusManager`, `MasterStrip` are removed (M1-10).
- v1.2 sessions map to a fixed graph (COMPATIBILITY 5).

## Alternatives rejected

Locking the routing table during edits (audio dropouts); a fixed larger matrix (still no mix-minus,
VCA or groups).
