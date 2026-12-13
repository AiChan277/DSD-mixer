use crate::meter::{advance_meter_bank, MeterBankView, MeterState};
use crate::snapshot::{
    capture_hidden_gpu_window_png, compute_png_ssim, render_offscreen_snapshot_png, SnapshotResult,
};
use crate::strip::{ConsoleStripView, StripWidgetState};
use crate::{register_embedded_fonts, to_vizia_color};
use dsd_tokens::shell;
use std::cell::{Cell, RefCell};
use std::path::Path;
use std::rc::Rc;
use std::time::{Duration, Instant};
use vizia::prelude::*;

#[derive(Clone, Debug)]
pub struct SpikeBenchSummary {
    pub live_frames_window1: u32,
    pub live_frames_window2: u32,
    pub idle_loop_iterations: u64,
    pub live_wall_secs: f64,
    pub live_fps: f64,
    pub live_draw_p50_us: f64,
    pub live_draw_p99_us: f64,
    pub live_draw_max_us: f64,
    pub live_cpu_pct_one_core: f64,
    pub live_ui_thread_cpu_pct: f64,
    pub gpu_5120x2880_frames: u32,
    pub gpu_5120x2880_fps: f64,
    pub gpu_5120x2880_p50_us: f64,
    pub gpu_5120x2880_p99_us: f64,
    pub gpu_5120x2880_cpu_pct: f64,
}

#[derive(Clone, Debug)]
pub struct SpikeSnapshotSummary {
    pub scale_10: SnapshotResult,
    pub scale_15: SnapshotResult,
    pub scale_20: SnapshotResult,
    pub hidden_gpu: SnapshotResult,
    pub deterministic_ssim: f64,
}

#[derive(Clone, Copy)]
struct SpikeTickMsg {
    close_now: bool,
}

struct SharedSpikeStats {
    meters: Rc<RefCell<Vec<MeterState>>>,
    strip: Rc<RefCell<StripWidgetState>>,
    win1_draw_us: Rc<RefCell<Vec<f64>>>,
    win2_draw_count: u32,
    gpu_200pct_draw_us: Vec<f64>,
    gpu_200pct_wall_secs: f64,
    gpu_200pct_cpu_pct: f64,
    gpu_200pct_measured: bool,
    start_after_warmup: Option<Instant>,
    cpu_start_secs: Option<f64>,
    thread_cpu_start_secs: Option<f64>,
    idle_loop_count: u64,
    warmup_frames: u32,
    win1_strip_entity: Option<Entity>,
    win1_meters_entity: Option<Entity>,
    aux_view_entity: Option<Entity>,
    aux_meters_entity: Option<Entity>,
    win1_entity: Option<Entity>,
    win2_entity: Option<Entity>,
}

impl SharedSpikeStats {
    fn new() -> Self {
        let mut meters = vec![MeterState::default(); 32];
        advance_meter_bank(&mut meters, 0.5, 1.0 / 30.0);
        Self {
            meters: Rc::new(RefCell::new(meters)),
            strip: Rc::new(RefCell::new(StripWidgetState::default())),
            win1_draw_us: Rc::new(RefCell::new(Vec::with_capacity(512))),
            win2_draw_count: 0,
            gpu_200pct_draw_us: Vec::with_capacity(180),
            gpu_200pct_wall_secs: 0.0,
            gpu_200pct_cpu_pct: 0.0,
            gpu_200pct_measured: false,
            start_after_warmup: None,
            cpu_start_secs: None,
            thread_cpu_start_secs: None,
            idle_loop_count: 0,
            warmup_frames: 0,
            win1_strip_entity: None,
            win1_meters_entity: None,
            aux_view_entity: None,
            aux_meters_entity: None,
            win1_entity: None,
            win2_entity: None,
        }
    }
}

