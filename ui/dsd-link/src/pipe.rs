use crate::error::LinkError;
use crate::shm::{TelemetryShmReader, DSD_TELEMETRY_SHM_VERSION};
use crate::{LocalHelloMessage, PipeCommandEnvelope};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{mpsc, Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

/// Maximum JSON payload bytes per framed local-link message (SPEC_CONTROL_PROTOCOLS 4.7: 1 MiB).
pub const MAX_LOCAL_LINK_FRAME_BYTES: usize = 1048576;

/// Error code returned when a UI client is already connected (ARCH 12.2, CTRL 4.7).
pub const ERR_UI_ALREADY_CONNECTED: i32 = 4031;
/// Error code returned on local-link protocol major version mismatch (CTRL 4.7).
pub const ERR_PROTOCOL_VERSION_MISMATCH: i32 = 4032;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TelemetryMapInfo {
    pub name: String,
    pub version: u32,
    pub size_bytes: u32,
    pub channel_slots: u32,
    pub bus_slots: u32,
    pub output_slots: u32,
    pub loudness_slots: u32,
}

pub fn encode_framed_json(json_text: &str) -> Result<Vec<u8>, LinkError> {
    let payload = json_text.as_bytes();
    if payload.is_empty() {
        return Err(LinkError::Framing("Frame cannot be empty".to_string()));
    }
    if payload.len() > MAX_LOCAL_LINK_FRAME_BYTES {
        return Err(LinkError::Framing(format!(
            "Outgoing frame size {} exceeds 1 MiB ({}) limit",
            payload.len(),
            MAX_LOCAL_LINK_FRAME_BYTES
        )));
    }
    let len_le = (payload.len() as u32).to_le_bytes();
    let mut out = Vec::with_capacity(4 + payload.len());
    out.extend_from_slice(&len_le);
    out.extend_from_slice(payload);
    Ok(out)
}

pub fn decode_framed_header_len(header: [u8; 4]) -> Result<usize, LinkError> {
    let len = u32::from_le_bytes(header) as usize;
    if len == 0 {
        return Err(LinkError::Framing(
            "Zero-length frame is invalid".to_string(),
        ));
    }
    if len > MAX_LOCAL_LINK_FRAME_BYTES {
        return Err(LinkError::Framing(format!(
            "Incoming frame length {len} exceeds 1 MiB ({MAX_LOCAL_LINK_FRAME_BYTES}) limit"
        )));
    }
    Ok(len)
}

#[cfg(windows)]
mod win_pipe {
    use super::*;
    use core::ffi::c_void;
    use windows::core::{PCWSTR, PWSTR};
    use windows::Win32::Foundation::{
        CloseHandle, GetLastError, LocalFree, ERROR_BROKEN_PIPE, ERROR_IO_PENDING, ERROR_PIPE_BUSY,
        GENERIC_READ, GENERIC_WRITE, HANDLE, HLOCAL, INVALID_HANDLE_VALUE, WAIT_OBJECT_0,
    };
    use windows::Win32::Security::Authorization::ConvertSidToStringSidW;
    use windows::Win32::Security::{GetTokenInformation, TokenUser, TOKEN_QUERY, TOKEN_USER};
    use windows::Win32::Storage::FileSystem::{
        CreateFileW, ReadFile, WriteFile, FILE_FLAG_OVERLAPPED, OPEN_EXISTING,
    };
    use windows::Win32::System::Pipes::WaitNamedPipeW;
    use windows::Win32::System::RemoteDesktop::ProcessIdToSessionId;
    use windows::Win32::System::Threading::{
        CreateEventW, GetCurrentProcess, GetCurrentProcessId, OpenProcessToken, SetEvent,
        WaitForMultipleObjects, INFINITE,
    };
    use windows::Win32::System::IO::{CancelIoEx, GetOverlappedResult, OVERLAPPED};

    fn wide_to_string(ptr: PWSTR) -> String {
        if ptr.is_null() {
            return String::new();
        }
        unsafe {
            let mut len = 0usize;
            while *ptr.0.add(len) != 0 {
                len += 1;
            }
            String::from_utf16_lossy(core::slice::from_raw_parts(ptr.0, len))
        }
    }

    pub fn current_user_sid() -> Result<String, LinkError> {
        unsafe {
            let mut token = HANDLE::default();
            OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token)
                .map_err(|e| LinkError::Io(format!("OpenProcessToken failed: {e}")))?;

            let mut needed: u32 = 0;
            let _ = GetTokenInformation(token, TokenUser, None, 0, &mut needed);
            if needed == 0 {
                let _ = CloseHandle(token);
                return Err(LinkError::Io(
                    "GetTokenInformation size query returned 0".to_string(),
                ));
            }

            let mut buf = vec![0u8; needed as usize];
            let res = GetTokenInformation(
                token,
                TokenUser,
                Some(buf.as_mut_ptr() as *mut c_void),
                needed,
                &mut needed,
            );
            let _ = CloseHandle(token);
            res.map_err(|e| LinkError::Io(format!("GetTokenInformation failed: {e}")))?;

            let token_user = &*(buf.as_ptr() as *const TOKEN_USER);
            let mut sid_wstr = PWSTR::null();
            ConvertSidToStringSidW(token_user.User.Sid, &mut sid_wstr)
                .map_err(|e| LinkError::Io(format!("ConvertSidToStringSidW failed: {e}")))?;
            let sid = wide_to_string(sid_wstr);
            let _ = LocalFree(Some(HLOCAL(sid_wstr.0 as *mut c_void)));
            Ok(sid)
        }
    }

    pub fn current_session_id() -> Result<u32, LinkError> {
        unsafe {
            let mut sid: u32 = 0;
            ProcessIdToSessionId(GetCurrentProcessId(), &mut sid)
                .map_err(|e| LinkError::Io(format!("ProcessIdToSessionId failed: {e}")))?;
            Ok(sid)
        }
    }

    pub fn canonical_pipe_name() -> Result<String, LinkError> {
        Ok(format!(
            "{}{}-ui",
            crate::LOCAL_LINK_PIPE_PREFIX,
            current_user_sid()?
        ))
    }

    pub fn canonical_telemetry_shm_name() -> Result<String, LinkError> {
        Ok(format!(
            "{}{}",
            crate::TELEMETRY_SHM_PREFIX,
            current_session_id()?
        ))
    }

    struct RawPipeHandle {
        pipe: HANDLE,
        stop_event: HANDLE,
        write_lock: Mutex<()>,
        closed: AtomicBool,
    }

    // SAFETY: HANDLE synchronization is explicit: single reader loop with dedicated read OVERLAPPED,
    // writes serialized by `write_lock` with dedicated write OVERLAPPED, shutdown via `stop_event`.
    unsafe impl Send for RawPipeHandle {}
    unsafe impl Sync for RawPipeHandle {}

    impl Drop for RawPipeHandle {
        fn drop(&mut self) {
            self.signal_close();
            unsafe {
                if self.pipe != INVALID_HANDLE_VALUE && !self.pipe.is_invalid() {
                    let _ = CloseHandle(self.pipe);
                    self.pipe = INVALID_HANDLE_VALUE;
                }
                if !self.stop_event.is_invalid() {
                    let _ = CloseHandle(self.stop_event);
                    self.stop_event = HANDLE::default();
                }
            }
        }
    }

    impl RawPipeHandle {
        fn open(pipe_name: &str, timeout_ms: u32) -> Result<Arc<Self>, LinkError> {
            let wide: Vec<u16> = pipe_name
                .encode_utf16()
                .chain(core::iter::once(0))
                .collect();
            let start = std::time::Instant::now();
            let timeout = Duration::from_millis(timeout_ms as u64);

            loop {
                let handle_res = unsafe {
                    CreateFileW(
                        PCWSTR(wide.as_ptr()),
                        GENERIC_READ.0 | GENERIC_WRITE.0,
                        Default::default(),
                        None,
                        OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED,
                        None,
                    )
                };

                match handle_res {
                    Ok(handle) if handle != INVALID_HANDLE_VALUE && !handle.is_invalid() => {
                        let stop_event =
                            unsafe { CreateEventW(None, true, false, None) }.map_err(|e| {
                                unsafe {
                                    let _ = CloseHandle(handle);
                                }
                                LinkError::Io(format!("CreateEventW failed: {e}"))
                            })?;
                        return Ok(Arc::new(Self {
                            pipe: handle,
                            stop_event,
                            write_lock: Mutex::new(()),
                            closed: AtomicBool::new(false),
                        }));
                    }
                    Ok(_) | Err(_) => {
                        let code = unsafe { GetLastError() };
                        if code == ERROR_PIPE_BUSY && start.elapsed() < timeout {
                            let _ = unsafe { WaitNamedPipeW(PCWSTR(wide.as_ptr()), 50) };
                            continue;
                        }
                        if start.elapsed() < timeout {
                            thread::sleep(Duration::from_millis(10));
                            continue;
                        }
                        return Err(LinkError::Io(format!(
                            "CreateFileW({pipe_name}) failed: Win32 error {}",
                            code.0
                        )));
                    }
                }
            }
        }

        fn signal_close(&self) {
            if !self.closed.swap(true, Ordering::AcqRel) {
                unsafe {
                    if !self.stop_event.is_invalid() {
                        let _ = SetEvent(self.stop_event);
                    }
                    if self.pipe != INVALID_HANDLE_VALUE && !self.pipe.is_invalid() {
                        let _ = CancelIoEx(self.pipe, None);
                    }
                }
            }
        }

        fn read_exact(&self, dst: &mut [u8], timeout_ms: u32) -> Result<(), LinkError> {
            let mut offset = 0usize;
            while offset < dst.len() {
                if self.closed.load(Ordering::Acquire) {
                    return Err(LinkError::Disconnected);
                }

                let ev = unsafe { CreateEventW(None, true, false, None) }
                    .map_err(|e| LinkError::Io(format!("CreateEventW(read) failed: {e}")))?;

                let mut ov = OVERLAPPED {
                    hEvent: ev,
                    ..Default::default()
                };
                let mut got: u32 = 0;

                let res = unsafe {
                    ReadFile(
                        self.pipe,
                        Some(&mut dst[offset..]),
                        Some(&mut got),
                        Some(&mut ov),
                    )
                };

                match res {
                    Ok(()) => {
                        unsafe {
                            let _ = CloseHandle(ev);
                        }
                        if got == 0 {
                            return Err(LinkError::Disconnected);
                        }
                        offset += got as usize;
                    }
                    Err(_) => {
                        let code = unsafe { GetLastError() };
                        if code != ERROR_IO_PENDING {
                            unsafe {
                                let _ = CloseHandle(ev);
                            }
                            if code == ERROR_BROKEN_PIPE {
                                return Err(LinkError::Disconnected);
                            }
                            return Err(LinkError::Io(format!(
                                "ReadFile failed: Win32 {}",
                                code.0
                            )));
                        }

                        let handles = [self.stop_event, ev];
                        let wr = unsafe { WaitForMultipleObjects(&handles, false, timeout_ms) };
                        if wr == WAIT_OBJECT_0 {
                            unsafe {
                                let _ = CancelIoEx(self.pipe, Some(&ov));
                                let mut dummy = 0u32;
                                let _ = GetOverlappedResult(self.pipe, &ov, &mut dummy, false);
                                let _ = CloseHandle(ev);
                            }
                            return Err(LinkError::Disconnected);
                        }
                        if wr.0 == WAIT_OBJECT_0.0 + 1 {
                            let ov_res =
                                unsafe { GetOverlappedResult(self.pipe, &ov, &mut got, false) };
                            unsafe {
                                let _ = CloseHandle(ev);
                            }
                            if ov_res.is_err() || got == 0 {
                                return Err(LinkError::Disconnected);
                            }
                            offset += got as usize;
                        } else {
                            unsafe {
                                let _ = CancelIoEx(self.pipe, Some(&ov));
                                let mut dummy = 0u32;
                                let _ = GetOverlappedResult(self.pipe, &ov, &mut dummy, false);
                                let _ = CloseHandle(ev);
                            }
                            return Err(LinkError::Timeout(
                                "Named pipe read timed out".to_string(),
                            ));
                        }
                    }
                }
            }
            Ok(())
        }

        fn write_all(&self, src: &[u8]) -> Result<(), LinkError> {
            let _guard = self
                .write_lock
                .lock()
                .map_err(|_| LinkError::Io("Write lock poisoned".to_string()))?;

            let mut offset = 0usize;
            while offset < src.len() {
                if self.closed.load(Ordering::Acquire) {
                    return Err(LinkError::Disconnected);
                }

                let ev = unsafe { CreateEventW(None, true, false, None) }
                    .map_err(|e| LinkError::Io(format!("CreateEventW(write) failed: {e}")))?;

                let mut ov = OVERLAPPED {
                    hEvent: ev,
                    ..Default::default()
                };
                let mut written: u32 = 0;

                let res = unsafe {
                    WriteFile(
                        self.pipe,
                        Some(&src[offset..]),
                        Some(&mut written),
                        Some(&mut ov),
                    )
                };

                match res {
                    Ok(()) => {
                        unsafe {
                            let _ = CloseHandle(ev);
                        }
                        if written == 0 {
                            return Err(LinkError::Disconnected);
                        }
                        offset += written as usize;
                    }
                    Err(_) => {
                        let code = unsafe { GetLastError() };
                        if code != ERROR_IO_PENDING {
                            unsafe {
                                let _ = CloseHandle(ev);
                            }
                            return Err(LinkError::Io(format!(
                                "WriteFile failed: Win32 {}",
                                code.0
                            )));
                        }

                        let handles = [self.stop_event, ev];
                        let wr = unsafe { WaitForMultipleObjects(&handles, false, 5000) };
                        if wr.0 == WAIT_OBJECT_0.0 + 1 {
                            let ov_res =
                                unsafe { GetOverlappedResult(self.pipe, &ov, &mut written, false) };
                            unsafe {
                                let _ = CloseHandle(ev);
                            }
                            if ov_res.is_err() || written == 0 {
                                return Err(LinkError::Disconnected);
                            }
                            offset += written as usize;
                        } else {
                            unsafe {
                                let _ = CancelIoEx(self.pipe, Some(&ov));
                                let mut dummy = 0u32;
                                let _ = GetOverlappedResult(self.pipe, &ov, &mut dummy, false);
                                let _ = CloseHandle(ev);
                            }
                            return Err(LinkError::Timeout(
                                "Named pipe write timed out".to_string(),
                            ));
                        }
                    }
                }
            }
            Ok(())
        }

        fn read_json(&self, timeout_ms: u32) -> Result<serde_json::Value, LinkError> {
            let mut hdr = [0u8; 4];
            self.read_exact(&mut hdr, timeout_ms)?;
            let len = decode_framed_header_len(hdr)?;
            let mut body = vec![0u8; len];
            self.read_exact(&mut body, timeout_ms)?;
            let text = std::str::from_utf8(&body)
                .map_err(|e| LinkError::Framing(format!("Invalid UTF-8 payload: {e}")))?;
            serde_json::from_str(text)
                .map_err(|e| LinkError::Framing(format!("Invalid JSON payload: {e}")))
        }

        fn write_json_str(&self, json_text: &str) -> Result<(), LinkError> {
            let framed = encode_framed_json(json_text)?;
            self.write_all(&framed)
        }
    }

    /// Low-level framed JSON pipe client useful for protocol handshake and negative framing tests.
    pub struct RawLocalPipe {
        handle: Arc<RawPipeHandle>,
    }

    impl RawLocalPipe {
        pub fn connect(pipe_name: &str, timeout: Duration) -> Result<Self, LinkError> {
            let ms = timeout.as_millis().min(u32::MAX as u128) as u32;
            Ok(Self {
                handle: RawPipeHandle::open(pipe_name, ms)?,
            })
        }

        pub fn send_value(&self, val: &serde_json::Value) -> Result<(), LinkError> {
            let text = serde_json::to_string(val)
                .map_err(|e| LinkError::Framing(format!("JSON serialize failed: {e}")))?;
            self.handle.write_json_str(&text)
        }

        pub fn send_raw_length_and_body(
            &self,
            declared_len: u32,
            body: &[u8],
        ) -> Result<(), LinkError> {
            let mut bytes = Vec::with_capacity(4 + body.len());
            bytes.extend_from_slice(&declared_len.to_le_bytes());
            bytes.extend_from_slice(body);
            self.handle.write_all(&bytes)
        }

        pub fn recv_value(&self, timeout: Duration) -> Result<serde_json::Value, LinkError> {
            let ms = timeout.as_millis().min(u32::MAX as u128) as u32;
            self.handle.read_json(ms)
        }
    }

    fn parse_protocol_error(val: &serde_json::Value) -> Option<LinkError> {
        if val.get("type").and_then(|v| v.as_str()) == Some("error") {
            let code = val
                .pointer("/error/code")
                .or_else(|| val.get("code"))
                .and_then(|v| v.as_i64())
                .unwrap_or(5000) as i32;
            let message = val
                .pointer("/error/message")
                .or_else(|| val.get("message"))
                .and_then(|v| v.as_str())
                .unwrap_or("Unknown error")
                .to_string();
            return Some(LinkError::Protocol { code, message });
        }
        None
    }

    /// Authenticated local UI link session with background event pump and low-latency command dispatch.
    pub struct LocalLinkClient {
        pipe: Arc<RawPipeHandle>,
        welcome: serde_json::Value,
        initial_sync: serde_json::Value,
        connected: Arc<AtomicBool>,
        next_seq: AtomicU64,
        pending: Arc<Mutex<HashMap<u64, mpsc::Sender<serde_json::Value>>>>,
        events_rx: Mutex<mpsc::Receiver<serde_json::Value>>,
        reader_thread: Option<JoinHandle<()>>,
    }

    impl LocalLinkClient {
        pub fn connect(pipe_name: &str, hello: &LocalHelloMessage) -> Result<Self, LinkError> {
            let pipe = RawPipeHandle::open(pipe_name, 3000)?;
            let hello_json = serde_json::to_string(hello)
                .map_err(|e| LinkError::Framing(format!("Serialize hello failed: {e}")))?;
            pipe.write_json_str(&hello_json)?;

            let first = pipe.read_json(5000)?;
            if let Some(err) = parse_protocol_error(&first) {
                pipe.signal_close();
                return Err(err);
            }
            if first.get("type").and_then(|v| v.as_str()) != Some("welcome") {
                pipe.signal_close();
                return Err(LinkError::Framing(format!(
                    "Expected welcome frame, got {}",
                    first
                        .get("type")
                        .and_then(|v| v.as_str())
                        .unwrap_or("<missing>")
                )));
            }

            let second = pipe.read_json(5000)?;
            if let Some(err) = parse_protocol_error(&second) {
                pipe.signal_close();
                return Err(err);
            }

            let pending: Arc<Mutex<HashMap<u64, mpsc::Sender<serde_json::Value>>>> =
                Arc::new(Mutex::new(HashMap::new()));
            let (events_tx, events_rx) = mpsc::channel();

            let pipe_bg = Arc::clone(&pipe);
            let pending_bg = Arc::clone(&pending);
            let connected = Arc::new(AtomicBool::new(true));
            let connected_bg = Arc::clone(&connected);
            let reader_thread = thread::spawn(move || {
                while let Ok(msg) = pipe_bg.read_json(INFINITE) {
                    let ty = msg.get("type").and_then(|v| v.as_str()).unwrap_or("");
                    if ty == "response" || ty == "error" {
                        if let Some(seq) = msg.get("seq").and_then(|v| v.as_u64()) {
                            if let Ok(mut map) = pending_bg.lock() {
                                if let Some(tx) = map.remove(&seq) {
                                    let _ = tx.send(msg);
                                    continue;
                                }
                            }
                        }
                    }
                    let _ = events_tx.send(msg);
                }
                connected_bg.store(false, Ordering::Release);
            });

            Ok(Self {
                pipe,
                welcome: first,
                initial_sync: second,
                connected,
                next_seq: AtomicU64::new(1),
                pending,
                events_rx: Mutex::new(events_rx),
                reader_thread: Some(reader_thread),
            })
        }

        pub fn connect_canonical(build_id: &str) -> Result<Self, LinkError> {
            let pipe_name = canonical_pipe_name()?;
            let hello = LocalHelloMessage::new(build_id);
            Self::connect(&pipe_name, &hello)
        }

        pub fn welcome(&self) -> &serde_json::Value {
            &self.welcome
        }

        pub fn initial_sync(&self) -> &serde_json::Value {
            &self.initial_sync
        }

        pub fn is_connected(&self) -> bool {
            self.connected.load(Ordering::Acquire)
        }

        pub fn send_command(
            &self,
            method: &str,
            params: serde_json::Value,
            timeout: Duration,
        ) -> Result<serde_json::Value, LinkError> {
            let seq = self.next_seq.fetch_add(1, Ordering::Relaxed);
            let env = PipeCommandEnvelope::new(seq, method, params);
            let text = serde_json::to_string(&env)
                .map_err(|e| LinkError::Framing(format!("Serialize command failed: {e}")))?;

            let (tx, rx) = mpsc::channel();
            {
                let mut map = self
                    .pending
                    .lock()
                    .map_err(|_| LinkError::Io("Pending map poisoned".to_string()))?;
                map.insert(seq, tx);
            }

            if let Err(e) = self.pipe.write_json_str(&text) {
                if let Ok(mut map) = self.pending.lock() {
                    map.remove(&seq);
                }
                return Err(e);
            }

            let resp = rx.recv_timeout(timeout).map_err(|_| {
                if let Ok(mut map) = self.pending.lock() {
                    map.remove(&seq);
                }
                LinkError::Timeout(format!("Command '{method}' seq={seq} timed out"))
            })?;

            if let Some(err) = parse_protocol_error(&resp) {
                return Err(err);
            }
            if resp.get("ok").and_then(|v| v.as_bool()) == Some(false) {
                let code = resp
                    .pointer("/error/code")
                    .or_else(|| resp.get("code"))
                    .and_then(|v| v.as_i64())
                    .unwrap_or(5000) as i32;
                let message = resp
                    .pointer("/error/message")
                    .or_else(|| resp.get("message"))
                    .and_then(|v| v.as_str())
                    .unwrap_or("Command failed")
                    .to_string();
                return Err(LinkError::Protocol { code, message });
            }

            Ok(resp)
        }

        pub fn fetch_telemetry_map(&self) -> Result<TelemetryMapInfo, LinkError> {
            let resp = self.send_command(
                "telemetry.map",
                serde_json::json!({}),
                Duration::from_secs(2),
            )?;
            let data = resp
                .get("result")
                .or_else(|| resp.get("data"))
                .cloned()
                .ok_or_else(|| {
                    LinkError::Telemetry(
                        "Missing result field in telemetry.map response".to_string(),
                    )
                })?;
            let info: TelemetryMapInfo = serde_json::from_value(data)
                .map_err(|e| LinkError::Telemetry(format!("Invalid telemetry.map payload: {e}")))?;
            if info.version != DSD_TELEMETRY_SHM_VERSION {
                return Err(LinkError::Telemetry(format!(
                    "Unsupported telemetry SHM version {} (expected {})",
                    info.version, DSD_TELEMETRY_SHM_VERSION
                )));
            }
            Ok(info)
        }

        pub fn open_telemetry_reader(&self) -> Result<TelemetryShmReader, LinkError> {
            let info = self.fetch_telemetry_map()?;
            TelemetryShmReader::open(&info.name)
        }

        pub fn get_ui_layout(&self) -> Result<serde_json::Value, LinkError> {
            let resp = self.send_command(
                "ui.layout.get",
                serde_json::json!({}),
                Duration::from_secs(2),
            )?;
            Ok(resp
                .pointer("/result/layout")
                .or_else(|| resp.pointer("/data/layout"))
                .cloned()
                .unwrap_or_else(|| serde_json::json!({})))
        }

        pub fn set_ui_layout(
            &self,
            layout: serde_json::Value,
        ) -> Result<serde_json::Value, LinkError> {
            let resp = self.send_command(
                "ui.layout.set",
                serde_json::json!({ "layout": layout }),
                Duration::from_secs(2),
            )?;
            Ok(resp
                .pointer("/result/layout")
                .or_else(|| resp.pointer("/data/layout"))
                .cloned()
                .unwrap_or_else(|| serde_json::json!({})))
        }

        pub fn engine_quit(&self) -> Result<(), LinkError> {
            let _ =
                self.send_command("engine.quit", serde_json::json!({}), Duration::from_secs(2))?;
            Ok(())
        }

        pub fn subscribe(&self, topics: &[&str]) -> Result<(), LinkError> {
            let filtered: Vec<&&str> = topics.iter().filter(|&&t| t != "meter").collect();
            let frame = serde_json::json!({
                "type": "subscribe",
                "topics": filtered,
            });
            let text = serde_json::to_string(&frame)
                .map_err(|e| LinkError::Framing(format!("Serialize subscribe failed: {e}")))?;
            self.pipe.write_json_str(&text)
        }

        pub fn try_recv_event(&self) -> Option<serde_json::Value> {
            self.events_rx.lock().ok()?.try_recv().ok()
        }

        pub fn recv_event_timeout(&self, timeout: Duration) -> Option<serde_json::Value> {
            self.events_rx.lock().ok()?.recv_timeout(timeout).ok()
        }

        pub fn disconnect(self) {
            // Drop cleanly executes shutdown + reader_thread join.
        }
    }

    impl Drop for LocalLinkClient {
        fn drop(&mut self) {
            let goodbye = serde_json::json!({ "type": "goodbye", "reason": "ui_disconnect" });
            if let Ok(text) = serde_json::to_string(&goodbye) {
                let _ = self.pipe.write_json_str(&text);
            }
            self.pipe.signal_close();
            if let Some(handle) = self.reader_thread.take() {
                let _ = handle.join();
            }
        }
    }
}

#[cfg(windows)]
pub use win_pipe::{
    canonical_pipe_name, canonical_telemetry_shm_name, current_session_id, current_user_sid,
    LocalLinkClient, RawLocalPipe,
};
