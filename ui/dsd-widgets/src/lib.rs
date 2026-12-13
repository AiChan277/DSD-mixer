#[cfg(feature = "egui-spike")]
pub mod egui_spike;
pub mod fonts;
pub mod meter;
pub mod panels_detail;
pub mod routing_matrix;
pub mod shell_state;
pub mod shell_view;
pub mod side_panel;
pub mod snapshot;
pub mod spike;
pub mod strip;
pub mod strip_assets;
pub mod strip_geom;
pub mod strip_output;
pub mod topbar;
pub mod win32_shell;

use dsd_tokens::RgbaColor;
use vizia::prelude::{Color, Context};

pub fn to_vizia_color(token: RgbaColor) -> Color {
    token.to_vizia()
}

pub fn to_skia_color(token: RgbaColor) -> vizia::vg::Color {
    vizia::vg::Color::new(token.argb_u32())
}

pub fn to_skia_color_alpha(token: RgbaColor, alpha_scale: f32) -> vizia::vg::Color {
    let a = ((token.a as f32) * alpha_scale.clamp(0.0, 1.0)).round() as u8;
    vizia::vg::Color::from_argb(a, token.r, token.g, token.b)
}

pub fn register_embedded_fonts(cx: &mut Context) {
    cx.load_font_mem(dsd_tokens::fonts::INTER_REGULAR);
    cx.load_font_mem(dsd_tokens::fonts::INTER_MEDIUM);
    cx.load_font_mem(dsd_tokens::fonts::INTER_SEMIBOLD);
    cx.load_font_mem(dsd_tokens::fonts::INTER_BOLD);
    cx.load_font_mem(dsd_tokens::fonts::JETBRAINS_MONO_REGULAR);
    cx.load_font_mem(dsd_tokens::fonts::JETBRAINS_MONO_MEDIUM);
    cx.load_font_mem(dsd_tokens::fonts::JETBRAINS_MONO_BOLD);
}

pub fn shell_corner_radius_px() -> u32 {
    dsd_tokens::layout::CORNER_RADIUS_PX
}

