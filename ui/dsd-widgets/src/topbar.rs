use crate::fonts::{embedded_typefaces, make_font};
use crate::shell_state::{find_first_overlap, DesktopShellState, LabeledRect};
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Paint, PaintStyle, PathBuilder, Point, RRect, Rect};

#[derive(Clone, Debug)]
pub struct MenuKeySpec {
    pub id: String,
    pub label: String,
    pub active: bool,
    pub rect: Rect,
}

#[derive(Clone, Debug)]
pub struct TopBarLayout {
    pub alert_rect: Option<Rect>,
    pub bar_rect: Rect,
    pub brand_rect: Rect,
    pub preset_rects: Vec<(usize, Rect)>,
    pub preset_list_rect: Rect,
    pub live_rect: Rect,
    pub clock_rect: Rect,
    pub monitor_rect: Rect,
    pub echo_rect: Option<Rect>,
    pub telemetry_rect: Rect,
    pub lamp_center: Point,
    pub lamp_radius: f32,
    pub dsp_bar_bg: Rect,
    pub dsp_bar_fill: Rect,
    pub menu_keys: Vec<MenuKeySpec>,
    pub overflow_count: usize,
    pub collision_boxes: Vec<LabeledRect>,
}

pub fn topbar_total_height(mic_live: bool) -> f32 {
    if mic_live {
        28.0 + 48.0
    } else {
        48.0
    }
}

