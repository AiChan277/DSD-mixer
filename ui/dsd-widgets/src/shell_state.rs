use crate::meter::MeterState;
use crate::strip::StripWidgetState;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum MixFocus {
    Main,
    Output(usize),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum MeterDisplayMode {
    Peak,
    BroadcastStub,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ActiveSurfaceView {
    MainConsole,
    RoutingMatrix,
}

#[derive(Clone, Debug)]
pub struct PresetButtonState {
    pub id: String,
    pub label: String,
    pub active: bool,
    pub modified: bool,
    pub recall_ms: f32,
    pub scope: String,
    pub fade_ms: f32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SidePanelId {
    Routing,
    Presets,
    Loudness,
    Ducking,
    Remote,
    Plugins,
    Performance,
    Audio,
    Analyzer,
    EventLog,
    Recording,
    Session,
}

impl SidePanelId {
    pub const ALL: [Self; 12] = [
        Self::Routing,
        Self::Presets,
        Self::Loudness,
        Self::Ducking,
        Self::Remote,
        Self::Plugins,
        Self::Performance,
        Self::Audio,
        Self::Analyzer,
        Self::EventLog,
        Self::Recording,
        Self::Session,
    ];

    pub fn from_topbar_key(key: &str) -> Option<Self> {
        match key.trim().to_ascii_uppercase().as_str() {
            "ROUTING" => Some(Self::Routing),
            "PRESETS" | "PRESET" => Some(Self::Presets),
            "LOUDNESS" => Some(Self::Loudness),
            "DUCKING" => Some(Self::Ducking),
            "REMOTE" => Some(Self::Remote),
            "PLUGINS" | "VST" => Some(Self::Plugins),
            "PERFORMANCE" | "PERF" => Some(Self::Performance),
            "DEVICE" | "AUDIO" => Some(Self::Audio),
            "ANALYZER" | "RTA" => Some(Self::Analyzer),
            "EVENT LOG" | "LOG" => Some(Self::EventLog),
            "RECORDING" | "REC" => Some(Self::Recording),
            "SESSION" => Some(Self::Session),
            _ => None,
        }
    }

    pub fn key(self) -> &'static str {
        match self {
            Self::Routing => "ROUTING",
            Self::Presets => "PRESETS",
            Self::Loudness => "LOUDNESS",
            Self::Ducking => "DUCKING",
            Self::Remote => "REMOTE",
            Self::Plugins => "PLUGINS",
            Self::Performance => "PERFORMANCE",
            Self::Audio => "DEVICE",
            Self::Analyzer => "ANALYZER",
            Self::EventLog => "EVENT LOG",
            Self::Recording => "RECORDING",
            Self::Session => "SESSION",
        }
    }

    pub fn title(self) -> &'static str {
        match self {
            Self::Routing => "5.1 Routing Matrix",
            Self::Presets => "5.2 Presets",
            Self::Loudness => "5.3 Loudness",
            Self::Ducking => "5.4 Auto-Ducking",
            Self::Remote => "5.5 Remote Control",
            Self::Plugins => "5.6 Plugin Rack",
            Self::Performance => "5.7 Performance",
            Self::Audio => "5.8 Audio Devices",
            Self::Analyzer => "5.9 Analyzer",
            Self::EventLog => "5.10 Event Log",
            Self::Recording => "5.11 Recording",
            Self::Session => "Session & Files",
        }
    }

    pub fn short_tab(self) -> &'static str {
        match self {
            Self::Routing => "ROUTING",
            Self::Presets => "PRESETS",
            Self::Loudness => "LUFS",
            Self::Ducking => "DUCK",
            Self::Remote => "REMOTE",
            Self::Plugins => "VST",
            Self::Performance => "PERF",
            Self::Audio => "AUDIO",
            Self::Analyzer => "RTA",
            Self::EventLog => "LOG",
            Self::Recording => "REC",
            Self::Session => "SESSION",
        }
    }
}

#[derive(Clone, Debug)]
pub struct SidePanelHostState {
    pub open: bool,
    pub detached: bool,
    pub active_tab: SidePanelId,
    pub open_tabs: Vec<SidePanelId>,
    pub width_px: f32,
    pub switcher_menu_open: bool,
    pub is_modal_blocking: bool,
}

impl Default for SidePanelHostState {
    fn default() -> Self {
        Self {
            open: false,
            detached: false,
            active_tab: SidePanelId::Routing,
            open_tabs: vec![
                SidePanelId::Routing,
                SidePanelId::Presets,
                SidePanelId::Loudness,
                SidePanelId::Audio,
                SidePanelId::Remote,
            ],
            width_px: 400.0,
            switcher_menu_open: false,
            is_modal_blocking: false,
        }
    }
}

impl SidePanelHostState {
    pub fn open_panel(&mut self, id: SidePanelId) {
        self.open = true;
        self.active_tab = id;
        self.switcher_menu_open = false;
        if !self.open_tabs.contains(&id) {
            self.open_tabs.push(id);
        }
    }

    pub fn toggle_panel(&mut self, id: SidePanelId) {
        if self.open && self.active_tab == id {
            self.open = false;
            self.detached = false;
        } else {
            self.open_panel(id);
        }
    }

    pub fn close(&mut self) {
        self.open = false;
        self.detached = false;
        self.switcher_menu_open = false;
    }

    pub fn set_detached(&mut self, detached: bool) {
        self.detached = detached;
        if detached {
            self.open = true;
        }
    }

    pub fn resize_width(&mut self, next_w: f32) {
        self.width_px = next_w.clamp(300.0, 760.0);
    }

