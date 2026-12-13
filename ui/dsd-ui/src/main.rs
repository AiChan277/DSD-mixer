use std::path::PathBuf;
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

    Application::new(|cx| {
        dsd_widgets::register_embedded_fonts(cx);
        let state = std::rc::Rc::new(std::cell::RefCell::new(
            dsd_widgets::shell_state::DesktopShellState::default(),
        ));
        Window::new(cx, move |cx| {
            dsd_widgets::shell_view::build_desktop_shell_scene(
                cx,
                state.clone(),
                dsd_widgets::shell_state::ActiveSurfaceView::MainConsole,
            );
        })
        .title("DSD Mixer UI")
        .inner_size((1280, 720));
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