pub fn process_cpu_seconds() -> f64 {
    #[cfg(windows)]
    unsafe {
        use windows::Win32::Foundation::FILETIME;
        use windows::Win32::System::Threading::{GetCurrentProcess, GetProcessTimes};

        let mut created = FILETIME::default();
        let mut exited = FILETIME::default();
        let mut kernel = FILETIME::default();
        let mut user = FILETIME::default();
        if GetProcessTimes(
            GetCurrentProcess(),
            &mut created,
            &mut exited,
            &mut kernel,
            &mut user,
        )
        .is_ok()
        {
            let k = ((kernel.dwHighDateTime as u64) << 32) | (kernel.dwLowDateTime as u64);
            let u = ((user.dwHighDateTime as u64) << 32) | (user.dwLowDateTime as u64);
            return ((k + u) as f64) * 1e-7;
        }
        0.0
    }
    #[cfg(not(windows))]
    {
        0.0
    }
}

pub fn thread_cpu_seconds() -> f64 {
    #[cfg(windows)]
    unsafe {
        use windows::Win32::Foundation::FILETIME;
        use windows::Win32::System::Threading::{GetCurrentThread, GetThreadTimes};

        let mut created = FILETIME::default();
        let mut exited = FILETIME::default();
        let mut kernel = FILETIME::default();
        let mut user = FILETIME::default();
        if GetThreadTimes(
            GetCurrentThread(),
            &mut created,
            &mut exited,
            &mut kernel,
            &mut user,
        )
        .is_ok()
        {
            let k = ((kernel.dwHighDateTime as u64) << 32) | (kernel.dwLowDateTime as u64);
            let u = ((user.dwHighDateTime as u64) << 32) | (user.dwLowDateTime as u64);
            return ((k + u) as f64) * 1e-7;
        }
        0.0
    }
    #[cfg(not(windows))]
    {
        0.0
    }
}

fn percentile_ms_or_us(samples: &[f64], p: f64) -> f64 {
    if samples.is_empty() {
        return 0.0;
    }
    let mut sorted = samples.to_vec();
    sorted.sort_by(|a, b| a.total_cmp(b));
    let idx = (((sorted.len() - 1) as f64) * p).round() as usize;
    sorted[idx]
}

struct MainBenchHarness {
    shared: Rc<RefCell<SharedSpikeStats>>,
    duration_secs: f32,
    t0: Instant,
    closed: Cell<bool>,
}

impl MainBenchHarness {
    fn new(
        cx: &mut Context,
        shared: Rc<RefCell<SharedSpikeStats>>,
        duration_secs: f32,
    ) -> Handle<'_, Self> {
        let strip_state = shared.borrow().strip.clone();
        let meters_state = shared.borrow().meters.clone();
        let timings_rc = shared.borrow().win1_draw_us.clone();

        let mut strip_ent = Entity::root();
        let mut meters_ent = Entity::root();
        let handle = Self {
            shared: shared.clone(),
            duration_secs,
            t0: Instant::now(),
            closed: Cell::new(false),
        }
        .build(cx, |cx| {
            let harness_ent = cx.current();
            let s_st = strip_state.clone();
            let m_st = meters_state.clone();
            let t_rc = timings_rc.clone();
            VStack::new(cx, |cx| {
                HStack::new(cx, |cx| {
                    Label::new(
                        cx,
                        "DSD Mixer v2 | vizia M5-02 Spike (2560px / 200%, 40 Meters, 2 Windows)",
                    )
                    .font_size(14.0)
                    .color(to_vizia_color(shell::TEXT_PRIMARY));
                    Label::new(cx, "Inter + JetBrains Mono | Token-Driven")
                        .font_size(12.0)
                        .color(to_vizia_color(shell::TEXT_SECONDARY));
                })
                .height(Pixels(36.0))
                .padding_left(Pixels(12.0))
                .padding_right(Pixels(12.0))
                .alignment(Alignment::Center)
                .background_color(to_vizia_color(shell::BG_PANEL));

                HStack::new(cx, |cx| {
                    let s = ConsoleStripView::new(cx, s_st.clone())
                        .width(Pixels(124.0))
                        .height(Stretch(1.0));
                    strip_ent = s.entity();
                    let m = MeterBankView::new_instrumented(cx, m_st.clone(), t_rc.clone())
                        .width(Stretch(1.0))
                        .height(Stretch(1.0));
                    meters_ent = m.entity();
                })
                .gap(Pixels(12.0))
                .padding(Pixels(12.0))
                .width(Percentage(100.0))
                .height(Stretch(1.0));
            })
            .width(Percentage(100.0))
            .height(Percentage(100.0))
            .background_color(to_vizia_color(shell::BG_BASE));

            let shared_timer = shared.clone();
            let timer = cx.add_timer(Duration::from_millis(33), None, move |cx, action| {
                if let TimerAction::Tick(_) = action {
                    cx.emit_to(harness_ent, SpikeTickMsg { close_now: false });
                    if let Some(aux) = shared_timer.borrow().aux_view_entity {
                        cx.emit_to(aux, SpikeTickMsg { close_now: false });
                    }
                }
            });
            cx.start_timer(timer);
        })
        .width(Percentage(100.0))
        .height(Percentage(100.0));

