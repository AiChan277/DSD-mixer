use dsd_tokens::shell;

#[cfg(windows)]
mod imp {
    use super::*;
    use std::sync::atomic::{AtomicBool, Ordering};
    use windows::core::BOOL;
    use windows::Win32::Foundation::{COLORREF, HWND, LPARAM};
    use windows::Win32::Graphics::Dwm::{
        DwmSetWindowAttribute, DWMWA_BORDER_COLOR, DWMWA_CAPTION_COLOR, DWMWA_TEXT_COLOR,
        DWMWA_USE_IMMERSIVE_DARK_MODE,
    };
    use windows::Win32::System::Threading::GetCurrentProcessId;
    use windows::Win32::UI::HiDpi::{
        AreDpiAwarenessContextsEqual, GetThreadDpiAwarenessContext, SetProcessDpiAwarenessContext,
        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2,
    };
    use windows::Win32::UI::WindowsAndMessaging::{
        EnumWindows, GetWindowThreadProcessId, IsWindowVisible,
    };

    static DPI_INITIALIZED: AtomicBool = AtomicBool::new(false);

    fn token_to_colorref(c: dsd_tokens::RgbaColor) -> COLORREF {
        COLORREF(((c.b as u32) << 16) | ((c.g as u32) << 8) | (c.r as u32))
    }

    pub fn enable_per_monitor_dpi_v2() -> bool {
        unsafe {
            if !DPI_INITIALIZED.swap(true, Ordering::SeqCst) {
                let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            }
            let current = GetThreadDpiAwarenessContext();
            AreDpiAwarenessContextsEqual(current, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)
                .as_bool()
        }
    }

    pub fn apply_dark_title_bar(hwnd_raw: isize) -> bool {
        if hwnd_raw == 0 {
            return false;
        }
        let hwnd = HWND(hwnd_raw as *mut core::ffi::c_void);
        let dark: i32 = 1;
        let caption_col = token_to_colorref(shell::BG_PANEL);
        let text_col = token_to_colorref(shell::TEXT_PRIMARY);
        let border_col = token_to_colorref(shell::LINE);

        unsafe {
            let r1 = DwmSetWindowAttribute(
                hwnd,
                DWMWA_USE_IMMERSIVE_DARK_MODE,
                (&dark as *const i32).cast(),
                core::mem::size_of::<i32>() as u32,
            );
            let _ = DwmSetWindowAttribute(
                hwnd,
                DWMWA_CAPTION_COLOR,
                (&caption_col as *const COLORREF).cast(),
                core::mem::size_of::<COLORREF>() as u32,
            );
            let _ = DwmSetWindowAttribute(
                hwnd,
                DWMWA_TEXT_COLOR,
                (&text_col as *const COLORREF).cast(),
                core::mem::size_of::<COLORREF>() as u32,
            );
            let _ = DwmSetWindowAttribute(
                hwnd,
                DWMWA_BORDER_COLOR,
                (&border_col as *const COLORREF).cast(),
                core::mem::size_of::<COLORREF>() as u32,
            );
            r1.is_ok()
        }
    }

    pub fn apply_dark_title_bar_to_process_windows() -> usize {
        struct EnumCtx {
            pid: u32,
            styled: usize,
        }

        unsafe extern "system" fn enum_cb(hwnd: HWND, lparam: LPARAM) -> BOOL {
            let ctx = &mut *(lparam.0 as *mut EnumCtx);
            let mut win_pid: u32 = 0;
            GetWindowThreadProcessId(hwnd, Some(&mut win_pid));
            if win_pid == ctx.pid
                && IsWindowVisible(hwnd).as_bool()
                && apply_dark_title_bar(hwnd.0 as isize)
            {
                ctx.styled += 1;
            }
            BOOL(1)
        }

        let mut ctx = EnumCtx {
            pid: unsafe { GetCurrentProcessId() },
            styled: 0,
        };
        unsafe {
            let _ = EnumWindows(Some(enum_cb), LPARAM((&mut ctx as *mut EnumCtx) as isize));
        }
        ctx.styled
    }
}

#[cfg(not(windows))]
mod imp {
    pub fn enable_per_monitor_dpi_v2() -> bool {
        true
    }
    pub fn apply_dark_title_bar(_hwnd_raw: isize) -> bool {
        true
    }
    pub fn apply_dark_title_bar_to_process_windows() -> usize {
        0
    }
}

pub use imp::{
    apply_dark_title_bar, apply_dark_title_bar_to_process_windows, enable_per_monitor_dpi_v2,
};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn per_monitor_dpi_v2_enables_cleanly() {
        assert!(enable_per_monitor_dpi_v2());
    }
}
