use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::{db_to_meter_norm, MeterState};
use crate::shell_state::{
    calc_snapped_strip_bay_layout, BankTab, BroadcastMeterMode, BusStripState, DesktopShellState,
    OutputStripState, ShellCommand, ShellCommandCallback,
};
use crate::strip_assets::with_strip_assets;
use crate::strip_geom::{
    fader_db_to_taper_norm, taper_norm_to_fader_db, MAX_FADER_DB, MIN_FADER_DB,
};
use crate::{to_skia_color, to_skia_color_alpha};
use dsd_tokens::{metal, shell};
use std::cell::RefCell;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::canvas::SrcRectConstraint;
use vizia::vg::{
    Canvas, Contains, FilterMode, Font, MipmapMode, Paint, PaintStyle, PathBuilder, Point, RRect,
    Rect, SamplingOptions,
};

fn format_db_readout(db: f32) -> String {
    let val = if db.abs() < 0.05 { 0.0 } else { db };
    if db <= MIN_FADER_DB + 0.5 {
        "-inf dB".to_string()
    } else if val > 0.05 {
        format!("+{val:.1} dB")
    } else {
        format!("{val:.1} dB")
    }
}

#[derive(Clone, Copy)]
struct OutputStripZones {
    device_sel: Rect,
    oled: Rect,
    mode_badge: Rect,
    meter_box: Rect,
    mute_btn: Rect,
    mon_btn: Rect,
    fader_area: Rect,
    fader_track: Rect,
    gain_pill: Rect,
}

impl OutputStripZones {
    fn from_bounds(b: BoundingBox, scale: f32) -> Self {
        let pad = 4.0 * scale;
        let inner = Rect::from_xywh(
            b.x + pad,
            b.y + pad,
            (b.w - 2.0 * pad).max(48.0),
            (b.h - 2.0 * pad).max(160.0),
        );
        let dev_h = 20.0 * scale;
        let device_sel = Rect::from_xywh(inner.left, inner.top, inner.width(), dev_h);

        let oled_top = device_sel.bottom + 4.0 * scale;
        let oled_h = 74.0 * scale;
        let oled = Rect::from_xywh(inner.left, oled_top, inner.width(), oled_h);

        let gain_pill_h = 18.0 * scale;
        let gain_pill_w = 64.0 * scale.min(inner.width() / scale);
        let gain_pill = Rect::from_xywh(
            inner.center_x() - gain_pill_w * 0.5,
            inner.bottom - gain_pill_h,
            gain_pill_w,
            gain_pill_h,
        );

        let btn_h = 30.0 * scale;
        let btn_gap = 6.0 * scale;
        let btn_w = ((inner.width() - btn_gap) * 0.5).min(38.0 * scale);
        let btn_row_w = btn_w * 2.0 + btn_gap;
        let btn_x = inner.center_x() - btn_row_w * 0.5;
        let meter_top = oled.bottom + 5.0 * scale;
        let meter_h = (inner.height() * 0.25).clamp(92.0 * scale, 128.0 * scale);
        let meter_box = Rect::from_xywh(inner.left, meter_top, inner.width(), meter_h);
        let mode_badge = Rect::from_xywh(
            meter_box.left + 3.0 * scale,
            meter_box.top + 3.0 * scale,
            30.0 * scale,
            13.0 * scale,
        );

        let btn_top = meter_box.bottom + 5.0 * scale;
        let mute_btn = Rect::from_xywh(btn_x, btn_top, btn_w, btn_h);
        let mon_btn = Rect::from_xywh(btn_x + btn_w + btn_gap, btn_top, btn_w, btn_h);

        let fader_top = btn_top + btn_h + 5.0 * scale;
        let fader_bot = (gain_pill.top - 5.0 * scale).max(fader_top + 48.0 * scale);
        let fader_area = Rect::from_xywh(
            inner.left,
            fader_top,
            inner.width(),
            (fader_bot - fader_top).max(48.0 * scale),
        );
        let track_inset = 10.0 * scale;
        let fader_track = Rect::from_xywh(
            fader_area.center_x() - 2.0 * scale,
            fader_area.top + track_inset,
            4.0 * scale,
            (fader_area.height() - 2.0 * track_inset).max(24.0 * scale),
        );

        Self {
            device_sel,
            oled,
            mode_badge,
            meter_box,
            mute_btn,
            mon_btn,
            fader_area,
            fader_track,
            gain_pill,
        }
    }
}

fn draw_text_centered(
    canvas: &Canvas,
    text: &str,
    rect: Rect,
    font: &Font,
    paint: &Paint,
    scale: f32,
) {
    let (_, b) = font.measure_str(text, Some(paint));
    let x = rect.center_x() - b.width() * 0.5;
    let y = rect.center_y() + 3.5 * scale;
    canvas.draw_str(text, Point::new(x, y), font, paint);
}

