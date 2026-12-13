use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::draw_stereo_meter;
use crate::routing_matrix::RoutingMatrixView;
use crate::shell_state::{
    build_command_registry, calc_snapped_strip_bay_layout, dispatch_keyboard_shortcut,
    filter_palette_actions, find_first_overlap, ActiveSurfaceView, BankTab, BroadcastMeterMode,
    DesktopShellState, ErrorKind, EventCategory, LabeledRect, MixFocus, ShellCommand,
    ShellCommandCallback, ShortcutKey, ShortcutModifiers, SidePanelId, WIZARD_LOUDNESS_OPTIONS,
};
use crate::side_panel::{build_side_panel_host, sync_side_panel_host_ui, SidePanelHostTarget};
use crate::snapshot::{render_offscreen_snapshot_png, SnapshotResult};
use crate::strip::{ConsoleStripView, StripInteractionEvent};
use crate::strip_geom::strip_geometry;
use crate::strip_output::{BusBankView, OutputBayStripView};
use crate::topbar::{topbar_overflow_menu_ids, topbar_total_height, DhdTopBarView};
use crate::{to_skia_color, to_skia_color_alpha, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Paint, PaintStyle, Point, RRect, Rect};

struct SurroundMixBarView {
    state: Rc<RefCell<DesktopShellState>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl SurroundMixBarView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self { state, on_cmd }
            .build(cx, |_| {})
            .background_color(to_vizia_color(shell::BG_PANEL))
    }

    fn compute_chips(
        b: BoundingBox,
        scale: f32,
        st: &DesktopShellState,
    ) -> (Vec<(MixFocus, Rect, bool)>, Rect, Rect) {
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let tp = Paint::default();
        let btn_h = 24.0 * scale;
        let btn_y = b.y + (b.h - btn_h) * 0.5;
        let mut x = b.x + 86.0 * scale;
        let g = 4.0 * scale;

        let mix_defs: [(&str, MixFocus, bool); 6] = [
            ("MAIN", MixFocus::Main, true),
            ("OUT 1", MixFocus::Output(0), true),
            ("OUT 2", MixFocus::Output(1), true),
            ("OUT 3", MixFocus::Output(2), true),
            ("OUT 4", MixFocus::Output(3), true),
            ("AUX (OPEN-Q)", MixFocus::Main, false),
        ];
        let mut mix_rects = Vec::with_capacity(mix_defs.len());
        for &(lbl, ref focus, enabled) in &mix_defs {
            let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
            let w = mb.width() + 16.0 * scale;
            let r = Rect::from_xywh(x, btn_y, w, btn_h);
            x = r.right + g;
            mix_rects.push((focus.clone(), r, enabled));
        }

        let mut rx = b.x + b.w - 12.0 * scale;
        let broadcast_lbl = if st.broadcast_meter_mode == BroadcastMeterMode::SamplePeak {
            "BROADCAST".to_string()
        } else {
            format!("METER: {}", st.broadcast_meter_mode.short_tag())
        };
        let (_, bb) = font_sm.measure_str(&broadcast_lbl, Some(&tp));
        let bw = bb.width() + 16.0 * scale;
        rx -= bw;
        let broadcast_r = Rect::from_xywh(rx, btn_y, bw, btn_h);

        rx -= g;
        let peak_lbl = "PEAK";
        let (_, pb) = font_sm.measure_str(peak_lbl, Some(&tp));
        let pw = pb.width() + 16.0 * scale;
        rx -= pw;
        let peak_r = Rect::from_xywh(rx, btn_y, pw, btn_h);
        (mix_rects, peak_r, broadcast_r)
    }
}

impl View for SurroundMixBarView {
    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_mono = make_font(&tf.mono_medium, 11.0 * scale);

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_line(
            Point::new(b.x, b.y + b.h - 0.5),
            Point::new(b.x + b.w, b.y + b.h - 0.5),
            &stroke,
        );

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            "MIX FOCUS",
            Point::new(b.x + 12.0 * scale, b.y + b.h * 0.5 + 4.0 * scale),
            &font_sm,
            &tp,
        );

        let (mix_rects, peak_r, broadcast_r) = Self::compute_chips(b, scale, &st);
        let mix_labels = ["MAIN", "OUT 1", "OUT 2", "OUT 3", "OUT 4", "AUX (OPEN-Q)"];
        for ((focus, r, enabled), lbl) in mix_rects.iter().zip(mix_labels.iter()) {
            let active = *enabled && st.mix_focus == *focus;
            draw_chip(canvas, *r, lbl, active, *enabled, scale, &font_sm);
        }

        let is_peak = st.broadcast_meter_mode == BroadcastMeterMode::SamplePeak;
        let broadcast_lbl = if is_peak {
            "BROADCAST".to_string()
        } else {
            format!("METER: {}", st.broadcast_meter_mode.short_tag())
        };
        draw_chip(
            canvas,
            broadcast_r,
            &broadcast_lbl,
            !is_peak,
            true,
            scale,
            &font_sm,
        );
        draw_chip(canvas, peak_r, "PEAK", is_peak, true, scale, &font_sm);

        let rx = peak_r.left - 12.0 * scale;
        let loud_str = format!("STREAM LUFS {:.1}", st.master_lufs_m);
        let (_, lmb) = font_mono.measure_str(&loud_str, Some(&tp));
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            &loud_str,
            Point::new(rx - lmb.width(), b.y + b.h * 0.5 + 4.0 * scale),
            &font_mono,
            &tp,
        );
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if !matches!(win_ev, WindowEvent::MouseDown(MouseButton::Left)) {
                return;
            }
            let b = cx.bounds();
            let scale = cx.scale_factor().max(1.0);
            let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
            let (mix_rects, peak_r, broadcast_r) = {
                let st = self.state.borrow();
                Self::compute_chips(b, scale, &st)
            };

            if peak_r.contains(pt) {
                {
                    let mut st = self.state.borrow_mut();
                    st.apply_global_meter_mode(BroadcastMeterMode::SamplePeak);
                }
                if let Some(ref cb) = self.on_cmd {
                    cb(ShellCommand::SetBroadcastMeterMode {
                        target: None,
                        mode: BroadcastMeterMode::SamplePeak,
                    });
                }
                cx.needs_redraw();
                return;
            }

            if broadcast_r.contains(pt) {
                let next = {
                    let mut st = self.state.borrow_mut();
                    let next = st.broadcast_meter_mode.next_broadcast();
                    st.apply_global_meter_mode(next);
                    next
                };
                if let Some(ref cb) = self.on_cmd {
                    cb(ShellCommand::SetBroadcastMeterMode {
                        target: None,
                        mode: next,
                    });
                }
                cx.needs_redraw();
                return;
            }

            for (focus, r, enabled) in mix_rects {
                if enabled && r.contains(pt) {
                    self.state.borrow_mut().mix_focus = focus.clone();
                    if let Some(ref cb) = self.on_cmd {
                        cb(ShellCommand::SetMixFocus(focus));
                    }
                    cx.needs_redraw();
                    return;
                }
            }
        });
    }
}

struct MasterBayView {
    state: Rc<RefCell<DesktopShellState>>,
}

impl MasterBayView {
    fn new(cx: &mut Context, state: Rc<RefCell<DesktopShellState>>) -> Handle<'_, Self> {
        Self { state }
            .build(cx, |_| {})
            .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for MasterBayView {
    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_mono = make_font(&tf.mono_bold, 12.0 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let panel_r = Rect::from_xywh(b.x, b.y, b.w, b.h);
        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(RRect::new_rect_xy(panel_r, r_px, r_px), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(RRect::new_rect_xy(panel_r, r_px, r_px), &stroke);

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            "PGM / MASTER",
            Point::new(b.x + 10.0 * scale, b.y + 20.0 * scale),
            &font_sm,
            &tp,
        );

        let rule_r = Rect::from_xywh(
            b.x + 10.0 * scale,
            b.y + 26.0 * scale,
            b.w - 20.0 * scale,
            2.0 * scale,
        );
        fill.set_color(to_skia_color(shell::STATE_OK));
        canvas.draw_rect(rule_r, &fill);

        let meter_top = b.y + 38.0 * scale;
        let meter_h = (b.h - 94.0 * scale).max(60.0 * scale);
        let meter_rect = Rect::from_xywh(
            b.x + (b.w - 28.0 * scale) * 0.5,
            meter_top,
            28.0 * scale,
            meter_h,
        );
        draw_stereo_meter(canvas, meter_rect, scale, st.master_meter, 32);

        let fader_txt = format!("{:+.1} dB", st.master_fader_db);
        let (_, fb) = font_mono.measure_str(&fader_txt, Some(&tp));
        canvas.draw_str(
            &fader_txt,
            Point::new(b.x + (b.w - fb.width()) * 0.5, b.y + b.h - 32.0 * scale),
            &font_mono,
            &tp,
        );

        let lufs_txt = format!("{:.1} LUFS", st.master_lufs_m);
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        let (_, lb) = font_sm.measure_str(&lufs_txt, Some(&tp));
        canvas.draw_str(
            &lufs_txt,
            Point::new(b.x + (b.w - lb.width()) * 0.5, b.y + b.h - 14.0 * scale),
            &font_sm,
            &tp,
        );
    }
}

struct StatusFooterView {
    state: Rc<RefCell<DesktopShellState>>,
    panel_target: Rc<RefCell<SidePanelHostTarget>>,
}

impl StatusFooterView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        panel_target: Rc<RefCell<SidePanelHostTarget>>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            panel_target,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }

    fn compute_footer_zones(
        b: BoundingBox,
        scale: f32,
        st: &DesktopShellState,
    ) -> (Rect, Rect, Rect) {
        let tf = embedded_typefaces();
        let font_mono = make_font(&tf.mono_medium, 10.0 * scale);
        let tp = Paint::default();
        let audio_lbl = format!(
            "{} Hz | {} smp | {} | LAT {:.1} ms",
            st.sample_rate_hz, st.block_size, st.backend_name, st.latency_ms
        );
        let (_, ab) = font_mono.measure_str(&audio_lbl, Some(&tp));
        let audio_r = Rect::from_xywh(
            b.x + 8.0 * scale,
            b.y + 3.0 * scale,
            ab.width() + 10.0 * scale,
            b.h - 6.0 * scale,
        );

        let pal_lbl = "PALETTE (Ctrl+K)";
        let (_, pb) = font_mono.measure_str(pal_lbl, Some(&tp));
        let sess = if st.session_dirty {
            format!("{} *", st.session_name)
        } else {
            st.session_name.clone()
        };
        let (_, sb) = font_mono.measure_str(&sess, Some(&tp));
        let right_reserved = pb.width() + 20.0 * scale + sb.width() + 20.0 * scale;

        let pal_r = Rect::from_xywh(
            (b.x + b.w - sb.width() - pb.width() - 34.0 * scale).max(audio_r.right + 12.0 * scale),
            b.y + 3.0 * scale,
            pb.width() + 14.0 * scale,
            b.h - 6.0 * scale,
        );

        let ticker_left = audio_r.right + 170.0 * scale;
        let ticker_w = (b.x + b.w - right_reserved - ticker_left - 8.0 * scale).max(60.0 * scale);
        let ticker_r = Rect::from_xywh(ticker_left, b.y + 3.0 * scale, ticker_w, b.h - 6.0 * scale);
        (audio_r, ticker_r, pal_r)
    }
}

