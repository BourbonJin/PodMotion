// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include "app_metadata.hpp"
#include "udp_telemetry.hpp"

namespace client_config {
inline constexpr std::uint32_t mod_alt = 0x0001;
inline constexpr std::uint32_t mod_control = 0x0002;
inline constexpr std::uint32_t mod_shift = 0x0004;
inline constexpr std::uint32_t mod_mask = mod_alt | mod_control | mod_shift;

enum class ThemeMode : std::uint8_t {
    system_auto = 0,
    dark_studio = 1,
    light_modern = 2,
};

enum class UiLanguage : std::uint8_t {
    system_auto = 0,
    zh_cn = 1,
    en_us = 2,
};

enum class SampleRateTier : std::uint8_t {
    hz_50 = 50,
    hz_60 = 60,   // Requests 16,667 us (~66.7 Hz hardware cadence on AirPods 4 ANC)
    hz_100 = 100,
};

enum class TranslationMode : std::uint8_t {
    off = 0,
    pitch_link = 1,
    lean_latch = 2,
    hybrid = 3,
};

inline constexpr TranslationMode parse_translation_mode(std::uint32_t raw, bool legacy_6dof = false) noexcept {
    if (raw == 1) return TranslationMode::pitch_link;
    if (raw == 2) return TranslationMode::lean_latch;
    if (raw == 3) return TranslationMode::hybrid;
    if (raw == 0) return legacy_6dof ? TranslationMode::lean_latch : TranslationMode::off;
    return TranslationMode::off;
}

inline constexpr std::uint32_t sample_rate_interval_us(SampleRateTier tier) noexcept {
    switch (tier) {
        case SampleRateTier::hz_60: return 16'667u;
        case SampleRateTier::hz_100: return 10'000u;
        case SampleRateTier::hz_50: break;
    }
    return 20'000u;
}

inline constexpr SampleRateTier parse_sample_rate_tier(std::uint32_t hz, bool legacy_100hz = false) noexcept {
    if (hz == 100) return SampleRateTier::hz_100;
    if (hz == 60 || hz == 67) return SampleRateTier::hz_60;
    if (hz == 50) return SampleRateTier::hz_50;
    return legacy_100hz ? SampleRateTier::hz_100 : SampleRateTier::hz_50;
}

inline constexpr ThemeMode next_theme_mode(ThemeMode current) {
    switch (current) {
        case ThemeMode::dark_studio: return ThemeMode::light_modern;
        case ThemeMode::light_modern: return ThemeMode::system_auto;
        case ThemeMode::system_auto: return ThemeMode::dark_studio;
    }
    return ThemeMode::dark_studio;
}

struct HotkeySpec {
    std::uint32_t modifiers = mod_control | mod_shift;
    std::uint32_t vk = 0x7A;  // VK_F11
    constexpr bool operator==(const HotkeySpec&) const = default;
};

struct JoystickButtonSpec {
    std::uint16_t vid = 0;
    std::uint16_t pid = 0;
    std::uint16_t usage_page = 0x09;
    std::uint16_t button = 0;
    std::wstring device_name;

    bool valid() const { return vid != 0 && pid != 0 && usage_page != 0 && button != 0; }
    bool matches_input(const JoystickButtonSpec& other) const {
        return valid() && vid == other.vid && pid == other.pid &&
               usage_page == other.usage_page && button == other.button;
    }
    bool operator==(const JoystickButtonSpec&) const = default;
};

struct ClientSettings {
    bool invert_roll = true;
    TranslationMode translation_mode = TranslationMode::off;
    SampleRateTier sample_rate = SampleRateTier::hz_50;
    bool high_refresh_100hz = false;
    bool auto_track = true;
    std::uint64_t saved_device = 0;
    std::uint64_t last_successful_device = 0;
    bool use_joystick_hotkey = false;
    HotkeySpec hotkey{};
    JoystickButtonSpec joystick_hotkey{};
    bool recenter_sound = false;
    bool close_to_tray = false;
    ThemeMode theme = ThemeMode::dark_studio;
    UiLanguage language = UiLanguage::system_auto;
    telemetry::UdpConfig udp{};
};

inline std::wstring sanitize_https_url(std::wstring_view raw) {
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t')) raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t' || raw.back() == L'\r' || raw.back() == L'\n'))
        raw.remove_suffix(1);
    constexpr std::wstring_view prefix = L"https://";
    if (raw.size() <= prefix.size() || raw.size() > 512) return {};
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const wchar_t ch = (raw[i] >= L'A' && raw[i] <= L'Z') ? static_cast<wchar_t>(raw[i] - L'A' + L'a') : raw[i];
        if (ch != prefix[i]) return {};
    }
    const std::wstring_view rest = raw.substr(prefix.size());
    if (rest.front() == L'/' || rest.front() == L'.') return {};
    bool has_dot_in_host = false;
    bool in_host = true;
    for (const wchar_t ch : rest) {
        if (ch <= 0x20 || ch >= 0x7F || ch == L'"' || ch == L'\'' || ch == L'<' || ch == L'>' || ch == L'\\') {
            return {};
        }
        if (ch == L'/' || ch == L'?' || ch == L'#') in_host = false;
        if (in_host && ch == L'.') has_dot_in_host = true;
    }
    if (!has_dot_in_host) return {};
    return std::wstring(prefix) + std::wstring(rest);
}

