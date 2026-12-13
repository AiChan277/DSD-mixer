use crate::{register_embedded_fonts, to_vizia_color};
use dsd_tokens::shell;
use image::{ImageFormat, RgbaImage};
use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;
use std::time::Instant;
use vizia::backend::BackendContext;
use vizia::events::EventManager;
use vizia::prelude::*;
use vizia::vg::{AlphaType, ColorType, ImageInfo};

#[derive(Clone, Debug)]
pub struct SnapshotResult {
    pub width_px: u32,
    pub height_px: u32,
    pub render_ms: f64,
    pub encode_ms: f64,
}

#[derive(Clone, Copy)]
struct ShutdownMsg;

pub fn render_offscreen_snapshot_png<F>(
    path: &Path,
    logical_width: u32,
    logical_height: u32,
    scale: f64,
    build_ui: F,
) -> Result<SnapshotResult, String>
where
    F: FnOnce(&mut Context),
{
    let phys_w = ((logical_width as f64) * scale).round().max(1.0) as i32;
    let phys_h = ((logical_height as f64) * scale).round().max(1.0) as i32;

    let mut cx = Context::new();
    let mut backend = BackendContext::new(Context::default());
    std::mem::swap(backend.context(), &mut cx);
    backend.context().add_built_in_translations();
    register_embedded_fonts(backend.context());

    backend
        .context()
        .windows
        .insert(Entity::root(), WindowState::default());
    backend.set_scale_factor(scale);
    backend.set_window_size(Entity::root(), phys_w as f32, phys_h as f32);

    build_ui(backend.context());
    backend.context().add_built_in_styles();
    backend.renegotiate_language();

    let mut event_manager = EventManager::new();
    for _ in 0..3 {
        event_manager.flush_events(backend.context(), |_| {});
        backend.process_style_updates();
        backend.process_animations();
        backend.process_visual_updates();
    }

    let mut surface = vizia::vg::surfaces::raster_n32_premul((phys_w, phys_h))
        .ok_or_else(|| "failed to allocate raster Skia surface".to_string())?;
    let mut dirty_surface = vizia::vg::surfaces::raster_n32_premul((phys_w, phys_h))
        .ok_or_else(|| "failed to allocate dirty Skia surface".to_string())?;

    surface.canvas().clear(crate::to_skia_color(shell::BG_BASE));

    let t_render_start = Instant::now();
    backend.draw(Entity::root(), &mut surface, &mut dirty_surface);
    let render_ms = t_render_start.elapsed().as_secs_f64() * 1000.0;

    let t_encode_start = Instant::now();
    let info = ImageInfo::new(
        (phys_w, phys_h),
        ColorType::RGBA8888,
        AlphaType::Unpremul,
        None,
    );
    let row_bytes = (phys_w as usize) * 4;
    let mut pixels = vec![0u8; row_bytes * (phys_h as usize)];
    if !surface.read_pixels(&info, &mut pixels, row_bytes, (0, 0)) {
        return Err("Skia surface read_pixels returned false".to_string());
    }

    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent).map_err(|e| format!("create_dir_all: {e}"))?;
    }
    let img = RgbaImage::from_raw(phys_w as u32, phys_h as u32, pixels)
        .ok_or_else(|| "invalid pixel buffer length for RgbaImage".to_string())?;
    img.save_with_format(path, ImageFormat::Png)
        .map_err(|e| format!("save PNG '{}': {e}", path.display()))?;
    let encode_ms = t_encode_start.elapsed().as_secs_f64() * 1000.0;

    Ok(SnapshotResult {
        width_px: phys_w as u32,
        height_px: phys_h as u32,
        render_ms,
        encode_ms,
    })
}

struct HiddenGpuCaptureView {
    output_path: std::path::PathBuf,
    result: Rc<RefCell<Option<Result<SnapshotResult, String>>>>,
    done: std::cell::Cell<bool>,
}

impl HiddenGpuCaptureView {
    fn new(
        cx: &mut Context,
        output_path: std::path::PathBuf,
        result: Rc<RefCell<Option<Result<SnapshotResult, String>>>>,
    ) -> Handle<'_, Self> {
        Self {
            output_path,
            result,
            done: std::cell::Cell::new(false),
        }
        .build(cx, |_| {})
        .position_type(PositionType::Absolute)
        .width(Percentage(100.0))
        .height(Percentage(100.0))
    }
}

