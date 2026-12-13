use crate::meter::{advance_meter_bank, MeterState};
use crate::spike::{process_cpu_seconds, thread_cpu_seconds};
use crate::strip::{fader_db_to_norm, StripWidgetState};
use dsd_tokens::{metal, shell, RgbaColor};
use egui::{
    Align2, CentralPanel, Color32, CornerRadius, FontData, FontDefinitions, FontFamily, FontId,
    Frame, Margin, Painter, Pos2, Rect, Sense, Stroke, StrokeKind, Vec2, ViewportBuilder,
    ViewportCommand, ViewportId,
};
use image::{ImageFormat, RgbaImage};
use std::f32::consts::TAU;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

fn to_egui_color(c: RgbaColor) -> Color32 {
    Color32::from_rgba_unmultiplied(c.r, c.g, c.b, c.a)
}

fn setup_egui_fonts(ctx: &egui::Context) {
    let mut defs = FontDefinitions::empty();
    defs.font_data.insert(
        "inter_semibold".to_owned(),
        Arc::new(FontData::from_static(dsd_tokens::fonts::INTER_SEMIBOLD)),
    );
    defs.font_data.insert(
        "inter_regular".to_owned(),
        Arc::new(FontData::from_static(dsd_tokens::fonts::INTER_REGULAR)),
    );
    defs.font_data.insert(
        "mono_medium".to_owned(),
        Arc::new(FontData::from_static(
            dsd_tokens::fonts::JETBRAINS_MONO_MEDIUM,
        )),
    );
    defs.font_data.insert(
        "mono_bold".to_owned(),
        Arc::new(FontData::from_static(
            dsd_tokens::fonts::JETBRAINS_MONO_BOLD,
        )),
    );
    defs.families.insert(
        FontFamily::Proportional,
        vec!["inter_semibold".to_owned(), "inter_regular".to_owned()],
    );
    defs.families.insert(
        FontFamily::Monospace,
        vec!["mono_medium".to_owned(), "mono_bold".to_owned()],
    );
    ctx.set_fonts(defs);
}

fn draw_egui_stereo_meter(painter: &Painter, rect: Rect, m: MeterState) {
    let corner = CornerRadius::same(2);
    painter.rect_filled(rect, corner, to_egui_color(metal::OLED_BLACK));
    let pad = 2.0;
    let gap = 2.0;
    let col_w = ((rect.width() - pad * 2.0 - gap) * 0.5).max(1.0);
    let inner_h = (rect.height() - pad * 2.0).max(4.0);
    let top_y = rect.top() + pad;
    let col_l = Rect::from_min_size(
        Pos2::new(rect.left() + pad, top_y),
        Vec2::new(col_w, inner_h),
    );
    let col_r = Rect::from_min_size(
        Pos2::new(rect.left() + pad + col_w + gap, top_y),
        Vec2::new(col_w, inner_h),
    );

    painter.rect_filled(col_l, 0, to_egui_color(shell::BG_RAISED));
    painter.rect_filled(col_r, 0, to_egui_color(shell::BG_RAISED));

    for (col, level, hold) in [(col_l, m.peak_l, m.hold_l), (col_r, m.peak_r, m.hold_r)] {
        let lvl = level.clamp(0.0, 1.0);
        let h = col.height();
        let bottom = col.bottom();

        let green_top = lvl.min(0.72);
        if green_top > 0.005 {
            let gh = green_top * h;
            painter.rect_filled(
                Rect::from_min_max(Pos2::new(col.left(), bottom - gh), col.right_bottom()),
                0,
                to_egui_color(metal::METER_GREEN),
            );
        }
        if lvl > 0.72 {
            let y0 = bottom - lvl.min(0.90) * h;
            let y1 = bottom - 0.72 * h;
            painter.rect_filled(
                Rect::from_min_max(Pos2::new(col.left(), y0), Pos2::new(col.right(), y1)),
                0,
                to_egui_color(metal::METER_YELLOW),
            );
        }
        if lvl > 0.90 {
            let r0 = bottom - lvl * h;
            let r1 = bottom - 0.90 * h;
            painter.rect_filled(
                Rect::from_min_max(Pos2::new(col.left(), r0), Pos2::new(col.right(), r1)),
                0,
                to_egui_color(metal::METER_RED),
            );
        }
        if hold > 0.04 {
            let hy = (bottom - hold.clamp(0.0, 1.0) * h).clamp(col.top(), bottom - 2.0);
            let hcol = if hold > 0.90 {
                metal::METER_RED
            } else if hold > 0.72 {
                metal::METER_YELLOW
            } else {
                metal::METER_GREEN
            };
            painter.rect_filled(
                Rect::from_min_size(Pos2::new(col.left(), hy), Vec2::new(col.width(), 2.0)),
                0,
                to_egui_color(hcol),
            );
        }
    }

    let step = inner_h / 16.0;
    let gap_col = to_egui_color(metal::OLED_BLACK);
    for s in 1..16 {
        let sy = top_y + (s as f32) * step;
        painter.line_segment(
            [
                Pos2::new(rect.left() + pad, sy),
                Pos2::new(rect.right() - pad, sy),
            ],
            Stroke::new(1.0, gap_col),
        );
    }
}