impl View for StatusFooterView {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            let b = cx.bounds();
            let scale = cx.scale_factor().max(1.0);
            let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
            let (audio_r, ticker_r, pal_r) = {
                let st = self.state.borrow();
                Self::compute_footer_zones(b, scale, &st)
            };
            match win_ev {
                WindowEvent::MouseMove(_, _) => {
                    let over = audio_r.contains(pt);
                    let mut st = self.state.borrow_mut();
                    if st.latency_hover != over {
                        st.latency_hover = over;
                        cx.needs_redraw();
                    }
                }
                WindowEvent::MouseDown(MouseButton::Left) => {
                    if ticker_r.contains(pt) {
                        let mut st = self.state.borrow_mut();
                        st.panel_host.open_panel(SidePanelId::EventLog);
                        st.active_panel = SidePanelId::EventLog.key().to_string();
                        sync_side_panel_host_ui(cx, &self.panel_target.borrow(), &st);
                    } else if pal_r.contains(pt) {
                        let mut st = self.state.borrow_mut();
                        st.command_palette.open = !st.command_palette.open;
                        st.command_palette.query.clear();
                        st.command_palette.selected_idx = 0;
                        cx.needs_redraw();
                    }
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_mono = make_font(&tf.mono_medium, 10.0 * scale);
        let r_px = 3.0 * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_line(
            Point::new(b.x, b.y + 0.5),
            Point::new(b.x + b.w, b.y + 0.5),
            &stroke,
        );

        let (audio_r, ticker_r, pal_r) = Self::compute_footer_zones(b, scale, &st);
        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(if st.latency_hover {
            shell::ACCENT
        } else {
            shell::TEXT_SECONDARY
        }));
        let audio_lbl = format!(
            "{} Hz | {} smp | {} | LAT {:.1} ms",
            st.sample_rate_hz, st.block_size, st.backend_name, st.latency_ms
        );
        canvas.draw_str(
            &audio_lbl,
            Point::new(audio_r.left + 4.0 * scale, b.y + b.h * 0.5 + 3.5 * scale),
            &font_mono,
            &tp,
        );

        // Remote server state (port/TLS/clients) + OBS/VTS + Lock/TB
        let mut rx = audio_r.right + 10.0 * scale;
        let tls_lbl = if st.remote_tls { "TLS" } else { "NO-TLS" };
        let remote_str = format!(":{} {} {}c", st.remote_port, tls_lbl, st.remote_clients);
        tp.set_color(to_skia_color(if st.remote_clients > 0 {
            shell::STATE_OK
        } else {
            shell::TEXT_SECONDARY
        }));
        canvas.draw_str(
            &remote_str,
            Point::new(rx, b.y + b.h * 0.5 + 3.5 * scale),
            &font_mono,
            &tp,
        );
        let (_, rsb) = font_mono.measure_str(&remote_str, Some(&tp));
        rx += rsb.width() + 10.0 * scale;

        let obs_vts = format!(
            "OBS:{} VTS:{}",
            if st.obs_connected { "ON" } else { "OFF" },
            if st.vts_connected { "ON" } else { "OFF" }
        );
        tp.set_color(to_skia_color(if st.obs_connected || st.vts_connected {
            shell::STATE_INFO
        } else {
            shell::TEXT_DISABLED
        }));
        if rx + 85.0 * scale < ticker_r.right {
            canvas.draw_str(
                &obs_vts,
                Point::new(rx, b.y + b.h * 0.5 + 3.5 * scale),
                &font_mono,
                &tp,
            );
            rx += 94.0 * scale;
        }

        // Event log ticker chip (clickable -> opens 5.10 Event Log)
        let eff_ticker = Rect::from_xywh(
            rx.max(ticker_r.left),
            ticker_r.top,
            (pal_r.left - 8.0 * scale - rx.max(ticker_r.left)).max(40.0 * scale),
            ticker_r.height(),
        );
        if eff_ticker.width() >= 90.0 * scale {
            fill.set_color(to_skia_color(shell::BG_BASE));
            canvas.draw_rrect(RRect::new_rect_xy(eff_ticker, r_px, r_px), &fill);
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            let msg = format!("LOG {}", st.latest_event_ticker());
            let show = if msg.len() > 42 {
                format!("{}...", &msg[..39])
            } else {
                msg
            };
            canvas.draw_str(
                &show,
                Point::new(eff_ticker.left + 6.0 * scale, b.y + b.h * 0.5 + 3.5 * scale),
                &font_mono,
                &tp,
            );
        }

        // Ctrl+K Command Palette pill
        fill.set_color(to_skia_color(if st.command_palette.open {
            shell::ACCENT
        } else {
            shell::SURFACE_KEY
        }));
        canvas.draw_rrect(RRect::new_rect_xy(pal_r, r_px, r_px), &fill);
        tp.set_color(to_skia_color(if st.command_palette.open {
            shell::TEXT_ON_ACCENT
        } else {
            shell::TEXT_PRIMARY
        }));
        canvas.draw_str(
            "PALETTE (Ctrl+K)",
            Point::new(pal_r.left + 7.0 * scale, b.y + b.h * 0.5 + 3.5 * scale),
            &font_mono,
            &tp,
        );

        let sess = if st.surface_locked {
            format!("LOCKED | {}", st.session_name)
        } else if st.session_dirty {
            format!("{} *", st.session_name)
        } else {
            st.session_name.clone()
        };
        let (_, sb) = font_mono.measure_str(&sess, Some(&tp));
        tp.set_color(to_skia_color(if st.surface_locked {
            shell::STATE_WARN
        } else {
            shell::TEXT_SECONDARY
        }));
        canvas.draw_str(
            &sess,
            Point::new(
                b.x + b.w - 10.0 * scale - sb.width(),
                b.y + b.h * 0.5 + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );
    }
}

pub fn verify_status_bar_text_bounds(
    phys_w: f32,
    scale: f32,
    state: &DesktopShellState,
) -> Option<String> {
    let b = BoundingBox {
        x: 0.0,
        y: 0.0,
        w: phys_w,
        h: 28.0 * scale,
    };
    let (audio_r, ticker_r, pal_r) = StatusFooterView::compute_footer_zones(b, scale, state);
    let rects = [
        LabeledRect {
            name: "status:audio".to_string(),
            x: audio_r.left,
            y: audio_r.top,
            w: audio_r.width(),
            h: audio_r.height(),
        },
        LabeledRect {
            name: "status:ticker".to_string(),
            x: ticker_r.left,
            y: ticker_r.top,
            w: ticker_r.width(),
            h: ticker_r.height(),
        },
        LabeledRect {
            name: "status:palette".to_string(),
            x: pal_r.left,
            y: pal_r.top,
            w: pal_r.width(),
            h: pal_r.height(),
        },
    ];
    find_first_overlap(&rects).map(|(a, b)| format!("{} overlaps {}", a.name, b.name))
}

fn draw_chip(
    canvas: &Canvas,
    r: Rect,
    label: &str,
    active: bool,
    enabled: bool,
    scale: f32,
    font: &vizia::vg::Font,
) {
    let radius = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(if !enabled {
        shell::BG_BASE
    } else if active {
        shell::ACCENT
    } else {
        shell::SURFACE_KEY
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(if active {
        shell::ACCENT
    } else {
        shell::LINE
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &stroke);

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(if !enabled {
        shell::TEXT_DISABLED
    } else if active {
        shell::TEXT_ON_ACCENT
    } else {
        shell::TEXT_PRIMARY
    }));
    let (_, mb) = font.measure_str(label, Some(&tp));
    canvas.draw_str(
        label,
        Point::new(r.center_x() - mb.width() * 0.5, r.center_y() + 4.0 * scale),
        font,
        &tp,
    );
}

/// Top-level keyboard shortcut & popover overlay handler wrapping the desktop shell.
struct ShellRootView {
    state: Rc<RefCell<DesktopShellState>>,
    on_cmd: Option<ShellCommandCallback>,
    panel_target: Rc<RefCell<SidePanelHostTarget>>,
    last_synced_panel: (bool, i32, SidePanelId),
}

impl ShellRootView {
    fn new<F>(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_cmd: Option<ShellCommandCallback>,
        panel_target: Rc<RefCell<SidePanelHostTarget>>,
        content: F,
    ) -> Handle<'_, Self>
    where
        F: FnOnce(&mut Context),
    {
        let init = {
            let st = state.borrow();
            (
                st.panel_host.open && !st.panel_host.detached,
                st.panel_host.width_px.round() as i32,
                st.panel_host.active_tab,
            )
        };
        Self {
            state,
            on_cmd,
            panel_target,
            last_synced_panel: init,
        }
        .build(cx, content)
        .width(Percentage(100.0))
        .height(Percentage(100.0))
        .background_color(to_vizia_color(shell::BG_BASE))
    }

    fn sync_panel_if_changed(&mut self, cx: &mut EventContext) {
        let cur = {
            let st = self.state.borrow();
            (
                st.panel_host.open && !st.panel_host.detached,
                st.panel_host.width_px.round() as i32,
                st.panel_host.active_tab,
            )
        };
        if cur != self.last_synced_panel {
            self.last_synced_panel = cur;
            let st = self.state.borrow();
            sync_side_panel_host_ui(cx, &self.panel_target.borrow(), &st);
        }
    }
}

impl View for ShellRootView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-shell-root")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        let map_key = |code: Code| -> Option<ShortcutKey> {
            match code {
                Code::KeyK => Some(ShortcutKey::Char('k')),
                Code::KeyS => Some(ShortcutKey::Char('s')),
                Code::KeyO => Some(ShortcutKey::Char('o')),
                Code::KeyZ => Some(ShortcutKey::Char('z')),
                Code::KeyY => Some(ShortcutKey::Char('y')),
                Code::KeyL => Some(ShortcutKey::Char('l')),
                Code::Digit1 => Some(ShortcutKey::Char('1')),
                Code::Digit2 => Some(ShortcutKey::Char('2')),
                Code::Digit3 => Some(ShortcutKey::Char('3')),
                Code::Digit4 => Some(ShortcutKey::Char('4')),
                Code::Digit5 => Some(ShortcutKey::Char('5')),
                Code::Digit6 => Some(ShortcutKey::Char('6')),
                Code::Digit7 => Some(ShortcutKey::Char('7')),
                Code::Digit8 => Some(ShortcutKey::Char('8')),
                Code::Digit9 => Some(ShortcutKey::Char('9')),
                Code::F2 => Some(ShortcutKey::F2),
                Code::Space => Some(ShortcutKey::Space),
                Code::Tab => Some(ShortcutKey::Tab),
                Code::ArrowUp => Some(ShortcutKey::Up),
                Code::ArrowDown => Some(ShortcutKey::Down),
                Code::Enter => Some(ShortcutKey::Enter),
                Code::Backspace => Some(ShortcutKey::Backspace),
                Code::Escape => Some(ShortcutKey::Escape),
                _ => None,
            }
        };

        event.map(|win_ev, _| {
            let mods = ShortcutModifiers {
                ctrl: cx.modifiers().ctrl(),
                shift: cx.modifiers().shift(),
                alt: cx.modifiers().alt(),
            };
            match win_ev {
                WindowEvent::KeyDown(code, _) => {
                    if let Some(sk) = map_key(*code) {
                        let outcome = {
                            let mut st = self.state.borrow_mut();
                            dispatch_keyboard_shortcut(&mut st, sk, mods, true)
                        };
                        for cmd in outcome.commands {
                            if let Some(ref cb) = self.on_cmd {
                                cb(cmd);
                            }
                        }
                        if outcome.panel_sync_needed {
                            self.sync_panel_if_changed(cx);
                        }
                        if outcome.handled {
                            cx.needs_redraw();
                        }
                    }
                }
                WindowEvent::KeyUp(code, _) => {
                    if let Some(sk) = map_key(*code) {
                        let outcome = {
                            let mut st = self.state.borrow_mut();
                            dispatch_keyboard_shortcut(&mut st, sk, mods, false)
                        };
                        for cmd in outcome.commands {
                            if let Some(ref cb) = self.on_cmd {
                                cb(cmd);
                            }
                        }
                        if outcome.handled {
                            cx.needs_redraw();
                        }
                    }
                }
                WindowEvent::CharInput(ch) => {
                    if !mods.ctrl && !mods.alt {
                        let outcome = {
                            let mut st = self.state.borrow_mut();
                            if st.command_palette.open || st.rename_draft.is_some() {
                                dispatch_keyboard_shortcut(
                                    &mut st,
                                    ShortcutKey::Char(*ch),
                                    mods,
                                    true,
                                )
                            } else {
                                Default::default()
                            }
                        };
                        if outcome.handled {
                            cx.needs_redraw();
                        }
                    }
                }
                WindowEvent::MouseUp(_) | WindowEvent::MouseDown(_) => {
                    self.sync_panel_if_changed(cx);
                }
                _ => {}
            }
        });
    }
}

struct ShellOverlayPopover {
    state: Rc<RefCell<DesktopShellState>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl ShellOverlayPopover {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self { state, on_cmd }
            .build(cx, |_| {})
            .position_type(PositionType::Absolute)
            .left(Pixels(0.0))
            .top(Pixels(0.0))
            .width(Percentage(100.0))
            .height(Percentage(100.0))
    }

