use crate::fonts::{embedded_typefaces, make_font};
use crate::to_skia_color;
use dsd_tokens::{metal, shell};
use std::cell::RefCell;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{
    Canvas, Paint, PaintStyle, PathBuilder, Picture, PictureRecorder, RRect, Rect, TextBlob,
};

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct MeterState {
    pub peak_l: f32,
    pub peak_r: f32,
    pub rms_l: f32,
    pub rms_r: f32,
    pub hold_l: f32,
    pub hold_r: f32,
    pub peak_db: f32,
    pub clip: bool,
}

impl Default for MeterState {
    fn default() -> Self {
        Self {
            peak_l: 0.0,
            peak_r: 0.0,
            rms_l: 0.0,
            rms_r: 0.0,
            hold_l: 0.0,
            hold_r: 0.0,
            peak_db: -60.0,
            clip: false,
        }
    }
}

impl MeterState {
    pub fn from_db(db_l: f32, db_r: f32) -> Self {
        let norm_l = db_to_meter_norm(db_l);
        let norm_r = db_to_meter_norm(db_r);
        let max_db = db_l.max(db_r).clamp(-60.0, 0.0);
        Self {
            peak_l: norm_l,
            peak_r: norm_r,
            rms_l: norm_l,
            rms_r: norm_r,
            hold_l: norm_l,
            hold_r: norm_r,
            peak_db: max_db,
            clip: max_db >= -0.2,
        }
    }
}

pub fn db_to_meter_norm(db: f32) -> f32 {
    ((db + 60.0) / 60.0).clamp(0.0, 1.0)
}

pub fn advance_meter_bank(meters: &mut [MeterState], elapsed_s: f32, dt_s: f32) {
    let decay = (dt_s * 1.4).clamp(0.0, 0.25);
    for (idx, meter) in meters.iter_mut().enumerate() {
        let phase = (idx as f32) * 0.43 + elapsed_s * (2.6 + (idx % 5) as f32 * 0.45);
        let base = 0.42 + 0.36 * (phase.sin() * 0.5 + 0.5);
        let burst = 0.20 * ((phase * 2.3 + 0.8).cos().max(0.0));
        let target_l = (base + burst * 0.85).clamp(0.06, 0.995);
        let target_r = (base + burst * 0.95 - 0.04).clamp(0.05, 0.995);

        meter.peak_l = if target_l >= meter.peak_l {
            target_l
        } else {
            (meter.peak_l - decay * 1.8).max(target_l)
        };
        meter.peak_r = if target_r >= meter.peak_r {
            target_r
        } else {
            (meter.peak_r - decay * 1.8).max(target_r)
        };
        meter.hold_l = (meter.hold_l - decay * 0.45).max(meter.peak_l);
        meter.hold_r = (meter.hold_r - decay * 0.45).max(meter.peak_r);

        let top_norm = meter.peak_l.max(meter.peak_r);
        meter.peak_db = -60.0 + top_norm * 60.0;
        meter.clip = top_norm >= 0.975;
    }
}

