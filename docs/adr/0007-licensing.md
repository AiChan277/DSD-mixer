# ADR-0007: The product stays MIT; no GPL or AGPL code

| Field | Value |
|---|---|
| Status | Accepted; owner decision D-1 may change the licence |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

DSD Mixer is MIT (`LICENSE`). Several attractive audio libraries are GPL (Rubber Band, some ASIO SDK
terms, many plugins). The framework itself, JUCE 8.0.6, is dual-licensed: AGPLv3 or the commercial
JUCE 8 licence (which has a free tier below a revenue limit). Distributing an MIT binary that links
JUCE under the AGPLv3 option is not possible; the release must rely on the owner's JUCE 8 licence.

## Decision

Only dependencies whose licence is compatible with distributing DSD Mixer under MIT are used: MIT,
BSD, Apache-2.0, zlib, ISC, OFL for fonts, Boost, and vendor SDKs under their own redistribution
terms (JUCE 8 under the owner's commercial JUCE 8 licence tier, ASIO under Steinberg's proprietary
agreement). The owner confirms the JUCE 8 licence tier (owner decision D-1 in STATUS); until then the
agent publishes no release builds. GPL and
AGPL code is never copied, linked or translated. Every dependency is listed in
`docs/dependencies_allowlist.toml` with licence, version and purpose.

## Consequences

Rust crates (ADR-0010) follow the same rule: MIT, Apache-2.0, BSD, zlib, ISC, Unicode or MPL-2.0
(file-level copyleft, unmodified use only); `cargo deny` checks licences in `tools/ci.ps1`.


Time and pitch processing uses Signalsmith Stretch or own code; pitch tracking is own code.
