use crate::fonts::{embedded_typefaces, make_font};
use crate::panels_detail::{draw_detail_panel_body, handle_detail_panel_click};
use crate::routing_matrix::RoutingMatrixView;
use crate::shell_state::{
    export_event_log_csv, export_event_log_obs_chapters, find_first_overlap, DesktopShellState,
    EventCategory, LabeledRect, ShellCommand, ShellCommandCallback, SidePanelId,
};
use crate::{to_skia_color, to_vizia_color};
use dsd_tokens::shell;
use std::cell::RefCell;
use std::rc::Rc;
use vizia::prelude::*;
use vizia::vg::{Canvas, Contains, Paint, PaintStyle, Point, RRect, Rect};

#[derive(Default)]
pub struct SidePanelHostTarget {
    pub entity: Option<Entity>,
    pub routing_body: Option<Entity>,
    pub generic_body: Option<Entity>,
}

pub fn sync_side_panel_host_ui(
    cx: &mut EventContext,
    target: &SidePanelHostTarget,
    state: &DesktopShellState,
) {
    let docked_visible = state.panel_host.open && !state.panel_host.detached;
    let width = state.panel_host.width_px;
    let is_routing = state.panel_host.active_tab == SidePanelId::Routing;

    if let Some(e) = target.entity {
        cx.with_current(e, |cx| {
            cx.set_display(if docked_visible {
                Display::Flex
            } else {
                Display::None
            });
            cx.set_width(Pixels(width));
        });
    }
    if let Some(e) = target.routing_body {
        cx.with_current(e, |cx| {
            cx.set_display(if is_routing {
                Display::Flex
            } else {
                Display::None
            });
        });
    }
    if let Some(e) = target.generic_body {
        cx.with_current(e, |cx| {
            cx.set_display(if is_routing {
                Display::None
            } else {
                Display::Flex
            });
        });
    }
    cx.needs_relayout();
    cx.needs_redraw();
}

struct SidePanelSplitter {
    state: Rc<RefCell<DesktopShellState>>,
    target: Rc<RefCell<SidePanelHostTarget>>,
    dragging: bool,
    drag_start_x: f32,
    drag_start_w: f32,
}

impl SidePanelSplitter {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        target: Rc<RefCell<SidePanelHostTarget>>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            target,
            dragging: false,
            drag_start_x: 0.0,
            drag_start_w: 400.0,
        }
        .build(cx, |_| {})
        .cursor(CursorIcon::EwResize)
    }
}

impl View for SidePanelSplitter {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            let x = cx.mouse().cursor_x;
            let scale = cx.scale_factor().max(1.0);
            match win_ev {
                WindowEvent::MouseDown(MouseButton::Left) => {
                    self.dragging = true;
                    self.drag_start_x = x;
                    self.drag_start_w = self.state.borrow().panel_host.width_px;
                }
                WindowEvent::MouseMove(_, _) if self.dragging => {
                    let dx_logical = (self.drag_start_x - x) / scale;
                    {
                        let mut st = self.state.borrow_mut();
                        st.panel_host.resize_width(self.drag_start_w + dx_logical);
                        let st_ref: &DesktopShellState = &st;
                        sync_side_panel_host_ui(cx, &self.target.borrow(), st_ref);
                    }
                }
                WindowEvent::MouseUp(MouseButton::Left) => {
                    self.dragging = false;
                }
                _ => {}
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let mut fill = Paint::default();
        fill.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let grip = Rect::from_xywh(
            b.x + (b.w - 2.0 * scale) * 0.5,
            b.y + b.h * 0.5 - 24.0 * scale,
            2.0 * scale,
            48.0 * scale,
        );
        fill.set_color(to_skia_color(if self.dragging {
            shell::ACCENT
        } else {
            shell::LINE
        }));
        canvas.draw_rrect(RRect::new_rect_xy(grip, 1.0 * scale, 1.0 * scale), &fill);
    }
}