pub fn draw_stereo_meter(
    canvas: &Canvas,
    rect: Rect,
    scale: f32,
    state: MeterState,
    segments: usize,
) {
    let radius = (dsd_tokens::layout::CORNER_RADIUS_PX as f32 - 1.0).max(1.0) * scale;
    let mut paint = Paint::default();
    paint.set_anti_alias(false);
    paint.set_style(PaintStyle::Fill);
    paint.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_rrect(RRect::new_rect_xy(rect, radius, radius), &paint);

    let pad = 2.0 * scale;
    let gap = 2.0 * scale;
    let inner_w = (rect.width() - pad * 2.0 - gap).max(2.0);
    let col_w = inner_w * 0.5;
    let inner_h = (rect.height() - pad * 2.0).max(4.0);
    let top_y = rect.top + pad;

    let col_l = Rect::from_xywh(rect.left + pad, top_y, col_w, inner_h);
    let col_r = Rect::from_xywh(rect.left + pad + col_w + gap, top_y, col_w, inner_h);

    let mut green = PathBuilder::new();
    let mut yellow = PathBuilder::new();
    let mut red = PathBuilder::new();
    let mut bg = PathBuilder::new();

    bg.add_rect(col_l, None, None);
    bg.add_rect(col_r, None, None);
    paint.set_color(to_skia_color(shell::BG_RAISED));
    canvas.draw_path(&bg.detach(), &paint);

    accumulate_column_zones(
        col_l,
        state.peak_l,
        state.hold_l,
        &mut green,
        &mut yellow,
        &mut red,
    );
    accumulate_column_zones(
        col_r,
        state.peak_r,
        state.hold_r,
        &mut green,
        &mut yellow,
        &mut red,
    );

    paint.set_color(to_skia_color(metal::METER_GREEN));
    canvas.draw_path(&green.detach(), &paint);
    paint.set_color(to_skia_color(metal::METER_YELLOW));
    canvas.draw_path(&yellow.detach(), &paint);
    paint.set_color(to_skia_color(metal::METER_RED));
    canvas.draw_path(&red.detach(), &paint);

    // Draw horizontal segment gaps via one batched path
    let seg_count = segments.max(8);
    let slit_h = (1.0 * scale).max(1.0);
    let step = inner_h / seg_count as f32;
    let mut slits = PathBuilder::new();
    for s in 1..seg_count {
        let sy = top_y + s as f32 * step - slit_h * 0.5;
        slits.add_rect(
            Rect::from_xywh(rect.left + pad, sy, rect.width() - pad * 2.0, slit_h),
            None,
            None,
        );
    }
    paint.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_path(&slits.detach(), &paint);
}

fn accumulate_column_zones(
    col: Rect,
    level: f32,
    hold: f32,
    green: &mut PathBuilder,
    yellow: &mut PathBuilder,
    red: &mut PathBuilder,
) {
    let lvl = level.clamp(0.0, 1.0);
    let h = col.height();
    let bottom = col.bottom;

    let green_top = lvl.min(0.72);
    if green_top > 0.005 {
        let gh = green_top * h;
        green.add_rect(
            Rect::from_xywh(col.left, bottom - gh, col.width(), gh),
            None,
            None,
        );
    }
    if lvl > 0.72 {
        let y_top = lvl.min(0.90);
        let y0 = bottom - y_top * h;
        let y1 = bottom - 0.72 * h;
        yellow.add_rect(
            Rect::from_xywh(col.left, y0, col.width(), (y1 - y0).max(1.0)),
            None,
            None,
        );
    }
    if lvl > 0.90 {
        let r0 = bottom - lvl * h;
        let r1 = bottom - 0.90 * h;
        red.add_rect(
            Rect::from_xywh(col.left, r0, col.width(), (r1 - r0).max(1.0)),
            None,
            None,
        );
    }

    if hold > 0.04 {
        let hy = (bottom - hold.clamp(0.0, 1.0) * h).clamp(col.top, bottom - 2.0);
        let hr = Rect::from_xywh(col.left, hy, col.width(), 2.0);
        if hold > 0.90 {
            red.add_rect(hr, None, None);
        } else if hold > 0.72 {
            yellow.add_rect(hr, None, None);
        } else {
            green.add_rect(hr, None, None);
        }
    }
}

#[derive(Clone, Copy)]
struct MeterSlotGeom {
    col_l: Rect,
    col_r: Rect,
    card: Rect,
    db_pos: (f32, f32),
}

struct MeterBankCache {
    bounds_key: (i32, i32, i32, i32, usize, i32),
    bg_picture: Picture,
    slit_picture: Picture,
    slots: Vec<MeterSlotGeom>,
    db_blobs: Vec<TextBlob>,
}