fn draw_egui_strip(ui: &mut egui::Ui, rect: Rect, st: &StripWidgetState) {
    let p = ui.painter_at(rect);
    let r = dsd_tokens::layout::CORNER_RADIUS_PX as u8;
    p.rect_filled(
        rect,
        CornerRadius::same(r),
        to_egui_color(metal::CONSOLE_STRIP_BG),
    );
    p.rect_stroke(
        rect,
        CornerRadius::same(r),
        Stroke::new(1.0, to_egui_color(metal::CONSOLE_BEVEL)),
        StrokeKind::Inside,
    );

    let pad = 8.0;
    let inner_w = rect.width() - pad * 2.0;
    let x0 = rect.left() + pad;
    let y0 = rect.top() + pad;

    let header = Rect::from_min_size(Pos2::new(x0, y0), Vec2::new(inner_w, 40.0));
    p.rect_filled(
        header,
        CornerRadius::same(r),
        to_egui_color(metal::CONSOLE_PANEL_BG),
    );
    p.text(
        Pos2::new(header.left() + 6.0, header.top() + 8.0),
        Align2::LEFT_TOP,
        format!("CH{:02} {}", st.channel_number, st.name),
        FontId::new(12.0, FontFamily::Proportional),
        to_egui_color(metal::TEXT_PRIMARY),
    );
    p.text(
        Pos2::new(header.left() + 6.0, header.top() + 24.0),
        Align2::LEFT_TOP,
        &st.source_label,
        FontId::new(11.0, FontFamily::Proportional),
        to_egui_color(metal::TEXT_SECONDARY),
    );

    // Rotary knob
    let knob_r = 22.0;
    let kcx = x0 + inner_w * 0.5;
    let kcy = header.bottom() + 8.0 + knob_r;
    p.circle_filled(
        Pos2::new(kcx, kcy),
        knob_r - 4.0,
        to_egui_color(metal::CONSOLE_DARK_BG),
    );
    p.circle_stroke(
        Pos2::new(kcx, kcy),
        knob_r - 4.0,
        Stroke::new(1.0, to_egui_color(metal::TEXT_SECONDARY)),
    );
    let ang = -std::f32::consts::FRAC_PI_2 + st.pan.clamp(-1.0, 1.0) * (TAU * 0.375);
    p.line_segment(
        [
            Pos2::new(kcx + 3.0 * ang.cos(), kcy + 3.0 * ang.sin()),
            Pos2::new(
                kcx + (knob_r - 6.0) * ang.cos(),
                kcy + (knob_r - 6.0) * ang.sin(),
            ),
        ],
        Stroke::new(2.0, to_egui_color(metal::OLED_BLACK)),
    );

    // Mute/Solo buttons
    let btn_y = header.bottom() + 72.0;
    let btn_w = (inner_w - 6.0) * 0.5;
    let mute_r = Rect::from_min_size(Pos2::new(x0, btn_y), Vec2::new(btn_w, 22.0));
    let solo_r = Rect::from_min_size(Pos2::new(x0 + btn_w + 6.0, btn_y), Vec2::new(btn_w, 22.0));
    for (br, txt, active, col) in [
        (mute_r, "M", st.muted, metal::ACCENT_RED),
        (solo_r, "S", st.solo, metal::ACCENT_AMBER),
    ] {
        p.rect_filled(
            br,
            CornerRadius::same(r),
            to_egui_color(if active { col } else { metal::BUTTON_OFF_BG }),
        );
        p.text(
            br.center(),
            Align2::CENTER_CENTER,
            txt,
            FontId::new(12.0, FontFamily::Proportional),
            to_egui_color(if active {
                metal::TEXT_ON_OLED
            } else {
                metal::TEXT_PRIMARY
            }),
        );
    }

    // OLED readout at bottom
    let oled = Rect::from_min_size(
        Pos2::new(x0, rect.bottom() - pad - 24.0),
        Vec2::new(inner_w, 24.0),
    );
    p.rect_filled(
        oled,
        CornerRadius::same(r),
        to_egui_color(metal::OLED_BLACK),
    );
    p.text(
        Pos2::new(oled.left() + 8.0, oled.center().y),
        Align2::LEFT_CENTER,
        format!("{:+.1} dB", st.fader_db),
        FontId::new(12.0, FontFamily::Monospace),
        to_egui_color(if st.fader_db > 0.0 {
            shell::ACCENT
        } else {
            metal::TEXT_ON_OLED
        }),
    );

    // Vertical Fader + Meter
    let ctl_top = btn_y + 32.0;
    let ctl_h = (oled.top() - 8.0 - ctl_top).max(48.0);
    let meter_r = Rect::from_min_size(
        Pos2::new(x0 + inner_w - 20.0, ctl_top),
        Vec2::new(20.0, ctl_h),
    );
    draw_egui_stereo_meter(&p, meter_r, st.meter);

    let fader_w = inner_w - 28.0;
    let track_x = x0 + fader_w * 0.5 + 6.0;
    let track_top = ctl_top + 12.0;
    let track_bottom = ctl_top + ctl_h - 12.0;
    p.rect_filled(
        Rect::from_min_max(
            Pos2::new(track_x - 3.0, track_top),
            Pos2::new(track_x + 3.0, track_bottom),
        ),
        CornerRadius::same(2),
        to_egui_color(metal::OLED_BLACK),
    );
    let cap_y = track_bottom - fader_db_to_norm(st.fader_db) * (track_bottom - track_top);
    let cap_r = Rect::from_center_size(Pos2::new(track_x, cap_y), Vec2::new(24.0, 22.0));
    p.rect_filled(
        cap_r,
        CornerRadius::same(3),
        to_egui_color(metal::BUTTON_OFF_BG),
    );
    p.line_segment(
        [
            Pos2::new(cap_r.left() + 3.0, cap_y),
            Pos2::new(cap_r.right() - 3.0, cap_y),
        ],
        Stroke::new(2.0, to_egui_color(shell::ACCENT)),
    );
}

