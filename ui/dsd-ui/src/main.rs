use vizia::prelude::*;

fn main() -> Result<(), ApplicationError> {
    let args: Vec<String> = std::env::args().collect();
    if args.iter().any(|a| a == "--version" || a == "--check") {
        let hello = dsd_link::LocalHelloMessage::new(env!("CARGO_PKG_VERSION"));
        println!(
            "dsd-mixer-ui {} (protocol DSDCP v{}, typography={}, mono={})",
            hello.client.build_id,
            hello.version,
            dsd_tokens::typography::SANS_FAMILY,
            dsd_tokens::typography::MONO_FAMILY
        );
        return Ok(());
    }

    Application::new(|cx| {
        dsd_widgets::register_embedded_fonts(cx);
        Window::new(cx, |cx| {
            VStack::new(cx, |cx| {
                Label::new(cx, "DSD Mixer UI")
                    .color(dsd_widgets::to_vizia_color(dsd_tokens::shell::TEXT_PRIMARY));
            })
            .background_color(dsd_widgets::to_vizia_color(dsd_tokens::shell::BG_BASE));
        })
        .title("DSD Mixer UI")
        .inner_size((1280, 720));
    })
    .run()
}

#[cfg(test)]
mod tests {
    #[test]
    fn crate_constants_wired() {
        assert_eq!(dsd_link::DSDCP_PROTOCOL_VERSION, 2);
        assert_eq!(dsd_widgets::shell_grid_px(), 4);
    }
}
