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

#[derive(Clone, Debug)]
pub enum ShellCommand {
    RecallPreset(String),
    StorePreset { name: String },
    SetParamFloat { id: String, value: f32 },
    SetParamBool { id: String, value: bool },
    RequestStateRefresh,
    TogglePanel(String),
    SetMixFocus(MixFocus),
    SetMeterMode(MeterDisplayMode),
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
    pub master_meter: MeterState,
    pub master_fader_db: f32,
    pub master_lufs_m: f32,
    pub strips: Vec<StripWidgetState>,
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
            master_meter: MeterState::from_db(-7.5, -8.1),
            master_fader_db: 0.0,
            master_lufs_m: -14.2,
            strips,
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