fn draw_egui_meter_bank_cached(
    ui: &mut egui::Ui,
    rect: Rect,
    meters: &[MeterState],
    titles: &[Arc<egui::Galley>],
    dbs: &[Arc<egui::Galley>],
) {
    let p = ui.painter_at(rect);
    let cols = if rect.width() >= 1320.0 {
        20usize
    } else if rect.width() >= 860.0 {
        10
    } else {
        8
    };
    let rows = meters.len().div_ceil(cols);
    let pad = 8.0;
    let gap = 8.0;
    let cw = ((rect.width() - pad * 2.0 - gap * (cols.saturating_sub(1) as f32)) / cols as f32)
        .max(24.0);
    let ch = ((rect.height() - pad * 2.0 - gap * (rows.saturating_sub(1) as f32)) / rows as f32)
        .max(48.0);
    let r = dsd_tokens::layout::CORNER_RADIUS_PX as u8;

    for (i, m) in meters.iter().enumerate() {
        let col = i % cols;
        let row = i / cols;
        let x = rect.left() + pad + col as f32 * (cw + gap);
        let y = rect.top() + pad + row as f32 * (ch + gap);
        let card = Rect::from_min_size(Pos2::new(x, y), Vec2::new(cw, ch));
        p.rect_filled(card, CornerRadius::same(r), to_egui_color(shell::BG_PANEL));
        p.rect_stroke(
            card,
            CornerRadius::same(r),
            Stroke::new(
                1.0,
                to_egui_color(if m.clip {
                    shell::STATE_ALARM
                } else {
                    shell::LINE
                }),
            ),
            StrokeKind::Inside,
        );
        if let Some(tg) = titles.get(i) {
            p.galley(
                Pos2::new(x + 6.0, y + 6.0),
                tg.clone(),
                to_egui_color(shell::TEXT_SECONDARY),
            );
        }
        let m_w = (cw - 16.0).clamp(14.0, 28.0);
        let m_h = (ch - 42.0).max(16.0);
        let m_rect = Rect::from_min_size(
            Pos2::new(x + (cw - m_w) * 0.5, y + 20.0),
            Vec2::new(m_w, m_h),
        );
        draw_egui_stereo_meter(&p, m_rect, *m);
        let db_idx = (m.peak_db.round() as i32 + 60).clamp(0, 60) as usize;
        if let Some(dg) = dbs.get(db_idx) {
            p.galley(
                Pos2::new(x + 6.0, y + ch - 18.0),
                dg.clone(),
                to_egui_color(if m.clip {
                    shell::STATE_ALARM
                } else {
                    shell::TEXT_PRIMARY
                }),
            );
        }
    }
}

