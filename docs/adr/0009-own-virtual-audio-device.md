# ADR-0009: Ship DSD's own virtual audio device

| Field | Value |
|---|---|
| Status | Accepted by the owner on 2026-12-12 |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

Streamers rely on VB-Cable or Voicemeeter to route application audio. The owner approved building
DSD's own device (proposal item P4-8).

## Decision

A WaveRT virtual audio driver derived from the Microsoft SysVAD sample (MIT), with six endpoints and a
shared-memory data path to the engine (SPEC_VIRTUAL_DEVICE). Released with attestation signing under
the owner's EV certificate. Built in milestone M9 after the engine graph is stable.

## Consequences

- Kernel work is tested only in a VM or on a test machine; the agent never changes boot or signing
  settings on the owner's machine.
- VB-Cable, Voicemeeter and app capture remain supported as fallbacks.
