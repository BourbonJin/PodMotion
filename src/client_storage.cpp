// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "client_storage.hpp"

#include <atomic>
#include <cwchar>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bluetooth_address.hpp"
#include "sensor_service.hpp"

namespace client_storage {
namespace {
constexpr wchar_t run_registry_path[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t run_value_name[] = L"PodMotion";
constexpr wchar_t legacy_run_value_name[] = L"AirPodsDCS";
constexpr wchar_t personalize_path[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

std::function<bool(std::size_t)> g_write_fault_hook;
std::atomic<std::uint64_t> g_temp_seq{0};
std::mutex ini_transaction_mutex;

bool allow_write_step(std::size_t& step) {
    const std::size_t cur = step++;
    return !g_write_fault_hook || g_write_fault_hook(cur);
}

struct KeyValue {
    const wchar_t* key;
    std::wstring value;
};

// Transactional INI update: stages edits in a sibling temporary file, flushes the
// Win32 profile cache, and replaces the target file atomically via MoveFileExW so
// a mid-flight failure never leaves half-written multi-field bindings on disk.
bool atomic_update_ini(const std::filesystem::path& settings_ini,
                       const wchar_t* section_name,
                       std::span<const KeyValue> entries,
                       std::span<const wchar_t* const> remove_keys = {}) {
    // Serialize the entire read-modify-replace, including profile cache flushes.
    const std::lock_guard transaction(ini_transaction_mutex);
    std::size_t step = 0;
    if (!allow_write_step(step)) return false;

    std::error_code ec;
    if (settings_ini.has_parent_path()) {
        std::filesystem::create_directories(settings_ini.parent_path(), ec);
        if (ec) return false;
    }

    const DWORD existing_attrs = GetFileAttributesW(settings_ini.c_str());
    const bool target_exists = (existing_attrs != INVALID_FILE_ATTRIBUTES);
    if (target_exists && (existing_attrs & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        return false;
    }

    auto temp = settings_ini;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(++g_temp_seq) + L".tmp";

    if (target_exists) {
        // Flush any cached handle on settings_ini before copying.
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, settings_ini.c_str());
        if (!CopyFileW(settings_ini.c_str(), temp.c_str(), FALSE)) {
            DeleteFileW(temp.c_str());
            return false;
        }
    } else {
        HANDLE created = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
        if (created == INVALID_HANDLE_VALUE) return false;
        // Write UTF-16LE BOM so Windows profile APIs store Unicode strings losslessly.
        const WORD bom = 0xFEFF;
        DWORD written = 0;
        const BOOL bom_ok = WriteFile(created, &bom, sizeof(bom), &written, nullptr);
        CloseHandle(created);
        if (!bom_ok || written != sizeof(bom)) {
            DeleteFileW(temp.c_str());
            return false;
        }
    }

    bool ok = true;
    for (const wchar_t* rem : remove_keys) {
        if (!allow_write_step(step) ||
            !WritePrivateProfileStringW(section_name, rem, nullptr, temp.c_str())) {
            ok = false;
            break;
        }
    }
    if (ok) {
        for (const auto& kv : entries) {
            if (!allow_write_step(step) ||
                !WritePrivateProfileStringW(section_name, kv.key, kv.value.c_str(), temp.c_str())) {
                ok = false;
                break;
            }
        }
    }
    // Always flush Win32 profile cache on temp before moving or deleting it.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, temp.c_str());

    if (!ok || !allow_write_step(step)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (!MoveFileExW(temp.c_str(), settings_ini.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, settings_ini.c_str());
    return true;
}

std::wstring read_ini_string(const std::filesystem::path& settings_ini,
                             const wchar_t* section, const wchar_t* key) {
    std::wstring value(32768, L'\0');
    const DWORD size = GetPrivateProfileStringW(section, key, L"", value.data(),
                                                static_cast<DWORD>(value.size()), settings_ini.c_str());
    if (!size || size >= value.size() - 1) return {};
    value.resize(size);
    return value;
}

std::wstring logon_command_line(const std::filesystem::path& exe_path) {
    return L"\"" + exe_path.wstring() + L"\" --minimized";
}

void migrate_legacy_user_files(const std::filesystem::path& local_root,
                               const std::filesystem::path& target_folder,
                               bool installed) {
    std::error_code ec;
    const auto dst_axes = target_folder / L"sensor-axes.txt";
    if (!std::filesystem::exists(dst_axes, ec)) {
        const std::filesystem::path legacy_axes[] = {
            local_root / L"AirPodsDcs" / L"Client" / L"airpods-pro3-axes.txt",
            local_root / L"AirPodsDcs" / L"airpods-pro3-axes.txt",
            local_root / L"AirPodsDcs" / L"airpods-axes.txt",
        };
        for (const auto& candidate : legacy_axes) {
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                std::filesystem::copy_file(candidate, dst_axes, std::filesystem::copy_options::none, ec);
                break;
            }
        }
    }

    const auto dst_ini = target_folder / L"podmotion.ini";
    if (!std::filesystem::exists(dst_ini, ec)) {
        const auto legacy_ini = installed
            ? (local_root / L"AirPodsDcs" / L"Client" / L"airpods-dcs.ini")
            : (local_root / L"AirPodsDcs" / L"airpods-dcs.ini");
        if (std::filesystem::is_regular_file(legacy_ini, ec) && !ec) {
            std::filesystem::copy_file(legacy_ini, dst_ini, std::filesystem::copy_options::none, ec);
        }
    }
}
}  // namespace

void set_write_fault_hook_for_test(std::function<bool(std::size_t step_index)> hook) {
    g_write_fault_hook = std::move(hook);
}

std::filesystem::path executable_path() {
    std::wstring path(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!size || size >= path.size()) throw std::runtime_error("Cannot locate the application executable.");
    path.resize(size);
    return std::filesystem::path(path);
}

std::filesystem::path application_directory() {
    return executable_path().parent_path();
}

std::filesystem::path settings_directory(const std::filesystem::path& application) {
    std::wstring local(32768, L'\0');
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", local.data(), static_cast<DWORD>(local.size()));
    if (!size || size >= local.size()) return application;
    local.resize(size);
    std::error_code ec;
    const std::filesystem::path local_root(local);
    const bool installed = std::filesystem::is_regular_file(application / L"installed-client.ini", ec);
    const auto folder = installed ? (local_root / L"PodMotion" / L"Client")
                                  : (local_root / L"PodMotion");
    std::filesystem::create_directories(folder, ec);
    if (ec) return application;

    migrate_legacy_user_files(local_root, folder, installed);

    if (!installed) {
        for (const wchar_t* name : {L"podmotion.ini", L"sensor-axes.txt"}) {
            const auto dst = folder / name;
            const auto src = application / name;
            if (!std::filesystem::exists(dst, ec) && std::filesystem::is_regular_file(src, ec)) {
                std::filesystem::copy_file(src, dst, std::filesystem::copy_options::none, ec);
            }
        }
    }
    return folder;
}

std::filesystem::path calibration_path(const std::filesystem::path& data_dir) {
    const auto folder = application_directory();
    const std::filesystem::path candidates[] = {
        data_dir / L"sensor-axes.txt",
        data_dir / L"airpods-pro3-axes.txt",
        data_dir / L"airpods-axes.txt",
        folder / L"sensor-axes.txt",
        folder / L"config" / L"sensor-axes.txt",
        folder.parent_path() / L"outputs" / L"sensor-axes.txt",
        folder.parent_path() / L"config" / L"sensor-axes.txt",
        folder.parent_path().parent_path() / L"config" / L"sensor-axes.txt",
    };
    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return candidates[0];
}

std::wstring format_os_summary(std::wstring_view build, std::optional<std::uint32_t> ubr) {
    if (build.empty()) return L"Windows x64";
    std::uint64_t build_num = 0;
    for (wchar_t ch : build) {
        if (ch < L'0' || ch > L'9') return L"Windows x64";
        build_num = build_num * 10u + static_cast<std::uint64_t>(ch - L'0');
        if (build_num > 10'000'000u) return L"Windows x64";
    }
    std::wstring summary = (build_num >= 22000u ? L"Windows 11 x64 (Build " : L"Windows 10 x64 (Build ") +
                           std::wstring(build);
    if (ubr) summary += L"." + std::to_wstring(*ubr);
    summary += L")";
    return summary;
}

std::wstring query_os_summary() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                      0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return L"Windows x64";
    }
    wchar_t build[64]{};
    DWORD bytes = sizeof(build);
    DWORD type = 0;
    const bool ok = RegQueryValueExW(key, L"CurrentBuildNumber", nullptr, &type,
                                     reinterpret_cast<BYTE*>(build), &bytes) == ERROR_SUCCESS &&
                    type == REG_SZ && build[0];
    DWORD ubr = 0;
    DWORD ubr_bytes = sizeof(ubr);
    const bool has_ubr = RegQueryValueExW(key, L"UBR", nullptr, &type,
                                          reinterpret_cast<BYTE*>(&ubr), &ubr_bytes) == ERROR_SUCCESS &&
                         type == REG_DWORD;
    RegCloseKey(key);
    if (!ok) return L"Windows x64";
    return format_os_summary(build, has_ubr ? std::optional<std::uint32_t>(ubr) : std::nullopt);
}

bool detect_system_dark_mode() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, personalize_path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return true;
    }
    DWORD light = 1;
    DWORD bytes = sizeof(light);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                            reinterpret_cast<BYTE*>(&light), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD) return true;
    return light == 0;
}