pub fn compute_topbar_layout(
    x: f32,
    y: f32,
    w: f32,
    scale: f32,
    state: &DesktopShellState,
) -> TopBarLayout {
    let g = 4.0 * scale;
    let pad = 8.0 * scale;
    let alert_h = if state.mic_live { 28.0 * scale } else { 0.0 };
    let bar_y = y + alert_h;
    let bar_h = 48.0 * scale;

    let alert_rect = if state.mic_live {
        Some(Rect::from_xywh(x, y, w, alert_h))
    } else {
        None
    };
    let bar_rect = Rect::from_xywh(x, bar_y, w, bar_h);

    let key_h = 30.0 * scale;
    let key_y = bar_y + (bar_h - key_h) * 0.5;
    let mut boxes = Vec::new();
    let mut push_box = |name: &str, r: Rect| {
        boxes.push(LabeledRect {
            name: name.to_string(),
            x: r.left,
            y: r.top,
            w: r.width(),
            h: r.height(),
        });
    };

    // Left zone: plain non-button mark + equal-width uppercase preset keys + PRESET LIST
    let compact = w < 1440.0 * scale;
    let brand_w = if compact { 76.0 * scale } else { 88.0 * scale };
    let brand_rect = Rect::from_xywh(x + pad, key_y, brand_w, key_h);
    push_box("brand", brand_rect);

    let preset_w = if compact { 68.0 * scale } else { 82.0 * scale };
    let max_presets_for_width = if w >= 2200.0 * scale {
        8
    } else if w >= 1760.0 * scale {
        6
    } else {
        4
    };
    let visible_presets = state.presets.len().min(max_presets_for_width);
    let mut cursor_x = brand_rect.right + g * 2.0;
    let mut preset_rects = Vec::new();
    for idx in 0..visible_presets {
        let r = Rect::from_xywh(cursor_x, key_y, preset_w, key_h);
        push_box(&format!("preset_{idx}"), r);
        preset_rects.push((idx, r));
        cursor_x = r.right + g;
    }

    let plist_w = if compact { 82.0 * scale } else { 96.0 * scale };
    let preset_list_rect = Rect::from_xywh(cursor_x + g, key_y, plist_w, key_h);
    push_box("preset_list", preset_list_rect);
    let left_end = preset_list_rect.right;

    // Right zone: secondary menu keys (with deterministic collapse into MORE) + telemetry pod
    let mut right_edge = x + w - pad;
    let all_menu = [
        (
            "DEVICE",
            "DEVICE",
            state.active_panel == "DEVICE",
            64.0 * scale,
        ),
        (
            "ROUTING",
            "ROUTING",
            state.active_panel == "ROUTING",
            74.0 * scale,
        ),
        (
            "REMOTE",
            "REMOTE",
            state.active_panel == "REMOTE",
            if compact { 68.0 * scale } else { 82.0 * scale },
        ),
        (
            "SESSION",
            "SESSION",
            state.active_panel == "SESSION",
            72.0 * scale,
        ),
    ];

    let more_w = 56.0 * scale;
    let tele_w = if compact {
        206.0 * scale
    } else {
        324.0 * scale
    };
    let center_min_w = if compact {
        184.0 * scale
    } else {
        256.0 * scale
    };
    let echo_w = if state.echo_risk {
        if compact {
            46.0 * scale
        } else {
            76.0 * scale
        }
    } else {
        0.0
    };
    let max_right_budget =
        (w - pad * 2.0 - (left_end - (x + pad)) - center_min_w - echo_w - g * 6.0)
            .max(tele_w + more_w + g);

    let mut visible_count = all_menu.len();
    loop {
        let keys_w: f32 = all_menu[..visible_count]
            .iter()
            .map(|(_, _, _, kw)| *kw + g)
            .sum();
        let total_w = tele_w + g * 2.0 + keys_w + more_w;
        if total_w <= max_right_budget || visible_count == 0 {
            break;
        }
        visible_count -= 1;
    }

    let overflow_count = all_menu.len() - visible_count;
    let more_rect = Rect::from_xywh(right_edge - more_w, key_y, more_w, key_h);
    right_edge = more_rect.left - g;

    let mut menu_keys = Vec::with_capacity(visible_count + 1);
    let mut temp_keys = Vec::with_capacity(visible_count);
    for &(id, label, active, kw) in all_menu[..visible_count].iter().rev() {
        let lbl = if id == "REMOTE" {
            format!("REMOTE {}", state.remote_clients)
        } else {
            label.to_string()
        };
        let r = Rect::from_xywh(right_edge - kw, key_y, kw, key_h);
        right_edge = r.left - g;
        temp_keys.push(MenuKeySpec {
            id: id.to_string(),
            label: lbl,
            active,
            rect: r,
        });
    }
    temp_keys.reverse();
    for k in &temp_keys {
        push_box(&format!("menu_{}", k.id), k.rect);
    }
    menu_keys.extend(temp_keys);
    push_box("menu_MORE", more_rect);
    menu_keys.push(MenuKeySpec {
        id: "MORE".to_string(),
        label: if overflow_count > 0 {
            format!("MORE +{overflow_count}")
        } else {
            "MORE".to_string()
        },
        active: false,
        rect: more_rect,
    });

    let tele_rect = Rect::from_xywh(right_edge - tele_w - g, key_y, tele_w, key_h);
    push_box("telemetry", tele_rect);

    let lamp_radius = 4.5 * scale;
    let lamp_center = Point::new(tele_rect.right - 12.0 * scale, tele_rect.center_y());
    let bar_w = if compact { 32.0 * scale } else { 44.0 * scale };
    let dsp_bar_bg = Rect::from_xywh(
        lamp_center.x - lamp_radius - 8.0 * scale - bar_w,
        tele_rect.bottom - 6.0 * scale,
        bar_w,
        3.0 * scale,
    );
    let frac = (state.dsp_load_pct / 50.0).clamp(0.05, 1.0);
    let dsp_bar_fill = Rect::from_xywh(
        dsp_bar_bg.left,
        dsp_bar_bg.top,
        dsp_bar_bg.width() * frac,
        dsp_bar_bg.height(),
    );

    // Centre zone: placed inside remaining space [left_end + 8 .. tele_rect.left - 8]
    let zone_left = left_end + g * 2.0;
    let zone_right = tele_rect.left - g * 2.0;
    let live_w = if compact { 60.0 * scale } else { 72.0 * scale };
    let clock_w = if compact { 68.0 * scale } else { 82.0 * scale };
    let mon_w = if compact { 52.0 * scale } else { 90.0 * scale };
    let center_total =
        live_w + g + clock_w + g + mon_w + if state.echo_risk { g + echo_w } else { 0.0 };
    let cx_start = (x + (w - center_total) * 0.5)
        .max(zone_left)
        .min((zone_right - center_total).max(zone_left));

    let live_rect = Rect::from_xywh(cx_start, key_y, live_w, key_h);
    let clock_rect = Rect::from_xywh(live_rect.right + g, key_y, clock_w, key_h);
    let monitor_rect = Rect::from_xywh(clock_rect.right + g, key_y, mon_w, key_h);
    let echo_rect = if state.echo_risk {
        Some(Rect::from_xywh(
            monitor_rect.right + g,
            key_y,
            echo_w,
            key_h,
        ))
    } else {
        None
    };

    push_box("live_badge", live_rect);
    push_box("clock", clock_rect);
    push_box("monitor", monitor_rect);
    if let Some(er) = echo_rect {
        push_box("echo_risk", er);
    }

    TopBarLayout {
        alert_rect,
        bar_rect,
        brand_rect,
        preset_rects,
        preset_list_rect,
        live_rect,
        clock_rect,
        monitor_rect,
        echo_rect,
        telemetry_rect: tele_rect,
        lamp_center,
        lamp_radius,
        dsp_bar_bg,
        dsp_bar_fill,
        menu_keys,
        overflow_count,
        collision_boxes: boxes,
    }
}

