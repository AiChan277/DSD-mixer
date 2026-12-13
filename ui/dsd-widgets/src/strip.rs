use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::{draw_stereo_meter, MeterState};
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::{metal, shell};
use std::cell::RefCell;
use std::f32::consts::PI;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Paint, PaintStyle, PathBuilder, Point, RRect, Rect};

#[derive(Clone, Debug)]
pub struct StripWidgetState {
    pub channel_number: usize,
    pub name: String,
    pub source_label: String,
    pub fader_db: f32,
    pub pan: f32,
    pub muted: bool,
    pub solo: bool,
    pub meter: MeterState,
}

impl Default for StripWidgetState {
    fn default() -> Self {
        Self {
            channel_number: 1,
            name: "VOCAL".to_string(),
            source_label: "ASIO 1-2".to_string(),
            fader_db: -3.2,
            pan: 0.0,
            muted: false,
            solo: false,
            meter: MeterState::from_db(-9.4, -10.8),
        }
    }
}

pub fn fader_db_to_norm(db: f32) -> f32 {
    ((db.clamp(-60.0, 10.0) + 60.0) / 70.0).clamp(0.0, 1.0)
}

pub fn norm_to_fader_db(norm: f32) -> f32 {
    norm.clamp(0.0, 1.0) * 70.0 - 60.0
}

pub struct ConsoleStripView {
    state: Rc<RefCell<StripWidgetState>>,
    dragging_fader: bool,
}

impl ConsoleStripView {
    pub fn new(cx: &mut Context, state: Rc<RefCell<StripWidgetState>>) -> Handle<'_, Self> {
        Self {
            state,
            dragging_fader: false,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(metal::CONSOLE_STRIP_BG))
    }

    fn hit_rects(bounds: BoundingBox, scale: f32) -> StripGeometry {
        let pad = 8.0 * scale;
        let inner_w = (bounds.w - pad * 2.0).max(40.0 * scale);
        let x0 = bounds.x + pad;
        let y0 = bounds.y + pad;

        let header = Rect::from_xywh(x0, y0, inner_w, 40.0 * scale);
        let knob_size = (inner_w * 0.56).clamp(36.0 * scale, 54.0 * scale);
        let knob = Rect::from_xywh(
            x0 + (inner_w - knob_size) * 0.5,
            header.bottom + 8.0 * scale,
            knob_size,
            knob_size + 16.0 * scale,
        );

        let btn_y = knob.bottom + 8.0 * scale;
        let btn_h = 22.0 * scale;
        let btn_w = (inner_w - 6.0 * scale) * 0.5;
        let mute_btn = Rect::from_xywh(x0, btn_y, btn_w, btn_h);
        let solo_btn = Rect::from_xywh(x0 + btn_w + 6.0 * scale, btn_y, btn_w, btn_h);

        let oled_h = 24.0 * scale;
        let oled = Rect::from_xywh(x0, bounds.y + bounds.h - pad - oled_h, inner_w, oled_h);

        let control_top = mute_btn.bottom + 10.0 * scale;
        let control_h = (oled.top - 8.0 * scale - control_top).max(48.0 * scale);
        let meter_w = 20.0 * scale;
        let fader_w = (inner_w - meter_w - 8.0 * scale).max(24.0 * scale);
        let fader = Rect::from_xywh(x0, control_top, fader_w, control_h);
        let meter = Rect::from_xywh(fader.right + 8.0 * scale, control_top, meter_w, control_h);

        StripGeometry {
            header,
            knob,
            mute_btn,
            solo_btn,
            fader,
            meter,
            oled,
        }
    }
}

struct StripGeometry {
    header: Rect,
    knob: Rect,
    mute_btn: Rect,
    solo_btn: Rect,
    fader: Rect,
    meter: Rect,
    oled: Rect,
}

