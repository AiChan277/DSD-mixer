# DSD Virtual Audio Device specification

| Field | Value |
|---|---|
| Document ID | DSDM-SPEC-VDEV |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative; approved by the owner on 2026-12-12 (proposal item P4-8) |
| Licence | MIT |

## 1. Goal

DSD Mixer ships its own Windows audio endpoints so applications send audio to the mixer, and the
mixer sends its buses to applications, without VB-Cable or Voicemeeter. Windows shows them as normal
playback and recording devices.

## 2. Endpoints

| Endpoint | Direction (Windows view) | In DSD Mixer |
|---|---|---|
| DSD Stream | playback | Source (apps play here: browser, media) |
| DSD Chat | playback | Source (Discord, calls); default "Guest" role |
| DSD Music | playback | Source (music player), "unlicensed" by default (SPEC_CREATOR 8) |
| DSD Game | playback | Source |
| DSD Mix Out | recording | Output: the Stream matrix, for OBS or any app |
| DSD Chat Return | recording | Output: the guest mix-minus (SPEC_BROADCAST 5), for Discord's microphone |

Format: 48 kHz, 24-bit or 32-bit float, stereo; 44.1 kHz offered for apps that need it (resampled in
the engine). Endpoint names and count are configurable in a later revision; v1 of the driver ships
these six.

## 3. Architecture

| Part | Design |
|---|---|
| Kernel driver | A WaveRT miniport derived from the Microsoft SysVAD sample (Windows-driver-samples, MIT licence), one filter per endpoint pair, KS topology with volume and mute nodes |
| Data path | Per endpoint, a cyclic WaveRT buffer mapped into user mode; DSD Mixer opens a private control device (`\\.\DSDVirtualAudio`) and receives the buffer mappings and position registers through IOCTLs. No audio passes through the Windows audio engine twice. |
| Clock | Version 1: the driver advances positions on a high-resolution timer at the nominal rate; the engine treats each endpoint like a secondary device and absorbs drift with `AdaptiveResamplingFifo`. Version 2 (later ADR): the engine drives the position so the endpoints are sample-locked to the engine clock. |
| Engine side | Source and Output node types "Virtual endpoint" (ARCHITECTURE 5.1); one capture thread per active endpoint (ARCHITECTURE 4); silence written when no app plays (RT-5) |
| When DSD Mixer is not running | playback endpoints accept and discard audio; recording endpoints deliver silence; no app error |

## 4. Install and uninstall

- A signed driver package (INF, SYS, CAT) installed by the DSD Mixer installer with `pnputil`, plus a
  root-enumerated device node.
- Uninstall removes the device node and the driver package; no leftover endpoints.
- Version checks between app and driver through an IOCTL; a mismatch disables the endpoints in the app
  with a clear message instead of crashing.

## 5. Signing

| Use | Signing |
|---|---|
| Development | test signing on a dedicated test machine or VM; never on the owner's daily machine without the owner's consent (section 7) |
| Release | EV code-signing certificate of the owner, then Microsoft attestation signing through the Partner Center hardware dashboard; optional WHQL later |

Certificates, keys and dashboard credentials never enter the repository or the agent's context
(AGENTS R-11). Signing steps that need them are done by the owner from a script the agent prepares.

## 6. Quality gates

| Gate | Pass criterion |
|---|---|
| Driver Verifier | standard settings plus I/O verification, 24 h of playback and capture with start/stop cycles: no bug check |
| Static analysis | CodeQL for drivers and the WDK static tools: no defects of severity "must fix" |
| HLK subset | audio playback and capture tests from the Windows Hardware Lab Kit relevant to a virtual device |
| Glitch test | 60 min, all endpoints active, at 128-sample engine blocks: zero glitches measured by a loopback analyser |
| Latency | app to DSD Mix Out path <= 2 engine blocks + 10 ms |
| Install cycles | 50 install/uninstall cycles leave no device nodes or driver store entries |

## 7. Development safety on the owner's machine

- Kernel bugs crash the machine. All driver testing runs in a VM (Hyper-V) or on a test machine.
- The agent never runs `bcdedit`, never enables test signing, never disables Secure Boot, never
  installs or removes drivers on the owner's machine. It writes the scripts and asks the owner
  (AGENTS R-16).

## 8. Fallback

Until the driver passes section 6, DSD Mixer keeps working with VB-Cable, Voicemeeter and app capture
(v1.2 behaviour). The Audio panel lists all of them; nothing in the engine depends on the driver.