bool resolve_dark_theme(client_config::ThemeMode mode) {
    if (mode == client_config::ThemeMode::dark_studio) return true;
    if (mode == client_config::ThemeMode::light_modern) return false;
    return detect_system_dark_mode();
}

bool detect_system_english() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_CHINESE;
}

bool resolve_english_ui(client_config::UiLanguage lang) {
    if (lang == client_config::UiLanguage::en_us) return true;
    if (lang == client_config::UiLanguage::zh_cn) return false;
    return detect_system_english();
}

client_config::ClientSettings load_settings(const std::filesystem::path& settings_ini) {
    const std::lock_guard transaction(ini_transaction_mutex);
    client_config::ClientSettings result;
    result.invert_roll = GetPrivateProfileIntW(L"tracking", L"invert-roll", 1, settings_ini.c_str()) != 0;
    const UINT mode_raw = GetPrivateProfileIntW(L"tracking", L"translation-mode", 0, settings_ini.c_str());
    const bool legacy_6dof = GetPrivateProfileIntW(L"tracking", L"inertial-6dof", 0, settings_ini.c_str()) != 0;
    const auto mode_key = read_ini_string(settings_ini, L"tracking", L"translation-mode");
    result.translation_mode = mode_key.empty()
        ? (legacy_6dof ? client_config::TranslationMode::lean_latch : client_config::TranslationMode::off)
        : client_config::parse_translation_mode(mode_raw, false);
    const bool legacy_100hz = GetPrivateProfileIntW(L"tracking", L"high-refresh-100hz", 0, settings_ini.c_str()) != 0;
    const UINT rate_hz = GetPrivateProfileIntW(L"tracking", L"sample-rate-hz", 0, settings_ini.c_str());
    result.sample_rate = client_config::parse_sample_rate_tier(rate_hz, legacy_100hz);
    result.high_refresh_100hz = (result.sample_rate == client_config::SampleRateTier::hz_100);
    result.auto_track = GetPrivateProfileIntW(L"startup", L"auto-track", 1, settings_ini.c_str()) != 0;
    if (const auto parsed = bluetooth::parse_address(read_ini_string(settings_ini, L"tracking", L"device"))) {
        result.saved_device = *parsed;
    }
    if (const auto parsed = bluetooth::parse_address(read_ini_string(settings_ini, L"tracking", L"last-successful-device"))) {
        result.last_successful_device = *parsed;
    }

    const UINT theme_val = GetPrivateProfileIntW(L"ui", L"theme",
                                                 static_cast<UINT>(client_config::ThemeMode::dark_studio),
                                                 settings_ini.c_str());
    if (theme_val <= 2) {
        result.theme = static_cast<client_config::ThemeMode>(theme_val);
    }
    const auto lang_str = read_ini_string(settings_ini, L"ui", L"language");
    if (_wcsicmp(lang_str.c_str(), L"en") == 0 || lang_str == L"2") {
        result.language = client_config::UiLanguage::en_us;
    } else if (_wcsicmp(lang_str.c_str(), L"zh") == 0 || lang_str == L"1") {
        result.language = client_config::UiLanguage::zh_cn;
    } else {
        result.language = client_config::UiLanguage::system_auto;
    }
    result.close_to_tray = GetPrivateProfileIntW(L"ui", L"close-to-tray", 0, settings_ini.c_str()) != 0;

    const UINT mods = GetPrivateProfileIntW(L"hotkey", L"modifiers", result.hotkey.modifiers, settings_ini.c_str());
    const UINT vk = GetPrivateProfileIntW(L"hotkey", L"vk", result.hotkey.vk, settings_ini.c_str());
    const client_config::HotkeySpec candidate{mods, vk};
    if (client_config::valid_hotkey(candidate)) result.hotkey = candidate;

    const auto kind = read_ini_string(settings_ini, L"hotkey", L"kind");
    const UINT joy_vid = GetPrivateProfileIntW(L"hotkey", L"joy-vid", 0, settings_ini.c_str());
    const UINT joy_pid = GetPrivateProfileIntW(L"hotkey", L"joy-pid", 0, settings_ini.c_str());
    const UINT joy_page = GetPrivateProfileIntW(L"hotkey", L"joy-usage-page", 0x09, settings_ini.c_str());
    const UINT joy_btn = GetPrivateProfileIntW(L"hotkey", L"joy-button", 0, settings_ini.c_str());
    const auto joy_name = read_ini_string(settings_ini, L"hotkey", L"joy-name");
    if (joy_vid <= 0xffff && joy_pid <= 0xffff && joy_page <= 0xffff && joy_btn <= 0xffff) {
        client_config::JoystickButtonSpec joy{
            static_cast<std::uint16_t>(joy_vid),
            static_cast<std::uint16_t>(joy_pid),
            static_cast<std::uint16_t>(joy_page),
            static_cast<std::uint16_t>(joy_btn),
            joy_name,
        };
        if (joy.valid()) {
            result.joystick_hotkey = std::move(joy);
            result.use_joystick_hotkey = (_wcsicmp(kind.c_str(), L"joystick") == 0);
        }
    }

    result.recenter_sound = GetPrivateProfileIntW(L"hotkey", L"sound", 0, settings_ini.c_str()) != 0;

    const UINT mode_val = GetPrivateProfileIntW(L"output", L"format", 0, settings_ini.c_str());
    const UINT ot_port = GetPrivateProfileIntW(L"output", L"opentrack-port",
                                               telemetry::default_opentrack_port, settings_ini.c_str());
    const UINT json_port = GetPrivateProfileIntW(L"output", L"json-port",
                                                 telemetry::default_json_port, settings_ini.c_str());
    result.udp = telemetry::udp_config_from_profile(mode_val, ot_port, json_port);

    return result;
}

