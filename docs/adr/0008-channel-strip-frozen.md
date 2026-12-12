# ADR-0008: The channel strip layout is frozen

| Field | Value |
|---|---|
| Status | Accepted |
| Date | 2026-12-12 |
| Deciders | Rachel (AiChan277) |

## Context

The owner requires that the channel strip stays exactly as it is while the rest of the UI is
reworked.

## Decision

`Source/UI/ChannelStrip.*` (and, after ADR-0010, its Rust re-implementation in `ui/`) keeps layout, controls, sizes and look (AGENTS R-07). Only the rendering
fixes listed in SPEC_UI_REWORK section 2 are allowed, each with before/after snapshots and a
pixel-identity check on everything else (G-UI-4). New indicators on the strip need a new ADR approved
by the owner.

## Consequences

Information that does not fit the strip (ducking gain reduction, recall-safe state, loudness per
channel) is shown in panels.

## Amendment (ADR-0010, 2026-12-12)

When the strip is re-implemented in the Rust UI, pixel identity with the JUCE strip is not achievable
because the text rasterizers differ. The gate becomes: every control at the same position and size
(+/- 1 logical px) from a geometry dump, the same image assets, and SSIM >= 0.99 per strip against the
JUCE baseline of `Tests/ui-baselines/v1.2/` (SPEC_UI_REWORK 8, G-UI-4). The owner approves the first
side-by-side comparison.
