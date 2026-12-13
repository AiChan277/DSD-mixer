# DSD Mixer Remote Control (`WebClient`)

Browser remote control surface speaking `DSDCP v2` over `wss://` or `ws://` (`SPEC_CONTROL_PROTOCOLS` 4.2, `SPEC_UI_REWORK` 10), styled directly from `WebClient/tokens.css` (generated from `ui/dsd-tokens/tokens.toml`).

## Features

- **DSDCP v2 + Pairing:** Supports one-time QR pairing payloads (`url`, `code`, `fingerprint`), 256-bit `deviceToken` persistence, and 6-digit PIN pairing over Wi-Fi (`wss://` / `ws://`) or USB (`adb reverse tcp:9100 tcp:9100`).
- **Tablet Mixer Layout:** Preset bar (`Singing`, `Chat`, `Narrator`, `Radio`, and user presets), banked console strips across channels 1-32, Groups, Aux, Matrix, Outputs, Master/Monitor, 20 Hz peak/RMS meters, and loudness/DSP telemetry.
- **Button Deck Layout:** High-contrast responsive touch deck for phone and tablet screens.
- **Zero-dependency serving & test:** Run `python WebClient/serve.py 8080` or host statically and connect with query overrides (`?url=wss://host:9100&code=...&layout=tablet`). Run `node WebClient/test_dsdcp_v2.mjs` (against a built `Release` binary) to verify live DSDCP v2 protocol interop.