fn draw_egui_meter_bank(ui: &mut egui::Ui, rect: Rect, meters: &[MeterState]) {
    let p = ui.painter_at(rect);
    let cols = if rect.width() >= 1320.0 {
        20usize
    } else if rect.width() >= 860.0 {
        10
    } else {
        8
    };
    let rows = meters.len().div_ceil(cols);
    let pad = 8.0;
    let gap = 8.0;
    let cw = ((rect.width() - pad * 2.0 - gap * (cols.saturating_sub(1) as f32)) / cols as f32)
        .max(24.0);
    let ch = ((rect.height() - pad * 2.0 - gap * (rows.saturating_sub(1) as f32)) / rows as f32)
        .max(48.0);
    let r = dsd_tokens::layout::CORNER_RADIUS_PX as u8;

    for (i, m) in meters.iter().enumerate() {
        let col = i % cols;
        let row = i / cols;
        let x = rect.left() + pad + col as f32 * (cw + gap);
        let y = rect.top() + pad + row as f32 * (ch + gap);
        let card = Rect::from_min_size(Pos2::new(x, y), Vec2::new(cw, ch));
        p.rect_filled(card, CornerRadius::same(r), to_egui_color(shell::BG_PANEL));
        p.rect_stroke(
            card,
            CornerRadius::same(r),
            Stroke::new(
                1.0,
                to_egui_color(if m.clip {
                    shell::STATE_ALARM
                } else {
                    shell::LINE
                }),
            ),
            StrokeKind::Inside,
        );
        p.text(
            Pos2::new(x + 6.0, y + 6.0),
            Align2::LEFT_TOP,
            format!("CH{:02}", i + 1),
            FontId::new(11.0, FontFamily::Proportional),
            to_egui_color(shell::TEXT_SECONDARY),
        );
        let m_w = (cw - 16.0).clamp(14.0, 28.0);
        let m_h = (ch - 42.0).max(16.0);
        let m_rect = Rect::from_min_size(
            Pos2::new(x + (cw - m_w) * 0.5, y + 20.0),
            Vec2::new(m_w, m_h),
        );
        draw_egui_stereo_meter(&p, m_rect, *m);
        p.text(
            Pos2::new(x + 6.0, y + ch - 6.0),
            Align2::LEFT_BOTTOM,
            format!("{:+.0}d", m.peak_db),
            FontId::new(11.0, FontFamily::Monospace),
            to_egui_color(if m.clip {
                shell::STATE_ALARM
            } else {
                shell::TEXT_PRIMARY
            }),
        );
    }
}