impl MeterBankCache {
    fn build(bounds: BoundingBox, count: usize, scale: f32) -> Self {
        let tf = embedded_typefaces();
        let title_font = make_font(&tf.inter_semibold, 11.0 * scale);
        let readout_font = make_font(&tf.mono_medium, 11.0 * scale);

        let logical_w = bounds.w / scale;
        let cols: usize = if logical_w >= 1320.0 {
            20
        } else if logical_w >= 860.0 {
            10
        } else {
            8
        };
        let rows = count.div_ceil(cols);
        let gap = 8.0 * scale;
        let pad = 8.0 * scale;
        let cell_w = ((bounds.w - pad * 2.0 - gap * (cols.saturating_sub(1) as f32)) / cols as f32)
            .max(24.0 * scale);
        let cell_h = ((bounds.h - pad * 2.0 - gap * (rows.saturating_sub(1) as f32)) / rows as f32)
            .max(48.0 * scale);

        let local_rect = Rect::from_xywh(bounds.x, bounds.y, bounds.w, bounds.h);
        let mut bg_rec = PictureRecorder::new();
        let bg_canvas = bg_rec.begin_recording(local_rect, false);

        let mut slit_rec = PictureRecorder::new();
        let slit_canvas = slit_rec.begin_recording(local_rect, false);

        let mut panel_paint = Paint::default();
        panel_paint.set_anti_alias(true);
        panel_paint.set_style(PaintStyle::Fill);

        let mut border_paint = Paint::default();
        border_paint.set_anti_alias(true);
        border_paint.set_style(PaintStyle::Stroke);
        border_paint.set_stroke_width(1.0 * scale);
        border_paint.set_color(to_skia_color(shell::LINE));

        let mut text_paint = Paint::default();
        text_paint.set_anti_alias(true);
        text_paint.set_color(to_skia_color(shell::TEXT_SECONDARY));

        let mut slit_path = PathBuilder::new();
        let corner = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
        let mut slots = Vec::with_capacity(count);

        for i in 0..count {
            let col = i % cols;
            let row = i / cols;
            let x = bounds.x + pad + col as f32 * (cell_w + gap);
            let y = bounds.y + pad + row as f32 * (cell_h + gap);
            let card = Rect::from_xywh(x, y, cell_w, cell_h);

            panel_paint.set_color(to_skia_color(shell::BG_PANEL));
            bg_canvas.draw_rrect(RRect::new_rect_xy(card, corner, corner), &panel_paint);
            bg_canvas.draw_rrect(RRect::new_rect_xy(card, corner, corner), &border_paint);

            let label = format!("CH{:02}", i + 1);
            bg_canvas.draw_str(
                &label,
                (x + 6.0 * scale, y + 14.0 * scale),
                &title_font,
                &text_paint,
            );

            let meter_top = y + 20.0 * scale;
            let footer_h = 18.0 * scale;
            let meter_h = (cell_h - 24.0 * scale - footer_h).max(16.0 * scale);
            let meter_w = (cell_w - 16.0 * scale).clamp(14.0 * scale, 28.0 * scale);
            let meter_x = x + (cell_w - meter_w) * 0.5;
            let m_rect = Rect::from_xywh(meter_x, meter_top, meter_w, meter_h);

            let m_radius = (dsd_tokens::layout::CORNER_RADIUS_PX as f32 - 1.0).max(1.0) * scale;
            panel_paint.set_color(to_skia_color(metal::OLED_BLACK));
            bg_canvas.draw_rrect(RRect::new_rect_xy(m_rect, m_radius, m_radius), &panel_paint);

            let m_pad = 2.0 * scale;
            let m_gap = 2.0 * scale;
            let inner_w = (m_rect.width() - m_pad * 2.0 - m_gap).max(2.0);
            let col_w = inner_w * 0.5;
            let inner_h = (m_rect.height() - m_pad * 2.0).max(4.0);
            let top_y = m_rect.top + m_pad;
            let col_l = Rect::from_xywh(m_rect.left + m_pad, top_y, col_w, inner_h);
            let col_r = Rect::from_xywh(m_rect.left + m_pad + col_w + m_gap, top_y, col_w, inner_h);

            panel_paint.set_color(to_skia_color(shell::BG_RAISED));
            bg_canvas.draw_rect(col_l, &panel_paint);
            bg_canvas.draw_rect(col_r, &panel_paint);

            let seg_count = 16usize;
            let slit_h = (1.0 * scale).max(1.0);
            let step = inner_h / seg_count as f32;
            for s in 1..seg_count {
                let sy = top_y + s as f32 * step - slit_h * 0.5;
                slit_path.add_rect(
                    Rect::from_xywh(
                        m_rect.left + m_pad,
                        sy,
                        m_rect.width() - m_pad * 2.0,
                        slit_h,
                    ),
                    None,
                    None,
                );
            }

            slots.push(MeterSlotGeom {
                col_l,
                col_r,
                card,
                db_pos: (x + 6.0 * scale, y + cell_h - 6.0 * scale),
            });
        }

        let mut slit_paint = Paint::default();
        slit_paint.set_anti_alias(false);
        slit_paint.set_style(PaintStyle::Fill);
        slit_paint.set_color(to_skia_color(metal::OLED_BLACK));
        slit_canvas.draw_path(&slit_path.detach(), &slit_paint);

        let bg_picture = bg_rec
            .finish_recording_as_picture(None)
            .expect("meter background picture");
        let slit_picture = slit_rec
            .finish_recording_as_picture(None)
            .expect("meter slit overlay picture");

        let mut db_blobs = Vec::with_capacity(61);
        for db in -60..=0 {
            let txt = format!("{db}d");
            let blob = TextBlob::new(&txt, &readout_font).expect("TextBlob dB label");
            db_blobs.push(blob);
        }

        Self {
            bounds_key: (
                bounds.x.round() as i32,
                bounds.y.round() as i32,
                bounds.w.round() as i32,
                bounds.h.round() as i32,
                count,
                (scale * 100.0).round() as i32,
            ),
            bg_picture,
            slit_picture,
            slots,
            db_blobs,
        }
    }
}