    fn panel_rect(bounds: BoundingBox, scale: f32, st: &DesktopShellState) -> Option<(bool, Rect)> {
        let top = bounds.y + (topbar_total_height(st.mic_live) + 4.0) * scale;
        if st.preset_list_open {
            let row_h = 28.0 * scale;
            let rows = (st.presets.len().max(1) as f32) * row_h + 62.0 * scale;
            let w = 312.0 * scale;
            let x = (bounds.x + 88.0 * scale)
                .min((bounds.x + bounds.w - w - 8.0 * scale).max(bounds.x));
            Some((true, Rect::from_xywh(x, top, w, rows)))
        } else if st.overflow_menu_open {
            let mut items = topbar_overflow_menu_ids(bounds.w, scale, st);
            items.push("PRESETS".to_string());
            items.push("DARK TITLE BAR".to_string());
            let h = (items.len() as f32) * 28.0 * scale + 36.0 * scale;
            let w = 216.0 * scale;
            Some((
                false,
                Rect::from_xywh(bounds.x + bounds.w - w - 8.0 * scale, top, w, h),
            ))
        } else {
            None
        }
    }
}

fn wizard_card_rect(bounds: BoundingBox, scale: f32) -> Rect {
    let cw = (580.0 * scale)
        .min(bounds.w - 32.0 * scale)
        .max(320.0 * scale);
    let ch = (448.0 * scale)
        .min(bounds.h - 48.0 * scale)
        .max(300.0 * scale);
    let cx = bounds.x + (bounds.w - cw) * 0.5;
    let cy = bounds.y + (bounds.h - ch) * 0.5;
    Rect::from_xywh(cx, cy, cw, ch)
}

fn wizard_step_tab_rects(card: Rect, scale: f32) -> [Rect; 4] {
    let tab_y = card.top + 44.0 * scale;
    let tab_gap = 6.0 * scale;
    let inner_w = card.width() - 32.0 * scale;
    let tab_w = ((inner_w - 3.0 * tab_gap) * 0.25).max(60.0 * scale);
    [0, 1, 2, 3].map(|i| {
        Rect::from_xywh(
            card.left + 16.0 * scale + (i as f32) * (tab_w + tab_gap),
            tab_y,
            tab_w,
            24.0 * scale,
        )
    })
}

fn wizard_footer_rects(card: Rect, scale: f32) -> (Rect, Rect, Rect) {
    let fy = card.bottom - 42.0 * scale;
    let skip_r = Rect::from_xywh(card.left + 16.0 * scale, fy, 96.0 * scale, 28.0 * scale);
    let next_r = Rect::from_xywh(card.right - 144.0 * scale, fy, 128.0 * scale, 28.0 * scale);
    let back_r = Rect::from_xywh(next_r.left - 84.0 * scale, fy, 76.0 * scale, 28.0 * scale);
    (skip_r, back_r, next_r)
}

fn error_banner_row_rects(
    bounds: BoundingBox,
    scale: f32,
    count: usize,
) -> Vec<(Rect, Rect, Rect)> {
    if count == 0 {
        return Vec::new();
    }
    let bw = (bounds.w - 32.0 * scale).clamp(320.0 * scale, 860.0 * scale);
    let row_h = 34.0 * scale;
    let gap = 6.0 * scale;
    let total_h = (count as f32) * row_h + (count.saturating_sub(1) as f32) * gap;
    let bx = bounds.x + 16.0 * scale;
    let top_y = (bounds.y + bounds.h - 36.0 * scale - total_h).max(bounds.y + 8.0 * scale);
    (0..count)
        .map(|i| {
            let y = top_y + (i as f32) * (row_h + gap);
            let row_r = Rect::from_xywh(bx, y, bw, row_h);
            let dismiss_r = Rect::from_xywh(
                row_r.right - 34.0 * scale,
                y + 5.0 * scale,
                26.0 * scale,
                24.0 * scale,
            );
            let act_r = Rect::from_xywh(
                dismiss_r.left - 124.0 * scale,
                y + 5.0 * scale,
                118.0 * scale,
                24.0 * scale,
            );
            (row_r, act_r, dismiss_r)
        })
        .collect()
}

pub fn handle_error_banner_click(
    st: &mut DesktopShellState,
    bounds: BoundingBox,
    pt: Point,
    scale: f32,
) -> Option<Vec<ShellCommand>> {
    if st.error_banners.is_empty() {
        return None;
    }
    let rows = error_banner_row_rects(bounds, scale, st.error_banners.len());
    for (idx, (_, act_r, dismiss_r)) in rows.into_iter().enumerate() {
        if act_r.contains(pt) {
            return Some(st.resolve_error_banner(idx));
        }
        if dismiss_r.contains(pt) {
            st.error_banners.remove(idx);
            return Some(Vec::new());
        }
    }
    None
}

pub fn handle_first_run_wizard_click(
    st: &mut DesktopShellState,
    bounds: BoundingBox,
    pt: Point,
    scale: f32,
) -> Option<Vec<ShellCommand>> {
    if !st.first_run_wizard.open {
        return None;
    }
    let card = wizard_card_rect(bounds, scale);
    let tabs = wizard_step_tab_rects(card, scale);
    for (idx, tr) in tabs.iter().enumerate() {
        if tr.contains(pt) {
            st.first_run_wizard.step = idx as u8;
            return Some(Vec::new());
        }
    }
    let (skip_r, back_r, next_r) = wizard_footer_rects(card, scale);
    if skip_r.contains(pt) {
        st.first_run_wizard.open = false;
        return Some(Vec::new());
    }
    if back_r.contains(pt) && st.first_run_wizard.step > 0 {
        st.first_run_wizard.step -= 1;
        return Some(Vec::new());
    }
    if next_r.contains(pt) {
        if st.first_run_wizard.step < 3 {
            st.first_run_wizard.step += 1;
            return Some(Vec::new());
        } else {
            return Some(st.finish_first_run_wizard(true));
        }
    }

    let body_x = card.left + 16.0 * scale;
    let body_w = card.width() - 32.0 * scale;
    let row_y0 = card.top + 110.0 * scale;
    match st.first_run_wizard.step {
        0 => {
            let devs: Vec<String> = st
                .available_input_devices
                .iter()
                .filter(|d| !d.eq_ignore_ascii_case("None"))
                .take(4)
                .cloned()
                .collect();
            for (idx, dev) in devs.into_iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 36.0 * scale,
                    body_w,
                    30.0 * scale,
                );
                if r.contains(pt) {
                    st.first_run_wizard.selected_mic_device = dev;
                    return Some(Vec::new());
                }
            }
        }
        1 => {
            let outs: Vec<String> = st
                .available_output_devices
                .iter()
                .take(4)
                .cloned()
                .collect();
            for (idx, dev) in outs.into_iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 36.0 * scale,
                    body_w,
                    30.0 * scale,
                );
                if r.contains(pt) {
                    st.first_run_wizard.selected_output_device = dev;
                    return Some(Vec::new());
                }
            }
        }
        2 => {
            for (idx, (_, lufs)) in WIZARD_LOUDNESS_OPTIONS.iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 44.0 * scale,
                    body_w,
                    36.0 * scale,
                );
                if r.contains(pt) {
                    st.first_run_wizard.loudness_target_lufs = *lufs;
                    return Some(Vec::new());
                }
            }
        }
        _ => {}
    }
    Some(Vec::new())
}

fn draw_error_banner_stack(
    canvas: &Canvas,
    bounds: BoundingBox,
    scale: f32,
    st: &DesktopShellState,
) {
    let tf = embedded_typefaces();
    let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
    let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
    let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    let mut tp = Paint::default();
    tp.set_anti_alias(true);

    let rows = error_banner_row_rects(bounds, scale, st.error_banners.len());
    for (banner, (row_r, act_r, dismiss_r)) in st.error_banners.iter().zip(rows.iter()) {
        let sev_col = match banner.kind {
            ErrorKind::DeviceLost { .. } | ErrorKind::PluginCrash { .. } => shell::STATE_ALARM,
            ErrorKind::PortInUse { .. } => shell::STATE_WARN,
        };
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(RRect::new_rect_xy(*row_r, r_px, r_px), &fill);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(sev_col));
        canvas.draw_rrect(RRect::new_rect_xy(*row_r, r_px, r_px), &stroke);

        fill.set_color(to_skia_color(sev_col));
        canvas.draw_rect(
            Rect::from_xywh(
                row_r.left,
                row_r.top + 2.0 * scale,
                4.0 * scale,
                row_r.height() - 4.0 * scale,
            ),
            &fill,
        );

        let text_clip = Rect::from_xywh(
            row_r.left + 12.0 * scale,
            row_r.top + 2.0 * scale,
            (act_r.left - row_r.left - 18.0 * scale).max(60.0),
            row_r.height() - 4.0 * scale,
        );
        canvas.save();
        canvas.clip_rect(text_clip, None, true);
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            &banner.headline,
            Point::new(row_r.left + 12.0 * scale, row_r.center_y() + 4.0 * scale),
            &font_sm,
            &tp,
        );
        canvas.restore();

        fill.set_color(to_skia_color(shell::ACCENT));
        canvas.draw_rrect(RRect::new_rect_xy(*act_r, r_px, r_px), &fill);
        tp.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
        let (_, ab) = font_mono.measure_str(&banner.action_label, Some(&tp));
        canvas.draw_str(
            &banner.action_label,
            Point::new(
                act_r.center_x() - ab.width() * 0.5,
                act_r.center_y() + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );

        fill.set_color(to_skia_color(shell::SURFACE_KEY));
        canvas.draw_rrect(RRect::new_rect_xy(*dismiss_r, r_px, r_px), &fill);
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        let (_, xb) = font_mono.measure_str("X", Some(&tp));
        canvas.draw_str(
            "X",
            Point::new(
                dismiss_r.center_x() - xb.width() * 0.5,
                dismiss_r.center_y() + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );
    }
}