#[derive(Clone, Debug)]
struct PanelHeaderLayout {
    tabs: Vec<(SidePanelId, Rect)>,
    more_btn: Rect,
    detach_btn: Rect,
    close_btn: Rect,
    title_rect: Rect,
}

fn compute_panel_header_layout(
    bounds: BoundingBox,
    scale: f32,
    state: &DesktopShellState,
) -> PanelHeaderLayout {
    let tf = embedded_typefaces();
    let font_sm = make_font(&tf.inter_semibold, 9.5 * scale);
    let tp = Paint::default();

    let close_w = 24.0 * scale;
    let detach_lbl = if state.panel_host.detached {
        "DOCK"
    } else {
        "DETACH"
    };
    let (_, db) = font_sm.measure_str(detach_lbl, Some(&tp));
    let detach_w = db.width() + 12.0 * scale;
    let more_w = 24.0 * scale;
    let top_y = bounds.y + 4.0 * scale;
    let top_h = 22.0 * scale;

    let close_btn = Rect::from_xywh(
        bounds.x + bounds.w - close_w - 6.0 * scale,
        top_y,
        close_w,
        top_h,
    );
    let detach_btn = Rect::from_xywh(
        close_btn.left - 4.0 * scale - detach_w,
        top_y,
        detach_w,
        top_h,
    );
    let more_btn = Rect::from_xywh(detach_btn.left - 4.0 * scale - more_w, top_y, more_w, top_h);

    let mut x = bounds.x + 6.0 * scale;
    let max_tab_x = more_btn.left - 6.0 * scale;
    let mut tabs = Vec::new();
    for &id in &state.panel_host.open_tabs {
        let lbl = id.short_tab();
        let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
        let w = mb.width() + 12.0 * scale;
        if x + w > max_tab_x {
            break;
        }
        tabs.push((id, Rect::from_xywh(x, top_y, w, top_h)));
        x += w + 3.0 * scale;
    }

    let title_rect = Rect::from_xywh(
        bounds.x + 8.0 * scale,
        top_y + top_h + 4.0 * scale,
        (bounds.w - 16.0 * scale).max(60.0),
        20.0 * scale,
    );

    PanelHeaderLayout {
        tabs,
        more_btn,
        detach_btn,
        close_btn,
        title_rect,
    }
}

pub fn verify_side_panel_host_text_bounds(
    width_px: f32,
    scale: f32,
    state: &DesktopShellState,
) -> Option<String> {
    let b = BoundingBox {
        x: 0.0,
        y: 0.0,
        w: width_px * scale,
        h: 54.0 * scale,
    };
    let lay = compute_panel_header_layout(b, scale, state);
    let mut rects: Vec<LabeledRect> = lay
        .tabs
        .iter()
        .map(|(id, r)| LabeledRect {
            name: format!("panel_tab:{}", id.short_tab()),
            x: r.left,
            y: r.top,
            w: r.width(),
            h: r.height(),
        })
        .collect();
    rects.push(LabeledRect {
        name: "panel:more".to_string(),
        x: lay.more_btn.left,
        y: lay.more_btn.top,
        w: lay.more_btn.width(),
        h: lay.more_btn.height(),
    });
    rects.push(LabeledRect {
        name: "panel:detach".to_string(),
        x: lay.detach_btn.left,
        y: lay.detach_btn.top,
        w: lay.detach_btn.width(),
        h: lay.detach_btn.height(),
    });
    rects.push(LabeledRect {
        name: "panel:close".to_string(),
        x: lay.close_btn.left,
        y: lay.close_btn.top,
        w: lay.close_btn.width(),
        h: lay.close_btn.height(),
    });
    rects.push(LabeledRect {
        name: "panel:title".to_string(),
        x: lay.title_rect.left,
        y: lay.title_rect.top,
        w: lay.title_rect.width(),
        h: lay.title_rect.height(),
    });
    if let Some((a, b)) = find_first_overlap(&rects) {
        Some(format!("{} overlaps {}", a.name, b.name))
    } else {
        None
    }
}

