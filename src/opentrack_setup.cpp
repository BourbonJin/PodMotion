// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "opentrack_setup.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <cwchar>
#include <fstream>
#include <sstream>
#include <string_view>

#include "client_config.hpp"

namespace opentrack {
namespace {
constexpr const wchar_t* profile_file_name = L"PodMotion Head Tracking.ini";
constexpr const wchar_t* default_reg_subkey = L"Software\\opentrack-2.3\\OrganizationDefaults";
constexpr const char* default_profile_ini =
    "[modules]\r\n"
    "tracker-dll=udp\r\n"
    "protocol-dll=freetrack\r\n"
    "filter-dll=accela\r\n"
    "\r\n"
    "[udp-tracker]\r\n"
    "port=4242\r\n"
    "\r\n"
    "[proto-freetrack]\r\n"
    "used-interfaces=0\r\n"
    "\r\n"
    "[opentrack-ui]\r\n"
    "keycode-center=\r\n"
    "guid-center=\r\n"
    "button-center=-1\r\n"
    "center-at-startup=false\r\n"
    "neck-enable=false\r\n"
    "relative-translation-mode=0\r\n"
    "\r\n"
    "[migrations]\r\n"
    "last-migration-at=20220126_00~\r\n"
    "\r\n"
    "[accela-sliders]\r\n"
    "rotation-sensitivity=@Variant(\\0\\0\\0\\x7f\\0\\0\\0\\x18::options::slider_value\\0?\\xeb\\x33\\x33\\x33\\x33\\x33\\x34?\\xa9\\x99\\x99\\x99\\x99\\x99\\x9a@\\x4\\0\\0\\0\\0\\0\\0)\r\n"
    "rotation-deadzone=@Variant(\\0\\0\\0\\x7f\\0\\0\\0\\x18::options::slider_value\\0?\\xc3\\x33\\x33\\x33\\x33\\x33\\x33\\0\\0\\0\\0\\0\\0\\0\\0?\\xc9\\x99\\x99\\x99\\x99\\x99\\x9a)\r\n"
    "\r\n"
    "[opentrack-mappings]\r\n"
    "yaw-max-value=30\r\n"
    "pitch-max-value=25\r\n"
    "pitch-max-output-value=-90\r\n"
    "roll-max-value=45\r\n"
    "\r\n"
    "[spline-yaw]\r\n"
    "points=@Variant(\\0\\0\\0\\x7f\\0\\0\\0\\xfQList<QPointF>\\0\\0\\0\\0\\x4@\\x10\\0\\0\\0\\0\\0\\0@(\\0\\0\\0\\0\\0\\0@$\\0\\0\\0\\0\\0\\0@E\\0\\0\\0\\0\\0\\0@4\\0\\0\\0\\0\\0\\0@]\\0\\0\\0\\0\\0\\0@>\\0\\0\\0\\0\\0\\0@f\\x80\\0\\0\\0\\0\\0)\r\n"
    "\r\n"
    "[spline-pitch]\r\n"
    "points=@Variant(\\0\\0\\0\\x7f\\0\\0\\0\\xfQList<QPointF>\\0\\0\\0\\0\\x4@\\x10\\0\\0\\0\\0\\0\\0@(\\0\\0\\0\\0\\0\\0@$\\0\\0\\0\\0\\0\\0@H\\0\\0\\0\\0\\0\\0@2\\0\\0\\0\\0\\0\\0@]\\x80\\0\\0\\0\\0\\0@9\\0\\0\\0\\0\\0\\0@f\\x80\\0\\0\\0\\0\\0)\r\n"
    "\r\n"
    "[alt-spline-pitch]\r\n"
    "points=@Variant(\\0\\0\\0\\x7f\\0\\0\\0\\xfQList<QPointF>\\0\\0\\0\\0\\x3@\\x10\\0\\0\\0\\0\\0\\0@$\\0\\0\\0\\0\\0\\0@(\\0\\0\\0\\0\\0\\0@C\\0\\0\\0\\0\\0\\0@9\\0\\0\\0\\0\\0\\0@V\\x80\\0\\0\\0\\0\\0)\r\n";

std::filesystem::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) || !raw) return {};
    std::filesystem::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return file ? buffer.str() : std::string{};
}

