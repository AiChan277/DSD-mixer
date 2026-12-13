use std::fmt;

/// Errors returned by local named-pipe control and shared-memory telemetry transport.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum LinkError {
    /// OS / Win32 I/O or handle failure.
    Io(String),
    /// Frame exceeds the 1 MiB limit, is zero-length, or contains invalid JSON/UTF-8.
    Framing(String),
    /// Protocol-level rejection from the engine (e.g. 4031 UI already connected, 4032 version mismatch).
    Protocol { code: i32, message: String },
    /// Shared-memory telemetry validation error (wrong magic, version mismatch, size mismatch, or torn retry limit).
    Telemetry(String),
    /// Operation timed out waiting on the pipe or command reply.
    Timeout(String),
    /// Peer closed the pipe cleanly.
    Disconnected,
}

impl fmt::Display for LinkError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Io(msg) => write!(f, "I/O error: {msg}"),
            Self::Framing(msg) => write!(f, "Framing error: {msg}"),
            Self::Protocol { code, message } => write!(f, "Protocol error {code}: {message}"),
            Self::Telemetry(msg) => write!(f, "Telemetry error: {msg}"),
            Self::Timeout(msg) => write!(f, "Timeout: {msg}"),
            Self::Disconnected => write!(f, "Disconnected from engine pipe"),
        }
    }
}

impl std::error::Error for LinkError {}
