# ADR-0005: Control protocols: DSDCP v2 beside v1, OSC, TLS, no message-thread hop

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

DSDCP v1 runs commands through `MessageManager::callAsync` (jitter) and has weak authentication
(COMPATIBILITY B3, B9). Streamer tools speak OSC, obs-websocket 5 and the VTube Studio API.

## Decision

DSDCP v2 over WebSocket (with `wss://`, pairing, roles, lockout) on the same port as v1, which keeps
working; OSC over UDP and TCP; OBS and VTube Studio as clients; Companion through a module speaking
DSDCP v2. All of them parse on their own thread and enqueue straight to the engine
(SPEC_CONTROL_PROTOCOLS).

## Consequences

- Existing web clients keep working.
- Facility protocols (NMOS IS-12, Ember+, AES70) are optional in M8 and map onto the same store.