bool replace_profile(const std::filesystem::path& target, std::string_view content) {
    auto temporary = target;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    file.close();
    if (file && MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary.c_str());
    return false;
}

std::wstring query_existing_default_profile(const wchar_t* subkey) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return {};
    wchar_t buf[512]{};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key, L"settings-filename", nullptr, &type,
                                            reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return {};
    std::wstring val(buf);
    while (!val.empty() && (val.back() == L' ' || val.back() == L'\t')) val.pop_back();
    return val;
}

bool is_podmotion_or_legacy_profile(const std::wstring& value) noexcept {
    if (value.empty()) return true;
    return _wcsicmp(value.c_str(), profile_file_name) == 0 ||
           _wcsicmp(value.c_str(), L"AirPods Head Tracking.ini") == 0 ||
           _wcsicmp(value.c_str(), L"AirPods DCS.ini") == 0;
}
}  // namespace

ProfileExportResult configure_profile_ex(const std::filesystem::path& app_dir,
                                         std::uint16_t port,
                                         const std::filesystem::path& docs_override,
                                         const wchar_t* reg_subkey_override,
                                         bool simulate_reg_write_denied) {
    const auto docs = docs_override.empty() ? known_folder(FOLDERID_Documents) : docs_override;
    if (docs.empty() || !telemetry::valid_port(port)) return ProfileExportResult::failed;
    const auto directory = docs / L"opentrack-2.3";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return ProfileExportResult::failed;
    const auto target = directory / profile_file_name;
    const bool existing = std::filesystem::exists(target, error);
    if (error) return ProfileExportResult::failed;
    auto contents = read_text_file(target);
    if (existing && contents.empty()) return ProfileExportResult::failed;
    bool imported_legacy = false;
    if (!existing) {
        if (docs_override.empty()) {
            const auto local = known_folder(FOLDERID_LocalAppData);
            if (!local.empty()) {
                const auto runtime = local / L"PodMotion" / L"OpenTrackRuntime";
                if (std::filesystem::is_regular_file(runtime / L".podmotion-runtime", error)) {
                    contents = read_text_file(runtime / L"ini" / profile_file_name);
                    imported_legacy = !contents.empty();
                }
            }
        }
        if (contents.empty() && !app_dir.empty()) contents = read_text_file(app_dir / L"config" / profile_file_name);
        if (contents.empty() && !app_dir.empty()) contents = read_text_file(app_dir.parent_path() / L"config" / profile_file_name);
        if (contents.empty()) contents = default_profile_ini;
    }
    if (!replace_profile(target, client_config::opentrack_udp_profile(contents, port, imported_legacy))) {
        return ProfileExportResult::failed;
    }

    const wchar_t* subkey = (reg_subkey_override && *reg_subkey_override) ? reg_subkey_override : default_reg_subkey;
    const auto current_default = query_existing_default_profile(subkey);
    if (!is_podmotion_or_legacy_profile(current_default)) {
        return ProfileExportResult::saved_preserved_existing;
    }
    if (simulate_reg_write_denied) {
        return ProfileExportResult::saved_manual_select;
    }
    constexpr DWORD profile_bytes = static_cast<DWORD>((std::char_traits<wchar_t>::length(profile_file_name) + 1) *
                                                       sizeof(wchar_t));
    if (RegSetKeyValueW(HKEY_CURRENT_USER, subkey, L"settings-filename",
                        REG_SZ, profile_file_name, profile_bytes) != ERROR_SUCCESS) {
        return ProfileExportResult::saved_manual_select;
    }
    return ProfileExportResult::saved_and_selected;
}

}  // namespace opentrack