inline constexpr bool is_standalone_hotkey_vk(std::uint32_t vk) {
    return (vk >= 0x70 && vk <= 0x87) ||  // F1..F24
           vk == 0x13 ||                  // Pause
           vk == 0x91 ||                  // Scroll Lock
           vk == 0x2D || vk == 0x2E ||    // Insert, Delete
           (vk >= 0x21 && vk <= 0x24) ||  // PgUp, PgDn, End, Home
           (vk >= 0x60 && vk <= 0x6F);    // Numpad 0..9, *, +, -, ., /
}

inline constexpr bool is_modified_hotkey_vk(std::uint32_t vk) {
    return (vk >= '0' && vk <= '9') ||
           (vk >= 'A' && vk <= 'Z') ||
           vk == 0x20 ||                  // Space
           (vk >= 0xBA && vk <= 0xC0) ||  // OEM ; = , - . / `
           (vk >= 0xDB && vk <= 0xDF);    // OEM [ \ ] '
}

inline constexpr bool valid_hotkey(HotkeySpec spec) {
    if ((spec.modifiers & ~mod_mask) != 0) return false;
    if (is_standalone_hotkey_vk(spec.vk)) return true;
    return spec.modifiers != 0 && is_modified_hotkey_vk(spec.vk);
}

inline std::wstring vk_label(std::uint32_t vk) {
    if (vk >= 0x70 && vk <= 0x87) return L"F" + std::to_wstring(vk - 0x70 + 1);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= 0x60 && vk <= 0x69) return L"Num" + std::to_wstring(vk - 0x60);
    switch (vk) {
        case 0x13: return L"Pause";
        case 0x20: return L"Space";
        case 0x21: return L"PageUp";
        case 0x22: return L"PageDown";
        case 0x23: return L"End";
        case 0x24: return L"Home";
        case 0x2D: return L"Insert";
        case 0x2E: return L"Delete";
        case 0x6A: return L"Num*";
        case 0x6B: return L"Num+";
        case 0x6D: return L"Num-";
        case 0x6E: return L"Num.";
        case 0x6F: return L"Num/";
        case 0x91: return L"ScrollLock";
        case 0xBA: return L";";
        case 0xBB: return L"=";
        case 0xBC: return L",";
        case 0xBD: return L"-";
        case 0xBE: return L".";
        case 0xBF: return L"/";
        case 0xC0: return L"`";
        case 0xDB: return L"[";
        case 0xDC: return L"\\";
        case 0xDD: return L"]";
        case 0xDE: return L"'";
        default: return L"Key" + std::to_wstring(vk);
    }
}

inline std::wstring format_hotkey(HotkeySpec spec) {
    if (!valid_hotkey(spec)) spec = HotkeySpec{};
    std::wstring out;
    if (spec.modifiers & mod_control) out += L"Ctrl+";
    if (spec.modifiers & mod_shift) out += L"Shift+";
    if (spec.modifiers & mod_alt) out += L"Alt+";
    out += vk_label(spec.vk);
    return out;
}

