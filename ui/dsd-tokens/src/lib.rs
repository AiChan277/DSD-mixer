#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct RgbaColor {
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub a: u8,
}

impl RgbaColor {
    pub const fn new(r: u8, g: u8, b: u8, a: u8) -> Self {
        Self { r, g, b, a }
    }

    pub const fn argb_u32(self) -> u32 {
        ((self.a as u32) << 24) | ((self.r as u32) << 16) | ((self.g as u32) << 8) | (self.b as u32)
    }

    #[cfg(feature = "vizia")]
    pub fn to_vizia(self) -> vizia::prelude::Color {
        vizia::prelude::Color::rgba(self.r, self.g, self.b, self.a)
    }

    pub fn relative_luminance(self) -> f64 {
        fn channel_lin(c: u8) -> f64 {
            let srgb = (c as f64) / 255.0;
            if srgb <= 0.04045 {
                srgb / 12.92
            } else {
                ((srgb + 0.055) / 1.055).powf(2.4)
            }
        }
        0.2126 * channel_lin(self.r) + 0.7152 * channel_lin(self.g) + 0.0722 * channel_lin(self.b)
    }

    pub fn contrast_ratio(self, other: Self) -> f64 {
        let l1 = self.relative_luminance();
        let l2 = other.relative_luminance();
        let (bright, dark) = if l1 >= l2 { (l1, l2) } else { (l2, l1) };
        (bright + 0.05) / (dark + 0.05)
    }
}

include!(concat!(env!("OUT_DIR"), "/tokens_gen.rs"));

pub mod fonts {
    pub const INTER_REGULAR: &[u8] = include_bytes!("../fonts/Inter-Regular.ttf");
    pub const INTER_MEDIUM: &[u8] = include_bytes!("../fonts/Inter-Medium.ttf");
    pub const INTER_SEMIBOLD: &[u8] = include_bytes!("../fonts/Inter-SemiBold.ttf");
    pub const INTER_BOLD: &[u8] = include_bytes!("../fonts/Inter-Bold.ttf");

    pub const JETBRAINS_MONO_REGULAR: &[u8] = include_bytes!("../fonts/JetBrainsMono-Regular.ttf");
    pub const JETBRAINS_MONO_MEDIUM: &[u8] = include_bytes!("../fonts/JetBrainsMono-Medium.ttf");
    pub const JETBRAINS_MONO_BOLD: &[u8] = include_bytes!("../fonts/JetBrainsMono-Bold.ttf");
}

#[cfg(test)]
mod tests {
    use super::*;

    fn has_ttf_signature(bytes: &[u8]) -> bool {
        bytes.len() >= 12 && bytes[0..4] == [0x00, 0x01, 0x00, 0x00]
    }

    #[test]
    fn shell_text_meets_wcag_aa_and_spec_contrast() {
        let ratio_primary_panel = shell::TEXT_PRIMARY.contrast_ratio(shell::BG_PANEL);
        let ratio_primary_raised = shell::TEXT_PRIMARY.contrast_ratio(shell::BG_RAISED);
        let ratio_secondary_panel = shell::TEXT_SECONDARY.contrast_ratio(shell::BG_PANEL);
        let ratio_secondary_raised = shell::TEXT_SECONDARY.contrast_ratio(shell::BG_RAISED);

        assert!(
            ratio_primary_panel >= 12.0,
            "primary vs bg.panel contrast was {ratio_primary_panel:.2}"
        );
        assert!(
            ratio_primary_raised >= 12.0,
            "primary vs bg.raised contrast was {ratio_primary_raised:.2}"
        );
        assert!(
            ratio_secondary_panel >= 6.0,
            "secondary vs bg.panel contrast was {ratio_secondary_panel:.2}"
        );
        assert!(
            ratio_secondary_raised >= 4.5,
            "secondary vs bg.raised contrast was {ratio_secondary_raised:.2}"
        );

        let ratio_on_accent = shell::TEXT_ON_ACCENT.contrast_ratio(shell::ACCENT);
        let ratio_on_ok = shell::TEXT_ON_ACCENT.contrast_ratio(shell::STATE_OK);
        let ratio_on_yellow = shell::TEXT_ON_ACCENT.contrast_ratio(shell::STATE_YELLOW);
        let ratio_primary_live = shell::TEXT_PRIMARY.contrast_ratio(shell::STATE_LIVE);
        let ratio_primary_select = shell::TEXT_PRIMARY.contrast_ratio(shell::STATE_SELECT);
        let ratio_primary_key = shell::TEXT_PRIMARY.contrast_ratio(shell::SURFACE_KEY);
        let ratio_primary_cross = shell::TEXT_PRIMARY.contrast_ratio(shell::SURFACE_CROSSHAIR);

        assert!(
            ratio_on_accent >= 4.5,
            "on_accent vs accent {ratio_on_accent:.2}"
        );
        assert!(ratio_on_ok >= 4.5, "on_accent vs state_ok {ratio_on_ok:.2}");
        assert!(
            ratio_on_yellow >= 4.5,
            "on_accent vs state_yellow {ratio_on_yellow:.2}"
        );
        assert!(
            ratio_primary_live >= 4.5,
            "primary vs state_live {ratio_primary_live:.2}"
        );
        assert!(
            ratio_primary_select >= 4.5,
            "primary vs state_select {ratio_primary_select:.2}"
        );
        assert!(
            ratio_primary_key >= 4.5,
            "primary vs surface_key {ratio_primary_key:.2}"
        );
        assert!(
            ratio_primary_cross >= 4.5,
            "primary vs surface_crosshair {ratio_primary_cross:.2}"
        );
    }

    #[test]
    fn embedded_fonts_are_valid_ttf_binaries() {
        assert!(has_ttf_signature(fonts::INTER_REGULAR));
        assert!(has_ttf_signature(fonts::INTER_MEDIUM));
        assert!(has_ttf_signature(fonts::INTER_SEMIBOLD));
        assert!(has_ttf_signature(fonts::INTER_BOLD));
        assert!(has_ttf_signature(fonts::JETBRAINS_MONO_REGULAR));
        assert!(has_ttf_signature(fonts::JETBRAINS_MONO_MEDIUM));
        assert!(has_ttf_signature(fonts::JETBRAINS_MONO_BOLD));
    }

    #[test]
    fn layout_and_typography_match_spec_ui_rework_section_3() {
        assert_eq!(layout::GRID_PX, 4);
        assert_eq!(layout::CORNER_RADIUS_PX, 3);
        assert_eq!(typography::SANS_FAMILY, "Inter");
        assert_eq!(typography::MONO_FAMILY, "JetBrains Mono");
        assert_eq!(typography::SIZES_PX, [11, 12, 14, 16, 20]);
    }
}
