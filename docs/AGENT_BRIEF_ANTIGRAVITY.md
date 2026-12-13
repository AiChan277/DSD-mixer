# DSDM-BRIEF-001 Implementation brief for the Antigravity agent

| Field | Value |
|---|---|
| Document ID | DSDM-BRIEF-001 |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Audience | The autonomous implementation agent (Google Antigravity or any other coding agent) |
| Status | Normative for the way of working; the technical truth is in the specs it points to |
| Licence | MIT |

---

## 0. The message to paste into Antigravity

Copy everything inside the block below into Antigravity as the first message.

```text
You are the implementation agent for DSD Mixer v2: a Windows audio mixer for VTubers and VSingers
(engine: JUCE 8.0.6, C++20, CMake + Ninja + MSVC) that we are turning into a broadcast-grade console
with presets that recall every setpoint in under 10 ms over the network. From milestone M5 the UI
becomes a separate Rust process (vizia) so the engine and remote control stay online when the UI
crashes or is being fixed (ADR-0010).
Repository: D:\Project\DSD-mixer (remote https://github.com/AiChan277/DSD-mixer, base branch main).

START
1. Read, in this order: docs/AGENT_BRIEF_ANTIGRAVITY.md (all of it), AGENTS.md, TASKS.md,
   docs/README.md, docs/ARCHITECTURE.md, docs/COMPATIBILITY.md, docs/STATUS.md. The specs in docs/
   are normative: implement what they say; if something is missing, write it into the owning spec
   first (AGENTS R-05).
2. Set up the environment of brief section 5. Use Windows PowerShell for builds.
3. Build Release and run both test suites and the smoke test (AGENTS R-03, commands in AGENTS
   section 6). All must pass before you change anything. Report what you found.
4. Create branch v2/M0 from main. Start at the first unchecked task in TASKS.md (M0-01) and continue
   strictly in order.

HOW TO WORK
- One task id per commit, message "M0-04: enable sine generator from the strip menu" with a body
  listing the commands you ran and their results. Every gate green before every commit. Tick a task
  only when its Accept check and the full gate pass on this machine.
- No fake implementations, no placeholders, no disabled tests, no weakened gates, no emoji, no
  secrets. Dependencies only from docs/dependencies_allowlist.toml; never GPL or AGPL code.
- THE CHANNEL STRIP LAYOUT IS FROZEN (AGENTS R-07, ADR-0008). Do not move, resize, add or restyle any
  control in Source/UI/ChannelStrip.*. Only the rendering fixes listed in SPEC_UI_REWORK section 2, each
  with before/after snapshots.
- Every UI change: snapshots from --snapshot at the sizes of SPEC_UI_REWORK section 8.
- Engine and UI are separate processes (AGENTS R-18, ARCHITECTURE section 12). The engine must keep
  audio and every remote protocol running with no UI at all; never make it wait for the UI.
- Before running the app interactively, back up %APPDATA%\DSDMixer and restore it afterwards. Never
  change Windows audio defaults, never install drivers, never touch boot or signing settings.
- Real-time code follows ARCHITECTURE section 3: nothing on the audio thread allocates, locks, logs or
  waits.
- At the end of each milestone: run its Verification Gate, write docs/phases/M<n>-report.md, update
  docs/STATUS.md, push the branch, open a pull request to main, and STOP for my review. Start the next
  milestone on a new branch v2/M<n+1> only after I merge.
- When blocked by something only I can decide (items in docs/STATUS.md section 2, or anything about
  licences, money, hardware, signing, deleting my files): write the question with options and your
  recommendation into STATUS, tell me, and continue with the next task that does not depend on it.

WHAT MATTERS MOST
- Preset Switcher (Singing, Chat, Narrator, Radio + user presets): every setpoint, p99 < 10 ms from
  network packet to the first changed output sample at 48 kHz and <= 256 samples, triggered from
  DSDCP v2, OSC, OBS, VTube Studio, Companion and MIDI (docs/SPEC_PRESET_SWITCHER.md).
- No clicks, no dropouts, no crashes on air: fix COMPATIBILITY sections 1 and 2 before new features.
- A professional, calm UI around the unchanged strip: tokens only, no decorative effects
  (docs/SPEC_UI_REWORK.md section 9).

Begin now with steps 1 to 3, report the gate result and the environment you found, then implement
M0-01 (which ends by asking me to approve the cleanup list) and continue with M0-02.
```

