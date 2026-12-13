use crate::fonts::{embedded_typefaces, make_font};
use crate::shell_state::{
    DesktopShellState, IntegrationGateState, ShellCommand, ShellCommandCallback, SidePanelId,
};
use crate::side_panel::{build_side_panel_host, SidePanelHostTarget};
use crate::snapshot::{render_offscreen_snapshot_png, SnapshotResult};
use crate::{to_skia_color, to_skia_color_alpha};
use dsd_tokens::{metal, shell};
use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;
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
                        if st.surface_locked {
                            st.log_event(
                                crate::shell_state::EventCategory::System,
                                "Blocked by Surface Lock (Ctrl+L)",
                            );
                            return true;
                        }
                        rule.use_vad_trigger = !rule.use_vad_trigger;
                        if let Some(cb) = on_cmd {
                            cb(ShellCommand::DuckRuleSet {
                                rule: rule.id,
                                enabled: None,
                                use_vad: Some(rule.use_vad_trigger),
                            });
                        }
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
        SidePanelId::Remote => {
            let iface_r = Rect::from_xywh(x, y, w, 26.0 * scale);
            if iface_r.contains(pt) {
                st.remote_panel.bind_interface = if st.remote_panel.bind_interface.contains("LAN") {
                    "Localhost (127.0.0.1:8443)".to_string()
                } else {
                    "LAN (0.0.0.0:8443)".to_string()
                };
                return true;
            }
            false
        }
        SidePanelId::Plugins => {
            let cw = ((w - 28.0 * scale) / 8.0).max(28.0 * scale);
            for ch in 0..8 {
                let r = Rect::from_xywh(x + ch as f32 * (cw + 4.0 * scale), y, cw, 22.0 * scale);
                if r.contains(pt) {
                    st.plugin_panel.selected_ch = ch;
                    return true;
                }
            }
            y += 28.0 * scale;
            let filt_w = (w * 0.66).max(120.0 * scale);
            let chab_w = (w - filt_w - 6.0 * scale).max(60.0 * scale);
            let inst_r = Rect::from_xywh(x, y, filt_w, 22.0 * scale);
            let chab_r = Rect::from_xywh(x + filt_w + 6.0 * scale, y, chab_w, 22.0 * scale);
            if inst_r.contains(pt) {
                st.plugin_panel.show_instruments_section =
                    !st.plugin_panel.show_instruments_section;
                return true;
            }
            if chab_r.contains(pt) {
                if st.surface_locked {
                    st.log_event(
                        crate::shell_state::EventCategory::System,
                        "Blocked by Surface Lock (Ctrl+L)",
                    );
                    return true;
                }
                let ch0 = st.plugin_panel.selected_ch.min(15);
                let next_b = !st.plugin_panel.channel_bank_b[ch0];
                st.plugin_panel.channel_bank_b[ch0] = next_b;
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::ChannelAb {
                        ch_1_based: ch0 + 1,
                        bank_b: next_b,
                    });
                }
                return true;
            }
            y += 140.0 * scale;
            let ch_1 = st.plugin_panel.selected_ch + 1;
            let show_inst = st.plugin_panel.show_instruments_section;
            for (slot_idx, slot) in st.plugin_panel.slots.iter_mut().enumerate() {
                if slot.is_instrument && !show_inst {
                    continue;
                }
                let slot_1 = slot_idx + 1;
                let gui_r = Rect::from_xywh(
                    x + w - 152.0 * scale,
                    y + 3.0 * scale,
                    40.0 * scale,
                    20.0 * scale,
                );
                let ab_r = Rect::from_xywh(
                    x + w - 108.0 * scale,
                    y + 3.0 * scale,
                    34.0 * scale,
                    20.0 * scale,
                );
                let byp_r = Rect::from_xywh(
                    x + w - 70.0 * scale,
                    y + 3.0 * scale,
                    36.0 * scale,
                    20.0 * scale,
                );
                let rem_r = Rect::from_xywh(
                    x + w - 30.0 * scale,
                    y + 3.0 * scale,
                    24.0 * scale,
                    20.0 * scale,
                );
                if !slot.is_builtin && gui_r.contains(pt) {
                    slot.editor_open = !slot.editor_open;
                    if let Some(cb) = on_cmd {
                        if slot.editor_open {
                            cb(ShellCommand::OpenPluginEditor {
                                ch_1_based: ch_1,
                                slot_1_based: slot_1,
                            });
                        } else {
                            cb(ShellCommand::ClosePluginEditor {
                                ch_1_based: ch_1,
                                slot_1_based: slot_1,
                            });
                        }
                    }
                    return true;
                }
                if ab_r.contains(pt) {
                    if st.surface_locked {
                        st.log_event(
                            crate::shell_state::EventCategory::System,
                            "Blocked by Surface Lock (Ctrl+L)",
                        );
                        return true;
                    }
                    slot.slot_b_active = !slot.slot_b_active;
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::PluginAb {
                            ch_1_based: ch_1,
                            slot_1_based: slot_1,
                            bank_b: slot.slot_b_active,
                        });
                    }
                    return true;
                }
                if byp_r.contains(pt) {
                    slot.bypassed = !slot.bypassed;
                    return true;
                }
                if rem_r.contains(pt) {
                    if !slot.is_builtin && slot.editor_open {
                        slot.editor_open = false;
                        if let Some(cb) = on_cmd {
                            cb(ShellCommand::ClosePluginEditor {
                                ch_1_based: ch_1,
                                slot_1_based: slot_1,
                            });
                        }
                    }
                    st.plugin_panel.last_removed_notice =
                        format!("Removed {} (Undo Ctrl+Z available)", slot.name);
                    slot.bypassed = true;
                    return true;
                }
                y += 30.0 * scale;
            }
            false
        }
        SidePanelId::Performance => {
            let dev_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            if dev_r.contains(pt) {
                st.perf_panel.developer_view = !st.perf_panel.developer_view;
                return true;
            }
            false
        }
        SidePanelId::Audio => {
            let backends = [
                "WASAPI Shared",
                "WASAPI Exclusive",
                "WASAPI Low Latency",
                "DSD Virtual Device",
            ];
            let bw = ((w - 6.0 * scale) * 0.5).max(80.0 * scale);
            for (idx, bname) in backends.iter().enumerate() {
                let r = Rect::from_xywh(
                    x + (idx % 2) as f32 * (bw + 6.0 * scale),
                    y + (idx / 2) as f32 * 26.0 * scale,
                    bw,
                    22.0 * scale,
                );
                if r.contains(pt) {
                    if st.on_air {
                        st.pending_live_confirm = Some(crate::shell_state::LiveConfirmState {
                            action: crate::shell_state::LiveConfirmAction::SwitchBackend(
                                (*bname).to_string(),
                            ),
                            message: format!("LIVE is active. Switch audio backend to {}?", bname),
                        });
                        return true;
                    }
                    st.audio_panel.backend = (*bname).to_string();
                    st.backend_name = (*bname).to_string();
                    return true;
                }
            }
            y += 58.0 * scale;
            let blocks = [64_u32, 128, 256, 480];
            let blkw = ((w - 18.0 * scale) / 4.0).max(40.0 * scale);
            for (i, &bs) in blocks.iter().enumerate() {
                let r = Rect::from_xywh(x + i as f32 * (blkw + 6.0 * scale), y, blkw, 22.0 * scale);
                if r.contains(pt) {
                    if st.on_air {
                        st.pending_live_confirm = Some(crate::shell_state::LiveConfirmState {
                            action: crate::shell_state::LiveConfirmAction::SwitchBlockSize(bs),
                            message: format!(
                                "LIVE is active. Switch buffer size to {} samples?",
                                bs
                            ),
                        });
                        return true;
                    }
                    st.audio_panel.block_size = bs;
                    st.block_size = bs;
                    return true;
                }
            }
            y += 30.0 * scale;
            let pdc_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            if pdc_r.contains(pt) {
                st.audio_panel.pdc_enabled = !st.audio_panel.pdc_enabled;
                return true;
            }
            y += 30.0 * scale;
            if st.audio_panel.block_size >= 256 {
                y += 30.0 * scale;
            }
            y += 28.0 * scale;
            y += 18.0 * scale + (st.audio_panel.secondary_devices.len() as f32) * 27.0 * scale;
            y += 18.0 * scale + 30.0 * scale;
            let presets = [0.0_f32, 7.0, 10.0, 30.0];
            let pw = ((w - 18.0 * scale) / 4.0).max(40.0 * scale);
            for (i, &sec) in presets.iter().enumerate() {
                let r = Rect::from_xywh(x + i as f32 * (pw + 6.0 * scale), y, pw, 22.0 * scale);
                if r.contains(pt) {
                    st.audio_panel.delay_target_sec = sec;
                    st.audio_panel.delay_current_sec = sec;
                    st.audio_panel.delay_catching_up = false;
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::DelaySet {
                            bus: st.audio_panel.delay_bus.clone(),
                            seconds: sec,
                        });
                    }
                    return true;
                }
            }
            y += 26.0 * scale;
            let dump_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            if dump_r.contains(pt) {
                st.audio_panel.delay_current_sec =
                    (st.audio_panel.delay_current_sec - st.audio_panel.delay_dump_sec).max(0.0);
                st.audio_panel.delay_catching_up =
                    st.audio_panel.delay_target_sec > st.audio_panel.delay_current_sec + 0.05;
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::DelayDump {
                        bus: st.audio_panel.delay_bus.clone(),
                    });
                }
                return true;
            }
            false
        }
        SidePanelId::Analyzer => {
            let r = Rect::from_xywh(x, y, w, 24.0 * scale);
            if r.contains(pt) {
                st.analyzer_panel.rta_sixth_octave = !st.analyzer_panel.rta_sixth_octave;
                return true;
            }
            false
        }
        SidePanelId::Recording => {
            let btn_y = y + 44.0 * scale;
            let btn_w = ((w - 8.0 * scale) * 0.5).max(80.0 * scale);
            let rec_r = Rect::from_xywh(x, btn_y, btn_w, 26.0 * scale);
            let mrk_r = Rect::from_xywh(x + btn_w + 8.0 * scale, btn_y, btn_w, 26.0 * scale);
            let rep_r = Rect::from_xywh(x, btn_y + 32.0 * scale, btn_w, 26.0 * scale);
            let fmt_r = Rect::from_xywh(
                x + btn_w + 8.0 * scale,
                btn_y + 32.0 * scale,
                btn_w,
                26.0 * scale,
            );
            if rec_r.contains(pt) {
                if st.recording_panel.recording {
                    st.recording_panel.recording = false;
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::RecStop);
                    }
                } else {
                    st.recording_panel.recording = true;
                    if let Some(cb) = on_cmd {
                        cb(ShellCommand::RecStart {
                            format_float32: st.recording_panel.format_float32,
                            replay_seconds: st.recording_panel.replay_buffer_secs,
                        });
                    }
                }
                return true;
            }
            if mrk_r.contains(pt) {
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::RecMarker {
                        label: "UI Cue".to_string(),
                    });
                }
                return true;
            }
            if rep_r.contains(pt) {
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::RecSaveReplay {
                        format_float32: st.recording_panel.format_float32,
                    });
                }
                return true;
            }
            if fmt_r.contains(pt) {
                st.recording_panel.format_float32 = !st.recording_panel.format_float32;
                st.recording_panel.format_label = if st.recording_panel.format_float32 {
                    "BWF WAV / RF64 (32-bit Float)".to_string()
                } else {
                    "BWF WAV / RF64 (24-bit PCM)".to_string()
                };
                return true;
            }
            false
        }
        SidePanelId::Session => {
            let btn_w = ((w - 8.0 * scale) * 0.5).max(80.0 * scale);
            let save_r = Rect::from_xywh(x, y, btn_w, 26.0 * scale);
            let open_r = Rect::from_xywh(save_r.right + 8.0 * scale, y, btn_w, 26.0 * scale);
            if save_r.contains(pt) {
                st.session_dirty = false;
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::SessionSave);
                }
                return true;
            }
            if open_r.contains(pt) {
                if let Some(cb) = on_cmd {
                    cb(ShellCommand::SessionOpen);
                }
                return true;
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
                    tp.set_color(to_skia_color(if rule.active {
                        shell::TEXT_PRIMARY
                    } else {
                        shell::TEXT_DISABLED
                    }));
                    canvas.draw_str(
                        if rule.active {
                            format!("Rule {} | {} (collapsed)", rule.id, rule.trigger_ch_name)
                        } else {
                            format!("Rule {} (Empty - collapsed)", rule.id)
                        },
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
        SidePanelId::Remote => {
            let iface_r = Rect::from_xywh(x, y, w, 26.0 * scale);
            draw_card(canvas, iface_r, scale, shell::LINE);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Listen Interface",
                Point::new(x + 8.0 * scale, iface_r.center_y() + 3.5 * scale),
                &font_sm,
                &tp,
            );
            draw_right_mono(
                canvas,
                &st.remote_panel.bind_interface,
                iface_r.right - 8.0 * scale,
                iface_r.center_y() + 3.5 * scale,
                &font_mono,
                shell::ACCENT,
            );
            y += 32.0 * scale;

            // Deterministic pairing QR code matrix + TLS fingerprint
            let qr_box = Rect::from_xywh(x, y, w, 108.0 * scale);
            draw_card(canvas, qr_box, scale, shell::LINE);
            let qr_sz = 88.0 * scale;
            let qr_x = qr_box.left + 10.0 * scale;
            let qr_y = qr_box.top + 10.0 * scale;
            fill.set_color(to_skia_color(metal::TEXT_ON_OLED));
            canvas.draw_rect(Rect::from_xywh(qr_x, qr_y, qr_sz, qr_sz), &fill);
            let modules = 21_usize;
            let mod_px = qr_sz / modules as f32;
            fill.set_color(to_skia_color(shell::BG_BASE));
            let bytes = st.remote_panel.qr_payload.as_bytes();
            for row in 0..modules {
                for col in 0..modules {
                    let is_finder = (row < 7 && col < 7)
                        || (row < 7 && col >= modules - 7)
                        || (row >= modules - 7 && col < 7);
                    let dark = if is_finder {
                        let lr = row % (modules - 7);
                        let lc = col % (modules - 7);
                        let r_in = if row < 7 { row } else { lr };
                        let c_in = if col < 7 { col } else { lc };
                        r_in == 0
                            || r_in == 6
                            || c_in == 0
                            || c_in == 6
                            || (2..=4).contains(&r_in) && (2..=4).contains(&c_in)
                    } else {
                        let b_val = bytes[(row * modules + col) % bytes.len()];
                        ((b_val as usize + row * 3 + col * 5) & 1) == 1
                    };
                    if dark {
                        canvas.draw_rect(
                            Rect::from_xywh(
                                qr_x + col as f32 * mod_px,
                                qr_y + row as f32 * mod_px,
                                mod_px,
                                mod_px,
                            ),
                            &fill,
                        );
                    }
                }
            }
            let info_x = qr_x + qr_sz + 12.0 * scale;
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                format!("Pairing PIN: {}", st.remote_panel.pairing_pin),
                Point::new(info_x, qr_box.top + 26.0 * scale),
                &font_mono,
                &tp,
            );
            tp.set_color(to_skia_color(shell::STATE_OK));
            canvas.draw_str(
                "TLS 1.3 Active (DSDCP v2)",
                Point::new(info_x, qr_box.top + 48.0 * scale),
                &font_sm,
                &tp,
            );
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                &st.remote_panel.tls_fingerprint,
                Point::new(info_x, qr_box.top + 70.0 * scale),
                &font_mono,
                &tp,
            );
            y += 114.0 * scale;

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "PAIRED REMOTE CLIENTS",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            for c in &st.remote_panel.paired_clients {
                let r = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    &c.label,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &format!("{} | {}", c.role, c.endpoint_ip),
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::STATE_INFO,
                );
                y += 27.0 * scale;
            }
            tp.set_color(to_skia_color(shell::STATE_WARN));
            for fail in &st.remote_panel.failed_attempts {
                canvas.draw_str(
                    format!("Failed auth: {fail}"),
                    Point::new(x, y + 14.0 * scale),
                    &font_mono,
                    &tp,
                );
                y += 18.0 * scale;
            }
        }
        SidePanelId::Plugins => {
            let cw = ((w - 28.0 * scale) / 8.0).max(28.0 * scale);
            for ch in 0..8 {
                let r = Rect::from_xywh(x + ch as f32 * (cw + 4.0 * scale), y, cw, 22.0 * scale);
                draw_btn(
                    canvas,
                    r,
                    &format!("CH{}", ch + 1),
                    st.plugin_panel.selected_ch == ch,
                    scale,
                    &font_mono,
                    None,
                );
            }
            y += 28.0 * scale;

            let filt_w = (w * 0.66).max(120.0 * scale);
            let chab_w = (w - filt_w - 6.0 * scale).max(60.0 * scale);
            let inst_lbl = if st.plugin_panel.show_instruments_section {
                "FILTER: FX + INST"
            } else {
                "FILTER: FX ONLY"
            };
            let inst_r = Rect::from_xywh(x, y, filt_w, 22.0 * scale);
            draw_btn(
                canvas,
                inst_r,
                inst_lbl,
                st.plugin_panel.show_instruments_section,
                scale,
                &font_reg,
                None,
            );
            let ch0 = st.plugin_panel.selected_ch.min(15);
            let ch_is_b = st.plugin_panel.channel_bank_b[ch0];
            let chab_r = Rect::from_xywh(x + filt_w + 6.0 * scale, y, chab_w, 22.0 * scale);
            draw_btn(
                canvas,
                chab_r,
                if ch_is_b { "CH A/B: B" } else { "CH A/B: A" },
                ch_is_b,
                scale,
                &font_mono,
                None,
            );
            y += 28.0 * scale;

            // Dedicated built-in 4-band EQ curve + Comp GR meter
            let eq_r = Rect::from_xywh(x, y, w, 102.0 * scale);
            draw_card(canvas, eq_r, scale, shell::LINE);
            let mid_y = eq_r.center_y();
            let mut gl = Paint::default();
            gl.set_color(to_skia_color(shell::LINE));
            gl.set_stroke_width(1.0 * scale);
            canvas.draw_line(
                Point::new(eq_r.left + 8.0 * scale, mid_y),
                Point::new(eq_r.right - 8.0 * scale, mid_y),
                &gl,
            );
            let mut pb = PathBuilder::new();
            let bands = st
                .plugin_panel
                .slots
                .first()
                .map(|s| s.eq_bands_db)
                .unwrap_or([0.0; 4]);
            for (i, &gain_db) in bands.iter().enumerate() {
                let bx =
                    eq_r.left + 26.0 * scale + i as f32 * ((eq_r.width() - 52.0 * scale) / 3.0);
                let by = mid_y - (gain_db / 12.0).clamp(-1.0, 1.0) * 34.0 * scale;
                if i == 0 {
                    pb.move_to(Point::new(bx, by));
                } else {
                    pb.line_to(Point::new(bx, by));
                }
                fill.set_color(to_skia_color(shell::ACCENT));
                canvas.draw_circle(Point::new(bx, by), 4.0 * scale, &fill);
            }
            let mut curve_p = Paint::default();
            curve_p.set_anti_alias(true);
            curve_p.set_style(PaintStyle::Stroke);
            curve_p.set_stroke_width(2.0 * scale);
            curve_p.set_color(to_skia_color(shell::ACCENT));
            canvas.draw_path(&pb.detach(), &curve_p);
            y += 110.0 * scale;

            for slot in &st.plugin_panel.slots {
                if slot.is_instrument && !st.plugin_panel.show_instruments_section {
                    continue;
                }
                let r = Rect::from_xywh(x, y, w, 26.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(if slot.bypassed {
                    shell::TEXT_DISABLED
                } else {
                    shell::TEXT_PRIMARY
                }));
                canvas.draw_str(
                    format!("{} (GR -{:.1} dB)", slot.name, slot.comp_gr_db),
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
                let gui_r = Rect::from_xywh(
                    x + w - 152.0 * scale,
                    y + 3.0 * scale,
                    40.0 * scale,
                    20.0 * scale,
                );
                let ab_r = Rect::from_xywh(
                    x + w - 108.0 * scale,
                    y + 3.0 * scale,
                    34.0 * scale,
                    20.0 * scale,
                );
                let byp_r = Rect::from_xywh(
                    x + w - 70.0 * scale,
                    y + 3.0 * scale,
                    36.0 * scale,
                    20.0 * scale,
                );
                let rem_r = Rect::from_xywh(
                    x + w - 30.0 * scale,
                    y + 3.0 * scale,
                    24.0 * scale,
                    20.0 * scale,
                );
                if !slot.is_builtin {
                    draw_btn(
                        canvas,
                        gui_r,
                        if slot.editor_open { "HIDE" } else { "GUI" },
                        slot.editor_open,
                        scale,
                        &font_mono,
                        None,
                    );
                }
                draw_btn(
                    canvas,
                    ab_r,
                    if slot.slot_b_active { "B" } else { "A" },
                    slot.slot_b_active,
                    scale,
                    &font_mono,
                    None,
                );
                draw_btn(
                    canvas,
                    byp_r,
                    "BYP",
                    slot.bypassed,
                    scale,
                    &font_mono,
                    if slot.bypassed {
                        Some(shell::STATE_WARN)
                    } else {
                        None
                    },
                );
                draw_btn(canvas, rem_r, "X", false, scale, &font_mono, None);
                y += 30.0 * scale;
            }
            if !st.plugin_panel.last_removed_notice.is_empty() {
                tp.set_color(to_skia_color(shell::STATE_INFO));
                canvas.draw_str(
                    &st.plugin_panel.last_removed_notice,
                    Point::new(x, y + 14.0 * scale),
                    &font_mono,
                    &tp,
                );
            }
        }
        SidePanelId::Performance => {
            let tog_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            draw_btn(
                canvas,
                tog_r,
                if st.perf_panel.developer_view {
                    "DEVELOPER VIEW ACTIVE (Click for User View)"
                } else {
                    "USER VIEW (Click for Developer Diagnostics)"
                },
                st.perf_panel.developer_view,
                scale,
                &font_sm,
                None,
            );
            y += 32.0 * scale;

            let summary = [
                ("Audio Processing Load", format!("{:.1} %", st.dsp_load_pct)),
                ("Audio Dropouts (Xruns)", format!("{}", st.xrun_count)),
                ("Path Latency (Total)", format!("{:.2} ms", st.latency_ms)),
                ("PDC Control Location", "Audio Devices (5.8)".to_string()),
            ];
            for (k, v) in summary {
                let r = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    k,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &v,
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::ACCENT,
                );
                y += 28.0 * scale;
            }

            // Live capture sources refreshed dynamically from strip states (fixes H6)
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "ACTIVE CAPTURE PATHS (LIVE)",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            for strip in st.strips.iter().take(4) {
                let r = Rect::from_xywh(x, y, w, 22.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    format!("CH {:02} ({})", strip.channel_number, strip.name),
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &strip.source_label,
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::STATE_OK,
                );
                y += 25.0 * scale;
            }

            if st.perf_panel.developer_view {
                y += 6.0 * scale;
                tp.set_color(to_skia_color(shell::STATE_WARN));
                canvas.draw_str(
                    format!("Policy: {}", st.perf_panel.policy_summary),
                    Point::new(x, y + 12.0 * scale),
                    &font_mono,
                    &tp,
                );
                y += 18.0 * scale;
                for (wi, &load) in st.perf_panel.worker_loads_pct.iter().enumerate() {
                    let r = Rect::from_xywh(x, y, w, 20.0 * scale);
                    draw_card(canvas, r, scale, shell::LINE);
                    tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                    canvas.draw_str(
                        format!("DSP Worker Thread #{wi}"),
                        Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                        &font_mono,
                        &tp,
                    );
                    draw_right_mono(
                        canvas,
                        &format!("{load:.1} %"),
                        r.right - 8.0 * scale,
                        r.center_y() + 3.5 * scale,
                        &font_mono,
                        shell::TEXT_SECONDARY,
                    );
                    y += 23.0 * scale;
                }
            }
        }
        SidePanelId::Audio => {
            let backends = [
                "WASAPI Shared",
                "WASAPI Exclusive",
                "WASAPI Low Latency",
                "DSD Virtual Device",
            ];
            let bw = ((w - 6.0 * scale) * 0.5).max(80.0 * scale);
            for (idx, bname) in backends.iter().enumerate() {
                let r = Rect::from_xywh(
                    x + (idx % 2) as f32 * (bw + 6.0 * scale),
                    y + (idx / 2) as f32 * 26.0 * scale,
                    bw,
                    22.0 * scale,
                );
                draw_btn(
                    canvas,
                    r,
                    bname,
                    st.audio_panel.backend == *bname,
                    scale,
                    &font_reg,
                    None,
                );
            }
            y += 58.0 * scale;

            let blocks = [64_u32, 128, 256, 480];
            let blkw = ((w - 18.0 * scale) / 4.0).max(40.0 * scale);
            for (i, &bs) in blocks.iter().enumerate() {
                let r = Rect::from_xywh(x + i as f32 * (blkw + 6.0 * scale), y, blkw, 22.0 * scale);
                draw_btn(
                    canvas,
                    r,
                    &format!("{bs} smp"),
                    st.audio_panel.block_size == bs,
                    scale,
                    &font_mono,
                    None,
                );
            }
            y += 30.0 * scale;

            let pdc_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            draw_btn(
                canvas,
                pdc_r,
                if st.audio_panel.pdc_enabled {
                    "Plugin Delay Compensation (PDC): ON"
                } else {
                    "Plugin Delay Compensation (PDC): OFF"
                },
                st.audio_panel.pdc_enabled,
                scale,
                &font_sm,
                None,
            );
            y += 30.0 * scale;

            if st.audio_panel.block_size >= 256 {
                let warn_r = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, warn_r, scale, shell::STATE_WARN);
                tp.set_color(to_skia_color(shell::STATE_WARN));
                canvas.draw_str(
                    "WARNING: Block >= 256 exceeds 10 ms preset recall target",
                    Point::new(x + 8.0 * scale, warn_r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                y += 30.0 * scale;
            }

            let asio_r = Rect::from_xywh(x, y, w, 22.0 * scale);
            draw_card(canvas, asio_r, scale, shell::LINE);
            tp.set_color(to_skia_color(shell::TEXT_DISABLED));
            canvas.draw_str(
                "ASIO: Blocked on Steinberg SDK approval (D-2 / M4-02)",
                Point::new(x + 8.0 * scale, asio_r.center_y() + 3.5 * scale),
                &font_reg,
                &tp,
            );
            y += 28.0 * scale;

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "SECONDARY DEVICES (FIFO & DRIFT)",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            for (dname, fifo, drift, xruns) in &st.audio_panel.secondary_devices {
                let r = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    dname,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &format!("FIFO {fifo:.0}% | {drift:+.2}ppm | {xruns}xr"),
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::STATE_OK,
                );
                y += 27.0 * scale;
            }

            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                "BROADCAST DELAY (STREAM MATRIX)",
                Point::new(x, y + 12.0 * scale),
                &font_sm,
                &tp,
            );
            y += 18.0 * scale;
            let dcard = Rect::from_xywh(x, y, w, 26.0 * scale);
            draw_card(
                canvas,
                dcard,
                scale,
                if st.audio_panel.delay_catching_up {
                    shell::STATE_WARN
                } else {
                    shell::LINE
                },
            );
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                &format!(
                    "{} ({})",
                    st.audio_panel.delay_bus.to_uppercase(),
                    if st.audio_panel.delay_catching_up {
                        "CATCHING UP <=4%"
                    } else {
                        "LOCKED"
                    }
                ),
                Point::new(x + 8.0 * scale, dcard.center_y() + 3.5 * scale),
                &font_reg,
                &tp,
            );
            draw_right_mono(
                canvas,
                &format!(
                    "{:.1}s / {:.1}s",
                    st.audio_panel.delay_current_sec, st.audio_panel.delay_target_sec
                ),
                dcard.right - 8.0 * scale,
                dcard.center_y() + 3.5 * scale,
                &font_mono,
                if st.audio_panel.delay_catching_up {
                    shell::STATE_WARN
                } else {
                    shell::ACCENT
                },
            );
            y += 30.0 * scale;
            let presets = [0.0_f32, 7.0, 10.0, 30.0];
            let pw = ((w - 18.0 * scale) / 4.0).max(40.0 * scale);
            for (i, &sec) in presets.iter().enumerate() {
                let r = Rect::from_xywh(x + i as f32 * (pw + 6.0 * scale), y, pw, 22.0 * scale);
                let active = (st.audio_panel.delay_target_sec - sec).abs() < 0.05;
                draw_btn(
                    canvas,
                    r,
                    &format!("{sec:.0}s"),
                    active,
                    scale,
                    &font_mono,
                    None,
                );
            }
            y += 26.0 * scale;
            draw_btn(
                canvas,
                Rect::from_xywh(x, y, w, 24.0 * scale),
                &format!("DUMP (-{:.1}s)", st.audio_panel.delay_dump_sec),
                st.audio_panel.delay_current_sec > 0.5,
                scale,
                &font_sm,
                if st.audio_panel.delay_current_sec > 0.5 {
                    Some(shell::STATE_REC)
                } else {
                    None
                },
            );
        }
        SidePanelId::Analyzer => {
            let mode_r = Rect::from_xywh(x, y, w, 24.0 * scale);
            draw_btn(
                canvas,
                mode_r,
                if st.analyzer_panel.rta_sixth_octave {
                    format!("{} | RTA 1/6 OCTAVE", st.analyzer_panel.source_label)
                } else {
                    format!("{} | RTA 1/3 OCTAVE", st.analyzer_panel.source_label)
                }
                .as_str(),
                true,
                scale,
                &font_sm,
                None,
            );
            y += 30.0 * scale;

            // RTA bar graph
            let rta_r = Rect::from_xywh(x, y, w, 120.0 * scale);
            draw_card(canvas, rta_r, scale, shell::LINE);
            let n_bars = if st.analyzer_panel.rta_sixth_octave {
                24
            } else {
                12
            };
            let bw = ((rta_r.width() - 16.0 * scale) / n_bars as f32).max(3.0 * scale);
            for i in 0..n_bars {
                let db = st.analyzer_panel.bands_db[i % st.analyzer_panel.bands_db.len()];
                let frac = ((db + 60.0) / 60.0).clamp(0.05, 1.0);
                let bh = frac * (rta_r.height() - 16.0 * scale);
                fill.set_color(to_skia_color_alpha(shell::STATE_INFO, 0.85));
                canvas.draw_rect(
                    Rect::from_xywh(
                        rta_r.left + 8.0 * scale + i as f32 * bw,
                        rta_r.bottom - 8.0 * scale - bh,
                        (bw - 2.0 * scale).max(2.0),
                        bh,
                    ),
                    &fill,
                );
            }
            y += 126.0 * scale;

            // Phase correlation meter (-1 .. 0 .. +1)
            let corr_r = Rect::from_xywh(x, y, w, 28.0 * scale);
            draw_card(canvas, corr_r, scale, shell::LINE);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Phase Correlation",
                Point::new(x + 8.0 * scale, corr_r.center_y() + 3.5 * scale),
                &font_sm,
                &tp,
            );
            draw_right_mono(
                canvas,
                &format!("{:+.2}", st.analyzer_panel.correlation),
                corr_r.right - 8.0 * scale,
                corr_r.center_y() + 3.5 * scale,
                &font_mono,
                shell::STATE_OK,
            );
            y += 34.0 * scale;

            // Goniometer vectorscope enclosure
            let gonio_r = Rect::from_xywh(x, y, w, 120.0 * scale);
            draw_card(canvas, gonio_r, scale, shell::LINE);
            let cx_g = gonio_r.center_x();
            let cy_g = gonio_r.center_y();
            let rad = 44.0 * scale;
            let mut gstroke = Paint::default();
            gstroke.set_anti_alias(true);
            gstroke.set_style(PaintStyle::Stroke);
            gstroke.set_stroke_width(1.0 * scale);
            gstroke.set_color(to_skia_color(shell::LINE));
            canvas.draw_circle(Point::new(cx_g, cy_g), rad, &gstroke);
            canvas.draw_line(
                Point::new(cx_g - rad, cy_g),
                Point::new(cx_g + rad, cy_g),
                &gstroke,
            );
            canvas.draw_line(
                Point::new(cx_g, cy_g - rad),
                Point::new(cx_g, cy_g + rad),
                &gstroke,
            );
            let mut vec_p = Paint::default();
            vec_p.set_anti_alias(true);
            vec_p.set_color(to_skia_color(metal::METER_GREEN));
            for i in 0..24 {
                let a = (i as f32) * 0.26;
                let vx = cx_g + a.sin() * rad * 0.35;
                let vy = cy_g - a.cos() * rad * 0.72;
                canvas.draw_circle(Point::new(vx, vy), 1.8 * scale, &vec_p);
            }
        }
        SidePanelId::Recording => {
            let status_r = Rect::from_xywh(x, y, w, 38.0 * scale);
            let border_col = if st.recording_panel.disk_slow_alarm {
                shell::STATE_WARN
            } else if st.recording_panel.recording {
                shell::STATE_REC
            } else {
                shell::STATE_OK
            };
            draw_card(canvas, status_r, scale, border_col);
            tp.set_color(to_skia_color(border_col));
            let hdr_txt = if st.recording_panel.disk_slow_alarm {
                "DISK SLOW ALARM (RING OVERRUN)"
            } else if st.recording_panel.recording {
                if st.recording_panel.is_rf64 {
                    "RECORDING ACTIVE [RF64]"
                } else {
                    "RECORDING ACTIVE [BWF]"
                }
            } else {
                "RECORDER READY (IDLE)"
            };
            canvas.draw_str(
                hdr_txt,
                Point::new(x + 8.0 * scale, status_r.top + 14.0 * scale),
                &font_mono,
                &tp,
            );
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            let sub_txt = format!(
                "{} smp | Replay {} smp",
                st.recording_panel.frames_written, st.recording_panel.replay_buffered_frames
            );
            canvas.draw_str(
                &sub_txt,
                Point::new(x + 8.0 * scale, status_r.top + 29.0 * scale),
                &font_reg,
                &tp,
            );
            y += 44.0 * scale;

            let btn_w = ((w - 8.0 * scale) * 0.5).max(80.0 * scale);
            let rec_r = Rect::from_xywh(x, y, btn_w, 26.0 * scale);
            let mrk_r = Rect::from_xywh(x + btn_w + 8.0 * scale, y, btn_w, 26.0 * scale);
            draw_btn(
                canvas,
                rec_r,
                if st.recording_panel.recording {
                    "REC STOP"
                } else {
                    "REC START"
                },
                st.recording_panel.recording,
                scale,
                &font_sm,
                if st.recording_panel.recording {
                    Some(shell::STATE_REC)
                } else {
                    None
                },
            );
            draw_btn(canvas, mrk_r, "DROP MARKER", false, scale, &font_sm, None);
            let rep_r = Rect::from_xywh(x, y + 32.0 * scale, btn_w, 26.0 * scale);
            let fmt_r = Rect::from_xywh(
                x + btn_w + 8.0 * scale,
                y + 32.0 * scale,
                btn_w,
                26.0 * scale,
            );
            draw_btn(canvas, rep_r, "SAVE REPLAY", false, scale, &font_sm, None);
            draw_btn(
                canvas,
                fmt_r,
                if st.recording_panel.format_float32 {
                    "FMT: 32-BIT FLT"
                } else {
                    "FMT: 24-BIT PCM"
                },
                false,
                scale,
                &font_sm,
                None,
            );
            y += 66.0 * scale;

            let info = [
                ("Format", st.recording_panel.format_label.clone()),
                (
                    "Replay Buffer",
                    if st.recording_panel.replay_enabled {
                        format!("{}s RAM Ring", st.recording_panel.replay_buffer_secs)
                    } else {
                        "Disabled".to_string()
                    },
                ),
            ];
            for (k, v) in info {
                let r = Rect::from_xywh(x, y, w, 24.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    k,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &v,
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::TEXT_SECONDARY,
                );
                y += 28.0 * scale;
            }
            for (trk, tap, armed) in &st.recording_panel.selected_tracks {
                let r = Rect::from_xywh(x, y, w, 22.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    trk,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                draw_right_mono(
                    canvas,
                    &format!("{tap} | {}", if *armed { "ARMED" } else { "OFF" }),
                    r.right - 8.0 * scale,
                    r.center_y() + 3.5 * scale,
                    &font_mono,
                    shell::TEXT_DISABLED,
                );
                y += 25.0 * scale;
            }
            for mk in st.recording_panel.markers.iter().rev().take(4) {
                let r = Rect::from_xywh(x, y, w, 20.0 * scale);
                draw_card(canvas, r, scale, shell::LINE);
                tp.set_color(to_skia_color(shell::STATE_INFO));
                canvas.draw_str(
                    mk,
                    Point::new(x + 8.0 * scale, r.center_y() + 3.0 * scale),
                    &font_mono,
                    &tp,
                );
                y += 23.0 * scale;
            }
        }
        SidePanelId::Session => {
            let btn_w = ((w - 8.0 * scale) * 0.5).max(80.0 * scale);
            draw_btn(
                canvas,
                Rect::from_xywh(x, y, btn_w, 26.0 * scale),
                "SAVE .DSD (Ctrl+S)",
                false,
                scale,
                &font_sm,
                None,
            );
            draw_btn(
                canvas,
                Rect::from_xywh(x + btn_w + 8.0 * scale, y, btn_w, 26.0 * scale),
                "OPEN .DSD (Ctrl+O)",
                false,
                scale,
                &font_sm,
                None,
            );
            y += 34.0 * scale;
            let r = Rect::from_xywh(x, y, w, 26.0 * scale);
            draw_card(canvas, r, scale, shell::LINE);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                "Active Session",
                Point::new(x + 8.0 * scale, r.center_y() + 3.5 * scale),
                &font_sm,
                &tp,
            );
            draw_right_mono(
                canvas,
                &st.session_name,
                r.right - 8.0 * scale,
                r.center_y() + 3.5 * scale,
                &font_mono,
                shell::ACCENT,
            );
        }
        _ => {}
    }
}

