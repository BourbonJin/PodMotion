// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "app_metadata.hpp"
#include "backend_status.hpp"
#include "bluetooth_address.hpp"
#include "calibration_session.hpp"
#include "client_config.hpp"
#include "client_d2d.hpp"
#include "client_i18n.hpp"
#include "client_storage.hpp"
#include "client_theme.hpp"
#include "client_tray.hpp"
#include "joystick_hotkey.hpp"
#include "opentrack_setup.hpp"
#include "radio_pipe.hpp"
#include "tracker.hpp"
#include "update_check.hpp"

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using client_ui::Align;
using client_ui::Color;
using client_ui::D2DSurface;
using client_ui::Icon;
using client_ui::Palette;

enum class NavTab : std::uint8_t {
    monitor = 0,
    output = 1,
    prefs = 2,
};

enum class ActionId : int {
    none = 0,
    tab_monitor,
    tab_output,
    tab_prefs,
    lang_toggle,
    theme_cycle,

    // Monitor tab
    device_select,
    device_refresh,
    bluetooth_settings,
    show_diagnostics,
    toggle_sampling,
    recenter,
    calibrate,

    // Output tab
    mode_binary,
    mode_json,
    mode_dual,
    edit_ot_port,
    edit_json_port,
    save_port,
    copy_python,
    download_opentrack,
    config_opentrack,

    // Preferences tab
    capture_hotkey,
    rate_50hz,
    rate_60hz,
    rate_100hz,
    toggle_invert_roll,
    lean_off,
    lean_pitch,
    lean_latch,
    lean_hybrid,
    toggle_sound,
    toggle_autostart,
    toggle_close_to_tray,
    check_updates,
    copy_diagnostics,
    open_data_dir,
};

struct HitZone {
    ActionId id = ActionId::none;
    float x = 0, y = 0, w = 0, h = 0;
    bool enabled = true;
};

enum class EditingPort : std::uint8_t {
    none = 0,
    opentrack_port,
    json_port,
};

constexpr int base_w = 540;
constexpr int base_h = 440;
constexpr UINT_PTR refresh_timer = 1;
constexpr UINT_PTR startup_timer = 2;
constexpr UINT_PTR hotkey_hold_timer = 3;
constexpr UINT_PTR feedback_timer = 4;
constexpr UINT pose_available = WM_APP + 2;
constexpr UINT update_check_done = WM_APP + 3;
constexpr int center_hotkey = 1;
constexpr UINT device_menu_base = 7000;
constexpr wchar_t window_class_name[] = L"PodMotionClient";
constexpr wchar_t single_instance_mutex[] = L"Local\\PodMotion.Client.SingleInstance";

struct DumpOptions {
    std::filesystem::path bmp_path;
    bool demo_pose = false;
    bool demo_cal = false;
    NavTab tab = NavTab::monitor;
    std::optional<client_config::ThemeMode> theme_override;
    std::optional<client_config::UiLanguage> lang_override;
    std::optional<client_config::SampleRateTier> rate_override;
    UINT dpi = 192;  // 2x crisp Retina output by default for UI verification
};

std::wstring widen(const char* text, bool english) {
    const wchar_t* fallback = client_i18n::strings(english).conn_error_fallback;
    if (!text || !*text) return fallback;
    for (const UINT code_page : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)}) {
        const DWORD flags = code_page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        const int count = MultiByteToWideChar(code_page, flags, text, -1, nullptr, 0);
        if (count > 1) {
            std::wstring result(static_cast<std::size_t>(count), L'\0');
            MultiByteToWideChar(code_page, flags, text, -1, result.data(), count);
            result.pop_back();
            return result;
        }
    }
    return fallback;
}

struct ServiceProcessInfo {
    DWORD state = MAXDWORD;
    DWORD pid = 0;
};

ServiceProcessInfo query_service_process(const wchar_t* name) {
    const auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return {};
    const auto service = OpenServiceW(manager, name, SERVICE_QUERY_STATUS);
    const DWORD open_error = service ? ERROR_SUCCESS : GetLastError();
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    const bool queried = service &&
                         QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                              reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed) != FALSE;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    if (open_error == ERROR_SERVICE_DOES_NOT_EXIST) return {0, 0};
    if (!queried) return {};
    return {status.dwCurrentState, status.dwProcessId};
}

std::optional<backend_status::RuntimeSnapshot> read_runtime_snapshot(const std::filesystem::path& backend_dir) {
    std::error_code ec;
    const auto file = backend_dir / L"runtime-status.ini";
    if (!std::filesystem::is_regular_file(file, ec) || ec) return std::nullopt;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size == 0 || size > 4096) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream buf;
    buf << in.rdbuf();
    if (!in && !in.eof()) return std::nullopt;
    return backend_status::parse_runtime_status(buf.str());
}

std::wstring ascii_to_wide(std::string_view sv) {
    std::wstring out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(ch < 0x80 ? static_cast<wchar_t>(ch) : L'?');
    }
    return out;
}

