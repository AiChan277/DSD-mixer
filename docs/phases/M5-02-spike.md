# M5-02 Spike Report: vizia vs egui/eframe Benchmark and Framework Decision

Date: 2026-12-13  
Branch: `v2/M5`  
Task: `M5-02` (ADR-0010 item 5, STATUS `D-10`, SPEC_UI_REWORK 1.1 & 8)

## 1. Test Hardware & Environment

- CPU: Intel Core Ultra 7 255HX (20 cores, 2400 MHz base clock)
- GPU: Hybrid Intel Graphics + NVIDIA GeForce RTX 5060 Laptop GPU
- Displays: Primary `1920x1080`, Secondary `1280x800`
- Toolchain: `rustc 1.100.0` (`x86_64-pc-windows-msvc`), `Release` profile
- Frameworks measured:
  - Primary candidate: `vizia 0.5.0` (`skia-safe 0.157.0`, `winit 0.30.13`, `glutin 0.32.3`, MIT)
  - Fallback candidate: `eframe 0.38.0` / `egui 0.38.0` (`wgpu 30.0.2` DX12, MIT OR Apache-2.0, `default-features = false` using embedded `Inter` + `JetBrains Mono` OFL-1.1 TTFs)
- CPU measurement: Win32 `GetProcessTimes` (total kernel + user CPU seconds / wall seconds across all process threads = % of one core) and `GetThreadTimes` (UI main thread % of one core), measured after a 15-frame warmup.

## 2. Functional Spike Coverage

Inside `ui/dsd-widgets/src/`:
- Custom-drawn console strip prototype (`strip.rs` — note: per the 2026-12-13 ADR-0008 owner decision, `M5-05` will rebuild the shipping Rust strip 1:1 from JUCE `--dump-strip-geometry`, with only the top display panel interior redesigned).
- 40 animated stereo peak/hold meters (`meter.rs`, batched via Skia `PictureRecorder` static backdrop/slits, 3 color-zone `PathBuilder` draws, and cached `TextBlob` dB labels; `draw_p50 = 293.8 us`).
- Two live OS windows (`MainBenchHarness` at `2560x1440` + `AuxBenchHarness` at `720x440`).
- Multi-scale rendering and PNG snapshot capture (`snapshot.rs`) at `1.0x` (`1280x720`), `1.5x` (`2880x1620`), and `2.0x` (`5120x2880`), plus live hidden/cloaked GPU window readback (`1280x720`).

## 3. Measured Benchmark Results

### 3.1 Full Spike Run (`vizia 0.5.0`)

Measured with `dsd-mixer-ui.exe --spike-bench` (2 animated OS windows: `2560x1440` custom strip + 40 meters, `720x440` 8 aux meters):

| Metric | Target | Measured (`vizia 0.5.0`) | Pass |
|---|---|---|---|
| Live 2-window FPS | >= 60 fps | **62.03 fps** (`187` Win1 / `197` Win2 frames in `3.014 s`) | Yes |
| Widget draw time (`MeterBankView`, 40 ch) | < 16.67 ms | `p50 = 293.8 us`, `p99 = 505.2 us`, `max = 629.2 us` | Yes |
| GPU framebuffer `5120x2880` (`2560px` @ `200%`) | >= 60 fps | **1,315.3 fps** (`p50 = 682.6 us`, `p99 = 1,837.4 us`, `180` frames) | Yes |
| Process CPU (`GetProcessTimes`) | < 5 % of 1 core | **33.17 %** (`20.73 %` UI thread + GL driver threads) | **No** |
| Snapshots `1.0x / 1.5x / 2.0x` + hidden GPU PNG | Valid PNG, deterministic | `1280x720` (`16.04+6.17 ms`), `2880x1620` (`38.67+22.46 ms`), `5120x2880` (`108.90+67.64 ms`), hidden GPU (`41.94 ms`), `SSIM = 1.000000` | Yes |

### 3.2 Framework Isolation & `eframe 0.38.0 (wgpu)` Comparison (`--spike-profile` vs `--egui-spike-bench`)