        {
            let mut st = shared.borrow_mut();
            st.win1_strip_entity = Some(strip_ent);
            st.win1_meters_entity = Some(meters_ent);
        }
        handle
    }
}

impl View for MainBenchHarness {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|msg: &SpikeTickMsg, _| {
            if msg.close_now || self.closed.get() {
                return;
            }
            let elapsed = self.t0.elapsed().as_secs_f32();
            let (strip_e, meters_e) = {
                let mut st = self.shared.borrow_mut();
                st.warmup_frames += 1;
                {
                    let mut m = st.meters.borrow_mut();
                    advance_meter_bank(&mut m, elapsed, 1.0 / 30.0);
                }
                let mut strip = st.strip.borrow_mut();
                strip.fader_db = -6.0 + 5.0 * (elapsed * 1.4).sin();
                strip.pan = 0.65 * (elapsed * 0.9).cos();
                strip.meter = st.meters.borrow()[0];
                (st.win1_strip_entity, st.win1_meters_entity)
            };

            if let Some(e) = strip_e {
                cx.with_current(e, |cx| cx.needs_redraw());
            }
            if let Some(e) = meters_e {
                cx.with_current(e, |cx| cx.needs_redraw());
            }
            if !self.shared.borrow().gpu_200pct_measured {
                cx.needs_redraw();
            }

            let frame_count = self.shared.borrow().win1_draw_us.borrow().len();
            let finished = elapsed >= self.duration_secs && frame_count >= 90;
            if finished {
                self.closed.set(true);
                let (w1, w2, aux) = {
                    let st = self.shared.borrow();
                    (st.win1_entity, st.win2_entity, st.aux_view_entity)
                };
                if let Some(e) = aux {
                    cx.emit_to(e, SpikeTickMsg { close_now: true });
                }
                if let Some(w) = w2 {
                    cx.emit_to(w, WindowEvent::WindowClose);
                }
                if let Some(w) = w1 {
                    cx.emit_to(w, WindowEvent::WindowClose);
                }
            }
        });
    }

    fn draw(&self, _cx: &mut DrawContext, canvas: &Canvas) {
        let do_200pct_gpu = {
            let st = self.shared.borrow();
            st.warmup_frames > 15 && !st.gpu_200pct_measured
        };

        if do_200pct_gpu {
            run_5120x2880_gpu_pass(canvas, &self.shared);
            let mut st = self.shared.borrow_mut();
            st.win1_draw_us.borrow_mut().clear();
            st.win2_draw_count = 0;
            st.idle_loop_count = 0;
            st.start_after_warmup = Some(Instant::now());
            st.cpu_start_secs = Some(process_cpu_seconds());
            st.thread_cpu_start_secs = Some(thread_cpu_seconds());
        }
    }
}

struct AuxBenchHarness {
    shared: Rc<RefCell<SharedSpikeStats>>,
}

impl AuxBenchHarness {
    fn new(cx: &mut Context, shared: Rc<RefCell<SharedSpikeStats>>) -> Handle<'_, Self> {
        let mut subset = vec![MeterState::default(); 8];
        advance_meter_bank(&mut subset, 0.3, 1.0 / 60.0);
        let aux_meters = Rc::new(RefCell::new(subset));
        let shared_ref = shared.clone();
        let mut meters_ent = Entity::root();

