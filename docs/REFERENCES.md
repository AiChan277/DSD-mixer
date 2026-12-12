# References

| Field | Value |
|---|---|
| Document ID | DSDM-REF-001 |
| Version | 1.0 |
| Date | 2026-12-12 |
| Owner | Rachel (AiChan277) |
| Status | Normative list of sources; documents themselves are not committed |
| Licence | MIT (this list) |

Standards and documents are linked, never copied into the repository. Machine-readable list with the
local file names: [`reference/MANIFEST.toml`](reference/MANIFEST.toml). An agent may download them
into the gitignored folder `docs/reference/_external/` for reading. Cite in code comments and specs
as `[BS1770-5 s.2.4]`, `[EBU3342 s.3]` and so on, using the manifest key.

## 1. Loudness and metering

| Key | Document | Used by |
|---|---|---|
| BS1770-5 | ITU-R BS.1770-5 (2023-11), loudness and true peak | SPEC_BROADCAST 3 |
| R128 | EBU R 128 v5.0, loudness normalisation | SPEC_BROADCAST 3.4 |
| EBU3341 | EBU Tech 3341, loudness metering "EBU Mode" | SPEC_BROADCAST 3.3 |
| EBU3342 | EBU Tech 3342 (2023), loudness range | SPEC_BROADCAST 3.1 |
| EBU3343 | EBU Tech 3343, production guidelines | SPEC_BROADCAST 3.4 |
| TD1008 | AES TD1008, loudness for streaming and network distribution | SPEC_BROADCAST 3.4 |
| A85 | ATSC A/85, loudness for digital TV | SPEC_BROADCAST 3.4 |
| IEC60268-10 | IEC 60268-10, peak programme meters | SPEC_BROADCAST 4.3 |
| IEC60268-17 | IEC 60268-17, VU meters | SPEC_BROADCAST 4.3 |
| IEC60268-18 | IEC 60268-18, digital peak meters | SPEC_BROADCAST 4.3 |
| EBU3205 | EBU Tech 3205, the EBU PPM | SPEC_BROADCAST 4.3 |
| AES17 | AES17, measurement of digital audio equipment | ARCHITECTURE 11 |

## 2. Control and network audio

| Key | Document | Used by |
|---|---|---|
| RFC6455 | The WebSocket Protocol | SPEC_CONTROL 4 |
| OSC10 | Open Sound Control 1.0 specification | SPEC_CONTROL 5 |
| OBSWS5 | obs-websocket 5 protocol | SPEC_CONTROL 6 |
| VTSAPI | VTube Studio Public API | SPEC_CONTROL 7 |
| COMPANION | Bitfocus Companion module development docs | SPEC_CONTROL 8.1 |
| IS04 / IS05 / IS12 / MS05 | AMWA NMOS specifications | SPEC_CONTROL 9 |
| EMBERPLUS | Ember+ (Lawo) specification | SPEC_CONTROL 9 |
| AES70 | AES70-2024 (OCA) | SPEC_CONTROL 9 |
| AES67 | AES67-2023, audio over IP interoperability | SPEC_BROADCAST 11 |
| ST2110-30 | SMPTE ST 2110-30 | SPEC_BROADCAST 11 |
| VBAN | VBAN protocol specification (VB-Audio) | SPEC_BROADCAST 11 |

## 3. Windows audio and drivers

| Key | Document | Used by |
|---|---|---|
| IAC3 | IAudioClient3::InitializeSharedAudioStream (Microsoft Learn) | ARCHITECTURE 8 |
| WASAPI-EXCL | Exclusive-mode streams (Microsoft Learn) | ARCHITECTURE 8 |
| MMCSS | Multimedia Class Scheduler Service (Microsoft Learn) | ARCHITECTURE 4 |
| SYSVAD | Windows-driver-samples, audio/sysvad (MIT) | SPEC_VIRTUAL_DEVICE 3 |
| WAVERT | WaveRT port driver (Microsoft Learn) | SPEC_VIRTUAL_DEVICE 3 |
| ATTEST | Attestation signing a kernel driver for public release (Microsoft Learn) | SPEC_VIRTUAL_DEVICE 5 |
| HLK | Windows Hardware Lab Kit | SPEC_VIRTUAL_DEVICE 6 |
| ASIOSDK | Steinberg ASIO SDK and licence agreement | ADR-0004 |

## 4. Processing

| Key | Document | Used by |
|---|---|---|
| DFN3 | DeepFilterNet papers and repository (Rikorose/DeepFilterNet) | SPEC_CREATOR 2 |
| RNNOISE | RNNoise (xiph) | SPEC_CREATOR 2 |
| YIN | de Cheveigne and Kawahara, YIN fundamental frequency estimator (2002) | SPEC_CREATOR 3 |
| SSSTRETCH | Signalsmith Stretch | SPEC_CREATOR 4, 5 |
| AUTOEQ | AutoEQ headphone correction data format | SPEC_CREATOR 10 |

## 5. UI and accessibility

| Key | Document | Used by |
|---|---|---|
| WCAG22 | WCAG 2.2 | SPEC_UI_REWORK 8 |
| DWM-DARK | DWMWA_USE_IMMERSIVE_DARK_MODE (Microsoft Learn) | SPEC_UI_REWORK 7 |
| PMDPI | Per-monitor DPI awareness v2 (Microsoft Learn) | SPEC_UI_REWORK 7 |

## 6. Console practice (background)

Broadcast console concepts (snapshot isolate, mix-minus/IFB, talkback, monitor sections) follow
public product manuals and articles listed in the proposal's source list
([`proposals/DSD-MIXER-V2-PROPOSAL.md`](proposals/DSD-MIXER-V2-PROPOSAL.md) section 10). Behaviour is
described in our own words in the specs; no vendor text, artwork or layout is copied.