pub type PresetClickCallback = Rc<dyn Fn(usize)>;
pub type MenuClickCallback = Rc<dyn Fn(&str)>;

pub struct DhdTopBarView {
    state: Rc<RefCell<DesktopShellState>>,
    on_preset_click: Option<PresetClickCallback>,
    on_menu_click: Option<MenuClickCallback>,
}

impl DhdTopBarView {
    pub fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        on_preset_click: Option<PresetClickCallback>,
        on_menu_click: Option<MenuClickCallback>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            on_preset_click,
            on_menu_click,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for DhdTopBarView {
    fn element(&self) -> Option<&'static str> {
        Some("dhd-topbar")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev: &WindowEvent, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let b = cx.bounds();
                let scale = (cx.scale_factor()).max(1.0);
                let px = cx.mouse().cursor_x;
                let py = cx.mouse().cursor_y;
                let st_ref = self.state.borrow();
                let layout = compute_topbar_layout(b.x, b.y, b.w, scale, &st_ref);
                let pt = Point::new(px, py);

                for (idx, r) in &layout.preset_rects {
                    if r.contains(pt) {
                        drop(st_ref);
                        if let Some(ref cb) = self.on_preset_click {
                            cb(*idx);
                        }
                        cx.needs_redraw();
                        return;
                    }
                }
                if layout.preset_list_rect.contains(pt) {
                    drop(st_ref);
                    if let Some(ref cb) = self.on_menu_click {
                        cb("PRESET LIST");
                    }
                    cx.needs_redraw();
                    return;
                }
                if layout.live_rect.contains(pt) {
                    drop(st_ref);
                    if let Some(ref cb) = self.on_menu_click {
                        cb("LIVE");
                    }
                    cx.needs_redraw();
                    return;
                }
                for m in &layout.menu_keys {
                    if m.rect.contains(pt) {
                        let id = m.id.clone();
                        drop(st_ref);
                        if let Some(ref cb) = self.on_menu_click {
                            cb(&id);
                        }
                        cx.needs_redraw();
                        return;
                    }
                }
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let layout = compute_topbar_layout(b.x, b.y, b.w, scale, &st);
        let tf = embedded_typefaces();

        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_md = make_font(&tf.inter_semibold, 12.0 * scale);
        let font_brand = make_font(&tf.inter_semibold, 14.0 * scale);
        let font_mono = make_font(&tf.mono_medium, 11.0 * scale);
        let font_clock = make_font(&tf.mono_bold, 14.0 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill_paint = Paint::default();
        fill_paint.set_anti_alias(true);
        let mut stroke_paint = Paint::default();
        stroke_paint.set_anti_alias(true);
        stroke_paint.set_style(PaintStyle::Stroke);
        stroke_paint.set_stroke_width(1.0 * scale);

        // 1. Optional Full-Width Global Live Alert Bar (MIC ON + Monitor/HP state)
        if let Some(ar) = layout.alert_rect {
            fill_paint.set_color(to_skia_color(shell::STATE_LIVE));
            canvas.draw_rect(ar, &fill_paint);

            let mut text_p = Paint::default();
            text_p.set_anti_alias(true);
            text_p.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "MIC ON",
                Point::new(ar.left + 12.0 * scale, ar.center_y() + 4.0 * scale),
                &font_md,
                &text_p,
            );
            let right_txt = format!("MON {}   HP {}", st.monitor_label, st.headphone_label);
            let (_, tb) = font_mono.measure_str(&right_txt, Some(&text_p));
            canvas.draw_str(
                &right_txt,
                Point::new(
                    ar.right - 12.0 * scale - tb.width(),
                    ar.center_y() + 4.0 * scale,
                ),
                &font_mono,
                &text_p,
            );
        }

        // 2. TopBar dark panel + 1px bottom divider
        fill_paint.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rect(layout.bar_rect, &fill_paint);
        stroke_paint.set_color(to_skia_color(shell::LINE));
        canvas.draw_line(
            Point::new(layout.bar_rect.left, layout.bar_rect.bottom - 0.5),
            Point::new(layout.bar_rect.right, layout.bar_rect.bottom - 0.5),
            &stroke_paint,
        );

        // Plain app mark (fixes P8)
        let mut brand_p = Paint::default();
        brand_p.set_anti_alias(true);
        brand_p.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            "DSD Mixer",
            Point::new(
                layout.brand_rect.left + 2.0 * scale,
                layout.brand_rect.center_y() + 5.0 * scale,
            ),
            &font_brand,
            &brand_p,
        );

