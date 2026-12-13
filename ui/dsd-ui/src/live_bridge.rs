use dsd_link::{
    canonical_pipe_name, canonical_telemetry_shm_name, LocalHelloMessage, LocalLinkClient,
    TelemetryShmReader, DSD_TELEMETRY_CLIP_POST, DSD_TELEMETRY_CLIP_PRE,
};
use dsd_widgets::meter::{db_to_meter_norm, MeterState};
use dsd_widgets::shell_state::{
    DesktopShellState, OutputStripState, PresetButtonState, ShellCommand,
};
use serde_json::{json, Value};
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread;
use std::time::{Duration, Instant};

#[derive(Debug, Clone)]
pub enum BridgeUpdate {
    ConnectionChanged { connected: bool, status: String },
    FullSync(Value),
    PresetList(Value),
    SystemInfo(Value),
    Event(Value),
    PresetRecalled { id: String, recall_ms: f32 },
    CommandFailed(String),
}

pub struct LiveBridgeHandle {
    cmd_tx: Sender<ShellCommand>,
    update_rx: Receiver<BridgeUpdate>,
    shm_reader: Option<TelemetryShmReader>,
    explicit_shm_name: Option<String>,
}

fn linear_amp_to_db(lin: f32) -> f32 {
    if lin <= 0.000_01 {
        -100.0
    } else {
        (20.0 * lin.log10()).clamp(-100.0, 12.0)
    }
}

impl LiveBridgeHandle {
    pub fn start(
        explicit_pipe: Option<String>,
        explicit_shm: Option<String>,
        standalone: bool,
    ) -> Self {
        let (cmd_tx, cmd_rx) = mpsc::channel::<ShellCommand>();
        let (update_tx, update_rx) = mpsc::channel::<BridgeUpdate>();

        if !standalone {
            thread::spawn(move || {
                run_pipe_worker(explicit_pipe, cmd_rx, update_tx);
            });
        } else {
            let _ = update_tx.send(BridgeUpdate::ConnectionChanged {
                connected: false,
                status: "STANDALONE MODE".to_string(),
            });
        }

        let shm_reader = if standalone {
            None
        } else {
            open_telemetry_shm(explicit_shm.as_deref())
        };

        Self {
            cmd_tx,
            update_rx,
            shm_reader,
            explicit_shm_name: explicit_shm,
        }
    }

    pub fn send_command(&self, cmd: ShellCommand) {
        let _ = self.cmd_tx.send(cmd);
    }

