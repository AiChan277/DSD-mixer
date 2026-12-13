# Rules for agents working on DSD Mixer

DSD Mixer is MIT-licensed (see `LICENSE`, Copyright (c) 2026 Rachel). These rules apply to every
agent (Antigravity, Claude, or a person) implementing DSD Mixer v2 on the owner's behalf. They are
strict so that every "done" can be checked by a command.

## 1. Read order before writing code

0. External implementation agents (Antigravity and others) start with
   [`docs/AGENT_BRIEF_ANTIGRAVITY.md`](docs/AGENT_BRIEF_ANTIGRAVITY.md).
1. [`TASKS.md`](TASKS.md): find the first unchecked task of the current milestone. Work in order
   unless the task says it may run in parallel.
2. The spec sections the task cites. Specs are normative: if code and spec disagree, the spec wins
   until an ADR changes it. The map of documents and which one owns each topic is
   [`docs/README.md`](docs/README.md).
3. [`docs/STATUS.md`](docs/STATUS.md) (what is open), [`docs/adr/`](docs/adr/) (decisions you must not
   undo), [`docs/dependencies_allowlist.toml`](docs/dependencies_allowlist.toml) (what you may depend on).
4. [`docs/COMPATIBILITY.md`](docs/COMPATIBILITY.md) for the known defects of v1.2 with file and line.

## 2. Hard rules (a violation means the task is not done)

| Id | Rule |
|---|---|
| R-01 | **No fake completion.** Tick a box in `TASKS.md` only when the task's targeted Accept check passes on this machine and the commit contains the code and test evidence (the full gate and milestone snapshot set run once per milestone under R-03 / R-08). Never tick partial work. |
| R-02 | **No placeholders in finished code**: no empty function bodies, no hard-coded return values that pretend to work, no disabled or skipped tests, no `#if 0`. A path that is not implemented yet returns an explicit error naming the owning task and is listed in `docs/STATUS.md`. A to-do marker carries a task id: `// TODO(M3-04): ...`. |
| R-03 | **Targeted build/tests per task; full gate once per milestone** (Owner decision 2026-12-13, effective M3 onward: *"Per milestone: implement ALL tasks of the milestone first. During implementation only build and run the unit tests you need; do not run the full gate, snapshot gallery or 3-scale snapshot sets per task."*): build and run the relevant targeted unit tests during each task; run the full `.\tools\ci.ps1` gate once at the end of the milestone and fix any failures in `M<n>: fix ...` commits. |
| R-04 | **Real-time safety** (ARCHITECTURE section 3): no allocation, lock, file or network I/O, logging, `MessageManager` call or unbounded loop on the audio thread or DSP worker threads. Use the queues and atomics of ARCHITECTURE section 4. |
| R-05 | **Specs first.** Behaviour not described in a spec is written into the owning spec (same commit) before or together with the code. |
| R-06 | **One task id per commit** (required for `git bisect`), message `M3-02: implement PresetManager and built-in modes`, with a short commit body (no per-task full gate output). Milestone-end gate fixes use `M<n>: fix ...`. No unrelated changes. No `--no-verify`. |
| R-07 | **The channel strip layout is frozen.** Do not move, resize, add or remove any control in `Source/UI/ChannelStrip.*` or in its Rust re-implementation (`ui/dsd-widgets`, ADR-0010), or change its look. Rendering fixes that keep the layout (font, label text, scale labels) need a task that says so and before/after snapshots. A new indicator on the strip needs an ADR approved by the owner. **Exception (Owner decision 2026-12-13, M5-05 onward, ADR-0008)**: inside the Rust channel strip (which must match JUCE 1:1 on geometry within +/-1 px, controls, colours, fonts, labels, meter, knob, and fader), ONLY the interior of the "display panel" (the dark rounded panel directly below the input source selector, keeping its position and outer size) may be redesigned in look and content; everything else (`None` source dropdown above it, `GAIN` label, gain value box, gain knob with `-20/+20` scale, and all controls below) stays 1:1, and the `SSIM >= 0.99` gate excludes ONLY the display panel rectangle while enforcing full SSIM and `+/-1 px` geometry on the rest of the strip (show before/after snapshots in the M5 PR; never loosen any other check per R-12). |
| R-08 | **UI changes need snapshots (once per milestone)**: at the end of any milestone whose tasks change UI pixels, generate before/after PNGs once for the whole milestone under `docs/phases/snapshots/M<n>/` from `--snapshot` at the DPI and widths of SPEC_UI_REWORK section 8 (do not generate 3-scale snapshot sets per task). |
| R-09 | **Dependencies** only from `docs/dependencies_allowlist.toml` at the pinned version. A new dependency needs an allowlist entry with licence and purpose; a new licence family needs an ADR. GPL and AGPL code is never copied, linked or translated (the product stays MIT, ADR-0007). Rust crates too: pinned in `ui/Cargo.lock`, licences checked by `cargo deny`. |
| R-10 | **No emoji or pictographs** anywhere: code, comments, docs, commit messages, UI strings. |
| R-11 | **No secrets or personal data** in the repository: no PINs, certificates, keys, signing material, e-mail addresses, machine names. Signing material for the driver (SPEC_VIRTUAL_DEVICE) stays outside the repository. |
| R-12 | **Do not weaken a gate** (lower a tolerance, skip a test, widen a latency budget) to get green. If a gate is wrong, fix it in its own commit with a reason. |
| R-13 | **Backward compatibility**: sessions (`.dsd`), `scenes.json` and routing presets written by v1.2 must load in every later build (COMPATIBILITY section 5). A format change ships with a migration and a test that loads a v1.2 fixture. |
| R-14 | **Milestone report**: at the end of each milestone write a short `docs/phases/M<n>-report.md` (gate output summary, measured numbers against ARCHITECTURE section 9, open items) and update `docs/STATUS.md` in the same commit. |
| R-15 | **One source per topic**: every fact lives in the document `docs/README.md` names as its owner. Others link to it and never restate it. Status lives only in `docs/STATUS.md` and the `TASKS.md` checkboxes. |
| R-16 | **Do not touch the owner's machine state** beyond the task: back up `%APPDATA%\DSDMixer` before running the app interactively and restore it after; never change Windows audio defaults, install drivers, or enable test signing without asking the owner (SPEC_VIRTUAL_DEVICE section 7). |
| R-17 | **Commit and push** only on the working branch named in the brief; never force-push `main`; open a pull request per milestone. |
| R-18 | **Engine and UI stay separate processes** (ADR-0010). The UI never links engine code, never touches audio devices or session files, and talks to the engine only through the local link. Nothing the engine needs to keep audio and remotes running may depend on the UI process. |

