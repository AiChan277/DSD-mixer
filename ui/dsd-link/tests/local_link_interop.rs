#![cfg(windows)]

use dsd_link::{
    canonical_pipe_name, canonical_telemetry_shm_name, LinkError, LocalHelloMessage,
    LocalLinkClient, RawLocalPipe, DSD_TELEMETRY_MAGIC, DSD_TELEMETRY_SHM_VERSION,
    ERR_PROTOCOL_VERSION_MISMATCH, ERR_UI_ALREADY_CONNECTED, MAX_LOCAL_LINK_FRAME_BYTES,
};
use std::path::PathBuf;
use std::process::{Child, Command};
use std::time::{Duration, Instant};

struct ChildGuard(Option<Child>);

impl Drop for ChildGuard {
    fn drop(&mut self) {
        if let Some(mut c) = self.0.take() {
            let _ = c.kill();
            let _ = c.wait();
        }
    }
}

fn find_engine_exe() -> PathBuf {
    let manifest_dir = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    manifest_dir
        .join("..")
        .join("..")
        .join("build")
        .join("DSDMixer_artefacts")
        .join("Release")
        .join("DSD Mixer.exe")
}

#[test]
fn live_engine_pipe_and_telemetry_shm_roundtrip_and_sub_ms_p99() {
    let engine_exe = find_engine_exe();
    assert!(
        engine_exe.exists(),
        "Expected Release engine binary at {} (build DSDMixer first)",
        engine_exe.display()
    );

    let pid = std::process::id();
    let suffix = format!("-rusttest-{pid}");
    let pipe_name = format!("{}{}", canonical_pipe_name().expect("pipe"), suffix);
    let shm_name = format!("{}{}", canonical_telemetry_shm_name().expect("shm"), suffix);

    let child = Command::new(&engine_exe)
        .args([
            "--remote-only",
            "--isolated",
            "--bind=127.0.0.1",
            "--port=0",
            &format!("--local-pipe={pipe_name}"),
            &format!("--telemetry-shm={shm_name}"),
            "--quit-after=15",
        ])
        .spawn()
        .expect("spawn DSD Mixer.exe --remote-only");
    let mut guard = ChildGuard(Some(child));

    // Wait for pipe readiness by attempting v1 mismatch check first (4032).
    let deadline = Instant::now() + Duration::from_secs(8);
    loop {
        match RawLocalPipe::connect(&pipe_name, Duration::from_millis(200)) {
            Ok(raw) => {
                let bad_hello = serde_json::json!({
                    "type": "hello",
                    "protocol": "DSDCP",
                    "version": 1,
                    "client": { "name": "old-ui", "type": "local_ui", "buildId": "0.1.0" }
                });
                raw.send_value(&bad_hello).expect("send v1 hello");
                let err_reply = raw.recv_value(Duration::from_secs(2)).expect("recv 4032");
                assert_eq!(err_reply["type"], "error");
                assert_eq!(err_reply["error"]["code"], ERR_PROTOCOL_VERSION_MISMATCH);
                break;
            }
            Err(_) if Instant::now() < deadline => {
                std::thread::sleep(Duration::from_millis(25));
            }
            Err(e) => panic!("Timed out waiting for local pipe {pipe_name}: {e}"),
        }
    }

    // Connect primary v2 client
    let client = LocalLinkClient::connect(&pipe_name, &LocalHelloMessage::new("m5-03-test"))
        .expect("connect primary UI");
    assert_eq!(client.welcome()["type"], "welcome");
    assert_eq!(client.welcome()["version"], 2);
    assert_eq!(client.welcome()["session"]["role"], "admin");
    assert_eq!(client.initial_sync()["type"], "sync");

    // Second concurrent client receives 4031
    let second_err = LocalLinkClient::connect(&pipe_name, &LocalHelloMessage::new("dup-ui"))
        .err()
        .expect("duplicate UI should be rejected with 4031");
    match second_err {
        LinkError::Protocol { code, message } => {
            assert_eq!(code, ERR_UI_ALREADY_CONNECTED);
            assert!(message.contains("already connected"));
        }
        other => panic!("Expected 4031 protocol error, got {other:?}"),
    }

    // Read live shared-memory telemetry via telemetry.map
    let map_info = client.fetch_telemetry_map().expect("telemetry.map");
    assert_eq!(map_info.name, shm_name);
    assert_eq!(map_info.version, DSD_TELEMETRY_SHM_VERSION);

    let shm_reader = client.open_telemetry_reader().expect("open telemetry SHM");
    let snap1 = shm_reader.read_latest().expect("read telemetry snapshot 1");
    assert_eq!(snap1.block.header.magic, DSD_TELEMETRY_MAGIC);
    assert_eq!(snap1.block.header.version, DSD_TELEMETRY_SHM_VERSION);
    assert!(snap1.block.header.activeChannels >= 16);
    std::thread::sleep(Duration::from_millis(60));
    let snap2 = shm_reader.read_latest().expect("read telemetry snapshot 2");
    assert!(
        snap2.sequence > snap1.sequence,
        "60 Hz writer must advance sequence"
    );

    // UI layout persistence roundtrip
    let layout = serde_json::json!({ "bank": 1, "panelWidth": 280, "order": [1, 2, 3, 4] });
    let saved = client.set_ui_layout(layout.clone()).expect("set_ui_layout");
    assert_eq!(saved, layout);
    let loaded = client.get_ui_layout().expect("get_ui_layout");
    assert_eq!(loaded, layout);

    // Oversize check cleanly fails before hitting pipe
    let oversized = serde_json::json!({ "pad": "x".repeat(MAX_LOCAL_LINK_FRAME_BYTES) });
    assert!(matches!(
        client.set_ui_layout(oversized),
        Err(LinkError::Framing(_))
    ));

    // Live cross-process Rust -> C++ CommandDispatcher/CommandRing latency benchmark (300 round-trips)
    let mut rtt_ms = Vec::with_capacity(300);
    for i in 0..300 {
        let fader = -10.0 + ((i % 20) as f64) * 0.5;
        let t0 = Instant::now();
        let resp = client
            .send_command(
                "param.set",
                serde_json::json!({ "id": "ch.1.fader", "value": fader }),
                Duration::from_secs(2),
            )
            .expect("param.set response");
        assert_eq!(resp["ok"], true);
        rtt_ms.push(t0.elapsed().as_secs_f64() * 1000.0);
    }
    rtt_ms.sort_by(|a, b| a.total_cmp(b));
    let p99_idx = ((rtt_ms.len() as f64) * 0.99).ceil() as usize - 1;
    let p99 = rtt_ms[p99_idx.min(rtt_ms.len() - 1)];
    println!("Rust -> C++ local pipe roundtrip n=300 p99={p99:.3} ms");
    assert!(
        p99 < 1.0,
        "Expected pipe IPC roundtrip p99 < 1.0 ms, measured {p99:.3} ms"
    );

    // Clean remote quit shuts down engine cleanly
    client.engine_quit().expect("engine.quit");
    drop(client);

    let exit_deadline = Instant::now() + Duration::from_secs(5);
    loop {
        if let Some(status) = guard.0.as_mut().unwrap().try_wait().expect("try_wait") {
            let _ = guard.0.take();
            assert!(
                status.success(),
                "Engine should exit cleanly on engine.quit, got {status}"
            );
            break;
        }
        assert!(
            Instant::now() < exit_deadline,
            "Engine did not quit in time after engine.quit"
        );
        std::thread::sleep(Duration::from_millis(20));
    }
}