    pub fn poll_updates(&mut self, state: &mut DesktopShellState) -> bool {
        let mut changed = false;

        while let Ok(upd) = self.update_rx.try_recv() {
            apply_bridge_update(state, upd);
            if state.pipe_connected && self.shm_reader.is_none() {
                self.shm_reader = open_telemetry_shm(self.explicit_shm_name.as_deref());
            }
            changed = true;
        }

        if let Some(ref shm) = self.shm_reader {
            if let Ok(snap) = shm.read_latest() {
                let hdr = snap.block.header;
                let n_ch = (hdr.activeChannels as usize).min(state.strips.len());
                for (i, strip) in state.strips.iter_mut().take(n_ch).enumerate() {
                    let in_slot = snap.block.channelInputs[i];
                    let post_slot = snap.block.channels[i];
                    let in_db_l = linear_amp_to_db(in_slot.peakL);
                    let in_db_r = linear_amp_to_db(in_slot.peakR);
                    let peak_db = in_db_l.max(in_db_r);
                    let peak_l = db_to_meter_norm(in_db_l);
                    let peak_r = db_to_meter_norm(in_db_r);
                    let rms_l = db_to_meter_norm(linear_amp_to_db(in_slot.rmsL));
                    let rms_r = db_to_meter_norm(linear_amp_to_db(in_slot.rmsR));
                    let hold_l = db_to_meter_norm(linear_amp_to_db(in_slot.peakHoldL)).max(peak_l);
                    let hold_r = db_to_meter_norm(linear_amp_to_db(in_slot.peakHoldR)).max(peak_r);
                    let clipped = ((in_slot.clipFlags | post_slot.clipFlags)
                        & (DSD_TELEMETRY_CLIP_PRE | DSD_TELEMETRY_CLIP_POST))
                        != 0;
                    if (strip.meter.peak_l - peak_l).abs() > 0.004
                        || (strip.meter.peak_r - peak_r).abs() > 0.004
                        || (strip.meter.rms_l - rms_l).abs() > 0.004
                        || (strip.pre_gain_dbfs - peak_db).abs() > 0.2
                        || strip.clipped != clipped
                    {
                        strip.meter = MeterState {
                            peak_l,
                            peak_r,
                            rms_l,
                            rms_r,
                            hold_l,
                            hold_r,
                            peak_db: peak_db.clamp(-60.0, 0.0),
                            clip: clipped,
                        };
                        strip.pre_gain_dbfs = peak_db;
                        strip.clipped = clipped;
                        changed = true;
                    }
                }
                for rule in &mut state.ducking_panel.rules {
                    if !rule.active {
                        continue;
                    }
                    for (tname, gr_db) in &mut rule.targets {
                        let ch_idx = (0..n_ch).find(|&i| {
                            let prefix = format!("CH {:02} ", i + 1);
                            tname.starts_with(&prefix)
                                || tname.eq_ignore_ascii_case(&state.strips[i].name)
                        });
                        if let Some(i) = ch_idx {
                            let live_gr = if snap.block.channels[i].gainReductionDb.is_finite() {
                                snap.block.channels[i].gainReductionDb.min(0.0)
                            } else {
                                0.0
                            };
                            if (*gr_db - live_gr).abs() > 0.05 {
                                *gr_db = live_gr;
                                changed = true;
                            }
                        }
                    }
                }

                // Outputs [0..n_out] meters + limiter GR
                let n_out = (hdr.activeOutputs as usize).min(state.outputs.len());
                for (i, out) in state.outputs.iter_mut().take(n_out).enumerate() {
                    let oslot = snap.block.outputs[i];
                    let pk_l = linear_amp_to_db(oslot.peakL);
                    let pk_r = linear_amp_to_db(oslot.peakR);
                    let peak_db = pk_l.max(pk_r);
                    let nl = db_to_meter_norm(pk_l);
                    let nr = db_to_meter_norm(pk_r);
                    let rl = db_to_meter_norm(linear_amp_to_db(oslot.rmsL));
                    let rr = db_to_meter_norm(linear_amp_to_db(oslot.rmsR));
                    let hl = db_to_meter_norm(linear_amp_to_db(oslot.peakHoldL)).max(nl);
                    let hr = db_to_meter_norm(linear_amp_to_db(oslot.peakHoldR)).max(nr);
                    let gr = oslot.gainReductionDb.abs();
                    if (out.meter.peak_l - nl).abs() > 0.004
                        || (out.meter.peak_r - nr).abs() > 0.004
                        || (out.meter.rms_l - rl).abs() > 0.004
                        || (out.limiter_gr_db - gr).abs() > 0.05
                    {
                        out.meter = MeterState {
                            peak_l: nl,
                            peak_r: nr,
                            rms_l: rl,
                            rms_r: rr,
                            hold_l: hl,
                            hold_r: hr,
                            peak_db: peak_db.clamp(-60.0, 0.0),
                            clip: (oslot.clipFlags
                                & (DSD_TELEMETRY_CLIP_PRE | DSD_TELEMETRY_CLIP_POST))
                                != 0,
                        };
                        out.peak_dbfs = peak_db;
                        out.limiter_gr_db = gr;
                        changed = true;
                    }
                }

                // Bus 12 is master bus per TelemetryShmLayout.h
                let master_slot = snap.block.buses[12];
                let m_peak_l = db_to_meter_norm(linear_amp_to_db(master_slot.peakL));
                let m_peak_r = db_to_meter_norm(linear_amp_to_db(master_slot.peakR));
                let m_rms_l = db_to_meter_norm(linear_amp_to_db(master_slot.rmsL));
                let m_rms_r = db_to_meter_norm(linear_amp_to_db(master_slot.rmsR));
                if (state.master_meter.peak_l - m_peak_l).abs() > 0.004
                    || (state.master_meter.peak_r - m_peak_r).abs() > 0.004
                    || (state.master_meter.rms_l - m_rms_l).abs() > 0.004
                {
                    let m_hold_l =
                        db_to_meter_norm(linear_amp_to_db(master_slot.peakHoldL)).max(m_peak_l);
                    let m_hold_r =
                        db_to_meter_norm(linear_amp_to_db(master_slot.peakHoldR)).max(m_peak_r);
                    let m_clip = (master_slot.clipFlags
                        & (DSD_TELEMETRY_CLIP_PRE | DSD_TELEMETRY_CLIP_POST))
                        != 0;
                    state.master_meter = MeterState {
                        peak_l: m_peak_l,
                        peak_r: m_peak_r,
                        rms_l: m_rms_l,
                        rms_r: m_rms_r,
                        hold_l: m_hold_l,
                        hold_r: m_hold_r,
                        peak_db: linear_amp_to_db(master_slot.peakL.max(master_slot.peakR))
                            .clamp(-60.0, 0.0),
                        clip: m_clip,
                    };
                    changed = true;
                }

                let loud_slot = snap.block.loudness[8];
                if loud_slot.valid != 0
                    && loud_slot.momentaryLufs.is_finite()
                    && (state.master_lufs_m - loud_slot.momentaryLufs).abs() >= 0.1
                {
                    state.master_lufs_m = loud_slot.momentaryLufs;
                    changed = true;
                }

                if hdr.sampleRate > 0 && state.sample_rate_hz != hdr.sampleRate {
                    state.sample_rate_hz = hdr.sampleRate;
                    changed = true;
                }
                if hdr.blockSize > 0 && state.block_size != hdr.blockSize {
                    state.block_size = hdr.blockSize;
                    changed = true;
                }
                if (state.dsp_load_pct - hdr.dspLoadPercent).abs() >= 0.1 {
                    state.dsp_load_pct = hdr.dspLoadPercent;
                    changed = true;
                }
                if state.xrun_count != hdr.xrunCount {
                    state.xrun_count = hdr.xrunCount;
                    state.device_healthy = hdr.xrunCount == 0;
                    changed = true;
                }
            }
        }

        changed
    }
}

fn open_telemetry_shm(explicit_name: Option<&str>) -> Option<TelemetryShmReader> {
    let name = explicit_name
        .map(ToString::to_string)
        .or_else(|| canonical_telemetry_shm_name().ok())?;
    TelemetryShmReader::open(&name).ok()
}