fn draw_first_run_wizard_overlay(
    canvas: &Canvas,
    bounds: BoundingBox,
    scale: f32,
    st: &DesktopShellState,
) {
    let tf = embedded_typefaces();
    let font_title = make_font(&tf.inter_semibold, 15.0 * scale);
    let font_sm = make_font(&tf.inter_semibold, 11.5 * scale);
    let font_reg = make_font(&tf.inter_regular, 11.0 * scale);
    let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
    let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color_alpha(shell::BG_BASE, 0.78));
    canvas.draw_rect(
        Rect::from_xywh(bounds.x, bounds.y, bounds.w, bounds.h),
        &fill,
    );

    let card = wizard_card_rect(bounds, scale);
    fill.set_color(to_skia_color(shell::BG_PANEL));
    canvas.draw_rrect(RRect::new_rect_xy(card, r_px, r_px), &fill);
    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(shell::LINE));
    canvas.draw_rrect(RRect::new_rect_xy(card, r_px, r_px), &stroke);

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
    canvas.draw_str(
        "First-Run Setup Wizard",
        Point::new(card.left + 16.0 * scale, card.top + 28.0 * scale),
        &font_title,
        &tp,
    );
    let blk = format!(
        "Default block: {} smp / 48 kHz",
        st.first_run_wizard.block_size
    );
    tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
    let (_, bb) = font_mono.measure_str(&blk, Some(&tp));
    canvas.draw_str(
        &blk,
        Point::new(
            card.right - 16.0 * scale - bb.width(),
            card.top + 26.0 * scale,
        ),
        &font_mono,
        &tp,
    );

    let step_titles = [
        "1. Main Mic",
        "2. Stream Out",
        "3. Loudness",
        "4. Four Modes",
    ];
    let tabs = wizard_step_tab_rects(card, scale);
    for (idx, (tr, lbl)) in tabs.iter().zip(step_titles.iter()).enumerate() {
        let active = idx as u8 == st.first_run_wizard.step;
        fill.set_color(to_skia_color(if active {
            shell::ACCENT
        } else {
            shell::SURFACE_KEY
        }));
        canvas.draw_rrect(RRect::new_rect_xy(*tr, r_px, r_px), &fill);
        tp.set_color(to_skia_color(if active {
            shell::TEXT_ON_ACCENT
        } else {
            shell::TEXT_SECONDARY
        }));
        let (_, lb) = font_mono.measure_str(lbl, Some(&tp));
        canvas.draw_str(
            lbl,
            Point::new(
                tr.center_x() - lb.width() * 0.5,
                tr.center_y() + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );
    }

    let body_x = card.left + 16.0 * scale;
    let body_w = card.width() - 32.0 * scale;
    let head_y = card.top + 96.0 * scale;
    let row_y0 = card.top + 110.0 * scale;

    match st.first_run_wizard.step {
        0 => {
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Pick main mic and check speaking RMS level (target -18 dBFS)",
                Point::new(body_x, head_y),
                &font_reg,
                &tp,
            );
            let devs: Vec<String> = st
                .available_input_devices
                .iter()
                .filter(|d| !d.eq_ignore_ascii_case("None"))
                .take(4)
                .cloned()
                .collect();
            for (idx, dev) in devs.iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 36.0 * scale,
                    body_w,
                    30.0 * scale,
                );
                let sel = *dev == st.first_run_wizard.selected_mic_device;
                fill.set_color(to_skia_color(shell::BG_RAISED));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                if sel {
                    stroke.set_color(to_skia_color(shell::ACCENT));
                    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
                }
                tp.set_color(to_skia_color(if sel {
                    shell::ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                canvas.draw_str(
                    dev,
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
            }
            let meter_y = row_y0 + 154.0 * scale;
            let bar_r = Rect::from_xywh(body_x, meter_y, body_w, 18.0 * scale);
            fill.set_color(to_skia_color(shell::BG_BASE));
            canvas.draw_rrect(RRect::new_rect_xy(bar_r, r_px, r_px), &fill);
            let norm = ((st.first_run_wizard.mic_rms_dbfs + 60.0) / 60.0).clamp(0.0, 1.0);
            fill.set_color(to_skia_color(shell::STATE_OK));
            canvas.draw_rrect(
                RRect::new_rect_xy(
                    Rect::from_xywh(bar_r.left, bar_r.top, bar_r.width() * norm, bar_r.height()),
                    r_px,
                    r_px,
                ),
                &fill,
            );
            // Target -18 dBFS speaking zone marker (-21..-15 dBFS)
            let z0 = ((60.0 - 21.0) / 60.0) * bar_r.width();
            let z1 = ((60.0 - 15.0) / 60.0) * bar_r.width();
            stroke.set_stroke_width(2.0 * scale);
            stroke.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_rect(
                Rect::from_xywh(bar_r.left + z0, bar_r.top, z1 - z0, bar_r.height()),
                &stroke,
            );
            stroke.set_stroke_width(1.0 * scale);
            let rms_line = format!(
                "Speaking level: {:.1} dBFS RMS (target -18.0 dBFS)",
                st.first_run_wizard.mic_rms_dbfs
            );
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                &rms_line,
                Point::new(body_x, meter_y + 34.0 * scale),
                &font_mono,
                &tp,
            );
        }
        1 => {
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Pick stream output hardware or the DSD Virtual Audio Device",
                Point::new(body_x, head_y),
                &font_reg,
                &tp,
            );
            for (idx, dev) in st.available_output_devices.iter().take(4).enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 36.0 * scale,
                    body_w,
                    30.0 * scale,
                );
                let sel = *dev == st.first_run_wizard.selected_output_device;
                fill.set_color(to_skia_color(shell::BG_RAISED));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                if sel {
                    stroke.set_color(to_skia_color(shell::ACCENT));
                    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
                }
                tp.set_color(to_skia_color(if sel {
                    shell::ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                canvas.draw_str(
                    dev,
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
            }
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "Buffer size defaults to 128 samples for live broadcast monitoring",
                Point::new(body_x, row_y0 + 168.0 * scale),
                &font_reg,
                &tp,
            );
        }
        2 => {
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Pick platform loudness target (-1.0 dBTP limiter ceiling)",
                Point::new(body_x, head_y),
                &font_reg,
                &tp,
            );
            for (idx, (plat, lufs)) in WIZARD_LOUDNESS_OPTIONS.iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 44.0 * scale,
                    body_w,
                    36.0 * scale,
                );
                let sel = (st.first_run_wizard.loudness_target_lufs - *lufs).abs() < 0.25;
                fill.set_color(to_skia_color(shell::BG_RAISED));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                if sel {
                    stroke.set_color(to_skia_color(shell::ACCENT));
                    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
                }
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    plat,
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
                let tgt = format!("{lufs:.0} LUFS");
                tp.set_color(to_skia_color(if sel {
                    shell::ACCENT
                } else {
                    shell::TEXT_SECONDARY
                }));
                let (_, tb) = font_mono.measure_str(&tgt, Some(&tp));
                canvas.draw_str(
                    &tgt,
                    Point::new(
                        r.right - 10.0 * scale - tb.width(),
                        r.center_y() + 4.0 * scale,
                    ),
                    &font_mono,
                    &tp,
                );
            }
        }
        _ => {
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Ready to create the 4 built-in show modes (Singing, Chat, Narrator, Radio)",
                Point::new(body_x, head_y),
                &font_reg,
                &tp,
            );
            let rows = [
                ("Main Mic", st.first_run_wizard.selected_mic_device.clone()),
                (
                    "Stream Output",
                    st.first_run_wizard.selected_output_device.clone(),
                ),
                (
                    "Target & Block",
                    format!(
                        "{:.0} LUFS | {} samples",
                        st.first_run_wizard.loudness_target_lufs, st.first_run_wizard.block_size
                    ),
                ),
            ];
            for (idx, (k, v)) in rows.iter().enumerate() {
                let r = Rect::from_xywh(
                    body_x,
                    row_y0 + (idx as f32) * 40.0 * scale,
                    body_w,
                    32.0 * scale,
                );
                fill.set_color(to_skia_color(shell::BG_RAISED));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
                canvas.draw_str(
                    k,
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_reg,
                    &tp,
                );
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                let (_, vb) = font_mono.measure_str(v, Some(&tp));
                canvas.draw_str(
                    v,
                    Point::new(
                        r.right - 10.0 * scale - vb.width(),
                        r.center_y() + 4.0 * scale,
                    ),
                    &font_mono,
                    &tp,
                );
            }
            tp.set_color(to_skia_color(shell::STATE_OK));
            canvas.draw_str(
                "Built-in modes: SINGING | CHAT | NARRATOR | RADIO",
                Point::new(body_x, row_y0 + 144.0 * scale),
                &font_mono,
                &tp,
            );
        }
    }

    let (skip_r, back_r, next_r) = wizard_footer_rects(card, scale);
    fill.set_color(to_skia_color(shell::SURFACE_KEY));
    canvas.draw_rrect(RRect::new_rect_xy(skip_r, r_px, r_px), &fill);
    tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
    let (_, skb) = font_sm.measure_str("Skip Setup", Some(&tp));
    canvas.draw_str(
        "Skip Setup",
        Point::new(
            skip_r.center_x() - skb.width() * 0.5,
            skip_r.center_y() + 4.0 * scale,
        ),
        &font_sm,
        &tp,
    );

    fill.set_color(to_skia_color(shell::SURFACE_KEY));
    canvas.draw_rrect(RRect::new_rect_xy(back_r, r_px, r_px), &fill);
    tp.set_color(to_skia_color(if st.first_run_wizard.step > 0 {
        shell::TEXT_PRIMARY
    } else {
        shell::TEXT_DISABLED
    }));
    let (_, bkb) = font_sm.measure_str("Back", Some(&tp));
    canvas.draw_str(
        "Back",
        Point::new(
            back_r.center_x() - bkb.width() * 0.5,
            back_r.center_y() + 4.0 * scale,
        ),
        &font_sm,
        &tp,
    );

    let next_lbl = if st.first_run_wizard.step >= 3 {
        "Finish Setup"
    } else {
        "Next Step"
    };
    fill.set_color(to_skia_color(shell::ACCENT));
    canvas.draw_rrect(RRect::new_rect_xy(next_r, r_px, r_px), &fill);
    tp.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
    let (_, nxb) = font_sm.measure_str(next_lbl, Some(&tp));
    canvas.draw_str(
        next_lbl,
        Point::new(
            next_r.center_x() - nxb.width() * 0.5,
            next_r.center_y() + 4.0 * scale,
        ),
        &font_sm,
        &tp,
    );
}

pub fn verify_first_run_wizard_and_error_bounds(
    phys_w: f32,
    phys_h: f32,
    scale: f32,
    st: &DesktopShellState,
) -> Option<String> {
    let bounds = BoundingBox {
        x: 0.0,
        y: 0.0,
        w: phys_w,
        h: phys_h,
    };
    let card = wizard_card_rect(bounds, scale);
    let mut items = Vec::new();
    for (idx, tr) in wizard_step_tab_rects(card, scale).iter().enumerate() {
        items.push(LabeledRect {
            name: format!("wiz_tab_{idx}"),
            x: tr.left,
            y: tr.top,
            w: tr.width(),
            h: tr.height(),
        });
    }
    let (skip_r, back_r, next_r) = wizard_footer_rects(card, scale);
    for (name, r) in [
        ("wiz_skip", skip_r),
        ("wiz_back", back_r),
        ("wiz_next", next_r),
    ] {
        items.push(LabeledRect {
            name: name.to_string(),
            x: r.left,
            y: r.top,
            w: r.width(),
            h: r.height(),
        });
    }
    if let Some((a, b)) = find_first_overlap(&items) {
        return Some(format!("wizard overlap {} vs {}", a.name, b.name));
    }

    let err_rows = error_banner_row_rects(bounds, scale, st.error_banners.len().max(3));
    let mut err_items = Vec::new();
    for (idx, (row_r, act_r, dismiss_r)) in err_rows.iter().enumerate() {
        err_items.push(LabeledRect {
            name: format!("err_txt_{idx}"),
            x: row_r.left + 8.0 * scale,
            y: row_r.top + 4.0 * scale,
            w: (act_r.left - row_r.left - 14.0 * scale).max(20.0),
            h: row_r.height() - 8.0 * scale,
        });
        err_items.push(LabeledRect {
            name: format!("err_act_{idx}"),
            x: act_r.left,
            y: act_r.top,
            w: act_r.width(),
            h: act_r.height(),
        });
        err_items.push(LabeledRect {
            name: format!("err_x_{idx}"),
            x: dismiss_r.left,
            y: dismiss_r.top,
            w: dismiss_r.width(),
            h: dismiss_r.height(),
        });
    }
    if let Some((a, b)) = find_first_overlap(&err_items) {
        return Some(format!("error banner overlap {} vs {}", a.name, b.name));
    }
    None
}