pub struct MeterBankView {
    meters: Rc<RefCell<Vec<MeterState>>>,
    cache: RefCell<Option<MeterBankCache>>,
    on_draw_us: Option<Rc<RefCell<Vec<f64>>>>,
}

impl MeterBankView {
    pub fn new(cx: &mut Context, meters: Rc<RefCell<Vec<MeterState>>>) -> Handle<'_, Self> {
        Self {
            meters,
            cache: RefCell::new(None),
            on_draw_us: None,
        }
        .build(cx, |_| {})
    }

    pub fn new_instrumented(
        cx: &mut Context,
        meters: Rc<RefCell<Vec<MeterState>>>,
        timings_us: Rc<RefCell<Vec<f64>>>,
    ) -> Handle<'_, Self> {
        Self {
            meters,
            cache: RefCell::new(None),
            on_draw_us: Some(timings_us),
        }
        .build(cx, |_| {})
    }
}

pub struct OffscreenMeterRenderer {
    cache: Option<MeterBankCache>,
}

impl Default for OffscreenMeterRenderer {
    fn default() -> Self {
        Self::new()
    }
}

impl OffscreenMeterRenderer {
    pub fn new() -> Self {
        Self { cache: None }
    }

    pub fn draw(
        &mut self,
        canvas: &Canvas,
        bounds: BoundingBox,
        scale: f32,
        meters: &[MeterState],
    ) {
        draw_meter_bank_with_cache(&mut self.cache, bounds, scale, meters, canvas);
    }
}