bool radio_ready() {
    const auto pipe_name = active_radio_pipe();
    return WaitNamedPipeW(pipe_name.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT;
}

bool is_modifier_vk(UINT vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
           vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
}

bool is_keyboard_hotkey_down(client_config::HotkeySpec spec) {
    if ((GetAsyncKeyState(static_cast<int>(spec.vk)) & 0x8000) == 0) return false;
    if ((spec.modifiers & client_config::mod_control) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0) return false;
    if ((spec.modifiers & client_config::mod_shift) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0) return false;
    if ((spec.modifiers & client_config::mod_alt) && (GetAsyncKeyState(VK_MENU) & 0x8000) == 0) return false;
    return true;
}

struct Snapshot {
    std::optional<tracker::Update> update;
    std::wstring title;
    std::wstring detail;
    bool done = false;
    std::size_t reconnects = 0;
    bool retrying = false;
    std::uint64_t recorded_device = 0;
};

struct BackendState {
    DWORD service = MAXDWORD;
    DWORD service_pid = 0;
    bool pipe = false;
    bool legacy_present = false;
    bool rollback_flag = false;
    std::optional<backend_status::RuntimeSnapshot> runtime;
    backend_status::UiBackendStatus ui_status = backend_status::UiBackendStatus::query_failed;
    ULONGLONG expires_at = 0;

    bool ready() const noexcept { return ui_status == backend_status::UiBackendStatus::ready; }
    bool paused_by_rollback() const noexcept {
        return ui_status == backend_status::UiBackendStatus::rolled_back ||
               ui_status == backend_status::UiBackendStatus::rollback_failed;
    }
    bool needs_reboot() const noexcept {
        return ui_status == backend_status::UiBackendStatus::winusb_reboot_required ||
               ui_status == backend_status::UiBackendStatus::oem_reboot_required;
    }
};

enum class SamplingPhase { idle, connecting, centering, waiting, retrying, tracking, stopping };

class App {
public:
    App(HICON icon, bool start_minimized, UINT show_msg, UINT quit_msg, DumpOptions dump = {})
        : icon_(icon),
          show_msg_(show_msg),
          quit_msg_(quit_msg),
          taskbar_created_msg_(RegisterWindowMessageW(L"TaskbarCreated")),
          chime_wav_(client_config::build_recenter_chime_wav()),
          dump_(std::move(dump)),
          tab_(dump_.tab) {
        minimized_.store(start_minimized, std::memory_order_relaxed);
    }

    ~App() {
        update_cancel_.cancel();
        if (stop_event_) SetEvent(stop_event_);
        if (update_worker_.joinable()) update_worker_.join();
        if (worker_.joinable()) worker_.join();
        if (stop_event_) CloseHandle(stop_event_);
        unregister_center_hotkey();
        tray_.remove();
        if (port_font_) DeleteObject(port_font_);
        if (port_background_) DeleteObject(port_background_);
    }

    void setup(HWND window) {
        window_ = window;
        dpi_ = GetDpiForWindow(window);
        ChangeWindowMessageFilterEx(window_, show_msg_, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(window_, quit_msg_, MSGFLT_ALLOW, nullptr);

        exe_path_ = client_storage::executable_path();
        app_dir_ = exe_path_.parent_path();
        data_dir_ = client_storage::settings_directory(app_dir_);
        settings_path_ = data_dir_ / L"podmotion.ini";
        os_summary_ = client_storage::query_os_summary();
        settings_ = client_storage::load_settings(settings_path_);
        if (dump_.theme_override) {
            settings_.theme = *dump_.theme_override;
        }
        if (dump_.lang_override) {
            settings_.language = *dump_.lang_override;
        }
        if (dump_.rate_override) {
            settings_.sample_rate = *dump_.rate_override;
            settings_.high_refresh_100hz = (*dump_.rate_override == client_config::SampleRateTier::hz_100);
        }
        english_ = client_storage::resolve_english_ui(settings_.language);
        english_atomic_.store(english_, std::memory_order_relaxed);
        status_title_ = tr().initializing;
        logon_enabled_ = client_storage::is_run_at_logon_enabled(exe_path_);

        controls_.invert_roll.store(settings_.invert_roll, std::memory_order_relaxed);
        controls_.translation_mode.store(
            static_cast<std::uint8_t>(settings_.translation_mode),
            std::memory_order_relaxed);
        controls_.sample_interval_us.store(
            client_config::sample_rate_interval_us(settings_.sample_rate),
            std::memory_order_relaxed);
        controls_.apply_udp(settings_.udp);

        apply_theme();
        joystick_registered_ = joystick_.register_window(window_);
        if (dump_.bmp_path.empty()) {
            tray_.add(window_, icon_, L"PodMotion");
        }

        if (dump_.demo_pose) {
            setup_demo_preview_state();
        } else {
            refresh_devices();
            if (dump_.bmp_path.empty()) {
                auto_pending_ = settings_.auto_track && settings_.last_successful_device != 0 &&
                                settings_.saved_device == settings_.last_successful_device;
                SetTimer(window_, startup_timer, 1800, nullptr);
                if (auto_pending_ && can_auto_start()) start();
            }
        }
    }

    bool dump_ui_snapshot() {
        if (dump_.bmp_path.empty()) return false;
        dpi_ = dump_.dpi;
        const int pw = MulDiv(base_w, static_cast<int>(dpi_), 96);
        const int ph = MulDiv(base_h, static_cast<int>(dpi_), 96);
        if (!d2d_.begin(pw, ph, dpi_, pal_.dark)) return false;
        paint_scene();
        if (!d2d_.end()) return false;
        std::error_code ec;
        if (dump_.bmp_path.has_parent_path()) {
            std::filesystem::create_directories(dump_.bmp_path.parent_path(), ec);
        }
        return d2d_.save_bmp(dump_.bmp_path);
    }

    void handle_hotkey_capture(UINT vk) {
        if (!capturing_hotkey_) return;
        if (is_modifier_vk(vk)) return;

        if (vk == VK_ESCAPE) {
            cancel_hotkey_capture();
            return;
        }
        client_config::HotkeySpec candidate{};
        if (vk != VK_BACK) {
            std::uint32_t mods = 0;
            if (GetKeyState(VK_CONTROL) < 0) mods |= client_config::mod_control;
            if (GetKeyState(VK_SHIFT) < 0) mods |= client_config::mod_shift;
            if (GetKeyState(VK_MENU) < 0) mods |= client_config::mod_alt;
            candidate = {mods, vk};
            if (!client_config::valid_hotkey(candidate)) {
                set_hotkey_note(tr().hotkey_need_mod_err, true);
                return;
            }
            if (candidate.modifiers == client_config::mod_control && vk >= '1' && vk <= '3') {
                set_hotkey_note(tr().hotkey_tab_reserved_err, true);
                return;
            }
        }

        const bool test_ok = RegisterHotKey(window_, center_hotkey,
                                            candidate.modifiers | MOD_NOREPEAT, candidate.vk) != FALSE;
        if (!test_ok) {
            set_hotkey_note(tr().hotkey_in_use_err, true);
            return;
        }
        if (!client_storage::save_hotkey(settings_path_, candidate)) {
            UnregisterHotKey(window_, center_hotkey);
            set_hotkey_note(tr().hotkey_save_err, true);
            return;
        }
        if (!worker_.joinable()) {
            UnregisterHotKey(window_, center_hotkey);
            hotkey_registered_ = false;
        } else {
            hotkey_registered_ = true;
        }

        settings_.use_joystick_hotkey = false;
        settings_.hotkey = candidate;
        capturing_hotkey_ = false;
        set_hotkey_note(tr().hotkey_saved_note);
    }

    void handle_joystick_hotkey_capture(const client_config::JoystickButtonSpec& button) {
        if (!capturing_hotkey_ || !button.valid()) return;
        if (!client_storage::save_joystick_hotkey(settings_path_, button)) {
            set_hotkey_note(tr().hotkey_save_err, true);
            return;
        }
        unregister_center_hotkey();
        settings_.use_joystick_hotkey = true;
        settings_.joystick_hotkey = button;
        capturing_hotkey_ = false;
        set_hotkey_note(tr().hotkey_saved_note);
    }

    bool handle_key(const MSG& message) {
        const auto vk = static_cast<UINT>(message.wParam);
        const bool repeated = (message.lParam & (1L << 30)) != 0;
        if (vk == VK_F4 && GetKeyState(VK_MENU) < 0) return false;
        if (capturing_hotkey_) {
            if (!repeated) handle_hotkey_capture(vk);
            return true;
        }
        if (editing_port_ != EditingPort::none) {
            if (vk == VK_ESCAPE) { cancel_port_edit(); return true; }
            if (vk == VK_RETURN) {
                if (!repeated) commit_port_edit();
                return true;
            }
        }
        if (GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) >= 0 &&
            GetKeyState(VK_MENU) >= 0 && vk >= '1' && vk <= '3') {
            switch_tab(static_cast<NavTab>(vk - '1'));
            return true;
        }
        if (message.message == WM_SYSKEYDOWN || GetKeyState(VK_CONTROL) < 0) return false;
        if (vk == VK_TAB) {
            advance_focus(GetKeyState(VK_SHIFT) < 0);
            return true;
        }
        if (message.hwnd == port_edit_) return false;
        if (vk == VK_LEFT || vk == VK_RIGHT) return move_segment_focus(vk == VK_LEFT);
        if (vk == VK_RETURN || vk == VK_SPACE) {
            if (!repeated) activate_focused_action();
            return focus_id_ != ActionId::none;
        }
        return false;
    }

    LRESULT handle(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == show_msg_) {
            restore_window();
            return 0;
        }
        if (message == quit_msg_) {
            begin_exit();
            return 0;
        }
        if (taskbar_created_msg_ && message == taskbar_created_msg_) {
            tray_.recreate();
            return 0;
        }

        switch (message) {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(window, &ps);
                RECT client{};
                GetClientRect(window, &client);
                const int w = client.right - client.left;
                const int h = client.bottom - client.top;
                // Retry a lost target once without scheduling an endless WM_PAINT loop.
                for (int attempt = 0; attempt < 2 && d2d_.begin(w, h, dpi_, pal_.dark); ++attempt) {
                    paint_scene();
                    if (d2d_.end()) {
                        d2d_.blit_to(hdc);
                        break;
                    }
                }
                EndPaint(window, &ps);
                return 0;
            }
            case WM_MOUSEMOVE: {
                if (!mouse_tracked_) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window, 0};
                    TrackMouseEvent(&tme);
                    mouse_tracked_ = true;
                }
                const float dx = to_dip(static_cast<short>(LOWORD(lp)));
                const float dy = to_dip(static_cast<short>(HIWORD(lp)));
                const ActionId hovered = hit_test(dx, dy);
                if (hovered != hover_id_) {
                    hover_id_ = hovered;
                    invalidate_window();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                mouse_tracked_ = false;
                if (hover_id_ != ActionId::none || press_id_ != ActionId::none) {
                    hover_id_ = ActionId::none;
                    press_id_ = ActionId::none;
                    invalidate_window();
                }
                return 0;
            case WM_SETCURSOR:
                if (LOWORD(lp) == HTCLIENT) {
                    SetCursor(LoadCursorW(nullptr, hover_id_ != ActionId::none ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                break;
            case WM_LBUTTONDOWN: {
                const float dx = to_dip(static_cast<short>(LOWORD(lp)));
                const float dy = to_dip(static_cast<short>(HIWORD(lp)));
                UpdateWindow(window);
                const ActionId hit = hit_test(dx, dy);
                set_action_focus(hit);
                if (hit != ActionId::none) {
                    press_id_ = hit;
                    SetCapture(window);
                    invalidate_window();
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                const ActionId released = press_id_;
                press_id_ = ActionId::none;
                if (GetCapture() == window) ReleaseCapture();
                const float dx = to_dip(static_cast<short>(LOWORD(lp)));
                const float dy = to_dip(static_cast<short>(HIWORD(lp)));
                const ActionId hit = hit_test(dx, dy);
                invalidate_window();
                if (hit != ActionId::none && hit == released) {
                    on_action(hit);
                }
                return 0;
            }
            case WM_CAPTURECHANGED:
                press_id_ = ActionId::none;
                invalidate_window();
                return 0;
            case WM_ACTIVATE:
                if (LOWORD(wp) == WA_INACTIVE) {
                    cancel_port_edit();
                    if (capturing_hotkey_) cancel_hotkey_capture();
                }
                invalidate_window();
                break;
            case WM_CTLCOLOREDIT:
                if (reinterpret_cast<HWND>(lp) == port_edit_ && port_background_) {
                    const auto dc = reinterpret_cast<HDC>(wp);
                    SetTextColor(dc, color_ref(pal_.text_primary));
                    SetBkColor(dc, color_ref(pal_.well_bg));
                    return reinterpret_cast<LRESULT>(port_background_);
                }
                break;
            case WM_COMMAND: {
                if (port_edit_ && reinterpret_cast<HWND>(lp) == port_edit_ && HIWORD(wp) == EN_CHANGE) {
                    port_error_ = {};
                    invalidate_window();
                    return 0;
                }
                const UINT id = LOWORD(wp);
                if (id >= device_menu_base && id < device_menu_base + 200) {
                    const std::size_t idx = id - device_menu_base;
                    if (idx < devices_.size() && !worker_.joinable()) {
                        selected_device_ = static_cast<int>(idx);
                        settings_.saved_device = devices_[idx].address;
                        client_storage::save_device_address(settings_path_, settings_.saved_device);
                        if (settings_.saved_device != settings_.last_successful_device) auto_pending_ = false;
                        update_idle_device_status();
                        invalidate_window();
                    }
                    return 0;
                }
                if (id == client_tray::cmd_toggle_window) {
                    if (IsWindowVisible(window_)) hide_to_tray();
                    else restore_window();
                } else if (id == client_tray::cmd_recenter) {
                    request_center();
                } else if (id == client_tray::cmd_start_stop) {
                    if (worker_.joinable() || auto_pending_) request_stop();
                    else {
                        invalidate_backend_cache();
                        refresh_devices(true);
                        start();
                    }
                } else if (id == client_tray::cmd_exit) {
                    begin_exit();
                }
                return 0;
            }
            case client_tray::TrayIcon::callback_message:
                if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
                    restore_window();
                } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                    const bool running = worker_.joinable();
                    const bool can_start = !running && device_connected() && backend_ready();
                    tray_.show_context_menu(IsWindowVisible(window_) != FALSE, running, auto_pending_,
                                            can_start, running && !stopping_ && can_center_ && !calibrating_, english_);
                }
                return 0;
            case WM_HOTKEY:
                if (wp == center_hotkey) {
                    request_center();
                    if (!settings_.use_joystick_hotkey && can_center_ && !stopping_ && !calibrating_ &&
                        calibration_command_.load() == calibration::Command::none &&
                        is_keyboard_hotkey_down(settings_.hotkey)) {
                        keyboard_hold_active_ = true;
                        sync_hold_center();
                        SetTimer(window_, hotkey_hold_timer, 25, nullptr);
                    }
                }
                return 0;
            case WM_INPUT_DEVICE_CHANGE:
                joystick_.on_device_change(wp, lp);
                sync_hold_center();
                return 0;
            case WM_INPUT: {
                const bool was_capturing = capturing_hotkey_;
                joystick_.on_raw_input(lp, capturing_hotkey_, [&](const client_config::JoystickButtonSpec& btn) {
                    if (capturing_hotkey_) {
                        handle_joystick_hotkey_capture(btn);
                    } else if (settings_.use_joystick_hotkey && settings_.joystick_hotkey.matches_input(btn)) {
                        request_center();
                    }
                });
                if (!was_capturing) sync_hold_center();
                return DefWindowProcW(window, message, wp, lp);
            }
            case WM_TIMER:
                if (wp == refresh_timer) tick();
                else if (wp == hotkey_hold_timer) sync_hold_center();
                else if (wp == feedback_timer) {
                    KillTimer(window_, feedback_timer);
                    copied_py_ = false;
                    copied_diag_ = false;
                    transient_note_.clear();
                    invalidate_window();
                } else if (wp == startup_timer && !worker_.joinable() &&
                           (auto_pending_ || (tab_ == NavTab::monitor && IsWindowVisible(window_)))) {
                    refresh_devices();
                    if (auto_pending_ && can_auto_start()) start();
                }
                return 0;
            case pose_available: {
                std::array<int, 3> angles;
                {
                    const std::lock_guard lock(mutex_);
                    angles = latest_angles_;
                    pose_message_pending_ = false;
                }
                if ((can_center_ || calibrating_) && !stopping_ && !minimized_.load(std::memory_order_relaxed)) {
                    displayed_angles_ = angles;
                    if (tab_ == NavTab::monitor) invalidate_window();
                }
                return 0;
            }
            case update_check_done: {
                update_check::Result res{};
                {
                    const std::lock_guard lock(update_mutex_);
                    res = update_result_;
                }
                if (update_worker_.joinable()) update_worker_.join();
                update_status_ = res.status;
                update_latest_tag_ = update_check::widen_ascii_tag(res.latest_tag);
                update_release_url_ = std::move(res.release_url);
                refresh_update_note();
                invalidate_window();
                return 0;
            }
            case WM_SETTINGCHANGE:
                if (settings_.theme == client_config::ThemeMode::system_auto) {
                    apply_theme();
                    invalidate_window();
                }
                return DefWindowProcW(window, message, wp, lp);
            case WM_DPICHANGED: {
                dpi_ = HIWORD(wp);
                const auto* suggested = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                if (port_edit_) update_port_editor_layout();
                invalidate_window();
                return 0;
            }
            case WM_SIZE:
                if (wp == SIZE_MINIMIZED) {
                    hide_to_tray();
                    return 0;
                }
                if (minimized_.exchange(false, std::memory_order_relaxed)) {
                    if (worker_.joinable()) tick();
                    invalidate_window();
                }
                return DefWindowProcW(window, message, wp, lp);
            case WM_CLOSE:
                // Default: clicking 'X' exits cleanly! Only hide to tray if user explicitly opted in.
                if (!exiting_ && settings_.close_to_tray && tray_.active()) {
                    hide_to_tray();
                    return 0;
                }
                begin_exit();
                return 0;
            case WM_QUERYENDSESSION:
                return TRUE;
            case WM_ENDSESSION:
                if (wp) begin_exit();
                return 0;
            case WM_DESTROY:
                unregister_center_hotkey();
                tray_.remove();
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcW(window, message, wp, lp);
        }
        return DefWindowProcW(window, message, wp, lp);
    }

private:
    float to_dip(int px_val) const noexcept {
        return static_cast<float>(px_val) * 96.0f / static_cast<float>(dpi_);
    }

    int to_px(float dip_val) const noexcept {
        return static_cast<int>(std::lround(dip_val * static_cast<float>(dpi_) / 96.0f));
    }

    static COLORREF color_ref(Color color) noexcept {
        return RGB(std::lround(color.r * 255), std::lround(color.g * 255), std::lround(color.b * 255));
    }

    void apply_theme() {
        const bool dark = client_storage::resolve_dark_theme(settings_.theme);
        pal_ = dark ? client_ui::dark_studio_palette() : client_ui::light_modern_palette();
        client_ui::apply_window_chrome(window_, dark);
        if (port_background_) DeleteObject(port_background_);
        port_background_ = CreateSolidBrush(color_ref(pal_.well_bg));
        if (port_edit_) InvalidateRect(port_edit_, nullptr, TRUE);
    }

    void invalidate_window() noexcept {
        if (window_ && !minimized_.load(std::memory_order_relaxed)) {
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    void switch_tab(NavTab next) {
        if (tab_ == next) return;
        cancel_port_edit();
        if (capturing_hotkey_) cancel_hotkey_capture();
        tab_ = next;
        hover_id_ = ActionId::none;
        focus_id_ = tab_action(next);
        invalidate_window();
    }

    void flash_status(std::wstring msg) {
        transient_note_ = std::move(msg);
        if (window_) SetTimer(window_, feedback_timer, 2600, nullptr);
        invalidate_window();
    }

    ActionId hit_test(float dx, float dy) const noexcept {
        for (const auto& z : hit_zones_) {
            if (z.enabled && dx >= z.x && dx < z.x + z.w && dy >= z.y && dy < z.y + z.h) {
                return z.id;
            }
        }
        return ActionId::none;
    }

    void add_zone(ActionId id, float x, float y, float w, float h, bool enabled = true) {
        hit_zones_.push_back({id, x, y, w, h, enabled});
    }

    static ActionId tab_action(NavTab tab) noexcept {
        return static_cast<ActionId>(static_cast<int>(ActionId::tab_monitor) + static_cast<int>(tab));
    }

    ActionId port_action() const noexcept {
        switch (editing_port_) {
            case EditingPort::opentrack_port: return ActionId::edit_ot_port;
            case EditingPort::json_port: return ActionId::edit_json_port;
            case EditingPort::none: return ActionId::none;
        }
        return ActionId::none;
    }

    void set_action_focus(ActionId id) {
        if (editing_port_ != EditingPort::none && id != port_action() && id != ActionId::save_port)
            cancel_port_edit();
        if (capturing_hotkey_ && id != ActionId::capture_hotkey) cancel_hotkey_capture();
        focus_id_ = id;
        SetFocus(port_edit_ && id == port_action() ? port_edit_ : window_);
        invalidate_window();
    }

    void advance_focus(bool backward) {
        UpdateWindow(window_);
        const HitZone* first = nullptr;
        const HitZone* last = nullptr;
        for (const auto& zone : hit_zones_) {
            if (!zone.enabled) continue;
            if (!first) first = &zone;
            if (backward && zone.id == focus_id_ && last) {
                set_action_focus(last->id);
                return;
            }
            if (!backward && last && last->id == focus_id_) {
                set_action_focus(zone.id);
                return;
            }
            last = &zone;
        }
        if (first) set_action_focus(backward ? last->id : first->id);
    }

    void activate_focused_action() {
        UpdateWindow(window_);
        const auto zone = std::find_if(hit_zones_.begin(), hit_zones_.end(), [&](const HitZone& item) {
            return item.enabled && item.id == focus_id_;
        });
        if (zone != hit_zones_.end()) on_action(zone->id);
    }

    bool move_segment_focus(bool backward) {
        const int id = static_cast<int>(focus_id_);
        const int first_tab = static_cast<int>(ActionId::tab_monitor);
        const int first_mode = static_cast<int>(ActionId::mode_binary);
        const int first_rate = static_cast<int>(ActionId::rate_50hz);
        const int first_lean = static_cast<int>(ActionId::lean_off);
        if (id >= first_tab && id < first_tab + 3) {
            switch_tab(static_cast<NavTab>((id - first_tab + (backward ? 2 : 1)) % 3));
            return true;
        }
        if (id >= first_mode && id < first_mode + 3 && !calibrating_) {
            set_action_focus(static_cast<ActionId>(first_mode + (id - first_mode + (backward ? 2 : 1)) % 3));
            activate_focused_action();
            return true;
        }
        if (id >= first_rate && id < first_rate + 3 && !calibrating_) {
            set_action_focus(static_cast<ActionId>(first_rate + (id - first_rate + (backward ? 2 : 1)) % 3));
            activate_focused_action();
            return true;
        }
        if (id >= first_lean && id < first_lean + 4 && !calibrating_) {
            set_action_focus(static_cast<ActionId>(first_lean + (id - first_lean + (backward ? 3 : 1)) % 4));
            activate_focused_action();
            return true;
        }
        return false;
    }

    static constexpr float port_x = 396.0f;
    static constexpr float port_w = 56.0f;
    static constexpr float port_h = 26.0f;

    static float port_y(EditingPort which) noexcept {
        return which == EditingPort::json_port ? 211.0f : 143.0f;
    }

    void update_port_editor_layout() {
        const auto font = CreateFontW(-to_px(13.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
        if (font) {
            SendMessageW(port_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            if (port_font_) DeleteObject(port_font_);
            port_font_ = font;
        }
        SetWindowPos(port_edit_, nullptr, to_px(port_x + 3.0f), to_px(port_y(editing_port_) + 5.0f),
                     to_px(port_w - 6.0f), to_px(19.0f), SWP_NOZORDER | SWP_NOACTIVATE);
    }

    const client_i18n::Strings& tr() const noexcept {
        return client_i18n::strings(english_);
    }

    void begin_port_edit(EditingPort which) {
        if (editing_port_ == which || calibrating_) return;
        cancel_port_edit();
        const auto value = std::to_wstring(which == EditingPort::opentrack_port
                                               ? settings_.udp.opentrack_port : settings_.udp.json_port);
        port_edit_ = CreateWindowExW(0, L"EDIT", value.c_str(), WS_CHILD | ES_CENTER | ES_AUTOHSCROLL,
                                     0, 0, 0, 0, window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!port_edit_) {
            output_note_ = tr().port_open_failed;
            invalidate_window();
            return;
        }
        editing_port_ = which;
        focus_id_ = port_action();
        update_port_editor_layout();
        SendMessageW(port_edit_, EM_SETLIMITTEXT, 64, 0);
        SendMessageW(port_edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        ShowWindow(port_edit_, SW_SHOWNA);
        SetFocus(port_edit_);
        SendMessageW(port_edit_, EM_SETSEL, 0, -1);
        invalidate_window();
    }

    void cancel_port_edit() {
        if (editing_port_ == EditingPort::none) return;
        const bool restore_field_focus = focus_id_ == ActionId::save_port;
        if (restore_field_focus) focus_id_ = port_action();
        editing_port_ = EditingPort::none;
        port_error_ = {};
        const auto editor = port_edit_;
        port_edit_ = nullptr;
        if (GetFocus() == editor && GetActiveWindow() == window_) SetFocus(window_);
        DestroyWindow(editor);
        invalidate_window();
    }

    void reject_port_edit(std::wstring_view error) {
        port_error_ = error;
        set_action_focus(port_action());
        SendMessageW(port_edit_, EM_SETSEL, 0, -1);
    }

    void set_hotkey_note(std::wstring_view note, bool error = false) {
        hotkey_note_ = note;
        hotkey_error_ = error;
        invalidate_window();
    }

    void commit_port_edit() {
        if (!port_edit_) return;
        if (calibrating_) {
            reject_port_edit(tr().port_cal_locked);
            return;
        }
        wchar_t input[7]{};
        const int length = GetWindowTextW(port_edit_, input, static_cast<int>(std::size(input)));
        const std::wstring_view draft(input, static_cast<std::size_t>(length));
        if (draft.empty()) {
            reject_port_edit(tr().port_empty_err);
            return;
        }
        const auto value = std::wcstoul(input, nullptr, 10);
        if (draft.size() > 5 || draft.find_first_not_of(L"0123456789") != draft.npos || !telemetry::valid_port(value)) {
            reject_port_edit(tr().port_range_err);
            return;
        }
        const auto port = static_cast<std::uint16_t>(value);
        telemetry::UdpConfig candidate = settings_.udp;
        if (editing_port_ == EditingPort::opentrack_port) {
            candidate.opentrack_port = port;
        } else {
            candidate.json_port = port;
        }
        if (!telemetry::valid_udp_config(candidate)) {
            reject_port_edit(tr().port_conflict_err);
            return;
        }
        const bool ot_changed = candidate.opentrack_port != settings_.udp.opentrack_port;
        const bool changed = ot_changed || candidate.json_port != settings_.udp.json_port;
        if (changed && !apply_udp_config(candidate)) {
            reject_port_edit(tr().port_save_err);
            return;
        }
        if (ot_changed) opentrack_note_ = tr().port_ot_changed_note;
        if (candidate.opentrack_port != candidate.json_port) output_note_.clear();
        cancel_port_edit();
        invalidate_window();
    }

    bool apply_udp_config(const telemetry::UdpConfig& candidate) {
        if (!client_storage::save_udp_config(settings_path_, candidate)) return false;
        settings_.udp = candidate;
        controls_.apply_udp(candidate);
        return true;
    }

    void set_output_mode(telemetry::OutputMode mode) {
        if (calibrating_) return;
        telemetry::UdpConfig candidate = settings_.udp;
        candidate.mode = mode;
        if (!telemetry::valid_udp_config(candidate)) {
            output_note_ = tr().mode_conflict_err;
        } else if (mode != settings_.udp.mode && !apply_udp_config(candidate)) {
            output_note_ = tr().mode_save_err;
        } else {
            output_note_.clear();
        }
        invalidate_window();
    }

    void set_sample_rate(client_config::SampleRateTier tier) {
        if (calibrating_ || tier == settings_.sample_rate) return;
        if (!client_storage::save_sample_rate_tier(settings_path_, tier)) {
            system_note_ = tr().mode_save_err;
            invalidate_window();
            return;
        }
        settings_.sample_rate = tier;
        settings_.high_refresh_100hz = (tier == client_config::SampleRateTier::hz_100);
        controls_.sample_interval_us.store(
            client_config::sample_rate_interval_us(tier),
            std::memory_order_relaxed);
        system_note_.clear();
        invalidate_window();
    }

    void set_translation_mode(client_config::TranslationMode mode) {
        if (calibrating_ || settings_.translation_mode == mode) return;
        if (!client_storage::save_translation_mode(settings_path_, mode)) {
            system_note_ = tr().mode_save_err;
            invalidate_window();
            return;
        }
        settings_.translation_mode = mode;
        controls_.translation_mode.store(static_cast<std::uint8_t>(mode), std::memory_order_relaxed);
        system_note_.clear();
        invalidate_window();
    }

    void toggle_language() {
        english_ = !english_;
        english_atomic_.store(english_, std::memory_order_relaxed);
        settings_.language = english_ ? client_config::UiLanguage::en_us : client_config::UiLanguage::zh_cn;
        client_storage::save_language(settings_path_, settings_.language);
        port_error_ = {};
        output_note_.clear();
        opentrack_note_.clear();
        system_note_.clear();
        system_note_ok_ = false;
        refresh_update_note();
        transient_note_.clear();
        if (capturing_hotkey_) {
            hotkey_note_ = tr().hotkey_capture_prompt;
            hotkey_error_ = false;
        } else {
            hotkey_note_.clear();
            hotkey_error_ = false;
        }
        if (dump_.demo_pose) {
            setup_demo_preview_state();
        } else if (worker_.joinable()) {
            tick();
        } else {
            session_notice_ = false;
            refresh_devices();
        }
        invalidate_window();
    }

    void on_action(ActionId id) {
        switch (id) {
            case ActionId::tab_monitor: switch_tab(NavTab::monitor); break;
            case ActionId::tab_output: switch_tab(NavTab::output); break;
            case ActionId::tab_prefs: switch_tab(NavTab::prefs); break;
            case ActionId::show_diagnostics:
                switch_tab(NavTab::prefs);
                set_action_focus(ActionId::copy_diagnostics);
                break;
            case ActionId::lang_toggle:
                toggle_language();
                break;
            case ActionId::theme_cycle:
                settings_.theme = client_config::next_theme_mode(settings_.theme);
                client_storage::save_theme(settings_path_, settings_.theme);
                apply_theme();
                invalidate_window();
                break;
            case ActionId::device_select:
                open_device_menu();
                break;
            case ActionId::device_refresh:
                invalidate_backend_cache();
                refresh_devices(true);
                if (auto_pending_ && can_auto_start()) start();
                break;
            case ActionId::bluetooth_settings:
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", L"ms-settings:bluetooth",
                                                            nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                    flash_status(tr().open_bt_manual_note);
                break;
            case ActionId::toggle_sampling:
                if (worker_.joinable() || auto_pending_) request_stop();
                else {
                    invalidate_backend_cache();
                    refresh_devices(true);
                    start();
                }
                break;
            case ActionId::recenter:
                request_center();
                break;
            case ActionId::calibrate:
                request_calibration();
                break;
            case ActionId::mode_binary:
                set_output_mode(telemetry::OutputMode::opentrack_binary);
                break;
            case ActionId::mode_json:
                set_output_mode(telemetry::OutputMode::json_stream);
                break;
            case ActionId::mode_dual:
                set_output_mode(telemetry::OutputMode::dual_stream);
                break;
            case ActionId::edit_ot_port:
                begin_port_edit(EditingPort::opentrack_port);
                break;
            case ActionId::edit_json_port:
                begin_port_edit(EditingPort::json_port);
                break;
            case ActionId::save_port:
                commit_port_edit();
                break;
            case ActionId::copy_python:
                if (client_ui::copy_text_to_clipboard(window_, app_meta::build_python_udp_example(settings_.udp.json_port))) {
                    copied_py_ = true;
                    if (window_) SetTimer(window_, feedback_timer, 2200, nullptr);
                    invalidate_window();
                } else {
                    output_note_ = tr().clipboard_err;
                    invalidate_window();
                }
                break;
            case ActionId::download_opentrack:
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", app_meta::opentrack_download_url,
                                                            nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                    opentrack_note_ = tr().browser_err;
                    invalidate_window();
                }
                break;
            case ActionId::config_opentrack:
                configure_opentrack_ui();
                break;
            case ActionId::capture_hotkey:
                if (capturing_hotkey_) cancel_hotkey_capture();
                else begin_hotkey_capture();
                break;
            case ActionId::rate_50hz:
                set_sample_rate(client_config::SampleRateTier::hz_50);
                break;
            case ActionId::rate_60hz:
                set_sample_rate(client_config::SampleRateTier::hz_60);
                break;
            case ActionId::rate_100hz:
                set_sample_rate(client_config::SampleRateTier::hz_100);
                break;
            case ActionId::toggle_invert_roll:
                settings_.invert_roll = !settings_.invert_roll;
                controls_.invert_roll.store(settings_.invert_roll, std::memory_order_relaxed);
                client_storage::save_invert_roll(settings_path_, settings_.invert_roll);
                invalidate_window();
                break;
            case ActionId::lean_off:
                set_translation_mode(client_config::TranslationMode::off);
                break;
            case ActionId::lean_pitch:
                set_translation_mode(client_config::TranslationMode::pitch_link);
                break;
            case ActionId::lean_latch:
                set_translation_mode(client_config::TranslationMode::lean_latch);
                break;
            case ActionId::lean_hybrid:
                set_translation_mode(client_config::TranslationMode::hybrid);
                break;
            case ActionId::toggle_sound:
                settings_.recenter_sound = !settings_.recenter_sound;
                client_storage::save_recenter_sound(settings_path_, settings_.recenter_sound);
                if (settings_.recenter_sound) play_recenter_sound();
                invalidate_window();
                break;
            case ActionId::toggle_autostart: {
                const bool next = !logon_enabled_;
                if (client_storage::set_run_at_logon(exe_path_, next)) {
                    logon_enabled_ = next;
                    system_note_ = L"";
                    system_note_ok_ = false;
                } else {
                    system_note_ = tr().autostart_err;
                    system_note_ok_ = false;
                }
                invalidate_window();
                break;
            }
            case ActionId::toggle_close_to_tray:
                settings_.close_to_tray = !settings_.close_to_tray;
                client_storage::save_close_to_tray(settings_path_, settings_.close_to_tray);
                invalidate_window();
                break;
            case ActionId::check_updates:
                handle_check_updates();
                break;
            case ActionId::copy_diagnostics:
                if (client_ui::copy_text_to_clipboard(window_, build_diagnostics_summary())) {
                    copied_diag_ = true;
                    if (window_) SetTimer(window_, feedback_timer, 2200, nullptr);
                    invalidate_window();
                } else {
                    system_note_ = tr().clipboard_err;
                    system_note_ok_ = false;
                    invalidate_window();
                }
                break;
            case ActionId::open_data_dir:
                if (!data_dir_.empty()) {
                    ShellExecuteW(window_, L"open", data_dir_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                break;
            case ActionId::none:
                break;
        }
    }

    void open_device_menu() {
        if (worker_.joinable()) return;
        if (devices_.empty()) {
            invalidate_backend_cache();
            refresh_devices();
            if (devices_.empty()) return;
        }
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const auto& s = tr();
        for (std::size_t i = 0; i < devices_.size() && i < 200; ++i) {
            const auto& dev = devices_[i];
            const std::wstring item = dev.name + (dev.connected ? s.menu_connected_suffix : s.menu_disconnected_suffix);
            UINT flags = MF_STRING;
            if (static_cast<int>(i) == selected_device_) flags |= MF_CHECKED;
            AppendMenuW(menu, flags, device_menu_base + static_cast<UINT>(i), item.c_str());
        }
        POINT pt{to_px(20.0f), to_px(108.0f)};
        ClientToScreen(window_, &pt);
        TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window_, nullptr);
        DestroyMenu(menu);
    }

    void configure_opentrack_ui() {
        if (calibrating_ || !telemetry::sends_opentrack_binary(settings_.udp.mode)) return;
        const auto& s = tr();
        const auto ot_res = opentrack::configure_profile_ex(app_dir_, settings_.udp.opentrack_port);
        if (ot_res == opentrack::ProfileExportResult::failed) {
            opentrack_note_ = s.ot_write_err;
        } else {
            const wchar_t* suffix = ot_res == opentrack::ProfileExportResult::saved_preserved_existing
                ? s.ot_write_preserved_suffix
                : (ot_res == opentrack::ProfileExportResult::saved_manual_select
                       ? s.ot_write_manual_suffix
                       : s.ot_write_ok_suffix);
            opentrack_note_ = std::wstring(s.ot_write_ok_prefix) +
                              std::to_wstring(settings_.udp.opentrack_port) +
                              suffix;
        }
        invalidate_window();
    }

    std::wstring build_diagnostics_summary() {
        const auto backend = query_backend();
        const std::wstring b_text = backend.service == SERVICE_RUNNING ? L"running" :
                                    backend.service == 0 ? L"not-installed" :
                                    backend.service == SERVICE_STOPPED ? L"stopped" :
                                    backend.service == MAXDWORD ? L"query-failed" : L"unavailable";
        const std::wstring phase_text = backend.runtime
            ? ascii_to_wide(backend_status::phase_name(backend.runtime->phase))
            : std::wstring{};
        const std::wstring stage_text = backend.runtime
            ? ascii_to_wide(backend.runtime->stage)
            : std::wstring{};
        std::uint64_t addr = 0;
        std::wstring dev_name;
        const bool paired = !devices_.empty();
        bool connected = false;
        if (selected_device_ >= 0 && static_cast<std::size_t>(selected_device_) < devices_.size()) {
            const auto& d = devices_[static_cast<std::size_t>(selected_device_)];
            addr = d.address;
            dev_name = d.name;
            connected = d.connected;
        }
        const auto backend_dir = backend_install_directory();
        const auto log_file = backend_dir / L"radio-service.log";
        std::error_code ec;
        const bool current_missing = !std::filesystem::exists(log_file, ec) && !ec;
        std::ifstream service_log(current_missing ? backend_dir / L"radio-service.prev.log" : log_file,
                                  std::ios::binary);
        return app_meta::build_redacted_diagnostics({
            os_summary_, b_text, phase_text, stage_text,
            backend.pipe,
            backend.rollback_flag || backend.paused_by_rollback(),
            backend.needs_reboot(),
            backend.legacy_present,
            paired, connected, addr, dev_name, last_update_.service,
            last_update_.rate, static_cast<long long>(last_update_.longest_gap.count()),
            reconnects_, last_update_.yaw_drift_rate, settings_.udp,
            static_cast<unsigned>(settings_.sample_rate), last_update_.udp_error,
            static_cast<std::uint8_t>(settings_.translation_mode), last_update_.sampling,
        }, service_log ? &service_log : nullptr);
    }

    void register_center_hotkey() {
        unregister_center_hotkey();
        if (settings_.use_joystick_hotkey) return;
        hotkey_registered_ = RegisterHotKey(window_, center_hotkey,
                                            settings_.hotkey.modifiers | MOD_NOREPEAT,
                                            settings_.hotkey.vk) != FALSE;
    }

    void unregister_center_hotkey() {
        if (hotkey_registered_ && window_) UnregisterHotKey(window_, center_hotkey);
        hotkey_registered_ = false;
    }

    void begin_hotkey_capture() {
        if (calibrating_) return;
        capturing_hotkey_ = true;
        unregister_center_hotkey();
        sync_hold_center();
        set_hotkey_note(tr().hotkey_capture_prompt);
    }

    void cancel_hotkey_capture() {
        capturing_hotkey_ = false;
        if (worker_.joinable()) register_center_hotkey();
        sync_hold_center();
        set_hotkey_note(L"");
    }

    void sync_hold_center() {
        const bool active = can_center_ && !stopping_ && !calibrating_ &&
                            calibration_command_.load() == calibration::Command::none &&
                            !capturing_hotkey_;
        bool held = false;
        if (active) {
            if (settings_.use_joystick_hotkey && settings_.joystick_hotkey.valid()) {
                held = joystick_.is_pressed(settings_.joystick_hotkey);
                keyboard_hold_active_ = false;
            } else if (keyboard_hold_active_) {
                held = is_keyboard_hotkey_down(settings_.hotkey);
                if (!held) keyboard_hold_active_ = false;
            }
        } else {
            keyboard_hold_active_ = false;
        }
        if (!keyboard_hold_active_ && window_) KillTimer(window_, hotkey_hold_timer);
        const bool was_held = holding_center_;
        holding_center_ = held;
        controls_.hold_center.store(held, std::memory_order_relaxed);
        if (held && !was_held) {
            controls_.recenter.store(true, std::memory_order_relaxed);
        }
    }

    void play_recenter_sound() const {
        if (!settings_.recenter_sound || chime_wav_.empty()) return;
        PlaySoundW(reinterpret_cast<LPCWSTR>(chime_wav_.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }

    void hide_to_tray() {
        cancel_port_edit();
        if (capturing_hotkey_) cancel_hotkey_capture();
        if (!tray_.active()) return;
        minimized_.store(true, std::memory_order_relaxed);
        ShowWindow(window_, SW_HIDE);
    }

    void restore_window() {
        if (!window_) return;
        minimized_.store(false, std::memory_order_relaxed);
        ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(window_);
        if (worker_.joinable()) tick();
        else refresh_devices();
        invalidate_window();
    }

    void begin_exit() {
        exiting_ = true;
        capturing_hotkey_ = false;
        cancel_port_edit();
        KillTimer(window_, startup_timer);
        auto_pending_ = false;
        if (worker_.joinable()) request_stop();
        else DestroyWindow(window_);
    }

    void invalidate_backend_cache() { backend_cache_.expires_at = 0; }

    BackendState query_backend() {
        if (dump_.demo_pose) {
            BackendState demo{};
            demo.service = SERVICE_RUNNING;
            demo.pipe = true;
            demo.ui_status = backend_status::UiBackendStatus::ready;
            demo.expires_at = ULONGLONG(-1);
            return demo;
        }
        const auto now = GetTickCount64();
        if (now < backend_cache_.expires_at) return backend_cache_;
        const auto svc = query_service_process(podmotion_radio_service);
        const bool pipe = svc.state == SERVICE_RUNNING && radio_ready();
        const DWORD legacy_state = svc.state == 0 ? query_service_process(legacy_airpods_dcs_radio_service).state : 0;
        const bool legacy = legacy_state != 0 && legacy_state != MAXDWORD;

        const auto backend_dir = backend_install_directory();
        std::error_code ec;
        const bool rollback = std::filesystem::is_regular_file(backend_dir / L"rollback.flag", ec);
        ec.clear();
        const bool winusb_reboot = std::filesystem::is_regular_file(backend_dir / L"reboot-required.flag", ec);
        ec.clear();
        const bool oem_reboot = std::filesystem::is_regular_file(backend_dir / L"oem-reboot-required.flag", ec);
        auto runtime = read_runtime_snapshot(backend_dir);

        const backend_status::ObservedBackend obs{
            svc.state, svc.pid, pipe, legacy, rollback, winusb_reboot, oem_reboot, runtime,
        };
        const auto ui_status = backend_status::resolve_ui_status(obs);
        backend_cache_ = {
            svc.state, svc.pid, pipe, legacy, rollback,
            std::move(runtime), ui_status, now + 1500,
        };
        return backend_cache_;
    }

    bool device_connected() const {
        return selected_device_ >= 0 &&
               static_cast<std::size_t>(selected_device_) < devices_.size() &&
               devices_[static_cast<std::size_t>(selected_device_)].connected;
    }

    bool backend_ready() {
        return query_backend().ready();
    }

    bool can_auto_start() {
        if (!backend_ready() || !device_connected()) return false;
        const auto& dev = devices_[static_cast<std::size_t>(selected_device_)];
        return dev.address == settings_.last_successful_device;
    }

    void update_idle_device_status() {
        const auto& s = tr();
        if (device_connected()) {
            status_title_ = s.idle_ready_title;
            status_detail_ = s.idle_ready_detail;
            tray_.set_tooltip(s.tray_ready);
        } else if (devices_.empty()) {
            status_title_ = s.idle_unpaired_title;
            status_detail_ = s.idle_unpaired_detail;
            tray_.set_tooltip(s.tray_unpaired);
        } else {
            status_title_ = s.idle_disconnected_title;
            status_detail_ = s.idle_disconnected_detail;
            tray_.set_tooltip(s.tray_disconnected);
        }
    }

    void refresh_devices(bool clear_session_notice = false) {
        if (worker_.joinable()) return;
        if (clear_session_notice) session_notice_ = false;
        const auto& s = tr();
        const auto backend = query_backend();
        device_query_failed_ = false;
        if (!backend.ready()) {
            devices_.clear();
            selected_device_ = -1;
            session_notice_ = false;
            switch (backend.ui_status) {
                case backend_status::UiBackendStatus::query_failed:
                    status_title_ = s.backend_query_failed_title;
                    status_detail_ = s.backend_query_failed_detail;
                    break;
                case backend_status::UiBackendStatus::legacy_present:
                    status_title_ = s.backend_legacy_title;
                    status_detail_ = s.backend_legacy_detail;
                    break;
                case backend_status::UiBackendStatus::oem_reboot_required:
                    status_title_ = s.backend_oem_reboot_title;
                    status_detail_ = s.backend_oem_reboot_detail;
                    break;
                case backend_status::UiBackendStatus::rollback_failed:
                    status_title_ = s.backend_rollback_failed_title;
                    status_detail_ = s.backend_rollback_failed_detail;
                    break;
                case backend_status::UiBackendStatus::rolled_back:
                    status_title_ = s.backend_rolled_back_title;
                    status_detail_ = s.backend_rolled_back_detail;
                    break;
                case backend_status::UiBackendStatus::winusb_reboot_required:
                    status_title_ = s.backend_winusb_reboot_title;
                    status_detail_ = s.backend_winusb_reboot_detail;
                    break;
                case backend_status::UiBackendStatus::not_installed:
                    status_title_ = s.backend_missing_title;
                    status_detail_ = s.backend_missing_detail;
                    break;
                case backend_status::UiBackendStatus::stopped:
                    status_title_ = s.backend_stopped_title;
                    status_detail_ = s.backend_stopped_detail;
                    break;
                case backend_status::UiBackendStatus::waiting_adapter:
                    status_title_ = s.backend_adapter_wait_title;
                    status_detail_ = s.backend_adapter_wait_detail;
                    break;
                case backend_status::UiBackendStatus::retrying:
                    status_title_ = s.backend_retrying_title;
                    status_detail_ = s.backend_retrying_detail;
                    break;
                case backend_status::UiBackendStatus::enumerating:
                    status_title_ = s.backend_pipe_wait_title;
                    status_detail_ = s.backend_pipe_wait_detail;
                    break;
                case backend_status::UiBackendStatus::transitioning:
                case backend_status::UiBackendStatus::ready:
                    status_title_ = s.backend_transition_title;
                    status_detail_ = s.backend_transition_detail;
                    break;
            }
            tray_.set_tooltip(s.tray_wait_backend);
            invalidate_window();
            return;
        }
        const auto previous = (selected_device_ >= 0 && static_cast<std::size_t>(selected_device_) < devices_.size())
                                  ? devices_[static_cast<std::size_t>(selected_device_)].address
                                  : 0;
        try {
            devices_ = tracker::devices();
            std::vector<bluetooth::DeviceSummary> summaries;
            summaries.reserve(devices_.size());
            int saved_index = -1;
            for (const auto& device : devices_) {
                if (device.address == settings_.saved_device)
                    saved_index = static_cast<int>(summaries.size());
                summaries.push_back({device.address, device.name, device.connected});
            }
            selected_device_ = (auto_pending_ || saved_index >= 0) ? saved_index :
                bluetooth::select_preferred_device(summaries, previous, settings_.saved_device);
            if (!session_notice_) update_idle_device_status();
        } catch (const std::exception&) {
            devices_.clear();
            selected_device_ = -1;
            device_query_failed_ = true;
            status_title_ = s.dev_list_failed_title;
            status_detail_ = s.dev_list_failed_detail;
            tray_.set_tooltip(s.tray_read_error);
        }
        invalidate_window();
    }

    void publish(Snapshot value) {
        const std::lock_guard lock(mutex_);
        snapshot_ = std::move(value);
    }

    void publish_pose(const std::array<double, 6>& pose) {
        if (minimized_.load(std::memory_order_relaxed)) return;
        const std::array<int, 3> angles{
            static_cast<int>(std::lround(pose[3] * 10)),
            static_cast<int>(std::lround(pose[4] * 10)),
            static_cast<int>(std::lround(pose[5] * 10)),
        };
        const std::lock_guard lock(mutex_);
        if (angles == latest_angles_) return;
        latest_angles_ = angles;
        if (!pose_message_pending_) pose_message_pending_ = PostMessageW(window_, pose_available, 0, 0) != 0;
    }

    void publish_calibration(calibration::Notice value) {
        const std::lock_guard lock(mutex_);
        calibration_notice_ = std::move(value);
    }

    void work(std::uint64_t address) {
        const auto worker_tr = [this]() -> const client_i18n::Strings& {
            return client_i18n::strings(english_atomic_.load(std::memory_order_relaxed));
        };
        try {
            const auto default_axes = [] {
                return head_pose::calibrate({-0.425, 0.898, 0.117}, {0.275, 0.115, -0.954});
            };
            const auto path = client_storage::calibration_path(data_dir_);
            head_pose::Axes axes = default_axes();
            if (std::filesystem::is_regular_file(path)) {
                try {
                    axes = tracker::load_axes(path);
                } catch (const std::exception&) {
                    const auto& s = worker_tr();
                    publish_calibration({s.missing_axes_title, s.missing_axes_detail,
                                         {}, Clock::now() + 8s, 0, 0, 0.0f, false, false});
                }
            }
            std::uint8_t preferred_service = client_storage::load_device_service(settings_path_, address);
            std::uint8_t persisted_service = preferred_service;
            std::size_t reconnects = 0;
            tracker::Update accumulated{};
            bool recorded_success = false;
            std::uint64_t saved_success_device = 0;
            Clock::time_point next_success_save_at{};
            Clock::time_point next_service_save_at{};
            bool reopen_silent_channel = true;

            while (WaitForSingleObject(stop_event_, 0) == WAIT_TIMEOUT) {
                bool tracked = false;
                bool interrupted_stream = false;
                tracker::Update current{};
                calibration::Session calibration_session(data_dir_, stop_event_, calibration_command_,
                                                         english_atomic_,
                                                         [&](calibration::Notice notice) {
                                                             publish_calibration(std::move(notice));
                                                         });
                try {
                    tracker::bridge(
                        address, axes, 0, stop_event_,
                        [&](const tracker::Update& update) {
                            const auto report_now = Clock::now();
                            if (!recorded_success && update.state == tracker::State::tracking &&
                                update.packets > 0 && report_now >= next_success_save_at) {
                                if (client_storage::save_last_successful_device(settings_path_, address)) {
                                    recorded_success = true;
                                    saved_success_device = address;
                                } else {
                                    next_success_save_at = report_now + 2s;
                                }
                            }
                            if (update.first_frame && motion::valid_sensor_service(update.service) && update.service != persisted_service) {
                                preferred_service = update.service;
                                if (report_now >= next_service_save_at) {
                                    if (client_storage::save_device_service(settings_path_, address, update.service)) {
                                        persisted_service = update.service;
                                    } else {
                                        next_service_save_at = report_now + 2s;
                                    }
                                }
                            }
                            if (update.state != tracker::State::tracking && tracked) {
                                calibration_session.interrupt();
                                if (update.state == tracker::State::waiting) interrupted_stream = true;
                            }
                            current = update;
                            auto total = current;
                            total.packets += accumulated.packets;
                            total.recenters += accumulated.recenters;
                            total.longest_gap = std::max(total.longest_gap, accumulated.longest_gap);
                            if (current.first_frame && accumulated.last_frame) {
                                const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    *current.first_frame - *accumulated.last_frame);
                                total.longest_gap = std::max(total.longest_gap, gap);
                            }
                            if (current.state == tracker::State::tracking) {
                                if (!tracked) {
                                    if (accumulated.packets) ++reconnects;
                                    tracked = true;
                                } else if (interrupted_stream) {
                                    ++reconnects;
                                    interrupted_stream = false;
                                }
                            }
                            publish({total, {}, {}, false, reconnects, false, saved_success_device});
                        },
                        &controls_,
                        [&](const motion::Rotation& q, Clock::time_point now) -> tracker::SampleFeedback {
                            const bool calibrating = calibration_session.on_sample(q, now, axes);
                            return {calibrating, calibration_session.locked_neutral()};
                        },
                        [&](const auto& pose) { publish_pose(pose); },
                        preferred_service, reopen_silent_channel);
                } catch (const tracker::PoseUnavailable& e) {
                    const auto& s = worker_tr();
                    if (e.reason == tracker::PoseUnavailable::Reason::services_exhausted && !accumulated.packets) {
                        if (!e.had_battery) {
                            publish({{}, s.no_pose_title, s.no_pose_detail, true, reconnects, false, saved_success_device});
                            return;
                        }
                        preferred_service = persisted_service;
                        publish({{}, s.waiting_wear_pose_title, s.waiting_wear_pose_detail,
                                 false, reconnects, true, saved_success_device});
                        WaitForSingleObject(stop_event_, 2000);
                        continue;
                    }
                    reopen_silent_channel = false;
                    publish({{}, s.reconnecting_title, s.reconnecting_pose_detail,
                             false, reconnects, true, saved_success_device});
                    WaitForSingleObject(stop_event_, 400);
                } catch (const std::system_error& e) {
                    calibration_session.interrupt();
                    const int code = e.code().value();
                    const bool disconnected = code == ERROR_DEVICE_NOT_CONNECTED || code == ERROR_BROKEN_PIPE ||
                        code == ERROR_PIPE_NOT_CONNECTED || code == ERROR_NO_DATA || code == ERROR_SUCCESS ||
                        code == ERROR_FILE_NOT_FOUND;
                    const bool retry = disconnected || code == ERROR_RETRY || code == ERROR_BUSY ||
                        code == ERROR_SEM_TIMEOUT || code == ERROR_CONNECTION_REFUSED || code == ERROR_TIMEOUT ||
                        code == ERROR_IO_DEVICE || code == ERROR_OPERATION_ABORTED;
                    if (!retry) throw;
                    if (current.first_frame && accumulated.last_frame) {
                        const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
                            *current.first_frame - *accumulated.last_frame);
                        accumulated.longest_gap = std::max(accumulated.longest_gap, gap);
                    }
                    if (current.last_frame) accumulated.last_frame = current.last_frame;
                    accumulated.packets += current.packets;
                    accumulated.recenters += current.recenters;
                    accumulated.longest_gap = std::max(accumulated.longest_gap, current.longest_gap);
                    controls_.recenter.store(false, std::memory_order_relaxed);
                    const auto& s = worker_tr();
                    publish({{}, s.reconnecting_title,
                             code == ERROR_BUSY ? s.reconnecting_busy_detail : s.reconnecting_wear_detail,
                             false, reconnects, true, saved_success_device});
                    WaitForSingleObject(stop_event_, 2000);
                }
            }
        } catch (const tracker::Cancelled&) {
            // Normal user stop.
        } catch (const std::system_error& e) {
            const bool en = english_atomic_.load(std::memory_order_relaxed);
            const auto& s = client_i18n::strings(en);
            switch (e.code().value()) {
                case ERROR_FILE_NOT_FOUND:
                    publish({{}, s.err_backend_down_title, s.err_backend_down_detail, true});
                    return;
                case ERROR_ACCESS_DENIED:
                    publish({{}, s.err_pipe_untrusted_title, s.err_pipe_untrusted_detail, true});
                    return;
                case ERROR_BUSY:
                    publish({{}, s.err_channel_busy_title, s.err_channel_busy_detail, true});
                    return;
                case ERROR_DEVICE_NOT_CONNECTED:
                    publish({{}, s.err_headset_disc_title, s.err_headset_disc_detail, true});
                    return;
                default:
                    publish({{}, s.err_aborted_title, widen(e.what(), en) + L" (" + std::to_wstring(e.code().value()) + L")", true});
                    return;
            }
        } catch (const std::exception& e) {
            const bool en = english_atomic_.load(std::memory_order_relaxed);
            publish({{}, client_i18n::strings(en).err_aborted_title, widen(e.what(), en), true});
            return;
        }
        const auto& s = worker_tr();
        publish({{}, s.stopped_title, s.stopped_detail, true});
    }

    void start() {
        if (worker_.joinable() || !device_connected() || !backend_ready()) return;
        const auto& s = tr();
        const auto address = devices_[static_cast<std::size_t>(selected_device_)].address;
        if (settings_.saved_device != address) {
            settings_.saved_device = address;
            client_storage::save_device_address(settings_path_, address);
        }

        auto_pending_ = false;
        stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop_event_) {
            status_title_ = s.start_failed_title;
            status_detail_ = s.start_failed_detail;
            session_notice_ = true;
            invalidate_window();
            return;
        }

        sampling_phase_ = SamplingPhase::connecting;
        session_notice_ = false;
        last_update_ = {};
        reconnects_ = 0;
        centered_until_ = 0;
        holding_center_ = false;
        keyboard_hold_active_ = false;
        controls_.recenter.store(false, std::memory_order_relaxed);
        controls_.hold_center.store(false, std::memory_order_relaxed);
        controls_.apply_udp(settings_.udp);
        calibration_command_.store(calibration::Command::none);
        publish_calibration({});

        publish({{}, s.connecting_title, s.connecting_detail, false});
        try {
            if (!SetTimer(window_, refresh_timer, 150, nullptr)) throw std::runtime_error("Timer failed");
            worker_ = std::thread(&App::work, this, address);
        } catch (...) {
            KillTimer(window_, refresh_timer);
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
            sampling_phase_ = SamplingPhase::idle;
            status_title_ = s.start_failed_title;
            status_detail_ = s.start_failed_detail;
            session_notice_ = true;
            invalidate_window();
            return;
        }
        if (!capturing_hotkey_) register_center_hotkey();
        tick();
        invalidate_window();
    }

    void request_center() {
        if (can_center_ && !stopping_ && !calibrating_ &&
            calibration_command_.load() == calibration::Command::none) {
            controls_.recenter.store(true, std::memory_order_relaxed);
        }
    }

    void request_calibration() {
        if ((!can_center_ && !calibrating_) || stopping_ ||
            calibration_command_.load() != calibration::Command::none) return;
        calibration_command_.store(calibrating_ ? calibration::Command::cancel : calibration::Command::start);
        invalidate_window();
    }

    void request_stop() {
        if (auto_pending_) {
            auto_pending_ = false;
            refresh_devices(true);
            return;
        }
        if (!worker_.joinable() || stopping_) return;
        const auto& s = tr();
        stopping_ = true;
        sampling_phase_ = SamplingPhase::stopping;
        displayed_angles_.reset();
        sync_hold_center();
        SetEvent(stop_event_);
        status_title_ = s.stopping_title;
        status_detail_ = s.stopping_detail;
        invalidate_window();
    }

    void tick() {
        if (!worker_.joinable()) return;
        const auto& s = tr();
        Snapshot state;
        calibration::Notice cal;
        std::array<int, 3> angles;
        {
            const std::lock_guard lock(mutex_);
            state = snapshot_;
            cal = calibration_notice_;
            angles = latest_angles_;
        }
        const auto now = GetTickCount64();
        if (state.recorded_device != 0) {
            settings_.last_successful_device = state.recorded_device;
        }
        if (state.update) {
            if (state.update->recenters > last_update_.recenters) {
                centered_until_ = now + 1200;
                play_recenter_sound();
            }
            last_update_ = *state.update;
        }
        reconnects_ = std::max(reconnects_, state.reconnects);
        const bool tracking = state.update && state.update->state == tracker::State::tracking;
        const bool calibrating = !state.done && cal.running;
        if (can_center_ != tracking || calibrating_ != calibrating) {
            can_center_ = tracking;
            calibrating_ = calibrating;
            sync_hold_center();
        }
        active_calibration_ = cal;

        if (state.done) {
            worker_.join();
            KillTimer(window_, refresh_timer);
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
            session_notice_ = !stopping_;
            stopping_ = false;
            sampling_phase_ = SamplingPhase::idle;
            displayed_angles_.reset();
            unregister_center_hotkey();
            sync_hold_center();
            invalidate_backend_cache();
            tray_.set_tooltip(s.tray_stopped);
            if (exiting_) {
                DestroyWindow(window_);
                return;
            }
            if (!state.title.empty()) {
                status_title_ = state.title;
                status_detail_ = state.detail;
            }
            invalidate_window();
            return;
        }

        const auto pct = [](std::optional<unsigned> v) { return v ? std::to_wstring(*v) + L"%" : L"—"; };
        const auto bat = last_update_.battery;
        if (tracking) {
            tray_.set_tooltip(std::wstring(s.tray_tracking_prefix) + pct(bat.left) + L" / R " + pct(bat.right) + L")");
        } else {
            tray_.set_tooltip(s.tray_connecting);
        }

        if (stopping_ || minimized_.load(std::memory_order_relaxed)) return;

        if (tracking) sampling_phase_ = SamplingPhase::tracking;
        else if (!state.update) sampling_phase_ = state.retrying
            ? SamplingPhase::retrying : SamplingPhase::connecting;
        else sampling_phase_ = state.update->state == tracker::State::centering
            ? SamplingPhase::centering : SamplingPhase::waiting;

        const bool show_cal_result = Clock::now() < cal.until;
        if (calibrating_) {
            const auto left = std::max(0s, std::chrono::ceil<std::chrono::seconds>(cal.until - Clock::now()));
            status_title_ = cal.title;
            status_detail_ = english_
                ? (cal.detail + L"  " + std::to_wstring(left.count()) + L"s left.")
                : (cal.detail + L"  剩余 " + std::to_wstring(left.count()) + L" 秒。");
            displayed_angles_ = angles;
        } else if (tracking) {
            displayed_angles_ = angles;
            if (show_cal_result) {
                status_title_ = cal.title;
                status_detail_ = cal.detail;
            } else {
                status_title_ = holding_center_ ? s.hold_zero_title
                              : (now < centered_until_ ? s.centered_title : s.tracking_live_title);
                status_detail_ = holding_center_ ? s.hold_zero_detail
                               : last_update_.udp_error != 0 ? s.udp_send_blocked_note
                               : last_update_.sampling.still_50hz ? s.sampling_still_50hz : s.tracking_live_detail;
            }
        } else {
            displayed_angles_.reset();
            if (sampling_phase_ == SamplingPhase::centering) {
                status_title_ = s.centering_ref_title;
                status_detail_ = s.centering_ref_detail;
            } else if (state.update) {
                status_title_ = s.waiting_frames_title;
                status_detail_ = s.waiting_frames_detail;
            } else if (!state.retrying) {
                status_title_ = s.connecting_title;
                status_detail_ = s.connecting_detail;
            } else if (!state.title.empty()) {
                status_title_ = state.title;
                status_detail_ = state.detail;
            }
            if (show_cal_result && !cal.title.empty())
                status_detail_ += (english_ ? L" " : L" ") + cal.title + (english_ ? L"." : L"。");
        }
        invalidate_window();
    }

    void setup_demo_preview_state() {
        const auto& s = tr();
        devices_ = {{0xAABBCCDDEEFFULL, L"AirPods Pro", true}};
        selected_device_ = 0;
        can_center_ = true;
        sampling_phase_ = SamplingPhase::tracking;
        last_update_.state = tracker::State::tracking;
        last_update_.rate = 50.2;
        last_update_.packets = 37100;
        last_update_.longest_gap = 28ms;
        last_update_.service = 16;
        last_update_.yaw_drift_rate = 0.008;
        last_update_.battery = {88u, 86u, 94u};
        displayed_angles_ = {146, -62, 48};
        status_title_ = s.tracking_live_title;
        status_detail_ = s.tracking_live_detail;
        if (dump_.demo_cal) {
            calibrating_ = true;
            displayed_angles_ = {12, -198, -24};
            active_calibration_.step_index = 2;
            active_calibration_.total_steps = 4;
            active_calibration_.holding = true;
            active_calibration_.running = true;
            status_title_ = english_ ? L"Quick Calibration · 3/4" : L"俯仰校准 · 3/4";
            status_detail_ = english_ ? L"Pitch down ~20° and hold briefly." : L"缓慢低头约 20°，停稳片刻。";
        }
    }

    // ========================================================================
    // Direct2D + DirectWrite Precision Engineering Renderer
    // ========================================================================
    void draw_button(ActionId id, float x, float y, float w, float h, std::wstring_view label,
                     bool primary = false, bool enabled = true) {
        add_zone(id, x, y, w, h, enabled);
        const bool hov = enabled && (hover_id_ == id);
        const bool prs = enabled && (press_id_ == id);
        if (primary) {
            const Color bg = !enabled ? pal_.surface_2 :
                             (prs ? pal_.primary_bg.alpha(0.88f) : (hov ? pal_.primary_bg_hover : pal_.primary_bg));
            const Color fg = !enabled ? pal_.text_disabled : pal_.primary_fg;
            d2d_.fill_rect(x, y, w, h, 6.0f, bg);
            if (!enabled) d2d_.stroke_rect(x, y, w, h, 6.0f, pal_.hairline);
            d2d_.text(label, d2d_.fmt_label(), x, y, w, h, fg, Align::center);
        } else {
            const Color bg = !enabled ? pal_.surface_1 :
                             (prs ? pal_.surface_active : (hov ? pal_.surface_hover : pal_.surface_2));
            const Color fg = !enabled ? pal_.text_disabled : pal_.text_primary;
            d2d_.panel(x, y, w, h, 6.0f, bg, enabled ? pal_.hairline_strong : pal_.hairline);
            d2d_.text(label, d2d_.fmt_label(), x, y, w, h, fg, Align::center);
        }
    }

    void refresh_update_note() {
        const auto& s = tr();
        if (update_status_ == update_check::Status::update_available && !update_latest_tag_.empty()) {
            system_note_ = std::wstring(s.update_available_prefix) + update_latest_tag_ + s.update_available_suffix;
            system_note_ok_ = true;
        } else if (update_status_ == update_check::Status::up_to_date) {
            system_note_ = s.update_up_to_date_note;
            system_note_ok_ = true;
        } else if (update_status_ == update_check::Status::failed) {
            system_note_ = s.update_failed_note;
            system_note_ok_ = false;
        }
    }

    void handle_check_updates() {
        if (!dump_.bmp_path.empty()) return;
        if (update_status_ == update_check::Status::checking) return;
        if (update_status_ == update_check::Status::update_available && !update_release_url_.empty()) {
            const auto res = reinterpret_cast<INT_PTR>(
                ShellExecuteW(window_, L"open", update_release_url_.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
            if (res <= 32) {
                system_note_ = tr().browser_err;
                system_note_ok_ = false;
                invalidate_window();
            }
            return;
        }
        if (update_worker_.joinable()) update_worker_.join();
        update_status_ = update_check::Status::checking;
        system_note_.clear();
        system_note_ok_ = false;
        invalidate_window();

        std::string current_ver;
        for (const wchar_t ch : std::wstring_view(app_meta::version_string)) {
            if (ch >= 0x20 && ch <= 0x7e) current_ver.push_back(static_cast<char>(ch));
        }
        HWND target = window_;
        update_worker_ = std::thread([this, target, ver = std::move(current_ver)]() {
            update_check::Result result;
            try { result = update_check::query_latest_release(ver, update_cancel_); }
            catch (const std::exception&) { result.status = update_check::Status::failed; }
            if (update_cancel_.cancelled()) return;
            {
                const std::lock_guard lock(update_mutex_);
                update_result_ = std::move(result);
            }
            if (target && !update_cancel_.cancelled()) {
                PostMessageW(target, update_check_done, 0, 0);
            }
        });
    }

    void draw_icon_chip_button(ActionId id, float x, float y, float w, float h,
                               Icon icon, std::wstring_view label, bool active_check = false,
                               bool enabled = true, bool accent_ok = false) {
        add_zone(id, x, y, w, h, enabled);
        const bool hov = enabled && (hover_id_ == id);
        const bool prs = enabled && (press_id_ == id);
        const Color bg = !enabled ? pal_.surface_2 : (prs ? pal_.surface_active : (hov ? pal_.surface_hover : pal_.surface_2));
        d2d_.panel(x, y, w, h, 5.5f, bg, enabled ? pal_.hairline_strong : pal_.hairline);
        const bool highlight = enabled && (active_check || accent_ok);
        const Color fg = !enabled ? pal_.text_disabled : (highlight ? pal_.status_ok : pal_.text_primary);
        const float tw = d2d_.measure_width(label, d2d_.fmt_caption());
        constexpr float icon_sz = 11.0f;
        constexpr float gap = 5.5f;
        const float total_w = icon_sz + gap + tw;
        const float start_x = x + std::max(8.0f, (w - total_w) * 0.5f);
        d2d_.draw_icon(active_check ? Icon::check : icon, start_x + icon_sz * 0.5f, y + h * 0.5f, icon_sz,
                       !enabled ? pal_.text_disabled : (highlight ? pal_.status_ok : pal_.text_secondary));
        d2d_.text(label, d2d_.fmt_caption(), start_x + icon_sz + gap, y, w - (start_x - x) - icon_sz - gap - 4.0f, h, fg, Align::left);
    }

    std::wstring current_hotkey_label() const {
        if (settings_.use_joystick_hotkey && settings_.joystick_hotkey.valid()) {
            return client_config::format_joystick_hotkey(settings_.joystick_hotkey, true, english_);
        }
        return client_config::format_hotkey(settings_.hotkey);
    }

    void paint_top_bar(const BackendState& backend) {
        const auto& s = tr();
        d2d_.text(L"PodMotion", d2d_.fmt_wordmark(), 20.0f, 0.0f, 80.0f, 48.0f, pal_.text_primary);

        Color dot_col = pal_.text_muted;
        std::wstring_view state = s.state_not_ready;
        if (calibrating_) {
            state = s.state_calibrating;
        } else {
            switch (sampling_phase_) {
                case SamplingPhase::idle:
                    if (auto_pending_) state = s.state_auto_wait;
                    else if (backend.legacy_present) state = s.state_legacy;
                    else if (backend.needs_reboot()) state = s.state_reboot;
                    else if (backend.paused_by_rollback()) state = s.state_paused;
                    else if (backend.ready() && device_connected()) state = s.state_ready;
                    break;
                case SamplingPhase::connecting: state = s.state_connecting; break;
                case SamplingPhase::centering: state = s.state_centering; break;
                case SamplingPhase::waiting: state = s.state_waiting; break;
                case SamplingPhase::retrying: state = s.state_retrying; break;
                case SamplingPhase::tracking: state = s.state_tracking; dot_col = pal_.status_ok; break;
                case SamplingPhase::stopping: state = s.state_stopping; break;
            }
        }
        d2d_.dot(106.0f, 24.5f, 3.0f, dot_col);
        d2d_.text(state, d2d_.fmt_caption(), 114.0f, 0.0f, 72.0f, 48.0f, pal_.text_secondary);

        // Center 3-item Segmented Navigation (Monitor | Output | Prefs)
        constexpr float seg_x = 190.0f, seg_y = 10.0f, seg_w = 174.0f, seg_h = 28.0f;
        d2d_.panel(seg_x, seg_y, seg_w, seg_h, 6.5f, pal_.surface_2, pal_.hairline);
        const std::array<const wchar_t*, 3> tabs{s.tab_monitor, s.tab_output, s.tab_prefs};
        constexpr ActionId tab_ids[3] = {ActionId::tab_monitor, ActionId::tab_output, ActionId::tab_prefs};
        const float item_w = (seg_w - 4.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            const float ix = seg_x + 2.0f + item_w * static_cast<float>(i);
            const float iy = seg_y + 2.0f;
            const float ih = seg_h - 4.0f;
            add_zone(tab_ids[i], ix, iy, item_w, ih, true);
            const bool active = static_cast<int>(tab_) == i;
            if (active) {
                d2d_.panel(ix, iy, item_w, ih, 5.0f, pal_.surface_1, pal_.hairline_strong);
            } else if (hover_id_ == tab_ids[i]) {
                d2d_.fill_rect(ix, iy, item_w, ih, 5.0f, pal_.surface_hover.alpha(0.5f));
            }
            d2d_.text(tabs[i], d2d_.fmt_caption(), ix, iy, item_w, ih,
                      active ? pal_.text_primary : pal_.text_secondary, Align::center);
        }

        // Right: 1-click Language toggle pill (EN <-> 中文) + Theme icon button
        add_zone(ActionId::lang_toggle, 448.0f, 10.0f, 38.0f, 28.0f, true);
        const bool lang_hov = hover_id_ == ActionId::lang_toggle || press_id_ == ActionId::lang_toggle;
        d2d_.panel(448.0f, 10.0f, 38.0f, 28.0f, 6.0f,
                   press_id_ == ActionId::lang_toggle ? pal_.surface_active :
                   (lang_hov ? pal_.surface_hover : pal_.surface_2),
                   lang_hov ? pal_.hairline_strong : pal_.hairline);
        d2d_.text(s.lang_toggle_badge, english_ ? d2d_.fmt_micro() : d2d_.fmt_mono_xs(),
                  448.0f, 10.0f, 38.0f, 28.0f,
                  lang_hov ? pal_.text_primary : pal_.text_secondary, Align::center);

        add_zone(ActionId::theme_cycle, 492.0f, 10.0f, 28.0f, 28.0f, true);
        if (hover_id_ == ActionId::theme_cycle || press_id_ == ActionId::theme_cycle) {
            d2d_.panel(492.0f, 10.0f, 28.0f, 28.0f, 6.0f,
                       press_id_ == ActionId::theme_cycle ? pal_.surface_active : pal_.surface_2, pal_.hairline);
        }
        const Icon theme_icon = settings_.theme == client_config::ThemeMode::dark_studio ? Icon::moon :
                                settings_.theme == client_config::ThemeMode::light_modern ? Icon::sun : Icon::auto_theme;
        d2d_.draw_icon(theme_icon, 506.0f, 24.0f, 13.5f, pal_.text_secondary);

        d2d_.hline(0.0f, static_cast<float>(base_w), 48.0f, pal_.hairline);
    }

    void paint_monitor_tab(bool running, const BackendState& backend) {
        const auto& s = tr();
        d2d_.panel(20.0f, 64.0f, 500.0f, 46.0f, 8.0f, pal_.surface_1, pal_.hairline);
        const bool conn = device_connected();
        const bool choose_device = !running && backend.ready() && !devices_.empty();
        add_zone(ActionId::device_select, 24.0f, 67.0f, 244.0f, 40.0f, choose_device);
        if (choose_device && (hover_id_ == ActionId::device_select || press_id_ == ActionId::device_select))
            d2d_.fill_rect(24.0f, 67.0f, 244.0f, 40.0f, 5.0f, pal_.surface_hover);

        std::wstring_view device = s.no_headset_selected;
        if (selected_device_ >= 0 && static_cast<std::size_t>(selected_device_) < devices_.size())
            device = devices_[static_cast<std::size_t>(selected_device_)].name;
        const auto* link = running && sampling_phase_ == SamplingPhase::retrying ? s.link_reconnecting
            : (conn ? s.link_connected : s.link_disconnected);
        d2d_.dot(36.0f, 78.0f, 3.0f, conn ? pal_.status_ok : pal_.text_muted);
        d2d_.text(device, d2d_.fmt_label(), 48.0f, 67.0f, 190.0f, 21.0f,
                  pal_.text_primary, Align::left, false, true);
        d2d_.text(link, d2d_.fmt_caption(), 48.0f, 88.0f, 180.0f, 16.0f, pal_.text_secondary);
        if (choose_device) d2d_.draw_icon(Icon::chevron_down, 253.0f, 87.0f, 9.0f, pal_.text_secondary);
        d2d_.vline(273.0f, 73.0f, 101.0f, pal_.hairline);
        const bool battery_available = running && conn && sampling_phase_ != SamplingPhase::retrying;
        const auto fmt_battery = [battery_available](std::optional<unsigned> value) {
            return battery_available && value ? std::to_wstring(*value) + L"%" : std::wstring(L"—");
        };
        const auto& battery = last_update_.battery;
        const std::array levels{battery.left, battery.right, battery.charging_case};
        const std::array<const wchar_t*, 3> labels{s.bat_left, s.bat_right, s.bat_case};
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const float x = 281.0f + 77.0f * static_cast<float>(i);
            d2d_.text(labels[i], d2d_.fmt_caption(), x, 67.0f, 74.0f, 19.0f, pal_.text_secondary, Align::center);
            const auto color = battery_available && levels[i] && *levels[i] <= 20
                ? pal_.status_warn : pal_.text_primary;
            d2d_.text(fmt_battery(levels[i]), d2d_.fmt_mono(), x, 85.0f, 74.0f, 19.0f, color, Align::center);
        }

        d2d_.panel(20.0f, 122.0f, 500.0f, 248.0f, 8.0f, pal_.surface_1, pal_.hairline);
        const auto angle = [this](std::size_t axis) {
            return displayed_angles_ ? (*displayed_angles_)[axis] / 10.0 : 0.0;
        };
        const bool flash_center = !stopping_ && (holding_center_ || GetTickCount64() < centered_until_);
        d2d_.draw_wireframe_gimbal(108.0f, 240.0f, 66.0f, pal_, displayed_angles_.has_value(),
                                   angle(0), angle(1), angle(2), flash_center);
        d2d_.vline(198.0f, 138.0f, 354.0f, pal_.hairline);

        const bool waiting_for_device = auto_pending_ && backend.ready() && !device_query_failed_;
        const std::wstring_view headline = waiting_for_device ? std::wstring_view(s.auto_wait_title) : std::wstring_view(status_title_);
        const std::wstring_view detail = !transient_note_.empty() ? std::wstring_view(transient_note_)
            : (waiting_for_device ? std::wstring_view(s.auto_wait_detail) : std::wstring_view(status_detail_));
        d2d_.text(headline, d2d_.fmt_title(), 216.0f, 137.0f, 286.0f, 22.0f,
                  flash_center ? pal_.status_ok : pal_.text_primary, Align::left, false, true);
        d2d_.text(detail, d2d_.fmt_caption(), 216.0f, 162.0f, 286.0f, 38.0f,
                  transient_note_.empty() ? pal_.text_secondary : pal_.status_warn, Align::left, true);

        const std::array<const wchar_t*, 3> axes{s.axis_yaw, s.axis_pitch, s.axis_roll};
        for (std::size_t i = 0; i < axes.size(); ++i) {
            const float x = 216.0f + 96.0f * static_cast<float>(i);
            if (i > 0) d2d_.vline(x - 5.0f, 204.0f, 263.0f, pal_.hairline);
            d2d_.text(axes[i], d2d_.fmt_caption(), x, 204.0f, 90.0f, 18.0f, pal_.text_secondary);
            wchar_t number[24] = L"—";
            if (displayed_angles_) std::swprintf(number, std::size(number), L"%+.1f°", angle(i));
            d2d_.text(number, d2d_.fmt_mono_hero(), x, 222.0f, 90.0f, 42.0f, pal_.text_primary);
        }

        d2d_.hline(216.0f, 502.0f, 276.0f, pal_.hairline);
        if (calibrating_ && !stopping_) {
            const std::array<const wchar_t*, 4> step_labels{
                s.cal_step_level, s.cal_step_up, s.cal_step_down, s.cal_step_center
            };
            const std::size_t active_step = active_calibration_.step_index;
            const bool holding = active_calibration_.holding;
            constexpr float cy = 300.0f;
            constexpr float first_x = 248.0f;
            constexpr float step_dx = 74.0f;
            constexpr float dot_r = 7.5f;

            for (std::size_t i = 0; i + 1 < step_labels.size(); ++i) {
                const float x1 = first_x + step_dx * static_cast<float>(i) + dot_r + 3.0f;
                const float x2 = first_x + step_dx * static_cast<float>(i + 1) - dot_r - 3.0f;
                const bool seg_done = i < active_step;
                d2d_.hline(x1, x2, cy, seg_done ? pal_.status_ok : pal_.hairline_strong);
            }
            for (std::size_t i = 0; i < step_labels.size(); ++i) {
                const float cx = first_x + step_dx * static_cast<float>(i);
                const bool done = i < active_step;
                const bool current = i == active_step;
                if (done) {
                    d2d_.dot(cx, cy, dot_r, pal_.status_ok);
                } else if (current) {
                    if (holding) {
                        d2d_.ring(cx, cy, dot_r + 3.0f, pal_.status_ok, 1.4f);
                        d2d_.dot(cx, cy, dot_r, pal_.accent);
                    } else {
                        d2d_.dot(cx, cy, dot_r, pal_.surface_1);
                        d2d_.ring(cx, cy, dot_r, pal_.accent, 1.6f);
                        d2d_.dot(cx, cy, 2.5f, pal_.accent);
                    }
                } else {
                    d2d_.dot(cx, cy, dot_r, pal_.surface_2);
                    d2d_.ring(cx, cy, dot_r, pal_.hairline_strong, 1.2f);
                }
                const auto label_color = done ? pal_.status_ok
                    : (current ? pal_.text_primary : pal_.text_disabled);
                d2d_.text(step_labels[i], d2d_.fmt_caption(), cx - 32.0f, 315.0f, 64.0f, 18.0f,
                          label_color, Align::center);
            }
            d2d_.text(s.cal_zero_output, d2d_.fmt_caption(), 216.0f, 340.0f, 286.0f, 17.0f,
                      pal_.text_secondary, Align::center);
        } else if (running) {
            wchar_t rate[24] = L"—";
            if (sampling_phase_ == SamplingPhase::tracking && last_update_.rate > 0)
                std::swprintf(rate, std::size(rate), L"%.1f Hz", last_update_.rate);
            d2d_.text(s.label_rate, d2d_.fmt_caption(), 216.0f, 293.0f, 38.0f, 20.0f, pal_.text_secondary);
            d2d_.text(rate, d2d_.fmt_mono(), 256.0f, 293.0f, 115.0f, 20.0f, pal_.text_primary);
            const auto& udp = settings_.udp;
            const bool binary = telemetry::sends_opentrack_binary(udp.mode);
            const bool json = telemetry::sends_json_stream(udp.mode);
            if (binary) {
                const auto endpoint = L"127.0.0.1:" + std::to_wstring(udp.opentrack_port) + s.endpoint_binary_suffix;
                d2d_.text(endpoint, d2d_.fmt_mono_xs(), 216.0f, 317.0f, 286.0f, 17.0f, pal_.text_secondary);
            }
            if (json) {
                const auto endpoint = L"127.0.0.1:" + std::to_wstring(udp.json_port) + L"  JSON";
                d2d_.text(endpoint, d2d_.fmt_mono_xs(), 216.0f, binary ? 338.0f : 317.0f, 286.0f, 17.0f, pal_.text_secondary);
            }
        } else {
            draw_button(ActionId::device_refresh, 216.0f, 310.0f, 86.0f, 30.0f,
                        backend.ready() ? s.btn_refresh_devices : s.btn_recheck_backend);
            const bool can_connect = backend.ready() && !device_query_failed_ && !conn;
            if (can_connect)
                draw_button(ActionId::bluetooth_settings, 310.0f, 310.0f, 102.0f, 30.0f, s.btn_bt_settings);
            if (!backend.ready() || device_query_failed_ || session_notice_) {
                draw_button(ActionId::show_diagnostics, can_connect ? 420.0f : 310.0f, 310.0f, 82.0f, 30.0f, s.btn_diagnostics_short);
            }
        }

        const auto* start_label = stopping_ ? s.btn_stopping :
            (auto_pending_ ? s.btn_cancel_wait : (running ? s.btn_stop_sampling : s.btn_start_sampling));
        const bool can_toggle = running || auto_pending_ || (conn && backend.ready());
        draw_button(ActionId::toggle_sampling, 20.0f, 386.0f, 104.0f, 34.0f,
                    start_label, true, can_toggle && !stopping_);
        draw_button(ActionId::recenter, 132.0f, 386.0f, 82.0f, 34.0f, s.btn_recenter,
                    false, running && !stopping_ && can_center_ && !calibrating_);
        draw_button(ActionId::calibrate, 222.0f, 386.0f, 108.0f, 34.0f,
                    calibrating_ ? s.btn_cancel_cal : s.btn_calibrate_pitch,
                    false, running && !stopping_ && (can_center_ || calibrating_) &&
                           calibration_command_.load() == calibration::Command::none);
        d2d_.text(current_hotkey_label(), d2d_.fmt_mono_xs(), 338.0f, 386.0f, 182.0f, 34.0f,
                  pal_.text_secondary, Align::right, false, true);
    }

    void draw_port_field(ActionId id, EditingPort which, std::uint16_t port_value) {
        const auto& s = tr();
        const float y = port_y(which);
        const bool enabled = !calibrating_;
        const bool active = editing_port_ == which;
        add_zone(id, port_x, y, port_w, port_h, enabled);
        const auto bg = active ? pal_.well_bg : (enabled && hover_id_ == id ? pal_.surface_hover : pal_.surface_2);
        d2d_.panel(port_x, y, port_w, port_h, 5.0f, bg, active ? pal_.accent : pal_.hairline_strong);
        if (!active) {
            d2d_.text(std::to_wstring(port_value), d2d_.fmt_mono(), port_x, y, port_w, port_h,
                      enabled ? pal_.text_primary : pal_.text_disabled, Align::center);
            return;
        }

        draw_button(ActionId::save_port, 459.0f, y, 45.0f, port_h, s.btn_save, true, enabled);
        d2d_.text(port_error_.empty() ? std::wstring_view(s.port_edit_hint) : port_error_, d2d_.fmt_caption(),
                  36.0f, y + 28.0f, 468.0f, 18.0f, port_error_.empty() ? pal_.text_secondary : pal_.status_warn);
    }

    std::wstring_view output_state(bool enabled) const noexcept {
        const auto& s = tr();
        if (!enabled) return s.out_disabled;
        if (sampling_phase_ != SamplingPhase::tracking) return s.out_standby;
        return calibrating_ || holding_center_ ? s.out_zeroed : s.out_streaming;
    }

    void paint_output_tab() {
        const auto& s = tr();
        d2d_.text(s.udp_section_title, d2d_.fmt_label(), 20.0f, 60.0f, 240.0f, 26.0f, pal_.text_primary);
        constexpr float sx = 294.0f, sy = 60.0f, sw = 226.0f, sh = 30.0f;
        d2d_.panel(sx, sy, sw, sh, 6.0f, pal_.surface_2, pal_.hairline);
        const std::array<const wchar_t*, 3> modes{s.mode_binary, s.mode_json, s.mode_dual};
        constexpr std::array mode_ids{ActionId::mode_binary, ActionId::mode_json, ActionId::mode_dual};
        constexpr float mw = (sw - 4.0f) / 3.0f;
        for (std::size_t i = 0; i < modes.size(); ++i) {
            const float mx = sx + 2.0f + mw * static_cast<float>(i);
            add_zone(mode_ids[i], mx, sy + 2.0f, mw, sh - 4.0f, !calibrating_);
            const bool selected = static_cast<std::size_t>(settings_.udp.mode) == i;
            if (selected) d2d_.panel(mx, sy + 2.0f, mw, sh - 4.0f, 5.0f, pal_.surface_1, pal_.hairline_strong);
            else if (!calibrating_ && (hover_id_ == mode_ids[i] || press_id_ == mode_ids[i]))
                d2d_.fill_rect(mx, sy + 2.0f, mw, sh - 4.0f, 5.0f, pal_.surface_hover);
            d2d_.text(modes[i], d2d_.fmt_label(), mx, sy + 2.0f, mw, sh - 4.0f,
                      selected ? pal_.text_primary : pal_.text_secondary, Align::center);
        }
        const bool udp_blocked = (worker_.joinable() || dump_.demo_pose) && last_update_.udp_error != 0;
        if (!output_note_.empty() || calibrating_ || udp_blocked) {
            const std::wstring_view note = calibrating_ ? std::wstring_view(s.cal_lock_output_note)
                : (!output_note_.empty() ? std::wstring_view(output_note_)
                                         : std::wstring_view(s.udp_send_blocked_note));
            d2d_.text(note, d2d_.fmt_caption(), 20.0f, 95.0f, 500.0f, 24.0f, pal_.status_warn);
        }

        d2d_.panel(20.0f, 124.0f, 500.0f, 136.0f, 8.0f, pal_.surface_1, pal_.hairline);
        const auto& udp = settings_.udp;
        const bool binary_enabled = telemetry::sends_opentrack_binary(udp.mode);
        const bool json_enabled = telemetry::sends_json_stream(udp.mode);
        d2d_.text(s.row_opentrack_binary, d2d_.fmt_label(), 36.0f, 130.0f, 140.0f, 21.0f, pal_.text_primary);
        d2d_.text(L"127.0.0.1", d2d_.fmt_mono_xs(), 36.0f, 151.0f, 138.0f, 18.0f, pal_.text_secondary);
        d2d_.text(output_state(binary_enabled), d2d_.fmt_caption(), 175.0f, 143.0f, 88.0f, 26.0f,
                  binary_enabled ? pal_.text_primary : pal_.text_secondary);
        draw_port_field(ActionId::edit_ot_port, EditingPort::opentrack_port, udp.opentrack_port);

        d2d_.hline(36.0f, 504.0f, 192.0f, pal_.hairline);
        d2d_.text(L"JSON", d2d_.fmt_label(), 36.0f, 198.0f, 140.0f, 21.0f, pal_.text_primary);
        d2d_.text(L"127.0.0.1", d2d_.fmt_mono_xs(), 36.0f, 219.0f, 138.0f, 18.0f, pal_.text_secondary);
        d2d_.text(output_state(json_enabled), d2d_.fmt_caption(), 175.0f, 211.0f, 88.0f, 26.0f,
                  json_enabled ? pal_.text_primary : pal_.text_secondary);
        draw_icon_chip_button(ActionId::copy_python, 265.0f, 211.0f, 122.0f, 26.0f,
                              Icon::copy, copied_py_ ? s.btn_copied_py : s.btn_copy_py, copied_py_);
        draw_port_field(ActionId::edit_json_port, EditingPort::json_port, udp.json_port);

        d2d_.text(s.ot_section_title, d2d_.fmt_label(), 20.0f, 274.0f, 340.0f, 24.0f, pal_.text_primary);
        d2d_.panel(20.0f, 305.0f, 500.0f, 103.0f, 8.0f, pal_.surface_1, pal_.hairline);
        d2d_.text(L"PodMotion Head Tracking", d2d_.fmt_label(), 36.0f, 316.0f, 240.0f, 28.0f, pal_.text_primary);
        draw_icon_chip_button(ActionId::download_opentrack, 296.0f, 317.0f, 104.0f, 26.0f,
                              Icon::external, s.btn_get_opentrack);
        draw_button(ActionId::config_opentrack, 408.0f, 317.0f, 96.0f, 26.0f,
                    s.btn_write_profile, false, binary_enabled && !calibrating_);
        d2d_.hline(36.0f, 504.0f, 353.0f, pal_.hairline);
        const std::wstring_view bridge_hint = !binary_enabled ? std::wstring_view(s.ot_need_binary_hint)
            : (opentrack_note_.empty() ? std::wstring_view(s.ot_default_hint)
                                       : std::wstring_view(opentrack_note_));
        d2d_.text(bridge_hint, d2d_.fmt_caption(), 36.0f, 365.0f, 468.0f, 35.0f,
                  pal_.text_secondary, Align::left, true);
    }

    void draw_preference_switch(ActionId id, float y, std::wstring_view title, std::wstring_view detail,
                                bool checked, bool enabled = true, float row_h = 38.0f) {
        add_zone(id, 32.0f, y + 1.0f, 476.0f, row_h - 1.0f, enabled);
        const bool hovered = enabled && (hover_id_ == id || press_id_ == id);
        if (hovered) d2d_.fill_rect(32.0f, y + 2.0f, 476.0f, row_h - 3.0f, 5.0f, pal_.surface_hover);
        d2d_.text(title, d2d_.fmt_label(), 36.0f, y, 186.0f, row_h, pal_.text_primary);
        d2d_.text(detail, d2d_.fmt_caption(), 225.0f, y, 242.0f, row_h, pal_.text_secondary, Align::left, false, true);
        d2d_.draw_switch(474.0f, y + (row_h - 17.0f) * 0.5f, checked, enabled, hovered, pal_);
    }

    void paint_prefs_tab() {
        const auto& s = tr();
        d2d_.text(s.prefs_pose_section, d2d_.fmt_label(), 20.0f, 50.0f, 260.0f, 18.0f, pal_.text_primary);
        d2d_.panel(20.0f, 70.0f, 500.0f, 181.0f, 8.0f, pal_.surface_1, pal_.hairline);
        d2d_.text(s.label_recenter_hotkey, d2d_.fmt_label(), 36.0f, 72.0f, 180.0f, 24.0f, pal_.text_primary);
        const auto hotkey_color = hotkey_error_ ? pal_.status_warn : pal_.text_secondary;
        d2d_.text(hotkey_note_.empty() ? std::wstring_view(s.hotkey_default_hint) : std::wstring_view(hotkey_note_),
                  d2d_.fmt_caption(), 36.0f, 96.0f, 468.0f, 20.0f, hotkey_color);
        add_zone(ActionId::capture_hotkey, 288.0f, 74.0f, 216.0f, 24.0f, !calibrating_);
        const bool hotkey_hover = !calibrating_ && (hover_id_ == ActionId::capture_hotkey || press_id_ == ActionId::capture_hotkey);
        d2d_.panel(288.0f, 74.0f, 216.0f, 24.0f, 5.0f,
                   capturing_hotkey_ ? pal_.accent_muted : (hotkey_hover ? pal_.surface_hover : pal_.surface_2),
                   capturing_hotkey_ ? pal_.accent : pal_.hairline_strong);
        const auto hotkey_label = capturing_hotkey_
            ? (std::wstring(s.hotkey_capturing_prefix) + current_hotkey_label())
            : (current_hotkey_label() + s.hotkey_change_suffix);
        d2d_.text(hotkey_label, d2d_.fmt_caption(), 294.0f, 74.0f, 204.0f, 24.0f,
                  calibrating_ ? pal_.text_disabled : pal_.text_primary, Align::center, false, true);
        d2d_.hline(36.0f, 504.0f, 118.0f, pal_.hairline);

        const wchar_t* rate_desc = settings_.sample_rate == client_config::SampleRateTier::hz_100
            ? s.pref_rate_100_desc
            : (settings_.sample_rate == client_config::SampleRateTier::hz_60
                   ? s.pref_rate_60_desc
                   : s.pref_rate_50_desc);
        d2d_.text(s.pref_sample_rate, d2d_.fmt_label(), 36.0f, 118.0f, 102.0f, 34.0f, pal_.text_primary);
        d2d_.text(rate_desc, d2d_.fmt_caption(), 142.0f, 118.0f, 190.0f, 34.0f,
                  pal_.text_secondary, Align::left, false, true);
        {
            constexpr float rx = 338.0f, ry = 122.0f, rw = 166.0f, rh = 26.0f;
            d2d_.panel(rx, ry, rw, rh, 5.5f, pal_.surface_2, pal_.hairline);
            constexpr std::array<const wchar_t*, 3> rate_labels{L"50 Hz", L"60 Hz", L"100 Hz"};
            constexpr std::array<ActionId, 3> rate_ids{
                ActionId::rate_50hz, ActionId::rate_60hz, ActionId::rate_100hz};
            constexpr std::array<client_config::SampleRateTier, 3> rate_tiers{
                client_config::SampleRateTier::hz_50,
                client_config::SampleRateTier::hz_60,
                client_config::SampleRateTier::hz_100};
            constexpr float seg_w = (rw - 4.0f) / 3.0f;
            for (std::size_t i = 0; i < rate_labels.size(); ++i) {
                const float sx = rx + 2.0f + seg_w * static_cast<float>(i);
                add_zone(rate_ids[i], sx, ry + 2.0f, seg_w, rh - 4.0f, !calibrating_);
                const bool selected = settings_.sample_rate == rate_tiers[i];
                if (selected) {
                    d2d_.panel(sx, ry + 2.0f, seg_w, rh - 4.0f, 4.5f, pal_.surface_1, pal_.hairline_strong);
                } else if (!calibrating_ && (hover_id_ == rate_ids[i] || press_id_ == rate_ids[i])) {
                    d2d_.fill_rect(sx, ry + 2.0f, seg_w, rh - 4.0f, 4.5f, pal_.surface_hover);
                }
                const Color fg = !calibrating_
                    ? (selected ? pal_.text_primary : pal_.text_secondary)
                    : pal_.text_disabled;
                d2d_.text(rate_labels[i], d2d_.fmt_mono_xs(), sx, ry + 2.0f, seg_w, rh - 4.0f, fg, Align::center);
            }
        }
        d2d_.hline(36.0f, 504.0f, 152.0f, pal_.hairline);
        draw_preference_switch(ActionId::toggle_invert_roll, 152.0f, s.pref_invert_roll, s.pref_invert_roll_desc,
                               settings_.invert_roll, !calibrating_, 33.0f);
        d2d_.hline(36.0f, 504.0f, 185.0f, pal_.hairline);
        const wchar_t* lean_desc =
            settings_.translation_mode == client_config::TranslationMode::pitch_link ? s.pref_lean_pitch_desc
            : (settings_.translation_mode == client_config::TranslationMode::lean_latch ? s.pref_lean_latch_desc
               : (settings_.translation_mode == client_config::TranslationMode::hybrid ? s.pref_lean_hybrid_desc
                  : s.pref_lean_off_desc));
        d2d_.text(s.pref_lean_z, d2d_.fmt_label(), 36.0f, 185.0f, 102.0f, 33.0f, pal_.text_primary);
        d2d_.text(lean_desc, d2d_.fmt_caption(), 142.0f, 185.0f, 146.0f, 33.0f,
                  pal_.text_secondary, Align::left, false, true);
        {
            constexpr float lx = 294.0f, ly = 188.5f, lw = 210.0f, lh = 26.0f;
            d2d_.panel(lx, ly, lw, lh, 5.5f, pal_.surface_2, pal_.hairline);
            const std::array<const wchar_t*, 4> lean_labels{
                s.pref_lean_off, s.pref_lean_pitch, s.pref_lean_latch, s.pref_lean_hybrid};
            constexpr std::array<ActionId, 4> lean_ids{
                ActionId::lean_off, ActionId::lean_pitch, ActionId::lean_latch, ActionId::lean_hybrid};
            constexpr std::array<client_config::TranslationMode, 4> lean_modes{
                client_config::TranslationMode::off,
                client_config::TranslationMode::pitch_link,
                client_config::TranslationMode::lean_latch,
                client_config::TranslationMode::hybrid};
            constexpr float seg_w = (lw - 4.0f) / 4.0f;
            for (std::size_t i = 0; i < lean_labels.size(); ++i) {
                const float sx = lx + 2.0f + seg_w * static_cast<float>(i);
                add_zone(lean_ids[i], sx, ly + 2.0f, seg_w, lh - 4.0f, !calibrating_);
                const bool selected = settings_.translation_mode == lean_modes[i];
                if (selected) {
                    d2d_.panel(sx, ly + 2.0f, seg_w, lh - 4.0f, 4.5f, pal_.surface_1, pal_.hairline_strong);
                } else if (!calibrating_ && (hover_id_ == lean_ids[i] || press_id_ == lean_ids[i])) {
                    d2d_.fill_rect(sx, ly + 2.0f, seg_w, lh - 4.0f, 4.5f, pal_.surface_hover);
                }
                const Color fg = !calibrating_
                    ? (selected ? pal_.text_primary : pal_.text_secondary)
                    : pal_.text_disabled;
                d2d_.text(lean_labels[i], d2d_.fmt_caption(), sx, ly + 2.0f, seg_w, lh - 4.0f, fg, Align::center);
            }
        }
        d2d_.hline(36.0f, 504.0f, 218.0f, pal_.hairline);
        draw_preference_switch(ActionId::toggle_sound, 218.0f, s.pref_chime, s.pref_chime_desc,
                               settings_.recenter_sound, true, 33.0f);

        d2d_.text(s.prefs_window_section, d2d_.fmt_label(), 20.0f, 258.0f, 260.0f, 18.0f, pal_.text_primary);
        d2d_.panel(20.0f, 278.0f, 500.0f, 110.0f, 8.0f, pal_.surface_1, pal_.hairline);
        draw_preference_switch(ActionId::toggle_close_to_tray, 278.0f, s.pref_close_tray,
                               settings_.close_to_tray ? s.pref_close_tray_on_desc : s.pref_close_tray_off_desc,
                               settings_.close_to_tray, true, 34.0f);
        d2d_.hline(36.0f, 504.0f, 312.0f, pal_.hairline);
        draw_preference_switch(ActionId::toggle_autostart, 312.0f, s.pref_autostart, s.pref_autostart_desc,
                               logon_enabled_, true, 34.0f);
        d2d_.hline(36.0f, 504.0f, 346.0f, pal_.hairline);

        d2d_.text(s.label_diagnostics, d2d_.fmt_label(), 36.0f, 346.0f, 76.0f, 42.0f, pal_.text_primary);
        d2d_.text(L"v" + std::wstring(app_meta::version_string),
                  d2d_.fmt_mono_xs(), 114.0f, 346.0f, 54.0f, 42.0f, pal_.text_secondary);
        {
            std::wstring update_label;
            Icon update_icon = Icon::refresh;
            bool update_check_mark = false;
            bool update_accent = false;
            const bool update_enabled = update_status_ != update_check::Status::checking;
            if (update_status_ == update_check::Status::checking) {
                update_label = s.btn_checking_updates;
            } else if (update_status_ == update_check::Status::up_to_date) {
                update_label = s.btn_up_to_date;
                update_check_mark = true;
            } else if (update_status_ == update_check::Status::update_available && !update_latest_tag_.empty()) {
                update_label = std::wstring(s.btn_get_update_prefix) + update_latest_tag_;
                update_icon = Icon::external;
                update_accent = true;
            } else {
                update_label = s.btn_check_updates;
            }
            draw_icon_chip_button(ActionId::check_updates, 172.0f, 354.0f, 104.0f, 26.0f,
                                  update_icon, update_label, update_check_mark, update_enabled, update_accent);
        }
        draw_icon_chip_button(ActionId::copy_diagnostics, 282.0f, 354.0f, 120.0f, 26.0f,
                              Icon::copy, copied_diag_ ? s.btn_copied_short : s.btn_copy_diagnostics, copied_diag_);
        draw_icon_chip_button(ActionId::open_data_dir, 408.0f, 354.0f, 96.0f, 26.0f,
                              Icon::external, s.btn_config_dir);
        d2d_.text(system_note_, d2d_.fmt_caption(), 20.0f, 396.0f, 500.0f, 18.0f,
                  system_note_ok_ ? pal_.status_ok : pal_.status_warn);
    }

    void paint_scene() {
        hit_zones_.clear();
        d2d_.clear(pal_.canvas);
        const bool running = worker_.joinable() || dump_.demo_pose;
        const auto backend = query_backend();

        paint_top_bar(backend);
        if (tab_ == NavTab::monitor) paint_monitor_tab(running, backend);
        else if (tab_ == NavTab::output) paint_output_tab();
        else paint_prefs_tab();

        if (GetActiveWindow() == window_) {
            for (const auto& zone : hit_zones_) {
                if (zone.enabled && zone.id == focus_id_) {
                    d2d_.stroke_rect(zone.x, zone.y, zone.w, zone.h, 5.0f, pal_.accent, 1.5f);
                    break;
                }
            }
        }
    }

    HICON icon_{};
    UINT show_msg_ = 0;
    UINT quit_msg_ = 0;
    UINT taskbar_created_msg_ = 0;
    std::vector<std::uint8_t> chime_wav_;
    DumpOptions dump_;
    NavTab tab_ = NavTab::monitor;
    client_tray::TrayIcon tray_;
    joystick_hotkey::Listener joystick_;

    HWND window_{};
    UINT dpi_ = 96;
    Palette pal_ = client_ui::dark_studio_palette();
    D2DSurface d2d_;
    std::vector<HitZone> hit_zones_;
    ActionId hover_id_ = ActionId::none;
    ActionId press_id_ = ActionId::none;
    ActionId focus_id_ = ActionId::none;
    bool mouse_tracked_ = false;
    bool english_ = false;
    std::atomic_bool english_atomic_{false};

    EditingPort editing_port_ = EditingPort::none;
    HWND port_edit_ = nullptr;
    HFONT port_font_ = nullptr;
    HBRUSH port_background_ = nullptr;
    std::wstring_view port_error_;
    std::wstring output_note_;
    std::wstring opentrack_note_;
    std::wstring hotkey_note_;
    std::wstring system_note_;
    bool system_note_ok_ = false;
    bool hotkey_error_ = false;
    bool copied_py_ = false;
    bool copied_diag_ = false;
    std::wstring transient_note_;
    update_check::Status update_status_ = update_check::Status::idle;
    std::wstring update_latest_tag_;
    std::wstring update_release_url_;
    update_check::CancelToken update_cancel_;
    std::mutex update_mutex_;
    update_check::Result update_result_{};
    std::thread update_worker_;

    std::wstring os_summary_;
    std::wstring status_title_;
    std::wstring status_detail_;
    SamplingPhase sampling_phase_ = SamplingPhase::idle;
    bool session_notice_ = false;
    bool device_query_failed_ = false;

    std::vector<tracker::Device> devices_;
    int selected_device_ = -1;
    std::filesystem::path exe_path_, app_dir_, data_dir_, settings_path_;
    client_config::ClientSettings settings_{};
    bool logon_enabled_ = false;

    HANDLE stop_event_{};
    std::thread worker_;
    std::mutex mutex_;
    Snapshot snapshot_{};
    calibration::Notice calibration_notice_{};
    calibration::Notice active_calibration_{};
    std::array<int, 3> latest_angles_{};
    bool pose_message_pending_ = false;
    std::optional<std::array<int, 3>> displayed_angles_;
    BackendState backend_cache_{};
    std::atomic_bool minimized_{false};
    std::atomic<calibration::Command> calibration_command_{calibration::Command::none};
    tracker::Controls controls_{};
    tracker::Update last_update_{};
    ULONGLONG centered_until_{};
    std::size_t reconnects_{};
    bool can_center_ = false, calibrating_ = false, hotkey_registered_ = false, joystick_registered_ = false;
    bool capturing_hotkey_ = false, holding_center_ = false, keyboard_hold_active_ = false;
    bool stopping_ = false, exiting_ = false;
    bool auto_pending_ = false;
};

LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
        auto* app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return DefWindowProcW(window, message, wp, lp);
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_CREATE) {
        app->setup(window);
        return 0;
    }
    return app ? app->handle(window, message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    bool start_minimized = false;
    bool request_quit = false;
    DumpOptions dump_opts{};
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        if (argc >= 2 && _wcsicmp(argv[1], L"--configure-opentrack") == 0) {
            const auto app_dir = client_storage::application_directory();
            if (argc == 2) {
                LocalFree(argv);
                const auto settings = client_storage::settings_directory(app_dir) / L"podmotion.ini";
                return opentrack::configure_profile(app_dir, client_storage::load_settings(settings).udp.opentrack_port) ? 0 : 1;
            }
            wchar_t* end = nullptr;
            const auto port = std::wcstoul(argv[2], &end, 10);
            const bool valid = argc == 3 && end != argv[2] && *end == L'\0' && telemetry::valid_port(port);
            LocalFree(argv);
            if (!valid) return 64;
            return opentrack::configure_profile(app_dir, static_cast<std::uint16_t>(port)) ? 0 : 1;
        }
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--minimized") == 0) start_minimized = true;
            else if (_wcsicmp(argv[i], L"--quit") == 0) request_quit = true;
            else if (_wcsicmp(argv[i], L"--demo-pose") == 0) dump_opts.demo_pose = true;
            else if (_wcsicmp(argv[i], L"--demo-cal") == 0) { dump_opts.demo_pose = true; dump_opts.demo_cal = true; }
            else if (_wcsicmp(argv[i], L"--light") == 0) dump_opts.theme_override = client_config::ThemeMode::light_modern;
            else if (_wcsicmp(argv[i], L"--dark") == 0) dump_opts.theme_override = client_config::ThemeMode::dark_studio;
            else if (_wcsicmp(argv[i], L"--lang") == 0 && i + 1 < argc) {
                const std::wstring_view l = argv[++i];
                if (_wcsicmp(l.data(), L"en") == 0 || _wcsicmp(l.data(), L"english") == 0)
                    dump_opts.lang_override = client_config::UiLanguage::en_us;
                else if (_wcsicmp(l.data(), L"zh") == 0 || _wcsicmp(l.data(), L"zh-CN") == 0)
                    dump_opts.lang_override = client_config::UiLanguage::zh_cn;
            } else if (_wcsicmp(argv[i], L"--rate") == 0 && i + 1 < argc) {
                const auto rate = std::wcstoul(argv[++i], nullptr, 10);
                if (rate == 50 || rate == 60 || rate == 67 || rate == 100)
                    dump_opts.rate_override = client_config::parse_sample_rate_tier(static_cast<std::uint32_t>(rate));
            } else if (_wcsicmp(argv[i], L"--tab") == 0 && i + 1 < argc) {
                const std::wstring_view t = argv[++i];
                if (t == L"output") dump_opts.tab = NavTab::output;
                else if (t == L"prefs" || t == L"settings") dump_opts.tab = NavTab::prefs;
                else dump_opts.tab = NavTab::monitor;
            } else if (_wcsicmp(argv[i], L"--dump-ui") == 0 && i + 1 < argc) {
                dump_opts.bmp_path = argv[++i];
            } else if (_wcsicmp(argv[i], L"--dump-dpi") == 0 && i + 1 < argc) {
                const wchar_t* value = argv[++i];
                wchar_t* end = nullptr;
                const auto dpi = std::wcstoul(value, &end, 10);
                if (*end == L'\0' && dpi >= 96 && dpi <= 480) dump_opts.dpi = static_cast<UINT>(dpi);
            }
        }
        LocalFree(argv);
    }

    const UINT show_msg = RegisterWindowMessageW(L"PodMotion.Client.ShowWindow");
    const UINT quit_msg = RegisterWindowMessageW(L"PodMotion.Client.Quit");

    if (request_quit) {
        if (HWND existing = FindWindowW(window_class_name, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            PostMessageW(existing, quit_msg, 0, 0);
            if (proc) {
                WaitForSingleObject(proc, 6000);
                CloseHandle(proc);
            }
        }
        return 0;
    }

    HANDLE single_instance = nullptr;
    if (dump_opts.bmp_path.empty()) {
        single_instance = CreateMutexW(nullptr, FALSE, single_instance_mutex);
        if (single_instance && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = nullptr;
            for (int attempt = 0; attempt < 4 && !existing; ++attempt) {
                existing = FindWindowW(window_class_name, nullptr);
                if (!existing && attempt < 3) Sleep(50);
            }
            if (existing) {
                if (!start_minimized) {
                    DWORD existing_pid = 0;
                    GetWindowThreadProcessId(existing, &existing_pid);
                    if (existing_pid) AllowSetForegroundWindow(existing_pid);
                    PostMessageW(existing, show_msg, 0, 0);
                }
                CloseHandle(single_instance);
                return 0;
            }
            // No live window on this desktop holds the UI (e.g., stale or different-desktop process);
            // continue launching instead of silently doing nothing.
            CloseHandle(single_instance);
            single_instance = nullptr;
        }
    }

    HICON app_icon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    if (!app_icon) app_icon = LoadIconW(nullptr, IDI_APPLICATION);

    WNDCLASSW wc{};
    wc.lpfnWndProc = dispatch;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon;
    wc.hbrBackground = nullptr;
    wc.lpszClassName = window_class_name;
    if (!RegisterClassW(&wc)) {
        if (single_instance) CloseHandle(single_instance);
        return 1;
    }

    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const UINT dpi = GetDpiForSystem();
    RECT size{0, 0, MulDiv(base_w, static_cast<int>(dpi), 96), MulDiv(base_h, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi);
    App app(app_icon, start_minimized || !dump_opts.bmp_path.empty(), show_msg, quit_msg, dump_opts);
    const HWND window = CreateWindowExW(0, wc.lpszClassName, app_meta::window_title,
                                        style, CW_USEDEFAULT, CW_USEDEFAULT,
                                        size.right - size.left, size.bottom - size.top,
                                        nullptr, nullptr, instance, &app);
    if (!window) {
        UnregisterClassW(wc.lpszClassName, instance);
        if (single_instance) CloseHandle(single_instance);
        return 1;
    }

    if (!dump_opts.bmp_path.empty()) {
        const bool ok = app.dump_ui_snapshot();
        DestroyWindow(window);
        MSG drain{};
        while (PeekMessageW(&drain, nullptr, 0, 0, PM_REMOVE)) {}
        UnregisterClassW(wc.lpszClassName, instance);
        return ok ? 0 : 1;
    }

    if (!start_minimized) ShowWindow(window, show);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if ((message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN) && app.handle_key(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    UnregisterClassW(wc.lpszClassName, instance);
    if (single_instance) CloseHandle(single_instance);
    return static_cast<int>(message.wParam);
}
