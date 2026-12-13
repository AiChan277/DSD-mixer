use crate::fonts::{embedded_typefaces, make_font};
use crate::meter::MeterState;
use crate::strip_assets::with_strip_assets;
use crate::strip_geom::{
    fader_db_to_taper_norm, strip_geometry, taper_norm_to_fader_db, ComputedStripLayout, RectPx,
    MAX_GAIN_DB, MIN_FADER_DB, MIN_GAIN_DB,
};
use crate::to_skia_color;
use dsd_tokens::{metal, shell};
use std::cell::RefCell;
use std::f32::consts::PI;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::canvas::SrcRectConstraint;
use vizia::vg::gradient::{Colors, Gradient, Interpolation};
use vizia::vg::{
    shaders, Canvas, Color, Color4f, CubicResampler, Font, Paint, PaintStyle, PathBuilder, RRect,
    Rect, SamplingOptions, TileMode,
};

#[derive(Clone, Debug)]
pub struct StripWidgetState {
    pub channel_number: usize,
    pub name: String,
    pub source_label: String,
    pub gain_db: f32,
    pub fader_db: f32,
    pub pan: f32,
    pub vst_count: u8,
    pub direct_monitor: bool,
    pub muted: bool,
    pub phase_invert: bool,
    pub mono: bool,
    pub solo: bool,
    pub hpf: bool,
    pub pad: bool,
    pub on: bool,
    pub eq_active: bool,
    pub dyn_active: bool,
    pub pre_gain_dbfs: f32,
    pub clipped: bool,
    pub meter: MeterState,
}

impl Default for StripWidgetState {
    fn default() -> Self {
        Self {
            channel_number: 1,
            name: "VOCAL".to_string(),
            source_label: "ASIO 1-2".to_string(),
            gain_db: 0.0,
            fader_db: -3.2,
            pan: 0.0,
            vst_count: 0,
            direct_monitor: false,
            muted: false,
            phase_invert: false,
            mono: false,
            solo: false,
            hpf: false,
            pad: false,
            on: true,
            eq_active: false,
            dyn_active: false,
            pre_gain_dbfs: -9.4,
            clipped: false,
            meter: MeterState::from_db(-9.4, -10.8),
        }
    }
}

impl StripWidgetState {
    /// Exact v1.2 baseline strip state matching `Tests/ui-baselines/v1.2/*/channel_strip.png`.
    pub fn legacy_baseline() -> Self {
        Self {
            channel_number: 1,
            name: "MIC 01".to_string(),
            source_label: "None".to_string(),
            gain_db: 0.0,
            fader_db: 0.0,
            pan: 0.0,
            vst_count: 0,
            direct_monitor: false,
            muted: false,
            phase_invert: false,
            mono: false,
            solo: false,
            hpf: false,
            pad: false,
            on: true,
            eq_active: false,
            dyn_active: false,
            pre_gain_dbfs: -100.0,
            clipped: false,
            meter: MeterState::default(),
        }
    }
}

pub fn fader_db_to_norm(db: f32) -> f32 {
    fader_db_to_taper_norm(db)
}

pub fn norm_to_fader_db(norm: f32) -> f32 {
    taper_norm_to_fader_db(norm)
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum DragTarget {
    None,
    Fader,
    GainKnob,
    PanKnob,
}

#[derive(Clone, Copy, Debug)]
pub enum StripInteractionEvent {
    ToggleSourceMenu,
    ToggleVstRack,
    StateChanged,
}

pub type StripEventCallback = Rc<RefCell<Box<dyn FnMut(usize, StripInteractionEvent)>>>;

pub struct ConsoleStripView {
    state: Rc<RefCell<StripWidgetState>>,
    drag_target: DragTarget,
    drag_start_y: f32,
    drag_start_val: f32,
    last_click_time: Option<std::time::Instant>,
    on_event: Option<StripEventCallback>,
}

impl ConsoleStripView {
    pub fn new(cx: &mut Context, state: Rc<RefCell<StripWidgetState>>) -> Handle<'_, Self> {
        Self::new_with_callback(cx, state, None)
    }

    pub fn new_with_callback(
        cx: &mut Context,
        state: Rc<RefCell<StripWidgetState>>,
        on_event: Option<StripEventCallback>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            drag_target: DragTarget::None,
            drag_start_y: 0.0,
            drag_start_val: 0.0,
            last_click_time: None,
            on_event,
        }
        .build(cx, |_| {})
    }

    pub fn computed_layout(bounds: BoundingBox, scale: f32) -> ComputedStripLayout {
        let s = scale.max(1.0);
        ComputedStripLayout::from_logical_size(bounds.w / s, bounds.h / s)
    }

    fn emit(&self, ev: StripInteractionEvent) {
        if let Some(cb) = &self.on_event {
            let ch = self.state.borrow().channel_number;
            (cb.borrow_mut())(ch, ev);
        }
    }

    fn point_in(rect: RectPx, x: f32, y: f32) -> bool {
        x >= rect.x && x <= rect.right() && y >= rect.y && y <= rect.bottom()
    }
}