        let handle = Self { shared }
            .build(cx, |cx| {
                let am = aux_meters.clone();
                VStack::new(cx, |cx| {
                    Label::new(cx, "Aux Meter Bridge Window (Window 2)")
                        .font_size(14.0)
                        .color(to_vizia_color(shell::TEXT_PRIMARY));
                    let m = MeterBankView::new(cx, am.clone())
                        .width(Stretch(1.0))
                        .height(Stretch(1.0));
                    meters_ent = m.entity();
                })
                .gap(Pixels(8.0))
                .padding(Pixels(12.0))
                .width(Percentage(100.0))
                .height(Percentage(100.0))
                .background_color(to_vizia_color(shell::BG_BASE));
            })
            .width(Percentage(100.0))
            .height(Percentage(100.0));

        let ent = handle.entity();
        {
            let mut st = shared_ref.borrow_mut();
            st.aux_view_entity = Some(ent);
            st.aux_meters_entity = Some(meters_ent);
        }
        handle
    }
}

impl View for AuxBenchHarness {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|msg: &SpikeTickMsg, _| {
            if msg.close_now {
                cx.emit(WindowEvent::WindowClose);
                return;
            }
            if let Some(mv) = self.shared.borrow().aux_meters_entity {
                cx.with_current(mv, |cx| cx.needs_redraw());
            }
            self.shared.borrow_mut().win2_draw_count += 1;
        });
    }

    fn draw(&self, _cx: &mut DrawContext, _canvas: &Canvas) {}
}

fn run_5120x2880_gpu_pass(canvas: &Canvas, shared: &Rc<RefCell<SharedSpikeStats>>) {
    use crate::meter::OffscreenMeterRenderer;
    use vizia::vg::{gpu, ColorType, ImageInfo};

    let Some(mut rec_ctx) = canvas.recording_context() else {
        shared.borrow_mut().gpu_200pct_measured = true;
        return;
    };
    let info = ImageInfo::new_n32_premul((5120, 2880), None);
    let mut gpu_surface = gpu::surfaces::render_target(
        &mut rec_ctx,
        gpu::Budgeted::Yes,
        &info,
        None,
        None,
        None,
        false,
        false,
    );

    if let Some(ref mut target) = gpu_surface {
        let mut meters = vec![MeterState::default(); 40];
        let mut renderer = OffscreenMeterRenderer::new();
        let bounds = BoundingBox::from_min_max(260.0, 24.0, 5096.0, 2856.0);
        // Warm cache once (matching real window resize behavior)
        renderer.draw(target.canvas(), bounds, 2.0, &meters);

        let mut samples = Vec::with_capacity(180);
        let cpu0 = process_cpu_seconds();
        let wall0 = Instant::now();

        for frame in 0..180 {
            advance_meter_bank(&mut meters, frame as f32 / 60.0, 1.0 / 60.0);
            let t0 = Instant::now();
            let c = target.canvas();
            c.clear(crate::to_skia_color(shell::BG_BASE));
            renderer.draw(c, bounds, 2.0, &meters);
            if let Some(mut direct) = rec_ctx.as_direct_context() {
                let _ = direct.flush_and_submit();
            }
            samples.push(t0.elapsed().as_secs_f64() * 1e6);
        }

        let wall_s = wall0.elapsed().as_secs_f64().max(1e-6);
        let cpu_s = (process_cpu_seconds() - cpu0).max(0.0);
        let mut st = shared.borrow_mut();
        st.gpu_200pct_draw_us = samples;
        st.gpu_200pct_wall_secs = wall_s;
        st.gpu_200pct_cpu_pct = (cpu_s / wall_s) * 100.0;
        st.gpu_200pct_measured = true;
    } else {
        let _ = ColorType::N32;
        shared.borrow_mut().gpu_200pct_measured = true;
    }
}