struct SidePanelHeaderView {
    state: Rc<RefCell<DesktopShellState>>,
    target: Rc<RefCell<SidePanelHostTarget>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl SidePanelHeaderView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        target: Rc<RefCell<SidePanelHostTarget>>,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            target,
            on_cmd,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_PANEL))
    }
}

impl View for SidePanelHeaderView {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let b = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);
                let lay = {
                    let st = self.state.borrow();
                    compute_panel_header_layout(b, scale, &st)
                };

                if lay.close_btn.contains(pt) {
                    let was_detached = {
                        let mut st = self.state.borrow_mut();
                        let d = st.panel_host.detached;
                        st.panel_host.close();
                        st.active_panel.clear();
                        sync_side_panel_host_ui(cx, &self.target.borrow(), &st);
                        d
                    };
                    if was_detached {
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::SetSidePanelDetached(false));
                        }
                    }
                    return;
                }

                if lay.detach_btn.contains(pt) {
                    let next_detached = {
                        let mut st = self.state.borrow_mut();
                        let d = !st.panel_host.detached;
                        st.panel_host.set_detached(d);
                        sync_side_panel_host_ui(cx, &self.target.borrow(), &st);
                        d
                    };
                    if let Some(ref cb) = self.on_cmd {
                        cb(ShellCommand::SetSidePanelDetached(next_detached));
                    }
                    return;
                }

                if lay.more_btn.contains(pt) {
                    let mut st = self.state.borrow_mut();
                    let next = !st.panel_host.switcher_menu_open;
                    st.panel_host.switcher_menu_open = next;
                    cx.needs_redraw();
                    return;
                }

                for (id, rect) in lay.tabs {
                    if rect.contains(pt) {
                        let mut st = self.state.borrow_mut();
                        st.panel_host.open_panel(id);
                        st.active_panel = id.key().to_string();
                        sync_side_panel_host_ui(cx, &self.target.borrow(), &st);
                        return;
                    }
                }
            }
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        let b = cx.bounds();
        let scale = cx.scale_factor().max(1.0);
        let st = self.state.borrow();
        let lay = compute_panel_header_layout(b, scale, &st);
        let tf = embedded_typefaces();
        let font_sm = make_font(&tf.inter_semibold, 9.5 * scale);
        let font_title = make_font(&tf.inter_semibold, 11.5 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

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

        for (idx, (id, rect)) in lay.tabs.into_iter().enumerate() {
            let active = st.panel_host.active_tab == id;
            let focused = st.panel_host.open && (st.focus_ring_idx % 8) == idx;
            fill.set_color(to_skia_color(if active {
                shell::ACCENT
            } else {
                shell::SURFACE_KEY
            }));
            canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &fill);
            if focused {
                stroke.set_stroke_width(2.0 * scale);
                stroke.set_color(to_skia_color(shell::ACCENT));
                canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &stroke);
                stroke.set_stroke_width(1.0 * scale);
                stroke.set_color(to_skia_color(shell::LINE));
            }
            tp.set_color(to_skia_color(if active {
                shell::TEXT_ON_ACCENT
            } else {
                shell::TEXT_PRIMARY
            }));
            let lbl = id.short_tab();
            let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
            canvas.draw_str(
                lbl,
                Point::new(
                    rect.center_x() - mb.width() * 0.5,
                    rect.center_y() + 3.5 * scale,
                ),
                &font_sm,
                &tp,
            );
        }

        let draw_util_btn = |rect: Rect, lbl: &str, col| {
            let mut f = Paint::default();
            f.set_anti_alias(true);
            f.set_color(to_skia_color(col));
            canvas.draw_rrect(RRect::new_rect_xy(rect, r_px, r_px), &f);
            let mut p = Paint::default();
            p.set_anti_alias(true);
            p.set_color(to_skia_color(shell::TEXT_PRIMARY));
            let (_, mb) = font_sm.measure_str(lbl, Some(&p));
            canvas.draw_str(
                lbl,
                Point::new(
                    rect.center_x() - mb.width() * 0.5,
                    rect.center_y() + 3.5 * scale,
                ),
                &font_sm,
                &p,
            );
        };
        draw_util_btn(lay.more_btn, "+", shell::SURFACE_KEY);
        draw_util_btn(
            lay.detach_btn,
            if st.panel_host.detached {
                "DOCK"
            } else {
                "DETACH"
            },
            shell::SURFACE_KEY,
        );
        draw_util_btn(lay.close_btn, "X", shell::BG_RAISED);

        tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
        canvas.draw_str(
            st.panel_host.active_tab.title(),
            Point::new(lay.title_rect.left, lay.title_rect.bottom - 4.0 * scale),
            &font_title,
            &tp,
        );

        let rule_r = Rect::from_xywh(
            lay.title_rect.left,
            lay.title_rect.bottom,
            lay.title_rect.width(),
            2.0 * scale,
        );
        fill.set_color(to_skia_color(shell::ACCENT));
        canvas.draw_rect(rule_r, &fill);
    }
}

