use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::draw_stereo_meter;
use crate::routing_matrix::RoutingMatrixView;
use crate::shell_state::{ActiveSurfaceView, DesktopShellState, MeterDisplayMode, MixFocus};
use crate::snapshot::{render_offscreen_snapshot_png, SnapshotResult};
use crate::strip::ConsoleStripView;
use crate::topbar::{topbar_total_height, DhdTopBarView};
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Paint, PaintStyle, Point, RRect, Rect};

struct SurroundMixBarView {
    state: Rc<RefCell<DesktopShellState>>,
}

impl SurroundMixBarView {
    fn new(cx: &mut Context, state: Rc<RefCell<DesktopShellState>>) -> Handle<'_, Self> {
        Self { state }
            .build(cx, |_| {})
            .background_color(to_vizia_color(shell::BG_PANEL))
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

        let btn_h = 24.0 * scale;
        let btn_y = b.y + (b.h - btn_h) * 0.5;
        let mut x = b.x + 86.0 * scale;
        let g = 4.0 * scale;

        let mix_chips: [(&str, bool, bool); 6] = [
            ("MAIN", st.mix_focus == MixFocus::Main, true),
            ("OUT 1", st.mix_focus == MixFocus::Output(0), true),
            ("OUT 2", st.mix_focus == MixFocus::Output(1), true),
            ("OUT 3", st.mix_focus == MixFocus::Output(2), true),
            ("OUT 4", st.mix_focus == MixFocus::Output(3), true),
            ("AUX (OPEN-Q)", false, false),
        ];

        for &(lbl, active, enabled) in &mix_chips {
            let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
            let w = mb.width() + 16.0 * scale;
            let r = Rect::from_xywh(x, btn_y, w, btn_h);
            draw_chip(canvas, r, lbl, active, enabled, scale, &font_sm);
            x = r.right + g;
        }

        // Right-aligned meter mode switch + loudness target
        let mut rx = b.x + b.w - 12.0 * scale;
        let broadcast_lbl = "BROADCAST (M6-02)";
        let (_, bb) = font_sm.measure_str(broadcast_lbl, Some(&tp));
        let bw = bb.width() + 16.0 * scale;
        rx -= bw;
        draw_chip(
            canvas,
            Rect::from_xywh(rx, btn_y, bw, btn_h),
            broadcast_lbl,
            st.meter_mode == MeterDisplayMode::BroadcastStub,
            true,
            scale,
            &font_sm,
        );

        rx -= g;
        let peak_lbl = "PEAK";
        let (_, pb) = font_sm.measure_str(peak_lbl, Some(&tp));
        let pw = pb.width() + 16.0 * scale;
        rx -= pw;
        draw_chip(
            canvas,
            Rect::from_xywh(rx, btn_y, pw, btn_h),
            peak_lbl,
            st.meter_mode == MeterDisplayMode::Peak,
            true,
            scale,
            &font_sm,
        );

        rx -= 12.0 * scale;
        let loud_str = format!("STREAM LUFS {:.1}", st.master_lufs_m);
        let (_, lmb) = font_mono.measure_str(&loud_str, Some(&tp));
        rx -= lmb.width();
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            &loud_str,
            Point::new(rx, b.y + b.h * 0.5 + 4.0 * scale),
            &font_mono,
            &tp,
        );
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
}

impl StatusFooterView {
    fn new(cx: &mut Context, state: Rc<RefCell<DesktopShellState>>) -> Handle<'_, Self> {
        Self { state }
            .build(cx, |_| {})
            .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for StatusFooterView {
    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_mono = make_font(&tf.mono_medium, 11.0 * scale);

        let mut fill = Paint::default();
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let mut stroke = Paint::default();
        stroke.set_color(to_skia_color(shell::LINE));
        stroke.set_stroke_width(1.0 * scale);
        canvas.draw_line(
            Point::new(b.x, b.y + 0.5),
            Point::new(b.x + b.w, b.y + 0.5),
            &stroke,
        );

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        let left_str = format!(
            "{} Hz | {} smp | Remote: {} client(s) | Pipe: LOCAL LINK OK",
            st.sample_rate_hz, st.block_size, st.remote_clients
        );
        canvas.draw_str(
            &left_str,
            Point::new(b.x + 12.0 * scale, b.y + b.h * 0.5 + 4.0 * scale),
            &font_mono,
            &tp,
        );

        let sess = if st.session_dirty {
            format!("{} *", st.session_name)
        } else {
            st.session_name.clone()
        };
        let (_, sb) = font_mono.measure_str(&sess, Some(&tp));
        canvas.draw_str(
            &sess,
            Point::new(
                b.x + b.w - 12.0 * scale - sb.width(),
                b.y + b.h * 0.5 + 4.0 * scale,
            ),
            &font_mono,
            &tp,
        );
    }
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
    let mic_live = state.borrow().mic_live;
    let strip_slot_w = 120.0_f32;
    let max_fit = (((logical_w as f32 - 160.0) / (strip_slot_w + 4.0))
        .floor()
        .max(4.0)) as usize;
    let strip_count = state.borrow().strips.len().min(max_fit);
    let top_h = topbar_total_height(mic_live);

    VStack::new(cx, move |cx| {
        DhdTopBarView::new(cx, state.clone(), None, None)
            .width(Percentage(100.0))
            .height(Pixels(top_h));

        SurroundMixBarView::new(cx, state.clone())
            .width(Percentage(100.0))
            .height(Pixels(36.0));

        match surface {
            ActiveSurfaceView::MainConsole => {
                let strips_data: Vec<_> = state
                    .borrow()
                    .strips
                    .iter()
                    .take(strip_count)
                    .cloned()
                    .collect();
                let master_state = state.clone();
                HStack::new(cx, move |cx| {
                    HStack::new(cx, move |cx| {
                        for strip in strips_data {
                            ConsoleStripView::new(cx, Rc::new(RefCell::new(strip)))
                                .width(Pixels(strip_slot_w))
                                .height(Stretch(1.0));
                        }
                    })
                    .gap(Pixels(4.0))
                    .width(Stretch(1.0))
                    .height(Stretch(1.0));

                    MasterBayView::new(cx, master_state)
                        .width(Pixels(132.0))
                        .height(Stretch(1.0));
                })
                .gap(Pixels(8.0))
                .padding(Pixels(8.0))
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

        StatusFooterView::new(cx, state.clone())
            .width(Percentage(100.0))
            .height(Pixels(28.0));
    })
    .width(Percentage(100.0))
    .height(Percentage(100.0))
    .background_color(to_vizia_color(shell::BG_BASE));
}

pub fn run_m517_desktop_snapshots(
    out_dir: &Path,
    base_state: &DesktopShellState,
) -> Result<Vec<(String, SnapshotResult)>, String> {
    std::fs::create_dir_all(out_dir).map_err(|e| format!("create_dir_all: {e}"))?;

    let mut results = Vec::new();
    let specs: [(&str, u32, u32, f64, ActiveSurfaceView); 4] = [
        (
            "desktop_main_1280x720_100.png",
            1280,
            720,
            1.0,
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
    ];

    for (file_name, w, h, scale, surface) in specs {
        let mut st = base_state.clone();
        if matches!(surface, ActiveSurfaceView::RoutingMatrix) {
            st.active_panel = "ROUTING".to_string();
        }
        let shared = Rc::new(RefCell::new(st));
        let res =
            render_offscreen_snapshot_png(&out_dir.join(file_name), w, h, scale, move |cx| {
                build_desktop_shell_scene_for_width(cx, shared, surface, w);
            })?;
        results.push((file_name.to_string(), res));
    }

    Ok(results)
}