fn draw_output_meter_with_scale_and_gr(
    canvas: &Canvas,
    rect: Rect,
    mode_badge: Rect,
    scale: f32,
    meter: MeterState,
    limiter_gr_db: f32,
    mode: BroadcastMeterMode,
) {
    let tf = embedded_typefaces();
    let font_tiny = make_font(&tf.mono_bold, 7.2 * scale);
    let font_scale = make_font(&tf.mono_medium, 6.6 * scale);
    let radius = 3.0 * scale;

    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_rrect(RRect::new_rect_xy(rect, radius, radius), &fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(shell::LINE));
    canvas.draw_rrect(RRect::new_rect_xy(rect, radius, radius), &stroke);

    // Header row inside dark housing: Meter Mode pill + high-contrast L/R + GR (fixes Audit O3 & O4)
    fill.set_color(to_skia_color(shell::SURFACE_KEY));
    canvas.draw_rrect(
        RRect::new_rect_xy(mode_badge, 2.0 * scale, 2.0 * scale),
        &fill,
    );

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
    draw_text_centered(canvas, mode.short_tag(), mode_badge, &font_tiny, &tp, scale);

    let scale_w = 24.0 * scale;
    let gr_w = 14.0 * scale;
    let bars_left = rect.left + scale_w + 4.0 * scale;
    let bars_right = (rect.right - gr_w - 6.0 * scale).max(bars_left + 18.0 * scale);
    let bars_total_w = (bars_right - bars_left).max(16.0 * scale);
    let ch_gap = 3.0 * scale;
    let ch_w = ((bars_total_w - ch_gap) * 0.5).max(5.0 * scale);

    let bars_top = rect.top + 22.0 * scale;
    let bars_bot = rect.bottom - 14.0 * scale;
    let bars_h = (bars_bot - bars_top).max(20.0 * scale);

    let l_rect = Rect::from_xywh(bars_left, bars_top, ch_w, bars_h);
    let r_rect = Rect::from_xywh(bars_left + ch_w + ch_gap, bars_top, ch_w, bars_h);
    let gr_rect = Rect::from_xywh(
        bars_right + 4.0 * scale,
        bars_top,
        gr_w - 2.0 * scale,
        bars_h,
    );

    // High-contrast L / R / GR headers above the bars
    tp.set_color(to_skia_color(metal::TEXT_ON_OLED));
    draw_text_centered(
        canvas,
        "L",
        Rect::from_xywh(
            l_rect.left,
            rect.top + 3.0 * scale,
            l_rect.width(),
            13.0 * scale,
        ),
        &font_tiny,
        &tp,
        scale,
    );
    draw_text_centered(
        canvas,
        "R",
        Rect::from_xywh(
            r_rect.left,
            rect.top + 3.0 * scale,
            r_rect.width(),
            13.0 * scale,
        ),
        &font_tiny,
        &tp,
        scale,
    );
    tp.set_color(to_skia_color(shell::STATE_WARN));
    draw_text_centered(
        canvas,
        "GR",
        Rect::from_xywh(
            gr_rect.left - 2.0 * scale,
            rect.top + 3.0 * scale,
            gr_rect.width() + 4.0 * scale,
            13.0 * scale,
        ),
        &font_tiny,
        &tp,
        scale,
    );

    // Mode-specific scale ticks along the left gutter (IEC 60268 / BBC 1..7 / VU / K-12/14/20)
    let ticks_default: [(f32, &str); 6] = [
        (0.0, "0"),
        (-6.0, "-6"),
        (-12.0, "-12"),
        (-20.0, "-20"),
        (-40.0, "-40"),
        (-60.0, "-60"),
    ];
    let ticks_ppm_ebu: [(f32, &str); 6] = [
        (-9.0, "+9"),
        (-12.0, "+6"),
        (-18.0, "0"),
        (-24.0, "-6"),
        (-30.0, "-12"),
        (-42.0, "-24"),
    ];
    let ticks_ppm_nordic: [(f32, &str); 6] = [
        (-9.0, "+6"),
        (-15.0, "0"),
        (-21.0, "-6"),
        (-27.0, "-12"),
        (-39.0, "-24"),
        (-57.0, "-42"),
    ];
    let ticks_ppm_bbc: [(f32, &str); 6] = [
        (-6.0, "7"),
        (-10.0, "6"),
        (-14.0, "5"),
        (-18.0, "4"),
        (-22.0, "3"),
        (-26.0, "2"),
    ];
    let ticks_vu: [(f32, &str); 6] = [
        (-15.0, "+3"),
        (-18.0, "0"),
        (-21.0, "-3"),
        (-25.0, "-7"),
        (-28.0, "-10"),
        (-38.0, "-20"),
    ];
    let ticks_k12: [(f32, &str); 6] = [
        (-4.0, "+8"),
        (-8.0, "+4"),
        (-12.0, "0"),
        (-18.0, "-6"),
        (-32.0, "-20"),
        (-52.0, "-40"),
    ];
    let ticks_k14: [(f32, &str); 6] = [
        (-6.0, "+8"),
        (-10.0, "+4"),
        (-14.0, "0"),
        (-20.0, "-6"),
        (-34.0, "-20"),
        (-54.0, "-40"),
    ];
    let ticks_k20: [(f32, &str); 6] = [
        (-8.0, "+12"),
        (-14.0, "+6"),
        (-20.0, "0"),
        (-26.0, "-6"),
        (-40.0, "-20"),
        (-56.0, "-36"),
    ];
    let db_ticks: &[(f32, &str); 6] = match mode {
        BroadcastMeterMode::PpmEbu => &ticks_ppm_ebu,
        BroadcastMeterMode::PpmNordic => &ticks_ppm_nordic,
        BroadcastMeterMode::PpmBbc => &ticks_ppm_bbc,
        BroadcastMeterMode::Vu => &ticks_vu,
        BroadcastMeterMode::KMeter12 => &ticks_k12,
        BroadcastMeterMode::KMeter14 => &ticks_k14,
        BroadcastMeterMode::KMeter20 => &ticks_k20,
        BroadcastMeterMode::SamplePeak | BroadcastMeterMode::TruePeak => &ticks_default,
    };
    tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
    let mut tick_stroke = Paint::default();
    tick_stroke.set_anti_alias(false);
    tick_stroke.set_color(to_skia_color(shell::LINE));
    tick_stroke.set_stroke_width(1.0 * scale);
    for &(db, lbl) in db_ticks {
        let norm = db_to_meter_norm(db);
        let y = bars_bot - norm * bars_h;
        canvas.draw_line(
            Point::new(bars_left - 3.0 * scale, y),
            Point::new(bars_left, y),
            &tick_stroke,
        );
        let (_, mb) = font_scale.measure_str(lbl, Some(&tp));
        canvas.draw_str(
            lbl,
            Point::new(bars_left - 4.5 * scale - mb.width(), y + 2.5 * scale),
            &font_scale,
            &tp,
        );
    }

    // Meter bar backgrounds + colored zones
    fill.set_color(to_skia_color(shell::BG_RAISED));
    canvas.draw_rect(l_rect, &fill);
    canvas.draw_rect(r_rect, &fill);
    canvas.draw_rect(gr_rect, &fill);

    let mut draw_bar = |bar: Rect, body_level: f32, overlay_level: Option<f32>, hold: f32| {
        let lv = body_level.clamp(0.0, 1.0);
        let yellow_t = 0.70_f32;
        let red_t = 0.90_f32;
        if lv > 0.002 {
            let g_top = lv.min(yellow_t);
            if g_top > 0.0 {
                let h = g_top * bar.height();
                fill.set_color(to_skia_color(metal::METER_GREEN));
                canvas.draw_rect(
                    Rect::from_xywh(bar.left, bar.bottom - h, bar.width(), h),
                    &fill,
                );
            }
            if lv > yellow_t {
                let y_lo = yellow_t * bar.height();
                let y_hi = lv.min(red_t) * bar.height();
                fill.set_color(to_skia_color(metal::METER_YELLOW));
                canvas.draw_rect(
                    Rect::from_xywh(bar.left, bar.bottom - y_hi, bar.width(), y_hi - y_lo),
                    &fill,
                );
            }
            if lv > red_t {
                let r_lo = red_t * bar.height();
                let r_hi = lv * bar.height();
                fill.set_color(to_skia_color(metal::METER_RED));
                canvas.draw_rect(
                    Rect::from_xywh(bar.left, bar.bottom - r_hi, bar.width(), r_hi - r_lo),
                    &fill,
                );
            }
        }
        if let Some(ov) = overlay_level {
            let ov_c = ov.clamp(0.0, 1.0);
            if ov_c > 0.01 {
                let oy = bar.bottom - ov_c * bar.height();
                fill.set_color(to_skia_color(shell::STATE_INFO));
                canvas.draw_rect(
                    Rect::from_xywh(bar.left, oy - 1.5 * scale, bar.width(), 1.5 * scale),
                    &fill,
                );
            }
        }
        let h_clamped = hold.clamp(0.0, 1.0);
        if h_clamped > 0.01 {
            let hy = bar.bottom - h_clamped * bar.height();
            fill.set_color(to_skia_color(if h_clamped > red_t {
                metal::METER_RED
            } else if h_clamped > yellow_t {
                metal::METER_YELLOW
            } else {
                metal::TEXT_ON_OLED
            }));
            canvas.draw_rect(
                Rect::from_xywh(bar.left, hy - 1.5 * scale, bar.width(), 1.5 * scale),
                &fill,
            );
        }
    };

    if mode.is_k_meter() {
        draw_bar(l_rect, meter.rms_l, Some(meter.peak_l), meter.hold_l);
        draw_bar(r_rect, meter.rms_r, Some(meter.peak_r), meter.hold_r);
    } else {
        draw_bar(l_rect, meter.peak_l, None, meter.hold_l);
        draw_bar(r_rect, meter.peak_r, None, meter.hold_r);
    }

    // Horizontal segments over L and R
    let seg_count = 20_usize;
    let step = bars_h / (seg_count as f32);
    let mut slits = PathBuilder::new();
    for s in 1..seg_count {
        let sy = bars_top + (s as f32) * step;
        slits.add_rect(
            Rect::from_xywh(l_rect.left, sy, bars_total_w, (1.0 * scale).max(1.0)),
            None,
            None,
        );
    }
    fill.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_path(&slits.detach(), &fill);

    // Downward Limiter Gain Reduction (GR) meter bar right next to L/R
    let gr_mag = limiter_gr_db.abs().clamp(0.0, 18.0);
    if gr_mag > 0.02 {
        let frac = (gr_mag / 18.0).clamp(0.0, 1.0);
        let gr_h = (frac * gr_rect.height()).max(2.0 * scale);
        fill.set_color(to_skia_color(if gr_mag >= 6.0 {
            shell::STATE_ALARM
        } else {
            shell::STATE_WARN
        }));
        canvas.draw_rect(
            Rect::from_xywh(gr_rect.left, gr_rect.top, gr_rect.width(), gr_h),
            &fill,
        );
    }

    // Bottom GR readout inside meter housing
    let gr_txt = if gr_mag > 0.05 {
        format!("GR -{gr_mag:.1} dB")
    } else {
        format!("{} | GR 0.0", mode.short_tag())
    };
    tp.set_color(to_skia_color(if gr_mag > 0.05 {
        shell::STATE_WARN
    } else {
        shell::TEXT_SECONDARY
    }));
    draw_text_centered(
        canvas,
        &gr_txt,
        Rect::from_xywh(
            rect.left + 2.0 * scale,
            bars_bot + 1.0 * scale,
            rect.width() - 4.0 * scale,
            12.0 * scale,
        ),
        &font_scale,
        &tp,
        scale,
    );
}