impl View for ConsoleStripView {
    fn element(&self) -> Option<&'static str> {
        Some("console-strip")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|window_event, _| {
            let bounds = cx.bounds();
            let scale = cx.scale_factor().max(1.0);
            let layout = Self::computed_layout(bounds, scale);
            let lx = (cx.mouse().cursor_x - bounds.x) / scale;
            let ly = (cx.mouse().cursor_y - bounds.y) / scale;

            match window_event {
                WindowEvent::MouseDown(MouseButton::Left) => {
                    let now = std::time::Instant::now();
                    let is_double_click = self
                        .last_click_time
                        .map(|t| now.duration_since(t).as_millis() < 320)
                        .unwrap_or(false);
                    self.last_click_time = Some(now);

                    let mut st = self.state.borrow_mut();
                    if Self::point_in(layout.input_selector, lx, ly) {
                        drop(st);
                        self.emit(StripInteractionEvent::ToggleSourceMenu);
                        return;
                    }
                    if Self::point_in(layout.oled_panel, lx, ly) && st.clipped {
                        st.clipped = false;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.gain_knob, lx, ly) {
                        if is_double_click {
                            st.gain_db = 0.0;
                            cx.needs_redraw();
                            drop(st);
                            self.emit(StripInteractionEvent::StateChanged);
                            return;
                        }
                        self.drag_target = DragTarget::GainKnob;
                        self.drag_start_y = ly;
                        self.drag_start_val = st.gain_db;
                        cx.capture();
                        return;
                    }
                    if Self::point_in(layout.pan_knob, lx, ly) {
                        if is_double_click {
                            st.pan = 0.0;
                            cx.needs_redraw();
                            drop(st);
                            self.emit(StripInteractionEvent::StateChanged);
                            return;
                        }
                        self.drag_target = DragTarget::PanKnob;
                        self.drag_start_y = ly;
                        self.drag_start_val = st.pan;
                        cx.capture();
                        return;
                    }
                    if Self::point_in(layout.vst_btn, lx, ly) {
                        drop(st);
                        self.emit(StripInteractionEvent::ToggleVstRack);
                        return;
                    }
                    if Self::point_in(layout.dm_btn, lx, ly) {
                        st.direct_monitor = !st.direct_monitor;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.mute_btn, lx, ly) {
                        st.muted = !st.muted;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.ph_btn, lx, ly) {
                        st.phase_invert = !st.phase_invert;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.mono_btn, lx, ly) {
                        st.mono = !st.mono;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.pfl_btn, lx, ly) {
                        st.solo = !st.solo;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.hpf_btn, lx, ly) {
                        st.hpf = !st.hpf;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.pad_btn, lx, ly) {
                        st.pad = !st.pad;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.on_btn, lx, ly) {
                        st.on = true;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.off_btn, lx, ly) {
                        st.on = false;
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                        return;
                    }
                    if Self::point_in(layout.fader_slider, lx, ly) {
                        if is_double_click {
                            st.fader_db = 0.0;
                            cx.needs_redraw();
                            drop(st);
                            self.emit(StripInteractionEvent::StateChanged);
                            return;
                        }
                        self.drag_target = DragTarget::Fader;
                        let track = layout.fader_track;
                        let norm = 1.0 - ((ly - track.y) / track.h).clamp(0.0, 1.0);
                        st.fader_db = taper_norm_to_fader_db(norm);
                        cx.capture();
                        cx.needs_redraw();
                        drop(st);
                        self.emit(StripInteractionEvent::StateChanged);
                    }
                }
                WindowEvent::MouseMove(_, y) => {
                    if self.drag_target == DragTarget::None {
                        return;
                    }
                    let y_log = (*y - bounds.y) / scale;
                    let mut st = self.state.borrow_mut();
                    match self.drag_target {
                        DragTarget::Fader => {
                            let track = layout.fader_track;
                            let norm = 1.0 - ((y_log - track.y) / track.h).clamp(0.0, 1.0);
                            st.fader_db = taper_norm_to_fader_db(norm);
                        }
                        DragTarget::GainKnob => {
                            let dy = self.drag_start_y - y_log;
                            let sens = if cx.modifiers().shift() { 0.04 } else { 0.14 };
                            st.gain_db =
                                (self.drag_start_val + dy * sens).clamp(MIN_GAIN_DB, MAX_GAIN_DB);
                        }
                        DragTarget::PanKnob => {
                            let dy = self.drag_start_y - y_log;
                            let sens = if cx.modifiers().shift() { 0.002 } else { 0.007 };
                            st.pan = (self.drag_start_val + dy * sens).clamp(-1.0, 1.0);
                        }
                        DragTarget::None => {}
                    }
                    cx.needs_redraw();
                    drop(st);
                    self.emit(StripInteractionEvent::StateChanged);
                }
                WindowEvent::MouseUp(MouseButton::Left) if self.drag_target != DragTarget::None => {
                    self.drag_target = DragTarget::None;
                    cx.release();
                }
                WindowEvent::MouseScroll(_, dy) => {
                    // COMPATIBILITY H2: wheel moves faders/knobs ONLY with Ctrl held.
                    if !cx.modifiers().ctrl() || dy.abs() < f32::EPSILON {
                        return;
                    }
                    let step = if *dy > 0.0 { 1.0_f32 } else { -1.0_f32 };
                    let mut st = self.state.borrow_mut();
                    if Self::point_in(layout.gain_knob, lx, ly) {
                        st.gain_db = (st.gain_db + step * 0.8).clamp(MIN_GAIN_DB, MAX_GAIN_DB);
                        cx.needs_redraw();
                    } else if Self::point_in(layout.pan_knob, lx, ly) {
                        st.pan = (st.pan + step * 0.04).clamp(-1.0, 1.0);
                        cx.needs_redraw();
                    } else if Self::point_in(layout.fader, lx, ly) {
                        let norm =
                            (fader_db_to_taper_norm(st.fader_db) + step * 0.02).clamp(0.0, 1.0);
                        st.fader_db = taper_norm_to_fader_db(norm);
                        cx.needs_redraw();
                    }
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let bounds = cx.bounds();
        if bounds.w <= 4.0 || bounds.h <= 4.0 {
            return;
        }
        let scale = cx.scale_factor().max(1.0);
        let layout = Self::computed_layout(bounds, scale);
        let state = self.state.borrow();

        canvas.save();
        canvas.translate((bounds.x, bounds.y));
        canvas.scale((scale, scale));
        draw_console_strip_logical(canvas, &layout, &state);
        canvas.restore();
    }
}

fn c(argb: u32) -> Color {
    Color::new(argb)
}

fn draw_text_in_rect(
    canvas: &Canvas,
    text: &str,
    rect: RectPx,
    font: &Font,
    paint: &Paint,
    align: TextAlign,
) {
    let (adv, _) = font.measure_str(text, Some(paint));
    // All-caps strip legends (`GAIN`, `PAN`, `MUTE`, `ON`, `+12`..`-60`) center by cap height.
    // Windows DirectWrite snaps sub-8px physical glyphs (`< 7.8 px`) onto the integer pixel row.
    let dev_scale = canvas.local_to_device_as_3x3()[0].abs().max(1.0);
    let mut baseline_y = rect.center_y() + font.size() * 0.352;
    if font.size() * dev_scale < 7.8 {
        baseline_y = (baseline_y * dev_scale).floor() / dev_scale;
    }
    let x = match align {
        TextAlign::Left(pad) => rect.x + pad,
        TextAlign::Center => rect.center_x() - adv * 0.5,
        TextAlign::Right(pad) => rect.right() - pad - adv,
    };
    canvas.draw_str(text, (x, baseline_y), font, paint);
}

fn draw_mixed_text_in_rect(
    canvas: &Canvas,
    text: &str,
    rect: RectPx,
    font: &Font,
    paint: &Paint,
    align: TextAlign,
) {
    let (adv, _) = font.measure_str(text, Some(paint));
    let (_, metrics) = font.metrics();
    let baseline_y = rect.center_y() - (metrics.ascent + metrics.descent) * 0.5 - 0.30;
    let x = match align {
        TextAlign::Left(pad) => rect.x + pad,
        TextAlign::Center => rect.center_x() - adv * 0.5,
        TextAlign::Right(pad) => rect.right() - pad - adv,
    };
    canvas.draw_str(text, (x, baseline_y), font, paint);
}

#[inline]
fn juce_font_px(juce_height: f32) -> f32 {
    // JUCE DirectWrite Verdana: unitsPerEm (2048) / (ascent 2059 + descent 430) = 0.8228
    juce_height * 0.8228
}

#[derive(Clone, Copy)]
enum TextAlign {
    Left(f32),
    Center,
    Right(f32),
}

pub fn draw_console_strip_logical(
    canvas: &Canvas,
    layout: &ComputedStripLayout,
    state: &StripWidgetState,
) {
    let geom = strip_geometry();
    let tf = embedded_typefaces();
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_style(PaintStyle::Fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);

    let mut text_paint = Paint::default();
    text_paint.set_anti_alias(true);

    let mut img_paint = Paint::default();
    img_paint.set_anti_alias(true);
    let sampling = SamplingOptions::from(CubicResampler::mitchell());

    // 1. Outer chassis body + bevel border (1:1 JUCE ChannelStrip::paint)
    let outer = Rect::from_xywh(0.0, 0.0, layout.width, layout.height);
    fill.set_color(to_skia_color(metal::CONSOLE_STRIP_BG));
    canvas.draw_rrect(
        RRect::new_rect_xy(outer, geom.corner_radius, geom.corner_radius),
        &fill,
    );
    stroke.set_stroke_width(geom.border_width);
    stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
    canvas.draw_rrect(
        RRect::new_rect_xy(outer, geom.corner_radius, geom.corner_radius),
        &stroke,
    );

    // 2. Top Input Selector ComboBox (1:1 DSDLookAndFeel::drawComboBox)
    {
        canvas.save();
        canvas.clip_rect(layout.input_selector.to_skia(), None, true);
        let r = layout.input_selector.reduced(0.5, 0.5);
        fill.set_color(to_skia_color(metal::OLED_BLACK));
        canvas.draw_rrect(RRect::new_rect_xy(r.to_skia(), 3.0, 3.0), &fill);
        stroke.set_stroke_width(1.0);
        stroke.set_color(to_skia_color(metal::CONSOLE_BEVEL));
        canvas.draw_rrect(RRect::new_rect_xy(r.to_skia(), 3.0, 3.0), &stroke);

        let cx = layout.input_selector.right() - 15.0;
        let cy = layout.input_selector.center_y();
        let mut tri = PathBuilder::new();
        tri.move_to((cx - 3.5, cy - 2.5));
        tri.line_to((cx + 3.5, cy - 2.5));
        tri.line_to((cx, cy + 2.5));
        tri.close();
        fill.set_color(to_skia_color(metal::TEXT_ON_OLED));
        canvas.draw_path(&tri.detach(), &fill);

        let text_area = RectPx::new(
            layout.input_selector.x + 1.0,
            layout.input_selector.y + 1.0,
            (layout.input_selector.w - 30.0).max(10.0),
            (layout.input_selector.h - 2.0).max(8.0),
        );
        let combo_font = make_font(&tf.system_regular, juce_font_px(16.0));
        text_paint.set_color(to_skia_color(metal::TEXT_ON_OLED));
        canvas.save();
        canvas.clip_rect(text_area.to_skia(), None, true);
        draw_mixed_text_in_rect(
            canvas,
            &state.source_label,
            text_area,
            &combo_font,
            &text_paint,
            TextAlign::Left(5.0),
        );
        canvas.restore();
        canvas.restore();
    }

    // 3. Redesigned TX2 Display Panel inside the EXACT frozen `oled_panel` outer rect (ADR-0008 exception)
    draw_tx2_display_panel(
        canvas,
        layout.oled_panel,
        state,
        &mut fill,
        &mut stroke,
        &mut text_paint,
    );

    // 4. GAIN Knob section (1:1 DSDKnob::paint KnobStyle::GainKnob, clipped to bounds)
    with_strip_assets(|assets| {
        canvas.save();
        canvas.clip_rect(layout.gain_knob.to_skia(), None, true);
        draw_gain_knob(
            canvas,
            layout.gain_knob,
            state.gain_db,
            assets,
            sampling,
            &mut fill,
            &mut stroke,
            &mut text_paint,
            &mut img_paint,
        );
        canvas.restore();

        // 5. PAN Knob + VST/DM rectangular asset buttons (clipped to component bounds like JUCE)
        canvas.save();
        canvas.clip_rect(layout.pan_knob.to_skia(), None, true);
        draw_pan_knob(
            canvas,
            layout.pan_knob,
            state.pan,
            assets,
            sampling,
            &mut fill,
            &mut text_paint,
            &mut img_paint,
        );
        canvas.restore();

        draw_rect_asset_button(
            canvas,
            layout.vst_btn,
            &assets.vst_btn,
            state.vst_count > 0,
            sampling,
            &mut stroke,
            &mut img_paint,
        );
        draw_rect_asset_button(
            canvas,
            layout.dm_btn,
            &assets.dm_btn,
            state.direct_monitor,
            sampling,
            &mut stroke,
            &mut img_paint,
        );

        // 6. Square button matrix rows 1 & 2 (MUTE, PH, MONO, PFL, HPF, PAD -20dB)
        draw_square_asset_button(
            canvas,
            layout.mute_btn,
            "MUTE",
            false,
            state.muted,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.ph_btn,
            "PH",
            false,
            state.phase_invert,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.mono_btn,
            "MONO",
            false,
            state.mono,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.pfl_btn,
            "PFL",
            false,
            state.solo,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.hpf_btn,
            "HPF",
            false,
            state.hpf,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.pad_btn,
            "PAD",
            false,
            state.pad,
            true,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );

        // 7. Hardware Fader (Allen hex screws, ticks, scale labels, track, Fader.png cap)
        draw_hardware_fader(
            canvas,
            layout,
            state.fader_db,
            assets,
            sampling,
            &mut fill,
            &mut stroke,
            &mut text_paint,
            &mut img_paint,
        );

        // 8. Bottom ON / OFF buttons
        draw_square_asset_button(
            canvas,
            layout.on_btn,
            "ON",
            true,
            state.on,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
        draw_square_asset_button(
            canvas,
            layout.off_btn,
            "OFF",
            true,
            !state.on,
            false,
            assets,
            sampling,
            &mut text_paint,
            &mut img_paint,
        );
    });
}

fn draw_tx2_display_panel(
    canvas: &Canvas,
    oled: RectPx,
    state: &StripWidgetState,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
) {
    let tf = embedded_typefaces();

    // Preserved outer dark rounded window box matching `strip_geometry.toml` `oled_panel`
    fill.set_color(to_skia_color(metal::OLED_BLACK));
    canvas.draw_rrect(RRect::new_rect_xy(oled.to_skia(), 3.5, 3.5), fill);
    stroke.set_stroke_width(1.0);
    stroke.set_color(c(0xFF2A_2E38));
    canvas.draw_rrect(RRect::new_rect_xy(oled.to_skia(), 3.5, 3.5), stroke);

    // Row 1: TX2 CH badge + Clip/Live dot on left, tabular fader dB readout on right
    let dot_x = oled.x + 8.5;
    let dot_y = oled.y + 11.0;
    let live_active = state.on && !state.muted && state.source_label != "None";
    fill.set_color(to_skia_color(if state.clipped || live_active {
        shell::STATE_ALARM
    } else {
        shell::SURFACE_KEY
    }));
    canvas.draw_circle((dot_x, dot_y), if state.clipped { 3.2 } else { 2.4 }, fill);

    let badge_rect = RectPx::new(oled.x + 15.0, oled.y + 4.0, 34.0, 14.0);
    fill.set_color(to_skia_color(shell::BG_RAISED));
    canvas.draw_rrect(RRect::new_rect_xy(badge_rect.to_skia(), 2.0, 2.0), fill);
    stroke.set_stroke_width(0.8);
    stroke.set_color(to_skia_color(if state.solo {
        shell::STATE_WARN
    } else {
        shell::STATE_INFO
    }));
    canvas.draw_rrect(RRect::new_rect_xy(badge_rect.to_skia(), 2.0, 2.0), stroke);

    let font_ch = make_font(&tf.mono_bold, 8.5);
    text_paint.set_color(to_skia_color(shell::TEXT_PRIMARY));
    draw_text_in_rect(
        canvas,
        &format!("CH{:02}", state.channel_number),
        badge_rect,
        &font_ch,
        text_paint,
        TextAlign::Center,
    );

    let db_rect = RectPx::new(oled.right() - 54.0, oled.y + 4.0, 49.0, 14.0);
    let db_val = if state.fader_db.abs() < 0.05 {
        0.0
    } else {
        state.fader_db
    };
    let db_text = if state.fader_db <= MIN_FADER_DB + 0.5 {
        "-inf dB".to_string()
    } else if db_val > 0.05 {
        format!("+{db_val:.1} dB")
    } else {
        format!("{db_val:.1} dB")
    };
    let font_db = make_font(&tf.mono_bold, 9.0);
    text_paint.set_color(to_skia_color(if state.muted || !state.on {
        shell::TEXT_DISABLED
    } else if state.fader_db > 0.05 {
        shell::ACCENT
    } else {
        shell::TEXT_PRIMARY
    }));
    draw_text_in_rect(
        canvas,
        &db_text,
        db_rect,
        &font_db,
        text_paint,
        TextAlign::Right(0.0),
    );

    // Row 2: DHD TX2 slate name pill with live red underline (or empty guidance hint per UI 7)
    let is_unassigned =
        state.source_label.trim().is_empty() || state.source_label.eq_ignore_ascii_case("None");
    let name_pill = RectPx::new(oled.x + 6.0, oled.y + 21.0, oled.w - 12.0, 18.0);
    fill.set_color(to_skia_color(shell::BG_RAISED));
    canvas.draw_rrect(RRect::new_rect_xy(name_pill.to_skia(), 2.5, 2.5), fill);
    let font_name = make_font(&tf.inter_semibold, if is_unassigned { 8.5 } else { 9.5 });
    text_paint.set_color(to_skia_color(if is_unassigned {
        shell::TEXT_SECONDARY
    } else if state.on {
        shell::TEXT_PRIMARY
    } else {
        shell::TEXT_DISABLED
    }));
    let display_name = if is_unassigned {
        "Choose a source"
    } else if state.name.len() > 12 {
        &state.name[..12]
    } else {
        state.name.as_str()
    };
    draw_text_in_rect(
        canvas,
        display_name,
        RectPx::new(name_pill.x, name_pill.y, name_pill.w, name_pill.h - 2.0),
        &font_name,
        text_paint,
        TextAlign::Center,
    );
    let underline_rect = Rect::from_xywh(
        name_pill.x + 1.0,
        name_pill.bottom() - 2.0,
        name_pill.w - 2.0,
        2.0,
    );
    fill.set_color(to_skia_color(if live_active {
        shell::STATE_LIVE_BRIGHT
    } else if state.muted {
        shell::STATE_WARN
    } else {
        shell::LINE
    }));
    canvas.draw_rect(underline_rect, fill);

    // Row 3: Compact horizontal input level bar + peak readout
    let bar_x = oled.x + 6.0;
    let bar_y = oled.y + 44.0;
    let bar_w = oled.w - 12.0;
    let num_segs = 18_usize;
    let gap = 1.0_f32;
    let seg_w = ((bar_w - (num_segs as f32 - 1.0) * gap) / (num_segs as f32)).max(1.0);
    let peak_prop = state.meter.peak_l.max(state.meter.peak_r).clamp(0.0, 1.0);
    for i in 0..num_segs {
        let seg_prop = (i + 1) as f32 / (num_segs as f32);
        let lit = seg_prop <= peak_prop && peak_prop > 0.01;
        let seg_color = if seg_prop <= 0.60 {
            if lit {
                shell::STATE_OK
            } else {
                shell::BG_PANEL
            }
        } else if seg_prop <= 0.84 {
            if lit {
                shell::STATE_WARN
            } else {
                shell::BG_PANEL
            }
        } else if lit {
            shell::STATE_ALARM
        } else {
            shell::BG_PANEL
        };
        fill.set_color(to_skia_color(seg_color));
        canvas.draw_rect(
            Rect::from_xywh(bar_x + (i as f32) * (seg_w + gap), bar_y, seg_w, 5.5),
            fill,
        );
    }

    let in_rect = RectPx::new(oled.x + 6.0, oled.y + 51.0, oled.w - 12.0, 11.0);
    let in_text = if is_unassigned {
        "Click source above".to_string()
    } else if state.pre_gain_dbfs <= -80.0 {
        "IN: -inf dBFS".to_string()
    } else {
        format!("IN: {:+.1} dBFS", state.pre_gain_dbfs)
    };
    let font_in = make_font(&tf.mono_regular, if is_unassigned { 7.0 } else { 7.5 });
    text_paint.set_color(to_skia_color(if is_unassigned {
        shell::TEXT_DISABLED
    } else {
        shell::TEXT_SECONDARY
    }));
    draw_text_in_rect(
        canvas,
        &in_text,
        in_rect,
        &font_in,
        text_paint,
        TextAlign::Center,
    );

    // Row 4: Active-only processing chips (GAIN | EQ | DYN)
    let chip_y = oled.y + 64.0;
    let chip_h = 13.0;
    let chip_gap = 3.0;
    let chip_w = (oled.w - 12.0 - chip_gap * 2.0) / 3.0;
    let chip_font = make_font(&tf.mono_bold, 7.5);
    let gain_on = state.gain_db.abs() > 0.05;
    let chips = [
        ("GAIN", gain_on, shell::ACCENT),
        ("EQ", state.eq_active, shell::STATE_INFO),
        ("DYN", state.dyn_active, shell::STATE_OK),
    ];
    for (idx, (lbl, active, col)) in chips.iter().enumerate() {
        let cr = RectPx::new(
            oled.x + 6.0 + (idx as f32) * (chip_w + chip_gap),
            chip_y,
            chip_w,
            chip_h,
        );
        fill.set_color(to_skia_color(if *active {
            shell::BG_RAISED
        } else {
            shell::BG_PANEL
        }));
        canvas.draw_rrect(RRect::new_rect_xy(cr.to_skia(), 2.0, 2.0), fill);
        stroke.set_stroke_width(0.8);
        stroke.set_color(to_skia_color(if *active { *col } else { shell::LINE }));
        canvas.draw_rrect(RRect::new_rect_xy(cr.to_skia(), 2.0, 2.0), stroke);
        text_paint.set_color(to_skia_color(if *active {
            *col
        } else {
            shell::TEXT_DISABLED
        }));
        draw_text_in_rect(canvas, lbl, cr, &chip_font, text_paint, TextAlign::Center);
    }
}

#[allow(clippy::too_many_arguments)]
fn draw_gain_knob(
    canvas: &Canvas,
    bounds: RectPx,
    gain_db: f32,
    assets: &crate::strip_assets::StripSkiaAssets,
    sampling: SamplingOptions,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
    img_paint: &mut Paint,
) {
    let tf = embedded_typefaces();
    let knob_diameter = 36.0_f32;
    let knob_radius = knob_diameter * 0.5;

    // 1. Top row: GAIN label left + dark numeric pill right
    let top_row = RectPx::new(bounds.x, bounds.y, bounds.w, 14.0);
    let label_font = make_font(&tf.system_bold, juce_font_px(9.5));
    text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
    draw_text_in_rect(
        canvas,
        "GAIN",
        RectPx::new(top_row.x, top_row.y, 40.0, top_row.h),
        &label_font,
        text_paint,
        TextAlign::Left(0.0),
    );

    let pill = RectPx::new(top_row.right() - 46.0, top_row.y + 0.5, 46.0, 13.0);
    fill.set_color(c(0xFF12_1418));
    canvas.draw_rrect(RRect::new_rect_xy(pill.to_skia(), 2.5, 2.5), fill);
    stroke.set_stroke_width(0.8);
    stroke.set_color(c(0xFF30_343C));
    canvas.draw_rrect(RRect::new_rect_xy(pill.to_skia(), 2.5, 2.5), stroke);

    let rounded = if gain_db.abs() < 0.05 { 0.0 } else { gain_db };
    let val_str = if rounded > 0.0 {
        format!("+{rounded:.1} dB")
    } else {
        format!("{rounded:.1} dB")
    };
    let pill_font = make_font(&tf.system_bold, juce_font_px(9.0));
    text_paint.set_color(to_skia_color(metal::ACCENT_AMBER));
    draw_text_in_rect(
        canvas,
        &val_str,
        pill,
        &pill_font,
        text_paint,
        TextAlign::Center,
    );

    // 2. Surrounding 21 dot ring & -20 / +20 scale (DSDKnob.cpp removes top 14px before cy = y + 22 -> y + 36)
    let cx = bounds.x + bounds.w * 0.40;
    let cy = bounds.y + 36.0;
    let dot_radius = knob_radius + 5.0;
    let max_angle = PI * 0.75;
    fill.set_color(to_skia_color(metal::TEXT_PRIMARY));
    for i in 0..21 {
        let t = (i as f32) / 20.0;
        let a = -max_angle + t * (2.0 * max_angle);
        let dx = cx + dot_radius * a.sin();
        let dy = cy - dot_radius * a.cos();
        let r = if i == 10 {
            1.7
        } else if i == 3 || i == 17 {
            1.4
        } else {
            0.85
        };
        canvas.draw_circle((dx, dy), r, fill);
    }

    let scale_font = make_font(&tf.system_regular, juce_font_px(8.0));
    text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
    draw_text_in_rect(
        canvas,
        "-20",
        RectPx::new(
            (cx - dot_radius - 15.0).floor(),
            (cy + 8.0).floor(),
            18.0,
            10.0,
        ),
        &scale_font,
        text_paint,
        TextAlign::Center,
    );
    draw_text_in_rect(
        canvas,
        "+20",
        RectPx::new(
            (cx + dot_radius - 3.0).floor(),
            (cy + 8.0).floor(),
            18.0,
            10.0,
        ),
        &scale_font,
        text_paint,
        TextAlign::Center,
    );

    // 3. Knob.png rotated around (cx, cy) + crisp white pointer line
    let clamped = gain_db.clamp(MIN_GAIN_DB, MAX_GAIN_DB);
    let rot_angle = (clamped / MAX_GAIN_DB) * max_angle;
    draw_knob_cap(
        canvas,
        cx,
        cy,
        knob_diameter,
        knob_radius,
        rot_angle,
        assets,
        sampling,
        stroke,
        img_paint,
    );
}

#[allow(clippy::too_many_arguments)]
fn draw_pan_knob(
    canvas: &Canvas,
    bounds: RectPx,
    pan: f32,
    assets: &crate::strip_assets::StripSkiaAssets,
    sampling: SamplingOptions,
    fill: &mut Paint,
    text_paint: &mut Paint,
    img_paint: &mut Paint,
) {
    let tf = embedded_typefaces();
    let knob_diameter = 36.0_f32;
    let knob_radius = knob_diameter * 0.5;
    let cx = bounds.center_x();
    let cy = bounds.y + 20.0;

    let label_area = RectPx::new(bounds.x, bounds.bottom() - 12.0, bounds.w, 12.0);
    let label_font = make_font(&tf.system_bold, juce_font_px(9.5));
    text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
    draw_text_in_rect(
        canvas,
        "PAN",
        label_area,
        &label_font,
        text_paint,
        TextAlign::Center,
    );

    let dot_radius = knob_radius + 5.0;
    let max_angle = PI * 0.75;
    fill.set_color(to_skia_color(metal::TEXT_PRIMARY));
    for i in 0..21 {
        let t = (i as f32) / 20.0;
        let a = -max_angle + t * (2.0 * max_angle);
        let dx = cx + dot_radius * a.sin();
        let dy = cy - dot_radius * a.cos();
        let r = if i == 10 {
            1.7
        } else if i == 3 || i == 17 {
            1.4
        } else {
            0.85
        };
        canvas.draw_circle((dx, dy), r, fill);
    }

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    let rot_angle = pan.clamp(-1.0, 1.0) * max_angle;
    draw_knob_cap(
        canvas,
        cx,
        cy,
        knob_diameter,
        knob_radius,
        rot_angle,
        assets,
        sampling,
        &mut stroke,
        img_paint,
    );
}

#[allow(clippy::too_many_arguments)]
fn draw_knob_cap(
    canvas: &Canvas,
    cx: f32,
    cy: f32,
    diameter: f32,
    radius: f32,
    rot_angle: f32,
    assets: &crate::strip_assets::StripSkiaAssets,
    sampling: SamplingOptions,
    stroke: &mut Paint,
    img_paint: &mut Paint,
) {
    canvas.save();
    canvas.translate((cx, cy));
    canvas.rotate(rot_angle.to_degrees(), None);
    let dst = Rect::from_xywh(-radius, -radius, diameter, diameter);
    canvas.draw_image_rect_with_sampling_options(&assets.knob, None, dst, sampling, img_paint);
    canvas.restore();

    let n_start = radius * 0.42;
    let n_end = radius * 0.90;
    let sin_a = rot_angle.sin();
    let cos_a = rot_angle.cos();
    stroke.set_stroke_width(1.8);
    stroke.set_color(Color::WHITE);
    canvas.draw_line(
        (cx + n_start * sin_a, cy - n_start * cos_a),
        (cx + n_end * sin_a, cy - n_end * cos_a),
        stroke,
    );
}

fn draw_rect_asset_button(
    canvas: &Canvas,
    bounds: RectPx,
    img: &vizia::vg::Image,
    toggled: bool,
    sampling: SamplingOptions,
    stroke: &mut Paint,
    img_paint: &mut Paint,
) {
    let mut target_w = bounds.w;
    let mut target_h = target_w / 2.25;
    if target_h > bounds.h {
        target_h = bounds.h;
        target_w = target_h * 2.25;
    }
    let btn_rect = RectPx::new(
        bounds.center_x() - target_w * 0.5,
        bounds.center_y() - target_h * 0.5,
        target_w,
        target_h,
    );
    canvas.draw_image_rect_with_sampling_options(
        img,
        None,
        btn_rect.to_skia(),
        sampling,
        img_paint,
    );
    if toggled {
        stroke.set_stroke_width(1.5);
        stroke.set_color(to_skia_color(metal::ACCENT_AMBER));
        canvas.draw_rrect(
            RRect::new_rect_xy(btn_rect.reduced(0.5, 0.5).to_skia(), 3.0, 3.0),
            stroke,
        );
    }
}

#[allow(clippy::too_many_arguments)]
fn draw_square_asset_button(
    canvas: &Canvas,
    bounds: RectPx,
    label: &str,
    label_above: bool,
    toggled: bool,
    is_pad: bool,
    assets: &crate::strip_assets::StripSkiaAssets,
    sampling: SamplingOptions,
    text_paint: &mut Paint,
    img_paint: &mut Paint,
) {
    let tf = embedded_typefaces();
    let (label_area, rem) = if label_above {
        (
            RectPx::new(bounds.x, bounds.y, bounds.w, 12.0),
            RectPx::new(bounds.x, bounds.y + 12.0, bounds.w, bounds.h - 12.0),
        )
    } else {
        (
            RectPx::new(bounds.x, bounds.bottom() - 12.0, bounds.w, 12.0),
            RectPx::new(bounds.x, bounds.y, bounds.w, bounds.h - 12.0),
        )
    };

    let side = rem.w.min(rem.h);
    let btn_rect = RectPx::new(
        rem.center_x() - side * 0.5,
        rem.y + (rem.h - side) * 0.5,
        side,
        side,
    );
    let img = if toggled {
        &assets.on_btn
    } else {
        &assets.off_btn
    };
    canvas.draw_image_rect_with_sampling_options(
        img,
        None,
        btn_rect.to_skia(),
        sampling,
        img_paint,
    );

    text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
    if is_pad {
        let btn_cx = btn_rect.center_x();
        let f_pad = make_font(&tf.system_bold, juce_font_px(8.5));
        let f_sub = make_font(&tf.system_regular, juce_font_px(6.0));
        draw_text_in_rect(
            canvas,
            "PAD",
            RectPx::new(
                (btn_cx - 18.0).floor(),
                label_area.y.floor(),
                24.0,
                label_area.h,
            ),
            &f_pad,
            text_paint,
            TextAlign::Center,
        );
        draw_text_in_rect(
            canvas,
            "-20dB",
            RectPx::new(
                (btn_cx + 5.0).floor(),
                (label_area.y + 1.0).floor(),
                20.0,
                label_area.h,
            ),
            &f_sub,
            text_paint,
            TextAlign::Left(0.0),
        );
    } else {
        let f = make_font(
            &tf.system_bold,
            juce_font_px(if label_above { 10.0 } else { 9.0 }),
        );
        draw_text_in_rect(canvas, label, label_area, &f, text_paint, TextAlign::Center);
    }
}

#[allow(clippy::too_many_arguments)]
fn draw_hardware_fader(
    canvas: &Canvas,
    layout: &ComputedStripLayout,
    fader_db: f32,
    assets: &crate::strip_assets::StripSkiaAssets,
    sampling: SamplingOptions,
    fill: &mut Paint,
    stroke: &mut Paint,
    text_paint: &mut Paint,
    img_paint: &mut Paint,
) {
    let tf = embedded_typefaces();
    let geom = strip_geometry();
    let track = layout.fader_track;
    let cx = layout.track_center_x;

    // 1. Allen hex-socket screws at top and bottom of fader track
    let screw_r = 4.5_f32;
    let mut draw_screw = |sy: f32| {
        fill.set_shader(None);
        fill.set_color(Color::from_argb(64, 0, 0, 0));
        canvas.draw_circle((cx, sy + 1.0), screw_r, fill);

        let grad_rad = (4.0_f32 * 4.0 + 4.0 * 4.0).sqrt();
        let grad_colors = [Color4f::from(c(0xFFC8_CCD4)), Color4f::from(c(0xFF70_747E))];
        let grad = Gradient::new(
            Colors::new(&grad_colors, None, TileMode::Clamp, None),
            Interpolation::default(),
        );
        if let Some(sh) = shaders::radial_gradient(((cx - 2.0, sy - 2.0), grad_rad), &grad, None) {
            fill.set_shader(sh);
        } else {
            fill.set_color(c(0xFF9C_A0AA));
        }
        canvas.draw_circle((cx, sy), screw_r, fill);
        fill.set_shader(None);

        stroke.set_stroke_width(0.8);
        stroke.set_color(c(0xFF4A_4D55));
        canvas.draw_circle((cx, sy), screw_r, stroke);

        let hex_r = 2.0_f32;
        let mut hex = PathBuilder::new();
        for i in 0..6 {
            let a = (i as f32) * (PI * 2.0 / 6.0);
            let hx = cx + hex_r * a.cos();
            let hy = sy + hex_r * a.sin();
            if i == 0 {
                hex.move_to((hx, hy));
            } else {
                hex.line_to((hx, hy));
            }
        }
        hex.close();
        fill.set_color(c(0xFF1E_2024));
        canvas.draw_path(&hex.detach(), fill);
    };

    if layout.top_screw_y >= layout.fader.y + 4.0 {
        draw_screw(layout.top_screw_y);
    }
    if layout.bot_screw_y <= layout.fader.bottom() - 4.0 {
        draw_screw(layout.bot_screw_y);
    }

    // 2. Dual-sided precision tick mark scale + left numbers (FaderComponent::paint)
    let font_regular = make_font(&tf.system_regular, juce_font_px(8.0));
    let font_unity = make_font(&tf.system_bold, juce_font_px(8.5));
    for mark in &geom.fader_marks {
        let y = track.bottom() - mark.norm * track.h;
        if y < track.y - 2.0 || y > track.bottom() + 2.0 {
            continue;
        }
        let is_unity = mark.db.abs() < 0.01;
        let is_minus5 = (mark.db + 5.0).abs() < 0.01;
        fill.set_color(to_skia_color(metal::TEXT_PRIMARY));
        if is_minus5 {
            canvas.draw_rect(Rect::from_xywh(cx - 18.0, y - 0.5, 2.0, 1.0), fill);
            canvas.draw_rect(Rect::from_xywh(cx - 14.0, y - 0.5, 2.0, 1.0), fill);
            canvas.draw_rect(Rect::from_xywh(cx + 16.0, y - 0.5, 2.0, 1.0), fill);
        } else {
            let h = if is_unity { 1.4 } else { 1.0 };
            let dy = if is_unity { 0.7 } else { 0.5 };
            let lw = if is_unity { 7.0 } else { 5.0 };
            let lx = cx - 18.0 - if is_unity { 2.0 } else { 0.0 };
            canvas.draw_rect(Rect::from_xywh(lx, y - dy, lw, h), fill);
            canvas.draw_rect(Rect::from_xywh(cx + 16.0, y - dy, lw, h), fill);
        }

        text_paint.set_color(to_skia_color(metal::TEXT_PRIMARY));
        draw_text_in_rect(
            canvas,
            &mark.label,
            RectPx::new((cx - 48.0).floor(), (y - 6.0).floor(), 26.0, 12.0),
            if is_unity { &font_unity } else { &font_regular },
            text_paint,
            TextAlign::Right(0.0),
        );
    }

    // 3. Recessed track slot + silver hairline (DSDLookAndFeel::drawLinearSlider)
    fill.set_color(c(0xFF14_161A));
    canvas.draw_rrect(
        RRect::new_rect_xy(
            Rect::from_xywh(track.x - 0.5, track.y - 1.0, track.w + 1.0, track.h + 2.0),
            2.0,
            2.0,
        ),
        fill,
    );
    fill.set_color(c(0xFF22_252C));
    canvas.draw_rrect(RRect::new_rect_xy(track.to_skia(), 1.5, 1.5), fill);
    fill.set_color(c(0xFF55_5963));
    canvas.draw_rect(
        Rect::from_xywh(cx.floor(), track.y + 1.0, 1.0, (track.h - 2.0).max(0.0)),
        fill,
    );

    // 4. Fader.png thumb (25x52, integer dst coords matching JUCE `drawImage`)
    let norm = fader_db_to_taper_norm(fader_db);
    let slider_pos = track.bottom() - norm * track.h;
    let cap_w = 25.0_f32;
    let cap_h = 52.0_f32;
    let cap_x = (cx - cap_w * 0.5).trunc();
    let cap_y = (slider_pos - cap_h * 0.5).trunc();
    let cap_dst = Rect::from_xywh(cap_x, cap_y, cap_w, cap_h);
    canvas.draw_image_rect_with_sampling_options(
        &assets.fader,
        Some((
            &Rect::from_xywh(
                0.0,
                0.0,
                assets.fader.width() as f32,
                assets.fader.height() as f32,
            ),
            SrcRectConstraint::Fast,
        )),
        cap_dst,
        sampling,
        img_paint,
    );
}

pub fn render_strip_snapshot_png(
    path: &std::path::Path,
    state: StripWidgetState,
    scale: f64,
) -> Result<crate::snapshot::SnapshotResult, String> {
    let strip_rc = Rc::new(RefCell::new(state));
    crate::snapshot::render_offscreen_snapshot_png(path, 118, 640, scale, move |cx| {
        ConsoleStripView::new(cx, strip_rc)
            .width(Pixels(118.0))
            .height(Pixels(640.0));
    })
}

/// Generates side-by-side JUCE baseline vs Rust channel strip crops (plus active live TX2
/// display-panel preview) under `out_dir`, returning measured masked SSIM per scale.
pub fn export_strip_comparison_gallery(
    out_dir: &std::path::Path,
    baselines_dir: &std::path::Path,
) -> Result<Vec<(String, f64)>, String> {
    use image::{GenericImage, Rgba, RgbaImage};

    std::fs::create_dir_all(out_dir).map_err(|e| format!("create_dir_all: {e}"))?;
    let tmp_dir = out_dir.join(".tmp_render");
    let _ = std::fs::remove_dir_all(&tmp_dir);
    std::fs::create_dir_all(&tmp_dir).map_err(|e| format!("create_dir_all tmp: {e}"))?;

    let dumped = strip_geometry();
    let oled = dumped.rect("oled_panel");
    let bg_rgba = Rgba([shell::BG_BASE.r, shell::BG_BASE.g, shell::BG_BASE.b, 255]);

    let live_state = StripWidgetState {
        channel_number: 1,
        name: "Lead Mic".to_string(),
        source_label: "Main Mic 1".to_string(),
        gain_db: 4.5,
        fader_db: -2.5,
        pan: 0.0,
        vst_count: 2,
        direct_monitor: false,
        muted: false,
        phase_invert: false,
        mono: false,
        solo: false,
        hpf: true,
        pad: false,
        on: true,
        eq_active: true,
        dyn_active: true,
        pre_gain_dbfs: -11.2,
        clipped: false,
        meter: MeterState::from_db(-11.2, -12.3),
    };

    let live_2x_path = tmp_dir.join("rust_live_2.0.png");
    render_strip_snapshot_png(&live_2x_path, live_state, 2.0)?;
    let live_2x = image::open(&live_2x_path)
        .map_err(|e| format!("open live 2x: {e}"))?
        .to_rgba8();

    let mut report = Vec::new();
    for (scale_dir, tag, scale) in [
        ("scale_1.0", "1.0x", 1.0_f64),
        ("scale_1.5", "1.5x", 1.5_f64),
        ("scale_2.0", "2.0x", 2.0_f64),
    ] {
        let juce_path = baselines_dir.join(scale_dir).join("channel_strip.png");
        let rust_path = tmp_dir.join(format!("rust_{scale_dir}.png"));
        render_strip_snapshot_png(&rust_path, StripWidgetState::legacy_baseline(), scale)?;

        let exclude = (
            (oled.x * (scale as f32)).floor().max(0.0) as u32,
            (oled.y * (scale as f32)).floor().max(0.0) as u32,
            (oled.w * (scale as f32)).ceil() as u32,
            (oled.h * (scale as f32)).ceil() as u32,
        );
        let ssim = crate::snapshot::compute_masked_png_ssim(&juce_path, &rust_path, Some(exclude))?;
        report.push((scale_dir.to_string(), ssim));

        let juce_img = image::open(&juce_path)
            .map_err(|e| format!("open juce {scale_dir}: {e}"))?
            .to_rgba8();
        let rust_img = image::open(&rust_path)
            .map_err(|e| format!("open rust {scale_dir}: {e}"))?
            .to_rgba8();

        let gap = ((8.0 * scale).round() as u32).max(4);
        let (w, h) = juce_img.dimensions();
        let include_live = (scale - 2.0).abs() < 0.01;
        let cols = if include_live { 3 } else { 2 };
        let total_w = w * cols + gap * (cols + 1);
        let total_h = h + gap * 2;
        let mut sheet = RgbaImage::from_pixel(total_w, total_h, bg_rgba);
        sheet
            .copy_from(&juce_img, gap, gap)
            .map_err(|e| format!("copy juce: {e}"))?;
        sheet
            .copy_from(&rust_img, gap * 2 + w, gap)
            .map_err(|e| format!("copy rust: {e}"))?;
        if include_live {
            sheet
                .copy_from(&live_2x, gap * 3 + w * 2, gap)
                .map_err(|e| format!("copy live: {e}"))?;

            // Top display-panel before/after close-up crop at 2.0x (input selector + display panel + top of GAIN)
            let crop_h = 260.min(h);
            let mut panel_sheet = RgbaImage::from_pixel(w * 3 + gap * 4, crop_h + gap * 2, bg_rgba);
            for (idx, src) in [&juce_img, &rust_img, &live_2x].iter().enumerate() {
                let x_off = gap + (idx as u32) * (w + gap);
                let crop = image::imageops::crop_imm(*src, 0, 0, w, crop_h).to_image();
                panel_sheet
                    .copy_from(&crop, x_off, gap)
                    .map_err(|e| format!("copy crop: {e}"))?;
            }
            panel_sheet
                .save(out_dir.join("display_panel_before_after_2x.png"))
                .map_err(|e| format!("save display_panel_before_after_2x: {e}"))?;
        }

        sheet
            .save(out_dir.join(format!("side_by_side_{tag}.png")))
            .map_err(|e| format!("save side_by_side_{tag}: {e}"))?;
    }

    let _ = std::fs::remove_dir_all(&tmp_dir);
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::snapshot::compute_masked_png_ssim;
    use std::path::PathBuf;

    #[test]
    fn fader_db_roundtrips_with_clamping() {
        for db in [-60.0_f32, -18.0, -6.0, 0.0, 6.0, 12.0] {
            let norm = fader_db_to_norm(db);
            let round = norm_to_fader_db(norm);
            assert!((db - round).abs() < 1e-4, "expected {db}, got {round}");
        }
        assert_eq!(fader_db_to_norm(-100.0), 0.0);
        assert_eq!(fader_db_to_norm(40.0), 1.0);
    }

    #[test]
    fn strip_geometry_matches_dumped_toml_within_one_px() {
        let dumped = strip_geometry();
        let layout = ComputedStripLayout::from_logical_size(dumped.width, dumped.height);
        for (name, actual) in layout.named_rects() {
            let expected = dumped.rect(name);
            let dx = (actual.x - expected.x).abs();
            let dy = (actual.y - expected.y).abs();
            let dw = (actual.w - expected.w).abs();
            let dh = (actual.h - expected.h).abs();
            assert!(
                dx <= 1.0 && dy <= 1.0 && dw <= 1.0 && dh <= 1.0,
                "geometry mismatch for '{name}': actual={actual:?}, expected={expected:?}"
            );
        }
    }

    #[test]
    fn gui_4_rust_strip_matches_v1_2_baselines_excluding_oled_panel() {
        let repo_root = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("..");
        let tmp_dir = std::env::temp_dir().join("dsd_m5_05_gui4");
        let _ = std::fs::remove_dir_all(&tmp_dir);
        std::fs::create_dir_all(&tmp_dir).unwrap();

        let dumped = strip_geometry();
        let oled = dumped.rect("oled_panel");
        let mut failures = Vec::new();

        for (scale_dir, scale) in [
            ("scale_1.0", 1.0_f64),
            ("scale_1.5", 1.5_f64),
            ("scale_2.0", 2.0_f64),
        ] {
            let baseline = repo_root
                .join("Tests")
                .join("ui-baselines")
                .join("v1.2")
                .join(scale_dir)
                .join("channel_strip.png");
            assert!(baseline.exists(), "missing baseline {}", baseline.display());

            let out_png = tmp_dir.join(format!("rust_{scale_dir}.png"));
            render_strip_snapshot_png(&out_png, StripWidgetState::legacy_baseline(), scale)
                .expect("render rust channel strip");

            let exclude = (
                (oled.x * (scale as f32)).floor().max(0.0) as u32,
                (oled.y * (scale as f32)).floor().max(0.0) as u32,
                (oled.w * (scale as f32)).ceil() as u32,
                (oled.h * (scale as f32)).ceil() as u32,
            );

            let ssim = compute_masked_png_ssim(&baseline, &out_png, Some(exclude))
                .expect("compute masked SSIM");
            eprintln!("G-UI-4 [{scale_dir}] SSIM (excluding oled_panel) = {ssim:.6}");
            if ssim < 0.99 {
                failures.push(format!(
                    "{scale_dir}: SSIM={ssim:.6} < 0.99 ('{}' vs '{}')",
                    baseline.display(),
                    out_png.display()
                ));
            }
        }

        assert!(
            failures.is_empty(),
            "G-UI-4 FAILED:\n{}",
            failures.join("\n")
        );
        let _ = std::fs::remove_dir_all(&tmp_dir);
    }
}
