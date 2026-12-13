use dsd_tokens::RgbaColor;
use vizia::prelude::{Color, Context};

pub fn to_vizia_color(token: RgbaColor) -> Color {
    token.to_vizia()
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
    fn shell_tokens_convert_cleanly_to_vizia_colors() {
        let bg = to_vizia_color(dsd_tokens::shell::BG_BASE);
        let accent = to_vizia_color(dsd_tokens::shell::ACCENT);
        assert_ne!(bg, accent);
        assert_eq!(shell_grid_px(), 4);
        assert_eq!(shell_corner_radius_px(), 3);
    }
}
