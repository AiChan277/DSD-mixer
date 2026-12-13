use serde::{Deserialize, Serialize};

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
}
