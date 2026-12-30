// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "client_config.hpp"

namespace client_storage {
std::filesystem::path executable_path();
std::filesystem::path application_directory();
std::filesystem::path settings_directory(const std::filesystem::path& application);
std::filesystem::path calibration_path(const std::filesystem::path& data_dir);
std::wstring format_os_summary(std::wstring_view build, std::optional<std::uint32_t> ubr = std::nullopt);
std::wstring query_os_summary();

bool detect_system_dark_mode();
bool resolve_dark_theme(client_config::ThemeMode mode);
bool detect_system_english();
bool resolve_english_ui(client_config::UiLanguage lang);

client_config::ClientSettings load_settings(const std::filesystem::path& settings_ini);
std::uint8_t load_device_service(const std::filesystem::path& settings_ini, std::uint64_t address);

bool save_invert_roll(const std::filesystem::path& settings_ini, bool invert);
bool save_translation_mode(const std::filesystem::path& settings_ini, client_config::TranslationMode mode);
bool save_sample_rate_tier(const std::filesystem::path& settings_ini, client_config::SampleRateTier tier);
bool save_high_refresh_100hz(const std::filesystem::path& settings_ini, bool enabled);
bool save_device_address(const std::filesystem::path& settings_ini, std::uint64_t address);
bool save_last_successful_device(const std::filesystem::path& settings_ini, std::uint64_t address);
bool save_device_service(const std::filesystem::path& settings_ini, std::uint64_t address, std::uint8_t service);
bool save_udp_config(const std::filesystem::path& settings_ini, const telemetry::UdpConfig& cfg);
bool save_theme(const std::filesystem::path& settings_ini, client_config::ThemeMode mode);
bool save_language(const std::filesystem::path& settings_ini, client_config::UiLanguage lang);
bool save_close_to_tray(const std::filesystem::path& settings_ini, bool enabled);
bool save_hotkey(const std::filesystem::path& settings_ini, client_config::HotkeySpec spec);
bool save_joystick_hotkey(const std::filesystem::path& settings_ini, const client_config::JoystickButtonSpec& spec);
bool save_recenter_sound(const std::filesystem::path& settings_ini, bool enabled);

bool is_run_at_logon_enabled(const std::filesystem::path& exe_path);
bool set_run_at_logon(const std::filesystem::path& exe_path, bool enabled);

// Test hook: invoked before each low-level INI write/commit step (returns false to simulate I/O failure).
void set_write_fault_hook_for_test(std::function<bool(std::size_t step_index)> hook);
}  // namespace client_storage