pub fn shell_grid_px() -> u32 {
    dsd_tokens::layout::GRID_PX
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shell_tokens_convert_cleanly_to_vizia_and_skia() {
        let bg = to_vizia_color(dsd_tokens::shell::BG_BASE);
        let accent = to_vizia_color(dsd_tokens::shell::ACCENT);
        assert_ne!(bg, accent);
        assert_eq!(
            to_skia_color(dsd_tokens::shell::ACCENT),
            vizia::vg::Color::new(dsd_tokens::shell::ACCENT.argb_u32())
        );
        assert_eq!(shell_grid_px(), 4);
        assert_eq!(shell_corner_radius_px(), 3);
    }

    #[test]
    fn topbar_has_zero_control_overlaps_across_widths_and_scales() {
        let mut state_4 = shell_state::DesktopShellState::default();
        let mut state_9 = shell_state::DesktopShellState::default();
        for idx in 5..=9 {
            state_9.presets.push(shell_state::PresetButtonState {
                id: format!("user.{idx}"),
                label: format!("USER MODE {idx}"),
                active: idx == 5,
                modified: idx == 5,
                recall_ms: 2.0,
                scope: "All".to_string(),
                fade_ms: 5.0,
            });
        }

        for (label, st_base) in [("default_4", &mut state_4), ("user_9", &mut state_9)] {
            for (mic, echo) in [(false, false), (true, false), (true, true)] {
                st_base.mic_live = mic;
                st_base.on_air = mic;
                st_base.echo_risk = echo;
                for &scale in &[1.0_f32, 1.5, 2.0] {
                    for &logical_w in &[1280.0_f32, 1440.0, 1920.0, 2560.0] {
                        let overlap =
                            topbar::verify_topbar_text_bounds(logical_w * scale, scale, st_base);
                        assert!(
                            overlap.is_none(),
                            "G-UI-6 overlap [{label} mic={mic} echo={echo}] at width={logical_w} scale={scale}: {overlap:?}"
                        );
                    }
                }
            }
        }
    }

    #[test]
    fn channel_area_bank_tabs_and_snapped_strips_fit_without_overlap() {
        let st = shell_state::DesktopShellState::default();
        for &scale in &[1.0_f32, 1.5, 2.0] {
            for &logical_w in &[1280.0_f32, 1440.0, 1920.0, 2560.0] {
                let err =
                    shell_view::verify_channel_area_text_bounds(logical_w * scale, scale, &st);
                assert!(err.is_none(), "M5-07 layout check failed: {err:?}");
            }
        }
    }

    #[test]
    fn side_panel_host_tabs_never_overlap_and_h8_mixer_stays_usable() {
        let mut st = shell_state::DesktopShellState::default();
        for &scale in &[1.0_f32, 1.5, 2.0] {
            for &panel_w in &[300.0_f32, 400.0, 620.0, 760.0] {
                let err = side_panel::verify_side_panel_host_text_bounds(panel_w, scale, &st);
                assert!(
                    err.is_none(),
                    "M5-08 side panel header check failed at {panel_w}px: {err:?}"
                );
            }
        }
        st.panel_host.open_panel(shell_state::SidePanelId::Loudness);
        assert!(st.panel_host.open);
        assert!(!st.panel_host.blocks_mixer_surface());
    }

    #[test]
    fn all_eleven_panels_render_and_report_clean_layout() {
        let out_dir = std::env::temp_dir().join("dsd_m510_panel_smoke");
        let st = shell_state::DesktopShellState::default();
        let rendered = panels_detail::render_panel_gallery_snapshots(&out_dir, &st)
            .expect("panel gallery renders cleanly");
        assert_eq!(rendered.len(), 12);
        for (name, snap) in rendered {
            assert_eq!((snap.width_px, snap.height_px), (480, 720), "panel {name}");
        }
        let _ = std::fs::remove_dir_all(&out_dir);
    }

    #[test]
    fn status_bar_elements_never_overlap_across_widths_and_scales() {
        let st = shell_state::DesktopShellState::default();
        for &scale in &[1.0_f32, 1.5, 2.0] {
            for &logical_w in &[1280.0_f32, 1440.0, 1920.0, 2560.0] {
                let err = shell_view::verify_status_bar_text_bounds(logical_w * scale, scale, &st);
                assert!(
                    err.is_none(),
                    "M5-09 status bar check failed at {logical_w}px: {err:?}"
                );
            }
        }
    }

    #[test]
    fn routing_matrix_group_rollup_reports_check_dot_and_empty() {
        let mut matrix = shell_state::RoutingMatrixState::sample_default();
        matrix.collapsed_groups.push("Desktop & Apps".to_string());
        let rows = routing_matrix::build_display_rows(&matrix);
        let group_row = rows
            .iter()
            .find_map(|r| match r {
                routing_matrix::DisplayRow::GroupHeader {
                    group,
                    child_indices,
                    ..
                } if group == "Desktop & Apps" => Some(child_indices.clone()),
                _ => None,
            })
            .expect("collapsed Desktop & Apps group present");
        assert_eq!(
            routing_matrix::group_cell_mark(&matrix, &group_row, 0),
            shell_state::CrosspointMark::Routed
        );
        assert_eq!(
            routing_matrix::group_cell_mark(&matrix, &group_row, 1),
            shell_state::CrosspointMark::Partial
        );
        assert_eq!(
            routing_matrix::group_cell_mark(&matrix, &group_row, 2),
            shell_state::CrosspointMark::Partial
        );
        for s in &mut matrix.sources {
            if s.group == "Desktop & Apps" {
                s.sends_enabled[2] = false;
            }
        }
        assert_eq!(
            routing_matrix::group_cell_mark(&matrix, &group_row, 2),
            shell_state::CrosspointMark::Empty
        );
    }
}