struct EguiSpikeApp {
    meters: Arc<Mutex<Vec<MeterState>>>,
    strip: StripWidgetState,
    aux_meters: Arc<Mutex<Vec<MeterState>>>,
    start: Instant,
    warmup_frames: u32,
    measured_start: Option<Instant>,
    cpu_start: f64,
    thread_start: f64,
    draw_us: Vec<f64>,
    duration_secs: f32,
    two_windows: bool,
    forced_ppp: Option<f32>,
    win2_frames: Arc<Mutex<u32>>,
    final_summary: Arc<Mutex<Option<EguiBenchResult>>>,
    last_frame: Instant,
    snapshot_dir: Option<PathBuf>,
    screenshot_requested: bool,
    screenshot_saved: Arc<Mutex<Option<(u32, u32)>>>,
    empty_mode: bool,
    cached_titles: Vec<Arc<egui::Galley>>,
    cached_dbs: Vec<Arc<egui::Galley>>,
}

#[derive(Clone, Copy)]
struct EguiBenchResult {
    win1_frames: u32,
    win2_frames: u32,
    wall: f64,
    fps: f64,
    p50: f64,
    p99: f64,
    proc_cpu: f64,
    ui_cpu: f64,
}

impl eframe::App for EguiSpikeApp {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        let ctx = ui.ctx().clone();
        if let Some(ppp) = self.forced_ppp {
            ctx.set_pixels_per_point(ppp);
        }

        if let Some(dir) = &self.snapshot_dir {
            if !self.screenshot_requested {
                self.screenshot_requested = true;
                let target_path = dir.join("egui_hidden_1280x720.png");
                let saved = self.screenshot_saved.clone();
                let ctx_cb = ctx.clone();
                ctx.request_screenshot(move |img: Arc<egui::ColorImage>| {
                    let w = img.width() as u32;
                    let h = img.height() as u32;
                    if let Some(buf) = RgbaImage::from_raw(w, h, img.as_raw().to_vec()) {
                        let _ = std::fs::create_dir_all(target_path.parent().unwrap());
                        let _ = buf.save_with_format(&target_path, ImageFormat::Png);
                        *saved.lock().unwrap() = Some((w, h));
                    }
                    ctx_cb.send_viewport_cmd(ViewportCommand::Close);
                });
            }
            if self.screenshot_saved.lock().unwrap().is_some() {
                ctx.send_viewport_cmd(ViewportCommand::Close);
            }
        }

        let elapsed = self.start.elapsed().as_secs_f32();
        let dt = self.last_frame.elapsed().as_secs_f32().clamp(0.001, 0.05);
        self.last_frame = Instant::now();

        {
            let mut m = self.meters.lock().unwrap();
            advance_meter_bank(&mut m, elapsed, dt);
            self.strip.meter = m[0];
        }
        self.strip.fader_db = -6.0 + 5.0 * (elapsed * 1.4).sin();
        self.strip.pan = 0.65 * (elapsed * 0.9).cos();

        {
            let mut am = self.aux_meters.lock().unwrap();
            advance_meter_bank(&mut am, elapsed + 0.4, dt);
        }

        let t0 = Instant::now();
        CentralPanel::default()
            .frame(Frame::new().fill(to_egui_color(shell::BG_BASE)).inner_margin(Margin::same(12)))
            .show(ui, |ui| {
                if self.empty_mode {
                    let avail = ui.available_rect_before_wrap();
                    let _ = ui.allocate_rect(avail, Sense::hover());
                    return;
                }
                if self.cached_titles.is_empty() {
                    let f_title = FontId::new(11.0, FontFamily::Proportional);
                    let f_mono = FontId::new(11.0, FontFamily::Monospace);
                    let p = ui.painter();
                    self.cached_titles = (1..=40)
                        .map(|i| p.layout_no_wrap(format!("CH{i:02}"), f_title.clone(), to_egui_color(shell::TEXT_SECONDARY)))
                        .collect();
                    self.cached_dbs = (-60..=0)
                        .map(|db| p.layout_no_wrap(format!("{db}d"), f_mono.clone(), to_egui_color(shell::TEXT_PRIMARY)))
                        .collect();
                }
                ui.label(
                    egui::RichText::new(
                        "DSD Mixer v2 | egui/wgpu M5-02 Spike (2560px / 200%, 40 Meters, 2 Windows)",
                    )
                    .size(14.0)
                    .color(to_egui_color(shell::TEXT_PRIMARY)),
                );
                ui.add_space(8.0);
                let avail = ui.available_rect_before_wrap();
                let strip_rect = Rect::from_min_size(avail.min, Vec2::new(124.0, avail.height()));
                let bank_rect = Rect::from_min_max(
                    Pos2::new(strip_rect.right() + 12.0, avail.top()),
                    avail.max,
                );
                draw_egui_strip(ui, strip_rect, &self.strip);
                let m = self.meters.lock().unwrap();
                draw_egui_meter_bank_cached(ui, bank_rect, &m, &self.cached_titles, &self.cached_dbs);
                let _ = ui.allocate_rect(avail, Sense::hover());
            });
        let paint_us = t0.elapsed().as_secs_f64() * 1e6;