fn draw_output_fader(canvas: &Canvas, zones: OutputStripZones, fader_db: f32, scale: f32) {
    let tf = embedded_typefaces();
    let font_scale = make_font(&tf.mono_medium, 6.6 * scale);
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_rrect(
        RRect::new_rect_xy(zones.fader_track, 2.0 * scale, 2.0 * scale),
        &fill,
    );

    let mut tick_p = Paint::default();
    tick_p.set_anti_alias(false);
    tick_p.set_color(to_skia_color(metal::TEXT_SECONDARY));
    tick_p.set_stroke_width(1.0 * scale);
    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(metal::TEXT_PRIMARY));

    for &(db, lbl) in &[
        (12.0_f32, "+12"),
        (0.0, "0"),
        (-10.0, "-10"),
        (-20.0, "-20"),
        (-40.0, "-40"),
        (-60.0, "-60"),
    ] {
        let norm = fader_db_to_taper_norm(db);
        let y = zones.fader_track.bottom - norm * zones.fader_track.height();
        canvas.draw_line(
            Point::new(zones.fader_track.left - 8.0 * scale, y),
            Point::new(zones.fader_track.left - 2.0 * scale, y),
            &tick_p,
        );
        canvas.draw_line(
            Point::new(zones.fader_track.right + 2.0 * scale, y),
            Point::new(zones.fader_track.right + 8.0 * scale, y),
            &tick_p,
        );
        let (_, mb) = font_scale.measure_str(lbl, Some(&tp));
        canvas.draw_str(
            lbl,
            Point::new(
                zones.fader_track.right + 10.0 * scale,
                y + mb.height() * 0.35,
            ),
            &font_scale,
            &tp,
        );
    }

    let norm = fader_db_to_taper_norm(fader_db);
    let cap_h = 26.0 * scale;
    let cap_w = 24.0 * scale;
    let cy = zones.fader_track.bottom - norm * zones.fader_track.height();
    let dst = Rect::from_xywh(
        zones.fader_track.center_x() - cap_w * 0.5,
        cy - cap_h * 0.5,
        cap_w,
        cap_h,
    );
    let sampling = SamplingOptions::new(FilterMode::Linear, MipmapMode::None);
    with_strip_assets(|assets| {
        let img = &assets.fader;
        let src = Rect::from_xywh(0.0, 0.0, img.width() as f32, img.height() as f32);
        let p = Paint::default();
        canvas.draw_image_rect_with_sampling_options(
            img,
            Some((&src, SrcRectConstraint::Fast)),
            dst,
            sampling,
            &p,
        );
    });
}