impl View for ConsoleStripView {
    fn element(&self) -> Option<&'static str> {
        Some("console-strip")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|window_event, _| match window_event {
            WindowEvent::MouseDown(MouseButton::Left) => {
                let bounds = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let geom = Self::hit_rects(bounds, scale);
                let cursor = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);

                let mut st = self.state.borrow_mut();
                if geom.mute_btn.contains(cursor) {
                    st.muted = !st.muted;
                    cx.needs_redraw();
                } else if geom.solo_btn.contains(cursor) {
                    st.solo = !st.solo;
                    cx.needs_redraw();
                } else if geom.fader.contains(cursor) {
                    self.dragging_fader = true;
                    let norm =
                        1.0 - ((cursor.y - geom.fader.top) / geom.fader.height()).clamp(0.0, 1.0);
                    st.fader_db = norm_to_fader_db(norm);
                    cx.capture();
                    cx.needs_redraw();
                }
            }
            WindowEvent::MouseMove(_, y) => {
                if self.dragging_fader {
                    let bounds = cx.bounds();
                    let scale = cx.scale_factor().max(1.0);
                    let geom = Self::hit_rects(bounds, scale);
                    let norm = 1.0 - ((*y - geom.fader.top) / geom.fader.height()).clamp(0.0, 1.0);
                    self.state.borrow_mut().fader_db = norm_to_fader_db(norm);
                    cx.needs_redraw();
                }
            }
            WindowEvent::MouseUp(MouseButton::Left) if self.dragging_fader => {
                self.dragging_fader = false;
                cx.release();
            }
            _ => {}
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let bounds = cx.bounds();
        if bounds.w <= 4.0 || bounds.h <= 4.0 {
            return;
        }
        let scale = cx.scale_factor().max(1.0);
        let geom = Self::hit_rects(bounds, scale);
        let state = self.state.borrow();

        let tf = embedded_typefaces();
        let font_title = make_font(&tf.inter_semibold, 12.0 * scale);
        let font_sub = make_font(&tf.inter_regular, 11.0 * scale);
        let font_mono = make_font(&tf.mono_medium, 11.0 * scale);
        let font_mono_bold = make_font(&tf.mono_bold, 12.0 * scale);

        let outer = Rect::from_xywh(bounds.x, bounds.y, bounds.w, bounds.h);
        let corner = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_style(PaintStyle::Fill);
        fill.set_color(to_skia_color(metal::CONSOLE_STRIP_BG));
        canvas.draw_rrect(RRect::new_rect_xy(outer, corner, corner), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
        canvas.draw_rrect(
            RRect::new_rect_xy(
                Rect::from_xywh(
                    outer.left + 0.5 * scale,
                    outer.top + 0.5 * scale,
                    outer.width() - scale,
                    outer.height() - scale,
                ),
                corner,
                corner,
            ),
            &stroke,
        );

        let mut text_paint = Paint::default();
        text_paint.set_anti_alias(true);

        // Header block
        fill.set_color(to_skia_color(metal::CONSOLE_PANEL_BG));
        canvas.draw_rrect(RRect::new_rect_xy(geom.header, corner, corner), &fill);
        text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
        let ch_text = format!("CH{:02} {}", state.channel_number, state.name);
        canvas.draw_str(
            &ch_text,
            (
                geom.header.left + 6.0 * scale,
                geom.header.top + 15.0 * scale,
            ),
            &font_title,
            &text_paint,
        );
        text_paint.set_color(to_skia_color(metal::TEXT_SECONDARY));
        canvas.draw_str(
            &state.source_label,
            (
                geom.header.left + 6.0 * scale,
                geom.header.top + 31.0 * scale,
            ),
            &font_sub,
            &text_paint,
        );

        // Custom rotary pan knob
        draw_rotary_knob(
            canvas,
            geom.knob,
            scale,
            state.pan,
            &font_mono,
            &mut fill,
            &mut stroke,
            &mut text_paint,
        );

        // Tactile Mute / Solo buttons
        draw_strip_button(
            canvas,
            geom.mute_btn,
            scale,
            "M",
            state.muted,
            metal::ACCENT_RED,
            &font_title,
            &mut fill,
            &mut stroke,
            &mut text_paint,
        );
        draw_strip_button(
            canvas,
            geom.solo_btn,
            scale,
            "S",
            state.solo,
            metal::ACCENT_AMBER,
            &font_title,
            &mut fill,
            &mut stroke,
            &mut text_paint,
        );

        // Vertical Fader + Stereo Meter
        draw_vertical_fader(
            canvas,
            geom.fader,
            scale,
            state.fader_db,
            &font_mono,
            &mut fill,
            &mut stroke,
            &mut text_paint,
        );
        draw_stereo_meter(canvas, geom.meter, scale, state.meter, 24);

        // OLED gain readout
        fill.set_color(to_skia_color(metal::OLED_BLACK));
        canvas.draw_rrect(RRect::new_rect_xy(geom.oled, corner, corner), &fill);
        text_paint.set_color(if state.fader_db > 0.0 {
            to_skia_color(shell::ACCENT)
        } else {
            to_skia_color(metal::TEXT_ON_OLED)
        });
        let db_str = format!("{:+.1} dB", state.fader_db);
        canvas.draw_str(
            &db_str,
            (geom.oled.left + 8.0 * scale, geom.oled.top + 16.0 * scale),
            &font_mono_bold,
            &text_paint,
        );
    }
}

