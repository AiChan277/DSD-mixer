use crate::fonts::{embedded_typefaces, make_font};
use crate::shell_state::{CrosspointMark, DestWarning, RoutingMatrixState};
use crate::topbar::draw_skia_warning_badge;
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::collections::BTreeMap;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Paint, PaintStyle, PathBuilder, Point, RRect, Rect};

#[derive(Clone, Debug)]
pub enum DisplayRow {
    GroupHeader {
        group: String,
        collapsed: bool,
        child_indices: Vec<usize>,
    },
    SourceItem {
        source_idx: usize,
    },
}

pub fn build_display_rows(state: &RoutingMatrixState) -> Vec<DisplayRow> {
    let mut grouped: BTreeMap<String, Vec<usize>> = BTreeMap::new();
    for (idx, src) in state.sources.iter().enumerate() {
        grouped.entry(src.group.clone()).or_default().push(idx);
    }

    let mut out = Vec::new();
    for (group, child_indices) in grouped {
        let collapsed = state.collapsed_groups.contains(&group);
        out.push(DisplayRow::GroupHeader {
            group,
            collapsed,
            child_indices: child_indices.clone(),
        });
        if !collapsed {
            for source_idx in child_indices {
                out.push(DisplayRow::SourceItem { source_idx });
            }
        }
    }
    out
}

pub fn group_cell_mark(
    state: &RoutingMatrixState,
    child_indices: &[usize],
    col: usize,
) -> CrosspointMark {
    let mut on_count = 0usize;
    for &r in child_indices {
        if state
            .sources
            .get(r)
            .and_then(|s| s.sends_enabled.get(col))
            .copied()
            .unwrap_or(false)
        {
            on_count += 1;
        }
    }
    if on_count == 0 {
        CrosspointMark::Empty
    } else if on_count == child_indices.len() {
        CrosspointMark::Routed
    } else {
        CrosspointMark::Partial
    }
}

pub struct RoutingMatrixView {
    state: Rc<RefCell<RoutingMatrixState>>,
}

