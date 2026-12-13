use crate::fonts::{embedded_typefaces, make_font};
use crate::shell_state::{
    DesktopShellState, IntegrationGateState, ShellCommand, ShellCommandCallback, SidePanelId,
};
use crate::to_skia_color;
use dsd_tokens::{metal, shell};
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Font, Paint, PaintStyle, PathBuilder, Point, RRect, Rect};

fn draw_card(canvas: &Canvas, r: Rect, scale: f32, border_col: dsd_tokens::RgbaColor) {
    let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(shell::BG_PANEL));
    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(border_col));
    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
}

fn draw_btn(
    canvas: &Canvas,
    r: Rect,
    lbl: &str,
    active: bool,
    scale: f32,
    font: &Font,
    col_override: Option<dsd_tokens::RgbaColor>,
) {
    let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    let mut fill = Paint::default();
    fill.set_anti_alias(true);
    fill.set_color(to_skia_color(if let Some(c) = col_override {
        c
    } else if active {
        shell::ACCENT
    } else {
        shell::SURFACE_KEY
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(shell::LINE));
    canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(if active {
        shell::TEXT_ON_ACCENT
    } else {
        shell::TEXT_PRIMARY
    }));
    let (_, mb) = font.measure_str(lbl, Some(&tp));
    canvas.draw_str(
        lbl,
        Point::new(r.center_x() - mb.width() * 0.5, r.center_y() + 3.5 * scale),
        font,
        &tp,
    );
}

fn draw_right_mono(
    canvas: &Canvas,
    txt: &str,
    right_x: f32,
    y_base: f32,
    font: &Font,
    col: dsd_tokens::RgbaColor,
) {
    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(col));
    let (_, mb) = font.measure_str(txt, Some(&tp));
    canvas.draw_str(txt, Point::new(right_x - mb.width(), y_base), font, &tp);
}