#[allow(clippy::too_many_arguments)]
fn draw_rotary_knob(
    canvas: &Canvas,
    rect: Rect,
    scale: f32,
    pan: f32,
    font_mono: &vizia::vg::Font,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
) {
    let r = (rect.width().min(rect.height() - 16.0 * scale) * 0.42).max(10.0 * scale);
    let cx = rect.center_x();
    let cy = rect.top + r + 4.0 * scale;

    let arc_rect = Rect::from_xywh(cx - r, cy - r, r * 2.0, r * 2.0);
    stroke.set_stroke_width(3.0 * scale);
    stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
    canvas.draw_arc(arc_rect, 135.0, 270.0, false, stroke);

    let clamped_pan = pan.clamp(-1.0, 1.0);
    let sweep = clamped_pan * 135.0;
    stroke.set_color(to_skia_color(shell::ACCENT));
    canvas.draw_arc(arc_rect, -90.0, sweep, false, stroke);

    fill.set_color(to_skia_color(metal::CONSOLE_DARK_BG));
    canvas.draw_circle((cx, cy), r - 4.0 * scale, fill);

    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(metal::TEXT_SECONDARY));
    canvas.draw_circle((cx, cy), r - 4.0 * scale, stroke);

    let angle_rad = (-90.0 + sweep) * (PI / 180.0);
    let inner_r = 3.0 * scale;
    let outer_r = (r - 6.0 * scale).max(inner_r + 2.0);
    stroke.set_stroke_width(2.0 * scale);
    stroke.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_line(
        (
            cx + inner_r * angle_rad.cos(),
            cy + inner_r * angle_rad.sin(),
        ),
        (
            cx + outer_r * angle_rad.cos(),
            cy + outer_r * angle_rad.sin(),
        ),
        stroke,
    );

    let pan_label = if clamped_pan.abs() < 0.03 {
        "PAN C".to_string()
    } else if clamped_pan < 0.0 {
        format!("L{:02.0}", (-clamped_pan * 100.0).round())
    } else {
        format!("R{:02.0}", (clamped_pan * 100.0).round())
    };
    text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
    canvas.draw_str(
        &pan_label,
        (rect.left + 8.0 * scale, rect.bottom - 2.0 * scale),
        font_mono,
        text_paint,
    );
}