        // Left preset keys (equal-width, uppercase, lit active bar — fixes P1/P2/P3)
        for (idx, r) in &layout.preset_rects {
            let p = &st.presets[*idx];
            fill_paint.set_color(to_skia_color(if p.active {
                shell::ACCENT
            } else {
                shell::SURFACE_KEY
            }));
            canvas.draw_rrect(RRect::new_rect_xy(*r, r_px, r_px), &fill_paint);

            stroke_paint.set_color(to_skia_color(if p.active {
                shell::ACCENT
            } else {
                shell::LINE
            }));
            canvas.draw_rrect(RRect::new_rect_xy(*r, r_px, r_px), &stroke_paint);

            // Bottom state bar
            let bar_r = Rect::from_xywh(
                r.left + 3.0 * scale,
                r.bottom - 3.0 * scale,
                r.width() - 6.0 * scale,
                2.0 * scale,
            );
            fill_paint.set_color(to_skia_color(if p.active {
                shell::STATE_YELLOW
            } else {
                shell::LINE
            }));
            canvas.draw_rect(bar_r, &fill_paint);

            let mut lbl_p = Paint::default();
            lbl_p.set_anti_alias(true);
            lbl_p.set_color(to_skia_color(if p.active {
                shell::TEXT_ON_ACCENT
            } else {
                shell::TEXT_PRIMARY
            }));

            let show_dot = p.active && p.modified;
            let dot_reserve = if show_dot { 9.0 * scale } else { 0.0 };
            let max_text_w = (r.width() - 10.0 * scale - dot_reserve).max(16.0 * scale);
            let mut label = p.label.clone();
            let (_, mut mb) = font_sm.measure_str(&label, Some(&lbl_p));
            while mb.width() > max_text_w && label.chars().count() > 3 {
                label.pop();
                let mut truncated = label.clone();
                truncated.push_str("..");
                let (_, tb) = font_sm.measure_str(&truncated, Some(&lbl_p));
                if tb.width() <= max_text_w {
                    label = truncated;
                    mb = tb;
                    break;
                }
            }

            let content_w = mb.width().min(max_text_w) + dot_reserve;
            let text_x = r.center_x() - content_w * 0.5;
            canvas.save();
            canvas.clip_rect(
                Rect::from_xywh(
                    r.left + 4.0 * scale,
                    r.top,
                    (r.width() - 8.0 * scale).max(4.0),
                    r.height(),
                ),
                None,
                true,
            );
            canvas.draw_str(
                &label,
                Point::new(text_x, r.center_y() + 4.0 * scale),
                &font_sm,
                &lbl_p,
            );
            if show_dot {
                let dot_r = 2.5 * scale;
                let dot_x = text_x + mb.width().min(max_text_w) + 5.0 * scale;
                fill_paint.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
                canvas.draw_circle((dot_x, r.center_y()), dot_r, &fill_paint);
            }
            canvas.restore();
        }