fn run_pipe_worker(
    explicit_pipe: Option<String>,
    cmd_rx: Receiver<ShellCommand>,
    update_tx: Sender<BridgeUpdate>,
) {
    let pipe_name = match explicit_pipe.or_else(|| canonical_pipe_name().ok()) {
        Some(p) => p,
        None => {
            let _ = update_tx.send(BridgeUpdate::ConnectionChanged {
                connected: false,
                status: "STANDALONE (NO PIPE)".to_string(),
            });
            return;
        }
    };

    let hello = LocalHelloMessage::new(env!("CARGO_PKG_VERSION"));
    let mut client: Option<LocalLinkClient> = None;
    let mut last_connect_attempt = Instant::now() - Duration::from_secs(10);
    let mut announced_offline = false;

    loop {
        if client.is_none() && last_connect_attempt.elapsed() >= Duration::from_secs(2) {
            last_connect_attempt = Instant::now();
            match LocalLinkClient::connect(&pipe_name, &hello) {
                Ok(c) => {
                    let _ = update_tx.send(BridgeUpdate::ConnectionChanged {
                        connected: true,
                        status: "LOCAL LINK OK".to_string(),
                    });
                    let _ = update_tx.send(BridgeUpdate::FullSync(c.initial_sync().clone()));
                    if let Ok(resp) =
                        c.send_command("preset.list", json!({}), Duration::from_millis(500))
                    {
                        let _ = update_tx.send(BridgeUpdate::PresetList(resp));
                    }
                    if let Ok(resp) =
                        c.send_command("system.info", json!({}), Duration::from_millis(500))
                    {
                        let _ = update_tx.send(BridgeUpdate::SystemInfo(resp));
                    }
                    client = Some(c);
                    announced_offline = false;
                }
                Err(_) => {
                    if !announced_offline {
                        announced_offline = true;
                        let _ = update_tx.send(BridgeUpdate::ConnectionChanged {
                            connected: false,
                            status: "STANDALONE (WAITING FOR ENGINE)".to_string(),
                        });
                    }
                }
            }
        }

        if let Some(ref c) = client {
            while let Some(ev) = c.try_recv_event() {
                let _ = update_tx.send(BridgeUpdate::Event(ev));
            }
            if !c.is_connected() {
                client = None;
                announced_offline = false;
                let _ = update_tx.send(BridgeUpdate::ConnectionChanged {
                    connected: false,
                    status: "LINK DISCONNECTED (RETRYING)".to_string(),
                });
            }
        }

        match cmd_rx.recv_timeout(Duration::from_millis(25)) {
            Ok(cmd) => {
                if let Some(ref c) = client {
                    handle_outgoing_command(c, cmd, &update_tx);
                }
            }
            Err(mpsc::RecvTimeoutError::Timeout) => {}
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
        }
    }
}