/// Renders one gallery PNG per panel (`5.1..5.11` + `Session`) for M5 review & CI (Accept: M5-10).
pub fn render_panel_gallery_snapshots(
    out_dir: &Path,
    base_state: &DesktopShellState,
) -> Result<Vec<(String, SnapshotResult)>, String> {
    std::fs::create_dir_all(out_dir).map_err(|e| format!("create_dir_all: {e}"))?;
    let mut results = Vec::new();
    for (idx, &pid) in SidePanelId::ALL.iter().enumerate() {
        let mut st = base_state.clone();
        st.panel_host.open_panel(pid);
        st.panel_host.detached = false;
        let slug = pid.key().to_ascii_lowercase().replace(' ', "_");
        let fname = format!("panel_{:02}_{slug}.png", idx + 1);
        let shared = Rc::new(RefCell::new(st));
        let res = render_offscreen_snapshot_png(&out_dir.join(&fname), 480, 720, 1.0, move |cx| {
            let target = Rc::new(RefCell::new(SidePanelHostTarget::default()));
            build_side_panel_host(cx, shared, target, true, None);
        })?;
        results.push((fname, res));
    }
    Ok(results)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plugin_panel_gui_button_emits_open_and_close_for_third_party_only() {
        let mut st = DesktopShellState::default();
        let emitted: Rc<RefCell<Vec<ShellCommand>>> = Rc::new(RefCell::new(Vec::new()));
        let emitted_c = Rc::clone(&emitted);
        let cb: ShellCommandCallback = Rc::new(move |cmd| {
            emitted_c.borrow_mut().push(cmd);
        });
        let b = BoundingBox {
            x: 0.0,
            y: 0.0,
            w: 480.0,
            h: 720.0,
        };

        // Built-in slot 1 at y=206..236 must not open a third-party GUI window.
        let builtin_gui_pt = Point::new(338.0, 219.0);
        assert!(!handle_detail_panel_click(
            SidePanelId::Plugins,
            &mut st,
            b,
            builtin_gui_pt,
            1.0,
            Some(&cb),
        ));
        assert!(emitted.borrow().is_empty());

        // Non-builtin slot 4 ("VST3 Reverb") at y=296..326 toggles GUI open & close.
        let third_party_gui_pt = Point::new(338.0, 309.0);
        assert!(handle_detail_panel_click(
            SidePanelId::Plugins,
            &mut st,
            b,
            third_party_gui_pt,
            1.0,
            Some(&cb),
        ));
        assert!(st.plugin_panel.slots[3].editor_open);
        assert!(handle_detail_panel_click(
            SidePanelId::Plugins,
            &mut st,
            b,
            third_party_gui_pt,
            1.0,
            Some(&cb),
        ));
        assert!(!st.plugin_panel.slots[3].editor_open);

        let cmds = emitted.borrow();
        assert_eq!(
            *cmds,
            vec![
                ShellCommand::OpenPluginEditor {
                    ch_1_based: 1,
                    slot_1_based: 4,
                },
                ShellCommand::ClosePluginEditor {
                    ch_1_based: 1,
                    slot_1_based: 4,
                },
            ]
        );
    }

    #[test]
    fn ducking_panel_header_toggles_vad_mode_and_emits_duck_rule_set() {
        let mut st = DesktopShellState::default();
        let emitted: Rc<RefCell<Vec<ShellCommand>>> = Rc::new(RefCell::new(Vec::new()));
        let emitted_c = Rc::clone(&emitted);
        let cb: ShellCommandCallback = Rc::new(move |cmd| {
            emitted_c.borrow_mut().push(cmd);
        });
        let b = BoundingBox {
            x: 0.0,
            y: 0.0,
            w: 480.0,
            h: 720.0,
        };

        // Rule 1 is active and expanded at y=38..62; header click flips VAD -> Level and emits DuckRuleSet
        assert!(st.ducking_panel.rules[0].active);
        assert!(st.ducking_panel.rules[0].expanded);
        assert!(st.ducking_panel.rules[0].use_vad_trigger);

        let r1_hdr = Point::new(80.0, 48.0);
        assert!(handle_detail_panel_click(
            SidePanelId::Ducking,
            &mut st,
            b,
            r1_hdr,
            1.0,
            Some(&cb),
        ));
        assert!(!st.ducking_panel.rules[0].use_vad_trigger);

        // Locking the surface blocks further VAD flips on rule 1
        st.surface_locked = true;
        assert!(handle_detail_panel_click(
            SidePanelId::Ducking,
            &mut st,
            b,
            r1_hdr,
            1.0,
            Some(&cb),
        ));
        assert!(!st.ducking_panel.rules[0].use_vad_trigger);

        let cmds = emitted.borrow();
        assert_eq!(
            *cmds,
            vec![ShellCommand::DuckRuleSet {
                rule: 1,
                enabled: None,
                use_vad: Some(false),
            }]
        );
    }
}