    pub fn docked_width_px(&self) -> f32 {
        if self.open && !self.detached {
            self.width_px
        } else {
            0.0
        }
    }

    pub fn blocks_mixer_surface(&self) -> bool {
        self.is_modal_blocking
    }
}

#[derive(Clone, Debug)]
pub enum ShellCommand {
    RecallPreset(String),
    StorePreset { name: String },
    SetParamFloat { id: String, value: f32 },
    SetParamBool { id: String, value: bool },
    SetOutputDevice { output_idx: usize, device: String },
    RequestStateRefresh,
    TogglePanel(String),
    SetSidePanelDetached(bool),
    SetMixFocus(MixFocus),
    SetMeterMode(MeterDisplayMode),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BankTab {
    Ch1_8,
    Ch9_16,
    Ch17_24,
    Ch25_32,
    Groups,
    Vcas,
    Aux,
    Matrix,
    Outputs,
    MasterMon,
}

impl BankTab {
    pub const ALL: [Self; 10] = [
        Self::Ch1_8,
        Self::Ch9_16,
        Self::Ch17_24,
        Self::Ch25_32,
        Self::Groups,
        Self::Vcas,
        Self::Aux,
        Self::Matrix,
        Self::Outputs,
        Self::MasterMon,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::Ch1_8 => "Ch 1-8",
            Self::Ch9_16 => "Ch 9-16",
            Self::Ch17_24 => "Ch 17-24",
            Self::Ch25_32 => "Ch 25-32",
            Self::Groups => "Groups",
            Self::Vcas => "VCAs",
            Self::Aux => "Aux",
            Self::Matrix => "Matrix",
            Self::Outputs => "Outputs",
            Self::MasterMon => "Master/Mon",
        }
    }

    pub fn is_channel_bank(self) -> bool {
        matches!(
            self,
            Self::Ch1_8 | Self::Ch9_16 | Self::Ch17_24 | Self::Ch25_32
        )
    }

    pub fn channel_start_idx(self) -> usize {
        match self {
            Self::Ch1_8 => 0,
            Self::Ch9_16 => 8,
            Self::Ch17_24 => 16,
            Self::Ch25_32 => 24,
            _ => 0,
        }
    }