fn draw_meter_bank_with_cache(
    cache_opt: &mut Option<MeterBankCache>,
    bounds: BoundingBox,
    scale: f32,
    meters: &[MeterState],
    canvas: &Canvas,
) {
    let count = meters.len();
    if count == 0 || bounds.w <= 1.0 || bounds.h <= 1.0 {
        return;
    }

    let key = (
        bounds.x.round() as i32,
        bounds.y.round() as i32,
        bounds.w.round() as i32,
        bounds.h.round() as i32,
        count,
        (scale * 100.0).round() as i32,
    );

    if cache_opt.as_ref().is_none_or(|c| c.bounds_key != key) {
        *cache_opt = Some(MeterBankCache::build(bounds, count, scale));
    }
    let cache = cache_opt.as_ref().unwrap();

    canvas.draw_picture(&cache.bg_picture, None, None);

    let mut green = PathBuilder::new();
    let mut yellow = PathBuilder::new();
    let mut red = PathBuilder::new();
    let mut alarm_cards = PathBuilder::new();

    for (meter, slot) in meters.iter().zip(cache.slots.iter()) {
        accumulate_column_zones(
            slot.col_l,
            meter.peak_l,
            meter.hold_l,
            &mut green,
            &mut yellow,
            &mut red,
        );
        accumulate_column_zones(
            slot.col_r,
            meter.peak_r,
            meter.hold_r,
            &mut green,
            &mut yellow,
            &mut red,
        );
        if meter.clip {
            alarm_cards.add_rrect(
                RRect::new_rect_xy(
                    slot.card,
                    (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale,
                    (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale,
                ),
                None,
                None,
            );
        }
    }

    let mut bar_paint = Paint::default();
    bar_paint.set_anti_alias(false);
    bar_paint.set_style(PaintStyle::Fill);
    bar_paint.set_color(to_skia_color(metal::METER_GREEN));
    canvas.draw_path(&green.detach(), &bar_paint);
    bar_paint.set_color(to_skia_color(metal::METER_YELLOW));
    canvas.draw_path(&yellow.detach(), &bar_paint);
    bar_paint.set_color(to_skia_color(metal::METER_RED));
    canvas.draw_path(&red.detach(), &bar_paint);

    canvas.draw_picture(&cache.slit_picture, None, None);

    let alarm_path = alarm_cards.detach();
    if !alarm_path.is_empty() {
        let mut alarm_paint = Paint::default();
        alarm_paint.set_anti_alias(true);
        alarm_paint.set_style(PaintStyle::Stroke);
        alarm_paint.set_stroke_width(1.0 * scale);
        alarm_paint.set_color(to_skia_color(shell::STATE_ALARM));
        canvas.draw_path(&alarm_path, &alarm_paint);
    }

    let mut text_primary = Paint::default();
    text_primary.set_anti_alias(true);
    text_primary.set_color(to_skia_color(shell::TEXT_PRIMARY));

    let mut text_alarm = Paint::default();
    text_alarm.set_anti_alias(true);
    text_alarm.set_color(to_skia_color(shell::STATE_ALARM));

    for (meter, slot) in meters.iter().zip(cache.slots.iter()) {
        let db_idx = (meter.peak_db.round() as i32 + 60).clamp(0, 60) as usize;
        let blob = &cache.db_blobs[db_idx];
        let paint = if meter.clip {
            &text_alarm
        } else {
            &text_primary
        };
        canvas.draw_text_blob(blob, slot.db_pos, paint);
    }
}

impl View for MeterBankView {
    fn element(&self) -> Option<&'static str> {
        Some("meter-bank")
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let t0 = std::time::Instant::now();
        let bounds = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let meters = self.meters.borrow();
        let mut cache_ref = self.cache.borrow_mut();
        draw_meter_bank_with_cache(&mut cache_ref, bounds, scale, &meters, canvas);
        if let Some(ref timings) = self.on_draw_us {
            timings.borrow_mut().push(t0.elapsed().as_secs_f64() * 1e6);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn forty_meter_bank_advances_and_holds_peaks() {
        let mut meters = vec![MeterState::default(); 40];
        for step in 0..120 {
            advance_meter_bank(&mut meters, step as f32 / 60.0, 1.0 / 60.0);
        }
        assert_eq!(meters.len(), 40);
        assert!(meters.iter().all(|m| m.peak_l >= 0.05 && m.peak_r >= 0.05));
        assert!(meters.iter().all(|m| m.hold_l >= m.peak_l - 1e-4));
        assert!(meters
            .windows(2)
            .any(|w| (w[0].peak_l - w[1].peak_l).abs() > 0.01));
    }
}