        if self.two_windows && self.snapshot_dir.is_none() {
            let aux_m = self.aux_meters.clone();
            let w2_cnt = self.win2_frames.clone();
            ctx.show_viewport_deferred(
                ViewportId::from_hash_of("egui_aux_window"),
                ViewportBuilder::default()
                    .with_title("DSD Mixer egui Spike - Aux Meters (Window 2)")
                    .with_inner_size([720.0, 440.0])
                    .with_position([40.0, 40.0]),
                move |ui, _| {
                    CentralPanel::default()
                        .frame(
                            Frame::new()
                                .fill(to_egui_color(shell::BG_BASE))
                                .inner_margin(Margin::same(12)),
                        )
                        .show(ui, |ui| {
                            ui.label(
                                egui::RichText::new("Aux Meter Bridge Window (Window 2)")
                                    .size(14.0)
                                    .color(to_egui_color(shell::TEXT_PRIMARY)),
                            );
                            let avail = ui.available_rect_before_wrap();
                            let m = aux_m.lock().unwrap();
                            draw_egui_meter_bank(ui, avail, &m);
                            let _ = ui.allocate_rect(avail, Sense::hover());
                        });
                    *w2_cnt.lock().unwrap() += 1;
                },
            );
        }

        if self.snapshot_dir.is_none() {
            self.warmup_frames += 1;
            if self.warmup_frames == 15 {
                self.measured_start = Some(Instant::now());
                self.cpu_start = process_cpu_seconds();
                self.thread_start = thread_cpu_seconds();
                self.draw_us.clear();
                *self.win2_frames.lock().unwrap() = 0;
            } else if self.warmup_frames > 15 {
                self.draw_us.push(paint_us);
            }

            if elapsed >= self.duration_secs && self.draw_us.len() >= 120 {
                let wall = self
                    .measured_start
                    .map(|t| t.elapsed().as_secs_f64().max(1e-6))
                    .unwrap_or(1e-6);
                let proc_cpu = ((process_cpu_seconds() - self.cpu_start).max(0.0) / wall) * 100.0;
                let ui_cpu = ((thread_cpu_seconds() - self.thread_start).max(0.0) / wall) * 100.0;
                let f1 = self.draw_us.len() as u32;
                let f2 = *self.win2_frames.lock().unwrap();
                let mut sorted = self.draw_us.clone();
                sorted.sort_by(|a, b| a.total_cmp(b));
                let p50 = sorted[(sorted.len() - 1) / 2];
                let p99 = sorted[((sorted.len() - 1) as f64 * 0.99).round() as usize];
                *self.final_summary.lock().unwrap() = Some(EguiBenchResult {
                    win1_frames: f1,
                    win2_frames: f2,
                    wall,
                    fps: f1 as f64 / wall,
                    p50,
                    p99,
                    proc_cpu: proc_cpu.max(0.0),
                    ui_cpu: ui_cpu.max(0.0),
                });
                ctx.send_viewport_cmd(ViewportCommand::Close);
                return;
            }
            ctx.request_repaint_after(Duration::from_millis(16));
        } else {
            ctx.send_viewport_cmd(ViewportCommand::RequestPaintWhileHidden);
            ctx.request_repaint();
        }
    }
}