    pub fn for_channel_offset(offset: usize) -> Self {
        match offset {
            0..=7 => Self::Ch1_8,
            8..=15 => Self::Ch9_16,
            16..=23 => Self::Ch17_24,
            _ => Self::Ch25_32,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BroadcastMeterMode {
    SamplePeak,
    TruePeak,
    PpmEbu,
    PpmNordic,
    Vu,
    KMeter,
}

impl BroadcastMeterMode {
    pub const ALL: [Self; 6] = [
        Self::SamplePeak,
        Self::TruePeak,
        Self::PpmEbu,
        Self::PpmNordic,
        Self::Vu,
        Self::KMeter,
    ];

    pub fn short_tag(self) -> &'static str {
        match self {
            Self::SamplePeak => "PK",
            Self::TruePeak => "TP",
            Self::PpmEbu => "PPM",
            Self::PpmNordic => "NRD",
            Self::Vu => "VU",
            Self::KMeter => "K14",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::SamplePeak => "Sample Peak",
            Self::TruePeak => "True Peak (BS.1770)",
            Self::PpmEbu => "PPM EBU IIa",
            Self::PpmNordic => "PPM Nordic",
            Self::Vu => "VU (-18)",
            Self::KMeter => "K-14",
        }
    }

    pub fn next(self) -> Self {
        let idx = Self::ALL.iter().position(|&m| m == self).unwrap_or(0);
        Self::ALL[(idx + 1) % Self::ALL.len()]
    }
}

#[derive(Clone, Debug)]
pub struct OutputStripState {
    pub output_number: usize,
    pub name: String,
    pub device_name: String,
    pub role_label: String,
    pub sample_rate_hz: u32,
    pub fifo_fill_pct: f32,
    pub drift_ms: f32,
    pub underruns: u32,
    pub is_primary_direct: bool,
    pub fader_db: f32,
    pub muted: bool,
    pub monitor: bool,
    pub limiter_gr_db: f32,
    pub peak_dbfs: f32,
    pub meter: MeterState,
    pub meter_mode: BroadcastMeterMode,
    pub active_device_menu_open: bool,
}

impl OutputStripState {
    pub fn canonical_role_label(name: &str, monitor: bool, idx: usize) -> String {
        if monitor {
            return "MONITOR DEST".to_string();
        }
        let lower = name.to_ascii_lowercase();
        if lower.contains("stream") || idx == 0 {
            "STREAM OUTPUT".to_string()
        } else if lower.contains("rec") || lower.contains("record") {
            "RECORD FEED".to_string()
        } else if lower.contains("guest") || lower.contains("chat") || lower.contains("n-1") {
            "GUEST N-1".to_string()
        } else if lower.contains("mon") {
            "MONITOR FEED".to_string()
        } else {
            format!("AUX OUTPUT {}", idx + 1)
        }
    }

    pub fn concise_device_label(&self) -> String {
        if self.device_name.is_empty() || self.device_name == "None" {
            "None".to_string()
        } else if self.is_primary_direct
            || self.device_name.eq_ignore_ascii_case("Default Master Out")
        {
            "Primary Out".to_string()
        } else if self.device_name.len() > 14 {
            format!("{}...", &self.device_name[..11])
        } else {
            self.device_name.clone()
        }
    }

    pub fn format_tooltip(&self) -> String {
        let dev = if self.device_name.is_empty() {
            "Unassigned"
        } else {
            self.device_name.as_str()
        };
        let fifo_str = if self.is_primary_direct {
            "Direct Callback (0 FIFO)".to_string()
        } else {
            format!(
                "FIFO {:.0}% | Drift {:+.2} ms | Underruns {}",
                self.fifo_fill_pct, self.drift_ms, self.underruns
            )
        };
        format!(
            "OUT {} ({}) | {} | Device: {} | {} Hz | {}",
            self.output_number, self.name, self.role_label, dev, self.sample_rate_hz, fifo_str
        )
    }
}

#[derive(Clone, Debug)]
pub struct BusStripState {
    pub bus_id: String,
    pub badge: String,
    pub name: String,
    pub role: String,
    pub fader_db: f32,
    pub muted: bool,
    pub solo: bool,
    pub on: bool,
    pub limiter_gr_db: f32,
    pub meter: MeterState,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SnappedStripLayout {
    pub visible_count: usize,
    pub first_visible: usize,
    pub max_offset: usize,
    pub total_items: usize,
    pub strip_w: f32,
    pub strip_gap: f32,
    pub row_w: f32,
}

/// Computes an integer strip viewport so NO strip is ever rendered half-cut at rest (UI 4.2).
pub fn calc_snapped_strip_bay_layout(
    bay_avail_w: f32,
    strip_w: f32,
    strip_gap: f32,
    total_items: usize,
    requested_offset: usize,
) -> SnappedStripLayout {
    let step = (strip_w + strip_gap).max(1.0);
    let fit = ((bay_avail_w + strip_gap) / step).floor().max(1.0) as usize;
    let visible_count = fit.min(total_items.max(1));
    let max_offset = total_items.saturating_sub(visible_count);
    let first_visible = requested_offset.min(max_offset);
    let rendered = visible_count.min(total_items);
    let row_w = if rendered == 0 {
        0.0
    } else {
        rendered as f32 * strip_w + (rendered.saturating_sub(1)) as f32 * strip_gap
    };
    SnappedStripLayout {
        visible_count,
        first_visible,
        max_offset,
        total_items,
        strip_w,
        strip_gap,
        row_w,
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DeviceMenuEntry {
    pub key: String,
    pub display_name: String,
    pub backends: Vec<String>,
    pub is_primary: bool,
}

/// Splits optional trailing backend qualifier (`[Shared]`, `[Exclusive]`, `[Low Latency]`, `[Clean Direct]`).
pub fn split_device_backend_tag(raw: &str) -> (&str, Option<&str>) {
    let trimmed = raw.trim();
    for (suffix, tag) in [
        (" [Shared]", "Shared"),
        (" [Exclusive]", "Exclusive"),
        (" [Low Latency]", "Low Latency"),
        (" [Clean Direct]", "Clean Direct"),
    ] {
        if let Some(prefix) = trimmed.strip_suffix(suffix) {
            return (prefix.trim(), Some(tag));
        }
        if trimmed.len() >= suffix.len() {
            let split_at = trimmed.len() - suffix.len();
            if trimmed.is_char_boundary(split_at)
                && trimmed[split_at..].eq_ignore_ascii_case(suffix)
            {
                return (trimmed[..split_at].trim(), Some(tag));
            }
        }
    }
    (trimmed, None)
}

/// Canonical physical device key so duplicate endpoints across backends or case variants merge cleanly (UI 4.3 / H12).
pub fn canonical_physical_device_key(raw: &str) -> String {
    let (base, _) = split_device_backend_tag(raw);
    base.split_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .to_ascii_lowercase()
}

/// Returns one entry per physical audio device, deduplicated cleanly (H12).
pub fn deduplicate_physical_device_names(
    raw_names: &[String],
    primary_device_name: Option<&str>,
) -> Vec<DeviceMenuEntry> {
    let primary_key = primary_device_name
        .map(canonical_physical_device_key)
        .filter(|k| !k.is_empty());

    let mut entries: Vec<DeviceMenuEntry> = Vec::new();
    for raw in raw_names {
        let (base_name, backend_opt) = split_device_backend_tag(raw);
        let clean_name = base_name.split_whitespace().collect::<Vec<_>>().join(" ");
        if clean_name.is_empty() || clean_name.eq_ignore_ascii_case("None") {
            continue;
        }
        let key = clean_name.to_ascii_lowercase();
        let is_primary = primary_key.as_ref().is_some_and(|pk| pk == &key);

        if let Some(existing) = entries.iter_mut().find(|e| e.key == key) {
            if let Some(tag) = backend_opt {
                if !existing.backends.iter().any(|b| b == tag) {
                    existing.backends.push(tag.to_string());
                }
            }
            existing.is_primary |= is_primary;
        } else {
            let mut backends = Vec::new();
            if let Some(tag) = backend_opt {
                backends.push(tag.to_string());
            }
            entries.push(DeviceMenuEntry {
                key,
                display_name: clean_name,
                backends,
                is_primary,
            });
        }
    }
    entries
}

pub type ShellCommandCallback = std::rc::Rc<dyn Fn(ShellCommand)>;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DestWarning {
    None,
    OfflineDevice,
    MutedWithLiveSends,
    MonitorMicEcho,
}

#[derive(Clone, Debug)]
pub struct RoutingDestCol {
    pub id: String,
    pub label: String,
    pub group: String,
    pub muted: bool,
    pub monitor: bool,
    pub warning: DestWarning,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CrosspointMark {
    Empty,
    Partial,
    Routed,
}

#[derive(Clone, Debug)]
pub struct RoutingSourceRow {
    pub id: String,
    pub label: String,
    pub group: String,
    pub live_mic: bool,
    pub muted: bool,
    pub sends_enabled: Vec<bool>,
}

#[derive(Clone, Debug)]
pub struct RoutingMatrixState {
    pub presets: Vec<String>,
    pub active_preset_idx: usize,
    pub modified: bool,
    pub dests: Vec<RoutingDestCol>,
    pub sources: Vec<RoutingSourceRow>,
    pub collapsed_groups: Vec<String>,
    pub focus_row: Option<usize>,
    pub focus_col: Option<usize>,
}

impl RoutingMatrixState {
    pub fn sample_default() -> Self {
        Self {
            presets: vec![
                "Main Matrix".to_string(),
                "1-to-1 Direct Split".to_string(),
                "Broadcast & Stream".to_string(),
            ],
            active_preset_idx: 2,
            modified: false,
            dests: vec![
                RoutingDestCol {
                    id: "out.1".to_string(),
                    label: "OUT 1 STREAM".to_string(),
                    group: "Outputs".to_string(),
                    muted: false,
                    monitor: false,
                    warning: DestWarning::None,
                },
                RoutingDestCol {
                    id: "out.2".to_string(),
                    label: "OUT 2 MONITOR".to_string(),
                    group: "Outputs".to_string(),
                    muted: false,
                    monitor: true,
                    warning: DestWarning::MonitorMicEcho,
                },
                RoutingDestCol {
                    id: "out.3".to_string(),
                    label: "OUT 3 DISCORD".to_string(),
                    group: "Outputs".to_string(),
                    muted: true,
                    monitor: false,
                    warning: DestWarning::MutedWithLiveSends,
                },
                RoutingDestCol {
                    id: "out.4".to_string(),
                    label: "OUT 4 REC".to_string(),
                    group: "Outputs".to_string(),
                    muted: false,
                    monitor: false,
                    warning: DestWarning::None,
                },
                RoutingDestCol {
                    id: "out.5".to_string(),
                    label: "OUT 5 HEADPHONES".to_string(),
                    group: "Personal".to_string(),
                    muted: false,
                    monitor: true,
                    warning: DestWarning::None,
                },
                RoutingDestCol {
                    id: "out.6".to_string(),
                    label: "OUT 6 SPARE".to_string(),
                    group: "Personal".to_string(),
                    muted: false,
                    monitor: false,
                    warning: DestWarning::OfflineDevice,
                },
            ],
            sources: vec![
                RoutingSourceRow {
                    id: "ch.1".to_string(),
                    label: "CH 01 Lead Mic".to_string(),
                    group: "Mics & Vocals".to_string(),
                    live_mic: true,
                    muted: false,
                    sends_enabled: vec![true, true, true, true, true, false],
                },
                RoutingSourceRow {
                    id: "ch.2".to_string(),
                    label: "CH 02 Guest Mic".to_string(),
                    group: "Mics & Vocals".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, true, false, true, true, false],
                },
                RoutingSourceRow {
                    id: "ch.3".to_string(),
                    label: "CH 03 Co-Host".to_string(),
                    group: "Mics & Vocals".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, true, false, false, true, false],
                },
                RoutingSourceRow {
                    id: "ch.4".to_string(),
                    label: "CH 04 Game Audio".to_string(),
                    group: "Desktop & Apps".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, true, false, true, true, false],
                },
                RoutingSourceRow {
                    id: "ch.5".to_string(),
                    label: "CH 05 Discord".to_string(),
                    group: "Desktop & Apps".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, true, true, false, true, false],
                },
                RoutingSourceRow {
                    id: "ch.6".to_string(),
                    label: "CH 06 BGM".to_string(),
                    group: "Desktop & Apps".to_string(),
                    live_mic: false,
                    muted: true,
                    sends_enabled: vec![true, false, false, true, false, false],
                },
                RoutingSourceRow {
                    id: "ch.7".to_string(),
                    label: "CH 07 SoundPad".to_string(),
                    group: "Music & SFX".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, true, false, true, true, false],
                },
                RoutingSourceRow {
                    id: "ch.8".to_string(),
                    label: "CH 08 Synth Gen".to_string(),
                    group: "Music & SFX".to_string(),
                    live_mic: false,
                    muted: false,
                    sends_enabled: vec![true, false, false, false, false, true],
                },
            ],
            collapsed_groups: Vec::new(),
            focus_row: Some(0),
            focus_col: Some(1),
        }
    }
}

#[derive(Clone, Debug)]
pub struct DesktopShellState {
    pub presets: Vec<PresetButtonState>,
    pub mic_live: bool,
    pub on_air: bool,
    pub clock_hms: String,
    pub clock_second_tick: u32,
    pub monitor_label: String,
    pub headphone_label: String,
    pub echo_risk: bool,
    pub sample_rate_hz: u32,
    pub block_size: u32,
    pub latency_ms: f32,
    pub dsp_load_pct: f32,
    pub xrun_count: u32,
    pub device_healthy: bool,
    pub remote_clients: u32,
    pub session_name: String,
    pub session_dirty: bool,
    pub active_panel: String,
    pub preset_list_open: bool,
    pub overflow_menu_open: bool,
    pub link_status: String,
    pub pipe_connected: bool,
    pub status_message: String,
    pub mix_focus: MixFocus,
    pub meter_mode: MeterDisplayMode,
    pub broadcast_meter_mode: BroadcastMeterMode,
    pub selected_bank: BankTab,
    pub strip_scroll_offset: usize,
    pub output_scroll_offset: usize,
    pub bus_scroll_offset: usize,
    pub hovered_output_tooltip: Option<usize>,
    pub master_meter: MeterState,
    pub master_fader_db: f32,
    pub master_lufs_m: f32,
    pub monitor_dim: bool,
    pub monitor_mono: bool,
    pub monitor_fader_db: f32,
    pub monitor_meter: MeterState,
    pub strips: Vec<StripWidgetState>,
    pub outputs: Vec<OutputStripState>,
    pub groups: Vec<BusStripState>,
    pub vcas: Vec<BusStripState>,
    pub auxes: Vec<BusStripState>,
    pub matrices: Vec<BusStripState>,
    pub available_input_devices: Vec<String>,
    pub available_output_devices: Vec<String>,
    pub panel_host: SidePanelHostState,
    pub routing: RoutingMatrixState,
}

impl Default for DesktopShellState {
    fn default() -> Self {
        let mut strips = Vec::with_capacity(8);
        let defs = [
            ("Lead Mic", "Main Mic 1", -2.5_f32, -11.2_f32, false, false),
            ("Guest", "Discord", -6.0, -18.5, false, false),
            ("Game", "WASAPI Game", -8.0, -14.0, false, true),
            ("BGM", "Spotify.exe", -14.0, -45.0, true, false),
            ("Alerts", "OBS Browser", -4.5, -22.0, false, false),
            ("Synth", "Sine 1 kHz", -12.0, -12.0, false, false),
            ("FX Ret", "Aux 1-2", -3.0, -28.0, false, false),
            ("Line In", "Dual 3-4", 0.0, -52.0, false, false),
            ("VTS App", "VTube Studio", -5.0, -24.0, false, false),
            ("Browser", "Firefox.exe", -10.5, -31.0, false, false),
            ("SoundPad", "Sampler Bus", -4.0, -19.0, false, false),
            ("Co-Host", "Line 5-6", -3.5, -16.0, false, false),
            ("Guitar", "Inst In 1", -7.0, -27.0, false, false),
            ("Piano", "Inst In 2-3", -9.0, -34.0, false, false),
            ("Click", "Pink Noise", -24.0, -48.0, true, false),
            ("Spare", "None", -60.0, -60.0, false, false),
        ];
        for (idx, (name, src, fader, lvl, muted, solo)) in defs.iter().enumerate() {
            strips.push(StripWidgetState {
                channel_number: idx + 1,
                name: (*name).to_string(),
                source_label: (*src).to_string(),
                gain_db: if idx == 0 { 4.5 } else { 0.0 },
                fader_db: *fader,
                pan: 0.0,
                muted: *muted,
                solo: *solo,
                on: !*muted,
                eq_active: idx == 0,
                dyn_active: idx == 0 || idx == 2,
                pre_gain_dbfs: *lvl,
                meter: MeterState::from_db(*lvl, *lvl - 1.1),
                ..Default::default()
            });
        }

        Self {
            presets: vec![
                PresetButtonState {
                    id: "mode.singing".to_string(),
                    label: "SINGING".to_string(),
                    active: false,
                    modified: false,
                    recall_ms: 2.4,
                    scope: "All".to_string(),
                    fade_ms: 5.0,
                },
                PresetButtonState {
                    id: "mode.chat".to_string(),
                    label: "CHAT".to_string(),
                    active: false,
                    modified: false,
                    recall_ms: 2.1,
                    scope: "All".to_string(),
                    fade_ms: 5.0,
                },
                PresetButtonState {
                    id: "mode.narrator".to_string(),
                    label: "NARRATOR".to_string(),
                    active: false,
                    modified: false,
                    recall_ms: 2.3,
                    scope: "All".to_string(),
                    fade_ms: 5.0,
                },
                PresetButtonState {
                    id: "mode.radio".to_string(),
                    label: "RADIO".to_string(),
                    active: true,
                    modified: false,
                    recall_ms: 2.6,
                    scope: "All".to_string(),
                    fade_ms: 5.0,
                },
            ],
            mic_live: true,
            on_air: true,
            clock_hms: "19:07:24".to_string(),
            clock_second_tick: 24,
            monitor_label: "STREAM".to_string(),
            headphone_label: "ACTIVE".to_string(),
            echo_risk: true,
            sample_rate_hz: 48000,
            block_size: 128,
            latency_ms: 4.2,
            dsp_load_pct: 1.4,
            xrun_count: 0,
            device_healthy: true,
            remote_clients: 2,
            session_name: "EveningBroadcast.dsd".to_string(),
            session_dirty: false,
            active_panel: String::new(),
            preset_list_open: false,
            overflow_menu_open: false,
            link_status: "LOCAL LINK OK".to_string(),
            pipe_connected: true,
            status_message: String::new(),
            mix_focus: MixFocus::Main,
            meter_mode: MeterDisplayMode::Peak,
            broadcast_meter_mode: BroadcastMeterMode::SamplePeak,
            selected_bank: BankTab::Ch1_8,
            strip_scroll_offset: 0,
            output_scroll_offset: 0,
            bus_scroll_offset: 0,
            hovered_output_tooltip: None,
            master_meter: MeterState::from_db(-7.5, -8.1),
            master_fader_db: 0.0,
            master_lufs_m: -14.2,
            monitor_dim: false,
            monitor_mono: false,
            monitor_fader_db: -6.0,
            monitor_meter: MeterState::from_db(-11.0, -11.4),
            strips,
            outputs: vec![
                OutputStripState {
                    output_number: 1,
                    name: "Stream".to_string(),
                    device_name: "Default Master Out".to_string(),
                    role_label: "STREAM OUTPUT".to_string(),
                    sample_rate_hz: 48000,
                    fifo_fill_pct: 0.0,
                    drift_ms: 0.0,
                    underruns: 0,
                    is_primary_direct: true,
                    fader_db: 0.0,
                    muted: false,
                    monitor: false,
                    limiter_gr_db: 0.8,
                    peak_dbfs: -7.5,
                    meter: MeterState::from_db(-7.5, -8.1),
                    meter_mode: BroadcastMeterMode::SamplePeak,
                    active_device_menu_open: false,
                },
                OutputStripState {
                    output_number: 2,
                    name: "Monitor".to_string(),
                    device_name: "Headphones (Realtek USB2.0 Audio)".to_string(),
                    role_label: "MONITOR DEST".to_string(),
                    sample_rate_hz: 48000,
                    fifo_fill_pct: 52.0,
                    drift_ms: 0.04,
                    underruns: 0,
                    is_primary_direct: false,
                    fader_db: -4.0,
                    muted: false,
                    monitor: true,
                    limiter_gr_db: 0.0,
                    peak_dbfs: -11.2,
                    meter: MeterState::from_db(-11.2, -11.6),
                    meter_mode: BroadcastMeterMode::SamplePeak,
                    active_device_menu_open: false,
                },
                OutputStripState {
                    output_number: 3,
                    name: "Record".to_string(),
                    device_name: "CABLE Input (VB-Audio Virtual Cable)".to_string(),
                    role_label: "RECORD FEED".to_string(),
                    sample_rate_hz: 48000,
                    fifo_fill_pct: 49.0,
                    drift_ms: -0.02,
                    underruns: 0,
                    is_primary_direct: false,
                    fader_db: 0.0,
                    muted: false,
                    monitor: false,
                    limiter_gr_db: 0.3,
                    peak_dbfs: -12.8,
                    meter: MeterState::from_db(-12.8, -13.1),
                    meter_mode: BroadcastMeterMode::SamplePeak,
                    active_device_menu_open: false,
                },
                OutputStripState {
                    output_number: 4,
                    name: "Guest N-1".to_string(),
                    device_name: "DSD Chat (Virtual Endpoint)".to_string(),
                    role_label: "GUEST N-1".to_string(),
                    sample_rate_hz: 48000,
                    fifo_fill_pct: 50.0,
                    drift_ms: 0.0,
                    underruns: 0,
                    is_primary_direct: false,
                    fader_db: -2.0,
                    muted: false,
                    monitor: false,
                    limiter_gr_db: 0.0,
                    peak_dbfs: -16.4,
                    meter: MeterState::from_db(-16.4, -16.9),
                    meter_mode: BroadcastMeterMode::SamplePeak,
                    active_device_menu_open: false,
                },
            ],
            groups: (0..4)
                .map(|i| BusStripState {
                    bus_id: format!("grp.{}", i + 1),
                    badge: format!("GRP {}", i + 1),
                    name: ["Vocals Grp", "Guest Grp", "Game Grp", "Music Grp"][i].to_string(),
                    role: "GROUP BUS".to_string(),
                    fader_db: 0.0,
                    muted: false,
                    solo: false,
                    on: true,
                    limiter_gr_db: 0.0,
                    meter: MeterState::from_db(-14.0 - i as f32 * 3.0, -14.5 - i as f32 * 3.0),
                })
                .collect(),
            vcas: (0..4)
                .map(|i| BusStripState {
                    bus_id: format!("vca.{}", i + 1),
                    badge: format!("VCA {}", i + 1),
                    name: ["Talent VCA", "Music VCA", "FX VCA", "Master VCA"][i].to_string(),
                    role: "VCA CONTROL".to_string(),
                    fader_db: 0.0,
                    muted: false,
                    solo: false,
                    on: true,
                    limiter_gr_db: 0.0,
                    meter: MeterState::default(),
                })
                .collect(),
            auxes: (0..8)
                .map(|i| BusStripState {
                    bus_id: format!("aux.{}", i + 1),
                    badge: format!("AUX {}", i + 1),
                    name: format!("Aux {}", i + 1),
                    role: "AUX SEND BUS".to_string(),
                    fader_db: -6.0,
                    muted: i >= 4,
                    solo: false,
                    on: true,
                    limiter_gr_db: 0.0,
                    meter: MeterState::from_db(-22.0, -22.5),
                })
                .collect(),
            matrices: (0..8)
                .map(|i| BusStripState {
                    bus_id: format!("mtx.{}", i + 1),
                    badge: format!("MTX {}", i + 1),
                    name: match i {
                        0 => "Stream Mtx".to_string(),
                        1 => "Record Mtx".to_string(),
                        2 => "Monitor Mtx".to_string(),
                        3 => "Guest N-1".to_string(),
                        _ => format!("Matrix {}", i + 1),
                    },
                    role: "MATRIX BUS".to_string(),
                    fader_db: 0.0,
                    muted: i >= 4,
                    solo: false,
                    on: true,
                    limiter_gr_db: if i == 0 { 0.4 } else { 0.0 },
                    meter: MeterState::from_db(-10.5 - i as f32 * 2.0, -11.0 - i as f32 * 2.0),
                })
                .collect(),
            available_input_devices: vec![
                "Microphone (Shure MV7)".to_string(),
                "Microphone (Shure MV7) [Shared]".to_string(),
                "Line In (Focusrite Scarlett 2i2) [Exclusive]".to_string(),
                "CABLE Output (VB-Audio Virtual Cable)".to_string(),
            ],
            available_output_devices: vec![
                "Default Master Out".to_string(),
                "Headphones (Realtek USB2.0 Audio) [Shared]".to_string(),
                "Headphones (Realtek USB2.0 Audio) [Exclusive]".to_string(),
                "CABLE Input (VB-Audio Virtual Cable) [Low Latency]".to_string(),
                "DSD Chat (Virtual Endpoint)".to_string(),
            ],
            panel_host: SidePanelHostState::default(),
            routing: RoutingMatrixState::sample_default(),
        }
    }
}

impl DesktopShellState {
    pub fn trigger_preset_slot(&mut self, slot_1_based: usize) -> Option<String> {
        if slot_1_based == 0 || slot_1_based > self.presets.len().min(9) {
            return None;
        }
        let target_id = self.presets[slot_1_based - 1].id.clone();
        self.activate_preset_by_id(&target_id);
        Some(target_id)
    }