std::uint8_t load_device_service(const std::filesystem::path& settings_ini, std::uint64_t address) {
    const std::lock_guard transaction(ini_transaction_mutex);
    if (!address) return 16;
    const auto key = bluetooth::format_address(address);
    const UINT value = GetPrivateProfileIntW(L"services", key.c_str(), 16, settings_ini.c_str());
    return (value <= 255 && motion::valid_sensor_service(static_cast<std::uint8_t>(value)))
               ? static_cast<std::uint8_t>(value)
               : 16;
}

bool save_invert_roll(const std::filesystem::path& settings_ini, bool invert) {
    const KeyValue kv[]{{L"invert-roll", invert ? L"1" : L"0"}};
    return atomic_update_ini(settings_ini, L"tracking", kv);
}

bool save_translation_mode(const std::filesystem::path& settings_ini, client_config::TranslationMode mode) {
    const auto v = static_cast<unsigned>(mode) <= 3u ? static_cast<unsigned>(mode) : 0u;
    const KeyValue kv[]{
        {L"translation-mode", std::to_wstring(v)},
        {L"inertial-6dof", v != 0u ? L"1" : L"0"},
    };
    return atomic_update_ini(settings_ini, L"tracking", kv);
}

bool save_sample_rate_tier(const std::filesystem::path& settings_ini, client_config::SampleRateTier tier) {
    const auto normalized = client_config::parse_sample_rate_tier(static_cast<std::uint32_t>(tier));
    const KeyValue kv[]{
        {L"sample-rate-hz", std::to_wstring(static_cast<unsigned>(normalized))},
        {L"high-refresh-100hz", normalized == client_config::SampleRateTier::hz_100 ? L"1" : L"0"},
    };
    return atomic_update_ini(settings_ini, L"tracking", kv);
}