impl View for ShellOverlayPopover {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let bounds = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
                let mut st = self.state.borrow_mut();
                if let Some(cmds) = handle_first_run_wizard_click(&mut st, bounds, pt, scale) {
                    drop(st);
                    for cmd in cmds {
                        if let Some(ref cb) = self.on_cmd {
                            cb(cmd);
                        }
                    }
                    cx.needs_redraw();
                    return;
                }
                if let Some(cmds) = handle_error_banner_click(&mut st, bounds, pt, scale) {
                    drop(st);
                    for cmd in cmds {
                        if let Some(ref cb) = self.on_cmd {
                            cb(cmd);
                        }
                    }
                    cx.needs_redraw();
                    return;
                }
                if st.pending_live_confirm.is_some() {
                    let cw = 360.0 * scale;
                    let ch = 126.0 * scale;
                    let cx_p = bounds.x + (bounds.w - cw) * 0.5;
                    let cy_p = bounds.y + (bounds.h - ch) * 0.5;
                    let yes_r = Rect::from_xywh(
                        cx_p + 14.0 * scale,
                        cy_p + ch - 40.0 * scale,
                        158.0 * scale,
                        28.0 * scale,
                    );
                    let no_r = Rect::from_xywh(
                        yes_r.right + 12.0 * scale,
                        cy_p + ch - 40.0 * scale,
                        158.0 * scale,
                        28.0 * scale,
                    );
                    if yes_r.contains(pt) {
                        if let Some(pending) = st.pending_live_confirm.take() {
                            match pending.action {
                                crate::shell_state::LiveConfirmAction::SwitchBackend(b) => {
                                    st.audio_panel.backend = b.clone();
                                    st.backend_name = b;
                                }
                                crate::shell_state::LiveConfirmAction::SwitchBlockSize(bs) => {
                                    st.audio_panel.block_size = bs;
                                    st.block_size = bs;
                                }
                                crate::shell_state::LiveConfirmAction::ResetRouting
                                | crate::shell_state::LiveConfirmAction::DeletePreset(_) => {}
                            }
                            st.log_event(EventCategory::System, "LIVE action confirmed");
                        }
                        cx.needs_redraw();
                        return;
                    }
                    if no_r.contains(pt) {
                        st.pending_live_confirm = None;
                        st.log_event(EventCategory::System, "LIVE action cancelled");
                        cx.needs_redraw();
                        return;
                    }
                    return;
                }
                if st.command_palette.open {
                    let pw = (540.0 * scale).min(bounds.w - 32.0 * scale);
                    let filtered = filter_palette_actions(
                        &build_command_registry(&st),
                        &st.command_palette.query,
                    );
                    let rows = filtered.len().clamp(1, 10);
                    let row_h = 28.0 * scale;
                    let ph = 66.0 * scale + (rows as f32) * row_h;
                    let px = bounds.x + (bounds.w - pw) * 0.5;
                    let py = bounds.y + 72.0 * scale;
                    let pal_rect = Rect::from_xywh(px, py, pw, ph);
                    if !pal_rect.contains(pt) {
                        st.command_palette.open = false;
                        cx.needs_redraw();
                        return;
                    }
                    let rel_y = pt.y - (py + 60.0 * scale);
                    if rel_y >= 0.0 {
                        let idx = (rel_y / row_h) as usize;
                        if let Some(act) = filtered.get(idx) {
                            let exec = st.execute_palette_action(&act.id);
                            st.command_palette.open = false;
                            drop(st);
                            for cmd in exec.commands {
                                if let Some(ref cb) = self.on_cmd {
                                    cb(cmd);
                                }
                            }
                            cx.needs_redraw();
                            return;
                        }
                    }
                    return;
                }
                let Some((is_preset_list, rect)) = Self::panel_rect(bounds, scale, &st) else {
                    return;
                };
                if !rect.contains(pt) {
                    st.preset_list_open = false;
                    st.overflow_menu_open = false;
                    cx.needs_redraw();
                    return;
                }
                if is_preset_list {
                    let row_h = 28.0 * scale;
                    let list_top = rect.top + 30.0 * scale;
                    let rel_y = pt.y - list_top;
                    if rel_y >= 0.0 {
                        let idx = (rel_y / row_h) as usize;
                        if let Some(p) = st.presets.get(idx) {
                            let id = p.id.clone();
                            st.activate_preset_by_id(&id);
                            st.preset_list_open = false;
                            drop(st);
                            if let Some(ref cb) = self.on_cmd {
                                cb(ShellCommand::RecallPreset(id));
                            }
                            cx.needs_redraw();
                            return;
                        }
                    }
                    // Bottom "+ STORE PRESET" row
                    if pt.y >= rect.bottom - 30.0 * scale {
                        let next_n = st.presets.len() + 1;
                        let name = format!("User {next_n}");
                        st.preset_list_open = false;
                        drop(st);
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::StorePreset { name });
                        }
                        cx.needs_redraw();
                    }
                } else {
                    let row_h = 28.0 * scale;
                    let mut items = topbar_overflow_menu_ids(bounds.w, scale, &st);
                    items.push("PRESETS".to_string());
                    items.push("REFRESH".to_string());
                    let rel_y = pt.y - (rect.top + 28.0 * scale);
                    if rel_y >= 0.0 {
                        let idx = (rel_y / row_h) as usize;
                        if let Some(id) = items.get(idx).cloned() {
                            st.overflow_menu_open = false;
                            if id != "REFRESH" {
                                if let Some(pid) = SidePanelId::from_topbar_key(&id) {
                                    st.panel_host.toggle_panel(pid);
                                    st.active_panel = if st.panel_host.open {
                                        st.panel_host.active_tab.key().to_string()
                                    } else {
                                        String::new()
                                    };
                                } else {
                                    st.active_panel = if st.active_panel == id {
                                        String::new()
                                    } else {
                                        id.clone()
                                    };
                                }
                            }
                            drop(st);
                            if let Some(ref cb) = self.on_cmd {
                                cb(if id == "REFRESH" {
                                    ShellCommand::RequestStateRefresh
                                } else {
                                    ShellCommand::TogglePanel(id)
                                });
                            }
                            cx.needs_redraw();
                        }
                    }
                }
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let bounds = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        if !st.error_banners.is_empty() {
            draw_error_banner_stack(canvas, bounds, scale, &st);
        }
        if st.pending_live_confirm.is_some() {
            if let Some(ref pending) = st.pending_live_confirm {
                let tf = embedded_typefaces();
                let font_sm = make_font(&tf.inter_semibold, 11.5 * scale);
                let font_reg = make_font(&tf.inter_regular, 11.0 * scale);
                let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
                let cw = 360.0 * scale;
                let ch = 126.0 * scale;
                let cx_p = bounds.x + (bounds.w - cw) * 0.5;
                let cy_p = bounds.y + (bounds.h - ch) * 0.5;
                let card = Rect::from_xywh(cx_p, cy_p, cw, ch);

                let mut fill = Paint::default();
                fill.set_anti_alias(true);
                fill.set_color(to_skia_color(shell::BG_PANEL));
                canvas.draw_rrect(RRect::new_rect_xy(card, r_px, r_px), &fill);

                let mut stroke = Paint::default();
                stroke.set_anti_alias(true);
                stroke.set_style(PaintStyle::Stroke);
                stroke.set_stroke_width(2.0 * scale);
                stroke.set_color(to_skia_color(shell::STATE_LIVE));
                canvas.draw_rrect(RRect::new_rect_xy(card, r_px, r_px), &stroke);

                let mut tp = Paint::default();
                tp.set_anti_alias(true);
                tp.set_color(to_skia_color(shell::STATE_LIVE));
                canvas.draw_str(
                    "LIVE SAFETY CONFIRMATION",
                    Point::new(cx_p + 14.0 * scale, cy_p + 24.0 * scale),
                    &font_sm,
                    &tp,
                );
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    &pending.message,
                    Point::new(cx_p + 14.0 * scale, cy_p + 52.0 * scale),
                    &font_reg,
                    &tp,
                );

                let yes_r = Rect::from_xywh(
                    cx_p + 14.0 * scale,
                    cy_p + ch - 40.0 * scale,
                    158.0 * scale,
                    28.0 * scale,
                );
                let no_r = Rect::from_xywh(
                    yes_r.right + 12.0 * scale,
                    cy_p + ch - 40.0 * scale,
                    158.0 * scale,
                    28.0 * scale,
                );
                fill.set_color(to_skia_color(shell::STATE_LIVE));
                canvas.draw_rrect(RRect::new_rect_xy(yes_r, r_px, r_px), &fill);
                fill.set_color(to_skia_color(shell::SURFACE_KEY));
                canvas.draw_rrect(RRect::new_rect_xy(no_r, r_px, r_px), &fill);
                tp.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
                canvas.draw_str(
                    "CONFIRM",
                    Point::new(yes_r.left + 44.0 * scale, yes_r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    "CANCEL",
                    Point::new(no_r.left + 50.0 * scale, no_r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
                return;
            }
        }
        if st.first_run_wizard.open {
            draw_first_run_wizard_overlay(canvas, bounds, scale, &st);
            return;
        }
        if let Some((is_preset_list, rect)) = Self::panel_rect(bounds, scale, &st) {
            let _ = (is_preset_list, rect);
        } else if st.command_palette.open {
            drop(st);
            let st = self.state.borrow();
            let tf = embedded_typefaces();
            let font_sm = make_font(&tf.inter_semibold, 11.5 * scale);
            let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
            let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
            let pw = (540.0 * scale).min(bounds.w - 32.0 * scale);
            let filtered =
                filter_palette_actions(&build_command_registry(&st), &st.command_palette.query);
            let rows = filtered.len().clamp(1, 10);
            let row_h = 28.0 * scale;
            let ph = 66.0 * scale + (rows as f32) * row_h;
            let px = bounds.x + (bounds.w - pw) * 0.5;
            let py = bounds.y + 72.0 * scale;
            let box_r = Rect::from_xywh(px, py, pw, ph);

            let mut fill = Paint::default();
            fill.set_anti_alias(true);
            fill.set_color(to_skia_color(shell::BG_PANEL));
            canvas.draw_rrect(RRect::new_rect_xy(box_r, r_px, r_px), &fill);

            let mut stroke = Paint::default();
            stroke.set_anti_alias(true);
            stroke.set_style(PaintStyle::Stroke);
            stroke.set_stroke_width(2.0 * scale);
            stroke.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_rrect(RRect::new_rect_xy(box_r, r_px, r_px), &stroke);

            let search_r = Rect::from_xywh(
                px + 10.0 * scale,
                py + 10.0 * scale,
                pw - 20.0 * scale,
                28.0 * scale,
            );
            fill.set_color(to_skia_color(shell::BG_BASE));
            canvas.draw_rrect(RRect::new_rect_xy(search_r, r_px, r_px), &fill);

            let mut tp = Paint::default();
            tp.set_anti_alias(true);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            let prompt = if st.command_palette.query.is_empty() {
                "> Type a command (Esc close, Enter run)...".to_string()
            } else {
                format!("> {}_", st.command_palette.query)
            };
            canvas.draw_str(
                &prompt,
                Point::new(
                    search_r.left + 8.0 * scale,
                    search_r.center_y() + 4.0 * scale,
                ),
                &font_mono,
                &tp,
            );

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                format!(
                    "{} matching actions (all features reachable)",
                    filtered.len()
                ),
                Point::new(px + 12.0 * scale, py + 54.0 * scale),
                &font_mono,
                &tp,
            );

            let sel = st
                .command_palette
                .selected_idx
                .min(filtered.len().saturating_sub(1));
            for (idx, act) in filtered.iter().take(10).enumerate() {
                let rr = Rect::from_xywh(
                    px + 10.0 * scale,
                    py + 60.0 * scale + (idx as f32) * row_h,
                    pw - 20.0 * scale,
                    row_h - 4.0 * scale,
                );
                fill.set_color(to_skia_color(if idx == sel {
                    shell::BG_RAISED
                } else {
                    shell::BG_BASE
                }));
                canvas.draw_rrect(RRect::new_rect_xy(rr, r_px, r_px), &fill);
                if idx == sel {
                    stroke.set_stroke_width(2.0 * scale);
                    stroke.set_color(to_skia_color(shell::ACCENT));
                    canvas.draw_rrect(RRect::new_rect_xy(rr, r_px, r_px), &stroke);
                }
                tp.set_color(to_skia_color(shell::ACCENT));
                canvas.draw_str(
                    act.category,
                    Point::new(rr.left + 8.0 * scale, rr.center_y() + 4.0 * scale),
                    &font_mono,
                    &tp,
                );
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    &act.label,
                    Point::new(rr.left + 84.0 * scale, rr.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
                if !act.shortcut.is_empty() {
                    let (_, sb) = font_mono.measure_str(act.shortcut, Some(&tp));
                    tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
                    canvas.draw_str(
                        act.shortcut,
                        Point::new(
                            rr.right - 8.0 * scale - sb.width(),
                            rr.center_y() + 4.0 * scale,
                        ),
                        &font_mono,
                        &tp,
                    );
                }
            }
            return;
        } else if let Some((ch_idx, ref draft)) = st.rename_draft {
            let tf = embedded_typefaces();
            let font_sm = make_font(&tf.inter_semibold, 11.5 * scale);
            let font_mono = make_font(&tf.mono_medium, 11.0 * scale);
            let r_px = 4.0 * scale;
            let w = 320.0 * scale;
            let h = 68.0 * scale;
            let r = Rect::from_xywh(
                bounds.x + (bounds.w - w) * 0.5,
                bounds.y + 88.0 * scale,
                w,
                h,
            );
            let mut fill = Paint::default();
            fill.set_color(to_skia_color(shell::BG_PANEL));
            canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
            let mut stroke = Paint::default();
            stroke.set_style(PaintStyle::Stroke);
            stroke.set_stroke_width(2.0 * scale);
            stroke.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
            let mut tp = Paint::default();
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                format!("RENAME CH {:02} (Enter save | Esc cancel)", ch_idx + 1),
                Point::new(r.left + 10.0 * scale, r.top + 22.0 * scale),
                &font_sm,
                &tp,
            );
            tp.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_str(
                format!("{draft}_"),
                Point::new(r.left + 10.0 * scale, r.top + 48.0 * scale),
                &font_mono,
                &tp,
            );
            return;
        } else if st.latency_hover && !st.latency_paths.is_empty() {
            let tf = embedded_typefaces();
            let font_mono = make_font(&tf.mono_medium, 10.0 * scale);
            let lines: Vec<String> = st.latency_paths.iter().map(|p| p.summary_line()).collect();
            let row_h = 20.0 * scale;
            let w = 440.0 * scale;
            let h = 16.0 * scale + (lines.len() as f32) * row_h;
            let r = Rect::from_xywh(
                bounds.x + 12.0 * scale,
                bounds.y + bounds.h - 34.0 * scale - h,
                w,
                h,
            );
            let mut fill = Paint::default();
            fill.set_color(to_skia_color(shell::BG_PANEL));
            canvas.draw_rrect(RRect::new_rect_xy(r, 3.0 * scale, 3.0 * scale), &fill);
            let mut stroke = Paint::default();
            stroke.set_style(PaintStyle::Stroke);
            stroke.set_stroke_width(1.0 * scale);
            stroke.set_color(to_skia_color(shell::LINE));
            canvas.draw_rrect(RRect::new_rect_xy(r, 3.0 * scale, 3.0 * scale), &stroke);
            let mut tp = Paint::default();
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            for (idx, line) in lines.iter().enumerate() {
                canvas.draw_str(
                    line,
                    Point::new(
                        r.left + 10.0 * scale,
                        r.top + 18.0 * scale + idx as f32 * row_h,
                    ),
                    &font_mono,
                    &tp,
                );
            }
            return;
        } else if let Some(out_idx) = st.hovered_output_tooltip {
            if let Some(out) = st.outputs.get(out_idx) {
                let tip = out.format_tooltip();
                let tf = embedded_typefaces();
                let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
                let mut tp = Paint::default();
                tp.set_anti_alias(true);
                let (_, tb) = font_mono.measure_str(&tip, Some(&tp));
                let w = (tb.width() + 20.0 * scale).min(bounds.w - 24.0 * scale);
                let h = 28.0 * scale;
                let rx = (bounds.x + bounds.w - w - 12.0 * scale).max(bounds.x + 8.0 * scale);
                let ry = bounds.y + (topbar_total_height(st.mic_live) + 40.0) * scale;
                let r = Rect::from_xywh(rx, ry, w, h);
                let mut fill = Paint::default();
                fill.set_anti_alias(true);
                fill.set_color(to_skia_color(shell::BG_PANEL));
                canvas.draw_rrect(RRect::new_rect_xy(r, 3.0 * scale, 3.0 * scale), &fill);
                let mut stroke = Paint::default();
                stroke.set_anti_alias(true);
                stroke.set_style(PaintStyle::Stroke);
                stroke.set_stroke_width(1.0 * scale);
                stroke.set_color(to_skia_color(shell::ACCENT));
                canvas.draw_rrect(RRect::new_rect_xy(r, 3.0 * scale, 3.0 * scale), &stroke);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    &tip,
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_mono,
                    &tp,
                );
            }
            return;
        }
        let Some((is_preset_list, rect)) = Self::panel_rect(bounds, scale, &st) else {
            return;
        };

        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &stroke);

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));

        if is_preset_list {
            canvas.draw_str(
                "PRESETS (CTRL+1..9) | DIFF PREVIEW: OPEN-Q-3",
                Point::new(rect.left + 10.0 * scale, rect.top + 18.0 * scale),
                &font_mono,
                &tp,
            );
            let row_h = 28.0 * scale;
            for (idx, p) in st.presets.iter().enumerate() {
                let row_y = rect.top + 30.0 * scale + (idx as f32) * row_h;
                let row_r = Rect::from_xywh(
                    rect.left + 6.0 * scale,
                    row_y,
                    rect.width() - 12.0 * scale,
                    row_h - 4.0 * scale,
                );
                fill.set_color(to_skia_color(if p.active {
                    shell::BG_RAISED
                } else {
                    shell::BG_BASE
                }));
                canvas.draw_rrect(RRect::new_rect_xy(row_r, r_px, r_px), &fill);
                if p.active {
                    stroke.set_color(to_skia_color(shell::ACCENT));
                    canvas.draw_rrect(RRect::new_rect_xy(row_r, r_px, r_px), &stroke);
                }
                tp.set_color(to_skia_color(if p.active {
                    shell::ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                let key_hint = if idx < 9 {
                    format!("[Ctrl+{}] {}", idx + 1, p.label)
                } else {
                    p.label.clone()
                };
                canvas.draw_str(
                    &key_hint,
                    Point::new(row_r.left + 8.0 * scale, row_r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
                let meta = format!("{} | {:.0}ms", p.scope, p.fade_ms);
                let (_, mb) = font_mono.measure_str(&meta, Some(&tp));
                tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
                canvas.draw_str(
                    &meta,
                    Point::new(
                        row_r.right - 8.0 * scale - mb.width(),
                        row_r.center_y() + 4.0 * scale,
                    ),
                    &font_mono,
                    &tp,
                );
            }
            let store_r = Rect::from_xywh(
                rect.left + 6.0 * scale,
                rect.bottom - 28.0 * scale,
                rect.width() - 12.0 * scale,
                22.0 * scale,
            );
            fill.set_color(to_skia_color(shell::SURFACE_KEY));
            canvas.draw_rrect(RRect::new_rect_xy(store_r, r_px, r_px), &fill);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "+ STORE CURRENT PRESET",
                Point::new(store_r.left + 8.0 * scale, store_r.center_y() + 4.0 * scale),
                &font_sm,
                &tp,
            );
        } else {
            canvas.draw_str(
                "NAVIGATION / OVERFLOW",
                Point::new(rect.left + 10.0 * scale, rect.top + 18.0 * scale),
                &font_mono,
                &tp,
            );
            let mut items = topbar_overflow_menu_ids(bounds.w, scale, &st);
            items.push("PRESETS".to_string());
            items.push("REFRESH".to_string());
            let row_h = 28.0 * scale;
            for (idx, item) in items.iter().enumerate() {
                let row_y = rect.top + 28.0 * scale + (idx as f32) * row_h;
                let row_r = Rect::from_xywh(
                    rect.left + 6.0 * scale,
                    row_y,
                    rect.width() - 12.0 * scale,
                    row_h - 4.0 * scale,
                );
                fill.set_color(to_skia_color(shell::SURFACE_KEY));
                canvas.draw_rrect(RRect::new_rect_xy(row_r, r_px, r_px), &fill);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    item,
                    Point::new(row_r.left + 8.0 * scale, row_r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
            }
        }
    }
}

pub fn build_desktop_shell_scene(
    cx: &mut Context,
    state: Rc<RefCell<DesktopShellState>>,
    surface: ActiveSurfaceView,
) {
    build_desktop_shell_scene_for_width(cx, state, surface, 1280);
}

pub fn build_desktop_shell_scene_for_width(
    cx: &mut Context,
    state: Rc<RefCell<DesktopShellState>>,
    surface: ActiveSurfaceView,
    logical_w: u32,
) {
    build_live_desktop_shell(cx, state, surface, logical_w, None);
}

pub type StripHandleList = Rc<RefCell<Vec<Rc<RefCell<crate::strip::StripWidgetState>>>>>;

/// Syncs visible channel strip widget handles cleanly from `state.strips[offset..]` (M5-07).
pub fn sync_strip_handles(state: &DesktopShellState, handles: &StripHandleList) {
    let start = state.strip_scroll_offset.min(state.strips.len());
    let borrowed = handles.borrow();
    for (slot_idx, handle) in borrowed.iter().enumerate() {
        if let Some(updated) = state.strips.get(start + slot_idx) {
            *handle.borrow_mut() = updated.clone();
        }
    }
}

#[derive(Default)]
struct BankDeckTargets {
    channels: Option<Entity>,
    bus_bank: Option<Entity>,
    outputs: Option<Entity>,
}

fn apply_bank_deck_visibility(cx: &mut EventContext, targets: &BankDeckTargets, bank: BankTab) {
    let show_ch = if bank.is_channel_bank() {
        Display::Flex
    } else {
        Display::None
    };
    let show_bus = if !bank.is_channel_bank() && bank != BankTab::Outputs {
        Display::Flex
    } else {
        Display::None
    };
    let show_out = if bank == BankTab::Outputs {
        Display::Flex
    } else {
        Display::None
    };
    if let Some(e) = targets.channels {
        cx.with_current(e, |cx| cx.set_display(show_ch));
    }
    if let Some(e) = targets.bus_bank {
        cx.with_current(e, |cx| cx.set_display(show_bus));
    }
    if let Some(e) = targets.outputs {
        cx.with_current(e, |cx| cx.set_display(show_out));
    }
    cx.needs_relayout();
}

struct BankSelectorBarView {
    state: Rc<RefCell<DesktopShellState>>,
    strip_handles: Option<StripHandleList>,
    deck_targets: Rc<RefCell<BankDeckTargets>>,
}

impl BankSelectorBarView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        strip_handles: Option<StripHandleList>,
        deck_targets: Rc<RefCell<BankDeckTargets>>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            strip_handles,
            deck_targets,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }

    fn compute_tab_rects(bounds: BoundingBox, scale: f32) -> Vec<(BankTab, Rect)> {
        let tf = embedded_typefaces();
        let font = make_font(&tf.inter_semibold, 10.5 * scale);
        let tp = Paint::default();
        let mut x = bounds.x + 8.0 * scale;
        let gap = 4.0 * scale;
        let btn_h = (bounds.h - 6.0 * scale).max(16.0 * scale);
        let btn_y = bounds.y + (bounds.h - btn_h) * 0.5;
        let mut out = Vec::with_capacity(BankTab::ALL.len());
        for tab in BankTab::ALL {
            let lbl = tab.label();
            let (_, mb) = font.measure_str(lbl, Some(&tp));
            let w = (mb.width() + 14.0 * scale)
                .min((bounds.w - (x - bounds.x) - 6.0 * scale).max(20.0 * scale));
            out.push((tab, Rect::from_xywh(x, btn_y, w, btn_h)));
            x += w + gap;
        }
        out
    }
}

impl View for BankSelectorBarView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-bank-selector-bar")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let b = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
                for (tab, rect) in Self::compute_tab_rects(b, scale) {
                    if rect.contains(pt) {
                        {
                            let mut st = self.state.borrow_mut();
                            st.select_bank(tab);
                            if let Some(ref handles) = self.strip_handles {
                                sync_strip_handles(&st, handles);
                            }
                        }
                        apply_bank_deck_visibility(cx, &self.deck_targets.borrow(), tab);
                        cx.needs_redraw();
                        break;
                    }
                }
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font = make_font(&tf.inter_semibold, 10.5 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(
            RRect::new_rect_xy(Rect::from_xywh(b.x, b.y, b.w, b.h), r_px, r_px),
            &stroke,
        );

        let tabs = Self::compute_tab_rects(b, scale);
        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        for (tab, rect) in tabs {
            let active = st.selected_bank == tab;
            let dimmed = matches!(tab, BankTab::Ch17_24 | BankTab::Ch25_32)
                && tab.channel_start_idx() >= st.strips.len();
            fill.set_color(to_skia_color(if active {
                shell::ACCENT
            } else if dimmed {
                shell::BG_BASE
            } else {
                shell::SURFACE_KEY
            }));
            canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &fill);

            tp.set_color(to_skia_color(if active {
                shell::TEXT_ON_ACCENT
            } else if dimmed {
                shell::TEXT_DISABLED
            } else {
                shell::TEXT_PRIMARY
            }));
            let (_, mb) = font.measure_str(tab.label(), Some(&tp));
            canvas.draw_str(
                tab.label(),
                Point::new(
                    rect.center_x() - mb.width() * 0.5,
                    rect.center_y() + 3.5 * scale,
                ),
                &font,
                &tp,
            );
        }
    }
}

