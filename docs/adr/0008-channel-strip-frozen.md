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

## Amendment (2026-12-13: Display Panel Exception, M5-05 Onward)

Owner decision (2026-12-13) for the Rust channel strip (`M5-05` onward):

> 1. The Rust channel strip must be 1:1 with the current JUCE strip: same geometry (+/-1 px from
>    `--dump-strip-geometry`), same controls, colours, fonts, labels, meter, knob and fader look.
>    The prototype strip in the M5-02 spike is NOT the target; rebuild it from the JUCE strip.
> 2. ONE exception, the "display panel": the dark rounded panel at the top of the strip, directly
>    below the input source selector. It contains the clip LED, the "CH 01" badge, the "0.0 dB" value,
>    the channel name ("MIC 01"), the "IN: -oo dBFS" readout and the small horizontal input meter with
>    its scale (-60 ... 0). Everything inside that panel may be redesigned (look and content). The
>    panel keeps its position and outer size.
> 3. Everything else stays 1:1 and must NOT change: the input source selector above the panel
>    ("None" dropdown), the GAIN label, the gain value box, the gain knob with its -20/+20 scale, and
>    every control below (pan, buttons, fader, meters, etc.).
> 4. In the strip SSIM >= 0.99 check exclude ONLY the display panel rectangle; the rest of the strip
>    keeps the full check and the +/-1 px geometry check. Do not loosen anything else (R-12).
> 5. Show before/after snapshots of the new display panel in the M5 PR.
