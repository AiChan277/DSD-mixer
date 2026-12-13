# Milestone M3 Report - Preset Switcher and network control

| Field | Value |
|---|---|
| Milestone | M3 Preset Switcher and network control (ARCH 7, 9.1, 12.4; SPEC_PRESET_SWITCHER; SPEC_CONTROL_PROTOCOLS; UI 4.1) |
| Branch | `v2/M3` (from `v2/M2` at `9611f90`) |
| Date | 2026-12-13 |
| Status | Complete; full `.\tools\ci.ps1` gate passes |

## 1. Completed Tasks and Review Fixes

All eleven tasks `M3-01` through `M3-11` in [TASKS.md](../../TASKS.md) and all four M1/M2 owner review items (plus per-milestone CI workflow update in `AGENTS.md`) are committed on `v2/M3`:

| Item | Commit | Summary |
|---|---|---|
| M3-01 Snapshot engine | `57c4aa7` | Lock-free `CommandRing` / `EventRing`, off-RT `CompiledSnapshot`, block-start apply, dB/LogFreq ramps, scope + recall-safe bitsets, sequence dedup, same-block later-wins, RCU plan swaps. |
| Workflow rule update | `a3d363e` | Updated [AGENTS.md](../../AGENTS.md) (`R-03`, `R-06`, `R-08`, `R-14`, sections 3/4) per owner workflow decision. |
| M1/M2 review fix (c) | `f4acab3` | Replaced pointer comparison in `AudioChannel` source swap detection with a monotonic swap sequence counter (`ABA` safe). |
| M1/M2 review fix (b) | `7759389` | Removed audio-thread `setSize()` fallbacks in `MixBusNode::clearBuffer`, `VcaBusNode`, and `AudioEngine`; chunk oversize blocks to prepared size. |
| M1/M2 review fix (a) | `3cd40fc` | Moved `reclaimRetiredResources()` and `pollAppCaptureRebindIfDue()` to engine-owned housekeeping thread (`AudioEngine`); verified without `MainView`. |
| M1/M2 review fix (d) | `8aacf0c` | Regenerated `Tests/fixtures/v1_2_*` from real `v1.2.0` (`main` at `7444aca`) build and verified exact audio match (`maxDiff = 0`). |
| M3-02 Preset manager | `56d6219` | Implemented `PresetManager` with built-in modes (`Singing`, `Chat`, `Narrator`, `Radio`), roles, scope/recall-safe, modified flag (`PR-7`), JSON persistence, and 8-slot `scenes.json` migration. |
| M3-03 Off-message-thread control | `0983106` | Moved `ControlServer` dispatch off JUCE message thread straight to `ParamStore` / `CommandRing`, moved `StateObserver` to a background thread; verified during modal `MessageManager` block (`maxAckMs = 5.5385 ms`). |
| M3-04 DSDCP v2 protocol | `bbd5e39` | Added v1+v2 coexistence, v2 `seq`/`appliedAtSample`/`latencyMs` envelopes, `param.*`, `preset.*`, `source.*`, `plugin.*`, `route.set`, `loudness.*`, `limiter.set`, `duck.rule.set`, `system.info`, explicit `5010` stubs, and topic events. |
| M3-05 OSC 1.0 server | `252b9e2` | Added `OscCodec` (`i/f/s/T/F/N/d`, `-inf`, bundles, RFC 1055 SLIP, 8 KiB cap) and `OscServer` (UDP 9000, TCP/SLIP 9001, off by default, IP allowlist, optional param + 10 Hz meter feedback). |
| M3-06 wss:// via Mbed TLS | `c2ed916` | Pinned Mbed TLS `3.6.3`, patched IXWebSocket multi-socket cleanup, added `TlsIdentityManager` (ECDSA P-256 self-signed X.509 v3 in `%APPDATA%\DSDMixer\tls\`, SHA-256 pinning). |
| M3-07 QR pairing, tokens, roles | `f86c55d` | Pinned Nayuki `qrcodegen` `1.8.0`, added one-time pairing codes, SHA-256 256-bit device tokens, `Control`/`Operator`/`View` roles, 500 cmd/s rate limit, and QR preview in `ControlServerDialog`. |
| M3-08 Parser fuzzing | `2bdfada` | Added 64-level JSON nesting guard to `DSDCPSerializer::parseFrame`, documented under `CP-5`, and fuzzed `1,000,000` inputs each on DSDCP JSON, OSC packet, and SLIP decoders (`3,000,000` total in `5.6557 s`, 0 crashes/hangs). |
| M3-09 Recall & command timing | `910b288` | Added QPC network-receipt timestamps (`ScopedReceiveTimestamp`), non-evicting 13-bucket `recallHistogram` and `commandHistogram` telemetry (`system.info` and `"system"` events), and headless loopback benchmarks. |
| M3-10 TopBar preset bar | `6d32353` | Rebuilt `TopBar` with flex 3-zone layout, 4 mode chips + user presets, `PR-7` active accent + modified dot, recall tooltip, `Ctrl+1..9` shortcuts, overflow `MORE` menu, deterministic snapshot QR state, and `G-UI-6` overlap checks. |
| M3-11 Remote-only engine mode | `809c02d` | Implemented `--remote-only` startup without `MainWindow`, auto-started DSDCP + OSC (`127.0.0.1`), updated `DSDSystemTray` with `"Open UI"`, and verified DSDCP v2 + OSC + `--quit-after` end-to-end. |
| M3 TopBar polish & snapshots | `0946fd5` | Applied flat dark `ShellButtonLookAndFeel` tokens to `TopBar` buttons, updated `Tests/ui-baselines/v1.2/`, and stored `docs/phases/snapshots/M3/{before,after}/`. |

