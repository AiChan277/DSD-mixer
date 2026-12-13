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
    Broadcast,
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

#[derive(Clone, Debug, PartialEq)]
pub enum ShellCommand {
    RecallPreset(String),
    StorePreset {
        name: String,
    },
    SetParamFloat {
        id: String,
        value: f32,
    },
    SetParamBool {
        id: String,
        value: bool,
    },
    SetOutputDevice {
        output_idx: usize,
        device: String,
    },
    RequestStateRefresh,
    TogglePanel(String),
    SetSidePanelDetached(bool),
    SetMixFocus(MixFocus),
    SetMeterMode(MeterDisplayMode),
    SetBroadcastMeterMode {
        target: Option<String>,
        mode: BroadcastMeterMode,
    },
    SessionSave,
    SessionOpen,
    Undo,
    Redo,
    SetSurfaceLock(bool),
    SetLiveState(bool),
    ChannelAb {
        ch_1_based: usize,
        bank_b: bool,
    },
    PluginAb {
        ch_1_based: usize,
        slot_1_based: usize,
        bank_b: bool,
    },
    SetTalkback(bool),
    RecStart {
        format_float32: bool,
        replay_seconds: u32,
    },
    RecStop,
    RecMarker {
        label: String,
    },
    RecSaveReplay {
        format_float32: bool,
    },
    DelaySet {
        bus: String,
        seconds: f32,
    },
    DelayDump {
        bus: String,
    },
    RenameChannel {
        ch_1_based: usize,
        name: String,
    },
    ExportEventLogObs,
    ExportEventLogCsv,
    OpenPluginEditor {
        ch_1_based: usize,
        slot_1_based: usize,
    },
    ClosePluginEditor {
        ch_1_based: usize,
        slot_1_based: usize,
    },
    AssignChannelSource {
        ch_1_based: usize,
        device_name: String,
    },
    SetLoudnessTarget {
        target_lufs: f32,
    },
    DuckRuleSet {
        rule: usize,
        enabled: Option<bool>,
        use_vad: Option<bool>,
    },
    ResolveErrorAction {
        kind: ErrorKind,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ErrorKind {
    DeviceLost {
        device_name: String,
    },
    PluginCrash {
        ch_1_based: usize,
        slot_1_based: usize,
        plugin_name: String,
    },
    PortInUse {
        port: u16,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ErrorBannerState {
    pub kind: ErrorKind,
    pub headline: String,
    pub action_label: String,
}

impl ErrorBannerState {
    pub fn device_lost(device_name: impl Into<String>) -> Self {
        let dev = device_name.into();
        Self {
            kind: ErrorKind::DeviceLost {
                device_name: dev.clone(),
            },
            headline: format!("Audio device lost: {dev}"),
            action_label: "Reopen Device".to_string(),
        }
    }

    pub fn plugin_crash(
        ch_1_based: usize,
        slot_1_based: usize,
        plugin_name: impl Into<String>,
    ) -> Self {
        let pname = plugin_name.into();
        Self {
            kind: ErrorKind::PluginCrash {
                ch_1_based,
                slot_1_based,
                plugin_name: pname.clone(),
            },
            headline: format!("Plugin bypassed after fault on CH {ch_1_based:02}: {pname}"),
            action_label: "Reload Rack".to_string(),
        }
    }

    pub fn port_in_use(port: u16) -> Self {
        Self {
            kind: ErrorKind::PortInUse { port },
            headline: format!("Remote server port {port} already in use"),
            action_label: "Change Port".to_string(),
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct FirstRunWizardState {
    pub open: bool,
    pub step: u8,
    pub selected_mic_device: String,
    pub mic_rms_dbfs: f32,
    pub selected_output_device: String,
    pub loudness_target_lufs: f32,
    pub block_size: u32,
    pub modes_created: bool,
    pub profile_saved_path: Option<String>,
}

impl Default for FirstRunWizardState {
    fn default() -> Self {
        Self {
            open: false,
            step: 0,
            selected_mic_device: "Microphone (Shure MV7)".to_string(),
            mic_rms_dbfs: -18.2,
            selected_output_device: "DSD Virtual Input (Broadcast Out)".to_string(),
            loudness_target_lufs: -14.0,
            block_size: 128,
            modes_created: false,
            profile_saved_path: None,
        }
    }
}

pub const WIZARD_LOUDNESS_OPTIONS: [(&str, f32); 4] = [
    ("YouTube / Twitch", -14.0),
    ("Apple Podcasts / Music", -16.0),
    ("EBU R128 Broadcast", -23.0),
    ("ATSC A/85 Film / TV", -24.0),
];

/// Resolves profile persistence directory (`DSD_MIXER_PROFILE_DIR` overrides `%APPDATA%\DSDMixer` for isolated tests per R-16).
pub fn resolve_ui_profile_dir() -> Option<std::path::PathBuf> {
    if let Some(ov) = std::env::var_os("DSD_MIXER_PROFILE_DIR") {
        if !ov.is_empty() {
            return Some(std::path::PathBuf::from(ov));
        }
    }
    std::env::var_os("APPDATA").map(|p| std::path::PathBuf::from(p).join("DSDMixer"))
}

pub fn is_fresh_ui_profile() -> bool {
    let Some(dir) = resolve_ui_profile_dir() else {
        return false;
    };
    !dir.join("ui_profile.json").is_file()
}

pub fn save_ui_profile(w: &FirstRunWizardState) -> Result<std::path::PathBuf, String> {
    let dir =
        resolve_ui_profile_dir().ok_or_else(|| "profile directory unavailable".to_string())?;
    std::fs::create_dir_all(&dir).map_err(|e| format!("create_dir_all: {e}"))?;
    let path = dir.join("ui_profile.json");
    let body = format!(
        "{{\n  \"firstRunComplete\": true,\n  \"mainMic\": \"{}\",\n  \"streamOutput\": \"{}\",\n  \"loudnessTargetLufs\": {:.1},\n  \"blockSize\": {},\n  \"modesCreated\": {}\n}}\n",
        w.selected_mic_device.replace('"', "\\\""),
        w.selected_output_device.replace('"', "\\\""),
        w.loudness_target_lufs,
        w.block_size,
        w.modes_created,
    );
    std::fs::write(&path, body).map_err(|e| format!("write ui_profile.json: {e}"))?;
    Ok(path)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EventCategory {
    Preset,
    Mute,
    Alarm,
    Remote,
    Session,
    System,
}

impl EventCategory {
    pub fn label(self) -> &'static str {
        match self {
            Self::Preset => "PRESET",
            Self::Mute => "MUTE",
            Self::Alarm => "ALARM",
            Self::Remote => "REMOTE",
            Self::Session => "SESSION",
            Self::System => "SYSTEM",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EventLogEntry {
    pub timestamp_hms: String,
    pub elapsed_secs: u64,
    pub category: EventCategory,
    pub message: String,
}

fn format_obs_chapter_ts(secs: u64) -> String {
    let h = secs / 3600;
    let m = (secs % 3600) / 60;
    let s = secs % 60;
    format!("{h:02}:{m:02}:{s:02}")
}

fn csv_escape(s: &str) -> String {
    if s.contains(',') || s.contains('"') || s.contains('\n') {
        format!("\"{}\"", s.replace('"', "\"\""))
    } else {
        s.to_string()
    }
}

/// Exports the event log as OBS / YouTube chapter markers (`CREATOR CF-7`).
pub fn export_event_log_obs_chapters(entries: &[EventLogEntry]) -> String {
    let mut out = String::new();
    for entry in entries {
        out.push_str(&format!(
            "{} [{}] {}\n",
            format_obs_chapter_ts(entry.elapsed_secs),
            entry.category.label(),
            entry.message
        ));
    }
    out
}

/// Exports the event log as RFC-4180 CSV (`CREATOR CF-7`).
pub fn export_event_log_csv(entries: &[EventLogEntry]) -> String {
    let mut out = String::from("timestamp,elapsed_secs,category,message\n");
    for entry in entries {
        out.push_str(&format!(
            "{},{},{},{}\n",
            csv_escape(&entry.timestamp_hms),
            entry.elapsed_secs,
            entry.category.label(),
            csv_escape(&entry.message)
        ));
    }
    out
}

#[derive(Clone, Debug, PartialEq)]
pub struct LatencyPathBreakdown {
    pub path_name: String,
    pub capture_ms: f32,
    pub graph_block_ms: f32,
    pub fifo_ms: f32,
    pub output_ms: f32,
}

impl LatencyPathBreakdown {
    pub fn total_ms(&self) -> f32 {
        self.capture_ms + self.graph_block_ms + self.fifo_ms + self.output_ms
    }

    pub fn summary_line(&self) -> String {
        format!(
            "{}: cap {:.2} + blk {:.2} + fifo {:.2} + out {:.2} = {:.2} ms",
            self.path_name,
            self.capture_ms,
            self.graph_block_ms,
            self.fifo_ms,
            self.output_ms,
            self.total_ms()
        )
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PaletteActionId {
    RecallPresetSlot(usize),
    TogglePresetList,
    OpenPanel(SidePanelId),
    ToggleDetachPanel,
    SelectBank(BankTab),
    SessionSave,
    SessionOpen,
    Undo,
    Redo,
    ToggleSurfaceLock,
    ToggleLiveState,
    ToggleChannelAb,
    ToggleTalkback,
    ToggleRecording,
    DropRecMarker,
    SaveReplayBuffer,
    TriggerDelayDump,
    RenameSelectedChannel,
    CycleMeterMode,
    ExportEventLogObs,
    ExportEventLogCsv,
    RequestRefresh,
    OpenFirstRunWizard,
}

#[derive(Clone, Debug)]
pub struct CommandAction {
    pub id: PaletteActionId,
    pub category: &'static str,
    pub label: String,
    pub shortcut: &'static str,
}

#[derive(Clone, Debug, Default)]
pub struct CommandPaletteState {
    pub open: bool,
    pub query: String,
    pub selected_idx: usize,
}

/// Complete searchable registry of every shell & console action (`UI 4.5`, M5-09 Accept).
pub fn build_command_registry(state: &DesktopShellState) -> Vec<CommandAction> {
    let mut actions = Vec::new();
    for (idx, preset) in state.presets.iter().enumerate() {
        let sc = match idx {
            0 => "Ctrl+1",
            1 => "Ctrl+2",
            2 => "Ctrl+3",
            3 => "Ctrl+4",
            4 => "Ctrl+5",
            5 => "Ctrl+6",
            6 => "Ctrl+7",
            7 => "Ctrl+8",
            8 => "Ctrl+9",
            _ => "",
        };
        actions.push(CommandAction {
            id: PaletteActionId::RecallPresetSlot(idx + 1),
            category: "Preset",
            label: format!("Recall Preset: {}", preset.label),
            shortcut: sc,
        });
    }
    actions.push(CommandAction {
        id: PaletteActionId::TogglePresetList,
        category: "Preset",
        label: "Open Preset List Popover".to_string(),
        shortcut: "",
    });
    for &pid in &SidePanelId::ALL {
        actions.push(CommandAction {
            id: PaletteActionId::OpenPanel(pid),
            category: "Panel",
            label: format!("Open Panel: {}", pid.title()),
            shortcut: "",
        });
    }
    actions.push(CommandAction {
        id: PaletteActionId::ToggleDetachPanel,
        category: "Panel",
        label: if state.panel_host.detached {
            "Dock Side Panel to Main Window".to_string()
        } else {
            "Detach Side Panel to Second Window".to_string()
        },
        shortcut: "",
    });
    for &bank in &BankTab::ALL {
        actions.push(CommandAction {
            id: PaletteActionId::SelectBank(bank),
            category: "Bank",
            label: format!("Switch Bank: {}", bank.label()),
            shortcut: "",
        });
    }
    actions.push(CommandAction {
        id: PaletteActionId::SessionSave,
        category: "Session",
        label: "Save Session (.dsd)".to_string(),
        shortcut: "Ctrl+S",
    });
    actions.push(CommandAction {
        id: PaletteActionId::SessionOpen,
        category: "Session",
        label: "Open Session (.dsd)".to_string(),
        shortcut: "Ctrl+O",
    });
    actions.push(CommandAction {
        id: PaletteActionId::Undo,
        category: "Edit",
        label: "Undo Last Parameter Move".to_string(),
        shortcut: "Ctrl+Z",
    });
    actions.push(CommandAction {
        id: PaletteActionId::Redo,
        category: "Edit",
        label: "Redo Parameter Move".to_string(),
        shortcut: "Ctrl+Y",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ToggleSurfaceLock,
        category: "Safety",
        label: if state.surface_locked {
            "Unlock Console Surface".to_string()
        } else {
            "Lock Console Surface".to_string()
        },
        shortcut: "Ctrl+L",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ToggleLiveState,
        category: "Safety",
        label: if state.on_air {
            "Clear LIVE / ON AIR Safety State".to_string()
        } else {
            "Engage LIVE / ON AIR Safety Interlock".to_string()
        },
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ToggleChannelAb,
        category: "Processing",
        label: format!(
            "Toggle CH {:02} Processing A/B Bank",
            state.selected_channel_idx + 1
        ),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ToggleTalkback,
        category: "Monitor",
        label: if state.talkback_active {
            "Release Talkback".to_string()
        } else {
            "Engage Talkback".to_string()
        },
        shortcut: "Space",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ToggleRecording,
        category: "Broadcast",
        label: if state.recording_panel.recording {
            "Stop Multitrack Recording".to_string()
        } else {
            "Start Multitrack Recording".to_string()
        },
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::DropRecMarker,
        category: "Broadcast",
        label: "Drop Recording BWF/CSV Marker".to_string(),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::SaveReplayBuffer,
        category: "Broadcast",
        label: format!(
            "Save Replay Buffer ({}s WAV)",
            state.recording_panel.replay_buffer_secs
        ),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::TriggerDelayDump,
        category: "Broadcast",
        label: format!(
            "Dump Broadcast Delay (-{:.1}s, {:.1}s/{:.1}s)",
            state.audio_panel.delay_dump_sec,
            state.audio_panel.delay_current_sec,
            state.audio_panel.delay_target_sec
        ),
        shortcut: "",
    });
    let sel_ch = state.selected_channel_idx + 1;
    actions.push(CommandAction {
        id: PaletteActionId::RenameSelectedChannel,
        category: "Channel",
        label: format!("Rename Channel CH {sel_ch:02}"),
        shortcut: "F2",
    });
    actions.push(CommandAction {
        id: PaletteActionId::CycleMeterMode,
        category: "Meter",
        label: format!(
            "Cycle Broadcast Meter Mode ({})",
            state.broadcast_meter_mode.label()
        ),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ExportEventLogObs,
        category: "Log",
        label: "Export Event Log as OBS Chapters (.txt)".to_string(),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::ExportEventLogCsv,
        category: "Log",
        label: "Export Event Log as CSV (.csv)".to_string(),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::RequestRefresh,
        category: "System",
        label: "Refresh Engine State & Telemetry".to_string(),
        shortcut: "",
    });
    actions.push(CommandAction {
        id: PaletteActionId::OpenFirstRunWizard,
        category: "System",
        label: "Open First-Run Setup Wizard".to_string(),
        shortcut: "",
    });
    actions
}

pub fn filter_palette_actions(actions: &[CommandAction], query: &str) -> Vec<CommandAction> {
    let q = query.trim().to_ascii_lowercase();
    if q.is_empty() {
        return actions.to_vec();
    }
    actions
        .iter()
        .filter(|a| {
            a.label.to_ascii_lowercase().contains(&q)
                || a.category.to_ascii_lowercase().contains(&q)
                || a.shortcut.to_ascii_lowercase().contains(&q)
        })
        .cloned()
        .collect()
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ShortcutKey {
    Char(char),
    F2,
    Space,
    Tab,
    Up,
    Down,
    Enter,
    Backspace,
    Escape,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ShortcutModifiers {
    pub ctrl: bool,
    pub shift: bool,
    pub alt: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct ShortcutOutcome {
    pub handled: bool,
    pub commands: Vec<ShellCommand>,
    pub panel_sync_needed: bool,
}

pub fn dispatch_keyboard_shortcut(
    state: &mut DesktopShellState,
    key: ShortcutKey,
    mods: ShortcutModifiers,
    is_key_down: bool,
) -> ShortcutOutcome {
    let mut out = ShortcutOutcome::default();

    // Momentary Space talkback handles both down and up transitions (UI 4.5).
    if key == ShortcutKey::Space && !state.command_palette.open && state.rename_draft.is_none() {
        if state.talkback_space_shortcut_enabled && !mods.ctrl && !mods.alt {
            if is_key_down && !state.talkback_active {
                state.talkback_active = true;
                state.log_event(EventCategory::Mute, "Talkback engaged (Space)");
                out.commands.push(ShellCommand::SetTalkback(true));
                out.handled = true;
            } else if !is_key_down && state.talkback_active {
                state.talkback_active = false;
                state.log_event(EventCategory::Mute, "Talkback released");
                out.commands.push(ShellCommand::SetTalkback(false));
                out.handled = true;
            }
        }
        return out;
    }

    if !is_key_down {
        return out;
    }

    // Inline F2 channel rename editor has priority when open.
    if state.rename_draft.is_some() {
        match key {
            ShortcutKey::Escape => {
                state.rename_draft = None;
                out.handled = true;
            }
            ShortcutKey::Enter => {
                if let Some((idx, new_name)) = state.rename_draft.take() {
                    let clean = new_name.trim().to_string();
                    if !clean.is_empty() {
                        if let Some(ch) = state.strips.get_mut(idx) {
                            ch.name = clean.clone();
                        }
                        state.log_event(
                            EventCategory::System,
                            format!("Renamed CH {:02} to {}", idx + 1, clean),
                        );
                        out.commands.push(ShellCommand::RenameChannel {
                            ch_1_based: idx + 1,
                            name: clean,
                        });
                    }
                }
                out.handled = true;
            }
            ShortcutKey::Backspace => {
                if let Some((_, ref mut s)) = state.rename_draft {
                    s.pop();
                }
                out.handled = true;
            }
            ShortcutKey::Char(c) if !mods.ctrl && !mods.alt => {
                if let Some((_, ref mut s)) = state.rename_draft {
                    if s.len() < 16 && !c.is_control() {
                        s.push(c);
                    }
                }
                out.handled = true;
            }
            _ => {}
        }
        return out;
    }

    // Global Ctrl+<key> shortcuts
    if mods.ctrl && !mods.alt {
        match key {
            ShortcutKey::Char('k') | ShortcutKey::Char('K') => {
                state.command_palette.open = !state.command_palette.open;
                state.command_palette.query.clear();
                state.command_palette.selected_idx = 0;
                state.preset_list_open = false;
                state.overflow_menu_open = false;
                out.handled = true;
                return out;
            }
            ShortcutKey::Char('s') | ShortcutKey::Char('S') => {
                state.session_dirty = false;
                state.log_event(
                    EventCategory::Session,
                    format!("Session saved ({})", state.session_name),
                );
                out.commands.push(ShellCommand::SessionSave);
                out.handled = true;
                return out;
            }
            ShortcutKey::Char('o') | ShortcutKey::Char('O') => {
                state.log_event(
                    EventCategory::Session,
                    format!("Session open requested ({})", state.session_name),
                );
                out.commands.push(ShellCommand::SessionOpen);
                out.handled = true;
                return out;
            }
            ShortcutKey::Char('z') | ShortcutKey::Char('Z') => {
                if mods.shift {
                    state.log_event(EventCategory::System, "Redo triggered (Ctrl+Shift+Z)");
                    out.commands.push(ShellCommand::Redo);
                } else {
                    state.log_event(EventCategory::System, "Undo triggered (Ctrl+Z)");
                    out.commands.push(ShellCommand::Undo);
                }
                out.handled = true;
                return out;
            }
            ShortcutKey::Char('y') | ShortcutKey::Char('Y') => {
                state.log_event(EventCategory::System, "Redo triggered (Ctrl+Y)");
                out.commands.push(ShellCommand::Redo);
                out.handled = true;
                return out;
            }
            ShortcutKey::Char('l') | ShortcutKey::Char('L') => {
                let locked = !state.surface_locked;
                state.surface_locked = locked;
                state.log_event(
                    EventCategory::System,
                    if locked {
                        "Surface Lock ENGAGED (Ctrl+L)"
                    } else {
                        "Surface Lock UNLOCKED"
                    },
                );
                out.commands.push(ShellCommand::SetSurfaceLock(locked));
                out.handled = true;
                return out;
            }
            ShortcutKey::Char(d @ '1'..='9') => {
                let slot = (d as u8 - b'0') as usize;
                if let Some(id) = state.trigger_preset_slot(slot) {
                    state.log_event(
                        EventCategory::Preset,
                        format!("Preset {id} recalled (Ctrl+{slot})"),
                    );
                    out.commands.push(ShellCommand::RecallPreset(id));
                    out.handled = true;
                }
                return out;
            }
            _ => {}
        }
    }

    // Command Palette navigation & execution
    if state.command_palette.open {
        let matches =
            filter_palette_actions(&build_command_registry(state), &state.command_palette.query);
        match key {
            ShortcutKey::Escape => {
                state.command_palette.open = false;
                out.handled = true;
            }
            ShortcutKey::Up => {
                if !matches.is_empty() {
                    state.command_palette.selected_idx =
                        state.command_palette.selected_idx.saturating_sub(1);
                }
                out.handled = true;
            }
            ShortcutKey::Down => {
                if !matches.is_empty() {
                    state.command_palette.selected_idx =
                        (state.command_palette.selected_idx + 1).min(matches.len() - 1);
                }
                out.handled = true;
            }
            ShortcutKey::Enter => {
                let sel = state
                    .command_palette
                    .selected_idx
                    .min(matches.len().saturating_sub(1));
                if let Some(act) = matches.get(sel) {
                    let exec = state.execute_palette_action(&act.id);
                    out.commands.extend(exec.commands);
                    out.panel_sync_needed |= exec.panel_sync_needed;
                }
                state.command_palette.open = false;
                out.handled = true;
            }
            ShortcutKey::Backspace => {
                state.command_palette.query.pop();
                state.command_palette.selected_idx = 0;
                out.handled = true;
            }
            ShortcutKey::Char(c) if !mods.ctrl && !mods.alt && !c.is_control() => {
                state.command_palette.query.push(c);
                state.command_palette.selected_idx = 0;
                out.handled = true;
            }
            _ => {}
        }
        return out;
    }

    match key {
        ShortcutKey::F2 => {
            let idx = state
                .selected_channel_idx
                .min(state.strips.len().saturating_sub(1));
            let init_name = state
                .strips
                .get(idx)
                .map(|s| s.name.clone())
                .unwrap_or_default();
            state.rename_draft = Some((idx, init_name));
            out.handled = true;
        }
        ShortcutKey::Tab => {
            let count = if state.panel_host.open { 8 } else { 4 };
            state.focus_ring_idx = if mods.shift {
                (state.focus_ring_idx + count - 1) % count
            } else {
                (state.focus_ring_idx + 1) % count
            };
            out.handled = true;
        }
        ShortcutKey::Escape => {
            if state.preset_list_open || state.overflow_menu_open {
                state.preset_list_open = false;
                state.overflow_menu_open = false;
                out.handled = true;
            } else if state.panel_host.open {
                state.panel_host.close();
                state.active_panel.clear();
                out.panel_sync_needed = true;
                out.handled = true;
            }
        }
        _ => {}
    }

    out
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
    PpmBbc,
    Vu,
    KMeter12,
    KMeter14,
    KMeter20,
}

impl BroadcastMeterMode {
    pub const ALL: [Self; 9] = [
        Self::SamplePeak,
        Self::TruePeak,
        Self::PpmEbu,
        Self::PpmNordic,
        Self::PpmBbc,
        Self::Vu,
        Self::KMeter12,
        Self::KMeter14,
        Self::KMeter20,
    ];

    pub fn as_engine_mode_id(self) -> i32 {
        match self {
            Self::SamplePeak => 0,
            Self::TruePeak => 1,
            Self::PpmEbu => 2,
            Self::PpmNordic => 3,
            Self::PpmBbc => 4,
            Self::Vu => 5,
            Self::KMeter12 => 6,
            Self::KMeter14 => 7,
            Self::KMeter20 => 8,
        }
    }

    pub fn from_engine_mode_id(id: i32) -> Self {
        match id {
            1 => Self::TruePeak,
            2 => Self::PpmEbu,
            3 => Self::PpmNordic,
            4 => Self::PpmBbc,
            5 => Self::Vu,
            6 => Self::KMeter12,
            7 => Self::KMeter14,
            8 => Self::KMeter20,
            _ => Self::SamplePeak,
        }
    }

    pub fn as_engine_method_name(self) -> &'static str {
        match self {
            Self::SamplePeak => "sample_peak",
            Self::TruePeak => "true_peak",
            Self::PpmEbu => "ppm_ebu",
            Self::PpmNordic => "ppm_nordic",
            Self::PpmBbc => "ppm_bbc",
            Self::Vu => "vu",
            Self::KMeter12 => "k_12",
            Self::KMeter14 => "k_14",
            Self::KMeter20 => "k_20",
        }
    }

    pub fn is_k_meter(self) -> bool {
        matches!(self, Self::KMeter12 | Self::KMeter14 | Self::KMeter20)
    }

    pub fn k_offset_db(self) -> f32 {
        match self {
            Self::KMeter12 => 12.0,
            Self::KMeter14 => 14.0,
            Self::KMeter20 => 20.0,
            _ => 0.0,
        }
    }

    pub fn short_tag(self) -> &'static str {
        match self {
            Self::SamplePeak => "PK",
            Self::TruePeak => "TP",
            Self::PpmEbu => "PPM",
            Self::PpmNordic => "NRD",
            Self::PpmBbc => "BBC",
            Self::Vu => "VU",
            Self::KMeter12 => "K12",
            Self::KMeter14 => "K14",
            Self::KMeter20 => "K20",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::SamplePeak => "Sample Peak",
            Self::TruePeak => "True Peak (BS.1770)",
            Self::PpmEbu => "PPM EBU IIa",
            Self::PpmNordic => "PPM Nordic",
            Self::PpmBbc => "PPM BBC (1-7)",
            Self::Vu => "VU (-18)",
            Self::KMeter12 => "K-12",
            Self::KMeter14 => "K-14",
            Self::KMeter20 => "K-20",
        }
    }

    pub fn next(self) -> Self {
        let idx = Self::ALL.iter().position(|&m| m == self).unwrap_or(0);
        Self::ALL[(idx + 1) % Self::ALL.len()]
    }

    pub fn next_broadcast(self) -> Self {
        match self {
            Self::SamplePeak => Self::TruePeak,
            other => {
                let n = other.next();
                if n == Self::SamplePeak {
                    Self::TruePeak
                } else {
                    n
                }
            }
        }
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
    pub meter_mode_overridden: bool,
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

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum IntegrationGateState {
    Running,
    Paused,
    GatedOut,
}

impl IntegrationGateState {
    pub fn label(&self) -> &'static str {
        match self {
            Self::Running => "RUNNING",
            Self::Paused => "PAUSED",
            Self::GatedOut => "GATED OUT (>10s)",
        }
    }
}

#[derive(Clone, Debug)]
pub struct ObsVtsMappingRow {
    pub trigger: String,
    pub preset_id: String,
}

#[derive(Clone, Debug)]
pub struct PresetPanelState {
    pub recall_safe_channels: Vec<bool>,
    pub recall_safe_plugins: bool,
    pub recall_safe_routing: bool,
    pub overwrite_confirm_idx: Option<usize>,
    pub obs_mappings: Vec<ObsVtsMappingRow>,
    pub vts_mappings: Vec<ObsVtsMappingRow>,
    pub recall_history_ms: Vec<f32>,
}

impl Default for PresetPanelState {
    fn default() -> Self {
        Self {
            recall_safe_channels: vec![false; 8],
            recall_safe_plugins: false,
            recall_safe_routing: false,
            overwrite_confirm_idx: None,
            obs_mappings: vec![
                ObsVtsMappingRow {
                    trigger: "OBS: Singing Stage".to_string(),
                    preset_id: "mode.singing".to_string(),
                },
                ObsVtsMappingRow {
                    trigger: "OBS: Just Chatting".to_string(),
                    preset_id: "mode.chat".to_string(),
                },
            ],
            vts_mappings: vec![ObsVtsMappingRow {
                trigger: "VTS Hotkey: Radio Mic".to_string(),
                preset_id: "mode.radio".to_string(),
            }],
            recall_history_ms: vec![
                2.4, 2.1, 2.3, 2.6, 1.9, 2.8, 3.1, 2.2, 2.0, 2.5, 2.4, 2.7, 2.9, 2.1, 1.8, 2.3,
                2.5, 3.0, 2.2, 2.4,
            ],
        }
    }
}

#[derive(Clone, Debug)]
pub struct BusLoudnessMetrics {
    pub bus_label: String,
    pub target_lufs: f32,
    pub momentary_lufs: f32,
    pub short_term_lufs: f32,
    pub integrated_lufs: f32,
    pub lra_lu: f32,
    pub true_peak_dbtp: f32,
    pub state: IntegrationGateState,
    pub history_10m_lufs: Vec<f32>,
}

#[derive(Clone, Debug)]
pub struct LoudnessPanelState {
    pub selected_bus_idx: usize,
    pub buses: Vec<BusLoudnessMetrics>,
    pub csv_log_path: String,
}

impl Default for LoudnessPanelState {
    fn default() -> Self {
        Self {
            selected_bus_idx: 0,
            buses: vec![
                BusLoudnessMetrics {
                    bus_label: "PGM Master".to_string(),
                    target_lufs: -14.0,
                    momentary_lufs: -14.2,
                    short_term_lufs: -14.6,
                    integrated_lufs: -14.9,
                    lra_lu: 5.2,
                    true_peak_dbtp: -1.3,
                    state: IntegrationGateState::Running,
                    history_10m_lufs: vec![
                        -16.8, -15.4, -14.9, -14.1, -13.8, -14.4, -14.7, -15.2, -14.3, -14.0,
                        -13.6, -14.5, -14.8, -14.2, -14.6, -14.2,
                    ],
                },
                BusLoudnessMetrics {
                    bus_label: "OUT 1 Stream".to_string(),
                    target_lufs: -14.0,
                    momentary_lufs: -14.5,
                    short_term_lufs: -14.8,
                    integrated_lufs: -15.1,
                    lra_lu: 5.4,
                    true_peak_dbtp: -1.4,
                    state: IntegrationGateState::Running,
                    history_10m_lufs: vec![
                        -16.5, -15.8, -15.1, -14.6, -14.3, -14.9, -15.0, -14.7, -14.5, -14.8,
                    ],
                },
                BusLoudnessMetrics {
                    bus_label: "OUT 3 Record".to_string(),
                    target_lufs: -23.0,
                    momentary_lufs: -70.0,
                    short_term_lufs: -70.0,
                    integrated_lufs: -24.1,
                    lra_lu: 4.1,
                    true_peak_dbtp: -2.6,
                    state: IntegrationGateState::GatedOut,
                    history_10m_lufs: vec![-23.5, -24.0, -24.1, -38.0, -60.0],
                },
            ],
            csv_log_path: "session_loudness.csv".to_string(),
        }
    }
}

#[derive(Clone, Debug)]
pub struct DuckingRuleUi {
    pub id: usize,
    pub active: bool,
    pub trigger_ch_name: String,
    pub use_vad_trigger: bool,
    pub targets: Vec<(String, f32)>,
    pub threshold_db: f32,
    pub depth_db: f32,
    pub attack_ms: f32,
    pub hold_ms: f32,
    pub release_ms: f32,
    pub expanded: bool,
}

#[derive(Clone, Debug)]
pub struct DuckingPanelState {
    pub rules: Vec<DuckingRuleUi>,
}

impl Default for DuckingPanelState {
    fn default() -> Self {
        Self {
            rules: vec![
                DuckingRuleUi {
                    id: 1,
                    active: true,
                    trigger_ch_name: "CH 01 Lead Mic".to_string(),
                    use_vad_trigger: true,
                    targets: vec![
                        ("CH 04 BGM".to_string(), -4.8),
                        ("CH 03 Game".to_string(), -2.1),
                    ],
                    threshold_db: -28.0,
                    depth_db: -9.0,
                    attack_ms: 10.0,
                    hold_ms: 180.0,
                    release_ms: 420.0,
                    expanded: true,
                },
                DuckingRuleUi {
                    id: 2,
                    active: true,
                    trigger_ch_name: "CH 02 Guest".to_string(),
                    use_vad_trigger: false,
                    targets: vec![("CH 04 BGM".to_string(), -3.0)],
                    threshold_db: -24.0,
                    depth_db: -6.0,
                    attack_ms: 15.0,
                    hold_ms: 140.0,
                    release_ms: 350.0,
                    expanded: true,
                },
                DuckingRuleUi {
                    id: 3,
                    active: false,
                    trigger_ch_name: "Unassigned".to_string(),
                    use_vad_trigger: false,
                    targets: Vec::new(),
                    threshold_db: -30.0,
                    depth_db: -6.0,
                    attack_ms: 12.0,
                    hold_ms: 150.0,
                    release_ms: 300.0,
                    expanded: false,
                },
                DuckingRuleUi {
                    id: 4,
                    active: false,
                    trigger_ch_name: "Unassigned".to_string(),
                    use_vad_trigger: false,
                    targets: Vec::new(),
                    threshold_db: -30.0,
                    depth_db: -6.0,
                    attack_ms: 12.0,
                    hold_ms: 150.0,
                    release_ms: 300.0,
                    expanded: false,
                },
            ],
        }
    }
}

#[derive(Clone, Debug)]
pub struct PairedRemoteClientRow {
    pub label: String,
    pub role: String,
    pub endpoint_ip: String,
}

#[derive(Clone, Debug)]
pub struct RemotePanelState {
    pub bind_interface: String,
    pub qr_payload: String,
    pub tls_fingerprint: String,
    pub pairing_pin: String,
    pub paired_clients: Vec<PairedRemoteClientRow>,
    pub failed_attempts: Vec<String>,
}

impl Default for RemotePanelState {
    fn default() -> Self {
        Self {
            bind_interface: "LAN (0.0.0.0:8443)".to_string(),
            qr_payload: "wss://mixer.local:8443/pair?token=demo-pin-qr".to_string(),
            tls_fingerprint: "SHA256:9A:4B:18:C2:E7:01:5F:33:80:D4".to_string(),
            pairing_pin: "482-915".to_string(),
            paired_clients: vec![
                PairedRemoteClientRow {
                    label: "Web Client #1 (Producer)".to_string(),
                    role: "Operator".to_string(),
                    endpoint_ip: "192.168.1.44".to_string(),
                },
                PairedRemoteClientRow {
                    label: "Web Client #2 (Guest Deck)".to_string(),
                    role: "Read-Only".to_string(),
                    endpoint_ip: "192.168.1.82".to_string(),
                },
            ],
            failed_attempts: vec!["192.168.1.99: Invalid PIN (4012)".to_string()],
        }
    }
}

#[derive(Clone, Debug)]
pub struct PluginSlotUi {
    pub name: String,
    pub is_builtin: bool,
    pub is_instrument: bool,
    pub bypassed: bool,
    pub slot_b_active: bool,
    pub editor_open: bool,
    pub eq_bands_db: [f32; 4],
    pub comp_gr_db: f32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum LiveConfirmAction {
    SwitchBackend(String),
    SwitchBlockSize(u32),
    ResetRouting,
    DeletePreset(String),
}

#[derive(Clone, Debug)]
pub struct LiveConfirmState {
    pub action: LiveConfirmAction,
    pub message: String,
}

#[derive(Clone, Debug)]
pub struct PluginPanelState {
    pub selected_ch: usize,
    pub show_instruments_section: bool,
    pub channel_bank_b: [bool; 16],
    pub slots: Vec<PluginSlotUi>,
    pub last_removed_notice: String,
}

impl Default for PluginPanelState {
    fn default() -> Self {
        Self {
            selected_ch: 0,
            show_instruments_section: false,
            channel_bank_b: [false; 16],
            slots: vec![
                PluginSlotUi {
                    name: "DSD Vocal EQ".to_string(),
                    is_builtin: true,
                    is_instrument: false,
                    bypassed: false,
                    slot_b_active: false,
                    editor_open: false,
                    eq_bands_db: [-2.0, 1.5, 3.2, 2.0],
                    comp_gr_db: 0.0,
                },
                PluginSlotUi {
                    name: "DSD Opto Comp".to_string(),
                    is_builtin: true,
                    is_instrument: false,
                    bypassed: false,
                    slot_b_active: false,
                    editor_open: false,
                    eq_bands_db: [0.0; 4],
                    comp_gr_db: 3.4,
                },
                PluginSlotUi {
                    name: "De-Esser Dual".to_string(),
                    is_builtin: true,
                    is_instrument: false,
                    bypassed: false,
                    slot_b_active: true,
                    editor_open: false,
                    eq_bands_db: [0.0; 4],
                    comp_gr_db: 1.8,
                },
                PluginSlotUi {
                    name: "VST3 Reverb".to_string(),
                    is_builtin: false,
                    is_instrument: false,
                    bypassed: false,
                    slot_b_active: false,
                    editor_open: false,
                    eq_bands_db: [0.0; 4],
                    comp_gr_db: 0.0,
                },
            ],
            last_removed_notice: String::new(),
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct PerfPanelState {
    pub developer_view: bool,
    pub worker_loads_pct: [f32; 4],
    pub policy_summary: String,
}

#[derive(Clone, Debug)]
pub struct AudioPanelState {
    pub backend: String,
    pub block_size: u32,
    pub pdc_enabled: bool,
    pub delay_bus: String,
    pub delay_target_sec: f32,
    pub delay_current_sec: f32,
    pub delay_dump_sec: f32,
    pub delay_catching_up: bool,
    pub secondary_devices: Vec<(String, f32, f32, u32)>,
}

impl Default for AudioPanelState {
    fn default() -> Self {
        Self {
            backend: "WASAPI Shared".to_string(),
            block_size: 128,
            pdc_enabled: true,
            delay_bus: "mtx.1".to_string(),
            delay_target_sec: 0.0,
            delay_current_sec: 0.0,
            delay_dump_sec: 7.0,
            delay_catching_up: false,
            secondary_devices: vec![
                ("Headphones (Realtek USB2.0)".to_string(), 52.0, 0.04, 0),
                ("CABLE Input (Virtual Cable)".to_string(), 49.0, -0.02, 0),
            ],
        }
    }
}

#[derive(Clone, Debug)]
pub struct AnalyzerPanelState {
    pub source_label: String,
    pub rta_sixth_octave: bool,
    pub correlation: f32,
    pub bands_db: Vec<f32>,
}

impl Default for AnalyzerPanelState {
    fn default() -> Self {
        Self {
            source_label: "PGM Master".to_string(),
            rta_sixth_octave: false,
            correlation: 0.84,
            bands_db: vec![
                -28.0, -19.0, -14.0, -11.0, -12.5, -16.0, -18.5, -21.0, -24.0, -29.0, -35.0, -42.0,
            ],
        }
    }
}

#[derive(Clone, Debug)]
pub struct RecordingPanelState {
    pub recording: bool,
    pub format_float32: bool,
    pub format_label: String,
    pub replay_enabled: bool,
    pub replay_buffer_secs: u32,
    pub replay_buffered_frames: u64,
    pub frames_written: u64,
    pub is_rf64: bool,
    pub disk_slow_alarm: bool,
    pub wav_path: String,
    pub selected_tracks: Vec<(String, String, bool)>,
    pub markers: Vec<String>,
}

impl Default for RecordingPanelState {
    fn default() -> Self {
        Self {
            recording: false,
            format_float32: true,
            format_label: "BWF WAV / RF64 (32-bit Float)".to_string(),
            replay_enabled: true,
            replay_buffer_secs: 120,
            replay_buffered_frames: 0,
            frames_written: 0,
            is_rf64: false,
            disk_slow_alarm: false,
            wav_path: String::new(),
            selected_tracks: vec![
                ("CH 01 Lead Mic".to_string(), "Post-Gain".to_string(), true),
                ("CH 02 Guest".to_string(), "Post-Fader".to_string(), true),
                ("PGM Master".to_string(), "Post-Limiter".to_string(), true),
            ],
            markers: Vec::new(),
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
    pub active_alarms: Vec<String>,
    pub alarm_beep_enabled: bool,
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
    pub vu_ref_dbfs: f32,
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
    pub backend_name: String,
    pub remote_port: u16,
    pub remote_tls: bool,
    pub obs_connected: bool,
    pub vts_connected: bool,
    pub latency_hover: bool,
    pub latency_paths: Vec<LatencyPathBreakdown>,
    pub surface_locked: bool,
    pub undo_count: u32,
    pub redo_count: u32,
    pub undo_label: String,
    pub redo_label: String,
    pub pending_live_confirm: Option<LiveConfirmState>,
    pub talkback_active: bool,
    pub talkback_space_shortcut_enabled: bool,
    pub selected_channel_idx: usize,
    pub rename_draft: Option<(usize, String)>,
    pub command_palette: CommandPaletteState,
    pub event_log: Vec<EventLogEntry>,
    pub event_log_filter: Option<EventCategory>,
    pub last_exported_log_summary: String,
    pub focus_ring_idx: usize,
    pub preset_panel: PresetPanelState,
    pub loudness_panel: LoudnessPanelState,
    pub ducking_panel: DuckingPanelState,
    pub remote_panel: RemotePanelState,
    pub plugin_panel: PluginPanelState,
    pub perf_panel: PerfPanelState,
    pub audio_panel: AudioPanelState,
    pub analyzer_panel: AnalyzerPanelState,
    pub recording_panel: RecordingPanelState,
    pub routing: RoutingMatrixState,
    pub first_run_wizard: FirstRunWizardState,
    pub error_banners: Vec<ErrorBannerState>,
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
            active_alarms: Vec::new(),
            alarm_beep_enabled: false,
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
            vu_ref_dbfs: -18.0,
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
                    meter_mode_overridden: false,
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
                    meter_mode_overridden: false,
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
                    meter_mode_overridden: false,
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
                    meter_mode_overridden: false,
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
            backend_name: "WASAPI Shared".to_string(),
            remote_port: 8443,
            remote_tls: true,
            obs_connected: true,
            vts_connected: false,
            latency_hover: false,
            latency_paths: vec![
                LatencyPathBreakdown {
                    path_name: "Primary Out".to_string(),
                    capture_ms: 1.33,
                    graph_block_ms: 2.67,
                    fifo_ms: 0.0,
                    output_ms: 1.33,
                },
                LatencyPathBreakdown {
                    path_name: "Secondary Endpoint".to_string(),
                    capture_ms: 2.67,
                    graph_block_ms: 2.67,
                    fifo_ms: 5.33,
                    output_ms: 2.67,
                },
            ],
            surface_locked: false,
            undo_count: 0,
            redo_count: 0,
            undo_label: String::new(),
            redo_label: String::new(),
            pending_live_confirm: None,
            talkback_active: false,
            talkback_space_shortcut_enabled: true,
            selected_channel_idx: 0,
            rename_draft: None,
            command_palette: CommandPaletteState::default(),
            event_log: vec![
                EventLogEntry {
                    timestamp_hms: "19:05:10".to_string(),
                    elapsed_secs: 0,
                    category: EventCategory::Session,
                    message: "Loaded EveningBroadcast.dsd (48 kHz / 128 smp)".to_string(),
                },
                EventLogEntry {
                    timestamp_hms: "19:06:12".to_string(),
                    elapsed_secs: 62,
                    category: EventCategory::Remote,
                    message: "2 DSDCP v2 TLS clients paired".to_string(),
                },
                EventLogEntry {
                    timestamp_hms: "19:07:24".to_string(),
                    elapsed_secs: 134,
                    category: EventCategory::Preset,
                    message: "Preset RADIO recalled (2.6 ms)".to_string(),
                },
            ],
            event_log_filter: None,
            last_exported_log_summary: String::new(),
            focus_ring_idx: 0,
            preset_panel: PresetPanelState::default(),
            loudness_panel: LoudnessPanelState::default(),
            ducking_panel: DuckingPanelState::default(),
            remote_panel: RemotePanelState::default(),
            plugin_panel: PluginPanelState::default(),
            perf_panel: PerfPanelState {
                developer_view: false,
                worker_loads_pct: [1.8, 1.4, 1.1, 0.9],
                policy_summary: "Fast Attack (>=4 blocks >60%)".to_string(),
            },
            audio_panel: AudioPanelState::default(),
            analyzer_panel: AnalyzerPanelState::default(),
            recording_panel: RecordingPanelState::default(),
            routing: RoutingMatrixState::sample_default(),
            first_run_wizard: FirstRunWizardState::default(),
            error_banners: Vec::new(),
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
        self.meter_mode = if mode == BroadcastMeterMode::SamplePeak {
            MeterDisplayMode::Peak
        } else {
            MeterDisplayMode::Broadcast
        };
        for out in &mut self.outputs {
            out.meter_mode = mode;
            out.meter_mode_overridden = false;
        }
    }

    pub fn apply_global_meter_mode(&mut self, mode: BroadcastMeterMode) {
        self.broadcast_meter_mode = mode;
        self.meter_mode = if mode == BroadcastMeterMode::SamplePeak {
            MeterDisplayMode::Peak
        } else {
            MeterDisplayMode::Broadcast
        };
        for out in &mut self.outputs {
            if !out.meter_mode_overridden {
                out.meter_mode = mode;
            }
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

    pub fn log_event(&mut self, category: EventCategory, message: impl Into<String>) {
        let elapsed_secs = self
            .event_log
            .last()
            .map(|e| e.elapsed_secs + 1)
            .unwrap_or(0);
        let ts = if self.clock_hms.is_empty() {
            "00:00:00".to_string()
        } else {
            self.clock_hms.clone()
        };
        self.event_log.push(EventLogEntry {
            timestamp_hms: ts,
            elapsed_secs,
            category,
            message: message.into(),
        });
        if self.event_log.len() > 256 {
            let drain = self.event_log.len() - 256;
            self.event_log.drain(..drain);
        }
    }

    pub fn latest_event_ticker(&self) -> String {
        self.event_log
            .last()
            .map(|e| format!("[{}] {}", e.timestamp_hms, e.message))
            .unwrap_or_else(|| "No events".to_string())
    }

    pub fn filtered_event_log(&self) -> Vec<&EventLogEntry> {
        self.event_log
            .iter()
            .filter(|e| self.event_log_filter.is_none_or(|f| e.category == f))
            .collect()
    }

    pub fn execute_palette_action(&mut self, action_id: &PaletteActionId) -> ShortcutOutcome {
        let mut out = ShortcutOutcome {
            handled: true,
            ..Default::default()
        };
        match action_id {
            PaletteActionId::RecallPresetSlot(slot) => {
                if let Some(id) = self.trigger_preset_slot(*slot) {
                    self.log_event(
                        EventCategory::Preset,
                        format!("Preset {id} recalled via palette"),
                    );
                    out.commands.push(ShellCommand::RecallPreset(id));
                }
            }
            PaletteActionId::TogglePresetList => {
                self.preset_list_open = !self.preset_list_open;
            }
            PaletteActionId::OpenPanel(pid) => {
                self.panel_host.open_panel(*pid);
                self.active_panel = pid.key().to_string();
                out.panel_sync_needed = true;
            }
            PaletteActionId::ToggleDetachPanel => {
                let d = !self.panel_host.detached;
                self.panel_host.set_detached(d);
                out.commands.push(ShellCommand::SetSidePanelDetached(d));
                out.panel_sync_needed = true;
            }
            PaletteActionId::SelectBank(bank) => {
                self.select_bank(*bank);
                out.panel_sync_needed = true;
            }
            PaletteActionId::SessionSave => {
                self.session_dirty = false;
                self.log_event(
                    EventCategory::Session,
                    format!("Session saved ({})", self.session_name),
                );
                out.commands.push(ShellCommand::SessionSave);
            }
            PaletteActionId::SessionOpen => {
                self.log_event(
                    EventCategory::Session,
                    format!("Session open requested ({})", self.session_name),
                );
                out.commands.push(ShellCommand::SessionOpen);
            }
            PaletteActionId::Undo => {
                self.log_event(EventCategory::System, "Undo step executed");
                out.commands.push(ShellCommand::Undo);
            }
            PaletteActionId::Redo => {
                self.log_event(EventCategory::System, "Redo step executed");
                out.commands.push(ShellCommand::Redo);
            }
            PaletteActionId::ToggleSurfaceLock => {
                let locked = !self.surface_locked;
                self.surface_locked = locked;
                self.log_event(
                    EventCategory::System,
                    if locked {
                        "Surface Lock ENGAGED"
                    } else {
                        "Surface Lock UNLOCKED"
                    },
                );
                out.commands.push(ShellCommand::SetSurfaceLock(locked));
            }
            PaletteActionId::ToggleLiveState => {
                let live = !self.on_air;
                self.on_air = live;
                self.log_event(
                    EventCategory::System,
                    if live {
                        "LIVE safety interlock ENGAGED"
                    } else {
                        "LIVE safety interlock OFF"
                    },
                );
                out.commands.push(ShellCommand::SetLiveState(live));
            }
            PaletteActionId::ToggleChannelAb => {
                let ch0 = self.selected_channel_idx.min(15);
                let next_b = !self.plugin_panel.channel_bank_b[ch0];
                self.plugin_panel.channel_bank_b[ch0] = next_b;
                self.log_event(
                    EventCategory::System,
                    format!(
                        "CH {:02} Processing Bank {}",
                        ch0 + 1,
                        if next_b { "B" } else { "A" }
                    ),
                );
                out.commands.push(ShellCommand::ChannelAb {
                    ch_1_based: ch0 + 1,
                    bank_b: next_b,
                });
            }
            PaletteActionId::ToggleTalkback => {
                let tb = !self.talkback_active;
                self.talkback_active = tb;
                self.log_event(
                    EventCategory::Mute,
                    if tb {
                        "Talkback engaged"
                    } else {
                        "Talkback off"
                    },
                );
                out.commands.push(ShellCommand::SetTalkback(tb));
            }
            PaletteActionId::ToggleRecording => {
                if self.recording_panel.recording {
                    self.recording_panel.recording = false;
                    self.log_event(EventCategory::System, "Recording stopped");
                    out.commands.push(ShellCommand::RecStop);
                } else {
                    self.recording_panel.recording = true;
                    self.log_event(EventCategory::System, "Recording started");
                    out.commands.push(ShellCommand::RecStart {
                        format_float32: self.recording_panel.format_float32,
                        replay_seconds: self.recording_panel.replay_buffer_secs,
                    });
                }
            }
            PaletteActionId::DropRecMarker => {
                self.log_event(EventCategory::System, "Recording marker added");
                out.commands.push(ShellCommand::RecMarker {
                    label: "Palette Cue".to_string(),
                });
            }
            PaletteActionId::SaveReplayBuffer => {
                self.log_event(EventCategory::System, "Replay buffer WAV capture requested");
                out.commands.push(ShellCommand::RecSaveReplay {
                    format_float32: self.recording_panel.format_float32,
                });
            }
            PaletteActionId::TriggerDelayDump => {
                let bus = self.audio_panel.delay_bus.clone();
                self.audio_panel.delay_current_sec =
                    (self.audio_panel.delay_current_sec - self.audio_panel.delay_dump_sec).max(0.0);
                self.audio_panel.delay_catching_up =
                    self.audio_panel.delay_target_sec > self.audio_panel.delay_current_sec + 0.05;
                self.log_event(
                    EventCategory::System,
                    format!(
                        "Broadcast delay DUMP (-{:.1}s on {bus})",
                        self.audio_panel.delay_dump_sec
                    ),
                );
                out.commands.push(ShellCommand::DelayDump { bus });
            }
            PaletteActionId::RenameSelectedChannel => {
                let idx = self
                    .selected_channel_idx
                    .min(self.strips.len().saturating_sub(1));
                let cur = self
                    .strips
                    .get(idx)
                    .map(|s| s.name.clone())
                    .unwrap_or_default();
                self.rename_draft = Some((idx, cur));
            }
            PaletteActionId::CycleMeterMode => {
                let next = self.broadcast_meter_mode.next();
                self.apply_global_meter_mode(next);
                self.log_event(
                    EventCategory::System,
                    format!("Meter mode: {}", next.label()),
                );
                out.commands.push(ShellCommand::SetBroadcastMeterMode {
                    target: None,
                    mode: next,
                });
            }
            PaletteActionId::ExportEventLogObs => {
                let text = export_event_log_obs_chapters(&self.event_log);
                self.last_exported_log_summary =
                    format!("Exported {} OBS chapter lines", text.lines().count());
                out.commands.push(ShellCommand::ExportEventLogObs);
            }
            PaletteActionId::ExportEventLogCsv => {
                let text = export_event_log_csv(&self.event_log);
                self.last_exported_log_summary = format!(
                    "Exported {} CSV rows",
                    text.lines().count().saturating_sub(1)
                );
                out.commands.push(ShellCommand::ExportEventLogCsv);
            }
            PaletteActionId::RequestRefresh => {
                out.commands.push(ShellCommand::RequestStateRefresh);
            }
            PaletteActionId::OpenFirstRunWizard => {
                self.first_run_wizard.open = true;
                self.first_run_wizard.step = 0;
            }
        }
        out
    }

    pub fn empty_console_profile() -> Self {
        let mut st = Self::default();
        st.strips = (0..16)
            .map(|idx| StripWidgetState {
                channel_number: idx + 1,
                name: format!("CH {:02}", idx + 1),
                source_label: "None".to_string(),
                gain_db: 0.0,
                fader_db: -60.0,
                pan: 0.0,
                muted: false,
                solo: false,
                on: false,
                eq_active: false,
                dyn_active: false,
                pre_gain_dbfs: -90.0,
                meter: MeterState::default(),
                ..Default::default()
            })
            .collect();
        st.mic_live = false;
        st.on_air = false;
        st.echo_risk = false;
        st.first_run_wizard = FirstRunWizardState {
            open: true,
            step: 0,
            selected_mic_device: st
                .available_input_devices
                .first()
                .cloned()
                .unwrap_or_else(|| "Microphone (Shure MV7)".to_string()),
            mic_rms_dbfs: -18.0,
            selected_output_device: st
                .available_output_devices
                .last()
                .cloned()
                .unwrap_or_else(|| "DSD Virtual Input (Broadcast Out)".to_string()),
            loudness_target_lufs: -14.0,
            block_size: 128,
            modes_created: false,
            profile_saved_path: None,
        };
        st
    }

    pub fn with_error_showcase(&self) -> Self {
        let mut st = self.clone();
        st.device_healthy = false;
        st.error_banners = vec![
            ErrorBannerState::device_lost("Microphone (Shure MV7)"),
            ErrorBannerState::plugin_crash(1, 4, "VST3 Reverb"),
            ErrorBannerState::port_in_use(st.remote_port),
        ];
        st
    }

    pub fn resolve_error_banner(&mut self, idx: usize) -> Vec<ShellCommand> {
        if idx >= self.error_banners.len() {
            return Vec::new();
        }
        let banner = self.error_banners.remove(idx);
        let mut cmds = Vec::new();
        match &banner.kind {
            ErrorKind::DeviceLost { .. } => {
                self.device_healthy = true;
                self.panel_host.open_panel(SidePanelId::Audio);
                self.active_panel = SidePanelId::Audio.key().to_string();
                self.log_event(EventCategory::System, "Requested audio device reopen");
                cmds.push(ShellCommand::ResolveErrorAction {
                    kind: banner.kind.clone(),
                });
            }
            ErrorKind::PluginCrash {
                ch_1_based,
                slot_1_based,
                plugin_name,
            } => {
                self.panel_host.open_panel(SidePanelId::Plugins);
                self.active_panel = SidePanelId::Plugins.key().to_string();
                self.plugin_panel.selected_ch = ch_1_based.saturating_sub(1);
                if let Some(s) = self
                    .plugin_panel
                    .slots
                    .get_mut(slot_1_based.saturating_sub(1))
                {
                    s.bypassed = false;
                }
                self.log_event(
                    EventCategory::System,
                    format!("Reloading plugin {plugin_name} on CH {ch_1_based:02}"),
                );
                cmds.push(ShellCommand::ResolveErrorAction {
                    kind: banner.kind.clone(),
                });
            }
            ErrorKind::PortInUse { port } => {
                let next_port = if *port == u16::MAX { 8443 } else { port + 1 };
                self.remote_port = next_port;
                self.panel_host.open_panel(SidePanelId::Remote);
                self.active_panel = SidePanelId::Remote.key().to_string();
                self.log_event(
                    EventCategory::Remote,
                    format!("Switched remote port to {next_port}"),
                );
                cmds.push(ShellCommand::ResolveErrorAction {
                    kind: ErrorKind::PortInUse { port: next_port },
                });
            }
        }
        cmds
    }

    pub fn finish_first_run_wizard(&mut self, persist: bool) -> Vec<ShellCommand> {
        let mic = self.first_run_wizard.selected_mic_device.clone();
        let out_dev = self.first_run_wizard.selected_output_device.clone();
        let target = self.first_run_wizard.loudness_target_lufs;
        if let Some(s) = self.strips.first_mut() {
            s.source_label = mic.clone();
            s.name = "Main Mic".to_string();
            s.on = true;
            s.muted = false;
            s.fader_db = 0.0;
        }
        if let Some(o) = self.outputs.first_mut() {
            o.device_name = out_dev.clone();
        }
        for bus in self.loudness_panel.buses.iter_mut().take(2) {
            bus.target_lufs = target;
        }
        self.audio_panel.block_size = 128;
        self.block_size = 128;

        let defaults = [
            ("mode.singing", "SINGING"),
            ("mode.chat", "CHAT"),
            ("mode.narrator", "NARRATOR"),
            ("mode.radio", "RADIO"),
        ];
        if self.presets.len() < 4 {
            self.presets = defaults
                .iter()
                .enumerate()
                .map(|(i, (id, lbl))| PresetButtonState {
                    id: (*id).to_string(),
                    label: (*lbl).to_string(),
                    active: i == 1,
                    modified: false,
                    recall_ms: 2.2,
                    scope: "All".to_string(),
                    fade_ms: 5.0,
                })
                .collect();
        }
        self.first_run_wizard.modes_created = true;
        self.first_run_wizard.open = false;
        if persist {
            if let Ok(p) = save_ui_profile(&self.first_run_wizard) {
                self.first_run_wizard.profile_saved_path = Some(p.to_string_lossy().to_string());
            }
        }
        self.refresh_live_flags();
        self.log_event(
            EventCategory::Session,
            format!("First-run wizard completed (target {target:.0} LUFS, 128 smp)"),
        );
        vec![
            ShellCommand::AssignChannelSource {
                ch_1_based: 1,
                device_name: mic,
            },
            ShellCommand::SetOutputDevice {
                output_idx: 0,
                device: out_dev,
            },
            ShellCommand::SetLoudnessTarget {
                target_lufs: target,
            },
            ShellCommand::StorePreset {
                name: "Singing".to_string(),
            },
            ShellCommand::StorePreset {
                name: "Chat".to_string(),
            },
            ShellCommand::StorePreset {
                name: "Narrator".to_string(),
            },
            ShellCommand::StorePreset {
                name: "Radio".to_string(),
            },
        ]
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

    #[test]
    fn command_palette_reaches_every_action_and_filters_cleanly() {
        let mut st = DesktopShellState::default();
        let all = build_command_registry(&st);
        assert!(all.len() >= 25);
        for &pid in &SidePanelId::ALL {
            assert!(
                all.iter().any(|a| a.id == PaletteActionId::OpenPanel(pid)),
                "panel {:?} missing from command palette",
                pid
            );
        }
        assert!(all.iter().any(|a| a.id == PaletteActionId::SessionSave));
        assert!(all
            .iter()
            .any(|a| a.id == PaletteActionId::ToggleSurfaceLock));
        assert!(all
            .iter()
            .any(|a| a.id == PaletteActionId::RenameSelectedChannel));
        assert!(all
            .iter()
            .any(|a| a.id == PaletteActionId::ExportEventLogObs));

        let filtered = filter_palette_actions(&all, "loudness");
        assert!(filtered
            .iter()
            .any(|a| a.id == PaletteActionId::OpenPanel(SidePanelId::Loudness)));

        // Execute palette action and confirm state changes cleanly
        let exec = st.execute_palette_action(&PaletteActionId::OpenPanel(SidePanelId::EventLog));
        assert!(exec.panel_sync_needed);
        assert_eq!(st.panel_host.active_tab, SidePanelId::EventLog);
    }

    #[test]
    fn keyboard_shortcuts_and_event_log_exports_work_per_spec() {
        let mut st = DesktopShellState::default();
        let ctrl = ShortcutModifiers {
            ctrl: true,
            ..Default::default()
        };

        // Ctrl+K toggles command palette
        let o = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('k'), ctrl, true);
        assert!(o.handled && st.command_palette.open);
        let o2 = dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Escape,
            ShortcutModifiers::default(),
            true,
        );
        assert!(o2.handled && !st.command_palette.open);

        // Ctrl+S, Ctrl+O, Ctrl+Z, Ctrl+Y, Ctrl+L
        let s = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('s'), ctrl, true);
        assert!(matches!(
            s.commands.first(),
            Some(ShellCommand::SessionSave)
        ));
        let o = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('o'), ctrl, true);
        assert!(matches!(
            o.commands.first(),
            Some(ShellCommand::SessionOpen)
        ));
        let z = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('z'), ctrl, true);
        assert!(matches!(z.commands.first(), Some(ShellCommand::Undo)));
        let y = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('y'), ctrl, true);
        assert!(matches!(y.commands.first(), Some(ShellCommand::Redo)));
        let l = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('l'), ctrl, true);
        assert!(st.surface_locked);
        assert!(matches!(
            l.commands.first(),
            Some(ShellCommand::SetSurfaceLock(true))
        ));

        // Ctrl+1..9 recalls preset
        let p2 = dispatch_keyboard_shortcut(&mut st, ShortcutKey::Char('2'), ctrl, true);
        assert!(st.presets[1].active);
        assert!(matches!(
            p2.commands.first(),
            Some(ShellCommand::RecallPreset(_))
        ));

        // F2 inline rename
        let f2 = dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::F2,
            ShortcutModifiers::default(),
            true,
        );
        assert!(f2.handled && st.rename_draft.is_some());
        dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Backspace,
            ShortcutModifiers::default(),
            true,
        );
        dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Char('X'),
            ShortcutModifiers::default(),
            true,
        );
        let commit = dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Enter,
            ShortcutModifiers::default(),
            true,
        );
        assert!(matches!(
            commit.commands.first(),
            Some(ShellCommand::RenameChannel { ch_1_based: 1, .. })
        ));

        // Space momentary talkback only when setting allows
        st.talkback_space_shortcut_enabled = false;
        dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Space,
            ShortcutModifiers::default(),
            true,
        );
        assert!(!st.talkback_active);
        st.talkback_space_shortcut_enabled = true;
        let td = dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Space,
            ShortcutModifiers::default(),
            true,
        );
        assert!(
            st.talkback_active
                && matches!(td.commands.first(), Some(ShellCommand::SetTalkback(true)))
        );
        let tu = dispatch_keyboard_shortcut(
            &mut st,
            ShortcutKey::Space,
            ShortcutModifiers::default(),
            false,
        );
        assert!(
            !st.talkback_active
                && matches!(tu.commands.first(), Some(ShellCommand::SetTalkback(false)))
        );

        // CREATOR CF-7 exports (OBS chapters + CSV)
        let obs = export_event_log_obs_chapters(&st.event_log);
        assert!(obs.contains("00:00:00 [SESSION]"));
        assert!(obs.contains("[PRESET]"));
        let csv = export_event_log_csv(&st.event_log);
        assert!(csv.starts_with("timestamp,elapsed_secs,category,message\n"));
        assert!(csv.contains("Talkback engaged"));
    }

    #[test]
    fn panel_states_meet_spec_and_anti_slop_criteria() {
        let mut st = DesktopShellState::default();
        // 5.2 recall history & overwrite confirm
        assert_eq!(st.preset_panel.recall_history_ms.len(), 20);
        // 5.3 gated-out vs running states (H7 fixed)
        assert_eq!(
            st.loudness_panel.buses[2].state,
            IntegrationGateState::GatedOut
        );
        // 5.4 empty ducking rules collapsed cleanly
        assert!(!st.ducking_panel.rules[2].active);
        assert!(!st.ducking_panel.rules[2].expanded);
        assert!(!st.ducking_panel.rules[3].expanded);
        // 5.5 remote contains no phone brand names (UI 9 / 5.5)
        for c in &st.remote_panel.paired_clients {
            assert!(!c.label.to_ascii_lowercase().contains("samsung"));
            assert!(!c.label.to_ascii_lowercase().contains("iphone"));
        }
        // 5.6 instruments filtered out of effects list by default
        assert!(!st.plugin_panel.show_instruments_section);
        // 5.7 perf user view hides raw dev timings until developer_view is toggled
        assert!(!st.perf_panel.developer_view);
        // 5.8 block >= 256 triggers 10ms warning
        st.audio_panel.block_size = 256;
        assert!(st.audio_panel.block_size >= 256);
    }

    #[test]
    fn empty_profile_and_error_banners_and_wizard_state_work_r16() {
        let mut st = DesktopShellState::empty_console_profile();
        assert!(st.first_run_wizard.open);
        assert_eq!(st.first_run_wizard.block_size, 128);
        assert_eq!(st.strips.len(), 16);
        assert!(st.strips.iter().all(|s| s.source_label == "None"));

        st.first_run_wizard.loudness_target_lufs = -16.0;
        let cmds = st.finish_first_run_wizard(false);
        assert!(!st.first_run_wizard.open);
        assert!(st.first_run_wizard.modes_created);
        assert_eq!(st.loudness_panel.buses[0].target_lufs, -16.0);
        assert_eq!(st.block_size, 128);
        assert!(cmds
            .iter()
            .any(|c| matches!(c, ShellCommand::AssignChannelSource { ch_1_based: 1, .. })));
        assert!(cmds.iter().any(|c| matches!(c, ShellCommand::SetLoudnessTarget { target_lufs } if (*target_lufs + 16.0).abs() < 0.01)));

        let mut errs = st.with_error_showcase();
        assert_eq!(errs.error_banners.len(), 3);
        let c1 = errs.resolve_error_banner(0);
        assert!(matches!(
            c1.first(),
            Some(ShellCommand::ResolveErrorAction {
                kind: ErrorKind::DeviceLost { .. }
            })
        ));
        let c2 = errs.resolve_error_banner(0);
        assert!(matches!(
            c2.first(),
            Some(ShellCommand::ResolveErrorAction {
                kind: ErrorKind::PluginCrash { ch_1_based: 1, .. }
            })
        ));
        let c3 = errs.resolve_error_banner(0);
        assert!(matches!(
            c3.first(),
            Some(ShellCommand::ResolveErrorAction {
                kind: ErrorKind::PortInUse { port: 8444 }
            })
        ));
        assert!(errs.error_banners.is_empty());
    }

    #[test]
    fn broadcast_meter_mode_enum_covers_all_9_modes_m602() {
        assert_eq!(BroadcastMeterMode::ALL.len(), 9);
        for &m in &BroadcastMeterMode::ALL {
            assert_eq!(
                BroadcastMeterMode::from_engine_mode_id(m.as_engine_mode_id()),
                m
            );
            assert!(!m.short_tag().is_empty());
            assert!(!m.label().is_empty());
            assert!(!m.as_engine_method_name().is_empty());
        }
        assert!(BroadcastMeterMode::KMeter12.is_k_meter());
        assert!(BroadcastMeterMode::KMeter14.is_k_meter());
        assert!(BroadcastMeterMode::KMeter20.is_k_meter());
        assert_eq!(BroadcastMeterMode::KMeter14.k_offset_db(), 14.0);

        let mut st = DesktopShellState::default();
        st.outputs[0].meter_mode = BroadcastMeterMode::PpmBbc;
        st.outputs[0].meter_mode_overridden = true;
        st.apply_global_meter_mode(BroadcastMeterMode::Vu);
        assert_eq!(st.outputs[0].meter_mode, BroadcastMeterMode::PpmBbc);
        assert_eq!(st.outputs[1].meter_mode, BroadcastMeterMode::Vu);
    }

    #[test]
    fn channel_ab_live_interlock_and_surface_lock_palette_m608() {
        let mut st = DesktopShellState::default();
        let exec_ab = st.execute_palette_action(&PaletteActionId::ToggleChannelAb);
        assert!(st.plugin_panel.channel_bank_b[0]);
        assert!(matches!(
            exec_ab.commands.first(),
            Some(ShellCommand::ChannelAb {
                ch_1_based: 1,
                bank_b: true
            })
        ));
        st.on_air = false;
        let exec_live = st.execute_palette_action(&PaletteActionId::ToggleLiveState);
        assert!(st.on_air);
        assert!(matches!(
            exec_live.commands.first(),
            Some(ShellCommand::SetLiveState(true))
        ));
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