pub fn build_spike_scene(
    cx: &mut Context,
    meters: Rc<RefCell<Vec<MeterState>>>,
    strip: Rc<RefCell<StripWidgetState>>,
) {
    VStack::new(cx, move |cx| {
        HStack::new(cx, |cx| {
            Label::new(
                cx,
                "DSD Mixer v2 | Console Strip + 40-Channel Animated Meter Bridge",
            )
            .font_size(14.0)
            .color(to_vizia_color(shell::TEXT_PRIMARY));
        })
        .height(Pixels(36.0))
        .padding_left(Pixels(12.0))
        .alignment(Alignment::Center)
        .background_color(to_vizia_color(shell::BG_PANEL));

        HStack::new(cx, move |cx| {
            ConsoleStripView::new(cx, strip)
                .width(Pixels(124.0))
                .height(Stretch(1.0));
            MeterBankView::new(cx, meters)
                .width(Stretch(1.0))
                .height(Stretch(1.0));
        })
        .gap(Pixels(12.0))
        .padding(Pixels(12.0))
        .width(Percentage(100.0))
        .height(Stretch(1.0));
    })
    .width(Percentage(100.0))
    .height(Percentage(100.0))
    .background_color(to_vizia_color(shell::BG_BASE));
}

pub fn run_spike_snapshot(out_dir: &Path) -> Result<SpikeSnapshotSummary, String> {
    std::fs::create_dir_all(out_dir).map_err(|e| format!("create_dir_all: {e}"))?;

    let make_scene_state = || {
        let mut meters = vec![MeterState::default(); 40];
        advance_meter_bank(&mut meters, 2.35, 1.0 / 60.0);
        let strip = StripWidgetState {
            meter: meters[0],
            ..Default::default()
        };
        (Rc::new(RefCell::new(meters)), Rc::new(RefCell::new(strip)))
    };

    let (m10, s10) = make_scene_state();
    let scale_10 = render_offscreen_snapshot_png(
        &out_dir.join("spike_1.0x_1280.png"),
        1280,
        720,
        1.0,
        move |cx| build_spike_scene(cx, m10, s10),
    )?;

    let (m10_check, s10_check) = make_scene_state();
    let p_check = out_dir.join("spike_1.0x_check.png");
    render_offscreen_snapshot_png(&p_check, 1280, 720, 1.0, move |cx| {
        build_spike_scene(cx, m10_check, s10_check)
    })?;
    let deterministic_ssim = compute_png_ssim(&out_dir.join("spike_1.0x_1280.png"), &p_check)?;
    let _ = std::fs::remove_file(&p_check);

    let (m15, s15) = make_scene_state();
    let scale_15 = render_offscreen_snapshot_png(
        &out_dir.join("spike_1.5x_1920.png"),
        1920,
        1080,
        1.5,
        move |cx| build_spike_scene(cx, m15, s15),
    )?;

    let (m20, s20) = make_scene_state();
    let scale_20 = render_offscreen_snapshot_png(
        &out_dir.join("spike_2.0x_2560.png"),
        2560,
        1440,
        2.0,
        move |cx| build_spike_scene(cx, m20, s20),
    )?;

    let hidden_gpu = capture_hidden_gpu_window_png(
        &out_dir.join("spike_hidden_gpu_1280x720.png"),
        1280,
        720,
        |cx| {
            let mut meters = vec![MeterState::default(); 40];
            advance_meter_bank(&mut meters, 2.35, 1.0 / 60.0);
            let strip = StripWidgetState {
                meter: meters[0],
                ..Default::default()
            };
            build_spike_scene(
                cx,
                Rc::new(RefCell::new(meters)),
                Rc::new(RefCell::new(strip)),
            );
        },
    )?;

    Ok(SpikeSnapshotSummary {
        scale_10,
        scale_15,
        scale_20,
        hidden_gpu,
        deterministic_ssim,
    })
}