/// Snapping horizontal strip scrollbar + discrete step arrows (UI 4.2: wheel over scrollbar scrolls strips).
struct StripScrollBarView {
    state: Rc<RefCell<DesktopShellState>>,
    strip_handles: Option<StripHandleList>,
    deck_targets: Rc<RefCell<BankDeckTargets>>,
    visible_slots: usize,
}

impl StripScrollBarView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        strip_handles: Option<StripHandleList>,
        deck_targets: Rc<RefCell<BankDeckTargets>>,
        visible_slots: usize,
    ) -> Handle<'_, Self> {
        Self {
            state,
            strip_handles,
            deck_targets,
            visible_slots,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }

    fn apply_scroll_delta(&self, cx: &mut EventContext, delta: isize) {
        let next_bank = {
            let mut st = self.state.borrow_mut();
            let bay_w = cx.bounds().w / cx.scale_factor().max(1.0);
            if st.scroll_strips_by(delta, bay_w.max(118.0)) {
                if let Some(ref h) = self.strip_handles {
                    sync_strip_handles(&st, h);
                }
                Some(st.selected_bank)
            } else {
                None
            }
        };
        if let Some(bank) = next_bank {
            apply_bank_deck_visibility(cx, &self.deck_targets.borrow(), bank);
            cx.needs_redraw();
        }
    }
}

