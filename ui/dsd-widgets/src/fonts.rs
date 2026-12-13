use std::sync::OnceLock;
use vizia::vg::{Data, Font, FontMgr, FontStyle, Typeface};

pub struct EmbeddedTypefaces {
    pub inter_regular: Typeface,
    pub inter_semibold: Typeface,
    pub mono_regular: Typeface,
    pub mono_medium: Typeface,
    pub mono_bold: Typeface,
    pub system_regular: Typeface,
    pub system_bold: Typeface,
}

static TYPEFACES: OnceLock<EmbeddedTypefaces> = OnceLock::new();

fn load_typeface(mgr: &FontMgr, bytes: &'static [u8], name: &str) -> Typeface {
    mgr.new_from_data(Data::new_copy(bytes), None)
        .unwrap_or_else(|| panic!("embedded font '{name}' failed to parse"))
}

pub fn embedded_typefaces() -> &'static EmbeddedTypefaces {
    TYPEFACES.get_or_init(|| {
        let mgr = FontMgr::new();
        let inter_regular = load_typeface(&mgr, dsd_tokens::fonts::INTER_REGULAR, "Inter-Regular");
        let inter_semibold =
            load_typeface(&mgr, dsd_tokens::fonts::INTER_SEMIBOLD, "Inter-SemiBold");
        let system_regular = mgr
            .match_family_style("Verdana", FontStyle::normal())
            .or_else(|| mgr.match_family_style("Segoe UI", FontStyle::normal()))
            .unwrap_or_else(|| inter_regular.clone());
        let system_bold = mgr
            .match_family_style("Verdana", FontStyle::bold())
            .or_else(|| mgr.match_family_style("Segoe UI", FontStyle::bold()))
            .unwrap_or_else(|| inter_semibold.clone());
        EmbeddedTypefaces {
            inter_regular,
            inter_semibold,
            mono_regular: load_typeface(
                &mgr,
                dsd_tokens::fonts::JETBRAINS_MONO_REGULAR,
                "JetBrainsMono-Regular",
            ),
            mono_medium: load_typeface(
                &mgr,
                dsd_tokens::fonts::JETBRAINS_MONO_MEDIUM,
                "JetBrainsMono-Medium",
            ),
            mono_bold: load_typeface(
                &mgr,
                dsd_tokens::fonts::JETBRAINS_MONO_BOLD,
                "JetBrainsMono-Bold",
            ),
            system_regular,
            system_bold,
        }
    })
}

pub fn make_font(typeface: &Typeface, px: f32) -> Font {
    let mut font = Font::from_typeface(typeface.clone(), px);
    font.set_subpixel(true);
    font.set_edging(vizia::vg::font::Edging::AntiAlias);
    font
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn embedded_skia_typefaces_initialize() {
        let tf = embedded_typefaces();
        let f_sans = make_font(&tf.inter_semibold, 12.0);
        let f_mono = make_font(&tf.mono_medium, 11.0);
        assert!(f_sans.size() > 11.5);
        assert!(f_mono.size() > 10.5);
    }
}