pub fn run_spike_bench(duration_secs: f32) -> Result<SpikeBenchSummary, String> {
    let shared = Rc::new(RefCell::new(SharedSpikeStats::new()));
    let shared_app = shared.clone();

    let shared_idle = shared.clone();
    Application::new(move |cx| {
        register_embedded_fonts(cx);

        let shared_w1 = shared_app.clone();
        let w1 = Window::new(cx, move |cx| {
            MainBenchHarness::new(cx, shared_w1.clone(), duration_secs);
        })
        .title("DSD Mixer Spike - Main Console (2560px)")
        .inner_size((2560, 1440))
        .position((-32000, -32000));
        shared_app.borrow_mut().win1_entity = Some(w1.entity());

        let shared_w2 = shared_app.clone();
        let w2 = Window::new(cx, move |cx| {
            AuxBenchHarness::new(cx, shared_w2.clone());
        })
        .title("DSD Mixer Spike - Aux Meters (Window 2)")
        .inner_size((720, 440))
        .position((-32000, -32000));
        shared_app.borrow_mut().win2_entity = Some(w2.entity());
    })
    .on_idle(move |_| {
        shared_idle.borrow_mut().idle_loop_count += 1;
    })
    .run()
    .map_err(|e| format!("vizia spike Application failed: {e}"))?;

    let cpu_end = process_cpu_seconds();
    let thread_cpu_end = thread_cpu_seconds();
    let st = shared.borrow();
    let live_wall_secs = st
        .start_after_warmup
        .map(|t| t.elapsed().as_secs_f64().max(1e-6))
        .unwrap_or(1e-6);
    let draw_samples = st.win1_draw_us.borrow();
    let live_frames_window1 = draw_samples.len() as u32;
    let live_fps = live_frames_window1 as f64 / live_wall_secs;
    let live_cpu_secs = (cpu_end - st.cpu_start_secs.unwrap_or(cpu_end)).max(0.0);
    let live_cpu_pct_one_core = (live_cpu_secs / live_wall_secs) * 100.0;
    let live_ui_thread_secs =
        (thread_cpu_end - st.thread_cpu_start_secs.unwrap_or(thread_cpu_end)).max(0.0);
    let live_ui_thread_cpu_pct = (live_ui_thread_secs / live_wall_secs) * 100.0;

    let gpu_frames = st.gpu_200pct_draw_us.len() as u32;
    let gpu_fps = if st.gpu_200pct_wall_secs > 0.0 {
        gpu_frames as f64 / st.gpu_200pct_wall_secs
    } else {
        0.0
    };

    Ok(SpikeBenchSummary {
        live_frames_window1,
        live_frames_window2: st.win2_draw_count,
        idle_loop_iterations: st.idle_loop_count,
        live_wall_secs,
        live_fps,
        live_draw_p50_us: percentile_ms_or_us(&draw_samples, 0.50),
        live_draw_p99_us: percentile_ms_or_us(&draw_samples, 0.99),
        live_draw_max_us: percentile_ms_or_us(&draw_samples, 1.0),
        live_cpu_pct_one_core,
        live_ui_thread_cpu_pct,
        gpu_5120x2880_frames: gpu_frames,
        gpu_5120x2880_fps: gpu_fps,
        gpu_5120x2880_p50_us: percentile_ms_or_us(&st.gpu_200pct_draw_us, 0.50),
        gpu_5120x2880_p99_us: percentile_ms_or_us(&st.gpu_200pct_draw_us, 0.99),
        gpu_5120x2880_cpu_pct: st.gpu_200pct_cpu_pct,
    })
}