bool save_high_refresh_100hz(const std::filesystem::path& settings_ini, bool enabled) {
    return save_sample_rate_tier(settings_ini,
                                 enabled ? client_config::SampleRateTier::hz_100
                                         : client_config::SampleRateTier::hz_50);
}

bool save_device_address(const std::filesystem::path& settings_ini, std::uint64_t address) {
    if (!address) return false;
    const KeyValue kv[]{{L"device", bluetooth::format_address(address)}};
    return atomic_update_ini(settings_ini, L"tracking", kv);
}

bool save_last_successful_device(const std::filesystem::path& settings_ini, std::uint64_t address) {
    if (!address) return false;
    const KeyValue kv[]{{L"last-successful-device", bluetooth::format_address(address)}};
    return atomic_update_ini(settings_ini, L"tracking", kv);
}

bool save_device_service(const std::filesystem::path& settings_ini, std::uint64_t address, std::uint8_t service) {
    if (!address || !motion::valid_sensor_service(service)) return false;
    const auto key = bluetooth::format_address(address);
    const KeyValue kv[]{{key.c_str(), std::to_wstring(service)}};
    return atomic_update_ini(settings_ini, L"services", kv);
}

bool save_udp_config(const std::filesystem::path& settings_ini, const telemetry::UdpConfig& cfg) {
    if (!telemetry::valid_udp_config(cfg)) return false;
    const KeyValue kv[]{
        {L"format", std::to_wstring(static_cast<unsigned>(cfg.mode))},
        {L"opentrack-port", std::to_wstring(cfg.opentrack_port)},
        {L"json-port", std::to_wstring(cfg.json_port)},
    };
    return atomic_update_ini(settings_ini, L"output", kv);
}

