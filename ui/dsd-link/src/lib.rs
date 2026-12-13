pub mod error;
pub mod pipe;
pub mod shm;

use serde::{Deserialize, Serialize};

pub use error::LinkError;
#[cfg(windows)]
pub use pipe::{
    canonical_pipe_name, canonical_telemetry_shm_name, current_session_id, current_user_sid,
    LocalLinkClient, RawLocalPipe,
};
pub use pipe::{
    decode_framed_header_len, encode_framed_json, TelemetryMapInfo, ERR_PROTOCOL_VERSION_MISMATCH,
    ERR_UI_ALREADY_CONNECTED, MAX_LOCAL_LINK_FRAME_BYTES,
};
#[cfg(windows)]
pub use shm::TelemetryShmReader;
pub use shm::{
    read_seqlock_block, TelemetryHeader, TelemetryLoudnessSlot, TelemetryMeterSlot,
    TelemetryShmBlock, TelemetrySnapshot, DSD_TELEMETRY_CLIP_POST, DSD_TELEMETRY_CLIP_PRE,
    DSD_TELEMETRY_FLAG_AUDIO_ACTIVE, DSD_TELEMETRY_FLAG_REMOTE_SERVER, DSD_TELEMETRY_FLAG_V2_GRAPH,
    DSD_TELEMETRY_LIMITER_ACT, DSD_TELEMETRY_MAGIC, DSD_TELEMETRY_MAX_BUSES,
    DSD_TELEMETRY_MAX_CHANNELS, DSD_TELEMETRY_MAX_LOUDNESS, DSD_TELEMETRY_MAX_OUTPUTS,
    DSD_TELEMETRY_PROTOCOL_VERSION, DSD_TELEMETRY_SHM_VERSION,
};