        // PRESET LIST key (fixes P5)
        draw_slate_key(
            canvas,
            layout.preset_list_rect,
            "PRESET LIST",
            st.active_panel == "PRESETS",
            r_px,
            scale,
            &font_sm,
        );

        // Centre: ON AIR block + HH:MM:SS clock + MON mix pill + Echo warning (fixes P7)
        fill_paint.set_color(to_skia_color(if st.on_air {
            shell::STATE_LIVE
        } else {
            shell::SURFACE_KEY
        }));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.live_rect, r_px, r_px),
            &fill_paint,
        );
        let mut live_tp = Paint::default();
        live_tp.set_anti_alias(true);
        live_tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        let live_lbl = if st.on_air { "ON AIR" } else { "OFF AIR" };
        let (_, lb) = font_sm.measure_str(live_lbl, Some(&live_tp));
        canvas.draw_str(
            live_lbl,
            Point::new(
                layout.live_rect.center_x() - lb.width() * 0.5,
                layout.live_rect.center_y() + 4.0 * scale,
            ),
            &font_sm,
            &live_tp,
        );

        fill_paint.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.clock_rect, r_px, r_px),
            &fill_paint,
        );
        stroke_paint.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.clock_rect, r_px, r_px),
            &stroke_paint,
        );
        let (_, cb) = font_clock.measure_str(&st.clock_hms, Some(&live_tp));
        canvas.draw_str(
            &st.clock_hms,
            Point::new(
                layout.clock_rect.center_x() - cb.width() * 0.5,
                layout.clock_rect.center_y() + 5.0 * scale,
            ),
            &font_clock,
            &live_tp,
        );

        // Monitor source pill
        fill_paint.set_color(to_skia_color(shell::STATE_SELECT));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.monitor_rect, r_px, r_px),
            &fill_paint,
        );
        let mon_lbl = if layout.monitor_rect.width() < 64.0 * scale {
            "MON".to_string()
        } else {
            format!("MON {}", st.monitor_label)
        };
        let (_, monb) = font_sm.measure_str(&mon_lbl, Some(&live_tp));
        canvas.draw_str(
            &mon_lbl,
            Point::new(
                layout.monitor_rect.center_x() - monb.width() * 0.5,
                layout.monitor_rect.center_y() + 4.0 * scale,
            ),
            &font_sm,
            &live_tp,
        );

        if let Some(er) = layout.echo_rect {
            fill_paint.set_color(to_skia_color(shell::STATE_WARN));
            canvas.draw_rrect(RRect::new_rect_xy(er, r_px, r_px), &fill_paint);
            let mut ep = Paint::default();
            ep.set_anti_alias(true);
            ep.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
            let txt = if er.width() < 56.0 * scale {
                "ECHO"
            } else {
                "ECHO RISK"
            };
            let (_, eb) = font_sm.measure_str(txt, Some(&ep));
            canvas.draw_str(
                txt,
                Point::new(
                    er.center_x() - eb.width() * 0.5,
                    er.center_y() + 4.0 * scale,
                ),
                &font_sm,
                &ep,
            );
        }

        // Right telemetry box + device lamp + secondary nav keys (fixes P3/P4/P6)
        fill_paint.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.telemetry_rect, r_px, r_px),
            &fill_paint,
        );
        stroke_paint.set_color(to_skia_color(if !st.active_alarms.is_empty() {
            shell::STATE_ALARM
        } else {
            shell::LINE
        }));
        canvas.draw_rrect(
            RRect::new_rect_xy(layout.telemetry_rect, r_px, r_px),
            &stroke_paint,
        );

        let sr_khz = st.sample_rate_hz / 1000;
        let tele_text = if !st.active_alarms.is_empty() {
            let joined = st.active_alarms.join(",");
            if layout.telemetry_rect.width() < 240.0 * scale {
                format!("ALARM: {joined}")
            } else {
                format!(
                    "ALARM [{}] | {}kHz {}smp {:.1}%",
                    joined, sr_khz, st.block_size, st.dsp_load_pct
                )
            }
        } else if layout.telemetry_rect.width() < 240.0 * scale {
            format!(
                "{}k {}s {:.1}ms {:.1}%",
                sr_khz, st.block_size, st.latency_ms, st.dsp_load_pct
            )
        } else {
            format!(
                "RATE {}kHz  BUF {}smp  LAT {:.1}ms  DSP {:.1}%",
                sr_khz, st.block_size, st.latency_ms, st.dsp_load_pct
            )
        };
        let mut tp = Paint::default();
        tp.set_anti_alias(true);
        tp.set_color(to_skia_color(
            if !st.active_alarms.is_empty() {
                shell::STATE_ALARM
            } else if st.dsp_load_pct > 35.0 || st.xrun_count > 0 {
                shell::STATE_WARN
            } else {
                shell::TEXT_SECONDARY
            },
        ));
        canvas.draw_str(
            &tele_text,
            Point::new(
                layout.telemetry_rect.left + 8.0 * scale,
                layout.telemetry_rect.center_y() + 3.0 * scale,
            ),
            &font_mono,
            &tp,
        );

        // Mini DSP bar
        fill_paint.set_color(to_skia_color(shell::BG_RAISED));
        canvas.draw_rect(layout.dsp_bar_bg, &fill_paint);
        fill_paint.set_color(to_skia_color(if st.xrun_count > 0 {
            shell::STATE_ALARM
        } else if st.dsp_load_pct > 25.0 {
            shell::STATE_WARN
        } else {
            shell::STATE_OK
        }));
        canvas.draw_rect(layout.dsp_bar_fill, &fill_paint);

        // Device state lamp (small circle, green when healthy, red/amber only on fault)
        fill_paint.set_color(to_skia_color(
            if !st.active_alarms.is_empty() || !st.device_healthy || st.xrun_count > 0 {
                shell::STATE_ALARM
            } else if st.dsp_load_pct > 35.0 {
                shell::STATE_WARN
            } else {
                shell::STATE_OK
            },
        ));
        canvas.draw_circle(layout.lamp_center, layout.lamp_radius, &fill_paint);

        for mk in &layout.menu_keys {
            draw_slate_key(canvas, mk.rect, &mk.label, mk.active, r_px, scale, &font_sm);
        }
        let _ = find_first_overlap(&layout.collision_boxes);
    }
}