fn handle_outgoing_command(
    client: &LocalLinkClient,
    cmd: ShellCommand,
    update_tx: &Sender<BridgeUpdate>,
) {
    let timeout = Duration::from_millis(250);
    match cmd {
        ShellCommand::RecallPreset(id) => {
            let t0 = Instant::now();
            match client.send_command("preset.recall", json!({ "id": id }), timeout) {
                Ok(_) => {
                    let ms = t0.elapsed().as_secs_f32() * 1000.0;
                    let _ = update_tx.send(BridgeUpdate::PresetRecalled { id, recall_ms: ms });
                }
                Err(e) => {
                    let _ = update_tx.send(BridgeUpdate::CommandFailed(e.to_string()));
                }
            }
        }
        ShellCommand::StorePreset { name } => {
            if client
                .send_command("preset.store", json!({ "name": name }), timeout)
                .is_ok()
            {
                if let Ok(resp) = client.send_command("preset.list", json!({}), timeout) {
                    let _ = update_tx.send(BridgeUpdate::PresetList(resp));
                }
            }
        }
        ShellCommand::SetParamFloat { id, value } => {
            let _ = client.send_command("param.set", json!({ "id": id, "value": value }), timeout);
        }
        ShellCommand::SetParamBool { id, value } => {
            let _ = client.send_command("param.set", json!({ "id": id, "value": value }), timeout);
        }
        ShellCommand::RequestStateRefresh => {
            if let Ok(resp) = client.send_command("preset.list", json!({}), timeout) {
                let _ = update_tx.send(BridgeUpdate::PresetList(resp));
            }
            if let Ok(resp) = client.send_command("system.info", json!({}), timeout) {
                let _ = update_tx.send(BridgeUpdate::SystemInfo(resp));
            }
        }
        ShellCommand::SetOutputDevice { output_idx, device } => {
            let _ = client.send_command(
                "param.set",
                json!({ "id": format!("out.{}.device", output_idx + 1), "value": device }),
                timeout,
            );
        }
        ShellCommand::RenameChannel { ch_1_based, name } => {
            let _ = client.send_command(
                "channel.name",
                json!({ "channel": ch_1_based.saturating_sub(1), "name": name }),
                timeout,
            );
        }
        ShellCommand::OpenPluginEditor {
            ch_1_based,
            slot_1_based,
        } => {
            let owner_hwnd = dsd_widgets::win32_shell::primary_process_window_hwnd() as u64;
            let (bx, by, bw, bh) =
                dsd_widgets::win32_shell::clamp_window_to_monitor_work_area(160, 120, 640, 440);
            let _ = client.send_command(
                "plugin.editor.open",
                json!({
                    "ch": ch_1_based,
                    "slot": slot_1_based,
                    "ownerHwnd": owner_hwnd,
                    "bounds": { "x": bx, "y": by, "width": bw, "height": bh }
                }),
                timeout,
            );
        }
        ShellCommand::ClosePluginEditor {
            ch_1_based,
            slot_1_based,
        } => {
            let _ = client.send_command(
                "plugin.editor.close",
                json!({ "ch": ch_1_based, "slot": slot_1_based }),
                timeout,
            );
        }
        ShellCommand::AssignChannelSource {
            ch_1_based,
            device_name,
        } => {
            let source = if device_name.eq_ignore_ascii_case("None") || device_name.is_empty() {
                json!({ "kind": "none" })
            } else {
                json!({ "kind": "device", "deviceName": device_name })
            };
            let _ = client.send_command(
                "source.assign",
                json!({ "ch": ch_1_based, "source": source }),
                timeout,
            );
        }
        ShellCommand::SetLoudnessTarget { target_lufs } => {
            let _ = client.send_command(
                "loudness.target",
                json!({ "bus": "master", "target": target_lufs }),
                timeout,
            );
        }
        ShellCommand::ResolveErrorAction { kind } => {
            use dsd_widgets::shell_state::ErrorKind;
            match kind {
                ErrorKind::DeviceLost { .. } | ErrorKind::PortInUse { .. } => {
                    let _ = client.send_command("sync.request", json!({}), timeout);
                }
                ErrorKind::PluginCrash {
                    ch_1_based,
                    slot_1_based,
                    ..
                } => {
                    let _ = client.send_command(
                        "plugin.bypass",
                        json!({
                            "ch": ch_1_based,
                            "slot": slot_1_based,
                            "bypassed": false
                        }),
                        timeout,
                    );
                }
            }
        }
        ShellCommand::SetMeterMode(display_mode) => {
            use dsd_widgets::shell_state::{BroadcastMeterMode, MeterDisplayMode};
            let target_mode = match display_mode {
                MeterDisplayMode::Peak => BroadcastMeterMode::SamplePeak,
                MeterDisplayMode::Broadcast => BroadcastMeterMode::PpmEbu,
            };
            let _ = client.send_command(
                "meter.mode.set",
                json!({ "target": "global", "mode": target_mode.as_engine_method_name() }),
                timeout,
            );
        }
        ShellCommand::SetBroadcastMeterMode { target, mode } => {
            let tgt = target.as_deref().unwrap_or("global");
            let _ = client.send_command(
                "meter.mode.set",
                json!({ "target": tgt, "mode": mode.as_engine_method_name() }),
                timeout,
            );
        }
        ShellCommand::SetTalkback(on) => {
            let _ = client.send_command("talkback.set", json!({ "on": on }), timeout);
        }
        ShellCommand::RecStart {
            format_float32,
            replay_seconds,
        } => {
            let fmt = if format_float32 { "float32" } else { "pcm24" };
            let _ = client.send_command(
                "rec.start",
                json!({
                    "format": fmt,
                    "replayEnabled": true,
                    "replaySeconds": replay_seconds
                }),
                timeout,
            );
        }
        ShellCommand::RecStop => {
            let _ = client.send_command("rec.stop", json!({}), timeout);
        }
        ShellCommand::RecMarker { label } => {
            let _ = client.send_command(
                "rec.marker",
                json!({ "label": label, "source": "ui" }),
                timeout,
            );
        }
        ShellCommand::RecSaveReplay { format_float32 } => {
            let fmt = if format_float32 { "float32" } else { "pcm24" };
            let _ = client.send_command(
                "rec.start",
                json!({ "saveReplay": true, "format": fmt }),
                timeout,
            );
        }
        ShellCommand::DelaySet { bus, seconds } => {
            let _ = client.send_command(
                "delay.set",
                json!({ "bus": bus, "seconds": seconds }),
                timeout,
            );
        }
        ShellCommand::DelayDump { bus } => {
            let _ = client.send_command("delay.dump", json!({ "bus": bus }), timeout);
        }
        ShellCommand::Undo => {
            let _ = client.send_command("history.undo", json!({}), timeout);
        }
        ShellCommand::Redo => {
            let _ = client.send_command("history.redo", json!({}), timeout);
        }
        ShellCommand::SetSurfaceLock(locked) => {
            let _ = client.send_command("surface.lock", json!({ "locked": locked }), timeout);
        }
        ShellCommand::SetLiveState(live) => {
            let _ = client.send_command(
                "param.set",
                json!({ "id": "sys.live", "value": live }),
                timeout,
            );
        }
        ShellCommand::ChannelAb { ch_1_based, bank_b } => {
            let _ = client.send_command(
                "channel.ab",
                json!({ "ch": ch_1_based, "bank": if bank_b { "b" } else { "a" } }),
                timeout,
            );
        }
        ShellCommand::PluginAb {
            ch_1_based,
            slot_1_based,
            bank_b,
        } => {
            let _ = client.send_command(
                "plugin.ab",
                json!({ "ch": ch_1_based, "slot": slot_1_based, "bank": if bank_b { "b" } else { "a" } }),
                timeout,
            );
        }
        ShellCommand::DuckRuleSet {
            rule,
            enabled,
            use_vad,
        } => {
            let mut obj = serde_json::Map::new();
            obj.insert("rule".to_string(), json!(rule));
            if let Some(en) = enabled {
                obj.insert("enabled".to_string(), json!(en));
            }
            if let Some(uv) = use_vad {
                obj.insert("useVad".to_string(), json!(uv));
            }
            let _ = client.send_command("duck.rule.set", Value::Object(obj), timeout);
        }
        ShellCommand::SessionSave
        | ShellCommand::SessionOpen
        | ShellCommand::ExportEventLogObs
        | ShellCommand::ExportEventLogCsv
        | ShellCommand::TogglePanel(_)
        | ShellCommand::SetSidePanelDetached(_)
        | ShellCommand::SetMixFocus(_) => {}
    }
}