impl View for HiddenGpuCaptureView {
    fn event(&mut self, cx: &mut EventContext, event: &mut Event) {
        event.map(|msg: &ShutdownMsg, _| {
            let _ = msg;
            cx.emit(WindowEvent::WindowClose);
        });
    }

    fn draw(&self, cx: &mut DrawContext, canvas: &Canvas) {
        if self.done.get() {
            return;
        }
        self.done.set(true);
        let bounds = cx.bounds();
        let w = bounds.w.round().max(1.0) as i32;
        let h = bounds.h.round().max(1.0) as i32;

        let t0 = Instant::now();
        let info = ImageInfo::new((w, h), ColorType::RGBA8888, AlphaType::Unpremul, None);
        let row_bytes = (w as usize) * 4;
        let mut pixels = vec![0u8; row_bytes * (h as usize)];
        let outcome = if canvas.read_pixels(&info, &mut pixels, row_bytes, (0, 0)) {
            if let Some(parent) = self.output_path.parent() {
                let _ = std::fs::create_dir_all(parent);
            }
            match RgbaImage::from_raw(w as u32, h as u32, pixels) {
                Some(img) => match img.save_with_format(&self.output_path, ImageFormat::Png) {
                    Ok(()) => Ok(SnapshotResult {
                        width_px: w as u32,
                        height_px: h as u32,
                        render_ms: 0.0,
                        encode_ms: t0.elapsed().as_secs_f64() * 1000.0,
                    }),
                    Err(e) => Err(format!("save hidden GPU PNG failed: {e}")),
                },
                None => Err("invalid buffer size from GPU canvas read_pixels".to_string()),
            }
        } else {
            Err("GPU canvas.read_pixels returned false".to_string())
        };
        *self.result.borrow_mut() = Some(outcome);
    }
}

pub fn capture_hidden_gpu_window_png<F>(
    path: &Path,
    logical_width: u32,
    logical_height: u32,
    build_content: F,
) -> Result<SnapshotResult, String>
where
    F: Fn(&mut Context) + 'static,
{
    let captured: Rc<RefCell<Option<Result<SnapshotResult, String>>>> = Rc::new(RefCell::new(None));
    let captured_draw = captured.clone();
    let captured_idle = captured.clone();
    let out_path = path.to_path_buf();

    Application::new(move |cx| {
        register_embedded_fonts(cx);
        Window::new(cx, move |cx| {
            let out_p = out_path.clone();
            let cap_d = captured_draw.clone();
            ZStack::new(cx, |cx| {
                build_content(cx);
                HiddenGpuCaptureView::new(cx, out_p.clone(), cap_d.clone());
            })
            .width(Percentage(100.0))
            .height(Percentage(100.0))
            .background_color(to_vizia_color(shell::BG_BASE));
        })
        .title("DSD Mixer Hidden Snapshot")
        .inner_size((logical_width, logical_height))
        .decorations(false)
        .position((-32000, -32000));
    })
    .on_idle(move |cx| {
        if captured_idle.borrow().is_some() {
            let wins: Vec<Entity> = cx.windows.keys().copied().collect();
            for win in wins {
                cx.emit_to(win, WindowEvent::WindowClose);
            }
        }
    })
    .run()
    .map_err(|e| format!("vizia hidden GPU capture run failed: {e}"))?;

    let outcome = match captured.borrow_mut().take() {
        Some(res) => res,
        None => Err("hidden GPU window closed without capturing a frame".to_string()),
    };
    outcome
}

pub fn compute_png_ssim(path_a: &Path, path_b: &Path) -> Result<f64, String> {
    compute_masked_png_ssim(path_a, path_b, None)
}