### Fixture Authenticity Confirmation (Review Item d)

All four legacy compatibility fixtures under `Tests/fixtures/` (`v1_2_session.dsd`, `v1_2_scenes.json`, `v1_2_routing.dsdroute`, `v1_2_session_ref.f32`) were generated from the authentic `v1.2.0` (`main` commit `7444aca`) serializers and audio engine in commit `8aacf0c`, not hand-written. Both `M1-10` and `M2-01` verify `maxDiff = 0` (`< 1e-6`) after the v1.2 15 ms RC smoother settles.

## 2. Full Verification Gate Output (`.\tools\ci.ps1`)

| Gate | Scope | Result |
|---|---|---|
| CMake configure & Release build | `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build build --target all` | PASS |
| `AudioEngineTests.exe` | Core DSP, v1.2 compat, M0/M1/M2 suites, M3 review fixes, `M3-01`, `M3-02` | PASS (`0` failures) |
| `ControlProtocolTests.exe` | Stages A..U, M1-07, M2-02/03, `M3-03..M3-09`, `M3-11` (`DSD Mixer.exe --remote-only`) | PASS (`0` failures) |
| `UITests.exe` | M0/M1/M2 UI suites, `M3-10` (preset bar, `Ctrl+1..9`, `G-UI-6` zero-overlap), `M3-11` tray `"Open UI"` | PASS (`0` failures) |
| Smoke launch | `DSD Mixer.exe --quit-after=6` (with `%APPDATA%\DSDMixer` backed up/restored) | PASS (exit `0`) |
| Snapshot gallery (`G-UI-2/3/4`) | 54 PNGs across `scale_1.0`, `scale_1.5`, `scale_2.0` vs `Tests/ui-baselines/v1.2/` | PASS (`54/54` match; `channel_strip.png` SHA-256 identical across all 3 scales) |
| No-emoji grep gate (`R-10`) | 183 files scanned | PASS (`0` hits) |

## 3. Measured Numbers Against ARCHITECTURE Section 9

Measured during the final full `.\tools\ci.ps1` Release run on `0946fd5`:

| Metric | Target | Measured (Release) | Details |
|---|---|---|---|
| Preset recall, loopback @ 256 samples, 48 kHz (`M3-09`, `ARCH 9.1`) | `p99 < 10 ms` | `p50 = 2.9972 ms`, `p99 = 5.3737 ms`, `max = 5.3916 ms` (`wsRttP99 = 7.3154 ms`) | `n = 300` randomized-phase loopback recalls (`DSDCP v2` + `OSC`) |
| Remote fader command @ 256 samples, 48 kHz (`M3-09`, `ARCH 9.3`) | `p99 < 10 ms` | `p50 = 4.1982 ms`, `p99 = 5.2560 ms`, `max = 5.3999 ms` (`wsRttP99 = 7.1045 ms`) | `n = 300` randomized-phase `param.set` / OSC commands |
| Preset recall, loopback @ 128 samples, 48 kHz (`M3-09`, `PRESET 10`) | `p99 < 7 ms` | `p50 = 1.3851 ms`, `p99 = 2.7253 ms`, `max = 2.7928 ms` (`wsRttP99 = 4.3527 ms`) | `n = 300` randomized-phase loopback recalls (`DSDCP v2` + `OSC`) |
| Remote fader command @ 128 samples, 48 kHz (`M3-09`) | `p99 < 7 ms` | `p50 = 1.5671 ms`, `p99 = 2.6498 ms`, `max = 2.6651 ms` (`wsRttP99 = 4.2440 ms`) | `n = 300` randomized-phase `param.set` / OSC commands |
| 10,000-recall & command histogram stress (`PRESET 10`) | Zero drops / zero eviction at 10k | `count = 10000` (exact bucket sum `10000`), `p99 = 0.0172 ms` recall, `0.0141 ms` cmd | `CommandRing` overflow count `= 0` |
| Parser fuzz throughput (`M3-08`, `CTRL CP-5`) | 1M inputs/parser, 0 crash/hang | `3,000,000` inputs (`1M` DSDCP JSON + `1M` OSC + `1M` SLIP) in `5.6557 s` | Oversize (>64 KiB DSDCP / >8 KiB OSC & SLIP) and JSON nesting >64 rejected |
| 32-ch V2 DSP load @ 128 samples, 48 kHz (`ARCH 9.3`) | `< 35 %` | `6.19 %` (`mean = 0.1650 ms`, `p50 = 0.1598 ms`, `p99 = 0.3487 ms`) | 32 ch, 4 vocal chains, 8 aux, limiters, loudness |

## 4. Live LAN Demo Script (Second-Device OSC Recall)

Run DSD Mixer on the host PC (e.g. `192.168.18.3`) with `--remote-only` or normal UI and add the second device's LAN IP to the OSC allowlist (`OscServer::setClientAllowlist`), then run from any Python 3 device on the same LAN:

```python
import socket, struct

HOST = "192.168.18.3"  # DSD Mixer host LAN IP
PORT = 9000

def pad4(b: bytes) -> bytes:
    rem = (-len(b)) & 3
    return b + (b"\x00" * rem)

def osc_msg(addr: str, tags: str, *args) -> bytes:
    out = pad4(addr.encode("ascii") + b"\x00")
    out += pad4(("," + tags).encode("ascii") + b"\x00")
    for t, v in zip(tags, args):
        if t == "s":
            out += pad4(v.encode("utf-8") + b"\x00")
        elif t == "f":
            out += struct.pack(">f", float(v))
        elif t == "i":
            out += struct.pack(">i", int(v))
    return out

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.sendto(osc_msg("/dsd/preset/recall/name", "s", "Singing"), (HOST, PORT))
sock.sendto(osc_msg("/dsd/ch/1/fader", "f", -6.0), (HOST, PORT))
sock.sendto(osc_msg("/dsd/preset/recall/name", "s", "Radio"), (HOST, PORT))
```

## 5. Open Items

- M3 snapshot updates (`control_server.png` QR pairing UI, `main_view_*.png` TopBar preset bar) await owner PR review of `v2/M3`.
- Owner decisions `D-2` (Steinberg ASIO SDK path before `M4-02`) and `D-6` (VM/WDK/EV signing before `M9`) remain open; next milestone `v2/M4` begins with `M4-01` (WASAPI exclusive + event-driven timing).