pub fn apply_bridge_update(state: &mut DesktopShellState, upd: BridgeUpdate) {
    match upd {
        BridgeUpdate::ConnectionChanged { connected, status } => {
            state.pipe_connected = connected;
            state.link_status = status;
        }
        BridgeUpdate::FullSync(val) => {
            apply_sync_json(state, &val);
        }
        BridgeUpdate::PresetList(val) => {
            apply_preset_list_json(state, &val);
        }
        BridgeUpdate::SystemInfo(val) => {
            apply_system_info_json(state, &val);
        }
        BridgeUpdate::PresetRecalled { id, recall_ms } => {
            state.activate_preset_by_id(&id);
            for p in &mut state.presets {
                if p.id == id {
                    p.recall_ms = recall_ms;
                }
            }
        }
        BridgeUpdate::Event(val) => {
            apply_event_json(state, &val);
        }
        BridgeUpdate::CommandFailed(msg) => {
            state.status_message = msg;
        }
    }
}

pub fn apply_sync_json(state: &mut DesktopShellState, val: &Value) {
    let payload = val.get("result").unwrap_or(val);
    if let Some(arr) = payload.get("channels").and_then(|v| v.as_array()) {
        for ch_val in arr {
            let Some(idx) = ch_val.get("index").and_then(|v| v.as_u64()) else {
                continue;
            };
            if let Some(strip) = state.strips.get_mut(idx as usize) {
                if let Some(name) = ch_val.get("name").and_then(|v| v.as_str()) {
                    strip.name = name.to_string();
                }
                if let Some(g) = ch_val.get("gain").and_then(|v| v.as_f64()) {
                    strip.gain_db = g as f32;
                }
                if let Some(f) = ch_val.get("fader").and_then(|v| v.as_f64()) {
                    strip.fader_db = f as f32;
                }
                if let Some(p) = ch_val.get("pan").and_then(|v| v.as_f64()) {
                    strip.pan = p as f32;
                }
                if let Some(m) = ch_val.get("mute").and_then(|v| v.as_bool()) {
                    strip.muted = m;
                }
                if let Some(s) = ch_val
                    .get("pfl")
                    .or_else(|| ch_val.get("solo"))
                    .and_then(|v| v.as_bool())
                {
                    strip.solo = s;
                }
                if let Some(on) = ch_val.get("on").and_then(|v| v.as_bool()) {
                    strip.on = on;
                }
                if let Some(dm) = ch_val.get("dm").and_then(|v| v.as_bool()) {
                    strip.direct_monitor = dm;
                }
                if let Some(ph) = ch_val.get("phase").and_then(|v| v.as_bool()) {
                    strip.phase_invert = ph;
                }
                if let Some(mo) = ch_val.get("mono").and_then(|v| v.as_bool()) {
                    strip.mono = mo;
                }
                if let Some(hp) = ch_val.get("hpf").and_then(|v| v.as_bool()) {
                    strip.hpf = hp;
                }
                if let Some(pa) = ch_val.get("pad").and_then(|v| v.as_bool()) {
                    strip.pad = pa;
                }
            }
        }
    }
    if let Some(out_arr) = payload.get("outputs").and_then(|v| v.as_array()) {
        for out_val in out_arr {
            let Some(idx) = out_val.get("index").and_then(|v| v.as_u64()) else {
                continue;
            };
            if let Some(out) = state.outputs.get_mut(idx as usize) {
                if let Some(name) = out_val.get("name").and_then(|v| v.as_str()) {
                    out.name = name.to_string();
                }
                if let Some(dev) = out_val.get("deviceName").and_then(|v| v.as_str()) {
                    if !dev.is_empty() {
                        out.device_name = dev.to_string();
                        out.is_primary_direct = dev.eq_ignore_ascii_case("Default Master Out");
                    }
                }
                if let Some(f) = out_val.get("fader").and_then(|v| v.as_f64()) {
                    out.fader_db = f as f32;
                }
                if let Some(m) = out_val.get("mute").and_then(|v| v.as_bool()) {
                    out.muted = m;
                }
                if let Some(mon) = out_val.get("monitor").and_then(|v| v.as_bool()) {
                    out.monitor = mon;
                }
                out.role_label =
                    OutputStripState::canonical_role_label(&out.name, out.monitor, idx as usize);
            }
        }
    }
    state.refresh_live_flags();
}

pub fn apply_preset_list_json(state: &mut DesktopShellState, val: &Value) {
    let payload = val.get("result").unwrap_or(val);
    let Some(arr) = payload.get("presets").and_then(|v| v.as_array()) else {
        return;
    };
    let mut parsed = Vec::with_capacity(arr.len());
    for item in arr {
        let Some(id) = item.get("id").and_then(|v| v.as_str()) else {
            continue;
        };
        let label = item
            .get("name")
            .and_then(|v| v.as_str())
            .unwrap_or(id)
            .to_uppercase();
        let active = item
            .get("active")
            .and_then(|v| v.as_bool())
            .unwrap_or(false);
        let modified = item
            .get("modified")
            .and_then(|v| v.as_bool())
            .unwrap_or(false);
        let fade_ms = item.get("fadeMs").and_then(|v| v.as_f64()).unwrap_or(5.0) as f32;
        parsed.push(PresetButtonState {
            id: id.to_string(),
            label,
            active,
            modified,
            recall_ms: 0.0,
            scope: "All".to_string(),
            fade_ms,
        });
    }
    if !parsed.is_empty() {
        state.presets = parsed;
    }
}