#[allow(clippy::too_many_arguments)]
fn draw_strip_button(
    canvas: &Canvas,
    rect: Rect,
    scale: f32,
    label: &str,
    active: bool,
    active_color: dsd_tokens::RgbaColor,
    font: &vizia::vg::Font,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
) {
    let corner = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    fill.set_color(if active {
        to_skia_color(active_color)
    } else {
        to_skia_color(metal::BUTTON_OFF_BG)
    });
    canvas.draw_rrect(RRect::new_rect_xy(rect, corner, corner), fill);

    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
    canvas.draw_rrect(RRect::new_rect_xy(rect, corner, corner), stroke);

    text_paint.set_color(if active {
        to_skia_color(metal::TEXT_ON_OLED)
    } else {
        to_skia_color(metal::TEXT_PRIMARY)
    });
    canvas.draw_str(
        label,
        (rect.center_x() - 4.0 * scale, rect.center_y() + 4.5 * scale),
        font,
        text_paint,
    );
}

#[allow(clippy::too_many_arguments)]
fn draw_vertical_fader(
    canvas: &Canvas,
    rect: Rect,
    scale: f32,
    fader_db: f32,
    font_mono: &vizia::vg::Font,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
) {
    let cap_h = 24.0 * scale;
    let track_top = rect.top + cap_h * 0.5;
    let track_bottom = rect.bottom - cap_h * 0.5;
    let track_h = (track_bottom - track_top).max(16.0 * scale);
    let track_x = rect.center_x() + 6.0 * scale;

    // dB scale ticks on the left
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(metal::TEXT_SECONDARY));
    text_paint.set_color(to_skia_color(metal::TEXT_SECONDARY));
    for (db, text) in [
        (10.0, "+10"),
        (0.0, "0"),
        (-10.0, "-10"),
        (-20.0, "-20"),
        (-40.0, "-40"),
    ] {
        let norm = fader_db_to_norm(db);
        let y = track_bottom - norm * track_h;
        canvas.draw_line(
            (track_x - 10.0 * scale, y),
            (track_x - 4.0 * scale, y),
            stroke,
        );
        canvas.draw_str(
            text,
            (rect.left + 1.0 * scale, y + 3.5 * scale),
            font_mono,
            text_paint,
        );
    }

    // Fader slot
    let slot_w = 6.0 * scale;
    let slot_rect = Rect::from_xywh(track_x - slot_w * 0.5, track_top, slot_w, track_h);
    fill.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_rrect(
        RRect::new_rect_xy(slot_rect, 2.0 * scale, 2.0 * scale),
        fill,
    );

    // Fader cap
    let norm = fader_db_to_norm(fader_db);
    let cap_y = track_bottom - norm * track_h;
    let cap_w = 24.0 * scale;
    let cap_rect = Rect::from_xywh(track_x - cap_w * 0.5, cap_y - cap_h * 0.5, cap_w, cap_h);
    let mut cap_path = PathBuilder::new();
    cap_path.add_rrect(
        RRect::new_rect_xy(cap_rect, 3.0 * scale, 3.0 * scale),
        None,
        None,
    );
    let cap_path = cap_path.detach();

    fill.set_color(to_skia_color(metal::BUTTON_OFF_BG));
    canvas.draw_path(&cap_path, fill);

    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
    canvas.draw_path(&cap_path, stroke);

    stroke.set_stroke_width(2.0 * scale);
    stroke.set_color(to_skia_color(shell::ACCENT));
    canvas.draw_line(
        (cap_rect.left + 3.0 * scale, cap_y),
        (cap_rect.right - 3.0 * scale, cap_y),
        stroke,
    );
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fader_db_roundtrips_with_clamping() {
        for db in [-60.0_f32, -18.0, 0.0, 6.0, 10.0] {
            let norm = fader_db_to_norm(db);
            let round = norm_to_fader_db(norm);
            assert!((db - round).abs() < 1e-4, "expected {db}, got {round}");
        }
        assert_eq!(fader_db_to_norm(-100.0), 0.0);
        assert_eq!(fader_db_to_norm(40.0), 1.0);
    }
}