    pub fn activate_preset_by_id(&mut self, id: &str) -> bool {
        let mut found = false;
        for p in &mut self.presets {
            if p.id == id {
                p.active = true;
                p.modified = false;
                found = true;
            } else {
                p.active = false;
                p.modified = false;
            }
        }
        found
    }

    pub fn mark_active_preset_modified(&mut self) {
        for p in &mut self.presets {
            if p.active {
                p.modified = true;
            }
        }
    }

    /// Recomputes `mic_live` and `echo_risk` from live strip & routing state per SPEC_UI_REWORK 4.1.
    pub fn refresh_live_flags(&mut self) {
        let ch1_live = self
            .strips
            .first()
            .map(|s| s.on && !s.muted && s.fader_db > -59.0)
            .unwrap_or(false);
        let any_mic_row_live = self
            .routing
            .sources
            .iter()
            .filter(|src| src.live_mic)
            .any(|src| {
                let ch_idx = src
                    .id
                    .strip_prefix("ch.")
                    .and_then(|s| s.parse::<usize>().ok())
                    .map(|n| n.saturating_sub(1));
                ch_idx
                    .and_then(|i| self.strips.get(i))
                    .map(|s| s.on && !s.muted && s.fader_db > -59.0)
                    .unwrap_or(!src.muted)
            });

        self.mic_live = ch1_live || any_mic_row_live;
        self.on_air = self.mic_live;

        let echo = self.mic_live
            && self
                .routing
                .sources
                .iter()
                .filter(|s| s.live_mic && !s.muted)
                .any(|src| {
                    self.routing.dests.iter().enumerate().any(|(col, d)| {
                        d.monitor && !d.muted && src.sends_enabled.get(col) == Some(&true)
                    })
                });
        self.echo_risk = echo;
    }

