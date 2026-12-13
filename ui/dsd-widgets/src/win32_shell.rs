use dsd_tokens::shell;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct WorkAreaRect {
    pub left: i32,
    pub top: i32,
    pub right: i32,
    pub bottom: i32,
}

/// Clamps any floating/detached window bounds to the monitor work area (`rcWork`) so
/// the title bar never renders above the top edge of the screen (`H5` / `SPEC_UI_REWORK 5`).
pub fn clamp_rect_to_work_area(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    work: WorkAreaRect,
) -> (i32, i32, i32, i32) {
    let work_w = (work.right - work.left).max(320);
    let work_h = (work.bottom - work.top).max(240);
    let cw = w.clamp(240, work_w);
    let ch = h.clamp(180, work_h);
    let cx = x.clamp(work.left, (work.right - cw).max(work.left));
    let cy = y.clamp(work.top, (work.bottom - ch).max(work.top));
    (cx, cy, cw, ch)
}

#[cfg(windows)]
mod imp {
    use super::*;
    use std::sync::atomic::{AtomicBool, Ordering};
    use windows::core::BOOL;
    use windows::Win32::Foundation::{COLORREF, HWND, LPARAM, RECT};
    use windows::Win32::Graphics::Dwm::{
        DwmSetWindowAttribute, DWMWA_BORDER_COLOR, DWMWA_CAPTION_COLOR, DWMWA_TEXT_COLOR,
        DWMWA_USE_IMMERSIVE_DARK_MODE,
    };
    use windows::Win32::Graphics::Gdi::{
        GetMonitorInfoW, MonitorFromRect, MONITORINFO, MONITOR_DEFAULTTONEAREST,
    };
    use windows::Win32::System::Threading::GetCurrentProcessId;
    use windows::Win32::UI::HiDpi::{
        AreDpiAwarenessContextsEqual, GetThreadDpiAwarenessContext, SetProcessDpiAwarenessContext,
        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2,
    };
    use windows::Win32::UI::WindowsAndMessaging::{
        EnumWindows, GetWindow, GetWindowThreadProcessId, IsWindowVisible, GW_OWNER,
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

    pub fn clamp_window_to_monitor_work_area(
        x: i32,
        y: i32,
        w: u32,
        h: u32,
    ) -> (i32, i32, u32, u32) {
        let mut req = RECT {
            left: x,
            top: y,
            right: x.saturating_add(w as i32),
            bottom: y.saturating_add(h as i32),
        };
        let work = unsafe {
            let mon = MonitorFromRect(&mut req as *const RECT, MONITOR_DEFAULTTONEAREST);
            let mut mi = MONITORINFO {
                cbSize: core::mem::size_of::<MONITORINFO>() as u32,
                rcMonitor: RECT::default(),
                rcWork: RECT::default(),
                dwFlags: 0,
            };
            if GetMonitorInfoW(mon, &mut mi).as_bool() {
                WorkAreaRect {
                    left: mi.rcWork.left,
                    top: mi.rcWork.top,
                    right: mi.rcWork.right,
                    bottom: mi.rcWork.bottom,
                }
            } else {
                WorkAreaRect {
                    left: 0,
                    top: 0,
                    right: 1920,
                    bottom: 1040,
                }
            }
        };
        let (cx, cy, cw, ch) = clamp_rect_to_work_area(x, y, w as i32, h as i32, work);
        (cx, cy, cw as u32, ch as u32)
    }

    pub fn primary_process_window_hwnd() -> isize {
        struct PickCtx {
            pid: u32,
            unowned: isize,
            fallback: isize,
        }

        unsafe extern "system" fn enum_cb(hwnd: HWND, lparam: LPARAM) -> BOOL {
            let ctx = &mut *(lparam.0 as *mut PickCtx);
            let mut win_pid: u32 = 0;
            GetWindowThreadProcessId(hwnd, Some(&mut win_pid));
            if win_pid == ctx.pid && IsWindowVisible(hwnd).as_bool() {
                if ctx.fallback == 0 {
                    ctx.fallback = hwnd.0 as isize;
                }
                let owner = GetWindow(hwnd, GW_OWNER).unwrap_or_default();
                if owner.0.is_null() && ctx.unowned == 0 {
                    ctx.unowned = hwnd.0 as isize;
                    return BOOL(0);
                }
            }
            BOOL(1)
        }

        let mut ctx = PickCtx {
            pid: unsafe { GetCurrentProcessId() },
            unowned: 0,
            fallback: 0,
        };
        unsafe {
            let _ = EnumWindows(Some(enum_cb), LPARAM((&mut ctx as *mut PickCtx) as isize));
        }
        if ctx.unowned != 0 {
            ctx.unowned
        } else {
            ctx.fallback
        }
    }
}

#[cfg(not(windows))]
mod imp {
    use super::*;
    pub fn enable_per_monitor_dpi_v2() -> bool {
        true
    }
    pub fn apply_dark_title_bar(_hwnd_raw: isize) -> bool {
        true
    }
    pub fn apply_dark_title_bar_to_process_windows() -> usize {
        0
    }
    pub fn clamp_window_to_monitor_work_area(
        x: i32,
        y: i32,
        w: u32,
        h: u32,
    ) -> (i32, i32, u32, u32) {
        let work = WorkAreaRect {
            left: 0,
            top: 0,
            right: 1920,
            bottom: 1040,
        };
        let (cx, cy, cw, ch) = clamp_rect_to_work_area(x, y, w as i32, h as i32, work);
        (cx, cy, cw as u32, ch as u32)
    }
    pub fn primary_process_window_hwnd() -> isize {
        0
    }
}

pub use imp::{
    apply_dark_title_bar, apply_dark_title_bar_to_process_windows,
    clamp_window_to_monitor_work_area, enable_per_monitor_dpi_v2, primary_process_window_hwnd,
};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn per_monitor_dpi_v2_enables_cleanly() {
        assert!(enable_per_monitor_dpi_v2());
    }

    #[test]
    fn work_area_clamping_prevents_titlebar_offscreen_h5() {
        let work = WorkAreaRect {
            left: 0,
            top: 40,
            right: 1920,
            bottom: 1080,
        };
        let (cx, cy, cw, ch) = clamp_rect_to_work_area(-100, -80, 620, 740, work);
        assert_eq!((cx, cy, cw, ch), (0, 40, 620, 740));

        let (ox, oy, ow, oh) = clamp_rect_to_work_area(1700, 900, 3000, 2000, work);
        assert_eq!(ow, 1920);
        assert_eq!(oh, 1040);
        assert_eq!(ox, 0);
        assert_eq!(oy, 40);

        let (_, my, _, _) = clamp_window_to_monitor_work_area(100, -250, 520, 640);
        assert!(my >= 0, "titlebar y={my} must stay inside work area");
    }
}
