#pragma once

// AUTO-GENERATED FROM ui/dsd-tokens/tokens.toml by tools/generate_tokens.ps1.
// Do not edit manually; update ui/dsd-tokens/tokens.toml and re-run tools/generate_tokens.ps1.

#include <juce_graphics/juce_graphics.h>
#include <array>
#include <cstdint>

namespace dsd::tokens
{
    inline juce::Colour colour(uint32_t argb) noexcept
    {
        return juce::Colour(argb);
    }

    namespace typography
    {
        inline constexpr const char* sans_family = "Inter";
        inline constexpr const char* mono_family = "JetBrains Mono";
        inline constexpr std::array<int, 5> sizes_px = { 11, 12, 14, 16, 20 };
    } // namespace typography

    namespace layout
    {
        inline constexpr int grid_px = 4;
        inline constexpr int corner_radius_px = 3;
    } // namespace layout

    namespace shell
    {
        inline constexpr uint32_t bg_base = 0xFF121417u;
        inline constexpr uint32_t bg_panel = 0xFF1A1D21u;
        inline constexpr uint32_t bg_raised = 0xFF22262Bu;
        inline constexpr uint32_t line = 0xFF2E343Du;
        inline constexpr uint32_t text_primary = 0xFFE2E8F0u;
        inline constexpr uint32_t text_secondary = 0xFF94A3B8u;
        inline constexpr uint32_t text_disabled = 0xFF64748Bu;
        inline constexpr uint32_t text_on_accent = 0xFF121417u;
        inline constexpr uint32_t accent = 0xFFFF9100u;
        inline constexpr uint32_t state_ok = 0xFF10B981u;
        inline constexpr uint32_t state_warn = 0xFFF59E0Bu;
        inline constexpr uint32_t state_alarm = 0xFFEF4444u;
        inline constexpr uint32_t state_live = 0xFFB91C1Cu;
        inline constexpr uint32_t state_live_bright = 0xFFEF4444u;
        inline constexpr uint32_t state_info = 0xFF3B82F6u;
        inline constexpr uint32_t state_select = 0xFF1D4ED8u;
        inline constexpr uint32_t state_yellow = 0xFFEAB308u;
        inline constexpr uint32_t state_rec = 0xFFEF4444u;
        inline constexpr uint32_t surface_key = 0xFF2B313Bu;
        inline constexpr uint32_t surface_crosshair = 0xFF2A241Cu;
    } // namespace shell

    namespace metal
    {
        inline constexpr uint32_t console_dark_bg = 0xFFC5C8CEu;
        inline constexpr uint32_t console_panel_bg = 0xFFB8BBC2u;
        inline constexpr uint32_t console_strip_bg = 0xFFD0D2D6u;
        inline constexpr uint32_t console_bevel = 0xFF9DA0A8u;
        inline constexpr uint32_t oled_black = 0xFF0A0B0Du;
        inline constexpr uint32_t text_primary = 0xFF2A2D33u;
        inline constexpr uint32_t text_secondary = 0xFF6B6F78u;
        inline constexpr uint32_t text_on_oled = 0xFFE8EAEDu;
        inline constexpr uint32_t button_off_bg = 0xFFDCDEE3u;
        inline constexpr uint32_t amber_bulb_core = 0xFFFFBF36u;
        inline constexpr uint32_t amber_bulb_mid = 0xFFFF8F00u;
        inline constexpr uint32_t amber_bulb_edge = 0xFFD84315u;
        inline constexpr uint32_t accent_red = 0xFFD32F2Fu;
        inline constexpr uint32_t accent_green = 0xFF2E7D32u;
        inline constexpr uint32_t accent_blue = 0xFF1565C0u;
        inline constexpr uint32_t accent_amber = 0xFFFFA000u;
        inline constexpr uint32_t meter_green = 0xFF22C55Eu;
        inline constexpr uint32_t meter_yellow = 0xFFEAB308u;
        inline constexpr uint32_t meter_red = 0xFFEF4444u;
    } // namespace metal

