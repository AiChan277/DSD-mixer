#[cfg(feature = "egui-spike")]
pub mod egui_spike;
pub mod fonts;
pub mod meter;
pub mod snapshot;
pub mod spike;
pub mod strip;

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
}