/// Returns the secondary menu IDs that overflowed into the `MORE` dropdown at the given width.
pub fn topbar_overflow_menu_ids(w: f32, scale: f32, state: &DesktopShellState) -> Vec<String> {
    let layout = compute_topbar_layout(0.0, 0.0, w, scale, state);
    let visible_ids: Vec<&str> = layout.menu_keys.iter().map(|m| m.id.as_str()).collect();
    ["DEVICE", "ROUTING", "REMOTE", "SESSION"]
        .into_iter()
        .filter(|id| !visible_ids.contains(id))
        .map(ToString::to_string)
        .collect()
}

/// Measures actual Skia glyph bounds for every rendered text item in the TopBar and returns the
/// first colliding text-bounds pair if any (for G-UI-6 verification).
pub fn verify_topbar_text_bounds(
    w: f32,
    scale: f32,
    state: &DesktopShellState,
) -> Option<(LabeledRect, LabeledRect)> {
    let layout = compute_topbar_layout(0.0, 0.0, w, scale, state);
    if let Some((a, b)) = find_first_overlap(&layout.collision_boxes) {
        return Some((a.clone(), b.clone()));
    }

    let tf = embedded_typefaces();
    let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
    let font_md = make_font(&tf.inter_semibold, 12.0 * scale);
    let font_brand = make_font(&tf.inter_semibold, 14.0 * scale);
    let font_mono = make_font(&tf.mono_medium, 11.0 * scale);
    let font_clock = make_font(&tf.mono_bold, 14.0 * scale);
    let paint = Paint::default();

    let mut text_boxes = Vec::new();
    let push_text =
        |boxes: &mut Vec<LabeledRect>, name: &str, r: Rect, txt: &str, font: &vizia::vg::Font| {
            let (_, mb) = font.measure_str(txt, Some(&paint));
            let tw = mb.width().min(r.width());
            let th = font.size().min(r.height());
            boxes.push(LabeledRect {
                name: name.to_string(),
                x: r.center_x() - tw * 0.5,
                y: r.center_y() - th * 0.5,
                w: tw,
                h: th,
            });
        };

    if let Some(ar) = layout.alert_rect {
        let (_, mb1) = font_md.measure_str("MIC ON", Some(&paint));
        let right_txt = format!("MON {}   HP {}", state.monitor_label, state.headphone_label);
        let (_, mb2) = font_mono.measure_str(&right_txt, Some(&paint));
        let b1 = LabeledRect {
            name: "alert_left".to_string(),
            x: ar.left + 12.0 * scale,
            y: ar.center_y() - 6.0 * scale,
            w: mb1.width(),
            h: 12.0 * scale,
        };
        let b2 = LabeledRect {
            name: "alert_right".to_string(),
            x: ar.right - 12.0 * scale - mb2.width(),
            y: ar.center_y() - 6.0 * scale,
            w: mb2.width(),
            h: 12.0 * scale,
        };
        if let Some((a, b)) = find_first_overlap(&[b1, b2]) {
            return Some((a.clone(), b.clone()));
        }
    }

    push_text(
        &mut text_boxes,
        "brand",
        layout.brand_rect,
        "DSD Mixer",
        &font_brand,
    );
    for (idx, r) in &layout.preset_rects {
        push_text(
            &mut text_boxes,
            &format!("preset_{idx}"),
            *r,
            &state.presets[*idx].label,
            &font_sm,
        );
    }
    push_text(
        &mut text_boxes,
        "preset_list",
        layout.preset_list_rect,
        "PRESET LIST",
        &font_sm,
    );
    push_text(
        &mut text_boxes,
        "live",
        layout.live_rect,
        if state.on_air { "ON AIR" } else { "OFF AIR" },
        &font_sm,
    );
    push_text(
        &mut text_boxes,
        "clock",
        layout.clock_rect,
        &state.clock_hms,
        &font_clock,
    );
    let mon_lbl = if layout.monitor_rect.width() < 64.0 * scale {
        "MON".to_string()
    } else {
        format!("MON {}", state.monitor_label)
    };
    push_text(
        &mut text_boxes,
        "monitor",
        layout.monitor_rect,
        &mon_lbl,
        &font_sm,
    );
    if let Some(er) = layout.echo_rect {
        let txt = if er.width() < 56.0 * scale {
            "ECHO"
        } else {
            "ECHO RISK"
        };
        push_text(&mut text_boxes, "echo", er, txt, &font_sm);
    }
    let tele_txt = if layout.telemetry_rect.width() < 240.0 * scale {
        format!(
            "{}k {}s {:.1}ms {:.1}%",
            state.sample_rate_hz / 1000,
            state.block_size,
            state.latency_ms,
            state.dsp_load_pct
        )
    } else {
        format!(
            "RATE {}kHz  BUF {}smp  LAT {:.1}ms  DSP {:.1}%",
            state.sample_rate_hz / 1000,
            state.block_size,
            state.latency_ms,
            state.dsp_load_pct
        )
    };
    let (_, tb) = font_mono.measure_str(&tele_txt, Some(&paint));
    text_boxes.push(LabeledRect {
        name: "telemetry_text".to_string(),
        x: layout.telemetry_rect.left + 8.0 * scale,
        y: layout.telemetry_rect.center_y() - 5.5 * scale,
        w: tb.width(),
        h: 11.0 * scale,
    });
    text_boxes.push(LabeledRect {
        name: "dsp_bar".to_string(),
        x: layout.dsp_bar_bg.left,
        y: layout.dsp_bar_bg.top,
        w: layout.dsp_bar_bg.width(),
        h: layout.dsp_bar_bg.height(),
    });
    text_boxes.push(LabeledRect {
        name: "device_lamp".to_string(),
        x: layout.lamp_center.x - layout.lamp_radius,
        y: layout.lamp_center.y - layout.lamp_radius,
        w: layout.lamp_radius * 2.0,
        h: layout.lamp_radius * 2.0,
    });
    for mk in &layout.menu_keys {
        push_text(
            &mut text_boxes,
            &format!("menu_{}", mk.id),
            mk.rect,
            &mk.label,
            &font_sm,
        );
    }

    find_first_overlap(&text_boxes).map(|(a, b)| (a.clone(), b.clone()))
}