    namespace legacy
    {
        inline constexpr uint32_t transparent_black = 0x00000000u;
        inline constexpr uint32_t white = 0xFFFFFFFFu;
        inline constexpr uint32_t black = 0xFF000000u;
        inline constexpr uint32_t title_dark = 0xFF1A1D24u;
        inline constexpr uint32_t subtitle_dark = 0xFF4A505Cu;
        inline constexpr uint32_t instruction_dark = 0xFF3E434Du;
        inline constexpr uint32_t input_bg = 0xFF12141Au;
        inline constexpr uint32_t input_border = 0xFF2E323Cu;
        inline constexpr uint32_t terminal_bg = 0xFF0D1117u;
        inline constexpr uint32_t terminal_border = 0xFF21262Du;
        inline constexpr uint32_t terminal_green = 0xFF3FB950u;
        inline constexpr uint32_t warn_rust = 0xFF9A3412u;
        inline constexpr uint32_t pin_card_bg = 0xFF161B22u;
        inline constexpr uint32_t amber_border = 0xFFD29922u;
        inline constexpr uint32_t amber_text = 0xFFE3B341u;
        inline constexpr uint32_t muted_slate = 0xFF6E7681u;
        inline constexpr uint32_t muted_gray = 0xFF8B949Eu;
        inline constexpr uint32_t muted_silver = 0xFFA0A6B2u;
        inline constexpr uint32_t badge_green_bg = 0xFF0F2D1Au;
        inline constexpr uint32_t badge_green_border = 0xFF238636u;
        inline constexpr uint32_t badge_red_bg = 0xFF3B1414u;
        inline constexpr uint32_t badge_red_border = 0xFFDA3633u;
        inline constexpr uint32_t badge_red_text = 0xFFF85149u;
        inline constexpr uint32_t badge_amber_bg = 0xFF3B2E14u;
        inline constexpr uint32_t fail_log_red = 0xFFFCA5A5u;
        inline constexpr uint32_t divider_steel = 0xFF2A2E38u;
        inline constexpr uint32_t bay_bg = 0xFF1C1F26u;
        inline constexpr uint32_t bay_border = 0xFF353A45u;
        inline constexpr uint32_t slot_badge_bg = 0xFF1A2433u;
        inline constexpr uint32_t rack_btn_bg = 0xFF2A2D35u;
        inline constexpr uint32_t rack_btn_text = 0xFFB0B4BCu;
        inline constexpr uint32_t rack_open_bg = 0xFF1E3A2Fu;
        inline constexpr uint32_t rack_remove_bg = 0xFF4A1D24u;
        inline constexpr uint32_t rack_remove_text = 0xFFFFA0A0u;
        inline constexpr uint32_t rack_card_bg = 0xFF16171Bu;
        inline constexpr uint32_t rack_card_hover = 0xFF1E222Au;
        inline constexpr uint32_t rack_card_border = 0xFF2E3138u;
        inline constexpr uint32_t rack_card_border_hi = 0xFF3B414Eu;
        inline constexpr uint32_t rack_ch_badge = 0xFF15263Fu;
        inline constexpr uint32_t rack_scan_bg = 0xFF333742u;
        inline constexpr uint32_t rack_latency_bg = 0xFF0D0F12u;
        inline constexpr uint32_t rack_bg = 0xFF121418u;
        inline constexpr uint32_t editor_window_bg = 0xFF181A1Fu;
        inline constexpr uint32_t popup_highlight_bg = 0xFFEAECEEu;
        inline constexpr uint32_t matrix_border_active = 0xFFDC2626u;
        inline constexpr uint32_t matrix_border_active_hi = 0xFFB91C1Cu;
        inline constexpr uint32_t matrix_border_idle = 0xFF9CA3AFu;
        inline constexpr uint32_t matrix_header_bg = 0xFF14161Au;
        inline constexpr uint32_t matrix_cell_bg = 0xFF22252Cu;
        inline constexpr uint32_t matrix_cell_border = 0xFF555963u;
        inline constexpr uint32_t matrix_cap_left_a = 0xFF3C4048u;
        inline constexpr uint32_t matrix_cap_left_b = 0xFF22252Bu;
        inline constexpr uint32_t matrix_cap_right_a = 0xFF181A1Eu;
        inline constexpr uint32_t matrix_cap_right_b = 0xFF0D0E10u;
        inline constexpr uint32_t matrix_cap_mid_a = 0xFF24272Eu;
        inline constexpr uint32_t matrix_cap_bg = 0xFF121316u;
        inline constexpr uint32_t matrix_cap_outline = 0xFF30343Du;
        inline constexpr uint32_t matrix_cap_bevel = 0xFF40444Du;
        inline constexpr uint32_t matrix_cap_text = 0xFF5E6472u;
        inline constexpr uint32_t preview_frame_bg = 0xFF20232Au;
        inline constexpr uint32_t matrix_app_bg = 0xFFF5F6F7u;
        inline constexpr uint32_t matrix_header_bg_light = 0xFFECEEF0u;
        inline constexpr uint32_t matrix_row_odd = 0xFFF8F8F8u;
        inline constexpr uint32_t matrix_separator = 0xFFD9DDE1u;
        inline constexpr uint32_t matrix_accent = 0xFFFF6D00u;
        inline constexpr uint32_t matrix_text_pri = 0xFF20242Au;
        inline constexpr uint32_t matrix_text_sec = 0xFF7A828Cu;
    } // namespace legacy

} // namespace dsd::tokens