## 1. Mission and what "finished" means

DSD Mixer v2 is finished when milestones M0 to M7 and M9 in `TASKS.md` are ticked, every Verification
Gate passed, and the targets of ARCHITECTURE section 9.3 are measured and recorded in `docs/STATUS.md`.
M8 is finished when the items the owner chose (STATUS D-5) are ticked.

## 2. Where the project stands

The single source for progress is `docs/STATUS.md` with the checkboxes in `TASKS.md`. This brief does
not repeat state so it cannot go stale.

## 3. Read order

1. This brief.
2. `AGENTS.md` (rules R-01 to R-18, definition of done, when blocked, commands).
3. `TASKS.md`.
4. `docs/README.md` (who owns which fact).
5. `docs/ARCHITECTURE.md`, then the spec the task cites.
6. `docs/COMPATIBILITY.md` (what is broken in v1.2, with file and line).
7. `docs/adr/0001` to `0010`.
8. `docs/STATUS.md`, `docs/dependencies_allowlist.toml`, `docs/REFERENCES.md`.
9. For background only: `docs/proposals/` (the approved proposal and UI audit, in Indonesian, with
   screenshots in `docs/proposals/ui-audit/`).

## 4. Assessment: order, risks, advice

The specs are the rules; this section is advice.

- **Fix before you build.** M1 removes crash and click risks that would otherwise contaminate every
  later measurement. Do not start the graph (M2) on top of B1 and B5.
- **The graph is the critical path.** M2 is the largest change. Land it behind the old engine first:
  render the same session through both and compare buffers (M2-01 Accept). Only then delete the old
  routing.
- **Measure recall time early.** Build the loopback timing client of M3-09 as soon as M3-01 works, so
  every later change shows its effect on p99.
- **Snapshots protect the strip.** The gallery of M0-03 is your safety net for AGENTS R-07; never
  update a baseline to make a diff go away.
- **Threading pitfalls already found on this machine**: C++20 `std::atomic::wait/notify_one` lost a
  wake-up with this toolchain, so the scheduler uses Win32 events; any `juce::Timer` owned by a static
  singleton crashes at exit unless released in `DSDApplication::shutdown()`; a hung test executable
  locks its file (LNK1104).
- **The process split is the reliability feature.** Build `--remote-only` (M3-11) early and test it
  often; in M5 the supervisor test (kill the UI during a render) is the proof the owner asked for.
- **vizia is pre-1.0.** Do the M5-02 spike honestly; if it misses a criterion, report it and propose
  the egui fallback instead of working around it.
- **Risky areas**: TLS on the WebSocket server (M3-06), ASIO licensing (owner-gated), neural models
  (CPU budget), the kernel driver (M9; VM only).

## 5. Environment