pub fn run_spike_profile_case(case_name: &str) -> Result<(), String> {
    struct ProfileCase {
        name: &'static str,
        w: u32,
        h: u32,
        pos: (i32, i32),
        with_strip_and_meters: bool,
        use_two_windows: bool,
        idle_no_redraw: bool,
        timer_ms: u64,
        meter_count: usize,
    }

    let cases = [
        ProfileCase {
            name: "empty_1280_onscreen_1win",
            w: 1280,
            h: 720,
            pos: (40, 40),
            with_strip_and_meters: false,
            use_two_windows: false,
            idle_no_redraw: false,
            timer_ms: 16,
            meter_count: 40,
        },
        ProfileCase {
            name: "empty_2560_1win",
            w: 2560,
            h: 1440,
            pos: (-32000, -32000),
            with_strip_and_meters: false,
            use_two_windows: false,
            idle_no_redraw: false,
            timer_ms: 16,
            meter_count: 40,
        },
        ProfileCase {
            name: "full_2560_1win_meters",
            w: 2560,
            h: 1440,
            pos: (-32000, -32000),
            with_strip_and_meters: true,
            use_two_windows: false,
            idle_no_redraw: false,
            timer_ms: 16,
            meter_count: 40,
        },
        ProfileCase {
            name: "full_2560_2win_static_aux",
            w: 2560,
            h: 1440,
            pos: (-32000, -32000),
            with_strip_and_meters: true,
            use_two_windows: true,
            idle_no_redraw: false,
            timer_ms: 16,
            meter_count: 40,
        },
        ProfileCase {
            name: "idle_2560",
            w: 2560,
            h: 1440,
            pos: (-32000, -32000),
            with_strip_and_meters: true,
            use_two_windows: false,
            idle_no_redraw: true,
            timer_ms: 33,
            meter_count: 32,
        },
        ProfileCase {
            name: "active_30hz_32m_2560",
            w: 2560,
            h: 1440,
            pos: (-32000, -32000),
            with_strip_and_meters: true,
            use_two_windows: false,
            idle_no_redraw: false,
            timer_ms: 33,
            meter_count: 32,
        },
    ];

    let cfg = cases
        .into_iter()
        .find(|c| c.name == case_name)
        .ok_or_else(|| format!("unknown profile case '{case_name}'"))?;

    let frames = Rc::new(Cell::new(0u32));
    let t_start: Rc<Cell<Option<Instant>>> = Rc::new(Cell::new(None));
    let p_cpu0: Rc<Cell<f64>> = Rc::new(Cell::new(0.0));
    let t_cpu0: Rc<Cell<f64>> = Rc::new(Cell::new(0.0));
    let win1_ent: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));
    let win2_ent: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));
    let strip_ent: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));
    let meter_ent: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));
    let root_ent: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));

    let meters = Rc::new(RefCell::new(vec![MeterState::default(); cfg.meter_count]));
    let strip = Rc::new(RefCell::new(StripWidgetState::default()));

    let f_app = frames.clone();
    let ts_app = t_start.clone();
    let pc_app = p_cpu0.clone();
    let tc_app = t_cpu0.clone();
    let w1_app = win1_ent.clone();
    let w2_app = win2_ent.clone();
    let s_ent_app = strip_ent.clone();
    let m_ent_app = meter_ent.clone();
    let r_ent_app = root_ent.clone();
    let m_app = meters.clone();
    let s_app = strip.clone();

    Application::new(move |cx| {
        register_embedded_fonts(cx);
        let f_w1 = f_app.clone();
        let ts_w1 = ts_app.clone();
        let pc_w1 = pc_app.clone();
        let tc_w1 = tc_app.clone();
        let w1_c = w1_app.clone();
        let w2_c = w2_app.clone();
        let se_w1 = s_ent_app.clone();
        let me_w1 = m_ent_app.clone();
        let re_w1 = r_ent_app.clone();
        let m_w1 = m_app.clone();
        let s_w1 = s_app.clone();

        let w1 = Window::new(cx, move |cx| {
            let m_in = m_w1.clone();
            let s_in = s_w1.clone();
            let se_in = se_w1.clone();
            let me_in = me_w1.clone();

            let h_root = VStack::new(cx, move |cx| {
                if cfg.with_strip_and_meters {
                    HStack::new(cx, move |cx| {
                        let se = ConsoleStripView::new(cx, s_in.clone())
                            .width(Pixels(124.0))
                            .height(Stretch(1.0));
                        se_in.set(Some(se.entity()));
                        let me = MeterBankView::new(cx, m_in.clone())
                            .width(Stretch(1.0))
                            .height(Stretch(1.0));
                        me_in.set(Some(me.entity()));
                    })
                    .gap(Pixels(12.0))
                    .padding(Pixels(12.0))
                    .width(Percentage(100.0))
                    .height(Stretch(1.0));
                }
            })
            .width(Percentage(100.0))
            .height(Percentage(100.0))
            .background_color(to_vizia_color(shell::BG_BASE));

            if !cfg.with_strip_and_meters {
                re_w1.set(Some(h_root.entity()));
            }

            let f_t = f_w1.clone();
            let ts_t = ts_w1.clone();
            let pc_t = pc_w1.clone();
            let tc_t = tc_w1.clone();
            let w1_t = w1_c.clone();
            let w2_t = w2_c.clone();
            let se_t = se_w1.clone();
            let me_t = me_w1.clone();
            let re_t = re_w1.clone();
            let m_t = m_w1.clone();
            let s_t = s_w1.clone();
            let t0 = Instant::now();

            let timer = cx.add_timer(
                Duration::from_millis(cfg.timer_ms),
                None,
                move |cx, action| {
                    if let TimerAction::Tick(_) = action {
                        let cur = f_t.get() + 1;
                        f_t.set(cur);
                        if cur == 15 {
                            ts_t.set(Some(Instant::now()));
                            pc_t.set(process_cpu_seconds());
                            tc_t.set(thread_cpu_seconds());
                        }
                        if cfg.idle_no_redraw {
                            if cur >= 75 {
                                if let Some(w) = w2_t.get() {
                                    cx.emit_to(w, WindowEvent::WindowClose);
                                }
                                if let Some(w) = w1_t.get() {
                                    cx.emit_to(w, WindowEvent::WindowClose);
                                }
                            }
                            return;
                        }
                        if cfg.with_strip_and_meters {
                            let el = t0.elapsed().as_secs_f32();
                            let dt = (cfg.timer_ms as f32) / 1000.0;
                            advance_meter_bank(&mut m_t.borrow_mut(), el, dt);
                            s_t.borrow_mut().meter = m_t.borrow()[0];
                            if let Some(e) = se_t.get() {
                                cx.with_current(e, |cx| cx.needs_redraw());
                            }
                            if let Some(e) = me_t.get() {
                                cx.with_current(e, |cx| cx.needs_redraw());
                            }
                        } else if let Some(e) = re_t.get() {
                            cx.with_current(e, |cx| cx.needs_redraw());
                        }
                        let target_frames = if cfg.timer_ms >= 30 { 90 } else { 135 };
                        if cur >= target_frames {
                            if let Some(w) = w2_t.get() {
                                cx.emit_to(w, WindowEvent::WindowClose);
                            }
                            if let Some(w) = w1_t.get() {
                                cx.emit_to(w, WindowEvent::WindowClose);
                            }
                        }
                    }
                },
            );
            cx.start_timer(timer);
        })
        .title(cfg.name)
        .inner_size((cfg.w, cfg.h))
        .position(cfg.pos);
        w1_app.set(Some(w1.entity()));

        if cfg.use_two_windows {
            let w2 = Window::new(cx, move |cx| {
                Label::new(cx, "Aux Window").color(to_vizia_color(shell::TEXT_PRIMARY));
            })
            .title("Aux")
            .inner_size((400, 300))
            .position((60, 60));
            w2_app.set(Some(w2.entity()));
        }
    })
    .run()
    .map_err(|e| format!("profile failed: {e}"))?;

    let wall = t_start
        .get()
        .map(|t| t.elapsed().as_secs_f64().max(1e-6))
        .unwrap_or(1e-6);
    let proc_s = (process_cpu_seconds() - p_cpu0.get()).max(0.0);
    let th_s = (thread_cpu_seconds() - t_cpu0.get()).max(0.0);
    let measured_frames = frames.get().saturating_sub(15);
    println!(
        "PROFILE case={} frames={} wall={:.3}s fps={:.2} proc_cpu={:.2}% ui_thread={:.2}%",
        cfg.name,
        measured_frames,
        wall,
        measured_frames as f64 / wall,
        (proc_s / wall) * 100.0,
        (th_s / wall) * 100.0
    );
    Ok(())
}