bool save_theme(const std::filesystem::path& settings_ini, client_config::ThemeMode mode) {
    const KeyValue kv[]{{L"theme", std::to_wstring(static_cast<unsigned>(mode))}};
    return atomic_update_ini(settings_ini, L"ui", kv);
}

bool save_language(const std::filesystem::path& settings_ini, client_config::UiLanguage lang) {
    const wchar_t* val = lang == client_config::UiLanguage::en_us ? L"en"
                       : lang == client_config::UiLanguage::zh_cn ? L"zh" : L"auto";
    const KeyValue kv[]{{L"language", val}};
    return atomic_update_ini(settings_ini, L"ui", kv);
}

bool save_close_to_tray(const std::filesystem::path& settings_ini, bool enabled) {
    const KeyValue kv[]{{L"close-to-tray", enabled ? L"1" : L"0"}};
    return atomic_update_ini(settings_ini, L"ui", kv);
}

bool save_hotkey(const std::filesystem::path& settings_ini, client_config::HotkeySpec spec) {
    if (!client_config::valid_hotkey(spec)) return false;
    const KeyValue kv[]{
        {L"kind", L"keyboard"},
        {L"modifiers", std::to_wstring(spec.modifiers)},
        {L"vk", std::to_wstring(spec.vk)},
    };
    return atomic_update_ini(settings_ini, L"hotkey", kv);
}

bool save_joystick_hotkey(const std::filesystem::path& settings_ini, const client_config::JoystickButtonSpec& spec) {
    if (!spec.valid()) return false;
    const KeyValue kv[]{
        {L"kind", L"joystick"},
        {L"joy-vid", std::to_wstring(spec.vid)},
        {L"joy-pid", std::to_wstring(spec.pid)},
        {L"joy-usage-page", std::to_wstring(spec.usage_page)},
        {L"joy-button", std::to_wstring(spec.button)},
        {L"joy-name", spec.device_name},
    };
    return atomic_update_ini(settings_ini, L"hotkey", kv);
}

bool save_recenter_sound(const std::filesystem::path& settings_ini, bool enabled) {
    const KeyValue kv[]{{L"sound", enabled ? L"1" : L"0"}};
    return atomic_update_ini(settings_ini, L"hotkey", kv);
}

bool is_run_at_logon_enabled(const std::filesystem::path& exe_path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, run_registry_path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[32768]{};
    DWORD bytes = sizeof(buffer);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key, run_value_name, nullptr, &type,
                                            reinterpret_cast<BYTE*>(buffer), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t)) return false;
    const std::wstring current(buffer);
    const std::wstring expected = logon_command_line(exe_path);
    return _wcsicmp(current.c_str(), expected.c_str()) == 0 ||
           _wcsicmp(current.c_str(), (L"\"" + exe_path.wstring() + L"\"").c_str()) == 0;
}

bool set_run_at_logon(const std::filesystem::path& exe_path, bool enabled) {
    HKEY key = nullptr;
    const DWORD access = enabled ? KEY_SET_VALUE : (KEY_SET_VALUE | KEY_QUERY_VALUE);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, run_registry_path, 0, access, &key) != ERROR_SUCCESS) return false;
    LSTATUS status = ERROR_SUCCESS;
    if (enabled) {
        const auto command = logon_command_line(exe_path);
        const DWORD bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
        status = RegSetValueExW(key, run_value_name, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()), bytes);
        RegDeleteValueW(key, legacy_run_value_name);
    } else {
        status = RegDeleteValueW(key, run_value_name);
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}
}  // namespace client_storage
