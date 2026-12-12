# ADR-0001: Keep the JUCE 8 / C++20 / CMake stack

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

v1.2 is built on JUCE 8 (8.0.6), C++20, CMake with Ninja and MSVC (`D:\VS2022\BuildTools`), IXWebSocket for
the remote server, and two test executables (`AudioEngineTests`, `ControlProtocolTests`). The engine
code is of good quality (lock-free plugin rack, MMCSS scheduler, adaptive resampling FIFOs).

## Decision

v2 is an evolution of this code base, not a rewrite in another stack. New engine parts (graph,
parameter store, snapshot engine) are added beside the old ones and replace them task by task, with
tests proving identical output where behaviour must not change.

## Consequences

- Amended by ADR-0010: the engine stays JUCE/C++; the UI moves to a separate Rust (vizia) process.
  The JUCE UI remains the shipping UI until the Rust UI reaches parity.
- `JUCE/` remains a gitlink; worktrees need the junction described in AGENTS section 6.
- Tests stay in plain executables with `CHECK()`; `tools/ci.ps1` (M0-02) runs them.