    pub fn select_bank(&mut self, bank: BankTab) {
        self.selected_bank = bank;
        if bank.is_channel_bank() {
            let target = bank.channel_start_idx();
            let max_start = self.strips.len().saturating_sub(1);
            self.strip_scroll_offset = target.min(max_start);
        } else {
            self.bus_scroll_offset = 0;
        }
    }

    pub fn scroll_strips_by(&mut self, delta: isize, bay_avail_w: f32) -> bool {
        let layout = calc_snapped_strip_bay_layout(
            bay_avail_w,
            118.0,
            4.0,
            self.strips.len(),
            self.strip_scroll_offset,
        );
        let next = if delta < 0 {
            layout.first_visible.saturating_sub((-delta) as usize)
        } else {
            (layout.first_visible + delta as usize).min(layout.max_offset)
        };
        if next != self.strip_scroll_offset {
            self.strip_scroll_offset = next;
            if self.selected_bank.is_channel_bank() {
                self.selected_bank = BankTab::for_channel_offset(next);
            }
            true
        } else {
            false
        }
    }

    pub fn set_all_output_meter_modes(&mut self, mode: BroadcastMeterMode) {
        self.broadcast_meter_mode = mode;
        for out in &mut self.outputs {
            out.meter_mode = mode;
        }
    }