impl View for StripScrollBarView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-strip-scrollbar")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            let b = cx.bounds();
            let scale = cx.scale_factor().max(1.0);
            let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
            let btn_w = 24.0 * scale;
            let left_r = Rect::from_xywh(b.x, b.y, btn_w, b.h);
            let right_r = Rect::from_xywh(b.x + b.w - btn_w, b.y, btn_w, b.h);
            match win_ev {
                WindowEvent::MouseScroll(_, dy) => {
                    let delta = if *dy < 0.0 { 1 } else { -1 };
                    self.apply_scroll_delta(cx, delta);
                }
                WindowEvent::MouseDown(MouseButton::Left) => {
                    if left_r.contains(pt) {
                        self.apply_scroll_delta(cx, -1);
                    } else if right_r.contains(pt) {
                        self.apply_scroll_delta(cx, 1);
                    } else if pt.x > left_r.right && pt.x < right_r.left {
                        let st = self.state.borrow();
                        let lay = calc_snapped_strip_bay_layout(
                            (b.w / scale).max(118.0),
                            strip_geometry().width,
                            4.0,
                            st.strips.len(),
                            st.strip_scroll_offset,
                        );
                        let frac = ((pt.x - left_r.right) / (right_r.left - left_r.right).max(1.0))
                            .clamp(0.0, 1.0);
                        let target =
                            ((frac * lay.max_offset as f32).round() as usize).min(lay.max_offset);
                        let delta = target as isize - lay.first_visible as isize;
                        drop(st);
                        self.apply_scroll_delta(cx, delta);
                    }
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_mono = make_font(&tf.mono_medium, 9.5 * scale);
        let r_px = 3.0 * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(
            RRect::new_rect_xy(Rect::from_xywh(b.x, b.y, b.w, b.h), r_px, r_px),
            &fill,
        );

        let btn_w = 24.0 * scale;
        let left_r = Rect::from_xywh(
            b.x + 2.0 * scale,
            b.y + 2.0 * scale,
            btn_w - 4.0 * scale,
            b.h - 4.0 * scale,
        );
        let right_r = Rect::from_xywh(
            b.x + b.w - btn_w + 2.0 * scale,
            b.y + 2.0 * scale,
            btn_w - 4.0 * scale,
            b.h - 4.0 * scale,
        );

        fill.set_color(to_skia_color(shell::SURFACE_KEY));
        canvas.draw_rrect(RRect::new_rect_xy(left_r, 2.0 * scale, 2.0 * scale), &fill);
        canvas.draw_rrect(RRect::new_rect_xy(right_r, 2.0 * scale, 2.0 * scale), &fill);

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            "<",
            Point::new(
                left_r.center_x() - 3.0 * scale,
                left_r.center_y() + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );
        canvas.draw_str(
            ">",
            Point::new(
                right_r.center_x() - 3.0 * scale,
                right_r.center_y() + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );

        let track = Rect::from_xywh(
            b.x + btn_w + 4.0 * scale,
            b.y + 3.0 * scale,
            (b.w - btn_w * 2.0 - 94.0 * scale).max(40.0 * scale),
            b.h - 6.0 * scale,
        );
        fill.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rrect(RRect::new_rect_xy(track, 2.0 * scale, 2.0 * scale), &fill);

        let total = st.strips.len().max(1);
        let vis = self.visible_slots.min(total);
        let first = st.strip_scroll_offset.min(total.saturating_sub(vis));
        let thumb_w = (track.width() * (vis as f32 / total as f32)).max(24.0 * scale);
        let thumb_x = track.left
            + (track.width() - thumb_w)
                * if total > vis {
                    first as f32 / (total - vis) as f32
                } else {
                    0.0
                };
        let thumb = Rect::from_xywh(
            thumb_x,
            track.top + 1.0 * scale,
            thumb_w,
            (track.height() - 2.0 * scale).max(4.0),
        );
        fill.set_color(to_skia_color(shell::ACCENT));
        canvas.draw_rrect(RRect::new_rect_xy(thumb, 2.0 * scale, 2.0 * scale), &fill);

        let range_lbl = format!("CH {:02}-{:02} / {:02}", first + 1, first + vis, total);
        let (_, rb) = font_mono.measure_str(&range_lbl, Some(&tp));
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            &range_lbl,
            Point::new(
                right_r.left - 8.0 * scale - rb.width(),
                b.y + b.h * 0.5 + 3.5 * scale,
            ),
            &font_mono,
            &tp,
        );
    }
}

/// Captures Shift+Wheel events over the channel strip bay (ignoring unmodified wheel per UI 4.2).
struct ShiftWheelScrollCatcher {
    state: Rc<RefCell<DesktopShellState>>,
    strip_handles: Option<StripHandleList>,
    deck_targets: Rc<RefCell<BankDeckTargets>>,
}

impl ShiftWheelScrollCatcher {
    fn new<F>(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        strip_handles: Option<StripHandleList>,
        deck_targets: Rc<RefCell<BankDeckTargets>>,
        content: F,
    ) -> Handle<'_, Self>
    where
        F: FnOnce(&mut Context),
    {
        Self {
            state,
            strip_handles,
            deck_targets,
        }
        .build(cx, content)
    }
}

impl View for ShiftWheelScrollCatcher {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseScroll(_, dy) = win_ev {
                if cx.modifiers().shift() {
                    let delta = if *dy < 0.0 { 1 } else { -1 };
                    let bay_w = (cx.bounds().w / cx.scale_factor().max(1.0)).max(118.0);
                    let next_bank = {
                        let mut st = self.state.borrow_mut();
                        if st.scroll_strips_by(delta, bay_w) {
                            if let Some(ref h) = self.strip_handles {
                                sync_strip_handles(&st, h);
                            }
                            Some(st.selected_bank)
                        } else {
                            None
                        }
                    };
                    if let Some(bank) = next_bank {
                        apply_bank_deck_visibility(cx, &self.deck_targets.borrow(), bank);
                        cx.needs_redraw();
                    }
                }
            }
        });
    }
}

/// Compact header above the right Output Bay allowing compact-width paging between OUT 1-2 and OUT 3-4.
struct OutputBayHeaderView {
    state: Rc<RefCell<DesktopShellState>>,
    visible_outs: usize,
}

impl OutputBayHeaderView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        visible_outs: usize,
    ) -> Handle<'_, Self> {
        Self {
            state,
            visible_outs,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for OutputBayHeaderView {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let st_len = self.state.borrow().outputs.len();
                if st_len > self.visible_outs {
                    let mut st = self.state.borrow_mut();
                    let next = if st.output_scroll_offset + self.visible_outs >= st_len {
                        0
                    } else {
                        st.output_scroll_offset + self.visible_outs
                    };
                    st.output_scroll_offset = next;
                    cx.needs_redraw();
                }
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font = make_font(&tf.inter_semibold, 10.0 * scale);
        let mut fill = Paint::default();
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(
            RRect::new_rect_xy(
                Rect::from_xywh(b.x, b.y, b.w, b.h),
                3.0 * scale,
                3.0 * scale,
            ),
            &fill,
        );

        let total = st.outputs.len().max(1);
        let first = st
            .output_scroll_offset
            .min(total.saturating_sub(self.visible_outs));
        let last = (first + self.visible_outs).min(total);
        let title = if total > self.visible_outs {
            format!("OUTPUTS ({}-{} / {}) <PAGE>", first + 1, last, total)
        } else {
            format!("OUTPUTS (1-{total})")
        };
        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            &title,
            Point::new(b.x + 8.0 * scale, b.y + b.h * 0.5 + 3.5 * scale),
            &font,
            &tp,
        );
    }
}

pub fn verify_channel_area_text_bounds(
    phys_w: f32,
    scale: f32,
    state: &DesktopShellState,
) -> Option<String> {
    let logical_w = phys_w / scale.max(1.0);
    let out_count: usize = if logical_w >= 1760.0 { 4 } else { 2 };
    let out_bay_w = (out_count as f32) * 102.0 + ((out_count.saturating_sub(1)) as f32) * 4.0 + 8.0;
    let master_w = if logical_w >= 1760.0 { 132.0 } else { 124.0 };
    let bay_avail_w = (logical_w - 16.0 - out_bay_w - 8.0 - master_w - 8.0).max(118.0);

    let lay = calc_snapped_strip_bay_layout(
        bay_avail_w,
        strip_geometry().width,
        4.0,
        state.strips.len(),
        state.strip_scroll_offset,
    );
    if lay.row_w > bay_avail_w + 0.01 {
        return Some(format!(
            "Channel strip bay overflow at {logical_w}px: row_w={} > bay_avail_w={bay_avail_w}",
            lay.row_w
        ));
    }

    let bank_rects: Vec<LabeledRect> = BankSelectorBarView::compute_tab_rects(
        BoundingBox {
            x: 0.0,
            y: 0.0,
            w: bay_avail_w * scale,
            h: 26.0 * scale,
        },
        scale,
    )
    .into_iter()
    .map(|(t, r)| LabeledRect {
        name: format!("bank:{}", t.label()),
        x: r.left,
        y: r.top,
        w: r.width(),
        h: r.height(),
    })
    .collect();

    if let Some((a, b)) = find_first_overlap(&bank_rects) {
        return Some(format!("{} overlaps {} at {logical_w}px", a.name, b.name));
    }
    None
}

pub fn build_live_desktop_shell(
    cx: &mut Context,
    state: Rc<RefCell<DesktopShellState>>,
    surface: ActiveSurfaceView,
    logical_w: u32,
    on_cmd: Option<ShellCommandCallback>,
) -> Entity {
    build_live_desktop_shell_with_handles(cx, state, surface, logical_w, on_cmd, None)
}

