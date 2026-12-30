// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

namespace client_ui {
struct Color {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;

    static constexpr Color hex(std::uint32_t rgb, float alpha = 1.0f) noexcept {
        return {
            static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f,
            alpha,
        };
    }

    constexpr Color alpha(float aa) const noexcept {
        return {r, g, b, aa};
    }
};

struct Palette {
    bool dark = true;
    Color canvas;
    Color surface_1;
    Color surface_2;
    Color surface_hover;
    Color surface_active;
    Color well_bg;
    Color hairline;
    Color hairline_strong;
    Color text_primary;
    Color text_secondary;
    Color text_muted;
    Color text_disabled;
    Color primary_bg;
    Color primary_bg_hover;
    Color primary_fg;
    Color accent;
    Color accent_muted;
    Color status_ok;
    Color status_warn;
};

// Zinc
inline constexpr Palette dark_studio_palette() noexcept {
    return {
        true,
        Color::hex(0x0B0B0D),          // canvas
        Color::hex(0x121214),          // surface_1
        Color::hex(0x1B1B1E),          // surface_2
        Color::hex(0x242427),          // surface_hover
        Color::hex(0x303033),          // surface_active
        Color::hex(0x0E0E10),          // well_bg
        Color::hex(0xFFFFFF, 0.075f),  // hairline
        Color::hex(0xFFFFFF, 0.14f),   // hairline_strong
        Color::hex(0xF4F4F6),          // text_primary
        Color::hex(0xACACAE),          // text_secondary
        Color::hex(0x919193),          // text_muted
        Color::hex(0x3E4149),          // text_disabled
        Color::hex(0xF4F4F6),          // primary_bg (crisp white-on-obsidian)
        Color::hex(0xFFFFFF),          // primary_bg_hover
        Color::hex(0x0B0B0D),          // primary_fg
        Color::hex(0xBABABD),          // accent
        Color::hex(0xBABABD, 0.22f),   // accent_muted
        Color::hex(0x10B981),          // status_ok
        Color::hex(0xF59E0B),          // status_warn
    };
}

// Paper
inline constexpr Palette light_modern_palette() noexcept {
    return {
        false,
        Color::hex(0xFAFAFA),          // canvas
        Color::hex(0xFFFFFF),          // surface_1
        Color::hex(0xEFEFF0),          // surface_2
        Color::hex(0xE5E5E6),          // surface_hover
        Color::hex(0xDCDCDD),          // surface_active
        Color::hex(0xF8F8F8),          // well_bg
        Color::hex(0x000000, 0.075f),  // hairline
        Color::hex(0x000000, 0.14f),   // hairline_strong
        Color::hex(0x121316),          // text_primary
        Color::hex(0x55555A),          // text_secondary
        Color::hex(0x626267),          // text_muted
        Color::hex(0xB8BCC6),          // text_disabled
        Color::hex(0x16171B),          // primary_bg (crisp charcoal-on-paper)
        Color::hex(0x282A30),          // primary_bg_hover
        Color::hex(0xFFFFFF),          // primary_fg
        Color::hex(0x46464A),          // accent
        Color::hex(0x46464A, 0.16f),   // accent_muted
        Color::hex(0x059669),          // status_ok
        Color::hex(0x9C4B03),          // status_warn
    };
}
}  // namespace client_ui