| Item | Value |
|---|---|
| OS | Windows 11 |
| Compiler | MSVC from Visual Studio 2022 Build Tools at `D:\VS2022\BuildTools` (`VC\Auxiliary\Build\vcvars64.bat`) |
| Build | CMake 3.22+, Ninja; `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` |
| Framework | JUCE 8.0.6 in `JUCE/` (gitlink, no `.gitmodules`); in a worktree create a junction to the main checkout |
| Fetched at configure time | IXWebSocket v11.4.6 |
| Rust | stable 1.100, `x86_64-pc-windows-msvc`, already installed; cargo workspace `ui/` from M5-01 |
| Test executables | `build\AudioEngineTests.exe`, `build\ControlProtocolTests.exe` |
| App | `build\DSDMixer_artefacts\Release\DSD Mixer.exe`; flags `--quit-after=<s>`, `--snapshot=<relative folder>` (run with the working directory set to the parent) |
| Live audio test | `DSD_LIVE_DEVICE_TEST=1` with "Line 1 (Virtual Audio Cable)", present on this machine |
| App data | `%APPDATA%\DSDMixer` (settings, `scenes.json`, `RoutingPresets`, crash reports in `crashes\`) |
| Monitors | the owner works with two monitors; the second runs at 200 % scaling (good for DPI testing) |

## 6. Working rules in short

AGENTS.md is authoritative. In short: one task per commit, full gate before every commit, specs first,
frozen strip, snapshots for UI, real-time rules, allowlist only, no emoji, no secrets, no weakened
gates, report per milestone, one source per topic.

## 7. Never do

- Change the channel strip layout or look outside the allowed fixes.
- Delete files in the owner's repository root without the approval of M0-01.
- Run `bcdedit`, enable test signing, disable Secure Boot, install or remove drivers, or change Windows
  audio defaults on the owner's machine.
- Use GPL or AGPL code, or the GPL option of the ASIO SDK.
- Put PINs, certificates, tokens, signing material, e-mail addresses or machine names in the
  repository.
- Force-push `main` or merge your own pull request.

## 8. Reporting

Per milestone `docs/phases/M<n>-report.md`: tasks done with commit ids, the gate output summary,
measured numbers against ARCHITECTURE 9.3, gallery diff summary with links to snapshots, open items
and owner questions. Keep it factual; say plainly what failed or was skipped.

## 8a. Owner notes log

Dated owner instructions that apply from the given time on. Read the newest first.

| Date and time | Note |
|---|---|
| 2026-12-13 19:07 (UTC+07:00) | [Addendum: strip frozen and only the surrounding UI changes; TX2 style for wireless mode with a Detailed option; routing matrix reference; study of other stream mixers](phases/M5-17-owner-brief-2026-12-13.md#5-addendum-2026-12-13-1907-utc0700-scope-wireless-mode-detailed-mode-other-stream-mixers) |
| 2026-12-13 19:00 (UTC+07:00) | [M5-17 owner brief: D-10 Option A, visual approvals, TopBar rework with DHD study](phases/M5-17-owner-brief-2026-12-13.md) |

## 9. Ringkasan untuk Rachel (Bahasa Indonesia)

- AG mulai dari M0. Di M0 ia merapikan repo (dengan persetujuan Anda), membuat `tools/ci.ps1`,
  memperluas galeri snapshot, dan memperbaiki empat bug cepat yang ditemukan saat uji langsung: Sine
  diam, roda mouse menggeser fader, dialog keluar layar, dan label basi di Performance Monitor.
- Setiap akhir milestone AG berhenti, membuka pull request, dan menunggu review Anda.
- Keputusan yang menunggu Anda ada di `docs/STATUS.md` bagian 2. Yang paling penting: lisensi JUCE 8
  (D-1), perjanjian ASIO (D-2), VM untuk driver (D-6), dan konfirmasi vizia setelah spike M5-02 (D-10).
- UI baru ditulis dengan Rust (vizia) sebagai proses terpisah mulai M5 (ADR-0010). Kalau UI crash,
  audio dan remote tetap jalan, engine menyalakan ulang UI otomatis, dan setelah 3 crash dalam 60 detik
  masuk mode remote-only. Mode `--remote-only` sudah tersedia sejak M3-11.
- Strip channel dikunci oleh AGENTS R-07 dan ADR-0008; AG hanya boleh memperbaiki render yang
  disebut di SPEC_UI_REWORK bagian 2, dengan snapshot sebelum/sesudah.
- Pesan yang ditempel ke Antigravity ada di bagian 0 di atas.