/// Pure-Rust console-metal output strip widget (SPEC_UI_REWORK 4.3, Audit O1..O6, H12).
pub struct OutputBayStripView {
    state: Rc<RefCell<DesktopShellState>>,
    output_idx: usize,
    paged: bool,
    on_cmd: Option<ShellCommandCallback>,
    dragging_fader: bool,
}

impl OutputBayStripView {
    pub fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        output_idx: usize,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self::new_paged(cx, state, output_idx, false, on_cmd)
    }

    pub fn new_paged(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        output_idx: usize,
        paged: bool,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            output_idx,
            paged,
            on_cmd,
            dragging_fader: false,
        }
        .build(cx, |_| {})
    }

    fn effective_idx(&self, st: &DesktopShellState) -> usize {
        if !self.paged || st.outputs.is_empty() {
            self.output_idx
        } else {
            (st.output_scroll_offset + self.output_idx).min(st.outputs.len() - 1)
        }
    }
}

impl View for OutputBayStripView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-output-strip")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            let bounds = cx.bounds();
            let scale = cx.scale_factor().max(1.0);
            let zones = OutputStripZones::from_bounds(bounds, scale);
            let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);

            match win_ev {
                WindowEvent::MouseMove(_, _) => {
                    if self.dragging_fader {
                        let norm = ((zones.fader_track.bottom - pt.y)
                            / zones.fader_track.height().max(1.0))
                        .clamp(0.0, 1.0);
                        let db = taper_norm_to_fader_db(norm).clamp(MIN_FADER_DB, MAX_FADER_DB);
                        let out_num = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            if let Some(o) = st.outputs.get_mut(eff) {
                                o.fader_db = db;
                                o.output_number
                            } else {
                                return;
                            }
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetParamFloat {
                                id: format!("out.{out_num}.fader"),
                                value: db,
                            });
                        }
                        cx.needs_redraw();
                    } else {
                        let over_tip = zones.device_sel.contains(pt) || zones.oled.contains(pt);
                        let mut st = self.state.borrow_mut();
                        let eff = self.effective_idx(&st);
                        let next_tip = if over_tip {
                            Some(eff)
                        } else if st.hovered_output_tooltip == Some(eff) {
                            None
                        } else {
                            st.hovered_output_tooltip
                        };
                        if next_tip != st.hovered_output_tooltip {
                            st.hovered_output_tooltip = next_tip;
                            cx.needs_redraw();
                        }
                    }
                }
                WindowEvent::MouseDoubleClick(MouseButton::Left) => {
                    if zones.fader_area.contains(pt) {
                        let out_num = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            if let Some(o) = st.outputs.get_mut(eff) {
                                o.fader_db = 0.0;
                                o.output_number
                            } else {
                                return;
                            }
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetParamFloat {
                                id: format!("out.{out_num}.fader"),
                                value: 0.0,
                            });
                        }
                        cx.needs_redraw();
                    }
                }
                WindowEvent::MouseDown(MouseButton::Left) => {
                    if zones.mode_badge.contains(pt) {
                        let (out_num, next_mode) = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            let Some(o) = st.outputs.get_mut(eff) else {
                                return;
                            };
                            let next = o.meter_mode.next();
                            o.meter_mode = next;
                            o.meter_mode_overridden = true;
                            (o.output_number, next)
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetBroadcastMeterMode {
                                target: Some(format!("out.{out_num}")),
                                mode: next_mode,
                            });
                        }
                        cx.needs_redraw();
                        return;
                    }
                    if zones.mute_btn.contains(pt) {
                        let (out_num, muted) = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            let Some(o) = st.outputs.get_mut(eff) else {
                                return;
                            };
                            o.muted = !o.muted;
                            let res = (o.output_number, o.muted);
                            if let Some(dest) = st.routing.dests.get_mut(eff) {
                                dest.muted = res.1;
                            }
                            st.refresh_live_flags();
                            res
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetParamBool {
                                id: format!("out.{out_num}.mute"),
                                value: muted,
                            });
                        }
                        cx.needs_redraw();
                    } else if zones.mon_btn.contains(pt) {
                        let (out_num, mon) = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            let Some(o) = st.outputs.get_mut(eff) else {
                                return;
                            };
                            o.monitor = !o.monitor;
                            o.role_label =
                                OutputStripState::canonical_role_label(&o.name, o.monitor, eff);
                            let res = (o.output_number, o.monitor);
                            if let Some(dest) = st.routing.dests.get_mut(eff) {
                                dest.monitor = res.1;
                            }
                            st.refresh_live_flags();
                            res
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetParamBool {
                                id: format!("out.{out_num}.monitor"),
                                value: mon,
                            });
                        }
                        cx.needs_redraw();
                    } else if zones.device_sel.contains(pt) {
                        let entries = self.state.borrow().deduplicated_output_menu();
                        if !entries.is_empty() {
                            let (eff, next_dev) = {
                                let mut st = self.state.borrow_mut();
                                let eff = self.effective_idx(&st);
                                let Some(o) = st.outputs.get_mut(eff) else {
                                    return;
                                };
                                let cur_idx = entries
                                    .iter()
                                    .position(|e| {
                                        e.display_name.eq_ignore_ascii_case(&o.device_name)
                                    })
                                    .unwrap_or(0);
                                let next = &entries[(cur_idx + 1) % entries.len()];
                                o.device_name = next.display_name.clone();
                                o.is_primary_direct = next.is_primary;
                                (eff, next.display_name.clone())
                            };
                            if let Some(ref cb) = self.on_cmd {
                                cb(ShellCommand::SetOutputDevice {
                                    output_idx: eff,
                                    device: next_dev,
                                });
                            }
                            cx.needs_redraw();
                        }
                    } else if zones.fader_area.contains(pt) {
                        self.dragging_fader = true;
                        let norm = ((zones.fader_track.bottom - pt.y)
                            / zones.fader_track.height().max(1.0))
                        .clamp(0.0, 1.0);
                        let db = taper_norm_to_fader_db(norm).clamp(MIN_FADER_DB, MAX_FADER_DB);
                        let out_num = {
                            let mut st = self.state.borrow_mut();
                            let eff = self.effective_idx(&st);
                            if let Some(o) = st.outputs.get_mut(eff) {
                                o.fader_db = db;
                                o.output_number
                            } else {
                                return;
                            }
                        };
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetParamFloat {
                                id: format!("out.{out_num}.fader"),
                                value: db,
                            });
                        }
                        cx.needs_redraw();
                    }
                }
                WindowEvent::MouseUp(MouseButton::Left) => {
                    self.dragging_fader = false;
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        let eff = self.effective_idx(&st);
        let Some(out) = st.outputs.get(eff) else {
            return;
        };
        let zones = OutputStripZones::from_bounds(b, scale);
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 9.5 * scale);
        let font_xs = make_font(&tf.inter_regular, 8.2 * scale);
        let font_mono = make_font(&tf.mono_bold, 9.5 * scale);
        let font_mono_sm = make_font(&tf.mono_medium, 8.2 * scale);

        let chassis_r = 4.0 * scale;
        let full_r = Rect::from_xywh(b.x, b.y, b.w, b.h);
        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(metal::CONSOLE_STRIP_BG));
        canvas.draw_rrect(RRect::new_rect_xy(full_r, chassis_r, chassis_r), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.2 * scale);
        stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
        canvas.draw_rrect(RRect::new_rect_xy(full_r, chassis_r, chassis_r), &stroke);

        // 1. Device selector header
        fill.set_color(to_skia_color(shell::BG_RAISED));
        canvas.draw_rrect(
            RRect::new_rect_xy(zones.device_sel, 3.0 * scale, 3.0 * scale),
            &fill,
        );
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(
            RRect::new_rect_xy(zones.device_sel, 3.0 * scale, 3.0 * scale),
            &stroke,
        );

        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        let dev_txt = format!("{} v", out.concise_device_label());
        draw_text_centered(canvas, &dev_txt, zones.device_sel, &font_xs, &tp, scale);

        // 2. OLED Display panel
        fill.set_color(to_skia_color(metal::OLED_BLACK));
        canvas.draw_rrect(
            RRect::new_rect_xy(zones.oled, 3.5 * scale, 3.5 * scale),
            &fill,
        );
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(
            RRect::new_rect_xy(zones.oled, 3.5 * scale, 3.5 * scale),
            &stroke,
        );

        // Amber activity indicator dot + OUT badge + dB readout
        let dot_x = zones.oled.left + 8.0 * scale;
        let dot_y = zones.oled.top + 10.0 * scale;
        fill.set_color(to_skia_color_alpha(metal::ACCENT_AMBER, 0.25));
        canvas.draw_circle(Point::new(dot_x, dot_y), 4.5 * scale, &fill);
        fill.set_color(to_skia_color(if out.muted {
            shell::TEXT_DISABLED
        } else {
            metal::ACCENT_AMBER
        }));
        canvas.draw_circle(Point::new(dot_x, dot_y), 2.5 * scale, &fill);

        tp.set_color(to_skia_color(metal::TEXT_ON_OLED));
        canvas.draw_str(
            format!("OUT {}", out.output_number),
            Point::new(
                zones.oled.left + 14.0 * scale,
                zones.oled.top + 13.5 * scale,
            ),
            &font_sm,
            &tp,
        );
        let db_txt = format_db_readout(out.fader_db);
        let (_, dbb) = font_mono_sm.measure_str(&db_txt, Some(&tp));
        tp.set_color(to_skia_color(if out.muted {
            shell::TEXT_DISABLED
        } else {
            shell::ACCENT
        }));
        canvas.draw_str(
            &db_txt,
            Point::new(
                zones.oled.right - 5.0 * scale - dbb.width(),
                zones.oled.top + 13.5 * scale,
            ),
            &font_mono_sm,
            &tp,
        );

        // Name pill inside OLED
        let name_pill = Rect::from_xywh(
            zones.oled.left + 5.0 * scale,
            zones.oled.top + 19.0 * scale,
            zones.oled.width() - 10.0 * scale,
            16.0 * scale,
        );
        fill.set_color(to_skia_color(shell::BG_RAISED));
        canvas.draw_rrect(
            RRect::new_rect_xy(name_pill, 2.5 * scale, 2.5 * scale),
            &fill,
        );
        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        draw_text_centered(canvas, &out.name, name_pill, &font_sm, &tp, scale);

        // Functional Role Label (NEVER "MASTER BUS" on plain outputs!)
        tp.set_color(to_skia_color(if out.monitor {
            shell::STATE_INFO
        } else {
            shell::STATE_OK
        }));
        draw_text_centered(
            canvas,
            &out.role_label,
            Rect::from_xywh(
                zones.oled.left + 3.0 * scale,
                zones.oled.top + 38.0 * scale,
                zones.oled.width() - 6.0 * scale,
                14.0 * scale,
            ),
            &font_xs,
            &tp,
            scale,
        );

        // Peak dBFS readout
        let peak_txt = if out.peak_dbfs <= -59.5 {
            "OUT: -inf dBFS".to_string()
        } else {
            format!("OUT: {:.1} dBFS", out.peak_dbfs)
        };
        tp.set_color(to_skia_color(if out.peak_dbfs >= -0.5 {
            metal::METER_RED
        } else if out.peak_dbfs >= -6.0 {
            metal::METER_YELLOW
        } else {
            metal::METER_GREEN
        }));
        draw_text_centered(
            canvas,
            &peak_txt,
            Rect::from_xywh(
                zones.oled.left + 3.0 * scale,
                zones.oled.top + 54.0 * scale,
                zones.oled.width() - 6.0 * scale,
                14.0 * scale,
            ),
            &font_mono_sm,
            &tp,
            scale,
        );

        // 3. Stereo Meter + dB Scale + Limiter GR bar
        draw_output_meter_with_scale_and_gr(
            canvas,
            zones.meter_box,
            zones.mode_badge,
            scale,
            out.meter,
            out.limiter_gr_db,
            out.meter_mode,
        );

        // 4. MUTE + MON utility buttons (MON uses blue STATE_INFO, never amber ON, per Audit O6)
        let mut draw_btn = |rect: Rect, label: &str, active: bool, active_col| {
            fill.set_color(to_skia_color(if active {
                active_col
            } else {
                metal::BUTTON_OFF_BG
            }));
            canvas.draw_rrect(RRect::new_rect_xy(rect, 3.0 * scale, 3.0 * scale), &fill);
            stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
            canvas.draw_rrect(RRect::new_rect_xy(rect, 3.0 * scale, 3.0 * scale), &stroke);
            tp.set_color(to_skia_color(if active {
                metal::TEXT_ON_OLED
            } else {
                metal::TEXT_PRIMARY
            }));
            draw_text_centered(canvas, label, rect, &font_xs, &tp, scale);
        };
        draw_btn(zones.mute_btn, "MUTE", out.muted, metal::ACCENT_RED);
        draw_btn(zones.mon_btn, "MON", out.monitor, shell::STATE_INFO);

        // 5. Output Fader + Bottom OLED Gain Pill
        draw_output_fader(canvas, zones, out.fader_db, scale);

        fill.set_color(to_skia_color(metal::OLED_BLACK));
        canvas.draw_rrect(
            RRect::new_rect_xy(zones.gain_pill, 3.0 * scale, 3.0 * scale),
            &fill,
        );
        tp.set_color(to_skia_color(metal::TEXT_ON_OLED));
        draw_text_centered(canvas, &db_txt, zones.gain_pill, &font_mono, &tp, scale);
    }
}