## 3. Definition of done for a task

1. The code implements every bullet of the task and the spec sections it cites.
2. Targeted unit/protocol/UI tests in `Tests/` cover the behaviour and pass in the local build
   (full `.\tools\ci.ps1` and snapshot gallery run once at milestone end per R-03 / R-08).
3. The `TASKS.md` box is ticked in the same one-task-id commit with a short commit body.

## 4. Definition of done for a milestone

All tasks ticked, `.\tools\ci.ps1` run once in full at the end of the milestone with any failures
resolved in `M<n>: fix ...` commits, the milestone's Verification Gate in `TASKS.md` run with every
criterion met, milestone snapshots generated once if UI pixels changed, short report (R-14) written,
`docs/STATUS.md` updated, and a pull request opened. Then start the next milestone (`v2/M<n+1>`) right
away unless blocked by an owner decision (Section 5).

## 5. When blocked

- **Spec gap**: write the smallest consistent rule into the owning spec, mark it `OPEN-Q` in
  `docs/STATUS.md`, continue.
- **Owner decision needed** (licence, hardware, signing, anything in STATUS "Owner decisions"): stop
  that task, write the question with options and your recommendation into STATUS, continue with the
  next task that does not depend on it.
- **Third-party build failure**: record the exact error in the milestone report, try the fallback the
  ADR names, never stub around it silently.

## 6. Commands

```powershell
# environment (once per shell)
cmd /c '"D:\VS2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && set' | ForEach-Object { if ($_ -match '^(.*?)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target all
.\build\AudioEngineTests.exe
.\build\ControlProtocolTests.exe
& ".\build\DSDMixer_artefacts\Release\DSD Mixer.exe" --quit-after=6
& ".\build\DSDMixer_artefacts\Release\DSD Mixer.exe" --snapshot=<relative-folder>   # run with the working directory set to the parent folder

.\tools\ci.ps1            # all gates (after M0-02)
.\tools\ci.ps1 -Quick     # iterate

# Rust UI (from M5-01; stable toolchain, x86_64-pc-windows-msvc)
cargo build --release --manifest-path ui\Cargo.toml
cargo test --manifest-path ui\Cargo.toml
& ".\ui\target\release\dsd-mixer-ui.exe" --snapshot=<folder> --state=Tests\fixtures\ui_state_v1.json
& ".\build\DSDMixer_artefacts\Release\DSD Mixer.exe" --remote-only   # engine without UI
```

Notes: `JUCE/` is a gitlink without `.gitmodules`; in a git worktree create a junction to the main
checkout (`mklink /J <worktree>\JUCE D:\Project\DSD-mixer\JUCE`). A hung test executable keeps its file
locked (LNK1104): stop it before rebuilding. Exact paths of the test executables are whatever
`cmake --build` reports; `tools/ci.ps1` resolves them.