inline std::wstring format_joystick_hotkey(const JoystickButtonSpec& spec, bool compact = false, bool english = false) {
    if (!spec.valid()) return english ? L"No Controller" : L"未绑定手柄";
    std::wstring name = spec.device_name.empty() ? (english ? L"Controller" : L"手柄") : spec.device_name;
    if (english && name.starts_with(L"手柄 ")) {
        name = L"HID " + name.substr(3);
    }
    if (compact && name.size() > 10) {
        name = name.substr(0, 9) + L"…";
    }
    return name + L" #" + std::to_wstring(spec.button);
}

inline std::string opentrack_udp_profile(std::string_view input, std::uint16_t udp_port,
                                       bool remove_legacy_tray_options = false) {
    std::string result;
    result.reserve(input.size() + 120);
    bool found_modules = false;
    bool found_udp = false;
    std::string_view section;
    std::size_t pos = 0;
    while (pos < input.size()) {
        const std::size_t nl = input.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? input.size() : nl;
        std::string_view line = input.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = (nl == std::string_view::npos) ? input.size() : nl + 1;

        if (!line.empty() && line.front() == '[' && line.back() == ']') section = line;
        if ((section == "[modules]" && (line.starts_with("tracker-dll=") || line.starts_with("protocol-dll="))) ||
            (section == "[udp-tracker]" && line.starts_with("port=")) ||
            (remove_legacy_tray_options && section == "[opentrack-ui]" &&
             (line.starts_with("use-system-tray=") || line.starts_with("start-in-tray=")))) {
            continue;
        }
        result.append(line);
        result.append("\r\n");
        if (line == "[modules]") {
            found_modules = true;
            result.append("tracker-dll=udp\r\nprotocol-dll=freetrack\r\n");
        } else if (line == "[udp-tracker]") {
            found_udp = true;
            result.append("port=" + std::to_string(udp_port) + "\r\n");
        }
    }
    if (!found_modules) result.append("\r\n[modules]\r\ntracker-dll=udp\r\nprotocol-dll=freetrack\r\n");
    if (!found_udp) {
        result.append("\r\n[udp-tracker]\r\nport=" + std::to_string(udp_port) + "\r\n");
    }
    return result;
}

inline std::vector<std::uint8_t> build_recenter_chime_wav() {
    constexpr std::uint32_t sample_rate = 48000;
    constexpr std::size_t seg1 = sample_rate * 26 / 1000;  // 26 ms @ 880 Hz
    constexpr std::size_t gap = sample_rate * 8 / 1000;    // 8 ms silence
    constexpr std::size_t seg2 = sample_rate * 36 / 1000;  // 36 ms @ 1174.66 Hz
    constexpr std::size_t total_samples = seg1 + gap + seg2;
    constexpr std::uint32_t data_bytes = static_cast<std::uint32_t>(total_samples * 2);
    constexpr std::uint32_t riff_size = 36 + data_bytes;

    std::vector<std::uint8_t> wav;
    wav.reserve(44 + data_bytes);
    const auto put_tag = [&](const char tag[4]) { wav.insert(wav.end(), tag, tag + 4); };
    const auto put16 = [&](std::uint16_t v) {
        wav.push_back(static_cast<std::uint8_t>(v));
        wav.push_back(static_cast<std::uint8_t>(v >> 8));
    };
    const auto put32 = [&](std::uint32_t v) {
        put16(static_cast<std::uint16_t>(v));
        put16(static_cast<std::uint16_t>(v >> 16));
    };

    put_tag("RIFF");
    put32(riff_size);
    put_tag("WAVE");
    put_tag("fmt ");
    put32(16);           // PCM chunk size
    put16(1);            // PCM format
    put16(1);            // Mono
    put32(sample_rate);
    put32(sample_rate * 2);
    put16(2);            // Block align
    put16(16);           // Bits per sample
    put_tag("data");
    put32(data_bytes);

    constexpr double amplitude = 6200.0;  // Gentle ~-14 dBFS confirmation chime
    const auto emit_tone = [&](std::size_t samples, double freq_hz) {
        for (std::size_t i = 0; i < samples; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(sample_rate);
            const double env = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) /
                                                     static_cast<double>(samples - 1)));
            const double sample = amplitude * env * std::sin(2.0 * std::numbers::pi * freq_hz * t);
            put16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(sample))));
        }
    };
    emit_tone(seg1, 880.0);
    for (std::size_t i = 0; i < gap; ++i) put16(0);
    emit_tone(seg2, 1174.66);
    return wav;
}
}  // namespace client_config