/// Interactive container for non-channel bank views (`Groups`, `VCAs`, `Aux`, `Matrix`, `Outputs`, `Master/Mon`).
pub struct BusBankView {
    state: Rc<RefCell<DesktopShellState>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl BusBankView {
    pub fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self { state, on_cmd }.build(cx, |_| {})
    }
}

impl View for BusBankView {
    fn element(&self) -> Option<&'static str> {
        Some("dsd-bus-bank-view")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let b = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
                let mut st = self.state.borrow_mut();
                let strip_w = 118.0 * scale;
                let gap = 4.0 * scale;
                let bank = st.selected_bank;

                let mut items: Vec<BusStripState> = st.active_bus_bank_strips().to_vec();
                if bank == BankTab::MasterMon {
                    items = vec![
                        BusStripState {
                            bus_id: "master.1".to_string(),
                            badge: "PGM 1".to_string(),
                            name: "Program Master".to_string(),
                            role: "MASTER MIX".to_string(),
                            fader_db: st.master_fader_db,
                            muted: false,
                            solo: false,
                            on: true,
                            limiter_gr_db: 0.4,
                            meter: st.master_meter,
                        },
                        BusStripState {
                            bus_id: "mon.1".to_string(),
                            badge: "MON 1".to_string(),
                            name: "Monitor Section".to_string(),
                            role: st.monitor_label.clone(),
                            fader_db: st.monitor_fader_db,
                            muted: st.monitor_dim,
                            solo: st.monitor_mono,
                            on: true,
                            limiter_gr_db: 0.0,
                            meter: st.monitor_meter,
                        },
                    ];
                }
                if items.is_empty() {
                    return;
                }
                let lay = calc_snapped_strip_bay_layout(
                    b.w,
                    strip_w,
                    gap,
                    items.len(),
                    st.bus_scroll_offset,
                );
                for slot in 0..lay.visible_count {
                    let idx = lay.first_visible + slot;
                    let sx = b.x + (slot as f32) * (strip_w + gap);
                    let mute_r = Rect::from_xywh(
                        sx + 10.0 * scale,
                        b.y + b.h - 68.0 * scale,
                        strip_w - 20.0 * scale,
                        24.0 * scale,
                    );
                    if mute_r.contains(pt) {
                        match bank {
                            BankTab::Groups => {
                                if let Some(x) = st.groups.get_mut(idx) {
                                    x.muted = !x.muted;
                                }
                            }
                            BankTab::Vcas => {
                                if let Some(x) = st.vcas.get_mut(idx) {
                                    x.muted = !x.muted;
                                }
                            }
                            BankTab::Aux => {
                                if let Some(x) = st.auxes.get_mut(idx) {
                                    x.muted = !x.muted;
                                }
                            }
                            BankTab::Matrix => {
                                if let Some(x) = st.matrices.get_mut(idx) {
                                    x.muted = !x.muted;
                                }
                            }
                            BankTab::MasterMon if idx == 1 => {
                                st.monitor_dim = !st.monitor_dim;
                            }
                            _ => {}
                        }
                        if let (Some(item), Some(ref cb)) = (items.get(idx), &self.on_cmd) {
                            cb(ShellCommand::SetParamBool {
                                id: format!("{}.mute", item.bus_id),
                                value: !item.muted,
                            });
                        }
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
        let font_sm = make_font(&tf.inter_semibold, 10.0 * scale);
        let font_xs = make_font(&tf.inter_regular, 8.6 * scale);
        let font_mono = make_font(&tf.mono_bold, 10.0 * scale);

        let bank = st.selected_bank;
        let items: Vec<BusStripState> = if bank == BankTab::MasterMon {
            vec![
                BusStripState {
                    bus_id: "master.1".to_string(),
                    badge: "PGM 1".to_string(),
                    name: "Program Master".to_string(),
                    role: format!("{:.1} LUFS", st.master_lufs_m),
                    fader_db: st.master_fader_db,
                    muted: false,
                    solo: false,
                    on: true,
                    limiter_gr_db: 0.4,
                    meter: st.master_meter,
                },
                BusStripState {
                    bus_id: "mon.1".to_string(),
                    badge: "MON 1".to_string(),
                    name: "Monitor Section".to_string(),
                    role: st.monitor_label.clone(),
                    fader_db: st.monitor_fader_db,
                    muted: st.monitor_dim,
                    solo: st.monitor_mono,
                    on: true,
                    limiter_gr_db: 0.0,
                    meter: st.monitor_meter,
                },
            ]
        } else {
            st.active_bus_bank_strips().to_vec()
        };

        if items.is_empty() {
            return;
        }

        let strip_w = 118.0 * scale;
        let gap = 4.0 * scale;
        let lay =
            calc_snapped_strip_bay_layout(b.w, strip_w, gap, items.len(), st.bus_scroll_offset);

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.2 * scale);
        let mut tp = Paint::default();
        tp.set_anti_alias(true);

        for slot in 0..lay.visible_count {
            let Some(item) = items.get(lay.first_visible + slot) else {
                break;
            };
            let sx = b.x + (slot as f32) * (strip_w + gap);
            let card = Rect::from_xywh(sx, b.y, strip_w, b.h);
            fill.set_color(to_skia_color(metal::CONSOLE_STRIP_BG));
            canvas.draw_rrect(RRect::new_rect_xy(card, 4.0 * scale, 4.0 * scale), &fill);
            stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
            canvas.draw_rrect(RRect::new_rect_xy(card, 4.0 * scale, 4.0 * scale), &stroke);

            let oled = Rect::from_xywh(
                sx + 5.0 * scale,
                b.y + 8.0 * scale,
                strip_w - 10.0 * scale,
                70.0 * scale,
            );
            fill.set_color(to_skia_color(metal::OLED_BLACK));
            canvas.draw_rrect(RRect::new_rect_xy(oled, 3.0 * scale, 3.0 * scale), &fill);

            tp.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_str(
                &item.badge,
                Point::new(oled.left + 6.0 * scale, oled.top + 15.0 * scale),
                &font_mono,
                &tp,
            );
            tp.set_color(to_skia_color(metal::TEXT_ON_OLED));
            canvas.draw_str(
                &item.name,
                Point::new(oled.left + 6.0 * scale, oled.top + 34.0 * scale),
                &font_sm,
                &tp,
            );
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                &item.role,
                Point::new(oled.left + 6.0 * scale, oled.top + 52.0 * scale),
                &font_xs,
                &tp,
            );

            let meter_r = Rect::from_xywh(
                sx + 10.0 * scale,
                oled.bottom + 10.0 * scale,
                strip_w - 20.0 * scale,
                (b.h - 190.0 * scale).clamp(90.0 * scale, 180.0 * scale),
            );
            let mode_r = Rect::from_xywh(
                meter_r.left + 3.0 * scale,
                meter_r.top + 3.0 * scale,
                28.0 * scale,
                13.0 * scale,
            );
            draw_output_meter_with_scale_and_gr(
                canvas,
                meter_r,
                mode_r,
                scale,
                item.meter,
                item.limiter_gr_db,
                st.broadcast_meter_mode,
            );

            let mute_lbl = if bank == BankTab::MasterMon && slot == 1 {
                if item.muted {
                    "DIM ON"
                } else {
                    "DIM -20"
                }
            } else if item.muted {
                "MUTED"
            } else {
                "MUTE"
            };
            let mute_r = Rect::from_xywh(
                sx + 10.0 * scale,
                b.y + b.h - 68.0 * scale,
                strip_w - 20.0 * scale,
                24.0 * scale,
            );
            fill.set_color(to_skia_color(if item.muted {
                metal::ACCENT_RED
            } else {
                metal::BUTTON_OFF_BG
            }));
            canvas.draw_rrect(RRect::new_rect_xy(mute_r, 3.0 * scale, 3.0 * scale), &fill);
            tp.set_color(to_skia_color(if item.muted {
                metal::TEXT_ON_OLED
            } else {
                metal::TEXT_PRIMARY
            }));
            draw_text_centered(canvas, mute_lbl, mute_r, &font_xs, &tp, scale);

            let pill_r = Rect::from_xywh(
                sx + 12.0 * scale,
                b.y + b.h - 32.0 * scale,
                strip_w - 24.0 * scale,
                22.0 * scale,
            );
            fill.set_color(to_skia_color(metal::OLED_BLACK));
            canvas.draw_rrect(RRect::new_rect_xy(pill_r, 3.0 * scale, 3.0 * scale), &fill);
            tp.set_color(to_skia_color(metal::TEXT_ON_OLED));
            draw_text_centered(
                canvas,
                &format_db_readout(item.fader_db),
                pill_r,
                &font_mono,
                &tp,
                scale,
            );
        }
    }
}