pub fn handle_detail_panel_click(
    id: SidePanelId,
    st: &mut DesktopShellState,
    b: BoundingBox,
    pt: Point,
    scale: f32,
    on_cmd: Option<&ShellCommandCallback>,
) -> bool {
    let x = b.x + 10.0 * scale;
    let w = (b.w - 20.0 * scale).max(120.0);
    let mut y = b.y + 38.0 * scale;

    match id {
        SidePanelId::Presets => {
            // Large preset slot cards (recall + store overwrite trigger)
            let row_h = 34.0 * scale;
            for idx in 0..st.presets.len() {
                let card_r = Rect::from_xywh(x, y, w - 76.0 * scale, row_h - 4.0 * scale);
                let store_r = Rect::from_xywh(
                    card_r.right + 4.0 * scale,
                    y,
                    72.0 * scale,
                    row_h - 4.0 * scale,
                );
                if card_r.contains(pt) {
                    let pid = st.presets[idx].id.clone();
                    st.activate_preset_by_id(&pid);
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::RecallPreset(pid));
                    }
                    return true;
                }
                if store_r.contains(pt) {
                    st.preset_panel.overwrite_confirm_idx = Some(idx);
                    return true;
                }
                y += row_h;
            }

            if let Some(cidx) = st.preset_panel.overwrite_confirm_idx {
                let conf_r = Rect::from_xywh(x + w - 144.0 * scale, y, 68.0 * scale, 22.0 * scale);
                let cancel_r = Rect::from_xywh(x + w - 72.0 * scale, y, 72.0 * scale, 22.0 * scale);
                if conf_r.contains(pt) {
                    if let Some(p) = st.presets.get(cidx) {
                        let pname = p.label.clone();
                        if let Some(cb) = on_cmd {
                            cb(ShellCommand::StorePreset { name: pname });
                        }
                    }
                    st.preset_panel.overwrite_confirm_idx = None;
                    return true;
                }
                if cancel_r.contains(pt) {
                    st.preset_panel.overwrite_confirm_idx = None;
                    return true;
                }
                y += 28.0 * scale;
            }

            y += 18.0 * scale;
            let cw = ((w - 28.0 * scale) / 8.0).max(28.0 * scale);
            for (ch, slot) in st
                .preset_panel
                .recall_safe_channels
                .iter_mut()
                .enumerate()
                .take(8)
            {
                let r = Rect::from_xywh(x + ch as f32 * (cw + 4.0 * scale), y, cw, 22.0 * scale);
                if r.contains(pt) {
                    *slot = !*slot;
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::SetParamBool {
                            id: format!("ch.{}.safe", ch + 1),
                            value: *slot,
                        });
                    }
                    return true;
                }
            }
            false
        }
        SidePanelId::Loudness => {
            let n_buses = st.loudness_panel.buses.len();
            let bw = ((w - 8.0 * scale) / n_buses.max(1) as f32).max(60.0 * scale);
            for i in 0..n_buses {
                let r = Rect::from_xywh(x + i as f32 * (bw + 4.0 * scale), y, bw, 22.0 * scale);
                if r.contains(pt) {
                    st.loudness_panel.selected_bus_idx = i;
                    return true;
                }
            }
            y += 28.0 * scale;
            let ctrl_w = ((w - 12.0 * scale) / 3.0).max(52.0 * scale);
            let sel = st
                .loudness_panel
                .selected_bus_idx
                .min(st.loudness_panel.buses.len().saturating_sub(1));
            for idx in 0..3 {
                let r = Rect::from_xywh(
                    x + idx as f32 * (ctrl_w + 6.0 * scale),
                    y,
                    ctrl_w,
                    22.0 * scale,
                );
                if r.contains(pt) {
                    if let Some(bus) = st.loudness_panel.buses.get_mut(sel) {
                        match idx {
                            0 => {
                                bus.state = if bus.state == IntegrationGateState::Running {
                                    IntegrationGateState::Paused
                                } else {
                                    IntegrationGateState::Running
                                };
                            }
                            1 => {
                                bus.integrated_lufs = -70.0;
                                bus.lra_lu = 0.0;
                                bus.state = IntegrationGateState::Running;
                            }
                            _ => {
                                let targets = [-14.0_f32, -16.0, -23.0, -24.0];
                                let pos = targets
                                    .iter()
                                    .position(|&t| (t - bus.target_lufs).abs() < 0.2)
                                    .unwrap_or(0);
                                bus.target_lufs = targets[(pos + 1) % targets.len()];
                            }
                        }
                    }
                    return true;
                }
            }
            false
        }
        SidePanelId::Ducking => {
            for rule in &mut st.ducking_panel.rules {
                let hdr_r = Rect::from_xywh(x, y, w, 24.0 * scale);
                if hdr_r.contains(pt) {
                    if rule.active && rule.expanded {
                        rule.use_vad_trigger = !rule.use_vad_trigger;
                    } else {
                        rule.expanded = !rule.expanded;
                    }
                    return true;
                }
                if rule.expanded {
                    let h = 28.0 * scale + (rule.targets.len().max(1) as f32) * 20.0 * scale;
                    y += h + 6.0 * scale;
                } else {
                    y += 28.0 * scale;
                }
            }
            false
        }
        _ => false,
    }
}