pub fn apply_system_info_json(state: &mut DesktopShellState, val: &Value) {
    let payload = val.get("result").unwrap_or(val);
    if let Some(sr) = payload.get("sampleRate").and_then(|v| v.as_f64()) {
        if sr > 0.0 {
            let rounded = sr.round() as u32;
            state.sample_rate_hz = rounded;
            for out in &mut state.outputs {
                out.sample_rate_hz = rounded;
            }
        }
    }
    if let Some(bs) = payload.get("blockSize").and_then(|v| v.as_u64()) {
        if bs > 0 {
            state.block_size = bs as u32;
        }
    }
    if let Some(dsp) = payload.get("dspLoadPercent").and_then(|v| v.as_f64()) {
        state.dsp_load_pct = dsp as f32;
    }
    if let Some(xruns) = payload.get("xrunCount").and_then(|v| v.as_u64()) {
        state.xrun_count = xruns as u32;
        state.device_healthy = xruns == 0;
    }
    if let Some(arr) = payload.get("broadcastDelay").and_then(|v| v.as_array()) {
        let sel = arr
            .iter()
            .find(|e| e.get("bus").and_then(|v| v.as_str()) == Some(&state.audio_panel.delay_bus))
            .or_else(|| arr.first());
        if let Some(entry) = sel {
            if let Some(bus) = entry.get("bus").and_then(|v| v.as_str()) {
                state.audio_panel.delay_bus = bus.to_string();
            }
            if let Some(t) = entry.get("targetSec").and_then(|v| v.as_f64()) {
                state.audio_panel.delay_target_sec = t as f32;
            }
            if let Some(c) = entry.get("currentSec").and_then(|v| v.as_f64()) {
                state.audio_panel.delay_current_sec = c as f32;
            }
            if let Some(d) = entry.get("dumpSec").and_then(|v| v.as_f64()) {
                state.audio_panel.delay_dump_sec = d as f32;
            }
            if let Some(cu) = entry.get("catchingUp").and_then(|v| v.as_bool()) {
                state.audio_panel.delay_catching_up = cu;
            }
        }
    }
    if let Some(arr) = payload.get("activeAlarms").and_then(|v| v.as_array()) {
        state.active_alarms = arr
            .iter()
            .filter_map(|v| v.as_str().map(ToString::to_string))
            .collect();
        state.device_healthy = !state.active_alarms.iter().any(|a| a == "device_lost");
    }
    if let Some(beep) = payload.get("alarmBeepEnabled").and_then(|v| v.as_bool()) {
        state.alarm_beep_enabled = beep;
    }
    if let Some(sl) = payload.get("surfaceLocked").and_then(|v| v.as_bool()) {
        state.surface_locked = sl;
    }
    if let Some(lv) = payload.get("liveState").and_then(|v| v.as_bool()) {
        state.on_air = lv;
    }
    if let Some(uc) = payload.get("undoCount").and_then(|v| v.as_u64()) {
        state.undo_count = uc as u32;
    }
    if let Some(rc) = payload.get("redoCount").and_then(|v| v.as_u64()) {
        state.redo_count = rc as u32;
    }
    if let Some(ul) = payload.get("undoLabel").and_then(|v| v.as_str()) {
        state.undo_label = ul.to_string();
    }
    if let Some(rl) = payload.get("redoLabel").and_then(|v| v.as_str()) {
        state.redo_label = rl.to_string();
    }
    if let Some(rec) = payload.get("recording") {
        apply_recording_status_json(state, rec);
    }
    if let Some(duck_arr) = payload.get("ducking").and_then(|v| v.as_array()) {
        for rval in duck_arr {
            let Some(rule_id) = rval
                .get("rule")
                .and_then(|v| v.as_u64())
                .map(|n| n as usize)
            else {
                continue;
            };
            if let Some(rule) = state
                .ducking_panel
                .rules
                .iter_mut()
                .find(|r| r.id == rule_id)
            {
                if let Some(en) = rval.get("enabled").and_then(|v| v.as_bool()) {
                    rule.active = en;
                }
                if let Some(tn) = rval.get("triggerChannelName").and_then(|v| v.as_str()) {
                    rule.trigger_ch_name = tn.to_string();
                }
                if let Some(uv) = rval.get("useVad").and_then(|v| v.as_bool()) {
                    rule.use_vad_trigger = uv;
                }
                if let Some(th) = rval.get("thresholdDb").and_then(|v| v.as_f64()) {
                    rule.threshold_db = th as f32;
                }
                if let Some(dp) = rval.get("depthDb").and_then(|v| v.as_f64()) {
                    rule.depth_db = dp as f32;
                }
                if let Some(at) = rval.get("attackMs").and_then(|v| v.as_f64()) {
                    rule.attack_ms = at as f32;
                }
                if let Some(hd) = rval.get("holdMs").and_then(|v| v.as_f64()) {
                    rule.hold_ms = hd as f32;
                }
                if let Some(rl) = rval.get("releaseMs").and_then(|v| v.as_f64()) {
                    rule.release_ms = rl as f32;
                }
                if let Some(tarr) = rval.get("targets").and_then(|v| v.as_array()) {
                    rule.targets = tarr
                        .iter()
                        .filter_map(|tv| {
                            let ch = tv.get("ch").and_then(|v| v.as_u64()).unwrap_or(0);
                            let name = tv.get("name").and_then(|v| v.as_str())?;
                            let gr = tv
                                .get("gainReductionDb")
                                .and_then(|v| v.as_f64())
                                .unwrap_or(0.0) as f32;
                            let label = if ch > 0 {
                                format!("CH {:02} {}", ch, name)
                            } else {
                                name.to_string()
                            };
                            Some((label, gr))
                        })
                        .collect();
                }
            }
        }
    }
}