/// Computes global SSIM between two equal-sized PNG images, optionally skipping pixels inside
/// `exclude_rect = Some((x, y, w, h))` (e.g. the `oled_panel` region permitted by ADR-0008).
pub fn compute_masked_png_ssim(
    path_a: &Path,
    path_b: &Path,
    exclude_rect: Option<(u32, u32, u32, u32)>,
) -> Result<f64, String> {
    let img_a = image::open(path_a)
        .map_err(|e| format!("open '{}': {e}", path_a.display()))?
        .to_luma8();
    let img_b = image::open(path_b)
        .map_err(|e| format!("open '{}': {e}", path_b.display()))?
        .to_luma8();

    if img_a.dimensions() != img_b.dimensions() {
        return Err(format!(
            "dimension mismatch {:?} vs {:?}",
            img_a.dimensions(),
            img_b.dimensions()
        ));
    }

    let (w, h) = img_a.dimensions();
    let is_excluded = |x: u32, y: u32| -> bool {
        if let Some((ex, ey, ew, eh)) = exclude_rect {
            x >= ex && x < ex.saturating_add(ew) && y >= ey && y < ey.saturating_add(eh)
        } else {
            false
        }
    };

    let mut samples: Vec<(f64, f64)> = Vec::with_capacity((w * h) as usize);
    for y in 0..h {
        for x in 0..w {
            if is_excluded(x, y) {
                continue;
            }
            let a = img_a.get_pixel(x, y)[0] as f64;
            let b = img_b.get_pixel(x, y)[0] as f64;
            samples.push((a, b));
        }
    }

    let n = samples.len() as f64;
    if n == 0.0 {
        return Ok(1.0);
    }

    let mut sum_a = 0.0_f64;
    let mut sum_b = 0.0_f64;
    for &(a, b) in &samples {
        sum_a += a;
        sum_b += b;
    }
    let mu_a = sum_a / n;
    let mu_b = sum_b / n;

    let mut var_a = 0.0_f64;
    let mut var_b = 0.0_f64;
    let mut cov_ab = 0.0_f64;
    for &(a, b) in &samples {
        let da = a - mu_a;
        let db = b - mu_b;
        var_a += da * da;
        var_b += db * db;
        cov_ab += da * db;
    }
    var_a /= n;
    var_b /= n;
    cov_ab /= n;

    let c1 = (0.01_f64 * 255.0).powi(2);
    let c2 = (0.03_f64 * 255.0).powi(2);
    let num = (2.0 * mu_a * mu_b + c1) * (2.0 * cov_ab + c2);
    let den = (mu_a * mu_a + mu_b * mu_b + c1) * (var_a + var_b + c2);
    Ok(num / den)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::meter::{advance_meter_bank, MeterBankView, MeterState};
    use crate::strip::{ConsoleStripView, StripWidgetState};

    #[test]
    fn offscreen_snapshot_renders_strip_and_40_meters_at_all_scales() {
        let dir = std::env::temp_dir().join("dsd_widgets_m5_02_test");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();

        for (name, w, h, scale) in [
            ("s10.png", 1280, 720, 1.0_f64),
            ("s15.png", 1920, 1080, 1.5_f64),
            ("s20.png", 2560, 1440, 2.0_f64),
        ] {
            let out = dir.join(name);
            let res = render_offscreen_snapshot_png(&out, w, h, scale, |cx| {
                let mut meters = vec![MeterState::default(); 40];
                advance_meter_bank(&mut meters, 1.25, 1.0 / 60.0);
                let meters_rc = Rc::new(RefCell::new(meters));
                let strip_rc = Rc::new(RefCell::new(StripWidgetState::default()));

                HStack::new(cx, move |cx| {
                    ConsoleStripView::new(cx, strip_rc)
                        .width(Pixels(120.0))
                        .height(Stretch(1.0));
                    MeterBankView::new(cx, meters_rc)
                        .width(Stretch(1.0))
                        .height(Stretch(1.0));
                })
                .gap(Pixels(12.0))
                .padding(Pixels(12.0))
                .background_color(to_vizia_color(shell::BG_BASE));
            })
            .expect("render offscreen snapshot");

            assert_eq!(res.width_px, ((w as f64) * scale).round() as u32);
            assert_eq!(res.height_px, ((h as f64) * scale).round() as u32);
            let loaded = image::open(&out).expect("valid PNG written").to_rgba8();
            assert_eq!(loaded.dimensions(), (res.width_px, res.height_px));
        }

        let ssim = compute_png_ssim(&dir.join("s10.png"), &dir.join("s10.png")).unwrap();
        assert!((ssim - 1.0).abs() < 1e-6);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
