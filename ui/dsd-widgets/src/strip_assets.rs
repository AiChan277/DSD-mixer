use std::cell::RefCell;
use std::sync::OnceLock;
use vizia::vg::{images, AlphaType, ColorType, Data, Image, ImageInfo};

struct DecodedRgba {
    w: i32,
    h: i32,
    rgba: Vec<u8>,
}

fn decode_png(bytes: &[u8], name: &str) -> DecodedRgba {
    let img = image::load_from_memory(bytes)
        .unwrap_or_else(|e| panic!("embedded strip asset '{name}' decode failed: {e}"))
        .to_rgba8();
    let (w, h) = img.dimensions();
    DecodedRgba {
        w: w as i32,
        h: h as i32,
        rgba: img.into_raw(),
    }
}

fn to_skia_image(decoded: &DecodedRgba) -> Image {
    let info = ImageInfo::new(
        (decoded.w, decoded.h),
        ColorType::RGBA8888,
        AlphaType::Unpremul,
        None,
    );
    let row_bytes = (decoded.w as usize) * 4;
    images::raster_from_data(&info, Data::new_copy(&decoded.rgba), row_bytes)
        .expect("skia raster image creation from embedded PNG")
}

struct StripAssetRaw {
    knob: DecodedRgba,
    fader: DecodedRgba,
    on_btn: DecodedRgba,
    off_btn: DecodedRgba,
    vst_btn: DecodedRgba,
    dm_btn: DecodedRgba,
}

static RAW_ASSETS: OnceLock<StripAssetRaw> = OnceLock::new();

fn raw_assets() -> &'static StripAssetRaw {
    RAW_ASSETS.get_or_init(|| StripAssetRaw {
        knob: decode_png(include_bytes!("../../../Knob.png"), "Knob.png"),
        fader: decode_png(include_bytes!("../../../Fader.png"), "Fader.png"),
        on_btn: decode_png(include_bytes!("../../../OnButton.png"), "OnButton.png"),
        off_btn: decode_png(include_bytes!("../../../OffButton.png"), "OffButton.png"),
        vst_btn: decode_png(include_bytes!("../../../BtnVst.png"), "BtnVst.png"),
        dm_btn: decode_png(include_bytes!("../../../BtnDm.png"), "BtnDm.png"),
    })
}

pub struct StripSkiaAssets {
    pub knob: Image,
    pub fader: Image,
    pub on_btn: Image,
    pub off_btn: Image,
    pub vst_btn: Image,
    pub dm_btn: Image,
}

thread_local! {
    static SKIA_ASSETS: RefCell<Option<StripSkiaAssets>> = const { RefCell::new(None) };
}

pub fn with_strip_assets<R>(f: impl FnOnce(&StripSkiaAssets) -> R) -> R {
    SKIA_ASSETS.with(|cell| {
        let mut borrow = cell.borrow_mut();
        let assets = borrow.get_or_insert_with(|| {
            let raw = raw_assets();
            StripSkiaAssets {
                knob: to_skia_image(&raw.knob),
                fader: to_skia_image(&raw.fader),
                on_btn: to_skia_image(&raw.on_btn),
                off_btn: to_skia_image(&raw.off_btn),
                vst_btn: to_skia_image(&raw.vst_btn),
                dm_btn: to_skia_image(&raw.dm_btn),
            }
        });
        f(assets)
    })
}