pub fn draw_detail_panel_body(
    id: SidePanelId,
    st: &DesktopShellState,
    canvas: &Canvas,
    b: BoundingBox,
    scale: f32,
) {
    let tf = embedded_typefaces();
    let font_sm = make_font(&tf.inter_semibold, 10.5 * scale);
    let font_reg = make_font(&tf.inter_regular, 10.0 * scale);
    let font_mono = make_font(&tf.mono_medium, 10.0 * scale);

    let x = b.x + 10.0 * scale;
    let w = (b.w - 20.0 * scale).max(120.0);
    let mut y = b.y + 38.0 * scale;
    let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;
    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    let mut fill = Paint::default();
    fill.set_anti_alias(true);

    match id {
        SidePanelId::Presets => {
            let row_h = 34.0 * scale;
            for p in &st.presets {
                let card_r = Rect::from_xywh(x, y, w - 76.0 * scale, row_h - 4.0 * scale);
                let store_r = Rect::from_xywh(
                    card_r.right + 4.0 * scale,
                    y,
                    72.0 * scale,
                    row_h - 4.0 * scale,
                );
                draw_card(
                    canvas,
                    card_r,
                    scale,
                    if p.active { shell::ACCENT } else { shell::LINE },
                );
                tp.set_color(to_skia_color(if p.active {
                    shell::ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                let title = if p.modified {
                    format!("{} *", p.label)
                } else {
                    p.label.clone()
                };
                canvas.draw_str(
                    title,
                    Point::new(card_r.left + 8.0 * scale, card_r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &format!("{} | {:.0}ms | {:.1}ms", p.scope, p.fade_ms, p.recall_ms),
                    card_r.right - 8.0 * scale,
                    card_r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::TEXT_SECONDARY,
                );
                draw_btn(canvas, store_r, "STORE", false, scale, &font_sm, None);
                y += row_h;
            }

            if let Some(cidx) = st.preset_panel.overwrite_confirm_idx {
                let cname = st
                    .presets
                    .get(cidx)
                    .map(|p| p.label.as_str())
                    .unwrap_or("PRESET");
                let bar = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, bar, scale, shell::STATE_WARN);
                tp.set_color(to_skia_color(shell::STATE_WARN));
                canvas.draw_str(
                    format!("Overwrite {cname}?"),
                    Point::new(x + 8.0 * scale, y + 15.0 * scale),
                    &font_sm,
                    &tp,
                );
                let conf_r = Rect::from_xywh(
                    x + w - 144.0 * scale,
                    y + 1.0 * scale,
                    68.0 * scale,
                    22.0 * scale,
                );
                let cancel_r = Rect::from_xywh(
                    x + w - 72.0 * scale,
                    y + 1.0 * scale,
                    72.0 * scale,
                    22.0 * scale,
                );
                draw_btn(
                    canvas,
                    conf_r,
                    "CONFIRM",
                    true,
                    scale,
                    &font_sm,
                    Some(shell::STATE_WARN),
                );
                draw_btn(canvas, cancel_r, "CANCEL", false, scale, &font_sm, None);
                y += 28.0 * scale;
            }

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "RECALL-SAFE CHANNELS",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            let cw = ((w - 28.0 * scale) / 8.0).max(28.0 * scale);
            for (ch, &safe) in st
                .preset_panel
                .recall_safe_channels
                .iter()
                .take(8)
                .enumerate()
            {
                let r = Rect::from_xywh(x + ch as f32 * (cw + 4.0 * scale), y, cw, 22.0 * scale);
                draw_btn(
                    canvas,
                    r,
                    &format!("CH{}", ch + 1),
                    safe,
                    scale,
                    &font_mono,
                    if safe { Some(shell::STATE_INFO) } else { None },
                );
            }
            y += 30.0 * scale;

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "OBS & VTS SCENE MAPPINGS",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            for m in st
                .preset_panel
                .obs_mappings
                .iter()
                .chain(st.preset_panel.vts_mappings.iter())
            {
                let rr = Rect::from_xywh(x, y, w, 22.0 * scale);
                draw_card(canvas, rr, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    &m.trigger,
                    Point::new(rr.left + 8.0 * scale, rr.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &m.preset_id,
                    rr.right - 8.0 * scale,
                    rr.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::ACCENT,
                );
                y += 25.0 * scale;
            }

            y += 6.0 * scale;
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "LAST 20 RECALL LATENCIES (< 10 ms BUDGET)",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            let chart_r = Rect::from_xywh(x, y, w, 46.0 * scale);
            draw_card(canvas, chart_r, scale, shell::LINE);
            let n = st.preset_panel.recall_history_ms.len().max(1);
            let bw = ((chart_r.width() - 12.0 * scale) / n as f32).max(4.0 * scale);
            for (idx, &ms) in st.preset_panel.recall_history_ms.iter().enumerate() {
                let frac = (ms / 10.0).clamp(0.05, 1.0);
                let bh = frac * (chart_r.height() - 10.0 * scale);
                let bx = chart_r.left + 6.0 * scale + idx as f32 * bw;
                let bar = Rect::from_xywh(
                    bx,
                    chart_r.bottom - 5.0 * scale - bh,
                    (bw - 2.0 * scale).max(2.0),
                    bh,
                );
                fill.set_color(to_skia_color(if ms >= 8.0 {
                    shell::STATE_WARN
                } else {
                    shell::STATE_OK
                }));
                canvas.draw_rect(bar, &fill);
            }
        }
        SidePanelId::Loudness => {
            let n_buses = st.loudness_panel.buses.len().max(1);
            let bw = ((w - 8.0 * scale) / n_buses as f32).max(60.0 * scale);
            for (i, b_info) in st.loudness_panel.buses.iter().enumerate() {
                let r = Rect::from_xywh(x + i as f32 * (bw + 4.0 * scale), y, bw, 22.0 * scale);
                draw_btn(
                    canvas,
                    r,
                    &b_info.bus_label,
                    st.loudness_panel.selected_bus_idx == i,
                    scale,
                    &font_sm,
                    None,
                );
            }
            y += 28.0 * scale;

            let sel = st
                .loudness_panel
                .selected_bus_idx
                .min(st.loudness_panel.buses.len().saturating_sub(1));
            let Some(bus) = st.loudness_panel.buses.get(sel) else {
                return;
            };
            let ctrl_w = ((w - 12.0 * scale) / 3.0).max(52.0 * scale);
            let pause_lbl = if bus.state == IntegrationGateState::Paused {
                "RESUME"
            } else {
                "PAUSE"
            };
            let tgt_lbl = format!("TARGET {:.0}", bus.target_lufs);
            for (i, lbl) in [pause_lbl, "RESET", tgt_lbl.as_str()].iter().enumerate() {
                let r = Rect::from_xywh(
                    x + i as f32 * (ctrl_w + 6.0 * scale),
                    y,
                    ctrl_w,
                    22.0 * scale,
                );
                draw_btn(canvas, r, lbl, i == 2, scale, &font_sm, None);
            }
            y += 30.0 * scale;

            let status_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            let state_col = match bus.state {
                IntegrationGateState::Running => shell::STATE_OK,
                IntegrationGateState::Paused => shell::STATE_WARN,
                IntegrationGateState::GatedOut => shell::STATE_ALARM,
            };
            draw_card(canvas, status_r, scale, state_col);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "EBU Tech 3341 State",
                Point::new(
                    status_r.left + 8.0 * scale,
                    status_r.center_y() + 3.5 * scale,
                ),
                &font_sm,
                &tp,
            );
            draw_right_mono(
                canvas,
                bus.state.label(),
                status_r.right - 8.0 * scale,
                status_r.center_y() + 3.5 * scale,
                &font_mono,
                state_col,
            );
            y += 30.0 * scale;

            let metrics = [
                (
                    "Momentary (M)",
                    format!("{:.1} LUFS", bus.momentary_lufs),
                    bus.momentary_lufs,
                ),
                (
                    "Short-Term (S)",
                    format!("{:.1} LUFS", bus.short_term_lufs),
                    bus.short_term_lufs,
                ),
                (
                    "Integrated (I)",
                    format!("{:.1} LUFS", bus.integrated_lufs),
                    bus.integrated_lufs,
                ),
                (
                    "LRA (Tech 3342)",
                    format!("{:.1} LU", bus.lra_lu),
                    -20.0 + bus.lra_lu,
                ),
                (
                    "True Peak Max",
                    format!("{:.1} dBTP", bus.true_peak_dbtp),
                    bus.true_peak_dbtp,
                ),
            ];
            for (lbl, val_str, db_val) in metrics {
                let r = Rect::from_xywh(x, y, w, 30.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    lbl,
                    Point::new(r.left + 8.0 * scale, r.top + 13.0 * scale),
                    &font_sm,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &val_str,
                    r.right - 8.0 * scale,
                    r.top + 13.0 * scale,
                    &font_mono,
                    shell::TEXT_PRIMARY,
                );
                let track = Rect::from_xywh(
                    r.left + 8.0 * scale,
                    r.bottom - 9.0 * scale,
                    r.width() - 16.0 * scale,
                    5.0 * scale,
                );
                fill.set_color(to_skia_color(shell::BG_BASE));
                canvas.draw_rrect(RRect::new_rect_xy(track, r_px, r_px), &fill);
                let norm = ((db_val + 50.0) / 50.0).clamp(0.02, 1.0);
                fill.set_color(to_skia_color(if db_val > bus.target_lufs + 3.0 {
                    shell::STATE_ALARM
                } else {
                    shell::STATE_OK
                }));
                canvas.draw_rrect(
                    RRect::new_rect_xy(
                        Rect::from_xywh(
                            track.left,
                            track.top,
                            track.width() * norm,
                            track.height(),
                        ),
                        r_px,
                        r_px,
                    ),
                    &fill,
                );
                y += 34.0 * scale;
            }

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "10-MINUTE SHORT-TERM HISTORY",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            let hist_r = Rect::from_xywh(x, y, w, 72.0 * scale);
            draw_card(canvas, hist_r, scale, shell::LINE);
            let mut pb = PathBuilder::new();
            let pts = &bus.history_10m_lufs;
            for (idx, &lufs) in pts.iter().enumerate() {
                let px = hist_r.left
                    + 8.0 * scale
                    + (idx as f32 / (pts.len().saturating_sub(1).max(1) as f32))
                        * (hist_r.width() - 16.0 * scale);
                let norm = ((lufs + 50.0) / 50.0).clamp(0.0, 1.0);
                let py = hist_r.bottom - 8.0 * scale - norm * (hist_r.height() - 16.0 * scale);
                if idx == 0 {
                    pb.move_to(Point::new(px, py));
                } else {
                    pb.line_to(Point::new(px, py));
                }
            }
            let mut lp = Paint::default();
            lp.set_anti_alias(true);
            lp.set_style(PaintStyle::Stroke);
            lp.set_stroke_width(2.0 * scale);
            lp.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_path(&pb.detach(), &lp);
        }
        SidePanelId::Ducking => {
            for rule in &st.ducking_panel.rules {
                if !rule.expanded {
                    let row = Rect::from_xywh(x, y, w, 24.0 * scale);
                    draw_card(canvas, row, scale, shell::LINE);
                    tp.set_color(to_skia_color(shell::TEXT_DISABLED));
                    canvas.draw_str(
                        format!("Rule {} (Empty - collapsed)", rule.id),
                        Point::new(row.left + 8.0 * scale, row.center_y() + 3.5 * scale),
                        &font_reg,
                        &tp,
                    );
                    draw_right_mono(
                        canvas,
                        "+ EXPAND",
                        row.right - 8.0 * scale,
                        row.center_y() + 3.5 * scale,
                        &font_mono,
                        shell::TEXT_SECONDARY,
                    );
                    y += 28.0 * scale;
                    continue;
                }

                let h = 28.0 * scale + (rule.targets.len().max(1) as f32) * 20.0 * scale;
                let card = Rect::from_xywh(x, y, w, h);
                draw_card(
                    canvas,
                    card,
                    scale,
                    if rule.active {
                        shell::ACCENT
                    } else {
                        shell::LINE
                    },
                );
                let trig_kind = if rule.use_vad_trigger {
                    "VAD SPEECH"
                } else {
                    "LEVEL"
                };
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    format!("Rule {} | {}", rule.id, rule.trigger_ch_name),
                    Point::new(card.left + 8.0 * scale, card.top + 15.0 * scale),
                    &font_sm,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &format!("{trig_kind} | Depth {:.0} dB", rule.depth_db),
                    card.right - 8.0 * scale,
                    card.top + 15.0 * scale,
                    &font_mono,
                    shell::ACCENT,
                );

                let mut ty = card.top + 26.0 * scale;
                for (tname, gr_db) in &rule.targets {
                    tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
                    canvas.draw_str(
                        tname,
                        Point::new(card.left + 8.0 * scale, ty + 11.0 * scale),
                        &font_reg,
                        &tp,
                    );
                    let bar_w = 100.0 * scale;
                    let bar_x = card.right - 56.0 * scale - bar_w;
                    let bg_r = Rect::from_xywh(bar_x, ty + 4.0 * scale, bar_w, 7.0 * scale);
                    fill.set_color(to_skia_color(shell::BG_BASE));
                    canvas.draw_rrect(RRect::new_rect_xy(bg_r, r_px, r_px), &fill);
                    let gr_frac = (gr_db.abs() / 12.0).clamp(0.0, 1.0);
                    fill.set_color(to_skia_color(metal::ACCENT_AMBER));
                    canvas.draw_rrect(
                        RRect::new_rect_xy(
                            Rect::from_xywh(
                                bg_r.left,
                                bg_r.top,
                                bg_r.width() * gr_frac,
                                bg_r.height(),
                            ),
                            r_px,
                            r_px,
                        ),
                        &fill,
                    );
                    draw_right_mono(
                        canvas,
                        &format!("{gr_db:.1}"),
                        card.right - 8.0 * scale,
                        ty + 11.0 * scale,
                        &font_mono,
                        shell::STATE_WARN,
                    );
                    ty += 20.0 * scale;
                }
                y += h + 6.0 * scale;
            }
        }
        _ => {}
    }
}
