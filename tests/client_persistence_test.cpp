// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <barrier>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#include "../src/client_storage.hpp"
#include "../src/opentrack_setup.hpp"

namespace {
void check(bool holds, const char* description) {
    if (!holds) {
        std::cerr << "FAIL: " << description << '\n';
        std::exit(1);
    }
}

std::wstring query_reg_sz(const wchar_t* subkey, const wchar_t* name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return {};
    wchar_t buf[512]{};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    const LSTATUS st = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(key);
    return (st == ERROR_SUCCESS && type == REG_SZ) ? std::wstring(buf) : std::wstring{};
}

std::string read_all(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::size_t count_tmp_files(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() == L".tmp") ++count;
    }
    return count;
}
}  // namespace

int main() {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    wchar_t temp_buf[MAX_PATH]{};
    const DWORD temp_len = GetTempPathW(static_cast<DWORD>(std::size(temp_buf)), temp_buf);
    check(temp_len > 0 && temp_len < std::size(temp_buf), "locate Windows temp directory");

    const auto root = std::filesystem::path(temp_buf) /
                      (L"PodMotion.PersistenceTest." + std::to_wstring(GetCurrentProcessId()));
    const std::wstring test_reg_subkey =
        L"Software\\PodMotion.PersistenceTest." + std::to_wstring(GetCurrentProcessId());

    struct Cleanup {
        std::filesystem::path dir;
        std::wstring reg;
        ~Cleanup() {
            client_storage::set_write_fault_hook_for_test({});
            std::error_code ec;
            if (std::filesystem::exists(dir / L"podmotion.ini", ec)) {
                SetFileAttributesW((dir / L"podmotion.ini").c_str(), FILE_ATTRIBUTE_NORMAL);
            }
            std::filesystem::remove_all(dir, ec);
            RegDeleteTreeW(HKEY_CURRENT_USER, reg.c_str());
        }
    } cleanup{root, test_reg_subkey};

    std::filesystem::create_directories(root);
    const auto ini = root / L"podmotion.ini";

    // --- PM-009: Atomic multi-field hotkey persistence under step-by-step fault injection ---
    const client_config::HotkeySpec kb_spec{client_config::mod_control | client_config::mod_shift, 'R'};
    const client_config::JoystickButtonSpec joy_spec{0x045Eu, 0x02FFu, 0x0009u, 4u, L"Test Flight Stick"};

    check(client_storage::save_hotkey(ini, kb_spec), "initial keyboard hotkey saves cleanly");
    check(client_storage::save_recenter_sound(ini, true), "recenter chime toggle saves cleanly");
    check(!client_storage::load_settings(ini).high_refresh_100hz &&
              client_storage::load_settings(ini).sample_rate == client_config::SampleRateTier::hz_50,
          "sample rate defaults to 50 Hz");
    check(client_storage::save_sample_rate_tier(ini, client_config::SampleRateTier::hz_60),
          "60 Hz balanced tier saves cleanly");
    check(client_storage::load_settings(ini).sample_rate == client_config::SampleRateTier::hz_60 &&
              !client_storage::load_settings(ini).high_refresh_100hz,
          "60 Hz balanced tier round-trips without enabling 100 Hz flag");
    check(client_storage::save_high_refresh_100hz(ini, true), "100 Hz high refresh toggle saves cleanly");
    check(client_storage::load_settings(ini).high_refresh_100hz &&
              client_storage::load_settings(ini).sample_rate == client_config::SampleRateTier::hz_100,
          "100 Hz high refresh toggle round-trips");
    check(client_storage::save_high_refresh_100hz(ini, false), "50 Hz restore saves cleanly");
    check(client_storage::load_settings(ini).translation_mode == client_config::TranslationMode::off,
          "translation mode defaults to off");
    for (const auto mode : {client_config::TranslationMode::pitch_link,
                            client_config::TranslationMode::lean_latch,
                            client_config::TranslationMode::hybrid,
                            client_config::TranslationMode::off}) {
        check(client_storage::save_translation_mode(ini, mode), "translation mode saves cleanly");
        check(client_storage::load_settings(ini).translation_mode == mode, "translation mode round-trips");
    }

    // Inject write failures at every intermediate step (0..8) when switching to joystick hotkey.
    for (std::size_t fail_step = 0; fail_step <= 8; ++fail_step) {
        bool injected = false;
        client_storage::set_write_fault_hook_for_test([&](std::size_t step) {
            if (step == fail_step) {
                injected = true;
                return false;
            }
            return true;
        });
        const bool ok = client_storage::save_joystick_hotkey(ini, joy_spec);
        client_storage::set_write_fault_hook_for_test({});
        if (!injected) break;
        check(!ok, "fault-injected joystick hotkey save reports failure");
        check(count_tmp_files(root) == 0, "failed transactional INI write leaves no .tmp files");
        const auto loaded = client_storage::load_settings(ini);
        check(!loaded.use_joystick_hotkey && loaded.hotkey == kb_spec && loaded.recenter_sound,
              "failed joystick save preserves previous keyboard hotkey and sound setting intact");
    }

    check(client_storage::save_joystick_hotkey(ini, joy_spec), "unfaulted joystick hotkey save succeeds");
    {
        const auto loaded = client_storage::load_settings(ini);
        check(loaded.use_joystick_hotkey && loaded.joystick_hotkey == joy_spec && loaded.recenter_sound,
              "joystick hotkey round-trips all fields while preserving sound setting");
    }

    // Inject write failures at every intermediate step when switching back to keyboard hotkey.
    for (std::size_t fail_step = 0; fail_step <= 6; ++fail_step) {
        bool injected = false;
        client_storage::set_write_fault_hook_for_test([&](std::size_t step) {
            if (step == fail_step) {
                injected = true;
                return false;
            }
            return true;
        });
        const client_config::HotkeySpec alt_kb{client_config::mod_alt, 'C'};
        const bool ok = client_storage::save_hotkey(ini, alt_kb);
        client_storage::set_write_fault_hook_for_test({});
        if (!injected) {
            check(ok, "unfaulted keyboard save succeeds once fail_step exceeds step count");
            // Restore joystick hotkey before testing OS read-only attribute below.
            check(client_storage::save_joystick_hotkey(ini, joy_spec), "re-seed joystick hotkey");
            break;
        }
        check(!ok, "fault-injected keyboard hotkey save reports failure");
        const auto loaded = client_storage::load_settings(ini);
        check(loaded.use_joystick_hotkey && loaded.joystick_hotkey == joy_spec,
              "failed keyboard save preserves active joystick hotkey without mixing fields");
    }

    // Also verify real OS read-only attribute blocks writes cleanly without corrupting INI.
    check(SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE, "mark INI read-only");
    check(!client_storage::save_hotkey(ini, kb_spec), "read-only INI rejects hotkey overwrite");
    check(SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE, "restore INI writable attribute");
    {
        const auto loaded = client_storage::load_settings(ini);
        check(loaded.use_joystick_hotkey && loaded.joystick_hotkey == joy_spec,
              "read-only rejection leaves previous joystick binding intact");
    }

    // --- PM-010 & N-5: Transient failure + same-session retry for last_successful_device & service ---
    constexpr std::uint64_t kTestAddr = 0xAABBCCDDEEFFULL;
    client_storage::set_write_fault_hook_for_test([](std::size_t) { return false; });
    check(!client_storage::save_last_successful_device(ini, kTestAddr),
          "transient write failure on save_last_successful_device returns false");
    check(!client_storage::save_device_service(ini, kTestAddr, 14),
          "transient write failure on save_device_service returns false");
    check(client_storage::load_settings(ini).last_successful_device == 0 &&
          client_storage::load_device_service(ini, kTestAddr) == 16,
          "failed device/service saves do not mutate disk");

    client_storage::set_write_fault_hook_for_test({});
    check(client_storage::save_last_successful_device(ini, kTestAddr) &&
          client_storage::save_device_service(ini, kTestAddr, 14),
          "subsequent retry in the same session persists device and service");
    check(client_storage::load_settings(ini).last_successful_device == kTestAddr &&
          client_storage::load_device_service(ini, kTestAddr) == 14,
          "reloaded settings reflect retried last_successful_device and service");

    // Start both transactions together and check each round before the next
    // writes. The UI and the tracker update disjoint sections of the same INI.
    {
        std::barrier round(2);
        constexpr unsigned rounds = 100;
        std::jthread worker([&] {
            for (unsigned i = 0; i < rounds; ++i) {
                round.arrive_and_wait();
                check(client_storage::save_device_service(ini, kTestAddr, i % 2 ? 14 : 15), "save service concurrently");
                round.arrive_and_wait();
            }
        });
        for (unsigned i = 0; i < rounds; ++i) {
            const telemetry::UdpConfig cfg{telemetry::OutputMode::dual_stream,
                static_cast<std::uint16_t>(5000 + i), static_cast<std::uint16_t>(6000 + i)};
            round.arrive_and_wait();
            check(client_storage::save_udp_config(ini, cfg), "save ports concurrently");
            round.arrive_and_wait();
            check(client_storage::load_settings(ini).udp == cfg &&
                  client_storage::load_device_service(ini, kTestAddr) == (i % 2 ? 14 : 15),
                  "both concurrent INI transactions survive each round");
        }
        check(count_tmp_files(root) == 0, "concurrent commits leave no temporary files");
    }

    // --- PM-008: OpenTrack non-destructive profile export & registry fallback ---
    const auto docs_dir = root / L"Documents";
    const auto profile_path = docs_dir / L"opentrack-2.3" / L"PodMotion Head Tracking.ini";

    // Case 1: Fresh OpenTrack setup (no existing settings-filename) -> sets PodMotion as default.
    check(opentrack::configure_profile_ex({}, 4242, docs_dir, test_reg_subkey.c_str()) ==
              opentrack::ProfileExportResult::saved_and_selected,
          "fresh OpenTrack export writes profile and selects PodMotion default");
    check(query_reg_sz(test_reg_subkey.c_str(), L"settings-filename") == L"PodMotion Head Tracking.ini",
          "fresh OpenTrack registry default points to PodMotion Head Tracking.ini");
    check(read_all(profile_path).find("port=4242\r\n") != std::string::npos,
          "exported OpenTrack INI contains port 4242");

    // Case 2: User has an existing custom OpenTrack default ("TrackIR Pro.ini") -> must NOT overwrite it!
    const wchar_t custom_default[] = L"TrackIR Pro.ini";
    check(RegSetKeyValueW(HKEY_CURRENT_USER, test_reg_subkey.c_str(), L"settings-filename",
                          REG_SZ, custom_default, sizeof(custom_default)) == ERROR_SUCCESS,
          "seed custom OpenTrack default profile in test registry");
    check(opentrack::configure_profile_ex({}, 5310, docs_dir, test_reg_subkey.c_str()) ==
              opentrack::ProfileExportResult::saved_preserved_existing,
          "OpenTrack export preserves user's unrelated default profile");
    check(query_reg_sz(test_reg_subkey.c_str(), L"settings-filename") == L"TrackIR Pro.ini",
          "custom OpenTrack default profile remains untouched in registry");
    check(read_all(profile_path).find("port=5310\r\n") != std::string::npos,
          "PodMotion Head Tracking.ini still updates to the new UDP port");

    // Case 3: Registry write denied when default is empty -> still succeeds with saved_manual_select.
    RegDeleteTreeW(HKEY_CURRENT_USER, test_reg_subkey.c_str());
    check(opentrack::configure_profile_ex({}, 5420, docs_dir, test_reg_subkey.c_str(), true) ==
              opentrack::ProfileExportResult::saved_manual_select,
          "registry write refusal still reports profile file saved for manual selection");
    check(read_all(profile_path).find("port=5420\r\n") != std::string::npos,
          "PodMotion Head Tracking.ini is updated even when registry write is refused");

    check(client_storage::format_os_summary(L"19045", 5131u) == L"Windows 10 x64 (Build 19045.5131)",
          "format Windows 10 22H2 OS summary accurately");
    check(client_storage::format_os_summary(L"22000") == L"Windows 11 x64 (Build 22000)",
          "format Windows 11 21H2 OS summary without UBR");
    check(client_storage::format_os_summary(L"26100", 3476u) == L"Windows 11 x64 (Build 26100.3476)",
          "format Windows 11 24H2 OS summary accurately");
    check(client_storage::format_os_summary(L"") == L"Windows x64",
          "fallback cleanly on empty OS build");

    std::cout << "Client atomic INI persistence, device retry, and OpenTrack profile checks passed.\n";
    return 0;
}
