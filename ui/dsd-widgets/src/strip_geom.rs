use std::collections::HashMap;
use std::sync::OnceLock;
use vizia::vg::Rect;

pub const STRIP_GEOMETRY_TOML: &str = include_str!("../strip_geometry.toml");

pub const MIN_FADER_DB: f32 = -60.0;
pub const MAX_FADER_DB: f32 = 12.0;
pub const FADER_MIDPOINT_DB: f32 = -6.0;
pub const MIN_GAIN_DB: f32 = -20.0;
pub const MAX_GAIN_DB: f32 = 20.0;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RectPx {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl RectPx {
    pub const fn new(x: f32, y: f32, w: f32, h: f32) -> Self {
        Self { x, y, w, h }
    }

    pub fn to_skia(self) -> Rect {
        Rect::from_xywh(self.x, self.y, self.w, self.h)
    }

    pub fn translate(self, dx: f32, dy: f32) -> Self {
        Self {
            x: self.x + dx,
            y: self.y + dy,
            w: self.w,
            h: self.h,
        }
    }

    pub fn reduced(self, dx: f32, dy: f32) -> Self {
        Self {
            x: self.x + dx,
            y: self.y + dy,
            w: (self.w - 2.0 * dx).max(0.0),
            h: (self.h - 2.0 * dy).max(0.0),
        }
    }

    pub fn center_x(self) -> f32 {
        self.x + self.w * 0.5
    }

    pub fn center_y(self) -> f32 {
        self.y + self.h * 0.5
    }

    pub fn right(self) -> f32 {
        self.x + self.w
    }

    pub fn bottom(self) -> f32 {
        self.y + self.h
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct FaderMarkSpec {
    pub label: String,
    pub db: f32,
    pub norm: f32,
    pub y_strip: f32,
}

#[derive(Clone, Debug)]
pub struct StripGeometry {
    pub width: f32,
    pub height: f32,
    pub padding: f32,
    pub corner_radius: f32,
    pub border_width: f32,
    pub rects: HashMap<String, RectPx>,
    pub metrics: HashMap<String, f32>,
    pub fader_marks: Vec<FaderMarkSpec>,
}

impl StripGeometry {
    pub fn rect(&self, key: &str) -> RectPx {
        *self
            .rects
            .get(key)
            .unwrap_or_else(|| panic!("missing rect '{key}' in strip_geometry.toml"))
    }

    pub fn metric(&self, key: &str) -> f32 {
        *self
            .metrics
            .get(key)
            .unwrap_or_else(|| panic!("missing metric '{key}' in strip_geometry.toml"))
    }
}

static STRIP_GEOMETRY: OnceLock<StripGeometry> = OnceLock::new();

pub fn strip_geometry() -> &'static StripGeometry {
    STRIP_GEOMETRY.get_or_init(|| parse_strip_geometry_toml(STRIP_GEOMETRY_TOML))
}

fn parse_rect_inline(rhs: &str) -> RectPx {
    let trimmed = rhs.trim().trim_start_matches('{').trim_end_matches('}');
    let mut x = 0.0_f32;
    let mut y = 0.0_f32;
    let mut w = 0.0_f32;
    let mut h = 0.0_f32;
    for part in trimmed.split(',') {
        let mut kv = part.splitn(2, '=');
        if let (Some(k), Some(v)) = (kv.next(), kv.next()) {
            let val: f32 = v
                .trim()
                .parse()
                .unwrap_or_else(|e| panic!("invalid rect float '{v}': {e}"));
            match k.trim() {
                "x" => x = val,
                "y" => y = val,
                "w" => w = val,
                "h" => h = val,
                other => panic!("unexpected rect field '{other}'"),
            }
        }
    }
    RectPx { x, y, w, h }
}

pub fn parse_strip_geometry_toml(src: &str) -> StripGeometry {
    let mut width = 118.0_f32;
    let mut height = 640.0_f32;
    let mut padding = 4.0_f32;
    let mut corner_radius = 4.0_f32;
    let mut border_width = 1.2_f32;
    let mut rects = HashMap::new();
    let mut metrics = HashMap::new();
    let mut fader_marks = Vec::new();

    #[derive(Clone, Copy, PartialEq, Eq)]
    enum Section {
        None,
        Strip,
        Rects,
        Metrics,
        FaderMark,
    }

    let mut sec = Section::None;
    let mut cur_label = String::new();
    let mut cur_db = 0.0_f32;
    let mut cur_norm = 0.0_f32;
    let mut cur_y_strip = 0.0_f32;
    let mut has_mark = false;

    for raw_line in src.lines() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if line == "[[fader_marks]]" {
            if has_mark {
                fader_marks.push(FaderMarkSpec {
                    label: cur_label.clone(),
                    db: cur_db,
                    norm: cur_norm,
                    y_strip: cur_y_strip,
                });
            }
            sec = Section::FaderMark;
            has_mark = true;
            cur_label.clear();
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            let name = &line[1..line.len() - 1];
            sec = match name {
                "strip" => Section::Strip,
                "rects" => Section::Rects,
                "metrics" => Section::Metrics,
                _ => Section::None,
            };
            continue;
        }
        let Some((k_raw, v_raw)) = line.split_once('=') else {
            continue;
        };
        let key = k_raw.trim();
        let val = v_raw.trim();
        match sec {
            Section::Strip => match key {
                "width" => width = val.parse().unwrap_or(width),
                "height" => height = val.parse().unwrap_or(height),
                "padding" => padding = val.parse().unwrap_or(padding),
                "corner_radius" => corner_radius = val.parse().unwrap_or(corner_radius),
                "border_width" => border_width = val.parse().unwrap_or(border_width),
                _ => {}
            },
            Section::Rects => {
                rects.insert(key.to_string(), parse_rect_inline(val));
            }
            Section::Metrics => {
                if let Ok(num) = val.parse::<f32>() {
                    metrics.insert(key.to_string(), num);
                }
            }
            Section::FaderMark => match key {
                "label" => cur_label = val.trim_matches('"').to_string(),
                "db" => cur_db = val.parse().unwrap_or(0.0),
                "norm" => cur_norm = val.parse().unwrap_or(0.0),
                "y_strip" => cur_y_strip = val.parse().unwrap_or(0.0),
                _ => {}
            },
            Section::None => {}
        }
    }
    if has_mark {
        fader_marks.push(FaderMarkSpec {
            label: cur_label,
            db: cur_db,
            norm: cur_norm,
            y_strip: cur_y_strip,
        });
    }

    StripGeometry {
        width,
        height,
        padding,
        corner_radius,
        border_width,
        rects,
        metrics,
        fader_marks,
    }
}

/// Exact JUCE `FaderTaper::skewNormalizedPos` mapping `db` in `[-60, +12]` to `[0, 1]`.
pub fn fader_db_to_taper_norm(db: f32) -> f32 {
    if !db.is_finite() {
        return if db > 0.0 { 1.0 } else { 0.0 };
    }
    if db <= MIN_FADER_DB {
        return 0.0;
    }
    if db >= MAX_FADER_DB {
        return 1.0;
    }
    let span = (MAX_FADER_DB - MIN_FADER_DB) as f64;
    let mid_norm = ((FADER_MIDPOINT_DB - MIN_FADER_DB) as f64) / span;
    let skew = 0.5_f64.ln() / mid_norm.ln();
    let norm = ((db - MIN_FADER_DB) as f64) / span;
    norm.powf(skew).clamp(0.0, 1.0) as f32
}

/// Inverse of `fader_db_to_taper_norm`.
pub fn taper_norm_to_fader_db(norm: f32) -> f32 {
    let clamped = norm.clamp(0.0, 1.0) as f64;
    let span = (MAX_FADER_DB - MIN_FADER_DB) as f64;
    let mid_norm = ((FADER_MIDPOINT_DB - MIN_FADER_DB) as f64) / span;
    let skew = 0.5_f64.ln() / mid_norm.ln();
    let linear_norm = clamped.powf(1.0 / skew);
    (MIN_FADER_DB as f64 + linear_norm * span) as f32
}

/// Logical-coordinate strip layout derived from `strip_geometry.toml`, supporting both exact
/// 118x640 canonical snapshots and dynamically-tall containers without moving frozen controls.
#[derive(Clone, Debug)]
pub struct ComputedStripLayout {
    pub width: f32,
    pub height: f32,
    pub input_selector: RectPx,
    pub oled_panel: RectPx,
    pub gain_knob: RectPx,
    pub pan_knob: RectPx,
    pub vst_btn: RectPx,
    pub dm_btn: RectPx,
    pub mute_btn: RectPx,
    pub ph_btn: RectPx,
    pub mono_btn: RectPx,
    pub pfl_btn: RectPx,
    pub hpf_btn: RectPx,
    pub pad_btn: RectPx,
    pub fader: RectPx,
    pub fader_slider: RectPx,
    pub fader_track: RectPx,
    pub on_btn: RectPx,
    pub off_btn: RectPx,
    pub top_screw_y: f32,
    pub bot_screw_y: f32,
    pub track_center_x: f32,
}

impl ComputedStripLayout {
    pub fn from_logical_size(logical_w: f32, logical_h: f32) -> Self {
        let g = strip_geometry();
        let pad = g.padding;
        let inner_w = (logical_w - pad * 2.0).max(80.0);
        let scale_w = inner_w / (g.width - pad * 2.0);
        let dy_bottom = logical_h - g.height;

        let map_top_rect = |key: &str| -> RectPx {
            let r = g.rect(key);
            if (logical_w - g.width).abs() < 0.05 {
                r
            } else {
                RectPx::new(pad + (r.x - pad) * scale_w, r.y, r.w * scale_w, r.h)
            }
        };

        let map_bot_rect = |key: &str| -> RectPx {
            let r = map_top_rect(key);
            r.translate(0.0, dy_bottom)
        };

        let on_btn = map_bot_rect("on_btn");
        let off_btn = map_bot_rect("off_btn");

        let base_fader = map_top_rect("fader");
        let fader_h = (base_fader.h + dy_bottom).max(60.0);
        let fader = RectPx::new(base_fader.x, base_fader.y, base_fader.w, fader_h);

        let base_slider = map_top_rect("fader_slider");
        let slider_h = (fader.h - 32.0).max(28.0);
        let fader_slider = RectPx::new(base_slider.x, fader.y + 16.0, fader.w, slider_h);

        let base_track = g.rect("fader_track");
        let track_center_x = (fader.x + fader.w * 0.5).floor();
        let top_margin = base_track.y - g.rect("fader_slider").y;
        let bot_margin = g.rect("fader_slider").bottom() - base_track.bottom();
        let track_y = fader_slider.y + top_margin;
        let track_h = (fader_slider.h - top_margin - bot_margin).max(16.0);
        let fader_track = RectPx::new(
            track_center_x - base_track.w * 0.5,
            track_y,
            base_track.w,
            track_h,
        );

        Self {
            width: logical_w,
            height: logical_h,
            input_selector: map_top_rect("input_selector"),
            oled_panel: map_top_rect("oled_panel"),
            gain_knob: map_top_rect("gain_knob"),
            pan_knob: map_top_rect("pan_knob"),
            vst_btn: map_top_rect("vst_btn"),
            dm_btn: map_top_rect("dm_btn"),
            mute_btn: map_top_rect("mute_btn"),
            ph_btn: map_top_rect("ph_btn"),
            mono_btn: map_top_rect("mono_btn"),
            pfl_btn: map_top_rect("pfl_btn"),
            hpf_btn: map_top_rect("hpf_btn"),
            pad_btn: map_top_rect("pad_btn"),
            fader,
            fader_slider,
            fader_track,
            on_btn,
            off_btn,
            top_screw_y: track_y - 10.0,
            bot_screw_y: track_y + track_h + 10.0,
            track_center_x,
        }
    }

    pub fn named_rects(&self) -> Vec<(&'static str, RectPx)> {
        vec![
            ("input_selector", self.input_selector),
            ("oled_panel", self.oled_panel),
            ("gain_knob", self.gain_knob),
            ("pan_knob", self.pan_knob),
            ("vst_btn", self.vst_btn),
            ("dm_btn", self.dm_btn),
            ("mute_btn", self.mute_btn),
            ("ph_btn", self.ph_btn),
            ("mono_btn", self.mono_btn),
            ("pfl_btn", self.pfl_btn),
            ("hpf_btn", self.hpf_btn),
            ("pad_btn", self.pad_btn),
            ("fader", self.fader),
            ("fader_slider", self.fader_slider),
            ("fader_track", self.fader_track),
            ("on_btn", self.on_btn),
            ("off_btn", self.off_btn),
        ]
    }
}