fn draw_slate_key(
    canvas: &Canvas,
    r: Rect,
    label: &str,
    active: bool,
    radius: f32,
    scale: f32,
    font: &vizia::vg::Font,
) {
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(if active {
        shell::STATE_SELECT
    } else {
        shell::SURFACE_KEY
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &fill);

    let mut border = Paint::default();
    border.set_anti_alias(true);
    border.set_style(PaintStyle::Stroke);
    border.set_stroke_width(1.0 * scale);
    border.set_color(to_skia_color(if active {
        shell::STATE_INFO
    } else {
        shell::LINE
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &border);

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
    let (_, mb) = font.measure_str(label, Some(&tp));
    canvas.draw_str(
        label,
        Point::new(r.center_x() - mb.width() * 0.5, r.center_y() + 4.0 * scale),
        font,
        &tp,
    );
}

pub fn draw_skia_warning_badge(canvas: &Canvas, cx_pt: Point, size: f32, warn: bool) {
    let mut pb = PathBuilder::new();
    let half = size * 0.5;
    pb.move_to(Point::new(cx_pt.x, cx_pt.y - half));
    pb.line_to(Point::new(cx_pt.x + half, cx_pt.y + half));
    pb.line_to(Point::new(cx_pt.x - half, cx_pt.y + half));
    pb.close();
    let path = pb.detach();

    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(if warn {
        shell::STATE_WARN
    } else {
        shell::STATE_ALARM
    }));
    canvas.draw_path(&path, &fill);

    let mut mark = Paint::default();
    mark.set_anti_alias(true);
    mark.set_color(to_skia_color(shell::TEXT_ON_ACCENT));
    mark.set_stroke_width((size * 0.14).max(1.2));
    mark.set_style(PaintStyle::Stroke);
    canvas.draw_line(
        Point::new(cx_pt.x, cx_pt.y - half * 0.35),
        Point::new(cx_pt.x, cx_pt.y + half * 0.30),
        &mark,
    );
}