pub const DSDCP_PROTOCOL_VERSION: u32 = 2;
pub const LOCAL_LINK_PIPE_PREFIX: &str = r"\\.\pipe\dsdmixer-";
pub const TELEMETRY_SHM_PREFIX: &str = r"Local\DSDMixer-telemetry-";

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct ClientInfo {
    pub name: String,
    #[serde(rename = "type")]
    pub client_type: String,
    pub build_id: String,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct LocalHelloMessage {
    #[serde(rename = "type")]
    pub msg_type: String,
    pub protocol: String,
    pub version: u32,
    pub client: ClientInfo,
}

impl LocalHelloMessage {
    pub fn new(build_id: impl Into<String>) -> Self {
        Self {
            msg_type: "hello".to_string(),
            protocol: "DSDCP".to_string(),
            version: DSDCP_PROTOCOL_VERSION,
            client: ClientInfo {
                name: "dsd-mixer-ui".to_string(),
                client_type: "local_ui".to_string(),
                build_id: build_id.into(),
            },
        }
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct PipeCommandEnvelope {
    #[serde(rename = "type")]
    pub msg_type: String,
    pub seq: u64,
    pub method: String,
    pub params: serde_json::Value,
}

impl PipeCommandEnvelope {
    pub fn new(seq: u64, method: impl Into<String>, params: serde_json::Value) -> Self {
        Self {
            msg_type: "command".to_string(),
            seq,
            method: method.into(),
            params,
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct MeterSlot {
    pub peak_l_db: f32,
    pub peak_r_db: f32,
    pub rms_l_db: f32,
    pub rms_r_db: f32,
    pub clip_flags: u32,
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::sync::atomic::{fence, AtomicBool, AtomicU64, Ordering};
    use std::sync::Arc;
    use std::thread;

    #[test]
    fn hello_envelope_serializes_dscp_v2() {
        let hello = LocalHelloMessage::new("0.2.0");
        let json = serde_json::to_string(&hello).expect("serialize hello");
        let back: LocalHelloMessage = serde_json::from_str(&json).expect("deserialize hello");
        assert_eq!(back.msg_type, "hello");
        assert_eq!(back.protocol, "DSDCP");
        assert_eq!(back.version, 2);
        assert_eq!(back.client.client_type, "local_ui");
    }

    #[test]
    fn command_envelope_roundtrip() {
        let cmd = PipeCommandEnvelope::new(
            42,
            "param.set",
            serde_json::json!({ "id": "ch.1.fader", "value": -6.0 }),
        );
        let text = serde_json::to_string(&cmd).expect("serialize command");
        let parsed: PipeCommandEnvelope = serde_json::from_str(&text).expect("deserialize command");
        assert_eq!(parsed.seq, 42);
        assert_eq!(parsed.method, "param.set");
    }

    #[test]
    fn framing_enforces_zero_and_1_mib_bounds() {
        assert!(encode_framed_json("").is_err());
        let ok_max = "x".repeat(MAX_LOCAL_LINK_FRAME_BYTES);
        assert!(encode_framed_json(&ok_max).is_ok());

        let too_big = "x".repeat(MAX_LOCAL_LINK_FRAME_BYTES + 1);
        assert!(encode_framed_json(&too_big).is_err());

        assert!(decode_framed_header_len(0u32.to_le_bytes()).is_err());
        assert_eq!(
            decode_framed_header_len((MAX_LOCAL_LINK_FRAME_BYTES as u32).to_le_bytes()).unwrap(),
            MAX_LOCAL_LINK_FRAME_BYTES
        );
        assert!(
            decode_framed_header_len(((MAX_LOCAL_LINK_FRAME_BYTES + 1) as u32).to_le_bytes())
                .is_err()
        );
    }

    #[test]
    fn canonical_win32_paths_include_user_sid_and_session() {
        let pipe = canonical_pipe_name().expect("canonical pipe name");
        assert!(pipe.starts_with(r"\\.\pipe\dsdmixer-S-"));
        assert!(pipe.ends_with("-ui"));

        let shm = canonical_telemetry_shm_name().expect("canonical shm name");
        assert!(shm.starts_with(r"Local\DSDMixer-telemetry-"));
    }

    #[test]
    fn rust_seqlock_reader_has_zero_torn_reads_under_heavy_writer_contention() {
        let mut block = Box::new(TelemetryShmBlock::default());
        block.header.magic = DSD_TELEMETRY_MAGIC;
        block.header.version = DSD_TELEMETRY_SHM_VERSION;
        block.header.structSize = core::mem::size_of::<TelemetryShmBlock>() as u32;
        let raw_ptr = (&*block) as *const TelemetryShmBlock as usize;

        let stop = Arc::new(AtomicBool::new(false));
        let stop_writer = Arc::clone(&stop);

        struct WriterGuard {
            stop: Arc<AtomicBool>,
            handle: Option<thread::JoinHandle<()>>,
        }
        impl Drop for WriterGuard {
            fn drop(&mut self) {
                self.stop.store(true, Ordering::Release);
                if let Some(h) = self.handle.take() {
                    let _ = h.join();
                }
            }
        }

        let writer = thread::spawn(move || {
            let ptr = raw_ptr as *mut TelemetryShmBlock;
            let mut gen = 1u64;
            while !stop_writer.load(Ordering::Acquire) {
                let val = (gen % 10_000) as f32;
                unsafe {
                    let seq_ptr = core::ptr::addr_of_mut!((*ptr).header.sequence);
                    let odd = gen * 2 - 1;
                    let even = gen * 2;
                    core::ptr::write_volatile(seq_ptr, odd);
                    fence(Ordering::Release);

                    // Stamp consistent generation markers across header, channels, buses, outputs, and loudness.
                    core::ptr::write_volatile(
                        core::ptr::addr_of_mut!((*ptr).header.timestampUs),
                        gen,
                    );
                    for i in 0..32 {
                        core::ptr::write_volatile(
                            core::ptr::addr_of_mut!((*ptr).channels[i].peakL),
                            val,
                        );
                        core::ptr::write_volatile(
                            core::ptr::addr_of_mut!((*ptr).channelInputs[i].rmsR),
                            val + 0.25,
                        );
                    }
                    core::ptr::write_volatile(
                        core::ptr::addr_of_mut!((*ptr).outputs[7].peakHoldR),
                        val + 0.5,
                    );
                    core::ptr::write_volatile(
                        core::ptr::addr_of_mut!((*ptr).loudness[8].momentaryLufs),
                        -val,
                    );

                    fence(Ordering::Release);
                    core::ptr::write_volatile(seq_ptr, even);
                }
                // Brief inter-frame window so readers can observe both collisions and stable commits.
                for _ in 0..64 {
                    core::hint::spin_loop();
                }
                gen += 1;
            }
        });
        let _guard = WriterGuard {
            stop: Arc::clone(&stop),
            handle: Some(writer),
        };

        let torn_retries = AtomicU64::new(0);
        let mut consistent_reads = 0usize;
        while consistent_reads < 20_000 {
            let snap = unsafe {
                read_seqlock_block(raw_ptr as *const TelemetryShmBlock, 65_536, &torn_retries)
            }
            .expect("seqlock read should succeed");

            if snap.block.header.timestampUs > 0 {
                let gen = snap.block.header.timestampUs;
                assert_eq!(snap.sequence, gen * 2);
                let expected = (gen % 10_000) as f32;
                assert_eq!(snap.block.channels[0].peakL, expected);
                assert_eq!(snap.block.channels[31].peakL, expected);
                assert_eq!(snap.block.channelInputs[31].rmsR, expected + 0.25);
                assert_eq!(snap.block.outputs[7].peakHoldR, expected + 0.5);
                assert_eq!(snap.block.loudness[8].momentaryLufs, -expected);
                consistent_reads += 1;
            }
        }
        assert!(consistent_reads == 20_000);
        drop(_guard);
        drop(block);
    }
}