    pub fn deduplicated_input_menu(&self) -> Vec<DeviceMenuEntry> {
        let primary = self.strips.first().map(|s| s.source_label.as_str());
        deduplicate_physical_device_names(&self.available_input_devices, primary)
    }

    pub fn deduplicated_output_menu(&self) -> Vec<DeviceMenuEntry> {
        let primary = self
            .outputs
            .iter()
            .find(|o| o.is_primary_direct)
            .map(|o| o.device_name.as_str());
        deduplicate_physical_device_names(&self.available_output_devices, primary)
    }

    pub fn active_bus_bank_strips(&self) -> &[BusStripState] {
        match self.selected_bank {
            BankTab::Groups => &self.groups,
            BankTab::Vcas => &self.vcas,
            BankTab::Aux => &self.auxes,
            BankTab::Matrix => &self.matrices,
            _ => &[],
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preset_slots_and_live_flags_behave_per_spec() {
        let mut st = DesktopShellState::default();
        assert_eq!(st.trigger_preset_slot(1).as_deref(), Some("mode.singing"));
        assert!(st.presets[0].active);
        assert!(!st.presets[3].active);
        st.mark_active_preset_modified();
        assert!(st.presets[0].modified);

        assert_eq!(st.trigger_preset_slot(2).as_deref(), Some("mode.chat"));
        assert!(!st.presets[0].modified);
        assert!(st.presets[1].active);

        st.strips[0].muted = true;
        st.routing.sources[0].muted = true;
        st.refresh_live_flags();
        assert!(!st.mic_live);
        assert!(!st.echo_risk);

        st.strips[0].muted = false;
        st.routing.sources[0].muted = false;
        st.refresh_live_flags();
        assert!(st.mic_live);
        assert!(st.echo_risk);
    }

    #[test]
    fn no_half_strip_visible_at_any_width() {
        for &win_w in &[1280.0_f32, 1366.0, 1440.0, 1920.0, 2560.0] {
            let right_w = if win_w >= 1760.0 { 572.0 } else { 348.0 };
            let bay_w = (win_w - 16.0 - right_w - 8.0).max(120.0);
            for offset in 0..16 {
                let lay = calc_snapped_strip_bay_layout(bay_w, 118.0, 4.0, 16, offset);
                assert!(
                    lay.row_w <= bay_w + 0.01,
                    "bay overflowed at w={win_w}: row_w={} > bay_w={bay_w}",
                    lay.row_w
                );
                let exact_sum = lay.visible_count as f32 * 118.0
                    + (lay.visible_count.saturating_sub(1)) as f32 * 4.0;
                assert!(
                    (lay.row_w - exact_sum).abs() < 0.01,
                    "rendered width must equal an integer number of whole 118px strips"
                );
                assert!(lay.first_visible + lay.visible_count <= 16);
            }
        }
    }

    #[test]
    fn device_menu_deduplicates_physical_devices() {
        let raw = vec![
            "Microphone (Shure MV7)".to_string(),
            "Microphone (Shure MV7) [Shared]".to_string(),
            "Microphone (Shure MV7) [Exclusive]".to_string(),
            "  microphone (shure   mv7) [Low Latency]".to_string(),
            "Line In (Focusrite) [Exclusive]".to_string(),
            "None".to_string(),
        ];
        let dedup = deduplicate_physical_device_names(&raw, Some("Microphone (Shure MV7)"));
        assert_eq!(dedup.len(), 2);
        assert_eq!(dedup[0].display_name, "Microphone (Shure MV7)");
        assert!(dedup[0].is_primary);
        assert_eq!(
            dedup[0].backends,
            vec!["Shared", "Exclusive", "Low Latency"]
        );
        assert_eq!(dedup[1].display_name, "Line In (Focusrite)");
        assert!(!dedup[1].is_primary);
        assert_eq!(dedup[1].backends, vec!["Exclusive"]);
    }

    #[test]
    fn output_strip_roles_tooltip_and_bank_snap_work() {
        let mut st = DesktopShellState::default();
        for out in &st.outputs {
            assert!(
                !out.role_label.to_ascii_uppercase().contains("MASTER BUS"),
                "plain output {} must never say MASTER BUS: {}",
                out.output_number,
                out.role_label
            );
            let tip = out.format_tooltip();
            assert!(tip.contains(&out.device_name));
            assert!(tip.contains("48000 Hz"));
            if !out.is_primary_direct {
                assert!(tip.contains("FIFO"));
            }
        }
        st.select_bank(BankTab::Ch9_16);
        assert_eq!(st.strip_scroll_offset, 8);
        assert_eq!(st.selected_bank, BankTab::Ch9_16);
        st.select_bank(BankTab::Ch1_8);
        assert_eq!(st.strip_scroll_offset, 0);
    }

    #[test]
    fn side_panel_host_is_non_blocking_dockable_resizable_and_detachable() {
        let mut st = DesktopShellState::default();
        assert!(!st.panel_host.open);
        assert!(!st.panel_host.blocks_mixer_surface());

        for &id in &SidePanelId::ALL {
            st.panel_host.open_panel(id);
            assert!(st.panel_host.open);
            assert!(!st.panel_host.blocks_mixer_surface());
            // Simulate moving CH 1 fader while panel is open (H8: no modal lock)
            st.strips[0].fader_db = -12.5;
            st.mark_active_preset_modified();
            assert!((st.strips[0].fader_db + 12.5).abs() < 1e-4);
            assert!(st.panel_host.open);
        }

        st.panel_host.resize_width(520.0);
        assert_eq!(st.panel_host.docked_width_px(), 520.0);
        st.panel_host.resize_width(9999.0);
        assert_eq!(st.panel_host.docked_width_px(), 760.0);

        st.panel_host.set_detached(true);
        assert!(st.panel_host.detached);
        assert_eq!(st.panel_host.docked_width_px(), 0.0);
        assert!(!st.panel_host.blocks_mixer_surface());

        st.panel_host.set_detached(false);
        assert!(!st.panel_host.detached);
        assert_eq!(st.panel_host.docked_width_px(), 760.0);
    }
}

#[derive(Clone, Debug)]
pub struct LabeledRect {
    pub name: String,
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl LabeledRect {
    pub fn overlaps(&self, other: &Self) -> bool {
        if self.w <= 0.0 || self.h <= 0.0 || other.w <= 0.0 || other.h <= 0.0 {
            return false;
        }
        self.x < other.x + other.w
            && self.x + self.w > other.x
            && self.y < other.y + other.h
            && self.y + self.h > other.y
    }
}

pub fn find_first_overlap(rects: &[LabeledRect]) -> Option<(&LabeledRect, &LabeledRect)> {
    for i in 0..rects.len() {
        for j in (i + 1)..rects.len() {
            if rects[i].overlaps(&rects[j]) {
                return Some((&rects[i], &rects[j]));
            }
        }
    }
    None
}
