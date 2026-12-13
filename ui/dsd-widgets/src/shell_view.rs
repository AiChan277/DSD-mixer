use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::draw_stereo_meter;
use crate::routing_matrix::RoutingMatrixView;
use crate::shell_state::{
    ActiveSurfaceView, DesktopShellState, MeterDisplayMode, MixFocus, ShellCommand,
    ShellCommandCallback,
};
use crate::snapshot::{render_offscreen_snapshot_png, SnapshotResult};
use crate::strip::{ConsoleStripView, StripInteractionEvent};
use crate::topbar::{topbar_overflow_menu_ids, topbar_total_height, DhdTopBarView};
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Paint, PaintStyle, Point, RRect, Rect};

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
            "{} Hz | {} smp | Remote: {} client(s) | {}",
            st.sample_rate_hz, st.block_size, st.remote_clients, st.link_status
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

/// Top-level keyboard shortcut & popover overlay handler wrapping the desktop shell.
struct ShellRootView {
    state: Rc<RefCell<DesktopShellState>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl ShellRootView {
    fn new<F>(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_cmd: Option<ShellCommandCallback>,
        content: F,
    ) -> Handle<'_, Self>
    where
        F: FnOnce(&mut Context),
    {
        Self { state, on_cmd }
            .build(cx, content)
            .width(Percentage(100.0))
            .height(Percentage(100.0))
            .background_color(to_vizia_color(shell::BG_BASE))
    }
}

impl View for ShellRootView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-shell-root")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::KeyDown(code, _) = win_ev {
                if *code == Code::Escape {
                    let mut st = self.state.borrow_mut();
                    if st.preset_list_open || st.overflow_menu_open {
                        st.preset_list_open = false;
                        st.overflow_menu_open = false;
                        cx.needs_redraw();
                    }
                    return;
                }
                if cx.modifiers().ctrl() {
                    let slot = match code {
                        Code::Digit1 => Some(1),
                        Code::Digit2 => Some(2),
                        Code::Digit3 => Some(3),
                        Code::Digit4 => Some(4),
                        Code::Digit5 => Some(5),
                        Code::Digit6 => Some(6),
                        Code::Digit7 => Some(7),
                        Code::Digit8 => Some(8),
                        Code::Digit9 => Some(9),
                        _ => None,
                    };
                    if let Some(slot_num) = slot {
                        if let Some(id) = self.state.borrow_mut().trigger_preset_slot(slot_num) {
                            if let Some(ref cb) = self.on_cmd {
                                cb(ShellCommand::RecallPreset(id));
                            }
                            cx.needs_redraw();
                        }
                    }
                }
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

impl View for ShellOverlayPopover {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let bounds = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
                let mut st = self.state.borrow_mut();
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
                                st.active_panel = if st.active_panel == id {
                                    String::new()
                                } else {
                                    id.clone()
                                };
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
    let strip_slot_w = 120.0_f32;
    let max_fit = (((logical_w as f32 - 160.0) / (strip_slot_w + 4.0))
        .floor()
        .max(4.0)) as usize;
    let strip_count = state.borrow().strips.len().min(max_fit);
    let top_h = topbar_total_height(mic_live);

    let root_state = state.clone();
    let root_cmd = on_cmd.clone();
    let overlay_state = state.clone();
    let overlay_cmd = on_cmd.clone();
    let root_handle = ShellRootView::new(cx, root_state, root_cmd, move |cx| {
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
                    other => {
                        st.preset_list_open = false;
                        st.overflow_menu_open = false;
                        st.active_panel = if st.active_panel == other {
                            String::new()
                        } else {
                            other.to_string()
                        };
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
                    let strip_cmd = on_cmd.clone();
                    let strip_shell_state = state.clone();
                    let handles_target = strip_handles.clone();
                    if let Some(ref hlist) = handles_target {
                        hlist.borrow_mut().clear();
                    }
                    HStack::new(cx, move |cx| {
                        HStack::new(cx, move |cx| {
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
                                        if let StripInteractionEvent::StateChanged = ev {
                                            let s = st_watch.borrow().clone();
                                            {
                                                let mut parent = shell_watch.borrow_mut();
                                                if let Some(slot) =
                                                    parent.strips.get_mut(ch.saturating_sub(1))
                                                {
                                                    *slot = s.clone();
                                                }
                                                parent.mark_active_preset_modified();
                                                parent.refresh_live_flags();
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
                                ConsoleStripView::new_with_callback(cx, st_rc, Some(strip_cb))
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
