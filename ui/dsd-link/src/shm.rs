use crate::error::LinkError;
use core::mem::size_of;
use core::ptr;
use core::sync::atomic::{fence, AtomicU64, Ordering};

pub mod bindings {
    #![allow(
        non_snake_case,
        non_camel_case_types,
        non_upper_case_globals,
        dead_code
    )]
    include!(concat!(env!("OUT_DIR"), "/telemetry_shm_bindings.rs"));
}

pub use bindings::{
    TelemetryHeader, TelemetryLoudnessSlot, TelemetryMeterSlot, TelemetryShmBlock,
    DSD_TELEMETRY_CLIP_POST, DSD_TELEMETRY_CLIP_PRE, DSD_TELEMETRY_FLAG_AUDIO_ACTIVE,
    DSD_TELEMETRY_FLAG_REMOTE_SERVER, DSD_TELEMETRY_FLAG_V2_GRAPH, DSD_TELEMETRY_LIMITER_ACT,
    DSD_TELEMETRY_MAGIC, DSD_TELEMETRY_MAX_BUSES, DSD_TELEMETRY_MAX_CHANNELS,
    DSD_TELEMETRY_MAX_LOUDNESS, DSD_TELEMETRY_MAX_OUTPUTS, DSD_TELEMETRY_PROTOCOL_VERSION,
    DSD_TELEMETRY_SHM_VERSION,
};

/// Result of a torn-free seqlock telemetry snapshot read.
#[derive(Debug, Clone, PartialEq)]
pub struct TelemetrySnapshot {
    pub block: TelemetryShmBlock,
    pub sequence: u64,
    pub retries: u64,
}

/// Performs a single lock-free seqlock snapshot read from a raw `TelemetryShmBlock` pointer.
///
/// Retries whenever the sequence number is odd (writer active) or changes between the opening
/// and closing sequence reads (writer overlapped the read).
///
/// # Safety
/// `block_ptr` must be non-null, properly aligned for `TelemetryShmBlock`, and remain mapped
/// for the duration of the call.
pub unsafe fn read_seqlock_block(
    block_ptr: *const TelemetryShmBlock,
    max_retries: usize,
    total_torn_retries: &AtomicU64,
) -> Result<TelemetrySnapshot, LinkError> {
    if block_ptr.is_null() {
        return Err(LinkError::Telemetry(
            "Null telemetry block pointer".to_string(),
        ));
    }

    let mut local_retries: u64 = 0;

    for _ in 0..max_retries {
        let seq_ptr = unsafe { ptr::addr_of!((*block_ptr).header.sequence) };
        let seq1 = unsafe { ptr::read_volatile(seq_ptr) };
        fence(Ordering::Acquire);

        if (seq1 & 1) != 0 {
            local_retries += 1;
            total_torn_retries.fetch_add(1, Ordering::Relaxed);
            core::hint::spin_loop();
            continue;
        }

        let copy = unsafe { ptr::read_volatile(block_ptr) };
        fence(Ordering::Acquire);

        let seq2 = unsafe { ptr::read_volatile(seq_ptr) };
        if seq1 != seq2 {
            local_retries += 1;
            total_torn_retries.fetch_add(1, Ordering::Relaxed);
            core::hint::spin_loop();
            continue;
        }

        if copy.header.magic != DSD_TELEMETRY_MAGIC {
            return Err(LinkError::Telemetry(format!(
                "Invalid telemetry magic 0x{:08X} (expected 0x{:08X})",
                copy.header.magic, DSD_TELEMETRY_MAGIC
            )));
        }
        if copy.header.version != DSD_TELEMETRY_SHM_VERSION {
            return Err(LinkError::Telemetry(format!(
                "Unsupported telemetry version {} (expected {})",
                copy.header.version, DSD_TELEMETRY_SHM_VERSION
            )));
        }
        if copy.header.structSize as usize != size_of::<TelemetryShmBlock>() {
            return Err(LinkError::Telemetry(format!(
                "Telemetry struct size mismatch {} (expected {})",
                copy.header.structSize,
                size_of::<TelemetryShmBlock>()
            )));
        }

        return Ok(TelemetrySnapshot {
            block: copy,
            sequence: seq1,
            retries: local_retries,
        });
    }

    Err(LinkError::Telemetry(format!(
        "Exceeded maximum seqlock retries ({max_retries})"
    )))
}

#[cfg(windows)]
mod win_shm {
    use super::*;
    use core::ffi::c_void;
    use windows::core::PCWSTR;
    use windows::Win32::Foundation::{CloseHandle, GetLastError, HANDLE};
    use windows::Win32::System::Memory::{
        MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP_READ, MEMORY_MAPPED_VIEW_ADDRESS,
    };

    /// Read-only shared-memory reader for engine telemetry (`Local\DSDMixer-telemetry-<sessionId>`).
    pub struct TelemetryShmReader {
        mapping_handle: HANDLE,
        view_addr: MEMORY_MAPPED_VIEW_ADDRESS,
        shm_name: String,
        torn_retries: AtomicU64,
    }

    // SAFETY: The mapped read-only shared memory address remains valid until Drop unmaps it,
    // and all reads go through volatile + Acquire fences in `read_seqlock_block`.
    unsafe impl Send for TelemetryShmReader {}
    unsafe impl Sync for TelemetryShmReader {}

    impl TelemetryShmReader {
        pub fn open(shm_name: &str) -> Result<Self, LinkError> {
            let wide: Vec<u16> = shm_name.encode_utf16().chain(core::iter::once(0)).collect();
            let handle = unsafe { OpenFileMappingW(FILE_MAP_READ.0, false, PCWSTR(wide.as_ptr())) }
                .map_err(|e| {
                    LinkError::Telemetry(format!("OpenFileMappingW({shm_name}) failed: {e}"))
                })?;

            let view_addr = unsafe {
                MapViewOfFile(handle, FILE_MAP_READ, 0, 0, size_of::<TelemetryShmBlock>())
            };
            if view_addr.Value.is_null() {
                let err = unsafe { GetLastError() };
                unsafe {
                    let _ = CloseHandle(handle);
                }
                return Err(LinkError::Telemetry(format!(
                    "MapViewOfFile({shm_name}) failed: Win32 error {}",
                    err.0
                )));
            }

            Ok(Self {
                mapping_handle: handle,
                view_addr,
                shm_name: shm_name.to_string(),
                torn_retries: AtomicU64::new(0),
            })
        }

        pub fn shm_name(&self) -> &str {
            &self.shm_name
        }

        pub fn total_torn_retries(&self) -> u64 {
            self.torn_retries.load(Ordering::Relaxed)
        }

        pub fn read_latest(&self) -> Result<TelemetrySnapshot, LinkError> {
            let ptr = self.view_addr.Value as *const TelemetryShmBlock;
            unsafe { read_seqlock_block(ptr, 2048, &self.torn_retries) }
        }
    }

    impl Drop for TelemetryShmReader {
        fn drop(&mut self) {
            unsafe {
                if !self.view_addr.Value.is_null() {
                    let _ = UnmapViewOfFile(self.view_addr);
                    self.view_addr = MEMORY_MAPPED_VIEW_ADDRESS {
                        Value: ptr::null_mut::<c_void>(),
                    };
                }
                if !self.mapping_handle.is_invalid() {
                    let _ = CloseHandle(self.mapping_handle);
                    self.mapping_handle = HANDLE::default();
                }
            }
        }
    }
}

#[cfg(windows)]
pub use win_shm::TelemetryShmReader;