impl RoutingMatrixView {
    pub fn new(cx: &mut Context, state: Rc<RefCell<RoutingMatrixState>>) -> Handle<'_, Self> {
        Self { state }
            .build(cx, |_| {})
            .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for RoutingMatrixView {
    fn element(&self) -> Option<&'static str> {
        Some("dhd-routing-matrix")
    }

    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev: &WindowEvent, _| {
            let b = cx.bounds();
            let scale = (cx.scale_factor()).max(1.0);
            let px = cx.mouse().cursor_x;
            let py = cx.mouse().cursor_y;

            let header_h = 44.0 * scale;
            let col_hdr_h = 152.0 * scale;
            let source_col_w = 240.0 * scale;
            let cell_sz = 36.0 * scale;
            let grid_top = b.y + header_h + col_hdr_h;
            let grid_left = b.x + source_col_w;

            match win_ev {
                WindowEvent::MouseMove(_, _) => {
                    let mut st = self.state.borrow_mut();
                    let rows = build_display_rows(&st);
                    if px >= grid_left && py >= grid_top {
                        let col = ((px - grid_left) / cell_sz) as usize;
                        let r_vis = ((py - grid_top) / cell_sz) as usize;
                        if col < st.dests.len() && r_vis < rows.len() {
                            st.focus_row = Some(r_vis);
                            st.focus_col = Some(col);
                            cx.needs_redraw();
                        }
                    }
                }
                WindowEvent::MouseDown(MouseButton::Left) => {
                    let mut st = self.state.borrow_mut();
                    // Check preset bar buttons
                    let btn_y = b.y + 8.0 * scale;
                    let btn_h = 28.0 * scale;
                    if py >= btn_y && py <= btn_y + btn_h {
                        let add_x = b.x + 312.0 * scale;
                        let exp_x = b.x + b.w - 190.0 * scale;
                        let col_x = b.x + b.w - 98.0 * scale;
                        if px >= add_x && px <= add_x + 98.0 * scale {
                            let idx = st.presets.len() + 1;
                            st.presets.push(format!("Matrix {idx}"));
                            st.active_preset_idx = st.presets.len() - 1;
                            st.modified = false;
                            cx.needs_redraw();
                            return;
                        }
                        if px >= exp_x && px < col_x {
                            st.collapsed_groups.clear();
                            cx.needs_redraw();
                            return;
                        }
                        if px >= col_x && px <= b.x + b.w - 8.0 * scale {
                            let mut all_groups: Vec<String> =
                                st.sources.iter().map(|s| s.group.clone()).collect();
                            all_groups.sort();
                            all_groups.dedup();
                            st.collapsed_groups = all_groups;
                            cx.needs_redraw();
                            return;
                        }
                    }

                    let rows = build_display_rows(&st);
                    if py >= grid_top {
                        let r_vis = ((py - grid_top) / cell_sz) as usize;
                        if r_vis < rows.len() {
                            if px < grid_left {
                                if let DisplayRow::GroupHeader { ref group, .. } = rows[r_vis] {
                                    if let Some(pos) =
                                        st.collapsed_groups.iter().position(|g| g == group)
                                    {
                                        st.collapsed_groups.remove(pos);
                                    } else {
                                        st.collapsed_groups.push(group.clone());
                                    }
                                    cx.needs_redraw();
                                }
                            } else {
                                let col = ((px - grid_left) / cell_sz) as usize;
                                if col < st.dests.len() {
                                    if let DisplayRow::SourceItem { source_idx } = rows[r_vis] {
                                        if let Some(cell) =
                                            st.sources[source_idx].sends_enabled.get_mut(col)
                                        {
                                            *cell = !*cell;
                                            st.modified = true;
                                        }
                                    } else if let DisplayRow::GroupHeader {
                                        ref child_indices,
                                        ..
                                    } = rows[r_vis]
                                    {
                                        let target = group_cell_mark(&st, child_indices, col)
                                            != CrosspointMark::Routed;
                                        for &si in child_indices {
                                            if let Some(cell) =
                                                st.sources[si].sends_enabled.get_mut(col)
                                            {
                                                *cell = target;
                                            }
                                        }
                                        st.modified = true;
                                    }
                                    st.focus_row = Some(r_vis);
                                    st.focus_col = Some(col);
                                    cx.needs_redraw();
                                }
                            }
                        }
                    }
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = (cx.scale_factor()).max(1.0);
        let st = self.state.borrow();
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_md = make_font(&tf.inter_semibold, 12.0 * scale);
        let font_mono = make_font(&tf.mono_medium, 11.0 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        let mut text_p = Paint::default();
        text_p.set_anti_alias(true);

        // Panel background + border
        fill.set_color(to_skia_color(shell::BG_PANEL));
        canvas.draw_rrect(
            RRect::new_rect_xy(Rect::from_xywh(b.x, b.y, b.w, b.h), r_px, r_px),
            &fill,
        );
        stroke.set_color(to_skia_color(shell::LINE));
        canvas.draw_rrect(
            RRect::new_rect_xy(Rect::from_xywh(b.x, b.y, b.w, b.h), r_px, r_px),
            &stroke,
        );

        // 1. Matrix Preset Bar Header
        let header_h = 44.0 * scale;
        let hdr_rect = Rect::from_xywh(b.x, b.y, b.w, header_h);
        fill.set_color(to_skia_color(shell::BG_RAISED));
        canvas.draw_rect(hdr_rect, &fill);
        canvas.draw_line(
            Point::new(b.x, b.y + header_h),
            Point::new(b.x + b.w, b.y + header_h),
            &stroke,
        );

        let preset_name = st
            .presets
            .get(st.active_preset_idx)
            .cloned()
            .unwrap_or_else(|| "Custom".to_string());
        let preset_disp = if st.modified {
            format!("PRESET: {} *", preset_name)
        } else {
            format!("PRESET: {}", preset_name)
        };
        let preset_box = Rect::from_xywh(
            b.x + 12.0 * scale,
            b.y + 8.0 * scale,
            220.0 * scale,
            28.0 * scale,
        );
        fill.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rrect(RRect::new_rect_xy(preset_box, r_px, r_px), &fill);
        canvas.draw_rrect(RRect::new_rect_xy(preset_box, r_px, r_px), &stroke);
        text_p.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            &preset_disp,
            Point::new(
                preset_box.left + 8.0 * scale,
                preset_box.center_y() + 4.0 * scale,
            ),
            &font_sm,
            &text_p,
        );

        draw_small_btn(
            canvas,
            Rect::from_xywh(
                preset_box.right + 6.0 * scale,
                b.y + 8.0 * scale,
                64.0 * scale,
                28.0 * scale,
            ),
            "RENAME",
            false,
            r_px,
            scale,
            &font_sm,
        );
        draw_small_btn(
            canvas,
            Rect::from_xywh(
                preset_box.right + 76.0 * scale,
                b.y + 8.0 * scale,
                98.0 * scale,
                28.0 * scale,
            ),
            "+ ADD PRESET",
            false,
            r_px,
            scale,
            &font_sm,
        );
        draw_small_btn(
            canvas,
            Rect::from_xywh(
                b.x + b.w - 190.0 * scale,
                b.y + 8.0 * scale,
                86.0 * scale,
                28.0 * scale,
            ),
            "EXPAND ALL",
            false,
            r_px,
            scale,
            &font_sm,
        );
        draw_small_btn(
            canvas,
            Rect::from_xywh(
                b.x + b.w - 98.0 * scale,
                b.y + 8.0 * scale,
                88.0 * scale,
                28.0 * scale,
            ),
            "COLLAPSE",
            false,
            r_px,
            scale,
            &font_sm,
        );

        // 2. Grouped Axes + Counts Header
        let col_hdr_h = 152.0 * scale;
        let source_col_w = 240.0 * scale;
        let cell_sz = 36.0 * scale;
        let grid_top = b.y + header_h + col_hdr_h;
        let grid_left = b.x + source_col_w;

        let corner_rect = Rect::from_xywh(b.x, b.y + header_h, source_col_w, col_hdr_h);
        fill.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rect(corner_rect, &fill);
        canvas.draw_rect(corner_rect, &stroke);

        text_p.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            format!("DESTINATIONS ({})", st.dests.len()),
            Point::new(b.x + 12.0 * scale, b.y + header_h + 24.0 * scale),
            &font_sm,
            &text_p,
        );
        canvas.draw_str(
            format!("SOURCES ({})", st.sources.len()),
            Point::new(b.x + 12.0 * scale, grid_top - 12.0 * scale),
            &font_md,
            &text_p,
        );

        // Vertical destination column headers + warnings (reserved top 26 px band above rotated text)
        for (c_idx, dest) in st.dests.iter().enumerate() {
            let cx_left = grid_left + (c_idx as f32) * cell_sz;
            if cx_left + cell_sz > b.x + b.w {
                break;
            }
            let col_hdr = Rect::from_xywh(cx_left, b.y + header_h, cell_sz, col_hdr_h);
            let is_focus_col = st.focus_col == Some(c_idx);
            fill.set_color(to_skia_color(if is_focus_col {
                shell::SURFACE_CROSSHAIR
            } else {
                shell::BG_RAISED
            }));
            canvas.draw_rect(col_hdr, &fill);
            canvas.draw_rect(col_hdr, &stroke);

            if dest.warning != DestWarning::None {
                draw_skia_warning_badge(
                    canvas,
                    Point::new(col_hdr.center_x(), col_hdr.top + 14.0 * scale),
                    11.0 * scale,
                    dest.warning == DestWarning::MutedWithLiveSends,
                );
            }

            canvas.save();
            canvas.clip_rect(
                Rect::from_xywh(
                    col_hdr.left,
                    col_hdr.top + 26.0 * scale,
                    col_hdr.width(),
                    col_hdr.height() - 28.0 * scale,
                ),
                None,
                Some(false),
            );
            canvas.translate((
                col_hdr.center_x() + 4.0 * scale,
                col_hdr.bottom - 8.0 * scale,
            ));
            canvas.rotate(-90.0, None);
            text_p.set_color(to_skia_color(if is_focus_col {
                shell::ACCENT
            } else {
                shell::TEXT_PRIMARY
            }));
            canvas.draw_str(&dest.label, Point::new(0.0, 0.0), &font_mono, &text_p);
            canvas.restore();
        }

        // 3. Rows + Crosspoints + Crosshair
        let rows = build_display_rows(&st);
        for (r_vis, row) in rows.iter().enumerate() {
            let ry = grid_top + (r_vis as f32) * cell_sz;
            if ry + cell_sz > b.y + b.h - 28.0 * scale {
                break;
            }
            let is_focus_row = st.focus_row == Some(r_vis);
            let hdr_cell = Rect::from_xywh(b.x, ry, source_col_w, cell_sz);
            let is_group = matches!(row, DisplayRow::GroupHeader { .. });
            fill.set_color(to_skia_color(if is_focus_row {
                shell::SURFACE_CROSSHAIR
            } else if is_group {
                shell::BG_RAISED
            } else {
                shell::BG_BASE
            }));
            canvas.draw_rect(hdr_cell, &fill);
            canvas.draw_rect(hdr_cell, &stroke);

            let (row_lbl, count_lbl) = match row {
                DisplayRow::GroupHeader {
                    group,
                    collapsed,
                    child_indices,
                } => (
                    format!(
                        "{} {}",
                        if *collapsed { "+" } else { "-" },
                        group.to_uppercase()
                    ),
                    format!("({})", child_indices.len()),
                ),
                DisplayRow::SourceItem { source_idx } => {
                    let s = &st.sources[*source_idx];
                    (
                        format!("  {}", s.label),
                        if s.live_mic {
                            "LIVE".to_string()
                        } else {
                            String::new()
                        },
                    )
                }
            };

            text_p.set_color(to_skia_color(if is_group {
                shell::TEXT_PRIMARY
            } else if is_focus_row {
                shell::ACCENT
            } else {
                shell::TEXT_SECONDARY
            }));
            canvas.draw_str(
                &row_lbl,
                Point::new(
                    hdr_cell.left + 10.0 * scale,
                    hdr_cell.center_y() + 4.0 * scale,
                ),
                &font_sm,
                &text_p,
            );
            if !count_lbl.is_empty() {
                text_p.set_color(to_skia_color(if count_lbl == "LIVE" {
                    shell::STATE_LIVE_BRIGHT
                } else {
                    shell::TEXT_DISABLED
                }));
                let (_, cb) = font_mono.measure_str(&count_lbl, Some(&text_p));
                canvas.draw_str(
                    &count_lbl,
                    Point::new(
                        hdr_cell.right - 8.0 * scale - cb.width(),
                        hdr_cell.center_y() + 4.0 * scale,
                    ),
                    &font_mono,
                    &text_p,
                );
            }

            for (c_idx, _dest) in st.dests.iter().enumerate() {
                let cx_left = grid_left + (c_idx as f32) * cell_sz;
                if cx_left + cell_sz > b.x + b.w {
                    break;
                }
                let cell_r = Rect::from_xywh(cx_left, ry, cell_sz, cell_sz);
                let is_focus_col = st.focus_col == Some(c_idx);
                let is_focus_cell = is_focus_row && is_focus_col;

                fill.set_color(to_skia_color(if is_focus_cell {
                    shell::ACCENT
                } else if is_focus_row || is_focus_col {
                    shell::SURFACE_CROSSHAIR
                } else {
                    shell::BG_BASE
                }));
                canvas.draw_rect(cell_r, &fill);
                canvas.draw_rect(cell_r, &stroke);

                let mark = match row {
                    DisplayRow::GroupHeader { child_indices, .. } => {
                        group_cell_mark(&st, child_indices, c_idx)
                    }
                    DisplayRow::SourceItem { source_idx } => {
                        if st.sources[*source_idx]
                            .sends_enabled
                            .get(c_idx)
                            .copied()
                            .unwrap_or(false)
                        {
                            CrosspointMark::Routed
                        } else {
                            CrosspointMark::Empty
                        }
                    }
                };

                let glyph_col = to_skia_color(if is_focus_cell {
                    shell::TEXT_ON_ACCENT
                } else if mark == CrosspointMark::Partial {
                    shell::STATE_YELLOW
                } else {
                    shell::STATE_OK
                });

                match mark {
                    CrosspointMark::Routed => {
                        let mut ck = PathBuilder::new();
                        let mx = cell_r.center_x();
                        let my = cell_r.center_y();
                        let sz = 6.0 * scale;
                        ck.move_to(Point::new(mx - sz * 0.9, my + 0.5 * scale));
                        ck.line_to(Point::new(mx - sz * 0.2, my + sz * 0.75));
                        ck.line_to(Point::new(mx + sz * 0.95, my - sz * 0.75));
                        let path = ck.detach();
                        let mut cp = Paint::default();
                        cp.set_anti_alias(true);
                        cp.set_style(PaintStyle::Stroke);
                        cp.set_stroke_width((2.0 * scale).max(1.5));
                        cp.set_color(glyph_col);
                        canvas.draw_path(&path, &cp);
                    }
                    CrosspointMark::Partial => {
                        let mut dp = Paint::default();
                        dp.set_anti_alias(true);
                        dp.set_color(glyph_col);
                        canvas.draw_circle(
                            Point::new(cell_r.center_x(), cell_r.center_y()),
                            4.0 * scale,
                            &dp,
                        );
                    }
                    CrosspointMark::Empty => {}
                }
            }
        }

        // Selected focus / destination warning footer inside RoutingMatrix
        let info_h = 28.0 * scale;
        let info_r = Rect::from_xywh(b.x + 1.0, b.y + b.h - info_h, b.w - 2.0, info_h - 1.0);
        fill.set_color(to_skia_color(shell::BG_RAISED));
        canvas.draw_rect(info_r, &fill);
        canvas.draw_line(
            Point::new(info_r.left, info_r.top),
            Point::new(info_r.right, info_r.top),
            &stroke,
        );
        let focus_summary = match (st.focus_row, st.focus_col) {
            (Some(r), Some(c)) if c < st.dests.len() => {
                let dest = &st.dests[c];
                let warn_note = match dest.warning {
                    DestWarning::MonitorMicEcho => {
                        " | WARNING: Live mic routed to monitor (echo risk)"
                    }
                    DestWarning::MutedWithLiveSends => {
                        " | WARNING: Destination muted with active sends"
                    }
                    DestWarning::OfflineDevice => " | WARNING: Assigned audio device offline",
                    DestWarning::None => "",
                };
                format!("FOCUS row={} -> {}{}", r + 1, dest.label, warn_note)
            }
            _ => "Hover or click a crosspoint cell to toggle routing".to_string(),
        };
        text_p.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            focus_summary,
            Point::new(info_r.left + 12.0 * scale, info_r.center_y() + 4.0 * scale),
            &font_mono,
            &text_p,
        );
    }
}

fn draw_small_btn(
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
        shell::ACCENT
    } else {
        shell::SURFACE_KEY
    }));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &fill);

    let mut stroke = Paint::default();
    stroke.set_anti_alias(true);
    stroke.set_style(PaintStyle::Stroke);
    stroke.set_stroke_width(1.0 * scale);
    stroke.set_color(to_skia_color(shell::LINE));
    canvas.draw_rrect(RRect::new_rect_xy(r, radius, radius), &stroke);

    let mut tp = Paint::default();
    tp.set_anti_alias(true);
    tp.set_color(to_skia_color(if active {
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