| Case | Resolution & Scale | Windows | FPS | Paint p50 | Process CPU (`GetProcessTimes`) | UI Thread CPU (`GetThreadTimes`) |
|---|---|---|---|---|---|---|
| `vizia` empty window | `1280x720` (`1.0x`) | 1 | 62.33 | - | **6.49 %** | **4.06 %** |
| `vizia` empty window | `2560x1440` (`1.0x`) | 1 | 62.27 | - | **7.30 %** | **4.05 %** |
| `vizia` strip + 40 meters | `2560x1440` (`1.0x`) | 1 | 62.29 | ~234 us | **16.22 %** | **10.54 %** |
| `vizia` strip + 40m + static aux | `2560x1440` + `400x300` | 2 | 62.77 | ~234 us | **22.89 %** | **14.71 %** |
| `eframe (wgpu)` empty window | `1280x720` (`1.0x`) | 1 | 60.62 | 11.6 us | **9.05 %** | **6.27 %** |
| `eframe (wgpu)` empty window | `2560x1440` (`1.0x`) | 1 | 60.94 | 11.0 us | **13.80 %** | **8.28 %** |
| `eframe (wgpu)` strip + 40 meters (cached `Galley`) | `2560x1440` (`1.0x`) | 1 | 60.30 | 180.5 us | **15.94 %** | **9.01 %** |
| `eframe (wgpu)` strip + 40m + aux | `2560x1440` + `720x440` | 2 (`win2=0` offscreen) | 60.33 | 189.2 us | **19.30 %** | **11.88 %** |
| `eframe (wgpu)` strip + 40m + aux @ `200%` | `2560x1440` (`ppp=2.0`) | 2 (`win2=0` offscreen) | 60.35 | 187.9 us | **14.85 %** | **10.40 %** |

Note: in `eframe`, the offscreen deferred auxiliary viewport (`win2`) did not execute paint callbacks when positioned offscreen at `[-32000, -32000]` before explicit move onscreen, whereas `vizia` rendered both live OS windows cleanly (`win2_frames = 197`).

## 4. Analysis: Why Both Frameworks Exceed 5 % CPU at 60 fps

1. **Swapchain / DWM / hybrid-GPU driver baseline exceeds 5 % even when empty**:
   On this Windows 11 Intel Core Ultra + hybrid Optimus system (`Intel Graphics` display + `NVIDIA RTX 5060`), presenting an animated `60 fps` swapchain window at `1280x720` or `2560x1440` consumes `6.49-7.30 %` (`vizia` OpenGL) or `9.05-13.80 %` (`eframe` `wgpu` DX12) of one core even when painting an empty panel.
2. **`vizia` vs `eframe` comparison**:
   - `vizia` uses **less CPU** when idle/empty (`7.30 %` vs `13.80 %` at `2560x1440`), has **sub-millisecond** Skia vector drawing (`293.8 us` for 40 animated meters, `682.6 us` at `5120x2880`), renders `1.0x / 1.5x / 2.0x` PNG snapshots deterministically offscreen via `BackendContext` without requiring a physical 5K display, captures hidden cloaked GPU snapshots (`41.94 ms`, `SSIM = 1.000000`), drives multi-window redraws cleanly, and uses Skia 2D rendering suited for the 1:1 JUCE channel strip `SSIM >= 0.99` gate (`G-UI-4`).
   - `eframe (wgpu)` still misses the `< 5 %` CPU target by `3x` (`15.94 %` single-window / `19.30 %` two-window, `13.80 %` empty), pulls `Ubuntu-font-1.0` unless `default_fonts` is disabled, and lacks headless offscreen `5120x2880` rendering without an OS viewport.

## 5. Snapshot Artifacts

- `docs/phases/snapshots/M5-02/spike_1.0x_1280.png` (`1280x720`, offscreen `BackendContext` @ `1.0x`)
- `docs/phases/snapshots/M5-02/spike_1.5x_1920.png` (`2880x1620`, offscreen `BackendContext` @ `1.5x`)
- `docs/phases/snapshots/M5-02/spike_2.0x_2560.png` (`5120x2880`, offscreen `BackendContext` @ `2.0x`)
- `docs/phases/snapshots/M5-02/spike_hidden_gpu_1280x720.png` (`1280x720`, hidden/cloaked OpenGL GPU `vizia::Window` readback)
- `docs/phases/snapshots/M5-02/egui_hidden_1280x720.png` (`1280x720`, hidden `eframe` screenshot via `RequestPaintWhileHidden`)

## 6. Decision Request (`STATUS D-10`)

Because neither `vizia 0.5.0` nor the `egui/eframe 0.38.0` fallback meets the `< 5 %` CPU budget when animating at `60 fps` on `2560x1440` (`R-12`: gate not weakened without owner approval), `M5-02` remains open for owner confirmation (`STATUS.md` `D-10`). Framework-independent engine/link tasks (`M5-03` Local link, `M5-04` Supervisor) proceed per `AGENTS.md` Section 5.