fn apply_recording_status_json(state: &mut DesktopShellState, rec: &Value) {
    if let Some(r) = rec.get("recording").and_then(|v| v.as_bool()) {
        state.recording_panel.recording = r;
    }
    if let Some(re) = rec.get("replayEnabled").and_then(|v| v.as_bool()) {
        state.recording_panel.replay_enabled = re;
    }
    if let Some(rs) = rec.get("replaySeconds").and_then(|v| v.as_u64()) {
        state.recording_panel.replay_buffer_secs = rs as u32;
    }
    if let Some(rf) = rec.get("replayBufferedFrames").and_then(|v| v.as_u64()) {
        state.recording_panel.replay_buffered_frames = rf;
    }
    if let Some(fw) = rec.get("framesWritten").and_then(|v| v.as_u64()) {
        state.recording_panel.frames_written = fw;
    }
    if let Some(rf64) = rec.get("isRf64").and_then(|v| v.as_bool()) {
        state.recording_panel.is_rf64 = rf64;
    }
    if let Some(ds) = rec.get("diskSlowAlarm").and_then(|v| v.as_bool()) {
        state.recording_panel.disk_slow_alarm = ds;
    }
    if let Some(wp) = rec.get("wavPath").and_then(|v| v.as_str()) {
        state.recording_panel.wav_path = wp.to_string();
    }
    if let Some(fmt) = rec.get("format").and_then(|v| v.as_str()) {
        let is_f32 = fmt.eq_ignore_ascii_case("float32");
        state.recording_panel.format_float32 = is_f32;
        state.recording_panel.format_label = if is_f32 {
            "BWF WAV / RF64 (32-bit Float)".to_string()
        } else {
            "BWF WAV / RF64 (24-bit PCM)".to_string()
        };
    }
    if let Some(mk) = rec.get("lastMarker") {
        let tc = mk.get("timecode").and_then(|v| v.as_str()).unwrap_or("");
        let lbl = mk.get("label").and_then(|v| v.as_str()).unwrap_or("Marker");
        let entry = if tc.is_empty() {
            lbl.to_string()
        } else {
            format!("{tc} {lbl}")
        };
        if state.recording_panel.markers.last() != Some(&entry) {
            state.recording_panel.markers.push(entry);
        }
    }
}

fn apply_alarm_event_json(state: &mut DesktopShellState, payload: &Value) {
    use dsd_widgets::shell_state::EventCategory;
    if let Some(arr) = payload.get("activeAlarms").and_then(|v| v.as_array()) {
        state.active_alarms = arr
            .iter()
            .filter_map(|v| v.as_str().map(ToString::to_string))
            .collect();
        state.device_healthy = !state.active_alarms.iter().any(|a| a == "device_lost");
    }
    if let Some(beep) = payload.get("beepEnabled").and_then(|v| v.as_bool()) {
        state.alarm_beep_enabled = beep;
    }
    if let Some(transitions) = payload.get("transitions").and_then(|v| v.as_array()) {
        for tr in transitions {
            if let Some(msg) = tr.get("message").and_then(|v| v.as_str()) {
                state.log_event(EventCategory::Alarm, msg.to_string());
            }
        }
    }
}

fn apply_event_json(state: &mut DesktopShellState, val: &Value) {
    let ty = val.get("type").and_then(|v| v.as_str()).unwrap_or("");
    let ev = val.get("event").and_then(|v| v.as_str()).unwrap_or("");
    if ty == "sync" {
        apply_sync_json(state, val);
    } else if ev == "system" || ty == "system" {
        apply_system_info_json(state, val.get("data").unwrap_or(val));
    } else if ev == "alarm" || ty == "alarm" {
        apply_alarm_event_json(state, val.get("data").unwrap_or(val));
    } else if ev == "rec" || ty == "rec" {
        apply_recording_status_json(state, val.get("data").unwrap_or(val));
    } else if ty == "presetRecalled" {
        if let Some(id) = val.pointer("/data/id").and_then(|v| v.as_str()) {
            state.activate_preset_by_id(id);
        }
    } else if val.get("event").and_then(|v| v.as_str()) == Some("output.state") {
        if let (Some(idx), Some(obj)) = (
            val.get("output").and_then(|v| v.as_u64()),
            val.get("state").and_then(|v| v.as_object()),
        ) {
            if let Some(out) = state.outputs.get_mut(idx as usize) {
                if let Some(name) = obj.get("name").and_then(|v| v.as_str()) {
                    out.name = name.to_string();
                }
                if let Some(dev) = obj.get("deviceName").and_then(|v| v.as_str()) {
                    if !dev.is_empty() {
                        out.device_name = dev.to_string();
                        out.is_primary_direct = dev.eq_ignore_ascii_case("Default Master Out");
                    }
                }
                if let Some(f) = obj.get("fader").and_then(|v| v.as_f64()) {
                    out.fader_db = f as f32;
                }
                if let Some(m) = obj.get("mute").and_then(|v| v.as_bool()) {
                    out.muted = m;
                }
                if let Some(mon) = obj.get("monitor").and_then(|v| v.as_bool()) {
                    out.monitor = mon;
                }
                out.role_label =
                    OutputStripState::canonical_role_label(&out.name, out.monitor, idx as usize);
            }
        }
    }
}

