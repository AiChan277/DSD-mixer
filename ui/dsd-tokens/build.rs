use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::path::PathBuf;

fn parse_hex_color(raw: &str) -> (u8, u8, u8, u8) {
    let hex = raw.trim().trim_matches('"').trim_start_matches('#');
    match hex.len() {
        6 => {
            let r = u8::from_str_radix(&hex[0..2], 16).expect("valid hex R");
            let g = u8::from_str_radix(&hex[2..4], 16).expect("valid hex G");
            let b = u8::from_str_radix(&hex[4..6], 16).expect("valid hex B");
            (r, g, b, 255)
        }
        8 => {
            let a = u8::from_str_radix(&hex[0..2], 16).expect("valid hex A");
            let r = u8::from_str_radix(&hex[2..4], 16).expect("valid hex R");
            let g = u8::from_str_radix(&hex[4..6], 16).expect("valid hex G");
            let b = u8::from_str_radix(&hex[6..8], 16).expect("valid hex B");
            (r, g, b, a)
        }
        _ => panic!("Invalid hex color in tokens.toml: {raw}"),
    }
}

fn strip_comment(line: &str) -> &str {
    let bytes = line.as_bytes();
    let mut in_quotes = false;
    for (i, &b) in bytes.iter().enumerate() {
        if b == b'"' {
            in_quotes = !in_quotes;
        } else if b == b'#' && !in_quotes {
            return &line[..i];
        }
    }
    line
}

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let toml_path = manifest_dir.join("tokens.toml");
    println!("cargo:rerun-if-changed={}", toml_path.display());

    let content = fs::read_to_string(&toml_path).expect("read tokens.toml");
    let mut sections: BTreeMap<String, Vec<(String, String)>> = BTreeMap::new();
    let mut current_section = String::new();

    for raw_line in content.lines() {
        let line = strip_comment(raw_line).trim();
        if line.is_empty() {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            current_section = line[1..line.len() - 1].trim().to_string();
            sections.entry(current_section.clone()).or_default();
            continue;
        }
        if let Some((k, v)) = line.split_once('=') {
            sections
                .entry(current_section.clone())
                .or_default()
                .push((k.trim().to_string(), v.trim().to_string()));
        }
    }

    let mut out = String::new();
    out.push_str("// AUTO-GENERATED from ui/dsd-tokens/tokens.toml by build.rs\n\n");

    if let Some(typo) = sections.get("typography") {
        out.push_str("pub mod typography {\n");
        for (k, v) in typo {
            if k == "sizes_px" {
                let items: Vec<&str> = v
                    .trim_matches(|c| c == '[' || c == ']')
                    .split(',')
                    .map(|s| s.trim())
                    .filter(|s| !s.is_empty())
                    .collect();
                out.push_str(&format!(
                    "    pub const SIZES_PX: [u32; {}] = [{}];\n",
                    items.len(),
                    items.join(", ")
                ));
            } else {
                let s = v.trim_matches('"');
                out.push_str(&format!(
                    "    pub const {}: &str = \"{s}\";\n",
                    k.to_ascii_uppercase()
                ));
            }
        }
        out.push_str("}\n\n");
    }

    if let Some(layout) = sections.get("layout") {
        out.push_str("pub mod layout {\n");
        for (k, v) in layout {
            out.push_str(&format!(
                "    pub const {}: u32 = {};\n",
                k.to_ascii_uppercase(),
                v.trim()
            ));
        }
        out.push_str("}\n\n");
    }

    let color_mods = [
        ("shell.colors", "shell"),
        ("console_metal.colors", "metal"),
        ("legacy_dialogs.colors", "legacy"),
    ];

    for (sec_name, mod_name) in color_mods {
        if let Some(entries) = sections.get(sec_name) {
            out.push_str(&format!(
                "pub mod {mod_name} {{\n    use super::RgbaColor;\n"
            ));
            for (k, v) in entries {
                let (r, g, b, a) = parse_hex_color(v);
                out.push_str(&format!(
                    "    pub const {}: RgbaColor = RgbaColor::new({r}, {g}, {b}, {a});\n",
                    k.to_ascii_uppercase()
                ));
            }
            out.push_str("}\n\n");
        }
    }

    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    fs::write(out_dir.join("tokens_gen.rs"), out).expect("write tokens_gen.rs");
}