struct SidePanelGenericBodyView {
    state: Rc<RefCell<DesktopShellState>>,
    target: Rc<RefCell<SidePanelHostTarget>>,
    on_cmd: Option<ShellCommandCallback>,
}

impl SidePanelGenericBodyView {
    fn new(
        cx: &mut Context,
        state: Rc<RefCell<DesktopShellState>>,
        target: Rc<RefCell<SidePanelHostTarget>>,
        on_cmd: Option<ShellCommandCallback>,
    ) -> Handle<'_, Self> {
        Self {
            state,
            target,
            on_cmd,
        }
        .build(cx, |_| {})
        .background_color(to_vizia_color(shell::BG_BASE))
    }
}

impl View for SidePanelGenericBodyView {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|win_ev, _| {
            if let WindowEvent::MouseDown(MouseButton::Left) = win_ev {
                let b = cx.bounds();
                let scale = cx.scale_factor().max(1.0);
                let pt = Point::new(cx.mouse().cursor_x, cx.mouse().cursor_y);

                let menu_open = self.state.borrow().panel_host.switcher_menu_open;
                if menu_open {
                    let row_h = 26.0 * scale;
                    for (idx, &id) in SidePanelId::ALL.iter().enumerate() {
                        let r = Rect::from_xywh(
                            b.x + 8.0 * scale,
                            b.y + 8.0 * scale + idx as f32 * row_h,
                            (b.w - 16.0 * scale).max(80.0),
                            row_h - 3.0 * scale,
                        );
                        if r.contains(pt) {
                            let mut st = self.state.borrow_mut();
                            st.panel_host.open_panel(id);
                            st.active_panel = id.key().to_string();
                            sync_side_panel_host_ui(cx, &self.target.borrow(), &st);
                            return;
                        }
                    }
                }

                // Quick preset recall click inside Presets panel
                if self.state.borrow().panel_host.active_tab == SidePanelId::Presets {
                    let presets_len = self.state.borrow().presets.len();
                    let row_h = 34.0 * scale;
                    let start_y = b.y + 42.0 * scale;
                    for idx in 0..presets_len {
                        let r = Rect::from_xywh(
                            b.x + 10.0 * scale,
                            start_y + idx as f32 * row_h,
                            b.w - 20.0 * scale,
                            row_h - 6.0 * scale,
                        );
                        if r.contains(pt) {
                            let id_opt = {
                                let mut st = self.state.borrow_mut();
                                let id = st.presets.get(idx).map(|p| p.id.clone());
                                if let Some(ref pid) = id {
                                    st.activate_preset_by_id(pid);
                                }
                                id
                            };
                            if let (Some(id), Some(ref cb)) = (id_opt, &self.on_cmd) {
                                cb(ShellCommand::RecallPreset(id));
                            }
                            cx.needs_redraw();
                            return;
                        }
                    }
                }

                // Event Log filters & CF-7 exports (OBS chapters + CSV)
                if self.state.borrow().panel_host.active_tab == SidePanelId::EventLog {
                    let chips: [(Option<EventCategory>, &str); 5] = [
                        (None, "ALL"),
                        (Some(EventCategory::Preset), "PRESET"),
                        (Some(EventCategory::Mute), "MUTE"),
                        (Some(EventCategory::Alarm), "ALARM"),
                        (Some(EventCategory::Remote), "REMOTE"),
                    ];
                    let chip_y = b.y + 38.0 * scale;
                    let chip_h = 22.0 * scale;
                    let cw = ((b.w - 36.0 * scale) / chips.len() as f32).max(40.0 * scale);
                    for (i, (cat, _)) in chips.iter().enumerate() {
                        let r = Rect::from_xywh(
                            b.x + 10.0 * scale + i as f32 * (cw + 4.0 * scale),
                            chip_y,
                            cw,
                            chip_h,
                        );
                        if r.contains(pt) {
                            self.state.borrow_mut().event_log_filter = *cat;
                            cx.needs_redraw();
                            return;
                        }
                    }

                    let exp_y = chip_y + chip_h + 8.0 * scale;
                    let exp_w = ((b.w - 28.0 * scale) * 0.5).max(80.0 * scale);
                    let obs_r = Rect::from_xywh(b.x + 10.0 * scale, exp_y, exp_w, 24.0 * scale);
                    let csv_r =
                        Rect::from_xywh(obs_r.right + 8.0 * scale, exp_y, exp_w, 24.0 * scale);
                    if obs_r.contains(pt) {
                        {
                            let mut st = self.state.borrow_mut();
                            let txt = export_event_log_obs_chapters(&st.event_log);
                            st.last_exported_log_summary =
                                format!("OBS chapters ready ({} lines)", txt.lines().count());
                        }
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::ExportEventLogObs);
                        }
                        cx.needs_redraw();
                        return;
                    }
                    if csv_r.contains(pt) {
                        {
                            let mut st = self.state.borrow_mut();
                            let txt = export_event_log_csv(&st.event_log);
                            st.last_exported_log_summary = format!(
                                "CSV exported ({} rows)",
                                txt.lines().count().saturating_sub(1)
                            );
                        }
                        if let Some(ref cb) = self.on_cmd {
                            cb(ShellCommand::ExportEventLogCsv);
                        }
                        cx.needs_redraw();
                    }
                } else {
                    let active_tab = self.state.borrow().panel_host.active_tab;
                    let mut st = self.state.borrow_mut();
                    if handle_detail_panel_click(
                        active_tab,
                        &mut st,
                        b,
                        pt,
                        scale,
                        self.on_cmd.as_ref(),
                    ) {
                        cx.needs_redraw();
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
        let font_sm = make_font(&tf.inter_semibold, 11.0 * scale);
        let font_reg = make_font(&tf.inter_regular, 10.5 * scale);
        let font_mono = make_font(&tf.mono_medium, 10.5 * scale);
        let r_px = (dsd_tokens::layout::CORNER_RADIUS_PX as f32) * scale;

        let mut fill = Paint::default();
        fill.set_anti_alias(true);
        fill.set_color(to_skia_color(shell::BG_BASE));
        canvas.draw_rect(Rect::from_xywh(b.x, b.y, b.w, b.h), &fill);

        let mut stroke = Paint::default();
        stroke.set_anti_alias(true);
        stroke.set_style(PaintStyle::Stroke);
        stroke.set_stroke_width(1.0 * scale);
        stroke.set_color(to_skia_color(shell::LINE));

        let mut tp = Paint::default();
        tp.set_anti_alias(true);

        if st.panel_host.switcher_menu_open {
            let row_h = 26.0 * scale;
            for (idx, &id) in SidePanelId::ALL.iter().enumerate() {
                let r = Rect::from_xywh(
                    b.x + 8.0 * scale,
                    b.y + 8.0 * scale + idx as f32 * row_h,
                    (b.w - 16.0 * scale).max(80.0),
                    row_h - 3.0 * scale,
                );
                fill.set_color(to_skia_color(if st.panel_host.active_tab == id {
                    shell::BG_RAISED
                } else {
                    shell::BG_PANEL
                }));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
                tp.set_color(to_skia_color(if st.panel_host.active_tab == id {
                    shell::ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                canvas.draw_str(
                    id.title(),
                    Point::new(r.left + 10.0 * scale, r.center_y() + 4.0 * scale),
                    &font_sm,
                    &tp,
                );
            }
            return;
        }

        let mut y = b.y + 16.0 * scale;
        let card_x = b.x + 10.0 * scale;
        let card_w = (b.w - 20.0 * scale).max(80.0);

        tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
        canvas.draw_str(
            "Non-modal host: mixer faders stay active (H8)",
            Point::new(card_x, y + 6.0 * scale),
            &font_reg,
            &tp,
        );
        y += 22.0 * scale;

        if st.panel_host.active_tab == SidePanelId::EventLog {
            let chips: [(Option<EventCategory>, &str); 5] = [
                (None, "ALL"),
                (Some(EventCategory::Preset), "PRESET"),
                (Some(EventCategory::Mute), "MUTE"),
                (Some(EventCategory::Alarm), "ALARM"),
                (Some(EventCategory::Remote), "REMOTE"),
            ];
            let chip_h = 22.0 * scale;
            let cw = ((card_w - 16.0 * scale) / chips.len() as f32).max(40.0 * scale);
            for (i, (cat, lbl)) in chips.iter().enumerate() {
                let r = Rect::from_xywh(card_x + i as f32 * (cw + 4.0 * scale), y, cw, chip_h);
                let active = st.event_log_filter == *cat;
                fill.set_color(to_skia_color(if active {
                    shell::ACCENT
                } else {
                    shell::SURFACE_KEY
                }));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                tp.set_color(to_skia_color(if active {
                    shell::TEXT_ON_ACCENT
                } else {
                    shell::TEXT_PRIMARY
                }));
                let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
                canvas.draw_str(
                    lbl,
                    Point::new(r.center_x() - mb.width() * 0.5, r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
            }
            y += chip_h + 8.0 * scale;

            let exp_w = ((card_w - 8.0 * scale) * 0.5).max(80.0 * scale);
            for (i, lbl) in ["EXPORT OBS CHAPTERS", "EXPORT CSV"].iter().enumerate() {
                let r = Rect::from_xywh(
                    card_x + i as f32 * (exp_w + 8.0 * scale),
                    y,
                    exp_w,
                    24.0 * scale,
                );
                fill.set_color(to_skia_color(shell::SURFACE_KEY));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                let (_, mb) = font_sm.measure_str(lbl, Some(&tp));
                canvas.draw_str(
                    lbl,
                    Point::new(r.center_x() - mb.width() * 0.5, r.center_y() + 3.5 * scale),
                    &font_sm,
                    &tp,
                );
            }
            y += 30.0 * scale;

            if !st.last_exported_log_summary.is_empty() {
                tp.set_color(to_skia_color(shell::STATE_OK));
                canvas.draw_str(
                    &st.last_exported_log_summary,
                    Point::new(card_x, y + 6.0 * scale),
                    &font_mono,
                    &tp,
                );
                y += 20.0 * scale;
            }

            let filtered = st.filtered_event_log();
            for entry in filtered.iter().rev().take(12) {
                if y + 26.0 * scale > b.y + b.h - 6.0 * scale {
                    break;
                }
                let r = Rect::from_xywh(card_x, y, card_w, 24.0 * scale);
                fill.set_color(to_skia_color(shell::BG_PANEL));
                canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
                let cat_col = match entry.category {
                    EventCategory::Alarm => shell::STATE_ALARM,
                    EventCategory::Preset => shell::ACCENT,
                    EventCategory::Mute => shell::STATE_WARN,
                    EventCategory::Remote => shell::STATE_INFO,
                    _ => shell::TEXT_SECONDARY,
                };
                tp.set_color(to_skia_color(cat_col));
                let tag = format!("[{}]", entry.category.label());
                canvas.draw_str(
                    &tag,
                    Point::new(r.left + 6.0 * scale, r.center_y() + 3.5 * scale),
                    &font_mono,
                    &tp,
                );
                tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
                canvas.draw_str(
                    format!("{}  {}", entry.timestamp_hms, entry.message),
                    Point::new(r.left + 68.0 * scale, r.center_y() + 3.5 * scale),
                    &font_reg,
                    &tp,
                );
                y += 27.0 * scale;
            }
            return;
        }

        if matches!(
            st.panel_host.active_tab,
            SidePanelId::Presets | SidePanelId::Loudness | SidePanelId::Ducking
        ) {
            draw_detail_panel_body(st.panel_host.active_tab, &st, canvas, b, scale);
            return;
        }

        let rows: Vec<(String, String)> = match st.panel_host.active_tab {
            SidePanelId::Presets => st
                .presets
                .iter()
                .map(|p| {
                    (
                        format!("{}{}", p.label, if p.modified { " (Modified)" } else { "" }),
                        format!("{} | {:.1} ms", p.scope, p.recall_ms),
                    )
                })
                .collect(),
            SidePanelId::Loudness => vec![
                (
                    "STREAM PGM".to_string(),
                    format!("{:.1} LUFS", st.master_lufs_m),
                ),
                ("TARGET".to_string(), "-14.0 LUFS (-1.0 dBTP)".to_string()),
                (
                    "OUT 1 (Stream)".to_string(),
                    format!(
                        "{:.1} dBFS",
                        st.outputs.first().map(|o| o.peak_dbfs).unwrap_or(-60.0)
                    ),
                ),
            ],
            SidePanelId::Audio => {
                let mut v = vec![
                    (
                        "Sample Rate".to_string(),
                        format!("{} Hz", st.sample_rate_hz),
                    ),
                    (
                        "Block Size".to_string(),
                        format!("{} samples", st.block_size),
                    ),
                    (
                        "Path Latency".to_string(),
                        format!("{:.2} ms", st.latency_ms),
                    ),
                ];
                for dev in st.deduplicated_output_menu() {
                    v.push((
                        if dev.is_primary {
                            "Primary Output".to_string()
                        } else {
                            "Output Endpoint".to_string()
                        },
                        dev.display_name,
                    ));
                }
                v
            }
            SidePanelId::Performance => vec![
                ("DSP Load".to_string(), format!("{:.1} %", st.dsp_load_pct)),
                ("Audio Xruns".to_string(), format!("{}", st.xrun_count)),
                ("Link Status".to_string(), st.link_status.clone()),
            ],
            SidePanelId::Remote => vec![
                (
                    "DSDCP v2 Clients".to_string(),
                    format!("{} connected", st.remote_clients),
                ),
                (
                    "TLS Security".to_string(),
                    "Enabled (LAN pairing)".to_string(),
                ),
                ("Bridge Link".to_string(), st.link_status.clone()),
            ],
            _ => vec![
                (
                    "Active Panel".to_string(),
                    st.panel_host.active_tab.title().to_string(),
                ),
                (
                    "Window Mode".to_string(),
                    if st.panel_host.detached {
                        "Detached Window".to_string()
                    } else {
                        "Docked Side Panel".to_string()
                    },
                ),
                (
                    "Host Width".to_string(),
                    format!("{:.0} px", st.panel_host.width_px),
                ),
                ("Session".to_string(), st.session_name.clone()),
            ],
        };

        for (lhs, rhs) in rows {
            let r = Rect::from_xywh(card_x, y, card_w, 28.0 * scale);
            fill.set_color(to_skia_color(shell::BG_PANEL));
            canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &fill);
            canvas.draw_rrect(RRect::new_rect_xy(r, r_px, r_px), &stroke);
            tp.set_color(to_skia_color(shell::TEXT_PRIMARY));
            canvas.draw_str(
                &lhs,
                Point::new(r.left + 8.0 * scale, r.center_y() + 4.0 * scale),
                &font_sm,
                &tp,
            );
            let (_, rb) = font_mono.measure_str(&rhs, Some(&tp));
            tp.set_color(to_skia_color(shell::TEXT_SECONDARY));
            canvas.draw_str(
                &rhs,
                Point::new(
                    r.right - 8.0 * scale - rb.width(),
                    r.center_y() + 4.0 * scale,
                ),
                &font_mono,
                &tp,
            );
            y += 34.0 * scale;
        }
    }
}

/// Right-hand tabbed, resizable, detachable side panel host (SPEC_UI_REWORK 5, H8).
pub fn build_side_panel_host(
    cx: &mut Context,
    state: Rc<RefCell<DesktopShellState>>,
    target: Rc<RefCell<SidePanelHostTarget>>,
    detached_window_mode: bool,
    on_cmd: Option<ShellCommandCallback>,
) -> Entity {
    let docked_visible = state.borrow().panel_host.open && !state.borrow().panel_host.detached;
    let init_w = state.borrow().panel_host.width_px;
    let init_is_routing = state.borrow().panel_host.active_tab == SidePanelId::Routing;

    let hdr_state = state.clone();
    let hdr_target = target.clone();
    let hdr_cmd = on_cmd.clone();

    let body_state = state.clone();
    let body_target = target.clone();
    let body_cmd = on_cmd.clone();

    let split_state = state.clone();
    let split_target = target.clone();

    let routing_state = Rc::new(RefCell::new(state.borrow().routing.clone()));

    let host_e = HStack::new(cx, move |cx| {
        if !detached_window_mode {
            SidePanelSplitter::new(cx, split_state, split_target)
                .width(Pixels(6.0))
                .height(Stretch(1.0));
        }

        VStack::new(cx, move |cx| {
            SidePanelHeaderView::new(cx, hdr_state, hdr_target, hdr_cmd)
                .width(Percentage(100.0))
                .height(Pixels(54.0));

            let r_e = RoutingMatrixView::new(cx, routing_state)
                .width(Percentage(100.0))
                .height(Stretch(1.0))
                .display(if init_is_routing {
                    Display::Flex
                } else {
                    Display::None
                })
                .entity();

            let g_e = SidePanelGenericBodyView::new(cx, body_state, body_target, body_cmd)
                .width(Percentage(100.0))
                .height(Stretch(1.0))
                .display(if init_is_routing {
                    Display::None
                } else {
                    Display::Flex
                })
                .entity();

            let mut t = target.borrow_mut();
            t.routing_body = Some(r_e);
            t.generic_body = Some(g_e);
        })
        .width(Stretch(1.0))
        .height(Stretch(1.0))
        .background_color(to_vizia_color(shell::BG_PANEL));
    })
    .width(if detached_window_mode {
        Percentage(100.0)
    } else {
        Pixels(init_w)
    })
    .height(Stretch(1.0))
    .display(if detached_window_mode || docked_visible {
        Display::Flex
    } else {
        Display::None
    })
    .entity();

    host_e
}