pub fn format_local_hms_now() -> (String, u32) {
    #[cfg(windows)]
    {
        #[repr(C)]
        struct SystemTime {
            w_year: u16,
            w_month: u16,
            w_day_of_week: u16,
            w_day: u16,
            w_hour: u16,
            w_minute: u16,
            w_second: u16,
            w_milliseconds: u16,
        }
        extern "system" {
            fn GetLocalTime(lp_system_time: *mut SystemTime);
        }
        let mut st = SystemTime {
            w_year: 0,
            w_month: 0,
            w_day_of_week: 0,
            w_day: 0,
            w_hour: 0,
            w_minute: 0,
            w_second: 0,
            w_milliseconds: 0,
        };
        unsafe { GetLocalTime(&mut st) };
        (
            format!("{:02}:{:02}:{:02}", st.w_hour, st.w_minute, st.w_second),
            st.w_second as u32,
        )
    }
    #[cfg(not(windows))]
    {
        let secs = (std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_secs()
            % 86400) as u32;
        let h = secs / 3600;
        let m = (secs % 3600) / 60;
        let s = secs % 60;
        (format!("{h:02}:{m:02}:{s:02}"), s)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hydrates_presets_system_info_and_channel_sync_json() {
        let mut st = DesktopShellState::default();
        let plist = json!({
            "type": "response",
            "result": {
                "presets": [
                    { "id": "mode.singing", "name": "Singing", "active": false, "modified": false, "fadeMs": 5.0 },
                    { "id": "mode.chat", "name": "Chat", "active": true, "modified": true, "fadeMs": 8.0 },
                    { "id": "user.1", "name": "Late Night", "active": false, "modified": false, "fadeMs": 10.0 }
                ]
            }
        });
        apply_preset_list_json(&mut st, &plist);
        assert_eq!(st.presets.len(), 3);
        assert!(st.presets[1].active);
        assert!(st.presets[1].modified);
        assert_eq!(st.presets[2].label, "LATE NIGHT");

        let sync = json!({
            "type": "sync",
            "channels": [
                { "index": 0, "name": "Main Vocal", "gain": 6.5, "fader": -1.5, "mute": false, "on": true, "hpf": true }
            ],
            "outputs": [
                { "index": 1, "name": "Studio HP", "deviceName": "Focusrite USB [Exclusive]", "fader": -3.5, "mute": false, "monitor": true }
            ]
        });
        apply_sync_json(&mut st, &sync);
        assert_eq!(st.strips[0].name, "Main Vocal");
        assert!((st.strips[0].gain_db - 6.5).abs() < 1e-4);
        assert!(st.strips[0].hpf);
        assert_eq!(st.outputs[1].name, "Studio HP");
        assert_eq!(st.outputs[1].device_name, "Focusrite USB [Exclusive]");
        assert_eq!(st.outputs[1].role_label, "MONITOR DEST");
        assert!(!st.outputs[1].role_label.contains("MASTER BUS"));

        let sys = json!({
            "result": {
                "sampleRate": 48000.0,
                "blockSize": 64,
                "dspLoadPercent": 3.4,
                "xrunCount": 0,
                "activeAlarms": ["dead_air"],
                "alarmBeepEnabled": true,
                "surfaceLocked": true,
                "liveState": true,
                "undoCount": 4,
                "redoCount": 1,
                "undoLabel": "Recall Chat",
                "redoLabel": "ch.1.fader",
                "ducking": [
                    {
                        "rule": 1,
                        "enabled": true,
                        "triggerChannel": 0,
                        "triggerChannelName": "CH 1 Main Vocal",
                        "useVad": true,
                        "thresholdDb": -26.0,
                        "depthDb": -12.0,
                        "attackMs": 5.0,
                        "holdMs": 120.0,
                        "releaseMs": 280.0,
                        "targets": [
                            { "ch": 4, "name": "MusicDeck", "gainReductionDb": -6.5 }
                        ]
                    }
                ]
            }
        });
        apply_system_info_json(&mut st, &sys);
        assert_eq!(st.block_size, 64);
        assert!((st.dsp_load_pct - 3.4).abs() < 1e-4);
        assert_eq!(st.active_alarms, vec!["dead_air"]);
        assert!(st.alarm_beep_enabled);
        assert!(st.surface_locked);
        assert!(st.on_air);
        assert_eq!(st.undo_count, 4);
        assert_eq!(st.redo_count, 1);
        assert_eq!(st.undo_label, "Recall Chat");
        assert!(st.device_healthy);
        assert!(st.ducking_panel.rules[0].active);
        assert!(st.ducking_panel.rules[0].use_vad_trigger);
        assert_eq!(st.ducking_panel.rules[0].trigger_ch_name, "CH 1 Main Vocal");
        assert!((st.ducking_panel.rules[0].depth_db - (-12.0)).abs() < 1e-4);
        assert_eq!(st.ducking_panel.rules[0].targets.len(), 1);
        assert_eq!(st.ducking_panel.rules[0].targets[0].0, "CH 04 MusicDeck");
        assert!((st.ducking_panel.rules[0].targets[0].1 - (-6.5)).abs() < 1e-4);

        let alarm_ev = json!({
            "type": "event",
            "event": "alarm",
            "active": true,
            "activeAlarms": ["device_lost"],
            "beepEnabled": false,
            "transitions": [{ "kind": "device_lost", "active": true, "message": "Device Lost ACTIVE" }]
        });
        apply_event_json(&mut st, &alarm_ev);
        assert_eq!(st.active_alarms, vec!["device_lost"]);
        assert!(!st.device_healthy);
        assert!(!st.alarm_beep_enabled);
        assert!(st
            .event_log
            .iter()
            .any(|e| e.message == "Device Lost ACTIVE"));

        let rec_ev = json!({
            "type": "event",
            "event": "rec",
            "recording": true,
            "format": "pcm24",
            "framesWritten": 48000,
            "replayBufferedFrames": 96000,
            "isRf64": true,
            "diskSlowAlarm": false,
            "wavPath": "C:/rec/take01.wav",
            "lastMarker": { "timecode": "00:00:01.000", "label": "Verse 1", "source": "obs" }
        });
        apply_event_json(&mut st, &rec_ev);
        assert!(st.recording_panel.recording);
        assert!(!st.recording_panel.format_float32);
        assert!(st.recording_panel.is_rf64);
        assert_eq!(st.recording_panel.frames_written, 48000);
        assert_eq!(
            st.recording_panel.markers.last().map(String::as_str),
            Some("00:00:01.000 Verse 1")
        );
    }
}
