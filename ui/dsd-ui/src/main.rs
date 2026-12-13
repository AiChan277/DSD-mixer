mod live_bridge;

use std::cell::{Cell, RefCell};
use std::path::PathBuf;
use std::rc::Rc;
use std::time::{Duration, Instant};
use vizia::prelude::*;

fn parse_arg_value(args: &[String], prefix: &str) -> Option<String> {
    args.iter()
        .find_map(|a| a.strip_prefix(prefix).map(ToString::to_string))
}

fn main() -> Result<(), ApplicationError> {
    let args: Vec<String> = std::env::args().collect();
    if args.iter().any(|a| a == "--version" || a == "--check") {
        let hello = dsd_link::LocalHelloMessage::new(env!("CARGO_PKG_VERSION"));
        println!(
            "dsd-mixer-ui {} (protocol DSDCP v{}, typography={}, mono={})",
            hello.client.build_id,
            hello.version,
            dsd_tokens::typography::SANS_FAMILY,
            dsd_tokens::typography::MONO_FAMILY
        );
        return Ok(());
    }

    if let Some(bad_ver_str) = parse_arg_value(&args, "--bad-version=") {
        let ver: u32 = bad_ver_str.parse().unwrap_or(1);
        let pipe_name = parse_arg_value(&args, "--pipe=")
            .unwrap_or_else(|| dsd_link::canonical_pipe_name().expect("canonical pipe name"));
        let mut hello = dsd_link::LocalHelloMessage::new(env!("CARGO_PKG_VERSION"));
        hello.version = ver;
        match dsd_link::LocalLinkClient::connect(&pipe_name, &hello) {
            Ok(_) => return Ok(()),
            Err(err) => {
                eprintln!("LOCAL_LINK_CONNECT_ERR: {err}");
                std::process::exit(3);
            }
        }
    }

    if args.iter().any(|a| a == "--headless-link") {
        let pipe_name = parse_arg_value(&args, "--pipe=")
            .unwrap_or_else(|| dsd_link::canonical_pipe_name().expect("canonical pipe name"));
        let hello = dsd_link::LocalHelloMessage::new(env!("CARGO_PKG_VERSION"));
        let client = match dsd_link::LocalLinkClient::connect(&pipe_name, &hello) {
            Ok(c) => c,
            Err(err) => {
                eprintln!("LOCAL_LINK_CONNECT_ERR: {err}");
                std::process::exit(3);
            }
        };
        let shm_reader = client.open_telemetry_reader().ok();
        while client.is_connected() {
            if let Some(ref shm) = shm_reader {
                let _ = shm.read_latest();
            }
            while let Some(ev) = client.try_recv_event() {
                if ev.get("type").and_then(|v| v.as_str()) == Some("goodbye") {
                    return Ok(());
                }
            }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        return Ok(());
    }

    if let Some(dir_str) = parse_arg_value(&args, "--snapshot-strip=") {
        let out_dir = PathBuf::from(dir_str);
        let baselines_dir = parse_arg_value(&args, "--baselines=")
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from("Tests/ui-baselines/v1.2"));
        match dsd_widgets::strip::export_strip_comparison_gallery(&out_dir, &baselines_dir) {
            Ok(scores) => {
                for (scale_dir, ssim) in scores {
                    println!("STRIP_GALLERY_OK scale={scale_dir} ssim={ssim:.6}");
                }
                return Ok(());
            }
            Err(err) => {
                eprintln!("STRIP_GALLERY_ERR: {err}");
                std::process::exit(2);
            }
        }
    }

    if let Some(dir_str) = parse_arg_value(&args, "--snapshot=") {
        let dir = PathBuf::from(dir_str);
        let state = dsd_widgets::shell_state::DesktopShellState::default();
        match dsd_widgets::shell_view::run_m517_desktop_snapshots(&dir, &state) {
            Ok(results) => {
                for (name, r) in results {
                    println!(
                        "DESKTOP_SNAPSHOT_OK file={} size={}x{} render_ms={:.2} encode_ms={:.2}",
                        name, r.width_px, r.height_px, r.render_ms, r.encode_ms
                    );
                }
                return Ok(());
            }
            Err(err) => {
                eprintln!("DESKTOP_SNAPSHOT_ERR: {err}");
                std::process::exit(2);
            }
        }
    }

    if let Some(dir_str) = parse_arg_value(&args, "--snapshot-panels=") {
        let dir = PathBuf::from(dir_str);
        let state = dsd_widgets::shell_state::DesktopShellState::default();
        match dsd_widgets::panels_detail::render_panel_gallery_snapshots(&dir, &state) {
            Ok(results) => {
                for (name, r) in results {
                    println!(
                        "PANEL_SNAPSHOT_OK file={} size={}x{} render_ms={:.2} encode_ms={:.2}",
                        name, r.width_px, r.height_px, r.render_ms, r.encode_ms
                    );
                }
                return Ok(());
            }
            Err(err) => {
                eprintln!("PANEL_SNAPSHOT_ERR: {err}");
                std::process::exit(2);
            }
        }
    }

    if let Some(dir_str) = parse_arg_value(&args, "--spike-snapshot=") {
        let dir = PathBuf::from(dir_str);
        match dsd_widgets::spike::run_spike_snapshot(&dir) {
            Ok(summary) => {
                println!(
                    "SPIKE_SNAPSHOT_OK dir={} s10={}x{}({:.2}ms+{:.2}ms) s15={}x{}({:.2}ms+{:.2}ms) s20={}x{}({:.2}ms+{:.2}ms) hidden_gpu={}x{}({:.2}ms) ssim={:.6}",
                    dir.display(),
                    summary.scale_10.width_px,
                    summary.scale_10.height_px,
                    summary.scale_10.render_ms,
                    summary.scale_10.encode_ms,
                    summary.scale_15.width_px,
                    summary.scale_15.height_px,
                    summary.scale_15.render_ms,
                    summary.scale_15.encode_ms,
                    summary.scale_20.width_px,
                    summary.scale_20.height_px,
                    summary.scale_20.render_ms,
                    summary.scale_20.encode_ms,
                    summary.hidden_gpu.width_px,
                    summary.hidden_gpu.height_px,
                    summary.hidden_gpu.encode_ms,
                    summary.deterministic_ssim
                );
                return Ok(());
            }
            Err(err) => {
                eprintln!("SPIKE_SNAPSHOT_ERR: {err}");
                std::process::exit(2);
            }
        }
    }

    if let Some(case_name) = parse_arg_value(&args, "--spike-profile=") {
        if let Err(err) = dsd_widgets::spike::run_spike_profile_case(&case_name) {
            eprintln!("SPIKE_PROFILE_ERR: {err}");
            std::process::exit(2);
        }
        return Ok(());
    }

    #[cfg(feature = "egui-spike")]
    if args.iter().any(|a| a == "--egui-spike-bench") {
        let two_win = !args.iter().any(|a| a == "--single-window");
        let empty = args.iter().any(|a| a == "--empty");
        let small = args.iter().any(|a| a == "--1280");
        let (w, h) = if small {
            (1280.0, 720.0)
        } else {
            (2560.0, 1440.0)
        };
        let ppp = if args.iter().any(|a| a == "--scale-200") {
            Some(2.0_f32)
        } else {
            None
        };
        if let Err(err) = dsd_widgets::egui_spike::run_egui_spike_bench(two_win, ppp, empty, w, h) {
            eprintln!("EGUI_SPIKE_ERR: {err}");
            std::process::exit(2);
        }
        return Ok(());
    }

    #[cfg(feature = "egui-spike")]
    if let Some(dir_str) = parse_arg_value(&args, "--egui-spike-snapshot=") {
        if let Err(err) = dsd_widgets::egui_spike::run_egui_hidden_snapshot(&PathBuf::from(dir_str))
        {
            eprintln!("EGUI_SNAPSHOT_ERR: {err}");
            std::process::exit(2);
        }
        return Ok(());
    }

    if args.iter().any(|a| a == "--spike-bench") {
        match dsd_widgets::spike::run_spike_bench(3.5) {
            Ok(s) => {
                println!(
                    "SPIKE_BENCH_OK win1_frames={} win2_frames={} idle_iters={} wall_s={:.3} live_fps={:.2} draw_p50_us={:.1} draw_p99_us={:.1} draw_max_us={:.1} proc_cpu_pct={:.2} ui_thread_cpu_pct={:.2} gpu_5120_frames={} gpu_5120_fps={:.1} gpu_5120_p50_us={:.1} gpu_5120_p99_us={:.1} gpu_5120_cpu_pct={:.2}",
                    s.live_frames_window1,
                    s.live_frames_window2,
                    s.idle_loop_iterations,
                    s.live_wall_secs,
                    s.live_fps,
                    s.live_draw_p50_us,
                    s.live_draw_p99_us,
                    s.live_draw_max_us,
                    s.live_cpu_pct_one_core,
                    s.live_ui_thread_cpu_pct,
                    s.gpu_5120x2880_frames,
                    s.gpu_5120x2880_fps,
                    s.gpu_5120x2880_p50_us,
                    s.gpu_5120x2880_p99_us,
                    s.gpu_5120x2880_cpu_pct
                );
                return Ok(());
            }
            Err(err) => {
                eprintln!("SPIKE_BENCH_ERR: {err}");
                std::process::exit(2);
            }
        }
    }

    dsd_widgets::win32_shell::enable_per_monitor_dpi_v2();

    let pipe_arg = parse_arg_value(&args, "--pipe=");
    let shm_arg = parse_arg_value(&args, "--telemetry-shm=");
    let standalone = args.iter().any(|a| a == "--standalone");
    let first_run_flag = args.iter().any(|a| a == "--first-run");
    let no_first_run = args.iter().any(|a| a == "--no-first-run");
    let quit_after_secs = parse_arg_value(&args, "--quit-after=")
        .and_then(|s| s.parse::<f32>().ok())
        .filter(|&v| v > 0.0);

    Application::new(move |cx| {
        dsd_widgets::register_embedded_fonts(cx);
        let isolated_fresh = std::env::var_os("DSD_MIXER_PROFILE_DIR").is_some()
            && dsd_widgets::shell_state::is_fresh_ui_profile();
        let interactive_fresh = !standalone
            && quit_after_secs.is_none()
            && dsd_widgets::shell_state::is_fresh_ui_profile();
        let start_wizard = !no_first_run && (first_run_flag || isolated_fresh || interactive_fresh);
        let state = Rc::new(RefCell::new(if first_run_flag || isolated_fresh {
            dsd_widgets::shell_state::DesktopShellState::empty_console_profile()
        } else {
            let mut st = dsd_widgets::shell_state::DesktopShellState::default();
            if start_wizard {
                st.first_run_wizard.open = true;
            }
            st
        }));
        let (hms, sec) = live_bridge::format_local_hms_now();
        {
            let mut st = state.borrow_mut();
            st.clock_hms = hms;
            st.clock_second_tick = sec;
        }

        let bridge = Rc::new(RefCell::new(live_bridge::LiveBridgeHandle::start(
            pipe_arg.clone(),
            shm_arg.clone(),
            standalone,
        )));
        let strip_handles: dsd_widgets::shell_view::StripHandleList =
            Rc::new(RefCell::new(Vec::new()));
        let win_entity: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));
        let root_entity: Rc<Cell<Option<Entity>>> = Rc::new(Cell::new(None));

        let st_win = state.clone();
        let br_win = bridge.clone();
        let sh_win = strip_handles.clone();
        let we_win = win_entity.clone();
        let re_win = root_entity.clone();
        let launched = Instant::now();

        let st_detached = state.clone();
        let br_detached = bridge.clone();
        let detached_target = Rc::new(RefCell::new(
            dsd_widgets::side_panel::SidePanelHostTarget::default(),
        ));
        let dt_detached = detached_target.clone();
        let (dx, dy, dw, dh) =
            dsd_widgets::win32_shell::clamp_window_to_monitor_work_area(1320, 80, 440, 700);
        let detached_win = Window::new(cx, move |cx| {
            let br_cmd = br_detached.clone();
            let on_cmd: dsd_widgets::shell_state::ShellCommandCallback = Rc::new(move |cmd| {
                br_cmd.borrow().send_command(cmd);
            });
            dsd_widgets::side_panel::build_side_panel_host(
                cx,
                st_detached.clone(),
                dt_detached.clone(),
                true,
                Some(on_cmd),
            );
        })
        .title("DSD Mixer - Side Panel")
        .inner_size((dw, dh))
        .position((dx, dy))
        .visible(false)
        .entity();

        let prev_detached = Rc::new(Cell::new(false));
        let pd_timer = prev_detached.clone();

        let w = Window::new(cx, move |cx| {
            let br_cmd = br_win.clone();
            let on_cmd: dsd_widgets::shell_state::ShellCommandCallback = Rc::new(move |cmd| {
                br_cmd.borrow().send_command(cmd);
            });

            let root_e = dsd_widgets::shell_view::build_live_desktop_shell_with_handles(
                cx,
                st_win.clone(),
                dsd_widgets::shell_state::ActiveSurfaceView::MainConsole,
                1280,
                Some(on_cmd),
                Some(sh_win.clone()),
            );
            re_win.set(Some(root_e));

            let dark_styled = Rc::new(Cell::new(false));
            let st_t = st_win.clone();
            let br_t = br_win.clone();
            let sh_t = sh_win.clone();
            let we_t = we_win.clone();
            let re_t = re_win.clone();
            let ds_t = dark_styled.clone();
            let dt_timer = detached_target.clone();
            let pd_cb = pd_timer.clone();

            let timer = cx.add_timer(Duration::from_millis(33), None, move |cx, action| {
                if let TimerAction::Tick(_) = action {
                    if !ds_t.get()
                        && dsd_widgets::win32_shell::apply_dark_title_bar_to_process_windows() > 0
                    {
                        ds_t.set(true);
                    }

                    let mut need_draw = false;
                    let mut det_changed: Option<bool> = None;
                    {
                        let mut st = st_t.borrow_mut();
                        if st.panel_host.detached != pd_cb.get() {
                            pd_cb.set(st.panel_host.detached);
                            det_changed = Some(st.panel_host.detached);
                        }
                        if br_t.borrow_mut().poll_updates(&mut st) {
                            dsd_widgets::shell_view::sync_strip_handles(&st, &sh_t);
                            need_draw = true;
                        }
                        let (hms_now, sec_now) = live_bridge::format_local_hms_now();
                        if st.clock_second_tick != sec_now {
                            st.clock_hms = hms_now;
                            st.clock_second_tick = sec_now;
                            need_draw = true;
                        }
                    }

                    if let Some(det) = det_changed {
                        cx.emit_to(detached_win, WindowEvent::SetVisible(det));
                        let st = st_t.borrow();
                        dsd_widgets::side_panel::sync_side_panel_host_ui(
                            cx,
                            &dt_timer.borrow(),
                            &st,
                        );
                        ds_t.set(false);
                        need_draw = true;
                    }

                    if need_draw {
                        if let Some(re) = re_t.get() {
                            cx.with_current(re, |cx| cx.needs_redraw());
                        }
                    }

                    if let Some(limit) = quit_after_secs {
                        if launched.elapsed().as_secs_f32() >= limit {
                            cx.emit_to(detached_win, WindowEvent::WindowClose);
                            if let Some(win_e) = we_t.get() {
                                cx.emit_to(win_e, WindowEvent::WindowClose);
                            }
                        }
                    }
                }
            });
            cx.start_timer(timer);
        })
        .title("DSD Mixer UI")
        .inner_size((1280, 720));
        win_entity.set(Some(w.entity()));
    })
    .run()
}

#[cfg(test)]
mod tests {
    #[test]
    fn crate_constants_wired() {
        assert_eq!(dsd_link::DSDCP_PROTOCOL_VERSION, 2);
        assert_eq!(dsd_widgets::shell_grid_px(), 4);
    }
}