pub fn run_egui_spike_bench(
    two_windows: bool,
    forced_ppp: Option<f32>,
    empty_mode: bool,
    win_w: f32,
    win_h: f32,
) -> Result<(), String> {
    let summary = Arc::new(Mutex::new(None));
    let summary_ret = summary.clone();
    let thread_ref = Arc::new(Mutex::new(0.0f64));
    let _ = thread_ref;

    let opts = eframe::NativeOptions {
        viewport: ViewportBuilder::default()
            .with_inner_size([win_w, win_h])
            .with_position([20.0, 20.0]),
        ..Default::default()
    };

    eframe::run_native(
        "DSD Mixer egui Spike",
        opts,
        Box::new(move |cc| {
            setup_egui_fonts(&cc.egui_ctx);
            let mut m = vec![MeterState::default(); 40];
            advance_meter_bank(&mut m, 0.5, 1.0 / 60.0);
            Ok(Box::new(EguiSpikeApp {
                meters: Arc::new(Mutex::new(m)),
                strip: StripWidgetState::default(),
                aux_meters: Arc::new(Mutex::new(vec![MeterState::default(); 8])),
                start: Instant::now(),
                warmup_frames: 0,
                measured_start: None,
                cpu_start: 0.0,
                thread_start: 0.0,
                draw_us: Vec::with_capacity(300),
                duration_secs: 2.5,
                two_windows,
                forced_ppp,
                win2_frames: Arc::new(Mutex::new(0)),
                final_summary: summary_ret.clone(),
                last_frame: Instant::now(),
                snapshot_dir: None,
                screenshot_requested: false,
                screenshot_saved: Arc::new(Mutex::new(None)),
                empty_mode,
                cached_titles: Vec::new(),
                cached_dbs: Vec::new(),
            }))
        }),
    )
    .map_err(|e| format!("eframe failed: {e}"))?;

    if let Some(res) = *summary.lock().unwrap() {
        println!(
            "EGUI_BENCH_OK empty={empty_mode} size={}x{} two_win={two_windows} scale={:?} win1_frames={} win2_frames={} wall_s={:.3} fps={:.2} paint_p50_us={:.1} paint_p99_us={:.1} proc_cpu_pct={:.2} ui_thread_pct={:.2}",
            win_w as u32,
            win_h as u32,
            forced_ppp.unwrap_or(1.0),
            res.win1_frames,
            res.win2_frames,
            res.wall,
            res.fps,
            res.p50,
            res.p99,
            res.proc_cpu,
            res.ui_cpu
        );
    }
    Ok(())
}

pub fn run_egui_hidden_snapshot(out_dir: &Path) -> Result<(), String> {
    let saved = Arc::new(Mutex::new(None));
    let saved_ret = saved.clone();
    let dir = out_dir.to_path_buf();

    let opts = eframe::NativeOptions {
        viewport: ViewportBuilder::default()
            .with_inner_size([1280.0, 720.0])
            .with_visible(false)
            .with_position([-32000.0, -32000.0]),
        ..Default::default()
    };

    eframe::run_native(
        "DSD Mixer egui Snapshot",
        opts,
        Box::new(move |cc| {
            setup_egui_fonts(&cc.egui_ctx);
            let mut m = vec![MeterState::default(); 40];
            advance_meter_bank(&mut m, 2.35, 1.0 / 60.0);
            let st = StripWidgetState {
                meter: m[0],
                ..Default::default()
            };
            Ok(Box::new(EguiSpikeApp {
                meters: Arc::new(Mutex::new(m)),
                strip: st,
                aux_meters: Arc::new(Mutex::new(vec![MeterState::default(); 8])),
                start: Instant::now(),
                warmup_frames: 0,
                measured_start: None,
                cpu_start: 0.0,
                thread_start: 0.0,
                draw_us: Vec::new(),
                duration_secs: 0.5,
                two_windows: false,
                forced_ppp: Some(1.0),
                win2_frames: Arc::new(Mutex::new(0)),
                final_summary: Arc::new(Mutex::new(None)),
                last_frame: Instant::now(),
                snapshot_dir: Some(dir),
                screenshot_requested: false,
                screenshot_saved: saved_ret,
                empty_mode: false,
                cached_titles: Vec::new(),
                cached_dbs: Vec::new(),
            }))
        }),
    )
    .map_err(|e| format!("eframe snapshot failed: {e}"))?;

    let outcome = match *saved.lock().unwrap() {
        Some((w, h)) => {
            println!(
                "EGUI_SNAPSHOT_OK path={} size={w}x{h}",
                out_dir.join("egui_hidden_1280x720.png").display()
            );
            Ok(())
        }
        None => Err("eframe hidden window closed without screenshot".to_string()),
    };
    outcome
}