pub fn build_live_desktop_shell_with_handles(
    cx: &mut Context,
    state: Rc<RefCell<DesktopShellState>>,
    surface: ActiveSurfaceView,
    logical_w: u32,
    on_cmd: Option<ShellCommandCallback>,
    strip_handles: Option<StripHandleList>,
) -> Entity {
    let mic_live = state.borrow().mic_live;
    let init_bank = state.borrow().selected_bank;

    let strip_slot_w = strip_geometry().width;
    let visible_out_count: usize = if logical_w >= 1760 { 4 } else { 2 };
    let out_bay_w =
        (visible_out_count as f32) * 102.0 + ((visible_out_count.saturating_sub(1)) as f32) * 4.0;
    let master_w = if logical_w >= 1760 { 132.0 } else { 124.0 };
    let bay_avail_w =
        ((logical_w as f32) - 16.0 - out_bay_w - 8.0 - master_w - 8.0).max(strip_slot_w);
    let snapped = calc_snapped_strip_bay_layout(
        bay_avail_w,
        strip_slot_w,
        4.0,
        state.borrow().strips.len(),
        state.borrow().strip_scroll_offset,
    );
    let strip_count = snapped.visible_count;
    let first_strip = snapped.first_visible;
    let top_h = topbar_total_height(mic_live);

    let root_state = state.clone();
    let root_cmd = on_cmd.clone();
    let overlay_state = state.clone();
    let overlay_cmd = on_cmd.clone();
    let panel_target = Rc::new(RefCell::new(SidePanelHostTarget::default()));
    let panel_target_root = panel_target.clone();
    let panel_target_console = panel_target.clone();
    let root_handle = ShellRootView::new(cx, root_state, root_cmd, panel_target_root, move |cx| {
        VStack::new(cx, move |cx| {
            let st_preset = state.clone();
            let cmd_preset = on_cmd.clone();
            let preset_cb = Rc::new(move |idx: usize| {
                let id_opt = {
                    let mut st = st_preset.borrow_mut();
                    let opt = st.presets.get(idx).map(|p| p.id.clone());
                    if let Some(ref id) = opt {
                        st.activate_preset_by_id(id);
                    }
                    st.preset_list_open = false;
                    st.overflow_menu_open = false;
                    opt
                };
                if let (Some(id), Some(ref cb)) = (id_opt, &cmd_preset) {
                    cb(ShellCommand::RecallPreset(id));
                }
            });

            let st_menu = state.clone();
            let cmd_menu = on_cmd.clone();
            let menu_cb = Rc::new(move |key: &str| {
                let mut st = st_menu.borrow_mut();
                match key {
                    "PRESET LIST" => {
                        st.preset_list_open = !st.preset_list_open;
                        st.overflow_menu_open = false;
                    }
                    "MORE" => {
                        st.overflow_menu_open = !st.overflow_menu_open;
                        st.preset_list_open = false;
                    }
                    "LIVE" => {
                        let next_live = !st.on_air;
                        st.on_air = next_live;
                        st.log_event(
                            EventCategory::System,
                            if next_live {
                                "LIVE interlock ON AIR"
                            } else {
                                "LIVE interlock OFF AIR"
                            },
                        );
                        drop(st);
                        if let Some(ref cb) = cmd_menu {
                            cb(ShellCommand::SetLiveState(next_live));
                        }
                    }
                    other => {
                        st.preset_list_open = false;
                        st.overflow_menu_open = false;
                        if let Some(pid) = SidePanelId::from_topbar_key(other) {
                            st.panel_host.toggle_panel(pid);
                            st.active_panel = if st.panel_host.open {
                                st.panel_host.active_tab.key().to_string()
                            } else {
                                String::new()
                            };
                        } else {
                            st.active_panel = if st.active_panel == other {
                                String::new()
                            } else {
                                other.to_string()
                            };
                        }
                        drop(st);
                        if let Some(ref cb) = cmd_menu {
                            cb(ShellCommand::TogglePanel(other.to_string()));
                        }
                    }
                }
            });

            DhdTopBarView::new(cx, state.clone(), Some(preset_cb), Some(menu_cb))
                .width(Percentage(100.0))
                .height(Pixels(top_h));

            SurroundMixBarView::new(cx, state.clone(), on_cmd.clone())
                .width(Percentage(100.0))
                .height(Pixels(34.0));

            match surface {
                ActiveSurfaceView::MainConsole => {
                    let strips_data: Vec<_> = state
                        .borrow()
                        .strips
                        .iter()
                        .skip(first_strip)
                        .take(strip_count)
                        .cloned()
                        .collect();
                    let total_outs = state.borrow().outputs.len();
                    let master_state = state.clone();
                    let out_state = state.clone();
                    let strip_cmd = on_cmd.clone();
                    let strip_shell_state = state.clone();
                    let handles_target = strip_handles.clone();
                    let bank_handles = strip_handles.clone();
                    let scroll_handles = strip_handles.clone();
                    let wheel_handles = strip_handles.clone();
                    let bus_state = state.clone();
                    let bus_cmd = on_cmd.clone();
                    let out_full_state = state.clone();
                    let out_full_cmd = on_cmd.clone();
                    let out_right_cmd = on_cmd.clone();
                    if let Some(ref hlist) = handles_target {
                        hlist.borrow_mut().clear();
                    }
                    let deck_targets = Rc::new(RefCell::new(BankDeckTargets::default()));
                    let dt_bank = deck_targets.clone();
                    let dt_wheel = deck_targets.clone();
                    let dt_scroll = deck_targets.clone();
                    let dt_views = deck_targets.clone();
                    let bank_state = state.clone();
                    let scroll_state = state.clone();
                    let panel_host_state = state.clone();
                    let panel_host_cmd = on_cmd.clone();
                    HStack::new(cx, move |cx| {
                        // Left: Channel / Bus Bank Selector + Snapping Strip Bay + Scrollbar
                        VStack::new(cx, move |cx| {
                            BankSelectorBarView::new(cx, bank_state, bank_handles, dt_bank)
                                .width(Percentage(100.0))
                                .height(Pixels(26.0));

                            ShiftWheelScrollCatcher::new(
                                cx,
                                strip_shell_state.clone(),
                                wheel_handles,
                                dt_wheel,
                                move |cx| {
                                    let ch_e = HStack::new(cx, move |cx| {
                                        for strip in strips_data {
                                            let st_rc = Rc::new(RefCell::new(strip));
                                            if let Some(ref hlist) = handles_target {
                                                hlist.borrow_mut().push(st_rc.clone());
                                            }
                                            let st_watch = st_rc.clone();
                                            let shell_watch = strip_shell_state.clone();
                                            let cmd_watch = strip_cmd.clone();
                                            let strip_cb: crate::strip::StripEventCallback =
                                                Rc::new(RefCell::new(Box::new(move |ch, ev| {
                                                    if let StripInteractionEvent::StateChanged = ev
                                                    {
                                                        let s = st_watch.borrow().clone();
                                                        let (locked, prev_slot) = {
                                                            let mut parent =
                                                                shell_watch.borrow_mut();
                                                            let lk = parent.surface_locked;
                                                            let prev = parent
                                                                .strips
                                                                .get(ch.saturating_sub(1))
                                                                .cloned();
                                                            if !lk {
                                                                if let Some(slot) = parent
                                                                    .strips
                                                                    .get_mut(ch.saturating_sub(1))
                                                                {
                                                                    *slot = s.clone();
                                                                }
                                                                parent
                                                                    .mark_active_preset_modified();
                                                                parent.refresh_live_flags();
                                                            } else if let Some(slot) = parent
                                                                .strips
                                                                .get_mut(ch.saturating_sub(1))
                                                            {
                                                                slot.muted = s.muted;
                                                            }
                                                            (lk, prev)
                                                        };
                                                        if locked {
                                                            if let Some(prev) = prev_slot {
                                                                let mut restored = prev;
                                                                restored.muted = s.muted;
                                                                *st_watch.borrow_mut() = restored;
                                                            }
                                                            if let Some(ref cb) = cmd_watch {
                                                                cb(ShellCommand::SetParamBool {
                                                                    id: format!("ch.{ch}.mute"),
                                                                    value: s.muted,
                                                                });
                                                            }
                                                            return;
                                                        }
                                                        if let Some(ref cb) = cmd_watch {
                                                            cb(ShellCommand::SetParamFloat {
                                                                id: format!("ch.{ch}.fader"),
                                                                value: s.fader_db,
                                                            });
                                                            cb(ShellCommand::SetParamFloat {
                                                                id: format!("ch.{ch}.gain"),
                                                                value: s.gain_db,
                                                            });
                                                            cb(ShellCommand::SetParamFloat {
                                                                id: format!("ch.{ch}.pan"),
                                                                value: s.pan,
                                                            });
                                                            cb(ShellCommand::SetParamBool {
                                                                id: format!("ch.{ch}.mute"),
                                                                value: s.muted,
                                                            });
                                                            cb(ShellCommand::SetParamBool {
                                                                id: format!("ch.{ch}.pfl"),
                                                                value: s.solo,
                                                            });
                                                            cb(ShellCommand::SetParamBool {
                                                                id: format!("ch.{ch}.on"),
                                                                value: s.on,
                                                            });
                                                            cb(ShellCommand::SetParamBool {
                                                                id: format!("ch.{ch}.hpf"),
                                                                value: s.hpf,
                                                            });
                                                            cb(ShellCommand::SetParamBool {
                                                                id: format!("ch.{ch}.pad"),
                                                                value: s.pad,
                                                            });
                                                        }
                                                    }
                                                })));
                                            ConsoleStripView::new_with_callback(
                                                cx,
                                                st_rc,
                                                Some(strip_cb),
                                            )
                                            .width(Pixels(strip_slot_w))
                                            .height(Stretch(1.0));
                                        }
                                    })
                                    .gap(Pixels(4.0))
                                    .width(Pixels(snapped.row_w))
                                    .height(Stretch(1.0))
                                    .display(if init_bank.is_channel_bank() {
                                        Display::Flex
                                    } else {
                                        Display::None
                                    })
                                    .entity();

                                    let bus_e = BusBankView::new(cx, bus_state, bus_cmd)
                                        .width(Percentage(100.0))
                                        .height(Stretch(1.0))
                                        .display(
                                            if !init_bank.is_channel_bank()
                                                && init_bank != BankTab::Outputs
                                            {
                                                Display::Flex
                                            } else {
                                                Display::None
                                            },
                                        )
                                        .entity();

                                    let out_e = HStack::new(cx, move |cx| {
                                        for idx in 0..total_outs {
                                            OutputBayStripView::new(
                                                cx,
                                                out_full_state.clone(),
                                                idx,
                                                out_full_cmd.clone(),
                                            )
                                            .width(Pixels(118.0))
                                            .height(Stretch(1.0));
                                        }
                                    })
                                    .gap(Pixels(4.0))
                                    .width(Percentage(100.0))
                                    .height(Stretch(1.0))
                                    .display(if init_bank == BankTab::Outputs {
                                        Display::Flex
                                    } else {
                                        Display::None
                                    })
                                    .entity();

                                    {
                                        let mut dt = dt_views.borrow_mut();
                                        dt.channels = Some(ch_e);
                                        dt.bus_bank = Some(bus_e);
                                        dt.outputs = Some(out_e);
                                    }
                                },
                            )
                            .width(Percentage(100.0))
                            .height(Stretch(1.0));

                            StripScrollBarView::new(
                                cx,
                                scroll_state,
                                scroll_handles,
                                dt_scroll,
                                strip_count,
                            )
                            .width(Percentage(100.0))
                            .height(Pixels(18.0));
                        })
                        .gap(Pixels(4.0))
                        .width(Stretch(1.0))
                        .height(Stretch(1.0));

                        // Right: Dedicated Output Strips (console-metal + GR + dB scale + tooltip)
                        VStack::new(cx, move |cx| {
                            OutputBayHeaderView::new(cx, out_state.clone(), visible_out_count)
                                .width(Percentage(100.0))
                                .height(Pixels(22.0));

                            HStack::new(cx, move |cx| {
                                for out_slot in 0..visible_out_count {
                                    OutputBayStripView::new_paged(
                                        cx,
                                        out_state.clone(),
                                        out_slot,
                                        visible_out_count < total_outs,
                                        out_right_cmd.clone(),
                                    )
                                    .width(Pixels(102.0))
                                    .height(Stretch(1.0));
                                }
                            })
                            .gap(Pixels(4.0))
                            .width(Percentage(100.0))
                            .height(Stretch(1.0));
                        })
                        .gap(Pixels(4.0))
                        .width(Pixels(out_bay_w))
                        .height(Stretch(1.0));

                        MasterBayView::new(cx, master_state)
                            .width(Pixels(master_w))
                            .height(Stretch(1.0));

                        let p_ent = build_side_panel_host(
                            cx,
                            panel_host_state,
                            panel_target_console.clone(),
                            false,
                            panel_host_cmd,
                        );
                        panel_target_console.borrow_mut().entity = Some(p_ent);
                    })
                    .gap(Pixels(8.0))
                    .padding(Pixels(6.0))
                    .width(Percentage(100.0))
                    .height(Stretch(1.0));
                }
                ActiveSurfaceView::RoutingMatrix => {
                    let routing_state = Rc::new(RefCell::new(state.borrow().routing.clone()));
                    HStack::new(cx, move |cx| {
                        RoutingMatrixView::new(cx, routing_state)
                            .width(Stretch(1.0))
                            .height(Stretch(1.0));
                    })
                    .padding(Pixels(8.0))
                    .width(Percentage(100.0))
                    .height(Stretch(1.0));
                }
            }

            StatusFooterView::new(cx, state.clone(), panel_target.clone())
                .width(Percentage(100.0))
                .height(Pixels(28.0));
        })
        .width(Percentage(100.0))
        .height(Percentage(100.0));

        ShellOverlayPopover::new(cx, overlay_state, overlay_cmd);
    });
    root_handle.entity()
}

pub fn run_m517_desktop_snapshots(
    out_dir: &Path,
    base_state: &DesktopShellState,
) -> Result<Vec<(String, SnapshotResult)>, String> {
    std::fs::create_dir_all(out_dir).map_err(|e| format!("create_dir_all: {e}"))?;

    let mut results = Vec::new();
    let mut specs: Vec<(&str, u32, u32, f64, DesktopShellState, ActiveSurfaceView)> = Vec::new();
    for (name, w, h, scale, surface) in [
        (
            "desktop_main_1280x720_100.png",
            1280_u32,
            720_u32,
            1.0_f64,
            ActiveSurfaceView::MainConsole,
        ),
        (
            "desktop_main_1920x1080_150.png",
            1920,
            1080,
            1.5,
            ActiveSurfaceView::MainConsole,
        ),
        (
            "desktop_main_2560x1440_200.png",
            2560,
            1440,
            2.0,
            ActiveSurfaceView::MainConsole,
        ),
        (
            "desktop_routing_1920x1080_150.png",
            1920,
            1080,
            1.5,
            ActiveSurfaceView::RoutingMatrix,
        ),
    ] {
        let mut st = base_state.clone();
        if matches!(surface, ActiveSurfaceView::RoutingMatrix) {
            st.active_panel = "ROUTING".to_string();
        }
        specs.push((name, w, h, scale, st, surface));
    }

    let wizard_state = DesktopShellState::empty_console_profile();
    specs.push((
        "first_run_wizard.png",
        1280,
        720,
        1.0,
        wizard_state,
        ActiveSurfaceView::MainConsole,
    ));

    let mut err_state = DesktopShellState::empty_console_profile().with_error_showcase();
    err_state.first_run_wizard.open = false;
    specs.push((
        "empty_and_error_states.png",
        1280,
        720,
        1.0,
        err_state,
        ActiveSurfaceView::MainConsole,
    ));

    for (file_name, w, h, scale, st, surface) in specs {
        let shared = Rc::new(RefCell::new(st));
        let res =
            render_offscreen_snapshot_png(&out_dir.join(file_name), w, h, scale, move |cx| {
                build_desktop_shell_scene_for_width(cx, shared, surface, w);
            })?;
        results.push((file_name.to_string(), res));
    }

    Ok(results)
}
